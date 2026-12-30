/* Private-profile updates stay in the guest filesystem. */
#include "../xxemul_profile_edit.h"

/* The caller resolves the destination through the guest path mapper. */
static int win_guest_file_replace(xxemul_windows *process, const char *path, const char *data, size_t size)
{
    if (!win_scratch_prepare(process) || !win_scratch_file_size_allowed(process, path, size)) return 0;
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    char stage[2100];
    for (unsigned attempt = 0u; attempt < 64u; ++attempt) {
        int length = snprintf(stage, sizeof(stage), "%s.tmp-%lu-%u", path, pid, attempt);
        if (length < 0 || (size_t)length >= sizeof(stage)) return 0;
        xx_io_device *output = xxemul_host_file_open(stage, "wbx");
        if (!output) {
            if (errno == EEXIST) continue;
            return 0;
        }
        int written = xx_io_write(output, data, size) == (ssize_t)size;
        if (xx_io_close(output) != 0) written = 0;
        uint64_t before = written ? win_scratch_footprint(process, path) : 0u;
        if (written && xxemul_host_file_replace(stage, path, 1))
            return win_scratch_record_change(process, path, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before);
        if (!win_host_file_delete(stage)) win_scratch_fail(process, XXEMUL_STATUS_IO_ERROR);
        return 0;
    }
    return 0;
}

static xxemul_status win_private_profile_write(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    char guest[1024], path[WIN_HOST_PATH_CAPACITY];
    char *section = NULL, *key = NULL;
    char *value = NULL, *contents = NULL, *output = NULL;
    size_t size;
    uint32_t previous_error = process->last_error;
    enum win_profile_encoding encoding;
    xxemul_status status = XXEMUL_STATUS_OK;

    if (!arg[0] && !arg[1] && !arg[2]) return XXEMUL_STATUS_OK; /* No cached profile state. */
    if (!arg[0] || !arg[3] || (!arg[1] && arg[2])) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    win_path_read read = win_guest_path_text(process, arg[3], guest, sizeof(guest), wide);
    if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
    status = win_profile_read_name(process, arg[0], wide, &section);
    if (status != XXEMUL_STATUS_OK || !section) goto done;
    if (arg[1]) {
        status = win_profile_read_name(process, arg[1], wide, &key);
        if (status != XXEMUL_STATUS_OK || !key) goto done;
    }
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
    status = win_profile_load_path(process, guest, &contents, &encoding);
    if (status != XXEMUL_STATUS_OK || (!contents && process->last_error != 2u)) goto done;
    switch (xxemul_profile_edit_text(contents ? contents : "", section, key,
                                    value, WIN_PROFILE_MAX, &output, &size)) {
        case XXEMUL_PROFILE_UNCHANGED: *result = 1u; break;
        case XXEMUL_PROFILE_TOO_LARGE: process->last_error = 112u; break;
        case XXEMUL_PROFILE_NO_MEMORY: status = XXEMUL_STATUS_OUT_OF_MEMORY; break;
        case XXEMUL_PROFILE_CHANGED: {
            uint8_t *utf16 = NULL;
            const char *bytes = output;
            if (encoding == WIN_PROFILE_ANSI) size = win_profile_to_ansi(output, size);
            if (encoding == WIN_PROFILE_UTF16) {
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
            else if (win_guest_file_replace(process, path, bytes, size)) *result = 1u;
            else process->last_error = win_scratch_at(process) && win_scratch_at(process)->failed ? 112u : 5u;
            free(utf16);
            break;
        }
    }
done:
    if (*result) process->last_error = previous_error;
    free(section);
    free(key);
    free(value);
    free(contents);
    free(output);
    return status;
}
