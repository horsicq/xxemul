/* SPDX-License-Identifier: MIT */
/* Model-owned fallback for windows without a guest-rendered client surface. */
#include "xxemul/xxemul_unifont.h"
enum { WIN_GLYPH_WIDTH = 8, WIN_GLYPH_HEIGHT = 19, WIN_GLYPH_FIRST = 32, WIN_GLYPH_COUNT = 95 };

typedef struct win_paint_rect {
    int64_t left, top, right, bottom;
} win_paint_rect;

typedef struct win_painter {
    xxemul_windows *process;
    win_object_origin origin;
    win_paint_rect clip;
    unsigned stride;
    const uint32_t *glyphs;
    win_gui_object *ordered[WIN_GUI_OBJECTS];
    size_t count;
} win_painter;

static win_paint_rect win_paint_intersect(win_paint_rect first, win_paint_rect second)
{
    return (win_paint_rect){first.left > second.left ? first.left : second.left,
        first.top > second.top ? first.top : second.top, first.right < second.right ? first.right : second.right,
        first.bottom < second.bottom ? first.bottom : second.bottom};
}

static int win_paint_has_area(win_paint_rect area)
{
    return area.left < area.right && area.top < area.bottom;
}

static win_paint_rect win_paint_inset(win_paint_rect area, int amount)
{
    return (win_paint_rect){area.left + amount, area.top + amount, area.right - amount, area.bottom - amount};
}

static void win_paint_fill(win_painter *painter, win_paint_rect area, uint32_t color)
{
    area = win_paint_intersect(area, painter->clip);
    if (!win_paint_has_area(area)) return;
    for (int64_t y = area.top; y < area.bottom; ++y) {
        uint32_t *row = painter->process->device_pixels + (size_t)y * painter->stride;
        for (int64_t x = area.left; x < area.right; ++x) row[x] = color;
    }
}

static void win_paint_frame(win_painter *painter, win_paint_rect area, uint32_t color)
{
    win_paint_fill(painter, (win_paint_rect){area.left, area.top, area.right, area.top + 1}, color);
    win_paint_fill(painter, (win_paint_rect){area.left, area.bottom - 1, area.right, area.bottom}, color);
    win_paint_fill(painter, (win_paint_rect){area.left, area.top, area.left + 1, area.bottom}, color);
    win_paint_fill(painter, (win_paint_rect){area.right - 1, area.top, area.right, area.bottom}, color);
}

/* Classic (Windows 2000) two-pixel 3D edge. raised: white/light top-left,
 * dark-shadow/black bottom-right; sunken swaps them. */
static void win_paint_bevel(win_painter *painter, win_paint_rect area, int sunken)
{
    const uint32_t tl_out = sunken ? 0xff808080u : 0xffffffffu;
    const uint32_t br_out = sunken ? 0xffffffffu : 0xff000000u;
    const uint32_t tl_in = sunken ? 0xff000000u : 0xffdfdfdfu;
    const uint32_t br_in = sunken ? 0xffdfdfdfu : 0xff808080u;
    if (!win_paint_has_area(area)) return;
    win_paint_fill(painter, (win_paint_rect){area.left, area.top, area.right, area.top + 1}, tl_out);
    win_paint_fill(painter, (win_paint_rect){area.left, area.top, area.left + 1, area.bottom}, tl_out);
    win_paint_fill(painter, (win_paint_rect){area.left, area.bottom - 1, area.right, area.bottom}, br_out);
    win_paint_fill(painter, (win_paint_rect){area.right - 1, area.top, area.right, area.bottom}, br_out);
    win_paint_fill(painter, (win_paint_rect){area.left + 1, area.top + 1, area.right - 1, area.top + 2}, tl_in);
    win_paint_fill(painter, (win_paint_rect){area.left + 1, area.top + 1, area.left + 2, area.bottom - 1}, tl_in);
    win_paint_fill(painter, (win_paint_rect){area.left + 1, area.bottom - 2, area.right - 1, area.bottom - 1}, br_in);
    win_paint_fill(painter, (win_paint_rect){area.right - 2, area.top + 1, area.right - 1, area.bottom - 1}, br_in);
}

/* Blit one ASCII cell from the VGA atlas, scaled to glyph_height. */
static void win_paint_atlas_glyph(win_painter *painter, win_paint_rect clip, int64_t x0, int64_t top,
                                  int64_t glyph_height, int64_t source_top, int64_t source_height,
                                  unsigned glyph, uint32_t color)
{
    enum { FONT_STRIDE = WIN_GLYPH_COUNT * WIN_GLYPH_WIDTH };
    win_paint_rect visible;
    if (glyph_height <= 0) return;
    glyph -= WIN_GLYPH_FIRST;
    visible = win_paint_intersect(clip, (win_paint_rect){x0, top, x0 + WIN_GLYPH_WIDTH, top + glyph_height});
    if (!win_paint_has_area(visible)) return;
    for (int64_t y = visible.top; y < visible.bottom; ++y) {
        int64_t source_y = source_top + ((2 * (y - top) + 1) * source_height) / (2 * glyph_height);
        const uint32_t *glyph_line = painter->glyphs + (size_t)source_y * FONT_STRIDE + glyph * WIN_GLYPH_WIDTH;
        uint32_t *row = painter->process->device_pixels + (size_t)y * painter->stride;
        for (int64_t x = visible.left; x < visible.right; ++x)
            if (glyph_line[x - x0] == 0xffffffffu) row[x] = color;
    }
}

/* Blit one Unifont glyph (16 rows tall) 1:1 horizontally, scaled vertically
 * into [top, top + th); tw is the glyph's native width (8 or 16). */
static void win_paint_unifont_glyph(win_painter *painter, win_paint_rect clip, int64_t x0, int64_t top,
                                    int tw, int64_t th, uint32_t cp, uint32_t color)
{
    int gw = 0;
    const uint8_t *glyph = xxemul_unifont_glyph(cp, &gw);
    if (!glyph || th <= 0) return;
    for (int64_t dy = 0; dy < th; ++dy) {
        int64_t py = top + dy;
        int source_row;
        const uint8_t *row;
        uint32_t *dst;
        if (py < clip.top || py >= clip.bottom) continue;
        source_row = (int)((dy * 16) / th);
        if (source_row > 15) source_row = 15;
        row = glyph + (gw == 16 ? source_row * 2 : source_row);
        dst = painter->process->device_pixels + (size_t)py * painter->stride;
        for (int c = 0; c < tw; ++c) {
            uint8_t bits = (gw == 16 && c >= 8) ? row[1] : row[0];
            if (bits & (0x80u >> (c & 7))) {
                int64_t px = x0 + c;
                if (px >= clip.left && px < clip.right) dst[px] = color;
            }
        }
    }
}

/* Per-character advance in pixels: ASCII and halfwidth glyphs are 8 px wide,
 * fullwidth Unifont glyphs (CJK and similar) are 16 px. */
static int win_paint_advance(uint16_t scalar, int masked)
{
    int width = 0;
    if (masked || (scalar >= 32u && scalar < 127u)) return WIN_GLYPH_WIDTH;
    if (xxemul_unifont_glyph(scalar, &width) && width == 16) return 2 * WIN_GLYPH_WIDTH;
    return WIN_GLYPH_WIDTH;
}

static void win_paint_text(win_painter *painter, win_paint_rect area, const uint16_t *text,
                           uint32_t color, int centered, int masked, int caret)
{
    win_paint_rect clip = win_paint_intersect(area, painter->clip);
    if (!win_paint_has_area(clip)) return;
    size_t length = 0;
    while (length < 256u && text[length] && text[length] != '\r' && text[length] != '\n') ++length;
    /* The VGA glyph has two blank rows at each edge. In a tight control,
     * remove those rows first, then fit the ink without dropping descenders. */
    const int64_t available_height = area.bottom - area.top;
    const int64_t source_top = available_height < WIN_GLYPH_HEIGHT ? 2 : 0;
    const int64_t source_height = WIN_GLYPH_HEIGHT - 2 * source_top;
    const int64_t glyph_height = available_height < source_height ? available_height : source_height;
    const int64_t top = area.top + (available_height - glyph_height) / 2;
    const int64_t box_width = area.right - area.left;
    /* Measure the run, then fit it: keep the head, or the tail for a caret. */
    int advance[256];
    int64_t run_width = 0;
    size_t start = 0, end = length, i;
    for (i = 0; i < length; ++i) {
        advance[i] = win_paint_advance(text[i], masked);
        run_width += advance[i];
    }
    if (run_width > box_width) {
        if (caret) {
            int64_t fit = 0;
            start = length;
            while (start > 0 && fit + advance[start - 1] <= box_width) fit += advance[--start];
            run_width = fit;
        } else {
            int64_t fit = 0;
            end = 0;
            while (end < length && fit + advance[end] <= box_width) fit += advance[end++];
            run_width = fit;
        }
    }
    const int64_t left = centered ? area.left + (box_width - run_width) / 2 : area.left;
    int64_t x = left;
    for (i = start; i < end; ++i) {
        uint16_t scalar = masked ? (uint16_t)'*' : text[i];
        if (scalar >= 32u && scalar < 127u)
            win_paint_atlas_glyph(painter, clip, x, top, glyph_height, source_top, source_height, scalar, color);
        else if (xxemul_unifont_glyph(scalar, NULL))
            win_paint_unifont_glyph(painter, clip, x, top, advance[i], glyph_height, scalar, color);
        else
            win_paint_atlas_glyph(painter, clip, x, top, glyph_height, source_top, source_height, '?', color);
        x += advance[i];
    }
    if (caret) {
        const int64_t position = x < area.right ? x : area.right - 1;
        const int64_t padding = glyph_height > 6 ? 1 : 0;
        const win_paint_rect line = win_paint_intersect(clip,
            (win_paint_rect){position, top + padding, position + 1, top + glyph_height - padding});
        win_paint_fill(painter, line, color);
    }
}

static void win_paint_bitmap(win_painter *painter, win_paint_rect area, win_gui_object *bitmap)
{
    const win_paint_rect full = {area.left, area.top, area.left + bitmap->width, area.top + bitmap->height};
    const win_paint_rect clip = win_paint_intersect(win_paint_intersect(full, area), painter->clip);
    if (!win_paint_has_area(clip)) return;
    for (int64_t y = clip.top; y < clip.bottom; ++y) {
        uint32_t *row = painter->process->device_pixels + (size_t)y * painter->stride;
        for (int64_t x = clip.left; x < clip.right; ++x)
            row[x] = 0xff000000u | win_gdi_pixel(painter->process, bitmap, (int32_t)(x - full.left), (int32_t)(y - full.top));
    }
}

static void win_paint_control(win_painter *painter, win_gui_object *object, win_paint_rect area)
{
    const int enabled = (win_object_flags(painter->process, object, NULL) & XXEMUL_WINDOWS_GUI_ENABLED) != 0;
    const int focused = win_device_focused(painter->process) == object;
    const int pressed = painter->process->gui_pressed_control == win_window_handle(painter->process, object) &&
        painter->process->gui_pressed_generation == object->generation;
    const uint32_t ink = enabled ? 0xff000000u : 0xff808080u;
    if (object->class_ordinal == WIN_GUI_PROGRESS_ORDINAL && object->stock_procedure) {
        win_paint_fill(painter, area, 0xffc0c0c0u);
        win_paint_bevel(painter, area, 1);
        win_paint_rect fill = win_paint_inset(area, 2);
        int64_t range = (int64_t)object->maximum - object->minimum;
        if (range > 0 && win_paint_has_area(fill)) {
            fill.right = fill.left + (fill.right - fill.left) * ((int64_t)object->position - object->minimum) / range;
            win_paint_fill(painter, fill, 0xff000080u);
        }
        return;
    }
    xxemul_windows_gui_role role = win_device_role(object);
    switch (role) {
    case XXEMUL_WINDOWS_GUI_ROLE_LABEL:
        break;
    case XXEMUL_WINDOWS_GUI_ROLE_EDIT:
        win_paint_fill(painter, area, enabled ? 0xffffffffu : 0xffc0c0c0u);
        win_paint_bevel(painter, area, 1);
        win_paint_text(painter, win_paint_inset(area, 3), object->text, ink, 0, (object->style & 0x20u) != 0, focused);
        return;
    case XXEMUL_WINDOWS_GUI_ROLE_BUTTON: {
        win_paint_rect label = win_paint_inset(area, 4);
        win_paint_fill(painter, area, 0xffc0c0c0u);
        win_paint_bevel(painter, area, pressed ? 1 : 0);
        if (focused) win_paint_frame(painter, win_paint_inset(area, 3), 0xff000000u);
        if (pressed) { ++label.left; ++label.top; ++label.right; ++label.bottom; }
        win_paint_text(painter, label, object->text, ink, 1, 0, 0);
        return;
    }
    case XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX:
    case XXEMUL_WINDOWS_GUI_ROLE_RADIO: {
        const int64_t top = (area.top + area.bottom - 13) / 2;
        const win_paint_rect marker = {area.left + 2, top, area.left + 15, top + 13};
        win_paint_fill(painter, marker, enabled ? 0xffffffffu : 0xffc0c0c0u);
        win_paint_bevel(painter, marker, 1);
        if (object->button_check_state == 1u) {
            const win_paint_rect tick = win_paint_inset(marker, 3);
            win_paint_fill(painter, (win_paint_rect){tick.left, tick.top + 2, tick.left + 2, tick.bottom}, ink);
            win_paint_fill(painter, (win_paint_rect){tick.left, tick.bottom - 2, tick.right, tick.bottom}, ink);
        } else if (object->button_check_state == 2u)
            win_paint_fill(painter, win_paint_inset(marker, 4), 0xff808080u);
        area.left += 18;
        break;
    }
    case XXEMUL_WINDOWS_GUI_ROLE_GROUP:
        win_paint_frame(painter, area, 0xff808080u);
        win_paint_frame(painter, (win_paint_rect){area.left + 1, area.top + 1, area.right + 1, area.bottom + 1}, 0xffffffffu);
        if (area.bottom > area.top + WIN_GLYPH_HEIGHT) area.bottom = area.top + WIN_GLYPH_HEIGHT;
        break;
    default:
        win_paint_fill(painter, area, 0xffc0c0c0u);
        win_paint_bevel(painter, area, 0);
        break;
    }
    win_paint_text(painter, win_paint_inset(area, 2), object->text, ink, 0, 0, 0);
}

static void win_paint_children(win_painter *, const win_gui_object *);

static win_paint_rect win_paint_title_area(win_painter *painter, win_gui_object *window, win_paint_rect area)
{
    win_paint_rect title = win_paint_inset(area, 1);
    if (title.bottom > title.top + 22) title.bottom = title.top + 22;
    const uint64_t window_handle = win_window_handle(painter->process, window);
    for (size_t i = 0; i < painter->count; ++i) {
        const win_gui_object *child = painter->ordered[i];
        if (win_device_is_child(child) && child->parent == window_handle && child->height > 0 && child->width > 0 &&
            area.top + child->y < title.bottom) title.bottom = area.top + child->y;
    }
    return title;
}

static void win_paint_object(win_painter *painter, win_gui_object *object, int active)
{
    const win_object_origin desktop = win_object_desktop_position(painter->process, object);
    const int64_t x = desktop.x - painter->origin.x, y = desktop.y - painter->origin.y;
    win_paint_rect area = {x, y, x + object->width, y + object->height};
    const win_paint_rect parent_clip = painter->clip;
    painter->clip = win_paint_intersect(area, painter->clip);
    if (win_paint_has_area(painter->clip)) {
        win_gui_object *bitmap = win_device_bitmap(painter->process, object);
        if (bitmap) {
            win_paint_fill(painter, area, 0xff131e27u);
            win_paint_bitmap(painter, area, bitmap);
        } else if (win_device_top_level(object)) {
            win_paint_fill(painter, area, 0xffc0c0c0u);
            win_paint_bevel(painter, area, 0);
            win_paint_frame(painter, area, 0xff000000u);
            if (object->text[0] || (object->style & 0x00c00000u)) {
                win_paint_rect title = win_paint_title_area(painter, object, area);
                win_paint_fill(painter, title, active ? 0xff000080u : 0xff808080u);
                win_paint_text(painter, win_paint_inset(title, 2), object->text, 0xffffffffu, 0, 0, 0);
            }
        } else {
            win_paint_control(painter, object, area);
        }
        win_paint_children(painter, object);
    }
    painter->clip = parent_clip;
}

static void win_paint_children(win_painter *painter, const win_gui_object *parent)
{
    const uint64_t handle = win_window_handle(painter->process, parent);
    for (size_t i = 0; i < painter->count; ++i) {
        win_gui_object *object = painter->ordered[i];
        if (object->generation != parent->generation && win_device_is_child(object) && object->parent == handle)
            win_paint_object(painter, object, 0);
    }
}

/* Forms keep the position of their designer's larger screen: extend the picture
 * past the desktop so that no visible window is cut off. */
static void win_device_extent(xxemul_windows *process, const win_gui_object *root_bitmap, unsigned *width, unsigned *height)
{
    *width = root_bitmap ? (unsigned)root_bitmap->width : WIN_DESKTOP_WIDTH;
    *height = root_bitmap ? (unsigned)root_bitmap->height : WIN_DESKTOP_HEIGHT;
    if (root_bitmap) return;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *window = &process->gui_objects[i];
        if (!win_device_top_level(window)) continue;
        const int64_t right = (int64_t)window->x + window->width, bottom = (int64_t)window->y + window->height;
        if (right > (int64_t)*width) *width = right < WIN_DESKTOP_MAX_WIDTH ? (unsigned)right : WIN_DESKTOP_MAX_WIDTH;
        if (bottom > (int64_t)*height) *height = bottom < WIN_DESKTOP_MAX_HEIGHT ? (unsigned)bottom : WIN_DESKTOP_MAX_HEIGHT;
    }
}

static xxemul_status win_device_compose(xxemul_windows *process, win_gui_object *root, win_gui_object *root_bitmap, unsigned width, unsigned height)
{
    const size_t count = (size_t)width * height;
    if (count > process->device_pixel_capacity) {
        uint32_t *pixels = realloc(process->device_pixels, count * sizeof(*pixels));
        if (!pixels) return XXEMUL_STATUS_OUT_OF_MEMORY;
        process->device_pixels = pixels;
        process->device_pixel_capacity = count;
    }
    uint8_t font_cells[WIN_GLYPH_COUNT * 2u];
    uint32_t glyphs[WIN_GLYPH_COUNT * WIN_GLYPH_WIDTH * WIN_GLYPH_HEIGHT];
    for (unsigned i = 0; i < WIN_GLYPH_COUNT; ++i) {
        font_cells[2u * i] = (uint8_t)(WIN_GLYPH_FIRST + i);
        font_cells[2u * i + 1u] = 0x0fu;
    }
    const xxemul_video_frame font = {.format = XXEMUL_VIDEO_TEXT_VGA, .width = WIN_GLYPH_COUNT, .height = 1,
                                      .stride = sizeof(font_cells), .pixels = font_cells};
    xxemul_status status = xxemul_video_render_argb(&font, glyphs, WIN_GLYPH_COUNT * WIN_GLYPH_WIDTH, NULL, NULL);
    if (status != XXEMUL_STATUS_OK) return status;
    win_painter painter = {.process = process, .clip = {0, 0, width, height}, .stride = width, .glyphs = glyphs};
    if (root_bitmap) {
        painter.origin.x = root->x;
        painter.origin.y = root->y;
    }
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *object = &process->gui_objects[i];
        if (!object->active || (object->kind != WIN_GUI_WINDOW && object->kind != WIN_GUI_DIALOG && object->kind != WIN_GUI_CONTROL) ||
            !(win_object_flags(process, object, NULL) & XXEMUL_WINDOWS_GUI_VISIBLE)) continue;
        size_t position = painter.count++;
        while (position && painter.ordered[position - 1u]->generation > object->generation) {
            painter.ordered[position] = painter.ordered[position - 1u];
            --position;
        }
        painter.ordered[position] = object;
    }
    if (root_bitmap) {
        win_paint_bitmap(&painter, painter.clip, root_bitmap);
        win_paint_children(&painter, root);
    } else {
        win_gui_object *background = win_gui_at(process, process->desktop_bitmap);
        win_paint_fill(&painter, painter.clip, WIN_DESKTOP_BACKGROUND);
        if (background) win_paint_bitmap(&painter, painter.clip, background);
        for (size_t i = 0; i < painter.count; ++i) {
            win_gui_object *window = painter.ordered[i];
            if (window != root && win_device_top_level(window)) win_paint_object(&painter, window, 0);
        }
        if (root) win_paint_object(&painter, root, 1);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_compose_desktop(xxemul_windows *process)
{
    return win_device_compose(process, win_device_target(process), NULL, WIN_DESKTOP_WIDTH, WIN_DESKTOP_HEIGHT);
}

static xxemul_status win_device_paint(xxemul_windows *process, xxemul_devices *devices,
                                      win_gui_object *root, win_gui_object *root_bitmap)
{
    unsigned width, height;
    win_device_extent(process, root_bitmap, &width, &height);
    xxemul_status status = win_device_compose(process, root, root_bitmap, width, height);
    if (status != XXEMUL_STATUS_OK) return status;
    const xxemul_video_frame frame = {.format = XXEMUL_VIDEO_ARGB32, .width = width, .height = height,
        .stride = (size_t)width * sizeof(uint32_t), .pixels = process->device_pixels};
    return xxemul_devices_publish_frame(devices, &frame);
}
