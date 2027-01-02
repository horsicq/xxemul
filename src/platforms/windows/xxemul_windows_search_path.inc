/* Validate the guest spelling before a host lookup can mask a name error. */
static uint32_t win_file_name_error(const char *path, int wildcard)
{
    size_t units = 0u;
    if (!*path) return 3u;
    if (path[0] && path[1] == ':') path += 2u;
    const char *end = path + strlen(path);
    while (path < end) {
        uint32_t scalar;
        size_t bytes = win_path_decode_scalar(path, (size_t)(end - path), &scalar);
        if (scalar == '/' || scalar == '\\') units = 0u;
        else {
            if (scalar < 32u || scalar == '<' || scalar == '>' || scalar == '"' || scalar == '|' ||
                (!wildcard && (scalar == '*' || scalar == '?'))) return 123u;
            if (scalar == ':') return wildcard ? 123u : 2u;
            units += scalar > UINT16_MAX ? 2u : 1u;
            if (units > 255u) return 3u;
        }
        path += bytes;
    }
    return 0u;
}

static uint32_t win_query_host_attributes(xxemul_windows *process, const char *guest, uint8_t data[36], int extended)
{
    char host[WIN_HOST_PATH_CAPACITY];
    const char *relative = NULL;
    struct xxemul_fat *image;
    uint32_t error;
    if (win_guest_device_call(process, guest, WIN_DEVICE_ATTRIBUTES, &error)) {
        if (!error) win_put32(data, 0x20u); /* what Windows reports for a device name */
        return error;
    }
    error = win_file_name_error(guest, 0);
    if (error) return error;
    if (win_module_file_at(process, guest, NULL, 0u)) {
        win_put32(data, 1u); /* Modeled system files are read-only. */
        return 0u;
    }
    image = win_drive_image(process, guest, &relative);
    if (image) {
        if (extended && *relative) {
            xxemul_fat_entry entry;
            uint16_t status = xxemul_fat_stat(image, relative, &entry);
            if (status) return win_fat_last_error(status);
            win_put32(data, entry.attributes ? (uint32_t)(entry.attributes & 0x37u) : 0x80u);
            uint64_t stamp = win_filetime_from_dos(entry.dos_date, entry.dos_time);
            win_put64(data + 4u, stamp);
            win_put64(data + 12u, stamp);
            win_put64(data + 20u, stamp);
            win_put32(data + 32u, entry.size);
        } else {
            uint16_t attributes = 0u;
            uint16_t status = xxemul_fat_get_attributes(image, relative, &attributes);
            if (status) return win_fat_last_error(status);
            win_put32(data, attributes ? (uint32_t)(attributes & 0x37u) : 0x80u);
        }
        return 0u;
    }
    if (!win_guest_path(process, guest, host, sizeof(host))) return process->path_error ? process->path_error : 5u;
    error = win_file_delete_pending(process, host);
    if (error) return error;
#if defined(_WIN32)
    if (!extended) {
        DWORD flags = win_host_get_attributes(host);
        if (flags == INVALID_FILE_ATTRIBUTES) return GetLastError();
        win_put32(data, flags);
    } else {
        WIN32_FILE_ATTRIBUTE_DATA attributes;
        wchar_t buffer[MAX_PATH];
        wchar_t *native = win_host_native(host, buffer, MAX_PATH);
        BOOL ok = native && GetFileAttributesExW(native, GetFileExInfoStandard, &attributes);
        win_host_native_free(native, buffer);
        if (!ok) return GetLastError();
        win_put32(data, attributes.dwFileAttributes);
        win_put32(data + 4u, attributes.ftCreationTime.dwLowDateTime);
        win_put32(data + 8u, attributes.ftCreationTime.dwHighDateTime);
        win_put32(data + 12u, attributes.ftLastAccessTime.dwLowDateTime);
        win_put32(data + 16u, attributes.ftLastAccessTime.dwHighDateTime);
        win_put32(data + 20u, attributes.ftLastWriteTime.dwLowDateTime);
        win_put32(data + 24u, attributes.ftLastWriteTime.dwHighDateTime);
        win_put32(data + 28u, attributes.nFileSizeHigh);
        win_put32(data + 32u, attributes.nFileSizeLow);
    }
#else
    struct stat attributes;
    if (stat(host, &attributes) != 0) {
        if (errno == ENOENT || errno == ENOTDIR) {
            char *slash = strrchr(host, '/');
            if (slash) *slash = 0;
            return slash && stat(host, &attributes) == 0 && S_ISDIR(attributes.st_mode) ? 2u : 3u;
        }
        return errno == EACCES ? 5u : 31u;
    }
    uint32_t flags = S_ISDIR(attributes.st_mode) ? 0x10u : 0u;
    if (!(attributes.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) flags |= 1u;
    win_file_attribute *explicit_attributes = win_file_attribute_at(process, host, &attributes, 0);
    if (explicit_attributes) flags |= explicit_attributes->logical;
    win_put32(data, flags ? flags : 0x80u);
    if (extended) {
        uint64_t size = S_ISDIR(attributes.st_mode) ? 0u : (uint64_t)attributes.st_size;
        win_put64(data + 4u, win_find_time(attributes.st_mtime));
        win_put64(data + 12u, win_find_time(attributes.st_atime));
        win_put64(data + 20u, win_find_time(attributes.st_mtime));
        win_put32(data + 28u, (uint32_t)(size >> 32u));
        win_put32(data + 32u, (uint32_t)size);
    }
#endif
    return 0u;
}

/* The folders that GetWindowsDirectory and GetSystemDirectory name. They need
 * not exist on the host: what the guest sees in them are modeled files. */
static int win_modeled_folder(xxemul_windows *process, const char *guest)
{
    char path[64];
    size_t length = strlen(guest);
    if (length > 4u && guest[0] == '\\' && guest[1] == '\\' && guest[2] == '?' && guest[3] == '\\') {
        guest += 4;
        length -= 4u;
    }
    if (length > 3u && (guest[length - 1u] == '\\' || guest[length - 1u] == '/')) --length;
    if (length >= sizeof(path)) return 0;
    for (size_t i = 0u; i < length; ++i) path[i] = guest[i] == '/' ? '\\' : guest[i];
    path[length] = 0;
    return win_equal(path, "C:\\Windows") || win_equal(path, win_system_directory(process)) ||
           (!win_version_9x(process) && win_equal(path, "C:\\Windows\\SysWOW64"));
}

static uint32_t win_query_file_attributes(xxemul_windows *process, const char *guest, uint8_t data[36], int extended)
{
    const uint32_t error = win_query_host_attributes(process, guest, data, extended);
    if (!error || !win_modeled_folder(process, guest)) return error;
    memset(data, 0, 36u);
    win_put32(data, 0x10u);
    return 0u;
}

static xxemul_status win_attributes_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    uint8_t data[36] = {0};
    char guest[1024];
    int extended = win_prefix(name, "GetFileAttributesEx");
    *result = extended ? 0u : UINT32_MAX;
    if (extended && ((uint32_t)arg[1] != 0u || !arg[2])) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    win_path_read read = win_guest_file_text(process, arg[0], guest, sizeof(guest), win_suffix(name, "W"));
    uint32_t error = read == WIN_PATH_OK ? win_query_file_attributes(process, guest, data, extended) : read == WIN_PATH_INVALID_TEXT ? 2u : win_path_error(read, 3u);
    if (error) process->last_error = error;
    else if (!extended) *result = win_le32(data);
    else if (!win_write(process, arg[2], data, sizeof(data))) return XXEMUL_STATUS_ADDRESS_FAULT;
    else *result = 1u;
    return XXEMUL_STATUS_OK;
}

static int win_search_file(xxemul_windows *process, const char *directory, size_t length, const char *name, char *out, size_t capacity)
{
    char candidate[1024];
    uint8_t data[36] = {0}, encoded[2048];
    uint16_t input[1024], normalized[2048];
    const char *separator = length && directory[length - 1u] != ':' && directory[length - 1u] != '\\' && directory[length - 1u] != '/' ? "\\" : "";
    int written = snprintf(candidate, sizeof(candidate), "%.*s%s%s", (int)length, directory, separator, name);
    if (written < 0 || (size_t)written >= sizeof(candidate) || win_query_file_attributes(process, candidate, data, 0) ||
        (win_le32(data) & 0x10u)) return 0;
    size_t count = win_path_to_utf16(candidate, encoded, sizeof(encoded) / 2u);
    if (!count || count == SIZE_MAX) return 0;
    for (size_t i = 0u; i < count; ++i) input[i] = win_le16(encoded + 2u * i);
    size_t file_part;
    size_t units = win_full_path_normalize(process->guest_directory, input, count, normalized, &file_part);
    return units && win_path_from_utf16(normalized, units, out, capacity);
}

static int win_search_list(xxemul_windows *process, const char *list, const char *name, char *path, size_t capacity)
{
    for (;;) {
        const char *end = strchr(list, ';');
        size_t length = end ? (size_t)(end - list) : strlen(list);
        if (win_search_file(process, list, length, name, path, capacity)) return 1;
        if (!end) return 0;
        list = end + 1u;
    }
}

static int win_search_default(xxemul_windows *process, const char *name, char *path, size_t capacity)
{
    const char *program = process->guest_program_path;
    const char *leaf = strrchr(program, '\\');
    const char *system = win_system_directory(process);
    const char *windows = "C:\\Windows";
    if ((leaf && win_search_file(process, program, (size_t)(leaf - program + 1u), name, path, capacity)) ||
        win_search_file(process, "", 0u, name, path, capacity) ||
        win_search_file(process, system, strlen(system), name, path, capacity) ||
        win_search_file(process, windows, strlen(windows), name, path, capacity)) return 1;
    for (const char *entry = process->environment_data; *entry; entry += strlen(entry) + 1u)
        if (win_environment_match(entry, "PATH")) return win_search_list(process, entry + 5u, name, path, capacity);
    return 0;
}

static xxemul_status win_search_path(xxemul_windows *process, const char *api, const uint64_t *arg, uint64_t *result)
{
    char name[1024], list[WIN_ENV_MAX_BYTES], extension[1024], path[2048];
    int wide = win_suffix(api, "W");
    uint32_t capacity = (uint32_t)arg[3];
    if (!arg[1]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    win_path_read read = win_guest_path_text(process, arg[1], name, sizeof(name), wide);
    if (read == WIN_PATH_OK && arg[0]) read = win_guest_path_text(process, arg[0], list, sizeof(list), wide);
    if (read == WIN_PATH_OK && arg[2]) read = win_guest_path_text(process, arg[2], extension, sizeof(extension), wide);
    if (read != WIN_PATH_OK) {
        process->last_error = read == WIN_PATH_BAD_POINTER ? 998u : 2u;
        return XXEMUL_STATUS_OK;
    }
    if (!name[0]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    char *leaf = name;
    for (char *at = name; *at; ++at)
        if (*at == '\\' || *at == '/' || *at == ':') leaf = at + 1u;
    if (arg[2] && !strchr(leaf, '.') && !win_copy(name + strlen(name), sizeof(name) - strlen(name), extension)) {
        process->last_error = 2u;
        return XXEMUL_STATUS_OK;
    }
    int found = leaf != name ? win_search_file(process, "", 0u, name, path, sizeof(path)) :
                arg[0] ? win_search_list(process, list, name, path, sizeof(path)) :
                         win_search_default(process, name, path, sizeof(path));
    if (!found) {
        process->last_error = 2u;
        return XXEMUL_STATUS_OK;
    }
    size_t units = wide ? win_path_to_utf16(path, NULL, 0u) : win_path_to_ansi(path, NULL, 0u);
    if (capacity <= units) {
        *result = units + 1u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_write_path(process, arg[4], path, capacity, wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arg[5]) {
        char *part = strrchr(path, '\\');
        if (part) *++part = 0;
        size_t prefix = wide ? win_path_to_utf16(path, NULL, 0u) : win_path_to_ansi(path, NULL, 0u);
        if (!win_store(process, arg[5], win_word_size(process->emulator), arg[4] + prefix * (wide ? 2u : 1u)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = units;
    return XXEMUL_STATUS_OK;
}
