/* SPDX-License-Identifier: MIT */

static uint32_t win_registry_enum_key(xxemul_windows *process, const win_registry *registry, const uint64_t *arg, int wide)
{
    int parent = win_reg_key_for_handle(process, arg[0], 8u); /* KEY_ENUMERATE_SUB_KEYS */
    if (parent < 0) return win_reg_handle_error(parent);
    if (!arg[2] || !arg[3] || arg[4] || (arg[5] && !arg[6])) return 87u;

    uint32_t index = (uint32_t)arg[1];
    size_t slot = WIN_REG_ROOTS;
    for (; slot < registry->key_count; ++slot) {
        if (registry->keys[slot].parent != (uint32_t)parent) continue;
        if (!index) break;
        --index;
    }
    if (slot == registry->key_count) return 259u; /* ERROR_NO_MORE_ITEMS */

    uint64_t capacity, class_capacity = 0u;
    if (!win_load(process, arg[3], 4u, &capacity) || (arg[6] && !win_load(process, arg[6], 4u, &class_capacity))) return 998u;
    uint8_t width = wide ? 2u : 1u;
    const uint16_t *subkey = registry->keys[slot].name;
    size_t length = 0u;
    while (subkey[length]) ++length;
    if (capacity <= length || (arg[5] && !class_capacity)) return 234u; /* ERROR_MORE_DATA */

    uint8_t bytes[WIN_REG_NAME * 2u];
    for (size_t i = 0u; i <= length; ++i) {
        if (wide) win_put16(bytes + i * 2u, subkey[i]);
        else bytes[i] = win_reg_unansi(subkey[i]);
    }
    if (!win_memory_span(process, arg[2], (length + 1u) * width) ||
        (arg[5] && !win_memory_span(process, arg[5], width)) || (arg[7] && !win_memory_span(process, arg[7], 8u))) return 998u;
    if (!win_write(process, arg[2], bytes, (length + 1u) * width) || !win_store(process, arg[3], 4u, length) ||
        (arg[5] && !win_store(process, arg[5], width, 0u)) || (arg[6] && !win_store(process, arg[6], 4u, 0u)) ||
        (arg[7] && !win_store(process, arg[7], 8u, 0u))) return 998u;
    return 0u;
}
