/* GDI draws with COLORREF values, whereas the bitmap helpers use RGB words. */
typedef struct win_gdi_shape {
    xxemul_windows *process;
    win_gui_object *dc, *surface;
    const win_gui_object *brush;
    uint32_t color;
    int fill, stroke;
    uint32_t ink, pen_style;
    int32_t pen_width;
} win_gdi_shape;

static win_gdi_shape win_gdi_shape_state(xxemul_windows *p, win_gui_object *dc, win_gui_object *surface)
{
    const win_gui_object *brush = win_gui_at(p, dc->brush), *pen = win_gui_at(p, dc->pen);
    uint32_t style = !pen ? 0u : pen->style ? pen->style - 1u : pen->id == WIN_GDI_NULL_PEN ? 5u : 0u;
    uint32_t ink = !pen ? 0u : pen->style ? win_gdi_rgb(pen->id) : pen->id == WIN_GDI_WHITE_PEN ? 0xffffffu : 0u;
    return (win_gdi_shape){p, dc, surface, brush, brush ? win_gdi_rgb(brush->id) : 0xffffffu,
                           !brush || brush->style != WIN_GDI_NULL_BRUSH + 1u, style != 5u,
                           ink, style, pen && pen->width > 0 ? pen->width : 1};
}

static void win_gdi_shape_pixel(const win_gdi_shape *s, int32_t x, int32_t y, int outline)
{
    if ((outline ? !s->stroke : !s->fill) || !win_gdi_clip(s->process, s->dc, x, y)) return;
    uint32_t color = outline ? s->ink :
                     s->brush && s->brush->resource ? win_gdi_brush_pixel(s->process, s->dc, s->brush, x, y) : s->color;
    /* ROP2 - 1 is the four-bit truth table indexed by pen and destination. */
    if (s->dc->rop2 && s->dc->rop2 != 13u) {
        uint32_t mask = s->dc->rop2 - 1u;
        uint32_t dest = win_gdi_pixel(s->process, s->surface, x, y);
        color = ((mask & 1u ? ~color & ~dest : 0u) | (mask & 2u ? ~color & dest : 0u) |
                 (mask & 4u ? color & ~dest : 0u) | (mask & 8u ? color & dest : 0u)) & 0xffffffu;
    }
    win_gdi_pixel_store(s->process, s->surface, x, y, color);
}

static void win_gdi_ellipse(const win_gdi_shape *s, int32_t left, int32_t top, int32_t right, int32_t bottom)
{
    if (left > right) { int32_t t = left; left = right; right = t; }
    if (top > bottom) { int32_t t = top; top = bottom; bottom = t; }
    if (left == right || top == bottom) return;
    double rx = ((double)right - left) * 0.5, ry = ((double)bottom - top) * 0.5;
    double cx = left + rx, cy = top + ry;
    if (right > s->surface->width) right = s->surface->width;
    if (bottom > s->surface->height) bottom = s->surface->height;
    for (int32_t y = top < 0 ? 0 : top; y < bottom; ++y) {
        double dy = fabs(y + 0.5 - cy) / ry, outer_y = dy + 1.0 / ry;
        for (int32_t x = left < 0 ? 0 : left; x < right; ++x) {
            double dx = fabs(x + 0.5 - cx) / rx, outer_x = dx + 1.0 / rx;
            if (dx * dx + dy * dy > 1.0) continue;
            int edge = outer_x * outer_x + dy * dy > 1.0 || dx * dx + outer_y * outer_y > 1.0;
            win_gdi_shape_pixel(s, x, y, s->stroke && edge);
        }
    }
}

typedef struct win_gdi_vertex { int32_t x, y; } win_gdi_vertex;

static int win_gdi_crossing_compare(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Interpolate on the dominant axis, iterating only over the visible interval. */
static void win_gdi_outline(const win_gdi_shape *s, win_gdi_vertex a, win_gdi_vertex b)
{
    int vertical = fabs((double)b.y - a.y) > fabs((double)b.x - a.x);
    int32_t start = vertical ? a.y : a.x, end = vertical ? b.y : b.x;
    int32_t ordinate = vertical ? a.x : a.y, final_ordinate = vertical ? b.x : b.y;
    int32_t length = vertical ? s->surface->height : s->surface->width;
    int32_t breadth = vertical ? s->surface->width : s->surface->height;
    int32_t lo = start < end ? start : end, hi = start > end ? start : end;
    if (!s->stroke || start == end) return;
    /* A line includes its start point and excludes the final point. */
    if (end > start) --hi;
    else ++lo;
    if (hi >= length) hi = length - 1;
    double slope = start == end ? 0.0 : ((double)final_ordinate - ordinate) / ((double)end - start);
    for (int32_t i = lo < 0 ? 0 : lo; i <= hi; ++i) {
        double v = floor(ordinate + (i - (double)start) * slope + 0.5);
        uint32_t step = (uint32_t)(start < end ? (int64_t)i - start : (int64_t)start - i);
        if ((s->pen_style == 1u && step % 8u >= 5u) || (s->pen_style == 2u && step % 3u) ||
            (s->pen_style == 3u && step % 10u >= 5u && step % 10u != 7u) ||
            (s->pen_style == 4u && step % 13u >= 5u && step % 13u != 7u && step % 13u != 10u)) continue;
        int64_t first = (int64_t)v - s->pen_width / 2, last = first + s->pen_width;
        if (last > breadth) last = breadth;
        for (int64_t j = first < 0 ? 0 : first; j < last; ++j)
            win_gdi_shape_pixel(s, vertical ? (int32_t)j : i, vertical ? i : (int32_t)j, 1);
    }
}

static int win_gdi_polygon(const win_gdi_shape *s, uint64_t points, int32_t count)
{
    xxemul_windows *p = s->process;
    if (!points || count < 2 || count > 4096) { p->last_error = 87u; return 0; }
    win_gdi_vertex *v = malloc((size_t)count * sizeof(*v));
    double *crossing = malloc((size_t)count * sizeof(*crossing));
    int ok = 0;
    if (!v || !crossing) { p->last_error = 8u; goto done; }
    int32_t top = s->surface->height, bottom = 0;
    for (int32_t i = 0; i < count; ++i) {
        uint8_t raw[8];
        if (!win_read(p, points + (uint64_t)i * 8u, raw, sizeof(raw))) { p->last_error = 87u; goto done; }
        v[i].x = win_gdi_dx(s->dc, (int32_t)win_le32(raw));
        v[i].y = win_gdi_dy(s->dc, (int32_t)win_le32(raw + 4u));
        if (v[i].y < top) top = v[i].y;
        if (v[i].y > bottom) bottom = v[i].y;
    }
    if (top < 0) top = 0;
    if (bottom > s->surface->height) bottom = s->surface->height;
    /* Default ALTERNATE mode. Half-open y intervals count a vertex only once. */
    for (int32_t y = top; s->fill && y < bottom; ++y) {
        size_t used = 0;
        for (int32_t i = 0, j = count - 1; i < count; j = i++) {
            if ((v[i].y <= y) == (v[j].y <= y)) continue;
            double f = (y + 0.5 - v[i].y) / ((double)v[j].y - v[i].y);
            crossing[used++] = v[i].x + f * ((double)v[j].x - v[i].x);
        }
        qsort(crossing, used, sizeof(*crossing), win_gdi_crossing_compare);
        for (size_t i = 1u; i < used; i += 2u) {
            double left = ceil(crossing[i - 1u] - 0.5), right = crossing[i] - 0.5;
            if (left < 0.0) left = 0.0;
            if (right > s->surface->width) right = s->surface->width;
            if (left >= right) continue;
            for (int32_t x = (int32_t)left; x < right; ++x) win_gdi_shape_pixel(s, x, y, 0);
        }
    }
    if (s->stroke)
        for (int32_t i = 0, j = count - 1; i < count; j = i++) win_gdi_outline(s, v[j], v[i]);
    ok = 1;
done:
    free(crossing);
    free(v);
    return ok;
}

static uint32_t win_gdi_blend(uint32_t src, uint32_t dst, uint32_t function)
{
    uint32_t opacity = (function >> 16u) & 255u;
    if (!(function & 0x01000000u)) src |= 0xff000000u;
    uint32_t alpha = ((src >> 24u) * opacity + 127u) / 255u;
    uint32_t result = 0u;
    /* AC_SRC_ALPHA supplies premultiplied components. Scale them only by the constant alpha. */
    for (unsigned shift = 0; shift < 32u; shift += 8u) {
        uint32_t channel = (((src >> shift) & 255u) * opacity + ((dst >> shift) & 255u) * (255u - alpha) + 127u) / 255u;
        result |= (channel > 255u ? 255u : channel) << shift;
    }
    return result;
}

static int win_gdi_round_inside(double x, double y, double w, double h, double rx, double ry)
{
    if (x < 0 || y < 0 || x >= w || y >= h) return 0;
    if (rx <= 0 || ry <= 0) return 1;
    double dx = (rx - x) / rx, dy = (ry - y) / ry;
    return dx <= 0 || dy <= 0 || dx * dx + dy * dy <= 1.0;
}

static void win_gdi_rectangle(const win_gdi_shape *s, const uint64_t *a, int rounded)
{
    int32_t left = win_gdi_dx(s->dc, (int32_t)a[1]), top = win_gdi_dy(s->dc, (int32_t)a[2]);
    int32_t right = win_gdi_dx(s->dc, (int32_t)a[3]), bottom = win_gdi_dy(s->dc, (int32_t)a[4]);
    if (right < left) { int32_t t = left; left = right; right = t; }
    if (bottom < top) { int32_t t = top; top = bottom; bottom = t; }
    double w = (double)right - left, h = (double)bottom - top;
    double rx = rounded ? fmin(w, fabs((double)(int32_t)a[5])) * 0.5 : 0.0;
    double ry = rounded ? fmin(h, fabs((double)(int32_t)a[6])) * 0.5 : 0.0;
    double border = s->pen_width;
    for (int32_t y = top < 0 ? 0 : top; y < bottom && y < s->surface->height; ++y) {
        double dy = fmin(y - (double)top + 0.5, (double)bottom - y - 0.5);
        for (int32_t x = left < 0 ? 0 : left; x < right && x < s->surface->width; ++x) {
            double dx = fmin(x - (double)left + 0.5, (double)right - x - 0.5);
            if (!win_gdi_round_inside(dx, dy, w, h, rx, ry)) continue;
            int edge = !win_gdi_round_inside(dx - border, dy - border, w - 2 * border, h - 2 * border,
                                             rx - border, ry - border);
            win_gdi_shape_pixel(s, x, y, s->stroke && edge);
        }
    }
}

static int32_t win_gdi_round(double value)
{
    if (value >= INT32_MAX) return INT32_MAX;
    if (value <= INT32_MIN) return INT32_MIN;
    return (int32_t)floor(value + 0.5);
}

static void win_gdi_arc(const win_gdi_shape *s, const uint64_t *a)
{
    const double circle = 6.283185307179586;
    double left = win_gdi_dx(s->dc, (int32_t)a[1]), top = win_gdi_dy(s->dc, (int32_t)a[2]);
    double right = win_gdi_dx(s->dc, (int32_t)a[3]), bottom = win_gdi_dy(s->dc, (int32_t)a[4]);
    double rx = fabs(right - left) * 0.5, ry = fabs(bottom - top) * 0.5;
    double cx = (left + right) * 0.5, cy = (top + bottom) * 0.5;
    if (!rx || !ry) return;
    double start = atan2((cy - win_gdi_dy(s->dc, (int32_t)a[6])) / ry, (win_gdi_dx(s->dc, (int32_t)a[5]) - cx) / rx);
    double end = atan2((cy - win_gdi_dy(s->dc, (int32_t)a[8])) / ry, (win_gdi_dx(s->dc, (int32_t)a[7]) - cx) / rx);
    if (end <= start) end += circle;
    unsigned steps = (unsigned)fmin(16384, ceil((end - start) * fmax(rx, ry))) + 1u;
    win_gdi_vertex prev = {0};
    for (unsigned i = 0u; i <= steps; ++i) {
        double angle = start + (end - start) * i / steps;
        win_gdi_vertex pt = {win_gdi_round(cx + rx * cos(angle)), win_gdi_round(cy - ry * sin(angle))};
        if (i) win_gdi_outline(s, prev, pt);
        prev = pt;
    }
}

static int win_gdi_polyline(const win_gdi_shape *s, uint64_t points, uint32_t count, int cubic)
{
    if (!points || count < 2u || count > 4096u || (cubic && (count - 1u) % 3u)) return 0;
    win_gdi_vertex control[4];
    for (uint32_t i = 0u; i < count; ++i) {
        uint8_t bytes[8];
        if (!win_read(s->process, points + 8u * i, bytes, 8u)) return 0;
        win_gdi_vertex pt = {win_gdi_dx(s->dc, (int32_t)win_le32(bytes)), win_gdi_dy(s->dc, (int32_t)win_le32(bytes + 4))};
        if (!i) { control[0] = pt; continue; }
        if (!cubic) win_gdi_outline(s, control[0], pt);
        else {
            control[(i - 1u) % 3u + 1u] = pt;
            if (i % 3u) continue;
            win_gdi_vertex prev = control[0];
            for (unsigned step = 1u; step <= 64u; ++step) {
                double t = step / 64.0, u = 1.0 - t;
                double weights[4] = {u*u*u, 3*u*u*t, 3*u*t*t, t*t*t};
                double x = 0.0, y = 0.0;
                for (unsigned j = 0u; j < 4u; ++j) {
                    x += control[j].x * weights[j];
                    y += control[j].y * weights[j];
                }
                win_gdi_vertex next = {win_gdi_round(x), win_gdi_round(y)};
                win_gdi_outline(s, prev, next);
                prev = next;
            }
        }
        control[0] = pt;
    }
    return 1;
}

static int win_gdi_lines(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result, xxemul_status *status)
{
    if (win_equal(name, "CreatePen") || win_equal(name, "CreatePenIndirect")) {
        uint32_t style = (uint32_t)a[0], color = (uint32_t)a[2];
        int32_t width = (int32_t)a[1];
        if (win_suffix(name, "Indirect")) {
            uint8_t bytes[16];
            if (!win_read(p, a[0], bytes, sizeof(bytes))) { p->last_error = 998u; return 1; }
            style = win_le32(bytes);
            width = (int32_t)win_le32(bytes + 4);
            color = win_le32(bytes + 12);
        }
        if (width < -8192 || width > 8192 || style > 6u) { p->last_error = 87u; return 1; }
        if (width < 0) width = -width;
        if (width > 1 && style < 5u) style = 0u;
        *result = win_gui_new(p, WIN_GUI_PEN, 0u);
        win_gui_object *pen = win_gui_at(p, *result);
        if (!pen) { p->last_error = 8u; return 1; }
        pen->id = color & 0x00ffffffu;
        pen->style = style + 1u; /* Zero identifies stock pens. */
        pen->width = width;
        return 1;
    }
    int line = win_equal(name, "LineTo"), polyline = win_equal(name, "Polyline"), cubic = win_equal(name, "PolyBezier");
    int pixel = win_equal(name, "SetPixel"), pixel_v = win_equal(name, "SetPixelV");
    int set_rop = win_equal(name, "SetROP2"), get_rop = win_equal(name, "GetROP2");
    int rounded = win_equal(name, "RoundRect"), arc = win_equal(name, "Arc");
    if (!line && !polyline && !cubic && !pixel && !pixel_v && !set_rop && !get_rop && !arc &&
        !rounded && !win_equal(name, "Rectangle")) return 0;
    if (pixel) *result = UINT32_MAX;
    win_gui_object *dc = win_gui_at(p, a[0]);
    if (!dc || dc->kind != WIN_GUI_DC) { p->last_error = 6u; return 1; }
    if (set_rop || get_rop) {
        if (set_rop && (!(uint32_t)a[1] || (uint32_t)a[1] > 16u)) { p->last_error = 87u; return 1; }
        *result = dc->rop2 ? dc->rop2 : 13u;
        if (set_rop) dc->rop2 = (uint32_t)a[1];
        return 1;
    }
    win_gui_object *surface = win_gdi_surface(p, dc, status);
    if (!surface) return 1;
    win_gdi_shape shape = win_gdi_shape_state(p, dc, surface);
    if (pixel || pixel_v) {
        int32_t x = win_gdi_dx(dc, (int32_t)a[1]), y = win_gdi_dy(dc, (int32_t)a[2]);
        if (x < 0 || y < 0 || x >= surface->width || y >= surface->height || !win_gdi_clip(p, dc, x, y)) return 1;
        win_gdi_pixel_store(p, surface, x, y, win_gdi_rgb((uint32_t)a[3]));
        *result = pixel ? win_gdi_rgb(win_gdi_pixel(p, surface, x, y)) : 1u;
        return 1;
    }
    if (line) {
        win_gdi_vertex start = {win_gdi_dx(dc, dc->x), win_gdi_dy(dc, dc->y)};
        win_gdi_vertex end = {win_gdi_dx(dc, (int32_t)a[1]), win_gdi_dy(dc, (int32_t)a[2])};
        win_gdi_outline(&shape, start, end);
        dc->x = (int32_t)a[1];
        dc->y = (int32_t)a[2];
    } else if (polyline || cubic) {
        if (!win_gdi_polyline(&shape, a[1], (uint32_t)a[2], cubic)) { p->last_error = 87u; return 1; }
    } else if (arc) win_gdi_arc(&shape, a);
    else win_gdi_rectangle(&shape, a, rounded);
    *result = 1u;
    return 1;
}
