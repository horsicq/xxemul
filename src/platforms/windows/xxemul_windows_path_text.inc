/* The guest reports CP1252 from GetACP, independent of the host code page. */
static size_t win_path_encode_scalar(uint32_t scalar, char *output, size_t capacity)
{
    size_t units = scalar < 0x80u ? 1u : scalar < 0x800u ? 2u : scalar < 0x10000u ? 3u : 4u;
    static const uint8_t prefix[] = {0u, 0u, 0xc0u, 0xe0u, 0xf0u};
    if (units >= capacity) return 0u;
    for (size_t i = units; i > 1u; --i) {
        output[i - 1u] = (char)(0x80u | (scalar & 0x3fu));
        scalar >>= 6u;
    }
    output[0] = (char)(prefix[units] | scalar);
    return units;
}

static int win_path_from_ansi(const char *text, char *output, size_t capacity)
{
    size_t used = 0u;
    if (!capacity) return 0;
    for (; *text; ++text) {
        size_t bytes = win_path_encode_scalar(win_reg_ansi((uint8_t)*text), output + used, capacity - used);
        if (!bytes) return 0;
        used += bytes;
    }
    output[used] = '\0';
    return 1;
}

typedef enum win_path_read {
    WIN_PATH_OK,
    WIN_PATH_BAD_POINTER,
    WIN_PATH_INVALID_TEXT,
    WIN_PATH_BAD_NAME,
    WIN_PATH_NO_DRIVE,
    WIN_PATH_TOO_LONG
} win_path_read;

/* Only environment text can preserve unpaired UTF-16 code units. They
 * are encoded as three bytes internally and never passed to a host file API. */
static win_path_read win_guest_path_read(xxemul_windows *process, uint64_t address, char *output,
                                         size_t capacity, int wide, int preserve_surrogates)
{
    uint8_t width = wide ? 2u : 1u;
    size_t used = 0u;
    if (!address) return WIN_PATH_BAD_POINTER;
    for (;;) {
        uint64_t ch;
        uint32_t scalar;
        size_t bytes;
        if (!win_load(process, address, width, &ch)) return WIN_PATH_BAD_POINTER;
        address += width;
        if (!ch) {
            output[used] = '\0';
            return WIN_PATH_OK;
        }
        scalar = wide ? (uint32_t)ch : win_reg_ansi((uint8_t)ch);
        if (scalar >= 0xd800u && scalar <= 0xdbffu) {
            uint64_t low;
            if (!win_load(process, address, 2u, &low)) return WIN_PATH_BAD_POINTER;
            if (low >= 0xdc00u && low <= 0xdfffu) {
                scalar = 0x10000u + ((scalar - 0xd800u) << 10u) + ((uint32_t)low - 0xdc00u);
                address += 2u;
            }
        }
        if (!preserve_surrogates && scalar >= 0xd800u && scalar <= 0xdfffu) return WIN_PATH_INVALID_TEXT;
        bytes = win_path_encode_scalar(scalar, output + used, capacity - used);
        if (!bytes) return WIN_PATH_TOO_LONG;
        used += bytes;
    }
}

static win_path_read win_guest_path_text(xxemul_windows *process, uint64_t address, char *output, size_t capacity, int wide)
{
    return win_guest_path_read(process, address, output, capacity, wide, 0);
}

/* \\?\C:\name is the same file as C:\name, but Windows takes the text as it
 * is: a slash, "." or ".." in it is a bad name. Other names stay unchanged. */
static int win_path_drop_prefix(char *path)
{
    if (strncmp(path, "\\\\?\\", 4u) || !isalpha((unsigned char)path[4]) || path[5] != ':' || path[6] != '\\') return 1;
    for (const char *part = path + 6u; part; part = strchr(part + 1u, '\\')) {
        const size_t length = strcspn(part + 1u, "\\");
        if (memchr(part + 1u, '/', length) || (length && length <= 2u && strspn(part + 1u, ".") >= length)) return 0;
    }
    memmove(path, path + 4u, strlen(path + 4u) + 1u);
    return 1;
}

static unsigned win_drive_root_status(xxemul_windows *process, uint16_t letter);
static unsigned win_guest_device(const char *guest, unsigned *number, size_t *directory);

/* The text of a file name for the calls that open, change or list files. */
static win_path_read win_guest_file_text(xxemul_windows *process, uint64_t address, char *output, size_t capacity, int wide)
{
    win_path_read read = win_guest_path_text(process, address, output, capacity, wide);
    if (read != WIN_PATH_OK) return read;
    if (!win_path_drop_prefix(output)) return WIN_PATH_BAD_NAME;
    const int letter = isalpha((unsigned char)output[0]) && output[1] == ':' ? toupper((unsigned char)output[0]) : 'C';
    return letter != 'C' && win_drive_root_status(process, (uint16_t)letter) && !win_guest_device(output, NULL, NULL) ? WIN_PATH_NO_DRIVE : read;
}

static uint32_t win_path_error(win_path_read status, uint32_t too_long)
{
    return status == WIN_PATH_BAD_POINTER ? 998u : status == WIN_PATH_NO_DRIVE ? 3u : status == WIN_PATH_INVALID_TEXT || status == WIN_PATH_BAD_NAME ? 123u : too_long;
}

static xxemul_status win_path_fault_or_error(xxemul_windows *process, win_path_read status, uint32_t too_long)
{
    if (status == WIN_PATH_BAD_POINTER) return XXEMUL_STATUS_ADDRESS_FAULT;
    process->last_error = win_path_error(status, too_long);
    return XXEMUL_STATUS_OK;
}

static int win_path_from_utf16(const uint16_t *text, size_t length, char *output, size_t capacity)
{
    size_t used = 0u;
    if (!capacity) return 0;
    for (size_t i = 0u; i < length; ++i) {
        uint32_t scalar = text[i];
        size_t bytes;
        if (scalar >= 0xd800u && scalar <= 0xdbffu) {
            if (++i == length || text[i] < 0xdc00u || text[i] > 0xdfffu) return 0;
            scalar = 0x10000u + ((scalar - 0xd800u) << 10u) + ((uint32_t)text[i] - 0xdc00u);
        } else if (scalar >= 0xdc00u && scalar <= 0xdfffu) return 0;
        bytes = win_path_encode_scalar(scalar, output + used, capacity - used);
        if (!bytes) return 0;
        used += bytes;
    }
    output[used] = '\0';
    return 1;
}

static size_t win_path_decode_scalar(const char *text, size_t remaining, uint32_t *scalar)
{
    size_t bytes;
    if (win_utf8_scalar((const uint8_t *)text, remaining, scalar, &bytes)) return bytes;
    if (remaining >= 3u && (uint8_t)text[0] == 0xedu &&
        (uint8_t)text[1] >= 0xa0u && (uint8_t)text[1] <= 0xbfu && ((uint8_t)text[2] & 0xc0u) == 0x80u) {
        *scalar = 0xd000u | ((uint32_t)((uint8_t)text[1] & 0x3fu) << 6u) | ((uint8_t)text[2] & 0x3fu);
        return 3u;
    }
    /* POSIX filenames may also contain native bytes. */
    *scalar = win_reg_ansi((uint8_t)*text);
    return 1u;
}

static size_t win_path_to_ansi(const char *text, char *output, size_t capacity)
{
    size_t used = 0u, remaining = strlen(text);
    while (remaining) {
        uint32_t scalar;
        size_t bytes = win_path_decode_scalar(text, remaining, &scalar);
        size_t units = scalar > UINT16_MAX ? 2u : 1u;
        if (output) {
            if (used + units >= capacity) return SIZE_MAX;
            output[used] = scalar <= UINT16_MAX ? (char)win_reg_unansi((uint16_t)scalar) : '?';
            if (units == 2u) output[used + 1u] = '?';
        }
        used += units;
        text += bytes;
        remaining -= bytes;
    }
    if (output) {
        if (used >= capacity) return SIZE_MAX;
        output[used] = '\0';
    }
    return used;
}

static size_t win_path_to_utf16(const char *text, uint8_t *output, size_t capacity)
{
    size_t used = 0u, remaining = strlen(text);
    while (remaining) {
        uint32_t scalar;
        size_t bytes = win_path_decode_scalar(text, remaining, &scalar);
        size_t units = scalar > 0xffffu ? 2u : 1u;
        if (output) {
            if (used + units >= capacity) return SIZE_MAX;
            if (units == 2u) {
                scalar -= 0x10000u;
                win_put16(output + used * 2u, (uint16_t)(0xd800u + (scalar >> 10u)));
                win_put16(output + (used + 1u) * 2u, (uint16_t)(0xdc00u + (scalar & 0x3ffu)));
            } else win_put16(output + used * 2u, (uint16_t)scalar);
        }
        used += units;
        text += bytes;
        remaining -= bytes;
    }
    if (output) {
        if (used >= capacity) return SIZE_MAX;
        win_put16(output + used * 2u, 0u);
    }
    return used;
}

static int win_write_path(xxemul_windows *process, uint64_t address, const char *text, size_t capacity, int wide)
{
    uint8_t local[1024], *output = local;
    size_t unit = wide ? 2u : 1u;
    size_t length = wide ? win_path_to_utf16(text, NULL, 0u) : win_path_to_ansi(text, NULL, 0u);
    size_t bytes = (length + 1u) * unit;
    int written;
    if (length >= capacity) return 0;
    if (bytes > sizeof(local)) {
        output = malloc(bytes);
        if (!output) return 0;
    }
    if (wide) (void)win_path_to_utf16(text, output, length + 1u);
    else (void)win_path_to_ansi(text, (char *)output, length + 1u);
    written = win_write(process, address, output, bytes);
    if (output != local) free(output);
    return written;
}
