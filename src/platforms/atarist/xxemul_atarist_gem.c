/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The built-in GEM of the TOS without a ROM: raster operations on guest
 * memory, the mouse pointer and the entry points. The VDI, the AES and Line-A
 * are in files of their own. Everything is written from the published
 * interfaces; the guest is not trusted with addresses, counts or trees. */
#include "xxemul_atarist_gem.h"
#include <stdio.h>
/* #define GEM_TRACE 1 */ /* with it and the variable GEMTRACE set, every VDI and AES call is printed */

/* --- surfaces and colours ------------------------------------------------------- */

int gem_screen(xxemul_atari *at, gem_surface *s)
{
    int planes = la_w(at, LA_PLANES), stride = la_w(at, LA_BYTES_LIN), w = la_w(at, LA_V_REZ_HZ), h = la_w(at, LA_V_REZ_VT);
    if ((planes != 1 && planes != 2 && planes != 4) || w < 16 || w > 2048 || h < 1 || h > 2048 || (stride & 1) || stride > 4096 ||
        stride < ((w + 15) >> 4) * 2 * planes) { /* a guest changed the variables: what the resolution says */
        int rez = at->tos->rez;
        planes = rez == 0 ? 4 : rez == 1 ? 2 : 1;
        w = rez == 0 ? 320 : 640;
        h = rez == 2 ? 400 : 200;
        stride = rez == 2 ? 80 : 160;
    }
    s->w = w;
    s->h = h;
    s->planes = planes;
    s->stride = stride;
    s->mem = atari_memory(at, tos_screen(at), (uint32_t)(stride * h), 1);
    return s->mem != NULL;
}

void gem_screen_clip(const gem_surface *s, gem_clip *c)
{
    c->x0 = c->y0 = 0;
    c->x1 = s->w - 1;
    c->y1 = s->h - 1;
}

int gem_clip_and(gem_clip *c, const gem_clip *other)
{
    if (c->x0 < other->x0) c->x0 = other->x0;
    if (c->y0 < other->y0) c->y0 = other->y0;
    if (c->x1 > other->x1) c->x1 = other->x1;
    if (c->y1 > other->y1) c->y1 = other->y1;
    return c->x0 <= c->x1 && c->y0 <= c->y1;
}

/* The clip of an operation inside its surface; 0: nothing is left. */
static int surface_clip(const gem_surface *s, const gem_clip *c, gem_clip *out)
{
    gem_screen_clip(s, out);
    return !c || gem_clip_and(out, c);
}

int gem_colors(int planes) { return planes >= 4 ? 16 : 1 << planes; }

static const uint8_t pixel_of_index[16] = {0, 15, 1, 2, 4, 6, 3, 5, 7, 8, 9, 10, 12, 14, 11, 13};

int gem_pixel_of(int planes, int index)
{
    if (index < 0 || index >= gem_colors(planes)) index = 1;
    if (planes == 1) return index;
    if (planes == 2) return index == 1 ? 3 : index == 0 ? 0 : index - 1;
    return pixel_of_index[index];
}

int gem_index_of(int planes, int pixel)
{
    for (int i = 0; i < gem_colors(planes); ++i)
        if (gem_pixel_of(planes, i) == pixel) return i;
    return 0;
}

static inline uint8_t *pixel_byte(const gem_surface *s, int x, int y, int plane)
{
    return s->mem + y * s->stride + ((x >> 4) * s->planes + plane) * 2 + ((x >> 3) & 1);
}

int gem_get_pixel(const gem_surface *s, int x, int y)
{
    int value = 0;
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return 0;
    for (int p = 0; p < s->planes; ++p) value |= (*pixel_byte(s, x, y, p) >> (7 - (x & 7)) & 1) << p;
    return value;
}

void gem_plot(const gem_surface *s, const gem_clip *c, int x, int y, int color, int mode, int bit)
{
    uint8_t mask = (uint8_t)(0x80u >> (x & 7));
    if (x < c->x0 || x > c->x1 || y < c->y0 || y > c->y1) return;
    if (mode == 1) {
        if (!bit) color = 0;
    } else if (mode == 4 ? bit : !bit) return;
    for (int p = 0; p < s->planes; ++p) {
        uint8_t *b = pixel_byte(s, x, y, p);
        if (mode == 3) *b ^= mask;
        else if (color >> p & 1) *b |= mask;
        else *b &= (uint8_t)~mask;
    }
}

/* --- patterns ------------------------------------------------------------------------ */

void gem_solid(gem_fill *f, int color, int mode)
{
    f->pattern[0] = 0xffff;
    f->rows = 1;
    f->multi = 0;
    f->color = color;
    f->mode = mode;
}

/* The patterns are drawn here from simple rules: eight densities of an
 * ordered dither, then textures; the hatches are lines of two spacings. */
static int pattern_bit(int interior, int style, int x, int y)
{
    static const uint8_t dither[4][4] = {{3, 7, 4, 8}, {5, 1, 6, 2}, {4, 8, 3, 7}, {6, 2, 5, 1}}; /* the density at which a dot of the halftone appears */
    if (interior == 2) {
        if (style < 1 || style > 24) style = 1;
        if (style <= 8) return dither[y & 3][x & 3] <= style;
        switch (style) {
            case 9: return !(y & 3) || (x & 7) == (y & 4 ? 4 : 0);
            case 10: return !((x + y) & 7) || (!((x - y) & 15) && ((x + y) & 7) < 5);
            case 11: return (y & 3) == ((x & 7) < 4 ? (x & 7) : 7 - (x & 7));
            case 12: return ((x & 7) == 0 && (y & 7) < 4) || ((x & 7) == 4 && (y & 7) >= 4) || (y & 3) == 3;
            case 13: return (!(x & 7) && !(y & 7)) || ((x & 7) == 4 && (y & 7) == 4);
            case 14: return ((x >> 1) + (y >> 1)) & 1;
            case 15: return (x & 3) == ((y & 7) < 4 ? (y & 3) : 3 - (y & 3));
            case 16: return !(y & 3) && ((x + (y & 4 ? 4 : 0)) & 7) < 4;
            case 17: return !(x & 7) || !(y & 7);
            case 18: return !((x + y) & 7) || !((x - y) & 7);
            case 19: return !(x & 3) && !(y & 3);
            case 20: return !(x & 3);
            case 21: return !(y & 3);
            case 22: return !((x + y) & 3);
            case 23: return !((x - y) & 3);
            default: return ((x >> 2) + (y >> 2)) & 1;
        }
    }
    if (style < 1 || style > 12) style = 1;
    {
        int wide = style > 6, m = wide ? 15 : 7, kind = wide ? style - 6 : style;
        switch (kind) {
            case 1: return !((x + y) & m);
            case 2: return ((x + y) & m) < 2;
            case 3: return !((x + y) & m) || !((x - y) & m);
            case 4: return !(x & m);
            case 5: return !(y & m);
            default: return !(x & m) || !(y & m);
        }
    }
}

void gem_pattern(gem_fill *f, int interior, int style, int color, int mode, const gem_attr *a, int planes)
{
    f->rows = 16;
    f->multi = 0;
    f->color = color;
    f->mode = mode;
    if (interior == 0) { /* hollow: the background */
        f->pattern[0] = 0;
        f->rows = 1;
    } else if (interior == 1) gem_solid(f, color, mode);
    else if (interior == 4 && a) {
        if (a->user_planes > 1 && planes > 1) {
            f->multi = 1;
            for (int p = 0; p < planes && p < 8; ++p)
                for (int y = 0; y < 16; ++y) f->pattern[p * 16 + y] = p < a->user_planes && p < 4 ? a->user_pattern[p * 16 + y] : 0;
        } else memcpy(f->pattern, a->user_pattern, 16 * sizeof(uint16_t));
    } else {
        for (int y = 0; y < 16; ++y) {
            uint16_t row = 0;
            for (int x = 0; x < 16; ++x)
                if (pattern_bit(interior == 3 ? 3 : 2, style, x, y)) row |= (uint16_t)(0x8000u >> x);
            f->pattern[y] = row;
        }
    }
}

/* --- areas and lines --------------------------------------------------------------------- */

static void fill_row(const gem_surface *s, int x0, int x1, int y, const gem_fill *f)
{
    uint8_t *row = s->mem + y * s->stride;
    int first = x0 >> 4, last = x1 >> 4, line = y & (f->rows - 1);
    for (int w = first; w <= last; ++w) {
        uint16_t mask = 0xffff;
        uint8_t *p = row + w * s->planes * 2;
        if (w == first) mask &= (uint16_t)(0xffffu >> (x0 & 15));
        if (w == last) mask &= (uint16_t)(0xffffu << (15 - (x1 & 15)));
        for (int plane = 0; plane < s->planes; ++plane, p += 2) {
            uint16_t pattern = f->multi ? f->pattern[plane * 16 + line] : f->pattern[line], d = get16(p);
            uint16_t ink = f->multi || (f->color >> plane & 1) ? 0xffff : 0;
            switch (f->mode) {
                case 2: d = (uint16_t)((d & ~(pattern & mask)) | (ink & pattern & mask)); break;
                case 3: d ^= pattern & mask; break;
                case 4: d = (uint16_t)((d & ~(~pattern & mask)) | (ink & ~pattern & mask)); break;
                default: d = (uint16_t)((d & ~mask) | (pattern & ink & mask)); break;
            }
            put16(p, d);
        }
    }
}

void gem_fill_rect(const gem_surface *s, const gem_clip *c, int x0, int y0, int x1, int y1, const gem_fill *f)
{
    gem_clip k;
    int t;
    if (x0 > x1) { t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { t = y0; y0 = y1; y1 = t; }
    if (!surface_clip(s, c, &k)) return;
    if (x0 < k.x0) x0 = k.x0;
    if (y0 < k.y0) y0 = k.y0;
    if (x1 > k.x1) x1 = k.x1;
    if (y1 > k.y1) y1 = k.y1;
    if (x0 > x1) return;
    for (int y = y0; y <= y1; ++y) fill_row(s, x0, x1, y, f);
}

/* A line with a style of sixteen pixels, which goes on in the next line of a
 * polyline. Horizontal lines keep the style aligned to the screen. */
void gem_line(const gem_surface *s, const gem_clip *c, int x0, int y0, int x1, int y1, int color, int mode, uint16_t *style, int last)
{
    gem_clip k;
    uint16_t mask = style ? *style : 0xffff;
    int dx, dy, sx, sy, error;
    if (!surface_clip(s, c, &k)) return;
    if (y0 == y1) {
        gem_fill f;
        gem_solid(&f, color, mode);
        f.pattern[0] = mask;
        if (!last) {
            if (x0 == x1) return;
            x1 += x1 > x0 ? -1 : 1;
        }
        gem_fill_rect(s, &k, x0, y0, x1, y0, &f);
        return;
    }
    dx = x1 > x0 ? x1 - x0 : x0 - x1;
    dy = y1 > y0 ? y1 - y0 : y0 - y1;
    sx = x0 < x1 ? 1 : -1;
    sy = y0 < y1 ? 1 : -1;
    error = dx - dy;
    for (;;) {
        int end = x0 == x1 && y0 == y1, e2;
        if (!end || last) gem_plot(s, &k, x0, y0, color, mode, mask >> 15);
        if (end) break;
        mask = (uint16_t)((mask << 1) | (mask >> 15));
        e2 = 2 * error;
        if (e2 > -dy) {
            error -= dy;
            x0 += sx;
        }
        if (e2 < dx) {
            error += dx;
            y0 += sy;
        }
    }
    if (style) *style = mask;
}

static int compare_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

void gem_polygon(const gem_surface *s, const gem_clip *c, const int16_t *xy, int count, const gem_fill *f)
{
    gem_clip k;
    int crossing[GEM_POINTS], top, bottom;
    if (count < 3 || count > GEM_POINTS || !surface_clip(s, c, &k)) return;
    top = bottom = xy[1];
    for (int i = 1; i < count; ++i) {
        if (xy[i * 2 + 1] < top) top = xy[i * 2 + 1];
        if (xy[i * 2 + 1] > bottom) bottom = xy[i * 2 + 1];
    }
    if (top < k.y0) top = k.y0;
    if (bottom > k.y1) bottom = k.y1;
    for (int y = top; y <= bottom; ++y) {
        int n = 0;
        for (int i = 0; i < count; ++i) {
            int j = i + 1 == count ? 0 : i + 1, xa = xy[i * 2], ya = xy[i * 2 + 1], xb = xy[j * 2], yb = xy[j * 2 + 1];
            if (ya == yb) continue;
            if (ya > yb) {
                int t = xa; xa = xb; xb = t;
                t = ya; ya = yb; yb = t;
            }
            if (y < ya || y >= yb) continue;
            crossing[n++] = xa + ((xb - xa) * (y - ya) * 2 + (yb - ya)) / ((yb - ya) * 2);
        }
        qsort(crossing, (size_t)n, sizeof(int), compare_int);
        for (int i = 0; i + 1 < n; i += 2) {
            int x0 = crossing[i] < k.x0 ? k.x0 : crossing[i], x1 = crossing[i + 1] > k.x1 ? k.x1 : crossing[i + 1];
            if (x0 <= x1) fill_row(s, x0, x1, y, f);
        }
    }
}

/* --- copies ----------------------------------------------------------------------------- */

/* Sixteen pixels of one plane from any position; 0 outside the row. */
static uint16_t fetch16(const uint8_t *row, int planes, int plane, int words, int bit)
{
    int j = bit >= 0 ? bit >> 4 : -((-bit + 15) >> 4), shift = bit & 15;
    uint32_t high = j >= 0 && j < words ? get16(row + (j * planes + plane) * 2) : 0;
    uint32_t low = shift && j + 1 >= 0 && j + 1 < words ? get16(row + ((j + 1) * planes + plane) * 2) : 0;
    return (uint16_t)((high << shift) | (low >> (16 - shift)));
}

/* The part of a copy that is inside the source, the target and the clip. */
static int copy_area(const gem_surface *src, int *sx, int *sy, const gem_surface *dst, const gem_clip *c, int *dx, int *dy, int *w, int *h)
{
    gem_clip k;
    if (!surface_clip(dst, c, &k)) return 0;
    if (*sx < 0) { *dx -= *sx; *w += *sx; *sx = 0; }
    if (*sy < 0) { *dy -= *sy; *h += *sy; *sy = 0; }
    if (*sx + *w > src->w) *w = src->w - *sx;
    if (*sy + *h > src->h) *h = src->h - *sy;
    if (*dx < k.x0) { *sx += k.x0 - *dx; *w -= k.x0 - *dx; *dx = k.x0; }
    if (*dy < k.y0) { *sy += k.y0 - *dy; *h -= k.y0 - *dy; *dy = k.y0; }
    if (*dx + *w - 1 > k.x1) *w = k.x1 - *dx + 1;
    if (*dy + *h - 1 > k.y1) *h = k.y1 - *dy + 1;
    return *w > 0 && *h > 0;
}

static uint16_t logic(int op, uint16_t s, uint16_t d)
{
    switch (op & 15) {
        case 0: return 0;
        case 1: return s & d;
        case 2: return (uint16_t)(s & ~d);
        case 3: return s;
        case 4: return (uint16_t)(~s & d);
        case 5: return d;
        case 6: return s ^ d;
        case 7: return s | d;
        case 8: return (uint16_t)~(s | d);
        case 9: return (uint16_t)~(s ^ d);
        case 10: return (uint16_t)~d;
        case 11: return (uint16_t)(s | ~d);
        case 12: return (uint16_t)~s;
        case 13: return (uint16_t)(~s | d);
        case 14: return (uint16_t)~(s & d);
        default: return 0xffff;
    }
}

/* mode < 0: a copy with the logic operation op; else a one-plane source is
 * drawn in two colours with a writing mode. */
static void copy(const gem_surface *src, int sx, int sy, const gem_surface *dst, const gem_clip *c, int dx, int dy, int w, int h, int op, int fg, int bg, int mode)
{
    int words = src->stride / (2 * src->planes), first, last, overlap, reverse;
    uint8_t *copy_row = NULL;
    if (src->planes < 1 || words < 1 || !copy_area(src, &sx, &sy, dst, c, &dx, &dy, &w, &h)) return;
    overlap = src->mem < dst->mem + (size_t)dst->stride * (size_t)dst->h && dst->mem < src->mem + (size_t)src->stride * (size_t)src->h;
    reverse = overlap && dst->mem + (size_t)dy * (size_t)dst->stride > src->mem + (size_t)sy * (size_t)src->stride;
    if (overlap && (copy_row = malloc((size_t)src->stride)) == NULL) return;
    first = dx >> 4;
    last = (dx + w - 1) >> 4;
    for (int i = 0; i < h; ++i) {
        int r = reverse ? h - 1 - i : i;
        const uint8_t *srow = src->mem + (size_t)(sy + r) * (size_t)src->stride;
        uint8_t *drow = dst->mem + (size_t)(dy + r) * (size_t)dst->stride;
        if (copy_row) {
            memcpy(copy_row, srow, (size_t)src->stride);
            srow = copy_row;
        }
        for (int word = first; word <= last; ++word) {
            uint16_t mask = 0xffff;
            int bit = word * 16 - dx + sx;
            uint8_t *p = drow + word * dst->planes * 2;
            if (word == first) mask &= (uint16_t)(0xffffu >> (dx & 15));
            if (word == last) mask &= (uint16_t)(0xffffu << (15 - ((dx + w - 1) & 15)));
            for (int plane = 0; plane < dst->planes; ++plane, p += 2) {
                uint16_t v = fetch16(srow, src->planes, plane < src->planes ? plane : src->planes - 1, words, bit), d = get16(p), result;
                if (mode < 0) result = logic(op, v, d);
                else {
                    int f = fg >> plane & 1, b = bg >> plane & 1;
                    switch (mode) {
                        case 2: result = (uint16_t)(f ? d | v : d & ~v); break;
                        case 3: result = d ^ v; break;
                        case 4: result = (uint16_t)(b ? d | (uint16_t)~v : d & v); break;
                        default: result = (uint16_t)((f ? v : 0) | (b ? (uint16_t)~v : 0)); break;
                    }
                }
                put16(p, (uint16_t)((d & ~mask) | (result & mask)));
            }
        }
    }
    free(copy_row);
}

void gem_blit(const gem_surface *src, int sx, int sy, const gem_surface *dst, const gem_clip *c, int dx, int dy, int w, int h, int op)
{
    copy(src, sx, sy, dst, c, dx, dy, w, h, op, 0, 0, -1);
}

void gem_expand(const gem_surface *src, int sx, int sy, const gem_surface *dst, const gem_clip *c, int dx, int dy, int w, int h, int fg, int bg, int mode)
{
    copy(src, sx, sy, dst, c, dx, dy, w, h, 0, fg, bg, mode < 1 || mode > 4 ? 1 : mode);
}

/* --- flood fill ---------------------------------------------------------------------------- */

void gem_seed_fill(const gem_surface *s, const gem_clip *c, int x, int y, int boundary, const gem_fill *f)
{
    enum { STACK = 16384 };
    gem_clip k;
    uint8_t *seen;
    int (*stack)[2];
    int depth = 0, inside, width, height;
    if (!surface_clip(s, c, &k) || x < k.x0 || x > k.x1 || y < k.y0 || y > k.y1) return;
    width = k.x1 - k.x0 + 1;
    height = k.y1 - k.y0 + 1;
    inside = gem_get_pixel(s, x, y);
    if (boundary >= 0 && inside == boundary) return;
    seen = calloc((size_t)width, (size_t)height);
    stack = malloc(STACK * sizeof(*stack));
    if (seen && stack) {
#define OPEN(px, py) (!seen[((py) - k.y0) * width + (px) - k.x0] && (boundary >= 0 ? gem_get_pixel(s, px, py) != boundary : gem_get_pixel(s, px, py) == inside))
        stack[depth][0] = x;
        stack[depth++][1] = y;
        while (depth) {
            int left, right;
            x = stack[--depth][0];
            y = stack[depth][1];
            if (!OPEN(x, y)) continue;
            for (left = x; left > k.x0 && OPEN(left - 1, y); --left) {}
            for (right = x; right < k.x1 && OPEN(right + 1, y); ++right) {}
            /* the rows above and below are looked at before this one changes colour */
            for (int side = -1; side <= 1; side += 2) {
                int row = y + side, run = 0;
                if (row < k.y0 || row > k.y1) continue;
                for (int i = left; i <= right; ++i) {
                    int open = OPEN(i, row);
                    if (open && !run && depth < STACK) {
                        stack[depth][0] = i;
                        stack[depth++][1] = row;
                    }
                    run = open;
                }
            }
            memset(seen + (y - k.y0) * width + left - k.x0, 1, (size_t)(right - left + 1));
            fill_row(s, left, right, y, f);
        }
#undef OPEN
    }
    free(seen);
    free(stack);
}

/* --- the mouse pointer ------------------------------------------------------------------------- */

uint64_t gem_milliseconds(const xxemul_atari *at) { return at->h.clock / (ATARI_CLOCK / 1000); }

void gem_cursor_hide(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    uint8_t *screen;
    if (!g->cursor_drawn) return;
    g->cursor_drawn = 0;
    screen = atari_memory(at, g->cursor_address, (uint32_t)(g->cursor_rows * g->cursor_stride), 1);
    if (!screen) return;
    for (int r = 0; r < g->cursor_rows; ++r) memcpy(screen + r * g->cursor_stride, g->cursor_save + r * g->cursor_words * g->cursor_planes * 2, (size_t)(g->cursor_words * g->cursor_planes * 2));
}

void gem_cursor_show(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    const uint8_t *la = gem_la(at);
    gem_surface s;
    int x, y, word, words, row0, rows, shift, fg, bg, limit;
    if (g->cursor_drawn || la_w(at, LA_M_HID_CT) != 0 || !gem_screen(at, &s)) return;
    x = la_w(at, LA_CUR_X) - la_w(at, LA_M_POS_HX);
    y = la_w(at, LA_CUR_Y) - la_w(at, LA_M_POS_HY);
    if (x <= -16 || y <= -16 || x >= s.w || y >= s.h) return;
    limit = s.stride / (2 * s.planes);
    word = x >= 0 ? x >> 4 : -1;
    shift = x & 15;
    words = shift ? 2 : 1;
    row0 = y < 0 ? -y : 0;
    rows = 16 - row0;
    if (y + 16 > s.h) rows = s.h - y - row0;
    fg = la_w(at, LA_M_CDB_FG);
    bg = la_w(at, LA_M_CDB_BG);
    if (word < 0) { /* the left edge: only the second word is on the screen */
        word = 0;
        words = 1;
        shift -= 16;
    }
    if (word + words > limit) words = limit - word;
    if (rows <= 0 || words <= 0) return;
    g->cursor_rows = rows;
    g->cursor_words = words;
    g->cursor_planes = s.planes;
    g->cursor_stride = s.stride;
    g->cursor_address = tos_screen(at) + (uint32_t)((y + row0) * s.stride + word * s.planes * 2);
    for (int r = 0; r < rows; ++r) {
        uint8_t *p = s.mem + (y + row0 + r) * s.stride + word * s.planes * 2;
        uint32_t mask = get16(la + LA_MASK_FORM + (row0 + r) * 4), data = get16(la + LA_MASK_FORM + (row0 + r) * 4 + 2);
        memcpy(g->cursor_save + r * words * s.planes * 2, p, (size_t)(words * s.planes * 2));
        if (shift >= 0) {
            mask <<= 16 - shift;
            data <<= 16 - shift;
        } else { /* the left half is cut off */
            mask <<= 32 - (shift + 16);
            data <<= 32 - (shift + 16);
        }
        for (int i = 0; i < words; ++i) {
            uint16_t m = (uint16_t)(mask >> (16 - i * 16)), d = (uint16_t)(data >> (16 - i * 16));
            for (int plane = 0; plane < s.planes; ++plane, p += 2) {
                uint16_t v = get16(p);
                v = (uint16_t)(bg >> plane & 1 ? v | m : v & ~m);
                v = (uint16_t)(fg >> plane & 1 ? v | d : v & ~d);
                put16(p, v);
            }
        }
    }
    g->cursor_drawn = 1;
}

void gem_mouse_form(xxemul_atari *at, int hot_x, int hot_y, int planes, int bg, int fg, const uint16_t *mask, const uint16_t *data)
{
    gem_surface s;
    int depth = gem_screen(at, &s) ? s.planes : 1;
    gem_cursor_hide(at);
    la_pw(at, LA_M_POS_HX, hot_x & 15);
    la_pw(at, LA_M_POS_HY, hot_y & 15);
    la_pw(at, LA_M_PLANES, planes);
    la_pw(at, LA_M_CDB_BG, gem_pixel_of(depth, bg));
    la_pw(at, LA_M_CDB_FG, gem_pixel_of(depth, fg));
    for (int i = 0; i < 16; ++i) {
        la_pw(at, LA_MASK_FORM + i * 4, mask[i]);
        la_pw(at, LA_MASK_FORM + i * 4 + 2, data[i]);
    }
    gem_cursor_show(at);
}

void gem_show_mouse(xxemul_atari *at, int force)
{
    int count = la_w(at, LA_M_HID_CT);
    if (force || count <= 1) count = 0;
    else --count;
    la_pw(at, LA_M_HID_CT, count);
    if (!count && !at->gem->cursor_drawn) {
        la_pw(at, LA_CUR_X, la_w(at, LA_GCURX));
        la_pw(at, LA_CUR_Y, la_w(at, LA_GCURY));
        gem_cursor_show(at);
    }
}

void gem_hide_mouse(xxemul_atari *at)
{
    int count = la_w(at, LA_M_HID_CT);
    la_pw(at, LA_M_HID_CT, count < 0 ? 1 : count < 0x7fff ? count + 1 : count);
    gem_cursor_hide(at);
}

static uint32_t vector(xxemul_atari *at, int offset)
{
    uint32_t v = la_l(at, offset) & 0xffffffu;
    return v && !(v & 1) && atari_memory(at, v, 2, 0) ? v : GEM_RTS;
}

static void record_buttons(xxemul_atari *at, int buttons)
{
    atari_gem *g = at->gem;
    gem_button_event *e;
    if (g->button_count == GEM_BUTTON_EVENTS) { /* full: the oldest goes */
        g->button_head = (g->button_head + 1) % GEM_BUTTON_EVENTS;
        --g->button_count;
    }
    e = &g->button[(g->button_head + g->button_count++) % GEM_BUTTON_EVENTS];
    e->buttons = buttons;
    e->x = la_w(at, LA_GCURX);
    e->y = la_w(at, LA_GCURY);
    e->clock = gem_milliseconds(at);
}

static void motion(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    xxemul_m68k_state *r = &at->e->m68k;
    r->d[0] = (uint32_t)g->mouse_x;
    r->d[1] = (uint32_t)g->mouse_y;
    r->a[1] = vector(at, LA_USER_MOT);
    r->pc = GEM_MOUSE_MOTION;
}

/* A packet of the mouse. The vectors of the guest are called by the code at
 * GEM_MOUSE_CODE, which comes back here after each of them. */
void atari_gem_mouse(xxemul_atari *at, int dx, int dy, int buttons)
{
    atari_gem *g = at->gem;
    xxemul_m68k_state *r = &at->e->m68k;
    int x = la_w(at, LA_GCURX) + dx, y = la_w(at, LA_GCURY) + dy, w = la_w(at, LA_V_REZ_HZ), h = la_w(at, LA_V_REZ_VT);
    if (w < 1) w = 320;
    if (h < 1) h = 200;
    x = x < 0 ? 0 : x >= w ? w - 1 : x;
    y = y < 0 ? 0 : y >= h ? h - 1 : y;
    g->mouse_moved = x != la_w(at, LA_GCURX) || y != la_w(at, LA_GCURY);
    g->mouse_x = x;
    g->mouse_y = y;
    if (buttons == g->hw_buttons && !g->mouse_moved) return;
    g->mouse_d[0] = r->d[0];
    g->mouse_d[1] = r->d[1];
    g->mouse_a[0] = r->a[0];
    g->mouse_a[1] = r->a[1];
    if (buttons != g->hw_buttons) {
        uint8_t *status = gem_la(at) + LA_CUR_MS_STAT;
        *status = (uint8_t)((*status & 0x20) | buttons | ((buttons ^ g->hw_buttons) << 6));
        g->hw_buttons = buttons;
        r->d[0] = (uint32_t)buttons;
        r->a[1] = vector(at, LA_USER_BUT);
        r->pc = GEM_MOUSE_BUTTON;
    } else motion(at);
}

static int mouse_step(xxemul_atari *at, uint32_t pc)
{
    atari_gem *g = at->gem;
    xxemul_m68k_state *r = &at->e->m68k;
    switch (pc) {
        case GEM_MOUSE_BUTTON_DONE:
            la_pw(at, LA_MOUSE_BT, (int)(r->d[0] & 3));
            if (g->mouse_moved) motion(at);
            else r->pc = GEM_MOUSE_END;
            return 1;
        case GEM_MOUSE_MOTION_DONE: {
            int x = (int16_t)r->d[0], y = (int16_t)r->d[1], w = la_w(at, LA_V_REZ_HZ), h = la_w(at, LA_V_REZ_VT);
            x = x < 0 ? 0 : w > 0 && x >= w ? w - 1 : x;
            y = y < 0 ? 0 : h > 0 && y >= h ? h - 1 : y;
            la_pw(at, LA_GCURX, x);
            la_pw(at, LA_GCURY, y);
            gem_la(at)[LA_CUR_MS_STAT] |= 0x20;
            r->d[0] = (uint32_t)x;
            r->d[1] = (uint32_t)y;
            r->a[1] = vector(at, LA_USER_CUR);
            return 1;
        }
        case GEM_MOUSE_END:
            r->d[0] = g->mouse_d[0];
            r->d[1] = g->mouse_d[1];
            r->a[0] = g->mouse_a[0];
            r->a[1] = g->mouse_a[1];
            return 1;
        case GEM_BUTTON_VECTOR: /* a program that has its own vector passes the buttons on, or keeps them */
            record_buttons(at, (int)(r->d[0] & 3));
            return 1;
        case GEM_CURSOR_VECTOR: /* the pointer is drawn in the vertical blank */
            la_pw(at, LA_CUR_X, (int16_t)r->d[0]);
            la_pw(at, LA_CUR_Y, (int16_t)r->d[1]);
            gem_la(at)[LA_CUR_FLAG] = 1;
            return 1;
        default: return 0;
    }
}

void atari_gem_vbl(xxemul_atari *at)
{
    uint8_t *la = gem_la(at);
    if (!at->gem || !la[LA_CUR_FLAG]) return;
    la[LA_CUR_FLAG] = 0;
    if (la_w(at, LA_M_HID_CT) == 0) {
        gem_cursor_hide(at);
        gem_cursor_show(at);
    }
}

/* --- guest code ------------------------------------------------------------------------------------ */

int gem_call_guest(xxemul_atari *at, uint32_t function, uint32_t argument, xxemul_m68k_state *saved)
{
    xxemul_m68k_state *r = &at->e->m68k;
    uint32_t sp = r->a[7] - 8;
    function &= 0xffffffu;
    if (!function || (function & 1) || !atari_memory(at, function, 2, 0) || !atari_memory(at, sp - 2048, 2056, 1)) return 0;
    *saved = *r;
    atari_poke(at, sp, 4, TOS_STUBS + CALL_GEM_RETURN * 8);
    atari_poke(at, sp + 4, 4, argument);
    r->a[7] = sp;
    if (r->sr & 0x2000) r->ssp = sp;
    else r->usp = sp;
    r->pc = function;
    return 1;
}

int atari_gem_return(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    for (int i = GEM_FRAMES - 1; i >= 0; --i)
        if (g->frame[i].active && g->frame[i].calling) {
            gem_frame *f = &g->frame[i];
            f->calling = 0;
            f->v[23] = (int)at->e->m68k.d[0];
            at->e->m68k = f->saved; /* the call of the AES is made again and goes on */
            for (int j = i + 1; j < GEM_FRAMES; ++j) g->frame[j].active = 0;
            g->level = i;
            return 1;
        }
    return 1;
}

/* --- entry points -------------------------------------------------------------------------------------- */

int atari_gem_call(xxemul_atari *at)
{
    uint32_t pc = at->e->m68k.pc & 0xffffffu, *d = at->e->m68k.d;
    int function = (int16_t)d[0];
#ifdef GEM_TRACE
    if (getenv("GEMTRACE") && !at->waiting) {
        uint32_t c = gem_l(at, d[1]), in = gem_l(at, d[1] + (function == 0x73 ? 4 : 8));
        fprintf(stderr, "%s %d [%d %d %d %d] in %d %d %d %d\n", function == 0x73 ? "vdi" : "aes", gem_w(at, c), gem_w(at, c + 2), gem_w(at, c + 6), gem_w(at, c + 10), gem_w(at, c + 12), gem_w(at, in), gem_w(at, in + 2),
                gem_w(at, in + 4), gem_w(at, in + 6));
    }
#endif
    if (pc != GEM_TRAP) {
        if (mouse_step(at, pc)) return 1;
        atari_fail(at, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "Atari ST: a line F opcode in the system's memory");
        return 1;
    }
    if (function == 0x73) return gem_vdi(at, d[1]);
    if (function == 0xc8) return gem_aes(at, d[1]);
    if (function == -1) d[0] = GEM_TRAP; /* the address of the dispatcher; -2 asks for GDOS, which is not there */
    return 1;
}

static void put_code(xxemul_atari *at, uint32_t address, const uint16_t *words, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) atari_poke(at, address + i * 2, 2, words[i]);
}

/* The arrows and window signs of the system font, 1 to 15; drawn for this
 * program on an 8x8 grid. */
static void make_glyphs(xxemul_atari *at)
{
    static const uint8_t glyph[15][8] = {
        {0x18, 0x3c, 0x7e, 0xff, 0x18, 0x18, 0x18, 0x00}, {0x18, 0x18, 0x18, 0xff, 0x7e, 0x3c, 0x18, 0x00}, {0x08, 0x0c, 0xfe, 0xff, 0xfe, 0x0c, 0x08, 0x00},
        {0x10, 0x30, 0x7f, 0xff, 0x7f, 0x30, 0x10, 0x00}, {0x00, 0x7e, 0x42, 0x5a, 0x5a, 0x42, 0x7e, 0x00}, {0xf8, 0x88, 0xbf, 0xa1, 0xe1, 0x21, 0x3f, 0x00},
        {0xfe, 0xfe, 0x82, 0x82, 0x82, 0x82, 0xfe, 0x00}, {0x00, 0x01, 0x02, 0x04, 0x88, 0x50, 0x20, 0x00}, {0x3c, 0x42, 0x91, 0x9d, 0x81, 0x42, 0x3c, 0x00},
        {0x18, 0x3c, 0x3c, 0x3c, 0x7e, 0x7e, 0x18, 0x00}, {0x1e, 0x12, 0x12, 0x12, 0x72, 0xf6, 0x60, 0x00}, {0xe0, 0x80, 0xce, 0x88, 0x8c, 0x08, 0x08, 0x00},
        {0x02, 0x02, 0x22, 0x62, 0xfe, 0x60, 0x20, 0x00}, {0x01, 0x03, 0x07, 0x0f, 0x07, 0x03, 0x01, 0x00}, {0x80, 0xc0, 0xe0, 0xf0, 0xe0, 0xc0, 0x80, 0x00}};
    uint8_t *ram = at->e->region_data;
    for (unsigned c = 1; c <= 15; ++c) {
        for (unsigned y = 0; y < 8; ++y) {
            uint8_t bits = glyph[c - 1][y];
            ram[TOS_FONT8 + y * 256 + c] = bits;
            if (y < 7) ram[TOS_FONT16 + (y * 2 + 2) * 256 + c] = ram[TOS_FONT16 + (y * 2 + 3) * 256 + c] = bits;
            if (y < 6)
                for (unsigned i = 0; i < 6; ++i) {
                    unsigned x = c * 6 + i;
                    uint8_t *b = &ram[TOS_FONT6 + y * 192 + (x >> 3)], m = (uint8_t)(0x80u >> (x & 7));
                    *b = (uint8_t)(glyph[c - 1][y + (y > 2)] & (0x80u >> (i + 1)) ? *b | m : *b & ~m);
                }
        }
        ram[TOS_FONT16 + c] = ram[TOS_FONT16 + 256 + c] = 0;
    }
}

int atari_gem_create(xxemul_atari *at)
{
    static const uint16_t mouse_code[] = {0x4e91, ATARI_CALL + CALL_GEM, 0x4e91, ATARI_CALL + CALL_GEM, 0x4e91, ATARI_CALL + CALL_GEM, 0x4e75, ATARI_CALL + CALL_GEM, 0x4e75, ATARI_CALL + CALL_GEM, 0x4e75};
    /* movea.l USER_TIM.w,a0; jsr (a0); movea.l NEXT_TIM.w,a0; jmp (a0) */
    static const uint16_t timer_code[] = {0x2078, TOS_LINEA + LA_USER_TIM, 0x4e90, 0x2078, TOS_LINEA + LA_NEXT_TIM, 0x4ed0};
    atari_gem *g = calloc(1, sizeof(*g));
    if (!g) return 0;
    at->gem = g;
    g->level = -1;
    put_code(at, GEM_MOUSE_CODE, mouse_code, sizeof(mouse_code) / sizeof(mouse_code[0]));
    put_code(at, GEM_TIMER_CODE, timer_code, sizeof(timer_code) / sizeof(timer_code[0]));
    make_glyphs(at);
    la_pl(at, LA_USER_TIM, GEM_RTS);
    la_pl(at, LA_NEXT_TIM, atari_peek(at, 0x400, 4));
    atari_poke(at, 0x400, 4, GEM_TIMER_CODE);
    la_pl(at, LA_USER_BUT, GEM_BUTTON_VECTOR);
    la_pl(at, LA_USER_MOT, GEM_RTS);
    la_pl(at, LA_USER_CUR, GEM_CURSOR_VECTOR);
    la_pw(at, LA_M_HID_CT, 1);
    gem_linea_create(at);
    gem_aes_create(at);
    return 1;
}

void atari_gem_destroy(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    if (!g) return;
    gem_aes_destroy(at);
    free(g->text_buffer);
    free(g);
    at->gem = NULL;
}

void atari_gem_resolution(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    if (!g) return;
    g->cursor_drawn = 0; /* the screen was cleared */
    la_pw(at, LA_GCURX, la_w(at, LA_V_REZ_HZ) / 2);
    la_pw(at, LA_GCURY, la_w(at, LA_V_REZ_VT) / 2);
    la_pw(at, LA_CUR_X, la_w(at, LA_GCURX));
    la_pw(at, LA_CUR_Y, la_w(at, LA_GCURY));
    gem_tables(at);
    gem_vdi_reset(at);
    gem_aes_resolution(at);
}

void atari_gem_terminate(xxemul_atari *at, int process)
{
    atari_gem *g = at->gem;
    if (!g) return;
    for (int i = 2; i <= GEM_WORKSTATIONS; ++i)
        if (g->ws[i].used && g->ws[i].owner == process) g->ws[i].used = 0;
    gem_aes_terminate(at, process);
    /* vectors into the memory of the process must not be called any more */
    for (int i = 0; i < 4; ++i) {
        static const int16_t offset[4] = {LA_USER_TIM, LA_USER_BUT, LA_USER_MOT, LA_USER_CUR};
        static const uint32_t normal[4] = {GEM_RTS, GEM_BUTTON_VECTOR, GEM_RTS, GEM_CURSOR_VECTOR};
        uint32_t v = la_l(at, offset[i]) & 0xffffffu;
        for (unsigned k = 0; k < at->tos->block_count; ++k) {
            const tos_block *b = &at->tos->block[k];
            if (b->owner == process && v >= b->address && v - b->address < b->size) la_pl(at, offset[i], normal[i]);
        }
    }
}

void atari_gem_program(xxemul_atari *at, const char *name)
{
    size_t length = strlen(name);
    const char *extension = length > 4 ? name + length - 4 : "";
    atari_gem *g = at->gem;
    if (!g) return;
    if (!strcmp(extension, ".TOS") || !strcmp(extension, ".TTP")) return;
    if (!at->h.mono && name[0] && name[1] == ':') { /* the resolution the desktop was saved with */
        char path[20];
        uint32_t size = 0;
        uint8_t *text;
        snprintf(path, sizeof(path), "%c:\\DESKTOP.INF", name[0]);
        text = tos_read_file(at, path, &size);
        for (uint32_t i = 0; text && i + 8 <= size; ++i)
            if (text[i] == '#' && text[i + 1] == 'E' && (i == 0 || text[i - 1] == '\n')) {
                int rez = (text[i + 7] & 3) - 1;
                if ((rez == 0 || rez == 1) && rez != at->tos->rez && text[i + 5] == ' ') tos_set_resolution(at, rez);
                break;
            }
        free(text);
    }
    gem_aes_desktop(at);
}
