/* Shell drag-and-drop: build an HDROP in guest memory and post WM_DROPFILES to
 * the top-level window that registered DragAcceptFiles. The HDROP is an ordinary
 * heap allocation tagged WIN_DROP_HEAP_OWNER; the DragQueryFile and DragFinish
 * handlers in the shell32 dispatch read and release it. Paths are stored ANSI
 * (fWide 0); DragQueryFileW widens on read. */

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
    uint64_t total = 20u + 1u; /* DROPFILES header + final list terminator */
    uint64_t hdrop, cursor;
    win_allocation *block;
    size_t i, j;
    for (i = 0u; i < count; ++i) {
        size_t length = paths[i] ? strlen(paths[i]) : 0u;
        if (length == 0u || length > 0x7fffu) return 0u;
        total += (uint64_t)length + 1u;
    }
    if (total > 0x100000u) return 0u; /* bound the list to 1 MiB */
    hdrop = win_heap_alloc(process, total);
    if (!hdrop) return 0u;
    block = win_find_allocation(process, hdrop);
    if (block) block->heap_owner = WIN_DROP_HEAP_OWNER;
    if (!win_store(process, hdrop, 4u, 20u) ||                    /* pFiles */
        !win_store(process, hdrop + 4u, 4u, (uint32_t)x) ||       /* pt.x */
        !win_store(process, hdrop + 8u, 4u, (uint32_t)y) ||       /* pt.y */
        !win_store(process, hdrop + 12u, 4u, 0u) ||               /* fNC: client area */
        !win_store(process, hdrop + 16u, 4u, 0u)) {               /* fWide: ANSI */
        if (block) block->active = 0u;
        return 0u;
    }
    cursor = hdrop + 20u;
    for (i = 0u; i < count; ++i) {
        const char *path = paths[i];
        for (j = 0u;; ++j) {
            if (!win_store(process, cursor++, 1u, (uint8_t)path[j])) {
                if (block) block->active = 0u;
                return 0u;
            }
            if (!path[j]) break;
        }
    }
    if (!win_store(process, cursor, 1u, 0u)) { /* double-null terminator */
        if (block) block->active = 0u;
        return 0u;
    }
    return hdrop;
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
        if (block) block->active = 0u;
        return XXEMUL_STATUS_LIMIT_REACHED;
    }
    (void)win_child_resume_input(process, display);
    return XXEMUL_STATUS_OK;
}
