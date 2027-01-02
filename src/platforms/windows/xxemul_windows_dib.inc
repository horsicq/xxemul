/* SPDX-License-Identifier: MIT */
/* Device independent bitmaps of the program as pixels: every depth, RLE,
 * bit masks, palette indices, and the functions that draw them. */
#define WIN_DIB_SKIPPED UINT32_C(0xff000000) /* a pixel that RLE data leaves out */
typedef struct win_dib {
    int32_t width, rows;
    int top_down;
    unsigned bits;
    uint32_t compression, header_size, image_size, table_size;
    uint32_t colors[256], color_count, masks[3];
} win_dib;

/* The header and the colors. 0: an error was set, or *status. */
static int win_dib_open(xxemul_windows *p, uint64_t info, uint32_t usage, const win_gui_object *dc, win_dib *dib, xxemul_status *status)
{
    uint8_t header[40], table[1024];
    memset(dib, 0, sizeof(*dib));
    if (!win_read(p, info, header, 4u)) goto fault;
    dib->header_size = win_le32(header);
    if (usage > 1u || (dib->header_size != 12u && (dib->header_size < 40u || dib->header_size > 124u))) goto invalid;
    if (!win_read(p, info, header, dib->header_size == 12u ? 12u : 40u)) goto fault;
    int64_t height;
    unsigned planes;
    uint32_t used = 0u;
    if (dib->header_size == 12u) {
        dib->width = win_le16(header + 4u);
        height = win_le16(header + 6u);
        planes = win_le16(header + 8u);
        dib->bits = win_le16(header + 10u);
    } else {
        dib->width = (int32_t)win_le32(header + 4u);
        height = (int32_t)win_le32(header + 8u);
        planes = win_le16(header + 12u);
        dib->bits = win_le16(header + 14u);
        dib->compression = win_le32(header + 16u);
        dib->image_size = win_le32(header + 20u);
        used = win_le32(header + 32u);
    }
    dib->top_down = height < 0;
    if (height < 0) height = -height;
    if (dib->compression > 3u && dib->compression != 6u) { /* JPEG and PNG for printers */
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 0;
    }
    if (dib->width <= 0 || !height || dib->width > 32767 || height > 32767 || planes != 1u ||
        (dib->bits != 1u && dib->bits != 4u && dib->bits != 8u && dib->bits != 16u && dib->bits != 24u && dib->bits != 32u) ||
        (dib->compression == 1u && dib->bits != 8u) || (dib->compression == 2u && dib->bits != 4u) ||
        (dib->compression >= 3u && dib->bits != 16u && dib->bits != 32u) || (dib->top_down && (dib->compression == 1u || dib->compression == 2u)))
        goto invalid;
    dib->rows = (int32_t)height;
    uint64_t at = info + dib->header_size;
    if (dib->compression >= 3u) {
        if (!win_read(p, info + 40u, header, 12u)) goto fault;
        for (unsigned i = 0u; i < 3u; ++i) dib->masks[i] = win_le32(header + i * 4u);
        if (dib->header_size == 40u) at = info + (dib->compression == 6u ? 56u : 52u);
    } else {
        for (unsigned i = 0u; i < 3u; ++i) dib->masks[i] = dib->bits == 16u ? UINT32_C(0x7c00) >> (i * 5u) : UINT32_C(0xff0000) >> (i * 8u);
    }
    uint32_t count = dib->bits > 8u ? 0u : 1u << dib->bits;
    if (used && used < count) count = used;
    dib->color_count = count;
    const uint32_t entry = usage ? 2u : dib->header_size == 12u ? 3u : 4u;
    dib->table_size = (uint32_t)(at - info) + (dib->bits > 8u ? used * 4u : count * entry);
    if (count && !win_read(p, at, table, (size_t)count * entry)) goto fault;
    const win_gui_object *palette = NULL;
    if (usage && count) {
        const uint64_t handle = dc && dc->palette ? dc->palette : win_gdi_default_palette(p);
        palette = win_gui_at(p, handle);
    }
    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *value = table + i * entry;
        if (!usage) dib->colors[i] = (uint32_t)value[2] << 16u | (uint32_t)value[1] << 8u | value[0];
        else if (palette && palette->resource_size) dib->colors[i] = palette->palette_entries[win_le16(value) % palette->resource_size];
    }
    return 1;
invalid:
    p->last_error = 87u;
    return 0;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 0;
}

static uint32_t win_dib_channel(uint32_t value, uint32_t mask)
{
    if (!mask) return 0u;
    while (!(mask & 1u)) {
        mask >>= 1u;
        value >>= 1u;
    }
    value &= mask;
    while (mask > 255u) {
        mask >>= 1u;
        value >>= 1u;
    }
    unsigned width = 0u;
    for (uint32_t i = mask; i; i >>= 1u) ++width;
    if (width >= 8u) return value;
    uint32_t result = 0u; /* the high bits fill the low ones */
    for (int shift = 8 - (int)width; shift > -(int)width; shift -= (int)width) result |= shift >= 0 ? value << shift : value >> -shift;
    return result & 255u;
}

static void win_dib_rle(const win_dib *dib, const uint8_t *data, size_t size, int32_t lines, uint32_t *pixels)
{
    int64_t x = 0, y = 0;
    for (size_t at = 0u; at + 1u < size;) {
        const unsigned count = data[at], value = data[at + 1u];
        unsigned run = count;
        const uint8_t *literal = NULL;
        at += 2u;
        if (!count) {
            if (value == 1u) return;
            if (!value) {
                x = 0;
                ++y;
                continue;
            }
            if (value == 2u) {
                if (at + 1u >= size) return;
                x += data[at];
                y += data[at + 1u];
                at += 2u;
                continue;
            }
            const size_t bytes = dib->bits == 8u ? value : (value + 1u) / 2u;
            if (bytes > size - at) return;
            literal = data + at;
            run = value;
            at += (bytes + 1u) & ~(size_t)1u;
        }
        for (unsigned i = 0u; i < run; ++i, ++x) {
            const unsigned byte = literal ? literal[dib->bits == 8u ? i : i / 2u] : value;
            const unsigned index = dib->bits == 8u ? byte : i & 1u ? byte & 15u : byte >> 4u;
            if (x < dib->width && y < lines) pixels[(size_t)(lines - 1 - y) * (uint32_t)dib->width + (size_t)x] = dib->colors[index];
        }
    }
}

/* lines scan lines as 0xaarrggbb, the top one first. */
static uint32_t *win_dib_pixels(xxemul_windows *p, const win_dib *dib, uint64_t address, int32_t lines, xxemul_status *status)
{
    const size_t stride = ((size_t)dib->width * dib->bits + 31u) / 32u * 4u;
    const int packed = dib->compression == 1u || dib->compression == 2u;
    const size_t size = packed ? dib->image_size : stride * (size_t)lines;
    if ((uint64_t)dib->width * (uint32_t)lines > 16u * 1024u * 1024u || size > 64u * 1024u * 1024u) {
        p->last_error = 8u;
        return NULL;
    }
    uint32_t *pixels = (uint32_t *)calloc((size_t)dib->width * (size_t)lines + 1u, sizeof(*pixels));
    uint8_t *data = (uint8_t *)malloc(size + 1u);
    if (!pixels || !data) {
        p->last_error = 8u;
        goto failed;
    }
    if (size && !win_read(p, address, data, size)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto failed;
    }
    if (packed) {
        for (size_t i = 0u; i < (size_t)dib->width * (size_t)lines; ++i) pixels[i] = WIN_DIB_SKIPPED;
        win_dib_rle(dib, data, size, lines, pixels);
    } else for (int32_t y = 0; y < lines; ++y) {
        const uint8_t *row = data + stride * (size_t)(dib->top_down ? y : lines - 1 - y);
        uint32_t *out = pixels + (size_t)y * (uint32_t)dib->width;
        for (int32_t x = 0; x < dib->width; ++x) {
            if (dib->bits <= 8u) {
                const unsigned bit = (unsigned)x * dib->bits;
                out[x] = dib->colors[row[bit / 8u] >> (8u - dib->bits - (bit & 7u)) & ((1u << dib->bits) - 1u)];
            } else if (dib->bits == 24u) out[x] = (uint32_t)row[x * 3 + 2] << 16u | (uint32_t)row[x * 3 + 1] << 8u | row[x * 3];
            else if (dib->bits == 32u && !dib->compression) out[x] = win_le32(row + (size_t)x * 4u);
            else {
                const uint32_t value = dib->bits == 16u ? win_le16(row + (size_t)x * 2u) : win_le32(row + (size_t)x * 4u);
                out[x] = win_dib_channel(value, dib->masks[0]) << 16u | win_dib_channel(value, dib->masks[1]) << 8u |
                         win_dib_channel(value, dib->masks[2]);
            }
        }
    }
    free(data);
    return pixels;
failed:
    free(data);
    free(pixels);
    return NULL;
}

/* One of the 256 raster operations; its bits are indexed by pattern, source, destination. */
static uint32_t win_gdi_rop3(unsigned truth, uint32_t pattern, uint32_t source, uint32_t dest)
{
    uint32_t result = 0u;
    for (unsigned i = 0u; i < 8u; ++i)
        if (truth >> i & 1u) result |= (i & 4u ? pattern : ~pattern) & (i & 2u ? source : ~source) & (i & 1u ? dest : ~dest);
    return result;
}

static void win_dib_store(xxemul_windows *p, const win_gui_object *dc, win_gui_object *dst, int64_t x, int64_t y, uint32_t pixel, unsigned truth)
{
    if (x < 0 || y < 0 || x >= dst->width || y >= dst->height || !win_gdi_clip(p, dc, (int32_t)x, (int32_t)y)) return;
    const int monochrome = dst->style == 1u && !dst->dib_section;
    if (monochrome) pixel = (pixel & 255u) + (pixel >> 8u & 255u) + (pixel >> 16u & 255u) > 382u ? UINT32_MAX : 0u;
    if (truth != 0xccu) {
        const uint32_t before = win_gdi_pixel(p, dst, (int32_t)x, (int32_t)y);
        uint32_t pattern = win_gdi_brush_pixel(p, dc, win_gui_at(p, dc->brush), (int32_t)x, (int32_t)y);
        if (monochrome) pattern = pattern ? UINT32_MAX : 0u;
        pixel = win_gdi_rop3(truth, pattern, pixel, before);
    }
    win_gdi_pixel_store(p, dst, (int32_t)x, (int32_t)y, monochrome ? (pixel & 0xffffffu) != 0u : pixel);
}

static int32_t win_gdi_axis(const win_gui_object *dc, unsigned axis, int64_t value, int inverse, int length);
static int32_t win_gdi_dx(const win_gui_object *dc, int64_t x);
static int32_t win_gdi_dy(const win_gui_object *dc, int64_t y);

/* A rectangle of pixels, or of a bitmap object, that is stretched. */
typedef struct win_stretch_source {
    const uint32_t *pixels;
    win_gui_object *bitmap;
    const uint32_t *colors; /* of a monochrome bitmap: for 0 and for 1 */
    int32_t stride, rows;
    int64_t x, y, width, height;
    int mirror, flip;
} win_stretch_source;

static uint32_t win_stretch_mode(const win_gui_object *dc)
{
    return dc->mapping.stretch ? dc->mapping.stretch - 1u : 1u;
}

static int win_stretch_at(xxemul_windows *p, const win_stretch_source *s, int64_t x, int64_t y, uint32_t *pixel)
{
    x = s->x + (s->mirror ? s->width - 1 - x : x);
    y = s->y + (s->flip ? s->height - 1 - y : y);
    if (x < 0 || y < 0 || x >= s->stride || y >= s->rows) return 0;
    *pixel = s->bitmap ? win_gdi_pixel(p, s->bitmap, (int32_t)x, (int32_t)y) : s->pixels[(size_t)y * (uint32_t)s->stride + (size_t)x];
    if (s->colors) *pixel = s->colors[*pixel != 0u];
    return 1;
}

/* BLACKONWHITE joins the source pixels that are left out by AND, WHITEONBLACK by OR. */
static uint32_t win_stretch_shrunk(xxemul_windows *p, const win_stretch_source *s, unsigned mode, int64_t column, int64_t row,
                                   int64_t cx, int64_t cy, uint32_t pixel)
{
    const int64_t right = (2 * column + 1) * s->width / (2 * cx), bottom = (2 * row + 1) * s->height / (2 * cy);
    const int64_t left = cx >= s->width ? right : column ? (2 * column - 1) * s->width / (2 * cx) + 1 : 0;
    const int64_t top = cy >= s->height ? bottom : row ? (2 * row - 1) * s->height / (2 * cy) + 1 : 0;
    for (int64_t v = top; v <= bottom; ++v)
        for (int64_t u = left; u <= right; ++u) {
            uint32_t other;
            if (win_stretch_at(p, s, u, v, &other)) pixel = mode == 1u ? pixel & other : pixel | other;
        }
    return pixel;
}

/* HALFTONE: the mean of the covered pixels where it shrinks, the nearest pixel
 * where it enlarges. Windows sharpens the result as well. */
static void win_stretch_halftone(const uint32_t *from, int32_t source_width, int32_t source_height, uint32_t *to, int32_t width, int32_t height)
{
    for (int32_t y = 0; y < height; ++y)
        for (int32_t x = 0; x < width; ++x) {
            double box[4] = {(double)x * source_width / width, (double)y * source_height / height,
                             (double)(x + 1) * source_width / width, (double)(y + 1) * source_height / height};
            if (width >= source_width) box[2] = (box[0] = win_gdi_stretched(x, source_width, width, 0)) + 1.0;
            if (height >= source_height) box[3] = (box[1] = win_gdi_stretched(y, source_height, height, 0)) + 1.0;
            double sum[4] = {0}, weight = 0.0;
            for (int32_t v = (int32_t)box[1]; v < box[3] && v < source_height; ++v)
                for (int32_t u = (int32_t)box[0]; u < box[2] && u < source_width; ++u) {
                    const double part = (fmin(box[2], u + 1.0) - fmax(box[0], u)) * (fmin(box[3], v + 1.0) - fmax(box[1], v));
                    const uint32_t pixel = from[(size_t)v * (uint32_t)source_width + (uint32_t)u];
                    for (unsigned i = 0u; i < 4u; ++i) sum[i] += part * (pixel >> (i * 8u) & 255u);
                    weight += part;
                }
            uint32_t value = 0u;
            for (unsigned i = 0u; i < 4u && weight > 0.0; ++i) value |= (uint32_t)(sum[i] / weight) << (i * 8u);
            to[(size_t)y * (uint32_t)width + (uint32_t)x] = value;
        }
}

static uint32_t *win_stretch_smooth(xxemul_windows *p, const win_stretch_source *s, int64_t cx, int64_t cy)
{
    if (s->width > 32767 || s->height > 32767 || cx > 32767 || cy > 32767 || s->width * s->height > 16 * 1024 * 1024 || cx * cy > 16 * 1024 * 1024) return NULL;
    uint32_t *from = (uint32_t *)calloc((size_t)(s->width * s->height), sizeof(*from)), *to = (uint32_t *)malloc((size_t)(cx * cy) * sizeof(*to));
    if (from && to) {
        for (int64_t y = 0; y < s->height; ++y)
            for (int64_t x = 0; x < s->width; ++x) (void)win_stretch_at(p, s, x, y, &from[(size_t)(y * s->width + x)]);
        win_stretch_halftone(from, (int32_t)s->width, (int32_t)s->height, to, (int32_t)cx, (int32_t)cy);
    } else {
        free(to);
        to = NULL;
    }
    free(from);
    return to;
}

static uint64_t win_gdi_pat_blt(xxemul_windows *process, const uint64_t *arg, xxemul_status *status);

/* StretchDIBits(dc, x, y, cx, cy, sx, sy, scx, scy, bits, info, usage, rop) */
static int win_stretch_dib(xxemul_windows *p, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    win_gui_object *dc = win_gui_at(p, arg[0]), *dst;
    const unsigned truth = (uint32_t)arg[12] >> 16u & 255u;
    win_dib dib;
    if (!dc || dc->kind != WIN_GUI_DC || dc->owner_id != p->threads[p->thread_current].id) {
        p->last_error = 6u;
        return 1;
    }
    if (!arg[10] || !((truth ^ truth >> 2u) & 0x33u)) { /* no source in the operation */
        const uint64_t fill[6] = {arg[0], arg[1], arg[2], arg[3], arg[4], arg[12]};
        *result = win_gdi_pat_blt(p, fill, status);
        return 1;
    }
    if (!win_dib_open(p, arg[10], (uint32_t)arg[11], dc, &dib, status)) return 1;
    int64_t x = win_gdi_dx(dc, (int32_t)arg[1]), y = win_gdi_dy(dc, (int32_t)arg[2]);
    int64_t cx = win_gdi_axis(dc, 0, (int32_t)arg[3], 0, 1), cy = win_gdi_axis(dc, 1, (int32_t)arg[4], 0, 1);
    int64_t sx = (int32_t)arg[5], scx = (int32_t)arg[7], scy = (int32_t)arg[8], sy = (int64_t)dib.rows - (int32_t)arg[6] - scy;
    if (!cx || !cy || !scx || !scy) return 1;
    /* Windows takes the first rows when a top-down DIB is copied from its origin without stretching. */
    if (dib.top_down && !sx && !(int32_t)arg[6] && cx == scx && cy == scy && cy > 0 && scy <= dib.rows && truth == 0xccu) sy = 0;
    if (!(dst = win_gdi_surface(p, dc, status))) return 1;
    uint32_t *pixels = win_dib_pixels(p, &dib, arg[9], dib.rows, status);
    if (!pixels) return 1;
    const int packed = dib.compression == 1u || dib.compression == 2u;
    const int mirror = (cx < 0) != (scx < 0), flip = (cy < 0) != (scy < 0);
    if (cx < 0) { x += cx + 1; cx = -cx; }
    if (cy < 0) { y += cy + 1; cy = -cy; }
    if (scx < 0) { sx += scx + 1; scx = -scx; }
    if (scy < 0) { sy += scy + 1; scy = -scy; }
    unsigned mode = win_stretch_mode(dc);
    uint32_t *smooth = NULL;
    if (mode == 4u) {
        const win_stretch_source whole = {pixels, NULL, NULL, dib.width, dib.rows, sx, sy, scx, scy, mirror, flip};
        if (packed || !(smooth = win_stretch_smooth(p, &whole, cx, cy))) mode = 3u;
    }
    const int shrink = mode && mode < 3u && !packed && (cx < scx || cy < scy);
    const int64_t first_row = y < 0 ? -y : 0, end_row = y + cy > dst->height ? dst->height - y : cy;
    const int64_t first_column = x < 0 ? -x : 0, end_column = x + cx > dst->width ? dst->width - x : cx;
    for (int64_t row = first_row; row < end_row; ++row) {
        int64_t from_y = (2 * row + 1) * scy / (2 * cy);
        from_y = sy + (flip ? scy - 1 - from_y : from_y);
        if (from_y < 0 || from_y >= dib.rows) continue;
        for (int64_t column = first_column; column < end_column; ++column) {
            int64_t from_x = (2 * column + 1) * scx / (2 * cx);
            from_x = sx + (mirror ? scx - 1 - from_x : from_x);
            if (from_x < 0 || from_x >= dib.width) continue;
            uint32_t pixel = pixels[(size_t)from_y * (uint32_t)dib.width + (size_t)from_x];
            if (packed && pixel == WIN_DIB_SKIPPED) continue;
            if (shrink) {
                const win_stretch_source whole = {pixels, NULL, NULL, dib.width, dib.rows, sx, sy, scx, scy, mirror, flip};
                pixel = win_stretch_shrunk(p, &whole, mode, column, row, cx, cy, pixel);
            } else if (mode == 4u) pixel = smooth[(size_t)(row * cx + column)];
            win_dib_store(p, dc, dst, x + column, y + row, pixel, truth);
        }
    }
    free(smooth);
    free(pixels);
    *result = (uint32_t)(dib.top_down && truth != 0xccu ? -dib.rows : dib.rows);
    return 1;
}

static int win_dib_call(xxemul_windows *p, const char *name, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    win_dib dib;
    if (win_equal(name, "StretchDIBits")) return win_stretch_dib(p, arg, result, status);
    if (win_equal(name, "SetDIBits")) { /* (dc, bitmap, start, lines, bits, info, usage) */
        win_gui_object *bitmap = win_gui_at(p, arg[1]);
        if (!bitmap || bitmap->kind != WIN_GUI_BITMAP) {
            p->last_error = 6u;
            return 1;
        }
        if (!win_dib_open(p, arg[5], (uint32_t)arg[6], win_gui_at(p, arg[0]), &dib, status)) return 1;
        const uint32_t start = (uint32_t)arg[2];
        if (start >= (uint32_t)dib.rows) return 1;
        const int32_t lines = (uint32_t)arg[3] > (uint32_t)dib.rows - start ? dib.rows - (int32_t)start : (int32_t)arg[3];
        uint32_t *pixels = lines ? win_dib_pixels(p, &dib, arg[4], lines, status) : NULL;
        if (!pixels) return 1;
        const int32_t top = dib.rows - (int32_t)start - lines;
        for (int32_t y = 0; y < lines && top + y < bitmap->height; ++y)
            for (int32_t x = 0; x < dib.width && x < bitmap->width; ++x) {
                uint32_t pixel = pixels[(size_t)y * (uint32_t)dib.width + (uint32_t)x];
                if (dib.compression && dib.compression < 3u && pixel == WIN_DIB_SKIPPED) continue;
                if (bitmap->style == 1u && !bitmap->dib_section)
                    pixel = (pixel & 255u) + (pixel >> 8u & 255u) + (pixel >> 16u & 255u) > 382u;
                win_gdi_pixel_store(p, bitmap, x, top + y, pixel);
            }
        free(pixels);
        *result = (uint32_t)lines;
        return 1;
    }
    if (win_equal(name, "SetDIBitsToDevice")) { /* (dc, x, y, cx, cy, sx, sy, start, lines, bits, info, usage) */
        win_gui_object *dc = win_gui_at(p, arg[0]), *dst;
        if (!dc || dc->kind != WIN_GUI_DC) {
            p->last_error = 6u;
            return 1;
        }
        if (!win_dib_open(p, arg[10], (uint32_t)arg[11], dc, &dib, status) || !(dst = win_gdi_surface(p, dc, status))) return 1;
        const uint32_t start = (uint32_t)arg[7];
        if (start >= (uint32_t)dib.rows) return 1;
        const int32_t lines = (uint32_t)arg[8] > (uint32_t)dib.rows - start ? dib.rows - (int32_t)start : (int32_t)arg[8];
        uint32_t *pixels = lines ? win_dib_pixels(p, &dib, arg[9], lines, status) : NULL;
        if (!pixels) return 1;
        const int64_t width = (uint32_t)arg[3], height = (uint32_t)arg[4], sx = (int32_t)arg[5];
        const int64_t top = (int64_t)dib.rows - (int32_t)arg[6] - height, have = (int64_t)dib.rows - start - lines;
        const int64_t left = win_gdi_dx(dc, (int32_t)arg[1]), above = win_gdi_dy(dc, (int32_t)arg[2]);
        for (int64_t y = top < have ? have - top : 0; y < height && top + y < have + lines; ++y)
            for (int64_t x = sx < 0 ? -sx : 0; x < width && sx + x < dib.width; ++x)
                {
                const uint32_t pixel = pixels[(size_t)(top + y - have) * (uint32_t)dib.width + (size_t)(sx + x)];
                if (!dib.compression || dib.compression > 2u || pixel != WIN_DIB_SKIPPED) win_dib_store(p, dc, dst, left + x, above + y, pixel, 0xccu);
            }
        free(pixels);
        const int64_t end = (int64_t)(int32_t)arg[6] + height - start;
        *result = dib.top_down || end > lines ? (uint32_t)lines : end < 0 ? 0u : (uint32_t)end;
        return 1;
    }
    return 0;
}

/* A packed DIB with palette indices, another header or compression as a brush. */
static uint64_t win_dib_any_brush(xxemul_windows *p, uint64_t address, uint32_t usage, xxemul_status *status)
{
    win_dib dib;
    if (!win_dib_open(p, address, usage, NULL, &dib, status)) return 0u;
    if (dib.compression == 1u || dib.compression == 2u) { /* Windows refuses them too */
        p->last_error = 87u;
        return 0u;
    }
    uint32_t *pixels = win_dib_pixels(p, &dib, address + dib.table_size, dib.rows, status);
    if (!pixels) return 0u;
    const uint64_t bitmap = win_gdi_bitmap(p, dib.width, dib.rows, 32u);
    win_gui_object *object = win_gui_at(p, bitmap);
    for (int32_t y = 0; object && y < dib.rows; ++y)
        for (int32_t x = 0; x < dib.width; ++x) win_gdi_pixel_store(p, object, x, y, pixels[(size_t)y * (uint32_t)dib.width + (uint32_t)x]);
    free(pixels);
    return object ? win_gdi_pattern_brush(p, bitmap, 5u) : 0u;
}
