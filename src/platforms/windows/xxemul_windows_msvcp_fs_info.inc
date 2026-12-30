/* The filesystem wrappers in the desktop CRT can also be linked into the
 * guest. They call the Win32 information classes directly. */
static xxemul_status win_fs_get_information(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint32_t kind = (uint32_t)arg[1];
    const win_handle *entry = win_fs_file_handle(process, arg[0]);
    uint8_t attributes[36] = {0}, info[40] = {0};
    char path[2048];
    size_t size;
    if (!entry) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    switch (kind) {
        case 0u: size = 40u; break; /* FileBasicInfo */
        case 1u: size = 24u; break; /* FileStandardInfo */
        case 9u: size = 8u; break;  /* FileAttributeTagInfo */
        case 18u: size = 24u; break; /* FileIdInfo */
        default:
            process->last_error = 50u;
            return XXEMUL_STATUS_OK;
    }
    if ((uint32_t)arg[3] < size) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    uint32_t error = win_fs_handle_path(process, entry, path);
    if (!error) error = win_query_file_attributes(process, path, attributes, 1);
    if (error) {
        process->last_error = error;
        return XXEMUL_STATUS_OK;
    }
    const uint32_t flags = win_le32(attributes);
    switch (kind) {
        case 0u:
            win_put64(info, win_le64(attributes + 4u));
            win_put64(info + 8u, win_le64(attributes + 12u));
            win_put64(info + 16u, win_le64(attributes + 20u));
            win_put64(info + 24u, win_le64(attributes + 20u));
            win_put32(info + 32u, flags);
            break;
        case 1u: {
            uint64_t bytes = ((uint64_t)win_le32(attributes + 28u) << 32u) | win_le32(attributes + 32u);
            const int64_t open_size = entry->io ? xx_io_size(entry->io) : -1;
            if (open_size >= 0) bytes = (uint64_t)open_size;
            win_put64(info, (bytes + 4095u) & ~UINT64_C(4095));
            win_put64(info + 8u, bytes);
            win_put32(info + 16u, 1u);
            info[20] = (uint8_t)((entry->flags & WIN_FILE_DISPOSITION_DELETE) != 0u);
            info[21] = (uint8_t)(entry->kind == WIN_HANDLE_DIRECTORY);
            break;
        }
        case 9u:
            win_put32(info, flags);
            break;
        case 18u: {
            /* The journal exposes a canonical name per file. Use it for
             * identity so separately opened handles compare the same. */
            uint64_t identity = UINT64_C(14695981039346656037);
            for (const char *at = path; *at; ++at) {
                uint8_t byte = (uint8_t)*at;
                if (byte >= 'A' && byte <= 'Z') byte = (uint8_t)(byte + ('a' - 'A'));
                identity = (identity ^ byte) * UINT64_C(1099511628211);
            }
            win_put64(info, (uint8_t)path[0]);
            win_put64(info + 8u, identity);
            break;
        }
        default:
            break;
    }
    if (!win_write(process, arg[2], info, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fs_seek_to(xxemul_windows *process, uint64_t handle, uint64_t position, uint64_t *result)
{
    const int split = win_word_size(process->emulator) == 4u;
    const uint64_t args[5] = {handle, split ? (uint32_t)position : position,
        split ? position >> 32u : 0u, 0u, 0u};
    return win_fs_kernel(process, "SetFilePointerEx", args, result);
}

static xxemul_status win_fs_set_information(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const win_handle *entry = win_fs_file_handle(process, arg[0]);
    const uint32_t kind = (uint32_t)arg[1];
    const uint32_t size = (uint32_t)arg[3];
    if (!entry) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (kind == 6u) { /* FileEndOfFileInfo */
        uint64_t position, sought = 0u;
        if (size < 8u) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_load(process, arg[2], 8u, &position)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const int64_t old = entry->io ? xx_io_tell(entry->io) : -1;
        if (old < 0 || position > (uint64_t)INT64_MAX) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        xxemul_status status = win_fs_seek_to(process, arg[0], position, &sought);
        if (status != XXEMUL_STATUS_OK || !sought) return status;
        status = win_fs_kernel(process, "SetEndOfFile", arg, result);
        const uint32_t error = process->last_error;
        (void)win_fs_seek_to(process, arg[0], (uint64_t)old, &sought);
        process->last_error = error;
        return status;
    }
    if (kind == 0u) { /* FileBasicInfo */
        uint8_t data[40];
        char path[2048], host[WIN_HOST_PATH_CAPACITY];
        if (size < sizeof(data)) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        if (!(entry->file_access & UINT32_C(0x40000100)) || win_file_host_protected(process, entry)) {
            process->last_error = 5u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_read(process, arg[2], data, sizeof(data))) return XXEMUL_STATUS_ADDRESS_FAULT;
        uint32_t error = win_fs_handle_path(process, entry, path);
        if (error) {
            process->last_error = error;
            return XXEMUL_STATUS_OK;
        }
        const uint32_t flags = win_le32(data + 32u);
        if (flags) {
            error = win_set_file_attributes(process, path, flags);
            if (error) {
                process->last_error = error;
                return XXEMUL_STATUS_OK;
            }
        }
        const uint64_t times[3] = {win_le64(data), win_le64(data + 8u), win_le64(data + 16u)};
        unsigned mask = 0u;
        for (size_t i = 0u; i < 3u; ++i) {
            if (times[i] && times[i] != UINT64_MAX) mask |= 1u << i;
        }
        if (mask) {
            if (!win_guest_path(process, path, host, sizeof(host))) {
                process->last_error = process->path_error ? process->path_error : 3u;
                return XXEMUL_STATUS_OK;
            }
            return win_set_path_times(process, host, times, mask, result);
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    process->last_error = 50u;
    return XXEMUL_STATUS_OK;
}
