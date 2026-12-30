/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_WIN16_HOOKS_H
#define XXEMUL_WIN16_HOOKS_H

#include "xxemul_win16.h"

enum {
    WIN16_HOOK_RETURN_GATE = 0xffe8,
    WIN16_HCBT_CREATEWND = 3,
    WIN16_HCBT_DESTROYWND = 4
};

uint32_t win16_set_windows_hook(xxemul_win16 *process, int16_t type, uint32_t procedure,
                               uint16_t instance, uint16_t task);
int win16_unhook_windows_hook(xxemul_win16 *process, uint32_t handle);
int win16_remove_hook_proc(xxemul_win16 *process, int16_t type, uint32_t procedure);
int win16_has_cbt_hooks(const xxemul_win16 *process);
int win16_mouse_hook_active(const xxemul_win16 *process);
xxemul_status win16_cbt_hook(xxemul_win16 *process, int16_t code, uint16_t wparam, uint32_t lparam,
                            uint16_t stack_top, uint32_t *value, int *callback);
xxemul_status win16_mouse_hook(xxemul_win16 *process, const win16_message *message, int removed,
                              uint32_t *value, int *callback);
xxemul_status win16_call_next_hook(xxemul_win16 *process, uint32_t handle, int16_t code,
                                  uint16_t wparam, uint32_t lparam, uint32_t *value, int *callback);
xxemul_status win16_hook_return(xxemul_win16 *process);
void win16_hooks_destroy(xxemul_win16 *process);

#endif
