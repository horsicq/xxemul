/* Shell drag-and-drop: build an HDROP in guest memory and post WM_DROPFILES to
 * the top-level window that registered DragAcceptFiles. The HDROP is an ordinary
 * heap allocation tagged WIN_DROP_HEAP_OWNER; the DragQueryFile and DragFinish
 * handlers in the shell32 dispatch read and release it. UTF-16 paths keep all
 * characters when a guest reads the DROPFILES memory directly. */

static win_gui_object *win_drop_target_window(xxemul_windows *process)
{
    win_gui_object *best = NULL;
    size_t index;
    for (index = 0u; index < WIN_GUI_OBJECTS; ++index) {
        win_gui_object *window = &process->gui_objects[index];
        if (!window->active || !window->visible || window->destroying) continue;
        if (window->kind != WIN_GUI_WINDOW && window->kind != WIN_GUI_DIALOG) continue;
        if (window->style & 0x40000000u) continue;      /* WS_CHILD: not a drop root */
        if (!(window->ex_style & 0x10u)) continue;       /* WS_EX_ACCEPTFILES */
        if (!best || window->generation > best->generation) best = window;
    }
    return best;
}

static uint64_t win_drop_build(xxemul_windows *process, int32_t x, int32_t y,
                               const char *const *paths, size_t count)
{
    uint64_t total = 20u + 2u; /* DROPFILES header + final list terminator */
    uint64_t hdrop, cursor;
    win_allocation *block;
    size_t i;
    for (i = 0u; i < count; ++i) {
        size_t length = paths[i] ? win_path_to_utf16(paths[i], NULL, 0u) : 0u;
        if (length == 0u || length > 0x7fffu) return 0u;
        total += ((uint64_t)length + 1u) * 2u;
        if (total > 0x100000u) return 0u; /* bound the list to 1 MiB */
    }
    hdrop = win_heap_alloc(process, total);
    if (!hdrop) return 0u;
    block = win_find_allocation(process, hdrop);
    if (block) block->heap_owner = WIN_DROP_HEAP_OWNER;
    if (!win_store(process, hdrop, 4u, 20u) ||                    /* pFiles */
        !win_store(process, hdrop + 4u, 4u, (uint32_t)x) ||       /* pt.x */
        !win_store(process, hdrop + 8u, 4u, (uint32_t)y) ||       /* pt.y */
        !win_store(process, hdrop + 12u, 4u, 0u) ||               /* fNC: client area */
        !win_store(process, hdrop + 16u, 4u, 1u)) {               /* fWide: UTF-16 */
        if (block) win_allocation_release(process, block);
        return 0u;
    }
    cursor = hdrop + 20u;
    for (i = 0u; i < count; ++i) {
        size_t units = win_path_to_utf16(paths[i], NULL, 0u) + 1u;
        if (!win_write_path(process, cursor, paths[i], units, 1)) {
            if (block) win_allocation_release(process, block);
            return 0u;
        }
        cursor += units * 2u;
    }
    if (!win_store(process, cursor, 2u, 0u)) { /* double-null terminator */
        if (block) win_allocation_release(process, block);
        return 0u;
    }
    return hdrop;
}

static size_t win_drop_copy_path(xxemul_windows *process, uint64_t address, size_t source_units, int source_wide,
                                 uint64_t out, size_t capacity, int wide)
{
    size_t length = 0u;
    size_t path_capacity = source_units * 3u + 1u;
    char *path = (char *)malloc(path_capacity);
    if (!path) return 0u;
    if (win_guest_path_text(process, address, path, path_capacity, source_wide) == WIN_PATH_OK) {
        length = wide ? win_path_to_utf16(path, NULL, 0u) : win_path_to_ansi(path, NULL, 0u);
        if (length == SIZE_MAX || (out && !capacity)) length = 0u;
        else if (out && capacity > length) {
            if (!win_write_path(process, out, path, length + 1u, wide)) length = 0u;
        } else if (out) {
            size_t unit = wide ? 2u : 1u;
            uint8_t *encoded = (uint8_t *)malloc((length + 1u) * unit);
            if (!encoded) length = 0u;
            else {
                if (wide) (void)win_path_to_utf16(path, encoded, length + 1u);
                else (void)win_path_to_ansi(path, (char *)encoded, length + 1u);
                length = capacity - 1u;
                if (wide && length && (win_le16(encoded + (length - 1u) * unit) & 0xfc00u) == 0xd800u) --length;
                memset(encoded + length * unit, 0, unit);
                if (!win_write(process, out, encoded, (length + 1u) * unit)) length = 0u;
                free(encoded);
            }
        }
    }
    free(path);
    return length;
}

static uint64_t win_drop_query(xxemul_windows *process, const uint64_t *arg, int wide)
{
    uint64_t hdrop = arg[0], cursor, source_wide, value;
    uint32_t want = (uint32_t)arg[1], index = 0u;
    win_allocation *block = win_find_allocation(process, hdrop);
    if (!block || block->heap_owner != WIN_DROP_HEAP_OWNER || block->size < 20u ||
        !win_load(process, hdrop, 4u, &cursor) || cursor < 20u ||
        !win_load(process, hdrop + 16u, 4u, &source_wide))
        return 0u;
    uint8_t unit = source_wide ? 2u : 1u;
    while (cursor <= block->size && block->size - cursor >= unit) {
        uint64_t start = cursor;
        do {
            if (block->size - cursor < unit || !win_load(process, hdrop + cursor, unit, &value)) return 0u;
            cursor += unit;
        } while (value);
        if (cursor - start == unit) return want == UINT32_MAX ? index : 0u;
        if (index == want) return win_drop_copy_path(process, hdrop + start, (size_t)((cursor - start) / unit - 1u),
                                                     source_wide != 0u, arg[2], (uint32_t)arg[3], wide);
        ++index;
    }
    return 0u;
}

xxemul_status xxemul_windows_drop_event(xxemul_windows *process, int32_t x, int32_t y,
                                        const char *const *paths, size_t count)
{
    xxemul_windows *display;
    win_gui_object *window;
    uint64_t hdrop, handle;
    if (!process || !paths || count == 0u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    display = win_object_display_process(process);
    window = win_drop_target_window(display);
    if (!window) return XXEMUL_STATUS_INVALID_ARGUMENT; /* no accept-files window yet */
    handle = win_window_handle(display, window);
    hdrop = win_drop_build(display, x, y, paths, count);
    if (!hdrop) return XXEMUL_STATUS_LIMIT_REACHED;
    if (!win_window_post(display, handle, 0x0233u /* WM_DROPFILES */, hdrop, 0u)) {
        win_allocation *block = win_find_allocation(display, hdrop);
        if (block) win_allocation_release(process, block);
        return XXEMUL_STATUS_LIMIT_REACHED;
    }
    (void)win_child_resume_input(process, display);
    return XXEMUL_STATUS_OK;
}
