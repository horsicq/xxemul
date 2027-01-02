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
    const int hatched = s->brush && s->brush->class_style == WIN_GDI_HATCHED;
    /* Only shapes honor the TRANSPARENT mode; FillRect and PatBlt paint the gaps. */
    if (!outline && hatched && s->dc->id == 1u && !win_gdi_hatch_bit(s->dc, s->brush, x, y)) return;
    uint32_t color = outline ? s->ink :
                     s->brush && (s->brush->resource || hatched) ? win_gdi_brush_pixel(s->process, s->dc, s->brush, x, y) : s->color;
    /* ROP2 - 1 is the four-bit truth table indexed by pen and destination. */
    if (s->dc->rop2 && s->dc->rop2 != 13u) {
        uint32_t mask = s->dc->rop2 - 1u;
        uint32_t dest = win_gdi_pixel(s->process, s->surface, x, y);
        color = ((mask & 1u ? ~color & ~dest : 0u) | (mask & 2u ? ~color & dest : 0u) |
                 (mask & 4u ? color & ~dest : 0u) | (mask & 8u ? color & dest : 0u)) & 0xffffffu;
    }
    win_gdi_pixel_store(s->process, s->surface, x, y, color);
}

/* The outline of an ellipse, row by row: first and last pixel of each half. */
typedef struct win_gdi_ellipse_row { int32_t left[2], right[2]; } win_gdi_ellipse_row;

static void win_gdi_ellipse_mark(win_gdi_ellipse_row *rows, int32_t height, double x, double y, int right_half)
{
    if (y < 0.0 || y >= height) return;
    int32_t *span = right_half ? rows[(int32_t)y].right : rows[(int32_t)y].left;
    if (x < span[0]) span[0] = (int32_t)x;
    if (x > span[1]) span[1] = (int32_t)x;
}

/* A line between two points of the curve: every pixel center on its longer axis. */
static void win_gdi_ellipse_line(win_gdi_ellipse_row *rows, int32_t height, const double a[2], const double b[2], int right_half, int stroke)
{
    if (!stroke) { /* only the area */
        if (a[1] == b[1]) return;
        const double first = ceil(fmin(a[1], b[1])), end = ceil(fmax(a[1], b[1]));
        for (double y = first; y < end; y += 1.0) {
            const double x = ceil(a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]));
            win_gdi_ellipse_mark(rows, height, right_half ? x - 1.0 : x, y, right_half);
        }
        return;
    }
    const int major = fabs(b[0] - a[0]) < fabs(b[1] - a[1]);
    if (a[major] == b[major]) return;
    const double slope = (b[1 - major] - a[1 - major]) / (b[major] - a[major]);
    const double last = floor(fmax(a[major], b[major]));
    for (double at = ceil(fmin(a[major], b[major])); at <= last; at += 1.0) {
        const double other = ceil(a[1 - major] + (at - a[major]) * slope - 0.5);
        win_gdi_ellipse_mark(rows, height, major ? other : at, major ? at : other, right_half);
    }
}

/* One quarter as a Bezier curve. Windows flattens it by forward differences
 * and doubles or halves the step when the second difference leaves [1, 4]. */
static void win_gdi_ellipse_quarter(win_gdi_ellipse_row *rows, int32_t width, int32_t height, int right_half, int lower, int stroke)
{
    /* Without an outline the curve runs a quarter pixel outside a box that is one pixel smaller. */
    const double origin = stroke ? 0.0 : -0.25, less = stroke ? 1.0 : 1.5;
    const double size[2] = {width - less, height - less};
    const int far_side[2] = {right_half, lower};
    double d[2][4], from[2], to[2], end[2];
    unsigned steps = 1u;
    for (int i = 0; i < 2; ++i) {
        const double edge = origin + (far_side[i] ? size[i] : 0.0), middle = origin + size[i] * 0.5;
        const double inset = floor(size[i] * 0.5 * (1.0 - 0.5522847498) * 16.0) / 16.0;
        const double inner = far_side[i] ? edge - inset : edge + inset;
        /* x leaves the edge late, y early */
        const double p[4] = {i ? middle : edge, i ? inner : edge, i ? edge : inner, i ? edge : middle};
        d[i][0] = from[i] = p[0];
        d[i][1] = p[3] - p[0];
        d[i][2] = 6.0 * (p[1] - 2.0 * p[2] + p[3]);
        d[i][3] = 6.0 * (p[0] - 2.0 * p[1] + p[2]);
        end[i] = p[3];
    }
    for (;;) {
        while (fmax(fmax(fabs(d[0][2]), fabs(d[0][3])), fmax(fabs(d[1][2]), fabs(d[1][3]))) > 4.0) {
            for (int i = 0; i < 2; ++i) {
                d[i][2] = (d[i][2] + d[i][3]) / 8.0;
                d[i][1] = (d[i][1] - d[i][2]) / 2.0;
                d[i][3] /= 4.0;
            }
            steps *= 2u;
        }
        while (steps > 1u && !(steps & 1u) &&
               fmax(fmax(fabs(d[0][3]), fabs(2.0 * d[0][2] - d[0][3])), fmax(fabs(d[1][3]), fabs(2.0 * d[1][2] - d[1][3]))) <= 1.0) {
            for (int i = 0; i < 2; ++i) {
                d[i][1] = 2.0 * d[i][1] + d[i][2];
                d[i][3] *= 4.0;
                d[i][2] = 8.0 * d[i][2] - d[i][3];
            }
            steps /= 2u;
        }
        if (steps <= 1u) break;
        for (int i = 0; i < 2; ++i) {
            const double second = d[i][2];
            d[i][0] += d[i][1];
            d[i][1] += second;
            d[i][2] = 2.0 * second - d[i][3];
            d[i][3] = second;
            to[i] = floor(d[i][0] * 16.0 + 0.5) / 16.0; /* 28.4 coordinates */
        }
        --steps;
        win_gdi_ellipse_line(rows, height, from, to, right_half, stroke);
        memcpy(from, to, sizeof(from));
    }
    win_gdi_ellipse_line(rows, height, from, end, right_half, stroke);
}

static int win_gdi_ellipse(const win_gdi_shape *s, int32_t left, int32_t top, int32_t right, int32_t bottom)
{
    if (left > right) { int32_t t = left; left = right; right = t; }
    if (top > bottom) { int32_t t = top; top = bottom; bottom = t; }
    if (left == right || top == bottom) return 1;
    const int64_t width = (int64_t)right - left, height = (int64_t)bottom - top;
    if (width > 32767 || height > 32767) return 0;
    win_gdi_ellipse_row *rows = (win_gdi_ellipse_row *)malloc((size_t)height * sizeof(*rows));
    if (!rows) return 0;
    for (int64_t y = 0; y < height; ++y) rows[y] = (win_gdi_ellipse_row){{INT32_MAX, -1}, {INT32_MAX, -1}};
    if (s->stroke && (width < 3 || height < 3)) {
        for (int64_t y = 0; y < height; ++y) rows[y] = (win_gdi_ellipse_row){{0, (int32_t)width - 1}, {0, (int32_t)width - 1}};
    } else for (int quarter = 0; quarter < 4; ++quarter)
        win_gdi_ellipse_quarter(rows, (int32_t)width, (int32_t)height, quarter & 1, quarter >> 1, s->stroke);
    for (int64_t y = 0; y < height; ++y) {
        win_gdi_ellipse_row *row = &rows[y];
        if (!s->stroke && (row->left[1] < 0 || row->right[1] < 0)) continue;
        if (row->left[1] < 0 && y) row->left[0] = row->left[1] = rows[y - 1].left[y * 2 < height ? 0 : 1];
        if (row->right[1] < 0 && y) row->right[0] = row->right[1] = rows[y - 1].right[y * 2 < height ? 1 : 0];
        const int64_t device = top + y;
        if (device < 0 || device >= s->surface->height) continue;
        for (int64_t x = left < 0 ? -(int64_t)left : 0; x < width && left + x < s->surface->width; ++x) {
            if (x < row->left[0] || x > row->right[1]) continue;
            const int edge = x <= row->left[1] || x >= row->right[0];
            win_gdi_shape_pixel(s, (int32_t)(left + x), (int32_t)device, s->stroke && edge);
        }
    }
    free(rows);
    return 1;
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
    if (!s->stroke) { /* the null pen leaves the right and bottom border out */
        --right;
        --bottom;
    }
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
