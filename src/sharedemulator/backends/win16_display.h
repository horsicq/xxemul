/* SPDX-License-Identifier: MIT */
#ifndef CX_WIN16_DISPLAY_H
#define CX_WIN16_DISPLAY_H

#include "guest_machine.h"
#include <xxemul/xxemul_win16.h>

typedef struct win16_display {
    int32_t pointer_x, pointer_y;
    uint16_t focused_button, pressed_button;
    int pointer_visible;
    unsigned resource, control_focus, control_press;
    int replace_text;
} win16_display;

void win16_console_dialog(const xxemul_win16_dialog *dialog, guest_output output, void *context);
uint16_t win16_dialog_key(const xxemul_win16_dialog *dialog, uint32_t character);
xxemul_status win16_display_input(win16_display *display, xxemul *emulator, const xxemul_input_event *event);
xxemul_status win16_display_publish(const win16_display *display, const xxemul *emulator, xxemul_devices *devices);

#endif
