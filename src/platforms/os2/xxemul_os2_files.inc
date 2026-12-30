/* SPDX-License-Identifier: MIT */
/* DOSCALLS file services for host-backed OS/2 drives. */
static const char *os2_disk_root(const xxemul_os2 *process, unsigned drive)
{
    if (drive == 3u) return process->working_directory;
    return drive && drive <= 26u ? process->drive_roots[drive - 1u] : NULL;
}

static unsigned os2_full_path(xxemul_os2 *process, const char *path, char *full)
{
    unsigned drive = process->current_disk;
    if (!path) return OS2_INVALID_ADDRESS;
    if (!*path) return 3u;
    if (path[1] == ':') {
        drive = (unsigned)toupper((unsigned char)path[0]) - 'A' + 1u;
        path += 2;
    }
    if (!os2_disk_root(process, drive)) return OS2_INVALID_DRIVE;
    size_t used = 3u;
    full[0] = (char)('A' + drive - 1u);
    full[1] = ':';
    full[2] = '\\';
    if (*path != '\\' && *path != '/') {
        const char *cwd = process->current_dir[drive - 1u];
        used += strlen(cwd);
        memcpy(full + 3u, cwd, used - 3u);
    }
    while (*path) {
        while (*path == '\\' || *path == '/') ++path;
        if (!*path) break;
        size_t length = strcspn(path, "\\/");
        if (length == 2u && path[0] == '.' && path[1] == '.') {
            if (used == 3u) return 3u;
            while (used > 3u && full[used - 1u] != '\\') --used;
            if (used > 3u) --used;
        } else if (length != 1u || *path != '.') {
            if (used > 3u) full[used++] = '\\';
            if (length >= OS2_PATH_MAX - used || memchr(path, ':', length)) return 3u;
            memcpy(full + used, path, length);
            used += length;
        }
        path += length;
    }
    full[used] = '\0';
    return OS2_OK;
}

static unsigned os2_host_path(xxemul_os2 *process, const char *path, char *host, size_t capacity, int creating)
{
    const char *component, *root;
    char full[OS2_PATH_MAX];
    unsigned rc = os2_full_path(process, path, full);
    if (rc) return rc;
    path = full;
    root = os2_disk_root(process, (unsigned)(full[0] - 'A') + 1u);
    component = path[0] && path[1] == ':' ? path + 2 : path;
    while (*component) {
        size_t length, stem;
        while (*component == '\\' || *component == '/') ++component;
        if (!*component) break;
        length = strcspn(component, "\\/");
        stem = strcspn(component, ".\\/");
        /* Windows treats these components as devices, even with extensions. */
        if ((length > 1u && component[length - 1u] == '.') || component[length - 1u] == ' ' ||
            (stem == 3u && (os2_equal_n(component, "con", 3u) || os2_equal_n(component, "nul", 3u) ||
                           os2_equal_n(component, "prn", 3u) || os2_equal_n(component, "aux", 3u))) ||
            (stem == 4u && (os2_equal_n(component, "com", 3u) || os2_equal_n(component, "lpt", 3u)) &&
             component[3] >= '0' && component[3] <= '9')) return OS2_ACCESS_DENIED;
        component += length;
    }
    return xxemul_host_resolve_dos(root, path, host, capacity, creating);
}

static unsigned os2_file_path(xxemul_os2 *process, uint32_t guest, char *host, size_t capacity, int creating)
{
    return os2_host_path(process, os2_string(process, guest, OS2_PATH_MAX), host, capacity, creating);
}

static unsigned os2_set_dir(xxemul_os2 *process, uint32_t guest)
{
    char full[OS2_PATH_MAX], host[4096];
    unsigned rc = os2_full_path(process, os2_string(process, guest, OS2_PATH_MAX), full);
    if (!rc) rc = os2_host_path(process, full, host, sizeof(host), 2);
    if (rc) return rc;
    memcpy(process->current_dir[full[0] - 'A'], full + 3u, strlen(full + 3u) + 1u);
    return OS2_OK;
}

static unsigned os2_query_dir(xxemul_os2 *process, const uint32_t *args)
{
    unsigned drive = args[0] ? args[0] : process->current_disk;
    if (!os2_disk_root(process, drive)) return OS2_INVALID_DRIVE;
    const char *cwd = process->current_dir[drive - 1u];
    uint32_t length = (uint32_t)strlen(cwd);
    uint8_t *size = os2_memory(process, args[2], 4u);
    if (!size) return OS2_INVALID_ADDRESS;
    if (os2_get32(size) <= length) {
        os2_put32(size, length + 1u);
        return OS2_BUFFER_OVERFLOW;
    }
    uint8_t *output = os2_memory(process, args[1], length + 1u);
    if (!output) return OS2_INVALID_ADDRESS;
    memcpy(output, cwd, length + 1u);
    os2_put32(size, length);
    return OS2_OK;
}

static unsigned os2_file_action(xxemul_os2 *process, unsigned ordinal, const uint32_t *args)
{
    char from[4096], to[4096];
    unsigned rc = os2_file_path(process, args[0], from, sizeof(from), ordinal == 270u);
    if (rc) return rc;
    if (ordinal == 259u) return xxemul_host_file_remove(from) ? OS2_ACCESS_DENIED : OS2_OK;
    if (ordinal == 270u) {
        if (args[1]) return OS2_NOT_SUPPORTED;
        return xxemul_host_directory_create(from) ? OS2_ACCESS_DENIED : OS2_OK;
    }
    rc = os2_file_path(process, args[1], to, sizeof(to), 1);
    if (rc) return rc;
    if (!strcmp(from, to)) return OS2_ACCESS_DENIED;
    int exists = xxemul_host_path_kind(to) == 1;
    if (ordinal == 271u) {
        if (exists) return OS2_FILE_EXISTS;
        return xxemul_host_file_rename(from, to) ? OS2_ACCESS_DENIED : OS2_OK;
    }
    if ((args[2] & ~7u) || (args[2] & 3u) == 3u) return OS2_INVALID_PARAMETER;
    if (exists && !(args[2] & 3u)) return OS2_FILE_EXISTS;
    xx_io_device *in = xxemul_host_file_open(from, "rb");
    if (!in) return OS2_ACCESS_DENIED;
    xx_io_device *out = xxemul_host_file_open(to, (args[2] & 2u) ? "ab" : "wb");
    if (!out) rc = OS2_ACCESS_DENIED;
    while (!rc) {
        uint8_t buffer[8192];
        ssize_t got = xx_io_read(in, buffer, sizeof(buffer));
        if (got < 0) rc = OS2_READ_FAULT;
        if (got <= 0) break;
        if (xx_io_write(out, buffer, (size_t)got) != got) rc = OS2_WRITE_FAULT;
    }
    xx_io_close(in);
    if (out && xx_io_close(out)) rc = OS2_WRITE_FAULT;
    if (out && rc && !exists) xxemul_host_file_remove(to);
    return rc;
}

static unsigned os2_search_path(xxemul_os2 *process, const uint32_t *args)
{
    const char *path = os2_string(process, args[1], 4096u);
    const char *name = os2_string(process, args[2], OS2_PATH_MAX);
    if (!path || !name) return OS2_INVALID_ADDRESS;
    if (args[0] & ~7u) return OS2_INVALID_PARAMETER;
    if (args[0] & 2u) {
        size_t length = strlen(path);
        uint32_t offset = OS2_ENV_OFFSET;
        const char *variable = NULL;
        while (offset < OS2_HEAP_OFFSET) {
            const char *item = os2_string(process, process->arena + offset, OS2_HEAP_OFFSET - offset);
            if (!item || !*item) break;
            size_t size = strlen(item);
            if (size > length && item[length] == '=' && os2_equal_n(item, path, length)) {
                variable = item + length + 1u;
                break;
            }
            offset += (uint32_t)size + 1u;
        }
        if (!variable && !(args[0] & 1u)) return OS2_ENVVAR_NOT_FOUND;
        path = variable;
    }
    int current = (args[0] & 1u) != 0u;
    while (current || path) {
        char candidate[OS2_PATH_MAX], full[OS2_PATH_MAX], host[4096];
        size_t length = current ? 0u : strcspn(path, ";");
        if (length + strlen(name) + 2u <= sizeof(candidate)) {
            if (length) memcpy(candidate, path, length);
            size_t used = length;
            if (length && candidate[length - 1u] != ':' && candidate[length - 1u] != '/' && candidate[length - 1u] != '\\')
                candidate[used++] = '\\';
            memcpy(candidate + used, name, strlen(name) + 1u);
            if (!os2_full_path(process, candidate, full) && !os2_host_path(process, full, host, sizeof(host), 0)) {
                size_t bytes = strlen(full) + 1u;
                if (bytes > args[4]) return OS2_BUFFER_OVERFLOW;
                uint8_t *dest = os2_memory(process, args[3], bytes);
                if (!dest) return OS2_INVALID_ADDRESS;
                memcpy(dest, full, bytes);
                return OS2_OK;
            }
        }
        if (current) current = 0;
        else path = path[length] ? path + length + 1u : NULL;
    }
    return 2u;
}

static unsigned os2_query_attach(xxemul_os2 *process, const uint32_t *args)
{
    unsigned drive = 0;
    if (args[2] == 1u) {
        const char *path = os2_string(process, args[0], OS2_PATH_MAX);
        if (!path) return OS2_INVALID_ADDRESS;
        if (!path[0] || path[1] != ':') return OS2_INVALID_DRIVE;
        drive = (unsigned)toupper((unsigned char)path[0]) - 'A' + 1u;
    } else if (args[2] == 3u) {
        uint32_t index = args[1];
        for (drive = 1u; drive <= 26u; ++drive) {
            if ((os2_disk_root(process, drive) || process->drive_images[drive - 1u]) && index && !--index) break;
        }
        if (drive > 26u) return OS2_NO_MORE_FILES;
    } else return args[2] == 2u ? OS2_NO_MORE_FILES : OS2_INVALID_LEVEL;
    if (!drive || drive > 26u || (!os2_disk_root(process, drive) && !process->drive_images[drive - 1u])) return OS2_INVALID_DRIVE;
    /* FSQBUFFER2, a local disk with no attachment-specific data. */
    uint8_t info[] = {3, 0, 2, 0, 3, 0, 0, 0, 'C', ':', 0, 'F', 'A', 'T', 0};
    info[8] = (uint8_t)('A' + drive - 1u);
    uint8_t *size = os2_memory(process, args[4], 4u);
    if (!size) return OS2_INVALID_ADDRESS;
    uint32_t capacity = os2_get32(size);
    os2_put32(size, sizeof(info));
    if (capacity < sizeof(info)) return OS2_BUFFER_OVERFLOW;
    uint8_t *dest = os2_memory(process, args[3], sizeof(info));
    if (!dest) return OS2_INVALID_ADDRESS;
    memcpy(dest, info, sizeof(info));
    return OS2_OK;
}

static int os2_ranges_overlap(uint64_t a, uint32_t length, const os2_lock *b)
{
    return a < (uint64_t)b->offset + b->length && b->offset < a + length;
}

static unsigned os2_file_locks(xxemul_os2 *process, const uint32_t *args)
{
    os2_file *file = os2_handle(process, args[0]);
    if (!file || !file->io || !file->path[0]) return OS2_INVALID_HANDLE;
    uint8_t *unlock = args[1] ? os2_memory(process, args[1], 8u) : NULL;
    uint8_t *lock = args[2] ? os2_memory(process, args[2], 8u) : NULL;
    if ((args[1] && !unlock) || (args[2] && !lock)) return OS2_INVALID_ADDRESS;
    if (args[4] & ~3u) return OS2_INVALID_PARAMETER;
    uint32_t release = unlock ? os2_get32(unlock + 4u) : 0u;
    uint32_t length = lock ? os2_get32(lock + 4u) : 0u;
    uint32_t offset = lock ? os2_get32(lock) : 0u;
    os2_lock *old = NULL, *empty = NULL;
    if (!release && !length) return OS2_INVALID_PARAMETER;
    for (unsigned i = 0u; i < OS2_LOCK_COUNT; ++i) {
        os2_lock *range = &process->locks[i];
        if (!range->file) {
            if (!empty) empty = range;
        } else if (release && range->file == file && range->offset == os2_get32(unlock) && range->length == release) {
            old = range;
        } else if (length && os2_equal(file->path, range->file->path) && os2_ranges_overlap(offset, length, range) &&
                   !(range->shared && (args[4] & 1u))) return 33u;
    }
    if (release && !old) return 158u;
    if (old) {
        old->file = NULL;
        empty = old;
    }
    if (length) {
        if (!empty) return 36u;
        *empty = (os2_lock){file, offset, length, args[4] & 1u};
    }
    return OS2_OK;
}

static int os2_locked(xxemul_os2 *process, os2_file *file, int writing, uint32_t length)
{
    if (!length || !file->path[0]) return 0;
    for (unsigned i = 0u; i < OS2_LOCK_COUNT; ++i) {
        const os2_lock *range = &process->locks[i];
        if (range->file && range->file != file && (writing || !range->shared) &&
            os2_equal(range->file->path, file->path) && os2_ranges_overlap(xx_io_tell(file->io), length, range)) return 1;
    }
    return 0;
}
