/* SHLWAPI path functions work on MAX_PATH strings without resolving relative
 * input against the process CWD. Read both arguments before writing aliases. */
enum { WIN_SH_PATH = 260u };

static size_t win_sh_length(const uint16_t *text)
{
    size_t i = 0u;
    while (text[i]) ++i;
    return i;
}

static size_t win_sh_root(const uint16_t *path)
{
    if (win_full_path_drive(path[0]) && path[1] == ':') return win_full_path_separator(path[2]) ? 3u : 2u;
    if (!win_full_path_separator(path[0])) return 0u;
    if (!win_full_path_separator(path[1])) return 1u;
    size_t i = 2u;
    while (path[i] && !win_full_path_separator(path[i])) ++i;
    if (path[i]) ++i;
    while (path[i] && !win_full_path_separator(path[i])) ++i;
    return i; /* UNC server and share */
}

static uint64_t win_sh_combine(xxemul_windows *p, const uint64_t *arg, int wide, int combine)
{
    uint16_t input[2 * WIN_SH_PATH + 1], file[WIN_SH_PATH], full[2 * WIN_SH_PATH + 5];
    if (!arg[0] || (!arg[1] && (!combine || !arg[2]))) return 0u;
    if (win_reg_name(p, arg[1], wide, input, WIN_SH_PATH, combine) ||
        (combine && win_reg_name(p, arg[2], wide, file, WIN_SH_PATH, 1))) return 0u;
    size_t count = win_sh_length(input);
    if (combine && *file) {
        size_t start = 0u, root = win_sh_root(file);
        if (root == 1u && win_full_path_separator(file[0]) && count) {
            count = win_sh_root(input);
            if (count) start = 1u;
        } else if (root) count = 0u;
        if (count && !win_full_path_separator(input[count - 1u])) input[count++] = '\\';
        size_t tail = win_sh_length(file) - start;
        memcpy(input + count, file + start, (tail + 1u) * sizeof(*input));
        count += tail;
    }
    if (!count) { input[0] = '\\'; input[1] = 0u; count = 1u; }
    /* Use a synthetic root for relative paths and discard it afterwards.
     * The normalized path grows by at most three units plus its terminator. */
    size_t part = 0u, skip = !win_sh_root(input) ? 3u : win_sh_root(input) == 1u ? 2u : 0u;
    size_t length = win_full_path_normalize("C:\\", input, count, full, &part);
    if (length < skip || length - skip >= WIN_SH_PATH) {
        (void)win_store(p, arg[0], wide ? 2u : 1u, 0u);
        p->last_error = 206u;
        return 0u;
    }
    for (size_t i = skip; i <= length; ++i) {
        uint8_t width = wide ? 2u : 1u;
        if (!win_store(p, arg[0] + (i - skip) * width, width, wide ? full[i] : win_reg_unansi(full[i]))) return 0u;
    }
    return combine ? arg[0] : 1u;
}

static int win_sh_remove_file(xxemul_windows *p, uint64_t address, int wide)
{
    uint16_t path[WIN_SH_PATH];
    if (win_reg_name(p, address, wide, path, WIN_SH_PATH, 0)) return 0;
    size_t length = win_sh_length(path), root = win_sh_root(path);
    if (length <= root) return 0;
    while (length > root && !win_full_path_separator(path[length - 1u])) --length;
    if (length > root) --length;
    return win_store(p, address + length * (wide ? 2u : 1u), wide ? 2u : 1u, 0u);
}

static uint32_t win_sh_create_directory(xxemul_windows *p, uint64_t address, int wide)
{
    uint16_t path[WIN_SH_PATH];
    char guest[3u * WIN_SH_PATH];
    uint32_t error = win_reg_name(p, address, wide, path, WIN_SH_PATH, 0);
    if (error) return error;
    size_t count = win_sh_length(path), root = win_sh_root(path);
    if (root < 3u) return 161u; /* ERROR_BAD_PATHNAME */
    while (count > root && win_full_path_separator(path[count - 1u])) --count;
    if (count == root) return 183u;
    for (size_t i = root + 1u; i <= count; ++i) {
        if (i < count && !win_full_path_separator(path[i])) continue;
        if (!win_path_from_utf16(path, i, guest, sizeof(guest))) return 206u;
        uint64_t created = 0u;
        win_change_directory_path(p, guest, 0, &created);
        if (!created && (i == count || p->last_error != 183u)) return p->last_error;
    }
    return 0u;
}

static int win_sh_mask(const uint16_t *file, const uint16_t *mask, const uint16_t *end)
{
    const uint16_t *star = NULL, *retry = NULL;
    if (end - mask == 3 && mask[0] == '*' && mask[1] == '.' && mask[2] == '*') return 1;
    while (*file) {
        if (mask != end && *mask == '*') { star = ++mask; retry = file; }
        else if (mask != end && (*mask == '?' || win_reg_fold(*mask) == win_reg_fold(*file))) { ++mask; ++file; }
        else if (star) { mask = star; file = ++retry; }
        else return 0;
    }
    while (mask != end && *mask == '*') ++mask;
    return mask == end;
}

static int win_sh_match(const uint16_t *file, const uint16_t *masks)
{
    do {
        while (*masks == ' ') ++masks;
        const uint16_t *end = masks;
        while (*end && *end != ';') ++end;
        if (win_sh_mask(file, masks, end)) return 1;
        if (!*end) break;
        masks = end + 1u;
    } while (*masks);
    return 0;
}

static int win_sh_digit(uint16_t c) { return c >= '0' && c <= '9'; }

static int win_sh_logical(const uint16_t *a, const uint16_t *b)
{
    while (*a && *b) {
        if (win_sh_digit(*a) && win_sh_digit(*b)) {
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            const uint16_t *l = a, *r = b;
            while (win_sh_digit(*a)) ++a;
            while (win_sh_digit(*b)) ++b;
            if (a - l != b - r) return a - l < b - r ? -1 : 1;
            while (l < a) {
                if (*l != *r) return *l < *r ? -1 : 1;
                ++l; ++r;
            }
        } else {
            uint16_t x = win_reg_fold(*a++), y = win_reg_fold(*b++);
            if (x != y) return x < y ? -1 : 1;
        }
    }
    return (*a != 0u) - (*b != 0u);
}

static uint64_t win_sh_format_size(xxemul_windows *p, const char *name, const uint64_t *arg, int wide)
{
    static const char *const units[] = {"bytes", "KB", "MB", "GB", "TB", "PB", "EB"};
    int large = wide || win_equal(name, "StrFormatByteSize64A");
    unsigned next = large && win_word_size(p->emulator) == 4u ? 2u : 1u;
    uint64_t bytes = large ? (next == 2u ? (arg[1] << 32u) | (uint32_t)arg[0] : arg[0]) : (uint32_t)arg[0];
    char output[64];
    if (bytes < 1024u || (int64_t)bytes < 0) snprintf(output, sizeof(output), "%lld bytes", (long long)bytes);
    else {
        unsigned unit = 1u;
        double amount = (double)bytes / 1024.0;
        while (amount >= 1024.0 && unit < 6u) { amount /= 1024.0; ++unit; }
        unsigned scale = amount < 10.0 ? 100u : amount < 100.0 ? 10u : 1u;
        unsigned digits = (unsigned)(amount * scale);
        if (scale == 1u) snprintf(output, sizeof(output), "%u %s", digits, units[unit]);
        else snprintf(output, sizeof(output), "%u.%0*u %s", digits / scale, scale == 100u ? 2 : 1, digits % scale, units[unit]);
    }
    return win_write_truncated_path(p, arg[next], output, (uint32_t)arg[next + 1u], wide) == SIZE_MAX ? 0u : arg[next];
}

/* IsOS. The profiles are client editions without a domain. */
static int win_sh_is_os(const xxemul_windows *p, uint32_t question)
{
    const win_version_profile *version = win_version(p);
    unsigned number = version->major * 100u + version->minor;
    int old = win_version_9x(p);
    switch (question) {
    case 0u: return old; /* OS_WINDOWS */
    case 1u: case 3u: return !old; /* OS_NT, OS_NT4ORGREATER */
    case 2u: return old; /* OS_WIN95ORGREATER: only for the 9x line */
    case 5u: case 6u: return old && number >= 410u; /* OS_WIN98ORGREATER, OS_WIN98_GOLD */
    case 4u: case 7u: return !old && number >= 500u; /* OS_WIN2000ORGREATER */
    case 18u: case 26u: return !old && number >= 501u; /* OS_XPORGREATER, OS_FASTUSERSWITCHING */
    case 20u: case 25u: return !old && number >= 501u; /* OS_PROFESSIONAL, OS_PERSONALTERMINALSERVER */
    case 30u: return p->emulator->windows_native_amd64 && p->emulator->mode == XXEMUL_MODE_X86_32; /* OS_WOW6432 */
    case 37u: case 40u: case 41u: case 43u: return number >= 1000u; /* undocumented, as on Windows 11 */
    default: return 0;
    }
}

static int win_sh_call(xxemul_windows *p, const char *name, const uint64_t *arg, uint64_t *result)
{
    int wide = win_suffix(name, "W");
    if (win_equal(name, "IsOS")) {
        *result = (uint64_t)win_sh_is_os(p, (uint32_t)arg[0]);
    } else if (win_equal(name, "IsUserAnAdmin")) {
        *result = 1u; /* as CheckTokenMembership */
    } else if (win_equal(name, "PathCombineA") || win_equal(name, "PathCombineW") ||
        win_equal(name, "PathCanonicalizeA") || win_equal(name, "PathCanonicalizeW")) {
        *result = win_sh_combine(p, arg, wide, win_prefix(name, "PathCombine"));
    } else if (win_equal(name, "PathRemoveFileSpecA") || win_equal(name, "PathRemoveFileSpecW")) {
        *result = win_sh_remove_file(p, arg[0], wide);
    } else if (win_equal(name, "PathFileExistsA") || win_equal(name, "PathFileExistsW")) {
        char path[3u * WIN_SH_PATH];
        uint8_t data[36];
        *result = win_guest_path_text(p, arg[0], path, sizeof(path), wide) == WIN_PATH_OK &&
                  !win_query_file_attributes(p, path, data, 0);
    } else if (win_equal(name, "StrFormatByteSizeA") || win_equal(name, "StrFormatByteSizeW") ||
               win_equal(name, "StrFormatByteSize64A")) {
        *result = win_sh_format_size(p, name, arg, wide);
    } else if (win_equal(name, "StrChrA") || win_equal(name, "StrChrW") || win_equal(name, "StrRChrA") || win_equal(name, "StrRChrW")) {
        /* StrChr(text, character), StrRChr(text, end or NULL, character) */
        const int last = win_prefix(name, "StrR");
        const uint8_t width = wide ? 2u : 1u;
        const uint64_t wanted = arg[last ? 2 : 1] & (wide ? 0xffffu : 0xffu);
        uint64_t ch;
        for (uint64_t at = arg[0]; at && !(last && arg[1] && at >= arg[1]) && win_load(p, at, width, &ch) && ch; at += width)
            if (ch == wanted) {
                *result = at;
                if (!last) break;
            }
    } else if (win_equal(name, "StrToIntA") || win_equal(name, "StrToIntW")) {
        uint64_t ch, cursor = arg[0];
        uint8_t width = wide ? 2u : 1u;
        if (!win_load(p, cursor, width, &ch)) return 1;
        int negative = ch == '-';
        if (negative) cursor += width;
        uint32_t value = 0u;
        while (win_load(p, cursor, width, &ch) && win_sh_digit((uint16_t)ch)) {
            value = value * 10u + (uint32_t)ch - '0';
            cursor += width;
        }
        *result = negative ? 0u - value : value;
    } else {
        int match = win_equal(name, "PathMatchSpecA") || win_equal(name, "PathMatchSpecW");
        int logical = win_equal(name, "StrCmpLogicalW");
        int any = win_equal(name, "StrPBrkA") || win_equal(name, "StrPBrkW"); /* one of the characters */
        int exact = any || win_equal(name, "StrStrA") || win_equal(name, "StrStrW");
        if (!match && !logical && !exact && !win_equal(name, "StrStrIA") && !win_equal(name, "StrStrIW")) return 0;
        uint16_t *a = malloc(2u * WIN_FULL_PATH_CAPACITY * sizeof(*a));
        if (!a) { p->last_error = 8u; return 1; }
        uint16_t *b = a + WIN_FULL_PATH_CAPACITY;
        if (!win_reg_name(p, arg[0], wide, a, WIN_FULL_PATH_CAPACITY, 0) &&
            !win_reg_name(p, arg[1], wide, b, WIN_FULL_PATH_CAPACITY, 0)) {
            if (match) *result = win_sh_match(a, b);
            else if (logical) *result = (uint32_t)win_sh_logical(a, b);
            else for (size_t i = 0u; a[i] && b[0]; ++i) {
                size_t j = 0u;
                if (any) while (b[j] && a[i] != b[j]) ++j;
                else while (b[j] && (exact ? a[i + j] == b[j] : win_reg_fold(a[i + j]) == win_reg_fold(b[j]))) ++j;
                if (any ? b[j] != 0u : !b[j]) { *result = arg[0] + i * (wide ? 2u : 1u); break; }
            }
        }
        free(a);
    }
    return 1;
}
