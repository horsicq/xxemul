/* Native NT object/process helpers. The backing objects are the same canonical
 * files, mappings and memory records used by the Win32 APIs. */
static uint32_t win_nt_status(uint32_t error)
{
    switch (error) {
        case 2u: return UINT32_C(0xc0000034); /* STATUS_OBJECT_NAME_NOT_FOUND */
        case 3u: case 126u: return UINT32_C(0xc000003a); /* STATUS_OBJECT_PATH_NOT_FOUND */
        case 4u: return UINT32_C(0xc0000008); /* STATUS_INVALID_HANDLE */
        case 5u: return UINT32_C(0xc0000022); /* STATUS_ACCESS_DENIED */
        case 6u: return UINT32_C(0xc0000008);
        case 8u: return UINT32_C(0xc0000017); /* STATUS_NO_MEMORY */
        case 32u: return UINT32_C(0xc0000043); /* STATUS_SHARING_VIOLATION */
        case 50u: return UINT32_C(0xc00000bb); /* STATUS_NOT_SUPPORTED */
        case 87u: return UINT32_C(0xc000000d); /* STATUS_INVALID_PARAMETER */
        case 183u: return UINT32_C(0xc0000035); /* STATUS_OBJECT_NAME_COLLISION */
        case 998u: return UINT32_C(0xc0000005); /* STATUS_ACCESS_VIOLATION */
        default: return UINT32_C(0xc0000001); /* STATUS_UNSUCCESSFUL */
    }
}

static uint32_t win_nt_store_io_status(xxemul_windows *process, uint64_t address, uint32_t status, uint64_t information)
{
    uint8_t width = win_word_size(process->emulator);
    if (!address) return status;
    if (!win_memory_span(process, address, 2u * width) || !win_store(process, address, width, status) ||
        !win_store(process, address + width, width, information)) return UINT32_C(0xc0000005);
    return status;
}

/* NT counts UTF-16 bytes. The buffer may end immediately after the last unit. */
static uint32_t win_nt_path_text(xxemul_windows *process, const xxemul_windows_unicode_value *unicode, char *output, size_t capacity)
{
    size_t units = unicode->length / 2u, used = 0u;
    if ((unicode->length & 1u) || unicode->length > unicode->maximum_length || (units && !unicode->address))
        return UINT32_C(0xc000000d);
    for (size_t i = 0; i < units; ++i) {
        uint64_t value;
        uint32_t scalar;
        if (!win_load(process, unicode->address + i * 2u, 2u, &value)) return UINT32_C(0xc0000005);
        scalar = (uint32_t)value;
        if (!scalar) return UINT32_C(0xc0000033); /* STATUS_OBJECT_NAME_INVALID */
        if (scalar >= 0xdc00u && scalar <= 0xdfffu) return UINT32_C(0xc000000d);
        if (scalar >= 0xd800u && scalar <= 0xdbffu) {
            if (++i == units) return UINT32_C(0xc000000d);
            if (!win_load(process, unicode->address + i * 2u, 2u, &value)) return UINT32_C(0xc0000005);
            if (value < 0xdc00u || value > 0xdfffu) return UINT32_C(0xc000000d);
            scalar = 0x10000u + ((scalar - 0xd800u) << 10u) + ((uint32_t)value - 0xdc00u);
        }
        size_t bytes = win_path_encode_scalar(scalar, output + used, capacity - used);
        if (!bytes) return UINT32_C(0xc0000106); /* STATUS_NAME_TOO_LONG */
        used += bytes;
    }
    output[used] = 0;
    return 0u;
}

static uint32_t win_nt_object_name(xxemul_windows *process, uint64_t attributes, char *output, size_t capacity)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t length, root, descriptor;
    xxemul_windows_unicode_value unicode;
    if (!attributes || !win_load(process, attributes, 4u, &length) || length != (width == 8u ? 48u : 24u) ||
        !win_load(process, attributes + width, width, &root) || root != 0u ||
        !win_load(process, attributes + 2u * width, width, &descriptor) || !descriptor ||
        !win_process_unicode(process, descriptor, &unicode) || !unicode.length)
        return UINT32_C(0xc000000d);
    uint32_t status = win_nt_path_text(process, &unicode, output, capacity);
    if (status) return status;
    if (!strncmp(output, "\\??\\", 4u)) memmove(output, output + 4u, strlen(output + 4u) + 1u);
    return *output ? 0u : UINT32_C(0xc000000d);
}

/* Keep a DOS name for the opened directory so each query uses the same mounted
 * root and containment checks, even after the guest changes current directory. */
static int win_directory_open(xxemul_windows *process, const char *path, uint64_t *result)
{
    char host[WIN_HOST_PATH_CAPACITY], root[WIN_HOST_PATH_CAPACITY], absolute[2048], drive = 'C';
    const char *suffix, *mounted, *relative = NULL;
    struct xxemul_fat *image = win_drive_image(process, path, &relative);
    size_t slot;
    if (image) {
        xxemul_fat_dir *directory = NULL;
        if (xxemul_fat_opendir(image, relative, &directory)) return 0;
        xxemul_fat_closedir(directory);
        drive = path[0];
        suffix = relative;
    } else {
        if (!win_guest_path(process, path, host, sizeof(host)) || xxemul_host_path_kind(host) != 2) return 0;
        char private_drive = win_scratch_drive_root(process, host, root, sizeof(root));
        if (private_drive) drive = private_drive;
        mounted = private_drive ? root : win_mounted_root(process, path, &drive);
        if (!mounted && !win_working_root(process, root, sizeof(root))) return 0;
        suffix = xxemul_host_path_relative(mounted ? mounted : root, host);
        if (!suffix) return 0;
    }
    if (snprintf(absolute, sizeof(absolute), "%c:\\%s", drive, suffix) >= (int)sizeof(absolute)) return 0;
    for (slot = 0u; slot < WIN_MAX_HANDLES && process->handles[slot].in_use; ++slot) {}
    *result = WIN_INVALID_HANDLE;
    if (slot == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return 1;
    }
    win_handle *entry = &process->handles[slot];
    memset(entry, 0, sizeof(*entry));
    entry->kind = WIN_HANDLE_DIRECTORY;
    entry->in_use = 1u;
    entry->references = 1u;
    entry->root_slot = (uint16_t)slot;
    (void)win_copy(entry->file_path, sizeof(entry->file_path), absolute);
    *result = 0x100u + slot;
    process->last_error = 0u;
    return 1;
}

static uint32_t win_nt_directory_scan(xxemul_windows *process, win_handle *handle, uint64_t descriptor)
{
    char host[WIN_HOST_PATH_CAPACITY], pattern[1024] = "*";
    const char *relative = NULL;
    struct xxemul_fat *image;
    win_find_state *state;
    if (descriptor) {
        xxemul_windows_unicode_value unicode;
        if (!win_process_unicode(process, descriptor, &unicode)) return UINT32_C(0xc0000005);
        if (unicode.length) {
            uint32_t status = win_nt_path_text(process, &unicode, pattern, sizeof(pattern));
            if (status) return status;
        }
    }
    state = (win_find_state *)calloc(1u, sizeof(*state));
    if (!state) return UINT32_C(0xc0000017);
    image = win_drive_image(process, handle->file_path, &relative);
    if (image) (void)win_find_collect_fat(process, image, relative, pattern, state);
    else if (!win_guest_path(process, handle->file_path, host, sizeof(host))) process->last_error = 3u;
    else (void)win_find_collect(process, host, pattern, state, 0);
    if (process->last_error && process->last_error != 2u) {
        win_find_destroy(state);
        return win_nt_status(process->last_error);
    }
    handle->find = state;
    return state->count ? 0u : UINT32_C(0xc000000f); /* STATUS_NO_SUCH_FILE */
}

static size_t win_nt_directory_record(const win_find_record *record, uint8_t *buffer, size_t name_offset)
{
    size_t name_bytes = win_path_to_utf16(record->name, buffer + name_offset, 260u) * 2u;
    if (name_offset == 12u) win_put32(buffer + 8u, (uint32_t)name_bytes);
    else {
        uint64_t size = (uint64_t)win_le32(record->metadata + 28u) << 32u | win_le32(record->metadata + 32u);
        for (size_t i = 0u; i < 3u; ++i) win_put64(buffer + 8u + i * 8u, win_le64(record->metadata + 4u + i * 8u));
        win_put64(buffer + 32u, win_le64(record->metadata + 20u)); /* ChangeTime */
        win_put64(buffer + 40u, size);
        win_put64(buffer + 48u, (size + 4095u) & ~UINT64_C(4095)); /* AllocationSize */
        win_put32(buffer + 56u, win_le32(record->metadata));
        win_put32(buffer + 60u, (uint32_t)name_bytes);
        if (name_offset == 94u || name_offset == 104u) {
            uint8_t short_name[28];
            size_t units = win_path_to_utf16(record->alternate, short_name, sizeof(short_name) / 2u);
            if (units <= 12u) {
                buffer[68] = (uint8_t)(units * 2u);
                memcpy(buffer + 70u, short_name, units * 2u);
            }
        }
    }
    return name_offset + name_bytes;
}

static uint32_t win_nt_query_directory_data(xxemul_windows *process, win_handle *handle, const uint64_t *arg,
                                            int single, uint64_t *written)
{
    size_t name_offset, capacity = (uint32_t)arg[6], previous = 0u, used = 0u;
    size_t index = handle->find->index;
    switch ((uint32_t)arg[7]) {
        case 1u: name_offset = 64u; break; /* FileDirectoryInformation */
        case 2u: name_offset = 68u; break; /* FileFullDirectoryInformation */
        case 3u: name_offset = 94u; break; /* FileBothDirectoryInformation */
        case 12u: name_offset = 12u; break; /* FileNamesInformation */
        case 37u: name_offset = 104u; break; /* FileIdBothDirectoryInformation */
        case 38u: name_offset = 80u; break; /* FileIdFullDirectoryInformation */
        default: return UINT32_C(0xc0000003); /* STATUS_INVALID_INFO_CLASS */
    }
    if (capacity < name_offset) return UINT32_C(0xc0000023); /* STATUS_BUFFER_TOO_SMALL */
    if (index >= handle->find->count) return UINT32_C(0x80000006); /* STATUS_NO_MORE_FILES */
    while (index < handle->find->count) {
        uint8_t buffer[104u + 520u] = {0};
        size_t current = (used + 7u) & ~(size_t)7u;
        size_t length = win_nt_directory_record(&handle->find->records[index], buffer, name_offset);
        if (current > capacity || length > capacity - current) {
            if (used) break;
            size_t partial = (capacity - name_offset) & ~(size_t)1u;
            if (partial && (win_le16(buffer + name_offset + partial - 2u) & 0xfc00u) == 0xd800u) partial -= 2u;
            if (!win_write(process, arg[5], buffer, name_offset + partial)) return UINT32_C(0xc0000005);
            *written = name_offset + partial;
            return UINT32_C(0x80000005); /* STATUS_BUFFER_OVERFLOW */
        }
        if (!win_write(process, arg[5] + current, buffer, length) ||
            (used && !win_store(process, arg[5] + previous, 4u, current - previous)))
            return UINT32_C(0xc0000005);
        previous = current;
        used = current + length;
        ++index;
        if (single) break;
    }
    handle->find->index = index;
    *written = used;
    return 0u;
}

static uint32_t win_nt_query_directory(xxemul_windows *process, const uint64_t *arg, int extended)
{
    uint32_t status = 0u, previous_error = process->last_error;
    uint64_t written = 0u;
    size_t status_size = 2u * win_word_size(process->emulator);
    win_handle *handle = win_handle_at(process, arg[0]);
    win_handle *event = arg[1] ? win_handle_at(process, arg[1]) : NULL;
    int restart = extended ? (arg[8] & 1u) != 0u : (uint8_t)arg[10] != 0u;
    int single = extended ? (arg[8] & 2u) != 0u : (uint8_t)arg[8] != 0u;
    if (!handle || handle->kind != WIN_HANDLE_DIRECTORY || (arg[1] && (!event || event->kind != WIN_HANDLE_EVENT)))
        return UINT32_C(0xc0000008);
    if (arg[2] || (extended && ((uint32_t)arg[8] & ~UINT32_C(3)))) return UINT32_C(0xc00000bb);
    if (!arg[4] || !win_memory_span(process, arg[4], status_size) ||
        !xxemul_windows_memory_access(process, arg[4], status_size, 1u, 1))
        return UINT32_C(0xc0000005);
    if (!handle->find) {
        process->last_error = 0u;
        status = win_nt_directory_scan(process, handle, arg[9]);
        process->last_error = previous_error;
    } else if (restart) {
        handle->find->index = 0u;
    }
    if (!status) status = win_nt_query_directory_data(process, handle, arg, single, &written);
    status = win_nt_store_io_status(process, arg[4], status, written);
    if (event) event->signaled = 1u;
    return status;
}

static uint32_t win_nt_mapped_path(xxemul_windows *process, uint64_t address, char *output, size_t capacity)
{
    size_t index;
    const char *path = NULL;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        const win_mapped_view *view = &process->mapping_views[index];
        if (!view->active || address < view->address || address - view->address >= view->size) continue;
        path = view->mapping->file_path;
        break;
    }
    if (!path) {
        uint64_t base = 0u;
        if (win_image_owner_base(process, address, &base) != XXEMUL_STATUS_OK || !base) return UINT32_C(0xc000000d);
        if (base == process->image_base) path = process->guest_program_path;
        else {
            const char *module = win_module_name(process, base);
            if (!module) return UINT32_C(0xc000000d);
            if (snprintf(output, capacity, "%s\\%s", win_system_directory(process), module) >= (int)capacity) return UINT32_C(0xc000000d);
            path = output;
        }
    }
    if (!path || !*path) return UINT32_C(0xc000000d);
    {
        const char *display = path;
        /* Report a DOS path, not the NT object-manager prefix. */
        if (!strncmp(display, "\\??\\", 4u)) display += 4u;
        else if (!strncmp(display, "\\DosDevices\\", 12u)) display += 12u;
        if (path != output || display != path) {
            if (snprintf(output, capacity, "%s", display) >= (int)capacity) return UINT32_C(0xc000000d);
        }
    }
    return 0u;
}

static uint32_t win_nt_map_view_access(uint32_t protect)
{
    switch (protect) {
        case 2u: return 1u; /* PAGE_READONLY -> FILE_MAP_READ */
        case 4u: return 3u; /* PAGE_READWRITE -> FILE_MAP_READ | FILE_MAP_WRITE */
        case 8u: return 4u; /* PAGE_WRITECOPY -> FILE_MAP_COPY */
        case 0x20u: return 0x20u; /* PAGE_EXECUTE -> FILE_MAP_EXECUTE */
        case 0x40u: return 0x21u; /* PAGE_EXECUTE_READ -> FILE_MAP_EXECUTE | FILE_MAP_READ */
        case 0x80u: return 0x23u; /* PAGE_EXECUTE_READWRITE */
        default: return 0u;
    }
}
