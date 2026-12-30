/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"
#include "xxemul_win16_messages.h"

#include <xxemul/xxemul_devices.h>

#include <string.h>

/* The guest's desktop: visible windows composed into one picture, and host mouse and keyboard
 * events turned into Windows messages. */

enum {
    SCREEN_WIDTH = XXEMUL_WIN16_SCREEN_WIDTH, SCREEN_HEIGHT = XXEMUL_WIN16_SCREEN_HEIGHT,
    DESKTOP = 0x0101, SIBLING_LIMIT = 128, DEPTH_LIMIT = 16,
    GET_NEXT = 2, GET_CHILD = 5,
    RT_CURSOR = 1, RT_GROUP_CURSOR = 12, MODULE_CURSOR_BASE = 0x0260, ARROW_CURSOR = 0x0280,

    WM_KEYDOWN = 0x0100, WM_KEYUP = 0x0101, WM_CHAR = 0x0102, WM_SYSKEYDOWN = 0x0104, WM_SYSKEYUP = 0x0105,
    WM_MOUSEMOVE = 0x0200, WM_LBUTTONDOWN = 0x0201,
    MK_LBUTTON = 1, MK_RBUTTON = 2, MK_SHIFT = 4, MK_CONTROL = 8, MK_MBUTTON = 16,
    VK_LBUTTON = 1, VK_RBUTTON = 2, VK_MBUTTON = 4, VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12,
    CS_DBLCLKS = 8, DOUBLE_CLICK_MS = 500, DOUBLE_CLICK_DISTANCE = 4
};

static const uint32_t desktop_color = UINT32_C(0xff008080), caption_color = UINT32_C(0xff000080);

typedef struct screen_rect {
    int32_t left, top, right, bottom;
} screen_rect;

static screen_rect intersect(screen_rect a, const int32_t b[4])
{
    if (b[0] > a.left) a.left = b[0];
    if (b[1] > a.top) a.top = b[1];
    if (b[2] < a.right) a.right = b[2];
    if (b[3] < a.bottom) a.bottom = b[3];
    return a;
}

static xxemul_win16 *window_task(xxemul_win16 *task, uint16_t handle)
{
    for (; task; task = task->child ? task->child->win16 : NULL)
        if (handle && (handle == task->window_handle || win16_resource_window_exists(task, handle))) return task;
    return NULL;
}

static void fill(uint32_t *pixels, screen_rect area, uint32_t color)
{
    for (int32_t y = area.top; y < area.bottom; ++y)
        for (int32_t x = area.left; x < area.right; ++x) pixels[y * SCREEN_WIDTH + x] = color;
}

static void draw_window(xxemul_win16 *root, uint16_t handle, screen_rect clip, uint32_t *pixels, unsigned depth, int *drawn);

/* Siblings come front to back. The last one is painted first. */
static void draw_children(xxemul_win16 *root, uint16_t parent, screen_rect clip, uint32_t *pixels, unsigned depth, int *drawn)
{
    uint16_t siblings[SIBLING_LIMIT];
    unsigned count = 0u;
    if (depth == DEPTH_LIMIT) return;
    for (uint16_t handle = win16_related_window(root, parent, GET_CHILD); handle && count < SIBLING_LIMIT;
         handle = win16_related_window(root, handle, GET_NEXT)) siblings[count++] = handle;
    while (count) draw_window(root, siblings[--count], clip, pixels, depth + 1u, drawn);
}

static void draw_window(xxemul_win16 *root, uint16_t handle, screen_rect clip, uint32_t *pixels, unsigned depth, int *drawn)
{
    const xxemul_win16 *task = window_task(root, handle);
    win16_window_look look;
    int32_t rect[4];
    if (!task || !win16_get_window_look(task, handle, &look) || !look.visible ||
        !win16_resource_window_rect(task, handle, 1, rect)) return;
    screen_rect area = intersect(clip, rect);
    if (area.left >= area.right || area.top >= area.bottom) return;
    screen_rect client = area;
    if (client.top < rect[1] + look.caption_height) client.top = rect[1] + look.caption_height;
    if (look.background) fill(pixels, client, look.background);
    if (look.caption_height) {
        screen_rect caption = area;
        if (caption.bottom > client.top) caption.bottom = client.top;
        fill(pixels, caption, task->flash_window == handle ? UINT32_C(0xff808080) : caption_color);
    }
    unsigned width, height;
    const uint32_t *source = win16_window_pixels(task, handle, &width, &height);
    if (source) {
        *drawn = 1;
        for (int32_t y = area.top; y < area.bottom && y - rect[1] < (int32_t)height; ++y) {
            const uint32_t *row = source + (size_t)(y - rect[1]) * width;
            for (int32_t x = area.left; x < area.right && x - rect[0] < (int32_t)width; ++x)
                if (row[x - rect[0]] >> 24u) pixels[y * SCREEN_WIDTH + x] = row[x - rect[0]] | UINT32_C(0xff000000);
        }
    }
    int bounds[4] = {area.left, area.top, area.right, area.bottom};
    if (win16_menu_bar(task, handle, rect[0], rect[1] + look.caption_height, bounds, pixels)) {
        *drawn = 1;
        int top = rect[1] + look.caption_height + win16_menu_height(task, handle);
        if (client.top < top) client.top = top;
    }
    if (task->caret.window == handle && !task->caret.hidden) {
        const int32_t origin[] = {rect[0] + task->caret.x,
            rect[1] + look.caption_height + win16_menu_height(task, handle) + task->caret.y};
        win16_draw_caret(task, pixels, origin, client.left, client.top, client.right, client.bottom);
        *drawn = 1;
    }
    draw_children(root, handle, client, pixels, depth, drawn);
}

/* A monochrome cursor holds its hot spot, a DIB header, two colors, then the XOR and AND masks. */
static int draw_module_cursor(const xxemul_win16 *task, uint32_t *pixels)
{
    unsigned index = (unsigned)task->current_cursor - MODULE_CURSOR_BASE;
    if (index >= sizeof(task->module_cursors) / sizeof(task->module_cursors[0]) || !task->module_cursors[index].module) return 0;
    const win16_resources *resources = win16_module_resources(task, task->module_cursors[index].module);
    size_t size;
    const uint8_t *group = win16_resource_data(resources, task->module_cursors[index].resource, &size, NULL);
    if (!group || size < 20u) return 0;
    uint16_t image = win16_resource_find(resources, RT_CURSOR, NULL, win16_u16(group + 18u), NULL);
    const uint8_t *data = win16_resource_data(resources, image, &size, NULL);
    if (!data || size < 44u || win16_u32(data + 4u) != 40u || win16_u16(data + 18u) != 1u) return 0;
    int32_t width = (int32_t)win16_u32(data + 8u), height = (int32_t)win16_u32(data + 12u) / 2;
    if (width <= 0 || width > 64 || height <= 0 || height > 64) return 0;
    size_t stride = ((size_t)width + 31u) / 32u * 4u, mask = stride * (size_t)height;
    if (size < 52u + 2u * mask) return 0;
    const uint8_t *xor_bits = data + 52u, *and_bits = xor_bits + mask;
    int32_t left = task->pointer_x - win16_u16(data), top = task->pointer_y - win16_u16(data + 2u);
    for (int32_t y = 0; y < height; ++y) {
        if (top + y < 0 || top + y >= SCREEN_HEIGHT) continue;
        size_t row = (size_t)(height - 1 - y) * stride;
        for (int32_t x = 0; x < width; ++x) {
            if (left + x < 0 || left + x >= SCREEN_WIDTH) continue;
            uint32_t *pixel = pixels + (top + y) * SCREEN_WIDTH + left + x;
            unsigned bit = 0x80u >> (x & 7);
            if (!(and_bits[row + (size_t)x / 8u] & bit)) *pixel = UINT32_C(0xff000000);
            if (xor_bits[row + (size_t)x / 8u] & bit) *pixel ^= UINT32_C(0x00ffffff);
        }
    }
    return 1;
}

int xxemul_win16_render_screen(const xxemul *emulator, uint32_t *pixels, int *arrow)
{
    if (!emulator || !emulator->win16 || !pixels) return 0;
    xxemul_win16 *root = emulator->win16;
    int drawn = 0;
    screen_rect screen = {0, 0, SCREEN_WIDTH, SCREEN_HEIGHT};
    fill(pixels, screen, desktop_color);
    draw_children(root, DESKTOP, screen, pixels, 0u, &drawn);
    const xxemul_win16 *task = xxemul_win16_focused_task(emulator);
    if (task->popup) win16_draw_popup(task, pixels);
    else if (!drawn) return 0;
    int visible = task->cursor_count >= 0 && task->current_cursor;
    if (visible && draw_module_cursor(task, pixels)) visible = 0;
    if (arrow) *arrow = visible;
    return 1;
}

xxemul_status xxemul_win16_set_real_time(xxemul *emulator, int enabled)
{
    if (!emulator || !emulator->win16) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->win16->real_time = enabled != 0;
    return XXEMUL_STATUS_OK;
}

static uint16_t window_at(xxemul_win16 *root, uint16_t parent, int32_t x, int32_t y, unsigned depth)
{
    if (depth == DEPTH_LIMIT) return 0u;
    unsigned count = 0u;
    for (uint16_t handle = win16_related_window(root, parent, GET_CHILD); handle && count < SIBLING_LIMIT;
         handle = win16_related_window(root, handle, GET_NEXT), ++count) {
        const xxemul_win16 *task = window_task(root, handle);
        win16_window_look look;
        int32_t rect[4];
        if (!task || !win16_get_window_look(task, handle, &look) || !look.visible || look.disabled ||
            !win16_resource_window_rect(task, handle, 1, rect) ||
            x < rect[0] || y < rect[1] || x >= rect[2] || y >= rect[3]) continue;
        uint16_t child = y < rect[1] + look.caption_height + win16_menu_height(task, handle) ?
            0u : window_at(root, handle, x, y, depth + 1u);
        return child ? child : handle;
    }
    return 0u;
}

static uint16_t button_flags(const xxemul_win16 *task)
{
    return (uint16_t)((task->key_state[VK_LBUTTON] & 0x80u ? MK_LBUTTON : 0) | (task->key_state[VK_RBUTTON] & 0x80u ? MK_RBUTTON : 0) |
                      (task->key_state[VK_MBUTTON] & 0x80u ? MK_MBUTTON : 0) | (task->key_state[VK_SHIFT] & 0x80u ? MK_SHIFT : 0) |
                      (task->key_state[VK_CONTROL] & 0x80u ? MK_CONTROL : 0));
}

static xxemul_status post_mouse(xxemul_win16 *root, uint16_t id, unsigned button)
{
    xxemul_win16 *focused = xxemul_win16_focused_task(root->cpu);
    if (focused->popup) {
        win16_menu_button(focused, 0u, focused->pointer_x, focused->pointer_y, id);
        return XXEMUL_STATUS_OK;
    }
    uint16_t handle = focused->window_capture;
    int captured = handle != 0u;
    if (!captured) handle = window_at(root, DESKTOP, focused->pointer_x, focused->pointer_y, 0u);
    xxemul_win16 *task = window_task(root, handle);
    int32_t origin[2];
    if (!task || !win16_window_client_origin(task, handle, origin)) return XXEMUL_STATUS_OK;
    int32_t x = task->pointer_x - origin[0], y = task->pointer_y - origin[1];
    if (!captured && y < 0) {
        win16_menu_button(task, handle, task->pointer_x, task->pointer_y, id);
        return XXEMUL_STATUS_OK;
    }
    win16_window_look look;
    if (!win16_get_window_look(task, handle, &look)) return XXEMUL_STATUS_OK;
    if (!captured && look.cursor && id == WM_MOUSEMOVE) task->current_cursor = look.cursor;
    uint32_t now = win16_tick_count(task);
    if (button && id == WM_LBUTTONDOWN + 3u * (button - 1u)) {
        int32_t dx = task->pointer_x - task->click_x, dy = task->pointer_y - task->click_y;
        if ((look.class_style & CS_DBLCLKS) && task->click_window == handle && task->click_button == button &&
            now - task->click_time <= DOUBLE_CLICK_MS && dx * dx <= DOUBLE_CLICK_DISTANCE * DOUBLE_CLICK_DISTANCE &&
            dy * dy <= DOUBLE_CLICK_DISTANCE * DOUBLE_CLICK_DISTANCE) {
            id = (uint16_t)(id + 2u);
            task->click_window = 0u;
        } else {
            task->click_window = handle;
            task->click_button = (uint8_t)button;
            task->click_time = now;
            task->click_x = task->pointer_x;
            task->click_y = task->pointer_y;
        }
    }
    win16_message message = {.hwnd = handle, .id = id, .wparam = button_flags(task), .time = now,
        .lparam = (uint32_t)(uint16_t)y << 16u | (uint16_t)x, .x = task->pointer_x, .y = task->pointer_y, .mouse_input = 1u};
    win16_message_queue *queue = &task->messages;
    if (id == WM_MOUSEMOVE) {
        win16_message *last = queue->count ? &queue->entries[queue->count - 1u] : NULL;
        if (last && last->mouse_input && last->id == id && last->hwnd == handle) *last = message;
        else (void)win16_messages_post(queue, &message); /* a full queue drops motion, as Windows does */
        return XXEMUL_STATUS_OK;
    }
    return win16_messages_post(queue, &message) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

/* USB keyboard usage to virtual key and set 1 scan code. Bit 8 marks an extended key. */
static uint16_t virtual_key(uint16_t usage, uint16_t *scan)
{
    static const uint8_t letters[26] = {0x1e, 0x30, 0x2e, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
                                        0x31, 0x18, 0x19, 0x10, 0x13, 0x1f, 0x14, 0x16, 0x2f, 0x11, 0x2d, 0x15, 0x2c};
    static const uint16_t others[][3] = {
        {0x28, 0x0d, 0x1c}, {0x29, 0x1b, 0x01}, {0x2a, 0x08, 0x0e}, {0x2b, 0x09, 0x0f}, {0x2c, 0x20, 0x39},
        {0x2d, 0xbd, 0x0c}, {0x2e, 0xbb, 0x0d}, {0x2f, 0xdb, 0x1a}, {0x30, 0xdd, 0x1b}, {0x31, 0xdc, 0x2b},
        {0x33, 0xba, 0x27}, {0x34, 0xde, 0x28}, {0x35, 0xc0, 0x29}, {0x36, 0xbc, 0x33}, {0x37, 0xbe, 0x34},
        {0x38, 0xbf, 0x35}, {0x39, 0x14, 0x3a}, {0x44, 0x7a, 0x57}, {0x45, 0x7b, 0x58}, {0x47, 0x91, 0x46},
        {0x48, 0x13, 0x45}, {0x49, 0x2d, 0x152}, {0x4a, 0x24, 0x147}, {0x4b, 0x21, 0x149}, {0x4c, 0x2e, 0x153},
        {0x4d, 0x23, 0x14f}, {0x4e, 0x22, 0x151}, {0x4f, 0x27, 0x14d}, {0x50, 0x25, 0x14b}, {0x51, 0x28, 0x150},
        {0x52, 0x26, 0x148}, {0x53, 0x90, 0x145}, {0x54, 0x6f, 0x135}, {0x55, 0x6a, 0x37}, {0x56, 0x6d, 0x4a},
        {0x57, 0x6b, 0x4e}, {0x58, 0x0d, 0x11c}, {0x59, 0x61, 0x4f}, {0x5a, 0x62, 0x50}, {0x5b, 0x63, 0x51},
        {0x5c, 0x64, 0x4b}, {0x5d, 0x65, 0x4c}, {0x5e, 0x66, 0x4d}, {0x5f, 0x67, 0x47}, {0x60, 0x68, 0x48},
        {0x61, 0x69, 0x49}, {0x62, 0x60, 0x52}, {0x63, 0x6e, 0x53}, {0x64, 0xe2, 0x56},
        {0xe0, 0x11, 0x1d}, {0xe1, 0x10, 0x2a}, {0xe2, 0x12, 0x38}, {0xe4, 0x11, 0x11d}, {0xe5, 0x10, 0x36}, {0xe6, 0x12, 0x138}
    };
    if (usage >= 0x04u && usage <= 0x1du) {
        *scan = letters[usage - 0x04u];
        return (uint16_t)('A' + usage - 0x04u);
    }
    if (usage >= 0x1eu && usage <= 0x27u) {
        *scan = (uint16_t)(usage - 0x1eu + 2u);
        return (uint16_t)(usage == 0x27u ? '0' : '1' + usage - 0x1eu);
    }
    if (usage >= 0x3au && usage <= 0x43u) {
        *scan = (uint16_t)(usage - 0x3au + 0x3bu);
        return (uint16_t)(0x70u + usage - 0x3au);
    }
    for (size_t i = 0u; i < sizeof(others) / sizeof(others[0]); ++i) {
        if (others[i][0] != usage) continue;
        *scan = others[i][2];
        return others[i][1];
    }
    return 0u;
}

static uint16_t keyboard_window(const xxemul_win16 *task)
{
    return task->window_focus ? task->window_focus : task->window_active ? task->window_active : task->window_handle;
}

static xxemul_status post_key(xxemul_win16 *task, uint16_t id, uint16_t key, uint32_t lparam)
{
    win16_message message = {.hwnd = keyboard_window(task), .id = id, .wparam = key, .lparam = lparam,
        .time = win16_tick_count(task), .x = task->pointer_x, .y = task->pointer_y};
    if (!message.hwnd) return XXEMUL_STATUS_OK;
    return win16_messages_post(&task->messages, &message) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static xxemul_status key_input(xxemul_win16 *task, const xxemul_input_event *event)
{
    uint16_t scan = 0u, key = virtual_key(event->key, &scan);
    if (!key) return XXEMUL_STATUS_OK;
    /* A key press may add a character message too. */
    if (task->messages.count + 2u > WIN16_MESSAGE_QUEUE_CAPACITY) return XXEMUL_STATUS_LIMIT_REACHED;
    int was_down = (task->key_state[key] & 0x80u) != 0u;
    if (event->pressed) task->key_state[key] = (uint8_t)(0x80u | ((task->key_state[key] ^ (was_down ? 0u : 1u)) & 1u));
    else task->key_state[key] &= 1u;
    int alt = (task->key_state[VK_MENU] & 0x80u) != 0u && !(task->key_state[VK_CONTROL] & 0x80u);
    uint32_t lparam = 1u | (uint32_t)scan << 16u | (alt ? UINT32_C(0x20000000) : 0u) |
                      (was_down ? UINT32_C(0x40000000) : 0u) | (event->pressed ? 0u : UINT32_C(0x80000000));
    int system = alt || key == VK_MENU;
    if (event->pressed) task->last_key_lparam = lparam;
    if (event->pressed && win16_menu_key(task, key, alt)) return XXEMUL_STATUS_OK;
    if (task->popup) return XXEMUL_STATUS_OK;
    uint16_t id = event->pressed ? (system ? WM_SYSKEYDOWN : WM_KEYDOWN) : (system ? WM_SYSKEYUP : WM_KEYUP);
    xxemul_status status = post_key(task, id, key, lparam);
    if (status == XXEMUL_STATUS_OK && event->pressed && !system && (key == 0x0du || key == 0x08u || key == 0x09u || key == 0x1bu))
        status = post_key(task, WM_CHAR, key, lparam);
    return status;
}

/* Windows 1252 for the characters a Western European keyboard types. */
static uint16_t ansi_character(uint32_t codepoint)
{
    if (codepoint < 0x80u || (codepoint >= 0xa0u && codepoint <= 0xffu)) return (uint16_t)codepoint;
    switch (codepoint) {
    case 0x20acu: return 0x80u;
    case 0x0152u: return 0x8cu;
    case 0x0153u: return 0x9cu;
    default: return 0u;
    }
}

xxemul_status xxemul_win16_device_input(xxemul *emulator, const xxemul_input_event *event)
{
    static const uint8_t button_keys[] = {0u, VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    if (!emulator || !emulator->win16 || !event) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_win16 *root = emulator->win16, *focused = xxemul_win16_focused_task(emulator);
    switch (event->type) {
    case XXEMUL_INPUT_RESET:
        for (xxemul_win16 *task = root; task; task = task->child ? task->child->win16 : NULL)
            for (unsigned key = 0u; key < sizeof(task->key_state); ++key) task->key_state[key] &= 1u;
        return XXEMUL_STATUS_OK;
    case XXEMUL_INPUT_POINTER_ABSOLUTE: {
        int32_t x = event->x < 0 ? 0 : event->x >= SCREEN_WIDTH ? SCREEN_WIDTH - 1 : event->x;
        int32_t y = event->y < 0 ? 0 : event->y >= SCREEN_HEIGHT ? SCREEN_HEIGHT - 1 : event->y;
        for (xxemul_win16 *task = root; task; task = task->child ? task->child->win16 : NULL) {
            task->pointer_x = (int16_t)x;
            task->pointer_y = (int16_t)y;
        }
        return post_mouse(root, WM_MOUSEMOVE, 0u);
    }
    case XXEMUL_INPUT_POINTER_BUTTON: {
        if (!event->button || event->button >= sizeof(button_keys)) return XXEMUL_STATUS_OK;
        uint8_t *state = &focused->key_state[button_keys[event->button]], previous = *state;
        *state = event->pressed ? (uint8_t)(0x80u | ((previous ^ 1u) & 1u)) : (uint8_t)(previous & 1u);
        xxemul_status status = post_mouse(root, (uint16_t)(WM_LBUTTONDOWN + 3u * (event->button - 1u) + (event->pressed ? 0u : 1u)),
                                          event->button);
        if (status != XXEMUL_STATUS_OK) *state = previous;
        return status;
    }
    case XXEMUL_INPUT_KEY: return key_input(focused, event);
    case XXEMUL_INPUT_TEXT: {
        if (focused->popup) return XXEMUL_STATUS_OK;
        uint16_t character = ansi_character(event->codepoint);
        if (character < 0x20u || character == 0x7fu || (event->modifiers & (XXEMUL_MOD_CTRL | XXEMUL_MOD_ALT)) == XXEMUL_MOD_CTRL)
            return XXEMUL_STATUS_OK;
        return post_key(focused, WM_CHAR, character, focused->last_key_lparam ? focused->last_key_lparam : 1u);
    }
    default: return XXEMUL_STATUS_OK;
    }
}
