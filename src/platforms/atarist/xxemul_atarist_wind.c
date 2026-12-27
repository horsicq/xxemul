/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The AES of the built-in GEM: windows, the menu bar, the screen manager that
 * serves both while a program waits for an event, the events themselves and
 * the file selector. */
#include "xxemul_atarist_gem.h"
#include <ctype.h>
#include <stdio.h>

enum { W_NAME = 1, W_CLOSER = 2, W_FULLER = 4, W_MOVER = 8, W_INFO = 16, W_SIZER = 32, W_UP = 64, W_DOWN = 128, W_VSLIDE = 256, W_LEFT = 512, W_RIGHT = 1024, W_HSLIDE = 2048 };
enum { P_NONE, P_CLOSER, P_TITLE, P_FULLER, P_INFO, P_WORK, P_SIZER, P_UP, P_DOWN, P_VBAR, P_VELEV, P_LEFT, P_RIGHT, P_HBAR, P_HELEV };
enum { M_IDLE, M_MENU, M_DRAG, M_SIZE, M_VELEV, M_HELEV, M_HOLD };
enum { MU_KEYBD = 1, MU_BUTTON = 2, MU_M1 = 4, MU_M2 = 8, MU_MESAG = 16, MU_TIMER = 32 };

static const uint16_t double_click_ms[5] = {450, 330, 275, 220, 165};

/* --- rectangles ------------------------------------------------------------------------ */

static gem_rect rect_of(int x, int y, int w, int h)
{
    gem_rect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}

static int bar_height(const atari_gem *g) { return g->hchar + 3; }

gem_rect aes_desk(xxemul_atari *at)
{
    gem_rect r = aes_screen_rect(at);
    r.y = bar_height(at->gem);
    r.h -= r.y;
    return r;
}

/* Takes a rectangle out of a list of them. */
static int subtract(gem_rect *list, int count, const gem_rect *cut)
{
    gem_rect out[GEM_RECTS];
    int n = 0;
    for (int i = 0; i < count; ++i) {
        gem_rect r = list[i], c = list[i], piece[4];
        if (!aes_rect_and(&c, cut)) {
            if (n < GEM_RECTS) out[n++] = r;
            continue;
        }
        piece[0] = rect_of(r.x, r.y, r.w, c.y - r.y);
        piece[1] = rect_of(r.x, c.y + c.h, r.w, r.y + r.h - c.y - c.h);
        piece[2] = rect_of(r.x, c.y, c.x - r.x, c.h);
        piece[3] = rect_of(c.x + c.w, c.y, r.x + r.w - c.x - c.w, c.h);
        for (int k = 0; k < 4; ++k)
            if (piece[k].w > 0 && piece[k].h > 0 && n < GEM_RECTS) out[n++] = piece[k];
    }
    memcpy(list, out, (size_t)n * sizeof(out[0]));
    return n;
}

/* A window with its shadow, two pixels to the right and below. */
static gem_rect shadowed(gem_rect r)
{
    r.w += 2;
    r.h += 2;
    return r;
}

/* --- windows ----------------------------------------------------------------------------- */

static gem_window *window_of(atari_gem *g, int handle) { return handle > 0 && handle < GEM_WINDOWS && g->window[handle].used ? &g->window[handle] : NULL; }

static int top_window(const atari_gem *g) { return g->order_count ? g->order[g->order_count - 1] : 0; }

static void order_remove(atari_gem *g, int handle)
{
    int n = 0;
    for (int i = 0; i < g->order_count; ++i)
        if (g->order[i] != handle) g->order[n++] = g->order[i];
    g->order_count = n;
}

static void borders(const atari_gem *g, int kind, int *top, int *right, int *bottom)
{
    *top = kind & (W_NAME | W_CLOSER | W_FULLER | W_MOVER) ? g->hbox : 1;
    if (kind & W_INFO) *top += g->hbox - 1;
    *right = kind & (W_UP | W_DOWN | W_VSLIDE | W_SIZER) ? g->wbox + 3 : 1;
    *bottom = kind & (W_LEFT | W_RIGHT | W_HSLIDE | W_SIZER) ? g->hbox : 1;
}

static gem_rect work_of(const atari_gem *g, int kind, gem_rect o)
{
    int top, right, bottom;
    borders(g, kind, &top, &right, &bottom);
    return rect_of(o.x + 1, o.y + top, o.w - 1 - right, o.h - top - bottom);
}

/* Where a part of a window is; an empty rectangle: it has none. The parts
 * share the lines between them. */
static gem_rect part_rect(const atari_gem *g, const gem_window *w, int part)
{
    gem_rect o = w->current, r = rect_of(0, 0, 0, 0), bar;
    int top, right, bottom, kind = w->kind, bw = g->wbox + 3, bh = g->hbox, title = kind & (W_NAME | W_CLOSER | W_FULLER | W_MOVER);
    int vx, hy, vy0, vy1, hx1, size, length, room, position;
    borders(g, kind, &top, &right, &bottom);
    vx = o.x + o.w - bw;
    hy = o.y + o.h - bh;
    vy0 = o.y + top - 1;
    vy1 = bottom > 1 ? hy : o.y + o.h - 1;
    hx1 = right > 1 ? vx : o.x + o.w - 1;
    switch (part) {
        case P_CLOSER:
            if (title && (kind & W_CLOSER)) r = rect_of(o.x, o.y, bw, bh);
            break;
        case P_FULLER:
            if (title && (kind & W_FULLER)) r = rect_of(o.x + o.w - bw, o.y, bw, bh);
            break;
        case P_TITLE:
            if (!title) break;
            r = rect_of(o.x, o.y, o.w, bh);
            if (kind & W_CLOSER) { /* the boxes of the title line have their own borders */
                r.x += bw;
                r.w -= bw;
            }
            if (kind & W_FULLER) r.w -= bw;
            break;
        case P_INFO:
            if (kind & W_INFO) r = rect_of(o.x, o.y + (title ? bh - 1 : 0), o.w, bh);
            break;
        case P_WORK: r = work_of(g, kind, o); break;
        case P_SIZER:
            if (right > 1 && bottom > 1) r = rect_of(vx, hy, bw, bh);
            break;
        case P_UP:
            if (kind & W_UP) r = rect_of(vx, vy0, bw, bh);
            break;
        case P_DOWN:
            if (kind & W_DOWN) r = rect_of(vx, vy1 - bh + 1, bw, bh);
            break;
        case P_VBAR:
            if (right > 1) {
                int y0 = vy0 + (kind & W_UP ? bh - 1 : 0), y1 = vy1 - (kind & W_DOWN ? bh - 1 : 0);
                r = rect_of(vx, y0, bw, y1 - y0 + 1);
            }
            break;
        case P_VELEV:
            if (!(kind & W_VSLIDE)) break;
            bar = part_rect(g, w, P_VBAR);
            size = w->vsize < 0 ? 0 : w->vsize > 1000 ? 1000 : w->vsize;
            length = (int)((long)bar.h * size / 1000);
            if (length < bh) length = bh;
            if (length > bar.h) length = bar.h;
            room = bar.h - length;
            position = (int)((long)room * (w->vslide < 0 ? 0 : w->vslide > 1000 ? 1000 : w->vslide) / 1000);
            r = rect_of(bar.x, bar.y + position, bw, length);
            break;
        case P_LEFT:
            if (kind & W_LEFT) r = rect_of(o.x, hy, bw, bh);
            break;
        case P_RIGHT:
            if (kind & W_RIGHT) r = rect_of(hx1 - bw + 1, hy, bw, bh);
            break;
        case P_HBAR:
            if (bottom > 1) {
                int x0 = o.x + (kind & W_LEFT ? bw - 1 : 0), x1 = hx1 - (kind & W_RIGHT ? bw - 1 : 0);
                r = rect_of(x0, hy, x1 - x0 + 1, bh);
            }
            break;
        case P_HELEV:
            if (!(kind & W_HSLIDE)) break;
            bar = part_rect(g, w, P_HBAR);
            size = w->hsize < 0 ? 0 : w->hsize > 1000 ? 1000 : w->hsize;
            length = (int)((long)bar.w * size / 1000);
            if (length < bw) length = bw;
            if (length > bar.w) length = bar.w;
            room = bar.w - length;
            position = (int)((long)room * (w->hslide < 0 ? 0 : w->hslide > 1000 ? 1000 : w->hslide) / 1000);
            r = rect_of(bar.x + position, bar.y, length, bh);
            break;
        default: break;
    }
    if (r.w < 1 || r.h < 1) r = rect_of(0, 0, 0, 0);
    return r;
}

static int part_at(const atari_gem *g, const gem_window *w, int x, int y)
{
    static const uint8_t order[] = {P_CLOSER, P_FULLER, P_TITLE, P_INFO, P_SIZER, P_UP, P_DOWN, P_VELEV, P_VBAR, P_LEFT, P_RIGHT, P_HELEV, P_HBAR, P_WORK};
    for (unsigned i = 0; i < sizeof(order); ++i) {
        gem_rect r = part_rect(g, w, order[i]);
        if (aes_inside(&r, x, y)) return order[i];
    }
    return P_NONE;
}

/* What can be seen of a window, or of the desktop (0). */
static int visible(xxemul_atari *at, int handle, gem_rect *list)
{
    atari_gem *g = at->gem;
    gem_rect desk = aes_desk(at);
    int count = 1, above = 0;
    if (handle == 0) list[0] = desk;
    else {
        const gem_window *w = window_of(g, handle);
        if (!w || !w->open) return 0;
        list[0] = shadowed(w->current);
        if (!aes_rect_and(&list[0], &desk)) return 0;
        above = g->order_count;
        for (int i = 0; i < g->order_count; ++i)
            if (g->order[i] == handle) above = i + 1;
    }
    for (int i = above; i < g->order_count && count; ++i) {
        gem_rect cut = shadowed(g->window[g->order[i]].current);
        count = subtract(list, count, &cut);
    }
    return count;
}

static void gadget(aes_draw *d, gem_rect r, int glyph, int pattern)
{
    const atari_gem *g = d->at->gem;
    char c = (char)glyph;
    if (r.w < 1) return;
    aes_fill(d, r.x, r.y, r.w, r.h, 1, pattern, 1);
    aes_box(d, r.x, r.y, r.w, r.h, 1, 1);
    if (glyph) aes_text(d, r.x + (r.w - g->wchar + 1) / 2, r.y + (r.h - g->hchar) / 2, &c, 1, 0, 1, 2);
}

static void frame_draw(aes_draw *d, int handle)
{
    xxemul_atari *at = d->at;
    atari_gem *g = at->gem;
    const gem_window *w = &g->window[handle];
    char text[GEM_TEXT];
    gem_rect r;
    int top = handle == top_window(g), kind = w->kind, room, length;
    aes_box(d, w->current.x, w->current.y, w->current.w, w->current.h, 1, 1);
    aes_fill(d, w->current.x + w->current.w, w->current.y + 2, 2, w->current.h, 1, 7, 1);
    aes_fill(d, w->current.x + 2, w->current.y + w->current.h, w->current.w, 2, 1, 7, 1);
    r = part_rect(g, w, P_TITLE);
    if (r.w) {
        gadget(d, r, 0, top ? 2 : 0);
        text[0] = ' ';
        aes_get_text(at, kind & W_NAME ? w->name : 0, text + 1, sizeof(text) - 2);
        length = (int)strlen(text);
        text[length++] = ' ';
        room = (r.w - 2) / g->wchar;
        if (length > room) length = room;
        if (length > 2) aes_text(d, r.x + (r.w - length * g->wchar) / 2, r.y + (r.h - g->hchar) / 2, text, length, 0, 1, 1);
    }
    gadget(d, part_rect(g, w, P_CLOSER), top ? 5 : 0, 0);
    gadget(d, part_rect(g, w, P_FULLER), top ? 7 : 0, 0);
    r = part_rect(g, w, P_INFO);
    if (r.w) {
        gadget(d, r, 0, 0);
        aes_get_text(at, w->info, text, sizeof(text));
        length = (int)strlen(text);
        room = (r.w - 2) / g->wchar - 1;
        if (length > room) length = room;
        aes_text(d, r.x + g->wchar, r.y + (r.h - g->hchar) / 2, text, length, 0, 1, 2);
    }
    r = part_rect(g, w, P_VBAR);
    if (r.w) {
        gadget(d, r, 0, top && (kind & W_VSLIDE) ? 1 : 0);
        gadget(d, part_rect(g, w, P_VELEV), 0, 0);
        gadget(d, part_rect(g, w, P_UP), top ? 1 : 0, 0);
        gadget(d, part_rect(g, w, P_DOWN), top ? 2 : 0, 0);
    }
    r = part_rect(g, w, P_HBAR);
    if (r.w) {
        gadget(d, r, 0, top && (kind & W_HSLIDE) ? 1 : 0);
        gadget(d, part_rect(g, w, P_HELEV), 0, 0);
        gadget(d, part_rect(g, w, P_LEFT), top ? 4 : 0, 0);
        gadget(d, part_rect(g, w, P_RIGHT), top ? 3 : 0, 0);
    }
    gadget(d, part_rect(g, w, P_SIZER), top && (kind & W_SIZER) ? 6 : 0, 0);
}

/* Draws the frame of a window where it can be seen; with an area, only there. */
static void window_draw(xxemul_atari *at, int handle, const gem_rect *area)
{
    gem_rect list[GEM_RECTS];
    int count = visible(at, handle, list);
    for (int i = 0; i < count; ++i) {
        gem_clip clip;
        aes_draw d;
        if (area && !aes_rect_and(&list[i], area)) continue;
        aes_clip_of(&list[i], &clip);
        if (!aes_draw_begin(at, &d, &clip)) continue;
        frame_draw(&d, handle);
        aes_draw_end(&d);
    }
}

static void window_redraw(xxemul_atari *at, int handle, const gem_rect *area)
{
    atari_gem *g = at->gem;
    gem_rect list[GEM_RECTS], work = work_of(g, g->window[handle].kind, g->window[handle].current);
    int count = visible(at, handle, list), x0 = 0, y0 = 0, x1 = 0, y1 = 0, any = 0;
    for (int i = 0; i < count; ++i) {
        gem_rect r = list[i];
        if (!aes_rect_and(&r, &work) || (area && !aes_rect_and(&r, area))) continue;
        if (!any || r.x < x0) x0 = r.x;
        if (!any || r.y < y0) y0 = r.y;
        if (!any || r.x + r.w > x1) x1 = r.x + r.w;
        if (!any || r.y + r.h > y1) y1 = r.y + r.h;
        any = 1;
    }
    if (any) aes_message(at, WM_REDRAW, handle, x0, y0, x1 - x0, y1 - y0);
}

void aes_bar_draw(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    gem_rect r = aes_screen_rect(at);
    gem_clip clip;
    aes_draw d;
    gem_object root;
    r.h = bar_height(g);
    aes_clip_of(&r, &clip);
    if (!aes_draw_begin(at, &d, &clip)) return;
    aes_fill(&d, 0, 0, r.w, r.h - 1, 0, 0, 1);
    aes_fill(&d, 0, r.h - 1, r.w, 1, 1, 7, 1);
    aes_draw_end(&d);
    --clip.y1;
    if (g->menu && gem_object_read(at, g->menu, 0, &root) && root.head > 0) aes_tree_draw(at, g->menu, root.head, 8, &clip);
}

/* Draws again what an area of the screen shows: the desktop and the frames;
 * the programs are told to draw the insides of their windows. */
void aes_expose(xxemul_atari *at, const gem_rect *area, int skip)
{
    atari_gem *g = at->gem;
    gem_rect list[GEM_RECTS], bar = aes_screen_rect(at);
    int count = visible(at, 0, list);
    for (int i = 0; i < count; ++i) {
        gem_clip clip;
        if (!aes_rect_and(&list[i], area)) continue;
        aes_clip_of(&list[i], &clip);
        aes_tree_draw(at, g->desktop_tree, g->desktop_object, 8, &clip);
    }
    for (int i = 0; i < g->order_count; ++i) {
        gem_rect r = shadowed(g->window[g->order[i]].current);
        if (g->order[i] == skip || !aes_rect_and(&r, area)) continue;
        window_draw(at, g->order[i], area);
        window_redraw(at, g->order[i], area);
    }
    bar.h = bar_height(g);
    if (aes_rect_and(&bar, area)) aes_bar_draw(at);
}

static void menu_close(xxemul_atari *at, int keep_title);

static void window_close(xxemul_atari *at, int handle)
{
    atari_gem *g = at->gem;
    gem_window *w = window_of(g, handle);
    gem_rect old;
    int was_top = handle == top_window(g);
    if (!w || !w->open) return;
    w->open = 0;
    order_remove(g, handle);
    if (g->manager != M_IDLE && g->manager != M_MENU && g->manager_window == handle) g->manager = M_IDLE;
    old = shadowed(w->current);
    aes_expose(at, &old, -1);
    if (was_top && g->order_count) window_draw(at, top_window(g), NULL);
}

void aes_windows_reset(xxemul_atari *at, int process)
{
    atari_gem *g = at->gem;
    gem_rect desk;
    if (process < 0) {
        memset(g->window, 0, sizeof(g->window));
        g->order_count = 0;
        g->menu = 0;
        g->manager = M_IDLE;
        g->manager_shown.w = 0;
        g->update = g->mouse_control = 0;
        return;
    }
    if (g->manager == M_MENU) menu_close(at, 0);
    g->manager = M_IDLE;
    g->manager_shown.w = 0;
    for (int i = 1; i < GEM_WINDOWS; ++i)
        if (g->window[i].used && g->window[i].owner == process) {
            g->window[i].used = g->window[i].open = 0;
            order_remove(g, i);
        }
    if (g->menu_owner == process) g->menu = 0;
    g->desktop_tree = GEM_DESKTOP;
    g->desktop_object = 0;
    if (!g->desktop_shown) return;
    desk = aes_screen_rect(at);
    aes_expose(at, &desk, -1);
}

static gem_rect rect_in(const int16_t *p) { return rect_of(p[0], p[1], p[2], p[3]); }

static void rect_out(int16_t *out, gem_rect r)
{
    out[0] = (int16_t)r.x;
    out[1] = (int16_t)r.y;
    out[2] = (int16_t)r.w;
    out[3] = (int16_t)r.h;
}

static gem_rect sane(const atari_gem *g, gem_rect r)
{
    if (r.w < 3 * (g->wbox + 3)) r.w = 3 * (g->wbox + 3);
    if (r.h < 3 * g->hbox) r.h = 3 * g->hbox;
    if (r.w > 4096) r.w = 4096;
    if (r.h > 4096) r.h = 4096;
    if (r.x < -4096 || r.x > 4096) r.x = 0;
    if (r.y < -4096 || r.y > 4096) r.y = 0;
    return r;
}

static void window_top(xxemul_atari *at, int handle)
{
    atari_gem *g = at->gem;
    int old = top_window(g);
    if (old == handle) return;
    order_remove(g, handle);
    g->order[g->order_count++] = handle;
    if (old) window_draw(at, old, NULL);
    window_draw(at, handle, NULL);
    window_redraw(at, handle, NULL);
}

int aes_window_call(xxemul_atari *at, gem_frame *f)
{
    atari_gem *g = at->gem;
    const int16_t *in = f->in;
    int16_t *out = f->out;
    gem_window *w = window_of(g, in[0]);
    gem_rect r, old;
    int handle = in[0];
    out[0] = 1;
    switch (f->opcode) {
        case 100: /* wind_create */
            out[0] = -1;
            for (int i = 1; i < GEM_WINDOWS; ++i)
                if (!g->window[i].used) {
                    w = &g->window[i];
                    memset(w, 0, sizeof(*w));
                    w->used = 1;
                    w->kind = in[0];
                    w->owner = at->tos->current;
                    w->full = w->current = w->previous = sane(g, rect_in(in + 1));
                    w->hsize = w->vsize = -1;
                    out[0] = (int16_t)i;
                    break;
                }
            break;
        case 101: /* wind_open */
            if (!w || w->open) {
                out[0] = 0;
                break;
            }
            w->current = w->previous = sane(g, rect_in(in + 1));
            w->open = 1;
            handle = top_window(g);
            g->order[g->order_count++] = in[0];
            if (handle) window_draw(at, handle, NULL);
            window_draw(at, in[0], NULL);
            window_redraw(at, in[0], NULL);
            break;
        case 102: /* wind_close */
            if (!w || !w->open) out[0] = 0;
            else window_close(at, handle);
            break;
        case 103: /* wind_delete */
            if (!w) {
                out[0] = 0;
                break;
            }
            window_close(at, handle);
            w->used = 0;
            break;
        case 104: /* wind_get */
            out[1] = out[2] = out[3] = out[4] = 0;
            if (!w && handle != 0 && in[1] != 10 && in[1] != 17) {
                out[0] = 0;
                break;
            }
            switch (in[1]) {
                case 4: rect_out(out + 1, w ? work_of(g, w->kind, w->current) : aes_desk(at)); break;
                case 5: rect_out(out + 1, w ? w->current : aes_desk(at)); break;
                case 6: rect_out(out + 1, w ? w->previous : aes_desk(at)); break;
                case 7: rect_out(out + 1, w ? w->full : aes_desk(at)); break;
                case 8: out[1] = (int16_t)(w ? w->hslide : 0); break;
                case 9: out[1] = (int16_t)(w ? w->vslide : 0); break;
                case 10: out[1] = (int16_t)top_window(g); break;
                case 11: case 12:
                    if (in[1] == 11) {
                        gem_rect work = w ? work_of(g, w->kind, w->current) : aes_desk(at);
                        int count = visible(at, handle, g->list), n = 0;
                        for (int i = 0; i < count; ++i)
                            if (aes_rect_and(&g->list[i], &work)) g->list[n++] = g->list[i];
                        g->list_count = n;
                        g->list_next = 0;
                    }
                    if (g->list_next < g->list_count) rect_out(out + 1, g->list[g->list_next++]);
                    break;
                case 15: out[1] = (int16_t)(w ? w->hsize : 0); break;
                case 16: out[1] = (int16_t)(w ? w->vsize : 0); break;
                case 17:
                    out[1] = (int16_t)(GEM_SCREEN_BUFFER >> 16);
                    out[2] = (int16_t)(GEM_SCREEN_BUFFER & 0xffff);
                    out[3] = 0;
                    out[4] = (int16_t)GEM_SCREEN_BUFFER_SIZE;
                    break;
                default: out[0] = 0; break;
            }
            break;
        case 105: /* wind_set */
            if (in[1] == 14) { /* the tree of the desktop */
                uint32_t tree = ((uint32_t)(uint16_t)in[2] << 16) | (uint16_t)in[3];
                g->desktop_tree = tree ? tree : GEM_DESKTOP;
                g->desktop_object = tree ? in[4] : 0;
                break;
            }
            if (!w) {
                out[0] = 0;
                break;
            }
            switch (in[1]) {
                case 1: w->kind = in[2]; break;
                case 2:
                    w->name = ((uint32_t)(uint16_t)in[2] << 16) | (uint16_t)in[3];
                    r = part_rect(g, w, P_TITLE);
                    if (w->open) window_draw(at, handle, &r);
                    break;
                case 3:
                    w->info = ((uint32_t)(uint16_t)in[2] << 16) | (uint16_t)in[3];
                    r = part_rect(g, w, P_INFO);
                    if (w->open) window_draw(at, handle, &r);
                    break;
                case 5:
                    old = w->current;
                    r = sane(g, rect_in(in + 2));
                    if (!memcmp(&r, &old, sizeof(r))) break;
                    w->previous = old;
                    w->current = r;
                    if (!w->open) break;
                    old = shadowed(old);
                    r = shadowed(r);
                    aes_expose(at, &old, -1);
                    aes_expose(at, &r, -1);
                    break;
                case 8: case 9: case 15: case 16: {
                    int *value = in[1] == 8 ? &w->hslide : in[1] == 9 ? &w->vslide : in[1] == 15 ? &w->hsize : &w->vsize, v = in[2] < -1 ? -1 : in[2] > 1000 ? 1000 : in[2];
                    if (*value == v) break;
                    *value = v;
                    r = part_rect(g, w, in[1] == 8 || in[1] == 15 ? P_HBAR : P_VBAR);
                    if (w->open && r.w) window_draw(at, handle, &r);
                    break;
                }
                case 10:
                    if (w->open) window_top(at, handle);
                    break;
                default: break;
            }
            break;
        case 106: /* wind_find */
            out[0] = 0;
            for (int i = g->order_count - 1; i >= 0; --i)
                if (aes_inside(&g->window[g->order[i]].current, in[0], in[1])) {
                    out[0] = (int16_t)g->order[i];
                    break;
                }
            break;
        case 107: /* wind_update */
            switch (in[0]) {
                case 0: if (g->update > 0) --g->update; break;
                case 1: ++g->update; break;
                case 2: if (g->mouse_control > 0) --g->mouse_control; break;
                case 3: ++g->mouse_control; break;
                default: break;
            }
            break;
        case 108: { /* wind_calc */
            int top, right, bottom;
            borders(g, in[1], &top, &right, &bottom);
            r = rect_in(in + 2);
            if (in[0] == 0) r = rect_of(r.x - 1, r.y - top, r.w + 1 + right, r.h + top + bottom);
            else r = rect_of(r.x + 1, r.y + top, r.w - 1 - right, r.h - top - bottom);
            rect_out(out + 1, r);
            break;
        }
        default: out[0] = 0; break;
    }
    return AES_DONE;
}

/* --- the menu bar -------------------------------------------------------------------------- */

static int menu_parts(xxemul_atari *at, uint32_t tree, int *active, int *screen)
{
    gem_object root, bar;
    if (!tree || !gem_object_read(at, tree, 0, &root) || root.head <= 0 || !gem_object_read(at, tree, root.head, &bar) || bar.head <= 0 || bar.next <= 0) return 0;
    *active = bar.head;
    *screen = bar.next;
    return 1;
}

/* The title under a point and the box that belongs to it; -1: none. */
static int menu_title_at(xxemul_atari *at, int x, int y, int *box)
{
    atari_gem *g = at->gem;
    gem_object o, b;
    int active, screen, child;
    if (!menu_parts(at, g->menu, &active, &screen) || !gem_object_read(at, g->menu, active, &o) || !gem_object_read(at, g->menu, screen, &b)) return -1;
    child = b.head;
    for (int i = o.head, count = 0; i > 0 && i != active && child > 0 && child != screen && count < 64; ++count) {
        gem_rect r;
        if (!gem_object_read(at, g->menu, i, &o) || !gem_object_read(at, g->menu, child, &b)) return -1;
        aes_object_rect(at, g->menu, i, &r);
        if (aes_inside(&r, x, y)) {
            *box = child;
            return o.state & OS_DISABLED ? -1 : i;
        }
        i = o.next;
        child = b.next;
    }
    return -1;
}

static void menu_item_state(xxemul_atari *at, int item, int selected, int redraw)
{
    atari_gem *g = at->gem;
    gem_object o;
    if (item > 0 && gem_object_read(at, g->menu, item, &o)) gem_object_state(at, g->menu, item, selected ? o.state | OS_SELECTED : o.state & ~OS_SELECTED, redraw, NULL);
}

static void menu_open(xxemul_atari *at, int title, int box)
{
    atari_gem *g = at->gem;
    gem_rect r;
    gem_clip clip;
    menu_item_state(at, title, 1, 1);
    aes_object_rect(at, g->menu, box, &r);
    r = rect_of(r.x - 2, r.y - 2, r.w + 6, r.h + 6);
    aes_save(at, &g->under_menu, r);
    aes_clip_of(&r, &clip);
    aes_tree_draw(at, g->menu, box, 8, &clip);
    g->menu_title = title;
    g->menu_box = box;
    g->menu_item = -1;
    g->manager = M_MENU;
}

static void menu_close(xxemul_atari *at, int keep_title)
{
    atari_gem *g = at->gem;
    if (g->manager != M_MENU) return;
    aes_restore(at, &g->under_menu);
    menu_item_state(at, g->menu_item, 0, 0);
    if (!keep_title) menu_item_state(at, g->menu_title, 0, 1);
    g->menu_item = -1;
    g->manager = M_IDLE;
}

static void menu_track(xxemul_atari *at, int x, int y)
{
    atari_gem *g = at->gem;
    gem_object box, o;
    int item = -1, bx, by;
    if (y < bar_height(g) - 1) {
        int other, title = menu_title_at(at, x, y, &other);
        if (title > 0 && title != g->menu_title) {
            menu_close(at, 0);
            menu_open(at, title, other);
        }
        return;
    }
    if (!gem_object_read(at, g->menu, g->menu_box, &box)) return;
    gem_object_offset(at, g->menu, g->menu_box, &bx, &by);
    for (int i = box.head, count = 0; i > 0 && i != g->menu_box && count < 256 && gem_object_read(at, g->menu, i, &o); i = o.next, ++count) {
        gem_rect r = rect_of(bx + o.x, by + o.y, o.w, o.h);
        if (aes_inside(&r, x, y)) {
            if (!(o.state & OS_DISABLED) && !(o.flags & OF_HIDETREE)) item = i;
            break;
        }
    }
    if (item == g->menu_item) return;
    menu_item_state(at, g->menu_item, 0, 1);
    menu_item_state(at, item, 1, 1);
    g->menu_item = item;
}

/* Without accessories the first menu ends after its first entry. */
static void menu_fix(xxemul_atari *at, uint32_t tree)
{
    gem_object screen, box, o;
    int active, s, count = 0, second = -1, bottom = 0;
    if (!menu_parts(at, tree, &active, &s) || !gem_object_read(at, tree, s, &screen) || screen.head <= 0 || !gem_object_read(at, tree, screen.head, &box)) return;
    for (int i = box.head; i > 0 && i != screen.head && count < 16 && gem_object_read(at, tree, i, &o); i = o.next) {
        if (++count == 2) {
            second = i;
            bottom = o.y + o.h;
        }
    }
    if (count != 8 || second < 0 || !gem_object_read(at, tree, second, &o)) return;
    for (int i = o.next, n = 0; i > 0 && i != screen.head && n < 8 && gem_object_read(at, tree, i, &o); i = o.next, ++n) aes_set_w(at, tree, i, OB_FLAGS, o.flags | OF_HIDETREE);
    if (gem_object_read(at, tree, second, &o)) aes_set_w(at, tree, second, OB_STATE, o.state | OS_DISABLED);
    aes_set_w(at, tree, screen.head, OB_H, bottom);
}

int aes_menu_call(xxemul_atari *at, gem_frame *f)
{
    atari_gem *g = at->gem;
    const int16_t *in = f->in;
    uint32_t tree = f->ain[0];
    gem_object o;
    char text[GEM_TEXT];
    f->out[0] = 1;
    switch (f->opcode) {
        case 30: /* menu_bar */
            if (g->manager == M_MENU) menu_close(at, 0);
            if (in[0] == 1 && atari_memory(at, tree, 24 * 4, 1)) {
                g->menu = tree;
                g->menu_owner = at->tos->current;
                menu_fix(at, tree);
                aes_bar_draw(at);
            } else if (in[0] == 0) g->menu = 0;
            break;
        case 31: case 32: { /* menu_icheck, menu_ienable */
            int item = in[0] & 0x7fff, bit = f->opcode == 31 ? OS_CHECKED : OS_DISABLED, set = f->opcode == 31 ? in[1] != 0 : in[1] == 0;
            if (!gem_object_read(at, tree, item, &o)) break;
            aes_set_w(at, tree, item, OB_STATE, set ? o.state | bit : o.state & ~bit);
            if ((in[0] & 0x8000) && tree == g->menu && g->manager != M_MENU) aes_bar_draw(at);
            break;
        }
        case 33: /* menu_tnormal */
            if (!gem_object_read(at, tree, in[0], &o)) break;
            if (tree == g->menu && g->manager != M_MENU) gem_object_state(at, tree, in[0], in[1] ? o.state & ~OS_SELECTED : o.state | OS_SELECTED, 1, NULL);
            else aes_set_w(at, tree, in[0], OB_STATE, in[1] ? o.state & ~OS_SELECTED : o.state | OS_SELECTED);
            break;
        case 34: /* menu_text */
            if (!gem_object_read(at, tree, in[0], &o)) break;
            aes_get_text(at, f->ain[1], text, sizeof(text));
            aes_put_text(at, o.spec, text, 80);
            break;
        case 35: f->out[0] = -1; break; /* menu_register: there is no room for accessories */
        default: f->out[0] = 0; break;
    }
    return AES_DONE;
}

/* --- the screen manager --------------------------------------------------------------------- */

static void outline(xxemul_atari *at, const gem_rect *r)
{
    atari_gem *g = at->gem;
    if (g->manager_shown.w > 0 && (!r || memcmp(r, &g->manager_shown, sizeof(*r)))) {
        aes_xor_box(at, &g->manager_shown);
        g->manager_shown.w = 0;
    }
    if (r && g->manager_shown.w <= 0) {
        g->manager_shown = *r;
        aes_xor_box(at, r);
    }
}

static void arrow(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    aes_message(at, WM_ARROWED, g->manager_window, g->manager_part, 0, 0, 0);
    g->manager_clock = gem_milliseconds(at);
}

/* A press of the left button; 1: it was for the manager. */
static int manager_press(xxemul_atari *at, int x, int y)
{
    atari_gem *g = at->gem;
    gem_window *w;
    gem_rect r;
    int handle = 0, part;
    if (g->manager == M_MENU) {
        int box, item = g->menu_item, title = g->menu_title;
        if (item > 0) {
            menu_close(at, 1);
            aes_message(at, MN_SELECTED, title, item, 0, 0, 0);
        } else if (y >= bar_height(g) - 1 || menu_title_at(at, x, y, &box) < 0) menu_close(at, 0);
        return 1;
    }
    if (g->manager != M_IDLE) return 1;
    if (g->menu && y < bar_height(g)) return 1;
    for (int i = g->order_count - 1; i >= 0 && !handle; --i)
        if (aes_inside(&g->window[g->order[i]].current, x, y)) handle = g->order[i];
    if (!handle) return 0;
    w = &g->window[handle];
    if (handle != top_window(g)) {
        aes_message(at, WM_TOPPED, handle, 0, 0, 0, 0);
        return 1;
    }
    part = part_at(g, w, x, y);
    g->manager_window = handle;
    g->manager_shown.w = 0;
    switch (part) {
        case P_NONE: case P_WORK: return 0;
        case P_CLOSER: aes_message(at, WM_CLOSED, handle, 0, 0, 0, 0); break;
        case P_FULLER: aes_message(at, WM_FULLED, handle, 0, 0, 0, 0); break;
        case P_TITLE:
            if (!(w->kind & W_MOVER)) break;
            g->manager = M_DRAG;
            g->manager_box = w->current;
            g->manager_x = x - w->current.x;
            g->manager_y = y - w->current.y;
            break;
        case P_SIZER:
            if (!(w->kind & W_SIZER)) break;
            g->manager = M_SIZE;
            g->manager_box = w->current;
            g->manager_x = w->current.x + w->current.w - x;
            g->manager_y = w->current.y + w->current.h - y;
            break;
        case P_VELEV: case P_HELEV:
            r = part_rect(g, w, part);
            g->manager = part == P_VELEV ? M_VELEV : M_HELEV;
            g->manager_box = r;
            g->manager_x = x - r.x;
            g->manager_y = y - r.y;
            break;
        case P_UP: case P_DOWN: case P_LEFT: case P_RIGHT:
            g->manager = M_HOLD;
            g->manager_part = part == P_UP ? 2 : part == P_DOWN ? 3 : part == P_LEFT ? 6 : 7;
            arrow(at);
            break;
        case P_VBAR:
            r = part_rect(g, w, P_VELEV);
            if (r.w) aes_message(at, WM_ARROWED, handle, y < r.y ? 0 : 1, 0, 0, 0);
            break;
        case P_HBAR:
            r = part_rect(g, w, P_HELEV);
            if (r.w) aes_message(at, WM_ARROWED, handle, x < r.x ? 4 : 5, 0, 0, 0);
            break;
        default: break;
    }
    return 1;
}

static void manager_run(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    gem_window *w = window_of(g, g->manager_window);
    gem_rect box = g->manager_box, bar, desk = aes_desk(at);
    int x = la_w(at, LA_GCURX), y = la_w(at, LA_GCURY), down = g->raw_buttons & 1, other, title, room;
    switch (g->manager) {
        case M_IDLE:
            if (g->menu && !down && y < bar_height(g) - 1 && (title = menu_title_at(at, x, y, &other)) > 0) menu_open(at, title, other);
            return;
        case M_MENU: menu_track(at, x, y); return;
        case M_HOLD:
            if (!down || !w) g->manager = M_IDLE;
            else if (!g->message_count && gem_milliseconds(at) - g->manager_clock >= 100) arrow(at);
            return;
        default: break;
    }
    if (!w || !w->open) {
        outline(at, NULL);
        g->manager = M_IDLE;
        return;
    }
    switch (g->manager) {
        case M_DRAG:
            box.x = x - g->manager_x;
            box.y = y - g->manager_y;
            if (box.x > desk.x + desk.w - g->wbox) box.x = desk.x + desk.w - g->wbox;
            if (box.y > desk.y + desk.h - g->hbox) box.y = desk.y + desk.h - g->hbox;
            if (box.x < 0) box.x = 0;
            if (box.y < desk.y) box.y = desk.y;
            break;
        case M_SIZE:
            box.w = x + g->manager_x - box.x;
            box.h = y + g->manager_y - box.y;
            if (box.w < 5 * (g->wbox + 3)) box.w = 5 * (g->wbox + 3);
            if (box.h < 5 * g->hbox) box.h = 5 * g->hbox;
            break;
        case M_VELEV:
            bar = part_rect(g, w, P_VBAR);
            box.y = y - g->manager_y;
            if (box.y > bar.y + bar.h - box.h) box.y = bar.y + bar.h - box.h;
            if (box.y < bar.y) box.y = bar.y;
            break;
        default:
            bar = part_rect(g, w, P_HBAR);
            box.x = x - g->manager_x;
            if (box.x > bar.x + bar.w - box.w) box.x = bar.x + bar.w - box.w;
            if (box.x < bar.x) box.x = bar.x;
            break;
    }
    g->manager_box = box;
    if (down) {
        outline(at, &box);
        return;
    }
    outline(at, NULL);
    switch (g->manager) {
        case M_DRAG:
            if (box.x != w->current.x || box.y != w->current.y) aes_message(at, WM_MOVED, g->manager_window, box.x, box.y, box.w, box.h);
            break;
        case M_SIZE:
            if (box.w != w->current.w || box.h != w->current.h) aes_message(at, WM_SIZED, g->manager_window, box.x, box.y, box.w, box.h);
            break;
        case M_VELEV:
            room = bar.h - box.h;
            aes_message(at, WM_VSLID, g->manager_window, room > 0 ? (int)((long)(box.y - bar.y) * 1000 / room) : 0, 0, 0, 0);
            break;
        default:
            room = bar.w - box.w;
            aes_message(at, WM_HSLID, g->manager_window, room > 0 ? (int)((long)(box.x - bar.x) * 1000 / room) : 0, 0, 0, 0);
            break;
    }
    g->manager = M_IDLE;
}

/* --- events ------------------------------------------------------------------------------------ */

/* p is laid out as the input of evnt_multi. f->state: 0 the call starts,
 * 1 it waits, 2 a click came and more of them are counted. */
static int events(xxemul_atari *at, gem_frame *f, const int16_t *p, uint32_t buffer, int16_t *out)
{
    atari_gem *g = at->gem;
    int flags = p[0], happened = 0, enabled = !g->update && !g->mouse_control, pressed, fired = 0;
    int limit = p[1] & 0xff, either = (p[1] & 0x100) != 0, mask = p[2], wanted = p[3], x, y;
    uint32_t key;
    uint64_t now = gem_milliseconds(at);
    if (limit < 1) limit = 1;
    if (!enabled && g->manager != M_IDLE) {
        if (g->manager == M_MENU) menu_close(at, 0);
        outline(at, NULL);
        g->manager = M_IDLE;
    }
#define MATCH(b) (either ? ((b) & mask) != wanted : ((b) & mask) == wanted)
    if (f->state == 0) {
        f->state = 1;
        f->v[0] = 0;
        if ((flags & MU_BUTTON) && g->manager == M_IDLE && !g->button_count && MATCH(g->user_buttons)) {
            f->v[0] = 1;
            f->v[1] = la_w(at, LA_GCURX);
            f->v[2] = la_w(at, LA_GCURY);
            f->v[3] = g->user_buttons;
            fired = 1; /* it is so already: no more clicks are counted */
        }
    }
    while (!fired && g->button_count) {
        int before = g->user_buttons, match;
        (void)aes_button_step(at, &pressed);
        pressed &= ~before;
        if (enabled && (g->manager != M_IDLE || ((pressed & 1) && manager_press(at, g->click_x, g->click_y)))) {
            if ((pressed & 1) && g->manager == M_MENU) (void)manager_press(at, g->click_x, g->click_y);
            g->swallow |= g->raw_buttons & 1;
            g->user_buttons = g->raw_buttons & ~g->swallow;
            continue;
        }
        if (!(flags & MU_BUTTON)) continue;
        match = MATCH(g->user_buttons);
        if (f->state == 2) {
            if (match && !f->v[4] && ++f->v[0] >= limit) fired = 1;
            f->v[4] = match;
        } else if (match) {
            f->v[0] = 1;
            f->v[1] = pressed ? g->click_x : la_w(at, LA_GCURX);
            f->v[2] = pressed ? g->click_y : la_w(at, LA_GCURY);
            f->v[3] = g->user_buttons;
            f->v[4] = 1;
            if (limit > 1) {
                f->state = 2;
                f->v[5] = (int)(now & 0x3fffffff);
            } else fired = 1;
        }
    }
#undef MATCH
    if (f->state == 2 && !fired) {
        if (((now & 0x3fffffff) - (uint64_t)f->v[5]) < double_click_ms[g->double_click]) return AES_WAIT;
        fired = 1;
    }
    if (enabled) manager_run(at);
    x = la_w(at, LA_GCURX);
    y = la_w(at, LA_GCURY);
    out[1] = (int16_t)x;
    out[2] = (int16_t)y;
    out[3] = (int16_t)g->user_buttons;
    out[5] = out[6] = 0;
    if (fired) {
        happened |= MU_BUTTON;
        out[1] = (int16_t)f->v[1];
        out[2] = (int16_t)f->v[2];
        out[3] = (int16_t)f->v[3];
        out[6] = (int16_t)f->v[0];
    } else if (g->manager != M_IDLE) return AES_WAIT;
    if ((flags & MU_MESAG) && g->message_count) {
        if (atari_memory(at, buffer, 16, 1))
            for (int i = 0; i < 8; ++i) gem_pw(at, buffer + (uint32_t)i * 2, g->message[g->message_head][i]);
        g->message_head = (g->message_head + 1) % GEM_MESSAGES;
        --g->message_count;
        happened |= MU_MESAG;
    }
    if ((flags & MU_KEYBD) && tos_key_read(at, &key)) {
        out[5] = (int16_t)(((key >> 8) & 0xff00) | (key & 0xff));
        happened |= MU_KEYBD;
    }
    if (flags & MU_M1) {
        gem_rect r = rect_in(p + 5);
        if (aes_inside(&r, x, y) == !p[4]) happened |= MU_M1;
    }
    if (flags & MU_M2) {
        gem_rect r = rect_in(p + 10);
        if (aes_inside(&r, x, y) == !p[9]) happened |= MU_M2;
    }
    if ((flags & MU_TIMER) && now - f->clock >= (((uint32_t)(uint16_t)p[15] << 16) | (uint16_t)p[14])) happened |= MU_TIMER;
    if (!happened) return AES_WAIT;
    out[0] = (int16_t)happened;
    out[4] = (int16_t)(at->tos->shift & 15);
    return AES_DONE;
}

int aes_event_call(xxemul_atari *at, gem_frame *f)
{
    atari_gem *g = at->gem;
    int16_t p[16], out[8];
    int result;
    memset(p, 0, sizeof(p));
    memset(out, 0, sizeof(out));
    switch (f->opcode) {
        case 20: p[0] = MU_KEYBD; break;
        case 21:
            p[0] = MU_BUTTON;
            memcpy(p + 1, f->in, 3 * sizeof(p[0]));
            break;
        case 22:
            p[0] = MU_M1;
            memcpy(p + 4, f->in, 5 * sizeof(p[0]));
            break;
        case 23: p[0] = MU_MESAG; break;
        case 24:
            p[0] = MU_TIMER;
            p[14] = f->in[0];
            p[15] = f->in[1];
            break;
        case 25: memcpy(p, f->in, sizeof(p)); break;
        default: /* evnt_dclick */
            if (f->in[1]) g->double_click = f->in[0] < 0 ? 0 : f->in[0] > 4 ? 4 : f->in[0];
            f->out[0] = (int16_t)g->double_click;
            return AES_DONE;
    }
    result = events(at, f, p, f->ain[0], out);
    if (result != AES_DONE) return result;
    memcpy(f->out, out, sizeof(out));
    switch (f->opcode) {
        case 20: f->out[0] = out[5]; break;
        case 21: f->out[0] = out[6]; break;
        case 25: break;
        default: f->out[0] = 1; break;
    }
    return AES_DONE;
}

/* --- the file selector ---------------------------------------------------------------------------- */

enum {
    FS_TITLE = 1, FS_DIR_LABEL, FS_PATH, FS_NAME_LABEL, FS_NAME, FS_OK, FS_CANCEL, FS_LIST, FS_UP, FS_BAR, FS_DOWN, FS_PARENT, FS_DRIVES,
    FS_ROWS = 9, FS_FIELD = 34,
    FS_TED = GEM_FSEL + 0x4c0, FS_STRINGS = GEM_FSEL + 0x500, FS_PATH_TEXT = FS_STRINGS + 0x80, FS_PATH_TMPL = FS_STRINGS + 0xc0, FS_NAME_TEXT = FS_STRINGS + 0x100,
    FS_NAME_TMPL = FS_STRINGS + 0x110, FS_VALID = FS_STRINGS + 0x120, FS_ENTRY_TEXT = FS_STRINGS + 0x140, FS_DRIVE_TEXT = FS_STRINGS + 0x200
};

static int part_match(const char *p, size_t pn, const char *s, size_t sn)
{
    for (size_t i = 0; i < pn; ++i) {
        if (p[i] == '*') return 1;
        if (i >= sn || (p[i] != '?' && toupper((unsigned char)p[i]) != toupper((unsigned char)s[i]))) return 0;
    }
    return pn == sn;
}

static int name_match(const char *pattern, const char *name)
{
    const char *pd = strrchr(pattern, '.'), *nd = strrchr(name, '.');
    size_t pn = pd ? (size_t)(pd - pattern) : strlen(pattern), nn = nd ? (size_t)(nd - name) : strlen(name);
    return part_match(pattern, pn, name, nn) && part_match(pd ? pd + 1 : "", pd ? strlen(pd + 1) : 0, nd ? nd + 1 : "", nd ? strlen(nd + 1) : 0);
}

static int entry_order(const void *a, const void *b)
{
    const tos_entry *x = a, *y = b;
    if ((x->attributes ^ y->attributes) & 0x10) return x->attributes & 0x10 ? -1 : 1;
    return strcmp(x->name, y->name);
}

static void fsel_load(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    int count, n = 0;
    free(g->files);
    g->files = NULL;
    count = tos_list(at, (unsigned)g->file_drive, g->file_path, "*.*", 0x10, &g->files);
    if (count < 0 || !g->files) count = 0;
    for (int i = 0; i < count; ++i) {
        const tos_entry *e = &g->files[i];
        if (e->name[0] == '.' || (e->attributes & 0x08)) continue;
        if (!(e->attributes & 0x10) && !name_match(g->file_mask, e->name)) continue;
        g->files[n++] = *e;
    }
    if (n) qsort(g->files, (size_t)n, sizeof(g->files[0]), entry_order);
    g->file_count = n;
    g->file_top = 0;
}

/* "A:\DIR\*.TXT" becomes the drive, the folder and the mask. */
static void fsel_parse(xxemul_atari *at, const char *path)
{
    atari_gem *g = at->gem;
    char directory[TOS_PATH], out[TOS_PATH];
    const char *mask = strrchr(path, '\\');
    unsigned drive = 0;
    size_t length;
    if (!mask) mask = path[0] && path[1] == ':' ? path + 1 : NULL;
    length = mask ? (size_t)(mask + 1 - path) : 0;
    memcpy(directory, path, length);
    directory[length] = 0;
    mask = mask ? mask + 1 : path;
    snprintf(g->file_mask, sizeof(g->file_mask), "%s", *mask ? mask : "*.*");
    for (char *c = g->file_mask; *c; ++c) *c = (char)toupper((unsigned char)*c);
    if (!tos_split_path(at, directory, &drive, out)) {
        drive = at->tos->process[at->tos->current].drive;
        out[0] = 0;
    }
    g->file_drive = (int)drive;
    snprintf(g->file_path, sizeof(g->file_path), "%s", out);
}

static void fsel_show_path(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    char text[TOS_PATH + 32];
    snprintf(text, sizeof(text), "%c:%s\\%s", 'A' + g->file_drive, g->file_path, g->file_mask);
    aes_put_text(at, FS_PATH_TEXT, text, FS_FIELD + 1);
}

static void fsel_fill(xxemul_atari *at, int first_entry)
{
    atari_gem *g = at->gem;
    for (int i = 0; i < FS_ROWS; ++i) {
        char text[20];
        int index = g->file_top + i;
        if (index < g->file_count) snprintf(text, sizeof(text), " %c%-12.12s", g->files[index].attributes & 0x10 ? 7 : ' ', g->files[index].name);
        else text[0] = 0;
        aes_put_text(at, FS_ENTRY_TEXT + (uint32_t)i * 16, text, 16);
        aes_set_w(at, GEM_FSEL, first_entry + i, OB_FLAGS, (index < g->file_count ? OF_TOUCHEXIT : 0) | (i == FS_ROWS - 1 ? OF_LASTOB : 0));
        aes_set_w(at, GEM_FSEL, first_entry + i, OB_STATE, 0);
    }
}

static void fsel_ted(xxemul_atari *at, int index, uint32_t text, uint32_t tmpl, int length)
{
    uint32_t t = FS_TED + (uint32_t)index * 28;
    char line[FS_FIELD + 1];
    memset(line, '_', (size_t)length);
    line[length] = 0;
    aes_put_text(at, tmpl, line, sizeof(line));
    gem_pl(at, t, text);
    gem_pl(at, t + 4, tmpl);
    gem_pl(at, t + 8, FS_VALID);
    gem_pw(at, t + 12, 3);
    gem_pw(at, t + 14, 0);
    gem_pw(at, t + 16, 0);
    gem_pw(at, t + 18, 0x1180);
    gem_pw(at, t + 20, 0);
    gem_pw(at, t + 22, 0);
    gem_pw(at, t + 24, length + 1);
    gem_pw(at, t + 26, length + 1);
}

/* Builds the tree; gives the number of its first entry. */
static int fsel_build(xxemul_atari *at, const char *label, const char *name)
{
    atari_gem *g = at->gem;
    static const char *const fixed[] = {"Directory:", "Selection:", "OK", "Cancel", ".."};
    uint32_t tree = GEM_FSEL, string[5], title = FS_STRINGS + 0x40, drives = 0;
    gem_rect screen = aes_screen_rect(at);
    int cw = g->wchar, ch = g->hchar, w = 38 * cw, h, count = 0, letters[16], first, index;
    tos_drive_exists(at, &drives);
    for (int i = 0; i < 16; ++i)
        if (drives & (1u << i)) letters[count++] = i;
    first = FS_DRIVES + count;
    h = (count > 7 ? 17 : 15) * ch + ch / 2;
    for (int i = 0; i < 5; ++i) {
        string[i] = FS_STRINGS + (uint32_t)i * 12;
        aes_put_text(at, string[i], fixed[i], 12);
    }
    aes_put_text(at, title, label, 36);
    aes_put_text(at, FS_VALID, "p", 2);
    aes_put_text(at, FS_NAME_TEXT, name, 13);
    fsel_ted(at, 0, FS_PATH_TEXT, FS_PATH_TMPL, FS_FIELD);
    fsel_ted(at, 1, FS_NAME_TEXT, FS_NAME_TMPL, 12);
    aes_make_object(at, tree, 0, -1, 1, first - 1, G_BOX, 0, OS_OUTLINED, 0x00021100, (screen.w - w) / 2, (screen.h - h) / 2 + ch / 2, w, h);
    aes_make_object(at, tree, FS_TITLE, FS_TITLE + 1, -1, -1, G_STRING, 0, 0, title, (38 - (int)strlen(label)) / 2 * cw, ch / 2, (int)strlen(label) * cw, ch);
    aes_make_object(at, tree, FS_DIR_LABEL, FS_DIR_LABEL + 1, -1, -1, G_STRING, 0, 0, string[0], 2 * cw, 2 * ch, 10 * cw, ch);
    aes_make_object(at, tree, FS_PATH, FS_PATH + 1, -1, -1, G_FTEXT, OF_EDITABLE, 0, FS_TED, 2 * cw, 3 * ch, FS_FIELD * cw, ch);
    aes_make_object(at, tree, FS_NAME_LABEL, FS_NAME_LABEL + 1, -1, -1, G_STRING, 0, 0, string[1], 22 * cw, 5 * ch, 10 * cw, ch);
    aes_make_object(at, tree, FS_NAME, FS_NAME + 1, -1, -1, G_FTEXT, OF_EDITABLE, 0, FS_TED + 28, 22 * cw, 6 * ch, 12 * cw, ch);
    aes_make_object(at, tree, FS_OK, FS_OK + 1, -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT | OF_DEFAULT, 0, string[2], 22 * cw, 8 * ch + ch / 2, 8 * cw, ch);
    aes_make_object(at, tree, FS_CANCEL, FS_CANCEL + 1, -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT, 0, string[3], 22 * cw, 10 * ch + ch / 2, 8 * cw, ch);
    aes_make_object(at, tree, FS_LIST, FS_LIST + 1, first, first + FS_ROWS - 1, G_BOX, 0, 0, 0x00ff1100, 2 * cw, 5 * ch, 16 * cw, FS_ROWS * ch);
    aes_make_object(at, tree, FS_UP, FS_UP + 1, -1, -1, G_BOXCHAR, OF_TOUCHEXIT, 0, 0x01ff1100, 18 * cw + 1, 5 * ch - 1, 2 * cw, ch + 2);
    aes_make_object(at, tree, FS_BAR, FS_BAR + 1, -1, -1, G_BOX, 0, 0, 0x00ff1111, 18 * cw + 1, 6 * ch, 2 * cw, (FS_ROWS - 2) * ch);
    aes_make_object(at, tree, FS_DOWN, FS_DOWN + 1, -1, -1, G_BOXCHAR, OF_TOUCHEXIT, 0, 0x02ff1100, 18 * cw + 1, (4 + FS_ROWS) * ch - 1, 2 * cw, ch + 2);
    aes_make_object(at, tree, FS_PARENT, count ? FS_PARENT + 1 : 0, -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT, 0, string[4], 32 * cw, 8 * ch + ch / 2, 4 * cw, ch);
    for (int i = 0; i < count; ++i) {
        index = FS_DRIVES + i;
        aes_make_object(at, tree, index, i + 1 < count ? index + 1 : 0, -1, -1, G_BOXCHAR, OF_SELECTABLE | OF_RBUTTON | OF_TOUCHEXIT, letters[i] == g->file_drive ? OS_SELECTED : 0,
                        ((uint32_t)('A' + letters[i]) << 24) | 0x00ff1100, (22 + (i % 7) * 2) * cw, (12 + (i / 7) * 2) * ch + ch / 2, 2 * cw - 2, ch + 2);
        atari_poke(at, FS_DRIVE_TEXT + (uint32_t)i, 1, (uint32_t)letters[i]);
    }
    for (int i = 0; i < FS_ROWS; ++i) {
        index = first + i;
        aes_make_object(at, tree, index, i + 1 < FS_ROWS ? index + 1 : FS_LIST, -1, -1, G_STRING, 0, 0, FS_ENTRY_TEXT + (uint32_t)i * 16, 0, i * ch, 16 * cw, ch);
    }
    return first;
}

static void fsel_draw(xxemul_atari *at)
{
    gem_rect r;
    gem_clip clip;
    aes_object_rect(at, GEM_FSEL, 0, &r);
    r = rect_of(r.x - 4, r.y - 4, r.w + 8, r.h + 8);
    aes_clip_of(&r, &clip);
    aes_tree_draw(at, GEM_FSEL, 0, 8, &clip);
}

int aes_fsel_call(xxemul_atari *at, gem_frame *f)
{
    atari_gem *g = at->gem;
    char text[TOS_PATH], name[16];
    gem_rect r;
    int result, object, first = f->v[1], count = first - FS_DRIVES, finish = -1;
    if (f->state == 0) {
        aes_get_text(at, f->ain[0], text, sizeof(text));
        aes_get_text(at, f->ain[1], name, sizeof(name));
        fsel_parse(at, text);
        fsel_load(at);
        if (f->opcode == 91) aes_get_text(at, f->ain[2], text, 36);
        else snprintf(text, sizeof(text), "ITEM SELECTOR");
        first = f->v[1] = fsel_build(at, text, name);
        fsel_show_path(at);
        fsel_fill(at, first);
        aes_object_rect(at, GEM_FSEL, 0, &r);
        aes_save(at, &g->under_dialog, rect_of(r.x - 4, r.y - 4, r.w + 8, r.h + 8));
        aes_dialog_reset(at);
        fsel_draw(at);
        f->state = 1;
        return AES_AGAIN;
    }
    result = aes_dialog(at, GEM_FSEL, FS_NAME, &f->v[0]);
    if (result != AES_DONE) return result;
    object = f->v[0] & 0x7fff;
    aes_get_text(at, FS_PATH_TEXT, text, sizeof(text));
    if (object == FS_CANCEL) finish = 0;
    else if (object == FS_OK) {
        char shown[TOS_PATH + 32], cut[FS_FIELD + 1];
        snprintf(shown, sizeof(shown), "%c:%s\\%s", 'A' + g->file_drive, g->file_path, g->file_mask);
        snprintf(cut, sizeof(cut), "%s", shown);
        if (strcmp(cut, text)) { /* another folder was typed */
            fsel_parse(at, text);
            fsel_load(at);
        } else finish = 1;
    } else if (object == FS_UP) {
        if (g->file_top > 0) --g->file_top;
    } else if (object == FS_DOWN) {
        if (g->file_top + FS_ROWS < g->file_count) ++g->file_top;
    } else if (object == FS_PARENT) {
        char *end = strrchr(g->file_path, '\\');
        if (end) *end = 0;
        fsel_load(at);
    } else if (object >= FS_DRIVES && object < first && count > 0) {
        g->file_drive = (int)atari_peek(at, FS_DRIVE_TEXT + (uint32_t)(object - FS_DRIVES), 1) & 15;
        g->file_path[0] = 0;
        fsel_load(at);
    } else if (object >= first && object < first + FS_ROWS && g->file_top + object - first < g->file_count) {
        const tos_entry *e = &g->files[g->file_top + object - first];
        if (e->attributes & 0x10) {
            size_t used = strlen(g->file_path);
            if (used + strlen(e->name) + 2 < sizeof(g->file_path)) snprintf(g->file_path + used, sizeof(g->file_path) - used, "\\%s", e->name);
            fsel_load(at);
        } else {
            aes_put_text(at, FS_NAME_TEXT, e->name, 13);
            if (f->v[0] & 0x8000) finish = 1;
        }
    }
    if (finish < 0) {
        aes_set_w(at, GEM_FSEL, FS_OK, OB_STATE, 0);
        aes_set_w(at, GEM_FSEL, FS_PARENT, OB_STATE, 0);
        for (int i = 0; i < count; ++i) aes_set_w(at, GEM_FSEL, FS_DRIVES + i, OB_STATE, (int)atari_peek(at, FS_DRIVE_TEXT + (uint32_t)i, 1) == g->file_drive ? OS_SELECTED : 0);
        fsel_show_path(at);
        fsel_fill(at, first);
        aes_dialog_reset(at);
        fsel_draw(at);
        return AES_AGAIN;
    }
    aes_restore(at, &g->under_dialog);
    if (finish) {
        snprintf(text, sizeof(text), "%c:%s\\%s", 'A' + g->file_drive, g->file_path, g->file_mask);
        aes_put_text(at, f->ain[0], text, 128);
        aes_get_text(at, FS_NAME_TEXT, name, sizeof(name));
        aes_put_text(at, f->ain[1], name, 13);
    }
    free(g->files);
    g->files = NULL;
    g->file_count = 0;
    f->out[0] = 1;
    f->out[1] = (int16_t)finish;
    return AES_DONE;
}
