/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The AES of the built-in GEM: object trees, dialogs, resources and the
 * small services. Windows, menus, events and the file selector are in
 * xxemul_atarist_wind.c. A call that waits is made again by its stub, so each
 * of them keeps its state in the frame of the call. */
#include "xxemul_atarist_gem.h"
#include <ctype.h>
#include <stdio.h>

enum { DLG_START = 0, DLG_IDLE, DLG_CLICKS, DLG_WATCH };

typedef struct ted {
    uint32_t text, tmpl, valid;
    int font, just, color, thickness, txtlen, tmplen;
} ted;

static const uint16_t double_click_ms[5] = {450, 330, 275, 220, 165};

/* --- small things ------------------------------------------------------------------- */

gem_rect aes_screen_rect(xxemul_atari *at)
{
    gem_rect r = {0, 0, 320, 200};
    gem_surface s;
    if (gem_screen(at, &s)) {
        r.w = s.w;
        r.h = s.h;
    }
    return r;
}

int aes_rect_and(gem_rect *a, const gem_rect *b)
{
    int x0 = a->x > b->x ? a->x : b->x, y0 = a->y > b->y ? a->y : b->y;
    int x1 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w, y1 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
    a->x = x0;
    a->y = y0;
    a->w = x1 - x0;
    a->h = y1 - y0;
    return a->w > 0 && a->h > 0;
}

void aes_clip_of(const gem_rect *r, gem_clip *c)
{
    c->x0 = r->x;
    c->y0 = r->y;
    c->x1 = r->x + r->w - 1;
    c->y1 = r->y + r->h - 1;
}

int aes_inside(const gem_rect *r, int x, int y) { return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h; }

void aes_set_w(xxemul_atari *at, uint32_t tree, int index, int field, int value)
{
    if (index >= 0 && index < GEM_OBJECTS && atari_memory(at, gem_ob(tree, index), 24, 1)) gem_pw(at, gem_ob(tree, index) + (uint32_t)field, value);
}

void aes_get_text(xxemul_atari *at, uint32_t address, char *text, size_t capacity)
{
    if (!address) text[0] = 0;
    else (void)tos_guest_string(at, address, text, capacity);
}

void aes_put_text(xxemul_atari *at, uint32_t address, const char *text, size_t limit)
{
    size_t length = strlen(text);
    if (length >= limit) length = limit - 1;
    if (!atari_memory(at, address, (uint32_t)length + 1, 1)) return;
    for (size_t i = 0; i < length; ++i) atari_poke(at, address + (uint32_t)i, 1, (uint8_t)text[i]);
    atari_poke(at, address + (uint32_t)length, 1, 0);
}

/* Takes one change of the buttons out of the queue; 0: there is none. */
int aes_button_step(xxemul_atari *at, int *pressed)
{
    atari_gem *g = at->gem;
    const gem_button_event *e = &g->button[g->button_head];
    *pressed = 0;
    if (!g->button_count) return 0;
    if (e->buttons & ~g->raw_buttons) {
        *pressed = e->buttons & ~g->raw_buttons;
        g->click_x = e->x;
        g->click_y = e->y;
    }
    g->raw_buttons = e->buttons;
    g->button_head = (g->button_head + 1) % GEM_BUTTON_EVENTS;
    --g->button_count;
    g->swallow &= g->raw_buttons;
    g->user_buttons = g->raw_buttons & ~g->swallow;
    return 1;
}

int aes_buttons(xxemul_atari *at, int *pressed)
{
    atari_gem *g = at->gem;
    int down = 0, now;
    while (aes_button_step(at, &now)) down |= now;
    g->swallow &= g->raw_buttons;
    g->user_buttons = g->raw_buttons & ~g->swallow;
    if (pressed) *pressed = down;
    return g->raw_buttons;
}

void aes_message(xxemul_atari *at, int type, int a, int b, int c, int d, int e)
{
    atari_gem *g = at->gem;
    int16_t *m;
    if (type == WM_REDRAW) /* one redraw of a window is enough: the areas are joined */
        for (unsigned i = 0; i < g->message_count; ++i) {
            m = g->message[(g->message_head + i) % GEM_MESSAGES];
            if (m[0] == WM_REDRAW && m[3] == a) {
                int x1 = m[4] + m[6] > b + d ? m[4] + m[6] : b + d, y1 = m[5] + m[7] > c + e ? m[5] + m[7] : c + e;
                if (b < m[4]) m[4] = (int16_t)b;
                if (c < m[5]) m[5] = (int16_t)c;
                m[6] = (int16_t)(x1 - m[4]);
                m[7] = (int16_t)(y1 - m[5]);
                return;
            }
        }
    if (g->message_count == GEM_MESSAGES) return;
    m = g->message[(g->message_head + g->message_count++) % GEM_MESSAGES];
    m[0] = (int16_t)type;
    m[1] = 0;
    m[2] = 0;
    m[3] = (int16_t)a;
    m[4] = (int16_t)b;
    m[5] = (int16_t)c;
    m[6] = (int16_t)d;
    m[7] = (int16_t)e;
}

/* --- drawing -------------------------------------------------------------------------- */

int aes_draw_begin(xxemul_atari *at, aes_draw *d, const gem_clip *clip)
{
    d->at = at;
    if (!gem_screen(at, &d->s)) return 0;
    gem_screen_clip(&d->s, &d->clip);
    if (clip && !gem_clip_and(&d->clip, clip)) return 0;
    gem_cursor_hide(at);
    return 1;
}

void aes_draw_end(aes_draw *d) { gem_cursor_show(d->at); }

void aes_fill(aes_draw *d, int x, int y, int w, int h, int color, int pattern, int mode)
{
    gem_fill f;
    if (w < 1 || h < 1) return;
    if (pattern == 0) gem_solid(&f, 0, mode);
    else if (pattern >= 7) gem_solid(&f, gem_pixel_of(d->s.planes, color), mode);
    else gem_pattern(&f, 2, pattern, gem_pixel_of(d->s.planes, color), mode, NULL, d->s.planes);
    gem_fill_rect(&d->s, &d->clip, x, y, x + w - 1, y + h - 1, &f);
}

/* A frame of some thickness: inside the rectangle when positive, around it when negative. */
void aes_box(aes_draw *d, int x, int y, int w, int h, int thickness, int color)
{
    gem_fill f;
    int n = thickness < 0 ? -thickness : thickness;
    gem_solid(&f, gem_pixel_of(d->s.planes, color), 1);
    if (n > 32) n = 32;
    for (int i = 0; i < n; ++i) {
        int k = thickness < 0 ? -1 - i : i, x0 = x + k, y0 = y + k, x1 = x + w - 1 - k, y1 = y + h - 1 - k;
        if (x1 < x0 || y1 < y0) break;
        gem_fill_rect(&d->s, &d->clip, x0, y0, x1, y0, &f);
        gem_fill_rect(&d->s, &d->clip, x0, y1, x1, y1, &f);
        gem_fill_rect(&d->s, &d->clip, x0, y0, x0, y1, &f);
        gem_fill_rect(&d->s, &d->clip, x1, y0, x1, y1, &f);
    }
}

void aes_text(aes_draw *d, int x, int y, const char *text, int count, int small, int color, int mode)
{
    atari_gem *g = d->at->gem;
    gem_attr *a = &g->ws[0];
    if (count < 1) return;
    gem_set_font(d->at, a, small ? 0 : d->at->tos->rez == 2 ? 2 : 1, small ? 6 : g->hchar);
    a->text_effects = a->text_rotation = a->text_h = 0;
    a->text_v = 5;
    a->text_color = color;
    a->mode = mode;
    gem_text(d->at, &d->s, &d->clip, x, y, (const uint8_t *)text, count, a, NULL);
}

static void xor_area(aes_draw *d, int x, int y, int w, int h)
{
    gem_fill f;
    if (w < 1 || h < 1) return;
    gem_solid(&f, 1, 3);
    gem_fill_rect(&d->s, &d->clip, x, y, x + w - 1, y + h - 1, &f);
}

/* The dotted outline that follows the mouse. */
void aes_xor_box(xxemul_atari *at, const gem_rect *r)
{
    aes_draw d;
    uint16_t style;
    int x1 = r->x + r->w - 1, y1 = r->y + r->h - 1;
    if (r->w < 1 || r->h < 1 || !aes_draw_begin(at, &d, NULL)) return;
    style = 0x5555;
    gem_line(&d.s, &d.clip, r->x, r->y, x1, r->y, 1, 3, &style, 1);
    gem_line(&d.s, &d.clip, r->x, y1, x1, y1, 1, 3, &style, 1);
    if (r->h > 2) {
        style = 0x5555;
        gem_line(&d.s, &d.clip, r->x, r->y + 1, r->x, y1 - 1, 1, 3, &style, 1);
        style = 0x5555;
        gem_line(&d.s, &d.clip, x1, r->y + 1, x1, y1 - 1, 1, 3, &style, 1);
    }
    aes_draw_end(&d);
}

void aes_save(xxemul_atari *at, gem_saved *saved, gem_rect area)
{
    gem_surface s;
    gem_rect screen = aes_screen_rect(at);
    int x0, x1, bytes;
    saved->valid = 0;
    if (!aes_rect_and(&area, &screen) || !gem_screen(at, &s)) return;
    x0 = area.x >> 4;
    x1 = (area.x + area.w + 15) >> 4;
    bytes = (x1 - x0) * s.planes * 2;
    if ((size_t)bytes * (size_t)area.h > saved->capacity) {
        uint8_t *p = realloc(saved->data, (size_t)bytes * (size_t)area.h);
        if (!p) return;
        saved->data = p;
        saved->capacity = (size_t)bytes * (size_t)area.h;
    }
    gem_cursor_hide(at);
    for (int r = 0; r < area.h; ++r) memcpy(saved->data + (size_t)r * (size_t)bytes, s.mem + (area.y + r) * s.stride + x0 * s.planes * 2, (size_t)bytes);
    gem_cursor_show(at);
    saved->area.x = x0;
    saved->area.w = x1 - x0;
    saved->area.y = area.y;
    saved->area.h = area.h;
    saved->valid = s.planes;
}

void aes_restore(xxemul_atari *at, gem_saved *saved)
{
    gem_surface s;
    int bytes;
    if (!saved->valid || !gem_screen(at, &s) || s.planes != saved->valid || saved->area.y + saved->area.h > s.h ||
        (saved->area.x + saved->area.w) * s.planes * 2 > s.stride) {
        saved->valid = 0;
        return;
    }
    bytes = saved->area.w * s.planes * 2;
    gem_cursor_hide(at);
    for (int r = 0; r < saved->area.h; ++r) memcpy(s.mem + (saved->area.y + r) * s.stride + saved->area.x * s.planes * 2, saved->data + (size_t)r * (size_t)bytes, (size_t)bytes);
    gem_cursor_show(at);
    saved->valid = 0;
}

/* --- object trees ------------------------------------------------------------------------ */

int gem_object_read(xxemul_atari *at, uint32_t tree, int index, gem_object *o)
{
    const uint8_t *p;
    if (index < 0 || index >= GEM_OBJECTS || (p = atari_memory(at, gem_ob(tree, index), 24, 0)) == NULL) return 0;
    o->next = (int16_t)get16(p);
    o->head = (int16_t)get16(p + 2);
    o->tail = (int16_t)get16(p + 4);
    o->type = get16(p + 6) & 0xff;
    o->flags = get16(p + 8);
    o->state = get16(p + 10);
    o->spec = get32(p + 12);
    o->x = (int16_t)get16(p + 16);
    o->y = (int16_t)get16(p + 18);
    o->w = (int16_t)get16(p + 20);
    o->h = (int16_t)get16(p + 22);
    if (o->flags & OF_INDIRECT) o->spec = gem_l(at, o->spec);
    return 1;
}

int gem_object_parent(xxemul_atari *at, uint32_t tree, int index)
{
    gem_object o, n;
    if (index <= 0) return -1;
    for (int count = 0; count < GEM_OBJECTS; ++count) {
        if (!gem_object_read(at, tree, index, &o) || o.next < 0 || !gem_object_read(at, tree, o.next, &n)) return -1;
        if (n.tail == index) return o.next;
        index = o.next;
    }
    return -1;
}

void gem_object_offset(xxemul_atari *at, uint32_t tree, int index, int *x, int *y)
{
    gem_object o;
    *x = *y = 0;
    for (int level = 0; level < GEM_LEVELS && index >= 0 && gem_object_read(at, tree, index, &o); ++level) {
        *x += o.x;
        *y += o.y;
        index = gem_object_parent(at, tree, index);
    }
}

void aes_object_rect(xxemul_atari *at, uint32_t tree, int index, gem_rect *r)
{
    gem_object o;
    memset(r, 0, sizeof(*r));
    if (!gem_object_read(at, tree, index, &o)) return;
    gem_object_offset(at, tree, index, &r->x, &r->y);
    r->w = o.w;
    r->h = o.h;
}

/* The next object of a walk through a subtree, parents before children; -1 at the end. */
static int walk_next(xxemul_atari *at, uint32_t tree, int start, int index, int *level, int depth, int skip_children, int *x, int *y)
{
    gem_object o, n;
    if (!gem_object_read(at, tree, index, &o)) return -1;
    if (!skip_children && o.head >= 0 && *level < depth && *level + 1 < GEM_LEVELS) {
        x[*level + 1] = x[*level] + o.x;
        y[*level + 1] = y[*level] + o.y;
        ++*level;
        return o.head;
    }
    for (int count = 0; count < GEM_OBJECTS; ++count) {
        if (index == start || o.next < 0 || !gem_object_read(at, tree, o.next, &n)) return -1;
        if (n.tail != index) return o.next;
        index = o.next; /* the parent: on to what follows it */
        o = n;
        if (--*level < 0) return -1;
    }
    return -1;
}

int gem_object_find(xxemul_atari *at, uint32_t tree, int start, int depth, int px, int py)
{
    int x[GEM_LEVELS], y[GEM_LEVELS], level = 0, index = start, found = -1, parent = gem_object_parent(at, tree, start);
    gem_object o;
    gem_object_offset(at, tree, parent, &x[0], &y[0]);
    if (parent < 0) x[0] = y[0] = 0;
    for (int count = 0; index >= 0 && count < GEM_OBJECTS && gem_object_read(at, tree, index, &o); ++count) {
        gem_rect r = {x[level] + o.x, y[level] + o.y, o.w, o.h};
        int hit = !(o.flags & OF_HIDETREE) && aes_inside(&r, px, py);
        if (hit) found = index;
        index = walk_next(at, tree, start, index, &level, depth, !hit, x, y);
    }
    return found;
}

static int ted_read(xxemul_atari *at, uint32_t address, ted *t)
{
    const uint8_t *p = atari_memory(at, address, 28, 0);
    memset(t, 0, sizeof(*t));
    if (!p) return 0;
    t->text = get32(p);
    t->tmpl = get32(p + 4);
    t->valid = get32(p + 8);
    t->font = (int16_t)get16(p + 12);
    t->just = (int16_t)get16(p + 16);
    t->color = get16(p + 18);
    t->thickness = (int16_t)get16(p + 22);
    t->txtlen = (int16_t)get16(p + 24);
    t->tmplen = (int16_t)get16(p + 26);
    return 1;
}

/* The text of a field in its template. */
static int formatted(xxemul_atari *at, const ted *t, char *out, int capacity)
{
    char text[GEM_TEXT], tmpl[GEM_TEXT];
    int n = 0, j = 0;
    aes_get_text(at, t->text, text, sizeof(text));
    aes_get_text(at, t->tmpl, tmpl, sizeof(tmpl));
    if (text[0] == '@') text[0] = 0;
    for (int i = 0; tmpl[i] && n < capacity - 1; ++i) out[n++] = tmpl[i] == '_' ? (text[j] ? text[j++] : '_') : tmpl[i];
    out[n] = 0;
    return n;
}

static void draw_states(aes_draw *d, const gem_object *o, int x, int y, int thickness, int state)
{
    atari_gem *g = d->at->gem;
    if (state & OS_CHECKED) {
        char mark = 8;
        aes_text(d, x + 2, y + (o->h - g->hchar) / 2, &mark, 1, 0, 1, 2);
    }
    if (state & OS_CROSSED) {
        gem_line(&d->s, &d->clip, x, y, x + o->w - 1, y + o->h - 1, 0, 1, NULL, 1);
        gem_line(&d->s, &d->clip, x + o->w - 1, y, x, y + o->h - 1, 0, 1, NULL, 1);
    }
    if (state & OS_DISABLED) {
        gem_fill f;
        gem_pattern(&f, 2, 4, 0, 2, NULL, d->s.planes);
        gem_fill_rect(&d->s, &d->clip, x, y, x + o->w - 1, y + o->h - 1, &f);
    }
    if (state & OS_SELECTED) {
        int in = thickness > 0 ? thickness : 0;
        xor_area(d, x + in, y + in, o->w - 2 * in, o->h - 2 * in);
    }
}

static void draw_bits(aes_draw *d, uint32_t data, int stride, int rows, int sx, int sy, int x, int y, int w, int h, int color)
{
    gem_surface m;
    if (stride < 2 || (stride & 1) || rows < 1 || stride > 512 || rows > 1024) return;
    m.mem = atari_memory(d->at, data, (uint32_t)(stride * rows), 0);
    if (!m.mem) return;
    m.w = stride * 8;
    m.h = rows;
    m.planes = 1;
    m.stride = stride;
    gem_expand(&m, sx, sy, &d->s, &d->clip, x, y, w, h, gem_pixel_of(d->s.planes, color), 0, 2);
}

static void draw_object(aes_draw *d, const gem_object *o, int x, int y)
{
    xxemul_atari *at = d->at;
    atari_gem *g = at->gem;
    char text[GEM_TEXT];
    ted t;
    int type = o->type, thickness = 0, color = 0x1100, boxed = 0, state = o->state, length, small, cw, ch, tx, ty;
    memset(&t, 0, sizeof(t));
    switch (type) {
        case G_BOX: case G_BOXCHAR: boxed = 1; /* fall through */
        case G_IBOX:
            thickness = (int8_t)(o->spec >> 16);
            color = (int)(o->spec & 0xffff);
            break;
        case G_BOXTEXT: case G_FBOXTEXT: boxed = 1; /* fall through */
        case G_TEXT: case G_FTEXT:
            (void)ted_read(at, o->spec, &t);
            thickness = (int8_t)t.thickness;
            color = t.color;
            break;
        case G_BUTTON:
            boxed = 1;
            thickness = -1 - ((o->flags & OF_EXIT) != 0) - ((o->flags & OF_DEFAULT) != 0);
            break;
        default: break;
    }
    if (state & OS_OUTLINED) {
        aes_box(d, x - 3, y - 3, o->w + 6, o->h + 6, 1, 1);
        aes_box(d, x - 2, y - 2, o->w + 4, o->h + 4, 2, 0);
    }
    if (boxed) aes_fill(d, x, y, o->w, o->h, color & 15, (color >> 4) & 7, 1);
    if (thickness && (boxed || type == G_IBOX)) {
        aes_box(d, x, y, o->w, o->h, thickness, (color >> 12) & 15);
        if (state & OS_SHADOWED) {
            int n = thickness < 0 ? -thickness : thickness, out = thickness < 0 ? n : 0;
            aes_fill(d, x + 2 * n, y + o->h + out, o->w + out, 2 * n, (color >> 12) & 15, 7, 1);
            aes_fill(d, x + o->w + out, y + 2 * n, 2 * n, o->h + out, (color >> 12) & 15, 7, 1);
        }
    }
    switch (type) {
        case G_TEXT: case G_BOXTEXT: case G_FTEXT: case G_FBOXTEXT:
            if (type == G_FTEXT || type == G_FBOXTEXT) length = formatted(at, &t, text, sizeof(text));
            else {
                aes_get_text(at, t.text, text, sizeof(text));
                length = (int)strlen(text);
            }
            small = t.font == 5;
            cw = small ? 6 : g->wchar;
            ch = small ? 6 : g->hchar;
            tx = t.just == 1 ? x + o->w - length * cw : t.just == 2 ? x + (o->w - length * cw) / 2 : x;
            ty = y + (o->h - ch) / 2;
            aes_text(d, tx, ty, text, length, small, (color >> 8) & 15, color & 0x80 ? 1 : 2);
            break;
        case G_BUTTON: case G_STRING: case G_TITLE:
            aes_get_text(at, o->spec, text, sizeof(text));
            length = (int)strlen(text);
            tx = type == G_BUTTON ? x + (o->w - length * g->wchar) / 2 : x;
            ty = type == G_STRING ? y : y + (o->h - g->hchar) / 2;
            aes_text(d, tx, ty, text, length, 0, 1, 2);
            break;
        case G_BOXCHAR: {
            char c = (char)(o->spec >> 24);
            aes_text(d, x + (o->w - g->wchar) / 2, y + (o->h - g->hchar) / 2, &c, 1, 0, (color >> 8) & 15, color & 0x80 ? 1 : 2);
            break;
        }
        case G_IMAGE: {
            const uint8_t *b = atari_memory(at, o->spec, 14, 0);
            if (b) draw_bits(d, get32(b), (int16_t)get16(b + 4), (int16_t)get16(b + 6), (int16_t)get16(b + 8), (int16_t)get16(b + 10), x, y, (int16_t)get16(b + 4) * 8, (int16_t)get16(b + 6), get16(b + 12) & 15);
            break;
        }
        case G_ICON: {
            const uint8_t *b = atari_memory(at, o->spec, 34, 0);
            int fg, bg, w, h, ix, iy, wt, ht, c;
            if (!b) break;
            fg = get16(b + 12) >> 12;
            bg = (get16(b + 12) >> 8) & 15;
            if (state & OS_SELECTED) {
                int swap = fg;
                fg = bg;
                bg = swap;
            }
            ix = x + (int16_t)get16(b + 18);
            iy = y + (int16_t)get16(b + 20);
            w = (int16_t)get16(b + 22);
            h = (int16_t)get16(b + 24);
            draw_bits(d, get32(b), w / 8, h, 0, 0, ix, iy, w, h, bg);
            draw_bits(d, get32(b + 4), w / 8, h, 0, 0, ix, iy, w, h, fg);
            c = get16(b + 12) & 0xff;
            if (c) {
                char letter = (char)c;
                aes_text(d, ix + (int16_t)get16(b + 14), iy + (int16_t)get16(b + 16), &letter, 1, 1, fg, 2);
            }
            wt = (int16_t)get16(b + 30);
            ht = (int16_t)get16(b + 32);
            aes_get_text(at, get32(b + 8), text, sizeof(text));
            length = (int)strlen(text);
            if (length && wt > 0 && ht > 0) {
                tx = x + (int16_t)get16(b + 26);
                ty = y + (int16_t)get16(b + 28);
                aes_fill(d, tx, ty, wt, ht, bg, 7, 1);
                aes_text(d, tx + (wt - length * 6) / 2, ty + (ht - 6) / 2, text, length, 1, fg, 2);
            }
            state &= ~OS_SELECTED;
            break;
        }
        default: break;
    }
    draw_states(d, o, x, y, thickness, state);
}

static gem_frame *current_frame(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    return g->level >= 0 && g->level < GEM_FRAMES && g->frame[g->level].active ? &g->frame[g->level] : NULL;
}

/* Draws until the tree is done (1) or code of the guest has to run (0). */
static int job_run(xxemul_atari *at, gem_frame *f, gem_job *j)
{
    aes_draw d;
    gem_object o;
    if (!aes_draw_begin(at, &d, &j->clip)) return 1;
    if (!j->running) {
        int parent = gem_object_parent(at, j->tree, j->start);
        j->running = 1;
        j->object = j->start;
        j->level = j->count = 0;
        j->x[0] = j->y[0] = 0;
        if (parent >= 0) gem_object_offset(at, j->tree, parent, &j->x[0], &j->y[0]);
    }
    while (j->object >= 0 && ++j->count <= GEM_OBJECTS && gem_object_read(at, j->tree, j->object, &o)) {
        int x = j->x[j->level] + o.x, y = j->y[j->level] + o.y, hidden = (o.flags & OF_HIDETREE) != 0;
        if (j->called) { /* back from the drawing code of the guest: it says which states are left */
            j->called = 0;
            draw_states(&d, &o, x, y, 0, f ? f->v[23] & ~OS_SELECTED : 0);
        } else if (!hidden && o.type == G_USERDEF) {
            uint32_t block = GEM_PARMBLK + (uint32_t)(f ? f - at->gem->frame : 0) * 32u, code = gem_l(at, o.spec);
            gem_pl(at, block, j->tree);
            gem_pw(at, block + 4, j->object);
            gem_pw(at, block + 6, o.state);
            gem_pw(at, block + 8, o.state);
            gem_pw(at, block + 10, x);
            gem_pw(at, block + 12, y);
            gem_pw(at, block + 14, o.w);
            gem_pw(at, block + 16, o.h);
            gem_pw(at, block + 18, d.clip.x0);
            gem_pw(at, block + 20, d.clip.y0);
            gem_pw(at, block + 22, d.clip.x1 - d.clip.x0 + 1);
            gem_pw(at, block + 24, d.clip.y1 - d.clip.y0 + 1);
            gem_pl(at, block + 26, gem_l(at, o.spec + 4));
            if (f && !f->calling) {
                aes_draw_end(&d);
                if (gem_call_guest(at, code, block, &f->saved)) {
                    f->calling = 1;
                    j->called = 1;
                    return 0;
                }
                gem_cursor_hide(at);
            }
        } else if (!hidden) draw_object(&d, &o, x, y);
        j->object = walk_next(at, j->tree, j->start, j->object, &j->level, j->depth, hidden, j->x, j->y);
    }
    aes_draw_end(&d);
    return 1;
}

static int jobs_run(xxemul_atari *at, gem_frame *f)
{
    while (f->jobs) {
        if (!job_run(at, f, &f->job[0])) return 0;
        memmove(&f->job[0], &f->job[1], (size_t)(--f->jobs) * sizeof(f->job[0]));
    }
    return 1;
}

void aes_tree_draw(xxemul_atari *at, uint32_t tree, int start, int depth, const gem_clip *clip)
{
    gem_frame *f = current_frame(at);
    gem_job local, *j = f && f->jobs < GEM_JOBS ? &f->job[f->jobs] : &local;
    gem_surface s;
    if (!gem_screen(at, &s) || !atari_memory(at, gem_ob(tree, start < 0 ? 0 : start), 24, 0)) return;
    memset(j, 0, sizeof(*j));
    j->tree = tree;
    j->start = start;
    j->depth = depth < 0 ? 0 : depth;
    gem_screen_clip(&s, &j->clip);
    if (clip && !gem_clip_and(&j->clip, clip)) return;
    if (j == &local) { /* no call to wait in: the drawing code of the guest is left out */
        if (!f || !f->calling) (void)job_run(at, NULL, j);
        return;
    }
    if (f->jobs++ == 0 && !f->calling && job_run(at, f, j)) f->jobs = 0;
}

void gem_object_state(xxemul_atari *at, uint32_t tree, int index, int state, int redraw, const gem_clip *clip)
{
    gem_object o;
    int old;
    if (!gem_object_read(at, tree, index, &o)) return;
    old = o.state;
    if (old == state) return;
    aes_set_w(at, tree, index, OB_STATE, state);
    if (!redraw) return;
    if ((old ^ state) == OS_SELECTED && o.type != G_ICON && o.type != G_USERDEF) { /* only the colours change */
        aes_draw d;
        int x, y, in = 0;
        gem_object_offset(at, tree, index, &x, &y);
        if (o.type == G_BOX || o.type == G_IBOX || o.type == G_BOXCHAR) in = (int8_t)(o.spec >> 16);
        else if (o.type == G_BOXTEXT || o.type == G_FBOXTEXT) in = (int8_t)gem_w(at, o.spec + 22);
        if (in < 0) in = 0;
        if (aes_draw_begin(at, &d, clip)) {
            xor_area(&d, x + in, y + in, o.w - 2 * in, o.h - 2 * in);
            aes_draw_end(&d);
        }
    } else aes_tree_draw(at, tree, index, 8, clip);
}

/* --- text fields ---------------------------------------------------------------------------- */

static int field_read(xxemul_atari *at, uint32_t tree, int index, gem_object *o, ted *t, char *text, char *tmpl, char *valid)
{
    if (!gem_object_read(at, tree, index, o) || (o->type != G_FTEXT && o->type != G_FBOXTEXT && o->type != G_TEXT && o->type != G_BOXTEXT) || !ted_read(at, o->spec, t)) return 0;
    aes_get_text(at, t->text, text, GEM_TEXT);
    aes_get_text(at, t->tmpl, tmpl, GEM_TEXT);
    aes_get_text(at, t->valid, valid, GEM_TEXT);
    if (text[0] == '@') text[0] = 0;
    return 1;
}

static int slots(const char *tmpl)
{
    int n = 0;
    for (; *tmpl; ++tmpl) n += *tmpl == '_';
    return n;
}

/* Where the n-th place of a template is. */
static int column(const char *tmpl, int index)
{
    int last = 0;
    for (int i = 0; tmpl[i]; ++i)
        if (tmpl[i] == '_') {
            if (!index--) return i;
            last = i + 1;
        }
    return last;
}

static int field_length(xxemul_atari *at, uint32_t tree, int index)
{
    gem_object o;
    ted t;
    char text[GEM_TEXT], tmpl[GEM_TEXT], valid[GEM_TEXT];
    return field_read(at, tree, index, &o, &t, text, tmpl, valid) ? (int)strlen(text) : 0;
}

static void field_cursor(xxemul_atari *at, uint32_t tree, int index, int position)
{
    atari_gem *g = at->gem;
    gem_object o;
    ted t;
    char text[GEM_TEXT], tmpl[GEM_TEXT], valid[GEM_TEXT];
    aes_draw d;
    int x, y, length, cw, ch;
    if (!field_read(at, tree, index, &o, &t, text, tmpl, valid)) return;
    gem_object_offset(at, tree, index, &x, &y);
    length = (int)strlen(tmpl);
    cw = t.font == 5 ? 6 : g->wchar;
    ch = t.font == 5 ? 6 : g->hchar;
    x = t.just == 1 ? x + o.w - length * cw : t.just == 2 ? x + (o.w - length * cw) / 2 : x;
    y += (o.h - ch) / 2;
    if (!aes_draw_begin(at, &d, NULL)) return;
    xor_area(&d, x + column(tmpl, position) * cw, y, 1, ch);
    aes_draw_end(&d);
}

static int is_name_char(int c) { return isalnum(c) || c >= 128 || (c && strchr("!#$%&'()-@^_`{}~", c)); }

static int checked(int rule, int c)
{
    int upper = toupper(c);
    switch (rule) {
        case '9': return isdigit(c) ? c : 0;
        case 'A': return isalpha(c) || c == ' ' ? upper : 0;
        case 'a': return isalpha(c) || c == ' ' ? c : 0;
        case 'N': return isalnum(c) || c == ' ' ? upper : 0;
        case 'n': return isalnum(c) || c == ' ' ? c : 0;
        case 'F': return is_name_char(c) || c == '?' || c == '*' || c == ':' ? upper : 0;
        case 'f': return is_name_char(c) ? upper : 0;
        case 'P': return is_name_char(c) || c == '\\' || c == ':' || c == '?' || c == '*' || c == '.' ? upper : 0;
        case 'p': return is_name_char(c) || c == '\\' || c == ':' || c == '.' ? upper : 0;
        case 'x': return upper;
        default: return c;
    }
}

/* A key for a field; the cursor is not shown while this runs. */
static void field_key(xxemul_atari *at, uint32_t tree, int index, int *position, int code)
{
    gem_object o;
    ted t;
    char text[GEM_TEXT], tmpl[GEM_TEXT], valid[GEM_TEXT];
    int length, places, pos = *position, scan = (code >> 8) & 0xff, c = code & 0xff, changed = 1;
    if (!field_read(at, tree, index, &o, &t, text, tmpl, valid)) return;
    length = (int)strlen(text);
    places = slots(tmpl);
    if (t.txtlen > 0 && places > t.txtlen - 1) places = t.txtlen - 1;
    if (places > GEM_TEXT - 2) places = GEM_TEXT - 2;
    if (length > places) text[length = places] = 0;
    if (pos > length) pos = length;
    if (pos < 0) pos = 0;
    if (scan == 0x4b) {
        pos = c ? 0 : pos > 0 ? pos - 1 : 0;
        changed = 0;
    } else if (scan == 0x4d) {
        pos = c ? length : pos < length ? pos + 1 : length;
        changed = 0;
    } else if (scan == 0x0e) {
        if (pos > 0) {
            memmove(text + pos - 1, text + pos, (size_t)(length - pos + 1));
            --pos;
        }
    } else if (scan == 0x53) {
        if (pos < length) memmove(text + pos, text + pos + 1, (size_t)(length - pos));
    } else if (scan == 0x01) {
        text[0] = 0;
        pos = 0;
    } else if (c >= 32) {
        int rules = (int)strlen(valid), rule = rules ? valid[pos < rules ? pos : rules - 1] : 'X', accepted = checked(rule, c);
        if (accepted && length < places) {
            memmove(text + pos + 1, text + pos, (size_t)(length - pos + 1));
            text[pos++] = (char)accepted;
        } else if (!accepted) { /* a sign of the template: the cursor goes behind it */
            int from = column(tmpl, pos), target = -1;
            for (int i = from; tmpl[i]; ++i)
                if (tmpl[i] == c && c != '_') {
                    target = 0;
                    for (int k = 0; k < i; ++k) target += tmpl[k] == '_';
                    break;
                }
            if (target > pos && target <= places) {
                while (length < target) text[length++] = ' ';
                text[length] = 0;
                pos = target;
            } else changed = 0;
        } else changed = 0;
    } else changed = 0;
    *position = pos;
    if (changed) {
        aes_put_text(at, t.text, text, t.txtlen > 0 ? (size_t)t.txtlen : sizeof(text));
        aes_tree_draw(at, tree, index, 0, NULL);
    }
}

static int next_field(xxemul_atari *at, uint32_t tree, int from, int direction)
{
    gem_object o;
    for (int i = from + direction, count = 0; i > 0 && count < GEM_OBJECTS && gem_object_read(at, tree, i, &o); i += direction, ++count) {
        if ((o.flags & OF_EDITABLE) && !(o.flags & OF_HIDETREE) && !(o.state & OS_DISABLED)) return i;
        if (direction > 0 && (o.flags & OF_LASTOB)) break;
    }
    return 0;
}

static int default_object(xxemul_atari *at, uint32_t tree)
{
    gem_object o;
    for (int i = 0; i < GEM_OBJECTS && gem_object_read(at, tree, i, &o); ++i) {
        if ((o.flags & OF_DEFAULT) && !(o.flags & OF_HIDETREE) && !(o.state & OS_DISABLED)) return i;
        if (o.flags & OF_LASTOB) break;
    }
    return -1;
}

/* --- dialogs ---------------------------------------------------------------------------------- */

static void dialog_cursor(xxemul_atari *at, int shown)
{
    atari_gem *g = at->gem;
    if (!g->edit.object || g->edit.shown == shown) return;
    g->edit.shown = shown;
    field_cursor(at, g->edit.tree, g->edit.object, g->edit.position);
}

void aes_dialog_reset(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    g->dlg_state = DLG_START;
    memset(&g->edit, 0, sizeof(g->edit));
}

static int dialog_finish(xxemul_atari *at, int object, int *result)
{
    dialog_cursor(at, 0);
    aes_dialog_reset(at);
    *result = object;
    return AES_DONE;
}

static void radio_select(xxemul_atari *at, uint32_t tree, int index)
{
    gem_object o, p;
    int parent = gem_object_parent(at, tree, index);
    if (parent >= 0 && gem_object_read(at, tree, parent, &p))
        for (int i = p.head, count = 0; i >= 0 && i != parent && count < GEM_OBJECTS && gem_object_read(at, tree, i, &o); i = o.next, ++count)
            if (i != index && (o.flags & OF_RBUTTON) && (o.state & OS_SELECTED)) gem_object_state(at, tree, i, o.state & ~OS_SELECTED, 1, NULL);
    if (gem_object_read(at, tree, index, &o)) gem_object_state(at, tree, index, o.state | OS_SELECTED, 1, NULL);
}

/* What form_button does; 1: the dialog goes on. */
static int dialog_button(xxemul_atari *at, uint32_t tree, int index, int *next)
{
    gem_object o;
    *next = index;
    if (!gem_object_read(at, tree, index, &o) || (o.state & OS_DISABLED)) {
        *next = 0;
        return 1;
    }
    if (o.flags & OF_SELECTABLE) {
        if (o.flags & OF_RBUTTON) radio_select(at, tree, index);
        else gem_object_state(at, tree, index, o.state ^ OS_SELECTED, 1, NULL);
    }
    if (o.flags & (OF_EXIT | OF_TOUCHEXIT)) return 0;
    if (!(o.flags & OF_EDITABLE)) *next = 0;
    return 1;
}

/* What form_keybd does; 1: the dialog goes on, and the key may be left for the field. */
static int dialog_key(xxemul_atari *at, uint32_t tree, int index, int *code, int *next)
{
    int scan = (*code >> 8) & 0xff, c = *code & 0xff, other;
    *next = index;
    if (c == 13 || c == 10) {
        gem_object o;
        other = default_object(at, tree);
        *code = 0;
        if (other < 0) return 1;
        if (gem_object_read(at, tree, other, &o)) gem_object_state(at, tree, other, o.state | OS_SELECTED, 1, NULL);
        *next = other;
        return 0;
    }
    if (scan == 0x0f || scan == 0x50 || scan == 0x48) {
        other = next_field(at, tree, index, scan == 0x48 ? -1 : 1);
        if (other) *next = other;
        *code = 0;
    }
    return 1;
}

int aes_dialog(xxemul_atari *at, uint32_t tree, int start, int *result)
{
    atari_gem *g = at->gem;
    gem_object o;
    gem_rect r;
    uint32_t key;
    int pressed, buttons, object, next, code;
    if (g->dlg_state == DLG_START) {
        int field = start > 0 && gem_object_read(at, tree, start, &o) && (o.flags & OF_EDITABLE) ? start : next_field(at, tree, 0, 1);
        (void)aes_buttons(at, NULL); /* what was pressed before does not count */
        g->edit.tree = tree;
        g->edit.object = field;
        g->edit.position = field ? field_length(at, tree, field) : 0;
        g->edit.shown = 0;
        g->dlg_state = DLG_IDLE;
        dialog_cursor(at, 1);
    }
    buttons = aes_buttons(at, &pressed);
    if (g->dlg_state == DLG_WATCH) { /* a button of the dialog is held: it counts when the mouse is released on it */
        int now;
        aes_object_rect(at, tree, g->dlg_object, &r);
        now = aes_inside(&r, la_w(at, LA_GCURX), la_w(at, LA_GCURY));
        if (now != g->dlg_inside && gem_object_read(at, tree, g->dlg_object, &o)) {
            g->dlg_inside = now;
            gem_object_state(at, tree, g->dlg_object, now ? o.state | OS_SELECTED : o.state & ~OS_SELECTED, 1, NULL);
        }
        if (buttons & 1) return AES_WAIT;
        g->dlg_state = DLG_IDLE;
        return now ? dialog_finish(at, g->dlg_object, result) : AES_AGAIN;
    }
    if (g->dlg_state == DLG_CLICKS) {
        if (pressed & 1) return dialog_finish(at, g->dlg_object | 0x8000, result);
        if (gem_milliseconds(at) - g->dlg_clock >= double_click_ms[g->double_click]) return dialog_finish(at, g->dlg_object, result);
        return AES_WAIT;
    }
    if (pressed & 1) {
        object = gem_object_find(at, tree, 0, 8, g->click_x, g->click_y);
        if (object < 0 || !gem_object_read(at, tree, object, &o) || (o.state & OS_DISABLED)) return AES_AGAIN;
        if ((o.flags & (OF_SELECTABLE | OF_EXIT | OF_RBUTTON | OF_TOUCHEXIT)) == (OF_SELECTABLE | OF_EXIT)) {
            gem_object_state(at, tree, object, o.state | OS_SELECTED, 1, NULL);
            g->dlg_state = DLG_WATCH;
            g->dlg_object = object;
            g->dlg_inside = 1;
            return AES_AGAIN;
        }
        dialog_cursor(at, 0);
        if (!dialog_button(at, tree, object, &next)) {
            if (o.flags & OF_TOUCHEXIT) {
                g->dlg_state = DLG_CLICKS;
                g->dlg_object = object;
                g->dlg_clock = gem_milliseconds(at);
                return AES_AGAIN;
            }
            return dialog_finish(at, object, result);
        }
        if (next > 0 && next != g->edit.object) {
            g->edit.object = next;
            g->edit.position = field_length(at, tree, next);
        }
        dialog_cursor(at, 1);
        return AES_AGAIN;
    }
    if (tos_key_read(at, &key)) {
        code = (int)(((key >> 8) & 0xff00) | (key & 0xff));
        dialog_cursor(at, 0);
        if (!dialog_key(at, tree, g->edit.object, &code, &next)) return dialog_finish(at, next, result);
        if (next != g->edit.object) {
            g->edit.object = next;
            g->edit.position = field_length(at, tree, next);
        } else if (code && g->edit.object) field_key(at, tree, g->edit.object, &g->edit.position, code);
        dialog_cursor(at, 1);
        return AES_AGAIN;
    }
    return AES_WAIT;
}

/* The signs of the alerts, drawn from simple shapes and letters of the system font. */
static void alert_icon(xxemul_atari *at, int kind, uint32_t address)
{
    const uint8_t *font = at->e->region_data + TOS_FONT8;
    uint8_t *out = atari_memory(at, address, 128, 1);
    int letter = kind == 1 ? '!' : '?';
    if (!out) return;
    memset(out, 0, 128);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            int dx = 2 * x - 31, dy = 2 * y - 31, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, on;
            if (kind == 1) on = ax + ay <= 31 && ax + ay > 26;
            else if (kind == 2) on = dx * dx + dy * dy <= 31 * 31 && dx * dx + dy * dy > 27 * 27;
            else on = ax <= 31 && ay <= 31 && ax + ay <= 44 && !(ay <= 5 && ax <= 21);
            if (kind != 3 && x >= 8 && x < 24 && y >= 8 && y < 24 && font[((y - 8) / 2) * 256 + letter] & (0x80 >> ((x - 8) / 2))) on = 1;
            if (on) out[y * 4 + (x >> 3)] |= (uint8_t)(0x80 >> (x & 7));
        }
}

void aes_make_object(xxemul_atari *at, uint32_t tree, int index, int next, int head, int tail, int type, int flags, int state, uint32_t spec, int x, int y, int w, int h)
{
    uint32_t o = gem_ob(tree, index);
    gem_pw(at, o, next);
    gem_pw(at, o + 2, head);
    gem_pw(at, o + 4, tail);
    gem_pw(at, o + 6, type);
    gem_pw(at, o + 8, flags);
    gem_pw(at, o + 10, state);
    gem_pl(at, o + 12, spec);
    gem_pw(at, o + 16, x);
    gem_pw(at, o + 18, y);
    gem_pw(at, o + 20, w);
    gem_pw(at, o + 22, h);
}

/* "[2][one|two][Yes|No]" becomes a tree in the memory of the GEM. */
static void alert_build(xxemul_atari *at, int preselected, const char *source)
{
    atari_gem *g = at->gem;
    enum { LINES = 5, BUTTONS = 3, LINE = 40, BUTTON = 20 };
    char line[LINES][LINE + 1], button[BUTTONS][BUTTON + 1];
    int icon = 0, lines = 0, buttons = 0, widest = 0, wide_button = 0, n, cw = g->wchar, ch = g->hchar, text_x, block, w, h, by, total, objects, index = 1;
    uint32_t tree = GEM_ALERT, strings = GEM_ALERT + 0x1a0;
    gem_rect screen = aes_screen_rect(at);
    const char *p = source;
    memset(line, 0, sizeof(line));
    memset(button, 0, sizeof(button));
    while (*p && *p != '[') ++p;
    if (*p) ++p;
    while (*p && *p != ']') {
        if (isdigit((unsigned char)*p)) icon = *p - '0';
        ++p;
    }
    while (*p && *p != '[') ++p;
    if (*p) ++p;
    for (n = 0; *p && *p != ']'; ++p) {
        if (*p == '|') {
            if (lines < LINES - 1) ++lines;
            n = 0;
        } else if (n < LINE) line[lines][n++] = *p;
    }
    ++lines;
    while (*p && *p != '[') ++p;
    if (*p) ++p;
    for (n = 0; *p && *p != ']'; ++p) {
        if (*p == '|') {
            if (buttons < BUTTONS - 1) ++buttons;
            n = 0;
        } else if (n < BUTTON) button[buttons][n++] = *p;
    }
    ++buttons;
    if (icon < 1 || icon > 3) icon = 0;
    for (int i = 0; i < lines; ++i) {
        int limit = (screen.w - 16) / cw - (icon ? 9 : 4);
        if ((int)strlen(line[i]) > limit) line[i][limit] = 0;
        if ((int)strlen(line[i]) > widest) widest = (int)strlen(line[i]);
    }
    for (int i = 0; i < buttons; ++i)
        if ((int)strlen(button[i]) > wide_button) wide_button = (int)strlen(button[i]);
    wide_button = (wide_button + 2) * cw;
    text_x = icon ? 2 * cw + 32 + cw : 2 * cw;
    block = lines * ch;
    if (icon && block < 32) block = 32;
    total = buttons * wide_button + (buttons - 1) * 2 * cw;
    w = text_x + widest * cw + 2 * cw;
    if (w < total + 4 * cw) w = total + 4 * cw;
    by = ch + block + ch;
    h = by + ch + ch;
    objects = 1 + (icon != 0) + lines + buttons;
    aes_make_object(at, tree, 0, -1, 1, objects - 1, G_BOX, 0, OS_OUTLINED, 0x00021100, (screen.w - w) / 2, (screen.h - h) / 2, w, h);
    if (icon) {
        uint32_t bits = GEM_ALERT + 0x100;
        alert_icon(at, icon, bits + 16);
        gem_pl(at, bits, bits + 16);
        gem_pw(at, bits + 4, 4);
        gem_pw(at, bits + 6, 32);
        gem_pw(at, bits + 8, 0);
        gem_pw(at, bits + 10, 0);
        gem_pw(at, bits + 12, 1);
        aes_make_object(at, tree, index, index + 1, -1, -1, G_IMAGE, 0, 0, bits, 2 * cw, ch, 32, 32);
        ++index;
    }
    for (int i = 0; i < lines; ++i, ++index) {
        aes_put_text(at, strings + (uint32_t)i * (LINE + 1), line[i], LINE + 1);
        aes_make_object(at, tree, index, index + 1, -1, -1, G_STRING, 0, 0, strings + (uint32_t)i * (LINE + 1), text_x, ch + i * ch, (int)strlen(line[i]) * cw, ch);
    }
    for (int i = 0; i < buttons; ++i, ++index) {
        uint32_t s = strings + LINES * (LINE + 1) + (uint32_t)i * (BUTTON + 1);
        aes_put_text(at, s, button[i], BUTTON + 1);
        aes_make_object(at, tree, index, index + 1 < objects ? index + 1 : 0, -1, -1, G_BUTTON, OF_SELECTABLE | OF_EXIT | (i + 1 == preselected ? OF_DEFAULT : 0) | (index + 1 == objects ? OF_LASTOB : 0), 0, s,
                    (w - total) / 2 + i * (wide_button + 2 * cw), by, wide_button, ch);
    }
    g->dialog_tree = tree;
}

static int alert_run(xxemul_atari *at, gem_frame *f, int preselected, const char *text)
{
    atari_gem *g = at->gem;
    gem_rect r;
    int result;
    if (f->state == 0) {
        gem_clip clip;
        alert_build(at, preselected, text);
        aes_object_rect(at, GEM_ALERT, 0, &r);
        r.x -= 4;
        r.y -= 4;
        r.w += 8;
        r.h += 8;
        aes_save(at, &g->under_dialog, r);
        aes_clip_of(&r, &clip);
        aes_dialog_reset(at);
        aes_tree_draw(at, GEM_ALERT, 0, 8, &clip);
        f->state = 1;
    }
    result = aes_dialog(at, GEM_ALERT, 0, &f->v[0]);
    if (result != AES_DONE) return result;
    aes_restore(at, &g->under_dialog);
    {
        /* the number of the button: they are the last objects of the tree */
        int last = gem_w(at, gem_ob(GEM_ALERT, 0) + OB_TAIL), count = 0;
        gem_object o;
        for (int i = last; i > 0 && gem_object_read(at, GEM_ALERT, i, &o) && o.type == G_BUTTON; --i) ++count;
        f->out[0] = (int16_t)((f->v[0] & 0x7fff) - (last - count));
    }
    return AES_DONE;
}

/* --- resources --------------------------------------------------------------------------------------- */

static int file_exists(xxemul_atari *at, const char *path)
{
    char directory[TOS_PATH], *name;
    unsigned drive;
    tos_entry *entries = NULL;
    int count;
    if (!tos_split_path(at, path, &drive, directory) || (name = strrchr(directory, '\\')) == NULL) return 0;
    *name++ = 0;
    count = tos_list(at, drive, directory, name, 0x07, &entries);
    free(entries);
    return count > 0;
}

/* Looks for a file as shel_find does: as it is named, then in the root of the drive. */
static int find_file(xxemul_atari *at, const char *name, char *found, size_t capacity)
{
    const char *base = strrchr(name, '\\');
    base = base ? base + 1 : name[0] && name[1] == ':' ? name + 2 : name;
    snprintf(found, capacity, "%s", name);
    if (file_exists(at, found)) return 1;
    snprintf(found, capacity, "\\%s", base);
    if (file_exists(at, found)) return 1;
    snprintf(found, capacity, "%c:\\%s", at->tos->name[0] && at->tos->name[1] == ':' ? at->tos->name[0] : 'A', base);
    if (file_exists(at, found)) return 1;
    /* beside the program */
    snprintf(found, capacity, "%s", at->tos->name);
    {
        char *end = strrchr(found, '\\');
        if (end && (size_t)(end - found) + strlen(base) + 2 < capacity) {
            strcpy(end + 1, base);
            if (file_exists(at, found)) return 1;
        }
    }
    return 0;
}

static void object_fix(xxemul_atari *at, uint32_t tree, int index)
{
    atari_gem *g = at->gem;
    uint32_t o = gem_ob(tree, index);
    if (!atari_memory(at, o, 24, 1)) return;
    for (int i = 0; i < 4; ++i) {
        int v = gem_w(at, o + 16 + (uint32_t)i * 2), chars = v & 0xff, pixels = (int8_t)(v >> 8);
        if ((i & 1) == 0 && chars == 80 && i == 2) v = aes_screen_rect(at).w;
        else v = chars * (i & 1 ? g->hchar : g->wchar) + pixels;
        gem_pw(at, o + 16 + (uint32_t)i * 2, v);
    }
}

static int resource_load(xxemul_atari *at, gem_frame *f)
{
    char name[TOS_PATH], path[TOS_PATH];
    uint8_t *data, *p;
    uint32_t size = 0, base;
    unsigned object, tedinfo, iconblk, bitblk, frstr, frimg, trindex, nobs, ntree, nted, nib, nbb, nstring, nimages;
    aes_get_text(at, f->ain[0], name, sizeof(name));
    if (!find_file(at, name, path, sizeof(path)) || (data = tos_read_file(at, path, &size)) == NULL) return 0;
    if (size < 36 || (base = tos_allocate(at, size)) == 0 || (p = atari_memory(at, base, size, 1)) == NULL) {
        free(data);
        return 0;
    }
    memcpy(p, data, size);
    free(data);
    object = get16(p + 2);
    tedinfo = get16(p + 4);
    iconblk = get16(p + 6);
    bitblk = get16(p + 8);
    frstr = get16(p + 10);
    frimg = get16(p + 16);
    trindex = get16(p + 18);
    nobs = get16(p + 20);
    ntree = get16(p + 22);
    nted = get16(p + 24);
    nib = get16(p + 26);
    nbb = get16(p + 28);
    nstring = get16(p + 30);
    nimages = get16(p + 32);
#define FIX(offset) \
    do { \
        uint32_t at_ = (uint32_t)(offset); \
        if (at_ + 4 <= size && get32(p + at_) != 0xffffffffu) put32(p + at_, get32(p + at_) + base); \
    } while (0)
    for (unsigned i = 0; i < ntree; ++i) FIX(trindex + i * 4);
    for (unsigned i = 0; i < nstring; ++i) FIX(frstr + i * 4);
    for (unsigned i = 0; i < nimages; ++i) FIX(frimg + i * 4);
    for (unsigned i = 0; i < nted; ++i)
        for (unsigned k = 0; k < 3; ++k) FIX(tedinfo + i * 28 + k * 4);
    for (unsigned i = 0; i < nib; ++i)
        for (unsigned k = 0; k < 3; ++k) FIX(iconblk + i * 34 + k * 4);
    for (unsigned i = 0; i < nbb; ++i) FIX(bitblk + i * 14);
    for (unsigned i = 0; i < nobs; ++i) {
        uint32_t o = object + i * 24;
        unsigned type;
        if (o + 24 > size) break;
        type = get16(p + o + 6) & 0xff;
        if (type != G_BOX && type != G_IBOX && type != G_BOXCHAR) FIX(o + 12);
        object_fix(at, base + object, (int)i);
    }
#undef FIX
    gem_pl(at, f->global + 10, base + trindex);
    gem_pl(at, f->global + 14, base);
    gem_pw(at, f->global + 18, (int)size);
    return 1;
}

/* The address a resource index stands for; 0: there is none. where: of the pointer itself. */
static uint32_t resource_address(xxemul_atari *at, gem_frame *f, int type, int index, int where)
{
    uint32_t base = gem_l(at, f->global + 14), trees = gem_l(at, f->global + 10), a;
    const uint8_t *p = atari_memory(at, base, 36, 0);
    if (index < 0) return 0;
    if (type == 0) {
        a = trees + (uint32_t)index * 4;
        return !trees ? 0 : where ? a : gem_l(at, a);
    }
    if (!base || !p) return 0;
    switch (type) {
        case 1: return base + get16(p + 2) + (uint32_t)index * 24;
        case 2: return base + get16(p + 4) + (uint32_t)index * 28;
        case 3: return base + get16(p + 6) + (uint32_t)index * 34;
        case 4: return base + get16(p + 8) + (uint32_t)index * 14;
        case 5: case 15:
            a = base + get16(p + 10) + (uint32_t)index * 4;
            return type == 15 || where ? a : gem_l(at, a);
        case 6: case 16:
            a = base + get16(p + 16) + (uint32_t)index * 4;
            return type == 16 || where ? a : gem_l(at, a);
        case 7: return base + get16(p + 2) + (uint32_t)index * 24 + 12;
        case 8: case 9: case 10: return base + get16(p + 4) + (uint32_t)index * 28 + (uint32_t)(type - 8) * 4;
        case 11: case 12: case 13: return base + get16(p + 6) + (uint32_t)index * 34 + (uint32_t)(type - 11) * 4;
        case 14: return base + get16(p + 8) + (uint32_t)index * 14;
        default: return 0;
    }
}

/* --- the mouse ------------------------------------------------------------------------------------------ */

static void mouse_shape(xxemul_atari *at, int number)
{
    static const struct {
        uint8_t x, y;
        uint16_t mask[16], data[16];
    } shape[8] = {
        {1, 1, {0xc000, 0xe000, 0xf000, 0xf800, 0xfc00, 0xfe00, 0xff00, 0xff80, 0xffc0, 0xffe0, 0xfe00, 0xef00, 0xcf00, 0x8780, 0x0780, 0x0380},
         {0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7c00, 0x7e00, 0x7f00, 0x7f80, 0x7c00, 0x6c00, 0x4600, 0x0600, 0x0300, 0x0300, 0x0000}},
        {7, 8, {0x0ff0, 0x07e0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x03c0, 0x07e0, 0x0ff0},
         {0x0660, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0180, 0x0660}},
        {8, 8, {0xffff, 0x7ffe, 0x7ffe, 0x3ffc, 0x1ff8, 0x0ff0, 0x07e0, 0x03c0, 0x03c0, 0x07e0, 0x0ff0, 0x1ff8, 0x3ffc, 0x7ffe, 0x7ffe, 0xffff},
         {0x7ffe, 0x2004, 0x2004, 0x1008, 0x0990, 0x05a0, 0x0240, 0x0180, 0x0180, 0x0240, 0x0420, 0x0990, 0x13c8, 0x27e4, 0x2ff4, 0x7ffe}},
        {4, 0, {0x0c00, 0x1e00, 0x1e00, 0x1e00, 0x1f80, 0x1ff0, 0x7ffc, 0xfffe, 0xfffe, 0xfffe, 0xfffe, 0x7ffe, 0x7ffc, 0x3ffc, 0x1ff8, 0x1ff8},
         {0x0c00, 0x1200, 0x1200, 0x1200, 0x1380, 0x1270, 0x724c, 0x924a, 0x900a, 0x8002, 0x8002, 0x4002, 0x4004, 0x2004, 0x1008, 0x1ff8}},
        {8, 8, {0x06c0, 0x0ff0, 0x3ff8, 0x7ff8, 0x7ff8, 0x7ffe, 0x7fff, 0x7fff, 0x7fff, 0x7ffe, 0x3ffe, 0x3ffc, 0x1ffc, 0x0ff8, 0x0ff8, 0x0ff8},
         {0x06c0, 0x0930, 0x3928, 0x4928, 0x4928, 0x492e, 0x4809, 0x4009, 0x4001, 0x4002, 0x2002, 0x2004, 0x1004, 0x0808, 0x0808, 0x0ff8}},
        {7, 7, {0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0xffff, 0xffff, 0xffff, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0000},
         {0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x7ffc, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0000}},
        {7, 7, {0x07c0, 0x07c0, 0x07c0, 0x07c0, 0x07c0, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0x07c0, 0x07c0, 0x07c0, 0x07c0, 0x07c0, 0x0000},
         {0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x7ffc, 0x7ffc, 0x7ffc, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0000}},
        {7, 7, {0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0xfffe, 0xfffe, 0xfffe, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0380, 0x0000},
         {0x0380, 0x0280, 0x0280, 0x0280, 0x0280, 0x0280, 0xfefe, 0x8002, 0xfefe, 0x0280, 0x0280, 0x0280, 0x0280, 0x0280, 0x0380, 0x0000}}};
    if (number < 0 || number > 7) number = 0;
    at->gem->mouse_form = number;
    gem_mouse_form(at, shape[number].x, shape[number].y, 1, 0, 1, shape[number].mask, shape[number].data);
}

/* --- following the mouse ------------------------------------------------------------------------------------ */

/* graf_rubberbox, graf_dragbox and graf_slidebox: a box follows the mouse
 * until its button is released. v[0..3] is the box, v[4..5] the offset. */
static int follow(xxemul_atari *at, gem_frame *f, int kind, const gem_rect *limit)
{
    gem_rect now = {f->v[0], f->v[1], f->v[2], f->v[3]}, old = now;
    int x = la_w(at, LA_GCURX), y = la_w(at, LA_GCURY), buttons = aes_buttons(at, NULL);
    if (f->state == 0) {
        f->state = 1;
        f->v[4] = x - now.x;
        f->v[5] = y - now.y;
        f->v[6] = 0;
    }
    if (kind == 0) { /* the lower right corner moves */
        now.w = x - now.x + 1 < f->v[8] ? f->v[8] : x - now.x + 1;
        now.h = y - now.y + 1 < f->v[9] ? f->v[9] : y - now.y + 1;
    } else {
        now.x = x - f->v[4];
        now.y = y - f->v[5];
        if (now.x + now.w > limit->x + limit->w) now.x = limit->x + limit->w - now.w;
        if (now.y + now.h > limit->y + limit->h) now.y = limit->y + limit->h - now.h;
        if (now.x < limit->x) now.x = limit->x;
        if (now.y < limit->y) now.y = limit->y;
        if (kind == 2) now.y = old.y;
        if (kind == 3) now.x = old.x;
    }
    if (f->v[6] && (memcmp(&now, &old, sizeof(now)) || !(buttons & 1))) {
        aes_xor_box(at, &old);
        f->v[6] = 0;
    }
    f->v[0] = now.x;
    f->v[1] = now.y;
    f->v[2] = now.w;
    f->v[3] = now.h;
    if (!(buttons & 1)) return AES_DONE;
    if (!f->v[6]) {
        aes_xor_box(at, &now);
        f->v[6] = 1;
    }
    return AES_WAIT;
}

/* --- the calls -------------------------------------------------------------------------------------------- */

static int shell_find(xxemul_atari *at, gem_frame *f)
{
    char name[TOS_PATH], path[TOS_PATH];
    aes_get_text(at, f->ain[0], name, sizeof(name));
    if (!find_file(at, name, path, sizeof(path))) return 0;
    aes_put_text(at, f->ain[0], path, 128);
    return 1;
}

static int aes_function(xxemul_atari *at, gem_frame *f)
{
    atari_gem *g = at->gem;
    const int16_t *in = f->in;
    int16_t *out = f->out;
    uint32_t tree = f->ain[0];
    gem_object o;
    gem_rect r;
    gem_clip clip;
    char text[TOS_PATH];
    int x, y;
    if (f->opcode >= 20 && f->opcode <= 26) return aes_event_call(at, f);
    if (f->opcode >= 30 && f->opcode <= 35) return aes_menu_call(at, f);
    if (f->opcode >= 100 && f->opcode <= 108) return aes_window_call(at, f);
    if (f->opcode == 90 || f->opcode == 91) return aes_fsel_call(at, f);
    out[0] = 1;
    switch (f->opcode) {
        case 10: /* appl_init */
            if (!g->app_count || g->apps[g->app_count - 1] != at->tos->current) {
                if (g->app_count < 8) g->apps[g->app_count++] = at->tos->current;
            }
            g->started = 1;
            g->application = at->tos->current;
            if (atari_memory(at, f->global, 30, 1)) {
                gem_surface s;
                gem_pw(at, f->global, 0x0140);
                gem_pw(at, f->global + 2, 1);
                gem_pw(at, f->global + 4, 0);
                gem_pw(at, f->global + 20, gem_screen(at, &s) ? s.planes : 1);
            }
            out[0] = 0;
            break;
        case 11: /* appl_read */
            if (!g->message_count) return AES_WAIT;
            for (int i = 0; i < 8; ++i) gem_pw(at, f->ain[0] + (uint32_t)i * 2, g->message[g->message_head][i]);
            g->message_head = (g->message_head + 1) % GEM_MESSAGES;
            --g->message_count;
            break;
        case 12: /* appl_write */
            if (atari_memory(at, f->ain[0], 16, 0)) {
                aes_message(at, gem_w(at, f->ain[0]), gem_w(at, f->ain[0] + 6), gem_w(at, f->ain[0] + 8), gem_w(at, f->ain[0] + 10), gem_w(at, f->ain[0] + 12), gem_w(at, f->ain[0] + 14));
            }
            break;
        case 13: out[0] = -1; break;
        case 14: case 15: out[0] = 0; break;
        case 19: g->started = 0; break;
        case 40: { /* objc_add */
            gem_object parent;
            if (!gem_object_read(at, tree, in[0], &parent) || !gem_object_read(at, tree, in[1], &o) || in[0] == in[1]) {
                out[0] = 0;
                break;
            }
            aes_set_w(at, tree, in[1], OB_NEXT, in[0]);
            if (parent.head < 0) aes_set_w(at, tree, in[0], OB_HEAD, in[1]);
            else aes_set_w(at, tree, parent.tail, OB_NEXT, in[1]);
            aes_set_w(at, tree, in[0], OB_TAIL, in[1]);
            break;
        }
        case 41: case 45: { /* objc_delete, objc_order */
            gem_object parent, child;
            int p = gem_object_parent(at, tree, in[0]), previous = -1, position = in[1];
            if (p < 0 || !gem_object_read(at, tree, p, &parent) || !gem_object_read(at, tree, in[0], &o)) {
                out[0] = 0;
                break;
            }
            for (int i = parent.head, count = 0; i >= 0 && i != p && i != in[0] && count < GEM_OBJECTS && gem_object_read(at, tree, i, &child); i = child.next, ++count) previous = i;
            if (previous < 0) aes_set_w(at, tree, p, OB_HEAD, o.next == p ? -1 : o.next);
            else aes_set_w(at, tree, previous, OB_NEXT, o.next);
            if (parent.tail == in[0]) aes_set_w(at, tree, p, OB_TAIL, previous);
            aes_set_w(at, tree, in[0], OB_NEXT, -1);
            if (f->opcode == 41) break;
            /* in again at its new place: 0 is the first, -1 the last */
            (void)gem_object_read(at, tree, p, &parent);
            previous = -1;
            for (int i = parent.head, count = 0; i >= 0 && i != p && count < GEM_OBJECTS && gem_object_read(at, tree, i, &child) && (position < 0 || count < position); i = child.next, ++count)
                previous = i;
            if (previous < 0) {
                aes_set_w(at, tree, in[0], OB_NEXT, parent.head < 0 ? p : parent.head);
                aes_set_w(at, tree, p, OB_HEAD, in[0]);
                if (parent.head < 0) aes_set_w(at, tree, p, OB_TAIL, in[0]);
            } else {
                (void)gem_object_read(at, tree, previous, &child);
                aes_set_w(at, tree, in[0], OB_NEXT, child.next);
                aes_set_w(at, tree, previous, OB_NEXT, in[0]);
                if (parent.tail == previous) aes_set_w(at, tree, p, OB_TAIL, in[0]);
            }
            break;
        }
        case 42: /* objc_draw */
            r.x = in[2];
            r.y = in[3];
            r.w = in[4];
            r.h = in[5];
            aes_clip_of(&r, &clip);
            aes_tree_draw(at, tree, in[0], in[1], &clip);
            break;
        case 43: out[0] = (int16_t)gem_object_find(at, tree, in[0], in[1], in[2], in[3]); break;
        case 44:
            gem_object_offset(at, tree, in[0], &x, &y);
            out[1] = (int16_t)x;
            out[2] = (int16_t)y;
            break;
        case 46: { /* objc_edit */
            int position = in[2];
            switch (in[3]) {
                case 1:
                    position = field_length(at, tree, in[0]);
                    field_cursor(at, tree, in[0], position);
                    break;
                case 2:
                    field_cursor(at, tree, in[0], position);
                    field_key(at, tree, in[0], &position, (uint16_t)in[1]);
                    field_cursor(at, tree, in[0], position);
                    break;
                case 3: field_cursor(at, tree, in[0], position); break;
                default: break;
            }
            out[1] = (int16_t)position;
            break;
        }
        case 47: /* objc_change */
            r.x = in[2];
            r.y = in[3];
            r.w = in[4];
            r.h = in[5];
            aes_clip_of(&r, &clip);
            gem_object_state(at, tree, in[0], (uint16_t)in[6], in[7], &clip);
            break;
        case 50: { /* form_do */
            int result = aes_dialog(at, tree, in[0], &f->v[0]);
            if (result != AES_DONE) return result;
            out[0] = (int16_t)f->v[0];
            break;
        }
        case 51: /* form_dial */
            if (in[0] == 3) {
                r.x = in[5];
                r.y = in[6];
                r.w = in[7];
                r.h = in[8];
                aes_expose(at, &r, -1);
            }
            break;
        case 52: /* form_alert */
            aes_get_text(at, f->ain[0], text, sizeof(text));
            return alert_run(at, f, in[0], text);
        case 53: { /* form_error */
            char message[64];
            snprintf(message, sizeof(message), "[1][TOS error #%d.][Cancel]", in[0]);
            return alert_run(at, f, 1, message);
        }
        case 54: /* form_center */
            if (!gem_object_read(at, tree, 0, &o)) break;
            r = aes_screen_rect(at);
            x = (r.w - o.w) / 2;
            y = (r.h - o.h) / 2;
            aes_set_w(at, tree, 0, OB_X, x);
            aes_set_w(at, tree, 0, OB_Y, y);
            out[1] = (int16_t)(o.state & OS_OUTLINED ? x - 3 : x);
            out[2] = (int16_t)(o.state & OS_OUTLINED ? y - 3 : y);
            out[3] = (int16_t)(o.state & OS_OUTLINED ? o.w + 6 : o.w);
            out[4] = (int16_t)(o.state & OS_OUTLINED ? o.h + 6 : o.h);
            break;
        case 55: { /* form_keybd */
            int code = (uint16_t)in[1], next;
            out[0] = (int16_t)dialog_key(at, tree, in[0], &code, &next);
            out[1] = (int16_t)next;
            out[2] = (int16_t)code;
            break;
        }
        case 56: { /* form_button */
            int next;
            out[0] = (int16_t)dialog_button(at, tree, in[0], &next);
            out[1] = (int16_t)(in[1] > 1 && !out[0] ? next | 0x8000 : next);
            break;
        }
        case 70: { /* graf_rubberbox */
            int result;
            if (f->state == 0) {
                f->v[0] = in[0];
                f->v[1] = in[1];
                f->v[2] = f->v[8] = in[2];
                f->v[3] = f->v[9] = in[3];
            }
            result = follow(at, f, 0, NULL);
            out[1] = (int16_t)f->v[2];
            out[2] = (int16_t)f->v[3];
            return result;
        }
        case 71: { /* graf_dragbox */
            int result;
            if (f->state == 0) {
                f->v[0] = in[2];
                f->v[1] = in[3];
                f->v[2] = in[0];
                f->v[3] = in[1];
            }
            r.x = in[4];
            r.y = in[5];
            r.w = in[6];
            r.h = in[7];
            result = follow(at, f, 1, &r);
            out[1] = (int16_t)f->v[0];
            out[2] = (int16_t)f->v[1];
            return result;
        }
        case 72: case 73: case 74: break; /* boxes that move, grow and shrink: nothing is shown */
        case 75: { /* graf_watchbox */
            int now, buttons = aes_buttons(at, NULL);
            aes_object_rect(at, tree, in[1], &r);
            now = aes_inside(&r, la_w(at, LA_GCURX), la_w(at, LA_GCURY));
            if (f->state == 0 || now != f->v[0]) {
                f->state = 1;
                f->v[0] = now;
                gem_object_state(at, tree, in[1], (uint16_t)(now ? in[2] : in[3]), 1, NULL);
            }
            out[0] = (int16_t)now;
            return buttons & 1 ? AES_WAIT : AES_DONE;
        }
        case 76: { /* graf_slidebox */
            gem_rect limit;
            int result, room;
            aes_object_rect(at, tree, in[0], &limit);
            if (f->state == 0) {
                aes_object_rect(at, tree, in[1], &r);
                f->v[0] = r.x;
                f->v[1] = r.y;
                f->v[2] = r.w;
                f->v[3] = r.h;
            }
            result = follow(at, f, in[2] ? 3 : 2, &limit);
            room = in[2] ? limit.h - f->v[3] : limit.w - f->v[2];
            out[0] = (int16_t)(room > 0 ? ((in[2] ? f->v[1] - limit.y : f->v[0] - limit.x) * 1000L + room / 2) / room : 0);
            return result;
        }
        case 77:
            out[1] = (int16_t)g->wchar;
            out[2] = (int16_t)g->hchar;
            out[3] = (int16_t)g->wbox;
            out[4] = (int16_t)g->hbox;
            break;
        case 78: /* graf_mouse */
            if (in[0] == 256) gem_hide_mouse(at);
            else if (in[0] == 257) gem_show_mouse(at, 0);
            else if (in[0] == 255) {
                uint16_t mask[16], data[16];
                const uint8_t *p = atari_memory(at, f->ain[0], 74, 0);
                if (!p) break;
                for (int i = 0; i < 16; ++i) {
                    mask[i] = get16(p + 10 + i * 2);
                    data[i] = get16(p + 42 + i * 2);
                }
                g->mouse_form = 255;
                gem_mouse_form(at, (int16_t)get16(p), (int16_t)get16(p + 2), 1, (int16_t)get16(p + 6), (int16_t)get16(p + 8), mask, data);
            } else mouse_shape(at, in[0]);
            break;
        case 79: /* graf_mkstate */
            (void)aes_buttons(at, NULL);
            out[1] = (int16_t)la_w(at, LA_GCURX);
            out[2] = (int16_t)la_w(at, LA_GCURY);
            out[3] = (int16_t)(la_w(at, LA_MOUSE_BT) & 3);
            out[4] = (int16_t)(at->tos->shift & 15);
            break;
        case 80: /* scrp_read */
            aes_put_text(at, f->ain[0], g->scrap, sizeof(g->scrap));
            out[0] = g->scrap[0] != 0;
            break;
        case 81: aes_get_text(at, f->ain[0], g->scrap, sizeof(g->scrap)); break;
        case 110: out[0] = (int16_t)resource_load(at, f); break;
        case 111: { /* rsrc_free */
            uint32_t base = gem_l(at, f->global + 14);
            if (base) (void)tos_free(at, base);
            gem_pl(at, f->global + 14, 0);
            gem_pl(at, f->global + 10, 0);
            break;
        }
        case 112:
            f->aout[0] = resource_address(at, f, in[0], in[1], 0);
            out[0] = f->aout[0] != 0;
            break;
        case 113: {
            uint32_t a = resource_address(at, f, in[0], in[1], 1);
            if (a && atari_memory(at, a, 4, 1)) gem_pl(at, a, f->ain[0]);
            else out[0] = 0;
            break;
        }
        case 114: object_fix(at, tree, in[0]); break;
        case 120: /* shel_read */
            aes_put_text(at, f->ain[0], g->shell_command[0] ? g->shell_command : at->tos->name, 128);
            if (atari_memory(at, f->ain[1], 128, 1)) {
                const char *tail = g->shell_command[0] ? g->shell_tail : at->tos->tail;
                size_t length = strlen(tail);
                atari_poke(at, f->ain[1], 1, (uint32_t)length);
                aes_put_text(at, f->ain[1] + 1, tail, 127);
            }
            break;
        case 121: /* shel_write */
            aes_get_text(at, f->ain[0], g->shell_command, sizeof(g->shell_command));
            aes_get_text(at, f->ain[1] ? f->ain[1] + 1 : 0, g->shell_tail, sizeof(g->shell_tail));
            g->shell_write = in[0];
            break;
        case 122: { /* shel_get */
            int length = in[0] < 0 ? 0 : in[0] > (int)sizeof(g->shell_buffer) ? (int)sizeof(g->shell_buffer) : in[0];
            if (atari_memory(at, f->ain[0], (uint32_t)length, 1))
                for (int i = 0; i < length; ++i) atari_poke(at, f->ain[0] + (uint32_t)i, 1, (uint8_t)g->shell_buffer[i]);
            break;
        }
        case 123: { /* shel_put */
            int length = in[0] < 0 ? 0 : in[0] > (int)sizeof(g->shell_buffer) - 1 ? (int)sizeof(g->shell_buffer) - 1 : in[0];
            const uint8_t *p = atari_memory(at, f->ain[0], (uint32_t)length, 0);
            if (p) {
                memcpy(g->shell_buffer, p, (size_t)length);
                g->shell_buffer[length] = 0;
            }
            break;
        }
        case 124: out[0] = (int16_t)shell_find(at, f); break;
        case 125: { /* shel_envrn */
            uint32_t environment = gem_l(at, at->tos->process[at->tos->current].basepage + 44), found = 0;
            char entry[TOS_PATH];
            size_t length;
            aes_get_text(at, f->ain[1], text, sizeof(text));
            length = strlen(text);
            for (uint32_t p = environment, count = 0; environment && count < 256 && atari_peek(at, p, 1); ++count) {
                aes_get_text(at, p, entry, sizeof(entry));
                if (length && !strncmp(entry, text, length)) {
                    found = p + (uint32_t)length;
                    break;
                }
                p += (uint32_t)strlen(entry) + 1;
            }
            if (atari_memory(at, f->ain[0], 4, 1)) gem_pl(at, f->ain[0], found);
            break;
        }
        default: out[0] = 0; break;
    }
    return AES_DONE;
}

/* How many words a call gives back. */
static int out_count(int opcode)
{
    switch (opcode) {
        case 21: case 22: case 54: case 77: case 79: case 104: case 108: return 5;
        case 25: return 7;
        case 44: case 55: case 70: case 71: return 3;
        case 46: case 56: case 90: case 91: return 2;
        default: return 1;
    }
}

int gem_aes(xxemul_atari *at, uint32_t pb)
{
    atari_gem *g = at->gem;
    gem_frame *f = current_frame(at);
    if (!f || f->calling || f->pb != pb) { /* a new call; one that was left behind is given up */
        const uint8_t *p = atari_memory(at, pb, 24, 0);
        if (f && f->calling) {
            if (g->level + 1 >= GEM_FRAMES) return 1;
            ++g->level;
        } else if (!f) g->level = g->level < 0 ? 0 : g->level;
        if (!p) return 1;
        f = &g->frame[g->level];
        memset(f, 0, sizeof(*f));
        f->active = 1;
        f->pb = pb;
        f->control = get32(p);
        f->global = get32(p + 4);
        f->int_in = get32(p + 8);
        f->int_out = get32(p + 12);
        f->addr_in = get32(p + 16);
        f->addr_out = get32(p + 20);
        f->opcode = gem_w(at, f->control);
        for (int i = 0; i < 16; ++i) f->in[i] = (int16_t)gem_w(at, f->int_in + (uint32_t)i * 2);
        for (int i = 0; i < 4; ++i) f->ain[i] = gem_l(at, f->addr_in + (uint32_t)i * 4);
        f->clock = gem_milliseconds(at);
    }
    for (;;) {
        int result;
        if (!jobs_run(at, f)) return 1; /* drawing code of the guest runs; then this call is made again */
        if (f->done) break;
        result = aes_function(at, f);
        if (f->calling) {
            if (result == AES_DONE) f->done = 1;
            return 1;
        }
        if (result == AES_WAIT) return tos_wait(at, 2);
        if (result == AES_DONE) f->done = 1;
    }
    for (int i = 0, n = out_count(f->opcode); i < n; ++i) gem_pw(at, f->int_out + (uint32_t)i * 2, f->out[i]);
    if (f->opcode == 112) gem_pl(at, f->addr_out, f->aout[0]);
    f->active = 0;
    --g->level;
    return 1;
}

/* --- start and end ----------------------------------------------------------------------------------------- */

void gem_aes_create(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    g->double_click = 3;
    g->level = -1;
    snprintf(g->shell_buffer, sizeof(g->shell_buffer), "#a000000\r\n#b000000\r\n#c7770007000600070055200505552220770557075055507703111103\r\n#d\r\n");
}

void gem_aes_resolution(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    gem_rect desk;
    g->wchar = 8;
    g->hchar = at->tos->rez == 2 ? 16 : 8;
    g->wbox = 16;
    g->hbox = g->hchar + 3;
    aes_windows_reset(at, -1);
    g->under_menu.valid = g->under_dialog.valid = 0;
    desk = aes_desk(at);
    aes_make_object(at, GEM_DESKTOP, 0, -1, -1, -1, G_BOX, OF_LASTOB, 0, at->tos->rez == 2 ? 0x00001141u : 0x00001143u, desk.x, desk.y, desk.w, desk.h);
    g->desktop_tree = GEM_DESKTOP;
    g->desktop_object = 0;
    mouse_shape(at, 0);
    if (g->desktop_shown) gem_aes_desktop(at);
}

void gem_aes_desktop(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    gem_rect desk = aes_desk(at);
    g->desktop_shown = 1;
    aes_bar_draw(at);
    aes_expose(at, &desk, -1);
    mouse_shape(at, 0);
    gem_show_mouse(at, 1);
}

void gem_aes_terminate(xxemul_atari *at, int process)
{
    atari_gem *g = at->gem;
    int owner = g->app_count && g->apps[g->app_count - 1] == process;
    for (int i = 0; i < GEM_FRAMES; ++i) g->frame[i].active = 0;
    g->level = -1;
    if (!owner) return;
    --g->app_count;
    g->application = g->app_count ? g->apps[g->app_count - 1] : 0;
    g->started = g->app_count > 0;
    aes_dialog_reset(at);
    aes_restore(at, &g->under_dialog);
    g->update = g->mouse_control = 0;
    g->message_count = 0;
    aes_windows_reset(at, process);
}

void gem_aes_destroy(xxemul_atari *at)
{
    atari_gem *g = at->gem;
    free(g->under_menu.data);
    free(g->under_dialog.data);
    free(g->files);
}
