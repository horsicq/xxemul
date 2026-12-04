/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_gdi.h"
#include "xxemul_win16_dialogs.h"
#include <stdlib.h>
#include <string.h>

enum {
    FIRST_DC_HANDLE = 0x0700,
    DESKTOP_WINDOW = 0x0101,
    OWNED_DISPLAY_DC = UINT16_MAX,
    STOCK_WHITE_BRUSH = WIN16_STOCK_OBJECT_FIRST,
    STOCK_BLACK_PEN = WIN16_STOCK_OBJECT_FIRST + 7,
    STOCK_SYSTEM_FONT = WIN16_STOCK_OBJECT_FIRST + 13,
    SELECT_OBJECT = 45,
    CREATE_DC = 53,
    DELETE_DC = 68,
    GET_DEVICE_CAPS = 80,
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
    return dc && dc->font && (dc->window == OWNED_DISPLAY_DC || valid_window(process, dc->window));
}

static uint16_t allocate_dc(xxemul_win16 *process, uint16_t window)
{
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (live_dc(process, dc)) continue;
        *dc = (win16_dc){window, STOCK_WHITE_BRUSH, STOCK_BLACK_PEN, STOCK_SYSTEM_FONT};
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
    if (!dc || dc->window != window || window == OWNED_DISPLAY_DC) return 0u;
    *dc = (win16_dc){0};
    return 1u;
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
    unsigned handle_offset = 6u;
    if (ordinal == SELECT_OBJECT || ordinal == GET_DEVICE_CAPS) handle_offset = 2u;
    if (ordinal == DELETE_DC) handle_offset = 0u;
    if (ordinal == GET_TEXT_METRICS) handle_offset = 4u;
    win16_dc *dc = get_dc_slot(process, win16_u16(args + handle_offset));
    if (!live_dc(process, dc)) return XXEMUL_STATUS_OK;

    if (ordinal == DELETE_DC) {
        if (dc->window == OWNED_DISPLAY_DC) { *dc = (win16_dc){0}; *value = 1u; }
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
