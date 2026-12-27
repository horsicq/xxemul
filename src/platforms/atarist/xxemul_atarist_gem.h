/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
/* The built-in GEM: what the raster code, the VDI, the AES and Line-A share. */
#ifndef XXEMUL_ATARIST_GEM_H
#define XXEMUL_ATARIST_GEM_H

#include "xxemul_atarist_tos.h"

enum {
    GEM_WORKSTATIONS = 16,    /* handles 1..16; slot 0 belongs to the AES */
    GEM_POINTS = 1024,        /* vertices of one call */
    GEM_INTIN = 1024,
    GEM_WINDOWS = 8,
    GEM_MESSAGES = 32,
    GEM_RECTS = 48,
    GEM_FRAMES = 4,           /* AES calls inside each other (drawing code of the guest) */
    GEM_JOBS = 4,
    GEM_LEVELS = 32,          /* depth of an object tree */
    GEM_OBJECTS = 4096,       /* objects visited in one walk */
    GEM_BUTTON_EVENTS = 16,
    GEM_TEXT = 256
};

/* Guest memory of the GEM: code with line F opcodes sits between the stubs of
 * the TOS, the rest in the scratch area. */
enum {
    GEM_TRAP = TOS_STUBS + CALL_GEM * 8,
    GEM_MOUSE_CODE = TOS_STUBS + 0x280,   /* jsr (a1); F; jsr (a1); F; jsr (a1); F; rts; F; rts; F; rts */
    GEM_MOUSE_BUTTON = GEM_MOUSE_CODE,
    GEM_MOUSE_BUTTON_DONE = GEM_MOUSE_CODE + 2,
    GEM_MOUSE_MOTION = GEM_MOUSE_CODE + 4,
    GEM_MOUSE_MOTION_DONE = GEM_MOUSE_CODE + 6,
    GEM_MOUSE_CURSOR = GEM_MOUSE_CODE + 8,
    GEM_MOUSE_END = GEM_MOUSE_CODE + 10,
    GEM_CURSOR_VECTOR = GEM_MOUSE_CODE + 14,
    GEM_BUTTON_VECTOR = GEM_MOUSE_CODE + 18,   /* the end of the chain of vex_butv: here the AES gets the buttons */
    GEM_RTS = TOS_STUBS + 0x2f8,

    GEM_TIMER_CODE = TOS_GEM,             /* etv_timer: USER_TIM, then NEXT_TIM */
    GEM_LINEA_CODE = TOS_GEM + 0x20,      /* sixteen "A00n; rts" */
    GEM_LINEA_TABLE = TOS_GEM + 0x60,     /* their addresses */
    GEM_FONT_TABLE = TOS_GEM + 0xa0,      /* the three font headers and 0 */
    GEM_PARMBLK = TOS_GEM + 0xc0,         /* for the drawing code of a guest; one for each frame */
    GEM_DESKTOP = TOS_GEM + 0x180,        /* the tree of the empty desktop */
    GEM_VDI_ARRAYS = TOS_GEM + 0x200,     /* contrl, intin, ptsin, intout, ptsout of Line-A */
    GEM_ALERT = TOS_GEM + 0x400,          /* tree, strings and icon of an alert */
    GEM_FSEL = TOS_GEM + 0x1000,          /* the file selector */
    GEM_SCREEN_BUFFER = TOS_GEM + 0x3000, /* WF_SCREEN: 8000 bytes */
    GEM_SCREEN_BUFFER_SIZE = 0x4000
};

/* Line-A variables, relative to TOS_LINEA. */
enum {
    LA_M_POS_HX = -856, LA_M_POS_HY = -854, LA_M_PLANES = -852, LA_M_CDB_BG = -850, LA_M_CDB_FG = -848, LA_MASK_FORM = -846,
    LA_INQ_TAB = -782, LA_DEV_TAB = -692, LA_GCURX = -602, LA_GCURY = -600, LA_M_HID_CT = -598, LA_MOUSE_BT = -596, LA_REQ_COL = -594,
    LA_SIZ_TAB = -498, LA_CUR_WORK = -464, LA_DEF_FONT = -460, LA_FONT_RING = -456, LA_FONT_COUNT = -440,
    LA_CUR_MS_STAT = -348, LA_V_HID_CNT = -346, LA_CUR_X = -344, LA_CUR_Y = -342, LA_CUR_FLAG = -340, LA_MOUSE_FLAG = -339,
    LA_USER_TIM = -66, LA_NEXT_TIM = -62, LA_USER_BUT = -58, LA_USER_CUR = -54, LA_USER_MOT = -50,
    LA_V_CEL_HT = -46, LA_V_CEL_MX = -44, LA_V_CEL_MY = -42, LA_V_CEL_WR = -40, LA_V_COL_BG = -38, LA_V_COL_FG = -36,
    LA_V_CUR_AD = -34, LA_V_CUR_OF = -30, LA_V_CUR_XY = -28, LA_V_PERIOD = -24, LA_V_CUR_CT = -23, LA_V_FNT_AD = -22,
    LA_V_FNT_ND = -18, LA_V_FNT_ST = -16, LA_V_FNT_WD = -14, LA_V_REZ_HZ = -12, LA_V_OFF_AD = -10, LA_V_REZ_VT = -4, LA_BYTES_LIN = -2,
    LA_PLANES = 0, LA_WIDTH = 2, LA_CONTRL = 4, LA_INTIN = 8, LA_PTSIN = 12, LA_INTOUT = 16, LA_PTSOUT = 20,
    LA_COLBIT0 = 24, LA_LSTLIN = 32, LA_LNMASK = 34, LA_WMODE = 36, LA_X1 = 38, LA_Y1 = 40, LA_X2 = 42, LA_Y2 = 44,
    LA_PATPTR = 46, LA_PATMSK = 50, LA_MFILL = 52, LA_CLIP = 54, LA_XMINCL = 56, LA_YMINCL = 58, LA_XMAXCL = 60, LA_YMAXCL = 62,
    LA_XDDA = 64, LA_DDAINC = 66, LA_SCALDIR = 68, LA_MONO = 70, LA_SOURCEX = 72, LA_SOURCEY = 74, LA_DESTX = 76, LA_DESTY = 78,
    LA_DELX = 80, LA_DELY = 82, LA_FBASE = 84, LA_FWIDTH = 88, LA_STYLE = 90, LA_LITEMASK = 92, LA_SKEWMASK = 94, LA_WEIGHT = 96,
    LA_ROFF = 98, LA_LOFF = 100, LA_SCALE = 102, LA_CHUP = 104, LA_TEXTFG = 106, LA_SCRTCHP = 108, LA_SCRPT2 = 112, LA_TEXTBG = 114,
    LA_COPYTRAN = 116, LA_SEEDABORT = 118
};

typedef struct gem_rect {
    int x, y, w, h;
} gem_rect;

/* Inclusive corners. */
typedef struct gem_clip {
    int x0, y0, x1, y1;
} gem_clip;

/* Interleaved planes of 16-bit words, as on the screen. */
typedef struct gem_surface {
    uint8_t *mem;
    int w, h, planes, stride;
} gem_surface;

/* What an area is filled with. Sixteen rows; with several planes there is a
 * pattern for each of them and the colour is not used. */
typedef struct gem_fill {
    uint16_t pattern[16 * 8];
    int rows;                 /* a power of two */
    int multi;
    int color;                /* pixel value */
    int mode;                 /* 1 replace, 2 transparent, 3 xor, 4 reverse transparent */
} gem_fill;

typedef struct gem_attr {
    int used, owner;
    int line_color, line_type, line_width, line_begin, line_end;
    uint16_t line_user;
    int marker_color, marker_type, marker_height;
    int text_color, text_font, text_effects, text_rotation, text_h, text_v;
    int font;                 /* 0: 6x6, 1: 8x8, 2: 8x16 */
    int cell_w, cell_h;       /* after scaling */
    int fill_color, fill_interior, fill_style, fill_perimeter;
    uint16_t user_pattern[16 * 4];
    int user_planes;
    int mode, clipping;
    gem_clip clip;
    int input[5];
} gem_attr;

typedef struct gem_window {
    int used, open, kind, owner;
    gem_rect current, previous, full;
    uint32_t name, info;
    int hslide, vslide, hsize, vsize;
} gem_window;

typedef struct gem_job {
    uint32_t tree;
    int start, depth;
    gem_clip clip;
    int running;
    int object, level, count;
    int x[GEM_LEVELS], y[GEM_LEVELS];
    int called;               /* the guest's drawing code runs */
    gem_rect box;             /* of that object */
} gem_job;

typedef struct gem_frame {
    int active, done, opcode, calling;
    uint32_t pb, control, global, int_in, int_out, addr_in, addr_out;
    int16_t in[16], out[8];
    uint32_t ain[4], aout[2];
    int state;
    int v[24];                /* what a call keeps while it waits */
    uint64_t clock;
    gem_job job[GEM_JOBS];
    int jobs;
    xxemul_m68k_state saved;
} gem_frame;

typedef struct gem_button_event {
    int buttons, x, y;
    uint64_t clock;
} gem_button_event;

/* A text field that is edited. */
typedef struct gem_edit {
    uint32_t tree;
    int object, position, shown;
} gem_edit;

typedef struct gem_saved {
    uint8_t *data;
    size_t capacity;
    gem_rect area;            /* x and w in whole words */
    int valid;
} gem_saved;

struct atari_gem {
    /* mouse */
    int cursor_drawn, cursor_rows, cursor_words, cursor_planes, cursor_stride;
    uint32_t cursor_address;
    uint8_t cursor_save[16 * 2 * 8 * 2];
    int hw_buttons;
    int mouse_moved, mouse_x, mouse_y;
    uint32_t mouse_d[2], mouse_a[2];
    gem_button_event button[GEM_BUTTON_EVENTS];
    unsigned button_head, button_count;
    int user_buttons;         /* what the AES has seen so far */
    int click_x, click_y;

    /* VDI */
    gem_attr ws[GEM_WORKSTATIONS + 1];
    int16_t requested[16][3];
    uint8_t *text_buffer;
    size_t text_capacity;
    int16_t intin[GEM_INTIN], ptsin[GEM_POINTS * 2], intout[300], ptsout[16];
    int alpha;                /* text mode of the escapes */

    /* AES */
    gem_frame frame[GEM_FRAMES];
    int level;                /* the frame that runs; -1: none */
    int started, application; /* appl_init was called; the process */
    int desktop_shown;
    int wchar, hchar, wbox, hbox;
    int mouse_form, hidden_by_aes;
    gem_window window[GEM_WINDOWS];
    int order[GEM_WINDOWS];   /* open windows, the top one last */
    int order_count;
    uint32_t desktop_tree;
    int desktop_object;
    gem_rect list[GEM_RECTS]; /* of wind_get */
    int list_count, list_next;
    int update, mouse_control;
    int16_t message[GEM_MESSAGES][8];
    unsigned message_head, message_count;
    uint32_t menu;            /* the tree of the bar; 0: none */
    int menu_title, menu_box, menu_item;
    gem_saved under_menu, under_dialog;
    int manager;              /* what the screen manager does */
    int manager_window, manager_part, manager_x, manager_y;
    gem_rect manager_box, manager_shown;
    uint64_t manager_clock;
    int swallow;              /* the release of a click that was used up */
    int raw_buttons;          /* the buttons as the queue says */
    int dlg_state, dlg_object, dlg_inside;
    uint64_t dlg_clock;
    int menu_owner;
    int apps[8], app_count;   /* processes that called appl_init */
    int double_click;
    gem_edit edit;
    char scrap[TOS_PATH];
    char shell_command[TOS_PATH];
    char shell_tail[128];
    int shell_write;
    char shell_buffer[1024];
    /* file selector and alert */
    tos_entry *files;
    int file_count, file_top, file_drive;
    char file_path[TOS_PATH], file_mask[16];
    uint32_t dialog_tree;
};

typedef struct atari_gem atari_gem;

/* --- memory ------------------------------------------------------------------ */
static inline int gem_w(xxemul_atari *at, uint32_t a) { return (int16_t)atari_peek(at, a, 2); }
static inline uint32_t gem_l(xxemul_atari *at, uint32_t a) { return atari_peek(at, a, 4); }
static inline void gem_pw(xxemul_atari *at, uint32_t a, int v) { atari_poke(at, a, 2, (uint32_t)v & 0xffffu); }
static inline void gem_pl(xxemul_atari *at, uint32_t a, uint32_t v) { atari_poke(at, a, 4, v); }
static inline uint8_t *gem_la(xxemul_atari *at) { return at->e->region_data + TOS_LINEA; }
static inline int la_w(xxemul_atari *at, int offset) { return (int16_t)get16(gem_la(at) + offset); }
static inline uint32_t la_l(xxemul_atari *at, int offset) { return get32(gem_la(at) + offset); }
static inline void la_pw(xxemul_atari *at, int offset, int v) { put16(gem_la(at) + offset, (uint32_t)v & 0xffffu); }
static inline void la_pl(xxemul_atari *at, int offset, uint32_t v) { put32(gem_la(at) + offset, v); }

/* --- raster (xxemul_atarist_gem.c) ---------------------------------------------- */
int gem_screen(xxemul_atari *at, gem_surface *s);
void gem_screen_clip(const gem_surface *s, gem_clip *c);
int gem_clip_and(gem_clip *c, const gem_clip *other);
int gem_colors(int planes);
int gem_pixel_of(int planes, int index);
int gem_index_of(int planes, int pixel);
int gem_get_pixel(const gem_surface *s, int x, int y);
void gem_plot(const gem_surface *s, const gem_clip *c, int x, int y, int color, int mode, int bit);
void gem_fill_rect(const gem_surface *s, const gem_clip *c, int x0, int y0, int x1, int y1, const gem_fill *f);
void gem_line(const gem_surface *s, const gem_clip *c, int x0, int y0, int x1, int y1, int color, int mode, uint16_t *style, int last);
void gem_polygon(const gem_surface *s, const gem_clip *c, const int16_t *xy, int count, const gem_fill *f);
void gem_blit(const gem_surface *src, int sx, int sy, const gem_surface *dst, const gem_clip *c, int dx, int dy, int w, int h, int op);
void gem_expand(const gem_surface *src, int sx, int sy, const gem_surface *dst, const gem_clip *c, int dx, int dy, int w, int h, int fg, int bg, int mode);
void gem_seed_fill(const gem_surface *s, const gem_clip *c, int x, int y, int boundary, const gem_fill *f);
void gem_solid(gem_fill *f, int color, int mode);
void gem_pattern(gem_fill *f, int interior, int style, int color, int mode, const gem_attr *a, int planes);
void gem_cursor_hide(xxemul_atari *at);
void gem_cursor_show(xxemul_atari *at);
void gem_mouse_form(xxemul_atari *at, int hot_x, int hot_y, int planes, int bg, int fg, const uint16_t *mask, const uint16_t *data);
void gem_show_mouse(xxemul_atari *at, int force);
void gem_hide_mouse(xxemul_atari *at);
uint64_t gem_milliseconds(const xxemul_atari *at);
/* Runs guest code with one long on the stack; the call of the GEM is made again when it returns. */
int gem_call_guest(xxemul_atari *at, uint32_t function, uint32_t argument, xxemul_m68k_state *saved);

/* --- VDI (xxemul_atarist_vdi.c) ---------------------------------------------------- */
int gem_vdi(xxemul_atari *at, uint32_t pb);
void gem_vdi_reset(xxemul_atari *at);
void gem_attr_default(xxemul_atari *at, gem_attr *a);
void gem_set_font(xxemul_atari *at, gem_attr *a, int font, int cell_h);
/* Text with its cell's top left corner at x, y. */
void gem_text(xxemul_atari *at, const gem_surface *s, const gem_clip *c, int x, int y, const uint8_t *text, int count, const gem_attr *a, const int *positions);
int gem_text_width(const gem_attr *a, int count);
void gem_ellipse_points(int cx, int cy, int rx, int ry, int begin, int end, int16_t *xy, int *count, int pie);
void gem_tables(xxemul_atari *at);
void gem_draw_text_bitmap(xxemul_atari *at, const gem_surface *s, const gem_clip *c, int x, int y, int ax, int ay, const uint8_t *source, int w, int h, int effects, int weight,
                          unsigned lite, unsigned skew, int underline, int out_w, int out_h, int rotation, int fg, int bg, int mode);
void gem_copy_raster(xxemul_atari *at, uint32_t source, uint32_t target, const int16_t *p, int mode, int transparent, int fg, int bg, const gem_clip *clip);

/* --- Line-A (xxemul_atarist_linea.c) ---------------------------------------------- */
void gem_linea_create(xxemul_atari *at);

/* --- AES (xxemul_atarist_aes.c, xxemul_atarist_wind.c) -------------------------------- */
enum { G_BOX = 20, G_TEXT, G_BOXTEXT, G_IMAGE, G_USERDEF, G_IBOX, G_BUTTON, G_BOXCHAR, G_STRING, G_FTEXT, G_FBOXTEXT, G_ICON, G_TITLE };
enum { OF_SELECTABLE = 1, OF_DEFAULT = 2, OF_EXIT = 4, OF_EDITABLE = 8, OF_RBUTTON = 16, OF_LASTOB = 32, OF_TOUCHEXIT = 64, OF_HIDETREE = 128, OF_INDIRECT = 256 };
enum { OS_SELECTED = 1, OS_CROSSED = 2, OS_CHECKED = 4, OS_DISABLED = 8, OS_OUTLINED = 16, OS_SHADOWED = 32 };
enum { AES_AGAIN = 0, AES_DONE = 1, AES_WAIT = 2 };
enum { OB_NEXT = 0, OB_HEAD = 2, OB_TAIL = 4, OB_TYPE = 6, OB_FLAGS = 8, OB_STATE = 10, OB_SPEC = 12, OB_X = 16, OB_Y = 18, OB_W = 20, OB_H = 22 };
enum {
    WM_REDRAW = 20, WM_TOPPED, WM_CLOSED, WM_FULLED, WM_ARROWED, WM_HSLID, WM_VSLID, WM_SIZED, WM_MOVED, WM_NEWTOP, MN_SELECTED = 10
};

typedef struct gem_object {
    int next, head, tail, type, flags, state;
    uint32_t spec;
    int x, y, w, h;
} gem_object;

typedef struct aes_draw {
    xxemul_atari *at;
    gem_surface s;
    gem_clip clip;
} aes_draw;

int gem_aes(xxemul_atari *at, uint32_t pb);
void gem_aes_create(xxemul_atari *at);
void gem_aes_resolution(xxemul_atari *at);
void gem_aes_terminate(xxemul_atari *at, int process);
void gem_aes_destroy(xxemul_atari *at);
void gem_aes_desktop(xxemul_atari *at);

static inline uint32_t gem_ob(uint32_t tree, int index) { return tree + (uint32_t)index * 24u; }
int gem_object_read(xxemul_atari *at, uint32_t tree, int index, gem_object *o);
int gem_object_parent(xxemul_atari *at, uint32_t tree, int index);
void gem_object_offset(xxemul_atari *at, uint32_t tree, int index, int *x, int *y);
int gem_object_find(xxemul_atari *at, uint32_t tree, int start, int depth, int x, int y);
void gem_object_state(xxemul_atari *at, uint32_t tree, int index, int state, int redraw, const gem_clip *clip);
int aes_draw_begin(xxemul_atari *at, aes_draw *d, const gem_clip *clip);
void aes_draw_end(aes_draw *d);
void aes_fill(aes_draw *d, int x, int y, int w, int h, int color, int pattern, int mode);
void aes_box(aes_draw *d, int x, int y, int w, int h, int thickness, int color);
void aes_text(aes_draw *d, int x, int y, const char *text, int count, int small, int color, int mode);
void aes_xor_box(xxemul_atari *at, const gem_rect *r);
void aes_tree_draw(xxemul_atari *at, uint32_t tree, int start, int depth, const gem_clip *clip);
void aes_save(xxemul_atari *at, gem_saved *saved, gem_rect area);
void aes_restore(xxemul_atari *at, gem_saved *saved);
void aes_message(xxemul_atari *at, int type, int a, int b, int c, int d, int e);
int aes_dialog(xxemul_atari *at, uint32_t tree, int start, int *result);
void aes_dialog_reset(xxemul_atari *at);
int aes_buttons(xxemul_atari *at, int *pressed);
int aes_button_step(xxemul_atari *at, int *pressed);
void aes_make_object(xxemul_atari *at, uint32_t tree, int index, int next, int head, int tail, int type, int flags, int state, uint32_t spec, int x, int y, int w, int h);
void aes_get_text(xxemul_atari *at, uint32_t address, char *text, size_t capacity);
void aes_put_text(xxemul_atari *at, uint32_t address, const char *text, size_t limit);
void aes_object_rect(xxemul_atari *at, uint32_t tree, int index, gem_rect *r);
int aes_inside(const gem_rect *r, int x, int y);
gem_rect aes_screen_rect(xxemul_atari *at);
int aes_rect_and(gem_rect *a, const gem_rect *b);
void aes_clip_of(const gem_rect *r, gem_clip *c);
void aes_set_w(xxemul_atari *at, uint32_t tree, int index, int field, int value);

int aes_window_call(xxemul_atari *at, gem_frame *f);
int aes_event_call(xxemul_atari *at, gem_frame *f);
int aes_menu_call(xxemul_atari *at, gem_frame *f);
int aes_fsel_call(xxemul_atari *at, gem_frame *f);
void aes_expose(xxemul_atari *at, const gem_rect *area, int skip);
void aes_bar_draw(xxemul_atari *at);
void aes_windows_reset(xxemul_atari *at, int process);
gem_rect aes_desk(xxemul_atari *at);

#endif
