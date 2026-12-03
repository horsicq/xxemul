/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_gdi.h"
#include "xxemul_win16_dialogs.h"
#include <stdlib.h>

enum {
    FIRST_DC_HANDLE = 0x0700,
    DESKTOP_WINDOW = 0x0101,
    STOCK_WHITE_BRUSH = WIN16_STOCK_OBJECT_FIRST,
    STOCK_BLACK_PEN = WIN16_STOCK_OBJECT_FIRST + 7,
    STOCK_SYSTEM_FONT = WIN16_STOCK_OBJECT_FIRST + 13,
    SELECT_OBJECT = 45,
    GET_TEXT_EXTENT = 91,
    LP_TO_DP = 99,
    CELL_WIDTH = 8,
    CELL_HEIGHT = 16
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

uint16_t win16_get_dc(xxemul_win16 *process, uint16_t window)
{
    if (!valid_window(process, window)) return 0u;
    for (unsigned index = 0; index < WIN16_DC_COUNT; ++index) {
        win16_dc *dc = &process->device_contexts[index];
        if (dc->font && valid_window(process, dc->window)) continue;
        *dc = (win16_dc){window, STOCK_WHITE_BRUSH, STOCK_BLACK_PEN, STOCK_SYSTEM_FONT};
        return (uint16_t)(FIRST_DC_HANDLE + index);
    }
    return 0u;
}

uint16_t win16_release_dc(xxemul_win16 *process, uint16_t window, uint16_t handle)
{
    win16_dc *dc = get_dc_slot(process, handle);
    if (!dc || dc->window != window) return 0u;
    *dc = (win16_dc){0};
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
    }
    if (!selection) return 0u;
    uint16_t previous = *selection;
    *selection = object;
    return previous;
}

xxemul_status win16_gdi_dc_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    unsigned handle_offset = ordinal == SELECT_OBJECT ? 2u : 6u;
    win16_dc *dc = get_dc_slot(process, win16_u16(args + handle_offset));
    *value = 0u;
    if (!dc || !valid_window(process, dc->window)) return XXEMUL_STATUS_OK;

    if (ordinal == SELECT_OBJECT) {
        *value = select_object(process, dc, win16_u16(args));
        return XXEMUL_STATUS_OK;
    }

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
    int32_t rect[4] = {0, 0, 640, 480};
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
