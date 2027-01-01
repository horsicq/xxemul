/* Disk geometry belongs to the modeled guest volume, independently of the host filesystem. */
static unsigned win_drive_directory_status(const char *path, unsigned missing_error)
{
#if defined(_WIN32)
    DWORD attributes = win_host_get_attributes(path);
    if (attributes != INVALID_FILE_ATTRIBUTES) return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? 0u : 267u;
    {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? missing_error : error;
    }
#else
    struct stat info;
    if (stat(path, &info) == 0) return S_ISDIR(info.st_mode) ? 0u : 267u; /* ERROR_DIRECTORY */
    if (errno == EACCES || errno == EPERM) return 5u; /* ERROR_ACCESS_DENIED */
    if (errno == ENOTDIR) return 267u; /* ERROR_DIRECTORY */
    return missing_error;
#endif
}

static unsigned win_drive_root_status(xxemul_windows *process, uint16_t letter)
{
    char host[2048];
    if (letter >= 'A' && letter <= 'Z') {
        if (process->drive_images[letter - 'A']) return 0u;
        if (process->drive_roots[letter - 'A']) return win_drive_directory_status(process->drive_roots[letter - 'A'], 3u);
    }
    /* The Windows filesystem exposes the selected working root as drive C. */
    if (letter != 'C' || !win_working_root(process, host, sizeof(host))) return 3u;
    return win_drive_directory_status(host, 3u);
}

static unsigned win_drive_query_status(xxemul_windows *process, uint64_t address, int wide,
                                       int drive_type, int extended)
{
    char path[1026], host[WIN_HOST_PATH_CAPACITY];
    char *guest = path + 2u, *suffix = guest;
    uint16_t drive = win_full_path_drive((uint8_t)process->guest_directory[0]);
    unsigned error;
    size_t i;

    if (!drive) drive = 'C';
    if (!address) return win_drive_root_status(process, drive);
    if (!win_environment_text(process, address, wide, guest, sizeof(path) - 2u)) return process->last_error;
    if (!guest[0]) return 3u; /* ERROR_PATH_NOT_FOUND */
    if (!win_path_drop_prefix(guest)) return 123u;
    if (guest[1] == ':') {
        drive = win_full_path_drive((uint8_t)guest[0]);
        if (!drive) return 123u; /* ERROR_INVALID_NAME */
        suffix += 2u;
    }
    error = win_drive_root_status(process, drive);
    if (error) return error;
    if (!*suffix) return 0u;
    if (win_full_path_separator((uint8_t)suffix[0])) {
        if (win_full_path_separator((uint8_t)suffix[1])) return 123u; /* No guest UNC mounts. */
        if (!suffix[1]) return 0u;
        suffix[-2] = (char)drive;
        suffix[-1] = ':';
        guest = suffix - 2;
    } else {
        if (drive == win_full_path_drive((uint8_t)process->guest_directory[0])) guest = suffix; /* Relative to the current directory. */
    }
    if (drive_type) {
        i = strlen(guest);
        if (!win_full_path_separator((uint8_t)guest[i - 1u])) return 3u;
    }
    if (!win_guest_path(process, guest, host, sizeof(host))) return 3u;
    return win_drive_directory_status(host, extended || drive_type ? 3u : 2u);
}

/* Bit 0 = A:. Drive C: is the working directory; the rest are mounts. */
static uint32_t win_drive_mask(xxemul_windows *process)
{
    uint32_t mask = 0u;
    uint16_t letter;
    for (letter = 'A'; letter <= 'Z'; ++letter)
        if (win_drive_root_status(process, letter) == 0u) mask |= UINT32_C(1) << (letter - 'A');
    return mask;
}

static xxemul_status win_drive_space_call(xxemul_windows *process, const char *name,
                                         const uint64_t *arg, uint64_t *result)
{
    /* A legacy DWORD cluster product retains 512 MiB of free space. */
    static const uint64_t free_bytes = (UINT64_C(100) << 30u) + (UINT64_C(512) << 20u);
    const uint64_t sectors_per_cluster = 8u, bytes_per_sector = 512u;
    uint64_t values[4], cluster_size = sectors_per_cluster * bytes_per_sector;
    unsigned count, width, i, error, previous_error = process->last_error;
    int extended = win_prefix(name, "GetDiskFreeSpaceEx");
    int drive_type = win_prefix(name, "GetDriveType");

    *result = 0u;
    if (win_prefix(name, "GetLogicalDriveStrings")) {
        uint8_t drives[(26u * 4u + 1u) * 2u] = {0};
        int wide = win_suffix(name, "W");
        size_t characters = 0u, unit = wide ? 2u : 1u;
        uint32_t mask = win_drive_mask(process);
        for (i = 0u; i < 26u; ++i) {
            if (!(mask & (UINT32_C(1) << i))) continue;
            drives[characters++ * unit] = (uint8_t)('A' + i);
            drives[characters++ * unit] = ':';
            drives[characters++ * unit] = '\\';
            ++characters;
        }
        ++characters; /* the final empty string */
        error = win_drive_root_status(process, 'C');
        if (error) process->last_error = error;
        else if ((uint32_t)arg[0] < characters) *result = characters;
        else {
            size_t bytes = characters * unit;
            if (!win_memory_span(process, arg[1], bytes) ||
                !xxemul_windows_memory_access(process, arg[1], bytes, 1u, 0))
                process->last_error = 998u;
            else if (!win_write(process, arg[1], drives, bytes))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            else *result = characters - 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetLogicalDrives") == 0) {
        error = win_drive_root_status(process, 'C');
        if (error) process->last_error = error;
        else *result = win_drive_mask(process);
        return XXEMUL_STATUS_OK;
    }

    error = win_drive_query_status(process, arg[0], win_suffix(name, "W"), drive_type, extended);
    if (drive_type) {
        *result = error ? 1u : 3u; /* DRIVE_NO_ROOT_DIR / DRIVE_FIXED */
        process->last_error = previous_error;
        return XXEMUL_STATUS_OK;
    }
    if (error) {
        process->last_error = error;
        return XXEMUL_STATUS_OK;
    }
    if (extended) {
        count = 3u;
        width = 8u;
        values[0] = values[2] = free_bytes;
        values[1] = free_bytes * 2u;
    } else {
        count = 4u;
        width = 4u;
        values[0] = sectors_per_cluster;
        values[1] = bytes_per_sector;
        values[2] = free_bytes / cluster_size;
        values[3] = values[2] * 2u;
    }
    for (i = 0u; i < count; ++i) {
        if (arg[i + 1u] && (!win_memory_span(process, arg[i + 1u], width) ||
            !xxemul_windows_memory_access(process, arg[i + 1u], width, 1u, 0))) {
            process->last_error = 998u; /* ERROR_NOACCESS */
            return XXEMUL_STATUS_OK;
        }
    }
    for (i = 0u; i < count; ++i) {
        if (arg[i + 1u] && !win_store(process, arg[i + 1u], width, values[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

