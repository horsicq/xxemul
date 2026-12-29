/* Private copy-on-write Windows filesystem transactions. Included after the
 * confined host-path helpers. No path supplied by a guest is used for journal
 * or commit output until win_guest_path_original has canonicalized it. */
/* Microsoft's sys/stat.h has the mode bits but not the POSIX tests. */
#ifndef S_ISDIR
#define S_ISDIR(mode) (((mode) & S_IFMT) == S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(mode) (((mode) & S_IFMT) == S_IFREG)
#endif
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
    uint8_t failed, committed, recount;
};

static win_scratch *win_scratch_at(xxemul_windows *process)
{
    xxemul_windows *root = process->process_tree ? process->process_tree->root : process;
    return root ? root->scratch : NULL;
}

static const char *win_scratch_suffix(const char *root, const char *path)
{
#if defined(_WIN32)
    return xxemul_host_path_relative(root, path);
#else
    size_t length = strlen(root);
    while (length > 1u && root[length - 1u] == '/') --length;
    if (!length || strncmp(path, root, length)) return NULL;
    if (root[length - 1u] != '/' && path[length] && path[length] != '/') return NULL;
    path += length;
    while (*path == '/') ++path;
    return path;
#endif
}

static int win_scratch_inside(const char *path, const char *root)
{
    return win_scratch_suffix(root, path) != NULL;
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

#if !defined(_WIN32)
#define win_scratch_stat lstat

static int win_scratch_no_symlink(const char *path, int creating)
{
    char absolute[2048], cwd[2048];
    if (*path == '/') {
        if (!win_copy(absolute, sizeof(absolute), path)) return 0;
    } else if (!getcwd(cwd, sizeof(cwd)) || !win_scratch_join(absolute, sizeof(absolute), cwd, path)) return 0;
    for (char *part = absolute + 1u;; ++part) {
        char separator = *part;
        if (separator && separator != '/') continue;
        *part = 0;
        struct stat info;
        int ok = lstat(absolute, &info) == 0 ? !S_ISLNK(info.st_mode) :
                 creating && (errno == ENOENT || errno == ENOTDIR);
        *part = separator;
        if (!ok || !separator) return ok;
    }
}
#endif

/* Return success with exists=0 for an absent path. Links and special files are
 * rejected rather than followed, including a final-component link. */
static int win_scratch_info(const char *path, uint8_t digest[32], uint64_t *size, uint32_t *metadata, uint8_t *exists, uint8_t *kind)
{
    memset(digest, 0, 32u);
    *size = 0u;
    *metadata = 0u;
    *exists = 0u;
    *kind = 0u;
#if defined(_WIN32)
    DWORD attributes;
    if (!win_host_no_reparse(path, 1)) return 0;
    attributes = win_host_get_attributes(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) return win_host_missing(GetLastError());
    *exists = 1u;
    *metadata = attributes;
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
        *kind = 2u;
        return 1;
    }
    {
        HANDLE file = win_host_create_file(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING,
                                          FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
        BY_HANDLE_FILE_INFORMATION info;
        xx_sha256_context hash;
        uint8_t buffer[0x8000];
        if (file == INVALID_HANDLE_VALUE) return 0;
        if (!GetFileInformationByHandle(file, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_DIRECTORY))) {
            CloseHandle(file);
            return 0;
        }
        *kind = 1u;
        *metadata = info.dwFileAttributes;
        *size = (uint64_t)info.nFileSizeLow | (uint64_t)info.nFileSizeHigh << 32u;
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
    struct stat info;
    if (win_scratch_stat(path, &info)) return errno == ENOENT || errno == ENOTDIR;
    if (S_ISLNK(info.st_mode)) return 0;
    *exists = 1u;
    *metadata = (uint32_t)info.st_mode;
    if (S_ISDIR(info.st_mode)) {
        *kind = 2u;
        return 1;
    }
    if (!S_ISREG(info.st_mode) || info.st_size < 0) return 0;
    *kind = 1u;
    *size = (uint64_t)info.st_size;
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

#if defined(_WIN32)
static int win_scratch_copy_file(const char *source, const char *destination, uint64_t limit, uint64_t *size)
{
    HANDLE input = win_host_create_file(source, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING,
                                        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
    HANDLE output;
    BY_HANDLE_FILE_INFORMATION info;
    uint8_t buffer[0x8000];
    int ok = 0;
    if (input == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileInformationByHandle(input, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_DIRECTORY))) {
        CloseHandle(input);
        return 0;
    }
    *size = (uint64_t)info.nFileSizeLow | (uint64_t)info.nFileSizeHigh << 32u;
    if (*size > limit) { CloseHandle(input); return 0; }
    output = win_host_create_file(destination, GENERIC_WRITE, 0, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT);
    if (output == INVALID_HANDLE_VALUE) { CloseHandle(input); return 0; }
    for (;;) {
        DWORD count = 0u, written = 0u;
        if (!ReadFile(input, buffer, (DWORD)sizeof(buffer), &count, NULL)) goto done;
        if (!count) break;
        if (!WriteFile(output, buffer, count, &written, NULL) || written != count) goto done;
    }
    ok = SetFileTime(output, &info.ftCreationTime, &info.ftLastAccessTime, &info.ftLastWriteTime) != 0;
done:
    if (!CloseHandle(output)) ok = 0;
    if (!CloseHandle(input)) ok = 0;
    if (ok) {
        DWORD attributes = info.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                                     FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
        ok = win_host_set_attributes(destination, attributes ? attributes : FILE_ATTRIBUTE_NORMAL) != 0;
    }
    if (!ok) (void)win_host_delete_entry(destination);
    return ok;
}
#else
static int win_scratch_copy_file(const char *source, const char *destination, const struct stat *info)
{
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
}
#endif

#if defined(_WIN32)
static int win_scratch_copy_directory_metadata(const char *source, const char *destination)
{
    DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE input = win_host_create_file(source, FILE_READ_ATTRIBUTES, share, OPEN_EXISTING, flags);
    BY_HANDLE_FILE_INFORMATION info;
    if (input == INVALID_HANDLE_VALUE) return 0;
    int ok = GetFileInformationByHandle(input, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
    CloseHandle(input);
    if (!ok) return 0;
    HANDLE output = win_host_create_file(destination, FILE_WRITE_ATTRIBUTES, share, OPEN_EXISTING, flags);
    if (output == INVALID_HANDLE_VALUE) return 0;
    ok = SetFileTime(output, &info.ftCreationTime, &info.ftLastAccessTime, &info.ftLastWriteTime) != 0;
    CloseHandle(output);
    DWORD attributes = info.dwFileAttributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                                 FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
    return ok && win_host_set_attributes(destination, attributes ? attributes : FILE_ATTRIBUTE_NORMAL);
}
#endif

static int win_scratch_remove_tree(const char *path)
{
#if defined(_WIN32)
    DWORD attributes = win_host_get_attributes(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) return win_host_missing(GetLastError());
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
        int ok = 1;
        if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            WIN32_FIND_DATAW found;
            HANDLE search;
            char pattern[2048];
            if (!win_scratch_join(pattern, sizeof(pattern), path, "*")) return 0;
            search = win_host_find_first(pattern, &found);
            if (search == INVALID_HANDLE_VALUE) {
                if (GetLastError() != ERROR_FILE_NOT_FOUND) return 0;
            } else {
                do {
                    char name[1040], child[2048];
                    if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
                    if (!win_host_wide_utf8(found.cFileName, name, sizeof(name)) ||
                        !win_scratch_join(child, sizeof(child), path, name) || !win_scratch_remove_tree(child)) ok = 0;
                } while (FindNextFileW(search, &found));
                if (GetLastError() != ERROR_NO_MORE_FILES) ok = 0;
                FindClose(search);
            }
        }
        if ((attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_READONLY)
            (void)win_host_set_attributes(path, FILE_ATTRIBUTE_NORMAL);
        return win_host_change_directory(path, 1) && ok;
    }
    if ((attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_READONLY)
        (void)win_host_set_attributes(path, FILE_ATTRIBUTE_NORMAL);
    return win_host_delete_entry(path) != 0;
#else
    struct stat info;
    if (win_scratch_stat(path, &info)) return errno == ENOENT;
    if (S_ISLNK(info.st_mode)) return unlink(path) == 0;
    if (S_ISDIR(info.st_mode)) {
        int ok = 1;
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
        return ok;
    }
    return unlink(path) == 0;
#endif
}

/* A NULL destination just counts the tree after a directory rename, when
 * a child's last manifest path may name a different location. */
static int win_scratch_copy_tree(win_scratch *journal, const char *source, const char *destination, int account)
{
#if defined(_WIN32)
    WIN32_FIND_DATAW found;
    HANDLE search;
    char pattern[2048];
    DWORD attributes = win_host_get_attributes(source);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) || (destination && !win_host_change_directory(destination, 0))) return 0;
    if (!win_scratch_join(pattern, sizeof(pattern), source, "*")) return 0;
    search = win_host_find_first(pattern, &found);
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND && (!destination || win_scratch_copy_directory_metadata(source, destination));
    int ok = 1;
    do {
        char name[1040], from[2048], to[2048];
        if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !win_host_wide_utf8(found.cFileName, name, sizeof(name)) ||
            !win_scratch_join(from, sizeof(from), source, name) ||
            (destination && !win_scratch_join(to, sizeof(to), destination, name)) ||
            !win_host_no_reparse(from, 0)) { ok = 0; break; }
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!win_scratch_copy_tree(journal, from, destination ? to : NULL, account)) { ok = 0; break; }
        } else {
            uint64_t size = (uint64_t)found.nFileSizeLow | (uint64_t)found.nFileSizeHigh << 32u;
            uint64_t limit = journal->max_bytes - journal->bytes;
            if (journal->files == journal->max_files || size > limit ||
                (destination && !win_scratch_copy_file(from, to, limit, &size))) {
                if (journal->files == journal->max_files || size > limit) {
                    journal->failed = 1;
                    journal->failure = XXEMUL_STATUS_LIMIT_REACHED;
                }
                ok = 0;
                break;
            }
            ++journal->files;
            journal->bytes += size;
        }
    } while (FindNextFileW(search, &found));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = 0;
    FindClose(search);
    return ok && (!destination || win_scratch_copy_directory_metadata(source, destination));
#else
    struct stat info;
    if (win_scratch_stat(source, &info) || !S_ISDIR(info.st_mode) || (destination && mkdir(destination, 0700))) return 0;
    {
        DIR *directory = opendir(source);
        struct dirent *entry;
        int ok = 1;
        if (!directory) return 0;
        while (ok && (entry = readdir(directory)) != NULL) {
            char from[2048], to[2048];
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if (!win_scratch_join(from, sizeof(from), source, entry->d_name) || (destination && !win_scratch_join(to, sizeof(to), destination, entry->d_name)) || win_scratch_stat(from, &info)) { ok = 0; break; }
            if (S_ISLNK(info.st_mode)) { ok = 0; break; }
            if (S_ISDIR(info.st_mode)) {
                if (!win_scratch_copy_tree(journal, from, destination ? to : NULL, account)) ok = 0;
            } else if (S_ISREG(info.st_mode) && info.st_size >= 0) {
                uint64_t size = (uint64_t)info.st_size;
                if (account && (journal->files == journal->max_files || size > journal->max_bytes - journal->bytes)) {
                    journal->failed = 1; journal->failure = XXEMUL_STATUS_LIMIT_REACHED; ok = 0; break;
                }
                if (destination && !win_scratch_copy_file(from, to, &info)) ok = 0;
                else if (account) { ++journal->files; journal->bytes += size; }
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
    const char *tail;
    unsigned index;
    if (!journal || !(tail = win_scratch_suffix(journal->root, host))) return 0;
    /* Stored layout C/path; manifest layout C:/path. */
    if (tail[0] < 'A' || tail[0] > 'Z' || (tail[1] && tail[1] != '/')) return 0;
    index = (unsigned)(tail[0] - 'A');
    if (!journal->root_used[index]) return 0;
    tail += tail[1] ? 2u : 1u;
    if (strlen(tail) + 4u > relative_capacity) return 0;
    relative[0] = (char)('A' + index);
    relative[1] = ':';
    relative[2] = '/';
    memcpy(relative + 3u, tail, strlen(tail) + 1u);
    return win_scratch_join(original, original_capacity, journal->original_roots[index], tail);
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

static int win_scratch_same_path(const char *left, const char *right)
{
#if defined(_WIN32)
    const char *tail = xxemul_host_path_relative(left, right);
    return tail && !*tail;
#else
    return !strcmp(left, right);
#endif
}

static int win_scratch_redirect(xxemul_windows *process, const char *guest, const char *original, char *host, size_t capacity)
{
    win_scratch *journal = win_scratch_at(process);
    char drive = 'C', folder[2048], letter[2];
    const char *tail;
    if (!journal) return win_copy(host, capacity, original);
    if (journal->failed || journal->committed) return 0;
    (void)win_mounted_root(process, guest, &drive);
    size_t index = (size_t)(drive - 'A');
    if (!journal->root_used[index] || !(tail = win_scratch_suffix(journal->original_roots[index], original))) return 0;
    letter[0] = drive;
    letter[1] = 0;
    if (!win_scratch_join(folder, sizeof(folder), journal->root, letter) || !win_scratch_join(host, capacity, folder, tail)) return 0;
    /* Do not keep a trailing separator on the mount root itself. */
    if (!*tail && !win_copy(host, capacity, folder)) return 0;
#if defined(_WIN32)
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    return !win_storage_journal_busy(owner, host, 0) && win_host_no_reparse(host, 1);
#else
    return win_scratch_no_symlink(host, 1);
#endif
}

/* The guest may keep running after an I/O failure. Refuse publication if
 * a mutating call could have left a partial change in the private tree. */
static void win_scratch_fail(xxemul_windows *process, xxemul_status status)
{
    win_scratch *journal = win_scratch_at(process);
    if (journal && !journal->failed && !journal->committed) {
        journal->failed = 1;
        journal->failure = status;
    }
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
        if (win_scratch_same_path(journal->entries[index].path, path)) return &journal->entries[index];
    }
    return NULL;
}

static int win_scratch_count_tree(win_scratch *journal)
{
    journal->bytes = 0u;
    journal->files = 0u;
    for (size_t i = 0u; i < 26u; ++i) if (journal->root_used[i]) {
        char source[2048], drive[2] = {(char)('A' + i), 0};
        if (!win_scratch_join(source, sizeof(source), journal->root, drive) ||
            !win_scratch_copy_tree(journal, source, NULL, 1)) return 0;
    }
    return 1;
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
    char related_original[2048];
    if (related_host && !win_scratch_names(process, related_host, related_original, sizeof(related_original), related, sizeof(related))) {
        journal->failed = 1; journal->failure = XXEMUL_STATUS_IO_ERROR; process->last_error = 112u; return 0;
    }
    if (journal->entry_count == journal->entry_capacity) {
        size_t capacity = journal->entry_capacity ? journal->entry_capacity * 2u : 32u;
        if (capacity > SIZE_MAX / sizeof(win_scratch_entry) || capacity < journal->entry_capacity) {
            win_scratch_fail(process, XXEMUL_STATUS_OUT_OF_MEMORY);
            process->last_error = 8u;
            return 0;
        }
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
    if (operation == XXEMUL_WINDOWS_SCRATCH_RENAME && entry->new_kind == 2u) journal->recount = 1u;
    if (journal->recount) {
        if (!win_scratch_count_tree(journal)) {
            free(entry->path); free(entry->related_path); memset(entry, 0, sizeof(*entry));
            win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
            process->last_error = 112u;
            return 0;
        }
    } else {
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
    }
    entry->view.path = entry->path;
    entry->view.related_path = entry->related_path;
    ++journal->entry_count;
    ++journal->operations;
    return 1;
}

static int win_scratch_allow_growth(xxemul_windows *process, uint64_t growth, int new_file)
{
    win_scratch *journal = win_scratch_at(process);
    if (!journal || (growth <= journal->max_bytes - journal->bytes &&
                     (!new_file || journal->files < journal->max_files))) return 1;
    win_scratch_fail(process, XXEMUL_STATUS_LIMIT_REACHED);
    process->last_error = 112u;
    return 0;
}

static int win_scratch_file_size_allowed(xxemul_windows *process, const char *path, uint64_t size)
{
    if (!win_scratch_at(process)) return 1;
    win_host_stat_info info;
    if (win_host_stat(path, &info) == 0 && info.st_size >= 0) {
        uint64_t old_size = (uint64_t)info.st_size;
        return size <= old_size || win_scratch_allow_growth(process, size - old_size, 0);
    }
    return errno != ENOENT || win_scratch_allow_growth(process, size, 1);
}

static int win_scratch_resize_allowed(xxemul_windows *process, xx_io_device *io, int64_t length)
{
    if (!win_scratch_prepare(process)) return 0;
    if (win_scratch_at(process)) {
        int64_t size = xx_io_total_size(io);
        if (size >= 0 && length > size && !win_scratch_allow_growth(process, (uint64_t)(length - size), 0)) return 0;
    }
    return 1;
}

static int64_t win_scratch_io_write(xxemul_windows *process, xx_io_device *io, const char *host, const void *bytes, size_t count)
{
    int64_t written;
    if (!io) return -1;
    if (host && !win_scratch_prepare(process)) { process->last_error = 112u; return -1; }
    if (host && win_scratch_at(process)) {
        int64_t position = xx_io_tell(io);
        if (position >= 0 && (count > (uint64_t)(INT64_MAX - position) ||
                              !win_scratch_resize_allowed(process, io, position + (int64_t)count))) return -1;
    }
    written = xx_io_write(io, bytes, count);
    if (host && (written < 0 || !xx_io_file_flush(io) ||
                 ((uint64_t)written < count && win_scratch_at(process)))) {
        win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        return -1;
    }
    if (host && !win_scratch_record(process, host, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL)) {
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

#if defined(_WIN32)
static int win_scratch_make_directory(const char *parent, char *path, size_t capacity)
{
    for (unsigned attempt = 0u; attempt < 128u; ++attempt) {
        char name[96];
        (void)snprintf(name, sizeof(name), ".xxemul-scratch-%lu-%u", (unsigned long)GetCurrentProcessId(), attempt);
        if (!win_scratch_join(path, capacity, parent, name)) return 0;
        if (win_host_change_directory(path, 0)) return 1;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    return 0;
}

/* The public journal API accepts UTF-8 only. Other Windows host-path callers
 * still accept legacy ANSI on input. */
static int win_scratch_absolute(const char *source, char *path, size_t capacity)
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source, -1, NULL, 0) &&
           win_host_full_path(source, path, capacity);
}

static int win_scratch_external_parent(win_scratch *journal, const char *parent)
{
    char canonical[2048], root[2048];
    if (!win_host_no_reparse(parent, 0) || !win_host_long_name(parent, canonical, sizeof(canonical))) return 0;
    if (win_scratch_inside(canonical, journal->root)) return 0;
    for (size_t i = 0u; i < 26u; ++i) if (journal->root_used[i]) {
        if (!win_host_long_name(journal->original_roots[i], root, sizeof(root)) || win_scratch_inside(canonical, root)) return 0;
    }
    return 1;
}
#endif

xxemul_status xxemul_windows_scratch_process_enable(xxemul_windows *process, const xxemul_windows_scratch_config *config)
{
    win_scratch *journal;
    char parent[2048], temporary[2048];
    size_t index;
    if (!process || !config || process->scratch ||
        (process->process_tree && process->process_tree->root != process)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    /* Existing host-backed handles would bypass the new path mapping. */
    if (process->registry_file) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (index = 0u; index < 26u; ++index)
        if (process->drive_image_writable[index]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index)
        if (process->handles[index].in_use && process->handles[index].file_path[0]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (index = 0u; index < WIN_MAX_CHILDREN; ++index)
        if (process->children[index].active) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if defined(_WIN32)
    for (index = 0u; index < process->storage_count; ++index)
        if (process->storage_objects[index].address && process->storage_objects[index].native)
            return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (index = 0u; index < WIN_RESOURCE_UPDATE_HANDLES; ++index)
        if (process->resource_updates[index]) return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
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
#if defined(_WIN32)
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index] && !win_host_no_reparse(journal->original_roots[index], 0)) {
        free(journal); return XXEMUL_STATUS_IO_ERROR;
    }
    char default_parent[2048];
    const char *source = config->parent_directory;
    if (!source && win_host_temp_path(default_parent, sizeof(default_parent))) source = default_parent;
    if (!source || !win_scratch_absolute(source, parent, sizeof(parent)) || !win_scratch_external_parent(journal, parent)) {
        free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (!win_scratch_make_directory(parent, temporary, sizeof(temporary))) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
#else
    if ((config->parent_directory && !win_scratch_no_symlink(config->parent_directory, 0)) ||
        !win_host_full_path(config->parent_directory ? config->parent_directory : "/tmp", parent, sizeof(parent))) {
        free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index] && win_scratch_inside(parent, journal->original_roots[index])) {
        free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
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
    process->scratch = journal;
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
#if defined(_WIN32)
    return win_scratch_absolute(source, output, capacity);
#else
    if (!win_scratch_no_symlink(source, 1)) return 0;
    if (win_host_full_path(source, output, capacity)) return 1;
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
        if (separator == input) {
            if (!win_copy(parent, sizeof(parent), "/")) return 0;
        } else {
            *separator = 0;
            if (!win_copy(parent, sizeof(parent), input)) return 0;
        }
    } else {
        name = input;
        if (!win_copy(parent, sizeof(parent), ".")) return 0;
    }
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    if (!win_host_full_path(parent, canonical, sizeof(canonical))) return 0;
    return win_scratch_join(output, capacity, canonical, name);
#endif
}

#if defined(_WIN32)
static uint32_t win_scratch_copy_guest_file(xxemul_windows *process, const char *from, const char *to, int exclusive)
{
    win_scratch *journal = win_scratch_at(process);
    DWORD attributes = win_host_get_attributes(to);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if (exclusive) return ERROR_FILE_EXISTS;
        if (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_DIRECTORY)) return ERROR_ACCESS_DENIED;
    }
    if (win_scratch_same_path(from, to)) return ERROR_SHARING_VIOLATION;
    win_host_stat_info info;
    if (win_host_stat(from, &info) == 0 && info.st_size >= 0 &&
        !win_scratch_file_size_allowed(process, to, (uint64_t)info.st_size)) return ERROR_DISK_FULL;
    char directory[2048], stage[2048];
    if (!win_scratch_make_directory(journal->root, directory, sizeof(directory))) return (uint32_t)GetLastError();
    uint32_t error = ERROR_FILENAME_EXCED_RANGE;
    if (win_scratch_join(stage, sizeof(stage), directory, "copy")) {
        if (win_host_transfer_file(from, stage, 1, TRUE) &&
            win_host_transfer_file(stage, to, 0, exclusive ? 0u : MOVEFILE_REPLACE_EXISTING)) error = 0u;
        else error = (uint32_t)GetLastError();
    }
    (void)win_scratch_remove_tree(directory);
    if (error == ERROR_ALREADY_EXISTS && exclusive) error = ERROR_FILE_EXISTS;
    return error;
}
#endif

static int win_scratch_host_path(xxemul_windows *process, const char *path, char *host, size_t capacity)
{
    win_scratch *journal = win_scratch_at(process);
    char absolute[2048];
    if (!journal || !win_scratch_output_path(path, absolute, sizeof(absolute))) return 0;
    for (size_t i = 0u; i < 26u; ++i) if (journal->root_used[i]) {
        const char *tail = win_scratch_suffix(journal->original_roots[i], absolute);
        if (tail && *tail) {
            char guest[1024];
            int length = snprintf(guest, sizeof(guest), "%c:/%s", (char)('A' + i), tail);
            return length > 0 && (size_t)length < sizeof(guest) && win_guest_path(process, guest, host, capacity);
        }
    }
    return 0;
}

xxemul_status xxemul_windows_scratch_process_commit(xxemul_windows *process, const char *destination)
{
    xxemul_windows *owner = process ? (process->process_tree ? process->process_tree->root : process) : NULL;
    win_scratch *journal = owner ? owner->scratch : NULL;
    char output[2048];
    if (!journal || !destination || !*destination || journal->committed) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_scratch_output_path(destination, output, sizeof(output))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    destination = output;
    if (journal->failed) return journal->failure;
    if (!win_scratch_flush(owner)) {
        win_scratch_fail(owner, XXEMUL_STATUS_IO_ERROR);
        return journal->failure;
    }
#if defined(_WIN32)
    char parent[2048], stage[2048];
    if (!win_copy(parent, sizeof(parent), destination) || !win_host_no_reparse(destination, 1)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    char *leaf = strrchr(parent, '/');
    if (!leaf || !leaf[1]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    leaf[leaf == parent + 2u && parent[1] == ':' ? 1u : 0u] = 0;
    if (!win_scratch_external_parent(journal, parent)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_host_get_attributes(destination) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND)
        return XXEMUL_STATUS_LIMIT_REACHED;

    /* Stage beside the destination so even cross-volume commits publish by
     * an exclusive rename. No failure can expose an incomplete snapshot. */
    if (!win_scratch_make_directory(parent, stage, sizeof(stage))) return XXEMUL_STATUS_IO_ERROR;
    journal->bytes = 0u;
    journal->files = 0u;
#else
    for (size_t i = 0u; i < 26u; ++i)
        if (journal->root_used[i] && win_scratch_inside(destination, journal->original_roots[i]))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_scratch_inside(destination, journal->root)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    struct stat info;
    if (!win_scratch_stat(destination, &info) || errno != ENOENT) return XXEMUL_STATUS_LIMIT_REACHED;
#if (defined(__linux__) && defined(SYS_renameat2)) || defined(__APPLE__)
    char stage[2048], parent[2048];
    if (!win_copy(parent, sizeof(parent), destination)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    char *leaf = strrchr(parent, '/');
    if (!leaf || !leaf[1]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    leaf[leaf == parent ? 1u : 0u] = 0;
    if (!win_scratch_join(stage, sizeof(stage), parent, ".xxemul-scratch-XXXXXX") || !mkdtemp(stage))
        return XXEMUL_STATUS_IO_ERROR;
#else
    if (mkdir(destination, 0700)) return XXEMUL_STATUS_IO_ERROR;
    const char *stage = destination;
#endif
#endif
    size_t index;
    int ok = 1;
    for (index = 0u; index < 26u && ok; ++index) if (journal->root_used[index]) {
        char source[2048], target[2048], drive[2] = {(char)('A' + index), 0};
        if (!win_scratch_join(source, sizeof(source), journal->root, drive) ||
            !win_scratch_join(target, sizeof(target), stage, drive) ||
            !win_scratch_copy_tree(journal, source, target, 0)) ok = 0;
    }
#if defined(_WIN32)
    if (ok) ok = win_host_transfer_file(stage, destination, 0, MOVEFILE_WRITE_THROUGH) != 0;
#elif defined(__linux__) && defined(SYS_renameat2)
    if (ok) ok = syscall(SYS_renameat2, AT_FDCWD, stage, AT_FDCWD, destination, 1u) == 0;
#elif defined(__APPLE__)
    if (ok) ok = renameatx_np(AT_FDCWD, stage, AT_FDCWD, destination, RENAME_EXCL) == 0;
#endif
    if (!ok) {
        (void)win_scratch_remove_tree(stage);
        win_scratch_fail(owner, XXEMUL_STATUS_IO_ERROR);
        return journal->failure;
    }
    if (win_scratch_remove_tree(journal->root)) journal->root[0] = 0;
    journal->committed = 1;
    return XXEMUL_STATUS_OK;
}

static void win_scratch_close_files(xxemul_windows *process, const win_scratch *journal)
{
    /* Closing a discarded view must not flush its guest bytes. */
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *handle = &process->handles[i];
        if (!handle->in_use || handle->closed) continue;
        if (handle->kind == WIN_HANDLE_ALIAS) handle = &process->handles[handle->root_slot];
        if (handle->file_path[0] && win_scratch_inside(handle->file_path, journal->root))
            (void)win_close_handle(process, 0x100u + i);
    }
    win_resource_updates_destroy(process);
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i)
        if (process->children[i].active && process->children[i].emulator)
            win_scratch_close_files(process->children[i].emulator->windows, journal);
}

xxemul_status xxemul_windows_scratch_process_discard(xxemul_windows *process)
{
    xxemul_windows *owner = process ? (process->process_tree ? process->process_tree->root : process) : NULL;
    win_scratch *journal = owner ? owner->scratch : NULL;
    if (!journal) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_scratch_close_files(owner, journal);
    if (owner->registry_file && owner->registry_file->journal_path) {
        win_registry_file_close(owner->registry_file);
        owner->registry_file = NULL;
    }
    if (*journal->root && !win_scratch_remove_tree(journal->root)) return XXEMUL_STATUS_IO_ERROR;
    win_scratch_free(journal, 0);
    owner->scratch = NULL;
    return XXEMUL_STATUS_OK;
}

static int win_guest_path(xxemul_windows *process, const char *guest, char *host, size_t capacity)
{
    char original[2048];
    if (!win_guest_path_original(process, guest, original, sizeof(original))) return 0;
    return win_scratch_redirect(process, guest, original, host, capacity);
}
