/* lz32.dll: LZOpenFileA/W, LZRead, LZSeek, LZCopy, LZClose.
 * SZDD streams are decoded in place (4 KiB sliding window, 0x20 initial fill);
 * plain files and LZ write handles are ordinary file handles, matching Windows
 * lz32 handle rules. */

static int win_lz32_szdd_decode(const uint8_t *input, size_t input_size, uint8_t *output, size_t output_size)
{
    uint8_t window[4096];
    size_t ip = 0u, op = 0u, wp = 0u;
    unsigned bit = 0u;
    uint8_t flags = 0u;

    memset(window, 0x20, sizeof(window));
    while (op < output_size) {
        if (!bit) {
            if (ip >= input_size) return 0;
            flags = input[ip++];
        }
        if (flags & (uint8_t)(1u << bit)) {
            uint8_t value;
            if (ip >= input_size) return 0;
            value = input[ip++];
            output[op++] = value;
            window[wp] = value;
            wp = (wp + 1u) & 4095u;
        } else {
            unsigned position, length, i;
            if (input_size - ip < 2u) return 0;
            position = (((unsigned)input[ip] | ((unsigned)(input[ip + 1u] & 0xf0u) << 4)) + 16u) & 4095u;
            length = (unsigned)(input[ip + 1u] & 0x0fu) + 3u;
            ip += 2u;
            if (length > output_size - op) return 0;
            for (i = 0u; i < length; ++i) {
                uint8_t value = window[(position + i) & 4095u];
                output[op++] = value;
                window[wp] = value;
                wp = (wp + 1u) & 4095u;
            }
        }
        bit = (bit + 1u) & 7u;
    }
    return 1;
}

static int win_lz32_szdd_open(xxemul_windows *process, uint64_t handle)
{
    static const uint8_t szdd_magic[8] = {'S', 'Z', 'D', 'D', 0x88u, 0xf0u, 0x27u, 0x33u};
    win_handle *file = win_handle_at(process, handle);
    uint8_t header[14];
    int64_t input_size;
    uint32_t output_size;
    uint8_t *compressed = NULL, *output = NULL;
    xx_io_device *decoded_io = NULL;

    if (!file || file->kind != WIN_HANDLE_FILE || !file->io) return 0;
    input_size = xx_io_total_size(file->io);
    if (input_size < (int64_t)sizeof(header) || input_size - 14 > (int64_t)WIN_MAX_IO) return 1; /* plain uncompressed file */
    if (!xx_io_read_at(file->io, 0, header, sizeof(header))) return 1;
    if (memcmp(header, szdd_magic, sizeof(szdd_magic)) != 0 || header[8] != 'A') return 1;
    output_size = win_le32(header + 10u);
    if (output_size > WIN_MAX_IO) return 1; /* leave the raw file untouched when implausible */

    compressed = (uint8_t *)malloc((size_t)input_size - 14u);
    output = (uint8_t *)malloc(output_size ? (size_t)output_size : 1u);
    if (!compressed || !output ||
        !xx_io_read_at(file->io, 14, compressed, (size_t)input_size - 14u) ||
        !win_lz32_szdd_decode(compressed, (size_t)input_size - 14u, output, (size_t)output_size)) {
        free(compressed);
        free(output);
        win_close_handle(process, handle);
        process->last_error = 11u; /* LZERROR_BADFORMAT */
        return -1;
    }
    free(compressed);
    decoded_io = xx_io_mem_open(output, (size_t)output_size);
    if (!decoded_io) {
        free(output);
        win_close_handle(process, handle);
        process->last_error = 8u;
        return -1;
    }
    (void)xx_io_close(file->io);
    file->io = decoded_io;
    /* mapping_data is released by win_close_handle with free(). */
    file->mapping_data = output;
    file->file_access = 0x80000000u;
    process->last_error = 0u;
    return 1;
}

static int win_call_lz32(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    if (win_equal(name, "LZOpenFileA") || win_equal(name, "LZOpenFileW")) {
        char path[1024];
        uint32_t style = (uint32_t)arg[2];
        uint64_t handle;
        *result = UINT64_C(0xffffffff);
        if (!win_guest_string(process, arg[0], path, sizeof(path), name[10] == 'W')) {
            process->last_error = 87u;
            return 1;
        }
        if ((style & 0x1000u) || (style & 3u)) {
            handle = win_file_open(process, path, 0xc0000000u, (style & 0x1000u) ? 2u : 4u);
        } else {
            int open_result;
            handle = win_file_open(process, path, 0x80000000u, 3u);
            if (handle == WIN_INVALID_HANDLE) return 1;
            open_result = win_lz32_szdd_open(process, handle);
            if (open_result < 0) {
                *result = UINT64_C(0xffffffff);
                return 1;
            }
        }
        if (handle == WIN_INVALID_HANDLE) {
            *result = UINT64_C(0xffffffff);
            return 1;
        }
        if (arg[1]) {
            size_t length = strlen(path);
            /* OFSTRUCT: cBytes, fFixedDisk, nErrCode, Reserved1..2, szPathName[128]. */
            (void)win_store(process, arg[1], 1u, 136u);
            (void)win_store(process, arg[1] + 1u, 1u, 1u);
            (void)win_store(process, arg[1] + 2u, 2u, 0u); /* OFSTRUCT.nErrCode */
            if (length > 127u) length = 127u;
            (void)win_write(process, arg[1] + 6u, path, length);
            (void)win_store(process, arg[1] + 6u + length, 1u, 0u);
        }
        *result = handle;
        return 1;
    }
    if (win_equal(name, "LZRead")) {
        win_handle *file = win_handle_at(process, arg[0]);
        uint32_t count = (uint32_t)arg[2];
        uint8_t *buffer;
        ssize_t got;
        *result = UINT64_C(0xffffffff);
        if (!file || file->kind != WIN_HANDLE_FILE || !file->io) {
            process->last_error = 6u;
            return 1;
        }
        if (count > WIN_MAX_IO) {
            process->last_error = 87u;
            return 1;
        }
        if (!count) {
            *result = 0u;
            return 1;
        }
        buffer = (uint8_t *)malloc(count);
        if (!buffer) {
            process->last_error = 8u;
            return 1;
        }
        got = xx_io_read(file->io, buffer, count);
        if (got < 0) {
            free(buffer);
            process->last_error = 5u;
            return 1;
        }
        if (got && !win_write(process, arg[1], buffer, (size_t)got)) {
            free(buffer);
            process->last_error = 998u;
            return 1;
        }
        free(buffer);
        *result = (uint64_t)got;
        return 1;
    }
    if (win_equal(name, "LZSeek")) {
        win_handle *file = win_handle_at(process, arg[0]);
        int64_t position;
        *result = UINT64_C(0xffffffff);
        if (!file || file->kind != WIN_HANDLE_FILE || !file->io || arg[2] > 2u) {
            process->last_error = 6u;
            return 1;
        }
        if (xx_io_seek64(file->io, (int32_t)arg[1], (int)arg[2]) != 0 || (position = xx_io_tell(file->io)) < 0) {
            process->last_error = 87u;
            return 1;
        }
        *result = (uint32_t)position;
        return 1;
    }
    if (win_equal(name, "LZCopy")) {
        win_handle *source = win_handle_at(process, arg[0]);
        win_handle *destination = win_handle_at(process, arg[1]);
        uint8_t buffer[65536];
        uint64_t total = 0u;
        *result = UINT64_C(0xffffffff);
        if (!source || source->kind != WIN_HANDLE_FILE || !source->io ||
            !destination || destination->kind != WIN_HANDLE_FILE || !destination->io) {
            process->last_error = 6u;
            return 1;
        }
        for (;;) {
            ssize_t got = xx_io_read(source->io, buffer, sizeof(buffer));
            size_t written = 0u;
            if (got < 0) {
                process->last_error = 5u;
                return 1;
            }
            if (got == 0) break;
            while (written < (size_t)got) {
                ssize_t put = xx_io_write(destination->io, buffer + written, (size_t)got - written);
                if (put <= 0) {
                    process->last_error = 5u;
                    return 1;
                }
                written += (size_t)put;
            }
            total += (uint64_t)got;
        }
        *result = total;
        process->last_error = 0u;
        return 1;
    }
    if (win_equal(name, "LZClose")) {
        *result = UINT64_C(0xffffffff);
        if (!win_close_handle(process, arg[0])) process->last_error = 6u;
        else *result = 0u;
        return 1;
    }
    return 0;
}
