/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_H
#define XXEMUL_INTERNAL_WIN16_H

#include "xxemul_internal.h"
#include "xxemul_win16_gdi.h"
#include "xxemul_win16_library.h"
#include "xxemul_win16_messages.h"
#include "xxemul_win16_resources.h"
#include <xxemul/xxemul_win16.h>

enum {
    WIN16_GDT_BASE = 0x1000,
    WIN16_GDT_SLOTS = 2048,
    WIN16_SEGMENT_SIZE = 0x10000,
    WIN16_GATE_SLOT = 1,
    WIN16_PSP_SLOT = 2,
    WIN16_ENV_SLOT = 3,
    WIN16_STACK_SLOT = 4,
    WIN16_FIRST_IMAGE_SLOT = 5,
    WIN16_DYNAMIC_SEGMENTS = 1024, /* each block has its own 64 KiB segment */
    WIN16_X87_WAIT_INTERRUPT = 0x3d,
    WIN16_GATE_STRIDE = 4,
    WIN16_PROC_THUNK_BASE = 0xf000,
    WIN16_PROC_THUNK_SIZE = 8,
    WIN16_PROC_THUNK_COUNT = 128,
    WIN16_MODULE_ICON_BASE = 0x0200, WIN16_SYSTEM_ICON_BASE = 0x0220, WIN16_SYSTEM_ICON_FIRST_ID = 32512,
    WIN16_SELFLOAD_RETURN_GATE = 0xffd0,
    WIN16_UNHOOKED_EMS_GATE = 0xff00,
    WIN16_CALLBACK_GATE = 0xfffc,
    WIN16_MAX_FILES = 32,
    WIN16_COMM_PORTS = 4,
    WIN16_DCB_BYTES = 25, /* byte-packed 16-bit DCB (Id@0, BaudRate@1 ... TxDelay@23) */
    WIN16_WM_COMMNOTIFY = 0x0044, /* posted on serial RX when EnableCommNotification set */
    WIN16_CN_RECEIVE = 0x0001,    /* WM_COMMNOTIFY lParam: characters received */
    WIN16_CN_TRANSMIT = 0x0002,   /* WM_COMMNOTIFY lParam: transmit queue low */
    WIN16_CN_EVENT = 0x0004,      /* WM_COMMNOTIFY lParam: a SetCommEventMask event */
    WIN16_TIMER_COUNT = 32,
    WIN16_BOOT_DRIVE = 'C' - 'A',
    WIN16_DRIVE_COUNT = 26,
    WIN16_PATH_SIZE = 260,
    WIN16_MAX_TASK_DEPTH = 4,
    WIN16_TASK_WINDOW_SPAN = 0x1800,
    WIN16_MAIN_WINDOW = 0x0100,
    WIN16_WINDOW_ORDER_SPAN = 256,
    WIN16_FIRST_TASK_MODULE = WIN16_GDT_SLOTS * 8,
    WIN16_LAST_TASK_MODULE = 0x7eff,
    WIN16_FIRST_CHILD_TASK = 0x8000
};

typedef struct win16_import {
    char module[32];
    char name[256];
    char symbol[300];
    uint16_t ordinal;
} win16_import;

/* A place in the program that refers to a DLL. Exported data needs its real address there. */
typedef struct win16_import_fixup {
    uint32_t import;
    uint16_t slot, offset;
    uint8_t type;
} win16_import_fixup;

typedef struct win16_timer {
    uint64_t deadline;
    uint32_t procedure;
    uint16_t hwnd, id, period;
} win16_timer;

enum win16_child_schedule {
    WIN16_CHILD_RUNNING,
    WIN16_CHILD_STARTING,
    WIN16_PARENT_RUNNING
};

struct win16_window_destruction {
    uint16_t sp, ss;
    uint8_t stage;
};

struct xxemul_win16 {
    xxemul *cpu;
    xxemul_win16_profile profile;
    win16_import *imports;
    size_t import_count, import_capacity;
    win16_import_fixup *import_fixups;
    size_t import_fixup_count, import_fixup_capacity;
    unsigned first_dynamic_slot, instance_slot;
    uint16_t stack_top, stack_size, heap_limit, local_next, command_offset;
    uint16_t quit_code;
    uint16_t dos_error;
    uint8_t quitting, started, dialog_pending, initial_event;
    win16_message_queue messages;
    win16_broadcast_queue broadcasts;
    win16_timer timers[WIN16_TIMER_COUNT];
    uint16_t error_mode;
    uint16_t dialog_response;
    int exit_code;
    xxemul_win16_dialog dialog;
    xx_io_device *files[WIN16_MAX_FILES];
    struct {
        uint8_t open;              /* OpenComm called, CloseComm not yet */
        uint16_t event_mask;       /* events the app watches (SetCommEventMask) */
        uint16_t events;           /* latched events (GetCommEventMask) */
        uint16_t notify_hwnd;      /* EnableCommNotification window (0 = disabled) */
        uint16_t notify_flags;     /* CN_* delivered to notify_hwnd */
        uint8_t rx_idle;           /* edge gate: one CN_RECEIVE per empty->data */
        uint8_t tx_notify;         /* pending CN_TRANSMIT (transmit queue drained) */
        uint8_t ev_idle;           /* edge gate: one CN_EVENT per no-event->event */
        uint8_t dcb[WIN16_DCB_BYTES];
    } comm[WIN16_COMM_PORTS];
    char workdir[4096];
    char image_path[260];
    char image_long_path[260];
    struct xxemul_win16 *parent_task;
    struct win16_atom *global_atoms;
    size_t global_atom_capacity;
    char **registered_window_messages;
    size_t registered_window_message_count, registered_window_message_capacity;
    char error[512];
    char module_name[256];
    uint8_t segment_locks[WIN16_GDT_SLOTS];
    uint8_t discarded_globals[WIN16_DYNAMIC_SEGMENTS];
    uint32_t dos_vectors[256];
    uint32_t x87_exception_handler;
    win16_resources *resources;
    xxemul_status resource_status;
    win16_library *libraries;
    struct win16_library_init *library_initialization;
    struct win16_selfload *selfload;
    struct {
        uint16_t module, resource, references, segments, owner;
        uint32_t huge_size; /* a GlobalAlloc block above 64 KiB */
    } loaded_resources[WIN16_DYNAMIC_SEGMENTS];
    struct {
        char caption[WIN16_DIALOG_TEXT_SIZE];
        char text[sizeof(((xxemul_win16_dialog *)0)->text)];
    } window;
    uint64_t window_order, next_window_order;
    uint32_t window_procedure;
    int32_t window_x, window_y, window_width, window_height;
    uint16_t window_handle;
    const struct win16_window_class *window_class;
    char window_dialog_class[64];
    struct win16_menu *menus;
    struct win16_menu *popup_root, *popup;
    uint16_t popup_owner, popup_flags;
    uint8_t tracking_popup;
    struct win16_accelerator_table *accelerator_tables;
    struct win16_scrollbar *scrollbars;
    uint16_t next_menu;
    struct {
        const uint8_t *resource;
        size_t length;
        uint32_t references;
    } module_icons[16];
    uint32_t system_icon_references[6];
    uint16_t callback_sp, callback_result;
    struct win16_window_destruction window_destruction;
    uint8_t window_visible, callback_active, callback_arg_bytes;
    uint16_t solid_brushes_in_use, hollow_brushes;
    uint32_t solid_brush_colors[16];
    uint8_t brush_hatches[16];
    uint8_t stock_mono[WIN16_DC_COUNT][52]; /* header, black and white palette, one scanline */
    struct win16_metafile *metafiles[WIN16_METAFILE_COUNT];
    win16_dc device_contexts[WIN16_DC_COUNT];
    win16_region regions[WIN16_REGION_COUNT];
    win16_font_enum_frame font_enum_frames[WIN16_FONT_ENUM_DEPTH];
    unsigned font_enum_depth;
    win16_bitmap bitmaps[WIN16_BITMAP_COUNT];
    win16_pen pens[WIN16_PEN_COUNT];
    struct win16_palette *palettes[WIN16_PALETTE_COUNT];
    win16_font fonts[WIN16_FONT_COUNT];
    uint32_t display_palette[WIN16_PALETTE_ENTRIES];
    uint16_t display_palette_count;
    uint8_t system_palette_use; /* SetSystemPaletteUse minus one */
    struct win16_invalid_window *invalid_windows;
    struct win16_window_pixels *window_pixels;
    size_t window_pixel_count;
    uint16_t current_cursor, video_selector;
    int16_t cursor_count, pointer_x, pointer_y;
    struct {
        uint16_t module, resource;
    } module_cursors[32];
    uint64_t clock_start_ms, clock_elapsed_ms, clock_host_ms, clock_withheld_ms;
    uint32_t clock_fill_rest;
    uint32_t bios_clock_day;
    struct win16_wave *wave;
    uint8_t real_time; /* a waiting program waits for the host clock */
    uint32_t last_key_lparam;
    uint8_t key_state[256]; /* bit 7 down, bit 0 toggled */
    uint32_t click_time;
    uint16_t click_window;
    int16_t click_x, click_y;
    uint8_t click_button;
    uint8_t cmos_index;
    xxemul *child;
    enum win16_child_schedule child_schedule;
    uint16_t task_depth, show_command;
    uint16_t task_module, next_task_module;
    char *drive_roots[WIN16_DRIVE_COUNT];
    /* Mounted FAT disk images: a nonnull entry makes that letter image-backed. */
    struct xxemul_fat *drive_images[WIN16_DRIVE_COUNT];
    uint8_t drive_image_writable[WIN16_DRIVE_COUNT];
    char cwd[WIN16_DRIVE_COUNT][WIN16_PATH_SIZE];
    uint8_t current_drive;
    struct win16_search *searches;
    struct win16_dde *dde;
    uint32_t dta, search_generation;
    struct win16_resource_dialog *resource_dialog;
    struct win16_window_class *window_classes;
    struct win16_child_window *child_windows;
    struct win16_window_creation *window_creation;
    struct win16_window_call *window_calls;
    struct win16_hook *hooks;
    struct win16_hook_call *hook_calls;
    uint32_t next_hook;
    uint16_t next_window_class;
    uint16_t window_extra_size;
    uint16_t window_focus, window_active, window_capture;
    uint16_t flash_window;
    uint16_t clipboard_window, clipboard_owner;
    uint8_t clipboard_open;
    struct {
        uint16_t window, bitmap, width, height, hidden;
        int16_t x, y;
    } caret;
    struct {
        uint16_t sp, ss, ds, dc, bitmap;
    } gray_frames[8];
    unsigned gray_depth;
    uint8_t dialog_shift_down, accelerator_modifiers;
    uint8_t screen_saver_active;
    uint8_t window_extra[256];
    uint32_t window_style, window_extended_style, window_user_data;
    uint8_t selector_aliases[WIN16_GDT_SLOTS];
    uint8_t proc_thunks[WIN16_PROC_THUNK_COUNT];
    uint32_t *instance_prologues;
    size_t instance_prologue_count;
    struct win16_property *window_properties;
    struct win16_local_block *local_blocks;
    uint16_t heap_start, next_local_handle;
};

xxemul *xxemul_load_win16_ne(const uint8_t *image, size_t size, xxemul_status *status);
int win16_selfload_active(const xxemul_win16 *process);
int win16_selfload_step(xxemul_win16 *process, xxemul_status *status);
void win16_selfload_destroy(xxemul_win16 *process);
void win16_selfload_file_closed(xxemul_win16 *process, uint16_t file);
uint16_t win16_selfload_module(const xxemul_win16 *process);
uint32_t win16_selfload_entry(xxemul_win16 *process, uint16_t module, uint16_t ordinal);
int win16_selfload_import(xxemul_win16 *process, uint16_t module, uint16_t ordinal, const char *name, uint32_t *value);
uint32_t win16_selfload_patch_code(xxemul_win16 *process, uint16_t handle);
int win16_selfload_owns_segment(const xxemul_win16 *process, uint16_t handle);
uint16_t win16_selfload_register_global(xxemul_win16 *process, uint16_t selector, int movable);
uint16_t win16_selfload_global_handle(const xxemul_win16 *process, uint16_t selector);
uint16_t win16_selfload_global_selector(const xxemul_win16 *process, uint16_t handle);
void win16_selfload_set_owner(xxemul_win16 *process, uint16_t handle, uint16_t module);
uint32_t win16_selfload_allocate(xxemul_win16 *process, uint16_t flags, uint16_t size, uint16_t shift);
uint32_t win16_guest_segment_size(const xxemul_win16 *process, uint16_t selector);
void xxemul_win16_destroy(xxemul_win16 *process);
xxemul_status xxemul_win16_start(xxemul_win16 *process, const char *path, const char *workdir, int argc, const char *const *argv);
int xxemul_win16_quiet(const xxemul_win16 *process);
int xxemul_win16_try_step(xxemul_win16 *process, xxemul_status *status);
int xxemul_win16_cmos_io(xxemul_win16 *process, uint16_t port, int input, uint8_t *value);
const char *xxemul_win16_symbol(const xxemul_win16 *process, uint64_t address);
uint16_t xxemul_win16_exec_child(xxemul_win16 *process, const char *command, uint16_t show);
uint16_t win16_shell_execute(xxemul_win16 *process, const char *file, const char *parameters, const char *directory,
                            uint16_t show);
int xxemul_win16_step_child(xxemul_win16 *process, xxemul_status *status);
xxemul_win16 *xxemul_win16_focused_task(const xxemul *emulator);
uint16_t win16_resolve_path(const xxemul_win16 *process, const char *path, char *host, size_t capacity, int mode);
uint16_t win16_absolute_path(const xxemul_win16 *process, const char *path, char *absolute, size_t capacity);
uint16_t win16_absolute_path_from(const xxemul_win16 *process, const char *path, const char *directory,
                                 char *absolute, size_t capacity);
const char *win16_directory_entry_name(const xxemul_win16 *process, unsigned drive, const char *host_directory, const char *name);
uint16_t win16_find_first(xxemul_win16 *process, const char *path, uint16_t attrs, uint8_t record[43]);
uint16_t win16_find_next(xxemul_win16 *process, uint8_t record[43]);
uint16_t win16_find_visit(const xxemul_win16 *process, const char *path, uint16_t attrs,
                          uint16_t (*visit)(void *, const char *, uint8_t), void *context);
void win16_find_destroy(xxemul_win16 *process);
void win16_clear_window_properties(xxemul_win16 *process);
void win16_clear_window_state_for(xxemul_win16 *process, uint16_t handle);
void win16_attach_menu(xxemul_win16 *process, uint16_t window, uint16_t menu);
int win16_menu_height(const xxemul_win16 *process, uint16_t window);
int win16_menu_bar(const xxemul_win16 *process, uint16_t window, int x, int y, const int clip[4], uint32_t *pixels);
void win16_draw_popup(const xxemul_win16 *process, uint32_t *pixels);
int win16_menu_button(xxemul_win16 *process, uint16_t window, int x, int y, uint16_t message);
int win16_menu_key(xxemul_win16 *process, uint16_t key, int alt);
void win16_release_menus(xxemul_win16 *process, uint16_t window);
void win16_release_accelerators(xxemul_win16 *process, uint16_t module);
void win16_release_scrollbars(xxemul_win16 *process, uint16_t window);
int win16_window_has_system_menu(const xxemul_win16 *process, uint16_t handle);
xxemul_status win16_menu_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *result);
xxemul_status win16_accelerator_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                    uint32_t *result, int *callback);
xxemul_status win16_scroll_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *result);
void win16_unload_module_cursors(xxemul_win16 *process, uint16_t module);
void win16_unload_module_resources(xxemul_win16 *process, uint16_t module);
const win16_resources *win16_module_resources(const xxemul_win16 *process, uint16_t module);
xxemul_status win16_dde_api(xxemul_win16 *process, unsigned ordinal, const uint8_t *args, uint32_t *result);
void win16_dde_release(xxemul_win16 *process);
xxemul_status win16_file_version(const xxemul_win16 *process, const uint8_t *args, int size_only, uint32_t *result);
xxemul_status win16_query_version(const xxemul_win16 *process, const uint8_t *args, uint32_t *result);
xxemul_status win16_format_guest(const xxemul_win16 *process, uint32_t destination, uint32_t format, uint32_t arguments, uint32_t *value);
xxemul_status win16_read_profile_string(const xxemul_win16 *process, const uint8_t *args, uint32_t *value);
xxemul_status win16_read_profile_integer(const xxemul_win16 *process, const uint8_t *args, uint32_t *value);
xxemul_status win16_write_profile_string(const xxemul_win16 *process, const uint8_t *args, uint32_t *value);
size_t win16_profile_value(const xxemul_win16 *process, const char *name, const char *section,
                           const char *key, char *target, size_t capacity);
xxemul_status win16_set_profile_value(const xxemul_win16 *process, const char *name, const char *section,
                                      const char *key, const char *text, uint32_t *value);
int win16_publish_guest_file(const char *host, const void *contents, size_t size, int overwrite);
struct win16_progman_state {
    char active_group[WIN16_PATH_SIZE];
    uint16_t replace_x, replace_y;
    uint8_t replacing;
};
int win16_progman_execute(xxemul_win16 *process, struct win16_progman_state *state,
                         const char *command, size_t length);

uint16_t win16_selector(unsigned slot);
uint16_t win16_task_handle(const xxemul_win16 *process);
int win16_record_import_fixup(xxemul_win16 *process, unsigned slot, uint16_t source, uint8_t type,
                              uint16_t selector, uint16_t offset);
uint8_t *win16_huge_pointer(const xxemul_win16 *process, uint32_t address, size_t count, int writing);
xxemul_status win16_multimedia_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                   uint32_t *value, int *large);
uint32_t win16_tick_count(xxemul_win16 *process);
xx_io_device *win16_create_output(xxemul_win16 *process, uint32_t name);
uint16_t win16_global_allocate(xxemul_win16 *process, uint32_t size);
void win16_global_release(xxemul_win16 *process, uint16_t handle);
xxemul_status win16_wave_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value);
xxemul_status win16_wave_callback(xxemul_win16 *process, int *callback);
void win16_wave_update(xxemul_win16 *process);
void win16_wave_destroy(xxemul_win16 *process);
uint16_t win16_set_timer(xxemul_win16 *process, uint16_t window, uint16_t id,
                         uint16_t interval, uint32_t procedure);
int win16_kill_timer(xxemul_win16 *process, uint16_t window, uint16_t id);
void win16_discard_window_timers(xxemul_win16 *process, uint16_t window);
int win16_receive_timer(xxemul_win16 *process, const win16_message_filter *filter, int wait, int remove,
                        win16_message *message);
const xxemul_win16 *win16_first_task(const xxemul_win16 *task);
uint64_t win16_next_window_order(xxemul_win16 *process);

/* Preserve the root task's existing handles and keep concurrent tasks' HWNDs distinct. */
static inline uint16_t win16_task_window(const xxemul_win16 *process, uint16_t local_handle)
{
    return (uint16_t)(process->task_depth * WIN16_TASK_WINDOW_SPAN + local_handle);
}

int win16_dynamic_slot_available(const xxemul_win16 *process, unsigned slot);
uint8_t *win16_slot_memory(const xxemul_win16 *process, unsigned slot);
void win16_set_descriptor(xxemul_win16 *process, unsigned slot, uint32_t size, int code);
int win16_load_register(xxemul_win16 *process, unsigned reg, uint16_t selector);
int win16_guest_code(const xxemul_win16 *process, uint32_t address);
int win16_bind_import(xxemul_win16 *process, const char *module, const char *name, uint16_t ordinal, uint16_t *selector, uint16_t *offset);

static inline uint16_t win16_u16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | (uint16_t)bytes[1] << 8u);
}

static inline uint32_t win16_u32(const uint8_t *bytes)
{
    return (uint32_t)win16_u16(bytes) | (uint32_t)win16_u16(bytes + 2u) << 16u;
}

static inline void win16_put16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8u);
}

static inline void win16_put32(uint8_t *bytes, uint32_t value)
{
    win16_put16(bytes, (uint16_t)value);
    win16_put16(bytes + 2u, (uint16_t)(value >> 16u));
}
#endif
