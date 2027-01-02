#include "xxemul/xxemul_unifont.h"

/* Reuse the same cell dimensions as GetTextExtentPoint32. Rasterize only
   the part of a cell inside the surface and optional DrawText rectangle. */
static void win_gdi_text_cell(xxemul_windows *p, win_gui_object *dc, win_gui_object *surface,
                              const win_region_rect *clip, uint32_t cp, int64_t x, int64_t y,
                              int64_t width, int64_t height)
{
    win_region_rect cell = win_gdi_map_box(dc, x, y, x + width, y + height, 0);
    x = cell.left;
    y = cell.top;
    width = cell.right - x;
    height = cell.bottom - y;
    int64_t left = x > clip->left ? x : clip->left, top = y > clip->top ? y : clip->top;
    int64_t right = x + width < clip->right ? x + width : clip->right;
    int64_t bottom = y + height < clip->bottom ? y + height : clip->bottom;
    if (left >= right || top >= bottom) return;
    int columns;
    const uint8_t *glyph = xxemul_unifont_glyph(cp, &columns);
    if (!glyph) glyph = xxemul_unifont_glyph('?', &columns);
    if (!glyph) return;
    uint32_t ink = win_gdi_rgb((uint32_t)dc->icon[1]), background = win_gdi_rgb((uint32_t)dc->icon[0]);
    for (int32_t row = (int32_t)top; row < bottom; ++row) {
        const uint8_t *bits = glyph + (row - y) * 16 / height * (columns / 8);
        for (int32_t col = (int32_t)left; col < right; ++col) {
            unsigned bit = (unsigned)((col - x) * columns / width);
            int set = bits[bit / 8u] & (0x80u >> (bit % 8u));
            if ((set || dc->id != 1u) && win_gdi_clip(p, dc, col, row))
                win_gdi_pixel_store(p, surface, col, row, set ? ink : background);
        }
    }
}

static uint64_t win_gdi_draw_text(xxemul_windows *p, const uint64_t *a, int draw, int wide, xxemul_status *status)
{
    win_gui_object *dc = win_gui_at(p, a[0]), *surface = NULL;
    uint64_t source = a[draw ? 1 : 3];
    int32_t count = (int32_t)a[draw ? 2 : 4];
    uint32_t flags = draw ? (uint32_t)a[4] : 0x120u; /* DT_SINGLELINE | DT_NOCLIP */
    unsigned unit = wide ? 2u : 1u;
    int64_t left = (int32_t)a[1], top = (int32_t)a[2], right = 0, bottom = 0, advance, height, leading;
    uint8_t rect[16];
    win_region_rect clip = {0};
    if (!dc || dc->kind != WIN_GUI_DC) { p->last_error = 6u; return 0u; }
    if (draw) {
        if (!a[3] || !win_read(p, a[3], rect, sizeof(rect))) { p->last_error = 998u; return 0u; }
        left = (int32_t)win_le32(rect);
        top = (int32_t)win_le32(rect + 4);
        right = (int32_t)win_le32(rect + 8);
        bottom = (int32_t)win_le32(rect + 12);
        if (count == -1) {
            count = 0;
            while (count < 65536) {
                uint64_t value;
                if (!win_load(p, source + (uint64_t)count * unit, (uint8_t)unit, &value)) { p->last_error = 998u; return 0u; }
                if (!value) break;
                ++count;
            }
        }
    }
    if (!count) return draw ? 0u : 1u;
    if (count < 0 || count > 65535 || !source) { p->last_error = 87u; return 0u; }
    win_gdi_font_measure(win_gui_at(p, dc->font), &height, &advance, &leading);
    if (height > INT32_MAX || advance * count > INT32_MAX) { p->last_error = 534u; return 0u; }
    if (!(flags & 0x400u)) {
        surface = win_gdi_surface(p, dc, status);
        if (!surface) return 0u;
        clip.right = surface->width;
        clip.bottom = surface->height;
        if (!(flags & 0x100u)) {
            win_region_rect mapped = win_gdi_map_box(dc, left, top, right, bottom, 0);
            if (mapped.left > clip.left) clip.left = mapped.left;
            if (mapped.top > clip.top) clip.top = mapped.top;
            if (mapped.right < clip.right) clip.right = mapped.right;
            if (mapped.bottom < clip.bottom) clip.bottom = mapped.bottom;
        }
    }
    const uint8_t *raw = win_host_bytes(p, source, (size_t)count * unit);
    if (!raw) { p->last_error = 998u; return 0u; }
    uint16_t *text = (uint16_t *)malloc(((size_t)count + 1u) * sizeof(*text));
    if (!text) { p->last_error = 8u; return 0u; }
    if (wide) {
        for (int32_t i = 0; i < count; ++i) text[i] = win_le16(raw + 2 * i);
    } else count = (int32_t)win_ansi_to_utf16(p, raw, (size_t)count, text, (size_t)count);
    int32_t length = 0;
    for (int32_t i = 0; i < count; ++i) {
        if (draw && !(flags & 0x800u) && text[i] == '&' && i + 1 < count) ++i;
        if (text[i] >= 0xd800u && text[i] <= 0xdbffu && i + 1 < count &&
            text[i + 1] >= 0xdc00u && text[i + 1] <= 0xdfffu) {
            ++i;
            text[length++] = '?';
        } else text[length++] = text[i];
    }
    int64_t max_width = 0, total = 0;
    for (int32_t start = 0; start < length;) {
        int32_t end = start, space = -1;
        while (end < length) {
            if (!(flags & 0x20u)) {
                if (text[end] == '\r' || text[end] == '\n') break;
                if (text[end] == ' ') space = end;
                if ((flags & 0x10u) && end > start && (end - start + 1) * advance > right - left) {
                    if (space > start) end = space;
                    break;
                }
            }
            ++end;
        }
        int64_t width = (end - start) * advance, x = left, y = top + total;
        if (max_width < width) max_width = width;
        if (flags & 1u) x += (right - left - width) / 2;
        if (flags & 2u) x += right - left - width;
        if ((flags & 0x24u) == 0x24u) y += (bottom - top - height) / 2;
        if ((flags & 0x28u) == 0x28u) y += bottom - top - height;
        if (surface) {
            for (int32_t i = start; i < end; ++i, x += advance)
                win_gdi_text_cell(p, dc, surface, &clip, text[i], x, y, advance, height);
        }
        total += height;
        start = end;
        if (start < length && text[start] == '\r') {
            if (++start < length && text[start] == '\n') ++start;
        } else if (start < length && (text[start] == '\n' || text[start] == ' ')) ++start;
    }
    free(text);
    if (total > INT32_MAX) { p->last_error = 534u; return 0u; }
    if (flags & 0x400u) { /* DT_CALCRECT */
        win_put32(rect + 8, (uint32_t)(left + max_width));
        win_put32(rect + 12, (uint32_t)(top + total));
        if (!win_write(p, a[3], rect, sizeof(rect))) { p->last_error = 998u; return 0u; }
    }
    return draw ? (uint64_t)total : 1u;
}
