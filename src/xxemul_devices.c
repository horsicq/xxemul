/* SPDX-License-Identifier: MIT */
#include "xxemul_devices_internal.h"

#include <stdlib.h>
#include <string.h>

enum { INPUT_CAPACITY = 256, MAX_RASTER_LENGTH = 4096 };

struct xxemul_devices {
    uint32_t caps;
    xxemul_input_event input[INPUT_CAPACITY];
    unsigned input_head, input_count;
    xxemul_video_frame frame;
    uint8_t *video, *scratch;
    size_t video_capacity, scratch_capacity;
    uint32_t palette[256];
};

xxemul_devices *xxemul_devices_create(void)
{
    return calloc(1, sizeof(xxemul_devices));
}

void xxemul_devices_destroy(xxemul_devices *devices)
{
    if (!devices) return;
    free(devices->scratch);
    free(devices->video);
    free(devices);
}

void xxemul_devices_set_caps(xxemul_devices *devices, uint32_t capabilities)
{
    if (devices) devices->caps = capabilities;
}

uint32_t xxemul_devices_get_caps(const xxemul_devices *devices)
{
    return devices ? devices->caps : 0;
}

static int32_t add_delta(int32_t first, int32_t second)
{
    int64_t total = (int64_t)first + second;
    return total > INT32_MAX ? INT32_MAX : total < INT32_MIN ? INT32_MIN : (int32_t)total;
}

static int same_direction(int32_t first, int32_t second)
{
    return first == 0 || second == 0 || (first < 0) == (second < 0);
}

xxemul_status xxemul_devices_post_input(xxemul_devices *devices, const xxemul_input_event *event)
{
    unsigned tail;
    if (!devices || !event || (unsigned)event->type > XXEMUL_INPUT_RESET ||
        (event->type == XXEMUL_INPUT_TEXT && (event->codepoint > 0x10ffffu || (event->codepoint >= 0xd800u && event->codepoint <= 0xdfffu))) ||
        (event->type == XXEMUL_INPUT_POINTER_BUTTON && (event->button == 0u || event->button > 8u))) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (event->type == XXEMUL_INPUT_RESET) {
        xxemul_devices_reset_input(devices);
        return XXEMUL_STATUS_OK;
    }
    tail = (devices->input_head + devices->input_count) % INPUT_CAPACITY;
    if (devices->input_count && (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE || event->type == XXEMUL_INPUT_POINTER_RELATIVE)) {
        xxemul_input_event *last = &devices->input[(tail + INPUT_CAPACITY - 1u) % INPUT_CAPACITY];
        if (last->type == event->type && (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE ||
            (same_direction(last->x, event->x) && same_direction(last->y, event->y)))) {
            int32_t x = last->x, y = last->y;
            *last = *event;
            if (event->type == XXEMUL_INPUT_POINTER_RELATIVE) {
                last->x = add_delta(x, event->x);
                last->y = add_delta(y, event->y);
            }
            return XXEMUL_STATUS_OK;
        }
    }
    if (devices->input_count == INPUT_CAPACITY) return XXEMUL_STATUS_LIMIT_REACHED;
    devices->input[tail] = *event;
    ++devices->input_count;
    return XXEMUL_STATUS_OK;
}

int xxemul_devices_peek_input(const xxemul_devices *devices, xxemul_input_event *event)
{
    if (!devices || !event || !devices->input_count) return 0;
    *event = devices->input[devices->input_head];
    return 1;
}

int xxemul_devices_pop_input(xxemul_devices *devices, xxemul_input_event *event)
{
    if (!xxemul_devices_peek_input(devices, event)) return 0;
    devices->input_head = (devices->input_head + 1u) % INPUT_CAPACITY;
    --devices->input_count;
    return 1;
}

void xxemul_devices_reset_input(xxemul_devices *devices)
{
    if (!devices) return;
    devices->input_head = 0;
    devices->input_count = 1;
    devices->input[0] = (xxemul_input_event){.type = XXEMUL_INPUT_RESET};
}

xxemul_status xxemul_video_frame_output_size(const xxemul_video_frame *frame, unsigned *width, unsigned *height)
{
    if (!frame || !width || !height || !frame->width || !frame->height || (frame->aspect_width == 0) != (frame->aspect_height == 0)) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    switch (frame->format) {
        case XXEMUL_VIDEO_TEXT_VGA:
            if (frame->width > MAX_RASTER_LENGTH / 8u || frame->height > MAX_RASTER_LENGTH / 19u) return XXEMUL_STATUS_LIMIT_REACHED;
            *width = frame->width * 8u;
            *height = frame->width == 80u && frame->height == 25u ? XXEMUL_DISPLAY_HEIGHT : frame->height * 19u;
            return XXEMUL_STATUS_OK;
        case XXEMUL_VIDEO_INDEX8:
        case XXEMUL_VIDEO_ARGB32:
            if (frame->width > MAX_RASTER_LENGTH || frame->height > MAX_RASTER_LENGTH) return XXEMUL_STATUS_LIMIT_REACHED;
            *width = frame->width;
            *height = frame->height;
            return XXEMUL_STATUS_OK;
        default: return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
}

size_t xxemul_video_row_bytes(const xxemul_video_frame *frame)
{
    unsigned width, height;
    size_t bytes;
    if (xxemul_video_frame_output_size(frame, &width, &height) != XXEMUL_STATUS_OK || !frame->pixels) return 0;
    if ((unsigned)frame->cursor.shape > XXEMUL_VIDEO_CURSOR_MONO_MASKS) return 0;
    if (frame->format == XXEMUL_VIDEO_INDEX8 && (!frame->palette || !frame->palette_count || frame->palette_count > 256u)) return 0;
    bytes = frame->width * (frame->format == XXEMUL_VIDEO_ARGB32 ? 4u : frame->format == XXEMUL_VIDEO_TEXT_VGA ? 2u : 1u);
    return frame->stride >= bytes && frame->stride <= SIZE_MAX / frame->height ? bytes : 0;
}

static int cursor_equal(const xxemul_video_cursor *first, const xxemul_video_cursor *second)
{
    if (first->visible != second->visible) return 0;
    if (!first->visible) return 1;
    if (first->x != second->x || first->y != second->y || first->shape != second->shape ||
        first->hotspot_x != second->hotspot_x || first->hotspot_y != second->hotspot_y) return 0;
    return first->shape != XXEMUL_VIDEO_CURSOR_MONO_MASKS ||
           (!memcmp(first->and_mask, second->and_mask, sizeof(first->and_mask)) && !memcmp(first->xor_mask, second->xor_mask, sizeof(first->xor_mask)));
}

static int frame_equal(const xxemul_devices *devices, const xxemul_video_frame *incoming, size_t row_bytes, unsigned palette_count)
{
    const xxemul_video_frame *frame = &devices->frame;
    const uint8_t *pixels = incoming->pixels;
    if (frame->format != incoming->format || frame->width != incoming->width || frame->height != incoming->height ||
        frame->aspect_width != incoming->aspect_width || frame->aspect_height != incoming->aspect_height ||
        !cursor_equal(&frame->cursor, &incoming->cursor) ||
        frame->palette_count != palette_count || (palette_count && memcmp(frame->palette, incoming->palette, palette_count * sizeof(uint32_t)))) return 0;
    for (unsigned y = 0; y < incoming->height; ++y) {
        if (memcmp(devices->video + y * row_bytes, pixels + y * incoming->stride, row_bytes)) return 0;
    }
    return 1;
}

xxemul_status xxemul_devices_publish_frame(xxemul_devices *devices, const xxemul_video_frame *frame)
{
    uint64_t generation;
    size_t row_bytes;
    unsigned palette_count;
    const uint8_t *pixels;
    if (!devices || !(row_bytes = xxemul_video_row_bytes(frame))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    palette_count = frame->format == XXEMUL_VIDEO_INDEX8 ? frame->palette_count : 0;
    if (devices->frame.generation && frame_equal(devices, frame, row_bytes, palette_count)) return XXEMUL_STATUS_OK;
    if (devices->video_capacity < row_bytes * frame->height) {
        uint8_t *allocation = realloc(devices->video, row_bytes * frame->height);
        if (!allocation) return XXEMUL_STATUS_OUT_OF_MEMORY;
        devices->video = allocation;
        devices->video_capacity = row_bytes * frame->height;
    }
    pixels = frame->pixels;
    for (unsigned y = 0; y < frame->height; ++y) memmove(devices->video + y * row_bytes, pixels + y * frame->stride, row_bytes);
    if (palette_count) memmove(devices->palette, frame->palette, palette_count * sizeof(uint32_t));
    generation = devices->frame.generation + 1u;
    devices->frame = *frame;
    devices->frame.generation = generation ? generation : 1;
    devices->frame.stride = row_bytes;
    devices->frame.pixels = devices->video;
    devices->frame.palette_count = palette_count;
    devices->frame.palette = palette_count ? devices->palette : NULL;
    return XXEMUL_STATUS_OK;
}

int xxemul_devices_get_frame(const xxemul_devices *devices, xxemul_video_frame *frame)
{
    if (!devices || !frame || !devices->frame.generation) return 0;
    *frame = devices->frame;
    return 1;
}

uint8_t *xxemul_devices_video_scratch(xxemul_devices *devices, size_t size)
{
    if (devices->scratch_capacity < size) {
        uint8_t *allocation = realloc(devices->scratch, size);
        if (!allocation) return NULL;
        devices->scratch = allocation;
        devices->scratch_capacity = size;
    }
    return devices->scratch;
}

#if !XXEMUL_ENABLE_MSDOS
xxemul_status xxemul_dos_set_mouse_enabled(xxemul *emulator, int enabled)
{
    (void)emulator;
    (void)enabled;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_dos_device_input(xxemul *emulator, const xxemul_input_event *event)
{
    (void)emulator;
    (void)event;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}
#endif
