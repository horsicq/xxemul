/* SPDX-License-Identifier: MIT */

enum { WIN_SETUP_PROFILE = 2, WIN_SETUP_REGISTRY = 4, WIN_SETUP_TEMP = 4096 };

static int win_setup_inf_read_values(const win_setup_inf *inf, const win_setup_inf_line *line, char values[][WIN_SETUP_TEMP],
                                     size_t capacity, size_t *count)
{
    const char *cursor = line->fields;
    *count = 0u;
    while (cursor && *count < capacity) {
        char raw[WIN_SETUP_TEMP];
        if (!win_setup_inf_next_field(&cursor, raw, sizeof(raw), 1) ||
            !win_setup_inf_expand(inf, raw, values[*count], WIN_SETUP_TEMP)) return 0;
        ++*count;
    }
    return 1;
}

static uint64_t win_setup_registry_root(const char *text, uint64_t relative)
{
    static const char *const names[] = {"HKCR", "HKCU", "HKLM", "HKU"};
    for (size_t i = 0u; i < sizeof(names) / sizeof(*names); ++i)
        if (win_equal(text, names[i])) return UINT32_C(0x80000000) + i;
    return win_equal(text, "HKR") ? relative : 0u;
}

static uint32_t win_setup_inf_addreg(xxemul_windows *process, const win_setup_inf *inf, const win_setup_inf_line *line,
                                     uint64_t relative, uint64_t scratch)
{
    char values[5][WIN_SETUP_TEMP] = {{0}};
    size_t count;
    if (!win_setup_inf_read_values(inf, line, values, 5u, &count) || !count) return 13u;
    uint64_t root = win_setup_registry_root(values[0], relative);
    if (!root) return 87u;
    char *end;
    unsigned long long parsed = strtoull(values[3], &end, 0);
    if (*end || parsed > UINT32_MAX) return 13u;
    uint32_t flags = (uint32_t)parsed, type;
    switch (flags & UINT32_C(0xffff0001)) {
    case 0u: type = 1u; break;
    case 0x20000u: type = 2u; break;
    case 0x10001u: type = 4u; break;
    default: return 120u;
    }
    if ((flags & 0xffffu) & ~0x4033u) return 120u;
    uint64_t key = 0u, path = scratch, name = scratch + WIN_SETUP_TEMP, data = name + WIN_SETUP_TEMP;
    uint64_t key_out = data + WIN_SETUP_TEMP;
    uint8_t width = win_word_size(process->emulator);
    if (!win_write_path(process, path, values[1], WIN_SETUP_TEMP, 0) ||
        !win_write_path(process, name, values[2], WIN_SETUP_TEMP, 0)) return 998u;
    uint32_t error;
    if (flags & 0x20u) {
        uint64_t args[] = {root, path, 0u, 3u, key_out};
        error = win_registry_call(process, "RegOpenKeyExA", args);
        if (error == 2u) return 0u;
    } else {
        uint64_t args[] = {root, path, 0u, 0u, 0u, 3u, 0u, key_out, 0u};
        error = win_registry_call(process, "RegCreateKeyExA", args);
    }
    if (error) return error;
    if (!win_load(process, key_out, width, &key)) return 998u;
    if (count > 2u && !(flags & 0x10u)) {
        uint64_t query_args[] = {key, name, 0u, 0u, 0u, 0u};
        uint32_t query = (flags & 0x22u) ? win_registry_call(process, "RegQueryValueExA", query_args) : 0u;
        int should_write = !((flags & 2u) && query == 0u) && !((flags & 0x20u) && query == 2u);
        if (query && query != 2u) error = query;
        else if (should_write) {
            size_t bytes = win_path_to_ansi(values[4], NULL, 0u) + 1u;
            if (type == 4u) {
                unsigned long long value = strtoull(values[4], &end, 0);
                if (*end || value > UINT32_MAX) error = 13u;
                else if (!win_store(process, data, 4u, value)) error = 998u;
                bytes = 4u;
            } else if (!win_write_path(process, data, values[4], WIN_SETUP_TEMP, 0)) error = 998u;
            if (!error) {
                uint64_t args[] = {key, name, 0u, type, data, bytes};
                error = win_registry_call(process, "RegSetValueExA", args);
            }
        }
    }
    uint64_t close_args[] = {key};
    (void)win_registry_call(process, "RegCloseKey", close_args);
    return error;
}

static char *win_setup_ini_key(char *entry)
{
    char *value = strchr(entry, '=');
    if (!value && entry[0] == '"') {
        char *end = strchr(entry + 1u, '"');
        if (end && end[1] == ',') value = end + 1u;
    }
    if (value) *value++ = 0;
    return value;
}

static uint32_t win_setup_ini_value(xxemul_windows *process, uint64_t filename, uint64_t section, const char *key,
                                    const char *value, uint64_t key_addr, uint64_t value_addr)
{
    if (!win_write_path(process, key_addr, key, WIN_SETUP_TEMP, 1) ||
        (value && !win_write_path(process, value_addr, value, WIN_SETUP_TEMP, 1))) return 998u;
    uint64_t args[] = {section, key_addr, value ? value_addr : 0u, filename}, result = 0u;
    xxemul_status status = win_private_profile_write(process, args, 1, &result);
    if (status == XXEMUL_STATUS_OUT_OF_MEMORY) return 8u;
    if (status != XXEMUL_STATUS_OK) return 998u;
    return result ? 0u : (process->last_error ? process->last_error : 5u);
}

static uint32_t win_setup_inf_update_ini(xxemul_windows *process, const win_setup_inf *inf, const win_setup_inf_line *line,
                                         uint64_t scratch)
{
    char values[5][WIN_SETUP_TEMP] = {{0}}, filename[1024];
    size_t count;
    if (!win_setup_inf_read_values(inf, line, values, 5u, &count) || count < 2u || !values[0][0] || !values[1][0]) return 13u;
    if (values[4][0] && !win_equal(values[4], "0")) return 120u;
    if (strpbrk(values[0], "\\/:")) {
        if (!win_copy(filename, sizeof(filename), values[0])) return 206u;
    } else {
        int size = snprintf(filename, sizeof(filename), "C:\\Windows\\%s", values[0]);
        if (size < 0 || (size_t)size >= sizeof(filename)) return 206u;
    }
    uint64_t section = scratch + 2u * WIN_SETUP_TEMP, key = section + 2u * WIN_SETUP_TEMP, value = key + 2u * WIN_SETUP_TEMP;
    if (!win_write_path(process, scratch, filename, WIN_SETUP_TEMP, 1) ||
        !win_write_path(process, section, values[1], WIN_SETUP_TEMP, 1)) return 998u;
    (void)win_setup_ini_key(values[2]);
    char *replacement = win_setup_ini_key(values[3]);
    if (strchr(values[2], '*')) return 120u;
    if (values[2][0] && !win_equal(values[2], values[3])) {
        uint32_t error = win_setup_ini_value(process, scratch, section, values[2], NULL, key, value);
        if (error) return error;
    }
    if (!values[3][0]) return 0u;
    return win_setup_ini_value(process, scratch, section, values[3], replacement ? replacement : "", key, value);
}

static uint32_t win_setup_inf_apply_settings(xxemul_windows *process, const win_setup_inf *inf, const char *section,
                                             uint32_t flags, uint64_t relative)
{
    if (!win_setup_inf_lookup(inf, section, NULL)) return 0xe0000101u;
    uint64_t scratch = win_heap_alloc(process, WIN_SETUP_TEMP * ((flags & WIN_SETUP_PROFILE) ? 8u : 4u));
    if (!scratch) return 8u;
    uint32_t error = 0u;
    for (uint32_t i = 0u; i < inf->count && !error; ++i) {
        const win_setup_inf_line *line = &inf->lines[i];
        if (!line->key || !win_equal(line->section, section)) continue;
        int registry = (flags & WIN_SETUP_REGISTRY) && win_equal(line->key, "AddReg");
        int profile = (flags & WIN_SETUP_PROFILE) && win_equal(line->key, "UpdateInis");
        if (((flags & WIN_SETUP_REGISTRY) && win_equal(line->key, "DelReg")) ||
            ((flags & WIN_SETUP_PROFILE) && win_equal(line->key, "UpdateIniFields"))) error = 120u;
        if (!registry && !profile) continue;
        const char *cursor = line->fields;
        while (cursor && !error) {
            char raw[256], group[256];
            if (!win_setup_inf_next_field(&cursor, raw, sizeof(raw), 1) || !win_setup_inf_expand(inf, raw, group, sizeof(group))) {
                error = 13u;
                break;
            }
            if (!win_setup_inf_lookup(inf, group, NULL)) { error = 0xe0000101u; break; }
            for (uint32_t j = 0u; j < inf->count && !error; ++j)
                if (win_equal(inf->lines[j].section, group))
                    error = registry ? win_setup_inf_addreg(process, inf, &inf->lines[j], relative, scratch) :
                                       win_setup_inf_update_ini(process, inf, &inf->lines[j], scratch);
        }
    }
    win_global_release(process, win_find_allocation(process, scratch));
    return error;
}
