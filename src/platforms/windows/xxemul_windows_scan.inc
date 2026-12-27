/* SPDX-License-Identifier: MIT */

static int win_scan_space(char character)
{
    return character == ' ' || (character >= '\t' && character <= '\r');
}

static const char *win_scan_set(const char *directive, uint8_t accepted[256])
{
    int inverted = *directive == '^';
    const unsigned char *item = (const unsigned char *)directive + inverted;
    if (*item == ']') accepted[*item++] = 1u;
    while (*item && *item != ']') {
        unsigned first = *item++;
        unsigned last = first;
        if (*item == '-' && item[1] && item[1] != ']') {
            last = item[1];
            item += 2;
            if (first > last) {
                unsigned swap = first;
                first = last;
                last = swap;
            }
        }
        for (unsigned value = first; value <= last; ++value) accepted[value] = 1u;
    }
    if (*item != ']') return NULL;
    if (inverted)
        for (unsigned value = 0u; value < 256u; ++value) accepted[value] ^= 1u;
    return (const char *)item + 1u;
}

static xxemul_status win_scan_input(xxemul_windows *process, char *source, size_t input_size, const char *directive, win_format_args arguments, uint64_t *result)
{
    char *text = source;
    unsigned assigned = 0u;
    int exhausted = 0, converted = 0;
    while (*directive) {
        if (win_scan_space(*directive)) {
            while (win_scan_space(*directive)) ++directive;
            while (win_scan_space(*text)) ++text;
            continue;
        }
        if (*directive != '%' || directive[1] == '%') {
            if (*directive == '%') ++directive;
            if (*text != *directive) {
                exhausted = !*text;
                break;
            }
            ++text;
            ++directive;
            continue;
        }

        ++directive;
        int suppress = *directive == '*';
        if (suppress) ++directive;
        size_t limit = 0u;
        while (*directive >= '0' && *directive <= '9') {
            if (limit <= input_size) limit = limit * 10u + (unsigned)(*directive - '0');
            ++directive;
        }
        uint8_t amount = 4u;
        int text_modifier = 0;
        if (*directive == 'h' || *directive == 'l') {
            char modifier = *directive++;
            int doubled = *directive == modifier;
            if (doubled) ++directive;
            text_modifier = 1;
            amount = modifier == 'h' ? (doubled ? 1u : 2u) : (doubled ? 8u : 4u);
        } else if (strncmp(directive, "I64", 3u) == 0 || strncmp(directive, "I32", 3u) == 0) {
            amount = directive[1] == '6' ? 8u : 4u;
            directive += 3;
        }

        char conversion = *directive;
        if (!conversion) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        ++directive;
        uint8_t accepted[256];
        int scan_set = conversion == '[';
        if (scan_set) {
            if (text_modifier) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            memset(accepted, 0, sizeof(accepted));
            directive = win_scan_set(directive, accepted);
            if (!directive) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (conversion != 'c' && conversion != 'n' && !scan_set) while (win_scan_space(*text)) ++text;
        if (conversion != 'n' && !*text) {
            exhausted = 1;
            break;
        }
        size_t length = 0u;
        uint64_t value = 0u;
        int string = conversion == 's' || scan_set, characters = conversion == 'c';
        if (string || characters) {
            if (text_modifier) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (!limit) limit = characters ? 1u : input_size;
            while (length < limit && text[length] &&
                   (scan_set ? accepted[(unsigned char)text[length]] : characters || !win_scan_space(text[length]))) ++length;
            if (!length || (characters && length < limit)) {
                exhausted = characters;
                break;
            }
        } else if (conversion == 'n') {
            value = (uint64_t)(text - source);
        } else {
            int base;
            switch (conversion) {
            case 'd': case 'u': base = 10; break;
            case 'i': base = 0; break;
            case 'o': base = 8; break;
            case 'x': case 'X': base = 16; break;
            case 'p': base = 16; amount = win_word_size(process->emulator); break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            char *end;
            size_t remaining = input_size - (size_t)(text - source);
            if (!limit || limit > remaining) limit = remaining;
            char saved = text[limit];
            text[limit] = '\0';
            value = conversion == 'd' || conversion == 'i' ? (uint64_t)strtoll(text, &end, base) : strtoull(text, &end, base);
            text[limit] = saved;
            length = (size_t)(end - text);
            if (!length) break;
        }
        if (!suppress) {
            uint64_t output;
            xxemul_status status = win_format_next(process, &arguments, win_word_size(process->emulator) * 8u, &output);
            if (status != XXEMUL_STATUS_OK) return status;
            if (string || characters) {
                if (!win_write(process, output, text, length) || (string && !win_store(process, output + length, 1u, 0u)))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (!win_store(process, output, amount, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (conversion != 'n') ++assigned;
        }
        converted = 1;
        text += length;
    }
    *result = assigned;
    if (!converted && exhausted) *result = UINT32_MAX;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_scan_string(xxemul_windows *process, uint64_t input_address, uint64_t limit, uint64_t format_address, win_format_args arguments, uint64_t *result)
{
    char *source = NULL, format[1024];
    size_t input_size;
    if (!win_guest_string(process, format_address, format, sizeof(format), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status status = win_crt_read_string(process, input_address, &source, &input_size);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!source) {
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (input_size > limit) {
        input_size = (size_t)limit;
        source[input_size] = '\0';
    }
    status = win_scan_input(process, source, input_size, format, arguments, result);
    free(source);
    return status;
}

static xxemul_status win_scan_sscanf(xxemul_windows *process, uint64_t input_address, uint64_t format_address, uint64_t *result)
{
    win_format_args arguments = {0u, 2u, 1};
    return win_scan_string(process, input_address, UINT64_MAX, format_address, arguments, result);
}
