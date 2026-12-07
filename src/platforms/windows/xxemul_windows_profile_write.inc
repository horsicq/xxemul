/* Private-profile updates stay in the guest filesystem. */
#include "../xxemul_profile_edit.h"

/* The caller resolves the destination through the guest path mapper. */
static int win_guest_file_replace(const char *path, const char *data, size_t size)
{
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    char stage[2100];
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        int length = snprintf(stage, sizeof(stage), "%s.tmp-%lu-%u", path, pid, attempt);
        if (length < 0 || (size_t)length >= sizeof(stage)) return 0;
        xx_io_device *output = xx_io_file_open(stage, "wbx");
        if (!output) {
            if (errno == EEXIST) continue;
            return 0;
        }
        int written = xx_io_write(output, data, size) == (ssize_t)size;
        if (xx_io_close(output) != 0) written = 0;
        if (written && xx_io_file_replace_a(stage, path, 1)) return 1;
        (void)xx_io_file_remove_a(stage);
        return 0;
    }
    return 0;
}

static size_t win_profile_to_ansi(char *text, size_t length)
{
    size_t written = 0u;
    for (size_t offset = 0u; offset < length;) {
        uint32_t scalar;
        size_t bytes;
        if (!win_utf8_scalar((const uint8_t *)text + offset, length - offset, &scalar, &bytes)) {
            scalar = 0xfffdu;
            bytes = 1u;
        }
        text[written++] = scalar <= UINT16_MAX ? (char)win_format_character((uint16_t)scalar, 1, 0) : '?';
        offset += bytes;
    }
    return written;
}

static xxemul_status win_private_profile_write(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    char guest[1024], path[2048], section_a[256], key_a[256];
    char *section_w = NULL, *key_w = NULL;
    const char *section = section_a, *key = arg[1] ? key_a : NULL;
    char *value = NULL, *contents = NULL, *output = NULL;
    size_t size;
    enum win_profile_encoding encoding;
    xxemul_status status = XXEMUL_STATUS_OK;

    if (!arg[0] && !arg[1] && !arg[2]) return XXEMUL_STATUS_OK; /* No cached profile state. */
    if (!arg[0] || !arg[3] || (!arg[1] && arg[2])) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_string(process, arg[3], guest, sizeof(guest), wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (wide) {
        status = win_profile_read_name(process, arg[0], 1, &section_w);
        if (status != XXEMUL_STATUS_OK || !section_w) goto done;
        if (arg[1]) {
            status = win_profile_read_name(process, arg[1], 1, &key_w);
            if (status != XXEMUL_STATUS_OK || !key_w) goto done;
        }
        section = section_w;
        key = key_w;
    } else if (!win_guest_string(process, arg[0], section_a, sizeof(section_a), 0) ||
               (arg[1] && !win_guest_string(process, arg[1], key_a, sizeof(key_a), 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!section[0] || strpbrk(section, "\r\n[]") || (key && (!key[0] || strpbrk(key, "\r\n=")))) {
        process->last_error = 87u;
        goto done;
    }
    if (!win_guest_path(process, guest, path, sizeof(path)) || win_equal(path, process->program_path)) {
        process->last_error = 5u;
        goto done;
    }
    if (arg[2]) {
        status = win_profile_read_name(process, arg[2], wide, &value);
        if (status != XXEMUL_STATUS_OK || !value) goto done;
        if (strlen(value) > WIN_PROFILE_MAX || strpbrk(value, "\r\n")) {
            process->last_error = 87u;
            goto done;
        }
    }
    status = win_profile_load(process, arg[3], wide, &contents, &encoding);
    if (status != XXEMUL_STATUS_OK || (!contents && process->last_error != 2u)) goto done;
    switch (xxemul_profile_edit_text(contents ? contents : "", section, key,
                                    value, WIN_PROFILE_MAX, &output, &size)) {
        case XXEMUL_PROFILE_UNCHANGED: *result = 1u; break;
        case XXEMUL_PROFILE_TOO_LARGE: process->last_error = 112u; break;
        case XXEMUL_PROFILE_NO_MEMORY: status = XXEMUL_STATUS_OUT_OF_MEMORY; break;
        case XXEMUL_PROFILE_CHANGED: {
            uint8_t *utf16 = NULL;
            const char *bytes = output;
            if (wide && encoding == WIN_PROFILE_ANSI) size = win_profile_to_ansi(output, size);
            if (wide && encoding == WIN_PROFILE_UTF16) {
                utf16 = (uint8_t *)malloc(2u + size * 2u);
                if (!utf16) {
                    status = XXEMUL_STATUS_OUT_OF_MEMORY;
                    break;
                }
                win_put16(utf16, 0xfeffu);
                size = 2u + 2u * win_profile_utf16((const uint8_t *)output, size, utf16 + 2u);
                bytes = (const char *)utf16;
            }
            if (size > WIN_PROFILE_MAX) process->last_error = 112u;
            else if (win_guest_file_replace(path, bytes, size)) *result = 1u;
            else process->last_error = 5u;
            free(utf16);
            break;
        }
    }
done:
    free(section_w);
    free(key_w);
    free(value);
    free(contents);
    free(output);
    return status;
}
