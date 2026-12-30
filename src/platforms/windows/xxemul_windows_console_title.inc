/* Console titles are independent of the system ACP. Store Unicode, so
 * changing the output code page only affects later ANSI conversions. */
static xxemul_status win_console_title(xxemul_windows *process, const uint64_t *arg, int set, int wide, uint64_t *result)
{
    const uint32_t page = process->console_output_page;
    const xx_codepage *cp = xx_codepage_by_number(page);
    const size_t limit = sizeof(process->console_title);
    *result = 0u;
    if (!arg[0] || (!set && !(uint32_t)arg[1])) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (set) {
        char *title = (char *)malloc(limit);
        if (!title) return XXEMUL_STATUS_OUT_OF_MEMORY;
        size_t used = 0u;
        if (wide) {
            win_path_read read = win_guest_path_text(process, arg[0], title, limit, 1);
            if (read != WIN_PATH_OK) {
                free(title);
                return win_path_fault_or_error(process, read, 87u);
            }
            used = strlen(title);
        } else {
            char *input = NULL;
            size_t length = 0u;
            xxemul_status status = win_crt_read_string(process, arg[0], &input, &length);
            if (status != XXEMUL_STATUS_OK || !input) {
                free(title);
                return status;
            }
            for (size_t i = 0u; i < length;) {
                uint32_t scalar = 0u;
                size_t count = 0u;
                if (page == 65001u) count = win_path_decode_scalar(input + i, length - i, &scalar);
                else if (!cp || xx_codepage_decode(cp, (const uint8_t *)input + i, length - i, &count, &scalar) != XX_CODEPAGE_OK || !count) {
                    count = 1u;
                    scalar = 0xfffdu;
                }
                size_t bytes = win_path_encode_scalar(scalar, title + used, limit - used);
                if (!bytes) {
                    free(input);
                    free(title);
                    process->last_error = 87u;
                    return XXEMUL_STATUS_OK;
                }
                used += bytes;
                i += count;
            }
            free(input);
            title[used] = 0;
        }
        if (win_path_to_utf16(title, NULL, 0u) < 32768u) {
            memcpy(process->console_title, title, used + 1u);
            *result = 1u;
        } else process->last_error = 87u;
        free(title);
        return XXEMUL_STATUS_OK;
    }

    const uint32_t capacity = (uint32_t)arg[1];
    const uint8_t width = wide ? 2u : 1u;
    uint32_t used = 0u;
    const char *title = process->console_title;
    const size_t length = strlen(title);
    for (size_t i = 0u; i < length && used < capacity - 1u;) {
        uint32_t scalar;
        uint8_t bytes[8];
        size_t count = 0u;
        i += win_path_decode_scalar(title + i, length - i, &scalar);
        if (wide) {
            if (scalar > 0xffffu) {
                scalar -= 0x10000u;
                win_put16(bytes, (uint16_t)(0xd800u + (scalar >> 10)));
                win_put16(bytes + 2u, (uint16_t)(0xdc00u + (scalar & 0x3ffu)));
                count = 2u;
            } else {
                win_put16(bytes, (uint16_t)scalar);
                count = 1u;
            }
        } else if (page == 65001u) count = win_path_encode_scalar(scalar, (char *)bytes, sizeof(bytes));
        else if (!cp || xx_codepage_encode(cp, scalar, bytes, sizeof(bytes), &count) != XX_CODEPAGE_OK) {
            bytes[0] = '?';
            count = 1u;
        }
        if (count >= capacity - used) break;
        if (!win_write(process, arg[0] + used * width, bytes, count * width)) return XXEMUL_STATUS_ADDRESS_FAULT;
        used += (uint32_t)count;
    }
    if (!win_store(process, arg[0] + used * width, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = used;
    return XXEMUL_STATUS_OK;
}
