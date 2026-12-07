/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"
#include "platforms/xxemul_host_path.h"
#include "platforms/xxemul_profile_edit.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t resolve_profile_path(const xxemul_win16 *process, const char *name, char *host, size_t capacity,
                                    int writing, int add_windows_directory)
{
    if (!*name) return 3u;
    if (strpbrk(name, "\\/:")) return win16_resolve_path(process, name, host, capacity, writing);
    char guest[WIN16_PATH_SIZE];
    int length = snprintf(guest, sizeof(guest), "C:\\WINDOWS\\%s", name);
    if (length < 0 || (size_t)length >= sizeof(guest)) return 3u;
    uint16_t error = win16_resolve_path(process, guest, host, capacity, writing);
    if (error == 3u && add_windows_directory &&
        !win16_resolve_path(process, "C:\\WINDOWS", host, capacity, 1)) {
        (void)xxemul_host_directory_create(host);
        error = win16_resolve_path(process, guest, host, capacity, writing);
    }
    return error;
}

static xxemul_status load_profile_file(const char *host, char **contents, size_t *length)
{
    xx_io_device *file = xxemul_host_file_open(host, "rb");
    if (!file) return XXEMUL_STATUS_OK;
    int64_t size = xx_io_total_size(file);
    if (size < 0 || size > WIN16_SEGMENT_SIZE) {
        xx_io_close(file);
        return XXEMUL_STATUS_OK;
    }
    char *buffer = malloc((size_t)size + 1u);
    if (!buffer) { xx_io_close(file); return XXEMUL_STATUS_OUT_OF_MEMORY; }
    ssize_t actual = size ? xx_io_read(file, buffer, (size_t)size) : 0;
    xx_io_close(file);
    if (actual != size) { free(buffer); return XXEMUL_STATUS_OK; }
    buffer[size] = '\0';
    *contents = buffer;
    if (length) *length = (size_t)size;
    return XXEMUL_STATUS_OK;
}

static xxemul_status read_profile_file(const xxemul_win16 *process, const char *name, char **contents)
{
    char host[4096];
    if (resolve_profile_path(process, name, host, sizeof(host), 0, 0)) return XXEMUL_STATUS_OK;
    return load_profile_file(host, contents, NULL);
}

int win16_publish_guest_file(const char *host, const void *output, size_t size, int overwrite)
{
    char stage[4120];
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        int length = snprintf(stage, sizeof(stage), "%s.cxe-profile-%u", host, attempt);
        if (length < 0 || (size_t)length >= sizeof(stage)) return 0;
        errno = 0;
        xx_io_device *file = xxemul_host_file_open(stage, "wbx");
        if (!file) {
            if (errno == EEXIST) continue;
            return 0;
        }
        int written = (!size || xx_io_write(file, output, size) == (ssize_t)size) && xx_io_file_flush(file);
        if (xx_io_close(file) != 0) written = 0;
        if (written && xxemul_host_file_replace(stage, host, overwrite)) return 1;
        (void)xxemul_host_file_remove(stage);
        return 0;
    }
    return 0;
}

static char *trim(char *text)
{
    while (*text == ' ' || *text == '\t') ++text;
    size_t length = strlen(text);
    while (length && (text[length - 1u] == ' ' || text[length - 1u] == '\t' || text[length - 1u] == '\r')) --length;
    text[length] = '\0';
    return text;
}

static int equals_ignore_case(const char *left, const char *right)
{
    while (*left && toupper((unsigned char)*left) == toupper((unsigned char)*right)) { ++left; ++right; }
    return *left == *right;
}

static size_t read_profile_value(char *contents, const char *section, const char *key, const char *fallback,
                                 uint8_t *target, size_t capacity, int *found)
{
    int active = 0, enumerate = !section || !key;
    size_t used = 0;
    if (contents && strlen(contents) >= 3u && !memcmp(contents, "\xef\xbb\xbf", 3u)) contents += 3u;
    for (char *line = contents; line && *line;) {
        char *next = strchr(line, '\n'), *name = NULL;
        if (next) *next++ = '\0';
        line = trim(line);
        if (*line == '[') {
            char *end = strchr(line + 1u, ']');
            active = 0;
            if (end) {
                *end = '\0';
                name = trim(line + 1u);
                active = section && equals_ignore_case(name, section);
                if (section) name = NULL;
            }
        } else if (active && *line && *line != ';' && *line != '#') {
            char *separator = strchr(line, '=');
            if (separator) {
                *separator = '\0';
                name = trim(line);
                if (key && equals_ignore_case(name, key)) {
                    if (found) *found = 1;
                    char *text = trim(separator + 1u);
                    size_t length = strlen(text);
                    if (length >= 2u && ((text[0] == '"' && text[length - 1u] == '"') || (text[0] == '\'' && text[length - 1u] == '\''))) {
                        ++text;
                        text[length - 2u] = '\0';
                    }
                    fallback = text;
                    break;
                }
                if (key) name = NULL;
            }
        }
        if (name && *name && capacity > 1u) {
            size_t length = strlen(name) + 1u;
            size_t remaining = capacity - used - 1u;
            if (length > remaining) {
                memcpy(target + used, name, remaining);
                target[capacity - 2u] = target[capacity - 1u] = 0u;
                return capacity - 2u;
            }
            memcpy(target + used, name, length);
            used += length;
        }
        line = next;
    }
    if (enumerate) {
        target[used] = 0u;
        if (!used && capacity > 1u) target[1u] = 0u;
        return used;
    }
    size_t length = strlen(fallback);
    while (length && fallback[length - 1u] == ' ') --length;
    if (length >= capacity) length = capacity - 1u;
    memmove(target, fallback, length);
    target[length] = 0u;
    return length;
}

size_t win16_profile_value(const xxemul_win16 *process, const char *name, const char *section,
                           const char *key, char *target, size_t capacity)
{
    char *contents = NULL;
    if (!capacity || read_profile_file(process, name, &contents) != XXEMUL_STATUS_OK) return 0u;
    size_t length = read_profile_value(contents, section, key, "", (uint8_t *)target, capacity, NULL);
    free(contents);
    return length;
}

xxemul_status win16_read_profile_string(const xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    size_t capacity = win16_u16(args + 4u);
    if (!capacity) return XXEMUL_STATUS_OK;
    uint32_t name_ptr = win16_u32(args), fallback_ptr = win16_u32(args + 10u);
    uint32_t key_ptr = win16_u32(args + 14u), section_ptr = win16_u32(args + 18u);
    const char *name = name_ptr ? win16_guest_string(process, name_ptr, NULL) : "WIN.INI";
    const char *fallback = fallback_ptr ? win16_guest_string(process, fallback_ptr, NULL) : "";
    const char *key = key_ptr ? win16_guest_string(process, key_ptr, NULL) : NULL;
    const char *section = section_ptr ? win16_guest_string(process, section_ptr, NULL) : NULL;
    uint8_t *target = win16_guest_pointer(process, win16_u32(args + 6u), capacity, 1);
    if (!target || !name || !fallback || (key_ptr && !key) || (section_ptr && !section)) return XXEMUL_STATUS_ADDRESS_FAULT;
    char *contents = NULL;
    xxemul_status status = read_profile_file(process, name, &contents);
    if (status != XXEMUL_STATUS_OK) return status;
    *value = (uint32_t)read_profile_value(contents, section, key, fallback, target, capacity, NULL);
    free(contents);
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_read_profile_integer(const xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    uint32_t name_ptr = win16_u32(args), key_ptr = win16_u32(args + 6u), section_ptr = win16_u32(args + 10u);
    const char *name = name_ptr ? win16_guest_string(process, name_ptr, NULL) : "WIN.INI";
    const char *key = key_ptr ? win16_guest_string(process, key_ptr, NULL) : NULL;
    const char *section = section_ptr ? win16_guest_string(process, section_ptr, NULL) : NULL;
    if (!name || (key_ptr && !key) || (section_ptr && !section)) return XXEMUL_STATUS_ADDRESS_FAULT;

    *value = win16_u16(args + 4u);
    if (!section || !key) return XXEMUL_STATUS_OK;
    char *contents = NULL;
    xxemul_status status = read_profile_file(process, name, &contents);
    if (status != XXEMUL_STATUS_OK) return status;
    uint8_t text[64];
    int found = 0;
    read_profile_value(contents, section, key, "", text, sizeof(text), &found);
    free(contents);
    if (!found) return XXEMUL_STATUS_OK;

    const char *digits = (const char *)text;
    while (isspace((unsigned char)*digits)) ++digits;
    int negative = *digits == '-';
    if (*digits == '-' || *digits == '+') ++digits;
    unsigned base = 10u;
    if (*digits == '0') {
        switch (tolower((unsigned char)digits[1])) {
            case 'x': base = 16u; break;
            case 'o': base = 8u; break;
            case 'b': base = 2u; break;
        }
        if (base != 10u) digits += 2u;
    }
    uint16_t number = 0u;
    while (*digits) {
        unsigned c = (unsigned)tolower((unsigned char)*digits++);
        unsigned digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10u : 16u;
        if (digit >= base) break;
        number = (uint16_t)(number * base + digit);
    }
    *value = negative ? (uint16_t)(0u - number) : number;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_set_profile_value(const xxemul_win16 *process, const char *name, const char *section,
                                      const char *key, const char *text, uint32_t *value)
{
    if (!*section || strpbrk(section, "\r\n[]") || (key && (!*key || strpbrk(key, "\r\n="))) ||
        (text && strpbrk(text, "\r\n"))) return XXEMUL_STATUS_OK;

    char host[4096];
    if (resolve_profile_path(process, name, host, sizeof(host), 1, text != NULL)) return XXEMUL_STATUS_OK;
    int kind = xxemul_host_path_kind(host);
    if (kind < 0 || kind > 1) return XXEMUL_STATUS_OK;
    char *contents = NULL;
    if (kind == 1) {
        size_t length;
        xxemul_status status = load_profile_file(host, &contents, &length);
        if (status != XXEMUL_STATUS_OK || !contents) return status;
        if (memchr(contents, '\0', length)) { free(contents); return XXEMUL_STATUS_OK; }
    }

    char *output = NULL;
    size_t size;
    enum xxemul_profile_edit_result edit = xxemul_profile_edit_text(contents ? contents : "", section, key,
                                                                   text, WIN16_SEGMENT_SIZE, &output, &size);
    free(contents);
    if (edit == XXEMUL_PROFILE_NO_MEMORY) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (edit == XXEMUL_PROFILE_UNCHANGED) *value = 1u;
    if (edit == XXEMUL_PROFILE_CHANGED) {
        uint16_t attributes = 0u;
        if (!kind || (xxemul_host_file_dos_attributes(host, &attributes, 0) && !(attributes & 1u)))
            *value = win16_publish_guest_file(host, output, size, kind == 1) ? 1u : 0u;
        free(output);
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_write_profile_string(const xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    uint32_t name_ptr = win16_u32(args), text_ptr = win16_u32(args + 4u);
    uint32_t key_ptr = win16_u32(args + 8u), section_ptr = win16_u32(args + 12u);
    /* A null section can only flush the native profile cache. These files are written directly. */
    if (!section_ptr || (!key_ptr && text_ptr)) return XXEMUL_STATUS_OK;
    const char *name = name_ptr ? win16_guest_string(process, name_ptr, NULL) : "WIN.INI";
    const char *text = text_ptr ? win16_guest_string(process, text_ptr, NULL) : NULL;
    const char *key = key_ptr ? win16_guest_string(process, key_ptr, NULL) : NULL;
    const char *section = win16_guest_string(process, section_ptr, NULL);
    if (!name || !section || (text_ptr && !text) || (key_ptr && !key)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win16_set_profile_value(process, name, section, key, text, value);
}
