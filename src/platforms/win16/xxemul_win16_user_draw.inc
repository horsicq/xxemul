/* SPDX-License-Identifier: MIT */
/* USER draws into the same selected bitmaps and client canvases as GDI. */
enum { USER_ICON_SIZE = 32 }; /* SM_CXICON and SM_CYICON */

struct win16_user_icon {
    struct win16_blit_surface image;
    const uint8_t *mask;
    size_t mask_stride;
    unsigned system;
};

/* A group directory refers to separate RT_ICON resources. The height in
 * each DIB includes both the XOR image and the one-bit AND mask. */
static int user_icon_image(const xxemul_win16 *process, uint16_t handle, struct win16_user_icon *icon)
{
    if (handle >= WIN16_SYSTEM_ICON_BASE) {
        unsigned index = handle - WIN16_SYSTEM_ICON_BASE;
        if (index >= sizeof(process->system_icon_references) / sizeof(*process->system_icon_references) ||
            !process->system_icon_references[index]) return 0;
        icon->system = index;
        return 1;
    }
    unsigned index = handle - WIN16_MODULE_ICON_BASE;
    if (index >= sizeof(process->module_icons) / sizeof(*process->module_icons)) return 0;
    const uint8_t *group = process->module_icons[index].resource;
    size_t length = process->module_icons[index].length;
    if (!group || length < 6u || !process->module_icons[index].references) return 0;
    unsigned count = win16_u16(group + 4u);
    if (count > (length - 6u) / 14u) return 0;
    int best = INT32_MAX;
    for (unsigned i = 0u; i < count; ++i) {
        const uint8_t *item = group + 6u + i * 14u, *dib;
        size_t bytes;
        if (xxemul_win16_resources_slice(process->resources, 3u, win16_u16(item + 12u), &dib, &bytes) != XXEMUL_STATUS_OK)
            continue;
        win16_dib_layout layout;
        if (!parse_bitmap_header(dib, bytes, &layout) || (layout.height & 1u)) continue;
        layout.height /= 2u;
        layout.pixel_bytes /= 2u;
        size_t offset = layout.header_size + layout.colors * layout.color_size;
        size_t stride = ((size_t)layout.width + 31u) / 32u * 4u;
        if (offset > bytes || layout.pixel_bytes > bytes - offset ||
            stride * layout.height > bytes - offset - layout.pixel_bytes) continue;
        int distance = abs(layout.width - USER_ICON_SIZE) + abs(layout.height - USER_ICON_SIZE);
        if (distance > best || (distance == best && layout.depth <= icon->image.layout.depth)) continue;
        best = distance;
        icon->image = (struct win16_blit_surface){.layout = layout, .dib = dib, .width = layout.width, .height = layout.height,
            .top_down = layout.header_size == 40u && (int32_t)win16_u32(dib + 8u) < 0};
        icon->mask = dib + offset + layout.pixel_bytes;
        icon->mask_stride = stride;
    }
    return icon->image.dib != NULL;
}

/* Original built-in symbols for the six stock IDI_* handles. */
static int user_system_icon(unsigned id, int x, int y, uint32_t *rgb)
{
    int dx = x - 15, dy = y - 15, r2 = dx * dx + dy * dy;
    const uint32_t white = 0xffffffu, black = 0u, blue = 0x0000a0u;
    if (!id) {
        if (x < 2 || x > 29 || y < 4 || y > 27) return 0;
        if (x == 2 || x == 29 || y == 4 || y == 27 || y == 10) *rgb = black;
        else if (y < 10) *rgb = x < 8 ? white : blue;
        else *rgb = x > 6 && x < 24 && (y == 15 || y == 19 || y == 23) ? black : white;
    } else if (id == 3u) {
        int edge = y - 2 * abs(dx);
        if (edge < 0 || y > 28) return 0;
        *rgb = edge < 3 || y >= 27 || (abs(dx) < 2 && ((y >= 10 && y <= 18) || (y >= 21 && y <= 23))) ?
               black : 0xffff00u;
    } else if (id == 5u) {
        if (abs(dx) > 13 || abs(dy) > 13) return 0;
        static const uint32_t panels[] = {0xd02820u, 0x208000u, 0x0040c0u, 0xffc000u};
        *rgb = !dx || !dy || abs(dx) == 13 || abs(dy) == 13 ? black : panels[(x > 15) + 2 * (y > 15)];
    } else {
        if (r2 > 225) return 0;
        if (r2 >= 196) *rgb = black;
        else if (id == 1u) *rgb = abs(abs(dx) - abs(dy)) <= 2 && r2 < 125 ? white : 0xd00000u;
        else if (id == 2u) {
            int ring = dx * dx + (dy + 5) * (dy + 5);
            int mark = (ring >= 10 && ring <= 36 && (dy < -5 || dx >= 0)) ||
                       (abs(dx) < 2 && ((dy >= 0 && dy <= 4) || (dy >= 7 && dy <= 9)));
            *rgb = mark ? blue : white;
        } else *rgb = (abs(dx) < 2 && ((dy >= -9 && dy <= -7) || (dy >= -3 && dy <= 7))) ||
                      (abs(dx) < 5 && dy >= 7 && dy <= 8) ? blue : white;
    }
    return 1;
}

static int user_icon_pixel(const struct win16_user_icon *icon, int x, int y, uint32_t *rgb, int *keep)
{
    const struct win16_blit_surface *source = &icon->image;
    if (!source->dib) return user_system_icon(icon->system, x, y, rgb);
    x = x * source->width / USER_ICON_SIZE;
    y = y * source->height / USER_ICON_SIZE;
    size_t row = source->top_down ? (size_t)y : (size_t)(source->height - y - 1);
    *keep = (icon->mask[row * icon->mask_stride + (size_t)x / 8u] >> (7 - x % 8)) & 1;
    *rgb = blit_rgb(source, blit_sample(source, x, y));
    return !*keep || *rgb;
}

static int user_read_rect(const xxemul_win16 *process, uint32_t address, int32_t rect[4])
{
    const uint8_t *data = win16_guest_pointer(process, address, 8u, 0);
    if (!data) return 0;
    for (unsigned i = 0u; i < 4u; ++i) rect[i] = (int16_t)win16_u16(data + 2u * i);
    return 1;
}

static xxemul_status user_scroll_window(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    uint16_t window = win16_u16(args + 12u);
    int16_t dx = (int16_t)win16_u16(args + 10u), dy = (int16_t)win16_u16(args + 8u);
    uint32_t scroll = win16_u32(args + 4u), clip = win16_u32(args);
    const win16_dc dc = {.window = window};
    int32_t width, height, origin;
    if (!window || !valid_window(process, window) || !canvas_size(process, &dc, &width, &height, &origin))
        return XXEMUL_STATUS_OK;
    int32_t area[4] = {0, 0, width, height - origin};
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t address = i ? clip : scroll;
        int32_t bounds[4];
        if (!address) continue;
        if (!user_read_rect(process, address, bounds)) return XXEMUL_STATUS_ADDRESS_FAULT;
        area[0] = maximum(area[0], bounds[0]);
        area[1] = maximum(area[1], bounds[1]);
        area[2] = minimum(area[2], bounds[2]);
        area[3] = minimum(area[3], bounds[3]);
    }
    *value = 1u;
    if (!dx && !dy) return XXEMUL_STATUS_OK;
    if (!scroll) win16_scroll_children(process, window, dx, dy);
    if (area[0] >= area[2] || area[1] >= area[3]) return XXEMUL_STATUS_OK;

    int32_t left = area[0] + maximum(dx, 0), right = area[2] + minimum(dx, 0);
    int32_t top = area[1] + maximum(dy, 0), bottom = area[3] + minimum(dy, 0);
    struct win16_window_pixels *canvas = *window_pixels_link(process, window);
    if (canvas && left < right && top < bottom && canvas->width == (unsigned)width && canvas->height == (unsigned)height) {
        /* Copy rows in overlap-safe order, including transparent pixels. */
        for (int32_t n = 0; n < bottom - top; ++n) {
            int32_t y = (dy > 0 ? bottom - 1 - n : top + n) + origin;
            memmove(canvas->pixels + (size_t)y * width + left,
                    canvas->pixels + (size_t)(y - dy) * width + (left - dx),
                    (size_t)(right - left) * sizeof(*canvas->pixels));
        }
    }
    /* A pending dirty rectangle moves with the pixels it describes. When
     * only part scrolls, keep the old bounds as well as the moved part. */
    struct win16_invalid_window *pending = *find_invalid_window(process, window);
    if (pending) {
        const int32_t *old = pending->rect;
        int32_t moved[4] = {maximum(left, old[0] + dx), maximum(top, old[1] + dy),
                            minimum(right, old[2] + dx), minimum(bottom, old[3] + dy)};
        if (old[0] >= area[0] && old[1] >= area[1] && old[2] <= area[2] && old[3] <= area[3]) {
            if (moved[0] < moved[2] && moved[1] < moved[3]) memcpy(pending->rect, moved, sizeof(moved));
            else discard_invalid_window(process, window);
        } else {
            xxemul_status status = invalidate_bounds(process, window, moved, 0);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    /* The update region stores a bounding box. A diagonal move uncovers
     * an L-shaped strip whose bounding box is the entire scroll area. */
    if (!dy && left < right) area[dx > 0 ? 2 : 0] = dx > 0 ? left : right;
    if (!dx && top < bottom) area[dy > 0 ? 3 : 1] = dy > 0 ? top : bottom;
    return invalidate_bounds(process, window, area, 1);
}

xxemul_status win16_user_draw(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    *value = 0u;
    if (ordinal == 61u) return user_scroll_window(process, args, value);
    const win16_dc *dc = get_dc_slot(process, win16_u16(args + (ordinal == 82u ? 4u : 6u)));
    struct win16_blit_surface target = {0};
    if (!live_dc(process, dc) || !blit_surface(process, dc, &target)) return XXEMUL_STATUS_OK;
    int32_t rect[4];
    struct win16_user_icon icon = {0};
    uint32_t frame = 0u, blank = 0u;
    unsigned hatch = 0u;
    if (ordinal == 84u) {
        if (!user_icon_image(process, win16_u16(args), &icon)) return XXEMUL_STATUS_OK;
        rect[0] = (int32_t)mapped_coordinate(dc, 0u, (int16_t)win16_u16(args + 4u), 0);
        rect[1] = (int32_t)mapped_coordinate(dc, 1u, (int16_t)win16_u16(args + 2u), 0);
        if (rect[0] >= target.width || rect[1] >= target.height - target.origin_y) {
            *value = 1u;
            return XXEMUL_STATUS_OK;
        }
        rect[2] = rect[0] + USER_ICON_SIZE;
        rect[3] = rect[1] + USER_ICON_SIZE;
    } else {
        uint32_t address = win16_u32(args + (ordinal == 83u ? 2u : 0u));
        if (!address) return XXEMUL_STATUS_OK;
        if (!user_read_rect(process, address, rect)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (rect[0] >= rect[2] || rect[1] >= rect[3]) return XXEMUL_STATUS_OK;
        for (unsigned axis = 0u; axis < 2u; ++axis) {
            int32_t a = (int32_t)mapped_coordinate(dc, axis, rect[axis], 0);
            int32_t b = (int32_t)mapped_coordinate(dc, axis, rect[axis + 2u], 0);
            rect[axis] = minimum(a, b);
            rect[axis + 2u] = maximum(a, b);
        }
        if (ordinal == 83u) {
            uint16_t brush = win16_u16(args);
            uint32_t color = brush_argb(process, dc, brush);
            if (!color) { *value = brush == STOCK_NULL_BRUSH; return XXEMUL_STATUS_OK; }
            frame = blit_color_sample(&target, color & UINT32_C(0x00ffffff));
            hatch = brush_hatch(process, brush);
            blank = blit_color_sample(&target, dc_color_argb(process, dc, dc->background_color) & UINT32_C(0x00ffffff));
        }
    }
    int32_t left = maximum(0, rect[0]), top = maximum(0, rect[1]);
    int32_t right = minimum(rect[2], target.width), bottom = minimum(rect[3], target.height - target.origin_y);
    clip_dc_bounds(dc, 0, 0, &left, &top, &right, &bottom);
    *value = 1u;
    if (left >= right || top >= bottom) return XXEMUL_STATUS_OK;
    uint8_t *dib = NULL;
    uint32_t *canvas = NULL;
    if (!open_blit_target(process, dc, &target, &dib, &canvas)) { *value = 0u; return XXEMUL_STATUS_OK; }
    win16_window_look look = {0};
    if (canvas && ordinal != 83u) (void)win16_get_window_look(process, dc->window, &look);
    for (int32_t y = top; y < bottom; ++y) {
        for (int32_t x = left; x < right; ++x) {
            if (!clip_contains(dc, x, y)) continue;
            uint32_t sample = frame, previous = 0u;
            if (ordinal != 83u) {
                /* The class brush shows through undrawn canvas pixels. */
                previous = canvas && !canvas[(size_t)(y + target.origin_y) * target.width + x] ?
                           look.background & UINT32_C(0x00ffffff) : blit_sample(&target, x, y);
            }
            if (ordinal == 82u) sample = previous ^ surface_mask(&target);
            else if (ordinal == 83u) {
                if (x != rect[0] && y != rect[1] && x != rect[2] - 1 && y != rect[3] - 1) continue;
                if (!hatch_foreground(hatch, x, y)) {
                    if (dc->background_mode == TRANSPARENT) continue;
                    sample = blank;
                }
            } else {
                uint32_t rgb;
                int keep = 0;
                if (!user_icon_pixel(&icon, x - rect[0], y - rect[1], &rgb, &keep)) continue;
                if (keep) rgb ^= blit_rgb(&target, previous);
                sample = blit_color_sample(&target, rgb);
            }
            blit_store_sample(&target, dib, canvas, x, y, sample);
        }
    }
    return XXEMUL_STATUS_OK;
}
