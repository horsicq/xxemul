/* ACCEL is six bytes on both guest ABIs, with one padding byte after fVirt. */
static int win_accelerator_call(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result, xxemul_status *status)
{
    int create = win_equal(name, "CreateAcceleratorTableA") || win_equal(name, "CreateAcceleratorTableW");
    int copy = win_equal(name, "CopyAcceleratorTableA") || win_equal(name, "CopyAcceleratorTableW");
    int translate = win_equal(name, "TranslateAcceleratorA") || win_equal(name, "TranslateAcceleratorW");
    if (!create && !copy && !translate && !win_equal(name, "DestroyAcceleratorTable")) return 0;
    if (create) {
        uint32_t count = (uint32_t)a[1];
        if (!a[0] || !count || count > 32767u) { p->last_error = 87u; return 1; }
        uint64_t handle = win_gui_new(p, WIN_GUI_ACCELERATOR, 0u);
        win_gui_object *table = win_gui_at(p, handle);
        if (!table) { p->last_error = 8u; return 1; }
        table->resource_size = count * 6u;
        table->resource = win_heap_alloc(p, table->resource_size);
        if (!table->resource) { memset(table, 0, sizeof(*table)); p->last_error = 8u; return 1; }
        win_allocation *storage = win_find_allocation(p, table->resource);
        storage->heap_owner = UINT64_MAX;
        if (!win_read(p, a[0], win_host_bytes(p, table->resource, table->resource_size), table->resource_size)) {
            win_allocation_release(p, storage);
            memset(table, 0, sizeof(*table));
            goto fault;
        }
        *result = handle;
        return 1;
    }
    win_gui_object *table = win_gui_at(p, a[translate ? 1 : 0]);
    if (!table || table->kind != WIN_GUI_ACCELERATOR) { p->last_error = 1403u; return 1; }
    uint32_t count = table->resource_size / 6u;
    const uint8_t *keys = win_host_bytes(p, table->resource, table->resource_size);
    if (!keys) goto fault;
    if (copy) {
        if (a[1]) {
            if ((int32_t)a[2] <= 0) return 1;
            if ((uint32_t)a[2] < count) count = (uint32_t)a[2];
            if (!win_write(p, a[1], keys, count * 6u)) goto fault;
        }
        *result = count;
    } else if (translate) {
        win_gui_object *window = win_hwnd_at(p, a[0]);
        uint8_t width = win_word_size(p->emulator);
        uint64_t message, key, flags;
        if (!window || window->destroying || (window->style & 0x08000000u)) return 1;
        if (!win_load(p, a[2] + width, 4u, &message) || !win_load(p, a[2] + 2u * width, width, &key) ||
            !win_load(p, a[2] + 3u * width, width, &flags)) goto fault;
        int vk = message == 0x100u || message == 0x104u;
        if (!vk && message != 0x102u && message != 0x106u) return 1;
        unsigned modifiers = (win_device_key_down(p, 0x10u) ? 4u : 0u) |
            (win_device_key_down(p, 0x11u) ? 8u : 0u) |
            ((flags & 0x20000000u) || win_device_key_down(p, 0x12u) ? 16u : 0u);
        for (unsigned i = 0u; i < count; ++i) {
            const uint8_t *entry = keys + i * 6u;
            if ((entry[0] & 1u) != (unsigned)vk || win_le16(entry + 2u) != key ||
                ((entry[0] ^ modifiers) & (vk ? 28u : 16u))) continue;
            win_window_frame *frame = win_window_request(p, a[0], 3u);
            if (frame) {
                frame->message = 0x111u; /* WM_COMMAND */
                frame->wparam = 0x10000u | win_le16(entry + 4u);
                frame->fixed_result = 1u;
                frame->result = 1u;
            }
            break;
        }
    } else {
        win_allocation *storage = win_find_allocation(p, table->resource);
        if (storage) win_allocation_release(p, storage);
        memset(table, 0, sizeof(*table));
        *result = 1u;
    }
    return 1;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}
