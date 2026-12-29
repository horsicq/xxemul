/* SPDX-License-Identifier: MIT */

static const uint16_t *win_scan_set(const uint16_t *directive, uint8_t *accepted, unsigned maximum)
{
    const uint16_t *item = directive;
    if (*item == ']') {
        accepted[']' / 8u] |= 1u << (']' % 8u);
        ++item;
    }
    while (*item && *item != ']') {
        unsigned first = *item++, last = first;
        if (*item == '-' && item[1] && item[1] != ']') {
            last = item[1];
            item += 2;
            if (first > last) {
                unsigned swap = first;
                first = last;
                last = swap;
            }
        }
        if (last > maximum) last = maximum;
        for (unsigned value = first; value <= last; ++value) accepted[value / 8u] |= (uint8_t)(1u << (value % 8u));
    }
    if (*item != ']') return NULL;
    return item + 1u;
}

#if defined(_WIN32)
static int win_scan_host_ucrt(FARPROC entry, _locale_t locale, const char *input, size_t length, const char *format, ...)
{
    int (__cdecl *call)(uint64_t, const char *, size_t, const char *, _locale_t, va_list);
    va_list args;
    memcpy(&call, &entry, sizeof(call));
    va_start(args, format);
    const int result = call(0u, input, length, format, locale, args);
    va_end(args);
    return result;
}
#endif

static xxemul_status win_scan_float(xxemul_windows *process, const win_text_input *source, uint64_t limit,
                                    int legacy, uint16_t conversion, uint16_t modifier,
                                    unsigned amount, size_t *length, uint64_t *value, int *exhausted)
{
    win_text_input token;
    xxemul_status status = win_text_read(process, source->address, source->unit == 2u,
                                        legacy, limit, 1, 0, &token);
    *length = 0u;
    if (status == XXEMUL_STATUS_OK) {
        const int saved_errno = errno;
#if defined(_WIN32)
        const DWORD last_error = GetLastError();
        const win_crt_host_module *module = win_crt_host_get(legacy ? WIN_CRT_HOST_MSVCRT : WIN_CRT_HOST_UCRT);
        if (!module->scan || !module->locale) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else {
            union { double d; float f; } number = {0};
            void *output = amount == 8u ? (void *)&number.d : (void *)&number.f;
            int matched, used = 0;
            char format[6] = {'%'}, *at = format + 1;
            if (modifier) *at++ = (char)modifier;
            *at++ = (char)conversion;
            memcpy(at, "%n", 3u);
            int *host_errno = module->get_errno ? module->get_errno() : &errno;
            const int saved = *host_errno;
            if (legacy) {
                int (__cdecl *call)(const char *, const char *, _locale_t, ...);
                memcpy(&call, &module->scan, sizeof(call));
                matched = call(token.data, format, module->locale, output, &used);
            } else {
                matched = win_scan_host_ucrt(module->scan, module->locale, token.data,
                                             token.length - 1u, format, output, &used);
            }
            *host_errno = saved;
            *exhausted = !legacy && matched == EOF;
            if (matched == 1 && used > 0) {
                *length = (size_t)used;
                *value = amount == 8u ? win_math_double_bits(number.d) : win_math_float_bits(number.f);
            }
        }
        SetLastError(last_error);
#else
        char *end;
        (void)conversion;
        (void)modifier;
        if (legacy) win_text_legacy_input(token.data);
        *value = amount == 8u ? win_math_double_bits(strtod(token.data, &end)) :
                               win_math_float_bits(strtof(token.data, &end));
        *length = (size_t)(end - (char *)token.data);
        if (!legacy) {
            const size_t syntax = (size_t)((token.address - source->address) / source->unit - token.leading);
            if (!*length || *length < syntax) {
                /* strtod can accept a prefix which scanf has already
                 * consumed as part of an incomplete exponent or sign. */
                *length = 0u;
                *exhausted = token.length == syntax + 1u;
            }
        }
#endif
        errno = saved_errno;
    }
    if (token.data != &token.local) free(token.data);
    return status;
}

static void win_scan_advance(win_text_input *source, uint64_t count)
{
    source->address += count * source->unit;
    source->remaining -= count;
}

static xxemul_status win_scan_integer(xxemul_windows *process, win_text_input source, size_t limit,
                                      unsigned base, int sign, size_t *length, uint64_t *value)
{
    char *end;
    const unsigned original_base = base;
    const int saved_errno = errno;
    source.data = &source.local;
    source.data_unit = 1u;
    source.capacity = sizeof(source.local.narrow);
    source.length = 0u;
    source.remaining = limit;
    int c = win_text_peek(process, &source);
    if (c == '+' || c == '-') c = win_text_take(process, &source, c);
    if ((base == 0u || base == 16u) && c == '0') {
        c = win_text_take(process, &source, c);
        if ((c | 32) == 'x') {
            c = win_text_take(process, &source, c);
            base = 16u;
        } else if (base == 0u) base = 8u;
    } else if (base == 0u) base = 10u;
    while (c && (base == 16u ? win_text_hex_digit(c) : c >= '0' && c < '0' + (int)base))
        c = win_text_take(process, &source, c);
    win_text_append(&source, 0);
    if (source.status == XXEMUL_STATUS_OK) {
        *value = sign ? (uint64_t)strtoll(source.data, &end, (int)original_base) :
                       strtoull(source.data, &end, (int)original_base);
        *length = (size_t)(end - (char *)source.data);
    }
    if (source.data != &source.local) free(source.data);
    errno = saved_errno;
    return source.status;
}

static xxemul_status win_scan_copy(xxemul_windows *process, uint64_t output, const win_text_input *input,
                                   size_t length, uint8_t unit, int terminate)
{
    if (length && input->unit == unit) {
        const size_t bytes = length * unit;
        char *copy = malloc(bytes);
        if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
        const int ok = win_read(process, input->address, copy, bytes) && win_write(process, output, copy, bytes);
        free(copy);
        if (!ok) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        for (size_t i = 0; i < length; ++i) {
            uint64_t character;
            if (!win_load(process, input->address + i * input->unit, input->unit, &character))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            /* The CRT's C locale widens one byte at a time. An unencodable
             * wide character produces an empty byte and sets EILSEQ. */
            if (unit == 1u && character > UINT8_MAX) {
                xxemul_status status = win_crt_errno(process, 42u);
                if (status != XXEMUL_STATUS_OK) return status;
                character = 0u;
            }
            if (!win_store(process, output + i * unit, unit, character)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    if (terminate && !win_store(process, output + length * unit, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_scan_string(xxemul_windows *process, uint64_t address, uint64_t maximum,
                                     uint64_t format_address, win_format_args arguments, int wide, int legacy,
                                     unsigned options, uint64_t *result)
{
    uint16_t format[1024];
    win_text_input source = {0};
    source.unit = wide ? 2u : 1u;
    source.last = win_word_size(process->emulator) == 4u ? UINT32_MAX : UINT64_MAX;
    source.address = address;
    source.remaining = maximum < WIN_MAX_IO / source.unit ? maximum : WIN_MAX_IO / source.unit;
    if (!address) {
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    for (size_t i = 0u;; ++i) {
        uint64_t unit;
        if (i == sizeof(format) / sizeof(*format)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!win_load(process, format_address + i * source.unit, source.unit, &unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
        format[i] = (uint16_t)unit;
        if (!unit) break;
    }
    const uint16_t *directive = format;
    const int secure = (options & WIN_SCAN_SECURE) != 0u;
    unsigned assigned = 0u;
    int exhausted = 0, converted = 0;
    while (*directive) {
        if (win_scan_space(*directive)) {
            do ++directive; while (win_scan_space(*directive));
            while (win_text_space(win_text_peek(process, &source), wide, legacy, 0)) win_scan_advance(&source, 1u);
            if (source.status != XXEMUL_STATUS_OK) return source.status;
            continue;
        }
        if (*directive != '%' || directive[1] == '%') {
            if (*directive == '%') ++directive;
            const int c = win_text_peek(process, &source);
            if (source.status != XXEMUL_STATUS_OK) return source.status;
            if (c != *directive) {
                exhausted = !c;
                break;
            }
            win_scan_advance(&source, 1u);
            ++directive;
            continue;
        }

        ++directive;
        const int suppress = *directive == '*';
        if (suppress) ++directive;
        size_t limit = 0u;
        const int has_width = win_text_digit(*directive);
        while (win_text_digit(*directive)) {
            if (limit <= WIN_MAX_IO) limit = limit * 10u + (*directive - '0');
            ++directive;
        }
        unsigned amount = 4u;
        uint16_t modifier = 0u;
        int doubled = 0;
        if (*directive == 'h' || *directive == 'l' || *directive == 'L' || *directive == 'w') {
            modifier = *directive++;
            doubled = *directive == modifier;
            if (doubled) ++directive;
            amount = modifier == 'h' ? (doubled ? 1u : 2u) : doubled ? 8u : 4u;
        } else if (directive[0] == 'I' && ((directive[1] == '6' && directive[2] == '4') ||
                                            (directive[1] == '3' && directive[2] == '2'))) {
            amount = directive[1] == '6' ? 8u : 4u;
            directive += 3;
        }

        const uint16_t conversion = *directive++;
        if (!conversion) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        uint8_t accepted[UINT16_MAX / 8u + 1u];
        const int scan_set = conversion == '[', characters = conversion == 'c' || conversion == 'C';
        const int string = conversion == 's' || conversion == 'S' || scan_set;
        int inverted = 0;
        int c = 0;
        if (scan_set) {
            const unsigned last = wide ? UINT16_MAX : UINT8_MAX;
            inverted = *directive == '^';
            memset(accepted, 0, last / 8u + 1u);
            directive = win_scan_set(directive + inverted, accepted, last);
            if (!directive) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (has_width && !limit && (!legacy || strchr("aAeEfFgG", (int)conversion))) break;
        if (conversion != 'n') {
            c = win_text_peek(process, &source);
            if (!characters && !scan_set) {
                while (win_text_space(c, wide, legacy, 0)) {
                    win_scan_advance(&source, 1u);
                    c = win_text_peek(process, &source);
                }
            }
            if (source.status != XXEMUL_STATUS_OK) return source.status;
            if (!c) {
                exhausted = 1;
                break;
            }
        }
        if (!limit) limit = characters ? 1u : (size_t)source.remaining;
        size_t length = 0u;
        uint64_t value = 0u;
        xxemul_status status;
        if (string || characters) {
            uint64_t output = 0u, capacity = UINT64_MAX;
            int output_wide = wide && (options & WIN_SCAN_LEGACY_WIDE);
            if (conversion == 'S' || conversion == 'C') output_wide = !output_wide;
            if (modifier == 'h') output_wide = 0;
            else if (modifier == 'l' || modifier == 'w') output_wide = 1;
            const uint8_t unit = output_wide ? 2u : 1u;
            if (!suppress) {
                status = win_format_next(process, &arguments, win_word_size(process->emulator) * 8u, &output);
                if (status != XXEMUL_STATUS_OK) return status;
                if (secure) {
                    status = win_format_next(process, &arguments, 32u, &capacity);
                    if (status != XXEMUL_STATUS_OK) return status;
                    capacity = (uint32_t)capacity;
                    if (!output || !capacity) {
                        if (legacy && output && !win_store(process, output, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                        *result = assigned;
                        return win_crt_errno(process, !legacy && !output ? 22u : 12u);
                    }
                }
            }
            win_text_input next = source;
            while (length < limit && c &&
                   (scan_set ? (int)((accepted[c / 8] >> (c % 8)) & 1u) != inverted :
                               characters || !win_text_space(c, wide, legacy, 0))) {
                ++length;
                if ((string && length == capacity) || length > capacity) break;
                win_scan_advance(&next, 1u);
                if (length < limit) c = win_text_peek(process, &next);
            }
            if (next.status != XXEMUL_STATUS_OK) return next.status;
            if (!length) break;
            if (!suppress) {
                const int overflow = length > capacity || (string && length == capacity);
                /* Strings reserve a terminator. Character fields can write
                 * through the end of the destination before clearing it. */
                status = win_scan_copy(process, output, &source, overflow ? (size_t)capacity - string : length,
                                       unit, string && !overflow);
                if (status != XXEMUL_STATUS_OK) return status;
                if (overflow) {
                    if (!win_store(process, output, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                    *result = assigned;
                    return win_crt_errno(process, 12u);
                }
                ++assigned;
            }
            converted = 1;
            win_scan_advance(&source, length);
            continue;
        } else if (conversion == 'n') {
            value = (source.address - address) / source.unit;
        } else if (conversion < 128u && strchr("aAeEfFgG", conversion)) {
            if ((doubled && !(legacy && modifier == 'l')) || (!legacy && modifier == 'h')) break;
            if (doubled) modifier = 0u; /* msvcrt's ll leaves the floating destination as float. */
            amount = modifier ? 8u : 4u;
            const uint64_t width = limit < source.remaining ? limit : source.remaining;
            status = win_scan_float(process, &source, width, legacy, conversion, modifier, amount, &length, &value, &exhausted);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!length) break;
        } else {
            unsigned base;
            switch (conversion) {
                case 'd': case 'u': base = 10u; break;
                case 'i': base = 0u; break;
                case 'o': base = 8u; break;
                case 'x': case 'X': base = 16u; break;
                case 'p': base = 16u; amount = win_word_size(process->emulator); break;
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (limit > source.remaining) limit = (size_t)source.remaining;
            status = win_scan_integer(process, source, limit, base, conversion == 'd' || conversion == 'i', &length, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!length) break;
        }
        if (!suppress) {
            uint64_t output;
            status = win_format_next(process, &arguments, win_word_size(process->emulator) * 8u, &output);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!win_store(process, output, (uint8_t)amount, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (conversion != 'n') ++assigned;
        }
        converted = 1;
        win_scan_advance(&source, length);
    }
    *result = !converted && exhausted ? UINT32_MAX : assigned;
    return XXEMUL_STATUS_OK;
}
