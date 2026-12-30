/* SPDX-License-Identifier: MIT */

enum { WIN_INF_LINE_LIMIT = 16384, WIN_INF_FILE_LIMIT = 1024 * 1024, WIN_INF_DIRECTORY_LIMIT = 64 };

typedef struct win_setup_inf_line {
    char *section, *key, *fields;
} win_setup_inf_line;

typedef struct win_setup_inf_directory {
    uint32_t id;
    char *path;
} win_setup_inf_directory;

struct win_setup_inf {
    char *data;
    win_setup_inf_line *lines;
    uint32_t count, handle;
    char source_directory[2048];
    char system_directory[24], driver_directory[32];
    win_setup_inf *appended;
    win_setup_inf_directory directories[WIN_INF_DIRECTORY_LIMIT];
};

static void win_setup_inf_destroy(win_setup_inf *inf)
{
    if (!inf) return;
    win_setup_inf_destroy(inf->appended);
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) free(inf->directories[i].path);
    free(inf->lines);
    free(inf->data);
    free(inf);
}

static char *win_setup_inf_trim(char *start)
{
    while (*start == ' ' || *start == '\t') ++start;
    size_t size = strlen(start);
    while (size && (start[size - 1u] == ' ' || start[size - 1u] == '\t' || start[size - 1u] == '\r')) start[--size] = 0;
    return start;
}

static int win_setup_inf_parse(win_setup_inf *inf, unsigned *error_line)
{
    char *section = NULL;
    char *at = inf->data;
    unsigned line = 0u;
    while (at && *at) {
        ++line;
        char *next = strchr(at, '\n');
        if (next) *next++ = 0;
        char *key_end = NULL;
        int quoted = 0;
        for (char *it = at; *it; ++it) {
            if (*it == '"') quoted = !quoted;
            if (!quoted && *it == ';') { *it = 0; break; }
            if (!quoted && *it == '=' && !key_end) key_end = it;
        }
        char *raw = win_setup_inf_trim(at);
        at = next;
        if (!*raw) continue;
        if (*raw == '[') {
            size_t size = strlen(raw);
            if (size < 3u || raw[size - 1u] != ']') goto malformed;
            raw[size - 1u] = 0;
            section = win_setup_inf_trim(raw + 1u);
            continue;
        }
        if (!section || inf->count >= WIN_INF_LINE_LIMIT) goto malformed;
        win_setup_inf_line *item = &inf->lines[inf->count++];
        item->section = section;
        item->fields = raw;
        if (key_end) {
            *key_end = 0;
            item->key = win_setup_inf_trim(raw);
            item->fields = win_setup_inf_trim(key_end + 1u);
        }
    }
    return 1;
malformed:
    *error_line = line;
    return 0;
}

static win_setup_inf *win_setup_inf_at(xxemul_windows *process, uint64_t handle, size_t *slot)
{
    for (size_t i = 0u; i < WIN_SETUP_INF_FILES; ++i) {
        win_setup_inf *inf = process->setup_inf[i];
        if (inf && inf->handle == handle) { if (slot) *slot = i; return inf; }
    }
    return NULL;
}

static int win_setup_inf_field(const win_setup_inf_line *line, uint32_t field, char *out, size_t capacity);

static int win_setup_inf_decode(char **data, size_t size)
{
    uint8_t *bytes = (uint8_t *)*data;
    char *utf8;
    int decoded;
    if (size >= 2u && ((bytes[0] == 0xffu && bytes[1] == 0xfeu) || (bytes[0] == 0xfeu && bytes[1] == 0xffu))) {
        if (size % 2u) return 0;
        int big_endian = bytes[0] == 0xfeu;
        size_t count = size / 2u - 1u, used = 0u;
        uint16_t *units = malloc((count + 1u) * sizeof(*units));
        if (!units) return 0;
        for (; used < count; ++used) {
            const uint8_t *input = bytes + 2u + used * 2u;
            units[used] = big_endian ? (uint16_t)(((uint16_t)input[0] << 8u) | input[1]) : win_le16(input);
            if (!units[used]) break;
        }
        utf8 = used == count ? malloc(count * 3u + 1u) : NULL;
        decoded = utf8 && win_path_from_utf16(units, count, utf8, count * 3u + 1u);
        free(units);
    } else {
        if (memchr(bytes, 0, size)) return 0;
        if (size >= 3u && bytes[0] == 0xefu && bytes[1] == 0xbbu && bytes[2] == 0xbfu) {
            memmove(bytes, bytes + 3u, size - 2u);
            return 1;
        }
        utf8 = malloc(size * 3u + 1u);
        decoded = utf8 && win_path_from_ansi(*data, utf8, size * 3u + 1u);
    }
    if (decoded) {
        free(*data);
        *data = utf8;
        return 1;
    }
    free(utf8);
    return 0;
}

static win_setup_inf *win_setup_inf_load(xxemul_windows *process, const char *guest, unsigned *error_line)
{
    char path[WIN_HOST_PATH_CAPACITY];
    char resolved_guest[2048];
    if (!win_copy(resolved_guest, sizeof(resolved_guest), guest)) { process->last_error = 206u; return NULL; }
    xx_io_device *file = NULL;
    if (!strpbrk(guest, "\\/:")) {
        const char *const locations[] = {"C:\\Windows\\Inf", win_system_directory(process)};
        for (size_t i = 0u; i < sizeof(locations) / sizeof(*locations); ++i) {
            char full[2048];
            int length = snprintf(full, sizeof(full), "%s\\%s", locations[i], guest);
            if (length >= 0 && (size_t)length < sizeof(full) && win_guest_path(process, full, path, sizeof(path)))
                file = xxemul_host_file_open(path, "rb");
            if (file) {
                (void)win_copy(resolved_guest, sizeof(resolved_guest), full);
                break;
            }
        }
    }
    if (!file) {
        if (!win_guest_path(process, guest, path, sizeof(path))) { process->last_error = 3u; return NULL; }
        file = xxemul_host_file_open(path, "rb");
    }
    if (!file) { process->last_error = 2u; return NULL; }
    int64_t size = xx_io_size(file);
    win_setup_inf *inf = NULL;
    process->last_error = 13u;
    if (size > 0 && size <= WIN_INF_FILE_LIMIT) {
        inf = calloc(1u, sizeof(*inf));
        if (inf) {
            inf->data = calloc((size_t)size + 1u, 1u);
            inf->lines = calloc(WIN_INF_LINE_LIMIT, sizeof(*inf->lines));
        }
        if (!inf || !inf->data || !inf->lines) process->last_error = 8u;
        else if (xx_io_read(file, inf->data, (size_t)size) == (ssize_t)size && win_setup_inf_decode(&inf->data, (size_t)size) &&
                 win_setup_inf_parse(inf, error_line)) process->last_error = 0u;
    }
    xx_io_close(file);
    if (!process->last_error) {
        char *end = resolved_guest + strlen(resolved_guest);
        while (end > resolved_guest && end[-1] != '\\' && end[-1] != '/') --end;
        *end = 0;
        (void)win_copy(inf->source_directory, sizeof(inf->source_directory), resolved_guest);
        (void)win_copy(inf->system_directory, sizeof(inf->system_directory), win_system_directory(process));
        (void)snprintf(inf->driver_directory, sizeof(inf->driver_directory), "%s\\drivers", inf->system_directory);
        return inf;
    }
    win_setup_inf_destroy(inf);
    return NULL;
}

static xxemul_status win_setup_inf_open(xxemul_windows *process, const uint64_t *args, int wide, uint64_t *result)
{
    char guest[1024], class_name[256] = {0};
    *result = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
    if (args[3] && !win_store(process, args[3], 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!args[0] || !((uint32_t)args[2] & 3u) || ((uint32_t)args[2] & ~3u)) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    win_path_read read = win_guest_path_text(process, args[0], guest, sizeof(guest), wide);
    if (read == WIN_PATH_OK && args[1]) read = win_guest_path_text(process, args[1], class_name, sizeof(class_name), wide);
    if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
    size_t slot = 0u;
    while (slot < WIN_SETUP_INF_FILES && process->setup_inf[slot]) ++slot;
    if (slot == WIN_SETUP_INF_FILES || process->setup_inf_sequence == 0x00ffffffu) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
    unsigned error_line = 0u;
    win_setup_inf *inf = win_setup_inf_load(process, guest, &error_line);
    if (inf && args[1]) {
        int matches = 0;
        for (uint32_t i = 0u; i < inf->count; ++i) {
            const win_setup_inf_line *line = &inf->lines[i];
            if (!line->key) continue;
            if (((args[2] & 2u) && win_equal(line->section, "Version") && win_equal(line->key, "Class")) ||
                ((args[2] & 1u) && win_equal(line->section, "Identification") && win_equal(line->key, "OptionType"))) {
                char value[256];
                if (win_setup_inf_field(line, 1u, value, sizeof(value)) && win_equal(value, class_name)) { matches = 1; break; }
            }
        }
        if (!matches) {
            win_setup_inf_destroy(inf);
            process->last_error = 0xe0000201u;
            return XXEMUL_STATUS_OK;
        }
    }
    if (inf) {
        inf->handle = 0x68000000u + ++process->setup_inf_sequence;
        process->setup_inf[slot] = inf;
        *result = inf->handle;
    }
    if (error_line && args[3] && !win_store(process, args[3], 4u, error_line)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static win_setup_inf *win_setup_inf_context(xxemul_windows *process, uint64_t address, uint32_t *index)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t handle, line;
    if (!address || !win_memory_span(process, address, width * 2u + 8u) || !win_load(process, address, width, &handle) ||
        !win_load(process, address + width * 2u + 4u, 4u, &line)) return NULL;
    win_setup_inf *inf = win_setup_inf_at(process, handle, NULL);
    if (!inf || line >= inf->count) return NULL;
    *index = (uint32_t)line;
    return inf;
}

static int win_setup_inf_write_context(xxemul_windows *process, uint64_t address, const win_setup_inf *inf, uint32_t index)
{
    uint8_t width = win_word_size(process->emulator);
    if (!address || !win_memory_span(process, address, width * 2u + 8u)) return 0;
    return win_store(process, address, width, inf->handle) && win_store(process, address + width, width, inf->handle) &&
           win_store(process, address + width * 2u, 4u, 0u) && win_store(process, address + width * 2u + 4u, 4u, index);
}

static int win_setup_inf_next_field(const char **cursor, char *out, size_t capacity, int split)
{
    const char *at = *cursor;
    if (!at) return 0;
    int quoted = 0;
    size_t written = 0u, extent = 0u;
    for (; *at; ++at) {
        char c = *at;
        if (split && !quoted && c == ',') break;
        if (c == '"') {
            if (!quoted || at[1] != '"') { quoted = !quoted; continue; }
            ++at;
        }
        int significant = quoted || (c != ' ' && c != '\t');
        if (significant || written) {
            if (written + 1u >= capacity) return 0;
            out[written++] = c;
            if (significant) extent = written;
        }
    }
    out[extent] = 0;
    *cursor = *at ? at + 1u : NULL;
    return 1;
}

static int win_setup_inf_field(const win_setup_inf_line *line, uint32_t field, char *out, size_t capacity)
{
    const char *cursor = field ? line->fields : line->key;
    do {
        if (!win_setup_inf_next_field(&cursor, out, capacity, field != 0u)) return 0;
    } while (field > 1u && --field);
    return 1;
}

static const char *win_setup_inf_dirid(const win_setup_inf *inf, const char *token)
{
    if (win_equal(token, "10")) return "C:\\Windows";
    if (win_equal(token, "11")) return inf->system_directory;
    if (win_equal(token, "12")) return inf->driver_directory;
    if (win_equal(token, "17")) return "C:\\Windows\\Inf";
    if (win_equal(token, "24") || win_equal(token, "30")) return "C:\\";
    if (*token < '0' || *token > '9') return NULL;
    char *end;
    unsigned long long id = strtoull(token, &end, 10);
    if (*end || id < 32768u || id > UINT32_MAX) return NULL;
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i)
        if (inf->directories[i].id == id) return inf->directories[i].path;
    return NULL;
}

static int win_setup_inf_expand(const win_setup_inf *inf, const char *source, char *out, size_t capacity)
{
    size_t written = 0u;
    for (const char *cursor = source; *cursor;) {
        const char *value = cursor;
        size_t length = 1u;
        char replacement[4096];
        if (*cursor == '%') {
            const char *end = strchr(cursor + 1u, '%');
            if (end == cursor + 1u) ++cursor;
            else if (end && (size_t)(end - cursor) < 128u) {
                char token[128];
                size_t token_length = (size_t)(end - cursor - 1u);
                memcpy(token, cursor + 1u, token_length);
                token[token_length] = 0;
                const char *resolved = win_setup_inf_dirid(inf, token);
                for (uint32_t i = 0u; !resolved && i < inf->count; ++i) {
                    const win_setup_inf_line *line = &inf->lines[i];
                    if (line->key && win_equal(line->section, "Strings") && win_equal(line->key, token) &&
                        win_setup_inf_field(line, 1u, replacement, sizeof(replacement))) resolved = replacement;
                }
                if (resolved) {
                    value = resolved;
                    length = strlen(resolved);
                    if (length && resolved[length - 1u] == '\\' && end[1] == '\\') --length;
                    cursor = end;
                }
            }
        }
        if (length >= capacity - written) return 0;
        memcpy(out + written, value, length);
        written += length;
        ++cursor;
    }
    out[written] = 0;
    return 1;
}

static xxemul_status win_setup_inf_string(xxemul_windows *process, const char *value, const uint64_t *args, uint64_t *result)
{
    size_t size = win_path_to_ansi(value, NULL, 0u) + 1u;
    if (args[2] && !win_store(process, args[2], 4u, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (args[0]) {
        if ((uint32_t)args[1] < size) { process->last_error = 122u; return XXEMUL_STATUS_OK; }
        if (!win_write_path(process, args[0], value, size, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_setup_inf_line_text(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const win_setup_inf_line *line = NULL;
    const win_setup_inf *inf;
    if (args[0]) {
        uint32_t index;
        inf = win_setup_inf_context(process, args[0], &index);
        if (!inf) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
        line = &inf->lines[index];
    } else {
        inf = win_setup_inf_at(process, args[1], NULL);
        char section[256], key[256];
        if (!inf) { process->last_error = 6u; return XXEMUL_STATUS_OK; }
        if (!args[2] || !args[3]) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
        win_path_read read = win_guest_path_text(process, args[2], section, sizeof(section), 0);
        if (read == WIN_PATH_OK) read = win_guest_path_text(process, args[3], key, sizeof(key), 0);
        if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
        for (uint32_t i = 0u; i < inf->count; ++i) {
            const win_setup_inf_line *candidate = &inf->lines[i];
            if (candidate->key && win_equal(candidate->section, section) && win_equal(candidate->key, key)) {
                line = candidate;
                break;
            }
        }
    }
    if (!line) { process->last_error = 0xe0000102u; return XXEMUL_STATUS_OK; }
    char text[4096] = {0};
    size_t used = 0u;
    const char *cursor = line->fields;
    while (cursor) {
        if (!win_setup_inf_next_field(&cursor, text + used, sizeof(text) - used, 1)) {
            process->last_error = 122u;
            return XXEMUL_STATUS_OK;
        }
        used += strlen(text + used);
        if (cursor) {
            if (used + 1u >= sizeof(text)) { process->last_error = 122u; return XXEMUL_STATUS_OK; }
            text[used++] = ',';
        }
    }
    char expanded[4096];
    if (!win_setup_inf_expand(inf, text, expanded, sizeof(expanded))) { process->last_error = 122u; return XXEMUL_STATUS_OK; }
    return win_setup_inf_string(process, expanded, args + 4u, result);
}

static xxemul_status win_setup_inf_append(xxemul_windows *process, const uint64_t *args, int wide, uint64_t *result)
{
    win_setup_inf *inf = win_setup_inf_at(process, args[1], NULL);
    if (!inf) { process->last_error = 6u; return XXEMUL_STATUS_OK; }
    if (args[2] && !win_store(process, args[2], 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    char guest[1024] = {0};
    if (args[0]) {
        win_path_read read = win_guest_path_text(process, args[0], guest, sizeof(guest), wide);
        if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
    } else {
        for (uint32_t i = inf->count; i > 0u; --i) {
            const win_setup_inf_line *line = &inf->lines[i - 1u];
            if (line->key && win_equal(line->section, "Version") && win_equal(line->key, "LayoutFile")) {
                win_setup_inf_field(line, 1u, guest, sizeof(guest));
                break;
            }
        }
        if (!guest[0]) { process->last_error = 13u; return XXEMUL_STATUS_OK; }
    }
    win_setup_inf **next = &inf->appended;
    size_t appended_count = 0u;
    while (*next) { next = &(*next)->appended; ++appended_count; }
    if (appended_count >= WIN_SETUP_INF_FILES) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
    unsigned error_line = 0u;
    win_setup_inf *additional = win_setup_inf_load(process, guest, &error_line);
    if (!additional) {
        if (error_line && args[2] && !win_store(process, args[2], 4u, error_line)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (additional->count > WIN_INF_LINE_LIMIT - inf->count) {
        win_setup_inf_destroy(additional);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    memcpy(inf->lines + inf->count, additional->lines, sizeof(*inf->lines) * additional->count);
    inf->count += additional->count;
    free(additional->lines);
    additional->lines = NULL;
    *next = additional;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_setup_inf_set_directory(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    win_setup_inf *inf = win_setup_inf_at(process, args[0], NULL);
    if (!inf) { process->last_error = 6u; return XXEMUL_STATUS_OK; }
    uint32_t id = (uint32_t)args[1];
    if (!id) {
        for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) free(inf->directories[i].path);
        memset(inf->directories, 0, sizeof(inf->directories));
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (id < 32768u || id == 65535u || id == UINT32_MAX) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    win_setup_inf_directory *slot = NULL;
    for (size_t i = 0u; i < WIN_INF_DIRECTORY_LIMIT; ++i) {
        win_setup_inf_directory *item = &inf->directories[i];
        if (item->id == id) { slot = item; break; }
        if (!slot && !item->id) slot = item;
    }
    if (args[2]) {
        char path[WIN_HOST_PATH_CAPACITY];
        if (!slot) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
        win_path_read read = win_guest_path_text(process, args[2], path, sizeof(path), 0);
        if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
        size_t length = strlen(path) + 1u;
        char *replacement = malloc(length);
        if (!replacement) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
        memcpy(replacement, path, length);
        free(slot->path);
        *slot = (win_setup_inf_directory){id, replacement};
    } else if (slot && slot->id == id) {
        free(slot->path);
        memset(slot, 0, sizeof(*slot));
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_setup_inf_call(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result)
{
    if (win_equal(name, "SetupOpenInfFileA") || win_equal(name, "SetupOpenInfFileW"))
        return win_setup_inf_open(process, args, win_suffix(name, "W"), result);
    if (win_equal(name, "SetupOpenAppendInfFileA") || win_equal(name, "SetupOpenAppendInfFileW"))
        return win_setup_inf_append(process, args, win_suffix(name, "W"), result);
    if (win_equal(name, "SetupGetLineTextA")) return win_setup_inf_line_text(process, args, result);
    if (win_equal(name, "SetupSetDirectoryIdA")) return win_setup_inf_set_directory(process, args, result);
    if (win_equal(name, "SetupCloseInfFile")) {
        size_t slot;
        win_setup_inf *inf = win_setup_inf_at(process, args[0], &slot);
        if (inf) { process->setup_inf[slot] = NULL; win_setup_inf_destroy(inf); }
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SetupFindFirstLineA") || win_equal(name, "SetupGetLineCountA") || win_equal(name, "SetupGetLineByIndexA")) {
        win_setup_inf *inf = win_setup_inf_at(process, args[0], NULL);
        int count_only = win_equal(name, "SetupGetLineCountA");
        int by_index = win_equal(name, "SetupGetLineByIndexA");
        char section[256], key[256] = {0};
        if (count_only) *result = UINT32_MAX;
        if (!inf) { process->last_error = 6u; return XXEMUL_STATUS_OK; }
        win_path_read read = win_guest_path_text(process, args[1], section, sizeof(section), 0);
        if (read == WIN_PATH_OK && !count_only && !by_index && args[2]) read = win_guest_path_text(process, args[2], key, sizeof(key), 0);
        if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
        uint32_t count = 0u;
        for (uint32_t i = 0u; i < inf->count; ++i) {
            const win_setup_inf_line *line = &inf->lines[i];
            if (!win_equal(section, line->section)) continue;
            if (count_only) ++count;
            else if (by_index ? count++ == (uint32_t)args[2] : (!args[2] || (line->key && win_equal(line->key, key)))) {
                if (!win_setup_inf_write_context(process, args[3], inf, i)) return XXEMUL_STATUS_ADDRESS_FAULT;
                *result = 1u;
                return XXEMUL_STATUS_OK;
            }
        }
        if (count_only && count) *result = count;
        else process->last_error = 0xe0000102u;
        return XXEMUL_STATUS_OK;
    }
    uint32_t index;
    win_setup_inf *inf = win_setup_inf_context(process, args[0], &index);
    if (!inf) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    const win_setup_inf_line *line = &inf->lines[index];
    if (win_equal(name, "SetupFindNextLine")) {
        for (uint32_t i = index + 1u; i < inf->count; ++i) {
            if (!win_equal(inf->lines[i].section, line->section)) continue;
            if (!win_setup_inf_write_context(process, args[1], inf, i)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        process->last_error = 0xe0000102u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SetupGetStringFieldA")) {
        char field[4096], expanded[4096];
        if (!win_setup_inf_field(line, (uint32_t)args[1], field, sizeof(field))) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
        if (!win_setup_inf_expand(inf, field, expanded, sizeof(expanded))) { process->last_error = 122u; return XXEMUL_STATUS_OK; }
        return win_setup_inf_string(process, expanded, args + 2u, result);
    }
    return XXEMUL_STATUS_OK;
}
