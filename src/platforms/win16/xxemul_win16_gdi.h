/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_GDI_H
#define XXEMUL_INTERNAL_WIN16_GDI_H

#include "xxemul_internal.h"

enum {
    WIN16_DC_COUNT = 32,
    WIN16_METAFILE_COUNT = 32,
    WIN16_BITMAP_COUNT = 256,
    WIN16_SCREEN_WIDTH = 640,
    WIN16_SCREEN_HEIGHT = 480,
    WIN16_FONT_WIDTH = 8,
    WIN16_FONT_HEIGHT = 16,
    WIN16_STOCK_OBJECT_FIRST = 0x0400,
    WIN16_SOLID_BRUSH_FIRST = 0x0500,
    WIN16_PEN_FIRST = 0x0520,
    WIN16_PEN_COUNT = 16,
    WIN16_PALETTE_FIRST = 0x0540,
    WIN16_PALETTE_COUNT = 16,
    WIN16_FONT_FIRST = 0x0560,
    WIN16_FONT_COUNT = 32,
    WIN16_REGION_FIRST = 0x0580,
    WIN16_REGION_COUNT = 32,
    WIN16_GRAY_RETURN_GATE = 0xffe0,
    WIN16_FONT_ENUM_GATE = 0xffe4,
    WIN16_FONT_ENUM_DEPTH = 8,
    WIN16_LOGFONT_SIZE = 50,
    WIN16_PALETTE_ENTRIES = 256
};

typedef struct win16_region {
    int32_t bounds[4];
    uint8_t active;
    struct win16_spans *spans;
} win16_region;

typedef struct win16_dc {
    struct win16_saved_dc *saved;
    uint16_t window, brush, pen, font, bitmap, palette;
    uint16_t save_level;
    int16_t current_x, current_y;
    int16_t window_origin[2], window_extent[2], viewport_origin[2], viewport_extent[2];
    win16_region clip;
    uint8_t *mono;
    struct win16_metafile *recording;
    uint32_t background_color, text_color;
    uint8_t rop2; /* R2_COPYPEN until SetROP2 */
    uint8_t painting, background_palette, palette_realized, whole_window, map_mode, background_mode;
} win16_dc;

typedef struct win16_font_enum_frame {
    uint16_t stack, entry_sp, records_sp, data;
} win16_font_enum_frame;

typedef struct win16_bitmap {
    const uint8_t *dib;
    uint8_t *owned_dib;
    uint16_t guest_block; /* WinG: owned_dib points into this guest allocation */
    uint16_t width, height, depth;
} win16_bitmap;

typedef struct win16_pen {
    uint32_t color;
    uint16_t width;
    uint8_t active, hollow;
} win16_pen;

typedef struct win16_font {
    uint8_t logfont[WIN16_LOGFONT_SIZE];
    uint8_t active;
} win16_font;

uint16_t win16_load_bitmap(xxemul_win16 *process, uint16_t instance, uint32_t name);
uint16_t win16_delete_bitmap(xxemul_win16 *process, uint16_t handle);
uint16_t win16_delete_pen(xxemul_win16 *process, uint16_t handle);
uint16_t win16_delete_palette(xxemul_win16 *process, uint16_t handle);
uint16_t win16_delete_font(xxemul_win16 *process, uint16_t handle);
uint16_t win16_delete_region(xxemul_win16 *process, uint16_t handle);
int win16_gdi_object_selected(const xxemul_win16 *process, uint16_t handle);
uint16_t win16_get_dc(xxemul_win16 *process, uint16_t window);
uint16_t win16_get_window_dc(xxemul_win16 *process, uint16_t window);
uint16_t win16_release_dc(xxemul_win16 *process, uint16_t window, uint16_t handle);
xxemul_status win16_gdi_dc_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value);
xxemul_status win16_enum_font_families(xxemul_win16 *process, const uint8_t *args, uint32_t *value, int *callback);
xxemul_status win16_enum_font_return(xxemul_win16 *process);
xxemul_status win16_draw_text(xxemul_win16 *process, const uint8_t *args, uint32_t *value);
xxemul_status win16_draw_user_rect(xxemul_win16 *process, uint16_t handle, uint32_t address,
                                  uint16_t brush, int focus, uint32_t *value);
struct win16_message;
struct win16_message_filter;
/* The next WM_PAINT for the filter. A window is asked once for each invalidation. */
int win16_receive_paint(xxemul_win16 *process, const struct win16_message_filter *filter, int remove, uint32_t time,
                        struct win16_message *message);
int win16_window_invalid(xxemul_win16 *process, uint16_t window);
/* Offers WM_PAINT again to windows that did not validate. */
void win16_repeat_paints(xxemul_win16 *process);
xxemul_status win16_default_paint(xxemul_win16 *process, uint16_t window, int *callback);
int win16_erase_background(xxemul_win16 *process, uint16_t window, uint16_t dc_handle, uint32_t color);
xxemul_status win16_paint_window(xxemul_win16 *process, uint16_t window, uint32_t address, int begin,
                                 uint32_t *value, int *callback);
xxemul_status win16_invalidate_rect(xxemul_win16 *process, uint16_t window, uint32_t rect_address, int erase);
xxemul_status win16_validate_rect(xxemul_win16 *process, uint16_t window, uint32_t address);
xxemul_status win16_get_update_rect(xxemul_win16 *process, uint16_t window, uint32_t address, uint32_t *value);
uint32_t win16_background_argb(const struct xxemul_win16 *process, uint16_t brush);
const uint32_t *win16_window_pixels(const xxemul_win16 *process, uint16_t window, unsigned *width, unsigned *height);
int win16_gdi_update_window(xxemul_win16 *process, uint16_t window);
void win16_gdi_discard_window(xxemul_win16 *process, uint16_t window);
xxemul_status win16_wing_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *large);
xxemul_status win16_user_draw(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value);
xxemul_status win16_user_text(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *callback);
xxemul_status win16_gray_return(xxemul_win16 *process, const uint8_t *args, uint32_t *value);
void win16_draw_caret(const xxemul_win16 *process, uint32_t *pixels, const int32_t origin[2],
                      int32_t left, int32_t top, int32_t right, int32_t bottom);
void win16_gdi_destroy(xxemul_win16 *process);

#endif
