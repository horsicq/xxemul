/* SPDX-License-Identifier: MIT */
#include "xxemul_internal.h"

#include <xxfclib/codepages/xx_codepage.h>
#include <string.h>

static const uint8_t keyboard_scan[0x69] = {
    [0x04] = 0x1e, [0x05] = 0x30, [0x06] = 0x2e, [0x07] = 0x20, [0x08] = 0x12, [0x09] = 0x21, [0x0a] = 0x22,
    [0x0b] = 0x23, [0x0c] = 0x17, [0x0d] = 0x24, [0x0e] = 0x25, [0x0f] = 0x26, [0x10] = 0x32, [0x11] = 0x31,
    [0x12] = 0x18, [0x13] = 0x19, [0x14] = 0x10, [0x15] = 0x13, [0x16] = 0x1f, [0x17] = 0x14, [0x18] = 0x16,
    [0x19] = 0x2f, [0x1a] = 0x11, [0x1b] = 0x2d, [0x1c] = 0x15, [0x1d] = 0x2c,
    [0x1e] = 0x02, [0x1f] = 0x03, [0x20] = 0x04, [0x21] = 0x05, [0x22] = 0x06, [0x23] = 0x07, [0x24] = 0x08,
    [0x25] = 0x09, [0x26] = 0x0a, [0x27] = 0x0b, [0x28] = 0x1c, [0x29] = 0x01, [0x2a] = 0x0e, [0x2b] = 0x0f,
    [0x2c] = 0x39, [0x2d] = 0x0c, [0x2e] = 0x0d, [0x2f] = 0x1a, [0x30] = 0x1b, [0x31] = 0x2b, [0x32] = 0x2b,
    [0x33] = 0x27, [0x34] = 0x28, [0x35] = 0x29, [0x36] = 0x33, [0x37] = 0x34, [0x38] = 0x35,
    [0x3a] = 0x3b, [0x3b] = 0x3c, [0x3c] = 0x3d, [0x3d] = 0x3e, [0x3e] = 0x3f, [0x3f] = 0x40, [0x40] = 0x41,
    [0x41] = 0x42, [0x42] = 0x43, [0x43] = 0x44, [0x44] = 0x85, [0x45] = 0x86,
    [0x49] = 0x52, [0x4a] = 0x47, [0x4b] = 0x49, [0x4c] = 0x53, [0x4d] = 0x4f, [0x4e] = 0x51,
    [0x4f] = 0x4d, [0x50] = 0x4b, [0x51] = 0x50, [0x52] = 0x48, [0x54] = 0x35, [0x55] = 0x37,
    [0x56] = 0x4a, [0x57] = 0x4e, [0x58] = 0x1c, [0x59] = 0x4f, [0x5a] = 0x50, [0x5b] = 0x51,
    [0x5c] = 0x4b, [0x5d] = 0x4c, [0x5e] = 0x4d, [0x5f] = 0x47, [0x60] = 0x48, [0x61] = 0x49,
    [0x62] = 0x52, [0x63] = 0x53, [0x64] = 0x56, [0x67] = 0x0d
};

static uint8_t get_scan(unsigned key)
{
    return key < sizeof(keyboard_scan) ? keyboard_scan[key] : 0;
}

static uint8_t ascii_scan(uint8_t ascii)
{
    static const char digits[] = "1234567890", shifted_digits[] = "!@#$%^&*()";
    static const char punctuation[] = "-=[]\\;'`,./", shifted_punctuation[] = "_+{}|:\"~<>?";
    static const uint8_t punctuation_keys[] = {0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38};
    if (ascii >= 'A' && ascii <= 'Z') ascii = (uint8_t)(ascii + 'a' - 'A');
    if (ascii >= 'a' && ascii <= 'z') return get_scan(ascii - 'a' + 4u);
    if (ascii == ' ') return get_scan(0x2cu);
    for (unsigned i = 0; i < sizeof(digits) - 1u; ++i) {
        if (ascii == digits[i] || ascii == shifted_digits[i]) return get_scan(0x1eu + i);
    }
    for (unsigned i = 0; i < sizeof(punctuation_keys); ++i) {
        if (ascii == punctuation[i] || ascii == shifted_punctuation[i]) return get_scan(punctuation_keys[i]);
    }
    return 0;
}

static void keyboard_modifiers(xxemul *emulator, unsigned key, int pressed, unsigned modifiers)
{
    unsigned sides, flags = emulator->region_data[0x417u] & 0x80u;
    if (key >= 0xe0u && key <= 0xe7u) {
        const unsigned bit = 1u << (key - 0xe0u);
        if (pressed) emulator->dos_hid_modifiers |= (uint8_t)bit;
        else emulator->dos_hid_modifiers &= (uint8_t)~bit;
    }
    sides = emulator->dos_hid_modifiers;
    if (modifiers & XXEMUL_MOD_SHIFT) flags |= (sides & 0x02u ? 2u : 0u) | (sides & 0x20u || !(sides & 0x22u) ? 1u : 0u);
    if (modifiers & XXEMUL_MOD_CTRL) flags |= 4u;
    if (modifiers & XXEMUL_MOD_ALT) flags |= 8u;
    if (modifiers & XXEMUL_MOD_SCROLL_LOCK) flags |= 0x10u;
    if (modifiers & XXEMUL_MOD_NUM_LOCK) flags |= 0x20u;
    if (modifiers & XXEMUL_MOD_CAPS_LOCK) flags |= 0x40u;
    emulator->region_data[0x417u] = (uint8_t)flags;
    emulator->region_data[0x418u] = (uint8_t)((emulator->region_data[0x418u] & 0xfcu) | (sides & 1u) | ((sides & 4u) >> 1u));
}

static xxemul_status keyboard_key(xxemul *emulator, const xxemul_input_event *event)
{
    unsigned key = event->key, modifiers = event->modifiers;
    uint8_t scan = get_scan(key), ascii = 0;
    keyboard_modifiers(emulator, key, event->pressed, modifiers);
    if (!event->pressed) {
        if (scan == emulator->dos_key_hint) emulator->dos_key_hint = 0;
        return XXEMUL_STATUS_OK;
    }
    if (!scan) return XXEMUL_STATUS_OK;

    if (key == 0x28u || key == 0x58u) ascii = modifiers & XXEMUL_MOD_CTRL ? 10u : 13u;
    else if (key == 0x29u) ascii = 27u;
    else if (key == 0x2au) ascii = modifiers & XXEMUL_MOD_CTRL ? 127u : 8u;
    else if (key == 0x2bu) ascii = modifiers & XXEMUL_MOD_SHIFT ? 0u : 9u;
    else if (key >= 0x3au && key <= 0x45u) {
        if (modifiers & XXEMUL_MOD_ALT) scan = (uint8_t)(scan + (key < 0x44u ? 45u : 6u));
        else if (modifiers & XXEMUL_MOD_CTRL) scan = (uint8_t)(scan + (key < 0x44u ? 35u : 4u));
        else if (modifiers & XXEMUL_MOD_SHIFT) scan = (uint8_t)(scan + (key < 0x44u ? 25u : 2u));
    } else if ((key >= 0x04u && key <= 0x38u) || (key >= 0x54u && key <= 0x67u)) {
        if (key >= 0x59u && key <= 0x63u && !(modifiers & XXEMUL_MOD_NUM_LOCK)) {
            /* With Num Lock off the pad sends BIOS navigation keys. */
        } else if ((modifiers & (XXEMUL_MOD_CTRL | XXEMUL_MOD_ALT)) == (XXEMUL_MOD_CTRL | XXEMUL_MOD_ALT) &&
                   (emulator->dos_hid_modifiers & 0x40u)) {
            emulator->dos_key_hint = scan; /* AltGr text. */
            return XXEMUL_STATUS_OK;
        } else if (modifiers & XXEMUL_MOD_ALT) {
            if (key >= 0x1eu && key <= 0x27u) scan = (uint8_t)(scan + 0x76u);
        } else if ((modifiers & XXEMUL_MOD_CTRL) && key >= 0x04u && key <= 0x1du) {
            ascii = (uint8_t)(key - 3u);
        } else {
            emulator->dos_key_hint = scan;
            return XXEMUL_STATUS_OK;
        }
    }
    return xxemul_dos_push_key(emulator, ascii, scan);
}

static xxemul_status keyboard_text(xxemul *emulator, const xxemul_input_event *event)
{
    const uint32_t scalar = event->codepoint;
    uint8_t ascii, scan;
    if (scalar < 32u || scalar == 127u) return XXEMUL_STATUS_OK; /* Physical controls are delivered by KEY. */
    if (scalar < 128u) ascii = (uint8_t)scalar;
    else {
        size_t encoded = 0;
        if (xx_codepage_encode(xx_codepage_by_number(437), scalar, &ascii, 1u, &encoded) != XX_CODEPAGE_OK || encoded != 1u) {
            emulator->dos_key_hint = 0;
            return XXEMUL_STATUS_OK;
        }
    }
    scan = event->key ? get_scan(event->key) : emulator->dos_key_hint;
    xxemul_status status = xxemul_dos_push_key(emulator, ascii, scan ? scan : ascii_scan(ascii));
    if (status == XXEMUL_STATUS_OK) emulator->dos_key_hint = 0;
    return status;
}

static uint16_t mouse_max_y(const xxemul *emulator)
{
    return emulator->video_mode == 0x12u ? 479u : 199u;
}

static uint16_t clamp_position(int64_t position, uint16_t low, uint16_t high)
{
    return position < low ? low : position > high ? high : (uint16_t)position;
}

static void mouse_check_mode(xxemul *emulator)
{
    xxemul_dos_mouse *mouse = &emulator->dos_mouse;
    if (mouse->video_mode == emulator->video_mode) return;
    mouse->video_mode = emulator->video_mode;
    mouse->min_x = mouse->min_y = 0;
    mouse->max_x = 639u;
    mouse->max_y = mouse_max_y(emulator);
    mouse->x = (uint16_t)((mouse->max_x + 1u) / 2u);
    mouse->y = (uint16_t)((mouse->max_y + 1u) / 2u);
}

static void reset_mouse(xxemul *emulator, int enabled)
{
    emulator->dos_mouse = (xxemul_dos_mouse){.enabled = enabled != 0, .visibility = -1};
    mouse_check_mode(emulator);
}

xxemul_status xxemul_dos_set_mouse_enabled(xxemul *emulator, int enabled)
{
    static const uint8_t absent[4] = {0};
    static const uint8_t vector[4] = {XXEMUL_DOS_INT33_THUNK_OFFSET & 0xffu, XXEMUL_DOS_INT33_THUNK_OFFSET >> 8u, 0u, 0xf0u};
    uint8_t *entry;
    uint8_t *code;
    if (!emulator || !emulator->dos_mode || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if ((enabled != 0) == emulator->dos_mouse.enabled) return XXEMUL_STATUS_OK;
    reset_mouse(emulator, enabled);
    entry = emulator->region_data + 0x33u * 4u;
    code = emulator->region_data + (XXEMUL_DOS_ROM_SEGMENT << 4u) + XXEMUL_DOS_INT33_THUNK_OFFSET;
    if (enabled && memcmp(entry, absent, sizeof(absent)) == 0) {
        /* DOS programs may check the active vector before calling INT 33h. */
        code[0] = 0x90u;
        code[1] = 0xcfu;
        memcpy(entry, vector, sizeof(vector));
    } else if (!enabled && memcmp(entry, vector, sizeof(vector)) == 0) {
        memcpy(entry, absent, sizeof(absent));
    }
    return XXEMUL_STATUS_OK;
}

static int16_t add_motion(int16_t total, int64_t delta)
{
    const int64_t value = total + delta;
    return value > INT16_MAX ? INT16_MAX : value < INT16_MIN ? INT16_MIN : (int16_t)value;
}

static void mouse_move(xxemul *emulator, const xxemul_input_event *event)
{
    xxemul_dos_mouse *mouse = &emulator->dos_mouse;
    const int mode13 = emulator->video_mode == 0x13u;
    const int text = xxemul_video_is_text(emulator->video_mode);
    int64_t x = event->x, y = event->y;
    if (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE) {
        x = clamp_position(x, 0, mode13 ? 319u : 639u);
        y = clamp_position(y, 0, mode13 ? 199u : 479u);
        x = x * (mode13 ? 2 : 1) - mouse->x;
        y = (text ? y * 200 / 480 : y) - mouse->y;
    } else {
        x *= mode13 ? 2 : 1;
    }
    mouse->motion_x = add_motion(mouse->motion_x, x);
    mouse->motion_y = add_motion(mouse->motion_y, y);
    mouse->x = clamp_position(mouse->x + x, mouse->min_x, mouse->max_x);
    mouse->y = clamp_position(mouse->y + y, mouse->min_y, mouse->max_y);
}

static void mouse_button(xxemul_dos_mouse *mouse, unsigned button, int pressed)
{
    if (button >= 3u) return;
    uint8_t mask = (uint8_t)(1u << button);
    xxemul_dos_mouse_button *state = &mouse->button[button];
    if ((pressed != 0) == ((mouse->buttons & mask) != 0)) return;
    if (pressed) {
        mouse->buttons |= mask;
        if (state->presses != UINT16_MAX) ++state->presses;
        state->press_x = mouse->x;
        state->press_y = mouse->y;
    } else {
        mouse->buttons &= (uint8_t)~mask;
        if (state->releases != UINT16_MAX) ++state->releases;
        state->release_x = mouse->x;
        state->release_y = mouse->y;
    }
}

xxemul_status xxemul_dos_device_input(xxemul *emulator, const xxemul_input_event *event)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step || !event) return XXEMUL_STATUS_INVALID_ARGUMENT;
    switch (event->type) {
        case XXEMUL_INPUT_KEY: return keyboard_key(emulator, event);
        case XXEMUL_INPUT_TEXT: return keyboard_text(emulator, event);
        case XXEMUL_INPUT_RESET:
            emulator->dos_hid_modifiers = emulator->dos_key_hint = 0;
            emulator->region_data[0x417u] &= 0xf0u;
            emulator->region_data[0x418u] &= 0xfcu;
            for (unsigned i = 0; i < 3u; ++i) mouse_button(&emulator->dos_mouse, i, 0);
            return XXEMUL_STATUS_OK;
        case XXEMUL_INPUT_POINTER_ABSOLUTE:
        case XXEMUL_INPUT_POINTER_RELATIVE:
            if (emulator->dos_mouse.enabled) {
                mouse_check_mode(emulator);
                mouse_move(emulator, event);
            }
            return XXEMUL_STATUS_OK;
        case XXEMUL_INPUT_POINTER_BUTTON:
            if (!event->button) return XXEMUL_STATUS_INVALID_ARGUMENT;
            if (emulator->dos_mouse.enabled) {
                mouse_check_mode(emulator);
                mouse_button(&emulator->dos_mouse, event->button - 1u, event->pressed);
            }
            return XXEMUL_STATUS_OK;
        case XXEMUL_INPUT_POINTER_WHEEL: return XXEMUL_STATUS_OK;
        default: return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
}

void xxemul_dos_mouse_cursor(xxemul *emulator, xxemul_video_cursor *cursor)
{
    const xxemul_dos_mouse *mouse = &emulator->dos_mouse;
    if (!mouse->enabled || mouse->visibility < 0) return;
    mouse_check_mode(emulator);
    const int text = xxemul_video_is_text(emulator->video_mode);
    if (!text) *cursor = mouse->shape;
    cursor->x = emulator->video_mode == 0x13u ? mouse->x / 2u : mouse->x;
    cursor->y = text ? mouse->y * 480 / 200 : mouse->y;
    cursor->visible = 1;
}

static uint16_t cursor_word(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8u));
}

static xxemul_status set_cursor_shape(xxemul *emulator, uint16_t hotspot_x, uint16_t hotspot_y, uint16_t offset)
{
    uint8_t bytes[64];
    xxemul_status status = xxemul_x86_dos_read_segment(emulator, XXEMUL_X86_ES, offset, bytes, sizeof(bytes));
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_video_cursor *shape = &emulator->dos_mouse.shape;
    shape->shape = XXEMUL_VIDEO_CURSOR_MONO_MASKS;
    shape->hotspot_x = (int16_t)hotspot_x;
    shape->hotspot_y = (int16_t)hotspot_y;
    for (unsigned y = 0; y < 16u; ++y) {
        shape->and_mask[y] = cursor_word(bytes + y * 2u);
        shape->xor_mask[y] = cursor_word(bytes + 32u + y * 2u);
    }
    return XXEMUL_STATUS_OK;
}

static void mouse_output(xxemul *emulator, unsigned reg, uint16_t value)
{
    xxemul_x86_set_reg16(emulator, reg, value);
}

static void set_mouse_range(uint16_t *low, uint16_t *high, uint16_t *position, uint16_t first, uint16_t second)
{
    *low = first < second ? first : second;
    *high = first > second ? first : second;
    *position = clamp_position(*position, *low, *high);
}

xxemul_status xxemul_dos_mouse_interrupt(xxemul *emulator)
{
    xxemul_dos_mouse *mouse = &emulator->dos_mouse;
    const uint16_t function = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    const uint16_t bx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RBX];
    const uint16_t cx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RCX];
    const uint16_t dx = (uint16_t)emulator->x86.gpr[XXEMUL_X86_RDX];
    mouse_check_mode(emulator);
    switch (function) {
        case 0x0000u:
            reset_mouse(emulator, mouse->enabled);
            mouse_output(emulator, XXEMUL_X86_RAX, mouse->enabled ? 0xffffu : 0u);
            mouse_output(emulator, XXEMUL_X86_RBX, mouse->enabled ? 3u : 0u);
            break;
        case 0x0001u:
            if (mouse->enabled && mouse->visibility != INT16_MAX) ++mouse->visibility;
            break;
        case 0x0002u:
            if (mouse->enabled && mouse->visibility != INT16_MIN) --mouse->visibility;
            break;
        case 0x0003u:
            mouse_output(emulator, XXEMUL_X86_RBX, mouse->buttons);
            mouse_output(emulator, XXEMUL_X86_RCX, mouse->enabled ? mouse->x : 0u);
            mouse_output(emulator, XXEMUL_X86_RDX, mouse->enabled ? mouse->y : 0u);
            break;
        case 0x0004u:
            if (mouse->enabled) {
                mouse->x = clamp_position(cx, mouse->min_x, mouse->max_x);
                mouse->y = clamp_position(dx, mouse->min_y, mouse->max_y);
            }
            break;
        case 0x0005u:
        case 0x0006u:
            if (!mouse->enabled || bx >= 3u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            mouse_output(emulator, XXEMUL_X86_RAX, mouse->buttons);
            if (function == 0x0005u) {
                mouse_output(emulator, XXEMUL_X86_RBX, mouse->button[bx].presses);
                mouse_output(emulator, XXEMUL_X86_RCX, mouse->button[bx].press_x);
                mouse_output(emulator, XXEMUL_X86_RDX, mouse->button[bx].press_y);
                mouse->button[bx].presses = 0;
            } else {
                mouse_output(emulator, XXEMUL_X86_RBX, mouse->button[bx].releases);
                mouse_output(emulator, XXEMUL_X86_RCX, mouse->button[bx].release_x);
                mouse_output(emulator, XXEMUL_X86_RDX, mouse->button[bx].release_y);
                mouse->button[bx].releases = 0;
            }
            break;
        case 0x0007u:
            if (mouse->enabled) set_mouse_range(&mouse->min_x, &mouse->max_x, &mouse->x, cx, dx);
            break;
        case 0x0008u:
            if (mouse->enabled) set_mouse_range(&mouse->min_y, &mouse->max_y, &mouse->y, cx, dx);
            break;
        case 0x0009u:
            return mouse->enabled ? set_cursor_shape(emulator, bx, cx, dx) : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        case 0x000bu:
            if (!mouse->enabled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            mouse_output(emulator, XXEMUL_X86_RCX, (uint16_t)mouse->motion_x);
            mouse_output(emulator, XXEMUL_X86_RDX, (uint16_t)mouse->motion_y);
            mouse->motion_x = mouse->motion_y = 0;
            break;
        case 0x001du:
            if (bx != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            break;
        case 0x001eu:
            mouse_output(emulator, XXEMUL_X86_RBX, 0);
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}
