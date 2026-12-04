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
    STOCK_BLACK_PEN = WIN16_STOCK_OBJECT_FIRST + 7,
    STOCK_SYSTEM_FONT = WIN16_STOCK_OBJECT_FIRST + 13,
    SELECT_OBJECT = 45,
    CREATE_COMPATIBLE_DC = 52,
    CREATE_DC = 53,
    DELETE_DC = 68,
    GET_DEVICE_CAPS = 80,
    GET_OBJECT = 82,
    GET_TEXT_EXTENT = 91,
    GET_TEXT_METRICS = 93,
    LP_TO_DP = 99,
    HORZRES = 8,
    VERTRES = 10,
    CELL_WIDTH = 8,
    CELL_HEIGHT = 16,
    CELL_ASCENT = 12,
    TEXT_METRIC_SIZE = 31
};

struct win16_invalid_window {
    uint16_t handle;
    int32_t rect[4];
    int erase;
    struct win16_invalid_window *next;
};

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
        *dc = (win16_dc){window, STOCK_WHITE_BRUSH, STOCK_BLACK_PEN, STOCK_SYSTEM_FONT, bitmap};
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
    if (!dc || dc->window != window || window == OWNED_DISPLAY_DC || window == MEMORY_DC) return 0u;
    *dc = (win16_dc){0};
    return 1u;
}

static int parse_bitmap(const uint8_t *dib, size_t length, win16_bitmap *bitmap)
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
    if (colors > (length - header) / color_size) return 0;
    size_t available = length - header - (size_t)colors * color_size;
    size_t stride = ((size_t)width * depth + 31u) / 32u * 4u;
    unsigned rows = (unsigned)(height < 0 ? -height : height);
    if (rows > available / stride || ((unsigned)width * depth + 15u) / 16u * 2u > INT16_MAX) return 0;
    *bitmap = (win16_bitmap){dib, (uint16_t)width, (uint16_t)rows, depth};
    return 1;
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
    win16_bitmap bitmap;
    if (status != XXEMUL_STATUS_OK || !parse_bitmap(dib, length, &bitmap)) return 0u;
    /* Each call creates its own GDI object while the task owns the immutable resource bytes. */
    for (unsigned index = 0; index < WIN16_BITMAP_COUNT; ++index) {
        if (process->bitmaps[index].dib) continue;
        process->bitmaps[index] = bitmap;
        return (uint16_t)(FIRST_BITMAP_HANDLE + index);
    }
    return 0u;
}

static const win16_bitmap *get_bitmap(const xxemul_win16 *process, uint16_t handle)
{
    static const win16_bitmap stock = {NULL, 1u, 1u, 1u};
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
    process->bitmaps[handle - FIRST_BITMAP_HANDLE] = (win16_bitmap){0};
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
    win16_put16(metrics, CELL_HEIGHT);
    win16_put16(metrics + 2u, CELL_ASCENT);
    win16_put16(metrics + 4u, CELL_HEIGHT - CELL_ASCENT);
    win16_put16(metrics + 10u, CELL_WIDTH);
    win16_put16(metrics + 12u, CELL_WIDTH);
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

xxemul_status win16_gdi_dc_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    *value = 0u;
    if (ordinal == CREATE_DC) return create_display_dc(process, args, value);
    if (ordinal == CREATE_COMPATIBLE_DC) {
        uint16_t source = win16_u16(args);
        if (!source || live_dc(process, get_dc_slot(process, source))) *value = allocate_dc(process, MEMORY_DC);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_OBJECT) return get_bitmap_object(process, args, value);
    unsigned handle_offset = 6u;
    if (ordinal == SELECT_OBJECT || ordinal == GET_DEVICE_CAPS) handle_offset = 2u;
    if (ordinal == DELETE_DC) handle_offset = 0u;
    if (ordinal == GET_TEXT_METRICS) handle_offset = 4u;
    win16_dc *dc = get_dc_slot(process, win16_u16(args + handle_offset));
    if (!live_dc(process, dc)) return XXEMUL_STATUS_OK;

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
        *value = (uint32_t)CELL_HEIGHT << 16u | (uint16_t)(CELL_WIDTH * count);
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
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (dc->window == window) *dc = (win16_dc){0};
    }
}

void win16_gdi_destroy(xxemul_win16 *process)
{
    while (process->invalid_windows) discard_invalid_window(process, process->invalid_windows->handle);
}
