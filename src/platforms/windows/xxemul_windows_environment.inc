/* Process-local environment and virtual CWD. Included after the path/CP1252
 * helpers; no host process environment or host chdir is used. */
static int win_set_guest_directory(xxemul_windows *process, const char *guest)
{
    char host[WIN_HOST_PATH_CAPACITY], original[2048], root[2048], normalized[1024], drive = 'C';
    const char *mounted, *suffix;
    size_t suffix_length, i, length;
    uint8_t width = win_word_size(process->emulator);
    uint64_t descriptor = process->runtime_base + 0x4000u + (width == 8u ? 0x38u : 0x24u);
    if (!guest || !*guest) { process->last_error = 87u; return 0; }
    if (!win_guest_path_original(process, guest, original, sizeof(original)) ||
        !win_guest_path(process, guest, host, sizeof(host)) || !win_working_root(process, root, sizeof(root))) {
        process->last_error = 3u; return 0;
    }
    if ((mounted = win_mounted_root(process, guest, &drive)) != NULL) (void)win_copy(root, sizeof(root), mounted);
#if defined(_WIN32)
    {
        DWORD attributes = win_host_get_attributes(host);
        if (attributes == INVALID_FILE_ATTRIBUTES) { process->last_error = GetLastError(); return 0; }
        if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) { process->last_error = 267u; return 0; }
    }
#else
    {
        int kind = xxemul_host_path_kind(host);
        if (!kind) { process->last_error = errno == EACCES ? 5u : 3u; return 0; }
        if (kind != 2) { process->last_error = 267u; return 0; }
    }
#endif
    /* The redirected host may live under a private journal outside the drive.
     * Confinement and the guest-visible suffix always use the original path. */
    suffix = xxemul_host_path_relative(root, original);
    if (!suffix) {
        process->last_error = 5u; return 0;
    }
    suffix_length = strlen(suffix);
    if (suffix_length > sizeof(normalized) - 4u) { process->last_error = 206u; return 0; }
    memcpy(normalized, "C:\\", 4u);
    normalized[0] = drive;
    for (i = 0u; i < suffix_length; ++i) {
        char character = suffix[i];
        normalized[3u + i] = character == '/' ? '\\' : character;
    }
    normalized[3u + suffix_length] = 0;
    length = win_path_to_utf16(normalized, NULL, 0u);
    if (length == SIZE_MAX || !win_write_path(process, process->runtime_base + 0x18c00u, normalized, 1024u, 1) ||
        !win_store(process, descriptor, 2u, length * 2u) ||
        !win_store(process, descriptor + 2u, 2u, (length + 1u) * 2u) ||
        !win_store(process, descriptor + (width == 8u ? 8u : 4u), width, process->runtime_base + 0x18c00u)) {
        process->last_error = 998u; return 0;
    }
    memcpy(process->guest_directory, normalized, suffix_length + 4u);
    return 1;
}

static int win_environment_text(xxemul_windows *process, uint64_t address, int wide, char *out, size_t capacity)
{
    if (!address) { process->last_error = 87u; return 0; }
    win_path_read status = win_guest_path_read(process, address, out, capacity, wide, 1);
    if (status == WIN_PATH_OK) return 1;
    process->last_error = win_path_error(status, 206u);
    return 0;
}

static xxemul_status win_environment_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    char key[WIN_ENV_MAX_BYTES], value[WIN_ENV_MAX_BYTES];
    int wide = win_suffix(name, "W");
    size_t offset = 0u, length;
    *result = 0u;
    if (!win_environment_text(process, arg[0], wide, key, sizeof(key))) return XXEMUL_STATUS_OK;
    if (!key[0] || win_environment_separator(key)) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    if (win_prefix(name, "SetEnvironmentVariable")) {
        xxemul_status status;
        if (arg[1] && !win_environment_text(process, arg[1], wide, value, sizeof(value))) return XXEMUL_STATUS_OK;
        status = xxemul_windows_set_environment(process, key, arg[1] ? value : NULL);
        if (status == XXEMUL_STATUS_OK) *result = 1u;
        else process->last_error = status == XXEMUL_STATUS_OUT_OF_MEMORY ? 8u : 998u;
        return XXEMUL_STATUS_OK;
    }
    while (offset + 1u < process->environment_size && process->environment_data[offset]) {
        const char *entry = process->environment_data + offset;
        if (win_environment_match(entry, key)) {
            const char *contents = entry + strlen(key) + 1u;
            length = wide ? win_path_to_utf16(contents, NULL, 0u) : win_path_to_ansi(contents, NULL, 0u);
            if (length == SIZE_MAX) { process->last_error = 1113u; return XXEMUL_STATUS_OK; }
            if ((uint32_t)arg[2] <= length) { *result = length + 1u; return XXEMUL_STATUS_OK; }
            if (!arg[1] || !win_memory_span(process, arg[1], (length + 1u) * (wide ? 2u : 1u))) {
                process->last_error = 998u; return XXEMUL_STATUS_OK;
            }
            if (!win_write_path(process, arg[1], contents, length + 1u, wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = length;
            if (!length) process->last_error = 0u;
            return XXEMUL_STATUS_OK;
        }
        offset += strlen(entry) + 1u;
    }
    process->last_error = 203u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_current_directory_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    int wide = win_suffix(name, "W");
    size_t length;
    char directory[1024];
    *result = 0u;
    if (win_prefix(name, "SetCurrentDirectory")) {
        win_path_read status = win_guest_path_text(process, arg[0], directory, sizeof(directory), wide);
        if (status != WIN_PATH_OK) {
            process->last_error = win_path_error(status, 206u);
            return XXEMUL_STATUS_OK;
        }
        *result = win_set_guest_directory(process, directory) ? 1u : 0u;
        return XXEMUL_STATUS_OK;
    }
    length = wide ? win_path_to_utf16(process->guest_directory, NULL, 0u) : win_path_to_ansi(process->guest_directory, NULL, 0u);
    if (length == SIZE_MAX) { process->last_error = 1113u; return XXEMUL_STATUS_OK; }
    if ((uint32_t)arg[0] <= length) { *result = length + 1u; return XXEMUL_STATUS_OK; }
    if (!arg[1] || !win_memory_span(process, arg[1], (length + 1u) * (wide ? 2u : 1u))) {
        process->last_error = 998u; return XXEMUL_STATUS_OK;
    }
    if (!win_write_path(process, arg[1], process->guest_directory, length + 1u, wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = length;
    return XXEMUL_STATUS_OK;
}

static size_t win_write_truncated_path(xxemul_windows *process, uint64_t output, const char *path, size_t capacity, int wide)
{
    uint8_t encoded[2048u * 2u];
    size_t unit = wide ? 2u : 1u;
    size_t length = wide ? win_path_to_utf16(path, encoded, sizeof(encoded) / 2u) :
                           win_path_to_ansi(path, (char *)encoded, sizeof(encoded));
    if (!output || !capacity || length == SIZE_MAX) return SIZE_MAX;
    size_t copied = length < capacity ? length : capacity - 1u;
    memset(encoded + copied * unit, 0, unit);
    if (!win_write(process, output, encoded, (copied + 1u) * unit)) return SIZE_MAX;
    return length;
}

static uint32_t win_drive_mask(xxemul_windows *process);

static xxemul_status win_query_dos_device(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    uint8_t output[(26u * 3u + 1u) * 2u] = {0};
    char device[32];
    int wide = win_suffix(name, "W");
    size_t units = 0u, width = wide ? 2u : 1u;
    uint32_t mask = win_drive_mask(process);
    *result = 0u;
    if (arg[0]) {
        if (!win_environment_text(process, arg[0], wide, device, sizeof(device))) return XXEMUL_STATUS_OK;
        unsigned drive = (unsigned)toupper((unsigned char)device[0]) - 'A';
        if (drive >= 26u || device[1] != ':' || device[2] || !(mask & (UINT32_C(1) << drive))) {
            process->last_error = 2u;
            return XXEMUL_STATUS_OK;
        }
        /* Drive letter mappings belong to the guest's object namespace. */
        int length = snprintf(device, sizeof(device), "\\Device\\HarddiskVolume%u", drive + 1u);
        for (int i = 0; i < length; ++i) output[units++ * width] = (uint8_t)device[i];
        ++units;
    } else {
        for (unsigned drive = 0u; drive < 26u; ++drive) {
            if (!(mask & (UINT32_C(1) << drive))) continue;
            output[units++ * width] = (uint8_t)('A' + drive);
            output[units++ * width] = ':';
            ++units;
        }
    }
    ++units; /* Final empty string of the MULTI_SZ. */
    if ((uint32_t)arg[2] < units) process->last_error = 122u;
    else if (!arg[1] || !win_write(process, arg[1], output, units * width)) process->last_error = 998u;
    else *result = units;
    return XXEMUL_STATUS_OK;
}

#define WIN_FULL_PATH_CAPACITY 32768u

static int win_full_path_separator(uint16_t c)
{
    return c == '\\' || c == '/';
}

static uint16_t win_full_path_drive(uint16_t c)
{
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return c >= 'A' && c <= 'Z' ? c : 0u;
}

static size_t win_full_path_normalize(const char *directory, const uint16_t *input, size_t count,
                                      uint16_t *output, size_t *file_part)
{
    uint16_t cwd_drive = win_full_path_drive((uint8_t)directory[0]);
    uint16_t drive = win_full_path_drive(input[0]);
    size_t i = 0u, length = 0u, root = 3u, root_components = 0u;
    int use_current_directory = 1;

    if (!cwd_drive) cwd_drive = 'C';
    if (count >= 2u && input[1] == ':' && drive) {
        i = 2u;
        if (i < count && win_full_path_separator(input[i])) {
            drive = input[0];
            use_current_directory = 0;
        } else {
            use_current_directory = drive == cwd_drive;
        }
    } else if (win_full_path_separator(input[0])) {
        drive = cwd_drive;
        use_current_directory = 0;
        i = 1u;
        if (count >= 2u && win_full_path_separator(input[1])) {
            output[length++] = '\\';
            output[length++] = '\\';
            root = i = 2u;
            root_components = 2u;
            if (count >= 4u && (input[2] == '.' || input[2] == '?') && win_full_path_separator(input[3])) {
                output[length++] = input[2];
                output[length++] = '\\';
                root = i = 4u;
                root_components = 0u;
                if (count >= 7u && win_full_path_drive(input[4]) && input[5] == ':' &&
                    win_full_path_separator(input[6])) {
                    output[length++] = input[4];
                    output[length++] = ':';
                    output[length++] = '\\';
                    root = i = 7u;
                }
            }
        }
    }
    if (!length && use_current_directory && directory[0]) {
        uint8_t encoded[sizeof(((xxemul_windows *)0)->guest_directory) * 2u];
        length = win_path_to_utf16(directory, encoded, sizeof(encoded) / 2u);
        if (length == SIZE_MAX) return 0u;
        for (size_t j = 0u; j < length; ++j) output[j] = win_le16(encoded + j * 2u);
    }
    if (!length) {
        output[length++] = drive ? drive : cwd_drive;
        output[length++] = ':';
        output[length++] = '\\';
    }
    while (i < count) {
        size_t start, size;
        while (i < count && win_full_path_separator(input[i])) ++i;
        if (i == count) break;
        start = i;
        while (i < count && !win_full_path_separator(input[i])) ++i;
        size = i - start;
        if (!root_components) {
            if (size == 1u && input[start] == '.') continue;
            if (size == 2u && input[start] == '.' && input[start + 1u] == '.') {
                while (length > root && output[length - 1u] != '\\') --length;
                if (length > root) --length;
                continue;
            }
            if (i == count) {
                while (size && (input[start + size - 1u] == ' ' || input[start + size - 1u] == '.')) --size;
                if (!size) continue;
            } else if (size > 1u && input[i - 1u] == '.' && input[i - 2u] != '.') {
                --size;
            }
        }
        if (output[length - 1u] != '\\') {
            if (length == WIN_FULL_PATH_CAPACITY - 1u) return 0u;
            output[length++] = '\\';
        }
        if (size >= WIN_FULL_PATH_CAPACITY - length) return 0u;
        memcpy(output + length, input + start, size * sizeof(*output));
        length += size;
        if (root_components) {
            root = length;
            --root_components;
        }
    }
    if (win_full_path_separator(input[count - 1u]) && output[length - 1u] != '\\') {
        if (length == WIN_FULL_PATH_CAPACITY - 1u) return 0u;
        output[length++] = '\\';
    }
    output[length] = 0u;
    if (length > root && output[length - 1u] != '\\') {
        *file_part = length;
        while (*file_part > root && output[*file_part - 1u] != '\\') --*file_part;
    }
    return length;
}

static xxemul_status win_full_path_name_call(xxemul_windows *process, const char *name,
                                           const uint64_t *arg, uint64_t *result)
{
    unsigned width = win_suffix(name, "W") ? 2u : 1u;
    unsigned word_size = win_word_size(process->emulator);
    uint32_t capacity = (uint32_t)arg[1];
    size_t count = 0u, length = 0u, file_part = 0u, i;
    uint16_t *input, *output;
    xxemul_status status = XXEMUL_STATUS_OK;

    *result = 0u;
    if (!arg[0]) {
        process->last_error = 123u;
        return XXEMUL_STATUS_OK;
    }
    input = (uint16_t *)malloc(2u * WIN_FULL_PATH_CAPACITY * sizeof(*input));
    if (!input) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    output = input + WIN_FULL_PATH_CAPACITY;
    for (; count < WIN_FULL_PATH_CAPACITY; ++count) {
        uint64_t unit, offset = count * width;
        if (arg[0] > UINT64_MAX - offset || !win_load(process, arg[0] + offset, width, &unit)) {
            process->last_error = 998u;
            goto done;
        }
        if (!unit) break;
        input[count] = width == 2u ? (uint16_t)unit : win_reg_ansi((uint8_t)unit);
    }
    if (count == WIN_FULL_PATH_CAPACITY) {
        process->last_error = 206u;
        goto done;
    }
    while (count && input[count - 1u] == ' ') --count;
    if (count) length = win_full_path_normalize(process->guest_directory, input, count, output, &file_part);
    if (!length) {
        if (width == 2u && arg[3] && win_memory_span(process, arg[3], word_size))
            win_store(process, arg[3], word_size, 0u);
        process->last_error = count ? 206u : 123u;
        goto done;
    }
    if (width == 1u) {
        size_t ansi_length = 0u, ansi_part = 0u;
        for (i = 0u; i < length; ++i) {
            uint16_t unit = output[i];
            if (i == file_part) ansi_part = ansi_length;
            if (unit >= 0xd800u && unit <= 0xdbffu && i + 1u < length &&
                output[i + 1u] >= 0xdc00u && output[i + 1u] <= 0xdfffu) ++i;
            output[ansi_length++] = win_reg_unansi(unit);
        }
        output[ansi_length] = 0u;
        length = ansi_length;
        file_part = ansi_part;
    }
    if (capacity <= length) {
        if (width == 2u) {
            if (capacity && arg[2] && win_memory_span(process, arg[2], width))
                win_store(process, arg[2], width, 0u);
            if (arg[3] && win_memory_span(process, arg[3], word_size))
                win_store(process, arg[3], word_size, 0u);
        }
        *result = length + 1u;
        goto done;
    }
    if (!arg[2] || !win_memory_span(process, arg[2], (length + 1u) * width) ||
        (arg[3] && !win_memory_span(process, arg[3], word_size))) {
        process->last_error = 998u;
        goto done;
    }
    for (i = 0u; i <= length; ++i) {
        if (!win_store(process, arg[2] + i * width, width, output[i])) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto done;
        }
    }
    if (arg[3] && !win_store(process, arg[3], word_size, file_part ? arg[2] + file_part * width : 0u)) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto done;
    }
    *result = length;

done:
    free(input);
    return status;
}

/* A name that could be an alternate one: 8.3, without spaces. */
static int win_path_name_short(const char *name, size_t length)
{
    size_t stem = 0u, extension = 0u;
    int dot = 0;
    if (!length || name[0] == '.') return 0;
    for (size_t i = 0u; i < length; ++i) {
        if (name[i] == '.' ? dot++ : name[i] == ' ' || (uint8_t)name[i] >= 0x80u) return 0;
        if (name[i] != '.') ++*(dot ? &extension : &stem);
    }
    return stem <= 8u && extension <= 3u;
}

static uint32_t win_query_file_attributes(xxemul_windows *process, const char *guest, uint8_t data[36], int extended);

/* GetLongPathName and GetShortPathName. Windows keeps the spelling, and only
 * the long name of an entry that has a short name replaces what might be one. */
static xxemul_status win_path_name_call(xxemul_windows *process, const uint64_t *arg, int longer, int wide, uint64_t *result)
{
    const unsigned width = wide ? 2u : 1u;
    const uint32_t before = process->last_error;
    char text[2048], output[4096], host[WIN_HOST_PATH_CAPACITY];
    uint8_t attributes[36];
    size_t used = 0u, start = 0u;
    unsigned port;
    *result = 0u;
    if (!arg[0]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    const win_path_read read = win_guest_path_text(process, arg[0], text, sizeof(text), wide);
    const int bare = !strncmp(text, "\\\\?\\", 4u);
    uint32_t error = read != WIN_PATH_OK ? win_path_error(read, 206u) : !text[0] ? 3u : strpbrk(text + (bare ? 4 : 0), "*?<>|\"") ? 123u : 0u;
    if (!error && !win_module_file_at(process, text, NULL, 0u) && !win_guest_device_at(process, text, &port))
        error = win_query_file_attributes(process, text, attributes, 0);
    if (error) {
        process->last_error = error;
        return XXEMUL_STATUS_OK;
    }
    if (bare) start = 4u;
    memcpy(output, text, start);
    used = start;
    for (size_t at = start;; ++at) {
        const char separator = text[at];
        if (separator && separator != '\\' && separator != '/') continue;
        const char *name = text + start;
        size_t length = at - start;
        char found[1024];
        if (longer && win_path_name_short(name, length)) {
            text[at] = 0;
            if (!strchr(name, ':') && win_guest_path(process, text, host, sizeof(host)) && win_host_real_name(host, found, sizeof(found))) {
                name = found;
                length = strlen(found);
            }
            text[at] = separator;
        }
        if (used + length + 2u > sizeof(output)) {
            process->last_error = 206u;
            return XXEMUL_STATUS_OK;
        }
        memcpy(output + used, name, length);
        used += length;
        output[used] = separator;
        if (!separator) break;
        ++used;
        start = at + 1u;
    }
    process->last_error = before;
    /* Count and store in the units of the caller. */
    size_t count = 0u;
    for (int store = 0; store < 2; ++store) {
        count = 0u;
        for (size_t i = 0u; i < used;) {
            uint32_t scalar;
            const size_t size = win_path_decode_scalar(output + i, used - i, &scalar);
            uint16_t units[2] = {(uint16_t)scalar, 0u};
            i += size ? size : 1u;
            const unsigned parts = wide && scalar > 0xffffu ? 2u : 1u;
            if (parts == 2u) {
                units[0] = (uint16_t)(0xd7c0u + (scalar >> 10u));
                units[1] = (uint16_t)(0xdc00u | (scalar & 0x3ffu));
            } else if (!wide) units[0] = scalar <= 0xffffu ? win_reg_unansi((uint16_t)scalar) : '?';
            for (unsigned part = 0u; part < parts; ++part, ++count)
                if (store && !win_store(process, arg[1] + count * width, width, units[part])) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (store) break;
        if ((uint32_t)arg[2] <= count) {
            *result = count + 1u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[1]) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
    }
    if (!win_store(process, arg[1] + count * width, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = count;
    return XXEMUL_STATUS_OK;
}
