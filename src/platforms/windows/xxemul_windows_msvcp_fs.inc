static xxemul_status win_call(xxemul_windows *process, const win_api *api, const uint64_t *arg, uint64_t *result);

enum {
    WIN_FS_FOLLOW = 1u, WIN_FS_ATTRIBUTES = 2u, WIN_FS_REPARSE_TAG = 4u,
    WIN_FS_SIZE = 8u, WIN_FS_LINK_COUNT = 16u, WIN_FS_WRITE_TIME = 32u,
    WIN_FS_DIRECTORY_ATTRIBUTE = 0x10u, WIN_FS_REPARSE_ATTRIBUTE = 0x400u
};

static xxemul_status win_fs_kernel(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    win_api api = {0};
    (void)win_copy(api.name, sizeof(api.name), name);
    (void)win_copy(api.module, sizeof(api.module), "kernel32.dll");
    return win_call(process, &api, arg, result);
}

static uint32_t win_fs_path(xxemul_windows *process, uint64_t address, char path[1024])
{
    const win_path_read read = win_guest_path_text(process, address, path, 1024u, 1);
    if (read == WIN_PATH_OK) return 0u;
    return read == WIN_PATH_INVALID_TEXT ? 123u : win_path_error(read, 206u);
}

static uint32_t win_fs_lookup(xxemul_windows *process, uint64_t address, uint8_t attributes[36], int extended)
{
    char path[1024];
    const uint32_t error = win_fs_path(process, address, path);
    return error ? error : win_query_file_attributes(process, path, attributes, extended);
}

static int win_fs_missing(uint32_t error)
{
    return error == 2u || error == 3u || error == 53u || error == 64u || error == 123u || error == 267u;
}

static uint32_t win_fs_api_error(const xxemul_windows *process)
{
    return process->last_error ? process->last_error : 31u; /* ERROR_GEN_FAILURE */
}

static const win_handle *win_fs_file_handle(xxemul_windows *process, uint64_t handle)
{
    const win_handle *entry = win_handle_at(process, handle);
    return entry && (entry->kind == WIN_HANDLE_FILE || entry->kind == WIN_HANDLE_DIRECTORY) ? entry : NULL;
}

static uint32_t win_fs_handle_path(xxemul_windows *process, const win_handle *entry, char path[2048])
{
    char root[WIN_HOST_PATH_CAPACITY];
    if (!entry || !entry->file_path[0]) return 6u;
    if (entry->kind == WIN_HANDLE_DIRECTORY || entry->module_file_data) {
        if (!win_copy(path, 2048u, entry->file_path)) return 206u;
    } else {
        const char drive = win_host_drive_root(process, entry->file_path, root, sizeof(root));
        const char *relative = drive ? xxemul_host_path_relative(root, entry->file_path) : NULL;
        if (!relative) {
            if (!win_drive_image(process, entry->file_path, &relative)) return 3u;
            if (!win_copy(path, 2048u, entry->file_path)) return 206u;
        } else {
            const int length = snprintf(path, 2048u, "%c:\\%s", drive, relative);
            if (length < 0 || length >= 2048) return 206u;
        }
    }
    for (char *at = path; *at; ++at) if (*at == '/') *at = '\\';
    return 0u;
}

static xxemul_status win_fs_final_path(xxemul_windows *process, const uint64_t *arg,
                                       uint64_t *length, uint32_t *error, int wide)
{
    char path[2052] = "\\\\?\\", native[2080];
    const uint32_t flags = (uint32_t)arg[3] & ~8u; /* FILE_NAME_OPENED */
    *error = win_fs_handle_path(process, win_fs_file_handle(process, arg[0]), path + 4u);
    if (*error) return XXEMUL_STATUS_OK;
    const char *text = path;
    if (flags == 4u) text += 6u; /* VOLUME_NAME_NONE */
    else if (flags == 2u) {
        unsigned drive = (unsigned)(toupper((unsigned char)path[4]) - 'A');
        snprintf(native, sizeof(native), "\\Device\\HarddiskVolume%u%s", drive + 1u, path + 6u);
        text = native;
    } else if (flags != 0u) {
        *error = flags == 1u ? 3u : 87u;
        return XXEMUL_STATUS_OK;
    }
    const size_t units = wide ? win_path_to_utf16(text, NULL, 0u) : win_path_to_ansi(text, NULL, 0u);
    if (units == SIZE_MAX) {
        *error = 206u;
    } else {
        const int fits = (uint32_t)arg[2] > units;
        if (fits && !win_write_path(process, arg[1], text, units + 1u, wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *length = units + (!fits && wide); /* only the W function counts the zero and has an error */
        if (!fits && wide) *error = 8u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fs_handle_attributes(xxemul_windows *process, const uint64_t *arg, uint32_t *error)
{
    char path[2048];
    uint8_t data[36] = {0};
    *error = win_fs_handle_path(process, win_fs_file_handle(process, arg[0]), path);
    if (!*error) *error = win_query_file_attributes(process, path, data, 0);
    if (!*error && !win_write(process, arg[1], data, 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static int win_fs_same_path(xxemul_windows *process, const char *first, const char *second)
{
    char from[WIN_HOST_PATH_CAPACITY], to[WIN_HOST_PATH_CAPACITY];
    const char *left = NULL, *right = NULL;
    struct xxemul_fat *volume = win_drive_image(process, first, &left);
    if (volume) return volume == win_drive_image(process, second, &right) && win_equal(left, right);
    return win_guest_path(process, first, from, sizeof(from)) &&
           win_guest_path(process, second, to, sizeof(to)) && win_equal(from, to);
}

static uint32_t win_fs_copy(xxemul_windows *process, const uint64_t *arg, uint64_t *copied)
{
    char source[1024], target[1024];
    const uint32_t options = (uint32_t)arg[2] & 15u;
    uint32_t error = win_fs_path(process, arg[0], source);
    if (!error) error = win_fs_path(process, arg[1], target);
    if (!error) error = win_file_name_error(source, 0);
    if (!error) error = win_file_name_error(target, 0);
    if (error) return error;
    if (win_fs_same_path(process, source, target)) {
        uint8_t data[36] = {0};
        error = win_query_file_attributes(process, source, data, 0);
        if (error) return error;
        if (win_le32(data) & WIN_FS_DIRECTORY_ATTRIBUTE) return 5u;
        return options == 0u ? 80u : 32u;
    }
    if (options == 1u || options == 4u) {
        uint8_t from[36] = {0}, to[36] = {0};
        error = win_query_file_attributes(process, source, from, 1);
        if (error) return error;
        if (win_le32(from) & WIN_FS_DIRECTORY_ATTRIBUTE) return 5u;
        error = win_query_file_attributes(process, target, to, 1);
        if (!error) {
            if (win_le32(to) & WIN_FS_DIRECTORY_ATTRIBUTE) return 5u;
            if (options == 1u || win_le64(from + 20u) <= win_le64(to + 20u)) return 0u;
        } else if (!win_fs_missing(error)) return error;
        error = win_copy_file(process, source, target, error != 0u);
    } else {
        error = win_copy_file(process, source, target, options != 2u);
    }
    *copied = error == 0u;
    return error;
}

static xxemul_status win_fs_stats(xxemul_windows *process, const uint64_t *arg, uint64_t *error)
{
    const uint32_t flags = (uint32_t)arg[2], hint = (uint32_t)arg[3];
    uint32_t pending = flags & ~UINT32_C(1);
    uint8_t attributes[36] = {0};
    uint32_t file_flags;
    if ((flags & (WIN_FS_FOLLOW | WIN_FS_REPARSE_TAG)) == (WIN_FS_FOLLOW | WIN_FS_REPARSE_TAG)) {
        *error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (flags & ~UINT32_C(0x3f)) {
        *error = 50u;
        return XXEMUL_STATUS_OK;
    }
    if ((pending & WIN_FS_ATTRIBUTES) && hint != UINT32_MAX &&
        (!(flags & WIN_FS_FOLLOW) || !(hint & WIN_FS_REPARSE_ATTRIBUTE))) {
        if (!win_store(process, arg[1] + 16u, 4u, hint)) return XXEMUL_STATUS_ADDRESS_FAULT;
        pending &= ~UINT32_C(2);
    }
    if (!pending) return XXEMUL_STATUS_OK;
    *error = win_fs_lookup(process, arg[0], attributes, 1);
    if (*error) return XXEMUL_STATUS_OK;
    file_flags = win_le32(attributes);
    if ((file_flags & WIN_FS_REPARSE_ATTRIBUTE) && (flags & (WIN_FS_FOLLOW | WIN_FS_REPARSE_TAG))) {
        *error = 50u;
        return XXEMUL_STATUS_OK;
    }
    /* Stats fields are at the same offsets in both guest ABIs. Leave the
     * caller's cache mask at offset 28 untouched. */
    if (((pending & WIN_FS_ATTRIBUTES) && !win_store(process, arg[1] + 16u, 4u, file_flags)) ||
        ((pending & WIN_FS_REPARSE_TAG) && !win_store(process, arg[1] + 20u, 4u, 0u)) ||
        ((pending & WIN_FS_SIZE) && !win_store(process, arg[1] + 8u, 8u,
            ((uint64_t)win_le32(attributes + 28u) << 32u) | win_le32(attributes + 32u))) ||
        ((pending & WIN_FS_LINK_COUNT) && !win_store(process, arg[1] + 24u, 4u, 1u)) ||
        ((pending & WIN_FS_WRITE_TIME) && !win_store(process, arg[1], 8u, win_le64(attributes + 20u))))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fs_convert(xxemul_windows *process, enum win_msvcp_fs_operation operation,
                                    const uint64_t *arg, uint64_t *length, uint32_t *error)
{
    const int narrow_to_wide = operation == WIN_FS_NARROW_TO_WIDE;
    const int strict_wide = operation == WIN_FS_WIDE_TO_NARROW;
    const int unicode = (uint32_t)arg[0] == 65001u || (uint32_t)arg[0] == 54936u;
    uint64_t args[8] = {arg[0], narrow_to_wide ? 8u : strict_wide && unicode ? 0x80u : 0x400u,
        arg[1], arg[2], arg[3], arg[4], 0u, 0u};
    xxemul_status status;
    win_allocation *used_default = NULL;
    if (strict_wide && !unicode) {
        args[7] = win_heap_alloc(process, 4u);
        used_default = win_find_allocation(process, args[7]);
        if (!used_default) {
            *error = 8u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, args[7], 4u, 0u)) {
            win_allocation_release(process, used_default);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    status = win_fs_kernel(process, narrow_to_wide ? "MultiByteToWideChar" : "WideCharToMultiByte",
        args, length);
    if (status == XXEMUL_STATUS_OK && !*length && !narrow_to_wide && process->last_error == 1004u) {
        uint64_t retry[8] = {arg[0], 0u, arg[1], arg[2], arg[3], arg[4], 0u, 0u};
        status = win_fs_kernel(process, "WideCharToMultiByte", retry, length);
    }
    if (used_default) {
        uint64_t substituted = 0u;
        if (status == XXEMUL_STATUS_OK && !win_load(process, args[7], 4u, &substituted))
            status = XXEMUL_STATUS_ADDRESS_FAULT;
        else if (status == XXEMUL_STATUS_OK && substituted) {
            *length = 0u;
            *error = 1113u; /* ERROR_NO_UNICODE_TRANSLATION */
        }
        win_allocation_release(process, used_default);
    }
    if (!*length && !*error) *error = win_fs_api_error(process);
    return status;
}

static xxemul_status win_fs_remove(xxemul_windows *process, uint64_t target, uint64_t *removed, uint32_t *error)
{
    uint8_t data[36] = {0};
    const uint64_t args[1] = {target};
    *error = win_fs_lookup(process, target, data, 0);
    if (*error) {
        if (win_fs_missing(*error)) *error = 0u;
        return XXEMUL_STATUS_OK;
    }
    const char *function = (win_le32(data) & WIN_FS_DIRECTORY_ATTRIBUTE) ? "RemoveDirectoryW" : "DeleteFileW";
    xxemul_status status = win_fs_kernel(process, function, args, removed);
    if (!*removed && status == XXEMUL_STATUS_OK) {
        *error = win_fs_api_error(process);
        if (win_fs_missing(*error)) *error = 0u;
    }
    return status;
}

static xxemul_status win_fs_resize(xxemul_windows *process, uint8_t width, const uint64_t *arg, uint32_t *error)
{
    const uint64_t size = width == 4u ? (uint32_t)arg[1] | (arg[2] << 32u) : arg[1];
    if (size > (uint64_t)INT64_MAX) {
        *error = 87u;
        return XXEMUL_STATUS_OK;
    }
    const uint64_t open[7] = {arg[0], UINT64_C(0x40000000), 7u, 0u, 3u, 0u, 0u};
    uint64_t handle = 0u, changed = 0u;
    xxemul_status status = win_fs_kernel(process, "CreateFileW", open, &handle);
    if (status != XXEMUL_STATUS_OK) return status;
    if (handle == WIN_INVALID_HANDLE) {
        *error = win_fs_api_error(process);
        return XXEMUL_STATUS_OK;
    }
    const uint64_t seek[5] = {handle, width == 4u ? (uint32_t)size : size,
        width == 4u ? size >> 32u : 0u, 0u, 0u};
    status = win_fs_kernel(process, "SetFilePointerEx", seek, &changed);
    if (status == XXEMUL_STATUS_OK && changed)
        status = win_fs_kernel(process, "SetEndOfFile", &handle, &changed);
    if (!changed) *error = win_fs_api_error(process);
    (void)win_close_handle(process, handle);
    return status;
}

static xxemul_status win_fs_set_write_time(xxemul_windows *process, uint8_t width,
                                          const uint64_t *arg, uint32_t *error)
{
    char guest[1024], path[WIN_HOST_PATH_CAPACITY];
    const uint64_t stamp = width == 4u ? (uint32_t)arg[0] | (arg[1] << 32u) : arg[0];
    const uint64_t times[3] = {0u, 0u, stamp};
    *error = win_fs_path(process, arg[width == 4u ? 2u : 1u], guest);
    if (*error) return XXEMUL_STATUS_OK;
    if (!win_guest_path(process, guest, path, sizeof(path)) || win_equal(path, process->program_path)) {
        *error = process->path_error ? process->path_error : 5u;
        return XXEMUL_STATUS_OK;
    }
    uint64_t changed = 0u;
    const xxemul_status status = win_set_path_times(process, path, times, 4u, &changed);
    if (!changed) *error = win_fs_api_error(process);
    return status;
}

static xxemul_status win_fs_space(xxemul_windows *process, const uint64_t *arg, uint32_t *error)
{
    uint64_t written = 0u;
    xxemul_status status = win_drive_space_call(process, "GetDiskFreeSpaceExW", arg, &written);
    if (status != XXEMUL_STATUS_OK || written) return status;
    *error = win_fs_api_error(process);
    if (*error == 267u) {
        uint8_t data[36] = {0};
        *error = win_fs_lookup(process, arg[0], data, 0);
        if (!*error) {
            /* The modeled volumes share one disk geometry. */
            const uint64_t args[4] = {0u, arg[1], arg[2], arg[3]};
            status = win_drive_space_call(process, "GetDiskFreeSpaceExW", args, &written);
            if (status != XXEMUL_STATUS_OK || written) return status;
            *error = win_fs_api_error(process);
        }
    }
    for (size_t i = 1u; i < 4u; ++i) {
        if (!win_store(process, arg[i], 8u, UINT64_MAX)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fs_reparse_name(xxemul_windows *process, const uint64_t *arg, uint32_t *error)
{
    uint8_t data[16];
    if (!win_read(process, arg[0], data, sizeof(data))) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint32_t tag = win_le32(data);
    const unsigned header = tag == UINT32_C(0xa000000c) ? 20u : 16u;
    if (tag != UINT32_C(0xa000000c) && tag != UINT32_C(0xa0000003)) {
        *error = 4393u; /* ERROR_REPARSE_TAG_INVALID */
        return XXEMUL_STATUS_OK;
    }
    const unsigned data_end = 8u + win_le16(data + 4u);
    const int has_print_name = win_le16(data + 14u) != 0u;
    const unsigned offset = win_le16(data + (has_print_name ? 12u : 8u));
    const unsigned length = win_le16(data + (has_print_name ? 14u : 10u));
    if (((offset | length) & 1u) || header + offset + length > data_end) {
        *error = 4392u; /* ERROR_INVALID_REPARSE_DATA */
        return XXEMUL_STATUS_OK;
    }
    if (!win_store(process, arg[1], win_word_size(process->emulator), arg[0] + header + offset) ||
        !win_store(process, arg[2], 2u, length / 2u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_msvcp_fs_call(xxemul_windows *process, const win_msvcp_fs_export *entry,
                                      const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint32_t previous = process->last_error;
    uint32_t error = 0u;
    uint64_t value = 0u;
    int pair = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    process->last_error = 0u;
    switch (entry->operation) {
        case WIN_FS_FULL_PATH: {
            const uint64_t args[4] = {arg[0], arg[1], arg[2], 0u};
            status = win_full_path_name_call(process, "GetFullPathNameW", args, &value);
            if (!value) error = win_fs_api_error(process);
            pair = 1;
            break;
        }
        case WIN_FS_CURRENT_PATH:
            status = win_current_directory_call(process, "GetCurrentDirectoryW", arg, &value);
            if (!value) error = win_fs_api_error(process);
            pair = 1;
            break;
        case WIN_FS_TEMP_PATH: {
            const uint64_t args[2] = {261u, arg[0]};
            status = win_temp_call(process, "GetTempPathW", args, &value);
            if (!value) error = win_fs_api_error(process);
            pair = 1;
            break;
        }
        case WIN_FS_SET_CURRENT_PATH:
            status = win_current_directory_call(process, "SetCurrentDirectoryW", arg, &value);
            if (!value) error = win_fs_api_error(process);
            break;
        case WIN_FS_OPEN_HANDLE: {
            const uint64_t args[7] = {arg[1], (uint32_t)arg[2], 7u, 0u, 3u, (uint32_t)arg[3], 0u};
            status = win_fs_kernel(process, "CreateFileW", args, &value);
            if (value == WIN_INVALID_HANDLE) error = win_fs_api_error(process);
            if (!win_store(process, arg[0], width, value)) {
                if (!error && value) (void)win_close_handle(process, value);
                status = XXEMUL_STATUS_ADDRESS_FAULT;
            }
            break;
        }
        case WIN_FS_HANDLE_ATTRIBUTES:
            status = win_fs_handle_attributes(process, arg, &error);
            break;
        case WIN_FS_FINAL_PATH:
            status = win_fs_final_path(process, arg, &value, &error, 1);
            pair = 1;
            break;
        case WIN_FS_CLOSE_HANDLE:
            if (win_fs_file_handle(process, arg[0])) (void)win_close_handle(process, arg[0]);
            break;
        case WIN_FS_ITERATOR_CLOSE: {
            const win_handle *prior = win_handle_at(process, arg[0]);
            if (prior && prior->kind == WIN_HANDLE_FIND) (void)win_close_handle(process, arg[0]);
            break;
        }
        case WIN_FS_ITERATOR_OPEN: {
            uint64_t existing;
            if (!win_load(process, arg[1], width, &existing)) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
                break;
            }
            const win_handle *prior = win_handle_at(process, existing);
            if (prior && prior->kind == WIN_HANDLE_FIND) (void)win_close_handle(process, existing);
            const uint64_t args[6] = {arg[0], 1u, arg[2], 0u, 0u, 0u};
            status = win_find_first(process, args, 1, 1, &value);
            if (value == WIN_INVALID_HANDLE) error = win_fs_api_error(process);
            if (!win_store(process, arg[1], width, value)) {
                if (!error && value) (void)win_close_handle(process, value);
                status = XXEMUL_STATUS_ADDRESS_FAULT;
            }
            break;
        }
        case WIN_FS_ITERATOR_ADVANCE:
            status = win_find_next(process, arg, 1, &value);
            if (!value) error = win_fs_api_error(process);
            break;
        case WIN_FS_CODE_PAGE:
            /* The modeled CRT currently offers the C and CP1252 locales. */
            break;
        case WIN_FS_NARROW_TO_WIDE:
        case WIN_FS_WIDE_TO_NARROW:
        case WIN_FS_WIDE_TO_NARROW_REPLACE:
            status = win_fs_convert(process, entry->operation, arg, &value, &error);
            pair = 1;
            break;
        case WIN_FS_STATS:
            status = win_fs_stats(process, arg, &value);
            error = (uint32_t)value;
            break;
        case WIN_FS_COPY:
            error = win_fs_copy(process, arg, &value);
            pair = 1;
            break;
        case WIN_FS_REMOVE:
            status = win_fs_remove(process, arg[0], &value, &error);
            pair = 1;
            break;
        case WIN_FS_CREATE_DIRECTORY:
        case WIN_FS_CREATE_DIRECTORY_TEMPLATE: {
            const uint64_t args[1] = {arg[entry->operation == WIN_FS_CREATE_DIRECTORY_TEMPLATE ? 1u : 0u]};
            status = win_change_host_directory(process, "CreateDirectoryW", args, &value);
            if (!value) {
                error = process->last_error ? process->last_error : 112u;
                if (error == 183u || error == 80u) {
                    uint8_t data[36] = {0};
                    const uint32_t query = win_fs_lookup(process, args[0], data, 0);
                    if (!query && (win_le32(data) & WIN_FS_DIRECTORY_ATTRIBUTE)) error = 0u;
                    else if (query) error = query;
                }
            }
            pair = 1;
            break;
        }
        case WIN_FS_RENAME: {
            const uint64_t args[3] = {arg[0], arg[1], 3u}; /* REPLACE_EXISTING | COPY_ALLOWED */
            status = win_fs_kernel(process, "MoveFileExW", args, &value);
            if (!value) error = win_fs_api_error(process);
            break;
        }
        case WIN_FS_EQUIVALENT: {
            char first[1024], second[1024];
            uint8_t data[36] = {0};
            error = win_fs_path(process, arg[0], first);
            if (!error) error = win_query_file_attributes(process, first, data, 0);
            if (!error) error = win_fs_path(process, arg[1], second);
            if (!error) error = win_query_file_attributes(process, second, data, 0);
            if (!error) value = (unsigned)win_fs_same_path(process, first, second);
            pair = 1;
            break;
        }
        case WIN_FS_PERMISSIONS: {
            uint8_t data[36] = {0};
            error = win_fs_lookup(process, arg[0], data, 0);
            if (!error) {
                const uint32_t old = win_le32(data);
                const uint32_t next = (old & ~UINT32_C(1)) | (uint32_t)((uint8_t)arg[2] != 0u);
                if (old != next) {
                    const uint64_t args[2] = {arg[0], next ? next : 0x80u};
                    status = win_fs_kernel(process, "SetFileAttributesW", args, &value);
                    if (!value) error = win_fs_api_error(process);
                }
            }
            break;
        }
        case WIN_FS_SPACE:
            status = win_fs_space(process, arg, &error);
            break;
        case WIN_FS_RESIZE:
            status = win_fs_resize(process, width, arg, &error);
            break;
        case WIN_FS_SET_WRITE_TIME:
            status = win_fs_set_write_time(process, width, arg, &error);
            break;
        case WIN_FS_READ_REPARSE:
            error = win_fs_file_handle(process, arg[0]) ? 4390u : 6u; /* ERROR_NOT_A_REPARSE_POINT */
            break;
        case WIN_FS_IS_JUNCTION:
            if (!win_load(process, arg[0], 4u, &value)) status = XXEMUL_STATUS_ADDRESS_FAULT;
            else error = value == UINT32_C(0xa0000003) ? 1u : 0u;
            break;
        case WIN_FS_READ_REPARSE_NAME:
            status = win_fs_reparse_name(process, arg, &error);
            break;
        case WIN_FS_FILE_ID: {
            const uint64_t open[7] = {arg[1], 0x80u, 7u, 0u, 3u, 0x02000000u, 0u};
            uint64_t handle = 0u;
            status = win_fs_kernel(process, "CreateFileW", open, &handle);
            if (status != XXEMUL_STATUS_OK) break;
            if (handle == WIN_INVALID_HANDLE) {
                error = win_fs_api_error(process);
                break;
            }
            const uint64_t args[4] = {handle, 18u, arg[0], 24u};
            status = win_fs_kernel(process, "GetFileInformationByHandleEx", args, &value);
            if (!value) error = win_fs_api_error(process);
            (void)win_close_handle(process, handle);
            break;
        }
        default:
            /* The journal does not expose host links or reparse targets. */
            error = 50u; /* ERROR_NOT_SUPPORTED */
            break;
    }
    process->last_error = previous;
    *result = pair ? (uint32_t)value | ((uint64_t)error << 32u) : error;
    if (pair && width == 4u) process->emulator->x86.gpr[XXEMUL_X86_RDX] = error;
    return status;
}
