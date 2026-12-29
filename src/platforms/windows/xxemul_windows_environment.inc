/* Process-local environment and virtual CWD. Included after the path/CP1252
 * helpers; no host process environment or host chdir is used. */
static int win_set_guest_directory(xxemul_windows *process, const char *guest)
{
    char host[2048], original[2048], root[2048], normalized[1024], drive = 'C';
    const char *mounted;
    size_t root_length, suffix_length, i, length;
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
        DWORD attributes = GetFileAttributesA(host);
        if (attributes == INVALID_FILE_ATTRIBUTES) { process->last_error = GetLastError(); return 0; }
        if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) { process->last_error = 267u; return 0; }
    }
#else
    {
        struct stat attributes;
        if (stat(host, &attributes)) { process->last_error = errno == EACCES ? 5u : 3u; return 0; }
        if (!S_ISDIR(attributes.st_mode)) { process->last_error = 267u; return 0; }
    }
#endif
    root_length = strlen(root);
    while (root_length > 1u && root[root_length - 1u] == '/') --root_length;
    /* The redirected host may live under a private journal outside the drive.
     * Confinement and the guest-visible suffix always use the original path. */
    if (strncmp(original, root, root_length) || (original[root_length] && original[root_length] != '/')) {
        process->last_error = 5u; return 0;
    }
    suffix_length = strlen(original + root_length);
    if (suffix_length && original[root_length] == '/') --suffix_length;
    if (suffix_length > sizeof(normalized) - 4u) { process->last_error = 206u; return 0; }
    memcpy(normalized, "C:\\", 4u);
    normalized[0] = drive;
    for (i = 0u; i < suffix_length; ++i) {
        char character = original[root_length + 1u + i];
        normalized[3u + i] = character == '/' ? '\\' : character;
    }
    normalized[3u + suffix_length] = 0;
    length = strlen(normalized);
    if (!win_write_wide(process, process->runtime_base + 0x18c00u, normalized, 1024u) ||
        !win_store(process, descriptor, 2u, length * 2u) ||
        !win_store(process, descriptor + 2u, 2u, (length + 1u) * 2u) ||
        !win_store(process, descriptor + (width == 8u ? 8u : 4u), width, process->runtime_base + 0x18c00u)) {
        process->last_error = 998u; return 0;
    }
    memcpy(process->guest_directory, normalized, length + 1u);
    return 1;
}

/* The existing environment block uses the modeled ANSI code page (1252).
 * Unrepresentable Unicode fails explicitly rather than silently changing it. */
static int win_environment_text(xxemul_windows *process, uint64_t address, int wide, char *out, size_t capacity)
{
    size_t i;
    if (!address) { process->last_error = 87u; return 0; }
    for (i = 0u; i < capacity; ++i) {
        uint64_t value;
        uint8_t encoded;
        if (address > UINT64_MAX - i * (wide ? 2u : 1u) ||
            !win_load(process, address + i * (wide ? 2u : 1u), wide ? 2u : 1u, &value)) {
            process->last_error = 998u; return 0;
        }
        encoded = wide ? win_reg_unansi((uint16_t)value) : (uint8_t)value;
        if (wide && win_reg_ansi(encoded) != value) { process->last_error = 1113u; return 0; }
        out[i] = (char)encoded;
        if (!value) return 1;
    }
    process->last_error = 206u;
    return 0;
}

static xxemul_status win_environment_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    char key[WIN_ENV_MAX_BYTES], value[WIN_ENV_MAX_BYTES];
    int wide = win_suffix(name, "W");
    size_t offset = 0u, length, i;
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
            length = strlen(contents);
            if ((uint32_t)arg[2] <= length) { *result = length + 1u; return XXEMUL_STATUS_OK; }
            if (!arg[1] || !win_memory_span(process, arg[1], (length + 1u) * (wide ? 2u : 1u))) {
                process->last_error = 998u; return XXEMUL_STATUS_OK;
            }
            if (wide) {
                for (i = 0u; i <= length; ++i)
                    if (!win_store(process, arg[1] + i * 2u, 2u, win_reg_ansi((uint8_t)contents[i]))) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (!win_write(process, arg[1], contents, length + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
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
    size_t length = strlen(process->guest_directory);
    char directory[1024];
    *result = 0u;
    if (win_prefix(name, "SetCurrentDirectory")) {
        if (!arg[0] || !win_guest_string(process, arg[0], directory, sizeof(directory), wide)) {
            process->last_error = arg[0] ? 998u : 87u; return XXEMUL_STATUS_OK;
        }
        *result = win_set_guest_directory(process, directory) ? 1u : 0u;
        return XXEMUL_STATUS_OK;
    }
    if ((uint32_t)arg[0] <= length) { *result = length + 1u; return XXEMUL_STATUS_OK; }
    if (!arg[1] || !win_memory_span(process, arg[1], (length + 1u) * (wide ? 2u : 1u))) {
        process->last_error = 998u; return XXEMUL_STATUS_OK;
    }
    if (wide) {
        if (!win_write_wide(process, arg[1], process->guest_directory, length + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (!win_write(process, arg[1], process->guest_directory, length + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = length;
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
        while (directory[length]) {
            output[length] = win_reg_ansi((uint8_t)directory[length]);
            ++length;
        }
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
        if (!win_store(process, arg[2] + i * width, width, width == 2u ? output[i] : win_reg_unansi(output[i]))) {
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

