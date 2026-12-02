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
    XXEMUL_DEVICE_AUDIO = 1u << 4
};

typedef enum xxemul_input_type {
    XXEMUL_INPUT_KEY,
    XXEMUL_INPUT_TEXT,
    XXEMUL_INPUT_POINTER_ABSOLUTE,
    XXEMUL_INPUT_POINTER_RELATIVE,
    XXEMUL_INPUT_POINTER_BUTTON,
    XXEMUL_INPUT_POINTER_WHEEL,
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
XXEMUL_API xxemul_status xxemul_dos_device_input(xxemul *emulator, const xxemul_input_event *event);
XXEMUL_API xxemul_status xxemul_dos_publish_video(xxemul *emulator, xxemul_devices *devices);

/* Publish the selected visible Windows guest window's GDI surface and route
 * normalized events to its message queue. Call between guest instructions. */
XXEMUL_API xxemul_status xxemul_windows_enable_display(xxemul *emulator);
XXEMUL_API xxemul_status xxemul_windows_publish_video(xxemul *emulator, xxemul_devices *devices);
XXEMUL_API xxemul_status xxemul_windows_device_input(xxemul *emulator, const xxemul_input_event *event);

#ifdef __cplusplus
}
#endif

#endif
