static int win_device_is_child(const win_gui_object *);
static uint32_t win_gdi_pixel(xxemul_windows *, win_gui_object *, int32_t, int32_t);
static void win_gdi_pixel_store(xxemul_windows *, win_gui_object *, int32_t, int32_t, uint32_t);

static uint64_t win_window_tree_relative(xxemul_windows *p, win_gui_object *window, uint32_t command)
{
    uint64_t handle = win_window_handle(p, window);
    uint64_t parent = command == 5u ? handle : win_window_position_parent(window);
    int reverse = command == 1u || command == 3u;
    win_gui_object *best = NULL;
    if (command == 4u) return win_device_is_child(window) ? 0u : window->parent;
    if (command > 6u) { p->last_error = 1429u; return 0u; }
    /* Object slots are reused. Generation preserves creation order. */
    for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *o = win_hwnd_at(p, win_window_handle(p, &p->gui_objects[i]));
        if (!o) continue;
        if (command == 6u) {
            if (o->parent != handle || win_device_is_child(o) || (o->style & 0x08000000u)) continue;
        } else if (win_window_position_parent(o) != parent) continue;
        if (command == 2u && o->generation <= window->generation) continue;
        if (command == 3u && o->generation >= window->generation) continue;
        if (!best || (reverse ? o->generation > best->generation : o->generation < best->generation)) best = o;
    }
    return best ? win_window_handle(p, best) : command == 6u ? handle : 0u;
}

static int win_window_tree_ancestor(xxemul_windows *p, uint64_t ancestor, win_gui_object *node, int owners)
{
    for (unsigned i = 0u; node && node->parent && i < WIN_GUI_OBJECTS; ++i) {
        if (!owners && !win_device_is_child(node)) return 0;
        if (node->parent == ancestor) return 1;
        node = win_hwnd_at(p, node->parent);
    }
    return 0;
}

static int win_window_tree_scroll(xxemul_windows *p, win_gui_object *o, const uint64_t *a, xxemul_status *status)
{
    int32_t dx = (int32_t)a[1], dy = (int32_t)a[2];
    win_gui_object *canvas = win_gui_at(p, o->canvas);
    win_region_rect box = {0, 0, o->width, o->height};
    for (unsigned i = 3u; i <= 4u; ++i) {
        uint8_t bytes[16];
        if (!a[i]) continue;
        if (!win_read(p, a[i], bytes, sizeof(bytes))) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 0; }
        if ((int32_t)win_le32(bytes) > box.left) box.left = (int32_t)win_le32(bytes);
        if ((int32_t)win_le32(bytes + 4) > box.top) box.top = (int32_t)win_le32(bytes + 4);
        if ((int32_t)win_le32(bytes + 8) < box.right) box.right = (int32_t)win_le32(bytes + 8);
        if ((int32_t)win_le32(bytes + 12) < box.bottom) box.bottom = (int32_t)win_le32(bytes + 12);
    }
    if (box.left >= box.right || box.top >= box.bottom || (!dx && !dy)) return 1;
    if (canvas && canvas->kind == WIN_GUI_BITMAP) {
        int32_t right = box.right < canvas->width ? box.right : canvas->width;
        int32_t bottom = box.bottom < canvas->height ? box.bottom : canvas->height;
        /* Copy toward the exposed edge to avoid overwriting source pixels. */
        for (int32_t row = box.top; row < bottom; ++row) {
            int32_t y = dy > 0 ? bottom - 1 - (row - box.top) : row;
            int64_t sy = (int64_t)y - dy;
            if (sy < box.top || sy >= bottom) continue;
            for (int32_t col = box.left; col < right; ++col) {
                int32_t x = dx > 0 ? right - 1 - (col - box.left) : col;
                int64_t sx = (int64_t)x - dx;
                if (sx >= box.left && sx < right)
                    win_gdi_pixel_store(p, canvas, x, y, win_gdi_pixel(p, canvas, (int32_t)sx, (int32_t)sy));
            }
        }
    }
    if (!a[3]) {
        for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
            win_gui_object *child = win_hwnd_at(p, win_window_handle(p, &p->gui_objects[i]));
            if (child && child->parent == a[0] && win_device_is_child(child)) {
                child->x = (int32_t)((uint32_t)child->x + (uint32_t)dx);
                child->y = (int32_t)((uint32_t)child->y + (uint32_t)dy);
            }
        }
    }
    return win_window_invalidate(p, o, &box, 1);
}

static int win_window_tree_call(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result, xxemul_status *status)
{
    int map = win_equal(name, "MapWindowPoints"), set_parent = win_equal(name, "SetParent");
    int set_placement = win_equal(name, "SetWindowPlacement");
    if (!map && !set_parent && !set_placement && !win_equal(name, "GetWindowPlacement") &&
        !win_equal(name, "GetWindow") && !win_equal(name, "IsChild") &&
        !win_equal(name, "IsZoomed") && !win_equal(name, "ScrollWindow")) return 0;
    win_gui_object *o = win_hwnd_at(p, a[0]);
    if (!o && (!map || (a[0] && a[0] != WIN_DESKTOP_HWND))) goto invalid;
    if (win_equal(name, "GetWindow")) {
        *result = win_window_tree_relative(p, o, (uint32_t)a[1]);
    } else if (win_equal(name, "IsChild")) {
        *result = win_window_tree_ancestor(p, a[0], win_hwnd_at(p, a[1]), 0);
    } else if (win_equal(name, "IsZoomed")) {
        *result = (o->style & 0x01000000u) != 0u;
    } else if (win_equal(name, "ScrollWindow")) {
        *result = win_window_tree_scroll(p, o, a, status);
    } else if (map || set_parent) {
        win_gui_object *target = win_hwnd_at(p, a[1]);
        if (!target && a[1] && a[1] != WIN_DESKTOP_HWND) goto invalid;
        win_object_origin from = win_object_desktop_position(p, o);
        win_object_origin to = win_object_desktop_position(p, target);
        int64_t dx = from.x - to.x, dy = from.y - to.y;
        if (map) {
            for (uint32_t i = 0u; i < (uint32_t)a[3]; ++i) {
                uint8_t point[8];
                uint64_t at = a[2] + (uint64_t)i * 8u;
                if (!win_read(p, at, point, sizeof(point))) goto fault;
                win_put32(point, win_le32(point) + (uint32_t)dx);
                win_put32(point + 4, win_le32(point + 4) + (uint32_t)dy);
                if (!win_write(p, at, point, sizeof(point))) goto fault;
            }
            *result = (uint16_t)dx | ((uint32_t)(uint16_t)dy << 16);
        } else {
            if (o == target || win_window_tree_ancestor(p, a[0], target, 1)) { p->last_error = 87u; return 1; }
            *result = o->parent;
            o->parent = target ? a[1] : 0u;
            if (win_device_is_child(o)) { o->x = (int32_t)dx; o->y = (int32_t)dy; }
        }
    } else {
        uint8_t bytes[44];
        if (!a[1]) return 1;
        if (!win_read(p, a[1], bytes, sizeof(bytes))) goto fault;
        if (win_le32(bytes) != sizeof(bytes)) { p->last_error = 87u; return 1; }
        if (set_placement) {
            uint32_t command = win_le32(bytes + 8);
            int32_t x = (int32_t)win_le32(bytes + 28), y = (int32_t)win_le32(bytes + 32);
            int64_t w = (int64_t)(int32_t)win_le32(bytes + 36) - x, h = (int64_t)(int32_t)win_le32(bytes + 40) - y;
            if (command > 11u || w < 0 || w > INT32_MAX || h < 0 || h > INT32_MAX) { p->last_error = 87u; return 1; }
            o->x = x;
            o->y = y;
            o->width = (int32_t)w;
            o->height = (int32_t)h;
            win_window_show_state(p, a[0], o, command, 1);
        } else {
            win_put32(bytes + 4, 0u);
            win_put32(bytes + 8, (o->style & 0x20000000u) ? 2u : (o->style & 0x01000000u) ? 3u : 1u);
            memset(bytes + 12, 0xff, 16u);
            win_put32(bytes + 28, (uint32_t)o->x);
            win_put32(bytes + 32, (uint32_t)o->y);
            win_put32(bytes + 36, (uint32_t)o->x + (uint32_t)o->width);
            win_put32(bytes + 40, (uint32_t)o->y + (uint32_t)o->height);
            if (!win_write(p, a[1], bytes, sizeof(bytes))) goto fault;
        }
        *result = 1u;
    }
    return 1;
invalid:
    p->last_error = 1400u;
    return 1;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}
