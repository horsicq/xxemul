/* ANSI private-profile updates stay in the guest filesystem. */
static int win_profile_name_equal(const char *begin, const char *end, const char *name)
{
    while (begin < end && (*begin == ' ' || *begin == '\t')) ++begin;
    while (begin < end && (end[-1] == ' ' || end[-1] == '\t')) --end;
    for (; begin < end && *name; ++begin, ++name)
        if (tolower((unsigned char)*begin) != tolower((unsigned char)*name)) return 0;
    return begin == end && !*name;
}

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
    const char *text;
    size_t value_length = 0u, length, section_start, section_end, key_start, key_end, start, end, size;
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
    text = contents ? contents : "";
    length = strlen(text);
    section_start = section_end = key_start = key_end = length;
    for (size_t offset = 0u; offset < length;) {
        size_t next = offset + strcspn(text + offset, "\n");
        const char *line = text + offset, *limit = text + next;
        next += next < length;
        while (line < limit && (*line == ' ' || *line == '\t')) ++line;
        while (line < limit && (limit[-1] == '\r' || limit[-1] == ' ' || limit[-1] == '\t')) --limit;
        if (limit - line >= 2 && *line == '[' && limit[-1] == ']') {
            if (section_start != length) {
                section_end = offset;
                break;
            }
            if (win_profile_name_equal(line + 1, limit - 1, section)) section_start = offset;
        } else if (arg[1] && section_start != length && key_start == length && line < limit && *line != ';' && *line != '#') {
            const char *equals = memchr(line, '=', (size_t)(limit - line));
            if (equals && win_profile_name_equal(line, equals, key)) {
                key_start = offset;
                key_end = next;
            }
        }
        offset = next;
    }
    if (!value && (section_start == length || (arg[1] && key_start == length))) {
        *result = 1u;
        goto done;
    }
    if (!arg[1]) {
        start = section_start;
        end = section_end;
    } else if (key_start != length) {
        start = key_start;
        end = key_end;
    } else {
        start = end = section_end;
    }
    size = length - (end - start);
    if (value && start && text[start - 1u] != '\n') size += 2u;
    if (value && section_start == length) size += strlen(section) + 4u;
    if (value) size += strlen(key) + value_length + 3u;
    if (size > WIN_PROFILE_MAX) {
        process->last_error = 112u;
        goto done;
    }
    output = (char *)malloc(size + 1u);
    if (!output) {
        status = XXEMUL_STATUS_OUT_OF_MEMORY;
        goto done;
    }
    memcpy(output, text, start);
    size_t at = start;
    if (value && start && text[start - 1u] != '\n') at += (size_t)snprintf(output + at, size + 1u - at, "\r\n");
    if (value && section_start == length) at += (size_t)snprintf(output + at, size + 1u - at, "[%s]\r\n", section);
    if (value) at += (size_t)snprintf(output + at, size + 1u - at, "%s=%s\r\n", key, value);
    memcpy(output + at, text + end, length - end);
    if (win_profile_replace(path, output, size)) *result = 1u;
    else process->last_error = 5u;
done:
    free(value);
    free(contents);
    free(output);
    return status;
}
