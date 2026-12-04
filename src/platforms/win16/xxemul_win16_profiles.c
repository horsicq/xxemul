/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"
#include "platforms/xxemul_host_path.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static xxemul_status read_profile_file(const xxemul_win16 *process, const char *name, char **contents)
{
    char guest_path[260], host_path[4096];
    if (!strpbrk(name, "\\/:")) {
        int length = snprintf(guest_path, sizeof(guest_path), "C:\\WINDOWS\\%s", name);
        if (length < 0 || (size_t)length >= sizeof(guest_path)) return XXEMUL_STATUS_OK;
        name = guest_path;
    }
    if (win16_resolve_path(process, name, host_path, sizeof(host_path), 0)) return XXEMUL_STATUS_OK;
    xx_io_device *file = xxemul_host_file_open(host_path, "rb");
    if (!file) return XXEMUL_STATUS_OK;
    int64_t size = xx_io_total_size(file);
    if (size <= 0 || size > WIN16_SEGMENT_SIZE) {
        xx_io_close(file);
        return XXEMUL_STATUS_OK;
    }
    char *buffer = malloc((size_t)size + 1u);
    if (!buffer) { xx_io_close(file); return XXEMUL_STATUS_OUT_OF_MEMORY; }
    ssize_t actual = xx_io_read(file, buffer, (size_t)size);
    xx_io_close(file);
    if (actual != size) { free(buffer); return XXEMUL_STATUS_OK; }
    buffer[size] = '\0';
    *contents = buffer;
    return XXEMUL_STATUS_OK;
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
