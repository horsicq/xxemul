/* CommandLineToArgvW has different rules for the executable and the rest
 * of the command line. Keep UTF-16 code units intact on all host platforms. */
static size_t win_shell_split(const wchar_t *src, uint8_t *strings, size_t *count)
{
    size_t units = 0u;
    *count = 1u;
    if (*src == L'"') {
        ++src;
        while (*src && *src != L'"') win_put16(strings + 2u * units++, (uint16_t)*src++);
        if (*src) ++src;
    } else {
        while (*src && *src != L' ' && *src != L'\t') win_put16(strings + 2u * units++, (uint16_t)*src++);
    }
    win_put16(strings + 2u * units++, 0u);
    for (;;) {
        while (*src == L' ' || *src == L'\t') ++src;
        if (!*src) break;
        ++*count;
        unsigned quoted = 0u;
        while (*src && (quoted || (*src != L' ' && *src != L'\t'))) {
            size_t slashes = 0u;
            while (*src == L'\\') {
                ++src;
                ++slashes;
            }
            const size_t literal = *src == L'"' ? slashes / 2u : slashes;
            for (size_t i = 0u; i < literal; ++i) win_put16(strings + 2u * units++, '\\');
            if (*src != L'"') {
                if (*src && (quoted || (*src != L' ' && *src != L'\t')))
                    win_put16(strings + 2u * units++, (uint16_t)*src++);
                continue;
            }
            if (slashes & 1u) win_put16(strings + 2u * units++, '"');
            else ++quoted;
            ++src;
            /* In a quote run, each group of three emits one literal quote. */
            while (*src == L'"') {
                if (++quoted == 3u) {
                    win_put16(strings + 2u * units++, '"');
                    quoted = 0u;
                }
                ++src;
            }
            if (quoted == 2u) quoted = 0u;
        }
        win_put16(strings + 2u * units++, 0u);
    }
    return units;
}

static xxemul_status win_shell_argv(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    wchar_t *line = NULL;
    *result = 0u;
    if (!arg[0] || !arg[1]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    const xxemul_status status = win_crt_read_wide_string(process, arg[0], &line);
    if (status != XXEMUL_STATUS_OK) return status;
    const size_t length = *line ? wcslen(line) : win_path_to_utf16(process->guest_program_path, NULL, 0u);
    if (length > WIN_MAX_IO) {
        free(line);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    uint8_t *strings = (uint8_t *)malloc(2u * (length + 2u));
    if (!strings) {
        free(line);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    size_t count = 1u, units;
    if (*line) units = win_shell_split(line, strings, &count);
    else units = 1u + win_path_to_utf16(process->guest_program_path, strings, length + 1u);
    free(line);

    /* A single fixed LocalAlloc block holds argv, its NULL sentinel and
     * the strings in order. The guest releases the whole result at once. */
    const size_t table = (count + 1u) * width;
    const uint64_t base = win_global_alloc(process, table + units * 2u, 0u);
    if (!base) {
        free(strings);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    int ok = win_write(process, base + table, strings, units * 2u);
    size_t offset = 0u;
    for (size_t i = 0u; ok && i < count; ++i) {
        ok = win_store(process, base + i * width, width, base + table + offset * 2u);
        while (offset < units && win_le16(strings + 2u * offset++)) {}
    }
    free(strings);
    if (!ok || !win_store(process, base + count * width, width, 0u) || !win_store(process, arg[1], 4u, count)) {
        win_global_release(process, win_global_block(process, base));
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = base;
    return XXEMUL_STATUS_OK;
}
