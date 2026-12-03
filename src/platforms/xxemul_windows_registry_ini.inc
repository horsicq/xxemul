/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#define WIN_REG_INI_MAX (2u * WIN_REG_TOTAL + (WIN_REG_KEYS + WIN_REG_VALUES) * (5u * WIN_REG_NAME + 64u) + 128u)

static int win_registry_ini_key(uint32_t key, size_t count)
{
    return key < count && (key >= WIN_REG_ROOTS || key <= 3u || key == 5u);
}

static int win_registry_ini_plain(uint16_t c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

static int win_registry_ini_hex(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int win_registry_ini_number(const char **at, char separator, uint32_t *value)
{
    const char *p = *at;
    uint32_t number = 0u;
    if (*p < '0' || *p > '9') return 0;
    do {
        uint32_t digit = (uint32_t)(*p++ - '0');
        if (number > (UINT32_MAX - digit) / 10u) return 0;
        number = number * 10u + digit;
    } while (*p >= '0' && *p <= '9');
    if (*p != separator) return 0;
    *at = p + 1;
    *value = number;
    return 1;
}

static int win_registry_ini_name(const char **at, char separator, uint16_t *name)
{
    const char *p = *at;
    size_t count = 0u;
    while (*p && *p != separator) {
        uint16_t c = (uint8_t)*p++;
        if (count + 1u >= WIN_REG_NAME) return 0;
        if (c == '%') {
            c = 0u;
            for (unsigned nibble = 0u; nibble < 4u; ++nibble) {
                int digit = win_registry_ini_hex((uint8_t)*p);
                if (digit < 0) return 0;
                ++p;
                c = (uint16_t)((c << 4u) | (unsigned)digit);
            }
            if (!c) return 0;
        } else if (!win_registry_ini_plain(c)) return 0;
        name[count++] = c;
    }
    if (*p != separator) return 0;
    name[count] = 0u;
    *at = separator ? p + 1 : p;
    return 1;
}

static int win_registry_ini_key_name(const uint16_t *name)
{
    for (size_t i = 0u; i < WIN_REG_NAME; ++i) {
        if (name[i] == '\\') return 0;
        if (!name[i]) return i != 0u;
    }
    return 0;
}

static int win_registry_ini_value_name(const uint16_t *name)
{
    for (size_t i = 0u; i < WIN_REG_NAME; ++i)
        if (!name[i]) return 1;
    return 0;
}

static int win_registry_ini_key_exists(const win_registry *registry, size_t count, uint32_t parent, const uint16_t *name)
{
    for (size_t i = WIN_REG_ROOTS; i < count; ++i)
        if (registry->keys[i].parent == parent && win_reg_name_equal(registry->keys[i].name, name)) return 1;
    return 0;
}

static int win_registry_ini_value_exists(const win_registry *registry, size_t count, uint32_t key, const uint16_t *name)
{
    for (size_t i = 0u; i < count; ++i)
        if (registry->values[i].key == key && win_reg_name_equal(registry->values[i].name, name)) return 1;
    return 0;
}

static xxemul_status win_registry_ini_read_key(win_registry *registry, const char *line)
{
    uint32_t id, parent;
    if (registry->key_count == WIN_REG_KEYS || !win_registry_ini_number(&line, '=', &id) || id != registry->key_count ||
        !win_registry_ini_number(&line, ':', &parent) || !win_registry_ini_key(parent, registry->key_count)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_reg_key *key = &registry->keys[id];
    if (!win_registry_ini_name(&line, '\0', key->name) || !win_registry_ini_key_name(key->name) ||
        win_registry_ini_key_exists(registry, id, parent, key->name)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    key->parent = parent;
    key->volatile_key = 0u;
    ++registry->key_count;
    return XXEMUL_STATUS_OK;
}

static int win_registry_ini_string(uint32_t type)
{
    return type == 1u || type == 2u || type == 7u;
}

static xxemul_status win_registry_ini_read_value(win_registry *registry, const char *line)
{
    uint32_t id, key, type;
    if (registry->value_count == WIN_REG_VALUES || !win_registry_ini_number(&line, '=', &id) || id != registry->value_count ||
        !win_registry_ini_number(&line, ':', &key) || !win_registry_ini_key(key, registry->key_count) ||
        !win_registry_ini_number(&line, ':', &type)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_reg_value *value = &registry->values[id];
    if (!win_registry_ini_name(&line, ':', value->name) || win_registry_ini_value_exists(registry, id, key, value->name))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    size_t digits = strlen(line), size = digits / 2u;
    if ((digits & 1u) || size > WIN_REG_DATA || size > WIN_REG_TOTAL - registry->bytes ||
        (win_registry_ini_string(type) && (size & 1u))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    uint8_t *data = size ? malloc(size) : NULL;
    if (size && !data) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (size_t i = 0u; i < size; ++i) {
        int hi = win_registry_ini_hex((uint8_t)line[i * 2u]), lo = win_registry_ini_hex((uint8_t)line[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            free(data);
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        }
        data[i] = (uint8_t)((unsigned)hi << 4u | (unsigned)lo);
    }
    value->key = key;
    value->type = type;
    value->size = size;
    value->data = data;
    ++registry->value_count;
    registry->bytes += size;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_registry_read_ini(win_registry *registry, xx_io_device *file)
{
    static const char *const headers[] = {"[xxemul-registry]", "version=1", "[keys]", "[values]"};
    int64_t length = xx_io_total_size(file);
    if (length < 0) return XXEMUL_STATUS_IO_ERROR;
    if ((uint64_t)length > WIN_REG_INI_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!length) return XXEMUL_STATUS_OK;
    size_t size = (size_t)length;
    char *text = malloc(size + 1u);
    if (!text) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xxemul_status status = XXEMUL_STATUS_OK;
    for (size_t offset = 0u; offset < size;) {
        ssize_t got = xx_io_read(file, text + offset, size - offset);
        if (got <= 0) {
            status = XXEMUL_STATUS_IO_ERROR;
            break;
        }
        offset += (size_t)got;
    }
    if (status != XXEMUL_STATUS_OK || memchr(text, '\0', size)) {
        free(text);
        return status == XXEMUL_STATUS_OK ? XXEMUL_STATUS_INVALID_ARGUMENT : status;
    }
    text[size] = '\0';
    char *line = size >= 3u && !memcmp(text, "\xef\xbb\xbf", 3u) ? text + 3u : text;
    unsigned section = 0u;
    while (line && status == XXEMUL_STATUS_OK) {
        char *next = strchr(line, '\n');
        char *end = next ? next : text + size;
        if (end > line && end[-1] == '\r') end[-1] = '\0';
        if (next) *next++ = '\0';
        if (*line && *line != ';' && *line != '#') {
            if (section < 4u && !strcmp(line, headers[section])) ++section;
            else if (section == 3u) status = win_registry_ini_read_key(registry, line);
            else if (section == 4u) status = win_registry_ini_read_value(registry, line);
            else status = XXEMUL_STATUS_INVALID_ARGUMENT;
        }
        line = next;
    }
    free(text);
    if (status == XXEMUL_STATUS_OK && section != 4u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return status;
}

static int win_registry_ini_emit(xx_io_device *file, const char *bytes, size_t size)
{
    while (size) {
        ssize_t written = xx_io_write(file, bytes, size);
        if (written <= 0) return 0;
        bytes += (size_t)written;
        size -= (size_t)written;
    }
    return 1;
}

static const char win_registry_ini_digits[] = "0123456789abcdef";

static xxemul_status win_registry_ini_emit_name(xx_io_device *file, const uint16_t *name)
{
    char text[WIN_REG_NAME * 5u];
    size_t used = 0u;
    for (size_t i = 0u; i < WIN_REG_NAME; ++i) {
        uint16_t c = name[i];
        if (!c) return win_registry_ini_emit(file, text, used) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_IO_ERROR;
        if (win_registry_ini_plain(c)) text[used++] = (char)c;
        else {
            text[used++] = '%';
            for (unsigned nibble = 4u; nibble != 0u; --nibble)
                text[used++] = win_registry_ini_digits[(c >> ((nibble - 1u) * 4u)) & 15u];
        }
    }
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

static int win_registry_ini_emit_data(xx_io_device *file, const uint8_t *data, size_t size)
{
    char text[8192];
    for (size_t offset = 0u; offset < size;) {
        size_t count = size - offset < sizeof(text) / 2u ? size - offset : sizeof(text) / 2u;
        for (size_t i = 0u; i < count; ++i) {
            uint8_t byte = data[offset + i];
            text[i * 2u] = win_registry_ini_digits[byte >> 4u];
            text[i * 2u + 1u] = win_registry_ini_digits[byte & 15u];
        }
        if (!win_registry_ini_emit(file, text, count * 2u)) return 0;
        offset += count;
    }
    return 1;
}

static xxemul_status win_registry_write_ini(const win_registry *registry, xx_io_device *file)
{
    static const char keys_header[] = "[xxemul-registry]\nversion=1\n[keys]\n", values_header[] = "[values]\n";
    uint32_t ids[WIN_REG_KEYS], key_id = WIN_REG_ROOTS, value_id = 0u;
    size_t bytes = 0u;
    char prefix[64];
    if (registry->key_count < WIN_REG_ROOTS || registry->key_count > WIN_REG_KEYS || registry->value_count > WIN_REG_VALUES)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_registry_ini_emit(file, keys_header, sizeof(keys_header) - 1u)) return XXEMUL_STATUS_IO_ERROR;
    for (uint32_t i = 0u; i < WIN_REG_ROOTS; ++i) ids[i] = win_registry_ini_key(i, WIN_REG_ROOTS) ? i : UINT32_MAX;
    for (size_t i = WIN_REG_ROOTS; i < registry->key_count; ++i) {
        const win_reg_key *key = &registry->keys[i];
        if (!win_registry_ini_key(key->parent, i) || !win_registry_ini_key_name(key->name) ||
            win_registry_ini_key_exists(registry, i, key->parent, key->name)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        ids[i] = key->volatile_key || ids[key->parent] == UINT32_MAX ? UINT32_MAX : key_id++;
        if (ids[i] == UINT32_MAX) continue;
        int length = snprintf(prefix, sizeof(prefix), "%u=%u:", (unsigned)ids[i], (unsigned)ids[key->parent]);
        if (length < 0 || (size_t)length >= sizeof(prefix) || !win_registry_ini_emit(file, prefix, (size_t)length)) return XXEMUL_STATUS_IO_ERROR;
        xxemul_status status = win_registry_ini_emit_name(file, key->name);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!win_registry_ini_emit(file, "\n", 1u)) return XXEMUL_STATUS_IO_ERROR;
    }
    if (!win_registry_ini_emit(file, values_header, sizeof(values_header) - 1u)) return XXEMUL_STATUS_IO_ERROR;
    for (size_t i = 0u; i < registry->value_count; ++i) {
        const win_reg_value *value = &registry->values[i];
        if (!win_registry_ini_key(value->key, registry->key_count) || value->size > WIN_REG_DATA || value->size > WIN_REG_TOTAL - bytes ||
            (value->size && !value->data) || (win_registry_ini_string(value->type) && (value->size & 1u)) ||
            !win_registry_ini_value_name(value->name) || win_registry_ini_value_exists(registry, i, value->key, value->name))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        bytes += value->size;
        if (ids[value->key] == UINT32_MAX) continue;
        int length = snprintf(prefix, sizeof(prefix), "%u=%u:%u:", (unsigned)value_id++, (unsigned)ids[value->key], (unsigned)value->type);
        if (length < 0 || (size_t)length >= sizeof(prefix) || !win_registry_ini_emit(file, prefix, (size_t)length)) return XXEMUL_STATUS_IO_ERROR;
        xxemul_status status = win_registry_ini_emit_name(file, value->name);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!win_registry_ini_emit(file, ":", 1u) || !win_registry_ini_emit_data(file, value->data, value->size) ||
            !win_registry_ini_emit(file, "\n", 1u)) return XXEMUL_STATUS_IO_ERROR;
    }
    return XXEMUL_STATUS_OK;
}
