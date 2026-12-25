/* SPDX-License-Identifier: MIT */
/* Model-owned fallback for windows without a guest-rendered client surface. */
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

static void win_paint_text(win_painter *painter, win_paint_rect area, const uint16_t *text,
                           uint32_t color, int centered, int masked, int caret)
{
    win_paint_rect clip = win_paint_intersect(area, painter->clip);
    if (!win_paint_has_area(clip)) return;
    size_t length = 0;
    while (length < 256u && text[length] && text[length] != '\r' && text[length] != '\n') ++length;
    const uint64_t room = (uint64_t)(area.right - area.left) / WIN_GLYPH_WIDTH;
    const size_t count = length < room ? length : (size_t)room;
    const size_t start = caret && length > count ? length - count : 0;
    const int64_t text_width = (int64_t)count * WIN_GLYPH_WIDTH;
    const int64_t left = centered ? area.left + (area.right - area.left - text_width) / 2 : area.left;
    /* The VGA glyph has two blank rows at each edge. In a tight control,
     * remove those rows first, then fit the ink without dropping descenders. */
    const int64_t available_height = area.bottom - area.top;
    const int64_t source_top = available_height < WIN_GLYPH_HEIGHT ? 2 : 0;
    const int64_t source_height = WIN_GLYPH_HEIGHT - 2 * source_top;
    const int64_t glyph_height = available_height < source_height ? available_height : source_height;
    const int64_t top = area.top + (available_height - glyph_height) / 2;
    enum { FONT_STRIDE = WIN_GLYPH_COUNT * WIN_GLYPH_WIDTH };
    for (size_t i = 0; i < count; ++i) {
        const uint16_t scalar = text[start + i];
        unsigned glyph = masked ? '*' : scalar >= 32u && scalar < 127u ? scalar : '?';
        glyph -= WIN_GLYPH_FIRST;
        const int64_t x0 = left + (int64_t)i * WIN_GLYPH_WIDTH;
        win_paint_rect visible = win_paint_intersect(clip, (win_paint_rect){x0, top,
            x0 + WIN_GLYPH_WIDTH, top + glyph_height});
        if (!win_paint_has_area(visible)) continue;
        for (int64_t y = visible.top; y < visible.bottom; ++y) {
            int64_t source_y = source_top + ((2 * (y - top) + 1) * source_height) / (2 * glyph_height);
            const uint32_t *glyph_line = painter->glyphs + (size_t)source_y * FONT_STRIDE + glyph * WIN_GLYPH_WIDTH;
            uint32_t *row = painter->process->device_pixels + (size_t)y * painter->stride;
            for (int64_t x = visible.left; x < visible.right; ++x)
                if (glyph_line[x - x0] == 0xffffffffu) row[x] = color;
        }
    }
    if (caret) {
        const int64_t position = left + text_width < area.right ? left + text_width : area.right - 1;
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
    const uint32_t ink = enabled ? 0xff1e2d38u : 0xff70818bu;
    const uint32_t edge = focused ? 0xff19708au : 0xff718694u;
    if (object->class_ordinal == WIN_GUI_PROGRESS_ORDINAL && object->stock_procedure) {
        win_paint_fill(painter, area, 0xfff4f8fau);
        win_paint_frame(painter, area, edge);
        win_paint_rect fill = win_paint_inset(area, 2);
        int64_t range = (int64_t)object->maximum - object->minimum;
        if (range > 0 && win_paint_has_area(fill)) {
            fill.right = fill.left + (fill.right - fill.left) * ((int64_t)object->position - object->minimum) / range;
            win_paint_fill(painter, fill, 0xff19708au);
        }
        return;
    }
    xxemul_windows_gui_role role = win_device_role(object);
    switch (role) {
    case XXEMUL_WINDOWS_GUI_ROLE_LABEL:
        break;
    case XXEMUL_WINDOWS_GUI_ROLE_EDIT:
        win_paint_fill(painter, area, enabled ? 0xfffbfdfeu : 0xffe6edf0u);
        win_paint_frame(painter, area, edge);
        win_paint_text(painter, win_paint_inset(area, 3), object->text, ink, 0, (object->style & 0x20u) != 0, focused);
        return;
    case XXEMUL_WINDOWS_GUI_ROLE_BUTTON: {
        const int primary = (object->style & 0xfu) == 1u;
        const uint32_t fill = !enabled ? 0xffd0dbe1u : pressed ? 0xff246078u : primary ? 0xffc7e4efu : 0xffe2edf1u;
        win_paint_fill(painter, area, fill);
        win_paint_frame(painter, area, edge);
        if (focused && !pressed) win_paint_frame(painter, win_paint_inset(area, 3), edge);
        win_paint_text(painter, win_paint_inset(area, 4), object->text, pressed ? 0xfff5faffu : ink, 1, 0, 0);
        return;
    }
    case XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX:
    case XXEMUL_WINDOWS_GUI_ROLE_RADIO: {
        const int64_t top = (area.top + area.bottom - 12) / 2;
        const win_paint_rect marker = {area.left + 2, top, area.left + 14, top + 12};
        win_paint_fill(painter, marker, pressed ? 0xff246078u : 0xfffbfdfeu);
        win_paint_frame(painter, marker, edge);
        if (object->button_check_state == 1u) win_paint_fill(painter, win_paint_inset(marker, 3), 0xff246078u);
        else if (object->button_check_state == 2u)
            win_paint_fill(painter, (win_paint_rect){marker.left + 3, top + 5, marker.right - 3, top + 7}, 0xff246078u);
        area.left += 16;
        break;
    }
    case XXEMUL_WINDOWS_GUI_ROLE_GROUP:
        win_paint_frame(painter, area, edge);
        if (area.bottom > area.top + WIN_GLYPH_HEIGHT) area.bottom = area.top + WIN_GLYPH_HEIGHT;
        break;
    default:
        win_paint_fill(painter, area, 0xfff4f8fau);
        win_paint_frame(painter, area, edge);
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
            win_paint_fill(painter, area, 0xffdbe5eau);
            win_paint_frame(painter, area, 0xff162833u);
            if (object->text[0] || (object->style & 0x00c00000u)) {
                win_paint_rect title = win_paint_title_area(painter, object, area);
                win_paint_fill(painter, title, active ? 0xff275b6eu : 0xff4a6372u);
                win_paint_text(painter, win_paint_inset(title, 2), object->text, 0xfff6fbfdu, 0, 0, 0);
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
