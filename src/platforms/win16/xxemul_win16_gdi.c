/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_gdi.h"
#include "xxemul_win16_dialogs.h"
#include <stdlib.h>
#include <string.h>

enum {
    FIRST_DC_HANDLE = 0x0700,
    FIRST_BITMAP_HANDLE = 0x0800,
    STOCK_MONO_BITMAP = FIRST_BITMAP_HANDLE - 1,
    DESKTOP_WINDOW = 0x0101,
    OWNED_DISPLAY_DC = UINT16_MAX,
    MEMORY_DC = UINT16_MAX - 1,
    STOCK_WHITE_BRUSH = WIN16_STOCK_OBJECT_FIRST,
    STOCK_WHITE_PEN = WIN16_STOCK_OBJECT_FIRST + 6,
    STOCK_BLACK_PEN = WIN16_STOCK_OBJECT_FIRST + 7,
    STOCK_SYSTEM_FONT = WIN16_STOCK_OBJECT_FIRST + 13,
    STOCK_DEFAULT_PALETTE = WIN16_STOCK_OBJECT_FIRST + 15,
    LINE_TO = 19,
    MOVE_TO = 20,
    DRAW_RECTANGLE = 27,
    SELECT_OBJECT = 45,
    CREATE_COMPATIBLE_DC = 52,
    CREATE_DC = 53,
    CREATE_FONT = 56,
    CREATE_PEN = 61,
    DELETE_DC = 68,
    GET_DEVICE_CAPS = 80,
    GET_OBJECT = 82,
    GET_TEXT_EXTENT = 91,
    GET_TEXT_METRICS = 93,
    LP_TO_DP = 99,
    USER_SELECT_PALETTE = 282,
    USER_REALIZE_PALETTE = 283,
    CREATE_PALETTE = 360,
    SELECT_PALETTE = 361,
    REALIZE_PALETTE = 362,
    GET_PALETTE_ENTRIES = 363,
    UPDATE_COLORS = 366,
    CREATE_DIBITMAP = 442,
    HORZRES = 8,
    VERTRES = 10,
    CELL_ASCENT = 12,
    TEXT_METRIC_SIZE = 31,
    PAINTSTRUCT_SIZE = 32,
    WINDOW_PIXEL_LIMIT = 4 * WIN16_SCREEN_WIDTH * WIN16_SCREEN_HEIGHT
};

struct win16_invalid_window {
    uint16_t handle;
    int32_t rect[4];
    int erase;
    struct win16_invalid_window *next;
};

struct win16_window_pixels {
    struct win16_window_pixels *next;
    uint16_t window;
    unsigned width, height;
    uint32_t *pixels;
};

struct win16_palette {
    uint16_t count;
    uint32_t entries[WIN16_PALETTE_ENTRIES];
};

static const uint32_t stock_palette[] = {
    0x000000u, 0x000080u, 0x008000u, 0x008080u, 0x800000u, 0x800080u, 0x808000u, 0xc0c0c0u,
    0xc0dcc0u, 0xf0caa6u, 0xf0fbffu, 0xa4a0a0u, 0x808080u, 0x0000ffu, 0x00ff00u, 0x00ffffu,
    0xff0000u, 0xff00ffu, 0xffff00u, 0xffffffu
};

static struct win16_window_pixels **window_pixels_link(xxemul_win16 *process, uint16_t window)
{
    struct win16_window_pixels **link = &process->window_pixels;
    while (*link && (*link)->window != window) link = &(*link)->next;
    return link;
}

static void discard_window_pixels(xxemul_win16 *process, struct win16_window_pixels **link)
{
    struct win16_window_pixels *surface = *link;
    if (!surface) return;
    *link = surface->next;
    process->window_pixel_count -= (size_t)surface->width * surface->height;
    free(surface);
}

const uint32_t *win16_window_pixels(const xxemul_win16 *process, uint16_t window, unsigned *width, unsigned *height)
{
    for (const struct win16_window_pixels *surface = process->window_pixels; surface; surface = surface->next) {
        if (surface->window == window) {
            *width = surface->width;
            *height = surface->height;
            return surface->pixels;
        }
    }
    return NULL;
}

static int valid_window(const xxemul_win16 *process, uint16_t window)
{
    return !window || window == DESKTOP_WINDOW || window == process->window_handle ||
           win16_resource_window_exists(process, window);
}

static win16_dc *get_dc_slot(xxemul_win16 *process, uint16_t handle)
{
    if (handle < FIRST_DC_HANDLE || handle >= FIRST_DC_HANDLE + WIN16_DC_COUNT) return NULL;
    win16_dc *dc = &process->device_contexts[handle - FIRST_DC_HANDLE];
    return dc->font ? dc : NULL;
}

static int live_dc(const xxemul_win16 *process, const win16_dc *dc)
{
    return dc && dc->font && (dc->window == OWNED_DISPLAY_DC || dc->window == MEMORY_DC || valid_window(process, dc->window));
}

static uint16_t allocate_dc(xxemul_win16 *process, uint16_t window)
{
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (live_dc(process, dc)) continue;
        uint16_t bitmap = window == MEMORY_DC ? STOCK_MONO_BITMAP : 0u;
        *dc = (win16_dc){.window = window, .brush = STOCK_WHITE_BRUSH, .pen = STOCK_BLACK_PEN,
                        .font = STOCK_SYSTEM_FONT, .bitmap = bitmap, .palette = STOCK_DEFAULT_PALETTE};
        return (uint16_t)(FIRST_DC_HANDLE + index);
    }
    return 0u;
}

uint16_t win16_get_dc(xxemul_win16 *process, uint16_t window)
{
    return valid_window(process, window) ? allocate_dc(process, window) : 0u;
}

uint16_t win16_release_dc(xxemul_win16 *process, uint16_t window, uint16_t handle)
{
    win16_dc *dc = get_dc_slot(process, handle);
    if (!dc || dc->painting || dc->window != window || window == OWNED_DISPLAY_DC || window == MEMORY_DC) return 0u;
    *dc = (win16_dc){0};
    return 1u;
}

typedef struct win16_dib_layout {
    uint16_t width, height, depth;
    size_t header_size, color_size, colors, pixel_bytes;
} win16_dib_layout;

static int parse_bitmap_header(const uint8_t *dib, size_t length, win16_dib_layout *layout)
{
    if (length < 12u) return 0;
    uint32_t header = win16_u32(dib);
    int32_t width, height;
    uint16_t planes, depth;
    uint32_t colors = 0u;
    size_t color_size;
    if (header == 12u) {
        width = win16_u16(dib + 4u);
        height = win16_u16(dib + 6u);
        planes = win16_u16(dib + 8u);
        depth = win16_u16(dib + 10u);
        if (depth != 1u && depth != 4u && depth != 8u && depth != 24u) return 0;
        color_size = 3u;
    } else if (header == 40u && length >= header && !win16_u32(dib + 16u)) {
        width = (int32_t)win16_u32(dib + 4u);
        height = (int32_t)win16_u32(dib + 8u);
        planes = win16_u16(dib + 12u);
        depth = win16_u16(dib + 14u);
        colors = win16_u32(dib + 32u);
        if (depth != 1u && depth != 4u && depth != 8u && depth != 16u && depth != 24u && depth != 32u) return 0;
        color_size = 4u;
    } else return 0;

    if (planes != 1u || width <= 0 || width > INT16_MAX || !height || height < -INT16_MAX || height > INT16_MAX) return 0;
    if (depth <= 8u) {
        uint32_t maximum_colors = 1u << depth;
        if (colors > maximum_colors) return 0;
        if (!colors) colors = maximum_colors;
    }
    size_t stride = ((size_t)width * depth + 31u) / 32u * 4u;
    unsigned rows = (unsigned)(height < 0 ? -height : height);
    if (((unsigned)width * depth + 15u) / 16u * 2u > INT16_MAX || rows > SIZE_MAX / stride) return 0;
    *layout = (win16_dib_layout){(uint16_t)width, (uint16_t)rows, depth, header, color_size, colors, rows * stride};
    return 1;
}

static uint16_t store_bitmap(xxemul_win16 *process, const win16_dib_layout *layout,
                             const uint8_t *dib, uint8_t *owned_dib)
{
    for (unsigned index = 0; index < WIN16_BITMAP_COUNT; ++index) {
        if (process->bitmaps[index].dib) continue;
        process->bitmaps[index] = (win16_bitmap){dib, owned_dib, layout->width, layout->height, layout->depth};
        return (uint16_t)(FIRST_BITMAP_HANDLE + index);
    }
    return 0u;
}

uint16_t win16_load_bitmap(xxemul_win16 *process, uint16_t instance, uint32_t name)
{
    if (instance != win16_selector(process->instance_slot) || process->resource_status != XXEMUL_STATUS_OK) return 0u;
    const uint8_t *dib;
    size_t length;
    xxemul_status status;
    if (name >> 16u) {
        const char *text = win16_guest_string(process, name, NULL);
        if (!text) return 0u;
        status = xxemul_win16_resources_named_slice(process->resources, WIN16_RT_BITMAP, text, &dib, &length);
    } else status = xxemul_win16_resources_slice(process->resources, WIN16_RT_BITMAP, (uint16_t)name, &dib, &length);
    win16_dib_layout layout;
    if (status != XXEMUL_STATUS_OK || !parse_bitmap_header(dib, length, &layout) ||
        layout.colors > (length - layout.header_size) / layout.color_size) return 0u;
    size_t prefix = layout.header_size + layout.colors * layout.color_size;
    if (layout.pixel_bytes > length - prefix) return 0u;
    /* Each call creates its own GDI object while the task owns the immutable resource bytes. */
    return store_bitmap(process, &layout, dib, NULL);
}

static const win16_bitmap *get_bitmap(const xxemul_win16 *process, uint16_t handle)
{
    static const win16_bitmap stock = {.width = 1u, .height = 1u, .depth = 1u};
    if (handle == STOCK_MONO_BITMAP) return &stock;
    if (handle < FIRST_BITMAP_HANDLE || handle >= FIRST_BITMAP_HANDLE + WIN16_BITMAP_COUNT) return NULL;
    const win16_bitmap *bitmap = &process->bitmaps[handle - FIRST_BITMAP_HANDLE];
    return bitmap->dib ? bitmap : NULL;
}

static int bitmap_selected(const xxemul_win16 *process, const win16_dc *except, uint16_t handle)
{
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        const win16_dc *dc = &process->device_contexts[index];
        if (dc != except && dc->bitmap == handle) return 1;
    }
    return 0;
}

uint16_t win16_delete_bitmap(xxemul_win16 *process, uint16_t handle)
{
    if (handle == STOCK_MONO_BITMAP) return 1u;
    if (!get_bitmap(process, handle) || bitmap_selected(process, NULL, handle)) return 0u;
    win16_bitmap *bitmap = &process->bitmaps[handle - FIRST_BITMAP_HANDLE];
    free(bitmap->owned_dib);
    *bitmap = (win16_bitmap){0};
    return 1u;
}

static xxemul_status get_bitmap_object(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    enum { BITMAP16_SIZE = 14 };
    const win16_bitmap *bitmap = get_bitmap(process, win16_u16(args + 6u));
    if (!bitmap) return XXEMUL_STATUS_OK;
    uint32_t address = win16_u32(args);
    if (address) {
        if ((int16_t)win16_u16(args + 4u) < BITMAP16_SIZE) return XXEMUL_STATUS_OK;
        uint8_t *out = win16_guest_pointer(process, address, BITMAP16_SIZE, 1);
        if (!out) return XXEMUL_STATUS_ADDRESS_FAULT;
        memset(out, 0, BITMAP16_SIZE);
        win16_put16(out + 2u, bitmap->width);
        win16_put16(out + 4u, bitmap->height);
        win16_put16(out + 6u, (uint16_t)(((unsigned)bitmap->width * bitmap->depth + 15u) / 16u * 2u));
        out[8] = 1u;
        out[9] = (uint8_t)bitmap->depth;
    }
    *value = BITMAP16_SIZE;
    return XXEMUL_STATUS_OK;
}

static int is_display_driver(const char *driver)
{
    const char *expected = "DISPLAY";
    while (*expected && (*driver == *expected || *driver == *expected + ('a' - 'A'))) {
        ++driver;
        ++expected;
    }
    return !*driver && !*expected;
}

static xxemul_status create_display_dc(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    uint32_t driver_address = win16_u32(args + 12u);
    if (!driver_address || win16_u32(args + 8u) || win16_u32(args + 4u) || win16_u32(args)) return XXEMUL_STATUS_OK;
    const char *driver = win16_guest_string(process, driver_address, NULL);
    if (!driver) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (is_display_driver(driver)) *value = allocate_dc(process, OWNED_DISPLAY_DC);
    return XXEMUL_STATUS_OK;
}

static const win16_font *get_font(const xxemul_win16 *process, uint16_t handle)
{
    if (handle < WIN16_FONT_FIRST || handle >= WIN16_FONT_FIRST + WIN16_FONT_COUNT) return NULL;
    const win16_font *font = &process->fonts[handle - WIN16_FONT_FIRST];
    return font->active ? font : NULL;
}

static xxemul_status create_font(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    enum { FACE_OFFSET = 18, FACE_CAPACITY = WIN16_LOGFONT_SIZE - FACE_OFFSET };
    uint32_t face_address = win16_u32(args);
    size_t face_length = 0;
    const char *face = NULL;
    if (face_address) {
        face = win16_guest_string(process, face_address, &face_length);
        if (!face) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (face_length >= FACE_CAPACITY) face_length = FACE_CAPACITY - 1u;
    }

    for (unsigned index = 0; index < WIN16_FONT_COUNT; ++index) {
        win16_font *font = &process->fonts[index];
        if (font->active) continue;
        /* Pascal pushes the face pointer last. The LOGFONT stores the five signed
         * words first, followed by the low bytes of the eight word-sized flags. */
        for (unsigned field = 0; field < 5u; ++field)
            win16_put16(font->logfont + 2u * field, win16_u16(args + 28u - 2u * field));
        for (unsigned field = 0; field < 8u; ++field)
            font->logfont[10u + field] = args[18u - 2u * field];
        if (face_length) memcpy(font->logfont + FACE_OFFSET, face, face_length);
        font->active = 1u;
        *value = WIN16_FONT_FIRST + index;
        break;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status get_font_object(xxemul_win16 *process, const win16_font *font, const uint8_t *args, uint32_t *value)
{
    uint32_t address = win16_u32(args);
    if (address) {
        if ((int16_t)win16_u16(args + 4u) < WIN16_LOGFONT_SIZE) return XXEMUL_STATUS_OK;
        uint8_t *out = win16_guest_pointer(process, address, WIN16_LOGFONT_SIZE, 1);
        if (!out) return XXEMUL_STATUS_ADDRESS_FAULT;
        memcpy(out, font->logfont, WIN16_LOGFONT_SIZE);
    }
    *value = WIN16_LOGFONT_SIZE;
    return XXEMUL_STATUS_OK;
}

uint16_t win16_delete_font(xxemul_win16 *process, uint16_t handle)
{
    if (!get_font(process, handle)) return 0u;
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        if (process->device_contexts[index].font == handle) return 0u;
    }
    process->fonts[handle - WIN16_FONT_FIRST] = (win16_font){0};
    return 1u;
}

static uint16_t select_object(const xxemul_win16 *process, win16_dc *dc, uint16_t object)
{
    uint16_t *selection = NULL;
    if (object >= WIN16_STOCK_OBJECT_FIRST && object <= WIN16_STOCK_OBJECT_FIRST + 16) {
        unsigned index = object - WIN16_STOCK_OBJECT_FIRST;
        if (index <= 5u) selection = &dc->brush;
        else if (index <= 8u) selection = &dc->pen;
        else if ((index >= 10u && index <= 14u) || index == 16u) selection = &dc->font;
    } else if (object >= WIN16_SOLID_BRUSH_FIRST &&
               object < WIN16_SOLID_BRUSH_FIRST + sizeof(process->solid_brush_colors) / sizeof(*process->solid_brush_colors)) {
        unsigned index = object - WIN16_SOLID_BRUSH_FIRST;
        if (process->solid_brushes_in_use & (1u << index)) selection = &dc->brush;
    } else if (object >= WIN16_PEN_FIRST && object < WIN16_PEN_FIRST + WIN16_PEN_COUNT &&
               process->pens[object - WIN16_PEN_FIRST].active) {
        selection = &dc->pen;
    } else if (get_font(process, object)) {
        selection = &dc->font;
    } else if (dc->window == MEMORY_DC && get_bitmap(process, object) &&
               (object == STOCK_MONO_BITMAP || !bitmap_selected(process, dc, object))) {
        selection = &dc->bitmap;
    }
    if (!selection) return 0u;
    uint16_t previous = *selection;
    *selection = object;
    return previous;
}

static xxemul_status get_text_metrics(xxemul_win16 *process, uint32_t address, uint32_t *value)
{
    uint8_t *metrics = win16_guest_pointer(process, address, TEXT_METRIC_SIZE, 1);
    if (!metrics) return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(metrics, 0, TEXT_METRIC_SIZE);
    win16_put16(metrics, WIN16_FONT_HEIGHT);
    win16_put16(metrics + 2u, CELL_ASCENT);
    win16_put16(metrics + 4u, WIN16_FONT_HEIGHT - CELL_ASCENT);
    win16_put16(metrics + 10u, WIN16_FONT_WIDTH);
    win16_put16(metrics + 12u, WIN16_FONT_WIDTH);
    win16_put16(metrics + 14u, 400u); /* Normal font weight. */
    metrics[19] = ' ';
    metrics[20] = 0xffu;
    metrics[21] = '?';
    metrics[22] = ' ';
    metrics[23] = 0x30u; /* Fixed-pitch raster font in the modern family. */
    win16_put16(metrics + 27u, 96u);
    win16_put16(metrics + 29u, 96u);
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

enum {
    WIN16_DT_CENTER = 0x01, WIN16_DT_RIGHT = 0x02, WIN16_DT_WORDBREAK = 0x10,
    WIN16_DT_SINGLELINE = 0x20, WIN16_DT_NOCLIP = 0x100, WIN16_DT_EXTERNALLEADING = 0x200,
    WIN16_DT_CALCRECT = 0x400, WIN16_DT_NOPREFIX = 0x800
};

static int text_line_break(char character)
{
    return character == '\r' || character == '\n';
}

static size_t measure_draw_text(const char *text, size_t length, size_t columns, uint16_t format, size_t *lines)
{
    size_t widest = 0, current = 0, spaces = 0;
    int single = (format & WIN16_DT_SINGLELINE) != 0;
    int wrap = !single && (format & WIN16_DT_WORDBREAK);
    *lines = 1u;
    for (size_t i = 0; i < length;) {
        char character = text[i];
        if (!single && text_line_break(character)) {
            if (current + spaces > widest) widest = current + spaces;
            current = spaces = 0;
            ++i;
            if (i < length && text_line_break(text[i]) && text[i] != character) ++i;
            if (i < length) ++*lines;
            continue;
        }
        if (wrap && (character == ' ' || character == '\t')) {
            ++spaces;
            ++i;
            continue;
        }

        size_t word = 0;
        do {
            character = text[i++];
            if (character != '&' || (format & WIN16_DT_NOPREFIX)) ++word;
            else if (i < length && text[i] == '&') { ++word; ++i; }
        } while (wrap && i < length && text[i] != ' ' && text[i] != '\t' && !text_line_break(text[i]));

        if (wrap && current && current + spaces + word > columns) {
            if (current > widest) widest = current;
            current = spaces = 0;
            ++*lines;
        }
        current += spaces + word;
        spaces = 0;
    }
    return current + spaces > widest ? current + spaces : widest;
}

xxemul_status win16_draw_text(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    const uint16_t measure_formats = WIN16_DT_CENTER | WIN16_DT_RIGHT | WIN16_DT_WORDBREAK |
        WIN16_DT_SINGLELINE | WIN16_DT_NOCLIP | WIN16_DT_EXTERNALLEADING | WIN16_DT_CALCRECT | WIN16_DT_NOPREFIX;
    const uint16_t format = win16_u16(args);
    if (!(format & WIN16_DT_CALCRECT) || (format & (uint16_t)~measure_formats)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!live_dc(process, get_dc_slot(process, win16_u16(args + 12u)))) return XXEMUL_STATUS_OK;

    int16_t count = (int16_t)win16_u16(args + 6u);
    uint32_t text_address = win16_u32(args + 8u), rect_address = win16_u32(args + 2u);
    if (!text_address || !rect_address || count < -1) return XXEMUL_STATUS_OK;
    uint8_t *rect = win16_guest_pointer(process, rect_address, 8u, 1);
    size_t length = count >= 0 ? (size_t)count : 0u;
    const char *text = count == -1 ? win16_guest_string(process, text_address, &length) :
        (const char *)win16_guest_pointer(process, text_address, length ? length : 1u, 0);
    if (!rect || !text) return XXEMUL_STATUS_ADDRESS_FAULT;

    int32_t left = (int16_t)win16_u16(rect), top = (int16_t)win16_u16(rect + 2u);
    int32_t width = (int16_t)win16_u16(rect + 4u) - left;
    *value = WIN16_FONT_HEIGHT;
    if (!length) {
        if (count == -1) {
            win16_put16(rect + 4u, (uint16_t)left);
            win16_put16(rect + 6u, (uint16_t)(top + ((format & WIN16_DT_SINGLELINE) ? WIN16_FONT_HEIGHT : 0)));
        }
        return XXEMUL_STATUS_OK;
    }
    size_t lines;
    size_t cells = measure_draw_text(text, length, width > 0 ? (size_t)width / WIN16_FONT_WIDTH : 0u, format, &lines);
    int32_t height = (int32_t)(lines * WIN16_FONT_HEIGHT);
    win16_put16(rect + 4u, (uint16_t)(left + (int32_t)(cells * WIN16_FONT_WIDTH)));
    win16_put16(rect + 6u, (uint16_t)(top + height));
    *value = (uint16_t)height;
    return XXEMUL_STATUS_OK;
}

static uint32_t color_argb(uint32_t rgb)
{
    return UINT32_C(0xff000000) | ((rgb & 0x0000ffu) << 16u) | (rgb & 0x00ff00u) | ((rgb & 0xff0000u) >> 16u);
}

static const uint32_t *palette_entries(const xxemul_win16 *process, uint16_t handle, unsigned *count)
{
    if (handle == STOCK_DEFAULT_PALETTE) {
        *count = sizeof(stock_palette) / sizeof(*stock_palette);
        return stock_palette;
    }
    if (handle < WIN16_PALETTE_FIRST || handle >= WIN16_PALETTE_FIRST + WIN16_PALETTE_COUNT) return NULL;
    const struct win16_palette *palette = process->palettes[handle - WIN16_PALETTE_FIRST];
    if (!palette) return NULL;
    *count = palette->count;
    return palette->entries;
}

static xxemul_status create_palette(xxemul_win16 *process, uint32_t address, uint32_t *value)
{
    if (!address) return XXEMUL_STATUS_OK;
    const uint8_t *header = win16_guest_pointer(process, address, 4u, 0);
    if (!header) return XXEMUL_STATUS_ADDRESS_FAULT;
    unsigned count = win16_u16(header + 2u);
    if (win16_u16(header) != 0x0300u || !count || count > WIN16_PALETTE_ENTRIES) return XXEMUL_STATUS_OK;
    const uint8_t *data = win16_guest_pointer(process, address, 4u + 4u * count, 0);
    if (!data) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned index = 0; index < WIN16_PALETTE_COUNT; ++index) {
        if (process->palettes[index]) continue;
        struct win16_palette *palette = malloc(sizeof(*palette));
        if (!palette) return XXEMUL_STATUS_OUT_OF_MEMORY;
        palette->count = (uint16_t)count;
        for (unsigned i = 0; i < count; ++i) palette->entries[i] = win16_u32(data + 4u + 4u * i);
        process->palettes[index] = palette;
        *value = WIN16_PALETTE_FIRST + index;
        break;
    }
    return XXEMUL_STATUS_OK;
}

uint16_t win16_delete_palette(xxemul_win16 *process, uint16_t handle)
{
    unsigned index = handle - WIN16_PALETTE_FIRST;
    if (index >= WIN16_PALETTE_COUNT || !process->palettes[index]) return 0u;
    for (unsigned i = 0; i < WIN16_DC_COUNT; ++i) {
        const win16_dc *dc = &process->device_contexts[i];
        if (live_dc(process, dc) && dc->palette == handle) return 0u;
    }
    free(process->palettes[index]);
    process->palettes[index] = NULL;
    return 1u;
}

static xxemul_status get_palette_entries(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    unsigned count;
    const uint32_t *entries = palette_entries(process, win16_u16(args + 8u), &count);
    if (!entries) return XXEMUL_STATUS_OK;
    uint32_t address = win16_u32(args);
    if (!address) { *value = count; return XXEMUL_STATUS_OK; }
    unsigned first = win16_u16(args + 6u), requested = win16_u16(args + 4u);
    if (first >= count || !requested) return XXEMUL_STATUS_OK;
    count -= first;
    if (count > requested) count = requested;
    uint8_t *out = win16_guest_pointer(process, address, count * 4u, 1);
    if (!out) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0; i < count; ++i) win16_put32(out + 4u * i, entries[first + i]);
    *value = count;
    return XXEMUL_STATUS_OK;
}

static const uint32_t *display_palette(const xxemul_win16 *process, unsigned *count)
{
    if (process->display_palette_count) {
        *count = process->display_palette_count;
        return process->display_palette;
    }
    *count = sizeof(stock_palette) / sizeof(*stock_palette);
    return stock_palette;
}

static uint32_t nearest_palette_color(uint32_t rgb, const uint32_t *entries, unsigned count)
{
    uint32_t closest = 0u;
    unsigned closest_distance = UINT32_MAX;
    for (unsigned i = 0; i < count; ++i) {
        int red = (int)(rgb & 0xffu) - (int)(entries[i] & 0xffu);
        int green = (int)((rgb >> 8u) & 0xffu) - (int)((entries[i] >> 8u) & 0xffu);
        int blue = (int)((rgb >> 16u) & 0xffu) - (int)((entries[i] >> 16u) & 0xffu);
        unsigned distance = (unsigned)(red * red + green * green + blue * blue);
        if (distance < closest_distance) {
            closest = entries[i];
            closest_distance = distance;
        }
        if (!distance) break;
    }
    return closest;
}

static uint32_t resolve_palette_entry(const xxemul_win16 *process, uint32_t entry)
{
    if (!(entry & 0x02000000u)) return entry & 0xffffffu;
    unsigned count;
    const uint32_t *system = display_palette(process, &count);
    unsigned index = (uint16_t)entry;
    return index < count ? system[index] : 0u;
}

static const uint8_t *guest_bitmap_header(const xxemul_win16 *process, uint32_t address, size_t *length)
{
    const uint8_t *header = win16_guest_pointer(process, address, 4u, 0);
    if (!header) return NULL;
    uint32_t size = win16_u32(header);
    *length = size == 12u || size == 40u ? size : 4u;
    return win16_guest_pointer(process, address, *length, 0);
}

static xxemul_status create_dibitmap(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    enum { CBM_INIT = 4, DIB_RGB_COLORS = 0, DIB_PAL_COLORS = 1 };
    uint16_t color_use = win16_u16(args);
    uint32_t info_address = win16_u32(args + 2u), bits_address = win16_u32(args + 6u);
    uint32_t flags = win16_u32(args + 10u), header_address = win16_u32(args + 14u);
    const win16_dc *dc = get_dc_slot(process, win16_u16(args + 18u));
    if (!live_dc(process, dc) || !header_address || (flags & ~(uint32_t)CBM_INIT) || color_use > DIB_PAL_COLORS)
        return XXEMUL_STATUS_OK;

    size_t header_length;
    const uint8_t *header = guest_bitmap_header(process, header_address, &header_length);
    if (!header) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_dib_layout layout;
    if (!parse_bitmap_header(header, header_length, &layout)) return XXEMUL_STATUS_OK;

    const uint8_t *info = header, *bits = NULL;
    const uint32_t *palette = NULL;
    unsigned palette_count = 0u;
    size_t source_color_size = layout.color_size;
    if (flags & CBM_INIT) {
        if (!info_address || !bits_address) return XXEMUL_STATUS_OK;
        size_t info_length;
        info = guest_bitmap_header(process, info_address, &info_length);
        if (!info) return XXEMUL_STATUS_ADDRESS_FAULT;
        win16_dib_layout source;
        if (!parse_bitmap_header(info, info_length, &source) ||
            source.width != layout.width || source.height != layout.height) return XXEMUL_STATUS_OK;
        layout = source;
        source_color_size = color_use == DIB_RGB_COLORS ? layout.color_size : 2u;
        if (layout.colors > (WIN16_SEGMENT_SIZE - layout.header_size) / source_color_size)
            return XXEMUL_STATUS_ADDRESS_FAULT;
        info = win16_guest_pointer(process, info_address, layout.header_size + layout.colors * source_color_size, 0);
        bits = win16_guest_pointer(process, bits_address, layout.pixel_bytes, 0);
        if (!info || !bits) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (color_use == DIB_PAL_COLORS && layout.colors) {
            palette = palette_entries(process, dc->palette, &palette_count);
            if (!palette) return XXEMUL_STATUS_OK;
        }
    }

    size_t capacity = process->cpu->region_size;
    if (capacity < layout.header_size || layout.colors > (capacity - layout.header_size) / layout.color_size)
        return XXEMUL_STATUS_OK;
    size_t prefix = layout.header_size + layout.colors * layout.color_size;
    if (layout.pixel_bytes > capacity - prefix) return XXEMUL_STATUS_OK;
    uint8_t *dib = calloc(1u, prefix + layout.pixel_bytes);
    if (!dib) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(dib, info, layout.header_size);
    if (bits) {
        const uint8_t *colors = info + layout.header_size;
        uint8_t *table = dib + layout.header_size;
        if (palette) {
            for (size_t i = 0; i < layout.colors; ++i) {
                uint16_t index = win16_u16(colors + i * source_color_size);
                if (index >= palette_count) { free(dib); return XXEMUL_STATUS_OK; }
                uint32_t color = resolve_palette_entry(process, palette[index]);
                table[i * layout.color_size] = (uint8_t)(color >> 16u);
                table[i * layout.color_size + 1u] = (uint8_t)(color >> 8u);
                table[i * layout.color_size + 2u] = (uint8_t)color;
            }
        } else memcpy(table, colors, layout.colors * layout.color_size);
        memcpy(dib + prefix, bits, layout.pixel_bytes);
    }
    *value = store_bitmap(process, &layout, dib, dib);
    if (!*value) free(dib);
    return XXEMUL_STATUS_OK;
}

static uint32_t dc_color_argb(const xxemul_win16 *process, const win16_dc *dc, uint32_t color)
{
    unsigned type = color >> 24u;
    if (type == 1u || type == 2u) {
        unsigned count;
        const uint32_t *entries = palette_entries(process, dc->palette, &count);
        if (entries) {
            if (type == 1u) {
                unsigned index = (uint16_t)color;
                color = index < count ? resolve_palette_entry(process, entries[index]) : 0u;
            } else color = resolve_palette_entry(process, nearest_palette_color(color, entries, count));
        }
        if (dc->palette_realized && dc->background_palette && dc->window != MEMORY_DC) {
            const uint32_t *system = display_palette(process, &count);
            color = nearest_palette_color(color, system, count);
        }
    }
    return color_argb(color);
}

static uint16_t select_palette(xxemul_win16 *process, win16_dc *dc, uint16_t handle, uint16_t background)
{
    unsigned count;
    if (!palette_entries(process, handle, &count)) return 0u;
    uint16_t previous = dc->palette;
    if (handle != previous || (background != 0u) != dc->background_palette) dc->palette_realized = 0u;
    dc->palette = handle;
    dc->background_palette = background != 0u;
    return previous;
}

static uint16_t realize_palette(xxemul_win16 *process, win16_dc *dc)
{
    unsigned count;
    const uint32_t *entries = palette_entries(process, dc->palette, &count);
    if (!entries) return UINT16_MAX;
    unsigned changed = dc->palette_realized ? 0u : count;
    dc->palette_realized = 1u;
    if (dc->background_palette || dc->window == MEMORY_DC) return (uint16_t)changed;

    unsigned previous_count;
    const uint32_t *previous = display_palette(process, &previous_count);
    uint32_t realized[WIN16_PALETTE_ENTRIES];
    changed = 0u;
    /* The VGA frontend stores RGB pixels. Keep the current device palette for indexed GDI colors. */
    for (unsigned i = 0; i < count; ++i) {
        realized[i] = resolve_palette_entry(process, entries[i]);
        if (i >= previous_count || realized[i] != previous[i]) ++changed;
    }
    memcpy(process->display_palette, realized, count * sizeof(*realized));
    process->display_palette_count = (uint16_t)count;
    return (uint16_t)changed;
}

static uint16_t create_pen(xxemul_win16 *process, const uint8_t *args)
{
    enum { PS_SOLID = 0, PS_NULL = 5, PS_INSIDEFRAME = 6 };
    uint16_t style = win16_u16(args + 6u);
    int16_t width = (int16_t)win16_u16(args + 4u);
    if (width < 0 || (style != PS_SOLID && style != PS_NULL && style != PS_INSIDEFRAME)) return 0u;
    for (unsigned index = 0; index < WIN16_PEN_COUNT; ++index) {
        if (process->pens[index].active) continue;
        process->pens[index] = (win16_pen){win16_u32(args), width ? (uint16_t)width : 1u, 1u, style == PS_NULL};
        return (uint16_t)(WIN16_PEN_FIRST + index);
    }
    return 0u;
}

uint16_t win16_delete_pen(xxemul_win16 *process, uint16_t handle)
{
    win16_pen *pen = &process->pens[handle - WIN16_PEN_FIRST];
    if (!pen->active) return 0u;
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (live_dc(process, dc) && dc->pen == handle) return 0u;
    }
    *pen = (win16_pen){0};
    return 1u;
}

static uint32_t brush_argb(const xxemul_win16 *process, const win16_dc *dc)
{
    uint16_t handle = dc->brush;
    static const uint32_t stock[] = {0xffffffffu, 0xffc0c0c0u, 0xff808080u, 0xff404040u, 0xff000000u, 0u};
    if (handle >= WIN16_STOCK_OBJECT_FIRST && handle < WIN16_STOCK_OBJECT_FIRST + sizeof(stock) / sizeof(*stock))
        return stock[handle - WIN16_STOCK_OBJECT_FIRST];
    if (handle < WIN16_SOLID_BRUSH_FIRST || handle >= WIN16_SOLID_BRUSH_FIRST + sizeof(process->solid_brush_colors) / sizeof(*process->solid_brush_colors))
        return 0u;
    unsigned index = handle - WIN16_SOLID_BRUSH_FIRST;
    if (!(process->solid_brushes_in_use & (1u << index))) return 0u;
    return dc_color_argb(process, dc, process->solid_brush_colors[index]);
}

static int canvas_size(const xxemul_win16 *process, const win16_dc *dc, int32_t *width, int32_t *height)
{
    int32_t bounds[4] = {0, 0, WIN16_SCREEN_WIDTH, WIN16_SCREEN_HEIGHT};
    if (dc->window == MEMORY_DC) return 0;
    if (process->window_handle && dc->window == process->window_handle) {
        bounds[2] = process->window_width;
        bounds[3] = process->window_height;
    } else if (dc->window && dc->window != DESKTOP_WINDOW && dc->window != OWNED_DISPLAY_DC &&
               !win16_resource_window_rect(process, dc->window, 0, bounds)) return 0;
    *width = bounds[2] < WIN16_SCREEN_WIDTH ? bounds[2] : WIN16_SCREEN_WIDTH;
    *height = bounds[3] < WIN16_SCREEN_HEIGHT ? bounds[3] : WIN16_SCREEN_HEIGHT;
    return *width > 0 && *height > 0;
}

static struct win16_window_pixels *allocate_canvas(xxemul_win16 *process, uint16_t window, unsigned width, unsigned height)
{
    struct win16_window_pixels **link = window_pixels_link(process, window);
    if (*link && ((*link)->width != width || (*link)->height != height)) discard_window_pixels(process, link);
    struct win16_window_pixels *surface = *link;
    if (!surface || surface->window != window) {
        size_t count = (size_t)width * height;
        if (count > WINDOW_PIXEL_LIMIT - process->window_pixel_count) return NULL;
        surface = calloc(1u, sizeof(*surface) + count * sizeof(*surface->pixels));
        if (!surface) return NULL;
        surface->next = *link;
        surface->window = window;
        surface->width = width;
        surface->height = height;
        surface->pixels = (uint32_t *)(surface + 1);
        process->window_pixel_count += count;
        *link = surface;
    }
    return surface;
}

static uint32_t pen_argb(const xxemul_win16 *process, const win16_dc *dc, int32_t *width)
{
    uint16_t handle = dc->pen;
    *width = 1;
    if (handle == STOCK_BLACK_PEN) return 0xff000000u;
    if (handle == STOCK_WHITE_PEN) return 0xffffffffu;
    if (handle < WIN16_PEN_FIRST || handle >= WIN16_PEN_FIRST + WIN16_PEN_COUNT) return 0u;
    const win16_pen *pen = &process->pens[handle - WIN16_PEN_FIRST];
    if (!pen->active || pen->hollow) return 0u;
    *width = pen->width;
    return dc_color_argb(process, dc, pen->color);
}

static xxemul_status draw_rectangle(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args, uint32_t *value)
{
    int32_t width, height;
    if (!canvas_size(process, dc, &width, &height)) return XXEMUL_STATUS_OK;
    const int32_t left = (int16_t)win16_u16(args + 6u), top = (int16_t)win16_u16(args + 4u);
    const int32_t right = (int16_t)win16_u16(args + 2u), bottom = (int16_t)win16_u16(args);
    if (right <= left || bottom <= top) return XXEMUL_STATUS_OK;
    int32_t x0 = left > 0 ? left : 0, y0 = top > 0 ? top : 0;
    int32_t x1 = right < width ? right : width, y1 = bottom < height ? bottom : height;
    *value = 1u;
    if (x0 >= x1 || y0 >= y1) return XXEMUL_STATUS_OK;

    int32_t pen_width;
    uint32_t pen = pen_argb(process, dc, &pen_width);
    uint32_t brush = brush_argb(process, dc);
    if (!pen && !brush) return XXEMUL_STATUS_OK;
    struct win16_window_pixels *surface = allocate_canvas(process, dc->window, (unsigned)width, (unsigned)height);
    if (!surface) { *value = 0u; return XXEMUL_STATUS_OK; }
    for (int32_t y = y0; y < y1; ++y) {
        uint32_t *row = surface->pixels + (size_t)y * surface->width;
        for (int32_t x = x0; x < x1; ++x) {
            int border = x - left < pen_width || right - x <= pen_width || y - top < pen_width || bottom - y <= pen_width;
            uint32_t color = pen && border ? pen : brush;
            if (color) row[x] = color;
        }
    }
    return XXEMUL_STATUS_OK;
}

static uint16_t draw_line(xxemul_win16 *process, win16_dc *dc, int16_t end_x, int16_t end_y)
{
    int32_t width, height, pen_width;
    if (!canvas_size(process, dc, &width, &height)) return 0u;
    uint32_t pen = pen_argb(process, dc, &pen_width);
    if (pen_width > 1) return 0u;
    int32_t x = dc->current_x, y = dc->current_y;
    if (pen && (x != end_x || y != end_y)) {
        struct win16_window_pixels *surface = allocate_canvas(process, dc->window, (unsigned)width, (unsigned)height);
        if (!surface) return 0u;
        int32_t dx = abs(end_x - x), dy = -abs(end_y - y);
        int32_t sx = x < end_x ? 1 : -1, sy = y < end_y ? 1 : -1;
        int32_t error = dx + dy;
        while (x != end_x || y != end_y) {
            if (x >= 0 && x < width && y >= 0 && y < height) surface->pixels[(size_t)y * surface->width + (size_t)x] = pen;
            int32_t doubled = 2 * error;
            if (doubled >= dy) { error += dy; x += sx; }
            if (doubled <= dx) { error += dx; y += sy; }
        }
    }
    dc->current_x = end_x;
    dc->current_y = end_y;
    return 1u;
}

xxemul_status win16_gdi_dc_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    *value = 0u;
    if (ordinal == CREATE_DC) return create_display_dc(process, args, value);
    if (ordinal == CREATE_FONT) return create_font(process, args, value);
    if (ordinal == CREATE_PEN) { *value = create_pen(process, args); return XXEMUL_STATUS_OK; }
    if (ordinal == CREATE_PALETTE) return create_palette(process, win16_u32(args), value);
    if (ordinal == CREATE_DIBITMAP) return create_dibitmap(process, args, value);
    if (ordinal == GET_PALETTE_ENTRIES) return get_palette_entries(process, args, value);
    if (ordinal == CREATE_COMPATIBLE_DC) {
        uint16_t source = win16_u16(args);
        if (!source || live_dc(process, get_dc_slot(process, source))) *value = allocate_dc(process, MEMORY_DC);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_OBJECT) {
        const win16_font *font = get_font(process, win16_u16(args + 6u));
        return font ? get_font_object(process, font, args, value) : get_bitmap_object(process, args, value);
    }
    unsigned handle_offset = 6u;
    if (ordinal == DRAW_RECTANGLE) handle_offset = 8u;
    if (ordinal == LINE_TO || ordinal == MOVE_TO) handle_offset = 4u;
    if (ordinal == SELECT_OBJECT || ordinal == GET_DEVICE_CAPS) handle_offset = 2u;
    if (ordinal == SELECT_PALETTE || ordinal == USER_SELECT_PALETTE) handle_offset = 4u;
    if (ordinal == DELETE_DC || ordinal == REALIZE_PALETTE || ordinal == USER_REALIZE_PALETTE || ordinal == UPDATE_COLORS) handle_offset = 0u;
    if (ordinal == GET_TEXT_METRICS) handle_offset = 4u;
    win16_dc *dc = get_dc_slot(process, win16_u16(args + handle_offset));
    if (!live_dc(process, dc)) {
        if (ordinal == REALIZE_PALETTE || ordinal == USER_REALIZE_PALETTE) *value = UINT16_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SELECT_PALETTE || ordinal == USER_SELECT_PALETTE) {
        *value = select_palette(process, dc, win16_u16(args + 2u), win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == REALIZE_PALETTE || ordinal == USER_REALIZE_PALETTE) {
        *value = realize_palette(process, dc);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == UPDATE_COLORS) {
        if (!dc->window || dc->window == MEMORY_DC || dc->window == OWNED_DISPLAY_DC) return XXEMUL_STATUS_OK;
        /* Existing RGB pixels stay valid. A repaint can redraw colors using the current palette. */
        xxemul_status status = win16_invalidate_rect(process, dc->window, 0u, 0);
        *value = status == XXEMUL_STATUS_OK;
        return status;
    }
    if (ordinal == DRAW_RECTANGLE) return draw_rectangle(process, dc, args, value);
    if (ordinal == MOVE_TO) {
        *value = (uint32_t)(uint16_t)dc->current_y << 16u | (uint16_t)dc->current_x;
        dc->current_x = (int16_t)win16_u16(args + 2u);
        dc->current_y = (int16_t)win16_u16(args);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == LINE_TO) {
        *value = draw_line(process, dc, (int16_t)win16_u16(args + 2u), (int16_t)win16_u16(args));
        return XXEMUL_STATUS_OK;
    }

    if (ordinal == DELETE_DC) {
        if (dc->window == OWNED_DISPLAY_DC || dc->window == MEMORY_DC) {
            *dc = (win16_dc){0};
            *value = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_DEVICE_CAPS) {
        uint16_t cap = win16_u16(args);
        if (cap == HORZRES) *value = WIN16_SCREEN_WIDTH;
        if (cap == VERTRES) *value = WIN16_SCREEN_HEIGHT;
        return XXEMUL_STATUS_OK;
    }

    if (ordinal == SELECT_OBJECT) {
        *value = select_object(process, dc, win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_TEXT_METRICS) return get_text_metrics(process, win16_u32(args), value);

    int16_t count = (int16_t)win16_u16(args);
    if (count < 0) return XXEMUL_STATUS_OK;
    uint32_t address = win16_u32(args + 2u);
    if (ordinal == GET_TEXT_EXTENT) {
        if (count && !win16_guest_pointer(process, address, (size_t)count, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* Text uses the same fixed-size cells as the emulated display. */
        *value = (uint32_t)WIN16_FONT_HEIGHT << 16u | (uint16_t)(WIN16_FONT_WIDTH * count);
    } else if (ordinal == LP_TO_DP) {
        if (count && !win16_guest_pointer(process, address, 4u * (size_t)count, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* The supported MM_TEXT mapping already stores coordinates in pixels. */
        *value = 1u;
    }
    return XXEMUL_STATUS_OK;
}

static int32_t minimum(int32_t first, int32_t second)
{
    return first < second ? first : second;
}

static int32_t maximum(int32_t first, int32_t second)
{
    return first > second ? first : second;
}

static struct win16_invalid_window **find_invalid_window(xxemul_win16 *process, uint16_t handle)
{
    struct win16_invalid_window **link = &process->invalid_windows;
    while (*link && (*link)->handle != handle) link = &(*link)->next;
    return link;
}

static void discard_invalid_window(xxemul_win16 *process, uint16_t handle)
{
    struct win16_invalid_window **link = find_invalid_window(process, handle);
    struct win16_invalid_window *entry = *link;
    if (!entry) return;
    *link = entry->next;
    free(entry);
}

xxemul_status win16_get_update_rect(xxemul_win16 *process, uint16_t window, uint32_t address, uint32_t *value)
{
    *value = 0u;
    if (!window || !valid_window(process, window)) return XXEMUL_STATUS_OK;
    const struct win16_invalid_window *entry = *find_invalid_window(process, window);
    if (address) {
        uint8_t *rect = win16_guest_pointer(process, address, 8u, 1);
        if (!rect) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (unsigned index = 0; index < 4u; ++index)
            win16_put16(rect + 2u * index, entry ? (uint16_t)entry->rect[index] : 0u);
    }
    *value = entry != NULL;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_paint_window(xxemul_win16 *process, uint16_t window, uint32_t address, int begin,
                                 uint32_t *value)
{
    *value = 0u;
    if (!window || !valid_window(process, window)) return XXEMUL_STATUS_OK;
    uint8_t *paint = win16_guest_pointer(process, address, PAINTSTRUCT_SIZE, begin);
    if (!paint) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!begin) {
        win16_dc *dc = get_dc_slot(process, win16_u16(paint));
        if (dc && dc->painting && dc->window == window) *dc = (win16_dc){0};
        return XXEMUL_STATUS_OK;
    }

    uint16_t handle = allocate_dc(process, window);
    if (!handle) return XXEMUL_STATUS_OK;
    get_dc_slot(process, handle)->painting = 1u;
    memset(paint, 0, PAINTSTRUCT_SIZE);
    win16_put16(paint, handle);

    const struct win16_invalid_window *entry = *find_invalid_window(process, window);
    if (entry) {
        win16_put16(paint + 2u, entry->erase ? 1u : 0u);
        for (unsigned index = 0; index < 4u; ++index)
            win16_put16(paint + 4u + 2u * index, (uint16_t)entry->rect[index]);
        discard_invalid_window(process, window);
    }
    *value = handle;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_invalidate_rect(xxemul_win16 *process, uint16_t window, uint32_t rect_address, int erase)
{
    int32_t rect[4] = {0, 0, WIN16_SCREEN_WIDTH, WIN16_SCREEN_HEIGHT};
    if (!window) window = DESKTOP_WINDOW;
    if (window == process->window_handle) {
        rect[2] = process->window_width;
        rect[3] = process->window_height;
    } else if (window != DESKTOP_WINDOW && !win16_resource_window_rect(process, window, 0, rect)) {
        return XXEMUL_STATUS_OK;
    }

    if (rect_address) {
        const uint8_t *resource = win16_guest_pointer(process, rect_address, 8u, 0);
        if (!resource) return XXEMUL_STATUS_ADDRESS_FAULT;
        rect[0] = maximum(rect[0], (int16_t)win16_u16(resource));
        rect[1] = maximum(rect[1], (int16_t)win16_u16(resource + 2u));
        rect[2] = minimum(rect[2], (int16_t)win16_u16(resource + 4u));
        rect[3] = minimum(rect[3], (int16_t)win16_u16(resource + 6u));
    }
    if (rect[0] >= rect[2] || rect[1] >= rect[3]) return XXEMUL_STATUS_OK;

    struct win16_invalid_window **link = find_invalid_window(process, window);
    struct win16_invalid_window *entry = *link;
    if (!entry) {
        entry = malloc(sizeof(*entry));
        if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
        *entry = (struct win16_invalid_window){window, {rect[0], rect[1], rect[2], rect[3]}, erase, NULL};
        *link = entry;
    } else {
        entry->rect[0] = minimum(entry->rect[0], rect[0]);
        entry->rect[1] = minimum(entry->rect[1], rect[1]);
        entry->rect[2] = maximum(entry->rect[2], rect[2]);
        entry->rect[3] = maximum(entry->rect[3], rect[3]);
        entry->erase |= erase;
    }
    return XXEMUL_STATUS_OK;
}

int win16_gdi_update_window(xxemul_win16 *process, uint16_t window)
{
    if (!window || !valid_window(process, window)) return 0;
    /* Built-in controls publish their current state through the display model. */
    discard_invalid_window(process, window);
    return 1;
}

void win16_gdi_discard_window(xxemul_win16 *process, uint16_t window)
{
    discard_invalid_window(process, window);
    discard_window_pixels(process, window_pixels_link(process, window));
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (dc->window == window) *dc = (win16_dc){0};
    }
}

void win16_gdi_destroy(xxemul_win16 *process)
{
    while (process->invalid_windows) discard_invalid_window(process, process->invalid_windows->handle);
    while (process->window_pixels) discard_window_pixels(process, &process->window_pixels);
    for (unsigned i = 0; i < WIN16_PALETTE_COUNT; ++i) free(process->palettes[i]);
    for (unsigned i = 0; i < WIN16_BITMAP_COUNT; ++i) free(process->bitmaps[i].owned_dib);
}
