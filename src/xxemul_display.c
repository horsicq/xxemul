/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include "xxemul_vga_repeat.h"
#include "xxemul_state.h"
#include "xxemul_devices_internal.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define XXEMUL_GRAPHICS_BASE 0xa0000u
#define XXEMUL_TEXT_COLUMNS 80u
#define XXEMUL_TEXT_ROWS 25u
#define XXEMUL_TEXT_CELL_HEIGHT 19u
#define XXEMUL_VGA_PLANAR_MODE 0x12u
#define XXEMUL_VGA_256_MODE 0x13u
#define XXEMUL_VGA_PLANE_SIZE 0x10000u
#define XXEMUL_VGA_CHAIN4 0x08u

struct xxemul_vga_planar {
    uint8_t planes[4][XXEMUL_VGA_PLANE_SIZE];
    uint8_t latch[4];
    uint8_t sequencer[5];
    uint8_t graphics[9];
    uint8_t crtc[0x19];
    uint8_t sequencer_index;
    uint8_t graphics_index;
    uint8_t crtc_index;
    uint8_t miscellaneous;
    /* Text-mode character generator. As on the card, the glyphs of the eight
     * font blocks are in plane 2 (block * 2000h + character * 32 + row). A set
     * bit in font_loaded marks a glyph the program loaded; the other glyphs
     * come from the built-in font. */
    uint8_t font_loaded[8][32];
    uint8_t font_height;
    uint8_t font_any;
};

/* Byte size of the planar video memory object, for the machine save-state. */
size_t xxemul_vga_planar_state_size(void)
{
    return sizeof(struct xxemul_vga_planar);
}

typedef struct xxemul_vga_scanout {
    unsigned width, height;
    unsigned stride, start, split_row;
    unsigned pan, hud_pan, byte_pan;
} xxemul_vga_scanout;

static const uint32_t xxemul_vga_colors[16] = {0xff000000u, 0xff0000aau, 0xff00aa00u, 0xff00aaaau, 0xffaa0000u, 0xffaa00aau, 0xffaa5500u, 0xffaaaaaau,
                                               0xff555555u, 0xff5555ffu, 0xff55ff55u, 0xff55ffffu, 0xffff5555u, 0xffff55ffu, 0xffffff55u, 0xffffffffu};

/* Five-column raster glyphs of the ASCII characters. */
static const uint8_t xxemul_font[95][7] = {
    ['!' - 32] = {4, 4, 4, 4, 4, 0, 4},        ['"' - 32] = {10, 10, 10, 0, 0, 0, 0},     ['#' - 32] = {10, 31, 10, 10, 31, 10, 0},
    ['$' - 32] = {4, 15, 20, 14, 5, 30, 4},    ['%' - 32] = {17, 2, 4, 8, 17, 0, 0},      ['&' - 32] = {12, 18, 20, 8, 21, 18, 13},
    ['\'' - 32] = {4, 4, 8, 0, 0, 0, 0},       ['(' - 32] = {2, 4, 8, 8, 8, 4, 2},        [')' - 32] = {8, 4, 2, 2, 2, 4, 8},
    ['*' - 32] = {0, 10, 4, 31, 4, 10, 0},     ['+' - 32] = {0, 4, 4, 31, 4, 4, 0},       [',' - 32] = {0, 0, 0, 0, 4, 4, 8},
    ['-' - 32] = {0, 0, 0, 31, 0, 0, 0},       ['.' - 32] = {0, 0, 0, 0, 0, 12, 12},      ['/' - 32] = {1, 2, 2, 4, 8, 8, 16},
    ['0' - 32] = {14, 17, 19, 21, 25, 17, 14}, ['1' - 32] = {4, 12, 4, 4, 4, 4, 14},      ['2' - 32] = {14, 17, 1, 2, 4, 8, 31},
    ['3' - 32] = {30, 1, 1, 14, 1, 1, 30},     ['4' - 32] = {2, 6, 10, 18, 31, 2, 2},     ['5' - 32] = {31, 16, 16, 30, 1, 1, 30},
    ['6' - 32] = {14, 16, 16, 30, 17, 17, 14}, ['7' - 32] = {31, 1, 2, 4, 8, 8, 8},       ['8' - 32] = {14, 17, 17, 14, 17, 17, 14},
    ['9' - 32] = {14, 17, 17, 15, 1, 1, 14},   [':' - 32] = {0, 4, 4, 0, 4, 4, 0},        [';' - 32] = {0, 4, 4, 0, 4, 4, 8},
    ['<' - 32] = {2, 4, 8, 16, 8, 4, 2},       ['=' - 32] = {0, 0, 31, 0, 31, 0, 0},      ['>' - 32] = {8, 4, 2, 1, 2, 4, 8},
    ['?' - 32] = {14, 17, 1, 2, 4, 0, 4},      ['@' - 32] = {14, 17, 23, 21, 23, 16, 14}, ['A' - 32] = {14, 17, 17, 31, 17, 17, 17},
    ['B' - 32] = {30, 17, 17, 30, 17, 17, 30}, ['C' - 32] = {14, 17, 16, 16, 16, 17, 14}, ['D' - 32] = {28, 18, 17, 17, 17, 18, 28},
    ['E' - 32] = {31, 16, 16, 30, 16, 16, 31}, ['F' - 32] = {31, 16, 16, 30, 16, 16, 16}, ['G' - 32] = {14, 17, 16, 23, 17, 17, 15},
    ['H' - 32] = {17, 17, 17, 31, 17, 17, 17}, ['I' - 32] = {14, 4, 4, 4, 4, 4, 14},      ['J' - 32] = {7, 2, 2, 2, 18, 18, 12},
    ['K' - 32] = {17, 18, 20, 24, 20, 18, 17}, ['L' - 32] = {16, 16, 16, 16, 16, 16, 31}, ['M' - 32] = {17, 27, 21, 21, 17, 17, 17},
    ['N' - 32] = {17, 25, 21, 19, 17, 17, 17}, ['O' - 32] = {14, 17, 17, 17, 17, 17, 14}, ['P' - 32] = {30, 17, 17, 30, 16, 16, 16},
    ['Q' - 32] = {14, 17, 17, 17, 21, 18, 13}, ['R' - 32] = {30, 17, 17, 30, 20, 18, 17}, ['S' - 32] = {15, 16, 16, 14, 1, 1, 30},
    ['T' - 32] = {31, 4, 4, 4, 4, 4, 4},       ['U' - 32] = {17, 17, 17, 17, 17, 17, 14}, ['V' - 32] = {17, 17, 17, 17, 17, 10, 4},
    ['W' - 32] = {17, 17, 17, 21, 21, 21, 10}, ['X' - 32] = {17, 17, 10, 4, 10, 17, 17},  ['Y' - 32] = {17, 17, 10, 4, 4, 4, 4},
    ['Z' - 32] = {31, 1, 2, 4, 8, 16, 31},     ['[' - 32] = {14, 8, 8, 8, 8, 8, 14},      ['\\' - 32] = {16, 8, 8, 4, 2, 2, 1},
    [']' - 32] = {14, 2, 2, 2, 2, 2, 14},      ['^' - 32] = {4, 10, 17, 0, 0, 0, 0},      ['_' - 32] = {0, 0, 0, 0, 0, 0, 31},
    ['`' - 32] = {8, 4, 0, 0, 0, 0, 0},        ['a' - 32] = {0, 0, 14, 1, 15, 17, 15},    ['b' - 32] = {16, 16, 22, 25, 17, 17, 30},
    ['c' - 32] = {0, 0, 14, 17, 16, 17, 14},   ['d' - 32] = {1, 1, 13, 19, 17, 17, 15},   ['e' - 32] = {0, 0, 14, 17, 31, 16, 14},
    ['f' - 32] = {6, 9, 8, 28, 8, 8, 8},       ['g' - 32] = {0, 15, 17, 17, 15, 1, 14},   ['h' - 32] = {16, 16, 22, 25, 17, 17, 17},
    ['i' - 32] = {4, 0, 12, 4, 4, 4, 14},      ['j' - 32] = {2, 0, 6, 2, 2, 18, 12},      ['k' - 32] = {16, 16, 18, 20, 24, 20, 18},
    ['l' - 32] = {12, 4, 4, 4, 4, 4, 14},      ['m' - 32] = {0, 0, 26, 21, 21, 21, 21},   ['n' - 32] = {0, 0, 22, 25, 17, 17, 17},
    ['o' - 32] = {0, 0, 14, 17, 17, 17, 14},   ['p' - 32] = {0, 0, 30, 17, 30, 16, 16},   ['q' - 32] = {0, 0, 15, 17, 15, 1, 1},
    ['r' - 32] = {0, 0, 22, 25, 16, 16, 16},   ['s' - 32] = {0, 0, 15, 16, 14, 1, 30},    ['t' - 32] = {8, 8, 28, 8, 8, 9, 6},
    ['u' - 32] = {0, 0, 17, 17, 17, 19, 13},   ['v' - 32] = {0, 0, 17, 17, 17, 10, 4},    ['w' - 32] = {0, 0, 17, 17, 21, 21, 10},
    ['x' - 32] = {0, 0, 17, 10, 4, 10, 17},    ['y' - 32] = {0, 0, 17, 17, 15, 1, 14},    ['z' - 32] = {0, 0, 31, 2, 4, 8, 31},
    ['{' - 32] = {3, 4, 4, 8, 4, 4, 3},        ['|' - 32] = {4, 4, 4, 4, 4, 4, 4},        ['}' - 32] = {24, 4, 4, 2, 4, 4, 24},
    ['~' - 32] = {0, 0, 9, 22, 0, 0, 0}};

static uint32_t xxemul_graphics_color(uint8_t index)
{
    uint8_t red;
    uint8_t green;
    uint8_t blue;
    uint8_t cube;

    if (index < 16u) {
        return xxemul_vga_colors[index];
    }
    if (index < 232u) {
        cube = (uint8_t)(index - 16u);
        red = (uint8_t)((cube / 36u) * 51u);
        green = (uint8_t)(((cube / 6u) % 6u) * 51u);
        blue = (uint8_t)((cube % 6u) * 51u);
    } else {
        red = green = blue = (uint8_t)((index - 232u) * 10u + 8u);
    }
    return 0xff000000u | ((uint32_t)red << 16) | ((uint32_t)green << 8) | blue;
}

/* DAC registers 0-63 as the video BIOS loads them for a 16-color mode. The
 * attribute controller's palette registers hold 6-bit values that index these.
 * 350/480-line modes get the 64 EGA colors (bits rgbRGB: 2/3 and 1/3 weights);
 * the 200-line modes get the CGA set, where bit 4 is the intensity signal. */
static uint32_t ega_dac_color(uint8_t mode, unsigned index)
{
    if (mode == 0x0du || mode == 0x0eu) return xxemul_vga_colors[(index & 7u) | ((index & 0x10u) >> 1u)];
    return xxemul_dac_rgb6((uint8_t)(((index >> 2u) & 1u) * 0x2au + ((index >> 5u) & 1u) * 0x15u),
                           (uint8_t)(((index >> 1u) & 1u) * 0x2au + ((index >> 4u) & 1u) * 0x15u),
                           (uint8_t)((index & 1u) * 0x2au + ((index >> 3u) & 1u) * 0x15u));
}

static xxemul_vga_planar *ensure_vga_registers(xxemul *emulator);

static xxemul_vga_dac *vga_dac(xxemul *emulator)
{
    xxemul_vga_dac *dac = &emulator->vga_dac;
    if (!dac->initialized) {
        const uint8_t mode = emulator->video_mode;
        *dac = (xxemul_vga_dac){.initialized = 1, .mask = 0xffu};
        for (unsigned i = 0; i < 256u; ++i) dac->colors[i] = xxemul_graphics_color((uint8_t)i);
        if (xxemul_video_is_planar16(mode) || xxemul_video_is_text(mode)) {
            for (unsigned i = 0; i < 64u; ++i) dac->colors[i] = ega_dac_color(mode, i);
        }
    }
    return dac;
}

/* BIOS defaults of the attribute controller for a mode: the 16 palette
 * registers, mode control, color plane enable and color select. */
static void attribute_defaults(xxemul_vga_attribute *attribute, uint8_t mode)
{
    *attribute = (xxemul_vga_attribute){.address = 0x20u};
    for (unsigned i = 0; i < 16u; ++i) {
        uint8_t value = (uint8_t)i;
        if (mode == 0x0du || mode == 0x0eu) value = (uint8_t)(i < 8u ? i : i + 8u);
        else if (mode != XXEMUL_VGA_256_MODE) value = (uint8_t)(i == 6u ? 0x14u : i < 8u ? i : i + 0x30u);
        attribute->registers[i] = value;
    }
    attribute->registers[0x10] = mode == XXEMUL_VGA_256_MODE ? 0x41u : xxemul_video_is_text(mode) ? 0x0cu : 0x01u;
    attribute->registers[0x12] = 0x0fu;
}

void xxemul_vga_reset_attribute(xxemul *emulator)
{
    attribute_defaults(&emulator->vga_attribute, emulator->video_mode);
}

/* INT 10h AH=11h text font load. glyphs = NULL selects the built-in font again. */
void xxemul_vga_load_text_font(xxemul *emulator, unsigned block, unsigned first, unsigned count, unsigned height, const uint8_t *glyphs)
{
    xxemul_vga_planar *vga = ensure_vga_registers(emulator);
    if (!vga || block >= 8u || !height || height > 32u) return;
    for (unsigned i = 0; i < count && first + i < 256u; ++i) {
        const unsigned character = first + i;
        uint8_t *slot = &vga->planes[2][block * 0x2000u + character * 32u];
        if (glyphs) {
            xx_mem_zero(slot, 32u);
            memcpy(slot, glyphs + (size_t)i * height, height);
            vga->font_loaded[block][character >> 3u] |= (uint8_t)(1u << (character & 7u));
            vga->font_any = 1u;
            vga->font_height = (uint8_t)height;
        } else {
            vga->font_loaded[block][character >> 3u] &= (uint8_t)~(1u << (character & 7u));
        }
    }
}

/* DAC register that a 4-bit pel of a 16-color mode selects: through the
 * palette register, then the color select register supplies the high bits. */
static uint8_t attribute_dac_index(const xxemul *emulator, uint8_t pel)
{
    const uint8_t *registers = emulator->vga_attribute.registers;
    unsigned index = registers[pel & registers[0x12] & 0x0fu] & 0x3fu;
    if (registers[0x10] & 0x80u) index = (index & 0x0fu) | ((registers[0x14] & 3u) << 4u);
    return (uint8_t)(index | ((registers[0x14] & 0x0cu) << 4u));
}

/* Public accessor so the BIOS INT 10h palette functions can reach the lazily
 * initialized DAC without duplicating its default-palette setup. */
xxemul_vga_dac *xxemul_vga_dac_state(xxemul *emulator)
{
    return vga_dac(emulator);
}

/* Expand three 6-bit VGA palette components to a 0xAARRGGBB color, matching the
 * 3C9h DAC port write (component << 2 | component >> 4). */
uint32_t xxemul_dac_rgb6(uint8_t red, uint8_t green, uint8_t blue)
{
    unsigned r = red & 0x3fu, g = green & 0x3fu, b = blue & 0x3fu;
    r = (r << 2u) | (r >> 4u);
    g = (g << 2u) | (g >> 4u);
    b = (b << 2u) | (b >> 4u);
    return 0xff000000u | (r << 16u) | (g << 8u) | b;
}

static uint32_t palette_color(xxemul *emulator, uint8_t index)
{
    const xxemul_vga_dac *dac = vga_dac(emulator);
    return dac->colors[index & dac->mask];
}

/* Color of a 4-bit pel in the 16-color planar modes. */
static uint32_t planar16_color(xxemul *emulator, uint8_t pel)
{
    return palette_color(emulator, attribute_dac_index(emulator, pel));
}

static int text_pixel(uint8_t character, unsigned x, unsigned y);

/* Scanout geometry of the 16-color planar modes; one plane row is width/8 bytes. */
static void planar16_geometry(uint8_t mode, unsigned *width, unsigned *height)
{
    switch (mode) {
        case 0x0du: *width = 320u; *height = 200u; break;
        case 0x0eu: *width = 640u; *height = 200u; break;
        case 0x10u: *width = 640u; *height = 350u; break;
        default: *width = XXEMUL_DISPLAY_WIDTH; *height = XXEMUL_DISPLAY_HEIGHT; break;
    }
}

/* BIOS character cell height in a graphics mode: 8, 14 or 16 scan lines. */
static unsigned graphics_cell_height(uint8_t mode)
{
    return mode == 0x12u ? 16u : mode == 0x10u ? 14u : 8u;
}

/* Text layout columns. Mode 13h keeps its 80-column cursor bookkeeping. */
static unsigned text_columns(uint8_t mode)
{
    return mode == 0x13u ? XXEMUL_TEXT_COLUMNS : xxemul_video_text_columns(mode);
}

/* Displayed plane byte for a pel: the CRTC start address selects the visible page. */
static size_t planar16_scanout_offset(const xxemul_vga_planar *vga, unsigned width, unsigned x, unsigned y)
{
    const unsigned start = ((unsigned)vga->crtc[0x0c] << 8u) | vga->crtc[0x0d];
    return (start + y * (width / 8u) + x / 8u) & (XXEMUL_VGA_PLANE_SIZE - 1u);
}

static int unchained_256(const xxemul *emulator)
{
    return emulator->video_mode == XXEMUL_VGA_256_MODE && emulator->vga_planar &&
           !(emulator->vga_planar->sequencer[4] & XXEMUL_VGA_CHAIN4);
}

static void synchronize_vram(xxemul *emulator, int to_planes)
{
    uint8_t *linear = emulator->region_data + XXEMUL_GRAPHICS_BASE;
    for (unsigned index = 0; index < XXEMUL_VGA_PLANE_SIZE; ++index) {
        uint8_t *plane_byte = &emulator->vga_planar->planes[index & 3u][index >> 2u];
        if (to_planes) *plane_byte = linear[index];
        else linear[index] = *plane_byte;
    }
}

static xxemul_vga_scanout scanout_256(const xxemul *emulator)
{
    const xxemul_vga_planar *vga = emulator->vga_planar;
    const uint8_t *attribute = emulator->vga_attribute.registers;
    const uint8_t *crtc = vga->crtc;
    const unsigned vertical_end = crtc[0x12] | ((crtc[0x07] & 0x02u) << 7u) | ((crtc[0x07] & 0x40u) << 3u);
    const unsigned line_compare = crtc[0x18] | ((crtc[0x07] & 0x10u) << 4u) | ((crtc[0x09] & 0x40u) << 3u);
    const unsigned scanline_repeat = ((crtc[0x09] & 0x1fu) + 1u) * ((crtc[0x09] & 0x80u) ? 2u : 1u);
    const unsigned address_unit = (crtc[0x14] & 0x40u) ? 4u : (crtc[0x17] & 0x40u) ? 1u : 2u;
    const unsigned pan = (attribute[0x13] & 0x07u) >> 1u;

    /* Each character-clock group shifts four indexed pels. Display enable
     * limits visible width independently of the address counter's pitch. */
    return (xxemul_vga_scanout){
        .width = ((unsigned)crtc[0x01] + 1u) * 4u,
        .height = (vertical_end + scanline_repeat) / scanline_repeat,
        .stride = crtc[0x13] * 2u * address_unit,
        .start = (((unsigned)crtc[0x0c] << 8u) | crtc[0x0d]) * address_unit,
        .split_row = (line_compare + scanline_repeat) / scanline_repeat,
        .pan = pan,
        .hud_pan = attribute[0x10] & 0x20u ? 0u : pan,
        .byte_pan = (crtc[0x08] >> 5u) & 3u
    };
}

static uint8_t *scanout_256_pixel(xxemul_vga_planar *vga, const xxemul_vga_scanout *scanout, unsigned x, unsigned y)
{
    unsigned row_address;
    if (y < scanout->split_row) {
        row_address = scanout->start + y * scanout->stride + scanout->byte_pan;
        x += scanout->pan;
    } else {
        row_address = (y - scanout->split_row) * scanout->stride;
        x += scanout->hud_pan;
    }
    return &vga->planes[x & 3u][(row_address + (x >> 2u)) & (XXEMUL_VGA_PLANE_SIZE - 1u)];
}

void xxemul_dos_video_dimensions(const xxemul *emulator, unsigned *width, unsigned *height)
{
    if (unchained_256(emulator)) {
        const xxemul_vga_scanout scanout = scanout_256(emulator);
        *width = scanout.width;
        *height = scanout.height;
    } else if (emulator->video_mode == XXEMUL_VGA_256_MODE) {
        *width = 320u;
        *height = 200u;
    } else if (xxemul_video_is_planar16(emulator->video_mode)) {
        planar16_geometry(emulator->video_mode, width, height);
    } else if (xxemul_video_is_cga(emulator->video_mode)) {
        *width = emulator->video_mode == 0x06u ? 640u : 320u;
        *height = 200u;
    } else {
        *width = XXEMUL_DISPLAY_WIDTH;
        *height = XXEMUL_DISPLAY_HEIGHT;
    }
}

xxemul_status xxemul_video_set_mode(xxemul *emulator, uint8_t selection)
{
    uint8_t mode = selection & 0x7fu;
    int was_planar = xxemul_video_is_planar16(emulator->video_mode) || unchained_256(emulator);
    if (!xxemul_video_is_text(mode) && !xxemul_video_is_planar16(mode) && !xxemul_video_is_cga(mode) && mode != XXEMUL_VGA_256_MODE) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (xxemul_video_is_planar16(mode) || mode == XXEMUL_VGA_256_MODE) {
        /* Defaults are the 400-line 256-color scanout with two scans per row.
         * Mode X programs change these registers after selecting BIOS mode 13h. */
        static const uint8_t vga_256_crtc[0x19] = {0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0xbf, 0x1f,
                                                   0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                                   0x9c, 0x8e, 0x8f, 0x28, 0x40, 0x96, 0xb9, 0xa3, 0xff};
        xxemul_vga_planar *vga = emulator->vga_planar;
        if (!vga) {
            vga = xx_mem_calloc(1u, sizeof(*vga));
            if (!vga) return XXEMUL_STATUS_OUT_OF_MEMORY;
            emulator->vga_planar = vga;
        }
        xx_mem_zero(vga->latch, sizeof(vga->latch));
        xx_mem_zero(vga->sequencer, sizeof(vga->sequencer));
        xx_mem_zero(vga->graphics, sizeof(vga->graphics));
        xx_mem_zero(vga->crtc, sizeof(vga->crtc));
        vga->sequencer[0] = 3u;
        vga->sequencer[1] = 1u;
        vga->sequencer[2] = 0x0fu;
        vga->sequencer[4] = 6u;
        vga->graphics[6] = 5u;
        vga->graphics[7] = 0x0fu;
        vga->graphics[8] = 0xffu;
        vga->sequencer_index = 0u;
        vga->graphics_index = 0u;
        vga->crtc_index = 0u;
        vga->miscellaneous = 0x63u;
        if (mode == XXEMUL_VGA_256_MODE) {
            vga->sequencer[4] |= XXEMUL_VGA_CHAIN4;
            vga->graphics[5] = 0x40u;
            memcpy(vga->crtc, vga_256_crtc, sizeof(vga_256_crtc));
        }
        if (selection & 0x80u) {
            if (mode == XXEMUL_VGA_256_MODE && was_planar) synchronize_vram(emulator, 0);
            if (xxemul_video_is_planar16(mode) && emulator->video_mode == XXEMUL_VGA_256_MODE && !was_planar) synchronize_vram(emulator, 1);
        }
    }
    if (emulator->vga_planar) {
        /* A mode set loads the ROM font and selects font block 0. */
        xx_mem_zero(emulator->vga_planar->font_loaded, sizeof(emulator->vga_planar->font_loaded));
        emulator->vga_planar->font_any = 0u;
        emulator->vga_planar->sequencer[3] = 0u;
    }
    emulator->video_mode = mode;
    /* BIOS default for the 320x200 modes: palette 1 (cyan/magenta/white), bright. */
    if (xxemul_video_is_cga(mode)) emulator->cga_color_select = mode == 0x06u ? 0x0fu : 0x30u;
    attribute_defaults(&emulator->vga_attribute, mode);
    emulator->vga_dac.initialized = 0;
    emulator->cursor_row = 0u;
    emulator->cursor_column = 0u;
    if (emulator->dos_mode && emulator->region_size >= 0x500u) xx_mem_zero(emulator->region_data + 0x450u, 16u);
    if (!(selection & 0x80u)) xxemul_video_clear(emulator);
    return XXEMUL_STATUS_OK;
}

static uint8_t planar_pixel(const xxemul_vga_planar *vga, size_t offset, uint8_t mask)
{
    uint8_t color = 0u;
    unsigned plane;
    for (plane = 0u; plane < 4u; ++plane) {
        if (vga->planes[plane][offset] & mask) color |= (uint8_t)(1u << plane);
    }
    return color;
}

/* The BIOS does not check the position; a dot off the screen must not stop the guest. */
static xxemul_status pixel_outside(uint8_t *color, int writing)
{
    if (!writing) *color = 0u;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_video_pixel(xxemul *emulator, unsigned x, unsigned y, uint8_t *color, int writing)
{
    if (xxemul_video_is_planar16(emulator->video_mode)) {
        xxemul_vga_planar *vga = emulator->vga_planar;
        size_t offset;
        uint8_t mask;
        unsigned plane;
        unsigned width, height;
        planar16_geometry(emulator->video_mode, &width, &height);
        if (x >= width || y >= height) return pixel_outside(color, writing);
        offset = y * (width / 8u) + x / 8u;
        mask = (uint8_t)(0x80u >> (x & 7u));
        if (!writing) {
            *color = planar_pixel(vga, offset, mask);
        } else {
            for (plane = 0u; plane < 4u; ++plane) {
                uint8_t *byte = &vga->planes[plane][offset];
                uint8_t bit = (*color & (1u << plane)) ? mask : 0u;
                if (*color & 0x80u) *byte ^= bit;
                else *byte = (uint8_t)((*byte & ~mask) | bit);
            }
        }
    } else if (emulator->video_mode == XXEMUL_VGA_256_MODE) {
        uint8_t *pixel;
        if (unchained_256(emulator)) {
            const xxemul_vga_scanout scanout = scanout_256(emulator);
            if (x >= scanout.width || y >= scanout.height) return pixel_outside(color, writing);
            pixel = scanout_256_pixel(emulator->vga_planar, &scanout, x, y);
        } else {
            if (x >= 320u || y >= 200u) return pixel_outside(color, writing);
            pixel = emulator->region_data + XXEMUL_GRAPHICS_BASE + y * 320u + x;
        }
        if (writing) *pixel = *color;
        else *color = *pixel;
    } else if (xxemul_video_is_cga(emulator->video_mode)) {
        const unsigned bits = emulator->video_mode == 0x06u ? 1u : 2u, per_byte = 8u / bits;
        const uint8_t mask = (uint8_t)((1u << bits) - 1u);
        if (x >= 80u * per_byte || y >= 200u) return pixel_outside(color, writing);
        /* Even rows at B800:0000, odd rows at B800:2000; the leftmost pixel is in the high bits. */
        uint8_t *byte = emulator->region_data + 0xb8000u + (y & 1u) * 0x2000u + (y / 2u) * 80u + x / per_byte;
        const unsigned shift = 8u - bits - (x % per_byte) * bits;
        if (!writing) *color = (uint8_t)((*byte >> shift) & mask);
        else if (*color & 0x80u) *byte ^= (uint8_t)((*color & mask) << shift);
        else *byte = (uint8_t)((*byte & ~(mask << shift)) | ((*color & mask) << shift));
    } else {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

/* The four planes are handled together, plane 0 in the low byte. */
static const uint32_t plane_bytes[16] = {
    UINT32_C(0x00000000), UINT32_C(0x000000ff), UINT32_C(0x0000ff00), UINT32_C(0x0000ffff), UINT32_C(0x00ff0000), UINT32_C(0x00ff00ff),
    UINT32_C(0x00ffff00), UINT32_C(0x00ffffff), UINT32_C(0xff000000), UINT32_C(0xff0000ff), UINT32_C(0xff00ff00), UINT32_C(0xff00ffff),
    UINT32_C(0xffff0000), UINT32_C(0xffff00ff), UINT32_C(0xffffff00), UINT32_C(0xffffffff)};

static uint8_t planar_read(xxemul_vga_planar *vga, size_t offset)
{
    uint32_t differs;
    unsigned plane;
    for (plane = 0u; plane < 4u; ++plane) vga->latch[plane] = vga->planes[plane][offset];
    if (!(vga->graphics[5] & 8u)) return vga->latch[vga->graphics[4] & 3u];
    differs = vga->latch[0] | (uint32_t)vga->latch[1] << 8u | (uint32_t)vga->latch[2] << 16u | (uint32_t)vga->latch[3] << 24u;
    differs = (differs ^ plane_bytes[vga->graphics[2] & 15u]) & plane_bytes[vga->graphics[7] & 15u];
    differs |= differs >> 16u;
    return (uint8_t)~(differs | differs >> 8u);
}

static void planar_write(xxemul_vga_planar *vga, size_t offset, uint8_t value)
{
    const uint32_t latch = vga->latch[0] | (uint32_t)vga->latch[1] << 8u | (uint32_t)vga->latch[2] << 16u | (uint32_t)vga->latch[3] << 24u;
    const unsigned mode = vga->graphics[5] & 3u, rotate = vga->graphics[3] & 7u, selected = vga->sequencer[2];
    uint32_t source = latch;

    if (mode != 1u) {
        const uint8_t rotated = (uint8_t)((value >> rotate) | (value << (8u - rotate)));
        const uint32_t mask = (uint32_t)(mode == 3u ? vga->graphics[8] & rotated : vga->graphics[8]) * UINT32_C(0x01010101);
        if (mode == 2u) {
            source = plane_bytes[value & 15u];
        } else {
            const uint32_t set = mode == 3u ? UINT32_MAX : plane_bytes[vga->graphics[1] & 15u];
            source = (plane_bytes[vga->graphics[0] & 15u] & set) | (rotated * UINT32_C(0x01010101) & ~set);
        }
        switch ((vga->graphics[3] >> 3u) & 3u) {
            case 1u: source &= latch; break;
            case 2u: source |= latch; break;
            case 3u: source ^= latch; break;
            default: break;
        }
        source = (source & mask) | (latch & ~mask);
    }
    if (selected & 1u) vga->planes[0][offset] = (uint8_t)source;
    if (selected & 2u) vga->planes[1][offset] = (uint8_t)(source >> 8u);
    if (selected & 4u) vga->planes[2][offset] = (uint8_t)(source >> 16u);
    if (selected & 8u) vga->planes[3][offset] = (uint8_t)(source >> 24u);
}

/* What xxemul_vga_planar_transfer() does when the caller knows that the window
 * is planar and that the access is inside it. */
uint64_t xxemul_vga_planar_load(xxemul_vga_planar *vga, size_t offset, uint8_t size)
{
    uint64_t value = 0u;
    unsigned i;
    for (i = 0u; i < size; ++i) value |= (uint64_t)planar_read(vga, offset + i) << (i * 8u);
    return value;
}

void xxemul_vga_planar_store(xxemul_vga_planar *vga, size_t offset, uint64_t value, uint8_t size)
{
    unsigned i;
    for (i = 0u; i < size; ++i) planar_write(vga, offset + i, (uint8_t)(value >> (i * 8u)));
}

/* A contiguous REP transfer with settings that do not combine each byte
 * with the previous latch. The caller has checked the edges of the window. */
int xxemul_vga_planar_repeat(xxemul_vga_planar *vga, uint8_t *ram, const uint32_t *source, uint32_t target,
                            uint64_t value, uint32_t bytes, uint8_t element, int down)
{
    const uint32_t begin = XXEMUL_GRAPHICS_BASE, end = begin + XXEMUL_VGA_PLANE_SIZE;
    const int from_screen = source && *source >= begin && *source < end;
    const int to_screen = target >= begin && target < end;
    const unsigned selected = vga->sequencer[2] & 15u;
    const unsigned mode = vga->graphics[5] & 3u;
    unsigned plane;

    if (from_screen) {
        const uint32_t from = *source - begin, last = from + (down ? (uint32_t)element - 1u : bytes - 1u);
        if (!to_screen) {
            if (vga->graphics[5] & 8u) return 0;
            memcpy(ram + target, vga->planes[vga->graphics[4] & 3u] + from, bytes);
        } else {
            const uint32_t to = target - begin;
            /* Mode 1 copies the latches. A wider MOVS updates the latches
             * for the whole element before it writes, so keep that order. */
            if (mode != 1u || element != 1u || (from < to + bytes && to < from + bytes)) return 0;
            for (plane = 0u; plane < 4u; ++plane)
                if (selected & (1u << plane)) memcpy(vga->planes[plane] + to, vga->planes[plane] + from, bytes);
        }
        for (plane = 0u; plane < 4u; ++plane) vga->latch[plane] = vga->planes[plane][last];
        return 1;
    }
    if (!to_screen || (mode != 1u && (mode != 0u || (vga->graphics[1] & selected) || (vga->graphics[3] & 31u) || vga->graphics[8] != 0xffu)))
        return 0;
    for (plane = 0u; plane < 4u; ++plane) {
        uint8_t *destination;
        if (!(selected & (1u << plane))) continue;
        destination = vga->planes[plane] + (target - begin);
        if (mode == 1u) memset(destination, vga->latch[plane], bytes);
        else if (source) memcpy(destination, ram + *source, bytes);
        else if (element == 1u) memset(destination, (uint8_t)value, bytes);
        else {
            uint32_t filled = element;
            for (unsigned i = 0u; i < element; ++i) destination[i] = (uint8_t)(value >> (i * 8u));
            while (filled < bytes) {
                const uint32_t step = bytes - filled < filled ? bytes - filled : filled;
                memcpy(destination + filled, destination, step);
                filled += step;
            }
        }
    }
    return 1;
}

int xxemul_vga_planar_active(const xxemul *emulator)
{
    return emulator->vga_planar && (xxemul_video_is_planar16(emulator->video_mode) || unchained_256(emulator));
}

int xxemul_vga_planar_transfer(xxemul *emulator, uint32_t physical, void *buffer, size_t size, int writing)
{
    uint8_t *bytes = buffer;
    size_t i;
    size_t offset;
    if ((!xxemul_video_is_planar16(emulator->video_mode) && !unchained_256(emulator)) ||
        physical < XXEMUL_GRAPHICS_BASE || physical >= XXEMUL_GRAPHICS_BASE + XXEMUL_VGA_PLANE_SIZE) return 0;
    offset = physical - XXEMUL_GRAPHICS_BASE;
    if (size > XXEMUL_VGA_PLANE_SIZE - offset) return 0;
    for (i = 0u; i < size; ++i) {
        if (writing) planar_write(emulator->vga_planar, offset + i, bytes[i]);
        else bytes[i] = planar_read(emulator->vga_planar, offset + i);
    }
    return 1;
}

static uint8_t *indexed_register(xxemul_vga_planar *vga, uint16_t port)
{
    switch (port) {
        case 0x3c4u: return &vga->sequencer_index;
        case 0x3c5u: return vga->sequencer_index < sizeof(vga->sequencer) ? &vga->sequencer[vga->sequencer_index] : NULL;
        case 0x3ccu: return &vga->miscellaneous;
        case 0x3ceu: return &vga->graphics_index;
        case 0x3cfu: return vga->graphics_index < sizeof(vga->graphics) ? &vga->graphics[vga->graphics_index] : NULL;
        case 0x3b4u:
        case 0x3d4u: return &vga->crtc_index;
        case 0x3b5u:
        case 0x3d5u: return vga->crtc_index < sizeof(vga->crtc) ? &vga->crtc[vga->crtc_index] : NULL;
        default: return NULL;
    }
}

void xxemul_vga_reset_attribute_index(xxemul *emulator)
{
    emulator->vga_attribute.data_phase = 0u;
}

/* Input status register 1 (3DAh). DOS text drivers poll display-disable bit
 * zero as well as vertical retrace bit three. */
uint8_t xxemul_vga_status_in(xxemul *emulator)
{
    static const uint8_t status_cycle[4] = {0u, 1u, 0u, 9u};
    xxemul_vga_reset_attribute_index(emulator);
    if (emulator->dos_clock_step) {
        /* The beam: lines in a picture, lines shown, the retrace, PIT clocks in a picture. */
        static const uint16_t vga70[5] = {449u, 400u, 412u, 414u, 17025u}, vga60[5] = {525u, 480u, 490u, 492u, 19886u}, tv[5] = {262u, 200u, 224u, 240u, 19912u};
        xxemul_machine_profile profile;
        const uint16_t *beam = emulator->video_mode == 0x11u || emulator->video_mode == 0x12u ? vga60 : vga70;
        if (xxemul_get_machine_profile(emulator, &profile) == XXEMUL_STATUS_OK && profile.video_adapter != XXEMUL_VIDEO_ADAPTER_VGA) beam = tv;
        const uint32_t position = (uint32_t)(emulator->dos_clock_total % beam[4]) * beam[0], line = position / beam[4];
        return (uint8_t)((line >= beam[1] || position % beam[4] >= beam[4] / 5u * 4u ? 1u : 0u) | (line >= beam[2] && line < beam[3] ? 8u : 0u));
    }
    return status_cycle[emulator->dos_vga_retrace++ & 3u];
}

/* Set the planar CRTC display-start (byte offset into a plane), as our scanout
 * reads crtc[0x0c:0x0d]. Used by INT 10h AH=05h to flip the active page. */
void xxemul_vga_set_display_start(xxemul *emulator, unsigned byte_offset)
{
    if (!emulator->vga_planar) return;
    emulator->vga_planar->crtc[0x0cu] = (uint8_t)(byte_offset >> 8u);
    emulator->vga_planar->crtc[0x0du] = (uint8_t)(byte_offset & 0xffu);
}

static xxemul_vga_planar *graphics_vga(xxemul *emulator)
{
    return xxemul_video_is_planar16(emulator->video_mode) || emulator->video_mode == XXEMUL_VGA_256_MODE ? emulator->vga_planar : NULL;
}

/* The CRTC/sequencer/graphics index registers are reachable in every mode on a
 * real VGA card, text mode included: games write a CRTC register and read it
 * back to detect a working VGA adapter. Lazily allocate the register bank so
 * those ports round-trip before any graphics mode is set; rendering is still
 * driven by video_mode, so a text-mode register poke has no visual effect. */
static xxemul_vga_planar *ensure_vga_registers(xxemul *emulator)
{
    if (!emulator->vga_planar) {
        xxemul_vga_planar *vga = xx_mem_calloc(1u, sizeof(*vga));
        if (!vga) return NULL;
        emulator->vga_planar = vga;
    }
    return emulator->vga_planar;
}

static void advance_dac(uint8_t *index, uint8_t *channel)
{
    if (++*channel == 3u) {
        *channel = 0;
        ++*index;
    }
}

int xxemul_vga_port_in(xxemul *emulator, uint16_t port, uint8_t *value)
{
    const uint8_t *reg;
    const xxemul_vga_attribute *attribute = &emulator->vga_attribute;
    if (port == 0x3c0u) {
        *value = attribute->address;
        return 1;
    }
    if (port == 0x3c1u) {
        unsigned index = attribute->address & 0x1fu;
        *value = index < sizeof(attribute->registers) ? attribute->registers[index] : 0u;
        return 1;
    }
    if (port >= 0x3c6u && port <= 0x3c9u) {
        xxemul_vga_dac *dac = vga_dac(emulator);
        if (port == 0x3c6u) *value = dac->mask;
        if (port == 0x3c7u) *value = dac->reading ? 3u : 0u;
        if (port == 0x3c8u) *value = dac->write_index;
        if (port == 0x3c9u) {
            unsigned component = (dac->colors[dac->read_index] >> (16u - 8u * dac->read_channel)) & 0xffu;
            *value = (uint8_t)((component * 63u + 127u) / 255u);
            advance_dac(&dac->read_index, &dac->read_channel);
        }
        return 1;
    }
    xxemul_vga_planar *vga = ensure_vga_registers(emulator);
    if (!vga) return 0;
    reg = indexed_register(vga, port);
    if (!reg) return 0;
    *value = *reg;
    return 1;
}

int xxemul_vga_port_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    uint8_t *reg;
    if (port >= 0x3c6u && port <= 0x3c9u) {
        xxemul_vga_dac *dac = vga_dac(emulator);
        if (port == 0x3c6u) dac->mask = value;
        if (port == 0x3c7u) {
            dac->read_index = value;
            dac->read_channel = 0;
            dac->reading = 1;
        }
        if (port == 0x3c8u) {
            dac->write_index = value;
            dac->write_channel = 0;
            dac->reading = 0;
        }
        if (port == 0x3c9u) {
            unsigned shift = 16u - 8u * dac->write_channel;
            uint32_t *color = &dac->colors[dac->write_index];
            uint32_t component = value & 0x3fu;
            component = (component << 2u) | (component >> 4u);
            *color = (*color & ~(UINT32_C(0xff) << shift)) | (component << shift);
            advance_dac(&dac->write_index, &dac->write_channel);
        }
        return 1;
    }
    if (port == 0x3c0u) {
        xxemul_vga_attribute *attribute = &emulator->vga_attribute;
        if (attribute->data_phase) {
            unsigned index = attribute->address & 0x1fu;
            if (index < sizeof(attribute->registers)) attribute->registers[index] = value;
        } else {
            attribute->address = value & 0x3fu;
        }
        attribute->data_phase ^= 1u;
        return 1;
    }
    if (port == 0x3d8u) { emulator->cga_mode_control = value; return 1; }
    if (port == 0x3d9u) { emulator->cga_color_select = value; return 1; }
    xxemul_vga_planar *vga = ensure_vga_registers(emulator);
    if (!vga) return 0;
    if (port == 0x3c2u) {
        vga->miscellaneous = value;
        return 1;
    }
    if (port == 0x3c1u || port == 0x3ccu) return 0;
    reg = indexed_register(vga, port);
    if (!reg) return 0;
    if (port == 0x3c4u) value &= 7u;
    if (port == 0x3ceu) value &= 0x0fu;
    if (port == 0x3d4u || port == 0x3b4u) value &= 0x1fu;
    if ((port == 0x3d5u || port == 0x3b5u) && vga->crtc_index <= 7u && (vga->crtc[0x11] & 0x80u)) {
        /* Line Compare bit 8 remains writable while timing is protected. */
        if (vga->crtc_index == 7u) *reg = (uint8_t)((*reg & ~0x10u) | (value & 0x10u));
        return 1;
    }
    if (port == 0x3c5u && vga->sequencer_index == 4u && emulator->video_mode == XXEMUL_VGA_256_MODE &&
        ((*reg ^ value) & XXEMUL_VGA_CHAIN4)) {
        synchronize_vram(emulator, (*reg & XXEMUL_VGA_CHAIN4) != 0);
    }
    *reg = value;
    return 1;
}

void xxemul_video_clear(xxemul *emulator)
{
    size_t cell;

    if (xxemul_video_is_planar16(emulator->video_mode)) {
        xx_mem_zero(emulator->vga_planar->planes, sizeof(emulator->vga_planar->planes));
        return;
    }
    if (emulator->video_mode == XXEMUL_VGA_256_MODE) {
        xx_mem_zero(emulator->region_data + XXEMUL_GRAPHICS_BASE, XXEMUL_VGA_PLANE_SIZE);
        if (emulator->vga_planar) xx_mem_zero(emulator->vga_planar->planes, sizeof(emulator->vga_planar->planes));
        return;
    }
    if (xxemul_video_is_cga(emulator->video_mode)) {
        xx_mem_zero(emulator->region_data + 0xb8000u, 0x4000u); /* 16 KiB CGA frame buffer */
        return;
    }
    for (cell = 0u; cell < XXEMUL_TEXT_COLUMNS * XXEMUL_TEXT_ROWS; ++cell) {
        size_t address = xxemul_video_text_base(emulator->video_mode) + cell * 2u;
        emulator->region_data[address] = ' ';
        emulator->region_data[address + 1u] = emulator->text_attribute;
    }
}

/* The BIOS keeps the cursor of each display page in the BIOS data area
 * (40:50h, column then row) and programs read and write it there directly.
 * The emulator's cursor fields are the copy for the active page. */
void xxemul_video_cursor_load(xxemul *emulator)
{
    const uint8_t *bda;
    if (!emulator->dos_mode || emulator->region_size < 0x500u) return;
    bda = emulator->region_data + 0x450u + (emulator->region_data[0x462u] & 7u) * 2u;
    emulator->cursor_column = bda[0];
    emulator->cursor_row = bda[1];
}

void xxemul_video_cursor_store(xxemul *emulator)
{
    uint8_t *bda;
    if (!emulator->dos_mode || emulator->region_size < 0x500u) return;
    bda = emulator->region_data + 0x450u + (emulator->region_data[0x462u] & 7u) * 2u;
    bda[0] = emulator->cursor_column;
    bda[1] = emulator->cursor_row;
}

void xxemul_video_putc(xxemul *emulator, uint8_t character)
{
    xxemul_video_putc_stream(emulator, 1, character);
}

void xxemul_video_scroll_text(xxemul *emulator, uint16_t upper_left, uint16_t lower_right, unsigned lines, uint8_t attribute, int down)
{
    uint8_t *text = emulator->region_data + xxemul_video_text_base(emulator->video_mode);
    size_t top = upper_left >> 8u;
    size_t left = upper_left & 0xffu;
    size_t bottom = lower_right >> 8u;
    size_t right = lower_right & 0xffu;
    size_t height, width;
    const size_t columns = text_columns(emulator->video_mode);

    if (bottom >= XXEMUL_TEXT_ROWS) bottom = XXEMUL_TEXT_ROWS - 1u;
    if (right >= columns) right = columns - 1u;
    if (top > bottom || left > right) return;
    height = bottom - top + 1u;
    width = right - left + 1u;
    if (!lines || lines > height) lines = (unsigned)height;

    for (size_t step = 0u; step < height; ++step) {
        size_t row = down ? bottom - step : top + step;
        uint8_t *destination = text + (row * columns + left) * 2u;
        if (step + lines < height) {
            size_t source = down ? row - lines : row + lines;
            xx_mem_move(destination, text + (source * columns + left) * 2u, width * 2u);
        } else {
            for (size_t column = 0u; column < width; ++column) {
                destination[column * 2u] = ' ';
                destination[column * 2u + 1u] = attribute;
            }
        }
    }
}

void xxemul_video_putc_stream(xxemul *emulator, int stream, uint8_t character)
{
    const uint8_t color = (emulator->text_attribute & 0x0fu) ? (uint8_t)(emulator->text_attribute & 0x0fu) : 7u;
    xxemul_video_teletype(emulator, stream, character, color);
}

/* Teletype output (INT 10h AH=0Eh and the DOS console). In a graphics mode the
 * BIOS paints the glyph cell in the given color on background 0. */
static void video_teletype(xxemul *emulator, int stream, uint8_t character, uint8_t color, int all_glyphs);

void xxemul_video_teletype(xxemul *emulator, int stream, uint8_t character, uint8_t color)
{
    video_teletype(emulator, stream, character, color, 0);
}

void xxemul_video_write_char(xxemul *emulator, uint8_t character, uint8_t attribute)
{
    const uint8_t saved = emulator->text_attribute;
    emulator->text_attribute = attribute;
    video_teletype(emulator, 1, character, attribute, 1);
    emulator->text_attribute = saved;
}

static void video_teletype(xxemul *emulator, int stream, uint8_t character, uint8_t color, int all_glyphs)
{
    uint8_t *text = emulator->region_data + xxemul_video_text_base(emulator->video_mode);
    size_t cell;
    size_t column;
    const uint8_t mode = emulator->video_mode;
    const unsigned columns = xxemul_video_is_text(mode) ? text_columns(mode) : xxemul_video_text_columns(mode);
    const int graphics = !xxemul_video_is_text(mode);

    xxemul_video_cursor_load(emulator);

    if (!xxemul_emit_output(emulator, stream, &character, 1u) && emulator->output_callback != NULL) {
        emulator->output_callback(emulator->output_context, character);
    }
    if (character == '\r') {
        emulator->cursor_column = 0u;
    } else if (character == '\n') {
        ++emulator->cursor_row;
    } else if (character == '\b') {
        if (emulator->cursor_column > 0u) {
            --emulator->cursor_column;
        }
    } else if (character == '\t' && !all_glyphs) {
        column = ((size_t)emulator->cursor_column + 8u) & ~7u;
        emulator->cursor_column = (uint8_t)(column > columns - 1u ? columns - 1u : column);
    } else if (character >= 32u || (all_glyphs && character != 7u)) {
        cell = (size_t)emulator->cursor_row * columns + emulator->cursor_column;
        /* The CGA graphics modes have their frame buffer where the text cells are. */
        if (cell < (size_t)columns * XXEMUL_TEXT_ROWS && !xxemul_video_is_cga(mode)) {
            text[cell * 2u] = character;
            text[cell * 2u + 1u] = emulator->text_attribute;
        }
        if (graphics) xxemul_video_draw_char(emulator, emulator->cursor_row, emulator->cursor_column, character, color);
        ++emulator->cursor_column;
    }
    if (emulator->cursor_column >= columns) {
        emulator->cursor_column = 0u;
        ++emulator->cursor_row;
    }
    if (emulator->cursor_row >= XXEMUL_TEXT_ROWS) {
        const uint16_t lower_right = (uint16_t)((XXEMUL_TEXT_ROWS - 1u) << 8u | (columns - 1u));
        if (!xxemul_video_is_cga(mode)) xxemul_video_scroll_text(emulator, 0u, lower_right, 1u, emulator->text_attribute, 0);
        if (graphics) xxemul_video_scroll_graphics(emulator, 0u, lower_right, 1u, 0u, 0);
        emulator->cursor_row = XXEMUL_TEXT_ROWS - 1u;
    }
    xxemul_video_cursor_store(emulator);
}

/* Glyph rows of the current graphics font, as the BIOS finds them: INT 43h
 * points to the font (INT 1Fh to characters 80h-FFh of the CGA modes), so a
 * font the program installed there is used. NULL when the vector is not usable. */
static const uint8_t *graphics_glyph(const xxemul *emulator, uint8_t character, unsigned cell_height)
{
    const uint8_t *memory = emulator->region_data;
    const int upper = xxemul_video_is_cga(emulator->video_mode) && character >= 0x80u;
    const uint8_t *vector = memory + (upper ? 0x1fu : 0x43u) * 4u;
    uint32_t address;
    if (!emulator->dos_mode || emulator->region_size < 0x100000u) return NULL;
    address = ((uint32_t)(vector[2] | (vector[3] << 8u)) << 4u) + (uint32_t)(vector[0] | (vector[1] << 8u));
    if (address < 0x500u) return NULL;
    address += (upper ? character - 0x80u : character) * cell_height;
    return address + cell_height <= emulator->region_size ? memory + address : NULL;
}

/* One row of a character cell in the current graphics font. */
static uint8_t graphics_glyph_row(const uint8_t *glyph, uint8_t character, unsigned y, unsigned cell_height)
{
    uint8_t bits = 0u;
    if (glyph) return glyph[y];
    if (character == 0u) return 0u;
    for (unsigned x = 0u; x < 8u; ++x)
        if (text_pixel(character, x, y * XXEMUL_TEXT_CELL_HEIGHT / cell_height)) bits |= (uint8_t)(0x80u >> x);
    return bits;
}

uint8_t xxemul_video_read_char(xxemul *emulator, uint8_t *attribute)
{
    const uint8_t mode = emulator->video_mode;
    const unsigned columns = xxemul_video_text_columns(mode);
    const unsigned cell_height = graphics_cell_height(mode);
    uint8_t rows[32] = {0};
    *attribute = 0u;
    if (emulator->cursor_row >= XXEMUL_TEXT_ROWS || emulator->cursor_column >= columns) return 0u;
    if (xxemul_video_is_text(mode)) {
        const uint8_t *cell = emulator->region_data + xxemul_video_text_base(mode) +
                              ((size_t)emulator->cursor_row * columns + emulator->cursor_column) * 2u;
        *attribute = cell[1];
        return cell[0];
    }
    /* A graphics mode has no cells: the BIOS compares the picture with the font. */
    if (cell_height > sizeof(rows)) return 0u;
    for (unsigned y = 0u; y < cell_height; ++y) {
        for (unsigned x = 0u; x < 8u; ++x) {
            uint8_t color = 0u;
            if (xxemul_video_pixel(emulator, emulator->cursor_column * 8u + x, emulator->cursor_row * cell_height + y, &color, 0) != XXEMUL_STATUS_OK) return 0u;
            if (color) rows[y] |= (uint8_t)(0x80u >> x);
        }
    }
    for (unsigned order = 0u; order < 256u; ++order) {
        /* Blank cells are spaces, not one of the other blank glyphs. */
        const uint8_t character = (uint8_t)(order == 0u ? 32u : order <= 32u ? order - 1u : order);
        const uint8_t *glyph = graphics_glyph(emulator, character, cell_height);
        unsigned y = 0u;
        while (y < cell_height && graphics_glyph_row(glyph, character, y, cell_height) == rows[y]) ++y;
        if (y == cell_height) return character;
    }
    return 0u;
}

void xxemul_video_draw_char(xxemul *emulator, unsigned row, unsigned column, uint8_t character, uint8_t color)
{
    const uint8_t mode = emulator->video_mode;
    const int planar = xxemul_video_is_planar16(mode);
    const unsigned cell_height = graphics_cell_height(mode);
    /* Bit 7 of the color XORs the glyph into the picture (not in the 256-color mode). */
    const int exclusive = mode != XXEMUL_VGA_256_MODE && (color & 0x80u);
    const uint8_t *glyph = graphics_glyph(emulator, character, cell_height);

    if (!planar && mode != XXEMUL_VGA_256_MODE && !xxemul_video_is_cga(mode)) return;
    for (unsigned y = 0u; y < cell_height; ++y) {
        for (unsigned x = 0u; x < 8u; ++x) {
            const int ink = glyph ? (glyph[y] >> (7u - x)) & 1u
                                  : character != 0u && text_pixel(character, x, y * XXEMUL_TEXT_CELL_HEIGHT / cell_height);
            uint8_t value = ink ? color : 0u;
            if (exclusive && !ink) continue;
            /* Cells outside the raster are clipped by the pixel bounds check. */
            (void)xxemul_video_pixel(emulator, column * 8u + x, row * cell_height + y, &value, 1);
        }
    }
}

/* Scroll a character window of the packed-pixel modes (13h: one byte per pel;
 * CGA: two interleaved banks of 80-byte rows) by whole 8-line character rows. */
static void scroll_packed(xxemul *emulator, uint16_t upper_left, uint16_t lower_right, unsigned lines, uint8_t color, int down)
{
    const uint8_t mode = emulator->video_mode;
    const int cga = xxemul_video_is_cga(mode);
    const unsigned columns = xxemul_video_text_columns(mode);
    const unsigned row_bytes = cga ? 80u : 320u, column_bytes = row_bytes / columns;
    uint8_t *base = emulator->region_data + (cga ? 0xb8000u : XXEMUL_GRAPHICS_BASE);
    size_t top = upper_left >> 8u, left = upper_left & 0xffu, bottom = lower_right >> 8u, right = lower_right & 0xffu;
    size_t rows, shift, span;
    uint8_t fill = color;

    if (!cga && unchained_256(emulator)) return;
    if (cga) {
        const unsigned pel = mode == 0x06u ? (color & 1u) * 0xffu : (color & 3u) * 0x55u;
        fill = (uint8_t)pel;
    }
    if (bottom >= XXEMUL_TEXT_ROWS) bottom = XXEMUL_TEXT_ROWS - 1u;
    if (right >= columns) right = columns - 1u;
    if (top > bottom || left > right) return;
    rows = (bottom - top + 1u) * 8u;
    shift = (size_t)lines * 8u;
    if (!shift || shift > rows) shift = rows;
    span = (right - left + 1u) * column_bytes;
    for (size_t step = 0u; step < rows; ++step) {
        const size_t y = down ? (bottom + 1u) * 8u - 1u - step : top * 8u + step;
        const size_t source = down ? y - shift : y + shift;
#define PACKED_ROW(line) (base + (cga ? ((line) & 1u) * 0x2000u + ((line) >> 1u) * 80u : (line) * 320u) + left * column_bytes)
        if (step + shift < rows) xx_mem_move(PACKED_ROW(y), PACKED_ROW(source), span);
        else memset(PACKED_ROW(y), fill, span);
#undef PACKED_ROW
    }
}

void xxemul_video_scroll_graphics(xxemul *emulator, uint16_t upper_left, uint16_t lower_right, unsigned lines, uint8_t color, int down)
{
    xxemul_vga_planar *vga = emulator->vga_planar;
    unsigned width, height, cell_height, row_bytes;
    size_t top = upper_left >> 8u;
    size_t left = upper_left & 0xffu;
    size_t bottom = lower_right >> 8u;
    size_t right = lower_right & 0xffu;
    size_t rows, span, shift;

    if (emulator->video_mode == XXEMUL_VGA_256_MODE || xxemul_video_is_cga(emulator->video_mode)) {
        scroll_packed(emulator, upper_left, lower_right, lines, color, down);
        return;
    }
    if (!xxemul_video_is_planar16(emulator->video_mode) || !vga) return;
    planar16_geometry(emulator->video_mode, &width, &height);
    cell_height = graphics_cell_height(emulator->video_mode);
    row_bytes = width / 8u;
    if (bottom >= height / cell_height) bottom = height / cell_height - 1u;
    if (right >= row_bytes) right = row_bytes - 1u;
    if (top > bottom || left > right) return;
    rows = (bottom - top + 1u) * cell_height;
    span = right - left + 1u;
    shift = (size_t)lines * cell_height;
    if (!shift || shift > rows) shift = rows;

    /* One character column is one plane byte, so the window moves bytewise. */
    for (size_t step = 0u; step < rows; ++step) {
        size_t y = down ? (bottom + 1u) * cell_height - 1u - step : top * cell_height + step;
        for (unsigned plane = 0u; plane < 4u; ++plane) {
            uint8_t *destination = &vga->planes[plane][y * row_bytes + left];
            if (step + shift < rows) {
                size_t source = down ? y - shift : y + shift;
                xx_mem_move(destination, &vga->planes[plane][source * row_bytes + left], span);
            } else {
                memset(destination, (color & (1u << plane)) ? 0xff : 0, span);
            }
        }
    }
}

/* The text screen as a 640x480 raster of color numbers: 0-15 are the text
 * colors, TEXT_RASTER_BORDER is the border above and below the 25 rows. A cell
 * takes its glyph from the font block that attribute bit 3 selects (character
 * map select register) when the program loaded one, else from the built-in
 * font; bit 7 is background intensity when blinking is off. */
#define TEXT_RASTER_BORDER 16u
#define TEXT_RASTER_COLORS 17u

static uint8_t text_raster_index(const xxemul *emulator, unsigned x, unsigned y)
{
    const uint8_t mode = emulator->video_mode;
    const xxemul_vga_planar *vga = emulator->vga_planar;
    const uint8_t *cells = emulator->region_data + xxemul_video_text_base(mode);
    const unsigned columns = text_columns(mode), scale = columns == 40u ? 2u : 1u;
    const unsigned top = (XXEMUL_DISPLAY_HEIGHT - XXEMUL_TEXT_ROWS * XXEMUL_TEXT_CELL_HEIGHT) / 2u;
    const unsigned blink = emulator->vga_attribute.registers[0x10] & 0x08u;
    unsigned text_y, local_x, local_y;
    uint8_t character, attribute;
    int ink;

    if (y < top || y >= top + XXEMUL_TEXT_ROWS * XXEMUL_TEXT_CELL_HEIGHT) return TEXT_RASTER_BORDER;
    text_y = y - top;
    local_x = (x / scale) % 8u;
    local_y = text_y % XXEMUL_TEXT_CELL_HEIGHT;
    {
        const size_t cell = ((size_t)(text_y / XXEMUL_TEXT_CELL_HEIGHT) * columns + x / (8u * scale)) * 2u;
        character = cells[cell];
        attribute = cells[cell + 1u];
    }
    ink = -1;
    if (vga && vga->font_any) {
        const unsigned select = vga->sequencer[3];
        const unsigned block = (attribute & 0x08u) ? ((select >> 2u) & 3u) | ((select >> 3u) & 4u) : (select & 3u) | ((select >> 2u) & 4u);
        if (vga->font_loaded[block][character >> 3u] & (1u << (character & 7u))) {
            const unsigned row = local_y * vga->font_height / XXEMUL_TEXT_CELL_HEIGHT;
            ink = (vga->planes[2][block * 0x2000u + character * 32u + row] >> (7u - local_x)) & 1u;
        }
    }
    if (ink < 0) ink = text_pixel(character, local_x, local_y);
    return (uint8_t)(ink ? attribute & 15u : (attribute >> 4u) & (blink ? 7u : 15u));
}

/* Colors of the text raster: each text color through its palette register and the DAC. */
static void text_raster_colors(xxemul *emulator, uint32_t *colors)
{
    for (unsigned i = 0; i < 16u; ++i) colors[i] = palette_color(emulator, attribute_dac_index(emulator, (uint8_t)i));
    colors[TEXT_RASTER_BORDER] = xxemul_vga_colors[0];
}

/* True while text looks as the plain cell renderer draws it: built-in font,
 * default colors, blinking attribute bit. */
static int text_is_plain(xxemul *emulator)
{
    uint32_t colors[TEXT_RASTER_COLORS];
    if (emulator->vga_planar && emulator->vga_planar->font_any) return 0;
    if (!(emulator->vga_attribute.registers[0x10] & 0x08u)) return 0;
    text_raster_colors(emulator, colors);
    return memcmp(colors, xxemul_vga_colors, sizeof(xxemul_vga_colors)) == 0;
}

uint8_t xxemul_display_get_mode(const xxemul *emulator)
{
    return emulator != NULL && emulator->dos_mode ? emulator->video_mode : 0xffu;
}

xxemul_status xxemul_display_render(xxemul *emulator, uint32_t *pixels, size_t stride_pixels)
{
    size_t x;
    size_t y;
    const uint8_t *video;

    if (emulator == NULL || !emulator->dos_mode || pixels == NULL || stride_pixels < XXEMUL_DISPLAY_WIDTH ||
        stride_pixels > SIZE_MAX / sizeof(*pixels) / XXEMUL_DISPLAY_HEIGHT) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (xxemul_video_is_planar16(emulator->video_mode)) {
        /* The fixed 640x480 raster stretches the smaller EGA rasters to fill it. */
        unsigned width, height;
        planar16_geometry(emulator->video_mode, &width, &height);
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            unsigned source_y = (unsigned)y * height / XXEMUL_DISPLAY_HEIGHT;
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                unsigned source_x = (unsigned)x * width / XXEMUL_DISPLAY_WIDTH;
                size_t offset = planar16_scanout_offset(emulator->vga_planar, width, source_x, source_y);
                uint8_t mask = (uint8_t)(0x80u >> (source_x & 7u));
                pixels[y * stride_pixels + x] = planar16_color(emulator, planar_pixel(emulator->vga_planar, offset, mask));
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (unchained_256(emulator)) {
        xxemul_vga_planar *vga = emulator->vga_planar;
        const xxemul_vga_scanout scanout = scanout_256(emulator);
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            unsigned source_y = (unsigned)y * scanout.height / XXEMUL_DISPLAY_HEIGHT;
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                unsigned source_x = (unsigned)x * scanout.width / XXEMUL_DISPLAY_WIDTH;
                pixels[y * stride_pixels + x] = palette_color(emulator, *scanout_256_pixel(vga, &scanout, source_x, source_y));
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (emulator->video_mode == XXEMUL_VGA_256_MODE) {
        video = emulator->region_data + XXEMUL_GRAPHICS_BASE;
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            size_t source_y = y * 200u / XXEMUL_DISPLAY_HEIGHT;
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                pixels[y * stride_pixels + x] = palette_color(emulator, video[source_y * 320u + x / 2u]);
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (xxemul_video_is_cga(emulator->video_mode)) {
        /* Packed, interleaved CGA frame buffer at B800h stretched to the raster.
         * Even scanlines live in the first bank, odd scanlines at +2000h. */
        const uint8_t mode = emulator->video_mode;
        const unsigned width = mode == 0x06u ? 640u : 320u;
        const uint8_t sel = emulator->cga_color_select;
        const uint8_t *base = emulator->region_data + 0xb8000u;
        const uint8_t intensity = (sel & 0x10u) ? 8u : 0u;
        uint8_t pal[4];
        pal[0] = sel & 0x0fu;
        if (sel & 0x20u) { pal[1] = 3u | intensity; pal[2] = 5u | intensity; pal[3] = 7u | intensity; }
        else { pal[1] = 2u | intensity; pal[2] = 4u | intensity; pal[3] = 6u | intensity; }
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            unsigned source_y = (unsigned)y * 200u / XXEMUL_DISPLAY_HEIGHT;
            const uint8_t *row = base + ((source_y & 1u) ? 0x2000u : 0u) + (size_t)(source_y >> 1u) * 80u;
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                unsigned source_x = (unsigned)x * width / XXEMUL_DISPLAY_WIDTH;
                uint8_t index;
                if (mode == 0x06u) {
                    uint8_t bit = (uint8_t)((row[source_x >> 3u] >> (7u - (source_x & 7u))) & 1u);
                    index = bit ? ((sel & 0x0fu) ? (sel & 0x0fu) : 0x0fu) : 0u;
                } else {
                    uint8_t byte = row[source_x >> 2u];
                    index = pal[(byte >> (2u * (3u - (source_x & 3u)))) & 3u];
                }
                pixels[y * stride_pixels + x] = xxemul_vga_colors[index & 15u];
            }
        }
        return XXEMUL_STATUS_OK;
    }
    {
        /* Text: 8x19 cells (40-column cells at double width) centered on the raster. */
        uint32_t colors[TEXT_RASTER_COLORS];
        text_raster_colors(emulator, colors);
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                pixels[y * stride_pixels + x] = colors[text_raster_index(emulator, (unsigned)x, (unsigned)y)];
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_display_render_text(const uint8_t *cells, uint32_t *pixels, size_t stride_pixels)
{
    const xxemul_video_frame frame = {
        .format = XXEMUL_VIDEO_TEXT_VGA,
        .width = XXEMUL_TEXT_COLUMNS, .height = XXEMUL_TEXT_ROWS,
        .stride = XXEMUL_TEXT_COLUMNS * 2u, .pixels = cells
    };
    return xxemul_video_render_argb(&frame, pixels, stride_pixels, NULL, NULL);
}

/* Code page 437 characters 01h-1Fh: faces, suits, notes, arrows. */
static const uint8_t control_font[31][7] = {
    {0x0e, 0x11, 0x1b, 0x11, 0x1f, 0x11, 0x0e}, {0x0e, 0x1f, 0x15, 0x1f, 0x11, 0x1f, 0x0e},
    {0x00, 0x0a, 0x1f, 0x1f, 0x0e, 0x04, 0x00}, {0x00, 0x04, 0x0e, 0x1f, 0x0e, 0x04, 0x00},
    {0x0e, 0x0e, 0x1f, 0x1f, 0x15, 0x04, 0x0e}, {0x04, 0x0e, 0x1f, 0x1f, 0x15, 0x04, 0x0e},
    {0x00, 0x00, 0x0e, 0x0e, 0x0e, 0x00, 0x00}, {0x1f, 0x1f, 0x11, 0x11, 0x11, 0x1f, 0x1f},
    {0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e, 0x00}, {0x1f, 0x11, 0x0e, 0x0e, 0x0e, 0x11, 0x1f},
    {0x07, 0x03, 0x05, 0x0c, 0x12, 0x12, 0x0c}, {0x0e, 0x11, 0x11, 0x0e, 0x04, 0x1f, 0x04},
    {0x07, 0x05, 0x07, 0x04, 0x0c, 0x1c, 0x18}, {0x0f, 0x09, 0x0f, 0x09, 0x0b, 0x1b, 0x18},
    {0x15, 0x0e, 0x1b, 0x11, 0x1b, 0x0e, 0x15}, {0x10, 0x18, 0x1c, 0x1e, 0x1c, 0x18, 0x10},
    {0x01, 0x03, 0x07, 0x0f, 0x07, 0x03, 0x01}, {0x04, 0x0e, 0x15, 0x04, 0x15, 0x0e, 0x04},
    {0x0a, 0x0a, 0x0a, 0x0a, 0x0a, 0x00, 0x0a}, {0x0f, 0x15, 0x15, 0x0d, 0x05, 0x05, 0x05},
    {0x0e, 0x10, 0x0e, 0x11, 0x0e, 0x01, 0x0e}, {0x00, 0x00, 0x00, 0x00, 0x1f, 0x1f, 0x1f},
    {0x04, 0x0e, 0x15, 0x04, 0x15, 0x0e, 0x1f}, {0x04, 0x0e, 0x15, 0x04, 0x04, 0x04, 0x04},
    {0x04, 0x04, 0x04, 0x04, 0x15, 0x0e, 0x04}, {0x00, 0x04, 0x02, 0x1f, 0x02, 0x04, 0x00},
    {0x00, 0x04, 0x08, 0x1f, 0x08, 0x04, 0x00}, {0x00, 0x00, 0x10, 0x10, 0x10, 0x1f, 0x00},
    {0x00, 0x0a, 0x11, 0x1f, 0x11, 0x0a, 0x00}, {0x00, 0x04, 0x04, 0x0e, 0x0e, 0x1f, 0x1f},
    {0x1f, 0x1f, 0x0e, 0x0e, 0x04, 0x04, 0x00}
};

/* Code page 437 characters 7Fh-AFh: accented letters, currency, fractions, quotes. */
static const uint8_t letter_font[49][7] = {
    {0x00, 0x04, 0x0a, 0x11, 0x11, 0x1f, 0x00}, {0x0e, 0x11, 0x10, 0x10, 0x11, 0x0e, 0x04},
    {0x0a, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0d}, {0x02, 0x04, 0x0e, 0x11, 0x1f, 0x10, 0x0e},
    {0x04, 0x0a, 0x0e, 0x01, 0x0f, 0x11, 0x0f}, {0x0a, 0x00, 0x0e, 0x01, 0x0f, 0x11, 0x0f},
    {0x08, 0x04, 0x0e, 0x01, 0x0f, 0x11, 0x0f}, {0x04, 0x0a, 0x04, 0x0f, 0x11, 0x11, 0x0f},
    {0x00, 0x00, 0x0e, 0x10, 0x11, 0x0e, 0x04}, {0x04, 0x0a, 0x0e, 0x11, 0x1f, 0x10, 0x0e},
    {0x0a, 0x00, 0x0e, 0x11, 0x1f, 0x10, 0x0e}, {0x08, 0x04, 0x0e, 0x11, 0x1f, 0x10, 0x0e},
    {0x0a, 0x00, 0x0c, 0x04, 0x04, 0x04, 0x0e}, {0x04, 0x0a, 0x00, 0x0c, 0x04, 0x04, 0x0e},
    {0x08, 0x04, 0x00, 0x0c, 0x04, 0x04, 0x0e}, {0x0a, 0x00, 0x0e, 0x11, 0x1f, 0x11, 0x11},
    {0x04, 0x0a, 0x04, 0x0e, 0x11, 0x1f, 0x11}, {0x02, 0x04, 0x1f, 0x10, 0x1e, 0x10, 0x1f},
    {0x00, 0x00, 0x1a, 0x05, 0x0f, 0x14, 0x0f}, {0x0f, 0x14, 0x14, 0x1f, 0x14, 0x14, 0x17},
    {0x04, 0x0a, 0x0e, 0x11, 0x11, 0x11, 0x0e}, {0x0a, 0x00, 0x0e, 0x11, 0x11, 0x11, 0x0e},
    {0x08, 0x04, 0x0e, 0x11, 0x11, 0x11, 0x0e}, {0x04, 0x0a, 0x00, 0x11, 0x11, 0x13, 0x0d},
    {0x08, 0x04, 0x00, 0x11, 0x11, 0x13, 0x0d}, {0x0a, 0x00, 0x11, 0x11, 0x0f, 0x01, 0x0e},
    {0x11, 0x0e, 0x11, 0x11, 0x11, 0x11, 0x0e}, {0x11, 0x00, 0x11, 0x11, 0x11, 0x11, 0x0e},
    {0x04, 0x04, 0x0f, 0x14, 0x14, 0x0f, 0x04}, {0x06, 0x09, 0x08, 0x1c, 0x08, 0x08, 0x1f},
    {0x11, 0x0a, 0x1f, 0x04, 0x1f, 0x04, 0x04}, {0x1c, 0x14, 0x1c, 0x12, 0x17, 0x12, 0x11},
    {0x02, 0x05, 0x04, 0x0e, 0x04, 0x14, 0x08}, {0x02, 0x04, 0x0e, 0x01, 0x0f, 0x11, 0x0f},
    {0x02, 0x04, 0x00, 0x0c, 0x04, 0x04, 0x0e}, {0x02, 0x04, 0x0e, 0x11, 0x11, 0x11, 0x0e},
    {0x02, 0x04, 0x00, 0x11, 0x11, 0x13, 0x0d}, {0x0d, 0x12, 0x00, 0x16, 0x19, 0x11, 0x11},
    {0x0d, 0x12, 0x00, 0x19, 0x15, 0x13, 0x11}, {0x0e, 0x01, 0x0f, 0x11, 0x0f, 0x00, 0x1f},
    {0x0e, 0x11, 0x11, 0x11, 0x0e, 0x00, 0x1f}, {0x04, 0x00, 0x04, 0x08, 0x10, 0x11, 0x0e},
    {0x00, 0x00, 0x00, 0x1f, 0x10, 0x10, 0x00}, {0x00, 0x00, 0x00, 0x1f, 0x01, 0x01, 0x00},
    {0x11, 0x12, 0x14, 0x0a, 0x15, 0x02, 0x07}, {0x11, 0x12, 0x14, 0x0a, 0x16, 0x0f, 0x02},
    {0x04, 0x00, 0x04, 0x04, 0x04, 0x04, 0x04}, {0x00, 0x05, 0x0a, 0x14, 0x0a, 0x05, 0x00},
    {0x00, 0x14, 0x0a, 0x05, 0x0a, 0x14, 0x00}
};

/* Code page 437 characters E0h-FDh: Greek and mathematics. text_pixel draws the dots F9h and FAh. */
static const uint8_t symbol_font[30][7] = {
    {0x00, 0x00, 0x0d, 0x12, 0x12, 0x12, 0x0d}, {0x0e, 0x11, 0x11, 0x16, 0x11, 0x11, 0x16},
    {0x1f, 0x11, 0x10, 0x10, 0x10, 0x10, 0x10}, {0x00, 0x1f, 0x0a, 0x0a, 0x0a, 0x0a, 0x0a},
    {0x1f, 0x11, 0x08, 0x04, 0x08, 0x11, 0x1f}, {0x00, 0x00, 0x0f, 0x12, 0x12, 0x12, 0x0c},
    {0x00, 0x00, 0x11, 0x11, 0x11, 0x1e, 0x10}, {0x00, 0x00, 0x1f, 0x04, 0x04, 0x04, 0x02},
    {0x0e, 0x04, 0x0e, 0x11, 0x0e, 0x04, 0x0e}, {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x0e},
    {0x0e, 0x11, 0x11, 0x11, 0x0a, 0x0a, 0x1b}, {0x07, 0x08, 0x04, 0x0e, 0x11, 0x11, 0x0e},
    {0x00, 0x00, 0x0a, 0x15, 0x15, 0x0a, 0x00}, {0x01, 0x0e, 0x13, 0x15, 0x19, 0x0e, 0x10},
    {0x06, 0x08, 0x10, 0x1e, 0x10, 0x08, 0x06}, {0x00, 0x0e, 0x11, 0x11, 0x11, 0x11, 0x11},
    {0x00, 0x1f, 0x00, 0x1f, 0x00, 0x1f, 0x00}, {0x04, 0x04, 0x1f, 0x04, 0x04, 0x00, 0x1f},
    {0x08, 0x04, 0x02, 0x04, 0x08, 0x00, 0x1f}, {0x02, 0x04, 0x08, 0x04, 0x02, 0x00, 0x1f},
    {0x02, 0x05, 0x04, 0x04, 0x04, 0x04, 0x04}, {0x04, 0x04, 0x04, 0x04, 0x04, 0x14, 0x08},
    {0x00, 0x04, 0x00, 0x1f, 0x00, 0x04, 0x00}, {0x00, 0x09, 0x16, 0x00, 0x09, 0x16, 0x00},
    {0x06, 0x09, 0x09, 0x06, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, {0x07, 0x04, 0x04, 0x04, 0x14, 0x0c, 0x04},
    {0x1c, 0x12, 0x12, 0x12, 0x00, 0x00, 0x00}, {0x0c, 0x12, 0x04, 0x08, 0x1e, 0x00, 0x00}
};

/* The 5x7 glyph of a character that text_pixel does not draw as lines or blocks. */
static const uint8_t *glyph_rows(uint8_t character)
{
    if (character >= 1u && character < 32u) return control_font[character - 1u];
    if (character >= 32u && character < 127u) return xxemul_font[character - 32u];
    if (character >= 0x7fu && character <= 0xafu) return letter_font[character - 0x7fu];
    if (character >= 0xe0u && character <= 0xfdu && character != 0xf9u && character != 0xfau) return symbol_font[character - 0xe0u];
    return NULL;
}

static int text_pixel(uint8_t character, unsigned x, unsigned y)
{
#define BOX(n, e, s, w) (((n) << 6) | ((e) << 4) | ((s) << 2) | (w))
    static const uint8_t connections[] = {
        BOX(1,0,1,0), BOX(1,0,1,1), BOX(1,0,1,2), BOX(2,0,2,1), BOX(0,0,2,1),
        BOX(0,0,1,2), BOX(2,0,2,2), BOX(2,0,2,0), BOX(0,0,2,2), BOX(2,0,0,2),
        BOX(2,0,0,1), BOX(1,0,0,2), BOX(0,0,1,1), BOX(1,1,0,0), BOX(1,1,0,1),
        BOX(0,1,1,1), BOX(1,1,1,0), BOX(0,1,0,1), BOX(1,1,1,1), BOX(1,2,1,0),
        BOX(2,1,2,0), BOX(2,2,0,0), BOX(0,2,2,0), BOX(2,2,0,2), BOX(0,2,2,2),
        BOX(2,2,2,0), BOX(0,2,0,2), BOX(2,2,2,2), BOX(1,2,0,2), BOX(2,1,0,1),
        BOX(0,2,1,2), BOX(0,1,2,1), BOX(2,1,0,0), BOX(1,2,0,0), BOX(0,2,1,0),
        BOX(0,1,2,0), BOX(2,1,2,1), BOX(1,2,1,2), BOX(1,0,0,1), BOX(0,1,1,0)
    };
#undef BOX
    const unsigned center_y = XXEMUL_TEXT_CELL_HEIGHT / 2u;
    if (character >= 0xb3u && character <= 0xdau) {
        const unsigned sides = connections[character - 0xb3u];
        const unsigned north = sides >> 6u, east = (sides >> 4u) & 3u;
        const unsigned south = (sides >> 2u) & 3u, west = sides & 3u;
        const unsigned vertical = x == 3u ? 1u : (x == 2u || x == 4u) ? 2u : 0u;
        const unsigned horizontal = y == center_y ? 1u : (y + 1u == center_y || y == center_y + 1u) ? 2u : 0u;
        return (vertical && ((vertical == north && y <= center_y + (east == 2u || west == 2u)) ||
                             (vertical == south && y + (east == 2u || west == 2u) >= center_y))) ||
               (horizontal && ((horizontal == west && x <= 3u + (north == 2u || south == 2u)) ||
                               (horizontal == east && x + (north == 2u || south == 2u) >= 3u)));
    }

    switch (character) {
    case 0x00: case 0xff: return 0; /* Both are blank in the ROM font. */
    case 0xf9: return x >= 3u && x <= 4u && y + 1u >= center_y && y <= center_y + 1u;
    case 0xfa: return x >= 3u && x <= 4u && y == center_y;
    case 0xfe: return x >= 1u && x <= 5u && y + 3u >= center_y && y <= center_y + 3u;
    case 0xb0: return (x & 1u) == 0u && (y & 1u) == 0u;
    case 0xb1: return ((x + y) & 1u) == 0u;
    case 0xb2: return (x & 1u) != 0u || (y & 1u) != 0u;
    case 0xdb: return 1;
    case 0xdc: return y >= center_y;
    case 0xdd: return x < 4u;
    case 0xde: return x >= 4u;
    case 0xdf: return y < center_y;
    default:
        if (x < 1u || x > 5u || y < 2u || y >= 17u) return 0;
        return (glyph_rows(character)[(y - 2u) * 7u / 15u] & (1u << (5u - x))) != 0u;
    }
}

uint8_t xxemul_display_font_row(uint8_t character, unsigned height, unsigned row)
{
    uint8_t bits = 0u;
    const uint8_t *glyph = glyph_rows(character);
    if (character == 0u || row >= height) return 0u;
    /* The 8x8 font keeps every row of the 5x7 glyphs instead of sampling the tall cell. */
    if (height == 8u && glyph) return row < 7u ? (uint8_t)(glyph[row] << 2u) : 0u;
    for (unsigned x = 0u; x < 8u; ++x)
        if (text_pixel(character, x, row * XXEMUL_TEXT_CELL_HEIGHT / height)) bits |= (uint8_t)(0x80u >> x);
    return bits;
}

int xxemul_display_ascii_glyph_pixel(uint8_t character, unsigned x, unsigned y)
{
    if (character < 32u || character > 126u) character = '?';
    return text_pixel(character, x, y * 19u / 16u);
}

static void render_text(const xxemul_video_frame *frame, uint32_t *pixels, size_t stride, unsigned width, unsigned height)
{
    const uint8_t *cells = frame->pixels;
    unsigned cell_height = frame->height * XXEMUL_TEXT_CELL_HEIGHT;
    unsigned top = (height - cell_height) / 2u;
    for (unsigned y = 0; y < height; ++y) {
        uint32_t *row = pixels + y * stride;
        for (unsigned x = 0; x < width; ++x) {
            uint32_t color = xxemul_vga_colors[0];
            if (y >= top && y < top + cell_height) {
                unsigned text_y = y - top;
                size_t cell = (text_y / XXEMUL_TEXT_CELL_HEIGHT) * frame->stride + (x / 8u) * 2u;
                uint8_t character = cells[cell];
                uint8_t attribute = cells[cell + 1u];
                unsigned local_x = x % 8u;
                unsigned local_y = text_y % XXEMUL_TEXT_CELL_HEIGHT;

                unsigned index = text_pixel(character, local_x, local_y) ? attribute & 15u : (attribute >> 4) & 7u;
                color = xxemul_vga_colors[index];
            }
            row[x] = color;
        }
    }
}

static void render_cursor(const xxemul_video_cursor *cursor, uint32_t *pixels, size_t stride, unsigned width, unsigned height)
{
    static const char shape[][10] = {
        "X        ", "XX       ", "XOX      ", "XOOX     ", "XOOOX    ", "XOOOOX   ", "XOOOOOX  ",
        "XOOOOOOX ", "XOOOOXXXX", "XOOXOX   ", "XOX XOX  ", "XX  XOX  ", "X    XX  "
    };
    const int64_t origin_x = (int64_t)cursor->x - cursor->hotspot_x;
    const int64_t origin_y = (int64_t)cursor->y - cursor->hotspot_y;
    if (cursor->shape == XXEMUL_VIDEO_CURSOR_MONO_MASKS) {
        for (unsigned y = 0; y < 16u; ++y) {
            int64_t row = origin_y + y;
            if (row < 0 || row >= height) continue;
            for (unsigned x = 0; x < 16u; ++x) {
                const int64_t column = origin_x + x;
                if (column < 0 || column >= width) continue;
                const uint16_t bit = (uint16_t)(0x8000u >> x);
                const int keep = (cursor->and_mask[y] & bit) != 0;
                const int invert = (cursor->xor_mask[y] & bit) != 0;
                uint32_t *pixel = pixels + (size_t)row * stride + (size_t)column;
                if (!keep) *pixel = invert ? 0xffffffffu : 0xff000000u;
                else if (invert) *pixel ^= 0x00ffffffu;
            }
        }
        return;
    }
    for (unsigned y = 0; y < sizeof(shape) / sizeof(*shape); ++y) {
        int64_t row = origin_y + y;
        if (row < 0 || row >= height) continue;
        for (unsigned x = 0; x < sizeof(*shape) - 1u; ++x) {
            int64_t column = origin_x + x;
            if (column < 0 || column >= width || shape[y][x] == ' ') continue;
            pixels[(size_t)row * stride + (size_t)column] = shape[y][x] == 'X' ? 0xff000000u : 0xffffffffu;
        }
    }
}

xxemul_status xxemul_video_render_argb(const xxemul_video_frame *frame, uint32_t *pixels, size_t stride,
                                      unsigned *out_width, unsigned *out_height)
{
    unsigned width, height;
    const uint8_t *source;
    if (!pixels || xxemul_video_frame_output_size(frame, &width, &height) != XXEMUL_STATUS_OK || !xxemul_video_row_bytes(frame) ||
        stride < width || stride > SIZE_MAX / sizeof(uint32_t) / height) return XXEMUL_STATUS_INVALID_ARGUMENT;
    source = frame->pixels;
    switch (frame->format) {
        case XXEMUL_VIDEO_TEXT_VGA:
            render_text(frame, pixels, stride, width, height);
            break;
        case XXEMUL_VIDEO_INDEX8:
            for (unsigned y = 0; y < height; ++y) {
                for (unsigned x = 0; x < width; ++x) {
                    unsigned index = source[y * frame->stride + x];
                    pixels[y * stride + x] = index < frame->palette_count ? frame->palette[index] : 0xff000000u;
                }
            }
            break;
        case XXEMUL_VIDEO_ARGB32:
            for (unsigned y = 0; y < height; ++y) {
                memmove(pixels + y * stride, source + y * frame->stride, width * sizeof(uint32_t));
            }
            break;
    }
    if (frame->cursor.visible) render_cursor(&frame->cursor, pixels, stride, width, height);
    if (out_width) *out_width = width;
    if (out_height) *out_height = height;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_publish_video(xxemul *emulator, xxemul_devices *devices)
{
    xxemul_video_frame frame = {.aspect_width = 4, .aspect_height = 3};
    uint32_t palette[256];
    if (!XXEMUL_ENABLE_MSDOS || !emulator || !emulator->dos_mode || emulator->in_step || !devices) return XXEMUL_STATUS_INVALID_ARGUMENT;
    switch (emulator->video_mode) {
        case 0x00u:
        case 0x01u:
        case 0x02u:
        case 0x03u:
        case 0x07u:
            if (!text_is_plain(emulator)) {
                /* Loaded fonts or a changed palette: publish the rendered raster. */
                uint8_t *scratch = xxemul_devices_video_scratch(devices, (size_t)XXEMUL_DISPLAY_WIDTH * XXEMUL_DISPLAY_HEIGHT);
                if (!scratch) return XXEMUL_STATUS_OUT_OF_MEMORY;
                for (unsigned y = 0; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
                    for (unsigned x = 0; x < XXEMUL_DISPLAY_WIDTH; ++x) scratch[(size_t)y * XXEMUL_DISPLAY_WIDTH + x] = text_raster_index(emulator, x, y);
                }
                text_raster_colors(emulator, palette);
                frame.format = XXEMUL_VIDEO_INDEX8;
                frame.width = XXEMUL_DISPLAY_WIDTH;
                frame.height = XXEMUL_DISPLAY_HEIGHT;
                frame.stride = frame.width;
                frame.pixels = scratch;
                frame.palette = palette;
                frame.palette_count = TEXT_RASTER_COLORS;
#if XXEMUL_ENABLE_MSDOS
                xxemul_dos_mouse_cursor(emulator, &frame.cursor);
#endif
                return xxemul_devices_publish_frame(devices, &frame);
            }
            frame.format = XXEMUL_VIDEO_TEXT_VGA;
            frame.width = text_columns(emulator->video_mode);
            frame.height = XXEMUL_TEXT_ROWS;
            frame.stride = frame.width * 2u;
            frame.pixels = emulator->region_data + xxemul_video_text_base(emulator->video_mode);
            break;
        case XXEMUL_VGA_256_MODE:
            frame.format = XXEMUL_VIDEO_INDEX8;
            if (unchained_256(emulator)) {
                xxemul_vga_planar *vga = emulator->vga_planar;
                const xxemul_vga_scanout scanout = scanout_256(emulator);
                uint8_t *scratch = xxemul_devices_video_scratch(devices, (size_t)scanout.width * scanout.height);
                if (!scratch) return XXEMUL_STATUS_OUT_OF_MEMORY;
                frame.width = scanout.width;
                frame.height = scanout.height;
                frame.pixels = scratch;
                for (unsigned y = 0u; y < scanout.height; ++y) {
                    for (unsigned x = 0u; x < scanout.width; ++x) {
                        scratch[(size_t)y * scanout.width + x] = *scanout_256_pixel(vga, &scanout, x, y);
                    }
                }
            } else {
                frame.width = 320u;
                frame.height = 200u;
                frame.pixels = emulator->region_data + XXEMUL_GRAPHICS_BASE;
            }
            frame.stride = frame.width;
            frame.palette_count = 256u;
            break;
        case 0x0du:
        case 0x0eu:
        case 0x10u:
        case XXEMUL_VGA_PLANAR_MODE: {
            /* The frame carries the mode's own raster; the 4:3 aspect stretches it. */
            uint8_t *scratch;
            planar16_geometry(emulator->video_mode, &frame.width, &frame.height);
            scratch = xxemul_devices_video_scratch(devices, (size_t)frame.width * frame.height);
            if (!scratch) return XXEMUL_STATUS_OUT_OF_MEMORY;
            frame.format = XXEMUL_VIDEO_INDEX8;
            frame.stride = frame.width;
            frame.pixels = scratch;
            frame.palette_count = 16u;
            for (unsigned y = 0; y < frame.height; ++y) {
                for (unsigned x = 0; x < frame.width; ++x) {
                    size_t offset = planar16_scanout_offset(emulator->vga_planar, frame.width, x, y);
                    scratch[y * frame.width + x] = planar_pixel(emulator->vga_planar, offset, (uint8_t)(0x80u >> (x & 7u)));
                }
            }
            break;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (frame.palette_count) {
        const int planar = xxemul_video_is_planar16(emulator->video_mode);
        for (unsigned i = 0; i < frame.palette_count; ++i) {
            palette[i] = planar ? planar16_color(emulator, (uint8_t)i) : palette_color(emulator, (uint8_t)i);
        }
        frame.palette = palette;
    }
#if XXEMUL_ENABLE_MSDOS
    xxemul_dos_mouse_cursor(emulator, &frame.cursor);
#endif
    return xxemul_devices_publish_frame(devices, &frame);
}
