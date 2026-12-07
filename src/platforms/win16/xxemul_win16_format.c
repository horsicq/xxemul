/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum { WIN16_FORMAT_CAPACITY = 1024 };

static unsigned field_size(const char **format)
{
    unsigned value = 0;
    while (**format >= '0' && **format <= '9') {
        value = value * 10u + (unsigned)(**format - '0');
        if (value >= WIN16_FORMAT_CAPACITY) value = WIN16_FORMAT_CAPACITY;
        ++*format;
    }
    return value;
}

xxemul_status win16_format_guest(const xxemul_win16 *process, uint32_t destination, uint32_t format_address, uint32_t arguments, uint32_t *value)
{
    const char *format = win16_guest_string(process, format_address, NULL);
    if (!format) return XXEMUL_STATUS_ADDRESS_FAULT;
    unsigned offset = (uint16_t)arguments;
    uint32_t segment = arguments & UINT32_C(0xffff0000);
    char buffer[WIN16_FORMAT_CAPACITY];
    size_t used = 0;
    while (*format) {
        if (*format != '%' || format[1] == '%') {
            if (used == sizeof(buffer) - 1u) return XXEMUL_STATUS_LIMIT_REACHED;
            buffer[used++] = *format;
            format += *format == '%' ? 2 : 1;
            continue;
        }
        ++format;
        int left = *format == '-';
        if (left) ++format;
        int alternate = *format == '#';
        if (alternate) ++format;
        int zero = *format == '0';
        if (zero) ++format;
        unsigned width = field_size(&format), precision = 0;
        if (*format == '.') {
            ++format;
            precision = field_size(&format);
        }
        int long_word = *format == 'l';
        if (long_word || *format == 'h') ++format;
        char conversion = *format;
        if (!conversion || !strchr("cCsSdiuxXp", conversion)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        ++format;

        int string = conversion == 's' || conversion == 'S';
        int character = conversion == 'c' || conversion == 'C';
        unsigned size = string || (long_word && !character) ? 4u : 2u;
        if (offset > UINT16_MAX) return XXEMUL_STATUS_ADDRESS_FAULT;
        const uint8_t *argument = win16_guest_pointer(process, segment | offset, size, 0);
        if (!argument) return XXEMUL_STATUS_ADDRESS_FAULT;
        uint32_t raw = size == 4u ? win16_u32(argument) : win16_u16(argument);
        offset += size;

        char number[32], byte = (char)raw;
        const char *text;
        size_t length = 0, zeroes = 0;
        char prefix[2] = {0};
        unsigned prefix_size = 0;
        if (string) {
            text = raw ? win16_guest_string(process, raw, &length) : "";
            /* Win16 formatting treats an unreadable string argument as empty. */
            if (!text) { text = ""; length = 0u; }
            if (precision && precision < length) length = precision;
        } else if (character) {
            if (!byte && width > 1u) byte = ' ';
            text = &byte;
            length = byte ? 1u : 0u;
        } else {
            int hex = conversion == 'x' || conversion == 'X' || conversion == 'p';
            int upper = conversion != 'x';
            if (conversion == 'p') { width = 8u; zero = 1; }
            if (conversion == 'i' || conversion == 'd') {
                int32_t signed_word = long_word ? (int32_t)raw : (int16_t)raw;
                snprintf(number, sizeof(number), "%" PRId32, signed_word);
            } else if (hex) {
                snprintf(number, sizeof(number), upper ? "%" PRIX32 : "%" PRIx32, raw);
                if (alternate) { prefix[0] = '0'; prefix[1] = upper ? 'X' : 'x'; prefix_size = 2u; }
            } else snprintf(number, sizeof(number), "%" PRIu32, raw);
            text = number;
            length = strlen(number);
            if (number[0] == '-') { prefix[0] = '-'; prefix_size = 1u; ++text; --length; }
            size_t numeric_width = length + prefix_size;
            if (zero && !left && width > precision) precision = width;
            if (precision > numeric_width) zeroes = precision - numeric_width;
        }
        size_t content = length + zeroes + prefix_size;
        size_t spaces = width > content ? width - content : 0u;
        if (content + spaces > sizeof(buffer) - 1u - used) return XXEMUL_STATUS_LIMIT_REACHED;
        if (!left) { memset(buffer + used, ' ', spaces); used += spaces; }
        memcpy(buffer + used, prefix, prefix_size); used += prefix_size;
        memset(buffer + used, '0', zeroes); used += zeroes;
        memcpy(buffer + used, text, length); used += length;
        if (left) { memset(buffer + used, ' ', spaces); used += spaces; }
    }
    uint8_t *target = win16_guest_pointer(process, destination, used + 1u, 1);
    if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
    memcpy(target, buffer, used);
    target[used] = 0u;
    *value = (uint32_t)used;
    return XXEMUL_STATUS_OK;
}
