/* SPDX-License-Identifier: MIT */

#if defined(_WIN32)
struct win_resource_update {
    uint32_t guest_handle;
    HANDLE editor, source;
    BY_HANDLE_FILE_INFORMATION identity;
    int64_t image_size, overlay_size;
    char target[WIN_HOST_PATH_CAPACITY], stage[WIN_HOST_PATH_CAPACITY + 96u];
};

static void win_resource_update_release(win_resource_update *update)
{
    if (!update) return;
    if (update->editor) (void)EndUpdateResourceW(update->editor, TRUE);
    if (update->source != INVALID_HANDLE_VALUE) CloseHandle(update->source);
    if (update->stage[0]) (void)xxemul_host_file_remove(update->stage);
    free(update);
}

static uint32_t win_resource_transfer(HANDLE source, HANDLE target, int64_t size)
{
    uint8_t bytes[32768];
    while (size > 0) {
        DWORD length = size < (int64_t)sizeof(bytes) ? (DWORD)size : (DWORD)sizeof(bytes);
        DWORD copied, written;
        if (!ReadFile(source, bytes, length, &copied, NULL)) return (uint32_t)GetLastError();
        if (copied != length) return ERROR_HANDLE_EOF;
        if (!WriteFile(target, bytes, length, &written, NULL)) return (uint32_t)GetLastError();
        if (written != length) return ERROR_DISK_FULL;
        size -= (int64_t)length;
    }
    return 0u;
}

static int64_t win_resource_image_extent(const char *file)
{
    xx_io_device *io = xxemul_host_file_open(file, "rb");
    if (!io) return -1;
    xx_pe pe;
    xx_pe_init(&pe, io, 0);
    int64_t length = xx_pe_check_is_valid(&pe.format, NULL) ? xx_pe_size(io, 0, false) : -1;
    if (length > xx_io_size(io)) length = -1;
    xx_pe_destroy(&pe);
    xx_io_close(io);
    return length;
}

static uint32_t win_resource_update_stage(xxemul_windows *process, win_resource_update *update, uint32_t sequence)
{
    LARGE_INTEGER size;
    update->source = win_host_create_file(update->target, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (update->source == INVALID_HANDLE_VALUE) return (uint32_t)GetLastError();
    if (!GetFileInformationByHandle(update->source, &update->identity) || !GetFileSizeEx(update->source, &size))
        return (uint32_t)GetLastError();
    if (update->identity.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return ERROR_ACCESS_DENIED;
    update->image_size = win_resource_image_extent(update->target);
    if (update->image_size < 0 || update->image_size > size.QuadPart) return ERROR_BAD_EXE_FORMAT;
    update->overlay_size = size.QuadPart - update->image_size;

    char stage[sizeof(update->stage)];
    win_scratch *journal = win_scratch_at(process);
    const char *prefix = journal ? journal->root : update->target;
    for (unsigned attempt = 0u; attempt < 32u; ++attempt) {
        int length = snprintf(stage, sizeof(stage), "%s%s.xxemul-res-%lu-%lu-%lu-%u.exe", prefix, journal ? "/" : "",
                              (unsigned long)GetCurrentProcessId(), (unsigned long)process->process_id, (unsigned long)sequence, attempt);
        if (length < 0 || (size_t)length >= sizeof(stage)) return ERROR_FILENAME_EXCED_RANGE;
        HANDLE output = win_host_create_file(stage, GENERIC_WRITE, 0u, CREATE_NEW, FILE_ATTRIBUTE_NORMAL);
        if (output == INVALID_HANDLE_VALUE) {
            uint32_t error = (uint32_t)GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
            return error;
        }
        (void)win_copy(update->stage, sizeof(update->stage), stage);
        uint32_t error = win_resource_transfer(update->source, output, size.QuadPart);
        if (!CloseHandle(output) && !error) error = (uint32_t)GetLastError();
        return error;
    }
    return ERROR_FILE_EXISTS;
}

static uint32_t win_resource_update_commit(xxemul_windows *process, win_resource_update *update)
{
    char validated[sizeof(update->stage)];
    win_scratch *journal = win_scratch_at(process);
    if (journal) {
        if (!win_scratch_inside(update->target, journal->root) || !win_scratch_inside(update->stage, journal->root) ||
            !win_host_no_reparse(update->target, 0) || !win_host_no_reparse(update->stage, 0)) return ERROR_ACCESS_DENIED;
    } else if (!win_guest_path(process, update->target, validated, sizeof(validated)) || !win_equal(validated, update->target) ||
               !win_guest_path(process, update->stage, validated, sizeof(validated)) || !win_equal(validated, update->stage))
        return ERROR_ACCESS_DENIED;
    int64_t extent = win_resource_image_extent(update->stage);
    if (extent < 0) return ERROR_BAD_EXE_FORMAT;
    if (update->overlay_size) {
        HANDLE file = win_host_create_file(update->stage, GENERIC_WRITE, 0u, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL);
        if (file == INVALID_HANDLE_VALUE) return (uint32_t)GetLastError();
        LARGE_INTEGER image, tail;
        image.QuadPart = extent;
        tail.QuadPart = update->image_size;
        uint32_t error = 0u;
        if (!SetFilePointerEx(file, image, NULL, FILE_BEGIN) || !SetEndOfFile(file) ||
            !SetFilePointerEx(update->source, tail, NULL, FILE_BEGIN)) error = (uint32_t)GetLastError();
        if (!error) error = win_resource_transfer(update->source, file, update->overlay_size);
        if (!CloseHandle(file) && !error) error = (uint32_t)GetLastError();
        if (error) return error;
    }

    /* A replacement made while updating the private copy must never be
     * mistaken for the file opened at BeginUpdateResource. */
    HANDLE target = win_host_create_file(update->target, 0u, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
    if (target == INVALID_HANDLE_VALUE) return (uint32_t)GetLastError();
    BY_HANDLE_FILE_INFORMATION info;
    BOOL valid = GetFileInformationByHandle(target, &info);
    uint32_t error = valid ? 0u : (uint32_t)GetLastError();
    CloseHandle(target);
    if (error) return error;
    if (info.dwVolumeSerialNumber != update->identity.dwVolumeSerialNumber || info.nFileIndexHigh != update->identity.nFileIndexHigh ||
        info.nFileIndexLow != update->identity.nFileIndexLow) return ERROR_SHARING_VIOLATION;

    /* Ordinary Windows rename cannot replace a destination with a live writer,
     * even if that file was opened with FILE_SHARE_DELETE. Release our guard
     * only after staging and identity validation have completed. */
    if (!CloseHandle(update->source)) return (uint32_t)GetLastError();
    update->source = INVALID_HANDLE_VALUE;
    uint64_t before = win_scratch_footprint(process, update->target);
    if (!win_host_transfer_file(update->stage, update->target,0, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return (uint32_t)GetLastError();
    update->stage[0] = 0;
    return win_scratch_record_change(process, update->target, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before) ? 0u : ERROR_DISK_FULL;
}

static LPCWSTR win_resource_update_name(xxemul_windows *process, uint64_t address, int wide, uint16_t *text, size_t capacity)
{
    if (address <= UINT16_MAX) return address ? MAKEINTRESOURCEW((WORD)address) : NULL;
    if (win_reg_name(process, address, wide, text, capacity, 0) || !text[0]) return NULL;
    return (LPCWSTR)text;
}
#endif

static void win_resource_updates_destroy(xxemul_windows *process)
{
#if defined(_WIN32)
    for (size_t i = 0u; i < WIN_RESOURCE_UPDATE_HANDLES; ++i) {
        win_resource_update_release(process->resource_updates[i]);
        process->resource_updates[i] = NULL;
    }
#else
    (void)process;
#endif
}

static xxemul_status win_resource_update_call(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result)
{
#if defined(_WIN32)
    int wide = win_suffix(name, "W");
    uint32_t error = 0u;
    if (win_prefix(name, "BeginUpdateResource")) {
        char guest[1024], target[WIN_HOST_PATH_CAPACITY];
        if (!args[0]) error = ERROR_INVALID_PARAMETER;
        else {
            win_path_read read = win_guest_path_text(process, args[0], guest, sizeof(guest), wide);
            if (read != WIN_PATH_OK) error = win_path_error(read, ERROR_FILENAME_EXCED_RANGE);
        }
        if (!error && (!win_guest_path(process, guest, target, sizeof(target)) || win_equal(target, process->program_path))) error = ERROR_ACCESS_DENIED;
        if (!error) {
            size_t slot = WIN_RESOURCE_UPDATE_HANDLES;
            for (size_t i = 0u; i < WIN_RESOURCE_UPDATE_HANDLES; ++i) {
                win_resource_update *current = process->resource_updates[i];
                if (!current && slot == WIN_RESOURCE_UPDATE_HANDLES) slot = i;
                if (current && win_equal(current->target, target)) { error = ERROR_SHARING_VIOLATION; break; }
            }
            if (!error && (slot == WIN_RESOURCE_UPDATE_HANDLES || process->resource_update_sequence == 0x00ffffffu)) error = ERROR_NOT_ENOUGH_MEMORY;
            if (!error && !win_scratch_prepare(process)) error = ERROR_DISK_FULL;
            if (!error) {
                win_resource_update *update = calloc(1u, sizeof(*update));
                if (!update) error = ERROR_NOT_ENOUGH_MEMORY;
                else {
                    uint32_t sequence = ++process->resource_update_sequence;
                    update->source = INVALID_HANDLE_VALUE;
                    (void)win_copy(update->target, sizeof(update->target), target);
                    error = win_resource_update_stage(process, update, sequence);
                    if (!error) {
                        wchar_t buffer[MAX_PATH];
                        wchar_t *native = win_host_native_long(update->stage, buffer, MAX_PATH);
                        update->editor = native ? BeginUpdateResourceW(native, args[1] != 0u) : NULL;
                        win_host_native_free(native, buffer);
                        if (!update->editor) error = (uint32_t)GetLastError();
                    }
                    if (error) win_resource_update_release(update);
                    else {
                        *result = update->guest_handle = 0x6b000000u + sequence;
                        process->resource_updates[slot] = update;
                    }
                }
            }
        }
    } else {
        size_t slot = 0u;
        while (slot < WIN_RESOURCE_UPDATE_HANDLES &&
               (!process->resource_updates[slot] || process->resource_updates[slot]->guest_handle != args[0])) ++slot;
        if (slot == WIN_RESOURCE_UPDATE_HANDLES) error = ERROR_INVALID_HANDLE;
        else {
            win_resource_update *update = process->resource_updates[slot];
            if (win_prefix(name, "EndUpdateResource")) {
                int discard = args[1] != 0u;
                if (!discard && !win_scratch_prepare(process)) {
                    discard = 1;
                    error = ERROR_DISK_FULL;
                }
                if (!EndUpdateResourceW(update->editor, discard) && !error) error = (uint32_t)GetLastError();
                update->editor = NULL;
                if (!error && !discard) error = win_resource_update_commit(process, update);
                process->resource_updates[slot] = NULL;
                win_resource_update_release(update);
                *result = !error;
            } else {
                uint16_t type_text[256], name_text[256];
                LPCWSTR type = win_resource_update_name(process, args[1], wide, type_text, sizeof(type_text) / sizeof(*type_text));
                LPCWSTR resource = win_resource_update_name(process, args[2], wide, name_text, sizeof(name_text) / sizeof(*name_text));
                size_t size = (uint32_t)args[5];
                if (!type || !resource || (size && !args[4]) || size > WIN_MAX_IO) error = ERROR_INVALID_PARAMETER;
                else {
                    uint8_t *bytes = args[4] ? malloc(size ? size : 1u) : NULL;
                    if (args[4] && !bytes) error = ERROR_NOT_ENOUGH_MEMORY;
                    else if (size && !win_read(process, args[4], bytes, size)) error = ERROR_NOACCESS;
                    else if (!UpdateResourceW(update->editor, type, resource, (WORD)args[3], bytes, (DWORD)size))
                        error = (uint32_t)GetLastError();
                    free(bytes);
                    *result = !error;
                }
            }
        }
    }
    if (error) process->last_error = error;
    if (win_trace_enabled())
        fprintf(stderr, "[xxemul resource update] %s size=%lu result=%llx error=%lu\n", name,
                win_prefix(name, "UpdateResource") ? (unsigned long)(uint32_t)args[5] : 0ul,
                (unsigned long long)*result, (unsigned long)error);
#else
    (void)name;
    (void)args;
    (void)result;
    process->last_error = 120u;
#endif
    return XXEMUL_STATUS_OK;
}
