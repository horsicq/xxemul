/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_hooks.h"
#include "xxemul_win16_dialogs.h"

#include <stdlib.h>

enum {
    WH_CBT = 5, WH_MOUSE = 7, MAX_HOOKS = 32, MAX_HOOK_DEPTH = 32, HOOK_FRAME_SIZE = 12,
    HC_ACTION = 0, HC_NOREMOVE = 3, HTCLIENT = 1, MOUSE_HOOK_STRUCTURE_SIZE = 12,
    WM_NCMOUSE_FIRST = 0x00a0, WM_NCMOUSE_LAST = 0x00a9, WM_MOUSE_FIRST = 0x0200, WM_MOUSE_LAST = 0x0209
};

struct win16_hook {
    struct win16_hook *next;
    uint32_t handle, procedure;
    uint16_t data_selector;
    int16_t type;
};

struct win16_hook_call {
    struct win16_hook_call *previous;
    xxemul_x86_state caller;
    uint32_t handle, value;
    uint16_t stack_top;
    int16_t type;
    uint8_t depth, complete;
};

static const struct win16_hook *next_hook_of_type(const struct win16_hook *hook, int16_t type)
{
    while (hook && hook->type != type) hook = hook->next;
    return hook;
}

uint32_t win16_set_windows_hook(xxemul_win16 *process, int16_t type, uint32_t procedure,
                               uint16_t instance, uint16_t task)
{
    if ((type != WH_CBT && type != WH_MOUSE) || (task && task != win16_task_handle(process)) ||
        !win16_guest_code(process, procedure) || process->next_hook == UINT32_MAX) return 0u;
    uint16_t data = win16_selector(process->instance_slot);
    const win16_library *library = NULL;
    if (instance && instance != data) {
        library = process->libraries;
        while (library && instance != library->data_selector && instance != win16_selector(library->first_slot))
            library = library->next;
        if (!library) return 0u;
        data = library->data_selector;
    }
    if (!task) {
        /* Module-wide mouse hooks are confined to the guest task that mapped the app-local DLL. */
        unsigned code_slot = (unsigned)(procedure >> 19u);
        if (type != WH_MOUSE || !library || code_slot < library->first_slot ||
            code_slot - library->first_slot >= library->segment_count) return 0u;
    }
    unsigned count = 0u;
    for (const struct win16_hook *hook = process->hooks; hook; hook = hook->next) ++count;
    if (count == MAX_HOOKS) return 0u;
    struct win16_hook *hook = malloc(sizeof(*hook));
    if (!hook) return 0u;
    if (!process->next_hook) process->next_hook = UINT32_C(0x10000);
    *hook = (struct win16_hook){process->hooks, ++process->next_hook, procedure, data, type};
    process->hooks = hook;
    return hook->handle;
}

int win16_remove_hook_proc(xxemul_win16 *process, int16_t type, uint32_t procedure)
{
    for (struct win16_hook *hook = process->hooks; hook; hook = hook->next)
        if (hook->type == type && hook->procedure == procedure)
            return win16_unhook_windows_hook(process, hook->handle);
    return 0;
}

int win16_unhook_windows_hook(xxemul_win16 *process, uint32_t handle)
{
    struct win16_hook **link = &process->hooks;
    while (*link && (*link)->handle != handle) link = &(*link)->next;
    if (!*link) return 0;
    struct win16_hook *hook = *link;
    *link = hook->next;
    free(hook);
    return 1;
}

int win16_has_cbt_hooks(const xxemul_win16 *process)
{
    return next_hook_of_type(process->hooks, WH_CBT) != NULL;
}

int win16_mouse_hook_active(const xxemul_win16 *process)
{
    for (const struct win16_hook_call *call = process->hook_calls; call; call = call->previous)
        if (call->type == WH_MOUSE && !call->complete) return 1;
    return 0;
}

static int restore_caller(xxemul_win16 *process, const xxemul_x86_state *state)
{
    for (unsigned reg = 0; reg < XXEMUL_X86_SEGMENT_COUNT; ++reg)
        if (!win16_load_register(process, reg, state->segment[reg])) return 0;
    process->cpu->x86 = *state;
    return 1;
}

static int take_hook_result(xxemul_win16 *process, int16_t type, uint32_t *value)
{
    const xxemul_x86_state *state = &process->cpu->x86;
    struct win16_hook_call *call = process->hook_calls;
    if (!call || !call->complete || (type && call->type != type) || call->caller.ip != state->ip ||
        call->caller.segment[XXEMUL_X86_CS] != state->segment[XXEMUL_X86_CS] ||
        call->caller.segment[XXEMUL_X86_SS] != state->segment[XXEMUL_X86_SS] ||
        (uint16_t)call->caller.gpr[XXEMUL_X86_RSP] != (uint16_t)state->gpr[XXEMUL_X86_RSP]) return 0;
    *value = call->value;
    process->hook_calls = call->previous;
    free(call);
    return 1;
}

static xxemul_status start_hook(xxemul_win16 *process, const struct win16_hook *hook, int16_t code,
                                uint16_t wparam, uint32_t lparam, uint16_t stack_top, int *callback)
{
    if (!hook) return XXEMUL_STATUS_OK;
    struct win16_hook_call *outer = process->hook_calls;
    if (outer && outer->depth >= MAX_HOOK_DEPTH) return XXEMUL_STATUS_OK;
    xxemul_x86_state *state = &process->cpu->x86;
    if (stack_top < HOOK_FRAME_SIZE || !win16_guest_code(process, hook->procedure)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t sp = stack_top - HOOK_FRAME_SIZE;
    uint32_t address = (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | sp;
    uint8_t *frame = win16_guest_pointer(process, address, HOOK_FRAME_SIZE, 1);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    struct win16_hook_call *call = malloc(sizeof(*call));
    if (!call) return XXEMUL_STATUS_OUT_OF_MEMORY;
    call->caller = *state;
    if (!win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(hook->procedure >> 16u)) ||
        (hook->data_selector && !win16_load_register(process, XXEMUL_X86_DS, hook->data_selector))) {
        (void)restore_caller(process, &call->caller);
        free(call);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    win16_put16(frame, WIN16_HOOK_RETURN_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    win16_put32(frame + 4u, lparam);
    win16_put16(frame + 8u, wparam);
    win16_put16(frame + 10u, (uint16_t)code);
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | sp;
    state->flags &= ~UINT64_C(0x0400);
    state->ip = (uint16_t)hook->procedure;
    call->previous = outer;
    call->handle = hook->handle;
    call->stack_top = stack_top;
    call->type = hook->type;
    call->depth = outer ? (uint8_t)(outer->depth + 1u) : 1u;
    call->complete = 0u;
    process->hook_calls = call;
    *callback = 1;
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_cbt_hook(xxemul_win16 *process, int16_t code, uint16_t wparam, uint32_t lparam,
                            uint16_t stack_top, uint32_t *value, int *callback)
{
    if (take_hook_result(process, WH_CBT, value)) return XXEMUL_STATUS_OK;
    if (!wparam) return XXEMUL_STATUS_OK;
    return start_hook(process, next_hook_of_type(process->hooks, WH_CBT), code, wparam, lparam, stack_top, callback);
}

xxemul_status win16_mouse_hook(xxemul_win16 *process, const win16_message *message, int removed,
                              uint32_t *value, int *callback)
{
    if (take_hook_result(process, WH_MOUSE, value) || !message || !message->mouse_input || !message->hwnd ||
        win16_mouse_hook_active(process)) return XXEMUL_STATUS_OK;
    int nonclient = message->id >= WM_NCMOUSE_FIRST && message->id <= WM_NCMOUSE_LAST;
    if (!nonclient && (message->id < WM_MOUSE_FIRST || message->id > WM_MOUSE_LAST)) return XXEMUL_STATUS_OK;
    const struct win16_hook *hook = next_hook_of_type(process->hooks, WH_MOUSE);
    if (!hook) return XXEMUL_STATUS_OK;

    const xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    if (sp < MOUSE_HOOK_STRUCTURE_SIZE + HOOK_FRAME_SIZE) return XXEMUL_STATUS_ADDRESS_FAULT;
    sp -= MOUSE_HOOK_STRUCTURE_SIZE;
    uint32_t address = (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | sp;
    uint8_t *structure = win16_guest_pointer(process, address, MOUSE_HOOK_STRUCTURE_SIZE, 1);
    if (!structure) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_put16(structure, (uint16_t)message->x);
    win16_put16(structure + 2u, (uint16_t)message->y);
    win16_put16(structure + 4u, message->hwnd);
    win16_put16(structure + 6u, nonclient ? message->wparam : HTCLIENT);
    win16_put32(structure + 8u, 0u);
    return start_hook(process, hook, removed ? HC_ACTION : HC_NOREMOVE, message->id, address, sp, callback);
}

xxemul_status win16_call_next_hook(xxemul_win16 *process, uint32_t handle, int16_t code,
                                  uint16_t wparam, uint32_t lparam, uint32_t *value, int *callback)
{
    if (take_hook_result(process, 0, value)) return XXEMUL_STATUS_OK;
    const struct win16_hook_call *call = process->hook_calls;
    if (!call || call->handle != handle) return XXEMUL_STATUS_OK;
    const struct win16_hook *hook = process->hooks;
    while (hook && hook->handle >= handle) hook = hook->next;
    return start_hook(process, next_hook_of_type(hook, call->type), code, wparam, lparam,
                      (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RSP], callback);
}

xxemul_status win16_hook_return(xxemul_win16 *process)
{
    struct win16_hook_call *call = process->hook_calls;
    const xxemul_x86_state *state = &process->cpu->x86;
    if (!call || call->complete || state->segment[XXEMUL_X86_SS] != call->caller.segment[XXEMUL_X86_SS] ||
        (uint16_t)state->gpr[XXEMUL_X86_RSP] != call->stack_top) return XXEMUL_STATUS_ADDRESS_FAULT;
    call->value = (uint16_t)state->gpr[XXEMUL_X86_RAX] | (uint32_t)(uint16_t)state->gpr[XXEMUL_X86_RDX] << 16u;
    if (!restore_caller(process, &call->caller)) return XXEMUL_STATUS_ADDRESS_FAULT;
    call->complete = 1u;
    return XXEMUL_STATUS_OK;
}

void win16_hooks_destroy(xxemul_win16 *process)
{
    while (process->hooks) {
        struct win16_hook *hook = process->hooks;
        process->hooks = hook->next;
        free(hook);
    }
    while (process->hook_calls) {
        struct win16_hook_call *call = process->hook_calls;
        process->hook_calls = call->previous;
        free(call);
    }
}
