static uint32_t win_disposition_directory_error(xxemul_windows *process, const char *path)
{
    char host[WIN_HOST_PATH_CAPACITY];
    const char *relative;
    if (win_drive_image(process, path, &relative)) return 50u;
    if (strlen(path) <= 3u || !win_guest_path(process, path, host, sizeof(host))) return 5u;
#if defined(_WIN32)
    const size_t length = strlen(host);
    char pattern[WIN_HOST_PATH_CAPACITY + 2u];
    WIN32_FIND_DATAW found;
    memcpy(pattern, host, length);
    memcpy(pattern + length, "/*", 3u);
    HANDLE search = win_host_find_first(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) {
        const uint32_t error = (uint32_t)GetLastError();
        return error == 2u ? 0u : error;
    }
    do {
        if (wcscmp(found.cFileName, L".") && wcscmp(found.cFileName, L"..")) {
            FindClose(search);
            return 145u;
        }
    } while (FindNextFileW(search, &found));
    const uint32_t error = (uint32_t)GetLastError();
    FindClose(search);
    return error == 18u ? 0u : error;
#else
    DIR *directory = opendir(host);
    if (!directory) return errno == ENOENT ? 3u : 5u;
    struct dirent *entry;
    errno = 0;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
            closedir(directory);
            return 145u;
        }
    }
    const uint32_t error = errno ? 5u : 0u;
    closedir(directory);
    return error;
#endif
}

static xxemul_status win_set_file_disposition(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint32_t kind = (uint32_t)arg[1];
    const uint8_t bytes = kind == 21u ? 4u : 1u;
    uint64_t request;
    win_handle *entry = win_handle_at(process, arg[0]);
    if (!entry || (entry->kind != WIN_HANDLE_FILE && entry->kind != WIN_HANDLE_DIRECTORY)) process->last_error = 6u;
    else if ((uint32_t)arg[3] < bytes) process->last_error = 87u;
    else if (!win_load(process, arg[2], bytes, &request)) return XXEMUL_STATUS_ADDRESS_FAULT;
    else if (kind == 21u && (request & ~UINT64_C(1))) process->last_error = 50u;
    else if (!(win_file_share_access(entry->file_access) & 4u) || !entry->file_path[0]) process->last_error = 5u;
    else {
        if (request) {
            const uint32_t error = entry->kind == WIN_HANDLE_DIRECTORY ?
                win_disposition_directory_error(process, entry->file_path) : 0u;
            if (error) {
                process->last_error = error;
                return XXEMUL_STATUS_OK;
            }
            if (entry->kind == WIN_HANDLE_FILE) {
#if defined(_WIN32)
                const DWORD attributes = win_host_get_attributes(entry->file_path);
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_READONLY)) {
                    process->last_error = attributes == INVALID_FILE_ATTRIBUTES ? (uint32_t)GetLastError() : 5u;
                    return XXEMUL_STATUS_OK;
                }
#else
                win_host_stat_info attributes;
                if (win_host_stat(entry->file_path, &attributes) ||
                    !(attributes.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) {
                    process->last_error = 5u;
                    return XXEMUL_STATUS_OK;
                }
#endif
            }
            entry->flags |= WIN_FILE_DISPOSITION_DELETE;
        } else entry->flags &= ~WIN_FILE_DISPOSITION_DELETE;
        *result = 1u;
    }
    return XXEMUL_STATUS_OK;
}
