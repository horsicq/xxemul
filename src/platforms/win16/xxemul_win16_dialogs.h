/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_DIALOGS_H
#define XXEMUL_INTERNAL_WIN16_DIALOGS_H

#include "xxemul_win16.h"

enum { WIN16_RESOURCE_CALLBACK_GATE = 0xfff8, WIN16_WINDOW_CALLBACK_GATE = 0xfff4, WIN16_WINDOW_CALL_GATE = 0xfff0 };

uint8_t *win16_guest_pointer(const xxemul_win16 *process, uint32_t address, size_t count, int writing);
const char *win16_guest_string(const xxemul_win16 *process, uint32_t address, size_t *length);
const uint8_t *win16_global_bytes(const xxemul_win16 *process, uint16_t handle, size_t *length);
xxemul_status win16_resource_dialog_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                        uint32_t *value, int *callback);
xxemul_status win16_resource_dialog_callback(xxemul_win16 *process);
void win16_resource_dialog_destroy(xxemul_win16 *process);
int win16_resource_window_exists(const xxemul_win16 *process, uint16_t handle);
int win16_resource_window_child(void *context, uint16_t parent, uint16_t target);
int win16_resource_window_visible(const xxemul_win16 *process, uint16_t handle);
xxemul_status win16_destroy_window(xxemul_win16 *process, uint16_t handle, uint32_t *value, int *callback);
void win16_destroy_owned_windows(xxemul_win16 *process, uint16_t parent);
int win16_resource_window_show(xxemul_win16 *process, uint16_t handle, int visible, uint32_t *previous);
int win16_resource_window_rect(const xxemul_win16 *process, uint16_t handle, int window, int32_t rect[4]);
int win16_window_client_origin(const xxemul_win16 *process, uint16_t handle, int32_t origin[2]);
int win16_window_caption_height(uint32_t style);

typedef struct win16_window_look {
    uint32_t background; /* ARGB, zero when the class has no brush */
    int32_t caption_height;
    uint16_t class_style, cursor;
    uint8_t visible, disabled;
} win16_window_look;

int win16_get_window_look(const xxemul_win16 *process, uint16_t handle, win16_window_look *look);
/* GetWindow with a GW_* command, across all tasks. */
uint16_t win16_related_window(const xxemul_win16 *process, uint16_t handle, uint16_t command);
int win16_bring_to_top(xxemul_win16 *process, uint16_t handle);
void win16_scroll_children(xxemul_win16 *process, uint16_t window, int16_t dx, int16_t dy);
int win16_resource_window_move(xxemul_win16 *process, uint16_t handle, uint16_t flags,
                               int16_t x, int16_t y, int16_t width, int16_t height);
xxemul_status win16_window_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *callback);
xxemul_status win16_show_window(xxemul_win16 *process, uint16_t handle, uint16_t command, uint32_t *value, int *callback);
xxemul_status win16_window_callback(xxemul_win16 *process);
xxemul_status win16_window_call_return(xxemul_win16 *process);
/* Sends WM_ERASEBKGND for a paint DC. The resumed API takes the answer and the DC with win16_finish_erase(). */
xxemul_status win16_send_erase(xxemul_win16 *process, uint16_t handle, uint16_t dc, uint32_t *value, int *callback);
int win16_finish_erase(xxemul_win16 *process, uint32_t *value, uint16_t *dc);
/* Takes the result when the current API resumes after a window procedure it called. */
int win16_finish_window_call(xxemul_win16 *process, uint32_t *value);
int win16_window_has_procedure(const xxemul_win16 *process, uint16_t handle);
int win16_window_paints(const xxemul_win16 *process, uint16_t handle);
xxemul_status win16_update_window(xxemul_win16 *process, uint16_t handle, uint32_t *value, int *callback);
xxemul_status win16_dispatch_message(xxemul_win16 *process, uint16_t handle, uint16_t message,
                                    uint16_t wparam, uint32_t lparam, uint32_t *value, int *callback);
xxemul_status win16_dispatch_timer(xxemul_win16 *process, const win16_message *message, uint32_t *value, int *callback);
void win16_window_classes_destroy(xxemul_win16 *process);

#endif
