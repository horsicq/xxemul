/* SPDX-License-Identifier: MIT */

static const char *win_environment_lookup(const xxemul_windows *, const uint16_t *, size_t, int);

/* RegGetValue guarantees terminated strings even when RegSetValueEx stored
 * a missing terminator. Expand only guest variables, before ANSI conversion. */
static uint32_t win_reg_get_string(xxemul_windows *process, const win_reg_value *entry, int wide, int expand,
                                   uint8_t **data, size_t *size)
{
    size_t units = entry->size / 2u, used = 0u;
    size_t capacity = expand ? WIN_REG_DATA / 2u : units;
    uint8_t *out = (uint8_t *)malloc((capacity + 2u) * 2u);
    if (!out) return 8u;
    for (size_t i = 0u; i < units; ++i) {
        uint16_t ch = win_le16(entry->data + i * 2u);
        if (expand && !ch) break;
        if (expand && ch == '%') {
            uint16_t name[WIN_ENV_MAX_BYTES];
            size_t n = 0u;
            while (n < WIN_ENV_MAX_BYTES && i + 1u + n < units) {
                uint16_t c = win_le16(entry->data + (i + 1u + n) * 2u);
                if (!c || c == '%') break;
                name[n++] = c;
            }
            if (n && i + 1u + n < units && win_le16(entry->data + (i + 1u + n) * 2u) == '%') {
                const char *value = win_environment_lookup(process, name, n, 1);
                if (value) {
                    size_t count = win_path_to_utf16(value, out + used * 2u, capacity + 1u - used);
                    if (count == SIZE_MAX) { free(out); return 8u; }
                    used += count;
                    i += n + 1u;
                    continue;
                }
            }
        }
        if (used == capacity) { free(out); return 8u; }
        win_put16(out + 2u * used++, ch);
    }
    if (!used || win_le16(out + (used - 1u) * 2u)) win_put16(out + 2u * used++, 0u);
    if (entry->type == 7u && (used < 2u || win_le16(out + (used - 2u) * 2u))) win_put16(out + 2u * used++, 0u);
    if (!wide)
        for (size_t i = 0u; i < used; ++i) out[i] = win_reg_unansi(win_le16(out + i * 2u));
    *data = out;
    *size = used * (wide ? 2u : 1u);
    return 0u;
}

static uint32_t win_registry_get_value(xxemul_windows *process, win_registry *registry, const uint64_t *arg, int wide)
{
    const uint32_t flags = (uint32_t)arg[3], mask = flags & 0xffffu;
    uint16_t path[WIN_REG_PATH], name[WIN_REG_NAME];
    uint64_t capacity = 0u;
    uint8_t *converted = NULL;
    if (arg[5] && !arg[6]) return 87u;
    if (arg[6] && !win_load(process, arg[6], 4u, &capacity)) return 998u;
    if ((flags & ~UINT32_C(0x3003ffff)) || (flags & 0x30000u) == 0x30000u ||
        (mask == 4u && !(flags & 0x10000000u))) return 87u;

    int key = win_reg_key_for_handle(process, arg[0], 1u);
    uint32_t error = key < 0 ? win_reg_handle_error(key) : win_reg_name(process, arg[1], wide, path, WIN_REG_PATH, 1);
    if (!error) error = win_registry_find_path(registry, path, 0, 0, &key);
    if (!error) error = win_reg_name(process, arg[2], wide, name, WIN_REG_NAME, 1);
    if (!error) {
        error = 2u;
        for (size_t i = 0u; i < registry->value_count; ++i) {
            const win_reg_value *value = &registry->values[i];
            if (value->key != (uint32_t)key || !win_reg_name_equal(value->name, name)) continue;
            const int expand = value->type == 2u && !(flags & 0x10000000u);
            const uint32_t type = expand ? 1u : value->type;
            /* RRF type bits are consecutive only through REG_DWORD. */
            const uint32_t bit = type <= 4u ? 1u << type : type == 7u ? 32u : type == 11u ? 64u : 0u;
            size_t size = value->size;
            error = 0u;
            if (type == 1u || type == 2u || type == 7u) {
                error = win_reg_get_string(process, value, wide, expand, &converted, &size);
                if (error) break;
            }
            if ((arg[4] && !win_store(process, arg[4], 4u, type)) || (arg[6] && !win_store(process, arg[6], 4u, size))) error = 998u;
            else if (mask && mask != 0xffffu && !(mask & bit)) error = 1630u; /* ERROR_UNSUPPORTED_TYPE */
            else if (type == 3u && ((mask == 0x18u && size != 4u) || (mask == 0x48u && size != 8u))) error = 1629u;
            else if (arg[5] && capacity < size) error = 234u;
            else if (arg[5] && size && !win_write(process, arg[5], converted ? converted : value->data, size)) error = 998u;
            break;
        }
    }
    free(converted);
    if (error && arg[5] && (flags & 0x20000000u)) { /* RRF_ZEROONFAILURE */
        static const uint8_t zeros[256] = {0};
        if (capacity && !win_memory_span(process, arg[5], (size_t)capacity)) return 998u;
        for (uint64_t at = 0u; at < capacity; at += sizeof(zeros)) {
            size_t count = capacity - at < sizeof(zeros) ? (size_t)(capacity - at) : sizeof(zeros);
            if (!win_write(process, arg[5] + at, zeros, count)) return 998u;
        }
    }
    return error;
}
