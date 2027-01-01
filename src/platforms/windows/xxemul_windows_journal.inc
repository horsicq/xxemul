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

static int win_scratch_output_path(const char *source, char *output, size_t capacity);

typedef struct win_scratch_entry {
    xxemul_windows_scratch_entry view;
    char *path, *related_path;
    uint8_t original_kind, new_kind; /* 0=missing, 1=file, 2=directory */
    uint8_t original_digest_ready;
    uint64_t hash;
    size_t first, latest;
} win_scratch_entry;

struct win_scratch {
    char root[WIN_HOST_PATH_CAPACITY];
    char published[WIN_HOST_PATH_CAPACITY];
    char original_roots[26][WIN_HOST_PATH_CAPACITY];
    uint8_t root_used[26];
    uint64_t max_bytes, max_files, max_operations;
    uint64_t bytes, files, operations;
    win_scratch_entry *entries;
    size_t entry_count, entry_capacity;
    size_t *paths;
    size_t path_count, path_capacity;
    xxemul_status failure;
    uint8_t failed, committed;
#if defined(_WIN32)
    void *root_handle; /* open for the journal's life: pins the private tree's root */
#endif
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
#if defined(_WIN32)
/* The walk over every component from the drive root costs a lookup each,
 * several times per guest call, and each lookup gets slower as a directory
 * grows. The journal holds its root open without sharing deletion, so
 * Windows lets nobody rename or replace the root or a directory above it:
 * for a private path only the part below the root can change. */
static int win_scratch_no_reparse(const win_scratch *journal, const char *path, int creating)
{
    size_t length = journal && journal->root_handle ? strlen(journal->root) : 0u;
    if (length && !strncmp(path, journal->root, length) && (!path[length] || path[length] == '/'))
        return win_host_no_reparse_below(path, length, creating);
    return win_host_no_reparse(path, creating);
}
#endif

static int win_scratch_info_at(const win_scratch *journal, const char *path, uint8_t digest[32], uint64_t *size,
                               uint32_t *metadata, uint8_t *exists, uint8_t *kind)
{
    if (digest) memset(digest, 0, 32u);
    *size = 0u;
    *metadata = 0u;
    *exists = 0u;
    *kind = 0u;
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!win_scratch_no_reparse(journal, path, 1)) return 0;
    if (!win_host_get_file_data(path, &data)) return win_host_missing(GetLastError());
    *exists = 1u;
    *metadata = data.dwFileAttributes;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        *kind = 2u;
        return 1;
    }
    *kind = 1u;
    *size = (uint64_t)data.nFileSizeLow | (uint64_t)data.nFileSizeHigh << 32u;
    if (!digest) return 1;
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
    (void)journal;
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
    if (!digest) return 1;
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

static int win_scratch_info(const char *path, uint8_t digest[32], uint64_t *size, uint32_t *metadata, uint8_t *exists, uint8_t *kind)
{
    return win_scratch_info_at(NULL, path, digest, size, metadata, exists, kind);
}

#if defined(_WIN32)
/* shared: the source is a private file that a stopped guest may still hold
 * open for writing. Its data was flushed; do not ask for the guest's handle
 * to be closed first. A file of the user's tree is read without that. */
static int win_scratch_copy_file(const char *source, const char *destination, uint64_t limit, uint64_t *size, int shared)
{
    HANDLE input = win_host_create_file(source, GENERIC_READ,
                                        shared ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : FILE_SHARE_READ,
                                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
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
                                                     FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_ATTRIBUTE_TEMPORARY);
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

#if defined(_WIN32)
/* Removal and ownership of scratch directories work on handles. A path that
 * was checked can name something else a moment later: another process can
 * rename a subdirectory and leave a junction under the old name. */
#define WIN_SCRATCH_MARKER L".xxemul-owner"
#define WIN_SCRATCH_TREE_ACCESS (DELETE | FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE)
#define WIN_SCRATCH_LEAF_ACCESS (DELETE | FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE)
#define WIN_SCRATCH_SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)
#define WIN_SCRATCH_LIST_BYTES 4096u

typedef struct win_nt_string {
    USHORT length, capacity;
    wchar_t *text;
} win_nt_string;

typedef struct win_nt_attributes {
    ULONG length;
    HANDLE root;
    win_nt_string *name;
    ULONG attributes;
    void *security, *quality;
} win_nt_attributes;

typedef struct win_nt_io {
    union { LONG status; void *pointer; } result;
    ULONG_PTR information;
} win_nt_io;

typedef LONG (WINAPI *win_nt_create_file)(HANDLE *, ULONG, win_nt_attributes *, win_nt_io *, LARGE_INTEGER *,
                                          ULONG, ULONG, ULONG, ULONG, void *, ULONG);
typedef ULONG (WINAPI *win_nt_status_error)(LONG);

/* Open or create one name below an open directory. Win32 has no call that
 * resolves a name against a directory handle, so this uses the system call
 * under CreateFile. With parent NULL the name is an absolute \??\ path. A
 * link is opened itself, never its target. disposition: 1 open, 2 create. */
static HANDLE win_scratch_open_at(HANDLE parent, const wchar_t *name, size_t units, ULONG access, ULONG share,
                                  ULONG disposition, ULONG options)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    win_nt_create_file create = ntdll ? (win_nt_create_file)(void (*)(void))GetProcAddress(ntdll, "NtCreateFile") : NULL;
    win_nt_status_error convert = ntdll ? (win_nt_status_error)(void (*)(void))GetProcAddress(ntdll, "RtlNtStatusToDosError") : NULL;
    win_nt_string text;
    win_nt_attributes attributes;
    win_nt_io io;
    HANDLE handle = INVALID_HANDLE_VALUE;
    if (!create || !convert || !units || units > 32767u) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    text.length = text.capacity = (USHORT)(units * sizeof(wchar_t));
    text.text = (wchar_t *)(uintptr_t)name;
    memset(&attributes, 0, sizeof(attributes));
    attributes.length = (ULONG)sizeof(attributes);
    attributes.root = parent;
    attributes.name = &text;
    attributes.attributes = 0x40u; /* OBJ_CASE_INSENSITIVE */
    /* FILE_SYNCHRONOUS_IO_NONALERT, FILE_OPEN_FOR_BACKUP_INTENT and
     * FILE_OPEN_REPARSE_POINT: what CreateFile passes for a plain handle
     * with FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT. */
    LONG status = create(&handle, access, &attributes, &io, NULL, FILE_ATTRIBUTE_NORMAL, share, disposition,
                         options | 0x00204020u, NULL, 0u);
    if (status < 0) {
        SetLastError(convert(status));
        return INVALID_HANDLE_VALUE;
    }
    return handle;
}

/* The absolute name of a host path in the form win_scratch_open_at takes. */
static wchar_t *win_scratch_nt_path(const char *path, wchar_t *buffer, size_t capacity)
{
    wchar_t *wide = win_host_native(path, buffer, capacity);
    if (wide) wide = win_host_extend_path(wide, buffer, capacity);
    if (wide && wide[0] == L'\\' && wide[1] == L'\\' && (wide[2] == L'?' || wide[2] == L'.') && wide[3] == L'\\') {
        wide[1] = wide[2] = L'?';
        return wide;
    }
    win_host_native_free(wide, buffer);
    SetLastError(ERROR_INVALID_NAME);
    return NULL;
}

/* Unlink the name a handle was opened with. The handle is the proof of what
 * is removed; nothing is looked up again. */
static int win_scratch_delete_handle(HANDLE handle, const BY_HANDLE_FILE_INFORMATION *info)
{
    /* FILE_DISPOSITION_INFO_EX: delete, POSIX semantics, ignore read-only.
     * The name goes at once even if another handle is open, and no attribute
     * that a hard link outside the tree shares has to be changed. */
    struct { ULONG flags; } extended = {0x1u | 0x2u | 0x10u};
    FILE_DISPOSITION_INFO plain;
    if (SetFileInformationByHandle(handle, (FILE_INFO_BY_HANDLE_CLASS)21, &extended, sizeof(extended))) return 1;
    /* Older systems and FAT volumes only know the plain request. */
    if ((info->dwFileAttributes & FILE_ATTRIBUTE_READONLY) &&
        ((info->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || info->nNumberOfLinks <= 1u)) {
        FILE_BASIC_INFO basic;
        memset(&basic, 0, sizeof(basic));
        basic.FileAttributes = info->dwFileAttributes & ~(DWORD)FILE_ATTRIBUTE_READONLY;
        if (!basic.FileAttributes) basic.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        (void)SetFileInformationByHandle(handle, FileBasicInfo, &basic, sizeof(basic));
    }
    plain.DeleteFile = TRUE;
    return SetFileInformationByHandle(handle, FileDispositionInfo, &plain, sizeof(plain)) != 0;
}

/* Remove one file or link of an open directory. An absent name is fine. */
static int win_scratch_delete_at(HANDLE directory, const wchar_t *name)
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE entry = win_scratch_open_at(directory, name, wcslen(name), WIN_SCRATCH_LEAF_ACCESS, WIN_SCRATCH_SHARE_ALL, 1u, 0u);
    if (entry == INVALID_HANDLE_VALUE) return win_host_missing(GetLastError());
    int ok = GetFileInformationByHandle(entry, &info) && win_scratch_delete_handle(entry, &info);
    CloseHandle(entry);
    return ok;
}

typedef struct win_scratch_level {
    HANDLE directory;
    uint8_t *entries; /* one batch of FILE_ID_BOTH_DIR_INFO records */
    DWORD next;
    uint8_t started, loaded, seen, failed, passes;
} win_scratch_level;

static FILE_ID_BOTH_DIR_INFO *win_scratch_next_entry(win_scratch_level *level, int *ok)
{
    FILE_ID_BOTH_DIR_INFO *entry;
    if (!level->entries && !(level->entries = malloc(WIN_SCRATCH_LIST_BYTES))) {
        *ok = 0;
        level->failed = 1u;
        return NULL;
    }
    if (!level->loaded) {
        if (!GetFileInformationByHandleEx(level->directory, level->started ? FileIdBothDirectoryInfo : FileIdBothDirectoryRestartInfo,
                                          level->entries, WIN_SCRATCH_LIST_BYTES)) {
            if (GetLastError() != ERROR_NO_MORE_FILES) {
                *ok = 0;
                level->failed = 1u;
            }
            return NULL;
        }
        level->started = level->loaded = 1u;
        level->next = 0u;
    }
    entry = (FILE_ID_BOTH_DIR_INFO *)(void *)(level->entries + level->next);
    if (entry->NextEntryOffset) level->next += entry->NextEntryOffset;
    else level->loaded = 0u;
    return entry;
}

/* Delete everything below an open directory and then the directory itself.
 * Every child is opened relative to its parent's handle and judged by the
 * handle it was opened with. A rename, or a junction put in a directory's
 * place while this runs, cannot lead outside the tree: a link is unlinked
 * and never entered. Each ancestor stays open without FILE_SHARE_DELETE, so
 * it cannot be renamed or replaced while its children go.
 * keep_last names an entry of the top directory (the owner marker) that is
 * removed only when everything else is gone: a tree that could be removed
 * only in part keeps it and is found and retried by a later run.
 * The caller closes root in every case. Returns 1 if nothing is left. */
static int win_scratch_remove_handle(HANDLE root, const wchar_t *keep_last)
{
    size_t depth = 1u, capacity = 16u;
    win_scratch_level *levels = calloc(capacity, sizeof(*levels));
    int ok = 1;
    if (!levels) return 0;
    levels[0].directory = root;
    while (depth) {
        win_scratch_level *level = &levels[depth - 1u];
        BY_HANDLE_FILE_INFORMATION info;
        FILE_ID_BOTH_DIR_INFO *entry = win_scratch_next_entry(level, &ok);
        if (!entry) {
            int again = 0;
            if (level->failed) {
                /* Something below could not be removed: keep this directory. */
            } else if (depth == 1u && keep_last && level->seen) {
                /* Remove the marker only after a pass that saw nothing else. */
                if (level->passes < 3u) again = 1;
                else ok = 0;
            } else if (depth == 1u && keep_last && !win_scratch_delete_at(root, keep_last)) {
                ok = 0;
            } else if (!GetFileInformationByHandle(level->directory, &info) || !win_scratch_delete_handle(level->directory, &info)) {
                /* Entries that appeared behind the listing get more passes. */
                if (GetLastError() == ERROR_DIR_NOT_EMPTY && level->passes < 3u) again = 1;
                else {
                    ok = 0;
                    level->failed = 1u;
                }
            }
            if (again) {
                level->started = level->loaded = level->seen = 0u;
                ++level->passes;
                continue;
            }
            free(level->entries);
            if (depth > 1u) {
                if (level->failed) level[-1].failed = 1u;
                CloseHandle(level->directory);
            }
            --depth;
            continue;
        }
        size_t units = entry->FileNameLength / sizeof(wchar_t);
        const wchar_t *name = entry->FileName;
        if (name[0] == L'.' && (units == 1u || (units == 2u && name[1] == L'.'))) continue;
        if (depth == 1u && keep_last && CompareStringOrdinal(name, (int)units, keep_last, -1, TRUE) == CSTR_EQUAL) continue;
        level->seen = 1u;
        int enter = (entry->FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
        HANDLE child = win_scratch_open_at(level->directory, name, units, enter ? WIN_SCRATCH_TREE_ACCESS : WIN_SCRATCH_LEAF_ACCESS,
                                           enter ? FILE_SHARE_READ | FILE_SHARE_WRITE : WIN_SCRATCH_SHARE_ALL, 1u, 0u);
        if (child == INVALID_HANDLE_VALUE) {
            if (!win_host_missing(GetLastError())) {
                ok = 0;
                level->failed = 1u;
            }
            continue;
        }
        int known = GetFileInformationByHandle(child, &info) != 0;
        if (known && enter &&
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY) {
            if (depth == capacity) {
                win_scratch_level *grown = capacity <= SIZE_MAX / 2u / sizeof(*levels) ?
                                           realloc(levels, capacity * 2u * sizeof(*levels)) : NULL;
                if (grown) {
                    levels = grown;
                    capacity *= 2u;
                    level = &levels[depth - 1u];
                }
            }
            if (depth < capacity) {
                memset(&levels[depth], 0, sizeof(*levels));
                levels[depth++].directory = child;
                continue;
            }
            known = 0;
        }
        /* A file, a link of any kind, or a name whose type changed after it
         * was listed. Unlink that name; a directory among the last group is
         * not entered and goes only if it is empty. */
        if (!known || !win_scratch_delete_handle(child, &info)) {
            ok = 0;
            level->failed = 1u;
        }
        CloseHandle(child);
    }
    free(levels);
    return ok;
}
#else
static int win_scratch_remove_tree(const char *path)
{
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
}
#endif

typedef struct win_scratch_usage {
    uint64_t bytes, files;
} win_scratch_usage;

static int win_scratch_check_file(win_scratch *journal, const win_scratch_usage *usage, uint64_t size)
{
    if (usage->files == journal->max_files || size > journal->max_bytes - usage->bytes) {
        journal->failed = 1u;
        journal->failure = XXEMUL_STATUS_LIMIT_REACHED;
        return 0;
    }
    return 1;
}

/* Reuse the two path buffers at each depth. A deep tree can fit into a
 * single long path even when a pair of path buffers per frame would not. */
static int win_scratch_copy_tree(win_scratch *journal, char *source, char *destination, win_scratch_usage *usage)
{
    size_t from_length = strlen(source), to_length = strlen(destination);
#if defined(_WIN32)
    WIN32_FIND_DATAW found;
    DWORD attributes = win_host_get_attributes(source);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) || !win_host_change_directory(destination, 0) ||
        from_length + 3u > WIN_HOST_PATH_CAPACITY) return 0;
    memcpy(source + from_length, "/*", 3u);
    HANDLE search = win_host_find_first(source, &found);
    source[from_length] = 0;
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND && win_scratch_copy_directory_metadata(source, destination);
    int ok = 1;
    do {
        char name[1040];
        if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
        if (!win_host_wide_utf8(found.cFileName, name, sizeof(name))) {
            journal->failed = 1u;
            journal->failure = XXEMUL_STATUS_INVALID_PATH_ENCODING;
            ok = 0;
            break;
        }
        size_t length = strlen(name);
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            from_length + length + 2u > WIN_HOST_PATH_CAPACITY || to_length + length + 2u > WIN_HOST_PATH_CAPACITY) {
            ok = 0;
            break;
        }
        source[from_length] = destination[to_length] = '/';
        memcpy(source + from_length + 1u, name, length + 1u);
        memcpy(destination + to_length + 1u, name, length + 1u);
        if (!win_scratch_no_reparse(journal, source, 0)) ok = 0;
        else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = win_scratch_copy_tree(journal, source, destination, usage);
        } else {
            uint64_t size = (uint64_t)found.nFileSizeLow | (uint64_t)found.nFileSizeHigh << 32u;
            uint64_t limit = journal->max_bytes - usage->bytes;
            ok = win_scratch_check_file(journal, usage, size) &&
                 win_scratch_copy_file(source, destination, limit, &size, win_scratch_inside(source, journal->root));
            if (ok) {
                ++usage->files;
                usage->bytes += size;
            } else if (size > limit) (void)win_scratch_check_file(journal, usage, size);
        }
        source[from_length] = destination[to_length] = 0;
    } while (ok && FindNextFileW(search, &found));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = 0;
    FindClose(search);
    return ok && win_scratch_copy_directory_metadata(source, destination);
#else
    struct stat info;
    if (win_scratch_stat(source, &info) || !S_ISDIR(info.st_mode) || mkdir(destination, 0700)) return 0;
    DIR *directory = opendir(source);
    if (!directory) return 0;
    struct dirent *entry;
    int ok = 1;
    while (ok && (entry = readdir(directory)) != NULL) {
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        size_t length = strlen(name);
        if (from_length + length + 2u > WIN_HOST_PATH_CAPACITY || to_length + length + 2u > WIN_HOST_PATH_CAPACITY) {
            ok = 0;
            break;
        }
        source[from_length] = destination[to_length] = '/';
        memcpy(source + from_length + 1u, name, length + 1u);
        memcpy(destination + to_length + 1u, name, length + 1u);
        if (win_scratch_stat(source, &info) || S_ISLNK(info.st_mode)) ok = 0;
        else if (S_ISDIR(info.st_mode)) ok = win_scratch_copy_tree(journal, source, destination, usage);
        else if (S_ISREG(info.st_mode) && info.st_size >= 0) {
            uint64_t size = (uint64_t)info.st_size;
            ok = win_scratch_check_file(journal, usage, size) && win_scratch_copy_file(source, destination, &info);
            if (ok) { ++usage->files; usage->bytes += size; }
        } else ok = 0;
        source[from_length] = destination[to_length] = 0;
    }
    closedir(directory);
    return ok;
#endif
}

/* Remove the private tree. On failure the rest keeps its owner marker and
 * the root stays pinned, so that it can be tried again. */
static int win_scratch_remove_root(win_scratch *journal)
{
#if defined(_WIN32)
    if (journal->root_handle) {
        if (!win_scratch_remove_handle((HANDLE)journal->root_handle, WIN_SCRATCH_MARKER)) return 0;
        CloseHandle((HANDLE)journal->root_handle);
        journal->root_handle = NULL;
    }
#else
    if (*journal->root && !win_scratch_remove_tree(journal->root)) return 0;
#endif
    journal->root[0] = 0;
    return 1;
}

static void win_scratch_free(win_scratch *journal, int remove_files)
{
    size_t index;
    if (!journal) return;
    if (remove_files) (void)win_scratch_remove_root(journal);
#if defined(_WIN32)
    if (journal->root_handle) CloseHandle((HANDLE)journal->root_handle);
#endif
    for (index = 0u; index < journal->entry_count; ++index) {
        free(journal->entries[index].path);
        free(journal->entries[index].related_path);
    }
    free(journal->entries);
    free(journal->paths);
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
        char candidate[WIN_HOST_PATH_CAPACITY], drive[2] = {(char)('A' + index), 0};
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
    char drive = 'C', folder[WIN_HOST_PATH_CAPACITY], letter[2];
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
    return !win_storage_journal_busy(owner, host, 0) && win_scratch_no_reparse(journal, host, 1);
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

/* Hash the ordinal case-insensitive spelling on Windows. The equality
 * check still uses the host resolver's comparison to handle collisions. */
static uint64_t win_scratch_path_hash(const char *path)
{
    uint64_t hash = UINT64_C(14695981039346656037);
#if defined(_WIN32)
    wchar_t wide[WIN_HOST_PATH_CAPACITY], upper[WIN_HOST_PATH_CAPACITY];
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, (int)WIN_HOST_PATH_CAPACITY);
    if (count) count = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, wide, count, upper,
                                    (int)WIN_HOST_PATH_CAPACITY, NULL, NULL, 0u);
    for (int i = 0; i < count; ++i) hash = (hash ^ (uint16_t)upper[i]) * UINT64_C(1099511628211);
#else
    for (; *path; ++path) hash = (hash ^ (uint8_t)*path) * UINT64_C(1099511628211);
#endif
    return hash;
}

static int win_scratch_reserve_path(win_scratch *journal)
{
    if (journal->path_count < journal->path_capacity / 2u) return 1;
    if (journal->path_capacity > SIZE_MAX / 2u / sizeof(*journal->paths)) return 0;
    size_t capacity = journal->path_capacity ? journal->path_capacity * 2u : 32u;
    size_t *paths = calloc(capacity, sizeof(*paths));
    if (!paths) return 0;
    for (size_t i = 0u; i < journal->path_capacity; ++i) if (journal->paths[i]) {
        size_t first = journal->paths[i];
        size_t slot = (size_t)journal->entries[first - 1u].hash & (capacity - 1u);
        while (paths[slot]) slot = (slot + 1u) & (capacity - 1u);
        paths[slot] = first;
    }
    free(journal->paths);
    journal->paths = paths;
    journal->path_capacity = capacity;
    return 1;
}

/* A file contributes its length plus one to this per-path measurement.
 * Zero represents either an absent path or a directory. Directory moves
 * leave descendant sizes and the total file count unchanged. */
static uint64_t win_scratch_footprint(xxemul_windows *process, const char *path)
{
    uint64_t size;
    uint32_t metadata;
    uint8_t exists, kind;
    if (!*path || !win_scratch_at(process)) return 0u;
    if (!win_scratch_info_at(win_scratch_at(process), path, NULL, &size, &metadata, &exists, &kind) || size == UINT64_MAX) {
        win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        return 0u;
    }
    return kind == 1u ? size + 1u : 0u;
}

static int win_scratch_record_entry(xxemul_windows *process, const char *host, xxemul_windows_scratch_operation operation,
                                     const char *related_host, uint64_t before)
{
    win_scratch *journal = win_scratch_at(process);
    char original[WIN_HOST_PATH_CAPACITY], relative[WIN_HOST_PATH_CAPACITY], related[WIN_HOST_PATH_CAPACITY] = {0};
    if (!journal || !*host) return 1;
    if (!win_scratch_prepare(process) ||
        !win_scratch_names(process, host, original, sizeof(original), relative, sizeof(relative))) goto io_error;
    if (related_host) {
        char related_original[WIN_HOST_PATH_CAPACITY];
        if (!win_scratch_names(process, related_host, related_original, sizeof(related_original), related, sizeof(related))) goto io_error;
    }
    if (!win_scratch_reserve_path(journal)) goto memory_error;
    if (journal->entry_count == journal->entry_capacity) {
        if (journal->entry_capacity > SIZE_MAX / 2u / sizeof(*journal->entries)) goto memory_error;
        size_t capacity = journal->entry_capacity ? journal->entry_capacity * 2u : 32u;
        win_scratch_entry *entries = realloc(journal->entries, capacity * sizeof(*entries));
        if (!entries) goto memory_error;
        journal->entries = entries;
        journal->entry_capacity = capacity;
    }
    uint64_t hash = win_scratch_path_hash(relative);
    size_t slot = (size_t)hash & (journal->path_capacity - 1u);
    while (journal->paths[slot]) {
        win_scratch_entry *key = &journal->entries[journal->paths[slot] - 1u];
        if (key->hash == hash && win_scratch_same_path(key->path, relative)) break;
        slot = (slot + 1u) & (journal->path_capacity - 1u);
    }
    size_t first_index = journal->paths[slot] ? journal->paths[slot] - 1u : journal->entry_count;
    win_scratch_entry *entry = &journal->entries[journal->entry_count];
    win_scratch_entry *first = &journal->entries[first_index];
    memset(entry, 0, sizeof(*entry));
    entry->view.operation = operation;
    entry->first = first_index;
    entry->hash = hash;
    if (first == entry) {
        if (!win_scratch_info(original, NULL, &entry->view.original_size, &entry->view.original_metadata,
                              &entry->view.original_exists, &entry->original_kind)) goto io_error;
    } else {
        entry->view.original_size = first->view.original_size;
        entry->view.original_metadata = first->view.original_metadata;
        entry->view.original_exists = first->view.original_exists;
        entry->original_kind = first->original_kind;
    }
    if (!win_scratch_info_at(journal, host, NULL, &entry->view.new_size, &entry->view.new_metadata,
                          &entry->view.new_exists, &entry->new_kind)) goto io_error;
    uint64_t bytes = journal->bytes, files = journal->files;
    if (before != UINT64_MAX) {
        if (before) {
            if (!files || bytes < before - 1u) goto io_error;
            bytes -= before - 1u;
            --files;
        }
        if (entry->new_kind == 1u) {
            if (entry->view.new_size > journal->max_bytes - bytes || files == journal->max_files) {
                win_scratch_fail(process, XXEMUL_STATUS_LIMIT_REACHED);
                process->last_error = 112u;
                return 0;
            }
            bytes += entry->view.new_size;
            ++files;
        }
    }
    entry->path = win_scratch_strdup(relative);
    entry->related_path = *related ? win_scratch_strdup(related) : NULL;
    if (!entry->path || (*related && !entry->related_path)) {
        free(entry->path);
        free(entry->related_path);
        goto memory_error;
    }
    entry->view.path = entry->path;
    entry->view.related_path = entry->related_path;
    if (!journal->paths[slot]) {
        journal->paths[slot] = first_index + 1u;
        ++journal->path_count;
    }
    first->latest = journal->entry_count++;
    ++journal->operations;
    journal->bytes = bytes;
    journal->files = files;
    return 1;
memory_error:
    win_scratch_fail(process, XXEMUL_STATUS_OUT_OF_MEMORY);
    process->last_error = 8u;
    return 0;
io_error:
    win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
    process->last_error = 5u;
    return 0;
}

static int win_scratch_record_change(xxemul_windows *process, const char *host, xxemul_windows_scratch_operation operation,
                                     const char *related_host, uint64_t before)
{
    if (!win_scratch_record_entry(process, host, operation, related_host, before)) return 0;
    win_change_committed(process, host, operation, related_host);
    return 1;
}

static int win_scratch_record(xxemul_windows *process, const char *host, xxemul_windows_scratch_operation operation, const char *related_host)
{
    return win_scratch_record_change(process, host, operation, related_host, UINT64_MAX);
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
    int file = host && *host;
    int scratch = file && win_scratch_at(process);
    uint64_t before = 0u;
    if (scratch) {
        if (!win_scratch_prepare(process)) return -1;
        int64_t position = xx_io_tell(io);
        int64_t size = xx_io_total_size(io);
        if (position < 0 || size < 0) {
            win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
            return -1;
        }
        if (count > (uint64_t)(INT64_MAX - position)) {
            win_scratch_fail(process, XXEMUL_STATUS_LIMIT_REACHED);
            return -1;
        }
        int64_t end = position + (int64_t)count;
        if (end > size && !win_scratch_allow_growth(process, (uint64_t)(end - size), 0)) return -1;
        before = (uint64_t)size + 1u;
    }
    written = xx_io_write(io, bytes, count);
    /* Windows file devices write through WriteFile, so the data is visible
     * to every process at once. Waiting for the disk after each write costs
     * tens of milliseconds and Windows does not do it either; a guest that
     * needs it calls FlushFileBuffers. Elsewhere the stream has a buffer. */
#if defined(_WIN32)
    int flush = 0;
#else
    int flush = file;
#endif
    if (file && (written < 0 || (flush && !xx_io_file_flush(io)) ||
                 (scratch && (uint64_t)written < count))) {
        win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        return -1;
    }
    if (scratch && !win_scratch_record_change(process, host, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before)) {
        process->last_error = 112u;
        return -1;
    }
    if (!scratch && file && written > 0) win_change_notify(process, host, 0x18u);
    return written;
}

static int win_scratch_flush(xxemul_windows *process)
{
    size_t index;
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_handle *handle = &process->handles[index];
        if (handle->in_use && handle->kind == WIN_HANDLE_FILE && handle->io && handle->file_path[0] &&
            !xx_io_file_flush(handle->io)) return 0;
    }
    for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
        win_mapped_view *view = &process->mapping_views[index];
        if (view->active && !win_mapping_flush(process, view, view->address, 0u)) return 0;
    }
    for (index = 0u; index < WIN_MAX_CHILDREN; ++index)
        if (process->children[index].active && process->children[index].emulator &&
            !win_scratch_flush(process->children[index].emulator->windows)) return 0;
    return 1;
}

#if defined(_WIN32)
static void win_scratch_marker_append(wchar_t *text, size_t *used, const char *ascii)
{
    while (*ascii) text[(*used)++] = (wchar_t)(unsigned char)*ascii++;
}

/* The owner marker says what makes a scratch directory this one and not a
 * copy of it: the owner process and its start time (a PID alone is reused),
 * the final path, the volume serial and file identity of the directory, and
 * the machine. The text is rebuilt from the open directory and compared as a
 * whole, so nothing in it has to be parsed except the two owner fields.
 * Returns allocated UTF-16 text, or NULL if a fact cannot be read. */
static wchar_t *win_scratch_marker_text(HANDLE directory, unsigned long pid, uint64_t start, size_t *units)
{
    enum { PATH_UNITS = 32768, EXTRA_UNITS = 512 };
    BY_HANDLE_FILE_INFORMATION info;
    struct { ULONGLONG volume; uint8_t file[16]; } identity; /* FILE_ID_INFO */
    wchar_t machine[MAX_COMPUTERNAME_LENGTH + 1u];
    DWORD machine_units = (DWORD)(sizeof(machine) / sizeof(*machine));
    char line[160];
    size_t used = 0u;
    wchar_t *text = malloc((PATH_UNITS + EXTRA_UNITS) * sizeof(*text));
    if (!text) return NULL;
    (void)snprintf(line, sizeof(line), "xxemul Windows scratch v2\npid %lu\nstart %016llx\npath ", pid, (unsigned long long)start);
    win_scratch_marker_append(text, &used, line);
    DWORD length = GetFinalPathNameByHandleW(directory, text + used, PATH_UNITS, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length >= PATH_UNITS)
        length = GetFinalPathNameByHandleW(directory, text + used, PATH_UNITS, FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    if (!length || length >= PATH_UNITS || !GetFileInformationByHandle(directory, &info) || !GetComputerNameW(machine, &machine_units)) {
        free(text);
        return NULL;
    }
    used += length;
    /* The 128-bit identity exists on newer systems and filesystems only. */
    memset(&identity, 0, sizeof(identity));
    if (!GetFileInformationByHandleEx(directory, (FILE_INFO_BY_HANDLE_CLASS)18, &identity, sizeof(identity)))
        memset(&identity, 0, sizeof(identity));
    (void)snprintf(line, sizeof(line), "\nvolume %08lx\nfile %08lx%08lx ", (unsigned long)info.dwVolumeSerialNumber,
                   (unsigned long)info.nFileIndexHigh, (unsigned long)info.nFileIndexLow);
    win_scratch_marker_append(text, &used, line);
    for (size_t i = 0u; i < sizeof(identity.file); ++i) {
        (void)snprintf(line, sizeof(line), "%02x", identity.file[i]);
        win_scratch_marker_append(text, &used, line);
    }
    win_scratch_marker_append(text, &used, "\nmachine ");
    memcpy(text + used, machine, machine_units * sizeof(*machine));
    used += machine_units;
    text[used++] = L'\n';
    *units = used;
    return text;
}

static int win_scratch_process_start(HANDLE process, uint64_t *start)
{
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return 0;
    *start = (uint64_t)created.dwHighDateTime << 32u | created.dwLowDateTime;
    return 1;
}

static int win_scratch_write_marker(HANDLE directory)
{
    uint64_t start;
    size_t units;
    DWORD written = 0u;
    if (!win_scratch_process_start(GetCurrentProcess(), &start)) return 0;
    wchar_t *text = win_scratch_marker_text(directory, (unsigned long)GetCurrentProcessId(), start, &units);
    if (!text) return 0;
    HANDLE marker = win_scratch_open_at(directory, WIN_SCRATCH_MARKER, wcslen(WIN_SCRATCH_MARKER),
                                        FILE_WRITE_DATA | SYNCHRONIZE, FILE_SHARE_READ, 2u, 0x40u /* FILE_NON_DIRECTORY_FILE */);
    int ok = marker != INVALID_HANDLE_VALUE && WriteFile(marker, text, (DWORD)(units * sizeof(*text)), &written, NULL) &&
             written == units * sizeof(*text);
    if (marker != INVALID_HANDLE_VALUE && !CloseHandle(marker)) ok = 0;
    free(text);
    return ok;
}

/* True only when the open directory carries a marker written for exactly
 * this directory on this machine and its owner process is gone. A marker
 * that is missing, unreadable, from another machine or copied from another
 * place keeps the directory, and so does any doubt about the owner. */
static int win_scratch_abandoned(HANDLE directory, unsigned long name_pid)
{
    static const char head[] = "xxemul Windows scratch v2\npid ";
    BY_HANDLE_FILE_INFORMATION info;
    wchar_t *actual = NULL, *expected = NULL;
    size_t units = 0u, expected_units = 0u, at = sizeof(head) - 1u;
    unsigned long pid = 0u;
    uint64_t start = 0u, running;
    DWORD count = 0u;
    int abandoned = 0;
    HANDLE marker = win_scratch_open_at(directory, WIN_SCRATCH_MARKER, wcslen(WIN_SCRATCH_MARKER),
                                        FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ, 1u, 0x40u);
    if (marker == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileInformationByHandle(marker, &info) || info.nFileSizeHigh || info.nFileSizeLow > 80000u ||
        info.nFileSizeLow % sizeof(wchar_t) || info.nNumberOfLinks != 1u ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_DIRECTORY)) ||
        !(actual = malloc(info.nFileSizeLow + sizeof(wchar_t))) ||
        !ReadFile(marker, actual, info.nFileSizeLow, &count, NULL) || count != info.nFileSizeLow) goto done;
    units = count / sizeof(wchar_t);
    actual[units] = 0;
    if (units < at + 8u) goto done;
    for (size_t i = 0u; i < at; ++i) if (actual[i] != (wchar_t)head[i]) goto done;
    /* Canonical decimal only: the same PID must not be spelled two ways. */
    if (actual[at] < L'1' || actual[at] > L'9') goto done;
    for (; actual[at] >= L'0' && actual[at] <= L'9'; ++at) {
        if (pid > (ULONG_MAX - 9u) / 10u) goto done;
        pid = pid * 10u + (unsigned long)(actual[at] - L'0');
    }
    if (wcsncmp(actual + at, L"\nstart ", 7u)) goto done;
    at += 7u;
    for (unsigned digit = 0u; digit < 16u; ++digit, ++at) {
        wchar_t c = actual[at];
        if (c >= L'0' && c <= L'9') start = start << 4u | (uint64_t)(c - L'0');
        else if (c >= L'a' && c <= L'f') start = start << 4u | (uint64_t)(c - L'a' + 10);
        else goto done;
    }
    /* Windows process identifiers are multiples of four and OpenProcess
     * ignores the low bits; another spelling of a live owner is no owner. */
    if (pid != name_pid || (pid & 3u)) goto done;
    expected = win_scratch_marker_text(directory, pid, start, &expected_units);
    if (!expected || expected_units != units || memcmp(expected, actual, units * sizeof(*actual))) goto done;
    {
        HANDLE owner = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, (DWORD)pid);
        if (!owner) abandoned = GetLastError() == ERROR_INVALID_PARAMETER; /* no such process */
        else {
            if (WaitForSingleObject(owner, 0u) == WAIT_OBJECT_0) abandoned = 1;
            /* A running process under the PID that started at another time
             * is a later process: the owner is dead. */
            else if (win_scratch_process_start(owner, &running)) abandoned = running != start;
            CloseHandle(owner);
        }
    }
done:
    free(expected);
    free(actual);
    CloseHandle(marker);
    return abandoned;
}

/* Create .xxemul-scratch-<pid>-<n> below parent and return it open. The
 * handle comes from the creating call and does not share deletion, so until
 * it is closed nobody can put something else in the directory's place. A
 * marked directory is reclaimed by a later run if this process dies. */
static HANDLE win_scratch_create_directory(const char *parent, char *path, size_t capacity, int marked)
{
    for (unsigned attempt = 0u; attempt < 128u; ++attempt) {
        char name[96];
        wchar_t buffer[MAX_PATH];
        (void)snprintf(name, sizeof(name), ".xxemul-scratch-%lu-%u", (unsigned long)GetCurrentProcessId(), attempt);
        if (!win_scratch_join(path, capacity, parent, name)) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return INVALID_HANDLE_VALUE;
        }
        wchar_t *wide = win_scratch_nt_path(path, buffer, MAX_PATH);
        if (!wide) return INVALID_HANDLE_VALUE;
        HANDLE directory = win_scratch_open_at(NULL, wide, wcslen(wide), WIN_SCRATCH_TREE_ACCESS, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                               2u, 0x1u /* FILE_DIRECTORY_FILE */);
        win_host_native_free(wide, buffer);
        if (directory != INVALID_HANDLE_VALUE) {
            if (!marked || win_scratch_write_marker(directory)) return directory;
            DWORD error = GetLastError();
            (void)win_scratch_remove_handle(directory, NULL);
            CloseHandle(directory);
            SetLastError(error);
            return INVALID_HANDLE_VALUE;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS) return INVALID_HANDLE_VALUE;
    }
    return INVALID_HANDLE_VALUE;
}

/* Short-lived stage directories inside the private tree need no marker: the
 * tree's own removal covers them. */
static int win_scratch_make_directory(const char *parent, char *path, size_t capacity)
{
    HANDLE directory = win_scratch_create_directory(parent, path, capacity, 0);
    return directory != INVALID_HANDLE_VALUE && CloseHandle(directory);
}

static int win_scratch_remove_tree(const char *path)
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE directory = win_host_create_file(path, WIN_SCRATCH_TREE_ACCESS, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING,
                                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    if (directory == INVALID_HANDLE_VALUE) return win_host_missing(GetLastError());
    /* Only a real directory is taken apart. Anything else under this name
     * was not put there by the journal. */
    int ok = GetFileInformationByHandle(directory, &info) &&
             (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY &&
             win_scratch_remove_handle(directory, NULL);
    CloseHandle(directory);
    return ok;
}

/* Give an open directory its final path on the same volume. The request
 * fails if the name exists. */
static int win_scratch_rename_handle(HANDLE directory, const char *destination)
{
    wchar_t buffer[MAX_PATH];
    /* Windows resolves a relative name here against the current directory
     * of the process, so the request carries the whole path. */
    wchar_t *wide = win_host_native(destination, buffer, MAX_PATH);
    if (wide) wide = win_host_extend_path(wide, buffer, MAX_PATH);
    if (!wide) { SetLastError(ERROR_INVALID_NAME); return 0; }
    size_t bytes = wcslen(wide) * sizeof(wchar_t);
    FILE_RENAME_INFO *request = calloc(1u, sizeof(*request) + bytes);
    if (!request) { win_host_native_free(wide, buffer); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return 0; }
    request->FileNameLength = (DWORD)bytes;
    memcpy(request->FileName, wide, bytes);
    win_host_native_free(wide, buffer);
    int ok = SetFileInformationByHandle(directory, FileRenameInfo, request, (DWORD)(sizeof(*request) + bytes)) != 0;
    DWORD error = GetLastError();
    free(request);
    SetLastError(error);
    return ok;
}

/* Reclaim the scratch and commit-stage directories that dead processes left
 * in a directory. The handle that the checks were made on is the handle the
 * removal works from; a live owner's directory cannot even be opened this
 * way, because the owner holds it without sharing deletion. */
static void win_scratch_reap(const char *parent)
{
    char pattern[WIN_HOST_PATH_CAPACITY];
    WIN32_FIND_DATAW found;
    if (!win_scratch_join(pattern, sizeof(pattern), parent, ".xxemul-scratch-*")) return;
    HANDLE search = win_host_find_first(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        char name[96], directory[WIN_HOST_PATH_CAPACITY], canonical[96];
        char *separator, *end;
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !win_host_wide_utf8(found.cFileName, name, sizeof(name)) || strncmp(name, ".xxemul-scratch-", 16u)) continue;
        errno = 0;
        unsigned long pid = strtoul(name + 16u, &separator, 10);
        if (!pid || errno || *separator != '-') continue;
        unsigned long attempt = strtoul(separator + 1u, &end, 10);
        if (*end || attempt >= 128u ||
            snprintf(canonical, sizeof(canonical), ".xxemul-scratch-%lu-%lu", pid, attempt) < 0 || strcmp(name, canonical) ||
            !win_scratch_join(directory, sizeof(directory), parent, name)) continue;
        BY_HANDLE_FILE_INFORMATION info;
        HANDLE root = win_host_create_file(directory, WIN_SCRATCH_TREE_ACCESS, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING,
                                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
        if (root == INVALID_HANDLE_VALUE) continue;
        if (GetFileInformationByHandle(root, &info) &&
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY &&
            win_scratch_abandoned(root, pid))
            (void)win_scratch_remove_handle(root, WIN_SCRATCH_MARKER);
        CloseHandle(root);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

/* The public journal API accepts UTF-8 only. Other Windows host-path callers
 * still accept legacy ANSI on input. */
static int win_scratch_absolute(const char *source, char *path, size_t capacity)
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source, -1, NULL, 0) &&
           win_host_full_path(source, path, capacity);
}

/* The local path of an open directory. A share of this computer, a
 * substituted drive and a short name are other spellings of one directory,
 * so ask the volume of "beside" for the directory with the same file id. */
static wchar_t *win_scratch_final_path(HANDLE directory, HANDLE beside)
{
    BY_HANDLE_FILE_INFORMATION info, beside_info;
    HANDLE local = INVALID_HANDLE_VALUE;
    wchar_t *path = NULL;
    if (beside && GetFileInformationByHandle(directory, &info) && GetFileInformationByHandle(beside, &beside_info) &&
        info.dwVolumeSerialNumber == beside_info.dwVolumeSerialNumber) {
        FILE_ID_DESCRIPTOR id;
        memset(&id, 0, sizeof(id));
        id.dwSize = sizeof(id);
        id.Type = FileIdType;
        id.FileId.LowPart = info.nFileIndexLow;
        id.FileId.HighPart = (LONG)info.nFileIndexHigh;
        local = OpenFileById(beside, &id, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                             FILE_FLAG_BACKUP_SEMANTICS);
    }
    HANDLE target = local != INVALID_HANDLE_VALUE ? local : directory;
    DWORD length = GetFinalPathNameByHandleW(target, NULL, 0u, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length && (path = malloc(((size_t)length + 1u) * sizeof(*path))) != NULL) {
        DWORD used = GetFinalPathNameByHandleW(target, path, length + 1u, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (!used || used > length) { free(path); path = NULL; }
    }
    if (local != INVALID_HANDLE_VALUE) CloseHandle(local);
    return path;
}

/* 1: path is root or below it, 0: it is not, -1: cannot tell. */
static int win_scratch_really_inside(const char *path, const char *root)
{
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE path_handle = win_host_create_file(path, FILE_READ_ATTRIBUTES, share, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS);
    HANDLE root_handle = win_host_create_file(root, FILE_READ_ATTRIBUTES, share, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS);
    wchar_t *path_name = NULL, *root_name = NULL;
    int inside = -1;
    if (path_handle != INVALID_HANDLE_VALUE && root_handle != INVALID_HANDLE_VALUE) {
        path_name = win_scratch_final_path(path_handle, root_handle);
        root_name = win_scratch_final_path(root_handle, root_handle);
    }
    if (path_name && root_name) {
        size_t length = wcslen(root_name);
        while (length && root_name[length - 1u] == L'\\') --length;
        inside = wcslen(path_name) >= length && (!path_name[length] || path_name[length] == L'\\') &&
                 CompareStringOrdinal(path_name, (int)length, root_name, (int)length, TRUE) == CSTR_EQUAL;
    }
    free(path_name);
    free(root_name);
    if (path_handle != INVALID_HANDLE_VALUE) CloseHandle(path_handle);
    if (root_handle != INVALID_HANDLE_VALUE) CloseHandle(root_handle);
    return inside;
}

static int win_scratch_external_parent(win_scratch *journal, const char *parent)
{
    char canonical[WIN_HOST_PATH_CAPACITY], root[WIN_HOST_PATH_CAPACITY];
    if (!win_host_no_reparse(parent, 0) || !win_host_long_name(parent, canonical, sizeof(canonical))) return 0;
    if (win_scratch_inside(canonical, journal->root)) return 0;
    for (size_t i = 0u; i < 26u; ++i) if (journal->root_used[i]) {
        if (!win_host_long_name(journal->original_roots[i], root, sizeof(root)) || win_scratch_inside(canonical, root)) return 0;
        if (win_scratch_really_inside(canonical, root)) return 0;
    }
    return 1;
}
#endif

/* The attached registry file can follow the guest into the snapshot only
 * when it is inside a mounted root. */
static int win_scratch_registry_allowed(xxemul_windows *process, const win_scratch *journal)
{
    char path[WIN_HOST_PATH_CAPACITY];
    if (!process->registry_file) return 1;
    if (!process->registry_file->host_path || !win_scratch_output_path(process->registry_file->host_path, path, sizeof(path))) return 0;
    for (size_t i = 0u; i < 26u; ++i)
        if (journal->root_used[i] && win_scratch_inside(path, journal->original_roots[i])) return 1;
    return 0;
}

/* Attach the file again; the registry itself stays as it is in memory. */
static xxemul_status win_scratch_registry_reopen(xxemul_windows *process, const char *path, int scratch)
{
    if (!path) return XXEMUL_STATUS_OK;
    win_registry *loaded = (win_registry *)calloc(1u, sizeof(*loaded));
    if (!loaded) return XXEMUL_STATUS_OUT_OF_MEMORY;
    loaded->key_count = WIN_REG_ROOTS;
    xxemul_status status = win_registry_file_open(path, loaded, &process->registry_file, scratch);
    for (size_t i = 0u; i < loaded->value_count; ++i) free(loaded->values[i].data);
    free(loaded);
    return status;
}

xxemul_status xxemul_windows_scratch_process_enable(xxemul_windows *process, const xxemul_windows_scratch_config *config)
{
    win_scratch *journal;
    char parent[WIN_HOST_PATH_CAPACITY], temporary[WIN_HOST_PATH_CAPACITY];
    size_t index;
    if (!process || !config || process->scratch ||
        (process->process_tree && process->process_tree->root != process)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    /* Existing host-backed handles would bypass the new path mapping. */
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
    if (!win_scratch_registry_allowed(process, journal)) { free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    win_scratch_reap(parent);
    HANDLE root = win_scratch_create_directory(parent, temporary, sizeof(temporary), 1);
    if (root == INVALID_HANDLE_VALUE) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
    journal->root_handle = root;
#else
    if ((config->parent_directory && !win_scratch_no_symlink(config->parent_directory, 0)) ||
        !win_host_full_path(config->parent_directory ? config->parent_directory : "/tmp", parent, sizeof(parent))) {
        free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index] && win_scratch_inside(parent, journal->original_roots[index])) {
        free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (!win_scratch_registry_allowed(process, journal)) { free(journal); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    if (!win_scratch_join(temporary, sizeof(temporary), parent, ".xxemul-scratch-XXXXXX") || !mkdtemp(temporary)) { free(journal); return XXEMUL_STATUS_IO_ERROR; }
#endif
    /* Both buffers have the same size, so the copy cannot be cut short. */
    (void)win_copy(journal->root, sizeof(journal->root), temporary);
    win_scratch_usage usage = {0};
    /* The registry is in memory. Release its host file and the lock beside
     * it, which are in the tree to copy. */
    char *registry_path = process->registry_file ? process->registry_file->host_path : NULL;
    if (registry_path) {
        process->registry_file->host_path = NULL;
        win_registry_file_close(process->registry_file);
        process->registry_file = NULL;
    }
    for (index = 0u; index < 26u; ++index) if (journal->root_used[index]) {
        char drive[2] = {(char)('A' + index), 0};
        char destination[WIN_HOST_PATH_CAPACITY];
        if (!win_scratch_join(destination, sizeof(destination), journal->root, drive) || !win_scratch_copy_tree(journal, journal->original_roots[index], destination, &usage)) {
            xxemul_status status = journal->failed ? journal->failure : XXEMUL_STATUS_IO_ERROR;
            win_scratch_free(journal, 1);
            win_scratch_registry_reopen(process, registry_path, 0);
            free(registry_path);
            return status;
        }
    }
    journal->bytes = usage.bytes;
    journal->files = usage.files;
    process->scratch = journal;
    if (registry_path) {
        char redirected[WIN_HOST_PATH_CAPACITY];
        xxemul_status status = win_scratch_host_path(process, registry_path, redirected, sizeof(redirected)) ?
            XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
#if !defined(_WIN32)
        /* The emulator's own lock file stays on the host and is not a guest file. */
        char lock[WIN_HOST_PATH_CAPACITY];
        struct stat info;
        if (status == XXEMUL_STATUS_OK && snprintf(lock, sizeof(lock), "%s.lock", redirected) < (int)sizeof(lock) &&
            !lstat(lock, &info) && S_ISREG(info.st_mode) && !info.st_size && !unlink(lock)) --journal->files;
#endif
        if (status == XXEMUL_STATUS_OK) status = win_scratch_registry_reopen(process, redirected, 1);
        if (status != XXEMUL_STATUS_OK) {
            process->scratch = NULL;
            win_scratch_free(journal, 1);
            win_scratch_registry_reopen(process, registry_path, 0);
            free(registry_path);
            return status;
        }
        free(registry_path);
    }
    return XXEMUL_STATUS_OK;
}

/* Where the file that an entry describes is now, or 0 if that is not
 * certain. A file has an entry at its own path for everything done to it,
 * except when a directory above it is renamed: follow those renames, and
 * give up if the journal knows anything newer at a place the file came to. */
static int win_scratch_entry_location(const win_scratch *journal, size_t index, const size_t *moves, size_t move_count,
                                      char *location, size_t capacity)
{
    if (!win_copy(location, capacity, journal->entries[index].path)) return 0;
    for (size_t m = 0u; m < move_count; ++m) {
        const win_scratch_entry *move = &journal->entries[moves[m]];
        char moved[WIN_HOST_PATH_CAPACITY];
        const char *rest;
        if (moves[m] <= index || !move->related_path) continue;
        rest = win_scratch_suffix(move->related_path, location);
        if (!rest || !*rest) continue;
        if (!win_scratch_join(moved, sizeof(moved), move->path, rest) || !win_copy(location, capacity, moved)) return 0;
        uint64_t hash = win_scratch_path_hash(location);
        size_t slot = (size_t)hash & (journal->path_capacity - 1u);
        while (journal->paths[slot]) {
            const win_scratch_entry *key = &journal->entries[journal->paths[slot] - 1u];
            if (key->hash == hash && win_scratch_same_path(key->path, location)) {
                if (key->latest > moves[m]) return 0;
                break;
            }
            slot = (slot + 1u) & (journal->path_capacity - 1u);
        }
    }
    return 1;
}

xxemul_status xxemul_windows_scratch_process_visit(xxemul_windows *process, xxemul_windows_scratch_visitor visitor, void *user)
{
    win_scratch *journal = process ? win_scratch_at(process) : NULL;
    size_t index, move_count = 0u, *moves = NULL;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!journal || !visitor) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (index = 0u; index < journal->entry_count; ++index)
        if (journal->entries[index].view.operation == XXEMUL_WINDOWS_SCRATCH_RENAME && journal->entries[index].new_kind == 2u) ++move_count;
    if (move_count) {
        moves = malloc(move_count * sizeof(*moves));
        if (!moves) return XXEMUL_STATUS_OUT_OF_MEMORY;
        move_count = 0u;
        for (index = 0u; index < journal->entry_count; ++index)
            if (journal->entries[index].view.operation == XXEMUL_WINDOWS_SCRATCH_RENAME && journal->entries[index].new_kind == 2u)
                moves[move_count++] = index;
    }
    for (index = 0u; index < journal->entry_count; ++index) {
        win_scratch_entry *entry = &journal->entries[index];
        win_scratch_entry *first = &journal->entries[entry->first];
        xxemul_windows_scratch_entry view = entry->view;
        char path[WIN_HOST_PATH_CAPACITY];
        uint64_t size;
        uint32_t metadata;
        uint8_t exists, kind;
        if (first->original_kind == 1u && !first->original_digest_ready) {
            if (!win_scratch_join(path, sizeof(path), journal->original_roots[first->path[0] - 'A'], first->path + 3u) ||
                !win_scratch_info(path, first->view.original_sha256, &size, &metadata, &exists, &kind)) {
                status = XXEMUL_STATUS_IO_ERROR;
                break;
            }
            first->original_digest_ready = 1u;
        }
        memcpy(view.original_sha256, first->view.original_sha256, sizeof(view.original_sha256));
        /* The digest is the one of this entry's file, read where the file is
         * now. Another file may have taken the entry's path since. */
        char location[WIN_HOST_PATH_CAPACITY];
        if (first->latest == index && entry->new_kind == 1u &&
            win_scratch_entry_location(journal, index, moves, move_count, location, sizeof(location))) {
            char folder[WIN_HOST_PATH_CAPACITY], drive[2] = {location[0], 0};
            const char *root = journal->committed ? journal->published : journal->root;
            if (!win_scratch_join(folder, sizeof(folder), root, drive) ||
                !win_scratch_join(path, sizeof(path), folder, location + 3u) ||
                !win_scratch_info_at(journal, path, view.new_sha256, &size, &metadata, &exists, &kind)) {
                status = XXEMUL_STATUS_IO_ERROR;
                break;
            }
            if (size != view.new_size) memset(view.new_sha256, 0, sizeof(view.new_sha256));
        }
        if (visitor(user, &view)) break;
    }
    free(moves);
    return status;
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
        /* The answers of CopyFile: a directory is never replaced, and a
         * read-only or hidden file is not overwritten. */
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) return ERROR_ACCESS_DENIED;
        if (exclusive) return ERROR_FILE_EXISTS;
        if (attributes & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) return ERROR_ACCESS_DENIED;
    }
    if (win_scratch_same_path(from, to)) return ERROR_SHARING_VIOLATION;
    win_host_stat_info info;
    if (win_host_stat(from, &info) == 0 && info.st_size >= 0 &&
        !win_scratch_file_size_allowed(process, to, (uint64_t)info.st_size)) return ERROR_DISK_FULL;
    char directory[WIN_HOST_PATH_CAPACITY], stage[WIN_HOST_PATH_CAPACITY];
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
    char absolute[WIN_HOST_PATH_CAPACITY];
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

typedef struct win_scratch_listing {
    xxemul_windows *process;
    win_scratch *journal;
    xxemul_windows_scratch_file_visitor visitor;
    void *user;
    int stopped;
} win_scratch_listing;

static int win_scratch_list_file(win_scratch_listing *list, const char *host)
{
    char original[WIN_HOST_PATH_CAPACITY], guest[WIN_HOST_PATH_CAPACITY];
    xxemul_windows_scratch_file file;
    uint8_t exists, kind;
    memset(&file, 0, sizeof(file));
    if (!win_scratch_names(list->process, host, original, sizeof(original), guest, sizeof(guest)) ||
        !win_scratch_info_at(list->journal, host, file.sha256, &file.size, &file.metadata, &exists, &kind) || kind != 1u) return 0;
    file.path = guest;
    if (list->visitor(list->user, &file)) list->stopped = 1;
    return 1;
}

/* One path buffer for all levels, as in win_scratch_copy_tree. */
static int win_scratch_list_tree(win_scratch_listing *list, char *path)
{
    size_t used = strlen(path);
    int ok = 1;
#if defined(_WIN32)
    WIN32_FIND_DATAW found;
    if (used + 3u > WIN_HOST_PATH_CAPACITY || !win_scratch_no_reparse(list->journal, path, 0)) return 0;
    memcpy(path + used, "/*", 3u);
    HANDLE search = win_host_find_first(path, &found);
    path[used] = 0;
    if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        char name[1040];
        if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
        size_t length = win_host_wide_utf8(found.cFileName, name, sizeof(name)) ? strlen(name) : 0u;
        if (!length || used + length + 2u > WIN_HOST_PATH_CAPACITY || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            ok = 0;
            break;
        }
        path[used] = '/';
        memcpy(path + used + 1u, name, length + 1u);
        ok = found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? win_scratch_list_tree(list, path) : win_scratch_list_file(list, path);
        path[used] = 0;
        SetLastError(ERROR_NO_MORE_FILES);
    } while (ok && !list->stopped && FindNextFileW(search, &found));
    if (ok && !list->stopped && GetLastError() != ERROR_NO_MORE_FILES) ok = 0;
    FindClose(search);
#else
    DIR *directory = opendir(path);
    struct dirent *entry;
    if (!directory) return 0;
    while (ok && !list->stopped && (errno = 0, entry = readdir(directory)) != NULL) {
        struct stat info;
        size_t length = strlen(entry->d_name);
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (used + length + 2u > WIN_HOST_PATH_CAPACITY) { ok = 0; break; }
        path[used] = '/';
        memcpy(path + used + 1u, entry->d_name, length + 1u);
        ok = !win_scratch_stat(path, &info) && (S_ISDIR(info.st_mode) ? win_scratch_list_tree(list, path) : win_scratch_list_file(list, path));
        path[used] = 0;
    }
    if (ok && !list->stopped && errno) ok = 0;
    closedir(directory);
#endif
    return ok;
}

xxemul_status xxemul_windows_scratch_process_list(xxemul_windows *process, const char *guest_directory,
                                                 xxemul_windows_scratch_file_visitor visitor, void *user)
{
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    win_scratch *journal = win_scratch_at(process);
    char host[WIN_HOST_PATH_CAPACITY];
    uint64_t size;
    uint32_t metadata;
    uint8_t exists, kind;
    if (!journal || journal->committed) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (journal->failed) return journal->failure;
    if (!win_scratch_flush(owner)) {
        win_scratch_fail(owner, XXEMUL_STATUS_IO_ERROR);
        return journal->failure;
    }
    if (!win_guest_path(owner, guest_directory, host, sizeof(host))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_scratch_info_at(journal, host, NULL, &size, &metadata, &exists, &kind)) return XXEMUL_STATUS_IO_ERROR;
    if (!exists) return XXEMUL_STATUS_OK;
    if (kind != 2u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_scratch_listing list = {owner, journal, visitor, user, 0};
    return win_scratch_list_tree(&list, host) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_IO_ERROR;
}

xxemul_status xxemul_windows_scratch_process_validate_host_path(xxemul_windows *process, const char *path)
{
    win_scratch *journal = win_scratch_at(process);
    char output[WIN_HOST_PATH_CAPACITY];
    win_host_stat_info info;
    if (!journal || !path || !*path || !win_scratch_output_path(path, output, sizeof(output))) return XXEMUL_STATUS_INVALID_ARGUMENT;
#if defined(_WIN32)
    char parent[WIN_HOST_PATH_CAPACITY];
    if (!win_host_no_reparse(output, 1) || !win_copy(parent, sizeof(parent), output)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    char *leaf = strrchr(parent, '/');
    if (!leaf || !leaf[1]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    leaf[leaf == parent + 2u && parent[1] == ':' ? 1u : 0u] = 0;
    if (!win_scratch_external_parent(journal, parent)) return XXEMUL_STATUS_INVALID_ARGUMENT;
#else
    for (size_t index = 0u; index < 26u; ++index)
        if (journal->root_used[index] && win_scratch_inside(output, journal->original_roots[index])) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_scratch_inside(output, journal->root)) return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
    if (!win_host_stat(output, &info)) return XXEMUL_STATUS_LIMIT_REACHED;
    return errno == ENOENT || errno == ENOTDIR ? XXEMUL_STATUS_OK : XXEMUL_STATUS_IO_ERROR;
}

xxemul_status xxemul_windows_scratch_process_require_fresh(xxemul_windows *process, const char *guest_directory)
{
    win_scratch *journal = win_scratch_at(process);
    char original[WIN_HOST_PATH_CAPACITY];
    win_host_stat_info info;
    if (!journal || !guest_directory || !win_guest_path_original(process, guest_directory, original, sizeof(original)))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_host_stat(original, &info)) return XXEMUL_STATUS_LIMIT_REACHED;
    return errno == ENOENT || errno == ENOTDIR ? XXEMUL_STATUS_OK : XXEMUL_STATUS_IO_ERROR;
}

xxemul_status xxemul_windows_scratch_process_commit(xxemul_windows *process, const char *destination)
{
    xxemul_windows *owner = process ? (process->process_tree ? process->process_tree->root : process) : NULL;
    win_scratch *journal = owner ? owner->scratch : NULL;
    char output[WIN_HOST_PATH_CAPACITY];
    if (!journal || !destination || !*destination || journal->committed) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_scratch_output_path(destination, output, sizeof(output))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    destination = output;
    if (journal->failed) return journal->failure;
    if (!win_scratch_flush(owner)) {
        win_scratch_fail(owner, XXEMUL_STATUS_IO_ERROR);
        return journal->failure;
    }
#if defined(_WIN32)
    char parent[WIN_HOST_PATH_CAPACITY], stage[WIN_HOST_PATH_CAPACITY];
    if (!win_copy(parent, sizeof(parent), destination) || !win_host_no_reparse(destination, 1)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    char *leaf = strrchr(parent, '/');
    if (!leaf || !leaf[1]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    leaf[leaf == parent + 2u && parent[1] == ':' ? 1u : 0u] = 0;
    if (!win_scratch_external_parent(journal, parent)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_host_get_attributes(destination) != INVALID_FILE_ATTRIBUTES) return XXEMUL_STATUS_ALREADY_EXISTS;
    if (GetLastError() != ERROR_FILE_NOT_FOUND) return XXEMUL_STATUS_IO_ERROR;

    /* Stage beside the destination so even cross-volume commits publish by
     * an exclusive rename. No failure can expose an incomplete snapshot. */
    /* A commit that died earlier left its marked stage here. */
    win_scratch_reap(parent);
    HANDLE stage_handle = win_scratch_create_directory(parent, stage, sizeof(stage), 1);
    if (stage_handle == INVALID_HANDLE_VALUE) return XXEMUL_STATUS_IO_ERROR;
#else
    for (size_t i = 0u; i < 26u; ++i)
        if (journal->root_used[i] && win_scratch_inside(destination, journal->original_roots[i]))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_scratch_inside(destination, journal->root)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    struct stat info;
    if (!win_scratch_stat(destination, &info)) return XXEMUL_STATUS_ALREADY_EXISTS;
    if (errno != ENOENT) return XXEMUL_STATUS_IO_ERROR;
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
    win_scratch_usage usage = {0};
    for (index = 0u; index < 26u && ok; ++index) if (journal->root_used[index]) {
        char source[WIN_HOST_PATH_CAPACITY], target[WIN_HOST_PATH_CAPACITY], drive[2] = {(char)('A' + index), 0};
        if (!win_scratch_join(source, sizeof(source), journal->root, drive) ||
            !win_scratch_join(target, sizeof(target), stage, drive) ||
            !win_scratch_copy_tree(journal, source, target, &usage)) ok = 0;
    }
    int publish = ok;
#if defined(_WIN32)
    /* The stage is published through its handle, which has pinned it since
     * it was made. Its marker goes first; the output must not contain it. */
    int unmarked = 0;
    if (ok) ok = (unmarked = win_scratch_delete_at(stage_handle, WIN_SCRATCH_MARKER)) && win_scratch_rename_handle(stage_handle, destination);
#elif defined(__linux__) && defined(SYS_renameat2)
    if (ok) ok = syscall(SYS_renameat2, AT_FDCWD, stage, AT_FDCWD, destination, 1u) == 0;
#elif defined(__APPLE__)
    if (ok) ok = renameatx_np(AT_FDCWD, stage, AT_FDCWD, destination, RENAME_EXCL) == 0;
#endif
    if (!ok) {
#if defined(_WIN32)
        DWORD error = GetLastError();
        int exists = error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS;
        /* If the stage cannot be removed now, a later commit must know it. */
        if (unmarked) (void)win_scratch_write_marker(stage_handle);
        (void)win_scratch_remove_handle(stage_handle, WIN_SCRATCH_MARKER);
        CloseHandle(stage_handle);
#else
        int exists = errno == EEXIST || errno == ENOTEMPTY;
        (void)win_scratch_remove_tree(stage);
#endif
        if (publish && exists && xxemul_host_path_kind(destination)) return XXEMUL_STATUS_ALREADY_EXISTS;
        return journal->failed ? journal->failure : XXEMUL_STATUS_IO_ERROR;
    }
#if defined(_WIN32)
    CloseHandle(stage_handle);
#endif
    (void)win_scratch_remove_root(journal);
    (void)win_copy(journal->published, sizeof(journal->published), destination);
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
    if (!win_scratch_remove_root(journal)) return XXEMUL_STATUS_IO_ERROR;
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
