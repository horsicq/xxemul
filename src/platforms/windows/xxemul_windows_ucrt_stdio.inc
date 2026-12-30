/* Copyright (c) 2026 hors<horsicq@gmail.com> */
/* __stdio_common_*: the exports of ucrtbase.dll behind every printf and scanf of
 * a program built with the Universal CRT. The first argument is a 64-bit set of
 * options. Checked against ucrtbase.dll of Windows 10.0.26100. */
#define WIN_UCRT_LEGACY_TERMINATION 1u /* _vsnprintf: a full buffer has no terminator */
#define WIN_UCRT_STANDARD_SNPRINTF 2u  /* vsnprintf: returns the length of the whole text */
#define WIN_UCRT_LEGACY_WIDE 4u        /* %s of a wide format is a wide string */
#define WIN_FORMAT_C_TERMINATION UINT64_C(0x4000000000000000)
#define WIN_FORMAT_SECURE_END UINT64_C(0x2000000000000000)
#define WIN_FORMAT_SECURE_LEGACY_RANGE UINT64_C(0x1000000000000000)

/* Returns -2 when the text and its terminator do not fit. */
static xxemul_status win_buffer_print(xxemul_windows *process, const char *module, uint64_t options, uint64_t destination, uint64_t count,
                                      uint64_t format, int wide, win_format_args *arguments, int32_t *result)
{
    static const uint8_t zero[2] = {0u, 0u};
    win_format_buffer out = {NULL, 0u, 0u, WIN_MAX_IO, wide, 0, wide && !(options & WIN_UCRT_LEGACY_WIDE)};
    uint64_t unit = wide ? 2u : 1u, written, end;
    xxemul_status status;
    if (format == 0u || (destination == 0u && count != 0u)) {
        *result = -1;
        return win_crt_errno(process, 22u);
    }
    *result = -1;
    out.count_output = win_crt_count_output(process, module);
    status = win_format_guest(process, format, wide, arguments, &out);
    const int invalid = status == XXEMUL_STATUS_INVALID_ARGUMENT;
    if (invalid) status = XXEMUL_STATUS_OK;
    if (status == XXEMUL_STATUS_OK) {
        *result = (int32_t)out.length;
        if (destination != 0u) {
            written = out.length < count ? out.length : count;
            end = written;
            if (options & WIN_UCRT_LEGACY_TERMINATION) {
                if (out.length > count) *result = -1;
            } else if (out.length >= count) {
                if (count != 0u) end = written = count - 1u;
                if (!(options & WIN_UCRT_STANDARD_SNPRINTF)) *result = count != 0u ? -2 : -1;
            }
            if (written != 0u && !win_write(process, destination, out.bytes, (size_t)(written * unit))) status = XXEMUL_STATUS_ADDRESS_FAULT;
            if (invalid && (options & WIN_UCRT_STANDARD_SNPRINTF)) end = 0u;
            if (status == XXEMUL_STATUS_OK && end < count && !win_write(process, destination + end * unit, zero, (size_t)unit)) status = XXEMUL_STATUS_ADDRESS_FAULT;
            if (status == XXEMUL_STATUS_OK && !(options & WIN_FORMAT_UCRT) &&
                (((options & (WIN_UCRT_LEGACY_TERMINATION | WIN_FORMAT_C_TERMINATION)) && out.length >= count) ||
                 ((options & WIN_FORMAT_SECURE_LEGACY_RANGE) && wide && out.length == count)))
                status = win_crt_errno(process, 34u);
        }
    }
    free(out.bytes);
    if (status == XXEMUL_STATUS_OK && invalid) {
        *result = -1;
        status = win_crt_invalid_errno(process, module, 22u);
    }
    return status;
}

/* vsprintf_s and vsnprintf_s; the latter keeps at most maximum characters. */
static xxemul_status win_buffer_print_s(xxemul_windows *process, const char *module, uint64_t options, uint64_t destination, uint64_t count,
                                        uint64_t maximum, int bounded, uint64_t format, int wide,
                                        win_format_args *arguments, int32_t *result)
{
    static const uint8_t zero[2] = {0u, 0u};
    uint64_t unit = wide ? 2u : 1u, all = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
    const uint64_t capacity = bounded && count > maximum ? maximum + 1u : count;
    int cut = bounded && (count > maximum || maximum == all);
    xxemul_status status;
    *result = -1;
    if (bounded && maximum == 0u && destination == 0u && count == 0u) {
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (format == 0u || destination == 0u || count == 0u) {
        return win_crt_invalid_errno(process, module, 22u);
    }
    if (!bounded && !wide && (options & WIN_FORMAT_SECURE_END) &&
        count > INT32_MAX && count != all) {
        if (!win_write(process, destination, zero, 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_crt_invalid_errno(process, module, 22u);
    }
    status = win_buffer_print(process, module, options, destination, capacity, format, wide, arguments, result);
    if (status != XXEMUL_STATUS_OK) return status;
    if ((options & WIN_FORMAT_SECURE_END) || (bounded && count <= maximum)) {
        /* The legacy CRT's last-element store uses guest pointer arithmetic,
         * including when SIZE_MAX wraps the address before the buffer. */
        const uint64_t end = (destination + (capacity - 1u) * unit) & all;
        if (!win_write(process, end, zero, (size_t)unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (*result >= 0) return XXEMUL_STATUS_OK;
    if (*result == -2 && cut) {
        *result = -1;
        if ((options & WIN_FORMAT_SECURE_LEGACY_RANGE) && !wide) return win_crt_errno(process, 34u);
        return XXEMUL_STATUS_OK;
    }
    if (!win_write(process, destination, zero, (size_t)unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (*result == -2) {
        status = win_crt_invalid_errno(process, module, 34u);
    }
    *result = -1;
    return status;
}

/* name is what follows "__stdio_common_". */
static xxemul_status win_ucrt_stdio(xxemul_windows *process, const char *module, const char *name, const uint64_t *arg, uint64_t *result)
{
    uint64_t options = arg[0];
    int32_t value = -1;
    xxemul_status status;
    if (win_word_size(process->emulator) == 4u) ++arg; /* options took two words */
    ++arg;
    options |= WIN_FORMAT_UCRT;
    if (win_equal(module, "ucrtbased.dll") && win_suffix(name, "scanf")) options |= WIN_SCAN_DEBUG;
    if (win_suffix(name, "_s")) options |= WIN_FORMAT_VALIDATE;
    if (win_equal(name, "vfscanf") || win_equal(name, "vfwscanf")) {
        win_format_args arguments = {arg[3], 0u, 0, 0u};
        if (!arg[0] || !arg[1]) {
            *result = UINT32_MAX;
            return win_crt_invalid_errno(process, module, 22u);
        }
        return win_scan_stream(process, arg[0], arg[1], arguments, name[2] == 'w', 0, (unsigned)options, result);
    }
    if (win_prefix(name, "vf")) {
        int wide = win_prefix(name, "vfw");
        if (!arg[0] || !arg[1]) {
            *result = UINT32_MAX;
            return win_crt_invalid_errno(process, module, 22u);
        }
        win_format_args arguments = {arg[3], 0u, 0, options | WIN_FORMAT_UCRT};
        return win_stdio_format_ex(process, module, arg[0], arg[1], wide, wide && !(options & WIN_UCRT_LEGACY_WIDE), &arguments, result);
    }
    if (strcmp(name, "vsscanf") == 0 || strcmp(name, "vswscanf") == 0) {
        win_format_args arguments = {arg[4], 0u, 0, 0u};
        return win_scan_string(process, arg[0], arg[1], arg[2], arguments, name[2] == 'w', 0, (unsigned)options, result);
    }
    if (win_prefix(name, "vsn")) {
        win_format_args arguments = {arg[5], 0u, 0, options};
        status = win_buffer_print_s(process, module, options, arg[0], arg[1], arg[2], 1, arg[3], name[3] == 'w', &arguments, &value);
    }
    else {
        int wide = name[2] == 'w';
        win_format_args arguments = {arg[4], 0u, 0, options};
        if (win_suffix(name, "_s")) status = win_buffer_print_s(process, module, options, arg[0], arg[1], 0u, 0, arg[2], wide, &arguments, &value);
        else status = win_buffer_print(process, module, options, arg[0], arg[1], arg[2], wide, &arguments, &value);
    }
    *result = (uint32_t)value;
    return status;
}
