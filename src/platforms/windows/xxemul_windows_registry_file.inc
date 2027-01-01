/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if defined(_WIN32)
#include <wchar.h>
typedef wchar_t win_registry_native_path;
#else
#include <sys/file.h>
typedef char win_registry_native_path;
#endif

struct win_registry_file {
    win_registry_native_path *path;
    char *journal_path;
    char *host_path; /* as given by the caller; NULL for a file in the journal */
#if defined(_WIN32)
    HANDLE lock;
#else
    int lock;
#endif
};

enum {
    WIN_REGISTRY_PATH_INVALID = -1,
    WIN_REGISTRY_PATH_MISSING = 0,
    WIN_REGISTRY_PATH_REGULAR = 1
};

#if defined(_WIN32)
static wchar_t *win_registry_file_absolute(const char *path, xxemul_status *status)
{
    int wide_length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!wide_length) return NULL;
    wchar_t *wide = malloc((size_t)wide_length * sizeof(*wide));
    if (!wide) {
        *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, wide_length);
    DWORD capacity = GetFullPathNameW(wide, 0, NULL, NULL);
    if (!capacity || capacity > 32767u) {
        free(wide);
        return NULL;
    }
    /* Leave room for an extended path prefix and the sibling suffixes. */
    wchar_t *absolute = malloc(((size_t)capacity + 8u) * sizeof(*absolute));
    if (!absolute) {
        free(wide);
        *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    wchar_t *full = absolute + 8u;
    DWORD length = GetFullPathNameW(wide, capacity, full, NULL);
    free(wide);
    if (!length || length >= capacity) goto invalid;
    for (DWORD i = 0; i < length; ++i) {
        if (full[i] == L'/') full[i] = L'\\';
    }
    if (wcsncmp(full, L"\\\\.\\", 4u) == 0) goto invalid;
    int extended = wcsncmp(full, L"\\\\?\\", 4u) == 0;
    if (extended && wcsncmp(full + 4u, L"UNC\\", 4u) != 0 &&
        !(length >= 7u && full[5] == L':' && full[6] == L'\\')) goto invalid;
    const wchar_t *leaf = wcsrchr(full, L'\\');
    if (!leaf || !leaf[1] || wcspbrk(leaf + 1, L":*?\"<>|") ||
        full[length - 1u] == L'.' || full[length - 1u] == L' ') goto invalid;

    const wchar_t *prefix = L"";
    if (!extended && length >= MAX_PATH - 32u) {
        if (full[0] == L'\\' && full[1] == L'\\') {
            prefix = L"\\\\?\\UNC\\";
            full += 2u;
            length -= 2u;
        } else {
            prefix = L"\\\\?\\";
        }
    }
    size_t prefix_length = wcslen(prefix);
    memmove(absolute + prefix_length, full, ((size_t)length + 1u) * sizeof(*absolute));
    memcpy(absolute, prefix, prefix_length * sizeof(*absolute));
    return absolute;

invalid:
    free(absolute);
    return NULL;
}

static int win_registry_file_kind(const wchar_t *path)
{
    DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ?
            WIN_REGISTRY_PATH_MISSING : WIN_REGISTRY_PATH_INVALID;
    }
    return attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE) ?
        WIN_REGISTRY_PATH_INVALID : WIN_REGISTRY_PATH_REGULAR;
}
#else
static char *win_registry_file_absolute(const char *path, xxemul_status *status)
{
    const char *separator = strrchr(path, '/');
    const char *leaf = separator ? separator + 1u : path;
    if (!*leaf || strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0) return NULL;
    char *parent;
    if (separator) {
        size_t length = (size_t)(separator - path) + 1u;
        char *directory = malloc(length + 1u);
        if (!directory) {
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
            return NULL;
        }
        memcpy(directory, path, length);
        directory[length] = '\0';
        parent = realpath(directory, NULL);
        free(directory);
    } else {
        parent = realpath(".", NULL);
    }
    if (!parent) {
        *status = errno == ENOMEM ? XXEMUL_STATUS_OUT_OF_MEMORY : XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    size_t parent_length = strlen(parent), leaf_length = strlen(leaf);
    char *absolute = NULL;
    if (parent_length <= SIZE_MAX - leaf_length - 2u) {
        absolute = malloc(parent_length + leaf_length + 2u);
        if (absolute) {
            memcpy(absolute, parent, parent_length);
            if (absolute[parent_length - 1u] != '/') absolute[parent_length++] = '/';
            memcpy(absolute + parent_length, leaf, leaf_length + 1u);
        }
    }
    if (!absolute) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    free(parent);
    return absolute;
}

static int win_registry_file_kind(const char *path)
{
    struct stat information;
    if (lstat(path, &information) == 0) {
        return S_ISREG(information.st_mode) ? WIN_REGISTRY_PATH_REGULAR : WIN_REGISTRY_PATH_INVALID;
    }
    return errno == ENOENT ? WIN_REGISTRY_PATH_MISSING : WIN_REGISTRY_PATH_INVALID;
}
#endif

static win_registry_native_path *win_registry_file_suffix(const win_registry_native_path *path, const char *suffix)
{
#if defined(_WIN32)
    size_t length = wcslen(path);
#else
    size_t length = strlen(path);
#endif
    size_t added = strlen(suffix);
    if (length > SIZE_MAX / sizeof(*path) - added - 1u) return NULL;
    win_registry_native_path *result = malloc((length + added + 1u) * sizeof(*path));
    if (!result) return NULL;
    memcpy(result, path, length * sizeof(*path));
    for (size_t i = 0; i <= added; ++i) result[length + i] = (win_registry_native_path)suffix[i];
    return result;
}

static void win_registry_file_close(win_registry_file *file)
{
    if (!file) return;
#if defined(_WIN32)
    if (file->lock != INVALID_HANDLE_VALUE) CloseHandle(file->lock);
#else
    if (file->lock >= 0) close(file->lock);
#endif
    free(file->path);
    free(file->journal_path);
    free(file->host_path);
    free(file);
}

static xxemul_status win_registry_file_load(const win_registry_file *file, win_registry *registry)
{
    int kind = win_registry_file_kind(file->path);
    if (kind == WIN_REGISTRY_PATH_MISSING) return XXEMUL_STATUS_OK;
    if (kind != WIN_REGISTRY_PATH_REGULAR) return XXEMUL_STATUS_IO_ERROR;
#if defined(_WIN32)
    /* Prevent replacement between validation and the xxfclib open. */
    HANDLE guard = CreateFileW(file->path, GENERIC_READ, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (guard == INVALID_HANDLE_VALUE) return XXEMUL_STATUS_IO_ERROR;
    BY_HANDLE_FILE_INFORMATION information;
    xx_io_device *input = NULL;
    if (GetFileType(guard) == FILE_TYPE_DISK && GetFileInformationByHandle(guard, &information) &&
        !(information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        input = xx_io_file_open_w(file->path, "rb");
#else
    xx_io_device *input = xx_io_file_open(file->path, "rb");
#endif
    xxemul_status status = XXEMUL_STATUS_IO_ERROR;
    if (input) {
        if (win_registry_file_kind(file->path) == WIN_REGISTRY_PATH_REGULAR)
            status = win_registry_read_ini(registry, input);
        if (xx_io_close(input) != 0 && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_IO_ERROR;
    }
#if defined(_WIN32)
    CloseHandle(guard);
#endif
    return status;
}

static xxemul_status win_registry_file_open(const char *utf8_path, win_registry *registry, win_registry_file **out, int scratch)
{
    if (!out) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (!utf8_path || !*utf8_path || !registry) return XXEMUL_STATUS_INVALID_ARGUMENT;

    win_registry_file *file = calloc(1u, sizeof(*file));
    if (!file) return XXEMUL_STATUS_OUT_OF_MEMORY;
#if defined(_WIN32)
    file->lock = INVALID_HANDLE_VALUE;
#else
    file->lock = -1;
#endif
    xxemul_status status = XXEMUL_STATUS_INVALID_ARGUMENT;
    file->path = win_registry_file_absolute(utf8_path, &status);
    if (!file->path) goto failed;
    if (scratch) {
        /* The journal is already private. A lock sibling would become a
         * guest file and could be copied to the published snapshot. */
        size_t length = strlen(utf8_path) + 1u;
        file->journal_path = malloc(length);
        if (!file->journal_path) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto failed; }
        memcpy(file->journal_path, utf8_path, length);
    } else {
        size_t length = strlen(utf8_path) + 1u;
        file->host_path = malloc(length);
        if (!file->host_path) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto failed; }
        memcpy(file->host_path, utf8_path, length);
        win_registry_native_path *lock_path = win_registry_file_suffix(file->path, ".lock");
        status = XXEMUL_STATUS_OUT_OF_MEMORY;
        if (!lock_path) goto failed;

        status = XXEMUL_STATUS_IO_ERROR;
#if defined(_WIN32)
        file->lock = CreateFileW(lock_path, GENERIC_READ | GENERIC_WRITE | DELETE, 0u, NULL, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        free(lock_path);
        if (file->lock == INVALID_HANDLE_VALUE || GetFileType(file->lock) != FILE_TYPE_DISK) goto failed;
#else
        file->lock = open(lock_path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
        free(lock_path);
        struct stat information;
        if (file->lock < 0 || fstat(file->lock, &information) != 0 || !S_ISREG(information.st_mode) ||
            flock(file->lock, LOCK_EX | LOCK_NB) != 0) goto failed;
#endif
    }
    status = win_registry_file_load(file, registry);
    if (status != XXEMUL_STATUS_OK) goto failed;
    *out = file;
    return XXEMUL_STATUS_OK;

failed:
    win_registry_file_close(file);
    return status;
}

static xxemul_status win_registry_file_write(const win_registry_native_path *path, const win_registry *registry,
                                            int allow_replace)
{
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    for (unsigned attempt = 0; attempt < 64u; ++attempt) {
        char suffix[48];
        snprintf(suffix, sizeof(suffix), ".tmp-%lu-%u", pid, attempt);
        win_registry_native_path *stage = win_registry_file_suffix(path, suffix);
        if (!stage) return XXEMUL_STATUS_OUT_OF_MEMORY;
#if defined(_WIN32)
        xx_io_device *output = xx_io_file_open_w(stage, "wbx");
#else
        xx_io_device *output = xx_io_file_open(stage, "wbx");
#endif
        if (!output) {
            int occupied = win_registry_file_kind(stage) != WIN_REGISTRY_PATH_MISSING;
            free(stage);
            if (occupied) continue;
            return XXEMUL_STATUS_IO_ERROR;
        }

        xxemul_status status;
#if !defined(_WIN32)
        if (chmod(stage, 0600) != 0) status = XXEMUL_STATUS_IO_ERROR;
        else
#endif
        status = win_registry_write_ini(registry, output);
        if (xx_io_close(output) != 0 && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_IO_ERROR;
        if (status == XXEMUL_STATUS_OK) {
            int kind = win_registry_file_kind(path);
            int replace = allow_replace && kind == WIN_REGISTRY_PATH_REGULAR;
#if defined(_WIN32)
            if (kind == WIN_REGISTRY_PATH_INVALID ||
                !xx_io_file_replace_w(stage, path, replace))
#else
            if (kind == WIN_REGISTRY_PATH_INVALID ||
                !xx_io_file_replace_a(stage, path, replace))
#endif
                status = XXEMUL_STATUS_IO_ERROR;
        }
        if (status != XXEMUL_STATUS_OK) {
#if defined(_WIN32)
            (void)xx_io_file_remove_w(stage);
#else
            (void)xx_io_file_remove_a(stage);
#endif
        }
        free(stage);
        return status;
    }
    return XXEMUL_STATUS_IO_ERROR;
}

static xxemul_status win_registry_file_save(const win_registry_file *file, const win_registry *registry)
{
    return win_registry_file_write(file->path, registry, 1);
}

xxemul_status xxemul_windows_export_registry_file(xxemul_windows *process, const char *guest_directory)
{
    static const char suffix[] = "/Registry.ini";
    char guest[1024], host[WIN_HOST_PATH_CAPACITY];
    if (!process->registry_shared || tolower((unsigned char)guest_directory[0]) != 'c' || guest_directory[1] != ':' ||
        (guest_directory[2] != '/' && guest_directory[2] != '\\'))
        return XXEMUL_STATUS_INVALID_ARGUMENT;

    /* Pass a guest-root-relative path so it cannot be recognized as a host
       working-directory alias. Reject ambiguous Windows path components. */
    const char *directory = guest_directory + 3u;
    directory += strspn(directory, "/\\");
    size_t length = strlen(directory);
    if (length > sizeof(guest) - sizeof(suffix) - 1u || strpbrk(directory, ":*?\"<>|"))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (const char *component = directory; *component;) {
        size_t count = strcspn(component, "/\\");
        if (count && (component[count - 1u] == '.' || component[count - 1u] == ' '))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        component += count;
        if (*component) ++component;
    }
    guest[0] = '/';
    memcpy(guest + 1u, directory, length);
    size_t separator = !length || directory[length - 1u] == '/' || directory[length - 1u] == '\\';
    memcpy(guest + 1u + length, suffix + separator, sizeof(suffix) - separator);
    if (!win_guest_path(process, guest, host, sizeof(host))) return XXEMUL_STATUS_IO_ERROR;

    xxemul_status status = XXEMUL_STATUS_INVALID_ARGUMENT;
    win_registry_native_path *target = win_registry_file_absolute(host, &status);
    if (!target) return status;
    const win_registry_native_path *attached = process->registry_file ? process->registry_file->path : NULL;
#if defined(_WIN32)
    int same = attached && CompareStringOrdinal(target, -1, attached, -1, TRUE) == CSTR_EQUAL;
#else
    int same = attached && strcmp(target, attached) == 0;
#endif
    if (same && win_registry_file_kind(target) == WIN_REGISTRY_PATH_REGULAR)
        status = XXEMUL_STATUS_OK;
    else if (!win_scratch_prepare(process)) status = XXEMUL_STATUS_LIMIT_REACHED;
    else {
        uint64_t before = win_scratch_footprint(process, host);
        status = win_registry_file_write(target, &process->registry, 0);
        if (status != XXEMUL_STATUS_OK) win_scratch_fail(process, status);
        else if (!win_scratch_record_change(process, host, before ? XXEMUL_WINDOWS_SCRATCH_WRITE : XXEMUL_WINDOWS_SCRATCH_CREATE, NULL, before))
            status = XXEMUL_STATUS_LIMIT_REACHED;
    }
    free(target);
    return status;
}

xxemul_status xxemul_windows_registry_process_visit(xxemul_windows *process, xxemul_windows_registry_visitor visitor, void *user)
{
    static const char *const roots[WIN_REG_ROOTS] = {
        "HKEY_CLASSES_ROOT", "HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE", "HKEY_USERS",
        "HKEY_PERFORMANCE_DATA", "HKEY_CURRENT_CONFIG", "HKEY_DYN_DATA"
    };
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    win_registry *registry = &owner->registry;
    /* The version values appear with the first registry call of a guest.
     * They are not a change made by it. */
    win_version_registry(owner, registry);
    size_t capacity = (size_t)WIN_REG_KEYS * (WIN_REG_NAME + 1u) + 32u;
    uint16_t *buffer = malloc(capacity * sizeof(*buffer));
    if (!buffer) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xxemul_status status = XXEMUL_STATUS_OK;
    int stop = 0;
    for (size_t index = 0u; index < registry->key_count && !stop; ++index) {
        /* Built from the leaf to the root, at the end of the buffer. */
        size_t at = capacity - 1u, key = index;
        buffer[at] = 0u;
        for (size_t depth = 0u; key >= WIN_REG_ROOTS; ++depth) {
            const uint16_t *name = registry->keys[key].name;
            size_t length = 0u;
            while (length < WIN_REG_NAME && name[length]) ++length;
            if (depth == WIN_REG_KEYS || registry->keys[key].parent >= registry->key_count) {
                status = XXEMUL_STATUS_IO_ERROR;
                break;
            }
            at -= length;
            memcpy(buffer + at, name, length * sizeof(*name));
            buffer[--at] = '\\';
            key = registry->keys[key].parent;
        }
        if (status != XXEMUL_STATUS_OK) break;
        size_t root_length = strlen(roots[key]);
        at -= root_length;
        for (size_t i = 0u; i < root_length; ++i) buffer[at + i] = (uint8_t)roots[key][i];
        xxemul_windows_registry_entry entry;
        memset(&entry, 0, sizeof(entry));
        entry.key = buffer + at;
        if (index >= WIN_REG_ROOTS) stop = visitor(user, &entry);
        for (size_t i = 0u; i < registry->value_count && !stop; ++i) {
            const win_reg_value *value = &registry->values[i];
            if (value->key != index) continue;
            entry.name = value->name;
            entry.type = value->type;
            entry.data = value->data;
            entry.size = value->size;
            stop = visitor(user, &entry);
        }
    }
    free(buffer);
    return status;
}
