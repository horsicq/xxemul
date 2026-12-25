/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_DEVICES_H
#define XXEMUL_DEVICES_H

#include "xxemul.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xxemul_devices xxemul_devices;

enum {
    XXEMUL_DEVICE_VIDEO = 1u << 0,
    XXEMUL_DEVICE_KEYBOARD = 1u << 1,
    XXEMUL_DEVICE_MOUSE_ABSOLUTE = 1u << 2,
    XXEMUL_DEVICE_MOUSE_RELATIVE = 1u << 3,
    XXEMUL_DEVICE_AUDIO = 1u << 4,
    XXEMUL_DEVICE_JOYSTICK = 1u << 5
};

typedef enum xxemul_input_type {
    XXEMUL_INPUT_KEY,
    XXEMUL_INPUT_TEXT,
    XXEMUL_INPUT_POINTER_ABSOLUTE,
    XXEMUL_INPUT_POINTER_RELATIVE,
    XXEMUL_INPUT_POINTER_BUTTON,
    XXEMUL_INPUT_POINTER_WHEEL,
    /* Analog joystick/gamepad. JOYSTICK_AXIS uses `button` as the axis index
     * (0 = stick A X, 1 = A Y, 2 = stick B X, 3 = B Y) and `x` as the position
     * from -32768 (left/up) to 32767 (right/down), 0 centered. JOYSTICK_BUTTON
     * uses `button` as the 1-based button number and `pressed`. */
    XXEMUL_INPUT_JOYSTICK_AXIS,
    XXEMUL_INPUT_JOYSTICK_BUTTON,
    XXEMUL_INPUT_RESET
} xxemul_input_type;

enum {
    XXEMUL_MOD_SHIFT = 1u << 0,
    XXEMUL_MOD_CTRL = 1u << 1,
    XXEMUL_MOD_ALT = 1u << 2,
    XXEMUL_MOD_GUI = 1u << 3,
    XXEMUL_MOD_CAPS_LOCK = 1u << 4,
    XXEMUL_MOD_NUM_LOCK = 1u << 5,
    XXEMUL_MOD_SCROLL_LOCK = 1u << 6
};

typedef struct xxemul_input_event {
    xxemul_input_type type;
    uint16_t key;       /* USB HID keyboard page usage. Optional for TEXT. */
    uint16_t modifiers; /* XXEMUL_MOD_* after this event. */
    uint32_t codepoint; /* Unicode scalar for TEXT. */
    int32_t x, y;      /* Source raster position, relative motion, or wheel deltas (120 per detent). */
    uint8_t button;    /* 1 left, 2 right, 3 middle, 4 and up auxiliary. */
    uint8_t pressed;
    uint8_t repeat;
} xxemul_input_event;

typedef enum xxemul_video_format {
    XXEMUL_VIDEO_TEXT_VGA,
    XXEMUL_VIDEO_INDEX8,
    XXEMUL_VIDEO_ARGB32
} xxemul_video_format;

typedef enum xxemul_video_cursor_shape {
    XXEMUL_VIDEO_CURSOR_ARROW,
    XXEMUL_VIDEO_CURSOR_MONO_MASKS
} xxemul_video_cursor_shape;

typedef struct xxemul_video_cursor {
    int32_t x, y;
    int visible;
    xxemul_video_cursor_shape shape;
    int16_t hotspot_x, hotspot_y;
    uint16_t and_mask[16], xor_mask[16]; /* For MONO_MASKS, leftmost pixel is bit 15. */
} xxemul_video_cursor;

typedef struct xxemul_video_frame {
    xxemul_video_format format;
    unsigned width, height; /* Cells for TEXT_VGA, pixels otherwise. */
    size_t stride;          /* Bytes per source row. */
    unsigned aspect_width, aspect_height; /* Both zero selects the raster aspect. */
    const void *pixels;     /* Top-down. TEXT_VGA has character/attribute byte pairs. */
    const uint32_t *palette; /* 0xAARRGGBB for INDEX8, unused in other formats. */
    unsigned palette_count;
    uint64_t generation;   /* Assigned on publication. Zero before the first frame. */
    xxemul_video_cursor cursor; /* Coordinates in the source raster. */
} xxemul_video_frame;

/* A host-owned one-guest session. Call it on the guest/front-end thread or
 * synchronize externally. It does not own the guest or create host windows. */
XXEMUL_API xxemul_devices *xxemul_devices_create(void);
XXEMUL_API void xxemul_devices_destroy(xxemul_devices *devices);
XXEMUL_API void xxemul_devices_set_caps(xxemul_devices *devices, uint32_t capabilities);
XXEMUL_API uint32_t xxemul_devices_get_caps(const xxemul_devices *devices);

/* Return LIMIT_REACHED when the bounded FIFO is full. Adjacent motion events
 * may coalesce. A reset discards pending events and queues one RESET. */
XXEMUL_API xxemul_status xxemul_devices_post_input(xxemul_devices *devices, const xxemul_input_event *event);
XXEMUL_API int xxemul_devices_peek_input(const xxemul_devices *devices, xxemul_input_event *event);
XXEMUL_API int xxemul_devices_pop_input(xxemul_devices *devices, xxemul_input_event *event);
XXEMUL_API void xxemul_devices_reset_input(xxemul_devices *devices);

/* Publication copies the active pixels and palette. A failed publication
 * leaves the prior frame intact. Identical frames retain their generation.
 * Read pointers remain valid until another publication or session destruction. */
XXEMUL_API xxemul_status xxemul_devices_publish_frame(xxemul_devices *devices, const xxemul_video_frame *frame);
XXEMUL_API int xxemul_devices_get_frame(const xxemul_devices *devices, xxemul_video_frame *frame);
XXEMUL_API xxemul_status xxemul_video_frame_output_size(const xxemul_video_frame *frame, unsigned *width, unsigned *height);
/* Render the raster and optional separate cursor to caller-owned ARGB pixels.
 * Output dimensions, if requested, are set on success. */
XXEMUL_API xxemul_status xxemul_video_render_argb(const xxemul_video_frame *frame, uint32_t *pixels, size_t stride_pixels,
                                                unsigned *out_width, unsigned *out_height);

/* Call between guest instructions. Mouse attachment is opt-in. */
XXEMUL_API xxemul_status xxemul_dos_set_mouse_enabled(xxemul *emulator, int enabled);
/* Attach or detach the emulated analog joystick/gamepad (opt-in). When
 * attached the DOS BIOS game-port services (INT 15h AH=84h) and the game
 * adapter at I/O port 201h report it, centered with no buttons until input
 * events arrive. Axes and buttons are fed through xxemul_dos_device_input
 * with XXEMUL_INPUT_JOYSTICK_AXIS / XXEMUL_INPUT_JOYSTICK_BUTTON events. */
XXEMUL_API xxemul_status xxemul_dos_set_joystick_enabled(xxemul *emulator, int enabled);
XXEMUL_API xxemul_status xxemul_dos_device_input(xxemul *emulator, const xxemul_input_event *event);
XXEMUL_API xxemul_status xxemul_dos_publish_video(xxemul *emulator, xxemul_devices *devices);

/* Publish the OS/2 VIO text buffer between guest instructions. The buffer
 * includes console output and a subset of ANSI terminal sequences. */
XXEMUL_API xxemul_status xxemul_os2_publish_video(xxemul *emulator, xxemul_devices *devices);

/* Publish the selected visible Windows guest window's GDI surface and route
 * normalized events to its message queue. Call between guest instructions. */
XXEMUL_API xxemul_status xxemul_windows_enable_display(xxemul *emulator);
XXEMUL_API xxemul_status xxemul_windows_publish_video(xxemul *emulator, xxemul_devices *devices);
XXEMUL_API xxemul_status xxemul_windows_device_input(xxemul *emulator, const xxemul_input_event *event);
/* Post WM_DROPFILES with host file paths to the top-level window that called
 * DragAcceptFiles. Paths are guest-visible names (e.g. C:\\DIR\\FILE.EXE).
 * INVALID_ARGUMENT when no accept-files window exists yet. */
XXEMUL_API xxemul_status xxemul_windows_drop_files(xxemul *emulator, int32_t x, int32_t y,
                                                   const char *const *paths, size_t count);

/* Turn mouse and keyboard events into messages for the Win16 guest's windows. Pointer
 * coordinates are pixels of the picture from xxemul_win16_render_screen. */
XXEMUL_API xxemul_status xxemul_win16_device_input(xxemul *emulator, const xxemul_input_event *event);

typedef enum xxemul_windows_gui_role {
    XXEMUL_WINDOWS_GUI_ROLE_WINDOW,
    XXEMUL_WINDOWS_GUI_ROLE_DIALOG,
    XXEMUL_WINDOWS_GUI_ROLE_BUTTON,
    XXEMUL_WINDOWS_GUI_ROLE_EDIT,
    XXEMUL_WINDOWS_GUI_ROLE_LABEL,
    XXEMUL_WINDOWS_GUI_ROLE_LIST,
    XXEMUL_WINDOWS_GUI_ROLE_COMBO,
    XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX,
    XXEMUL_WINDOWS_GUI_ROLE_RADIO,
    XXEMUL_WINDOWS_GUI_ROLE_GROUP,
    XXEMUL_WINDOWS_GUI_ROLE_SCROLLBAR,
    XXEMUL_WINDOWS_GUI_ROLE_CONTROL
} xxemul_windows_gui_role;

enum {
    XXEMUL_WINDOWS_GUI_UUID_SIZE = 37,
    XXEMUL_WINDOWS_GUI_TITLE_SIZE = 256,
    XXEMUL_WINDOWS_GUI_CLASS_SIZE = 64,
    XXEMUL_WINDOWS_GUI_VISIBLE = 1u << 0,
    XXEMUL_WINDOWS_GUI_ENABLED = 1u << 1,
    XXEMUL_WINDOWS_GUI_FOCUSED = 1u << 2,
    XXEMUL_WINDOWS_GUI_ACTIVE = 1u << 3,
    XXEMUL_WINDOWS_GUI_HOST_MANAGED = 1u << 4,
    XXEMUL_WINDOWS_GUI_DEFAULT_BUTTON = 1u << 5,
    XXEMUL_WINDOWS_GUI_HAS_CHECK_STATE = 1u << 6, /* Stock checkbox/radio exposes BST_* state. */
    XXEMUL_WINDOWS_GUI_CHECKED = 1u << 7,
    XXEMUL_WINDOWS_GUI_INDETERMINATE = 1u << 8
};

typedef struct xxemul_windows_gui_object {
    char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE];
    char parent_uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE]; /* Empty for an unowned top-level object. */
    char title[XXEMUL_WINDOWS_GUI_TITLE_SIZE];     /* UTF-8 window or control text. */
    char class_name[XXEMUL_WINDOWS_GUI_CLASS_SIZE]; /* UTF-8 Win32 class name. */
    xxemul_windows_gui_role role;
    uint32_t flags, control_id;
    int32_t x, y, width, height; /* Unclipped bounds in guest raster pixels. */
} xxemul_windows_gui_object;

/* Copy all live modeled windows, dialogs and controls. Query the count with
 * out == NULL and capacity == 0. Insufficient capacity only updates *count.
 * UUIDs are stable for object lifetimes and do not identify recycled handles.
 * Bounds are relative to the displayed raster, or to the guest desktop if no
 * window is displayed. ACTIVE marks the displayed window and its descendants.
 * Use the same guest/front-end thread, between guest instructions. */
XXEMUL_API xxemul_status xxemul_windows_gui_snapshot(xxemul *emulator, xxemul_windows_gui_object *out, size_t capacity, size_t *count);

/* A null UUID uses normal display routing. For an explicit UUID, absolute
 * motion uses the same coordinates as the snapshot. Mouse buttons use the
 * current pointer position. A stale UUID is invalid. Activate invokes a
 * modal button or sends a left click to the center of the target bounds. */
XXEMUL_API xxemul_status xxemul_windows_gui_input(xxemul *emulator, const char *uuid, const xxemul_input_event *event);
XXEMUL_API xxemul_status xxemul_windows_gui_activate(xxemul *emulator, const char *uuid);
XXEMUL_API xxemul_status xxemul_windows_gui_request_close(xxemul *emulator, const char *uuid);
/* Apply BM_SETCHECK to a stock checkbox or radio button by its live UUID.
 * Hidden stock buttons are valid. This does not generate a click notification. */
XXEMUL_API xxemul_status xxemul_windows_gui_set_check_state(xxemul *emulator, const char *uuid, unsigned state);

typedef struct xxemul_windows_gui_create_options {
    const char *parent_uuid;
    const char *title; /* Optional UTF-8, at most XXEMUL_WINDOWS_GUI_TITLE_SIZE - 1 bytes. */
    xxemul_windows_gui_role role;
    uint32_t flags, control_id; /* Initial VISIBLE and/or ENABLED state. */
    int32_t x, y, width, height; /* Guest desktop pixels for windows/dialogs, parent-client pixels for controls. */
} xxemul_windows_gui_create_options;

/* Create a modeled guest object and write its lifetime UUID. Window and dialog
 * roles are top-level and may specify an owner. Control roles require a
 * parent UUID. Width and height must be positive. Created dialogs are
 * modeless and the operation does not run guest window procedures. */
XXEMUL_API xxemul_status xxemul_windows_gui_create(xxemul *emulator, const xxemul_windows_gui_create_options *options,
                                                 char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE]);

/* Destroy a host-created object and its host-created descendants. Objects
 * containing guest-created descendants require the guest's destruction path.
 * The old UUIDs become invalid. Both operations run between instructions. */
XXEMUL_API xxemul_status xxemul_windows_gui_destroy(xxemul *emulator, const char *uuid);

#ifdef __cplusplus
}
#endif

#endif
