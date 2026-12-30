/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_gdi.h"
#include "xxemul_win16_dialogs.h"
#include "xxemul_win16_messages.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    WM_PAINT = 0x000f,
    WM_ERASEBKGND = 0x0014,
    FIRST_DC_HANDLE = 0x0700,
    FIRST_BITMAP_HANDLE = 0x0800,
    STOCK_MONO_BITMAP = FIRST_BITMAP_HANDLE - 1,
    DESKTOP_WINDOW = 0x0101,
    OWNED_DISPLAY_DC = UINT16_MAX,
    MEMORY_DC = UINT16_MAX - 1,
    METAFILE_DC = UINT16_MAX - 2,
    STOCK_WHITE_BRUSH = WIN16_STOCK_OBJECT_FIRST,
    STOCK_NULL_BRUSH = WIN16_STOCK_OBJECT_FIRST + 5,
    STOCK_WHITE_PEN = WIN16_STOCK_OBJECT_FIRST + 6,
    STOCK_BLACK_PEN = WIN16_STOCK_OBJECT_FIRST + 7,
    STOCK_SYSTEM_FONT = WIN16_STOCK_OBJECT_FIRST + 13,
    STOCK_DEFAULT_PALETTE = WIN16_STOCK_OBJECT_FIRST + 15,
    SET_MAP_MODE = 3,
    SET_BK_COLOR = 1,
    SET_BK_MODE = 2,
    SET_TEXT_COLOR = 9,
    SET_WINDOW_ORG = 11,
    SET_WINDOW_EXT = 12,
    SET_VIEWPORT_ORG = 13,
    SET_VIEWPORT_EXT = 14,
    LINE_TO = 19,
    MOVE_TO = 20,
    EXCLUDE_CLIP_RECT = 21,
    INTERSECT_CLIP_RECT = 22,
    DRAW_ARC = 23,
    DRAW_ELLIPSE = 24,
    DRAW_PIE = 26,
    DRAW_RECTANGLE = 27,
    DRAW_ROUND_RECT = 28,
    SET_PIXEL = 31,
    DRAW_POLYGON = 36,
    DRAW_POLYLINE = 37,
    ESCAPE = 38,
    COMBINE_RGN = 47,
    CREATE_ELLIPTIC_RGN = 54,
    GET_CLIP_BOX = 77,
    GET_PIXEL = 83,
    CREATE_META_FILE = 125,
    CLOSE_META_FILE = 126,
    DELETE_META_FILE = 127,
    GET_META_FILE_BITS = 159,
    GET_CHAR_WIDTH = 350,
    SAVE_DC = 30,
    TEXT_OUT = 33,
    BIT_BLT = 34,
    RESTORE_DC = 39,
    SELECT_CLIP_RGN = 44,
    SELECT_OBJECT = 45,
    CREATE_BITMAP = 48,
    CREATE_COMPATIBLE_BITMAP = 51,
    CREATE_COMPATIBLE_DC = 52,
    CREATE_DC = 53,
    CREATE_FONT = 56,
    CREATE_FONT_INDIRECT = 57,
    CREATE_PEN = 61,
    CREATE_RECT_RGN = 64,
    DP_TO_LP = 67,
    DELETE_DC = 68,
    GET_DEVICE_CAPS = 80,
    GET_MAP_MODE = 81,
    GET_OBJECT = 82,
    GET_TEXT_EXTENT = 91,
    UNREALIZE_OBJECT = 150,
    GET_TEXT_METRICS = 93,
    GET_VIEWPORT_EXT = 94,
    GET_VIEWPORT_ORG = 95,
    GET_WINDOW_EXT = 96,
    GET_WINDOW_ORG = 97,
    LP_TO_DP = 99,
    USER_SELECT_PALETTE = 282,
    USER_REALIZE_PALETTE = 283,
    EXT_TEXT_OUT = 351,
    CREATE_PALETTE = 360,
    SELECT_PALETTE = 361,
    REALIZE_PALETTE = 362,
    GET_PALETTE_ENTRIES = 363,
    UPDATE_COLORS = 366,
    CREATE_DIBITMAP = 442,
    SET_ROP2 = 4,
    PAT_BLT = 29,
    STRETCH_BLT = 35,
    GET_BITMAP_BITS = 74,
    SET_BITMAP_BITS = 106,
    GET_NEAREST_COLOR = 154,
    SET_PALETTE_ENTRIES = 364,
    ANIMATE_PALETTE = 367,
    SET_SYSTEM_PALETTE_USE = 373,
    GET_SYSTEM_PALETTE_USE = 374,
    GET_SYSTEM_PALETTE_ENTRIES = 375,
    START_DOC = 377,
    END_PAGE = 380,
    STRETCH_DIBITS = 439,
    R2_COPYPEN = 13,
    MOVE_TO_EX = 483,
    HORZRES = 8,
    VERTRES = 10,
    LOGPIXELSX = 88,
    LOGPIXELSY = 90,
    DEFAULT_LOGICAL_DPI = 96,
    TRANSPARENT = 1,
    OPAQUE = 2,
    ETO_OPAQUE = 2,
    ETO_CLIPPED = 4,
    MM_TEXT = 1,
    MM_ANISOTROPIC = 8,
    CELL_ASCENT = 12,
    TEXT_METRIC_SIZE = 31,
    PAINTSTRUCT_SIZE = 32,
    WINDOW_PIXEL_LIMIT = 4 * WIN16_SCREEN_WIDTH * WIN16_SCREEN_HEIGHT
};

struct win16_invalid_window {
    uint16_t handle;
    int32_t rect[4];
    int erase, sent;
    struct win16_invalid_window *next;
};

struct win16_saved_dc {
    win16_dc state;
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
    return dc && dc->font && (dc->window == OWNED_DISPLAY_DC || dc->window == MEMORY_DC || dc->window == METAFILE_DC ||
                               valid_window(process, dc->window));
}

static void release_spans(struct win16_spans *spans);
static void retain_spans(struct win16_spans *spans);

static void release_dc_state(win16_dc *dc)
{
    release_spans(dc->clip.spans);
    while (dc->saved) {
        struct win16_saved_dc *saved = dc->saved;
        release_spans(saved->state.clip.spans);
        dc->saved = saved->state.saved;
        free(saved);
    }
    *dc = (win16_dc){0};
}

static uint16_t save_dc(win16_dc *dc)
{
    enum { MAX_SAVED_DC_LEVEL = 64 };
    if (dc->save_level == MAX_SAVED_DC_LEVEL) return 0u;
    struct win16_saved_dc *saved = malloc(sizeof(*saved));
    if (!saved) return 0u;
    saved->state = *dc;
    retain_spans(dc->clip.spans);
    dc->saved = saved;
    return ++dc->save_level;
}

static uint16_t restore_dc(win16_dc *dc, int16_t level)
{
    int wanted = level < 0 ? (int)dc->save_level + level + 1 : level;
    if (wanted < 1 || wanted > dc->save_level) return 0u;
    do {
        struct win16_saved_dc *saved = dc->saved;
        release_spans(dc->clip.spans);
        *dc = saved->state;
        free(saved);
    } while (dc->save_level >= wanted);
    return 1u;
}

static int32_t minimum(int32_t first, int32_t second)
{
    return first < second ? first : second;
}

static int32_t maximum(int32_t first, int32_t second)
{
    return first > second ? first : second;
}

#include "xxemul_win16_regions.inc"

static void clip_dc_bounds(const win16_dc *dc, int32_t origin_x, int32_t origin_y,
                           int32_t *left, int32_t *top, int32_t *right, int32_t *bottom)
{
    if (!dc->clip.active) return;
    *left = maximum(*left, dc->clip.bounds[0] - origin_x);
    *top = maximum(*top, dc->clip.bounds[1] - origin_y);
    *right = minimum(*right, dc->clip.bounds[2] - origin_x);
    *bottom = minimum(*bottom, dc->clip.bounds[3] - origin_y);
}

int win16_gdi_object_selected(const xxemul_win16 *process, uint16_t handle)
{
    for (unsigned index = 0u; index < WIN16_DC_COUNT; ++index) {
        const win16_dc *dc = &process->device_contexts[index];
        for (; dc; dc = dc->saved ? &dc->saved->state : NULL)
            if (dc->bitmap == handle || dc->brush == handle || dc->pen == handle ||
                dc->font == handle || dc->palette == handle) return 1;
    }
    return 0;
}

static uint16_t allocate_dc(xxemul_win16 *process, uint16_t window)
{
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (live_dc(process, dc)) continue;
        release_dc_state(dc);
        uint16_t bitmap = window == MEMORY_DC ? STOCK_MONO_BITMAP : 0u;
        *dc = (win16_dc){.window = window, .brush = STOCK_WHITE_BRUSH, .pen = STOCK_BLACK_PEN,
                        .font = STOCK_SYSTEM_FONT, .bitmap = bitmap, .palette = STOCK_DEFAULT_PALETTE,
                        .background_color = UINT32_C(0x00ffffff), .background_mode = OPAQUE, .map_mode = MM_TEXT, .rop2 = R2_COPYPEN,
                        .window_extent = {1, 1}, .viewport_extent = {1, 1}};
        if (window == MEMORY_DC) {
            /* The default monochrome 1x1 bitmap belongs to this DC, including across SaveDC. */
            dc->mono = process->stock_mono[index];
            memset(dc->mono, 0, sizeof(process->stock_mono[index]));
            win16_put32(dc->mono, 40u);
            win16_put32(dc->mono + 4u, 1u);
            win16_put32(dc->mono + 8u, 1u);
            win16_put16(dc->mono + 12u, 1u);
            win16_put16(dc->mono + 14u, 1u);
            win16_put32(dc->mono + 44u, UINT32_C(0x00ffffff));
        }
        return (uint16_t)(FIRST_DC_HANDLE + index);
    }
    return 0u;
}

uint16_t win16_get_dc(xxemul_win16 *process, uint16_t window)
{
    return valid_window(process, window) ? allocate_dc(process, window) : 0u;
}

uint16_t win16_get_window_dc(xxemul_win16 *process, uint16_t window)
{
    uint16_t handle = win16_get_dc(process, window);
    if (handle) get_dc_slot(process, handle)->whole_window = 1u;
    return handle;
}

uint16_t win16_release_dc(xxemul_win16 *process, uint16_t window, uint16_t handle)
{
    win16_dc *dc = get_dc_slot(process, handle);
    if (!dc || dc->painting || dc->recording || dc->window != window || window == OWNED_DISPLAY_DC || window == MEMORY_DC) return 0u;
    release_dc_state(dc);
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
        process->bitmaps[index] = (win16_bitmap){dib, owned_dib, 0u, layout->width, layout->height, layout->depth};
        return (uint16_t)(FIRST_BITMAP_HANDLE + index);
    }
    return 0u;
}

uint16_t win16_load_bitmap(xxemul_win16 *process, uint16_t instance, uint32_t name)
{
    const win16_resources *resources = win16_module_resources(process, instance);
    if (!resources) return 0u;
    const uint8_t *dib;
    size_t length;
    xxemul_status status;
    if (name >> 16u) {
        const char *text = win16_guest_string(process, name, NULL);
        if (!text) return 0u;
        status = xxemul_win16_resources_named_slice(resources, WIN16_RT_BITMAP, text, &dib, &length);
    } else status = xxemul_win16_resources_slice(resources, WIN16_RT_BITMAP, (uint16_t)name, &dib, &length);
    win16_dib_layout layout;
    if (status != XXEMUL_STATUS_OK || !parse_bitmap_header(dib, length, &layout) ||
        layout.colors > (length - layout.header_size) / layout.color_size) return 0u;
    size_t prefix = layout.header_size + layout.colors * layout.color_size;
    if (layout.pixel_bytes > length - prefix) return 0u;
    if (resources == process->resources) return store_bitmap(process, &layout, dib, NULL);
    /* A GDI object loaded from a DLL can outlive that DLL's resource table. */
    size_t bitmap_size = prefix + layout.pixel_bytes;
    uint8_t *copy = malloc(bitmap_size);
    if (!copy) return 0u;
    memcpy(copy, dib, bitmap_size);
    uint16_t handle = store_bitmap(process, &layout, copy, copy);
    if (!handle) free(copy);
    return handle;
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
        if (dc != except)
            for (; dc; dc = dc->saved ? &dc->saved->state : NULL)
                if (dc->bitmap == handle) return 1;
    }
    return 0;
}

uint16_t win16_delete_bitmap(xxemul_win16 *process, uint16_t handle)
{
    if (handle == STOCK_MONO_BITMAP) return 1u;
    if (!get_bitmap(process, handle) || bitmap_selected(process, NULL, handle)) return 0u;
    win16_bitmap *bitmap = &process->bitmaps[handle - FIRST_BITMAP_HANDLE];
    if (bitmap->guest_block) win16_global_release(process, bitmap->guest_block);
    else free(bitmap->owned_dib);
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

static uint16_t store_font(xxemul_win16 *process, const uint8_t *logfont)
{
    for (unsigned index = 0; index < WIN16_FONT_COUNT; ++index) {
        win16_font *font = &process->fonts[index];
        if (font->active) continue;
        memcpy(font->logfont, logfont, WIN16_LOGFONT_SIZE);
        font->active = 1u;
        return (uint16_t)(WIN16_FONT_FIRST + index);
    }
    return 0u;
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

    uint8_t logfont[WIN16_LOGFONT_SIZE] = {0};
    /* Pascal pushes the face pointer last. Match the packed LOGFONT layout. */
    for (unsigned field = 0; field < 5u; ++field)
        win16_put16(logfont + 2u * field, win16_u16(args + 28u - 2u * field));
    for (unsigned field = 0; field < 8u; ++field)
        logfont[10u + field] = args[18u - 2u * field];
    if (face_length) memcpy(logfont + FACE_OFFSET, face, face_length);
    *value = store_font(process, logfont);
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
    if (!get_font(process, handle) || win16_gdi_object_selected(process, handle)) return 0u;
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

static void write_text_metrics(uint8_t *metrics)
{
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
    win16_put16(metrics + 27u, DEFAULT_LOGICAL_DPI);
    win16_put16(metrics + 29u, DEFAULT_LOGICAL_DPI);
}

static xxemul_status get_text_metrics(xxemul_win16 *process, uint32_t address, uint32_t *value)
{
    uint8_t *metrics = win16_guest_pointer(process, address, TEXT_METRIC_SIZE, 1);
    if (!metrics) return XXEMUL_STATUS_ADDRESS_FAULT;
    write_text_metrics(metrics);
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

static const char family_name[] = "System";

static void write_system_font(uint8_t *font)
{
    win16_put16(font, WIN16_FONT_HEIGHT);
    win16_put16(font + 2u, WIN16_FONT_WIDTH);
    win16_put16(font + 8u, 400u);
    font[17] = 0x31u; /* Fixed-pitch raster font in the modern family. */
    memcpy(font + 18u, family_name, sizeof(family_name));
}

xxemul_status win16_enum_font_families(xxemul_win16 *process, const uint8_t *args, uint32_t *value, int *callback)
{
    enum { FONT_RECORD_SIZE = 146, METRICS_RECORD_SIZE = 48, CALLBACK_SIZE = 18, RASTER_FONTTYPE = 1 };
    static const char style_name[] = "Regular";
    *value = 0u;
    if (!live_dc(process, get_dc_slot(process, win16_u16(args + 12u)))) return XXEMUL_STATUS_OK;
    uint32_t family_address = win16_u32(args + 8u), procedure = win16_u32(args + 4u);
    const char *family = family_address ? win16_guest_string(process, family_address, NULL) : NULL;
    if (family_address && !family) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (family) {
        const char *name = family_name;
        while (*name && tolower((unsigned char)*name) == tolower((unsigned char)*family)) {
            ++family;
            ++name;
        }
        if (*family || *name) { *value = 1u; return XXEMUL_STATUS_OK; }
    }
    if (!procedure) return XXEMUL_STATUS_OK;
    if (!win16_guest_code(process, procedure)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (process->font_enum_depth == WIN16_FONT_ENUM_DEPTH) return XXEMUL_STATUS_LIMIT_REACHED;
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP], ss = state->segment[XXEMUL_X86_SS];
    uint16_t caller_ds = state->segment[XXEMUL_X86_DS];
    size_t frame_size = CALLBACK_SIZE + FONT_RECORD_SIZE + METRICS_RECORD_SIZE;
    if (sp < frame_size) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t callback_sp = (uint16_t)(sp - frame_size);
    uint32_t address = (uint32_t)ss << 16u | callback_sp;
    uint8_t *frame = win16_guest_pointer(process, address, frame_size, 1);
    if (!frame || !win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(procedure >> 16u)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(frame, 0, frame_size);
    win16_put16(frame, WIN16_FONT_ENUM_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    win16_put32(frame + 4u, win16_u32(args));
    win16_put16(frame + 8u, RASTER_FONTTYPE);
    win16_put32(frame + 10u, address + CALLBACK_SIZE + FONT_RECORD_SIZE);
    win16_put32(frame + 14u, address + CALLBACK_SIZE);
    uint8_t *font = frame + CALLBACK_SIZE;
    write_system_font(font);
    memcpy(font + 50u, family_name, sizeof(family_name));
    memcpy(font + 114u, style_name, sizeof(style_name));
    write_text_metrics(font + FONT_RECORD_SIZE);
    process->font_enum_frames[process->font_enum_depth++] = (win16_font_enum_frame){
        ss, sp, (uint16_t)(callback_sp + CALLBACK_SIZE), caller_ds
    };
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | callback_sp;
    state->flags &= ~UINT64_C(0x0400);
    state->ip = (uint16_t)procedure;
    *callback = 1;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_enum_font_return(xxemul_win16 *process)
{
    if (!process->font_enum_depth) return XXEMUL_STATUS_ADDRESS_FAULT;
    const win16_font_enum_frame *frame = &process->font_enum_frames[process->font_enum_depth - 1u];
    xxemul_x86_state *state = &process->cpu->x86;
    if (state->segment[XXEMUL_X86_SS] != frame->stack || (uint16_t)state->gpr[XXEMUL_X86_RSP] != frame->records_sp ||
        !win16_load_register(process, XXEMUL_X86_DS, frame->data)) return XXEMUL_STATUS_ADDRESS_FAULT;
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | frame->entry_sp;
    --process->font_enum_depth;
    return XXEMUL_STATUS_OK;
}

enum {
    WIN16_DT_CENTER = 0x01, WIN16_DT_RIGHT = 0x02, WIN16_DT_VCENTER = 0x04, WIN16_DT_BOTTOM = 0x08, WIN16_DT_WORDBREAK = 0x10,
    WIN16_DT_TABSTOP = 0x80, WIN16_DT_INTERNAL = 0x1000,
    WIN16_DT_SINGLELINE = 0x20, WIN16_DT_EXPANDTABS = 0x40, WIN16_DT_NOCLIP = 0x100, WIN16_DT_EXTERNALLEADING = 0x200,
    WIN16_DT_CALCRECT = 0x400, WIN16_DT_NOPREFIX = 0x800
};

static int text_line_break(char character)
{
    return character == '\r' || character == '\n';
}

typedef void (*win16_text_line)(void *context, const char *text, size_t length, size_t cells, size_t row);

static size_t text_cell_count(char character, size_t column, uint16_t format)
{
    return character == '\t' && (format & WIN16_DT_EXPANDTABS) ? 8u - column % 8u : 1u;
}

static size_t layout_draw_text(const char *text, size_t length, size_t columns, uint16_t format, size_t *lines,
                              win16_text_line draw, void *context)
{
    size_t widest = 0, current = 0, spaces = 0, line_start = 0, space_start = 0, row = 0;
    int single = (format & WIN16_DT_SINGLELINE) != 0;
    int wrap = !single && (format & WIN16_DT_WORDBREAK);
    *lines = 1u;
    for (size_t i = 0; i < length;) {
        char character = text[i];
        if (!single && text_line_break(character)) {
            if (current + spaces > widest) widest = current + spaces;
            if (draw) draw(context, text + line_start, i - line_start, current + spaces, row++);
            current = spaces = 0;
            ++i;
            if (i < length && text_line_break(text[i]) && text[i] != character) ++i;
            line_start = i;
            if (i < length) ++*lines;
            continue;
        }
        if (wrap && (character == ' ' || character == '\t')) {
            if (!spaces) space_start = i;
            spaces += text_cell_count(character, current + spaces, format);
            ++i;
            continue;
        }

        size_t word = 0, word_start = i;
        do {
            character = text[i++];
            if (character != '&' || (format & WIN16_DT_NOPREFIX))
                word += text_cell_count(character, current + spaces + word, format);
            else if (i < length && text[i] == '&') { ++word; ++i; }
        } while (wrap && i < length && text[i] != ' ' && text[i] != '\t' && !text_line_break(text[i]));

        if (wrap && current && current + spaces + word > columns) {
            if (current > widest) widest = current;
            size_t end = spaces ? space_start : word_start;
            if (draw) draw(context, text + line_start, end - line_start, current, row++);
            line_start = word_start;
            current = spaces = 0;
            ++*lines;
        }
        current += spaces + word;
        spaces = 0;
    }
    if (draw && line_start < length) draw(context, text + line_start, length - line_start, current + spaces, row);
    return current + spaces > widest ? current + spaces : widest;
}

static xxemul_status render_draw_text(xxemul_win16 *process, const win16_dc *dc, const char *text, size_t length,
                                       const uint8_t *rect, uint16_t format, const uint8_t *clip, const uint8_t *fill,
                                       uint32_t *value);

xxemul_status win16_draw_text(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    const uint16_t supported_formats = WIN16_DT_CENTER | WIN16_DT_RIGHT | WIN16_DT_WORDBREAK | WIN16_DT_SINGLELINE |
        WIN16_DT_EXPANDTABS | WIN16_DT_NOCLIP | WIN16_DT_EXTERNALLEADING | WIN16_DT_CALCRECT | WIN16_DT_NOPREFIX |
        WIN16_DT_VCENTER | WIN16_DT_BOTTOM | WIN16_DT_TABSTOP | WIN16_DT_INTERNAL;
    const uint16_t format = win16_u16(args);
    if (format & (uint16_t)~supported_formats) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const win16_dc *dc = get_dc_slot(process, win16_u16(args + 12u));
    if (!live_dc(process, dc)) return XXEMUL_STATUS_OK;

    int16_t count = (int16_t)win16_u16(args + 6u);
    uint32_t text_address = win16_u32(args + 8u), rect_address = win16_u32(args + 2u);
    if (!text_address || !rect_address || count < -1) return XXEMUL_STATUS_OK;
    uint8_t *rect = win16_guest_pointer(process, rect_address, 8u, (format & WIN16_DT_CALCRECT) != 0u);
    size_t length = count >= 0 ? (size_t)count : 0u;
    const char *text = count == -1 ? win16_guest_string(process, text_address, &length) :
        (const char *)win16_guest_pointer(process, text_address, length ? length : 1u, 0);
    if (!rect || !text) return XXEMUL_STATUS_ADDRESS_FAULT;

    if (!(format & WIN16_DT_CALCRECT))
        return render_draw_text(process, dc, text, length, rect, format, (format & WIN16_DT_NOCLIP) ? NULL : rect, NULL, value);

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
    size_t cells = layout_draw_text(text, length, width > 0 ? (size_t)width / WIN16_FONT_WIDTH : 0u,
                                    format, &lines, NULL, NULL);
    int32_t height = (int32_t)(lines * WIN16_FONT_HEIGHT);
    win16_put16(rect + 4u, (uint16_t)(left + (int32_t)(cells * WIN16_FONT_WIDTH)));
    win16_put16(rect + 6u, (uint16_t)(top + height));
    *value = (uint16_t)height;
    return XXEMUL_STATUS_OK;
}

static xxemul_status text_out(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args, uint32_t *value)
{
    int16_t count = (int16_t)win16_u16(args);
    if (count < 0) return XXEMUL_STATUS_OK;
    if (!count) { *value = 1u; return XXEMUL_STATUS_OK; }
    const uint8_t *text = win16_guest_pointer(process, win16_u32(args + 2u), (size_t)count, 0);
    if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint8_t rect[8] = {0};
    win16_put16(rect, win16_u16(args + 8u));
    win16_put16(rect + 2u, win16_u16(args + 6u));
    xxemul_status status = render_draw_text(process, dc, (const char *)text, (size_t)count, rect,
        WIN16_DT_SINGLELINE | WIN16_DT_NOCLIP | WIN16_DT_NOPREFIX, NULL, NULL, value);
    *value = *value != 0u;
    return status;
}

static xxemul_status ext_text_out(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args, uint32_t *value)
{
    uint16_t count = win16_u16(args + 4u), flags = win16_u16(args + 14u);
    if (win16_u32(args) || (flags & (uint16_t)~(ETO_OPAQUE | ETO_CLIPPED))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    uint32_t rect_address = win16_u32(args + 10u);
    if (flags && !rect_address) return XXEMUL_STATUS_OK;
    const uint8_t *clip = flags ? win16_guest_pointer(process, rect_address, 8u, 0) : NULL;
    const char *text = count ? (const char *)win16_guest_pointer(process, win16_u32(args + 6u), count, 0) : "";
    if (!text || (flags && !clip)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint8_t origin[8] = {0};
    win16_put16(origin, win16_u16(args + 18u));
    win16_put16(origin + 2u, win16_u16(args + 16u));
    if (!count && !(flags & ETO_OPAQUE)) { *value = 1u; return XXEMUL_STATUS_OK; }
    xxemul_status status = render_draw_text(process, dc, text, count, origin, WIN16_DT_SINGLELINE | WIN16_DT_NOPREFIX,
                                           (flags & ETO_CLIPPED) ? clip : NULL, (flags & ETO_OPAQUE) ? clip : NULL, value);
    *value = *value != 0u;
    return status;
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
    if (index >= WIN16_PALETTE_COUNT || !process->palettes[index] || win16_gdi_object_selected(process, handle)) return 0u;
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

static xxemul_status create_bitmap(xxemul_win16 *process, int32_t width, int32_t height, unsigned planes,
                                  unsigned depth, uint32_t bits_address, uint32_t *value)
{
    enum { INFO_HEADER_SIZE = 40, COLOR_ENTRY_SIZE = 4 };
    if (width < 0 || height < 0) return XXEMUL_STATUS_OK;
    if (!width || !height) {
        /* GDI substitutes an empty monochrome bitmap for a zero extent. */
        width = height = 1;
        planes = depth = 1u;
        bits_address = 0u;
    }
    if (planes != 1u || (depth != 1u && depth != 4u && depth != 8u && depth != 16u && depth != 24u && depth != 32u))
        return XXEMUL_STATUS_OK;

    size_t row_bits = (size_t)width * depth;
    size_t source_stride = (row_bits + 15u) / 16u * 2u;
    size_t dib_stride = (row_bits + 31u) / 32u * 4u;
    if (source_stride > INT16_MAX || (size_t)height > SIZE_MAX / dib_stride) return XXEMUL_STATUS_OK;
    size_t colors = depth <= 8u ? (size_t)1u << depth : 0u;
    size_t prefix = INFO_HEADER_SIZE + colors * COLOR_ENTRY_SIZE;
    size_t pixels = (size_t)height * dib_stride;
    size_t capacity = process->cpu->region_size;
    if (prefix > capacity || pixels > capacity - prefix) return XXEMUL_STATUS_OK;

    const uint8_t *bits = NULL;
    if (bits_address) {
        bits = win16_huge_pointer(process, bits_address, (size_t)height * source_stride, 0);
        if (!bits) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    uint8_t *dib = calloc(1u, prefix + pixels);
    if (!dib) return XXEMUL_STATUS_OUT_OF_MEMORY;
    win16_put32(dib, INFO_HEADER_SIZE);
    win16_put32(dib + 4u, (uint32_t)width);
    /* A DDB supplies top-down WORD-aligned rows. Keep top-down order in the owned DIB. */
    win16_put32(dib + 8u, (uint32_t)-height);
    win16_put16(dib + 12u, 1u);
    win16_put16(dib + 14u, (uint16_t)depth);
    win16_put32(dib + 20u, (uint32_t)pixels);
    win16_put32(dib + 32u, (uint32_t)colors);
    if (depth == 1u) win16_put32(dib + INFO_HEADER_SIZE + COLOR_ENTRY_SIZE, UINT32_C(0x00ffffff));
    else if (colors) {
        unsigned count;
        const uint32_t *palette = display_palette(process, &count);
        for (unsigned index = 0u; index < count && index < colors; ++index) {
            /* The stock 4-bit table uses the eight dark and eight bright colors.
             * For 8-bit DDBs the ten bright system colors occupy the last ten slots. */
            unsigned source = index, slot = index;
            if (palette == stock_palette) {
                if (depth == 4u && index >= 8u) source += 4u;
                if (depth == 8u && index >= 10u) slot += 236u;
            }
            win16_put32(dib + INFO_HEADER_SIZE + slot * COLOR_ENTRY_SIZE, color_argb(palette[source]) & UINT32_C(0x00ffffff));
        }
    }
    if (bits) {
        size_t row_bytes = (row_bits + 7u) / 8u;
        for (size_t row = 0u; row < (size_t)height; ++row)
            memcpy(dib + prefix + row * dib_stride, bits + row * source_stride, row_bytes);
    }
    win16_dib_layout layout = {(uint16_t)width, (uint16_t)height, (uint16_t)depth,
                               INFO_HEADER_SIZE, COLOR_ENTRY_SIZE, colors, pixels};
    *value = store_bitmap(process, &layout, dib, dib);
    if (!*value) free(dib);
    return XXEMUL_STATUS_OK;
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
        bits = win16_huge_pointer(process, bits_address, layout.pixel_bytes, 0);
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
    if (!pen->active || win16_gdi_object_selected(process, handle)) return 0u;
    *pen = (win16_pen){0};
    return 1u;
}

static uint32_t brush_argb(const xxemul_win16 *process, const win16_dc *dc, uint16_t handle)
{
    static const uint32_t stock[] = {0xffffffffu, 0xffc0c0c0u, 0xff808080u, 0xff404040u, 0xff000000u, 0u};
    if (handle >= WIN16_STOCK_OBJECT_FIRST && handle < WIN16_STOCK_OBJECT_FIRST + sizeof(stock) / sizeof(*stock))
        return stock[handle - WIN16_STOCK_OBJECT_FIRST];
    if (handle < WIN16_SOLID_BRUSH_FIRST || handle >= WIN16_SOLID_BRUSH_FIRST + sizeof(process->solid_brush_colors) / sizeof(*process->solid_brush_colors))
        return 0u;
    unsigned index = handle - WIN16_SOLID_BRUSH_FIRST;
    if (!(process->solid_brushes_in_use & (1u << index)) || (process->hollow_brushes & (1u << index))) return 0u;
    return dc_color_argb(process, dc, process->solid_brush_colors[index]);
}

/* A class background is a brush or a system color index plus one. */
uint32_t win16_background_argb(const xxemul_win16 *process, uint16_t brush)
{
    static const uint32_t system_colors[] = {0xffc0c0c0u, 0xff008080u, 0xff000080u, 0xff808080u, 0xffffffffu, 0xffffffffu, 0xff000000u,
        0xff000000u, 0xff000000u, 0xffffffffu, 0xffc0c0c0u, 0xffc0c0c0u, 0xffc0c0c0u, 0xff000080u, 0xffffffffu, 0xffc0c0c0u,
        0xff808080u, 0xff808080u, 0xff000000u};
    if (!brush) return 0u;
    if (brush <= sizeof(system_colors) / sizeof(*system_colors)) return system_colors[brush - 1u];
    win16_dc screen = {0};
    return brush_argb(process, &screen, brush);
}

static int canvas_size(const xxemul_win16 *process, const win16_dc *dc, int32_t *width, int32_t *height,
                       int32_t *origin_y)
{
    if (dc->window == MEMORY_DC) return 0;
    *width = WIN16_SCREEN_WIDTH;
    *height = WIN16_SCREEN_HEIGHT;
    *origin_y = 0;
    if (dc->window && dc->window != DESKTOP_WINDOW && dc->window != OWNED_DISPLAY_DC) {
        int32_t bounds[4], client[4];
        if (!win16_resource_window_rect(process, dc->window, 1, bounds)) return 0;
        *width = bounds[2] - bounds[0];
        *height = bounds[3] - bounds[1];
        if (!dc->whole_window && win16_resource_window_rect(process, dc->window, 0, client))
            *origin_y = *height - client[3];
        if (*width > WIN16_SCREEN_WIDTH) *width = WIN16_SCREEN_WIDTH;
        if (*height > WIN16_SCREEN_HEIGHT) *height = WIN16_SCREEN_HEIGHT;
    }
    return *width > 0 && *height > *origin_y;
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

static int64_t mapped_coordinate(const win16_dc *dc, unsigned axis, int32_t coordinate, int inverse)
{
    int32_t from_origin = inverse ? dc->viewport_origin[axis] : dc->window_origin[axis];
    int32_t to_origin = inverse ? dc->window_origin[axis] : dc->viewport_origin[axis];
    int32_t from_extent = inverse ? dc->viewport_extent[axis] : dc->window_extent[axis];
    int32_t to_extent = inverse ? dc->window_extent[axis] : dc->viewport_extent[axis];
    int64_t numerator = (int64_t)(coordinate - from_origin) * to_extent;
    if (from_extent < 0) { from_extent = -from_extent; numerator = -numerator; }
    numerator += numerator < 0 ? -(from_extent / 2) : from_extent / 2;
    return to_origin + numerator / from_extent;
}

static uint32_t packed_coordinates(const int16_t pair[2])
{
    return (uint32_t)(uint16_t)pair[1] << 16u | (uint16_t)pair[0];
}

static uint32_t set_mapping_pair(const win16_dc *dc, int16_t pair[2], const uint8_t *args, int extent)
{
    uint32_t previous = packed_coordinates(pair);
    if (extent && dc->map_mode == MM_TEXT) return previous;
    int16_t x = (int16_t)win16_u16(args + 2u), y = (int16_t)win16_u16(args);
    if (extent && (!x || !y)) return 0u;
    pair[0] = x;
    pair[1] = y;
    return previous;
}

static xxemul_status map_guest_points(xxemul_win16 *process, const win16_dc *dc, uint32_t address,
                                      int count, int inverse, uint32_t *value)
{
    uint8_t *points = count ? win16_guest_pointer(process, address, (size_t)count * 4u, 1) : NULL;
    if (count && !points) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (dc->window_extent[0] != dc->viewport_extent[0] || dc->window_extent[1] != dc->viewport_extent[1] ||
        dc->window_origin[0] != dc->viewport_origin[0] || dc->window_origin[1] != dc->viewport_origin[1]) {
        for (int index = 0; index < count; ++index) {
            for (unsigned axis = 0; axis < 2; ++axis) {
                const uint8_t *p = points + (size_t)index * 4u + axis * 2u;
                int64_t converted = mapped_coordinate(dc, axis, (int16_t)win16_u16(p), inverse);
                if (converted < INT16_MIN || converted > INT16_MAX) return XXEMUL_STATUS_OK;
            }
        }
        for (int index = 0; index < count; ++index) {
            for (unsigned axis = 0; axis < 2; ++axis) {
                uint8_t *p = points + (size_t)index * 4u + axis * 2u;
                win16_put16(p, (uint16_t)mapped_coordinate(dc, axis, (int16_t)win16_u16(p), inverse));
            }
        }
    }
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

struct win16_blit_surface {
    const win16_dc *dc;
    win16_dib_layout layout;
    const uint8_t *dib;
    const uint32_t *canvas;
    int32_t width, height, origin_y;
    unsigned top_down;
};

static int blit_surface(const xxemul_win16 *process, const win16_dc *dc, struct win16_blit_surface *surface)
{
    surface->dc = dc;
    if (dc->window != MEMORY_DC)
        return canvas_size(process, dc, &surface->width, &surface->height, &surface->origin_y);
    const win16_bitmap *bitmap = get_bitmap(process, dc->bitmap);
    if (!bitmap) return 0;
    surface->dib = dc->bitmap == STOCK_MONO_BITMAP ? dc->mono : bitmap->dib;
    if (!surface->dib) return 0;
    if (!parse_bitmap_header(surface->dib, win16_u32(surface->dib), &surface->layout)) return 0;
    surface->width = surface->layout.width;
    surface->height = surface->layout.height;
    surface->top_down = surface->layout.header_size == 40u && (int32_t)win16_u32(surface->dib + 8u) < 0;
    return 1;
}

static size_t blit_bits_offset(const struct win16_blit_surface *surface)
{
    return surface->layout.header_size + surface->layout.colors * surface->layout.color_size;
}

static size_t blit_row_offset(const struct win16_blit_surface *surface, int32_t y)
{
    if (!surface->top_down) y = surface->height - y - 1;
    return blit_bits_offset(surface) + (size_t)y * (surface->layout.pixel_bytes / surface->layout.height);
}

static uint32_t rgb_triplet(const uint8_t *p)
{
    return (uint32_t)p[2] << 16u | (uint32_t)p[1] << 8u | p[0];
}

static uint32_t blit_sample(const struct win16_blit_surface *surface, int32_t x, int32_t y)
{
    if (!surface->dib) {
        size_t index = (size_t)(y + surface->origin_y) * (size_t)surface->width + (size_t)x;
        return surface->canvas ? surface->canvas[index] & UINT32_C(0x00ffffff) : 0u;
    }
    const uint8_t *row = surface->dib + blit_row_offset(surface, y);
    switch (surface->layout.depth) {
        case 1: return (row[x / 8] >> (7 - x % 8)) & 1u;
        case 4: return (row[x / 2] >> (x % 2 ? 0 : 4)) & 15u;
        case 8: return row[x];
        case 16: return win16_u16(row + (size_t)x * 2u);
        case 24: return rgb_triplet(row + (size_t)x * 3u);
        default: return win16_u32(row + (size_t)x * 4u);
    }
}

static uint32_t blit_palette_rgb(const struct win16_blit_surface *surface, size_t index)
{
    return rgb_triplet(surface->dib + surface->layout.header_size + index * surface->layout.color_size);
}

static uint32_t blit_rgb(const struct win16_blit_surface *surface, uint32_t sample)
{
    if (surface->layout.depth && surface->layout.depth <= 8u)
        return sample < surface->layout.colors ? blit_palette_rgb(surface, sample) : 0u;
    if (surface->layout.depth == 16u) {
        uint32_t red = (sample >> 10u) & 31u, green = (sample >> 5u) & 31u, blue = sample & 31u;
        return ((red << 3u | red >> 2u) << 16u) | ((green << 3u | green >> 2u) << 8u) | (blue << 3u | blue >> 2u);
    }
    return sample & UINT32_C(0x00ffffff);
}

static uint32_t blit_color_sample(const struct win16_blit_surface *surface, uint32_t rgb)
{
    uint32_t red = rgb >> 16u, green = (rgb >> 8u) & 255u, blue = rgb & 255u;
    if (!surface->layout.depth || surface->layout.depth > 8u) {
        if (surface->layout.depth == 16u) return (red >> 3u) << 10u | (green >> 3u) << 5u | blue >> 3u;
        return rgb;
    }
    uint32_t best = 0u;
    int best_distance = INT32_MAX;
    for (size_t index = 0; index < surface->layout.colors; ++index) {
        uint32_t candidate = blit_palette_rgb(surface, index);
        int dr = (int)red - (int)(candidate >> 16u);
        int dg = (int)green - (int)((candidate >> 8u) & 255u);
        int db = (int)blue - (int)(candidate & 255u);
        int distance = dr * dr + dg * dg + db * db;
        if (distance < best_distance) {
            best_distance = distance;
            best = (uint32_t)index;
            if (!distance) break;
        }
    }
    return best;
}

static void blit_store_sample(const struct win16_blit_surface *surface, uint8_t *dib, uint32_t *pixels,
                              int32_t x, int32_t y, uint32_t sample)
{
    if (surface->dc && !clip_contains(surface->dc, x, y)) return;
    if (pixels) {
        pixels[(size_t)(y + surface->origin_y) * (size_t)surface->width + (size_t)x] = UINT32_C(0xff000000) | sample;
        return;
    }
    uint8_t *row = dib + blit_row_offset(surface, y);
    switch (surface->layout.depth) {
        case 1: case 4: {
            unsigned bits = surface->layout.depth;
            size_t bit = (size_t)x * bits;
            unsigned shift = 8u - bits - (unsigned)(bit % 8u);
            unsigned mask = ((1u << bits) - 1u) << shift;
            row[bit / 8u] = (uint8_t)((row[bit / 8u] & ~mask) | (sample << shift & mask));
            break;
        }
        case 8: row[x] = (uint8_t)sample; break;
        case 16: win16_put16(row + (size_t)x * 2u, (uint16_t)sample); break;
        case 24:
            row += (size_t)x * 3u;
            row[0] = (uint8_t)sample;
            row[1] = (uint8_t)(sample >> 8u);
            row[2] = (uint8_t)(sample >> 16u);
            break;
        default: win16_put32(row + (size_t)x * 4u, sample); break;
    }
}

static void clip_blit_axis(int32_t origin, int32_t size, int32_t *start, int32_t *end)
{
    if (*start < -origin) *start = -origin;
    if (*end > size - origin) *end = size - origin;
}

static uint8_t *writable_blit_bitmap(xxemul_win16 *process, const win16_dc *dc, const struct win16_blit_surface *surface)
{
    if (dc->bitmap == STOCK_MONO_BITMAP) return dc->mono;
    if (!surface->dib || dc->bitmap < FIRST_BITMAP_HANDLE || dc->bitmap >= FIRST_BITMAP_HANDLE + WIN16_BITMAP_COUNT)
        return NULL;
    win16_bitmap *bitmap = &process->bitmaps[dc->bitmap - FIRST_BITMAP_HANDLE];
    if (!bitmap->owned_dib) {
        size_t length = blit_bits_offset(surface) + surface->layout.pixel_bytes;
        bitmap->owned_dib = malloc(length);
        if (!bitmap->owned_dib) return NULL;
        memcpy(bitmap->owned_dib, bitmap->dib, length);
        bitmap->dib = bitmap->owned_dib;
    }
    return bitmap->owned_dib;
}

struct win16_text_raster {
    struct win16_blit_surface surface;
    uint8_t *dib;
    uint32_t *canvas;
    int32_t left, top, width, clip[4];
    uint32_t colors[2];
    uint16_t format;
    uint8_t opaque;
};

static void paint_text_line(void *context, const char *text, size_t length, size_t cells, size_t row)
{
    struct win16_text_raster *raster = context;
    int32_t left = raster->left, top = raster->top + (int32_t)(row * WIN16_FONT_HEIGHT);
    if (top >= raster->clip[3] || top + WIN16_FONT_HEIGHT <= raster->clip[1]) return;
    int32_t difference = raster->width - (int32_t)(cells * WIN16_FONT_WIDTH);
    if (raster->format & WIN16_DT_RIGHT) left += difference;
    else if (raster->format & WIN16_DT_CENTER) left += difference / 2;
    size_t column = 0u;
    int underline = 0;
    for (size_t i = 0u; i < length; ++i) {
        uint8_t character = (uint8_t)text[i];
        if (character == '&' && !(raster->format & WIN16_DT_NOPREFIX)) {
            if (i + 1u < length && text[i + 1u] == '&') ++i;
            else { underline = 1; continue; }
        }
        size_t span = text_cell_count((char)character, column, raster->format);
        int32_t x = left + (int32_t)(column * WIN16_FONT_WIDTH);
        if (x >= raster->clip[2]) break;
        int32_t x0 = maximum(x, raster->clip[0]);
        int32_t x1 = minimum(x + (int32_t)(span * WIN16_FONT_WIDTH), raster->clip[2]);
        int32_t y0 = maximum(top, raster->clip[1]);
        int32_t y1 = minimum(top + WIN16_FONT_HEIGHT, raster->clip[3]);
        if (character == '\t' || text_line_break((char)character)) character = ' ';
        for (int32_t pixel_y = y0; pixel_y < y1; ++pixel_y) {
            unsigned glyph_y = (unsigned)(pixel_y - top);
            for (int32_t pixel_x = x0; pixel_x < x1; ++pixel_x) {
                unsigned glyph_x = (unsigned)(pixel_x - x);
                int ink = glyph_x < WIN16_FONT_WIDTH && (xxemul_display_ascii_glyph_pixel(character, glyph_x, glyph_y) ||
                    (underline && glyph_y == WIN16_FONT_HEIGHT - 2u));
                if (ink || raster->opaque)
                    blit_store_sample(&raster->surface, raster->dib, raster->canvas,
                                      pixel_x, pixel_y, raster->colors[ink]);
            }
        }
        column += span;
        underline = 0;
    }
}

static xxemul_status render_draw_text(xxemul_win16 *process, const win16_dc *dc, const char *text, size_t length,
                                       const uint8_t *rect, uint16_t format, const uint8_t *clip, const uint8_t *fill,
                                       uint32_t *value)
{
    if (!length && !fill) return XXEMUL_STATUS_OK;
    struct win16_text_raster raster = {.format = format, .opaque = dc->background_mode == OPAQUE};
    if (!blit_surface(process, dc, &raster.surface)) return XXEMUL_STATUS_OK;
    raster.left = (int16_t)win16_u16(rect);
    raster.top = (int16_t)win16_u16(rect + 2u);
    raster.width = (int16_t)win16_u16(rect + 4u) - raster.left;
    if (format & WIN16_DT_SINGLELINE) {
        int32_t spare = (int16_t)win16_u16(rect + 6u) - raster.top - WIN16_FONT_HEIGHT;
        if (format & WIN16_DT_BOTTOM) raster.top += spare;
        else if (format & WIN16_DT_VCENTER) raster.top += spare / 2;
    }
    raster.clip[2] = raster.surface.width;
    raster.clip[3] = raster.surface.height - raster.surface.origin_y;
    if (clip) {
        raster.clip[0] = maximum(raster.clip[0], (int16_t)win16_u16(clip));
        raster.clip[1] = maximum(raster.clip[1], (int16_t)win16_u16(clip + 2u));
        raster.clip[2] = minimum(raster.clip[2], (int16_t)win16_u16(clip + 4u));
        raster.clip[3] = minimum(raster.clip[3], (int16_t)win16_u16(clip + 6u));
    }
    clip_dc_bounds(dc, 0, 0, &raster.clip[0], &raster.clip[1], &raster.clip[2], &raster.clip[3]);
    size_t columns = raster.width > 0 ? (size_t)raster.width / WIN16_FONT_WIDTH : 0u;
    size_t lines;
    if (raster.clip[0] >= raster.clip[2] || raster.clip[1] >= raster.clip[3]) {
        (void)layout_draw_text(text, length, columns, format, &lines, NULL, NULL);
    } else {
        raster.colors[0] = dc_color_argb(process, dc, dc->background_color);
        raster.colors[1] = dc_color_argb(process, dc, dc->text_color);
        if (raster.surface.dib) {
            raster.dib = writable_blit_bitmap(process, dc, &raster.surface);
            if (!raster.dib) return XXEMUL_STATUS_OK;
            for (unsigned index = 0; index < 2u; ++index)
                raster.colors[index] = blit_color_sample(&raster.surface, raster.colors[index] & UINT32_C(0x00ffffff));
        } else {
            struct win16_window_pixels *canvas = allocate_canvas(process, dc->window,
                (unsigned)raster.surface.width, (unsigned)raster.surface.height);
            if (!canvas) return XXEMUL_STATUS_OK;
            raster.canvas = canvas->pixels;
            raster.colors[0] &= UINT32_C(0x00ffffff);
            raster.colors[1] &= UINT32_C(0x00ffffff);
        }
        if (fill) {
            int32_t x0 = maximum(0, (int16_t)win16_u16(fill));
            int32_t y0 = maximum(0, (int16_t)win16_u16(fill + 2u));
            int32_t x1 = minimum(raster.surface.width, (int16_t)win16_u16(fill + 4u));
            int32_t y1 = minimum(raster.surface.height - raster.surface.origin_y, (int16_t)win16_u16(fill + 6u));
            clip_dc_bounds(dc, 0, 0, &x0, &y0, &x1, &y1);
            for (int32_t y = y0; y < y1; ++y)
                for (int32_t x = x0; x < x1; ++x)
                    blit_store_sample(&raster.surface, raster.dib, raster.canvas, x, y, raster.colors[0]);
        }
        (void)layout_draw_text(text, length, columns, format, &lines, paint_text_line, &raster);
    }
    *value = (uint16_t)(lines * WIN16_FONT_HEIGHT);
    return XXEMUL_STATUS_OK;
}

/* Extents are signed: a negative one mirrors that axis. */
struct win16_stretch {
    int32_t x, y, width, height;
};

static int32_t signed_word(const uint8_t *args);
static uint16_t blit_between(xxemul_win16 *process, const win16_dc *dc, struct win16_stretch to,
                             uint16_t source_handle, struct win16_stretch from, uint32_t rop);

static uint16_t bit_blt(xxemul_win16 *process, const uint8_t *args)
{
    enum { DST_AND_NOT_SRC = 0x00220326, SRCAND = 0x008800c6, SRCCOPY = 0x00cc0020, SRCPAINT = 0x00ee0086 };
    uint32_t rop = win16_u32(args);
    const win16_dc *dst_dc = get_dc_slot(process, win16_u16(args + 18u));
    if (rop != DST_AND_NOT_SRC && rop != SRCAND && rop != SRCCOPY && rop != SRCPAINT) {
        struct win16_stretch to = {signed_word(args + 16u), signed_word(args + 14u), signed_word(args + 12u), signed_word(args + 10u)};
        struct win16_stretch from = {signed_word(args + 6u), signed_word(args + 4u), to.width, to.height};
        return live_dc(process, dst_dc) ? blit_between(process, dst_dc, to, win16_u16(args + 8u), from, rop) : 0u;
    }
    const win16_dc *src_dc = get_dc_slot(process, win16_u16(args + 8u));
    if (!live_dc(process, dst_dc) || !live_dc(process, src_dc)) return 0u;
    struct win16_blit_surface dst = {0}, src = {0};
    if (!blit_surface(process, dst_dc, &dst) || !blit_surface(process, src_dc, &src)) return 0u;

    int32_t dx = (int16_t)win16_u16(args + 16u), dy = (int16_t)win16_u16(args + 14u);
    int32_t sx = (int16_t)win16_u16(args + 6u), sy = (int16_t)win16_u16(args + 4u);
    int32_t left = 0, top = 0, right = (int16_t)win16_u16(args + 12u), bottom = (int16_t)win16_u16(args + 10u);
    if (right < 0 || bottom < 0) return 0u;
    clip_blit_axis(dx, dst.width, &left, &right);
    clip_blit_axis(sx, src.width, &left, &right);
    clip_blit_axis(dy, dst.height - dst.origin_y, &top, &bottom);
    clip_blit_axis(sy, src.height - src.origin_y, &top, &bottom);
    clip_dc_bounds(dst_dc, dx, dy, &left, &top, &right, &bottom);
    if (left >= right || top >= bottom) return 1u;

    uint8_t *dib = NULL;
    uint32_t *canvas = NULL;
    if (dst.dib) {
        dib = writable_blit_bitmap(process, dst_dc, &dst);
        if (!dib) return 0u;
        dst.dib = dib;
    } else {
        struct win16_window_pixels *surface = allocate_canvas(process, dst_dc->window, (unsigned)dst.width, (unsigned)dst.height);
        if (!surface) return 0u;
        canvas = surface->pixels;
        dst.canvas = canvas;
    }
    if (!src.dib) {
        unsigned width, height;
        const uint32_t *pixels = win16_window_pixels(process, src_dc->window, &width, &height);
        if (pixels && width == (unsigned)src.width && height == (unsigned)src.height) src.canvas = pixels;
    }

    int same_pixels = src.dib ? src.dib == dib : src.canvas && src.canvas == canvas;
    int reverse_x = same_pixels && dx > sx;
    int reverse_y = same_pixels && dy + dst.origin_y > sy + src.origin_y;
    int source_indexed = src.layout.depth && src.layout.depth <= 8u;
    int target_indexed = dst.layout.depth && dst.layout.depth <= 8u;
    int source_mono = src.layout.depth == 1u, target_mono = dst.layout.depth == 1u;
    int direct = dst.layout.depth == src.layout.depth && (!source_indexed || dst.layout.colors == src.layout.colors);
    if (direct && source_indexed && !source_mono) {
        for (size_t index = 0; index < dst.layout.colors; ++index) {
            if (blit_palette_rgb(&dst, index) == blit_palette_rgb(&src, index)) continue;
            direct = 0;
            break;
        }
    }
    uint8_t palette_map[256];
    if (!direct && source_indexed && target_indexed && !source_mono && !target_mono) {
        for (size_t index = 0; index < src.layout.colors; ++index)
            palette_map[index] = (uint8_t)blit_color_sample(&dst, blit_palette_rgb(&src, index));
    }
    const uint32_t rgb_mask = UINT32_C(0x00ffffff);
    uint32_t source_background = 0u, target_mono_colors[2] = {0u, 0u};
    if (target_mono && !source_mono) source_background = dc_color_argb(process, src_dc, src_dc->background_color) & rgb_mask;
    if (source_mono && !target_mono) {
        target_mono_colors[0] = blit_color_sample(&dst, dc_color_argb(process, dst_dc, dst_dc->text_color) & rgb_mask);
        target_mono_colors[1] = blit_color_sample(&dst, dc_color_argb(process, dst_dc, dst_dc->background_color) & rgb_mask);
    }
    for (int32_t row = top; row < bottom; ++row) {
        int32_t y = reverse_y ? bottom - 1 - (row - top) : row;
        for (int32_t column = left; column < right; ++column) {
            int32_t x = reverse_x ? right - 1 - (column - left) : column;
            uint32_t sample = blit_sample(&src, sx + x, sy + y);
            if (!direct) {
                if (target_mono) sample = blit_rgb(&src, sample) == source_background;
                else if (source_mono) sample = target_mono_colors[sample];
                else if (target_indexed && source_indexed && sample < src.layout.colors) sample = palette_map[sample];
                else sample = blit_color_sample(&dst, blit_rgb(&src, sample));
            }
            if (rop != SRCCOPY) {
                uint32_t previous = blit_sample(&dst, dx + x, dy + y);
                if (rop == SRCAND) sample &= previous;
                else if (rop == SRCPAINT) sample |= previous;
                else sample = previous & ~sample;
            }
            blit_store_sample(&dst, dib, canvas, dx + x, dy + y, sample);
        }
    }
    return 1u;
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

static uint32_t binary_raster(uint8_t mode, uint32_t pen, uint32_t target);
static uint32_t surface_mask(const struct win16_blit_surface *surface);

static int open_blit_target(xxemul_win16 *process, const win16_dc *dc, struct win16_blit_surface *surface,
                            uint8_t **dib, uint32_t **canvas);

/* A hatch value of zero is a solid brush. Other values encode HS_* plus one. */
static unsigned brush_hatch(const xxemul_win16 *process, uint16_t brush)
{
    unsigned index = brush - WIN16_SOLID_BRUSH_FIRST;
    return index < sizeof(process->brush_hatches) ? process->brush_hatches[index] : 0u;
}

static int hatch_foreground(unsigned hatch, int32_t x, int32_t y)
{
    switch (hatch) {
        case 1u: return !(y & 7);
        case 2u: return !(x & 7);
        case 3u: return !((x - y) & 7); /* HS_FDIAGONAL */
        case 4u: return !((x + y) & 7); /* HS_BDIAGONAL */
        case 5u: return !(x & 7) || !(y & 7);
        case 6u: return !((x + y) & 7) || !((x - y) & 7);
        default: return 1;
    }
}

static uint16_t draw_line(xxemul_win16 *process, win16_dc *dc, int16_t end_x, int16_t end_y)
{
    struct win16_blit_surface target = {0};
    if (!blit_surface(process, dc, &target)) return 0u;
    int32_t pen_width;
    uint32_t pen = pen_argb(process, dc, &pen_width);
    int32_t x = dc->current_x, y = dc->current_y;
    if (pen && (x != end_x || y != end_y)) {
        uint8_t *dib = NULL;
        uint32_t *pixels = NULL;
        uint32_t sample = pen & UINT32_C(0x00ffffff);
        if (target.dib) {
            dib = writable_blit_bitmap(process, dc, &target);
            if (!dib) return 0u;
            target.dib = dib;
            sample = blit_color_sample(&target, sample);
        } else {
            struct win16_window_pixels *canvas = allocate_canvas(process, dc->window, (unsigned)target.width, (unsigned)target.height);
            if (!canvas) return 0u;
            pixels = canvas->pixels;
            target.canvas = pixels;
        }
        int32_t dx = abs(end_x - x), dy = -abs(end_y - y);
        int32_t sx = x < end_x ? 1 : -1, sy = y < end_y ? 1 : -1;
        int32_t error = dx + dy;
        int32_t x0 = 0, y0 = 0, x1 = target.width, y1 = target.height - target.origin_y;
        clip_dc_bounds(dc, 0, 0, &x0, &y0, &x1, &y1);
        /* Each major-axis step owns a single span. This avoids applying XOR
         * multiple times to the same pixel when a wide pen advances one step. */
        int horizontal = dx >= -dy;
        int32_t span = pen_width;
        if (span > 1)
            span = (int32_t)round(pen_width * sqrt((double)dx * dx + (double)dy * dy) / maximum(dx, -dy));
        int32_t width = horizontal ? 1 : span, height = horizontal ? span : 1;
        while (x != end_x || y != end_y) {
            int32_t left = x - width / 2, top = y - height / 2;
            for (int32_t j = maximum(y0, top); j < minimum(y1, top + height) && left < x1 && left + width > x0; ++j)
                for (int32_t i = maximum(x0, left); i < minimum(x1, left + width); ++i)
                    blit_store_sample(&target, dib, pixels, i, j, dc->rop2 == R2_COPYPEN ? sample :
                                      binary_raster(dc->rop2, sample, blit_sample(&target, i, j)) & surface_mask(&target));
            int32_t doubled = 2 * error;
            if (doubled >= dy) { error += dy; x += sx; }
            if (doubled <= dx) { error += dx; y += sy; }
        }
    }
    dc->current_x = end_x;
    dc->current_y = end_y;
    return 1u;
}

/* Fills a rectangle given in DC pixels, or inverts its dotted frame for the focus. */
static xxemul_status fill_dc_rect(xxemul_win16 *process, const win16_dc *dc, const int32_t rect[4],
                                  uint32_t color, unsigned hatch, int focus, uint32_t *value)
{
    struct win16_blit_surface target = {0};
    if (!live_dc(process, dc) || !blit_surface(process, dc, &target) || (focus && target.dib)) return XXEMUL_STATUS_OK;
    int32_t width = target.width, height = target.height, origin_y = target.origin_y;
    int32_t left = rect[0], top = rect[1] + origin_y, right = rect[2], bottom = rect[3] + origin_y;
    int32_t x0 = left > 0 ? left : 0, y0 = top > origin_y ? top : origin_y;
    int32_t x1 = right < width ? right : width, y1 = bottom < height ? bottom : height;
    clip_dc_bounds(dc, 0, -origin_y, &x0, &y0, &x1, &y1);
    *value = 1u;
    if (x0 >= x1 || y0 >= y1 || (!focus && !color)) return XXEMUL_STATUS_OK;
    uint32_t background = dc_color_argb(process, dc, dc->background_color);
    if (target.dib) {
        uint8_t *dib = writable_blit_bitmap(process, dc, &target);
        if (!dib) { *value = 0u; return XXEMUL_STATUS_OK; }
        uint32_t sample = blit_color_sample(&target, color & UINT32_C(0x00ffffff));
        uint32_t blank = blit_color_sample(&target, background & UINT32_C(0x00ffffff));
        for (int32_t y = y0; y < y1; ++y)
            for (int32_t x = x0; x < x1; ++x) {
                int foreground = hatch_foreground(hatch, x, y);
                if (foreground || dc->background_mode == OPAQUE)
                    blit_store_sample(&target, dib, NULL, x, y, foreground ? sample : blank);
            }
        return XXEMUL_STATUS_OK;
    }
    struct win16_window_pixels *surface = allocate_canvas(process, dc->window, (unsigned)width, (unsigned)height);
    if (!surface) { *value = 0u; return XXEMUL_STATUS_OK; }
    for (int32_t y = y0; y < y1; ++y) {
        uint32_t *row = surface->pixels + (size_t)y * surface->width;
        for (int32_t x = x0; x < x1; ++x) {
            if (!clip_contains(dc, x, y - origin_y)) continue;
            if (!focus) {
                if (hatch_foreground(hatch, x, y - origin_y)) row[x] = color;
                else if (dc->background_mode == OPAQUE) row[x] = background;
            }
            else if (!((x + y) & 1) && (x == left || x == right - 1 || y == top || y == bottom - 1)) {
                /* The software canvas uses transparent zero for undrawn pixels. */
                const uint32_t undrawn_focus = UINT32_C(0xfe000000);
                if (!row[x] || row[x] == undrawn_focus) row[x] ^= undrawn_focus;
                else row[x] ^= UINT32_C(0x00ffffff);
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_draw_user_rect(xxemul_win16 *process, uint16_t handle, uint32_t address,
                                  uint16_t brush, int focus, uint32_t *value)
{
    const win16_dc *dc = get_dc_slot(process, handle);
    if (!live_dc(process, dc)) return XXEMUL_STATUS_OK;
    const uint8_t *guest = win16_guest_pointer(process, address, 8u, 0);
    if (!guest) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t color = focus ? 0u : brush_argb(process, dc, brush);
    if (!focus && !color && brush != STOCK_NULL_BRUSH) return XXEMUL_STATUS_OK;
    const int32_t rect[4] = {(int16_t)win16_u16(guest), (int16_t)win16_u16(guest + 2u),
                             (int16_t)win16_u16(guest + 4u), (int16_t)win16_u16(guest + 6u)};
    return fill_dc_rect(process, dc, rect, color, brush_hatch(process, brush), focus, value);
}

static uint32_t surface_mask(const struct win16_blit_surface *surface)
{
    unsigned depth = surface->layout.depth;
    return depth && depth < 24u ? (UINT32_C(1) << depth) - 1u : UINT32_C(0x00ffffff);
}

/* Bit n of the operation code is the result for pattern, source, destination = n. */
static uint32_t ternary_raster(uint8_t code, uint32_t pattern, uint32_t source, uint32_t target)
{
    uint32_t result = 0u;
    for (unsigned term = 0u; term < 8u; ++term) {
        if (!(code & (1u << term))) continue;
        result |= (term & 4u ? pattern : ~pattern) & (term & 2u ? source : ~source) & (term & 1u ? target : ~target);
    }
    return result;
}

/* R2_BLACK..R2_WHITE count from 1. Bit n of (mode - 1) is the result for pen, destination = n. */
static uint32_t binary_raster(uint8_t mode, uint32_t pen, uint32_t target)
{
    uint8_t code = (uint8_t)(mode - 1u);
    uint32_t result = 0u;
    if (code & 1u) result |= ~pen & ~target;
    if (code & 2u) result |= ~pen & target;
    if (code & 4u) result |= pen & ~target;
    if (code & 8u) result |= pen & target;
    return result;
}

/* Prepare a selected bitmap or a window canvas for writing. */
static int open_blit_target(xxemul_win16 *process, const win16_dc *dc, struct win16_blit_surface *surface,
                            uint8_t **dib, uint32_t **canvas)
{
    if (surface->dib) {
        *dib = writable_blit_bitmap(process, dc, surface);
        surface->dib = *dib;
        return *dib != NULL;
    }
    struct win16_window_pixels *pixels = allocate_canvas(process, dc->window, (unsigned)surface->width, (unsigned)surface->height);
    if (!pixels) return 0;
    *canvas = pixels->pixels;
    surface->canvas = pixels->pixels;
    return 1;
}

static int32_t stretch_source(int32_t index, int32_t from, int32_t extent, int32_t target_extent)
{
    int32_t length = abs(extent), count = abs(target_extent);
    int32_t step = (int32_t)((int64_t)index * length / count);
    int mirrored = (extent < 0) != (target_extent < 0);
    int32_t low = extent < 0 ? from + extent : from;
    return mirrored ? low + length - 1 - step : low + step;
}

static uint16_t stretch_pixels(xxemul_win16 *process, const win16_dc *dc, struct win16_stretch to,
                               const struct win16_blit_surface *source, const win16_dc *source_dc,
                               struct win16_stretch from, uint8_t code)
{
    struct win16_blit_surface target = {0};
    uint8_t *dib = NULL;
    uint32_t *canvas = NULL;
    if (!to.width || !to.height || (source && (!from.width || !from.height))) return 1u;
    if (!blit_surface(process, dc, &target) || !open_blit_target(process, dc, &target, &dib, &canvas)) return 0u;
    const struct win16_blit_surface *dst = &target;
    int32_t left = to.width < 0 ? to.x + to.width : to.x, top = to.height < 0 ? to.y + to.height : to.y;
    int32_t x0 = 0, y0 = 0, x1 = abs(to.width), y1 = abs(to.height);
    clip_blit_axis(left, dst->width, &x0, &x1);
    clip_blit_axis(top, dst->height - dst->origin_y, &y0, &y1);
    clip_dc_bounds(dc, left, top, &x0, &y0, &x1, &y1);
    if (x0 >= x1 || y0 >= y1) return 1u;

    const uint32_t mask = surface_mask(dst);
    uint32_t brush = brush_argb(process, dc, dc->brush);
    int uses_pattern = ((code >> 4u) & 15u) != (code & 15u);
    if (uses_pattern && !brush) return 1u;
    uint32_t pattern = blit_color_sample(dst, brush & UINT32_C(0x00ffffff));
    unsigned hatch = uses_pattern ? brush_hatch(process, dc->brush) : 0u;
    uint32_t blank = blit_color_sample(dst, dc_color_argb(process, dc, dc->background_color) & UINT32_C(0x00ffffff));

    uint32_t map[256] = {0};
    int indexed = source && source->layout.depth && source->layout.depth <= 8u;
    int mono_target = dst->layout.depth == 1u;
    uint32_t background = source_dc ? dc_color_argb(process, source_dc, source_dc->background_color) & UINT32_C(0x00ffffff)
                                    : UINT32_C(0x00ffffff);
    if (indexed) {
        for (size_t index = 0; index < source->layout.colors && index < 256u; ++index) {
            uint32_t rgb = blit_palette_rgb(source, index);
            if (source_dc && source->layout.depth == 1u) {
                uint32_t color = index ? dc->background_color : dc->text_color;
                map[index] = mono_target ? (uint32_t)index :
                             blit_color_sample(dst, dc_color_argb(process, dc, color) & UINT32_C(0x00ffffff));
            } else map[index] = mono_target ? rgb == background : blit_color_sample(dst, rgb);
        }
    }

    /* A copy inside one surface reads a snapshot, so overlapping areas stay correct. */
    struct win16_blit_surface snapshot;
    void *copy = NULL;
    if (source && ((source->dib && source->dib == dib) || (source->canvas && source->canvas == canvas))) {
        size_t length = source->dib ? blit_bits_offset(source) + source->layout.pixel_bytes :
                        (size_t)source->width * (size_t)source->height * sizeof(*source->canvas);
        copy = malloc(length);
        if (!copy) return 0u;
        memcpy(copy, source->dib ? (const void *)source->dib : (const void *)source->canvas, length);
        snapshot = *source;
        if (source->dib) snapshot.dib = copy;
        else snapshot.canvas = copy;
        source = &snapshot;
    }
    const int needs_target = ((code >> 1u) & 0x55u) != (code & 0x55u);
    for (int32_t row = y0; row < y1; ++row) {
        int32_t sy = source ? stretch_source(row, from.y, from.height, to.height) : 0;
        if (source && (sy < 0 || sy >= source->height - source->origin_y)) continue;
        for (int32_t column = x0; column < x1; ++column) {
            uint32_t sample = 0u;
            if (source) {
                int32_t sx = stretch_source(column, from.x, from.width, to.width);
                if (sx < 0 || sx >= source->width) continue;
                sample = blit_sample(source, sx, sy);
                if (indexed) sample = map[sample & 255u];
                else {
                    sample = blit_rgb(source, sample);
                    sample = mono_target ? sample == background : blit_color_sample(dst, sample);
                }
            }
            if (code != 0xccu) {
                uint32_t previous = needs_target ? blit_sample(dst, left + column, top + row) : 0u;
                int foreground = hatch_foreground(hatch, left + column, top + row);
                if (!foreground && dc->background_mode == TRANSPARENT) continue;
                sample = ternary_raster(code, foreground ? pattern : blank, sample, previous) & mask;
            }
            blit_store_sample(dst, dib, canvas, left + column, top + row, sample);
        }
    }
    free(copy);
    return 1u;
}

/* BitBlt with any raster operation, and StretchBlt. */
static uint16_t blit_between(xxemul_win16 *process, const win16_dc *dc, struct win16_stretch to,
                             uint16_t source_handle, struct win16_stretch from, uint32_t rop)
{
    uint8_t code = (uint8_t)(rop >> 16u);
    int uses_source = ((code >> 2u) & 0x33u) != (code & 0x33u);
    if (!uses_source) return stretch_pixels(process, dc, to, NULL, NULL, from, code);
    const win16_dc *source_dc = get_dc_slot(process, source_handle);
    struct win16_blit_surface source = {0};
    if (!live_dc(process, source_dc) || !blit_surface(process, source_dc, &source)) return 0u;
    if (!source.dib) {
        unsigned width, height;
        const uint32_t *pixels = win16_window_pixels(process, source_dc->window, &width, &height);
        if (pixels && width == (unsigned)source.width && height == (unsigned)source.height) source.canvas = pixels;
    }
    return stretch_pixels(process, dc, to, &source, source_dc, from, code);
}

static int32_t signed_word(const uint8_t *args)
{
    return (int16_t)win16_u16(args);
}

/* Copy a guest DIB with its colors resolved to RGB. The caller frees the result. */
static uint8_t *copy_guest_dib(const xxemul_win16 *process, const win16_dc *dc, uint32_t info_address,
                               uint32_t bits_address, uint16_t color_use, win16_dib_layout *layout,
                               xxemul_status *status)
{
    size_t header_length = 0u;
    const uint8_t *info = info_address ? guest_bitmap_header(process, info_address, &header_length) : NULL;
    if (!info) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return NULL; }
    if (color_use > 1u || !parse_bitmap_header(info, header_length, layout)) return NULL;
    size_t entry = color_use ? 2u : layout->color_size;
    info = win16_guest_pointer(process, info_address, layout->header_size + layout->colors * entry, 0);
    const uint8_t *bits = win16_huge_pointer(process, bits_address, layout->pixel_bytes, 0);
    if (!info || !bits) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return NULL; }
    unsigned count = 0u;
    const uint32_t *palette = color_use ? palette_entries(process, dc->palette, &count) : NULL;
    size_t prefix = layout->header_size + layout->colors * layout->color_size;
    uint8_t *dib = calloc(1u, prefix + layout->pixel_bytes);
    if (!dib) { *status = XXEMUL_STATUS_OUT_OF_MEMORY; return NULL; }
    memcpy(dib, info, layout->header_size);
    const uint8_t *colors = info + layout->header_size;
    uint8_t *table = dib + layout->header_size;
    if (color_use) {
        for (size_t i = 0; i < layout->colors; ++i) {
            uint16_t index = win16_u16(colors + i * 2u);
            uint32_t color = palette && index < count ? resolve_palette_entry(process, palette[index]) : 0u;
            table[i * layout->color_size] = (uint8_t)(color >> 16u);
            table[i * layout->color_size + 1u] = (uint8_t)(color >> 8u);
            table[i * layout->color_size + 2u] = (uint8_t)color;
        }
    } else memcpy(table, colors, layout->colors * layout->color_size);
    memcpy(dib + prefix, bits, layout->pixel_bytes);
    return dib;
}

static xxemul_status stretch_dibits(xxemul_win16 *process, const win16_dc *dc, const uint8_t *args, uint32_t *value)
{
    xxemul_status status = XXEMUL_STATUS_OK;
    struct win16_blit_surface source = {0};
    uint8_t *dib = copy_guest_dib(process, dc, win16_u32(args + 6u), win16_u32(args + 10u), win16_u16(args + 4u),
                                  &source.layout, &status);
    if (!dib) return status;
    source.dib = dib;
    source.width = source.layout.width;
    source.height = source.layout.height;
    source.top_down = source.layout.header_size == 40u && (int32_t)win16_u32(dib + 8u) < 0;
    struct win16_stretch from = {signed_word(args + 20u), signed_word(args + 18u), signed_word(args + 16u), signed_word(args + 14u)};
    struct win16_stretch to = {signed_word(args + 28u), signed_word(args + 26u), signed_word(args + 24u), signed_word(args + 22u)};
    /* Source rows count from the lower-left corner of a bottom-up DIB. */
    if (!source.top_down) from.y = source.height - from.y - from.height;
    if (stretch_pixels(process, dc, to, &source, NULL, from, (uint8_t)(win16_u32(args) >> 16u)))
        *value = source.layout.height;
    free(dib);
    return XXEMUL_STATUS_OK;
}

/* GetBitmapBits and SetBitmapBits move top-down rows padded to a word. */
static xxemul_status bitmap_bits(xxemul_win16 *process, const uint8_t *args, int setting, uint32_t *value)
{
    uint16_t handle = win16_u16(args + 8u);
    const win16_bitmap *bitmap = get_bitmap(process, handle);
    if (!bitmap || !bitmap->dib || handle == STOCK_MONO_BITMAP) return XXEMUL_STATUS_OK;
    const win16_dc selected = {.window = MEMORY_DC, .bitmap = handle};
    struct win16_blit_surface surface = {0};
    if (!blit_surface(process, &selected, &surface)) return XXEMUL_STATUS_OK;
    size_t row_bytes = ((size_t)surface.width * surface.layout.depth + 15u) / 16u * 2u;
    size_t total = row_bytes * (size_t)surface.height, count = win16_u32(args + 4u);
    if (!count && !setting) { *value = (uint32_t)total; return XXEMUL_STATUS_OK; }
    if (count > total) count = total;
    uint8_t *guest = win16_huge_pointer(process, win16_u32(args), count, !setting);
    if (!guest) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint8_t *dib = NULL;
    if (setting) {
        dib = writable_blit_bitmap(process, &selected, &surface);
        if (!dib) return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    for (size_t done = 0u; done < count; done += row_bytes) {
        size_t length = count - done < row_bytes ? count - done : row_bytes;
        size_t offset = blit_row_offset(&surface, (int32_t)(done / row_bytes));
        if (setting) memcpy(dib + offset, guest + done, length);
        else memcpy(guest + done, surface.dib + offset, length);
    }
    *value = (uint32_t)count;
    return XXEMUL_STATUS_OK;
}

static xxemul_status set_palette_entries(xxemul_win16 *process, const uint8_t *args, int animate, uint32_t *value)
{
    unsigned index = win16_u16(args + 8u) - WIN16_PALETTE_FIRST;
    struct win16_palette *palette = index < WIN16_PALETTE_COUNT ? process->palettes[index] : NULL;
    unsigned first = win16_u16(args + 6u), count = win16_u16(args + 4u);
    if (!palette || first >= palette->count) return XXEMUL_STATUS_OK;
    if (count > palette->count - first) count = palette->count - first;
    const uint8_t *entries = win16_guest_pointer(process, win16_u32(args), count * 4u, 0);
    if (!entries) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t entry = win16_u32(entries + 4u * i);
        if (animate && !(palette->entries[first + i] >> 24u & 1u)) continue; /* Only PC_RESERVED entries animate. */
        palette->entries[first + i] = entry;
        if (animate && first + i < process->display_palette_count)
            process->display_palette[first + i] = resolve_palette_entry(process, entry);
    }
    if (!animate) {
        for (unsigned i = 0; i < WIN16_DC_COUNT; ++i)
            if (process->device_contexts[i].palette == WIN16_PALETTE_FIRST + index) process->device_contexts[i].palette_realized = 0u;
    }
    *value = count;
    return XXEMUL_STATUS_OK;
}

static xxemul_status system_palette_entries(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    unsigned available, first = win16_u16(args + 6u), count = win16_u16(args + 4u);
    const uint32_t *system = display_palette(process, &available);
    if (!win16_u32(args)) { *value = WIN16_PALETTE_ENTRIES; return XXEMUL_STATUS_OK; }
    if (first >= WIN16_PALETTE_ENTRIES) return XXEMUL_STATUS_OK;
    if (count > WIN16_PALETTE_ENTRIES - first) count = WIN16_PALETTE_ENTRIES - first;
    uint8_t *out = win16_guest_pointer(process, win16_u32(args), count * 4u, 1);
    if (!out) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0; i < count; ++i) win16_put32(out + 4u * i, first + i < available ? system[first + i] & 0xffffffu : 0u);
    *value = count;
    return XXEMUL_STATUS_OK;
}

static uint32_t device_capability(uint16_t cap)
{
    enum { RC_BITBLT = 1, RC_BITMAP64 = 8, RC_DI_BITMAP = 0x80, RC_PALETTE = 0x100, RC_DIBTODEV = 0x200,
           RC_STRETCHBLT = 0x800, RC_STRETCHDIB = 0x2000 };
    switch (cap) {
        case 0u: return 0x030au;                   /* DRIVERVERSION */
        case 2u: return 1u;                        /* TECHNOLOGY: DT_RASDISPLAY */
        case 4u: return 169u;                      /* HORZSIZE, mm at 96 dpi */
        case 6u: return 127u;                      /* VERTSIZE */
        case HORZRES: return WIN16_SCREEN_WIDTH;
        case VERTRES: return WIN16_SCREEN_HEIGHT;
        case 12u: return 8u;                       /* BITSPIXEL */
        case 14u: return 1u;                       /* PLANES */
        case 16u: return UINT16_MAX;               /* NUMBRUSHES */
        case 18u: return 100u;                     /* NUMPENS */
        case 24u: return 20u;                      /* NUMCOLORS */
        case 36u: return 1u;                       /* CLIPCAPS: CP_RECTANGLE */
        case 38u: return RC_BITBLT | RC_BITMAP64 | RC_DI_BITMAP | RC_PALETTE | RC_DIBTODEV | RC_STRETCHBLT | RC_STRETCHDIB;
        case 40u: case 42u: return 36u;            /* ASPECTX, ASPECTY */
        case 44u: return 51u;                      /* ASPECTXY */
        case LOGPIXELSX: case LOGPIXELSY: return DEFAULT_LOGICAL_DPI;
        case 104u: return WIN16_PALETTE_ENTRIES;   /* SIZEPALETTE */
        case 106u: return 20u;                     /* NUMRESERVED */
        case 108u: return 18u;                     /* COLORRES */
        default: return 0u;
    }
}

#include "xxemul_win16_shapes.inc"
#include "xxemul_win16_metafile.inc"

xxemul_status win16_gdi_dc_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    *value = 0u;
    if (ordinal == CREATE_META_FILE || ordinal == CLOSE_META_FILE || ordinal == DELETE_META_FILE ||
        ordinal == GET_META_FILE_BITS) {
        *value = metafile_api(process, ordinal, args);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_BITMAP_BITS || ordinal == SET_BITMAP_BITS)
        return bitmap_bits(process, args, ordinal == SET_BITMAP_BITS, value);
    if (ordinal == SET_PALETTE_ENTRIES || ordinal == ANIMATE_PALETTE)
        return set_palette_entries(process, args, ordinal == ANIMATE_PALETTE, value);
    if (ordinal == CREATE_DC) return create_display_dc(process, args, value);
    if (ordinal == CREATE_FONT) return create_font(process, args, value);
    if (ordinal == CREATE_FONT_INDIRECT) {
        const uint8_t *logfont = win16_guest_pointer(process, win16_u32(args), WIN16_LOGFONT_SIZE, 0);
        if (logfont) *value = store_font(process, logfont);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == CREATE_PEN) { *value = create_pen(process, args); return XXEMUL_STATUS_OK; }
    if (ordinal == CREATE_RECT_RGN || ordinal == CREATE_ELLIPTIC_RGN) {
        *value = create_region(process, args, ordinal == CREATE_ELLIPTIC_RGN);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == COMBINE_RGN) {
        *value = combine_regions(get_region(process, win16_u16(args + 6u)), get_region(process, win16_u16(args + 4u)),
                                 get_region(process, win16_u16(args + 2u)), win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == CREATE_BITMAP)
        return create_bitmap(process, (int16_t)win16_u16(args + 10u), (int16_t)win16_u16(args + 8u),
                             win16_u16(args + 6u), win16_u16(args + 4u), win16_u32(args), value);
    if (ordinal == CREATE_COMPATIBLE_BITMAP) {
        const win16_dc *dc = get_dc_slot(process, win16_u16(args + 4u));
        if (!live_dc(process, dc)) return XXEMUL_STATUS_OK;
        const win16_bitmap *bitmap = get_bitmap(process, dc->bitmap);
        /* Display DCs use the 32-bit software canvas. Memory DCs use their selected format. */
        unsigned depth = bitmap ? bitmap->depth : 32u;
        return create_bitmap(process, (int16_t)win16_u16(args + 2u), (int16_t)win16_u16(args), 1u, depth, 0u, value);
    }
    if (ordinal == BIT_BLT) { *value = bit_blt(process, args); return XXEMUL_STATUS_OK; }
    if (ordinal == CREATE_PALETTE) return create_palette(process, win16_u32(args), value);
    if (ordinal == CREATE_DIBITMAP) return create_dibitmap(process, args, value);
    if (ordinal == GET_PALETTE_ENTRIES) return get_palette_entries(process, args, value);
    if (ordinal == CREATE_COMPATIBLE_DC) {
        uint16_t source = win16_u16(args);
        if (!source || live_dc(process, get_dc_slot(process, source))) *value = allocate_dc(process, MEMORY_DC);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == UNREALIZE_OBJECT) {
        uint16_t object = win16_u16(args);
        unsigned count;
        if (palette_entries(process, object, &count)) {
            for (unsigned i = 0; i < WIN16_DC_COUNT; ++i) {
                for (win16_dc *dc = &process->device_contexts[i]; dc; dc = dc->saved ? &dc->saved->state : NULL)
                    if (dc->palette == object) dc->palette_realized = 0u;
            }
            *value = 1u;
        } else {
            /* Brush colors are resolved on every draw, so there is no device cache to discard. */
            win16_dc dc = {.brush = STOCK_WHITE_BRUSH};
            *value = select_object(process, &dc, object) && dc.brush == object;
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_OBJECT) {
        uint16_t object = win16_u16(args + 6u);
        if ((object >= WIN16_STOCK_OBJECT_FIRST + 10u && object <= WIN16_STOCK_OBJECT_FIRST + 14u) ||
            object == WIN16_STOCK_OBJECT_FIRST + 16u) {
            win16_font stock = {0};
            write_system_font(stock.logfont);
            return get_font_object(process, &stock, args, value);
        }
        const win16_font *font = get_font(process, object);
        return font ? get_font_object(process, font, args, value) : get_bitmap_object(process, args, value);
    }
    unsigned handle_offset = 6u;
    if (ordinal == DRAW_RECTANGLE || ordinal == MOVE_TO_EX || ordinal == SET_PIXEL || ordinal == DRAW_ELLIPSE ||
        ordinal == INTERSECT_CLIP_RECT || ordinal == EXCLUDE_CLIP_RECT || ordinal == GET_CHAR_WIDTH) handle_offset = 8u;
    if (ordinal == GET_PIXEL || ordinal == GET_CLIP_BOX) handle_offset = 4u;
    if (ordinal == DRAW_ARC || ordinal == DRAW_PIE) handle_offset = 16u;
    if (ordinal == DRAW_ROUND_RECT || ordinal == ESCAPE) handle_offset = 12u;
    if (ordinal == SET_BK_COLOR || ordinal == SET_TEXT_COLOR || ordinal == LINE_TO || ordinal == MOVE_TO) handle_offset = 4u;
    if (ordinal == SELECT_OBJECT || ordinal == GET_DEVICE_CAPS || ordinal == SET_MAP_MODE ||
        ordinal == RESTORE_DC || ordinal == SELECT_CLIP_RGN || ordinal == SET_BK_MODE) handle_offset = 2u;
    if (ordinal == SELECT_PALETTE || ordinal == USER_SELECT_PALETTE) handle_offset = 4u;
    if (ordinal == SAVE_DC || ordinal == DELETE_DC || ordinal == REALIZE_PALETTE ||
        ordinal == USER_REALIZE_PALETTE || ordinal == UPDATE_COLORS) handle_offset = 0u;
    if (ordinal == GET_TEXT_METRICS || ordinal == GET_NEAREST_COLOR || ordinal == START_DOC) handle_offset = 4u;
    if (ordinal == SET_ROP2 || ordinal == SET_SYSTEM_PALETTE_USE) handle_offset = 2u;
    if (ordinal == GET_SYSTEM_PALETTE_USE || (ordinal > START_DOC && ordinal <= END_PAGE)) handle_offset = 0u;
    if (ordinal == PAT_BLT) handle_offset = 12u;
    if (ordinal == STRETCH_BLT) handle_offset = 22u;
    if (ordinal == GET_SYSTEM_PALETTE_ENTRIES) handle_offset = 8u;
    if (ordinal == STRETCH_DIBITS) handle_offset = 30u;
    if (ordinal == TEXT_OUT) handle_offset = 10u;
    if (ordinal == EXT_TEXT_OUT) handle_offset = 20u;
    if (ordinal >= SET_WINDOW_ORG && ordinal <= SET_VIEWPORT_EXT) handle_offset = 4u;
    if (ordinal == GET_MAP_MODE || (ordinal >= GET_VIEWPORT_EXT && ordinal <= GET_WINDOW_ORG)) handle_offset = 0u;
    win16_dc *dc = get_dc_slot(process, win16_u16(args + handle_offset));
    if (dc && dc->recording) {
        int handled = 0;
        xxemul_status status = record_metafile(process, dc, ordinal, args, handle_offset, value, &handled);
        if (handled || status != XXEMUL_STATUS_OK) return status;
    }
    if (ordinal == SET_BK_COLOR || ordinal == SET_TEXT_COLOR) {
        const uint32_t invalid_color = UINT32_C(0x80000000);
        uint32_t color = win16_u32(args);
        if (!live_dc(process, dc) || (color & invalid_color)) *value = invalid_color;
        else {
            uint32_t *field = ordinal == SET_BK_COLOR ? &dc->background_color : &dc->text_color;
            *value = *field;
            *field = color;
        }
        return XXEMUL_STATUS_OK;
    }
    if (!live_dc(process, dc)) {
        if (ordinal == REALIZE_PALETTE || ordinal == USER_REALIZE_PALETTE || ordinal == GET_NEAREST_COLOR ||
            ordinal == SET_PIXEL || ordinal == GET_PIXEL) *value = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    switch (ordinal) {
        case SET_PIXEL: case GET_PIXEL:
            *value = pixel_color(process, dc, args, ordinal == SET_PIXEL);
            return XXEMUL_STATUS_OK;
        case DRAW_ARC: case DRAW_ELLIPSE: case DRAW_PIE: case DRAW_RECTANGLE: case DRAW_ROUND_RECT:
            *value = draw_shape(process, dc, args, ordinal);
            return XXEMUL_STATUS_OK;
        case DRAW_POLYGON: case DRAW_POLYLINE:
            return draw_polygon(process, dc, args, ordinal == DRAW_POLYGON, value);
        case GET_CLIP_BOX: case INTERSECT_CLIP_RECT: case EXCLUDE_CLIP_RECT:
            return clip_operation(process, dc, args, ordinal, value);
        case GET_CHAR_WIDTH: {
            unsigned first = win16_u16(args + 6u), last = win16_u16(args + 4u);
            if (last < first || last > 255u) return XXEMUL_STATUS_OK;
            uint8_t *widths = win16_guest_pointer(process, win16_u32(args), (last - first + 1u) * 2u, 1);
            if (!widths) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (unsigned i = first; i <= last; ++i) win16_put16(widths + 2u * (i - first), WIN16_FONT_WIDTH);
            *value = 1u;
            return XXEMUL_STATUS_OK;
        }
        case ESCAPE:
            return display_escape(process, args, value);
        case PAT_BLT: {
            struct win16_stretch to = {signed_word(args + 10u), signed_word(args + 8u), signed_word(args + 6u), signed_word(args + 4u)};
            *value = stretch_pixels(process, dc, to, NULL, NULL, to, (uint8_t)(win16_u32(args) >> 16u));
            return XXEMUL_STATUS_OK;
        }
        case STRETCH_BLT: {
            struct win16_stretch to = {signed_word(args + 20u), signed_word(args + 18u), signed_word(args + 16u), signed_word(args + 14u)};
            struct win16_stretch from = {signed_word(args + 10u), signed_word(args + 8u), signed_word(args + 6u), signed_word(args + 4u)};
            *value = blit_between(process, dc, to, win16_u16(args + 12u), from, win16_u32(args));
            return XXEMUL_STATUS_OK;
        }
        case STRETCH_DIBITS: return stretch_dibits(process, dc, args, value);
        case GET_SYSTEM_PALETTE_ENTRIES: return system_palette_entries(process, args, value);
        case SET_SYSTEM_PALETTE_USE: case GET_SYSTEM_PALETTE_USE: {
            uint16_t use = win16_u16(args);
            *value = process->system_palette_use + 1u;
            if (ordinal == SET_SYSTEM_PALETTE_USE && (use == 1u || use == 2u)) process->system_palette_use = (uint8_t)(use - 1u);
            return XXEMUL_STATUS_OK;
        }
        case GET_NEAREST_COLOR: {
            unsigned count;
            const uint32_t *system = display_palette(process, &count);
            uint32_t argb = dc_color_argb(process, dc, win16_u32(args));
            *value = nearest_palette_color(color_argb(argb & UINT32_C(0x00ffffff)) & UINT32_C(0x00ffffff), system, count) & UINT32_C(0x00ffffff);
            return XXEMUL_STATUS_OK;
        }
        case SET_ROP2: {
            uint16_t mode = win16_u16(args);
            *value = dc->rop2;
            if (mode >= 1u && mode <= 16u) dc->rop2 = (uint8_t)mode;
            return XXEMUL_STATUS_OK;
        }
        default: break;
    }
    if (ordinal >= START_DOC && ordinal <= END_PAGE) {
        *value = UINT16_MAX; /* SP_ERROR: a display cannot print. */
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SAVE_DC || ordinal == RESTORE_DC) {
        *value = ordinal == SAVE_DC ? save_dc(dc) : restore_dc(dc, (int16_t)win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SELECT_CLIP_RGN) {
        *value = select_clip_region(process, dc, win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SET_BK_MODE) {
        uint16_t mode = win16_u16(args);
        if (mode == TRANSPARENT || mode == OPAQUE) {
            *value = dc->background_mode;
            dc->background_mode = (uint8_t)mode;
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SET_MAP_MODE) {
        uint16_t mode = win16_u16(args);
        if (mode != MM_TEXT && mode != MM_ANISOTROPIC) return XXEMUL_STATUS_OK;
        *value = dc->map_mode;
        dc->map_mode = (uint8_t)mode;
        if (mode == MM_TEXT) {
            dc->window_extent[0] = dc->window_extent[1] = 1;
            dc->viewport_extent[0] = dc->viewport_extent[1] = 1;
        }
        return XXEMUL_STATUS_OK;
    }
    switch (ordinal) {
        case SET_WINDOW_ORG: *value = set_mapping_pair(dc, dc->window_origin, args, 0); return XXEMUL_STATUS_OK;
        case SET_WINDOW_EXT: *value = set_mapping_pair(dc, dc->window_extent, args, 1); return XXEMUL_STATUS_OK;
        case SET_VIEWPORT_ORG: *value = set_mapping_pair(dc, dc->viewport_origin, args, 0); return XXEMUL_STATUS_OK;
        case SET_VIEWPORT_EXT: *value = set_mapping_pair(dc, dc->viewport_extent, args, 1); return XXEMUL_STATUS_OK;
        case GET_MAP_MODE: *value = dc->map_mode; return XXEMUL_STATUS_OK;
        case GET_WINDOW_ORG: *value = packed_coordinates(dc->window_origin); return XXEMUL_STATUS_OK;
        case GET_WINDOW_EXT: *value = packed_coordinates(dc->window_extent); return XXEMUL_STATUS_OK;
        case GET_VIEWPORT_ORG: *value = packed_coordinates(dc->viewport_origin); return XXEMUL_STATUS_OK;
        case GET_VIEWPORT_EXT: *value = packed_coordinates(dc->viewport_extent); return XXEMUL_STATUS_OK;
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
    if (ordinal == MOVE_TO || ordinal == MOVE_TO_EX) {
        if (ordinal == MOVE_TO_EX) {
            const uint32_t address = win16_u32(args);
            if (address) {
                uint8_t *point = win16_guest_pointer(process, address, 4u, 1);
                if (!point) return XXEMUL_STATUS_ADDRESS_FAULT;
                win16_put16(point, (uint16_t)dc->current_x);
                win16_put16(point + 2u, (uint16_t)dc->current_y);
            }
            args += 4u;
            *value = 1u;
        } else *value = (uint32_t)(uint16_t)dc->current_y << 16u | (uint16_t)dc->current_x;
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
            release_dc_state(dc);
            *value = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_DEVICE_CAPS) {
        *value = device_capability(win16_u16(args));
        return XXEMUL_STATUS_OK;
    }

    if (ordinal == SELECT_OBJECT) {
        *value = select_object(process, dc, win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_TEXT_METRICS) return get_text_metrics(process, win16_u32(args), value);
    if (ordinal == TEXT_OUT) return text_out(process, dc, args, value);
    if (ordinal == EXT_TEXT_OUT) return ext_text_out(process, dc, args, value);

    int16_t count = (int16_t)win16_u16(args);
    if (count < 0) return XXEMUL_STATUS_OK;
    uint32_t address = win16_u32(args + 2u);
    if (ordinal == GET_TEXT_EXTENT) {
        if (count && !win16_guest_pointer(process, address, (size_t)count, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* Text uses the same fixed-size cells as the emulated display. */
        *value = (uint32_t)WIN16_FONT_HEIGHT << 16u | (uint16_t)(WIN16_FONT_WIDTH * count);
    } else if (ordinal == LP_TO_DP || ordinal == DP_TO_LP) return map_guest_points(process, dc, address, count, ordinal == DP_TO_LP, value);
    return XXEMUL_STATUS_OK;
}

enum {
    WING_CREATE_DC = 1001, WING_RECOMMEND_FORMAT, WING_CREATE_BITMAP, WING_GET_DIB_POINTER, WING_GET_COLOR_TABLE,
    WING_SET_COLOR_TABLE, WING_CREATE_HALFTONE_PALETTE, WING_CREATE_HALFTONE_BRUSH, WING_STRETCH_BLT, WING_BIT_BLT
};

/* The pixels stay in guest memory, so the program and GDI draw in the same bitmap. They start a
 * segment of their own. The header and colors end the segment before it. */
static xxemul_status wing_create_bitmap(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    size_t header_length = 0u;
    const uint8_t *info = guest_bitmap_header(process, win16_u32(args + 4u), &header_length);
    win16_dib_layout layout;
    if (!info) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!parse_bitmap_header(info, header_length, &layout)) return XXEMUL_STATUS_OK;
    size_t prefix = layout.header_size + layout.colors * layout.color_size;
    info = win16_guest_pointer(process, win16_u32(args + 4u), prefix, 0);
    uint8_t *result = win16_u32(args) ? win16_guest_pointer(process, win16_u32(args), 4u, 1) : NULL;
    if (!info || (win16_u32(args) && !result)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t block = win16_global_allocate(process, (uint32_t)(WIN16_SEGMENT_SIZE + layout.pixel_bytes));
    if (!block) return XXEMUL_STATUS_OK;
    uint8_t *dib = win16_slot_memory(process, block >> 3u) + WIN16_SEGMENT_SIZE - prefix;
    memcpy(dib, info, prefix);
    uint16_t handle = store_bitmap(process, &layout, dib, dib);
    if (!handle) {
        win16_global_release(process, block);
        return XXEMUL_STATUS_OK;
    }
    process->bitmaps[handle - FIRST_BITMAP_HANDLE].guest_block = block;
    if (result) win16_put32(result, (uint32_t)(block + 8u) << 16u);
    *value = handle;
    return XXEMUL_STATUS_OK;
}

static xxemul_status wing_color_table(xxemul_win16 *process, const uint8_t *args, int setting, uint32_t *value)
{
    const win16_dc *dc = get_dc_slot(process, win16_u16(args + 8u));
    const win16_bitmap *bitmap = dc && dc->window == MEMORY_DC ? get_bitmap(process, dc->bitmap) : NULL;
    win16_dib_layout layout;
    if (!bitmap || !bitmap->owned_dib || !parse_bitmap_header(bitmap->dib, 40u, &layout) || layout.color_size != 4u) return XXEMUL_STATUS_OK;
    unsigned first = win16_u16(args + 6u), count = win16_u16(args + 4u);
    if (first >= layout.colors) return XXEMUL_STATUS_OK;
    if (count > layout.colors - first) count = (unsigned)layout.colors - first;
    uint8_t *guest = win16_guest_pointer(process, win16_u32(args), count * 4u, !setting);
    if (!guest) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint8_t *table = bitmap->owned_dib + layout.header_size + first * 4u;
    if (setting) memcpy(table, guest, count * 4u);
    else memcpy(guest, table, count * 4u);
    *value = count;
    return XXEMUL_STATUS_OK;
}

static uint16_t wing_halftone_palette(xxemul_win16 *process)
{
    static const uint8_t levels[] = {0u, 51u, 102u, 153u, 204u, 255u};
    for (unsigned index = 0; index < WIN16_PALETTE_COUNT; ++index) {
        if (process->palettes[index]) continue;
        struct win16_palette *palette = calloc(1u, sizeof(*palette) + WIN16_PALETTE_ENTRIES * sizeof(palette->entries[0]));
        if (!palette) return 0u;
        palette->count = WIN16_PALETTE_ENTRIES;
        /* The system colors keep both ends. A 6x6x6 cube fills the middle. */
        unsigned available;
        const uint32_t *system = display_palette(process, &available);
        for (unsigned i = 0u; i < WIN16_PALETTE_ENTRIES; ++i) {
            if (i >= 10u && i < 226u) {
                unsigned cube = i - 10u;
                palette->entries[i] = (uint32_t)levels[cube / 36u] | (uint32_t)levels[cube / 6u % 6u] << 8u | (uint32_t)levels[cube % 6u] << 16u;
            } else palette->entries[i] = i < available ? system[i] & UINT32_C(0x00ffffff) : 0u;
        }
        process->palettes[index] = palette;
        return (uint16_t)(WIN16_PALETTE_FIRST + index);
    }
    return 0u;
}

xxemul_status win16_wing_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *large)
{
    *value = 0u;
    switch (ordinal) {
        case WING_CREATE_DC: *value = allocate_dc(process, MEMORY_DC); return XXEMUL_STATUS_OK;
        case WING_RECOMMEND_FORMAT: {
            uint8_t *info = win16_guest_pointer(process, win16_u32(args), 40u, 1);
            if (!info) return XXEMUL_STATUS_ADDRESS_FAULT;
            memset(info, 0, 40u);
            win16_put32(info, 40u);
            win16_put32(info + 4u, 320u);
            win16_put32(info + 8u, 1u); /* bottom-up */
            win16_put16(info + 12u, 1u);
            win16_put16(info + 14u, 8u);
            *value = 1u;
            return XXEMUL_STATUS_OK;
        }
        case WING_CREATE_BITMAP: return wing_create_bitmap(process, args, value);
        case WING_GET_DIB_POINTER: {
            *large = 1;
            const win16_bitmap *bitmap = get_bitmap(process, win16_u16(args + 4u));
            if (!bitmap || !bitmap->guest_block) return XXEMUL_STATUS_OK;
            if (win16_u32(args)) {
                uint8_t *info = win16_guest_pointer(process, win16_u32(args), 40u, 1);
                if (!info) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (win16_u32(bitmap->dib) == 40u) memcpy(info, bitmap->dib, 40u);
            }
            *value = (uint32_t)(bitmap->guest_block + 8u) << 16u;
            return XXEMUL_STATUS_OK;
        }
        case WING_GET_COLOR_TABLE: case WING_SET_COLOR_TABLE:
            return wing_color_table(process, args, ordinal == WING_SET_COLOR_TABLE, value);
        case WING_CREATE_HALFTONE_PALETTE: *value = wing_halftone_palette(process); return XXEMUL_STATUS_OK;
        case WING_STRETCH_BLT: case WING_BIT_BLT: {
            int stretch = ordinal == WING_STRETCH_BLT;
            const uint8_t *to_args = args + (stretch ? 10u : 6u);
            const win16_dc *dc = get_dc_slot(process, win16_u16(to_args + 8u));
            if (!live_dc(process, dc)) return XXEMUL_STATUS_OK;
            struct win16_stretch to = {signed_word(to_args + 6u), signed_word(to_args + 4u), signed_word(to_args + 2u), signed_word(to_args)};
            const uint8_t *from_args = args + (stretch ? 4u : 0u);
            struct win16_stretch from = {signed_word(from_args + 2u), signed_word(from_args), to.width, to.height};
            if (stretch) {
                from.width = signed_word(args + 2u);
                from.height = signed_word(args);
            }
            *value = blit_between(process, dc, to, win16_u16(from_args + 4u), from, UINT32_C(0x00cc0020)); /* SRCCOPY */
            return XXEMUL_STATUS_OK;
        }
        default: return XXEMUL_STATUS_OK; /* A failed halftone brush leaves the caller its solid one. */
    }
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

int win16_window_invalid(xxemul_win16 *process, uint16_t window)
{
    return *find_invalid_window(process, window) != NULL;
}

int win16_receive_paint(xxemul_win16 *process, const win16_message_filter *filter, int remove, uint32_t time,
                        win16_message *message)
{
    for (struct win16_invalid_window *entry = process->invalid_windows; entry; entry = entry->next) {
        *message = (win16_message){.hwnd = entry->handle, .id = WM_PAINT, .time = time,
                                   .x = process->pointer_x, .y = process->pointer_y};
        if (entry->sent || !win16_message_matches(filter, message) || !win16_window_paints(process, entry->handle)) continue;
        if (remove) entry->sent = 1;
        return 1;
    }
    return 0;
}

void win16_repeat_paints(xxemul_win16 *process)
{
    for (struct win16_invalid_window *entry = process->invalid_windows; entry; entry = entry->next) entry->sent = 0;
}

/* Undrawn pixels already show the class background, so only a window with a canvas needs the fill. */
int win16_erase_background(xxemul_win16 *process, uint16_t window, uint16_t dc_handle, uint32_t color)
{
    if (!color) return 0;
    int32_t client[4], bounds[4];
    if (!win16_resource_window_rect(process, window, 0, client) || !win16_resource_window_rect(process, window, 1, bounds)) return 1;
    const win16_dc *dc = get_dc_slot(process, dc_handle);
    if (dc && live_dc(process, dc) && dc->window != window) {
        uint32_t drawn = 0u;
        (void)fill_dc_rect(process, dc, client, color, 0u, 0, &drawn);
        return drawn != 0u;
    }
    struct win16_window_pixels *surface = *window_pixels_link(process, window);
    if (!surface || surface->window != window) return 1;
    const struct win16_invalid_window *entry = dc && dc->painting ? *find_invalid_window(process, window) : NULL;
    const int32_t *rect = entry ? entry->rect : client;
    int32_t caption = bounds[3] - bounds[1] - client[3];
    int32_t x1 = minimum(minimum(rect[2], client[2]), (int32_t)surface->width);
    int32_t y1 = minimum(minimum(rect[3], client[3]) + caption, (int32_t)surface->height);
    for (int32_t y = maximum(rect[1], 0) + caption; y < y1; ++y)
        for (int32_t x = maximum(rect[0], 0); x < x1; ++x)
            if (!dc || clip_contains(dc, x, y - caption)) surface->pixels[(size_t)y * surface->width + (size_t)x] = color;
    return 1;
}

/* Opens the paint DC and lets the window erase itself. The mark is cleared first: a nested paint must not erase again.
 * *callback set: the same API comes back here after the window procedure. */
static xxemul_status open_paint(xxemul_win16 *process, uint16_t window, uint16_t *handle, int *not_erased, int *callback)
{
    uint32_t erased = 0u;
    *handle = 0u;
    *not_erased = 0;
    if (win16_finish_erase(process, &erased, handle)) {
        const win16_dc *dc = get_dc_slot(process, *handle);
        if (!live_dc(process, dc) || dc->window != window) *handle = 0u; /* the window was destroyed */
        *not_erased = !(uint16_t)erased;
        return XXEMUL_STATUS_OK;
    }
    if (!window || !valid_window(process, window)) return XXEMUL_STATUS_OK;
    *handle = allocate_dc(process, window);
    if (!*handle) return XXEMUL_STATUS_OK;
    get_dc_slot(process, *handle)->painting = 1u;
    struct win16_invalid_window *entry = *find_invalid_window(process, window);
    if (!entry || !entry->erase) return XXEMUL_STATUS_OK;
    if (win16_window_has_procedure(process, window)) {
        entry->erase = 0;
        xxemul_status status = win16_send_erase(process, window, *handle, &erased, callback);
        if (status != XXEMUL_STATUS_OK || *callback) return status;
    }
    *not_erased = !(uint16_t)erased;
    return XXEMUL_STATUS_OK;
}

/* DefWindowProc(WM_PAINT) is a BeginPaint and an EndPaint. */
xxemul_status win16_default_paint(xxemul_win16 *process, uint16_t window, int *callback)
{
    uint16_t handle;
    int not_erased;
    xxemul_status status = open_paint(process, window, &handle, &not_erased, callback);
    if (status != XXEMUL_STATUS_OK || *callback) return status;
    if (handle) release_dc_state(get_dc_slot(process, handle)); /* as EndPaint: ReleaseDC refuses a paint DC */
    if (window && valid_window(process, window)) discard_invalid_window(process, window);
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_paint_window(xxemul_win16 *process, uint16_t window, uint32_t address, int begin,
                                 uint32_t *value, int *callback)
{
    *value = 0u;
    uint16_t handle = 0u;
    int not_erased = 0;
    if (begin) {
        xxemul_status status = open_paint(process, window, &handle, &not_erased, callback);
        if (status != XXEMUL_STATUS_OK || *callback || !handle) return status;
    }
    if (!window || !valid_window(process, window)) return XXEMUL_STATUS_OK;
    uint8_t *paint = win16_guest_pointer(process, address, PAINTSTRUCT_SIZE, begin);
    if (!paint) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!begin) {
        win16_dc *dc = get_dc_slot(process, win16_u16(paint));
        if (dc && dc->painting && dc->window == window) release_dc_state(dc);
        return XXEMUL_STATUS_OK;
    }

    memset(paint, 0, PAINTSTRUCT_SIZE);
    win16_put16(paint, handle);
    win16_put16(paint + 2u, not_erased ? 1u : 0u);

    const struct win16_invalid_window *entry = *find_invalid_window(process, window);
    if (entry) {
        for (unsigned index = 0; index < 4u; ++index)
            win16_put16(paint + 4u + 2u * index, (uint16_t)entry->rect[index]);
        discard_invalid_window(process, window);
    }
    *value = handle;
    return XXEMUL_STATUS_OK;
}

static xxemul_status invalidate_bounds(xxemul_win16 *process, uint16_t window, const int32_t rect[4], int erase)
{
    if (rect[0] >= rect[2] || rect[1] >= rect[3]) return XXEMUL_STATUS_OK;

    struct win16_invalid_window **link = find_invalid_window(process, window);
    struct win16_invalid_window *entry = *link;
    if (!entry) {
        entry = malloc(sizeof(*entry));
        if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
        *entry = (struct win16_invalid_window){window, {rect[0], rect[1], rect[2], rect[3]}, erase, 0, NULL};
        *link = entry;
    } else {
        entry->rect[0] = minimum(entry->rect[0], rect[0]);
        entry->rect[1] = minimum(entry->rect[1], rect[1]);
        entry->rect[2] = maximum(entry->rect[2], rect[2]);
        entry->rect[3] = maximum(entry->rect[3], rect[3]);
        entry->erase |= erase;
        entry->sent = 0;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_invalidate_rect(xxemul_win16 *process, uint16_t window, uint32_t rect_address, int erase)
{
    int32_t rect[4] = {0, 0, WIN16_SCREEN_WIDTH, WIN16_SCREEN_HEIGHT};
    if (!window) window = DESKTOP_WINDOW;
    if (window != DESKTOP_WINDOW && !win16_resource_window_rect(process, window, 0, rect)) {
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
    return invalidate_bounds(process, window, rect, erase);
}

xxemul_status win16_validate_rect(xxemul_win16 *process, uint16_t window, uint32_t address)
{
    if (!window) window = DESKTOP_WINDOW;
    if (!valid_window(process, window)) return XXEMUL_STATUS_OK;
    if (!address) {
        discard_invalid_window(process, window);
        return XXEMUL_STATUS_OK;
    }
    const uint8_t *guest = win16_guest_pointer(process, address, 8u, 0);
    if (!guest) return XXEMUL_STATUS_ADDRESS_FAULT;
    struct win16_invalid_window *entry = *find_invalid_window(process, window);
    if (!entry) return XXEMUL_STATUS_OK;
    int32_t *rect = entry->rect;
    int32_t left = maximum(rect[0], (int16_t)win16_u16(guest));
    int32_t top = maximum(rect[1], (int16_t)win16_u16(guest + 2u));
    int32_t right = minimum(rect[2], (int16_t)win16_u16(guest + 4u));
    int32_t bottom = minimum(rect[3], (int16_t)win16_u16(guest + 6u));
    if (left >= right || top >= bottom) return XXEMUL_STATUS_OK;

    /* A window tracks the bounding rectangle of its update region. */
    if (left == rect[0] && right == rect[2]) {
        if (top == rect[1] && bottom == rect[3]) discard_invalid_window(process, window);
        else if (top == rect[1]) rect[1] = bottom;
        else if (bottom == rect[3]) rect[3] = top;
    } else if (top == rect[1] && bottom == rect[3]) {
        if (left == rect[0]) rect[0] = right;
        else if (right == rect[2]) rect[2] = left;
    }
    return XXEMUL_STATUS_OK;
}

int win16_gdi_update_window(xxemul_win16 *process, uint16_t window)
{
    if (!window || !valid_window(process, window)) return 0;
    if (win16_window_has_procedure(process, window)) return 1; /* hidden: it paints once it is shown */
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
        if (dc->window == window) release_dc_state(dc);
    }
}

void win16_gdi_destroy(xxemul_win16 *process)
{
    while (process->invalid_windows) discard_invalid_window(process, process->invalid_windows->handle);
    while (process->window_pixels) discard_window_pixels(process, &process->window_pixels);
    for (unsigned i = 0; i < WIN16_DC_COUNT; ++i) release_dc_state(&process->device_contexts[i]);
    for (unsigned i = 0; i < WIN16_METAFILE_COUNT; ++i) free_metafile(process, process->metafiles[i]);
    for (unsigned i = 0; i < WIN16_REGION_COUNT; ++i) release_spans(process->regions[i].spans);
    for (unsigned i = 0; i < WIN16_PALETTE_COUNT; ++i) free(process->palettes[i]);
    for (unsigned i = 0; i < WIN16_BITMAP_COUNT; ++i)
        if (!process->bitmaps[i].guest_block) free(process->bitmaps[i].owned_dib);
}

#include "xxemul_win16_user_text.inc"
#include "xxemul_win16_user_draw.inc"
