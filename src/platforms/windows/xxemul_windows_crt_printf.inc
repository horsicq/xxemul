/* SPDX-License-Identifier: MIT */

#if defined(_WIN32)
/* Only forward a format that win_format_guest constructed for one double.
 * The native va_list never contains a pointer into guest memory. */
static int win_crt_host_printf(const win_crt_host_module *module, int legacy, uint64_t options,
                              char *buffer, size_t capacity, const char *format, ...)
{
    const FARPROC entry = buffer ? module->format : module->format_count;
    va_list args;
    int count;
    if (!entry || !module->locale) return -1;
    va_start(args, format);
    if (!legacy) {
        int (__cdecl *call)(uint64_t, char *, size_t, const char *, _locale_t, va_list);
        memcpy(&call, &entry, sizeof(call));
        count = call((options & UINT64_C(0x38)) | 2u, buffer, capacity, format, module->locale, args);
    } else if (buffer) {
        int (__cdecl *call)(char *, size_t, const char *, _locale_t, va_list);
        memcpy(&call, &entry, sizeof(call));
        count = call(buffer, capacity, format, module->locale, args);
    } else {
        int (__cdecl *call)(const char *, _locale_t, va_list);
        memcpy(&call, &entry, sizeof(call));
        count = call(format, module->locale, args);
    }
    va_end(args);
    return count;
}

static int win_crt_print_exp2(char *text, int count, const char *format)
{
    const char *width = format + 1;
    while (*width && strchr("-+ #0", *width)) ++width;
    const unsigned long minimum = strtoul(width, NULL, 10);
    for (char *at = text; *at; ++at) {
        if ((*at != 'E' && *at != 'e') || (at[1] != '+' && at[1] != '-') ||
            at[2] != '0' || !win_text_digit(at[3]) || !win_text_digit(at[4]) || win_text_digit(at[5])) continue;
        memmove(at + 2, at + 3, strlen(at + 3) + 1u);
        --count;
        if ((unsigned long)count < minimum) {
            if (memchr(format, '-', (size_t)(width - format))) {
                text[count] = ' ';
                text[++count] = '\0';
            } else {
                char *padding = text;
                const int zero = memchr(format, '0', (size_t)(width - format)) != NULL && text[0] != ' ';
                if (zero && (*padding == '+' || *padding == '-' || *padding == ' ')) ++padding;
                memmove(padding + 1, padding, strlen(padding) + 1u);
                *padding = zero ? '0' : ' ';
                ++count;
            }
        }
        break;
    }
    return count;
}
#endif

static int win_crt_print_fp(xxemul_windows *process, uint64_t options, char *buffer, size_t capacity,
                            const char *format, double value)
{
#if defined(_WIN32)
    const int legacy = !(options & WIN_FORMAT_UCRT);
    const int saved_errno = errno;
    const DWORD last_error = GetLastError();
    const win_crt_host_module *module = win_crt_host_get(legacy ? WIN_CRT_HOST_MSVCRT : WIN_CRT_HOST_UCRT);
    int *module_errno = module->get_errno ? module->get_errno() : &errno;
    const int saved_module_errno = *module_errno;
    uint64_t output_format = 0u;
    int count;
#if WIN_MATH_NATIVE_MXCSR
    const unsigned mxcsr = _mm_getcsr();
    const xxemul *e = process->emulator;
    if (!legacy && (options & 0x20u) && e->arch == XXEMUL_ARCH_X86)
        _mm_setcsr(0x1f80u | (win_word_size(e) == 4u ? ((e->x87_control & 0xc00u) << 3u) : e->x86_mxcsr & 0x6000u));
#endif
    if (legacy && !win_load(process, process->runtime_base + WIN_CRT_OUTPUT_FORMAT_OFFSET, 4u, &output_format)) {
        count = -1;
    } else if (legacy && (output_format & 1u)) {
        count = win_crt_host_printf(module, legacy, options, NULL, 0u, format, value);
        if (count >= 0 && (size_t)count <= WIN_MAX_IO) {
            char *temporary = malloc((size_t)count + 1u);
            if (temporary) {
                count = win_crt_host_printf(module, legacy, options, temporary, (size_t)count + 1u, format, value);
                if (count >= 0) {
                    count = win_crt_print_exp2(temporary, count, format);
                    if (buffer && (size_t)count < capacity) memcpy(buffer, temporary, (size_t)count + 1u);
                }
                free(temporary);
            } else count = -1;
        }
    } else {
        count = win_crt_host_printf(module, legacy, options, buffer, capacity, format, value);
    }
#if WIN_MATH_NATIVE_MXCSR
    _mm_setcsr(mxcsr);
#endif
    *module_errno = saved_module_errno;
    errno = saved_errno;
    SetLastError(last_error);
    return count;
#else
    (void)process;
    (void)options;
    /* Match the Windows host formatter's C locale without changing the process locale. */
    locale_t locale = win_text_c_locale();
    if (!locale) return -1;
    locale_t previous = uselocale(locale);
    if (!previous) return -1;
    const int count = snprintf(buffer, capacity, format, value);
    (void)uselocale(previous);
    return count;
#endif
}
