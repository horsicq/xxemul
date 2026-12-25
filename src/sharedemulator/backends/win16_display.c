/* SPDX-License-Identifier: MIT */
#include "win16_display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    COLS = 80, ROWS = 25, CELL_WIDTH = 8, CELL_HEIGHT = 19,
    BOX_LEFT = 6, BOX_RIGHT = 74, BOX_TOP = 2, BOX_BOTTOM = 23,
    BUTTON_ROW = 21, BUTTON_WIDTH = 12, BUTTON_GAP = 2, BUTTON_LIMIT = 4,
    RESOURCE_LEFT = BOX_LEFT + 2, RESOURCE_TOP = BOX_TOP + 2,
    RESOURCE_RIGHT = BOX_RIGHT - 1, RESOURCE_BOTTOM = BOX_BOTTOM - 1,
    WIN16_BUTTON = 0x80, WIN16_EDIT = 0x81, WIN16_STATIC = 0x82
};

typedef struct dialog_button {
    uint16_t id;
    char key;
    const char *label;
} dialog_button;

static const dialog_button button_choices[] = {
    {1, 'o', "OK"}, {6, 'y', "Yes"}, {7, 'n', "No"}, {3, 'a', "Abort"},
    {4, 'r', "Retry"}, {5, 'i', "Ignore"}, {10, 't', "Try Again"},
    {11, 'u', "Continue"}, {2, 'c', "Cancel"}
};

static const dialog_button *find_button(const xxemul_win16_dialog *dialog, uint16_t id)
{
    for (size_t i = 0; i < sizeof(button_choices) / sizeof(button_choices[0]); ++i)
        if (button_choices[i].id == id && (dialog->buttons & (UINT32_C(1) << id))) return &button_choices[i];
    return NULL;
}

static unsigned dialog_buttons(const xxemul_win16_dialog *dialog, const dialog_button *buttons[BUTTON_LIMIT])
{
    unsigned count = 0;
    for (size_t i = 0; i < sizeof(button_choices) / sizeof(button_choices[0]) && count < BUTTON_LIMIT; ++i)
        if (dialog->buttons & (UINT32_C(1) << button_choices[i].id)) buttons[count++] = &button_choices[i];
    return count;
}

static unsigned button_left(unsigned count, unsigned index)
{
    unsigned width = (BUTTON_WIDTH + BUTTON_GAP) * count - BUTTON_GAP;
    return (COLS - width) / 2 + index * (BUTTON_WIDTH + BUTTON_GAP);
}

void win16_console_dialog(const xxemul_win16_dialog *dialog, guest_output output, void *context)
{
    if (!output) return;
    char line[1280];
    int length = dialog->caption[0] ? snprintf(line, sizeof(line), "\r\n[%s]\r\n%s\r\n", dialog->caption, dialog->text)
                                    : snprintf(line, sizeof(line), "\r\n%s\r\n", dialog->text);
    if (length > 0) {
        size_t used = (size_t)length < sizeof(line) ? (size_t)length : sizeof(line) - 1;
        for (size_t i = 0; i < used; ++i)
            if ((unsigned char)line[i] < ' ' && line[i] != '\r' && line[i] != '\n' && line[i] != '\t') line[i] = '?';
        output(context, 1, line, used);
    }
    const dialog_button *buttons[BUTTON_LIMIT];
    unsigned count = dialog_buttons(dialog, buttons);
    for (unsigned i = 0; i < count; ++i) {
        length = snprintf(line, sizeof(line), "[%c] %s%s  ", buttons[i]->key, buttons[i]->label,
                          buttons[i]->id == dialog->default_button ? " (Enter)" : "");
        if (length > 0) output(context, 1, line, (size_t)length);
    }
    output(context, 1, "\r\n", 2);
}

uint16_t win16_dialog_key(const xxemul_win16_dialog *dialog, uint32_t character)
{
    if (character == '\r' || character == '\n' || character == ' ') return dialog->default_button;
    if (character == 27) {
        if (find_button(dialog, 2)) return 2;
        return dialog->buttons == (UINT32_C(1) << 1) ? 1 : 0;
    }
    if (character >= 'A' && character <= 'Z') character += 'a' - 'A';
    for (size_t i = 0; i < sizeof(button_choices) / sizeof(button_choices[0]); ++i)
        if (character == (uint32_t)button_choices[i].key && find_button(dialog, button_choices[i].id)) return button_choices[i].id;
    return 0;
}

static uint16_t pointer_button(const win16_display *display, const xxemul_win16_dialog *dialog)
{
    const int32_t top = (GUEST_VGA_HEIGHT - ROWS * CELL_HEIGHT) / 2;
    int32_t x = display->pointer_x;
    int32_t y = display->pointer_y;
    if (!display->pointer_visible || x < 0 || x >= GUEST_VGA_WIDTH || y < top ||
        (y - top) / CELL_HEIGHT != BUTTON_ROW) return 0;
    unsigned column = (unsigned)x / CELL_WIDTH;
    const dialog_button *buttons[BUTTON_LIMIT];
    unsigned count = dialog_buttons(dialog, buttons);
    for (unsigned i = 0; i < count; ++i) {
        unsigned left = button_left(count, i);
        if (column >= left && column < left + BUTTON_WIDTH) return buttons[i]->id;
    }
    return 0;
}

typedef struct cell_rect {
    unsigned left, top, right, bottom;
} cell_rect;

/* Resource geometry is in dialog units. Convert using the emulated 8x16 font,
 * then clip to the same VGA cells used for rendering and hit testing. */
static int resource_rect(const xxemul_win16_dialog_control *control, cell_rect *rect)
{
    if (!control->visible || control->x < 0 || control->y < 0 || control->width <= 0 || control->height <= 0)
        return 0;
    rect->left = RESOURCE_LEFT + (unsigned)control->x * 2u / CELL_WIDTH;
    rect->top = RESOURCE_TOP + (unsigned)control->y * 2u / CELL_HEIGHT;
    if (rect->left >= RESOURCE_RIGHT || rect->top >= RESOURCE_BOTTOM) return 0;
    rect->right = RESOURCE_LEFT + ((unsigned)control->x + (unsigned)control->width) * 2u / CELL_WIDTH;
    rect->bottom = RESOURCE_TOP + ((unsigned)control->y + (unsigned)control->height) * 2u / CELL_HEIGHT;
    if (rect->right <= rect->left) rect->right = rect->left + 1u;
    if (rect->bottom <= rect->top) rect->bottom = rect->top + 1u;
    if (rect->right > RESOURCE_RIGHT) rect->right = RESOURCE_RIGHT;
    if (rect->bottom > RESOURCE_BOTTOM) rect->bottom = RESOURCE_BOTTOM;
    return 1;
}

static int actionable_control(const xxemul_win16_dialog_control *control, cell_rect *rect)
{
    return control->enabled && (control->class_atom == WIN16_BUTTON || control->class_atom == WIN16_EDIT ||
           control->class_atom == XXEMUL_WIN16_CUSTOM_CONTROL) &&
           resource_rect(control, rect);
}

static int resource_control_at(const win16_display *display, const xxemul *emulator,
                               const xxemul_win16_resource_dialog *dialog, xxemul_win16_dialog_control *control)
{
    int32_t x = display->pointer_x;
    int32_t y = display->pointer_y - (GUEST_VGA_HEIGHT - ROWS * CELL_HEIGHT) / 2;
    if (!display->pointer_visible || x < 0 || x >= GUEST_VGA_WIDTH || y < 0 || y >= ROWS * CELL_HEIGHT) return 0;
    unsigned column = (unsigned)x / CELL_WIDTH, row = (unsigned)y / CELL_HEIGHT;
    for (unsigned index = dialog->control_count; index; --index) {
        cell_rect rect;
        if (xxemul_win16_get_dialog_control(emulator, (uint16_t)(index - 1u), control) && actionable_control(control, &rect) &&
            column >= rect.left && column < rect.right && row >= rect.top && row < rect.bottom) return 1;
    }
    return 0;
}

static int focused_resource_control(const win16_display *display, const xxemul *emulator,
                                    const xxemul_win16_resource_dialog *dialog, xxemul_win16_dialog_control *control)
{
    if (!display->control_focus) return 0;
    for (uint16_t index = 0; index < dialog->control_count; ++index) {
        cell_rect rect;
        if (xxemul_win16_get_dialog_control(emulator, index, control) && display->control_focus == 1u + control->id)
            return actionable_control(control, &rect);
    }
    return 0;
}

static xxemul_status resource_input(win16_display *display, xxemul *emulator, const xxemul_input_event *event)
{
    xxemul_win16_resource_dialog dialog;
    if (!xxemul_win16_get_resource_dialog(emulator, &dialog)) {
        display->resource = 0;
        return XXEMUL_STATUS_OK;
    }
    if (display->resource != 1u + dialog.resource_id) {
        display->resource = 1u + dialog.resource_id;
        display->control_focus = display->control_press = 0;
        display->replace_text = 0;
    }
    xxemul_win16_dialog_control control;
    if (event->type == XXEMUL_INPUT_POINTER_BUTTON && event->button == 1u) {
        unsigned hovered = resource_control_at(display, emulator, &dialog, &control) ? 1u + control.id : 0u;
        if (event->pressed) {
            display->control_press = display->control_focus = hovered;
            display->replace_text = 0;
            return XXEMUL_STATUS_OK;
        }
        unsigned pressed = display->control_press;
        display->control_press = 0;
        if (hovered && hovered == pressed && (control.class_atom == WIN16_BUTTON || control.class_atom == XXEMUL_WIN16_CUSTOM_CONTROL)) {
            xxemul_status status = xxemul_win16_dialog_click(emulator, control.id);
            if (status == XXEMUL_STATUS_OK) display->resource = 0;
            return status;
        }
        return XXEMUL_STATUS_OK;
    }
    if (!focused_resource_control(display, emulator, &dialog, &control)) return XXEMUL_STATUS_OK;
    if (control.class_atom == WIN16_BUTTON && event->type == XXEMUL_INPUT_KEY && event->pressed &&
        (event->key == 0x28u || event->key == 0x2cu || event->key == 0x58u)) {
        xxemul_status status = xxemul_win16_dialog_click(emulator, control.id);
        if (status == XXEMUL_STATUS_OK) display->resource = 0;
        return status;
    }
    if (control.class_atom != WIN16_EDIT) return XXEMUL_STATUS_OK;
    if (event->type == XXEMUL_INPUT_KEY && event->pressed && event->key == 0x04u && (event->modifiers & XXEMUL_MOD_CTRL)) {
        display->replace_text = 1;
        return XXEMUL_STATUS_OK;
    }
    size_t length = display->replace_text ? 0u : strlen(control.text);
    if (event->type == XXEMUL_INPUT_TEXT && event->codepoint >= 0x20u && event->codepoint <= 0x7eu &&
        !(event->modifiers & (XXEMUL_MOD_CTRL | XXEMUL_MOD_ALT))) {
        if (length == sizeof(control.text) - 1u) return XXEMUL_STATUS_OK;
        control.text[length++] = (char)event->codepoint;
    } else if (event->type == XXEMUL_INPUT_KEY && event->pressed && event->key == 0x2au) {
        if (length) --length;
    } else {
        return XXEMUL_STATUS_OK;
    }
    control.text[length] = 0;
    display->replace_text = 0;
    return xxemul_win16_dialog_set_text(emulator, control.id, control.text);
}

xxemul_status win16_display_input(win16_display *display, xxemul *emulator, const xxemul_input_event *event)
{
    if (!event) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (event->type == XXEMUL_INPUT_RESET) {
        *display = (win16_display){0};
        return xxemul_win16_device_input(emulator, event);
    }
    if (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE) {
        display->pointer_x = event->x;
        display->pointer_y = event->y;
        display->pointer_visible = 1;
        return xxemul_win16_device_input(emulator, event);
    }
    xxemul_win16_dialog dialog;
    xxemul_win16_resource_dialog resource;
    if (!xxemul_win16_get_dialog(emulator, &dialog) && !xxemul_win16_get_resource_dialog(emulator, &resource))
        return xxemul_win16_device_input(emulator, event);
    if (!xxemul_win16_get_dialog(emulator, &dialog)) return resource_input(display, emulator, event);
    uint16_t focused = find_button(&dialog, display->focused_button) ? display->focused_button : dialog.default_button;
    uint16_t chosen = 0;
    if (event->type == XXEMUL_INPUT_POINTER_BUTTON && event->button == 1) {
        uint16_t hovered = pointer_button(display, &dialog);
        if (event->pressed) {
            display->pressed_button = hovered;
            if (hovered) display->focused_button = hovered;
        } else {
            if (display->pressed_button == hovered) chosen = hovered;
            display->pressed_button = 0;
        }
    } else if (event->type == XXEMUL_INPUT_TEXT && event->codepoint >= 33) {
        chosen = win16_dialog_key(&dialog, event->codepoint);
    } else if (event->type == XXEMUL_INPUT_KEY && event->pressed) {
        switch (event->key) {
        case 0x28: case 0x2c: case 0x58: chosen = focused; break;
        case 0x29: chosen = win16_dialog_key(&dialog, 27); break;
        case 0x2b: case 0x4f: case 0x50: {
            const dialog_button *buttons[BUTTON_LIMIT];
            unsigned count = dialog_buttons(&dialog, buttons);
            unsigned index = 0;
            while (index < count && buttons[index]->id != focused) ++index;
            int previous = event->key == 0x50 || (event->key == 0x2b && (event->modifiers & XXEMUL_MOD_SHIFT));
            if (count) display->focused_button = buttons[(index + (previous ? count - 1 : 1)) % count]->id;
            break;
        }
        }
    }
    if (!chosen) return XXEMUL_STATUS_OK;
    display->focused_button = display->pressed_button = 0;
    return xxemul_win16_respond_dialog(emulator, chosen);
}

typedef uint8_t screen_cells[ROWS][COLS][2];

static void cell(screen_cells cells, unsigned x, unsigned y, uint8_t character, uint8_t color)
{
    cells[y][x][0] = character;
    cells[y][x][1] = color;
}

static void area(screen_cells cells, unsigned left, unsigned top, unsigned right, unsigned bottom, uint8_t color)
{
    for (unsigned y = top; y < bottom; ++y)
        for (unsigned x = left; x < right; ++x) cell(cells, x, y, ' ', color);
}

static void text_line(screen_cells cells, unsigned x, unsigned y, unsigned end, const char *text, uint8_t color)
{
    for (; x < end && *text && *text != '\r' && *text != '\n'; ++x, ++text)
        cell(cells, x, y, (uint8_t)*text, color);
}

static void wrapped_text(screen_cells cells, const cell_rect *rect, const char *text)
{
    unsigned x = rect->left, y = rect->top;
    for (; *text && y < rect->bottom; ++text) {
        if (*text == '\r' && text[1] == '\n') continue;
        int newline = *text == '\r' || *text == '\n';
        if (newline || x == rect->right) {
            x = rect->left;
            if (++y == rect->bottom) break;
            if (newline) continue;
        }
        cell(cells, x++, y, (uint8_t)*text, 0x70);
    }
}

static void draw_dialog_box(screen_cells cells, const char *caption)
{
    area(cells, BOX_LEFT + 1, BOX_TOP + 1, BOX_RIGHT + 1, BOX_BOTTOM + 1, 0x00);
    area(cells, BOX_LEFT, BOX_TOP, BOX_RIGHT, BOX_BOTTOM, 0x70);
    if (*caption) {
        area(cells, BOX_LEFT, BOX_TOP, BOX_RIGHT, BOX_TOP + 1, 0x1f);
        text_line(cells, BOX_LEFT + 2, BOX_TOP, BOX_RIGHT - 2, caption, 0x1f);
    }
}

static void draw_resource(const win16_display *display, const xxemul *emulator, screen_cells cells,
                          const xxemul_win16_resource_dialog *dialog)
{
    draw_dialog_box(cells, dialog->caption);
    for (uint16_t index = 0; index < dialog->control_count; ++index) {
        xxemul_win16_dialog_control control;
        cell_rect rect;
        if (!xxemul_win16_get_dialog_control(emulator, index, &control) || !resource_rect(&control, &rect)) continue;
        if (control.class_atom == WIN16_STATIC) {
            wrapped_text(cells, &rect, control.text);
            continue;
        }
        if (control.class_atom != WIN16_BUTTON && control.class_atom != WIN16_EDIT &&
            control.class_atom != XXEMUL_WIN16_CUSTOM_CONTROL) continue;
        int focused = display->resource == 1u + dialog->resource_id && display->control_focus == 1u + control.id;
        uint8_t color = !control.enabled ? 0x78 : focused ? 0x1f : control.class_atom == WIN16_EDIT ? 0xf0 : 0x70;
        area(cells, rect.left, rect.top, rect.right, rect.bottom, color);
        unsigned width = rect.right - rect.left;
        unsigned row = rect.top + (rect.bottom - rect.top - 1u) / 2u;
        size_t length = strlen(control.text);
        if (control.class_atom == WIN16_BUTTON && width >= 4u) {
            unsigned left = rect.left + (length + 2u < width ? (width - (unsigned)length) / 2u : 1u);
            cell(cells, rect.left, row, '[', color);
            cell(cells, rect.right - 1u, row, ']', color);
            text_line(cells, left, row, rect.right - 1u, control.text, color);
        } else {
            const char *text = control.text + (focused && length > width ? length - width : 0u);
            text_line(cells, rect.left, row, rect.right, text, color);
        }
    }
}

static xxemul_status publish_resource_frame(const xxemul *emulator, const xxemul_win16_resource_dialog *dialog,
                                            xxemul_devices *devices, xxemul_video_frame *frame)
{
    uint32_t *raster = NULL;
    for (uint16_t index = 0; index < dialog->control_count; ++index) {
        xxemul_win16_dialog_control control;
        cell_rect rect;
        unsigned width, height;
        const uint32_t *pixels = xxemul_win16_get_control_pixels(emulator, index, &width, &height);
        if (!pixels || !xxemul_win16_get_dialog_control(emulator, index, &control) || !resource_rect(&control, &rect)) continue;
        if (!raster) {
            raster = malloc((size_t)GUEST_VGA_WIDTH * GUEST_VGA_HEIGHT * sizeof(*raster));
            if (!raster) return XXEMUL_STATUS_OUT_OF_MEMORY;
            xxemul_video_frame base = *frame;
            base.cursor.visible = 0;
            xxemul_status status = xxemul_video_render_argb(&base, raster, GUEST_VGA_WIDTH, NULL, NULL);
            if (status != XXEMUL_STATUS_OK) { free(raster); return status; }
        }
        unsigned raster_width = (rect.right - rect.left) * CELL_WIDTH;
        unsigned raster_height = (rect.bottom - rect.top) * CELL_HEIGHT;
        unsigned top = rect.top * CELL_HEIGHT + (GUEST_VGA_HEIGHT - ROWS * CELL_HEIGHT) / 2u;
        unsigned left = rect.left * CELL_WIDTH;
        for (unsigned y = 0; y < raster_height; ++y) {
            const uint32_t *row = pixels + (size_t)(y * height / raster_height) * width;
            uint32_t *out = raster + (size_t)(top + y) * GUEST_VGA_WIDTH + left;
            for (unsigned x = 0; x < raster_width; ++x) {
                uint32_t pixel = row[x * width / raster_width];
                if (pixel >> 24u) out[x] = pixel;
            }
        }
    }
    if (raster) {
        frame->format = XXEMUL_VIDEO_ARGB32;
        frame->width = GUEST_VGA_WIDTH;
        frame->height = GUEST_VGA_HEIGHT;
        frame->stride = GUEST_VGA_WIDTH * sizeof(*raster);
        frame->pixels = raster;
    }
    xxemul_status status = xxemul_devices_publish_frame(devices, frame);
    free(raster);
    return status;
}

/* The windows the program draws itself. Returns zero when there are none. */
static int publish_screen(const win16_display *display, const xxemul *emulator, xxemul_devices *devices, xxemul_status *status)
{
    uint32_t *pixels = malloc((size_t)XXEMUL_WIN16_SCREEN_WIDTH * XXEMUL_WIN16_SCREEN_HEIGHT * sizeof(*pixels));
    int arrow = 0;
    if (!pixels || !xxemul_win16_render_screen(emulator, pixels, &arrow)) {
        free(pixels);
        return 0;
    }
    xxemul_video_frame frame = {
        .format = XXEMUL_VIDEO_ARGB32,
        .width = XXEMUL_WIN16_SCREEN_WIDTH, .height = XXEMUL_WIN16_SCREEN_HEIGHT,
        .stride = XXEMUL_WIN16_SCREEN_WIDTH * sizeof(*pixels), .aspect_width = 4, .aspect_height = 3,
        .pixels = pixels,
        .cursor = {.x = display->pointer_x, .y = display->pointer_y, .visible = arrow && display->pointer_visible}
    };
    *status = xxemul_devices_publish_frame(devices, &frame);
    free(pixels);
    return 1;
}

xxemul_status win16_display_publish(const win16_display *display, const xxemul *emulator, xxemul_devices *devices)
{
    screen_cells cells;
    area(cells, 0, 0, COLS, ROWS, 0x30);
    xxemul_win16_dialog dialog;
    int message_box = xxemul_win16_get_dialog(emulator, &dialog);
    xxemul_win16_resource_dialog resource;
    int have_resource = !message_box && xxemul_win16_get_resource_dialog(emulator, &resource);
    xxemul_status screen_status;
    if (!message_box && !have_resource && publish_screen(display, emulator, devices, &screen_status)) return screen_status;
    if (have_resource) {
        draw_resource(display, emulator, cells, &resource);
    } else if (message_box || xxemul_win16_get_window(emulator, &dialog)) {
        draw_dialog_box(cells, dialog.caption);
        wrapped_text(cells, &(cell_rect){BOX_LEFT + 3, BOX_TOP + 3, BOX_RIGHT - 3, BUTTON_ROW - 1}, dialog.text);

        uint16_t focus = find_button(&dialog, display->focused_button) ? display->focused_button : dialog.default_button;
        const dialog_button *buttons[BUTTON_LIMIT];
        unsigned count = dialog_buttons(&dialog, buttons);
        for (unsigned i = 0; i < count; ++i) {
            unsigned left = button_left(count, i);
            uint8_t color = buttons[i]->id == focus ? 0x1f : 0x70;
            area(cells, left, BUTTON_ROW, left + BUTTON_WIDTH, BUTTON_ROW + 1, color);
            cell(cells, left, BUTTON_ROW, '[', color);
            cell(cells, left + BUTTON_WIDTH - 1, BUTTON_ROW, ']', color);
            unsigned label_width = (unsigned)strlen(buttons[i]->label);
            text_line(cells, left + (BUTTON_WIDTH - label_width) / 2, BUTTON_ROW, left + BUTTON_WIDTH - 1, buttons[i]->label, color);
        }
    }
    xxemul_video_frame frame = {
        .format = XXEMUL_VIDEO_TEXT_VGA,
        .width = COLS, .height = ROWS,
        .stride = sizeof(cells[0]), .aspect_width = 4, .aspect_height = 3,
        .pixels = cells,
        .cursor = {.x = display->pointer_x, .y = display->pointer_y, .visible = display->pointer_visible}
    };
    if (have_resource) return publish_resource_frame(emulator, &resource, devices, &frame);
    return xxemul_devices_publish_frame(devices, &frame);
}
