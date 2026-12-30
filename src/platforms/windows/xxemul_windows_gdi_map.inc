/* Mapping state belongs to the DC. The current point stays logical and
   the clip region stays in device coordinates across origin changes. */
static int32_t win_gdi_axis(const win_gui_object *dc, unsigned axis, int64_t value, int inverse, int length)
{
    const win_gdi_mapping *m = &dc->mapping;
    int32_t in = inverse ? m->viewport[axis] : m->window[axis];
    int32_t out = inverse ? m->window[axis] : m->viewport[axis];
    int32_t numerator = inverse ? m->window_size[axis] : m->viewport_size[axis];
    int32_t denominator = inverse ? m->viewport_size[axis] : m->window_size[axis];
    double v = (double)value - (length ? 0 : in);
    if (numerator && denominator) v = v * numerator / denominator;
    v += length ? 0 : out;
    return v >= INT32_MAX ? INT32_MAX : v <= INT32_MIN ? INT32_MIN : (int32_t)round(v);
}

static int32_t win_gdi_dx(const win_gui_object *dc, int64_t x) { return win_gdi_axis(dc, 0, x, 0, 0); }
static int32_t win_gdi_dy(const win_gui_object *dc, int64_t y) { return win_gdi_axis(dc, 1, y, 0, 0); }

static win_region_rect win_gdi_map_box(const win_gui_object *dc, int64_t x, int64_t y, int64_t x2, int64_t y2, int inverse)
{
    int32_t l = win_gdi_axis(dc, 0, x, inverse, 0), t = win_gdi_axis(dc, 1, y, inverse, 0);
    int32_t r = win_gdi_axis(dc, 0, x2, inverse, 0), b = win_gdi_axis(dc, 1, y2, inverse, 0);
    return (win_region_rect){l < r ? l : r, t < b ? t : b, l < r ? r : l, t < b ? b : t};
}

static int win_gdi_pair(xxemul_windows *p, const char *name, const uint64_t *a, win_gui_object *dc,
                        uint64_t *result, xxemul_status *status)
{
    win_gdi_mapping *m = &dc->mapping;
    int get = win_prefix(name, "Get"), offset = win_prefix(name, "Offset");
    int viewport = win_suffix(name, "ViewportOrgEx") || win_suffix(name, "ViewportExtEx");
    int size = win_suffix(name, "ExtEx");
    int32_t *pair = size ? (viewport ? m->viewport_size : m->window_size) : (viewport ? m->viewport : m->window);
    uint64_t address = a[get ? 1 : 3];
    if (address) {
        uint8_t bytes[8];
        win_put32(bytes, (uint32_t)(size && !pair[0] ? 1 : pair[0]));
        win_put32(bytes + 4, (uint32_t)(size && !pair[1] ? 1 : pair[1]));
        if (!win_write(p, address, bytes, 8u)) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 1; }
    } else if (get) return 1;
    if (!get && (!size || m->mode >= 7u)) {
        if (size && (!(uint32_t)a[1] || !(uint32_t)a[2])) { p->last_error = 87u; return 1; }
        pair[0] = (int32_t)((offset ? (uint32_t)pair[0] : 0u) + (uint32_t)a[1]);
        pair[1] = (int32_t)((offset ? (uint32_t)pair[1] : 0u) + (uint32_t)a[2]);
        if (size && m->mode == 7u) {
            double sx = (double)m->viewport_size[0] / m->window_size[0];
            double sy = (double)m->viewport_size[1] / m->window_size[1];
            unsigned axis = fabs(sx) > fabs(sy) ? 0u : 1u;
            double extent = fmin(fabs(sx), fabs(sy)) * fabs((double)m->window_size[axis]);
            m->viewport_size[axis] = (int32_t)copysign(fmax(1.0, round(extent)), m->viewport_size[axis]);
        }
    }
    *result = 1u;
    return 1;
}

static int win_gdi_map_call(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result, xxemul_status *status)
{
    int pair = win_equal(name, "SetViewportOrgEx") || win_equal(name, "GetViewportOrgEx") ||
        win_equal(name, "SetWindowOrgEx") || win_equal(name, "GetWindowOrgEx") ||
        win_equal(name, "OffsetWindowOrgEx") || win_equal(name, "OffsetViewportOrgEx") ||
        win_equal(name, "SetWindowExtEx") || win_equal(name, "GetWindowExtEx") ||
        win_equal(name, "SetViewportExtEx") || win_equal(name, "GetViewportExtEx");
    int set = win_equal(name, "SetMapMode"), get = win_equal(name, "GetMapMode");
    int inverse = win_equal(name, "DPtoLP"), forward = win_equal(name, "LPtoDP");
    int box = win_equal(name, "GetClipBox"), visible = win_equal(name, "RectVisible");
    int exclude = win_equal(name, "ExcludeClipRect");
    if (!pair && !set && !get && !inverse && !forward && !box && !visible && !exclude &&
        !win_equal(name, "IntersectClipRect")) return 0;
    win_gui_object *dc = win_gui_at(p, a[0]);
    if (!dc || dc->kind != WIN_GUI_DC) { p->last_error = 6u; return 1; }
    if (pair) return win_gdi_pair(p, name, a, dc, result, status);
    if (set || get) {
        win_gdi_mapping *m = &dc->mapping;
        uint32_t mode = (uint32_t)a[1];
        if (set && (!mode || mode > 8u)) { p->last_error = 87u; return 1; }
        *result = m->mode ? m->mode : 1u;
        if (set && m->mode != mode) {
            static const int32_t units_per_inch[] = {1, 1, 254, 2540, 100, 1000, 1440, 254, 1};
            m->mode = mode;
            m->window_size[0] = m->window_size[1] = units_per_inch[mode];
            m->viewport_size[0] = mode == 1u || mode == 8u ? 1 : 96;
            m->viewport_size[1] = mode == 1u || mode == 8u ? 1 : -96;
        }
        return 1;
    }
    if (inverse || forward) {
        if ((int32_t)a[2] <= 0 || !a[1]) return 1;
        for (int32_t i = 0; i < (int32_t)a[2]; ++i) {
            uint8_t bytes[8];
            uint64_t address = a[1] + (uint64_t)i * 8u;
            if (!win_read(p, address, bytes, sizeof(bytes))) goto fault;
            for (unsigned axis = 0; axis < 2; ++axis) {
                int32_t coordinate = (int32_t)win_le32(bytes + axis * 4);
                win_put32(bytes + axis * 4, (uint32_t)win_gdi_axis(dc, axis, coordinate, inverse, 0));
            }
            if (!win_write(p, address, bytes, sizeof(bytes))) goto fault;
        }
        *result = 1u;
        return 1;
    }
    win_gui_object *surface = win_gdi_surface(p, dc, status);
    if (!surface) return 1;
    win_region_rect bounds = {0, 0, surface->width, surface->height}, rect;
    win_gui_object current = {0}, operand = {0}, combined = {0};
    current.region_count = dc->clip_region ? dc->clip_region->count : 1u;
    current.region_rects = dc->clip_region ? dc->clip_region->rects : &bounds;
    if (box || visible) {
        rect = bounds;
        if (dc->paint_pending) rect = dc->paint_rect;
        if (visible) {
            uint8_t bytes[16];
            if (!win_read(p, a[1], bytes, sizeof(bytes))) goto fault;
            win_region_rect query = win_gdi_map_box(dc, (int32_t)win_le32(bytes), (int32_t)win_le32(bytes + 4),
                                                     (int32_t)win_le32(bytes + 8), (int32_t)win_le32(bytes + 12), 0);
            if (rect.left < query.left) rect.left = query.left;
            if (rect.top < query.top) rect.top = query.top;
            if (rect.right > query.right) rect.right = query.right;
            if (rect.bottom > query.bottom) rect.bottom = query.bottom;
        }
    } else rect = win_gdi_map_box(dc, (int32_t)a[1], (int32_t)a[2], (int32_t)a[3], (int32_t)a[4], 0);
    operand.region_rects = &rect;
    operand.region_count = rect.left < rect.right && rect.top < rect.bottom;
    if (!win_region_combine(&current, &operand, exclude ? 4u : 1u, &combined.region_rects, &combined.region_count)) {
        p->last_error = 8u;
        return 1;
    }
    if (box) {
        uint8_t bytes[16];
        rect = win_region_bounds(&combined);
        if (combined.region_count) rect = win_gdi_map_box(dc, rect.left, rect.top, rect.right, rect.bottom, 1);
        win_region_put_rect(bytes, &rect);
        if (!win_write(p, a[1], bytes, sizeof(bytes))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = win_region_type(&combined);
    } else if (visible) *result = combined.region_count != 0u;
    else {
        size_t bytes = combined.region_count * sizeof(rect);
        win_gdi_clip_region *clip = (win_gdi_clip_region *)malloc(sizeof(*clip) + bytes);
        if (clip) {
            clip->references = 1u;
            clip->count = combined.region_count;
            if (bytes) memcpy(clip->rects, combined.region_rects, bytes);
            win_gdi_release_clip(dc->clip_region);
            dc->clip_region = clip;
            /* The mutation reports a complex clip even when its visible
               bounding region subsequently simplifies to one rectangle. */
            *result = clip->count ? 3u : 1u;
        } else p->last_error = 8u;
    }
    free(combined.region_rects);
    return 1;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}
