/* Range endpoints are inclusive. The scroll thumb represents a whole page. */
static void win_scroll_clamp(win_scroll_state *s)
{
    int64_t span = (int64_t)s->maximum - s->minimum + 1;
    int64_t last;
    if (span < 1 || span > (int64_t)INT32_MAX + 1) {
        s->minimum = s->maximum = 0;
        span = 1;
    }
    if (s->page > (uint32_t)span) s->page = (uint32_t)span;
    last = (int64_t)s->maximum - (s->page ? s->page - 1u : 0u);
    if (s->position < s->minimum) s->position = s->minimum;
    if (s->position > last) s->position = (int32_t)last;
}

static int win_scroll_call(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result, xxemul_status *status)
{
    int set_info = win_equal(name, "SetScrollInfo"), set_range = win_equal(name, "SetScrollRange");
    int set_pos = win_equal(name, "SetScrollPos"), redraw;
    uint8_t data[28];
    uint32_t size, mask;
    win_gui_object *window;
    win_scroll_state *s;
    if (!set_info && !set_range && !set_pos && !win_equal(name, "GetScrollInfo") &&
        !win_equal(name, "GetScrollRange") && !win_equal(name, "GetScrollPos")) return 0;
    window = win_hwnd_at(p, a[0]);
    if (!window) { p->last_error = 1400u; return 1; }
    if ((uint32_t)a[1] > 2u) { p->last_error = 87u; return 1; }
    s = &window->scroll[(uint32_t)a[1]];
    if (!s->initialized) {
        s->initialized = 1u;
        s->maximum = 100;
    }
    if (win_equal(name, "GetScrollPos")) {
        *result = (uint32_t)s->position;
        return 1;
    }
    if (win_equal(name, "GetScrollRange")) {
        win_put32(data, (uint32_t)s->minimum);
        win_put32(data + 4, (uint32_t)s->maximum);
        if (!a[2] || !a[3]) return 1;
        if (!win_write(p, a[2], data, 4) || !win_write(p, a[3], data + 4, 4)) goto fault;
        *result = 1;
        return 1;
    }
    if (set_pos) {
        *result = (uint32_t)s->position;
        s->position = (int32_t)a[2];
    } else if (set_range) {
        if ((int64_t)(int32_t)a[3] - (int32_t)a[2] > INT32_MAX) { p->last_error = 1448u; return 1; }
        s->minimum = (int32_t)a[2];
        s->maximum = (int32_t)a[3];
        *result = 1;
    } else {
        if (!a[2]) return 1;
        if (!win_read(p, a[2], data, 8)) goto fault;
        size = win_le32(data);
        mask = win_le32(data + 4);
        if ((size != 24u && size != 28u) || (mask & ~31u)) { p->last_error = 87u; return 1; }
        if (!win_read(p, a[2], data, size)) goto fault;
        if (!set_info) {
            if (mask & 1u) {
                win_put32(data + 8, (uint32_t)s->minimum);
                win_put32(data + 12, (uint32_t)s->maximum);
            }
            if (mask & 2u) win_put32(data + 16, s->page);
            if (mask & 4u) win_put32(data + 20, (uint32_t)s->position);
            if ((mask & 16u) && size == 28u) win_put32(data + 24, (uint32_t)s->position);
            if (!win_write(p, a[2], data, size)) goto fault;
            *result = (mask & 23u) != 0u;
            return 1;
        }
        if (mask & 1u) {
            s->minimum = (int32_t)win_le32(data + 8);
            s->maximum = (int32_t)win_le32(data + 12);
        }
        if (mask & 2u) s->page = win_le32(data + 16);
        if (mask & 4u) s->position = (int32_t)win_le32(data + 20);
    }
    win_scroll_clamp(s);
    if (set_info) *result = (uint32_t)s->position;
    redraw = (uint32_t)a[set_range ? 4 : 3] != 0u;
    if (redraw) win_window_invalidate(p, window, NULL, 0);
    return 1;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}
