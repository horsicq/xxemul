/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_GDI_H
#define XXEMUL_INTERNAL_WIN16_GDI_H

#include "xxemul_internal.h"

enum {
    WIN16_DC_COUNT = 32,
    WIN16_SCREEN_WIDTH = 640,
    WIN16_SCREEN_HEIGHT = 480,
    WIN16_STOCK_OBJECT_FIRST = 0x0400,
    WIN16_SOLID_BRUSH_FIRST = 0x0500
};

typedef struct win16_dc {
    uint16_t window, brush, pen, font;
} win16_dc;

uint16_t win16_get_dc(xxemul_win16 *process, uint16_t window);
uint16_t win16_release_dc(xxemul_win16 *process, uint16_t window, uint16_t handle);
xxemul_status win16_gdi_dc_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value);
xxemul_status win16_invalidate_rect(xxemul_win16 *process, uint16_t window, uint32_t rect_address, int erase);
int win16_gdi_update_window(xxemul_win16 *process, uint16_t window);
void win16_gdi_discard_window(xxemul_win16 *process, uint16_t window);
void win16_gdi_destroy(xxemul_win16 *process);

#endif
