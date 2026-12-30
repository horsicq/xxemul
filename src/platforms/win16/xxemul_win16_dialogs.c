/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_dialogs.h"
#include "xxemul_win16_hooks.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DIALOG_BOX = 87, END_DIALOG = 88, CREATE_DIALOG = 89, IS_DIALOG_MESSAGE = 90, GET_DLG_ITEM = 91,
    SET_DLG_ITEM_TEXT = 92, GET_DLG_ITEM_TEXT = 93, CREATE_DIALOG_INDIRECT = 219,
    DIALOG_BOX_PARAM = 239, DIALOG_BOX_INDIRECT_PARAM = 240, CREATE_DIALOG_PARAM = 241,
    SET_DLG_ITEM_INT = 94, GET_DLG_ITEM_INT = 95, CHECK_RADIO_BUTTON = 96,
    CHECK_DLG_BUTTON = 97, IS_DLG_BUTTON_CHECKED = 98,
    SET_FOCUS = 22, GET_FOCUS = 23, ENABLE_WINDOW = 34, IS_WINDOW_ENABLED = 35,
    GET_WINDOW_TEXT = 36, SET_WINDOW_TEXT = 37, GET_WINDOW_TEXT_LENGTH = 38, GET_CLASS_NAME = 58,
    GET_PARENT = 46, IS_CHILD = 48, SET_ACTIVE_WINDOW = 59, GET_ACTIVE_WINDOW = 60, SET_PARENT = 233, GET_WINDOW = 262,
    GET_WINDOW_PLACEMENT = 370,
    SEND_DLG_ITEM_MESSAGE = 101, SEND_MESSAGE = 111, GET_DLG_CTRL_ID = 277,
    DLG_DIR_LIST_COMBO_BOX = 195, GET_NEXT_DLG_GROUP_ITEM = 227,
    WM_SETFOCUS = 0x0007, WM_KILLFOCUS = 0x0008, WM_COMMAND = 0x0111, WM_INITDIALOG = 0x0110,
    WM_MOUSEMOVE = 0x0200, WM_LBUTTONDOWN = 0x0201, WM_LBUTTONUP = 0x0202, MK_LBUTTON = 0x0001,
    MAX_MODAL_DIALOGS = 8, FIRST_MODAL_HWND = 0x1000, HWND_STRIDE = 0x0100
};

enum {
    CREATE_WINDOW = 41, FIND_WINDOW = 50, REGISTER_CLASS = 57, DEF_WINDOW_PROC = 107, CALL_WINDOW_PROC = 122,
    GET_CLASS_WORD = 129, SET_CLASS_WORD = 130, ENUM_TASK_WINDOWS = 225, GET_TOP_WINDOW = 229, UNREGISTER_CLASS = 403,
    GET_CLASS_INFO = 404, CREATE_WINDOW_EX = 452,
    GET_WINDOW_WORD = 133, SET_WINDOW_WORD = 134, GET_WINDOW_LONG = 135, SET_WINDOW_LONG = 136,
    WNDCLASS_SIZE = 26, WNDCLASS_NAME = 22, WNDCLASS_INSTANCE = 10,
    WM_CREATE = 1, WM_PAINT = 0x000f, WM_ERASEBKGND = 0x0014, WM_NCCREATE = 0x0081, WM_NCHITTEST = 0x0084,
    DESKTOP_WINDOW = 0x0101, CHILD_WINDOW_FIRST = 0x0600, CHILD_WINDOW_LIMIT = 64,
    WINDOW_ANCESTOR_LIMIT = CHILD_WINDOW_LIMIT + 2 * MAX_MODAL_DIALOGS + 2, HWND_BROADCAST = 0xffff
};

enum { GW_HWNDFIRST, GW_HWNDLAST, GW_HWNDNEXT, GW_HWNDPREV, GW_OWNER, GW_CHILD };
enum { GWW_ID = -12 };

enum { WS_TABSTOP = 0x00010000, WS_GROUP = 0x00020000, WS_DISABLED = 0x08000000, WS_VISIBLE = 0x10000000 };

enum {
    WM_GETDLGCODE = 0x0087, WM_KEYDOWN = 0x0100, WM_KEYUP = 0x0101, DM_GETDEFID = 0x0400,
    VK_TAB = 9, VK_RETURN = 13, VK_SHIFT = 16, VK_ESCAPE = 27,
    VK_LEFT = 37, VK_UP = 38, VK_RIGHT = 39, VK_DOWN = 40,
    DLGC_WANTARROWS = 0x0001, DLGC_WANTTAB = 0x0002, DLGC_WANTMESSAGE = 0x0004,
    DLGC_DEFPUSHBUTTON = 0x0010, DLGC_UNDEFPUSHBUTTON = 0x0020, DLGC_RADIOBUTTON = 0x0040,
    DLGC_WANTCHARS = 0x0080, DLGC_STATIC = 0x0100, DLGC_BUTTON = 0x2000,
    BUTTON_CLASS = 0x80, EDIT_CLASS = 0x81, STATIC_CLASS = 0x82,
    BS_PUSHBUTTON = 0, BS_DEFPUSHBUTTON = 1, BS_CHECKBOX = 2, BS_AUTOCHECKBOX = 3, BS_RADIOBUTTON = 4,
    BS_3STATE = 5, BS_AUTO3STATE = 6, BS_AUTORADIOBUTTON = 9,
    IDOK = 1, IDCANCEL = 2, DC_HASDEFID = 0x534b
};

_Static_assert(FIRST_MODAL_HWND + MAX_MODAL_DIALOGS * HWND_STRIDE <= WIN16_TASK_WINDOW_SPAN,
               "Win16 dialog and control handles must fit within one task");
_Static_assert((WIN16_MAX_TASK_DEPTH + 1) * WIN16_TASK_WINDOW_SPAN <= UINT16_MAX,
               "Win16 window handles must fit in a word");

enum {
    LISTBOX_CLASS = 0x83, LBS_NOTIFY = 0x0001, LBS_SORT = 0x0002, LBS_MULTIPLESEL = 0x0008,
    LBS_OWNERDRAW = 0x0030, LBS_HASSTRINGS = 0x0040, LBS_EXTENDEDSEL = 0x0800,
    LBS_NOSEL = 0x4000, LBN_SELCHANGE = 1,
    LB_ADDSTRING = 0x0401, LB_RESETCONTENT = 0x0405, LB_SETSEL = 0x0406,
    LB_SETCURSEL = 0x0407, LB_GETSEL = 0x0408, LB_GETCURSEL = 0x0409,
    LB_GETTEXT = 0x040a, LB_GETTEXTLEN = 0x040b, LB_GETCOUNT = 0x040c, LB_DIR = 0x040e,
    LB_GETSELCOUNT = 0x0411, LB_GETHORIZONTALEXTENT = 0x0414, LB_SETHORIZONTALEXTENT = 0x0415,
    LB_SETCARETINDEX = 0x041f, LB_GETCARETINDEX = 0x0420
};

enum {
    COMBOBOX_CLASS = 0x85, CBS_TYPE = 3, CBS_DROPDOWNLIST = 3,
    CBS_SORT = 0x100, CBS_OWNERDRAW = 0x0030, CBS_HASSTRINGS = 0x0200,
    CB_LIMITTEXT = 0x0401, CB_ADDSTRING = 0x0403, CB_GETCOUNT = 0x0406, CB_GETCURSEL = 0x0407,
    CB_GETLBTEXT = 0x0408, CB_GETLBTEXTLEN = 0x0409, CB_RESETCONTENT = 0x040b, CB_SETCURSEL = 0x040e,
    DDL_DIRECTORY = 0x0010, DDL_DRIVES = 0x4000, DDL_EXCLUSIVE = 0x8000
};

struct win16_listbox_item {
    char *text;
    uint8_t selected;
};

struct win16_listbox {
    struct win16_listbox *next;
    struct win16_listbox_item *items;
    size_t count, capacity, text_bytes;
    unsigned control_index;
    uint16_t selection, caret, horizontal_extent;
};

struct win16_window_creation {
    struct win16_window_creation *previous;
    uint16_t api_ip, api_sp, callback_ds;
    uint16_t message, handle;
    uint32_t result;
    uint8_t hook_started;
};

struct win16_child_window {
    struct win16_child_window *next;
    const struct win16_window_class *window_class;
    uint16_t handle, parent, id, extra_size;
    uint64_t order;
    int32_t x, y, width, height;
    uint32_t procedure, style, extended_style, user_data;
    struct win16_listbox listbox;
    uint8_t standard_listbox;
    uint8_t extra[256];
    char caption[WIN16_DIALOG_TEXT_SIZE];
};

struct win16_scrollbar {
    struct win16_scrollbar *next;
    uint16_t window, bar;
    int16_t minimum, maximum, position;
};

struct win16_window_class {
    struct win16_window_class *next;
    uint16_t atom;
    uint8_t info[WNDCLASS_SIZE];
    char name[256];
};

enum win16_show_focus_stage { SHOW_FOCUS_NONE, SHOW_FOCUS_LOST, SHOW_FOCUS_GAINED };
enum win16_dialog_message_stage { DIALOG_MESSAGE_NONE, DIALOG_MESSAGE_CODE, DIALOG_MESSAGE_DEFAULT,
                                  DIALOG_MESSAGE_FOCUS, DIALOG_MESSAGE_DONE };

struct win16_window_call {
    struct win16_window_call *previous;
    uint16_t api_ip, api_sp, callback_ds;
    uint16_t next_button, erase_dc;
    uint8_t depth;
    uint32_t result;
    enum win16_show_focus_stage show_focus_stage;
    enum win16_dialog_message_stage dialog_message_stage;
    uint16_t focus_previous, focus_next;
    uint32_t show_result;
};

struct win16_resource_dialog {
    struct win16_resource_dialog *previous;
    struct win16_window_destruction destruction;
    char class_name[64];
    uint32_t procedure, class_procedure, style;
    uint16_t handle, owner, api_ip, api_sp, result, callback_ds;
    uint64_t order;
    uint16_t pending_id, pending_handle, pending_notice, pending_focus;
    uint16_t creation_event;
    uint16_t creation_instance;
    uint32_t init_parameter;
    win16_dialog_template *creation_template;
    int32_t x, y, width, height;
    uint8_t callback_active, ended, modeless, visible, enabled, initialized, awaiting, child;
    uint8_t creation_hook_started, caption_height;
    uint8_t extra[12];
    struct {
        uint16_t resource_id, control_count;
        char caption[WIN16_DIALOG_TEXT_SIZE];
    } info;
    xxemul_win16_dialog_control *controls;
    char (*control_class_names)[sizeof(((win16_dialog_control *)0)->class_name)];
    struct win16_listbox *listboxes;
    int16_t scroll_x, scroll_y;
    uint16_t text_limits[255], check_states[255];
    uint32_t control_procedures[255], control_styles[255];
};

static unsigned upper(unsigned c)
{
    return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c;
}

static int name_matches(const char *left, const char *right)
{
    while (*left && upper((uint8_t)*left) == upper((uint8_t)*right)) { ++left; ++right; }
    return !*left && !*right;
}

static struct win16_child_window *child_window(const xxemul_win16 *process, uint16_t handle)
{
    for (struct win16_child_window *window = process->child_windows; window; window = window->next)
        if (window->handle == handle) return window;
    return NULL;
}

static void reset_listbox(struct win16_listbox *list);

static void free_child_window(struct win16_child_window *window)
{
    reset_listbox(&window->listbox);
    free(window);
}

static void release_child_window(xxemul_win16 *process, uint16_t handle)
{
    struct win16_child_window **link = &process->child_windows;
    while (*link && (*link)->handle != handle) link = &(*link)->next;
    if (!*link) return;
    struct win16_child_window *window = *link;
    *link = window->next;
    if (process->window_focus == handle) process->window_focus = 0u;
    win16_clear_window_state_for(process, handle);
    free_child_window(window);
    win16_destroy_owned_windows(process, handle);
}

void win16_destroy_owned_windows(xxemul_win16 *process, uint16_t parent)
{
    for (;;) {
        const struct win16_child_window *child = process->child_windows;
        while (child && child->parent != parent) child = child->next;
        if (!child) break;
        release_child_window(process, child->handle);
    }
}

static uint32_t owned_window_procedure(const xxemul_win16 *process, uint16_t handle)
{
    if (handle && handle == process->window_handle) return process->window_procedure;
    const struct win16_child_window *child = child_window(process, handle);
    return child ? child->procedure : 0u;
}

static const struct win16_window_class *find_window_class(const xxemul_win16 *process, uint16_t instance,
                                                          uint16_t atom, const char *name)
{
    const struct win16_window_class *global = NULL;
    for (const struct win16_window_class *entry = process->window_classes; entry; entry = entry->next) {
        int match = name ? name_matches(entry->name, name) : atom == entry->atom;
        if (!match) continue;
        if (!instance || instance == win16_u16(entry->info + WNDCLASS_INSTANCE)) return entry;
        if (!global && (win16_u16(entry->info) & 0x4000u)) global = entry;
    }
    return global;
}

static const struct win16_window_class *window_class(const xxemul_win16 *process, uint16_t instance, uint32_t name)
{
    const char *string = name >> 16u ? win16_guest_string(process, name, NULL) : NULL;
    return (name >> 16u) && !string ? NULL : find_window_class(process, instance, (uint16_t)name, string);
}

static uint32_t resource_dialog_window_procedure(const struct win16_resource_dialog *dialog)
{
    return dialog->class_procedure ? dialog->class_procedure : dialog->procedure;
}

static uint16_t library_window_instance(const win16_library *library)
{
    return library->data_selector ? library->data_selector : win16_selector(library->first_slot);
}

static int valid_window_class_instance(const xxemul_win16 *process, uint16_t instance)
{
    if (!instance || instance == win16_selector(process->instance_slot)) return 1;
    for (const win16_library *library = process->libraries; library; library = library->next)
        if (library->state != WIN16_LIBRARY_FAILED && instance == library_window_instance(library)) return 1;
    return 0;
}

static uint16_t window_caller_instance(const xxemul_win16 *process, uint32_t stack)
{
    const uint8_t *frame = win16_guest_pointer(process, stack, 4u, 0);
    unsigned caller_slot = frame ? win16_u16(frame + 2u) >> 3u : 0u;
    for (const win16_library *library = process->libraries; library; library = library->next) {
        if (library->state != WIN16_LIBRARY_FAILED && caller_slot >= library->first_slot &&
            caller_slot - library->first_slot < library->segment_count) return library_window_instance(library);
    }
    return win16_selector(process->instance_slot);
}

static xxemul_status window_class_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    if (ordinal == GET_CLASS_INFO) {
        uint32_t name = win16_u32(args + 4u);
        const struct win16_window_class *entry = window_class(process, win16_u16(args + 8u), name);
        if (!entry) return XXEMUL_STATUS_OK;
        uint8_t *target = win16_guest_pointer(process, win16_u32(args), WNDCLASS_SIZE, 1);
        if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
        memcpy(target, entry->info, WNDCLASS_SIZE);
        if (name >> 16u) win16_put32(target + WNDCLASS_NAME, name);
        *value = entry->atom;
        return XXEMUL_STATUS_OK;
    }

    const uint8_t *info = win16_guest_pointer(process, win16_u32(args), WNDCLASS_SIZE, 0);
    if (!info) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t name = win16_u32(info + WNDCLASS_NAME), procedure = win16_u32(info + 2u);
    uint16_t instance = win16_u16(info + WNDCLASS_INSTANCE);
    size_t length;
    const char *string = win16_guest_string(process, name, &length);
    if (!string || !length || length > 255u || !win16_guest_pointer(process, procedure, 1u, 0) ||
        !valid_window_class_instance(process, instance) || window_class(process, instance, name) ||
        process->next_window_class == 256u) return XXEMUL_STATUS_OK;
    struct win16_window_class *entry = malloc(sizeof(*entry));
    if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
    entry->next = process->window_classes;
    entry->atom = (uint16_t)(0xc000u + process->next_window_class++);
    memcpy(entry->info, info, sizeof(entry->info));
    memcpy(entry->name, string, length + 1u);
    process->window_classes = entry;
    *value = entry->atom;
    return XXEMUL_STATUS_OK;
}

void win16_window_classes_destroy(xxemul_win16 *process)
{
    while (process->window_creation) {
        struct win16_window_creation *previous = process->window_creation->previous;
        free(process->window_creation);
        process->window_creation = previous;
    }
    while (process->child_windows) {
        struct win16_child_window *next = process->child_windows->next;
        free_child_window(process->child_windows);
        process->child_windows = next;
    }
    while (process->window_calls) {
        struct win16_window_call *previous = process->window_calls->previous;
        free(process->window_calls);
        process->window_calls = previous;
    }
    while (process->window_classes) {
        struct win16_window_class *next = process->window_classes->next;
        free(process->window_classes);
        process->window_classes = next;
    }
}

static uint16_t window_procedure_data(const xxemul_win16 *process, uint32_t procedure)
{
    unsigned slot = (unsigned)(procedure >> 19u);
    if (slot >= WIN16_FIRST_IMAGE_SLOT && slot < process->first_dynamic_slot)
        return win16_selector(process->instance_slot);
    for (const win16_library *library = process->libraries; library; library = library->next)
        if (library->state != WIN16_LIBRARY_FAILED && slot >= library->first_slot &&
            slot - library->first_slot < library->segment_count) return library->data_selector;
    return 0u;
}

static xxemul_status call_window(xxemul_win16 *process, uint32_t procedure, uint16_t sp,
                                 uint16_t gate, uint16_t handle, uint16_t message,
                                 uint16_t wparam, uint32_t lparam, uint16_t *saved_ds)
{
    xxemul_x86_state *state = &process->cpu->x86;
    if (sp < 14u || !win16_guest_code(process, procedure)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t frame_address = (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | (uint16_t)(sp - 14u);
    uint8_t *frame = win16_guest_pointer(process, frame_address, 14u, 1);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    *saved_ds = state->segment[XXEMUL_X86_DS];
    uint16_t data = owned_window_procedure(process, handle) == procedure ? window_procedure_data(process, procedure) : 0u;
    if (data && !win16_load_register(process, XXEMUL_X86_DS, data)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(procedure >> 16u))) {
        (void)win16_load_register(process, XXEMUL_X86_DS, *saved_ds);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (data) state->gpr[XXEMUL_X86_RAX] = (state->gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | data;
    win16_put16(frame, gate);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    win16_put32(frame + 4u, lparam);
    win16_put16(frame + 8u, wparam);
    win16_put16(frame + 10u, message);
    win16_put16(frame + 12u, handle);
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (uint16_t)(sp - 14u);
    state->ip = (uint16_t)procedure;
    return XXEMUL_STATUS_OK;
}

int win16_finish_window_call(xxemul_win16 *process, uint32_t *value)
{
    const xxemul_x86_state *state = &process->cpu->x86;
    struct win16_window_call *call = process->window_calls;
    if (!call || call->api_ip != state->ip || call->api_sp != (uint16_t)state->gpr[XXEMUL_X86_RSP]) return 0;
    *value = call->result;
    process->window_calls = call->previous;
    free(call);
    return 1;
}

static xxemul_status dispatch_window_call(xxemul_win16 *process, uint32_t procedure, uint16_t handle,
                                         uint16_t message, uint16_t wparam, uint32_t lparam,
                                         uint32_t *value, int *callback)
{
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    if (win16_finish_window_call(process, value)) return XXEMUL_STATUS_OK;
    struct win16_window_call *outer = process->window_calls;
    if (!procedure || (outer && outer->depth >= 16u)) return XXEMUL_STATUS_OK;
    struct win16_window_call *entry = malloc(sizeof(*entry));
    if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
    entry->previous = outer;
    entry->api_ip = (uint16_t)state->ip;
    entry->api_sp = sp;
    entry->next_button = 0u;
    entry->erase_dc = 0u;
    entry->depth = outer ? (uint8_t)(outer->depth + 1u) : 1u;
    entry->show_focus_stage = SHOW_FOCUS_NONE;
    entry->dialog_message_stage = DIALOG_MESSAGE_NONE;
    xxemul_status status = call_window(process, procedure, sp, WIN16_WINDOW_CALL_GATE, handle, message, wparam, lparam,
                                       &entry->callback_ds);
    if (status != XXEMUL_STATUS_OK) {
        free(entry);
        return status;
    }
    process->window_calls = entry;
    *callback = 1;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_window_call_return(xxemul_win16 *process)
{
    xxemul_x86_state *state = &process->cpu->x86;
    struct win16_window_call *entry = process->window_calls;
    if (!entry || (uint16_t)state->gpr[XXEMUL_X86_RSP] != entry->api_sp ||
        !win16_load_register(process, XXEMUL_X86_DS, entry->callback_ds)) return XXEMUL_STATUS_ADDRESS_FAULT;
    entry->result = (uint16_t)state->gpr[XXEMUL_X86_RAX] | (uint32_t)(uint16_t)state->gpr[XXEMUL_X86_RDX] << 16u;
    state->ip = entry->api_ip;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_dispatch_timer(xxemul_win16 *process, const win16_message *message, uint32_t *value, int *callback)
{
    return dispatch_window_call(process, message->lparam, message->hwnd, message->id,
                                message->wparam, message->time, value, callback);
}

static void finish_window_creation(xxemul_win16 *process, struct win16_window_creation *creation,
                                   int accepted, uint32_t *value)
{
    if (accepted) {
        *value = creation->handle;
        if (owned_window_procedure(process, creation->handle) &&
            (creation->handle == process->window_handle ? process->window_visible != 0u :
             win16_resource_window_visible(process, creation->handle)))
            (void)win16_invalidate_rect(process, creation->handle, 0u, 1);
    } else if (creation->handle == process->window_handle) {
        win16_destroy_owned_windows(process, creation->handle);
        win16_clear_window_state_for(process, creation->handle);
        process->window_handle = 0u;
        process->window_visible = 0u;
    } else release_child_window(process, creation->handle);
    process->window_creation = creation->previous;
    free(creation);
}

/* CBT_CREATEWND16 is a far CREATESTRUCT16 pointer followed by a WORD HWND. */
static xxemul_status notify_window_creation(xxemul_win16 *process, uint16_t handle, uint32_t structure,
                                            int initialize, uint32_t *veto, int *callback)
{
    uint16_t offset = (uint16_t)structure;
    if (offset < 6u) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t address = (structure & UINT32_C(0xffff0000)) | (uint16_t)(offset - 6u);
    uint8_t *cbt = win16_guest_pointer(process, address, 6u, 1);
    if (!cbt) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (initialize) {
        win16_put32(cbt, structure);
        win16_put16(cbt + 4u, 0u);
    }
    return win16_cbt_hook(process, WIN16_HCBT_CREATEWND, handle, address, offset - 6u, veto, callback);
}

static xxemul_status begin_window_creation(xxemul_win16 *process, struct win16_window_creation *creation,
                                           uint32_t structure, uint32_t *value, int *callback)
{
    uint32_t veto = 0u;
    if (creation->hook_started || win16_has_cbt_hooks(process)) {
        int initialize = !creation->hook_started;
        creation->hook_started = 1u;
        xxemul_status status = notify_window_creation(process, creation->handle, structure, initialize, &veto, callback);
        if (status != XXEMUL_STATUS_OK || *callback) return status;
    }
    const struct win16_child_window *window = child_window(process, creation->handle);
    uint32_t procedure = owned_window_procedure(process, creation->handle);
    if (veto || !procedure) {
        finish_window_creation(process, creation, !veto && window && window->standard_listbox, value);
        return XXEMUL_STATUS_OK;
    }
    creation->message = WM_NCCREATE;
    *callback = 1;
    return call_window(process, procedure, (uint16_t)structure,
                       WIN16_WINDOW_CALLBACK_GATE, creation->handle, WM_NCCREATE, 0u, structure, &creation->callback_ds);
}

static xxemul_status create_window(xxemul_win16 *process, uint16_t api, const uint8_t *args, uint32_t *value, int *callback)
{
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP], ss = state->segment[XXEMUL_X86_SS];
    if (sp < 48u) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t structure_address = (uint32_t)ss << 16u | (uint16_t)(sp - 34u);
    struct win16_window_creation *creation = process->window_creation;
    if (creation && creation->api_sp == sp && creation->api_ip == state->ip) {
        if (!creation->message) return begin_window_creation(process, creation, structure_address, value, callback);
        uint32_t procedure = owned_window_procedure(process, creation->handle);
        if (procedure && creation->message == WM_NCCREATE && creation->result) {
            creation->message = WM_CREATE;
            *callback = 1;
            return call_window(process, procedure, (uint16_t)(sp - 34u),
                               WIN16_WINDOW_CALLBACK_GATE, creation->handle, WM_CREATE, 0, structure_address,
                               &creation->callback_ds);
        }
        finish_window_creation(process, creation, procedure && creation->message == WM_CREATE && creation->result != UINT32_MAX, value);
        return XXEMUL_STATUS_OK;
    }

    uint16_t instance = win16_u16(args + 4u);
    uint16_t parent = win16_u16(args + 8u);
    uint32_t class_address = win16_u32(args + 26u);
    uint16_t class_instance = instance ? instance : window_caller_instance(process, (uint32_t)ss << 16u | sp);
    const struct win16_window_class *entry = window_class(process, class_instance, class_address);
    if (!entry && !instance) entry = window_class(process, 0u, class_address);
    const char *class_name = class_address >> 16u ? win16_guest_string(process, class_address, NULL) : NULL;
    int standard_listbox = !entry && class_name && name_matches(class_name, "LISTBOX");
    if ((!entry && !standard_listbox) || (parent && parent != DESKTOP_WINDOW && parent != process->window_handle &&
                                         !win16_resource_window_exists(process, parent))) return XXEMUL_STATUS_OK;
    uint32_t title_address = win16_u32(args + 22u);
    const char *title = title_address ? win16_guest_string(process, title_address, NULL) : "";
    uint8_t *structure = win16_guest_pointer(process, structure_address, 34u, 1);
    if (!title || !structure) return XXEMUL_STATUS_ADDRESS_FAULT;
    memcpy(structure, args, 30u); /* Pascal arguments already follow CREATESTRUCT16 order. */
    win16_put32(structure + 30u, api == CREATE_WINDOW_EX ? win16_u32(args + 30u) : 0u);
    struct win16_window_creation *new_creation = calloc(1, sizeof(*new_creation));
    if (!new_creation) return XXEMUL_STATUS_OUT_OF_MEMORY;
    uint32_t procedure = entry ? win16_u32(entry->info + 2u) : 0u;
    uint32_t style = win16_u32(args + 18u);
    uint32_t extended_style = win16_u32(structure + 30u);
    uint16_t extra_size = entry ? win16_u16(entry->info + 8u) : 0u;
    int32_t x = win16_u16(args + 16u) == 0x8000u ? 0 : (int16_t)win16_u16(args + 16u);
    int32_t y = win16_u16(args + 14u) == 0x8000u ? 0 : (int16_t)win16_u16(args + 14u);
    int32_t width = win16_u16(args + 12u) == 0x8000u ? 640 : (int16_t)win16_u16(args + 12u);
    int32_t height = win16_u16(args + 10u) == 0x8000u ? 480 : (int16_t)win16_u16(args + 10u);
    if (!standard_listbox && !process->window_handle && (!parent || parent == DESKTOP_WINDOW)) {
        new_creation->handle = process->window_handle = win16_task_window(process, WIN16_MAIN_WINDOW);
        process->window_order = win16_next_window_order(process);
        process->window_class = entry;
        process->window_procedure = procedure;
        process->window_style = style;
        process->window_extended_style = extended_style;
        process->window_user_data = 0;
        process->window_extra_size = extra_size <= sizeof(process->window_extra) ? extra_size : sizeof(process->window_extra);
        memset(process->window_extra, 0, sizeof(process->window_extra));
        process->window_visible = (style & UINT32_C(0x10000000)) != 0u;
        process->window_x = x;
        process->window_y = y;
        process->window_width = width;
        process->window_height = height;
        memset(&process->window, 0, sizeof(process->window));
        snprintf(process->window.caption, sizeof(process->window.caption), "%s", *title ? title : entry->name);
    } else {
        uint16_t handle = win16_task_window(process, CHILD_WINDOW_FIRST);
        uint16_t limit = handle + CHILD_WINDOW_LIMIT;
        while (handle < limit && child_window(process, handle)) ++handle;
        if (handle == limit) {
            free(new_creation);
            return XXEMUL_STATUS_OK;
        }
        struct win16_child_window *window = calloc(1, sizeof(*window));
        if (!window) {
            free(new_creation);
            return XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        new_creation->handle = window->handle = handle;
        window->order = win16_next_window_order(process);
        window->window_class = entry;
        window->standard_listbox = (uint8_t)standard_listbox;
        window->parent = parent;
        if (style & UINT32_C(0x40000000)) window->id = win16_u16(args + 6u);
        window->procedure = procedure;
        window->style = style;
        window->extended_style = extended_style;
        window->extra_size = extra_size <= sizeof(window->extra) ? extra_size : sizeof(window->extra);
        window->x = x;
        window->y = y;
        window->width = width;
        window->height = height;
        snprintf(window->caption, sizeof(window->caption), "%s", *title || standard_listbox ? title : entry->name);
        window->next = process->child_windows;
        process->child_windows = window;
    }
    if (!(style & UINT32_C(0x40000000))) win16_attach_menu(process, new_creation->handle, win16_u16(args + 6u));
    new_creation->previous = creation;
    new_creation->api_ip = (uint16_t)state->ip;
    new_creation->api_sp = sp;
    process->window_creation = new_creation;
    return begin_window_creation(process, new_creation, structure_address, value, callback);
}

xxemul_status win16_window_callback(xxemul_win16 *process)
{
    xxemul_x86_state *state = &process->cpu->x86;
    struct win16_window_creation *creation = process->window_creation;
    if (!creation || (uint16_t)state->gpr[XXEMUL_X86_RSP] != (uint16_t)(creation->api_sp - 34u) ||
        !win16_load_register(process, XXEMUL_X86_DS, creation->callback_ds))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    creation->result = (uint16_t)state->gpr[XXEMUL_X86_RAX] | (uint32_t)(uint16_t)state->gpr[XXEMUL_X86_RDX] << 16u;
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | creation->api_sp;
    state->ip = creation->api_ip;
    return XXEMUL_STATUS_OK;
}

static struct win16_resource_dialog *dialog_by_handle(const xxemul_win16 *process, uint16_t handle);
static int is_child_window(const xxemul_win16 *process, uint16_t ancestor, uint16_t child);
static xxemul_status find_window(const xxemul_win16 *process, const uint8_t *args, uint32_t *value);
static xxemul_status broadcast_registered_message(xxemul_win16 *process, uint16_t id, uint16_t wparam, uint32_t lparam);
static struct win16_resource_dialog *control_by_handle(const xxemul_win16 *process, uint16_t handle, unsigned *index);
static xxemul_status control_message(xxemul_win16 *process, uint16_t handle, uint16_t message,
                                     uint16_t wparam, uint32_t lparam, uint32_t *value, int *handled);

static uint32_t default_window_procedure(xxemul_win16 *process)
{
    uint16_t selector, offset;
    if (!win16_bind_import(process, "USER", "DefWindowProc", DEF_WINDOW_PROC, &selector, &offset)) return 0u;
    return (uint32_t)selector << 16u | offset;
}

xxemul_status win16_dispatch_message(xxemul_win16 *process, uint16_t handle, uint16_t message,
                                    uint16_t wparam, uint32_t lparam, uint32_t *value, int *callback)
{
    unsigned index;
    const struct win16_resource_dialog *owner = control_by_handle(process, handle, &index);
    if (owner && owner->control_procedures[index])
        return dispatch_window_call(process, owner->control_procedures[index], handle, message, wparam, lparam, value, callback);
    int handled;
    xxemul_status status = control_message(process, handle, message, wparam, lparam, value, &handled);
    if (handled || status != XXEMUL_STATUS_OK) return status;
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    uint32_t procedure = dialog ? resource_dialog_window_procedure(dialog) : owned_window_procedure(process, handle);
    return dispatch_window_call(process, procedure, handle, message, wparam, lparam, value, callback);
}

static xxemul_status notify_show_focus(xxemul_win16 *process, uint16_t previous, uint16_t next,
                                      int notify_previous, uint32_t show_result, int *callback)
{
    uint32_t ignored = 0u;
    xxemul_status status = XXEMUL_STATUS_OK;
    enum win16_show_focus_stage stage = SHOW_FOCUS_LOST;
    if (notify_previous && previous)
        status = win16_dispatch_message(process, previous, WM_KILLFOCUS, next, 0u, &ignored, callback);
    if (status == XXEMUL_STATUS_OK && !*callback && next && process->window_focus == next) {
        stage = SHOW_FOCUS_GAINED;
        status = win16_dispatch_message(process, next, WM_SETFOCUS, previous, 0u, &ignored, callback);
    }
    if (*callback) {
        struct win16_window_call *call = process->window_calls;
        call->show_focus_stage = stage;
        call->focus_previous = previous;
        call->focus_next = next;
        call->show_result = show_result;
    }
    return status;
}

xxemul_status win16_show_window(xxemul_win16 *process, uint16_t handle, uint16_t command,
                               uint32_t *value, int *callback)
{
    const xxemul_x86_state *state = &process->cpu->x86;
    struct win16_window_call *call = process->window_calls;
    if (call && call->show_focus_stage != SHOW_FOCUS_NONE && call->api_ip == state->ip &&
        call->api_sp == (uint16_t)state->gpr[XXEMUL_X86_RSP]) {
        enum win16_show_focus_stage stage = call->show_focus_stage;
        uint16_t previous = call->focus_previous, next = call->focus_next;
        *value = call->show_result;
        process->window_calls = call->previous;
        free(call);
        if (stage == SHOW_FOCUS_LOST) return notify_show_focus(process, previous, next, 0, *value, callback);
        return XXEMUL_STATUS_OK;
    }
    if (!handle || handle != process->window_handle) {
        win16_resource_window_show(process, handle, command != 0u, value);
        return XXEMUL_STATUS_OK;
    }

    enum { WS_VISIBLE = 0x10000000, WS_MINIMIZE = 0x20000000, WS_MAXIMIZE = 0x01000000, WS_DISABLED = 0x08000000 };
    *value = process->window_visible;
    if (command == 10u) command = process->show_command == 10u ? 1u : process->show_command;
    if (command > 9u) return XXEMUL_STATUS_OK;
    process->window_visible = command != 0u;
    if (command && !*value) (void)win16_invalidate_rect(process, handle, 0u, 1);
    process->window_style &= ~(uint32_t)WS_VISIBLE;
    if (command) process->window_style |= WS_VISIBLE;
    switch (command) {
        case 2u: case 6u: case 7u:
            process->window_style = (process->window_style & ~(uint32_t)WS_MAXIMIZE) | WS_MINIMIZE;
            break;
        case 3u:
            process->window_style = (process->window_style & ~(uint32_t)WS_MINIMIZE) | WS_MAXIMIZE;
            break;
        case 1u: case 4u: case 9u:
            process->window_style &= ~(uint32_t)(WS_MINIMIZE | WS_MAXIMIZE);
            break;
    }

    uint16_t previous = process->window_focus, next = previous;
    int focused_here = previous == handle || (previous && win16_resource_window_child(process, handle, previous));
    switch (command) {
        case 0u: case 6u:
            if (process->window_active == handle) process->window_active = 0u;
            if (focused_here) next = 0u;
            break;
        case 1u: case 2u: case 3u: case 5u: case 9u:
            if (!(process->window_style & WS_DISABLED)) {
                process->window_active = handle;
                if (!focused_here) next = handle;
            }
            break;
    }
    if (previous == next) return XXEMUL_STATUS_OK;
    process->window_focus = next;
    return notify_show_focus(process, previous, next, 1, *value, callback);
}

static uint16_t get_window(const xxemul_win16 *process, uint16_t handle, uint16_t command);

/* The callback takes (HWND, LPARAM) and returns zero to stop. Each window is one nested guest call. */
static xxemul_status enum_task_windows(xxemul_win16 *process, uint16_t task, const uint8_t *args, uint32_t *value, int *callback)
{
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    struct win16_window_call *entry = process->window_calls;
    uint16_t window;
    if (entry && entry->api_ip == state->ip && entry->api_sp == sp) {
        window = (uint16_t)entry->result ? get_window(process, entry->focus_next, GW_HWNDNEXT) : 0u;
        int stopped = !(uint16_t)entry->result;
        if (!window) {
            process->window_calls = entry->previous;
            free(entry);
            *value = !stopped;
            return XXEMUL_STATUS_OK;
        }
    } else {
        *value = 1u;
        window = !task || task == win16_task_handle(process) ? get_window(process, DESKTOP_WINDOW, GW_CHILD) : 0u;
        if (!window) return XXEMUL_STATUS_OK;
        unsigned depth = entry ? entry->depth + 1u : 1u;
        if (depth > 16u) return XXEMUL_STATUS_OK;
        entry = calloc(1u, sizeof(*entry));
        if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
        entry->previous = process->window_calls;
        entry->api_ip = (uint16_t)state->ip;
        entry->api_sp = sp;
        entry->depth = (uint8_t)depth;
        process->window_calls = entry;
    }
    entry->focus_next = window;
    uint32_t procedure = win16_u32(args + 4u);
    uint8_t *frame = sp >= 10u ? win16_guest_pointer(process, (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | (uint16_t)(sp - 10u), 10u, 1) : NULL;
    entry->callback_ds = state->segment[XXEMUL_X86_DS];
    if (!frame || !win16_guest_code(process, procedure) ||
        !win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(procedure >> 16u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_put16(frame, WIN16_WINDOW_CALL_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    win16_put32(frame + 4u, win16_u32(args));
    win16_put16(frame + 8u, window);
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (uint16_t)(sp - 10u);
    state->ip = (uint16_t)procedure;
    *callback = 1;
    return XXEMUL_STATUS_OK;
}

static void window_word_or_long(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    unsigned size = ordinal >= GET_WINDOW_LONG ? 4u : 2u;
    int setting = ordinal == SET_WINDOW_LONG || ordinal == SET_WINDOW_WORD;
    uint16_t handle = win16_u16(args + (setting ? size + 2u : 2u));
    int index = (int16_t)win16_u16(args + (setting ? size : 0u));
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    struct win16_child_window *window = child_window(process, handle);
    int main_window = handle && handle == process->window_handle;
    uint32_t replacement = setting ? (size == 4u ? win16_u32(args) : win16_u16(args)) : 0u;
    if (index == GWW_ID) {
        uint16_t *id = NULL;
        if (window && (window->style & UINT32_C(0x40000000))) id = &window->id;
        if (!dialog && !window && !main_window) {
            unsigned control_index;
            struct win16_resource_dialog *owner = control_by_handle(process, handle, &control_index);
            if (owner) id = &owner->controls[control_index].id;
        }
        if (id) {
            *value = *id;
            if (setting) *id = (uint16_t)replacement;
        }
        return;
    }
    if (!dialog && !main_window && !window) {
        unsigned control_index;
        struct win16_resource_dialog *owner = control_by_handle(process, handle, &control_index);
        if (index == -4 && size == 4u && (owner || handle == 0x0101u)) {
            uint32_t procedure = owner ? owner->control_procedures[control_index] : 0u;
            *value = procedure ? procedure : default_window_procedure(process);
            if (setting && owner && win16_guest_pointer(process, replacement, 1u, 0))
                owner->control_procedures[control_index] = replacement;
        } else if (index == -16 && size == 4u && owner) {
            uint32_t *style = &owner->control_styles[control_index];
            xxemul_win16_dialog_control *item = &owner->controls[control_index];
            *value = *style;
            if (setting) {
                *style = replacement;
                item->visible = (replacement & UINT32_C(0x10000000)) != 0u;
                item->enabled = (replacement & UINT32_C(0x08000000)) == 0u;
            }
        }
        return;
    }
    if (dialog && index == 4 && size == 4u) {
        *value = dialog->procedure;
        if (setting && win16_guest_code(process, replacement)) dialog->procedure = replacement;
        return;
    }
    if (index >= 0) {
        uint8_t *extra = dialog ? dialog->extra : window ? window->extra : process->window_extra;
        size_t length = dialog ? sizeof(dialog->extra) : window ? window->extra_size : process->window_extra_size;
        if ((size_t)index + size > length) return;
        *value = size == 4u ? win16_u32(extra + index) : win16_u16(extra + index);
        if (setting) {
            if (size == 4u) win16_put32(extra + index, replacement);
            else win16_put16(extra + index, (uint16_t)replacement);
        }
        return;
    }
    if (index == -6 && !setting) *value = dialog ? dialog->creation_instance : win16_selector(process->instance_slot);
    if (size != 4u) return;
    uint32_t *field = NULL;
    if (index == -4) field = dialog ? (dialog->class_procedure ? &dialog->class_procedure : &dialog->procedure) :
        window ? &window->procedure : &process->window_procedure;
    if (window && index == -16) field = &window->style;
    if (window && index == -20) field = &window->extended_style;
    if (window && index == -21) field = &window->user_data;
    if (main_window && index == -16) field = &process->window_style;
    if (main_window && index == -20) field = &process->window_extended_style;
    if (main_window && index == -21) field = &process->window_user_data;
    if (!field) return;
    if (setting && index == -4 && !win16_guest_pointer(process, replacement, 1u, 0)) return;
    *value = *field;
    if (setting) {
        *field = replacement;
        if (main_window && index == -16) process->window_visible = (replacement & UINT32_C(0x10000000)) != 0u;
        if ((main_window || window) && index == -16 && (replacement & ~*value & UINT32_C(0x10000000)))
            (void)win16_invalidate_rect(process, handle, 0u, 1);
    }
}

/* Class words are stored in WNDCLASS16 order. */
static void class_word(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    static const struct { int8_t index; uint8_t offset; } words[] = {
        {-10, 16u}, {-12, 14u}, {-14, 12u}, {-16, 10u}, {-18, 8u}, {-20, 6u}, {-26, 0u}
    };
    enum { GCW_ATOM = -32 };
    int setting = ordinal == SET_CLASS_WORD;
    uint16_t handle = win16_u16(args + (setting ? 4u : 2u));
    int index = (int16_t)win16_u16(args + (setting ? 2u : 0u));
    const struct win16_child_window *window = child_window(process, handle);
    const struct win16_window_class *owner = window ? window->window_class :
        handle && handle == process->window_handle ? process->window_class : NULL;
    if (!owner) return;
    if (index == GCW_ATOM && !setting) *value = owner->atom;
    for (struct win16_window_class *entry = process->window_classes; entry; entry = entry->next) {
        if (entry != owner) continue;
        for (unsigned i = 0u; i < sizeof(words) / sizeof(*words); ++i) {
            if (words[i].index != index) continue;
            *value = win16_u16(entry->info + words[i].offset);
            if (setting) win16_put16(entry->info + words[i].offset, win16_u16(args));
        }
    }
}

static int window_class_used(const xxemul_win16 *process, const struct win16_window_class *entry)
{
    if (process->window_handle && process->window_class == entry) return 1;
    for (const struct win16_child_window *window = process->child_windows; window; window = window->next)
        if (window->window_class == entry) return 1;
    return 0;
}

static void unregister_class(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    const struct win16_window_class *entry = window_class(process, win16_u16(args), win16_u32(args + 2u));
    if (!entry || window_class_used(process, entry)) return;
    struct win16_window_class **link = &process->window_classes;
    while (*link != entry) link = &(*link)->next;
    struct win16_window_class *removed = *link;
    *link = removed->next;
    if (process->window_class == removed) process->window_class = NULL;
    free(removed);
    *value = 1u;
}

xxemul_status win16_window_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *callback)
{
    if (ordinal == GET_CLASS_WORD || ordinal == SET_CLASS_WORD) {
        class_word(process, ordinal, args, value);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == UNREGISTER_CLASS) {
        unregister_class(process, args, value);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_TOP_WINDOW) {
        uint16_t parent = win16_u16(args);
        *value = get_window(process, parent ? parent : DESKTOP_WINDOW, GW_CHILD);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == ENUM_TASK_WINDOWS || ordinal == 54u)
        return enum_task_windows(process, ordinal == ENUM_TASK_WINDOWS ? win16_u16(args + 8u) : 0u, args, value, callback);
    if (ordinal == CREATE_WINDOW || ordinal == CREATE_WINDOW_EX) return create_window(process, ordinal, args, value, callback);
    if (ordinal == FIND_WINDOW) return find_window(process, args, value);
    if (ordinal == CALL_WINDOW_PROC)
        return dispatch_window_call(process, win16_u32(args + 10u), win16_u16(args + 8u), win16_u16(args + 6u),
                                    win16_u16(args + 4u), win16_u32(args), value, callback);
    if (ordinal == SEND_MESSAGE) {
        uint16_t handle = win16_u16(args + 8u), id = win16_u16(args + 6u), wparam = win16_u16(args + 4u);
        uint32_t lparam = win16_u32(args);
        if (handle == HWND_BROADCAST) return broadcast_registered_message(process, id, wparam, lparam);
        return win16_dispatch_message(process, handle, id, wparam, lparam, value, callback);
    }
    if (ordinal >= GET_WINDOW_WORD && ordinal <= SET_WINDOW_LONG) {
        window_word_or_long(process, ordinal, args, value);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == DEF_WINDOW_PROC) {
        uint16_t message = win16_u16(args + 6u);
        int handled;
        xxemul_status status = control_message(process, win16_u16(args + 8u), message,
                                               win16_u16(args + 4u), win16_u32(args), value, &handled);
        if (handled || status != XXEMUL_STATUS_OK) return status;
        if (message == WM_NCCREATE || message == WM_NCHITTEST) *value = 1u;
        else if (message == WM_PAINT || message == WM_ERASEBKGND) {
            win16_window_look look;
            uint16_t handle = win16_u16(args + 8u);
            if (message == WM_PAINT) {
                return win16_default_paint(process, handle, callback);
            }
            if (win16_window_has_procedure(process, handle) && win16_get_window_look(process, handle, &look))
                *value = (uint32_t)win16_erase_background(process, handle, win16_u16(args + 4u), look.background);
        }
        return XXEMUL_STATUS_OK;
    }
    return window_class_api(process, ordinal, args, value);
}

static const char *const standard_control_classes[] = {"Button", "Edit", "Static", "ListBox", "ScrollBar", "ComboBox"};

static uint8_t control_class(const win16_dialog_control *control)
{
    if (control->class_atom) return control->class_atom;
    for (unsigned i = 0; i < sizeof(standard_control_classes) / sizeof(*standard_control_classes); ++i)
        if (name_matches(control->class_name, standard_control_classes[i])) return (uint8_t)(0x80u + i);
    return 0u;
}

static xxemul_win16_dialog_control *item_by_id(const struct win16_resource_dialog *dialog, uint16_t id,
                                               uint16_t *handle)
{
    if (dialog) {
        for (unsigned i = 0; i < dialog->info.control_count; ++i) {
            if (dialog->controls[i].id == id) {
                if (handle) *handle = (uint16_t)(dialog->handle + i + 1u);
                return &dialog->controls[i];
            }
        }
    }
    return NULL;
}

static struct win16_resource_dialog *dialog_by_handle(const xxemul_win16 *process, uint16_t handle)
{
    struct win16_resource_dialog *dialog = process->resource_dialog;
    while (dialog && (dialog->handle != handle || dialog->ended)) dialog = dialog->previous;
    return dialog;
}

static int top_level_window(const xxemul_win16 *process, uint16_t handle)
{
    if (!handle) return 0;
    if (handle == process->window_handle) return !(process->window_style & UINT32_C(0x40000000));
    const struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (dialog) return !dialog->child;
    const struct win16_child_window *window = child_window(process, handle);
    return window && !(window->style & UINT32_C(0x40000000));
}

static xxemul_status broadcast_registered_message(xxemul_win16 *process, uint16_t id, uint16_t wparam, uint32_t lparam)
{
    enum { REGISTERED_MESSAGE_BASE = 0xc000u };
    xxemul_win16 *desktop = process;
    while (desktop->parent_task) desktop = desktop->parent_task;
    if (id < REGISTERED_MESSAGE_BASE || (size_t)(id - REGISTERED_MESSAGE_BASE) >= desktop->registered_window_message_count)
        return XXEMUL_STATUS_OK;

    /* A WinExec child can notify a suspended ancestor. Its own message pump
       dispatches the notification when the scheduler resumes it. */
    for (xxemul_win16 *task = desktop; task; task = task->child ? task->child->win16 : NULL) {
        win16_message message = {task->window_handle, id, wparam, lparam, win16_tick_count(task), 0, 0, 0};
        if (top_level_window(task, message.hwnd) && !win16_messages_defer_broadcast(&task->broadcasts, &message))
            return XXEMUL_STATUS_OUT_OF_MEMORY;
        for (const struct win16_resource_dialog *dialog = task->resource_dialog; dialog; dialog = dialog->previous) {
            if (dialog->ended || dialog->child) continue;
            message.hwnd = dialog->handle;
            if (!win16_messages_defer_broadcast(&task->broadcasts, &message)) return XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        for (const struct win16_child_window *window = task->child_windows; window; window = window->next) {
            if (window->style & UINT32_C(0x40000000)) continue;
            message.hwnd = window->handle;
            if (!win16_messages_defer_broadcast(&task->broadcasts, &message)) return XXEMUL_STATUS_OUT_OF_MEMORY;
        }
    }
    return XXEMUL_STATUS_OK;
}

int win16_window_has_system_menu(const xxemul_win16 *process, uint16_t handle)
{
    if (!handle) return 0;
    const struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    const struct win16_child_window *window = child_window(process, handle);
    const uint32_t style = dialog ? dialog->style : window ? window->style :
        handle == process->window_handle ? process->window_style : 0u;
    return (style & UINT32_C(0x00080000)) != 0u;
}

void win16_release_scrollbars(xxemul_win16 *process, uint16_t window)
{
    struct win16_scrollbar **link = &process->scrollbars;
    while (*link) {
        struct win16_scrollbar *bar = *link;
        if (!window || bar->window == window) {
            *link = bar->next;
            free(bar);
        } else link = &bar->next;
    }
}

xxemul_status win16_scroll_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *result)
{
    enum { SB_HORZ = 0, SB_VERT = 1, SB_CTL = 2, SB_BOTH = 3, SHOW_SCROLL_BAR = 267, SCROLLBAR_CLASS = 0x84 };
    const int range = ordinal == 64u;
    const unsigned window_offset = ordinal == 63u ? 2u : ordinal == SHOW_SCROLL_BAR ? 4u : range ? 8u : 6u;
    const uint16_t window = win16_u16(args + window_offset);
    const uint16_t bar = win16_u16(args + window_offset - 2u);
    *result = 0u;
    if (!window || bar > (ordinal == SHOW_SCROLL_BAR ? SB_BOTH : SB_CTL) ||
        (window != process->window_handle && !win16_resource_window_exists(process, window)))
        return XXEMUL_STATUS_OK;
    if (bar == SB_CTL) {
        unsigned index;
        const struct win16_resource_dialog *dialog = control_by_handle(process, window, &index);
        const struct win16_child_window *child = child_window(process, window);
        if ((!dialog || dialog->controls[index].class_atom != SCROLLBAR_CLASS) &&
            (!child || !child->window_class || !name_matches(child->window_class->name, "ScrollBar")))
            return XXEMUL_STATUS_OK;
    }
    if (ordinal == SHOW_SCROLL_BAR) {
        const int show = win16_u16(args) != 0u;
        if (bar == SB_CTL) {
            uint32_t previous = 0u;
            *result = (uint32_t)win16_resource_window_show(process, window, show, &previous);
        } else {
            struct win16_child_window *child = child_window(process, window);
            struct win16_resource_dialog *dialog = dialog_by_handle(process, window);
            unsigned index;
            struct win16_resource_dialog *owner = control_by_handle(process, window, &index);
            uint32_t *style = child ? &child->style : dialog ? &dialog->style : owner ?
                &owner->control_styles[index] : &process->window_style;
            uint32_t flags = bar == SB_HORZ ? UINT32_C(0x00100000) : bar == SB_VERT ? UINT32_C(0x00200000) : UINT32_C(0x00300000);
            if (show) *style |= flags;
            else *style &= ~flags;
            *result = 1u;
        }
        return XXEMUL_STATUS_OK;
    }
    struct win16_scrollbar *state = process->scrollbars;
    while (state && (state->window != window || state->bar != bar)) state = state->next;
    if (ordinal == 63u) {
        *result = state ? (uint16_t)state->position : 0u;
        return XXEMUL_STATUS_OK;
    }
    if (!state) {
        state = malloc(sizeof(*state));
        if (!state) return XXEMUL_STATUS_OUT_OF_MEMORY;
        *state = (struct win16_scrollbar){process->scrollbars, window, bar, 0, 100, 0};
        process->scrollbars = state;
    }
    const int16_t old_position = state->position;
    int16_t position = (int16_t)win16_u16(args + 2u);
    if (range) {
        int16_t minimum = (int16_t)win16_u16(args + 4u);
        int16_t maximum = position;
        if (maximum < minimum || (int32_t)maximum - minimum > INT16_MAX) minimum = maximum = 0;
        state->minimum = minimum;
        state->maximum = maximum;
        position = old_position;
    } else *result = (uint16_t)old_position;
    if (position < state->minimum) position = state->minimum;
    if (position > state->maximum) position = state->maximum;
    state->position = position;
    if (bar == SB_CTL && win16_u16(args) && (range || position != old_position))
        return win16_invalidate_rect(process, window, 0u, 0);
    return XXEMUL_STATUS_OK;
}

static int matches_window(const char *class_name, uint16_t atom, const char *title,
                          const char *wanted_class, uint16_t wanted_atom, const char *wanted_title)
{
    return (!wanted_class || name_matches(class_name, wanted_class)) && (!wanted_atom || atom == wanted_atom) &&
           (!wanted_title || name_matches(title, wanted_title));
}

static int matches_dialog(const char *class_name, const char *title,
                          const char *wanted_class, uint16_t wanted_atom, const char *wanted_title)
{
    return matches_window(*class_name ? class_name : "#32770", *class_name ? 0u : 32770u, title,
                          wanted_class, wanted_atom, wanted_title);
}

static xxemul_status find_window(const xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    uint32_t title_address = win16_u32(args), class_address = win16_u32(args + 4u);
    const char *title = title_address ? win16_guest_string(process, title_address, NULL) : NULL;
    const char *class_name = class_address >> 16u ? win16_guest_string(process, class_address, NULL) : NULL;
    uint16_t atom = class_address >> 16u ? 0u : (uint16_t)class_address;
    if ((title_address && !title) || ((class_address >> 16u) && !class_name)) return XXEMUL_STATUS_ADDRESS_FAULT;

    for (const xxemul_win16 *task = process; task; task = task->parent_task) {
        for (const struct win16_resource_dialog *dialog = task->resource_dialog; dialog; dialog = dialog->previous) {
            if (!dialog->ended && !dialog->child && matches_dialog(dialog->class_name, dialog->info.caption, class_name, atom, title)) {
                *value = dialog->handle;
                return XXEMUL_STATUS_OK;
            }
        }
        for (const struct win16_child_window *window = task->child_windows; window; window = window->next) {
            const char *name = window->standard_listbox ? "LISTBOX" : window->window_class->name;
            uint16_t class_atom = window->standard_listbox ? 0u : window->window_class->atom;
            if (!(window->style & UINT32_C(0x40000000)) &&
                matches_window(name, class_atom, window->caption, class_name, atom, title)) {
                *value = window->handle;
                return XXEMUL_STATUS_OK;
            }
        }
        if (!top_level_window(task, task->window_handle)) continue;
        const struct win16_window_class *window_class = task->window_class;
        int match = window_class ? matches_window(window_class->name, window_class->atom, task->window.caption, class_name, atom, title)
                                 : matches_dialog(task->window_dialog_class, task->window.caption, class_name, atom, title);
        if (match) {
            *value = task->window_handle;
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_OK;
}

static void reset_listbox(struct win16_listbox *list)
{
    for (size_t i = 0; i < list->count; ++i) free(list->items[i].text);
    free(list->items);
    list->items = NULL;
    list->count = list->capacity = list->text_bytes = 0u;
    list->selection = list->caret = 0u;
}

static void free_dialog(struct win16_resource_dialog *dialog)
{
    free(dialog->creation_template);
    while (dialog->listboxes) {
        struct win16_listbox *list = dialog->listboxes;
        dialog->listboxes = list->next;
        reset_listbox(list);
        free(list);
    }
    free(dialog);
}

static void release_dialog(xxemul_win16 *process, struct win16_resource_dialog **link)
{
    struct win16_resource_dialog *dialog = *link;
    if (process->window_focus >= dialog->handle && process->window_focus <= dialog->handle + dialog->info.control_count)
        process->window_focus = 0;
    for (unsigned index = 0; index <= dialog->info.control_count; ++index)
        win16_clear_window_state_for(process, (uint16_t)(dialog->handle + index));
    *link = dialog->previous;
    free_dialog(dialog);
}

int win16_resource_window_exists(const xxemul_win16 *process, uint16_t handle)
{
    unsigned index;
    return dialog_by_handle(process, handle) || control_by_handle(process, handle, &index) || child_window(process, handle);
}

int win16_resource_window_child(void *context, uint16_t parent, uint16_t target)
{
    return is_child_window(context, parent, target);
}

int win16_resource_window_visible(const xxemul_win16 *process, uint16_t handle)
{
    const struct win16_child_window *window = child_window(process, handle);
    if (window) return (window->style & UINT32_C(0x10000000)) != 0u;
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (dialog) return dialog->visible;
    unsigned index;
    dialog = control_by_handle(process, handle, &index);
    return dialog && dialog->visible && dialog->controls[index].visible;
}

static xxemul_status notify_window_destruction(xxemul_win16 *process, uint16_t handle,
                                              struct win16_window_destruction *destruction,
                                              uint32_t *value, int *callback)
{
    enum { DESTROY_HOOK = 1, DESTROY_CLIENT, DESTROY_NONCLIENT };
    enum { WM_DESTROY = 0x0002, WM_NCDESTROY = 0x0082 };
    const xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP], ss = state->segment[XXEMUL_X86_SS];
    if (!destruction->stage) {
        destruction->sp = sp;
        destruction->ss = ss;
        destruction->stage = DESTROY_HOOK;
    } else if (sp != destruction->sp || ss != destruction->ss) {
        return XXEMUL_STATUS_OK;
    }
    uint32_t ignored = 0u;
    xxemul_status status;
    if (destruction->stage == DESTROY_HOOK) {
        status = win16_cbt_hook(process, WIN16_HCBT_DESTROYWND, handle, 0u, sp, &ignored, callback);
        if (*callback) return status;
        if (status != XXEMUL_STATUS_OK || ignored) {
            destruction->stage = 0u;
            return status;
        }
        destruction->stage = DESTROY_CLIENT;
    }
    if (destruction->stage == DESTROY_CLIENT) {
        status = win16_dispatch_message(process, handle, WM_DESTROY, 0u, 0u, &ignored, callback);
        if (*callback) return status;
        if (status != XXEMUL_STATUS_OK) {
            destruction->stage = 0u;
            return status;
        }
        win16_destroy_owned_windows(process, handle);
        destruction->stage = DESTROY_NONCLIENT;
    }
    status = win16_dispatch_message(process, handle, WM_NCDESTROY, 0u, 0u, &ignored, callback);
    if (*callback) return status;
    destruction->stage = 0u;
    if (status == XXEMUL_STATUS_OK) *value = 1u;
    return status;
}

xxemul_status win16_destroy_window(xxemul_win16 *process, uint16_t handle, uint32_t *value, int *callback)
{
    if (handle && handle == process->window_handle) {
        xxemul_status status = notify_window_destruction(process, handle, &process->window_destruction, value, callback);
        if (status != XXEMUL_STATUS_OK || !*value) return status;
        win16_clear_window_state_for(process, handle);
        process->window_handle = 0u;
        process->window_visible = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (child_window(process, handle)) {
        uint32_t veto = 0u;
        xxemul_status status = win16_cbt_hook(process, WIN16_HCBT_DESTROYWND, handle, 0u,
            (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RSP], &veto, callback);
        if (status != XXEMUL_STATUS_OK || *callback || veto) return status;
        release_child_window(process, handle);
        *value = 1u;
        return XXEMUL_STATUS_OK;
    }
    struct win16_resource_dialog **link = &process->resource_dialog;
    while (*link && (*link)->handle != handle) link = &(*link)->previous;
    struct win16_resource_dialog *dialog = *link;
    if (!dialog || dialog->ended || !dialog->modeless) return XXEMUL_STATUS_OK;
    xxemul_status status = notify_window_destruction(process, handle, &dialog->destruction, value, callback);
    if (status != XXEMUL_STATUS_OK || !*value) return status;
    if (dialog->callback_active || dialog->creation_template) dialog->ended = 1u;
    else release_dialog(process, link);
    return XXEMUL_STATUS_OK;
}

int win16_resource_window_show(xxemul_win16 *process, uint16_t handle, int visible, uint32_t *previous)
{
    struct win16_child_window *window = child_window(process, handle);
    if (window) {
        *previous = (window->style & UINT32_C(0x10000000)) != 0u;
        if (visible) window->style |= UINT32_C(0x10000000);
        else window->style &= ~UINT32_C(0x10000000);
        if (visible && !*previous && window->procedure) (void)win16_invalidate_rect(process, handle, 0u, 1);
        return 1;
    }
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (dialog) {
        *previous = dialog->visible;
        dialog->visible = visible != 0;
        return 1;
    }
    unsigned index;
    dialog = control_by_handle(process, handle, &index);
    if (!dialog) return 0;
    *previous = dialog->controls[index].visible;
    dialog->controls[index].visible = visible != 0;
    return 1;
}

int win16_window_caption_height(uint32_t style)
{
    const uint32_t caption = UINT32_C(0x00c00000);
    return (style & caption) == caption ? 18 : 0;
}

struct win16_geometry {
    uint64_t order;
    int32_t x, y, width, height, caption;
    uint16_t parent;
};

static int local_window_geometry(const xxemul_win16 *process, uint16_t handle, struct win16_geometry *geometry)
{
    if (handle == process->window_handle) {
        *geometry = (struct win16_geometry){process->window_order, process->window_x, process->window_y,
            process->window_width, process->window_height, win16_window_caption_height(process->window_style) + win16_menu_height(process, handle), 0u};
        return 1;
    }
    const struct win16_child_window *child = child_window(process, handle);
    if (child) {
        uint16_t parent = child->style & UINT32_C(0x40000000) ? child->parent : 0u;
        *geometry = (struct win16_geometry){child->order, child->x, child->y, child->width,
            child->height, win16_window_caption_height(child->style) + win16_menu_height(process, handle), parent};
        return 1;
    }
    const struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (dialog) {
        *geometry = (struct win16_geometry){dialog->order, dialog->x, dialog->y, dialog->width,
            dialog->height, dialog->caption_height, dialog->child ? dialog->owner : 0u};
        return 1;
    }
    unsigned index;
    dialog = control_by_handle(process, handle, &index);
    if (!dialog) return 0;
    const xxemul_win16_dialog_control *item = &dialog->controls[index];
    *geometry = (struct win16_geometry){dialog->order + index + 1u, 2 * item->x + dialog->scroll_x, 2 * item->y + dialog->scroll_y,
        2 * item->width, 2 * item->height, 0, dialog->handle};
    return 1;
}

static int window_geometry(const xxemul_win16 *process, uint16_t handle, struct win16_geometry *geometry)
{
    if (!handle) return 0;
    if (handle == DESKTOP_WINDOW) {
        *geometry = (struct win16_geometry){.width = WIN16_SCREEN_WIDTH, .height = WIN16_SCREEN_HEIGHT};
        return 1;
    }
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
        if (!local_window_geometry(task, handle, geometry)) continue;
        uint16_t parent = geometry->parent;
        unsigned depth = 0u;
        while (parent && parent != DESKTOP_WINDOW) {
            struct win16_geometry ancestor;
            if (depth++ == WINDOW_ANCESTOR_LIMIT || !local_window_geometry(task, parent, &ancestor)) return 0;
            geometry->x += ancestor.x;
            geometry->y += ancestor.y + ancestor.caption;
            parent = ancestor.parent;
        }
        return 1;
    }
    return 0;
}

int win16_window_client_origin(const xxemul_win16 *process, uint16_t handle, int32_t origin[2])
{
    struct win16_geometry geometry;
    if (!window_geometry(process, handle, &geometry)) return 0;
    origin[0] = geometry.x;
    origin[1] = geometry.y + geometry.caption;
    return 1;
}

int win16_resource_window_rect(const xxemul_win16 *process, uint16_t handle, int window, int32_t rect[4])
{
    struct win16_geometry geometry;
    if (!window_geometry(process, handle, &geometry)) return 0;
    rect[0] = window ? geometry.x : 0;
    rect[1] = window ? geometry.y : 0;
    rect[2] = rect[0] + geometry.width;
    rect[3] = window ? rect[1] + geometry.height :
              geometry.height > geometry.caption ? geometry.height - geometry.caption : 0;
    return 1;
}

static xxemul_status get_window_placement(xxemul_win16 *process, uint16_t handle, uint32_t address, uint32_t *value)
{
    enum { WINDOWPLACEMENT_SIZE = 22, SHOW_NORMAL = 1, SHOW_MINIMIZED = 2, SHOW_MAXIMIZED = 3 };
    if (!handle || !address) return XXEMUL_STATUS_OK;
    const uint8_t *length = win16_guest_pointer(process, address, 2u, 0);
    if (!length) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (win16_u16(length) != WINDOWPLACEMENT_SIZE) return XXEMUL_STATUS_OK;
    struct win16_geometry geometry = {0};
    const xxemul_win16 *task = win16_first_task(process);
    while (task && !local_window_geometry(task, handle, &geometry)) task = task->child ? task->child->win16 : NULL;
    if (!task) return XXEMUL_STATUS_OK;

    uint8_t *placement = win16_guest_pointer(process, address, WINDOWPLACEMENT_SIZE, 1);
    if (!placement) return XXEMUL_STATUS_ADDRESS_FAULT;
    const struct win16_child_window *window = child_window(task, handle);
    const struct win16_resource_dialog *dialog = dialog_by_handle(task, handle);
    uint32_t style = handle == task->window_handle ? task->window_style : window ? window->style : dialog ? dialog->style : 0u;
    uint16_t show = style & UINT32_C(0x20000000) ? SHOW_MINIMIZED :
                    style & UINT32_C(0x01000000) ? SHOW_MAXIMIZED : SHOW_NORMAL;
    win16_put16(placement + 2u, 0u);
    win16_put16(placement + 4u, show);
    memset(placement + 6u, 0xff, 8u);
    win16_put16(placement + 14u, (uint16_t)geometry.x);
    win16_put16(placement + 16u, (uint16_t)geometry.y);
    win16_put16(placement + 18u, (uint16_t)(geometry.x + geometry.width));
    win16_put16(placement + 20u, (uint16_t)(geometry.y + geometry.height));
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

int win16_bring_to_top(xxemul_win16 *process, uint16_t handle)
{
    if (!handle) return 0;
    struct win16_child_window *window = child_window(process, handle);
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (handle == process->window_handle) process->window_order = win16_next_window_order(process);
    else if (window) window->order = win16_next_window_order(process);
    else if (dialog) dialog->order = win16_next_window_order(process);
    else return 0;
    struct win16_geometry geometry;
    for (unsigned depth = 0; depth < WINDOW_ANCESTOR_LIMIT && local_window_geometry(process, handle, &geometry); ++depth) {
        if (!geometry.parent || geometry.parent == DESKTOP_WINDOW) {
            process->window_active = handle;
            break;
        }
        handle = geometry.parent;
    }
    return 1;
}

void win16_scroll_children(xxemul_win16 *process, uint16_t window, int16_t dx, int16_t dy)
{
    for (struct win16_child_window *child = process->child_windows; child; child = child->next) {
        if (child->parent != window || !(child->style & UINT32_C(0x40000000))) continue;
        child->x = (int16_t)(child->x + dx);
        child->y = (int16_t)(child->y + dy);
    }
    for (struct win16_resource_dialog *d = process->resource_dialog; d; d = d->previous) {
        if (d->child && d->owner == window) {
            d->x = (int16_t)(d->x + dx);
            d->y = (int16_t)(d->y + dy);
        }
        if (d->handle == window) {
            d->scroll_x = (int16_t)(d->scroll_x + dx);
            d->scroll_y = (int16_t)(d->scroll_y + dy);
        }
    }
}

int win16_resource_window_move(xxemul_win16 *process, uint16_t handle, uint16_t flags,
                               int16_t x, int16_t y, int16_t width, int16_t height)
{
    struct win16_child_window *window = child_window(process, handle);
    if (window) {
        int repaint = (!(flags & 1u) && (window->width != width || window->height != height)) ||
                      ((flags & 0x0040u) && !(window->style & UINT32_C(0x10000000)));
        if (flags & 0x0008u) repaint = 0; /* SWP_NOREDRAW */
        if (!(flags & 1u)) { window->width = width; window->height = height; }
        if (!(flags & 2u)) { window->x = x; window->y = y; }
        if (flags & 0x0040u) window->style |= UINT32_C(0x10000000);
        if (flags & 0x0080u) window->style &= ~UINT32_C(0x10000000);
        if (repaint && window->procedure) (void)win16_invalidate_rect(process, handle, 0u, 1);
        return 1;
    }
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (!dialog) return 0;
    if (!(flags & 1u)) { dialog->width = width; dialog->height = height; }
    if (!(flags & 2u)) { dialog->x = x; dialog->y = y; }
    if (flags & 0x0040u) dialog->visible = 1u;
    if (flags & 0x0080u) dialog->visible = 0u;
    return 1;
}

static struct win16_resource_dialog *control_by_handle(const xxemul_win16 *process, uint16_t handle, unsigned *index)
{
    for (struct win16_resource_dialog *dialog = process->resource_dialog; dialog; dialog = dialog->previous) {
        if (!dialog->ended && handle > dialog->handle && handle <= dialog->handle + dialog->info.control_count) {
            *index = handle - dialog->handle - 1u;
            return dialog;
        }
    }
    return NULL;
}

struct win16_window_position {
    uint64_t order;
    uint16_t parent, owner;
};

static struct win16_window_position window_position(uint64_t order, uint16_t link, int child)
{
    uint16_t parent = child && link ? link : DESKTOP_WINDOW;
    uint16_t owner = !child && link != DESKTOP_WINDOW ? link : 0u;
    return (struct win16_window_position){order, parent, owner};
}

static struct win16_window_position lookup_window_position(const xxemul_win16 *process, uint16_t handle)
{
    if (handle && handle != DESKTOP_WINDOW) {
        for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
            if (handle == task->window_handle) return window_position(task->window_order, 0u, 0);
            const struct win16_child_window *window = child_window(task, handle);
            if (window) return window_position(window->order, window->parent, (window->style & UINT32_C(0x40000000)) != 0u);
            const struct win16_resource_dialog *dialog = dialog_by_handle(task, handle);
            if (dialog) return window_position(dialog->order, dialog->owner, dialog->child);
            unsigned index;
            dialog = control_by_handle(task, handle, &index);
            if (dialog) return window_position(dialog->order + index + 1u, dialog->handle, 1);
        }
    }
    return (struct win16_window_position){0};
}

struct win16_window_query {
    uint64_t anchor, order;
    uint16_t parent, result;
    int latest;
};

static void consider_window(struct win16_window_query *query, uint16_t handle, uint16_t parent, uint64_t order)
{
    if (parent != query->parent) return;
    if (query->anchor && (query->latest ? order >= query->anchor : order <= query->anchor)) return;
    if (!query->result || (query->latest ? order > query->order : order < query->order)) {
        query->order = order;
        query->result = handle;
    }
}

static uint16_t query_window_siblings(const xxemul_win16 *process, uint16_t parent, uint16_t command, uint64_t anchor)
{
    /* Top-level windows are inserted at the top. Ordinary and resource children are appended. */
    int latest = parent == DESKTOP_WINDOW;
    if (command == GW_HWNDLAST || command == GW_HWNDPREV) latest = !latest;
    struct win16_window_query query = {.anchor = anchor, .parent = parent, .latest = latest};
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
        if (task->window_handle) consider_window(&query, task->window_handle, DESKTOP_WINDOW, task->window_order);
        for (const struct win16_child_window *window = task->child_windows; window; window = window->next) {
            struct win16_window_position position = window_position(window->order, window->parent, (window->style & UINT32_C(0x40000000)) != 0u);
            consider_window(&query, window->handle, position.parent, position.order);
        }
        for (const struct win16_resource_dialog *dialog = task->resource_dialog; dialog; dialog = dialog->previous) {
            if (dialog->ended) continue;
            struct win16_window_position position = window_position(dialog->order, dialog->owner, dialog->child);
            consider_window(&query, dialog->handle, position.parent, position.order);
            if (dialog->handle == parent) {
                for (unsigned index = 0u; index < dialog->info.control_count; ++index)
                    consider_window(&query, (uint16_t)(dialog->handle + index + 1u), parent, dialog->order + index + 1u);
            }
        }
    }
    return query.result;
}

static uint16_t top_level_owner(const xxemul_win16 *process, uint16_t owner)
{
    struct win16_window_position position = lookup_window_position(process, owner);
    while (position.order) {
        if (position.parent == DESKTOP_WINDOW) return owner;
        owner = position.parent;
        struct win16_window_position parent = lookup_window_position(process, owner);
        if (parent.order >= position.order) break;
        position = parent;
    }
    return 0u;
}

static uint16_t get_window(const xxemul_win16 *process, uint16_t handle, uint16_t command)
{
    if (command > GW_CHILD) return 0u;
    if (handle == DESKTOP_WINDOW)
        return command == GW_CHILD ? query_window_siblings(process, handle, command, 0u) : 0u;
    struct win16_window_position position = lookup_window_position(process, handle);
    if (!position.order) return 0u;
    if (command == GW_OWNER) return top_level_owner(process, position.owner);
    if (command == GW_CHILD) return query_window_siblings(process, handle, command, 0u);
    uint64_t anchor = command == GW_HWNDNEXT || command == GW_HWNDPREV ? position.order : 0u;
    return query_window_siblings(process, position.parent, command, anchor);
}

uint16_t win16_related_window(const xxemul_win16 *process, uint16_t handle, uint16_t command)
{
    return get_window(process, handle, command);
}

int win16_get_window_look(const xxemul_win16 *process, uint16_t handle, win16_window_look *look)
{
    const uint32_t minimized = UINT32_C(0x20000000);
    const struct win16_window_class *entry = NULL;
    uint32_t style = 0u;
    *look = (win16_window_look){0};
    if (handle && handle == process->window_handle) {
        entry = process->window_class;
        style = process->window_style;
        look->visible = process->window_visible;
    } else {
        const struct win16_child_window *child = child_window(process, handle);
        if (!child && !win16_resource_window_exists(process, handle)) return 0;
        if (child) {
            entry = child->window_class;
            style = child->style;
        } else {
            struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
            unsigned index;
            if (dialog) style = dialog->style;
            else if ((dialog = control_by_handle(process, handle, &index)) != NULL && !dialog->controls[index].enabled) style = WS_DISABLED;
            look->background = dialog && handle == dialog->handle ? UINT32_C(0xffffffff) : 0u;
        }
        look->visible = win16_resource_window_visible(process, handle) != 0;
    }
    if (style & minimized) look->visible = 0u;
    look->disabled = (style & WS_DISABLED) != 0u;
    look->caption_height = win16_window_caption_height(style);
    if (entry) {
        look->class_style = win16_u16(entry->info);
        look->cursor = win16_u16(entry->info + 14u);
        look->background = win16_background_argb(process, win16_u16(entry->info + 16u));
    }
    return 1;
}

xxemul_status win16_send_erase(xxemul_win16 *process, uint16_t handle, uint16_t dc, uint32_t *value, int *callback)
{
    xxemul_status status = win16_dispatch_message(process, handle, WM_ERASEBKGND, dc, 0u, value, callback);
    if (status == XXEMUL_STATUS_OK && *callback) process->window_calls->erase_dc = dc;
    return status;
}

int win16_finish_erase(xxemul_win16 *process, uint32_t *value, uint16_t *dc)
{
    uint16_t pending = process->window_calls ? process->window_calls->erase_dc : 0u;
    if (!win16_finish_window_call(process, value)) return 0;
    *dc = pending;
    return 1;
}

int win16_window_has_procedure(const xxemul_win16 *process, uint16_t handle)
{
    return owned_window_procedure(process, handle) != 0u;
}

/* A window paints itself while it and all its parents are visible. */
int win16_window_paints(const xxemul_win16 *process, uint16_t handle)
{
    if (!win16_window_has_procedure(process, handle)) return 0;
    for (unsigned depth = 0u; depth < WINDOW_ANCESTOR_LIMIT; ++depth) {
        win16_window_look look;
        if (!win16_get_window_look(process, handle, &look)) return depth != 0u; /* the parent belongs to another task */
        if (!look.visible) return 0;
        handle = lookup_window_position(process, handle).parent;
        if (!handle || handle == DESKTOP_WINDOW) return 1;
    }
    return 0;
}

xxemul_status win16_update_window(xxemul_win16 *process, uint16_t handle, uint32_t *value, int *callback)
{
    uint32_t ignored = 0u;
    *value = 1u;
    if (win16_finish_window_call(process, &ignored)) return XXEMUL_STATUS_OK;
    if (win16_window_invalid(process, handle) && win16_window_paints(process, handle))
        return dispatch_window_call(process, owned_window_procedure(process, handle), handle, WM_PAINT, 0u, 0u, &ignored, callback);
    *value = (uint32_t)win16_gdi_update_window(process, handle);
    return XXEMUL_STATUS_OK;
}

static int is_child_window(const xxemul_win16 *process, uint16_t ancestor, uint16_t child)
{
    if (!ancestor || ancestor == DESKTOP_WINDOW) return 0;
    struct win16_window_position position = lookup_window_position(process, child);
    for (unsigned depth = 0u; depth < WINDOW_ANCESTOR_LIMIT && position.order && position.parent != DESKTOP_WINDOW; ++depth) {
        if (position.parent == ancestor) return 1;
        position = lookup_window_position(process, position.parent);
    }
    return 0;
}

static uint16_t set_window_parent(xxemul_win16 *process, uint16_t handle, uint16_t parent)
{
    if (!parent) parent = DESKTOP_WINDOW;
    if (!handle || handle == parent || (parent != DESKTOP_WINDOW && parent != process->window_handle &&
        !win16_resource_window_exists(process, parent)) || is_child_window(process, handle, parent)) return 0u;
    struct win16_child_window *window = child_window(process, handle);
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (window && !(window->style & UINT32_C(0x40000000))) return 0u;
    if (!window && (!dialog || !dialog->modeless || !dialog->child)) return 0u;
    uint16_t previous = window ? window->parent : dialog->owner;
    if (!previous) previous = DESKTOP_WINDOW;
    if (previous == parent) return previous;
    struct win16_geometry geometry;
    int32_t origin[2];
    if (!window_geometry(process, handle, &geometry) || !win16_window_client_origin(process, parent, origin)) return 0u;
    if (window) {
        window->parent = parent;
        window->x = geometry.x - origin[0];
        window->y = geometry.y - origin[1];
    } else {
        dialog->owner = parent;
        dialog->x = geometry.x - origin[0];
        dialog->y = geometry.y - origin[1];
    }
    return previous;
}

static char *window_text(xxemul_win16 *process, uint16_t handle, size_t *capacity)
{
    struct win16_child_window *window = child_window(process, handle);
    if (window) {
        *capacity = sizeof(window->caption);
        return window->caption;
    }
    struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
    if (dialog) {
        *capacity = sizeof(dialog->info.caption);
        return dialog->info.caption;
    }
    unsigned index;
    dialog = control_by_handle(process, handle, &index);
    if (dialog) {
        *capacity = dialog->text_limits[index] ? dialog->text_limits[index] + 1u : sizeof(dialog->controls[index].text);
        return dialog->controls[index].text;
    }
    if (!handle || handle != process->window_handle) return NULL;
    *capacity = sizeof(process->window.caption);
    return process->window.caption;
}

static xxemul_status set_window_text(xxemul_win16 *process, uint16_t handle, uint32_t source,
                                    uint32_t *value)
{
    size_t capacity, length = 0;
    char *target = window_text(process, handle, &capacity);
    if (!target) return XXEMUL_STATUS_OK;
    const char *text = source ? win16_guest_string(process, source, &length) : "";
    if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (length >= capacity) length = capacity - 1u;
    memcpy(target, text, length);
    target[length] = 0;
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status copy_window_text(const xxemul_win16 *process, const char *text, uint32_t target,
                                     uint16_t capacity, uint32_t *value)
{
    if (!text || !capacity) return XXEMUL_STATUS_OK;
    uint8_t *output = win16_guest_pointer(process, target, capacity, 1);
    if (!output) return XXEMUL_STATUS_ADDRESS_FAULT;
    size_t length = strlen(text);
    if (length >= capacity) length = capacity - 1u;
    memcpy(output, text, length);
    output[length] = 0;
    *value = (uint32_t)length;
    return XXEMUL_STATUS_OK;
}

static xxemul_status get_window_text(xxemul_win16 *process, uint16_t handle, uint32_t target, uint16_t capacity,
                                    uint32_t *value)
{
    size_t length;
    return copy_window_text(process, window_text(process, handle, &length), target, capacity, value);
}

static const char *get_class_name(const xxemul_win16 *process, uint16_t handle)
{
    if (!handle) return NULL;
    if (handle == DESKTOP_WINDOW) return "#32769";
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
        if (handle == task->window_handle) {
            if (task->window_class) return task->window_class->name;
            return *task->window_dialog_class ? task->window_dialog_class : "#32770";
        }
        const struct win16_child_window *window = child_window(task, handle);
        if (window) return window->standard_listbox ? "ListBox" : window->window_class->name;
        const struct win16_resource_dialog *dialog = dialog_by_handle(task, handle);
        if (dialog) return *dialog->class_name ? dialog->class_name : "#32770";
        unsigned index;
        dialog = control_by_handle(task, handle, &index);
        if (dialog) {
            unsigned atom = dialog->controls[index].class_atom;
            if (atom >= 0x80u && atom - 0x80u < sizeof(standard_control_classes) / sizeof(*standard_control_classes))
                return standard_control_classes[atom - 0x80u];
            const char *name = dialog->control_class_names[index];
            return *name ? name : NULL;
        }
    }
    return NULL;
}

static uint16_t dialog_item_handle(const xxemul_win16 *process, uint16_t parent, uint16_t id)
{
    uint16_t handle;
    if (item_by_id(dialog_by_handle(process, parent), id, &handle)) return handle;
    if (parent) for (const struct win16_child_window *window = process->child_windows; window; window = window->next)
        if (window->parent == parent && window->id == id && (window->style & UINT32_C(0x40000000))) return window->handle;
    return 0u;
}

static xxemul_status dialog_item_int(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    int setting = ordinal == SET_DLG_ITEM_INT;
    uint16_t handle = dialog_item_handle(process, win16_u16(args + (setting ? 6u : 8u)),
                                        win16_u16(args + (setting ? 4u : 6u)));
    size_t capacity;
    char *text = window_text(process, handle, &capacity);
    int signed_value = win16_u16(args) != 0u;
    if (setting) {
        if (!text) return XXEMUL_STATUS_OK;
        uint16_t number = win16_u16(args + 2u);
        snprintf(text, capacity, "%d", signed_value ? (int)(int16_t)number : (int)number);
        *value = 1u;
        return XXEMUL_STATUS_OK;
    }

    uint32_t address = win16_u32(args + 2u);
    uint8_t *translated = address ? win16_guest_pointer(process, address, 2u, 1) : NULL;
    if (address && !translated) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (translated) win16_put16(translated, 0u);
    if (!text) return XXEMUL_STATUS_OK;
    while (isspace((unsigned char)*text)) ++text;
    int negative = signed_value && *text == '-';
    if (negative) ++text;
    if (*text < '0' || *text > '9') return XXEMUL_STATUS_OK;
    uint32_t parsed = 0u, limit = signed_value ? (negative ? 32768u : 32767u) : 65535u;
    do {
        parsed = parsed * 10u + (uint32_t)(*text++ - '0');
        if (parsed > limit) return XXEMUL_STATUS_OK;
    } while (*text >= '0' && *text <= '9');
    if (translated) win16_put16(translated, 1u);
    *value = negative ? (uint16_t)(0u - parsed) : (uint16_t)parsed;
    return XXEMUL_STATUS_OK;
}

static struct win16_listbox *dialog_listbox(const struct win16_resource_dialog *dialog, unsigned index)
{
    for (struct win16_listbox *list = dialog->listboxes; list; list = list->next)
        if (list->control_index == index) return list;
    return NULL;
}

static struct win16_listbox *create_dialog_listbox(struct win16_resource_dialog *dialog, unsigned index)
{
    struct win16_listbox *list = calloc(1, sizeof(*list));
    if (!list) return NULL;
    list->control_index = index;
    list->next = dialog->listboxes;
    dialog->listboxes = list;
    return list;
}

static int listbox_multi(uint32_t style)
{
    return (style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) != 0u;
}

static int listbox_text_order(const char *a, const char *b)
{
    while (*a && upper((uint8_t)*a) == upper((uint8_t)*b)) { ++a; ++b; }
    return (int)upper((uint8_t)*a) - (int)upper((uint8_t)*b);
}

static uint32_t listbox_add_string(struct win16_listbox *list, const char *text, size_t length, int sorted)
{
    const uint32_t no_space = UINT32_MAX - 1u;
    if (list->count == INT16_MAX || length + 1u > WIN16_SEGMENT_SIZE - list->text_bytes) return no_space;
    if (list->count == list->capacity) {
        size_t capacity = list->capacity ? 2u * list->capacity : 8u;
        struct win16_listbox_item *items = realloc(list->items, capacity * sizeof(*items));
        if (!items) return no_space;
        list->items = items;
        list->capacity = capacity;
    }
    char *copy = malloc(length + 1u);
    if (!copy) return no_space;
    memcpy(copy, text, length + 1u);
    size_t index = list->count;
    while (sorted && index && listbox_text_order(list->items[index - 1u].text, text) > 0) --index;
    if (index < list->count) {
        memmove(&list->items[index + 1u], &list->items[index], (list->count - index) * sizeof(*list->items));
        if (list->selection > index) ++list->selection;
        if (list->caret >= index) ++list->caret;
    }
    list->items[index] = (struct win16_listbox_item){copy, 0u};
    ++list->count;
    list->text_bytes += length + 1u;
    return (uint32_t)index;
}

struct directory_list {
    struct win16_listbox *list;
    uint16_t flags;
    int files, directories, sorted;
    uint32_t last;
};

static uint16_t add_directory_list_entry(void *context, const char *name, uint8_t attributes)
{
    struct directory_list *listing = context;
    int directory = (attributes & DDL_DIRECTORY) != 0u;
    if ((directory ? !listing->directories : !listing->files) || !strcmp(name, ".") || !strcmp(name, "..")) return 0u;
    if (!directory && (listing->flags & DDL_EXCLUSIVE) && !(attributes & listing->flags)) return 0u;
    char row[16];
    snprintf(row, sizeof(row), directory ? "[%s]" : "%s", name);
    listing->last = listbox_add_string(listing->list, row, strlen(row), listing->sorted);
    return listing->last == UINT32_MAX - 1u ? 8u : 0u;
}

static xxemul_status listbox_directory(xxemul_win16 *process, struct win16_listbox *list, uint32_t style,
                                        uint16_t flags, uint32_t address, uint32_t *value)
{
    struct directory_list listing = {
        list, flags, !(flags & DDL_EXCLUSIVE) || (flags & 0x27u), (flags & DDL_DIRECTORY) != 0u,
        (style & LBS_SORT) != 0u, UINT32_MAX
    };
    if (listing.files || listing.directories) {
        const char *pattern = win16_guest_string(process, address, NULL);
        if (!pattern) return XXEMUL_STATUS_ADDRESS_FAULT;
        uint16_t error = win16_find_visit(process, pattern, flags & 0x37u, add_directory_list_entry, &listing);
        if (error && error != 18u) {
            *value = error == 8u ? UINT32_MAX - 1u : UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
    }
    if (flags & DDL_DRIVES) {
        char drive_path[] = "A:\\", row[] = "[-a-]";
        for (unsigned drive = 0u; drive < WIN16_DRIVE_COUNT; ++drive) {
            char absolute[4];
            drive_path[0] = (char)('A' + drive);
            row[2] = (char)('a' + drive);
            if (win16_absolute_path(process, drive_path, absolute, sizeof(absolute))) continue;
            listing.last = listbox_add_string(list, row, sizeof(row) - 1u, listing.sorted);
            if (listing.last == UINT32_MAX - 1u) break;
        }
    }
    *value = listing.last;
    return XXEMUL_STATUS_OK;
}

static xxemul_status listbox_message(xxemul_win16 *process, struct win16_listbox *list, uint32_t style,
                                     uint16_t message, uint16_t wparam, uint32_t lparam, uint32_t *value)
{
    *value = 0u;
    int multiple = listbox_multi(style);
    size_t count = list ? list->count : 0u;
    switch (message) {
        case LB_ADDSTRING: {
            if ((style & LBS_OWNERDRAW) && !(style & LBS_HASSTRINGS)) { *value = UINT32_MAX; break; }
            size_t length;
            const char *text = win16_guest_string(process, lparam, &length);
            if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
            *value = listbox_add_string(list, text, length, (style & LBS_SORT) != 0u);
            break;
        }
        case LB_DIR:
            if ((style & LBS_OWNERDRAW) && !(style & LBS_HASSTRINGS)) { *value = UINT32_MAX; break; }
            return listbox_directory(process, list, style, wparam, lparam, value);
        case LB_RESETCONTENT: if (list) reset_listbox(list); break;
        case LB_SETSEL: {
            uint16_t item = (uint16_t)lparam;
            if (!multiple || (item >= count && item != UINT16_MAX)) { *value = UINT32_MAX; break; }
            if (item != UINT16_MAX) list->items[item].selected = wparam != 0u;
            else for (size_t i = 0; i < count; ++i) list->items[i].selected = wparam != 0u;
            break;
        }
        case LB_SETCURSEL:
            if (multiple || wparam >= count) {
                if (!multiple && list && wparam == UINT16_MAX) list->selection = 0u;
                *value = UINT32_MAX;
            } else {
                list->selection = (uint16_t)(wparam + 1u);
                list->caret = wparam;
                *value = wparam;
            }
            break;
        case LB_GETSEL:
            *value = wparam >= count ? UINT32_MAX : (uint32_t)(multiple ? list->items[wparam].selected : list->selection == wparam + 1u);
            break;
        case LB_GETCURSEL:
            if (multiple) *value = list ? list->caret : 0u;
            else *value = list && list->selection ? (uint32_t)list->selection - 1u : UINT32_MAX;
            break;
        case LB_GETTEXT: case LB_GETTEXTLEN: {
            if (wparam >= count) { *value = UINT32_MAX; break; }
            const char *text = list->items[wparam].text;
            size_t length = strlen(text);
            if (message == LB_GETTEXT) {
                uint8_t *output = win16_guest_pointer(process, lparam, length + 1u, 1);
                if (!output) return XXEMUL_STATUS_ADDRESS_FAULT;
                memcpy(output, text, length + 1u);
            }
            *value = (uint32_t)length;
            break;
        }
        case LB_GETCOUNT: *value = (uint32_t)count; break;
        case LB_GETSELCOUNT:
            if (!multiple) *value = UINT32_MAX;
            else for (size_t i = 0; i < count; ++i) *value += list->items[i].selected;
            break;
        case LB_GETHORIZONTALEXTENT: *value = list ? list->horizontal_extent : 0u; break;
        case LB_SETHORIZONTALEXTENT: list->horizontal_extent = wparam; break;
        case LB_SETCARETINDEX:
            if (wparam >= count || (!multiple && list->selection)) *value = UINT32_MAX;
            else list->caret = wparam;
            break;
        case LB_GETCARETINDEX: *value = list ? list->caret : 0u; break;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status dialog_listbox_message(xxemul_win16 *process, struct win16_resource_dialog *dialog, unsigned index,
                                           uint16_t message, uint16_t wparam, uint32_t lparam, uint32_t *value)
{
    struct win16_listbox *list = dialog_listbox(dialog, index);
    if (!list && (message == LB_ADDSTRING || message == LB_DIR || message == LB_SETHORIZONTALEXTENT)) {
        list = create_dialog_listbox(dialog, index);
        if (!list) { *value = UINT32_MAX - 1u; return XXEMUL_STATUS_OK; }
    }
    return listbox_message(process, list, dialog->control_styles[index], message, wparam, lparam, value);
}

static xxemul_status combobox_message(xxemul_win16 *process, struct win16_resource_dialog *dialog, unsigned index,
                                      uint16_t message, uint16_t wparam, uint32_t lparam, uint32_t *value)
{
    struct win16_listbox *list = dialog_listbox(dialog, index);
    uint32_t style = dialog->control_styles[index];
    xxemul_win16_dialog_control *item = &dialog->controls[index];
    size_t count = list ? list->count : 0u;
    switch (message) {
        case CB_LIMITTEXT:
            if ((style & CBS_TYPE) != CBS_DROPDOWNLIST)
                dialog->text_limits[index] = wparam < sizeof(item->text) ? wparam : sizeof(item->text) - 1u;
            break;
        case CB_ADDSTRING: {
            if ((style & CBS_OWNERDRAW) && !(style & CBS_HASSTRINGS)) { *value = UINT32_MAX; break; }
            size_t length;
            const char *text = win16_guest_string(process, lparam, &length);
            if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!list) list = create_dialog_listbox(dialog, index);
            *value = list ? listbox_add_string(list, text, length, (style & CBS_SORT) != 0u) : UINT32_MAX - 1u;
            break;
        }
        case CB_RESETCONTENT:
            if (list) reset_listbox(list);
            item->text[0] = 0;
            break;
        case CB_GETCOUNT: *value = (uint32_t)count; break;
        case CB_GETCURSEL: *value = list && list->selection ? (uint32_t)list->selection - 1u : UINT32_MAX; break;
        case CB_SETCURSEL:
            if (wparam < count) {
                list->selection = (uint16_t)(wparam + 1u);
                snprintf(item->text, sizeof(item->text), "%s", list->items[wparam].text);
                *value = wparam;
            } else {
                if (list && wparam == UINT16_MAX) { list->selection = 0u; item->text[0] = 0; }
                *value = UINT32_MAX;
            }
            break;
        case CB_GETLBTEXT: case CB_GETLBTEXTLEN:
            return listbox_message(process, list, style, message == CB_GETLBTEXT ? LB_GETTEXT : LB_GETTEXTLEN,
                                   wparam, lparam, value);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status dialog_directory_combo(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    struct win16_resource_dialog *dialog = dialog_by_handle(process, win16_u16(args + 10u));
    if (!dialog) return XXEMUL_STATUS_OK;
    uint16_t combo_id = win16_u16(args + 4u), static_id = win16_u16(args + 2u), flags = win16_u16(args);
    uint32_t address = win16_u32(args + 6u);
    const char *path = address ? win16_guest_string(process, address, NULL) : "";
    if (!path) return XXEMUL_STATUS_ADDRESS_FAULT;
    char absolute[WIN16_PATH_SIZE + 3u], host[4096], wildcard[13] = "*";
    int pattern = strpbrk(path, "*?") != NULL;
    if (pattern) {
        const char *name = path;
        for (const char *p = path; *p; ++p) if (*p == '\\' || *p == '/' || *p == ':') name = p + 1u;
        size_t directory_length = (size_t)(name - path), name_length = strlen(name);
        if (directory_length >= sizeof(absolute) || !name_length || name_length >= sizeof(wildcard)) return XXEMUL_STATUS_OK;
        char directory[sizeof(absolute)];
        memcpy(directory, path, directory_length);
        directory[directory_length] = 0;
        if (win16_absolute_path(process, *directory ? directory : ".", absolute, sizeof(absolute))) return XXEMUL_STATUS_OK;
        for (size_t i = 0u; i <= name_length; ++i) wildcard[i] = (char)upper((uint8_t)name[i]);
    } else if (win16_absolute_path(process, *path ? path : ".", absolute, sizeof(absolute))) return XXEMUL_STATUS_OK;
    if (win16_resolve_path(process, absolute, host, sizeof(host), 2)) return XXEMUL_STATUS_OK;

    size_t wildcard_length = strlen(wildcard);
    uint8_t *output = address ? win16_guest_pointer(process, address, wildcard_length + 1u, 1) : NULL;
    if (address && !output) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t handle = 0u;
    xxemul_win16_dialog_control *item = combo_id ? item_by_id(dialog, combo_id, &handle) : NULL;
    if (item && item->class_atom == COMBOBOX_CLASS) {
        unsigned index = handle - dialog->handle - 1u;
        struct win16_listbox *list = dialog_listbox(dialog, index);
        if (!list) list = create_dialog_listbox(dialog, index);
        if (!list) return XXEMUL_STATUS_OUT_OF_MEMORY;
        reset_listbox(list);
        item->text[0] = 0;
        struct directory_list combo = {list, flags, 1, 0, (dialog->control_styles[index] & CBS_SORT) != 0u, UINT32_MAX};
        size_t dir_length = strlen(absolute);
        char search[sizeof(absolute) + sizeof(wildcard)];
        memcpy(search, absolute, dir_length);
        if (absolute[dir_length - 1u] != '\\') search[dir_length++] = '\\';
        uint16_t error = 0u;
        if (!(flags & DDL_EXCLUSIVE) || !(flags & (DDL_DIRECTORY | DDL_DRIVES))) {
            memcpy(search + dir_length, wildcard, wildcard_length + 1u);
            error = win16_find_visit(process, search, flags & 0x27u, add_directory_list_entry, &combo);
            if (error == 18u) error = 0u;
        }
        if (!error && (flags & DDL_DIRECTORY)) {
            if (absolute[3] && listbox_add_string(list, "[..]", 4u, combo.sorted) == UINT32_MAX - 1u)
                return XXEMUL_STATUS_OUT_OF_MEMORY;
            memcpy(search + dir_length, "*.*", 4u);
            combo.files = 0;
            combo.directories = 1;
            error = win16_find_visit(process, search, DDL_DIRECTORY, add_directory_list_entry, &combo);
            if (error == 18u) error = 0u;
        }
        if (error) return error == 8u ? XXEMUL_STATUS_OUT_OF_MEMORY : XXEMUL_STATUS_OK;
        if (flags & DDL_DRIVES) {
            char drive_path[] = "A:\\", row[] = "[-a-]";
            for (unsigned drive = 0u; drive < WIN16_DRIVE_COUNT; ++drive) {
                char mapped[4];
                drive_path[0] = (char)('A' + drive);
                row[2] = (char)('a' + drive);
                if (!win16_absolute_path(process, drive_path, mapped, sizeof(mapped)) &&
                    listbox_add_string(list, row, sizeof(row) - 1u, combo.sorted) == UINT32_MAX - 1u)
                    return XXEMUL_STATUS_OUT_OF_MEMORY;
            }
        }
    }
    unsigned drive = (unsigned)(absolute[0] - 'A');
    process->current_drive = (uint8_t)drive;
    memcpy(process->cwd[drive], absolute + 3u, strlen(absolute + 3u) + 1u);
    item = static_id ? item_by_id(dialog, static_id, NULL) : NULL;
    if (item) {
        size_t length = strlen(absolute);
        if (length >= sizeof(item->text)) length = sizeof(item->text) - 1u;
        for (size_t i = 0u; i < length; ++i) item->text[i] = (char)tolower((uint8_t)absolute[i]);
        item->text[length] = 0;
    }
    if (output) memcpy(output, wildcard, wildcard_length + 1u);
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status control_message(xxemul_win16 *process, uint16_t handle, uint16_t message,
                                     uint16_t wparam, uint32_t lparam, uint32_t *value, int *handled)
{
    unsigned index;
    struct win16_resource_dialog *dialog = control_by_handle(process, handle, &index);
    struct win16_child_window *window = child_window(process, handle);
    if (window && window->standard_listbox && message >= LB_ADDSTRING) {
        *handled = 1;
        return listbox_message(process, &window->listbox, window->style, message, wparam, lparam, value);
    }
    *handled = dialog != NULL;
    if (!dialog) return XXEMUL_STATUS_OK;
    xxemul_win16_dialog_control *item = &dialog->controls[index];
    if (item->class_atom == LISTBOX_CLASS && message >= LB_ADDSTRING)
        return dialog_listbox_message(process, dialog, index, message, wparam, lparam, value);
    if (item->class_atom == COMBOBOX_CLASS && message >= CB_LIMITTEXT)
        return combobox_message(process, dialog, index, message, wparam, lparam, value);
    switch (message) {
        case WM_GETDLGCODE:
            if (item->class_atom == EDIT_CLASS) *value = DLGC_WANTARROWS | DLGC_WANTCHARS;
            else if (item->class_atom == STATIC_CLASS) *value = DLGC_STATIC;
            else if (item->class_atom == LISTBOX_CLASS) *value = DLGC_WANTARROWS | DLGC_WANTCHARS;
            else if (item->class_atom == BUTTON_CLASS) {
                unsigned type = dialog->control_styles[index] & 15u;
                *value = DLGC_BUTTON;
                if (type == BS_PUSHBUTTON) *value |= DLGC_UNDEFPUSHBUTTON;
                else if (type == BS_DEFPUSHBUTTON) *value |= DLGC_DEFPUSHBUTTON;
                else if (type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON) *value |= DLGC_RADIOBUTTON;
            }
            break;
        case 0x000cu: return set_window_text(process, handle, lparam, value);
        case 0x000du: return get_window_text(process, handle, lparam, wparam, value);
        case 0x000eu: *value = (uint32_t)strlen(item->text); break;
        case 0x0400u: if (item->class_atom == 0x80u) *value = dialog->check_states[index]; break;
        case 0x0401u: if (item->class_atom == 0x80u && wparam <= 2u) dialog->check_states[index] = wparam; break;
        case 0x0415u:
            if (item->class_atom == 0x81u)
                dialog->text_limits[index] = wparam < sizeof(item->text) ? wparam : sizeof(item->text) - 1u;
            break;
    }
    return XXEMUL_STATUS_OK;
}

static struct win16_resource_dialog *visible_dialog(const xxemul *emulator)
{
    const xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    if (!process || process->dialog_pending) return NULL;
    struct win16_resource_dialog *modeless = NULL;
    for (struct win16_resource_dialog *dialog = process->resource_dialog; dialog; dialog = dialog->previous) {
        if (dialog->ended || !dialog->visible) continue;
        if (!dialog->modeless) return dialog->awaiting ? dialog : NULL;
        if (!modeless && dialog->initialized) modeless = dialog;
    }
    return modeless;
}

static int dialog_child(const struct win16_child_window *window, const struct win16_resource_dialog *dialog)
{
    return window->parent == dialog->handle && (window->style & UINT32_C(0x40000000));
}

static const struct win16_child_window *dialog_child_at(const xxemul_win16 *process,
                                                        const struct win16_resource_dialog *dialog, unsigned index)
{
    unsigned count = 0u;
    for (const struct win16_child_window *window = process->child_windows; window; window = window->next)
        if (dialog_child(window, dialog)) ++count;
    if (index >= count) return NULL;
    index = count - 1u - index;
    for (const struct win16_child_window *window = process->child_windows; window; window = window->next)
        if (dialog_child(window, dialog) && !index--) return window;
    return NULL;
}

int xxemul_win16_get_resource_dialog(const xxemul *emulator, xxemul_win16_resource_dialog *info)
{
    const struct win16_resource_dialog *dialog = visible_dialog(emulator);
    if (!dialog || !info) return 0;
    info->resource_id = dialog->info.resource_id;
    info->control_count = dialog->info.control_count;
    snprintf(info->caption, sizeof(info->caption), "%.*s", (int)sizeof(info->caption) - 1, dialog->info.caption);
    const xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    for (const struct win16_child_window *window = process->child_windows; window; window = window->next)
        if (dialog_child(window, dialog)) ++info->control_count;
    return 1;
}

int xxemul_win16_get_dialog_control(const xxemul *emulator, uint16_t index, xxemul_win16_dialog_control *control)
{
    const struct win16_resource_dialog *dialog = visible_dialog(emulator);
    if (!dialog || !control) return 0;
    if (index < dialog->info.control_count) {
        *control = dialog->controls[index];
        return 1;
    }
    const struct win16_child_window *window = dialog_child_at(xxemul_win16_focused_task(emulator), dialog,
                                                            index - dialog->info.control_count);
    if (!window) return 0;
    memset(control, 0, sizeof(*control));
    control->id = window->id;
    control->class_atom = window->standard_listbox ? LISTBOX_CLASS : XXEMUL_WIN16_CUSTOM_CONTROL;
    control->visible = (window->style & WS_VISIBLE) != 0u;
    control->enabled = (window->style & WS_DISABLED) == 0u;
    control->x = (int16_t)(window->x / 2);
    control->y = (int16_t)(window->y / 2);
    control->width = (int16_t)((window->width + (window->width > 0)) / 2);
    control->height = (int16_t)((window->height + (window->height > 0)) / 2);
    snprintf(control->text, sizeof(control->text), "%s", window->caption);
    return 1;
}

const uint32_t *xxemul_win16_get_control_pixels(const xxemul *emulator, uint16_t index, unsigned *width, unsigned *height)
{
    const struct win16_resource_dialog *dialog = visible_dialog(emulator);
    if (!dialog || !width || !height) return NULL;
    const xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    uint16_t handle = (uint16_t)(dialog->handle + 1u + index);
    if (index >= dialog->info.control_count) {
        const struct win16_child_window *window = dialog_child_at(process, dialog, index - dialog->info.control_count);
        if (!window) return NULL;
        handle = window->handle;
    }
    return win16_window_pixels(process, handle, width, height);
}

static xxemul_status click_custom_control(xxemul_win16 *process, const struct win16_child_window *window, int32_t x, int32_t y)
{
    if (!window || !window->procedure || !(window->style & WS_VISIBLE) || (window->style & WS_DISABLED) ||
        window->width <= 0 || window->height <= 0) return XXEMUL_STATUS_INVALID_ARGUMENT;
    int32_t origin[2];
    if (!win16_window_client_origin(process, window->handle, origin)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    int32_t height = window->height - win16_window_caption_height(window->style);
    if (x == -1 && y == -1) { x = window->width / 2; y = height / 2; }
    if (x < 0 || y < 0 || x >= window->width || y >= height) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (process->messages.count > WIN16_MESSAGE_QUEUE_CAPACITY - 3u) return XXEMUL_STATUS_OUT_OF_MEMORY;
    win16_message message = {.hwnd = window->handle, .id = WM_MOUSEMOVE, .lparam = (uint32_t)(uint16_t)y << 16u | (uint16_t)x,
        .time = win16_tick_count(process), .x = (int16_t)(origin[0] + x), .y = (int16_t)(origin[1] + y), .mouse_input = 1u};
    win16_messages_post(&process->messages, &message);
    message.id = WM_LBUTTONDOWN;
    message.wparam = MK_LBUTTON;
    win16_messages_post(&process->messages, &message);
    message.id = WM_LBUTTONUP;
    message.wparam = 0u;
    win16_messages_post(&process->messages, &message);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_win16_dialog_click_at(xxemul *emulator, uint16_t index, uint16_t x, uint16_t y)
{
    struct win16_resource_dialog *dialog = visible_dialog(emulator);
    if (!dialog || dialog->pending_handle || dialog->pending_focus || index < dialog->info.control_count)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    const struct win16_child_window *control = dialog_child_at(process, dialog, index - dialog->info.control_count);
    return click_custom_control(process, control, x, y);
}

int xxemul_win16_dialog_check_state(const xxemul *emulator, uint16_t id, uint16_t *state)
{
    const struct win16_resource_dialog *dialog = visible_dialog(emulator);
    uint16_t handle;
    const xxemul_win16_dialog_control *item = item_by_id(dialog, id, &handle);
    if (!state || !item || item->class_atom != BUTTON_CLASS || !item->visible) return 0;
    unsigned index = handle - dialog->handle - 1u;
    unsigned style = dialog->control_styles[index] & 15u;
    if ((style < BS_CHECKBOX || style > BS_AUTO3STATE) && style != BS_AUTORADIOBUTTON) return 0;
    *state = dialog->check_states[index];
    return 1;
}

const char *xxemul_win16_dialog_list_item(const xxemul *emulator, uint16_t id, uint16_t row, int *selected)
{
    const struct win16_resource_dialog *dialog = visible_dialog(emulator);
    uint16_t handle;
    const xxemul_win16_dialog_control *item = item_by_id(dialog, id, &handle);
    if (!selected || !item || item->class_atom != LISTBOX_CLASS || !item->visible) return NULL;
    unsigned index = handle - dialog->handle - 1u;
    const struct win16_listbox *list = dialog_listbox(dialog, index);
    if (!list || row >= list->count) return NULL;
    *selected = listbox_multi(dialog->control_styles[index]) ? list->items[row].selected : list->selection == row + 1u;
    return list->items[row].text;
}

static void apply_auto_button_state(struct win16_resource_dialog *dialog, uint16_t handle)
{
    unsigned index = handle - dialog->handle - 1u;
    unsigned style = dialog->control_styles[index] & 15u;
    if (style == BS_AUTOCHECKBOX) dialog->check_states[index] = !dialog->check_states[index];
    else if (style == BS_AUTO3STATE) dialog->check_states[index] = (uint16_t)((dialog->check_states[index] + 1u) % 3u);
    else if (style == BS_AUTORADIOBUTTON) {
        unsigned first = index;
        while (first && !(dialog->control_styles[first] & WS_GROUP)) --first;
        for (unsigned item = first; item < dialog->info.control_count; ++item) {
            if (item != first && (dialog->control_styles[item] & WS_GROUP)) break;
            if (dialog->controls[item].class_atom == BUTTON_CLASS && (dialog->control_styles[item] & 15u) == BS_AUTORADIOBUTTON)
                dialog->check_states[item] = item == index;
        }
    }
}

xxemul_status xxemul_win16_dialog_click(xxemul *emulator, uint16_t id)
{
    struct win16_resource_dialog *dialog = visible_dialog(emulator);
    if (!dialog || dialog->pending_handle || dialog->pending_focus) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    uint16_t handle = 0u;
    const xxemul_win16_dialog_control *item = item_by_id(dialog, id, &handle);
    if (!item) return click_custom_control(process, child_window(process, dialog_item_handle(process, dialog->handle, id)), -1, -1);
    if (item->class_atom != BUTTON_CLASS || !item->visible || !item->enabled)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (dialog->modeless) {
        /* A modeless dialog receives the Win16 BN_CLICKED notification through its own message loop. */
        win16_message notice = {.hwnd = dialog->handle, .id = WM_COMMAND, .wparam = id, .lparam = handle,
                                .time = win16_tick_count(process)};
        if (!win16_messages_post(&process->messages, &notice)) return XXEMUL_STATUS_OUT_OF_MEMORY;
        apply_auto_button_state(dialog, handle);
        process->window_focus = handle;
        return XXEMUL_STATUS_OK;
    }
    apply_auto_button_state(dialog, handle);
    dialog->pending_id = id;
    dialog->pending_handle = handle;
    dialog->pending_notice = 0u;
    dialog->pending_focus = handle;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_win16_dialog_set_text(xxemul *emulator, uint16_t id, const char *text)
{
    struct win16_resource_dialog *dialog = visible_dialog(emulator);
    uint16_t handle;
    xxemul_win16_dialog_control *item = item_by_id(dialog, id, &handle);
    if (!item || !item->visible || !item->enabled ||
        !text || strlen(text) >= sizeof(item->text)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    unsigned index = handle - dialog->handle - 1u;
    if (item->class_atom != 0x81u &&
        (item->class_atom != COMBOBOX_CLASS || (dialog->control_styles[index] & CBS_TYPE) == CBS_DROPDOWNLIST))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (dialog->text_limits[index] && strlen(text) > dialog->text_limits[index]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memcpy(item->text, text, strlen(text) + 1u);
    if (item->class_atom == COMBOBOX_CLASS) {
        struct win16_listbox *list = dialog_listbox(dialog, index);
        if (list) list->selection = 0u;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_win16_dialog_select(xxemul *emulator, uint16_t id, const char *text)
{
    struct win16_resource_dialog *dialog = visible_dialog(emulator);
    uint16_t handle;
    const xxemul_win16_dialog_control *item = item_by_id(dialog, id, &handle);
    if (!item || item->class_atom != LISTBOX_CLASS || !item->visible || !item->enabled ||
        !text || dialog->pending_handle || dialog->pending_focus) return XXEMUL_STATUS_INVALID_ARGUMENT;

    unsigned index = handle - dialog->handle - 1u;
    uint32_t style = dialog->control_styles[index];
    struct win16_listbox *list = dialog_listbox(dialog, index);
    if (!list || (style & LBS_NOSEL)) return XXEMUL_STATUS_INVALID_ARGUMENT;

    size_t row = list->count;
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i].text, text)) continue;
        if (row != list->count) return XXEMUL_STATUS_INVALID_ARGUMENT;
        row = i;
    }
    if (row == list->count) return XXEMUL_STATUS_INVALID_ARGUMENT;

    int multiple = listbox_multi(style);
    int changed = multiple ? !list->items[row].selected : list->selection != row + 1u;
    int notify = changed && (style & LBS_NOTIFY);
    xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    if (dialog->modeless && notify) {
        /* Modeless controls notify the parent through the guest message loop. */
        win16_message notice = {.hwnd = dialog->handle, .id = WM_COMMAND, .wparam = id,
                                .lparam = (uint32_t)LBN_SELCHANGE << 16u | handle,
                                .time = win16_tick_count(process)};
        if (!win16_messages_post(&process->messages, &notice)) return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    if (multiple) list->items[row].selected = 1u;
    else list->selection = (uint16_t)(row + 1u);
    list->caret = (uint16_t)row;
    if (dialog->modeless) {
        process->window_focus = handle;
    } else {
        if (process->window_focus != handle) dialog->pending_focus = handle;
        if (notify) {
            dialog->pending_id = id;
            dialog->pending_handle = handle;
            dialog->pending_notice = LBN_SELCHANGE;
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status call_dialog(xxemul_win16 *process, struct win16_resource_dialog *dialog,
                                 const struct win16_resource_dialog *recipient,
                                 uint16_t message, uint16_t wparam, uint32_t lparam)
{
    xxemul_status status = call_window(process, resource_dialog_window_procedure(recipient), dialog->api_sp, WIN16_RESOURCE_CALLBACK_GATE,
                                      recipient->handle, message, wparam, lparam, &dialog->callback_ds);
    if (status != XXEMUL_STATUS_OK) return status;
    dialog->callback_active = 1u;
    return XXEMUL_STATUS_OK;
}

static uint32_t dialog_child_procedure(xxemul_win16 *process, uint16_t handle)
{
    unsigned index;
    const struct win16_resource_dialog *owner = control_by_handle(process, handle, &index);
    return owner ? owner->control_procedures[index] : owned_window_procedure(process, handle);
}

static int posted_dialog_owner(void *context, uint16_t active, uint16_t target)
{
    xxemul_win16 *process = context;
    if (is_child_window(process, active, target) && dialog_child_procedure(process, target)) return 1;
    for (const struct win16_resource_dialog *owner = dialog_by_handle(process, active); owner;
         owner = dialog_by_handle(process, owner->owner))
        if (owner->handle == target) return 1;
    return 0;
}

static int modal_input_message(uint16_t message)
{
    return (message >= 0x00a0u && message <= 0x00adu) || (message >= 0x0100u && message <= 0x0109u) ||
           (message >= 0x0200u && message <= 0x020eu);
}

static xxemul_status init_resource_dialog(xxemul_win16 *process, struct win16_resource_dialog **link,
                                          uint32_t *value, int *callback)
{
    struct win16_resource_dialog *dialog = *link;
    const win16_dialog_template *resource = dialog->creation_template;
    while (dialog->creation_event <= resource->count &&
           (dialog->creation_hook_started || win16_has_cbt_hooks(process))) {
        /* Reserve one CREATESTRUCT16 and its strings below the suspended API frame. */
        enum { CREATE_SIZE = 34 };
        const win16_dialog_control *control = dialog->creation_event ? &resource->controls[dialog->creation_event - 1u] : NULL;
        const char *title = control ? control->text : resource->title;
        const char *class_name = control ? control->class_name : resource->class_name;
        const unsigned title_size = (unsigned)strlen(title) + 1u;
        const unsigned class_size = (unsigned)strlen(class_name) + 1u;
        const unsigned storage = (CREATE_SIZE + title_size + class_size + 1u) & ~1u;
        if (dialog->api_sp < storage) return XXEMUL_STATUS_ADDRESS_FAULT;
        const xxemul_x86_state *state = &process->cpu->x86;
        uint32_t address = (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | (uint16_t)(dialog->api_sp - storage);
        if (!dialog->creation_hook_started) {
            uint8_t *create = win16_guest_pointer(process, address, storage, 1);
            if (!create) return XXEMUL_STATUS_ADDRESS_FAULT;
            memset(create, 0, storage);
            memcpy(create + CREATE_SIZE, title, title_size);
            memcpy(create + CREATE_SIZE + title_size, class_name, class_size);
            win16_put16(create + 4u, dialog->creation_instance);
            win16_put16(create + 6u, control ? control->id : resource->menu_id);
            win16_put16(create + 8u, control ? dialog->handle : dialog->owner);
            win16_put16(create + 10u, (uint16_t)(control ? 2 * control->height : dialog->height));
            win16_put16(create + 12u, (uint16_t)(control ? 2 * control->width : dialog->width));
            win16_put16(create + 14u, (uint16_t)(control ? 2 * control->y : dialog->y));
            win16_put16(create + 16u, (uint16_t)(control ? 2 * control->x : dialog->x));
            win16_put32(create + 18u, control ? control->style : resource->style);
            uint32_t title_address = control && control->text_id ? control->text_id : address + CREATE_SIZE;
            uint32_t class_address = *class_name ? address + CREATE_SIZE + title_size :
                                     control ? control->class_atom : 0x8002u;
            win16_put32(create + 22u, title_address);
            win16_put32(create + 26u, class_address);
        }
        uint32_t veto = 0u;
        int initialize = !dialog->creation_hook_started;
        dialog->creation_hook_started = 1u;
        xxemul_status status = notify_window_creation(process, (uint16_t)(dialog->handle + dialog->creation_event),
                                                       address, initialize, &veto, callback);
        if (status != XXEMUL_STATUS_OK || *callback) return status;
        if (veto || dialog->ended) {
            *value = dialog->modeless ? 0u : UINT16_MAX;
            release_dialog(process, link);
            return XXEMUL_STATUS_OK;
        }
        ++dialog->creation_event;
        dialog->creation_hook_started = 0u;
    }
    free(dialog->creation_template);
    dialog->creation_template = NULL;
    if (!resource_dialog_window_procedure(dialog)) {
        dialog->initialized = 1u;
        *value = dialog->handle;
        return XXEMUL_STATUS_OK;
    }
    *callback = 1;
    return call_dialog(process, dialog, dialog, WM_INITDIALOG, 0u, dialog->init_parameter);
}

static xxemul_status open_dialog(xxemul_win16 *process, uint16_t api, const uint8_t *args, uint32_t *value, int *callback)
{
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    struct win16_resource_dialog **link = &process->resource_dialog;
    while (*link && (((*link)->modeless && (*link)->initialized) || (*link)->api_sp != sp || (*link)->api_ip != state->ip))
        link = &(*link)->previous;
    struct win16_resource_dialog *dialog = *link;
    if (dialog) {
        if (dialog->creation_template) return init_resource_dialog(process, link, value, callback);
        if (dialog->ended || dialog->modeless) {
            *value = dialog->modeless ? (dialog->ended ? 0u : dialog->handle) : dialog->result;
            if (dialog->ended) release_dialog(process, link);
            else dialog->initialized = 1u;
            return XXEMUL_STATUS_OK;
        }
        win16_message_filter filter = {dialog->handle, 0u, 0u, posted_dialog_owner, process,
                                        (uint8_t)win16_mouse_hook_active(process)};
        for (;;) {
            win16_message message;
            win16_message_result posted = win16_messages_receive(process, &filter, 0, 0u, &message);
            if (posted == WIN16_MESSAGE_NONE) break;
            if (posted == WIN16_MESSAGE_QUIT) {
                /* The application's outer message loop still needs WM_QUIT. */
                *value = dialog->result;
                release_dialog(process, link);
                return XXEMUL_STATUS_OK;
            }
            uint32_t ignored = 0u;
            xxemul_status status = win16_mouse_hook(process, &message, 1, &ignored, callback);
            if (status != XXEMUL_STATUS_OK || *callback) return status;
            (void)win16_messages_receive(process, &filter, 1, 0u, &message);
            if (ignored) continue;
            const struct win16_resource_dialog *recipient = dialog_by_handle(process, message.hwnd);
            if (recipient) {
                if (recipient != dialog && modal_input_message(message.id)) continue;
                dialog->awaiting = 0u;
                *callback = 1;
                return call_dialog(process, dialog, recipient, message.id, message.wparam, message.lparam);
            }
            uint32_t procedure = dialog_child_procedure(process, message.hwnd);
            if (!procedure) continue;
            status = call_window(process, procedure, dialog->api_sp, WIN16_RESOURCE_CALLBACK_GATE,
                                 message.hwnd, message.id, message.wparam, message.lparam, &dialog->callback_ds);
            if (status != XXEMUL_STATUS_OK) return status;
            dialog->callback_active = 1u;
            dialog->awaiting = 0u;
            *callback = 1;
            return XXEMUL_STATUS_OK;
        }
        if (dialog->pending_focus) {
            uint16_t previous = process->window_focus, focus = dialog->pending_focus;
            dialog->pending_focus = 0u;
            process->window_focus = focus;
            unsigned index;
            if (previous != focus && control_by_handle(process, previous, &index) == dialog &&
                dialog->controls[index].class_atom == LISTBOX_CLASS && dialog->control_procedures[index]) {
                xxemul_status status = call_window(process, dialog->control_procedures[index], dialog->api_sp,
                                                   WIN16_RESOURCE_CALLBACK_GATE, previous, WM_KILLFOCUS, focus, 0u,
                                                   &dialog->callback_ds);
                if (status != XXEMUL_STATUS_OK) return status;
                dialog->callback_active = 1u;
                dialog->awaiting = 0u;
                *callback = 1;
                return XXEMUL_STATUS_OK;
            }
        }
        if (!dialog->pending_handle) {
            const win16_message_filter every_window = {0};
            win16_message paint;
            if (win16_receive_paint(process, &every_window, 1, 0u, &paint)) {
                xxemul_status status = call_window(process, owned_window_procedure(process, paint.hwnd), dialog->api_sp,
                    WIN16_RESOURCE_CALLBACK_GATE, paint.hwnd, paint.id, 0u, 0u, &dialog->callback_ds);
                if (status != XXEMUL_STATUS_OK) return status;
                dialog->callback_active = 1u;
                dialog->awaiting = 0u;
                *callback = 1;
                return XXEMUL_STATUS_OK;
            }
            win16_message timer;
            if (win16_receive_timer(process, &filter, 0, 1, &timer)) {
                const struct win16_resource_dialog *recipient = dialog_by_handle(process, timer.hwnd);
                uint32_t procedure = timer.lparam ? timer.lparam :
                    recipient ? recipient->procedure : dialog_child_procedure(process, timer.hwnd);
                if (procedure) {
                    xxemul_status status = call_window(process, procedure, dialog->api_sp,
                        WIN16_RESOURCE_CALLBACK_GATE, timer.hwnd, timer.id, timer.wparam, timer.lparam ? timer.time : 0u,
                        &dialog->callback_ds);
                    if (status != XXEMUL_STATUS_OK) return status;
                    dialog->callback_active = 1u;
                    dialog->awaiting = 0u;
                    *callback = 1;
                    return XXEMUL_STATUS_OK;
                }
            }
            dialog->awaiting = 1u;
            return XXEMUL_STATUS_INPUT_REQUIRED;
        }
        uint16_t id = dialog->pending_id;
        uint32_t command = ((uint32_t)dialog->pending_notice << 16u) | dialog->pending_handle;
        dialog->pending_handle = 0;
        dialog->pending_notice = 0u;
        dialog->awaiting = 0u;
        *callback = 1;
        return call_dialog(process, dialog, dialog, WM_COMMAND, id, command);
    }

    int modeless = api == CREATE_DIALOG || api == CREATE_DIALOG_PARAM || api == CREATE_DIALOG_INDIRECT;
    int has_parameter = api != DIALOG_BOX && api != CREATE_DIALOG && api != CREATE_DIALOG_INDIRECT;
    uint32_t init = has_parameter ? win16_u32(args) : 0u;
    if (has_parameter) args += 4u;
    int indirect = api == DIALOG_BOX_INDIRECT_PARAM || api == CREATE_DIALOG_INDIRECT;
    int template_pointer = api == CREATE_DIALOG_INDIRECT;
    uint32_t procedure = win16_u32(args), name = indirect ? 0u : win16_u32(args + 6u);
    uint16_t owner = win16_u16(args + 4u), instance = win16_u16(args + (api == DIALOG_BOX_INDIRECT_PARAM ? 8u : 10u));
    uint16_t app_instance = win16_selector(process->instance_slot);
    uint16_t first_dialog = win16_task_window(process, FIRST_MODAL_HWND);
    unsigned occupied = 0, index = 0;
    for (struct win16_resource_dialog *entry = process->resource_dialog; entry; entry = entry->previous)
        occupied |= 1u << ((entry->handle - first_dialog) / HWND_STRIDE);
    while (index < MAX_MODAL_DIALOGS && (occupied & (1u << index))) ++index;
    *value = modeless ? 0u : UINT16_MAX;
    if ((!modeless && !procedure) || index == MAX_MODAL_DIALOGS || !valid_window_class_instance(process, instance) ||
        (owner && owner != DESKTOP_WINDOW && owner != process->window_handle &&
         !win16_resource_window_exists(process, owner))) return XXEMUL_STATUS_OK;
    if (!indirect && (!instance || instance == app_instance) && process->resource_status != XXEMUL_STATUS_OK)
        return process->resource_status;
    const win16_resources *resources = indirect ? NULL : win16_module_resources(process, instance ? instance : app_instance);
    win16_dialog_template *resource = malloc(sizeof(*resource));
    if (!resource) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xxemul_status status;
    if (template_pointer) {
        uint32_t address = win16_u32(args + 6u);
        uint32_t extent = win16_guest_segment_size(process, (uint16_t)(address >> 16u));
        uint16_t offset = (uint16_t)address;
        const uint8_t *bytes = extent > offset ? win16_guest_pointer(process, address, extent - offset, 0) : NULL;
        status = bytes ? xxemul_win16_parse_dialog(bytes, extent - offset, resource) : XXEMUL_STATUS_INVALID_ARGUMENT;
    } else if (indirect) {
        /* Parse while the caller is suspended. The modal owns the decoded data. */
        size_t length;
        const uint8_t *bytes = win16_global_bytes(process, win16_u16(args + 6u), &length);
        status = bytes ? xxemul_win16_parse_dialog(bytes, length, resource) : XXEMUL_STATUS_INVALID_ARGUMENT;
    } else if (name >> 16u) {
        const char *string = win16_guest_string(process, name, NULL);
        status = string ? xxemul_win16_resources_dialog_named(resources, string, resource)
                        : XXEMUL_STATUS_ADDRESS_FAULT;
    } else status = xxemul_win16_resources_dialog(resources, (uint16_t)name, resource);
    if (status != XXEMUL_STATUS_OK) {
        free(resource);
        return status == XXEMUL_STATUS_INVALID_ARGUMENT || (indirect && status == XXEMUL_STATUS_INVALID_IMAGE) ? XXEMUL_STATUS_OK : status;
    }
    const struct win16_window_class *dialog_class = modeless && *resource->class_name ?
        find_window_class(process, instance, 0u, resource->class_name) : NULL;
    struct win16_resource_dialog *entry = calloc(1, sizeof(*entry) + resource->count *
                                                 (sizeof(*entry->controls) + sizeof(*entry->control_class_names)));
    if (!entry) {
        free(resource);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    entry->previous = process->resource_dialog;
    memcpy(entry->class_name, resource->class_name, sizeof(entry->class_name));
    entry->controls = (xxemul_win16_dialog_control *)(entry + 1);
    entry->control_class_names = (void *)(entry->controls + resource->count);
    entry->handle = (uint16_t)(first_dialog + index * HWND_STRIDE);
    entry->order = win16_next_window_order(process);
    entry->owner = owner;
    entry->procedure = procedure;
    entry->class_procedure = dialog_class ? win16_u32(dialog_class->info + 2u) : 0u;
    entry->api_ip = (uint16_t)state->ip;
    entry->api_sp = sp;
    entry->modeless = (uint8_t)modeless;
    entry->style = resource->style;
    entry->visible = !entry->modeless || (resource->style & UINT32_C(0x10000000)) != 0u;
    entry->enabled = (resource->style & UINT32_C(0x08000000)) == 0u;
    entry->child = (resource->style & UINT32_C(0x40000000)) != 0u;
    entry->x = 2 * resource->x;
    entry->y = 2 * resource->y;
    entry->width = 2 * resource->width;
    entry->caption_height = (uint8_t)win16_window_caption_height(resource->style);
    entry->height = 2 * resource->height + entry->caption_height;
    entry->info.resource_id = name >> 16u ? 0u : (uint16_t)name;
    entry->info.control_count = resource->count;
    snprintf(entry->info.caption, sizeof(entry->info.caption), "%s", *resource->title ? resource->title : process->module_name);
    for (unsigned i = 0; i < resource->count; ++i) {
        const win16_dialog_control *control = &resource->controls[i];
        xxemul_win16_dialog_control *item = &entry->controls[i];
        item->id = control->id;
        entry->control_styles[i] = control->style;
        item->class_atom = control_class(control);
        memcpy(entry->control_class_names[i], control->class_name, sizeof(entry->control_class_names[i]));
        item->visible = (control->style & UINT32_C(0x10000000)) != 0u;
        item->enabled = (control->style & UINT32_C(0x08000000)) == 0u;
        item->x = control->x;
        item->y = control->y;
        item->width = control->width;
        item->height = control->height;
        memcpy(item->text, control->text, strlen(control->text) + 1u);
    }
    entry->creation_template = resource;
    entry->creation_instance = instance ? instance : app_instance;
    entry->init_parameter = init;
    process->resource_dialog = entry;
    return init_resource_dialog(process, &process->resource_dialog, value, callback);
}

xxemul_status win16_resource_dialog_callback(xxemul_win16 *process)
{
    xxemul_x86_state *state = &process->cpu->x86;
    struct win16_resource_dialog *dialog = process->resource_dialog;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    while (dialog && (!dialog->callback_active || dialog->api_sp != sp)) dialog = dialog->previous;
    if (!dialog || !win16_load_register(process, XXEMUL_X86_DS, dialog->callback_ds))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    dialog->callback_active = 0u;
    state->ip = dialog->api_ip;
    return XXEMUL_STATUS_OK;
}

static int dialog_api_size(uint16_t ordinal)
{
    switch (ordinal) {
        case DIALOG_BOX: return 12;
        case DIALOG_BOX_PARAM: return 16;
        case END_DIALOG: case GET_DLG_ITEM: return 4;
        case SET_DLG_ITEM_TEXT: return 8;
        case GET_DLG_ITEM_TEXT: return 10;
    }
    return -1;
}

static xxemul_status dialog_button_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                       uint32_t *value, int *callback)
{
    enum { BM_GETCHECK = 0x0400, BM_SETCHECK = 0x0401 };
    int query = ordinal == IS_DLG_BUTTON_CHECKED;
    int radio = ordinal == CHECK_RADIO_BUTTON;
    uint32_t ignored = 0u;
    uint32_t *result = query ? value : &ignored;
    const xxemul_x86_state *state = &process->cpu->x86;
    const struct win16_window_call *call = process->window_calls;
    unsigned index = 0u;
    if (call && call->next_button && call->api_ip == state->ip && call->api_sp == (uint16_t)state->gpr[XXEMUL_X86_RSP]) {
        index = call->next_button;
        /* Retire the completed callback even if it replaced its own procedure or closed the dialog. */
        xxemul_status status = dispatch_window_call(process, 0u, 0u, 0u, 0u, 0u, result, callback);
        if (status != XXEMUL_STATUS_OK || !radio) return status;
    }

    struct win16_resource_dialog *dialog = dialog_by_handle(process, win16_u16(args + (radio ? 6u : query ? 2u : 4u)));
    if (!dialog) return XXEMUL_STATUS_OK;
    if (!radio) {
        uint16_t handle;
        if (!item_by_id(dialog, win16_u16(args + (query ? 0u : 2u)), &handle)) return XXEMUL_STATUS_OK;
        xxemul_status status = win16_dispatch_message(process, handle, query ? BM_GETCHECK : BM_SETCHECK,
                                                      query ? 0u : win16_u16(args), 0u, result, callback);
        if (*callback) process->window_calls->next_button = 1u;
        return status;
    }

    int16_t first = (int16_t)win16_u16(args + 4u), last = (int16_t)win16_u16(args + 2u);
    uint16_t checked = win16_u16(args);
    for (; index < dialog->info.control_count; ++index) {
        const xxemul_win16_dialog_control *item = &dialog->controls[index];
        int16_t id = (int16_t)item->id;
        if (item->class_atom != BUTTON_CLASS || id < first || id > last) continue;
        uint16_t handle = (uint16_t)(dialog->handle + 1u + index);
        xxemul_status status = win16_dispatch_message(process, handle, BM_SETCHECK, item->id == checked, 0u, &ignored, callback);
        if (*callback) process->window_calls->next_button = (uint16_t)(index + 1u);
        if (status != XXEMUL_STATUS_OK || *callback) return status;
    }
    return XXEMUL_STATUS_OK;
}

static uint32_t dialog_child_style(const xxemul_win16 *process, uint16_t handle)
{
    unsigned index;
    const struct win16_resource_dialog *owner = control_by_handle(process, handle, &index);
    if (owner) {
        uint32_t style = owner->control_styles[index] & ~(uint32_t)(WS_VISIBLE | WS_DISABLED);
        if (owner->controls[index].visible) style |= WS_VISIBLE;
        if (!owner->controls[index].enabled) style |= WS_DISABLED;
        return style;
    }
    const struct win16_child_window *window = child_window(process, handle);
    return window ? window->style : 0u;
}

static int dialog_item_available(uint32_t style)
{
    return (style & (WS_VISIBLE | WS_DISABLED)) == WS_VISIBLE;
}

static uint16_t next_dialog_item(const xxemul_win16 *process, uint16_t parent, uint16_t start, int previous, int group)
{
    if (!parent || parent == DESKTOP_WINDOW) return 0u;
    if (start == parent) start = 0u;
    if (start && lookup_window_position(process, start).parent != parent) return 0u;
    if (!start && previous && group) return 0u;

    uint16_t first = 0u, last = 0u, before = 0u, after = 0u;
    int passed_start = 0;
    for (uint16_t item = get_window(process, parent, GW_CHILD); item; item = get_window(process, item, GW_HWNDNEXT)) {
        uint32_t style = dialog_child_style(process, item);
        if (start && group && (style & WS_GROUP)) {
            if (passed_start) break;
            first = last = before = 0u;
        }
        if (item == start) passed_start = 1;
        if (!dialog_item_available(style) || (!group && !(style & WS_TABSTOP))) continue;
        if (!first) first = item;
        last = item;
        if (!passed_start) before = item;
        else if (item != start && !after) after = item;
    }
    if (!start) return previous ? last : first;
    if (previous) return before ? before : last ? last : start;
    return after ? after : first ? first : start;
}

static xxemul_status dispatch_dialog_message(xxemul_win16 *process, const win16_message *message,
                                              enum win16_dialog_message_stage stage, uint32_t *value, int *callback)
{
    xxemul_status status = message->id == WIN16_WM_TIMER && message->lparam ?
        win16_dispatch_timer(process, message, value, callback) :
        win16_dispatch_message(process, message->hwnd, message->id, message->wparam, message->lparam, value, callback);
    if (*callback) process->window_calls->dialog_message_stage = stage;
    return status;
}

static xxemul_status move_dialog_focus(xxemul_win16 *process, uint16_t previous, uint16_t next,
                                      int notify_previous, int *callback)
{
    xxemul_status status = notify_show_focus(process, previous, next, notify_previous, 1u, callback);
    if (*callback) process->window_calls->dialog_message_stage = DIALOG_MESSAGE_FOCUS;
    return status;
}

static uint16_t dialog_control_id(const xxemul_win16 *process, uint16_t handle)
{
    unsigned index;
    const struct win16_resource_dialog *owner = control_by_handle(process, handle, &index);
    if (owner) return owner->controls[index].id;
    const struct win16_child_window *window = child_window(process, handle);
    return window ? window->id : 0u;
}

static uint16_t dialog_control_from_id(const xxemul_win16 *process, uint16_t parent, uint16_t id)
{
    for (uint16_t item = get_window(process, parent, GW_CHILD); item; item = get_window(process, item, GW_HWNDNEXT))
        if (dialog_control_id(process, item) == id) return item;
    return 0u;
}

static xxemul_status dialog_command(xxemul_win16 *process, uint16_t parent, uint16_t id,
                                    uint16_t control, int *callback)
{
    win16_message message = {parent, WM_COMMAND, id, control, 0u, 0, 0, 0u};
    uint32_t ignored = 0u;
    return dispatch_dialog_message(process, &message, DIALOG_MESSAGE_DONE, &ignored, callback);
}

static xxemul_status dialog_default_command(xxemul_win16 *process, uint16_t parent,
                                            uint32_t result, int *callback)
{
    const struct win16_resource_dialog *dialog = dialog_by_handle(process, parent);
    if (dialog && result) result = win16_u32(dialog->extra);
    uint16_t id = (uint16_t)result;
    if (result >> 16u != DC_HASDEFID) {
        id = IDOK;
        if (dialog) {
            for (unsigned index = 0u; index < dialog->info.control_count; ++index) {
                if (dialog->controls[index].class_atom == BUTTON_CLASS && (dialog->control_styles[index] & 15u) == BS_DEFPUSHBUTTON) {
                    id = dialog->controls[index].id;
                    break;
                }
            }
        }
    }
    uint16_t control = dialog_control_from_id(process, parent, id);
    if (control && (dialog_child_style(process, control) & WS_DISABLED)) return XXEMUL_STATUS_OK;
    return dialog_command(process, parent, id, control, callback);
}

static xxemul_status is_dialog_message(xxemul_win16 *process, const uint8_t *args, uint32_t *value, int *callback)
{
    uint32_t result = 0u;
    enum win16_dialog_message_stage stage = DIALOG_MESSAGE_NONE;
    const xxemul_x86_state *state = &process->cpu->x86;
    const struct win16_window_call *call = process->window_calls;
    if (call && call->api_ip == state->ip && call->api_sp == (uint16_t)state->gpr[XXEMUL_X86_RSP]) {
        stage = call->dialog_message_stage;
        enum win16_show_focus_stage focus_stage = call->show_focus_stage;
        uint16_t previous = focus_stage != SHOW_FOCUS_NONE ? call->focus_previous : 0u;
        uint16_t next = focus_stage != SHOW_FOCUS_NONE ? call->focus_next : 0u;
        xxemul_status status = dispatch_window_call(process, 0u, 0u, 0u, 0u, 0u, &result, callback);
        *value = 1u;
        if (status != XXEMUL_STATUS_OK || stage == DIALOG_MESSAGE_DONE) return status;
        if (stage == DIALOG_MESSAGE_FOCUS) {
            if (focus_stage == SHOW_FOCUS_LOST) return move_dialog_focus(process, previous, next, 0, callback);
            return XXEMUL_STATUS_OK;
        }
    }

    uint16_t parent = win16_u16(args + 4u);
    if (!parent || !lookup_window_position(process, parent).order) return XXEMUL_STATUS_OK;
    if (stage == DIALOG_MESSAGE_DEFAULT) return dialog_default_command(process, parent, result, callback);
    uint32_t address = win16_u32(args);
    if (!address) return XXEMUL_STATUS_OK;
    const uint8_t *source = win16_guest_pointer(process, address, WIN16_MSG16_SIZE, 0);
    if (!source) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_message message;
    win16_message_decode(&message, source);
    if ((message.id == WM_KEYDOWN || message.id == WM_KEYUP) && message.wparam == VK_SHIFT)
        process->dialog_shift_down = message.id == WM_KEYDOWN;
    if (parent != message.hwnd && !is_child_window(process, parent, message.hwnd)) return XXEMUL_STATUS_OK;
    *value = 1u;

    if (message.id == WM_KEYDOWN) {
        if (stage != DIALOG_MESSAGE_CODE) {
            win16_message query = {message.hwnd, WM_GETDLGCODE, message.wparam, address, 0u, 0, 0, 0u};
            xxemul_status status = dispatch_dialog_message(process, &query, DIALOG_MESSAGE_CODE, &result, callback);
            if (status != XXEMUL_STATUS_OK || *callback) return status;
        }
        if (!(result & DLGC_WANTMESSAGE)) {
            uint16_t key = message.wparam;
            int tab = key == VK_TAB && !(result & DLGC_WANTTAB);
            int arrow = key >= VK_LEFT && key <= VK_DOWN && !(result & DLGC_WANTARROWS);
            if (tab || arrow) {
                int previous = tab ? process->dialog_shift_down : key == VK_LEFT || key == VK_UP;
                uint16_t focused = process->window_focus;
                uint16_t start = tab && is_child_window(process, parent, focused) ? focused : message.hwnd;
                uint16_t next = next_dialog_item(process, parent, start, previous, arrow);
                if (!next || next == focused || !dialog_item_available(dialog_child_style(process, next))) return XXEMUL_STATUS_OK;
                process->window_focus = next;
                return move_dialog_focus(process, focused, next, 1, callback);
            }
            if (key == VK_ESCAPE)
                return dialog_command(process, parent, IDCANCEL, dialog_control_from_id(process, parent, IDCANCEL), callback);
            if (key == VK_RETURN) {
                if ((result & (DLGC_DEFPUSHBUTTON | DLGC_UNDEFPUSHBUTTON)) && message.hwnd == process->window_focus &&
                    dialog_item_available(dialog_child_style(process, message.hwnd)))
                    return dialog_command(process, parent, dialog_control_id(process, message.hwnd), message.hwnd, callback);
                win16_message query = {parent, DM_GETDEFID, 0u, 0u, 0u, 0, 0, 0u};
                result = 0u;
                xxemul_status status = dispatch_dialog_message(process, &query, DIALOG_MESSAGE_DEFAULT, &result, callback);
                if (status != XXEMUL_STATUS_OK || *callback) return status;
                return dialog_default_command(process, parent, result, callback);
            }
        }
    }
    return dispatch_dialog_message(process, &message, DIALOG_MESSAGE_DONE, &result, callback);
}

xxemul_status win16_resource_dialog_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                        uint32_t *value, int *callback)
{
    if (ordinal == DIALOG_BOX || ordinal == DIALOG_BOX_PARAM || ordinal == DIALOG_BOX_INDIRECT_PARAM ||
        ordinal == CREATE_DIALOG || ordinal == CREATE_DIALOG_PARAM || ordinal == CREATE_DIALOG_INDIRECT)
        return open_dialog(process, ordinal, args, value, callback);
    if (ordinal == DLG_DIR_LIST_COMBO_BOX) return dialog_directory_combo(process, args, value);
    if (ordinal == IS_DIALOG_MESSAGE) return is_dialog_message(process, args, value, callback);
    if (ordinal == GET_NEXT_DLG_GROUP_ITEM) {
        *value = next_dialog_item(process, win16_u16(args + 4u), win16_u16(args + 2u), win16_u16(args) != 0u, 1);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_WINDOW || ordinal == IS_CHILD) {
        uint16_t window = win16_u16(args + 2u), argument = win16_u16(args);
        *value = ordinal == GET_WINDOW ? get_window(process, window, argument) : (uint32_t)is_child_window(process, window, argument);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SET_PARENT) {
        *value = set_window_parent(process, win16_u16(args + 2u), win16_u16(args));
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_WINDOW_PLACEMENT)
        return get_window_placement(process, win16_u16(args + 4u), win16_u32(args), value);
    if (ordinal == SET_ACTIVE_WINDOW || ordinal == GET_ACTIVE_WINDOW) {
        if (process->window_active && !top_level_window(process, process->window_active)) process->window_active = 0u;
        if (ordinal == GET_ACTIVE_WINDOW) *value = process->window_active;
        else {
            uint16_t handle = win16_u16(args);
            if (!handle || top_level_window(process, handle)) {
                *value = process->window_active;
                process->window_active = handle;
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_CLASS_NAME) {
        int16_t capacity = (int16_t)win16_u16(args);
        if (capacity <= 0) return XXEMUL_STATUS_OK;
        return copy_window_text(process, get_class_name(process, win16_u16(args + 6u)),
                                win16_u32(args + 2u), (uint16_t)capacity, value);
    }
    if (ordinal == GET_FOCUS) { *value = process->window_focus; return XXEMUL_STATUS_OK; }
    if (ordinal == SET_FOCUS || ordinal == ENABLE_WINDOW || ordinal == IS_WINDOW_ENABLED) {
        uint16_t handle = win16_u16(args + (ordinal == ENABLE_WINDOW ? 2u : 0u));
        unsigned index;
        struct win16_resource_dialog *owner = control_by_handle(process, handle, &index);
        if (ordinal == SET_FOCUS) {
            if (!handle || handle == process->window_handle || child_window(process, handle) ||
                (owner && owner->controls[index].enabled)) {
                *value = process->window_focus;
                process->window_focus = handle;
            }
        } else if (owner) {
            xxemul_win16_dialog_control *item = &owner->controls[index];
            *value = ordinal == ENABLE_WINDOW ? !item->enabled : item->enabled;
            if (ordinal == ENABLE_WINDOW) item->enabled = win16_u16(args) != 0;
        } else {
            struct win16_resource_dialog *dialog = dialog_by_handle(process, handle);
            int main_window = handle && handle == process->window_handle;
            struct win16_child_window *child = child_window(process, handle);
            if (!dialog && !main_window && !child) return XXEMUL_STATUS_OK;
            uint32_t *style = child ? &child->style : &process->window_style;
            int enabled = dialog ? dialog->enabled : (*style & UINT32_C(0x08000000)) == 0u;
            if (ordinal == ENABLE_WINDOW) {
                *value = !enabled;
                uint8_t requested = win16_u16(args) != 0u;
                if (dialog) dialog->enabled = requested;
                else if (requested) *style &= ~UINT32_C(0x08000000);
                else *style |= UINT32_C(0x08000000);
            } else {
                for (struct win16_resource_dialog *modal = process->resource_dialog; modal; modal = modal->previous)
                    if (!modal->modeless && !modal->ended && modal->owner == handle) enabled = 0;
                *value = enabled;
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_WINDOW_TEXT) return get_window_text(process, win16_u16(args + 6u), win16_u32(args + 2u), win16_u16(args), value);
    if (ordinal == SET_WINDOW_TEXT) return set_window_text(process, win16_u16(args + 4u), win16_u32(args), value);
    if (ordinal == SET_DLG_ITEM_INT || ordinal == GET_DLG_ITEM_INT) return dialog_item_int(process, ordinal, args, value);
    if (ordinal == CHECK_RADIO_BUTTON || ordinal == CHECK_DLG_BUTTON || ordinal == IS_DLG_BUTTON_CHECKED)
        return dialog_button_api(process, ordinal, args, value, callback);
    if (ordinal == GET_WINDOW_TEXT_LENGTH) {
        size_t capacity;
        const char *text = window_text(process, win16_u16(args), &capacity);
        if (text) *value = (uint32_t)strlen(text);
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_DLG_CTRL_ID) {
        uint16_t handle = win16_u16(args);
        unsigned index;
        const struct win16_resource_dialog *dialog = control_by_handle(process, handle, &index);
        if (dialog) *value = dialog->controls[index].id;
        else {
            const struct win16_child_window *window = child_window(process, handle);
            if (window) *value = window->id;
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == GET_PARENT) {
        uint16_t handle = win16_u16(args);
        unsigned index;
        const struct win16_resource_dialog *dialog = control_by_handle(process, handle, &index);
        if (dialog) *value = dialog->handle;
        else if ((dialog = dialog_by_handle(process, handle)) != NULL) {
            if (dialog->child || dialog->owner != DESKTOP_WINDOW) *value = dialog->owner;
        } else {
            const struct win16_child_window *window = child_window(process, handle);
            if (window && (window->style & UINT32_C(0x40000000))) *value = window->parent;
            else if (window && (window->style & UINT32_C(0x80000000)) && window->parent != DESKTOP_WINDOW) *value = window->parent;
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == SEND_DLG_ITEM_MESSAGE) {
        uint16_t handle = dialog_item_handle(process, win16_u16(args + 10u), win16_u16(args + 8u));
        if (!handle) return XXEMUL_STATUS_OK;
        return win16_dispatch_message(process, handle, win16_u16(args + 6u), win16_u16(args + 4u),
                                      win16_u32(args), value, callback);
    }
    int bytes = dialog_api_size(ordinal);
    struct win16_resource_dialog *dialog = dialog_by_handle(process, win16_u16(args + bytes - 2));
    if (!dialog) return XXEMUL_STATUS_OK;
    if (ordinal == END_DIALOG) {
        if (dialog->modeless) return XXEMUL_STATUS_OK;
        dialog->result = win16_u16(args);
        dialog->ended = 1u;
        *value = 1u;
        return XXEMUL_STATUS_OK;
    }
    uint16_t handle = dialog_item_handle(process, dialog->handle, win16_u16(args + bytes - 4));
    if (!handle) return XXEMUL_STATUS_OK;
    if (ordinal == GET_DLG_ITEM) *value = handle;
    else if (ordinal == SET_DLG_ITEM_TEXT) return set_window_text(process, handle, win16_u32(args), value);
    else if (ordinal == GET_DLG_ITEM_TEXT) return get_window_text(process, handle, win16_u32(args + 2u), win16_u16(args), value);
    return XXEMUL_STATUS_OK;
}

void win16_resource_dialog_destroy(xxemul_win16 *process)
{
    while (process->resource_dialog) {
        struct win16_resource_dialog *previous = process->resource_dialog->previous;
        free_dialog(process->resource_dialog);
        process->resource_dialog = previous;
    }
}
