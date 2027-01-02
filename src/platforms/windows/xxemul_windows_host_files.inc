/* Keep native strings at the OS boundary. The ordinary Win32 rules still
 * apply to guest paths, so do not add an extended-path prefix here. */
enum { WIN_DEVICE_NUL = 1, WIN_DEVICE_CON, WIN_DEVICE_CONIN, WIN_DEVICE_CONOUT, WIN_DEVICE_PRN, WIN_DEVICE_AUX,
       WIN_DEVICE_COM, WIN_DEVICE_LPT, WIN_DEVICE_MISSING };

/* The DOS device that a whole name spells, or 0. A trailing colon, dots and
 * spaces do not count: "NUL:", "nul." and "con " are devices, "NUL.txt" and
 * "nulx" are not. number receives the port of COMn and LPTn. */
static unsigned win_host_device_name(const char *text, size_t length, unsigned *number)
{
    static const char *const devices[] = {"NUL", "CON", "CONIN$", "CONOUT$", "PRN", "AUX"};
    char name[8];
    unsigned port = 0u;
    while (length && (text[length - 1u] == ':' || text[length - 1u] == '.' || text[length - 1u] == ' ')) --length;
    if (!length || length >= sizeof(name)) return 0u;
    memcpy(name, text, length);
    name[length] = 0;
    for (size_t i = 0u; i < sizeof(devices) / sizeof(*devices); ++i)
        if (win_equal(name, devices[i])) return (unsigned)i + 1u;
    if (length == 4u && name[3] >= '1' && name[3] <= '9') port = (unsigned)(name[3] - '0');
    /* Win32 recognizes these three superscripts as device-number digits. */
    else if (length == 5u && (uint8_t)name[3] == 0xc2u)
        port = (uint8_t)name[4] == 0xb9u ? 1u : (uint8_t)name[4] == 0xb2u ? 2u : (uint8_t)name[4] == 0xb3u ? 3u : 0u;
    if (!port) return 0u;
    name[3] = 0;
    if (number) *number = port;
    return win_equal(name, "COM") ? WIN_DEVICE_COM : win_equal(name, "LPT") ? WIN_DEVICE_LPT : 0u;
}

#if defined(_WIN32)
/* The rule of Windows 10 and older: a component is a device if the part
 * before its first dot is a device name, in any directory. Windows 11 opens
 * NUL.txt, sub\aux and com1.txt as ordinary files. */
static int win_host_device_component(const char *text, size_t length)
{
    const char *dot = memchr(text, '.', length);
    if (dot) length = (size_t)(dot - text);
    return length && text[length - 1u] != ':' && win_host_device_name(text, length, NULL);
}

typedef struct _stat64 win_host_stat_info;

static int win_host_wide_utf8(const wchar_t *wide, char *path, size_t capacity)
{
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, NULL, 0, NULL, NULL);
    return bytes > 0 && (size_t)bytes <= capacity &&
           WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, path, bytes, NULL, NULL) == bytes;
}

static wchar_t *win_host_native(const char *path, wchar_t *buffer, size_t capacity)
{
    wchar_t *wide = xxemul_host_native_path(path, buffer, capacity);
    if (!wide) SetLastError(errno == ENOMEM ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_NAME);
    return wide;
}

static void win_host_native_free(wchar_t *path, wchar_t *buffer)
{
    if (path && path != buffer) {
        DWORD error = GetLastError();
        int saved = errno;
        free(path);
        errno = saved;
        SetLastError(error);
    }
}

/* Extended paths are only needed at the host boundary. Canonicalize first
 * because the extended namespace does not interpret forward slashes or dots. */
static wchar_t *win_host_extend_path(wchar_t *wide, wchar_t *buffer, size_t capacity)
{
    wchar_t full[4096];
    for (wchar_t *p = wide; *p; ++p) if (*p == L'/') *p = L'\\';
    if (!wcsncmp(wide, L"\\\\?\\", 4u) || !wcsncmp(wide, L"\\\\.\\", 4u)) return wide;
    DWORD length = GetFullPathNameW(wide, (DWORD)(sizeof(full) / sizeof(*full)), full, NULL);
    win_host_native_free(wide, buffer);
    if (!length || length >= sizeof(full) / sizeof(*full)) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return NULL;
    }
    int unc = full[0] == L'\\' && full[1] == L'\\';
    size_t skip = unc ? 2u : 0u, prefix = unc ? 8u : 4u;
    size_t count = prefix + length - skip + 1u;
    wide = count <= capacity ? buffer : malloc(count * sizeof(*wide));
    if (!wide) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }
    memcpy(wide, unc ? L"\\\\?\\UNC\\" : L"\\\\?\\", prefix * sizeof(*wide));
    memcpy(wide + prefix, full + skip, (length - skip + 1u) * sizeof(*wide));
    return wide;
}

static wchar_t *win_host_native_long(const char *path, wchar_t *buffer, size_t capacity)
{
    wchar_t *wide = win_host_native(path, buffer, capacity);
    return wide && wcslen(wide) >= MAX_PATH - 12u ? win_host_extend_path(wide, buffer, capacity) : wide;
}

static DWORD win_host_get_attributes(const char *path)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    DWORD attributes = wide ? GetFileAttributesW(wide) : INVALID_FILE_ATTRIBUTES;
    win_host_native_free(wide, buffer);
    return attributes;
}

static BOOL win_host_get_file_data(const char *path, WIN32_FILE_ATTRIBUTE_DATA *data)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    BOOL result = wide && GetFileAttributesExW(wide, GetFileExInfoStandard, data);
    win_host_native_free(wide, buffer);
    return result;
}

static BOOL win_host_set_attributes(const char *path, DWORD attributes)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    BOOL result = wide && SetFileAttributesW(wide, attributes);
    win_host_native_free(wide, buffer);
    return result;
}

static BOOL win_host_change_directory(const char *path, int removing)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    BOOL result = wide && (removing ? RemoveDirectoryW(wide) : CreateDirectoryW(wide, NULL));
    win_host_native_free(wide, buffer);
    return result;
}

static BOOL win_host_delete_entry(const char *path)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    BOOL result = wide && DeleteFileW(wide);
    win_host_native_free(wide, buffer);
    return result;
}

static HANDLE win_host_find_first(const char *pattern, WIN32_FIND_DATAW *entry)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(pattern, buffer, MAX_PATH);
    HANDLE result = wide ? FindFirstFileW(wide, entry) : INVALID_HANDLE_VALUE;
    win_host_native_free(wide, buffer);
    return result;
}

static int win_host_temp_path(char *path, size_t capacity)
{
    wchar_t wide[2048];
    DWORD count = GetTempPathW((DWORD)(sizeof(wide) / sizeof(*wide)), wide);
    return count && count < sizeof(wide) / sizeof(*wide) && win_host_wide_utf8(wide, path, capacity);
}

static int win_host_missing(DWORD error)
{
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

/* Ask the host how it reads a name that only the older rule makes a device. */
static int win_host_legacy_devices(void)
{
    static int legacy = -1;
    if (legacy < 0) {
        wchar_t full[32];
        DWORD length = GetFullPathNameW(L"C:\\x\\nul.txt", (DWORD)(sizeof(full) / sizeof(*full)), full, NULL);
        legacy = !length || length >= sizeof(full) / sizeof(*full) || !wcsncmp(full, L"\\\\.\\", 4u);
    }
    return legacy;
}

/* A component that a Win32 call of this host would not take as the plain
 * name it is: it would drop a final dot or space, or open a device. */
static int win_host_unsafe_component(const char *part, size_t length)
{
    unsigned number;
    if (!length) return 0;
    return part[length - 1u] == '.' || part[length - 1u] == ' ' ||
           win_host_device_name(part, length, &number) == WIN_DEVICE_NUL ||
           (win_host_device_component(part, length) && win_host_legacy_devices());
}

/* Check the drive or share and every component below it. A missing suffix
 * is allowed for guest creates, but an existing reparse point is never OK.
 * The first trusted bytes are a directory that the caller keeps pinned with
 * an open handle; only the components below it are examined. */
static int win_host_no_reparse_below(const char *path, size_t trusted, int creating)
{
    char name[WIN_HOST_PATH_CAPACITY], *part;
    if (!win_copy(name, sizeof(name), path)) return 0;
    if (trusted) {
        if (strlen(name) < trusted || (name[trusted] && name[trusted] != '/')) return 0;
        if (!name[trusted]) return 1;
        part = name + trusted;
    } else if (name[0] && name[1] == ':' && name[2] == '/') part = name + 3u;
    else if (name[0] == '/' && name[1] == '/') {
        part = strchr(name + 2u, '/');
        if (!part || part == name + 2u || part[1] == '/' || !part[1]) return 0;
        part = strchr(part + 1u, '/');
        if (!part) part = name + strlen(name);
    } else return 0;
    if (strpbrk(name + (name[1] == ':' ? 2u : 0u), ":?*")) return 0;
    if (*part == '/') ++part;
    for (char *end = part;; ++end) {
        char separator = *end;
        if (separator && separator != '/') continue;
        if (win_host_unsafe_component(part, (size_t)(end - part))) return 0;
        *end = 0;
        DWORD attributes = win_host_get_attributes(name);
        DWORD error = GetLastError();
        *end = separator;
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            if (!creating || !win_host_missing(error)) return 0;
        } else if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return 0;
        /* Nothing exists below a file. For a create that is a path the host
         * call itself refuses, with the error Windows gives for it. */
        else if (separator && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return creating;
        if (!separator) return 1;
        part = end + 1u;
    }
}

static int win_host_no_reparse(const char *path, int creating)
{
    return win_host_no_reparse_below(path, 0u, creating);
}

/* Use long names when testing whether a host-selected directory is inside
 * a mount. Its 8.3 alias must not make it appear to be a sibling. */
static int win_host_long_name(const char *source, char *path, size_t capacity)
{
    wchar_t buffer[MAX_PATH], long_name[WIN_HOST_PATH_CAPACITY];
    wchar_t *wide = win_host_native_long(source, buffer, MAX_PATH);
    DWORD length = wide ? GetLongPathNameW(wide, long_name, (DWORD)(sizeof(long_name) / sizeof(*long_name))) : 0u;
    win_host_native_free(wide, buffer);
    if (!length || length >= sizeof(long_name) / sizeof(*long_name)) return 0;
    wchar_t *start = long_name;
    if (!wcsncmp(start, L"\\\\?\\UNC\\", 8u)) {
        start += 6u;
        *start = L'\\';
    } else if (!wcsncmp(start, L"\\\\?\\", 4u)) start += 4u;
    for (wchar_t *p = start; *p; ++p) if (*p == L'\\') *p = L'/';
    return win_host_wide_utf8(start, path, capacity);
}

static int win_host_absolute_path(const char *source, char *path, size_t capacity)
{
    wchar_t buffer[MAX_PATH], absolute[2048];
    wchar_t *native = win_host_native(source, buffer, MAX_PATH);
    DWORD length = native ? GetFullPathNameW(native, (DWORD)(sizeof(absolute) / sizeof(*absolute)), absolute, NULL) : 0u;
    win_host_native_free(native, buffer);
    return length && length < sizeof(absolute) / sizeof(*absolute) && win_host_wide_utf8(absolute, path, capacity);
}

static int win_host_long_path_inside(const char *root, const char *path)
{
    char absolute[2048];
    /* Each component is checked by the resolver using the same extended
     * path conversion. Check where canonicalization puts the whole name. */
    return win_host_absolute_path(path, absolute, sizeof(absolute)) && xxemul_host_path_relative(root, absolute);
}

static HANDLE win_host_create_file(const char *path, DWORD access, DWORD share, DWORD creation, DWORD flags)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    HANDLE file = wide ? CreateFileW(wide, access, share, NULL, creation, flags, NULL) : INVALID_HANDLE_VALUE;
    win_host_native_free(wide, buffer);
    return file;
}

static BOOL win_host_transfer_file(const char *from, const char *to, int copy, DWORD flags)
{
    wchar_t from_buffer[MAX_PATH], to_buffer[MAX_PATH];
    wchar_t *source = win_host_native_long(from, from_buffer, MAX_PATH);
    wchar_t *target = source ? win_host_native_long(to, to_buffer, MAX_PATH) : NULL;
    BOOL result = FALSE;
    if (target) result = copy ? CopyFileW(source, target, flags != 0u) : MoveFileExW(source, target, flags);
    win_host_native_free(target, to_buffer);
    win_host_native_free(source, from_buffer);
    return result;
}

static int win_host_windows_directory(char *path, size_t capacity)
{
    wchar_t buffer[MAX_PATH + 1u];
    UINT used = GetWindowsDirectoryW(buffer, MAX_PATH + 1u);
    return used && used <= MAX_PATH && win_host_wide_utf8(buffer, path, capacity);
}
#else
typedef struct stat win_host_stat_info;
#endif

/* Match file-device open and deletion semantics, including long paths and
 * the file library's mutation policy. */
static int win_host_file_exists(const char *path)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native(path, buffer, MAX_PATH);
    int exists = wide && xx_io_file_exists_w(wide);
    win_host_native_free(wide, buffer);
    return exists;
#else
    return xx_io_file_exists_a(path);
#endif
}

static int win_host_file_delete(const char *path)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native(path, buffer, MAX_PATH);
    int deleted = wide && xx_io_file_remove_w(wide);
    win_host_native_free(wide, buffer);
    return deleted;
#else
    return xx_io_file_remove_a(path);
#endif
}

static int win_host_stat(const char *path, win_host_stat_info *attributes)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native_long(path, buffer, MAX_PATH);
    int result = wide ? _wstat64(wide, attributes) : -1;
    win_host_native_free(wide, buffer);
    return result;
#else
    return stat(path, attributes);
#endif
}

static int win_host_access(const char *path, int mode)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = win_host_native(path, buffer, MAX_PATH);
    int result = wide ? _waccess(wide, mode) : -1;
    win_host_native_free(wide, buffer);
    return result;
#else
    return access(path, mode);
#endif
}

/* The name of an existing file as its folder spells it. */
static int win_host_real_name(const char *path, char *name, size_t capacity)
{
#if defined(_WIN32)
    WIN32_FIND_DATAW entry;
    HANDLE search = win_host_find_first(path, &entry);
    if (search == INVALID_HANDLE_VALUE) return 0;
    FindClose(search);
    return win_host_wide_utf8(entry.cFileName, name, capacity);
#else
    const char *leaf = strrchr(path, '/');
    leaf = leaf ? leaf + 1 : path;
    if (!*leaf || strlen(leaf) >= capacity) return 0;
    memcpy(name, leaf, strlen(leaf) + 1u);
    return 1;
#endif
}
