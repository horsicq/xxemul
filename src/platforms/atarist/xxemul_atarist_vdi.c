/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The VDI of the built-in GEM: workstations, attributes, drawing and text on
 * the screen and on memory forms. */
#include "xxemul_atarist_gem.h"
#include <math.h>

typedef struct font_info {
    uint32_t data;
    int stride, w, h, top, ascent, half, descent, bottom, point;
} font_info;

/* The system fonts as the TOS made them. */
static const font_info fonts[3] = {{TOS_FONT6, 192, 6, 6, 4, 4, 3, 1, 1, 8}, {TOS_FONT8, 256, 8, 8, 6, 6, 4, 1, 1, 9}, {TOS_FONT16, 256, 8, 16, 13, 11, 8, 2, 2, 10}};

static int pixel_width(const xxemul_atari *at) { return at->tos->rez == 0 ? 338 : at->tos->rez == 1 ? 169 : 372; }

/* --- attributes -------------------------------------------------------------------- */

void gem_set_font(xxemul_atari *at, gem_attr *a, int font, int cell_h)
{
    (void)at;
    if (font < 0 || font > 2) font = 1;
    if (cell_h < 2) cell_h = 2;
    if (cell_h > 160) cell_h = 160;
    a->font = font;
    a->cell_h = cell_h;
    a->cell_w = fonts[font].w * cell_h / fonts[font].h;
    if (a->cell_w < 1) a->cell_w = 1;
}

void gem_attr_default(xxemul_atari *at, gem_attr *a)
{
    gem_surface s;
    int used = a->used, owner = a->owner;
    memset(a, 0, sizeof(*a));
    a->used = used;
    a->owner = owner;
    a->line_color = a->marker_color = a->text_color = a->fill_color = 1;
    a->line_type = a->line_width = 1;
    a->line_user = 0xffff;
    a->marker_type = 3;
    a->marker_height = 11;
    a->text_font = 1;
    gem_set_font(at, a, at->tos->rez == 2 ? 2 : 1, at->tos->rez == 2 ? 16 : 8);
    a->fill_perimeter = 1;
    a->fill_style = 1;
    for (int y = 0; y < 16; ++y) a->user_pattern[y] = (uint16_t)(y & 1 ? 0xaaaa : 0x5555);
    a->user_planes = 1;
    a->mode = 1;
    for (int i = 0; i < 5; ++i) a->input[i] = 1;
    if (gem_screen(at, &s)) gem_screen_clip(&s, &a->clip);
}

void gem_vdi_reset(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    for (int i = 0; i <= GEM_WORKSTATIONS; ++i) {
        if (i < 2) g->ws[i].used = 1;
        gem_attr_default(at, &g->ws[i]);
    }
    for (int i = 0; i < 16; ++i) {
        unsigned v = at->h.palette[gem_pixel_of(4, i) & 15];
        for (int k = 0; k < 3; ++k) g->requested[i][k] = (int16_t)(((v >> (8 - k * 4)) & 7) * 1000 / 7);
    }
}

/* The tables of v_opnwk and vq_extnd, which Line-A also shows. */
static void work_out(xxemul_atari *at, int16_t *intout, int16_t *ptsout)
{
    static const int16_t gdp[10] = {3, 0, 3, 3, 3, 0, 3, 0, 3, 2};
    gem_surface s;
    int planes = 1;
    memset(intout, 0, 45 * sizeof(int16_t));
    memset(ptsout, 0, 12 * sizeof(int16_t));
    if (gem_screen(at, &s)) {
        intout[0] = (int16_t)(s.w - 1);
        intout[1] = (int16_t)(s.h - 1);
        planes = s.planes;
    }
    intout[3] = (int16_t)pixel_width(at);
    intout[4] = 372;
    intout[5] = 3;
    intout[6] = 7;
    intout[8] = 6;
    intout[9] = 8;
    intout[10] = 1;
    intout[11] = 24;
    intout[12] = 12;
    intout[13] = (int16_t)gem_colors(planes);
    intout[14] = 10;
    for (int i = 0; i < 10; ++i) {
        intout[15 + i] = (int16_t)(i + 1);
        intout[25 + i] = gdp[i];
    }
    intout[35] = planes > 1;
    intout[36] = intout[37] = 1;
    intout[39] = planes > 1 ? 512 : 2;
    intout[40] = 2;
    intout[41] = intout[42] = intout[43] = 1;
    intout[44] = 2;
    ptsout[0] = 5;
    ptsout[1] = 4;
    ptsout[2] = 7;
    ptsout[3] = 13;
    ptsout[4] = 1;
    ptsout[6] = 40;
    ptsout[8] = 15;
    ptsout[9] = 11;
    ptsout[10] = 120;
    ptsout[11] = 88;
}

static void extended_out(xxemul_atari *at, int16_t *intout, int16_t *ptsout)
{
    gem_surface s;
    int planes = gem_screen(at, &s) ? s.planes : 1;
    memset(intout, 0, 45 * sizeof(int16_t));
    memset(ptsout, 0, 12 * sizeof(int16_t));
    intout[0] = 4;
    intout[1] = 1;
    intout[2] = 0x1f;
    intout[4] = (int16_t)planes;
    intout[5] = planes > 1;
    intout[6] = 1000;
    intout[7] = intout[8] = 1;
    intout[9] = 4;
    intout[10] = 2;
    intout[11] = 1;
    intout[14] = GEM_POINTS;
    intout[15] = -1;
    intout[16] = 2;
}

void gem_tables(xxemul_atari *at)
{
    int16_t intout[45], ptsout[12];
    const font_info *f = &fonts[at->tos->rez == 2 ? 2 : 1];
    work_out(at, intout, ptsout);
    for (int i = 0; i < 45; ++i) la_pw(at, LA_DEV_TAB + i * 2, intout[i]);
    for (int i = 0; i < 12; ++i) la_pw(at, LA_SIZ_TAB + i * 2, ptsout[i]);
    extended_out(at, intout, ptsout);
    for (int i = 0; i < 45; ++i) la_pw(at, LA_INQ_TAB + i * 2, intout[i]);
    la_pl(at, LA_DEF_FONT, TOS_FONTS + (at->tos->rez == 2 ? 176u : 88u));
    la_pl(at, LA_FONT_RING, TOS_FONTS);
    la_pl(at, LA_FONT_RING + 4, 0);
    la_pl(at, LA_FONT_RING + 8, 0);
    la_pl(at, LA_FONT_RING + 12, 0);
    la_pw(at, LA_FONT_COUNT, 1);
    la_pl(at, LA_V_FNT_AD, f->data);
    la_pl(at, LA_V_OFF_AD, TOS_OFFSETS);
    la_pw(at, LA_V_FNT_ND, 255);
    la_pw(at, LA_V_FNT_ST, 0);
    la_pw(at, LA_V_FNT_WD, f->stride);
}

/* --- text ---------------------------------------------------------------------------- */

static uint8_t *text_memory(xxemul_atari *at, size_t size)
{
    atari_gem *g = at->gem;
    if (size > g->text_capacity) {
        uint8_t *p = realloc(g->text_buffer, size);
        if (!p) return NULL;
        g->text_buffer = p;
        g->text_capacity = size;
    }
    return g->text_buffer;
}

static int glyph_bit(const uint8_t *ram, const font_info *f, int c, int x, int y)
{
    if (f->w == 8) return ram[f->data + (uint32_t)(y * 256 + c)] >> (7 - x) & 1;
    x += c * 6;
    return ram[f->data + (uint32_t)(y * 192 + (x >> 3))] >> (7 - (x & 7)) & 1;
}

/* A bitmap of one byte for each pixel goes to a surface in two colours. */
static void draw_bytes(xxemul_atari *at, const gem_surface *s, const gem_clip *c, int x, int y, const uint8_t *px, int w, int h, int fg, int bg, int mode)
{
    gem_surface m;
    int stride = ((w + 15) >> 4) * 2;
    uint8_t *packed;
    if (w < 1 || h < 1) return;
    packed = malloc((size_t)stride * (size_t)h);
    if (!packed) return;
    memset(packed, 0, (size_t)stride * (size_t)h);
    for (int r = 0; r < h; ++r)
        for (int i = 0; i < w; ++i)
            if (px[r * w + i]) packed[r * stride + (i >> 3)] |= (uint8_t)(0x80u >> (i & 7));
    m.mem = packed;
    m.w = w;
    m.h = h;
    m.planes = 1;
    m.stride = stride;
    gem_expand(&m, 0, 0, s, c, x, y, w, h, fg, bg, mode);
    free(packed);
    (void)at;
}

/* Effects, size and direction of a bitmap of text; then it is drawn so that
 * the point (ax, ay) of the upright bitmap lies at x, y. */
void gem_draw_text_bitmap(xxemul_atari *at, const gem_surface *s, const gem_clip *c, int x, int y, int ax, int ay, const uint8_t *source, int w, int h, int effects, int weight,
                          unsigned lite, unsigned skew, int underline, int out_w, int out_h, int rotation, int fg, int bg, int mode)
{
    int grow, bw, bh, ox = 0, oy = 0;
    uint8_t *a, *b;
    if (w < 1 || h < 1 || w > 8192 || h > 512) return;
    if (weight < 1 || weight > 8) weight = 1;
    grow = (effects & 1 ? weight : 0) + (effects & 4 ? h : 0);
    bw = w + grow + 2;
    bh = h + 2;
    a = calloc((size_t)bw, (size_t)bh);
    b = calloc((size_t)bw, (size_t)bh);
    if (!a || !b) goto done;
    for (int r = 0; r < h; ++r) memcpy(a + (r + 1) * bw + 1, source + r * w, (size_t)w);
    ox = oy = 1; /* where the cell begins in the working bitmap */
    if (effects & 1)
        for (int r = 1; r <= h; ++r)
            for (int i = bw - 1; i >= 1; --i)
                for (int k = 1; k <= weight && k <= i; ++k) a[r * bw + i] |= a[r * bw + i - k];
    if (effects & 2)
        for (int r = 1; r <= h; ++r) {
            unsigned mask = (lite << ((r - 1) & 15) | lite >> (16 - ((r - 1) & 15))) & 0xffffu;
            for (int i = 1; i < bw; ++i)
                if (!(mask >> (15 - ((i - 1) & 15)) & 1)) a[r * bw + i] = 0;
        }
    if (effects & 4) {
        int shift = 0;
        for (int r = h; r >= 1; --r) {
            if (shift) {
                memmove(a + r * bw + 1 + shift, a + r * bw + 1, (size_t)(bw - 1 - shift));
                memset(a + r * bw + 1, 0, (size_t)shift);
            }
            if (skew >> ((h - r) & 15) & 1 && shift < h) ++shift;
        }
    }
    if (effects & 8 && underline >= 0 && underline < h) memset(a + (underline + 1) * bw + 1, 1, (size_t)(w + (effects & 1 ? weight : 0)));
    if (effects & 16) {
        for (int r = 0; r < bh; ++r)
            for (int i = 0; i < bw; ++i) {
                int any = 0;
                for (int dy = -1; dy <= 1 && !any; ++dy)
                    for (int dx = -1; dx <= 1 && !any; ++dx)
                        if (r + dy >= 0 && r + dy < bh && i + dx >= 0 && i + dx < bw && a[(r + dy) * bw + i + dx]) any = 1;
                b[r * bw + i] = (uint8_t)(any && !a[r * bw + i]);
            }
        memcpy(a, b, (size_t)bw * (size_t)bh);
        ox = oy = 0;
    }
    /* the part that is drawn: the cell and what the effects added */
    {
        int cw = bw - ox - (effects & 16 ? 0 : 1), ch = bh - oy - (effects & 16 ? 0 : 1), tw, th;
        uint8_t *out;
        if (!(effects & 5)) cw = w + (effects & 16 ? 2 : 0);
        tw = out_w > 0 && out_w != w ? cw * out_w / w : cw;
        th = out_h > 0 && out_h != h ? ch * out_h / h : ch;
        if (tw < 1 || th < 1 || tw > 16384 || th > 1024) goto done;
        if (effects & 16) {
            ax += out_h > 0 ? out_h / h : 1;
            ay += out_h > 0 ? out_h / h : 1;
        }
        out = malloc((size_t)tw * (size_t)th);
        if (!out) goto done;
        if (rotation == 900 || rotation == 2700) {
            /* the bitmap is turned: its size is th x tw */
            for (int Y = 0; Y < tw; ++Y)
                for (int X = 0; X < th; ++X) {
                    int sx = rotation == 900 ? tw - 1 - Y : Y, sy = rotation == 900 ? X : th - 1 - X;
                    out[Y * th + X] = a[(oy + sy * ch / th) * bw + ox + sx * cw / tw];
                }
            if (rotation == 900) draw_bytes(at, s, c, x - ay, y - (tw - 1 - ax), out, th, tw, fg, bg, mode);
            else draw_bytes(at, s, c, x - (th - 1 - ay), y - ax, out, th, tw, fg, bg, mode);
        } else {
            for (int Y = 0; Y < th; ++Y)
                for (int X = 0; X < tw; ++X) {
                    int sx = rotation == 1800 ? tw - 1 - X : X, sy = rotation == 1800 ? th - 1 - Y : Y;
                    out[Y * tw + X] = a[(oy + sy * ch / th) * bw + ox + sx * cw / tw];
                }
            if (rotation == 1800) draw_bytes(at, s, c, x - (tw - 1 - ax), y - (th - 1 - ay), out, tw, th, fg, bg, mode);
            else draw_bytes(at, s, c, x - ax, y - ay, out, tw, th, fg, bg, mode);
        }
        free(out);
    }
done:
    free(a);
    free(b);
}

int gem_text_width(const gem_attr *a, int count) { return count * a->cell_w; }

static int vertical_offset(const gem_attr *a)
{
    const font_info *f = &fonts[a->font];
    int top = f->top, v;
    switch (a->text_v) {
        case 1: v = top - f->half; break;
        case 2: v = top - f->ascent; break;
        case 3: v = top + f->bottom; break;
        case 4: v = top + f->descent; break;
        case 5: v = 0; break;
        default: v = top; break;
    }
    return v * a->cell_h / f->h;
}

void gem_text(xxemul_atari *at, const gem_surface *s, const gem_clip *c, int x, int y, const uint8_t *text, int count, const gem_attr *a, const int *positions)
{
    const font_info *f = &fonts[a->font];
    const uint8_t *ram = at->e->region_data;
    int planes = s->planes, fg = gem_pixel_of(planes, a->text_color), width = count * a->cell_w, ax, ay = vertical_offset(a);
    if (count < 1) return;
    if (count > 1024) count = 1024;
    if (positions) width = positions[count];
    ax = a->text_h == 1 ? width / 2 : a->text_h == 2 ? width : 0;
    if (!a->text_effects && !a->text_rotation && a->cell_h == f->h && !positions && f->w == 8) { /* the usual case: the rows of the font as they are */
        gem_surface m;
        int stride = (count + 1) & ~1;
        uint8_t *rows = text_memory(at, (size_t)stride * (size_t)f->h);
        if (!rows) return;
        for (int r = 0; r < f->h; ++r) {
            const uint8_t *line = ram + f->data + (uint32_t)(r * 256);
            uint8_t *out = rows + r * stride;
            for (int i = 0; i < count; ++i) out[i] = line[text[i]];
            if (count & 1) out[count] = 0;
        }
        m.mem = rows;
        m.w = count * 8;
        m.h = f->h;
        m.planes = 1;
        m.stride = stride;
        gem_expand(&m, 0, 0, s, c, x - ax, y - ay, m.w, m.h, fg, a->mode == 4 ? fg : 0, a->mode);
        return;
    }
    {
        /* the upright bitmap before effects and scaling */
        int w = positions ? width * f->h / a->cell_h : count * f->w;
        uint8_t *px;
        if (w < count * f->w) w = count * f->w;
        if (w > 8192) return;
        px = calloc((size_t)w, (size_t)f->h);
        if (!px) return;
        for (int i = 0; i < count; ++i) {
            int left = positions ? positions[i] * f->h / a->cell_h : i * f->w;
            if (left < 0 || left + f->w > w) continue;
            for (int r = 0; r < f->h; ++r)
                for (int k = 0; k < f->w; ++k)
                    if (glyph_bit(ram, f, text[i], k, r)) px[r * w + left + k] = 1;
        }
        gem_draw_text_bitmap(at, s, c, x, y, ax, ay, px, w, f->h, a->text_effects & 0x1f, 1, 0x5555, 0x5555, f->top + 1 < f->h ? f->top + 1 : f->h - 1,
                             w * a->cell_h / f->h, a->cell_h, a->text_rotation, fg, a->mode == 4 ? fg : 0, a->mode);
        free(px);
    }
}

/* --- curves and wide lines ----------------------------------------------------------------- */

/* The points of an arc of an ellipse, counter-clockwise from begin to end in
 * tenths of a degree; a pie also gets the centre. */
void gem_ellipse_points(int cx, int cy, int rx, int ry, int begin, int end, int16_t *xy, int *count, int pie)
{
    int steps, n = 0, big = rx > ry ? rx : ry;
    double from, span;
    begin %= 3600;
    end %= 3600;
    if (begin < 0) begin += 3600;
    if (end < 0) end += 3600;
    if (end <= begin) end += 3600;
    from = begin * 3.14159265358979 / 1800.0;
    span = (end - begin) * 3.14159265358979 / 1800.0;
    steps = big < 8 ? 16 : big < 32 ? 32 : big < 128 ? 64 : 120;
    steps = steps * (end - begin) / 3600;
    if (steps < 4) steps = 4;
    for (int i = 0; i <= steps; ++i) {
        double angle = from + span * i / steps;
        xy[n * 2] = (int16_t)(cx + (int)floor(cos(angle) * rx + 0.5));
        xy[n * 2 + 1] = (int16_t)(cy - (int)floor(sin(angle) * ry + 0.5));
        ++n;
    }
    if (pie) {
        xy[n * 2] = (int16_t)cx;
        xy[n * 2 + 1] = (int16_t)cy;
        ++n;
    }
    *count = n;
}

static const uint16_t line_styles[6] = {0xffff, 0xfff0, 0xc0c0, 0xff18, 0xff00, 0xf191};

static uint16_t line_mask(const gem_attr *a)
{
    return a->line_type == 7 ? a->line_user : a->line_type >= 1 && a->line_type <= 6 ? line_styles[a->line_type - 1] : 0xffff;
}

static void arrow_head(xxemul_atari *at, const gem_surface *s, const gem_clip *c, const gem_attr *a, int x, int y, int from_x, int from_y, const gem_fill *f)
{
    double dx = x - from_x, dy = y - from_y, length = sqrt(dx * dx + dy * dy), size = a->line_width > 1 ? a->line_width * 3.0 : 8.0, aspect = pixel_width(at) / 372.0;
    int16_t p[6];
    if (length < 1.0) return;
    dx /= length;
    dy /= length;
    p[0] = (int16_t)x;
    p[1] = (int16_t)y;
    p[2] = (int16_t)(x - dx * size - dy * size / 2.5);
    p[3] = (int16_t)(y - (dy * size - dx * size / 2.5) * aspect);
    p[4] = (int16_t)(x - dx * size + dy * size / 2.5);
    p[5] = (int16_t)(y - (dy * size + dx * size / 2.5) * aspect);
    gem_polygon(s, c, p, 3, f);
    {
        uint16_t style = 0xffff;
        for (int i = 0; i < 3; ++i) gem_line(s, c, p[i * 2], p[i * 2 + 1], p[(i + 1) % 3 * 2], p[(i + 1) % 3 * 2 + 1], f->color, f->mode, &style, 1);
    }
}

static void polyline(xxemul_atari *at, const gem_surface *s, const gem_clip *c, const gem_attr *a, const int16_t *xy, int count)
{
    int color = gem_pixel_of(s->planes, a->line_color);
    gem_fill f;
    if (count < 2) return;
    gem_solid(&f, color, a->mode);
    if (a->line_width <= 1) {
        uint16_t style = line_mask(a);
        for (int i = 0; i + 1 < count; ++i)
            gem_line(s, c, xy[i * 2], xy[i * 2 + 1], xy[i * 2 + 2], xy[i * 2 + 3], color, a->mode, &style, a->mode != 3 || i + 2 == count);
    } else {
        double half = a->line_width / 2.0, aspect = pixel_width(at) / 372.0;
        int16_t round[(120 + 2) * 2];
        int n, rx = a->line_width / 2, ry = (int)(half * aspect);
        for (int i = 0; i + 1 < count; ++i) {
            double dx = xy[i * 2 + 2] - xy[i * 2], dy = xy[i * 2 + 3] - xy[i * 2 + 1], length = sqrt(dx * dx + dy * dy), nx, ny;
            int16_t q[8];
            if (length < 0.5) continue;
            nx = -dy / length * half;
            ny = dx / length * half * aspect;
            q[0] = (int16_t)floor(xy[i * 2] + nx + 0.5);
            q[1] = (int16_t)floor(xy[i * 2 + 1] + ny + 0.5);
            q[2] = (int16_t)floor(xy[i * 2 + 2] + nx + 0.5);
            q[3] = (int16_t)floor(xy[i * 2 + 3] + ny + 0.5);
            q[4] = (int16_t)floor(xy[i * 2 + 2] - nx + 0.5);
            q[5] = (int16_t)floor(xy[i * 2 + 3] - ny + 0.5);
            q[6] = (int16_t)floor(xy[i * 2] - nx + 0.5);
            q[7] = (int16_t)floor(xy[i * 2 + 1] - ny + 0.5);
            gem_polygon(s, c, q, 4, &f);
            for (int k = 0; k < 4; ++k) gem_line(s, c, q[k * 2], q[k * 2 + 1], q[(k + 1) % 4 * 2], q[(k + 1) % 4 * 2 + 1], color, a->mode, NULL, 1);
        }
        for (int i = 0; i < count; ++i) { /* round joints, and round ends when asked for */
            int end = i == 0 || i == count - 1;
            if (end && (i == 0 ? a->line_begin : a->line_end) != 2) continue;
            gem_ellipse_points(xy[i * 2], xy[i * 2 + 1], rx, ry, 0, 3600, round, &n, 0);
            gem_polygon(s, c, round, n, &f);
        }
    }
    if (a->line_begin == 1) arrow_head(at, s, c, a, xy[0], xy[1], xy[2], xy[3], &f);
    if (a->line_end == 1) arrow_head(at, s, c, a, xy[count * 2 - 2], xy[count * 2 - 1], xy[count * 2 - 4], xy[count * 2 - 3], &f);
}

static void fill_attributes(const gem_surface *s, const gem_attr *a, gem_fill *f)
{
    gem_pattern(f, a->fill_interior, a->fill_style, gem_pixel_of(s->planes, a->fill_color), a->mode, a, s->planes);
}

static void perimeter(const gem_surface *s, const gem_clip *c, const gem_attr *a, const int16_t *xy, int count)
{
    int color = gem_pixel_of(s->planes, a->fill_color);
    for (int i = 0; i < count; ++i) {
        int j = i + 1 == count ? 0 : i + 1;
        gem_line(s, c, xy[i * 2], xy[i * 2 + 1], xy[j * 2], xy[j * 2 + 1], color, a->mode, NULL, a->mode != 3);
    }
}

static void fill_area(const gem_surface *s, const gem_clip *c, const gem_attr *a, const int16_t *xy, int count, int outline)
{
    gem_fill f;
    fill_attributes(s, a, &f);
    gem_polygon(s, c, xy, count, &f);
    if (outline) perimeter(s, c, a, xy, count);
    else if (count >= 2) { /* the edges belong to the area */
        for (int i = 0; i < count; ++i) {
            int j = i + 1 == count ? 0 : i + 1;
            if (xy[i * 2 + 1] == xy[j * 2 + 1]) gem_fill_rect(s, c, xy[i * 2], xy[i * 2 + 1], xy[j * 2], xy[j * 2 + 1], &f);
        }
    }
}

static void marker(xxemul_atari *at, const gem_surface *s, const gem_clip *c, const gem_attr *a, int x, int y)
{
    static const int8_t shapes[6][12] = {{0}, {-1, 0, 1, 0, 0, -1, 0, 1}, {-1, 0, 1, 0, 0, -1, 0, 1, -1, -1, 1, 1}, {-1, -1, 1, -1, 1, 1, -1, 1}, {-1, -1, 1, 1, -1, 1, 1, -1}, {0, -1, 1, 0, 0, 1, -1, 0}};
    int color = gem_pixel_of(s->planes, a->marker_color), type = a->marker_type, hh = (a->marker_height + 2) / 4, hw = (hh * 450 + pixel_width(at) - 1) / pixel_width(at);
    const int8_t *p;
    if (type < 1 || type > 6) type = 3;
    p = shapes[type - 1];
    if (type == 1) {
        gem_plot(s, c, x, y, color, a->mode, 1);
        return;
    }
    { /* the plus and the asterisk are narrow, the diamond is the largest: in quarters of the size */
        static const uint8_t wide[6] = {0, 2, 2, 4, 4, 6}, high[6] = {0, 3, 4, 4, 4, 6};
        hw = hw * wide[type - 1] / 4;
        hh = hh * high[type - 1] / 4;
    }
#define MX(i) (x + p[i] * hw)
#define MY(i) (y + p[i] * hh)
    if (type == 4 || type == 6) {
        for (int i = 0; i < 4; ++i) gem_line(s, c, MX(i * 2), MY(i * 2 + 1), MX((i + 1) % 4 * 2), MY((i + 1) % 4 * 2 + 1), color, a->mode, NULL, 1);
    } else {
        gem_line(s, c, MX(0), MY(1), MX(2), MY(3), color, a->mode, NULL, 1);
        gem_line(s, c, MX(4), MY(5), MX(6), MY(7), color, a->mode, NULL, 1);
        if (type == 3) {
            gem_line(s, c, MX(8), MY(9), MX(10), MY(11), color, a->mode, NULL, 1);
            gem_line(s, c, x - hw, y + hh, x + hw, y - hh, color, a->mode, NULL, 1);
        }
    }
#undef MX
#undef MY
}

static int rounded_box(xxemul_atari *at, const int16_t *p, int16_t *xy)
{
    int x0 = p[0] < p[2] ? p[0] : p[2], x1 = p[0] < p[2] ? p[2] : p[0], y0 = p[1] < p[3] ? p[1] : p[3], y1 = p[1] < p[3] ? p[3] : p[1];
    int rx = la_w(at, LA_V_REZ_HZ) / 64, ry, n = 0, count;
    if (rx > (x1 - x0) / 2) rx = (x1 - x0) / 2;
    ry = rx * pixel_width(at) / 372;
    if (ry > (y1 - y0) / 2) ry = (y1 - y0) / 2;
    gem_ellipse_points(x1 - rx, y0 + ry, rx, ry, 0, 900, xy + n * 2, &count, 0);
    n += count;
    gem_ellipse_points(x0 + rx, y0 + ry, rx, ry, 900, 1800, xy + n * 2, &count, 0);
    n += count;
    gem_ellipse_points(x0 + rx, y1 - ry, rx, ry, 1800, 2700, xy + n * 2, &count, 0);
    n += count;
    gem_ellipse_points(x1 - rx, y1 - ry, rx, ry, 2700, 3600, xy + n * 2, &count, 0);
    n += count;
    xy[n * 2] = xy[0];
    xy[n * 2 + 1] = xy[1];
    return n + 1;
}

/* --- memory forms ------------------------------------------------------------------------------ */

/* 1: a form in memory, 2: the screen, 0: not usable. */
static int form_surface(xxemul_atari *at, uint32_t mfdb, gem_surface *s)
{
    uint32_t address;
    int w, h, words, planes;
    if (!atari_memory(at, mfdb, 20, 0)) return 0;
    address = gem_l(at, mfdb);
    if (!address) return gem_screen(at, s) ? 2 : 0;
    w = gem_w(at, mfdb + 4);
    h = gem_w(at, mfdb + 6);
    words = gem_w(at, mfdb + 8);
    planes = gem_w(at, mfdb + 12);
    if (planes < 1 || planes > 8 || words < 1 || words > 2048 || h < 1 || h > 4096) return 0;
    if (w < 1 || w > words * 16) w = words * 16;
    s->w = w;
    s->h = h;
    s->planes = planes;
    s->stride = words * 2 * planes;
    s->mem = atari_memory(at, address, (uint32_t)(s->stride * h), 1);
    return s->mem != NULL;
}

/* vro_cpyfm and vrt_cpyfm, also for Line-A. */
void gem_copy_raster(xxemul_atari *at, uint32_t source, uint32_t target, const int16_t *p, int mode, int transparent, int fg, int bg, const gem_clip *clip)
{
    gem_surface src, dst;
    int from = form_surface(at, source, &src), to = form_surface(at, target, &dst);
    int sx = p[0] < p[2] ? p[0] : p[2], sy = p[1] < p[3] ? p[1] : p[3], dx = p[4] < p[6] ? p[4] : p[6], dy = p[5] < p[7] ? p[5] : p[7];
    int w = (p[0] < p[2] ? p[2] - p[0] : p[0] - p[2]) + 1, h = (p[1] < p[3] ? p[3] - p[1] : p[1] - p[3]) + 1;
    if (!from || !to) return;
    if (to != 2) clip = NULL;
    if (transparent) gem_expand(&src, sx, sy, &dst, clip, dx, dy, w, h, gem_pixel_of(dst.planes, fg), gem_pixel_of(dst.planes, bg), mode);
    else gem_blit(&src, sx, sy, &dst, clip, dx, dy, w, h, mode);
}

static void transform_form(xxemul_atari *at, uint32_t source, uint32_t target)
{
    uint32_t from, to;
    int h, words, planes, standard;
    size_t plane_bytes, size;
    uint8_t *in, *out, *copy;
    if (!atari_memory(at, source, 20, 0) || !atari_memory(at, target, 20, 1)) return;
    from = gem_l(at, source);
    to = gem_l(at, target);
    h = gem_w(at, source + 6);
    words = gem_w(at, source + 8);
    planes = gem_w(at, source + 12);
    standard = gem_w(at, source + 10);
    gem_pw(at, target + 10, !standard);
    if (planes < 1 || planes > 8 || words < 1 || words > 2048 || h < 1 || h > 4096) return;
    plane_bytes = (size_t)words * 2 * (size_t)h;
    size = plane_bytes * (size_t)planes;
    in = atari_memory(at, from, (uint32_t)size, 0);
    out = atari_memory(at, to, (uint32_t)size, 1);
    if (!in || !out) return;
    if (planes == 1) {
        if (in != out) memmove(out, in, size);
        return;
    }
    copy = malloc(size);
    if (!copy) return;
    memcpy(copy, in, size);
    for (int p = 0; p < planes; ++p)
        for (size_t i = 0; i < plane_bytes; i += 2) {
            size_t together = (i / 2 * (size_t)planes + (size_t)p) * 2, apart = (size_t)p * plane_bytes + i;
            if (standard) memcpy(out + together, copy + apart, 2);
            else memcpy(out + apart, copy + together, 2);
        }
    free(copy);
}

/* --- the call ------------------------------------------------------------------------------------- */

static void console_text(xxemul_atari *at, const char *text)
{
    while (*text) tos_console_byte(at, (uint8_t)*text++);
}

static int escape(xxemul_atari *at, int function, const int16_t *intin, int count, int16_t *intout, int *n_intout)
{
    atari_gem *g = at->gem;
    static const char *const simple[] = {"\033A", "\033B", "\033C", "\033D", "\033H", "\033J", "\033K"};
    switch (function) {
        case 1:
            intout[0] = 25;
            intout[1] = (int16_t)(la_w(at, LA_V_CEL_MX) + 1);
            *n_intout = 2;
            break;
        case 2: /* back to graphics */
            g->alpha = 0;
            at->tos->cursor_shown = 0;
            console_text(at, "\033E");
            break;
        case 3: /* text with a cursor */
            g->alpha = 1;
            console_text(at, "\033E");
            at->tos->cursor_shown = 1;
            break;
        case 4: case 5: case 6: case 7: case 8: case 9: case 10: console_text(at, simple[function - 4]); break;
        case 11: {
            char sequence[5] = {27, 'Y', 0, 0, 0};
            sequence[2] = (char)(32 + (intin[0] < 1 ? 0 : intin[0] > 25 ? 24 : intin[0] - 1));
            sequence[3] = (char)(32 + (intin[1] < 1 ? 0 : intin[1] > 80 ? 79 : intin[1] - 1));
            console_text(at, sequence);
            break;
        }
        case 12:
            for (int i = 0; i < count; ++i) tos_console_byte(at, (uint8_t)intin[i]);
            break;
        case 13: console_text(at, "\033p"); break;
        case 14: console_text(at, "\033q"); break;
        case 15:
            intout[0] = (int16_t)(at->tos->cursor_y + 1);
            intout[1] = (int16_t)(at->tos->cursor_x + 1);
            *n_intout = 2;
            break;
        case 16:
            intout[0] = 1;
            *n_intout = 1;
            break;
        case 18: return 18;
        case 19: return 19;
        default: break;
    }
    return 0;
}

#define LONG(i) (((uint32_t)(uint16_t)contrl[i] << 16) | (uint16_t)contrl[(i) + 1])

static int rgb_level(int value) { return value <= 0 ? 0 : value >= 1000 ? 7 : (value * 7 + 500) / 1000; }

int gem_vdi(xxemul_atari *at, uint32_t pb)
{
    atari_gem *g = at->gem;
    uint32_t contrl_a = gem_l(at, pb), intin_a = gem_l(at, pb + 4), ptsin_a = gem_l(at, pb + 8), intout_a = gem_l(at, pb + 12), ptsout_a = gem_l(at, pb + 16);
    int16_t contrl[12], *intin = g->intin, *ptsin = g->ptsin, *intout = g->intout, *ptsout = g->ptsout;
    int n_ptsin, n_intin, n_intout = 0, n_ptsout = 0, opcode, handle, draws;
    gem_attr *a;
    gem_surface s;
    gem_clip clip;
    const uint8_t *p;
    if (!atari_memory(at, contrl_a, 24, 1)) return 1;
    for (int i = 0; i < 12; ++i) contrl[i] = (int16_t)gem_w(at, contrl_a + (uint32_t)i * 2);
    opcode = contrl[0];
    n_ptsin = contrl[1] < 0 ? 0 : contrl[1] > GEM_POINTS ? GEM_POINTS : contrl[1];
    n_intin = contrl[3] < 0 ? 0 : contrl[3] > GEM_INTIN ? GEM_INTIN : contrl[3];
    p = atari_memory(at, intin_a, (uint32_t)n_intin * 2, 0);
    if (!p) n_intin = 0;
    for (int i = 0; i < n_intin; ++i) intin[i] = (int16_t)get16(p + i * 2);
    for (int i = n_intin; i < 64; ++i) intin[i] = 0;
    p = atari_memory(at, ptsin_a, (uint32_t)n_ptsin * 4, 0);
    if (!p) n_ptsin = 0;
    for (int i = 0; i < n_ptsin * 2; ++i) ptsin[i] = (int16_t)get16(p + i * 2);
    for (int i = n_ptsin * 2; i < 16; ++i) ptsin[i] = 0;
    handle = contrl[6];
    a = &g->ws[handle >= 1 && handle <= GEM_WORKSTATIONS && g->ws[handle].used ? handle : 1];
    la_pl(at, LA_CONTRL, contrl_a);
    la_pl(at, LA_INTIN, intin_a);
    la_pl(at, LA_PTSIN, ptsin_a);
    la_pl(at, LA_INTOUT, intout_a);
    la_pl(at, LA_PTSOUT, ptsout_a);
    if (!gem_screen(at, &s)) return 1;
    gem_screen_clip(&s, &clip);
    if (a->clipping) gem_clip_and(&clip, &a->clip);
    draws = (opcode >= 1 && opcode <= 11) || opcode == 103 || opcode == 105 || opcode == 109 || opcode == 114 || opcode == 121;
    if (draws) gem_cursor_hide(at);
    switch (opcode) {
        case 1:   /* v_opnwk */
        case 100: /* v_opnvwk */
            if (opcode == 1) {
                gem_fill f;
                gem_solid(&f, 0, 1);
                gem_fill_rect(&s, NULL, 0, 0, s.w - 1, s.h - 1, &f);
                handle = 1;
            } else {
                for (handle = 2; handle <= GEM_WORKSTATIONS && g->ws[handle].used; ++handle) {}
                if (handle > GEM_WORKSTATIONS) {
                    contrl[6] = 0;
                    break;
                }
            }
            a = &g->ws[handle];
            a->used = 1;
            a->owner = at->tos->current;
            gem_attr_default(at, a);
            if (n_intin >= 10) {
                a->line_type = intin[1] >= 1 && intin[1] <= 7 ? intin[1] : 1;
                a->line_color = intin[2];
                a->marker_type = intin[3] >= 1 && intin[3] <= 6 ? intin[3] : 3;
                a->marker_color = intin[4];
                a->text_color = intin[6];
                a->fill_interior = intin[7] >= 0 && intin[7] <= 4 ? intin[7] : 0;
                a->fill_style = intin[8] >= 1 ? intin[8] : 1;
                a->fill_color = intin[9];
            }
            contrl[6] = (int16_t)handle;
            work_out(at, intout, ptsout);
            n_intout = 45;
            n_ptsout = 6;
            break;
        case 2: break;
        case 101:
            if (handle >= 2 && handle <= GEM_WORKSTATIONS) g->ws[handle].used = 0;
            break;
        case 3: {
            gem_fill f;
            gem_solid(&f, 0, 1);
            gem_fill_rect(&s, NULL, 0, 0, s.w - 1, s.h - 1, &f);
            break;
        }
        case 4: break;
        case 5: {
            int special = escape(at, contrl[5], intin, n_intin, intout, &n_intout);
            if (special == 18) { /* v_dspcur */
                la_pw(at, LA_GCURX, ptsin[0]);
                la_pw(at, LA_GCURY, ptsin[1]);
                gem_show_mouse(at, 1);
            } else if (special == 19) gem_hide_mouse(at);
            break;
        }
        case 6: polyline(at, &s, &clip, a, ptsin, n_ptsin); break;
        case 7:
            for (int i = 0; i < n_ptsin; ++i) marker(at, &s, &clip, a, ptsin[i * 2], ptsin[i * 2 + 1]);
            break;
        case 8: {
            uint8_t text[GEM_INTIN];
            for (int i = 0; i < n_intin; ++i) text[i] = (uint8_t)intin[i];
            gem_text(at, &s, &clip, ptsin[0], ptsin[1], text, n_intin, a, NULL);
            break;
        }
        case 9: fill_area(&s, &clip, a, ptsin, n_ptsin, a->fill_perimeter); break;
        case 10: { /* v_cellarray: rectangles of colours */
            int columns = contrl[7], rows = contrl[9], x0 = ptsin[0], y0 = ptsin[1], w = ptsin[2] - ptsin[0] + 1, h = ptsin[3] - ptsin[1] + 1;
            if (h < 0) {
                y0 = ptsin[3];
                h = ptsin[1] - ptsin[3] + 1;
            }
            if (columns < 1 || rows < 1 || columns > 256 || rows > 256 || w < 1) break;
            for (int r = 0; r < rows; ++r)
                for (int k = 0; k < columns; ++k) {
                    gem_fill f;
                    int index = r * columns + k;
                    if (index >= n_intin) break;
                    gem_solid(&f, gem_pixel_of(s.planes, intin[index]), contrl[10] >= 1 && contrl[10] <= 4 ? contrl[10] : 1);
                    gem_fill_rect(&s, &clip, x0 + k * w / columns, y0 + r * h / rows, x0 + (k + 1) * w / columns - 1, y0 + (r + 1) * h / rows - 1, &f);
                }
            break;
        }
        case 11: {
            int16_t xy[(4 * 122 + 4) * 2];
            int count = 0, ry;
            switch (contrl[5]) {
                case 1: { /* v_bar */
                    gem_fill f;
                    fill_attributes(&s, a, &f);
                    gem_fill_rect(&s, &clip, ptsin[0], ptsin[1], ptsin[2], ptsin[3], &f);
                    if (a->fill_perimeter) {
                        int16_t box[8] = {ptsin[0], ptsin[1], ptsin[2], ptsin[1], ptsin[2], ptsin[3], ptsin[0], ptsin[3]};
                        perimeter(&s, &clip, a, box, 4);
                    }
                    break;
                }
                case 2: case 3: /* v_arc, v_pieslice */
                    ry = ptsin[6] * pixel_width(at) / 372;
                    gem_ellipse_points(ptsin[0], ptsin[1], ptsin[6], ry, intin[0], intin[1], xy, &count, contrl[5] == 3);
                    if (contrl[5] == 2) polyline(at, &s, &clip, a, xy, count);
                    else fill_area(&s, &clip, a, xy, count, a->fill_perimeter);
                    break;
                case 4: /* v_circle */
                    ry = ptsin[4] * pixel_width(at) / 372;
                    gem_ellipse_points(ptsin[0], ptsin[1], ptsin[4], ry, 0, 3600, xy, &count, 0);
                    fill_area(&s, &clip, a, xy, count, a->fill_perimeter);
                    break;
                case 5: /* v_ellipse */
                    gem_ellipse_points(ptsin[0], ptsin[1], ptsin[2], ptsin[3], 0, 3600, xy, &count, 0);
                    fill_area(&s, &clip, a, xy, count, a->fill_perimeter);
                    break;
                case 6: case 7: /* v_ellarc, v_ellpie */
                    gem_ellipse_points(ptsin[0], ptsin[1], ptsin[2], ptsin[3], intin[0], intin[1], xy, &count, contrl[5] == 7);
                    if (contrl[5] == 6) polyline(at, &s, &clip, a, xy, count);
                    else fill_area(&s, &clip, a, xy, count, a->fill_perimeter);
                    break;
                case 8: /* v_rbox */
                    count = rounded_box(at, ptsin, xy);
                    polyline(at, &s, &clip, a, xy, count);
                    break;
                case 9: /* v_rfbox */
                    count = rounded_box(at, ptsin, xy);
                    fill_area(&s, &clip, a, xy, count - 1, a->fill_perimeter);
                    break;
                case 10: { /* v_justified */
                    uint8_t text[GEM_INTIN];
                    int positions[GEM_INTIN + 1], n = n_intin - 2, spaces = 0, natural, extra, x = 0, gaps, each;
                    if (n < 1) break;
                    for (int i = 0; i < n; ++i) {
                        text[i] = (uint8_t)intin[i + 2];
                        spaces += text[i] == ' ';
                    }
                    natural = n * a->cell_w;
                    extra = ptsin[2] - natural;
                    /* every character gets the same share when the characters may be spread; what is left, or
                     * all of it when only the words may be spread, goes to the spaces */
                    each = intin[1] ? extra / n : 0;
                    extra -= each * n;
                    gaps = intin[0] && spaces ? spaces : intin[1] ? n : 0;
                    for (int i = 0, used = 0; i < n; ++i) {
                        positions[i] = x;
                        x += a->cell_w + each;
                        if (gaps && (intin[0] && spaces ? text[i] == ' ' : 1)) {
                            ++used;
                            x += extra * used / gaps - extra * (used - 1) / gaps;
                        }
                    }
                    positions[n] = gaps ? ptsin[2] : natural;
                    if (positions[n] < 1) break;
                    gem_text(at, &s, &clip, ptsin[0], ptsin[1], text, n, a, positions);
                    break;
                }
                default: break;
            }
            break;
        }
        case 12: { /* vst_height */
            int font = 0, top;
            for (int i = 0; i < 3; ++i)
                if (fonts[i].top <= ptsin[1]) font = i;
            top = ptsin[1] < fonts[0].top ? fonts[0].top : ptsin[1];
            if (top > 2 * fonts[font].top) top = 2 * fonts[font].top; /* a font is doubled at most */
            gem_set_font(at, a, font, top == fonts[font].top ? fonts[font].h : fonts[font].h * top / fonts[font].top);
            goto text_size;
        }
        case 107: { /* vst_point: the sizes of the fonts and their doubles */
            static const uint8_t sizes[6][3] = {{8, 0, 1}, {9, 1, 1}, {10, 2, 1}, {16, 0, 2}, {18, 1, 2}, {20, 2, 2}};
            int best = 0;
            for (int i = 0; i < 6; ++i)
                if (sizes[i][0] <= intin[0]) best = i;
            gem_set_font(at, a, sizes[best][1], fonts[sizes[best][1]].h * sizes[best][2]);
            intout[0] = sizes[best][0];
            n_intout = 1;
            goto text_size;
        }
        text_size:
            ptsout[0] = (int16_t)(a->cell_w - a->cell_h / fonts[a->font].h);
            ptsout[1] = (int16_t)(fonts[a->font].top * a->cell_h / fonts[a->font].h);
            ptsout[2] = (int16_t)a->cell_w;
            ptsout[3] = (int16_t)a->cell_h;
            n_ptsout = 2;
            break;
        case 13:
            a->text_rotation = ((intin[0] % 3600 + 3600 + 450) % 3600) / 900 * 900;
            intout[0] = (int16_t)a->text_rotation;
            n_intout = 1;
            break;
        case 14: {
            int index = intin[0], pixel;
            if (index < 0 || index >= gem_colors(s.planes)) break;
            for (int k = 0; k < 3; ++k) g->requested[index][k] = intin[1 + k];
            pixel = gem_pixel_of(s.planes, index);
            if (s.planes == 1) {
                if (index == 0) at->h.palette[0] = (uint16_t)(intin[1] + intin[2] + intin[3] >= 1500 ? 0x777 : 0x776);
            } else at->h.palette[pixel] = (uint16_t)(rgb_level(intin[1]) << 8 | rgb_level(intin[2]) << 4 | rgb_level(intin[3]));
            break;
        }
        case 15:
            a->line_type = intin[0] >= 1 && intin[0] <= 7 ? intin[0] : 1;
            intout[0] = (int16_t)a->line_type;
            n_intout = 1;
            break;
        case 16:
            a->line_width = ptsin[0] < 1 ? 1 : ptsin[0] > 40 ? 39 : ptsin[0] | 1;
            ptsout[0] = (int16_t)a->line_width;
            ptsout[1] = 0;
            n_ptsout = 1;
            break;
        case 17: intout[0] = (int16_t)(a->line_color = intin[0] >= 0 && intin[0] < gem_colors(s.planes) ? intin[0] : 1); n_intout = 1; break;
        case 18: intout[0] = (int16_t)(a->marker_type = intin[0] >= 1 && intin[0] <= 6 ? intin[0] : 3); n_intout = 1; break;
        case 19:
            a->marker_height = ptsin[1] < 11 ? 11 : ptsin[1] > 88 ? 88 : ptsin[1] / 11 * 11;
            ptsout[0] = (int16_t)(a->marker_height * 15 / 11);
            ptsout[1] = (int16_t)a->marker_height;
            n_ptsout = 1;
            break;
        case 20: intout[0] = (int16_t)(a->marker_color = intin[0] >= 0 && intin[0] < gem_colors(s.planes) ? intin[0] : 1); n_intout = 1; break;
        case 21: intout[0] = 1; n_intout = 1; break;
        case 22: intout[0] = (int16_t)(a->text_color = intin[0] >= 0 && intin[0] < gem_colors(s.planes) ? intin[0] : 1); n_intout = 1; break;
        case 23: intout[0] = (int16_t)(a->fill_interior = intin[0] >= 0 && intin[0] <= 4 ? intin[0] : 0); n_intout = 1; break;
        case 24:
            a->fill_style = intin[0] >= 1 && intin[0] <= (a->fill_interior == 3 ? 12 : 24) ? intin[0] : 1;
            intout[0] = (int16_t)a->fill_style;
            n_intout = 1;
            break;
        case 25: intout[0] = (int16_t)(a->fill_color = intin[0] >= 0 && intin[0] < gem_colors(s.planes) ? intin[0] : 1); n_intout = 1; break;
        case 26: {
            int index = intin[0];
            n_intout = 4;
            if (index < 0 || index >= gem_colors(s.planes)) {
                intout[0] = -1;
                break;
            }
            intout[0] = (int16_t)index;
            if (!intin[1]) memcpy(intout + 1, g->requested[index], 3 * sizeof(int16_t));
            else if (s.planes == 1) intout[1] = intout[2] = intout[3] = (int16_t)(((at->h.palette[0] & 1) != 0) == (index == 0) ? 1000 : 0);
            else {
                unsigned v = at->h.palette[gem_pixel_of(s.planes, index)];
                for (int k = 0; k < 3; ++k) intout[1 + k] = (int16_t)(((v >> (8 - k * 4)) & 7) * 1000 / 7);
            }
            break;
        }
        case 27: break;
        case 28: /* locator */
            ptsout[0] = (int16_t)la_w(at, LA_GCURX);
            ptsout[1] = (int16_t)la_w(at, LA_GCURY);
            n_ptsout = 1;
            if (a->input[1] == 1) { /* request: a key or a button ends it */
                uint32_t key;
                if (la_w(at, LA_MOUSE_BT) & 3) intout[0] = (int16_t)(la_w(at, LA_MOUSE_BT) & 1 ? 0x20 : 0x21);
                else if (tos_key_read(at, &key)) intout[0] = (int16_t)(key & 0xff);
                else {
                    gem_cursor_show(at);
                    return tos_wait(at, 2);
                }
                n_intout = 1;
            } else {
                uint32_t key;
                if (la_w(at, LA_MOUSE_BT) & 3) {
                    intout[0] = (int16_t)(la_w(at, LA_MOUSE_BT) & 1 ? 0x20 : 0x21);
                    n_intout = 1;
                } else if (tos_key_read(at, &key)) {
                    intout[0] = (int16_t)(key & 0xff);
                    n_intout = 1;
                }
            }
            break;
        case 29:
            intout[0] = intin[0];
            intout[1] = 0;
            n_intout = a->input[2] == 1 ? 2 : 0;
            break;
        case 30:
            intout[0] = 1;
            n_intout = a->input[3] == 1 ? 1 : 0;
            break;
        case 31: { /* string: in request mode a line, else the keys that wait */
            int limit = intin[0] < 0 ? -intin[0] : intin[0], codes = intin[0] < 0;
            uint32_t key;
            if (limit > 255) limit = 255;
            if (a->input[4] == 1) {
                if (!tos_key_wait(at, &key)) {
                    gem_cursor_show(at);
                    return 2;
                }
                intout[0] = (int16_t)(codes ? ((key >> 8) & 0xff00) | (key & 0xff) : key & 0xff);
                n_intout = 1;
            } else
                while (n_intout < limit && tos_key_read(at, &key)) intout[n_intout++] = (int16_t)(codes ? ((key >> 8) & 0xff00) | (key & 0xff) : key & 0xff);
            break;
        }
        case 32: intout[0] = (int16_t)(a->mode = intin[0] >= 1 && intin[0] <= 4 ? intin[0] : 1); n_intout = 1; break;
        case 33:
            if (intin[0] >= 1 && intin[0] <= 4) a->input[intin[0]] = intin[1] == 2 ? 2 : 1;
            intout[0] = intin[1];
            n_intout = 1;
            break;
        case 35:
            intout[0] = (int16_t)a->line_type;
            intout[1] = (int16_t)a->line_color;
            intout[2] = (int16_t)a->mode;
            intout[3] = (int16_t)a->line_begin;
            intout[4] = (int16_t)a->line_end;
            ptsout[0] = (int16_t)a->line_width;
            ptsout[1] = 0;
            n_intout = 5;
            n_ptsout = 1;
            break;
        case 36:
            intout[0] = (int16_t)a->marker_type;
            intout[1] = (int16_t)a->marker_color;
            intout[2] = (int16_t)a->mode;
            ptsout[0] = (int16_t)(a->marker_height * 15 / 11);
            ptsout[1] = (int16_t)a->marker_height;
            n_intout = 3;
            n_ptsout = 1;
            break;
        case 37:
            intout[0] = (int16_t)a->fill_interior;
            intout[1] = (int16_t)a->fill_color;
            intout[2] = (int16_t)a->fill_style;
            intout[3] = (int16_t)a->mode;
            intout[4] = (int16_t)a->fill_perimeter;
            n_intout = 5;
            break;
        case 38:
            intout[0] = 1;
            intout[1] = (int16_t)a->text_color;
            intout[2] = (int16_t)a->text_rotation;
            intout[3] = (int16_t)a->text_h;
            intout[4] = (int16_t)a->text_v;
            intout[5] = (int16_t)a->mode;
            ptsout[0] = (int16_t)(a->cell_w - a->cell_h / fonts[a->font].h);
            ptsout[1] = (int16_t)(fonts[a->font].top * a->cell_h / fonts[a->font].h);
            ptsout[2] = (int16_t)a->cell_w;
            ptsout[3] = (int16_t)a->cell_h;
            n_intout = 6;
            n_ptsout = 2;
            break;
        case 39:
            a->text_h = intin[0] >= 0 && intin[0] <= 2 ? intin[0] : 0;
            a->text_v = intin[1] >= 0 && intin[1] <= 5 ? intin[1] : 0;
            intout[0] = (int16_t)a->text_h;
            intout[1] = (int16_t)a->text_v;
            n_intout = 2;
            break;
        case 102:
            if (intin[0]) extended_out(at, intout, ptsout);
            else work_out(at, intout, ptsout);
            n_intout = 45;
            n_ptsout = 6;
            break;
        case 103: {
            gem_fill f;
            fill_attributes(&s, a, &f);
            gem_seed_fill(&s, &clip, ptsin[0], ptsin[1], intin[0] < 0 ? -1 : gem_pixel_of(s.planes, intin[0]), &f);
            break;
        }
        case 104: intout[0] = (int16_t)(a->fill_perimeter = intin[0] != 0); n_intout = 1; break;
        case 105:
            intout[0] = (int16_t)gem_get_pixel(&s, ptsin[0], ptsin[1]);
            intout[1] = (int16_t)gem_index_of(s.planes, intout[0]);
            n_intout = 2;
            break;
        case 106: intout[0] = (int16_t)(a->text_effects = intin[0] & 0x1f); n_intout = 1; break;
        case 108:
            a->line_begin = intin[0] >= 0 && intin[0] <= 2 ? intin[0] : 0;
            a->line_end = intin[1] >= 0 && intin[1] <= 2 ? intin[1] : 0;
            break;
        case 109:
            gem_copy_raster(at, LONG(7), LONG(9), ptsin, intin[0], 0, 0, 0, a->clipping ? &a->clip : NULL);
            break;
        case 121:
            gem_copy_raster(at, LONG(7), LONG(9), ptsin, intin[0], 1, intin[1], intin[2],
                            a->clipping ? &a->clip : NULL);
            break;
        case 110: transform_form(at, LONG(7), LONG(9)); break;
        case 111: {
            uint16_t mask[16], data[16];
            for (int i = 0; i < 16; ++i) {
                mask[i] = (uint16_t)intin[5 + i];
                data[i] = (uint16_t)intin[21 + i];
            }
            gem_mouse_form(at, intin[0], intin[1], intin[2], intin[3], intin[4], mask, data);
            break;
        }
        case 112: { /* vsf_udpat */
            int planes = n_intin / 16;
            if (planes < 1) break;
            if (planes > 4) planes = 4;
            for (int i = 0; i < planes * 16; ++i) a->user_pattern[i] = (uint16_t)intin[i];
            a->user_planes = planes;
            break;
        }
        case 113: a->line_user = (uint16_t)intin[0]; break;
        case 114: {
            gem_fill f;
            fill_attributes(&s, a, &f);
            gem_fill_rect(&s, &clip, ptsin[0], ptsin[1], ptsin[2], ptsin[3], &f);
            break;
        }
        case 115:
            intout[0] = (int16_t)(intin[0] >= 1 && intin[0] <= 4 ? a->input[intin[0]] : 1);
            n_intout = 1;
            break;
        case 116: { /* vqt_extent */
            int w = n_intin * a->cell_w, h = a->cell_h;
            static const uint8_t corner[4][8] = {{0, 0, 1, 0, 1, 2, 0, 2}, {2, 0, 2, 1, 0, 1, 0, 0}, {1, 2, 0, 2, 0, 0, 1, 0}, {0, 1, 0, 0, 2, 0, 2, 1}};
            const uint8_t *k = corner[a->text_rotation / 900 & 3];
            for (int i = 0; i < 8; ++i) ptsout[i] = (int16_t)(k[i] == 1 ? w : k[i] == 2 ? h : 0);
            n_ptsout = 4;
            break;
        }
        case 117:
            intout[0] = intin[0];
            ptsout[0] = (int16_t)a->cell_w;
            ptsout[1] = ptsout[2] = ptsout[3] = ptsout[4] = ptsout[5] = 0;
            n_intout = 1;
            n_ptsout = 3;
            break;
        case 118: case 125: case 126: case 127: { /* vex_timv, vex_butv, vex_motv, vex_curv */
            int offset = opcode == 118 ? LA_USER_TIM : opcode == 125 ? LA_USER_BUT : opcode == 126 ? LA_USER_MOT : LA_USER_CUR;
            uint32_t old = la_l(at, offset);
            la_pl(at, offset, LONG(7));
            contrl[9] = (int16_t)(old >> 16);
            contrl[10] = (int16_t)old;
            gem_pw(at, contrl_a + 18, contrl[9]);
            gem_pw(at, contrl_a + 20, contrl[10]);
            if (opcode == 118) {
                intout[0] = 20;
                n_intout = 1;
            }
            break;
        }
        case 119: intout[0] = 0; n_intout = 1; break;
        case 120: break;
        case 122: gem_show_mouse(at, intin[0] == 0); break;
        case 123: gem_hide_mouse(at); break;
        case 124:
            intout[0] = (int16_t)(la_w(at, LA_MOUSE_BT) & 3);
            ptsout[0] = (int16_t)la_w(at, LA_GCURX);
            ptsout[1] = (int16_t)la_w(at, LA_GCURY);
            n_intout = 1;
            n_ptsout = 1;
            break;
        case 128: intout[0] = (int16_t)(at->tos->shift & 15); n_intout = 1; break;
        case 129:
            a->clipping = intin[0] != 0;
            if (a->clipping) {
                a->clip.x0 = ptsin[0] < ptsin[2] ? ptsin[0] : ptsin[2];
                a->clip.x1 = ptsin[0] < ptsin[2] ? ptsin[2] : ptsin[0];
                a->clip.y0 = ptsin[1] < ptsin[3] ? ptsin[1] : ptsin[3];
                a->clip.y1 = ptsin[1] < ptsin[3] ? ptsin[3] : ptsin[1];
            }
            break;
        case 130: { /* vqt_name */
            static const char name[] = "6x6 system font";
            memset(intout, 0, 33 * sizeof(int16_t));
            intout[0] = 1;
            for (int i = 0; name[i]; ++i) intout[1 + i] = name[i];
            n_intout = 33;
            break;
        }
        case 131: {
            const font_info *f = &fonts[a->font];
            int k = a->cell_h, d = f->h;
            intout[0] = 0;
            intout[1] = 255;
            memset(ptsout, 0, 10 * sizeof(int16_t));
            ptsout[0] = (int16_t)a->cell_w;
            ptsout[1] = (int16_t)(f->bottom * k / d);
            ptsout[3] = (int16_t)(f->descent * k / d);
            ptsout[5] = (int16_t)(f->half * k / d);
            ptsout[7] = (int16_t)(f->ascent * k / d);
            ptsout[9] = (int16_t)(f->top * k / d);
            n_intout = 2;
            n_ptsout = 5;
            break;
        }
        default: break;
    }
    if (draws) gem_cursor_show(at);
    gem_pw(at, contrl_a + 4, n_ptsout);
    gem_pw(at, contrl_a + 8, n_intout);
    if (opcode == 1 || opcode == 100) gem_pw(at, contrl_a + 12, contrl[6]);
    if (n_intout && atari_memory(at, intout_a, (uint32_t)n_intout * 2, 1))
        for (int i = 0; i < n_intout; ++i) gem_pw(at, intout_a + (uint32_t)i * 2, intout[i]);
    if (n_ptsout && atari_memory(at, ptsout_a, (uint32_t)n_ptsout * 4, 1))
        for (int i = 0; i < n_ptsout * 2; ++i) gem_pw(at, ptsout_a + (uint32_t)i * 2, ptsout[i]);
    return 1;
}
