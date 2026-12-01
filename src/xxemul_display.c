/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"

#define XXEMUL_TEXT_BASE 0xb8000u
#define XXEMUL_GRAPHICS_BASE 0xa0000u
#define XXEMUL_TEXT_COLUMNS 80u
#define XXEMUL_TEXT_ROWS 25u
#define XXEMUL_TEXT_CELL_HEIGHT 19u
#define XXEMUL_TEXT_TOP ((XXEMUL_DISPLAY_HEIGHT - XXEMUL_TEXT_ROWS * XXEMUL_TEXT_CELL_HEIGHT) / 2u)
#define XXEMUL_VGA_PLANAR_MODE 0x12u
#define XXEMUL_VGA_PLANE_SIZE 0x10000u

struct xxemul_vga_planar {
    uint8_t planes[4][XXEMUL_VGA_PLANE_SIZE];
    uint8_t latch[4];
    uint8_t sequencer[5];
    uint8_t graphics[9];
    uint8_t sequencer_index;
    uint8_t graphics_index;
};

static const uint32_t xxemul_vga_colors[16] = {0xff000000u, 0xff0000aau, 0xff00aa00u, 0xff00aaaau, 0xffaa0000u, 0xffaa00aau, 0xffaa5500u, 0xffaaaaaau,
                                               0xff555555u, 0xff5555ffu, 0xff55ff55u, 0xff55ffffu, 0xffff5555u, 0xffff55ffu, 0xffffff55u, 0xffffffffu};

/* Five-column raster glyphs; lower-case is distinct and all other bytes fall back to '?'. */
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

xxemul_status xxemul_video_set_mode(xxemul *emulator, uint8_t selection)
{
    uint8_t mode = selection & 0x7fu;
    if (mode != 0x03u && mode != XXEMUL_VGA_PLANAR_MODE && mode != 0x13u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (mode == XXEMUL_VGA_PLANAR_MODE) {
        xxemul_vga_planar *vga = emulator->vga_planar;
        if (!vga) {
            vga = xx_mem_calloc(1u, sizeof(*vga));
            if (!vga) return XXEMUL_STATUS_OUT_OF_MEMORY;
            emulator->vga_planar = vga;
        }
        xx_mem_zero(vga->latch, sizeof(vga->latch));
        xx_mem_zero(vga->sequencer, sizeof(vga->sequencer));
        xx_mem_zero(vga->graphics, sizeof(vga->graphics));
        vga->sequencer[0] = 3u;
        vga->sequencer[1] = 1u;
        vga->sequencer[2] = 0x0fu;
        vga->sequencer[4] = 6u;
        vga->graphics[6] = 5u;
        vga->graphics[7] = 0x0fu;
        vga->graphics[8] = 0xffu;
        vga->sequencer_index = 0u;
        vga->graphics_index = 0u;
    }
    emulator->video_mode = mode;
    emulator->cursor_row = 0u;
    emulator->cursor_column = 0u;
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

xxemul_status xxemul_video_pixel(xxemul *emulator, unsigned x, unsigned y, uint8_t *color, int writing)
{
    if (emulator->video_mode == XXEMUL_VGA_PLANAR_MODE) {
        xxemul_vga_planar *vga = emulator->vga_planar;
        size_t offset;
        uint8_t mask;
        unsigned plane;
        if (x >= XXEMUL_DISPLAY_WIDTH || y >= XXEMUL_DISPLAY_HEIGHT) return XXEMUL_STATUS_ADDRESS_FAULT;
        offset = y * (XXEMUL_DISPLAY_WIDTH / 8u) + x / 8u;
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
    } else if (emulator->video_mode == 0x13u) {
        uint8_t *pixel;
        if (x >= 320u || y >= 200u) return XXEMUL_STATUS_ADDRESS_FAULT;
        pixel = emulator->region_data + XXEMUL_GRAPHICS_BASE + y * 320u + x;
        if (writing) *pixel = *color;
        else *color = *pixel;
    } else {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

static uint8_t planar_read(xxemul_vga_planar *vga, size_t offset)
{
    uint8_t result = 0xffu;
    unsigned plane;
    for (plane = 0u; plane < 4u; ++plane) {
        vga->latch[plane] = vga->planes[plane][offset];
        if (vga->graphics[7] & (1u << plane)) {
            uint8_t compare = (vga->graphics[2] & (1u << plane)) ? 0xffu : 0u;
            result &= (uint8_t)~(vga->latch[plane] ^ compare);
        }
    }
    return (vga->graphics[5] & 8u) ? result : vga->latch[vga->graphics[4] & 3u];
}

static void planar_write(xxemul_vga_planar *vga, size_t offset, uint8_t value)
{
    unsigned plane;
    unsigned mode = vga->graphics[5] & 3u;
    unsigned rotate = vga->graphics[3] & 7u;
    uint8_t rotated = (uint8_t)((value >> rotate) | (value << (8u - rotate)));
    uint8_t mask = vga->graphics[8];

    if (mode == 3u) mask &= rotated;
    for (plane = 0u; plane < 4u; ++plane) {
        unsigned select = 1u << plane;
        uint8_t latch = vga->latch[plane];
        uint8_t source;
        if (!(vga->sequencer[2] & select)) continue;
        if (mode == 1u) {
            vga->planes[plane][offset] = latch;
            continue;
        }
        if (mode == 2u) source = (value & select) ? 0xffu : 0u;
        else if (mode == 3u || (vga->graphics[1] & select)) source = (vga->graphics[0] & select) ? 0xffu : 0u;
        else source = rotated;
        switch ((vga->graphics[3] >> 3u) & 3u) {
            case 1u: source &= latch; break;
            case 2u: source |= latch; break;
            case 3u: source ^= latch; break;
            default: break;
        }
        vga->planes[plane][offset] = (uint8_t)((source & mask) | (latch & ~mask));
    }
}

int xxemul_vga_planar_transfer(xxemul *emulator, uint32_t physical, void *buffer, size_t size, int writing)
{
    uint8_t *bytes = buffer;
    size_t i;
    size_t offset;
    if (emulator->video_mode != XXEMUL_VGA_PLANAR_MODE || physical < XXEMUL_GRAPHICS_BASE || physical >= XXEMUL_GRAPHICS_BASE + XXEMUL_VGA_PLANE_SIZE) return 0;
    offset = physical - XXEMUL_GRAPHICS_BASE;
    if (size > XXEMUL_VGA_PLANE_SIZE - offset) return 0;
    for (i = 0u; i < size; ++i) {
        if (writing) planar_write(emulator->vga_planar, offset + i, bytes[i]);
        else bytes[i] = planar_read(emulator->vga_planar, offset + i);
    }
    return 1;
}

static uint8_t *planar_register(xxemul_vga_planar *vga, uint16_t port)
{
    switch (port) {
        case 0x3c4u: return &vga->sequencer_index;
        case 0x3c5u: return vga->sequencer_index < sizeof(vga->sequencer) ? &vga->sequencer[vga->sequencer_index] : NULL;
        case 0x3ceu: return &vga->graphics_index;
        case 0x3cfu: return vga->graphics_index < sizeof(vga->graphics) ? &vga->graphics[vga->graphics_index] : NULL;
        default: return NULL;
    }
}

int xxemul_vga_planar_in(const xxemul *emulator, uint16_t port, uint8_t *value)
{
    const uint8_t *reg;
    if (emulator->video_mode != XXEMUL_VGA_PLANAR_MODE) return 0;
    reg = planar_register(emulator->vga_planar, port);
    if (!reg) return 0;
    *value = *reg;
    return 1;
}

int xxemul_vga_planar_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    uint8_t *reg;
    if (emulator->video_mode != XXEMUL_VGA_PLANAR_MODE) return 0;
    reg = planar_register(emulator->vga_planar, port);
    if (!reg) return 0;
    if (port == 0x3c4u) value &= 7u;
    if (port == 0x3ceu) value &= 0x0fu;
    *reg = value;
    return 1;
}

void xxemul_video_clear(xxemul *emulator)
{
    size_t cell;

    if (emulator->video_mode == XXEMUL_VGA_PLANAR_MODE) {
        xx_mem_zero(emulator->vga_planar->planes, sizeof(emulator->vga_planar->planes));
        return;
    }
    if (emulator->video_mode == 0x13u) {
        xx_mem_zero(emulator->region_data + XXEMUL_GRAPHICS_BASE, 320u * 200u);
        return;
    }
    for (cell = 0u; cell < XXEMUL_TEXT_COLUMNS * XXEMUL_TEXT_ROWS; ++cell) {
        emulator->region_data[XXEMUL_TEXT_BASE + cell * 2u] = ' ';
        emulator->region_data[XXEMUL_TEXT_BASE + cell * 2u + 1u] = emulator->text_attribute;
    }
}

void xxemul_video_putc(xxemul *emulator, uint8_t character)
{
    xxemul_video_putc_stream(emulator, 1, character);
}

void xxemul_video_scroll_text(xxemul *emulator, uint16_t upper_left, uint16_t lower_right, unsigned lines, uint8_t attribute, int down)
{
    uint8_t *text = emulator->region_data + XXEMUL_TEXT_BASE;
    size_t top = upper_left >> 8u;
    size_t left = upper_left & 0xffu;
    size_t bottom = lower_right >> 8u;
    size_t right = lower_right & 0xffu;
    size_t height, width;

    if (bottom >= XXEMUL_TEXT_ROWS) bottom = XXEMUL_TEXT_ROWS - 1u;
    if (right >= XXEMUL_TEXT_COLUMNS) right = XXEMUL_TEXT_COLUMNS - 1u;
    if (top > bottom || left > right) return;
    height = bottom - top + 1u;
    width = right - left + 1u;
    if (!lines || lines > height) lines = (unsigned)height;

    for (size_t step = 0u; step < height; ++step) {
        size_t row = down ? bottom - step : top + step;
        uint8_t *destination = text + (row * XXEMUL_TEXT_COLUMNS + left) * 2u;
        if (step + lines < height) {
            size_t source = down ? row - lines : row + lines;
            xx_mem_move(destination, text + (source * XXEMUL_TEXT_COLUMNS + left) * 2u, width * 2u);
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
    uint8_t *text = emulator->region_data + XXEMUL_TEXT_BASE;
    size_t cell;
    size_t column;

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
    } else if (character == '\t') {
        column = ((size_t)emulator->cursor_column + 8u) & ~7u;
        emulator->cursor_column = (uint8_t)(column > 79u ? 79u : column);
    } else if (character >= 32u) {
        cell = (size_t)emulator->cursor_row * XXEMUL_TEXT_COLUMNS + emulator->cursor_column;
        if (cell < XXEMUL_TEXT_COLUMNS * XXEMUL_TEXT_ROWS) {
            text[cell * 2u] = character;
            text[cell * 2u + 1u] = emulator->text_attribute;
        }
        ++emulator->cursor_column;
    }
    if (emulator->cursor_column >= XXEMUL_TEXT_COLUMNS) {
        emulator->cursor_column = 0u;
        ++emulator->cursor_row;
    }
    if (emulator->cursor_row >= XXEMUL_TEXT_ROWS) {
        xxemul_video_scroll_text(emulator, 0u, (XXEMUL_TEXT_ROWS - 1u) << 8u | (XXEMUL_TEXT_COLUMNS - 1u), 1u, emulator->text_attribute, 0);
        emulator->cursor_row = XXEMUL_TEXT_ROWS - 1u;
    }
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
    if (emulator->video_mode == XXEMUL_VGA_PLANAR_MODE) {
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                size_t offset = y * (XXEMUL_DISPLAY_WIDTH / 8u) + x / 8u;
                uint8_t mask = (uint8_t)(0x80u >> (x & 7u));
                pixels[y * stride_pixels + x] = xxemul_vga_colors[planar_pixel(emulator->vga_planar, offset, mask)];
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (emulator->video_mode == 0x13u) {
        video = emulator->region_data + XXEMUL_GRAPHICS_BASE;
        for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
            size_t source_y = y * 200u / XXEMUL_DISPLAY_HEIGHT;
            for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
                pixels[y * stride_pixels + x] = xxemul_graphics_color(video[source_y * 320u + x / 2u]);
            }
        }
        return XXEMUL_STATUS_OK;
    }
    return xxemul_display_render_text(emulator->region_data + XXEMUL_TEXT_BASE, pixels, stride_pixels);
}

xxemul_status xxemul_display_render_text(const uint8_t *cells, uint32_t *pixels, size_t stride_pixels)
{
    size_t x;
    size_t y;
    if (!cells || !pixels || stride_pixels < XXEMUL_DISPLAY_WIDTH || stride_pixels > SIZE_MAX / sizeof(*pixels) / XXEMUL_DISPLAY_HEIGHT) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    for (y = 0u; y < XXEMUL_DISPLAY_HEIGHT; ++y) {
        for (x = 0u; x < XXEMUL_DISPLAY_WIDTH; ++x) {
            uint32_t color = xxemul_vga_colors[0];
            if (y >= XXEMUL_TEXT_TOP && y < XXEMUL_TEXT_TOP + XXEMUL_TEXT_ROWS * XXEMUL_TEXT_CELL_HEIGHT) {
                size_t cell_y = (y - XXEMUL_TEXT_TOP) / XXEMUL_TEXT_CELL_HEIGHT;
                size_t cell_x = x / 8u;
                size_t cell = (cell_y * 80u + cell_x) * 2u;
                uint8_t character = cells[cell];
                uint8_t attribute = cells[cell + 1u];
                size_t local_x = x % 8u;
                size_t local_y = (y - XXEMUL_TEXT_TOP) % XXEMUL_TEXT_CELL_HEIGHT;
                uint8_t glyph_row;

                color = xxemul_vga_colors[(attribute >> 4) & 7u];
                if (character < 32u || character > 126u) {
                    character = '?';
                }
                if (local_x >= 1u && local_x <= 5u && local_y >= 2u && local_y < 17u) {
                    glyph_row = xxemul_font[character - 32u][(local_y - 2u) * 7u / 15u];
                    if ((glyph_row & (1u << (5u - local_x))) != 0u) {
                        color = xxemul_vga_colors[attribute & 15u];
                    }
                }
            }
            pixels[y * stride_pixels + x] = color;
        }
    }
    return XXEMUL_STATUS_OK;
}
