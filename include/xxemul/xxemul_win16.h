/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_PUBLIC_WIN16_H
#define XXEMUL_PUBLIC_WIN16_H

#include "xxemul.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xxemul_win16_dialog {
    uint32_t buttons; /* Bit 1 for IDOK, bit 2 for IDCANCEL, etc. */
    uint16_t default_button;
    char caption[128];
    char text[1024];
} xxemul_win16_dialog;

/* A native Win16 MessageBox is visible while the guest waits for input. */
XXEMUL_API int xxemul_win16_get_dialog(const xxemul *emulator, xxemul_win16_dialog *dialog);
/* A visible Win16 modeless resource window, rendered independently of a modal wait. */
XXEMUL_API int xxemul_win16_get_window(const xxemul *emulator, xxemul_win16_dialog *window);
XXEMUL_API xxemul_status xxemul_win16_respond_dialog(xxemul *emulator, uint16_t button_id);

typedef struct xxemul_win16_resource_dialog {
    uint16_t resource_id, control_count;
    char caption[128];
} xxemul_win16_resource_dialog;

typedef struct xxemul_win16_dialog_control {
    uint16_t id;
    uint8_t class_atom, enabled, visible;
    int16_t x, y, width, height; /* Coordinates in dialog units. */
    char text[256];
} xxemul_win16_dialog_control;

/* The active resource dialog and its control state. MessageBox takes precedence. */
XXEMUL_API int xxemul_win16_get_resource_dialog(const xxemul *emulator, xxemul_win16_resource_dialog *dialog);
XXEMUL_API int xxemul_win16_get_dialog_control(const xxemul *emulator, uint16_t index, xxemul_win16_dialog_control *control);
XXEMUL_API xxemul_status xxemul_win16_dialog_click(xxemul *emulator, uint16_t id);
XXEMUL_API xxemul_status xxemul_win16_dialog_set_text(xxemul *emulator, uint16_t id, const char *text);

#ifdef __cplusplus
}
#endif
#endif
