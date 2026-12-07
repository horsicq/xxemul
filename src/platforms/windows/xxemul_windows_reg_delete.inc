/* SPDX-License-Identifier: MIT */

static void win_registry_unlink_handles(xxemul_windows *process, uint32_t target, int shared)
{
    for (size_t i = 0u; i < WIN_REG_HANDLES; ++i) {
        win_reg_handle *handle = &process->registry_handles[i];
        if (!handle->id || handle->key == UINT32_MAX) continue;
        /* RegCloseKey can still close handles to a deleted key. All other
         * operations on those handles return ERROR_KEY_DELETED. */
        if (handle->key == target) handle->key = UINT32_MAX;
        else if (handle->key > target) --handle->key;
    }
    if (shared) {
        for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) {
            win_child_process *child = &process->children[i];
            if (child->active) win_registry_unlink_handles(child->emulator->windows, target, 1);
        }
    }
}

static uint32_t win_registry_delete_key(xxemul_windows *process, xxemul_windows *owner, const uint64_t *arg, int wide)
{
    win_registry *registry = &owner->registry;
    uint16_t path[WIN_REG_PATH];
    int key = win_reg_key_for_handle(process, arg[0], 0u);
    if (key < 0) return win_reg_handle_error(key);
    uint32_t error = win_reg_name(process, arg[1], wide, path, WIN_REG_PATH, 0);
    if (error) return error;
    if (!path[0]) return 87u;
    error = win_registry_find_path(registry, path, 0, 0, &key);
    if (error) return error;
    uint32_t target = (uint32_t)key;
    for (size_t i = WIN_REG_ROOTS; i < registry->key_count; ++i)
        if (registry->keys[i].parent == target) return 5u;

    /* Preserve current indexes and value ownership until persistent writes
     * succeed. Compact the new view because Registry.ini uses dense IDs. */
    win_registry *updated = (win_registry *)malloc(sizeof(*updated));
    if (!updated) return 8u;
    *updated = *registry;
    --updated->key_count;
    memmove(updated->keys + target, updated->keys + target + 1u, (updated->key_count - target) * sizeof(updated->keys[0]));
    for (size_t i = target; i < updated->key_count; ++i)
        if (updated->keys[i].parent > target) --updated->keys[i].parent;
    updated->value_count = 0u;
    for (size_t i = 0u; i < registry->value_count; ++i) {
        const win_reg_value *entry = &registry->values[i];
        if (entry->key == target) {
            updated->bytes -= entry->size;
            continue;
        }
        win_reg_value *kept = &updated->values[updated->value_count++];
        *kept = *entry;
        if (kept->key > target) --kept->key;
    }
    memset(updated->values + updated->value_count, 0, (registry->value_count - updated->value_count) * sizeof(updated->values[0]));

    if (owner->registry_file && !registry->keys[target].volatile_key) error = win_registry_commit(owner, updated);
    if (!error) {
        for (size_t i = 0u; i < registry->value_count; ++i)
            if (registry->values[i].key == target) free(registry->values[i].data);
        *registry = *updated;
        win_registry_unlink_handles(owner, target, owner->registry_shared);
    }
    free(updated);
    return error;
}
