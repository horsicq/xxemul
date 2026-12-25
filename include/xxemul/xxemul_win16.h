/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_PUBLIC_WIN16_H
#define XXEMUL_PUBLIC_WIN16_H

#include "xxemul.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum xxemul_win16_profile {
    XXEMUL_WIN16_PROFILE_WIN31,
    XXEMUL_WIN16_PROFILE_WIN95
} xxemul_win16_profile;

/* Select the Windows and DOS version responses before starting a Win16 guest. */
XXEMUL_API xxemul_status xxemul_win16_set_profile(xxemul *emulator, xxemul_win16_profile profile);

/* Mount a trusted host directory as a fixed Win16 drive D through Z before starting the guest. */
XXEMUL_API xxemul_status xxemul_win16_mount_drive(xxemul *emulator, char drive, const char *host_directory);
/* Mount a FAT12/16/32 disk image as `drive` (A..Z) with file-level access. */
XXEMUL_API xxemul_status xxemul_win16_mount_image(xxemul *emulator, char drive, const char *image_path, int writable);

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

enum { XXEMUL_WIN16_SCREEN_WIDTH = 640, XXEMUL_WIN16_SCREEN_HEIGHT = 480 };

/* Compose the visible windows into a top-down 640x480 ARGB32 picture. Returns zero, with unspecified
 * pixels, while no visible window has drawn anything. The guest's own cursor is included. *arrow is set
 * when the caller should draw a standard cursor at the pointer instead. */
XXEMUL_API int xxemul_win16_render_screen(const xxemul *emulator, uint32_t *pixels, int *arrow);
/* Make a program that waits for messages wait for the host clock. By default time jumps to its next timer. */
XXEMUL_API xxemul_status xxemul_win16_set_real_time(xxemul *emulator, int enabled);

typedef struct xxemul_win16_resource_dialog {
    uint16_t resource_id, control_count;
    char caption[128];
} xxemul_win16_resource_dialog;

enum { XXEMUL_WIN16_CUSTOM_CONTROL = 0xff };

typedef struct xxemul_win16_dialog_control {
    uint16_t id;
    uint8_t class_atom, enabled, visible;
    int16_t x, y, width, height; /* Coordinates in dialog units. */
    char text[256];
} xxemul_win16_dialog_control;

/* The active resource dialog and its control state. MessageBox takes precedence. */
XXEMUL_API int xxemul_win16_get_resource_dialog(const xxemul *emulator, xxemul_win16_resource_dialog *dialog);
XXEMUL_API int xxemul_win16_get_dialog_control(const xxemul *emulator, uint16_t index, xxemul_win16_dialog_control *control);
/* A control's client raster uses ARGB32 with transparent undrawn pixels. The view is valid until the guest runs again. */
XXEMUL_API const uint32_t *xxemul_win16_get_control_pixels(const xxemul *emulator, uint16_t index,
                                                          unsigned *width, unsigned *height);
XXEMUL_API xxemul_status xxemul_win16_dialog_click(xxemul *emulator, uint16_t id);
/* Sends a pointer click to a guest-defined control at client-relative pixel coordinates. */
XXEMUL_API xxemul_status xxemul_win16_dialog_click_at(xxemul *emulator, uint16_t index, uint16_t x, uint16_t y);
/* Reads BST_UNCHECKED, BST_CHECKED, or BST_INDETERMINATE for a visible dialog checkbox or radio button. */
XXEMUL_API int xxemul_win16_dialog_check_state(const xxemul *emulator, uint16_t id, uint16_t *state);
/* A listbox item's text is valid until the guest runs or its selection changes. */
XXEMUL_API const char *xxemul_win16_dialog_list_item(const xxemul *emulator, uint16_t id, uint16_t row, int *selected);
XXEMUL_API xxemul_status xxemul_win16_dialog_set_text(xxemul *emulator, uint16_t id, const char *text);
/* Select the unique matching listbox row, keeping other selections in a multiselect list. */
XXEMUL_API xxemul_status xxemul_win16_dialog_select(xxemul *emulator, uint16_t id, const char *text);

#ifdef __cplusplus
}
#endif
#endif
