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

static uint32_t win_registry_value_output(xxemul_windows *process, const win_reg_value *value, int wide,
                                          uint64_t type, uint64_t data, uint64_t size)
{
    size_t required = value->size;
    int convert = !wide && (value->type == 1u || value->type == 2u || value->type == 7u);
    uint64_t capacity = 0u;
    if (convert) required /= 2u;
    if (data && !size) return 87u;
    if ((type && !win_memory_span(process, type, 4u)) || (size && !win_memory_span(process, size, 4u))) return 998u;
    if (size && !win_load(process, size, 4u, &capacity)) return 998u;
    if (data && capacity >= required && !win_memory_span(process, data, required)) return 998u;
    if (type) (void)win_store(process, type, 4u, value->type);
    if (size) (void)win_store(process, size, 4u, required);
    if (!data) return 0u;
    if (capacity < required) return 234u;
    if (convert) {
        for (size_t i = 0u; i < required; ++i) (void)win_store(process, data + i, 1u, win_reg_unansi(win_le16(value->data + i * 2u)));
    } else if (required) (void)win_write(process, data, value->data, required);
    return 0u;
}

static size_t win_reg_name_units(const uint16_t *name)
{
    size_t units = 0u;
    while (name[units]) ++units;
    return units;
}

static uint32_t win_registry_enum_value(xxemul_windows *process, const win_registry *registry, const uint64_t *arg, int wide)
{
    int key = win_reg_key_for_handle(process, arg[0], 1u);
    if (key < 0) return win_reg_handle_error(key);
    if (!arg[2] || !arg[3] || arg[4] || (arg[6] && !arg[7])) return 87u;
    uint32_t index = (uint32_t)arg[1];
    for (size_t i = 0u; i < registry->value_count; ++i) {
        const win_reg_value *v = &registry->values[i];
        if (v->key != (uint32_t)key) continue;
        if (index) {
            --index;
            continue;
        }
        uint64_t capacity;
        if (!win_load(process, arg[3], 4u, &capacity)) return 998u;
        size_t length = win_reg_name_units(v->name);
        if (capacity <= length) return 234u;
        uint8_t bytes[WIN_REG_NAME * 2u];
        for (size_t j = 0u; j <= length; ++j) {
            if (wide) win_put16(bytes + j * 2u, v->name[j]);
            else bytes[j] = win_reg_unansi(v->name[j]);
        }
        if (!win_write(process, arg[2], bytes, (length + 1u) * (wide ? 2u : 1u)) ||
            !win_store(process, arg[3], 4u, length)) return 998u;
        return win_registry_value_output(process, v, wide, arg[5], arg[6], arg[7]);
    }
    return 259u; /* ERROR_NO_MORE_ITEMS */
}

static uint32_t win_registry_query_info(xxemul_windows *process, const win_registry *registry, const uint64_t *arg, int wide)
{
    int key = win_reg_key_for_handle(process, arg[0], 1u);
    if (key < 0) return win_reg_handle_error(key);
    if (arg[3] || (arg[1] && !arg[2])) return 87u;
    /* The guest registry stores no class, security descriptor or timestamp. */
    uint64_t values[12] = {0};
    for (size_t i = WIN_REG_ROOTS; i < registry->key_count; ++i) {
        const win_reg_key *child = &registry->keys[i];
        if (child->parent != (uint32_t)key) continue;
        size_t length = win_reg_name_units(child->name);
        ++values[4];
        if (length > values[5]) values[5] = length;
    }
    for (size_t i = 0u; i < registry->value_count; ++i) {
        const win_reg_value *v = &registry->values[i];
        if (v->key != (uint32_t)key) continue;
        size_t length = win_reg_name_units(v->name);
        ++values[7];
        if (length > values[8]) values[8] = length;
        if (v->size > values[9]) values[9] = v->size;
    }
    if (arg[1]) {
        uint64_t capacity;
        if (!win_load(process, arg[2], 4u, &capacity)) return 998u;
        if (!capacity) return 234u;
        if (!win_store(process, arg[1], wide ? 2u : 1u, 0u)) return 998u;
    }
    for (unsigned i = 2u; i < 12u; ++i) {
        if (arg[i] && !win_store(process, arg[i], i == 11u ? 8u : 4u, values[i])) return 998u;
    }
    return 0u;
}

static uint32_t win_registry_delete_value(xxemul_windows *owner, size_t slot)
{
    win_registry *registry = &owner->registry;
    if (slot == registry->value_count) return 2u;
    win_reg_value *value = &registry->values[slot];
    win_reg_value saved = *value;
    size_t tail = --registry->value_count - slot;
    memmove(value, value + 1, tail * sizeof(*value));
    registry->bytes -= saved.size;
    if (owner->registry_file && !registry->keys[saved.key].volatile_key) {
        uint32_t error = win_registry_commit(owner, registry);
        if (error) {
            memmove(value + 1, value, tail * sizeof(*value));
            *value = saved;
            ++registry->value_count;
            registry->bytes += saved.size;
            return error;
        }
    }
    memset(&registry->values[registry->value_count], 0, sizeof(*value));
    free(saved.data);
    return 0u;
}
