#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "retro_frontend.h"
#include "retro_screen.h"
#include "display_input.h"
#include "retro_disasm.h"
#ifdef CX_NATIVE_WINDOWS
#include "windows_ui_automation.h"
#include "windows_script.h"
#endif
#include <xxwidgets/xxwidgets.h>
#include <xxwidgets/xxwidgets_display.h>
#include <xxwidgets/xxwidgets_disasm.h>
#if defined(_WIN32) && defined(CX_RETRO_DOS)
#include "retro_audio.h"
#include <process.h>
#define CX_DOS_AUDIO_WORKER 1
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <time.h>
#endif

#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_RETRO_CPM)
#define CX_HAS_DISK_IMAGES 1
#endif

/* The File menu keeps a most-recently-opened list, persisted per emulator.
 * Not on Android (no path-based file chooser / config home). */
#ifndef CX_NATIVE_ANDROID
#define CX_RETRO_RECENT 1
#endif

/* Toolbar/menu action IDs. Menu activations arrive as XXWIDGETS_EVENT_SHORTCUT
 * with value=action, the same path the toolbar buttons and keyboard shortcuts
 * use, so one handler serves all three. */
enum { OPEN = 1, RESTART, PAUSE, DISASSEMBLY, TRACE, MOUNT, QUIT, OPTIONS, FULLSCREEN, SAVE_STATE, LOAD_STATE };
#define RETRO_RECENT_MAX 8u
#define RETRO_RECENT_ACTION_BASE 100 /* recent slot i -> this + i */
enum { DISASM_PAGE_ROWS = 40, DISASM_BEFORE = 16, DISASM_MIN_COLUMNS = 98, DISASM_MIN_ROWS = 26 };
enum { MARGIN = 12, STATUS_HEIGHT = 28, TOOLBAR_HEIGHT = 36 };

#ifdef CX_DOS_AUDIO_WORKER
typedef struct retro_worker {
    CRITICAL_SECTION guest_lock;
    HANDLE thread, wake, ready;
    int audio_ready, stop, reset_audio;
} retro_worker;
#endif

/* Rows of the last page handed to the Disassembly window, borrowed by the
 * browser until the next load. */
typedef struct retro_disasm_page {
    retro_disasm_line lines[DISASM_PAGE_ROWS];
    xxwidgets_disasm_record records[DISASM_PAGE_ROWS];
    char bytes[DISASM_PAGE_ROWS][RETRO_DISASM_MAX_BYTES * 3 + 1];
    char comments[DISASM_PAGE_ROWS][96];
} retro_disasm_page;

/* The CPU family the Options dialog lists before a program is loaded; a
 * running guest reports its own. */
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2)
#define RETRO_DEFAULT_ARCH XXEMUL_ARCH_X86
#elif defined(CX_RETRO_CPM)
#define RETRO_DEFAULT_ARCH XXEMUL_ARCH_Z80
#else
#define RETRO_DEFAULT_ARCH 0u
#endif

/* What the Options dialog edits, persisted per emulator. Every value applies
 * when the guest (re)starts. */
typedef struct retro_settings {
    uint32_t cpu_id; /* cdisasm CPU id from xxemul_cpu_catalog; 0 = the image's default */
    size_t cycles;   /* CPU speed: pacing target in guest instructions/ms; 0 = full speed */
    int adapter;     /* xxemul_video_adapter, or -1 for the machine default (DOS) */
    int sound;       /* PC speaker sound (DOS) */
    int ram_kib;     /* Conventional memory in KB (DOS); 0 = the 640 KiB default */
} retro_settings;

/* The modal Options window while it is open: a CPU section for every
 * emulator, Display and Sound sections for DOS. */
enum { OPTIONS_MAX_CONTROLS = 20, OPTIONS_MAX_CPUS = 64 };
typedef struct retro_options_dialog {
    xxwidgets_widget *window, *ok, *cancel;
    xxwidgets_widget *cpu_combo, *cycles_combo, *adapter_combo, *sound_check, *ram_combo;
    xxwidgets_widget *controls[OPTIONS_MAX_CONTROLS]; /* every control, for the smoke test */
    size_t control_count;
    const xxemul_cpu_info *cpus; /* borrowed catalog of the guest's family */
    size_t cpu_count;
    int cpu_index, cycles_index, adapter_index, sound, ram_index; /* the values shown when it opened */
    int done, accepted;
} retro_options_dialog;

typedef struct retro_window {
    const retro_options *options;
    guest_options program;
    retro_settings settings;
    xxemul_arch cpu_arch; /* family of the last loaded guest, else RETRO_DEFAULT_ARCH */
    retro_options_dialog *dialog;
#define RETRO_MAX_ARGV 64u
    const char *selected_args[RETRO_MAX_ARGV]; /* argv: program path + parsed arguments */
    char *selected_path;
    char *selected_directory;
    char *args_text; /* owned, tokenized in place to back selected_args[1..] */
    xxwidgets_app *app;
    xxwidgets_widget *window, *canvas, *open, *restart, *pause, *status, *disasm_button, *trace_button, *disasm_window;
    xxwidgets_widget *args_label, *args_edit;
#ifdef CX_HAS_DISK_IMAGES
    char *image_paths[GUEST_MAX_IMAGE_MOUNTS]; /* owned backing store for program.images[].path */
#endif
#ifdef CX_RETRO_RECENT
    char *recent[RETRO_RECENT_MAX]; /* most-recently opened first; owned */
    size_t recent_count;
#endif
    int menu_dirty; /* the File menu (recent list / enables) needs rebuilding */
    int fullscreen; /* the window is in borderless-fullscreen (View -> Fullscreen / F11) */
    xxwidgets_disasm_browser *disasm;
    retro_disasm_page *disasm_page;
    retro_trace trace;
    int disasm_close, disasm_refresh, disasm_saved;
    guest_machine *guest;
    xxemul_devices *devices;
    retro_screen screen;
    guest_result state, shown_state;
    size_t remaining;
    uint32_t *pixels;
    size_t pixel_capacity;
    uint64_t displayed_generation;
#ifdef CX_DOS_AUDIO_WORKER
    retro_worker worker;
#endif
    int action, closed, paused, dirty, result, limit_reached;
    int force_present; /* resize: re-push the current frame even if its generation is unchanged */
} retro_window;

static void guest_lock(retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    if (ui->worker.thread) EnterCriticalSection(&ui->worker.guest_lock);
#else
    (void)ui;
#endif
}

static void guest_unlock(retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    if (ui->worker.thread) LeaveCriticalSection(&ui->worker.guest_lock);
#else
    (void)ui;
#endif
}

static void wake_guest(retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    if (ui->worker.thread) SetEvent(ui->worker.wake);
#else
    (void)ui;
#endif
}

static void place(retro_window *ui)
{
    int width, height;
    if (xxwidgets_window_get_client_size(ui->window, &width, &height) != XXWIDGETS_OK) return;
    /* One toolbar row, laid out left to right so nothing overlaps; the Args
     * field fills whatever width is left and grows when the window is widened. */
    int x = MARGIN, y = 8, h = 26;
    xxwidgets_widget_set_frame(ui->open, (xxwidgets_rect){x, y, 92, h}); x += 100;
    xxwidgets_widget_set_frame(ui->restart, (xxwidgets_rect){x, y, 92, h}); x += 100;
    xxwidgets_widget_set_frame(ui->pause, (xxwidgets_rect){x, y, 92, h}); x += 100;
    xxwidgets_widget_set_frame(ui->disasm_button, (xxwidgets_rect){x, y, 110, h}); x += 118;
    xxwidgets_widget_set_frame(ui->trace_button, (xxwidgets_rect){x, y, 92, h}); x += 100;
    if (ui->args_label && ui->args_edit) {
        int label_width = 44, edit_x = x + label_width;
        int edit_width = width - MARGIN - edit_x;
        if (edit_width < 80) edit_width = 80;
        xxwidgets_widget_set_frame(ui->args_label, (xxwidgets_rect){x, y, label_width, h});
        xxwidgets_widget_set_frame(ui->args_edit, (xxwidgets_rect){edit_x, y, edit_width, h});
    }
    int canvas_width = width - 2 * MARGIN;
    int canvas_height = height - TOOLBAR_HEIGHT - STATUS_HEIGHT - MARGIN;
    if (canvas_width < GUEST_VGA_WIDTH) canvas_width = GUEST_VGA_WIDTH;
    if (canvas_height < GUEST_VGA_HEIGHT) canvas_height = GUEST_VGA_HEIGHT;
    xxwidgets_widget_set_frame(ui->canvas, (xxwidgets_rect){MARGIN, TOOLBAR_HEIGHT, canvas_width, canvas_height});
    xxwidgets_widget_set_frame(ui->status, (xxwidgets_rect){MARGIN, height - STATUS_HEIGHT, width - 2 * MARGIN, STATUS_HEIGHT});
}

static void status(retro_window *ui, const char *text)
{
    xxwidgets_widget_set_text(ui->status, text);
}

static void display_input(xxwidgets_widget *widget, const xxwidgets_display_input *input, void *context);

static void running_status(retro_window *ui)
{
    if (xxwidgets_display_is_captured(ui->canvas)) {
        char text[96];
        snprintf(text, sizeof(text), "Input captured. Press %s to release.",
                 ui->options->host_key_name ? ui->options->host_key_name : "Right Ctrl");
        status(ui, text);
    } else if (xxemul_devices_get_caps(ui->devices) & XXEMUL_DEVICE_KEYBOARD) {
        status(ui, ui->shown_state == GUEST_WAITING ? "Waiting for input. Click the display to type." : "Running. Click the display to capture input.");
    } else {
        status(ui, "Running");
    }
}

static void release_input(retro_window *ui)
{
    (void)xxwidgets_display_capture(ui->canvas, 0);
    guest_lock(ui);
    xxemul_devices_reset_input(ui->devices);
    guest_unlock(ui);
    wake_guest(ui);
}

static int configure_input(retro_window *ui)
{
    uint32_t caps = XXEMUL_DEVICE_VIDEO;
    guest_lock(ui);
    if (ui->guest && !ui->paused && ui->state <= GUEST_WAITING) {
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_NATIVE)
        caps |= guest_device_caps(ui->guest);
#elif defined(CX_RETRO_CPM)
        caps |= XXEMUL_DEVICE_KEYBOARD;
#endif
    }
    guest_unlock(ui);
    xxemul_devices_set_caps(ui->devices, caps);
    xxwidgets_display_mode mode = XXWIDGETS_DISPLAY_DISABLED;
    if ((caps & XXEMUL_DEVICE_MOUSE_RELATIVE) && xxwidgets_display_supports_mode(ui->canvas, XXWIDGETS_DISPLAY_RELATIVE))
        mode = XXWIDGETS_DISPLAY_RELATIVE;
    else if ((caps & XXEMUL_DEVICE_MOUSE_ABSOLUTE) && xxwidgets_display_supports_mode(ui->canvas, XXWIDGETS_DISPLAY_ABSOLUTE))
        mode = XXWIDGETS_DISPLAY_ABSOLUTE;
    else if ((caps & XXEMUL_DEVICE_KEYBOARD) && xxwidgets_display_supports_mode(ui->canvas, XXWIDGETS_DISPLAY_KEYBOARD))
        mode = XXWIDGETS_DISPLAY_KEYBOARD;
    xxwidgets_display_config config = {
        .on_input = display_input,
        .user_data = ui,
        .mode = mode,
#ifdef CX_NATIVE_ANDROID
        .capture_on_click = 0,
#else
        .capture_on_click = 1,
#endif
        .host_key = ui->options->host_key
    };
    return xxwidgets_display_configure(ui->canvas, &config) == XXWIDGETS_OK;
}

/* Split the toolbar Args field into argv[1..], backed by ui->args_text (owned,
 * tokenized in place). argv[0] (the program path) is filled by the caller. Simple
 * whitespace split with optional "double" or 'single' quoting. Returns argc. */
static int build_arguments(retro_window *ui)
{
    char buffer[512];
    size_t required = 0u;
    int argc = 1;
    char *p;
    free(ui->args_text);
    ui->args_text = NULL;
    if (!ui->args_edit) return argc;
    if (xxwidgets_widget_get_text(ui->args_edit, buffer, sizeof(buffer), &required) != XXWIDGETS_OK || !buffer[0])
        return argc;
    ui->args_text = malloc(strlen(buffer) + 1u);
    if (!ui->args_text) return argc;
    strcpy(ui->args_text, buffer);
    p = ui->args_text;
    while (*p && argc < (int)RETRO_MAX_ARGV) {
        char quote = 0;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '"' || *p == '\'') quote = *p++;
        ui->selected_args[argc++] = p;
        if (quote) while (*p && *p != quote) ++p;
        else while (*p && *p != ' ' && *p != '\t') ++p;
        if (*p) *p++ = 0;
    }
    return argc;
}

#ifdef CX_RETRO_GUEST_CPU
/* Index of cpu_id in the catalog of arch, or -1. */
static int cpu_catalog_index(xxemul_arch arch, uint32_t cpu_id)
{
    const xxemul_cpu_info *list = NULL;
    size_t count = arch ? xxemul_cpu_catalog(arch, &list) : 0u;
    for (size_t i = 0; i < count; ++i)
        if (list[i].cpu_id == cpu_id) return (int)i;
    return -1;
}
#endif

/* Give a freshly opened guest the CPU model chosen in Options. The model is a
 * property of the emulator core, so it is set before the guest first runs.
 * A model of another family (a setting kept from another image type) is
 * skipped. Returns 0 when the core refuses the model for this program. */
static int apply_cpu(retro_window *ui, guest_machine *guest)
{
#ifdef CX_RETRO_GUEST_CPU
    xxemul *cpu = guest_cpu(guest);
    if (!cpu) return 1;
    ui->cpu_arch = xxemul_get_arch(cpu);
    if (!ui->settings.cpu_id || cpu_catalog_index(ui->cpu_arch, ui->settings.cpu_id) < 0) return 1;
    return xxemul_set_cpu(cpu, ui->settings.cpu_id) == XXEMUL_STATUS_OK;
#else
    (void)ui;
    (void)guest;
    return 1;
#endif
}

static void start_guest(retro_window *ui, char *path, char *directory)
{
    if (!path && !ui->program.path) return;
    release_input(ui);
    /* Detaching under the lock lets the worker reset audio during file loading. */
    guest_lock(ui);
    guest_machine *old_guest = ui->guest;
    ui->guest = NULL;
    ui->paused = 0;
#ifdef CX_DOS_AUDIO_WORKER
    ui->worker.reset_audio = 1;
#endif
    guest_unlock(ui);
    wake_guest(ui);
    if (old_guest) guest_close(old_guest);
    if (path) {
        free(ui->selected_directory);
        ui->selected_directory = directory;
#if defined(CX_NATIVE_ANDROID)
        ui->program.entry = NULL;
#elif !defined(CX_RETRO_DOS)
        ui->program.workdir = directory;
#endif
        free(ui->selected_path);
        ui->selected_path = path;
        ui->selected_args[0] = path;
        ui->program.path = path;
        ui->program.format = NULL;
        ui->program.argc = build_arguments(ui);
        ui->program.argv = ui->selected_args;
    }
    retro_screen_clear(&ui->screen);
    char error[512] = {0};
    guest_machine *guest = guest_open(&ui->program, retro_screen_output, &ui->screen, error, sizeof(error));
    int cpu_rejected = guest && !apply_cpu(ui, guest);
    guest_lock(ui);
    ui->guest = guest;
    ui->state = ui->shown_state = guest ? GUEST_RUNNING : GUEST_FAILED;
    ui->remaining = ui->options->max_steps;
    ui->result = guest ? 0 : 2;
    ui->limit_reached = 0;
    ui->dirty = 1;
    guest_unlock(ui);
    if (!configure_input(ui)) {
        guest_lock(ui);
        ui->state = ui->shown_state = GUEST_FAILED;
        guest_unlock(ui);
        ui->result = 2;
        status(ui, "Cannot configure display input");
    } else if (guest) {
        running_status(ui);
        if (cpu_rejected) status(ui, "The chosen CPU model cannot run this program. Running on its default CPU.");
    } else {
        status(ui, error);
    }
    xxwidgets_widget_set_text(ui->pause, "Pause");
    xxwidgets_widget_set_enabled(ui->pause, ui->shown_state <= GUEST_WAITING);
    xxwidgets_widget_set_enabled(ui->restart, 1);
    xxwidgets_widget_set_enabled(ui->disasm_button, guest != NULL);
    xxwidgets_widget_set_enabled(ui->trace_button, guest != NULL);
    ui->disasm_refresh = ui->disasm_saved = 0;
    ui->menu_dirty = 1; /* menu enables follow the toolbar */
    if (ui->shown_state == GUEST_FAILED && ui->options->smoke) ui->closed = 1;
    wake_guest(ui);
}

#ifdef CX_RETRO_RECENT
/* A per-emulator store under the user's config home: kind is "recent" (the
 * recent-files list) or "options" (the Options dialog settings). */
static int config_path(char *out, size_t size, const char *kind)
{
#ifdef _WIN32
    const char *base = getenv("APPDATA");
    char dir[512];
    if (!base || !base[0]) return 0;
    if ((size_t)snprintf(dir, sizeof(dir), "%s\\CXEmulator", base) >= sizeof(dir)) return 0;
    CreateDirectoryA(dir, NULL); /* ignored when it already exists */
    return (size_t)snprintf(out, size, "%s\\%s-%s.txt", dir, kind, CX_RETRO_NAME) < size;
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    char dir[512];
    if (xdg && xdg[0]) {
        if ((size_t)snprintf(dir, sizeof(dir), "%s/cxemulator", xdg) >= sizeof(dir)) return 0;
    } else {
        const char *home = getenv("HOME");
        if (!home || !home[0]) return 0;
        char parent[512];
        if ((size_t)snprintf(parent, sizeof(parent), "%s/.config", home) >= sizeof(parent)) return 0;
        mkdir(parent, 0700);
        if ((size_t)snprintf(dir, sizeof(dir), "%s/.config/cxemulator", home) >= sizeof(dir)) return 0;
    }
    mkdir(dir, 0700);
    return (size_t)snprintf(out, size, "%s/%s-%s.txt", dir, kind, CX_RETRO_NAME) < size;
#endif
}

static void recent_load(retro_window *ui)
{
    char path[600], line[1024];
    FILE *file;
    if (!config_path(path, sizeof(path), "recent")) return;
    file = fopen(path, "r");
    if (!file) return;
    while (ui->recent_count < RETRO_RECENT_MAX && fgets(line, sizeof(line), file)) {
        size_t length = strlen(line);
        char *copy;
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r')) line[--length] = '\0';
        if (!length) continue;
        copy = malloc(length + 1u);
        if (!copy) break;
        memcpy(copy, line, length + 1u);
        ui->recent[ui->recent_count++] = copy;
    }
    fclose(file);
}

static void recent_save(retro_window *ui)
{
    char path[600];
    FILE *file;
    size_t i;
    if (!config_path(path, sizeof(path), "recent")) return;
    file = fopen(path, "w");
    if (!file) return;
    for (i = 0; i < ui->recent_count; ++i) fprintf(file, "%s\n", ui->recent[i]);
    fclose(file);
}

/* Move path to the front of the recent list (dedup, cap), then persist. */
static void recent_add(retro_window *ui, const char *path)
{
    size_t i, count = ui->recent_count;
    char *copy;
    for (i = 0; i < count; ++i) {
        if (strcmp(ui->recent[i], path) == 0) {
            free(ui->recent[i]);
            memmove(&ui->recent[i], &ui->recent[i + 1], (count - i - 1) * sizeof(ui->recent[0]));
            --count;
            break;
        }
    }
    copy = malloc(strlen(path) + 1u);
    if (!copy) { ui->recent_count = count; return; }
    strcpy(copy, path);
    if (count == RETRO_RECENT_MAX) free(ui->recent[--count]);
    memmove(&ui->recent[1], &ui->recent[0], count * sizeof(ui->recent[0]));
    ui->recent[0] = copy;
    ui->recent_count = count + 1u;
    recent_save(ui);
}
#endif /* CX_RETRO_RECENT */

/* Rebuild the window menu from the current state: File (Open, recent list,
 * Mount, Exit), Emulation (Restart, Pause) and Tools (Disassembly, Trace,
 * Options).
 * Menu items reuse the toolbar action IDs, so activations route through the
 * existing XXWIDGETS_EVENT_SHORTCUT handler. Item enables mirror the toolbar. */
static int rebuild_menu(retro_window *ui)
{
    xxwidgets_menu_item items[RETRO_RECENT_MAX + 16];
    const char *submenus[RETRO_RECENT_MAX + 16];
    size_t n = 0;
    int running = ui->guest != NULL;
    int can_pause = running && ui->shown_state <= GUEST_WAITING;
    items[n] = (xxwidgets_menu_item){"File", "Open...", OPEN, 1}; submenus[n++] = NULL;
#ifdef CX_RETRO_RECENT
    if (ui->recent_count) {
        size_t i;
        for (i = 0; i < ui->recent_count; ++i) {
            items[n] = (xxwidgets_menu_item){"File", ui->recent[i], (int)(RETRO_RECENT_ACTION_BASE + i), 1};
            submenus[n++] = "Recent Files";
        }
    }
#endif
#ifdef CX_HAS_DISK_IMAGES
    items[n] = (xxwidgets_menu_item){"File", "Mount Disk Image...", MOUNT, 1}; submenus[n++] = NULL;
#endif
#ifdef CX_RETRO_SAVE_STATE
    /* A machine state is saved from, and loaded into, a loaded guest. */
    items[n] = (xxwidgets_menu_item){"File", NULL, 0, 0}; submenus[n++] = NULL; /* separator */
    items[n] = (xxwidgets_menu_item){"File", "Save State...", SAVE_STATE, running}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"File", "Load State...", LOAD_STATE, running}; submenus[n++] = NULL;
#endif
    items[n] = (xxwidgets_menu_item){"File", NULL, 0, 0}; submenus[n++] = NULL; /* separator */
    items[n] = (xxwidgets_menu_item){"File", "Exit", QUIT, 1}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"Emulation", "Restart", RESTART, ui->program.path != NULL}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"Emulation", "Pause", PAUSE, can_pause}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"Tools", "Disassembly", DISASSEMBLY, running}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"Tools", "Trace", TRACE, running}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"Tools", NULL, 0, 0}; submenus[n++] = NULL; /* separator */
    items[n] = (xxwidgets_menu_item){"Tools", "Options...", OPTIONS, 1}; submenus[n++] = NULL;
    items[n] = (xxwidgets_menu_item){"View", ui->fullscreen ? "Exit Fullscreen (F11)" : "Fullscreen (F11)", FULLSCREEN, 1}; submenus[n++] = NULL;
    ui->menu_dirty = 0;
    return xxwidgets_window_set_menu_ex(ui->window, items, n, submenus) == XXWIDGETS_OK;
}

/* Load the given program (path is taken over by the guest), remembering it in
 * the recent list. Shared by the Open dialog and the recent-files menu. */
static void open_program(retro_window *ui, char *path)
{
    char *directory = NULL;
#if !defined(CX_NATIVE_ANDROID) && !defined(CX_RETRO_DOS)
    size_t length = strlen(path);
    while (length && path[length - 1] != '/' && path[length - 1] != '\\') --length;
    directory = malloc(length + 2);
    if (!directory) {
        free(path);
        status(ui, "Unable to allocate the program directory");
        return;
    }
    if (length) memcpy(directory, path, length);
    else directory[length++] = '.';
    directory[length] = '\0';
#endif
#ifdef CX_RETRO_RECENT
    if (!ui->options->smoke) { recent_add(ui, path); ui->menu_dirty = 1; }
#endif
    start_guest(ui, path, directory);
}

static void choose_file(retro_window *ui)
{
    char *path = NULL;
    int accepted = 0;
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN,
                                                   "Open guest program", ui->program.path, &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) return;
    open_program(ui, path);
}

#ifdef CX_RETRO_RECENT
/* Open recent slot index from the File menu. */
static void open_recent(retro_window *ui, size_t index)
{
    char *copy;
    if (index >= ui->recent_count) return;
    copy = malloc(strlen(ui->recent[index]) + 1u);
    if (!copy) { status(ui, "Unable to allocate the recent path"); return; }
    strcpy(copy, ui->recent[index]);
    release_input(ui);
    open_program(ui, copy);
}
#endif

static void display_input(xxwidgets_widget *widget, const xxwidgets_display_input *input, void *context)
{
    retro_window *ui = context;
    (void)widget;
    /* F11 toggles fullscreen even while the guest holds input capture. The
     * window's F11 shortcut does not fire during capture because the captured
     * display consumes the key first, so intercept F11 (USB HID usage 0x44)
     * here and raise the same FULLSCREEN action the shortcut and menu post.
     * Both the press and release are swallowed so the guest never sees F11;
     * capture is left untouched, so the game keeps the mouse across the toggle. */
    if (input->type == XXWIDGETS_DISPLAY_KEY && input->usage == 0x44u) {
        if (input->pressed) ui->action = FULLSCREEN;
        return;
    }
    guest_lock(ui);
    int running = ui->guest && !ui->paused && ui->state <= GUEST_WAITING;
    if (running && input->type != XXWIDGETS_DISPLAY_CAPTURE) cxe_display_queue_input(ui->devices, input);
    guest_unlock(ui);
    if (!running) return;
    if (input->type == XXWIDGETS_DISPLAY_CAPTURE) running_status(ui);
    else wake_guest(ui);
}

#if defined(CX_RETRO_CPM) || defined(CX_NATIVE_OS2)
static xxemul_status terminal_input_event(guest_machine *guest, const xxemul_input_event *event)
{
    uint8_t ascii = 0, scan = 0;
    if (event->type == XXEMUL_INPUT_TEXT && event->codepoint >= 32 && event->codepoint < 127) {
        ascii = (uint8_t)event->codepoint;
    } else if (event->type == XXEMUL_INPUT_KEY && event->pressed) {
        switch (event->key) {
        case 0x28: case 0x58: ascii = '\r'; break;
        case 0x29: ascii = 27; break;
        case 0x2a: ascii = '\b'; break;
        case 0x2b: ascii = '\t'; break;
        case 0x4c: ascii = 127; break;
        case 0x4f: scan = 0x4d; break;
        case 0x50: scan = 0x4b; break;
        case 0x51: scan = 0x50; break;
        case 0x52: scan = 0x48; break;
        default:
            if ((event->modifiers & XXEMUL_MOD_CTRL) && event->key >= 4 && event->key <= 29)
                ascii = (uint8_t)(event->key - 3);
            break;
        }
    }
    if (ascii || scan)
        return retro_forward_key(guest, ascii, scan) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    return XXEMUL_STATUS_OK;
}
#endif

static void deliver_input(retro_window *ui)
{
    xxemul_input_event event;
    while (xxemul_devices_peek_input(ui->devices, &event)) {
        xxemul_status delivered = XXEMUL_STATUS_OK;
#if defined(CX_RETRO_CPM) || defined(CX_NATIVE_OS2)
        delivered = terminal_input_event(ui->guest, &event);
#elif defined(CX_RETRO_DOS) || defined(CX_RETRO_NATIVE)
        delivered = guest_device_input(ui->guest, &event);
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_ANDROID)
        if (delivered == XXEMUL_STATUS_OK && (event.type == XXEMUL_INPUT_POINTER_BUTTON ||
            event.type == XXEMUL_INPUT_TEXT || event.type == XXEMUL_INPUT_RESET ||
#if defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_ANDROID)
            event.type == XXEMUL_INPUT_POINTER_ABSOLUTE ||
#endif
            (event.type == XXEMUL_INPUT_KEY && event.pressed))) ui->dirty = 1;
#endif
        if (delivered == XXEMUL_STATUS_LIMIT_REACHED) break;
        xxemul_devices_pop_input(ui->devices, &event);
    }
}

static void dispatch(xxwidgets_app *app, const xxwidgets_event *event, void *context)
{
    retro_window *ui = context;
    (void)app;
    if (ui->dialog && event->widget &&
        (event->widget == ui->dialog->window || xxwidgets_widget_parent(event->widget) == ui->dialog->window)) {
        retro_options_dialog *dialog = ui->dialog;
        if (event->type == XXWIDGETS_EVENT_CLOSE && event->widget == dialog->window) dialog->done = 1;
        else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == dialog->ok) dialog->done = dialog->accepted = 1;
        else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == dialog->cancel) dialog->done = 1;
        return;
    }
    if (event->type == XXWIDGETS_EVENT_CLOSE && event->widget == ui->window) {
        ui->closed = 1;
    } else if (event->type == XXWIDGETS_EVENT_RESIZE && event->widget == ui->window) {
        if (ui->canvas && ui->status) {
            place(ui);
            /* The canvas changed size; re-push the current frame so a static
             * screen (menu, config) repaints fully instead of leaving stale
             * pixels from the old size (e.g. after toggling fullscreen). */
            ui->dirty = 1;
            ui->force_present = 1;
        }
    } else if (ui->disasm_window && event->widget == ui->disasm_window) {
        if (event->type == XXWIDGETS_EVENT_CLOSE) ui->disasm_close = 1;
        else if (event->type == XXWIDGETS_EVENT_RESIZE && ui->disasm) {
            xxwidgets_rect bounds = {0};
            if (xxwidgets_widget_get_rect(ui->disasm_window, &bounds) == XXWIDGETS_OK) {
                if (bounds.width < DISASM_MIN_COLUMNS) bounds.width = DISASM_MIN_COLUMNS;
                if (bounds.height < DISASM_MIN_ROWS) bounds.height = DISASM_MIN_ROWS;
                (void)xxwidgets_disasm_browser_set_rect(ui->disasm, (xxwidgets_rect){1, 1, bounds.width - 2, bounds.height - 2});
            }
        }
    } else if (event->type == XXWIDGETS_EVENT_CLICK && (event->widget == ui->open || event->widget == ui->restart ||
                                                         event->widget == ui->pause || event->widget == ui->disasm_button ||
                                                         event->widget == ui->trace_button)) {
        if (event->widget == ui->open) ui->action = OPEN;
        if (event->widget == ui->restart) ui->action = RESTART;
        if (event->widget == ui->pause) ui->action = PAUSE;
        if (event->widget == ui->disasm_button) ui->action = DISASSEMBLY;
        if (event->widget == ui->trace_button) ui->action = TRACE;
    } else if (event->type == XXWIDGETS_EVENT_SHORTCUT) {
        ui->action = event->value;
    } else if (ui->disasm) {
        (void)xxwidgets_disasm_browser_handle_event(ui->disasm, event);
    }
}

static xxwidgets_status setup_shortcuts(retro_window *ui)
{
    static const xxwidgets_shortcut shortcuts[] = {
        {"Ctrl+Alt+O", OPEN}, {"Ctrl+Alt+R", RESTART}, {"Ctrl+Alt+P", PAUSE}, {"Ctrl+Alt+D", DISASSEMBLY}, {"Ctrl+Alt+T", TRACE},
        {"F11", FULLSCREEN}
#ifdef CX_HAS_DISK_IMAGES
        , {"Ctrl+Alt+M", MOUNT}
#endif
#ifdef CX_RETRO_SAVE_STATE
        , {"Ctrl+Alt+S", SAVE_STATE}, {"Ctrl+Alt+L", LOAD_STATE}
#endif
    };
    return xxwidgets_window_set_shortcuts(ui->window, shortcuts, sizeof(shortcuts) / sizeof(shortcuts[0]));
}

static FILE *open_frame_file(const char *path)
{
#ifdef _WIN32
    int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!len) return NULL;
    wchar_t *wide = malloc((size_t)len * sizeof(*wide));
    if (!wide) return NULL;
    FILE *file = NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, len)) file = _wfopen(wide, L"wb");
    free(wide);
    return file;
#else
    return fopen(path, "wb");
#endif
}

static int save_frame(const char *path, const xxemul_video_frame *frame,
                      const uint32_t *pixels, unsigned width, unsigned height)
{
    FILE *file = open_frame_file(path);
    if (!file) return 0;
    unsigned view_width = GUEST_VGA_WIDTH, view_height = GUEST_VGA_HEIGHT;
    unsigned aspect_width = frame->aspect_width ? frame->aspect_width : width;
    unsigned aspect_height = frame->aspect_height ? frame->aspect_height : height;
    if ((uint64_t)view_width * aspect_height > (uint64_t)view_height * aspect_width)
        view_width = (unsigned)((uint64_t)view_height * aspect_width / aspect_height);
    else
        view_height = (unsigned)((uint64_t)view_width * aspect_height / aspect_width);
    if (!view_width) view_width = 1;
    if (!view_height) view_height = 1;
    unsigned left = (GUEST_VGA_WIDTH - view_width) / 2;
    unsigned top = (GUEST_VGA_HEIGHT - view_height) / 2;
    int ok = fprintf(file, "P6\n%d %d\n255\n", GUEST_VGA_WIDTH, GUEST_VGA_HEIGHT) > 0;
    for (unsigned y = 0; ok && y < GUEST_VGA_HEIGHT; ++y) {
        unsigned char row[GUEST_VGA_WIDTH * 3];
        const uint32_t *source = y >= top && y < top + view_height
                               ? pixels + (size_t)((y - top) * height / view_height) * width : NULL;
        for (unsigned x = 0; x < GUEST_VGA_WIDTH; ++x) {
            uint32_t pixel = source && x >= left && x < left + view_width
                           ? source[(x - left) * width / view_width] : 0;
            row[x * 3] = (uint8_t)(pixel >> 16);
            row[x * 3 + 1] = (uint8_t)(pixel >> 8);
            row[x * 3 + 2] = (uint8_t)pixel;
        }
        ok = fwrite(row, 1, sizeof(row), file) == sizeof(row);
    }
    return fclose(file) == 0 && ok;
}

static int read_frame(retro_window *ui, xxemul_video_frame *frame)
{
    xxemul_status result = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_NATIVE)
    if (ui->guest) result = guest_publish_video(ui->guest, ui->devices);
#endif
    if (result == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) result = retro_screen_publish(&ui->screen, ui->devices);
    return result == XXEMUL_STATUS_OK && xxemul_devices_get_frame(ui->devices, frame);
}

static int render_frame(retro_window *ui, const xxemul_video_frame *frame, unsigned *width, unsigned *height)
{
    if (xxemul_video_frame_output_size(frame, width, height) != XXEMUL_STATUS_OK) return 0;
    if (!*width || *height > SIZE_MAX / sizeof(*ui->pixels) / *width) return 0;
    size_t count = (size_t)*width * *height;
    if (count > ui->pixel_capacity) {
        uint32_t *pixels = realloc(ui->pixels, count * sizeof(*pixels));
        if (!pixels) return 0;
        ui->pixels = pixels;
        ui->pixel_capacity = count;
    }
    return xxemul_video_render_argb(frame, ui->pixels, *width, NULL, NULL) == XXEMUL_STATUS_OK;
}

static int refresh(retro_window *ui)
{
    xxemul_video_frame frame;
    unsigned width, height;
    guest_lock(ui);
    if (!ui->dirty && !ui->force_present) {
        guest_unlock(ui);
        return 1;
    }
    int captured = read_frame(ui, &frame);
    int force = ui->force_present;
    ui->dirty = ui->screen.dirty = ui->force_present = 0;
    /* The published frame belongs to the GUI; the worker only changes guest memory. */
    guest_unlock(ui);
    if (!captured) return 0;
    if (!force && frame.generation == ui->displayed_generation) return 1;
    if (!render_frame(ui, &frame, &width, &height)) return 0;
    uint32_t *pixel = ui->pixels;
    for (size_t i = 0; i < (size_t)width * height; ++i, ++pixel) {
        uint32_t argb = *pixel;
        *pixel = (argb << 8) | (argb >> 24);
    }
    if (xxwidgets_display_set_frame(ui->canvas, width, height, frame.aspect_width, frame.aspect_height, ui->pixels) != XXWIDGETS_OK)
        return 0;
    ui->displayed_generation = frame.generation;
    return 1;
}

static size_t guest_batch(const retro_window *ui, size_t limit)
{
    return ui->remaining && ui->remaining < limit ? ui->remaining : limit;
}

static uint64_t advance_guest(retro_window *ui, size_t batch)
{
    guest_result old = ui->state;
    uint64_t executed = 0;
    deliver_input(ui);
    ui->state = retro_trace_run(&ui->trace, ui->guest, batch, &executed);
    if (executed || ui->screen.dirty || old != ui->state) ui->dirty = 1;
    if (ui->remaining) ui->remaining -= (size_t)executed;
    if (ui->state <= GUEST_WAITING && ui->options->max_steps && !ui->remaining) {
        ui->state = GUEST_FAILED;
        ui->limit_reached = 1;
    }
    return executed;
}

/* ---------------------------------------------------------------- Disassembly window */

#ifdef CX_RETRO_GUEST_CPU
/* Code-segment base of the current x86 segmented location, else zero. */
static uint64_t disasm_segment_base(xxemul *cpu)
{
    retro_disasm_line line;
    if (!retro_disasm_current(cpu, &line) && !line.size) return 0;
    return line.segmented ? line.address - line.pc : 0;
}
#endif

static xxwidgets_status disasm_load(void *user, uint64_t offset, size_t mode, xxwidgets_disasm_page *page)
{
#ifdef CX_RETRO_GUEST_CPU
    retro_window *ui = user;
    retro_disasm_page *data = ui->disasm_page;
    xxwidgets_status status = XXWIDGETS_OK;
    (void)mode;
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    if (!cpu || !data) {
        guest_unlock(ui);
        return XXWIDGETS_UNAVAILABLE;
    }
    uint64_t space = retro_disasm_space(cpu), base = disasm_segment_base(cpu);
    if (offset >= space) {
        guest_unlock(ui);
        return XXWIDGETS_INVALID_ARGUMENT;
    }
    size_t count = retro_disasm_forward(cpu, offset, offset >= base ? offset - base : offset, DISASM_PAGE_ROWS, data->lines);
    const char *symbol;
    uint64_t end = offset;
    size_t rows = 0;
    for (; rows < count; ++rows) {
        const retro_disasm_line *line = &data->lines[rows];
        size_t used = 0;
        if (line->size > 15u || line->size > space - end) break;
        int unreadable = !line->decoded && !strcmp(line->text, "(unreadable)");
        data->bytes[rows][0] = '\0';
        for (unsigned i = 0; i < line->size; ++i) {
            if (unreadable) used += (size_t)snprintf(data->bytes[rows] + used, sizeof(data->bytes[rows]) - used, "%s??", i ? " " : "");
            else used += (size_t)snprintf(data->bytes[rows] + used, sizeof(data->bytes[rows]) - used, "%s%02X", i ? " " : "", line->bytes[i]);
        }
        symbol = xxemul_symbol_name(cpu, line->address);
        if (line->segmented)
            snprintf(data->comments[rows], sizeof(data->comments[rows]), "%04X:%04llX%s%s%s", line->segment & 0xffffu, (unsigned long long)line->pc,
                     line->current ? "  <- current" : "", symbol ? "  " : "", symbol ? symbol : "");
        else
            snprintf(data->comments[rows], sizeof(data->comments[rows]), "%s%s%s", line->current ? "<- current" : "",
                     symbol && line->current ? "  " : "", symbol ? symbol : "");
        data->records[rows] = (xxwidgets_disasm_record){line->address, line->address, line->size, data->bytes[rows], line->text, data->comments[rows]};
        end += line->size;
    }
    if (!rows) status = XXWIDGETS_INVALID_ARGUMENT;
    page->file_size = space;
    page->offset = offset;
    page->next_offset = end;
    page->records = data->records;
    page->count = rows;
    page->arm = xxemul_get_arch(cpu) == XXEMUL_ARCH_ARM;
    guest_unlock(ui);
    return status;
#else
    (void)user;
    (void)offset;
    (void)mode;
    (void)page;
    return XXWIDGETS_UNAVAILABLE;
#endif
}

/* Shows the instructions around the current address. */
static void disasm_refresh(retro_window *ui)
{
    ui->disasm_refresh = 0;
    if (!ui->disasm) return;
#ifdef CX_RETRO_GUEST_CPU
    char offset[32] = {0};
    retro_disasm_line lines[DISASM_BEFORE + 1];
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    size_t count = cpu ? retro_disasm_window(cpu, DISASM_BEFORE, 0, lines, DISASM_BEFORE + 1) : 0;
    guest_unlock(ui);
    if (!count) return;
    snprintf(offset, sizeof(offset), "0x%llX", (unsigned long long)lines[0].address);
    (void)xxwidgets_disasm_browser_go_to(ui->disasm, offset);
#endif
}

static void disasm_close(retro_window *ui)
{
    ui->disasm_close = 0;
    if (ui->disasm) xxwidgets_disasm_browser_destroy(ui->disasm);
    if (ui->disasm_window) xxwidgets_widget_destroy(ui->disasm_window);
    ui->disasm = NULL;
    ui->disasm_window = NULL;
}

static int disasm_open(retro_window *ui)
{
    static const char *const modes[] = {"Guest CPU mode"};
    char title[128];
    xxwidgets_disasm_source source = {0};
    if (ui->disasm) {
        ui->disasm_refresh = 1;
        return 1;
    }
    if (!ui->guest) return 0;
    if (!ui->disasm_page && !(ui->disasm_page = calloc(1, sizeof(*ui->disasm_page)))) return 0;
    guest_lock(ui);
#ifdef CX_RETRO_GUEST_CPU
    xxemul *cpu = guest_cpu(ui->guest);
#else
    xxemul *cpu = NULL;
#endif
    source.file_size = cpu ? retro_disasm_space(cpu) : 1;
#ifdef CX_RETRO_GUEST_CPU
    if (cpu) {
        retro_disasm_line lines[DISASM_BEFORE + 1];
        if (retro_disasm_window(cpu, DISASM_BEFORE, 0, lines, DISASM_BEFORE + 1)) source.initial_offset = lines[0].address;
    }
#endif
    snprintf(title, sizeof(title), "%s", cpu ? retro_disasm_mode_name(cpu) : "No native CPU state for this guest");
    guest_unlock(ui);
    source.path = ui->program.path ? ui->program.path : "";
    source.description = title;
    source.mode_names = modes;
    source.mode_count = 1;
    source.load = disasm_load;
    source.user = ui;
    if (xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME " - Disassembly", (xxwidgets_rect){4, 4, 108, 32}, &ui->disasm_window) != XXWIDGETS_OK ||
        xxwidgets_window_set_minimum_size(ui->disasm_window, DISASM_MIN_COLUMNS, DISASM_MIN_ROWS) != XXWIDGETS_OK ||
        xxwidgets_disasm_browser_create(ui->disasm_window, (xxwidgets_rect){1, 1, 106, 30}, &source, &ui->disasm) != XXWIDGETS_OK) {
        disasm_close(ui);
        return 0;
    }
    ui->disasm_refresh = 1;
    return 1;
}

#ifdef CX_RETRO_GUEST_CPU
/* Compares the rows the Disassembly window shows with the shared view decoder. */
static int disasm_verify(retro_window *ui, size_t *rows)
{
    retro_disasm_line lines[DISASM_PAGE_ROWS];
    size_t count, shown = ui->disasm ? xxwidgets_disasm_browser_count(ui->disasm) : 0;
    int ok = shown != 0;
    *rows = shown;
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    count = cpu ? retro_disasm_window(cpu, DISASM_BEFORE, DISASM_PAGE_ROWS - DISASM_BEFORE - 1, lines, DISASM_PAGE_ROWS) : 0;
    guest_unlock(ui);
    for (size_t i = 0; ok && i < shown && i < count; ++i) {
        xxwidgets_disasm_record record;
        ok = xxwidgets_disasm_browser_get_record(ui->disasm, i, &record) == XXWIDGETS_OK && record.address == lines[i].address &&
             record.size == lines[i].size && !strcmp(record.instruction, lines[i].text) &&
             (strstr(record.comment, "<- current") != NULL) == (lines[i].current != 0);
    }
    return ok;
}
#endif

/* --disasm-file: open the window at the stop point and save the same view. */
static int disasm_save(retro_window *ui)
{
    size_t rows = 0;
    int ok;
    ui->disasm_saved = 1;
    if (!disasm_open(ui)) return 0;
    disasm_refresh(ui);
    guest_lock(ui);
    ok = retro_disasm_write_view(ui->guest, CX_RETRO_NAME, ui->options->disasm_path);
    guest_unlock(ui);
#ifdef CX_RETRO_GUEST_CPU
    if (ok) {
        int verified = disasm_verify(ui, &rows);
        FILE *file = fopen(ui->options->disasm_path, "ab");
        ok = file && fprintf(file, "; Disassembly window rows: %zu, %s\n", rows, verified ? "match" : "MISMATCH") > 0;
        if (file && fclose(file) != 0) ok = 0;
        ok = ok && verified;
    }
#else
    (void)rows;
#endif
    return ok;
}

static void update_guest_status(retro_window *ui)
{
    char error[512] = {0};
    int exit_code = 0;
    guest_lock(ui);
    guest_result state = ui->state;
    if (state == ui->shown_state) {
        guest_unlock(ui);
        return;
    }
    if (state == GUEST_FAILED) {
        const char *message = ui->limit_reached ? "Guest instruction limit reached" : guest_error(ui->guest);
        snprintf(error, sizeof(error), "%s", message);
    } else if (state == GUEST_EXITED) {
        exit_code = guest_exit_code(ui->guest);
    }
    guest_unlock(ui);
    ui->shown_state = state;
    if (state == GUEST_FAILED) {
        ui->result = 2;
        status(ui, error);
    } else if (state == GUEST_EXITED) {
        char message[64];
        ui->result = exit_code;
        snprintf(message, sizeof(message), "Guest exited with status %d", ui->result);
        status(ui, message);
    } else {
        running_status(ui);
    }
    if (state >= GUEST_EXITED) {
        release_input(ui);
        (void)configure_input(ui);
        xxwidgets_widget_set_enabled(ui->pause, 0);
        ui->menu_dirty = 1;
        ui->disasm_refresh = 1;
        if (ui->options->disasm_path && !ui->disasm_saved && !disasm_save(ui)) {
            fprintf(stderr, CX_RETRO_NAME ": cannot save the Disassembly view to '%s'\n", ui->options->disasm_path);
            ui->result = 2;
        }
        if (ui->options->smoke) ui->closed = 1;
    }
}

#ifdef CX_DOS_AUDIO_WORKER
static unsigned __stdcall run_worker(void *context)
{
    retro_window *ui = context;
    retro_worker *worker = &ui->worker;
    retro_audio *audio = retro_audio_create();
    worker->audio_ready = audio != NULL;
    SetEvent(worker->ready);
    if (!audio) return 0;

    int paused = 0;
    for (;;) {
        DWORD wait_ms = INFINITE;
        EnterCriticalSection(&worker->guest_lock);
        if (worker->stop) {
            LeaveCriticalSection(&worker->guest_lock);
            break;
        }
        if (worker->reset_audio) {
            retro_audio_drop(audio);
            worker->reset_audio = 0;
            paused = 0;
        }
        if (paused != ui->paused) {
            paused = ui->paused;
            retro_audio_pause(audio, paused);
        }
        /* With PC speaker sound off the UI thread runs the guest unpaced by audio. */
        if (ui->guest && !paused && ui->program.enable_audio) {
            if (ui->state <= GUEST_WAITING) {
                size_t batch = retro_audio_step_limit(audio, guest_batch(ui, 8192u));
                if (batch) {
                    uint64_t executed = advance_guest(ui, batch);
                    if (ui->state == GUEST_WAITING && executed < batch)
                        guest_audio_idle(ui->guest, batch - (size_t)executed);
                }
            }
            retro_audio_pump(audio, ui->guest, ui->state >= GUEST_EXITED);
            wait_ms = ui->state <= GUEST_WAITING ? (retro_audio_needs_work(audio) ? 0u : 4u) : 16u;
        }
        LeaveCriticalSection(&worker->guest_lock);
        WaitForSingleObject(worker->wake, wait_ms);
    }
    retro_audio_destroy(audio);
    return 0;
}

static void close_worker_handles(retro_worker *worker)
{
    if (worker->thread) CloseHandle(worker->thread);
    if (worker->wake) CloseHandle(worker->wake);
    if (worker->ready) CloseHandle(worker->ready);
    DeleteCriticalSection(&worker->guest_lock);
    worker->thread = worker->wake = worker->ready = NULL;
}

static int start_worker(retro_window *ui)
{
    retro_worker *worker = &ui->worker;
    InitializeCriticalSection(&worker->guest_lock);
    worker->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    worker->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (worker->wake && worker->ready) {
        worker->thread = (HANDLE)_beginthreadex(NULL, 0, run_worker, ui, 0, NULL);
        if (worker->thread) {
            WaitForSingleObject(worker->ready, INFINITE);
            if (worker->audio_ready) return 1;
            WaitForSingleObject(worker->thread, INFINITE);
        }
    }
    close_worker_handles(worker);
    return 0;
}

static void stop_worker(retro_window *ui)
{
    retro_worker *worker = &ui->worker;
    if (!worker->thread) return;
    guest_lock(ui);
    worker->stop = 1;
    guest_unlock(ui);
    wake_guest(ui);
    WaitForSingleObject(worker->thread, INFINITE);
    close_worker_handles(worker);
}
#endif


static void toggle_pause(retro_window *ui)
{
    if (ui->shown_state > GUEST_WAITING) return;
    release_input(ui);
    guest_lock(ui);
    if (!ui->guest || ui->state > GUEST_WAITING) {
        guest_unlock(ui);
        return;
    }
    int paused = ui->paused = !ui->paused;
    guest_unlock(ui);
    wake_guest(ui);
    (void)configure_input(ui);
    xxwidgets_widget_set_text(ui->pause, paused ? "Resume" : "Pause");
    if (paused) status(ui, "Paused");
    else running_status(ui);
    if (paused) ui->disasm_refresh = 1;
}

/* Start or stop the instruction trace from the toolbar. Running the trace needs
 * no guest restart: the shared run loop (retro_trace_run) traces whenever the
 * trace is open, so this only opens/closes it under the guest lock. */
static void toggle_trace(retro_window *ui)
{
    if (ui->trace.enabled) {
        guest_lock(ui);
        retro_trace_close(&ui->trace);
        guest_unlock(ui);
        xxwidgets_widget_set_text(ui->trace_button, "Trace");
        status(ui, ui->trace.failed ? "Trace stopped (write error)" : "Trace stopped");
        return;
    }
    char *path = NULL;
    int accepted = 0;
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_SAVE,
                                                    "Save instruction trace", "trace.txt", &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) {
        free(path);
        return;
    }
    char error[512] = {0};
    guest_lock(ui);
    int ok = retro_trace_open(&ui->trace, UINT64_MAX, path, error, sizeof(error));
    if (ok) ui->trace.registers = 1;  /* the GUI trace always includes the register file */
    guest_unlock(ui);
    free(path);
    if (!ok) {
        status(ui, error);
        return;
    }
    xxwidgets_widget_set_text(ui->trace_button, "Stop Trace");
    status(ui, "Tracing instructions to the chosen file");
}

#ifdef CX_NATIVE_ANDROID
static void native_trace_hook(void *context, xxemul *cpu)
{
    (void)retro_trace_instruction((retro_trace *)context, cpu);
}
#endif

#ifdef CX_HAS_DISK_IMAGES
/* Pick a disk image, assign it the next free drive letter (A, B for floppies,
 * then D onward, never C: which models the host working directory), and (re)start
 * the guest so the mount takes effect. Mounts apply only at guest start. */
static void mount_image(retro_window *ui)
{
    static const char letters[] = "ABDEFGHIJKLMNOPQRSTUVWXYZ";
    char *path = NULL;
    int accepted = 0;
    char message[600];
    size_t slot = ui->program.image_count;
    char drive;
    if (slot >= GUEST_MAX_IMAGE_MOUNTS || slot >= sizeof(letters) - 1u) {
        status(ui, "No free drive letter for another image");
        return;
    }
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN,
                                                    "Mount disk image", NULL, &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) {
        free(path);
        return;
    }
    drive = letters[slot];
    ui->image_paths[slot] = path;
    ui->program.images[slot].drive = drive;
    ui->program.images[slot].path = path;
    ui->program.images[slot].writable = 1;
    ui->program.image_count = slot + 1u;
    if (ui->program.path) {
        snprintf(message, sizeof(message), "Mounted %s as %c: (restarting guest)", path, drive);
        status(ui, message);
        start_guest(ui, NULL, NULL);
    } else {
        snprintf(message, sizeof(message), "%s will mount as %c: when a program is opened", path, drive);
        status(ui, message);
    }
}
#endif

#ifdef CX_RETRO_SAVE_STATE
/* Write the machine state of the loaded guest to path. The guest lock keeps the
 * audio worker from stepping the machine meanwhile. Fills message on failure. */
static int save_state_to(retro_window *ui, const char *path, char *message, size_t message_size)
{
    char detail[512] = {0};
    xxemul_status saved = XXEMUL_STATUS_INVALID_ARGUMENT;
    guest_lock(ui);
    if (ui->guest) saved = guest_save_state(ui->guest, path, detail, sizeof(detail));
    guest_unlock(ui);
    if (saved == XXEMUL_STATUS_OK) return 1;
    snprintf(message, message_size, "Cannot save the machine state. %.400s",
             !ui->guest ? "No guest is loaded" : detail[0] ? detail : xxemul_status_string(saved));
    return 0;
}

/* Replace the machine of the loaded guest with the state in path and let it run
 * on from there. A failed load changes nothing: the guest keeps running. */
static int load_state_from(retro_window *ui, const char *path, char *message, size_t message_size)
{
    char detail[512] = {0};
    xxemul_status loaded = XXEMUL_STATUS_INVALID_ARGUMENT;
    release_input(ui);
    guest_lock(ui);
    if (ui->guest) loaded = guest_load_state(ui->guest, path, detail, sizeof(detail));
    if (loaded == XXEMUL_STATUS_OK) {
        /* The restored machine may be anywhere, also past a guest exit: run it again. */
        ui->state = ui->shown_state = GUEST_RUNNING;
        ui->remaining = ui->options->max_steps;
        ui->limit_reached = 0;
        ui->result = 0;
        ui->dirty = 1;
        ui->force_present = 1;
#ifdef CX_DOS_AUDIO_WORKER
        ui->worker.reset_audio = 1;
#endif
    }
    guest_unlock(ui);
    if (loaded != XXEMUL_STATUS_OK) {
        snprintf(message, message_size, "Cannot load the machine state. %.400s",
                 !ui->guest ? "No guest is loaded" : detail[0] ? detail : xxemul_status_string(loaded));
        return 0;
    }
    wake_guest(ui);
    (void)configure_input(ui);
    xxwidgets_widget_set_text(ui->pause, ui->paused ? "Resume" : "Pause");
    xxwidgets_widget_set_enabled(ui->pause, 1);
    ui->disasm_refresh = 1;
    ui->disasm_saved = 0;
    ui->menu_dirty = 1;
    return 1;
}

/* File > Save State... / Load State... (Ctrl+Alt+S / Ctrl+Alt+L): pick the
 * state file, defaulting to one beside the program. */
static void state_dialog(retro_window *ui, int saving)
{
    char message[600];
    char *path = NULL, *suggested = NULL;
    int accepted = 0;
    if (!ui->guest) {
        status(ui, saving ? "Open a guest program before saving its state" : "Open a guest program before loading a state");
        return;
    }
    if (ui->program.path) {
        size_t size = strlen(ui->program.path) + 8u;
        suggested = malloc(size);
        if (suggested) snprintf(suggested, size, "%s.xst", ui->program.path);
    }
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, saving ? XXWIDGETS_FILE_DIALOG_SAVE : XXWIDGETS_FILE_DIALOG_OPEN,
                                                    saving ? "Save machine state" : "Load machine state",
                                                    suggested ? suggested : "state.xst", &path, &accepted);
    free(suggested);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) {
        free(path);
        return;
    }
    if (saving ? save_state_to(ui, path, message, sizeof(message)) : load_state_from(ui, path, message, sizeof(message)))
        snprintf(message, sizeof(message), saving ? "Machine state saved to %.500s" : "Machine state loaded from %.500s", path);
    status(ui, message);
    free(path);
}
#endif

/* Smoke-test geometry check: the canvas and every toolbar control must sit
 * inside the client area with no two controls overlapping. Catches layout
 * regressions such as a control left unplaced at its creation rect. */
static int smoke_frame(xxwidgets_widget *widget, int cw, int ch, xxwidgets_rect *out)
{
    if (xxwidgets_widget_get_native_frame(widget, out) != XXWIDGETS_OK) return 0;
    return out->width > 0 && out->height > 0 && out->x >= 0 && out->y >= 0 &&
           out->x + out->width <= cw && out->y + out->height <= ch;
}

static int smoke_overlap(xxwidgets_rect a, xxwidgets_rect b)
{
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

/* Toggle fullscreen on then off and confirm the client area grows to cover the
 * monitor and returns to its exact prior size. A backend without fullscreen
 * (UNAVAILABLE, e.g. the terminal) passes without the toggle. */
static int smoke_check_fullscreen(retro_window *ui)
{
    int w0, h0, w1, h1, w2, h2;
    xxwidgets_status s;
    if (xxwidgets_window_get_client_size(ui->window, &w0, &h0) != XXWIDGETS_OK) return 0;
    s = xxwidgets_window_set_fullscreen(ui->window, 1);
    if (s == XXWIDGETS_UNAVAILABLE) return 1;
    if (s != XXWIDGETS_OK) return 0;
    if (xxwidgets_window_get_client_size(ui->window, &w1, &h1) != XXWIDGETS_OK) return 0;
    if (w1 < w0 || h1 < h0) return 0; /* fullscreen must not shrink the client */
    if (xxwidgets_window_set_fullscreen(ui->window, 0) != XXWIDGETS_OK) return 0;
    if (xxwidgets_window_get_client_size(ui->window, &w2, &h2) != XXWIDGETS_OK) return 0;
    return w2 == w0 && h2 == h0; /* restored to the exact prior client size */
}

static int smoke_check_controls(retro_window *ui)
{
    xxwidgets_widget *row[6];
    xxwidgets_rect frames[6], canvas;
    int cw, ch;
    size_t count = 0, i, j;
    if (xxwidgets_window_get_client_size(ui->window, &cw, &ch) != XXWIDGETS_OK) return 0;
    if (!smoke_frame(ui->canvas, cw, ch, &canvas) || canvas.width < GUEST_VGA_WIDTH || canvas.height < GUEST_VGA_HEIGHT) return 0;
    row[count++] = ui->open;
    row[count++] = ui->restart;
    row[count++] = ui->pause;
    row[count++] = ui->disasm_button;
    row[count++] = ui->trace_button;
    row[count++] = ui->args_edit;
    for (i = 0; i < count; ++i)
        if (!smoke_frame(row[i], cw, ch, &frames[i])) return 0;
    for (i = 0; i < count; ++i)
        for (j = i + 1; j < count; ++j)
            if (smoke_overlap(frames[i], frames[j])) return 0;
    return 1;
}

/* ---------------------------------------------------------------- Options dialog */

/* Options > CPU speed. DOSBox-style pacing target in guest instructions per
 * millisecond; 0 runs as fast as the host allows (the default, unchanged
 * behaviour). Honoured by the GUI run loop below, like --cycles on the CLI. */
static const size_t cycles_values[] = {0u, 100000u, 50000u, 20000u, 10000u, 5000u, 3000u, 1000u};
static const char *const cycles_labels[] = {"Maximum (full speed)", "100000", "50000", "20000", "10000", "5000", "3000", "1000"};
enum { CYCLES_COUNT = 8 };

static int cycles_catalog_index(size_t cycles)
{
    for (int i = 0; i < CYCLES_COUNT; ++i)
        if (cycles_values[i] == cycles) return i;
    return 0;
}

/* Monotonic millisecond clock and sleep for the GUI run loop's cycle pacing
 * (a GUI-local copy of the terminal frontend's helpers). */
static uint64_t retro_gui_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static void retro_gui_sleep_ms(unsigned milliseconds)
{
    if (!milliseconds) return;
#ifdef _WIN32
    Sleep(milliseconds);
#else
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000u;
    delay.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    nanosleep(&delay, NULL);
#endif
}

#ifdef CX_RETRO_DOS
/* Options > Memory (DOS). Conventional memory the machine reports and makes
 * available to programs; 0 keeps the 640 KiB default. Smaller sizes help a few
 * older programs that misbehave with a full 640 KiB free. */
static const int ram_values[] = {0, 600, 580, 560, 512};
static const char *const ram_labels[] = {"640 KB (default)", "600 KB", "580 KB", "560 KB", "512 KB"};
enum { RAM_COUNT = 5 };

static int ram_catalog_index(int kib)
{
    for (int i = 0; i < RAM_COUNT; ++i)
        if (ram_values[i] == kib) return i;
    return 0;
}

static const char *const adapter_names[] = {"CGA", "EGA", "VGA"};
static const int adapter_values[] = {XXEMUL_VIDEO_ADAPTER_CGA, XXEMUL_VIDEO_ADAPTER_EGA, XXEMUL_VIDEO_ADAPTER_VGA};
enum { ADAPTER_COUNT = 3 };

static int adapter_index(int adapter)
{
    for (int i = 0; i < ADAPTER_COUNT; ++i)
        if (adapter_values[i] == adapter) return i;
    return -1;
}
#endif

/* One "key=value" setting, as stored in the options file: cpu=<cdisasm id>,
 * adapter=cga|ega|vga, sound=0|1. Unknown keys and bad values are ignored. */
static void settings_parse(retro_settings *settings, const char *text)
{
    if (!strncmp(text, "cpu=", 4)) {
        char *end = NULL;
        unsigned long id = strtoul(text + 4, &end, 0);
        if (end != text + 4 && !*end && id <= UINT32_MAX) settings->cpu_id = (uint32_t)id;
    } else if (!strncmp(text, "sound=", 6)) {
        if ((text[6] == '0' || text[6] == '1') && !text[7]) settings->sound = text[6] - '0';
    } else if (!strncmp(text, "cycles=", 7)) {
        if (!strcmp(text + 7, "max")) settings->cycles = 0u;
        else {
            char *end = NULL;
            unsigned long value = strtoul(text + 7, &end, 10);
            if (end != text + 7 && !*end) settings->cycles = (size_t)value;
        }
#ifdef CX_RETRO_DOS
    } else if (!strncmp(text, "ram=", 4)) {
        char *end = NULL;
        long value = strtol(text + 4, &end, 10);
        if (end != text + 4 && !*end && value >= 0 && value <= 640) settings->ram_kib = (int)value;
    } else if (!strncmp(text, "adapter=", 8)) {
        for (int i = 0; i < ADAPTER_COUNT; ++i) {
            const char *name = adapter_names[i], *value = text + 8;
            while (*name && *value && (*name | 0x20) == (*value | 0x20)) ++name, ++value;
            if (!*name && !*value) settings->adapter = adapter_values[i];
        }
#endif
    }
}

#ifdef CX_RETRO_RECENT
static void settings_load(retro_window *ui)
{
    char path[600], line[128];
    FILE *file;
    if (!config_path(path, sizeof(path), "options")) return;
    file = fopen(path, "r");
    if (!file) return;
    while (fgets(line, sizeof(line), file)) {
        size_t length = strlen(line);
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r' || line[length - 1] == ' ')) line[--length] = '\0';
        settings_parse(&ui->settings, line);
    }
    fclose(file);
}

static void settings_save(const retro_window *ui)
{
    char path[600];
    FILE *file;
    if (!config_path(path, sizeof(path), "options")) return;
    file = fopen(path, "w");
    if (!file) return;
    if (ui->settings.cpu_id) fprintf(file, "cpu=%lu\n", (unsigned long)ui->settings.cpu_id);
    fprintf(file, "cycles=%zu\n", ui->settings.cycles);
#ifdef CX_RETRO_DOS
    if (adapter_index(ui->settings.adapter) >= 0) fprintf(file, "adapter=%s\n", adapter_names[adapter_index(ui->settings.adapter)]);
    fprintf(file, "sound=%d\n", ui->settings.sound != 0);
    if (ui->settings.ram_kib > 0) fprintf(file, "ram=%d\n", ui->settings.ram_kib);
#endif
    fclose(file);
}
#endif

#ifdef CX_RETRO_DOS
/* PC speaker sound needs the audio worker (a host audio device). */
static int sound_available(const retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    return ui->worker.thread != NULL;
#else
    (void)ui;
    return 0;
#endif
}
#endif

static int worker_runs_guest(const retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    return ui->worker.thread && ui->program.enable_audio;
#else
    (void)ui;
    return 0;
#endif
}

/* Copy the settings a backend honors at guest_open into the guest options.
 * The CPU model is applied by start_guest (apply_cpu). */
static void settings_to_program(retro_window *ui)
{
#ifdef CX_RETRO_DOS
    guest_lock(ui);
    ui->program.video_adapter_set = adapter_index(ui->settings.adapter) >= 0;
    ui->program.video_adapter = ui->program.video_adapter_set ? ui->settings.adapter : 0;
    ui->program.enable_audio = ui->settings.sound && sound_available(ui);
    ui->program.conventional_kib_set = ui->settings.ram_kib > 0;
    ui->program.conventional_kib = (uint16_t)(ui->settings.ram_kib > 0 ? ui->settings.ram_kib : 0);
    guest_unlock(ui);
#else
    (void)ui;
#endif
}

static int options_add(retro_window *ui, retro_options_dialog *dialog, xxwidgets_kind kind, const char *text,
                       xxwidgets_rect frame, xxwidgets_widget **out)
{
    xxwidgets_widget *widget = NULL;
    if (dialog->control_count >= OPTIONS_MAX_CONTROLS) return 0;
    if (xxwidgets_widget_create(ui->app, dialog->window, kind, text, (xxwidgets_rect){1, (int)dialog->control_count, 20, 1}, &widget) != XXWIDGETS_OK ||
        xxwidgets_widget_set_frame(widget, frame) != XXWIDGETS_OK) return 0;
    dialog->controls[dialog->control_count++] = widget;
    if (out) *out = widget;
    return 1;
}

/* Build the Options window: section titles on the left margin, their controls
 * indented below, then the note and OK / Cancel. Sections that do not apply to
 * this emulator are left out and the window is sized to what remains. */
static int options_build(retro_window *ui, retro_options_dialog *dialog, int hidden)
{
    enum { WIDTH = 440, LEFT = 16, INDENT = 28, FIELD = 176, ROW = 26, TITLE = 20, GAP = 14, BUTTON = 92 };
    const char *labels[OPTIONS_MAX_CPUS];
    uint32_t current = 0;
    xxemul_arch arch = ui->cpu_arch;
    int y = 12, can_choose = 0, field_width = WIDTH - LEFT - FIELD;
    xxwidgets_status created;

#ifdef CX_RETRO_GUEST_CPU
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    if (cpu) {
        arch = xxemul_get_arch(cpu);
        current = xxemul_get_cpu(cpu);
    }
    guest_unlock(ui);
    can_choose = 1;
#endif
    if (!current) current = ui->settings.cpu_id;
    dialog->cpu_count = arch ? xxemul_cpu_catalog(arch, &dialog->cpus) : 0u;
    if (dialog->cpu_count > OPTIONS_MAX_CPUS) dialog->cpu_count = OPTIONS_MAX_CPUS;
    dialog->cpu_index = -1;
    for (size_t i = 0; i < dialog->cpu_count; ++i) {
        labels[i] = dialog->cpus[i].name;
        if (dialog->cpus[i].cpu_id == current) dialog->cpu_index = (int)i;
    }

    /* A smoke test keeps the window off the screen. */
    xxwidgets_app_set_create_hidden(ui->app, hidden);
    created = xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME " - Options", (xxwidgets_rect){8, 5, 56, 16}, &dialog->window);
    xxwidgets_app_set_create_hidden(ui->app, 0);
    if (created != XXWIDGETS_OK) return 0;

    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "CPU", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Model:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->cpu_combo)) return 0;
    if (dialog->cpu_count) {
        if (xxwidgets_combobox_set_items(dialog->cpu_combo, labels, dialog->cpu_count) != XXWIDGETS_OK ||
            xxwidgets_widget_set_value(dialog->cpu_combo, dialog->cpu_index) != XXWIDGETS_OK) return 0;
    } else {
        static const char *const none[] = {"Open a program to list its CPU models"};
        if (xxwidgets_combobox_set_items(dialog->cpu_combo, none, 1) != XXWIDGETS_OK) return 0;
    }
    /* A single model, or a backend whose CPU core is not exposed, is shown for information. */
    xxwidgets_widget_set_enabled(dialog->cpu_combo, can_choose && dialog->cpu_count > 1);
    y += ROW + 4;
    /* CPU speed (pacing). Applies to every emulator; takes effect live. */
    dialog->cycles_index = cycles_catalog_index(ui->settings.cycles);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Speed:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->cycles_combo) ||
        xxwidgets_combobox_set_items(dialog->cycles_combo, cycles_labels, CYCLES_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->cycles_combo, dialog->cycles_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;

#ifdef CX_RETRO_DOS
    {
        xxemul_machine_profile profile;
        int adapter = ui->settings.adapter;
#ifdef CX_RETRO_GUEST_CPU
        guest_lock(ui);
        if (ui->guest && xxemul_get_machine_profile(guest_cpu(ui->guest), &profile) == XXEMUL_STATUS_OK) adapter = (int)profile.video_adapter;
        guest_unlock(ui);
#endif
        if (adapter < 0) {
            xxemul_machine_profile_default(&profile);
            adapter = (int)profile.video_adapter;
        }
        dialog->adapter_index = adapter_index(adapter);
        dialog->sound = ui->settings.sound != 0;
    }
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Display", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Graphics adapter:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->adapter_combo) ||
        xxwidgets_combobox_set_items(dialog->adapter_combo, adapter_names, ADAPTER_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->adapter_combo, dialog->adapter_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Sound", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_CHECKBOX, "PC speaker sound", (xxwidgets_rect){INDENT, y, WIDTH - LEFT - INDENT, ROW}, &dialog->sound_check) ||
        xxwidgets_widget_set_value(dialog->sound_check, dialog->sound) != XXWIDGETS_OK) return 0;
    xxwidgets_widget_set_enabled(dialog->sound_check, sound_available(ui));
    y += ROW + GAP;
    /* Memory: conventional RAM the DOS machine offers (<= 640 KiB). */
    dialog->ram_index = ram_catalog_index(ui->settings.ram_kib);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Memory", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Conventional:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->ram_combo) ||
        xxwidgets_combobox_set_items(dialog->ram_combo, ram_labels, RAM_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->ram_combo, dialog->ram_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;
#endif

    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Changes restart the running program.", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_BUTTON, "OK", (xxwidgets_rect){WIDTH - LEFT - 2 * BUTTON - 8, y, BUTTON, ROW}, &dialog->ok) ||
        !options_add(ui, dialog, XXWIDGETS_BUTTON, "Cancel", (xxwidgets_rect){WIDTH - LEFT - BUTTON, y, BUTTON, ROW}, &dialog->cancel)) return 0;
    y += ROW + 12;
    return xxwidgets_window_set_minimum_frame(dialog->window, WIDTH, y) == XXWIDGETS_OK &&
           xxwidgets_widget_set_frame(dialog->window, (xxwidgets_rect){0, 0, WIDTH, y}) == XXWIDGETS_OK;
}

/* Take over what OK accepted; a changed setting restarts the guest, the only
 * point where a CPU model, a display adapter or the sound device can change. */
static void options_accept(retro_window *ui, const retro_options_dialog *dialog, int cpu_index, int cycles_index,
                           int adapter, int sound, int ram)
{
    int changed = 0;      /* needs a guest restart (CPU, adapter, sound, RAM). */
    int soft_changed = 0; /* persisted but applied live (CPU speed). */
    if (cpu_index >= 0 && (size_t)cpu_index < dialog->cpu_count && cpu_index != dialog->cpu_index) {
        ui->settings.cpu_id = dialog->cpus[cpu_index].cpu_id;
        changed = 1;
    }
    if (cycles_index >= 0 && cycles_index < CYCLES_COUNT && cycles_values[cycles_index] != ui->settings.cycles) {
        ui->settings.cycles = cycles_values[cycles_index];
        soft_changed = 1;
    }
#ifdef CX_RETRO_DOS
    if (adapter >= 0 && adapter < ADAPTER_COUNT && adapter != dialog->adapter_index) {
        ui->settings.adapter = adapter_values[adapter];
        changed = 1;
    }
    if ((sound != 0) != dialog->sound) {
        ui->settings.sound = sound != 0;
        changed = 1;
    }
    if (ram >= 0 && ram < RAM_COUNT && ram_values[ram] != ui->settings.ram_kib) {
        ui->settings.ram_kib = ram_values[ram];
        changed = 1;
    }
#else
    (void)adapter;
    (void)sound;
    (void)ram;
#endif
    if (!changed && !soft_changed) return;
#ifdef CX_RETRO_RECENT
    if (!ui->options->smoke) settings_save(ui);
#endif
    if (!changed) return; /* CPU speed alone: the run loop reads it live, no restart. */
    settings_to_program(ui);
    if (ui->program.path) start_guest(ui, NULL, NULL);
    else status(ui, "The new options apply when a program is opened");
}

static void options_destroy(retro_window *ui, retro_options_dialog *dialog, int modal)
{
    ui->dialog = NULL;
    if (!dialog->window) return;
    if (modal) (void)xxwidgets_window_set_modality(dialog->window, NULL, XXWIDGETS_MODELESS);
    (void)xxwidgets_widget_destroy(dialog->window);
}

/* Tools > Options: modal over the emulator window; the settings change only on OK. */
static int options_dialog(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    int cpu_index = -1, cycles_index = -1, adapter = -1, sound = 0, ram = -1, modal = 0, ok;
    release_input(ui);
    ui->dialog = &dialog;
    ok = options_build(ui, &dialog, 0) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK);
    if (ok) (void)xxwidgets_widget_focus(dialog.ok);
    while (ok && !dialog.done) {
        ok = xxwidgets_app_poll(ui->app, 30) == XXWIDGETS_OK;
        if (ok) (void)refresh(ui); /* the guest display stays live behind the dialog */
    }
    if (ok && dialog.accepted) {
        (void)xxwidgets_widget_get_value(dialog.cpu_combo, &cpu_index);
        if (dialog.cycles_combo) (void)xxwidgets_widget_get_value(dialog.cycles_combo, &cycles_index);
        if (dialog.adapter_combo) (void)xxwidgets_widget_get_value(dialog.adapter_combo, &adapter);
        if (dialog.sound_check) (void)xxwidgets_widget_get_value(dialog.sound_check, &sound);
        if (dialog.ram_combo) (void)xxwidgets_widget_get_value(dialog.ram_combo, &ram);
    }
    options_destroy(ui, &dialog, modal);
    if (!ok) status(ui, "Cannot show the Options window");
    else if (dialog.accepted) options_accept(ui, &dialog, cpu_index, cycles_index, adapter, sound, ram);
    return ok;
}

/* Smoke test of the Options dialog: build it off screen, modal as in use,
 * and check that every section this emulator has is there, with each control
 * inside the window, none overlapping, and the lists filled and preselected.
 * It then closes as Cancel does. The environment variable
 * CX_RETRO_SMOKE_OPTIONS scripts the OK path instead: space-separated
 * "cpu=<id>", "adapter=cga|ega|vga" and "sound=0|1" are entered into the
 * controls and accepted (which restarts the guest), and "list" prints the
 * dialog's contents to stderr. Nothing is persisted in a smoke test. */
static int smoke_check_options(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    xxwidgets_rect frames[OPTIONS_MAX_CONTROLS];
    const char *script = getenv("CX_RETRO_SMOKE_OPTIONS");
    retro_settings wanted = {0};
    int cw = 0, ch = 0, cpu_index = -1, cycles_index = -1, adapter = -1, sound = 0, ram = -1, modal = 0, accept = 0, list = 0, ok;
    wanted.cycles = (size_t)-1; /* sentinel: the script did not request a CPU speed */
    wanted.adapter = -1;
    wanted.sound = -1;
    wanted.ram_kib = -1;
    ui->dialog = &dialog;
    ok = options_build(ui, &dialog, 1) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK) &&
         xxwidgets_app_poll(ui->app, 0) == XXWIDGETS_OK && !dialog.done &&
         xxwidgets_window_get_client_size(dialog.window, &cw, &ch) == XXWIDGETS_OK;
    for (size_t i = 0; ok && i < dialog.control_count; ++i) ok = smoke_frame(dialog.controls[i], cw, ch, &frames[i]);
    for (size_t i = 0; ok && i < dialog.control_count; ++i)
        for (size_t j = i + 1; ok && j < dialog.control_count; ++j) ok = !smoke_overlap(frames[i], frames[j]);
    /* CPU section: the list is the engine's catalog and the running CPU is selected. */
    ok = ok && dialog.ok && dialog.cancel && dialog.cpu_combo &&
         xxwidgets_combobox_count(dialog.cpu_combo) == (dialog.cpu_count ? dialog.cpu_count : 1u) &&
         xxwidgets_widget_get_value(dialog.cpu_combo, &cpu_index) == XXWIDGETS_OK && cpu_index == (dialog.cpu_count ? dialog.cpu_index : 0);
    if (RETRO_DEFAULT_ARCH) ok = ok && dialog.cpu_count >= 1u;
#ifdef CX_RETRO_GUEST_CPU
    if (ui->guest) ok = ok && dialog.cpu_index >= 0;
#endif
    /* CPU speed: present in every emulator, the full catalog, preselected. */
    ok = ok && dialog.cycles_combo &&
         xxwidgets_combobox_count(dialog.cycles_combo) == (size_t)CYCLES_COUNT &&
         xxwidgets_widget_get_value(dialog.cycles_combo, &cycles_index) == XXWIDGETS_OK && cycles_index == dialog.cycles_index;
#ifdef CX_RETRO_DOS
    ok = ok && dialog.adapter_combo && dialog.sound_check && dialog.ram_combo && dialog.cpu_count > 1u &&
         xxwidgets_combobox_count(dialog.adapter_combo) == (size_t)ADAPTER_COUNT &&
         xxwidgets_widget_get_value(dialog.adapter_combo, &adapter) == XXWIDGETS_OK && adapter == dialog.adapter_index && adapter >= 0 &&
         xxwidgets_widget_get_value(dialog.sound_check, &sound) == XXWIDGETS_OK && sound == dialog.sound &&
         xxwidgets_combobox_count(dialog.ram_combo) == (size_t)RAM_COUNT &&
         xxwidgets_widget_get_value(dialog.ram_combo, &ram) == XXWIDGETS_OK && ram == dialog.ram_index;
#else
    ok = ok && !dialog.adapter_combo && !dialog.sound_check && !dialog.ram_combo;
#endif
    if (ok && script) {
        char text[256], *token = text;
        snprintf(text, sizeof(text), "%s", script);
        while (*token) {
            char *end = token;
            while (*end && *end != ' ') ++end;
            if (*end) *end++ = '\0';
            if (!strcmp(token, "list")) list = 1;
            else settings_parse(&wanted, token);
            token = end;
        }
        if (list) {
            fprintf(stderr, "Options dialog: %d x %d, %zu controls\n", cw, ch, dialog.control_count);
            for (size_t i = 0; i < dialog.cpu_count; ++i)
                fprintf(stderr, "  CPU %s%s (cpu=%lu)\n", (int)i == dialog.cpu_index ? "* " : "  ", dialog.cpus[i].name, (unsigned long)dialog.cpus[i].cpu_id);
            fprintf(stderr, "  CPU speed: %s\n", cycles_labels[dialog.cycles_index]);
#ifdef CX_RETRO_DOS
            for (int i = 0; i < ADAPTER_COUNT; ++i) fprintf(stderr, "  Adapter %s%s\n", i == dialog.adapter_index ? "* " : "  ", adapter_names[i]);
            fprintf(stderr, "  PC speaker sound: %s%s\n", dialog.sound ? "on" : "off", sound_available(ui) ? "" : " (no audio device in a smoke test)");
            fprintf(stderr, "  Conventional memory: %s\n", ram_labels[dialog.ram_index]);
#endif
        }
        if (wanted.cpu_id) {
            int index = -1;
            for (size_t i = 0; i < dialog.cpu_count; ++i)
                if (dialog.cpus[i].cpu_id == wanted.cpu_id) index = (int)i;
            ok = index >= 0 && xxwidgets_widget_set_value(dialog.cpu_combo, index) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.cycles != (size_t)-1) {
            ok = xxwidgets_widget_set_value(dialog.cycles_combo, cycles_catalog_index(wanted.cycles)) == XXWIDGETS_OK;
            accept = 1;
        }
#ifdef CX_RETRO_DOS
        if (ok && adapter_index(wanted.adapter) >= 0) {
            ok = xxwidgets_widget_set_value(dialog.adapter_combo, adapter_index(wanted.adapter)) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.sound >= 0) {
            ok = xxwidgets_widget_set_value(dialog.sound_check, wanted.sound) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.ram_kib >= 0) {
            ok = xxwidgets_widget_set_value(dialog.ram_combo, ram_catalog_index(wanted.ram_kib)) == XXWIDGETS_OK;
            accept = 1;
        }
#endif
        if (ok && accept) {
            ok = xxwidgets_widget_get_value(dialog.cpu_combo, &cpu_index) == XXWIDGETS_OK;
            if (ok && dialog.cycles_combo) ok = xxwidgets_widget_get_value(dialog.cycles_combo, &cycles_index) == XXWIDGETS_OK;
            if (ok && dialog.adapter_combo) ok = xxwidgets_widget_get_value(dialog.adapter_combo, &adapter) == XXWIDGETS_OK;
            if (ok && dialog.sound_check) ok = xxwidgets_widget_get_value(dialog.sound_check, &sound) == XXWIDGETS_OK;
            if (ok && dialog.ram_combo) ok = xxwidgets_widget_get_value(dialog.ram_combo, &ram) == XXWIDGETS_OK;
        }
    }
    options_destroy(ui, &dialog, modal);
    if (ok && accept) {
        options_accept(ui, &dialog, cpu_index, cycles_index, adapter, sound, ram);
        if (list) {
#ifdef CX_RETRO_GUEST_CPU
            xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
            const char *name = cpu ? xxemul_cpu_name(xxemul_get_cpu(cpu)) : NULL;
            fprintf(stderr, "After OK: guest %s, CPU %s\n", ui->guest ? "restarted" : "not running", name ? name : "(unknown)");
#endif
#if defined(CX_RETRO_DOS) && defined(CX_RETRO_GUEST_CPU)
            xxemul_machine_profile profile;
            if (ui->guest && xxemul_get_machine_profile(guest_cpu(ui->guest), &profile) == XXEMUL_STATUS_OK && adapter_index((int)profile.video_adapter) >= 0)
                fprintf(stderr, "After OK: adapter %s\n", adapter_names[adapter_index((int)profile.video_adapter)]);
#endif
        }
    }
    return ok;
}

int retro_gui_run(const retro_options *options)
{
    retro_window ui = {0};
#ifdef CX_RETRO_SAVE_STATE
    int state_ready = 0; /* --save-state must not overwrite a state that --load-state failed to restore */
#endif
#ifdef CX_NATIVE_WINDOWS
    cxe_windows_ui *automation = NULL;
    cxe_windows_script *script = NULL;
    char script_error[512] = {0};
    int automation_failed = 0, script_complete = 0;
#endif
    ui.options = options;
    ui.program = options->guest;
    ui.program.enable_display = 1;
#ifdef CX_NATIVE_ANDROID
    ui.program.smoke_test = options->smoke;
#endif
    ui.result = 2;
    retro_screen_clear(&ui.screen);
    ui.devices = xxemul_devices_create();
    if (!ui.devices) goto done;
    ui.cpu_arch = RETRO_DEFAULT_ARCH;
    ui.settings.adapter = -1;
    ui.settings.sound = 1;
#ifdef CX_RETRO_DOS
    ui.program.enable_pointer = 1;
    ui.program.enable_audio = 0;
#endif
    xxwidgets_config config = {XXWIDGETS_BACKEND_NATIVE, dispatch, &ui};
    if (xxwidgets_app_create(&config, &ui.app) != XXWIDGETS_OK) goto done;
    if (xxwidgets_widget_create(ui.app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME, (xxwidgets_rect){0, 0, 84, 34}, &ui.window) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_CANVAS, "", (xxwidgets_rect){0, 0, 80, 25}, &ui.canvas) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Open", (xxwidgets_rect){1, 0, 10, 1}, &ui.open) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Restart", (xxwidgets_rect){12, 0, 10, 1}, &ui.restart) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Pause", (xxwidgets_rect){23, 0, 10, 1}, &ui.pause) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Disassembly", (xxwidgets_rect){34, 0, 12, 1}, &ui.disasm_button) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Trace", (xxwidgets_rect){47, 0, 10, 1}, &ui.trace_button) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_LABEL, "Open a guest program", (xxwidgets_rect){1, 28, 70, 1}, &ui.status) != XXWIDGETS_OK) goto done;
    /* Optional command-line arguments passed to the launched program (argv[1..]).
     * Disk-image mounting moved to the File menu (Mount Disk Image...). */
    if (xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_LABEL, "Args:", (xxwidgets_rect){58, 0, 5, 1}, &ui.args_label) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_EDIT, "", (xxwidgets_rect){63, 0, 20, 1}, &ui.args_edit) != XXWIDGETS_OK) goto done;
    int window_width = GUEST_VGA_WIDTH + 2 * MARGIN;
    int window_height = GUEST_VGA_HEIGHT + TOOLBAR_HEIGHT + STATUS_HEIGHT + MARGIN;
    if (xxwidgets_window_set_minimum_frame(ui.window, window_width, window_height) != XXWIDGETS_OK ||
        xxwidgets_widget_set_frame(ui.window, (xxwidgets_rect){0, 0, window_width, window_height}) != XXWIDGETS_OK ||
        setup_shortcuts(&ui) != XXWIDGETS_OK) goto done;
    place(&ui);
#ifdef CX_RETRO_RECENT
    if (!options->smoke) recent_load(&ui);
    if (!options->smoke) settings_load(&ui);
#endif
    if (!rebuild_menu(&ui) && options->smoke) goto done;
    if (options->smoke && !smoke_check_controls(&ui)) goto done;
    if (options->smoke && !smoke_check_fullscreen(&ui)) goto done;
    /* Marker (before the guest runs) so --smoke-test proves the fullscreen
     * self-check passed even when the guest then blocks or fails to load. */
    if (options->smoke) { fputs(CX_RETRO_NAME ": smoke-fullscreen OK\n", stderr); fflush(stderr); }
    xxwidgets_widget_set_enabled(ui.restart, ui.program.path != NULL);
    xxwidgets_widget_set_enabled(ui.pause, 0);
    xxwidgets_widget_set_enabled(ui.disasm_button, 0);
    xxwidgets_widget_set_enabled(ui.trace_button, 0);
    {
        char trace_error[512] = {0};
        if (!retro_trace_open(&ui.trace, options->trace_limit, options->trace_path, trace_error, sizeof(trace_error))) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", trace_error);
            goto done;
        }
    }
#ifdef CX_NATIVE_ANDROID
    if (ui.trace.enabled) {
        ui.program.native_trace = native_trace_hook;
        ui.program.native_trace_context = &ui.trace;
    }
#endif
#ifdef CX_NATIVE_WINDOWS
    if (options->ui_script_path) {
        script = cxe_windows_script_open(options->ui_script_path, options->script_options, script_error, sizeof(script_error));
        if (!script) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", script_error);
            goto done;
        }
        if (!cxe_windows_script_configure_arguments(script, &ui.program, script_error, sizeof(script_error))) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", script_error);
            goto done;
        }
        cxe_windows_script_configure_registry(script, &ui.program, options->default_registry_file);
    }
    if (options->ui_tree_path) {
        automation = cxe_windows_ui_open(options->ui_tree_path, options->ui_input_path, options->frame_path,
                                         options->guest.path);
        if (!automation) {
            fputs(CX_RETRO_NAME ": cannot initialize the guest UI tree file\n", stderr);
            goto done;
        }
    }
#endif
    ui.result = 0;
    ui.dirty = 1;
#ifdef CX_DOS_AUDIO_WORKER
    if (!options->smoke) (void)start_worker(&ui); /* without it there is no sound */
#endif
    settings_to_program(&ui);
    start_guest(&ui, NULL, NULL);
#ifdef CX_RETRO_SAVE_STATE
    if (options->load_state_path && ui.guest) {
        /* --load-state: replace the freshly loaded machine before it runs. */
        char message[600];
        if (load_state_from(&ui, options->load_state_path, message, sizeof(message))) {
            state_ready = 1;
        } else {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", message);
            status(&ui, message);
            ui.result = 2;
            if (options->smoke) ui.closed = 1;
        }
    } else {
        state_ready = 1;
    }
#endif
    if (options->smoke && !smoke_check_options(&ui)) {
        fputs(CX_RETRO_NAME ": the Options dialog failed its smoke check\n", stderr);
        ui.result = 2;
        ui.closed = 1;
    }
#ifdef CX_NATIVE_WINDOWS
    if (script) {
        xxwidgets_widget_set_enabled(ui.open, 0);
        xxwidgets_widget_set_enabled(ui.restart, 0);
        xxwidgets_widget_set_enabled(ui.pause, 0);
    }
#endif
    /* Options > CPU speed (ui.settings.cycles): DOSBox-style pacing of the UI
     * thread's guest run. 0 (the default) leaves the run loop unthrottled. */
    const unsigned pace_slice_ms = 10u;
    uint64_t pace_slice_start = 0u;
    size_t pace_budget = 0u;
    while (!ui.closed) {
        if (xxwidgets_app_poll(ui.app, 16) != XXWIDGETS_OK) {
            ui.result = 2;
            break;
        }
        if (ui.closed) break;
        int action = ui.action;
        ui.action = 0;
#ifdef CX_NATIVE_WINDOWS
        if (!script) {
#endif
            if (ui.menu_dirty) rebuild_menu(&ui);
            if (action == OPEN) choose_file(&ui);
            if (action == RESTART) start_guest(&ui, NULL, NULL);
            if (action == PAUSE) toggle_pause(&ui);
            if (action == DISASSEMBLY && !disasm_open(&ui)) status(&ui, "Cannot open the Disassembly window");
            if (action == TRACE) toggle_trace(&ui);
            if (action == QUIT) ui.closed = 1;
            if (action == OPTIONS) (void)options_dialog(&ui);
            if (action == FULLSCREEN) {
                int want = !ui.fullscreen;
                if (xxwidgets_window_set_fullscreen(ui.window, want) == XXWIDGETS_OK) {
                    ui.fullscreen = want;
                    ui.menu_dirty = 1; /* refresh the View menu label */
                } else {
                    status(&ui, "Fullscreen is not available on this backend");
                }
            }
#ifdef CX_HAS_DISK_IMAGES
            if (action == MOUNT) mount_image(&ui);
#endif
#ifdef CX_RETRO_SAVE_STATE
            if (action == SAVE_STATE || action == LOAD_STATE) state_dialog(&ui, action == SAVE_STATE);
#endif
#ifdef CX_RETRO_RECENT
            if (action >= RETRO_RECENT_ACTION_BASE && action < RETRO_RECENT_ACTION_BASE + (int)RETRO_RECENT_MAX)
                open_recent(&ui, (size_t)(action - RETRO_RECENT_ACTION_BASE));
#endif
#ifdef CX_NATIVE_WINDOWS
        }
#endif
        /* The audio worker runs the guest while it makes sound; else this thread does. */
        if (!worker_runs_guest(&ui) && ui.guest && !ui.paused && ui.state <= GUEST_WAITING) {
            size_t pace_batch = RETRO_BATCH;
            /* Throttle to ui.settings.cycles guest instructions per millisecond,
             * sleeping out each slice. cycles == 0 keeps the old full-speed path. */
            if (ui.settings.cycles && ui.state == GUEST_RUNNING) {
                uint64_t now = retro_gui_now_ms();
                if (!pace_slice_start) { pace_slice_start = now; pace_budget = ui.settings.cycles * pace_slice_ms; }
                if (pace_budget == 0u) {
                    uint64_t slice_end = pace_slice_start + pace_slice_ms;
                    if (now < slice_end) retro_gui_sleep_ms((unsigned)(slice_end - now));
                    pace_slice_start = retro_gui_now_ms();
                    pace_budget = ui.settings.cycles * pace_slice_ms;
                }
                if (pace_budget < pace_batch) pace_batch = pace_budget;
            }
            guest_lock(&ui);
            uint64_t ran = advance_guest(&ui, guest_batch(&ui, pace_batch));
            guest_unlock(&ui);
            if (ui.settings.cycles) pace_budget -= (size_t)ran < pace_budget ? (size_t)ran : pace_budget;
        }
        update_guest_status(&ui);
        if (ui.disasm_close) disasm_close(&ui);
        if (ui.disasm) {
            if (ui.disasm_refresh) disasm_refresh(&ui);
            (void)xxwidgets_disasm_browser_process(ui.disasm);
        }
        if (!refresh(&ui)) {
            ui.result = 2;
            break;
        }
#ifdef CX_NATIVE_WINDOWS
        if (automation || script) {
            xxemul_video_frame current;
            unsigned width = GUEST_VGA_WIDTH, height = GUEST_VGA_HEIGHT;
            if (xxemul_devices_get_frame(ui.devices, &current) && current.format != XXEMUL_VIDEO_TEXT_VGA) {
                width = current.width;
                height = current.height;
            }
            if (automation) {
                int failed = !cxe_windows_ui_update(automation, ui.guest, ui.state, ui.paused, width, height);
                if (cxe_windows_ui_take_redraw(automation)) ui.dirty = 1;
                if (failed && !automation_failed)
                    fputs(CX_RETRO_NAME ": cannot update the guest UI tree file; will retry\n", stderr);
                automation_failed = failed;
            }
            if (script && !ui.paused) {
                int redraw = 0;
                cxe_windows_script_result update = cxe_windows_script_update(
                    script, ui.guest, ui.state, width, height, &redraw, script_error, sizeof(script_error));
                if (redraw) ui.dirty = 1;
                if (update != CXE_WINDOWS_SCRIPT_PENDING) {
                    script_complete = update == CXE_WINDOWS_SCRIPT_COMPLETE;
                    ui.result = script_complete ? 0 : 2;
                    if (!script_complete) fprintf(stderr, CX_RETRO_NAME ": %s\n", script_error);
                    break;
                }
            }
        }
#endif
    }
#ifdef CX_NATIVE_WINDOWS
    if ((automation_failed || (script && !script_complete)) && ui.result == 0) ui.result = 2;
#endif
    if (options->frame_path) {
        xxemul_video_frame frame;
        unsigned width, height;
        guest_lock(&ui);
        int captured = read_frame(&ui, &frame);
        guest_unlock(&ui);
        if (!captured || !render_frame(&ui, &frame, &width, &height) ||
            !save_frame(options->frame_path, &frame, ui.pixels, width, height)) ui.result = 2;
    }
#ifdef CX_RETRO_SAVE_STATE
    if (options->save_state_path && state_ready && ui.guest) {
        /* --save-state: however the session ended (guest exit, limit, window closed). */
        char message[600];
        if (!save_state_to(&ui, options->save_state_path, message, sizeof(message))) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", message);
            if (!ui.result) ui.result = 2;
        }
    }
#endif

done:
#ifdef CX_NATIVE_WINDOWS
    cxe_windows_script_close(script);
    cxe_windows_ui_close(automation);
#endif
    if (ui.canvas) release_input(&ui);
#ifdef CX_DOS_AUDIO_WORKER
    stop_worker(&ui);
#endif
    if (ui.app) disasm_close(&ui);
    free(ui.disasm_page);
    retro_trace_close(&ui.trace);
    if (ui.trace.failed) {
        fputs(CX_RETRO_NAME ": cannot write the instruction trace\n", stderr);
        ui.result = 2;
    }
    if (ui.app) xxwidgets_app_destroy(ui.app);
    if (ui.guest) guest_close(ui.guest);
    xxemul_devices_destroy(ui.devices);
    free(ui.pixels);
    free(ui.selected_path);
    free(ui.selected_directory);
    free(ui.args_text);
#ifdef CX_HAS_DISK_IMAGES
    for (size_t image_index = 0u; image_index < GUEST_MAX_IMAGE_MOUNTS; ++image_index) free(ui.image_paths[image_index]);
#endif
#ifdef CX_RETRO_RECENT
    for (size_t recent_index = 0u; recent_index < ui.recent_count; ++recent_index) free(ui.recent[recent_index]);
#endif
    return ui.result;
}
