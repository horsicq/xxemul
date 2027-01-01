/* SPDX-License-Identifier: MIT */

static void win_registry_remap_handles(xxemul_windows *process, const uint32_t *map, int shared)
{
    for (size_t i = 0u; i < WIN_REG_HANDLES; ++i) {
        win_reg_handle *handle = &process->registry_handles[i];
        if (!handle->id || handle->key == UINT32_MAX) continue;
        /* RegCloseKey still accepts a handle to a deleted key. */
        handle->key = map[handle->key];
    }
    if (shared) {
        for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) {
            win_child_process *child = &process->children[i];
            if (child->active) win_registry_remap_handles(child->emulator->windows, map, 1);
        }
    }
}

static uint32_t win_registry_delete_key(xxemul_windows *process, xxemul_windows *owner, const uint64_t *arg, int wide, int tree)
{
    win_registry *registry = &owner->registry;
    uint16_t path[WIN_REG_PATH];
    uint32_t map[WIN_REG_KEYS];
    int key = win_reg_key_for_handle(process, arg[0], tree ? 0x10009u : 0u);
    if (key < 0) return win_reg_handle_error(key);
    uint32_t error = win_reg_name(process, arg[1], wide, path, WIN_REG_PATH, tree);
    if (error) return error;
    if (!path[0] && !tree) return 87u;
    error = win_registry_find_path(registry, path, 0, 0, &key);
    if (error) return error;
    uint32_t target = (uint32_t)key;

    /* Both creation and INI loading place parents before children. Build
     * dense IDs in one pass. A null subkey clears the opened key in place. */
    uint32_t count = 0u;
    for (size_t i = 0u; i < registry->key_count; ++i) {
        int remove = i == target && path[0];
        if (i >= WIN_REG_ROOTS) {
            uint32_t parent = registry->keys[i].parent;
            if (parent == target && !tree) return 5u;
            if (parent == target || map[parent] == UINT32_MAX) remove = 1;
        }
        map[i] = remove ? UINT32_MAX : count++;
    }

    /* Preserve current indexes and value ownership until persistent writes
     * succeed. Compact the entire tree in a single transaction. */
    win_registry *updated = (win_registry *)calloc(1u, sizeof(*updated));
    if (!updated) return 8u;
    updated->key_count = count;
    for (size_t i = 0u; i < registry->key_count; ++i) {
        if (map[i] == UINT32_MAX) continue;
        win_reg_key *kept = &updated->keys[map[i]];
        *kept = registry->keys[i];
        if (i >= WIN_REG_ROOTS) kept->parent = map[kept->parent];
    }
    for (size_t i = 0u; i < registry->value_count; ++i) {
        const win_reg_value *entry = &registry->values[i];
        if (entry->key == target || map[entry->key] == UINT32_MAX) continue;
        win_reg_value *kept = &updated->values[updated->value_count++];
        *kept = *entry;
        kept->key = map[entry->key];
        updated->bytes += kept->size;
    }
    if (owner->registry_file && !registry->keys[target].volatile_key) error = win_registry_commit(owner, updated);
    if (!error) {
        for (size_t i = 0u; i < registry->value_count; ++i) {
            const win_reg_value *entry = &registry->values[i];
            if (entry->key == target || map[entry->key] == UINT32_MAX) free(entry->data);
        }
        *registry = *updated;
        win_registry_remap_handles(owner, map, win_registry_one(owner));
    }
    free(updated);
    return error;
}
