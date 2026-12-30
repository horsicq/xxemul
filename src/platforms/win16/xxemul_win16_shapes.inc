/* SPDX-License-Identifier: MIT */
/* Win16 GDI points and paths, sharing the bitmap and window raster operations. */
static int16_t device_point(const win16_dc *dc, unsigned axis, const uint8_t *word)
{
    int64_t mapped = mapped_coordinate(dc, axis, (int16_t)win16_u16(word), 0);
    return mapped < INT16_MIN ? INT16_MIN : mapped > INT16_MAX ? INT16_MAX : (int16_t)mapped;
}

static uint32_t pixel_color(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args, int setting)
{
    const uint8_t *point = args + (setting ? 4u : 0u);
    int32_t x = device_point(dc, 0, point + 2u), y = device_point(dc, 1, point);
    struct win16_blit_surface target = {0};
    if (!blit_surface(process, dc, &target) || x < 0 || y < 0 || x >= target.width ||
        y >= target.height - target.origin_y || !clip_contains(dc, x, y)) return UINT32_MAX;
    uint8_t *dib = NULL;
    uint32_t *pixels = NULL;
    if (!open_blit_target(process, dc, &target, &dib, &pixels)) return UINT32_MAX;
    if (setting) {
        uint32_t rgb = dc_color_argb(process, dc, win16_u32(args)) & UINT32_C(0x00ffffff);
        blit_store_sample(&target, dib, pixels, x, y, blit_color_sample(&target, rgb));
    }
    uint32_t color = blit_rgb(&target, blit_sample(&target, x, y));
    if (pixels && !pixels[(size_t)(y + target.origin_y) * (size_t)target.width + (size_t)x]) {
        win16_window_look look = {0};
        if (win16_get_window_look(process, dc->window, &look)) color = look.background;
    }
    return color_argb(color) & UINT32_C(0x00ffffff);
}

static xxemul_status clip_operation(xxemul_win16 *process, win16_dc *dc, const uint8_t *args,
                                    uint16_t ordinal, uint32_t *value)
{
    struct win16_blit_surface target = {0};
    if (!dc->recording && !blit_surface(process, dc, &target)) return XXEMUL_STATUS_OK;
    win16_region visible = dc->recording ? rect_region(INT16_MIN, INT16_MIN, INT16_MAX, INT16_MAX) :
                                         rect_region(0, 0, target.width, target.height - target.origin_y);
    if (dc->clip.active && !combine_regions(&visible, &visible, &dc->clip, REGION_AND))
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (ordinal == GET_CLIP_BOX) {
        uint8_t *rect = win16_guest_pointer(process, win16_u32(args), 8u, 1);
        *value = region_kind(&visible);
        if (rect) {
            for (unsigned i = 0; i < 4u; ++i) {
                int64_t logical = *value == NULL_REGION ? 0 : mapped_coordinate(dc, i & 1u, visible.bounds[i], 1);
                win16_put16(rect + i * 2u, (uint16_t)logical);
            }
        }
        release_spans(visible.spans);
        return rect ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    win16_region rect = rect_region(device_point(dc, 0, args + 6u), device_point(dc, 1, args + 4u),
                                     device_point(dc, 0, args + 2u), device_point(dc, 1, args));
    *value = combine_regions(&dc->clip, &visible, &rect, ordinal == INTERSECT_CLIP_RECT ? REGION_AND : REGION_DIFF);
    release_spans(visible.spans);
    return XXEMUL_STATUS_OK;
}

static xxemul_status display_escape(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    enum { QUERY_ESCSUPPORT = 8, GET_TECHNOLOGY = 20 };
    uint16_t code = win16_u16(args + 10u);
    if (code == QUERY_ESCSUPPORT && win16_u16(args + 8u) >= 2u) {
        const uint8_t *query = win16_guest_pointer(process, win16_u32(args + 4u), 2u, 0);
        if (!query) return XXEMUL_STATUS_ADDRESS_FAULT;
        *value = win16_u16(query) == QUERY_ESCSUPPORT || win16_u16(query) == GET_TECHNOLOGY;
    } else if (code == GET_TECHNOLOGY) {
        static const char technology[] = "DISPLAY";
        uint8_t *output = win16_guest_pointer(process, win16_u32(args), sizeof(technology), 1);
        if (!output) return XXEMUL_STATUS_ADDRESS_FAULT;
        memcpy(output, technology, sizeof(technology));
        *value = 1u;
    }
    /* A display DC reports zero for unsupported printer or private escapes. */
    return XXEMUL_STATUS_OK;
}

struct vector_raster {
    struct win16_blit_surface target;
    uint8_t *dib;
    uint32_t *pixels;
    int32_t left, top, right, bottom, pen_width;
    uint32_t pen, brush, background, mask;
    unsigned hatch;
    int has_pen, has_brush;
};

static int open_vector_raster(xxemul_win16 *process, const win16_dc *dc, struct vector_raster *raster)
{
    struct win16_blit_surface *target = &raster->target;
    if (!blit_surface(process, dc, target) || !open_blit_target(process, dc, target, &raster->dib, &raster->pixels)) return 0;
    raster->right = target->width;
    raster->bottom = target->height - target->origin_y;
    clip_dc_bounds(dc, 0, 0, &raster->left, &raster->top, &raster->right, &raster->bottom);
    uint32_t pen = pen_argb(process, dc, &raster->pen_width);
    uint32_t brush = brush_argb(process, dc, dc->brush);
    uint32_t background = dc_color_argb(process, dc, dc->background_color);
    raster->has_pen = pen != 0u;
    raster->has_brush = brush != 0u;
    raster->pen = blit_color_sample(target, pen & UINT32_C(0x00ffffff));
    raster->brush = blit_color_sample(target, brush & UINT32_C(0x00ffffff));
    raster->background = blit_color_sample(target, background & UINT32_C(0x00ffffff));
    raster->hatch = brush_hatch(process, dc->brush);
    raster->mask = surface_mask(target);
    return 1;
}

static void vector_pixel(const struct vector_raster *raster, int32_t x, int32_t y, int border)
{
    const win16_dc *dc = raster->target.dc;
    uint32_t sample = raster->pen;
    if (!border) {
        if (!raster->has_brush) return;
        int foreground = hatch_foreground(raster->hatch, x, y);
        if (!foreground && dc->background_mode == TRANSPARENT) return;
        sample = foreground ? raster->brush : raster->background;
    }
    if (dc->rop2 != R2_COPYPEN)
        sample = binary_raster(dc->rop2, sample, blit_sample(&raster->target, x, y)) & raster->mask;
    blit_store_sample(&raster->target, raster->dib, raster->pixels, x, y, sample);
}

/* The ellipse is a rounded rectangle with radii equal to its half-extents.
 * Sample at pixel centres so the right and bottom edges are exclusive. */
static int rounded_contains(double x, double y, double half_w, double half_h, double rx, double ry)
{
    if (x >= half_w || y >= half_h) return 0;
    if (rx <= 0.0 || ry <= 0.0 || x <= half_w - rx || y <= half_h - ry) return 1;
    double dx = (x - half_w + rx) / rx, dy = (y - half_h + ry) / ry;
    return dx * dx + dy * dy <= 1.0;
}

static int on_radius(double x, double y, double dx, double dy, double width)
{
    double cross = dx * y - dy * x;
    return dx * x + dy * y >= 0.0 && cross * cross <= width * width * (dx * dx + dy * dy) * 0.25;
}

static uint16_t draw_shape(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args, uint16_t ordinal)
{
    int angular = ordinal == DRAW_ARC || ordinal == DRAW_PIE;
    const uint8_t *rect = args + (angular ? 8u : ordinal == DRAW_ROUND_RECT ? 4u : 0u);
    win16_region box = rect_region(device_point(dc, 0, rect + 6u), device_point(dc, 1, rect + 4u),
                                   device_point(dc, 0, rect + 2u), device_point(dc, 1, rect));
    const int32_t *b = box.bounds;
    if (region_kind(&box) == NULL_REGION) return 0u;
    struct vector_raster raster = {0};
    if (!open_vector_raster(process, dc, &raster)) return 0u;
    double half_w = (b[2] - b[0]) * 0.5, half_h = (b[3] - b[1]) * 0.5;
    double cx = b[0] + half_w, cy = b[1] + half_h;
    double rx = half_w, ry = half_h;
    if (ordinal == DRAW_RECTANGLE) rx = ry = 0.0;
    if (ordinal == DRAW_ROUND_RECT) {
        rx = minimum(b[2] - b[0], abs((int16_t)win16_u16(args + 2u))) * 0.5;
        ry = minimum(b[3] - b[1], abs((int16_t)win16_u16(args))) * 0.5;
    }
    double sx = 0, sy = 0, ex = 0, ey = 0;
    if (angular) {
        /* Use an upward y axis for the counterclockwise sweep. */
        sx = device_point(dc, 0, args + 6u) - cx;
        sy = cy - device_point(dc, 1, args + 4u);
        ex = device_point(dc, 0, args + 2u) - cx;
        ey = cy - device_point(dc, 1, args);
    }
    double width = raster.pen_width;
    for (int32_t j = maximum(b[1], raster.top); j < minimum(b[3], raster.bottom); ++j) {
        for (int32_t i = maximum(b[0], raster.left); i < minimum(b[2], raster.right); ++i) {
            double x = i + 0.5 - cx, y = cy - j - 0.5;
            if (!rounded_contains(fabs(x), fabs(y), half_w, half_h, rx, ry)) continue;
            int edge = raster.has_pen && !rounded_contains(fabs(x), fabs(y), half_w - width, half_h - width,
                                                           rx - width, ry - width);
            if (angular) {
                int after_start = sx * y >= sy * x, before_end = x * ey >= y * ex;
                int swept = sx * ey > sy * ex ? after_start && before_end : after_start || before_end;
                if (ordinal == DRAW_ARC) {
                    if (!swept || !edge) continue;
                } else if (raster.has_pen && (sx != ex || sy != ey) &&
                           (on_radius(x, y, sx, sy, width) || on_radius(x, y, ex, ey, width))) edge = 1;
                else if (!swept) continue;
            }
            vector_pixel(&raster, i, j, edge);
        }
    }
    return 1u;
}

struct vector_point {
    int16_t x, y;
};

static int compare_intersections(const void *a, const void *b)
{
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return (x > y) - (x < y);
}

static xxemul_status draw_polygon(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args,
                                  int closed, uint32_t *value)
{
    int count = (int16_t)win16_u16(args);
    if (count < 2) return XXEMUL_STATUS_OK;
    const uint8_t *points = win16_guest_pointer(process, win16_u32(args + 2u), (size_t)count * 4u, 0);
    if (!points) return XXEMUL_STATUS_ADDRESS_FAULT;
    struct vector_raster raster = {0};
    if (!open_vector_raster(process, dc, &raster)) return XXEMUL_STATUS_OK;
    struct vector_point *path = malloc((size_t)count * sizeof(*path));
    if (!path) return XXEMUL_STATUS_OUT_OF_MEMORY;
    int32_t top = INT16_MAX, bottom = INT16_MIN;
    for (int i = 0; i < count; ++i) {
        path[i].x = device_point(dc, 0, points + 4 * i);
        path[i].y = device_point(dc, 1, points + 4 * i + 2);
        top = minimum(top, path[i].y);
        bottom = maximum(bottom, path[i].y);
    }
    if (closed && raster.has_brush && count >= 3) {
        int32_t *edges = malloc((size_t)count * sizeof(*edges));
        if (!edges) { free(path); return XXEMUL_STATUS_OUT_OF_MEMORY; }
        /* Alternate fill: only one of two adjacent edges owns a shared vertex. */
        for (int32_t y = maximum(top, raster.top); y < minimum(bottom, raster.bottom); ++y) {
            size_t n = 0;
            for (int i = 0; i < count; ++i) {
                struct vector_point a = path[i], b = path[(i + 1) % count];
                if ((a.y > y) == (b.y > y)) continue;
                double x = a.x + (y + 0.5 - a.y) * (b.x - a.x) / (b.y - a.y);
                edges[n++] = (int32_t)ceil(x - 0.5);
            }
            qsort(edges, n, sizeof(*edges), compare_intersections);
            for (size_t i = 0; i + 1 < n; i += 2)
                for (int32_t x = maximum(edges[i], raster.left); x < minimum(edges[i + 1], raster.right); ++x)
                    vector_pixel(&raster, x, y, 0);
        }
        free(edges);
    }
    *value = 1u;
    if (raster.has_pen) {
        /* Polygon and Polyline leave the DC's current point unchanged. */
        win16_dc stroke = *dc;
        stroke.current_x = path[0].x;
        stroke.current_y = path[0].y;
        for (int i = 1; i < count + closed; ++i) {
            struct vector_point end = path[i % count];
            if (!draw_line(process, &stroke, end.x, end.y)) { *value = 0u; break; }
        }
    }
    free(path);
    return XXEMUL_STATUS_OK;
}
