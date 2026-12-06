/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_PROFILE_EDIT_H
#define XXEMUL_INTERNAL_PROFILE_EDIT_H

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum xxemul_profile_edit_result {
    XXEMUL_PROFILE_UNCHANGED, XXEMUL_PROFILE_CHANGED, XXEMUL_PROFILE_TOO_LARGE, XXEMUL_PROFILE_NO_MEMORY
};

static inline int xxemul_profile_name_equal(const char *begin, const char *end, const char *name)
{
    while (begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    while (begin < end && (end[-1] == ' ' || end[-1] == '\t')) --end;
    for (; begin < end && *name; ++begin, ++name)
        if (tolower((unsigned char)*begin) != tolower((unsigned char)*name)) return 0;
    return begin == end && !*name;
}

static inline enum xxemul_profile_edit_result xxemul_profile_edit_text(const char *text, const char *section,
                                                                      const char *key, const char *value,
                                                                      size_t max_size, char **edited, size_t *written)
{
    size_t length = strlen(text);
    size_t bom = length >= 3u && !memcmp(text, "\xef\xbb\xbf", 3u) ? 3u : 0u;
    size_t section_start = length, section_end = length, key_start = length, key_end = length;
    for (size_t offset = bom; offset < length;) {
        size_t next = offset + strcspn(text + offset, "\n");
        const char *line = text + offset, *limit = text + next;
        next += next < length;
        while (line < limit && (*line == ' ' || *line == '\t')) ++line;
        while (line < limit && (limit[-1] == '\r' || limit[-1] == ' ' || limit[-1] == '\t')) --limit;
        if (line < limit && *line == '[') {
            if (section_start != length) {
                section_end = offset;
                break;
            }
            const char *close = memchr(line + 1u, ']', (size_t)(limit - line - 1));
            if (close && xxemul_profile_name_equal(line + 1u, close, section)) section_start = offset;
        } else if (key && section_start != length && key_start == length && line < limit && *line != ';' && *line != '#') {
            const char *equals = memchr(line, '=', (size_t)(limit - line));
            if (equals && xxemul_profile_name_equal(line, equals, key)) {
                key_start = offset;
                key_end = next;
            }
        }
        offset = next;
    }
    if (!value && (section_start == length || (key && key_start == length)))
        return XXEMUL_PROFILE_UNCHANGED;

    size_t start = section_end, end = section_end;
    if (!key) start = section_start;
    else if (key_start != length) { start = key_start; end = key_end; }
    int add_newline = value && start > bom && text[start - 1u] != '\n';
    int add_section = value && section_start == length;
    size_t size = length - (end - start);
    if (add_newline) size += 2u;
    if (add_section) size += strlen(section) + 4u;
    if (value) size += strlen(key) + strlen(value) + 3u;
    if (size > max_size) return XXEMUL_PROFILE_TOO_LARGE;

    char *output = malloc(size + 1u);
    if (!output) return XXEMUL_PROFILE_NO_MEMORY;
    memcpy(output, text, start);
    size_t at = start;
    if (add_newline) at += (size_t)snprintf(output + at, size + 1u - at, "\r\n");
    if (add_section) at += (size_t)snprintf(output + at, size + 1u - at, "[%s]\r\n", section);
    if (value) at += (size_t)snprintf(output + at, size + 1u - at, "%s=%s\r\n", key, value);
    memcpy(output + at, text + end, length - end);
    output[size] = '\0';
    *edited = output;
    *written = size;
    return XXEMUL_PROFILE_CHANGED;
}

#endif
