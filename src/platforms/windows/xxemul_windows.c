/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
/* glibc declares realpath() only for X/Open, not plain POSIX. */
#define _XOPEN_SOURCE 700
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include "xxemul_windows.h"
#include "xxemul_internal.h"
#include "xxemul_windows_context.h"
#include "xxemul_windows_seh_crt.h"
#include "xxemul_windows_unwind64.h"
#include "xxemul_windows_unwind_arm.h"
#include "xxemul_windows_process_structures.h"
#include "xxemul_arm_auth.h"
#include <xxfclib/formats/executable/pe/xx_pe.h>
#include <xxfclib/formats/executable/pe/xx_pe_make.h>
#include <xxfclib/formats/image/bmp/xx_bmp_rle.h>
#if XXEMUL_ENABLE_DOTNET
#include "xxemul/xxemul_dotnet_bcl.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <fenv.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <wchar.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <io.h>
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#else
#include <unistd.h>
#include <dirent.h>
#include <utime.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif

#define WIN_RUNTIME_SIZE UINT64_C(0x200000)
#define WIN_ALLOCATION_GRANULARITY UINT64_C(0x10000)
#define WIN_OS_VERSION_MAJOR 10u
#define WIN_OS_VERSION_MINOR 0u
#define WIN_OS_VERSION_BUILD 19045u
#define WIN_MODULE_THUNK_RVA UINT64_C(0x8000)
#define WIN_THUNK_STRIDE UINT64_C(16)
#define WIN_MAX_APIS 2048u
#define WIN_MAX_MODULE_APIS 512u
#define WIN_MAX_THREADS 32u
/* Per-worker TEBs occupy the reserved gap after modeled DLLs, before CRT data. */
#define WIN_THREAD_TEB_OFFSET UINT64_C(0x1b0000)
#define WIN_THREAD_TEB_STRIDE UINT64_C(0x2000)
/* Main-thread stack reserve: match the 1 MB default of real Windows; 256 KB
 * is exhausted by deep protector sleds (eXPressor 1.5) before they reach OEP. */
#define WIN_MAIN_STACK_RESERVE UINT64_C(0x100000)
#if WIN_THREAD_TEB_OFFSET + WIN_MAX_THREADS * WIN_THREAD_TEB_STRIDE > 0x1f0000u
#error Worker TEB reservation overlaps the Windows CRT runtime data
#endif
#define WIN_MAX_MODULES 24u
#define WIN_STATIC_TLS_SLOTS (WIN_MAX_MODULES + 1u)
#define WIN_MAX_TLS_CALLBACKS 64u
#define WIN_MODULE_OFFSET UINT64_C(0x20000)
#define WIN_MODULE_STRIDE WIN_ALLOCATION_GRANULARITY
#if WIN_MODULE_OFFSET + (WIN_MAX_MODULES + 1u) * WIN_MODULE_STRIDE > WIN_THREAD_TEB_OFFSET
#error Windows module reservation overlaps worker TEBs
#endif
#define WIN_BOOTSTRAP_SEH_OFFSET UINT64_C(0x1f000)
#define WIN_MAX_HANDLES 256u
#define WIN_MAX_WAIT_HANDLES 64u
#define WIN_ALLOCATION_BLOCK_SIZE 256u
#define WIN_MAX_VECTORED_HANDLERS 64u
/* eXPressor 1.5/1.6 (and likely other SEH-sled protectors) legitimately nest
 * exception dispatches via per-trampoline handlers chained on the emulated
 * stack; 32 concurrent dispatches is reachable mid-unpack, so keep room for
 * deep but bounded nesting. */
#define WIN_MAX_SEH_DEPTH 256u
#define WIN_MAX_SEH_SEARCH 1024u
#define WIN_SEH_NESTED_OFFSET UINT64_C(0x8f10)
#define WIN_SEH_CALLBACK_PENDING ((xxemul_status)0x7fff0001)
#define WIN_VECTORED_HANDLE_OFFSET UINT64_C(0x8200)
#define WIN_SHELL_MALLOC_OFFSET UINT64_C(0x8500)
#define WIN_RPC_PROXY_VTABLE_OFFSET UINT64_C(0x8600)
#define WIN_RPC_PROXY_THUNK_OFFSET UINT64_C(0x8640)
#define WIN_RPC_PROXY_FACTORIES 32u
#define WIN_INITIAL_CRITICAL_SECTIONS 128u
#define WIN_MAX_TLS_SLOTS 128u
#define WIN_FLS_SLOTS 128u
#define WIN_FLS_FRAMES 8u
#define WIN_FLS_RETURN_OFFSET UINT64_C(0x8f00)
#define WIN_CBT_RETURN_OFFSET UINT64_C(0x8ee0)
#define WIN_VARIANT_REF_RETURN_OFFSET UINT64_C(0x8ef0)
#define WIN_VARIANT_REF_DEPTH 4u
#define WIN_LOCALE_ENUM_RETURN_OFFSET UINT64_C(0x8b80)
#define WIN_FDI_RETURN_OFFSET UINT64_C(0x8ec0)
#define WIN_FONT_ENUM_RETURN_OFFSET UINT64_C(0x8ed0)
#define WIN_FONT_ENUM_DEPTH 4u
#define WIN_SETUP_QUEUE_RETURN_OFFSET UINT64_C(0x8eb0)
#define WIN_LOCALE_ENUM_DEPTH 4u
#define WIN_IMAGE_LIST_READ_RETURN_OFFSET UINT64_C(0x8b90)
#define WIN_IMAGE_LIST_READ_DEPTH 2u
#define WIN_MAX_ONEXIT 256u
#define WIN_MAX_CRT_FDS 128u
#define WIN_ENV_MAX_BYTES 512u
#define WIN_ENV_MAX_ENTRIES 24u
#define WIN_MAX_IO (16u * 1024u * 1024u)
#define WIN_INVALID_HANDLE UINT64_MAX
#define WIN_CONSOLE_WIDTH 80
#define WIN_CONSOLE_HEIGHT 25
#define WIN_CRT_ARGV_OFFSET UINT64_C(0x1f2000)
#define WIN_CRT_ENVP_OFFSET UINT64_C(0x1f2800)
#define WIN_CRT_DATA_OFFSET UINT64_C(0x1f1000)
#define WIN_CRT_PCTYPE_OFFSET (WIN_CRT_DATA_OFFSET + UINT64_C(0x200))
#define WIN_CRT_CTYPE_TABLE_OFFSET (WIN_CRT_DATA_OFFSET + UINT64_C(0x218))
#define WIN_CRT_DATA_SYMBOL_COUNT 8u
#define WIN_CRT_LOCALE_OFFSET UINT64_C(0x1f3000)
#define WIN_CRT_STRINGS_OFFSET UINT64_C(0x1f4000)
#define WIN_BSEARCH_RETURN_OFFSET UINT64_C(0x9800)
#define WIN_QSORT_RETURN_OFFSET UINT64_C(0x8fe0)
#define WIN_PROCESS_RETURN_OFFSET UINT64_C(0x8fd0)
#define WIN_SEH_RETURN_OFFSET UINT64_C(0x8fc0)
#define WIN_THREAD_RETURN_OFFSET UINT64_C(0x8fa0)
#define WIN_DLL_RETURN_OFFSET UINT64_C(0x8f70)
#define WIN_LOADER_START_OFFSET UINT64_C(0x8f50)
#define WIN_THREAD_START_OFFSET UINT64_C(0x8f40)
#define WIN_NATIVE_RETURN_OFFSET UINT64_C(0x8f20)
#define WIN_DLL_DEPTH 8u
#define WIN_INITTERM_RETURN_OFFSET UINT64_C(0x8ff0)
#define WIN_MAX_INITTERM_DEPTH 8u
#define WIN_MAX_BSEARCH_DEPTH 8u
#define WIN_MAX_QSORT_DEPTH 8u
#define WIN_MAX_QSORT_ELEMENTS 65536u

#define WIN_REG_ROOTS 7u
#define WIN_REG_KEYS 128u
#define WIN_REG_VALUES 256u
#define WIN_REG_HANDLES 128u
#define WIN_REG_NAME 256u
#define WIN_REG_PATH 1024u
#define WIN_REG_DATA (1024u * 1024u)
#define WIN_REG_TOTAL (16u * 1024u * 1024u)
typedef struct win_reg_key {
    uint32_t parent;
    uint16_t name[WIN_REG_NAME];
    uint8_t volatile_key;
} win_reg_key;
typedef struct win_reg_handle {
    uint32_t id, key, access;
} win_reg_handle;
typedef struct win_reg_value {
    uint32_t key, type;
    uint16_t name[WIN_REG_NAME];
    uint8_t *data;
    size_t size;
} win_reg_value;

typedef struct win_registry {
    win_reg_key keys[WIN_REG_KEYS];
    win_reg_value values[WIN_REG_VALUES];
    size_t key_count, value_count, bytes;
} win_registry;

typedef struct win_registry_file win_registry_file;

typedef struct win_api {
    char module[48];
    char name[96];
    char qualified[145];
    uint64_t address;
    uint8_t argument_count;
    uint8_t caller_cleans;
    uint16_t export_ordinal;           /* zero retains the existing sorted named exports */
    uint16_t effective_export_ordinal; /* committed ordinal in the emitted EAT */
    uint8_t export_unnamed, unsupported;
} win_api;

typedef struct win_tls_image {
    uint64_t base, image_size, callbacks;
    uint8_t *template_data;
    size_t data_size, alignment;
    uint32_t index;
    uint8_t present;
} win_tls_image;

typedef struct win_module {
    char name[48];
    uint8_t *canonical_file;
    size_t canonical_file_size;
    uint64_t base;
    uint16_t api_indices[WIN_MAX_MODULE_APIS];
    uint16_t api_count;
    uint8_t building;
    uint64_t image_size, allocation, init_order, ldr_name, ldr_name_capacity;
    uint32_t generation, references, entry_rva, export_rva, export_size, resource_rva, resource_size, dependencies;
    uint8_t real, live, initialized, initializing, data_only, thread_callbacks_disabled, primary;
    win_tls_image tls;
    char file_path[2048];
} win_module;
typedef struct win_dll_frame {
    xxemul_x86_state caller;
    uint32_t owner_id, unload_mask, notify_mask, exit_code, current_generation;
    uint32_t notify_generations[WIN_MAX_MODULES];
    uint16_t root_slot, current_slot;
    unsigned callback_index;
    uint8_t reason, failed, unloading, startup, exiting;
    uint8_t mode, main_pending, notifying, phase, invoking_tls;
} win_dll_frame;

#define WIN_RESOURCE_RECORDS 256u
typedef struct win_resource_record {
    uint64_t module, address;
    uint32_t generation, entry, size;
    uint8_t used, loaded;
} win_resource_record;

typedef struct win_find_state {
    uint8_t *records;
    size_t count, capacity, index;
} win_find_state;
static void win_find_destroy(win_find_state *state);

#define WIN_TOOLHELP_PROCESSES 8u
typedef struct win_toolhelp_process {
    uint32_t id, parent, threads;
    uint8_t is64;
    char name[260];
} win_toolhelp_process;
typedef struct win_toolhelp_snapshot {
    win_toolhelp_process processes[WIN_TOOLHELP_PROCESSES];
    size_t count, cursor;
    uint32_t flags;
} win_toolhelp_snapshot;

#define WIN_FILE_ATTRIBUTE_SLOTS 128u
typedef struct win_file_attribute {
    char path[2048];
    uint64_t device, inode;
    uint32_t logical, write_bits;
    uint8_t used;
} win_file_attribute;

typedef struct win_handle {
    uint16_t child_slot;
    uint32_t object_id;
    uint64_t thread_start, thread_parameter, heap_address;
    uint32_t thread_exit;
    uint8_t thread_finished;
    uint16_t thread_slot;
    xx_io_device *io;
    win_find_state *find;
    win_toolhelp_snapshot *snapshot;
    uint8_t *module_file_data;
    uint32_t module_file_share;
    uint8_t *mapping_data;
    uint64_t mapping_size, view_address, view_allocation, view_size, view_offset, view_reference;
    uint32_t mapping_protect, view_access;
    char name[128];
    char file_path[2048];
    uint32_t semaphore_count;
    uint32_t semaphore_max;
    uint32_t mutex_owner;
    uint32_t mutex_recursion;
    uint32_t references;
    uint32_t flags;
    uint32_t file_access;
    uint32_t process_access;
    uint16_t root_slot;
    uint8_t kind;
    uint8_t manual_reset;
    uint8_t signaled;
    uint8_t mutex_abandoned;
    uint8_t closed;
    uint8_t in_use;
} win_handle;

enum {
    WIN_HANDLE_FILE = 1,
    WIN_HANDLE_EVENT = 2,
    WIN_HANDLE_SEMAPHORE = 3,
    WIN_HANDLE_ALIAS = 4,
    WIN_HANDLE_PROCESS = 5,
    WIN_HANDLE_THREAD = 6,
    WIN_HANDLE_HEAP = 7,
    WIN_HANDLE_MAPPING = 8,
    WIN_HANDLE_FIND = 9,
    WIN_HANDLE_SNAPSHOT = 10,
    WIN_HANDLE_TOKEN = 11,
    WIN_HANDLE_MUTEX = 12
};

typedef struct win_allocation {
    uint64_t address;
    uint64_t size;
    uint64_t capacity;
    uint64_t heap_owner;
    uint64_t global_data;
    uint64_t global_handle;
    uint8_t active;
    uint8_t virtual_memory;
    uint8_t global_locks;
} win_allocation;

typedef struct win_allocation_block {
    win_allocation records[WIN_ALLOCATION_BLOCK_SIZE];
} win_allocation_block;

typedef struct win_error_info {
    uint64_t address, strings[3];
    uint32_t references, help_context;
    uint8_t guid[16];
} win_error_info;

typedef struct win_rpc_proxy_factory {
    uint64_t address, list, module;
    uint32_t generation, references;
} win_rpc_proxy_factory;
typedef struct win_memory_page {
    uint64_t allocation;
    uint32_t protect, initial_protect, state, type;
} win_memory_page;

typedef struct win_vectored_handler {
    uint64_t callback;
    uint64_t handle;
    uint64_t order;
    uint8_t first;
    uint8_t active;
    uint8_t continuation;
} win_vectored_handler;

typedef struct win_function_callback {
    uint64_t identifier, base, end, callback, context;
    uint8_t active;
} win_function_callback;

typedef struct win_critical_section {
    uint64_t address;
    uint32_t recursion, owner_id;
    uint8_t active;
} win_critical_section;

typedef struct win_console_cell {
    uint8_t character;
    uint16_t attributes;
} win_console_cell;

typedef struct win_console_rect {
    int16_t left, top, right, bottom;
} win_console_rect;

typedef struct win_initterm_frame {
    uint64_t cursor;
    uint64_t end;
    uint64_t call_sp;
    uint64_t return_address;
    uint32_t is_e; /* _initterm_e: a nonzero callback result stops the walk and is returned */
} win_initterm_frame;

enum {
    WIN_QSORT_NEXT,
    WIN_QSORT_SIFT,
    WIN_QSORT_AFTER_LEFT,
    WIN_QSORT_AFTER_RIGHT,
    WIN_QSORT_CHECK
};

typedef struct win_qsort_frame {
    uint64_t base;
    uint64_t count;
    uint64_t size;
    uint64_t comparator;
    uint64_t call_sp;
    uint64_t return_address;
    uint64_t build_start;
    uint64_t heap_end;
    uint64_t root;
    uint64_t child;
    uint64_t candidate;
    uint8_t phase;
    uint8_t building;
} win_qsort_frame;

typedef struct win_bsearch_frame {
    uint64_t key, base, width;
    uint64_t first, middle, last;
    uint64_t comparator, caller_sp, callback_sp, return_ip;
} win_bsearch_frame;

enum {
    WIN_SEH_DISPATCH,
    WIN_SEH_UNWIND,
    WIN_SEH_FILTER_API,
    WIN_SEH_LOOKUP_API,
    WIN_SEH_CONSOLIDATE
};
enum {
    WIN_SEH_VEH,
    WIN_SEH_FRAMES,
    WIN_SEH_UNHANDLED,
    WIN_SEH_VCH,
    WIN_SEH_RESUME
};
enum {
    WIN_SEH_CALL_NONE,
    WIN_SEH_CALL_VEH,
    WIN_SEH_CALL_FRAME,
    WIN_SEH_CALL_UNHANDLED,
    WIN_SEH_CALL_VCH,
    WIN_SEH_CALL_SCOPE_FILTER,
    WIN_SEH_CALL_SCOPE_FINALLY,
    WIN_SEH_CALL_FUNCTION_TABLE,
    WIN_SEH_CALL_CONSOLIDATE,
    WIN_SEH_CALL_LONGJMP
};
typedef struct win_seh_frame {
    win_seh_crt_state crt, crt_target;
    xxemul_x86_state saved, walk, next_walk;
    xxemul_arm_state saved_arm, walk_arm, next_walk_arm;
    xxemul_mode saved_mode;
    uint8_t saved_context[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    uint64_t context, walk_context, record, pointers, call_sp, registration, next_registration;
    uint64_t original_registration, dispatcher, nested_frame, frame_base;
    uint64_t target_frame, target_ip, return_value, unwind_context;
    uint64_t longjmp_buffer;
    uint64_t image_base, function_entry, handler_data, establisher_frame, control_pc;
    uint64_t vectored_snapshot[WIN_MAX_VECTORED_HANDLERS];
    uint64_t scope_table, scope_index, scope_count, scope_target, scope_level, scope_resume_index;
    uint64_t lookup_callback, lookup_parameter, lookup_base, lookup_result, lookup_output;
    uint8_t lookup_ready, walk_pending;
    uint32_t code, flags, parameter_count;
    uint64_t exception_address, linked_record, information[15];
    unsigned searched, vectored_cursor, vectored_count;
    unsigned kind, phase, call_kind, scope_mode;
    uint8_t walk_started, at_target, preserve_registration, control_pc_unwound;
    xxemul_status original_status;
} win_seh_frame;

#define WIN_REGISTERED_MESSAGES 0x4000u
#define WIN_REGISTERED_MESSAGE_BUCKETS 1024u
typedef struct win_registered_message {
    uint16_t *name;
    uint32_t hash;
    uint16_t next; /* index + 1, zero ends a chain */
} win_registered_message;
typedef struct win_registered_message_registry {
    win_registered_message entries[WIN_REGISTERED_MESSAGES];
    uint16_t buckets[WIN_REGISTERED_MESSAGE_BUCKETS];
    uint32_t count;
} win_registered_message_registry;

/* Global atoms are separate from the user class/message tables. */
typedef struct win_global_atom {
    uint16_t *name;
    uint32_t references, hash;
    uint16_t next;
} win_global_atom;
typedef struct win_global_atoms {
    win_global_atom entries[0x4000];
    uint16_t buckets[1024], free_head;
    uint32_t count;
} win_global_atoms;
typedef struct win_window_property {
    uint64_t data;
    uint16_t atom;
    uint8_t active, owns_atom;
} win_window_property;
#define WIN_WINDOW_PROPERTIES 64u
#define WIN_GUI_OBJECTS 256u
#define WIN_GUI_DIALOGS 8u
#define WIN_GUI_CLASSES 64u
#define WIN_WINDOW_FRAMES 16u
#define WIN_WINDOW_MESSAGES 128u
#define WIN_WINDOW_RETURN_OFFSET UINT64_C(0x8f30)
#define WIN_WINDOW_WAIT_OFFSET UINT64_C(0x8fb0)
#define WIN_DIALOG_RETURN_OFFSET UINT64_C(0x8f90)
#define WIN_DIALOG_WAIT_OFFSET UINT64_C(0x8f80)
enum {
    WIN_GUI_DIALOG = 1,
    WIN_GUI_CONTROL = 2,
    WIN_GUI_FONT = 3,
    WIN_GUI_ICON = 4,
    WIN_GUI_WINDOW = 5,
    WIN_GUI_MENU = 6,
    WIN_GUI_DC = 7,
    WIN_GUI_BITMAP = 8,
    WIN_GUI_REGION = 9,
    WIN_GUI_BRUSH = 10,
    WIN_GUI_IMAGE_LIST = 11,
    WIN_GUI_NOTIFICATION_ICON = 12,
    WIN_GUI_PALETTE = 13,
    WIN_GUI_CURSOR = 14,
    WIN_GUI_DEFERRED_POSITION = 15,
    WIN_GUI_PEN = 16
};
#define WIN_REGION_MAX_RECTS 4096u
typedef struct win_region_rect {
    int32_t left, top, right, bottom;
} win_region_rect;
typedef struct win_menu_item {
    uint64_t id;
    uint32_t flags;
    uint16_t text[256];
} win_menu_item;
typedef struct win_listbox_item {
    uint64_t data;
    uint16_t text[256];
    uint8_t selected;
} win_listbox_item;
typedef struct win_tab_item {
    uint64_t data;
    uint32_t state;
    int32_t image;
    uint16_t text[256];
} win_tab_item;
typedef struct win_dib_section {
    uint8_t header[40];
    uint32_t colors[256];
    unsigned color_count;
} win_dib_section;
typedef struct win_gdi_clip_region {
    uint32_t references, count;
    win_region_rect rects[];
} win_gdi_clip_region;
typedef struct win_gdi_dc_state {
    uint64_t bitmap, font, brush, palette, realized_palette, colors[2];
    uint64_t pen;
    int32_t x, y;
    uint32_t background_mode;
    win_gdi_clip_region *clip_region;
} win_gdi_dc_state;
typedef struct win_deferred_window_batch win_deferred_window_batch;
typedef struct win_gui_object {
    uint64_t parent, font, brush, icon[2], resource;
    uint64_t pen;
    uint64_t palette, realized_palette;
    uint64_t generation, dialog_proc, dialog_result;
    uint64_t procedure, stock_procedure, instance, menu, extra, user_data, window_region, canvas;
    win_menu_item *menu_items;
    win_listbox_item *listbox_items;
    win_tab_item *tab_items;
    struct win_tree_view *tree_view;
    win_dib_section *dib_section;
    uint32_t *palette_entries;
    win_gdi_dc_state *dc_states;
    win_deferred_window_batch *deferred_window_batch;
    size_t dc_state_count, dc_state_capacity;
    uint64_t client_dc;
    win_region_rect paint_rect;
    win_gdi_clip_region *clip_region;
    win_window_property *properties;
    win_region_rect *region_rects;
    uint32_t region_count;
    uint32_t owner_id, ex_style, menu_count;
    uint32_t listbox_count, listbox_capacity;
    uint32_t combo_selection; /* Selected index plus one, or zero. */
    uint32_t tab_count, tab_capacity, tab_selection;
    uint32_t edit_limit;
    uint16_t rich_selection_start, rich_selection_end, edit_pending_surrogate;
    int32_t x, y, width, height;
    uint32_t id, style, resource_size, class_style;
    int32_t position, minimum, maximum, increment;
    uint16_t text[256], class_name[256], class_ordinal, dc_class_atom;
    uint8_t logfont[92], kind, active, wide, destroying, visible, dialog_ended;
    uint8_t host_managed, button_check_state, delegates_button, paint_pending, paint_erase;
    uint8_t persistent_dc;
} win_gui_object;
static void win_gdi_release_clip(win_gdi_clip_region *clip)
{
    if (clip && !--clip->references) free(clip);
}
static void win_gui_free_dc_states(win_gui_object *object)
{
    for (size_t i = 0u; i < object->dc_state_count; ++i)
        win_gdi_release_clip(object->dc_states[i].clip_region);
    free(object->dc_states);
    win_gdi_release_clip(object->clip_region);
}
typedef struct win_object_origin {
    int64_t x, y;
} win_object_origin;
typedef struct win_gui_class {
    uint64_t procedure, instance, icon, small_icon, cursor, brush, strings, menu_atom;
    uint64_t client_dc;
    uint32_t style, class_extra, window_extra;
    uint16_t name[256], atom;
    uint8_t active, wide, menu_named;
} win_gui_class;
typedef struct win_window_frame {
    xxemul_x86_state caller;
    uint64_t handle, procedure, data, call_sp, message, wparam, lparam, sequence, result;
    uint32_t owner_id, sender_id;
    uint64_t object_generation;
    uint64_t deferred_position;
    uint64_t enumeration_generation;
    size_t enumeration_next;
    uint64_t radio_generation;
    size_t radio_next;
    int32_t radio_first, radio_last, radio_selected;
    uint8_t cbt_state, cbt_wide, create_initial[80];
    uint8_t active, operation, phase, failed, fixed_result, waiting_receiver;
} win_window_frame;
typedef struct win_window_message {
    uint64_t handle, wparam, lparam, generation;
    uint32_t message, owner_id, time;
    uint8_t paint_update;
} win_window_message;
typedef struct win_window_wait {
    xxemul_x86_state caller;
    uint64_t arguments[4], event, generation, observed;
    uint32_t quit_code;
    uint8_t active, quit_pending, wait_only;
} win_window_wait;
#define WIN_WINDOW_TIMERS 64u
typedef struct win_window_timer {
    uint64_t window, generation, id, deadline;
    uint32_t owner, period;
} win_window_timer;
#define WIN_SETUP_INF_FILES 16u
typedef struct win_setup_inf win_setup_inf;
typedef struct win_setup_file_queue win_setup_file_queue;
typedef struct win_setup_queue_frame win_setup_queue_frame;
#define WIN_SETUP_QUEUE_HANDLES 16u
typedef struct win_resource_update win_resource_update;
#define WIN_RESOURCE_UPDATE_HANDLES 8u
typedef struct win_message_box {
    uint64_t handle, generation, sequence, body, buttons[4], close_button;
    uint32_t flags, result;
    int32_t pointer_x, pointer_y;
    uint8_t count, focus, pressed;
} win_message_box;
typedef struct win_dialog_plan win_dialog_plan;
typedef struct win_dialog_frame {
    xxemul_x86_state caller;
    uint64_t handle, procedure, parameter, event, result, sequence;
    uint64_t data, current_handle, current_generation, call_sp;
    uint64_t root_generation, filter_data, message_handle, message_generation, message_wparam, message_lparam, teardown_sequence;
    uint32_t teardown_slot;
    uint32_t message_id;
    win_dialog_plan *plan;
    uint32_t owner_id, mxcsr;
    uint16_t control;
    uint8_t active, ended, phase, wide, create_phase, modeless, invoking, font_sent, established, teardown, dlgproc_installed;
    uint8_t create_initial[80];
} win_dialog_frame;

#include "xxemul_windows_cbt_types.inc"

typedef struct win_fls_slot {
    uint64_t callback, generation;
    uint8_t allocated, retiring;
} win_fls_slot;
enum {
    WIN_FLS_FREE = 1,
    WIN_FLS_THREAD_EXIT,
    WIN_FLS_PROCESS_EXIT
};
typedef struct win_fls_frame {
    xxemul_x86_state caller;
    uint64_t generations[WIN_FLS_SLOTS], values[WIN_MAX_THREADS];
    uint64_t callback, generation, call_sp;
    uint32_t owner_id, exit_code, mxcsr;
    uint16_t control, slot, cursor;
    uint8_t active, previous, kind, invoking;
} win_fls_frame;

typedef struct win_variant_reference_frame {
    xxemul_x86_state caller;
    uint64_t return_address, call_sp, destination, source, retain, retain_method;
    uint16_t control;
    uint32_t mxcsr;
    uint8_t bytes[24];
    uint8_t releasing;
} win_variant_reference_frame;

typedef struct win_locale_enum_frame {
    xxemul_x86_state caller;
    uint64_t return_ip, call_sp;
    uint16_t control;
    uint32_t mxcsr;
} win_locale_enum_frame;

typedef win_locale_enum_frame win_font_enum_frame;

typedef struct win_image_list_read_frame {
    xxemul_x86_state caller;
    uint64_t return_ip, call_sp, stream, method, color, mask;
    win_dib_section dib;
    uint32_t length, mxcsr, background;
    uint16_t control, width, height, count, flags;
    uint8_t phase, reading_mask;
} win_image_list_read_frame;

#include "xxemul_windows_apartment_types.inc"

typedef struct win_thread_context {
    xxemul_x86_state cpu;
    xxemul_arm_state arm_cpu;
    xxemul_mode cpu_mode;
    uint64_t arm_thread_pointer;
    uint8_t arm_thread_pointer_valid;
    uint64_t arm_break_value[8], arm_watch_value[2];
    uint32_t arm_break_control[8], arm_watch_control[2];
    uint8_t x87_raw[8][10];
    uint16_t x87_tags;
    double x87_stack[8];
    uint64_t x87_int_val[8], tls_values[WIN_MAX_TLS_SLOTS];
    uint64_t fls_values[WIN_FLS_SLOTS];
    uint8_t fls_top, fls_cleanup_done;
    uint8_t x87_is_int[8], x87_depth, x87_top;
    uint16_t x87_control, x87_status, handle_slot;
    uint64_t x86_debug[6];
    uint32_t x86_mxcsr;
    uint32_t last_error, id, suspended, exit_code;
    uint32_t com_references;
    uint8_t com_apartment; /* 0 uninitialized, 1 MTA, 2 STA */
    uint64_t error_info;
    uint16_t apartment_frame;
    uint64_t actctx_handles[32], actctx_cookies[32];
    size_t actctx_depth;
    uint64_t stack_base, stack_limit, seh_head, tls_array, stack_allocation, tls_allocation, start_address, teb_base;
    uint64_t static_tls_allocations[WIN_STATIC_TLS_SLOTS];
    win_seh_frame seh_frames[WIN_MAX_SEH_DEPTH];
    size_t seh_depth;
    win_qsort_frame qsort_frames[WIN_MAX_QSORT_DEPTH];
    size_t qsort_depth;
    win_bsearch_frame bsearch_frames[WIN_MAX_BSEARCH_DEPTH];
    size_t bsearch_depth;
    win_initterm_frame initterm_frames[WIN_MAX_INITTERM_DEPTH];
    size_t initterm_depth;
    win_variant_reference_frame variant_references[WIN_VARIANT_REF_DEPTH];
    size_t variant_reference_depth;
    win_locale_enum_frame locale_enums[WIN_LOCALE_ENUM_DEPTH];
    size_t locale_enum_depth;
    win_font_enum_frame font_enums[WIN_FONT_ENUM_DEPTH];
    size_t font_enum_depth;
    win_image_list_read_frame image_list_reads[WIN_IMAGE_LIST_READ_DEPTH];
    size_t image_list_read_depth;
    uint64_t deadline, wait_handles[WIN_MAX_WAIT_HANDLES];
    size_t wait_count;
    uint32_t wait_message_mask;
    uint8_t active, blocked, wait_all, wait_messages, native_wait, handle_bound, notify_started, detaching;
    uint8_t crt_autoclose_handle;
    uint64_t cursor;
} win_thread_context;

#define WIN_MAX_CHILDREN 8u
#define WIN_CHILD_WAIT_OFFSET UINT64_C(0x8f60)
/* Keep the dedicated FLS callback return distinct from every runtime trap.
   These sixteen-byte slots occupy the otherwise unused 0x8f00..0x8fff gap. */
#if WIN_FLS_RETURN_OFFSET < 0x8f00u || WIN_FLS_RETURN_OFFSET >= 0x9000u || (WIN_FLS_RETURN_OFFSET & (WIN_THUNK_STRIDE - 1u)) != 0u ||                           \
    WIN_FLS_RETURN_OFFSET == WIN_SEH_NESTED_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_NATIVE_RETURN_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_WINDOW_RETURN_OFFSET || \
    WIN_FLS_RETURN_OFFSET == WIN_THREAD_START_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_LOADER_START_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_CHILD_WAIT_OFFSET ||   \
    WIN_FLS_RETURN_OFFSET == WIN_DLL_RETURN_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_DIALOG_WAIT_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_DIALOG_RETURN_OFFSET ||   \
    WIN_FLS_RETURN_OFFSET == WIN_THREAD_RETURN_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_WINDOW_WAIT_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_SEH_RETURN_OFFSET ||   \
    WIN_FLS_RETURN_OFFSET == WIN_PROCESS_RETURN_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_QSORT_RETURN_OFFSET || WIN_FLS_RETURN_OFFSET == WIN_INITTERM_RETURN_OFFSET
#error Windows FLS callback return overlaps another runtime trap
#endif
_Static_assert(WIN_CBT_RETURN_OFFSET == 0x8ee0u && (WIN_CBT_RETURN_OFFSET & 15u) == 0u && WIN_CBT_RETURN_OFFSET < 0x8f00u && WIN_CBT_RETURN_OFFSET >= 0x85a0u,
               "CBT callback return must have a private runtime slot");
_Static_assert(WIN_VARIANT_REF_RETURN_OFFSET == WIN_CBT_RETURN_OFFSET + WIN_THUNK_STRIDE &&
                   WIN_VARIANT_REF_RETURN_OFFSET + WIN_THUNK_STRIDE == WIN_FLS_RETURN_OFFSET,
               "VARIANT reference callback return must have a private runtime slot");
typedef struct win_process_tree {
    uint32_t next_id, processes;
    uint64_t memory;
    xxemul_windows *root;
} win_process_tree;
typedef struct win_child_process {
    xxemul *emulator;
    uint32_t process_id, thread_id, exit_code, suspended;
    uint64_t steps;
    xxemul_status failure;
    uint8_t active, finished, input_waiting;
} win_child_process;

typedef struct win_actctx_state win_actctx_state;
typedef struct win_shell_link win_shell_link;
typedef struct win_com_proxy_id {
    uint8_t iid[16];
    uint8_t clsid[16];
} win_com_proxy_id;

typedef struct win_com_class {
    uint8_t clsid[16];
    uint32_t cookie;
    uint64_t factory;
} win_com_class;

#if defined(_WIN32)
typedef struct win_storage_memory {
    uint64_t handle;
    uint64_t marshal_token;
    unsigned references;
    int owns;
} win_storage_memory;

typedef struct win_storage_object {
    void *native;
    WCHAR *guest_name;
    win_storage_memory *memory;
    uint64_t address;
    uint64_t position;
    uint32_t references;
    int stream;
} win_storage_object;
#endif

struct xxemul_windows {
    xxemul *emulator;
    struct win_fdi_state *fdi;
    /* Borrowed reverse-symbol result; no address/result cache is retained. */
    char native_symbol[145];
    uint64_t image_base;
    uint64_t image_size;
    uint32_t image_entry_rva;
    uint8_t image_is_managed;
    uint16_t image_subsystem, image_subsystem_major, image_subsystem_minor;
    uint8_t image_is_dll;
    uint64_t runtime_base;
    uint64_t heap_cursor;
    uint64_t heap_limit;
    uint64_t command_line_a;
    uint64_t command_line_w;
    uint64_t environment_a;
    char environment_data[WIN_ENV_MAX_BYTES];
    size_t environment_size;
    uint64_t iob_address;
    uint64_t argv_address;
    uint64_t envp_address;
    uint32_t argc;
    uint32_t app_type;
    uint8_t managed_invoked;
    uint8_t native_call_active;
    xxemul_status native_call_failure;
    uint64_t matherr_handler;
    uint32_t last_error;
    uint32_t exit_code;
    uint32_t process_id, parent_process_id;
    uint32_t startup_flags;
    uint16_t startup_show;
    win_process_tree *process_tree;
    win_child_process children[WIN_MAX_CHILDREN];
    uint32_t child_tick;
    uint8_t tree_owner, process_depth, process_terminated, child_waiting;
    uint8_t process_handles_closed;
    uint32_t virtual_tick;
    uint32_t random_state;
    int32_t thread_priority;
    uint64_t process_affinity;
    uint64_t unhandled_filter;
    uint64_t process_return; /* kernel32-internal primary return address (0 = legacy runtime thunk) */
    uint64_t thread_return; /* kernel32-internal worker return address (0 = runtime thunk) */
    uint64_t tick_clock; /* emulated-instruction clock feeding GetTickCount/timeGetTime */
    uint32_t *multimedia_period_requests;
    uint64_t tls_values[WIN_MAX_TLS_SLOTS];
    uint32_t tls_count;
    uint8_t tls_allocated[WIN_MAX_TLS_SLOTS], structures_ready, process_initialized, loader_lock_held;
    uint64_t heap_descriptors[64];
    uint64_t onexit_callbacks[WIN_MAX_ONEXIT];
    size_t onexit_count;
    uint64_t crt_fd_handles[WIN_MAX_CRT_FDS];
    uint8_t crt_fd_eof[WIN_MAX_CRT_FDS];
    uint8_t crt_locale_mask;
    uint16_t console_cursor_x;
    uint16_t console_cursor_y;
    uint16_t console_attributes;
    uint32_t console_input_mode;
    uint32_t console_output_mode;
    uint8_t console_cursor_size;
    uint8_t console_cursor_visible;
    win_console_cell console_cells[WIN_CONSOLE_WIDTH * WIN_CONSOLE_HEIGHT];
    win_registry registry;
    win_registry_file *registry_file;
    int registry_shared;
    win_reg_handle registry_handles[WIN_REG_HANDLES];
    uint32_t registry_next_handle, temp_counter;
    char program_path[1024], guest_program_path[1024];
    char working_directory[1024];
    char guest_directory[1024];
    win_api apis[WIN_MAX_APIS];
    size_t api_count;
    char data_qualified[WIN_CRT_DATA_SYMBOL_COUNT][145];
    win_module modules[WIN_MAX_MODULES];
    size_t module_count;
    uint8_t loader_ready;
    win_handle handles[WIN_MAX_HANDLES];
    win_file_attribute file_attributes[WIN_FILE_ATTRIBUTE_SLOTS];
    win_allocation_block **allocation_blocks;
    size_t allocation_block_capacity;
    win_error_info *error_infos;
    size_t error_info_count, error_info_capacity;
    win_memory_page *memory_pages;
    size_t memory_page_count;
    uint8_t memory_dep;
    size_t allocation_count;
    win_vectored_handler vectored_handlers[WIN_MAX_VECTORED_HANDLERS];
    size_t vectored_handler_count;
    uint64_t vectored_sequence;
    xxemul_windows_unwind64_registry function_tables;
    xxemul_windows_unwind_arm_registry arm_function_tables;
    win_function_callback function_callbacks[64];
    win_critical_section *critical_sections;
    size_t critical_section_count;
    size_t critical_section_capacity;
    win_com_proxy_id *com_proxy_ids;
    win_apartment_state *apartment;
#if defined(_WIN32)
    struct win_typelib_state *type_libraries;
#endif
    size_t com_proxy_count, com_proxy_capacity;
    win_com_class *com_classes;
    size_t com_class_count, com_class_capacity;
    uint32_t com_class_cookie;
    win_shell_link *shell_links;
#if defined(_WIN32)
    win_storage_object *storage_objects;
    size_t storage_count, storage_capacity;
#endif
    win_rpc_proxy_factory rpc_proxy_factories[WIN_RPC_PROXY_FACTORIES];
    win_initterm_frame initterm_frames[WIN_MAX_INITTERM_DEPTH];
    size_t initterm_depth;
    win_qsort_frame qsort_frames[WIN_MAX_QSORT_DEPTH];
    size_t qsort_depth;
    win_seh_frame seh_frames[WIN_MAX_SEH_DEPTH];
    size_t seh_depth;
    int tls_started;
    uint64_t loader_entry;
    uint8_t startup_pending;
    uint8_t main_dll_slot, main_dll_complete;
    win_tls_image main_tls;
    win_thread_context threads[WIN_MAX_THREADS];
    unsigned thread_current;
    uint32_t next_thread_id;
    uint64_t scheduler_tick;
    win_registered_message_registry *registered_messages;
    win_global_atoms *global_atoms;
    win_gui_object gui_objects[WIN_GUI_OBJECTS];
    uint64_t gui_generation;
    uint64_t gui_uuid_namespace;
    uint64_t gui_input_focus, gui_input_focus_generation;
    uint64_t gui_pressed_control, gui_pressed_generation;
    uint64_t device_window, device_generation;
    uint64_t desktop_bitmap;
    uint32_t *device_pixels;
    size_t device_pixel_capacity;
    int32_t device_x, device_y;
    uint16_t device_modifiers;
    uint8_t device_enabled, device_buttons, device_keys[256];
    win_hook_state hooks;
    win_gui_class gui_classes[WIN_GUI_CLASSES];
    uint32_t gui_class_sequence;
    win_window_frame window_frames[WIN_WINDOW_FRAMES];
    win_window_wait window_waits[WIN_MAX_THREADS];
    win_window_timer window_timers[WIN_WINDOW_TIMERS];
    win_setup_inf *setup_inf[WIN_SETUP_INF_FILES];
    uint32_t setup_inf_sequence;
    win_setup_file_queue *setup_queues[WIN_SETUP_QUEUE_HANDLES];
    win_setup_queue_frame *setup_queue_frames[WIN_MAX_THREADS];
    uint32_t setup_callback_contexts[WIN_SETUP_QUEUE_HANDLES];
    uint32_t setup_queue_sequence, setup_callback_sequence;
    win_resource_update *resource_updates[WIN_RESOURCE_UPDATE_HANDLES];
    uint32_t resource_update_sequence;
    win_message_box message_boxes[WIN_MAX_THREADS];
    win_window_message window_messages[WIN_WINDOW_MESSAGES];
    size_t window_message_count;
    uint64_t window_sequence;
    unsigned window_pending;
    uint8_t window_wait_pending;
    win_dialog_frame dialogs[WIN_GUI_DIALOGS];
    uint64_t dialog_sequence;
    unsigned dialog_pending;
    uint32_t gui_common_controls;
    uint32_t tree_item_sequence;
    win_resource_record resource_records[WIN_RESOURCE_RECORDS];
    uint32_t resource_rva;
    uint32_t resource_size;
    win_dll_frame dll_frames[WIN_DLL_DEPTH];
    size_t dll_depth, dll_pending;
    uint8_t dll_pending_unload, dll_exiting;
    uint64_t dll_sequence;
    uint32_t dll_generation;
    win_fls_slot fls_slots[WIN_FLS_SLOTS];
    win_fls_frame fls_frames[WIN_FLS_FRAMES];
    uint8_t fls_pending, fls_process_exiting;
    win_actctx_state *actctx;
    win_actctx_state *actctx_created[16];
    uint64_t actctx_next_cookie;
};

static void win_actctx_abandon_thread(xxemul_windows *p, uint32_t owner);
static void win_error_info_abandon(xxemul_windows *process, win_thread_context *thread);
static void win_apartment_destroy(xxemul_windows *process);
static void win_shell_links_destroy(xxemul_windows *process);
static void win_resource_updates_destroy(xxemul_windows *process);
static void win_apartment_abandon_thread(xxemul_windows *process, uint32_t owner);
static void win_runtime_abandon_process(xxemul_windows *p)
{
    unsigned i;
    if (p->apartment) p->apartment->closing = 1u;
    for (i = 0; i < WIN_MAX_THREADS; i++)
        if (p->threads[i].id) {
            win_actctx_abandon_thread(p, p->threads[i].id);
            win_cbt_abandon_thread(p, p->threads[i].id);
            win_error_info_abandon(p, &p->threads[i]);
            win_apartment_abandon_thread(p, p->threads[i].id);
        }
}
static void win_children_destroy(xxemul_windows *process);
static xxemul_status win_children_pump(xxemul_windows *process, unsigned quantum);
static int win_children_runnable(const xxemul_windows *process);
static int win_children_need_input(const xxemul_windows *process);
static win_child_process *win_child_at(xxemul_windows *process, const win_handle *handle);
static int win_set_guest_directory(xxemul_windows *process, const char *guest);
static xxemul_status win_thread_yield(xxemul_windows *process, xxemul_step_info *info);
static void win_thread_restore(xxemul_windows *process, const win_thread_context *thread);
static xxemul_status win_thread_finish_raw(xxemul_windows *process, uint32_t code, xxemul_step_info *info);
static xxemul_status win_thread_finish(xxemul_windows *process, uint32_t code, xxemul_step_info *info);
static xxemul_status win_dll_exit(xxemul_windows *process, uint32_t code, xxemul_step_info *info);
static void win_thread_end(xxemul_windows *process, size_t slot, uint32_t code);
static int win_dll_last_thread(xxemul_windows *process);
static xxemul_status win_critical_initialize(xxemul_windows *process, uint64_t address);

static uint8_t win_word_size(const xxemul *emulator)
{
    return emulator->mode == XXEMUL_MODE_X86_64 || emulator->mode == XXEMUL_MODE_ARM_A64 ? 8u : 4u;
}

static uint16_t win_le16(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static uint32_t win_le32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static uint64_t win_le64(const uint8_t *data)
{
    return (uint64_t)win_le32(data) | ((uint64_t)win_le32(data + 4) << 32);
}

static void win_put32(uint8_t *data, uint32_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8u);
    data[2] = (uint8_t)(value >> 16u);
    data[3] = (uint8_t)(value >> 24u);
}

static void win_put16(uint8_t *data, uint16_t value)
{
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8u);
}

static void win_put64(uint8_t *data, uint64_t value)
{
    win_put32(data, (uint32_t)value);
    win_put32(data + 4u, (uint32_t)(value >> 32u));
}

#include "xxemul_windows_calendar.inc"

static int win_copy(char *target, size_t capacity, const char *source)
{
    size_t length;
    if (source == NULL) return 0;
    length = strlen(source);
    if (length >= capacity) return 0;
    memcpy(target, source, length + 1);
    return 1;
}

static int win_equal(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (tolower((unsigned char)*left) != tolower((unsigned char)*right)) return 0;
        ++left;
        ++right;
    }
    return *left == *right;
}

static int win_suffix(const char *text, const char *suffix)
{
    size_t a = strlen(text), b = strlen(suffix);
    return a >= b && win_equal(text + a - b, suffix);
}

static int win_prefix(const char *text, const char *prefix)
{
    while (*prefix != '\0') {
        if (*text == '\0' || tolower((unsigned char)*text) != tolower((unsigned char)*prefix)) return 0;
        ++text;
        ++prefix;
    }
    return 1;
}

static uint64_t win_current_teb(const xxemul_windows *process)
{
    uint64_t base = process->threads[process->thread_current].teb_base;
    return base ? base : process->runtime_base;
}

static void win_guest_memory_fault(xxemul_windows *process, uint64_t address, size_t count, unsigned access)
{
    xxemul *e = process->emulator;
    uint64_t base = e->region_address;
    if (e->fault_address_valid && e->fault_access == access) {
        e->windows_exception_code = 0xc0000005u;
        return; /* preserve the core validator's first denied byte */
    }
    if (address >= base && address - base < e->region_size && count > e->region_size - (size_t)(address - base)) address = base + e->region_size;
    e->fault_address = address;
    e->fault_access = access;
    e->fault_address_valid = 1u;
    e->windows_exception_code = 0xc0000005u;
}

static int win_write(xxemul_windows *process, uint64_t address, const void *bytes, size_t count)
{
    if (xxemul_write_memory(process->emulator, address, bytes, count) == XXEMUL_STATUS_OK) return 1;
    win_guest_memory_fault(process, address, count, 1u);
    return 0;
}

static int win_read(xxemul_windows *process, uint64_t address, void *bytes, size_t count)
{
    if (xxemul_read_memory(process->emulator, address, bytes, count) == XXEMUL_STATUS_OK) return 1;
    win_guest_memory_fault(process, address, count, 0u);
    return 0;
}

static int win_store(xxemul_windows *process, uint64_t address, uint8_t size, uint64_t value)
{
    if (xxemul_store_integer(process->emulator, address, size, value) == XXEMUL_STATUS_OK) return 1;
    win_guest_memory_fault(process, address, size, 1u);
    return 0;
}

static int win_load(xxemul_windows *process, uint64_t address, uint8_t size, uint64_t *value)
{
    if (xxemul_load_integer(process->emulator, address, size, value) == XXEMUL_STATUS_OK) return 1;
    win_guest_memory_fault(process, address, size, 0u);
    return 0;
}

static int win_guest_string(xxemul_windows *process, uint64_t address, char *buffer, size_t capacity, int wide)
{
    size_t i;
    for (i = 0; i + 1 < capacity; ++i) {
        uint64_t ch;
        if (!win_load(process, address + i * (wide ? 2u : 1u), (uint8_t)(wide ? 2u : 1u), &ch)) return 0;
        if (ch == 0) {
            buffer[i] = '\0';
            return 1;
        }
        if (ch > 0x7f) return 0;
        buffer[i] = (char)ch;
    }
    return 0;
}

static int win_console_read_rect(xxemul_windows *process, uint64_t address, win_console_rect *rect)
{
    uint8_t bytes[8];
    if (!win_read(process, address, bytes, sizeof(bytes))) return 0;
    rect->left = (int16_t)win_le16(bytes);
    rect->top = (int16_t)win_le16(bytes + 2u);
    rect->right = (int16_t)win_le16(bytes + 4u);
    rect->bottom = (int16_t)win_le16(bytes + 6u);
    return 1;
}

static int win_console_write_rect(xxemul_windows *process, uint64_t address, const win_console_rect *rect)
{
    uint8_t bytes[8];
    win_put16(bytes, (uint16_t)rect->left);
    win_put16(bytes + 2u, (uint16_t)rect->top);
    win_put16(bytes + 4u, (uint16_t)rect->right);
    win_put16(bytes + 6u, (uint16_t)rect->bottom);
    return win_write(process, address, bytes, sizeof(bytes));
}

static int win_console_in_bounds(int x, int y)
{
    return x >= 0 && x < WIN_CONSOLE_WIDTH && y >= 0 && y < WIN_CONSOLE_HEIGHT;
}

static size_t win_console_index(int x, int y)
{
    return (size_t)y * WIN_CONSOLE_WIDTH + (size_t)x;
}

static int win_write_wide(xxemul_windows *process, uint64_t address, const char *text, size_t capacity)
{
    size_t i, count = strlen(text);
    if (count + 1 > capacity) return 0;
    for (i = 0; i <= count; ++i) {
        if (!win_store(process, address + i * 2u, 2u, (unsigned char)text[i])) return 0;
    }
    return 1;
}

static const char *win_environment_separator(const char *text)
{
    /* Win32 permits a leading '=' in process-local names such as =C:. */
    return strchr(text + (text[0] == '='), '=');
}

static int win_environment_match(const char *entry, const char *name)
{
    const char *separator = win_environment_separator(entry);
    size_t i, length;
    if (separator == NULL) return 0;
    length = (size_t)(separator - entry);
    if (length != strlen(name)) return 0;
    for (i = 0u; i < length; ++i) {
        if (tolower((unsigned char)entry[i]) != tolower((unsigned char)name[i])) return 0;
    }
    return 1;
}

static uint16_t win_reg_ansi(uint8_t c);
static xxemul_status win_process_sync_parameters(xxemul_windows *process);

static int win_sync_environment(xxemul_windows *process)
{
    uint8_t word_size = win_word_size(process->emulator);
    size_t offset = 0u, index = 0u, i;
    if (!win_write(process, process->environment_a, process->environment_data, process->environment_size)) return 0;
    for (i = 0u; i < process->environment_size; ++i) {
        if (!win_store(process, process->runtime_base + 0x7c00u + i * 2u, 2u, win_reg_ansi((uint8_t)process->environment_data[i]))) return 0;
    }
    while (offset + 1u < process->environment_size && process->environment_data[offset] != '\0') {
        if (index >= WIN_ENV_MAX_ENTRIES || !win_store(process, process->envp_address + index * word_size, word_size, process->environment_a + offset)) return 0;
        ++index;
        offset += strlen(process->environment_data + offset) + 1u;
    }
    return win_store(process, process->envp_address + index * word_size, word_size, 0u) && win_process_sync_parameters(process) == XXEMUL_STATUS_OK;
}

static int win_append_quoted(char *buffer, size_t capacity, size_t *length, const char *arg)
{
    size_t i;
    int quoted = strchr(arg, ' ') != NULL || strchr(arg, '\t') != NULL;
    if (*length + 3 >= capacity) return 0;
    if (*length != 0) buffer[(*length)++] = ' ';
    if (quoted) buffer[(*length)++] = '"';
    for (i = 0; arg[i] != '\0'; ++i) {
        if (*length + 3 >= capacity) return 0;
        if (arg[i] == '"') buffer[(*length)++] = '\\';
        buffer[(*length)++] = arg[i];
    }
    if (quoted) buffer[(*length)++] = '"';
    buffer[*length] = '\0';
    return 1;
}

static win_allocation *win_allocation_at(const xxemul_windows *process, size_t index)
{
    return &process->allocation_blocks[index / WIN_ALLOCATION_BLOCK_SIZE]->records[index % WIN_ALLOCATION_BLOCK_SIZE];
}

/* The block pointer list may move. Allocation records remain stable across
 * nested allocations such as HeapReAlloc and HGLOBAL stream growth. */
static win_allocation *win_allocation_append(xxemul_windows *process)
{
    const size_t index = process->allocation_count;
    const size_t block_index = index / WIN_ALLOCATION_BLOCK_SIZE;
    if (index == SIZE_MAX) return NULL;
    if (index % WIN_ALLOCATION_BLOCK_SIZE == 0u) {
        if (block_index == process->allocation_block_capacity) {
            size_t capacity = process->allocation_block_capacity;
            if (capacity > SIZE_MAX / 2u / sizeof(*process->allocation_blocks)) return NULL;
            capacity = capacity ? capacity * 2u : 4u;
            win_allocation_block **blocks = realloc(process->allocation_blocks, capacity * sizeof(*blocks));
            if (!blocks) return NULL;
            process->allocation_blocks = blocks;
            process->allocation_block_capacity = capacity;
        }
        win_allocation_block *block = calloc(1u, sizeof(*block));
        if (!block) return NULL;
        process->allocation_blocks[block_index] = block;
    }
    ++process->allocation_count;
    return win_allocation_at(process, index);
}

static void win_heap_coalesce(xxemul_windows *process)
{
    /* Merge runs of adjacent inactive heap blocks into their lowest
     * neighbor. Growing-buffer realloc loops otherwise defeat the best-fit
     * reuse below: every dead block is slightly smaller than the next
     * request, so the cursor bumps forever (observed: unnamed Scrambler
     * 2.1.1 Delphi chunk loop, ~4700 HeapReAllocs, tens of MB for a 400 KB
     * payload). Absorbed records are neutralized (address/capacity zero),
     * never removed: callers may hold win_allocation pointers into the
     * record array across win_heap_alloc calls. */
    size_t i, j;
    for (i = 0u; i < process->allocation_count; ++i) {
        win_allocation *a = win_allocation_at(process, i);
        if (a->active || a->virtual_memory || a->capacity == 0u || a->address == 0u) continue;
        for (;;) {
            uint64_t end = a->address + a->capacity;
            win_allocation *hit = NULL;
            for (j = 0u; j < process->allocation_count; ++j) {
                win_allocation *b = win_allocation_at(process, j);
                if (j == i || b->active || b->virtual_memory || b->capacity == 0u || b->address == 0u) continue;
                if (b->address == end) {
                    hit = b;
                    break;
                }
            }
            if (hit == NULL) break;
            a->capacity += hit->capacity;
            hit->address = 0u;
            hit->capacity = 0u;
            hit->size = 0u;
            hit->heap_owner = 0u;
        }
    }
}

static uint64_t win_heap_alloc(xxemul_windows *process, uint64_t size)
{
    uint64_t result, rounded;
    win_allocation *free_slot = NULL;
    win_allocation *neutral_slot = NULL;
    win_allocation *recycle = NULL;
    win_allocation *best = NULL;
    size_t index;
    unsigned attempt;
    if (size == 0) size = 1;
    if (size > UINT64_MAX - 15u) return 0;
    rounded = (size + 15u) & ~UINT64_C(15);
    for (attempt = 0u; attempt < 2u; ++attempt) {
        best = NULL;
        for (index = 0u; index < process->allocation_count; ++index) {
            win_allocation *entry = win_allocation_at(process, index);
            if (entry->active) continue;
            if (entry->capacity == 0u) {
                /* Neutralized by win_heap_coalesce: safe slot to overwrite. */
                if (neutral_slot == NULL) neutral_slot = entry;
                continue;
            }
            if (recycle == NULL || entry->capacity < recycle->capacity) recycle = entry;
            if (entry->capacity >= rounded && (best == NULL || entry->capacity < best->capacity)) best = entry;
        }
        if (best != NULL) {
            *best = (win_allocation){.address = best->address, .size = size, .capacity = best->capacity,
                                     .heap_owner = 0x400u, .active = 1u};
            return best->address;
        }
        if (attempt == 0u) win_heap_coalesce(process);
    }
    if (rounded > process->heap_limit - process->heap_cursor) return 0;
    /* Never recycle a live-descriptor dead block's slot here: the recorded
     * dead run is what win_heap_coalesce needs to see. Only neutralized
     * slots or fresh records may be sacrificed; if the record store itself
     * cannot grow, the smallest dead block is the last resort. */
    if (neutral_slot != NULL) free_slot = neutral_slot;
    else {
        free_slot = win_allocation_append(process);
        if (free_slot == NULL) free_slot = recycle;
        if (free_slot == NULL) return 0;
    }
    result = process->heap_cursor;
    process->heap_cursor += rounded;
    *free_slot = (win_allocation){.address = result, .size = size, .capacity = rounded, .heap_owner = 0x400u, .active = 1u};
    return result;
}

static win_allocation *win_find_allocation(xxemul_windows *process, uint64_t address)
{
    size_t i;
    for (i = process->allocation_count; i != 0; --i) {
        win_allocation *allocation = win_allocation_at(process, i - 1u);
        if (allocation->active && allocation->address == address) return allocation;
    }
    return NULL;
}

static win_allocation *win_global_block(xxemul_windows *process, uint64_t handle)
{
    win_allocation *allocation = win_find_allocation(process, handle);
    if (!allocation || allocation->global_handle) return NULL;
    return allocation->global_data ? win_find_allocation(process, allocation->global_data) : allocation;
}

static uint64_t win_global_alloc(xxemul_windows *process, uint64_t size, uint32_t flags)
{
    uint64_t address = win_heap_alloc(process, size);
    if (!address) return 0u;
    win_allocation *allocation = win_find_allocation(process, address);
    if (flags & 0x40u) {
        memset(process->emulator->region_data + (size_t)(address - process->emulator->region_address), 0, (size_t)allocation->size);
    }
    if (!(flags & 2u)) return address;
    uint64_t handle = win_heap_alloc(process, 1u);
    if (!handle) {
        allocation->active = 0u;
        return 0u;
    }
    win_allocation *descriptor = win_find_allocation(process, handle);
    descriptor->heap_owner = UINT64_MAX;
    descriptor->global_data = address;
    allocation->global_handle = handle;
    allocation->size = size;
    return handle;
}

static uint64_t win_global_replace(xxemul_windows *process, win_allocation *previous, uint64_t address)
{
    uint64_t handle = previous->global_handle;
    if (handle) {
        win_find_allocation(process, handle)->global_data = address;
        win_find_allocation(process, address)->global_handle = handle;
    }
    previous->active = 0u;
    return handle ? handle : address;
}

static void win_global_release(xxemul_windows *process, win_allocation *allocation)
{
    if (allocation->global_handle) win_find_allocation(process, allocation->global_handle)->active = 0u;
    allocation->active = 0u;
}

static int win_image_rva(xxemul_windows *process, uint64_t rva, size_t size, const uint8_t **bytes)
{
    if (rva > process->image_size || size > process->image_size - rva) return 0;
    *bytes = process->emulator->region_data + (size_t)rva;
    return 1;
}

static int win_image_string(xxemul_windows *process, uint64_t rva, char *output, size_t capacity)
{
    const uint8_t *bytes;
    size_t i;
    if (!win_image_rva(process, rva, 1, &bytes)) return 0;
    for (i = 0; i + 1 < capacity && rva + i < process->image_size; ++i) {
        output[i] = (char)bytes[i];
        if (bytes[i] == 0) return 1;
    }
    return 0;
}

static int win_trace_enabled(void);
static uint64_t win_seh_ip(const xxemul_windows *process);
static const char *const win_export_names[] = {"LoadLibraryA",
                                               "LoadLibraryW",
                                               "LoadLibraryExA",
                                               "GetProcAddress",
                                               "ExitProcess",
                                               "VirtualProtect",
                                               "VirtualAlloc",
                                               "VirtualFree",
                                               "GetLastError",
                                               "SetLastError",
                                               "GetCommandLineA",
                                               "GetCommandLineW",
                                               "GetModuleHandleA",
                                               "GetModuleHandleW",
                                               "GetModuleFileNameA",
                                               "GetModuleFileNameW",
                                               "GetStdHandle",
                                               "WriteFile",
                                               "ReadFile",
                                               "CreateFileA",
                                               "CreateFileW",
                                               "CloseHandle",
                                               "SetFilePointer",
                                               "SetFilePointerEx",
                                               "GetFileSize",
                                               "GetFileSizeEx",
                                               "GetFileType",
                                               "FlushFileBuffers",
                                               "GetProcessHeap",
                                               "HeapCreate",
                                               "HeapDestroy",
                                               "InterlockedIncrement",
                                               "InterlockedDecrement",
                                               "HeapAlloc",
                                               "HeapFree",
                                               "HeapReAlloc",
                                               "HeapSize",
                                               "GetCurrentDirectoryA",
                                               "GetCurrentDirectoryW",
                                               "GetEnvironmentStringsA",
                                               "GetEnvironmentStringsW",
                                               "FreeEnvironmentStringsA",
                                               "FreeEnvironmentStringsW",
                                               "GetTickCount",
                                               "GetCurrentProcessId",
                                               "GetCurrentThreadId",
                                               "GetVersion",
                                               "GetACP",
                                               "GetOEMCP",
                                               "GetConsoleOutputCP",
                                               "SetConsoleMode",
                                               "GetConsoleMode",
                                               "GetStartupInfoA",
                                               "GetSystemInfo",
                                               "GetActiveProcessorGroupCount",
                                               "GetActiveProcessorCount",
                                               "QueryPerformanceCounter",
                                               "QueryPerformanceFrequency",
                                               "AddVectoredExceptionHandler",
                                               "RemoveVectoredExceptionHandler",
                                               "CreateEventA",
                                               "CreateMutexA",
                                               "CreateMutexW",
                                               "ReleaseMutex",
                                               "SetEvent",
                                               "ResetEvent",
                                               "WaitForSingleObject",
                                               "WaitForMultipleObjects",
                                               "CreateSemaphoreA",
                                               "ReleaseSemaphore",
                                               "DuplicateHandle",
                                               "GetCurrentProcess",
                                               "GetCurrentThread",
                                               "GetConsoleCursorInfo",
                                               "GetConsoleScreenBufferInfo",
                                               "SetConsoleCursorInfo",
                                               "SetConsoleCursorPosition",
                                               "SetConsoleTextAttribute",
                                               "WriteConsoleOutputA",
                                               "ReadConsoleOutputA",
                                               "ScrollConsoleScreenBufferA",
                                               "GetHandleInformation",
                                               "GetProcessAffinityMask",
                                               "SetProcessAffinityMask",
                                               "SetThreadAffinityMask",
                                               "GetSystemTimeAsFileTime",
                                               "IsDebuggerPresent",
                                               "TlsAlloc",
                                               "TlsGetValue",
                                               "TlsSetValue",
                                               "OutputDebugStringA",
                                               "DebugBreak",
                                               "GetFileTime",
                                               "SetFileTime",
                                               "GetThreadPriority",
                                               "SetThreadPriority",
                                               "SetUnhandledExceptionFilter",
                                               "GetThreadContext",
                                               "IsDBCSLeadByte",
                                               "IsDBCSLeadByteEx",
                                               "MultiByteToWideChar",
                                               "SetDllDirectoryW",
                                               "SetDllDirectoryA",
                                               "AreFileApisANSI",
                                               "GetCPInfo",
                                               "WideCharToMultiByte",
                                               "OpenProcess",
                                               "RaiseException",
                                               "VirtualQuery",
                                               "ResumeThread",
                                               "SuspendThread",
                                               "SetThreadContext",
                                               "Sleep",
                                               "RtlCaptureContext",
                                               "RtlLookupFunctionEntry",
                                               "RtlUnwindEx",
                                               "RtlVirtualUnwind",
                                               "__C_specific_handler",
                                               "InitializeCriticalSection",
                                               "DeleteCriticalSection",
                                               "EnterCriticalSection",
                                               "LeaveCriticalSection",
                                               "TryEnterCriticalSection",
                                               "atoi",
                                               "_iob",
                                               "LoadLibraryExW",
                                               "GetModuleHandleExW",
                                               "GetModuleHandleExA",
                                               "GetStartupInfoW",
                                               "GetVersionExW",
                                               "InitializeCriticalSectionAndSpinCount",
                                               "InitializeCriticalSectionEx",
                                               "FlsAlloc",
                                               "FlsFree",
                                               "FlsGetValue",
                                               "FlsGetValue2",
                                               "FlsSetValue",
                                               "AcquireSRWLockExclusive",
                                               "ReleaseSRWLockExclusive",
                                               "AcquireSRWLockShared",
                                               "ReleaseSRWLockShared",
                                               "SleepConditionVariableSRW",
                                               "WakeAllConditionVariable",
                                               "WakeConditionVariable",
                                               "InitializeSListHead",
                                               "EncodePointer",
                                               "DecodePointer",
                                               "SetErrorMode",
                                               "SetPriorityClass",
                                               "SetThreadExecutionState",
                                               "GetDiskFreeSpaceExW",
                                               "GetDriveTypeW",
                                               "GetVolumeInformationA",
                                               "GetVolumeInformationW",
                                               "LCMapStringW",
                                               "GetStringTypeW",
                                               "IsValidCodePage",
                                               "CompareStringW",
                                               "FoldStringW",
                                               "FormatMessageW",
                                               "ExpandEnvironmentStringsW",
                                               "WriteConsoleW",
                                               "ReadConsoleW",
                                               "RtlPcToFileHeader",
                                               "FindFirstFileExW",
                                               "CreateHardLinkW",
                                               "BackupRead",
                                               "BackupSeek",
                                               "DeviceIoControl",
                                               "OpenProcessToken",
                                               "GetTokenInformation",
                                               "GetUserNameA",
                                               "GetUserNameW",
                                               "GetComputerNameA",
                                               "GetComputerNameW",
                                               "LookupAccountSidA",
                                               "LookupAccountSidW",
                                               "LookupPrivilegeValueW",
                                               "AdjustTokenPrivileges",
                                               "CheckTokenMembership",
                                               "AllocateAndInitializeSid",
                                               "EqualSid",
                                               "FreeSid",
                                               "RegOpenKeyExW",
                                               "RegQueryValueExW",
                                               "RegCloseKey",
                                               "ConvertStringSidToSidW",
                                               "ConvertSidToStringSidW",
                                               "LsaOpenPolicy",
                                               "LsaClose",
                                               "LsaAddAccountRights",
                                               "CharLowerW",
                                               "ExitWindowsEx",
                                               "LoadStringW",
                                               "OemToCharBuffW",
                                               "CharToOemBuffW",
                                               "CharToOemBuffA",
                                               "CharToOemA",
                                               "OemToCharA",
                                               "SetSuspendState",
                                               "SHGetPathFromIDList",
                                               "SHGetPathFromIDListA",
                                               "SHGetPathFromIDListW",
                                               "SHGetMalloc",
                                               "ShellExecuteExW",
                                               "SHFileOperationW",
                                               "SHGetSpecialFolderLocation",
                                               "CreateThread",
                                               "CreateSemaphoreW",
                                               "CreateEventW",
                                               "FileTimeToSystemTime",
                                               "SystemTimeToFileTime",
                                               "SystemTimeToTzSpecificLocalTime",
                                               "TzSpecificLocalTimeToSystemTime",
                                               "GetSystemTime",
                                               "GetLongPathNameW",
                                               "GetShortPathNameW"};

static const char *const win_extra_export_names[] = {
    "DefDlgProcA",
    "DefDlgProcW",
    "DialogBoxIndirectParamA",
    "DialogBoxIndirectParamW",
    "CreateDialogIndirectParamW",
    "CallMsgFilterA",
    "CallMsgFilterW",
    "CreateRectRgn",
    "CreateRectRgnIndirect",
    "CombineRgn",
    "GetRgnBox",
    "GetRegionData",
    "PtInRegion",
    "GetWindowRgn",
    "AlphaBlend",
    "AddVectoredContinueHandler",
    "RemoveVectoredContinueHandler",
    "UnhandledExceptionFilter",
    "RtlRaiseException",
    "RtlRaiseStatus",
    "NtRaiseException",
    "ZwRaiseException",
    "NtContinue",
    "ZwContinue",
    "RtlRestoreContext",
    "RtlCaptureContext",
    "RtlAddFunctionTable",
    "RtlDeleteFunctionTable",
    "RtlLookupFunctionEntry",
    "RtlInstallFunctionTableCallback",
    "NtQueryInformationThread",
    "ZwQueryInformationThread",
    "ZwQueryInformationProcess",
    "RtlGetCurrentPeb",
    "GetProcessHeaps",
    "RtlGetProcessHeaps",
    "TlsGetValue2",
    "RtlAllocateHeap",
    "RtlReAllocateHeap",
    "RtlFreeHeap",
    "RtlSizeHeap",
    "RtlValidateHeap",
    "RtlDecompressBuffer",
    "RtlAcquirePebLock",
    "RtlReleasePebLock",
    "RtlInitializeCriticalSection",
    "RtlInitializeCriticalSectionAndSpinCount",
    "RtlInitializeCriticalSectionEx",
    "RtlDeleteCriticalSection",
    "RtlEnterCriticalSection",
    "RtlLeaveCriticalSection",
    "RtlTryEnterCriticalSection",
    "__C_specific_handler",
    "GetParent",
    "MulDiv",
    "SetWindowPos",
    "GetWindowRect",
    "GetClientRect",
    "IsWindowVisible",
    "IsWindowUnicode",
    "IsIconic",
    "SystemParametersInfoA",
    "SystemParametersInfoW",
    "MonitorFromWindow",
    "MonitorFromRect",
    "GetMonitorInfoA",
    "GetMonitorInfoW",
    "EnumDisplayMonitors",
    "GetSystemMetrics",
    "CreateIcon",
    "DestroyIcon",
    "GetDC",
    "ReleaseDC",
    "GetDeviceCaps",
    "CreateDIBitmap",
    "CreateCompatibleDC",
    "CreateICA",
    "CreateICW",
    "CreateCompatibleBitmap",
    "CreateBitmap",
    "DeleteDC",
    "SelectObject",
    "BitBlt",
    "StretchBlt",
    "GetBitmapBits",
    "SetBkColor",
    "SetTextColor",
    "SetBkMode",
    "RegisterWindowMessageA",
    "RegisterWindowMessageW",
    "ReuseDDElParam",
    "GlobalAddAtomA",
    "GlobalAddAtomW",
    "GlobalFindAtomA",
    "GlobalFindAtomW",
    "SetPropA",
    "SetPropW",
    "GetPropA",
    "GetPropW",
    "RemovePropA",
    "RemovePropW",
    "GetWindowLongA",
    "GetWindowLongW",
    "SetWindowLongA",
    "SetWindowLongW",
    "GetWindowLongPtrA",
    "GetWindowLongPtrW",
    "SetWindowLongPtrA",
    "SetWindowLongPtrW",
    "GetClassLongA",
    "GetClassLongW",
    "SetClassLongA",
    "SetClassLongW",
    "GetClassLongPtrA",
    "GetClassLongPtrW",
    "SetClassLongPtrA",
    "SetClassLongPtrW",
    "CallWindowProcA",
    "CallWindowProcW",
    "GlobalDeleteAtom",
    "CoInitialize",
    "CoInitializeEx",
    "CoUninitialize",
    "RegisterClassA",
    "RegisterClassW",
    "GetClassInfoA",
    "GetClassInfoW",
    "UnregisterClassA",
    "UnregisterClassW",
    "RegisterClassExA",
    "RegisterClassExW",
    "GetClassInfoExA",
    "GetClassInfoExW",
    "CreateWindowExA",
    "CreateWindowExW",
    "DefWindowProcA",
    "DefWindowProcW",
    "DestroyWindow",
    "ShowWindow",
    "UpdateWindow",
    "GetMessageA",
    "GetMessageW",
    "PeekMessageA",
    "PeekMessageW",
    "DispatchMessageA",
    "DispatchMessageW",
    "WaitMessage",
    "PostMessageA",
    "PostMessageW",
    "PostQuitMessage",
    "TranslateMessage",
    "CreateMenu",
    "CreatePopupMenu",
    "AppendMenuA",
    "AppendMenuW",
    "SetMenu",
    "GetMenu",
    "GetMenuItemCount",
    "GetMenuItemID",
    "GetMenuState",
    "DestroyMenu",
    "DisableThreadLibraryCalls",
    "lstrcmpA",
    "lstrcmpW",
    "lstrcmpi",
    "lstrcmpiA",
    "lstrcmpiW",
    "CheckSumMappedFile",
    "CreateToolhelp32Snapshot",
    "Process32First",
    "Process32FirstW",
    "Process32Next",
    "Process32NextW",
    "IsBadReadPtr",
    "IsBadWritePtr",
    "NtQueryInformationProcess",
    "MoveFileA",
    "MoveFileExA",
    "MoveFileExW",
    "FindResourceW",
    "FindResourceExW",
    "GetEnvironmentVariableA",
    "GetEnvironmentVariableW",
    "SetEnvironmentVariableA",
    "SetCurrentDirectoryA",
    "GetProcessId",
    "GetThreadId",
    "IsWow64Process",
    "SetTimer",
    "MoveWindow",
    "DialogBoxParamA",
    "DialogBoxParamW",
    "FindWindowA",
    "FindWindowW",
    "EndDialog",
    "GetDlgItem",
    "GetDlgItemInt",
    "GetDialogBaseUnits",
    "GetDlgCtrlID",
    "SetWindowTextA",
    "SetWindowTextW",
    "SetDlgItemTextA",
    "SetDlgItemTextW",
    "GetWindowTextA",
    "GetWindowTextW",
    "GetDlgItemTextA",
    "GetDlgItemTextW",
    "SendMessageA",
    "SendMessageW",
    "SendDlgItemMessageA",
    "SendDlgItemMessageW",
    "LoadIconA",
    "LoadIconW",
    "GetObjectA",
    "GetObjectW",
    "CreateFontA",
    "CreateFontW",
    "CreateFontIndirectA",
    "CreateFontIndirectW",
    "DeleteObject",
    "InitCommonControls",
    "InitCommonControlsEx",
    "SetFileAttributesA",
    "CopyFileA",
    "CopyFileW",
    "SwitchToThread",
    "GetTickCount64",
    "_lcreat",
    "_lwrite",
    "_hwrite",
    "_lopen",
    "_lread",
    "_hread",
    "_lclose",
    "_llseek",
    "OpenFile",
    "GlobalMemoryStatus",
    "GlobalMemoryStatusEx",
    "GetPrivateProfileIntA",
    "GetPrivateProfileIntW",
    "GetPrivateProfileSectionA",
    "GetPrivateProfileSectionW",
    "GetPrivateProfileSectionNamesA",
    "GetPrivateProfileSectionNamesW",
    "GetPrivateProfileStringA",
    "GetPrivateProfileStringW",
    "WritePrivateProfileStringA",
    "WritePrivateProfileStringW",
    "LoadBitmapA",
    "LoadBitmapW",
    "DialogBoxParamA",
    "CreateFileMappingA",
    "CreateFileMappingW",
    "MapViewOfFile",
    "MapViewOfFileEx",
    "FlushViewOfFile",
    "UnmapViewOfFile",
    "RegCreateKeyExA",
    "RegCreateKeyExW",
    "RegOpenKeyExA",
    "RegSetValueExA",
    "RegSetValueExW",
    "GetTempPathA",
    "GetTempPathW",
    "GetTempFileNameA",
    "GetTempFileNameW",
    "DeleteFileA",
    "lstrlenA",
    "lstrlenW",
    "HeapValidate",
    "VirtualFreeEx",
    "VirtualProtectEx",
    "GetExitCodeThread",
    "GetKeyboardType",
    "KillTimer",
    "ShellExecuteA",
    "wsprintfA",
    "wsprintfW",
    "wvsprintfA",
    "wvsprintfW",
    "NtSetInformationThread",
    "ZwSetInformationThread",
    "atexit",
    "atoi",
    "_iob",
    "AllocConsole",
    "CacheSync",
    "CharLowerA",
    "CharLowerBuffA",
    "CharLowerBuffW",
    "CharNextA",
    "CharNextW",
    "CharUpperA",
    "CharUpperBuffA",
    "CharUpperBuffW",
    "CharUpperW",
    "CoTaskMemFree",
    "CompareStringA",
    "CreateConsoleScreenBuffer",
    "CreateDirectoryW",
    "CreatePipe",
    "CreateProcessA",
    "CreateProcessW",
    "DeleteFileW",
    "DosDateTimeToFileTime",
    "EnumCalendarInfoA",
    "EnumResourceLanguagesA",
    "EnumResourceNamesA",
    "EnumResourceTypesA",
    "EnumChildWindows",
    "EnumWindows",
    "ExitThread",
    "FileTimeToDosDateTime",
    "FileTimeToLocalFileTime",
    "FindClose",
    "FindFirstFileA",
    "FindFirstFileW",
    "FindNextFileA",
    "FindNextFileW",
    "FindResourceA",
    "FindResourceExA",
    "FlushConsoleInputBuffer",
    "FlushInstructionCache",
    "FreeConsole",
    "FreeLibrary",
    "FreeResource",
    "GetClipboardData",
    "GetConsoleCP",
    "GetDateFormatA",
    "GetDateFormatW",
    "GetDiskFreeSpaceExA",
    "GetDriveTypeA",
    "GetExitCodeProcess",
    "GetFileAttributesA",
    "GetFileAttributesW",
    "GetFileInformationByHandle",
    "GetFileVersionInfoA",
    "GetFileVersionInfoSizeA",
    "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW",
    "GetFullPathNameW",
    "GetKeyboardLayout",
    "GetLargePageMinimum",
    "GetLocalTime",
    "GetLocaleInfoA",
    "GetLocaleInfoW",
    "GetLongPathNameA",
    "GetNumberOfConsoleMouseButtons",
    "GetProcAddressA",
    "GetShortPathNameA",
    "GetSystemDirectoryW",
    "GetSystemMetrics",
    "GetThreadLocale",
    "GetUserDefaultLCID",
    "GetUserDefaultLangID",
    "GetSystemDefaultLangID",
    "GetVersionExA",
    "GetWindowTextA",
    "GetWindowThreadProcessId",
    "GetWindowsDirectoryA",
    "GlobalAlloc",
    "GlobalFree",
    "GlobalLock",
    "GlobalUnlock",
    "GlobalHandle",
    "GlobalReAlloc",
    "LocalReAlloc",
    "IsProcessorFeaturePresent",
    "LoadResource",
    "LocalAlloc",
    "LocalFileTimeToFileTime",
    "LocalFree",
    "LockResource",
    "LookupPrivilegeValueA",
    "MessageBeep",
    "MessageBoxA",
    "MessageBoxW",
    "MoveFileW",
    "OemToCharBuffA",
    "OpenClipboard",
    "OpenThread",
    "PeekNamedPipe",
    "ReadConsoleInputA",
    "ReadProcessMemory",
    "RegOpenKeyExA",
    "RegQueryValueExA",
    "RemoveDirectoryW",
    "RtlUnwind",
    "SafeArrayAccessData",
    "SafeArrayCreate",
    "SafeArrayGetElement",
    "SafeArrayGetLBound",
    "SafeArrayGetUBound",
    "SafeArrayPtrOfIndex",
    "SafeArrayPutElement",
    "SafeArrayRedim",
    "SafeArrayUnaccessData",
    "SetClipboardData",
    "SetConsoleActiveScreenBuffer",
    "SetConsoleCP",
    "SetConsoleCtrlHandler",
    "SetConsoleScreenBufferSize",
    "SetConsoleWindowInfo",
    "SetCurrentDirectoryW",
    "SetEndOfFile",
    "SetEnvironmentVariableW",
    "SetFileApisToOEM",
    "SetFileAttributesW",
    "SetStdHandle",
    "SetThreadLocale",
    "SetWindowTextA",
    "SizeofResource",
    "SleepEx",
    "SysAllocStringLen",
    "SysFreeString",
    "SysReAllocStringLen",
    "TerminateProcess",
    "TerminateThread",
    "TlsFree",
    "VariantChangeTypeEx",
    "VariantClear",
    "VariantCopy",
    "VariantInit",
    "VerQueryValueA",
    "VerQueryValueW",
    "VkKeyScanExA",
    "WriteConsoleInputA",
    "WriteConsoleOutputW",
    "_XcptFilter",
    "___lc_codepage_func",
    "___mb_cur_max_func",
    "__acrt_iob_func",
    "__dllonexit",
    "__getmainargs",
    "__initenv",
    "__iob_func",
    "__lconv_init",
    "__mb_cur_max",
    "__p___argc",
    "__p___argv",
    "__p___mb_cur_max",
    "__p__acmdln",
    "__p__commode",
    "__p__environ",
    "__p__fmode",
    "__p__iob",
    "__p__pctype",
    "__set_app_type",
    "__setusermatherr",
    "__stdio_common_vfprintf",
    "_acmdln",
    "_c_exit",
    "_cexit",
    "_chmod",
    "_chsize_s",
    "_close",
    "_commode",
    "_configthreadlocale",
    "_configure_narrow_argv",
    "_crt_atexit",
    "_errno",
    "_exit",
    "_fileno",
    "_fmode",
    "_fseeki64",
    "_fstat",
    "_fstat64",
    "_fstati64",
    "_ftelli64",
    "_fullpath",
    "_get_osfhandle",
    "_gmtime64",
    "_initialize_narrow_environment",
    "_initterm",
    "_isatty",
    "_isctype",
    "_isnan",
    "_localtime64",
    "_lock_file",
    "_lseeki64",
    "_mbscat",
    "_mbschr",
    "_mbscmp",
    "_mbscpy",
    "_mbsdec",
    "_mbsdup",
    "_mbsicmp",
    "_mbsicoll",
    "_mbsinc",
    "_mbslen",
    "_mbslwr",
    "_mbsnbcmp",
    "_mbsnbcpy",
    "_mbsnbicmp",
    "_mbsnbset",
    "_mbsncat",
    "_mbsncmp",
    "_mbsncpy",
    "_mbsnextc",
    "_mbsnicmp",
    "_mbsninc",
    "_mbsnset",
    "_mbspbrk",
    "_mbsrchr",
    "_mbsrev",
    "_mbsset",
    "_mbsspn",
    "_mbsspnp",
    "_mbsstr",
    "_mbstok",
    "_mbsupr",
    "_onexit",
    "_pctype",
    "_open",
    "_read",
    "_set_app_type",
    "_set_invalid_parameter_handler",
    "_set_new_mode",
    "_setjmp3",
    "_setmbcp",
    "_setmode",
    "_sopen",
    "_stat64",
    "_stati64",
    "_stat",
    "_strdup",
    "_stricmp",
    "_strnicmp",
    "_time64",
    "_unlink",
    "_unlock_file",
    "_waccess",
    "_wcsdup",
    "_wfopen",
    "_write",
    "_wstat64",
    "_wstati64",
    "calloc",
    "clearerr",
    "clock",
    "exit",
    "fclose",
    "feof",
    "ferror",
    "fflush",
    "fgetc",
    "fgetpos",
    "fgets",
    "fopen",
    "fputc",
    "fputs",
    "fread",
    "free",
    "fseek",
    "fsetpos",
    "ftell",
    "fwrite",
    "getc",
    "getenv",
    "gmtime",
    "isalpha",
    "iscntrl",
    "isdigit",
    "islower",
    "ispunct",
    "isspace",
    "isupper",
    "isxdigit",
    "localeconv",
    "localtime",
    "lstrcpyA",
    "lstrcpyW",
    "lstrcpynA",
    "lstrcpynW",
    "longjmp",
    "malloc",
    "mbrlen",
    "mbrtowc",
    "memchr",
    "memcmp",
    "memcpy",
    "memcpy_s",
    "memmove",
    "memset",
    "mktime",
    "perror",
    "putc",
    "bsearch",
    "qsort",
    "rand",
    "realloc",
    "remove",
    "setlocale",
    "setvbuf",
    "srand",
    "strcat",
    "strchr",
    "strcmp",
    "strcpy",
    "strcspn",
    "strerror",
    "strftime",
    "strlen",
    "strncmp",
    "strncpy",
    "strnlen",
    "strpbrk",
    "strrchr",
    "strspn",
    "strstr",
    "strtol",
    "strtoll",
    "strtoul",
    "strtoull",
    "time",
    "tolower",
    "toupper",
    "ungetc",
    "vfprintf",
    "wcrtomb",
    "wcschr",
    "wcscmp",
    "wcscpy",
    "wcscat",
    "wcslen",
    "wcsncpy",
    "wcsnlen",
    "wcsstr",
#if XXEMUL_ENABLE_DOTNET
    "_CorExeMain",
#endif
    "GetNativeSystemInfo",
    "RegCreateKeyA",
    "RegCreateKeyW",
    "RegOpenKeyA",
    "RegOpenKeyW",
    "GetSystemDirectoryA",
    "GetWindowsDirectoryW",
    "timeBeginPeriod",
    "timeEndPeriod",
    "timeGetTime",
    "NtQuerySystemInformation",
    "FindActCtxSectionStringA",
    "FindActCtxSectionStringW",
    "GetCurrentActCtx",
    "AddRefActCtx",
    "ReleaseActCtx",
    "GetSystemWindowsDirectoryA",
    "GetSystemWindowsDirectoryW",
    "OpenSCManagerA",
    "OpenSCManagerW",
    "CloseServiceHandle",
    "CreateServiceA",
    "CreateServiceW",
    "OpenServiceA",
    "OpenServiceW",
    "DeleteService",
    "StartServiceA",
    "StartServiceW",
    "ControlService",
    "EnumServicesStatusA",
    "EnumServicesStatusW",
    "EnumDependentServicesA",
    "EnumDependentServicesW",
    "QueryServiceStatus",
    "QueryServiceStatusEx",
    "QueryServiceConfigA",
    "QueryServiceConfigW",
    "ChangeServiceConfigA",
    "ChangeServiceConfigW",
    "GetServiceKeyNameA",
    "GetServiceKeyNameW",
    "GetServiceDisplayNameA",
    "GetServiceDisplayNameW",
    "LockServiceDatabase",
    "UnlockServiceDatabase",
    "RegisterServiceCtrlHandlerA",
    "RegisterServiceCtrlHandlerW",
    "SetServiceStatus",
    "StartServiceCtrlDispatcherA",
    "StartServiceCtrlDispatcherW",
};

static const char *const win_crt_names[] = {"_mbscmp",
                                            "_mbsicmp",
                                            "_mbsnicmp",
                                            "_mbsncmp",
                                            "_mbschr",
                                            "_mbsrchr",
                                            "_mbspbrk",
                                            "_mbsstr",
                                            "_mbstok",
                                            "_mbslen",
                                            "_mbscat",
                                            "_mbscpy",
                                            "_mbsncpy",
                                            "_mbslwr",
                                            "_mbsupr",
                                            "_controlfp",
                                            "_control87",
                                            "_isnan",
                                            "_clearfp",
                                            "_CIpow",
                                            "ldexp",
                                            "floor",
                                            "_ftol",
                                            "_except_handler3",
                                            "_except_handler4_common",
                                            "_CxxThrowException",
                                            "__CxxFrameHandler",
                                            "_abnormal_termination",
                                            "__abnormal_termination",
                                            "_filelength",
                                            "_filelengthi64",
                                            "_chsize",
                                            "_access",
                                            "__p___initenv",
                                            "__p___mb_cur_max",
                                            "_adjust_fdiv",
                                            "atexit",
                                            "atoi",
                                            "_iob",
                                            "__GetMainArgs",
                                            "__getmainargs",
                                            "__initenv",
                                            "__lconv_init",
                                            "__mb_cur_max",
                                            "__p__acmdln",
                                            "__p__commode",
                                            "__p__fmode",
                                            "__set_app_type",
                                            "_acmdln",
                                            "_commode",
                                            "_fmode",
                                            "__setusermatherr",
                                            "___lc_codepage_func",
                                            "___mb_cur_max_func",
                                            "__iob_func",
                                            "__p__iob",
                                            "__p__pctype",
                                            "_amsg_exit",
                                            "_beginthreadex",
                                            "_cexit",
                                            "_endthreadex",
                                            "_errno",
                                            "_fstat",
                                            "_fstati64",
                                            "_fstat64",
                                            "_get_osfhandle",
                                            "_gmtime64",
                                            "_initterm",
                                            "_initterm_e",
                                            "_kbhit",
                                            "_localtime64",
                                            "_lock",
                                            "_lseek",
                                            "_lseeki64",
                                            "_mkdir",
                                            "_onexit",
                                            "_setjmp3",
                                            "_setjmp",
                                            "_stat64",
                                            "_stati64",
                                            "_time64",
                                            "_ultoa",
                                            "_unlock",
                                            "_wopen",
                                            "abort",
                                            "calloc",
                                            "clock",
                                            "exit",
                                            "fflush",
                                            "fprintf",
                                            "fputc",
                                            "fputs",
                                            "free",
                                            "fwrite",
                                            "getc",
                                            "getchar",
                                            "getenv",
                                            "islower",
                                            "isspace",
                                            "isupper",
                                            "isxdigit",
                                            "localeconv",
                                            "malloc",
                                            "memchr",
                                            "memcmp",
                                            "memcpy",
                                            "memcpy_s",
                                            "memmove",
                                            "memset",
                                            "localtime",
                                            "gmtime",
                                            "mktime",
                                            "printf",
                                            "sprintf",
                                            "swprintf",
    "sscanf",
                                            "vsprintf",
                                            "bsearch",
                                            "qsort",
                                            "rand",
                                            "realloc",
                                            "rename",
                                            "setlocale",
                                            "signal",
                                            "srand",
                                            "strchr",
                                            "strcmp",
                                            "strcpy",
                                            "strcspn",
                                            "strerror",
                                            "strlen",
                                            "strncmp",
                                            "strncpy",
                                            "strrchr",
                                            "strstr",
                                            "strtol",
                                            "strtoul",
                                            "tolower",
                                            "ungetc",
                                            "vfprintf",
                                            "time",
                                            "wcslen",
                                            "wcstombs",
                                            "wcstoul",
                                            "wcschr",
                                            "wcscpy",
                                            "wcscat",
                                            "wcsncpy",
                                            "wcsstr",
                                            "_wcsdup",
                                            "_wcsrev",
                                            "strcat",
                                            "??1type_info@@UAE@XZ",
                                            "??2@YAPAXI@Z",
                                            "??3@YAXPAX@Z",
                                            "?terminate@@YAXXZ",
                                            "longjmp",
                                            "_write",
                                            "_unlink",
                                            "_strcmpi",
                                            "_stricmp",
                                            "_strupr",
                                            "_strdup",
                                            "_sopen",
                                            "_setmode",
                                            "_rmdir",
                                            "_read",
                                            "_open",
                                            "_isatty",
                                            "_fileno",
                                            "_dup",
                                            "_close",
                                            "_chmod"};
static int win_crt_api(const char *name)
{
    size_t index;
    if (win_equal(name, "_beginthread") || win_equal(name, "_endthread")) return 1;
    if (win_equal(name, "_isctype") || win_equal(name, "_pctype") || win_equal(name, "_putw") || win_equal(name, "sscanf") ||
        win_equal(name, "fclose") || win_equal(name, "fgetc") || win_equal(name, "fopen")) return 1;
    for (index = 0u; index < sizeof(win_crt_names) / sizeof(win_crt_names[0]); ++index) {
        if (strcmp(name, win_crt_names[index]) == 0) return 1;
    }
    return 0;
}

#include "xxemul_windows_abi.inc"

static uint8_t win_argument_count(const char *name)
{
    if (win_equal(name, "OpenEventA") || win_equal(name, "OpenEventW") || win_equal(name, "OpenMutexA") || win_equal(name, "OpenMutexW") ||
        win_equal(name, "AttachThreadInput") || win_equal(name, "LZOpenFileA") || win_equal(name, "LZOpenFileW")) return 3u;
    if (win_equal(name, "ExtEscape")) return 5u;
    if (win_equal(name, "DirectDrawCreate")) return 3u;
    if (win_equal(name, "Module32First") || win_equal(name, "Module32FirstW") || win_equal(name, "Module32Next") || win_equal(name, "Module32NextW")) return 2u;
    if (win_equal(name, "PropertySheet") || win_equal(name, "PropertySheetA") || win_equal(name, "PropertySheetW") || win_equal(name, "OpenVxDHandle")) return 1u;
    if (win_equal(name, "LZCopy")) return 2u;
    if (win_equal(name, "LZClose") || win_equal(name, "CreatePropertySheetPage") || win_equal(name, "CreatePropertySheetPageA") ||
        win_equal(name, "CreatePropertySheetPageW")) return 1u;
    if (win_equal(name, "RegisterServiceProcess")) return 2u;
    if (win_equal(name, "EnumDisplayDevicesA") || win_equal(name, "EnumDisplayDevicesW")) return 4u;
    if (win_equal(name, "MessageBoxExA") || win_equal(name, "MessageBoxExW")) return 5u;
    if (win_equal(name, "EnumDisplaySettingsA") || win_equal(name, "EnumDisplaySettingsW")) return 3u;
    if (win_equal(name, "_isnan")) return 1u;
    if (win_equal(name, "ImmAssociateContext")) return 2u;
    if (win_equal(name, "_setjmp3") || win_equal(name, "longjmp")) return 2u;
    if (win_equal(name, "DragAcceptFiles")) return 2u;
    if (win_equal(name, "_beginthread")) return 3u;
    if (win_equal(name, "_endthreadex")) return 1u;
    if (win_equal(name, "acmStreamOpen")) return 8u;
    if (win_equal(name, "mixerOpen")) return 5u;
    if (win_equal(name, "timeBeginPeriod") || win_equal(name, "timeEndPeriod")) return 1u;
    if (win_equal(name, "_isctype") || win_equal(name, "_putw") || win_equal(name, "sscanf")) return 2u;
    if (win_equal(name, "FDICreate")) return 9u;
    if (win_equal(name, "FDICopy")) return 7u;
    if (win_equal(name, "FDIIsCabinet")) return 3u;
    if (win_equal(name, "FDIDestroy")) return 1u;
    if (strcmp(name, "??2@YAPAXI@Z") == 0 || strcmp(name, "??3@YAXPAX@Z") == 0) return 1u;
    if (win_equal(name, "strcat") || win_equal(name, "_strcmpi")) return 2u;
    if (win_equal(name, "_wcsdup")) return 1u;
    if (win_equal(name, "wcschr") || win_equal(name, "wcscpy") || win_equal(name, "wcscat") || win_equal(name, "wcsstr")) return 2u;
    if (win_equal(name, "wcsncpy")) return 3u;
    if (win_equal(name, "LookupAccountSidA") || win_equal(name, "LookupAccountSidW")) return 7u;
    if (win_equal(name, "GetUserNameA") || win_equal(name, "GetUserNameW") || win_equal(name, "GetComputerNameA") || win_equal(name, "GetComputerNameW"))
        return 2u;
    if (win_equal(name, "EqualSid")) return 2u;
    if (win_equal(name, "WSAStartup")) return 2u;
    if (win_equal(name, "Netbios")) return 1u;
    if (win_equal(name, "WNetGetUserA") || win_equal(name, "WNetGetUserW")) return 3u;
    if (!strcmp(name, "__GetMainArgs")) return 4u;
    if (!strcmp(name, "_strupr")) return 1u;
    if (!strcmp(name, "_lseek")) return 3u;
    if (!strcmp(name, "_mkdir")) return 1u;
    if (!strcmp(name, "_stat") || !strcmp(name, "_fstat")) return 2u;
    if (!strcmp(name, "RtlDecompressBuffer")) return 6u;
    if (win_equal(name, "FindActCtxSectionStringA") || win_equal(name, "FindActCtxSectionStringW") || win_equal(name, "FindActCtxSectionGuid")) return 5u;
    if (win_equal(name, "GetCurrentActCtx") || win_equal(name, "AddRefActCtx") || win_equal(name, "ReleaseActCtx") || win_equal(name, "CreateActCtxA") ||
        win_equal(name, "CreateActCtxW") || win_equal(name, "ZombifyActCtx"))
        return 1u;
    if (win_equal(name, "ActivateActCtx") || win_equal(name, "DeactivateActCtx") || win_equal(name, "GetSystemWindowsDirectoryA") ||
        win_equal(name, "GetSystemWindowsDirectoryW"))
        return 2u;
    if (win_equal(name, "QueryActCtxW") || win_equal(name, "QueryActCtxSettingsW")) return 7u;
    if (win_equal(name, "CreateFiber")) return 3u;
    if (win_equal(name, "CreateFiberEx")) return 5u;
    if (win_equal(name, "ConvertThreadToFiberEx")) return 2u;
    if (win_equal(name, "ConvertThreadToFiber") || win_equal(name, "SwitchToFiber") || win_equal(name, "DeleteFiber")) return 1u;
    if (win_equal(name, "ConvertFiberToThread")) return 0u;
    if (win_equal(name, "GetWindowRgn")) return 2u;
    if (win_equal(name, "CombineRgn")) return 4u;
    if (win_equal(name, "SetWindowRgn") || win_equal(name, "GetRegionData") || win_equal(name, "PtInRegion")) return 3u;
    if (win_equal(name, "IsWow64Process")) return 2u;
    if (win_prefix(name, "GlobalGetAtomName") || win_prefix(name, "GetClassName")) return 3u;
    if (win_prefix(name, "DefDlgProc")) return 4u;
    if (win_equal(name, "DialogBoxIndirectParamA") || win_equal(name, "DialogBoxIndirectParamW") || win_equal(name, "CreateDialogIndirectParamA") ||
        win_equal(name, "CreateDialogIndirectParamW"))
        return 5u;
    if (win_prefix(name, "CallMsgFilter")) return 2u;
    if (win_prefix(name, "GlobalAddAtom") || win_prefix(name, "GlobalFindAtom") || win_equal(name, "GlobalDeleteAtom")) return 1u;
    if (win_prefix(name, "SetProp")) return 3u;
    if (win_prefix(name, "GetProp") || win_prefix(name, "RemoveProp")) return 2u;
    if (win_prefix(name, "GetWindowLong") || win_prefix(name, "GetClassLong")) return 2u;
    if (win_prefix(name, "SetWindowLong") || win_prefix(name, "SetClassLong")) return 3u;
    if (win_equal(name, "WaitMessage")) return 0u;
    if (win_equal(name, "MulDiv")) return 3u;
    if (win_equal(name, "GetParent")) return 1u;
    if (win_equal(name, "SetWindowPos")) return 7u;
    if (win_equal(name, "GetWindowRect") || win_equal(name, "GetClientRect")) return 2u;
    if (win_equal(name, "IsWindowVisible") || win_equal(name, "IsWindowUnicode") || win_equal(name, "IsIconic")) return 1u;
    if (win_equal(name, "SystemParametersInfoA") || win_equal(name, "SystemParametersInfoW")) return 4u;
    if (win_prefix(name, "CallWindowProc")) return 5u;
    if (win_equal(name, "CreateDIBitmap") || win_equal(name, "CreateDIBSection")) return 6u;
    if (win_equal(name, "CreateCompatibleDC") || win_equal(name, "DeleteDC")) return 1u;
    if (win_equal(name, "CreateCompatibleBitmap") || win_equal(name, "GetBitmapBits")) return 3u;
    if (win_equal(name, "SelectObject") || win_equal(name, "SetBkColor") || win_equal(name, "SetTextColor") || win_equal(name, "SetBkMode")) return 2u;
    if (win_equal(name, "BitBlt")) return 9u;
    if (win_equal(name, "StretchBlt")) return 11u;
    if (win_equal(name, "CreateBitmap")) return 5u;
    if (win_equal(name, "CreateIcon")) return 7u;
    if (win_equal(name, "CreateIconFromResource")) return 4u;
    if (win_equal(name, "CreateIconFromResourceEx")) return 7u;
    if (win_equal(name, "DestroyIcon")) return 1u;
    if (win_equal(name, "MonitorFromWindow") || win_equal(name, "MonitorFromRect") ||
        win_equal(name, "GetMonitorInfoA") || win_equal(name, "GetMonitorInfoW")) return 2u;
    if (win_equal(name, "VerSetConditionMask") || win_equal(name, "VerifyVersionInfoA") || win_equal(name, "VerifyVersionInfoW")) return 3u;
    if (win_equal(name, "GlobalAddAtomW")) return 1u;
    if (win_equal(name, "LoadCursorW")) return 2u;
    if (win_equal(name, "VirtualQueryEx")) return 4u;
    if (win_equal(name, "EnumDisplayMonitors") || win_equal(name, "SystemParametersInfoW")) return 4u;
    if (win_equal(name, "CreateWindowExA") || win_equal(name, "CreateWindowExW")) return 12u;
    if (win_equal(name, "DdeInitializeA") || win_equal(name, "DdeInitializeW")) return 4u;
    if (win_equal(name, "DdeCreateStringHandleA") || win_equal(name, "DdeCreateStringHandleW")) return 3u;
    if (win_equal(name, "DdeUninitialize")) return 1u;
    if (win_equal(name, "DefWindowProcA") || win_equal(name, "DefWindowProcW") || win_equal(name, "SendMessageW") || win_equal(name, "PostMessageA") ||
        win_equal(name, "PostMessageW") || win_equal(name, "GetMessageA") || win_equal(name, "GetMessageW") || win_equal(name, "AppendMenuA") ||
        win_equal(name, "AppendMenuW"))
        return 4u;
    if (win_equal(name, "PeekMessageA") || win_equal(name, "PeekMessageW")) return 5u;
    if (win_equal(name, "DispatchMessageA") || win_equal(name, "DispatchMessageW") || win_equal(name, "DestroyWindow") || win_equal(name, "UpdateWindow") ||
        win_equal(name, "TranslateMessage") || win_equal(name, "PostQuitMessage") || win_equal(name, "GetMenu") || win_equal(name, "GetMenuItemCount") ||
        win_equal(name, "DestroyMenu"))
        return 1u;
    if (win_equal(name, "SetMenu") || win_equal(name, "ShowWindow") || win_equal(name, "GetMenuItemID")) return 2u;
    if (win_equal(name, "GetMenuState")) return 3u;
    if (win_equal(name, "RtlAcquirePebLock") || win_equal(name, "RtlReleasePebLock")) return 0u;
    if (win_equal(name, "RtlInitializeCriticalSectionEx")) return 3u;
    if (win_equal(name, "RtlInitializeCriticalSectionAndSpinCount")) return 2u;
    if (win_equal(name, "RtlInitializeCriticalSection") || win_equal(name, "RtlDeleteCriticalSection") || win_equal(name, "RtlEnterCriticalSection") ||
        win_equal(name, "RtlLeaveCriticalSection") || win_equal(name, "RtlTryEnterCriticalSection"))
        return 1u;
    if (win_equal(name, "RtlReAllocateHeap")) return 4u;
    if (win_equal(name, "RtlAllocateHeap") || win_equal(name, "RtlFreeHeap") || win_equal(name, "RtlSizeHeap") || win_equal(name, "RtlValidateHeap")) return 3u;
    if (win_equal(name, "GetProcessHeaps") || win_equal(name, "RtlGetProcessHeaps")) return 2u;
    if (win_equal(name, "TlsGetValue2")) return 1u;
    if (win_equal(name, "RtlVirtualUnwind")) return 8u;
    if (win_equal(name, "RtlUnwindEx") || win_equal(name, "RtlInstallFunctionTableCallback")) return 6u;
    if (win_equal(name, "RaiseException") || win_equal(name, "RtlUnwind") || win_equal(name, "__C_specific_handler")) return 4u;
    if (win_equal(name, "RtlAddFunctionTable") || win_equal(name, "RtlLookupFunctionEntry") || win_equal(name, "NtRaiseException") || win_equal(name, "ZwRaiseException"))
        return 3u;
    if (win_equal(name, "NtContinue") || win_equal(name, "ZwContinue") || win_equal(name, "RtlRestoreContext") || win_equal(name, "AddVectoredContinueHandler"))
        return 2u;
    if (win_equal(name, "RtlCaptureContext") || win_equal(name, "RtlRaiseException") || win_equal(name, "RtlRaiseStatus") || win_equal(name, "RtlDeleteFunctionTable") ||
        win_equal(name, "RemoveVectoredContinueHandler"))
        return 1u;
    if (win_equal(name, "NtQueryInformationThread") || win_equal(name, "ZwQueryInformationThread") || win_equal(name, "ZwQueryInformationProcess")) return 5u;
    if (win_equal(name, "NtQueryInformationProcess")) return 5u;
    if (win_equal(name, "IsBadReadPtr") || win_equal(name, "IsBadWritePtr")) return 2u;
    if (win_equal(name, "CreateToolhelp32Snapshot") || win_equal(name, "Process32First") || win_equal(name, "Process32FirstW") || win_equal(name, "Process32Next") ||
        win_equal(name, "Process32NextW"))
        return 2u;
    if (win_equal(name, "FindWindowA") || win_equal(name, "FindWindowW")) return 2u;
    if (win_equal(name, "NtQuerySystemInformation")) return 4u;
    if (win_equal(name, "RegisterWindowMessageA") || win_equal(name, "RegisterWindowMessageW")) return 1u;
    if (win_equal(name, "NotifyWinEvent")) return 4u;
    if (win_equal(name, "CoCreateInstance") || win_equal(name, "CoRegisterClassObject") || win_equal(name, "SHGetFolderPathA") || win_equal(name, "SHGetFolderPathW")) return 5u;
    if (win_equal(name, "SHChangeNotify")) return 4u;
    if (win_equal(name, "SetupOpenInfFileA") || win_equal(name, "SetupFindFirstLineA")) return 4u;
    if (win_equal(name, "SetupOpenAppendInfFileA") || win_equal(name, "SetupSetDirectoryIdA")) return 3u;
    if (win_equal(name, "SetupCloseInfFile")) return 1u;
    if (win_equal(name, "SetupGetLineCountA") || win_equal(name, "SetupFindNextLine")) return 2u;
    if (win_equal(name, "SetupGetStringFieldA")) return 5u;
    if (win_equal(name, "SetupGetLineTextA")) return 7u;
    if (win_equal(name, "SetupGetLineByIndexA") || win_equal(name, "SetupDefaultQueueCallbackA") || win_equal(name, "SetupCommitFileQueueA")) return 4u;
    if (win_equal(name, "SetupInitDefaultQueueCallbackEx")) return 5u;
    if (win_equal(name, "SetupInstallFilesFromInfSectionA")) return 6u;
    if (win_equal(name, "SetupQueueCopyA")) return 9u;
    if (win_equal(name, "SetupInstallFromInfSectionA")) return 11u;
    if (win_equal(name, "SetupInitDefaultQueueCallback") || win_equal(name, "SetupTermDefaultQueueCallback") || win_equal(name, "SetupCloseFileQueue")) return 1u;
    if (win_equal(name, "SetupOpenFileQueue")) return 0u;
    if (win_equal(name, "RegEnumKeyExA") || win_equal(name, "RegEnumKeyExW")) return 8u;
    if (win_equal(name, "RegDeleteKeyA") || win_equal(name, "RegDeleteKeyW")) return 2u;
    if (win_equal(name, "CoRegisterPSClsid") || win_equal(name, "CoGetPSClsid")) return 2u;
    if (win_equal(name, "CoInitialize")) return 1u;
    if (win_equal(name, "CoInitializeEx")) return 2u;
    if (win_equal(name, "CoUninitialize")) return 0u;
    if (win_equal(name, "SysAllocStringByteLen")) return 2u;
    if (win_equal(name, "LoadTypeLib")) return 2u;
    if (win_equal(name, "LoadTypeLibEx")) return 3u;
    if (win_equal(name, "VarBstrCat")) return 3u;
    if (win_equal(name, "SysAllocString") || win_equal(name, "SysStringByteLen") || win_equal(name, "SysStringLen")) return 1u;
    if (win_equal(name, "RegisterClassA") || win_equal(name, "RegisterClassW")) return 1u;
    if (win_equal(name, "RegisterClassExA") || win_equal(name, "RegisterClassExW")) return 1u;
    if (win_equal(name, "GetClassInfoA") || win_equal(name, "GetClassInfoW")) return 3u;
    if (win_equal(name, "GetClassInfoExA") || win_equal(name, "GetClassInfoExW")) return 3u;
    if (win_equal(name, "UnregisterClassA") || win_equal(name, "UnregisterClassW")) return 2u;
    if (win_equal(name, "GetDesktopWindow")) return 0u;
    if (win_equal(name, "GetProcessVersion") || win_equal(name, "GetDC") || win_equal(name, "GetWindowDC") || win_equal(name, "CreatePalette")) return 1u;
    if (win_equal(name, "GetDeviceCaps") || win_equal(name, "ReleaseDC")) return 2u;
    if (win_equal(name, "GetFontData")) return 5u;
    if (win_equal(name, "CreateICA") || win_equal(name, "CreateICW")) return 4u;
    if (win_equal(name, "DisableThreadLibraryCalls")) return 1u;
    if (win_equal(name, "lstrcmpi") || win_equal(name, "lstrcmpiA") || win_equal(name, "lstrcmpiW")) return 2u;
    if (win_equal(name, "lstrcmpA") || win_equal(name, "lstrcmpW") || win_equal(name, "lstrcpyA") || win_equal(name, "lstrcpyW")) return 2u;
    if (win_equal(name, "CheckSumMappedFile")) return 4u;
    if (win_equal(name, "MoveFileA") || win_equal(name, "MoveFileW")) return 2u;
    if (win_equal(name, "MoveFileExA") || win_equal(name, "MoveFileExW")) return 3u;
    if (win_equal(name, "FindResourceA") || win_equal(name, "FindResourceW")) return 3u;
    if (win_equal(name, "FindResourceExA") || win_equal(name, "FindResourceExW")) return 4u;
    if (win_equal(name, "BeginUpdateResourceA") || win_equal(name, "BeginUpdateResourceW") ||
        win_equal(name, "EndUpdateResourceA") || win_equal(name, "EndUpdateResourceW")) return 2u;
    if (win_equal(name, "UpdateResourceA") || win_equal(name, "UpdateResourceW")) return 6u;
    if (win_equal(name, "LoadResource") || win_equal(name, "SizeofResource")) return 2u;
    if (win_equal(name, "LockResource") || win_equal(name, "FreeResource")) return 1u;
    if (win_equal(name, "GetEnvironmentVariableA") || win_equal(name, "GetEnvironmentVariableW")) return 3u;
    if (win_equal(name, "SetEnvironmentVariableA")) return 2u;
    if (win_equal(name, "SetCurrentDirectoryA")) return 1u;
    if (win_equal(name, "GetProcessId") || win_equal(name, "GetThreadId")) return 1u;
    if (win_equal(name, "SetTimer")) return 4u;
    if (win_equal(name, "MoveWindow")) return 6u;
    if (win_equal(name, "DialogBoxParamA") || win_equal(name, "DialogBoxParamW") ||
        win_equal(name, "CreateDialogParamA") || win_equal(name, "CreateDialogParamW") ||
        win_equal(name, "SendDlgItemMessageA") || win_equal(name, "SendDlgItemMessageW"))
        return 5u;
    if (win_equal(name, "SendMessageA") || win_equal(name, "SendMessageW") || win_equal(name, "GetDlgItemTextA") || win_equal(name, "GetDlgItemTextW") ||
        win_equal(name, "GetDlgItemInt")) return 4u;
    if (win_equal(name, "GetObjectA") || win_equal(name, "GetObjectW") || win_equal(name, "SetDlgItemTextA") || win_equal(name, "SetDlgItemTextW") ||
        win_equal(name, "GetWindowTextA") || win_equal(name, "GetWindowTextW"))
        return 3u;
    if (win_equal(name, "EndDialog") || win_equal(name, "GetDlgItem") || win_equal(name, "LoadIconA") || win_equal(name, "LoadIconW") ||
        win_equal(name, "SetWindowTextA") || win_equal(name, "SetWindowTextW"))
        return 2u;
    if (win_equal(name, "CreateFontA") || win_equal(name, "CreateFontW")) return 14u;
    if (win_equal(name, "CreateFontIndirectA") || win_equal(name, "CreateFontIndirectW") || win_equal(name, "DeleteObject") || win_equal(name, "InitCommonControlsEx"))
        return 1u;
    if (win_equal(name, "SetFileAttributesA") || win_equal(name, "SetFileAttributesW")) return 2u;
    if (win_equal(name, "SetHandleCount")) return 1u;
    if (win_equal(name, "CopyFileA") || win_equal(name, "CopyFileW")) return 3u;
    if (win_equal(name, "SleepEx")) return 2u;
    if (win_equal(name, "_lcreat")) return 2u;
    if (win_equal(name, "_lwrite") || win_equal(name, "_hwrite")) return 3u;
    if (win_equal(name, "_lopen")) return 2u;
    if (win_equal(name, "_lread") || win_equal(name, "_hread") || win_equal(name, "_llseek")) return 3u;
    if (win_equal(name, "_lclose")) return 1u;
    if (win_equal(name, "OpenFile")) return 3u;
    if (win_equal(name, "FindFirstFileA") || win_equal(name, "FindFirstFileW") || win_equal(name, "FindNextFileA") || win_equal(name, "FindNextFileW")) return 2u;
    if (win_equal(name, "FindFirstFileExW")) return 6u;
    if (win_equal(name, "FindClose")) return 1u;
    if (win_equal(name, "GlobalMemoryStatus") || win_equal(name, "GlobalMemoryStatusEx")) return 1u;
    if (win_equal(name, "GetPrivateProfileIntA") || win_equal(name, "GetPrivateProfileIntW") ||
        win_equal(name, "GetPrivateProfileSectionA") || win_equal(name, "GetPrivateProfileSectionW") ||
        win_equal(name, "WritePrivateProfileStringA") || win_equal(name, "WritePrivateProfileStringW")) return 4u;
    if (win_equal(name, "GetPrivateProfileSectionNamesA") || win_equal(name, "GetPrivateProfileSectionNamesW")) return 3u;
    if (win_equal(name, "GetPrivateProfileStringA") || win_equal(name, "GetPrivateProfileStringW")) return 6u;
    if (win_equal(name, "GetProfileStringA") || win_equal(name, "GetProfileStringW")) return 5u;
    if (win_equal(name, "LoadBitmapA") || win_equal(name, "LoadBitmapW")) return 2u;
    if (win_equal(name, "DialogBoxParamA")) return 5u;
    if (win_equal(name, "_controlfp") || win_equal(name, "_control87")) return 2u;
    if (win_equal(name, "_clearfp") || win_equal(name, "_CIpow") || win_equal(name, "_ftol")) return 0u;
    if (win_equal(name, "ldexp")) return 3u; /* x86: double occupies two of the three cdecl stack words. */
    if (win_equal(name, "floor")) return 2u;
    if (win_equal(name, "_except_handler3")) return 4u;
    if (win_equal(name, "_except_handler4_common")) return 6u;
    if (win_equal(name, "_abnormal_termination") || win_equal(name, "__abnormal_termination")) return 0u;
    if (win_equal(name, "_filelength") || win_equal(name, "_filelengthi64")) return 1u;
    if (win_equal(name, "_chsize") || win_equal(name, "_access")) return 2u;
    if (win_equal(name, "fopen") || win_equal(name, "_wfopen") || win_equal(name, "_waccess")) return 2u;
    if (win_equal(name, "fclose") || win_equal(name, "fgetc") || win_equal(name, "getc") || win_equal(name, "remove")) return 1u;
    if (win_equal(name, "fread") || win_equal(name, "fwrite")) return 4u;
    if (win_equal(name, "_chsize_s")) return 3u;
    if (win_equal(name, "CreateFileMappingA") || win_equal(name, "CreateFileMappingW") || win_equal(name, "MapViewOfFileEx")) return 6u;
    if (win_equal(name, "MapViewOfFile")) return 5u;
    if (win_equal(name, "FlushViewOfFile")) return 2u;
    if (win_equal(name, "UnmapViewOfFile")) return 1u;
    if (win_equal(name, "RegCreateKeyExA") || win_equal(name, "RegCreateKeyExW")) return 9u;
    if (win_equal(name, "RegSetValueExA") || win_equal(name, "RegSetValueExW")) return 6u;
    if (win_equal(name, "GetTempPathA") || win_equal(name, "GetTempPathW") || win_equal(name, "GetTempPath2W")) return 2u;
    if (win_equal(name, "IsValidLocale")) return 2u;
    if (win_equal(name, "GetThreadPreferredUILanguages")) return 4u;
    if (win_equal(name, "GetUserDefaultUILanguage") || win_equal(name, "GetSystemDefaultUILanguage") || win_equal(name, "GetThreadUILanguage")) return 0u;
    if (win_equal(name, "GetLogicalDrives")) return 0u;
    if (win_equal(name, "GetLogicalDriveStringsA") || win_equal(name, "GetLogicalDriveStringsW")) return 2u;
    if (win_equal(name, "GetDiskFreeSpaceA") || win_equal(name, "GetDiskFreeSpaceW")) return 5u;
    if (win_equal(name, "GetDiskFreeSpaceExA") || win_equal(name, "GetDiskFreeSpaceExW")) return 4u;
    if (win_equal(name, "GetTempFileNameA") || win_equal(name, "GetTempFileNameW")) return 4u;
    if (win_equal(name, "DeleteFileA") || win_equal(name, "DeleteFileW")) return 1u;
    if (win_equal(name, "lstrlenA") || win_equal(name, "lstrlenW")) return 1u;
    if (win_equal(name, "HeapValidate")) return 3u;
    if (win_equal(name, "wvsprintfA") || win_equal(name, "wvsprintfW") || win_equal(name, "vsprintf") || win_equal(name, "vfprintf")) return 3u;
    if (win_equal(name, "sprintf") || win_equal(name, "swprintf") || win_equal(name, "fprintf")) return 2u;
    if (win_equal(name, "printf")) return 1u;
    if (win_equal(name, "NtSetInformationThread") || win_equal(name, "ZwSetInformationThread") || win_equal(name, "VirtualFreeEx")) return 4u;
    if (win_equal(name, "VirtualProtectEx") || win_equal(name, "VirtualAllocEx")) return 5u;
    if (win_equal(name, "GetExitCodeThread") || win_equal(name, "KillTimer") || win_equal(name, "wsprintfA") || win_equal(name, "wsprintfW")) return 2u;
    if (win_equal(name, "ShellExecuteA")) return 6u;
    if (win_equal(name, "ShellExecuteExA")) return 1u;
    if (win_equal(name, "Shell_NotifyIconA") || win_equal(name, "Shell_NotifyIconW")) return 2u;
    if (win_equal(name, "WinExec")) return 2u;
    if (win_equal(name, "EnumProcesses") || win_equal(name, "K32EnumProcesses")) return 3u;
    if (win_equal(name, "EnumProcessModules") || win_equal(name, "K32EnumProcessModules") ||
        win_prefix(name, "GetModuleBaseName") || win_prefix(name, "K32GetModuleBaseName") ||
        win_prefix(name, "GetModuleFileNameEx") || win_prefix(name, "K32GetModuleFileNameEx")) return 4u;
    if (win_equal(name, "GetKeyboardType") || win_equal(name, "atexit") || win_equal(name, "ResumeThread") || win_equal(name, "ExitThread")) return 1u;
    if (win_equal(name, "GetLongPathNameA") || win_equal(name, "GetLongPathNameW") || win_equal(name, "lstrcpynA") || win_equal(name, "lstrcpynW")) return 3u;
    if (win_equal(name, "CharPrevA") || win_equal(name, "CharPrevW")) return 2u;
    if (win_equal(name, "CharNextA") || win_equal(name, "CharNextW") || win_equal(name, "PathFindExtensionA") || win_equal(name, "PathFindExtensionW") ||
        win_equal(name, "PathFindFileNameA") || win_equal(name, "PathFindFileNameW"))
        return 1u;
    if (win_equal(name, "MessageBoxA") || win_equal(name, "MessageBoxW")) return 4u;
    if (win_equal(name, "AllocateAndInitializeSid")) return 11u;
    if (win_equal(name, "CreateProcessA") || win_equal(name, "CreateProcessW")) return 10u;
    if (win_equal(name, "DeviceIoControl") || win_equal(name, "WideCharToMultiByte") || win_equal(name, "GetVolumeInformationA") ||
        win_equal(name, "GetVolumeInformationW") || win_equal(name, "RtlVirtualUnwind"))
        return 8u;
    if (win_equal(name, "memcpy_s")) return 4u;
    if (win_equal(name, "CreateFileA") || win_equal(name, "CreateFileW") || win_equal(name, "DuplicateHandle") || win_equal(name, "BackupRead") ||
        win_equal(name, "FormatMessageA") || win_equal(name, "FormatMessageW"))
        return 7u;
    if (win_equal(name, "MultiByteToWideChar") || win_equal(name, "CompareStringA") || win_equal(name, "CompareStringW") || win_equal(name, "CreateThread") ||
        win_equal(name, "FindFirstFileExW") || win_equal(name, "GetDateFormatA") || win_equal(name, "GetDateFormatW") || win_equal(name, "PeekNamedPipe") ||
        win_equal(name, "RegQueryValueExA") || win_equal(name, "RegQueryValueExW") || win_equal(name, "LCMapStringW") || win_equal(name, "BackupSeek") ||
        win_equal(name, "AdjustTokenPrivileges"))
        return 6u;
    if (win_equal(name, "ReadFile") || win_equal(name, "WriteFile") || win_equal(name, "WriteConsoleOutputA") || win_equal(name, "ReadConsoleOutputA") ||
        win_equal(name, "ScrollConsoleScreenBufferA") || win_equal(name, "__getmainargs") || win_equal(name, "CreateConsoleScreenBuffer") ||
        win_equal(name, "EnumResourceLanguagesA") || win_equal(name, "ReadProcessMemory") || win_equal(name, "WriteConsoleOutputW") ||
        win_equal(name, "WriteConsoleOutputAttribute") || win_equal(name, "WriteConsoleA") || win_equal(name, "VariantChangeTypeEx") || win_equal(name, "RegOpenKeyExA") || win_equal(name, "RegOpenKeyExW") || win_equal(name, "WriteConsoleW") ||
        win_equal(name, "ReadConsoleW") || win_equal(name, "FoldStringW") || win_equal(name, "GetTokenInformation") || win_equal(name, "__stdio_common_vfprintf") ||
        win_equal(name, "bsearch"))
        return 5u;
    if (win_equal(name, "VirtualProtect") || win_equal(name, "VirtualAlloc") || win_equal(name, "qsort") || win_equal(name, "CreateEventA") ||
        win_equal(name, "CreateSemaphoreA") || win_equal(name, "RaiseException") || win_equal(name, "WaitForMultipleObjects") || win_equal(name, "GetFileTime") ||
        win_equal(name, "SetFileTime") || win_equal(name, "HeapReAlloc") || win_equal(name, "SetFilePointer") || win_equal(name, "SetFilePointerEx") ||
        win_equal(name, "_sopen") || win_equal(name, "_lseeki64") || win_equal(name, "CreatePipe") || win_equal(name, "EnumCalendarInfoA") ||
        win_equal(name, "EnumResourceNamesA") || win_equal(name, "FindResourceExA") || win_equal(name, "GetFullPathNameA") ||
        win_equal(name, "GetFullPathNameW") || win_equal(name, "GetLocaleInfoA") ||
        win_equal(name, "GetLocaleInfoW") || win_equal(name, "ReadConsoleInputA") || win_equal(name, "ReadConsoleInputW") || win_equal(name, "WriteConsoleInputA") || win_equal(name, "RtlUnwind") ||
        win_equal(name, "MessageBoxA") || win_equal(name, "GetFileVersionInfoA") || win_equal(name, "GetFileVersionInfoW") || win_equal(name, "SleepConditionVariableSRW") ||
        win_equal(name, "GetDiskFreeSpaceExW") || win_equal(name, "GetStringTypeW") || win_equal(name, "LoadStringW") || win_equal(name, "LoadStringA") ||
        win_equal(name, "LsaOpenPolicy") || win_equal(name, "CreateSemaphoreW") || win_equal(name, "CreateEventW") || win_equal(name, "RtlUnwindEx") ||
        win_equal(name, "VerQueryValueA") || win_equal(name, "VerQueryValueW"))
        return 4u;
    if (win_equal(name, "FlushInstructionCache") || win_equal(name, "GetModuleFileNameA") || win_equal(name, "GetModuleFileNameW") || win_equal(name, "VirtualFree") ||
        win_equal(name, "HeapAlloc") || win_equal(name, "HeapFree") || win_equal(name, "HeapSize") || win_equal(name, "HeapCreate") || win_equal(name, "GlobalReAlloc") ||
        win_equal(name, "LocalReAlloc") || win_equal(name, "LoadLibraryExA") || win_equal(name, "LoadLibraryExW") || win_equal(name, "GetProcessAffinityMask") ||
        win_equal(name, "GetModuleHandleExW") || win_equal(name, "GetModuleHandleExA") || win_equal(name, "InitializeCriticalSectionEx") ||
        win_equal(name, "ExpandEnvironmentStringsW") || win_equal(name, "OpenProcessToken") || win_equal(name, "LookupPrivilegeValueW") ||
        win_equal(name, "LookupPrivilegeValueA") || win_equal(name, "CheckTokenMembership") || win_equal(name, "OemToCharBuffW") || win_equal(name, "CharToOemBuffW") ||
        win_equal(name, "CharToOemBuffA") || win_equal(name, "SetSuspendState") || win_equal(name, "SHGetSpecialFolderLocation") ||
        win_equal(name, "LsaAddAccountRights") || win_equal(name, "CreateHardLinkW") || win_equal(name, "SystemTimeToTzSpecificLocalTime") ||
        win_equal(name, "TzSpecificLocalTimeToSystemTime") || win_equal(name, "GetLongPathNameW") || win_equal(name, "VirtualQuery") || win_equal(name, "OpenProcess") ||
        win_equal(name, "_open") || win_equal(name, "_read") || win_equal(name, "_write") || win_equal(name, "memchr") || win_equal(name, "memcmp") ||
        win_equal(name, "memcpy") || win_equal(name, "memmove") || win_equal(name, "memset") || win_equal(name, "strtol") || win_equal(name, "strtoul") ||
        win_equal(name, "strncmp") || win_equal(name, "strncpy") || win_equal(name, "ReleaseSemaphore") || win_equal(name, "SysReAllocStringLen") ||
        win_equal(name, "SetConsoleWindowInfo") || win_equal(name, "EnumResourceTypesA") || win_equal(name, "FindResourceA") ||
        win_equal(name, "FileTimeToDosDateTime") || win_equal(name, "DosDateTimeToFileTime") || win_equal(name, "GetShortPathNameA") || win_equal(name, "OpenThread") ||
        win_equal(name, "SafeArrayCreate") || win_equal(name, "SafeArrayGetElement") || win_equal(name, "SafeArrayGetLBound") || win_equal(name, "SafeArrayGetUBound") ||
        win_equal(name, "SafeArrayPtrOfIndex") || win_equal(name, "SafeArrayPutElement") || win_equal(name, "GetWindowTextA") || win_equal(name, "OemToCharBuffA") ||
        win_equal(name, "fseek") || win_equal(name, "RegOpenKeyA") || win_equal(name, "RegOpenKeyW") ||
        win_equal(name, "RegCreateKeyA") || win_equal(name, "RegCreateKeyW"))
        return 3u;
    if (win_equal(name, "GetProcAddress") || win_equal(name, "AddVectoredExceptionHandler") || win_equal(name, "WaitForSingleObject") ||
        win_equal(name, "GetCurrentDirectoryA") || win_equal(name, "GetCurrentDirectoryW") || win_equal(name, "GetFileSize") || win_equal(name, "GetFileSizeEx") ||
        win_equal(name, "GetConsoleMode") || win_equal(name, "SetConsoleMode") || win_equal(name, "GetConsoleCursorInfo") ||
        win_equal(name, "GetConsoleScreenBufferInfo") || win_equal(name, "SetConsoleCursorInfo") || win_equal(name, "SetConsoleCursorPosition") ||
        win_equal(name, "SetConsoleTextAttribute") || win_equal(name, "GetHandleInformation") || win_equal(name, "SetProcessAffinityMask") ||
        win_equal(name, "SetThreadAffinityMask") ||
        win_equal(name, "SetThreadPriority") || win_equal(name, "GetThreadContext") || win_equal(name, "SetThreadContext") || win_equal(name, "IsDBCSLeadByteEx") ||
        win_equal(name, "_initterm") || win_equal(name, "_initterm_e") || win_equal(name, "setlocale") || win_equal(name, "calloc") || win_equal(name, "realloc") ||
        win_equal(name, "strchr") || win_equal(name, "strrchr") || win_equal(name, "strstr") || win_equal(name, "strcspn") || win_equal(name, "strcmp") ||
        win_equal(name, "_stricmp") || win_equal(name, "strcpy") || win_equal(name, "_stati64") || win_equal(name, "_stat64") || win_equal(name, "_fstati64") ||
        win_equal(name, "_wstati64") || win_equal(name, "_wstat64") || win_equal(name, "fgetpos") || win_equal(name, "fsetpos") ||
        win_equal(name, "_fstat64") || win_equal(name, "_chmod") || win_equal(name, "LocalAlloc") || win_equal(name, "GlobalAlloc") ||
        win_equal(name, "SetConsoleCtrlHandler") || win_equal(name, "FindFirstFileA") || win_equal(name, "FindFirstFileW") || win_equal(name, "FindNextFileA") ||
        win_equal(name, "FindNextFileW") || win_equal(name, "GetFileInformationByHandle") || win_equal(name, "SysAllocStringLen") ||
        win_equal(name, "SetConsoleScreenBufferSize") || win_equal(name, "TlsSetValue") || win_equal(name, "FlsSetValue") ||
        win_equal(name, "InitializeCriticalSectionAndSpinCount") || win_equal(name, "RtlPcToFileHeader") || win_equal(name, "SetPriorityClass") ||
        win_equal(name, "SetFileAttributesW") || win_equal(name, "ConvertStringSidToSidW") || win_equal(name, "ConvertSidToStringSidW") ||
        win_equal(name, "CharToOemA") || win_equal(name, "OemToCharA") || win_equal(name, "ExitWindowsEx") || win_equal(name, "SHGetPathFromIDListW") ||
        win_equal(name, "FileTimeToSystemTime") || win_equal(name, "SystemTimeToFileTime") || win_equal(name, "CreateDirectoryW") || win_equal(name, "MoveFileW") ||
        win_equal(name, "SetEnvironmentVariableW") || win_equal(name, "GetCPInfo") || win_equal(name, "GetExitCodeProcess") || win_equal(name, "GetWindowsDirectoryA") ||
        win_equal(name, "GetWindowsDirectoryW") || win_equal(name, "GetSystemDirectoryA") || win_equal(name, "GetSystemDirectoryW") ||
        win_equal(name, "LocalFileTimeToFileTime") || win_equal(name, "FileTimeToLocalFileTime") || win_equal(name, "LoadResource") ||
        win_equal(name, "SizeofResource") || win_equal(name, "SetStdHandle") || win_equal(name, "SleepEx") || win_equal(name, "TerminateProcess") ||
        win_equal(name, "TerminateThread") || win_equal(name, "SafeArrayAccessData") || win_equal(name, "SafeArrayRedim") || win_equal(name, "VariantCopy") ||
        win_equal(name, "CharLowerBuffA") || win_equal(name, "CharLowerBuffW") || win_equal(name, "CharUpperBuffA") || win_equal(name, "CharUpperBuffW") ||
        win_equal(name, "EnumWindows") || win_equal(name, "GetWindowThreadProcessId") || win_equal(name, "SetClipboardData") || win_equal(name, "SetWindowTextA") ||
        win_equal(name, "VkKeyScanExA") || win_equal(name, "GetFileVersionInfoSizeA") || win_equal(name, "GetFileVersionInfoSizeW") || win_equal(name, "fputc") || win_equal(name, "putc") ||
        win_equal(name, "ungetc") || win_equal(name, "fputs") || win_equal(name, "_setmode"))
        return 2u;
    if (win_equal(name, "CacheSync") || win_equal(name, "QueryPerformanceCounter") || win_equal(name, "QueryPerformanceFrequency") || win_equal(name, "LoadLibraryA") ||
        win_equal(name, "LoadLibraryW") || win_equal(name, "ExitProcess") || win_equal(name, "exit") || win_equal(name, "GetModuleHandleA") ||
        win_equal(name, "GetModuleHandleW") || win_equal(name, "GetStdHandle") || win_equal(name, "GetFileType") || win_equal(name, "FlushFileBuffers") ||
        win_equal(name, "CloseHandle") || win_equal(name, "HeapDestroy") || win_equal(name, "InterlockedIncrement") || win_equal(name, "InterlockedDecrement") ||
        win_equal(name, "RegCloseKey") || win_equal(name, "UnhandledExceptionFilter") || win_equal(name, "RemoveVectoredExceptionHandler") ||
        win_equal(name, "InitializeCriticalSection") || win_equal(name, "DeleteCriticalSection") || win_equal(name, "EnterCriticalSection") ||
        win_equal(name, "LeaveCriticalSection") || win_equal(name, "TryEnterCriticalSection") || win_equal(name, "GetSystemTimeAsFileTime") ||
        win_equal(name, "GetThreadPriority") || win_equal(name, "SetUnhandledExceptionFilter") || win_equal(name, "TlsGetValue") || win_equal(name, "FlsGetValue") ||
        win_equal(name, "FlsGetValue2") || win_equal(name, "FlsAlloc") || win_equal(name, "FlsFree") || win_equal(name, "AcquireSRWLockExclusive") ||
        win_equal(name, "ReleaseSRWLockExclusive") || win_equal(name, "AcquireSRWLockShared") || win_equal(name, "ReleaseSRWLockShared") ||
        win_equal(name, "WakeAllConditionVariable") || win_equal(name, "WakeConditionVariable") || win_equal(name, "InitializeSListHead") ||
        win_equal(name, "EncodePointer") || win_equal(name, "DecodePointer") || win_equal(name, "SetErrorMode") || win_equal(name, "SetThreadExecutionState") ||
        win_equal(name, "GetDriveTypeW") || win_equal(name, "GetDriveTypeA") || win_equal(name, "IsValidCodePage") || win_equal(name, "FreeSid") ||
        win_equal(name, "CharLowerW") || win_equal(name, "SHGetMalloc") || win_equal(name, "ShellExecuteExW") || win_equal(name, "SHFileOperationW") ||
        win_equal(name, "LsaClose") || win_equal(name, "GetStartupInfoW") || win_equal(name, "GetVersionExW") || win_equal(name, "GetSystemTime") ||
        win_equal(name, "GetShortPathNameW") || win_equal(name, "IsDBCSLeadByte") || win_equal(name, "SetDllDirectoryW") || win_equal(name, "SetDllDirectoryA") ||
        win_equal(name, "AreFileApisANSI") || win_equal(name, "GetCPInfo") || win_equal(name, "OutputDebugStringA") || win_equal(name, "SetEvent") ||
        win_equal(name, "ResetEvent") || win_equal(name, "SetLastError") || win_equal(name, "GetStartupInfoA") || win_equal(name, "GetSystemInfo") ||
        win_equal(name, "GetNativeSystemInfo") || win_equal(name, "GetActiveProcessorGroupCount") || win_equal(name, "GetActiveProcessorCount") ||
        win_equal(name, "ResumeThread") || win_equal(name, "SuspendThread") || win_equal(name, "Sleep") || win_equal(name, "__set_app_type") ||
        win_equal(name, "__setusermatherr") || win_equal(name, "malloc") || win_equal(name, "free") || win_equal(name, "strlen") || win_equal(name, "wcslen") ||
        win_equal(name, "_strdup") || win_equal(name, "_onexit") || win_equal(name, "_time64") || win_equal(name, "time") || win_equal(name, "srand") ||
        win_equal(name, "mktime") || win_equal(name, "localtime") || win_equal(name, "gmtime") ||
        win_equal(name, "_localtime64") || win_equal(name, "_gmtime64") ||
        win_equal(name, "_get_osfhandle") || win_equal(name, "_isatty") || win_equal(name, "_fileno") || win_equal(name, "_close") || win_equal(name, "_unlink") ||
        win_equal(name, "fflush") || win_equal(name, "ftell") || win_equal(name, "_ftelli64") || win_equal(name, "feof") || win_equal(name, "clearerr") ||
        win_equal(name, "ferror") || win_equal(name, "getenv") || win_equal(name, "tolower") || win_equal(name, "islower") || win_equal(name, "isspace") ||
        win_equal(name, "isupper") || win_equal(name, "isxdigit") || win_equal(name, "LocalFree") || win_equal(name, "GlobalFree") || win_equal(name, "GlobalLock") || win_equal(name, "GlobalSize") ||
        win_equal(name, "GlobalUnlock") || win_equal(name, "GlobalHandle") || win_equal(name, "TlsFree") || win_equal(name, "IsProcessorFeaturePresent") ||
        win_equal(name, "CharUpperW") || win_equal(name, "GetFileAttributesA") || win_equal(name, "GetFileAttributesW") || win_equal(name, "FindClose") ||
        win_equal(name, "SetEndOfFile") || win_equal(name, "SysFreeString") || win_equal(name, "GetVersionExA") || win_equal(name, "SetThreadLocale") ||
        win_equal(name, "SetConsoleCP") || win_equal(name, "SetConsoleActiveScreenBuffer") || win_equal(name, "FlushConsoleInputBuffer") ||
        win_equal(name, "GetNumberOfConsoleMouseButtons") || win_equal(name, "GetLocalTime") || win_equal(name, "FreeLibrary") || win_equal(name, "DeleteFileW") ||
        win_equal(name, "ExitThread") || win_equal(name, "FreeEnvironmentStringsA") || win_equal(name, "FreeEnvironmentStringsW") || win_equal(name, "FreeResource") ||
        win_equal(name, "LockResource") || win_equal(name, "RemoveDirectoryW") || win_equal(name, "SetCurrentDirectoryW") || win_equal(name, "RegCloseKey") ||
        win_equal(name, "CoTaskMemFree") || win_equal(name, "SafeArrayUnaccessData") || win_equal(name, "VariantClear") || win_equal(name, "VariantInit") ||
        win_equal(name, "CharLowerA") || win_equal(name, "CharUpperA") || win_equal(name, "GetClipboardData") || win_equal(name, "GetKeyboardLayout") ||
        win_equal(name, "GetSystemMetrics") || win_equal(name, "MessageBeep") || win_equal(name, "OpenClipboard") || win_equal(name, "GetActiveProcessorCount") ||
        win_equal(name, "atoi"))
        return 1u;
    return win_import_argument_count(name);
}

static win_module *win_find_module(xxemul_windows *process, const char *name, int create);
static int win_memory_init(xxemul_windows *process, int dep);
static int win_memory_api(xxemul_windows *, const char *, const uint64_t *, uint64_t *, xxemul_status *);
static int win_loadable_module(xxemul_windows *process, const char *name);
static win_module *win_dll_at(xxemul_windows *process, uint64_t handle);
static uint64_t win_dll_load(xxemul_windows *process, const char *name, uint32_t flags);
static const char *win_dll_api_set_host(const char *contract);
static uint64_t win_dll_export(xxemul_windows *process, win_module *module, const char *name, unsigned depth, int by_ordinal);
static int win_actctx_prepare(xxemul_windows *process);
static void win_actctx_destroy(xxemul_windows *process);
static int win_actctx_selected(const xxemul_windows *process, const char *name);
static int win_actctx_host_path(xxemul_windows *process, const char *name, char *host, size_t capacity);
static int win_actctx_api_name(const char *name);
static int win_actctx_unsupported_name(const char *name);
static xxemul_status win_actctx_api(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result);
static int win_native_required(xxemul_windows *process, const char *name)
{
    const char *base = name, *p;
    char normalized[XXEMUL_WINDOWS_NATIVE_DLL_NAME_CAPACITY];
    size_t i, length;
    if (win_actctx_selected(process, name)) return 1;
    if (!process->emulator->windows_native_dll_count || !name || !*name) return 0;
    for (p = name; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    if (!win_copy(normalized, sizeof(normalized), base)) return 0;
    if (!strchr(normalized, '.')) {
        length = strlen(normalized);
        if (length + 5u > sizeof(normalized)) return 0;
        memcpy(normalized + length, ".dll", 5u);
    }
    for (i = 0u; i < process->emulator->windows_native_dll_count; ++i)
        if (win_equal(normalized, process->emulator->windows_native_dlls[i])) return 1;
    return 0;
}
static win_module *win_native_module(xxemul_windows *process, const char *name)
{
    win_module *module = win_find_module(process, name, 0);
    if (module) {
        if (module->real) return module;
        process->last_error = 120u;
        return NULL;
    }
    return win_dll_at(process, win_dll_load(process, name, 0u));
}
static int win_guest_module_span(xxemul_windows *process, uint64_t handle, uint64_t *base, uint64_t *size, uint32_t *generation);
static int win_set_guest_directory(xxemul_windows *process, const char *guest);
static int win_module_exports(xxemul_windows *process, win_module *module);
static int win_loader_lists(xxemul_windows *process);
static int win_working_root(xxemul_windows *process, char *root, size_t capacity);
static int win_host_full_path(const char *source, char *path, size_t capacity);

static const struct {
    const char *name;
    const char *crtdll_name;
} win_crt_data_exports[WIN_CRT_DATA_SYMBOL_COUNT] = {{"_iob", NULL},
                            {"__initenv", NULL},
                            {"__mb_cur_max", NULL},
                            {"_acmdln", "_acmdln_dll"},
                            {"_commode", "_commode_dll"},
                            {"_fmode", "_fmode_dll"},
                            {"_adjust_fdiv", NULL},
                            {"_pctype", NULL}};

static uint64_t win_data_address(const xxemul_windows *process, unsigned index)
{
    static const unsigned offsets[WIN_CRT_DATA_SYMBOL_COUNT] = {
        0, WIN_CRT_DATA_OFFSET, WIN_CRT_DATA_OFFSET + 8u, WIN_CRT_DATA_OFFSET + 16u, WIN_CRT_DATA_OFFSET + 24u,
        WIN_CRT_DATA_OFFSET + 28u, WIN_CRT_DATA_OFFSET + 36u, WIN_CRT_PCTYPE_OFFSET};
    return index ? process->runtime_base + offsets[index] : process->iob_address;
}

static const char *win_data_symbol(const xxemul_windows *process, uint64_t address, int qualified)
{
    unsigned index;
    for (index = 0; index < WIN_CRT_DATA_SYMBOL_COUNT; ++index) {
        const char *name = process->data_qualified[index];
        if (*name && address == win_data_address(process, index)) return qualified ? name : strchr(name, '!') + 1;
    }
    return NULL;
}

static uint16_t win_crt_ctype_flags(int character, int windows_locale)
{
    enum { UPPER = 1u, LOWER = 2u, DIGIT = 4u, SPACE = 8u, PUNCT = 16u, CONTROL = 32u, BLANK = 64u, HEX = 128u, ALPHA = 256u };
    if (character < 0 || character > 255) return 0u;
    if (character > 127) {
        if (!windows_locale) return 0u;
        if ((character >= 0xc0 && character <= 0xde && character != 0xd7) ||
            character == 0x8a || character == 0x8c || character == 0x8e || character == 0x9f) return UPPER | ALPHA;
        if ((character >= 0xdf && character != 0xf7) || character == 0x83 || character == 0x9a ||
            character == 0x9c || character == 0x9e || character == 0xb5) return LOWER | ALPHA;
        if (character == 0xaa || character == 0xba) return ALPHA;
        if (character == 0xa0) return SPACE | BLANK;
        if (character == 0x81 || character == 0x8d || character == 0x8f || character == 0x90 || character == 0x9d) return CONTROL;
        return PUNCT;
    }
    if (character >= 'A' && character <= 'Z') return UPPER | ALPHA | (character <= 'F' ? HEX : 0u);
    if (character >= 'a' && character <= 'z') return LOWER | ALPHA | (character <= 'f' ? HEX : 0u);
    if (character >= '0' && character <= '9') return DIGIT | HEX;
    if (character == ' ') return SPACE | BLANK;
    if (character >= '\t' && character <= '\r') return SPACE | CONTROL;
    if (character < ' ' || character == 127) return CONTROL;
    return PUNCT;
}

/* Function addresses belong to the PE that exports them. Guest loaders may
 * discover a module by scanning backwards from an imported function. */
static size_t win_api_index(const xxemul_windows *process, uint64_t address)
{
    size_t i;
    /* x64 stubs written with 32-bit-typed API pointers (MPress 2.x) destroy
     * the upper half of a thunk address with 32-bit register writes and call
     * the truncated alias. Modeled modules may sit above 4 GB, so dispatch
     * the low-32 alias as the same API; the windows step hook runs before
     * any instruction fetch, so the alias never needs mapped memory. */
    if (process->emulator->mode == XXEMUL_MODE_X86_64 && address <= UINT32_MAX) {
        for (i = 0u; i < process->module_count; ++i) {
            const win_module *module = &process->modules[i];
            uint64_t first, offset;
            size_t index;
            if (!module->live || module->real) continue;
            first = (module->base + WIN_MODULE_THUNK_RVA) & UINT32_MAX;
            if (address < first) continue;
            offset = address - first;
            if (offset >= (uint64_t)module->api_count * WIN_THUNK_STRIDE || offset % WIN_THUNK_STRIDE) continue;
            index = module->api_indices[offset / WIN_THUNK_STRIDE];
            if (index < process->api_count && (process->apis[index].address & UINT32_MAX) == address) return index;
        }
    }
    if (address < process->runtime_base + WIN_MODULE_OFFSET) return SIZE_MAX;
    for (i = 0u; i < process->module_count; ++i) {
        const win_module *module = &process->modules[i];
        uint64_t first, offset;
        size_t index;
        if (!module->live || module->real) continue;
        first = module->base + WIN_MODULE_THUNK_RVA;
        if (address < first) continue;
        offset = address - first;
        if (offset >= (uint64_t)module->api_count * WIN_THUNK_STRIDE || offset % WIN_THUNK_STRIDE) continue;
        index = module->api_indices[offset / WIN_THUNK_STRIDE];
        if (index < process->api_count && process->apis[index].address == address) return index;
    }
    return SIZE_MAX;
}

int xxemul_windows_is_api_thunk(xxemul_windows *process, uint64_t address)
{
    return process != NULL && win_api_index(process, address) != SIZE_MAX;
}

/* Explicit export identities are evidence-backed and module-scoped.  An
 * unnamed ordinal has no inferred Windows name or argument ABI.  Ordinal zero
 * declares a named-only identity; any emitted EAT ordinal is synthetic. */
typedef struct win_export_spec {
    const char *module, *name;
    uint16_t ordinal;
    uint8_t unsupported, strict_module;
} win_export_spec;
static const win_export_spec win_explicit_exports[] = {{"crtdll.dll", "__GetMainArgs", 0u, 0u, 0u},
                                                       {"cabinet.dll", "FDICreate", 20u, 0u, 1u},
                                                       {"cabinet.dll", "FDIIsCabinet", 21u, 0u, 1u},
                                                       {"cabinet.dll", "FDICopy", 22u, 0u, 1u},
                                                       {"cabinet.dll", "FDIDestroy", 23u, 0u, 1u},
                                                       {"user32.dll", "GetWindowRgn", 0u, 0u, 0u},
                                                       {"gdi32.dll", "CreateRectRgn", 0u, 0u, 0u},
                                                       {"gdi32.dll", "CreateRectRgnIndirect", 0u, 0u, 0u},
                                                       {"gdi32.dll", "CombineRgn", 0u, 0u, 0u},
                                                       {"gdi32.dll", "GetRgnBox", 0u, 0u, 0u},
                                                       {"gdi32.dll", "GetRegionData", 0u, 0u, 0u},
                                                       {"gdi32.dll", "PtInRegion", 0u, 0u, 0u},
                                                       {"user32.dll", "ReuseDDElParam", 0u, 1u, 0u},
                                                       {"oledlg.dll", NULL, 8u, 1u, 1u},
                                                       {"msimg32.dll", "AlphaBlend", 0u, 1u, 1u},
                                                       {"comctl32.dll", "InitCommonControls", 17u, 0u, 0u},
                                                       {"gdiplus.dll", "GdipAlloc", 0u, 0u, 0u},
                                                       {"gdiplus.dll", "GdipCreateBitmapFromStream", 0u, 0u, 0u},
                                                       {"gdiplus.dll", "GdipCreateHBITMAPFromBitmap", 0u, 0u, 0u},
                                                       {"gdiplus.dll", "GdipDisposeImage", 0u, 0u, 0u},
                                                       {"gdiplus.dll", "GdipFree", 0u, 0u, 0u},
                                                       {"gdiplus.dll", "GdiplusStartup", 0u, 0u, 0u},
                                                       {"gdiplus.dll", "GdiplusShutdown", 0u, 0u, 0u},
                                                       {"rpcrt4.dll", "UuidCreate", 0u, 0u, 0u},
                                                       {"rpcrt4.dll", "UuidToStringW", 0u, 0u, 0u},
                                                       {"rpcrt4.dll", "RpcStringFreeW", 0u, 0u, 0u},
                                                       {"rpcrt4.dll", "NdrDllGetClassObject", 0u, 0u, 0u},
                                                       {"oleaut32.dll", "SysAllocString", 2u, 0u, 0u},
                                                       {"oleaut32.dll", "SysAllocStringLen", 4u, 0u, 0u},
                                                       {"oleaut32.dll", "SysReAllocStringLen", 5u, 0u, 0u},
                                                       {"oleaut32.dll", "SysFreeString", 6u, 0u, 0u},
                                                       {"oleaut32.dll", "SysStringLen", 7u, 0u, 0u},
                                                       {"oleaut32.dll", "VariantInit", 8u, 0u, 0u},
                                                       {"oleaut32.dll", "VariantClear", 9u, 0u, 0u},
                                                       {"oleaut32.dll", "VariantCopy", 10u, 0u, 0u},
                                                       {"oleaut32.dll", "VariantCopyInd", 11u, 0u, 0u},
                                                       {"oleaut32.dll", "VariantChangeType", 12u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayCreate", 15u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayDestroy", 16u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayGetDim", 17u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayGetElemsize", 18u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayGetUBound", 19u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayGetLBound", 20u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayLock", 21u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayUnlock", 22u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayAccessData", 23u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayUnaccessData", 24u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayGetElement", 25u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayPutElement", 26u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayCopy", 27u, 0u, 0u},
                                                       {"oleaut32.dll", "DispGetParam", 28u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayRedim", 40u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayGetVartype", 77u, 0u, 0u},
                                                       {"oleaut32.dll", "DispCallFunc", 146u, 1u, 0u},
                                                       {"oleaut32.dll", "VariantChangeTypeEx", 147u, 0u, 0u},
                                                       {"oleaut32.dll", "SafeArrayPtrOfIndex", 148u, 1u, 0u},
                                                       {"oleaut32.dll", "SysStringByteLen", 149u, 0u, 0u},
                                                       {"oleaut32.dll", "SysAllocStringByteLen", 150u, 0u, 0u},
                                                       {"oleaut32.dll", "LoadTypeLib", 161u, 0u, 0u},
                                                       {"oleaut32.dll", "LoadRegTypeLib", 162u, 1u, 0u},
                                                       {"oleaut32.dll", "RegisterTypeLib", 163u, 1u, 0u},
                                                       {"oleaut32.dll", "LoadTypeLibEx", 183u, 0u, 0u},
                                                       {"oleaut32.dll", "UnRegisterTypeLib", 186u, 1u, 0u},
                                                       {"oleaut32.dll", "GetErrorInfo", 200u, 0u, 0u},
                                                       {"oleaut32.dll", "SetErrorInfo", 201u, 0u, 0u},
                                                       {"oleaut32.dll", "CreateErrorInfo", 202u, 0u, 0u},
                                                       {"oleaut32.dll", "VarUI4FromStr", 277u, 1u, 0u},
                                                       {"oleaut32.dll", "BSTR_UserSize", 283u, 1u, 0u},
                                                       {"oleaut32.dll", "BSTR_UserMarshal", 284u, 1u, 0u},
                                                       {"oleaut32.dll", "BSTR_UserUnmarshal", 285u, 1u, 0u},
                                                       {"oleaut32.dll", "BSTR_UserFree", 286u, 1u, 0u},
                                                       {"oleaut32.dll", "VARIANT_UserSize", 287u, 1u, 0u},
                                                       {"oleaut32.dll", "VARIANT_UserMarshal", 288u, 1u, 0u},
                                                       {"oleaut32.dll", "VARIANT_UserUnmarshal", 289u, 1u, 0u},
                                                       {"oleaut32.dll", "VARIANT_UserFree", 290u, 1u, 0u},
                                                       {"oleaut32.dll", "LPSAFEARRAY_UserSize", 291u, 1u, 0u},
                                                       {"oleaut32.dll", "LPSAFEARRAY_UserMarshal", 292u, 1u, 0u},
                                                       {"oleaut32.dll", "LPSAFEARRAY_UserUnmarshal", 293u, 1u, 0u},
                                                       {"oleaut32.dll", "LPSAFEARRAY_UserFree", 294u, 1u, 0u},
                                                       {"oleaut32.dll", "VarBstrCat", 313u, 0u, 0u},
                                                       {"oleaut32.dll", "VarBstrCmp", 314u, 1u, 0u},
                                                       {"oleaut32.dll", "OleLoadPicture", 418u, 1u, 0u},
                                                       {"oleaut32.dll", "OleCreateFontIndirect", 420u, 1u, 0u},
                                                       {"oleaut32.dll", "OleLoadPicturePath", 424u, 1u, 0u}};

/* Documented legacy names and their exporting DLLs. This is initial EAT
 * metadata, not a new API body or a claim of fixed Windows ordinals. */
typedef struct win_catalogue_export {
    const char *module, *name;
} win_catalogue_export;
static const win_catalogue_export win_catalogue_exports[] = {
    {"ntdll.dll", "RtlDecompressBuffer"},
    {"advapi32.dll", "InitializeSecurityDescriptor"},
    {"advapi32.dll", "SetEntriesInAclW"},
    {"advapi32.dll", "SetSecurityDescriptorDacl"},
    {"advapi32.dll", "SetSecurityDescriptorOwner"},
    {"advapi32.dll", "SetSecurityDescriptorGroup"},
    {"advapi32.dll", "RegCloseKey"},
    {"advapi32.dll", "RegCreateKeyA"},
    {"advapi32.dll", "RegCreateKeyW"},
    {"advapi32.dll", "RegCreateKeyExA"},
    {"advapi32.dll", "RegDeleteKeyA"},
    {"advapi32.dll", "RegDeleteKeyW"},
    {"advapi32.dll", "RegOpenKeyExA"},
    {"advapi32.dll", "RegEnumKeyExA"},
    {"advapi32.dll", "RegEnumKeyExW"},
    {"advapi32.dll", "RegQueryValueExA"},
    {"advapi32.dll", "RegSetValueExA"},
    {"comctl32.dll", "ImageList_Add"},
    {"comctl32.dll", "ImageList_BeginDrag"},
    {"comctl32.dll", "ImageList_Create"},
    {"comctl32.dll", "ImageList_Destroy"},
    {"comctl32.dll", "ImageList_DragEnter"},
    {"comctl32.dll", "ImageList_DragLeave"},
    {"comctl32.dll", "ImageList_DragMove"},
    {"comctl32.dll", "ImageList_DragShowNolock"},
    {"comctl32.dll", "ImageList_Draw"},
    {"comctl32.dll", "ImageList_DrawEx"},
    {"comctl32.dll", "ImageList_EndDrag"},
    {"comctl32.dll", "ImageList_GetBkColor"},
    {"comctl32.dll", "ImageList_GetDragImage"},
    {"comctl32.dll", "ImageList_GetIconSize"},
    {"comctl32.dll", "ImageList_GetImageCount"},
    {"comctl32.dll", "ImageList_LoadImage"},
    {"comctl32.dll", "ImageList_LoadImageA"},
    {"comctl32.dll", "ImageList_LoadImageW"},
    {"comctl32.dll", "ImageList_Read"},
    {"comctl32.dll", "ImageList_Remove"},
    {"comctl32.dll", "ImageList_Replace"},
    {"comctl32.dll", "ImageList_ReplaceIcon"},
    {"comctl32.dll", "ImageList_SetBkColor"},
    {"comctl32.dll", "ImageList_SetDragCursorImage"},
    {"comctl32.dll", "ImageList_SetIconSize"},
    {"comctl32.dll", "ImageList_Write"},
    {"comctl32.dll", "InitCommonControls"},
    {"comdlg32.dll", "ChooseColorA"},
    {"comdlg32.dll", "ChooseFontA"},
    {"comdlg32.dll", "CommDlgExtendedError"},
    {"comdlg32.dll", "FindTextA"},
    {"comdlg32.dll", "GetFileTitleA"},
    {"comdlg32.dll", "GetOpenFileNameA"},
    {"comdlg32.dll", "GetSaveFileNameA"},
    {"comdlg32.dll", "PrintDlgA"},
    {"comdlg32.dll", "ReplaceTextA"},
    {"gdi32.dll", "AbortDoc"},
    {"gdi32.dll", "BitBlt"},
    {"gdi32.dll", "CreateBitmap"},
    {"gdi32.dll", "CreateCompatibleBitmap"},
    {"gdi32.dll", "CreateCompatibleDC"},
    {"gdi32.dll", "CreateDCA"},
    {"gdi32.dll", "CreateFontIndirectA"},
    {"gdi32.dll", "CreatePen"},
    {"gdi32.dll", "CreatePenIndirect"},
    {"gdi32.dll", "CreateSolidBrush"},
    {"gdi32.dll", "DPtoLP"},
    {"gdi32.dll", "DeleteDC"},
    {"gdi32.dll", "DeleteEnhMetaFile"},
    {"gdi32.dll", "DeleteObject"},
    {"gdi32.dll", "Ellipse"},
    {"gdi32.dll", "EndDoc"},
    {"gdi32.dll", "EndPage"},
    {"gdi32.dll", "EnumFontFamiliesA"},
    {"gdi32.dll", "EnumFontFamiliesW"},
    {"gdi32.dll", "EnumFontsA"},
    {"gdi32.dll", "EnumFontsW"},
    {"gdi32.dll", "Escape"},
    {"gdi32.dll", "ExcludeClipRect"},
    {"gdi32.dll", "ExtFloodFill"},
    {"gdi32.dll", "ExtTextOutA"},
    {"gdi32.dll", "GetBkColor"},
    {"gdi32.dll", "GetBkMode"},
    {"gdi32.dll", "GetBoundsRect"},
    {"gdi32.dll", "GetCharWidthA"},
    {"gdi32.dll", "GetClipBox"},
    {"gdi32.dll", "GetCurrentObject"},
    {"gdi32.dll", "GetCurrentPositionEx"},
    {"gdi32.dll", "GetDIBColorTable"},
    {"gdi32.dll", "GetDIBits"},
    {"gdi32.dll", "GetDeviceCaps"},
    {"gdi32.dll", "GetEnhMetaFileA"},
    {"gdi32.dll", "GetFontData"},
    {"gdi32.dll", "GetMapMode"},
    {"gdi32.dll", "GetObjectA"},
    {"gdi32.dll", "GetPixel"},
    {"gdi32.dll", "GetROP2"},
    {"gdi32.dll", "GetStockObject"},
    {"gdi32.dll", "GetTextColor"},
    {"gdi32.dll", "GetTextExtentPointA"},
    {"gdi32.dll", "GetTextExtentPointW"},
    {"gdi32.dll", "GetTextFaceA"},
    {"gdi32.dll", "GetTextFaceW"},
    {"gdi32.dll", "GetTextMetricsA"},
    {"gdi32.dll", "GetTextMetricsW"},
    {"gdi32.dll", "GetViewportExtEx"},
    {"gdi32.dll", "GetWindowExtEx"},
    {"gdi32.dll", "IntersectClipRect"},
    {"gdi32.dll", "LPtoDP"},
    {"gdi32.dll", "LineTo"},
    {"gdi32.dll", "MoveToEx"},
    {"gdi32.dll", "OffsetViewportOrgEx"},
    {"gdi32.dll", "PatBlt"},
    {"gdi32.dll", "PlayEnhMetaFile"},
    {"gdi32.dll", "PtVisible"},
    {"gdi32.dll", "RealizePalette"},
    {"gdi32.dll", "RectVisible"},
    {"gdi32.dll", "Rectangle"},
    {"gdi32.dll", "RestoreDC"},
    {"gdi32.dll", "SaveDC"},
    {"gdi32.dll", "ScaleViewportExtEx"},
    {"gdi32.dll", "ScaleWindowExtEx"},
    {"gdi32.dll", "SelectObject"},
    {"gdi32.dll", "SelectPalette"},
    {"gdi32.dll", "SetAbortProc"},
    {"gdi32.dll", "SetBkColor"},
    {"gdi32.dll", "SetBkMode"},
    {"gdi32.dll", "SetBoundsRect"},
    {"gdi32.dll", "SetMapMode"},
    {"gdi32.dll", "SetPixelV"},
    {"gdi32.dll", "SetROP2"},
    {"gdi32.dll", "SetStretchBltMode"},
    {"gdi32.dll", "SetTextAlign"},
    {"gdi32.dll", "SetTextColor"},
    {"gdi32.dll", "SetViewportExtEx"},
    {"gdi32.dll", "SetViewportOrgEx"},
    {"gdi32.dll", "SetWindowExtEx"},
    {"gdi32.dll", "SetWindowOrgEx"},
    {"gdi32.dll", "StartDocA"},
    {"gdi32.dll", "StartPage"},
    {"gdi32.dll", "StretchDIBits"},
    {"gdi32.dll", "TextOutA"},
    {"kernel32.dll", "AllocConsole"},
    {"kernel32.dll", "CloseHandle"},
    {"kernel32.dll", "CompareStringA"},
    {"kernel32.dll", "CompareStringW"},
    {"kernel32.dll", "CopyFileA"},
    {"kernel32.dll", "CreateDirectoryA"},
    {"kernel32.dll", "CreateFileA"},
    {"kernel32.dll", "DeleteCriticalSection"},
    {"kernel32.dll", "DeleteFileA"},
    {"kernel32.dll", "DuplicateHandle"},
    {"kernel32.dll", "EnterCriticalSection"},
    {"kernel32.dll", "ExitProcess"},
    {"kernel32.dll", "FileTimeToLocalFileTime"},
    {"kernel32.dll", "FileTimeToSystemTime"},
    {"kernel32.dll", "SystemTimeToFileTime"},
    {"kernel32.dll", "FillConsoleOutputAttribute"},
    {"kernel32.dll", "FillConsoleOutputCharacterA"},
    {"kernel32.dll", "WriteConsoleOutputAttribute"},
    {"kernel32.dll", "FindClose"},
    {"kernel32.dll", "FindFirstFileA"},
    {"kernel32.dll", "FindNextFileA"},
    {"kernel32.dll", "FindResourceA"},
    {"kernel32.dll", "FlushConsoleInputBuffer"},
    {"kernel32.dll", "FlushFileBuffers"},
    {"kernel32.dll", "FormatMessageA"},
    {"kernel32.dll", "FreeConsole"},
    {"kernel32.dll", "FreeEnvironmentStringsA"},
    {"kernel32.dll", "FreeEnvironmentStringsW"},
    {"kernel32.dll", "FreeLibrary"},
    {"kernel32.dll", "GetACP"},
    {"kernel32.dll", "GetCPInfo"},
    {"kernel32.dll", "GetCommandLineA"},
    {"kernel32.dll", "GetConsoleScreenBufferInfo"},
    {"kernel32.dll", "GetConsoleTitleA"},
    {"kernel32.dll", "GetCurrentDirectoryA"},
    {"kernel32.dll", "GetCurrentProcess"},
    {"kernel32.dll", "GetCurrentProcessId"},
    {"kernel32.dll", "GetCurrentThread"},
    {"kernel32.dll", "GetCurrentThreadId"},
    {"kernel32.dll", "GetDateFormatA"},
    {"kernel32.dll", "GetDriveTypeA"},
    {"kernel32.dll", "GetEnvironmentStrings"},
    {"kernel32.dll", "GetEnvironmentStringsW"},
    {"kernel32.dll", "GetFileAttributesA"},
    {"kernel32.dll", "OpenFile"},
    {"kernel32.dll", "GetFileSize"},
    {"kernel32.dll", "GetFileTime"},
    {"kernel32.dll", "GetFileType"},
    {"kernel32.dll", "GetFullPathNameA"},
    {"kernel32.dll", "GetLastError"},
    {"kernel32.dll", "GetLocalTime"},
    {"kernel32.dll", "GetLocaleInfoA"},
    {"kernel32.dll", "GetLocaleInfoW"},
    {"kernel32.dll", "EnumSystemLocalesW"},
    {"kernel32.dll", "GetModuleFileNameA"},
    {"kernel32.dll", "GetModuleHandleA"},
    {"kernel32.dll", "GetOEMCP"},
    {"kernel32.dll", "GetProcAddress"},
    {"kernel32.dll", "GetProcessVersion"},
    {"kernel32.dll", "K32EnumProcesses"},
    {"kernel32.dll", "K32EnumProcessModules"},
    {"kernel32.dll", "K32GetModuleBaseNameA"},
    {"kernel32.dll", "K32GetModuleBaseNameW"},
    {"kernel32.dll", "K32GetModuleFileNameExA"},
    {"kernel32.dll", "K32GetModuleFileNameExW"},
    {"kernel32.dll", "GetStartupInfoA"},
    {"kernel32.dll", "GetStdHandle"},
    {"kernel32.dll", "GetStringTypeA"},
    {"kernel32.dll", "GetStringTypeW"},
    {"kernel32.dll", "GetSystemDefaultUILanguage"},
    {"kernel32.dll", "GetSystemTime"},
    {"kernel32.dll", "GetTempPath2W"},
    {"kernel32.dll", "GetThreadLocale"},
    {"kernel32.dll", "GetThreadPreferredUILanguages"},
    {"kernel32.dll", "GetThreadUILanguage"},
    {"kernel32.dll", "GetTickCount"},
    {"kernel32.dll", "GetTimeZoneInformation"},
    {"kernel32.dll", "GetUserDefaultUILanguage"},
    {"kernel32.dll", "GetVersion"},
    {"kernel32.dll", "GetVersionExA"},
    {"kernel32.dll", "VerSetConditionMask"},
    {"kernel32.dll", "VerifyVersionInfoA"},
    {"kernel32.dll", "VerifyVersionInfoW"},
    {"kernel32.dll", "GetVolumeInformationA"},
    {"kernel32.dll", "GlobalAddAtomA"},
    {"kernel32.dll", "GlobalAlloc"},
    {"kernel32.dll", "GlobalDeleteAtom"},
    {"kernel32.dll", "GlobalFlags"},
    {"kernel32.dll", "GlobalFree"},
    {"kernel32.dll", "GlobalGetAtomNameA"},
    {"kernel32.dll", "GlobalHandle"},
    {"kernel32.dll", "GlobalLock"},
    {"kernel32.dll", "GlobalReAlloc"},
    {"kernel32.dll", "GlobalUnlock"},
    {"kernel32.dll", "HeapAlloc"},
    {"kernel32.dll", "HeapCreate"},
    {"kernel32.dll", "HeapDestroy"},
    {"kernel32.dll", "HeapFree"},
    {"kernel32.dll", "HeapReAlloc"},
    {"kernel32.dll", "HeapSize"},
    {"kernel32.dll", "InitializeCriticalSection"},
    {"kernel32.dll", "InterlockedDecrement"},
    {"kernel32.dll", "InterlockedIncrement"},
    {"kernel32.dll", "IsBadCodePtr"},
    {"kernel32.dll", "IsBadReadPtr"},
    {"kernel32.dll", "IsBadWritePtr"},
    {"kernel32.dll", "IsValidLocale"},
    {"kernel32.dll", "IsWow64Process"},
    {"kernel32.dll", "LCMapStringA"},
    {"kernel32.dll", "LCMapStringW"},
    {"kernel32.dll", "LeaveCriticalSection"},
    {"kernel32.dll", "LoadLibraryA"},
    {"kernel32.dll", "LoadResource"},
    {"kernel32.dll", "BeginUpdateResourceA"},
    {"kernel32.dll", "BeginUpdateResourceW"},
    {"kernel32.dll", "UpdateResourceA"},
    {"kernel32.dll", "UpdateResourceW"},
    {"kernel32.dll", "EndUpdateResourceA"},
    {"kernel32.dll", "EndUpdateResourceW"},
    {"kernel32.dll", "LocalAlloc"},
    {"kernel32.dll", "LocalFree"},
    {"kernel32.dll", "LocalLock"},
    {"kernel32.dll", "LocalReAlloc"},
    {"kernel32.dll", "LocalUnlock"},
    {"kernel32.dll", "LockFile"},
    {"kernel32.dll", "LockResource"},
    {"kernel32.dll", "MulDiv"},
    {"kernel32.dll", "MultiByteToWideChar"},
    {"kernel32.dll", "PeekConsoleInputA"},
    {"kernel32.dll", "RaiseException"},
    {"kernel32.dll", "ReadConsoleInputA"},
    {"kernel32.dll", "ReadConsoleInputW"},
    {"kernel32.dll", "ReadFile"},
    {"kernel32.dll", "RemoveDirectoryA"},
    {"kernel32.dll", "RtlUnwind"},
    {"kernel32.dll", "SetConsoleCtrlHandler"},
    {"kernel32.dll", "SetConsoleCursorPosition"},
    {"kernel32.dll", "SetConsoleTextAttribute"},
    {"kernel32.dll", "SetConsoleTitleA"},
    {"kernel32.dll", "SetEndOfFile"},
    {"kernel32.dll", "SetEnvironmentVariableA"},
    {"kernel32.dll", "SetErrorMode"},
    {"kernel32.dll", "SetFilePointer"},
    {"kernel32.dll", "SetHandleCount"},
    {"kernel32.dll", "SetLastError"},
    {"kernel32.dll", "SetStdHandle"},
    {"kernel32.dll", "SetUnhandledExceptionFilter"},
    {"kernel32.dll", "SizeofResource"},
    {"kernel32.dll", "Sleep"},
    {"kernel32.dll", "TerminateProcess"},
    {"kernel32.dll", "TlsAlloc"},
    {"kernel32.dll", "TlsGetValue"},
    {"kernel32.dll", "TlsSetValue"},
    {"kernel32.dll", "UnhandledExceptionFilter"},
    {"kernel32.dll", "UnlockFile"},
    {"kernel32.dll", "VirtualAlloc"},
    {"kernel32.dll", "VirtualFree"},
    {"kernel32.dll", "WideCharToMultiByte"},
    {"kernel32.dll", "WriteConsoleA"},
    {"kernel32.dll", "WriteFile"},
    {"kernel32.dll", "WritePrivateProfileStringA"},
    {"kernel32.dll", "WritePrivateProfileStringW"},
    {"kernel32.dll", "lstrcatA"},
    {"kernel32.dll", "lstrcmpA"},
    {"kernel32.dll", "lstrcmpiA"},
    {"kernel32.dll", "lstrcpyA"},
    {"kernel32.dll", "lstrcpynA"},
    {"kernel32.dll", "lstrlenA"},
    {"ole32.dll", "CLSIDFromProgID"},
    {"ole32.dll", "CLSIDFromString"},
    {"ole32.dll", "IIDFromString"},
    {"ole32.dll", "StringFromCLSID"},
    {"ole32.dll", "ProgIDFromCLSID"},
    {"ole32.dll", "StringFromGUID2"},
    {"ole32.dll", "StringFromIID"},
    {"ole32.dll", "CoCreateInstance"},
    {"ole32.dll", "CoMarshalInterThreadInterfaceInStream"},
    {"ole32.dll", "CoGetInterfaceAndReleaseStream"},
    {"ole32.dll", "CoFreeUnusedLibraries"},
    {"ole32.dll", "CoGetClassObject"},
    {"ole32.dll", "CoGetPSClsid"},
    {"ole32.dll", "CoInitializeSecurity"},
    {"ole32.dll", "CoRegisterClassObject"},
    {"ole32.dll", "CoRegisterMessageFilter"},
    {"ole32.dll", "CoRegisterPSClsid"},
    {"ole32.dll", "CoRevokeClassObject"},
    {"ole32.dll", "CoTaskMemAlloc"},
    {"ole32.dll", "CoTaskMemFree"},
    {"ole32.dll", "CreateILockBytesOnHGlobal"},
    {"ole32.dll", "CreateStreamOnHGlobal"},
    {"ole32.dll", "GetHGlobalFromStream"},
    {"ole32.dll", "OleFlushClipboard"},
    {"ole32.dll", "OleInitialize"},
    {"ole32.dll", "OleIsCurrentClipboard"},
    {"ole32.dll", "OleUninitialize"},
    {"ole32.dll", "StgCreateDocfileOnILockBytes"},
    {"ole32.dll", "StgCreateDocfile"},
    {"ole32.dll", "StgOpenStorage"},
    {"ole32.dll", "StgOpenStorageOnILockBytes"},
    {"oleaut32.dll", "OleCreateFontIndirect"},
    {"oleaut32.dll", "OleLoadPicture"},
    {"oleaut32.dll", "SafeArrayAccessData"},
    {"oleaut32.dll", "SafeArrayCreate"},
    {"oleaut32.dll", "SafeArrayGetDim"},
    {"oleaut32.dll", "SafeArrayGetElemsize"},
    {"oleaut32.dll", "SafeArrayGetLBound"},
    {"oleaut32.dll", "SafeArrayGetUBound"},
    {"oleaut32.dll", "SafeArrayUnaccessData"},
    {"oleaut32.dll", "SysAllocString"},
    {"oleaut32.dll", "SysAllocStringByteLen"},
    {"oleaut32.dll", "SysAllocStringLen"},
    {"psapi.dll", "EnumProcesses"},
    {"psapi.dll", "EnumProcessModules"},
    {"psapi.dll", "GetModuleBaseNameA"},
    {"psapi.dll", "GetModuleBaseNameW"},
    {"psapi.dll", "GetModuleFileNameExA"},
    {"psapi.dll", "GetModuleFileNameExW"},
    {"oleaut32.dll", "SysFreeString"},
    {"oleaut32.dll", "SysStringLen"},
    {"oleaut32.dll", "VariantChangeType"},
    {"oleaut32.dll", "DispGetParam"},
    {"oleaut32.dll", "SetErrorInfo"},
    {"oleaut32.dll", "CreateErrorInfo"},
    {"oleaut32.dll", "VariantClear"},
    {"oleaut32.dll", "VariantCopy"},
    {"oleaut32.dll", "VariantInit"},
    {"shell32.dll", "DragFinish"},
    {"shell32.dll", "DragQueryFileA"},
    {"shell32.dll", "ShellExecuteA"},
    {"shell32.dll", "ShellExecuteExA"},
    {"shell32.dll", "SHGetFolderPathA"},
    {"shell32.dll", "DragAcceptFiles"},
    {"shell32.dll", "SHGetFolderPathW"},
    {"shell32.dll", "SHChangeNotify"},
    {"shell32.dll", "SHGetKnownFolderPath"},
    {"mpr.dll", "WNetGetUserA"},
    {"mpr.dll", "WNetGetUserW"},
    {"setupapi.dll", "SetupOpenInfFileA"},
    {"setupapi.dll", "SetupOpenAppendInfFileA"},
    {"setupapi.dll", "SetupCloseInfFile"},
    {"setupapi.dll", "SetupFindFirstLineA"},
    {"setupapi.dll", "SetupFindNextLine"},
    {"setupapi.dll", "SetupGetLineCountA"},
    {"setupapi.dll", "SetupGetStringFieldA"},
    {"setupapi.dll", "SetupGetLineTextA"},
    {"setupapi.dll", "SetupSetDirectoryIdA"},
    {"setupapi.dll", "SetupGetLineByIndexA"},
    {"setupapi.dll", "SetupInitDefaultQueueCallback"},
    {"setupapi.dll", "SetupInitDefaultQueueCallbackEx"},
    {"setupapi.dll", "SetupTermDefaultQueueCallback"},
    {"setupapi.dll", "SetupDefaultQueueCallbackA"},
    {"setupapi.dll", "SetupOpenFileQueue"},
    {"setupapi.dll", "SetupCloseFileQueue"},
    {"setupapi.dll", "SetupQueueCopyA"},
    {"setupapi.dll", "SetupInstallFilesFromInfSectionA"},
    {"setupapi.dll", "SetupInstallFromInfSectionA"},
    {"setupapi.dll", "SetupCommitFileQueueA"},
    {"user32.dll", "AdjustWindowRectEx"},
    {"user32.dll", "AppendMenuA"},
    {"user32.dll", "BeginDeferWindowPos"},
    {"user32.dll", "BeginPaint"},
    {"user32.dll", "BringWindowToTop"},
    {"user32.dll", "CallNextHookEx"},
    {"user32.dll", "CallWindowProcA"},
    {"user32.dll", "CharNextA"},
    {"user32.dll", "CharPrevA"},
    {"user32.dll", "CharPrevW"},
    {"user32.dll", "CharUpperA"},
    {"user32.dll", "CheckMenuItem"},
    {"user32.dll", "ClientToScreen"},
    {"user32.dll", "CloseClipboard"},
    {"user32.dll", "CloseWindowStation"},
    {"user32.dll", "CopyAcceleratorTableA"},
    {"user32.dll", "CopyRect"},
    {"user32.dll", "CreateDialogIndirectParamA"},
    {"user32.dll", "CreateMenu"},
    {"user32.dll", "CreatePopupMenu"},
    {"user32.dll", "CreateWindowExA"},
    {"user32.dll", "DdeCreateStringHandleA"},
    {"user32.dll", "DdeCreateStringHandleW"},
    {"user32.dll", "DdeInitializeA"},
    {"user32.dll", "DdeInitializeW"},
    {"user32.dll", "DdeUninitialize"},
    {"user32.dll", "DefFrameProcA"},
    {"user32.dll", "DefMDIChildProcA"},
    {"user32.dll", "DefWindowProcA"},
    {"user32.dll", "DeferWindowPos"},
    {"user32.dll", "DestroyCursor"},
    {"user32.dll", "DestroyIcon"},
    {"user32.dll", "DestroyMenu"},
    {"user32.dll", "DestroyWindow"},
    {"user32.dll", "DispatchMessageA"},
    {"user32.dll", "DrawFrameControl"},
    {"user32.dll", "DrawIcon"},
    {"user32.dll", "DrawMenuBar"},
    {"user32.dll", "DrawStateA"},
    {"user32.dll", "DrawTextA"},
    {"user32.dll", "EnableMenuItem"},
    {"user32.dll", "EnableWindow"},
    {"user32.dll", "EndDeferWindowPos"},
    {"user32.dll", "EndDialog"},
    {"user32.dll", "EndPaint"},
    {"user32.dll", "EnumClipboardFormats"},
    {"user32.dll", "EqualRect"},
    {"user32.dll", "FindWindowA"},
    {"user32.dll", "GetActiveWindow"},
    {"user32.dll", "GetAsyncKeyState"},
    {"user32.dll", "GetCapture"},
    {"user32.dll", "GetCaretPos"},
    {"user32.dll", "GetClassInfoA"},
    {"user32.dll", "GetClassNameA"},
    {"user32.dll", "GetClientRect"},
    {"user32.dll", "GetCursorPos"},
    {"user32.dll", "GetDC"},
    {"user32.dll", "GetDesktopWindow"},
    {"user32.dll", "GetDialogBaseUnits"},
    {"user32.dll", "GetDlgCtrlID"},
    {"user32.dll", "GetDlgItem"},
    {"user32.dll", "GetDlgItemInt"},
    {"user32.dll", "GetFocus"},
    {"user32.dll", "GetForegroundWindow"},
    {"user32.dll", "GetKeyState"},
    {"user32.dll", "GetLastActivePopup"},
    {"user32.dll", "GetMenu"},
    {"user32.dll", "GetMenuCheckMarkDimensions"},
    {"user32.dll", "GetMenuItemCount"},
    {"user32.dll", "GetMenuItemID"},
    {"user32.dll", "GetMenuState"},
    {"user32.dll", "GetMessageA"},
    {"user32.dll", "GetMessagePos"},
    {"user32.dll", "GetMessageTime"},
    {"user32.dll", "GetNextDlgGroupItem"},
    {"user32.dll", "GetNextDlgTabItem"},
    {"user32.dll", "GetParent"},
    {"user32.dll", "GetProcessWindowStation"},
    {"user32.dll", "GetPropA"},
    {"user32.dll", "GetScrollPos"},
    {"user32.dll", "GetScrollRange"},
    {"user32.dll", "GetSubMenu"},
    {"user32.dll", "GetSysColor"},
    {"user32.dll", "GetSysColorBrush"},
    {"user32.dll", "GetSystemMetrics"},
    {"user32.dll", "GetTabbedTextExtentA"},
    {"user32.dll", "GetTopWindow"},
    {"user32.dll", "GetUpdateRect"},
    {"user32.dll", "GetWindow"},
    {"user32.dll", "GetWindowStation"},
    {"user32.dll", "GetWindowDC"},
    {"user32.dll", "GetWindowLongA"},
    {"user32.dll", "GetWindowRect"},
    {"user32.dll", "GetWindowTextA"},
    {"user32.dll", "GetWindowTextLengthA"},
    {"user32.dll", "GrayStringA"},
    {"user32.dll", "InflateRect"},
    {"user32.dll", "InsertMenuA"},
    {"user32.dll", "IntersectRect"},
    {"user32.dll", "InvalidateRect"},
    {"user32.dll", "IsChild"},
    {"user32.dll", "IsClipboardFormatAvailable"},
    {"user32.dll", "IsDialogMessageA"},
    {"user32.dll", "IsIconic"},
    {"user32.dll", "IsRectEmpty"},
    {"user32.dll", "IsWindow"},
    {"user32.dll", "IsWindowEnabled"},
    {"user32.dll", "IsWindowVisible"},
    {"user32.dll", "KillTimer"},
    {"user32.dll", "LoadAcceleratorsA"},
    {"user32.dll", "LoadBitmapA"},
    {"user32.dll", "LoadBitmapW"},
    {"user32.dll", "LoadCursorA"},
    {"user32.dll", "LoadIconA"},
    {"user32.dll", "LoadImageA"},
    {"user32.dll", "LoadMenuA"},
    {"user32.dll", "LoadStringA"},
    {"user32.dll", "MapDialogRect"},
    {"user32.dll", "MapWindowPoints"},
    {"user32.dll", "MessageBeep"},
    {"user32.dll", "MessageBoxA"},
    {"user32.dll", "ModifyMenuA"},
    {"user32.dll", "MoveWindow"},
    {"user32.dll", "OffsetRect"},
    {"user32.dll", "OpenClipboard"},
    {"user32.dll", "MsgWaitForMultipleObjects"},
    {"user32.dll", "PeekMessageA"},
    {"user32.dll", "PostMessageA"},
    {"user32.dll", "PostQuitMessage"},
    {"user32.dll", "PostThreadMessageA"},
    {"user32.dll", "PtInRect"},
    {"user32.dll", "RedrawWindow"},
    {"user32.dll", "RegisterClassA"},
    {"user32.dll", "RegisterClipboardFormatA"},
    {"user32.dll", "RegisterWindowMessageA"},
    {"user32.dll", "ReleaseCapture"},
    {"user32.dll", "ReleaseDC"},
    {"user32.dll", "RemoveMenu"},
    {"user32.dll", "RemovePropA"},
    {"user32.dll", "ReuseDDElParam"},
    {"user32.dll", "ScreenToClient"},
    {"user32.dll", "ScrollWindow"},
    {"user32.dll", "SendDlgItemMessageA"},
    {"user32.dll", "SendMessageA"},
    {"user32.dll", "SetActiveWindow"},
    {"user32.dll", "SetCursor"},
    {"user32.dll", "SetDlgItemTextA"},
    {"user32.dll", "SetFocus"},
    {"user32.dll", "SetForegroundWindow"},
    {"user32.dll", "SetMenu"},
    {"user32.dll", "SetMenuItemBitmaps"},
    {"user32.dll", "SetPropA"},
    {"user32.dll", "SetRect"},
    {"user32.dll", "SetRectEmpty"},
    {"user32.dll", "SetScrollInfo"},
    {"user32.dll", "SetScrollPos"},
    {"user32.dll", "SetScrollRange"},
    {"user32.dll", "SetTimer"},
    {"user32.dll", "SetWindowLongA"},
    {"user32.dll", "SetWindowPos"},
    {"user32.dll", "SetWindowTextA"},
    {"user32.dll", "SetWindowsHookExA"},
    {"user32.dll", "ShowOwnedPopups"},
    {"user32.dll", "ShowScrollBar"},
    {"user32.dll", "ShowWindow"},
    {"user32.dll", "SystemParametersInfoA"},
    {"user32.dll", "TabbedTextOutA"},
    {"user32.dll", "TrackPopupMenu"},
    {"user32.dll", "TranslateAcceleratorA"},
    {"user32.dll", "TranslateMessage"},
    {"user32.dll", "UnhookWindowsHookEx"},
    {"user32.dll", "UnpackDDElParam"},
    {"user32.dll", "UpdateWindow"},
    {"user32.dll", "ValidateRect"},
    {"user32.dll", "ValidateRgn"},
    {"user32.dll", "WaitMessage"},
    {"user32.dll", "WinHelpA"},
    {"user32.dll", "WindowFromPoint"},
    {"user32.dll", "wsprintfA"},
    {"winmm.dll", "PlaySoundA"},
    {"winmm.dll", "mixerGetNumDevs"},
    {"winmm.dll", "mixerOpen"},
    {"winmm.dll", "timeBeginPeriod"},
    {"winmm.dll", "timeEndPeriod"},
    {"msacm32.dll", "acmStreamOpen"},
    {"imm32.dll", "ImmAssociateContext"},
    {"winspool.drv", "ClosePrinter"},
    {"winspool.drv", "DocumentPropertiesA"},
    {"winspool.drv", "EndDocPrinter"},
    {"winspool.drv", "EndPagePrinter"},
    {"winspool.drv", "OpenPrinterA"},
    {"winspool.drv", "StartDocPrinterA"},
    {"winspool.drv", "StartPagePrinter"},
    {"winspool.drv", "WritePrinter"},

/* UnPackMe RLPack 1.21 (Unpackme5) Delphi stub EAT hash-walk surface. */
    {"gdi32.dll", "CopyEnhMetaFileA"},
    {"gdi32.dll", "CreateBrushIndirect"},
    {"gdi32.dll", "CreateDIBSection"},
    {"gdi32.dll", "CreateHalftonePalette"},
    {"gdi32.dll", "CreatePalette"},
    {"gdi32.dll", "ExtCreateRegion"},
    {"gdi32.dll", "GdiFlush"},
    {"gdi32.dll", "GetBrushOrgEx"},
    {"gdi32.dll", "GetDCOrgEx"},
    {"gdi32.dll", "GetEnhMetaFileBits"},
    {"gdi32.dll", "GetEnhMetaFileHeader"},
    {"gdi32.dll", "GetEnhMetaFilePaletteEntries"},
    {"gdi32.dll", "GetPaletteEntries"},
    {"gdi32.dll", "GetSystemPaletteEntries"},
    {"gdi32.dll", "GetTextExtentPoint32A"},
    {"gdi32.dll", "GetTextExtentPoint32W"},
    {"gdi32.dll", "GetViewportOrgEx"},
    {"gdi32.dll", "GetWinMetaFileBits"},
    {"gdi32.dll", "GetWindowOrgEx"},
    {"gdi32.dll", "MaskBlt"},
    {"gdi32.dll", "Polygon"},
    {"gdi32.dll", "Polyline"},
    {"gdi32.dll", "RoundRect"},
    {"gdi32.dll", "SelectClipRgn"},
    {"gdi32.dll", "SetBrushOrgEx"},
    {"gdi32.dll", "SetDIBColorTable"},
    {"gdi32.dll", "SetEnhMetaFileBits"},
    {"gdi32.dll", "SetPixel"},
    {"gdi32.dll", "SetWinMetaFileBits"},
    {"kernel32.dll", "GetDiskFreeSpaceA"},
    {"kernel32.dll", "GetDiskFreeSpaceW"},
    {"kernel32.dll", "GetLogicalDrives"},
    {"kernel32.dll", "GetLogicalDriveStringsA"},
    {"kernel32.dll", "GetLogicalDriveStringsW"},
    {"kernel32.dll", "GetStringTypeExA"},
    {"kernel32.dll", "InterlockedExchange"},
    {"user32.dll", "ActivateKeyboardLayout"},
    {"user32.dll", "CopyImage"},
    {"user32.dll", "DeleteMenu"},
    {"user32.dll", "DrawEdge"},
    {"user32.dll", "DrawFocusRect"},
    {"user32.dll", "DrawIconEx"},
    {"user32.dll", "DrawTextW"},
    {"user32.dll", "EmptyClipboard"},
    {"user32.dll", "EnableScrollBar"},
    {"user32.dll", "EnumThreadWindows"},
    {"user32.dll", "FillRect"},
    {"user32.dll", "FindWindowExA"},
    {"user32.dll", "FrameRect"},
    {"user32.dll", "GetCursor"},
    {"user32.dll", "GetDCEx"},
    {"user32.dll", "GetDoubleClickTime"},
    {"user32.dll", "GetIconInfo"},
    {"user32.dll", "GetKeyNameTextA"},
    {"user32.dll", "GetKeyboardLayoutList"},
    {"user32.dll", "GetKeyboardState"},
    {"user32.dll", "GetMenuItemInfoA"},
    {"user32.dll", "GetMenuStringA"},
    {"user32.dll", "GetScrollInfo"},
    {"user32.dll", "GetSystemMenu"},
    {"user32.dll", "GetWindowPlacement"},
    {"user32.dll", "GetWindowTextLengthW"},
    {"user32.dll", "InsertMenuItemA"},
    {"user32.dll", "IsZoomed"},
    {"user32.dll", "LoadKeyboardLayoutA"},
    {"user32.dll", "MapVirtualKeyA"},
    {"user32.dll", "NotifyWinEvent"},
    {"user32.dll", "SetCapture"},
    {"user32.dll", "SetMenuItemInfoA"},
    {"user32.dll", "SetParent"},
    {"user32.dll", "SetWindowPlacement"},
    {"user32.dll", "SetWindowRgn"},
    {"user32.dll", "ShowCursor"},
    {"user32.dll", "TranslateMDISysAccel"},

/* UnPackMe RLPack 1.21 (CRT-linked stub) EAT hash-walk surface. */
    {"kernel32.dll", "GlobalSize"},
    {"kernel32.dll", "lstrcatW"},
    {"kernel32.dll", "lstrcmpW"},
    {"kernel32.dll", "lstrcpyW"},
    {"kernel32.dll", "GetProfileStringW"},
    {"kernel32.dll", "GetProfileStringA"},
    {"kernel32.dll", "GetProfileIntW"},
    {"kernel32.dll", "GlobalCompact"},
    {"kernel32.dll", "WriteProfileStringW"},
    {"user32.dll", "TranslateAcceleratorW"},
    {"user32.dll", "SetDlgItemInt"},
    {"user32.dll", "CheckMenuRadioItem"},
    {"user32.dll", "HideCaret"},
    {"user32.dll", "CreateDialogParamA"},
    {"user32.dll", "CreateDialogParamW"},
    {"user32.dll", "CheckDlgButton"},
    {"user32.dll", "IsDlgButtonChecked"},
    {"user32.dll", "LoadAcceleratorsW"},
    {"user32.dll", "WinHelpW"},
    {"user32.dll", "SetProcessDefaultLayout"},
    {"user32.dll", "LoadMenuW"},
    {"user32.dll", "CheckRadioButton"},
    {"user32.dll", "TrackPopupMenuEx"},
    {"user32.dll", "ChildWindowFromPoint"},
    {"user32.dll", "LoadCursorW"},
    {"user32.dll", "GetProcessDefaultLayout"},
    {"user32.dll", "IsDialogMessageW"},
};
static int win_profile_module_equal(const char *module, const char *canonical)
{
    const char *base = module, *at;
    char normalized[48];
    size_t length;
    if (!module) return 0;
    for (at = module; *at; ++at)
        if (*at == '/' || *at == '\\') base = at + 1;
    if (!win_copy(normalized, sizeof(normalized), base)) return 0;
    if (!strchr(normalized, '.')) {
        length = strlen(normalized);
        if (length + 5u > sizeof(normalized)) return 0;
        memcpy(normalized + length, ".dll", 5u);
    }
    return win_equal(normalized, canonical);
}
static const win_catalogue_export *win_catalogue_export_of(const char *name)
{
    size_t i;
    if (!name) return NULL;
    for (i = 0u; i < sizeof(win_catalogue_exports) / sizeof(win_catalogue_exports[0]); ++i)
        if (!strcmp(name, win_catalogue_exports[i].name)) return &win_catalogue_exports[i];
    return NULL;
}
static int win_catalogue_module(const char *module)
{
    size_t i;
    if (!module) return 0;
    for (i = 0u; i < sizeof(win_catalogue_exports) / sizeof(win_catalogue_exports[0]); ++i)
        if (win_profile_module_equal(module, win_catalogue_exports[i].module)) return 1;
    return win_profile_module_equal(module, "kernelbase.dll") || win_prefix(module, "api-ms-win-core-");
}
static int win_catalogue_case_mismatch(const char *name)
{
    size_t i;
    int folded = 0;
    if (!name) return 1;
    for (i = 0u; i < sizeof(win_catalogue_exports) / sizeof(win_catalogue_exports[0]); ++i) {
        const char *canonical = win_catalogue_exports[i].name;
        if (!strcmp(name, canonical)) return 0;
        if (win_equal(name, canonical)) folded = 1;
    }
    for (i = 0u; i < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++i) {
        const char *canonical = win_explicit_exports[i].name;
        if (!canonical) continue;
        if (!strcmp(name, canonical)) return 0;
        if (win_equal(name, canonical)) folded = 1;
    }
#define WIN_CATALOGUE_CASE(array)                               \
    for (i = 0u; i < sizeof(array) / sizeof((array)[0]); ++i) { \
        if (!strcmp(name, (array)[i])) return 0;                \
        if (win_equal(name, (array)[i])) folded = 1;            \
    }
    WIN_CATALOGUE_CASE(win_export_names)
    WIN_CATALOGUE_CASE(win_extra_export_names)
    WIN_CATALOGUE_CASE(win_crt_names)
#undef WIN_CATALOGUE_CASE
    return folded;
}
static int win_explicit_module(const char *module)
{
    size_t i;
    if (win_catalogue_module(module)) return 1;
    for (i = 0u; i < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++i)
        if (win_profile_module_equal(module, win_explicit_exports[i].module)) return 1;
    return 0;
}
static int win_ordinal_export_module(const char *module)
{
    /* Real libraries whose exports are ordinal-addressed by callers.
     * MFC42/MFC42U are the canonical case; keep the list explicit so generic
     * modeled DLLs (psapi etc.) stay named-only per generic_ordinal_case. */
    static const char *const modules[] = {"mfc42.dll", "mfc42u.dll"};
    size_t i;
    for (i = 0u; i < sizeof(modules) / sizeof(modules[0]); ++i)
        if (win_profile_module_equal(module, modules[i])) return 1;
    return 0;
}

static int win_strict_exports_module(const char *module)
{
    size_t i;
    for (i = 0u; i < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++i)
        if (win_profile_module_equal(module, win_explicit_exports[i].module) && win_explicit_exports[i].strict_module) return 1;
    return 0;
}
static const win_export_spec *win_explicit_export(const char *module, uint16_t ordinal, const char *name)
{
    size_t i;
    for (i = 0u; i < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++i) {
        const win_export_spec *spec = &win_explicit_exports[i];
        if (win_profile_module_equal(module, spec->module) && (name ? spec->name && !strcmp(name, spec->name) : ordinal && ordinal == spec->ordinal)) return spec;
    }
    return NULL;
}
static int win_export_for_module(const char *module, const char *name);
static uint64_t win_resolve_entry(xxemul_windows *process, const char *module, const char *name, const win_export_spec *explicit_export)
{
    size_t i;
    win_api *api;
    uint64_t address;
    int is_crt;
    win_module *mapped = win_find_module(process, module, 0);
    if (mapped == NULL) {
        if (win_loadable_module(process, module)) mapped = win_find_module(process, module, 1);
        else mapped = win_dll_at(process, win_dll_load(process, module, 0u));
    }
    if (mapped == NULL) return 0;
    if (mapped->real) return win_dll_export(process, mapped, name, 0u, explicit_export && !explicit_export->name);
    module = mapped->name;
    if (strcmp(name, "GetProcAddressA") == 0) name = "GetProcAddress";
    if (win_catalogue_case_mismatch(name)) return 0u;
    if (win_catalogue_export_of(name) && !win_export_for_module(module, name)) return 0u;
    if (!explicit_export) explicit_export = win_explicit_export(module, 0u, name);
    if (win_strict_exports_module(module) && !explicit_export) return 0u;
    if (!explicit_export && win_explicit_module(module) && name[0] == '#') return 0u;
    /* Known new names keep their actual DLL ownership; do not create a lazy
     * alias in another modeled module. Real DLL exports were handled above. */
    for (i = 0u; i < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++i)
        if (win_explicit_exports[i].name && !strcmp(name, win_explicit_exports[i].name) && !win_equal(module, win_explicit_exports[i].module)) {
            /* CE's coredll intentionally aggregates existing non-CRT services;
             * retain the callable policy without claiming their NT ordinals. */
            if (!win_equal(module, "coredll.dll")) return 0u;
            explicit_export = &win_explicit_exports[i];
        }
    is_crt = win_crt_api(name) || win_equal(module, "crtdll.dll") || win_suffix(module, "msvcrt.dll") ||
             win_suffix(module, "ucrtbase.dll") || strstr(module, "api-ms-win-crt-") != NULL;
    {
        int crtdll = win_equal(module, "crtdll.dll");
        unsigned data_index;
        for (data_index = 0; data_index < sizeof(win_crt_data_exports) / sizeof(win_crt_data_exports[0]); ++data_index) {
            const char *crtdll_name = win_crt_data_exports[data_index].crtdll_name;
            if (win_equal(name, win_crt_data_exports[data_index].name) || (crtdll && crtdll_name && win_equal(name, crtdll_name))) {
                snprintf(process->data_qualified[data_index], sizeof(process->data_qualified[data_index]), "%s!%s", module, name);
                return win_data_address(process, data_index);
            }
        }
    }
    for (i = 0; i < process->api_count; ++i) {
        if (win_equal(process->apis[i].module, module) && strcmp(process->apis[i].name, name) == 0) return process->apis[i].address;
    }
    if (process->api_count >= WIN_MAX_APIS || mapped->api_count >= WIN_MAX_MODULE_APIS) return 0;
    api = &process->apis[process->api_count];
    /* A failed module construction can roll api_count back to a used slot. */
    memset(api, 0, sizeof(*api));
    if (!win_copy(api->module, sizeof(api->module), module) || !win_copy(api->name, sizeof(api->name), name)) return 0;
    snprintf(api->qualified, sizeof(api->qualified), "%s!%s", api->module, api->name);
    if (explicit_export) {
        api->export_ordinal = win_equal(module, explicit_export->module) ? explicit_export->ordinal : 0u;
        api->export_unnamed = (uint8_t)(explicit_export->name == NULL);
        api->unsupported = explicit_export->unsupported;
    }
    api->argument_count = api->unsupported ? 0u : win_argument_count(name);
    if (win_equal(module, "gdiplus.dll")) {
        if (win_equal(name, "GdipAlloc") || win_equal(name, "GdipFree") || win_equal(name, "GdipDisposeImage") ||
            win_equal(name, "GdiplusShutdown")) api->argument_count = 1u;
        if (win_equal(name, "GdipCreateBitmapFromStream")) api->argument_count = 2u;
        if (win_equal(name, "GdiplusStartup") || win_equal(name, "GdipCreateHBITMAPFromBitmap")) api->argument_count = 3u;
    }
    if (win_equal(module, "oleaut32.dll") && win_equal(name, "GetErrorInfo")) api->argument_count = 2u;
    if (win_equal(module, "rpcrt4.dll")) {
        if (win_equal(name, "UuidCreate") || win_equal(name, "RpcStringFreeW")) api->argument_count = 1u;
        if (win_equal(name, "UuidToStringW")) api->argument_count = 2u;
    }
    if (process->emulator->mode == XXEMUL_MODE_X86_32 && win_equal(name, "WindowFromPoint")) api->argument_count = 2u;
    if (win_word_size(process->emulator) == 4u && win_equal(name, "PtInRect")) api->argument_count = 3u;
    if (process->emulator->mode == XXEMUL_MODE_X86_32 && strcmp(name, "SetFilePointerEx") == 0) api->argument_count = 5u;
    if (process->emulator->mode == XXEMUL_MODE_X86_32 &&
        (win_equal(name, "VerSetConditionMask") || win_equal(name, "VerifyVersionInfoA") || win_equal(name, "VerifyVersionInfoW")))
        api->argument_count = 4u; /* The 64-bit condition mask occupies two stack words. */
    if (process->emulator->mode == XXEMUL_MODE_X86_64 && strcmp(name, "_lseeki64") == 0) api->argument_count = 3u;
    if (process->emulator->mode == XXEMUL_MODE_X86_32 && strcmp(name, "_isnan") == 0) api->argument_count = 2u; /* One double in two stack words. */
    if (process->emulator->mode == XXEMUL_MODE_X86_64 && strcmp(name, "_chsize_s") == 0) api->argument_count = 2u;
    api->caller_cleans = (uint8_t)(is_crt || win_equal(name, "wsprintfA") || win_equal(name, "wsprintfW") || win_equal(module, "cabinet.dll"));
    address = mapped->base + WIN_MODULE_THUNK_RVA + mapped->api_count * WIN_THUNK_STRIDE;
    /* Dispatch is address based; an INT3 byte would falsely trip guest
     * anti-debug checks that inspect the imported function's prologue. */
    if (!win_store(process, address, 1u, 0x90u) || !win_store(process, address + 1u, 1u, 0xc3u)) return 0;
    api->address = address;
    mapped->api_indices[mapped->api_count++] = (uint16_t)process->api_count;
    ++process->api_count;
    if (!mapped->building && !win_module_exports(process, mapped)) {
        --mapped->api_count;
        --process->api_count;
        memset(api, 0, sizeof(*api));
        return 0;
    }
    return address;
}
static uint64_t win_resolve_spec(xxemul_windows *process, const win_export_spec *spec)
{
    char label[16];
    if (!spec) return 0u;
    if (spec->name) return win_resolve_entry(process, spec->module, spec->name, spec);
    snprintf(label, sizeof(label), "#%u", (unsigned)spec->ordinal);
    return win_resolve_entry(process, spec->module, label, spec);
}
static uint64_t win_resolve(xxemul_windows *process, const char *module, const char *name)
{
    if (win_native_required(process, module)) {
        win_module *native = win_native_module(process, module);
        return native ? win_dll_export(process, native, name, 0u, 0) : 0u;
    }
    /* A named lookup of the literal "#8" is not an ordinal selector. */
    win_module *mapped = win_find_module(process, module, 0);
    const char *canonical = mapped ? mapped->name : module;
    if (!mapped || !mapped->real) {
        const win_export_spec *spec = win_explicit_export(canonical, 0u, name);
        if (spec) return win_resolve_spec(process, spec);
        if (win_strict_exports_module(canonical)) return 0u;
    }
    return win_resolve_entry(process, module, name, NULL);
}
static uint64_t win_resolve_ordinal(xxemul_windows *process, const char *module, uint16_t ordinal)
{
    if (win_native_required(process, module)) {
        char label[16];
        win_module *native = win_native_module(process, module);
        if (!native) return 0u;
        snprintf(label, sizeof(label), "#%u", (unsigned)ordinal);
        return win_dll_export(process, native, label, 0u, 1);
    }
    const win_export_spec *spec = win_explicit_export(module, ordinal, NULL);
    win_module *mapped;
    size_t i;
    if (spec) return win_resolve_spec(process, spec);
    if (!ordinal || !win_explicit_module(module)) return 0u;
    mapped = win_find_module(process, module, 0);
    if (!mapped || mapped->real) return 0u;
    /* Non-fixed named exports keep their emitted synthetic profile ordinal;
     * numeric API and EAT lookup agree even in a strict named-only profile.
     * Only committed EAT entries can resolve here; gaps remain unmapped. */
    for (i = 0u; i < mapped->api_count; ++i) {
        const win_api *api = &process->apis[mapped->api_indices[i]];
        if (api->effective_export_ordinal == ordinal) return api->address;
    }
    return 0u;
}
static uint64_t win_resolve_ordinal_label(xxemul_windows *process, const char *module, const char *label)
{
    uint32_t ordinal = 0u;
    const char *at;
    if (!label || label[0] != '#' || !label[1]) return 0u;
    for (at = label + 1; *at; ++at) {
        if (*at < '0' || *at > '9' || ordinal > (UINT16_MAX - (unsigned)(*at - '0')) / 10u) return 0u;
        ordinal = ordinal * 10u + (unsigned)(*at - '0');
    }
    return win_resolve_ordinal(process, module, (uint16_t)ordinal);
}

static const char *win_oleaut32_ordinal_name(uint16_t ordinal)
{
    const win_export_spec *spec = win_explicit_export("oleaut32.dll", ordinal, NULL);
    return spec ? spec->name : NULL;
}

static int win_bind_imports(xxemul_windows *process, const uint8_t *optional, size_t optional_size, int is_64)
{
    uint32_t import_rva, import_size;
    size_t directory_offset = is_64 ? 112u : 96u;
    uint8_t pointer_size = (uint8_t)(is_64 ? 8u : 4u);
    size_t descriptor_index;
    const uint8_t *descriptor;

    if (optional_size < directory_offset + 16u) return 0;
    import_rva = win_le32(optional + directory_offset + 8u);
    import_size = win_le32(optional + directory_offset + 12u);
    if (import_rva == 0u) return 1;
    if (import_rva >= process->image_size) return 0;
    /* The Windows loader follows a terminated descriptor array even when a
     * packer omits the optional directory byte count. Keep the image bound. */
    if (import_size < 20u) import_size = process->image_size - import_rva;
    if (import_size < 20u || import_size > process->image_size || !win_image_rva(process, import_rva, import_size, &descriptor)) return 0;
    for (descriptor_index = 0; descriptor_index + 20u <= import_size; descriptor_index += 20u) {
        const uint8_t *entry = descriptor + descriptor_index;
        uint32_t lookup_rva = win_le32(entry);
        uint32_t module_rva = win_le32(entry + 12u);
        uint32_t iat_rva = win_le32(entry + 16u);
        char module[48];
        size_t symbol_index;
        win_module *dependency;
        const uint8_t *first_slot;
        if (module_rva == 0 || iat_rva == 0) return 1;
        if (module_rva == 0 || iat_rva == 0 || !win_image_string(process, module_rva, module, sizeof(module))) return 0;
        if (lookup_rva == 0) lookup_rva = iat_rva;
        if (!win_image_rva(process, lookup_rva, pointer_size, &first_slot) || !win_image_rva(process, iat_rva, pointer_size, &first_slot)) return 0;
        /* A descriptor declares a DLL dependency even when its first lookup
         * entry is zero. Do not resolve a dummy symbol or write its IAT: an
         * empty descriptor may deliberately share another descriptor's IAT.
         * Reuse the real-DLL importer policy, including native-required names. */
        dependency = win_find_module(process, module, 0);
        /* Existing guests may provide a Cabinet image for the full DLL API. */
        if (!dependency && win_equal(module, "cabinet.dll"))
            dependency = win_dll_at(process, win_dll_load(process, module, 0u));
        if (!dependency) {
            if (win_loadable_module(process, module)) dependency = win_find_module(process, module, 1);
            else dependency = win_dll_at(process, win_dll_load(process, module, 0u));
            /* Some packed images (e.g. MPress 1.07 x64) import DLLs that are
             * neither in the emulated catalogue nor available as real images
             * (MFC80.DLL). The unpacker stub only needs the IAT populated with
             * callable thunks, so synthesize an API-only module for such a
             * dependency instead of failing process creation outright. */
            if (!dependency && !win_native_required(process, module) && !win_equal(module, "cabinet.dll"))
                dependency = win_find_module(process, module, 1);
        }
        if (!dependency) {
            if (win_trace_enabled()) fprintf(stderr, "[xxemul PE loader] could not register import module %s\n", module);
            return 0;
        }
        for (symbol_index = 0; symbol_index < 4096u; ++symbol_index) {
            uint64_t raw, slot_rva, source_rva, address;
            const uint8_t *slot;
            /* The legacy image-string reader reserves a byte in addition to
             * the terminating NUL. This storage accepts4095 selector bytes. */
            char name[4097];
            source_rva = (uint64_t)lookup_rva + symbol_index * pointer_size;
            slot_rva = (uint64_t)iat_rva + symbol_index * pointer_size;
            if (!win_image_rva(process, source_rva, pointer_size, &slot) || !win_image_rva(process, slot_rva, pointer_size, &slot)) return 0;
            slot = process->emulator->region_data + (size_t)source_rva;
            raw = is_64 ? win_le64(slot) : win_le32(slot);
            if (raw == 0) break;
            if (raw & (is_64 ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000))) {
                uint16_t ordinal = (uint16_t)(raw & 0xffffu);
                const char *ord_name = NULL;
                if (win_suffix(module, "oleaut32.dll")) {
                    ord_name = win_oleaut32_ordinal_name(ordinal);
                }
                if (ord_name != NULL) {
                    snprintf(name, sizeof(name), "%s", ord_name);
                } else {
                    snprintf(name, sizeof(name), "#%u", ordinal);
                }
            } else {
                if (raw > UINT32_MAX || !win_image_string(process, raw + 2u, name, sizeof(name))) return 0;
            }
            if (raw & (is_64 ? UINT64_C(0x8000000000000000) : UINT64_C(0x80000000))) {
                win_module *real_module = win_find_module(process, module, 0);
                if ((!real_module || !real_module->real) && win_explicit_module(module)) {
                    address = win_resolve_ordinal(process, module, (uint16_t)(raw & 0xffffu));
                    if (!address || !win_store(process, process->image_base + slot_rva, pointer_size, address)) return 0;
                    continue;
                }
                if (!real_module && !win_loadable_module(process, module)) {
                    real_module = win_dll_at(process, win_dll_load(process, module, 0u));
                    if (!real_module) return 0;
                }
                if (real_module && real_module->real) {
                    char ordinal_name[16];
                    snprintf(ordinal_name, sizeof(ordinal_name), "#%u", (unsigned)(raw & 0xffffu));
                    address = win_dll_export(process, real_module, ordinal_name, 0u, 1);
                } else address = win_resolve(process, module, name);
            } else address = win_resolve(process, module, name);
            if (address == 0 || !win_store(process, process->image_base + slot_rva, pointer_size, address)) {
                if (win_trace_enabled()) fprintf(stderr, "[xxemul PE loader] could not bind %s!%s\n", module, name);
                return 0;
            }
        }
        if (symbol_index == 4096u) return 0;
        if (process->main_dll_slot) {
            if (dependency && dependency->real && !dependency->primary)
                process->modules[process->main_dll_slot - 1u].dependencies |= UINT32_C(1) << (size_t)(dependency - process->modules);
        }
    }
    return 1;
}

#include "xxemul_windows_tls.inc"

static int win_bind_tls(xxemul_windows *process, const uint8_t *optional, size_t optional_size, int is_64)
{
    size_t directory = is_64 ? 112u : 96u;
    uint32_t rva = 0u, size = 0u;
    if (optional_size >= directory + 80u && win_le32(optional + directory - 4u) > 9u) {
        rva = win_le32(optional + directory + 72u);
        size = win_le32(optional + directory + 76u);
    }
    return win_tls_bind_image(process, process->main_dll_slot ? &process->modules[process->main_dll_slot - 1u].tls : &process->main_tls, process->image_base,
                              process->image_size, rva, size, 0u, 1);
}

static int win_primary_dll_register(xxemul_windows *process, const uint8_t *optional, size_t optional_size, int is_64)
{
    uint32_t nt = win_le32(process->emulator->region_data + 0x3cu);
    size_t directory = is_64 ? 112u : 96u, slot = process->module_count, i;
    const char *leaf = process->program_path, *at;
    win_module *module;
    if (!(win_le16(process->emulator->region_data + nt + 22u) & 0x2000u)) return 1;
    if (process->emulator->arch != XXEMUL_ARCH_X86 || slot >= WIN_MAX_MODULES || optional_size < directory + 16u || win_le32(optional + 16u) >= process->image_size ||
        process->dll_generation == UINT32_MAX)
        return 0;
    module = &process->modules[slot];
    memset(module, 0, sizeof(*module));
    for (at = leaf; *at; ++at)
        if (*at == '/' || *at == '\\') leaf = at + 1;
    if (!win_copy(module->name, sizeof(module->name), leaf) || !win_copy(module->file_path, sizeof(module->file_path), process->program_path)) return 0;
    for (i = 0u; module->name[i]; ++i) module->name[i] = (char)tolower((unsigned char)module->name[i]);
#if defined(_WIN32)
    {
        char absolute[2048];
        DWORD length = GetFullPathNameA(process->program_path, sizeof(absolute), absolute, NULL);
        if (length && length < sizeof(absolute)) (void)win_copy(module->file_path, sizeof(module->file_path), absolute);
    }
#else
    {
        char *absolute = realpath(process->program_path, NULL);
        if (absolute) {
            int copied = win_copy(module->file_path, sizeof(module->file_path), absolute);
            free(absolute);
            if (!copied) return 0;
        }
    }
#endif
    module->base = process->image_base;
    module->image_size = process->image_size;
    module->generation = ++process->dll_generation;
    module->references = 1u;
    module->entry_rva = win_le32(optional + 16u);
    module->export_rva = win_le32(optional + directory);
    module->export_size = win_le32(optional + directory + 4u);
    module->resource_rva = process->resource_rva;
    module->resource_size = process->resource_size;
    module->real = module->live = module->primary = 1u;
    ++process->module_count;
    process->main_dll_slot = (uint8_t)(slot + 1u);
    return win_loader_lists(process);
}

static int win_set_guest_program_path(xxemul_windows *process)
{
    char root[2048], full[2048];
    char *path = process->guest_program_path;
    const char *relative = process->program_path, *at;
    size_t length;
    /* A caller may provide the primary image beside a separate guest root.
     * Keep its established root-level alias in that case. */
    for (at = relative; *at; ++at)
        if (*at == '/' || *at == '\\') relative = at + 1u;
    if (win_working_root(process, root, sizeof(root)) && win_host_full_path(process->program_path, full, sizeof(full))) {
        size_t root_length = strlen(root);
        while (root_length > 1u && root[root_length - 1u] == '/') root[--root_length] = 0;
#if defined(_WIN32)
        int within_root = win_prefix(full, root);
#else
        int within_root = strncmp(full, root, root_length) == 0;
#endif
        if (within_root && (full[root_length] == '/' || root[root_length - 1u] == '/')) {
            relative = full + root_length;
            while (*relative == '/') ++relative;
        }
    }
    length = strlen(relative);
    if (!length || length + 4u > sizeof(process->guest_program_path) || strpbrk(relative, ":\"<>|?*")) return 0;
    memcpy(path, "C:\\", 3u);
    for (size_t i = 0u; i <= length; ++i) path[3u + i] = relative[i] == '/' ? '\\' : relative[i];
    return 1;
}

static int win_main_program_name(const xxemul_windows *process, const char *name)
{
    const char *program = process->guest_program_path;
    const char *leaf = strrchr(program, '\\');
    char normalized[1024];
    size_t i;
    if (!win_copy(normalized, sizeof(normalized), name)) return 0;
    for (i = 0u; normalized[i]; ++i)
        if (normalized[i] == '/') normalized[i] = '\\';
    return win_equal(normalized, program) || win_equal(normalized, program + 3u) || (leaf && win_equal(normalized, leaf + 1u)) ||
           win_equal(name, process->program_path);
}

/* Model the OS thread-start registration above the user entry stack. Its
 * handler is ordinary mapped kernel32 code returning ExceptionContinueSearch;
 * it never turns an unhandled guest exception into successful execution. */
static int win_bootstrap_seh(xxemul_windows *process, win_thread_context *thread)
{
    win_module *kernel;
    uint64_t record;
    if (process->emulator->arch != XXEMUL_ARCH_X86 || win_word_size(process->emulator) != 4u) return 1;
    kernel = win_find_module(process, "kernel32.dll", 1);
    if (!kernel || kernel->real || thread->stack_base < thread->stack_limit + 0x100u) return 0;
    record = (thread->stack_base & ~UINT64_C(15)) - 0x20u;
    if (!win_store(process, record, 4u, UINT32_MAX) || !win_store(process, record + 4u, 4u, kernel->base + WIN_BOOTSTRAP_SEH_OFFSET)) return 0;
    thread->seh_head = record;
    return 1;
}

static int win_process_read(void *context, uint64_t address, void *bytes, size_t size)
{
    return win_read((xxemul_windows *)context, address, bytes, size);
}

static int win_process_write(void *context, uint64_t address, const void *bytes, size_t size)
{
    return win_write((xxemul_windows *)context, address, bytes, size);
}

static xxemul_windows_process_memory win_process_memory(xxemul_windows *process)
{
    xxemul_windows_process_memory memory = {win_process_read, win_process_write, process};
    return memory;
}

static int win_process_unicode(xxemul_windows *process, uint64_t descriptor, xxemul_windows_unicode_value *value)
{
    uint64_t length, maximum, address;
    unsigned width = win_word_size(process->emulator);
    if (!win_load(process, descriptor, 2u, &length) || !win_load(process, descriptor + 2u, 2u, &maximum) ||
        !win_load(process, descriptor + (width == 8u ? 8u : 4u), (uint8_t)width, &address))
        return 0;
    value->address = address;
    value->length = (uint16_t)length;
    value->maximum_length = (uint16_t)maximum;
    return 1;
}

static int win_process_description(xxemul_windows *process, xxemul_windows_process_description *description)
{
    xxemul *e = process->emulator;
    unsigned width = win_word_size(e), index;
    uint64_t params = process->runtime_base + 0x4000u;
    memset(description, 0, sizeof(*description));
    description->is64 = width == 8u;
    description->peb = process->runtime_base + 0x2000u;
    description->loader = process->runtime_base + 0x3000u;
    description->parameters = params;
    description->image_base = process->image_base;
    description->heap = process->runtime_base + WIN_THREAD_TEB_OFFSET;
    description->heap_list = description->heap + 0x800u;
    description->tls_bitmap = description->heap + 0xa00u;
    description->tls_expansion_bitmap = description->heap + 0xa20u;
    description->fast_peb_lock = description->heap + 0xb00u;
    description->loader_lock = description->heap + 0xb80u;
    description->heap_start = (process->image_base + process->image_size + 15u) & ~UINT64_C(15);
    description->heap_limit = process->heap_limit;
    process->heap_descriptors[0] = description->heap;
    description->heap_count = 1u;
    for (index = 0; index < WIN_MAX_HANDLES && description->heap_count < 64u; ++index)
        if (process->handles[index].in_use && process->handles[index].kind == WIN_HANDLE_HEAP && process->handles[index].heap_address)
            process->heap_descriptors[description->heap_count++] = process->handles[index].heap_address;
    description->heaps = process->heap_descriptors;
    description->heap_capacity = 64u;
    description->tls_capacity = WIN_MAX_TLS_SLOTS;
    description->environment = process->runtime_base + 0x7c00u;
    description->environment_bytes = process->environment_size * 2u;
    description->standard_input = 0x10u;
    description->standard_output = 0x11u;
    description->standard_error = 0x12u;
    description->major_version = WIN_OS_VERSION_MAJOR;
    description->minor_version = WIN_OS_VERSION_MINOR;
    description->build_number = WIN_OS_VERSION_BUILD;
    description->platform_id = 2u;
    description->processor_count = 1u;
    description->affinity_mask = process->process_affinity;
    description->heap_flags = 2u;
    description->loader_initialized = process->loader_ready;
    description->process_initializing = !process->process_initialized;
    description->subsystem = process->image_subsystem;
    description->subsystem_major = process->image_subsystem_major;
    description->subsystem_minor = process->image_subsystem_minor;
    description->dll_path.address = description->heap + 0xc00u;
    description->dll_path.length = 38u;
    description->dll_path.maximum_length = 40u;
    return win_process_unicode(process, params + (width == 8u ? 0x60u : 0x38u), &description->image_path) &&
           win_process_unicode(process, params + (width == 8u ? 0x70u : 0x40u), &description->command_line) &&
           win_process_unicode(process, params + (width == 8u ? 0x38u : 0x24u), &description->current_directory);
}

static xxemul_status win_process_sync_parameters(xxemul_windows *process)
{
    xxemul_windows_process_description description;
    xxemul_windows_process_memory memory;
    if (!process->structures_ready) return XXEMUL_STATUS_OK;
    if (!win_process_description(process, &description)) return XXEMUL_STATUS_ADDRESS_FAULT;
    memory = win_process_memory(process);
    return xxemul_windows_process_update_parameters(&memory, &description);
}

static xxemul_status win_process_sync_heaps(xxemul_windows *process)
{
    xxemul_windows_process_description description;
    xxemul_windows_process_memory memory;
    if (!process->structures_ready) return XXEMUL_STATUS_OK;
    if (!win_process_description(process, &description)) return XXEMUL_STATUS_ADDRESS_FAULT;
    memory = win_process_memory(process);
    return xxemul_windows_process_update_heaps(&memory, &description);
}

static xxemul_status win_process_sync_tls(xxemul_windows *process)
{
    xxemul_windows_process_description description;
    xxemul_windows_process_memory memory;
    uint32_t allocated[4] = {0};
    unsigned index;
    if (!process->structures_ready) return XXEMUL_STATUS_OK;
    for (index = 0; index < WIN_MAX_TLS_SLOTS; ++index)
        if (process->tls_allocated[index]) allocated[index / 32u] |= UINT32_C(1) << (index & 31u);
    if (!win_process_description(process, &description)) return XXEMUL_STATUS_ADDRESS_FAULT;
    memory = win_process_memory(process);
    return xxemul_windows_process_update_tls_bitmap(&memory, &description, allocated, 4u);
}

static xxemul_status win_thread_initialize_structures(xxemul_windows *process, win_thread_context *thread)
{
    xxemul_windows_thread_description description;
    xxemul_windows_process_memory memory = win_process_memory(process);
    memset(&description, 0, sizeof(description));
    description.is64 = win_word_size(process->emulator) == 8u;
    description.teb = thread->teb_base;
    description.peb = process->runtime_base + 0x2000u;
    description.stack_base = thread->stack_base;
    description.stack_limit = thread->stack_limit;
    description.deallocation_stack = thread->stack_allocation ? thread->stack_allocation : thread->stack_limit;
    description.exception_list = thread->seh_head;
    description.static_tls = thread->tls_array;
    description.tls_expansion = thread->teb_base + 0x1c00u;
    description.process_id = process->process_id;
    description.thread_id = thread->id;
    description.last_error = thread->last_error;
    description.locale = 0x0409u;
    description.tls_values = thread->tls_values;
    description.tls_count = WIN_MAX_TLS_SLOTS;
    return xxemul_windows_thread_initialize(&memory, &description);
}

static xxemul_status win_process_sync_exception_flags(xxemul_windows *process)
{
    xxemul_windows_process_memory memory = win_process_memory(process);
    size_t index;
    int veh = 0, vch = 0;
    if (!process->structures_ready) return XXEMUL_STATUS_OK;
    for (index = 0; index < process->vectored_handler_count; ++index) {
        const win_vectored_handler *entry = &process->vectored_handlers[index];
        if (!entry->active) continue;
        if (entry->continuation) vch = 1;
        else veh = 1;
    }
    return xxemul_windows_process_update_exception_flags(&memory, win_word_size(process->emulator) == 8u, process->runtime_base + 0x2000u, !process->process_initialized,
                                                         veh, vch);
}

static int win_process_initialize_structures(xxemul_windows *process)
{
    xxemul_windows_process_description description;
    xxemul_windows_process_memory memory = win_process_memory(process);
    uint64_t heap = process->runtime_base + WIN_THREAD_TEB_OFFSET;
    if (!win_write_wide(process, heap + 0xc00u, "C:\\Windows\\System32", 20u) || !win_process_description(process, &description)) return 0;
    if (xxemul_windows_process_initialize(&memory, &description) != XXEMUL_STATUS_OK ||
        win_thread_initialize_structures(process, &process->threads[0]) != XXEMUL_STATUS_OK)
        return 0;
    if (win_critical_initialize(process, description.fast_peb_lock) != XXEMUL_STATUS_OK || win_critical_initialize(process, description.loader_lock) != XXEMUL_STATUS_OK)
        return 0;
    process->structures_ready = 1u;
    return win_process_sync_tls(process) == XXEMUL_STATUS_OK;
}

static int win_tls_slot_address(xxemul_windows *process, const win_thread_context *thread, unsigned slot, int create, uint64_t *address)
{
    const xxemul_windows_process_layout *layout = xxemul_windows_process_get_layout(win_word_size(process->emulator) == 8u);
    uint64_t expansion;
    unsigned width = layout->pointer_size;
    if (slot < 64u) {
        *address = thread->teb_base + layout->tls_slots + slot * width;
        return 1;
    }
    if (!win_load(process, thread->teb_base + layout->tls_expansion, (uint8_t)width, &expansion)) return 0;
    if (!expansion && create) {
        uint8_t zero[64u * 8u] = {0};
        expansion = thread->teb_base + 0x1c00u;
        if (!win_write(process, expansion, zero, 64u * width) || !win_store(process, thread->teb_base + layout->tls_expansion, (uint8_t)width, expansion)) return 0;
    }
    *address = expansion ? expansion + (slot - 64u) * width : 0u;
    return 1;
}

static int win_tls_read_slots(xxemul_windows *process, win_thread_context *thread, uint64_t *values)
{
    unsigned index, width = win_word_size(process->emulator);
    for (index = 0; index < WIN_MAX_TLS_SLOTS; ++index) {
        uint64_t address;
        if (!win_tls_slot_address(process, thread, index, 0, &address)) return 0;
        values[index] = 0u;
        if (address && !win_load(process, address, (uint8_t)width, &values[index])) return 0;
    }
    return 1;
}

static int win_prepare_runtime(xxemul_windows *process, const char *const *arguments, size_t argument_count)
{
    xxemul *emulator = process->emulator;
    uint64_t peb = process->runtime_base + 0x2000u;
    uint64_t params = process->runtime_base + 0x4000u;
    uint64_t stack_top = (process->runtime_base - 0x100u) & ~UINT64_C(15);
    uint8_t word_size = (uint8_t)(win_word_size(emulator));
    char command_line[2048];
    const char *guest_program = process->guest_program_path;
    uint64_t string_cursor;
    size_t i, length = 0;

    command_line[0] = '\0';
    if (!win_append_quoted(command_line, sizeof(command_line), &length, guest_program)) return 0;
    for (i = 0; i < argument_count; ++i) {
        if (arguments == NULL || arguments[i] == NULL || !win_append_quoted(command_line, sizeof(command_line), &length, arguments[i])) return 0;
    }
    process->command_line_a = process->runtime_base + 0x6000u;
    process->command_line_w = process->runtime_base + 0x6800u;
    process->environment_a = process->runtime_base + 0x7800u;
    process->iob_address = process->runtime_base + 0x1f0000u;
    process->argv_address = process->runtime_base + WIN_CRT_ARGV_OFFSET;
    process->envp_address = process->runtime_base + WIN_CRT_ENVP_OFFSET;
    /* The guest root is writable and maps to the configured working directory. */
    static const char environment[] = "PATH=.\0TEMP=C:\\\0TMP=C:\\\0";
    memcpy(process->environment_data, environment, sizeof(environment));
    process->environment_size = sizeof(environment);
    if (argument_count >= 0x800u / word_size - 1u) return 0;
    process->argc = (uint32_t)(argument_count + 1u);
    if (!win_write(process, process->command_line_a, command_line, length + 1u) || !win_write_wide(process, process->command_line_w, command_line, 2048u) ||
        !win_sync_environment(process) || !win_store(process, stack_top, word_size, 0))
        return 0;
    string_cursor = process->runtime_base + WIN_CRT_STRINGS_OFFSET;
    for (i = 0u; i < process->argc; ++i) {
        const char *argument = i == 0u ? guest_program : arguments[i - 1u];
        size_t bytes = strlen(argument) + 1u;
        if (bytes > process->runtime_base + WIN_RUNTIME_SIZE - string_cursor || !win_write(process, string_cursor, argument, bytes) ||
            !win_store(process, process->argv_address + i * word_size, word_size, string_cursor))
            return 0;
        string_cursor += bytes;
    }
    if (!win_store(process, process->argv_address + process->argc * word_size, word_size, 0u) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET, word_size, process->envp_address) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 8u, 4u, 1u) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 16u, word_size, process->command_line_a) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 28u, 4u, 0x4000u) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 36u, 4u, 0u) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 40u, 4u, process->argc) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 48u, word_size, process->argv_address) ||
        !win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 56u, word_size, process->envp_address) ||
        !win_write(process, process->runtime_base + 0xbb00u, ".\0\0C\0", 5u))
        return 0;
    {
        uint8_t ctype_table[257u * 2u] = {0};
        uint64_t table_address = process->runtime_base + WIN_CRT_CTYPE_TABLE_OFFSET;
        for (i = 0u; i <= 255u; ++i) win_put16(ctype_table + (i + 1u) * 2u, win_crt_ctype_flags((int)i, 0));
        if (!win_write(process, table_address, ctype_table, sizeof(ctype_table)) ||
            !win_store(process, process->runtime_base + WIN_CRT_PCTYPE_OFFSET, word_size, table_address + 2u)) return 0;
    }
    for (i = 0u; i < 10u; ++i) {
        if (!win_store(process, process->runtime_base + WIN_CRT_LOCALE_OFFSET + i * word_size, word_size, process->runtime_base + (i == 0u ? 0xbb00u : 0xbb02u)))
            return 0;
    }
    for (i = 0u; i < 8u; ++i) {
        if (!win_store(process, process->runtime_base + WIN_CRT_LOCALE_OFFSET + 10u * word_size + i, 1u, 0xffu)) return 0;
    }

    if (!win_tls_thread_create(process, &process->threads[0])) return 0;

    /* The loader lists are circular LIST_ENTRYs with genuine-sized Unicode
     * descriptors, allowing guest PEB walks and PE export-name resolution. */
    if (win_find_module(process, "ntdll.dll", 1) == NULL || win_find_module(process, "kernel32.dll", 1) == NULL || win_find_module(process, "kernelbase.dll", 1) == NULL)
        return 0;
    process->loader_ready = 1u;
    if (!win_loader_lists(process)) return 0;

    process->threads[0].stack_base = process->runtime_base;
    process->threads[0].stack_limit = process->runtime_base - WIN_MAIN_STACK_RESERVE;
    process->threads[0].seh_head = word_size == 4u ? UINT32_MAX : UINT64_MAX;
    if (!win_bootstrap_seh(process, &process->threads[0])) return 0;

    if (word_size == 4u) {
        if (!win_store(process, win_current_teb(process), 4u, process->threads[0].seh_head) ||
            !win_store(process, process->runtime_base + 0x04u, 4u, process->runtime_base) ||
            !win_store(process, process->runtime_base + 0x08u, 4u, process->runtime_base - WIN_MAIN_STACK_RESERVE) ||
            !win_store(process, process->runtime_base + 0x18u, 4u, process->runtime_base) ||
            !win_store(process, process->runtime_base + 0x2cu, 4u, process->threads[0].tls_array) || !win_store(process, process->runtime_base + 0x30u, 4u, peb) ||
            !win_store(process, peb + 0x08u, 4u, process->image_base) || !win_store(process, peb + 0x10u, 4u, params) ||
            !win_store(process, params + 0x40u, 2u, length * 2u) || !win_store(process, params + 0x42u, 2u, (length + 1u) * 2u) ||
            !win_store(process, params + 0x44u, 4u, process->command_line_w))
            return 0;
        if (emulator->arch == XXEMUL_ARCH_X86) emulator->x86.segment[XXEMUL_X86_FS] = 0x53u;
    } else {
        if (!win_store(process, process->runtime_base + 0x08u, 8u, process->runtime_base) ||
            !win_store(process, process->runtime_base + 0x10u, 8u, process->runtime_base - WIN_MAIN_STACK_RESERVE) ||
            !win_store(process, process->runtime_base + 0x30u, 8u, process->runtime_base) ||
            !win_store(process, process->runtime_base + 0x58u, 8u, process->threads[0].tls_array) || !win_store(process, process->runtime_base + 0x60u, 8u, peb) ||
            !win_store(process, peb + 0x10u, 8u, process->image_base) || !win_store(process, peb + 0x20u, 8u, params) ||
            !win_store(process, params + 0x70u, 2u, length * 2u) || !win_store(process, params + 0x72u, 2u, (length + 1u) * 2u) ||
            !win_store(process, params + 0x78u, 8u, process->command_line_w))
            return 0;
        if (emulator->arch == XXEMUL_ARCH_X86) emulator->x86.segment[XXEMUL_X86_GS] = 0x2bu;
    }
    {
        uint64_t image_string = process->runtime_base + 0x18000u, cwd_string = process->runtime_base + 0x18c00u;
        uint64_t image_descriptor = params + (word_size == 8u ? 0x60u : 0x38u);
        uint64_t cwd_descriptor = params + (word_size == 8u ? 0x38u : 0x24u);
        size_t image_length = strlen(guest_program);
        if (!win_write_wide(process, image_string, guest_program, 1024u) || !win_write_wide(process, cwd_string, "C:\\", 4u) ||
            !win_store(process, image_descriptor, 2u, image_length * 2u) || !win_store(process, image_descriptor + 2u, 2u, (image_length + 1u) * 2u) ||
            !win_store(process, image_descriptor + (word_size == 8u ? 8u : 4u), word_size, image_string) || !win_store(process, cwd_descriptor, 2u, 6u) ||
            !win_store(process, cwd_descriptor + 2u, 2u, 8u) || !win_store(process, cwd_descriptor + (word_size == 8u ? 8u : 4u), word_size, cwd_string))
            return 0;
    }
    if (emulator->arch == XXEMUL_ARCH_X86) {
        emulator->x86.segment[XXEMUL_X86_CS] = word_size == 8u ? 0x33u : 0x23u;
        emulator->x86.segment[XXEMUL_X86_SS] = 0x2bu;
        emulator->x86.segment[XXEMUL_X86_DS] = 0x2bu;
        emulator->x86.segment[XXEMUL_X86_ES] = 0x2bu;
        emulator->x86.segment[XXEMUL_X86_FS] = 0x53u;
        emulator->x86.segment[XXEMUL_X86_GS] = 0x2bu;
        emulator->x86.flags |= 0x202u;
    }
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        if (word_size == 4u) emulator->arm.pstate = (emulator->arm.pstate & ~UINT32_C(0x1f)) | 0x10u;
        /* AAPCS stack alignment and an explicit return-to-ExitProcess thunk.
         * Windows ARM64 reserves X18 for its TEB; ARM32 has no x86 segment. */
        emulator->arm.sp = stack_top & ~(uint64_t)(word_size == 8u ? 15u : 7u);
        emulator->arm.gpr[word_size == 8u ? 30u : 14u] = win_resolve(process, word_size == 8u ? "kernel32.dll" : "coredll.dll", "ExitProcess");
        if (word_size == 8u) emulator->arm.gpr[18] = process->runtime_base;
    } else {
        uint64_t initial_sp = stack_top - (word_size == 8u ? 40u : 4u);
        int is_dll = process->image_is_dll;
        if (is_dll && word_size == 4u) initial_sp = stack_top - 16u;
        {
            /* Faithful thread-start frame: the primary return address lands
             * inside kernel32's synthetic image (the BaseThreadInitThunk
             * caller equivalent) so protector stubs that locate a module by
             * scanning DOWN from the entry return address find kernel32's
             * self-consistent PE header instead of falling through to their
             * own image (UPX Lock 1.0 class, 2026-12-02). Falls back to the
             * runtime thunk when kernel32 is not loaded. The per-step hook
             * recognizes process->process_return as well. */
            uint64_t return_address = process->runtime_base + WIN_PROCESS_RETURN_OFFSET;
            process->process_return = 0u;
            process->thread_return = 0u;
            if (word_size == 4u) {
                win_module *k32 = win_find_module(process, "kernel32.dll", 0);
                if (k32 && k32->live && k32->image_size) {
                    process->process_return = k32->base + 0x400u;
                    process->thread_return = k32->base + 0x410u;
                    return_address = process->process_return;
                }
            }
            if (!win_store(process, initial_sp, (uint8_t)word_size, return_address)) return 0;
        }
        if (is_dll) {
            if (word_size == 8u) {
                emulator->x86.gpr[XXEMUL_X86_RCX] = process->image_base;
                emulator->x86.gpr[XXEMUL_X86_RDX] = 1u; /* DLL_PROCESS_ATTACH */
                emulator->x86.gpr[XXEMUL_X86_R8] = 0u;
            } else if (!win_store(process, initial_sp + 4u, 4u, process->image_base) || !win_store(process, initial_sp + 8u, 4u, 1u) ||
                       !win_store(process, initial_sp + 12u, 4u, 0u))
                return 0;
        }
        emulator->x86.gpr[XXEMUL_X86_RSP] = initial_sp;
        if (word_size == 4u) {
            /* Faithful thread-start EBP: on real Windows the entry point runs
             * with EBP = BaseProcessStart's frame pointer, so protector stubs
             * that probe [entry_ebp+0xc] expect a mapped stack slot holding a
             * kernel32 return address (FishPE 1.02/1.16/1.17 class, 2026-12-02).
             * Alias that slot to the stored return address; a zero EBP turns
             * the probe into a NULL-deref that walks off the SEH chain. */
            emulator->x86.gpr[XXEMUL_X86_RBP] = initial_sp - 0xcu;
        }
    }
    return win_process_initialize_structures(process);
}

xxemul_windows *xxemul_windows_create(xxemul *emulator, const char *program_path, const char *working_directory, const char *const *arguments, size_t argument_count,
                                      xxemul_status *status)
{
    xxemul_windows *process;
    const uint8_t *bytes, *optional;
    size_t pe_offset, optional_offset, optional_size;
    uint16_t magic;
    uint32_t image_size;
    int is_64;

    if (status != NULL) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (emulator == NULL || program_path == NULL || working_directory == NULL ||
        !((emulator->arch == XXEMUL_ARCH_X86 && (emulator->mode == XXEMUL_MODE_X86_32 || emulator->mode == XXEMUL_MODE_X86_64)) ||
          (emulator->arch == XXEMUL_ARCH_ARM &&
           (emulator->mode == XXEMUL_MODE_ARM_A32 || emulator->mode == XXEMUL_MODE_ARM_T32 || emulator->mode == XXEMUL_MODE_ARM_A64))) ||
        emulator->region_size < WIN_RUNTIME_SIZE + 0x80000u || (argument_count != 0u && arguments == NULL))
        return NULL;
    bytes = emulator->region_data;
    if (bytes[0] != 'M' || bytes[1] != 'Z') return NULL;
    pe_offset = win_le32(bytes + 0x3cu);
    if (pe_offset > emulator->region_size || 24u > emulator->region_size - pe_offset || memcmp(bytes + pe_offset, "PE\0\0", 4) != 0) return NULL;
    optional_offset = pe_offset + 24u;
    optional_size = win_le16(bytes + pe_offset + 20u);
    if (optional_size < 64u || optional_size > emulator->region_size || optional_offset > emulator->region_size - optional_size) return NULL;
    optional = bytes + optional_offset;
    magic = win_le16(optional);
    is_64 = win_word_size(emulator) == 8u;
    if (magic != (is_64 ? 0x20bu : 0x10bu)) return NULL;
    image_size = win_le32(optional + 56u);
    if (image_size == 0u || image_size > emulator->region_size || image_size + WIN_RUNTIME_SIZE + 0x80000u > emulator->region_size) return NULL;

    process = (xxemul_windows *)calloc(1, sizeof(*process));
    if (process == NULL) {
        if (status != NULL) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    process->emulator = emulator;
    process->process_id = 1u;
    process->image_base = emulator->region_address;
    process->virtual_tick = 1000u;
    process->scheduler_tick = 1000u;
    process->registry.key_count = WIN_REG_ROOTS;
    process->registry_next_handle = 0x10000u;
    process->random_state = 1u;
    process->image_size = image_size;
    process->image_entry_rva = win_le32(optional + 16u);
    process->image_subsystem = optional_size >= 70u ? win_le16(optional + 68u) : 0u;
    process->image_subsystem_major = win_le16(optional + 48u);
    process->image_subsystem_minor = win_le16(optional + 50u);
    process->image_is_dll = (win_le16(bytes + pe_offset + 22u) & 0x2000u) != 0u;
    {
        size_t dir_off = is_64 ? 112u : 96u;
        if (optional_size >= dir_off + 24u) {
            process->resource_rva = win_le32(optional + dir_off + 16u);
            process->resource_size = win_le32(optional + dir_off + 20u);
        }
        /* COM descriptor (data directory 14): marks a managed image. */
        if (optional_size >= dir_off + 15u * 8u && win_le32(optional + dir_off - 4u) > 14u)
            process->image_is_managed = win_le32(optional + dir_off + 14u * 8u) != 0u && win_le32(optional + dir_off + 14u * 8u + 4u) != 0u;
    }
    process->runtime_base = (emulator->region_address + emulator->region_size - WIN_RUNTIME_SIZE) & ~(WIN_ALLOCATION_GRANULARITY - 1u);
    if (process->runtime_base < emulator->region_address || process->runtime_base - emulator->region_address < (uint64_t)image_size + 0x80000u) {
        free(process);
        return NULL;
    }
    process->threads[0].teb_base = process->runtime_base;
    process->threads[0].active = 1u;
    process->threads[0].id = 1u;
    process->threads[0].notify_started = 1u;
    process->next_thread_id = 1u;
    (void)win_store(process, process->runtime_base + (win_word_size(emulator) == 8u ? 0x40u : 0x20u), win_word_size(emulator), 1u);
    (void)win_store(process, process->runtime_base + (win_word_size(emulator) == 8u ? 0x48u : 0x24u), win_word_size(emulator), 1u);
    process->heap_cursor = (emulator->region_address + image_size + 15u) & ~UINT64_C(15);
    process->heap_limit = process->runtime_base - WIN_MAIN_STACK_RESERVE;
    process->console_attributes = 7u;
    process->process_affinity = 1u;
    process->console_input_mode = 7u;
    process->console_output_mode = 3u;
    process->console_cursor_size = 25u;
    process->console_cursor_visible = 1u;
    {
        size_t index;
        for (index = 0u; index < WIN_CONSOLE_WIDTH * WIN_CONSOLE_HEIGHT; ++index) {
            process->console_cells[index].character = ' ';
            process->console_cells[index].attributes = 7u;
        }
    }
    if (!win_copy(process->program_path, sizeof(process->program_path), program_path) ||
        !win_copy(process->working_directory, sizeof(process->working_directory), working_directory) ||
        !win_set_guest_program_path(process) ||
        !win_copy(process->guest_directory, sizeof(process->guest_directory), "C:\\") || process->heap_cursor >= process->heap_limit ||
        !win_prepare_runtime(process, arguments, argument_count) || !win_primary_dll_register(process, optional, optional_size, is_64)) {
        xxemul_windows_destroy(process);
        if (status != NULL) *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    {
        int context_error = win_actctx_prepare(process);
        if (context_error) {
            xxemul_windows_destroy(process);
            if (status)
                *status = context_error == 8 ? XXEMUL_STATUS_OUT_OF_MEMORY : context_error == 50 ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_INVALID_IMAGE;
            return NULL;
        }
    }
    int imports_bound = win_bind_imports(process, optional, optional_size, is_64);
    if (!imports_bound || !win_bind_tls(process, optional, optional_size, is_64)) {
        if (win_trace_enabled()) fprintf(stderr, "[xxemul PE loader] %s rejected\n", imports_bound ? "static TLS" : "import table");
        /* Runtime/import preparation can already own canonical DLL images,
         * TLS templates and per-thread buffers when a later validation fails. */
        xxemul_windows_destroy(process);
        if (status != NULL) *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    if (!win_memory_init(process, is_64 || emulator->arch == XXEMUL_ARCH_ARM || (optional_size >= 72u && (win_le16(optional + 70u) & 0x100u)))) {
        xxemul_windows_destroy(process);
        if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    if (emulator->arch == XXEMUL_ARCH_X86) {
        size_t slot;
        /* An IL-only EXE without a native entry stub (what csc /platform:x64
         * emits: AddressOfEntryPoint 0, no imports) is started by the Windows
         * loader through mscoree!_CorExeMain, like the x86 jmp stub does. */
        if (process->image_is_managed && !process->image_is_dll && process->image_entry_rva == 0u) {
            uint64_t managed_entry = win_resolve(process, "mscoree.dll", "_CorExeMain");
            if (managed_entry) emulator->x86.ip = managed_entry;
        }
        if (process->main_dll_slot) process->modules[process->main_dll_slot - 1u].init_order = ++process->dll_sequence;
        process->startup_pending = (uint8_t)(process->main_tls.callbacks != 0u);
        for (slot = 0u; slot < process->module_count; ++slot)
            if (process->modules[slot].real && process->modules[slot].live && !process->modules[slot].initialized) process->startup_pending = 1u;
        if (process->startup_pending) {
            process->loader_entry = emulator->x86.ip;
            emulator->x86.ip = process->runtime_base + WIN_LOADER_START_OFFSET;
        }
    }
    if (status != NULL) *status = XXEMUL_STATUS_OK;
    return process;
}

xxemul_status xxemul_windows_set_environment(xxemul_windows *process, const char *name, const char *value)
{
    char updated[WIN_ENV_MAX_BYTES];
    size_t name_length, value_length = value ? strlen(value) : 0u;
    size_t offset = 0u, used = 0u, count = 0u;
    int replaced = 0;
    if (!process || !name || !*name || win_environment_separator(name)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    name_length = strlen(name);
    if (name_length >= WIN_ENV_MAX_BYTES || value_length >= WIN_ENV_MAX_BYTES || name_length + value_length + 3u > WIN_ENV_MAX_BYTES) return XXEMUL_STATUS_OUT_OF_MEMORY;
    while (offset + 1u < process->environment_size && process->environment_data[offset]) {
        const char *entry = process->environment_data + offset;
        size_t size = strlen(entry) + 1u;
        int replace = win_environment_match(entry, name);
        offset += size;
        if (replace) {
            replaced = 1;
            if (!value) continue;
            size = name_length + value_length + 2u;
        }
        if (used + size + 1u > sizeof(updated) || count >= WIN_ENV_MAX_ENTRIES) return XXEMUL_STATUS_OUT_OF_MEMORY;
        if (replace) {
            memcpy(updated + used, name, name_length);
            updated[used + name_length] = '=';
            memcpy(updated + used + name_length + 1u, value, value_length + 1u);
        } else memcpy(updated + used, entry, size);
        used += size;
        ++count;
    }
    if (!replaced && value) {
        size_t size = name_length + value_length + 2u;
        if (used + size + 1u > sizeof(updated) || count >= WIN_ENV_MAX_ENTRIES) return XXEMUL_STATUS_OUT_OF_MEMORY;
        memcpy(updated + used, name, name_length);
        updated[used + name_length] = '=';
        memcpy(updated + used + name_length + 1u, value, value_length + 1u);
        used += size;
    }
    updated[used++] = '\0';
    if (used == 1u) updated[used++] = '\0';
    memcpy(process->environment_data, updated, used);
    process->environment_size = used;
    return win_sync_environment(process) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_mapping_flush(xxemul_windows *process, win_handle *mapping, uint64_t address, uint64_t length);

static void win_window_properties_release(xxemul_windows *, win_gui_object *);
static void win_window_release(xxemul_windows *, uint64_t);
static void win_registry_file_close(win_registry_file *file);
static void win_setup_inf_destroy(win_setup_inf *inf);
static void win_fdi_destroy(xxemul_windows *process);
static void win_setup_queue_destroy(xxemul_windows *process);
#if defined(_WIN32)
static void win_storage_destroy(xxemul_windows *process);
static void win_typelib_destroy(xxemul_windows *process);
#endif

void xxemul_windows_destroy(xxemul_windows *process)
{
    size_t i;
    if (process == NULL) return;
    win_children_destroy(process);
    win_fdi_destroy(process);
    win_actctx_destroy(process);
    /* The root tree container is freed by child teardown; atom cleanup below
     * still needs a live owner pointer. Root registries are stored here. */
    if (process->tree_owner) process->process_tree = NULL;
    free(process->memory_pages);
    free(process->device_pixels);
    free(process->critical_sections);
    free(process->com_proxy_ids);
    free(process->com_classes);
    win_shell_links_destroy(process);
    win_resource_updates_destroy(process);
    for (i = 0u; i < WIN_SETUP_INF_FILES; ++i) win_setup_inf_destroy(process->setup_inf[i]);
    win_setup_queue_destroy(process);
    free(process->error_infos);
    if (process->apartment) process->apartment->closing = 1u;
#if defined(_WIN32)
    win_typelib_destroy(process);
    win_storage_destroy(process);
#endif
    win_apartment_destroy(process);
    for (i = 0u; i < WIN_GUI_DIALOGS; ++i) free(process->dialogs[i].plan);
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        win_window_properties_release(process, &process->gui_objects[i]);
        free(process->gui_objects[i].menu_items);
        free(process->gui_objects[i].listbox_items);
        free(process->gui_objects[i].tab_items);
        free(process->gui_objects[i].tree_view);
        free(process->gui_objects[i].dib_section);
        free(process->gui_objects[i].palette_entries);
        win_gui_free_dc_states(&process->gui_objects[i]);
        free(process->gui_objects[i].deferred_window_batch);
        free(process->gui_objects[i].region_rects);
    }
    for (i = 0; i < WIN_MAX_HANDLES; ++i) {
        if (process->handles[i].kind == WIN_HANDLE_MAPPING && process->handles[i].view_address)
            (void)win_mapping_flush(process, &process->handles[i], process->handles[i].view_address, 0u);
        if (process->handles[i].in_use && process->handles[i].io != NULL) xx_io_close(process->handles[i].io);
        win_find_destroy(process->handles[i].find);
        free(process->handles[i].snapshot);
        free(process->handles[i].mapping_data);
    }
    for (i = 0u; i < process->registry.value_count; ++i) free(process->registry.values[i].data);
    win_registry_file_close(process->registry_file);
    for (i = 0u; i < process->module_count; ++i) {
        win_tls_release_image(process, &process->modules[i].tls);
        free(process->modules[i].canonical_file);
    }
    win_tls_release_image(process, &process->main_tls);
    for (i = 0u; i < WIN_MAX_THREADS; ++i) win_tls_thread_release(process, &process->threads[i]);
    size_t block_count = process->allocation_count / WIN_ALLOCATION_BLOCK_SIZE +
                         (process->allocation_count % WIN_ALLOCATION_BLOCK_SIZE != 0u);
    for (i = 0u; i < block_count; ++i) free(process->allocation_blocks[i]);
    free(process->allocation_blocks);
    free(process->multimedia_period_requests);
    if (process->registered_messages) {
        for (i = 0u; i < process->registered_messages->count; ++i) free(process->registered_messages->entries[i].name);
        free(process->registered_messages);
    }
    if (process->global_atoms) {
        for (i = 0; i < process->global_atoms->count; i++) free(process->global_atoms->entries[i].name);
        free(process->global_atoms);
    }
    memset(process->registry_handles, 0, sizeof(process->registry_handles));
    free(process);
}

uint64_t xxemul_windows_segment_base(const xxemul_windows *process, uint8_t segment_index)
{
    if (process == NULL) return 0;
    if ((process->emulator->mode == XXEMUL_MODE_X86_32 && segment_index == XXEMUL_X86_FS) ||
        (process->emulator->mode == XXEMUL_MODE_X86_64 && segment_index == XXEMUL_X86_GS))
        return win_current_teb(process);
    return 0;
}

uint64_t xxemul_windows_teb_address(const xxemul_windows *process)
{
    return process ? win_current_teb(process) : 0u;
}

uint32_t xxemul_windows_exit_code(const xxemul_windows *process)
{
    return process == NULL ? 0u : process->exit_code;
}

/* Debug metadata reads must not deliver guest faults, invoke memory hooks,
 * change LastError, or acquire DLL references. Bound both the current PE
 * view and the actual owned mapping before taking a host byte pointer. */
static const uint8_t *win_symbol_rva(const xxemul_windows *process, const win_module *module, uint64_t limit, uint64_t rva, uint64_t count)
{
    const xxemul *emulator = process->emulator;
    uint64_t offset;
    if (limit > module->image_size || rva > limit || count > limit - rva || module->base < emulator->region_address) return NULL;
    offset = module->base - emulator->region_address;
    if (offset > emulator->region_size || rva > emulator->region_size - offset || count > emulator->region_size - offset - rva) return NULL;
    return emulator->region_data + (size_t)(offset + rva);
}
static int win_symbol_string(const xxemul_windows *process, const win_module *module, uint64_t limit, uint32_t rva, char name[96], size_t *budget)
{
    size_t i;
    /* Long valid C++ names must not hide unrelated short exports. Validate
     * the entire bounded string, but only copy a representable selector. */
    name[0] = 0;
    for (i = 0u; i < 4096u; ++i) {
        const uint8_t *byte = win_symbol_rva(process, module, limit, (uint64_t)rva + i, 1u);
        if (!byte || !*budget) return 0;
        --*budget;
        if (i < 96u) name[i] = (char)*byte;
        if (!*byte) {
            if (i >= 96u) name[0] = 0;
            return 1;
        }
    }
    return 0;
}
static int win_symbol_representable(const char *name, int module)
{
    const unsigned char *at = (const unsigned char *)name;
    if (!*at || (!module && *at == '#')) return 0;
    for (; *at; ++at)
        if (*at < (module ? 0x21u : 0x20u) || *at >= 0x7fu || *at == '!' || (module && (*at == '/' || *at == '\\' || *at == ':'))) return 0;
    return 1;
}
static xxemul_status win_image_owner_base(xxemul_windows *process, uint64_t address, uint64_t *base)
{
    uint64_t owner = 0u, size = process->image_size;
    uint64_t limit = win_word_size(process->emulator) == 4u ? UINT32_MAX : UINT64_MAX;
    int found = 0;
    size_t i;
    if (!address) {
        *base = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (size) {
        if (process->image_base > limit || size - 1u > limit - process->image_base) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (address >= process->image_base && address - process->image_base < size) {
            owner = process->image_base;
            found = 1;
        }
    }
    for (i = 0u; i < process->module_count; ++i) {
        const win_module *module = &process->modules[i];
        if (!module->live) continue;
        /* Modeled CRT headers can advertise shared globals beyond their own
         * reserved PE slot. Only that slot gives exclusive image ownership. */
        size = module->real ? module->image_size : module->canonical_file_size;
        if (!size) continue;
        if (module->base > limit || size - 1u > limit - module->base) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (address < module->base || address - module->base >= size) continue;
        /* Main DLLs also have a primary record at the same base. */
        if (found && owner != module->base) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        owner = module->base;
        found = 1;
    }
    *base = found ? owner : 0u;
    return XXEMUL_STATUS_OK;
}
static const char *win_real_symbol(xxemul_windows *process, uint64_t address)
{
    const win_module *module = NULL;
    const uint8_t *header, *optional, *directory, *functions, *names, *ordinals;
    uint64_t limit, optional_rva, wanted;
    uint32_t nt, directory_offset, exports, export_size, count, named, ordinal_base, headers;
    uint32_t i, best_ordinal = UINT32_MAX;
    uint16_t optional_size, sections;
    char best_name[96] = {0}, name[96];
    size_t string_budget = 8u * 1024u * 1024u;
    int matched = 0;
    /* An exact, unique mapped owner is required. No nearest-symbol lookup. */
    for (i = 0u; i < process->module_count; ++i) {
        const win_module *candidate = &process->modules[i];
        if (!candidate->live || !candidate->real || address < candidate->base || address - candidate->base >= candidate->image_size) continue;
        if (module) return NULL;
        module = candidate;
    }
    if (!module || !memchr(module->name, 0, sizeof(module->name)) || !win_symbol_representable(module->name, 1)) return NULL;
    limit = module->image_size;
    header = win_symbol_rva(process, module, limit, 0u, 64u);
    if (!header || header[0] != 'M' || header[1] != 'Z') return NULL;
    nt = win_le32(header + 0x3cu);
    header = win_symbol_rva(process, module, limit, nt, 24u);
    if (!header || memcmp(header, "PE\0\0", 4u) || win_le16(header + 4u) != (win_word_size(process->emulator) == 8u ? 0x8664u : 0x14cu)) return NULL;
    optional_size = win_le16(header + 20u);
    sections = win_le16(header + 6u);
    optional_rva = (uint64_t)nt + 24u;
    directory_offset = win_word_size(process->emulator) == 8u ? 112u : 96u;
    if (optional_size < directory_offset + 8u) return NULL;
    optional = win_symbol_rva(process, module, limit, optional_rva, optional_size);
    if (!optional || win_le16(optional) != (directory_offset == 112u ? 0x20bu : 0x10bu) || !win_le32(optional + directory_offset - 4u)) return NULL;
    limit = win_le32(optional + 56u);
    if (!limit || limit > module->image_size || optional_rva > limit || optional_size > limit - optional_rva) return NULL;
    headers = win_le32(optional + 60u);
    if (!sections || sections > 96u || headers > limit || optional_rva > headers || optional_size > headers - optional_rva ||
        (uint64_t)sections * 40u > headers - optional_rva - optional_size)
        return NULL;
    wanted = address - module->base;
    if (wanted >= limit || wanted > UINT32_MAX) return NULL;
    exports = win_le32(optional + directory_offset);
    export_size = win_le32(optional + directory_offset + 4u);
    if (!exports || export_size < 40u || !(directory = win_symbol_rva(process, module, limit, exports, export_size))) return NULL;
    /* An address in this range names forwarder text, never its terminal API. */
    if (wanted >= exports && wanted - exports < export_size) return NULL;
    ordinal_base = win_le32(directory + 16u);
    count = win_le32(directory + 20u);
    named = win_le32(directory + 24u);
    if (!count || count > 65536u || named > 65536u || !win_le32(directory + 28u) || (named && (!win_le32(directory + 32u) || !win_le32(directory + 36u)))) return NULL;
    functions = win_symbol_rva(process, module, limit, win_le32(directory + 28u), (uint64_t)count * 4u);
    names = win_symbol_rva(process, module, limit, win_le32(directory + 32u), (uint64_t)named * 4u);
    ordinals = win_symbol_rva(process, module, limit, win_le32(directory + 36u), (uint64_t)named * 2u);
    if (!functions || (named && (!names || !ordinals))) return NULL;
    for (i = 0u; i < count; ++i) {
        uint32_t rva = win_le32(functions + i * 4u);
        if (rva && rva >= limit) return NULL;
        if (!rva || rva != wanted) continue;
        matched = 1;
        if (ordinal_base <= UINT16_MAX && i <= UINT16_MAX - ordinal_base && ordinal_base + i < best_ordinal) best_ordinal = ordinal_base + i;
    }
    if (!matched) return NULL;
    for (i = 0u; i < named; ++i) {
        uint16_t index = win_le16(ordinals + i * 2u);
        if (index >= count || !win_symbol_string(process, module, limit, win_le32(names + i * 4u), name, &string_budget)) return NULL;
        /* The existing qualified resolver treats #selectors as numeric.
         * Prefer another exact alias, otherwise the real EAT ordinal. */
        if (!win_symbol_representable(name, 0) || win_le32(functions + index * 4u) != wanted) continue;
        if (!best_name[0] || strcmp(name, best_name) < 0) memcpy(best_name, name, strlen(name) + 1u);
    }
    if (best_name[0]) {
        /* Reject an ambiguous duplicated public name, including unsorted
         * tables; do not assume which entry a forward resolver will choose. */
        for (i = 0u; i < named; ++i) {
            if (!win_symbol_string(process, module, limit, win_le32(names + i * 4u), name, &string_budget)) return NULL;
            if (!strcmp(name, best_name) && win_le32(functions + win_le16(ordinals + i * 2u) * 4u) != wanted) return NULL;
        }
        snprintf(process->native_symbol, sizeof(process->native_symbol), "%s!%s", module->name, best_name);
    } else {
        if (best_ordinal == UINT32_MAX) return NULL;
        snprintf(process->native_symbol, sizeof(process->native_symbol), "%s!#%u", module->name, (unsigned)best_ordinal);
    }
    return process->native_symbol;
}

const char *xxemul_windows_thunk_name(const xxemul *emulator, uint64_t address)
{
    xxemul_windows *process;
    size_t index;
    const char *name, *separator;
    if (emulator == NULL || emulator->windows == NULL) return NULL;
    process = emulator->windows;
    process->native_symbol[0] = 0;
    {
        const char *data_name = win_data_symbol(process, address, 0);
        if (data_name) return data_name;
    }
    index = win_api_index(process, address);
    if (index < process->api_count) return process->apis[index].name;
    name = win_real_symbol(process, address);
    separator = name ? strchr(name, '!') : NULL;
    return separator ? separator + 1 : name;
}

const char *xxemul_windows_thunk_qualified_name(const xxemul *emulator, uint64_t address)
{
    xxemul_windows *process;
    size_t index;
    if (emulator == NULL || emulator->windows == NULL) return NULL;
    process = emulator->windows;
    process->native_symbol[0] = 0;
    {
        const char *data_name = win_data_symbol(process, address, 1);
        if (data_name) return data_name;
    }
    index = win_api_index(process, address);
    return index < process->api_count ? process->apis[index].qualified : win_real_symbol(process, address);
}

/* These are readable modeled modules, not copies of host DLLs. Each module
 * contains its own address-dispatched API thunks in its .text section. */
static const char *win_export_owner(const char *name)
{
    size_t explicit_index;
    const win_catalogue_export *catalogue;
    if (win_prefix(name, "DefDlgProc") || win_prefix(name, "DialogBoxIndirectParam") || win_prefix(name, "CreateDialogIndirectParam") ||
        win_prefix(name, "CallMsgFilter") || win_prefix(name, "GetClassName"))
        return "user32.dll";
    if (win_prefix(name, "GlobalGetAtomName")) return "kernel32.dll";
    if (win_equal(name, "GetParent")) return "user32.dll";
    if (win_equal(name, "SetWindowPos") || win_equal(name, "GetWindowRect") || win_equal(name, "GetClientRect") || win_equal(name, "IsWindowVisible") ||
        win_equal(name, "IsWindowUnicode") || win_equal(name, "IsIconic") || win_prefix(name, "SystemParametersInfo"))
        return "user32.dll";
    if (win_equal(name, "WaitMessage")) return "user32.dll";
    if (win_prefix(name, "SetProp") || win_prefix(name, "GetProp") || win_prefix(name, "RemoveProp") || win_prefix(name, "GetWindowLong") ||
        win_prefix(name, "SetWindowLong") || win_prefix(name, "GetClassLong") || win_prefix(name, "SetClassLong") || win_prefix(name, "CallWindowProc"))
        return "user32.dll";
    if (win_prefix(name, "CreateWindow") || win_prefix(name, "DefWindowProc") || win_equal(name, "DestroyWindow") || win_equal(name, "ShowWindow") ||
        win_equal(name, "UpdateWindow") || win_prefix(name, "GetMessage") || win_prefix(name, "PeekMessage") || win_prefix(name, "DispatchMessage") ||
        win_prefix(name, "PostMessage") || win_equal(name, "PostQuitMessage") || win_equal(name, "TranslateMessage") || win_equal(name, "CreateMenu") ||
        win_equal(name, "CreatePopupMenu") || win_prefix(name, "AppendMenu") || win_equal(name, "SetMenu") || win_prefix(name, "GetMenu") ||
        win_equal(name, "DestroyMenu"))
        return "user32.dll";
    for (explicit_index = 0u; explicit_index < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++explicit_index)
        if (win_explicit_exports[explicit_index].name && !strcmp(name, win_explicit_exports[explicit_index].name)) return win_explicit_exports[explicit_index].module;
    /* Retain NTDLL ownership and the separately admitted Kernel32 alias. */
    if (win_equal(name, "RtlUnwind")) return "ntdll.dll";
    catalogue = win_catalogue_export_of(name);
    if (catalogue) return catalogue->module;
    if (win_equal(name, "GetDC") || win_equal(name, "ReleaseDC") || win_prefix(name, "CreateIcon") || win_equal(name, "DestroyIcon") ||
        win_equal(name, "MonitorFromWindow") || win_equal(name, "MonitorFromRect") ||
        win_prefix(name, "GetMonitorInfo") || win_equal(name, "EnumDisplayMonitors"))
        return "user32.dll";
    if (win_equal(name, "GetDeviceCaps") || win_equal(name, "CreateICA") || win_equal(name, "CreateICW") || win_equal(name, "CreateDIBitmap") ||
        win_equal(name, "CreateDIBSection") ||
        win_equal(name, "CreateCompatibleDC") || win_equal(name, "CreateCompatibleBitmap") ||
        win_equal(name, "DeleteDC") || win_equal(name, "SelectObject") || win_equal(name, "BitBlt") || win_equal(name, "StretchBlt") || win_equal(name, "CreateBitmap") ||
        win_equal(name, "GetBitmapBits") || win_equal(name, "SetBkColor") || win_equal(name, "SetTextColor") || win_equal(name, "SetBkMode"))
        return "gdi32.dll";
    if (win_equal(name, "FindWindowA") || win_equal(name, "FindWindowW")) return "user32.dll";
    if (win_equal(name, "GetWindowsDirectoryA") || win_equal(name, "GetWindowsDirectoryW")) return "kernel32.dll";
    if (win_equal(name, "CheckSumMappedFile")) return "imagehlp.dll";
    if (win_equal(name, "SetTimer") || win_equal(name, "MoveWindow")) return "user32.dll";
    if (win_equal(name, "GetDialogBaseUnits") || win_equal(name, "GetDlgCtrlID") || win_prefix(name, "DialogBox") || win_prefix(name, "EndDialog") || win_prefix(name, "GetDlgItem") || win_prefix(name, "SetDlgItem") ||
        win_prefix(name, "SendDlgItem") || win_prefix(name, "SendMessage") || win_prefix(name, "LoadIcon"))
        return "user32.dll";
    if (win_prefix(name, "CreateFont") || win_equal(name, "GetObjectA") || win_equal(name, "GetObjectW") || win_equal(name, "DeleteObject")) return "gdi32.dll";
    if (win_equal(name, "InitCommonControls") || win_equal(name, "InitCommonControlsEx")) return "comctl32.dll";
    if (win_equal(name, "_lcreat") || win_equal(name, "_lwrite") || win_equal(name, "_hwrite")) return "kernel32.dll";
    if (win_equal(name, "_lopen") || win_equal(name, "_lread") || win_equal(name, "_hread") || win_equal(name, "_lclose") || win_equal(name, "_llseek")) return "kernel32.dll";
    if (win_equal(name, "LoadBitmapA") || win_equal(name, "LoadBitmapW") || win_equal(name, "DialogBoxParamA")) return "user32.dll";
    if (win_equal(name, "KillTimer") || win_equal(name, "wsprintfA") || win_equal(name, "wsprintfW") || win_equal(name, "wvsprintfA") || win_equal(name, "wvsprintfW"))
        return "user32.dll";
    if (win_equal(name, "timeBeginPeriod") || win_equal(name, "timeEndPeriod") || win_equal(name, "timeGetTime")) return "winmm.dll";
    if (win_equal(name, "__C_specific_handler")) return "ntdll.dll";
    if (win_crt_api(name) || name[0] == '_' || (islower((unsigned char)name[0]) && !win_prefix(name, "lstr"))) return "msvcrt.dll";
    if (win_prefix(name, "Rtl") || win_prefix(name, "Nt") || win_prefix(name, "Zw") || win_equal(name, "__C_specific_handler")) return "ntdll.dll";
    if (win_equal(name, "RegisterWindowMessageA") || win_equal(name, "RegisterWindowMessageW")) return "user32.dll";
    if (win_equal(name, "CoInitialize") || win_equal(name, "CoInitializeEx") || win_equal(name, "CoInitializeSecurity") ||
        win_equal(name, "CoUninitialize")) return "ole32.dll";
    if (win_prefix(name, "RegisterClass") || win_prefix(name, "GetClassInfo") || win_prefix(name, "UnregisterClass")) return "user32.dll";
    /* Service-control APIs are advapi32 on NT; without ownership the flat
     * lists below would default them to kernel32 and advapi32's synthetic
     * export directory would stay nearly empty (FishPE Shield-style stubs
     * walk the EAT directly instead of using GetProcAddress). */
    if (win_prefix(name, "OpenSCManager") || win_prefix(name, "CloseServiceHandle") || win_prefix(name, "CreateService") ||
        win_prefix(name, "OpenService") || win_prefix(name, "DeleteService") || win_prefix(name, "StartService") ||
        win_prefix(name, "ControlService") || win_prefix(name, "EnumServices") || win_prefix(name, "EnumDependentServices") ||
        win_prefix(name, "QueryServiceStatus") || win_prefix(name, "QueryServiceConfig") || win_prefix(name, "ChangeServiceConfig") ||
        win_prefix(name, "GetServiceKeyName") || win_prefix(name, "GetServiceDisplayName") || win_prefix(name, "LockServiceDatabase") ||
        win_prefix(name, "UnlockServiceDatabase") || win_prefix(name, "RegisterServiceCtrlHandler") || win_prefix(name, "SetServiceStatus") ||
        win_prefix(name, "StartServiceCtrlDispatcher") || win_prefix(name, "NotifyServiceStatusChange"))
        return "advapi32.dll";
    if (win_prefix(name, "Reg") || win_prefix(name, "Lsa") || win_prefix(name, "LookupPrivilege") || win_prefix(name, "LookupAccountSid") || win_prefix(name, "ConvertSid") ||
        win_prefix(name, "ConvertStringSid") || strcmp(name, "OpenProcessToken") == 0 || strcmp(name, "GetTokenInformation") == 0 ||
        strcmp(name, "AdjustTokenPrivileges") == 0 || strcmp(name, "CheckTokenMembership") == 0 || strcmp(name, "AllocateAndInitializeSid") == 0 ||
        win_prefix(name, "GetUserName") || strcmp(name, "EqualSid") == 0 || strcmp(name, "FreeSid") == 0 ||
        win_equal(name, "InitializeSecurityDescriptor") || win_equal(name, "SetSecurityDescriptorDacl") ||
        win_equal(name, "SetSecurityDescriptorOwner") || win_equal(name, "SetSecurityDescriptorGroup") || win_equal(name, "SetEntriesInAclW"))
        return "advapi32.dll";
    if (win_prefix(name, "SH") || win_prefix(name, "Shell")) return "shell32.dll";
    if (strcmp(name, "SetSuspendState") == 0) return "powrprof.dll";
    if (win_prefix(name, "Sys") && !win_prefix(name, "System")) return "oleaut32.dll";
    if (win_prefix(name, "SafeArray") || win_prefix(name, "Variant")) return "oleaut32.dll";
    if (strcmp(name, "CoTaskMemFree") == 0) return "ole32.dll";
    if (win_prefix(name, "GetFileVersion") || win_prefix(name, "VerQuery")) return "version.dll";
    if (win_prefix(name, "Message") || win_prefix(name, "Char") || win_prefix(name, "OemToChar") || win_equal(name, "EnumChildWindows") ||
        win_equal(name, "EnumWindows") || win_prefix(name, "GetWindow") ||
        win_prefix(name, "SetWindow") || win_prefix(name, "GetKeyboard") || win_prefix(name, "GetSystemMetrics") || win_prefix(name, "VkKeyScan") ||
        strstr(name, "Clipboard") != NULL || strcmp(name, "LoadStringW") == 0 || strcmp(name, "ExitWindowsEx") == 0)
        return "user32.dll";
    return "kernel32.dll";
}

static int win_export_for_module(const char *module, const char *name)
{
    const char *owner = win_export_owner(name);
    if (win_equal(name, "RtlUnwind") && win_equal(module, "kernel32.dll")) return 1;
    if (win_equal(name, "__C_specific_handler") && (win_equal(module, "ntdll.dll") || win_equal(module, "msvcrt.dll") || win_equal(module, "ucrtbase.dll"))) return 1;
    if (win_equal(module, "coredll.dll")) return !win_equal(owner, "msvcrt.dll");
    if (win_equal(module, "kernelbase.dll") || win_prefix(module, "api-ms-win-core-")) return win_equal(owner, "kernel32.dll");
    if (win_equal(module, "ucrtbase.dll") || win_prefix(module, "api-ms-win-crt-")) return win_equal(owner, "msvcrt.dll");
    return win_equal(module, owner);
}

/* Windows 10 22H2 x64 service numbers, matching WIN_OS_VERSION_BUILD.
 * https://github.com/j00ru/windows-syscalls/blob/master/x64/csv/nt.csv */
enum win64_service_number {
    WIN64_NT_WAIT_FOR_SINGLE_OBJECT = 0x04,
    WIN64_NT_SET_INFORMATION_THREAD = 0x0d,
    WIN64_NT_CLOSE = 0x0f,
    WIN64_NT_ALLOCATE_VIRTUAL_MEMORY = 0x18,
    WIN64_NT_QUERY_INFORMATION_PROCESS = 0x19,
    WIN64_NT_DELAY_EXECUTION = 0x34,
    WIN64_NT_PROTECT_VIRTUAL_MEMORY = 0x50,
    WIN64_NT_CREATE_THREAD_EX = 0xc2
};

typedef struct win64_service {
    const char *name;
    enum win64_service_number number;
    unsigned argument_count;
} win64_service;

static const win64_service win64_services[] = {
    {"NtWaitForSingleObject", WIN64_NT_WAIT_FOR_SINGLE_OBJECT, 3u},
    {"NtSetInformationThread", WIN64_NT_SET_INFORMATION_THREAD, 4u},
    {"NtClose", WIN64_NT_CLOSE, 1u},
    {"NtAllocateVirtualMemory", WIN64_NT_ALLOCATE_VIRTUAL_MEMORY, 6u},
    {"NtQueryInformationProcess", WIN64_NT_QUERY_INFORMATION_PROCESS, 5u},
    {"NtDelayExecution", WIN64_NT_DELAY_EXECUTION, 2u},
    {"NtProtectVirtualMemory", WIN64_NT_PROTECT_VIRTUAL_MEMORY, 5u},
    {"NtCreateThreadEx", WIN64_NT_CREATE_THREAD_EX, 11u}
};

static const win64_service *win64_service_export(const xxemul_windows *process, const char *module, const char *name)
{
    if (process->emulator->arch != XXEMUL_ARCH_X86 || process->emulator->mode != XXEMUL_MODE_X86_64 || !win_equal(module, "ntdll.dll")) return NULL;
    for (size_t i = 0u; i < sizeof(win64_services) / sizeof(win64_services[0]); ++i)
        if (strcmp(name, win64_services[i].name) == 0) return &win64_services[i];
    return NULL;
}

static int win_module_exports(xxemul_windows *process, win_module *module)
{
    struct {
        const char *name;
        uint64_t address;
        uint16_t ordinal;
        win_api *api;
    } entries[WIN_MAX_APIS + WIN_CRT_DATA_SYMBOL_COUNT];
    uint8_t *image;
    size_t order[WIN_MAX_APIS + WIN_CRT_DATA_SYMBOL_COUNT], count = 0u, named_count = 0u, i, j, cursor;
    uint32_t ordinal_base = UINT16_MAX, ordinal_end = 0u, next_ordinal = 1u;
    uint32_t optional, directories, section, thunk_rva;
    int wide = win_word_size(process->emulator) == 8u;
    int crtdll = win_equal(module->name, "crtdll.dll");
    int bootstrap = process->emulator->arch == XXEMUL_ARCH_X86 && !wide && win_equal(module->name, "kernel32.dll");
    size_t slot_size = (size_t)WIN_MODULE_STRIDE * (bootstrap ? 2u : 1u);
    uint64_t image_size = slot_size;
    image = (uint8_t *)calloc(1u, slot_size);
    if (image == NULL) return 0;
    for (i = 0u; i < process->api_count; ++i) {
        if (!win_equal(process->apis[i].module, module->name)) continue;
        entries[count].name = process->apis[i].export_unnamed ? NULL : process->apis[i].name;
        entries[count].address = process->apis[i].address;
        entries[count].ordinal = process->apis[i].export_ordinal;
        entries[count].api = &process->apis[i];
        {
            size_t at = (size_t)(entries[count].address - module->base);
            const win64_service *service = win64_service_export(process, module->name, process->apis[i].name);
            if (service) {
                static const uint8_t stub[] = {0x4c, 0x8b, 0xd1, 0xb8, 0, 0, 0, 0, 0x0f, 0x05, 0xc3};
                memcpy(image + at, stub, sizeof(stub)); /* mov r10,rcx; mov eax,number; syscall; ret */
                win_put32(image + at + 4u, (uint32_t)service->number);
            } else if (process->emulator->arch == XXEMUL_ARCH_X86) {
                /* Copied non-native thunks jump to their owning API entry. */
                if (wide) {
                    image[at] = 0xffu;
                    image[at + 1u] = 0x25u; /* jmp qword [rip+0] */
                    win_put64(image + at + 6u, entries[count].address);
                } else {
                    if (entries[count].address > UINT32_MAX) {
                        free(image);
                        return 0;
                    }
                    image[at] = 0x68u;
                    win_put32(image + at + 1u, (uint32_t)entries[count].address);
                    image[at + 5u] = 0xc3u; /* push owner; ret */
                }
            } else {
                /* Existing non-x86 address-dispatched representation;
                 * copied ARM/other-machine stubs are not claimed here. */
                image[at] = 0x90u;
                image[at + 1u] = 0xc3u;
            }
        }
        ++count;
    }
    for (i = 0u; i < sizeof(win_crt_data_exports) / sizeof(win_crt_data_exports[0]); ++i) {
        const char *name = crtdll ? win_crt_data_exports[i].crtdll_name : win_crt_data_exports[i].name;
        if (!name || (!crtdll && !win_export_for_module(module->name, name))) continue;
        entries[count].name = name;
        entries[count].address = win_resolve(process, module->name, name);
        entries[count].ordinal = 0u;
        entries[count].api = NULL;
        /* CRT globals retain their existing shared mutable arena. Other
         * modeled DLLs describe only their own reserved PE allocation. */
        image_size = process->runtime_base + WIN_RUNTIME_SIZE - module->base;
        ++count;
    }
    /* The name table is sorted independently from the sparse ordinal table.
     * Existing named-only modules keep their alphabetical Base=1 ordinals. */
    for (i = 0u; i < count; ++i) {
        if (!entries[i].name) continue;
        j = named_count;
        while (j > 0u && strcmp(entries[order[j - 1u]].name, entries[i].name) > 0) {
            order[j] = order[j - 1u];
            --j;
        }
        order[j] = i;
        ++named_count;
    }
    for (i = 0u; i < count; ++i)
        if (entries[i].ordinal) {
            for (j = 0u; j < i; ++j)
                if (entries[j].ordinal == entries[i].ordinal) {
                    free(image);
                    return 0;
                }
        }
    for (i = 0u; i < named_count; ++i) {
        size_t index = order[i];
        if (entries[index].ordinal) continue;
        for (;;) {
            int used = 0;
            for (j = 0u; j < count; ++j)
                if (entries[j].ordinal == next_ordinal) {
                    used = 1;
                    break;
                }
            if (!used) break;
            if (++next_ordinal > UINT16_MAX) {
                free(image);
                return 0;
            }
        }
        entries[index].ordinal = (uint16_t)next_ordinal++;
    }
    for (i = 0u; i < count; ++i) {
        if (!entries[i].ordinal) {
            free(image);
            return 0;
        }
        if (entries[i].ordinal < ordinal_base) ordinal_base = entries[i].ordinal;
        if (entries[i].ordinal > ordinal_end) ordinal_end = entries[i].ordinal;
    }
    if (!count) ordinal_base = 1u;
    /* Each fixed EAT/name/ordinal array has 512 slots.  Gaps remain zero. */
    if (count > 512u || (count && ordinal_end - ordinal_base >= 512u)) {
        free(image);
        return 0;
    }
    image[0] = 'M';
    image[1] = 'Z';
    win_put32(image + 0x3cu, 0x80u);
    memcpy(image + 0x80u, "PE\0\0", 4u);
    win_put16(image + 0x84u, process->emulator->arch == XXEMUL_ARCH_ARM ? (wide ? 0xaa64u : 0x1c0u) : (wide ? 0x8664u : 0x14cu));
    win_put16(image + 0x86u, (uint16_t)(bootstrap ? 3u : 2u));
    win_put16(image + 0x94u, (uint16_t)(wide ? 0xf0u : 0xe0u));
    win_put16(image + 0x96u, 0x2022u);
    optional = 0x98u;
    directories = optional + (wide ? 112u : 96u);
    win_put16(image + optional, (uint16_t)(wide ? 0x20bu : 0x10bu));
    if (wide) win_put64(image + optional + 24u, module->base);
    else win_put32(image + optional + 28u, (uint32_t)module->base);
    win_put32(image + optional + 32u, 0x1000u);
    win_put32(image + optional + 36u, 0x200u);
    win_put16(image + optional + 40u, 6u);
    win_put16(image + optional + 48u, 6u);
    thunk_rva = (uint32_t)WIN_MODULE_THUNK_RVA;
    win_put32(image + optional + 56u, (uint32_t)image_size);
    win_put32(image + optional + 60u, 0x400u);
    win_put16(image + optional + 68u, 3u);
    win_put32(image + directories - 4u, 16u);
    win_put32(image + directories, 0x1000u);
    win_put32(image + directories + 4u, 0x100u);
    section = optional + (wide ? 0xf0u : 0xe0u);
    memcpy(image + section, ".edata", 6u);
    win_put32(image + section + 8u, 0x7000u);
    win_put32(image + section + 12u, 0x1000u);
    win_put32(image + section + 36u, 0x40000040u);
    /* Synthetic PE storage is an identity raw/RVA layout. All declared raw
     * bytes are present in the mapped slot, including initialized zeros. */
    win_put32(image + section + 16u, 0x7000u);
    win_put32(image + section + 20u, 0x1000u);
    {
        uint32_t text_section = section + 40u;
        memcpy(image + text_section, ".text", 5u);
        win_put32(image + text_section + 8u, WIN_MAX_MODULE_APIS * 16u);
        win_put32(image + text_section + 12u, thunk_rva);
        win_put32(image + text_section + 36u, 0x60000020u);
        win_put32(image + text_section + 16u, WIN_MAX_MODULE_APIS * 16u);
        win_put32(image + text_section + 20u, thunk_rva);
    }
    if (bootstrap) {
        static const uint8_t handler[] = {0xb8, 0x01, 0x00, 0x00, 0x00, 0xc3};
        memcpy(image + section + 80u, ".seh", 4u);
        win_put32(image + section + 88u, 0x1000u);
        win_put32(image + section + 92u, (uint32_t)WIN_BOOTSTRAP_SEH_OFFSET);
        win_put32(image + section + 96u, 0x1000u);
        win_put32(image + section + 100u, (uint32_t)WIN_BOOTSTRAP_SEH_OFFSET);
        win_put32(image + section + 116u, 0x60000020u);
        memcpy(image + WIN_BOOTSTRAP_SEH_OFFSET, handler, sizeof(handler));
    }
    win_put32(image + 0x100cu, 0x1040u);
    win_put32(image + 0x1010u, ordinal_base);
    win_put32(image + 0x1014u, count ? ordinal_end - ordinal_base + 1u : 0u);
    win_put32(image + 0x1018u, (uint32_t)named_count);
    win_put32(image + 0x101cu, count ? 0x1100u : 0u);
    win_put32(image + 0x1020u, named_count ? 0x1900u : 0u);
    win_put32(image + 0x1024u, named_count ? 0x2100u : 0u);
    memcpy(image + 0x1040u, module->name, strlen(module->name) + 1u);
    for (i = 0u; i < count; ++i) win_put32(image + 0x1100u + (entries[i].ordinal - ordinal_base) * 4u, (uint32_t)(entries[i].address - module->base));
    cursor = 0x2500u;
    for (i = 0u; i < named_count; ++i) {
        const char *name = entries[order[i]].name;
        size_t bytes = strlen(name) + 1u;
        if (cursor > (size_t)WIN_MODULE_THUNK_RVA || bytes > (size_t)WIN_MODULE_THUNK_RVA - cursor) {
            free(image);
            return 0;
        }
        win_put32(image + 0x1900u + i * 4u, (uint32_t)cursor);
        win_put16(image + 0x2100u + i * 2u, (uint16_t)(entries[order[i]].ordinal - ordinal_base));
        memcpy(image + cursor, name, bytes);
        cursor += bytes;
    }
    /* Table-walk hardening: protector stubs (FishPE 1.02+ class) iterate the
     * name pointer table with an off-by-one loop count, so slot
     * NumberOfNames is dereferenced too. On real images that slot is the
     * ordinal table (mapped garbage, harmless); here the calloc'd gap would
     * read as RVA 0 and send a strlen into the DOS header. Point every tail
     * slot at the trailing NUL after the last name so the overread hashes an
     * empty string and the walk moves on (2026-12-05). */
    for (i = named_count; i < 512u; ++i) win_put32(image + 0x1900u + i * 4u, (uint32_t)cursor);
    i = (size_t)win_write(process, module->base, image, slot_size);
    if (i) {
        for (j = 0u; j < count; ++j)
            if (entries[j].api) entries[j].api->effective_export_ordinal = entries[j].ordinal;
        module->image_size = image_size;
        free(module->canonical_file);
        module->canonical_file = image;
        module->canonical_file_size = slot_size;
        image = NULL;
    }
    free(image);
    return i != 0u;
}

static int win_loader_module_path(xxemul_windows *process, const win_module *module, char *path, size_t capacity)
{
    size_t index, length;
    const char *relative;
    char root[2048];
    if (!module->real) return snprintf(path, capacity, "C:\\Windows\\System32\\%s", module->name) < (int)capacity;
    if (!win_working_root(process, root, sizeof(root))) return 0;
    length = strlen(root);
    while (length > 1u && root[length - 1u] == '/') --length;
    if (strncmp(module->file_path, root, length) || (module->file_path[length] && module->file_path[length] != '/')) {
        /* A dependent DLL beside an image outside the guest root shares the
         * primary image's root-level alias. */
        char directory[1024], program_dir[1024];
        char *slash;
        size_t ci;
        if (!win_copy(directory, sizeof(directory), module->file_path) || !win_copy(program_dir, sizeof(program_dir), process->program_path)) return 0;
        for (ci = 0; directory[ci]; ++ci) if (directory[ci] == '\\') directory[ci] = '/';
        for (ci = 0; program_dir[ci]; ++ci) if (program_dir[ci] == '\\') program_dir[ci] = '/';
        slash = strrchr(directory, '/');
        if (!slash) return 0;
        *slash = 0;
        slash = strrchr(program_dir, '/');
        if (!slash) return 0;
        *slash = 0;
        if (!win_equal(directory, program_dir)) return 0;
        return snprintf(path, capacity, "C:\\%s", module->name) < (int)capacity;
    }
    relative = module->file_path + length;
    while (*relative == '/' || *relative == '\\') ++relative;
    if (snprintf(path, capacity, "C:\\%s", relative) >= (int)capacity) return 0;
    for (index = 0; path[index]; ++index)
        if (path[index] == '/') path[index] = '\\';
    return 1;
}

static int win_loader_lists(xxemul_windows *process)
{
    uint8_t word = win_word_size(process->emulator);
    uint64_t peb = process->runtime_base + 0x2000u, ldr = process->runtime_base + 0x3000u;
    size_t i, list, count = 1u, order[WIN_MAX_MODULES];
    const char *guest_program = process->guest_program_path;
    for (i = 0u; i < process->module_count; ++i)
        if (process->modules[i].live && !process->modules[i].primary) order[count++ - 1u] = i;
    if (!win_store(process, peb + (word == 8u ? 0x18u : 0x0cu), word, ldr) || !win_store(process, ldr, 4u, word == 8u ? 0x58u : 0x30u) ||
        !win_store(process, ldr + 4u, 1u, 1u))
        return 0;
    for (i = 0u; i < count; ++i) {
        uint64_t entry = process->runtime_base + 0x10000u + i * 0x100u;
        uint64_t text = process->runtime_base + 0x15000u + i * 0x100u;
        win_module *module = i ? &process->modules[order[i - 1u]] : NULL;
        uint64_t base = module ? module->base : process->image_base;
        uint64_t entry_point = module ? (module->entry_rva ? base + module->entry_rva : 0u) : (process->image_entry_rva ? base + process->image_entry_rva : 0u);
        uint64_t name_offset = word == 8u ? 0x48u : 0x24u;
        char full[1024];
        const char *tail;
        size_t length, tail_offset;
        if (!module) {
            if (!win_copy(full, sizeof(full), guest_program)) return 0;
            text = process->runtime_base + 0x17000u;
        } else if (!win_loader_module_path(process, module, full, sizeof(full))) return 0;
        length = strlen(full);
        tail = strrchr(full, '\\');
        tail = tail ? tail + 1u : full;
        tail_offset = (size_t)(tail - full);
        if (module && length >= 128u) {
            uint64_t needed = (length + 1u) * 2u;
            if (module->ldr_name_capacity < needed) {
                uint64_t replacement = win_heap_alloc(process, needed);
                win_allocation *old;
                if (!replacement) return 0;
                old = win_find_allocation(process, module->ldr_name);
                if (old) old->active = 0u;
                module->ldr_name = replacement;
                module->ldr_name_capacity = needed;
            }
            text = module->ldr_name;
        }
        if (!win_store(process, entry + (word == 8u ? 0x30u : 0x18u), word, base) || !win_store(process, entry + (word == 8u ? 0x38u : 0x1cu), word, entry_point) ||
            !win_store(process, entry + (word == 8u ? 0x40u : 0x20u), 4u, module ? module->image_size : process->image_size) ||
            !win_store(process, entry + (word == 8u ? 0x6cu : 0x38u), 2u, module ? (module->references > 0xffffu ? 0xffffu : module->references) : 0xffffu) ||
            !win_store(process, entry + (word == 8u ? 0x6eu : 0x3au), 2u, module && module->tls.present ? module->tls.index : 0xffffu) ||
            !win_write_wide(process, text, full, module && length < 128u ? 128u : 1024u))
            return 0;
        for (list = 0u; list < 2u; ++list) {
            uint64_t descriptor = entry + name_offset + list * (word == 8u ? 16u : 8u);
            uint64_t string_address = text + (list ? tail_offset * 2u : 0u);
            size_t string_length = list ? length - tail_offset : length;
            if (!win_store(process, descriptor, 2u, string_length * 2u) || !win_store(process, descriptor + 2u, 2u, (string_length + 1u) * 2u) ||
                !win_store(process, descriptor + (word == 8u ? 8u : 4u), word, string_address))
                return 0;
        }
    }
    for (list = 0u; list < 3u; ++list) {
        uint64_t head = ldr + (word == 8u ? 0x10u : 0x0cu) + list * word * 2u;
        uint64_t links = list * word * 2u;
        if (list == 2u && !process->main_dll_slot) {
            /* XP PEB_LDR_DATA: neither the executable nor ntdll participates
             * in the DLL initialization-order chain, so its first entry is
             * kernel32.dll. Era shellcode locates kernel32 by walking
             * fs:[0x30] -> Ldr+0x1c -> Flink and reading [link+8]. */
            size_t idxs[WIN_MAX_MODULES], n = 0u, k;
            uint64_t head2 = ldr + (word == 8u ? 0x10u : 0x0cu) + 2u * word * 2u;
            uint64_t base2 = process->runtime_base + 0x10000u + links;
            for (i = 1u; i < count; ++i)
                if (!win_equal(process->modules[order[i - 1u]].name, "ntdll.dll")) idxs[n++] = i;
            if (!n) {
                if (!win_store(process, head2, word, head2) || !win_store(process, head2 + word, word, head2)) return 0;
                continue;
            }
            if (!win_store(process, head2, word, base2 + idxs[0u] * 0x100u) || !win_store(process, head2 + word, word, base2 + idxs[n - 1u] * 0x100u)) return 0;
            for (k = 0u; k < n; ++k) {
                uint64_t node = base2 + idxs[k] * 0x100u;
                uint64_t next = k + 1u < n ? base2 + idxs[k + 1u] * 0x100u : head2;
                uint64_t prev = k ? base2 + idxs[k - 1u] * 0x100u : head2;
                if (!win_store(process, node, word, next) || !win_store(process, node + word, word, prev)) return 0;
            }
            continue;
        }
        if (list == 2u && process->main_dll_slot) {
            size_t member;
            uint64_t first = process->runtime_base + 0x10000u + links + (count > 1u ? 0x100u : 0u);
            uint64_t last = process->runtime_base + 0x10000u + links;
            if (!win_store(process, head, word, first) || !win_store(process, head + word, word, last)) return 0;
            for (member = 0u; member < count; ++member) {
                size_t node_index = member + 1u < count ? member + 1u : 0u;
                uint64_t node = process->runtime_base + 0x10000u + node_index * 0x100u + links;
                uint64_t previous = member ? process->runtime_base + 0x10000u + member * 0x100u + links : head;
                uint64_t next = member + 1u < count ? process->runtime_base + 0x10000u + (member + 2u < count ? member + 2u : 0u) * 0x100u + links : head;
                if (!win_store(process, node, word, next) || !win_store(process, node + word, word, previous)) return 0;
            }
            continue;
        }
        /* The executable participates in load/memory order, but not in the
         * DLL initialization-order chain exposed by PEB_LDR_DATA. */
        size_t members = count - (list == 2u ? 1u : 0u);
        uint64_t first = process->runtime_base + 0x10000u + links + (list == 2u ? 0x100u : 0u);
        uint64_t last = members ? first + (members - 1u) * 0x100u : head;
        if (!members) first = head;
        if (!win_store(process, head, word, first) || !win_store(process, head + word, word, last)) return 0;
        for (i = 0u; i < members; ++i) {
            uint64_t node = first + i * 0x100u;
            if (!win_store(process, node, word, i + 1u == members ? head : node + 0x100u) || !win_store(process, node + word, word, i == 0u ? head : node - 0x100u))
                return 0;
        }
    }
    return 1;
}

static win_module *win_find_module(xxemul_windows *process, const char *name, int create)
{
    char normalized[48];
    const char *base = name, *at;
    size_t i, checkpoint;
    win_module *module;
    if (name == NULL || *name == '\0') return NULL;
    for (at = name; *at != '\0'; ++at)
        if (*at == '/' || *at == '\\') base = at + 1;
    if (!win_copy(normalized, sizeof(normalized), base)) return NULL;
    for (i = 0u; normalized[i] != '\0'; ++i) normalized[i] = (char)tolower((unsigned char)normalized[i]);
    if (strchr(normalized, '.') == NULL) {
        i = strlen(normalized);
        if (i + 5u > sizeof(normalized)) return NULL;
        memcpy(normalized + i, ".dll", 5u);
    }
    for (i = 0u; i < process->module_count; ++i)
        if (process->modules[i].live && win_equal(process->modules[i].name, normalized)) return &process->modules[i];
    /* A UCRT API-set import uses the host module's handle and exports.
     * Keep an explicitly selected guest DLL eligible for native binding. */
    if (win_prefix(normalized, "api-ms-win-crt-") && !win_native_required(process, normalized)) {
        const char *host = win_dll_api_set_host(normalized);
        if (create && win_native_required(process, host)) return win_native_module(process, host);
        return win_find_module(process, host, create);
    }
    if (create && win_native_required(process, normalized)) {
        process->last_error = 120u;
        return NULL;
    }
    if (!create || process->module_count == WIN_MAX_MODULES) return NULL;
    module = &process->modules[process->module_count];
    memcpy(module->name, normalized, strlen(normalized) + 1u);
    module->base = process->runtime_base + WIN_MODULE_OFFSET + process->module_count * WIN_MODULE_STRIDE;
    /* kernel32's internal x86 thread-start handler has its own second code
     * page. Keep all later modeled DLL reservations disjoint and 64-K aligned. */
    if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u) {
        for (i = 0u; i < process->module_count; ++i)
            if (process->modules[i].live && !process->modules[i].real && win_equal(process->modules[i].name, "kernel32.dll")) module->base += WIN_MODULE_STRIDE;
    }
    module->building = 1u;
    module->live = 1u;
    ++process->module_count;
    checkpoint = process->api_count;
    for (i = 0u; i < sizeof(win_explicit_exports) / sizeof(win_explicit_exports[0]); ++i)
        if (win_equal(module->name, win_explicit_exports[i].module) && !win_resolve_spec(process, &win_explicit_exports[i])) goto failed;
    /* Legacy CE aggregation keeps its prior surface/budget. The documented
     * NT DLL catalogue and existing KernelBase/core aliases are initialized
     * before any guest manual export-table walk or lazy named lookup. */
    if (!win_equal(module->name, "coredll.dll"))
        for (i = 0u; i < sizeof(win_catalogue_exports) / sizeof(win_catalogue_exports[0]); ++i)
            if (win_export_for_module(module->name, win_catalogue_exports[i].name) && !win_resolve(process, module->name, win_catalogue_exports[i].name)) goto failed;
    for (i = 0u; i < sizeof(win_export_names) / sizeof(win_export_names[0]); ++i)
        if (win_export_for_module(module->name, win_export_names[i]) && !win_resolve(process, module->name, win_export_names[i])) goto failed;
    for (i = 0u; i < sizeof(win_extra_export_names) / sizeof(win_extra_export_names[0]); ++i)
        if (win_export_for_module(module->name, win_extra_export_names[i]) && !win_resolve(process, module->name, win_extra_export_names[i])) goto failed;
    for (i = 0u; i < sizeof(win_crt_names) / sizeof(win_crt_names[0]); ++i)
        if (win_export_for_module(module->name, win_crt_names[i]) && !win_resolve(process, module->name, win_crt_names[i])) goto failed;
    if (process->emulator->arch == XXEMUL_ARCH_X86 && process->emulator->mode == XXEMUL_MODE_X86_64 && win_equal(module->name, "ntdll.dll")) {
        for (i = 0u; i < sizeof(win64_services) / sizeof(win64_services[0]); ++i)
            if (!win_resolve(process, module->name, win64_services[i].name)) goto failed;
    }
    module->building = 0u;
    if (!win_module_exports(process, module) || (process->loader_ready && !win_loader_lists(process))) goto failed;
    return module;
failed:
    process->api_count = checkpoint;
    --process->module_count;
    free(module->canonical_file);
    memset(module, 0, sizeof(*module));
    return NULL;
}

static uint64_t win_module_handle(xxemul_windows *process, const char *name)
{
    win_module *module;
    if (name == NULL || *name == '\0') return process->image_base;
    module = win_find_module(process, name, 1);
    return module != NULL ? module->base : 0u;
}

static int win_loadable_module(xxemul_windows *process, const char *name)
{
    static const char *const modules[] = {"kernel32.dll", "kernelbase.dll", "ntdll.dll",    "coredll.dll",  "user32.dll",   "gdi32.dll",    "advapi32.dll",
                                          "shell32.dll",  "shlwapi.dll",    "ole32.dll",    "oleaut32.dll", "comdlg32.dll", "comctl32.dll", "winmm.dll",
                                          "msvcrt.dll",   "ucrtbase.dll",   "ws2_32.dll",   "wsock32.dll",  "version.dll",  "rpcrt4.dll",   "secur32.dll",
                                          "crypt32.dll",  "bcrypt.dll",     "wininet.dll",  "winhttp.dll",  "iphlpapi.dll", "psapi.dll",    "imagehlp.dll",
                                          "dbghelp.dll",  "setupapi.dll",   "netapi32.dll", "userenv.dll",  "imm32.dll",    "powrprof.dll", "mpr.dll",
                                          "lz32.dll",     "wintrust.dll",   "dwmapi.dll",   "winspool.drv", "oledlg.dll",   "msimg32.dll",
                                          "mfc42.dll",    "mfc42u.dll",    "riched32.dll", "crtdll.dll", "msacm32.dll"};
    const char *base = name, *at;
    char normalized[48];
    size_t length, index;
    if (!name || !*name) return 0;
    if (win_native_required(process, name)) return 0;
    if (win_find_module(process, name, 0)) return 1;
    for (at = name; *at; ++at)
        if (*at == '/' || *at == '\\') base = at + 1;
    if (!win_copy(normalized, sizeof(normalized), base)) return 0;
    if (!strchr(normalized, '.')) {
        length = strlen(normalized);
        if (length + 5u > sizeof(normalized)) return 0;
        memcpy(normalized + length, ".dll", 5u);
    }
    if (win_equal(normalized, "cabinet.dll")) return process->emulator->arch == XXEMUL_ARCH_X86;
    for (index = 0; index < sizeof(modules) / sizeof(modules[0]); ++index)
        if (win_equal(normalized, modules[index])) return 1;
#if XXEMUL_ENABLE_DOTNET
    if (win_equal(normalized, "mscoree.dll")) return 1;
#endif
    return win_suffix(normalized, ".dll") && (win_prefix(normalized, "api-ms-win-") || win_prefix(normalized, "ext-ms-win-") || win_prefix(normalized, "msvcr") ||
                                              win_prefix(normalized, "msvcp") || win_prefix(normalized, "vcruntime"));
}

static const char *win_module_name(xxemul_windows *process, uint64_t handle)
{
    size_t i;
    for (i = 0u; i < process->module_count; ++i)
        if (process->modules[i].live && process->modules[i].base == handle) return process->modules[i].name;
    /* Accept handles issued by older versions to existing API-only clients;
     * guest module discovery always returns the mapped addresses above. */
    switch (handle) {
        case 0x75000000u: return "coredll.dll";
        case 0x76000000u: return "kernel32.dll";
        case 0x77000000u: return "msvcrt.dll";
        case 0x78000000u: return "ntdll.dll";
        case 0x79000000u: return "user32.dll";
        case 0x7a000000u: return "advapi32.dll";
        case 0x7b000000u: return "shell32.dll";
        case 0x7c000000u: return "powrprof.dll";
        default: return NULL;
    }
}

static int win_host_full_path(const char *source, char *path, size_t capacity)
{
#if defined(_WIN32)
    DWORD length = GetFullPathNameA(source, (DWORD)capacity, path, NULL);
    size_t i;
    if (!length || length >= capacity) return 0;
    for (i = 0u; path[i]; ++i)
        if (path[i] == '\\') path[i] = '/';
    return 1;
#else
    char *resolved = realpath(source, NULL);
    int copied;
    if (!resolved) return 0;
    copied = win_copy(path, capacity, resolved);
    free(resolved);
    return copied;
#endif
}

static int win_working_root(xxemul_windows *process, char *root, size_t capacity)
{
    return win_host_full_path(process->working_directory, root, capacity);
}

static win_module *win_module_file_at(xxemul_windows *process, const char *path, char *canonical, size_t capacity)
{
    static const char prefix[] = "C:\\Windows\\System32\\";
    char normalized[sizeof(prefix) + 48u], declared[sizeof(prefix) + 48u];
    size_t i, length;
    if (!path || (length = strlen(path)) >= sizeof(normalized)) return NULL;
    for (i = 0u; i <= length; ++i) normalized[i] = path[i] == '/' ? '\\' : path[i];
    if (!win_prefix(normalized, prefix)) return NULL;
    for (i = 0u; i < process->module_count; ++i) {
        win_module *module = &process->modules[i];
        if (!module->live || module->real || !module->canonical_file) continue;
        if (snprintf(declared, sizeof(declared), "%s%s", prefix, module->name) < 0) return NULL;
        if (win_equal(normalized, declared)) {
            if (canonical && !win_copy(canonical, capacity, declared)) return NULL;
            return module;
        }
    }
    return NULL;
}

static int win_guest_path(xxemul_windows *process, const char *guest, char *host, size_t capacity)
{
    char relative[1024], combined[2048], program[1024], working[1024], root[2048];
    const char *suffix;
    size_t i, j = 0u, length, root_length, working_length;
    if (!guest || !*guest || !win_copy(program, sizeof(program), process->program_path) || !win_copy(working, sizeof(working), process->working_directory) ||
        !win_working_root(process, root, sizeof(root)))
        return 0;
    for (i = 0u; program[i]; ++i)
        if (program[i] == '\\') program[i] = '/';
    for (i = 0u; working[i]; ++i)
        if (working[i] == '\\') working[i] = '/';
    for (i = 0u; guest[i]; ++i) {
        if (i + 1u >= sizeof(relative)) return 0;
        relative[i] = guest[i] == '\\' ? '/' : guest[i];
    }
    relative[i] = 0;
    if (win_equal(relative, program) ||
        (!strchr(process->guest_program_path + 3u, '\\') && win_main_program_name(process, guest) &&
         (strlen(process->guest_directory) <= 3u || relative[0] == '/' || relative[1] == ':')))
        return win_copy(host, capacity, process->program_path);
    root_length = strlen(root);
    while (root_length > 1u && root[root_length - 1u] == '/') root[--root_length] = 0;
    working_length = strlen(working);
    while (working_length > 1u && working[working_length - 1u] == '/') working[--working_length] = 0;
    suffix = relative;
    /* Accept paths previously returned by GetCurrentDirectory, but never
     * pass a drive-qualified guest string straight to the host filesystem. */
    if (!strncmp(relative, root, root_length) && (!relative[root_length] || relative[root_length] == '/')) suffix += root_length;
    else if (!strncmp(relative, working, working_length) && (!relative[working_length] || relative[working_length] == '/')) suffix += working_length;
    else {
        if (relative[0] == '/' && relative[1] == '/') return 0;
        if (relative[1] == ':') {
            if (tolower((unsigned char)relative[0]) != 'c') return 0;
            suffix += 2u;
        }
        if (*suffix != '/' && strlen(process->guest_directory) > 3u) {
            size_t cwd_length = strlen(process->guest_directory + 3u);
            size_t suffix_length = strlen(suffix);
            if (cwd_length + suffix_length + 2u > sizeof(combined)) return 0;
            memcpy(combined, process->guest_directory + 3u, cwd_length);
            combined[cwd_length] = '/';
            memcpy(combined + cwd_length + 1u, suffix, suffix_length + 1u);
            for (i = 0u; combined[i]; ++i)
                if (combined[i] == '\\') combined[i] = '/';
            suffix = combined;
        }
    }
    while (*suffix == '/') ++suffix;
    length = strlen(suffix);
    if (strchr(suffix, ':')) return 0;
    for (i = 0u; i <= length;) {
        size_t start = i, count;
        while (i < length && suffix[i] != '/') ++i;
        count = i - start;
        if (count == 2u && suffix[start] == '.' && suffix[start + 1u] == '.') {
            if (!j) return 0;
            while (j && relative[j - 1u] != '/') --j;
            if (j) --j;
        } else if (count && !(count == 1u && suffix[start] == '.')) {
            if (j && j + 1u < sizeof(relative)) relative[j++] = '/';
            if (count >= sizeof(relative) - j) return 0;
            memmove(relative + j, suffix + start, count);
            j += count;
        }
        if (i == length) break;
        ++i;
    }
    relative[j] = 0;
    /* Canonical modeled files belong to the immutable virtual namespace.
     * Do not let any host-path operation mutate or substitute a shadow file,
     * including paths normalized through relative/dot components above. */
    memcpy(combined, "C:\\", 3u);
    memcpy(combined + 3u, relative, j + 1u);
    if (win_module_file_at(process, combined, NULL, 0u)) return 0;
    if (root_length + (j ? 1u : 0u) + j >= capacity) return 0;
    memcpy(host, root, root_length + 1u);
    if (j) {
        host[root_length] = '/';
        memcpy(host + root_length + 1u, relative, j + 1u);
    }
    /* Every existing component is checked, including a final file symlink.
     * Temporary creation additionally uses descriptor-relative O_NOFOLLOW. */
    for (i = root_length + 1u; j && i <= strlen(host); ++i) {
        if (!host[i] || host[i] == '/') {
            char saved = host[i];
            host[i] = 0;
#if defined(_WIN32)
            {
                DWORD attributes = GetFileAttributesA(host);
                if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                    host[i] = saved;
                    return 0;
                }
                if (attributes == INVALID_FILE_ATTRIBUTES && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND) {
                    host[i] = saved;
                    return 0;
                }
            }
#else
            {
                struct stat attributes;
                if (lstat(host, &attributes) == 0) {
                    if (S_ISLNK(attributes.st_mode)) {
                        host[i] = saved;
                        return 0;
                    }
                } else if (errno != ENOENT && errno != ENOTDIR) {
                    host[i] = saved;
                    return 0;
                }
            }
#endif
            host[i] = saved;
            if (!saved) break;
        }
    }
    return 1;
}

#include "xxemul_windows_fls.inc"
#include "xxemul_windows_dll.inc"

static int win_memory_span(const xxemul_windows *process, uint64_t address, uint64_t count)
{
    uint64_t base = process->emulator->region_address, size = process->emulator->region_size;
    return address >= base && count <= size && address - base <= size - count;
}

#include "xxemul_windows_memory.inc"

static uint16_t win_reg_fold(uint16_t c)
{
    if ((c >= 'A' && c <= 'Z') || (c >= 0xc0u && c <= 0xdeu && c != 0xd7u) || (c >= 0x410u && c <= 0x42fu)) return (uint16_t)(c + 32u);
    return c;
}

static uint16_t win_reg_ansi(uint8_t c)
{
    static const uint16_t cp1252[32] = {0x20ac, 0x81,   0x201a, 0x192,  0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
                                        0x90,   0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
    return c >= 0x80u && c < 0xa0u ? cp1252[c - 0x80u] : c;
}

static uint8_t win_reg_unansi(uint16_t c)
{
    unsigned i;
    if (c < 0x80u || (c >= 0xa0u && c <= 0xffu)) return (uint8_t)c;
    for (i = 0x80u; i < 0xa0u; ++i)
        if (win_reg_ansi((uint8_t)i) == c) return (uint8_t)i;
    return '?';
}

#include "xxemul_windows_environment.inc"
#include "xxemul_windows_drive_space.inc"
#include "xxemul_windows_shell_folders.inc"

static uint32_t win_reg_name(xxemul_windows *process, uint64_t address, int wide, uint16_t *name, size_t capacity, int optional)
{
    size_t i;
    if (address == 0u) {
        name[0] = 0u;
        return optional ? 0u : 87u;
    }
    for (i = 0u; i < capacity; ++i) {
        uint64_t c;
        if (address > UINT64_MAX - i * (wide ? 2u : 1u) || !win_load(process, address + i * (wide ? 2u : 1u), (uint8_t)(wide ? 2u : 1u), &c)) return 998u;
        name[i] = wide ? (uint16_t)c : win_reg_ansi((uint8_t)c);
        if (c == 0u) return 0u;
    }
    return 206u;
}

static int win_reg_name_equal(const uint16_t *a, const uint16_t *b)
{
    while (*a && *b) {
        if (win_reg_fold(*a++) != win_reg_fold(*b++)) return 0;
    }
    return *a == *b;
}

#include "xxemul_windows_registry_ini.inc"
#include "xxemul_windows_registry_file.inc"

xxemul_status xxemul_windows_attach_registry_file(xxemul_windows *process, const char *path)
{
    if (process->registry_shared || process->process_tree || process->registry.key_count != WIN_REG_ROOTS ||
        process->registry.value_count || process->registry_next_handle != 0x10000u)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!path) {
        process->registry_shared = 1;
        return XXEMUL_STATUS_OK;
    }

    win_registry *loaded = (win_registry *)calloc(1u, sizeof(*loaded));
    if (!loaded) return XXEMUL_STATUS_OUT_OF_MEMORY;
    loaded->key_count = WIN_REG_ROOTS;
    xxemul_status status = win_registry_file_open(path, loaded, &process->registry_file);
    if (status == XXEMUL_STATUS_OK) {
        process->registry = *loaded;
        process->registry_shared = 1;
    } else {
        for (size_t i = 0u; i < loaded->value_count; ++i) free(loaded->values[i].data);
    }
    free(loaded);
    return status;
}

/* Registered messages live for the modeled session (one process tree),
 * independently of the thread/process which first registered their names. */
static xxemul_status win_register_window_message(xxemul_windows *process, uint64_t address, int wide, uint64_t *result)
{
    uint16_t name[256], link;
    uint32_t error, hash = UINT32_C(2166136261), bucket;
    size_t length;
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    win_registered_message_registry *registry;
    win_registered_message *entry;
    *result = 0u;
    error = win_reg_name(process, address, wide, name, sizeof(name) / sizeof(name[0]), 0);
    if (error || !name[0]) {
        process->last_error = error == 998u ? 998u : 87u;
        return XXEMUL_STATUS_OK;
    }
    for (length = 0u; name[length]; ++length) {
        uint16_t c = win_reg_fold(name[length]);
        hash = (hash ^ (uint8_t)c) * UINT32_C(16777619);
        hash = (hash ^ (uint8_t)(c >> 8u)) * UINT32_C(16777619);
    }
    if (!owner) return XXEMUL_STATUS_INVALID_ARGUMENT;
    registry = owner->registered_messages;
    if (!registry) {
        registry = (win_registered_message_registry *)calloc(1u, sizeof(*registry));
        if (!registry) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        owner->registered_messages = registry;
    }
    bucket = hash & (WIN_REGISTERED_MESSAGE_BUCKETS - 1u);
    for (link = registry->buckets[bucket]; link; link = registry->entries[link - 1u].next) {
        entry = &registry->entries[link - 1u];
        if (entry->hash == hash && win_reg_name_equal(entry->name, name)) {
            *result = 0xc000u + link - 1u;
            return XXEMUL_STATUS_OK;
        }
    }
    if (registry->count == WIN_REGISTERED_MESSAGES) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    entry = &registry->entries[registry->count];
    entry->name = (uint16_t *)malloc((length + 1u) * sizeof(name[0]));
    if (!entry->name) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    memcpy(entry->name, name, (length + 1u) * sizeof(name[0]));
    entry->hash = hash;
    entry->next = registry->buckets[bucket];
    registry->buckets[bucket] = (uint16_t)(registry->count + 1u);
    *result = 0xc000u + registry->count++;
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_atoms.inc"

static int win_reg_root(uint64_t h)
{
    uint32_t low = (uint32_t)h;
    if ((h >> 32u) != 0u && (h >> 32u) != UINT32_MAX) return -1;
    if (low >= 0x80000000u && low <= 0x80000006u && low != 0x80000004u && low != 0x80000006u) return (int)(low - 0x80000000u);
    return -1;
}

static int win_reg_key_for_handle(xxemul_windows *process, uint64_t h, uint32_t access)
{
    size_t i;
    int root = win_reg_root(h);
    if (root >= 0) return root;
    for (i = 0u; i < WIN_REG_HANDLES; ++i) {
        win_reg_handle *entry = &process->registry_handles[i];
        if (entry->id == h && h != 0u) {
            if (entry->key == UINT32_MAX) return -3;
            return (entry->access & access) == access ? (int)entry->key : -2;
        }
    }
    return -1;
}

static uint32_t win_reg_handle_error(int key)
{
    if (key == -3) return 1018u; /* ERROR_KEY_DELETED */
    return key == -2 ? 5u : 6u;
}

static uint32_t win_registry_find_path(win_registry *registry, const uint16_t *path, int create, int volatile_key, int *key)
{
    size_t at = 0u, depth = 0u;
    if (path[0] == '\\') return 161u; /* ERROR_BAD_PATHNAME */
    while (path[at]) {
        uint16_t component[WIN_REG_NAME];
        size_t length = 0u, next;
        if (++depth > 32u) return 206u;
        while (path[at] && path[at] != '\\') {
            if (length + 1u >= WIN_REG_NAME) return 206u;
            component[length++] = path[at++];
        }
        if (!length) return 87u;
        component[length] = 0u;
        while (path[at] == '\\') ++at;

        for (next = WIN_REG_ROOTS; next < registry->key_count; ++next) {
            win_reg_key *candidate = &registry->keys[next];
            if (candidate->parent == (uint32_t)*key && win_reg_name_equal(candidate->name, component)) break;
        }
        if (next == registry->key_count) {
            if (!create) return 2u;
            if (next == WIN_REG_KEYS) return 8u;
            win_reg_key *added = &registry->keys[next];
            added->parent = (uint32_t)*key;
            added->volatile_key = (uint8_t)(volatile_key || registry->keys[*key].volatile_key);
            memcpy(added->name, component, (length + 1u) * sizeof(uint16_t));
            ++registry->key_count;
        }
        *key = (int)next;
    }
    return 0u;
}

static uint32_t win_registry_commit(const xxemul_windows *owner, const win_registry *registry)
{
    xxemul_status status = win_registry_file_save(owner->registry_file, registry);
    if (status == XXEMUL_STATUS_OK) return 0u;
    return status == XXEMUL_STATUS_OUT_OF_MEMORY ? 8u : 1016u; /* ERROR_REGISTRY_IO_FAILED */
}

#include "xxemul_windows_reg_enum.inc"
#include "xxemul_windows_reg_delete.inc"

static uint32_t win_registry_call(xxemul_windows *process, const char *name, const uint64_t *arg)
{
    xxemul_windows *owner = process->process_tree ? process->process_tree->root : process;
    if (!owner->registry_shared) owner = process;
    win_registry *registry = &owner->registry;
    int wide = win_suffix(name, "W"), key;
    uint16_t value_name[WIN_REG_NAME] = {0}, path[WIN_REG_PATH];
    size_t i, slot;
    uint32_t error;
    if (win_equal(name, "RegEnumKeyExA") || win_equal(name, "RegEnumKeyExW"))
        return win_registry_enum_key(process, registry, arg, wide);
    if (win_equal(name, "RegDeleteKeyA") || win_equal(name, "RegDeleteKeyW"))
        return win_registry_delete_key(process, owner, arg, wide);
    if (strcmp(name, "RegCreateKeyA") == 0 || strcmp(name, "RegCreateKeyW") == 0) {
        if (win_reg_root(arg[0]) >= 0) {
            uint64_t first = 0u;
            if (arg[1] && !win_load(process, arg[1], (uint8_t)(wide ? 2u : 1u), &first)) return 998u;
            if (!first) {
                if (!arg[2]) return 87u;
                return win_store(process, arg[2], win_word_size(process->emulator), arg[0]) ? 0u : 998u;
            }
        }
        uint64_t expanded[9] = {arg[0], arg[1], 0u, 0u, 0u, 0xf003fu, 0u, arg[2], 0u};
        return win_registry_call(process, wide ? "RegCreateKeyExW" : "RegCreateKeyExA", expanded);
    }
    if (strcmp(name, "RegOpenKeyA") == 0 || strcmp(name, "RegOpenKeyW") == 0) {
        uint64_t first = 0u;
        uint64_t expanded[5] = {arg[0], arg[1], 0u, 0xf003fu, arg[2]};
        if (!arg[2]) return 87u;
        if (!win_memory_span(process, arg[2], win_word_size(process->emulator))) return 998u;
        key = win_reg_key_for_handle(process, arg[0], 0u);
        if (key < 0) return win_reg_handle_error(key);
        if (arg[1] && !win_load(process, arg[1], (uint8_t)(wide ? 2u : 1u), &first)) return 998u;
        /* The legacy API preserves the original handle for an empty subkey.
         * The process-local registry has no ACLs; maximum allowed access is
         * the existing modeled key-access mask. No key is created here. */
        if (!first) {
            return win_store(process, arg[2], win_word_size(process->emulator), arg[0]) ? 0u : 998u;
        }
        return win_registry_call(process, wide ? "RegOpenKeyExW" : "RegOpenKeyExA", expanded);
    }
    if (strcmp(name, "RegCloseKey") == 0) {
        if (win_reg_root(arg[0]) >= 0) return 0u;
        for (i = 0u; i < WIN_REG_HANDLES; ++i)
            if (process->registry_handles[i].id == arg[0] && arg[0] != 0u) {
                memset(&process->registry_handles[i], 0, sizeof(process->registry_handles[i]));
                return 0u;
            }
        return 6u;
    }
    if (win_prefix(name, "RegCreateKeyEx") || win_prefix(name, "RegOpenKeyEx")) {
        int create = win_prefix(name, "RegCreateKeyEx");
        uint64_t output = arg[create ? 7u : 4u], disposition = create ? arg[8] : 0u;
        uint32_t access = (uint32_t)arg[create ? 5u : 3u];
        size_t old_count = registry->key_count;
        key = win_reg_key_for_handle(process, arg[0], 0u);
        if (key < 0) return win_reg_handle_error(key);
        if ((uint32_t)arg[2] != 0u || (create && ((uint32_t)arg[4] & ~UINT32_C(1)) != 0u)) return 87u;
        if (output == 0u) return 87u;
        if (!win_memory_span(process, output, win_word_size(process->emulator)) || (disposition && !win_memory_span(process, disposition, 4u))) return 998u;
        error = win_reg_name(process, arg[1], wide, path, WIN_REG_PATH, !create);
        if (error) return error;
        for (slot = 0u; slot < WIN_REG_HANDLES && process->registry_handles[slot].id; ++slot) {
        }
        if (slot == WIN_REG_HANDLES || process->registry_next_handle == UINT32_MAX) return 8u;
        error = win_registry_find_path(registry, path, create, create && (arg[4] & 1u), &key);
        if (!error && owner->registry_file && registry->key_count != old_count && !registry->keys[key].volatile_key)
            error = win_registry_commit(owner, registry);
        if (error) {
            registry->key_count = old_count;
            return error;
        }
        process->registry_handles[slot].id = ++process->registry_next_handle;
        process->registry_handles[slot].key = (uint32_t)key;
        process->registry_handles[slot].access = access;
        (void)win_store(process, output, win_word_size(process->emulator), process->registry_handles[slot].id);
        if (disposition) (void)win_store(process, disposition, 4u, registry->key_count == old_count ? 2u : 1u);
        return 0u;
    }
    key = win_reg_key_for_handle(process, arg[0], win_prefix(name, "RegSetValueEx") ? 2u : 1u);
    if (key < 0) return win_reg_handle_error(key);
    if (arg[2] != 0u) return 87u;
    error = win_reg_name(process, arg[1], wide, value_name, WIN_REG_NAME, 1);
    if (error) return error;
    for (slot = 0u; slot < registry->value_count; ++slot) {
        win_reg_value *value = &registry->values[slot];
        if (value->key == (uint32_t)key && win_reg_name_equal(value->name, value_name)) break;
    }
    if (win_prefix(name, "RegSetValueEx")) {
        uint32_t type = (uint32_t)arg[3], size = (uint32_t)arg[5];
        size_t stored_size = size, old_size = slot < registry->value_count ? registry->values[slot].size : 0u;
        int string = type == 1u || type == 2u || type == 7u;
        uint8_t *data;
        win_reg_value *value;
        if (size > WIN_REG_DATA || (size && !arg[4])) return 87u;
        if (size && !win_memory_span(process, arg[4], size)) return 998u;
        if (string && wide && (size & 1u)) return 87u;
        if (string && !wide) stored_size *= 2u;
        if (slot == WIN_REG_VALUES || stored_size > WIN_REG_DATA || registry->bytes - old_size > WIN_REG_TOTAL - stored_size) return 8u;
        data = (uint8_t *)malloc(stored_size ? stored_size : 1u);
        if (!data) return 8u;
        if (string && !wide) {
            for (i = 0u; i < size; ++i) {
                uint64_t c;
                if (!win_load(process, arg[4] + i, 1u, &c)) {
                    free(data);
                    return 998u;
                }
                win_put16(data + i * 2u, win_reg_ansi((uint8_t)c));
            }
        } else if (size && !win_read(process, arg[4], data, size)) {
            free(data);
            return 998u;
        }
        value = &registry->values[slot];
        win_reg_value previous = *value;
        int added = slot == registry->value_count;
        if (added) {
            ++registry->value_count;
            value->key = (uint32_t)key;
            memcpy(value->name, value_name, sizeof(value_name));
        }
        value->data = data;
        value->size = stored_size;
        value->type = type;
        registry->bytes = registry->bytes - old_size + stored_size;
        if (owner->registry_file && !registry->keys[key].volatile_key) {
            error = win_registry_commit(owner, registry);
            if (error) {
                *value = previous;
                registry->value_count -= added;
                registry->bytes = registry->bytes - stored_size + old_size;
                free(data);
                return error;
            }
        }
        free(previous.data);
        return 0u;
    }
    if (slot == registry->value_count) return 2u;
    {
        win_reg_value *value = &registry->values[slot];
        size_t required = value->size;
        int convert = !wide && (value->type == 1u || value->type == 2u || value->type == 7u);
        uint64_t capacity = 0u;
        if (convert) required /= 2u;
        if (arg[4] && !arg[5]) return 87u;
        if ((arg[3] && !win_memory_span(process, arg[3], 4u)) || (arg[5] && !win_memory_span(process, arg[5], 4u))) return 998u;
        if (arg[5] && !win_load(process, arg[5], 4u, &capacity)) return 998u;
        if (arg[4] && capacity >= required && !win_memory_span(process, arg[4], required)) return 998u;
        if (arg[3]) (void)win_store(process, arg[3], 4u, value->type);
        if (arg[5]) (void)win_store(process, arg[5], 4u, required);
        if (!arg[4]) return 0u;
        if (capacity < required) return 234u;
        if (convert) {
            for (i = 0u; i < required; ++i) (void)win_store(process, arg[4] + i, 1u, win_reg_unansi(win_le16(value->data + i * 2u)));
        } else if (required) (void)win_write(process, arg[4], value->data, required);
        return 0u;
    }
}

static uint32_t win_temp_error(int error)
{
    if (error == EEXIST) return 80u;
    if (error == ENOENT || error == ENOTDIR) return 3u;
    if (error == EACCES || error == EPERM || error == ELOOP) return 5u;
    return 31u;
}

static uint32_t win_create_empty_file(xxemul_windows *process, const char *guest, uint32_t attributes)
{
    char host[2048];
    if (!win_guest_path(process, guest, host, sizeof(host))) return 3u;
#if defined(_WIN32)
    {
        HANDLE file = CreateFileA(host, GENERIC_WRITE, 0, NULL, CREATE_NEW, attributes | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (file == INVALID_HANDLE_VALUE) return (uint32_t)GetLastError();
        CloseHandle(file);
        return 0u;
    }
#else
    {
        char root[2048], relative[2048], *part, *next;
        size_t length;
        int directory, file, saved;
        (void)attributes;
        if (!win_working_root(process, root, sizeof(root))) return 3u;
        length = strlen(root);
        if (strncmp(host, root, length) || host[length] != '/' || !win_copy(relative, sizeof(relative), host + length + 1u)) return 3u;
        directory = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        if (directory < 0) return win_temp_error(errno);
        part = relative;
        while ((next = strchr(part, '/')) != NULL) {
            int child;
            *next = 0;
            child = openat(directory, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
            saved = errno;
            close(directory);
            if (child < 0) return win_temp_error(saved);
            directory = child;
            part = next + 1;
        }
        file = openat(directory, part, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW, 0600);
        saved = errno;
        close(directory);
        if (file < 0) return win_temp_error(saved);
        if (close(file)) return win_temp_error(errno);
        return 0u;
    }
#endif
}

static xxemul_status win_temp_call(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    int wide = win_suffix(name, "W");
    char path[1024], prefix[1024], output[260];
    size_t length, i;
    *result = 0u;
    if (win_prefix(name, "GetTempPath")) {
        static const char *const variables[] = {"TMP", "TEMP", "USERPROFILE"};
        const char *found = NULL;
        size_t variable, offset;
        for (variable = 0u; variable < 3u && !found; ++variable) {
            for (offset = 0u; offset + 1u < process->environment_size && process->environment_data[offset];) {
                const char *entry = process->environment_data + offset;
                if (win_environment_match(entry, variables[variable])) {
                    const char *value = strchr(entry, '=') + 1;
                    if (*value) found = value;
                    break;
                }
                offset += strlen(entry) + 1u;
            }
        }
        if (!found) found = "C:\\";
        if (strlen(found) + 5u >= sizeof(path)) {
            process->last_error = 206u;
            return XXEMUL_STATUS_OK;
        }
        if (found[0] != '/' && found[0] != '\\' && !(found[0] && found[1] == ':')) {
            memcpy(path, "C:\\", 3u);
            memcpy(path + 3u, found, strlen(found) + 1u);
        } else memcpy(path, found, strlen(found) + 1u);
        length = strlen(path);
        for (i = 0u; i < length; ++i)
            if (path[i] == '/') path[i] = '\\';
        if (length && path[length - 1u] != '\\') path[length++] = '\\';
        path[length] = 0;
        if (length >= 260u) {
            process->last_error = 206u;
            return XXEMUL_STATUS_OK;
        }
        if ((uint32_t)arg[0] <= length) {
            *result = length + 1u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[1] || !win_memory_span(process, arg[1], (length + 1u) * (wide ? 2u : 1u))) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        if (wide) (void)win_write_wide(process, arg[1], path, length + 1u);
        else (void)win_write(process, arg[1], path, length + 1u);
        *result = length;
        return XXEMUL_STATUS_OK;
    }
    if (!arg[0] || !arg[1] || !arg[3]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_string(process, arg[0], path, sizeof(path), wide) || !win_guest_string(process, arg[1], prefix, sizeof(prefix), wide)) {
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    length = strlen(path);
    if (!length || length > 246u) {
        process->last_error = length ? 111u : 3u;
        return XXEMUL_STATUS_OK;
    }
    prefix[3] = 0;
    for (i = 0u; prefix[i]; ++i)
        if ((unsigned char)prefix[i] < 32u || strchr("\\/:*?\"<>|", prefix[i])) {
            process->last_error = 123u;
            return XXEMUL_STATUS_OK;
        }
    {
        uint32_t unique = (uint32_t)arg[2];
        unsigned attempt;
        for (attempt = 0u; attempt < (unique ? 1u : 65535u); ++attempt) {
            uint32_t number = unique ? unique & 0xffffu : (++process->temp_counter & 0xffffu);
            uint32_t error;
            if (!unique && !number) number = ++process->temp_counter & 0xffffu;
            if (snprintf(output, sizeof(output), "%s%s%s%04X.TMP", path, path[length - 1u] == '/' || path[length - 1u] == '\\' ? "" : "\\", prefix, number) >=
                (int)sizeof(output)) {
                process->last_error = 111u;
                return XXEMUL_STATUS_OK;
            }
            /* Validate the exact write span before creating anything. */
            if (!win_memory_span(process, arg[3], (strlen(output) + 1u) * (wide ? 2u : 1u))) {
                process->last_error = 998u;
                return XXEMUL_STATUS_OK;
            }
            if (unique) {
                char host[2048];
                if (!win_guest_path(process, output, host, sizeof(host))) {
                    process->last_error = 3u;
                    return XXEMUL_STATUS_OK;
                }
                error = 0u;
            } else error = win_create_empty_file(process, output, 0x100u); /* FILE_ATTRIBUTE_TEMPORARY */
            if (!error) {
                if (wide) (void)win_write_wide(process, arg[3], output, 260u);
                else (void)win_write(process, arg[3], output, strlen(output) + 1u);
                *result = unique ? unique : number;
                return XXEMUL_STATUS_OK;
            }
            if (error != 80u && error != 183u) {
                process->last_error = error;
                return XXEMUL_STATUS_OK;
            }
        }
        process->last_error = 80u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_change_host_directory(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    char guest[1024], host[2048], root[2048];
    int removing = win_prefix(name, "RemoveDirectory");
    *result = 0u;
    if (!arg[0] || !win_guest_string(process, arg[0], guest, sizeof(guest), win_suffix(name, "W"))) {
        process->last_error = arg[0] ? 998u : 3u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_path(process, guest, host, sizeof(host)) || !win_working_root(process, root, sizeof(root))) {
        process->last_error = 3u;
        return XXEMUL_STATUS_OK;
    }
    size_t root_length = strlen(root);
    while (root_length > 1u && root[root_length - 1u] == '/') root[--root_length] = '\0';
    if (win_equal(root, host)) {
        process->last_error = removing ? 5u : 183u;
        return XXEMUL_STATUS_OK;
    }

#if defined(_WIN32)
    if (removing ? RemoveDirectoryA(host) : CreateDirectoryA(host, NULL)) *result = 1u;
    else process->last_error = (uint32_t)GetLastError();
#else
    if ((removing ? rmdir(host) : mkdir(host, 0700)) == 0) *result = 1u;
    else if (errno == EEXIST) process->last_error = removing ? 145u : 183u;
    else if (errno == ENOTEMPTY) process->last_error = 145u;
    else if (errno == ENOTDIR && removing) process->last_error = 267u;
    else process->last_error = win_temp_error(errno);
#endif
    return XXEMUL_STATUS_OK;
}

static uint32_t win_commit_error(int error)
{
    if (error == ENOENT) return 2u;
    if (error == ENOTDIR) return 3u;
    if (error == EEXIST) return 80u;
    if (error == EACCES || error == EPERM || error == ELOOP || error == EISDIR) return 5u;
    if (error == EBADF) return 6u;
    if (error == ENOMEM) return 8u;
    if (error == ENOSPC) return 112u;
    if (error == EINVAL) return 87u;
    return 31u;
}

#if !defined(_WIN32)
static int win_commit_open(xxemul_windows *process, const char *host, int flags, mode_t mode)
{
    char root[2048], relative[2048], *part, *next;
    size_t length;
    int directory, file, saved;
    if (!win_working_root(process, root, sizeof(root))) {
        errno = ENOENT;
        return -1;
    }
    length = strlen(root);
    if (strncmp(host, root, length) || host[length] != '/') {
        if ((flags & O_ACCMODE) == O_RDONLY && win_equal(host, process->program_path)) return open(host, flags | O_NOFOLLOW | O_NONBLOCK, mode);
        errno = EACCES;
        return -1;
    }
    if (!win_copy(relative, sizeof(relative), host + length + 1u)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    directory = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (directory < 0) return -1;
    part = relative;
    while ((next = strchr(part, '/')) != NULL) {
        int child;
        *next = 0;
        child = openat(directory, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        saved = errno;
        close(directory);
        if (child < 0) {
            errno = saved == ENOENT ? ENOTDIR : saved;
            return -1;
        }
        directory = child;
        part = next + 1;
    }
    file = openat(directory, part, flags | O_NOFOLLOW | O_NONBLOCK, mode);
    saved = errno;
    close(directory);
    errno = saved;
    return file;
}
#endif

#if !defined(_WIN32)
static win_file_attribute *win_file_attribute_at(xxemul_windows *process, const char *path, const struct stat *info, int create)
{
    size_t i, empty = WIN_FILE_ATTRIBUTE_SLOTS;
    for (i = 0u; i < WIN_FILE_ATTRIBUTE_SLOTS; ++i) {
        win_file_attribute *entry = &process->file_attributes[i];
        if (entry->used && !strcmp(entry->path, path)) {
            if (entry->device == (uint64_t)info->st_dev && entry->inode == (uint64_t)info->st_ino) return entry;
            entry->used = 0u;
        }
        if (!entry->used && empty == WIN_FILE_ATTRIBUTE_SLOTS) empty = i;
    }
    if (create && empty < WIN_FILE_ATTRIBUTE_SLOTS) {
        win_file_attribute *entry = &process->file_attributes[empty];
        memset(entry, 0, sizeof(*entry));
        if (!win_copy(entry->path, sizeof(entry->path), path)) return NULL;
        entry->used = 1u;
        entry->device = (uint64_t)info->st_dev;
        entry->inode = (uint64_t)info->st_ino;
        return entry;
    }
    return NULL;
}

static int win_copy_file_attributes(xxemul_windows *process, const char *from, const char *to, const struct stat *source, const struct stat *destination)
{
    win_file_attribute *original = win_file_attribute_at(process, from, source, 0);
    win_file_attribute *target = win_file_attribute_at(process, to, destination, original != NULL);
    if (original && !target) return 0;
    if (target) {
        if (original) {
            target->logical = original->logical;
            target->write_bits = original->write_bits;
        } else target->used = 0u;
    }
    return 1;
}
#endif

static void win_forget_file_attributes(xxemul_windows *process, const char *path)
{
    size_t i;
    for (i = 0u; i < WIN_FILE_ATTRIBUTE_SLOTS; ++i)
        if (process->file_attributes[i].used && !strcmp(process->file_attributes[i].path, path)) process->file_attributes[i].used = 0u;
}

static uint32_t win_set_file_attributes(xxemul_windows *process, const char *guest, uint32_t flags)
{
    char host[2048];
    if (!win_guest_path(process, guest, host, sizeof(host))) return 5u;
#if defined(_WIN32)
    return SetFileAttributesA(host, flags) ? 0u : (uint32_t)GetLastError();
#else
    {
        struct stat info;
        win_file_attribute *entry;
        mode_t mode, writes;
        int fd = -1, saved;
        if ((flags & ~UINT32_C(0xa1)) != 0u) return 50u;
        if ((flags & 0x80u) && flags != 0x80u) return 87u;
        fd = win_commit_open(process, host, O_RDONLY, 0);
        if (fd < 0 && errno == EACCES) fd = win_commit_open(process, host, O_WRONLY, 0);
        if (fd < 0) return win_commit_error(errno);
        if (fstat(fd, &info) || !S_ISREG(info.st_mode)) {
            close(fd);
            return 50u;
        }
        entry = win_file_attribute_at(process, host, &info, 1);
        if (!entry) {
            close(fd);
            return 8u;
        }
        writes = info.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH);
        mode = info.st_mode;
        if (flags & 1u) {
            if (writes) entry->write_bits = (uint32_t)writes;
            mode &= (mode_t) ~(S_IWUSR | S_IWGRP | S_IWOTH);
        } else if (!writes) mode |= entry->write_bits ? (mode_t)entry->write_bits : S_IWUSR;
        if (fchmod(fd, mode)) {
            saved = errno;
            close(fd);
            return win_commit_error(saved);
        }
        if (close(fd)) return win_commit_error(errno);
        entry->logical = flags & 0x20u;
        return 0u;
    }
#endif
}

static uint32_t win_copy_file(xxemul_windows *process, const char *source, const char *destination, int fail_if_exists)
{
    char from[2048], to[2048];
    if (!win_guest_path(process, source, from, sizeof(from)) || !win_guest_path(process, destination, to, sizeof(to))) return 5u;
    if (win_equal(to, process->program_path)) return 5u;
#if defined(_WIN32)
    return CopyFileA(from, to, fail_if_exists) ? 0u : (uint32_t)GetLastError();
#else
    {
        int input = -1, output = -1;
        uint32_t error = 0u;
        struct stat original, target;
        uint8_t buffer[0x8000];
        input = win_commit_open(process, from, O_RDONLY, 0);
        if (input < 0) return win_commit_error(errno);
        if (fstat(input, &original) || !S_ISREG(original.st_mode)) {
            error = 5u;
            goto done;
        }
        output = win_commit_open(process, to, O_WRONLY | O_CREAT | (fail_if_exists ? O_EXCL : 0), 0600);
        if (output < 0) {
            error = win_commit_error(errno);
            goto done;
        }
        if (fstat(output, &target) || !S_ISREG(target.st_mode)) {
            error = 5u;
            goto done;
        }
        if (original.st_dev == target.st_dev && original.st_ino == target.st_ino) {
            error = 32u;
            goto done;
        }
        if (!(target.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) {
            error = 5u;
            goto done;
        }
        if (ftruncate(output, 0)) {
            error = win_commit_error(errno);
            goto done;
        }
        for (;;) {
            ssize_t count = read(input, buffer, sizeof(buffer));
            size_t offset = 0u;
            if (count < 0) {
                if (errno == EINTR) continue;
                error = win_commit_error(errno);
                break;
            }
            if (!count) break;
            while (offset < (size_t)count) {
                ssize_t written = write(output, buffer + offset, (size_t)count - offset);
                if (written < 0 && errno == EINTR) continue;
                if (written <= 0) {
                    error = written < 0 ? win_commit_error(errno) : 112u;
                    goto done;
                }
                offset += (size_t)written;
            }
        }
        if (!error && fchmod(output, original.st_mode & 0777u)) error = win_commit_error(errno);
        if (!error && !win_copy_file_attributes(process, from, to, &original, &target)) error = 8u;
    done:
        if (output >= 0 && close(output) && !error) error = win_commit_error(errno);
        if (input >= 0 && close(input) && !error) error = win_commit_error(errno);
        return error;
    }
#endif
}

#include "xxemul_windows_move.inc"

typedef struct win_module_file_stream {
    uint8_t *data;
    size_t size;
    int64_t position;
} win_module_file_stream;
static ssize_t win_module_file_read(xx_io_device *self, void *buffer, size_t count)
{
    win_module_file_stream *file = (win_module_file_stream *)self->priv;
    size_t available;
    if (file->position >= (int64_t)file->size) return 0;
    available = file->size - (size_t)file->position;
    if (count > available) count = available;
    if (count) memcpy(buffer, file->data + (size_t)file->position, count);
    file->position += (int64_t)count;
    return (ssize_t)count;
}
static int win_module_file_seek64(xx_io_device *self, int64_t offset, int origin)
{
    win_module_file_stream *file = (win_module_file_stream *)self->priv;
    int64_t base;
    if (origin == SEEK_SET) base = 0;
    else if (origin == SEEK_CUR) base = file->position;
    else if (origin == SEEK_END) base = (int64_t)file->size;
    else return -1;
    if (offset < -base || offset > INT64_MAX - base) return -1;
    file->position = base + offset;
    return 0;
}
static int win_module_file_seek(xx_io_device *self, long offset, int origin)
{
    return win_module_file_seek64(self, (int64_t)offset, origin);
}
static int64_t win_module_file_tell(xx_io_device *self)
{
    return ((win_module_file_stream *)self->priv)->position;
}
static int64_t win_module_file_size(xx_io_device *self)
{
    return (int64_t)((win_module_file_stream *)self->priv)->size;
}
static int win_module_file_close(xx_io_device *self)
{
    win_module_file_stream *file = (win_module_file_stream *)self->priv;
    free(file->data);
    free(file);
    free(self);
    return 0;
}
static xx_io_device *win_module_file_device(uint8_t *data, size_t size)
{
    win_module_file_stream *file = (win_module_file_stream *)calloc(1, sizeof(*file));
    xx_io_device *device = (xx_io_device *)calloc(1, sizeof(*device));
    if (!file || !device) {
        free(file);
        free(device);
        return NULL;
    }
    file->data = data;
    file->size = size;
    device->priv = file;
    device->read = win_module_file_read;
    device->seek = win_module_file_seek;
    device->seek64 = win_module_file_seek64;
    device->tell = win_module_file_tell;
    device->total_size = win_module_file_size;
    device->get_total_size = win_module_file_size;
    device->size = win_module_file_size;
    device->close = win_module_file_close;
    return device;
}

static int win_module_file_open(xxemul_windows *process, const char *path, uint32_t access, uint32_t disposition, uint32_t share, uint32_t flags, uint64_t *result)
{
    char canonical[128];
    size_t i, slot;
    win_module *module = win_module_file_at(process, path, canonical, sizeof(canonical));
    win_handle *entry;
    uint8_t *copy;
    xx_io_device *io;
    if (!module) return 0;
    *result = WIN_INVALID_HANDLE;
    if (disposition < 1u || disposition > 5u || (share & ~7u)) {
        process->last_error = 87u;
        return 1;
    }
    if (disposition == 1u) {
        process->last_error = 80u;
        return 1;
    } /* Existing virtual file. */
    if ((access & ~UINT32_C(0xa01200a9)) || disposition == 2u || disposition == 5u || (flags & 0x04000000u)) {
        process->last_error = 5u;
        return 1;
    }
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *other = &process->handles[i];
        if (!other->in_use || other->kind != WIN_HANDLE_FILE || !other->module_file_data || !win_equal(other->file_path, canonical)) continue;
        if (((access & 0x80000001u) && !(other->module_file_share & 1u)) || ((other->file_access & 0x80000001u) && !(share & 1u))) {
            process->last_error = 32u;
            return 1;
        }
    }
    for (slot = 0u; slot < WIN_MAX_HANDLES && process->handles[slot].in_use; ++slot) {
    }
    if (slot == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return 1;
    }
    copy = (uint8_t *)malloc(module->canonical_file_size);
    if (!copy) {
        process->last_error = 8u;
        return 1;
    }
    memcpy(copy, module->canonical_file, module->canonical_file_size);
    io = win_module_file_device(copy, module->canonical_file_size);
    if (!io) {
        free(copy);
        process->last_error = 8u;
        return 1;
    }
    entry = &process->handles[slot];
    memset(entry, 0, sizeof(*entry));
    entry->kind = WIN_HANDLE_FILE;
    entry->io = io;
    entry->module_file_data = copy;
    entry->module_file_share = share;
    entry->file_access = access;
    entry->references = 1u;
    entry->root_slot = (uint16_t)slot;
    entry->in_use = 1u;
    (void)win_copy(entry->file_path, sizeof(entry->file_path), canonical);
    process->last_error = disposition == 4u ? 183u : 0u;
    *result = 0x100u + slot;
    return 1;
}

static uint64_t win_file_open(xxemul_windows *process, const char *guest_path, uint32_t access, uint32_t disposition)
{
    char host_path[2048];
    const char *mode;
    xx_io_device *io;
    size_t i;
    int exists;
    int writable = (access & 0x40000000u) != 0u;
    int readable = (access & 0x80000000u) != 0u;
    /* Named console devices refer to the current guest console. */
    if (win_equal(guest_path, "CONIN$") || win_equal(guest_path, "CONOUT$")) {
        if (disposition != 3u) {
            process->last_error = 87u;
            return WIN_INVALID_HANDLE;
        }
        return win_equal(guest_path, "CONIN$") ? 0x10u : 0x11u;
    }
    if (!win_guest_path(process, guest_path, host_path, sizeof(host_path))) {
        process->last_error = 3u;
        return WIN_INVALID_HANDLE;
    }
    exists = xx_io_file_exists_a(host_path);
    switch (disposition) {
        case 1u: /* CREATE_NEW */
            if (exists) {
                process->last_error = 80u;
                return WIN_INVALID_HANDLE;
            }
            if (!writable && !readable) goto fail;
            mode = writable ? "r+b" : "rb";
            break;
        case 2u: /* CREATE_ALWAYS */
            if (!writable && !readable) goto fail;
            mode = "w+b";
            break;
        case 3u: /* OPEN_EXISTING */
            if (!exists) goto fail;
            mode = writable ? "r+b" : "rb";
            break;
        case 4u: /* OPEN_ALWAYS */
            mode = writable ? "r+b" : "rb";
            break;
        case 5u: /* TRUNCATE_EXISTING */
            if (!writable) {
                process->last_error = 87u;
                return WIN_INVALID_HANDLE;
            }
            if (!exists) goto fail;
            mode = "w+b";
            break;
        default: process->last_error = 87u; return WIN_INVALID_HANDLE;
    }
    if (win_equal(host_path, process->program_path)) {
        if (writable || disposition == 1u || disposition == 2u || disposition == 5u) {
            process->last_error = 5u;
            return WIN_INVALID_HANDLE;
        }
        mode = "rb";
    }
    for (i = 0; i < WIN_MAX_HANDLES; ++i) {
        if (!process->handles[i].in_use) break;
    }
    if (i == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return WIN_INVALID_HANDLE;
    }
    if (disposition == 1u || (disposition == 4u && !exists)) {
        /* Create exclusively, then open with the caller's requested stream access. */
        uint32_t error = win_create_empty_file(process, guest_path, 0x80u); /* FILE_ATTRIBUTE_NORMAL */
        if (disposition == 4u && (error == 80u || error == 183u)) exists = 1;
        else if (error) {
            process->last_error = error;
            return WIN_INVALID_HANDLE;
        }
    }
    io = xx_io_file_open(host_path, mode);
    /* A CreateFile caller may truncate during open while requesting a read-only handle. */
    if (io && disposition == 2u && !writable) {
        xx_io_close(io);
        io = xx_io_file_open(host_path, "rb");
    }
    if (io == NULL) goto fail;
    memset(&process->handles[i], 0, sizeof(process->handles[i]));
    process->handles[i].io = io;
    (void)win_copy(process->handles[i].file_path, sizeof(process->handles[i].file_path), host_path);
    process->handles[i].kind = WIN_HANDLE_FILE;
    process->handles[i].file_access = access;
    process->handles[i].references = 1u;
    process->handles[i].root_slot = (uint16_t)i;
    process->handles[i].in_use = 1u;
    process->last_error = (disposition == 2u || disposition == 4u) && exists ? 183u : 0u;
    return 0x100u + i;
fail:
    process->last_error = exists ? 5u : 2u;
    return WIN_INVALID_HANDLE;
}

static win_handle *win_handle_at(xxemul_windows *process, uint64_t handle)
{
    size_t slot;
    win_handle *entry;
    if (handle < 0x100u) return NULL;
    slot = (size_t)(handle - 0x100u);
    if (slot >= WIN_MAX_HANDLES) return NULL;
    entry = &process->handles[slot];
    if (!entry->in_use || entry->closed) return NULL;
    if (entry->kind == WIN_HANDLE_ALIAS) {
        entry = &process->handles[entry->root_slot];
        if (!entry->in_use) return NULL;
    }
    return entry;
}

/* The guest's own program file and synthetic system-module file handles may
 * be opened for reading only; no handle-based setter may touch the host file. */
static int win_file_host_protected(const xxemul_windows *process, const win_handle *entry)
{
    return entry->module_file_data != NULL || win_equal(entry->file_path, process->program_path);
}

static int win_is_current_process_handle(xxemul_windows *process, uint64_t handle, uint8_t word_size)
{
    win_handle *entry;
    if (handle == (word_size == 8u ? UINT64_MAX : UINT32_MAX)) return 1;
    entry = win_handle_at(process, handle);
    return entry != NULL && entry->kind == WIN_HANDLE_PROCESS && !entry->child_slot;
}

static int win_is_current_thread_handle(xxemul_windows *process, uint64_t handle, uint8_t word_size)
{
    uint64_t pseudo = word_size == 8u ? UINT64_MAX - 1u : UINT32_MAX - 1u;
    win_handle *entry;
    if (handle == pseudo) return 1;
    entry = win_handle_at(process, handle);
    return entry != NULL && entry->kind == WIN_HANDLE_THREAD && !entry->child_slot;
}

static uint64_t win_open_current_process(xxemul_windows *process, uint32_t process_id, uint32_t inherit, uint32_t access)
{
    size_t slot;
    size_t child_slot = 0u;
    win_handle *entry;
    if (process_id != process->process_id) {
        size_t index;
        for (index = 0u; index < WIN_MAX_CHILDREN; ++index)
            if (process->children[index].active && process->children[index].process_id == process_id) {
                child_slot = index + 1u;
                break;
            }
        if (!child_slot) {
            process->last_error = 87u;
            return 0u;
        }
    }
    for (slot = 0u; slot < WIN_MAX_HANDLES; ++slot) {
        if (!process->handles[slot].in_use) break;
    }
    if (slot == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return 0u;
    }
    entry = &process->handles[slot];
    memset(entry, 0, sizeof(*entry));
    entry->kind = WIN_HANDLE_PROCESS;
    entry->process_access = access;
    entry->child_slot = (uint16_t)child_slot;
    entry->references = 1u;
    entry->root_slot = (uint16_t)slot;
    entry->flags = inherit ? 1u : 0u;
    entry->in_use = 1u;
    process->last_error = 0u;
    return 0x100u + slot;
}

static xxemul_windows *win_process_by_id(xxemul_windows *process, uint32_t id, unsigned depth)
{
    size_t index;
    if (!process || depth > WIN_MAX_CHILDREN) return NULL;
    if (process->process_id == id) return process;
    for (index = 0u; index < WIN_MAX_CHILDREN; ++index) {
        win_child_process *child = &process->children[index];
        xxemul_windows *found;
        if (!child->active || !child->emulator) continue;
        found = win_process_by_id(child->emulator->windows, id, depth + 1u);
        if (found) return found;
    }
    return NULL;
}

static xx_io_device *win_handle_io(xxemul_windows *process, uint64_t handle)
{
    win_handle *entry = win_handle_at(process, handle);
    return entry != NULL && entry->kind == WIN_HANDLE_FILE ? entry->io : NULL;
}

static uint64_t win_crt_handle(xxemul_windows *process, uint64_t fd)
{
    if (fd < 3u) return 0x10u + fd;
    if (fd >= WIN_MAX_CRT_FDS) return 0u;
    return process->crt_fd_handles[fd];
}

static int win_file_times(const char *path, uint64_t *creation, uint64_t *access, uint64_t *write_time)
{
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &attributes)) return 0;
    *creation = (uint64_t)attributes.ftCreationTime.dwLowDateTime | ((uint64_t)attributes.ftCreationTime.dwHighDateTime << 32);
    *access = (uint64_t)attributes.ftLastAccessTime.dwLowDateTime | ((uint64_t)attributes.ftLastAccessTime.dwHighDateTime << 32);
    *write_time = (uint64_t)attributes.ftLastWriteTime.dwLowDateTime | ((uint64_t)attributes.ftLastWriteTime.dwHighDateTime << 32);
#else
    struct stat attributes;
    if (stat(path, &attributes) != 0) return 0;
    /* POSIX stat has no portable creation timestamp. */
    *creation = ((uint64_t)attributes.st_mtime + UINT64_C(11644473600)) * UINT64_C(10000000);
    *access = ((uint64_t)attributes.st_atime + UINT64_C(11644473600)) * UINT64_C(10000000);
    *write_time = *creation;
#endif
    return 1;
}

static xxemul_status win_set_file_times(xxemul_windows *process, win_handle *entry, const uint64_t *arg, uint64_t *result)
{
    uint64_t values[3] = {0u, 0u, 0u};
    size_t index;
    if (entry == NULL || entry->kind != WIN_HANDLE_FILE) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if ((entry->file_access & (0x40000000u | 0x100u)) == 0u || win_file_host_protected(process, entry)) {
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    for (index = 0u; index < 3u; ++index) {
        if (arg[index + 1u] != 0u && !win_load(process, arg[index + 1u], 8u, &values[index])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
#if defined(_WIN32)
    {
        HANDLE host;
        FILETIME times[3];
        const FILETIME *selected[3] = {NULL, NULL, NULL};
        for (index = 0u; index < 3u; ++index) {
            if (arg[index + 1u] != 0u) {
                times[index].dwLowDateTime = (DWORD)values[index];
                times[index].dwHighDateTime = (DWORD)(values[index] >> 32u);
                selected[index] = &times[index];
            }
        }
        host = CreateFileA(entry->file_path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                           NULL);
        if (host == INVALID_HANDLE_VALUE) {
            process->last_error = GetLastError();
            return XXEMUL_STATUS_OK;
        }
        if (!SetFileTime(host, selected[0], selected[1], selected[2])) process->last_error = GetLastError();
        else *result = 1u;
        CloseHandle(host);
    }
#else
    {
        struct stat attributes;
        struct utimbuf times;
        if (arg[1] != 0u) {
            process->last_error = 50u;
            return XXEMUL_STATUS_OK;
        }
        if (stat(entry->file_path, &attributes) != 0) {
            process->last_error = 5u;
            return XXEMUL_STATUS_OK;
        }
        times.actime = attributes.st_atime;
        times.modtime = attributes.st_mtime;
        for (index = 1u; index < 3u; ++index) {
            uint64_t seconds;
            if (arg[index + 1u] == 0u) continue;
            seconds = values[index] / UINT64_C(10000000);
            if (seconds < UINT64_C(11644473600)) {
                process->last_error = 87u;
                return XXEMUL_STATUS_OK;
            }
            if (index == 1u) times.actime = (time_t)(seconds - UINT64_C(11644473600));
            else times.modtime = (time_t)(seconds - UINT64_C(11644473600));
        }
        if (utime(entry->file_path, &times) != 0) process->last_error = 5u;
        else *result = 1u;
    }
#endif
    return XXEMUL_STATUS_OK;
}

static uint64_t win_duplicate_handle(xxemul_windows *process, uint64_t source, int inherit)
{
    win_handle *root;
    win_handle *entry;
    uint64_t pseudo_process = process->emulator->mode == XXEMUL_MODE_X86_64 ? UINT64_MAX : UINT32_MAX;
    size_t slot;
    if (source == 0x10u || source == 0x11u || source == 0x12u) return source;
    if (source == pseudo_process - 1u) {
        win_thread_context *thread = &process->threads[process->thread_current];
        if (!thread->active) return 0u;
        if (!thread->handle_bound) {
            for (slot = 0u; slot < WIN_MAX_HANDLES && process->handles[slot].in_use; ++slot) {
            }
            if (slot == WIN_MAX_HANDLES) return 0u;
            entry = &process->handles[slot];
            memset(entry, 0, sizeof(*entry));
            entry->kind = WIN_HANDLE_THREAD;
            entry->in_use = 1u;
            entry->closed = 1u;
            entry->references = 1u;
            entry->root_slot = (uint16_t)slot;
            entry->thread_slot = (uint16_t)process->thread_current;
            entry->thread_start = process->emulator->x86.ip;
            entry->object_id = thread->id;
            thread->handle_slot = (uint16_t)slot;
            thread->handle_bound = 1u;
        }
        root = &process->handles[thread->handle_slot];
        goto duplicate_root;
    }
    if (source == pseudo_process) {
        for (slot = 0u; slot < WIN_MAX_HANDLES; ++slot) {
            if (!process->handles[slot].in_use) break;
        }
        if (slot == WIN_MAX_HANDLES) return 0u;
        entry = &process->handles[slot];
        memset(entry, 0, sizeof(*entry));
        entry->kind = WIN_HANDLE_PROCESS;
        entry->process_access = 0x1fffffu;
        entry->references = 1u;
        entry->root_slot = (uint16_t)slot;
        entry->flags = inherit ? 1u : 0u;
        entry->in_use = 1u;
        return 0x100u + slot;
    }
    root = win_handle_at(process, source);
duplicate_root:
    if (root == NULL || root->references == UINT32_MAX) return 0;
    for (slot = 0; slot < WIN_MAX_HANDLES; ++slot) {
        if (!process->handles[slot].in_use) break;
    }
    if (slot == WIN_MAX_HANDLES) return 0;
    memset(&process->handles[slot], 0, sizeof(process->handles[slot]));
    process->handles[slot].kind = WIN_HANDLE_ALIAS;
    process->handles[slot].root_slot = (uint16_t)(root - process->handles);
    process->handles[slot].flags = inherit ? 1u : 0u;
    process->handles[slot].in_use = 1u;
    ++root->references;
    return 0x100u + slot;
}

static int win_close_handle(xxemul_windows *process, uint64_t handle)
{
    win_handle *entry, *root;
    size_t slot;
    if (handle == 0x10u || handle == 0x11u || handle == 0x12u) return 1;
    root = win_handle_at(process, handle);
    if (root == NULL) return 0;
    slot = (size_t)(handle - 0x100u);
    entry = &process->handles[slot];
    if (entry != root) memset(entry, 0, sizeof(*entry));
    else entry->closed = 1u;
    if (--root->references == 0u) {
        if (root->io != NULL) xx_io_close(root->io);
        win_find_destroy(root->find);
        free(root->snapshot);
        free(root->mapping_data);
        memset(root, 0, sizeof(*root));
    }
    return 1;
}

#include "xxemul_windows_mapping.inc"
#include "xxemul_windows_rundll32.inc"
#include "xxemul_windows_process.inc"
#include "xxemul_windows_shell_execute.inc"

static int win_toolhelp_collect(win_toolhelp_snapshot *snapshot, const xxemul_windows *process, uint32_t parent, unsigned depth)
{
    size_t i;
    const char *name, *at;
    if (depth > WIN_MAX_CHILDREN) return 0;
    if (!process->process_terminated) {
        win_toolhelp_process *record;
        if (snapshot->count >= WIN_TOOLHELP_PROCESSES) return 0;
        record = &snapshot->processes[snapshot->count++];
        record->id = process->process_id;
        record->parent = parent;
        record->is64 = win_word_size(process->emulator) == 8u;
        for (i = 0u; i < WIN_MAX_THREADS; ++i)
            if (process->threads[i].active) ++record->threads;
        name = process->program_path;
        for (at = name; *at; ++at)
            if (*at == '/' || *at == '\\') name = at + 1;
        if (strlen(name) >= sizeof(record->name)) return 0;
        memcpy(record->name, name, strlen(name) + 1u);
    }
    /* A retained exited parent's descendants can still be alive. */
    for (i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        const win_child_process *child = &process->children[i];
        if (child->active && child->emulator && child->emulator->windows && !win_toolhelp_collect(snapshot, child->emulator->windows, process->process_id, depth + 1u))
            return 0;
    }
    return 1;
}
static uint64_t win_toolhelp_create(xxemul_windows *process, uint32_t flags, uint32_t id)
{
    win_toolhelp_snapshot *snapshot;
    win_handle *entry;
    size_t slot, i;
    const xxemul_windows *root = process->process_tree ? process->process_tree->root : process;
    /* Other Toolhelp enumerators are not exported by this bounded model.
     * Combined flags retain the actual process list without inventing heap,
     * thread, or module enumeration records. */
    if ((flags & ~UINT32_C(0x8000001f)) || !(flags & 0x1fu)) {
        process->last_error = 87u;
        return WIN_INVALID_HANDLE;
    }
    for (slot = 0u; slot < WIN_MAX_HANDLES && process->handles[slot].in_use; ++slot) {
    }
    if (slot == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return WIN_INVALID_HANDLE;
    }
    snapshot = (win_toolhelp_snapshot *)calloc(1, sizeof(*snapshot));
    if (!snapshot) {
        process->last_error = 8u;
        return WIN_INVALID_HANDLE;
    }
    if (!root || !win_toolhelp_collect(snapshot, root, 0u, 0u)) {
        free(snapshot);
        process->last_error = 8u;
        return WIN_INVALID_HANDLE;
    }
    if (flags & 0x19u) {
        uint32_t selected = id ? id : process->process_id;
        for (i = 0u; i < snapshot->count && snapshot->processes[i].id != selected; ++i) {
        }
        if (i == snapshot->count) {
            free(snapshot);
            process->last_error = 87u;
            return WIN_INVALID_HANDLE;
        }
        if ((flags & 0x18u) && win_word_size(process->emulator) == 4u && snapshot->processes[i].is64) {
            free(snapshot);
            process->last_error = 299u;
            return WIN_INVALID_HANDLE;
        }
    }
    snapshot->flags = flags;
    if (!(flags & 2u)) snapshot->count = 0u;
    entry = &process->handles[slot];
    memset(entry, 0, sizeof(*entry));
    entry->kind = WIN_HANDLE_SNAPSHOT;
    entry->snapshot = snapshot;
    entry->references = 1u;
    entry->root_slot = (uint16_t)slot;
    entry->in_use = 1u;
    entry->flags = (flags >> 31u) & 1u;
    return 0x100u + slot;
}
static xxemul_status win_toolhelp_process_entry(xxemul_windows *process, const uint64_t *arg, int wide, int first, uint64_t *result)
{
    win_handle *entry = win_handle_at(process, arg[0]);
    win_toolhelp_snapshot *snapshot;
    uint8_t output[0x238] = {0};
    uint64_t declared;
    size_t index, i, name_offset, size;
    int is64 = win_word_size(process->emulator) == 8u;
    if (!entry || entry->kind != WIN_HANDLE_SNAPSHOT || !entry->snapshot) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    size = is64 ? (wide ? 0x238u : 0x130u) : (wide ? 0x22cu : 0x128u);
    name_offset = is64 ? 44u : 36u;
    if (!win_load(process, arg[1], 4u, &declared)) {
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    if (declared != size) {
        process->last_error = 24u;
        return XXEMUL_STATUS_OK;
    }
    snapshot = entry->snapshot;
    index = first ? 0u : snapshot->cursor;
    if (index >= snapshot->count) {
        process->last_error = 18u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_memory_span(process, arg[1], size)) {
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    win_put32(output, (uint32_t)size);
    win_put32(output + 8u, snapshot->processes[index].id);
    win_put32(output + (is64 ? 28u : 20u), snapshot->processes[index].threads);
    win_put32(output + (is64 ? 32u : 24u), snapshot->processes[index].parent);
    /* The virtual process model uses NORMAL_PRIORITY_CLASS (base priority 8). */
    win_put32(output + (is64 ? 36u : 28u), 8u);
    for (i = 0u; i < 259u && snapshot->processes[index].name[i]; ++i) {
        uint8_t ch = (uint8_t)snapshot->processes[index].name[i];
        if (wide) win_put16(output + name_offset + i * 2u, win_reg_ansi(ch));
        else output[name_offset + i] = ch;
    }
    if (!win_write(process, arg[1], output, size)) {
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    snapshot->cursor = index + 1u;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static uint64_t win_create_sync_named(xxemul_windows *process, uint8_t kind, uint64_t first, uint64_t second, uint64_t name_pointer, int wide)
{
    char name[128] = {0};
    size_t index;
    win_handle *entry;
    if (kind == WIN_HANDLE_SEMAPHORE && ((int32_t)first < 0 || (int32_t)second <= 0 || first > second)) {
        process->last_error = 87u;
        return 0;
    }
    if (name_pointer != 0 && !win_guest_string(process, name_pointer, name, sizeof(name), wide)) {
        process->last_error = 87u;
        return 0;
    }
    if (kind == WIN_HANDLE_MUTEX) {
        /* Named synchronization is scoped to the guest process. */
        if (strncmp(name, "Global\\", 7u) == 0) {
            process->last_error = 120u;
            return 0;
        }
        if (strncmp(name, "Local\\", 6u) == 0) memmove(name, name + 6u, strlen(name + 6u) + 1u);
    }
    if (name[0] != '\0') {
        for (index = 0; index < WIN_MAX_HANDLES; ++index) {
            uint64_t live_handle;
            size_t alias_index;
            entry = &process->handles[index];
            if (entry->in_use && entry->kind != WIN_HANDLE_ALIAS && entry->name[0] != '\0' &&
                (kind == WIN_HANDLE_MUTEX || entry->kind == WIN_HANDLE_MUTEX ? !strcmp(entry->name, name) : win_equal(entry->name, name))) {
                if (entry->kind != kind || entry->references == UINT32_MAX) {
                    process->last_error = 6u;
                    return 0;
                }
                live_handle = entry->closed ? 0u : 0x100u + index;
                for (alias_index = 0; live_handle == 0u && alias_index < WIN_MAX_HANDLES; ++alias_index) {
                    win_handle *alias = &process->handles[alias_index];
                    if (alias->in_use && !alias->closed && alias->kind == WIN_HANDLE_ALIAS && alias->root_slot == index) live_handle = 0x100u + alias_index;
                }
                if (live_handle == 0u) {
                    process->last_error = 6u;
                    return 0;
                }
                process->last_error = 183u;
                return win_duplicate_handle(process, live_handle, 0);
            }
        }
    }
    for (index = 0; index < WIN_MAX_HANDLES; ++index) {
        if (!process->handles[index].in_use) break;
    }
    if (index == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return 0;
    }
    entry = &process->handles[index];
    memset(entry, 0, sizeof(*entry));
    entry->kind = kind;
    entry->references = 1u;
    entry->root_slot = (uint16_t)index;
    entry->in_use = 1u;
    if (name[0] != '\0') (void)win_copy(entry->name, sizeof(entry->name), name);
    if (kind == WIN_HANDLE_EVENT) {
        entry->manual_reset = (uint8_t)(first != 0);
        entry->signaled = (uint8_t)(second != 0);
    } else if (kind == WIN_HANDLE_MUTEX) {
        entry->mutex_recursion = first != 0u;
        if (entry->mutex_recursion) entry->mutex_owner = process->threads[process->thread_current].id;
    } else {
        entry->semaphore_count = (uint32_t)first;
        entry->semaphore_max = (uint32_t)second;
    }
    process->last_error = 0u;
    return 0x100u + index;
}

static uint64_t win_create_sync(xxemul_windows *process, uint8_t kind, uint64_t first, uint64_t second, uint64_t name_pointer)
{
    return win_create_sync_named(process, kind, first, second, name_pointer, 0);
}

static int win_sync_ready(xxemul_windows *process, const win_handle *entry, uint32_t waiter)
{
    win_child_process *child = win_child_at(process, entry);
    if (child) return entry->kind == WIN_HANDLE_THREAD ? !child->emulator->windows->threads[0].active : child->finished != 0u;
    if (entry->kind == WIN_HANDLE_THREAD) return entry->thread_finished != 0u;
    if (entry->kind == WIN_HANDLE_PROCESS) return process->process_terminated != 0u;
    if (entry->kind == WIN_HANDLE_MUTEX) return !entry->mutex_recursion || (entry->mutex_owner == waiter && entry->mutex_recursion < UINT32_MAX);
    return entry->kind == WIN_HANDLE_EVENT ? entry->signaled != 0 : entry->kind == WIN_HANDLE_SEMAPHORE && entry->semaphore_count != 0u;
}

static uint32_t win_sync_consume(win_handle *entry, uint32_t waiter)
{
    if (entry->kind == WIN_HANDLE_EVENT && !entry->manual_reset) entry->signaled = 0u;
    else if (entry->kind == WIN_HANDLE_SEMAPHORE) --entry->semaphore_count;
    else if (entry->kind == WIN_HANDLE_MUTEX) {
        uint32_t status = entry->mutex_abandoned ? 0x80u : 0u; /* WAIT_ABANDONED_0 or WAIT_OBJECT_0. */
        entry->mutex_abandoned = 0u;
        entry->mutex_owner = waiter;
        ++entry->mutex_recursion;
        return status;
    }
    return 0u;
}

static uint32_t win_wait_message_category(uint32_t message)
{
    /* Queued Win32 messages have the same readiness categories as the
     * modeled window input paths. Synchronous SendMessage is not queued. */
    if (message >= 0x0100u && message <= 0x0109u) return 0x0001u; /* QS_KEY */
    if (message == 0x0200u || message == 0x00a0u) return 0x0002u; /* QS_MOUSEMOVE */
    if ((message >= 0x0201u && message <= 0x020eu) || (message >= 0x00a1u && message <= 0x00adu)) return 0x0004u; /* QS_MOUSEBUTTON */
    if (message == 0x0113u) return 0x0010u; /* QS_TIMER */
    if (message == 0x000fu) return 0x0020u; /* QS_PAINT */
    if (message == 0x0312u) return 0x0080u; /* QS_HOTKEY */
    if (message == 0x00ffu) return 0x0400u; /* QS_RAWINPUT */
    return 0x0108u; /* QS_POSTMESSAGE | QS_ALLPOSTMESSAGE */
}

static int win_wait_messages_ready(const xxemul_windows *process, size_t slot, uint32_t mask)
{
    const win_window_wait *wait = &process->window_waits[slot];
    uint32_t owner = process->threads[slot].id;
    if (!mask || wait->generation == wait->observed) return 0;
    if (wait->quit_pending && (mask & win_wait_message_category(0x0012u))) return 1;
    for (size_t i = 0u; i < process->window_message_count; ++i) {
        const win_window_message *message = &process->window_messages[i];
        if (message->owner_id == owner && (mask & win_wait_message_category(message->message))) return 1;
    }
    return 0;
}

static int win_wait_objects_ready(xxemul_windows *process, win_handle *const *entries, size_t count, int wait_all, int wait_messages,
                                  size_t slot, uint32_t message_mask, uint64_t *result)
{
    uint32_t waiter = process->threads[slot].id;
    if (wait_all) {
        for (size_t i = 0u; i < count; ++i)
            if (!win_sync_ready(process, entries[i], waiter)) return 0;
        if (wait_messages && !win_wait_messages_ready(process, slot, message_mask)) return 0;
        *result = 0u;
        for (size_t i = 0u; i < count; ++i) {
            uint32_t status = win_sync_consume(entries[i], waiter);
            if (status && !*result) *result = status + i;
        }
        return 1;
    }
    for (size_t i = 0u; i < count; ++i) {
        if (!win_sync_ready(process, entries[i], waiter)) continue;
        *result = win_sync_consume(entries[i], waiter) + i;
        return 1;
    }
    if (!wait_messages || !win_wait_messages_ready(process, slot, message_mask)) return 0;
    *result = count;
    return 1;
}

static win_critical_section *win_critical_at(xxemul_windows *process, uint64_t address)
{
    size_t index;
    for (index = 0; index < process->critical_section_count; ++index) {
        win_critical_section *entry = &process->critical_sections[index];
        if (entry->active && entry->address == address) return entry;
    }
    return NULL;
}

static xxemul_status win_critical_write(xxemul_windows *process, const win_critical_section *entry)
{
    uint8_t word_size = win_word_size(process->emulator);
    uint64_t address = entry->address;
    uint32_t lock_count = entry->recursion == 0u ? UINT32_MAX : entry->recursion - 1u;
    if (!win_store(process, address + word_size, 4u, lock_count) || !win_store(process, address + word_size + 4u, 4u, entry->recursion) ||
        !win_store(process, address + (word_size == 8u ? 16u : 12u), word_size, entry->recursion == 0u ? 0u : entry->owner_id))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_critical_initialize(xxemul_windows *process, uint64_t address)
{
    uint8_t zero[40] = {0};
    win_critical_section *entry = NULL;
    size_t index;
    if (address == 0u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    entry = win_critical_at(process, address);
    if (entry == NULL) {
        for (index = 0; index < process->critical_section_count; ++index) {
            if (!process->critical_sections[index].active) {
                entry = &process->critical_sections[index];
                break;
            }
        }
    }
    if (entry == NULL) {
        if (process->critical_section_count == process->critical_section_capacity) {
            size_t capacity = process->critical_section_capacity;
            if (capacity > SIZE_MAX / 2u / sizeof(*entry)) return XXEMUL_STATUS_OUT_OF_MEMORY;
            capacity = capacity ? capacity * 2u : WIN_INITIAL_CRITICAL_SECTIONS;
            win_critical_section *sections = realloc(process->critical_sections, capacity * sizeof(*sections));
            if (!sections) return XXEMUL_STATUS_OUT_OF_MEMORY;
            process->critical_sections = sections;
            process->critical_section_capacity = capacity;
        }
        entry = &process->critical_sections[process->critical_section_count++];
        memset(entry, 0, sizeof(*entry));
    }
    if (!win_write(process, address, zero, win_word_size(process->emulator) == 8u ? 40u : 24u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    entry->address = address;
    entry->recursion = 0u;
    entry->owner_id = 0u;
    entry->active = 1u;
    return win_critical_write(process, entry);
}

/* The loader is serialized by the same modeled critical section published in
 * the PEB.  Preserve any additional recursive acquisition made by guest code. */
static xxemul_status win_loader_lock_sync(xxemul_windows *process)
{
    win_critical_section *entry;
    uint32_t owner;
    int held;
    if (!process->structures_ready) return XXEMUL_STATUS_OK;
    held = process->startup_pending || process->dll_depth != 0u;
    if (held == process->loader_lock_held) return XXEMUL_STATUS_OK;
    entry = win_critical_at(process, process->runtime_base + WIN_THREAD_TEB_OFFSET + 0xb80u);
    if (!entry) return XXEMUL_STATUS_INVALID_ARGUMENT;
    owner = process->dll_depth ? process->dll_frames[0].owner_id : process->threads[process->thread_current].id;
    if (held) {
        if (entry->recursion && entry->owner_id != owner) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (entry->recursion == UINT32_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
        entry->owner_id = owner;
        ++entry->recursion;
    } else {
        if (!entry->recursion) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (!--entry->recursion) entry->owner_id = 0u;
    }
    process->loader_lock_held = (uint8_t)held;
    return win_critical_write(process, entry);
}

static uint64_t win_file_read(xxemul_windows *process, uint64_t handle, uint64_t buffer, uint64_t count, uint64_t bytes_read)
{
    xx_io_device *io = win_handle_io(process, handle);
    uint8_t *bytes;
    ssize_t result;
    if (bytes_read != 0 && !win_store(process, bytes_read, 4u, 0)) return 0;
    {
        win_handle *file = win_handle_at(process, handle);
        if (file && file->module_file_data && !(file->file_access & 0x80000001u)) {
            process->last_error = 5u;
            return 0;
        }
    }
    if (io == NULL || count > WIN_MAX_IO) {
        process->last_error = 6u;
        return 0;
    }
    bytes = (uint8_t *)malloc((size_t)(count != 0 ? count : 1u));
    if (bytes == NULL) {
        process->last_error = 8u;
        return 0;
    }
    result = xx_io_read(io, bytes, (size_t)count);
    if (result >= 0 && (!win_write(process, buffer, bytes, (size_t)result) || (bytes_read != 0 && !win_store(process, bytes_read, 4u, (uint32_t)result)))) result = -1;
    free(bytes);
    if (result == 0 && count > 0) {
        win_handle *entry = win_handle_at(process, handle);
        if (entry != NULL && entry->file_path[0] == '\0') {
            process->last_error = 109u; /* ERROR_BROKEN_PIPE */
            return 0u;
        }
    }
    process->last_error = result < 0 ? 6u : 0u;
    return result < 0 ? 0u : 1u;
}

static uint64_t win_file_write(xxemul_windows *process, uint64_t handle, uint64_t buffer, uint64_t count, uint64_t bytes_written)
{
    xx_io_device *io = win_handle_io(process, handle);
    uint8_t *bytes;
    ssize_t result;
    size_t i;
    if (bytes_written != 0 && !win_store(process, bytes_written, 4u, 0)) return 0;
    {
        win_handle *file = win_handle_at(process, handle);
        if (file && file->kind == WIN_HANDLE_FILE && (file->module_file_data ||
            (file->file_path[0] && !(file->file_access & 0x40000000u)))) {
            process->last_error = 5u;
            return 0;
        }
    }
    if (count > WIN_MAX_IO) {
        process->last_error = 8u;
        return 0;
    }
    bytes = (uint8_t *)malloc((size_t)(count != 0 ? count : 1u));
    if (bytes == NULL) {
        process->last_error = 8u;
        return 0;
    }
    if (!win_read(process, buffer, bytes, (size_t)count)) {
        free(bytes);
        process->last_error = 487u;
        return 0;
    }
    if (handle == 0x11u || handle == 0x12u) {
        if (xxemul_emit_output(process->emulator, handle == 0x11u ? 1 : 2, bytes, (size_t)count)) {
            result = (ssize_t)count;
        } else if (process->emulator->output_callback != NULL) {
            for (i = 0; i < (size_t)count; ++i) {
                process->emulator->output_callback(process->emulator->output_context, bytes[i]);
            }
            result = (ssize_t)count;
        } else {
            FILE *stream = handle == 0x11u ? stdout : stderr;
            result = (ssize_t)fwrite(bytes, 1, (size_t)count, stream);
            fflush(stream);
        }
    } else {
        result = io == NULL ? -1 : xx_io_write(io, bytes, (size_t)count);
    }
    free(bytes);
    if (result >= 0 && bytes_written != 0 && !win_store(process, bytes_written, 4u, (uint32_t)result)) result = -1;
    process->last_error = result < 0 ? 6u : 0u;
    return result < 0 ? 0u : 1u;
}

static size_t win_encode_utf8(uint32_t scalar, uint8_t *output)
{
    if (scalar < 0x80u) {
        output[0] = (uint8_t)scalar;
        return 1u;
    }
    if (scalar < 0x800u) {
        output[0] = (uint8_t)(0xc0u | (scalar >> 6u));
        output[1] = (uint8_t)(0x80u | (scalar & 0x3fu));
        return 2u;
    }
    if (scalar < 0x10000u) {
        output[0] = (uint8_t)(0xe0u | (scalar >> 12u));
        output[1] = (uint8_t)(0x80u | ((scalar >> 6u) & 0x3fu));
        output[2] = (uint8_t)(0x80u | (scalar & 0x3fu));
        return 3u;
    }
    output[0] = (uint8_t)(0xf0u | (scalar >> 18u));
    output[1] = (uint8_t)(0x80u | ((scalar >> 12u) & 0x3fu));
    output[2] = (uint8_t)(0x80u | ((scalar >> 6u) & 0x3fu));
    output[3] = (uint8_t)(0x80u | (scalar & 0x3fu));
    return 4u;
}
static uint64_t win_console_write_w(xxemul_windows *process, uint64_t handle, uint64_t buffer, uint64_t count, uint64_t chars_written)
{
    uint16_t *chars;
    size_t i;
    if (chars_written != 0 && !win_store(process, chars_written, 4u, 0)) return 0;
    if (count == 0) return 1;
    if (count > WIN_MAX_IO) {
        process->last_error = 8u;
        return 0;
    }
    chars = (uint16_t *)malloc((size_t)(count * 2u));
    if (chars == NULL) {
        process->last_error = 8u;
        return 0;
    }
    if (!win_read(process, buffer, chars, (size_t)count * 2u)) {
        free(chars);
        process->last_error = 487u;
        return 0;
    }
    for (i = 0; i < (size_t)count; ++i) {
        uint16_t ch = chars[i];
        if (process->emulator->output_callback != NULL) {
            if (ch < 0x80) {
                process->emulator->output_callback(process->emulator->output_context, (uint8_t)ch);
            } else {
#if defined(_WIN32)
                char utf8[4];
                int len = WideCharToMultiByte(CP_UTF8, 0, (LPCWCH)&ch, 1, utf8, sizeof(utf8), NULL, NULL);
#else
                /* Same as CP_UTF8: a lone surrogate becomes U+FFFD. */
                uint8_t utf8[4];
                int len = (int)win_encode_utf8(ch >= 0xd800u && ch <= 0xdfffu ? 0xfffdu : ch, utf8);
#endif
                int k;
                for (k = 0; k < len; ++k) {
                    process->emulator->output_callback(process->emulator->output_context, (uint8_t)utf8[k]);
                }
            }
        } else {
            FILE *stream = handle == 0x12u ? stderr : stdout;
            if (ch < 0x80) {
                fputc((int)ch, stream);
            } else {
#if defined(_WIN32)
                char utf8[8];
                int len = WideCharToMultiByte(CP_UTF8, 0, (LPCWCH)&ch, 1, utf8, sizeof(utf8), NULL, NULL);
                if (len > 0) {
                    fwrite(utf8, 1, (size_t)len, stream);
                } else {
                    fputc('?', stream);
                }
#else
                fputc('?', stream);
#endif
            }
        }
    }
    if (process->emulator->output_callback == NULL) {
        fflush(handle == 0x12u ? stderr : stdout);
    }
    free(chars);
    if (chars_written != 0) win_store(process, chars_written, 4u, (uint32_t)count);
    return 1;
}

static int win_get_arg(xxemul_windows *process, uint8_t index, uint64_t *argument)
{
    xxemul *emulator = process->emulator;
    uint64_t sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    if (emulator->mode == XXEMUL_MODE_X86_32) return win_load(process, sp + 4u + (uint64_t)index * 4u, 4u, argument);
    if (index == 0u) {
        *argument = emulator->x86.gpr[XXEMUL_X86_RCX];
        return 1;
    }
    if (index == 1u) {
        *argument = emulator->x86.gpr[XXEMUL_X86_RDX];
        return 1;
    }
    if (index == 2u) {
        *argument = emulator->x86.gpr[XXEMUL_X86_R8];
        return 1;
    }
    if (index == 3u) {
        *argument = emulator->x86.gpr[XXEMUL_X86_R9];
        return 1;
    }
    return win_load(process, sp + 40u + (uint64_t)(index - 4u) * 8u, 8u, argument);
}

static void win_thread_shadow(xxemul *shadow, const win_thread_context *thread)
{
    shadow->x86 = thread->cpu;
    shadow->arm = thread->arm_cpu;
    shadow->mode = thread->cpu_mode;
    shadow->arm_thread_pointer = thread->arm_thread_pointer;
    shadow->arm_thread_pointer_valid = thread->arm_thread_pointer_valid;
    memcpy(shadow->arm_break_value, thread->arm_break_value, sizeof(thread->arm_break_value));
    memcpy(shadow->arm_watch_value, thread->arm_watch_value, sizeof(thread->arm_watch_value));
    memcpy(shadow->arm_break_control, thread->arm_break_control, sizeof(thread->arm_break_control));
    memcpy(shadow->arm_watch_control, thread->arm_watch_control, sizeof(thread->arm_watch_control));
    memcpy(shadow->x87_raw, thread->x87_raw, sizeof(shadow->x87_raw));
    shadow->x87_tags = thread->x87_tags;
    memcpy(shadow->x87_stack, thread->x87_stack, sizeof(thread->x87_stack));
    memcpy(shadow->x87_int_val, thread->x87_int_val, sizeof(thread->x87_int_val));
    memcpy(shadow->x87_is_int, thread->x87_is_int, sizeof(thread->x87_is_int));
    shadow->x87_depth = thread->x87_depth;
    shadow->x87_top = thread->x87_top;
    shadow->x87_control = thread->x87_control;
    shadow->x87_status = thread->x87_status;
    memcpy(shadow->x86_debug, thread->x86_debug, sizeof(thread->x86_debug));
    shadow->x86_mxcsr = thread->x86_mxcsr;
}

static win_thread_context *win_context_thread(xxemul_windows *process, uint64_t handle, unsigned width)
{
    win_handle *entry;
    if (handle == (width == 8u ? UINT64_MAX - 1u : UINT32_MAX - 1u)) return &process->threads[process->thread_current];
    entry = win_handle_at(process, handle);
    if (!entry || entry->kind != WIN_HANDLE_THREAD || entry->child_slot || entry->thread_finished || entry->thread_slot >= WIN_MAX_THREADS ||
        !process->threads[entry->thread_slot].active || process->threads[entry->thread_slot].id != entry->object_id)
        return NULL;
    return &process->threads[entry->thread_slot];
}

static xxemul_status win_capture_thread_context(xxemul_windows *process, uint64_t handle, uint64_t address, uint8_t word_size, uint64_t *result)
{
    xxemul shadow = *process->emulator;
    win_thread_context *thread = win_context_thread(process, handle, word_size);
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    size_t size = xxemul_windows_context_size(&shadow);
    uint32_t flags;
    uint64_t return_address;
    xxemul_status status;
    if (!thread) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, address, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    flags = win_le32(bytes + (shadow.arch == XXEMUL_ARCH_X86 && word_size == 8u ? 48u : 0u));
    if (thread != &process->threads[process->thread_current]) win_thread_shadow(&shadow, thread);
    else if (shadow.arch == XXEMUL_ARCH_X86) {
        if (!win_load(process, shadow.x86.gpr[XXEMUL_X86_RSP], word_size, &return_address)) return XXEMUL_STATUS_ADDRESS_FAULT;
        shadow.x86.ip = return_address;
        shadow.x86.gpr[XXEMUL_X86_RSP] += word_size == 8u ? 8u : 12u;
        shadow.x86.gpr[XXEMUL_X86_RAX] = 1u;
    } else {
        return_address = shadow.arm.gpr[word_size == 8u ? 30u : 14u];
        shadow.arm.pc = return_address & (word_size == 8u ? UINT64_MAX : ~UINT64_C(1));
        if (word_size == 4u) shadow.arm.pstate = (shadow.arm.pstate & ~UINT32_C(0x20)) | (return_address & 1u ? 0x20u : 0u);
        shadow.arm.gpr[0] = 1u;
    }
    status = shadow.arch == XXEMUL_ARCH_ARM ? xxemul_windows_context_capture_arm(&shadow, &shadow.arm, bytes, size, flags)
                                            : xxemul_windows_context_capture(&shadow, &shadow.x86, bytes, size, flags);
    if (status != XXEMUL_STATUS_OK) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_write(process, address, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_set_thread_context(xxemul_windows *process, uint64_t handle, uint64_t address, uint64_t *result)
{
    xxemul shadow = *process->emulator;
    win_thread_context *thread = win_context_thread(process, handle, win_word_size(&shadow));
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    size_t size = xxemul_windows_context_size(&shadow);
    xxemul_status status;
    if (!thread) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (thread == &process->threads[process->thread_current] || !thread->suspended) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, address, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_thread_shadow(&shadow, thread);
    status = xxemul_windows_context_restore(&shadow, bytes, size);
    if (status != XXEMUL_STATUS_OK) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    thread->cpu = shadow.x86;
    thread->arm_cpu = shadow.arm;
    thread->cpu_mode = shadow.mode;
    memcpy(thread->arm_break_value, shadow.arm_break_value, sizeof(thread->arm_break_value));
    memcpy(thread->arm_watch_value, shadow.arm_watch_value, sizeof(thread->arm_watch_value));
    memcpy(thread->arm_break_control, shadow.arm_break_control, sizeof(thread->arm_break_control));
    memcpy(thread->arm_watch_control, shadow.arm_watch_control, sizeof(thread->arm_watch_control));
    memcpy(thread->x87_raw, shadow.x87_raw, sizeof(thread->x87_raw));
    thread->x87_tags = shadow.x87_tags;
    memcpy(thread->x87_stack, shadow.x87_stack, sizeof(thread->x87_stack));
    memcpy(thread->x87_int_val, shadow.x87_int_val, sizeof(thread->x87_int_val));
    memcpy(thread->x87_is_int, shadow.x87_is_int, sizeof(thread->x87_is_int));
    thread->x87_depth = shadow.x87_depth;
    thread->x87_top = shadow.x87_top;
    thread->x87_control = shadow.x87_control;
    thread->x87_status = shadow.x87_status;
    memcpy(thread->x86_debug, shadow.x86_debug, sizeof(thread->x86_debug));
    thread->x86_mxcsr = shadow.x86_mxcsr;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static const uint16_t win_cp1252_upper[32] = {0x20acu, 0x0081u, 0x201au, 0x0192u, 0x201eu, 0x2026u, 0x2020u, 0x2021u, 0x02c6u, 0x2030u, 0x0160u,
                                              0x2039u, 0x0152u, 0x008du, 0x017du, 0x008fu, 0x0090u, 0x2018u, 0x2019u, 0x201cu, 0x201du, 0x2022u,
                                              0x2013u, 0x2014u, 0x02dcu, 0x2122u, 0x0161u, 0x203au, 0x0153u, 0x009du, 0x017eu, 0x0178u};

static uint32_t win_code_page(uint32_t code_page)
{
    return code_page == 0u || code_page == 1u || code_page == 3u ? 1252u : code_page;
}

static xxemul_status win_conversion_input(xxemul_windows *process, uint64_t address, int32_t length, size_t unit_size, uint8_t **bytes, size_t *units)
{
    size_t count = 0u;
    uint8_t *buffer;
    if (address == 0u || length == 0 || length < -1 || length > (int32_t)(WIN_MAX_IO / 4u)) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (length == -1) {
        uint64_t ch;
        do {
            if (count >= WIN_MAX_IO / 4u) {
                process->last_error = 87u;
                return XXEMUL_STATUS_OK;
            }
            if (!win_load(process, address + count * unit_size, (uint8_t)unit_size, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            ++count;
        } while (ch != 0u);
    } else count = (size_t)length;
    buffer = (uint8_t *)malloc(count * unit_size);
    if (buffer == NULL) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, address, buffer, count * unit_size)) {
        free(buffer);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *bytes = buffer;
    *units = count;
    return XXEMUL_STATUS_OK;
}

static int win_utf8_scalar(const uint8_t *bytes, size_t available, uint32_t *scalar, size_t *length)
{
    uint8_t first = bytes[0];
    uint32_t value;
    size_t count, index;
    if (first < 0x80u) {
        *scalar = first;
        *length = 1u;
        return 1;
    }
    if (first >= 0xc2u && first <= 0xdfu) {
        value = first & 0x1fu;
        count = 2u;
    } else if (first >= 0xe0u && first <= 0xefu) {
        value = first & 0x0fu;
        count = 3u;
    } else if (first >= 0xf0u && first <= 0xf4u) {
        value = first & 0x07u;
        count = 4u;
    } else return 0;
    if (available < count) return 0;
    for (index = 1u; index < count; ++index) {
        if ((bytes[index] & 0xc0u) != 0x80u) return 0;
        value = (value << 6u) | (bytes[index] & 0x3fu);
    }
    if ((count == 2u && value < 0x80u) || (count == 3u && value < 0x800u) || (count == 4u && value < 0x10000u) || (value >= 0xd800u && value <= 0xdfffu) ||
        value > 0x10ffffu)
        return 0;
    *scalar = value;
    *length = count;
    return 1;
}

#if defined(_WIN32)
static xxemul_status win_multi_byte_to_wide(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    UINT code_page = (UINT)arg[0];
    DWORD flags = (DWORD)arg[1];
    int cb_multi = (int)(int32_t)arg[3];
    int cch_wide = (int)(int32_t)arg[5];
    uint8_t *input = NULL;
    size_t units = 0u;
    xxemul_status status;

    if (cch_wide < 0 || (cch_wide != 0 && arg[4] == 0u)) {
        process->last_error = 1004u;
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    status = win_conversion_input(process, arg[2], cb_multi, 1u, &input, &units);
    if (status != XXEMUL_STATUS_OK || input == NULL) return status;

    if (cch_wide == 0) {
        int needed = MultiByteToWideChar(code_page, flags, (const char *)input, (int)units, NULL, 0);
        if (needed <= 0) {
            process->last_error = GetLastError();
            *result = 0u;
        } else {
            *result = (uint64_t)needed;
        }
    } else {
        wchar_t *wbuf = (wchar_t *)malloc((size_t)cch_wide * sizeof(wchar_t));
        if (wbuf == NULL) {
            free(input);
            process->last_error = 8u;
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        int converted = MultiByteToWideChar(code_page, flags, (const char *)input, (int)units, wbuf, cch_wide);
        if (converted <= 0) {
            process->last_error = GetLastError();
            *result = 0u;
        } else {
            if (!win_write(process, arg[4], (const uint8_t *)wbuf, (size_t)converted * sizeof(wchar_t))) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
            } else {
                *result = (uint64_t)converted;
            }
        }
        free(wbuf);
    }
    free(input);
    return status;
}

static xxemul_status win_wide_to_multi_byte(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    UINT code_page = (UINT)arg[0];
    DWORD flags = (DWORD)arg[1];
    int cch_wide = (int)(int32_t)arg[3];
    int cb_multi = (int)(int32_t)arg[5];
    uint8_t *input = NULL;
    size_t units = 0u;
    xxemul_status status;

    if (cb_multi < 0 || (cb_multi != 0 && arg[4] == 0u)) {
        process->last_error = 1004u;
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    status = win_conversion_input(process, arg[2], cch_wide, 2u, &input, &units);
    if (status != XXEMUL_STATUS_OK || input == NULL) return status;

    if (cb_multi == 0) {
        int needed = WideCharToMultiByte(code_page, flags, (const wchar_t *)input, (int)units, NULL, 0, NULL, NULL);
        if (needed <= 0) {
            process->last_error = GetLastError();
            *result = 0u;
        } else {
            *result = (uint64_t)needed;
        }
    } else {
        char *mb_buf = (char *)malloc((size_t)cb_multi);
        if (mb_buf == NULL) {
            free(input);
            process->last_error = 8u;
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        BOOL used_default = FALSE;
        int converted = WideCharToMultiByte(code_page, flags, (const wchar_t *)input, (int)units, mb_buf, cb_multi, NULL, arg[7] != 0 ? &used_default : NULL);
        if (converted <= 0) {
            process->last_error = GetLastError();
            *result = 0u;
        } else {
            if (!win_write(process, arg[4], (const uint8_t *)mb_buf, (size_t)converted)) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
            } else {
                *result = (uint64_t)converted;
                if (arg[7] != 0) win_store(process, arg[7], 4u, (uint32_t)used_default);
            }
        }
        free(mb_buf);
    }
    free(input);
    return status;
}
#else
static xxemul_status win_multi_byte_to_wide(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint32_t code_page = win_code_page((uint32_t)arg[0]);
    uint32_t flags = (uint32_t)arg[1];
    uint8_t *input = NULL, *output;
    size_t units = 0u, used = 0u, index;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (code_page != 1252u && code_page != 65001u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((flags & ~(code_page == 65001u ? 8u : 11u)) != 0u || (int32_t)arg[5] < 0 || ((int32_t)arg[5] != 0 && arg[4] == 0u)) {
        process->last_error = 1004u;
        return XXEMUL_STATUS_OK;
    }
    status = win_conversion_input(process, arg[2], (int32_t)arg[3], 1u, &input, &units);
    if (status != XXEMUL_STATUS_OK || input == NULL) return status;
    output = (uint8_t *)malloc(units * 4u);
    if (output == NULL) {
        free(input);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    for (index = 0u; index < units;) {
        uint32_t scalar;
        size_t consumed = 1u;
        if (code_page == 1252u) {
            uint8_t ch = input[index];
            scalar = ch >= 0x80u && ch < 0xa0u ? win_cp1252_upper[ch - 0x80u] : ch;
        } else if (!win_utf8_scalar(input + index, units - index, &scalar, &consumed)) {
            if ((flags & 8u) != 0u) {
                process->last_error = 1113u;
                break;
            }
            scalar = 0xfffdu;
        }
        index += consumed;
        if (scalar > 0xffffu) {
            uint32_t pair = scalar - 0x10000u;
            uint16_t high = (uint16_t)(0xd800u + (pair >> 10u));
            uint16_t low = (uint16_t)(0xdc00u + (pair & 0x3ffu));
            output[used++] = (uint8_t)high;
            output[used++] = (uint8_t)(high >> 8u);
            output[used++] = (uint8_t)low;
            output[used++] = (uint8_t)(low >> 8u);
        } else {
            output[used++] = (uint8_t)scalar;
            output[used++] = (uint8_t)(scalar >> 8u);
        }
    }
    if (index == units) {
        if ((int32_t)arg[5] == 0) *result = used / 2u;
        else if (used / 2u > (size_t)(int32_t)arg[5]) process->last_error = 122u;
        else if (!win_write(process, arg[4], output, used)) status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = used / 2u;
    }
    free(output);
    free(input);
    return status;
}

static xxemul_status win_wide_to_multi_byte(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint32_t code_page = win_code_page((uint32_t)arg[0]);
    uint32_t flags = (uint32_t)arg[1];
    uint8_t *input = NULL, *output, fallback = '?';
    size_t units = 0u, used = 0u, index;
    uint64_t default_character;
    int substituted = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (code_page != 1252u && code_page != 65001u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((flags & ~(code_page == 65001u ? 0x80u : 0x400u)) != 0u || (int32_t)arg[5] < 0 || ((int32_t)arg[5] != 0 && arg[4] == 0u) ||
        (code_page == 65001u && (arg[6] != 0u || arg[7] != 0u))) {
        process->last_error = 1004u;
        return XXEMUL_STATUS_OK;
    }
    status = win_conversion_input(process, arg[2], (int32_t)arg[3], 2u, &input, &units);
    if (status != XXEMUL_STATUS_OK || input == NULL) return status;
    if (arg[6] != 0u) {
        if (!win_load(process, arg[6], 1u, &default_character)) {
            free(input);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        fallback = (uint8_t)default_character;
    }
    output = (uint8_t *)malloc(units * 4u);
    if (output == NULL) {
        free(input);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    for (index = 0u; index < units; ++index) {
        uint32_t scalar = win_le16(input + index * 2u);
        if (scalar >= 0xd800u && scalar <= 0xdbffu && index + 1u < units) {
            uint32_t low = win_le16(input + (index + 1u) * 2u);
            if (low >= 0xdc00u && low <= 0xdfffu) {
                scalar = 0x10000u + ((scalar - 0xd800u) << 10u) + low - 0xdc00u;
                ++index;
            }
        }
        if (scalar >= 0xd800u && scalar <= 0xdfffu) {
            if ((flags & 0x80u) != 0u) {
                process->last_error = 1113u;
                break;
            }
            scalar = 0xfffdu;
        }
        if (code_page == 65001u) used += win_encode_utf8(scalar, output + used);
        else {
            size_t cp_index;
            if (scalar < 0x80u || (scalar >= 0xa0u && scalar <= 0xffu)) output[used++] = (uint8_t)scalar;
            else {
                for (cp_index = 0u; cp_index < 32u; ++cp_index) {
                    if (win_cp1252_upper[cp_index] == scalar) break;
                }
                if (cp_index == 32u) {
                    output[used++] = fallback;
                    substituted = 1;
                } else output[used++] = (uint8_t)(0x80u + cp_index);
            }
        }
    }
    if (index == units) {
        if ((int32_t)arg[5] == 0) *result = used;
        else if (used > (size_t)(int32_t)arg[5]) process->last_error = 122u;
        else if (!win_write(process, arg[4], output, used)) status = XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = used;
        if (*result != 0u && arg[7] != 0u && !win_store(process, arg[7], 4u, (uint32_t)substituted)) status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    free(output);
    free(input);
    return status;
}
#endif

static xxemul_status win_console_update_cells(xxemul_windows *process, const uint64_t *arg, uint64_t *result, int attributes)
{
    int x = (int16_t)arg[3], y = (int16_t)(arg[3] >> 16u);
    if (arg[0] != 0x11u && arg[0] != 0x12u) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (!arg[4] || !win_console_in_bounds(x, y)) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    size_t index = win_console_index(x, y);
    size_t count = (uint32_t)arg[2];
    size_t available = WIN_CONSOLE_WIDTH * WIN_CONSOLE_HEIGHT - index;
    if (count > available) count = available;
    if (!win_memory_span(process, arg[4], 4u) || (attributes && count && !win_memory_span(process, arg[1], count * 2u)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0; i < count; ++i) {
        win_console_cell *cell = &process->console_cells[index + i];
        if (attributes) {
            uint64_t value;
            if (!win_load(process, arg[1] + i * 2u, 2u, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            cell->attributes = (uint16_t)value;
        } else cell->character = (uint8_t)arg[1];
    }
    if (!win_store(process, arg[4], 4u, count)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static void win_console_advance_row(xxemul_windows *process)
{
    if (process->console_cursor_y + 1u < WIN_CONSOLE_HEIGHT) {
        ++process->console_cursor_y;
        return;
    }
    win_console_cell *cells = process->console_cells;
    size_t last_row = WIN_CONSOLE_WIDTH * (WIN_CONSOLE_HEIGHT - 1u);
    memmove(cells, cells + WIN_CONSOLE_WIDTH, last_row * sizeof(*cells));
    for (size_t x = 0; x < WIN_CONSOLE_WIDTH; ++x)
        cells[last_row + x] = (win_console_cell){' ', process->console_attributes};
}

static void win_console_put_byte(xxemul_windows *process, uint8_t byte)
{
    if (process->console_output_mode & 1u) {
        if (byte == '\r') { process->console_cursor_x = 0u; return; }
        if (byte == '\n') { win_console_advance_row(process); return; }
        if (byte == '\b') { if (process->console_cursor_x) --process->console_cursor_x; return; }
        if (byte == '\a') return;
        if (byte == '\t') {
            unsigned spaces = 8u - process->console_cursor_x % 8u;
            for (unsigned i = 0; i < spaces; ++i) win_console_put_byte(process, ' ');
            return;
        }
    }
    size_t index = win_console_index(process->console_cursor_x, process->console_cursor_y);
    process->console_cells[index] = (win_console_cell){byte, process->console_attributes};
    if (process->console_cursor_x + 1u < WIN_CONSOLE_WIDTH) ++process->console_cursor_x;
    else if (process->console_output_mode & 2u) {
        process->console_cursor_x = 0u;
        win_console_advance_row(process);
    }
}

static xxemul_status win_console_read_input(xxemul_windows *process, const uint64_t *arg, uint64_t *result, int wide)
{
    xxemul *emulator = process->emulator;
    const size_t capacity = sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]);
    uint8_t records[32u * 20u] = {0};
    if (arg[0] != 0x10u) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (!arg[1] || !arg[3] || !(uint32_t)arg[2]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!emulator->key_count) return XXEMUL_STATUS_INPUT_REQUIRED;
    size_t count = (uint32_t)arg[2];
    if (count > emulator->key_count) count = emulator->key_count;
    if (!win_memory_span(process, arg[1], count * 20u) || !win_memory_span(process, arg[3], 4u))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0; i < count; ++i) {
        uint16_t key = emulator->key_queue[(emulator->key_head + i) % capacity];
        uint8_t ascii = (uint8_t)key;
        uint16_t vk = ascii >= 'a' && ascii <= 'z' ? (uint16_t)(ascii - 'a' + 'A') : ascii;
        uint8_t *record = records + i * 20u;
        win_put16(record, 1u);      /* KEY_EVENT */
        win_put32(record + 4, 1u);  /* bKeyDown */
        win_put16(record + 8, 1u);  /* wRepeatCount */
        win_put16(record + 10, vk);
        win_put16(record + 12, key >> 8u);
        win_put16(record + 14, wide ? win_reg_ansi(ascii) : ascii);
    }
    if (!win_write(process, arg[1], records, count * 20u) || !win_store(process, arg[3], 4u, count))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->key_head = (uint8_t)((emulator->key_head + count) % capacity);
    emulator->key_count -= (uint8_t)count;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_console_transfer(xxemul_windows *process, const uint64_t *arg, uint64_t *result, int read_output)
{
    win_console_rect requested, written;
    int width = (int16_t)arg[2];
    int height = (int16_t)(arg[2] >> 16u);
    int source_x = (int16_t)arg[3];
    int source_y = (int16_t)(arg[3] >> 16u);
    int x, y, found = 0;
    if (arg[0] != 0x11u && arg[0] != 0x12u) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (width <= 0 || height <= 0 || source_x < 0 || source_y < 0 || source_x >= width || source_y >= height) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_console_read_rect(process, arg[4], &requested)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (requested.left > requested.right || requested.top > requested.bottom) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    written.left = 0;
    written.top = 0;
    written.right = -1;
    written.bottom = -1;
    for (y = 0; y < WIN_CONSOLE_HEIGHT; ++y) {
        if (y < requested.top || y > requested.bottom) continue;
        for (x = 0; x < WIN_CONSOLE_WIDTH; ++x) {
            int sx = source_x + x - requested.left;
            int sy = source_y + y - requested.top;
            uint64_t guest_cell, cell_value;
            win_console_cell *cell;
            if (x < requested.left || x > requested.right || sx < 0 || sx >= width || sy < 0 || sy >= height) continue;
            guest_cell = arg[1] + ((uint64_t)sy * (uint64_t)width + (uint64_t)sx) * 4u;
            cell = &process->console_cells[win_console_index(x, y)];
            if (read_output) {
                cell_value = (uint64_t)cell->character | ((uint64_t)cell->attributes << 16u);
                if (!win_store(process, guest_cell, 4u, cell_value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else {
                if (!win_load(process, guest_cell, 4u, &cell_value)) return XXEMUL_STATUS_ADDRESS_FAULT;
                cell->character = (uint8_t)cell_value;
                cell->attributes = (uint16_t)(cell_value >> 16u);
            }
            if (!found) {
                written.left = written.right = (int16_t)x;
                written.top = written.bottom = (int16_t)y;
                found = 1;
            } else {
                if (x < written.left) written.left = (int16_t)x;
                if (x > written.right) written.right = (int16_t)x;
                if (y < written.top) written.top = (int16_t)y;
                if (y > written.bottom) written.bottom = (int16_t)y;
            }
        }
    }
    if (!win_console_write_rect(process, arg[4], &written)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_console_scroll(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    win_console_rect source = {0};
    win_console_rect clip = {0, 0, WIN_CONSOLE_WIDTH - 1, WIN_CONSOLE_HEIGHT - 1};
    win_console_cell old[WIN_CONSOLE_WIDTH * WIN_CONSOLE_HEIGHT];
    uint64_t fill_value;
    int dest_x = (int16_t)arg[3];
    int dest_y = (int16_t)(arg[3] >> 16u);
    int x, y, left, right, top, bottom;
    if (arg[0] != 0x11u && arg[0] != 0x12u) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_console_read_rect(process, arg[1], &source) || (arg[2] != 0u && !win_console_read_rect(process, arg[2], &clip)) ||
        !win_load(process, arg[4], 4u, &fill_value))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (source.left > source.right || source.top > source.bottom || clip.left > clip.right || clip.top > clip.bottom) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    left = source.left > clip.left ? source.left : clip.left;
    right = source.right < clip.right ? source.right : clip.right;
    top = source.top > clip.top ? source.top : clip.top;
    bottom = source.bottom < clip.bottom ? source.bottom : clip.bottom;
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right >= WIN_CONSOLE_WIDTH) right = WIN_CONSOLE_WIDTH - 1;
    if (bottom >= WIN_CONSOLE_HEIGHT) bottom = WIN_CONSOLE_HEIGHT - 1;
    memcpy(old, process->console_cells, sizeof(old));
    for (y = top; y <= bottom; ++y) {
        for (x = left; x <= right; ++x) {
            win_console_cell *cell;
            cell = &process->console_cells[win_console_index(x, y)];
            cell->character = (uint8_t)fill_value;
            cell->attributes = (uint16_t)(fill_value >> 16u);
        }
    }
    for (y = top; y <= bottom; ++y) {
        for (x = left; x <= right; ++x) {
            int to_x = dest_x + x - source.left;
            int to_y = dest_y + y - source.top;
            if (!win_console_in_bounds(to_x, to_y) || to_x < clip.left || to_x > clip.right || to_y < clip.top || to_y > clip.bottom) continue;
            process->console_cells[win_console_index(to_x, to_y)] = old[win_console_index(x, y)];
        }
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

static uint64_t win_errno_address(const xxemul_windows *process)
{
    return process->runtime_base + (process->thread_current ? 0x19000u + process->thread_current * 8u : WIN_CRT_DATA_OFFSET + 32u);
}

static xxemul_status win_crt_errno(xxemul_windows *process, uint32_t value)
{
    return win_store(process, win_errno_address(process), 4u, value) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_crt_write_tm(xxemul_windows *process, uint64_t address, const struct tm *calendar)
{
    uint8_t bytes[36];
    win_put32(bytes + 0u, (uint32_t)calendar->tm_sec);
    win_put32(bytes + 4u, (uint32_t)calendar->tm_min);
    win_put32(bytes + 8u, (uint32_t)calendar->tm_hour);
    win_put32(bytes + 12u, (uint32_t)calendar->tm_mday);
    win_put32(bytes + 16u, (uint32_t)calendar->tm_mon);
    win_put32(bytes + 20u, (uint32_t)calendar->tm_year);
    win_put32(bytes + 24u, (uint32_t)calendar->tm_wday);
    win_put32(bytes + 28u, (uint32_t)calendar->tm_yday);
    win_put32(bytes + 32u, (uint32_t)calendar->tm_isdst);
    return win_write(process, address, bytes, sizeof(bytes));
}

typedef enum win_crt_stat_layout {
    WIN_CRT_STAT_EXTENDED,
    WIN_CRT_STAT_CRTDLL,
    WIN_CRT_STAT_MSVCRT32
} win_crt_stat_layout;

typedef struct win_crt_stat32_values {
    uint16_t device;
    uint16_t mode;
    uint16_t links;
    int64_t size;
    int64_t access;
    int64_t modification;
    int64_t creation;
} win_crt_stat32_values;

static xxemul_status win_crt_store_stat32(xxemul_windows *process, uint64_t output, win_crt_stat_layout layout,
                                         const win_crt_stat32_values *values, uint64_t *result)
{
    /* CRTDLL uses 16-bit device fields. MSVCRT's legacy stat32 uses 32-bit fields. */
    const int wide_device = layout == WIN_CRT_STAT_MSVCRT32;
    const size_t size_offset = wide_device ? 20u : 16u;
    const size_t mode_offset = wide_device ? 6u : 4u;
    uint8_t record[36] = {0};
    if (values->size > INT32_MAX) {
        *result = UINT32_MAX;
        return win_crt_errno(process, 132u);
    }
    if (wide_device) {
        win_put32(record, values->device);
        win_put32(record + 16u, values->device);
    } else {
        win_put16(record, values->device);
        win_put16(record + 12u, values->device);
    }
    win_put16(record + mode_offset, values->mode);
    win_put16(record + mode_offset + 2u, values->links);
    win_put32(record + size_offset, (uint32_t)values->size);
    win_put32(record + size_offset + 4u, (uint32_t)values->access);
    win_put32(record + size_offset + 8u, (uint32_t)values->modification);
    win_put32(record + size_offset + 12u, (uint32_t)values->creation);
    return win_write(process, output, record, size_offset + 16u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_crt_store_stat(xxemul_windows *process, const char *host_path, uint64_t output, uint8_t time_size,
                                       win_crt_stat_layout layout, uint16_t drive, xx_io_device *descriptor, uint64_t *result)
{
    uint8_t zero[56] = {0};
#if defined(_WIN32)
    struct _stat64 attributes;
#else
    struct stat attributes;
#endif
#if defined(_WIN32)
    if (_stat64(host_path, &attributes) != 0) {
#else
    if (stat(host_path, &attributes) != 0) {
#endif
        *result = UINT32_MAX;
        return win_crt_errno(process, errno == EACCES ? 13u : 2u);
    }
    if (layout != WIN_CRT_STAT_EXTENDED) {
        win_crt_stat32_values values = {
            drive, (uint16_t)attributes.st_mode, (uint16_t)attributes.st_nlink, attributes.st_size,
            attributes.st_atime, attributes.st_mtime, attributes.st_ctime
        };
        if (descriptor != NULL) {
            /* The open descriptor supplies size and cannot infer executable mode from its name. */
            values.size = xx_io_total_size(descriptor);
            values.mode = (uint16_t)(0x8124u | ((values.mode & 0x80u) != 0u ? 0x92u : 0u));
        }
        if (values.size < 0) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 5u);
        }
        return win_crt_store_stat32(process, output, layout, &values, result);
    }
    if (!win_write(process, output, zero, time_size == 8u ? 56u : 48u) || !win_store(process, output + 6u, 2u, (uint16_t)attributes.st_mode) ||
        !win_store(process, output + 8u, 2u, (uint16_t)attributes.st_nlink) || !win_store(process, output + 24u, 8u, (uint64_t)attributes.st_size) ||
        !win_store(process, output + 32u, time_size, (uint64_t)attributes.st_atime) ||
        !win_store(process, output + 32u + time_size, time_size, (uint64_t)attributes.st_mtime) ||
        !win_store(process, output + 32u + 2u * time_size, time_size, (uint64_t)attributes.st_ctime))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_copy(xxemul_windows *process, uint64_t destination, uint64_t source, uint64_t count)
{
    uint8_t bytes[4096];
    int reverse;
    uint64_t offset;
    if (count > WIN_MAX_IO || source > UINT64_MAX - count || destination > UINT64_MAX - count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    reverse = destination > source && destination - source < count;
    for (offset = 0u; offset < count;) {
        size_t chunk = (size_t)(count - offset > sizeof(bytes) ? sizeof(bytes) : count - offset);
        uint64_t at = reverse ? count - offset - chunk : offset;
        if (!win_read(process, source + at, bytes, chunk) || !win_write(process, destination + at, bytes, chunk)) return XXEMUL_STATUS_ADDRESS_FAULT;
        offset += chunk;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_fill(xxemul_windows *process, uint64_t destination, uint8_t character, uint64_t count)
{
    uint8_t bytes[4096];
    uint64_t offset;
    if (count > WIN_MAX_IO || destination > UINT64_MAX - count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    memset(bytes, character, sizeof(bytes));
    for (offset = 0u; offset < count;) {
        size_t chunk = (size_t)(count - offset > sizeof(bytes) ? sizeof(bytes) : count - offset);
        if (!win_write(process, destination + offset, bytes, chunk)) return XXEMUL_STATUS_ADDRESS_FAULT;
        offset += chunk;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_string_length(xxemul_windows *process, uint64_t address, uint8_t unit_size, uint64_t *length)
{
    uint64_t ch;
    for (*length = 0u; *length < WIN_MAX_IO / unit_size; ++*length) {
        if (!win_load(process, address + *length * unit_size, unit_size, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (ch == 0u) return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status win_crt_read_wide_string(xxemul_windows *process, uint64_t address, wchar_t **text)
{
    uint64_t length;
    wchar_t *units;
    uint8_t bytes[4096];
    xxemul_status status = win_crt_string_length(process, address, 2u, &length);
    if (status != XXEMUL_STATUS_OK) return status;
    units = (wchar_t *)malloc(((size_t)length + 1u) * sizeof(*units));
    if (units == NULL) return XXEMUL_STATUS_OUT_OF_MEMORY;
    /* Preserve UTF-16 code units, including surrogate pairs, on hosts with 32-bit wchar_t. */
    for (size_t offset = 0u; offset < (size_t)length;) {
        size_t count = (size_t)length - offset;
        if (count > sizeof(bytes) / 2u) count = sizeof(bytes) / 2u;
        if (!win_read(process, address + 2u * offset, bytes, 2u * count)) {
            free(units);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        for (size_t i = 0u; i < count; ++i) units[offset + i] = (wchar_t)win_le16(bytes + 2u * i);
        offset += count;
    }
    units[length] = 0;
    *text = units;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_compare_strings(xxemul_windows *process, uint64_t left, uint64_t right, uint64_t limit, int folded, uint64_t *result)
{
    uint64_t index;
    int bounded = limit <= WIN_MAX_IO;
    if (limit > WIN_MAX_IO) limit = WIN_MAX_IO;
    for (index = 0u; index < limit; ++index) {
        uint64_t a, b;
        int difference;
        if (!win_load(process, left + index, 1u, &a) || !win_load(process, right + index, 1u, &b)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (folded) {
            a = (uint8_t)tolower((unsigned char)a);
            b = (uint8_t)tolower((unsigned char)b);
        }
        difference = (int)a - (int)b;
        if (difference != 0) {
            *result = (uint32_t)difference;
            return XXEMUL_STATUS_OK;
        }
        if (a == 0u) return XXEMUL_STATUS_OK;
    }
    return bounded ? XXEMUL_STATUS_OK : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status win_crt_read_string(xxemul_windows *process, uint64_t address, char **buffer, size_t *length)
{
    xxemul_status status;
    uint64_t count;
    status = win_crt_string_length(process, address, 1u, &count);
    if (status != XXEMUL_STATUS_OK) return status;
    *buffer = (char *)malloc((size_t)count + 1u);
    if (*buffer == NULL) return win_crt_errno(process, 12u);
    if (!win_read(process, address, *buffer, (size_t)count + 1u)) {
        free(*buffer);
        *buffer = NULL;
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *length = (size_t)count;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_parse_number(xxemul_windows *process, const uint64_t *arg, uint8_t word_size, int unsigned_value, uint64_t *result)
{
    char *text = NULL, *end = NULL;
    size_t length = 0u;
    int base = (int32_t)arg[2];
    uint32_t guest_error = 0u;
    xxemul_status status;
    if (base != 0 && (base < 2 || base > 36)) {
        guest_error = 22u;
        if (arg[1] != 0u && !win_store(process, arg[1], word_size, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_crt_errno(process, guest_error);
    }
    status = win_crt_read_string(process, arg[0], &text, &length);
    if (status != XXEMUL_STATUS_OK || text == NULL) return status;
    if (unsigned_value) {
        const char *digits = text;
        unsigned long long parsed;
        int negative;
        while (isspace((unsigned char)*digits)) ++digits;
        negative = *digits == '-';
        if (*digits == '-' || *digits == '+') ++digits;
        errno = 0;
        parsed = strtoull(digits, &end, base);
        if (end == digits) end = text;
        else if (errno == ERANGE || parsed > UINT32_MAX) {
            *result = UINT32_MAX;
            guest_error = 34u;
        } else {
            uint32_t narrowed = (uint32_t)parsed;
            *result = negative ? (uint32_t)(0u - narrowed) : narrowed;
        }
    } else {
        long long parsed;
        errno = 0;
        parsed = strtoll(text, &end, base);
        if (errno == ERANGE || parsed > INT32_MAX) {
            *result = INT32_MAX;
            guest_error = 34u;
        } else if (parsed < INT32_MIN) {
            *result = (uint32_t)INT32_MIN;
            guest_error = 34u;
        } else *result = (uint32_t)(int32_t)parsed;
    }
    if (arg[1] != 0u && !win_store(process, arg[1], word_size, arg[0] + (size_t)(end - text))) status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (status == XXEMUL_STATUS_OK && guest_error != 0u) status = win_crt_errno(process, guest_error);
    free(text);
    (void)length;
    return status;
}

/* Guest Windows printf core: all guest reads and final writes are checked.
 * Windows int/long remain 32-bit even on an LP64 host.  IEEE double arguments
 * are copied as bits, never forwarded through a mismatched host vararg. */
typedef struct win_format_args {
    uint64_t cursor;
    unsigned index;
    int direct;
} win_format_args;

typedef struct win_format_buffer {
    uint8_t *bytes;
    size_t length, capacity, limit;
    int wide;
    int truncate; /* wsprintf family: keep limit-1 units, drop the rest */
} win_format_buffer;

/* Units of count that still fit; only a truncating buffer clips. */
static size_t win_format_fit(const win_format_buffer *out, size_t count)
{
    size_t room;
    if (!out->truncate) return count;
    room = out->length < out->limit ? out->limit - 1u - out->length : 0u;
    return count < room ? count : room;
}

static xxemul_status win_format_reserve(win_format_buffer *out, size_t count)
{
    size_t capacity, unit = out->wide ? 2u : 1u;
    uint8_t *bytes;
    if (count > out->limit - out->length) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    count += out->length;
    if (count <= out->capacity) return XXEMUL_STATUS_OK;
    capacity = out->capacity ? out->capacity : 128u;
    while (capacity < count) {
        if (capacity > out->limit / 2u) {
            capacity = out->limit;
            break;
        }
        capacity *= 2u;
    }
    if (capacity > out->limit) capacity = out->limit;
    bytes = (uint8_t *)realloc(out->bytes, capacity * unit);
    if (bytes == NULL) return XXEMUL_STATUS_OUT_OF_MEMORY;
    out->bytes = bytes;
    out->capacity = capacity;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_format_append(win_format_buffer *out, uint16_t character)
{
    xxemul_status status;
    if (win_format_fit(out, 1u) == 0u) return XXEMUL_STATUS_OK;
    status = win_format_reserve(out, 1u);
    if (status != XXEMUL_STATUS_OK) return status;
    if (out->wide) win_put16(out->bytes + out->length * 2u, character);
    else out->bytes[out->length] = (uint8_t)character;
    ++out->length;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_format_repeat(win_format_buffer *out, uint16_t character, size_t count)
{
    xxemul_status status;
    count = win_format_fit(out, count);
    status = win_format_reserve(out, count);
    if (status != XXEMUL_STATUS_OK) return status;
    while (count--) {
        if (out->wide) win_put16(out->bytes + out->length * 2u, character);
        else out->bytes[out->length] = (uint8_t)character;
        ++out->length;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_format_next(xxemul_windows *process, win_format_args *args, unsigned bits, uint64_t *value)
{
    uint8_t word = (uint8_t)win_word_size(process->emulator);
    uint8_t size = bits == 64u ? 8u : 4u;
    if (args->direct) {
        if (args->index > UINT8_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (word == 4u && size == 8u) {
            uint64_t sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
            if (!win_load(process, sp + 4u + (uint64_t)args->index * 4u, 8u, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            args->index += 2u;
        } else {
            if (!win_get_arg(process, (uint8_t)args->index++, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    } else {
        if (args->cursor > UINT64_MAX - (size > word ? size : word)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_load(process, args->cursor, size, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        args->cursor += size > word ? size : word;
    }
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_scan.inc"

static uint16_t win_format_character(uint16_t ch, int source_wide, int output_wide)
{
    unsigned i;
    if (source_wide == output_wide) return ch;
    if (output_wide) return ch >= 0x80u && ch < 0xa0u ? win_cp1252_upper[ch - 0x80u] : ch;
    if (ch < 0x80u || (ch >= 0xa0u && ch <= 0xffu)) return ch;
    for (i = 0u; i < 32u; ++i)
        if (win_cp1252_upper[i] == ch) return (uint16_t)(i + 0x80u);
    return '?';
}

static xxemul_status win_format_string(xxemul_windows *process, win_format_buffer *out, uint64_t address, int source_wide, int precision, unsigned width, int left)
{
    win_format_buffer text = {NULL, 0u, 0u, out->limit, out->wide};
    uint64_t ch;
    size_t index, limit = precision < 0 ? out->limit : (size_t)precision;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (address == 0u) {
        const char *null_text = "(null)";
        for (index = 0u; null_text[index] && index < limit; ++index) {
            status = win_format_append(&text, (uint16_t)null_text[index]);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
    } else {
        for (index = 0u; index < limit; ++index) {
            size_t unit = source_wide ? 2u : 1u;
            if (address > UINT64_MAX - index * unit || !win_load(process, address + index * unit, (uint8_t)unit, &ch)) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
                goto done;
            }
            if (ch == 0u) break;
            status = win_format_append(&text, win_format_character((uint16_t)ch, source_wide, out->wide));
            if (status != XXEMUL_STATUS_OK) goto done;
        }
        /* A string that alone fills a truncating buffer is simply clipped. */
        if (precision < 0 && index == limit && !out->truncate) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            goto done;
        }
    }
    if (!left && width > text.length) {
        status = win_format_repeat(out, ' ', width - text.length);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    {
        size_t copied = win_format_fit(out, text.length);
        status = win_format_reserve(out, copied);
        if (status != XXEMUL_STATUS_OK) goto done;
        if (copied) memcpy(out->bytes + out->length * (out->wide ? 2u : 1u), text.bytes, copied * (out->wide ? 2u : 1u));
        out->length += copied;
    }
    if (left && width > text.length) status = win_format_repeat(out, ' ', width - text.length);
done:
    free(text.bytes);
    return status;
}

static xxemul_status win_format_guest(xxemul_windows *process, uint64_t format, int format_wide, win_format_args *args, win_format_buffer *out)
{
    uint64_t cursor = format, character, value;
    size_t format_count = 0u;
    uint8_t word = (uint8_t)win_word_size(process->emulator), format_unit = format_wide ? 2u : 1u;
    xxemul_status status;
    /* One lookahead unit; do not read past the terminating NUL. */
#define FORMAT_READ()                                                                                                                               \
    do {                                                                                                                                            \
        if (format_count++ >= WIN_MAX_IO / format_unit || cursor > UINT64_MAX - format_unit || !win_load(process, cursor, format_unit, &character)) \
            return XXEMUL_STATUS_ADDRESS_FAULT;                                                                                                     \
        cursor += format_unit;                                                                                                                      \
    } while (0)
#define FORMAT_NEXT(bits)                                        \
    do {                                                         \
        status = win_format_next(process, args, (bits), &value); \
        if (status != XXEMUL_STATUS_OK) return status;           \
    } while (0)
#define FORMAT_APPEND(ch)                                \
    do {                                                 \
        status = win_format_append(out, (uint16_t)(ch)); \
        if (status != XXEMUL_STATUS_OK) return status;   \
    } while (0)
    FORMAT_READ();
    while (character != 0u) {
        char flags[6] = {0}, spec[80], type, length = 0;
        unsigned flag_count = 0u, width = 0u, bits = 32u;
        int precision = -1, left = 0, alternate = 0, is_signed;
        if (character != '%') {
            FORMAT_APPEND(character);
            FORMAT_READ();
            continue;
        }
        FORMAT_READ();
        if (character == '%') {
            FORMAT_APPEND('%');
            FORMAT_READ();
            continue;
        }
        while (character && character < 0x80u && strchr("-+ #0", (int)character) != NULL) {
            if (character == '-') left = 1;
            if (character == '#') alternate = 1;
            if (strchr(flags, (int)character) == NULL && flag_count < sizeof(flags) - 1u) {
                flags[flag_count++] = (char)character;
                flags[flag_count] = '\0';
            }
            FORMAT_READ();
        }
        flags[flag_count] = '\0';
        if (character == '*') {
            FORMAT_NEXT(32u);
            if ((int32_t)value < 0) {
                uint64_t magnitude = (uint64_t)(-(int64_t)(int32_t)value);
                if (magnitude > out->limit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                width = (unsigned)magnitude;
                if (!left) {
                    flags[flag_count++] = '-';
                    flags[flag_count] = '\0';
                }
                left = 1;
            } else width = (uint32_t)value;
            FORMAT_READ();
        } else
            while (character >= '0' && character <= '9') {
                if (width > out->limit / 10u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                width = width * 10u + (unsigned)(character - '0');
                if (width > out->limit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                FORMAT_READ();
            }
        if (width > out->limit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (character == '.') {
            precision = 0;
            FORMAT_READ();
            if (character == '*') {
                FORMAT_NEXT(32u);
                precision = (int32_t)value;
                if (precision < 0) precision = -1;
                FORMAT_READ();
            } else
                while (character >= '0' && character <= '9') {
                    if ((unsigned)precision > out->limit / 10u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    precision = precision * 10 + (int)(character - '0');
                    if ((unsigned)precision > out->limit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    FORMAT_READ();
                }
            if (precision >= 0 && (unsigned)precision > out->limit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (character == 'h') {
            length = 'h';
            bits = 16u;
            FORMAT_READ();
            if (character == 'h') {
                bits = 8u;
                FORMAT_READ();
            }
        } else if (character == 'l') {
            length = 'l';
            FORMAT_READ();
            if (character == 'l') {
                length = 'q';
                bits = 64u;
                FORMAT_READ();
            }
        } else if (character == 'z' || character == 't' || character == 'j') {
            length = (char)character;
            bits = character == 'j' ? 64u : word * 8u;
            FORMAT_READ();
        } else if (character == 'w' || character == 'L') {
            length = (char)character;
            FORMAT_READ();
        } else if (character == 'I') {
            length = 'I';
            bits = word * 8u;
            FORMAT_READ();
            if (character == '3' || character == '6') {
                unsigned first = (unsigned)character;
                FORMAT_READ();
                if (first == '3' && character == '2') bits = 32u;
                else if (first == '6' && character == '4') bits = 64u;
                else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                FORMAT_READ();
            }
        }
        if (character == 0u || character > 0x7fu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type = (char)character;
        if (type == 's' || type == 'S' || type == 'c' || type == 'C') {
            int source_wide = (type == 's' || type == 'c') ? format_wide : !format_wide;
            if (length == 'h') source_wide = 0;
            else if (length == 'l' || length == 'w') source_wide = 1;
            else if (length != 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            FORMAT_NEXT(type == 's' || type == 'S' ? word * 8u : 32u);
            if (type == 's' || type == 'S') {
                status = win_format_string(process, out, value, source_wide, precision, width, left);
                if (status != XXEMUL_STATUS_OK) return status;
            } else {
                if (!left && width > 1u) {
                    status = win_format_repeat(out, ' ', width - 1u);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                FORMAT_APPEND(win_format_character(source_wide ? (uint16_t)value : (uint8_t)value, source_wide, out->wide));
                if (left && width > 1u) {
                    status = win_format_repeat(out, ' ', width - 1u);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
            }
        } else if (strchr("diuoxXpaAeEfFgG", type) != NULL) {
            char *piece;
            int count, written;
            int floating = strchr("aAeEfFgG", type) != NULL;
            double real = 0.0;
            size_t index;
            if (length == 'w') return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            is_signed = type == 'd' || type == 'i';
            if (floating) {
                if (length != 0 && length != 'l' && length != 'L') return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                bits = 64u;
            } else if (length == 'L') return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (type == 'p') {
                bits = word * 8u;
                type = 'X';
                precision = (int)word * 2;
                alternate = 0;
            }
            FORMAT_NEXT(bits > 32u ? 64u : 32u);
            if (floating) memcpy(&real, &value, sizeof(real));
            if (bits == 8u) value = is_signed ? (uint64_t)(int64_t)(int8_t)value : (uint8_t)value;
            else if (bits == 16u) value = is_signed ? (uint64_t)(int64_t)(int16_t)value : (uint16_t)value;
            else if (bits == 32u) value = is_signed ? (uint64_t)(int64_t)(int32_t)value : (uint32_t)value;
            /* Normalise the host specifier and argument type; never forward
             * a guest %l or x64 %d to a mismatched host vararg. */
            if (!alternate) {
                char *hash = strchr(flags, '#');
                if (hash != NULL) memmove(hash, hash + 1, strlen(hash));
            }
            if (precision >= 0) written = snprintf(spec, sizeof(spec), "%%%s%u.%d%s%c", flags, width, precision, floating ? "" : "ll", type);
            else written = snprintf(spec, sizeof(spec), "%%%s%u%s%c", flags, width, floating ? "" : "ll", type);
            if (written < 0 || (size_t)written >= sizeof(spec)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            count = floating    ? snprintf(NULL, 0u, spec, real)
                    : is_signed ? snprintf(NULL, 0u, spec, (long long)(int64_t)value)
                                : snprintf(NULL, 0u, spec, (unsigned long long)value);
            if (count < 0 || (!out->truncate && (size_t)count > out->limit - out->length) || (out->truncate && (size_t)count > out->limit * 2u + 64u))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            piece = (char *)malloc((size_t)count + 1u);
            if (piece == NULL) return XXEMUL_STATUS_OUT_OF_MEMORY;
            if (floating) snprintf(piece, (size_t)count + 1u, spec, real);
            else if (is_signed) snprintf(piece, (size_t)count + 1u, spec, (long long)(int64_t)value);
            else snprintf(piece, (size_t)count + 1u, spec, (unsigned long long)value);
            count = (int)win_format_fit(out, (size_t)count);
            status = win_format_reserve(out, (size_t)count);
            if (status == XXEMUL_STATUS_OK)
                for (index = 0u; index < (size_t)count; ++index) {
                    if (out->wide) win_put16(out->bytes + out->length * 2u, (uint16_t)(uint8_t)piece[index]);
                    else out->bytes[out->length] = (uint8_t)piece[index];
                    ++out->length;
                }
            free(piece);
            if (status != XXEMUL_STATUS_OK) return status;
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        FORMAT_READ();
    }
    return XXEMUL_STATUS_OK;
#undef FORMAT_READ
#undef FORMAT_NEXT
#undef FORMAT_APPEND
}

static xxemul_status win_format_result(xxemul_windows *process, uint64_t destination, uint64_t format, int wide, win_format_args *args, size_t limit, int truncate,
                                       uint64_t *result)
{
    win_format_buffer out = {NULL, 0u, 0u, limit, wide, truncate};
    xxemul_status status = win_format_guest(process, format, wide, args, &out);
    size_t count = out.length;
    out.truncate = 0; /* the terminator always fits: truncation keeps limit-1 units */
    if (status == XXEMUL_STATUS_OK) status = win_format_append(&out, 0u);
    if (status == XXEMUL_STATUS_OK && !win_write(process, destination, out.bytes, out.length * (wide ? 2u : 1u))) status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (status == XXEMUL_STATUS_OK) *result = count;
    free(out.bytes);
    return status;
}

static xxemul_status win_stdio_format(xxemul_windows *process, uint64_t stream, uint64_t format, win_format_args *args, uint64_t *result)
{
    win_format_buffer out = {NULL, 0u, 0u, WIN_MAX_IO, 0};
    uint64_t stride = win_word_size(process->emulator) == 8u ? 48u : 32u;
    uint64_t offset = stream >= process->iob_address ? stream - process->iob_address : UINT64_MAX;
    xxemul_status status = win_format_guest(process, format, 0, args, &out);
    if (status == XXEMUL_STATUS_OK) {
        if (offset == stride || offset == stride * 2u) {
            int channel = offset == stride ? 1 : 2;
            if (!xxemul_emit_output(process->emulator, channel, out.bytes, out.length)) {
                if (process->emulator->output_callback != NULL) {
                    size_t index;
                    for (index = 0u; index < out.length; ++index) process->emulator->output_callback(process->emulator->output_context, out.bytes[index]);
                } else if (fwrite(out.bytes, 1u, out.length, channel == 1 ? stdout : stderr) != out.length) {
                    *result = UINT32_MAX;
                    status = win_crt_errno(process, 5u);
                }
            }
        } else if (offset < WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            xx_io_device *opened = win_handle_io(process, win_crt_handle(process, offset / stride));
            if (opened == NULL || xx_io_write(opened, out.bytes, out.length) != (int64_t)out.length) {
                *result = UINT32_MAX;
                status = win_crt_errno(process, 9u);
            }
        } else {
            *result = UINT32_MAX;
            status = win_crt_errno(process, 9u);
        }
        if (status == XXEMUL_STATUS_OK && *result != UINT32_MAX) *result = out.length;
    }
    free(out.bytes);
    return status;
}

static xxemul_status win_stdio_vfprintf(xxemul_windows *process, uint64_t stream, uint64_t format, uint64_t valist, uint64_t *result)
{
    win_format_args args = {valist, 0u, 0};
    return win_stdio_format(process, stream, format, &args, result);
}

static uint64_t win_crt_fopen(xxemul_windows *process, const char *filename, const char *mode)
{
    uint32_t access = 0x80000000u;
    uint32_t disposition = 3u;
    uint64_t handle;
    size_t fd;
    uint8_t word_size = (uint8_t)(win_word_size(process->emulator));
    uint64_t stride = word_size == 8u ? 48u : 32u;

    if (filename == NULL || mode == NULL) return 0;
    if (strchr(mode, 'w') != NULL) {
        access = 0x40000000u;
        disposition = 2u;
    } else if (strchr(mode, 'a') != NULL) {
        access = 0x40000000u;
        disposition = 4u;
    }
    if (strchr(mode, '+') != NULL) {
        access |= 0xc0000000u;
    }
    handle = win_file_open(process, filename, access, disposition);
    if (handle == WIN_INVALID_HANDLE) return 0;
    for (fd = 3u; fd < WIN_MAX_CRT_FDS; ++fd) {
        if (process->crt_fd_handles[fd] == 0u) break;
    }
    if (fd == WIN_MAX_CRT_FDS) {
        win_close_handle(process, handle);
        return 0;
    }
    process->crt_fd_handles[fd] = handle;
    process->crt_fd_eof[fd] = 0;
    if (strchr(mode, 'a') != NULL) {
        xx_io_device *opened = win_handle_io(process, handle);
        if (opened != NULL) xx_io_seek64(opened, 0, SEEK_END);
    }
    return process->iob_address + (uint64_t)fd * stride;
}

static xxemul_status win_crt_fputc(xxemul_windows *process, uint8_t ch, uint64_t stream, uint64_t *result)
{
    uint8_t word_size = (uint8_t)(win_word_size(process->emulator));
    uint64_t stride = word_size == 8u ? 48u : 32u;
    if (stream == process->iob_address || stream == process->iob_address + stride || stream == process->iob_address + 2u * stride) {
        FILE *target_file = (stream == process->iob_address + 2u * stride) ? stderr : stdout;
        if (process->emulator->output_callback != NULL) {
            process->emulator->output_callback(process->emulator->output_context, ch);
        } else {
            fputc(ch, target_file);
            fflush(target_file);
        }
        *result = ch;
        return XXEMUL_STATUS_OK;
    }
    uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
    if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
        size_t fd = (size_t)(offset / stride);
        uint64_t handle = win_crt_handle(process, fd);
        xx_io_device *opened = win_handle_io(process, handle);
        if (opened != NULL) {
            if (xx_io_write(opened, &ch, 1) == 1) {
                *result = ch;
                return XXEMUL_STATUS_OK;
            }
        }
    }
    *result = UINT32_MAX;
    return win_crt_errno(process, 9u);
}

/* A heap handle is either the process heap or a live modeled heap.  Alias
 * handles identify the same owner; allocation validation uses exact starts. */
static uint64_t win_heap_owner(xxemul_windows *process, uint64_t handle)
{
    win_handle *entry;
    size_t index;
    if (handle == 0x400u || handle == process->runtime_base + WIN_THREAD_TEB_OFFSET) return 0x400u;
    for (index = 0; index < WIN_MAX_HANDLES; ++index)
        if (process->handles[index].in_use && process->handles[index].kind == WIN_HANDLE_HEAP && process->handles[index].heap_address == handle) return 0x100u + index;
    entry = win_handle_at(process, handle);
    if (entry == NULL || entry->kind != WIN_HANDLE_HEAP) return 0u;
    return 0x100u + (uint64_t)(entry - process->handles);
}

#define WIN_PROFILE_MAX (1024u * 1024u)

static char *win_profile_trim(char *text)
{
    size_t length;
    while (*text == ' ' || *text == '\t' || *text == '\r') ++text;
    length = strlen(text);
    while (length && (text[length - 1u] == ' ' || text[length - 1u] == '\t' || text[length - 1u] == '\r')) text[--length] = '\0';
    return text;
}

static xxemul_status win_profile_utf8(const uint8_t *input, size_t count, int wide, char **text)
{
    size_t capacity = count > WIN_PROFILE_MAX / 3u ? WIN_PROFILE_MAX : count * 3u;
    char *output = (char *)malloc(capacity + 1u);
    size_t used = 0u;
    if (!output) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (size_t i = 0u; i < count; ++i) {
        uint32_t scalar = wide ? win_le16(input + 2u * i) : input[i];
        uint8_t bytes[4];
        size_t length;
        if (!scalar) break;
        if (wide) {
            if (scalar >= 0xd800u && scalar <= 0xdbffu && i + 1u < count) {
                uint32_t low = win_le16(input + 2u * (i + 1u));
                if (low >= 0xdc00u && low <= 0xdfffu) {
                    scalar = 0x10000u + ((scalar - 0xd800u) << 10u) + low - 0xdc00u;
                    ++i;
                }
            }
            if (scalar >= 0xd800u && scalar <= 0xdfffu) scalar = 0xfffdu;
        } else if (scalar >= 0x80u && scalar < 0xa0u) scalar = win_cp1252_upper[scalar - 0x80u];
        length = win_encode_utf8(scalar, bytes);
        if (length > capacity - used) {
            free(output);
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        memcpy(output + used, bytes, length);
        used += length;
    }
    output[used] = '\0';
    *text = output;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_profile_read_name(xxemul_windows *process, uint64_t address, int wide, char **text)
{
    size_t count;
    if (!wide) return win_crt_read_string(process, address, text, &count);
    uint8_t *units = NULL;
    xxemul_status status = win_conversion_input(process, address, -1, 2u, &units, &count);
    if (units) {
        status = win_profile_utf8(units, count, 1, text);
        free(units);
    }
    return status;
}

static int win_profile_equal(const char *left, const char *right, int wide)
{
    if (!wide) return win_equal(left, right);
    size_t left_count = strlen(left), right_count = strlen(right);
    while (left_count && right_count) {
        uint32_t a, b;
        size_t a_bytes, b_bytes;
        if (!win_utf8_scalar((const uint8_t *)left, left_count, &a, &a_bytes) ||
            !win_utf8_scalar((const uint8_t *)right, right_count, &b, &b_bytes)) return 0;
        if (a <= UINT16_MAX) a = win_reg_fold((uint16_t)a);
        if (b <= UINT16_MAX) b = win_reg_fold((uint16_t)b);
        if (a != b) return 0;
        left += a_bytes;
        right += b_bytes;
        left_count -= a_bytes;
        right_count -= b_bytes;
    }
    return left_count == right_count;
}

enum win_profile_encoding { WIN_PROFILE_ANSI, WIN_PROFILE_UTF8, WIN_PROFILE_UTF16 };

static xxemul_status win_profile_load_path(xxemul_windows *process, const char *guest, int wide, char **contents, enum win_profile_encoding *encoding)
{
    char host[2048];
    FILE *file;
    long size;
    *contents = NULL;
    if (encoding) *encoding = WIN_PROFILE_ANSI;
    if (!guest) return XXEMUL_STATUS_OK;
    if (!win_guest_path(process, guest, host, sizeof(host))) {
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
#if !defined(_WIN32)
    {
        char *resolved = realpath(host, NULL), *root = realpath(process->working_directory, NULL);
        size_t root_length = root ? strlen(root) : 0u;
        int inside = resolved && root && strncmp(resolved, root, root_length) == 0 && (resolved[root_length] == '/' || resolved[root_length] == '\0');
        free(root);
        if (!inside || !win_copy(host, sizeof(host), resolved)) {
            free(resolved);
            process->last_error = 2u;
            return XXEMUL_STATUS_OK;
        }
        free(resolved);
    }
#endif
    file = fopen(host, "rb");
    if (file == NULL) {
        process->last_error = 2u;
        return XXEMUL_STATUS_OK;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    if ((unsigned long)size > WIN_PROFILE_MAX) {
        fclose(file);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    *contents = (char *)malloc((size_t)size + 1u);
    if (*contents == NULL) {
        fclose(file);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    if (fread(*contents, 1u, (size_t)size, file) != (size_t)size) {
        free(*contents);
        *contents = NULL;
        fclose(file);
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    fclose(file);
    (*contents)[size] = '\0';
    const uint8_t *bytes = (const uint8_t *)*contents;
    uint16_t bom = size >= 2 ? win_le16(bytes) : 0u;
    int utf8 = size >= 3 && bytes[0] == 0xefu && bytes[1] == 0xbbu && bytes[2] == 0xbfu;
    if (encoding && utf8) *encoding = WIN_PROFILE_UTF8;
    if (!wide && bom != 0xfeffu && bom != 0xfffeu) return XXEMUL_STATUS_OK;
    if (wide && utf8) return XXEMUL_STATUS_OK;
    xxemul_status status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    char *decoded = NULL;
    if (wide && bom == 0xfeffu && (size % 2) == 0) {
        if (encoding) *encoding = WIN_PROFILE_UTF16;
        status = win_profile_utf8(bytes + 2u, ((size_t)size - 2u) / 2u, 1, &decoded);
    } else if (wide && bom != 0xfeffu && bom != 0xfffeu)
        status = win_profile_utf8(bytes, (size_t)size, 0, &decoded);
    free(*contents);
    *contents = decoded;
    return status;
}

static xxemul_status win_profile_load(xxemul_windows *process, uint64_t filename, int wide, char **contents, enum win_profile_encoding *encoding)
{
    char guest[1024];
    if (filename && !win_guest_string(process, filename, guest, sizeof(guest), wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_profile_load_path(process, filename ? guest : NULL, wide, contents, encoding);
}

/* The returned bytes include NUL-separated names for enumeration.  The final
 * extra NUL is supplied by the output writer.  A single-value result has no
 * NUL in its byte count.  Input storage is private to the current call. */
static xxemul_status win_profile_select(char *contents, const char *section, const char *key, int pairs, int wide, char **value, size_t *length, int *found)
{
    char *line = contents, *out;
    size_t used = 0u;
    int active = 0, enumeration = section == NULL || key == NULL;
    *found = 0;
    *length = 0u;
    out = (char *)calloc(WIN_PROFILE_MAX + 2u, 1u);
    if (out == NULL) return XXEMUL_STATUS_OUT_OF_MEMORY;
    *value = out;
    if (line && (uint8_t)line[0] == 0xefu && (uint8_t)line[1] == 0xbbu && (uint8_t)line[2] == 0xbfu) line += 3;
    while (line && *line) {
        char *next = strchr(line, '\n'), *text;
        if (next) *next++ = '\0';
        text = win_profile_trim(line);
        if (*text == '[') {
            char *end = strchr(text + 1, ']');
            if (end) {
                size_t size;
                *end = '\0';
                text = win_profile_trim(text + 1);
                active = section && win_profile_equal(section, text, wide);
                if (section == NULL && *text) {
                    size = strlen(text) + 1u;
                    if (size > WIN_PROFILE_MAX - used) {
                        free(out);
                        *value = NULL;
                        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    }
                    memcpy(out + used, text, size);
                    used += size;
                    *found = 1;
                }
            } else active = 0;
        } else if (active && *text != ';' && *text != '#' && *text != '\0') {
            char *equals = strchr(text, '=');
            if (equals) {
                char *name, *selected;
                size_t size;
                *equals = '\0';
                name = win_profile_trim(text);
                if (key == NULL && *name) {
                    size_t name_length = strlen(name);
                    selected = pairs ? win_profile_trim(equals + 1) : NULL;
                    size = name_length + 1u + (pairs ? 1u + strlen(selected) : 0u);
                    if (size > WIN_PROFILE_MAX - used) {
                        free(out);
                        *value = NULL;
                        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    }
                    memcpy(out + used, name, name_length);
                    if (pairs) {
                        out[used + name_length] = '=';
                        memcpy(out + used + name_length + 1u, selected, size - name_length - 1u);
                    }
                    used += size;
                    *found = 1;
                } else if (key && win_profile_equal(key, name, wide)) {
                    selected = win_profile_trim(equals + 1);
                    size = strlen(selected);
                    if (size >= 2u && ((*selected == '"' && selected[size - 1u] == '"') || (*selected == '\'' && selected[size - 1u] == '\''))) {
                        ++selected;
                        size -= 2u;
                    }
                    memcpy(out, selected, size);
                    used = size;
                    *found = 1;
                    break;
                }
            }
        }
        line = next;
    }
    *length = used;
    if (!enumeration) out[used] = '\0';
    return XXEMUL_STATUS_OK;
}

static uint32_t win_profile_number(const char *text, uint32_t fallback)
{
    uint32_t value = 0u, radix = 10u;
    int negative;
    if (!text || !*text) return fallback;
    size_t left = 255u;
    while (left && *text && (uint8_t)*text <= ' ') {
        ++text;
        --left;
    }
    if (!left) return 0u;
    negative = *text == '-';
    if (negative || *text == '+') {
        ++text;
        --left;
    }
    if (left > 1u && text[0] == '0') {
        if (text[1] == 'b') radix = 2u;
        else if (text[1] == 'o') radix = 8u;
        else if (text[1] == 'x') radix = 16u;
        if (radix != 10u) {
            text += 2;
            left -= 2u;
        }
    }
    while (left && *text) {
        uint32_t ch = (uint32_t)tolower((uint8_t)*text++);
        uint32_t digit = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10u : 16u;
        if (digit >= radix) break;
        value = value * radix + digit;
        --left;
    }
    return negative ? 0u - value : value;
}

static size_t win_profile_utf16(const uint8_t *source, size_t length, uint8_t *output)
{
    size_t units = 0u;
    for (size_t offset = 0u; offset < length;) {
        uint32_t scalar;
        size_t bytes;
        if (!win_utf8_scalar(source + offset, length - offset, &scalar, &bytes)) {
            scalar = 0xfffdu;
            bytes = 1u;
        }
        if (scalar > UINT16_MAX) {
            scalar -= 0x10000u;
            win_put16(output + 2u * units++, (uint16_t)(0xd800u + (scalar >> 10u)));
            scalar = 0xdc00u + (scalar & 0x3ffu);
        }
        win_put16(output + 2u * units++, (uint16_t)scalar);
        offset += bytes;
    }
    return units;
}

static xxemul_status win_profile_output(xxemul_windows *process, uint64_t address, size_t capacity,
                                       const char *value, size_t length, int enumeration, int wide, uint64_t *result)
{
    size_t width = wide ? 2u : 1u;
    size_t copied = length, written;
    uint8_t *converted = NULL;
    const uint8_t *source = (const uint8_t *)value;
    if (wide && length) {
        converted = (uint8_t *)malloc(length * 2u);
        if (!converted) return XXEMUL_STATUS_OUT_OF_MEMORY;
        copied = win_profile_utf16(source, length, converted);
        source = converted;
    }
    if (!enumeration) {
        if (copied >= capacity) copied = capacity - 1u;
        written = copied + 1u;
    } else if (capacity < 2u) {
        copied = 0u;
        written = capacity;
    } else if (copied + 1u > capacity) {
        copied = capacity - 2u;
        written = capacity;
    } else written = copied ? copied + 1u : 2u;

    uint8_t *output = (uint8_t *)calloc(written, width);
    if (!output) {
        free(converted);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    if (copied) memcpy(output, source, copied * width);
    xxemul_status status = win_write(process, address, output, written * width) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    if (status == XXEMUL_STATUS_OK) *result = copied;
    free(converted);
    free(output);
    return status;
}

static xxemul_status win_private_profile(xxemul_windows *process, const uint64_t *arg, int integer, int pairs, int wide,
                                       const char *fixed_file, uint64_t *result)
{
    char *section = NULL, *key = NULL, *contents = NULL, *value = NULL, *fallback = NULL;
    size_t length = 0u, fallback_length = 0u;
    int found = 0, enumeration = !integer && (arg[0] == 0u || arg[1] == 0u);
    xxemul_status status = XXEMUL_STATUS_OK;
    if (integer && (arg[0] == 0u || arg[1] == 0u)) {
        *result = (uint32_t)arg[2];
        return XXEMUL_STATUS_OK;
    }
    if (!integer && arg[4] == 0u) return XXEMUL_STATUS_OK;
    if (!integer && arg[4] > WIN_PROFILE_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (arg[0]) {
        status = win_profile_read_name(process, arg[0], wide, &section);
        if (status != XXEMUL_STATUS_OK || !section) goto done;
    }
    if (arg[1]) {
        status = win_profile_read_name(process, arg[1], wide, &key);
        if (status != XXEMUL_STATUS_OK || !key) goto done;
    }
    if (fixed_file) status = win_profile_load_path(process, fixed_file, wide, &contents, NULL);
    else status = win_profile_load(process, arg[integer ? 3u : 5u], wide, &contents, NULL);
    if (status != XXEMUL_STATUS_OK) goto done;
    status = win_profile_select(contents, section, key, pairs, wide, &value, &length, &found);
    if (status != XXEMUL_STATUS_OK) goto done;
    if (integer) {
        *result = win_profile_number(found ? value : NULL, (uint32_t)arg[2]);
    } else {
        if (!enumeration && !found && arg[2]) {
            status = win_profile_read_name(process, arg[2], wide, &fallback);
            if (status != XXEMUL_STATUS_OK || !fallback) goto done;
            fallback_length = strlen(fallback);
            if (fallback_length > WIN_PROFILE_MAX) {
                status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                goto done;
            }
            while (fallback_length && fallback[fallback_length - 1u] == ' ') fallback[--fallback_length] = '\0';
        }
        int use_fallback = !enumeration && !found;
        status = win_profile_output(process, arg[3], (size_t)arg[4], use_fallback ? fallback : value,
                                    use_fallback ? fallback_length : length, enumeration, wide, result);
    }
done:
    free(section);
    free(key);
    free(contents);
    free(value);
    free(fallback);
    return status;
}

#include "xxemul_windows_profile_write.inc"

#define WIN_FIND_MAX 4096u

static void win_find_destroy(win_find_state *state)
{
    if (state) {
        free(state->records);
        free(state);
    }
}

static int win_find_match(const char *pattern, const char *name)
{
    const char *star = NULL, *retry = NULL;
    if (!strcmp(pattern, "*.*")) pattern = "*";
    while (*name) {
        if (*pattern == '?' || tolower((unsigned char)*pattern) == tolower((unsigned char)*name)) {
            ++pattern;
            ++name;
        } else if (*pattern == '*') {
            star = pattern++;
            retry = name;
        } else if (star) {
            pattern = star + 1;
            name = ++retry;
        } else return 0;
    }
    while (*pattern == '*') ++pattern;
    return !*pattern || !strcmp(pattern, ".*");
}

static int win_find_order(const void *left, const void *right)
{
    const uint8_t *a = (const uint8_t *)left + 44u, *b = (const uint8_t *)right + 44u;
    while (*a && tolower(*a) == tolower(*b)) {
        ++a;
        ++b;
    }
    return tolower(*a) - tolower(*b);
}

static uint64_t win_find_time(time_t time)
{
    int64_t seconds = (int64_t)time;
    if (seconds < -INT64_C(11644473600)) return 0u;
    if (seconds > (int64_t)(UINT64_MAX / UINT64_C(10000000)) - INT64_C(11644473600)) return UINT64_MAX;
    return (uint64_t)(seconds + INT64_C(11644473600)) * UINT64_C(10000000);
}

static int win_find_add(xxemul_windows *process, win_find_state *state, const uint8_t *record)
{
    if (state->count >= WIN_FIND_MAX) {
        process->last_error = 8u;
        return 0;
    }
    if (state->count == state->capacity) {
        size_t capacity = state->capacity ? state->capacity * 2u : 16u;
        uint8_t *records = (uint8_t *)realloc(state->records, capacity * 320u);
        if (!records) {
            process->last_error = 8u;
            return 0;
        }
        state->records = records;
        state->capacity = capacity;
    }
    memcpy(state->records + state->count++ * 320u, record, 320u);
    return 1;
}

static int win_find_collect(xxemul_windows *process, const char *host, const char *pattern, win_find_state *state)
{
#if defined(_WIN32)
    WIN32_FIND_DATAA found;
    HANDLE search;
    char path[2048];
    if (strlen(host) + 3u > sizeof(path)) {
        process->last_error = 206u;
        return 0;
    }
    memcpy(path, host, strlen(host));
    memcpy(path + strlen(host), "/*", 3u);
    search = FindFirstFileA(path, &found);
    if (search == INVALID_HANDLE_VALUE) {
        process->last_error = GetLastError();
        return 0;
    }
    do {
        uint8_t record[320] = {0};
        size_t length = strlen(found.cFileName);
        if (!strcmp(found.cFileName, ".") || !strcmp(found.cFileName, "..") || !win_find_match(pattern, found.cFileName) ||
            (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || length >= 260u)
            continue;
        win_put32(record, found.dwFileAttributes);
        win_put64(record + 4u, (uint64_t)found.ftCreationTime.dwLowDateTime | (uint64_t)found.ftCreationTime.dwHighDateTime << 32u);
        win_put64(record + 12u, (uint64_t)found.ftLastAccessTime.dwLowDateTime | (uint64_t)found.ftLastAccessTime.dwHighDateTime << 32u);
        win_put64(record + 20u, (uint64_t)found.ftLastWriteTime.dwLowDateTime | (uint64_t)found.ftLastWriteTime.dwHighDateTime << 32u);
        win_put32(record + 28u, found.nFileSizeHigh);
        win_put32(record + 32u, found.nFileSizeLow);
        memcpy(record + 44u, found.cFileName, length + 1u);
        memcpy(record + 304u, found.cAlternateFileName, sizeof(found.cAlternateFileName));
        if (!win_find_add(process, state, record)) {
            FindClose(search);
            return 0;
        }
    } while (FindNextFileA(search, &found));
    FindClose(search);
#else
    DIR *directory = opendir(host);
    struct dirent *entry;
    if (!directory) {
        process->last_error = errno == ENOENT || errno == ENOTDIR ? 3u : 5u;
        return 0;
    }
    while ((entry = readdir(directory)) != NULL) {
        uint8_t record[320] = {0};
        struct stat attributes;
        char path[2048];
        size_t length = strlen(entry->d_name), host_length = strlen(host);
        uint32_t flags;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..") || !win_find_match(pattern, entry->d_name) || length >= 260u) continue;
        if (host_length + length + 2u > sizeof(path)) {
            closedir(directory);
            process->last_error = 206u;
            return 0;
        }
        memcpy(path, host, host_length);
        path[host_length] = '/';
        memcpy(path + host_length + 1u, entry->d_name, length + 1u);
        if (lstat(path, &attributes) != 0 || S_ISLNK(attributes.st_mode)) continue;
        flags = S_ISDIR(attributes.st_mode) ? 0x10u : 0x20u;
        if (!(attributes.st_mode & 0222)) flags |= 1u;
        if (entry->d_name[0] == '.') flags |= 2u;
        win_put32(record, flags);
        win_put64(record + 4u, win_find_time(attributes.st_ctime));
        win_put64(record + 12u, win_find_time(attributes.st_atime));
        win_put64(record + 20u, win_find_time(attributes.st_mtime));
        win_put32(record + 28u, (uint32_t)((uint64_t)attributes.st_size >> 32u));
        win_put32(record + 32u, (uint32_t)attributes.st_size);
        memcpy(record + 44u, entry->d_name, length + 1u);
        if (!win_find_add(process, state, record)) {
            closedir(directory);
            return 0;
        }
    }
    closedir(directory);
#endif
    if (!state->count) {
        process->last_error = 2u;
        return 0;
    }
    qsort(state->records, state->count, 320u, win_find_order);
    return 1;
}

static xxemul_status win_find_write(xxemul_windows *process, const uint8_t *record, uint64_t address, int wide)
{
    uint8_t buffer[592] = {0};
    size_t i;
    if (!wide) return win_write(process, address, record, 320u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    memcpy(buffer, record, 44u);
    for (i = 0u; i < 260u && record[44u + i]; ++i) {
        uint16_t ch = record[44u + i];
        if (ch >= 0x80u && ch < 0xa0u) ch = win_cp1252_upper[ch - 0x80u];
        win_put16(buffer + 44u + i * 2u, ch);
    }
    for (i = 0u; i < 14u && record[304u + i]; ++i) win_put16(buffer + 564u + i * 2u, record[304u + i]);
    return win_write(process, address, buffer, sizeof(buffer)) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_find_first(xxemul_windows *process, const uint64_t *arg, int wide, int extended, uint64_t *result)
{
    char guest[1024], host[2048], directory[1024], *separator, *pattern;
    win_find_state *state;
    size_t slot, length;
    xxemul_status status;
    *result = WIN_INVALID_HANDLE;
    if (extended && (arg[1] > 1u || arg[3] != 0u || arg[4] != 0u)) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_string(process, arg[0], guest, sizeof(guest), wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (length = 0u; guest[length]; ++length)
        if (guest[length] == '\\') guest[length] = '/';
    separator = strrchr(guest, '/');
    if (separator) {
        pattern = separator + 1;
        if (separator == guest) strcpy(directory, "/");
        else {
            size_t count = (size_t)(separator - guest);
            memcpy(directory, guest, count);
            directory[count] = 0;
            if (count == 2u && directory[1] == ':') strcat(directory, "/");
        }
    } else if (length >= 2u && guest[1] == ':') {
        memcpy(directory, guest, 2u);
        directory[2] = 0;
        pattern = guest + 2u;
    } else {
        strcpy(directory, ".");
        pattern = guest;
    }
    if (!*pattern || strchr(directory, '*') || strchr(directory, '?') || !win_guest_path(process, directory, host, sizeof(host))) {
        process->last_error = 3u;
        return XXEMUL_STATUS_OK;
    }
    for (slot = 0u; slot < WIN_MAX_HANDLES; ++slot)
        if (!process->handles[slot].in_use) break;
    if (slot == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return XXEMUL_STATUS_OK;
    }
    state = (win_find_state *)calloc(1u, sizeof(*state));
    if (!state) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_find_collect(process, host, pattern, state)) {
        win_find_destroy(state);
        return XXEMUL_STATUS_OK;
    }
    status = win_find_write(process, state->records, arg[extended ? 2u : 1u], wide);
    if (status != XXEMUL_STATUS_OK) {
        win_find_destroy(state);
        return status;
    }
    state->index = 1u;
    memset(&process->handles[slot], 0, sizeof(process->handles[slot]));
    process->handles[slot].kind = WIN_HANDLE_FIND;
    process->handles[slot].in_use = 1u;
    process->handles[slot].references = 1u;
    process->handles[slot].root_slot = (uint16_t)slot;
    process->handles[slot].find = state;
    *result = 0x100u + slot;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_find_next(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    win_handle *handle = win_handle_at(process, arg[0]);
    win_find_state *state;
    xxemul_status status;
    if (!handle || handle->kind != WIN_HANDLE_FIND || !handle->find) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    state = handle->find;
    if (state->index == state->count) {
        process->last_error = 18u;
        return XXEMUL_STATUS_OK;
    }
    status = win_find_write(process, state->records + state->index * 320u, arg[1], wide);
    if (status == XXEMUL_STATUS_OK) {
        ++state->index;
        *result = 1u;
    }
    return status;
}

static xxemul_status win_legacy_open(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    char filename[1024];
    uint32_t mode = (uint32_t)arg[1] & 3u;
    uint64_t handle;
    *result = UINT32_MAX;
    if (mode == 3u || ((uint32_t)arg[1] & ~0x73u)) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_string(process, arg[0], filename, sizeof(filename), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    handle = win_file_open(process, filename, mode == 0u ? 0x80000000u : mode == 1u ? 0x40000000u : 0xc0000000u, 3u);
    if (handle != WIN_INVALID_HANDLE) *result = handle;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_open_file_legacy(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    enum { PATH_SIZE = 128, OFS_PATH = 8, OFS_SIZE = OFS_PATH + PATH_SIZE,
           WIN_OF_PARSE = 0x0100, WIN_OF_DELETE = 0x0200, WIN_OF_CANCEL = 0x0800, WIN_OF_CREATE = 0x1000,
           WIN_OF_EXIST = 0x4000, WIN_OF_REOPEN = 0x8000 };
    uint8_t ofs[OFS_SIZE] = {OFS_SIZE};
    char name[PATH_SIZE];
    uint16_t input[PATH_SIZE], full[sizeof(process->guest_directory) + PATH_SIZE];
    uint32_t style = (uint32_t)arg[2], mode = style & 3u;
    uint32_t operation = style & (WIN_OF_PARSE | WIN_OF_DELETE | WIN_OF_CREATE | WIN_OF_EXIST);
    uint32_t error = 0u;
    size_t count = 0u;
    *result = UINT32_MAX;
    if (!arg[1]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_memory_span(process, arg[1], sizeof(ofs))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (style & WIN_OF_REOPEN) {
        if (!win_read(process, arg[1] + OFS_PATH, name, sizeof(name))) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!memchr(name, 0, sizeof(name))) error = 206u;
    } else if (!arg[0]) error = 87u;
    else {
        for (; count < sizeof(name); ++count) {
            uint64_t ch;
            if (arg[0] > UINT64_MAX - count || !win_load(process, arg[0] + count, 1u, &ch))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            name[count] = (char)ch;
            if (!ch) break;
        }
        if (count == sizeof(name)) error = 206u;
    }
    if (!error) {
        count = strlen(name);
        for (size_t i = 0u; i < count; ++i) input[i] = win_reg_ansi((uint8_t)name[i]);
        if (!count || strpbrk(name, "*?")) error = 123u;
        else {
            size_t file_part, length = win_full_path_normalize(process->guest_directory, input, count, full, &file_part);
            if (!length || length >= PATH_SIZE) error = 206u;
            else {
                for (size_t i = 0u; i < length; ++i) ofs[OFS_PATH + i] = win_reg_unansi(full[i]);
                ofs[1] = (full[0] == 'C' || full[0] == 'c') && full[1] == ':';
            }
        }
    }
    if (!error && (style & ~(0x73u | WIN_OF_PARSE | WIN_OF_DELETE | WIN_OF_CANCEL | WIN_OF_CREATE | WIN_OF_EXIST | WIN_OF_REOPEN))) error = 50u;
    if (!error && (mode == 3u || (operation & (operation - 1u)))) error = 87u;
    if (!error) {
        const char *path = (const char *)ofs + OFS_PATH;
        if (operation == WIN_OF_PARSE) *result = 0u;
        else if (operation == WIN_OF_DELETE) {
            char host[2048];
            if (!win_guest_path(process, path, host, sizeof(host)) || win_equal(host, process->program_path)) error = 5u;
            else if (!xx_io_file_exists_a(host)) error = 2u;
            else if (!xx_io_file_remove_a(host)) error = 5u;
            else *result = 1u;
        } else {
            uint32_t access = operation == WIN_OF_CREATE || mode == 2u ? 0xc0000000u : mode == 1u ? 0x40000000u : 0x80000000u;
            uint64_t handle = win_file_open(process, path, access, operation == WIN_OF_CREATE ? 2u : 3u);
            if (handle == WIN_INVALID_HANDLE) error = process->last_error;
            else {
                if (operation == WIN_OF_EXIST) (void)win_close_handle(process, handle);
                *result = handle;
            }
        }
    }
    win_put16(ofs + 2u, (uint16_t)error);
    if (!win_write(process, arg[1], ofs, sizeof(ofs))) {
        if (*result != UINT32_MAX && (operation == 0u || operation == WIN_OF_CREATE)) (void)win_close_handle(process, *result);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    process->last_error = error;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_legacy_read(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    win_handle *handle = win_handle_at(process, arg[0]);
    uint32_t count = (uint32_t)arg[2];
    uint8_t *buffer;
    ssize_t read_count;
    *result = UINT32_MAX;
    if (!handle || handle->kind != WIN_HANDLE_FILE || !handle->io) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (!(handle->file_access & 0x80000000u)) {
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    if (count > WIN_MAX_IO) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (!count) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    buffer = (uint8_t *)malloc(count);
    if (!buffer) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    /* Validate the destination before consuming the file position.  This
     * public read checks the complete contiguous Windows guest range. */
    if (!win_read(process, arg[1], buffer, count)) {
        free(buffer);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    read_count = xx_io_read(handle->io, buffer, count);
    if (read_count < 0) {
        free(buffer);
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_write(process, arg[1], buffer, (size_t)read_count)) {
        free(buffer);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    free(buffer);
    *result = (uint64_t)read_count;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_legacy_create(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    char filename[1024];
    uint64_t handle;
    *result = UINT32_MAX;
    /* Only normal file attributes are currently representable by the portable
     * file model.  Report unsupported attributes instead of ignoring them. */
    if (arg[1] != 0u) {
        process->last_error = 50u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_guest_string(process, arg[0], filename, sizeof(filename), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    handle = win_file_open(process, filename, 0xc0000000u, 2u);
    if (handle != WIN_INVALID_HANDLE) *result = handle;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_legacy_write(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    win_handle *handle = win_handle_at(process, arg[0]);
    uint32_t count = (uint32_t)arg[2];
    uint8_t *buffer;
    ssize_t written;
    *result = UINT32_MAX;
    if (!handle || handle->kind != WIN_HANDLE_FILE || !handle->io) {
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (!(handle->file_access & 0x40000000u) || win_file_host_protected(process, handle)) {
        process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    if (count > WIN_MAX_IO) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (count == 0u) {
        int64_t position = xx_io_tell(handle->io);
        if (position < 0 || xx_io_resize(handle->io, position) != 0) process->last_error = 5u;
        else *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    buffer = (uint8_t *)malloc(count);
    if (!buffer) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, arg[1], buffer, count)) {
        free(buffer);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    written = xx_io_write(handle->io, buffer, count);
    free(buffer);
    if (written < 0) process->last_error = 5u;
    else *result = (uint64_t)written;
    return XXEMUL_STATUS_OK;
}

/* Explicit process locale model: en-US, ACP 1252, OEM 437.  These are guest
 * defaults, independent of the host user's locale and custom settings. */
#define WIN_DEFAULT_LANGID 0x0409u

static xxemul_status win_thread_preferred_ui_languages(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    enum {
        MUI_ID = 0x04u, MUI_NAME = 0x08u, MUI_SYSTEM_FALLBACK = 0x10u,
        MUI_USER_FALLBACK = 0x20u, MUI_THREAD_ONLY = 0x40u,
        MUI_FALLBACK = MUI_SYSTEM_FALLBACK | MUI_USER_FALLBACK
    };
    static const char names[] = "en-US\0en\0";
    static const char ids[] = "0409\0" "0009\0";
    static const char empty[] = "\0";
    uint8_t languages[sizeof(ids) * 2u];
    uint32_t flags = (uint32_t)arg[0];
    uint64_t capacity;
    unsigned thread_only = (flags & MUI_THREAD_ONLY) != 0u;
    const char *list = thread_only ? empty : (flags & MUI_ID) ? ids : names;
    size_t i, required = thread_only ? sizeof(empty) : (flags & MUI_ID) ? sizeof(ids) : sizeof(names);
    int short_buffer;

    if ((flags & ~(uint32_t)(MUI_ID | MUI_NAME | MUI_FALLBACK | MUI_THREAD_ONLY)) ||
        (flags & (MUI_ID | MUI_NAME)) == (MUI_ID | MUI_NAME) ||
        (thread_only && (flags & MUI_FALLBACK)) || !arg[1] || !arg[3]) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_memory_span(process, arg[3], 4u) || !xxemul_windows_memory_access(process, arg[3], 4u, 0u, 0) ||
        !win_load(process, arg[3], 4u, &capacity)) {
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    if (!arg[2] && capacity) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    short_buffer = arg[2] && capacity < required;
    if (!win_memory_span(process, arg[1], 4u) || !xxemul_windows_memory_access(process, arg[1], 4u, 1u, 0) ||
        !xxemul_windows_memory_access(process, arg[3], 4u, 1u, 0) ||
        (arg[2] && !short_buffer && (!win_memory_span(process, arg[2], required * 2u) ||
         !xxemul_windows_memory_access(process, arg[2], required * 2u, 1u, 0)))) {
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_store(process, arg[1], 4u, thread_only ? 0u : 2u) || !win_store(process, arg[3], 4u, required))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (short_buffer) {
        process->last_error = 122u;
        return XXEMUL_STATUS_OK;
    }
    if (arg[2]) {
        for (i = 0u; i < required; ++i) win_put16(languages + i * 2u, (uint8_t)list[i]);
        if (!win_write(process, arg[2], languages, required * 2u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

typedef struct win_locale_value {
    uint16_t type;
    const char *text;
    uint32_t number;
    uint8_t numeric;
} win_locale_value;
static const win_locale_value win_en_us[] = {{0x0001, "0409", 0x409, 1},
                                             {0x0002, "English (United States)", 0, 0},
                                             {0x0003, "ENU", 0, 0},
                                             {0x0004, "English", 0, 0},
                                             {0x0005, "1", 1, 1},
                                             {0x0006, "United States", 0, 0},
                                             {0x0007, "USA", 0, 0},
                                             {0x0008, "United States", 0, 0},
                                             {0x0009, "0409", 0x409, 1},
                                             {0x000a, "1", 1, 1},
                                             {0x000b, "437", 437, 1},
                                             {0x000c, ",", 0, 0},
                                             {0x000d, "1", 1, 1},
                                             {0x000e, ".", 0, 0},
                                             {0x000f, ",", 0, 0},
                                             {0x0010, "3;0", 0, 0},
                                             {0x0011, "2", 2, 1},
                                             {0x0012, "1", 1, 1},
                                             {0x0013, "0123456789", 0, 0},
                                             {0x0014, "$", 0, 0},
                                             {0x0015, "USD", 0, 0},
                                             {0x0016, ".", 0, 0},
                                             {0x0017, ",", 0, 0},
                                             {0x0018, "3;0", 0, 0},
                                             {0x0019, "2", 2, 1},
                                             {0x001a, "2", 2, 1},
                                             {0x001b, "0", 0, 1},
                                             {0x001c, "0", 0, 1},
                                             {0x001d, "/", 0, 0},
                                             {0x001e, ":", 0, 0},
                                             {0x001f, "M/d/yyyy", 0, 0},
                                             {0x0020, "dddd, MMMM d, yyyy", 0, 0},
                                             {0x0021, "0", 0, 1},
                                             {0x0022, "0", 0, 1},
                                             {0x0023, "0", 0, 1},
                                             {0x0024, "1", 1, 1},
                                             {0x0025, "0", 0, 1},
                                             {0x0026, "0", 0, 1},
                                             {0x0027, "0", 0, 1},
                                             {0x0028, "AM", 0, 0},
                                             {0x0029, "PM", 0, 0},
                                             {0x002a, "Monday", 0, 0},
                                             {0x002b, "Tuesday", 0, 0},
                                             {0x002c, "Wednesday", 0, 0},
                                             {0x002d, "Thursday", 0, 0},
                                             {0x002e, "Friday", 0, 0},
                                             {0x002f, "Saturday", 0, 0},
                                             {0x0030, "Sunday", 0, 0},
                                             {0x0031, "Mon", 0, 0},
                                             {0x0032, "Tue", 0, 0},
                                             {0x0033, "Wed", 0, 0},
                                             {0x0034, "Thu", 0, 0},
                                             {0x0035, "Fri", 0, 0},
                                             {0x0036, "Sat", 0, 0},
                                             {0x0037, "Sun", 0, 0},
                                             {0x0038, "January", 0, 0},
                                             {0x0039, "February", 0, 0},
                                             {0x003a, "March", 0, 0},
                                             {0x003b, "April", 0, 0},
                                             {0x003c, "May", 0, 0},
                                             {0x003d, "June", 0, 0},
                                             {0x003e, "July", 0, 0},
                                             {0x003f, "August", 0, 0},
                                             {0x0040, "September", 0, 0},
                                             {0x0041, "October", 0, 0},
                                             {0x0042, "November", 0, 0},
                                             {0x0043, "December", 0, 0},
                                             {0x0044, "Jan", 0, 0},
                                             {0x0045, "Feb", 0, 0},
                                             {0x0046, "Mar", 0, 0},
                                             {0x0047, "Apr", 0, 0},
                                             {0x0048, "May", 0, 0},
                                             {0x0049, "Jun", 0, 0},
                                             {0x004a, "Jul", 0, 0},
                                             {0x004b, "Aug", 0, 0},
                                             {0x004c, "Sep", 0, 0},
                                             {0x004d, "Oct", 0, 0},
                                             {0x004e, "Nov", 0, 0},
                                             {0x004f, "Dec", 0, 0},
                                             {0x0050, "", 0, 0},
                                             {0x0051, "-", 0, 0},
                                             {0x0052, "3", 3, 1},
                                             {0x0053, "0", 0, 1},
                                             {0x0054, "1", 1, 1},
                                             {0x0055, "0", 0, 1},
                                             {0x0056, "1", 1, 1},
                                             {0x0057, "0", 0, 1},
                                             {0x0059, "en", 0, 0},
                                             {0x005a, "US", 0, 0},
                                             {0x005b, "244", 244, 1},
                                             {0x005c, "en-US", 0, 0},
                                             {0x1001, "English", 0, 0},
                                             {0x1002, "United States", 0, 0},
                                             {0x1003, "h:mm:ss tt", 0, 0},
                                             {0x1004, "1252", 1252, 1},
                                             {0x1005, "0", 0, 1},
                                             {0x1006, "MMMM yyyy", 0, 0},
                                             {0x1007, "US Dollar", 0, 0},
                                             {0x1008, "US Dollar", 0, 0},
                                             {0x1009, "1", 1, 1},
                                             {0x100a, "1", 1, 1},
                                             {0x100b, "0", 0, 1},
                                             {0x100c, "6", 6, 1},
                                             {0x100d, "0", 0, 1},
                                             {0x100e, "", 0, 0},
                                             {0x100f, "", 0, 0},
                                             {0x1011, "10000", 10000, 1},
                                             {0x1012, "37", 37, 1},
                                             {0x1013, "Default", 0, 0}};

static xxemul_status win_locale_info(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    uint32_t locale = (uint32_t)arg[0], type = (uint32_t)arg[1];
    int32_t capacity = (int32_t)arg[3];
    uint32_t selector = type & 0xffffu;
    int number = (type & 0x20000000u) != 0u;
    const win_locale_value *value = NULL;
    size_t index, length, required, unit = wide ? 2u : 1u;
    uint8_t output[128];
    if (locale != 0x0409u && locale != 0x0400u && locale != 0x0800u && locale != 0u && locale != 9u) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if ((type & ~UINT32_C(0xe000ffff)) != 0u) {
        process->last_error = 1004u;
        return XXEMUL_STATUS_OK;
    }
    if (capacity < 0 || capacity > (int32_t)(WIN_MAX_IO / unit)) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    for (index = 0u; index < sizeof(win_en_us) / sizeof(win_en_us[0]); ++index)
        if (win_en_us[index].type == selector) {
            value = &win_en_us[index];
            break;
        }
    if (!value || (number && !value->numeric)) {
        process->last_error = 1004u;
        return XXEMUL_STATUS_OK;
    }
    length = strlen(value->text);
    required = number ? 4u / unit : length + 1u;
    if (!capacity) {
        *result = required;
        return XXEMUL_STATUS_OK;
    }
    if (!arg[2] || (size_t)capacity < required) {
        process->last_error = 122u;
        return XXEMUL_STATUS_OK;
    }
    if (number) win_put32(output, value->number);
    else {
        if ((length + 1u) * unit > sizeof(output)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (index = 0u; index <= length; ++index)
            if (wide) win_put16(output + index * 2u, (uint8_t)value->text[index]);
            else output[index] = (uint8_t)value->text[index];
    }
    if (!win_write(process, arg[2], output, required * unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = required;
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_resource.inc"
#include "xxemul_windows_resource_update.inc"
#include "xxemul_windows_file_version.inc"

static win_gui_object *win_gui_at(xxemul_windows *process, uint64_t handle)
{
    uint64_t slot = handle - UINT64_C(0x10000);
    return handle >= UINT64_C(0x10000) && slot < WIN_GUI_OBJECTS && process->gui_objects[slot].active ? &process->gui_objects[slot] : NULL;
}
static void win_gui_release_dc(xxemul_windows *process, win_gui_object *dc)
{
    win_gui_object *bitmap = dc->style == 1u ? win_gui_at(process, dc->resource) : NULL;
    if (bitmap && bitmap->kind == WIN_GUI_BITMAP && !bitmap->id) bitmap->parent = 0u;
    win_gui_free_dc_states(dc);
    memset(dc, 0, sizeof(*dc));
}
static void win_gui_reset_dc_paint(win_gui_object *dc)
{
    dc->user_data = 0u;
    dc->paint_pending = 0u;
    dc->paint_rect = (win_region_rect){0};
}
static uint64_t win_gui_new(xxemul_windows *process, uint8_t kind, uint64_t parent)
{
    size_t i;
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i)
        if (!process->gui_objects[i].active) {
            win_gui_object *object = &process->gui_objects[i];
            if (process->gui_generation == UINT64_MAX) return 0u;
            memset(object, 0, sizeof(*object));
            object->generation = ++process->gui_generation;
            object->active = 1u;
            object->kind = kind;
            object->parent = parent;
            object->maximum = 100;
            object->increment = 10;
            return UINT64_C(0x10000) + i;
        }
    return 0u;
}
static int win_gui_resource(xxemul_windows *process, unsigned type, unsigned name, uint64_t *address, uint32_t *size)
{
    win_resource_key type_key, name_key;
    win_resource_image image;
    uint32_t entry;
    memset(&type_key, 0, sizeof(type_key));
    memset(&name_key, 0, sizeof(name_key));
    type_key.id = (uint16_t)type;
    name_key.id = (uint16_t)name;
    return type <= UINT16_MAX && name <= UINT16_MAX && win_resource_lookup(process, 0u, &type_key, &name_key, 0, 0u, &image, &entry, address, size) && *size &&
           *size <= 0x10000u;
}
typedef struct win_dialog_reader {
    xxemul_windows *process;
    uint64_t at, end;
    xxemul_status status;
} win_dialog_reader;
static int win_dialog_value(win_dialog_reader *reader, unsigned width, uint64_t *value)
{
    uint64_t limit = win_word_size(reader->process->emulator) == 4u ? UINT32_MAX : UINT64_MAX;
    if (reader->at > limit || width - 1u > limit - reader->at) {
        reader->status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 0;
    }
    if (reader->at > reader->end || width > reader->end - reader->at) return 0;
    if (!win_load(reader->process, reader->at, (uint8_t)width, value)) {
        reader->status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0;
    }
    reader->at += width;
    return 1;
}
static int win_dialog_string(win_dialog_reader *reader, uint16_t *text, size_t capacity, uint16_t *ordinal, int allow_long)
{
    uint64_t value;
    size_t used = 0u;
    if (ordinal) *ordinal = 0u;
    if (text && capacity) text[0] = 0u;
    if (!win_dialog_value(reader, 2u, &value)) return 0;
    if (value == 0xffffu) {
        if (!win_dialog_value(reader, 2u, &value)) return 0;
        if (ordinal) *ordinal = (uint16_t)value;
        return 1;
    }
    for (;;) {
        if (used + 1u < capacity) {
            text[used] = (uint16_t)value;
            text[used + 1u] = 0u;
        } else if (used + 1u == capacity && used && text[used - 1u] >= 0xd800u && text[used - 1u] <= 0xdbffu) {
            text[used - 1u] = 0u;
        }
        if (!value) return 1;
        /* Text controls retain the visible prefix. Consume the remaining
         * template text so it cannot change the location of later fields. */
        if ((++used >= capacity && !allow_long) || !win_dialog_value(reader, 2u, &value)) return 0;
    }
}
static void win_gui_discard_owned(xxemul_windows *process, uint64_t root, uint64_t generation)
{
    uint8_t marked[WIN_GUI_OBJECTS] = {0};
    size_t i, pass;
    win_gui_object *o = win_gui_at(process, root);
    if (!o || (generation && o->generation != generation)) return;
    marked[(size_t)(o - process->gui_objects)] = 1;
    for (pass = 0; pass < WIN_GUI_OBJECTS; pass++) {
        int changed = 0;
        for (i = 0; i < WIN_GUI_OBJECTS; i++) {
            uint64_t parent = process->gui_objects[i].parent;
            if (!marked[i] && process->gui_objects[i].active && parent >= 0x10000 && parent - 0x10000 < WIN_GUI_OBJECTS && marked[parent - 0x10000]) {
                marked[i] = 1;
                changed = 1;
            }
        }
        if (!changed) break;
    }
    for (i = 0; i < WIN_GUI_OBJECTS; i++)
        if (marked[i] && process->gui_objects[i].active) {
            o = &process->gui_objects[i];
            if (o->kind == WIN_GUI_WINDOW || o->kind == WIN_GUI_DIALOG || o->kind == WIN_GUI_CONTROL) win_window_release(process, 0x10000 + i);
            else if (o->kind == WIN_GUI_DC) {
                if (!o->persistent_dc) win_gui_release_dc(process, o);
            }
            else {
                free(o->menu_items);
                free(o->region_rects);
                memset(o, 0, sizeof(*o));
            }
        }
}
static void win_gui_discard(xxemul_windows *process, uint64_t root)
{
    win_gui_discard_owned(process, root, 0);
}
static uint64_t win_gui_child(xxemul_windows *process, uint64_t parent, uint32_t id)
{
    size_t i;
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i)
        if (process->gui_objects[i].active &&
            (process->gui_objects[i].kind == WIN_GUI_CONTROL || (process->gui_objects[i].kind == WIN_GUI_WINDOW && (process->gui_objects[i].style & 0x40000000u))) &&
            process->gui_objects[i].parent == parent && process->gui_objects[i].id == id)
            return UINT64_C(0x10000) + i;
    return 0u;
}
static uint64_t win_gui_initial_focus(xxemul_windows *process, uint64_t parent)
{
    size_t i;
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *object = &process->gui_objects[i];
        if (object->active && object->visible && object->kind == WIN_GUI_CONTROL && object->parent == parent &&
            (object->style & 0x10000u) && !(object->style & 0x08000000u))
            return UINT64_C(0x10000) + i;
    }
    return 0u;
}
static xxemul_status win_gui_read_text_value(xxemul_windows *process, uint64_t address, int wide,
                                             size_t limit, uint16_t *output)
{
    uint8_t bytes = wide ? 2u : 1u;
    memset(output, 0, 256u * sizeof(*output));
    if (!address) return XXEMUL_STATUS_OK;
    for (size_t i = 0u; i < limit; ++i) {
        uint64_t value;
        if (!win_load(process, address + i * bytes, bytes, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!value) return XXEMUL_STATUS_OK;
        if (i < 255u) output[i] = wide ? (uint16_t)value : win_reg_ansi((uint8_t)value);
    }
    return XXEMUL_STATUS_LIMIT_REACHED;
}

static int win_gui_text(xxemul_windows *process, uint64_t address, int wide, uint16_t *output)
{
    return win_gui_read_text_value(process, address, wide, 256u, output) == XXEMUL_STATUS_OK;
}
#include "xxemul_windows_classes.inc"
static xxemul_status win_gui_message(xxemul_windows *, uint64_t, uint32_t, uint64_t, uint64_t, int, uint64_t *);
static xxemul_status win_gui_write_text(xxemul_windows *, const uint16_t *, uint64_t, uint64_t, int, uint64_t *);
static void win_dialog_signal_message(xxemul_windows *, uint64_t);
#include "xxemul_windows_window.inc"
#include "xxemul_windows_richedit.inc"
#include "xxemul_windows_vcl.inc"
#include "xxemul_windows_region.inc"
#include "xxemul_windows_gdi.inc"
#include "xxemul_windows_font_enum.inc"
#include "xxemul_windows_cbt.inc"
#include "xxemul_windows_dialog.inc"

static xxemul_status win_gui_find_window(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    uint16_t class_name[256], title[256];
    size_t i;
    int atom = arg[0] != 0u && arg[0] <= 0xffffu;
    if ((arg[0] && !atom && !win_gui_text(process, arg[0], wide, class_name)) || (arg[1] && !win_gui_text(process, arg[1], wide, title)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    /* Enumerate real top-level objects of this process's headless GUI model.
     * Modal ownership does not make a dialog a child window. No host desktop
     * is queried, and FindWindow leaves LastError unchanged on either result. */
    for (i = 0u; i < WIN_GUI_OBJECTS; ++i) {
        const win_gui_object *object = &process->gui_objects[i];
        if (!object->active || (object->kind != WIN_GUI_DIALOG && object->kind != WIN_GUI_WINDOW) || (object->style & 0x40000000u)) continue;
        if (arg[0] && (atom ? object->class_ordinal != (uint16_t)arg[0] : !win_reg_name_equal(object->class_name, class_name))) continue;
        if (arg[1] && !win_reg_name_equal(object->text, title)) continue;
        *result = UINT64_C(0x10000) + i;
        break;
    }
    return XXEMUL_STATUS_OK;
}
static xxemul_status win_dialog_invoke(xxemul_windows *process, win_dialog_frame *frame, xxemul_step_info *info);
static xxemul_status win_dialog_return(xxemul_windows *process, int waited, xxemul_step_info *info);
static xxemul_status win_gui_write_text(xxemul_windows *process, const uint16_t *text, uint64_t output, uint64_t capacity, int wide, uint64_t *result)
{
    uint8_t bytes[512];
    size_t count = 0u, i;
    if (!capacity) return XXEMUL_STATUS_OK;
    while (count + 1u < capacity && count < 255u && text[count]) ++count;
    for (i = 0u; i <= count; ++i) {
        uint16_t value = i == count ? 0u : text[i];
        if (wide) {
            bytes[i * 2u] = (uint8_t)value;
            bytes[i * 2u + 1u] = (uint8_t)(value >> 8u);
        } else bytes[i] = win_reg_unansi(value);
    }
    if (!win_write(process, output, bytes, (count + 1u) * (wide ? 2u : 1u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = count;
    return XXEMUL_STATUS_OK;
}
static xxemul_status win_gui_read_text(xxemul_windows *process, const win_gui_object *object, uint64_t output, uint64_t capacity, int wide, uint64_t *result)
{
    return win_gui_write_text(process, object->text, output, capacity, wide, result);
}
static xxemul_status win_gui_message(xxemul_windows *process, uint64_t handle, uint32_t message, uint64_t wparam, uint64_t lparam, int wide, uint64_t *result)
{
    win_gui_object *object = win_gui_at(process, handle), *other;
    uint16_t temporary[256];
    size_t i;
    if (!object || (object->kind != WIN_GUI_DIALOG && object->kind != WIN_GUI_CONTROL && object->kind != WIN_GUI_WINDOW)) {
        process->last_error = 1400u;
        return XXEMUL_STATUS_OK;
    }
    if (message == 0x30u) {
        other = win_gui_at(process, wparam);
        if (wparam && (!other || other->kind != WIN_GUI_FONT)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        object->font = wparam;
        return XXEMUL_STATUS_OK;
    }
    if (message == 0x31u) {
        *result = object->font;
        return XXEMUL_STATUS_OK;
    }
    if (message == 0x80u) {
        other = win_gui_at(process, lparam);
        if (wparam > 1u || (lparam && (!other || other->kind != WIN_GUI_ICON))) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        *result = object->icon[wparam];
        object->icon[wparam] = lparam;
        return XXEMUL_STATUS_OK;
    }
    if (message == 0xcu) {
        /* Store the window preview, but validate a longer string up to its terminator. */
        xxemul_status status = win_gui_read_text_value(process, lparam, wide, 32768u, temporary);
        if (status == XXEMUL_STATUS_LIMIT_REACHED) {
            process->last_error = 122u; /* ERROR_INSUFFICIENT_BUFFER */
            return XXEMUL_STATUS_OK;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        memcpy(object->text, temporary, sizeof(temporary));
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (message == 0xdu) return win_gui_read_text(process, object, lparam, wparam, wide, result);
    if (message == 0xeu) {
        for (i = 0u; i < 256u && object->text[i]; ++i) {
        }
        *result = i;
        return XXEMUL_STATUS_OK;
    }
    if (message >= 0x0140u && message <= 0x015bu) {
        xxemul_status status = XXEMUL_STATUS_OK;
        if (win_window_combobox_message(process, object, message, wparam, lparam, wide, result, &status)) return status;
    }
    if (message == 0x00c5u || message == 0x00d5u) { /* EM_SETLIMITTEXT / EM_GETLIMITTEXT */
        static const uint16_t edit_class[] = {'E', 'd', 'i', 't', 0};
        if (object->class_ordinal != 0x81u && (object->class_ordinal || !win_reg_name_equal(object->class_name, edit_class)))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (message == 0x00c5u) {
            uint32_t maximum = (object->style & 0x0004u) ? UINT32_MAX : 0x7ffffffeu;
            object->edit_limit = !wparam || wparam > maximum ? maximum : (uint32_t)wparam;
        } else {
            *result = object->edit_limit ? object->edit_limit : 32767u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (object->kind == WIN_GUI_CONTROL && message >= 0x401u && message <= 0x406u) {
        if (object->class_name[0] != 'm' || object->class_name[1] != 's') return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (message == 0x401u || message == 0x406u) {
            *result = ((uint32_t)object->minimum & 0xffffu) | (((uint32_t)object->maximum & 0xffffu) << 16u);
            object->minimum = message == 0x401u ? (int16_t)lparam : (int32_t)wparam;
            object->maximum = message == 0x401u ? (int16_t)(lparam >> 16u) : (int32_t)lparam;
        } else if (message == 0x404u) {
            *result = (uint32_t)object->increment;
            object->increment = (int32_t)wparam;
        } else {
            int64_t next = message == 0x402u ? (int32_t)wparam : (int64_t)object->position + (message == 0x403u ? (int32_t)wparam : object->increment);
            *result = (uint32_t)object->position;
            if (next < object->minimum) next = object->minimum;
            if (next > object->maximum) next = object->maximum;
            object->position = (int32_t)next;
        }
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status win_thread_create(xxemul_windows *process, const uint64_t *arg, uint64_t *result);

#if XXEMUL_ENABLE_DOTNET
static void win_managed_output(void *context, unsigned stream, const char *data, size_t size)
{
    xxemul_windows *process = context;
    size_t i;
    if (xxemul_emit_output(process->emulator, stream == 2 ? 2 : 1, data, size)) return;
    if (process->emulator->output_callback) {
        for (i = 0; i < size; ++i) process->emulator->output_callback(process->emulator->output_context, (uint8_t)data[i]);
    } else {
        FILE *out = stream == 2 ? stderr : stdout;
        (void)fwrite(data, 1, size, out);
        (void)fflush(out);
    }
}

/* Only scalar ImplMap declarations with proven native layouts enter here.
 * Objects, strings, refs, floating values and reverse CLR callbacks remain
 * explicit unsupported services, not host pointers or host DLL invocations. */
static xxemul_status win_managed_native(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method, const xxemul_dotnet_value *arguments, size_t count,
                                        xxemul_dotnet_value *value, uint32_t *last_error, uint64_t *remaining_budget)
{
    xxemul_windows *process = context;
    const xxemul_dotnet_pinvoke_info *binding = method ? method->pinvoke : NULL;
    xxemul_windows_native_call call = {0};
    xxemul_windows_native_result result;
    uint64_t bits[16];
    uint8_t widths[16];
    unsigned width;
    size_t i;
    xxemul_status status;
    if (!process || !vm || !binding || !binding->supported || !value || !last_error || !remaining_budget || count != binding->parameter_count || count > 16u ||
        (count && !arguments))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    width = win_word_size(process->emulator);
    if (xxemul_dotnet_pointer_size(xxemul_dotnet_vm_get_program(vm)) != width) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (!*remaining_budget) return XXEMUL_STATUS_LIMIT_REACHED;
    call.module = binding->module_name;
    call.entry = binding->entry_point;
    call.arguments = bits;
    call.argument_widths = widths;
    call.argument_count = count;
    call.instruction_limit = *remaining_budget;
    switch (binding->flags & 0x700u) {
        case 0x100u:
        case 0x300u: call.convention = width == 8u ? XXEMUL_WINDOWS_NATIVE_WIN64 : XXEMUL_WINDOWS_NATIVE_STDCALL; break;
        case 0x200u: call.convention = width == 8u ? XXEMUL_WINDOWS_NATIVE_WIN64 : XXEMUL_WINDOWS_NATIVE_CDECL; break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    for (i = 0u; i < count; ++i) {
        uint8_t type = binding->parameter_types[i];
        bits[i] = arguments[i].bits;
        if (type == 0x0au || type == 0x0bu) {
            if (arguments[i].kind != XXEMUL_DOTNET_VALUE_I8) return XXEMUL_STATUS_INVALID_ARGUMENT;
            widths[i] = 8u;
        } else if (type == 0x18u || type == 0x19u) {
            if (arguments[i].kind != XXEMUL_DOTNET_VALUE_NATIVE) return XXEMUL_STATUS_INVALID_ARGUMENT;
            widths[i] = (uint8_t)width;
            if (width == 4u) bits[i] = (uint32_t)bits[i];
        } else {
            if (arguments[i].kind != XXEMUL_DOTNET_VALUE_I4) return XXEMUL_STATUS_INVALID_ARGUMENT;
            widths[i] = 4u;
            switch (type) {
                case 0x02u: bits[i] = (uint32_t)bits[i] != 0u; break;
                case 0x04u: bits[i] = (uint32_t)(int32_t)(int8_t)(uint8_t)bits[i]; break;
                case 0x05u: bits[i] = (uint8_t)bits[i]; break;
                case 0x06u: bits[i] = (uint32_t)(int32_t)(int16_t)(uint16_t)bits[i]; break;
                case 0x07u: bits[i] = (uint16_t)bits[i]; break;
                case 0x08u:
                case 0x09u: bits[i] = (uint32_t)bits[i]; break;
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
        }
    }
    switch (binding->return_type) {
        case 0x01u: call.return_width = 0u; break;
        case 0x0au:
        case 0x0bu: call.return_width = 8u; break;
        case 0x18u:
        case 0x19u: call.return_width = (uint8_t)width; break;
        case 0x02u:
        case 0x04u:
        case 0x05u:
        case 0x06u:
        case 0x07u:
        case 0x08u:
        case 0x09u: call.return_width = 4u; break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    status = xxemul_windows_invoke_native(process, &call, &result);
    if (result.instructions > *remaining_budget) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *remaining_budget -= result.instructions;
    *last_error = result.last_error;
    if (status != XXEMUL_STATUS_OK) {
        char text[512];
        int length = snprintf(text, sizeof(text), "native P/Invoke %s!%s failed: phase=%u status=%u PC=0x%llx thread=%u steps=%llu LastError=%u %s\n",
                              binding->module_name, binding->entry_point, (unsigned)result.phase, (unsigned)status, (unsigned long long)result.stopped_state.ip,
                              (unsigned)result.stopped_thread_id, (unsigned long long)result.instructions, (unsigned)result.last_error, result.diagnostic);
        if (length > 0) win_managed_output(process, 2u, text, (size_t)length < sizeof(text) ? (size_t)length : sizeof(text) - 1u);
        return status;
    }
    value->bits = result.value;
    value->kind = XXEMUL_DOTNET_VALUE_I4;
    switch (binding->return_type) {
        case 0x01u:
            value->kind = XXEMUL_DOTNET_VALUE_VOID;
            value->bits = 0u;
            break;
        case 0x02u: value->bits = (uint32_t)value->bits != 0u; break;
        case 0x04u: value->bits = (uint32_t)(int32_t)(int8_t)(uint8_t)value->bits; break;
        case 0x05u: value->bits = (uint8_t)value->bits; break;
        case 0x06u: value->bits = (uint32_t)(int32_t)(int16_t)(uint16_t)value->bits; break;
        case 0x07u: value->bits = (uint16_t)value->bits; break;
        case 0x0au:
        case 0x0bu: value->kind = XXEMUL_DOTNET_VALUE_I8; break;
        case 0x18u:
        case 0x19u: value->kind = XXEMUL_DOTNET_VALUE_NATIVE; break;
        default: value->bits = (uint32_t)value->bits; break;
    }
    return XXEMUL_STATUS_OK;
}

/* This CLR bootstrap executes the managed entry through the CIL interpreter.
 * It does not return a fabricated success from an unresolved mscoree import. */
static xxemul_status win_managed_entry(xxemul_windows *process, uint64_t *return_value)
{
    xxemul_dotnet_program *program = NULL;
    xxemul_dotnet_bcl_host *host = NULL;
    xxemul_dotnet_bcl_config config = {0};
    xxemul_dotnet_result result = {0};
    xxemul_status status = XXEMUL_STATUS_INVALID_ARGUMENT;
    char **arguments = NULL;
    size_t count = process->argc ? process->argc - 1u : 0, i;
    unsigned word_size = win_word_size(process->emulator);
    if (process->managed_invoked || count > 0x100) return XXEMUL_STATUS_INVALID_ARGUMENT;
    process->managed_invoked = 1;
    arguments = calloc(count ? count : 1, sizeof(*arguments));
    if (!arguments) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (i = 0; i < count; ++i) {
        uint64_t address;
        size_t length;
        if (!win_load(process, process->argv_address + (i + 1) * word_size, (uint8_t)word_size, &address)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT;
            goto done;
        }
        status = win_crt_read_string(process, address, &arguments[i], &length);
        if (status != XXEMUL_STATUS_OK || length > 0x10000) {
            if (status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_LIMIT_REACHED;
            goto done;
        }
    }
    program = xxemul_dotnet_create_file(process->program_path, &status);
    if (!program) goto done;
    if (xxemul_dotnet_pointer_size(program) != word_size) {
        status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        goto done;
    }
    config.max_instructions = UINT64_C(0x100000);
    config.max_heap_bytes = 0x4000000;
    config.max_native_bytes = 0x4000000;
    config.max_image_bytes = 0x1000000;
    config.max_output_bytes = 0x400000;
    config.flags = XXEMUL_DOTNET_BCL_SHARPZIP_STREAMS;
    config.logical_entry_path = process->program_path;
    config.output_callback = win_managed_output;
    config.output_context = process;
    host = xxemul_dotnet_bcl_host_create(&config, &status);
    if (!host) goto done;
    status = xxemul_dotnet_bcl_set_pinvoke_callback(host, win_managed_native, process, UINT64_C(0x4000000));
    if (status != XXEMUL_STATUS_OK) goto done;
    status = xxemul_dotnet_bcl_execute(host, program, (int)count, (const char *const *)arguments, &result);
    if (status == XXEMUL_STATUS_OK) {
        if (result.value.kind != XXEMUL_DOTNET_VALUE_VOID && result.value.kind != XXEMUL_DOTNET_VALUE_I4) {
            status = XXEMUL_STATUS_INVALID_ARGUMENT;
            goto done;
        }
        /* Return through the native entry sentinel so normal DLL/TLS process
         * detach notifications also run for managed executables. */
        *return_value = result.value.kind == XXEMUL_DOTNET_VALUE_I4 ? (uint32_t)result.value.bits : 0;
    } else {
        const char *diagnostic = xxemul_dotnet_bcl_diagnostic(host);
        if (!diagnostic || !*diagnostic) diagnostic = result.diagnostic;
        if (diagnostic && *diagnostic) {
            win_managed_output(process, 2, diagnostic, strlen(diagnostic));
            win_managed_output(process, 2, "\n", 1);
        }
    }
done:
    if (host) xxemul_dotnet_bcl_host_destroy(host);
    if (program) xxemul_dotnet_destroy(program);
    for (i = 0; i < count; ++i) free(arguments[i]);
    free(arguments);
    return status;
}
#endif

#include "xxemul_windows_actctx_xml.inc"
#include "xxemul_windows_actctx.inc"

/* Original Kimi codec; tracked NT API integration and service policy by Codex. */
#include "xxemul_windows_lznt1.inc"

static xxemul_status win_rtl_decompress_buffer(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    uint16_t format = (uint16_t)arg[0];
    uint32_t algorithm = (uint32_t)(format & 0x00ffu);
    uint32_t capacity = (uint32_t)arg[2], source_size = (uint32_t)arg[4];
    uint8_t *source = NULL, *staged = NULL;
    size_t produced = 0u;
    xxemul_status status = XXEMUL_STATUS_OK;

    /* Engine bits are ignored, as a documented reference-compatibility policy. */
    if (algorithm == 0u || algorithm == 1u) {
        *result = UINT32_C(0xc000000d); /* STATUS_INVALID_PARAMETER */
        return XXEMUL_STATUS_OK;
    }
    if (algorithm != 2u) {
        *result = UINT32_C(0xc000025f); /* STATUS_UNSUPPORTED_COMPRESSION */
        return XXEMUL_STATUS_OK;
    }
    /* Service allocation bound, not a universal Windows API limit. */
    if (source_size > WIN_MAX_IO || capacity > WIN_MAX_IO) {
        *result = UINT32_C(0xc0000017); /* STATUS_NO_MEMORY */
        return XXEMUL_STATUS_OK;
    }
    if (source_size < 2u) {
        *result = UINT32_C(0xc0000242); /* STATUS_BAD_COMPRESSION_BUFFER */
        return XXEMUL_STATUS_OK;
    }
    source = (uint8_t *)malloc((size_t)source_size);
    if (capacity) staged = (uint8_t *)malloc((size_t)capacity);
    if (!source || (capacity && !staged)) {
        *result = UINT32_C(0xc0000017);
        goto finish;
    }
    /* Snapshot the complete declared source before any possible aliased write. */
    if (!win_read(process, arg[3], source, (size_t)source_size)) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto finish;
    }
    if (!xx_win_lznt1_decode(source, (size_t)source_size, staged, (size_t)capacity, &produced)) {
        *result = UINT32_C(0xc0000242);
        goto finish;
    }
    /* Validate both actual write spans before committing either. No guest code
     * or callback runs between these checks and the tracked writes below. */
    if (!xxemul_windows_memory_access(process, arg[1], (uint64_t)produced, 1u, 1)) {
        win_guest_memory_fault(process, arg[1], produced, 1u);
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto finish;
    }
    if (!xxemul_windows_memory_access(process, arg[5], 4u, 1u, 1)) {
        win_guest_memory_fault(process, arg[5], 4u, 1u);
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto finish;
    }
    if ((produced && !win_write(process, arg[1], staged, produced)) || !win_store(process, arg[5], 4u, (uint32_t)produced)) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto finish;
    }
    *result = UINT32_C(0); /* STATUS_SUCCESS; exactly a32-bit NTSTATUS. */
finish:
    free(staged);
    free(source);
    return status;
}

static int win_version_compare(uint32_t actual, uint32_t requested, unsigned operation)
{
    switch (operation) {
        case 1u: return actual == requested; /* VER_EQUAL */
        case 2u: return actual > requested;  /* VER_GREATER */
        case 3u: return actual >= requested; /* VER_GREATER_EQUAL */
        case 4u: return actual < requested;  /* VER_LESS */
        case 5u: return actual <= requested; /* VER_LESS_EQUAL */
    }
    return 0;
}

static xxemul_status win_verify_version(xxemul_windows *process, uint64_t address, uint32_t types,
                                        uint64_t mask, int wide, uint64_t *result)
{
    static const uint32_t actual[] = {WIN_OS_VERSION_MINOR, WIN_OS_VERSION_MAJOR, WIN_OS_VERSION_BUILD,
                                      2u, 0u, 0u, 0u, 1u};
    static const unsigned version_fields[] = {1u, 0u, 5u, 4u}; /* Major, minor, then service pack. */
    const uint32_t version_types = 0x33u;
    uint8_t bytes[284];
    unsigned basic_size = wide ? 276u : 148u;
    uint64_t size;
    if (!win_load(process, address, 4u, &size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (size != basic_size + 8u || !types || (types & ~0xffu)) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, address, bytes, (size_t)size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint32_t requested[] = {win_le32(bytes + 8u), win_le32(bytes + 4u), win_le32(bytes + 12u),
                                  win_le32(bytes + 16u), win_le16(bytes + basic_size + 2u), win_le16(bytes + basic_size),
                                  win_le16(bytes + basic_size + 4u), bytes[basic_size + 6u]};
    unsigned operators[8];
    for (unsigned bit = 0u; bit < 8u; ++bit) {
        operators[bit] = (unsigned)((mask >> (bit * 3u)) & 7u);
        if (!(types & (1u << bit))) continue;
        if (bit == 6u ? operators[bit] < 6u : operators[bit] == 0u || operators[bit] > 5u) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
    }

    int matches = 1;
    for (unsigned bit = 0u; bit < 8u && matches; ++bit) {
        if (!(types & ~version_types & (1u << bit))) continue;
        if (bit == 6u) {
            uint32_t intersection = actual[bit] & requested[bit];
            if (operators[bit] == 6u) matches = intersection == requested[bit]; /* VER_AND */
            else matches = !requested[bit] || intersection != 0u;              /* VER_OR */
        } else {
            matches = win_version_compare(actual[bit], requested[bit], operators[bit]);
        }
    }

    if (matches) {
        int equality_allowed = 1;
        for (size_t i = 0u; i < sizeof(version_fields) / sizeof(version_fields[0]); ++i) {
            unsigned bit = version_fields[i];
            if (!(types & (1u << bit))) continue;
            if (actual[bit] != requested[bit]) {
                equality_allowed = win_version_compare(actual[bit], requested[bit], operators[bit]);
                break;
            }
            if (!win_version_compare(actual[bit], requested[bit], operators[bit])) equality_allowed = 0;
        }
        matches = equality_allowed;
    }
    if (matches) *result = 1u;
    else process->last_error = 1150u; /* ERROR_OLD_WIN_VERSION */
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_gdiplus.inc"
#include "xxemul_windows_uuid.inc"
#include "xxemul_windows_rpc_proxy.inc"
#include "xxemul_windows_rpc_abi.inc"
#if defined(_WIN32)
static void win_apartment_stream_released(xxemul_windows *process, uint64_t token);
#include "xxemul_windows_storage.inc"
#endif

static int win_bstr_byte_length(xxemul_windows *process, uint64_t address, uint64_t *length)
{
    *length = 0u;
    return !address || (address >= 4u && win_load(process, address - 4u, 4u, length));
}

static xxemul_status win_bstr_concat(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t lengths[2];
    if (!args[2]) {
        *result = UINT32_C(0x80070057); /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    for (size_t i = 0u; i < 2u; ++i) {
        if (!win_bstr_byte_length(process, args[i], &lengths[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (lengths[i] && (!win_memory_span(process, args[i], lengths[i]) || !xxemul_windows_memory_access(process, args[i], lengths[i], 0u, 1)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    uint64_t length = lengths[0] + lengths[1];
    uint64_t allocation = length <= UINT32_MAX ? win_heap_alloc(process, length + 6u) : 0u;
    if (!allocation) {
        if (!win_store(process, args[2], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = UINT32_C(0x8007000e); /* E_OUTOFMEMORY */
        return XXEMUL_STATUS_OK;
    }
    uint64_t destination = allocation + 4u;
    if (!xxemul_windows_memory_access(process, allocation, length + 6u, 1u, 1) ||
        !win_store(process, allocation, 4u, length) || !win_store(process, destination + length, 2u, 0u)) goto failed;
    for (size_t i = 0u; i < 2u; ++i) {
        if (lengths[i]) {
            uint8_t *base = process->emulator->region_data;
            memmove(base + (size_t)(destination - process->image_base), base + (size_t)(args[i] - process->image_base), (size_t)lengths[i]);
            destination += lengths[i];
        }
    }
    if (win_store(process, args[2], width, allocation + 4u)) return XXEMUL_STATUS_OK;
failed:
    win_find_allocation(process, allocation)->active = 0u;
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_safearray_owned(xxemul_windows *, uint64_t);
static xxemul_status win_safearray_destroy(xxemul_windows *, uint64_t, uint64_t *);
static xxemul_status win_safearray_clone(xxemul_windows *, uint64_t, uint16_t, uint64_t *, uint64_t *);
static uint32_t win_safearray_element_size(uint16_t, uint8_t);
#include "xxemul_windows_variant.inc"
#include "xxemul_windows_variant_ref.inc"
#include "xxemul_windows_error_info.inc"
#include "xxemul_windows_locale_enum.inc"
#include "xxemul_windows_image_list.inc"
#if defined(_WIN32)
#include "xxemul_windows_dispatch_args.inc"
#endif
#include "xxemul_windows_apartment.inc"
#include "xxemul_windows_typelib.inc"
#include "xxemul_windows_safearray.inc"
#include "xxemul_windows_account.inc"
#include "xxemul_windows_security.inc"
#include "xxemul_windows_com_registration.inc"
#include "xxemul_windows_shell_link.inc"
#include "xxemul_windows_setup_inf.inc"
#include "xxemul_windows_cabinet.inc"
#include "xxemul_windows_setup_queue.inc"
#include "xxemul_windows_format_message.inc"
#include "xxemul_windows_export_alias.inc"
#include "xxemul_windows_crt_fp.inc"
#include "xxemul_windows_crt_locale.inc"

static xxemul_status win_call(xxemul_windows *process, const win_api *api, const uint64_t *arg, uint64_t *result)
{
    const char *name = api->name;
    uint8_t word_size = win_word_size(process->emulator);
    char text[1024];
    xx_io_device *io;
    uint64_t value, address;
    int wide;

    *result = 0;
    if (win_equal(api->module, "imm32.dll") && win_equal(name, "ImmAssociateContext")) {
        /* Guest windows receive committed text directly and have no IME
         * context to detach. A null association leaves that state intact. */
        if (!win_hwnd_at(process, arg[0])) process->last_error = 1400u; /* ERROR_INVALID_WINDOW_HANDLE */
        else if (arg[1]) process->last_error = 6u; /* ERROR_INVALID_HANDLE */
        return XXEMUL_STATUS_OK;
    }
    /* WinEvent notification is void and has no callbacks when the guest has
     * no accessibility hook registrations. Preserve the caller's last error. */
    if (win_equal(api->module, "user32.dll") && win_equal(name, "NotifyWinEvent")) return XXEMUL_STATUS_OK;
    if (win_equal(api->module, "setupapi.dll") && (win_equal(name, "SetupOpenInfFileA") || win_equal(name, "SetupOpenAppendInfFileA") || win_equal(name, "SetupCloseInfFile") ||
        win_equal(name, "SetupFindFirstLineA") || win_equal(name, "SetupFindNextLine") || win_equal(name, "SetupGetLineCountA") ||
        win_equal(name, "SetupGetStringFieldA") || win_equal(name, "SetupGetLineTextA") || win_equal(name, "SetupSetDirectoryIdA") || win_equal(name, "SetupGetLineByIndexA")))
        return win_setup_inf_call(process, name, arg, result);
    if (win_equal(api->module, "setupapi.dll") && (win_equal(name, "SetupInitDefaultQueueCallback") ||
        win_equal(name, "SetupInitDefaultQueueCallbackEx") || win_equal(name, "SetupTermDefaultQueueCallback") ||
        win_equal(name, "SetupDefaultQueueCallbackA") || win_equal(name, "SetupOpenFileQueue") ||
        win_equal(name, "SetupCloseFileQueue") || win_equal(name, "SetupQueueCopyA") ||
        win_equal(name, "SetupInstallFilesFromInfSectionA") || win_equal(name, "SetupInstallFromInfSectionA") ||
        win_equal(name, "SetupCommitFileQueueA"))) return win_setup_queue_call(process, name, arg, result);
    if (win_equal(api->module, "rpcrt4.dll") && win_equal(name, "NdrDllGetClassObject"))
        return win_rpc_proxy_class_query(process, arg, result);
    if (win_equal(api->module, "ole32.dll")) {
        if (win_equal(name, "StgCreateDocfile") || win_equal(name, "StgOpenStorage")) {
            int create = win_equal(name, "StgCreateDocfile");
#if defined(_WIN32)
            *result = (uint32_t)win_storage_file_call(process, arg, create);
#else
            uint64_t output = arg[create ? 3u : 5u];
            if (output && !win_store(process, output, word_size, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 0x80004001u; /* E_NOTIMPL */
#endif
            return XXEMUL_STATUS_OK;
        }
        if (win_equal(name, "StringFromGUID2")) return win_ole_guid_string(process, arg, result);
        if (win_equal(name, "StringFromCLSID") || win_equal(name, "StringFromIID")) return win_ole_guid_allocated(process, arg, result);
        if (win_equal(name, "CLSIDFromString") || win_equal(name, "IIDFromString"))
            return win_ole_guid_parsed(process, arg, result, win_equal(name, "CLSIDFromString"));
        if (win_equal(name, "ProgIDFromCLSID")) return win_ole_progid_from_clsid(process, arg, result);
        if (win_equal(name, "CoTaskMemAlloc")) {
            *result = win_ole_task_alloc(process, arg[0]);
            return XXEMUL_STATUS_OK;
        }
        if (win_equal(name, "CoTaskMemFree")) {
            win_ole_task_free(process, arg[0]);
            return XXEMUL_STATUS_OK;
        }
    }
    if (win_equal(api->module, "oleaut32.dll") && win_equal(name, "VariantInit")) {
        uint8_t empty_variant[24] = {0};
        return win_write(process, arg[0], empty_variant, word_size == 8u ? 24u : 16u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (win_equal(api->module, "oleaut32.dll")) {
        xxemul_status status;
        if (win_equal(name, "LoadTypeLib") || win_equal(name, "LoadTypeLibEx")) {
            int extended = win_equal(name, "LoadTypeLibEx");
#if defined(_WIN32)
            *result = (uint32_t)win_typelib_load(process, arg, extended);
#else
            uint64_t output = arg[extended ? 2u : 1u];
            *result = UINT32_C(0x80070057); /* E_INVALIDARG */
            if (output && win_store(process, output, word_size, 0u))
                *result = UINT32_C(0x80004001); /* E_NOTIMPL */
#endif
            return XXEMUL_STATUS_OK;
        }
        if (win_safearray_api(process, name, arg, result, &status)) return status;
        if (win_equal(name, "VariantClear")) return win_variant_clear(process, arg[0], result);
        if (win_equal(name, "VariantCopy")) return win_variant_copy(process, arg[0], arg[1], result);
        if (win_equal(name, "VariantCopyInd")) return win_variant_copy_indirect(process, arg[0], arg[1], result);
        if (win_equal(name, "VariantChangeType")) return win_variant_change_type(process, arg, result);
        if (win_equal(name, "VariantChangeTypeEx")) return win_variant_change_type_ex(process, arg, result);
        if (win_equal(name, "DispGetParam")) return win_disp_get_param(process, arg, result);
        if (win_error_info_api(process, name, arg, result, &status)) return status;
    }
    if (win_equal(api->module, "oleaut32.dll") && win_equal(name, "VarBstrCat")) return win_bstr_concat(process, arg, result);
    if (win_equal(api->module, "gdiplus.dll")) {
        xxemul_status status;
        if (win_gdiplus_api(process, name, arg, result, &status)) return status;
    }
    if (win_equal(api->module, "rpcrt4.dll")) {
        xxemul_status status;
        if (win_uuid_api(process, name, arg, result, &status)) return status;
    }
    if (win_equal(api->module, "ole32.dll") &&
        (win_equal(name, "CreateStreamOnHGlobal") || win_equal(name, "GetHGlobalFromStream"))) {
        int creating = win_equal(name, "CreateStreamOnHGlobal");
#if defined(_WIN32)
        *result = (uint32_t)(creating ? win_storage_create_memory(process, arg) : win_storage_get_global(process, arg));
#else
        uint64_t output = arg[creating ? 2u : 1u];
        if (!output) {
            *result = UINT32_C(0x80070057); /* E_INVALIDARG */
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, output, word_size, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = UINT32_C(0x80004001); /* E_NOTIMPL */
#endif
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "DdeInitializeA") || win_equal(name, "DdeInitializeW")) {
        /* There are no DDE sessions in the guest. Report a failed initialization. */
        *result = 0x400fu; /* DMLERR_SYS_ERROR */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "DdeCreateStringHandleA") || win_equal(name, "DdeCreateStringHandleW") || win_equal(name, "DdeUninitialize"))
        return XXEMUL_STATUS_OK;
    if (!strcmp(name, "RtlDecompressBuffer")) return win_rtl_decompress_buffer(process, arg, result);
    if (win_fls_exit_name(name) && win_fls_current(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_fls_api_name(name)) return win_fls_api(process, name, arg, result);
    if (win_fls_unsupported_name(name)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_actctx_api_name(name) || (process->emulator->windows_default_actctx && (!strcmp(name, "CreateActCtxA") || !strcmp(name, "CreateActCtxW"))))
        return win_actctx_api(process, name, arg, result);
    if (process->emulator->windows_default_actctx && win_actctx_unsupported_name(name)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_equal(name, "_except_handler3") || win_equal(name, "_except_handler4_common") || win_equal(name, "__CxxFrameHandler3") ||
        win_equal(name, "__CxxFrameHandler4"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#if XXEMUL_ENABLE_DOTNET
    if (win_equal(api->module, "mscoree.dll") && !strcmp(name, "_CorExeMain")) return win_managed_entry(process, result);
#endif
    /* The bounded CIL host does not implement the desktop CLR hosting/JIT
     * contract. Unknown mscoree services must not fall through as S_OK. */
    if (win_equal(api->module, "mscoree.dll")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_equal(name, "RtlAllocateHeap") || win_equal(name, "RtlReAllocateHeap") || win_equal(name, "RtlFreeHeap") || win_equal(name, "RtlSizeHeap") ||
        win_equal(name, "RtlValidateHeap")) {
        win_api alias = *api;
        const char *target = win_equal(name, "RtlAllocateHeap")     ? "HeapAlloc"
                             : win_equal(name, "RtlReAllocateHeap") ? "HeapReAlloc"
                             : win_equal(name, "RtlFreeHeap")       ? "HeapFree"
                             : win_equal(name, "RtlSizeHeap")       ? "HeapSize"
                                                                    : "HeapValidate";
        (void)win_copy(alias.name, sizeof(alias.name), target);
        return win_call(process, &alias, arg, result);
    }

    if (win_equal(name, "CheckSumMappedFile")) {
        uint64_t nt, signature, magic, header;
        uint32_t sum;
        const uint8_t *raw;
        uint32_t length = (uint32_t)arg[1];
        if (!arg[2] || !arg[3] || !win_memory_span(process, arg[2], 4u) || !win_memory_span(process, arg[3], 4u)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        if (length < 64u || length > WIN_MAX_IO || !win_memory_span(process, arg[0], length) || !win_load(process, arg[0], 2u, &magic) || magic != 0x5a4du ||
            !win_load(process, arg[0] + 0x3cu, 4u, &nt) || nt > length - 24u || length - (nt + 24u) < 68u || (nt & 1u) ||
            !win_load(process, arg[0] + nt, 4u, &signature) || signature != 0x4550u || !win_load(process, arg[0] + nt + 24u, 2u, &magic) ||
            (magic != 0x10bu && magic != 0x20bu)) {
            (void)win_store(process, arg[2], 4u, 0u);
            process->last_error = 193u;
            return XXEMUL_STATUS_OK;
        }
        if (!xxemul_windows_memory_access(process, arg[0], length, 0u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        raw = process->emulator->region_data + (size_t)(arg[0] - process->image_base);
        if (!win_load(process, arg[0] + nt + 24u + 64u, 4u, &header)) return XXEMUL_STATUS_ADDRESS_FAULT;
        sum = xx_pe_checksum(raw, length, (size_t)nt + 24u + 64u);
        (void)win_store(process, arg[2], 4u, header);
        (void)win_store(process, arg[3], 4u, sum);
        *result = arg[0] + nt;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "lstrcmpA") || win_equal(name, "lstrcmpW") ||
        win_equal(name, "lstrcmpi") || win_equal(name, "lstrcmpiA") || win_equal(name, "lstrcmpiW")) {
        size_t position;
        uint8_t width = win_suffix(name, "W") ? 2u : 1u;
        int folded = win_equal(name, "lstrcmpi") || win_equal(name, "lstrcmpiA") || win_equal(name, "lstrcmpiW");
        for (position = 0u; position < 4096u; ++position) {
            uint64_t left, right;
            unsigned a, b;
            if (!win_load(process, arg[0] + position * width, width, &left) || !win_load(process, arg[1] + position * width, width, &right))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            a = (unsigned)left;
            b = (unsigned)right;
            if (folded) {
                /* The case-insensitive profile only covers ASCII text. */
                if ((a > 0x7eu || (a && a < 0x20u && (a < 9u || a > 13u))) ||
                    (b > 0x7eu || (b && b < 0x20u && (b < 9u || b > 13u))))
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                if (a >= 'A' && a <= 'Z') a += 32u;
                if (b >= 'A' && b <= 'Z') b += 32u;
                if (a == '_') a = 1u;
                if (b == '_') b = 1u;
            }
            if (a != b) {
                *result = a < b ? UINT32_MAX : 1u;
                return XXEMUL_STATUS_OK;
            }
            if (!a) return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "DisableThreadLibraryCalls") == 0) {
        win_module *module = win_dll_at(process, arg[0]);
        if (!module || !module->real) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        if (module->tls.callbacks || (module->tls.present && module->tls.data_size)) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        module->thread_callbacks_disabled = 1u;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    {
        xxemul_status atom_status;
        if (win_global_atom_call(process, name, arg, result, &atom_status)) return atom_status;
    }
    {
        xxemul_status hook_status;
        if (win_cbt_api(process, api, arg, result, &hook_status)) return hook_status;
    }
    {
        xxemul_status region_status;
        if (win_region_call(process, name, arg, result, &region_status)) return region_status;
    }
    {
        xxemul_status vcl_status;
        if (win_vcl_call(process, name, arg, result, &vcl_status)) return vcl_status;
    }
    {
        xxemul_status gdi_status;
        if (win_gdi_call(process, name, arg, result, &gdi_status)) return gdi_status;
    }
    if (win_equal(api->module, "kernel32.dll") &&
        (win_equal(name, "BeginUpdateResourceA") || win_equal(name, "BeginUpdateResourceW") ||
         win_equal(name, "UpdateResourceA") || win_equal(name, "UpdateResourceW") ||
         win_equal(name, "EndUpdateResourceA") || win_equal(name, "EndUpdateResourceW")))
        return win_resource_update_call(process, name, arg, result);
    if (win_resource_call(process, name, arg, result)) return XXEMUL_STATUS_OK;
    {
        xxemul_status memory_status;
        if (win_memory_api(process, name, arg, result, &memory_status)) return memory_status;
    }
    if (win_gui_class_call(process, name, arg, result)) return XXEMUL_STATUS_OK;
    {
        xxemul_status window_status;
        if (win_window_call(process, name, arg, result, &window_status)) return window_status;
    }
    if (win_equal(api->module, "ole32.dll") && win_equal(name, "CoInitializeSecurity")) {
        *result = UINT32_C(0x80004001); /* E_NOTIMPL: no process-wide COM authentication policy. */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CoInitialize") || win_equal(name, "CoInitializeEx") || win_equal(name, "OleInitialize")) {
        win_thread_context *thread = &process->threads[process->thread_current];
        uint32_t flags = win_equal(name, "CoInitializeEx") ? (uint32_t)arg[1] : 2u;
        uint8_t apartment = flags & 2u ? 2u : 1u;
        if (arg[0] || (flags & ~UINT32_C(0x0e))) {
            *result = UINT32_C(0x80070057);
            return XXEMUL_STATUS_OK;
        }
        if (thread->com_references && thread->com_apartment != apartment) {
            *result = UINT32_C(0x80010106);
            return XXEMUL_STATUS_OK;
        }
        if (thread->com_references == UINT32_MAX) {
            *result = UINT32_C(0x8007000e);
            return XXEMUL_STATUS_OK;
        }
        *result = thread->com_references ? 1u : 0u;
        thread->com_apartment = apartment;
        ++thread->com_references;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CoCreateInstance")) {
        *result = win_shell_create_instance(process, arg);
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CoMarshalInterThreadInterfaceInStream") || win_equal(name, "CoGetInterfaceAndReleaseStream")) {
        if (arg[2] && !win_store(process, arg[2], word_size, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 0x80004001u; /* E_NOTIMPL on hosts without the modeled IStream backing. */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CoUninitialize") || win_equal(name, "OleUninitialize")) {
        win_thread_context *thread = &process->threads[process->thread_current];
        if (thread->com_references && !--thread->com_references) {
            thread->com_apartment = 0u;
            win_com_reset_if_idle(process);
        }
        return XXEMUL_STATUS_OK;
    }
    if (win_com_registration(process, name, arg, result)) return XXEMUL_STATUS_OK;
    if (win_equal(name, "RegisterWindowMessageA") || win_equal(name, "RegisterWindowMessageW"))
        return win_register_window_message(process, arg[0], win_suffix(name, "W"), result);
    if (win_equal(name, "MoveWindow")) {
        process->last_error = 120u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "NtQueryInformationThread") || win_equal(name, "ZwQueryInformationThread")) {
        uint8_t bytes[48] = {0};
        uint32_t needed = word_size == 8u ? 48u : 28u;
        win_thread_context *thread = win_context_thread(process, arg[0], word_size);
        if ((uint32_t)arg[1] != 0u) {
            *result = 0xc0000003u;
            return XXEMUL_STATUS_OK;
        }
        if (!thread) {
            *result = 0xc0000008u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[4] && !win_memory_span(process, arg[4], 4u)) {
            *result = 0xc0000005u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[3] < needed) {
            if (arg[4]) (void)win_store(process, arg[4], 4u, needed);
            *result = 0xc0000004u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_memory_span(process, arg[2], needed)) {
            *result = 0xc0000005u;
            return XXEMUL_STATUS_OK;
        }
        win_put32(bytes, thread->active ? 0x103u : thread->exit_code);
        if (word_size == 8u) {
            win_put64(bytes + 8u, thread->teb_base);
            win_put64(bytes + 16u, process->process_id);
            win_put64(bytes + 24u, thread->id);
            win_put64(bytes + 32u, process->process_affinity);
            win_put32(bytes + 40u, 8u + process->thread_priority);
            win_put32(bytes + 44u, 8u);
        } else {
            win_put32(bytes + 4u, (uint32_t)thread->teb_base);
            win_put32(bytes + 8u, process->process_id);
            win_put32(bytes + 12u, thread->id);
            win_put32(bytes + 16u, (uint32_t)process->process_affinity);
            win_put32(bytes + 20u, 8u + process->thread_priority);
            win_put32(bytes + 24u, 8u);
        }
        if (!win_write(process, arg[2], bytes, needed) || (arg[4] && !win_store(process, arg[4], 4u, needed))) {
            *result = 0xc0000005u;
            return XXEMUL_STATUS_OK;
        }
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "ZwQueryInformationProcess")) {
        win_api alias = *api;
        (void)win_copy(alias.name, sizeof(alias.name), "NtQueryInformationProcess");
        return win_call(process, &alias, arg, result);
    }
    if (strcmp(name, "NtQueryInformationProcess") == 0) {
        win_handle *handle;
        win_child_process *child;
        uint32_t information_class = (uint32_t)arg[1];
        *result = UINT32_C(0xc0000002); /* STATUS_NOT_IMPLEMENTED */
        if (information_class == 0u) {
            xxemul_windows *target = process;
            uint8_t bytes[48] = {0};
            uint32_t needed = word_size == 8u ? 48u : 24u;
            handle = win_handle_at(process, arg[0]);
            child = win_child_at(process, handle);
            if (!win_is_current_process_handle(process, arg[0], word_size)) {
                if (!handle || handle->kind != WIN_HANDLE_PROCESS || !child) {
                    *result = 0xc0000008u;
                    return XXEMUL_STATUS_OK;
                }
                target = child->emulator->windows;
            }
            if (arg[4] && !win_memory_span(process, arg[4], 4u)) {
                *result = 0xc0000005u;
                return XXEMUL_STATUS_OK;
            }
            if (arg[3] < needed) {
                if (arg[4]) (void)win_store(process, arg[4], 4u, needed);
                *result = 0xc0000004u;
                return XXEMUL_STATUS_OK;
            }
            if (!win_memory_span(process, arg[2], needed)) {
                *result = 0xc0000005u;
                return XXEMUL_STATUS_OK;
            }
            win_put32(bytes, target->process_terminated ? target->exit_code : 0x103u);
            if (word_size == 8u) {
                win_put64(bytes + 8u, target->runtime_base + 0x2000u);
                win_put64(bytes + 16u, target->process_affinity);
                win_put32(bytes + 24u, 8u);
                win_put64(bytes + 32u, target->process_id);
                win_put64(bytes + 40u, target->parent_process_id);
            } else {
                win_put32(bytes + 4u, (uint32_t)(target->runtime_base + 0x2000u));
                win_put32(bytes + 8u, (uint32_t)target->process_affinity);
                win_put32(bytes + 12u, 8u);
                win_put32(bytes + 16u, target->process_id);
                win_put32(bytes + 20u, target->parent_process_id);
            }
            if (!win_write(process, arg[2], bytes, needed) || (arg[4] && !win_store(process, arg[4], 4u, needed))) {
                *result = 0xc0000005u;
                return XXEMUL_STATUS_OK;
            }
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        if (information_class != 7u && information_class != 31u) return XXEMUL_STATUS_OK;
        uint32_t length = information_class == 7u ? word_size : 4u;
        handle = win_handle_at(process, arg[0]);
        child = win_child_at(process, handle);
        if (!win_is_current_process_handle(process, arg[0], word_size) && !(handle && handle->kind == WIN_HANDLE_PROCESS && child)) {
            *result = UINT32_C(0xc0000008);
            return XXEMUL_STATUS_OK; /* STATUS_INVALID_HANDLE */
        }
        if (arg[4] && !xxemul_windows_memory_access(process, arg[4], 4u, 1u, 0)) {
            *result = UINT32_C(0xc0000005);
            return XXEMUL_STATUS_OK; /* STATUS_ACCESS_VIOLATION */
        }
        if ((uint32_t)arg[3] != length) {
            if (arg[4]) (void)win_store(process, arg[4], 4u, length);
            *result = UINT32_C(0xc0000004);
            return XXEMUL_STATUS_OK; /* STATUS_INFO_LENGTH_MISMATCH */
        }
        if (!xxemul_windows_memory_access(process, arg[2], length, 1u, 0)) {
            *result = UINT32_C(0xc0000005);
            return XXEMUL_STATUS_OK;
        }
        /* ProcessDebugPort is null; ProcessDebugFlags reports the inverse of
         * NoDebugInherit, which is clear in this guest process model. */
        (void)win_store(process, arg[2], (uint8_t)length, information_class == 31u);
        if (arg[4]) (void)win_store(process, arg[4], 4u, length);
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateToolhelp32Snapshot") == 0) {
        *result = win_toolhelp_create(process, (uint32_t)arg[0], (uint32_t)arg[1]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "Process32First") == 0 || strcmp(name, "Process32FirstW") == 0 || strcmp(name, "Process32Next") == 0 || strcmp(name, "Process32NextW") == 0)
        return win_toolhelp_process_entry(process, arg, win_suffix(name, "W"), win_prefix(name, "Process32First"), result);
    if (strcmp(name, "FindWindowA") == 0 || strcmp(name, "FindWindowW") == 0) return win_gui_find_window(process, arg, win_suffix(name, "W"), result);
    {
        xxemul_status dialog_status;
        if (win_dialog_api(process, name, arg, result, &dialog_status)) return dialog_status;
    }
    if (strcmp(name, "EndDialog") == 0) {
        size_t i;
        win_gui_object *dialog = win_hwnd_at(process, arg[0]);
        if (!dialog || dialog->kind != WIN_GUI_DIALOG) {
            process->last_error = 1400u;
            return XXEMUL_STATUS_OK;
        }
        dialog->dialog_result = arg[1];
        dialog->dialog_ended = 1;
        dialog->visible = 0;
        dialog->style &= ~UINT32_C(0x10000000);
        for (i = 0; i < WIN_GUI_DIALOGS; i++) {
            win_dialog_frame *frame = &process->dialogs[i];
            if (frame->active && frame->handle == arg[0] && frame->root_generation == dialog->generation && !frame->modeless) {
                win_handle *event = win_handle_at(process, frame->event);
                if (!frame->ended) {
                    frame->ended = 1;
                    frame->result = arg[1];
                    if (event) event->signaled = 1;
                }
            }
        }
        (void)win_window_post(process, arg[0], 0, 0, 0);
        *result = 1;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetDialogBaseUnits") == 0) {
        *result = (WIN_DIALOG_BASE_Y << 16u) | WIN_DIALOG_BASE_X;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetDlgCtrlID") == 0) {
        const win_gui_object *control = win_hwnd_at(process, arg[0]);
        if (control) *result = control->id;
        else process->last_error = 1400u; /* ERROR_INVALID_WINDOW_HANDLE */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetDlgItem") == 0) {
        win_gui_object *parent = win_gui_at(process, arg[0]);
        if (!parent || (parent->kind != WIN_GUI_DIALOG && parent->kind != WIN_GUI_CONTROL && parent->kind != WIN_GUI_WINDOW)) {
            process->last_error = 1400u;
            return XXEMUL_STATUS_OK;
        }
        *result = win_gui_child(process, arg[0], (uint32_t)arg[1]);
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetDlgItemInt")) {
        const win_gui_object *control = win_gui_at(process, win_gui_child(process, arg[0], (uint32_t)arg[1]));
        const uint16_t *text = control ? control->text : NULL;
        uint32_t number = 0u;
        int translated = 0;
        if (text) {
            while (*text == ' ' || (*text >= '\t' && *text <= '\r')) ++text;
            int negative = *text == '-';
            if (*text == '+' || (negative && arg[3])) ++text;
            uint32_t limit = arg[3] ? (negative ? UINT32_C(2147483648) : INT32_MAX) : UINT32_MAX;
            translated = *text >= '0' && *text <= '9';
            while (*text >= '0' && *text <= '9') {
                uint32_t digit = (uint32_t)(*text++ - '0');
                if (number > (limit - digit) / 10u) { translated = 0; break; }
                number = number * 10u + digit;
            }
            if (translated) *result = negative ? 0u - number : number;
        }
        if (arg[2] && !win_store(process, arg[2], 4u, (unsigned)translated)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetWindowTextA") == 0 || strcmp(name, "SetWindowTextW") == 0 || strcmp(name, "SetDlgItemTextA") == 0 || strcmp(name, "SetDlgItemTextW") == 0) {
        uint64_t handle = win_prefix(name, "SetDlg") ? win_gui_child(process, arg[0], (uint32_t)arg[1]) : arg[0];
        uint64_t source = win_prefix(name, "SetDlg") ? arg[2] : arg[1];
        return win_gui_message(process, handle, 0xcu, 0u, source, win_suffix(name, "W"), result);
    }
    if (win_equal(name, "GetWindowTextLengthA") || win_equal(name, "GetWindowTextLengthW"))
        return win_gui_message(process, arg[0], 0x0eu, 0u, 0u, win_suffix(name, "W"), result);
    if (strcmp(name, "GetWindowTextA") == 0 || strcmp(name, "GetWindowTextW") == 0 || strcmp(name, "GetDlgItemTextA") == 0 || strcmp(name, "GetDlgItemTextW") == 0) {
        int child = win_prefix(name, "GetDlg");
        uint64_t handle = child ? win_gui_child(process, arg[0], (uint32_t)arg[1]) : arg[0];
        return win_gui_message(process, handle, 0xdu, child ? arg[3] : arg[2], child ? arg[2] : arg[1], win_suffix(name, "W"), result);
    }
    if (strcmp(name, "SendMessageA") == 0 || strcmp(name, "SendMessageW") == 0)
        return win_gui_message(process, arg[0], (uint32_t)arg[1], arg[2], arg[3], win_suffix(name, "W"), result);
    if (strcmp(name, "SendDlgItemMessageA") == 0 || strcmp(name, "SendDlgItemMessageW") == 0)
        return win_gui_message(process, win_gui_child(process, arg[0], (uint32_t)arg[1]), (uint32_t)arg[2], arg[3], arg[4], win_suffix(name, "W"), result);
    if (win_equal(name, "CreateFontA") || win_equal(name, "CreateFontW") ||
        win_equal(name, "CreateFontIndirectA") || win_equal(name, "CreateFontIndirectW")) {
        uint8_t bytes[92] = {0};
        unsigned i;
        uint64_t font;
        win_gui_object *object;
        int wide = win_suffix(name, "W");
        if (win_prefix(name, "CreateFontIndirect")) {
            if (!win_read(process, arg[0], bytes, wide ? 92u : 60u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            uint8_t width = wide ? 2u : 1u;
            /* Build the same LOGFONT layout used by CreateFontIndirect. */
            for (i = 0u; i < 5u; ++i) win_put32(bytes + i * 4u, (uint32_t)arg[i]);
            for (i = 0u; i < 8u; ++i) bytes[20u + i] = (uint8_t)arg[5u + i];
            if (arg[13]) {
                for (i = 0u; i < 31u; ++i) {
                    uint64_t character;
                    if (!win_load(process, arg[13] + i * width, width, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
                    if (!character) break;
                    bytes[28u + i * width] = (uint8_t)character;
                    if (wide) bytes[29u + i * width] = (uint8_t)(character >> 8u);
                }
            }
        }
        font = win_gui_new(process, WIN_GUI_FONT, 0u);
        if (!font) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        object = win_gui_at(process, font);
        memcpy(object->logfont, bytes, 28u);
        for (i = 0u; i < 32u; ++i) {
            uint16_t ch = wide ? (uint16_t)(bytes[28u + i * 2u] | ((uint16_t)bytes[29u + i * 2u] << 8u)) : win_reg_ansi(bytes[28u + i]);
            object->text[i] = ch;
            object->logfont[28u + i] = win_reg_unansi(ch);
        }
        *result = font;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetObjectA") == 0 || strcmp(name, "GetObjectW") == 0) {
        win_gui_object *object = win_gui_at(process, arg[0]);
        uint8_t bytes[92];
        unsigned i;
        int wide = win_suffix(name, "W");
        unsigned amount = wide ? 92u : 60u;
        if (!object || object->kind != WIN_GUI_FONT) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[2]) {
            *result = amount;
            return XXEMUL_STATUS_OK;
        }
        if ((int32_t)arg[1] < (int32_t)amount) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        memcpy(bytes, object->logfont, 28u);
        for (i = 0u; i < 32u; ++i) {
            uint16_t ch = object->text[i] ? object->text[i] : win_reg_ansi(object->logfont[28u + i]);
            if (wide) {
                bytes[28u + i * 2u] = (uint8_t)ch;
                bytes[29u + i * 2u] = (uint8_t)(ch >> 8u);
            } else bytes[28u + i] = win_reg_unansi(ch);
        }
        if (!win_write(process, arg[2], bytes, amount)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = amount;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DeleteObject") == 0) {
        win_gui_object *object = win_gui_at(process, arg[0]);
        if (object && object->kind == WIN_GUI_FONT) {
            memset(object, 0, sizeof(*object));
            *result = 1u;
        } else process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "comctl32.dll")) {
        xxemul_status image_list_status = XXEMUL_STATUS_OK;
        if (win_image_list_call(process, name, arg, result, &image_list_status)) return image_list_status;
    }
    if (strcmp(name, "InitCommonControls") == 0) {
        process->gui_common_controls |= 0xffu; /* ICC_WIN95_CLASSES */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "InitCommonControlsEx") == 0) {
        uint64_t amount, classes;
        if (!win_load(process, arg[0], 4u, &amount) || !win_load(process, arg[0] + 4u, 4u, &classes)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (amount != 8u || classes & ~UINT64_C(0xffff)) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        process->gui_common_controls |= (uint32_t)classes;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "LoadCursorA") || win_equal(name, "LoadCursorW")) {
        const uint64_t id = arg[1];
        const int standard = (id >= 32512u && id <= 32516u) || (id >= 32640u && id <= 32646u) ||
                             (id >= 32648u && id <= 32651u) || id == 32671u || id == 32672u;
        if (arg[0] || !standard) {
            process->last_error = 1814u; /* ERROR_RESOURCE_NAME_NOT_FOUND */
            return XXEMUL_STATUS_OK;
        }
        for (size_t slot = 0u; slot < WIN_GUI_OBJECTS; ++slot) {
            const win_gui_object *object = &process->gui_objects[slot];
            if (object->active && object->kind == WIN_GUI_CURSOR && object->id == id) {
                *result = UINT64_C(0x10000) + slot;
                return XXEMUL_STATUS_OK;
            }
        }
        *result = win_gui_new(process, WIN_GUI_CURSOR, 0u);
        if (*result) win_gui_at(process, *result)->id = (uint32_t)id;
        else process->last_error = 8u; /* ERROR_NOT_ENOUGH_MEMORY */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetCursor") || win_equal(name, "SetCursor")) {
        win_thread_context *thread = &process->threads[process->thread_current];
        if (win_equal(name, "SetCursor")) {
            const win_gui_object *cursor = win_gui_at(process, arg[0]);
            if (arg[0] && (!cursor || cursor->kind != WIN_GUI_CURSOR)) {
                process->last_error = 1402u; /* ERROR_INVALID_CURSOR_HANDLE */
                return XXEMUL_STATUS_OK;
            }
            *result = thread->cursor;
            thread->cursor = arg[0];
        } else *result = thread->cursor;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LoadIconA") == 0 || strcmp(name, "LoadIconW") == 0) {
        uint64_t group, kind, count, id, image, handle;
        uint32_t group_size, image_size;
        win_gui_object *object;
        if (!arg[0]) {
            size_t slot;
            if (arg[1] < 32512u || arg[1] > 32518u) {
                process->last_error = 1814u;
                return XXEMUL_STATUS_OK;
            }
            /* LoadIcon uses shared resources. The headless profile stores the
             * canonical system identifier and logical96-DPI32px dimensions;
             * it does not claim to rasterize the platform artwork. */
            for (slot = 0u; slot < WIN_GUI_OBJECTS; slot++) {
                object = &process->gui_objects[slot];
                if (object->active && object->kind == WIN_GUI_ICON && !object->instance && !object->resource && object->id == (uint32_t)arg[1]) {
                    *result = 0x10000u + slot;
                    return XXEMUL_STATUS_OK;
                }
            }
            handle = win_gui_new(process, WIN_GUI_ICON, 0u);
            if (!handle) {
                process->last_error = 8u;
                return XXEMUL_STATUS_OK;
            }
            object = win_gui_at(process, handle);
            object->id = (uint32_t)arg[1];
            object->width = object->height = 32;
            object->style = 1u;
            *result = handle;
            return XXEMUL_STATUS_OK;
        }
        if (arg[0] != process->image_base) {
            process->last_error = 1812u;
            return XXEMUL_STATUS_OK;
        }
        {
            win_resource_key type_key, name_key;
            win_resource_image resource_image;
            uint32_t resource_entry;
            unsigned selected = 0u, i;
            uint64_t w, h;
            memset(&type_key, 0, sizeof(type_key));
            type_key.id = 14u;
            if (!win_resource_key_read(process, arg[1], win_suffix(name, "W"), &name_key)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!win_resource_lookup(process, arg[0], &type_key, &name_key, 0, 0u, &resource_image, &resource_entry, &group, &group_size) || group_size < 20u ||
                !win_load(process, group + 2u, 2u, &kind) || kind != 1u || !win_load(process, group + 4u, 2u, &count) || !count || count > 32u ||
                group_size < 6u + count * 14u) {
                process->last_error = 1814u;
                return XXEMUL_STATUS_OK;
            }
            /* The headless profile uses32px icons at96DPI. Prefer an exact
             *32px resource; retain the first image as bounded fallback. */
            for (i = 0u; i < (unsigned)count; i++) {
                if (!win_load(process, group + 6u + i * 14u, 1u, &w) || !win_load(process, group + 7u + i * 14u, 1u, &h)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (w == 32u && h == 32u) {
                    selected = i;
                    break;
                }
            }
            if (!win_load(process, group + 18u + selected * 14u, 2u, &id) || !win_gui_resource(process, 3u, (unsigned)id, &image, &image_size)) {
                process->last_error = 1814u;
                return XXEMUL_STATUS_OK;
            }
            for (i = 0u; i < WIN_GUI_OBJECTS; i++) {
                object = &process->gui_objects[i];
                if (object->active && object->kind == WIN_GUI_ICON && object->instance == arg[0] && object->resource == image) {
                    *result = 0x10000u + i;
                    return XXEMUL_STATUS_OK;
                }
            }
            handle = win_gui_new(process, WIN_GUI_ICON, 0u);
            if (!handle) {
                process->last_error = 8u;
                return XXEMUL_STATUS_OK;
            }
            object = win_gui_at(process, handle);
            object->resource = image;
            object->resource_size = image_size;
            object->instance = arg[0];
            object->style = 1u;
            if (!win_load(process, group + 6u + selected * 14u, 1u, &w) || !win_load(process, group + 7u + selected * 14u, 1u, &h)) {
                memset(object, 0, sizeof(*object));
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            object->width = w ? (int32_t)w : 256;
            object->height = h ? (int32_t)h : 256;
            *result = handle;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "VirtualFreeEx") == 0 || strcmp(name, "VirtualProtectEx") == 0 || strcmp(name, "VirtualAllocEx") == 0 || strcmp(name, "VirtualQueryEx") == 0) {
        win_api alias = *api;
        const char *plain = strcmp(name, "VirtualFreeEx") == 0      ? "VirtualFree"
                            : strcmp(name, "VirtualProtectEx") == 0 ? "VirtualProtect"
                            : strcmp(name, "VirtualQueryEx") == 0   ? "VirtualQuery"
                                                                    : "VirtualAlloc";
        if (!win_is_current_process_handle(process, arg[0], word_size)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        snprintf(alias.name, sizeof(alias.name), "%s", plain);
        return win_call(process, &alias, arg + 1u, result);
    }
    if (strcmp(name, "NtSetInformationThread") == 0 || strcmp(name, "ZwSetInformationThread") == 0) return XXEMUL_STATUS_OK;
    if (strcmp(name, "GetKeyboardType") == 0) {
        *result = arg[0] == 0u ? 4u : arg[0] == 2u ? 12u : 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetExitCodeThread") == 0) {
        win_handle *thread = win_handle_at(process, arg[0]);
        win_child_process *child = win_child_at(process, thread);
        uint32_t code = child ? (!child->emulator->windows->threads[0].active ? child->emulator->windows->threads[0].exit_code : 259u)
                              : (thread && thread->kind == WIN_HANDLE_THREAD && thread->thread_finished ? thread->thread_exit : 259u);
        if (child && thread->kind == WIN_HANDLE_THREAD) {
            if (!arg[1] || !win_memory_span(process, arg[1], 4u)) {
                process->last_error = 998u;
                return XXEMUL_STATUS_OK;
            }
            (void)win_store(process, arg[1], 4u, code);
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_is_current_thread_handle(process, arg[0], word_size) || !arg[1]) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[1], 4u, code)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ResumeThread") == 0 || strcmp(name, "SuspendThread") == 0) {
        win_handle *handle = win_handle_at(process, arg[0]);
        win_thread_context *thread;
        win_child_process *child = win_child_at(process, handle);
        *result = UINT32_MAX;
        if (child && handle->kind == WIN_HANDLE_THREAD) {
            win_thread_context *primary = &child->emulator->windows->threads[0];
            *result = primary->active ? primary->suspended : 0u;
            if (primary->active) {
                if (win_equal(name, "ResumeThread")) {
                    if (primary->suspended) --primary->suspended;
                } else if (primary->suspended < 0x7fffffffu) ++primary->suspended;
                else {
                    *result = UINT32_MAX;
                    process->last_error = 87u;
                }
            }
            child->suspended = primary->suspended;
            return XXEMUL_STATUS_OK;
        }
        if (!handle || handle->kind != WIN_HANDLE_THREAD || !handle->thread_start) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (handle->thread_finished) {
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        thread = &process->threads[handle->thread_slot];
        *result = thread->suspended;
        if (strcmp(name, "ResumeThread") == 0) {
            if (thread->suspended) --thread->suspended;
        } else if (thread->suspended < 0x7fffffffu) ++thread->suspended;
        else {
            *result = UINT32_MAX;
            process->last_error = 87u;
        }
        return XXEMUL_STATUS_OK;
    }

    if (win_equal(api->module, "shell32.dll") && win_equal(name, "DragAcceptFiles")) {
        win_gui_object *window = win_hwnd_at(process, arg[0]);
        if (window) {
            if (arg[1]) window->ex_style |= 0x10u; /* WS_EX_ACCEPTFILES */
            else window->ex_style &= ~UINT32_C(0x10);
        }
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "shell32.dll") && (win_equal(name, "Shell_NotifyIconA") || win_equal(name, "Shell_NotifyIconW"))) {
        uint64_t size, window, id, fields, callback, icon;
        uint64_t data = arg[1];
        uint32_t hwnd_offset = word_size == 8u ? 8u : 4u;
        uint32_t id_offset = hwnd_offset + word_size;
        uint32_t icon_offset = word_size == 8u ? 32u : 20u;
        if (!data || !win_load(process, data, 4u, &size) || size < icon_offset + word_size || size > 4096u ||
            data > UINT64_MAX - size || !win_load(process, data + hwnd_offset, word_size, &window) ||
            !win_load(process, data + id_offset, 4u, &id) || !win_load(process, data + id_offset + 4u, 4u, &fields) ||
            !win_load(process, data + id_offset + 8u, 4u, &callback) || !win_load(process, data + icon_offset, word_size, &icon) ||
            !win_hwnd_at(process, window)) return XXEMUL_STATUS_OK;

        win_gui_object *notification = NULL;
        for (size_t i = 0u; i < WIN_GUI_OBJECTS; ++i) {
            win_gui_object *object = &process->gui_objects[i];
            if (object->active && object->kind == WIN_GUI_NOTIFICATION_ICON && object->parent == window && object->id == id) {
                notification = object;
                break;
            }
        }
        if (arg[0] == 0u && !notification) {
            notification = win_gui_at(process, win_gui_new(process, WIN_GUI_NOTIFICATION_ICON, window));
            if (notification) notification->id = (uint32_t)id;
        }
        if (!notification) return XXEMUL_STATUS_OK;
        if (arg[0] == 0u || arg[0] == 1u) {
            if (fields & 1u) notification->resource = callback;
            if (fields & 2u) notification->icon[0] = icon;
        } else if (arg[0] == 2u) memset(notification, 0, sizeof(*notification));
        else return XXEMUL_STATUS_OK;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ShellExecuteExA") == 0)
        return win_shell_execute_ex_a(process, arg[0], result);
    if (strcmp(name, "ShellExecuteA") == 0) {
        *result = 33u; /* bounded headless shell model; no host process */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LoadLibraryA") == 0 || strcmp(name, "LoadLibraryW") == 0 || strcmp(name, "LoadLibraryExA") == 0 || strcmp(name, "LoadLibraryExW") == 0 ||
        strcmp(name, "GetModuleHandleA") == 0 || strcmp(name, "GetModuleHandleW") == 0) {
        win_module *module;
        int loading = name[0] == 'L';
        uint32_t flags = 0u;
        if (!arg[0] && !loading) {
            *result = process->image_base;
            return XXEMUL_STATUS_OK;
        }
        if (!win_guest_string(process, arg[0], text, sizeof(text), win_suffix(name, "W"))) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!loading && win_main_program_name(process, text)) {
            *result = process->image_base;
            return XXEMUL_STATUS_OK;
        }
        module = win_find_module(process, text, 0);
        if (!loading) {
            if (module) *result = module->base;
            else process->last_error = 126u;
            return XXEMUL_STATUS_OK;
        }
        if (win_prefix(name, "LoadLibraryEx")) {
            if (arg[1]) {
                process->last_error = 87u;
                return XXEMUL_STATUS_OK;
            }
            flags = (uint32_t)arg[2];
        }
        if (module && !module->real) {
            /* Synthetic in-memory module: search-path flags (e.g. the Delphi
             * RTL's LOAD_WITH_ALTERED_SEARCH_PATH) have no meaning here;
             * accept and ignore them instead of failing the load. */
            *result = module->base;
            return XXEMUL_STATUS_OK;
        }
        if (module && module->primary && !strpbrk(text, "/\\")) {
            if (flags) {
                process->last_error = 120u;
                return XXEMUL_STATUS_OK;
            }
            *result = module->base;
            return XXEMUL_STATUS_OK;
        }
        *result = win_dll_load(process, text, flags);
        /* Synthetic modules have no host file: route both "not found" (126)
         * and "flags not supported" (120) into the synthetic catalogue. */
        if (!*result && (process->last_error == 126u || process->last_error == 120u) && win_loadable_module(process, text)) *result = win_module_handle(process, text);
        if (*result) {
            module = win_dll_at(process, *result);
            if (module && module->real && !module->initialized) {
                process->dll_pending = (size_t)(module - process->modules) + 1u;
                process->dll_pending_unload = 0u;
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FreeLibrary") == 0) {
        win_module *module = win_dll_at(process, arg[0]);
        if (!module || (!module->references && module->real)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!module->real) {
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        if (module->initializing || win_dll_module_notifying(process, (size_t)(module - process->modules))) {
            process->last_error = 170u;
            return XXEMUL_STATUS_OK;
        }
        if (module->references == 1u) {
            process->dll_pending = (size_t)(module - process->modules) + 1u;
            process->dll_pending_unload = 1u;
        } else if (module->references != UINT32_MAX) --module->references;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetModuleHandleExW") == 0 || strcmp(name, "GetModuleHandleExA") == 0) {
        uint32_t flags = (uint32_t)arg[0];
        uint64_t handle = 0u;
        win_module *module = NULL;
        size_t index;
        if (!arg[2] || !win_memory_span(process, arg[2], word_size)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        (void)win_store(process, arg[2], word_size, 0u);
        if ((flags & ~7u) || ((flags & 3u) == 3u)) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        if (flags & 4u) {
            uint64_t address = arg[1];
            if (address >= process->image_base && address - process->image_base < process->image_size) handle = process->image_base;
            else {
                for (index = 0u; index < process->module_count; ++index) {
                    win_module *candidate = &process->modules[index];
                    uint64_t size = candidate->real ? candidate->image_size : WIN_MODULE_STRIDE;
                    if (!candidate->real && process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u &&
                        win_equal(candidate->name, "kernel32.dll"))
                        size = WIN_MODULE_STRIDE * 2u;
                    if (candidate->live && address >= candidate->base && address - candidate->base < size) {
                        module = candidate;
                        break;
                    }
                }
            }
        } else if (!arg[1]) handle = process->image_base;
        else {
            if (!win_guest_string(process, arg[1], text, sizeof(text), win_suffix(name, "W"))) {
                process->last_error = 998u;
                return XXEMUL_STATUS_OK;
            }
            if (win_main_program_name(process, text)) handle = process->image_base;
            else if (!strchr(text, '/') && !strchr(text, '\\')) module = win_find_module(process, text, 0);
            else {
                char host[2048];
                if (win_guest_path(process, text, host, sizeof(host)))
                    for (index = 0u; index < process->module_count; ++index) {
                        win_module *candidate = &process->modules[index];
                        if (candidate->live && candidate->real && win_equal(candidate->file_path, host)) {
                            module = candidate;
                            break;
                        }
                    }
                if (!module && (win_prefix(text, "C:\\Windows\\System32\\") || win_prefix(text, "C:/Windows/System32/"))) {
                    win_module *candidate = win_find_module(process, text, 0);
                    if (candidate && !candidate->real) module = candidate;
                }
            }
        }
        if (module) {
            if (module->real && !(flags & 2u)) {
                if (!module->references) {
                    process->last_error = 1115u;
                    return XXEMUL_STATUS_OK;
                }
                if (flags & 1u) module->references = UINT32_MAX;
                else if (module->references != UINT32_MAX) {
                    if (module->references == UINT32_MAX - 1u) {
                        process->last_error = 8u;
                        return XXEMUL_STATUS_OK;
                    }
                    ++module->references;
                }
            }
            handle = module->base;
        }
        if (!handle) {
            process->last_error = 126u;
            return XXEMUL_STATUS_OK;
        }
        (void)win_store(process, arg[2], word_size, handle);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetProcAddress") == 0) {
        win_module *real_module = win_dll_at(process, arg[0]);
        const char *module = win_module_name(process, arg[0]);
        if (real_module && real_module->real) {
            /* Keep the modeled-service text/profile limits unchanged. */
            char native_name[4097];
            if (arg[1] < 0x10000u) snprintf(native_name, sizeof(native_name), "#%u", (unsigned)arg[1]);
            else if (!win_guest_string(process, arg[1], native_name, sizeof(native_name), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = win_dll_export(process, real_module, native_name, 0u, arg[1] < 0x10000u);
            if (!*result) process->last_error = 127u;
            return XXEMUL_STATUS_OK;
        }
        if (module != NULL && arg[1] >= 0x10000u) {
            if (!win_guest_string(process, arg[1], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (text[0] == '\0' || win_suffix(text, ".dll") || win_suffix(text, ".exe") ||
                win_missing_unsuffixed_export(module, text)) {
                process->last_error = 127u;
                return XXEMUL_STATUS_OK;
            }
        }
        if (module != NULL && arg[1] >= 0x10000u) {
            /* A name pointer inside the queried synthetic module's own image
             * (classic GetProcAddress(h, (LPCSTR)h) fingerprint probe) reads
             * the MZ header on real Windows and resolves to nothing. */
            win_module *self_module = win_find_module(process, module, 0);
            if (self_module && !self_module->real && arg[1] >= self_module->base &&
                arg[1] < self_module->base + 0x1000u) {
                process->last_error = 127u;
                return XXEMUL_STATUS_OK;
            }
        }
        if (module != NULL && win_explicit_module(module)) {
            if (arg[1] < 0x10000u) *result = win_resolve_ordinal(process, module, (uint16_t)arg[1]);
            else {
                *result = win_resolve(process, module, text);
            }
            if (!*result) process->last_error = 127u;
            return XXEMUL_STATUS_OK;
        }
        if (module != NULL && arg[1] >= 0x10000u) {
            size_t export_index;
            int available;
            /* Lazy thunks permit importing APIs that the guest never calls.
             * An executed unsupported API is reported by the dispatcher.
             * CRT modules must still reject Windows-only function names. */
            available = !win_equal(module, "msvcrt.dll") && !win_equal(module, "ucrtbase.dll") && !win_prefix(module, "api-ms-win-crt-");
            if (win_find_module(process, module, 1) != NULL) {
                for (export_index = 0u; export_index < process->api_count; ++export_index)
                    if (win_equal(process->apis[export_index].module, module) && strcmp(process->apis[export_index].name, text) == 0) available = 1;
                if (win_crt_api(text) && win_export_for_module(module, text)) available = 1;
                if (available) *result = win_resolve(process, module, text);
            }
        }
        if (module != NULL && arg[1] < 0x10000u && win_equal(module, "oleaut32.dll")) {
            const char *ordinal_name = win_oleaut32_ordinal_name((uint16_t)arg[1]);
            if (ordinal_name != NULL) *result = win_resolve(process, module, ordinal_name);
        }
        if (module != NULL && *result == 0 && arg[1] > 0 && arg[1] < 0x10000u && win_ordinal_export_module(module)) {
            /* Libraries that genuinely export by ordinal (MFC42 is the
             * canonical one) resolve unknown ordinals to a lazy thunk, same
             * standing as unknown names: their runtime ordinal importers
             * store the address straight into an IAT and call it (UPX Lock
             * 1.0 exits when its MFC42!#2976 import comes back NULL). Generic
             * modeled DLLs keep returning NULL - they have no ordinal table. */
            if (win_find_module(process, module, 1) != NULL) {
                char ordinal_label[16];
                snprintf(ordinal_label, sizeof(ordinal_label), "#%u", (unsigned)(uint16_t)arg[1]);
                *result = win_resolve(process, module, ordinal_label);
            }
        }
        if (*result == 0) process->last_error = 127u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetPrivateProfileIntA") || win_equal(name, "GetPrivateProfileIntW"))
        return win_private_profile(process, arg, 1, 0, win_equal(name, "GetPrivateProfileIntW"), NULL, result);
    if (win_equal(name, "GetPrivateProfileStringA") || win_equal(name, "GetPrivateProfileStringW"))
        return win_private_profile(process, arg, 0, 0, win_suffix(name, "W"), NULL, result);
    if (win_equal(name, "GetProfileStringA") || win_equal(name, "GetProfileStringW"))
        return win_private_profile(process, arg, 0, 0, win_suffix(name, "W"), "C:\\Windows\\win.ini", result);
    if (win_equal(name, "GetPrivateProfileSectionNamesA") || win_equal(name, "GetPrivateProfileSectionNamesW")) {
        uint64_t profile[] = {0u, 0u, 0u, arg[0], arg[1], arg[2]};
        return win_private_profile(process, profile, 0, 0, win_suffix(name, "W"), NULL, result);
    }
    if (win_equal(name, "GetPrivateProfileSectionA") || win_equal(name, "GetPrivateProfileSectionW")) {
        if (!arg[0]) return XXEMUL_STATUS_OK;
        uint64_t profile[] = {arg[0], 0u, 0u, arg[1], arg[2], arg[3]};
        return win_private_profile(process, profile, 0, 1, win_suffix(name, "W"), NULL, result);
    }
    if (win_equal(name, "WritePrivateProfileStringA") || win_equal(name, "WritePrivateProfileStringW"))
        return win_private_profile_write(process, arg, win_suffix(name, "W"), result);
    if (strcmp(name, "_except_handler3") == 0) {
        /* Its export is required during genuine producer import bootstrap.
         * The CRT scope-table interpreter is not yet modeled. An actual
         * exception call must remain explicit, never a fabricated disposition. */
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "_isnan") == 0 || strcmp(name, "_control87") == 0 || strcmp(name, "_clearfp") == 0 ||
        strcmp(name, "_CIpow") == 0 || strcmp(name, "ldexp") == 0 ||
        strcmp(name, "floor") == 0 || strcmp(name, "_ftol") == 0)
        return win_crt_fp_call(process, name, arg, result);
    if (strcmp(name, "_controlfp") == 0) {
        uint16_t raw = process->emulator->x87_control;
        uint32_t current = ((raw & 1u) ? 0x10u : 0u) | ((raw & 2u) ? 0x80000u : 0u) | ((raw & 4u) ? 8u : 0u) | ((raw & 8u) ? 4u : 0u) | ((raw & 16u) ? 2u : 0u) |
                           ((raw & 32u) ? 1u : 0u) | ((uint32_t)(raw & 0xc00u) >> 2u) | ((raw & 0x1000u) ? 0x40000u : 0u);
        uint32_t precision = (raw >> 8u) & 3u;
        uint32_t mask = (uint32_t)arg[1] & 0x7031fu;
        uint32_t updated;
        /* x64 _controlfp controls MXCSR. There is no MXCSR model here. */
        if (word_size != 4u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        current |= precision == 0u ? 0x20000u : precision == 2u ? 0x10000u : 0u;
        updated = (current & ~mask) | ((uint32_t)arg[0] & mask);
        precision = updated & 0x30000u;
        if (precision == 0x30000u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        raw = (uint16_t)((raw & ~UINT16_C(0x1f3d)) | ((updated & 0x10u) ? 1u : 0u) | ((updated & 8u) ? 4u : 0u) | ((updated & 4u) ? 8u : 0u) |
                         ((updated & 2u) ? 16u : 0u) | ((updated & 1u) ? 32u : 0u) | ((updated & 0x300u) << 2u) | ((updated & 0x40000u) ? 0x1000u : 0u) |
                         (precision == 0u         ? 0x300u
                          : precision == 0x10000u ? 0x200u
                                                  : 0u));
        process->emulator->x87_control = raw;
        *result = updated;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FindFirstFileA") == 0 || strcmp(name, "FindFirstFileW") == 0 || strcmp(name, "FindFirstFileExW") == 0)
        return win_find_first(process, arg, win_suffix(name, "W"), strcmp(name, "FindFirstFileExW") == 0, result);
    if (strcmp(name, "FindNextFileA") == 0 || strcmp(name, "FindNextFileW") == 0) return win_find_next(process, arg, win_suffix(name, "W"), result);
    if (strcmp(name, "FindClose") == 0) {
        win_handle *handle = win_handle_at(process, arg[0]);
        if (!handle || handle->kind != WIN_HANDLE_FIND) process->last_error = 6u;
        else *result = win_close_handle(process, arg[0]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "OpenFile") == 0) return win_open_file_legacy(process, arg, result);
    if (strcmp(name, "_lopen") == 0) return win_legacy_open(process, arg, result);
    if (strcmp(name, "_lread") == 0) return win_legacy_read(process, arg, result);
    if (strcmp(name, "_hread") == 0) {
        if ((int32_t)arg[2] >= 0) return win_legacy_read(process, arg, result);
        process->last_error = 87u;
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_llseek") == 0) {
        win_handle *handle = win_handle_at(process, arg[0]);
        int64_t position;
        *result = UINT32_MAX;
        if (!handle || handle->kind != WIN_HANDLE_FILE || !handle->io) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[2] > 2u) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        position = xx_io_seek64(handle->io, (int32_t)arg[1], (int)arg[2]) == 0 ? xx_io_tell(handle->io) : -1;
        if (position < 0 || position > INT32_MAX) process->last_error = 87u;
        else *result = (uint32_t)position;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_lclose") == 0) {
        win_handle *handle = win_handle_at(process, arg[0]);
        *result = UINT32_MAX;
        if (!handle || handle->kind != WIN_HANDLE_FILE || !handle->io) process->last_error = 6u;
        else if (win_close_handle(process, arg[0])) *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_lcreat") == 0) return win_legacy_create(process, arg, result);
    if (strcmp(name, "_lwrite") == 0) return win_legacy_write(process, arg, result);
    if (strcmp(name, "_hwrite") == 0) {
        if ((int32_t)arg[2] >= 0) return win_legacy_write(process, arg, result);
        process->last_error = 87u;
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetLocaleInfoA") == 0 || strcmp(name, "GetLocaleInfoW") == 0) return win_locale_info(process, arg, win_suffix(name, "W"), result);
    if (win_equal(name, "EnumSystemLocalesW")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_equal(name, "IsValidLocale")) {
        uint32_t locale = (uint32_t)arg[0], flags = (uint32_t)arg[1];
        *result = flags <= 2u && (locale == WIN_DEFAULT_LANGID || locale == 0x007fu);
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetThreadPreferredUILanguages")) return win_thread_preferred_ui_languages(process, arg, result);
    if (strcmp(name, "__getmainargs") == 0 || strcmp(name, "__GetMainArgs") == 0) {
        if (arg[0] == 0u || arg[1] == 0u || arg[2] == 0u) {
            process->last_error = 87u;
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[0], 4u, process->argc) || !win_store(process, arg[1], word_size, process->argv_address) ||
            !win_store(process, arg[2], word_size, process->envp_address))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__p___mb_cur_max") == 0) {
        *result = win_data_address(process, 2u);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__p__pctype") == 0) {
        *result = win_data_address(process, 7u);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__p___initenv") == 0) *result = win_data_address(process, 1u);
    else if (strcmp(name, "__p__acmdln") == 0) *result = process->runtime_base + WIN_CRT_DATA_OFFSET + 16u;
    else if (strcmp(name, "__p__commode") == 0) *result = process->runtime_base + WIN_CRT_DATA_OFFSET + 24u;
    else if (strcmp(name, "__p__fmode") == 0) *result = process->runtime_base + WIN_CRT_DATA_OFFSET + 28u;
    else if (strcmp(name, "__p___argc") == 0) *result = process->runtime_base + WIN_CRT_DATA_OFFSET + 40u;
    else if (strcmp(name, "__p___argv") == 0) *result = process->runtime_base + WIN_CRT_DATA_OFFSET + 48u;
    else if (strcmp(name, "__p__environ") == 0) *result = process->runtime_base + WIN_CRT_DATA_OFFSET;
    if (strcmp(name, "__p___initenv") == 0 || strcmp(name, "__p__acmdln") == 0 || strcmp(name, "__p__commode") == 0 || strcmp(name, "__p__fmode") == 0 ||
        strcmp(name, "__p___argc") == 0 || strcmp(name, "__p___argv") == 0 || strcmp(name, "__p__environ") == 0)
        return XXEMUL_STATUS_OK;
    if (strcmp(name, "__set_app_type") == 0 || strcmp(name, "_set_app_type") == 0) {
        process->app_type = (uint32_t)arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_set_invalid_parameter_handler") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_initialize_narrow_environment") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_configure_narrow_argv") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_crt_atexit") == 0 || strcmp(name, "atexit") == 0) {
        if (arg[0] != 0u && process->onexit_count < WIN_MAX_ONEXIT) {
            process->onexit_callbacks[process->onexit_count++] = arg[0];
        }
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_configthreadlocale") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_set_new_mode") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_lock_file") == 0 || strcmp(name, "_unlock_file") == 0) {
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__acrt_iob_func") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        *result = process->iob_address + arg[0] * stride;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "sscanf") == 0) return win_scan_sscanf(process, arg[0], arg[1], result);
    if (strcmp(name, "sprintf") == 0 || strcmp(name, "swprintf") == 0 || strcmp(name, "vsprintf") == 0 ||
        strcmp(name, "wsprintfA") == 0 || strcmp(name, "wsprintfW") == 0 ||
        strcmp(name, "wvsprintfA") == 0 || strcmp(name, "wvsprintfW") == 0) {
        int wide = win_suffix(name, "W") || win_equal(name, "swprintf");
        int valist = strcmp(name, "vsprintf") == 0 || win_prefix(name, "wvsprintf");
        win_format_args arguments = {valist ? arg[2] : 0u, 2u, !valist};
        /* wsprintfA/W and wvsprintfA/W write at most 1024 characters (bytes
         * or WCHARs) including the terminator: longer output is truncated to
         * 1023 + NUL and 1023 is returned. */
        int user = win_prefix(name, "w");
        size_t limit = user ? 1024u : WIN_MAX_IO;
        return win_format_result(process, arg[0], arg[1], wide, &arguments, limit, user, result);
    }
    if (strcmp(name, "printf") == 0 || strcmp(name, "fprintf") == 0) {
        int explicit_stream = strcmp(name, "fprintf") == 0;
        win_format_args arguments = {0u, explicit_stream ? 2u : 1u, 1};
        uint64_t stride = word_size == 8u ? 48u : 32u;
        return win_stdio_format(process, explicit_stream ? arg[0] : process->iob_address + stride, arg[explicit_stream ? 1u : 0u], &arguments, result);
    }
    if (strcmp(name, "__stdio_common_vfprintf") == 0) {
        return win_stdio_vfprintf(process, arg[1], arg[2], arg[4], result);
    }
    if (strcmp(name, "vfprintf") == 0) {
        return win_stdio_vfprintf(process, arg[0], arg[1], arg[2], result);
    }
    if (strcmp(name, "putc") == 0 || strcmp(name, "fputc") == 0) {
        return win_crt_fputc(process, (uint8_t)arg[0], arg[1], result);
    }
    if (strcmp(name, "_putw") == 0) {
        if (!arg[1]) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 22u);
        }
        for (unsigned i = 0u; i < 4u; ++i) {
            xxemul_status status = win_crt_fputc(process, (uint8_t)(arg[0] >> (i * 8u)), arg[1], result);
            if (status != XXEMUL_STATUS_OK || *result == UINT32_MAX) return status;
        }
        *result = (uint32_t)arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "perror") == 0) {
        char *msg = NULL;
        size_t mlen = 0;
        if (arg[0] != 0 && win_crt_read_string(process, arg[0], &msg, &mlen) == XXEMUL_STATUS_OK && msg != NULL) {
            fprintf(stderr, "%s: error\n", msg);
            free(msg);
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "strerror") == 0) {
        char *err_msg = strerror((int)arg[0]);
        if (err_msg == NULL) err_msg = "Unknown error";
        size_t elen = strlen(err_msg);
        uint64_t err_buf = process->runtime_base + WIN_CRT_DATA_OFFSET + 128u;
        win_write(process, err_buf, err_msg, elen + 1);
        *result = err_buf;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fopen") == 0 || strcmp(name, "_wfopen") == 0) {
        char fn[1024];
        char md[64];
        int w = strcmp(name, "_wfopen") == 0;
        int s1 = win_guest_string(process, arg[0], fn, sizeof(fn), w);
        int s2 = win_guest_string(process, arg[1], md, sizeof(md), w);
        if (!s1 || !s2) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        *result = win_crt_fopen(process, fn, md);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fclose") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[0];
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            if (fd >= 3u && process->crt_fd_handles[fd] != 0u) {
                win_close_handle(process, process->crt_fd_handles[fd]);
                process->crt_fd_handles[fd] = 0u;
                process->crt_fd_eof[fd] = 0;
            }
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fwrite") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[3];
        uint64_t total = arg[1] * arg[2];
        if (total == 0) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        if (stream == process->iob_address || stream == process->iob_address + stride || stream == process->iob_address + 2u * stride) {
            FILE *tgt = (stream == process->iob_address + 2u * stride) ? stderr : stdout;
            uint8_t buf[2048];
            uint64_t done = 0;
            while (done < total) {
                size_t chunk = (size_t)(total - done);
                if (chunk > sizeof(buf)) chunk = sizeof(buf);
                if (!win_read(process, arg[0] + done, buf, chunk)) break;
                if (process->emulator->output_callback != NULL) {
                    size_t k;
                    for (k = 0; k < chunk; ++k) process->emulator->output_callback(process->emulator->output_context, buf[k]);
                } else {
                    fwrite(buf, 1, chunk, tgt);
                }
                done += chunk;
            }
            if (process->emulator->output_callback == NULL) fflush(tgt);
            *result = arg[1] > 0 ? (done / arg[1]) : 0;
            return XXEMUL_STATUS_OK;
        } else {
            uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
            if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
                size_t fd = (size_t)(offset / stride);
                process->crt_fd_eof[fd] = 0;
                uint64_t handle = win_crt_handle(process, fd);
                xx_io_device *opened = win_handle_io(process, handle);
                if (opened != NULL) {
                    uint8_t buf[4096];
                    uint64_t done = 0;
                    while (done < total) {
                        size_t chunk = (size_t)(total - done);
                        if (chunk > sizeof(buf)) chunk = sizeof(buf);
                        if (!win_read(process, arg[0] + done, buf, chunk)) break;
                        xx_io_write(opened, buf, chunk);
                        done += chunk;
                    }
                    *result = arg[1] > 0 ? (done / arg[1]) : 0;
                    return XXEMUL_STATUS_OK;
                }
            }
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fread") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[3];
        uint64_t total = arg[1] * arg[2];
        if (total == 0) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            uint64_t handle = win_crt_handle(process, fd);
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened != NULL) {
                uint8_t buf[4096];
                uint64_t done = 0;
                while (done < total) {
                    size_t chunk = (size_t)(total - done);
                    if (chunk > sizeof(buf)) chunk = sizeof(buf);
                    int64_t r = xx_io_read(opened, buf, chunk);
                    if (r <= 0) {
                        process->crt_fd_eof[fd] = 1;
                        break;
                    }
                    if (!win_write(process, arg[0] + done, buf, (size_t)r)) break;
                    done += (size_t)r;
                    if ((size_t)r < chunk) {
                        process->crt_fd_eof[fd] = 1;
                        break;
                    }
                }
                *result = arg[1] > 0 ? (done / arg[1]) : 0;
                return XXEMUL_STATUS_OK;
            }
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fgetc") == 0 || strcmp(name, "getc") == 0 || strcmp(name, "getchar") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = strcmp(name, "getchar") == 0 ? process->iob_address : arg[0];
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            uint64_t handle = win_crt_handle(process, fd);
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened != NULL) {
                uint8_t b = 0;
                if (xx_io_read(opened, &b, 1) == 1) {
                    *result = (uint64_t)b;
                    return XXEMUL_STATUS_OK;
                }
                process->crt_fd_eof[fd] = 1;
            }
        }
        *result = UINT64_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fgets") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[2];
        int count = (int)arg[1];
        if (count <= 1 || arg[0] == 0) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            uint64_t handle = win_crt_handle(process, fd);
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened != NULL) {
                int i;
                for (i = 0; i < count - 1; ++i) {
                    uint8_t b = 0;
                    if (xx_io_read(opened, &b, 1) != 1) {
                        process->crt_fd_eof[fd] = 1;
                        if (i == 0) {
                            *result = 0;
                            return XXEMUL_STATUS_OK;
                        }
                        break;
                    }
                    win_store(process, arg[0] + (uint64_t)i, 1u, b);
                    if (b == '\n') {
                        i++;
                        break;
                    }
                }
                win_store(process, arg[0] + (uint64_t)i, 1u, 0);
                *result = arg[0];
                return XXEMUL_STATUS_OK;
            }
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "feof") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[0];
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            *result = (uint64_t)process->crt_fd_eof[fd];
            return XXEMUL_STATUS_OK;
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "clearerr") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[0];
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            process->crt_fd_eof[fd] = 0;
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ferror") == 0 || strcmp(name, "setvbuf") == 0) {
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ungetc") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[1];
        if ((int32_t)arg[0] == -1) {
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            uint64_t handle = win_crt_handle(process, fd);
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened != NULL) {
                if (xx_io_seek64(opened, -1, SEEK_CUR) == 0) {
                    process->crt_fd_eof[fd] = 0;
                    *result = (uint8_t)arg[0];
                    return XXEMUL_STATUS_OK;
                }
            }
        }
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_setmode") == 0) {
        *result = 0x8000; /* _O_BINARY */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_fseeki64") == 0 || strcmp(name, "fseek") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[0];
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            uint64_t handle = win_crt_handle(process, fd);
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened != NULL) {
                int whence = arg[2] == 0 ? SEEK_SET : arg[2] == 1 ? SEEK_CUR : SEEK_END;
                int64_t seek_off = (strcmp(name, "fseek") == 0) ? (int64_t)(int32_t)arg[1] : (int64_t)arg[1];
                process->crt_fd_eof[fd] = 0;
                *result = (uint64_t)xx_io_seek64(opened, seek_off, whence);
                return XXEMUL_STATUS_OK;
            }
        }
        *result = UINT64_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_ftelli64") == 0 || strcmp(name, "ftell") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[0];
        uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
        if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
            size_t fd = (size_t)(offset / stride);
            uint64_t handle = win_crt_handle(process, fd);
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened != NULL) {
                int64_t pos = xx_io_tell(opened);
                if (strcmp(name, "ftell") == 0) {
                    *result = (pos < 0) ? UINT32_MAX : (uint32_t)pos;
                } else {
                    *result = (pos < 0) ? UINT64_MAX : (uint64_t)pos;
                }
                return XXEMUL_STATUS_OK;
            }
        }
        *result = UINT64_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fgetpos") == 0 || strcmp(name, "fsetpos") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t offset = arg[0] >= process->iob_address ? arg[0] - process->iob_address : UINT64_MAX;
        size_t fd = (size_t)(offset / stride);
        *result = UINT32_MAX;
        if (offset >= WIN_MAX_CRT_FDS * stride || offset % stride != 0u)
            return win_crt_errno(process, 9u);
        xx_io_device *opened = win_handle_io(process, win_crt_handle(process, fd));
        if (opened == NULL) return win_crt_errno(process, 9u);
        if (strcmp(name, "fgetpos") == 0) {
            int64_t position = xx_io_tell(opened);
            if (position < 0) return win_crt_errno(process, 5u);
            if (!win_store(process, arg[1], 8u, (uint64_t)position)) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            uint64_t position;
            if (!win_load(process, arg[1], 8u, &position)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (position > INT64_MAX || xx_io_seek64(opened, (int64_t)position, SEEK_SET) != 0)
                return win_crt_errno(process, 22u);
            process->crt_fd_eof[fd] = 0;
        }
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_fullpath") == 0) {
        char rel[1024];
        char abs_path[2048];
        size_t maxlen = (size_t)arg[2];
        if (!win_guest_string(process, arg[1], rel, sizeof(rel), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        char host_rel[2048];
        win_guest_path(process, rel, host_rel, sizeof(host_rel));
#if defined(_WIN32)
        if (_fullpath(abs_path, host_rel, sizeof(abs_path)) == NULL) {
            *result = 0;
            return win_crt_errno(process, 2u);
        }
#else
        if (realpath(host_rel, abs_path) == NULL) {
            *result = 0;
            return win_crt_errno(process, 2u);
        }
#endif
        size_t alen = strlen(abs_path);
        uint64_t out_addr = arg[0];
        if (out_addr == 0) {
            out_addr = win_heap_alloc(process, alen + 1);
            if (out_addr == 0) return win_crt_errno(process, 12u);
        } else if (alen >= maxlen) {
            *result = 0;
            return win_crt_errno(process, 34u);
        }
        win_write(process, out_addr, abs_path, alen + 1);
        *result = out_addr;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_waccess") == 0) {
        char host_path[2048];
        if (!win_guest_string(process, arg[0], text, sizeof(text), 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_guest_path(process, text, host_path, sizeof(host_path))) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 2u);
        }
#if defined(_WIN32)
        int acc = _access(host_path, (int)arg[1]);
#else
        int acc = access(host_path, (int)arg[1]);
#endif
        if (acc != 0) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 2u);
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "remove") == 0) {
        char host_path[2048];
        if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_guest_path(process, text, host_path, sizeof(host_path))) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 2u);
        }
        if (remove(host_path) != 0) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 2u);
        }
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_filelength") == 0 || strcmp(name, "_filelengthi64") == 0) {
        uint64_t handle = win_crt_handle(process, (uint32_t)arg[0]);
        xx_io_device *opened = win_handle_io(process, handle);
        int64_t length = opened != NULL ? xx_io_total_size(opened) : -1;
        int extended = strcmp(name, "_filelengthi64") == 0;
        uint32_t error = opened == NULL ? 9u : length < 0 ? 5u : (!extended && length > INT32_MAX) ? 132u : 0u;
        *result = error ? (extended ? UINT64_MAX : UINT32_MAX) : (uint64_t)length;
        if (extended && word_size == 4u) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(*result >> 32u);
        return error ? win_crt_errno(process, error) : XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_chsize") == 0 || strcmp(name, "_chsize_s") == 0) {
        int secure = strcmp(name, "_chsize_s") == 0;
        int64_t length = secure ? (word_size == 8u ? (int64_t)arg[1] : (int64_t)((uint64_t)(uint32_t)arg[1] | ((uint64_t)(uint32_t)arg[2] << 32u))) : (int32_t)arg[1];
        uint64_t handle = win_crt_handle(process, (uint32_t)arg[0]);
        win_handle *entry = win_handle_at(process, handle);
        uint32_t error = length < 0                                                              ? 22u
                         : entry == NULL || entry->kind != WIN_HANDLE_FILE                       ? 9u
                         : !(entry->file_access & (UINT32_C(0x40000000) | UINT32_C(0x10000000))) ? (secure ? 9u : 13u)
                         : win_file_host_protected(process, entry)                               ? 13u
                                                                                                 : 0u;
        if (error == 0u && xx_io_resize(entry->io, length) != 0) error = errno == ENOSPC ? 28u : errno == EACCES || errno == EPERM ? 13u : 5u;
        *result = error ? (secure ? error : UINT32_MAX) : 0u;
        return error ? win_crt_errno(process, error) : XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_access") == 0) {
        char host_path[2048];
        uint32_t mode = (uint32_t)arg[1];
        uint32_t error = 0u;
        if ((mode & ~6u) != 0u) error = 22u;
        else if (arg[0] == 0u) error = 22u;
        else {
            if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!win_guest_path(process, text, host_path, sizeof(host_path))) error = 2u;
            else {
#if defined(_WIN32)
                int checked = _access(host_path, (int)mode);
                if (checked != 0) error = errno == EACCES || errno == EPERM ? 13u : 2u;
#else
                struct stat attributes;
                if (stat(host_path, &attributes) != 0) error = errno == EACCES || errno == EPERM ? 13u : 2u;
                /* Windows _access checks the read-only attribute, not ACLs.
                 * The mapped file's write mode bits model that attribute. */
                else if (!S_ISDIR(attributes.st_mode) && (mode & 2u) && !(attributes.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) error = 13u;
#endif
            }
        }
        *result = error ? UINT32_MAX : 0u;
        return error ? win_crt_errno(process, error) : XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__setusermatherr") == 0) {
        process->matherr_handler = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_onexit") == 0) {
        if (arg[0] != 0u && process->onexit_count < WIN_MAX_ONEXIT) {
            process->onexit_callbacks[process->onexit_count++] = arg[0];
            *result = arg[0];
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_time64") == 0 || strcmp(name, "time") == 0) {
        time_t now = time(NULL);
        uint8_t result_size = strcmp(name, "_time64") == 0 ? 8u : 4u;
        *result = now == (time_t)-1 ? UINT64_MAX : (uint64_t)now;
        if (arg[0] != 0u && !win_store(process, arg[0], result_size, *result)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (word_size == 4u && result_size == 8u) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(*result >> 32u);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "mktime") == 0) {
        uint8_t bytes[36];
        struct tm calendar = {0};
        int64_t seconds;
        *result = UINT32_MAX;
        if (arg[0] == 0u) return win_crt_errno(process, 22u);
        if (!win_read(process, arg[0], bytes, sizeof(bytes))) return XXEMUL_STATUS_ADDRESS_FAULT;
        calendar.tm_sec = (int32_t)win_le32(bytes + 0u);
        calendar.tm_min = (int32_t)win_le32(bytes + 4u);
        calendar.tm_hour = (int32_t)win_le32(bytes + 8u);
        calendar.tm_mday = (int32_t)win_le32(bytes + 12u);
        calendar.tm_mon = (int32_t)win_le32(bytes + 16u);
        calendar.tm_year = (int32_t)win_le32(bytes + 20u);
        calendar.tm_isdst = (int32_t)win_le32(bytes + 32u);
#if defined(_MSC_VER)
        seconds = _mktime32(&calendar);
#else
        seconds = (int64_t)mktime(&calendar);
#endif
        if (seconds < 0 || seconds > INT32_MAX) return win_crt_errno(process, 22u);
        if (!win_crt_write_tm(process, arg[0], &calendar)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = (uint32_t)seconds;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_localtime64") == 0 || strcmp(name, "localtime") == 0 || strcmp(name, "_gmtime64") == 0 || strcmp(name, "gmtime") == 0) {
        uint64_t tval = 0;
        time_t tt;
        struct tm t_res_buf;
        struct tm *t_res = NULL;
        uint64_t tm_buf = process->runtime_base + WIN_CRT_DATA_OFFSET + 64u;
        uint8_t t_size = (strcmp(name, "_localtime64") == 0 || strcmp(name, "_gmtime64") == 0) ? 8u : 4u;
        if (arg[0] == 0 || !win_load(process, arg[0], t_size, &tval)) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        tt = (time_t)tval;
        memset(&t_res_buf, 0, sizeof(t_res_buf));
#if defined(_MSC_VER)
        if (strcmp(name, "_gmtime64") == 0 || strcmp(name, "gmtime") == 0) {
            if (_gmtime64_s(&t_res_buf, &tt) != 0) {
                *result = 0;
                return XXEMUL_STATUS_OK;
            }
        } else {
            if (_localtime64_s(&t_res_buf, &tt) != 0) {
                *result = 0;
                return XXEMUL_STATUS_OK;
            }
        }
        t_res = &t_res_buf;
#else
        if (strcmp(name, "_gmtime64") == 0 || strcmp(name, "gmtime") == 0) {
            t_res = gmtime_r(&tt, &t_res_buf);
        } else {
            t_res = localtime_r(&tt, &t_res_buf);
        }
        if (t_res == NULL) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
#endif
        if (!win_crt_write_tm(process, tm_buf, t_res)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = tm_buf;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "strftime") == 0) {
        char *fmt = NULL;
        size_t flen = 0;
        uint64_t tm_addr = arg[3];
        struct tm t_val;
        char s_buf[1024];
        size_t written = 0;
        uint64_t fld;
        memset(&t_val, 0, sizeof(t_val));
        if (tm_addr != 0) {
            win_load(process, tm_addr + 0u, 4u, &fld);
            t_val.tm_sec = (int)fld;
            win_load(process, tm_addr + 4u, 4u, &fld);
            t_val.tm_min = (int)fld;
            win_load(process, tm_addr + 8u, 4u, &fld);
            t_val.tm_hour = (int)fld;
            win_load(process, tm_addr + 12u, 4u, &fld);
            t_val.tm_mday = (int)fld;
            win_load(process, tm_addr + 16u, 4u, &fld);
            t_val.tm_mon = (int)fld;
            win_load(process, tm_addr + 20u, 4u, &fld);
            t_val.tm_year = (int)fld;
            win_load(process, tm_addr + 24u, 4u, &fld);
            t_val.tm_wday = (int)fld;
            win_load(process, tm_addr + 28u, 4u, &fld);
            t_val.tm_yday = (int)fld;
            win_load(process, tm_addr + 32u, 4u, &fld);
            t_val.tm_isdst = (int)fld;
        }
        if (win_crt_read_string(process, arg[2], &fmt, &flen) == XXEMUL_STATUS_OK && fmt != NULL) {
            written = strftime(s_buf, sizeof(s_buf), fmt, &t_val);
            if (written > 0 && arg[0] != 0 && arg[1] > 0) {
                if (written >= arg[1]) written = arg[1] - 1;
                win_write(process, arg[0], s_buf, written + 1);
            }
            free(fmt);
        }
        *result = (uint64_t)written;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "clock") == 0) {
        clock_t ticks = clock();
        if (ticks == (clock_t)-1) *result = UINT32_MAX;
        else *result = (uint32_t)((uint64_t)ticks * 1000u / (uint64_t)CLOCKS_PER_SEC);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "srand") == 0) {
        process->random_state = (uint32_t)arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "rand") == 0) {
        process->random_state = process->random_state * UINT32_C(214013) + UINT32_C(2531011);
        *result = (process->random_state >> 16u) & UINT32_C(0x7fff);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_get_osfhandle") == 0) {
        uint64_t handle = win_crt_handle(process, arg[0]);
        if (handle != 0u) {
            *result = handle;
            return XXEMUL_STATUS_OK;
        }
        *result = UINT64_MAX;
        return win_crt_errno(process, 9u);
    }
    if (strcmp(name, "_isatty") == 0) {
        if (arg[0] < 3u) {
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[0] < WIN_MAX_CRT_FDS && process->crt_fd_handles[arg[0]] != 0u) {
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        *result = 0u;
        return win_crt_errno(process, 9u);
    }
    if (strcmp(name, "_fileno") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t offset;
        if (arg[0] >= process->iob_address) {
            offset = arg[0] - process->iob_address;
            if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
                size_t fd = (size_t)(offset / stride);
                if (fd < 3u || process->crt_fd_handles[fd] != 0u) {
                    *result = (uint32_t)fd;
                    return XXEMUL_STATUS_OK;
                }
            }
        }
        *result = UINT32_MAX;
        return win_crt_errno(process, 9u);
    }
    if (strcmp(name, "fflush") == 0) {
        uint64_t stride = word_size == 8u ? 48u : 32u;
        uint64_t stream = arg[0];
        if (stream == 0u) {
            if (process->emulator->output_callback == NULL && (fflush(stdout) != 0 || fflush(stderr) != 0)) {
                *result = UINT32_MAX;
                return win_crt_errno(process, 9u);
            }
            return XXEMUL_STATUS_OK;
        }
        if (stream >= process->iob_address && stream - process->iob_address < (uint64_t)WIN_MAX_CRT_FDS * stride && (stream - process->iob_address) % stride == 0u) {
            uint64_t index = (stream - process->iob_address) / stride;
            if (index < 3u) {
                if (index != 0u && process->emulator->output_callback == NULL && fflush(index == 1u ? stdout : stderr) != 0) {
                    *result = UINT32_MAX;
                    return win_crt_errno(process, 9u);
                }
                return XXEMUL_STATUS_OK;
            }
            if (process->crt_fd_handles[index] != 0u) {
                *result = 0u;
                return XXEMUL_STATUS_OK;
            }
        }
        *result = UINT32_MAX;
        return win_crt_errno(process, 9u);
    }
    if (strcmp(name, "_open") == 0 || strcmp(name, "_sopen") == 0) {
        uint32_t flags = (uint32_t)arg[1];
        uint32_t access = (flags & 3u) == 2u ? 0xc0000000u : (flags & 3u) == 1u ? 0x40000000u : 0x80000000u;
        uint32_t disposition = (flags & 0x100u) != 0u ? (flags & 0x400u) != 0u ? 1u : (flags & 0x200u) != 0u ? 2u : 4u : (flags & 0x200u) != 0u ? 5u : 3u;
        uint64_t handle;
        size_t fd;
        if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        handle = win_file_open(process, text, access, disposition);
        if (handle == WIN_INVALID_HANDLE) {
            *result = UINT32_MAX;
            return win_crt_errno(process, process->last_error == 2u ? 2u : process->last_error == 4u ? 24u : 13u);
        }
        for (fd = 3u; fd < WIN_MAX_CRT_FDS; ++fd) {
            if (process->crt_fd_handles[fd] == 0u) break;
        }
        if (fd == WIN_MAX_CRT_FDS) {
            (void)win_close_handle(process, handle);
            *result = UINT32_MAX;
            return win_crt_errno(process, 24u);
        }
        process->crt_fd_handles[fd] = handle;
        if ((flags & 8u) != 0u) {
            xx_io_device *opened = win_handle_io(process, handle);
            if (opened == NULL || xx_io_seek64(opened, 0, SEEK_END) != 0) {
                process->crt_fd_handles[fd] = 0u;
                (void)win_close_handle(process, handle);
                *result = UINT32_MAX;
                return win_crt_errno(process, 9u);
            }
        }
        *result = fd;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_read") == 0) {
        uint64_t handle = win_crt_handle(process, arg[0]);
        xx_io_device *opened = win_handle_io(process, handle);
        uint8_t *bytes;
        ssize_t count;
        if (handle == 0u || (arg[0] != 0u && opened == NULL)) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 9u);
        }
        if (arg[2] > WIN_MAX_IO) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 22u);
        }
        if (arg[0] == 0u) return XXEMUL_STATUS_OK;
        bytes = (uint8_t *)malloc((size_t)(arg[2] == 0u ? 1u : arg[2]));
        if (bytes == NULL) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 12u);
        }
        count = xx_io_read(opened, bytes, (size_t)arg[2]);
        if (count >= 0 && !win_write(process, arg[1], bytes, (size_t)count)) count = -1;
        free(bytes);
        if (count < 0) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 9u);
        }
        *result = (uint32_t)count;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_write") == 0) {
        uint64_t handle = win_crt_handle(process, arg[0]);
        xx_io_device *opened = win_handle_io(process, handle);
        uint8_t *bytes;
        ssize_t count;
        size_t index;
        if (handle == 0u || (arg[0] != 1u && arg[0] != 2u && opened == NULL)) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 9u);
        }
        if (arg[2] > WIN_MAX_IO) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 22u);
        }
        bytes = (uint8_t *)malloc((size_t)(arg[2] == 0u ? 1u : arg[2]));
        if (bytes == NULL) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 12u);
        }
        if (!win_read(process, arg[1], bytes, (size_t)arg[2])) {
            free(bytes);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (arg[0] == 1u || arg[0] == 2u) {
            if (xxemul_emit_output(process->emulator, (int)arg[0], bytes, (size_t)arg[2])) {
                count = (ssize_t)arg[2];
            } else if (process->emulator->output_callback != NULL) {
                for (index = 0u; index < (size_t)arg[2]; ++index) process->emulator->output_callback(process->emulator->output_context, bytes[index]);
                count = (ssize_t)arg[2];
            } else {
                count = (ssize_t)fwrite(bytes, 1u, (size_t)arg[2], arg[0] == 1u ? stdout : stderr);
            }
        } else {
            count = xx_io_write(opened, bytes, (size_t)arg[2]);
        }
        free(bytes);
        if (count < 0) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 9u);
        }
        *result = (uint32_t)count;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_close") == 0) {
        uint64_t handle = win_crt_handle(process, arg[0]);
        if (handle == 0u || (arg[0] >= 3u && !win_close_handle(process, handle))) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 9u);
        }
        if (arg[0] >= 3u) {
            process->crt_fd_handles[arg[0]] = 0u;
            process->crt_fd_eof[arg[0]] = 0;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "fputs") == 0) {
        char *str = NULL;
        size_t len = 0u;
        xxemul_status s = win_crt_read_string(process, arg[0], &str, &len);
        if (s != XXEMUL_STATUS_OK || str == NULL) return s;
        uint64_t stream = arg[1];
        uint64_t stride = word_size == 8u ? 48u : 32u;
        if (stream == process->iob_address || stream == process->iob_address + stride || stream == process->iob_address + 2u * stride) {
            FILE *target_file = (stream == process->iob_address + 2u * stride) ? stderr : stdout;
            if (process->emulator->output_callback != NULL) {
                size_t k;
                for (k = 0; k < len; ++k) process->emulator->output_callback(process->emulator->output_context, (uint8_t)str[k]);
            } else {
                fputs(str, target_file);
                fflush(target_file);
            }
        } else {
            uint64_t offset = stream >= process->iob_address ? (stream - process->iob_address) : UINT64_MAX;
            if (offset < (uint64_t)WIN_MAX_CRT_FDS * stride && offset % stride == 0u) {
                size_t fd = (size_t)(offset / stride);
                uint64_t handle = win_crt_handle(process, fd);
                xx_io_device *opened = win_handle_io(process, handle);
                if (opened != NULL) {
                    xx_io_write(opened, str, len);
                }
            }
        }
        free(str);
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_lseek") == 0 || strcmp(name, "_lseeki64") == 0) {
        uint64_t handle = win_crt_handle(process, arg[0]);
        xx_io_device *opened = win_handle_io(process, handle);
        int extended = strcmp(name, "_lseeki64") == 0;
        int split = extended && word_size == 4u;
        int64_t offset = !extended ? (int32_t)arg[1] : split ? (int64_t)((uint64_t)(uint32_t)arg[1] | ((uint64_t)(uint32_t)arg[2] << 32u)) : (int64_t)arg[1];
        uint64_t origin = arg[split ? 3u : 2u];
        int64_t position;
        int whence = origin == 0u ? SEEK_SET : origin == 1u ? SEEK_CUR : SEEK_END;
        if (!extended && opened && origin <= 2u) {
            int64_t base = origin == 0u ? 0 : origin == 1u ? xx_io_tell(opened) : xx_io_total_size(opened);
            if (base < 0 || offset < -base || offset > INT32_MAX - base) {
                *result = UINT32_MAX;
                return win_crt_errno(process, 22u);
            }
        }
        if (opened == NULL || origin > 2u || xx_io_seek64(opened, offset, whence) != 0 || (position = xx_io_tell(opened)) < 0) {
            *result = UINT64_MAX;
            return win_crt_errno(process, opened == NULL ? 9u : 22u);
        }
        *result = (uint64_t)position;
        if (split) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(*result >> 32u);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_mkdir") == 0) {
        uint32_t previous_error = process->last_error;
        uint64_t created;
        xxemul_status status = win_change_host_directory(process, "CreateDirectoryA", arg, &created);
        uint32_t error = process->last_error;
        process->last_error = previous_error;
        if (status != XXEMUL_STATUS_OK || created) return status;
        *result = UINT32_MAX;
        return win_crt_errno(process, error == 183u || error == 80u ? 17u : error == 2u || error == 3u ? 2u : 13u);
    }
    int stat32 = win_equal(name, "_stat") && (win_equal(api->module, "crtdll.dll") ||
                 (word_size == 4u && win_equal(api->module, "msvcrt.dll")));
    int stat_wide = strcmp(name, "_wstati64") == 0 || strcmp(name, "_wstat64") == 0;
    if (stat32 || stat_wide || strcmp(name, "_stati64") == 0 || strcmp(name, "_stat64") == 0) {
        char host_path[2048];
        if (!win_guest_string(process, arg[0], text, sizeof(text), stat_wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_guest_path(process, text, host_path, sizeof(host_path))) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 2u);
        }
        win_crt_stat_layout layout = WIN_CRT_STAT_EXTENDED;
        if (stat32) layout = win_equal(api->module, "crtdll.dll") ? WIN_CRT_STAT_CRTDLL : WIN_CRT_STAT_MSVCRT32;
        uint16_t drive = (uint16_t)((text[0] && text[1] == ':' && isalpha((unsigned char)text[0])) ? toupper((unsigned char)text[0]) - 'A' : 2u);
        const uint8_t time_size = strcmp(name, "_stat64") == 0 || strcmp(name, "_wstat64") == 0 ? 8u : word_size;
        return win_crt_store_stat(process, host_path, arg[1], time_size, layout, drive, NULL, result);
    }
    if (strcmp(name, "_unlink") == 0) {
        char host_path[2048];
        if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_guest_path(process, text, host_path, sizeof(host_path)) || win_equal(host_path, process->program_path)) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 13u);
        }
        if (!xx_io_file_exists_a(host_path)) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 2u);
        }
        if (!xx_io_file_remove_a(host_path)) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 13u);
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_chmod") == 0) {
        char host_path[2048];
        int success;
        if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_guest_path(process, text, host_path, sizeof(host_path)) || win_equal(host_path, process->program_path)) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 13u);
        }
#if defined(_WIN32)
        success = _chmod(host_path, (int)(uint32_t)arg[1]) == 0;
#else
        struct stat attributes;
        success = stat(host_path, &attributes) == 0 && chmod(host_path, (attributes.st_mode & ~S_IWUSR) | (((uint32_t)arg[1] & 0x80u) != 0u ? S_IWUSR : 0u)) == 0;
#endif
        if (!success) {
            *result = UINT32_MAX;
            return win_crt_errno(process, errno == ENOENT ? 2u : errno == EACCES ? 13u : 22u);
        }
        return XXEMUL_STATUS_OK;
    }
    int fstat32 = word_size == 4u && win_equal(api->module, "msvcrt.dll") && strcmp(name, "_fstat") == 0;
    if (fstat32 || strcmp(name, "_fstati64") == 0 || strcmp(name, "_fstat64") == 0) {
        uint64_t handle = win_crt_handle(process, arg[0]);
        win_handle *entry = win_handle_at(process, handle);
        if (fstat32 && arg[1] == 0u) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 22u);
        }
        if (fstat32 && handle >= 0x10u && handle <= 0x12u) {
            const win_crt_stat32_values terminal = {(uint16_t)(handle - 0x10u), 0x2000u, 1u, 0, 0, 0, 0};
            return win_crt_store_stat32(process, arg[1], WIN_CRT_STAT_MSVCRT32, &terminal, result);
        }
        if (fstat32 && entry && entry->module_file_data != NULL) {
            const win_crt_stat32_values module = {0u, 0x8124u, 1u, xx_io_total_size(entry->io), 0, 0, 0};
            return win_crt_store_stat32(process, arg[1], WIN_CRT_STAT_MSVCRT32, &module, result);
        }
        if (entry == NULL || entry->kind != WIN_HANDLE_FILE) {
            *result = UINT32_MAX;
            return win_crt_errno(process, 9u);
        }
        return win_crt_store_stat(process, entry->file_path, arg[1], strcmp(name, "_fstat64") == 0 ? 8u : word_size,
                                  fstat32 ? WIN_CRT_STAT_MSVCRT32 : WIN_CRT_STAT_EXTENDED, 0u, fstat32 ? entry->io : NULL, result);
    }
    if (strcmp(name, "__lconv_init") == 0) return XXEMUL_STATUS_OK;
    if (strcmp(name, "___lc_codepage_func") == 0) {
        *result = 1252u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "___mb_cur_max_func") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_isctype") == 0) {
        *result = win_crt_ctype_flags((int32_t)arg[0], !!(process->crt_locale_mask & (1u << WIN_CRT_LC_CTYPE))) & (uint32_t)arg[1];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__iob_func") == 0 || strcmp(name, "__p__iob") == 0) {
        *result = process->iob_address;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_errno") == 0) {
        *result = win_errno_address(process);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "localeconv") == 0) {
        *result = process->runtime_base + WIN_CRT_LOCALE_OFFSET;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "setlocale") == 0) return win_crt_setlocale(process, arg, result);
    if (strcmp(name, "AddVectoredExceptionHandler") == 0 || strcmp(name, "AddVectoredContinueHandler") == 0) {
        win_vectored_handler *entry;
        size_t index;
        if (!arg[1]) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        for (index = 0u; index < process->vectored_handler_count && process->vectored_handlers[index].active; ++index) {
        }
        if (index == WIN_MAX_VECTORED_HANDLERS || process->vectored_sequence >= 0xffffffu) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        if (index == process->vectored_handler_count) ++process->vectored_handler_count;
        entry = &process->vectored_handlers[index];
        memset(entry, 0, sizeof(*entry));
        entry->callback = arg[1];
        entry->first = (uint8_t)(arg[0] != 0u);
        entry->active = 1u;
        entry->continuation = strcmp(name, "AddVectoredContinueHandler") == 0;
        entry->order = ++process->vectored_sequence;
        entry->handle = process->runtime_base + WIN_VECTORED_HANDLE_OFFSET + entry->order * 16u;
        *result = entry->handle;
        if (win_process_sync_exception_flags(process) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "RemoveVectoredExceptionHandler") == 0 || strcmp(name, "RemoveVectoredContinueHandler") == 0) {
        size_t index;
        int continuation = strcmp(name, "RemoveVectoredContinueHandler") == 0;
        for (index = 0; index < process->vectored_handler_count; ++index) {
            win_vectored_handler *entry = &process->vectored_handlers[index];
            if (entry->active && entry->handle == arg[0] && entry->continuation == continuation) {
                entry->active = 0u;
                *result = 1u;
                if (win_process_sync_exception_flags(process) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
                return XXEMUL_STATUS_OK;
            }
        }
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ExitProcess") == 0 || strcmp(name, "exit") == 0) {
        process->exit_code = (uint32_t)arg[0];
        process->emulator->exit_code = (uint8_t)arg[0];
        process->emulator->halted = 1;
        win_runtime_abandon_process(process);
        process->process_terminated = 1u;
        return XXEMUL_STATUS_HALTED;
    }
    if (strcmp(name, "CacheSync") == 0) {
        /* WinCE exposes this as a void API. ARM instructions are decoded
         * from current guest memory, so no instruction-cache work is needed. */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FlushInstructionCache") == 0) {
        uint64_t base = process->emulator->region_address;
        uint64_t span = process->emulator->region_size;
        if ((arg[1] == 0 && arg[2] == 0) || (arg[1] >= base && arg[2] <= span && arg[1] - base <= span - arg[2])) *result = 1;
        else process->last_error = 487u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "PathFindExtensionA") == 0 || strcmp(name, "PathFindExtensionW") == 0) {
        uint64_t cursor = arg[0], dot = 0u;
        uint64_t limit = win_word_size(process->emulator) == 4u ? UINT32_MAX : UINT64_MAX;
        uint8_t width = win_suffix(name, "W") ? 2u : 1u;
        size_t unit;
        if (!cursor) return XXEMUL_STATUS_OK;
        /* ACP1252 has no DBCS lead bytes; W examines opaque UTF-16 units.
         * The bounded scan never probes past a successfully read NUL. */
        for (unit = 0u; unit < 0x10000u; ++unit) {
            uint64_t character;
            if (!win_load(process, cursor, width, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!character) {
                *result = dot ? dot : cursor;
                return XXEMUL_STATUS_OK;
            }
            if (character == '\\' || character == ' ') dot = 0u;
            else if (character == '.') dot = cursor;
            if (cursor > limit - width) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            cursor += width;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "PathFindFileNameA") == 0 || strcmp(name, "PathFindFileNameW") == 0) {
        uint64_t cursor = arg[0], candidate = cursor;
        uint64_t limit = win_word_size(process->emulator) == 4u ? UINT32_MAX : UINT64_MAX;
        uint8_t width = win_suffix(name, "W") ? 2u : 1u;
        int previous_separator = 0;
        size_t unit;
        if (!cursor) return XXEMUL_STATUS_OK;
        /* ACP1252 is single-byte; W examines opaque UTF-16 units. Deferring
         * the separator decision avoids reading beyond a successfully read
         * NUL, including when a path ends in a separator. */
        for (unit = 0u; unit < 0x10000u; ++unit) {
            uint64_t character;
            if (!win_load(process, cursor, width, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!character) {
                *result = candidate;
                return XXEMUL_STATUS_OK;
            }
            if (previous_separator && character != '\\' && character != '/') candidate = cursor;
            previous_separator = character == '\\' || character == '/' || character == ':';
            if (cursor > limit - width) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            cursor += width;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "CharNextA") == 0 || strcmp(name, "CharNextW") == 0) {
        uint64_t value;
        unsigned width = win_suffix(name, "W") ? 2u : 1u;
        if (!arg[0] || !win_load(process, arg[0], (uint8_t)width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = arg[0] + (value ? width : 0u);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CharPrevA") == 0 || strcmp(name, "CharPrevW") == 0) {
        unsigned width = win_suffix(name, "W") ? 2u : 1u;
        if (!arg[0] || !arg[1]) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* Guest ANSI is single-byte. The wide API moves one UTF-16 code unit. */
        *result = arg[1] > arg[0] && arg[1] - arg[0] >= width ? arg[1] - width : arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "lstrlenA") == 0 || strcmp(name, "lstrlenW") == 0) {
        if (arg[0] == 0u) return XXEMUL_STATUS_OK;
        return win_crt_string_length(process, arg[0], win_suffix(name, "W") ? 2u : 1u, result);
    }
    if (win_equal(name, "lstrcatA") || win_equal(name, "lstrcatW")) {
        uint8_t width = win_suffix(name, "W") ? 2u : 1u;
        uint64_t destination_length, source_length;
        if (!arg[0] || !arg[1] ||
            win_crt_string_length(process, arg[0], width, &destination_length) != XXEMUL_STATUS_OK ||
            win_crt_string_length(process, arg[1], width, &source_length) != XXEMUL_STATUS_OK ||
            win_crt_copy(process, arg[0] + destination_length * width, arg[1], (source_length + 1u) * width) != XXEMUL_STATUS_OK) {
            process->last_error = 998u; /* ERROR_NOACCESS */
            return XXEMUL_STATUS_OK;
        }
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "lstrcpyA") || win_equal(name, "lstrcpyW")) {
        uint8_t width = win_suffix(name, "W") ? 2u : 1u;
        uint64_t length;
        if (!arg[0] || !arg[1] ||
            win_crt_string_length(process, arg[1], width, &length) != XXEMUL_STATUS_OK ||
            win_crt_copy(process, arg[0], arg[1], (length + 1u) * width) != XXEMUL_STATUS_OK) {
            process->last_error = 998u; /* ERROR_NOACCESS */
            return XXEMUL_STATUS_OK;
        }
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "lstrcpynA") == 0 || strcmp(name, "lstrcpynW") == 0) {
        int32_t count = (int32_t)arg[2];
        unsigned width = win_suffix(name, "W") ? 2u : 1u;
        uint64_t value = 0, index;
        if (count > (int32_t)(WIN_MAX_IO / width)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        for (index = 0; count > 0 && index + 1u < (uint32_t)count; ++index) {
            if (!win_load(process, arg[1] + index * width, (uint8_t)width, &value) || !win_store(process, arg[0] + index * width, (uint8_t)width, value))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!value) break;
        }
        if (count > 0 && !win_store(process, arg[0] + index * width, (uint8_t)width, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetShortPathNameA") == 0 || strcmp(name, "GetShortPathNameW") == 0) {
        unsigned width = win_suffix(name, "W") ? 2u : 1u;
        char guest[1024], host[2048];
        uint8_t input[2048];
        struct stat attributes;
        uint64_t value, length = 0u;
        if (!arg[0] || !win_guest_string(process, arg[0], guest, sizeof(guest), width == 2u)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_module_file_at(process, guest, NULL, 0u)) {
            if (!win_guest_path(process, guest, host, sizeof(host))) {
                process->last_error = 3u;
                return XXEMUL_STATUS_OK;
            }
            if (stat(host, &attributes) != 0) {
                process->last_error = errno == ENOENT ? 2u : win_temp_error(errno);
                return XXEMUL_STATUS_OK;
            }
        }
        /* The guest filesystem has no alternate 8.3 names. Win32 can return
           the original spelling on filesystems without a short-name entry. */
        while (length < sizeof(input) / width) {
            if (!win_load(process, arg[0] + length * width, (uint8_t)width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            input[length * width] = (uint8_t)value;
            if (width == 2u) input[length * width + 1u] = (uint8_t)(value >> 8u);
            if (!value) break;
            ++length;
        }
        if (length == sizeof(input) / width) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (arg[2] <= length) *result = length + 1u;
        else if (!arg[1] || !win_write(process, arg[1], input, (length + 1u) * width)) process->last_error = 998u;
        else *result = length;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetLongPathNameA") == 0 || strcmp(name, "GetLongPathNameW") == 0) {
        unsigned width = win_suffix(name, "W") ? 2u : 1u;
        uint64_t value, length = 0, index;
        do {
            if (length >= 4096u || !win_load(process, arg[0] + length * width, (uint8_t)width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (value) ++length;
        } while (value);
        *result = length + 1u;
        if (arg[2] <= length) return XXEMUL_STATUS_OK;
        for (index = 0; index <= length; ++index) {
            if (!win_load(process, arg[0] + index * width, (uint8_t)width, &value) || !win_store(process, arg[1] + index * width, (uint8_t)width, value))
                return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        *result = length;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DialogBoxParamA") == 0) {
        process->last_error = 120u; /* ERROR_CALL_NOT_IMPLEMENTED */
        *result = UINT64_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "EnumDisplaySettingsA") == 0 || strcmp(name, "EnumDisplaySettingsW") == 0) {
        uint8_t data[220];
        uint64_t cb;
        int wide = win_suffix(name, "W");
        size_t size = wide ? 220u : 156u, size_off = wide ? 68u : 36u;
        size_t fields_off = wide ? 72u : 40u, bpp_off = wide ? 168u : 104u;
        char device[64];
        uint32_t mode = (uint32_t)arg[1];
        *result = 0u;
        if (!arg[2] || (mode != 0u && mode != UINT32_MAX && mode != UINT32_MAX - 1u)) return XXEMUL_STATUS_OK;
        if (arg[0] && (!win_guest_string(process, arg[0], device, sizeof(device), wide) || strcmp(device, "\\\\.\\DISPLAY1") != 0)) return XXEMUL_STATUS_OK;
        if (!win_load(process, arg[2] + size_off, 2u, &cb)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (cb < size) return XXEMUL_STATUS_OK;
        memset(data, 0, size);
        data[size_off] = (uint8_t)size;
        data[fields_off + 2u] = 0x5cu; /* bits/pixel, width, height, frequency */
        data[bpp_off] = 32u;
        data[bpp_off + 4u] = 0x80u; data[bpp_off + 5u] = 2u; /* 640 */
        data[bpp_off + 8u] = 0xe0u; data[bpp_off + 9u] = 1u; /* 480 */
        data[bpp_off + 16u] = 60u;
        if (!win_write(process, arg[2], data, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "EnumDisplayDevicesA") == 0 || strcmp(name, "EnumDisplayDevicesW") == 0) {
        uint8_t data[840];
        uint64_t cb;
        const char *dev = "\\\\.\\DISPLAY1", *desc = "xxemul virtual display";
        size_t i, width = win_suffix(name, "W") ? 2u : 1u;
        size_t size = width == 2u ? 840u : 424u;
        size_t desc_off = width == 2u ? 68u : 36u;
        size_t flags_off = width == 2u ? 324u : 164u;
        *result = 0u;
        if (arg[0] != 0u || arg[1] != 0u || arg[2] == 0u) return XXEMUL_STATUS_OK;
        if (!win_load(process, arg[2], 4u, &cb)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (cb < size) return XXEMUL_STATUS_OK;
        memset(data, 0, size);
        data[0] = (uint8_t)size; data[1] = (uint8_t)(size >> 8);
        for (i = 0; dev[i]; ++i) data[4u + i * width] = (uint8_t)dev[i];
        for (i = 0; desc[i]; ++i) data[desc_off + i * width] = (uint8_t)desc[i];
        data[flags_off] = 5u; /* attached to desktop, primary */
        if (!win_write(process, arg[2], data, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "MessageBoxA") == 0 || strcmp(name, "MessageBoxW") == 0 || strcmp(name, "MessageBoxExA") == 0 || strcmp(name, "MessageBoxExW") == 0) {
        char message[1024], caption[256], line[1320];
        size_t index, length;
        int wide = win_suffix(name, "W");
        /* This inherited headless service has no window/message pump. Do not
         * silently omit a registered current-thread hook's real callbacks. */
        for (index = 0; index < WIN_HOOK_SLOTS; index++) {
            const win_hook_record *hook = &process->hooks.records[index];
            if (hook->allocated && hook->enabled && hook->owner_id == process->threads[process->thread_current].id) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (process->device_enabled) return win_message_box_begin(process, arg, wide);
        message[0] = '\0';
        caption[0] = '\0';
        if ((arg[1] && !win_guest_string(process, arg[1], message, sizeof(message), wide)) ||
            (arg[2] && !win_guest_string(process, arg[2], caption, sizeof(caption), wide)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        snprintf(line, sizeof(line), "[MessageBox] %s: %s\n", caption, message);
        length = strlen(line);
        if (xxemul_emit_output(process->emulator, 1, line, length)) {
            /* The public stream callback owns this output. */
        } else if (process->emulator->output_callback) {
            for (index = 0; index < length; ++index) process->emulator->output_callback(process->emulator->output_context, (uint8_t)line[index]);
        } else fputs(line, stdout);
        *result = (arg[3] & 15u) == 2u ? 3u : (arg[3] & 15u) == 3u || (arg[3] & 15u) == 4u ? 6u : (arg[3] & 15u) == 5u ? 4u : (arg[3] & 15u) == 6u ? 10u : 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetLastError") == 0) {
        uint64_t error;
        if (!win_load(process, win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u), 4u, &error)) return XXEMUL_STATUS_ADDRESS_FAULT;
        process->last_error = (uint32_t)error;
        *result = process->last_error;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetLastError") == 0) {
        process->last_error = (uint32_t)arg[0];
        address = win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u);
        if (!win_store(process, address, 4u, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCommandLineA") == 0) {
        *result = process->command_line_a;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCommandLineW") == 0) {
        *result = process->command_line_w;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetModuleFileNameA") == 0 || strcmp(name, "GetModuleFileNameW") == 0) {
        char path[1024];
        size_t length, copied;
        uint32_t capacity = (uint32_t)arg[2];
        wide = win_suffix(name, "W");
        if (!arg[0] || arg[0] == process->image_base) {
            if (!win_copy(path, sizeof(path), process->guest_program_path)) {
                process->last_error = 206u;
                return XXEMUL_STATUS_OK;
            }
        } else {
            const char *module = win_module_name(process, arg[0]);
            if (!module) {
                process->last_error = 126u;
                return XXEMUL_STATUS_OK;
            }
            win_module *real_module = win_dll_at(process, arg[0]);
            if (real_module && real_module->real) {
                char root[2048];
                const char *relative;
                size_t path_index, root_length;
                if (!win_working_root(process, root, sizeof(root))) {
                    process->last_error = 3u;
                    return XXEMUL_STATUS_OK;
                }
                root_length = strlen(root);
                while (root_length > 1u && root[root_length - 1u] == '/') --root_length;
                if (strncmp(real_module->file_path, root, root_length) || (real_module->file_path[root_length] && real_module->file_path[root_length] != '/')) {
                    process->last_error = 5u;
                    return XXEMUL_STATUS_OK;
                }
                relative = real_module->file_path + root_length;
                while (*relative == '/' || *relative == '\\') ++relative;
                if (snprintf(path, sizeof(path), "C:\\%s", relative) >= (int)sizeof(path)) {
                    process->last_error = 206u;
                    return XXEMUL_STATUS_OK;
                }
                for (path_index = 0u; path[path_index]; ++path_index)
                    if (path[path_index] == '/') path[path_index] = '\\';
            } else if (snprintf(path, sizeof(path), "C:\\Windows\\System32\\%s", module) >= (int)sizeof(path)) {
                process->last_error = 206u;
                return XXEMUL_STATUS_OK;
            }
        }
        length = strlen(path);
        if (!capacity) {
            process->last_error = 122u;
            return XXEMUL_STATUS_OK;
        }
        copied = length < capacity ? length : capacity - 1u;
        if (!arg[1] || !win_memory_span(process, arg[1], (copied + 1u) * (wide ? 2u : 1u))) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        path[copied] = 0;
        if (wide) (void)win_write_wide(process, arg[1], path, copied + 1u);
        else (void)win_write(process, arg[1], path, copied + 1u);
        *result = length < capacity ? length : capacity;
        if (length >= capacity) process->last_error = 122u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetStdHandle") == 0) {
        uint32_t which = (uint32_t)arg[0];
        *result = which == 0xfffffff6u ? 0x10u : which == 0xfffffff5u ? 0x11u : which == 0xfffffff4u ? 0x12u : WIN_INVALID_HANDLE;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetProcessWindowStation") == 0 || strcmp(name, "GetWindowStation") == 0) {
        *result = 0xF0000u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CloseWindowStation") == 0) {
        if (arg[0] == 0xF0000u) {
            *result = 1u;
        } else if (arg[0] == 0u) {
            process->last_error = 6u;
            *result = 0u;
        } else {
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCurrentProcess") == 0) {
        *result = WIN_INVALID_HANDLE;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "OpenProcess") == 0) {
        *result = win_open_current_process(process, (uint32_t)arg[2], (uint32_t)arg[1], (uint32_t)arg[0]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCurrentThread") == 0) {
        *result = WIN_INVALID_HANDLE - 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DuplicateHandle") == 0) {
        uint64_t duplicate;
        if (!win_is_current_process_handle(process, arg[0], word_size) || !win_is_current_process_handle(process, arg[2], word_size) || arg[3] == 0u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        duplicate = win_duplicate_handle(process, arg[1], arg[5] != 0u);
        if (duplicate == 0u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[3], word_size, duplicate)) {
            (void)win_close_handle(process, duplicate);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if ((arg[6] & 1u) != 0u) (void)win_close_handle(process, arg[1]);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetHandleInformation") == 0) {
        uint32_t flags = 0u;
        if (arg[0] >= 0x100u && arg[0] < 0x100u + WIN_MAX_HANDLES && win_handle_at(process, arg[0]) != NULL) {
            flags = process->handles[(size_t)(arg[0] - 0x100u)].flags;
        } else if (arg[0] != 0x10u && arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[1], 4u, flags)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetFileTime") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        uint64_t creation, access, write_time;
        if (entry == NULL || entry->kind != WIN_HANDLE_FILE || !win_file_times(entry->file_path, &creation, &access, &write_time)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if ((arg[1] != 0u && !win_store(process, arg[1], 8u, creation)) || (arg[2] != 0u && !win_store(process, arg[2], 8u, access)) ||
            (arg[3] != 0u && !win_store(process, arg[3], 8u, write_time)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetFileTime") == 0) return win_set_file_times(process, win_handle_at(process, arg[0]), arg, result);
    if (strcmp(name, "GetProcessAffinityMask") == 0) {
        if (!win_is_current_process_handle(process, arg[0], word_size)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[1], word_size, process->process_affinity) || !win_store(process, arg[2], word_size, 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetThreadPriority") == 0) {
        if (!win_is_current_thread_handle(process, arg[0], word_size)) {
            process->last_error = 6u;
            *result = INT32_MAX;
        } else *result = (uint32_t)process->thread_priority;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetThreadContext") == 0) {
        if (!win_is_current_thread_handle(process, arg[0], word_size)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        return win_capture_thread_context(process, arg[0], arg[1], word_size, result);
    }
    if (strcmp(name, "SetThreadContext") == 0) return win_set_thread_context(process, arg[0], arg[1], result);
    if (strcmp(name, "ResumeThread") == 0 || strcmp(name, "SuspendThread") == 0 || strcmp(name, "SetThreadContext") == 0) {
        if (!win_is_current_thread_handle(process, arg[0], word_size)) {
            process->last_error = 6u;
            *result = strcmp(name, "SetThreadContext") == 0 ? 0u : UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        if (strcmp(name, "ResumeThread") == 0) {
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "IsDBCSLeadByte") == 0) {
        uint8_t character = (uint8_t)arg[0];
#if defined(_WIN32)
        *result = IsDBCSLeadByte(character) != 0;
#else
        *result = 0u;
#endif
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetDllDirectoryW") == 0 || strcmp(name, "SetDllDirectoryA") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "AreFileApisANSI") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCPInfo") == 0) {
        uint32_t code_page = (uint32_t)arg[0];
        uint8_t buffer[20] = {0};
#if defined(_WIN32)
        CPINFO cp;
        memset(&cp, 0, sizeof(cp));
        if (GetCPInfo(code_page, &cp)) {
            memcpy(buffer, &cp, sizeof(cp));
            *result = 1u;
        } else {
            *result = 0u;
        }
#else
        buffer[0] = 1;   /* MaxCharSize = 1 */
        buffer[4] = '?'; /* DefaultChar = '?' */
        *result = 1u;
#endif
        if (*result != 0u && arg[1] != 0u) {
            if (!win_write(process, arg[1], buffer, sizeof(buffer))) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "IsDBCSLeadByteEx") == 0) {
        uint32_t code_page = (uint32_t)arg[0];
        uint8_t character = (uint8_t)arg[1];
#if defined(_WIN32)
        *result = IsDBCSLeadByteEx(code_page, character) != 0;
#else
        if (code_page <= 3u) code_page = 1252u;
        if (code_page == 932u) *result = (character >= 0x81u && character <= 0x9fu) || (character >= 0xe0u && character <= 0xfcu);
        else if (code_page == 936u || code_page == 949u || code_page == 950u) *result = character >= 0x81u && character <= 0xfeu;
        else if (code_page == 1252u || code_page == 65001u) *result = 0u;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "MultiByteToWideChar") == 0) return win_multi_byte_to_wide(process, arg, result);
    if (strcmp(name, "WideCharToMultiByte") == 0) return win_wide_to_multi_byte(process, arg, result);
    if (strcmp(name, "SetThreadPriority") == 0) {
        int32_t priority = (int32_t)arg[1];
        if (!win_is_current_thread_handle(process, arg[0], word_size)) process->last_error = 6u;
        else if (priority != -15 && priority != -2 && priority != -1 && priority != 0 && priority != 1 && priority != 2 && priority != 15) process->last_error = 87u;
        else {
            process->thread_priority = priority;
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetUnhandledExceptionFilter") == 0) {
        *result = process->unhandled_filter;
        process->unhandled_filter = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetProcessAffinityMask") == 0) {
        if (!win_is_current_process_handle(process, arg[0], word_size)) process->last_error = 6u;
        else if (arg[1] != 1u) process->last_error = 87u;
        else {
            process->process_affinity = arg[1];
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetThreadAffinityMask") == 0) {
        if (!win_is_current_thread_handle(process, arg[0], word_size)) process->last_error = 6u;
        else if (!arg[1] || (arg[1] & ~process->process_affinity)) process->last_error = 87u;
        /* There is one guest processor, so the valid mask is already in effect. */
        else *result = process->process_affinity;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "TlsAlloc") == 0) {
        unsigned index;
        size_t slot;
        for (index = 0; index < WIN_MAX_TLS_SLOTS && process->tls_allocated[index]; ++index) {
        }
        if (index == WIN_MAX_TLS_SLOTS) {
            process->last_error = 8u;
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        for (slot = 0; slot < WIN_MAX_THREADS; ++slot) {
            win_thread_context *thread = &process->threads[slot];
            uint64_t address;
            if (!thread->active) continue;
            if (!win_tls_slot_address(process, thread, index, 1, &address) || !win_store(process, address, word_size, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            thread->tls_values[index] = 0u;
        }
        process->tls_allocated[index] = 1u;
        process->tls_values[index] = 0u;
        if (process->tls_count <= index) process->tls_count = index + 1u;
        if (win_process_sync_tls(process) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = index;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "TlsGetValue") == 0 || strcmp(name, "TlsGetValue2") == 0) {
        int preserve_error = win_equal(name, "TlsGetValue2");
        if (arg[0] >= WIN_MAX_TLS_SLOTS || !process->tls_allocated[arg[0]]) {
            if (!preserve_error) process->last_error = 87u;
        } else {
            uint64_t address;
            if (!win_tls_slot_address(process, &process->threads[process->thread_current], (unsigned)arg[0], 0, &address)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (address && !win_load(process, address, word_size, result)) return XXEMUL_STATUS_ADDRESS_FAULT;
            process->tls_values[arg[0]] = *result;
            if (!preserve_error) process->last_error = 0u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "TlsSetValue") == 0) {
        if (arg[0] >= WIN_MAX_TLS_SLOTS || !process->tls_allocated[arg[0]]) process->last_error = 87u;
        else {
            uint64_t address;
            if (!win_tls_slot_address(process, &process->threads[process->thread_current], (unsigned)arg[0], 1, &address) ||
                !win_store(process, address, word_size, arg[1]))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            process->tls_values[arg[0]] = arg[1];
            process->threads[process->thread_current].tls_values[arg[0]] = arg[1];
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "TlsFree") == 0) {
        if (arg[0] >= WIN_MAX_TLS_SLOTS || !process->tls_allocated[arg[0]]) process->last_error = 87u;
        else {
            process->tls_allocated[arg[0]] = 0u;
            if (win_process_sync_tls(process) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetSystemTimeAsFileTime") == 0) {
        uint64_t file_time;
        if (!win_current_filetime(&file_time)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!win_store(process, arg[0], 8u, file_time)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "IsDebuggerPresent") == 0) {
        uint64_t peb;
        if (!win_load(process, win_current_teb(process) + (word_size == 8u ? 0x60u : 0x30u), word_size, &peb) || !win_load(process, peb + 2u, 1u, result))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = *result != 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DebugBreak") == 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (strcmp(name, "OutputDebugStringA") == 0) {
        if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "RtlAcquirePebLock") || win_equal(name, "RtlReleasePebLock")) {
        win_api alias = *api;
        uint64_t peb, lock, arguments[1];
        if (!win_load(process, win_current_teb(process) + (word_size == 8u ? 0x60u : 0x30u), word_size, &peb) ||
            !win_load(process, peb + (word_size == 8u ? 0x38u : 0x1cu), word_size, &lock))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        arguments[0] = lock;
        (void)win_copy(alias.name, sizeof(alias.name), win_equal(name, "RtlAcquirePebLock") ? "EnterCriticalSection" : "LeaveCriticalSection");
        return win_call(process, &alias, arguments, result);
    }
    if (win_equal(name, "InitializeCriticalSection") || win_equal(name, "InitializeCriticalSectionAndSpinCount") || win_equal(name, "InitializeCriticalSectionEx") ||
        win_equal(name, "RtlInitializeCriticalSection") || win_equal(name, "RtlInitializeCriticalSectionAndSpinCount") ||
        win_equal(name, "RtlInitializeCriticalSectionEx")) {
        *result = win_prefix(name, "Rtl") ? 0u : 1u;
        return win_critical_initialize(process, arg[0]);
    }
    if (win_equal(name, "DeleteCriticalSection") || win_equal(name, "EnterCriticalSection") || win_equal(name, "LeaveCriticalSection") ||
        win_equal(name, "TryEnterCriticalSection") || win_equal(name, "RtlDeleteCriticalSection") || win_equal(name, "RtlEnterCriticalSection") ||
        win_equal(name, "RtlLeaveCriticalSection") || win_equal(name, "RtlTryEnterCriticalSection")) {
        win_critical_section *entry = win_critical_at(process, arg[0]);
        win_thread_context *thread = &process->threads[process->thread_current];
        const char *operation = win_prefix(name, "Rtl") ? name + 3u : name;
        if (!entry) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (win_equal(operation, "DeleteCriticalSection")) {
            if (entry->recursion) return XXEMUL_STATUS_INVALID_ARGUMENT;
            entry->active = 0u;
            return XXEMUL_STATUS_OK;
        }
        if (win_equal(operation, "LeaveCriticalSection")) {
            if (!entry->recursion || entry->owner_id != thread->id) return XXEMUL_STATUS_INVALID_ARGUMENT;
            if (!--entry->recursion) entry->owner_id = 0u;
        } else if (entry->recursion && entry->owner_id != thread->id) {
            if (win_equal(operation, "TryEnterCriticalSection")) {
                *result = 0u;
                return XXEMUL_STATUS_OK;
            }
            thread->blocked = 3u;
            thread->wait_handles[0] = entry->address;
            thread->deadline = UINT64_MAX;
            return XXEMUL_STATUS_OK;
        } else {
            if (entry->recursion == UINT32_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
            entry->owner_id = thread->id;
            ++entry->recursion;
            if (win_equal(operation, "TryEnterCriticalSection")) *result = 1u;
        }
        return win_critical_write(process, entry);
    }
    if (strcmp(name, "AcquireSRWLockExclusive") == 0 || strcmp(name, "ReleaseSRWLockExclusive") == 0 || strcmp(name, "AcquireSRWLockShared") == 0 ||
        strcmp(name, "ReleaseSRWLockShared") == 0 || strcmp(name, "WakeAllConditionVariable") == 0 || strcmp(name, "WakeConditionVariable") == 0) {
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SleepConditionVariableSRW") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "InitializeSListHead") == 0) {
        uint8_t zero16[16] = {0};
        if (arg[0] != 0) win_write(process, arg[0], zero16, word_size == 8u ? 16u : 8u);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "EncodePointer") == 0 || strcmp(name, "DecodePointer") == 0) {
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetErrorMode") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetPriorityClass") == 0 || strcmp(name, "SetThreadExecutionState") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateEventA") == 0 || strcmp(name, "CreateEventW") == 0) {
        *result = win_create_sync(process, WIN_HANDLE_EVENT, arg[1], arg[2], arg[3]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateSemaphoreA") == 0 || strcmp(name, "CreateSemaphoreW") == 0) {
        *result = win_create_sync(process, WIN_HANDLE_SEMAPHORE, arg[1], arg[2], arg[3]);
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CreateMutexA") || win_equal(name, "CreateMutexW")) {
        uint32_t inherit;
        if (!win_child_security(process, arg[0], &inherit)) return XXEMUL_STATUS_OK;
        *result = win_create_sync_named(process, WIN_HANDLE_MUTEX, arg[1], 0u, arg[2], win_suffix(name, "W"));
        if (*result && inherit) process->handles[*result - 0x100u].flags |= 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "ReleaseMutex")) {
        win_handle *entry = win_handle_at(process, arg[0]);
        if (!entry || entry->kind != WIN_HANDLE_MUTEX) process->last_error = 6u;
        else if (!entry->mutex_recursion || entry->mutex_owner != process->threads[process->thread_current].id) process->last_error = 288u;
        else {
            if (!--entry->mutex_recursion) entry->mutex_owner = 0u;
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetEvent") == 0 || strcmp(name, "ResetEvent") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        if (entry != NULL && entry->kind == WIN_HANDLE_EVENT) {
            entry->signaled = (uint8_t)(strcmp(name, "SetEvent") == 0);
            *result = 1u;
        } else process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ReleaseSemaphore") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        if (entry == NULL || entry->kind != WIN_HANDLE_SEMAPHORE) {
            process->last_error = 6u;
        } else if ((int32_t)arg[1] <= 0 || arg[1] > entry->semaphore_max - entry->semaphore_count) {
            process->last_error = 298u;
        } else if (arg[2] != 0 && !win_store(process, arg[2], 4u, entry->semaphore_count)) {
            return XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            entry->semaphore_count += (uint32_t)arg[1];
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "WaitForSingleObject") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        uint32_t waiter = process->threads[process->thread_current].id;
        if (entry == NULL || entry->kind == WIN_HANDLE_FILE) {
            *result = UINT32_MAX;
            process->last_error = 6u;
        } else if (win_sync_ready(process, entry, waiter)) {
            *result = win_sync_consume(entry, waiter);
        } else if ((uint32_t)arg[1] == UINT32_MAX) {
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else {
            *result = 0x102u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "WaitForMultipleObjects") == 0 || strcmp(name, "MsgWaitForMultipleObjects") == 0) {
        win_handle *entries[WIN_MAX_WAIT_HANDLES];
        int messages = strcmp(name, "MsgWaitForMultipleObjects") == 0;
        uint32_t count = (uint32_t)arg[0];
        if ((!messages && count == 0u) || count > WIN_MAX_WAIT_HANDLES - (unsigned)messages || (count && !arg[1])) {
            *result = UINT32_MAX;
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        for (uint32_t i = 0u; i < count; ++i) {
            uint64_t handle;
            if (!win_load(process, arg[1] + (uint64_t)i * word_size, word_size, &handle)) return XXEMUL_STATUS_ADDRESS_FAULT;
            entries[i] = win_handle_at(process, handle);
            if (!entries[i] || entries[i]->kind == WIN_HANDLE_FILE) {
                *result = UINT32_MAX;
                process->last_error = 6u;
                return XXEMUL_STATUS_OK;
            }
            for (uint32_t earlier = 0u; earlier < i; ++earlier) {
                if (entries[earlier] != entries[i]) continue;
                *result = UINT32_MAX;
                process->last_error = 87u;
                return XXEMUL_STATUS_OK;
            }
        }
        if (!win_wait_objects_ready(process, entries, count, arg[2] != 0u, messages, process->thread_current,
                                    messages ? (uint32_t)arg[4] : 0u, result)) {
            if (!messages && (uint32_t)arg[3] == UINT32_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *result = 0x102u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "RegCreateKeyA") == 0 || strcmp(name, "RegCreateKeyW") == 0 || strcmp(name, "RegCreateKeyExA") == 0 || strcmp(name, "RegCreateKeyExW") == 0 ||
        strcmp(name, "RegOpenKeyA") == 0 || strcmp(name, "RegOpenKeyW") == 0 ||
        strcmp(name, "RegOpenKeyExA") == 0 || strcmp(name, "RegOpenKeyExW") == 0 || strcmp(name, "RegQueryValueExA") == 0 || strcmp(name, "RegQueryValueExW") == 0 ||
        strcmp(name, "RegSetValueExA") == 0 || strcmp(name, "RegSetValueExW") == 0 || strcmp(name, "RegCloseKey") == 0 ||
        win_equal(name, "RegEnumKeyExA") || win_equal(name, "RegEnumKeyExW") || win_equal(name, "RegDeleteKeyA") || win_equal(name, "RegDeleteKeyW")) {
        *result = win_registry_call(process, name, arg);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetSystemDirectoryA") == 0 || strcmp(name, "GetSystemDirectoryW") == 0 || strcmp(name, "GetSystemWindowsDirectoryA") == 0 ||
        strcmp(name, "GetSystemWindowsDirectoryW") == 0 || strcmp(name, "GetWindowsDirectoryA") == 0 || strcmp(name, "GetWindowsDirectoryW") == 0) {
        const char *path = win_prefix(name, "GetSystemDirectory") ? "C:\\Windows\\System32" : "C:\\Windows";
        uint8_t bytes[40] = {0};
        size_t length = strlen(path), width = win_suffix(name, "W") ? 2u : 1u, i;
        size_t written = (length + 1u) * width;
        if ((uint32_t)arg[1] <= length) {
            *result = length + 1u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[0] || !win_memory_span(process, arg[0], written)) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* These are virtual guest paths, consistent with modeled DLL names;
         * querying them neither accesses the host nor creates system files. */
        for (i = 0u; i < length; ++i) bytes[i * width] = (uint8_t)path[i];
        if (!win_write(process, arg[0], bytes, written)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = length;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateDirectoryA") == 0 || strcmp(name, "CreateDirectoryW") == 0 ||
        strcmp(name, "RemoveDirectoryA") == 0 || strcmp(name, "RemoveDirectoryW") == 0)
        return win_change_host_directory(process, name, arg, result);
    if (win_equal(name, "GetTempPathA") || win_equal(name, "GetTempPathW") || win_equal(name, "GetTempPath2W") ||
        win_equal(name, "GetTempFileNameA") || win_equal(name, "GetTempFileNameW"))
        return win_temp_call(process, name, arg, result);
    if (strcmp(name, "DeleteFileA") == 0 || strcmp(name, "DeleteFileW") == 0) {
        char host[2048];
        if (!arg[0] || !win_guest_string(process, arg[0], text, sizeof(text), win_suffix(name, "W"))) {
            process->last_error = 998u;
        } else if (!win_guest_path(process, text, host, sizeof(host)) || win_equal(host, process->program_path)) {
            process->last_error = 5u;
        } else if (!xx_io_file_exists_a(host)) {
            process->last_error = 2u;
        } else if (xx_io_file_remove_a(host)) {
            win_forget_file_attributes(process, host);
            *result = 1u;
        } else process->last_error = 5u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetFileAttributesA") == 0 || strcmp(name, "SetFileAttributesW") == 0) {
        uint32_t error;
        if (!arg[0] || !win_guest_string(process, arg[0], text, sizeof(text), win_suffix(name, "W"))) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        error = win_set_file_attributes(process, text, (uint32_t)arg[1]);
        if (error) process->last_error = error;
        else *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetFileAttributesA") == 0 || strcmp(name, "GetFileAttributesW") == 0) {
        char host[2048];
        *result = UINT32_MAX;
        if (!arg[0] || !win_guest_string(process, arg[0], text, sizeof(text), win_suffix(name, "W"))) {
            process->last_error = 998u;
        } else if (win_module_file_at(process, text, NULL, 0u)) {
            *result = 1u; /* FILE_ATTRIBUTE_READONLY, not authentic vendor metadata. */
        } else if (!win_guest_path(process, text, host, sizeof(host))) {
            process->last_error = 5u;
        } else {
#if defined(_WIN32)
            DWORD attributes = GetFileAttributesA(host);
            *result = attributes;
            if (attributes == INVALID_FILE_ATTRIBUTES) process->last_error = GetLastError();
#else
            struct stat attributes;
            if (stat(host, &attributes) == 0) {
                uint32_t flags = S_ISDIR(attributes.st_mode) ? 0x10u : 0u;
                if (!(attributes.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) flags |= 1u;
                win_file_attribute *explicit_attributes = win_file_attribute_at(process, host, &attributes, 0);
                if (explicit_attributes) flags |= explicit_attributes->logical;
                *result = flags ? flags : 0x80u;
            } else if (errno == ENOENT || errno == ENOTDIR) {
                char *slash = strrchr(host, '/');
                if (slash) *slash = 0;
                process->last_error = slash && stat(host, &attributes) == 0 && S_ISDIR(attributes.st_mode) ? 2u : 3u;
            } else process->last_error = errno == EACCES ? 5u : 31u;
#endif
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateFileMappingA") == 0 || strcmp(name, "CreateFileMappingW") == 0) {
        *result = win_mapping_create(process, name, arg);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "MapViewOfFile") == 0 || strcmp(name, "MapViewOfFileEx") == 0) {
        *result = win_mapping_view(process, name, arg);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FlushViewOfFile") == 0 || strcmp(name, "UnmapViewOfFile") == 0) {
        *result = win_mapping_release(process, arg[0], strcmp(name, "FlushViewOfFile") == 0 ? arg[1] : 0u, strcmp(name, "UnmapViewOfFile") == 0);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetHandleCount") == 0) {
        *result = (uint32_t)arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetEndOfFile") == 0) {
        win_handle *file = win_handle_at(process, arg[0]);
        int64_t position;
        size_t index;
        if (!file || file->kind != WIN_HANDLE_FILE || !file->io) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!(file->file_access & 0x40000000u) || win_file_host_protected(process, file)) {
            process->last_error = 5u;
            return XXEMUL_STATUS_OK;
        }
        for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
            win_handle *mapping = &process->handles[index];
            if (mapping->in_use && mapping->kind == WIN_HANDLE_MAPPING && mapping->file_path[0] && win_equal(mapping->file_path, file->file_path)) {
                process->last_error = 1224u;
                return XXEMUL_STATUS_OK;
            }
        }
        position = xx_io_tell(file->io);
        if (position < 0) process->last_error = 87u;
        else if (xx_io_resize(file->io, position)) process->last_error = win_commit_error(errno);
        else *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "MoveFileA") || win_equal(name, "MoveFileW") || win_equal(name, "MoveFileExA") || win_equal(name, "MoveFileExW")) {
        char destination[1024];
        uint32_t error;
        uint32_t flags = win_prefix(name, "MoveFileEx") ? (uint32_t)arg[2] : 0u;
        wide = win_suffix(name, "W");
        if (!arg[0] && (flags & 4u)) {
            process->last_error = 3u;
            return XXEMUL_STATUS_OK;
        }
        if (flags & ~UINT32_C(0x0b)) {
            process->last_error = (flags & ~UINT32_C(0x3f)) ? 87u : 120u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[0] || !arg[1] || !win_guest_string(process, arg[0], text, sizeof(text), wide) ||
            !win_guest_string(process, arg[1], destination, sizeof(destination), wide)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        error = win_move_file(process, text, destination, flags);
        if (error) process->last_error = error;
        else *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CopyFileA") == 0 || strcmp(name, "CopyFileW") == 0) {
        char destination[1024];
        uint32_t error;
        wide = win_suffix(name, "W");
        if (!arg[0] || !arg[1] || !win_guest_string(process, arg[0], text, sizeof(text), wide) ||
            !win_guest_string(process, arg[1], destination, sizeof(destination), wide)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        error = win_copy_file(process, text, destination, arg[2] != 0u);
        if (error) process->last_error = error;
        else *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateFileA") == 0 || strcmp(name, "CreateFileW") == 0) {
        if (!win_guest_string(process, arg[0], text, sizeof(text), win_suffix(name, "W"))) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (win_module_file_open(process, text, (uint32_t)arg[1], (uint32_t)arg[4], (uint32_t)arg[2], (uint32_t)arg[5], result)) return XXEMUL_STATUS_OK;
        *result = win_file_open(process, text, (uint32_t)arg[1], (uint32_t)arg[4]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ReadFile") == 0) {
        *result = win_file_read(process, arg[0], arg[1], arg[2], arg[3]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "WriteFile") == 0) {
        *result = win_file_write(process, arg[0], arg[1], arg[2], arg[3]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CloseHandle") == 0) {
        *result = (uint64_t)win_close_handle(process, arg[0]);
        if (*result == 0) process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetFilePointer") == 0) {
        io = win_handle_io(process, arg[0]);
        if (io != NULL) {
            int64_t offset = (int32_t)arg[1];
            int whence = arg[3] == 0 ? SEEK_SET : arg[3] == 1 ? SEEK_CUR : SEEK_END;
            int64_t position;
            if (arg[2] != 0) {
                if (!win_load(process, arg[2], 4u, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
                offset = (int64_t)((uint64_t)(uint32_t)offset | ((uint64_t)(uint32_t)value << 32));
            }
            if (xx_io_seek64(io, offset, whence) == 0 && (position = xx_io_tell(io)) >= 0 &&
                (arg[2] == 0 || win_store(process, arg[2], 4u, (uint32_t)((uint64_t)position >> 32)))) {
                *result = (uint32_t)position;
                return XXEMUL_STATUS_OK;
            }
        }
        *result = WIN_INVALID_HANDLE;
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetFilePointerEx") == 0) {
        uint64_t output = word_size == 8u ? arg[2] : arg[3];
        uint64_t method = word_size == 8u ? arg[3] : arg[4];
        int64_t distance = word_size == 8u ? (int64_t)arg[1] : (int64_t)((uint64_t)(uint32_t)arg[1] | ((uint64_t)(uint32_t)arg[2] << 32));
        int whence = method == 0 ? SEEK_SET : method == 1 ? SEEK_CUR : SEEK_END;
        int64_t position;
        io = win_handle_io(process, arg[0]);
        if (io != NULL && method <= 2u && xx_io_seek64(io, distance, whence) == 0 && (position = xx_io_tell(io)) >= 0 &&
            (output == 0 || win_store(process, output, 8u, (uint64_t)position)))
            *result = 1u;
        else process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetFileSize") == 0 || strcmp(name, "GetFileSizeEx") == 0) {
        io = win_handle_io(process, arg[0]);
        if (io == NULL || (value = (uint64_t)xx_io_total_size(io)) == UINT64_MAX) {
            process->last_error = 6u;
            *result = WIN_INVALID_HANDLE;
        } else if (strcmp(name, "GetFileSizeEx") == 0) {
            if (!win_store(process, arg[1], 8u, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1u;
        } else {
            if (arg[1] != 0 && !win_store(process, arg[1], 4u, value >> 32)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = (uint32_t)value;
        }
        return XXEMUL_STATUS_OK;
    }
#if defined(_WIN32)
    if (win_equal(name, "FileTimeToLocalFileTime") || win_equal(name, "LocalFileTimeToFileTime")) {
        FILETIME ft_in, ft_out;
        if (!win_read(process, arg[0], (uint8_t *)&ft_in, sizeof(ft_in))) return XXEMUL_STATUS_ADDRESS_FAULT;
        BOOL converted = win_equal(name, "LocalFileTimeToFileTime") ? LocalFileTimeToFileTime(&ft_in, &ft_out)
                                                                  : FileTimeToLocalFileTime(&ft_in, &ft_out);
        if (!converted) {
            process->last_error = GetLastError();
            return XXEMUL_STATUS_OK;
        }
        if (!win_write(process, arg[1], (const uint8_t *)&ft_out, sizeof(ft_out))) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FileTimeToDosDateTime") == 0) {
        FILETIME ft;
        WORD fat_date = 0, fat_time = 0;
        if (!win_read(process, arg[0], (uint8_t *)&ft, sizeof(ft))) return XXEMUL_STATUS_ADDRESS_FAULT;
        FileTimeToDosDateTime(&ft, &fat_date, &fat_time);
        if (arg[1] != 0) win_store(process, arg[1], 2u, fat_date);
        if (arg[2] != 0) win_store(process, arg[2], 2u, fat_time);
        *result = 1;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetFileInformationByHandle") == 0) {
        BY_HANDLE_FILE_INFORMATION info;
        memset(&info, 0, sizeof(info));
        io = win_handle_io(process, arg[0]);
        if (io != NULL) {
            int64_t sz = xx_io_size(io);
            if (sz >= 0) {
                info.nFileSizeLow = (DWORD)sz;
                info.nFileSizeHigh = (DWORD)((uint64_t)sz >> 32);
            }
            info.dwFileAttributes = FILE_ATTRIBUTE_NORMAL;
            info.nNumberOfLinks = 1;
            if (!win_write(process, arg[1], (const uint8_t *)&info, sizeof(info))) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1;
            return XXEMUL_STATUS_OK;
        }
        process->last_error = 6u;
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
#endif
    if (strcmp(name, "GetFileType") == 0) {
        *result = arg[0] == 0x10u || arg[0] == 0x11u || arg[0] == 0x12u ? 2u : win_handle_io(process, arg[0]) != NULL ? 1u : 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FlushFileBuffers") == 0) {
        win_handle *file = win_handle_at(process, arg[0]);
        if (file && file->module_file_data) {
            process->last_error = 5u;
            return XXEMUL_STATUS_OK;
        }
        *result = arg[0] == 0x11u || arg[0] == 0x12u || win_handle_io(process, arg[0]) != NULL;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "InterlockedCompareExchange") || win_equal(name, "InterlockedExchangeAdd") || win_equal(name, "InterlockedExchange")) {
        uint64_t old;
        uint32_t value;
        /* Guest threads are cooperatively scheduled between API/instruction
         * steps. This whole LONG32 read/modify/write is one atomic step. */
        if (arg[0] & 3u) {
            process->emulator->windows_exception_code = 0x80000002u;
            process->emulator->fault_address = arg[0];
            process->emulator->fault_access = 1u;
            process->emulator->fault_address_valid = 1;
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (!xxemul_windows_memory_access(process, arg[0], 4u, 1u, 1) || !win_load(process, arg[0], 4u, &old)) return XXEMUL_STATUS_ADDRESS_FAULT;
        value = win_equal(name, "InterlockedExchangeAdd") ? (uint32_t)old + (uint32_t)arg[1] : (uint32_t)arg[1];
        if (!win_equal(name, "InterlockedCompareExchange") || (uint32_t)old == (uint32_t)arg[2]) {
            if (!win_store(process, arg[0], 4u, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        *result = (uint32_t)old;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "InterlockedIncrement") == 0 || strcmp(name, "InterlockedDecrement") == 0) {
        uint64_t value;
        if (!win_load(process, arg[0], 4u, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        value = (uint32_t)((uint32_t)value + (strcmp(name, "InterlockedIncrement") == 0 ? 1u : UINT32_MAX));
        if (!win_store(process, arg[0], 4u, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = value;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "RtlGetCurrentPeb") == 0) {
        if (!win_load(process, win_current_teb(process) + (word_size == 8u ? 0x60u : 0x30u), word_size, result)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetProcessHeap") == 0) {
        const xxemul_windows_process_layout *layout = xxemul_windows_process_get_layout(word_size == 8u);
        uint64_t peb;
        if (!win_load(process, win_current_teb(process) + layout->peb_pointer, word_size, &peb) || !win_load(process, peb + layout->process_heap, word_size, result))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetProcessHeaps") == 0 || strcmp(name, "RtlGetProcessHeaps") == 0) {
        xxemul_windows_process_description description;
        size_t index;
        if (!win_process_description(process, &description)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = description.heap_count;
        if (arg[0] >= description.heap_count) {
            if (!win_memory_span(process, arg[1], description.heap_count * word_size)) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (index = 0; index < description.heap_count; ++index)
                if (!win_store(process, arg[1] + index * word_size, word_size, process->heap_descriptors[index])) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "HeapCreate") == 0) {
        xxemul_windows_process_description description;
        xxemul_windows_process_memory memory = win_process_memory(process);
        win_allocation *allocation;
        uint64_t descriptor;
        size_t slot;
        if (arg[2]) {
            process->last_error = 50u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_process_description(process, &description)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (description.heap_count >= description.heap_capacity) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        for (slot = 0; slot < WIN_MAX_HANDLES; ++slot)
            if (!process->handles[slot].in_use) break;
        if (slot == WIN_MAX_HANDLES) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        descriptor = win_heap_alloc(process, 0x200u);
        if (!descriptor) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        allocation = win_find_allocation(process, descriptor);
        if (xxemul_windows_process_initialize_heap(&memory, word_size == 8u, descriptor, description.heap_start, description.heap_limit, (uint32_t)arg[0] | 2u, 0u) !=
            XXEMUL_STATUS_OK) {
            if (allocation) allocation->active = 0u;
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
        memset(&process->handles[slot], 0, sizeof(process->handles[slot]));
        process->handles[slot].kind = WIN_HANDLE_HEAP;
        process->handles[slot].heap_address = descriptor;
        process->handles[slot].in_use = 1u;
        process->handles[slot].references = 1u;
        process->handles[slot].root_slot = (uint16_t)slot;
        if (allocation) allocation->heap_owner = UINT64_MAX;
        if (win_process_sync_heaps(process) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = descriptor;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "HeapDestroy") == 0) {
        uint64_t owner = win_heap_owner(process, arg[0]);
        size_t index;
        if (owner == 0u || owner == 0x400u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        for (index = 0u; index < process->allocation_count; ++index) {
            win_allocation *item = win_allocation_at(process, index);
            if (item->heap_owner == owner) item->active = 0u;
        }
        /* Destroying the heap invalidates every alias as well as its blocks. */
        for (index = 0u; index < WIN_MAX_HANDLES; ++index) {
            win_handle *entry = &process->handles[index];
            if ((0x100u + index == owner) || (entry->kind == WIN_HANDLE_ALIAS && 0x100u + entry->root_slot == owner)) {
                win_allocation *descriptor = win_find_allocation(process, entry->heap_address);
                if (descriptor) descriptor->active = 0u;
                memset(entry, 0, sizeof(*entry));
            }
        }
        if (win_process_sync_heaps(process) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "HeapAlloc") == 0) {
        uint64_t owner = win_heap_owner(process, arg[0]);
        win_allocation *allocation;
        if (owner == 0u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        *result = win_heap_alloc(process, arg[2]);
        allocation = win_find_allocation(process, *result);
        if (allocation == NULL) process->last_error = 8u;
        else {
            allocation->heap_owner = owner;
            if ((arg[1] & 8u) != 0u) {
                if (!xxemul_windows_memory_access(process, *result, allocation->size, 1u, 1)) {
                    allocation->active = 0u;
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                }
                memset(process->emulator->region_data + (size_t)(*result - process->emulator->region_address), 0, (size_t)allocation->size);
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "HeapReAlloc") == 0) {
        uint64_t owner = win_heap_owner(process, arg[0]);
        win_allocation *allocation = win_find_allocation(process, arg[2]);
        uint64_t old_size, new_size = arg[3] ? arg[3] : 1u;
        if (owner == 0u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (allocation == NULL || allocation->heap_owner != owner) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        old_size = allocation->size;
        if (new_size > allocation->capacity && !xxemul_windows_memory_access(process, arg[2], old_size, 0u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (new_size <= allocation->capacity && (arg[1] & 8u) && new_size > old_size &&
            !xxemul_windows_memory_access(process, arg[2] + old_size, new_size - old_size, 1u, 1))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        if (new_size <= allocation->capacity) {
            allocation->size = new_size;
            *result = arg[2];
        } else if ((arg[1] & 0x10u) == 0u) {
            win_allocation *replacement;
            *result = win_heap_alloc(process, new_size);
            replacement = win_find_allocation(process, *result);
            if (replacement != NULL) {
                uint64_t base = process->emulator->region_address;
                replacement->heap_owner = owner;
                if (!xxemul_windows_memory_access(process, *result, new_size, 1u, 1)) {
                    replacement->active = 0u;
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                }
                memcpy(process->emulator->region_data + (size_t)(*result - base), process->emulator->region_data + (size_t)(arg[2] - base), (size_t)old_size);
                allocation->active = 0u;
            }
        }
        if (*result == 0u) process->last_error = 8u;
        else if ((arg[1] & 8u) != 0u && new_size > old_size)
            memset(process->emulator->region_data + (size_t)(*result - process->emulator->region_address + old_size), 0, (size_t)(new_size - old_size));
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "HeapFree") == 0 || strcmp(name, "HeapSize") == 0 || strcmp(name, "HeapValidate") == 0) {
        uint64_t owner = win_heap_owner(process, arg[0]);
        win_allocation *allocation = win_find_allocation(process, arg[2]);
        int size_query = strcmp(name, "HeapSize") == 0;
        if (size_query) *result = WIN_INVALID_HANDLE;
        if (owner == 0u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (strcmp(name, "HeapValidate") == 0 && arg[2] == 0u) {
            size_t index;
            if (owner == 0x400u) {
                xxemul_windows_process_description description;
                xxemul_windows_process_memory memory = win_process_memory(process);
                int valid = 0;
                if (!win_process_description(process, &description) || xxemul_windows_process_validate_heap(&memory, &description, &valid) != XXEMUL_STATUS_OK)
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!valid) {
                    process->last_error = 87u;
                    return XXEMUL_STATUS_OK;
                }
            }
            uint64_t begin = process->emulator->region_address + process->image_size;
            for (index = 0u; index < process->allocation_count; ++index) {
                win_allocation *item = win_allocation_at(process, index);
                if (!item->active || item->heap_owner != owner) continue;
                if (item->address < begin || item->address > process->heap_cursor || item->size > item->capacity ||
                    item->capacity > process->heap_cursor - item->address || item->capacity % 16u != 0u) {
                    process->last_error = 87u;
                    return XXEMUL_STATUS_OK;
                }
            }
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        if (allocation == NULL || allocation->heap_owner != owner) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        if (size_query) *result = allocation->size;
        else {
            if (strcmp(name, "HeapFree") == 0) allocation->active = 0u;
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LocalAlloc") == 0 || strcmp(name, "GlobalAlloc") == 0) {
        /* Local and global memory use the same fixed and movable handle model. */
        *result = win_global_alloc(process, arg[1], (uint32_t)arg[0]);
        if (*result == 0) process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LocalFree") == 0 || strcmp(name, "GlobalFree") == 0) {
        win_allocation *allocation = win_global_block(process, arg[0]);
        if (allocation && allocation->heap_owner == UINT64_MAX) {
            *result = arg[0];
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (allocation) win_global_release(process, allocation);
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GlobalHandle") == 0) {
        win_allocation *allocation = win_find_allocation(process, arg[0]);
        if (allocation) *result = allocation->global_handle ? allocation->global_handle : allocation->address;
        else process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GlobalSize") == 0) {
        win_allocation *allocation = win_global_block(process, arg[0]);
        if (allocation) *result = allocation->size;
        else process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GlobalReAlloc") == 0 || strcmp(name, "LocalReAlloc") == 0) {
        win_allocation *allocation = win_global_block(process, arg[0]);
        if (allocation && allocation->heap_owner == UINT64_MAX) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (allocation) {
            uint64_t old_size = allocation->size, address = allocation->address;
            uint64_t region_base = process->emulator->region_address;
            if (arg[2] & 0x80u) {
                *result = arg[0];
            } else if (arg[1] <= allocation->capacity) {
                if ((arg[2] & 0x40u) && arg[1] > old_size)
                    memset(process->emulator->region_data + (size_t)(address - region_base + old_size), 0, (size_t)(arg[1] - old_size));
                allocation->size = arg[1];
                *result = arg[0];
            } else {
                win_allocation *descriptor = allocation->global_handle ? win_find_allocation(process, allocation->global_handle) : NULL;
                if (descriptor && descriptor->global_locks && !(arg[2] & 2u)) {
                    process->last_error = 8u;
                    return XXEMUL_STATUS_OK;
                }
                if (old_size && !xxemul_windows_memory_access(process, address, old_size, 0u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
                uint64_t replacement = win_heap_alloc(process, arg[1]);
                if (replacement) {
                    if (old_size && !xxemul_windows_memory_access(process, replacement, old_size, 1u, 1)) {
                        win_find_allocation(process, replacement)->active = 0u;
                        return XXEMUL_STATUS_ADDRESS_FAULT;
                    }
                    uint8_t *new_bytes = process->emulator->region_data + (size_t)(replacement - region_base);
                    memcpy(new_bytes, process->emulator->region_data + (size_t)(address - region_base), (size_t)old_size);
                    if (arg[2] & 0x40u) memset(new_bytes + old_size, 0, (size_t)(arg[1] - old_size));
                    *result = win_global_replace(process, allocation, replacement);
                }
            }
        }
        if (!*result) process->last_error = allocation ? 8u : 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GlobalLock") == 0 || strcmp(name, "LocalLock") == 0) {
        win_allocation *allocation = win_global_block(process, arg[0]);
        if (!allocation) process->last_error = 6u;
        else if (!allocation->size) process->last_error = 157u; /* ERROR_DISCARDED */
        else {
            win_allocation *descriptor = allocation->global_handle ? win_find_allocation(process, allocation->global_handle) : NULL;
            if (descriptor && descriptor->global_locks != UINT8_MAX) ++descriptor->global_locks;
            *result = allocation->address;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GlobalUnlock") == 0 || strcmp(name, "LocalUnlock") == 0) {
        win_allocation *descriptor = win_find_allocation(process, arg[0]);
        if (!descriptor || descriptor->global_handle) process->last_error = 6u;
        else if (descriptor->global_data && descriptor->global_locks) {
            *result = --descriptor->global_locks != 0u;
            if (!*result) process->last_error = 0u;
        } else process->last_error = 158u; /* ERROR_NOT_LOCKED */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCurrentDirectoryA") == 0 || strcmp(name, "GetCurrentDirectoryW") == 0 || strcmp(name, "SetCurrentDirectoryA") == 0 ||
        strcmp(name, "SetCurrentDirectoryW") == 0)
        return win_current_directory_call(process, name, arg, result);
    if (strcmp(name, "GetEnvironmentVariableA") == 0 || strcmp(name, "GetEnvironmentVariableW") == 0 || strcmp(name, "SetEnvironmentVariableA") == 0 ||
        strcmp(name, "SetEnvironmentVariableW") == 0)
        return win_environment_call(process, name, arg, result);
    if (strcmp(name, "GetEnvironmentStringsA") == 0 || strcmp(name, "GetEnvironmentStrings") == 0) {
        *result = process->environment_a;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "RegisterServiceProcess") == 0) {
        /* This Windows 9x process registration has no host side effect. */
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetEnvironmentStringsW") == 0) {
        *result = process->runtime_base + 0x7c00u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FreeEnvironmentStringsA") == 0 || strcmp(name, "FreeEnvironmentStringsW") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "NtQuerySystemInformation") == 0) {
        /* No virtual kernel-module inventory/system-information classes are
         * implemented yet. Report the real unsupported-service NTSTATUS;
         * never claim success with untouched or invented kernel data. */
        *result = UINT32_C(0xc0000002); /* STATUS_NOT_IMPLEMENTED */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "msacm32.dll") && win_equal(name, "acmStreamOpen")) {
        /* There are no guest ACM converters. The caller can select its own decoder. */
        if (arg[1]) *result = 5u; /* MMSYSERR_INVALHANDLE */
        else if (!arg[2] || !arg[3] || (!arg[0] && !(arg[7] & 1u))) *result = 11u; /* MMSYSERR_INVALPARAM */
        else *result = 512u; /* ACMERR_NOTPOSSIBLE */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "winmm.dll") && win_equal(name, "mixerGetNumDevs")) return XXEMUL_STATUS_OK;
    if (win_equal(api->module, "winmm.dll") && win_equal(name, "mixerOpen")) {
        *result = arg[0] ? 6u : 11u; /* MMSYSERR_NODRIVER / MMSYSERR_INVALPARAM */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "winmm.dll") &&
        (win_equal(name, "timeBeginPeriod") || win_equal(name, "timeEndPeriod"))) {
        const uint32_t period = (uint32_t)arg[0];
        const int begin = win_equal(name, "timeBeginPeriod");
        *result = 97u; /* TIMERR_NOCANDO */
        if (!period || period > UINT16_MAX) return XXEMUL_STATUS_OK;
        if (begin && !process->multimedia_period_requests)
            process->multimedia_period_requests = calloc((size_t)UINT16_MAX + 1u, sizeof(*process->multimedia_period_requests));
        if (!process->multimedia_period_requests) return XXEMUL_STATUS_OK;
        uint32_t *requests = &process->multimedia_period_requests[period];
        /* Period requests belong to the guest process and leave the
         * deterministic clock and host timer resolution alone. */
        if (begin && *requests != UINT32_MAX) {
            ++*requests;
            *result = 0u;
        } else if (!begin && *requests) {
            --*requests;
            *result = 0u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetTickCount") == 0 || strcmp(name, "GetTickCount64") == 0 || strcmp(name, "timeGetTime") == 0) {
        /* Windows exposes a coarse (~10-16 ms) wall clock: two calls issued
         * back to back return the same value, and protectors rely on that
         * (UPX Lock 1.0 silently exits when two consecutive reads differ).
         * Report a clock advanced by emulated instructions (tick_clock in
         * xxemul_windows_try_step), never by the API call itself; the
         * scheduler keeps scheduler_tick for thread deadlines. */
        uint64_t clock = 1000u + process->tick_clock / 1000u; /* ~1 tick unit per 1000 emulated instructions (~Windows 10-16 ms granularity) */
        process->virtual_tick = (uint32_t)clock;
        *result = strcmp(name, "GetTickCount64") == 0 ? clock : process->virtual_tick;
        if (word_size == 4u && strcmp(name, "GetTickCount64") == 0) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(clock >> 32u);
        return XXEMUL_STATUS_OK;
    }

    if (strcmp(name, "Sleep") == 0 || strcmp(name, "SleepEx") == 0) {
        if (strcmp(name, "SleepEx") == 0 && arg[1]) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SwitchToThread") == 0) {
        size_t index;
        for (index = 0u; index < WIN_MAX_THREADS; ++index)
            if (index != process->thread_current && process->threads[index].active && !process->threads[index].blocked && !process->threads[index].suspended) {
                *result = 1u;
                break;
            }
        return XXEMUL_STATUS_OK;
    }

    if (strcmp(name, "GetCurrentProcessId") == 0 || strcmp(name, "GetCurrentThreadId") == 0) {
        *result = strcmp(name, "GetCurrentThreadId") == 0 ? process->threads[process->thread_current].id : process->process_id;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetVersion") == 0) {
        *result = (WIN_OS_VERSION_BUILD << 16u) | (WIN_OS_VERSION_MINOR << 8u) | WIN_OS_VERSION_MAJOR;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetProcessVersion")) {
        xxemul_windows *target = process;
        if ((uint32_t)arg[0] && (uint32_t)arg[0] != process->process_id) {
            xxemul_windows *root = process->process_tree ? process->process_tree->root : process;
            target = win_process_by_id(root, (uint32_t)arg[0], 0u);
        }
        if (!target || (word_size == 4u && win_word_size(target->emulator) != 4u)) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        *result = ((uint32_t)target->image_subsystem_major << 16u) | target->image_subsystem_minor;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetFileVersionInfoSizeA") || win_equal(name, "GetFileVersionInfoSizeW"))
        return win_file_version_info(process, arg, 1, win_suffix(name, "W"), result);
    if (win_equal(name, "GetFileVersionInfoA") || win_equal(name, "GetFileVersionInfoW"))
        return win_file_version_info(process, arg, 0, win_suffix(name, "W"), result);
    if (win_equal(name, "VerQueryValueA") || win_equal(name, "VerQueryValueW"))
        return win_file_version_query(process, arg, win_suffix(name, "W"), word_size, result);
    if (strcmp(name, "CreateProcessA") == 0 || strcmp(name, "CreateProcessW") == 0)
        return win_start_guest_process(process, arg, win_suffix(name, "W"), 0, result);
    if (strcmp(name, "WinExec") == 0) return win_exec(process, arg, result);
    if (strcmp(name, "EnumProcesses") == 0 || strcmp(name, "K32EnumProcesses") == 0)
        return win_enum_processes(process, arg, result);
    if (strcmp(name, "EnumProcessModules") == 0 || strcmp(name, "K32EnumProcessModules") == 0)
        return win_enum_process_modules(process, arg, result);
    if (win_prefix(name, "GetModuleBaseName") || win_prefix(name, "K32GetModuleBaseName"))
        return win_process_module_name(process, arg, 1, win_suffix(name, "W"), result);
    if (win_prefix(name, "GetModuleFileNameEx") || win_prefix(name, "K32GetModuleFileNameEx"))
        return win_process_module_name(process, arg, 0, win_suffix(name, "W"), result);
    if (strcmp(name, "CreatePipe") == 0) {
        size_t r = WIN_MAX_HANDLES, w = WIN_MAX_HANDLES, i;
        for (i = 0; i < WIN_MAX_HANDLES; ++i) {
            if (!process->handles[i].in_use) {
                if (r == WIN_MAX_HANDLES) r = i;
                else if (w == WIN_MAX_HANDLES) {
                    w = i;
                    break;
                }
            }
        }
        if (r == WIN_MAX_HANDLES || w == WIN_MAX_HANDLES) {
            process->last_error = 4u;
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
        memset(&process->handles[r], 0, sizeof(process->handles[r]));
        process->handles[r].kind = WIN_HANDLE_FILE;
        process->handles[r].references = 1u;
        process->handles[r].root_slot = (uint16_t)w;
        process->handles[r].in_use = 1u;

        memset(&process->handles[w], 0, sizeof(process->handles[w]));
        process->handles[w].kind = WIN_HANDLE_FILE;
        process->handles[w].references = 1u;
        process->handles[w].root_slot = (uint16_t)r;
        process->handles[w].in_use = 1u;

        if (arg[0] != 0) win_store(process, arg[0], word_size, 0x100u + r);
        if (arg[1] != 0) win_store(process, arg[1], word_size, 0x100u + w);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "PeekNamedPipe") == 0) {
        uint32_t avail = 0u, copied = 0u;
        win_handle *peeked = win_handle_at(process, arg[0]);
        *result = 0u;
        /* Standard handles (0x10..0x12) behave as empty byte pipes; anything
         * else must be a live file/pipe handle. */
        if ((peeked == NULL || peeked->kind != WIN_HANDLE_FILE) && !(arg[0] >= 0x10u && arg[0] <= 0x12u)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        io = peeked != NULL ? peeked->io : NULL;
        if (io != NULL) {
            int64_t total = xx_io_size(io);
            int64_t cur = xx_io_tell(io);
            if (cur >= 0 && total > cur) avail = (uint64_t)(total - cur) > UINT32_MAX ? UINT32_MAX : (uint32_t)(total - cur);
        }
        if (arg[1] != 0 && avail > 0 && (uint32_t)arg[2] > 0) {
            uint32_t to_read = (uint32_t)arg[2] < avail ? (uint32_t)arg[2] : avail;
            uint8_t *tmp = (uint8_t *)malloc(to_read);
            int64_t pos = xx_io_tell(io);
            ssize_t got;
            if (tmp == NULL) {
                process->last_error = 8u;
                return XXEMUL_STATUS_OK;
            }
            got = xx_io_read(io, tmp, to_read);
            if (xx_io_seek64(io, pos, SEEK_SET) != 0 || got < 0) {
                free(tmp);
                process->last_error = 6u;
                return XXEMUL_STATUS_OK;
            }
            if (got > 0 && !win_write(process, arg[1], tmp, (size_t)got)) {
                free(tmp);
                process->last_error = 998u;
                return XXEMUL_STATUS_OK;
            }
            copied = (uint32_t)got;
            free(tmp);
        }
        /* Byte-mode pipes: lpBytesLeftThisMessage is always zero. */
        if ((arg[3] != 0 && !win_store(process, arg[3], 4u, copied)) || (arg[4] != 0 && !win_store(process, arg[4], 4u, avail)) ||
            (arg[5] != 0 && !win_store(process, arg[5], 4u, 0u))) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetExitCodeProcess") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        win_child_process *child = win_child_at(process, entry);
        uint32_t code = child ? (child->finished ? child->exit_code : 259u) : (process->process_terminated ? process->exit_code : 259u);
        if ((!child && !win_is_current_process_handle(process, arg[0], word_size)) || (entry && entry->kind != WIN_HANDLE_PROCESS)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[1] || !win_memory_span(process, arg[1], 4u)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        (void)win_store(process, arg[1], 4u, code);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetProcessId") == 0 || strcmp(name, "GetThreadId") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        win_child_process *child = win_child_at(process, entry);
        int thread = win_equal(name, "GetThreadId");
        if (child && entry->kind == (thread ? WIN_HANDLE_THREAD : WIN_HANDLE_PROCESS)) *result = thread ? child->thread_id : child->process_id;
        else if (thread && win_is_current_thread_handle(process, arg[0], word_size)) *result = entry ? entry->object_id : process->threads[process->thread_current].id;
        else if (!thread && win_is_current_process_handle(process, arg[0], word_size)) *result = process->process_id;
        else process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "TerminateProcess") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        win_child_process *child = win_child_at(process, entry);
        if (child && entry->kind == WIN_HANDLE_PROCESS) {
            win_child_finish(child, (uint32_t)arg[1]);
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        if (win_is_current_process_handle(process, arg[0], word_size)) {
            win_runtime_abandon_process(process);
            process->process_terminated = 1u;
            process->exit_code = (uint32_t)arg[1];
            process->emulator->halted = 1u;
            return XXEMUL_STATUS_HALTED;
        }
        process->last_error = 6u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "TerminateThread") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        size_t slot, frame;
        if (!entry || entry->kind != WIN_HANDLE_THREAD) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (entry->child_slot) {
            process->last_error = 50u;
            return XXEMUL_STATUS_OK;
        }
        if (entry->thread_finished) {
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        slot = entry->thread_slot;
        if (slot >= WIN_MAX_THREADS || !process->threads[slot].active || process->threads[slot].id != entry->object_id) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        for (frame = 0u; frame < process->dll_depth; ++frame)
            if (process->dll_frames[frame].owner_id == process->threads[slot].id) {
                process->last_error = 170u;
                return XXEMUL_STATUS_OK;
            }
        if (slot == process->thread_current) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* handled before API dispatch */
        win_thread_end(process, slot, (uint32_t)arg[1]);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DuplicateHandle") == 0) {
        if (arg[3] != 0) win_store(process, arg[3], word_size, arg[1]);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "VerSetConditionMask")) {
        int x86_stack = process->emulator->mode == XXEMUL_MODE_X86_32;
        uint64_t mask = arg[0] | UINT64_C(0x8000000000000000);
        if (x86_stack) mask |= arg[1] << 32u;
        uint32_t types = (uint32_t)arg[x86_stack ? 2u : 1u];
        uint64_t operation = arg[x86_stack ? 3u : 2u] & 7u;
        for (unsigned bit = 8u; bit-- > 0u;) if (types & (1u << bit)) {
            mask |= operation << (bit * 3u);
            break;
        }
        if (x86_stack) process->emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(mask >> 32u);
        *result = mask;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "VerifyVersionInfoA") || win_equal(name, "VerifyVersionInfoW")) {
        uint64_t mask = arg[2];
        if (process->emulator->mode == XXEMUL_MODE_X86_32) mask |= arg[3] << 32u;
        return win_verify_version(process, arg[0], (uint32_t)arg[1], mask, win_suffix(name, "W"), result);
    }
    if (strcmp(name, "GetVersionExA") == 0 || strcmp(name, "GetVersionExW") == 0) {
        uint8_t bytes[284] = {0};
        uint64_t length;
        size_t basic = win_suffix(name, "W") ? 276u : 148u;
        if (!arg[0] || !win_load(process, arg[0], 4u, &length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (length != basic && length != basic + 8u) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_memory_span(process, arg[0], length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_put32(bytes, (uint32_t)length);
        win_put32(bytes + 4u, WIN_OS_VERSION_MAJOR);
        win_put32(bytes + 8u, WIN_OS_VERSION_MINOR);
        win_put32(bytes + 12u, WIN_OS_VERSION_BUILD);
        win_put32(bytes + 16u, 2u);
        if (length != basic) bytes[basic + 6u] = 1u; /* VER_NT_WORKSTATION */
        if (!win_write(process, arg[0], bytes, (size_t)length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SysAllocStringByteLen") || win_equal(name, "SysAllocString")) {
        uint32_t length;
        uint64_t allocation;
        if (win_equal(name, "SysAllocString")) {
            if (!arg[0]) return XXEMUL_STATUS_OK;
            for (length = 0u; length < WIN_MAX_IO; length += 2u) {
                uint64_t character;
                if (!win_load(process, arg[0] + length, 2u, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!character) break;
            }
            if (length == WIN_MAX_IO) return XXEMUL_STATUS_OK;
        } else length = (uint32_t)arg[1];
        if (arg[0] && length && !win_memory_span(process, arg[0], length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (arg[0] && length && !xxemul_windows_memory_access(process, arg[0], length, 0u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        allocation = win_heap_alloc(process, (uint64_t)length + 6u);
        if (!allocation) return XXEMUL_STATUS_OK;
        if (!xxemul_windows_memory_access(process, allocation, (uint64_t)length + 6u, 1u, 1)) {
            win_find_allocation(process, allocation)->active = 0u;
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        /* Binary BSTR data is copied verbatim, including embedded NULs and
         * odd byte counts. A NULL source deliberately leaves it uninitialized. */
        if (!win_store(process, allocation, 4u, length) || !win_store(process, allocation + 4u + length, 2u, 0u)) {
            win_allocation *block = win_find_allocation(process, allocation);
            if (block) block->active = 0u;
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (arg[0] && length)
            memmove(process->emulator->region_data + (size_t)(allocation + 4u - process->emulator->region_address),
                    process->emulator->region_data + (size_t)(arg[0] - process->emulator->region_address), length);
        *result = allocation + 4u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SysStringByteLen") || win_equal(name, "SysStringLen")) {
        if (!win_bstr_byte_length(process, arg[0], result)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (win_equal(name, "SysStringLen")) *result /= 2u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SysAllocStringLen") == 0) {
        uint64_t psz = arg[0];
        uint32_t len = (uint32_t)arg[1];
        uint32_t byte_len = len * 2u;
        uint64_t alloc = win_heap_alloc(process, (uint64_t)byte_len + 6u);
        if (alloc == 0) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        win_store(process, alloc, 4u, byte_len);
        uint64_t bstr = alloc + 4u;
        if (psz != 0) {
            uint8_t buf[512];
            uint32_t copied = 0;
            while (copied < byte_len) {
                uint32_t chunk = byte_len - copied;
                if (chunk > (uint32_t)sizeof(buf)) chunk = (uint32_t)sizeof(buf);
                if (!win_read(process, psz + copied, buf, chunk)) break;
                win_write(process, bstr + copied, buf, chunk);
                copied += chunk;
            }
        }
        win_store(process, bstr + byte_len, 2u, 0u);
        *result = bstr;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SysFreeString") == 0) {
        win_bstr_free(process, arg[0]);
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SysReAllocStringLen") == 0) {
        uint64_t pbstr = arg[0];
        uint64_t psz = arg[1];
        uint32_t len = (uint32_t)arg[2];
        if (pbstr == 0) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        uint32_t byte_len = len * 2u;
        uint64_t alloc = win_heap_alloc(process, (uint64_t)byte_len + 6u);
        if (alloc == 0) {
            *result = 0;
            return XXEMUL_STATUS_OK;
        }
        win_store(process, alloc, 4u, byte_len);
        uint64_t bstr = alloc + 4u;
        if (psz != 0) {
            uint8_t buf[512];
            uint32_t copied = 0;
            while (copied < byte_len) {
                uint32_t chunk = byte_len - copied;
                if (chunk > (uint32_t)sizeof(buf)) chunk = (uint32_t)sizeof(buf);
                if (!win_read(process, psz + copied, buf, chunk)) break;
                win_write(process, bstr + copied, buf, chunk);
                copied += chunk;
            }
        }
        win_store(process, bstr + byte_len, 2u, 0u);
        uint64_t old_bstr = 0;
        win_load(process, pbstr, word_size, &old_bstr);
        if (old_bstr >= 4u) {
            win_allocation *allocation = win_find_allocation(process, old_bstr - 4u);
            if (allocation != NULL) allocation->active = 0u;
        }
        win_store(process, pbstr, word_size, bstr);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCurrentProcess") == 0) {
        *result = (uint64_t)(int64_t)-1;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetCurrentThread") == 0) {
        *result = (uint64_t)(int64_t)-2;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetConsoleCP") == 0) {
        *result = 1252u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetUserDefaultLCID") || win_equal(name, "GetSystemDefaultLCID") || win_equal(name, "GetThreadLocale") ||
        win_equal(name, "GetUserDefaultLangID") || win_equal(name, "GetSystemDefaultLangID") ||
        win_equal(name, "GetUserDefaultUILanguage") || win_equal(name, "GetSystemDefaultUILanguage") || win_equal(name, "GetThreadUILanguage")) {
        *result = WIN_DEFAULT_LANGID;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetThreadLocale") == 0 || strcmp(name, "SetConsoleCP") == 0 || strcmp(name, "SetConsoleActiveScreenBuffer") == 0 ||
        strcmp(name, "FlushConsoleInputBuffer") == 0 || strcmp(name, "SetConsoleScreenBufferSize") == 0 || strcmp(name, "SetConsoleWindowInfo") == 0 ||
        strcmp(name, "AllocConsole") == 0 || strcmp(name, "FreeConsole") == 0 || strcmp(name, "FreeLibrary") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetNumberOfConsoleMouseButtons") == 0) {
        if (arg[0] != 0) win_store(process, arg[0], 4u, 3u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetTimeZoneInformation") == 0) {
        if (arg[0] == 0u) {
            process->last_error = 87u; /* ERROR_INVALID_PARAMETER */
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
#if defined(_WIN32)
        /* This Windows structure has the same 172-byte layout on all guest ABIs. */
        TIME_ZONE_INFORMATION zone = {0};
        DWORD status = GetTimeZoneInformation(&zone);
        *result = status;
        if (status == TIME_ZONE_ID_INVALID) {
            process->last_error = GetLastError();
            return XXEMUL_STATUS_OK;
        }
        if (!win_write(process, arg[0], &zone, sizeof(zone))) return XXEMUL_STATUS_ADDRESS_FAULT;
#else
        uint8_t zone[172] = {0};
        char abbreviation[32];
        time_t instant = time(NULL);
        struct tm local, utc;
        int days, offset_seconds;
        if (instant == (time_t)-1 || localtime_r(&instant, &local) == NULL || gmtime_r(&instant, &utc) == NULL) {
            process->last_error = 31u; /* ERROR_GEN_FAILURE */
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        days = local.tm_yday - utc.tm_yday;
        if (local.tm_year != utc.tm_year) days = local.tm_year > utc.tm_year ? 1 : -1;
        offset_seconds = (((days * 24 + local.tm_hour - utc.tm_hour) * 60 + local.tm_min - utc.tm_min) * 60) + local.tm_sec - utc.tm_sec;
        win_put32(zone, (uint32_t)(-offset_seconds / 60));
        if (strftime(abbreviation, sizeof(abbreviation), "%Z", &local) != 0u)
            win_profile_utf16((const uint8_t *)abbreviation, strlen(abbreviation), zone + 4u);
        /* The POSIX clock supplies the effective bias, without Windows transition rules. */
        *result = 0u; /* TIME_ZONE_ID_UNKNOWN */
        if (!win_write(process, arg[0], zone, sizeof(zone))) return XXEMUL_STATUS_ADDRESS_FAULT;
#endif
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetLocalTime") == 0) {
        uint8_t bytes[16];
        if (arg[0] == 0u || !win_memory_span(process, arg[0], sizeof(bytes))) return XXEMUL_STATUS_ADDRESS_FAULT;
#if defined(_WIN32)
        SYSTEMTIME st;
        GetLocalTime(&st);
        win_put16(bytes, st.wYear);
        win_put16(bytes + 2u, st.wMonth);
        win_put16(bytes + 4u, st.wDayOfWeek);
        win_put16(bytes + 6u, st.wDay);
        win_put16(bytes + 8u, st.wHour);
        win_put16(bytes + 10u, st.wMinute);
        win_put16(bytes + 12u, st.wSecond);
        win_put16(bytes + 14u, st.wMilliseconds);
#else
        struct timespec now;
        struct tm local;
        /* Derive the local calendar and milliseconds from the same host instant.
         * A failed host conversion must not become a successful zero calendar. */
        if (clock_gettime(CLOCK_REALTIME, &now) != 0 || localtime_r(&now.tv_sec, &local) == NULL || local.tm_year < -299 || local.tm_year > 28927)
            return XXEMUL_STATUS_IO_ERROR;
        win_put16(bytes, (uint16_t)(local.tm_year + 1900));
        win_put16(bytes + 2u, (uint16_t)(local.tm_mon + 1));
        win_put16(bytes + 4u, (uint16_t)local.tm_wday);
        win_put16(bytes + 6u, (uint16_t)local.tm_mday);
        win_put16(bytes + 8u, (uint16_t)local.tm_hour);
        win_put16(bytes + 10u, (uint16_t)local.tm_min);
        win_put16(bytes + 12u, (uint16_t)local.tm_sec);
        win_put16(bytes + 14u, (uint16_t)(now.tv_nsec / 1000000L));
#endif
        if (!win_write(process, arg[0], bytes, sizeof(bytes))) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetACP") == 0 || strcmp(name, "GetOEMCP") == 0 || strcmp(name, "GetConsoleOutputCP") == 0) {
        *result = 1252u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetConsoleCursorInfo") == 0) {
        if (arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[1], 4u, process->console_cursor_size) || !win_store(process, arg[1] + 4u, 4u, process->console_cursor_visible))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "ReadConsoleInputA") || win_equal(name, "ReadConsoleInputW"))
        return win_console_read_input(process, arg, result, win_suffix(name, "W"));
    if (win_equal(name, "WriteConsoleOutputAttribute") || win_equal(name, "FillConsoleOutputCharacterA"))
        return win_console_update_cells(process, arg, result, win_equal(name, "WriteConsoleOutputAttribute"));
    if (strcmp(name, "WriteConsoleOutputA") == 0) return win_console_transfer(process, arg, result, 0);
    if (strcmp(name, "ReadConsoleOutputA") == 0) return win_console_transfer(process, arg, result, 1);
    if (strcmp(name, "ScrollConsoleScreenBufferA") == 0) return win_console_scroll(process, arg, result);
    if (strcmp(name, "GetConsoleScreenBufferInfo") == 0) {
        uint8_t info[22] = {0};
        uint16_t fields[] = {80u, 25u, process->console_cursor_x, process->console_cursor_y, process->console_attributes, 0u, 0u, 79u, 24u, 80u, 25u};
        size_t index;
        if (arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        for (index = 0; index < 11u; ++index) {
            info[index * 2u] = (uint8_t)fields[index];
            info[index * 2u + 1u] = (uint8_t)(fields[index] >> 8);
        }
        if (!win_write(process, arg[1], info, sizeof(info))) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetConsoleCursorInfo") == 0) {
        uint64_t size, visible;
        if (arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_load(process, arg[1], 4u, &size) || !win_load(process, arg[1] + 4u, 4u, &visible)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (size == 0u || size > 100u) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        process->console_cursor_size = (uint8_t)size;
        process->console_cursor_visible = (uint8_t)(visible != 0u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetConsoleCursorPosition") == 0) {
        uint16_t x = (uint16_t)arg[1];
        uint16_t y = (uint16_t)(arg[1] >> 16);
        if (arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (x >= 80u || y >= 25u) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
        process->console_cursor_x = x;
        process->console_cursor_y = y;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetConsoleTextAttribute") == 0) {
        if (arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        process->console_attributes = (uint16_t)arg[1];
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetConsoleMode") == 0) {
        if (arg[0] < 0x10u || arg[0] > 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[1], 4u, arg[0] == 0x10u ? process->console_input_mode : process->console_output_mode)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetConsoleMode") == 0) {
        if (arg[0] < 0x10u || arg[0] > 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[0] == 0x10u) process->console_input_mode = (uint32_t)arg[1];
        else process->console_output_mode = (uint32_t)arg[1];
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetStartupInfoA") == 0 || strcmp(name, "GetStartupInfoW") == 0) {
        uint8_t startup[104] = {0};
        size_t count = word_size == 8u ? 104u : 68u, j, k;
        if (!arg[0] || !win_memory_span(process, arg[0], count)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_put32(startup, (uint32_t)count);
        win_put32(startup + (word_size == 8u ? 60u : 44u), process->startup_flags);
        startup[word_size == 8u ? 64u : 48u] = (uint8_t)process->startup_show;
        startup[word_size == 8u ? 65u : 49u] = (uint8_t)(process->startup_show >> 8u);
        for (j = 0u; j < 3u; ++j)
            for (k = 0u; k < word_size; ++k) startup[(word_size == 8u ? 80u : 56u) + j * word_size + k] = (uint8_t)((UINT64_C(0x10) + j) >> (k * 8u));
        if (!win_write(process, arg[0], startup, count)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GlobalMemoryStatus") == 0 || strcmp(name, "GlobalMemoryStatusEx") == 0) {
        uint8_t bytes[64] = {0};
        int extended = strcmp(name, "GlobalMemoryStatusEx") == 0;
        unsigned field_width = extended ? 8u : word_size;
        unsigned length = extended ? 64u : 8u + 6u * field_width;
        uint64_t total = process->emulator->region_size;
        uint64_t available = process->heap_cursor < process->heap_limit ? process->heap_limit - process->heap_cursor : 0u;
        uint64_t values[7];
        size_t index;
        unsigned byte;
        uint32_t load;
        if (extended) {
            uint64_t requested;
            if (!win_load(process, arg[0], 4u, &requested)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (requested != length) {
                process->last_error = 87u;
                return XXEMUL_STATUS_OK;
            }
        }
        /* The guest has one bounded mapped-memory budget, no modeled swap.
         * Only unused heap space and tracked reusable blocks are available;
         * image, stack and runtime reservations stay charged. No host RAM is
         * reported as capacity that the guest allocator cannot supply. */
        for (index = 0u; index < process->allocation_count; ++index) {
            const win_allocation *allocation = win_allocation_at(process, index);
            if (!allocation->active && allocation->capacity <= total - available) available += allocation->capacity;
        }
        if (available > total) available = total;
        load = total ? (uint32_t)((long double)(total - available) * 100.0L / (long double)total) : 100u;
        win_put32(bytes, length);
        win_put32(bytes + 4u, load);
        values[0] = total;
        values[1] = available;
        values[2] = total;
        values[3] = available;
        values[4] = total;
        values[5] = available;
        values[6] = 0u;
        for (index = 0u; index < (extended ? 7u : 6u); ++index) {
            uint64_t value = values[index];
            if (field_width == 4u && value > UINT32_MAX) value = UINT32_MAX;
            for (byte = 0u; byte < field_width; ++byte) bytes[8u + index * field_width + byte] = (uint8_t)(value >> (byte * 8u));
        }
        if (!win_write(process, arg[0], bytes, length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (extended) *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "IsWow64Process") == 0) {
        win_handle *entry = win_handle_at(process, arg[0]);
        win_child_process *child = win_child_at(process, entry);
        uint64_t pseudo = word_size == 8u ? UINT64_MAX : UINT32_MAX;
        if (arg[0] != pseudo && (!entry || entry->kind != WIN_HANDLE_PROCESS || (!child && !win_is_current_process_handle(process, arg[0], word_size)))) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        /* OpenProcess retains requested process rights. Pseudo and newly
         * created process handles carry full access in this owned profile. */
        if (entry && !(entry->process_access & (0x1400u | 0x10000000u | 0x02000000u | 0x80000000u))) {
            process->last_error = 5u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[1] || !win_memory_span(process, arg[1], 4u) || !xxemul_windows_memory_access(process, arg[1], 4u, 1u, 0)) {
            process->last_error = 998u;
            return XXEMUL_STATUS_OK;
        }
        const xxemul *target = child && child->emulator ? child->emulator : process->emulator;
        int wow64 = target->windows_native_amd64 && target->mode == XXEMUL_MODE_X86_32;
        if (!win_store(process, arg[1], 4u, (uint32_t)wow64)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetSystemInfo") == 0 || strcmp(name, "GetNativeSystemInfo") == 0) {
        uint8_t bytes[48] = {0};
        int wide = word_size == 8u;
        size_t length = wide ? 48u : 36u;
        int amd64 = wide || (process->emulator->windows_native_amd64 &&
                            strcmp(name, "GetNativeSystemInfo") == 0);
        /* SYSTEM_INFO keeps the caller's pointer width for either query. */
        if (!arg[0] || !win_memory_span(process, arg[0], length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_put16(bytes, (uint16_t)(amd64 ? 9u : 0u));
        win_put32(bytes + 4u, 0x1000u);
        if (wide) {
            win_put64(bytes + 8u, UINT64_C(0x10000));
            win_put64(bytes + 16u, UINT64_C(0x7ffffffeffff));
            win_put64(bytes + 24u, UINT64_C(0xf));
        } else {
            win_put32(bytes + 8u, 0x10000u);
            win_put32(bytes + 12u, 0x7ffeffffu);
            win_put32(bytes + 16u, 0xfu);
        }
        win_put32(bytes + (wide ? 32u : 20u), 4u);
        win_put32(bytes + (wide ? 36u : 24u), amd64 ? 8664u : 586u);
        win_put32(bytes + (wide ? 40u : 28u), (uint32_t)WIN_ALLOCATION_GRANULARITY);
        win_put16(bytes + (wide ? 44u : 32u), 6u);
        if (!win_write(process, arg[0], bytes, length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetActiveProcessorGroupCount") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetActiveProcessorCount") == 0) {
        *result = 4u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "QueryPerformanceFrequency") == 0) {
        if (!win_store(process, arg[0], 8u, 1000000u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "QueryPerformanceCounter") == 0) {
        process->scheduler_tick += 500u;
        process->virtual_tick = (uint32_t)process->scheduler_tick;
        if (!win_store(process, arg[0], 8u, process->scheduler_tick * 1000u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "malloc") == 0 || strcmp(name, "calloc") == 0 || strcmp(name, "??2@YAPAXI@Z") == 0) {
        uint64_t bytes = arg[0];
        xxemul_status fill_status;
        if (strcmp(name, "calloc") == 0) {
            if (arg[1] != 0u && bytes > UINT64_MAX / arg[1]) {
                return win_crt_errno(process, 12u);
            }
            bytes *= arg[1];
        }
        *result = win_heap_alloc(process, bytes);
        if (*result == 0u) return win_crt_errno(process, 12u);
        if (strcmp(name, "calloc") == 0) {
            fill_status = win_crt_fill(process, *result, 0u, bytes);
            if (fill_status != XXEMUL_STATUS_OK) return fill_status;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "free") == 0 || strcmp(name, "??3@YAXPAX@Z") == 0) {
        win_allocation *allocation;
        if (arg[0] == 0u) return XXEMUL_STATUS_OK;
        allocation = win_find_allocation(process, arg[0]);
        if (allocation == NULL) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        allocation->active = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "realloc") == 0) {
        win_allocation *allocation;
        xxemul_status copy_status;
        uint64_t old_size;
        if (arg[0] == 0u) {
            *result = win_heap_alloc(process, arg[1]);
            return *result != 0u ? XXEMUL_STATUS_OK : win_crt_errno(process, 12u);
        }
        allocation = win_find_allocation(process, arg[0]);
        if (allocation == NULL) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (arg[1] == 0u) {
            allocation->active = 0u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[1] <= allocation->size) {
            allocation->size = arg[1];
            *result = arg[0];
            return XXEMUL_STATUS_OK;
        }
        old_size = allocation->size;
        *result = win_heap_alloc(process, arg[1]);
        if (*result == 0u) return win_crt_errno(process, 12u);
        copy_status = win_crt_copy(process, *result, arg[0], old_size);
        if (copy_status != XXEMUL_STATUS_OK) return copy_status;
        allocation->active = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "memcpy") == 0 || strcmp(name, "memmove") == 0) {
        xxemul_status copy_status = win_crt_copy(process, arg[0], arg[1], arg[2]);
        if (copy_status == XXEMUL_STATUS_OK) *result = arg[0];
        return copy_status;
    }
    if (win_equal(name, "memcpy_s")) {
        if (!arg[3]) return XXEMUL_STATUS_OK;
        if (arg[0] && arg[2] && arg[3] <= arg[1]) return win_crt_copy(process, arg[0], arg[2], arg[3]);
        if (arg[0]) {
            xxemul_status fill_status = win_crt_fill(process, arg[0], 0u, arg[1]);
            if (fill_status != XXEMUL_STATUS_OK) return fill_status;
        }
        *result = !arg[0] || !arg[2] ? 22u : 34u;
        return win_crt_errno(process, (uint32_t)*result);
    }
    if (strcmp(name, "memset") == 0) {
        xxemul_status fill_status = win_crt_fill(process, arg[0], (uint8_t)arg[1], arg[2]);
        if (fill_status == XXEMUL_STATUS_OK) *result = arg[0];
        return fill_status;
    }
    if (strcmp(name, "memcmp") == 0 || strcmp(name, "memchr") == 0) {
        uint8_t first[4096], second[4096];
        uint64_t offset;
        if (arg[2] > WIN_MAX_IO) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (offset = 0u; offset < arg[2];) {
            size_t chunk = (size_t)(arg[2] - offset > sizeof(first) ? sizeof(first) : arg[2] - offset);
            if (!win_read(process, arg[0] + offset, first, chunk)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (strcmp(name, "memchr") == 0) {
                const uint8_t *found = (const uint8_t *)memchr(first, (uint8_t)arg[1], chunk);
                if (found != NULL) {
                    *result = arg[0] + offset + (size_t)(found - first);
                    return XXEMUL_STATUS_OK;
                }
            } else {
                int difference;
                if (!win_read(process, arg[1] + offset, second, chunk)) return XXEMUL_STATUS_ADDRESS_FAULT;
                difference = memcmp(first, second, chunk);
                if (difference != 0) {
                    *result = (uint32_t)difference;
                    return XXEMUL_STATUS_OK;
                }
            }
            offset += chunk;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "strlen") == 0) {
        uint64_t character;
        for (*result = 0u; *result < WIN_MAX_IO; ++*result) {
            if (!win_load(process, arg[0] + *result, 1u, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (character == 0u) return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "wcslen") == 0) return win_crt_string_length(process, arg[0], 2u, result);
    if (strcmp(name, "strcmp") == 0 || strcmp(name, "strncmp") == 0 || strcmp(name, "_strcmpi") == 0 ||
        strcmp(name, "_stricmp") == 0 || strcmp(name, "_strnicmp") == 0)
        return win_crt_compare_strings(process, arg[0], arg[1], (strcmp(name, "strncmp") == 0 || strcmp(name, "_strnicmp") == 0) ? arg[2] : UINT64_MAX,
                                       (name[0] == '_'), result);
    if (strcmp(name, "strcat") == 0 || strcmp(name, "wcscat") == 0) {
        uint8_t width = name[0] == 'w' ? 2u : 1u;
        uint64_t dest_len, src_len;
        xxemul_status status = win_crt_string_length(process, arg[0], width, &dest_len);
        if (status != XXEMUL_STATUS_OK) return status;
        status = win_crt_string_length(process, arg[1], width, &src_len);
        if (status != XXEMUL_STATUS_OK) return status;
        status = win_crt_copy(process, arg[0] + dest_len * width, arg[1], (src_len + 1u) * width);
        if (status == XXEMUL_STATUS_OK) *result = arg[0];
        return status;
    }
    if (strcmp(name, "strnlen") == 0) {
        uint64_t maxlen = arg[1];
        uint64_t i, ch;
        for (i = 0; i < maxlen; ++i) {
            if (!win_load(process, arg[0] + i, 1u, &ch) || ch == 0) break;
        }
        *result = i;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "wcsnlen") == 0) {
        uint64_t maxlen = arg[1];
        uint64_t i, ch;
        for (i = 0; i < maxlen; ++i) {
            if (!win_load(process, arg[0] + i * 2u, 2u, &ch) || ch == 0) break;
        }
        *result = i;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "isalpha") == 0) {
        *result = isalpha((int)(unsigned char)arg[0]) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "isdigit") == 0) {
        *result = isdigit((int)(unsigned char)arg[0]) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "isspace") == 0) {
        *result = isspace((int)(unsigned char)arg[0]) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "isxdigit") == 0) {
        *result = isxdigit((int)(unsigned char)arg[0]) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "iscntrl") == 0) {
        *result = iscntrl((int)(unsigned char)arg[0]) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ispunct") == 0) {
        *result = ispunct((int)(unsigned char)arg[0]) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "tolower") == 0) {
        *result = (uint32_t)tolower((int)(unsigned char)arg[0]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "toupper") == 0) {
        *result = (uint32_t)toupper((int)(unsigned char)arg[0]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_strupr") == 0) {
        char *string = NULL;
        size_t length = 0u;
        xxemul_status status = win_crt_read_string(process, arg[0], &string, &length);
        if (status != XXEMUL_STATUS_OK || !string) return status;
        for (size_t i = 0u; i < length; ++i) string[i] = (char)toupper((unsigned char)string[i]);
        if (!win_write(process, arg[0], string, length)) status = XXEMUL_STATUS_ADDRESS_FAULT;
        free(string);
        if (status == XXEMUL_STATUS_OK) *result = arg[0];
        return status;
    }
    if (strcmp(name, "strspn") == 0 || strcmp(name, "strpbrk") == 0) {
        char *left = NULL, *right = NULL;
        size_t left_length = 0u, right_length = 0u;
        xxemul_status s = win_crt_read_string(process, arg[0], &left, &left_length);
        if (s != XXEMUL_STATUS_OK || left == NULL) return s;
        s = win_crt_read_string(process, arg[1], &right, &right_length);
        if (s == XXEMUL_STATUS_OK && right != NULL) {
            if (strcmp(name, "strspn") == 0) {
                *result = strspn(left, right);
            } else {
                char *f = strpbrk(left, right);
                *result = f != NULL ? arg[0] + (size_t)(f - left) : 0u;
            }
        }
        free(left);
        free(right);
        return s;
    }
    if (strcmp(name, "strtoll") == 0 || strcmp(name, "strtoull") == 0) {
        char *str = NULL;
        size_t len = 0;
        char *endp = NULL;
        xxemul_status s = win_crt_read_string(process, arg[0], &str, &len);
        if (s != XXEMUL_STATUS_OK || str == NULL) return s;
        if (strcmp(name, "strtoll") == 0) {
            *result = (uint64_t)strtoll(str, &endp, (int)arg[2]);
        } else {
            *result = (uint64_t)strtoull(str, &endp, (int)arg[2]);
        }
        if (arg[1] != 0u && endp != NULL) {
            win_store(process, arg[1], word_size, arg[0] + (size_t)(endp - str));
        }
        free(str);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "mbrlen") == 0) {
        *result = arg[0] != 0 ? 1u : 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "mbrtowc") == 0) {
        uint64_t ch = 0;
        if (arg[1] != 0) {
            win_load(process, arg[1], 1u, &ch);
            if (arg[0] != 0) win_store(process, arg[0], 2u, (uint16_t)ch);
            *result = ch == 0 ? 0u : 1u;
        } else {
            *result = 0u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "wcrtomb") == 0) {
        if (arg[0] != 0) {
            win_store(process, arg[0], 1u, (uint8_t)arg[1]);
            *result = 1u;
        } else {
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "strcpy") == 0 || strcmp(name, "_strdup") == 0 || strcmp(name, "wcscpy") == 0 || strcmp(name, "_wcsdup") == 0) {
        int duplicate = name[0] == '_';
        uint8_t width = name[duplicate ? 1u : 0u] == 'w' ? 2u : 1u;
        uint64_t source = arg[duplicate ? 0u : 1u];
        uint64_t length;
        xxemul_status string_status;
        if (duplicate && width == 2u && source == 0u) return XXEMUL_STATUS_OK;
        string_status = win_crt_string_length(process, source, width, &length);
        if (string_status != XXEMUL_STATUS_OK) return string_status;
        length = (length + 1u) * width;
        if (duplicate) {
            *result = win_heap_alloc(process, length);
            if (*result == 0u) return win_crt_errno(process, 12u);
            string_status = win_crt_copy(process, *result, source, length);
            if (string_status != XXEMUL_STATUS_OK) win_find_allocation(process, *result)->active = 0u;
            return string_status;
        }
        *result = arg[0];
        return win_crt_copy(process, arg[0], source, length);
    }
    if (strcmp(name, "strncpy") == 0 || strcmp(name, "wcsncpy") == 0) {
        uint8_t width = name[0] == 'w' ? 2u : 1u;
        uint64_t total, offset, character;
        if (arg[2] > WIN_MAX_IO / width) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        total = arg[2] * width;
        for (offset = 0u; offset < total; offset += width) {
            if (!win_load(process, arg[1] + offset, width, &character) || !win_store(process, arg[0] + offset, width, character)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (character == 0u) {
                xxemul_status fill_status = win_crt_fill(process, arg[0] + offset + width, 0u, total - offset - width);
                if (fill_status != XXEMUL_STATUS_OK) return fill_status;
                break;
            }
        }
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "strchr") == 0 || strcmp(name, "strrchr") == 0 || strcmp(name, "wcschr") == 0) {
        int last = strcmp(name, "strrchr") == 0;
        uint8_t width = name[0] == 'w' ? 2u : 1u;
        uint16_t sought = width == 2u ? (uint16_t)arg[1] : (uint8_t)arg[1];
        uint64_t offset, ch;
        for (offset = 0u; offset < WIN_MAX_IO; offset += width) {
            if (!win_load(process, arg[0] + offset, width, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (ch == sought) {
                *result = arg[0] + offset;
                if (!last) return XXEMUL_STATUS_OK;
            }
            if (ch == 0u) return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (strcmp(name, "wcsstr") == 0) {
        wchar_t *haystack = NULL, *needle = NULL;
        xxemul_status status = win_crt_read_wide_string(process, arg[1], &needle);
        if (status != XXEMUL_STATUS_OK) return status;
        if (needle[0] == 0) {
            *result = arg[0];
        } else {
            status = win_crt_read_wide_string(process, arg[0], &haystack);
            if (status == XXEMUL_STATUS_OK) {
                const wchar_t *match = wcsstr(haystack, needle);
                if (match != NULL) *result = arg[0] + 2u * (size_t)(match - haystack);
            }
        }
        free(haystack);
        free(needle);
        return status;
    }
    if (strcmp(name, "strstr") == 0 || strcmp(name, "strcspn") == 0) {
        char *left = NULL, *right = NULL;
        size_t left_length = 0u, right_length = 0u;
        xxemul_status string_status = win_crt_read_string(process, arg[0], &left, &left_length);
        if (string_status != XXEMUL_STATUS_OK || left == NULL) return string_status;
        string_status = win_crt_read_string(process, arg[1], &right, &right_length);
        if (string_status == XXEMUL_STATUS_OK && right != NULL) {
            if (strcmp(name, "strstr") == 0) {
                const char *found = strstr(left, right);
                if (found != NULL) *result = arg[0] + (size_t)(found - left);
            } else *result = strcspn(left, right);
        }
        free(left);
        free(right);
        (void)left_length;
        (void)right_length;
        return string_status;
    }
    if (strcmp(name, "getenv") == 0) {
        char *key = NULL;
        size_t length = 0u;
        size_t offset = 0u;
        xxemul_status string_status = win_crt_read_string(process, arg[0], &key, &length);
        if (string_status != XXEMUL_STATUS_OK || key == NULL) return string_status;
        while (offset + 1u < process->environment_size && process->environment_data[offset] != '\0') {
            const char *entry = process->environment_data + offset;
            if (win_environment_match(entry, key)) {
                *result = process->environment_a + offset + strlen(key) + 1u;
                break;
            }
            offset += strlen(entry) + 1u;
        }
        free(key);
        (void)length;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "tolower") == 0 || strcmp(name, "islower") == 0 || strcmp(name, "isspace") == 0 || strcmp(name, "isupper") == 0 || strcmp(name, "isxdigit") == 0) {
        int character = (int32_t)arg[0];
        if (character != -1 && (character < 0 || character > 255)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (strcmp(name, "tolower") == 0) *result = (uint32_t)tolower(character);
        else if (strcmp(name, "islower") == 0) *result = islower(character) != 0;
        else if (strcmp(name, "isspace") == 0) *result = isspace(character) != 0;
        else if (strcmp(name, "isupper") == 0) *result = isupper(character) != 0;
        else *result = isxdigit(character) != 0;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "atoi") == 0) {
        char *end;
        long parsed;
        if (!win_guest_string(process, arg[0], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        parsed = strtol(text, &end, 10);
        *result = end == text ? 0u : (uint32_t)parsed;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "strtol") == 0 || strcmp(name, "strtoul") == 0) return win_crt_parse_number(process, arg, word_size, strcmp(name, "strtoul") == 0, result);
    if (strcmp(name, "_c_exit") == 0 || strcmp(name, "_cexit") == 0) {
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "_exit") == 0) {
        win_runtime_abandon_process(process);
        process->process_terminated = 1u;
        process->exit_code = (uint32_t)arg[0];
        return XXEMUL_STATUS_HALTED;
    }
    if (strcmp(name, "_XcptFilter") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "__dllonexit") == 0) {
        *result = arg[0];
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SetFileApisToOEM") == 0 || strcmp(name, "SetConsoleCtrlHandler") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetLargePageMinimum") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "IsProcessorFeaturePresent") == 0) {
        uint32_t feat = (uint32_t)arg[0];
        if (feat == 2u || feat == 3u || feat == 6u || feat == 8u || feat == 10u || feat == 12u || feat == 13u || feat == 17u) {
            *result = 1u;
        } else if (feat == 14u) {
            *result = process->emulator->mode == XXEMUL_MODE_X86_64 ? 1u : 0u;
        } else {
            *result = 0u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "wcscmp") == 0) {
        uint64_t idx = 0;
        *result = 0;
        for (;; idx += 2u) {
            uint64_t c1 = 0, c2 = 0;
            if (!win_load(process, arg[0] + idx, 2u, &c1) || !win_load(process, arg[1] + idx, 2u, &c2)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (c1 != c2) {
                *result = (uint64_t)(c1 < c2 ? -1 : 1);
                return XXEMUL_STATUS_OK;
            }
            if (c1 == 0) return XXEMUL_STATUS_OK;
        }
    }
    if (win_equal(name, "CharUpperA") || win_equal(name, "CharUpperW")) {
        uint8_t width = win_suffix(name, "W") ? 2u : 1u;
        if (arg[0] < 0x10000u) {
            uint16_t c = width == 2u ? (uint16_t)arg[0] : (uint8_t)arg[0];
            if (c >= 'a' && c <= 'z') c -= 32;
            *result = c;
        } else {
            for (size_t offset = 0u; offset < WIN_MAX_IO; offset += width) {
                uint64_t character;
                if (!win_load(process, arg[0] + offset, width, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (!character) {
                    *result = arg[0];
                    return XXEMUL_STATUS_OK;
                }
                if (character >= 'a' && character <= 'z' && !win_store(process, arg[0] + offset, width, character - 32u))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            return XXEMUL_STATUS_LIMIT_REACHED;
        }
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "GetLogicalDrives") || win_equal(name, "GetLogicalDriveStringsA") || win_equal(name, "GetLogicalDriveStringsW") ||
        win_equal(name, "GetDriveTypeA") || win_equal(name, "GetDriveTypeW") ||
        win_equal(name, "GetDiskFreeSpaceA") || win_equal(name, "GetDiskFreeSpaceW") || win_equal(name, "GetDiskFreeSpaceExA") ||
        win_equal(name, "GetDiskFreeSpaceExW"))
        return win_drive_space_call(process, name, arg, result);
    if (win_equal(name, "GetVolumeInformationA") || win_equal(name, "GetVolumeInformationW")) {
        static const uint8_t fs_name_a[] = "NTFS";
        static const uint8_t fs_name_w[] = {'N', 0, 'T', 0, 'F', 0, 'S', 0, 0, 0};
        int wide = win_suffix(name, "W");
        unsigned error = win_drive_query_status(process, arg[0], wide, 1, 0);
        if (error || (arg[1] && !arg[2]) || (arg[6] && arg[7] < sizeof(fs_name_a))) {
            process->last_error = error ? error : 234u; /* ERROR_MORE_DATA */
            return XXEMUL_STATUS_OK;
        }
        if ((arg[1] && !win_store(process, arg[1], wide ? 2u : 1u, 0u)) ||
            (arg[3] && !win_store(process, arg[3], 4u, 0x12345678u)) ||
            (arg[4] && !win_store(process, arg[4], 4u, 255u)) ||
            (arg[5] && !win_store(process, arg[5], 4u, 0x00000003u)) ||
            (arg[6] && !win_write(process, arg[6], wide ? fs_name_w : fs_name_a, wide ? sizeof(fs_name_w) : sizeof(fs_name_a))))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetFullPathNameA") == 0 || strcmp(name, "GetFullPathNameW") == 0)
        return win_full_path_name_call(process, name, arg, result);
    if (strcmp(name, "GetLongPathNameW") == 0 || strcmp(name, "ExpandEnvironmentStringsW") == 0) {
        uint64_t len = 0;
        for (;; ++len) {
            uint64_t w = 0;
            if (!win_load(process, arg[0] + len * 2u, 2u, &w)) break;
            if (arg[1] != 0 && len < arg[2]) win_store(process, arg[1] + len * 2u, 2u, w);
            if (w == 0) break;
        }
        *result = (uint32_t)len;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LCMapStringW") == 0) {
        int cch_src = (int)arg[3];
        int cch_dest = (int)arg[5];
        if (cch_src <= 0) {
            uint64_t len = 0;
            for (;; ++len) {
                uint64_t w = 0;
                if (!win_load(process, arg[2] + len * 2u, 2u, &w)) break;
                if (w == 0) {
                    ++len;
                    break;
                }
            }
            cch_src = (int)len;
        }
        if (cch_dest == 0 || arg[4] == 0) {
            *result = (uint32_t)cch_src;
            return XXEMUL_STATUS_OK;
        }
        int count = cch_src < cch_dest ? cch_src : cch_dest;
        int i;
        for (i = 0; i < count; ++i) {
            uint64_t w = 0;
            if (!win_load(process, arg[2] + (uint64_t)i * 2u, 2u, &w)) break;
            if ((arg[1] & 0x00000100u) != 0 && w >= 'A' && w <= 'Z') w += 32;
            else if ((arg[1] & 0x00000200u) != 0 && w >= 'a' && w <= 'z') w -= 32;
            win_store(process, arg[4] + (uint64_t)i * 2u, 2u, w);
        }
        *result = (uint32_t)count;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "GetStringTypeW") == 0) {
        int count = (int)arg[2];
        if (count < 0) {
            uint64_t len = 0;
            for (;; ++len) {
                uint64_t w = 0;
                if (!win_load(process, arg[1] + len * 2u, 2u, &w) || w == 0) break;
            }
            count = (int)len;
        }
        if (arg[3] != 0 && count > 0) {
            int i;
            for (i = 0; i < count; ++i) {
                uint64_t w = 0;
                uint16_t type = 0;
                win_load(process, arg[1] + (uint64_t)i * 2u, 2u, &w);
                if ((w >= 'a' && w <= 'z') || (w >= 'A' && w <= 'Z')) type |= 0x0001u | 0x0004u;
                if (w >= '0' && w <= '9') type |= 0x0004u;
                if (w == ' ' || w == '\t' || w == '\r' || w == '\n') type |= 0x0008u;
                win_store(process, arg[3] + (uint64_t)i * 2u, 2u, type);
            }
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "IsValidCodePage") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CompareStringW") == 0 || strcmp(name, "CompareStringA") == 0) {
        int is_wide = strcmp(name, "CompareStringW") == 0;
        int step = is_wide ? 2 : 1;
        uint64_t i = 0;
        int cmp = 0;
        for (;; ++i) {
            uint64_t c1 = 0, c2 = 0;
            int has1 = (arg[3] == (uint64_t)(int64_t)-1) || (i < arg[3]);
            int has2 = (arg[5] == (uint64_t)(int64_t)-1) || (i < arg[5]);
            if (!has1 && !has2) {
                cmp = 0;
                break;
            }
            if (has1) win_load(process, arg[2] + i * (uint64_t)step, (uint8_t)step, &c1);
            if (has2) win_load(process, arg[4] + i * (uint64_t)step, (uint8_t)step, &c2);
            if (arg[1] & 1u) {
                if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
                if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
            }
            if (c1 != c2) {
                cmp = c1 < c2 ? -1 : 1;
                break;
            }
            if (c1 == 0) {
                cmp = 0;
                break;
            }
        }
        *result = cmp < 0 ? 1u : cmp == 0 ? 2u : 3u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "FoldStringW") == 0) {
        int count = (int)arg[2];
        if (count < 0) {
            uint64_t len = 0;
            for (;; ++len) {
                uint64_t w = 0;
                if (!win_load(process, arg[1] + len * 2u, 2u, &w) || w == 0) {
                    ++len;
                    break;
                }
            }
            count = (int)len;
        }
        if (arg[3] != 0 && arg[4] > 0) {
            int n = count < (int)arg[4] ? count : (int)arg[4];
            int i;
            for (i = 0; i < n; ++i) {
                uint64_t w = 0;
                win_load(process, arg[1] + (uint64_t)i * 2u, 2u, &w);
                win_store(process, arg[3] + (uint64_t)i * 2u, 2u, w);
            }
        }
        *result = (uint32_t)count;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "FormatMessageA") || win_equal(name, "FormatMessageW"))
        return win_format_message(process, arg, result, win_suffix(name, "W"));
    if (win_equal(name, "WriteConsoleA")) {
        if (arg[0] != 0x11u && arg[0] != 0x12u) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        *result = win_file_write(process, arg[0], arg[1], (uint32_t)arg[2], arg[3]);
        if (*result) {
            for (uint32_t i = 0; i < (uint32_t)arg[2]; ++i) {
                uint64_t byte;
                if (!win_load(process, arg[1] + i, 1u, &byte)) return XXEMUL_STATUS_ADDRESS_FAULT;
                win_console_put_byte(process, (uint8_t)byte);
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "WriteConsoleW") == 0) {
        *result = win_console_write_w(process, arg[0], arg[1], arg[2], arg[3]);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ReadConsoleW") == 0) {
        if (arg[3] != 0) win_store(process, arg[3], 4u, 0u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CharLowerW") == 0) {
        if (arg[0] < 0x10000u) {
            uint16_t c = (uint16_t)arg[0];
            if (c >= 'A' && c <= 'Z') c += 32;
            *result = c;
        } else {
            uint64_t ptr = arg[0];
            for (;; ptr += 2u) {
                uint64_t w = 0;
                if (!win_load(process, ptr, 2u, &w) || w == 0) break;
                if (w >= 'A' && w <= 'Z') win_store(process, ptr, 2u, w + 32);
            }
            *result = arg[0];
        }
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "CharLowerA")) {
        if (arg[0] < 0x10000u) {
            *result = win_reg_unansi(win_reg_fold(win_reg_ansi((uint8_t)arg[0])));
            return XXEMUL_STATUS_OK;
        }
        for (size_t offset = 0u; offset < WIN_MAX_IO; ++offset) {
            uint64_t value;
            if (!win_load(process, arg[0] + offset, 1u, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (value == 0u) {
                *result = arg[0];
                return XXEMUL_STATUS_OK;
            }
            uint8_t lower = win_reg_unansi(win_reg_fold(win_reg_ansi((uint8_t)value)));
            if (lower != value && !win_store(process, arg[0] + offset, 1u, lower)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        return XXEMUL_STATUS_LIMIT_REACHED;
    }
    if (strcmp(name, "OemToCharBuffW") == 0 || strcmp(name, "CharToOemBuffW") == 0 || strcmp(name, "CharToOemBuffA") == 0 || strcmp(name, "OemToCharBuffA") == 0) {
        int is_w = win_suffix(name, "W");
        size_t bytes = (size_t)arg[2] * (is_w ? 2u : 1u);
        if (arg[0] != arg[1] && bytes > 0 && bytes < WIN_MAX_IO) {
            uint8_t *tmp = (uint8_t *)malloc(bytes);
            if (tmp != NULL) {
                if (win_read(process, arg[0], tmp, bytes)) win_write(process, arg[1], tmp, bytes);
                free(tmp);
            }
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CharToOemA") == 0 || strcmp(name, "OemToCharA") == 0) {
        if (arg[0] != arg[1]) {
            char buf[1024];
            if (win_guest_string(process, arg[0], buf, sizeof(buf), 0)) win_write(process, arg[1], buf, strlen(buf) + 1);
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "RtlPcToFileHeader") == 0) {
        uint64_t base = 0u;
        xxemul_status status = win_image_owner_base(process, arg[0], &base);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!win_store(process, arg[1], word_size, base)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = base;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DeviceIoControl") == 0) {
        if (arg[6] != 0) win_store(process, arg[6], 4u, 0u);
        process->last_error = 1u;
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "BackupRead") == 0 || strcmp(name, "BackupSeek") == 0) {
        process->last_error = 50u;
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "OpenProcessToken") == 0) {
        if (!win_is_current_process_handle(process, arg[0], word_size)) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (!arg[2] || !xxemul_windows_memory_access(process, arg[2], word_size, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        uint32_t previous_error = process->last_error;
        uint64_t token = win_create_sync(process, WIN_HANDLE_TOKEN, 0u, 0u, 0u);
        if (!token) return XXEMUL_STATUS_OK;
        if (!win_store(process, arg[2], word_size, token)) {
            (void)win_close_handle(process, token);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        process->last_error = previous_error;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "InitializeSecurityDescriptor") == 0) {
        uint8_t descriptor[40] = {1u};
        if ((uint32_t)arg[1] != 1u) process->last_error = 1305u; /* ERROR_UNKNOWN_REVISION */
        else if (!win_write(process, arg[0], descriptor, word_size == 8u ? 40u : 20u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        else *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "OpenThreadToken") == 0) {
        process->last_error = win_is_current_thread_handle(process, arg[0], word_size) ? 1008u : 6u; /* ERROR_NO_TOKEN or ERROR_INVALID_HANDLE. */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "CreateWellKnownSid") == 0) {
        uint8_t sid[16] = {1u, 1u, 0u, 0u, 0u, 0u, 0u, 5u};
        size_t length = 12u;
        uint64_t capacity;
        switch ((uint32_t)arg[0]) {
            case 16u: win_put32(sid + 8u, 10u); break; /* Principal Self. */
            case 22u: win_put32(sid + 8u, 18u); break; /* Local System. */
            case 23u: win_put32(sid + 8u, 19u); break; /* Local Service. */
            case 24u: win_put32(sid + 8u, 20u); break; /* Network Service. */
            case 26u:
                sid[1] = 2u;
                length = sizeof(sid);
                win_put32(sid + 8u, 32u);
                win_put32(sid + 12u, 544u); /* Built-in Administrators. */
                break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (!arg[3] || !win_load(process, arg[3], 4u, &capacity)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!arg[2] || capacity < length) {
            if (!win_store(process, arg[3], 4u, length)) return XXEMUL_STATUS_ADDRESS_FAULT;
            process->last_error = 122u; /* ERROR_INSUFFICIENT_BUFFER */
            return XXEMUL_STATUS_OK;
        }
        if (!win_write(process, arg[2], sid, length) || !win_store(process, arg[3], 4u, length)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "SetEntriesInAclW") == 0)
        return win_security_new_acl(process, arg, result);
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "SetSecurityDescriptorDacl") == 0)
        return win_security_set_descriptor(process, arg, WIN_SECURITY_DACL, result);
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "SetSecurityDescriptorOwner") == 0)
        return win_security_set_descriptor(process, arg, WIN_SECURITY_OWNER, result);
    if (win_equal(api->module, "advapi32.dll") && strcmp(name, "SetSecurityDescriptorGroup") == 0)
        return win_security_set_descriptor(process, arg, WIN_SECURITY_GROUP, result);
    if (strcmp(name, "GetTokenInformation") == 0) {
        win_handle *token = win_handle_at(process, arg[0]);
        if (!token || token->kind != WIN_HANDLE_TOKEN) {
            process->last_error = 6u;
            return XXEMUL_STATUS_OK;
        }
        if (arg[1] == 1u || arg[1] == 2u || arg[1] == 20u) return win_account_token_information(process, arg, result);
        if (arg[4] != 0) win_store(process, arg[4], 4u, 4u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "LookupAccountSidA") || win_equal(name, "LookupAccountSidW"))
        return win_account_lookup_sid(process, arg, win_suffix(name, "W"), result);
    if (win_equal(name, "GetUserNameA") || win_equal(name, "GetUserNameW") || win_equal(name, "GetComputerNameA") || win_equal(name, "GetComputerNameW"))
        return win_account_get_name(process, arg, win_prefix(name, "GetUserName"), win_suffix(name, "W"), result);
    if ((win_equal(name, "WNetGetUserA") || win_equal(name, "WNetGetUserW")) && win_equal(api->module, "mpr.dll"))
        return win_account_wnet_get_user(process, arg, win_suffix(name, "W"), result);
    if (win_equal(name, "WSAStartup") && (win_equal(api->module, "ws2_32.dll") || win_equal(api->module, "wsock32.dll"))) {
        /* WSAStartup returns the offline guest networking status directly. */
        *result = 10091u; /* WSASYSNOTREADY */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "Netbios") && win_equal(api->module, "netapi32.dll")) {
        uint64_t command, address, capacity;
        uint64_t completion = word_size == 8u ? 65u : 49u;
        uint64_t code = 0x3fu; /* NRC_OPENERR */
        if (!win_load(process, arg[0], 1u, &command)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (command == 0x37u) { /* NCBENUM */
            if (!win_load(process, arg[0] + word_size, word_size, &address) ||
                !win_load(process, arg[0] + word_size * 2u, 2u, &capacity)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!address || !capacity) code = 1u; /* NRC_BUFLEN */
            else if (!win_store(process, address, 1u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            else code = 0u; /* LANA_ENUM contains zero guest adapters. */
        }
        if (!win_store(process, arg[0] + 1u, 1u, code) || !win_store(process, arg[0] + completion, 1u, code))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = code;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LookupPrivilegeValueW") == 0 || strcmp(name, "LookupPrivilegeValueA") == 0) {
        if (arg[2] != 0) win_store(process, arg[2], 8u, 0x1234u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "AdjustTokenPrivileges") == 0 || strcmp(name, "LsaAddAccountRights") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CheckTokenMembership") == 0) {
        if (arg[2] != 0) win_store(process, arg[2], 4u, 1u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "AllocateAndInitializeSid")) return win_account_sid_allocate(process, arg, result);
    if (win_equal(name, "EqualSid")) return win_account_sid_equal(process, arg, result);
    if (win_equal(name, "FreeSid")) {
        win_allocation *allocation = win_find_allocation(process, arg[0]);
        if (allocation && allocation->heap_owner == WIN_ALLOCATED_SID_OWNER) allocation->active = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LsaClose") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "LsaOpenPolicy") == 0) {
        if (arg[3] != 0) win_store(process, arg[3], word_size, 0x600u);
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ConvertStringSidToSidW") == 0 || strcmp(name, "ConvertSidToStringSidW") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    /* Both APIs use the same arguments and guest thread callback convention.
     * The CRT import retains caller cleanup through its module ABI. */
    if (win_equal(name, "CreateThread") || win_equal(name, "_beginthreadex")) return win_thread_create(process, arg, result);
    if (win_equal(name, "_beginthread")) {
        const uint64_t thread_arguments[] = {0u, (uint32_t)arg[1], arg[0], arg[2], 0u, 0u};
        xxemul_status status = win_thread_create(process, thread_arguments, result);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!*result) {
            *result = word_size == 8u ? UINT64_MAX : UINT32_MAX;
            return win_crt_errno(process, process->last_error == 87u ? 22u : 11u);
        }
        win_handle *handle = win_handle_at(process, *result);
        process->threads[handle->thread_slot].crt_autoclose_handle = 1u;
        return XXEMUL_STATUS_OK;
    }

    if (strcmp(name, "GetSystemTime") == 0) {
        uint8_t calendar[16];
        uint64_t ticks;
        if (!win_current_filetime(&ticks) || !win_filetime_to_calendar(ticks, calendar))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!win_write(process, arg[0], calendar, sizeof(calendar))) return XXEMUL_STATUS_ADDRESS_FAULT;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "DosDateTimeToFileTime")) {
        uint16_t date = (uint16_t)arg[0], time = (uint16_t)arg[1];
        unsigned year = 1980u + (date >> 9u), month = (date >> 5u) & 15u, day = date & 31u;
        unsigned hour = time >> 11u, minute = (time >> 5u) & 63u, second = (time & 31u) * 2u;
        uint64_t ticks;
        if (!win_calendar_to_filetime(year, month, day, hour, minute, second, 0u, &ticks)) {
            process->last_error = 87u; /* ERROR_INVALID_PARAMETER */
            return XXEMUL_STATUS_OK;
        }
        if (!arg[2] || !win_store(process, arg[2], 8u, ticks)) {
            process->last_error = 998u; /* ERROR_NOACCESS */
            return XXEMUL_STATUS_OK;
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "FileTimeToSystemTime") || win_equal(name, "SystemTimeToFileTime")) {
        uint8_t calendar[16];
        uint64_t ticks = 0u;
        int to_calendar = win_equal(name, "FileTimeToSystemTime");
        if (!arg[0] || !arg[1] ||
            !(to_calendar ? win_load(process, arg[0], 8u, &ticks) : win_read(process, arg[0], calendar, sizeof(calendar)))) {
            process->last_error = 998u; /* ERROR_NOACCESS */
            return XXEMUL_STATUS_OK;
        }
        if (!(to_calendar ? win_filetime_to_calendar(ticks, calendar) :
              win_calendar_to_filetime(win_le16(calendar), win_le16(calendar + 2u), win_le16(calendar + 6u),
                                       win_le16(calendar + 8u), win_le16(calendar + 10u), win_le16(calendar + 12u),
                                       win_le16(calendar + 14u), &ticks))) {
            process->last_error = 87u; /* ERROR_INVALID_PARAMETER */
            return XXEMUL_STATUS_OK;
        }
        if (!(to_calendar ? win_write(process, arg[1], calendar, sizeof(calendar)) : win_store(process, arg[1], 8u, ticks))) {
            process->last_error = 998u; /* ERROR_NOACCESS */
            return XXEMUL_STATUS_OK;
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SystemTimeToTzSpecificLocalTime") == 0 || strcmp(name, "TzSpecificLocalTimeToSystemTime") == 0) {
        uint8_t st[16];
        if (win_read(process, arg[1], st, 16u)) win_write(process, arg[2], st, 16u);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "CreateHardLinkW") == 0 || strcmp(name, "ExitWindowsEx") == 0 || strcmp(name, "SetSuspendState") == 0) {
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SHGetKnownFolderPath")) {
        if (!arg[3] || !win_store(process, arg[3], word_size, 0u)) *result = 0x80004003u; /* E_POINTER */
        else *result = 0x80004001u; /* E_NOTIMPL. The guest may use its legacy folder lookup. */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SHChangeNotify")) {
        /* There are no Explorer change-notification subscribers in the guest. */
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "SHGetFolderPathA") || win_equal(name, "SHGetFolderPathW") ||
        strcmp(name, "SHGetMalloc") == 0 || strcmp(name, "SHGetSpecialFolderLocation") == 0 ||
        strcmp(name, "SHGetPathFromIDList") == 0 || strcmp(name, "SHGetPathFromIDListA") == 0 ||
        strcmp(name, "SHGetPathFromIDListW") == 0)
        return win_shell_folders_call(process, name, arg, result);
    if (strcmp(name, "LoadStringW") == 0 || strcmp(name, "LoadStringA") == 0) {
        int wide = strcmp(name, "LoadStringW") == 0;
        uint32_t uid = (uint32_t)arg[1];
        uint64_t buffer = arg[2];
        uint32_t max_chars = (uint32_t)arg[3];
        if (!win_load_string(process, arg[0], uid, buffer, max_chars, wide, result)) {
            if (max_chars > 0 && buffer != 0) {
                win_store(process, buffer, wide ? 2u : 1u, 0);
            }
            *result = 0u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "SystemParametersInfoA") == 0 || strcmp(name, "SystemParametersInfoW") == 0) {
        /* VCL TScreen/TForm init reads NONCLIENTMETRICS/WORKAREA/ICONMETRICS.
         * The generic zero return left the caller's buffer uninitialized and
         * drove Delphi GUI init into a corrupted state. Return success and
         * fill the documented structures with plausible defaults. */
        uint32_t action = (uint32_t)arg[0];
        uint64_t pv = arg[2];
        if (pv != 0u && action == 0x29u) { /* SPI_GETNONCLIENTMETRICS */
            uint8_t buf[344];
            uint32_t cb = 344u;
            uint64_t want;
            int32_t vals[10];
            memset(buf, 0, sizeof(buf));
            vals[0] = 1; vals[1] = 16; vals[2] = 16; vals[3] = 23; vals[4] = 23;
            vals[5] = 16; vals[6] = 16; vals[7] = 19; vals[8] = 19; vals[9] = 0;
            memcpy(buf + 4, vals, sizeof(vals));
            if (win_load(process, pv, 4u, &want) && want >= 4u && want < cb) cb = (uint32_t)want;
            if (!win_write(process, pv, buf, cb)) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else if (pv != 0u && action == 0x30u) { /* SPI_GETWORKAREA */
            int32_t rc[4];
            rc[0] = 0; rc[1] = 0; rc[2] = 1280; rc[3] = 1024;
            if (!win_write(process, pv, rc, sizeof(rc))) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else if (pv != 0u && action == 0x2du) { /* SPI_GETICONMETRICS */
            uint8_t buf[76];
            uint32_t cb = 76u;
            uint64_t want;
            memset(buf, 0, sizeof(buf));
            buf[8] = 43; /* iHorzSpacing */
            buf[12] = 43; /* iVertSpacing */
            if (win_load(process, pv, 4u, &want) && want >= 4u && want < cb) cb = (uint32_t)want;
            if (!win_write(process, pv, buf, cb)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "InitializeFlatSB") == 0) {
        /* Flat scrollbars are available: VCL's TForm init keys its scrollbar
         * setup off this result; the generic zero return derailed it. */
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_prefix(name, "FlatSB_")) {
        if (strcmp(name, "FlatSB_GetScrollPos") == 0) {
            *result = 0u;
        } else if (strcmp(name, "FlatSB_GetScrollInfo") == 0 && arg[2] != 0u) {
            uint8_t buf[28];
            uint32_t cb = 28u;
            uint64_t want;
            memset(buf, 0, sizeof(buf));
            if (win_load(process, arg[2], 4u, &want) && want >= 4u && want < cb) cb = (uint32_t)want;
            if (!win_write(process, arg[2], buf, cb)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = 1u;
        } else {
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "ShellExecuteExW") == 0 || strcmp(name, "SHFileOperationW") == 0) {
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "DirectDrawCreate") == 0) {
        /* HRESULT failure, not S_OK with an uninitialized output pointer. */
        if (arg[1] && !win_store(process, arg[1], word_size, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = UINT32_C(0x80004001); /* E_NOTIMPL */
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, "PropertySheet") == 0 || strcmp(name, "PropertySheetA") == 0 || strcmp(name, "PropertySheetW") == 0) {
        process->last_error = 120u;
        *result = UINT64_MAX;
        return XXEMUL_STATUS_OK;
    }
    fprintf(stderr, "[xxemul API stub] %s::%s\n", api->module, name);
    /* Unknown APIs fail with a zero result; GetLastError must then report a
     * real error instead of a stale success value. FishPE 1.16's driver
     * install retries OpenServiceA in a loop keyed on GetLastError()==0 and
     * otherwise walks the stack down through the whole arena. */
    process->last_error = 120u; /* ERROR_CALL_NOT_IMPLEMENTED */
    address = win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u);
    if (!win_store(process, address, 4u, 120u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_initterm_continue(xxemul_windows *process, uint64_t current_ip, xxemul_step_info *info)
{
    win_initterm_frame *frame;
    uint8_t word_size = (uint8_t)(win_word_size(process->emulator));
    uint64_t next_ip;
    uint32_t callback_result = 0u;
    if (process->initterm_depth == 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    frame = &process->initterm_frames[process->initterm_depth - 1u];
    /* Returning from an _initterm_e callback: its int result is in EAX. */
    if (frame->is_e && current_ip == process->runtime_base + WIN_INITTERM_RETURN_OFFSET) callback_result = (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX];
    for (;;) {
        uint64_t callback;
        uint64_t callback_sp;
        if (frame->cursor == frame->end || callback_result != 0u) {
            next_ip = frame->return_address;
            process->emulator->x86.ip = next_ip;
            process->emulator->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp + word_size;
            process->emulator->x86.gpr[XXEMUL_X86_RAX] = callback_result;
            --process->initterm_depth;
            break;
        }
        if (!win_load(process, frame->cursor, word_size, &callback)) return XXEMUL_STATUS_ADDRESS_FAULT;
        frame->cursor += word_size;
        if (callback == 0u) continue;
        callback_sp = frame->call_sp - (word_size == 8u ? 48u : 16u);
        if (!win_store(process, callback_sp, word_size, process->runtime_base + WIN_INITTERM_RETURN_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
        next_ip = callback;
        process->emulator->x86.ip = callback;
        process->emulator->x86.gpr[XXEMUL_X86_RSP] = callback_sp;
        break;
    }
    if (info != NULL) {
        info->address = current_ip;
        info->next_address = next_ip;
        info->size = 1u;
        info->instruction_id = 0u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_qsort_swap(xxemul_windows *process, const win_qsort_frame *frame, uint64_t left, uint64_t right)
{
    uint8_t first[4096], second[4096];
    uint64_t offset;
    uint64_t left_address = frame->base + left * frame->size;
    uint64_t right_address = frame->base + right * frame->size;
    for (offset = 0u; offset < frame->size;) {
        size_t chunk = (size_t)(frame->size - offset > sizeof(first) ? sizeof(first) : frame->size - offset);
        if (!win_read(process, left_address + offset, first, chunk) || !win_read(process, right_address + offset, second, chunk) ||
            !win_write(process, left_address + offset, second, chunk) || !win_write(process, right_address + offset, first, chunk))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        offset += chunk;
    }
    return XXEMUL_STATUS_OK;
}

static uint64_t win_crt_compare_stack(const xxemul *emulator, uint64_t caller_sp)
{
    const uint64_t reserved = win_word_size(emulator) == 8u ? 48u : 16u;
    return caller_sp >= reserved ? caller_sp - reserved : 0u;
}

static xxemul_status win_crt_call_compare(xxemul_windows *process, uint64_t callback_sp, uint64_t return_offset, uint64_t comparator,
                                        uint64_t left, uint64_t right)
{
    const uint8_t word_size = win_word_size(process->emulator);
    if (!callback_sp || !win_store(process, callback_sp, word_size, process->runtime_base + return_offset)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (word_size == 8u) {
        process->emulator->x86.gpr[XXEMUL_X86_RCX] = left;
        process->emulator->x86.gpr[XXEMUL_X86_RDX] = right;
    } else if (!win_store(process, callback_sp + 4u, 4u, left) || !win_store(process, callback_sp + 8u, 4u, right)) {
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    process->emulator->x86.ip = comparator;
    process->emulator->x86.gpr[XXEMUL_X86_RSP] = callback_sp;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_qsort_compare(xxemul_windows *process, const win_qsort_frame *frame, uint64_t left, uint64_t right)
{
    const uint64_t callback_sp = win_crt_compare_stack(process->emulator, frame->call_sp);
    return win_crt_call_compare(process, callback_sp, WIN_QSORT_RETURN_OFFSET, frame->comparator,
                                frame->base + left * frame->size, frame->base + right * frame->size);
}

#include "xxemul_windows_bsearch.inc"

static xxemul_status win_qsort_continue(xxemul_windows *process, uint64_t current_ip, xxemul_step_info *info)
{
    win_qsort_frame *frame;
    uint8_t word_size = (uint8_t)(win_word_size(process->emulator));
    xxemul_status status;
    uint64_t next_ip;
    if (process->qsort_depth == 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    frame = &process->qsort_frames[process->qsort_depth - 1u];
    for (;;) {
        if (frame->phase == WIN_QSORT_NEXT) {
            if (frame->building && frame->build_start != 0u) {
                frame->root = --frame->build_start;
                frame->phase = WIN_QSORT_SIFT;
            } else {
                frame->building = 0u;
                if (frame->heap_end <= 1u) {
                    next_ip = frame->return_address;
                    process->emulator->x86.ip = next_ip;
                    process->emulator->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp + word_size;
                    process->emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
                    --process->qsort_depth;
                    break;
                }
                --frame->heap_end;
                status = win_qsort_swap(process, frame, 0u, frame->heap_end);
                if (status != XXEMUL_STATUS_OK) return status;
                frame->root = 0u;
                frame->phase = WIN_QSORT_SIFT;
            }
        } else if (frame->phase == WIN_QSORT_SIFT) {
            if (frame->heap_end < 2u || frame->root > (frame->heap_end - 2u) / 2u) {
                frame->phase = WIN_QSORT_NEXT;
                continue;
            }
            frame->child = frame->root * 2u + 1u;
            frame->candidate = frame->root;
            frame->phase = WIN_QSORT_AFTER_LEFT;
            status = win_qsort_compare(process, frame, frame->candidate, frame->child);
            if (status != XXEMUL_STATUS_OK) return status;
            next_ip = frame->comparator;
            break;
        } else if (frame->phase == WIN_QSORT_AFTER_LEFT) {
            if ((int32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX] < 0) frame->candidate = frame->child;
            if (frame->child + 1u < frame->heap_end) {
                frame->phase = WIN_QSORT_AFTER_RIGHT;
                status = win_qsort_compare(process, frame, frame->candidate, frame->child + 1u);
                if (status != XXEMUL_STATUS_OK) return status;
                next_ip = frame->comparator;
                break;
            }
            frame->phase = WIN_QSORT_CHECK;
        } else if (frame->phase == WIN_QSORT_AFTER_RIGHT) {
            if ((int32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX] < 0) frame->candidate = frame->child + 1u;
            frame->phase = WIN_QSORT_CHECK;
        } else if (frame->phase == WIN_QSORT_CHECK) {
            if (frame->candidate == frame->root) {
                frame->phase = WIN_QSORT_NEXT;
            } else {
                status = win_qsort_swap(process, frame, frame->root, frame->candidate);
                if (status != XXEMUL_STATUS_OK) return status;
                frame->root = frame->candidate;
                frame->phase = WIN_QSORT_SIFT;
            }
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (info != NULL) {
        info->address = current_ip;
        info->next_address = next_ip;
        info->size = 1u;
        info->instruction_id = 0u;
    }
    return XXEMUL_STATUS_OK;
}

static int win_exception_api(xxemul_windows *process, const win_api *api, const uint64_t *arguments, uint64_t return_address, xxemul_step_info *info,
                             xxemul_status *status);
static xxemul_status win_seh_return(xxemul_windows *process, xxemul_step_info *info);
static int win_seh_crt_api(xxemul_windows *, const char *, const uint64_t *, xxemul_status *);
static int win_seh_crt_return(xxemul_windows *, win_seh_frame *, uint32_t, xxemul_status *);
static int win_seh_crt_finish_target(xxemul_windows *, win_seh_frame *, xxemul_status *);
static xxemul_status win_thread_yield(xxemul_windows *process, xxemul_step_info *info);
static xxemul_status win_thread_finish(xxemul_windows *process, uint32_t code, xxemul_step_info *info);
static void win_seh_abandon(xxemul_windows *process);
static int win_exception_api_name(const char *name)
{
    return win_equal(name, "RtlAcquirePebLock") || win_equal(name, "RtlReleasePebLock") || win_equal(name, "InitializeCriticalSection") ||
           win_equal(name, "InitializeCriticalSectionEx") || win_equal(name, "InitializeCriticalSectionAndSpinCount") || win_equal(name, "EnterCriticalSection") ||
           win_equal(name, "LeaveCriticalSection") || win_equal(name, "TryEnterCriticalSection") || win_equal(name, "DeleteCriticalSection") ||
           win_equal(name, "RtlInitializeCriticalSection") || win_equal(name, "RtlInitializeCriticalSectionEx") ||
           win_equal(name, "RtlInitializeCriticalSectionAndSpinCount") || win_equal(name, "RtlEnterCriticalSection") || win_equal(name, "RtlLeaveCriticalSection") ||
           win_equal(name, "RtlTryEnterCriticalSection") || win_equal(name, "RtlDeleteCriticalSection") || win_equal(name, "RaiseException") ||
           win_equal(name, "RtlRaiseStatus") || win_equal(name, "RtlRaiseException") || win_equal(name, "NtRaiseException") || win_equal(name, "ZwRaiseException") ||
           win_equal(name, "RtlUnwind") || win_equal(name, "RtlUnwindEx") || win_equal(name, "NtContinue") || win_equal(name, "ZwContinue") ||
           win_equal(name, "RtlCaptureContext") || win_equal(name, "RtlRestoreContext") || win_equal(name, "RtlAddFunctionTable") ||
           win_equal(name, "RtlDeleteFunctionTable") || win_equal(name, "RtlLookupFunctionEntry") || win_equal(name, "RtlVirtualUnwind") ||
           win_equal(name, "RtlInstallFunctionTableCallback") || win_equal(name, "AddVectoredExceptionHandler") || win_equal(name, "RemoveVectoredExceptionHandler") ||
           win_equal(name, "AddVectoredContinueHandler") || win_equal(name, "RemoveVectoredContinueHandler") || win_equal(name, "SetUnhandledExceptionFilter") ||
           win_equal(name, "UnhandledExceptionFilter") || win_equal(name, "__C_specific_handler") || win_equal(name, "GetCurrentThread") ||
           win_equal(name, "GetThreadContext") || win_equal(name, "SetThreadContext") || win_equal(name, "CreateThread") || win_equal(name, "ExitThread") ||
           win_equal(name, "ResumeThread") || win_equal(name, "SuspendThread") || win_equal(name, "WaitForSingleObject") || win_equal(name, "WaitForMultipleObjects") ||
           win_equal(name, "CreateMutexA") || win_equal(name, "CreateMutexW") || win_equal(name, "ReleaseMutex") ||
           win_equal(name, "Sleep") || win_equal(name, "SleepEx") || win_equal(name, "SwitchToThread") || win_equal(name, "GetCurrentThreadId") ||
           win_equal(name, "GetCurrentProcessId") || win_equal(name, "GetLastError") || win_equal(name, "SetLastError") || win_equal(name, "TlsAlloc") ||
           win_equal(name, "TlsFree") || win_equal(name, "TlsGetValue") || win_equal(name, "TlsSetValue") || win_equal(name, "GetExitCodeThread") ||
           win_equal(name, "CloseHandle") || win_equal(name, "RtlGetCurrentPeb") || win_equal(name, "IsDebuggerPresent") ||
           win_equal(name, "CheckRemoteDebuggerPresent") || win_equal(name, "GetProcessHeap") || win_equal(name, "GetProcessHeaps") ||
           win_equal(name, "RtlGetProcessHeaps") || win_equal(name, "RtlAllocateHeap") || win_equal(name, "RtlReAllocateHeap") || win_equal(name, "RtlFreeHeap") ||
           win_equal(name, "RtlSizeHeap") || win_equal(name, "RtlValidateHeap") || win_equal(name, "HeapAlloc") || win_equal(name, "HeapFree") ||
           win_equal(name, "HeapSize") || win_equal(name, "HeapValidate") || win_equal(name, "HeapReAlloc") || win_equal(name, "HeapCreate") ||
           win_equal(name, "HeapDestroy") || win_equal(name, "GetCommandLineA") || win_equal(name, "GetCommandLineW") || win_equal(name, "GetEnvironmentVariableA") ||
           win_equal(name, "GetEnvironmentVariableW") || win_equal(name, "SetEnvironmentVariableA") || win_equal(name, "SetEnvironmentVariableW") ||
           win_equal(name, "GetEnvironmentStringsA") || win_equal(name, "GetEnvironmentStringsW") || win_equal(name, "FreeEnvironmentStringsA") ||
           win_equal(name, "FreeEnvironmentStringsW") || win_equal(name, "GetCurrentDirectoryA") || win_equal(name, "GetCurrentDirectoryW") ||
           win_equal(name, "SetCurrentDirectoryA") || win_equal(name, "SetCurrentDirectoryW") || win_equal(name, "GetModuleFileNameA") ||
           win_equal(name, "GetModuleFileNameW") || win_equal(name, "GetVersion") || win_equal(name, "GetVersionExA") || win_equal(name, "GetVersionExW") ||
           win_equal(name, "GetSystemInfo") || win_equal(name, "GetNativeSystemInfo") || win_equal(name, "NtQueryInformationProcess") ||
           win_equal(name, "ZwQueryInformationProcess") || win_equal(name, "NtQueryInformationThread") || win_equal(name, "ZwQueryInformationThread");
}

static int win_arm_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    uint64_t ip = emulator->arm.pc, result = 0, return_address;
    size_t index;
    uint64_t arguments[16] = {0};
    uint8_t word_size = win_word_size(emulator), register_count = word_size == 8u ? 8u : 4u;
    unsigned i;
    win_api *api;
    xxemul_status call_status;
    uint32_t timeout = 0u;
    int wait_single, wait_multiple;
    if (ip == process->runtime_base + WIN_THREAD_RETURN_OFFSET) {
        uint32_t exit_code = process->threads[process->thread_current].crt_autoclose_handle ? 0u : (uint32_t)emulator->arm.gpr[0];
        *status = win_thread_finish(process, exit_code, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_THREAD_START_OFFSET) {
        win_thread_context *thread = &process->threads[process->thread_current];
        thread->notify_started = 1u;
        emulator->arm.pc = thread->start_address & (word_size == 8u ? UINT64_MAX : ~UINT64_C(1));
        if (word_size == 4u) {
            emulator->arm.pstate = (emulator->arm.pstate & ~UINT32_C(0x20)) | (thread->start_address & 1u ? 0x20u : 0u);
            emulator->mode = emulator->arm.pstate & 0x20u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        }
        *status = XXEMUL_STATUS_OK;
        if (info) {
            memset(info, 0, sizeof(*info));
            info->address = ip;
            info->next_address = emulator->arm.pc;
        }
        return 1;
    }
    if (ip == process->runtime_base + WIN_SEH_RETURN_OFFSET) {
        *status = win_seh_return(process, info);
        return 1;
    }
    index = win_api_index(process, ip);
    if (index == SIZE_MAX) return 0;
    api = &process->apis[index];
    if (api->unsupported) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    /* The shared implementations below use guest-memory addresses and
     * scalar arguments. Register-context and guest-callback APIs require
     * architecture-specific implementations and are deliberately rejected. */
    if (strcmp(api->name, "LoadLibraryA") && strcmp(api->name, "LoadLibraryW") && strcmp(api->name, "LoadLibraryExA") && strcmp(api->name, "LoadLibraryExW") &&
        strcmp(api->name, "GetProcAddress") && strcmp(api->name, "VirtualProtect") && strcmp(api->name, "FlushInstructionCache") && strcmp(api->name, "CacheSync") &&
        strcmp(api->name, "ExitProcess") && strcmp(api->name, "GetStdHandle") && strcmp(api->name, "WriteFile") && strcmp(api->name, "GetCurrentProcess") &&
        strcmp(api->name, "GetModuleHandleA") && strcmp(api->name, "GetModuleHandleW") && !win_exception_api_name(api->name)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    for (i = 0; i < api->argument_count && i < 16; ++i) {
        if (i < register_count) arguments[i] = emulator->arm.gpr[i] & (word_size == 8u ? UINT64_MAX : UINT32_MAX);
        else if (!win_load(process, emulator->arm.sp + (uint64_t)(i - register_count) * word_size, word_size, &arguments[i])) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    }
    return_address = emulator->arm.gpr[word_size == 8u ? 30u : 14u];
    if ((word_size == 8u && (return_address & 3u) != 0u) || (word_size == 4u && (return_address & 3u) == 2u)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    {
        uint64_t error;
        if (win_load(process, win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u), 4u, &error)) process->last_error = (uint32_t)error;
    }
    if (win_exception_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_equal(api->name, "ExitThread") || win_equal(api->name, "_endthread") || win_equal(api->name, "_endthreadex")) {
        uint32_t exit_code = win_equal(api->name, "_endthread") ? 0u : (uint32_t)arguments[0];
        *status = win_thread_finish(process, exit_code, info);
        return 1;
    }
    wait_single = win_equal(api->name, "WaitForSingleObject");
    wait_multiple = win_equal(api->name, "WaitForMultipleObjects");
    if (wait_single || wait_multiple) {
        unsigned index = wait_single ? 1u : 3u;
        timeout = (uint32_t)arguments[index];
        arguments[index] = 0u;
    }
    call_status = win_call(process, api, arguments, &result);
    (void)win_store(process, win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u), 4u, process->last_error);
    if (info != NULL) {
        info->address = ip;
        info->next_address = return_address & (word_size == 8u ? UINT64_MAX : ~UINT64_C(1));
        info->size = 4u;
        info->instruction_id = 0;
    }
    if (call_status == XXEMUL_STATUS_OK) {
        emulator->arm.gpr[0] = result & (word_size == 8u ? UINT64_MAX : UINT32_MAX);
        if (word_size == 4u) {
            emulator->mode = (return_address & 1u) != 0u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            emulator->arm.pstate = (emulator->arm.pstate & ~UINT32_C(0x20)) | ((return_address & 1u) != 0u ? 0x20u : 0u);
            emulator->arm.pc = return_address & UINT32_C(0xfffffffe);
        } else emulator->arm.pc = return_address;
        {
            win_thread_context *thread = &process->threads[process->thread_current];
            int yield = thread->blocked == 3u;
            if ((wait_single || wait_multiple) && result == 0x102u && timeout) {
                thread->blocked = 2u;
                thread->deadline = timeout == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + timeout;
                thread->wait_count = wait_single ? 1u : (size_t)arguments[0];
                thread->wait_all = (uint8_t)(wait_multiple && arguments[2]);
                thread->wait_messages = 0u;
                thread->wait_message_mask = 0u;
                for (i = 0; i < thread->wait_count; ++i) {
                    if (wait_single) thread->wait_handles[i] = arguments[0];
                    else (void)win_load(process, arguments[1] + i * word_size, word_size, &thread->wait_handles[i]);
                }
                yield = 1;
            }
            if (win_equal(api->name, "Sleep") || win_equal(api->name, "SleepEx")) {
                uint32_t delay = (uint32_t)arguments[0];
                if (delay) {
                    thread->blocked = 1u;
                    thread->deadline = delay == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + delay;
                }
                yield = 1;
            }
            if ((win_equal(api->name, "CreateThread") && result) ||
                ((win_equal(api->name, "ResumeThread") || win_equal(api->name, "SuspendThread")) && result != UINT32_MAX) || win_equal(api->name, "SwitchToThread"))
                yield = 1;
            if (yield) {
                *status = win_thread_yield(process, info);
                return 1;
            }
        }
    }
    *status = call_status;
    return 1;
}

/* Windows exceptions use guest stack records and asynchronous guest callbacks.
 * The host never invokes a guest handler as a host function. */
static uint64_t win_seh_sp(const xxemul_windows *process)
{
    return process->emulator->arch == XXEMUL_ARCH_ARM ? process->emulator->arm.sp : process->emulator->x86.gpr[XXEMUL_X86_RSP];
}

static uint64_t win_seh_ip(const xxemul_windows *process)
{
    return process->emulator->arch == XXEMUL_ARCH_ARM ? process->emulator->arm.pc : process->emulator->x86.ip;
}

static uint64_t win_seh_saved_sp(const xxemul_windows *process, const win_seh_frame *frame)
{
    return process->emulator->arch == XXEMUL_ARCH_ARM ? frame->saved_arm.sp : frame->saved.gpr[XXEMUL_X86_RSP];
}

static int win_seh_reader(void *context, uint64_t address, void *bytes, size_t size)
{
    return win_read((xxemul_windows *)context, address, bytes, size);
}

static void win_seh_step_info(xxemul_windows *process, xxemul_step_info *info, uint64_t address)
{
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = address;
        info->next_address = win_seh_ip(process);
    }
}

static xxemul_status win_seh_terminate(xxemul_windows *process, uint32_t code)
{
    size_t index;
    if (xxemul_windows_trace_active()) {
        xxemul_windows_trace_dump();
    }
    process->exit_code = code;
    process->emulator->exit_code = (uint8_t)code;
    process->emulator->halted = 1u;
    win_runtime_abandon_process(process);
    process->process_terminated = 1u;
    for (index = 0; index < WIN_MAX_THREADS; ++index) {
        if (process->threads[index].active) {
            win_cbt_abandon_thread(process, process->threads[index].id);
            process->threads[index].exit_code = code;
            process->threads[index].active = 0u;
        }
    }
    return XXEMUL_STATUS_HALTED;
}

static int win_seh_capture(xxemul_windows *process, win_seh_frame *frame)
{
    xxemul_status status;
    size_t size = xxemul_windows_context_size(process->emulator);
    memset(frame->saved_context, 0, sizeof(frame->saved_context));
    if (process->emulator->arch == XXEMUL_ARCH_ARM)
        status = xxemul_windows_context_capture_arm(process->emulator, &frame->saved_arm, frame->saved_context, size, xxemul_windows_context_all(process->emulator));
    else status = xxemul_windows_context_capture(process->emulator, &frame->saved, frame->saved_context, size, xxemul_windows_context_all(process->emulator));
    return status == XXEMUL_STATUS_OK && win_write(process, frame->context, frame->saved_context, size);
}

static int win_seh_record(xxemul_windows *process, win_seh_frame *frame)
{
    uint8_t bytes[0x98] = {0};
    uint8_t width = win_word_size(process->emulator);
    unsigned index;
    win_put32(bytes, frame->code);
    win_put32(bytes + 4u, frame->flags);
    if (width == 8u) {
        win_put64(bytes + 8u, frame->linked_record);
        win_put64(bytes + 16u, frame->exception_address);
        win_put32(bytes + 24u, frame->parameter_count);
        for (index = 0; index < frame->parameter_count; ++index) win_put64(bytes + 32u + index * 8u, frame->information[index]);
    } else {
        win_put32(bytes + 8u, (uint32_t)frame->linked_record);
        win_put32(bytes + 12u, (uint32_t)frame->exception_address);
        win_put32(bytes + 16u, frame->parameter_count);
        for (index = 0; index < frame->parameter_count; ++index) win_put32(bytes + 20u + index * 4u, (uint32_t)frame->information[index]);
    }
    return win_write(process, frame->record, bytes, width == 8u ? 0x98u : 0x50u) && win_store(process, frame->pointers, width, frame->record) &&
           win_store(process, frame->pointers + width, width, frame->context);
}

static int win_seh_read_record(xxemul_windows *process, uint64_t address, win_seh_frame *frame)
{
    uint8_t bytes[0x98];
    uint8_t width = win_word_size(process->emulator);
    unsigned index;
    if (!win_read(process, address, bytes, width == 8u ? 0x98u : 0x50u)) return 0;
    frame->code = win_le32(bytes);
    frame->flags = win_le32(bytes + 4u);
    frame->linked_record = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
    frame->exception_address = width == 8u ? win_le64(bytes + 16u) : win_le32(bytes + 12u);
    frame->parameter_count = win_le32(bytes + (width == 8u ? 24u : 16u));
    if (frame->parameter_count > 15u) return 0;
    for (index = 0; index < frame->parameter_count; ++index)
        frame->information[index] = width == 8u ? win_le64(bytes + 32u + index * 8u) : win_le32(bytes + 20u + index * 4u);
    return 1;
}

static void win_seh_snapshot_vectored(xxemul_windows *process, win_seh_frame *frame, int continuation)
{
    uint64_t chosen[WIN_MAX_VECTORED_HANDLERS];
    unsigned count = 0u, index, other;
    for (index = 0; index < process->vectored_handler_count; ++index) {
        win_vectored_handler *entry = &process->vectored_handlers[index];
        if (!entry->active || entry->continuation != (uint8_t)continuation) continue;
        other = count;
        while (other) {
            win_vectored_handler *previous = &process->vectored_handlers[chosen[other - 1u]];
            int before = entry->first != previous->first ? entry->first : entry->first ? entry->order > previous->order : entry->order < previous->order;
            if (!before) break;
            chosen[other] = chosen[other - 1u];
            --other;
        }
        chosen[other] = index;
        ++count;
    }
    frame->vectored_count = count;
    frame->vectored_cursor = 0u;
    for (index = 0; index < count; ++index) frame->vectored_snapshot[index] = process->vectored_handlers[chosen[index]].handle;
}

static uint64_t win_seh_next_vectored(xxemul_windows *process, win_seh_frame *frame)
{
    while (frame->vectored_cursor < frame->vectored_count) {
        uint64_t handle = frame->vectored_snapshot[frame->vectored_cursor++];
        size_t index;
        for (index = 0; index < process->vectored_handler_count; ++index)
            if (process->vectored_handlers[index].active && process->vectored_handlers[index].handle == handle) return process->vectored_handlers[index].callback;
    }
    return 0u;
}

static int win_seh_x86_registration(xxemul_windows *process, uint64_t address, uint64_t *next, uint64_t *handler)
{
    uint64_t low, high, bottom;
    win_thread_context *thread;
    /* Registration-record alignment is deliberately NOT validated here:
     * Yoda Crypter 1.3 / Yoda Protector 1.0b (and their yC stub class) install
     * the final exception record at an esp that is only 2 mod 4 (a 66-prefixed
     * 'pop word ptr fs:[ebx]' plus 'add esp,4' in the stub), and the
     * contemporary Windows chain walk this stub targets accepts misaligned
     * records as long as the slots themselves are readable and in-stack. The
     * bounds and readability checks below still apply. */
    if (!address || address == UINT32_MAX || !win_load(process, win_current_teb(process) + 4u, 4u, &high) ||
        !win_load(process, win_current_teb(process) + 8u, 4u, &low))
        return 0;
    /* The engine does not model guard-page growth of StackLimit; protector
     * sleds legitimately place registration records between the committed
     * limit and the reserved allocation bottom, so bound the chain walk by
     * the reserved stack region. The record reads below still enforce that
     * the memory is actually mapped. */
    thread = &process->threads[process->thread_current];
    bottom = thread->stack_allocation && thread->stack_allocation < low ? thread->stack_allocation : (low >= 0x40000u ? low - 0x40000u : 0u);
    if (high < bottom || high - bottom < 8u || address < bottom || address > high - 8u ||
        !win_load(process, address, 4u, next) || !win_load(process, address + 4u, 4u, handler))
        return 0;
    return *next == UINT32_MAX || !(*next & 3u);
}

static xxemul_status win_seh_lookup64(xxemul_windows *process, uint64_t pc, uint64_t *image_base, xxemul_windows_runtime_function64 *function)
{
    xxemul_status status;
    size_t index;
    status = xxemul_windows_unwind64_lookup_dynamic(win_seh_reader, process, &process->function_tables, pc, image_base, function);
    if (status != XXEMUL_STATUS_OK || function->address) return status;
    if (pc >= process->image_base && pc - process->image_base < process->image_size) {
        *image_base = process->image_base;
        return xxemul_windows_unwind64_lookup_image(win_seh_reader, process, process->image_base, process->image_size, pc, function);
    }
    for (index = 0; index < process->module_count; ++index) {
        win_module *module = &process->modules[index];
        if (module->live && pc >= module->base && pc - module->base < module->image_size) {
            *image_base = module->base;
            return xxemul_windows_unwind64_lookup_image(win_seh_reader, process, module->base, module->image_size, pc, function);
        }
    }
    *image_base = 0u;
    memset(function, 0, sizeof(*function));
    return XXEMUL_STATUS_OK;
}

static int win_seh_authenticate_lr(void *context, uint64_t signed_lr, uint64_t caller_sp, uint64_t *unsigned_lr)
{
    return xxemul_arm_auth_check(((xxemul_windows *)context)->emulator, signed_lr, caller_sp, 1u, unsigned_lr);
}

static xxemul_status win_seh_lookup_arm(xxemul_windows *process, uint64_t pc, uint64_t *image_base, xxemul_windows_runtime_function_arm *function)
{
    xxemul_status status;
    size_t index;
    int is64 = win_word_size(process->emulator) == 8u;
    status = xxemul_windows_unwind_arm_lookup_dynamic(win_seh_reader, process, is64, &process->arm_function_tables, pc, image_base, function);
    if (status != XXEMUL_STATUS_OK || function->address) return status;
    if (pc >= process->image_base && pc - process->image_base < process->image_size) {
        *image_base = process->image_base;
        return xxemul_windows_unwind_arm_lookup_image(win_seh_reader, process, is64, process->image_base, process->image_size, pc, function);
    }
    for (index = 0; index < process->module_count; ++index) {
        win_module *module = &process->modules[index];
        if (module->live && pc >= module->base && pc - module->base < module->image_size) {
            *image_base = module->base;
            return xxemul_windows_unwind_arm_lookup_image(win_seh_reader, process, is64, module->base, module->image_size, pc, function);
        }
    }
    *image_base = 0u;
    memset(function, 0, sizeof(*function));
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_seh_invoke(xxemul_windows *process, win_seh_frame *frame, uint64_t handler, unsigned kind, const uint64_t *arguments, unsigned count)
{
    xxemul *e = process->emulator;
    uint8_t width = win_word_size(e);

    unsigned index;
    xxemul_status status = xxemul_windows_context_restore(e, frame->saved_context, xxemul_windows_context_size(e));
    if (status != XXEMUL_STATUS_OK) return status;
    frame->call_kind = kind;
    if (e->arch == XXEMUL_ARCH_ARM) {
        unsigned registers = width == 8u ? 8u : 4u;
        e->arm.sp = frame->call_sp & ~(uint64_t)(width == 8u ? 15u : 7u);
        e->arm.gpr[width == 8u ? 30u : 14u] = process->runtime_base + WIN_SEH_RETURN_OFFSET;
        for (index = 0; index < count; ++index) {
            if (index < registers) e->arm.gpr[index] = arguments[index] & (width == 8u ? UINT64_MAX : UINT32_MAX);
            else if (!win_store(process, e->arm.sp + (index - registers) * width, width, arguments[index])) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (width == 4u) {
            e->mode = handler & 1u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            e->arm.pstate = (e->arm.pstate & ~UINT32_C(0x20)) | (handler & 1u ? 0x20u : 0u);
            e->arm.pc = handler & ~UINT64_C(1);
        } else e->arm.pc = handler;
    } else {
        if (!win_store(process, frame->call_sp, width, process->runtime_base + WIN_SEH_RETURN_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (width == 8u) {
            static const unsigned regs[4] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
            for (index = 0; index < count; ++index) {
                if (index < 4u) e->x86.gpr[regs[index]] = arguments[index];
                else if (!win_store(process, frame->call_sp + 0x28u + (index - 4u) * 8u, 8u, arguments[index])) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
        } else {
            for (index = 0; index < count; ++index)
                if (!win_store(process, frame->call_sp + 4u + index * 4u, 4u, arguments[index])) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        e->x86.ip = handler;
        e->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp;
        e->x86.flags &= ~UINT64_C(0x100);
    }
    if (e->arch == XXEMUL_ARCH_X86 && width == 4u && kind == WIN_SEH_CALL_FRAME) {
        if (!win_store(process, frame->dispatcher, 4u, frame->registration) ||
            !win_store(process, frame->dispatcher + 4u, 4u, process->runtime_base + WIN_SEH_NESTED_OFFSET) ||
            !win_store(process, frame->dispatcher + 8u, 4u, frame->registration) || !win_store(process, win_current_teb(process), 4u, frame->dispatcher))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    e->halted = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_seh_next(xxemul_windows *process, win_seh_frame *frame);
static xxemul_status win_seh_longjump_context(xxemul_windows *process, uint64_t record_address, uint8_t *context, size_t size);

static xxemul_status win_seh_restore(xxemul_windows *process, win_seh_frame *frame)
{
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    size_t size = xxemul_windows_context_size(process->emulator);
    xxemul_status status;
    if (!win_read(process, frame->context, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_windows_context_validate(process->emulator, bytes, size);
    if (status != XXEMUL_STATUS_OK) return status;
    if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u &&
        !win_store(process, win_current_teb(process), 4u, frame->original_registration))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_windows_context_restore(process->emulator, bytes, size);
    if (status == XXEMUL_STATUS_OK) --process->seh_depth;
    return status;
}

static xxemul_status win_seh_resume(xxemul_windows *process, win_seh_frame *frame)
{
    frame->phase = WIN_SEH_VCH;
    win_seh_snapshot_vectored(process, frame, 1);
    return win_seh_next(process, frame);
}

static int win_seh_arena(xxemul_windows *process, win_seh_frame *frame, uint64_t sp)
{
    uint8_t width = win_word_size(process->emulator);
    if (sp < 0x1000u) return 0;
    frame->frame_base = (sp - 0x1000u) & ~UINT64_C(15);
    if (!win_memory_span(process, frame->frame_base, 0x1000u)) return 0;
    frame->call_sp = frame->frame_base + (width == 8u ? 0x18u : 0x10u);
    frame->record = frame->frame_base + 0x80u;
    frame->pointers = frame->frame_base + 0x120u;
    frame->dispatcher = frame->frame_base + 0x140u;
    frame->context = frame->frame_base + 0x200u;
    frame->walk_context = frame->frame_base + 0x700u;
    return 1;
}


/* --- recent guest API calls (env-gated via XXEMUL_WIN_TRACE) ------------- */
#define WIN_TRACE_RING_SIZE 8192u

typedef struct win_trace_entry {
    const xxemul *emulator;
    uint64_t ip, sp, ax;
} win_trace_entry;

static win_trace_entry win_trace_ring[WIN_TRACE_RING_SIZE];
static size_t win_trace_pos, win_trace_count;
static int win_trace_state = -1;

static int win_trace_enabled(void)
{
    if (win_trace_state < 0) win_trace_state = getenv("XXEMUL_WIN_TRACE") != NULL;
    return win_trace_state;
}

int xxemul_windows_trace_active(void)
{
    return win_trace_enabled();
}

void xxemul_windows_trace_record(xxemul *emulator)
{
    win_trace_entry *entry;
    if (!win_trace_enabled() || !emulator || emulator->arch != XXEMUL_ARCH_X86) return;
    entry = &win_trace_ring[win_trace_pos];
    win_trace_pos = (win_trace_pos + 1u) % WIN_TRACE_RING_SIZE;
    if (win_trace_count < WIN_TRACE_RING_SIZE) ++win_trace_count;
    entry->emulator = emulator;
    entry->ip = emulator->x86.ip;
    entry->sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    entry->ax = emulator->x86.gpr[XXEMUL_X86_RAX];
}

void xxemul_windows_trace_dump(void)
{
    if (!win_trace_enabled()) return;
    fflush(stderr);
}

static void win_trace_exception_tail(xxemul *emulator)
{
    unsigned printed = 0u;
    for (size_t age = 1u; age <= win_trace_count && printed < 8u; ++age) {
        const win_trace_entry *entry = &win_trace_ring[(win_trace_pos + WIN_TRACE_RING_SIZE - age) % WIN_TRACE_RING_SIZE];
        if (entry->emulator != emulator) continue;
        const char *thunk = xxemul_windows_thunk_qualified_name(emulator, entry->ip);
        fprintf(stderr, "[xxemul previous guest API] %s ip=%llx sp=%llx ax=%llx\n",
                thunk ? thunk : "", (unsigned long long)entry->ip,
                (unsigned long long)entry->sp, (unsigned long long)entry->ax);
        ++printed;
    }
}

static xxemul_status win_seh_begin(xxemul_windows *process, const xxemul_x86_state *cpu, const xxemul_arm_state *arm, uint32_t code, uint32_t flags, uint64_t address,
                                   uint64_t linked, unsigned count, const uint64_t *parameters, xxemul_status original, int first_chance)
{
    win_seh_frame *frame;
    unsigned index;
    if (xxemul_windows_trace_active()) {
        uint64_t base = 0u;
        const char *image = NULL;
        if (win_image_owner_base(process, address, &base) == XXEMUL_STATUS_OK && base)
            image = base == process->image_base ? process->guest_program_path : win_module_name(process, base);
        fprintf(stderr, "[xxemul exception] code=%08x ip=%llx image=%s rva=%llx access=%llu target=%llx\n",
                (unsigned)code, (unsigned long long)address, image ? image : "",
                (unsigned long long)(address - base),
                (unsigned long long)(parameters && count ? parameters[0] : 0u),
                (unsigned long long)(parameters && count >= 2u ? parameters[1] : 0u));
        win_trace_exception_tail(process->emulator);
        xxemul_windows_trace_dump();
    }
    if (process->seh_depth >= WIN_MAX_SEH_DEPTH) return win_seh_terminate(process, 0xc00000fdu);
    frame = &process->seh_frames[process->seh_depth];
    memset(frame, 0, sizeof(*frame));
    frame->saved = cpu ? *cpu : process->emulator->x86;
    frame->saved_arm = arm ? *arm : process->emulator->arm;
    frame->saved_mode = process->emulator->mode;
    frame->walk = frame->saved;
    frame->walk_arm = frame->saved_arm;
    if (!win_seh_arena(process, frame, win_seh_saved_sp(process, frame))) return win_seh_terminate(process, 0xc00000fdu);
    frame->kind = WIN_SEH_DISPATCH;
    frame->phase = first_chance ? WIN_SEH_VEH : WIN_SEH_UNHANDLED;
    frame->original_status = original;
    frame->code = code;
    frame->flags = flags;
    frame->linked_record = linked;
    frame->exception_address = address;
    frame->parameter_count = count;
    for (index = 0; index < count; ++index) frame->information[index] = parameters[index];
    if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u &&
        !win_load(process, win_current_teb(process), 4u, &frame->original_registration))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    frame->registration = frame->original_registration;
    if (!win_seh_capture(process, frame) || !win_seh_record(process, frame)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_seh_snapshot_vectored(process, frame, 0);
    ++process->seh_depth;
    return win_seh_next(process, frame);
}

static xxemul_status win_seh_secondary(xxemul_windows *process, win_seh_frame *frame, uint32_t code)
{
    uint64_t record = frame->record;
    /* A secondary failure raised while a secondary dispatch is already on top
     * of the stack means the exception machinery itself keeps faulting (the
     * classic case is a registration chain the engine cannot walk). Real
     * Windows terminates the process at this point instead of recursing
     * forever, so mirror that and never nest secondary dispatches. */
    if (process->seh_depth && process->seh_frames[process->seh_depth - 1u].original_status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
        return win_seh_terminate(process, code);
    return win_seh_begin(process, &process->emulator->x86, &process->emulator->arm, code, 1u, win_seh_ip(process), record, 0u, NULL,
                         XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, 1);
}

static win_function_callback *win_seh_find_callback(xxemul_windows *process, uint64_t pc)
{
    size_t index;
    for (index = 0; index < 64u; ++index) {
        win_function_callback *entry = &process->function_callbacks[index];
        if (entry->active && pc >= entry->base && pc < entry->end) return entry;
    }
    return NULL;
}

static xxemul_status win_seh_validate_lookup(xxemul_windows *process, win_seh_frame *frame, xxemul_windows_runtime_function64 *function,
                                             xxemul_windows_runtime_function_arm *arm_function)
{
    if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        memset(arm_function, 0, sizeof(*arm_function));
        if (!frame->lookup_result) return XXEMUL_STATUS_OK;
        {
            xxemul_status status = xxemul_windows_unwind_arm_lookup_table(win_seh_reader, process, win_word_size(process->emulator) == 8u, frame->lookup_result, 1u,
                                                                          frame->lookup_base, frame->control_pc, arm_function);
            return status == XXEMUL_STATUS_OK && !arm_function->address ? XXEMUL_STATUS_INVALID_IMAGE : status;
        }
    }
    memset(function, 0, sizeof(*function));
    if (!frame->lookup_result) return XXEMUL_STATUS_OK;
    {
        xxemul_status status = xxemul_windows_unwind64_lookup_table(win_seh_reader, process, frame->lookup_result, 1u, frame->lookup_base, frame->control_pc, function);
        return status == XXEMUL_STATUS_OK && !function->address ? XXEMUL_STATUS_INVALID_IMAGE : status;
    }
}

static xxemul_status win_seh_walk_next(xxemul_windows *process, win_seh_frame *frame, uint64_t *handler)
{
    xxemul *e = process->emulator;
    xxemul_status status;
    uint64_t previous_sp, next_sp, low, high, pc;
    unsigned width = win_word_size(e);
    *handler = 0u;
    pc = e->arch == XXEMUL_ARCH_ARM ? frame->walk_arm.pc : frame->walk.ip;
    if (!pc && frame->walk_started) return XXEMUL_STATUS_OK;
    if (++frame->searched > WIN_MAX_SEH_SEARCH) return XXEMUL_STATUS_INVALID_IMAGE;
    if (pc == process->runtime_base + WIN_SEH_RETURN_OFFSET) {
        size_t index = process->seh_depth - 1u;
        while (index) {
            win_seh_frame *outer = &process->seh_frames[--index];
            uint64_t walk_sp = e->arch == XXEMUL_ARCH_ARM ? frame->walk_arm.sp : frame->walk.gpr[XXEMUL_X86_RSP];
            if (walk_sp >= outer->call_sp && walk_sp < outer->frame_base + 0x1000u) {
                frame->walk = outer->walk;
                frame->walk_arm = outer->walk_arm;
                frame->walk_started = 0u;
                frame->scope_resume_index = frame->kind == WIN_SEH_UNWIND ? outer->scope_index : 0u;
                frame->flags |= frame->kind == WIN_SEH_UNWIND ? 0x40u : 0x10u;
                return win_seh_walk_next(process, frame, handler);
            }
        }
        return XXEMUL_STATUS_INVALID_IMAGE;
    }
    previous_sp = e->arch == XXEMUL_ARCH_ARM ? frame->walk_arm.sp : frame->walk.gpr[XXEMUL_X86_RSP];
    frame->control_pc_unwound = frame->walk_started != 0u;
    frame->control_pc = pc - (frame->walk_started ? (e->arch == XXEMUL_ARCH_ARM ? (width == 8u ? 4u : 2u) : 1u) : 0u);
    if (!frame->lookup_ready) {
        win_function_callback *entry = win_seh_find_callback(process, frame->control_pc);
        if (entry) {
            frame->lookup_callback = entry->callback;
            frame->lookup_parameter = entry->context;
            frame->lookup_base = entry->base;
            frame->walk_pending = 1u;
            return WIN_SEH_CALLBACK_PENDING;
        }
    }
    if (e->arch == XXEMUL_ARCH_ARM) {
        xxemul_windows_runtime_function_arm function;
        xxemul_windows_unwind_arm_result result;
        memset(&function, 0, sizeof(function));
        if (frame->lookup_ready) {
            status = win_seh_validate_lookup(process, frame, NULL, &function);
            frame->image_base = frame->lookup_base;
            frame->lookup_ready = 0u;
        } else status = win_seh_lookup_arm(process, frame->control_pc, &frame->image_base, &function);
        if (status != XXEMUL_STATUS_OK) return status;
        frame->function_entry = function.address;
        frame->next_walk_arm = frame->walk_arm;
        status = xxemul_windows_unwind_arm_virtual_unwind_ex(win_seh_reader, process, width == 8u, frame->image_base, frame->control_pc, &function,
                                                             frame->kind == WIN_SEH_UNWIND ? 2u : 1u, &frame->next_walk_arm, &result, win_seh_authenticate_lr);
        if (status != XXEMUL_STATUS_OK) return status;
        frame->establisher_frame = result.establisher_frame;
        frame->handler_data = result.handler_data;
        *handler = result.handler;
        next_sp = frame->next_walk_arm.sp;
        pc = frame->next_walk_arm.pc;
    } else {
        xxemul_windows_runtime_function64 function;
        xxemul_windows_unwind64_result result;
        memset(&function, 0, sizeof(function));
        if (frame->lookup_ready) {
            status = win_seh_validate_lookup(process, frame, &function, NULL);
            frame->image_base = frame->lookup_base;
            frame->lookup_ready = 0u;
        } else status = win_seh_lookup64(process, frame->control_pc, &frame->image_base, &function);
        if (status != XXEMUL_STATUS_OK) return status;
        frame->function_entry = function.address;
        frame->next_walk = frame->walk;
        status = xxemul_windows_unwind64_virtual_unwind(win_seh_reader, process, frame->image_base, frame->control_pc, &function, frame->kind == WIN_SEH_UNWIND ? 2u : 1u,
                                                        &frame->next_walk, &result);
        if (status != XXEMUL_STATUS_OK) return status;
        frame->establisher_frame = result.establisher_frame;
        frame->handler_data = result.handler_data;
        *handler = result.handler;
        next_sp = frame->next_walk.gpr[XXEMUL_X86_RSP];
        pc = frame->next_walk.ip;
    }
    frame->walk_pending = 0u;
    if (!win_load(process, win_current_teb(process) + width, (uint8_t)width, &high) || !win_load(process, win_current_teb(process) + width * 2u, (uint8_t)width, &low))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (previous_sp < low || previous_sp > high || frame->establisher_frame < low || frame->establisher_frame > high || (pc && (next_sp < previous_sp || next_sp > high)))
        return XXEMUL_STATUS_INVALID_IMAGE;
    frame->at_target = frame->kind == WIN_SEH_UNWIND && frame->target_frame && frame->establisher_frame == frame->target_frame;
    if (frame->kind == WIN_SEH_UNWIND && frame->target_frame && frame->establisher_frame > frame->target_frame) return XXEMUL_STATUS_INVALID_IMAGE;
    if (frame->at_target) frame->flags |= 0x20u;
    else frame->flags &= ~0x20u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_seh_frame_context(xxemul_windows *process, win_seh_frame *frame, const xxemul_x86_state *cpu, const xxemul_arm_state *arm, uint8_t *bytes,
                                           size_t size)
{
    xxemul shadow = *process->emulator;
    xxemul_status status = xxemul_windows_context_restore(&shadow, frame->saved_context, size);
    if (status != XXEMUL_STATUS_OK) return status;
    memcpy(bytes, frame->saved_context, size);
    if (shadow.arch == XXEMUL_ARCH_ARM) return xxemul_windows_context_capture_arm(&shadow, arm, bytes, size, xxemul_windows_context_all(&shadow));
    return xxemul_windows_context_capture(&shadow, cpu, bytes, size, xxemul_windows_context_all(&shadow));
}

static int win_seh_dispatcher64(xxemul_windows *process, win_seh_frame *frame, uint64_t handler)
{
    unsigned width = win_word_size(process->emulator);
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    size_t size = xxemul_windows_context_size(process->emulator);
    xxemul_status status;
    status = win_seh_frame_context(process, frame, &frame->walk, &frame->walk_arm, bytes, size);
    if (status != XXEMUL_STATUS_OK || !win_write(process, frame->walk_context, bytes, size)) return 0;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        uint8_t nonvolatile[152] = {0};
        uint64_t address = frame->frame_base + 0xc00u;
        unsigned index, integer_count = width == 8u ? 11u : 8u;
        unsigned pointer_offset = width == 8u ? 0x50u : 0x2cu;
        for (index = 0; index < integer_count; ++index) {
            if (width == 8u) win_put64(nonvolatile + index * 8u, frame->walk_arm.gpr[19u + index]);
            else win_put32(nonvolatile + index * 4u, (uint32_t)frame->walk_arm.gpr[4u + index]);
        }
        for (index = 0; index < 8u; ++index) {
            const uint8_t *value = frame->walk_arm.v[index + 8u];
            memcpy(nonvolatile + integer_count * width + index * 8u, value, 8u);
        }
        if (!win_write(process, address, nonvolatile, integer_count * width + 64u) || !win_store(process, frame->dispatcher + pointer_offset, (uint8_t)width, address) ||
            (width == 4u && !win_store(process, frame->dispatcher + 0x30u, 4u, 0u)))
            return 0;
    }
    return win_store(process, frame->dispatcher, (uint8_t)width, frame->control_pc) && win_store(process, frame->dispatcher + width, (uint8_t)width, frame->image_base) &&
           win_store(process, frame->dispatcher + width * 2u, (uint8_t)width, frame->function_entry) &&
           win_store(process, frame->dispatcher + width * 3u, (uint8_t)width, frame->establisher_frame) &&
           win_store(process, frame->dispatcher + width * 4u, (uint8_t)width, frame->target_ip) &&
           win_store(process, frame->dispatcher + width * 5u, (uint8_t)width, frame->walk_context) &&
           win_store(process, frame->dispatcher + width * 6u, (uint8_t)width, handler) &&
           win_store(process, frame->dispatcher + width * 7u, (uint8_t)width, frame->handler_data) &&
           win_store(process, frame->dispatcher + width * 8u, (uint8_t)width, 0u) && win_store(process, frame->dispatcher + width * 9u, 4u, frame->scope_resume_index) &&
           win_store(process, frame->dispatcher + width * 9u + 4u, 4u, frame->control_pc_unwound);
}

#include "xxemul_windows_setjmp.inc"

static xxemul_status win_seh_finish_unwind(xxemul_windows *process, win_seh_frame *frame)
{
    if (frame->longjmp_buffer) return win_longjmp_finish_unwind(process, frame);
    xxemul *e = process->emulator;
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    size_t size = xxemul_windows_context_size(e);
    xxemul_status status;
    if (win_seh_crt_finish_target(process, frame, &status)) return status;
    if (e->arch == XXEMUL_ARCH_X86 && win_word_size(e) == 4u) {
        frame->saved.gpr[XXEMUL_X86_RAX] = (uint32_t)frame->return_value;
        if (win_seh_frame_context(process, frame, &frame->saved, &frame->saved_arm, bytes, size) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_INVALID_ARGUMENT;
        memcpy(frame->saved_context, bytes, size);
        if (!win_store(process, win_current_teb(process), 4u, frame->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
        status = xxemul_windows_context_restore(e, frame->saved_context, size);
    } else {
        if (!frame->target_frame) return win_seh_terminate(process, frame->code);
        memcpy(bytes, frame->saved_context, size);
        if (e->arch == XXEMUL_ARCH_ARM) {
            frame->walk_arm.pc = frame->target_ip & (win_word_size(e) == 8u ? UINT64_MAX : ~UINT64_C(1));
            frame->walk_arm.sp = frame->establisher_frame;
            if (win_word_size(e) == 4u) frame->walk_arm.pstate |= frame->target_ip & 1u ? 0x20u : 0u;
            frame->walk_arm.gpr[0] = frame->return_value;
            status = win_seh_frame_context(process, frame, &frame->walk, &frame->walk_arm, bytes, size);
        } else {
            frame->walk.ip = frame->target_ip;
            frame->walk.gpr[XXEMUL_X86_RSP] = frame->establisher_frame;
            frame->walk.gpr[XXEMUL_X86_RAX] = frame->return_value;
            status = win_seh_frame_context(process, frame, &frame->walk, &frame->walk_arm, bytes, size);
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (frame->code == 0x80000026u) {
            status = win_seh_longjump_context(process, frame->record, bytes, size);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (frame->unwind_context && !win_write(process, frame->unwind_context, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (frame->code == 0x80000029u) {
            xxemul shadow = *e;
            uint64_t argument = frame->record;
            if (!frame->parameter_count || !frame->information[0]) return XXEMUL_STATUS_INVALID_ARGUMENT;
            status = xxemul_windows_context_restore(&shadow, bytes, size);
            if (status != XXEMUL_STATUS_OK) return status;
            frame->saved = shadow.x86;
            frame->saved_arm = shadow.arm;
            frame->walk = shadow.x86;
            frame->walk_arm = shadow.arm;
            frame->kind = WIN_SEH_CONSOLIDATE;
            if (frame->unwind_context) frame->context = frame->unwind_context;
            else if (!win_write(process, frame->context, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
            memcpy(frame->saved_context, bytes, size);
            return win_seh_invoke(process, frame, frame->information[0], WIN_SEH_CALL_CONSOLIDATE, &argument, 1u);
        }
        status = xxemul_windows_context_restore(e, bytes, size);
    }
    if (status == XXEMUL_STATUS_OK) {
        uint64_t sp = win_seh_sp(process);
        --process->seh_depth;
        while (process->seh_depth && sp >= win_seh_saved_sp(process, &process->seh_frames[process->seh_depth - 1u])) --process->seh_depth;
    }
    return status;
}

static xxemul_status win_seh_next(xxemul_windows *process, win_seh_frame *frame)
{
    uint64_t handler, arguments[4], next, ignored;
    xxemul_status status;
    unsigned width = win_word_size(process->emulator);
    for (;;) {
        if (frame->phase == WIN_SEH_VEH || frame->phase == WIN_SEH_VCH) {
            handler = win_seh_next_vectored(process, frame);
            if (handler) {
                arguments[0] = frame->pointers;
                return win_seh_invoke(process, frame, handler, frame->phase == WIN_SEH_VEH ? WIN_SEH_CALL_VEH : WIN_SEH_CALL_VCH, arguments, 1u);
            }
            if (frame->phase == WIN_SEH_VCH) return win_seh_restore(process, frame);
            frame->phase = WIN_SEH_FRAMES;
        }
        if (frame->phase == WIN_SEH_FRAMES) {
            if (process->emulator->arch == XXEMUL_ARCH_X86 && width == 4u) {
                if (frame->kind == WIN_SEH_UNWIND && frame->registration == frame->target_frame) return win_seh_finish_unwind(process, frame);
                if (!frame->registration || frame->registration == UINT32_MAX) {
                    if (frame->kind == WIN_SEH_UNWIND) {
                        if (frame->target_frame) return win_seh_secondary(process, frame, 0xc0000029u);
                        return win_seh_finish_unwind(process, frame);
                    }
                    frame->phase = WIN_SEH_UNHANDLED;
                    continue;
                }
                if (++frame->searched > WIN_MAX_SEH_SEARCH || !win_seh_x86_registration(process, frame->registration, &next, &handler))
                    return win_seh_secondary(process, frame, 0xc0000028u);
                frame->next_registration = next;
                if (handler == process->runtime_base + WIN_SEH_NESTED_OFFSET) {
                    if (frame->kind == WIN_SEH_DISPATCH) {
                        frame->flags |= 0x10u;
                        if (!win_load(process, frame->registration + 8u, 4u, &ignored)) return XXEMUL_STATUS_ADDRESS_FAULT;
                        if (ignored > frame->nested_frame) frame->nested_frame = ignored;
                    }
                    frame->registration = next;
                    continue;
                }
                if (frame->kind == WIN_SEH_UNWIND && frame->target_frame && frame->registration > frame->target_frame)
                    return win_seh_secondary(process, frame, 0xc0000029u);
                frame->establisher_frame = frame->registration;
            } else {
                if (frame->walk_started && !frame->walk_pending) {
                    if (frame->at_target) return win_seh_finish_unwind(process, frame);
                    frame->walk = frame->next_walk;
                    frame->walk_arm = frame->next_walk_arm;
                }
                if (frame->walk_started && !(process->emulator->arch == XXEMUL_ARCH_ARM ? frame->walk_arm.pc : frame->walk.ip)) {
                    if (frame->kind == WIN_SEH_UNWIND) return win_seh_finish_unwind(process, frame);
                    frame->phase = WIN_SEH_UNHANDLED;
                    continue;
                }
                status = win_seh_walk_next(process, frame, &handler);
                if (status == WIN_SEH_CALLBACK_PENDING) {
                    arguments[0] = frame->control_pc;
                    arguments[1] = frame->lookup_parameter;
                    return win_seh_invoke(process, frame, frame->lookup_callback, WIN_SEH_CALL_FUNCTION_TABLE, arguments, 2u);
                }
                if (status != XXEMUL_STATUS_OK) {
                    if (frame->kind == WIN_SEH_DISPATCH && (status == XXEMUL_STATUS_ADDRESS_FAULT || status == XXEMUL_STATUS_INVALID_IMAGE)) {
                        frame->flags |= 8u; /* EXCEPTION_STACK_INVALID: stop the frame search. */
                        if (!win_seh_record(process, frame)) return XXEMUL_STATUS_ADDRESS_FAULT;
                        frame->phase = WIN_SEH_UNHANDLED;
                        continue;
                    }
                    return status;
                }
                frame->walk_started = 1u;
                if (!handler) continue;
                if (!win_seh_dispatcher64(process, frame, handler)) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            if (!win_seh_record(process, frame)) return XXEMUL_STATUS_ADDRESS_FAULT;
            arguments[0] = frame->record;
            arguments[1] = frame->establisher_frame;
            arguments[2] = frame->context;
            arguments[3] = process->emulator->arch == XXEMUL_ARCH_X86 && width == 4u ? frame->dispatcher + 8u : frame->dispatcher;
            return win_seh_invoke(process, frame, handler, WIN_SEH_CALL_FRAME, arguments, 4u);
        }
        if (frame->phase == WIN_SEH_UNHANDLED) {
            if (process->unhandled_filter) {
                arguments[0] = frame->pointers;
                frame->phase = WIN_SEH_RESUME;
                return win_seh_invoke(process, frame, process->unhandled_filter, WIN_SEH_CALL_UNHANDLED, arguments, 1u);
            }
            if (frame->code == 0x80000003u && process->emulator->arch == XXEMUL_ARCH_X86) {
                /* No guest handler accepted the breakpoint. Protector stubs
                 * use a bare int3 as an anti-debug/flow marker (FishPE 1.02+
                 * class); real Windows would terminate here, but for
                 * emulation continue after the trap like a NOP. Handled
                 * decoder int3s (PeX/JDPack class) never reach this branch. */
                process->emulator->x86 = frame->saved;
                if (process->seh_depth) --process->seh_depth;
                return XXEMUL_STATUS_OK;
            }
            return win_seh_terminate(process, frame->code);
        }
        return win_seh_terminate(process, frame->code);
    }
}

/* The OS C scope handler implements the public SCOPE_TABLE ABI. Native C++
 * language personalities remain guest functions; exceptions are not invented. */
static xxemul_status win_seh_longjump_context(xxemul_windows *process, uint64_t record_address, uint8_t *context, size_t size)
{
    win_seh_frame record;
    uint8_t jump[256];
    unsigned index, width = win_word_size(process->emulator);
    memset(&record, 0, sizeof(record));
    if (!win_seh_read_record(process, record_address, &record)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (record.code != 0x80000026u) return XXEMUL_STATUS_OK;
    /* Win32 longjmp is restored by its CRT; the Windows table-unwind ABI
     * applies to x64 and the two Windows ARM architectures. */
    if (process->emulator->arch == XXEMUL_ARCH_X86 && width == 4u) return XXEMUL_STATUS_OK;
    if (!record.parameter_count || !record.information[0]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (process->emulator->arch == XXEMUL_ARCH_X86) {
        static const unsigned gp_context[10] = {144u, 152u, 160u, 168u, 176u, 216u, 224u, 232u, 240u, 248u};
        if (!win_read(process, record.information[0], jump, 256u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (index = 0; index < 10u; ++index) win_put64(context + gp_context[index], win_le64(jump + 8u + index * 8u));
        win_put32(context + 52u, win_le32(jump + 88u));
        win_put32(context + 280u, win_le32(jump + 88u));
        context[256u] = jump[92u];
        context[257u] = jump[93u];
        memcpy(context + 512u, jump + 96u, 160u);
        win_put32(context + 48u, win_le32(context + 48u) | 0x10000bu);
    } else if (width == 4u) {
        if (!win_read(process, record.information[0], jump, 112u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (index = 0; index < 8u; ++index) win_put32(context + 20u + index * 4u, win_le32(jump + 4u + index * 4u));
        win_put32(context + 56u, win_le32(jump + 36u));
        win_put32(context + 64u, win_le32(jump + 40u) & ~1u);
        win_put32(context + 68u, win_le32(context + 68u) | (win_le32(jump + 40u) & 1u ? 0x20u : 0u));
        win_put32(context + 72u, win_le32(jump + 44u));
        memcpy(context + 144u, jump + 48u, 64u);
        win_put32(context, win_le32(context) | 0x200007u);
    } else {
        if (!win_read(process, record.information[0], jump, 192u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (index = 0; index < 12u; ++index) win_put64(context + 160u + index * 8u, win_le64(jump + 16u + index * 8u));
        win_put64(context + 256u, win_le64(jump + 112u));
        win_put64(context + 264u, win_le64(jump + 104u));
        win_put32(context + 784u, win_le32(jump + 120u));
        win_put32(context + 788u, win_le32(jump + 124u));
        for (index = 0; index < 8u; ++index) memcpy(context + 400u + index * 16u, jump + 128u + index * 8u, 8u);
        win_put32(context, win_le32(context) | 0x400007u);
    }
    return xxemul_windows_context_validate(process->emulator, context, size);
}

static void win_seh_set_context_pc(xxemul_windows *process, uint8_t *bytes, uint64_t pc)
{
    if (process->emulator->arch == XXEMUL_ARCH_X86) {
        if (win_word_size(process->emulator) == 8u) win_put64(bytes + 248u, pc);
        else win_put32(bytes + 184u, (uint32_t)pc);
    } else if (win_word_size(process->emulator) == 8u) win_put64(bytes + 264u, pc);
    else {
        win_put32(bytes + 64u, (uint32_t)pc & ~1u);
        win_put32(bytes + 68u, win_le32(bytes + 68u) | (pc & 1u ? 0x20u : 0u));
    }
}

static xxemul_status win_seh_scope_result(xxemul_windows *process, win_seh_frame *frame, int32_t result)
{
    if (result > 0) {
        frame->kind = WIN_SEH_UNWIND;
        frame->phase = WIN_SEH_FRAMES;
        frame->flags |= 2u;
        frame->target_frame = frame->establisher_frame;
        frame->target_ip = frame->scope_target;
        frame->return_value = frame->code;
        frame->walk = frame->saved;
        frame->walk_arm = frame->saved_arm;
        frame->walk_started = 0u;
        frame->searched = 0u;
        frame->scope_mode = 0u;
        return win_seh_next(process, frame);
    }
    if (result < 0) {
        if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[0] = 0u;
        else process->emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
        frame->call_kind = WIN_SEH_CALL_FRAME;
        return win_seh_return(process, NULL);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_seh_scope_next(xxemul_windows *process, win_seh_frame *frame)
{
    uint64_t arguments[2];
    unsigned width = win_word_size(process->emulator);
    while (frame->scope_index < frame->scope_count) {
        uint8_t bytes[16];
        uint64_t address = frame->scope_table + 4u + frame->scope_index * 16u;
        uint32_t begin, end, handler, target;
        if (!win_read(process, address, bytes, sizeof(bytes))) return XXEMUL_STATUS_ADDRESS_FAULT;
        ++frame->scope_index;
        begin = win_le32(bytes);
        end = win_le32(bytes + 4u);
        handler = win_le32(bytes + 8u);
        target = win_le32(bytes + 12u);
        if (end <= begin || frame->image_base > UINT64_MAX - end || frame->image_base > UINT64_MAX - handler || frame->image_base > UINT64_MAX - target)
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (frame->control_pc < frame->image_base + begin || frame->control_pc >= frame->image_base + end) continue;
        if (!win_store(process, frame->dispatcher + width * 9u, 4u, frame->scope_index)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (frame->kind == WIN_SEH_UNWIND) {
            if (target || ((frame->flags & 0x20u) && frame->target_ip >= frame->image_base + begin && frame->target_ip < frame->image_base + end)) continue;
            if (!handler) return XXEMUL_STATUS_INVALID_IMAGE;
            arguments[0] = 1u;
            arguments[1] = frame->establisher_frame;
            return win_seh_invoke(process, frame, frame->image_base + handler, WIN_SEH_CALL_SCOPE_FINALLY, arguments, 2u);
        }
        if (!target) continue;
        frame->scope_target = frame->image_base + target;
        if (handler == 1u) return win_seh_scope_result(process, frame, 1);
        if (!handler) return XXEMUL_STATUS_INVALID_IMAGE;
        arguments[0] = frame->pointers;
        arguments[1] = frame->establisher_frame;
        return win_seh_invoke(process, frame, frame->image_base + handler, WIN_SEH_CALL_SCOPE_FILTER, arguments, 2u);
    }
    frame->scope_mode = 0u;
    frame->call_kind = WIN_SEH_CALL_FRAME;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[0] = 1u;
    else process->emulator->x86.gpr[XXEMUL_X86_RAX] = 1u;
    return win_seh_return(process, NULL);
}

static xxemul_status win_seh_return(xxemul_windows *process, xxemul_step_info *info)
{
    win_seh_frame *frame;
    uint32_t result;
    uint64_t previous_ip = win_seh_ip(process), next;
    xxemul_status status;
    if (!process->seh_depth) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    frame = &process->seh_frames[process->seh_depth - 1u];
    if (frame->call_kind == WIN_SEH_CALL_LONGJMP) {
        status = win_longjmp_finish_unwind(process, frame);
        win_seh_step_info(process, info, previous_ip);
        return status;
    }
    result = (uint32_t)(process->emulator->arch == XXEMUL_ARCH_ARM ? process->emulator->arm.gpr[0] : process->emulator->x86.gpr[XXEMUL_X86_RAX]);
    if (win_seh_crt_return(process, frame, result, &status)) {
        win_seh_step_info(process, info, previous_ip);
        return status;
    }
    if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u && frame->call_kind == WIN_SEH_CALL_FRAME)
        if (!win_store(process, win_current_teb(process), 4u, frame->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (frame->call_kind == WIN_SEH_CALL_CONSOLIDATE) {
        uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
        size_t size = xxemul_windows_context_size(process->emulator);
        uint64_t pc = process->emulator->arch == XXEMUL_ARCH_ARM ? process->emulator->arm.gpr[0] : process->emulator->x86.gpr[XXEMUL_X86_RAX];
        if (!win_read(process, frame->context, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_seh_set_context_pc(process, bytes, pc);
        status = xxemul_windows_context_validate(process->emulator, bytes, size);
        if (status == XXEMUL_STATUS_OK && !win_write(process, frame->context, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (status == XXEMUL_STATUS_OK) {
            status = xxemul_windows_context_restore(process->emulator, bytes, size);
            if (status == XXEMUL_STATUS_OK) {
                --process->seh_depth;
                win_seh_abandon(process);
            }
        }
    } else if (frame->call_kind == WIN_SEH_CALL_FUNCTION_TABLE) {
        frame->lookup_result = process->emulator->arch == XXEMUL_ARCH_ARM ? process->emulator->arm.gpr[0] : process->emulator->x86.gpr[XXEMUL_X86_RAX];
        frame->lookup_ready = 1u;
        if (frame->kind == WIN_SEH_LOOKUP_API) {
            xxemul_windows_runtime_function64 function;
            xxemul_windows_runtime_function_arm arm_function;
            status = win_seh_validate_lookup(process, frame, &function, &arm_function);
            if (status == XXEMUL_STATUS_OK) {
                uint64_t address = process->emulator->arch == XXEMUL_ARCH_ARM ? arm_function.address : function.address;
                if (!win_store(process, frame->lookup_output, win_word_size(process->emulator), address ? frame->lookup_base : 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                status = xxemul_windows_context_restore(process->emulator, frame->saved_context, xxemul_windows_context_size(process->emulator));
                if (status == XXEMUL_STATUS_OK) {
                    if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[0] = address;
                    else process->emulator->x86.gpr[XXEMUL_X86_RAX] = address;
                    --process->seh_depth;
                }
            }
        } else status = win_seh_next(process, frame);
    } else if (frame->call_kind == WIN_SEH_CALL_SCOPE_FILTER) {
        if ((int32_t)result) status = win_seh_scope_result(process, frame, (int32_t)result);
        else status = win_seh_scope_next(process, frame);
    } else if (frame->call_kind == WIN_SEH_CALL_SCOPE_FINALLY) status = win_seh_scope_next(process, frame);
    else if (frame->kind == WIN_SEH_FILTER_API) {
        status = xxemul_windows_context_restore(process->emulator, frame->saved_context, xxemul_windows_context_size(process->emulator));
        if (status == XXEMUL_STATUS_OK) {
            if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[0] = result;
            else process->emulator->x86.gpr[XXEMUL_X86_RAX] = result;
            --process->seh_depth;
        }
    } else if (frame->call_kind == WIN_SEH_CALL_VCH) {
        if (result == UINT32_MAX) frame->vectored_cursor = frame->vectored_count;
        status = win_seh_next(process, frame);
    } else if (frame->call_kind == WIN_SEH_CALL_VEH || frame->call_kind == WIN_SEH_CALL_UNHANDLED) {
        if (result == UINT32_MAX) {
            if (frame->flags & 1u) status = win_seh_secondary(process, frame, 0xc0000025u);
            else status = win_seh_resume(process, frame);
        } else if (frame->call_kind == WIN_SEH_CALL_UNHANDLED) status = win_seh_terminate(process, frame->code);
        else status = win_seh_next(process, frame);
    } else if (frame->call_kind == WIN_SEH_CALL_FRAME && frame->kind == WIN_SEH_UNWIND) {
        if (result == 3u && process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u) {
            if (!win_load(process, frame->dispatcher + 8u, 4u, &next) || !win_seh_x86_registration(process, next, &frame->next_registration, &previous_ip))
                status = win_seh_secondary(process, frame, 0xc0000028u);
            else {
                frame->flags |= 0x40u;
                frame->registration = frame->next_registration;
                if (!win_store(process, win_current_teb(process), 4u, frame->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
                status = win_seh_next(process, frame);
            }
        } else if (result == 3u) {
            uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
            xxemul shadow = *process->emulator;
            size_t size = xxemul_windows_context_size(&shadow);
            unsigned width = win_word_size(&shadow);
            uint64_t context, scope;
            if (!win_load(process, frame->dispatcher + width * 5u, (uint8_t)width, &context) || !win_load(process, frame->dispatcher + width * 9u, 4u, &scope) ||
                !win_read(process, context, bytes, size))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            status = xxemul_windows_context_restore(&shadow, bytes, size);
            if (status == XXEMUL_STATUS_OK) {
                frame->walk = shadow.x86;
                frame->walk_arm = shadow.arm;
                frame->walk_started = 0u;
                frame->scope_resume_index = scope;
                frame->flags |= 0x40u;
                status = win_seh_next(process, frame);
            }
        } else if (result != 1u) status = win_seh_secondary(process, frame, 0xc0000026u);
        else {
            if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u) {
                frame->registration = frame->next_registration;
                if (!win_store(process, win_current_teb(process), 4u, frame->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            frame->flags &= ~0x40u;
            status = win_seh_next(process, frame);
        }
    } else if (frame->call_kind == WIN_SEH_CALL_FRAME) {
        if (result == 0u) {
            if (frame->flags & 1u) status = win_seh_secondary(process, frame, 0xc0000025u);
            else status = win_seh_resume(process, frame);
        } else if (result == 1u || result == 2u) {
            if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u) {
                if (result == 2u) {
                    if (!win_load(process, frame->dispatcher + 8u, 4u, &next)) return XXEMUL_STATUS_ADDRESS_FAULT;
                    if (next > frame->nested_frame) frame->nested_frame = next;
                    frame->flags |= 0x10u;
                }
                if (frame->registration == frame->nested_frame) frame->flags &= ~0x10u;
                frame->registration = frame->next_registration;
            }
            status = win_seh_next(process, frame);
        } else status = win_seh_secondary(process, frame, 0xc0000026u);
    } else status = XXEMUL_STATUS_INVALID_IMAGE;
    win_seh_step_info(process, info, previous_ip);
    return status;
}

int xxemul_windows_try_exception(xxemul_windows *process, const xxemul_x86_state *before, xxemul_status status, xxemul_step_info *info)
{
    uint64_t parameters[2];
    uint32_t code;
    xxemul_x86_state state;
    xxemul_status dispatch;
    if (!process || !before || process->emulator->arch != XXEMUL_ARCH_X86) return 0;
    code = process->emulator->windows_exception_code;
    if (!code && status == XXEMUL_STATUS_ADDRESS_FAULT) code = 0xc0000005u;
    if (!code && status == XXEMUL_STATUS_BREAKPOINT) code = 0x80000003u;
    if (!code && status == XXEMUL_WINDOWS_SINGLE_STEP_FAULT) code = 0x80000004u;
    if (!code) return 0;
    state = *before;
    if (status == XXEMUL_STATUS_ADDRESS_FAULT && process->emulator->x86_rep_partial) {
        state = process->emulator->x86;
        state.ip = before->ip;
    }
    if (code == 0x80000003u || code == 0x80000004u || code == 0xc0000095u) state.ip = process->emulator->x86.ip;
    parameters[0] = process->emulator->fault_access;
    parameters[1] = process->emulator->fault_address_valid ? process->emulator->fault_address : 0u;
    dispatch = win_seh_begin(process, &state, NULL, code, 0u, code == 0x80000004u || code == 0xc0000095u ? state.ip : before->ip, 0u, code == 0xc0000005u ? 2u : 0u,
                             parameters, status, 1);
    if (dispatch != XXEMUL_STATUS_OK && dispatch != XXEMUL_STATUS_HALTED) {
        if (process->seh_depth) --process->seh_depth;
        return 0;
    }
    win_seh_step_info(process, info, before->ip);
    return 1;
}

int xxemul_windows_try_arm_exception(xxemul_windows *process, const xxemul_arm_state *before, xxemul_status status, xxemul_step_info *info)
{
    uint64_t parameters[2];
    uint32_t code;
    xxemul_arm_state state;
    xxemul_status dispatch;
    if (!process || !before || process->emulator->arch != XXEMUL_ARCH_ARM) return 0;
    code = process->emulator->windows_exception_code;
    if (!code && status == XXEMUL_STATUS_ADDRESS_FAULT) code = 0xc0000005u;
    if (!code && status == XXEMUL_STATUS_BREAKPOINT) code = 0x80000003u;
    if (!code) return 0;
    state = *before;
    if (code == 0x80000003u || code == 0x80000004u) state.pc = process->emulator->arm.pc;
    parameters[0] = process->emulator->fault_access;
    parameters[1] = process->emulator->fault_address_valid ? process->emulator->fault_address : 0u;
    dispatch = win_seh_begin(process, NULL, &state, code, 0u, before->pc, 0u, code == 0xc0000005u ? 2u : 0u, parameters, status, 1);
    if (dispatch != XXEMUL_STATUS_OK && dispatch != XXEMUL_STATUS_HALTED) {
        if (process->seh_depth) --process->seh_depth;
        return 0;
    }
    win_seh_step_info(process, info, before->pc);
    return 1;
}

static void win_seh_abandon(xxemul_windows *process)
{
    uint64_t sp = win_seh_sp(process), head;
    while (process->seh_depth) {
        win_seh_frame *frame = &process->seh_frames[process->seh_depth - 1u];
        if (sp < win_seh_saved_sp(process, frame)) break;
        if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u && win_load(process, win_current_teb(process), 4u, &head) &&
            head == frame->dispatcher)
            (void)win_store(process, win_current_teb(process), 4u, frame->original_registration);
        --process->seh_depth;
    }
}

static void win_seh_api_caller(xxemul_windows *process, const win_api *api, uint64_t return_address, xxemul_x86_state *cpu, xxemul_arm_state *arm)
{
    xxemul *e = process->emulator;
    unsigned width = win_word_size(e);
    *cpu = e->x86;
    *arm = e->arm;
    if (e->arch == XXEMUL_ARCH_ARM) {
        arm->pc = return_address & (width == 8u ? UINT64_MAX : ~UINT64_C(1));
        if (width == 4u) arm->pstate = (arm->pstate & ~UINT32_C(0x20)) | (return_address & 1u ? 0x20u : 0u);
    } else {
        cpu->ip = return_address;
        cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u + (api->caller_cleans ? 0u : (uint64_t)api->argument_count * 4u);
    }
}

static xxemul_status win_seh_unwind_begin(xxemul_windows *process, const xxemul_x86_state *cpu, const xxemul_arm_state *arm, const uint64_t *arguments, int extended,
                                         uint64_t longjmp_buffer)
{
    win_seh_frame *frame;
    uint64_t head;
    if (process->seh_depth >= WIN_MAX_SEH_DEPTH) return win_seh_terminate(process, 0xc00000fdu);
    frame = &process->seh_frames[process->seh_depth];
    memset(frame, 0, sizeof(*frame));
    frame->saved = *cpu;
    frame->saved_arm = *arm;
    frame->saved_mode = process->emulator->mode;
    frame->walk = *cpu;
    frame->walk_arm = *arm;
    if (!win_seh_arena(process, frame, win_seh_saved_sp(process, frame))) return XXEMUL_STATUS_ADDRESS_FAULT;
    frame->kind = WIN_SEH_UNWIND;
    frame->phase = WIN_SEH_FRAMES;
    frame->target_frame = arguments[0];
    frame->target_ip = arguments[1];
    frame->return_value = arguments[3];
    frame->unwind_context = extended ? arguments[4] : 0u;
    frame->longjmp_buffer = longjmp_buffer;
    frame->code = longjmp_buffer ? 0x80000026u : 0xc0000027u;
    frame->exception_address = process->emulator->arch == XXEMUL_ARCH_ARM ? arm->pc : cpu->ip;
    if (arguments[2] && !win_seh_read_record(process, arguments[2], frame)) return XXEMUL_STATUS_ADDRESS_FAULT;
    frame->flags |= 2u | (frame->target_frame ? 0u : 4u);
    if (process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u) {
        if (!win_load(process, win_current_teb(process), 4u, &head)) return XXEMUL_STATUS_ADDRESS_FAULT;
        frame->original_registration = frame->registration = head;
    }
    if (!win_seh_capture(process, frame) || !win_seh_record(process, frame)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (arguments[2] && !win_store(process, arguments[2] + 4u, 4u, frame->flags)) return XXEMUL_STATUS_ADDRESS_FAULT;
    ++process->seh_depth;
    return win_seh_next(process, frame);
}

static xxemul_status win_longjmp_begin(xxemul_windows *process, const xxemul_x86_state *caller, const xxemul_arm_state *arm, const uint64_t *args)
{
    uint8_t jump[WIN_JUMP_DATA];
    uint64_t head;
    xxemul_status status = win_longjmp_read(process, args[0], jump);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!win_load(process, win_current_teb(process), 4u, &head)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint64_t registration = win_le32(jump + WIN_JUMP_REGISTRATION);
    if (head != registration || win_le32(jump + WIN_JUMP_UNWIND)) {
        const uint64_t unwind[] = {registration, 0u, 0u, args[1]};
        return win_seh_unwind_begin(process, caller, arm, unwind, 0, args[0]);
    }
    win_longjmp_restore(process->emulator, jump, (uint32_t)args[1]);
    win_seh_abandon(process);
    return XXEMUL_STATUS_OK;
}

#include "xxemul_windows_seh_crt.inc"

static int win_exception_api(xxemul_windows *process, const win_api *api, const uint64_t *arguments, uint64_t return_address, xxemul_step_info *info,
                             xxemul_status *status)
{
    xxemul *e = process->emulator;
    const char *name = api->name;
    xxemul_x86_state caller;
    xxemul_arm_state arm;
    uint64_t ip = win_seh_ip(process), value = 0u;
    unsigned width = win_word_size(e);
    size_t size = xxemul_windows_context_size(e);
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT64_SIZE];
    if (e->arch == XXEMUL_ARCH_X86 && width == 4u && win_equal(name, "_setjmp3")) {
        *status = win_setjmp3_capture(process, arguments, return_address);
        win_seh_step_info(process, info, ip);
        return 1;
    }
    win_seh_api_caller(process, api, return_address, &caller, &arm);
    if (e->arch == XXEMUL_ARCH_X86 && width == 4u && win_equal(name, "longjmp")) {
        *status = win_longjmp_begin(process, &caller, &arm, arguments);
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_seh_crt_api(process, name, arguments, status)) {
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "_abnormal_termination") || win_equal(name, "__abnormal_termination")) {
        value = process->seh_depth && process->seh_frames[process->seh_depth - 1u].crt.active &&
                process->seh_frames[process->seh_depth - 1u].call_kind == WIN_SEH_CALL_CRT_FINALLY;
        goto exception_api_result;
    }
    if (win_equal(name, "RaiseException") || win_equal(name, "RtlRaiseStatus") || win_equal(name, "RtlRaiseException") || win_equal(name, "NtRaiseException") ||
        win_equal(name, "ZwRaiseException")) {
        win_seh_frame record;
        unsigned index;
        int nt = win_equal(name, "NtRaiseException") || win_equal(name, "ZwRaiseException");
        memset(&record, 0, sizeof(record));
        record.code = (uint32_t)arguments[0];
        record.exception_address = return_address;
        if (win_equal(name, "RaiseException")) {
            record.flags = (uint32_t)arguments[1] & 1u;
            if (arguments[3]) {
                if (arguments[2] > 15u) {
                    record.code = 0xc000000du;
                    record.flags = 1u;
                } else {
                    record.parameter_count = (uint32_t)arguments[2];
                    for (index = 0; index < record.parameter_count; ++index)
                        if (!win_load(process, arguments[3] + index * width, (uint8_t)width, &record.information[index])) {
                            *status = XXEMUL_STATUS_ADDRESS_FAULT;
                            return 1;
                        }
                }
            }
        } else if (win_equal(name, "RtlRaiseStatus")) record.flags = 1u;
        else {
            if (!win_seh_read_record(process, arguments[0], &record)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (nt) {
                xxemul shadow = *e;
                if (!win_read(process, arguments[1], bytes, size)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                *status = xxemul_windows_context_restore(&shadow, bytes, size);
                if (*status != XXEMUL_STATUS_OK) return 1;
                caller = shadow.x86;
                arm = shadow.arm;
            } else {
                record.exception_address = return_address;
                if (!win_store(process, arguments[0] + (width == 8u ? 16u : 12u), (uint8_t)width, return_address)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
            }
        }
        *status = win_seh_begin(process, &caller, &arm, record.code, record.flags, record.exception_address, record.linked_record, record.parameter_count,
                                record.information, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, !nt || arguments[2]);
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "NtContinue") || win_equal(name, "ZwContinue") || win_equal(name, "RtlRestoreContext")) {
        int restore = win_equal(name, "RtlRestoreContext");
        if (!win_read(process, arguments[0], bytes, size)) {
            if (restore) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            value = 0xc0000005u;
            e->windows_exception_code = 0u;
            goto exception_api_result;
        }
        if (restore && arguments[1]) {
            win_seh_frame record;
            memset(&record, 0, sizeof(record));
            if (!win_seh_read_record(process, arguments[1], &record)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (record.code == 0x80000029u) {
                win_seh_frame *frame;
                xxemul shadow = *e;
                uint64_t callback_argument = arguments[1];
                if (!record.parameter_count || !record.information[0]) {
                    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
                    return 1;
                }
                *status = xxemul_windows_context_restore(&shadow, bytes, size);
                if (*status != XXEMUL_STATUS_OK) return 1;
                if (process->seh_depth >= WIN_MAX_SEH_DEPTH) {
                    *status = win_seh_terminate(process, 0xc00000fdu);
                    return 1;
                }
                frame = &process->seh_frames[process->seh_depth];
                memset(frame, 0, sizeof(*frame));
                frame->saved = shadow.x86;
                frame->saved_arm = shadow.arm;
                frame->walk = shadow.x86;
                frame->walk_arm = shadow.arm;
                frame->kind = WIN_SEH_CONSOLIDATE;
                if (!win_seh_arena(process, frame, win_seh_sp(process))) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                frame->context = arguments[0];
                memcpy(frame->saved_context, bytes, size);
                ++process->seh_depth;
                *status = win_seh_invoke(process, frame, record.information[0], WIN_SEH_CALL_CONSOLIDATE, &callback_argument, 1u);
                win_seh_step_info(process, info, ip);
                return 1;
            }
            *status = win_seh_longjump_context(process, arguments[1], bytes, size);
            if (*status != XXEMUL_STATUS_OK) return 1;
            if (!win_write(process, arguments[0], bytes, size)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        {
            xxemul shadow = *e;
            uint8_t normalized[XXEMUL_WINDOWS_CONTEXT64_SIZE] = {0};
            shadow.x86 = caller;
            shadow.arm = arm;
            if (!restore) {
                shadow.x86.gpr[XXEMUL_X86_RAX] = 0u;
                shadow.arm.gpr[0] = 0u;
            }
            *status = xxemul_windows_context_restore(&shadow, bytes, size);
            if (*status != XXEMUL_STATUS_OK) {
                if (restore) return 1;
                value = *status == XXEMUL_STATUS_ADDRESS_FAULT                                                             ? 0xc0000005u
                        : (*status == XXEMUL_STATUS_UNSUPPORTED_IMAGE || *status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) ? 0xc00000bbu
                                                                                                                           : 0xc000000du;
                e->windows_exception_code = 0u;
                goto exception_api_result;
            }
            *status = e->arch == XXEMUL_ARCH_ARM ? xxemul_windows_context_capture_arm(&shadow, &shadow.arm, normalized, size, xxemul_windows_context_all(&shadow))
                                                 : xxemul_windows_context_capture(&shadow, &shadow.x86, normalized, size, xxemul_windows_context_all(&shadow));
            if (*status == XXEMUL_STATUS_OK) *status = xxemul_windows_context_restore(e, normalized, size);
            if (*status == XXEMUL_STATUS_OK) {
                win_seh_abandon(process);
                e->halted = 0u;
            }
        }
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "RtlCaptureContext")) {
        memset(bytes, 0, sizeof(bytes));
        *status = e->arch == XXEMUL_ARCH_ARM ? xxemul_windows_context_capture_arm(e, &arm, bytes, size, xxemul_windows_context_all(e))
                                             : xxemul_windows_context_capture(e, &caller, bytes, size, xxemul_windows_context_all(e));
        if (*status == XXEMUL_STATUS_OK && !win_write(process, arguments[0], bytes, size)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (*status == XXEMUL_STATUS_OK) {
            e->x86 = caller;
            e->arm = arm;
            if (e->arch == XXEMUL_ARCH_ARM && width == 4u) e->mode = arm.pstate & 0x20u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        }
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "RtlUnwind") || win_equal(name, "RtlUnwindEx")) {
        *status = win_seh_unwind_begin(process, &caller, &arm, arguments, win_equal(name, "RtlUnwindEx"), 0u);
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "__C_specific_handler")) {
        win_seh_frame *frame;
        uint64_t count;
        if (!process->seh_depth || (e->arch == XXEMUL_ARCH_X86 && width == 4u)) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return 1;
        }
        frame = &process->seh_frames[process->seh_depth - 1u];
        if (frame->call_kind != WIN_SEH_CALL_FRAME || arguments[0] != frame->record || arguments[1] != frame->establisher_frame || arguments[2] != frame->context ||
            arguments[3] != frame->dispatcher || !frame->handler_data) {
            *status = XXEMUL_STATUS_INVALID_ARGUMENT;
            return 1;
        }
        frame->scope_table = frame->handler_data;
        if (!win_load(process, frame->scope_table, 4u, &count)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (count > 4096u || !win_memory_span(process, frame->scope_table, 4u + count * 16u)) {
            *status = XXEMUL_STATUS_INVALID_IMAGE;
            return 1;
        }
        frame->scope_count = count;
        frame->scope_index = frame->scope_resume_index;
        frame->scope_resume_index = 0u;
        frame->scope_mode = 1u;
        *status = win_seh_scope_next(process, frame);
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "UnhandledExceptionFilter")) {
        win_seh_frame *frame;
        uint64_t record, context;
        if (!win_load(process, arguments[0], (uint8_t)width, &record) || !win_load(process, arguments[0] + width, (uint8_t)width, &context)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (!process->unhandled_filter) {
            value = 1u;
            goto exception_api_result;
        }
        if (process->seh_depth >= WIN_MAX_SEH_DEPTH) {
            *status = win_seh_terminate(process, 0xc00000fdu);
            return 1;
        }
        frame = &process->seh_frames[process->seh_depth];
        memset(frame, 0, sizeof(*frame));
        frame->saved = caller;
        frame->saved_arm = arm;
        if (!win_seh_arena(process, frame, win_seh_saved_sp(process, frame))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        frame->kind = WIN_SEH_FILTER_API;
        if (e->arch == XXEMUL_ARCH_ARM) *status = xxemul_windows_context_capture_arm(e, &arm, frame->saved_context, size, xxemul_windows_context_all(e));
        else *status = xxemul_windows_context_capture(e, &caller, frame->saved_context, size, xxemul_windows_context_all(e));
        if (*status != XXEMUL_STATUS_OK) return 1;
        frame->record = record;
        frame->context = context;
        frame->pointers = arguments[0];
        ++process->seh_depth;
        *status = win_seh_invoke(process, frame, process->unhandled_filter, WIN_SEH_CALL_UNHANDLED, arguments, 1u);
        win_seh_step_info(process, info, ip);
        return 1;
    }
    if (win_equal(name, "RtlInstallFunctionTableCallback")) {
        size_t index, free_slot = 64u;
        value = 0u;
        if ((e->arch == XXEMUL_ARCH_X86 && width == 4u) || (arguments[0] & 3u) != 3u || !arguments[2] || !arguments[3] || arguments[2] > UINT32_MAX ||
            arguments[1] > UINT64_MAX - arguments[2])
            goto exception_api_result;
        for (index = 0; index < 64u; ++index) {
            win_function_callback *entry = &process->function_callbacks[index];
            if (!entry->active) {
                if (free_slot == 64u) free_slot = index;
                continue;
            }
            if (entry->identifier == arguments[0] || (entry->base < arguments[1] + arguments[2] && arguments[1] < entry->end)) goto exception_api_result;
        }
        if (free_slot < 64u) {
            win_function_callback *entry = &process->function_callbacks[free_slot];
            entry->identifier = arguments[0];
            entry->base = arguments[1];
            entry->end = arguments[1] + arguments[2];
            entry->callback = arguments[3];
            entry->context = arguments[4];
            entry->active = 1u;
            value = 1u;
        }
        goto exception_api_result;
    }
    if (win_equal(name, "RtlAddFunctionTable")) {
        if (e->arch == XXEMUL_ARCH_ARM)
            value = xxemul_windows_unwind_arm_add_table(win_seh_reader, process, width == 8u, &process->arm_function_tables, arguments[0], (uint32_t)arguments[1],
                                                        arguments[2]) == XXEMUL_STATUS_OK;
        else if (width == 8u)
            value = xxemul_windows_unwind64_add_table(win_seh_reader, process, &process->function_tables, arguments[0], (uint32_t)arguments[1], arguments[2]) ==
                    XXEMUL_STATUS_OK;
        else {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return 1;
        }
    } else if (win_equal(name, "RtlDeleteFunctionTable")) {
        size_t index;
        for (index = 0; index < 64u; ++index) {
            win_function_callback *entry = &process->function_callbacks[index];
            if (entry->active && entry->identifier == arguments[0]) {
                entry->active = 0u;
                value = 1u;
                goto exception_api_result;
            }
        }
        if (e->arch == XXEMUL_ARCH_ARM) value = xxemul_windows_unwind_arm_delete_table(&process->arm_function_tables, arguments[0]);
        else if (width == 8u) value = xxemul_windows_unwind64_delete_table(&process->function_tables, arguments[0]);
        else {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return 1;
        }
    } else if (win_equal(name, "RtlLookupFunctionEntry")) {
        uint64_t base;
        win_function_callback *entry = win_seh_find_callback(process, arguments[0]);
        if (entry) {
            win_seh_frame *frame;
            uint64_t callback_arguments[2] = {arguments[0], entry->context};
            if (process->seh_depth >= WIN_MAX_SEH_DEPTH) {
                *status = win_seh_terminate(process, 0xc00000fdu);
                return 1;
            }
            frame = &process->seh_frames[process->seh_depth];
            memset(frame, 0, sizeof(*frame));
            frame->saved = caller;
            frame->saved_arm = arm;
            frame->walk = caller;
            frame->walk_arm = arm;
            frame->kind = WIN_SEH_LOOKUP_API;
            frame->control_pc = arguments[0];
            frame->lookup_output = arguments[1];
            frame->lookup_base = entry->base;
            if (!win_seh_arena(process, frame, win_seh_saved_sp(process, frame))) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (!win_seh_capture(process, frame)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            ++process->seh_depth;
            *status = win_seh_invoke(process, frame, entry->callback, WIN_SEH_CALL_FUNCTION_TABLE, callback_arguments, 2u);
            win_seh_step_info(process, info, ip);
            return 1;
        }
        if (e->arch == XXEMUL_ARCH_ARM) {
            xxemul_windows_runtime_function_arm function;
            memset(&function, 0, sizeof(function));
            *status = win_seh_lookup_arm(process, arguments[0], &base, &function);
            value = function.address;
        } else if (width == 8u) {
            xxemul_windows_runtime_function64 function;
            memset(&function, 0, sizeof(function));
            *status = win_seh_lookup64(process, arguments[0], &base, &function);
            value = function.address;
        } else {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return 1;
        }
        if (*status != XXEMUL_STATUS_OK) return 1;
        if (!win_store(process, arguments[1], (uint8_t)width, base)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    } else if (win_equal(name, "RtlVirtualUnwind")) {
        xxemul_windows_runtime_function64 function;
        xxemul_windows_unwind64_result result;
        xxemul shadow = *e;
        uint8_t raw[12], pointers[256];
        unsigned index;
        if (e->arch == XXEMUL_ARCH_ARM) {
            xxemul_windows_runtime_function_arm arm_function;
            xxemul_windows_unwind_arm_result arm_result;
            unsigned pointer_count = width == 8u ? 20u : 17u;
            memset(&arm_function, 0, sizeof(arm_function));
            if (arguments[3]) {
                if (!win_read(process, arguments[3], raw, 8u)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
                *status = xxemul_windows_unwind_arm_lookup_table(win_seh_reader, process, width == 8u, arguments[3], 1u, arguments[1], arguments[2], &arm_function);
                if (*status != XXEMUL_STATUS_OK) return 1;
                if (!arm_function.address) {
                    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
                    return 1;
                }
            }
            if (!win_read(process, arguments[4], bytes, size)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            *status = xxemul_windows_context_restore(&shadow, bytes, size);
            if (*status != XXEMUL_STATUS_OK) return 1;
            *status = xxemul_windows_unwind_arm_virtual_unwind_ex(win_seh_reader, process, width == 8u, arguments[1], arguments[2], &arm_function, (unsigned)arguments[0],
                                                                  &shadow.arm, &arm_result, win_seh_authenticate_lr);
            if (*status != XXEMUL_STATUS_OK) return 1;
            *status = xxemul_windows_context_capture_arm(&shadow, &shadow.arm, bytes, size, win_le32(bytes));
            if (*status != XXEMUL_STATUS_OK) return 1;
            if (!win_memory_span(process, arguments[4], size) || !win_memory_span(process, arguments[5], width) || !win_memory_span(process, arguments[6], width) ||
                (arguments[7] && !win_memory_span(process, arguments[7], pointer_count * width))) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (!win_write(process, arguments[4], bytes, size) || !win_store(process, arguments[5], (uint8_t)width, arm_result.handler_data) ||
                !win_store(process, arguments[6], (uint8_t)width, arm_result.establisher_frame)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            if (arguments[7]) {
                memset(pointers, 0, sizeof(pointers));
                for (index = 0; index < pointer_count; ++index) {
                    uint64_t address;
                    unsigned integer_count = width == 8u ? 12u : 9u;
                    if (index < integer_count) address = arm_result.integer_save[width == 8u ? index + 19u : (index == 8u ? 14u : index + 4u)];
                    else address = arm_result.vfp_save[index - integer_count + 8u];
                    if (width == 8u) win_put64(pointers + index * width, address);
                    else win_put32(pointers + index * width, (uint32_t)address);
                }
                if (!win_write(process, arguments[7], pointers, pointer_count * width)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
            }
            value = arm_result.handler;
            goto exception_api_result;
        }
        if (width != 8u) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return 1;
        }
        memset(&function, 0, sizeof(function));
        if (arguments[3]) {
            if (!win_read(process, arguments[3], raw, sizeof(raw))) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            function.address = arguments[3];
            function.begin_address = win_le32(raw);
            function.end_address = win_le32(raw + 4u);
            function.unwind_data = win_le32(raw + 8u);
        }
        if (!win_read(process, arguments[4], bytes, size)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        *status = xxemul_windows_context_restore(&shadow, bytes, size);
        if (*status != XXEMUL_STATUS_OK) return 1;
        *status = xxemul_windows_unwind64_virtual_unwind(win_seh_reader, process, arguments[1], arguments[2], &function, (unsigned)arguments[0], &shadow.x86, &result);
        if (*status != XXEMUL_STATUS_OK) return 1;
        *status = xxemul_windows_context_capture(&shadow, &shadow.x86, bytes, size, win_le32(bytes + 48u));
        if (*status != XXEMUL_STATUS_OK) return 1;
        if (!win_memory_span(process, arguments[4], size) || !win_memory_span(process, arguments[5], 8u) || !win_memory_span(process, arguments[6], 8u) ||
            (arguments[7] && !win_memory_span(process, arguments[7], sizeof(pointers)))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (!win_write(process, arguments[4], bytes, size) || !win_store(process, arguments[5], 8u, result.handler_data) ||
            !win_store(process, arguments[6], 8u, result.establisher_frame)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (arguments[7]) {
            memset(pointers, 0, sizeof(pointers));
            for (index = 0; index < 16u; ++index) {
                win_put64(pointers + index * 8u, result.xmm_save[index]);
                win_put64(pointers + 128u + index * 8u, result.integer_save[index]);
            }
            if (!win_write(process, arguments[7], pointers, sizeof(pointers))) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        value = result.handler;
    } else return 0;
exception_api_result:
    if (e->arch == XXEMUL_ARCH_ARM) {
        e->arm = arm;
        e->arm.gpr[0] = value;
        if (width == 4u) e->mode = arm.pstate & 0x20u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
    } else {
        e->x86 = caller;
        e->x86.gpr[XXEMUL_X86_RAX] = width == 8u ? value : (uint32_t)value;
    }
    *status = XXEMUL_STATUS_OK;
    win_seh_step_info(process, info, ip);
    return 1;
}

static void win_thread_save(xxemul_windows *process, win_thread_context *thread)
{
    xxemul *e = process->emulator;
    uint8_t width = win_word_size(e);
    thread->cpu = e->x86;
    thread->arm_cpu = e->arm;
    thread->cpu_mode = e->mode;
    thread->arm_thread_pointer = e->arm_thread_pointer;
    thread->arm_thread_pointer_valid = e->arm_thread_pointer_valid;
    memcpy(thread->arm_break_value, e->arm_break_value, sizeof(thread->arm_break_value));
    memcpy(thread->arm_watch_value, e->arm_watch_value, sizeof(thread->arm_watch_value));
    memcpy(thread->arm_break_control, e->arm_break_control, sizeof(thread->arm_break_control));
    memcpy(thread->arm_watch_control, e->arm_watch_control, sizeof(thread->arm_watch_control));
    memcpy(thread->x87_raw, e->x87_raw, sizeof(thread->x87_raw));
    thread->x87_tags = e->x87_tags;
    memcpy(thread->x87_stack, e->x87_stack, sizeof(thread->x87_stack));
    memcpy(thread->x87_int_val, e->x87_int_val, sizeof(thread->x87_int_val));
    memcpy(thread->x87_is_int, e->x87_is_int, sizeof(thread->x87_is_int));
    thread->x87_depth = e->x87_depth;
    thread->x87_top = e->x87_top;
    thread->x87_control = e->x87_control;
    thread->x87_status = e->x87_status;
    memcpy(thread->x86_debug, e->x86_debug, sizeof(thread->x86_debug));
    thread->x86_mxcsr = e->x86_mxcsr;
    if (process->structures_ready && win_tls_read_slots(process, thread, thread->tls_values))
        memcpy(process->tls_values, thread->tls_values, sizeof(process->tls_values));
    else memcpy(thread->tls_values, process->tls_values, sizeof(thread->tls_values));
    {
        uint64_t error;
        if (win_load(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, &error)) process->last_error = (uint32_t)error;
    }
    thread->last_error = process->last_error;
    (void)win_load(process, win_current_teb(process), width, &thread->seh_head);
    (void)win_load(process, win_current_teb(process) + width, width, &thread->stack_base);
    (void)win_load(process, win_current_teb(process) + width * 2u, width, &thread->stack_limit);
    memcpy(thread->seh_frames, process->seh_frames, sizeof(thread->seh_frames));
    thread->seh_depth = process->seh_depth;
    memcpy(thread->qsort_frames, process->qsort_frames, sizeof(thread->qsort_frames));
    thread->qsort_depth = process->qsort_depth;
    memcpy(thread->initterm_frames, process->initterm_frames, sizeof(thread->initterm_frames));
    thread->initterm_depth = process->initterm_depth;
}

static void win_thread_restore(xxemul_windows *process, const win_thread_context *thread)
{
    xxemul *e = process->emulator;
    uint8_t width = win_word_size(e);
    e->x86 = thread->cpu;
    e->arm = thread->arm_cpu;
    e->mode = thread->cpu_mode;
    e->arm_thread_pointer = thread->arm_thread_pointer;
    e->arm_thread_pointer_valid = thread->arm_thread_pointer_valid;
    memcpy(e->arm_break_value, thread->arm_break_value, sizeof(thread->arm_break_value));
    memcpy(e->arm_watch_value, thread->arm_watch_value, sizeof(thread->arm_watch_value));
    memcpy(e->arm_break_control, thread->arm_break_control, sizeof(thread->arm_break_control));
    memcpy(e->arm_watch_control, thread->arm_watch_control, sizeof(thread->arm_watch_control));
    memcpy(e->x87_raw, thread->x87_raw, sizeof(e->x87_raw));
    e->x87_tags = thread->x87_tags;
    memcpy(e->x87_stack, thread->x87_stack, sizeof(thread->x87_stack));
    memcpy(e->x87_int_val, thread->x87_int_val, sizeof(thread->x87_int_val));
    memcpy(e->x87_is_int, thread->x87_is_int, sizeof(thread->x87_is_int));
    e->x87_depth = thread->x87_depth;
    e->x87_top = thread->x87_top;
    e->x87_control = thread->x87_control;
    e->x87_status = thread->x87_status;
    memcpy(e->x86_debug, thread->x86_debug, sizeof(e->x86_debug));
    e->x86_mxcsr = thread->x86_mxcsr;
    memcpy(process->tls_values, thread->tls_values, sizeof(thread->tls_values));
    process->last_error = thread->last_error;
    (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, thread->last_error);
    (void)win_store(process, win_current_teb(process), width, thread->seh_head);
    (void)win_store(process, win_current_teb(process) + width, width, thread->stack_base);
    (void)win_store(process, win_current_teb(process) + width * 2u, width, thread->stack_limit);
    (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x58u : 0x2cu), width, thread->tls_array);
    (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x40u : 0x20u), width, process->process_id);
    (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x48u : 0x24u), width, thread->id);
    memcpy(process->seh_frames, thread->seh_frames, sizeof(thread->seh_frames));
    process->seh_depth = thread->seh_depth;
    memcpy(process->qsort_frames, thread->qsort_frames, sizeof(thread->qsort_frames));
    process->qsort_depth = thread->qsort_depth;
    memcpy(process->initterm_frames, thread->initterm_frames, sizeof(thread->initterm_frames));
    process->initterm_depth = thread->initterm_depth;
}

static void win_thread_release_guest(xxemul_windows *process, win_thread_context *thread)
{
    win_allocation *allocation;
    win_actctx_abandon_thread(process, thread->id);
    allocation = win_find_allocation(process, thread->stack_allocation);
    if (allocation) allocation->active = 0u;
    win_tls_thread_release(process, thread);
    thread->stack_allocation = 0u;
}

static xxemul_status win_thread_create(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    size_t slot, handle_slot;
    uint64_t ignored, stack_size, stack, sp;
    uint8_t width = win_word_size(process->emulator);
    win_thread_context *thread;
    win_handle *handle;
    *result = 0u;
    if (process->dll_exiting || process->fls_process_exiting) {
        process->last_error = 120u;
        return XXEMUL_STATUS_OK;
    }
    if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        size_t index;
        if (process->main_tls.callbacks) {
            process->last_error = 120u;
            return XXEMUL_STATUS_OK;
        }
        for (index = 0; index < process->module_count; ++index) {
            const win_module *module = &process->modules[index];
            if (module->real && module->live && !module->thread_callbacks_disabled && (module->entry_rva || module->tls.callbacks)) {
                process->last_error = 120u;
                return XXEMUL_STATUS_OK;
            }
        }
    }
    if ((arg[4] & ~UINT64_C(0x10004)) || !arg[2] || !win_load(process, arg[2], 1u, &ignored) || (arg[5] && !win_memory_span(process, arg[5], 4u))) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    for (slot = 1u; slot < WIN_MAX_THREADS && process->threads[slot].active; ++slot) {
    }
    for (handle_slot = 0u; handle_slot < WIN_MAX_HANDLES && process->handles[handle_slot].in_use; ++handle_slot) {
    }
    if (slot == WIN_MAX_THREADS || handle_slot == WIN_MAX_HANDLES || process->next_thread_id == UINT32_MAX ||
        (process->process_tree && process->process_tree->next_id == UINT32_MAX)) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    stack_size = arg[1] ? arg[1] : 0x100000u;
    if (stack_size < 0x10000u) stack_size = 0x10000u;
    if (stack_size > WIN_MAX_IO) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    stack = win_heap_alloc(process, stack_size);
    if (!stack) {
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    thread = &process->threads[slot];
    memset(thread, 0, sizeof(*thread));
    thread->teb_base = process->runtime_base + WIN_THREAD_TEB_OFFSET + slot * WIN_THREAD_TEB_STRIDE;
    {
        uint8_t zeros[WIN_THREAD_TEB_STRIDE] = {0};
        if (!win_write(process, thread->teb_base, zeros, sizeof(zeros))) {
            process->last_error = 8u;
            return XXEMUL_STATUS_OK;
        }
    }
    thread->stack_allocation = stack;
    if (!win_tls_thread_create(process, thread)) {
        win_thread_release_guest(process, thread);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    thread->stack_base = stack + stack_size;
    thread->stack_limit = stack;
    thread->seh_head = width == 4u ? UINT32_MAX : UINT64_MAX;
    if (!win_bootstrap_seh(process, thread)) {
        win_thread_release_guest(process, thread);
        process->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    thread->x87_control = 0x37fu;
    thread->x87_tags = UINT16_C(0xffff);
    thread->x86_mxcsr = 0x1f80u;
    thread->cpu.flags = 0x202u;
    memcpy(thread->cpu.segment, process->emulator->x86.segment, sizeof(thread->cpu.segment));
    sp = (thread->stack_base & ~UINT64_C(15)) - (width == 8u ? 40u : 8u);
    if (width == 4u) sp -= 0x40u; /* keep the OS registration above user pushes */
    thread->cpu.gpr[XXEMUL_X86_RSP] = sp;
    thread->start_address = arg[2];
    thread->cpu.ip = process->runtime_base + WIN_THREAD_START_OFFSET;
    thread->cpu_mode = process->emulator->mode;
    if (width == 8u) thread->cpu.gpr[XXEMUL_X86_RCX] = arg[3];
    if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        thread->arm_cpu.sp = thread->stack_base & ~(uint64_t)(width == 8u ? 15u : 7u);
        thread->arm_cpu.pc = process->runtime_base + WIN_THREAD_START_OFFSET;
        thread->arm_cpu.gpr[0] = arg[3];
        thread->arm_cpu.gpr[width == 8u ? 30u : 14u] = process->runtime_base + WIN_THREAD_RETURN_OFFSET;
        thread->arm_cpu.pstate = width == 8u ? 0u : 0x10u | (arg[2] & 1u ? 0x20u : 0u);
        thread->cpu_mode = width == 8u ? XXEMUL_MODE_ARM_A64 : arg[2] & 1u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        if (width == 8u) thread->arm_cpu.gpr[18] = thread->teb_base;
        thread->arm_thread_pointer = width == 8u ? 0u : thread->teb_base;
        thread->arm_thread_pointer_valid = 1u;
    }
    if (process->emulator->arch == XXEMUL_ARCH_X86 &&
        (!win_store(process, sp, width, process->thread_return ? process->thread_return : process->runtime_base + WIN_THREAD_RETURN_OFFSET) ||
         (width == 4u && !win_store(process, sp + 4u, width, arg[3])))) {
        win_thread_release_guest(process, thread);
        process->last_error = 998u;
        return XXEMUL_STATUS_OK;
    }
    thread->active = 1u;
    thread->handle_bound = 1u;
    thread->handle_slot = (uint16_t)handle_slot;
    (void)win_store(process, process->runtime_base + 0x19000u + slot * 8u, 4u, 0u);
    thread->suspended = (arg[4] & 4u) ? 1u : 0u;
    thread->id = process->process_tree ? ++process->process_tree->next_id : ++process->next_thread_id;
    handle = &process->handles[handle_slot];
    memset(handle, 0, sizeof(*handle));
    handle->kind = WIN_HANDLE_THREAD;
    handle->in_use = 1u;
    handle->references = 2u; /* public reference plus scheduler lifetime */
    handle->root_slot = (uint16_t)handle_slot;
    handle->thread_slot = (uint16_t)slot;
    handle->thread_start = arg[2];
    handle->thread_parameter = arg[3];
    handle->object_id = thread->id;
    if (!win_store(process, thread->teb_base, width, thread->seh_head) || !win_store(process, thread->teb_base + width, width, thread->stack_base) ||
        !win_store(process, thread->teb_base + width * 2u, width, thread->stack_limit) ||
        !win_store(process, thread->teb_base + (width == 8u ? 0x30u : 0x18u), width, thread->teb_base) ||
        !win_store(process, thread->teb_base + (width == 8u ? 0x60u : 0x30u), width, process->runtime_base + 0x2000u) ||
        !win_store(process, thread->teb_base + (width == 8u ? 0x58u : 0x2cu), width, thread->tls_array) ||
        !win_store(process, thread->teb_base + (width == 8u ? 0x40u : 0x20u), width, process->process_id) ||
        !win_store(process, thread->teb_base + (width == 8u ? 0x48u : 0x24u), width, thread->id)) {
        thread->active = 0u;
        handle->in_use = 0u;
        win_thread_release_guest(process, thread);
        process->last_error = 8u;
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (win_thread_initialize_structures(process, thread) != XXEMUL_STATUS_OK) {
        thread->active = 0u;
        handle->in_use = 0u;
        win_thread_release_guest(process, thread);
        process->last_error = 8u;
        *result = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (arg[5]) (void)win_store(process, arg[5], 4u, thread->id);
    *result = 0x100u + handle_slot;
    return XXEMUL_STATUS_OK;
}

static int win_thread_wait_ready(xxemul_windows *process, size_t slot, uint64_t *value)
{
    const win_thread_context *thread = &process->threads[slot];
    win_handle *entries[WIN_MAX_WAIT_HANDLES];
    for (size_t i = 0u; i < thread->wait_count; ++i) {
        entries[i] = win_handle_at(process, thread->wait_handles[i]);
        if (!entries[i] || entries[i]->kind == WIN_HANDLE_FILE) {
            *value = UINT32_MAX;
            return 1;
        }
    }
    return win_wait_objects_ready(process, entries, thread->wait_count, thread->wait_all, thread->wait_messages, slot,
                                  thread->wait_message_mask, value);
}

static int win_thread_needs_message_input(xxemul_windows *process)
{
    if (!process->device_enabled || process->emulator->arch != XXEMUL_ARCH_X86) return 0;
    const uint64_t window_wait_ip = process->runtime_base + WIN_WINDOW_WAIT_OFFSET;
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) {
        const win_thread_context *thread = &process->threads[i];
        if (!thread->active || thread->suspended || thread->blocked != 2u) continue;
        if (thread->wait_messages && thread->wait_message_mask) return 1;
        /* GetMessage and WaitMessage use a private event, so their callers
         * can stay blocked after the last runnable worker exits. */
        const win_window_wait *wait = &process->window_waits[i];
        if (thread->cpu.ip == window_wait_ip && wait->active && !process->message_boxes[i].handle &&
            win_device_target(process)) return 1;
    }
    return 0;
}

static int win_thread_dispatch_sent_message(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    for (size_t i = 0u; i < WIN_WINDOW_FRAMES; ++i) {
        win_window_frame *frame = &process->window_frames[i];
        if (!frame->active || !frame->waiting_receiver) continue;
        unsigned sender = win_window_thread_slot(process, frame->sender_id);
        if (sender == WIN_MAX_THREADS) {
            memset(frame, 0, sizeof(*frame));
            continue;
        }
        unsigned receiver = win_window_thread_slot(process, frame->owner_id);
        win_gui_object *window = win_window_frame_object(process, frame);
        if (!window || window->destroying || !window->procedure ||
            !win_window_can_receive_send(process, receiver, frame->handle)) {
            win_window_complete_send(process, frame->sender_id, 0u, 1400u);
            memset(frame, 0, sizeof(*frame));
            continue;
        }
        win_thread_context *thread = &process->threads[receiver];
        uint64_t ip = thread->cpu.ip;
        if (ip != process->runtime_base + WIN_DIALOG_WAIT_OFFSET &&
            ip != process->runtime_base + WIN_WINDOW_WAIT_OFFSET) continue;

        process->thread_current = receiver;
        win_thread_restore(process, thread);
        thread->blocked = 0u;
        frame->waiting_receiver = 0u;
        frame->procedure = window->procedure;
        frame->caller = process->emulator->x86;
        *status = win_window_invoke(process, frame, info);
        return 1;
    }
    return 0;
}

static xxemul_status win_thread_yield(xxemul_windows *process, xxemul_step_info *info)
{
    if (win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    size_t i, turn;
    win_thread_context *current = &process->threads[process->thread_current];
    /* Exception records and CONTEXT blocks are on this thread's guest stack;
     * win_thread_save/restore carries the asynchronous dispatch state. */
    if (current->active && !process->child_waiting) win_thread_save(process, current);
    process->child_waiting = 0u;
    {
        xxemul_status child_status = win_children_pump(process, 0x1000u);
        if (child_status != XXEMUL_STATUS_OK) return child_status;
    }
    ++process->scheduler_tick;
    process->virtual_tick = (uint32_t)process->scheduler_tick;
    process->tick_clock += 1000u; /* one logical millisecond per scheduling quantum */
    {
        xxemul_status send_status;
#if defined(_WIN32)
        if (win_apartment_dispatch(process, info, &send_status)) return send_status;
#endif
        if (win_thread_dispatch_sent_message(process, info, &send_status)) return send_status;
    }
    for (;;) {
        uint64_t earliest = UINT64_MAX;
        int active = 0;
        for (i = 0u; i < WIN_MAX_THREADS; ++i) {
            win_thread_context *thread = &process->threads[i];
            uint64_t value = 0u;
            if (!thread->active) continue;
            active = 1;
            if (thread->blocked == 3u) {
                win_critical_section *entry = win_critical_at(process, thread->wait_handles[0]);
                if (!entry) return XXEMUL_STATUS_INVALID_ARGUMENT;
                if (!entry->recursion) {
                    entry->owner_id = thread->id;
                    entry->recursion = 1u;
                    if (win_critical_write(process, entry) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
                    thread->blocked = 0u;
                }
            }
            if (thread->blocked == 2u && win_thread_wait_ready(process, i, &value)) {
                if (value == UINT32_MAX && thread->native_wait) value = UINT32_C(0xc0000008);
                thread->cpu.gpr[XXEMUL_X86_RAX] = value;
                thread->arm_cpu.gpr[0] = value;
                thread->blocked = 0u;
                if (value == UINT32_MAX) thread->last_error = 6u;
            } else if (thread->blocked && thread->deadline <= process->scheduler_tick) {
                if (thread->blocked == 2u) {
                    thread->cpu.gpr[XXEMUL_X86_RAX] = 0x102u;
                    thread->arm_cpu.gpr[0] = 0x102u;
                }
                thread->blocked = 0u;
            }
            if (thread->blocked && !thread->suspended && thread->deadline < earliest) earliest = thread->deadline;
        }
        if (!active) {
            win_runtime_abandon_process(process);
            process->process_terminated = 1u;
            process->emulator->halted = 1;
            process->emulator->exit_code = (uint8_t)process->exit_code;
            return XXEMUL_STATUS_HALTED;
        }
        for (turn = 1u; turn <= WIN_MAX_THREADS; ++turn) {
            size_t next = (process->thread_current + turn) % WIN_MAX_THREADS;
            win_thread_context *thread = &process->threads[next];
            if (thread->active && !thread->blocked && !thread->suspended) {
                process->thread_current = (unsigned)next;
                win_thread_restore(process, thread);
                if (info) info->next_address = win_seh_ip(process);
                return XXEMUL_STATUS_OK;
            }
        }
        {
            int runnable_child = win_children_runnable(process);
            int input_needed = earliest == UINT64_MAX &&
                               (win_children_need_input(process) || win_thread_needs_message_input(process));
            if (runnable_child || input_needed) {
                /* Recheck the saved wait after a child quantum or host input. */
                process->child_waiting = 1u;
                process->emulator->x86.ip = process->runtime_base + WIN_CHILD_WAIT_OFFSET;
                if (info) info->next_address = process->emulator->x86.ip;
                return runnable_child ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INPUT_REQUIRED;
            }
        }
        if (earliest == UINT64_MAX) {
            win_message_box *box = win_message_box_current(process);
            unsigned slot;
            if (box) slot = (unsigned)(box - process->message_boxes);
            else {
                win_dialog_frame *dialog = win_dialog_visible_waiter(process);
                if (!dialog) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                for (slot = 0; slot < WIN_MAX_THREADS && process->threads[slot].id != dialog->owner_id; ++slot) {}
                if (slot == WIN_MAX_THREADS) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (!process->threads[slot].active || process->threads[slot].suspended) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            process->thread_current = slot;
            win_thread_restore(process, &process->threads[process->thread_current]);
            if (info) info->next_address = win_seh_ip(process);
            return XXEMUL_STATUS_INPUT_REQUIRED;
        }
        if (earliest > process->scheduler_tick)
            process->tick_clock += (earliest - process->scheduler_tick) * 1000u; /* waited time passes on the passive clock too */
        process->scheduler_tick = earliest;
        process->virtual_tick = (uint32_t)earliest;
    }
}

static void win_thread_end(xxemul_windows *process, size_t slot, uint32_t code)
{
    win_thread_context *thread = &process->threads[slot];
    if (!thread->active) return;
    win_apartment_abandon_thread(process, thread->id);
#if defined(_WIN32)
    win_typelib_abandon_thread(process, (unsigned)slot, thread->id);
#endif
    win_fls_abandon_thread(process, slot);
    win_cbt_abandon_thread(process, thread->id);
    for (size_t i = 0; i < WIN_MAX_HANDLES; ++i) {
        win_handle *entry = &process->handles[i];
        if (entry->in_use && entry->kind == WIN_HANDLE_MUTEX && entry->mutex_recursion && entry->mutex_owner == thread->id) {
            entry->mutex_owner = 0u;
            entry->mutex_recursion = 0u;
            entry->mutex_abandoned = 1u;
        }
    }
    {
        size_t n;
        win_window_wait *w = &process->window_waits[slot];
        win_message_box_discard(process, &process->message_boxes[slot]);
        if (w->event) (void)win_close_handle(process, w->event);
        memset(w, 0, sizeof(*w));
        for (n = 0; n < WIN_WINDOW_FRAMES; n++)
            if (process->window_frames[n].active && process->window_frames[n].owner_id == thread->id) {
                win_allocation *a = win_find_allocation(process, process->window_frames[n].data);
                if (a) a->active = 0;
                memset(&process->window_frames[n], 0, sizeof(process->window_frames[n]));
            }
        for (n = 0; n < WIN_GUI_OBJECTS; n++)
            if (process->gui_objects[n].active && process->gui_objects[n].kind == WIN_GUI_WINDOW && process->gui_objects[n].owner_id == thread->id)
                win_window_release(process, UINT64_C(0x10000) + n);
        for (n = 0; n < WIN_GUI_OBJECTS; n++)
            if (process->gui_objects[n].active && process->gui_objects[n].kind == WIN_GUI_DIALOG && process->gui_objects[n].owner_id == thread->id)
                win_gui_discard(process, UINT64_C(0x10000) + n);
        for (n = 0; n < WIN_GUI_OBJECTS; n++)
            if (process->gui_objects[n].active && process->gui_objects[n].kind == WIN_GUI_CONTROL && process->gui_objects[n].owner_id == thread->id)
                win_window_release(process, UINT64_C(0x10000) + n);
        for (n = 0; n < WIN_GUI_OBJECTS; n++) {
            win_gui_object *dc = &process->gui_objects[n];
            if (dc->active && dc->kind == WIN_GUI_DC && !dc->persistent_dc && dc->owner_id == thread->id)
                win_gui_release_dc(process, dc);
            if (dc->active && dc->kind == WIN_GUI_DEFERRED_POSITION && dc->owner_id == thread->id)
                win_window_release_deferred(dc);
        }
    }
    {
        size_t index;
        for (index = 0u; index < WIN_GUI_DIALOGS; ++index) {
            win_dialog_frame *dialog = &process->dialogs[index];
            if (!dialog->active || dialog->owner_id != thread->id) continue;
            (void)win_close_handle(process, dialog->event);
            win_gui_discard_owned(process, dialog->handle, dialog->root_generation);
            {
                win_allocation *a = win_find_allocation(process, dialog->data);
                if (a) a->active = 0;
                a = win_find_allocation(process, dialog->filter_data);
                if (a) a->active = 0;
            }
            free(dialog->plan);
            memset(dialog, 0, sizeof(*dialog));
        }
    }
    if (thread->handle_bound) {
        win_handle *handle = &process->handles[thread->handle_slot];
        handle->thread_exit = code;
        handle->thread_finished = 1u;
        if (thread->crt_autoclose_handle && !handle->closed) (void)win_close_handle(process, 0x100u + thread->handle_slot);
        if (--handle->references == 0u) memset(handle, 0, sizeof(*handle));
    }
    win_thread_release_guest(process, thread);
    win_error_info_abandon(process, thread);
    thread->com_references = 0u;
    thread->com_apartment = 0u;
    thread->active = 0u;
    win_com_reset_if_idle(process);
    thread->exit_code = code;
    process->exit_code = code;
}

static xxemul_status win_thread_finish_raw(xxemul_windows *process, uint32_t code, xxemul_step_info *info)
{
    if (!process->threads[process->thread_current].active) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_fls_current(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_thread_end(process, process->thread_current, code);
    return win_thread_yield(process, info);
}

static xxemul_status win_thread_finish(xxemul_windows *process, uint32_t code, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    if (!thread->active || win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_fls_current(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) return win_thread_finish_raw(process, code, info);
    if (!thread->fls_cleanup_done && win_fls_has_values(process)) return win_fls_start_exit(process, WIN_FLS_THREAD_EXIT, code, info);
    thread->fls_cleanup_done = 1u;
    if (win_dll_last_thread(process)) {
        if (win_dll_exit_needed(process)) return win_dll_exit(process, code, info);
        return win_thread_finish_raw(process, code, info);
    }
    thread->detaching = 1u;
    return win_dll_thread_begin(process, 3u, code, info);
}

static uint64_t win_run_equal_bytes(xxemul_windows *process, uint64_t budget, int bound_displacement)
{
    const uint64_t iteration_steps = 9u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t left = (uint32_t)state->gpr[XXEMUL_X86_RAX] + UINT64_C(1);
    uint64_t right = (uint32_t)state->gpr[XXEMUL_X86_RDX] + UINT64_C(1);
    uint64_t context, bound, end;
    size_t count;
    const uint8_t *a, *b;

    if (budget < iteration_steps || left > UINT32_MAX || right > UINT32_MAX || frame > UINT32_MAX - 11u ||
        !xxemul_windows_memory_access(process, frame + 8u, 4u, 0u, 0) ||
        !win_load(process, frame + 8u, 4u, &context)) return 0u;
    bound = (uint32_t)(context + bound_displacement);
    if (!xxemul_windows_memory_access(process, bound, 4u, 0u, 0) || !win_load(process, bound, 4u, &end) || right >= end) return 0u;

    /* Limit speculative reads to the current backed page of each operand. */
    count = 4096u - (size_t)(left & 4095u);
    if (count > 4096u - (right & 4095u)) count = (size_t)(4096u - (right & 4095u));
    if (count > end - right) count = (size_t)(end - right);
    if (count > budget / iteration_steps) count = (size_t)(budget / iteration_steps);
    if (!win_memory_span(process, left, count) || !win_memory_span(process, right, count) ||
        !xxemul_windows_memory_access(process, left, count, 0u, 0) ||
        !xxemul_windows_memory_access(process, right, count, 0u, 0)) return 0u;

    a = emulator->region_data + (left - emulator->region_address);
    b = emulator->region_data + (right - emulator->region_address);
    if (memcmp(a, b, count)) {
        size_t equal = 0u;
        while (equal < count && a[equal] == b[equal]) ++equal;
        count = equal;
        if (!count) return 0u;
    }

    state->gpr[XXEMUL_X86_RAX] = (uint32_t)(left + count - 1u);
    state->gpr[XXEMUL_X86_RDX] = (uint32_t)(right + count - 1u);
    state->gpr[XXEMUL_X86_RCX] = (uint32_t)(state->gpr[XXEMUL_X86_RCX] + count);
    state->gpr[XXEMUL_X86_RBX] = (context & ~UINT64_C(0xff)) | a[count - 1u];
    /* Equal CMP sets ZF and PF, clears CF/AF/SF/OF and leaves other flags alone. */
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | UINT64_C(0x46);
    return count * iteration_steps;
}

static uint64_t win_byte_parity_flag(uint8_t value)
{
    unsigned parity = 0u;
    for (; value; value >>= 1u) parity ^= value & 1u;
    return parity ? 0u : 4u;
}

static uint64_t win_run_zero_bytes(xxemul_windows *process, uint64_t budget)
{
    const uint64_t iteration_steps = 8u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t input = (uint32_t)state->gpr[XXEMUL_X86_RAX];
    uint32_t remaining = (uint32_t)state->gpr[XXEMUL_X86_RDX];
    uint64_t frame = (uint32_t)state->gpr[XXEMUL_X86_RBP], total;
    size_t count, limit = 4096u - (size_t)(input & 4095u);
    const uint8_t *bytes;

    if (budget < iteration_steps || remaining <= 1u || frame < 4u) return 0u;
    if (limit >= remaining) limit = remaining - 1u; /* The last iteration exits. */
    if (limit > budget / iteration_steps) limit = (size_t)(budget / iteration_steps);
    if (limit > UINT32_MAX - input) limit = (size_t)(UINT32_MAX - input);
    if (!limit || !win_memory_span(process, input, limit) || !xxemul_windows_memory_access(process, input, limit, 0u, 0) ||
        !xxemul_windows_memory_access(process, frame - 4u, 4u, 0u, 0) ||
        !xxemul_windows_memory_access(process, frame - 4u, 4u, 1u, 0) ||
        (frame - 4u < input + limit && frame > input) ||
        (frame - 4u < state->ip + 0x42u && frame > state->ip) ||
        !win_load(process, frame - 4u, 4u, &total)) return 0u;

    bytes = emulator->region_data + (input - emulator->region_address);
    for (count = 0u; count < limit && !bytes[count]; ++count) {}
    if (!count) return 0u;
    if (!win_store(process, frame - 4u, 4u, (uint32_t)(total + 7u * count))) return 0u;

    remaining -= (uint32_t)count;
    state->gpr[XXEMUL_X86_RAX] = input + count;
    state->gpr[XXEMUL_X86_RDX] = remaining;
    /* The back edge tests the new, nonzero EDX. */
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | win_byte_parity_flag((uint8_t)remaining) | (remaining >> 31u ? 0x80u : 0u);
    return count * iteration_steps;
}

static int win_byte_spans_overlap(uint64_t a, size_t a_size, uint64_t b, size_t b_size)
{
    return a < b + b_size && b < a + a_size;
}

static uint64_t win_byte_inc_flags(uint64_t flags, uint32_t position)
{
    /* INC updates the arithmetic flags except CF. */
    return (flags & ~UINT64_C(0x8d4)) | 2u | win_byte_parity_flag((uint8_t)position) |
           (position & 15u ? 0u : 0x10u) | (!position ? 0x40u : 0u) |
           (position & UINT32_C(0x80000000) ? 0x80u : 0u) | (position == UINT32_C(0x80000000) ? 0x800u : 0u);
}

static uint64_t win_run_match_copy(xxemul_windows *process, uint64_t budget, uint64_t helper, uint64_t caller, size_t caller_span)
{
    const uint64_t iteration_steps = 7u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t destination = (uint32_t)state->gpr[XXEMUL_X86_RDI];
    uint32_t distance = 0u - (uint32_t)state->gpr[XXEMUL_X86_RDX];
    uint32_t remaining = (uint32_t)state->gpr[XXEMUL_X86_RCX];
    uint64_t frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t stack = (uint32_t)state->gpr[XXEMUL_X86_RSP];
    uint64_t source, position;
    size_t count, copied;
    uint8_t *memory = emulator->region_data, *output, last;

    if (budget < iteration_steps || !remaining || !distance || distance > destination ||
        frame < 8u || stack < 4u || (state->flags & 0x400u)) return 0u;
    source = destination - distance;
    count = 4096u - (size_t)(destination & 4095u);
    if (count > 4096u - (source & 4095u)) count = (size_t)(4096u - (source & 4095u));
    if (count > remaining) count = remaining;
    if (count > budget / iteration_steps) count = (size_t)(budget / iteration_steps);
    if (count > UINT32_MAX - destination) count = (size_t)(UINT32_MAX - destination);
    if (!count || !win_memory_span(process, source, count) || !win_memory_span(process, destination, count) ||
        !win_memory_span(process, frame - 8u, 8u) || !win_memory_span(process, stack - 4u, 4u) ||
        !xxemul_windows_memory_access(process, source, count, 0u, 0) ||
        !xxemul_windows_memory_access(process, destination, count, 1u, 0) ||
        !xxemul_windows_memory_access(process, frame - 4u, 4u, 0u, 0) ||
        !xxemul_windows_memory_access(process, frame - 8u, 8u, 1u, 0) ||
        !xxemul_windows_memory_access(process, stack - 4u, 4u, 1u, 0) ||
        !xxemul_windows_memory_access(process, stack - 4u, 4u, 0u, 0)) return 0u;

    /* Each call writes its return address and two locals. Reject aliasing
     * with the copied bytes, instructions, or another write. */
    if (win_byte_spans_overlap(frame - 8u, 8u, stack - 4u, 4u) ||
        win_byte_spans_overlap(frame - 8u, 8u, source, count) || win_byte_spans_overlap(frame - 8u, 8u, destination, count) ||
        win_byte_spans_overlap(stack - 4u, 4u, source, count) || win_byte_spans_overlap(stack - 4u, 4u, destination, count) ||
        win_byte_spans_overlap(frame - 8u, 8u, state->ip, 10u) || win_byte_spans_overlap(frame - 8u, 8u, helper, 8u) ||
        win_byte_spans_overlap(stack - 4u, 4u, state->ip, 10u) || win_byte_spans_overlap(stack - 4u, 4u, helper, 8u) ||
        win_byte_spans_overlap(destination, count, state->ip, 10u) || win_byte_spans_overlap(destination, count, helper, 8u) ||
        !win_load(process, frame - 4u, 4u, &position)) return 0u;
    if (caller_span && (win_byte_spans_overlap(frame - 8u, 8u, caller, caller_span) ||
                        win_byte_spans_overlap(stack - 4u, 4u, caller, caller_span) ||
                        win_byte_spans_overlap(destination, count, caller, caller_span))) return 0u;

    /* Seed the back-reference with bytes preceding EDI. If it overlaps,
     * repeat that prefix using bytes already produced, exactly as MOV/STOSB does. */
    output = memory + (destination - emulator->region_address);
    copied = count < distance ? count : distance;
    memcpy(output, memory + (source - emulator->region_address), copied);
    while (copied < count) {
        size_t chunk = count - copied < copied ? count - copied : copied;
        memcpy(output + copied, output, chunk);
        copied += chunk;
    }
    last = output[count - 1u];
    position = (uint32_t)(position + count);
    memory[frame - 8u - emulator->region_address] = last;
    win_put32(memory + (frame - 4u - emulator->region_address), (uint32_t)position);
    win_put32(memory + (stack - 4u - emulator->region_address), (uint32_t)(state->ip + 8u));
    state->gpr[XXEMUL_X86_RAX] = ((uint32_t)state->gpr[XXEMUL_X86_RAX] & ~0xffu) | last;
    state->gpr[XXEMUL_X86_RDI] = (state->gpr[XXEMUL_X86_RDI] & ~UINT64_C(0xffffffff)) | (uint32_t)(destination + count);
    state->gpr[XXEMUL_X86_RCX] = (state->gpr[XXEMUL_X86_RCX] & ~UINT64_C(0xffffffff)) | (remaining - (uint32_t)count);
    state->gpr[XXEMUL_X86_RSP] = stack;
    state->flags = win_byte_inc_flags(state->flags, (uint32_t)position);
    if (count == remaining) state->ip = (uint32_t)(state->ip + 10u);
    return count * iteration_steps;
}

static const uint8_t win_match_feeder[] = {0x81,0xc2,2,0,0,0,0x8b,0xca,0xe9};
static const uint8_t win_match_setup[] = {0x8b,0x55,0xe8,0xf7,0xda};

static uint64_t win_run_match_region(xxemul_windows *process, uint64_t budget, int feeder)
{
    static const uint8_t match_head[] = {0x8a,0x04,0x17,0xe8};
    static const uint8_t match_helper[] = {0x88,0x45,0xf8,0xaa,0xff,0x45,0xfc,0xc3};
    static const uint8_t epilogue[] = {0x58,0x58,0xe9};
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, setup = ip, helper, next_ip, steps = 0u, distance, value;
    uint64_t frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t stack = (uint32_t)state->gpr[XXEMUL_X86_RSP];
    uint32_t previous, result;
    const uint8_t *code = emulator->region_data + (ip - emulator->region_address), *body;

    if (feeder) setup = (uint32_t)(ip + 13u + win_le32(code + 9u));
    if (process->image_size < 22u || setup > UINT32_MAX - 21u || setup < process->image_base ||
        setup - process->image_base > process->image_size - 22u || !win_memory_span(process, setup, 22u)) return 0u;
    body = emulator->region_data + (setup - emulator->region_address);
    if (memcmp(body, win_match_setup, sizeof(win_match_setup)) || memcmp(body + 5u, match_head, sizeof(match_head)) ||
        body[13] != 0xe2u || body[14] != 0xf6u || memcmp(body + 15u, epilogue, sizeof(epilogue))) return 0u;
    helper = (uint32_t)(setup + 13u + win_le32(body + 9u));
    next_ip = (uint32_t)(setup + 22u + win_le32(body + 18u));
    if (!helper || helper < process->image_base || helper - process->image_base > process->image_size - sizeof(match_helper) ||
        !win_memory_span(process, helper, sizeof(match_helper)) ||
        memcmp(emulator->region_data + (helper - emulator->region_address), match_helper, sizeof(match_helper)) ||
        win_byte_spans_overlap(helper, sizeof(match_helper), setup, 22u) ||
        (feeder && (win_byte_spans_overlap(ip, 13u, setup, 22u) || win_byte_spans_overlap(ip, 13u, helper, sizeof(match_helper)))) ||
        (process->process_return >= setup && process->process_return - setup < 22u) ||
        (process->thread_return >= setup && process->thread_return - setup < 22u) ||
        (process->process_return >= helper && process->process_return - helper < sizeof(match_helper)) ||
        (process->thread_return >= helper && process->thread_return - helper < sizeof(match_helper))) return 0u;

    if (feeder) {
        if (budget < 3u) return 0u;
        /* ADD EDX,2; MOV ECX,EDX; JMP setup. */
        previous = (uint32_t)state->gpr[XXEMUL_X86_RDX];
        result = previous + 2u;
        state->gpr[XXEMUL_X86_RDX] = result;
        state->gpr[XXEMUL_X86_RCX] = result;
        state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | win_byte_parity_flag((uint8_t)result) |
                       (result < previous ? 1u : 0u) | ((previous ^ 2u ^ result) & 0x10u) |
                       (!result ? 0x40u : 0u) | (result >> 31u ? 0x80u : 0u) |
                       ((~(previous ^ 2u) & (previous ^ result)) >> 31u ? 0x800u : 0u);
        state->ip = setup;
        steps = 3u;
    }

    if (budget - steps < 2u || frame < 24u || !win_memory_span(process, frame - 24u, 4u) ||
        !xxemul_windows_memory_access(process, setup, sizeof(win_match_setup), 8u, 0) ||
        !xxemul_windows_memory_access(process, frame - 24u, 4u, 0u, 0) || !win_load(process, frame - 24u, 4u, &distance)) return steps;
    /* MOV EDX,[EBP-0x18]; NEG EDX. */
    result = 0u - (uint32_t)distance;
    state->gpr[XXEMUL_X86_RDX] = result;
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | win_byte_parity_flag((uint8_t)result) |
                   (distance ? 1u : 0u) | (((uint32_t)distance ^ result) & 0x10u) |
                   (!result ? 0x40u : 0u) | (result >> 31u ? 0x80u : 0u) |
                   (distance == UINT32_C(0x80000000) ? 0x800u : 0u);
    state->ip = setup + 5u;
    steps += 2u;

    if (!xxemul_windows_memory_access(process, setup + 5u, 10u, 8u, 0) ||
        !xxemul_windows_memory_access(process, helper, sizeof(match_helper), 8u, 0)) return steps;
    steps += win_run_match_copy(process, budget - steps, helper, setup, 22u);
    if (state->ip != setup + 15u || budget - steps < 3u || stack > UINT32_MAX - 8u ||
        !win_memory_span(process, stack, 8u) || !xxemul_windows_memory_access(process, stack, 8u, 0u, 0) ||
        !xxemul_windows_memory_access(process, setup + 15u, 7u, 8u, 0) ||
        !xxemul_windows_memory_access(process, next_ip, 1u, 8u, 0) ||
        !win_load(process, stack, 4u, &value) || !win_load(process, stack + 4u, 4u, &value)) return steps;

    /* Read both POP operands after the copy, which may have changed them. */
    state->gpr[XXEMUL_X86_RAX] = (uint32_t)value;
    state->gpr[XXEMUL_X86_RSP] = (uint32_t)(stack + 8u);
    state->ip = next_ip;
    return steps + 3u;
}

static uint64_t win_run_literal_output(xxemul_windows *process, uint64_t budget)
{
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t destination = (uint32_t)state->gpr[XXEMUL_X86_RDI];
    uint64_t frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t stack = (uint32_t)state->gpr[XXEMUL_X86_RSP];
    uint64_t position, next_ip;
    uint8_t *memory = emulator->region_data;
    uint8_t value = (uint8_t)state->gpr[XXEMUL_X86_RAX];

    if (budget < 4u || frame < 8u || stack > UINT32_MAX - 4u || (state->flags & 0x400u) ||
        !win_memory_span(process, destination, 1u) || !win_memory_span(process, frame - 8u, 8u) || !win_memory_span(process, stack, 4u) ||
        !xxemul_windows_memory_access(process, destination, 1u, 1u, 0) ||
        !xxemul_windows_memory_access(process, frame - 8u, 8u, 1u, 0) || !xxemul_windows_memory_access(process, frame - 4u, 4u, 0u, 0) ||
        !xxemul_windows_memory_access(process, stack, 4u, 0u, 0) ||
        win_byte_spans_overlap(frame - 8u, 8u, destination, 1u) || win_byte_spans_overlap(frame - 8u, 8u, stack, 4u) ||
        win_byte_spans_overlap(destination, 1u, stack, 4u) || win_byte_spans_overlap(destination, 1u, state->ip, 8u) ||
        win_byte_spans_overlap(frame - 8u, 8u, state->ip, 8u) ||
        !win_load(process, frame - 4u, 4u, &position) || !win_load(process, stack, 4u, &next_ip)) return 0u;

    position = (uint32_t)(position + 1u);
    memory[destination - emulator->region_address] = value;
    memory[frame - 8u - emulator->region_address] = value;
    win_put32(memory + (frame - 4u - emulator->region_address), (uint32_t)position);
    state->gpr[XXEMUL_X86_RDI] = (state->gpr[XXEMUL_X86_RDI] & ~UINT64_C(0xffffffff)) | (uint32_t)(destination + 1u);
    state->gpr[XXEMUL_X86_RSP] = (uint32_t)(stack + 4u);
    state->flags = win_byte_inc_flags(state->flags, (uint32_t)position);
    state->ip = next_ip;
    return 4u;
}

static uint64_t win_run_dword_shift(xxemul_windows *process, uint64_t budget)
{
    const uint64_t iteration_steps = 4u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint32_t end = (uint32_t)state->gpr[XXEMUL_X86_RDX];
    uint32_t remaining = (uint32_t)state->gpr[XXEMUL_X86_RCX];
    size_t count = 1024u, bytes;
    uint32_t start, last_left;
    uint8_t *source;

    if (budget < iteration_steps || !remaining || end < 4u || end > UINT32_MAX - 3u) return 0u;
    if (count > remaining) count = remaining;
    if (count > budget / iteration_steps) count = (size_t)(budget / iteration_steps);
    if (count > end / 4u) count = end / 4u;
    bytes = count * 4u;
    start = end - (uint32_t)bytes;
    if (!win_memory_span(process, start, bytes + 4u) ||
        !xxemul_windows_memory_access(process, start, bytes, 0u, 0) ||
        !xxemul_windows_memory_access(process, (uint64_t)start + 4u, bytes, 1u, 0) ||
        win_byte_spans_overlap((uint64_t)start + 4u, bytes, state->ip, 10u)) return 0u;

    /* Each iteration moves one dword upward, proceeding from high to low. */
    source = emulator->region_data + (start - emulator->region_address);
    state->gpr[XXEMUL_X86_RAX] = win_le32(source);
    memmove(source + 4u, source, bytes);
    state->gpr[XXEMUL_X86_RDX] = start;
    state->gpr[XXEMUL_X86_RCX] = (state->gpr[XXEMUL_X86_RCX] & ~UINT64_C(0xffffffff)) | (remaining - (uint32_t)count);
    last_left = start + 4u;
    /* The final SUB EDX,4 cannot borrow because the batch excludes wraparound. */
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | win_byte_parity_flag((uint8_t)start) |
                   ((last_left ^ 4u ^ start) & 0x10u) | (!start ? 0x40u : 0u) | (start >> 31u ? 0x80u : 0u) |
                   (((last_left ^ 4u) & (last_left ^ start)) >> 31u ? 0x800u : 0u);
    if (count == remaining) state->ip = (uint32_t)(state->ip + 10u);
    return count * iteration_steps;
}

static uint64_t win_run_range_bit(xxemul_windows *process, uint64_t budget, size_t span, uint64_t caller, size_t caller_span)
{
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t stack = (uint32_t)state->gpr[XXEMUL_X86_RSP];
    uint64_t table_pointer = (uint32_t)(state->gpr[XXEMUL_X86_RBX] + 12u);
    uint64_t cell, steps, saved_flags;
    uint64_t input = (uint32_t)state->gpr[XXEMUL_X86_RSI];
    uint32_t table, next_ip, range, code, probability, bound, delta, updated;
    uint32_t overflow;
    int subtract, normalize;
    uint8_t *memory = emulator->region_data, *locals, *model, *saved_stack;

    if (budget < 20u || frame < 16u || stack < 4u || stack > UINT32_MAX - 4u ||
        !xxemul_windows_memory_access(process, table_pointer, 4u, 0u, 0)) return 0u;
    table = win_le32(memory + (table_pointer - emulator->region_address));
    cell = (uint32_t)(table + (uint32_t)state->gpr[XXEMUL_X86_RAX] * 4u);
    /* A committed writable Windows page is also readable. The return
     * address may be on a different page and only needs read access. */
    if (!xxemul_windows_memory_access(process, frame - 16u, 8u, 1u, 0) ||
        !xxemul_windows_memory_access(process, cell, 4u, 1u, 0) ||
        (!xxemul_windows_memory_access(process, stack - 4u, 8u, 1u, 0) &&
         (!xxemul_windows_memory_access(process, stack - 4u, 4u, 1u, 0) ||
          !xxemul_windows_memory_access(process, stack, 4u, 0u, 0))) ||
        win_byte_spans_overlap(frame - 16u, 8u, cell, 4u) || win_byte_spans_overlap(frame - 16u, 8u, stack - 4u, 8u) ||
        win_byte_spans_overlap(cell, 4u, stack - 4u, 8u) || win_byte_spans_overlap(cell, 4u, state->ip, span) ||
        win_byte_spans_overlap(frame - 16u, 8u, state->ip, span) || win_byte_spans_overlap(stack - 4u, 4u, state->ip, span)) return 0u;
    if (caller_span && (win_byte_spans_overlap(frame - 16u, 8u, caller, caller_span) ||
                        win_byte_spans_overlap(cell, 4u, caller, caller_span) ||
                        win_byte_spans_overlap(stack - 4u, 4u, caller, caller_span))) return 0u;
    locals = memory + (frame - 16u - emulator->region_address);
    model = memory + (cell - emulator->region_address);
    saved_stack = memory + (stack - 4u - emulator->region_address);
    next_ip = win_le32(saved_stack + 4u);
    code = win_le32(locals);
    range = win_le32(locals + 4u);
    probability = win_le32(model);
    bound = (range >> 11u) * probability;
    subtract = bound <= code;
    if (subtract) {
        range -= bound;
        code -= bound;
        delta = probability >> 5u;
        updated = probability - delta;
        overflow = (probability ^ delta) & (probability ^ updated);
    } else {
        range = bound;
        delta = (2048u - probability) >> 5u;
        updated = probability + delta;
        overflow = ~(probability ^ delta) & (probability ^ updated);
    }
    normalize = range < UINT32_C(0x1000000);
    steps = 20u + (uint64_t)subtract + (normalize ? 4u : 0u);
    if (budget < steps) return 0u;
    if (normalize) {
        /* LODSB follows the probability/range writes and PUSHFD. */
        if ((state->flags & 0x400u) || !xxemul_windows_memory_access(process, input, 1u, 0u, 0) ||
            win_byte_spans_overlap(input, 1u, frame - 16u, 8u) || win_byte_spans_overlap(input, 1u, cell, 4u) ||
            win_byte_spans_overlap(input, 1u, stack - 4u, 4u)) return 0u;
        uint8_t byte = memory[input - emulator->region_address];
        code = (code << 8u) | byte;
        range <<= 8u;
        bound = (bound & ~0xffu) | byte;
        state->gpr[XXEMUL_X86_RSI] = (state->gpr[XXEMUL_X86_RSI] & ~UINT64_C(0xffffffff)) | (uint32_t)(input + 1u);
    }

    /* CLC/STC sets the decoded bit. PUSHFD saves the other arithmetic flags
     * from the probability update, and POPFD restores them after normalization. */
    saved_flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | (uint64_t)subtract | win_byte_parity_flag((uint8_t)updated) |
                  ((probability ^ delta ^ updated) & 0x10u) | (!updated ? 0x40u : 0u) |
                  (updated >> 31u ? 0x80u : 0u) | (overflow >> 31u ? 0x800u : 0u);
    win_put32(model, updated);
    win_put32(locals, code);
    win_put32(locals + 4u, range);
    win_put32(saved_stack, (uint32_t)saved_flags);
    state->gpr[XXEMUL_X86_RAX] = bound;
    state->gpr[XXEMUL_X86_RCX] = cell;
    state->gpr[XXEMUL_X86_RDX] = delta;
    state->gpr[XXEMUL_X86_RSP] = (uint32_t)(stack + 4u);
    state->flags = saved_flags & UINT64_C(0x3e7fd7); /* Win32 POPFD preserves IOPL/IF here and clears RF. */
    state->ip = next_ip;
    return steps;
}

static uint64_t win_run_length_class(xxemul_windows *process, uint64_t budget, uint64_t helper, size_t helper_span, size_t span)
{
    static const uint8_t return_offsets[] = {0x0bu, 0x36u};
    static const uint8_t choices[] = {0x0eu, 0x39u, 0x47u};
    static const uint8_t setup_steps[] = {7u, 8u, 5u};
    static const uint32_t offsets[] = {2u, 0x82u, 0x102u};
    const uint64_t selector_steps = 5u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, stack = (uint32_t)state->gpr[XXEMUL_X86_RSP], steps = 0u;
    uint8_t *slots;
    size_t kind = 0u;
    uint32_t left, right, result;

    if (budget < selector_steps + 20u || stack < 12u ||
        !xxemul_windows_memory_access(process, stack - 8u, 8u, 1u, 0) ||
        win_byte_spans_overlap(stack - 8u, 8u, ip, span) ||
        win_byte_spans_overlap(stack - 8u, 8u, helper, helper_span)) return 0u;
    slots = emulator->region_data + (stack - 8u - emulator->region_address);

    for (size_t selector = 0u; selector < 2u; ++selector) {
        uint64_t resume = state->ip, old_ax = state->gpr[XXEMUL_X86_RAX], old_sp = state->gpr[XXEMUL_X86_RSP];
        uint64_t decoded;
        uint8_t previous[8];

        if (budget - steps < selector_steps + 20u) return steps;
        memcpy(previous, slots, sizeof(previous));
        win_put32(slots + 4u, (uint32_t)old_ax);
        win_put32(slots, (uint32_t)(ip + return_offsets[selector]));
        state->gpr[XXEMUL_X86_RAX] = (uint32_t)(old_ax + selector);
        state->gpr[XXEMUL_X86_RSP] = stack - 8u;
        state->ip = helper;
        decoded = win_run_range_bit(process, budget - steps - selector_steps, helper_span, ip, span);
        if (!decoded) {
            memcpy(slots, previous, sizeof(previous));
            state->gpr[XXEMUL_X86_RAX] = old_ax;
            state->gpr[XXEMUL_X86_RSP] = old_sp;
            state->ip = resume;
            return steps;
        }
        state->gpr[XXEMUL_X86_RAX] = win_le32(slots + 4u);
        state->gpr[XXEMUL_X86_RSP] = stack;
        steps += decoded + selector_steps;
        if (selector == 1u) {
            kind = (state->flags & 1u) ? 2u : 1u;
            break;
        }
        if (!(state->flags & 1u)) break;
        state->ip = (uint32_t)(ip + 0x2bu);
    }

    /* Stop at the first unexecuted instruction if the setup cannot finish.
     * The short and middle forms load the position argument before CALL. */
    state->ip = (uint32_t)(ip + choices[kind]);
    if (budget - steps < setup_steps[kind]) return steps;
    left = (uint32_t)state->gpr[XXEMUL_X86_RAX];
    right = offsets[kind];
    if (kind != 2u) {
        if (stack > UINT32_MAX - 11u || !xxemul_windows_memory_access(process, stack + 8u, 4u, 0u, 0)) return steps;
        left += right;
        right = win_le32(emulator->region_data + (stack + 8u - emulator->region_address)) << 3u;
        state->gpr[XXEMUL_X86_RDX] = right;
    }
    result = left + right;
    state->gpr[XXEMUL_X86_RAX] = result;
    state->gpr[XXEMUL_X86_RCX] = (state->gpr[XXEMUL_X86_RCX] & ~UINT64_C(0xff)) | (kind == 2u ? 8u : 3u);
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | (uint64_t)(result < left) |
                   win_byte_parity_flag((uint8_t)result) | ((left ^ right ^ result) & 0x10u) |
                   (!result ? 0x40u : 0u) | (result >> 31u ? 0x80u : 0u) |
                   ((~(left ^ right) & (left ^ result)) >> 31u ? 0x800u : 0u);
    win_put32(slots + 4u, (uint32_t)kind * 8u);
    win_put32(slots, (uint32_t)(ip + 0x27u));
    state->gpr[XXEMUL_X86_RSP] = stack - 8u;
    state->ip = (uint32_t)(ip - 0x2cu);
    return steps + setup_steps[kind];
}

static uint64_t win_run_match_dispatch(xxemul_windows *process, uint64_t budget, uint64_t helper, size_t helper_span, size_t span)
{
    /* Each stage loads the context, adds the probability offset, calls the
     * range decoder, and consumes its carry with JNC or JC. */
    static const struct {
        uint8_t probability_offset, return_offset, fallthrough_offset, branch_offset;
    } stages[] = {
        {0xc0u, 13u, 19u, 0xadu},
        {0xccu, 32u, 34u, 0x5au},
        {0xf0u, 47u, 49u, 0x90u}
    };
    const uint64_t stage_steps = 4u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t stack = (uint32_t)state->gpr[XXEMUL_X86_RSP], steps = 0u;
    uint8_t *return_slot;

    if (budget < stage_steps + 20u || frame < 20u || stack < 8u ||
        !xxemul_windows_memory_access(process, stack - 4u, 4u, 1u, 0) ||
        win_byte_spans_overlap(stack - 4u, 4u, ip, span) ||
        win_byte_spans_overlap(stack - 4u, 4u, helper, helper_span)) return 0u;

    return_slot = emulator->region_data + (stack - 4u - emulator->region_address);
    for (size_t i = 0u; i < sizeof(stages) / sizeof(stages[0]) && budget - steps >= stage_steps + 20u; ++i) {
        uint64_t source = i == 2u ? stack : frame - 20u;
        uint64_t resume = state->ip, old_ax = state->gpr[XXEMUL_X86_RAX], old_sp = state->gpr[XXEMUL_X86_RSP];
        uint32_t previous_return, context;
        uint64_t decoded;
        int branch;

        if (source > UINT32_MAX - 3u || !xxemul_windows_memory_access(process, source, 4u, 0u, 0)) break;
        /* Read the argument before writing the CALL slot, just as MOV does. */
        context = win_le32(emulator->region_data + (source - emulator->region_address));
        previous_return = win_le32(return_slot);
        win_put32(return_slot, (uint32_t)(ip + stages[i].return_offset));
        state->gpr[XXEMUL_X86_RAX] = context + stages[i].probability_offset;
        state->gpr[XXEMUL_X86_RSP] = stack - 4u;
        state->ip = helper;
        decoded = win_run_range_bit(process, budget - steps - stage_steps, helper_span, ip, span);
        if (!decoded) {
            win_put32(return_slot, previous_return);
            state->gpr[XXEMUL_X86_RAX] = old_ax;
            state->gpr[XXEMUL_X86_RSP] = old_sp;
            state->ip = resume;
            break;
        }

        branch = ((state->flags & 1u) != 0u) == (i != 0u);
        state->ip = (uint32_t)(ip + (branch ? stages[i].branch_offset : stages[i].fallthrough_offset));
        steps += decoded + stage_steps;
        if (branch) break;
    }
    return steps;
}

static uint64_t win_run_symbol_dispatch(xxemul_windows *process, uint64_t budget, uint64_t helper, size_t helper_span, size_t span)
{
    const uint64_t dispatch_steps = 11u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, frame = (uint32_t)state->gpr[XXEMUL_X86_RBP];
    uint64_t old_sp = state->gpr[XXEMUL_X86_RSP], stack = (uint32_t)old_sp;
    uint64_t old_ax = state->gpr[XXEMUL_X86_RAX], decoded;
    uint32_t position, context;
    uint8_t *locals, *slots, previous[12];

    if (budget < dispatch_steps + 20u || frame < 40u || frame > UINT32_MAX - 11u || stack < 16u ||
        !xxemul_windows_memory_access(process, frame - 4u, 4u, 0u, 0) ||
        !xxemul_windows_memory_access(process, frame + 8u, 4u, 0u, 0)) return 0u;
    locals = emulator->region_data + (frame - 4u - emulator->region_address);
    position = win_le32(locals);
    /* Stop before the epilogue and let the interpreter unwind the frame. */
    if (position >= win_le32(locals + 12u) ||
        !xxemul_windows_memory_access(process, frame - 40u, 4u, 0u, 0) ||
        !xxemul_windows_memory_access(process, frame - 20u, 4u, 0u, 0) ||
        !xxemul_windows_memory_access(process, stack - 12u, 12u, 1u, 0) ||
        win_byte_spans_overlap(stack - 12u, 12u, frame - 20u, 4u) ||
        win_byte_spans_overlap(stack - 12u, 12u, ip, span) ||
        win_byte_spans_overlap(stack - 12u, 12u, helper, helper_span)) return 0u;
    position &= win_le32(emulator->region_data + (frame - 40u - emulator->region_address));
    context = position + (win_le32(emulator->region_data + (frame - 20u - emulator->region_address)) << 4u);

    slots = emulator->region_data + (stack - 12u - emulator->region_address);
    memcpy(previous, slots, sizeof(previous));
    win_put32(slots + 8u, position);
    win_put32(slots + 4u, context);
    win_put32(slots, (uint32_t)(ip + 30u));
    state->gpr[XXEMUL_X86_RAX] = context;
    state->gpr[XXEMUL_X86_RSP] = stack - 12u;
    state->ip = helper;
    decoded = win_run_range_bit(process, budget - dispatch_steps, helper_span, ip, span);
    if (!decoded) {
        memcpy(slots, previous, sizeof(previous));
        state->gpr[XXEMUL_X86_RAX] = old_ax;
        state->gpr[XXEMUL_X86_RSP] = old_sp;
        state->ip = ip;
        return 0u;
    }

    /* The helper supplies CF and replaces the arithmetic flags from setup. */
    state->ip = (uint32_t)(ip + (state->flags & 1u ? 0xc3u : span));
    return decoded + dispatch_steps;
}

static uint64_t win_run_literal_bits(xxemul_windows *process, uint64_t budget, uint64_t helper, size_t helper_span, size_t span)
{
    const uint64_t loop_steps = 9u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, old_sp = state->gpr[XXEMUL_X86_RSP];
    uint64_t stack = (uint32_t)old_sp, prefix, steps = 0u;
    uint32_t node = (uint32_t)state->gpr[XXEMUL_X86_RDX];
    uint8_t *slots;

    if (budget < loop_steps + 20u || !node || node >= 0x100u || stack < 12u || stack > UINT32_MAX - 7u ||
        !win_memory_span(process, stack - 8u, 8u) || !xxemul_windows_memory_access(process, stack - 8u, 8u, 0u, 0) ||
        !xxemul_windows_memory_access(process, stack - 8u, 8u, 1u, 0) ||
        !xxemul_windows_memory_access(process, stack + 4u, 4u, 0u, 0) ||
        win_byte_spans_overlap(stack - 8u, 8u, ip, span) || win_byte_spans_overlap(stack - 8u, 8u, helper, helper_span)) return 0u;

    slots = emulator->region_data + (stack - 8u - emulator->region_address);
    while (node && node < 0x100u && budget - steps >= loop_steps + 20u) {
        uint8_t previous[8];
        uint64_t old_ax = state->gpr[XXEMUL_X86_RAX];
        uint64_t decoded, total;
        uint32_t left;

        if (!win_load(process, stack + 4u, 4u, &prefix)) break;
        memcpy(previous, slots, sizeof(previous));
        /* Push the tree node and the CALL return address before using the leaf helper. */
        win_put32(slots + 4u, node);
        win_put32(slots, (uint32_t)(ip + 20u));
        state->gpr[XXEMUL_X86_RAX] = (uint32_t)(node + prefix);
        state->gpr[XXEMUL_X86_RSP] = stack - 8u;
        state->ip = helper;
        decoded = win_run_range_bit(process, budget - steps - loop_steps, helper_span, ip, span);
        if (!decoded) {
            /* The leaf validates everything before committing. Restore only our own writes. */
            memcpy(slots, previous, sizeof(previous));
            state->gpr[XXEMUL_X86_RAX] = old_ax;
            state->gpr[XXEMUL_X86_RSP] = steps ? stack : old_sp;
            state->ip = ip;
            break;
        }

        /* POP EDX may see a word changed by the leaf. The subsequent ADC shifts
         * that node left and appends the decoded carry bit. */
        left = win_le32(slots + 4u);
        total = (uint64_t)left * 2u + (state->flags & 1u);
        node = (uint32_t)total;
        state->gpr[XXEMUL_X86_RDX] = node;
        state->gpr[XXEMUL_X86_RSP] = stack;
        state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | (total >> 32u) | win_byte_parity_flag((uint8_t)node) |
                       (node & 0x10u) | (!node ? 0x40u : 0u) | (node >> 31u ? 0x80u : 0u) |
                       ((left ^ node) >> 31u ? 0x800u : 0u);
        state->ip = ip;
        steps += decoded + loop_steps;
    }
    return steps;
}

static uint64_t win_run_length_bits(xxemul_windows *process, uint64_t budget, uint64_t helper, size_t helper_span, size_t span)
{
    const uint64_t loop_steps = 12u, one_steps = 3u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, old_sp = state->gpr[XXEMUL_X86_RSP];
    uint64_t stack = (uint32_t)old_sp, steps = 0u;
    uint32_t remaining = (uint32_t)state->gpr[XXEMUL_X86_RCX];
    uint8_t *slots;

    if (budget < loop_steps + one_steps + 20u || !remaining || remaining > 32u || stack < 20u || stack > UINT32_MAX - 7u ||
        !win_memory_span(process, stack - 16u, 24u) || !xxemul_windows_memory_access(process, stack - 16u, 24u, 0u, 0) ||
        !xxemul_windows_memory_access(process, stack - 16u, 24u, 1u, 0) ||
        win_byte_spans_overlap(stack - 16u, 24u, ip, span) || win_byte_spans_overlap(stack - 16u, 24u, helper, helper_span)) return 0u;

    slots = emulator->region_data + (stack - 16u - emulator->region_address);
    while (remaining && remaining <= 32u && budget - steps >= loop_steps + one_steps + 20u) {
        uint8_t previous[16];
        uint64_t old_ax = state->gpr[XXEMUL_X86_RAX];
        uint64_t decoded, bit;
        uint32_t weight, shifted, node;

        memcpy(previous, slots, sizeof(previous));
        /* Push EAX, ECX, EDX and the CALL return address in guest stack order. */
        win_put32(slots + 12u, (uint32_t)old_ax);
        win_put32(slots + 8u, remaining);
        win_put32(slots + 4u, (uint32_t)state->gpr[XXEMUL_X86_RDX]);
        win_put32(slots, (uint32_t)(ip + 10u));
        state->gpr[XXEMUL_X86_RAX] = (uint32_t)(old_ax + state->gpr[XXEMUL_X86_RDX]);
        state->gpr[XXEMUL_X86_RSP] = stack - 16u;
        state->ip = helper;
        decoded = win_run_range_bit(process, budget - steps - loop_steps - one_steps, helper_span, ip, span);
        if (!decoded) {
            memcpy(slots, previous, sizeof(previous));
            state->gpr[XXEMUL_X86_RAX] = old_ax;
            state->gpr[XXEMUL_X86_RSP] = steps ? stack : old_sp;
            state->ip = ip;
            break;
        }

        bit = state->flags & 1u;
        node = (uint32_t)(win_le32(slots + 4u) * 2u + bit);
        remaining = win_le32(slots + 8u) - 1u;
        weight = win_le32(slots + 16u);
        shifted = weight << 1u;
        if (bit) win_put32(slots + 20u, win_le32(slots + 20u) | weight);
        win_put32(slots + 16u, shifted);
        state->gpr[XXEMUL_X86_RAX] = win_le32(slots + 12u);
        state->gpr[XXEMUL_X86_RCX] = remaining;
        state->gpr[XXEMUL_X86_RDX] = node;
        state->gpr[XXEMUL_X86_RSP] = stack;
        /* SHL sets the final flags except AF, which the scalar interpreter keeps from ADC. */
        state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | (weight >> 31u) | win_byte_parity_flag((uint8_t)shifted) |
                       (node & 0x10u) | (!shifted ? 0x40u : 0u) | (shifted >> 31u ? 0x80u : 0u) |
                       ((weight ^ shifted) >> 31u ? 0x800u : 0u);
        state->ip = remaining ? ip : (uint32_t)(ip + span);
        steps += decoded + loop_steps + (bit ? one_steps : 0u);
    }
    return steps;
}

static const uint8_t win_length_entry[] = {0x0f,0xb6,0xc9,0x33,0xd2,0x52,0x42,0x52};
static const uint8_t win_length_return[] = {0x59,0x2b,0xd1,0x59,0xc3};

static uint64_t win_run_length_wrapper(xxemul_windows *process, uint64_t budget, uint64_t helper, size_t helper_span, size_t body_span)
{
    const uint64_t entry_steps = 5u, return_steps = 4u;
    xxemul *emulator = process->emulator;
    xxemul_x86_state *state = &emulator->x86;
    uint64_t ip = state->ip, stack = (uint32_t)state->gpr[XXEMUL_X86_RSP];
    uint64_t tail = ip + sizeof(win_length_entry) + body_span;
    uint64_t steps;
    uint8_t *slots;
    uint32_t node, weight, result;

    if (budget < entry_steps || stack < 8u ||
        !xxemul_windows_memory_access(process, stack - 8u, 8u, 1u, 0) ||
        win_byte_spans_overlap(stack - 8u, 8u, ip, tail + sizeof(win_length_return) - ip) ||
        win_byte_spans_overlap(stack - 8u, 8u, helper, helper_span)) return 0u;

    /* MOVZX ECX,CL; XOR EDX,EDX; PUSH EDX; INC EDX; PUSH EDX. */
    slots = emulator->region_data + (stack - 8u - emulator->region_address);
    win_put32(slots + 4u, 0u);
    win_put32(slots, 1u);
    state->gpr[XXEMUL_X86_RCX] = (uint8_t)state->gpr[XXEMUL_X86_RCX];
    state->gpr[XXEMUL_X86_RDX] = 1u;
    state->gpr[XXEMUL_X86_RSP] = stack - 8u;
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u;
    state->ip = ip + sizeof(win_length_entry);
    steps = entry_steps + win_run_length_bits(process, budget - entry_steps, helper, helper_span, body_span);

    /* The decoder can modify guest code. Recheck the return instructions
     * after the body before reading the three stack words. */
    if (state->ip != tail || budget - steps < return_steps || stack > UINT32_MAX - 4u ||
        !xxemul_windows_memory_access(process, stack - 8u, 12u, 0u, 0) ||
        memcmp(emulator->region_data + (tail - emulator->region_address), win_length_return, sizeof(win_length_return))) return steps;

    weight = win_le32(slots);
    node = (uint32_t)state->gpr[XXEMUL_X86_RDX];
    result = node - weight;
    state->gpr[XXEMUL_X86_RCX] = win_le32(slots + 4u);
    state->gpr[XXEMUL_X86_RDX] = result;
    state->gpr[XXEMUL_X86_RSP] = stack + 4u;
    state->flags = (state->flags & ~UINT64_C(0x8d5)) | 2u | (uint64_t)(node < weight) |
                   win_byte_parity_flag((uint8_t)result) | ((node ^ weight ^ result) & 0x10u) |
                   (!result ? 0x40u : 0u) | (result >> 31u ? 0x80u : 0u) |
                   (((node ^ weight) & (node ^ result)) >> 31u ? 0x800u : 0u);
    state->ip = win_le32(slots + 8u);
    return steps + return_steps;
}

uint64_t xxemul_windows_run_byte_loop(xxemul_windows *process, uint64_t budget)
{
    /* Recognize compiler-emitted byte loops by their instructions. The
     * interpreter handles unmatched instructions, faults and loop exits. */
    static const uint8_t compare_head[] = {0x41,0x40,0x42,0x8b,0x5d,0x08,0x3b,0x53};
    static const uint8_t compare_tail[] = {0x73,0x06,0x8a,0x18,0x3a,0x1a,0x74,0xef};
    static const uint8_t zero_head[] = {0x80,0x38,0,0x75,6,0x83,0x45,0xfc,7,0xeb,0x31};
    static const uint8_t zero_tail[] = {0x40,0x4a,0x85,0xd2,0x77,0xbe};
    static const uint8_t match_head[] = {0x8a,0x04,0x17,0xe8};
    static const uint8_t match_helper[] = {0x88,0x45,0xf8,0xaa,0xff,0x45,0xfc,0xc3};
    static const uint8_t dword_shift[] = {0x8b,0x42,0xfc,0x89,0x02,0x83,0xea,0x04,0xe2,0xf6};
    static const uint8_t literal_bits_head[] = {0x81,0xfa,0,1,0,0,0x73,0x11,0x52,0x8b,0xc2,0x03,0x44,0x24,0x08,0xe8};
    static const uint8_t literal_bits_tail[] = {0x5a,0x13,0xd2,0xeb,0xe7};
    static const uint8_t length_bits_head[] = {0x50,0x51,0x52,0x03,0xc2,0xe8};
    static const uint8_t length_bits_tail[] = {0x5a,0x59,0x73,9,0x8b,0x44,0x24,4,0x09,0x44,0x24,8,0xf9,0x13,0xd2,0x58,0xd1,0x24,0x24,0xe2,0xe1};
    static const uint8_t symbol_head[] = {
        0x8b,0x45,0xfc,0x3b,0x45,8,0x72,4,0x8b,0xe5,0x5d,0xc3,0x23,0x45,0xd8,0x50,
        0x8b,0x55,0xec,0xc1,0xe2,4,0x03,0xc2,0x50,0xe8};
    static const uint8_t symbol_tail[] = {0x0f,0x82,0x9f,0,0,0};
    static const uint8_t match_dispatch[] = {
        0x8b,0x45,0xec,0x05,0xc0,0,0,0,0xe8,0xf0,0xfd,0xff,0xff,0x0f,0x83,0x9a,0,0,0,
        0x8b,0x45,0xec,0x05,0xcc,0,0,0,0xe8,0xdd,0xfd,0xff,0xff,0x72,0x38,
        0x8b,0x04,0x24,0x05,0xf0,0,0,0,0xe8,0xce,0xfd,0xff,0xff,0x72,0x5f};
    static const uint8_t length_class[] = {
        0x50,0x05,0,0,0,0,0xe8,0x7a,0xff,0xff,0xff,0x58,0x72,0x1d,
        0x68,0,0,0,0,0xb1,3,0x05,2,0,0,0,0x8b,0x54,0x24,0x0c,0xd3,0xe2,0x03,0xc2,
        0xe8,0xad,0xff,0xff,0xff,0x58,0x03,0xd0,0xc3,
        0x50,0x05,1,0,0,0,0xe8,0x4f,0xff,0xff,0xff,0x58,0x72,0x0e,
        0x68,8,0,0,0,0xb1,3,0x05,0x82,0,0,0,0xeb,0xd3,
        0x68,0x10,0,0,0,0x05,2,1,0,0,0xb1,8,0xeb,0xcd};
    static const uint8_t range_bit[] = {
        0xc1,0xe0,0x02,0x03,0x43,0x0c,0x8b,0xc8,0x8b,0x01,0x8b,0x55,0xf4,0xc1,0xea,0x0b,
        0xf7,0xe2,0x3b,0x45,0xf0,0x76,0x28,0x89,0x45,0xf4,0xba,0x00,0x08,0x00,0x00,0x2b,
        0x11,0xc1,0xea,0x05,0x01,0x11,0xf8,0x9c,0x81,0x7d,0xf4,0x00,0x00,0x00,0x01,0x73,
        0x0c,0xc1,0x65,0xf0,0x08,0xac,0x88,0x45,0xf0,0xc1,0x65,0xf4,0x08,0x9d,0xc3,0x29,
        0x45,0xf4,0x29,0x45,0xf0,0x8b,0x11,0xc1,0xea,0x05,0x29,0x11,0xf9,0xeb,0xd8};
    xxemul *emulator = process->emulator;
    uint64_t ip = emulator->x86.ip, steps, helper = 0u;
    const size_t length_body_span = 31u;
    size_t remaining, span, slot, length_entry_size = 0u, match_entry_size = 0u;
    const uint8_t *code;
    int compare, range, literal, shift, bits, length, symbol, dispatch, classify_length;

    if (budget < 2u || ip < process->image_base || ip - process->image_base >= process->image_size) return 0u;
    remaining = (size_t)(process->image_size - (ip - process->image_base));
    if (remaining < sizeof(match_helper) || !win_memory_span(process, ip, sizeof(match_helper))) return 0u;
    code = emulator->region_data + (ip - emulator->region_address);
    if (remaining >= 13u && win_memory_span(process, ip, 13u) && !memcmp(code, win_match_feeder, sizeof(win_match_feeder)))
        match_entry_size = 13u;
    else if (!memcmp(code, win_match_setup, sizeof(win_match_setup))) match_entry_size = sizeof(win_match_setup);
    if (budget < 4u && !match_entry_size) return 0u;
    literal = code[0] == match_helper[0] && !memcmp(code, match_helper, sizeof(match_helper));
    shift = code[0] == dword_shift[0] && remaining >= sizeof(dword_shift) && win_memory_span(process, ip, sizeof(dword_shift)) &&
            !memcmp(code, dword_shift, sizeof(dword_shift));
    compare = code[0] == compare_head[0] && remaining >= 17u && win_memory_span(process, ip, 17u) &&
              !memcmp(code, compare_head, sizeof(compare_head)) && !memcmp(code + 9u, compare_tail, sizeof(compare_tail));
    range = code[0] == range_bit[0] && remaining >= sizeof(range_bit) && win_memory_span(process, ip, sizeof(range_bit)) &&
            !memcmp(code, range_bit, sizeof(range_bit));
    bits = code[0] == literal_bits_head[0] && remaining >= 25u && win_memory_span(process, ip, 25u) &&
           !memcmp(code, literal_bits_head, sizeof(literal_bits_head)) && !memcmp(code + 20u, literal_bits_tail, sizeof(literal_bits_tail));
    size_t wrapper_span = sizeof(win_length_entry) + length_body_span + sizeof(win_length_return);
    if (code[0] == win_length_entry[0] && remaining >= wrapper_span && win_memory_span(process, ip, wrapper_span) &&
        !memcmp(code, win_length_entry, sizeof(win_length_entry)) &&
        !memcmp(code + sizeof(win_length_entry) + length_body_span, win_length_return, sizeof(win_length_return)))
        length_entry_size = sizeof(win_length_entry);
    length = (code[0] == length_bits_head[0] || length_entry_size) &&
             remaining >= length_entry_size + length_body_span && win_memory_span(process, ip, length_entry_size + length_body_span) &&
             !memcmp(code + length_entry_size, length_bits_head, sizeof(length_bits_head)) &&
             !memcmp(code + length_entry_size + 10u, length_bits_tail, sizeof(length_bits_tail));
    symbol = code[0] == symbol_head[0] && remaining >= 36u && win_memory_span(process, ip, 36u) &&
             !memcmp(code, symbol_head, sizeof(symbol_head)) && !memcmp(code + 30u, symbol_tail, sizeof(symbol_tail));
    dispatch = code[0] == match_dispatch[0] && remaining >= sizeof(match_dispatch) && win_memory_span(process, ip, sizeof(match_dispatch)) &&
               !memcmp(code, match_dispatch, sizeof(match_dispatch));
    classify_length = code[0] == length_class[0] && remaining >= sizeof(length_class) && win_memory_span(process, ip, sizeof(length_class)) &&
                      !memcmp(code, length_class, sizeof(length_class));
    span = literal ? sizeof(match_helper) : shift ? sizeof(dword_shift) : compare ? 17u : range ? sizeof(range_bit) :
           bits ? 25u : length ? (length_entry_size ? wrapper_span : length_body_span) : symbol ? 36u :
           dispatch ? sizeof(match_dispatch) : classify_length ? sizeof(length_class) : match_entry_size ? match_entry_size : 0x42u;
    if (bits || length || symbol || dispatch || classify_length) {
        size_t return_offset = bits ? 20u : length ? length_entry_size + 10u : symbol ? 30u : dispatch ? 13u : 11u;
        helper = (uint32_t)(ip + return_offset + win_le32(code + return_offset - 4u));
        if (process->image_size < sizeof(range_bit) || helper < process->image_base || helper - process->image_base > process->image_size - sizeof(range_bit) ||
            !win_memory_span(process, helper, sizeof(range_bit)) || !xxemul_windows_memory_access(process, helper, sizeof(range_bit), 8u, 0) ||
            memcmp(emulator->region_data + (helper - emulator->region_address), range_bit, sizeof(range_bit)) ||
            win_byte_spans_overlap(helper, sizeof(range_bit), ip, span) ||
            (process->process_return >= helper && process->process_return - helper < sizeof(range_bit)) ||
            (process->thread_return >= helper && process->thread_return - helper < sizeof(range_bit))) return 0u;
    } else if (!match_entry_size && !literal && !shift && !compare && !range) {
        if (remaining >= 10u && win_memory_span(process, ip, 10u) && !memcmp(code, match_head, sizeof(match_head)) && code[8] == 0xe2u && code[9] == 0xf6u) {
            helper = (uint32_t)(ip + 8u + win_le32(code + 4u));
            span = 10u;
            if (!helper || helper < process->image_base || helper - process->image_base > process->image_size - sizeof(match_helper) ||
                !win_memory_span(process, helper, sizeof(match_helper)) || !xxemul_windows_memory_access(process, helper, sizeof(match_helper), 8u, 0) ||
                memcmp(emulator->region_data + (helper - emulator->region_address), match_helper, sizeof(match_helper)) ||
                win_byte_spans_overlap(helper, sizeof(match_helper), ip, span) ||
                (process->process_return >= helper && process->process_return - helper < sizeof(match_helper)) ||
                (process->thread_return >= helper && process->thread_return - helper < sizeof(match_helper))) return 0u;
        } else if (remaining < span || !win_memory_span(process, ip, span) || memcmp(code, zero_head, sizeof(zero_head)) ||
                   memcmp(code + 0x3cu, zero_tail, sizeof(zero_tail))) return 0u;
    }
    if (!xxemul_windows_memory_access(process, ip, span, 8u, 0)) return 0u;

    /* The main image is separate from the synthetic thunk region. Run only
     * when the normal Windows step has no pending loader, SEH or child work. */
    if (!process->memory_pages || !process->process_initialized || process->startup_pending || process->dll_depth || process->loader_lock_held ||
        !process->threads[process->thread_current].notify_started || process->seh_depth ||
        (process->process_return >= ip && process->process_return - ip < span) ||
        (process->thread_return >= ip && process->thread_return - ip < span) || win_dll_uninitialized(process, &slot)) return 0u;
    for (slot = 0u; slot < WIN_MAX_CHILDREN; ++slot) {
        if (process->children[slot].active) return 0u;
    }
    if (match_entry_size) steps = win_run_match_region(process, budget, match_entry_size == 13u);
    else if (literal) steps = win_run_literal_output(process, budget);
    else if (shift) steps = win_run_dword_shift(process, budget);
    else if (compare) steps = win_run_equal_bytes(process, budget, (int8_t)code[8]);
    else if (range) steps = win_run_range_bit(process, budget, span, 0u, 0u);
    else if (bits) steps = win_run_literal_bits(process, budget, helper, sizeof(range_bit), span);
    else if (length && length_entry_size) steps = win_run_length_wrapper(process, budget, helper, sizeof(range_bit), length_body_span);
    else if (length) steps = win_run_length_bits(process, budget, helper, sizeof(range_bit), length_body_span);
    else if (symbol) steps = win_run_symbol_dispatch(process, budget, helper, sizeof(range_bit), span);
    else if (dispatch) steps = win_run_match_dispatch(process, budget, helper, sizeof(range_bit), span);
    else if (classify_length) steps = win_run_length_class(process, budget, helper, sizeof(range_bit), span);
    else if (helper) steps = win_run_match_copy(process, budget, helper, 0u, 0u);
    else steps = win_run_zero_bytes(process, budget);
    if (!steps) return 0u;
    emulator->x86_tsc += steps;
    process->tick_clock += steps;
    process->child_tick += (uint32_t)steps;
    emulator->windows_native_policy_locked = 1u;
    emulator->fault_address_valid = 0;
    emulator->windows_exception_code = 0;
    emulator->x86_rep_partial = 0;
    return steps;
}

int xxemul_windows_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    uint64_t ip, return_address, value = 0;
    uint64_t dll_sequence_before;
    size_t index;
    uint64_t arguments[16] = {0};
    uint8_t word_size, i;
    win_api *api;
    xxemul_status call_status;
    uint32_t wait_timeout = 0u;
    int wait_single = 0, wait_multiple = 0, wait_messages = 0;

    if (process == NULL || status == NULL) return 0;
    ++process->tick_clock; /* deterministic instruction clock for GetTickCount */
    *status = win_loader_lock_sync(process);
    if (*status != XXEMUL_STATUS_OK) return 1;
    if (!process->process_initialized && !process->startup_pending && !process->dll_depth &&
        (process->tls_started || (process->emulator->arch == XXEMUL_ARCH_ARM && !process->main_tls.callbacks))) {
        process->process_initialized = 1u;
        if (win_process_sync_exception_flags(process) != XXEMUL_STATUS_OK) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    }
    if (process->emulator->arch == XXEMUL_ARCH_ARM) return win_arm_try_step(process, info, status);
    ip = process->emulator->x86.ip;
    if (win_bsearch_try_step(process, ip, info, status)) return 1;
    if (win_variant_reference_try_step(process, ip, info, status)) return 1;
    if (win_locale_enum_try_step(process, ip, info, status)) return 1;
    if (win_font_enum_try_step(process, ip, info, status)) return 1;
    if (win_fdi_try_step(process, ip, info, status)) return 1;
    if (win_setup_queue_try_step(process, ip, info, status)) return 1;
    if (win_image_list_read_step(process, ip, info, status)) return 1;
    if (ip == process->runtime_base + WIN_FLS_RETURN_OFFSET) {
        *status = win_fls_continue(process, 1, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_CBT_RETURN_OFFSET) {
        *status = win_cbt_return(process, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_WINDOW_RETURN_OFFSET) {
        *status = win_window_return(process, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_WINDOW_WAIT_OFFSET) {
        *status = win_window_wait_resume(process, info);
        return 1;
    }
    if (process->startup_pending) {
        process->startup_pending = 0u;
        process->tls_started = 1;
        if (ip == process->runtime_base + WIN_LOADER_START_OFFSET) process->emulator->x86.ip = process->loader_entry;
        *status = win_dll_startup_begin(process, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_DLL_RETURN_OFFSET) {
        *status = win_dll_continue(process, 1, info);
        return 1;
    }
    if (!process->dll_depth) {
        size_t dll_slot;
        if (win_dll_uninitialized(process, &dll_slot)) {
            *status = win_dll_begin(process, dll_slot, 0, 1, info);
            return 1;
        }
    }
    if (ip == process->runtime_base + WIN_CHILD_WAIT_OFFSET && process->child_waiting) {
        *status = win_thread_yield(process, info);
        return 1;
    }
    if ((++process->child_tick & 63u) == 0u) {
        xxemul_status child_status = win_children_pump(process, 8u);
        if (child_status != XXEMUL_STATUS_OK) {
            *status = child_status;
            return 1;
        }
    }
    if (ip == process->runtime_base + WIN_DIALOG_RETURN_OFFSET || ip == process->runtime_base + WIN_DIALOG_WAIT_OFFSET) {
        *status = win_dialog_return(process, ip == process->runtime_base + WIN_DIALOG_WAIT_OFFSET, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_THREAD_RETURN_OFFSET || (process->thread_return && ip == process->thread_return)) {
        uint32_t exit_code = process->threads[process->thread_current].crt_autoclose_handle ? 0u : (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX];
        if (win_dll_last_thread(process) && win_dll_exit_needed(process)) {
            *status = win_dll_exit(process, exit_code, info);
            return 1;
        }
        *status = win_thread_finish(process, exit_code, info);
        return 1;
    }
    while (process->seh_depth && ip != process->runtime_base + WIN_SEH_RETURN_OFFSET) {
        win_seh_frame *frame = &process->seh_frames[process->seh_depth - 1u];
        uint64_t head;
        if (process->emulator->x86.gpr[XXEMUL_X86_RSP] < frame->saved.gpr[XXEMUL_X86_RSP] || !win_load(process, win_current_teb(process), 4u, &head) ||
            head == frame->dispatcher)
            break;
        /* Some native handlers unwind their registration and resume with a
         * direct RET instead of returning an EXCEPTION_DISPOSITION. */
        --process->seh_depth;
    }
    if (!process->tls_started && !process->dll_depth) {
        process->tls_started = 1;
        if (process->main_tls.callbacks) {
            *status = win_dll_main_begin(process, info);
            return 1;
        }
    }
    if (!process->dll_depth && !process->threads[process->thread_current].notify_started) {
        win_thread_context *thread = &process->threads[process->thread_current];
        thread->notify_started = 1u;
        if (ip == process->runtime_base + WIN_THREAD_START_OFFSET) process->emulator->x86.ip = thread->start_address;
        *status = win_dll_thread_begin(process, 2u, 0u, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_SEH_RETURN_OFFSET) {
        *status = win_seh_return(process, info);
        return 1;
    }
    if (process->image_base && ip == process->image_base && !process->image_is_dll && process->process_return &&
        win_word_size(process->emulator) == 4u) {
        /* FishPE 1.02+ final transfer: the stub's closing RET pops the image
         * base the script stored in the primary return slot, while the real
         * OEP was deposited at [initial_sp+0x20] (pushad-saved ESP + 0x20).
         * Reproduce XP's BaseProcessStart-epilogue redirect: continue at the
         * deposited OEP with the kernel32 return consumed. Only the first
         * arrival is a transfer; restart anti-debug jumps to the image base
         * are left to the stub and must not end the session (2026-12-05). */
        uint64_t fish_is = ((process->runtime_base - 0x100u) & ~UINT64_C(15)) - 4u;
        uint64_t fish_oep = 0u, fish_size = 0u, fish_pe = 0u;
        if (win_load(process, fish_is + 0x20u, 4u, &fish_oep) && fish_oep >= process->image_base &&
            win_load(process, process->image_base + 0x3cu, 4u, &fish_pe) &&
            win_load(process, process->image_base + fish_pe + 0x18u + 0x38u, 4u, &fish_size) &&
            fish_size != 0u && fish_oep < process->image_base + fish_size) {
            process->process_return = 0u; /* the kernel32 return is spent */
            process->emulator->x86.ip = fish_oep;
            *status = XXEMUL_STATUS_OK;
            return 1;
        }
    }
    if (ip == process->runtime_base + WIN_PROCESS_RETURN_OFFSET || (process->process_return && ip == process->process_return)) {
        if (process->main_dll_slot && process->main_dll_complete) {
            process->emulator->halted = 1u;
            process->emulator->exit_code = (uint8_t)process->exit_code;
            *status = XXEMUL_STATUS_HALTED;
            return 1;
        }
        if (win_dll_exit_needed(process)) {
            *status = win_dll_exit(process, (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX], info);
            return 1;
        }
        win_runtime_abandon_process(process);
        process->process_terminated = 1u;
        process->exit_code = (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX];
        process->emulator->exit_code = (uint8_t)process->exit_code;
        process->emulator->halted = 1;
        *status = XXEMUL_STATUS_HALTED;
        if (info != NULL) {
            memset(info, 0, sizeof(*info));
            info->address = ip;
            info->next_address = ip;
        }
        return 1;
    }
    if (ip == process->runtime_base + WIN_INITTERM_RETURN_OFFSET) {
        *status = win_initterm_continue(process, ip, info);
        return 1;
    }
    if (ip == process->runtime_base + WIN_QSORT_RETURN_OFFSET) {
        *status = win_qsort_continue(process, ip, info);
        return 1;
    }
    if (win_window_button_try_step(process, info, status)) return 1;
    if (win_window_listbox_try_step(process, info, status)) return 1;
    if (win_window_text_control_try_step(process, info, status)) return 1;
    if (win_window_tab_try_step(process, info, status)) return 1;
    if (win_window_tree_try_step(process, info, status)) return 1;
    if (win_rpc_proxy_try_step(process, ip, info, status)) return 1;
    if (process->shell_links && win_shell_link_try_step(process, ip, info, status)) return 1;
#if defined(_WIN32)
    if (win_apartment_proxy_step(process, ip, info, status)) return 1;
#endif
    if (win_error_info_try_step(process, ip, info, status)) return 1;
#if defined(_WIN32)
    if (win_storage_try_step(process, ip, info, status)) return 1;
    if (win_typelib_step(process, ip, info, status)) return 1;
#endif
    index = win_api_index(process, ip);
    if (index == SIZE_MAX) return 0;
    api = &process->apis[index];
    xxemul_windows_trace_record(process->emulator);
    if (api->address == ip) {
        const win64_service *service = win64_service_export(process, api->module, api->name);
        /* Existing API entry points already share their implementation with
         * native dispatch. The other services execute their guest stubs. */
        if (service && service->number != WIN64_NT_QUERY_INFORMATION_PROCESS && service->number != WIN64_NT_SET_INFORMATION_THREAD) return 0;
    }
    if (api->unsupported) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    word_size = (uint8_t)(win_word_size(process->emulator));
    if (!win_load(process, process->emulator->x86.gpr[XXEMUL_X86_RSP], word_size, &return_address)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    if (process->emulator->mode == XXEMUL_MODE_X86_64) {
        arguments[0] = process->emulator->x86.gpr[XXEMUL_X86_RCX];
        arguments[1] = process->emulator->x86.gpr[XXEMUL_X86_RDX];
        arguments[2] = process->emulator->x86.gpr[XXEMUL_X86_R8];
        arguments[3] = process->emulator->x86.gpr[XXEMUL_X86_R9];
        for (i = 4; i < api->argument_count && i < 16; ++i) {
            if (!win_get_arg(process, i, &arguments[i])) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
    } else {
        for (i = 0; i < api->argument_count && i < 16; ++i) {
            if (!win_get_arg(process, i, &arguments[i])) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
    }
    if (win_exception_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_variant_reference_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_locale_enum_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_font_enum_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_fdi_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_setup_queue_api(process, api, arguments, return_address, info, status)) return 1;
    if (win_image_list_read_api(process, api, arguments, return_address, info, status)) return 1;
#if defined(_WIN32)
    if (win_apartment_api(process, api, arguments, return_address, info, status)) return 1;
#endif
    if (strcmp(api->name, "_initterm") == 0 || strcmp(api->name, "_initterm_e") == 0) {
        win_initterm_frame *frame;
        if (process->initterm_depth >= WIN_MAX_INITTERM_DEPTH || arguments[1] < arguments[0] || arguments[1] - arguments[0] > (uint64_t)word_size * 4096u ||
            (arguments[1] - arguments[0]) % word_size != 0u) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        frame = &process->initterm_frames[process->initterm_depth++];
        frame->cursor = arguments[0];
        frame->end = arguments[1];
        frame->call_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
        frame->return_address = return_address;
        frame->is_e = strcmp(api->name, "_initterm_e") == 0;
        *status = win_initterm_continue(process, ip, info);
        return 1;
    }
    if (win_bsearch_api(process, api, arguments, return_address, info, status)) return 1;
    if (strcmp(api->name, "qsort") == 0) {
        win_qsort_frame *frame;
        if (process->qsort_depth >= WIN_MAX_QSORT_DEPTH || arguments[1] > WIN_MAX_QSORT_ELEMENTS ||
            (arguments[1] > 1u && (arguments[0] == 0u || arguments[2] == 0u || arguments[3] == 0u || arguments[2] > WIN_MAX_IO / arguments[1] ||
                                   arguments[0] > UINT64_MAX - arguments[1] * arguments[2]))) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        frame = &process->qsort_frames[process->qsort_depth++];
        memset(frame, 0, sizeof(*frame));
        frame->base = arguments[0];
        frame->count = arguments[1];
        frame->size = arguments[2];
        frame->comparator = arguments[3];
        frame->call_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
        frame->return_address = return_address;
        frame->build_start = arguments[1] / 2u;
        frame->heap_end = arguments[1];
        frame->building = 1u;
        *status = win_qsort_continue(process, ip, info);
        return 1;
    }
    if (strcmp(api->name, "TerminateThread") == 0) {
        win_handle *entry = win_handle_at(process, arguments[0]);
        uint64_t pseudo = word_size == 8u ? UINT64_MAX - 1u : UINT32_MAX - 1u;
        if (arguments[0] == pseudo || (entry && entry->kind == WIN_HANDLE_THREAD && !entry->child_slot && !entry->thread_finished &&
                                       entry->thread_slot == process->thread_current && entry->object_id == process->threads[process->thread_current].id)) {
            if (win_dll_thread_active(process)) {
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            }
            *status = win_thread_finish_raw(process, (uint32_t)arguments[1], info);
            return 1;
        }
    }
    if ((win_equal(api->name, "ExitThread") || win_equal(api->name, "_endthread") || win_equal(api->name, "_endthreadex")) &&
        process->threads[process->thread_current].active) {
        uint32_t exit_code = win_equal(api->name, "_endthread") ? 0u : (uint32_t)arguments[0];
        if (win_dll_last_thread(process) && win_dll_exit_needed(process)) {
            *status = win_dll_exit(process, exit_code, info);
            return 1;
        }
        if (win_dll_thread_active(process)) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        *status = win_thread_finish(process, exit_code, info);
        return 1;
    }
    wait_single = strcmp(api->name, "WaitForSingleObject") == 0;
    wait_messages = strcmp(api->name, "MsgWaitForMultipleObjects") == 0;
    wait_multiple = wait_messages || strcmp(api->name, "WaitForMultipleObjects") == 0;
    if (wait_single || wait_multiple) {
        unsigned timeout_index = wait_single ? 1u : 3u;
        wait_timeout = (uint32_t)arguments[timeout_index];
        arguments[timeout_index] = 0u;
    }
    {
        uint64_t teb_error;
        if (win_load(process, win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u), 4u, &teb_error)) process->last_error = (uint32_t)teb_error;
    }
    if ((win_equal(api->name, "ExitProcess") || win_equal(api->name, "exit") || win_equal(api->name, "_exit")) && win_dll_exit_needed(process)) {
        *status = win_dll_exit(process, (uint32_t)arguments[0], info);
        return 1;
    }
    dll_sequence_before = process->dll_sequence;
    call_status = win_call(process, api, arguments, &value);
    (void)win_store(process, win_current_teb(process) + (word_size == 8u ? 0x68u : 0x34u), 4u, process->last_error);
    if (call_status != XXEMUL_STATUS_OK && call_status != XXEMUL_STATUS_HALTED) {
        *status = call_status;
        return 1;
    }
    if (info != NULL) {
        info->address = ip;
        info->next_address = return_address;
        info->size = 1u;
        info->instruction_id = 0u;
    }
    if (call_status == XXEMUL_STATUS_OK) {
        process->emulator->x86.ip = return_address;
        process->emulator->x86.gpr[XXEMUL_X86_RSP] += word_size == 8u ? 8u : 4u + (api->caller_cleans ? 0u : (uint64_t)api->argument_count * 4u);
        process->emulator->x86.gpr[XXEMUL_X86_RAX] = word_size == 8u ? value : (uint32_t)value;
        if (win_cbt_api_pending(process)) {
            *status = win_cbt_api_continue(process, info);
            return 1;
        }
        if (process->fls_pending) {
            win_fls_frame *frame = win_fls_current(process);
            if (!frame || process->fls_pending != (unsigned)(frame - process->fls_frames) + 1u) {
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            }
            process->fls_pending = 0u;
            frame->caller = process->emulator->x86;
            *status = win_fls_continue(process, 0, info);
            return 1;
        }
        if (process->window_pending) {
            win_window_frame *f = &process->window_frames[process->window_pending - 1u];
            process->window_pending = 0;
            if (f->waiting_receiver) {
                win_thread_context *sender = &process->threads[process->thread_current];
                sender->blocked = WIN_WINDOW_SEND_WAIT_STATE;
                sender->deadline = UINT64_MAX;
                *status = win_thread_yield(process, info);
                return 1;
            }
            f->caller = process->emulator->x86;
            *status = win_window_invoke(process, f, info);
            return 1;
        }
        if (process->window_wait_pending) {
            win_window_wait *w = &process->window_waits[process->thread_current];
            process->window_wait_pending = 0;
            w->caller = process->emulator->x86;
            w->active = 1;
            process->emulator->x86.ip = process->runtime_base + WIN_WINDOW_WAIT_OFFSET;
            *status = win_window_wait_resume(process, info);
            return 1;
        }
        if (process->dll_pending) {
            size_t dll_slot = process->dll_pending - 1u;
            int unloading = process->dll_pending_unload;
            process->dll_pending = 0u;
            process->dll_pending_unload = 0u;
            *status = win_dll_begin(process, dll_slot, unloading, 0, info);
            return 1;
        }
        if (!process->dll_depth) {
            size_t dll_slot;
            if (win_dll_uninitialized(process, &dll_slot)) {
                *status = win_dll_begin(process, dll_slot, 0, 0, info);
                return 1;
            }
        } else {
            /* An ordinary API in DllMain/TLS must not start an older queued
             * dependent. A forwarder may nevertheless load a fresh DLL in
             * this call without setting dll_pending. Its reserved slot
             * precedes its recursively loaded dependencies; initialize that
             * new root and its closure before returning to guest code. */
            size_t dll_slot;
            for (dll_slot = 0u; dll_slot < process->module_count; ++dll_slot) {
                win_module *module = &process->modules[dll_slot];
                if (module->real && module->live && !module->initialized && !module->initializing && module->init_order > dll_sequence_before) {
                    *status = win_dll_begin(process, dll_slot, 0, 0, info);
                    return 1;
                }
            }
        }
        if (process->dialog_pending) {
            win_dialog_frame *frame = &process->dialogs[process->dialog_pending - 1u];
            process->dialog_pending = 0u;
            frame->caller = process->emulator->x86;
            *status = win_dialog_create_next(process, frame, info);
            return 1;
        }
        {
            win_thread_context *thread = &process->threads[process->thread_current];
            int yield = thread->blocked == 3u || (win_equal(api->name, "EndDialog") && value);
            if ((wait_single || wait_multiple) && value == 0x102u && wait_timeout) {
                size_t index;
                thread->blocked = 2u;
                thread->deadline = wait_timeout == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + wait_timeout;
                thread->wait_count = wait_single ? 1u : (size_t)arguments[0];
                thread->wait_all = (uint8_t)(!wait_single && arguments[2]);
                thread->wait_messages = (uint8_t)wait_messages;
                thread->native_wait = 0u;
                thread->wait_message_mask = wait_messages ? (uint32_t)arguments[4] : 0u;
                for (index = 0u; index < thread->wait_count; ++index) {
                    if (wait_single) thread->wait_handles[index] = arguments[0];
                    else (void)win_load(process, arguments[1] + index * word_size, word_size, &thread->wait_handles[index]);
                }
                yield = 1;
            }
            if (strcmp(api->name, "Sleep") == 0 || strcmp(api->name, "SleepEx") == 0) {
                uint32_t delay = (uint32_t)arguments[0];
                if (delay) {
                    thread->blocked = 1u;
                    thread->deadline = delay == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + delay;
                }
                yield = 1;
            }
            if ((strcmp(api->name, "CreateThread") == 0 && value) ||
                ((strcmp(api->name, "ResumeThread") == 0 || strcmp(api->name, "SuspendThread") == 0) && value != UINT32_MAX) || strcmp(api->name, "SwitchToThread") == 0)
                yield = 1;
            if (yield && win_dll_thread_active(process) && (win_equal(api->name, "CreateThread") || win_equal(api->name, "ResumeThread"))) yield = 0;
            if (yield) {
                *status = win_thread_yield(process, info);
                return 1;
            }
        }
    }
    *status = call_status;
    return 1;
}

#include "xxemul_windows_syscall.inc"

/* Synchronous CLR/native transitions use the existing Windows process. They
 * never load host DLL code or invent native return values. */
static xxemul_status win_native_stop(xxemul_windows *process, xxemul_windows_native_result *result, xxemul_status status, const char *diagnostic)
{
    result->status = status;
    if (process) {
        result->stopped_state = process->emulator->x86;
        result->stopped_thread_id = process->threads[process->thread_current].id;
        result->last_error = process->last_error;
    }
    if (diagnostic) (void)win_copy(result->diagnostic, sizeof(result->diagnostic), diagnostic);
    return status;
}

static xxemul_status win_native_run(xxemul_windows *process, unsigned owner, uint64_t limit, xxemul_windows_native_result *result)
{
    uint64_t sentinel = process->runtime_base + WIN_NATIVE_RETURN_OFFSET;
    for (;;) {
        xxemul_status status;
        if (process->thread_current == owner && process->emulator->x86.ip == sentinel && !process->dll_depth) return XXEMUL_STATUS_OK;
        if (result->instructions == limit) return XXEMUL_STATUS_LIMIT_REACHED;
        status = xxemul_step(process->emulator, NULL);
        ++result->instructions;
        if (status != XXEMUL_STATUS_OK) return status;
    }
}

static xxemul_status win_native_initialize(xxemul_windows *process, unsigned owner, uint64_t limit, xxemul_windows_native_result *result, int *incomplete)
{
    size_t slot;
    while (win_dll_uninitialized(process, &slot)) {
        xxemul_status status;
        result->phase = XXEMUL_WINDOWS_NATIVE_INITIALIZE;
        process->emulator->x86.ip = process->runtime_base + WIN_NATIVE_RETURN_OFFSET;
        status = win_dll_begin(process, slot, 0, 0, NULL);
        if (status == XXEMUL_STATUS_OK) status = win_native_run(process, owner, limit, result);
        if (status != XXEMUL_STATUS_OK) {
            *incomplete = 1;
            return status;
        }
    }
    return XXEMUL_STATUS_OK;
}

static uint64_t win_native_export(xxemul_windows *process, win_module *module, const char *name)
{
    size_t i;
    if (module->real) return win_dll_export(process, module, name, 0u, name[0] == '#');
    if (win_explicit_module(module->name)) {
        uint64_t ordinal = 0u;
        const char *at;
        if (name[0] != '#') {
            const win_export_spec *spec = win_explicit_export(module->name, 0u, name);
            if (spec) return win_resolve_spec(process, spec);
            if (win_strict_exports_module(module->name)) return 0u;
            for (i = 0u; i < module->api_count; ++i) {
                const win_api *api = &process->apis[module->api_indices[i]];
                if (!strcmp(api->name, name)) return api->address;
            }
            return 0u;
        }
        if (!name[1]) return 0u;
        for (at = name + 1; *at; ++at) {
            if (*at < '0' || *at > '9' || ordinal > (UINT16_MAX - (unsigned)(*at - '0')) / 10u) return 0u;
            ordinal = ordinal * 10u + (unsigned)(*at - '0');
        }
        return win_resolve_ordinal(process, module->name, (uint16_t)ordinal);
    }
    /* P/Invoke must not manufacture the generic unknown-import fallback.
     * A generic modeled module has no ordinal table (GetProcAddress returns
     * NULL for it too); registration order is not an ordinal. */
    if (name[0] == '#') return 0u;
    for (i = 0u; i < module->api_count; ++i) {
        const win_api *api = &process->apis[module->api_indices[i]];
        if (!strcmp(api->name, name)) return api->address;
    }
    return 0u;
}

xxemul_status xxemul_windows_invoke_native(xxemul_windows *process, const xxemul_windows_native_call *call, xxemul_windows_native_result *result)
{
    xxemul *emulator;
    win_thread_context caller;
    win_module *module;
    xxemul_status status;
    uint64_t sp, top, expected_sp, entry, teb_error;
    uint32_t generation;
    unsigned owner, width;
    size_t i, stack_bytes = 0u, cursor;
    int in_step, incomplete = 0;
    if (!result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(result, 0, sizeof(*result));
    if (!process || !call || !call->module || !*call->module || !call->entry || !*call->entry || strlen(call->module) >= 2048u || strlen(call->entry) >= 96u ||
        !call->instruction_limit || call->argument_count > 16u || (call->argument_count && (!call->arguments || !call->argument_widths)) ||
        (call->return_width != 0u && call->return_width != 4u && call->return_width != 8u))
        return win_native_stop(process, result, XXEMUL_STATUS_INVALID_ARGUMENT, "invalid native call descriptor");
    emulator = process->emulator;
    if (emulator->arch != XXEMUL_ARCH_X86 || (emulator->mode != XXEMUL_MODE_X86_32 && emulator->mode != XXEMUL_MODE_X86_64))
        return win_native_stop(process, result, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "native scalar ABI requires x86 or x64");
    width = win_word_size(emulator);
    if ((width == 8u && call->convention != XXEMUL_WINDOWS_NATIVE_WIN64) ||
        (width == 4u && call->convention != XXEMUL_WINDOWS_NATIVE_STDCALL && call->convention != XXEMUL_WINDOWS_NATIVE_CDECL))
        return win_native_stop(process, result, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported native calling convention");
    for (i = 0u; i < call->argument_count; ++i) {
        if (call->argument_widths[i] != 4u && call->argument_widths[i] != 8u)
            return win_native_stop(process, result, XXEMUL_STATUS_INVALID_ARGUMENT, "invalid native scalar width");
        stack_bytes += width == 8u ? 8u : call->argument_widths[i];
    }
    if (process->native_call_active) return win_native_stop(process, result, XXEMUL_STATUS_INVALID_ARGUMENT, "native bridge or loader reentry");
    if (process->native_call_failure) return win_native_stop(process, result, process->native_call_failure, "previous native invocation did not complete");
    if (process->dll_depth || process->dll_pending || process->startup_pending)
        return win_native_stop(process, result, XXEMUL_STATUS_INVALID_ARGUMENT, "native bridge or loader reentry");
    if (emulator->halted || process->process_terminated || !process->threads[process->thread_current].active)
        return win_native_stop(process, result, XXEMUL_STATUS_HALTED, "native process or caller thread has terminated");
    owner = process->thread_current;
    top = emulator->x86.gpr[XXEMUL_X86_RSP];
    if ((width == 4u && (top & 3u)) || top < stack_bytes + 0x40u) return win_native_stop(process, result, XXEMUL_STATUS_ADDRESS_FAULT, "invalid native caller stack");
    sp = width == 8u ? ((top - 0x28u - (call->argument_count > 4u ? (call->argument_count - 4u) * 8u : 0u)) & ~UINT64_C(0xf)) - 8u : top - 4u - stack_bytes;
    if (!win_memory_span(process, sp, top - sp)) return win_native_stop(process, result, XXEMUL_STATUS_ADDRESS_FAULT, "native call frame is outside guest memory");
    in_step = emulator->in_step;
    /* Guest memory hooks can call back even during the state capture below.
     * Publish the guard before the first guest read, not just before running. */
    process->native_call_active = 1u;
    if (win_load(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, &teb_error)) process->last_error = (uint32_t)teb_error;
    caller = process->threads[owner];
    win_thread_save(process, &caller);
    result->phase = XXEMUL_WINDOWS_NATIVE_LOAD;
    module = win_find_module(process, call->module, 0);
    if (!module) {
        if (win_loadable_module(process, call->module)) module = win_find_module(process, call->module, 1);
        else module = win_dll_at(process, win_dll_load(process, call->module, 0u));
    }
    (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, process->last_error);
    if (!module) {
        status = XXEMUL_STATUS_IO_ERROR;
        (void)win_copy(result->diagnostic, sizeof(result->diagnostic), "guest native DLL could not be loaded");
        goto done;
    }
    if (module->data_only) {
        status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        (void)win_copy(result->diagnostic, sizeof(result->diagnostic), "guest native DLL was loaded without initialization");
        goto done;
    }
    result->module_base = module->base;
    generation = module->generation;
    result->phase = XXEMUL_WINDOWS_NATIVE_INITIALIZE;
    status = win_native_initialize(process, owner, call->instruction_limit, result, &incomplete);
    if (status != XXEMUL_STATUS_OK) goto done;
    if (!module->live || module->generation != generation || (module->real && !module->initialized)) {
        status = XXEMUL_STATUS_INVALID_IMAGE;
        incomplete = 1;
        (void)win_copy(result->diagnostic, sizeof(result->diagnostic), "guest DLL initialization was rejected");
        goto done;
    }
    result->phase = XXEMUL_WINDOWS_NATIVE_RESOLVE;
    entry = win_native_export(process, module, call->entry);
    if (!entry) {
        process->last_error = 127u;
        (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, 127u);
        status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        (void)win_copy(result->diagnostic, sizeof(result->diagnostic), "guest DLL export was not found");
        goto done;
    }
    /* A forwarded export can load another real dependency. Its initializer
     * must finish before the resolved code executes. */
    status = win_native_initialize(process, owner, call->instruction_limit, result, &incomplete);
    if (status != XXEMUL_STATUS_OK) goto done;
    entry = win_native_export(process, module, call->entry);
    if (!entry || !win_memory_span(process, entry, 1u)) {
        process->last_error = 127u;
        (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, 127u);
        status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        goto done;
    }
    result->entry_address = entry;
    result->phase = XXEMUL_WINDOWS_NATIVE_CALL;
    emulator->x86 = caller.cpu;
    if (!win_store(process, sp, (uint8_t)width, process->runtime_base + WIN_NATIVE_RETURN_OFFSET)) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto done;
    }
    cursor = 4u;
    for (i = 0u; i < call->argument_count; ++i) {
        uint64_t value = call->argument_widths[i] == 4u ? (uint32_t)call->arguments[i] : call->arguments[i];
        if (width == 8u && i < 4u) {
            static const unsigned registers[4] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
            emulator->x86.gpr[registers[i]] = value;
        } else {
            uint64_t address = width == 8u ? sp + 0x28u + (i - 4u) * 8u : sp + cursor;
            if (!win_store(process, address, (uint8_t)(width == 8u ? 8u : call->argument_widths[i]), value)) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
                goto done;
            }
        }
        cursor += call->argument_widths[i];
    }
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
    emulator->x86.ip = entry;
    status = win_native_run(process, owner, call->instruction_limit, result);
    if (status != XXEMUL_STATUS_OK) {
        incomplete = 1;
        goto done;
    }
    expected_sp = width == 8u ? sp + 8u : call->convention == XXEMUL_WINDOWS_NATIVE_CDECL ? sp + 4u : top;
    if (emulator->x86.gpr[XXEMUL_X86_RSP] != expected_sp) {
        status = XXEMUL_STATUS_INVALID_IMAGE;
        incomplete = 1;
        (void)win_copy(result->diagnostic, sizeof(result->diagnostic), "guest native return violated its stack ABI");
        goto done;
    }
    if (call->return_width == 4u) result->value = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    else if (call->return_width == 8u)
        result->value =
            width == 8u ? emulator->x86.gpr[XXEMUL_X86_RAX] : (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX] | (uint64_t)(uint32_t)emulator->x86.gpr[XXEMUL_X86_RDX] << 32u;
    result->phase = XXEMUL_WINDOWS_NATIVE_COMPLETE;
done:
    (void)win_native_stop(process, result, status, NULL);
    /* Leave every guest memory/TLS/LastError effect intact. If a native worker
     * was scheduled at failure, save it before restoring the suspended caller. */
    if (process->thread_current != owner) {
        win_thread_save(process, &process->threads[process->thread_current]);
        process->thread_current = owner;
        win_thread_restore(process, &process->threads[owner]);
    }
    if (win_load(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, &teb_error)) process->last_error = (uint32_t)teb_error;
    else process->last_error = result->last_error;
    result->last_error = process->last_error;
    (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, process->last_error);
    emulator->x86 = caller.cpu;
    memcpy(emulator->x87_raw, caller.x87_raw, sizeof(emulator->x87_raw));
    emulator->x87_tags = caller.x87_tags;
    memcpy(emulator->x87_stack, caller.x87_stack, sizeof(caller.x87_stack));
    memcpy(emulator->x87_int_val, caller.x87_int_val, sizeof(caller.x87_int_val));
    memcpy(emulator->x87_is_int, caller.x87_is_int, sizeof(caller.x87_is_int));
    emulator->x87_depth = caller.x87_depth;
    emulator->x87_top = caller.x87_top;
    emulator->x87_control = caller.x87_control;
    emulator->x87_status = caller.x87_status;
    memcpy(emulator->x86_debug, caller.x86_debug, sizeof(emulator->x86_debug));
    emulator->x86_mxcsr = caller.x86_mxcsr;
    emulator->in_step = in_step;
    process->native_call_active = 0u;
    if (incomplete) process->native_call_failure = status;
    return status;
}

xxemul_status xxemul_windows_post_input(xxemul_windows *process, uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam)
{
    win_gui_object *object;
    uint8_t width, widths[4];
    uint64_t arguments[4];
    xxemul_windows_native_call call;
    xxemul_windows_native_result result;
    if (!process || process->emulator->in_step || process->native_call_active) return XXEMUL_STATUS_INVALID_ARGUMENT;
    object = win_hwnd_at(process, window);
    if (!object || object->destroying || object->owner_id != process->threads[process->thread_current].id) return XXEMUL_STATUS_INVALID_ARGUMENT;
    width = win_word_size(process->emulator);
    widths[0] = width;
    widths[1] = 4u;
    widths[2] = width;
    widths[3] = width;
    arguments[0] = window;
    arguments[1] = message;
    arguments[2] = wparam;
    arguments[3] = lparam;
    memset(&call, 0, sizeof(call));
    call.module = "user32.dll";
    call.entry = "PostMessageA";
    call.arguments = arguments;
    call.argument_widths = widths;
    call.argument_count = 4u;
    call.convention = width == 8u ? XXEMUL_WINDOWS_NATIVE_WIN64 : XXEMUL_WINDOWS_NATIVE_STDCALL;
    call.return_width = 4u;
    call.instruction_limit = 1024u;
    if (xxemul_windows_invoke_native(process, &call, &result) != XXEMUL_STATUS_OK) return result.status;
    return result.value ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
}

#include "xxemul_windows_devices.inc"
#include "xxemul_windows_objects.inc"
