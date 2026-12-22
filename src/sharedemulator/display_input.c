/* SPDX-License-Identifier: MIT */
#include "display_input.h"

#include <string.h>
#include <xxfclib/codepages/xx_codepage.h>

static void queue_event(xxemul_devices *devices, const xxemul_input_event *event)
{
    if (xxemul_devices_post_input(devices, event) == XXEMUL_STATUS_LIMIT_REACHED) xxemul_devices_reset_input(devices);
}

static void queue_text(xxemul_devices *devices, const char *text, xxemul_input_event event)
{
    const unsigned char *cursor = (const unsigned char *)text;
    size_t remaining = text ? strlen(text) : 0;
    const xx_codepage *utf8 = xx_codepage_by_number(65001u);
    while (remaining) {
        size_t used;
        if (xx_codepage_decode(utf8, cursor, remaining, &used, &event.codepoint) == XX_CODEPAGE_OK) queue_event(devices, &event);
        else used = 1;
        cursor += used;
        remaining -= used;
    }
}

void cxe_display_queue_input(xxemul_devices *devices, const xxwidgets_display_input *input)
{
    if (!devices || !input || input->type == XXWIDGETS_DISPLAY_CAPTURE) return;
    const unsigned mods = input->modifiers | (input->modifiers >> 4u);
    xxemul_input_event event = {
        .key = (uint16_t)input->usage,
        .pressed = input->pressed != 0,
        .repeat = input->repeat != 0,
        .button = (uint8_t)input->button,
        .modifiers = (uint16_t)(((mods & 1u) ? XXEMUL_MOD_CTRL : 0) | ((mods & 2u) ? XXEMUL_MOD_SHIFT : 0) |
                                ((mods & 4u) ? XXEMUL_MOD_ALT : 0) | ((mods & 8u) ? XXEMUL_MOD_GUI : 0) |
                                ((input->modifiers & XXWIDGETS_DISPLAY_MOD_CAPS_LOCK) ? XXEMUL_MOD_CAPS_LOCK : 0) |
                                ((input->modifiers & XXWIDGETS_DISPLAY_MOD_NUM_LOCK) ? XXEMUL_MOD_NUM_LOCK : 0) |
                                ((input->modifiers & XXWIDGETS_DISPLAY_MOD_SCROLL_LOCK) ? XXEMUL_MOD_SCROLL_LOCK : 0)),
        .x = input->x,
        .y = input->y
    };
    switch (input->type) {
        case XXWIDGETS_DISPLAY_KEY:
            event.type = XXEMUL_INPUT_KEY;
            break;
        case XXWIDGETS_DISPLAY_TEXT:
            event.type = XXEMUL_INPUT_TEXT;
            queue_text(devices, input->text, event);
            return;
        case XXWIDGETS_DISPLAY_MOTION:
            event.type = input->relative ? XXEMUL_INPUT_POINTER_RELATIVE : XXEMUL_INPUT_POINTER_ABSOLUTE;
            if (input->relative) {
                event.x = input->dx;
                event.y = input->dy;
            }
            break;
        case XXWIDGETS_DISPLAY_BUTTON:
            if (!input->relative) {
                event.type = XXEMUL_INPUT_POINTER_ABSOLUTE;
                queue_event(devices, &event);
            }
            event.type = XXEMUL_INPUT_POINTER_BUTTON;
            break;
        case XXWIDGETS_DISPLAY_WHEEL:
            event.type = XXEMUL_INPUT_POINTER_WHEEL;
            event.x = input->dx;
            event.y = input->dy;
            break;
        default: return;
    }
    queue_event(devices, &event);
}
