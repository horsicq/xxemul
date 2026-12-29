/* Private copy-on-write Windows filesystem transactions. Included after the
 * confined host-path helpers. No path supplied by a guest is used for journal
 * or commit output until win_guest_path_original has canonicalized it. */
#define WIN_SCRATCH_DEFAULT_BYTES UINT64_C(268435456)
#define WIN_SCRATCH_DEFAULT_FILES UINT64_C(16384)
#define WIN_SCRATCH_DEFAULT_OPERATIONS UINT64_C(65536)

typedef struct win_scratch_entry {
    xxemul_windows_scratch_entry view;
    char *path, *related_path;
    uint8_t original_kind, new_kind; /* 0=missing, 1=file, 2=directory */
} win_scratch_entry;

struct win_scratch {
    char root[2048];
    char original_roots[26][2048];
    uint8_t root_used[26];
    uint64_t max_bytes, max_files, max_operations;
    uint64_t bytes, files, operations;
    win_scratch_entry *entries;
    size_t entry_count, entry_capacity;
    xxemul_status failure;
    uint8_t failed, committed;
};

static win_scratch *win_scratch_at(xxemul_windows *process)
{
    xxemul_windows *root = process->process_tree ? process->process_tree->root : process;
    return root ? root->scratch : NULL;
}

static int win_scratch_inside(const char *path, const char *root)
{
    size_t length = strlen(root);
    while (length > 1u && root[length - 1u] == '/') --length;
    return !strncmp(path, root, length) && (!path[length] || path[length] == '/');
}

static int win_scratch_join(char *output, size_t capacity, const char *left, const char *right)
{
    size_t a = strlen(left), b = strlen(right);
    if (a + b + 2u > capacity) return 0;
    memcpy(output, left, a);
    if (a && left[a - 1u] != '/') output[a++] = '/';
    memcpy(output + a, right, b + 1u);
    return 1;
}

static int win_scratch_stat(const char *path, struct stat *info)
{
#if defined(_WIN32)
    return stat(path, info);
#else
    return lstat(path, info);
#endif
}

static uint32_t win_scratch_metadata(const struct stat *info)
{
#if defined(_WIN32)
    uint32_t result = S_ISDIR(info->st_mode) ? 0x10u : 0x20u;
    if (!(info->st_mode & S_IWRITE)) result |= 1u;
    return result;
#else
    return (uint32_t)info->st_mode;
#endif
}

/* Return success with exists=0 for an absent path. Links and special files are
 * rejected rather than followed, including a final-component link. */
static int win_scratch_info(const char *path, uint8_t digest[32], uint64_t *size, uint32_t *metadata, uint8_t *exists, uint8_t *kind)
{
    struct stat info;
    memset(digest, 0, 32u);
    *size = 0u;
    *metadata = 0u;
    *exists = 0u;
    *kind = 0u;
    if (win_scratch_stat(path, &info)) {
        if (errno == ENOENT || errno == ENOTDIR) return 1;
        return 0;
    }
#if !defined(_WIN32)
    if (S_ISLNK(info.st_mode)) return 0;
#endif
    *exists = 1u;
    *metadata = win_scratch_metadata(&info);
    if (S_ISDIR(info.st_mode)) {
        *kind = 2u;
        return 1;
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0) return 0;
    *kind = 1u;
    *size = (uint64_t)info.st_size;
#if defined(_WIN32)
    {
        HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        xx_sha256_context hash;
        uint8_t buffer[0x8000];
        if (file == INVALID_HANDLE_VALUE) return 0;
        if (!xx_sha256_init(&hash)) { CloseHandle(file); return 0; }
        for (;;) {
            DWORD count = 0u;
            if (!ReadFile(file, buffer, (DWORD)sizeof(buffer), &count, NULL)) { CloseHandle(file); return 0; }
            if (!count) break;
            xx_sha256_update(&hash, buffer, count);
        }
        CloseHandle(file);
        return xx_sha256_final(&hash, digest, 32u) != 0;
    }
#else
    {
        int file = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        xx_sha256_context hash;
        uint8_t buffer[0x8000];
        if (file < 0) return 0;
        if (!xx_sha256_init(&hash)) { close(file); return 0; }
        for (;;) {
            ssize_t count = read(file, buffer, sizeof(buffer));
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) { close(file); return 0; }
            if (!count) break;
            xx_sha256_update(&hash, buffer, (size_t)count);
        }
        if (close(file)) return 0;
        return xx_sha256_final(&hash, digest, 32u) != 0;
    }
#endif
}

static int win_scratch_copy_file(const char *source, const char *destination, const struct stat *info)
{
#if defined(_WIN32)
    HANDLE input = CreateFileA(source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    HANDLE output;
    uint8_t buffer[0x8000];
    int ok = 0;
    if (input == INVALID_HANDLE_VALUE) return 0;
    output = CreateFileA(destination, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (output == INVALID_HANDLE_VALUE) { CloseHandle(input); return 0; }
    for (;;) {
        DWORD count = 0u, written = 0u;
        if (!ReadFile(input, buffer, (DWORD)sizeof(buffer), &count, NULL)) goto done;
        if (!count) break;
        if (!WriteFile(output, buffer, count, &written, NULL) || written != count) goto done;
    }
    if (info && !(info->st_mode & S_IWRITE)) {
        DWORD attributes = GetFileAttributesA(destination);
        if (attributes == INVALID_FILE_ATTRIBUTES || !SetFileAttributesA(destination, attributes | FILE_ATTRIBUTE_READONLY)) goto done;
    }
    ok = 1;
done:
    if (!CloseHandle(output)) ok = 0;
    if (!CloseHandle(input)) ok = 0;
    if (!ok) DeleteFileA(destination);
    return ok;
#else
    int input = open(source, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    int output;
    uint8_t buffer[0x8000];
    int ok = 0;
    if (input < 0) return 0;
    output = open(destination, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (output < 0) { close(input); return 0; }
    for (;;) {
        ssize_t count = read(input, buffer, sizeof(buffer));
        size_t offset = 0u;
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) goto done;
        if (!count) break;
        while (offset < (size_t)count) {
            ssize_t written = write(output, buffer + offset, (size_t)count - offset);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) goto done;
            offset += (size_t)written;
        }
    }
    if (info && fchmod(output, info->st_mode & 0777u)) goto done;
    ok = 1;
done:
    if (close(output)) ok = 0;
    if (close(input)) ok = 0;
    if (!ok) unlink(destination);
    return ok;
#endif
}

static int win_scratch_remove_tree(const char *path)
{
    struct stat info;
    if (win_scratch_stat(path, &info)) return errno == ENOENT;
#if !defined(_WIN32)
    if (S_ISLNK(info.st_mode)) return unlink(path) == 0;
#endif
    if (S_ISDIR(info.st_mode)) {
        int ok = 1;
#if defined(_WIN32)
        WIN32_FIND_DATAA found;
        HANDLE search;
        char pattern[2048];
        if (!win_scratch_join(pattern, sizeof(pattern), path, "*")) return 0;
        search = FindFirstFileA(pattern, &found);
        if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
        do {
            char child[2048];
            if (!strcmp(found.cFileName, ".") || !strcmp(found.cFileName, "..")) continue;
            if (!win_scratch_join(child, sizeof(child), path, found.cFileName) || !win_scratch_remove_tree(child)) ok = 0;
        } while (FindNextFileA(search, &found));
        FindClose(search);
        if (RemoveDirectoryA(path) == 0) ok = 0;
#else
        DIR *directory = opendir(path);
        struct dirent *entry;
        if (!directory) return 0;
        while ((entry = readdir(directory)) != NULL) {
            char child[2048];
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if (!win_scratch_join(child, sizeof(child), path, entry->d_name) || !win_scratch_remove_tree(child)) ok = 0;
        }
        closedir(directory);
        if (rmdir(path)) ok = 0;
#endif
        return ok;
    }
#if defined(_WIN32)
    SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
    return DeleteFileA(path) != 0;
#else
    return unlink(path) == 0;
#endif
}

static int win_scratch_copy_tree(win_scratch *journal, const char *source, const char *destination, int initial)
{
    struct stat info;
    if (win_scratch_stat(source, &info) || !S_ISDIR(info.st_mode)) return 0;
#if !defined(_WIN32)
    if (S_ISLNK(info.st_mode)) return 0;
#endif
#if defined(_WIN32)
    if (!CreateDirectoryA(destination, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
#else
    if (mkdir(destination, 0700) && errno != EEXIST) return 0;
#endif
#if defined(_WIN32)
    {
        WIN32_FIND_DATAA found;
        HANDLE search;
        char pattern[2048];
        int ok = 1;
        if (!win_scratch_join(pattern, sizeof(pattern), source, "*")) return 0;
        search = FindFirstFileA(pattern, &found);
        if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
        do {
            char from[2048], to[2048];
            if (!strcmp(found.cFileName, ".") || !strcmp(found.cFileName, "..")) continue;
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !win_scratch_join(from, sizeof(from), source, found.cFileName) || !win_scratch_join(to, sizeof(to), destination, found.cFileName)) { ok = 0; break; }
            if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (!win_scratch_copy_tree(journal, from, to, initial)) { ok = 0; break; }
            } else {
                uint64_t size = (uint64_t)found.nFileSizeLow | (uint64_t)found.nFileSizeHigh << 32u;
                if (initial && (journal->files == journal->max_files || size > journal->max_bytes - journal->bytes)) { journal->failed = 1; journal->failure = XXEMUL_STATUS_LIMIT_REACHED; ok = 0; break; }
                if (!win_scratch_copy_file(from, to, NULL)) { ok = 0; break; }
                if (initial) { ++journal->files; journal->bytes += size; }
            }
        } while (FindNextFileA(search, &found));
        FindClose(search);
        return ok;
    }
#else
    {
        DIR *directory = opendir(source);
        struct dirent *entry;
        int ok = 1;
        if (!directory) return 0;
        while (ok && (entry = readdir(directory)) != NULL) {
            char from[2048], to[2048];
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if (!win_scratch_join(from, sizeof(from), source, entry->d_name) || !win_scratch_join(to, sizeof(to), destination, entry->d_name) || win_scratch_stat(from, &info)) { ok = 0; break; }
            if (S_ISLNK(info.st_mode)) { ok = 0; break; }
            if (S_ISDIR(info.st_mode)) {
                if (!win_scratch_copy_tree(journal, from, to, initial)) ok = 0;
            } else if (S_ISREG(info.st_mode) && info.st_size >= 0) {
                uint64_t size = (uint64_t)info.st_size;
                if (initial && (journal->files == journal->max_files || size > journal->max_bytes - journal->bytes)) {
                    journal->failed = 1; journal->failure = XXEMUL_STATUS_LIMIT_REACHED; ok = 0; break;
                }
                if (!win_scratch_copy_file(from, to, &info)) ok = 0;
                else if (initial) { ++journal->files; journal->bytes += size; }
            } else ok = 0;
        }
        closedir(directory);
        return ok;
    }
#endif
}

static void win_scratch_free(win_scratch *journal, int remove_files)
{
    size_t index;
    if (!journal) return;
    if (remove_files && *journal->root) (void)win_scratch_remove_tree(journal->root);
    for (index = 0u; index < journal->entry_count; ++index) {
        free(journal->entries[index].path);
        free(journal->entries[index].related_path);
    }
    free(journal->entries);
    free(journal);
}

static char *win_scratch_strdup(const char *text)
{
    size_t length = strlen(text) + 1u;
    char *copy = (char *)malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

static int win_scratch_names(xxemul_windows *process, const char *host, char *original, size_t original_capacity,
                             char *relative, size_t relative_capacity)
{
    win_scratch *journal = win_scratch_at(process);
    xxemul_windows *root = process->process_tree ? process->process_tree->root : process;
    size_t index, root_length;
    const char *tail;
    if (!journal || !root) return 0;
    root_length = strlen(journal->root);
    if (win_scratch_inside(host, journal->root)) {
        tail = host + root_length;
        if (*tail == '/') ++tail;
        if (strlen(tail) + 1u > relative_capacity) return 0;
        /* Stored layout C/path; manifest layout C:/path. */
        if (tail[0] < 'A' || tail[0] > 'Z') return 0;
        relative[0] = tail[0];
        relative[1] = ':';
        relative[2] = '/';
        if (strlen(tail + 1u) + 3u > relative_capacity) return 0;
        while (*tail && *tail != '/') ++tail;
        if (*tail == '/') ++tail;
        if (strlen(tail) + 4u > relative_capacity) return 0;
        memcpy(relative + 3u, tail, strlen(tail) + 1u);
        index = (unsigned)(relative[0] - 'A');
        if (!journal->root_used[index] || !win_scratch_join(original, original_capacity, journal->original_roots[index], tail)) return 0;
        return 1;
    }
    for (index = 0u; index < 26u; ++index) {
        if (!journal->root_used[index]) continue;
        if (!win_scratch_inside(host, journal->original_roots[index])) continue;
        root_length = strlen(journal->original_roots[index]);
        tail = host + root_length;
        if (*tail == '/') ++tail;
        if (strlen(tail) + 4u > relative_capacity) return 0;
        relative[0] = (char)('A' + index); relative[1] = ':'; relative[2] = '/';
        memcpy(relative + 3u, tail, strlen(tail) + 1u);
        return win_copy(original, original_capacity, host);
    }
    return 0;
}

static char win_scratch_drive_root(xxemul_windows *process, const char *host, char *root, size_t capacity)
{
    win_scratch *journal = win_scratch_at(process);
    size_t index;
    if (!journal || !*journal->root) return 0;
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index]) {
        char candidate[2048], drive[2] = {(char)('A' + index), 0};
        if (!win_scratch_join(candidate, sizeof(candidate), journal->root, drive)) return 0;
        if (win_scratch_inside(host, candidate)) return win_copy(root, capacity, candidate) ? (char)('A' + index) : 0;
    }
    return 0;
}

static int win_scratch_redirect(xxemul_windows *process, const char *original, char *host, size_t capacity)
{
    win_scratch *journal = win_scratch_at(process);
    char ignored[2048], relative[2048], *tail;
    if (!journal) return win_copy(host, capacity, original);
    if (journal->failed || journal->committed) return 0;
    if (win_scratch_inside(original, journal->root)) return win_copy(host, capacity, original);
    if (!win_scratch_names(process, original, ignored, sizeof(ignored), relative, sizeof(relative))) return 0;
    /* C:/path is stored as C/path to keep the drive separator out of a host name. */
    relative[1] = '/';
    tail = relative + 2u;
    if (*tail == '/') memmove(tail, tail + 1u, strlen(tail));
    return win_scratch_join(host, capacity, journal->root, relative);
}

static int win_scratch_prepare(xxemul_windows *process)
{
    win_scratch *journal = win_scratch_at(process);
    if (!journal) return 1;
    if (!journal->failed && !journal->committed && journal->operations < journal->max_operations) return 1;
    if (!journal->failed) { journal->failed = 1; journal->failure = XXEMUL_STATUS_LIMIT_REACHED; }
    process->last_error = 112u;
    return 0;
}

static win_scratch_entry *win_scratch_previous(win_scratch *journal, const char *path)
{
    size_t index = journal->entry_count;
    while (index) {
        --index;
        if (!strcmp(journal->entries[index].path, path)) return &journal->entries[index];
    }
    return NULL;
}

static int win_scratch_record(xxemul_windows *process, const char *host, xxemul_windows_scratch_operation operation, const char *related_host)
{
    win_scratch *journal = win_scratch_at(process);
    win_scratch_entry *entry, *previous;
    char original[2048] = {0}, relative[2048], related[2048] = {0};
    uint64_t old_size = 0u;
    uint8_t old_kind = 0u;
    if (!journal) return 1;
    if (journal->failed || journal->committed || !win_scratch_prepare(process) ||
        !win_scratch_names(process, host, original, sizeof(original), relative, sizeof(relative))) {
        if (journal && !journal->failed) { journal->failed = 1; journal->failure = XXEMUL_STATUS_IO_ERROR; }
        process->last_error = 112u;
        return 0;
    }
    if (related_host && !win_scratch_names(process, related_host, original, sizeof(original), related, sizeof(related))) {
        journal->failed = 1; journal->failure = XXEMUL_STATUS_IO_ERROR; process->last_error = 112u; return 0;
    }
    /* win_scratch_names reused original for the related conversion. */
    if (!win_scratch_names(process, host, original, sizeof(original), relative, sizeof(relative))) return 0;
    if (journal->entry_count == journal->entry_capacity) {
        size_t capacity = journal->entry_capacity ? journal->entry_capacity * 2u : 32u;
        win_scratch_entry *entries = (win_scratch_entry *)realloc(journal->entries, capacity * sizeof(*entries));
        if (!entries) { journal->failed = 1; journal->failure = XXEMUL_STATUS_OUT_OF_MEMORY; process->last_error = 8u; return 0; }
        journal->entries = entries;
        journal->entry_capacity = capacity;
    }
    previous = win_scratch_previous(journal, relative);
    if (previous) { old_size = previous->view.new_size; old_kind = previous->new_kind; }
    entry = &journal->entries[journal->entry_count];
    memset(entry, 0, sizeof(*entry));
    entry->path = win_scratch_strdup(relative);
    entry->related_path = *related ? win_scratch_strdup(related) : NULL;
    entry->view.operation = operation;
    if (!entry->path || (*related && !entry->related_path) ||
        !win_scratch_info(original, entry->view.original_sha256, &entry->view.original_size, &entry->view.original_metadata, &entry->view.original_exists, &entry->original_kind) ||
        !win_scratch_info(host, entry->view.new_sha256, &entry->view.new_size, &entry->view.new_metadata, &entry->view.new_exists, &entry->new_kind)) {
        free(entry->path); free(entry->related_path); memset(entry, 0, sizeof(*entry));
        journal->failed = 1; journal->failure = XXEMUL_STATUS_IO_ERROR; process->last_error = 5u; return 0;
    }
    if (!previous) { old_size = entry->view.original_size; old_kind = entry->original_kind; }
    if (old_kind == 1u) {
        if (journal->bytes >= old_size) journal->bytes -= old_size; else journal->bytes = 0u;
        if (journal->files) --journal->files;
    }
    if (entry->new_kind == 1u) {
        if (entry->view.new_size > journal->max_bytes - journal->bytes || journal->files == journal->max_files) {
            free(entry->path); free(entry->related_path); memset(entry, 0, sizeof(*entry));
            journal->failed = 1; journal->failure = XXEMUL_STATUS_LIMIT_REACHED; process->last_error = 112u; return 0;
        }
        journal->bytes += entry->view.new_size;
        ++journal->files;
    }
    entry->view.path = entry->path;
    entry->view.related_path = entry->related_path;
    ++journal->entry_count;
    ++journal->operations;
    return 1;
}

static int64_t win_scratch_io_write(xxemul_windows *process, xx_io_device *io, const char *host, const void *bytes, size_t count)
{
    int64_t written;
    if (!io) return -1;
    if (host && !win_scratch_prepare(process)) { process->last_error = 112u; return -1; }
    written = xx_io_write(io, bytes, count);
    if (written >= 0 && host && !xx_io_file_flush(io)) written = -1;
    if (written >= 0 && host && !win_scratch_record(process, host, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL)) {
        process->last_error = 112u;
        return -1;
    }
    return written;
}

static int win_scratch_flush(xxemul_windows *process)
{
    size_t index;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_handle *handle = &process->handles[index];
        if (handle->in_use && handle->kind == WIN_HANDLE_FILE && handle->io && handle->file_path[0] &&
            !xx_io_file_flush(handle->io)) return 0;
        if (handle->in_use && handle->kind == WIN_HANDLE_MAPPING && handle->view_address &&
            !win_mapping_flush(process, handle, handle->view_address, 0u)) return 0;
    }
    for (index = 0u; index < WIN_MAX_CHILDREN; ++index)
        if (process->children[index].active && process->children[index].emulator &&
            !win_scratch_flush(process->children[index].emulator->windows)) return 0;
    return 1;
}

xxemul_status xxemul_windows_scratch_process_enable(xxemul_windows *process, const xxemul_windows_scratch_config *config)
{
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    win_scratch *journal;
    char parent[2048], temporary[2048];
    size_t index;
    if (!process || !config || (owner && owner->scratch)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (process->process_tree && process->process_tree->root != process) return XXEMUL_STATUS_INVALID_ARGUMENT;
    journal = (win_scratch *)calloc(1u, sizeof(*journal));
    if (!journal) return XXEMUL_STATUS_OUT_OF_MEMORY;
    journal->max_bytes = config->max_bytes ? config->max_bytes : WIN_SCRATCH_DEFAULT_BYTES;
    journal->max_files = config->max_files ? config->max_files : WIN_SCRATCH_DEFAULT_FILES;
    journal->max_operations = config->max_operations ? config->max_operations : WIN_SCRATCH_DEFAULT_OPERATIONS;
    if (!win_working_root(process, journal->original_roots[2], sizeof(journal->original_roots[2]))) { free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    journal->root_used[2] = 1u;
    for (index = 0u; index < 26u; ++index) if (process->drive_roots[index]) {
        if (!win_host_full_path(process->drive_roots[index], journal->original_roots[index], sizeof(journal->original_roots[index]))) { free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT; }
        journal->root_used[index] = 1u;
    }
    if (config->parent_directory) {
        if (!win_host_full_path(config->parent_directory, parent, sizeof(parent))) { free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    } else {
#if defined(_WIN32)
        DWORD length = GetTempPathA((DWORD)sizeof(parent), parent);
        if (!length || length >= sizeof(parent)) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
        for (index = 0u; parent[index]; ++index) if (parent[index] == '\\') parent[index] = '/';
#else
        if (!win_host_full_path("/tmp", parent, sizeof(parent))) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
#endif
    }
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index] && win_scratch_inside(parent, journal->original_roots[index])) {
        free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
#if defined(_WIN32)
    {
        unsigned attempt;
        int made = 0;
        for (attempt = 0u; attempt < 128u && !made; ++attempt) {
            char name[96];
            (void)snprintf(name, sizeof(name), ".xxemul-scratch-%lu-%u", (unsigned long)GetCurrentProcessId(), attempt);
            if (!win_scratch_join(temporary, sizeof(temporary), parent, name)) break;
            made = CreateDirectoryA(temporary, NULL) != 0;
            if (!made && GetLastError() != ERROR_ALREADY_EXISTS) break;
        }
        if (!made) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
    }
#else
    if (!win_scratch_join(temporary, sizeof(temporary), parent, ".xxemul-scratch-XXXXXX") || !mkdtemp(temporary)) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
#endif
    if (!win_copy(journal->root, sizeof(journal->root), temporary)) { (void)win_scratch_remove_tree(temporary); free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index]) {
        char drive[2] = {(char)('A' + index), 0};
        char destination[2048];
        if (!win_scratch_join(destination, sizeof(destination), journal->root, drive) || !win_scratch_copy_tree(journal, journal->original_roots[index], destination, 1)) {
            xxemul_status status = journal->failed ? journal->failure : XXEMUL_STATUS_IO_ERROR;
            win_scratch_free(journal, 1);
            return status;
        }
    }
    owner->scratch = journal;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_scratch_process_visit(xxemul_windows *process, xxemul_windows_scratch_visitor visitor, void *user)
{
    win_scratch *journal = process ? win_scratch_at(process) : NULL;
    size_t index;
    if (!journal || !visitor) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (index = 0u; index < journal->entry_count; ++index) {
        journal->entries[index].view.path = journal->entries[index].path;
        journal->entries[index].view.related_path = journal->entries[index].related_path;
        if (visitor(user, &journal->entries[index].view)) break;
    }
    return XXEMUL_STATUS_OK;
}

static int win_scratch_output_path(const char *source, char *output, size_t capacity)
{
    if (win_host_full_path(source, output, capacity)) return 1;
#if defined(_WIN32)
    return 0;
#else
    char input[2048], parent[2048], canonical[2048];
    char *separator;
    const char *name;
    size_t length;
    if (!win_copy(input, sizeof(input), source)) return 0;
    length = strlen(input);
    while (length > 1u && input[length - 1u] == '/') input[--length] = 0;
    separator = strrchr(input, '/');
    if (separator) {
        name = separator + 1u;
        if (separator == input) separator[1] = 0;
        else *separator = 0;
        if (!win_copy(parent, sizeof(parent), input)) return 0;
    } else {
        name = input;
        if (!win_copy(parent, sizeof(parent), ".")) return 0;
    }
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    if (!win_host_full_path(parent, canonical, sizeof(canonical))) return 0;
    return win_scratch_join(output, capacity, canonical, name);
#endif
}

xxemul_status xxemul_windows_scratch_process_commit(xxemul_windows *process, const char *destination)
{
    xxemul_windows *owner = process ? (process->process_tree ? process->process_tree->root : process) : NULL;
    win_scratch *journal = owner ? owner->scratch : NULL;
    struct stat info;
    char output[2048];
    if (!journal || !destination || !*destination || journal->committed) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_scratch_output_path(destination, output, sizeof(output))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    destination = output;
    if (journal->failed) {
        (void)win_scratch_remove_tree(journal->root);
        journal->root[0] = 0;
        return journal->failure;
    }
    if (!win_scratch_flush(owner)) {
        journal->failed = 1; journal->failure = XXEMUL_STATUS_IO_ERROR;
        (void)win_scratch_remove_tree(journal->root); journal->root[0] = 0;
        return journal->failure;
    }
    if (!win_scratch_stat(destination, &info) || errno != ENOENT) {
        (void)win_scratch_remove_tree(journal->root); journal->root[0] = 0;
        journal->failed = 1; journal->failure = XXEMUL_STATUS_LIMIT_REACHED;
        return journal->failure;
    }
    /* The source is the private no-link snapshot. Destination creation is
     * atomic; every child is CREATE_NEW/O_EXCL and any failure removes it. */
#if defined(_WIN32)
    if (!CreateDirectoryA(destination, NULL)) {
#else
    if (mkdir(destination, 0700)) {
#endif
        (void)win_scratch_remove_tree(journal->root);
        journal->root[0] = 0;
        journal->failed = 1;
        journal->failure = XXEMUL_STATUS_IO_ERROR;
        return journal->failure;
    }
    {
        size_t index;
        int ok = 1;
        for (index = 0u; index < 26u && ok; ++index) if (journal->root_used[index]) {
            char source[2048], target[2048], drive[2] = {(char)('A' + index), 0};
            if (!win_scratch_join(source, sizeof(source), journal->root, drive) ||
                !win_scratch_join(target, sizeof(target), destination, drive) ||
                !win_scratch_copy_tree(journal, source, target, 0)) ok = 0;
        }
        if (!ok) {
            (void)win_scratch_remove_tree(destination);
            (void)win_scratch_remove_tree(journal->root);
            journal->root[0] = 0;
            journal->failed = 1;
            journal->failure = XXEMUL_STATUS_IO_ERROR;
            return journal->failure;
        }
    }
    (void)win_scratch_remove_tree(journal->root);
    journal->root[0] = 0;
    journal->committed = 1;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_scratch_process_discard(xxemul_windows *process)
{
    xxemul_windows *owner = process ? (process->process_tree ? process->process_tree->root : process) : NULL;
    win_scratch *journal = owner ? owner->scratch : NULL;
    if (!journal) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_scratch_free(journal, 1);
    owner->scratch = NULL;
    return XXEMUL_STATUS_OK;
}

static int win_guest_path(xxemul_windows *process, const char *guest, char *host, size_t capacity)
{
    char original[2048];
    if (!win_guest_path_original(process, guest, original, sizeof(original))) return 0;
    return win_scratch_redirect(process, original, host, capacity);
}
