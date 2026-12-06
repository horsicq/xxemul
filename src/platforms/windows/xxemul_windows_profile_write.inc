/* ANSI private-profile updates stay in the guest filesystem. */
#include "../xxemul_profile_edit.h"

static int win_profile_replace(const char *path, const char *data, size_t size)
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

static xxemul_status win_private_profile_write(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    char guest[1024], path[2048], section[256], key[256];
    char *value = NULL, *contents = NULL, *output = NULL;
    size_t value_length = 0u, size;
    xxemul_status status = XXEMUL_STATUS_OK;

    if (!arg[0] && !arg[1] && !arg[2]) return XXEMUL_STATUS_OK; /* No cached profile state. */
    if (!arg[0] || !arg[3] || (!arg[1] && arg[2])) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_string(process, arg[0], section, sizeof(section), 0) ||
        (arg[1] && !win_guest_string(process, arg[1], key, sizeof(key), 0)) ||
        !win_guest_string(process, arg[3], guest, sizeof(guest), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!section[0] || strpbrk(section, "\r\n[]") || (arg[1] && (!key[0] || strpbrk(key, "\r\n=")))) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_path(process, guest, path, sizeof(path)) || win_equal(path, process->program_path)) {
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    if (arg[2]) {
        status = win_crt_read_string(process, arg[2], &value, &value_length);
        if (status != XXEMUL_STATUS_OK) goto done;
        if (value_length > WIN_PROFILE_MAX || strpbrk(value, "\r\n")) {
            process->last_error = 87u;
            goto done;
        }
    }
    status = win_profile_load(process, arg[3], 0, &contents);
    if (status != XXEMUL_STATUS_OK || (!contents && process->last_error != 2u)) goto done;
    switch (xxemul_profile_edit_text(contents ? contents : "", section, arg[1] ? key : NULL,
                                    value, WIN_PROFILE_MAX, &output, &size)) {
        case XXEMUL_PROFILE_UNCHANGED: *result = 1u; break;
        case XXEMUL_PROFILE_TOO_LARGE: process->last_error = 112u; break;
        case XXEMUL_PROFILE_NO_MEMORY: status = XXEMUL_STATUS_OUT_OF_MEMORY; break;
        case XXEMUL_PROFILE_CHANGED:
            if (win_profile_replace(path, output, size)) *result = 1u;
            else process->last_error = 5u;
            break;
    }
done:
    free(value);
    free(contents);
    free(output);
    return status;
}
