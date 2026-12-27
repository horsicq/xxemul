/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* Line-A of the built-in GEM: the opcodes A000 to A00F and their variables. */
#include "xxemul_atarist_gem.h"
#include <stdio.h>

static int line_color(xxemul_atari *at)
{
    int color = 0;
    for (int i = 0; i < 4; ++i)
        if (la_w(at, LA_COLBIT0 + i * 2)) color |= 1 << i;
    return color;
}

static int line_mode(xxemul_atari *at)
{
    int mode = la_w(at, LA_WMODE);
    return mode >= 0 && mode <= 3 ? mode + 1 : 1;
}

static void line_clip(xxemul_atari *at, const gem_surface *s, gem_clip *c, int always)
{
    gem_screen_clip(s, c);
    if (always || la_w(at, LA_CLIP)) {
        gem_clip k;
        k.x0 = la_w(at, LA_XMINCL);
        k.y0 = la_w(at, LA_YMINCL);
        k.x1 = la_w(at, LA_XMAXCL);
        k.y1 = la_w(at, LA_YMAXCL);
        if (k.x1 >= k.x0 && k.y1 >= k.y0) gem_clip_and(c, &k);
    }
}

/* The pattern of PATPTR, PATMSK and MFILL. */
static void line_fill(xxemul_atari *at, const gem_surface *s, gem_fill *f)
{
    uint32_t address = la_l(at, LA_PATPTR);
    int mask = la_w(at, LA_PATMSK) & 15, rows = 1, multi = la_w(at, LA_MFILL) != 0 && s->planes > 1;
    while (rows <= mask) rows <<= 1;
    gem_solid(f, line_color(at), line_mode(at));
    if (!address || !atari_memory(at, address, (uint32_t)((mask + 1) * 2 * (multi ? s->planes : 1)), 0)) return;
    f->rows = rows;
    f->multi = multi;
    for (int p = 0; p < (multi ? s->planes : 1); ++p)
        for (int y = 0; y < rows; ++y) f->pattern[p * 16 + y] = (uint16_t)atari_peek(at, address + (uint32_t)((p * (mask + 1) + (y & mask)) * 2), 2);
}

static void bit_block(xxemul_atari *at, uint32_t b)
{
    int w, h, planes, fg, bg, sx, sy, s_word, s_line, s_plane, dx, dy, d_word, d_line, d_plane, p_line, p_plane, p_mask, reverse;
    uint32_t s_form, d_form, pattern;
    uint8_t op[4], *bits;
    if (!atari_memory(at, b, 52, 0)) return;
    w = gem_w(at, b);
    h = gem_w(at, b + 2);
    planes = gem_w(at, b + 4);
    fg = gem_w(at, b + 6);
    bg = gem_w(at, b + 8);
    for (int i = 0; i < 4; ++i) op[i] = (uint8_t)atari_peek(at, b + 10 + (uint32_t)i, 1);
    sx = gem_w(at, b + 14);
    sy = gem_w(at, b + 16);
    s_form = gem_l(at, b + 18);
    s_word = gem_w(at, b + 22);
    s_line = gem_w(at, b + 24);
    s_plane = gem_w(at, b + 26);
    dx = gem_w(at, b + 28);
    dy = gem_w(at, b + 30);
    d_form = gem_l(at, b + 32);
    d_word = gem_w(at, b + 36);
    d_line = gem_w(at, b + 38);
    d_plane = gem_w(at, b + 40);
    pattern = gem_l(at, b + 42);
    p_line = gem_w(at, b + 46);
    p_plane = gem_w(at, b + 48);
    p_mask = gem_w(at, b + 50);
    if (w < 1 || h < 1 || w > 4096 || h > 4096 || planes < 1 || planes > 8 || sx < 0 || sy < 0 || dx < 0 || dy < 0 || s_word < 2 || d_word < 2 || s_word > 64 || d_word > 64 ||
        s_line < 1 || d_line < 1)
        return;
    bits = malloc((size_t)w);
    if (!bits) return;
    reverse = d_form + (uint32_t)(dy * d_line) > s_form + (uint32_t)(sy * s_line);
    for (int plane = 0; plane < planes; ++plane) {
        int operation = op[((fg >> plane & 1) << 1) | (bg >> plane & 1)];
        for (int i = 0; i < h; ++i) {
            int r = reverse ? h - 1 - i : i, s_first = sx >> 4, d_first = dx >> 4;
            const uint8_t *src = atari_memory(at, s_form + (uint32_t)(plane * s_plane + (sy + r) * s_line + s_first * s_word), (uint32_t)((((sx + w - 1) >> 4) - s_first) * s_word + 2), 0);
            uint8_t *dst = atari_memory(at, d_form + (uint32_t)(plane * d_plane + (dy + r) * d_line + d_first * d_word), (uint32_t)((((dx + w - 1) >> 4) - d_first) * d_word + 2), 1);
            unsigned fill = 0xffff;
            if (!src || !dst) continue;
            if (pattern) fill = atari_peek(at, pattern + (uint32_t)((((dy + r) * p_line) & p_mask) + plane * p_plane), 2);
            for (int k = 0; k < w; ++k) {
                int x = sx + k;
                bits[k] = (uint8_t)(src[((x >> 4) - s_first) * s_word + ((x >> 3) & 1)] >> (7 - (x & 7)) & 1);
            }
            for (int k = 0; k < w; ++k) {
                int x = dx + k, v = bits[k] & (int)(fill >> (15 - (x & 15)) & 1), d;
                uint8_t *byte = &dst[((x >> 4) - d_first) * d_word + ((x >> 3) & 1)], mask = (uint8_t)(0x80u >> (x & 7));
                d = (*byte & mask) != 0;
                if (operation >> ((v ? 0 : 2) + (d ? 0 : 1)) & 1) *byte |= mask;
                else *byte &= (uint8_t)~mask;
            }
        }
    }
    free(bits);
}

static void text_block(xxemul_atari *at)
{
    gem_surface s;
    gem_clip clip;
    int sx = la_w(at, LA_SOURCEX), sy = la_w(at, LA_SOURCEY), w = la_w(at, LA_DELX), h = la_w(at, LA_DELY), stride = la_w(at, LA_FWIDTH), ow, oh, mode = line_mode(at);
    int style = la_w(at, LA_STYLE), rotation = la_w(at, LA_CHUP);
    const uint8_t *font;
    uint8_t *px;
    if (w < 1 || h < 1 || w > 512 || h > 256 || sx < 0 || sy < 0 || stride < 1 || !gem_screen(at, &s)) return;
    font = atari_memory(at, la_l(at, LA_FBASE) + (uint32_t)(sy * stride), (uint32_t)(h * stride), 0);
    if (!font || (sx + w + 7) / 8 > stride) return;
    px = malloc((size_t)w * (size_t)h);
    if (!px) return;
    for (int r = 0; r < h; ++r)
        for (int i = 0; i < w; ++i) px[r * w + i] = (uint8_t)(font[r * stride + ((sx + i) >> 3)] >> (7 - ((sx + i) & 7)) & 1);
    ow = w;
    oh = h;
    if (la_w(at, LA_SCALE)) {
        unsigned step = (uint16_t)la_w(at, LA_DDAINC);
        if (la_w(at, LA_SCALDIR)) {
            ow = w + (int)((w * step + 0x8000u) >> 16);
            oh = h + (int)((h * step + 0x8000u) >> 16);
        } else {
            ow = (int)((w * step) >> 16);
            oh = (int)((h * step) >> 16);
        }
        if (ow < 1) ow = 1;
        if (oh < 1) oh = 1;
    }
    rotation = rotation == 900 || rotation == 1800 || rotation == 2700 ? rotation : 0;
    line_clip(at, &s, &clip, 0);
    gem_draw_text_bitmap(at, &s, &clip, la_w(at, LA_DESTX), la_w(at, LA_DESTY), 0, 0, px, w, h, style & 0x17, la_w(at, LA_WEIGHT), (uint16_t)la_w(at, LA_LITEMASK), (uint16_t)la_w(at, LA_SKEWMASK),
                         -1, ow, oh, rotation, la_w(at, LA_TEXTFG), la_w(at, LA_TEXTBG), mode);
    free(px);
    if (style & 1) ow += la_w(at, LA_WEIGHT) > 0 && la_w(at, LA_WEIGHT) < 8 ? la_w(at, LA_WEIGHT) : 1;
    if (rotation == 0) la_pw(at, LA_DESTX, la_w(at, LA_DESTX) + ow);
    else if (rotation == 900) la_pw(at, LA_DESTY, la_w(at, LA_DESTY) - ow);
    else if (rotation == 1800) la_pw(at, LA_DESTX, la_w(at, LA_DESTX) - ow);
    else la_pw(at, LA_DESTY, la_w(at, LA_DESTY) + ow);
}

/* The block where a sprite keeps what it covers: address, rows, bytes of a
 * row, distance of the rows (0: nothing is kept), then the bytes. */
static void sprite_undraw(xxemul_atari *at, uint32_t block)
{
    uint32_t address;
    int rows, bytes, stride;
    if (!atari_memory(at, block, 10 + 256, 1)) return;
    address = gem_l(at, block);
    rows = gem_w(at, block + 4);
    bytes = gem_w(at, block + 6);
    stride = gem_w(at, block + 8);
    gem_pw(at, block + 8, 0);
    if (stride < 1 || rows < 1 || rows > 16 || bytes < 1 || rows * bytes > 256) return;
    for (int r = 0; r < rows; ++r) {
        uint8_t *row = atari_memory(at, address + (uint32_t)(r * stride), (uint32_t)bytes, 1);
        if (row) memcpy(row, at->e->region_data + ((block + 10 + (uint32_t)(r * bytes)) & 0xffffffu), (size_t)bytes);
    }
}

static void sprite_draw(xxemul_atari *at, int x, int y, uint32_t sprite, uint32_t block)
{
    gem_surface s;
    gem_clip clip;
    int format, bg, fg, word, words, row0, rows, bytes, limit;
    uint8_t *save;
    if (!atari_memory(at, sprite, 74, 0) || !gem_screen(at, &s) || s.planes > 4) return;
    gem_screen_clip(&s, &clip);
    x -= gem_w(at, sprite);
    y -= gem_w(at, sprite + 2);
    format = gem_w(at, sprite + 4);
    bg = gem_w(at, sprite + 6);
    fg = gem_w(at, sprite + 8);
    save = atari_memory(at, block, 10 + 256, 1);
    if (save) put16(save + 8, 0);
    if (x <= -16 || y <= -16 || x >= s.w || y >= s.h) return;
    limit = s.stride / (2 * s.planes);
    word = x >= 0 ? x >> 4 : 0;
    words = x >= 0 && (x & 15) ? 2 : 1;
    if (word + words > limit) words = limit - word;
    row0 = y < 0 ? -y : 0;
    rows = y + 16 > s.h ? s.h - y - row0 : 16 - row0;
    bytes = words * s.planes * 2;
    if (rows < 1 || words < 1) return;
    if (save) {
        put32(save, tos_screen(at) + (uint32_t)((y + row0) * s.stride + word * s.planes * 2));
        put16(save + 4, (uint32_t)rows);
        put16(save + 6, (uint32_t)bytes);
        put16(save + 8, (uint32_t)s.stride);
        for (int r = 0; r < rows; ++r) memcpy(save + 10 + r * bytes, s.mem + (y + row0 + r) * s.stride + word * s.planes * 2, (size_t)bytes);
    }
    for (int r = row0; r < row0 + rows; ++r) {
        unsigned back = atari_peek(at, sprite + 10 + (uint32_t)r * 4, 2), front = atari_peek(at, sprite + 12 + (uint32_t)r * 4, 2);
        for (int i = 0; i < 16; ++i) {
            int b = back >> (15 - i) & 1, f = front >> (15 - i) & 1;
            if (f && (b || !format)) gem_plot(&s, &clip, x + i, y + r, fg, 2, 1);
            else if (f) gem_plot(&s, &clip, x + i, y + r, 0, 3, 1);
            else if (b) gem_plot(&s, &clip, x + i, y + r, bg, 2, 1);
        }
    }
}

int atari_linea_call(xxemul_atari *at)
{
    xxemul_m68k_state *r = &at->e->m68k;
    uint32_t sp = r->a[7], pc = atari_peek(at, sp + 2, 4), intin = la_l(at, LA_INTIN), ptsin = la_l(at, LA_PTSIN);
    unsigned opcode = atari_peek(at, pc, 2) & 0xfffu;
    gem_surface s;
    gem_clip clip;
    gem_fill f;
    atari_poke(at, sp + 2, 4, pc + 2);
    if (opcode > 15) {
        char message[96];
        snprintf(message, sizeof(message), "Atari ST: a line A opcode at %06X", (unsigned)pc);
        atari_fail(at, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, message);
        return 1;
    }
    if (opcode == 0) {
        r->d[0] = r->a[0] = TOS_LINEA;
        r->a[1] = GEM_FONT_TABLE;
        r->a[2] = GEM_LINEA_TABLE;
        return 1;
    }
    if (opcode == 9) {
        gem_show_mouse(at, gem_w(at, intin) == 0);
        return 1;
    }
    if (opcode == 10) {
        gem_hide_mouse(at);
        return 1;
    }
    if (opcode == 11) {
        uint16_t mask[16], data[16];
        for (int i = 0; i < 16; ++i) {
            mask[i] = (uint16_t)gem_w(at, intin + 10 + (uint32_t)i * 2);
            data[i] = (uint16_t)gem_w(at, intin + 42 + (uint32_t)i * 2);
        }
        gem_mouse_form(at, gem_w(at, intin), gem_w(at, intin + 2), gem_w(at, intin + 4), gem_w(at, intin + 6), gem_w(at, intin + 8), mask, data);
        return 1;
    }
    if (opcode == 7) {
        bit_block(at, r->a[6]);
        return 1;
    }
    if (opcode == 12) {
        sprite_undraw(at, r->a[2]);
        return 1;
    }
    if (opcode == 13) {
        sprite_draw(at, (int16_t)r->d[0], (int16_t)r->d[1], r->a[0], r->a[2]);
        return 1;
    }
    if (opcode == 8) {
        text_block(at);
        return 1;
    }
    if (!gem_screen(at, &s)) return 1;
    gem_screen_clip(&s, &clip);
    switch (opcode) {
        case 1: gem_plot(&s, &clip, gem_w(at, ptsin), gem_w(at, ptsin + 2), gem_w(at, intin), 2, 1); break;
        case 2: r->d[0] = (uint32_t)gem_get_pixel(&s, gem_w(at, ptsin), gem_w(at, ptsin + 2)); break;
        case 3: {
            uint16_t style = (uint16_t)la_w(at, LA_LNMASK);
            int mode = line_mode(at);
            gem_line(&s, &clip, la_w(at, LA_X1), la_w(at, LA_Y1), la_w(at, LA_X2), la_w(at, LA_Y2), line_color(at), mode, &style, mode != 3 || la_w(at, LA_LSTLIN) != 0);
            la_pw(at, LA_LNMASK, style);
            break;
        }
        case 4:
            line_fill(at, &s, &f);
            gem_fill_rect(&s, &clip, la_w(at, LA_X1), la_w(at, LA_Y1), la_w(at, LA_X2), la_w(at, LA_Y1), &f);
            break;
        case 5:
            line_fill(at, &s, &f);
            line_clip(at, &s, &clip, 0);
            gem_fill_rect(&s, &clip, la_w(at, LA_X1), la_w(at, LA_Y1), la_w(at, LA_X2), la_w(at, LA_Y2), &f);
            break;
        case 6: { /* one line of a polygon */
            int16_t xy[GEM_POINTS * 2];
            int count = gem_w(at, la_l(at, LA_CONTRL) + 2), y = la_w(at, LA_Y1);
            const uint8_t *p;
            if (count < 3 || count > GEM_POINTS || (p = atari_memory(at, ptsin, (uint32_t)count * 4, 0)) == NULL) break;
            for (int i = 0; i < count * 2; ++i) xy[i] = (int16_t)get16(p + i * 2);
            line_fill(at, &s, &f);
            line_clip(at, &s, &clip, 0);
            if (y < clip.y0 || y > clip.y1) break;
            clip.y0 = clip.y1 = y;
            gem_polygon(&s, &clip, xy, count, &f);
            break;
        }
        case 14: {
            uint32_t contrl = la_l(at, LA_CONTRL);
            int16_t p[8];
            for (int i = 0; i < 8; ++i) p[i] = (int16_t)gem_w(at, ptsin + (uint32_t)i * 2);
            line_clip(at, &s, &clip, 0);
            gem_copy_raster(at, gem_l(at, contrl + 14), gem_l(at, contrl + 18), p, gem_w(at, intin), la_w(at, LA_COPYTRAN) != 0, gem_w(at, intin + 2), gem_w(at, intin + 4),
                            la_w(at, LA_CLIP) ? &clip : NULL);
            break;
        }
        case 15:
            line_fill(at, &s, &f);
            line_clip(at, &s, &clip, 0);
            gem_seed_fill(&s, &clip, gem_w(at, ptsin), gem_w(at, ptsin + 2), gem_w(at, intin) < 0 ? -1 : gem_pixel_of(s.planes, gem_w(at, intin)), &f);
            break;
        default: break;
    }
    return 1;
}

void gem_linea_create(xxemul_atari *at)
{
    for (unsigned i = 0; i < 16; ++i) {
        atari_poke(at, GEM_LINEA_CODE + i * 4, 2, 0xa000u + i);
        atari_poke(at, GEM_LINEA_CODE + i * 4 + 2, 2, 0x4e75);
        atari_poke(at, GEM_LINEA_TABLE + i * 4, 4, GEM_LINEA_CODE + i * 4);
    }
    /* Omikron BASIC finds the mouse variables through the address that the
     * routine of $A00A has in its code in a ROM: here it follows the rts. */
    atari_poke(at, GEM_FONT_TABLE + 20, 2, 0xa00a);
    atari_poke(at, GEM_FONT_TABLE + 22, 2, 0x4e75);
    atari_poke(at, GEM_FONT_TABLE + 24, 2, 0x4a78); /* tst.w M_HID_CT */
    atari_poke(at, GEM_FONT_TABLE + 26, 2, (uint32_t)(TOS_LINEA + LA_M_HID_CT));
    atari_poke(at, GEM_LINEA_TABLE + 10 * 4, 4, GEM_FONT_TABLE + 20);
    for (unsigned i = 0; i < 3; ++i) atari_poke(at, GEM_FONT_TABLE + i * 4, 4, TOS_FONTS + i * 88);
    atari_poke(at, GEM_FONT_TABLE + 12, 4, 0);
    atari_poke(at, GEM_FONT_TABLE + 16, 2, 0xffff); /* a solid pattern */
    la_pl(at, LA_CONTRL, GEM_VDI_ARRAYS);
    la_pl(at, LA_INTIN, GEM_VDI_ARRAYS + 0x40);
    la_pl(at, LA_PTSIN, GEM_VDI_ARRAYS + 0xc0);
    la_pl(at, LA_INTOUT, GEM_VDI_ARRAYS + 0x140);
    la_pl(at, LA_PTSOUT, GEM_VDI_ARRAYS + 0x1c0);
    la_pl(at, LA_CUR_WORK, GEM_VDI_ARRAYS + 0x1e0);
    la_pl(at, LA_PATPTR, GEM_FONT_TABLE + 16);
    la_pw(at, LA_LNMASK, 0xffff);
    la_pw(at, LA_COLBIT0, 1);
    la_pw(at, LA_LSTLIN, -1);
}
