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
                                    unsigned amount, size_t *length, size_t *consumed, uint64_t *value, int *exhausted)
{
    win_text_input token = *source;
    token.remaining = limit;
    xxemul_status status = win_text_collect(process, legacy, 1, 0, &token);
    *length = 0u;
    *consumed = (size_t)((token.address - source->address) / source->unit);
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
                                      unsigned base, int sign, size_t *length, size_t *consumed,
                                      uint64_t *value, int *exhausted)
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
    *consumed = source.length;
    *exhausted = !c && source.remaining != 0u;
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
    if (length && input->unit == unit && !input->peek) {
        const size_t bytes = length * unit;
        char *copy = malloc(bytes);
        if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
        const int ok = win_read(process, input->address, copy, bytes) && win_write(process, output, copy, bytes);
        free(copy);
        if (!ok) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        win_text_input source = *input;
        for (size_t i = 0; i < length; ++i) {
            uint64_t character;
            if (source.peek) {
                character = (uint16_t)win_text_peek(process, &source);
                if (source.status != XXEMUL_STATUS_OK) return source.status;
                win_scan_advance(&source, 1u);
            } else if (!win_load(process, input->address + i * input->unit, input->unit, &character))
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

static xxemul_status win_scan_input(xxemul_windows *process, win_text_input source, uint64_t format_address,
                                    win_format_args arguments, int wide, int legacy, unsigned options,
                                    win_crt_file_state *pending, uint64_t *result)
{
    uint16_t format[1024];
    const uint64_t address = source.address;
    size_t format_size = 0u;
    for (;; ++format_size) {
        uint64_t unit;
        if (format_size == sizeof(format) / sizeof(*format)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!win_load(process, format_address + format_size * source.unit, source.unit, &unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
        format[format_size] = (uint16_t)unit;
        if (!unit) break;
    }
    const uint16_t *directive = format;
    const int secure = (options & WIN_SCAN_SECURE) != 0u;
    unsigned assigned = 0u;
    int exhausted = 0, converted = 0;
    if (pending) {
        if (pending->scan_offset > format_size) return XXEMUL_STATUS_INVALID_ARGUMENT;
        directive += pending->scan_offset;
        win_scan_advance(&source, pending->scan_position / source.unit);
        assigned = pending->scan_assigned;
        converted = pending->scan_converted;
        arguments.cursor = pending->scan_arg;
        arguments.index = pending->scan_index;
    }
    while (*directive) {
        if (pending) {
            /* A read can suspend midway through a directive. The completed
             * directives and their guest writes stay committed on resume. */
            pending->scan_position = (size_t)source.address;
            pending->scan_offset = (size_t)(directive - format);
            pending->scan_arg = arguments.cursor;
            pending->scan_index = arguments.index;
            pending->scan_assigned = assigned;
            pending->scan_converted = converted;
        }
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
        } else if (*directive == 'j' || *directive == 'z' || *directive == 't' || *directive == 'I') {
            modifier = *directive++;
            amount = modifier == 'j' ? 8u : win_word_size(process->emulator);
        }

        const uint16_t conversion = *directive++;
        /* An unknown conversion ends the scan like a mismatch. */
        if (!conversion || conversion >= 128u || !strchr("cCsS[ndiuoxXpaAeEfFgG", conversion) ||
            (!legacy && (modifier == 'L' ? !strchr("aAeEfFgG", conversion) : modifier == 'h' && conversion == '['))) {
            if (!legacy && conversion) exhausted = !win_text_peek(process, &source);
            break;
        }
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
            if (!directive) break;
        }
        if (has_width && !limit && (!legacy || strchr("aAeEfFgG", (int)conversion))) {
            if (!legacy) exhausted = !win_text_peek(process, &source);
            break;
        }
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
        size_t length = 0u, consumed = 0u;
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
                        if (pending) pending->scan_position = (size_t)source.address;
                        return win_crt_errno(process, !legacy && !output ? 22u : 12u);
                    }
                }
            }
            win_text_input next = source;
            while (length < limit && c &&
                   (scan_set ? (int)((accepted[(uint16_t)c / 8u] >> ((uint16_t)c % 8u)) & 1u) != inverted :
                               characters || !win_text_space(c, wide, legacy, 0))) {
                ++length;
                if ((string && length == capacity) || length > capacity) break;
                win_scan_advance(&next, 1u);
                if (length < limit) c = win_text_peek(process, &next);
            }
            if (next.status != XXEMUL_STATUS_OK) return next.status;
            if (!length) break;
            const int short_field = !legacy && characters && length < limit;
            if (!suppress) {
                const int overflow = length > capacity || (string && length == capacity);
                /* Strings reserve a terminator. Character fields can write
                 * through the end of the destination before clearing it. */
                status = win_scan_copy(process, output, &source, overflow ? (size_t)capacity - string : length,
                                       unit, string && !overflow);
                if (status != XXEMUL_STATUS_OK) return status;
                if (overflow) {
                    if (!win_store(process, output, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                    if ((options & WIN_SCAN_DEBUG) && capacity <= WIN_MAX_IO / unit) {
                        for (size_t i = 1u; i < capacity; ++i)
                            if (!win_store(process, output + i * unit, unit, unit == 2u ? 0xfefeu : 0xfeu))
                                return XXEMUL_STATUS_ADDRESS_FAULT;
                    }
                    win_scan_advance(&source, length);
                    if (pending) pending->scan_position = (size_t)source.address;
                    *result = assigned;
                    return win_crt_errno(process, 12u);
                }
                if (!short_field) ++assigned;
            }
            win_scan_advance(&source, length);
            if (short_field) {
                exhausted = 1;
                break;
            }
            converted = 1;
            continue;
        } else if (conversion == 'n') {
            value = (source.address - address) / source.unit;
        } else if (conversion < 128u && strchr("aAeEfFgG", conversion)) {
            if ((doubled && !(legacy && modifier == 'l')) || (!legacy && modifier == 'h')) break;
            if (doubled) modifier = 0u; /* msvcrt's ll leaves the floating destination as float. */
            amount = modifier ? 8u : 4u;
            const uint64_t width = limit < source.remaining ? limit : source.remaining;
            status = win_scan_float(process, &source, width, legacy, conversion, modifier, amount, &length, &consumed, &value, &exhausted);
            if (status != XXEMUL_STATUS_OK) return status;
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
            status = win_scan_integer(process, source, limit, base, conversion == 'd' || conversion == 'i',
                                      &length, &consumed, &value, &exhausted);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (!length && conversion != 'n') {
            /* A width that ends the token is not the end of the input. */
            if (!legacy && consumed && consumed >= limit) {
                win_text_input next = source;
                win_scan_advance(&next, consumed);
                exhausted = !win_text_peek(process, &next);
                if (next.status != XXEMUL_STATUS_OK) return next.status;
            }
            if (pending) win_scan_advance(&source, consumed);
            break;
        }
        if (!suppress) {
            uint64_t output;
            status = win_format_next(process, &arguments, win_word_size(process->emulator) * 8u, &output);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!win_store(process, output, (uint8_t)amount, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (conversion != 'n') ++assigned;
        }
        converted = 1;
        exhausted = 0;
        win_scan_advance(&source, length);
    }
    if (pending) pending->scan_position = (size_t)source.address;
    /* A suppressed field counts as a match only in the older libraries. */
    *result = exhausted && (legacy ? !converted : !assigned) ? UINT32_MAX : assigned;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_scan_string(xxemul_windows *process, uint64_t address, uint64_t maximum,
                                     uint64_t format_address, win_format_args arguments, int wide, int legacy,
                                     unsigned options, uint64_t *result)
{
    win_text_input source = {.address = address, .unit = wide ? 2u : 1u,
                             .last = win_word_size(process->emulator) == 4u ? UINT32_MAX : UINT64_MAX};
    source.remaining = maximum < WIN_MAX_IO / source.unit ? maximum : WIN_MAX_IO / source.unit;
    if (!address) {
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    return win_scan_input(process, source, format_address, arguments, wide, legacy, options, NULL, result);
}

typedef struct win_scan_stream_source {
    size_t fd, unit;
} win_scan_stream_source;

static int win_scan_stream_peek(xxemul_windows *process, win_text_input *source)
{
    const win_scan_stream_source *stream = source->context;
    win_crt_file_state *file = &process->crt_file_state[stream->fd];
    const size_t offset = file->scan_begin + (size_t)(source->address / source->unit) * stream->unit;
    const size_t end = offset + stream->unit;
    if (end > file->scan_capacity) {
        if (end > WIN_MAX_IO) {
            source->status = XXEMUL_STATUS_LIMIT_REACHED;
            return 0;
        }
        size_t capacity = file->scan_capacity ? file->scan_capacity * 2u : 64u;
        if (capacity < end) capacity = end;
        uint8_t *input = realloc(file->scan_input, capacity);
        if (!input) {
            source->status = XXEMUL_STATUS_OUT_OF_MEMORY;
            return 0;
        }
        file->scan_input = input;
        file->scan_capacity = capacity;
    }
    while (file->scan_end < end) {
        size_t got;
        source->status = win_crt_read_stream(process, stream->fd, file->scan_input + file->scan_end,
                                             end - file->scan_end, &got);
        file->scan_end += got;
        if (source->status != XXEMUL_STATUS_OK || !got) return 0;
    }
    const int character = stream->unit == 2u ? win_le16(file->scan_input + offset) : file->scan_input[offset];
    /* A NUL byte in a file can match %c or a scanset. Zero from peek is EOF. */
    return character ? character : 0x10000;
}

static xxemul_status win_scan_stream(xxemul_windows *process, uint64_t stream, uint64_t format,
                                    win_format_args arguments, int wide, int legacy, unsigned options, uint64_t *result)
{
    const size_t fd = win_crt_stream_fd(process, stream);
    *result = UINT32_MAX;
    if (fd >= WIN_MAX_CRT_FDS || !win_crt_handle(process, fd)) return win_crt_errno(process, 9u);
    win_crt_file_state *file = &process->crt_file_state[fd];
    const xxemul *e = process->emulator;
    const uint64_t ip = e->arch == XXEMUL_ARCH_ARM ? e->arm.pc : e->x86.ip;
    const uint64_t sp = e->arch == XXEMUL_ARCH_ARM ? e->arm.sp : e->x86.gpr[XXEMUL_X86_RSP];
    const int resume = file->scan_ip == ip && file->scan_sp == sp && file->scan_format == format;
    if (!resume) {
        const size_t unread = file->scan_end - file->scan_begin;
        if (unread && file->scan_begin) memmove(file->scan_input, file->scan_input + file->scan_begin, unread);
        file->scan_begin = 0u;
        file->scan_end = unread;
        file->scan_offset = file->scan_position = 0u;
        file->scan_assigned = 0u;
        file->scan_converted = 0;
        file->scan_arg = arguments.cursor;
        file->scan_index = arguments.index;
    }
    win_scan_stream_source context = {fd, wide && file->binary ? 2u : 1u};
    win_text_input source = {.unit = wide ? 2u : 1u, .peek = win_scan_stream_peek, .context = &context};
    source.remaining = WIN_MAX_IO / source.unit;
    xxemul_status status = win_scan_input(process, source, format, arguments, wide, legacy, options, file, result);
    if (status == XXEMUL_STATUS_INPUT_REQUIRED) {
        file->scan_ip = ip;
        file->scan_sp = sp;
        file->scan_format = format;
    } else {
        file->scan_begin += file->scan_position / source.unit * context.unit;
        file->scan_ip = 0u;
    }
    return status;
}
