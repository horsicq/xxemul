/* SPDX-License-Identifier: MIT */
#include "windows_ui_automation.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <wchar.h>
typedef wchar_t ui_path;
#else
#include <sys/stat.h>
#include <unistd.h>
typedef char ui_path;
#endif

struct cxe_windows_ui {
    ui_path *tree_path, *input_path;
    xxemul_windows_gui_object *objects, *published;
    size_t capacity, published_count;
    const char *published_state;
    unsigned published_width, published_height;
    uint64_t sequence, published_sequence;
    const char *event_error;
    int redraw;
};

static ui_path *copy_path(const char *path)
{
    if (!path) return NULL;
#ifdef _WIN32
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!count) return NULL;
    wchar_t *wide = malloc((size_t)count * sizeof(*wide));
    if (!wide) return NULL;
    DWORD needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, count)
        ? GetFullPathNameW(wide, 0, NULL, NULL) : 0;
    wchar_t *absolute = needed ? malloc((size_t)needed * sizeof(*absolute)) : NULL;
    if (absolute) {
        DWORD copied = GetFullPathNameW(wide, needed, absolute, NULL);
        if (!copied || copied >= needed) {
            free(absolute);
            absolute = NULL;
        }
    }
    free(wide);
    return absolute;
#else
    size_t length = strlen(path) + 1;
    char *copy = malloc(length);
    if (copy) memcpy(copy, path, length);
    return copy;
#endif
}

static int same_path(const ui_path *first, const ui_path *second)
{
    if (!first || !second) return 0;
#ifdef _WIN32
    return _wcsicmp(first, second) == 0;
#else
    struct stat a, b;
    return strcmp(first, second) == 0 ||
        (stat(first, &a) == 0 && stat(second, &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino);
#endif
}

static FILE *open_input(const ui_path *path)
{
#ifdef _WIN32
    HANDLE handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    int descriptor = _open_osfhandle((intptr_t)handle, _O_BINARY | _O_RDONLY);
    if (descriptor == -1) {
        CloseHandle(handle);
        return NULL;
    }
    FILE *file = _fdopen(descriptor, "rb");
    if (!file) _close(descriptor);
    return file;
#else
    return fopen(path, "rb");
#endif
}

static FILE *open_temporary(const ui_path *path, ui_path **temporary)
{
#ifdef _WIN32
    size_t length = wcslen(path);
    unsigned long pid = GetCurrentProcessId();
#else
    size_t length = strlen(path);
    unsigned long pid = (unsigned long)getpid();
#endif
    enum { SUFFIX_LENGTH = 40 };
    ui_path *name = malloc((length + SUFFIX_LENGTH) * sizeof(*name));
    if (!name) return NULL;
    memcpy(name, path, length * sizeof(*name));
    for (unsigned attempt = 0; attempt < 16; ++attempt) {
#ifdef _WIN32
        swprintf(name + length, SUFFIX_LENGTH, L".cxui-%lu-%u.tmp", pid, attempt);
        FILE *file = _wfopen(name, L"wbx");
#else
        snprintf(name + length, SUFFIX_LENGTH, ".cxui-%lu-%u.tmp", pid, attempt);
        FILE *file = fopen(name, "wbx");
#endif
        if (file) {
            *temporary = name;
            return file;
        }
        if (errno != EEXIST) break;
    }
    free(name);
    return NULL;
}

static int publish_file(const ui_path *temporary, const ui_path *target, int complete)
{
#ifdef _WIN32
    int replaced = complete && MoveFileExW(temporary, target, MOVEFILE_REPLACE_EXISTING);
    if (!replaced) DeleteFileW(temporary);
#else
    int replaced = complete && rename(temporary, target) == 0;
    if (!replaced) remove(temporary);
#endif
    return replaced;
}

static void json_string(FILE *file, const char *text)
{
    fputc('"', file);
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p == '"' || *p == '\\') fputc('\\', file);
        if (*p < 32u) fprintf(file, "\\u%04x", (unsigned)*p);
        else fputc(*p, file);
    }
    fputc('"', file);
}

static const char *role_name(xxemul_windows_gui_role role)
{
    static const char *const names[] = {"window", "dialog", "button", "edit", "label", "list", "combo",
                                        "checkbox", "radio", "group", "scrollbar", "control"};
    return (unsigned)role < sizeof(names) / sizeof(*names) ? names[role] : "control";
}

static const char *json_flag(uint32_t flags, unsigned bit)
{
    return (flags & bit) ? "true" : "false";
}

static void write_object(FILE *file, const xxemul_windows_gui_object *object)
{
    fputs("    {\"uuid\":", file);
    json_string(file, object->uuid);
    fputs(",\"parent_uuid\":", file);
    if (object->parent_uuid[0]) json_string(file, object->parent_uuid);
    else fputs("null", file);
    fputs(",\"role\":", file);
    json_string(file, role_name(object->role));
    fputs(",\"title\":", file);
    json_string(file, object->title);
    fputs(",\"class_name\":", file);
    json_string(file, object->class_name);
    fprintf(file, ",\"control_id\":%" PRIu32 ",\"x\":%" PRId32 ",\"y\":%" PRId32
            ",\"width\":%" PRId32 ",\"height\":%" PRId32,
            object->control_id, object->x, object->y, object->width, object->height);
    if (object->flags & XXEMUL_WINDOWS_GUI_HAS_CHECK_STATE)
        fprintf(file, ",\"check_state\":%u", (object->flags & XXEMUL_WINDOWS_GUI_INDETERMINATE) ? 2u :
                (object->flags & XXEMUL_WINDOWS_GUI_CHECKED) ? 1u : 0u);
    fprintf(file, ",\"visible\":%s,\"enabled\":%s,\"focused\":%s,\"active\":%s}",
            json_flag(object->flags, XXEMUL_WINDOWS_GUI_VISIBLE), json_flag(object->flags, XXEMUL_WINDOWS_GUI_ENABLED),
            json_flag(object->flags, XXEMUL_WINDOWS_GUI_FOCUSED), json_flag(object->flags, XXEMUL_WINDOWS_GUI_ACTIVE));
}

static int write_tree(cxe_windows_ui *ui, guest_machine *guest, size_t count, const char *state, unsigned width, unsigned height)
{
    ui_path *temporary = NULL;
    FILE *file = open_temporary(ui->tree_path, &temporary);
    if (!file) return 0;
    fputs("{\n  \"schema\":1,\n  \"analysis_profile\":", file);
    if (guest) {
        xxemul_windows_analysis_profile profile;
        if (guest_windows_analysis_profile(guest, &profile) != XXEMUL_STATUS_OK) {
            fclose(file);
            (void)publish_file(temporary, ui->tree_path, 0);
            free(temporary);
            return 0;
        }
        fprintf(file, "{\"mode\":\"%s\",\"epoch_unix\":%" PRId64 ",\"timezone_bias_minutes\":%" PRId32
                ",\"uuid_seed\":%" PRIu64 ",\"identity\":\"modeled\"}",
                profile.deterministic ? "deterministic" : "host", profile.epoch_unix,
                profile.timezone_bias_minutes, profile.uuid_seed);
    } else fputs("null", file);
    fprintf(file, ",\n  \"state\":\"%s\",\n  \"viewport\":{\"width\":%u,\"height\":%u},\n  \"last_event\":",
            state, width, height);
    if (ui->sequence) {
        fprintf(file, "{\"sequence\":%" PRIu64 ",\"status\":\"%s\"", ui->sequence, ui->event_error ? "error" : "ok");
        if (ui->event_error) {
            fputs(",\"message\":", file);
            json_string(file, ui->event_error);
        }
        fputc('}', file);
    } else fputs("null", file);
    fputs(",\n  \"objects\":[", file);
    for (size_t i = 0; i < count; ++i) {
        fputs(i ? ",\n" : "\n", file);
        write_object(file, &ui->objects[i]);
    }
    fputs(count ? "\n  ]\n}\n" : "]\n}\n", file);
    int complete = !ferror(file);
    if (fclose(file) != 0) complete = 0;
    const int replaced = publish_file(temporary, ui->tree_path, complete);
    free(temporary);
    return replaced;
}

static char *skip_space(char *text)
{
    while (*text == ' ' || *text == '\t') ++text;
    return text;
}

static char *word(char **text)
{
    char *start = skip_space(*text);
    char *end = start;
    while (*end && *end != ' ' && *end != '\t') ++end;
    *text = end;
    if (*end) *(*text)++ = '\0';
    return start;
}

static int number(const char *text, uint64_t *value, int base, uint64_t maximum)
{
    char *end;
    if (*text < '0' || *text > '9') return 0;
    errno = 0;
    unsigned long long parsed = strtoull(text, &end, base);
    if (errno || *end || parsed > maximum) return 0;
    *value = parsed;
    return 1;
}

static int uuid_valid(const char *text)
{
    if (strlen(text) != 36u) return 0;
    for (unsigned i = 0; i < 36u; ++i) {
        const char c = text[i];
        if (i == 8u || i == 13u || i == 18u || i == 23u) {
            if (c != '-') return 0;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return 0;
    }
    return 1;
}

static int physical_key(const char *name, uint64_t *usage)
{
    static const struct { const char *name; unsigned usage; } named[] = {
        {"Enter", 0x28}, {"Escape", 0x29}, {"Backspace", 0x2a}, {"Tab", 0x2b}, {"Space", 0x2c},
        {"Right", 0x4f}, {"Left", 0x50}, {"Down", 0x51}, {"Up", 0x52}
    };
    for (size_t i = 0; i < sizeof(named) / sizeof(*named); ++i) {
        if (strcmp(name, named[i].name) == 0) {
            *usage = named[i].usage;
            return 1;
        }
    }
    int base = name[0] == '0' && (name[1] == 'x' || name[1] == 'X') ? 16 : 10;
    return number(name, usage, base, UINT16_MAX) && *usage != 0;
}

static xxemul_status press(guest_machine *guest, const char *target, xxemul_input_event event)
{
    event.pressed = 1;
    xxemul_status status = guest_windows_ui_input(guest, target, &event);
    if (status != XXEMUL_STATUS_OK) return status;
    event.pressed = 0;
    return guest_windows_ui_input(guest, target, &event);
}

static xxemul_status command(guest_machine *guest, char *line, unsigned width, unsigned height, int *redraw)
{
    const char *action = word(&line);
    char *target = word(&line);
    if (strcmp(action, "click") == 0 || strcmp(action, "move") == 0) {
        const int click = strcmp(action, "click") == 0;
        const char *second = word(&line);
        if (*skip_space(line)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (click && !*second && uuid_valid(target)) {
            *redraw = 1;
            return guest_windows_ui_activate(guest, target);
        }
        uint64_t x, y;
        if (!number(target, &x, 10, INT32_MAX) || !number(second, &y, 10, INT32_MAX) || x >= width || y >= height)
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        xxemul_input_event event = {.type = XXEMUL_INPUT_POINTER_ABSOLUTE, .x = (int32_t)x, .y = (int32_t)y};
        xxemul_status status = guest_windows_ui_input(guest, NULL, &event);
        if (status != XXEMUL_STATUS_OK || !click) return status;
        event.type = XXEMUL_INPUT_POINTER_BUTTON;
        event.button = 1;
        *redraw = 1;
        return press(guest, NULL, event);
    }

    if (strcmp(target, "-") == 0) target = NULL;
    else if (!uuid_valid(target)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (strcmp(action, "text") == 0) {
        *redraw = 1;
        return guest_windows_ui_type_text(guest, target, line);
    }
    if (strcmp(action, "key") == 0) {
        uint64_t usage;
        if (!physical_key(word(&line), &usage) || *skip_space(line)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        const xxemul_input_event event = {.type = XXEMUL_INPUT_KEY, .key = (uint16_t)usage};
        *redraw = 1;
        return press(guest, target, event);
    }
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

static void poll_input(cxe_windows_ui *ui, guest_machine *guest, unsigned width, unsigned height)
{
    FILE *file = open_input(ui->input_path);
    if (!file) return;
    char command_line[4097];
    size_t count = fread(command_line, 1, sizeof(command_line) - 1, file);
    const int oversized = count == sizeof(command_line) - 1 && fgetc(file) != EOF;
    const int failed = ferror(file);
    fclose(file);
    if (failed || !count) return;
    command_line[count] = '\0';
    char *newline = memchr(command_line, '\n', count);
    if (!newline && count < sizeof(command_line) - 1) return;
    int malformed = 0;
    if (newline) {
        malformed = memchr(command_line, '\0', (size_t)(newline - command_line)) != NULL;
        for (const char *tail = newline + 1; tail < command_line + count; ++tail) {
            if (*tail != ' ' && *tail != '\t' && *tail != '\r' && *tail != '\n') malformed = 1;
        }
        *newline = '\0';
        if (newline > command_line && newline[-1] == '\r') newline[-1] = '\0';
    }
    char *line = command_line;
    if (count >= 3 && memcmp(line, "\xef\xbb\xbf", 3) == 0) line += 3;
    uint64_t sequence;
    if (!number(word(&line), &sequence, 10, UINT64_C(9007199254740991)) || sequence <= ui->sequence) return;
    ui->sequence = sequence;
    if (!newline || oversized) {
        ui->event_error = "Command must fit in 4096 bytes including the newline";
        return;
    }
    if (malformed) {
        ui->event_error = "Expected one complete command line";
        return;
    }
    xxemul_status status = command(guest, line, width, height, &ui->redraw);
    ui->event_error = status == XXEMUL_STATUS_OK ? NULL : xxemul_status_string(status);
}

cxe_windows_ui *cxe_windows_ui_open(const char *tree, const char *input, const char *frame, const char *program)
{
    cxe_windows_ui *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->tree_path = copy_path(tree);
    ui->input_path = copy_path(input);
    ui_path *frame_path = copy_path(frame);
    ui_path *program_path = copy_path(program);
    int valid = ui->tree_path && (!input || ui->input_path) && (!frame || frame_path) && (!program || program_path) &&
                !same_path(ui->tree_path, ui->input_path) && !same_path(ui->tree_path, frame_path) &&
                !same_path(ui->tree_path, program_path);
    free(frame_path);
    free(program_path);
    if (valid && cxe_windows_ui_update(ui, NULL, GUEST_RUNNING, 0, GUEST_VGA_WIDTH, GUEST_VGA_HEIGHT)) return ui;
    cxe_windows_ui_close(ui);
    return NULL;
}

int cxe_windows_ui_update(cxe_windows_ui *ui, guest_machine *guest, guest_result state, int paused,
                          unsigned width, unsigned height)
{
    if (!ui) return 1;
    if (guest && !paused && state <= GUEST_WAITING && ui->input_path) poll_input(ui, guest, width, height);
    const char *state_name = state == GUEST_FAILED ? "failed" : !guest ? "no_guest" :
        state == GUEST_EXITED ? "exited" : paused ? "paused" : state == GUEST_WAITING ? "waiting" : "running";
    size_t count = 0;
    if (guest && guest_windows_ui_snapshot(guest, NULL, 0, &count) != XXEMUL_STATUS_OK) return 0;
    if (count > ui->capacity) {
        if (count > SIZE_MAX / sizeof(*ui->objects)) return 0;
        xxemul_windows_gui_object *objects = realloc(ui->objects, count * sizeof(*objects));
        if (!objects) return 0;
        ui->objects = objects;
        ui->capacity = count;
    }
    if (count && guest_windows_ui_snapshot(guest, ui->objects, ui->capacity, &count) != XXEMUL_STATUS_OK) return 0;
    if (ui->published_state && strcmp(state_name, ui->published_state) == 0 && width == ui->published_width &&
        height == ui->published_height && ui->sequence == ui->published_sequence && count == ui->published_count &&
        (!count || memcmp(ui->objects, ui->published, count * sizeof(*ui->objects)) == 0)) return 1;
    if (count) {
        xxemul_windows_gui_object *published = realloc(ui->published, count * sizeof(*published));
        if (!published) return 0;
        ui->published = published;
        ui->published_count = 0;
    }
    if (!write_tree(ui, guest, count, state_name, width, height)) return 0;
    if (count) memcpy(ui->published, ui->objects, count * sizeof(*ui->objects));
    ui->published_count = count;
    ui->published_state = state_name;
    ui->published_width = width;
    ui->published_height = height;
    ui->published_sequence = ui->sequence;
    return 1;
}

void cxe_windows_ui_close(cxe_windows_ui *ui)
{
    if (!ui) return;
    free(ui->tree_path);
    free(ui->input_path);
    free(ui->objects);
    free(ui->published);
    free(ui);
}

int cxe_windows_ui_take_redraw(cxe_windows_ui *ui)
{
    if (!ui) return 0;
    int redraw = ui->redraw;
    ui->redraw = 0;
    return redraw;
}
