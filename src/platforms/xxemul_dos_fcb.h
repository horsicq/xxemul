/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_DOS_FCB_H
#define XXEMUL_INTERNAL_DOS_FCB_H

#include <xxemul/xxemul.h>
#include <string.h>

typedef xxemul_status (*xxemul_dos_fcb_peek)(void *context, size_t offset, uint8_t *byte);

static inline int xxemul_dos_fcb_separator(uint8_t c)
{
    return c == ':' || c == '<' || c == '|' || c == '>' || c == '+' || c == '=' || c == ';' || c == ',';
}

static inline int xxemul_dos_fcb_terminator(uint8_t c)
{
    return c <= ' ' || c == '.' || c == '"' || c == '/' || c == '\\' || c == '[' || c == ']' || xxemul_dos_fcb_separator(c);
}

static inline xxemul_status xxemul_dos_fcb_parse(xxemul_dos_fcb_peek peek, void *context, uint8_t options,
                                                 uint8_t fcb[16], size_t *characters, uint8_t *wildcards)
{
    uint8_t c, result = 0u;
    size_t consumed = 0u;
    xxemul_status status;

    if (!(options & 2u)) fcb[0] = 0u;
    if (!(options & 4u)) memset(fcb + 1u, ' ', 8u);
    if (!(options & 8u)) memset(fcb + 9u, ' ', 3u);
    memset(fcb + 12u, 0, 4u);

    /* Skip whitespace, optionally one separator, then whitespace again. */
    for (unsigned field = 0u; field < 2u; ++field) {
        for (;;) {
            status = peek(context, consumed, &c);
            if (status != XXEMUL_STATUS_OK) return status;
            if (c != ' ' && c != '\t') break;
            ++consumed;
        }
        if (field || !(options & 1u) || !xxemul_dos_fcb_separator(c)) break;
        ++consumed;
    }

    if (!xxemul_dos_fcb_terminator(c)) {
        uint8_t next;
        status = peek(context, consumed + 1u, &next);
        if (status != XXEMUL_STATUS_OK) return status;
        if (next == ':') {
            if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
            fcb[0] = (uint8_t)(c - '@');
            if (c < 'A' || c > 'Z') result = 0xffu;
            consumed += 2u;
        }
    }

    for (unsigned field = 0u; field < 2u; ++field) {
        size_t filled = 0u, width = field ? 3u : 8u, offset = field ? 9u : 1u;
        int present = 0;
        for (;;) {
            status = peek(context, consumed, &c);
            if (status != XXEMUL_STATUS_OK) return status;
            if (xxemul_dos_fcb_terminator(c)) break;
            present = 1;
            ++consumed;
            if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
            if (filled >= width) continue;
            if (c == '*') {
                memset(fcb + offset + filled, '?', width - filled);
                filled = width;
                if (result != 0xffu) result = 1u;
            } else {
                fcb[offset + filled++] = c;
                if (c == '?' && result != 0xffu) result = 1u;
            }
        }
        if (present || field) memset(fcb + offset + filled, ' ', width - filled);
        if (field || c != '.') break;
        ++consumed;
    }
    *characters = consumed;
    *wildcards = result;
    return XXEMUL_STATUS_OK;
}

#endif
