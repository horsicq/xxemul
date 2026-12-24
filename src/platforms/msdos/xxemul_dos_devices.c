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

static int keyboard_hooked(const xxemul *emulator)
{
    static const uint8_t bios_vector[] = {XXEMUL_DOS_INT09_THUNK_OFFSET & 0xffu, XXEMUL_DOS_INT09_THUNK_OFFSET >> 8u, 0x00, 0xf0};
    static const uint8_t empty_vector[4] = {0};
    const uint8_t *entry = emulator->region_data + ((unsigned)emulator->dos_pic_master_offset + 1u) * 4u;
    return memcmp(entry, bios_vector, sizeof(bios_vector)) && memcmp(entry, empty_vector, sizeof(empty_vector));
}

static unsigned keyboard_scan_bytes(unsigned key, int pressed, uint8_t bytes[6])
{
    uint8_t code = get_scan(key);
    int extended = (key >= 0x49u && key <= 0x52u) || key == 0x54u || key == 0x58u;
    switch (key) {
        case 0x39u: code = 0x3au; break;
        case 0x44u: code = 0x57u; break;
        case 0x45u: code = 0x58u; break;
        case 0x46u:
            bytes[0] = bytes[2] = 0xe0u;
            bytes[1] = pressed ? 0x2au : 0xb7u;
            bytes[3] = pressed ? 0x37u : 0xaau;
            return 4u;
        case 0x47u: code = 0x46u; break;
        case 0x48u: {
            static const uint8_t pause[] = {0xe1, 0x1d, 0x45, 0xe1, 0x9d, 0xc5};
            if (!pressed) return 0;
            memcpy(bytes, pause, sizeof(pause));
            return sizeof(pause);
        }
        case 0x53u: code = 0x45u; break;
        case 0x65u: code = 0x5du; extended = 1; break;
        case 0xe0u: case 0xe4u: code = 0x1du; extended = key == 0xe4u; break;
        case 0xe1u: code = 0x2au; break;
        case 0xe5u: code = 0x36u; break;
        case 0xe2u: case 0xe6u: code = 0x38u; extended = key == 0xe6u; break;
        case 0xe3u: code = 0x5bu; extended = 1; break;
        case 0xe7u: code = 0x5cu; extended = 1; break;
        default: break;
    }
    if (!code) return 0;
    if (extended) bytes[0] = 0xe0u;
    bytes[extended] = pressed ? code : (uint8_t)(code | 0x80u);
    return extended ? 2u : 1u;
}

static int keyboard_raw_held(const xxemul_dos_keyboard *keyboard, unsigned key)
{
    return key < 256u && (keyboard->held[key >> 3u] & (1u << (key & 7u))) != 0u;
}

static xxemul_status keyboard_queue_raw(xxemul *emulator, unsigned key, int pressed)
{
    xxemul_dos_keyboard *keyboard = &emulator->dos_keyboard;
    uint8_t bytes[6];
    unsigned reserve = keyboard->break_reserve, length;
    int held = keyboard_raw_held(keyboard, key);
    if (key >= 256u || (!pressed && !held)) return XXEMUL_STATUS_OK;
    if (pressed && !held) reserve += keyboard_scan_bytes(key, 0, bytes);
    length = keyboard_scan_bytes(key, pressed, bytes);
    if (!length) return XXEMUL_STATUS_OK;
    if (!pressed) reserve -= length;
    if (keyboard->count + length + reserve > XXEMUL_DOS_KBC_QUEUE_CAPACITY) return XXEMUL_STATUS_LIMIT_REACHED;

    /* A make reserves space for its entire release sequence, including E0.
     * Masked interrupts or host auto-repeat cannot strand a held guest key. */
    if (key != 0x48u) {
        uint8_t mask = (uint8_t)(1u << (key & 7u));
        if (pressed) keyboard->held[key >> 3u] |= mask;
        else keyboard->held[key >> 3u] &= (uint8_t)~mask;
    }
    keyboard->break_reserve = (uint16_t)reserve;
    if (!keyboard->count) emulator->dos_irq1_pending = 1u;
    unsigned tail = 0;
    for (unsigned i = 0; i < length; ++i) {
        tail = (keyboard->head + (unsigned)keyboard->count) % XXEMUL_DOS_KBC_QUEUE_CAPACITY;
        keyboard->queue[tail] = (xxemul_kbc_byte){0, bytes[i]};
        ++keyboard->count;
    }
    if (pressed) {
        keyboard->make_slot = (uint16_t)(tail + 1u);
        keyboard->make_usage = (uint16_t)key;
    }
    return XXEMUL_STATUS_OK;
}

uint8_t xxemul_dos_keyboard_port_read(xxemul *emulator)
{
    xxemul_dos_keyboard *keyboard = &emulator->dos_keyboard;
    if (emulator->dos_kbc_data_ready) {
        emulator->dos_kbc_data_ready = 0u;
        return emulator->dos_kbc_data;
    }
    if (!keyboard->count) return 0;
    uint8_t scan = keyboard->queue[keyboard->head].scan;
    if (keyboard->make_slot == keyboard->head + 1u) keyboard->make_slot = 0u;
    keyboard->head = (uint16_t)((keyboard->head + 1u) % XXEMUL_DOS_KBC_QUEUE_CAPACITY);
    --keyboard->count;
    if (emulator->dos_irq1_in_service) keyboard->irq_data_read = 1u;
    emulator->dos_irq1_pending = keyboard->count != 0u;
    return scan;
}

void xxemul_dos_keyboard_irq_enter(xxemul *emulator)
{
    xxemul_dos_keyboard *keyboard = &emulator->dos_keyboard;
    keyboard->irq_data_read = 0u;
    keyboard->irq_bios_key = keyboard->count ? keyboard->queue[keyboard->head].bios_key : 0u;
}

void xxemul_dos_keyboard_irq_chain(xxemul *emulator)
{
    xxemul_dos_keyboard *keyboard = &emulator->dos_keyboard;
    if (!emulator->dos_irq1_in_service) return;
    if (!keyboard->irq_data_read) (void)xxemul_dos_keyboard_port_read(emulator);
    if (keyboard->irq_bios_key) {
        /* The BIOS discards a key when its cooked input buffer is full. */
        (void)xxemul_dos_push_key(emulator, (uint8_t)keyboard->irq_bios_key, (uint8_t)(keyboard->irq_bios_key >> 8u));
    }
    emulator->dos_irq1_in_service = 0u;
}

static void keyboard_reset_raw(xxemul *emulator)
{
    for (unsigned key = 0; key < 256u; ++key)
        if (keyboard_raw_held(&emulator->dos_keyboard, key)) (void)keyboard_queue_raw(emulator, key, 0);
    emulator->dos_keyboard.make_slot = 0u;
}

static void keyboard_store_raw_bios(xxemul *emulator, unsigned key, uint8_t ascii, uint8_t scan)
{
    xxemul_dos_keyboard *keyboard = &emulator->dos_keyboard;
    if (keyboard->make_slot && (!key || key == keyboard->make_usage))
        keyboard->queue[keyboard->make_slot - 1u].bios_key = (uint16_t)((uint16_t)scan << 8u) | ascii;
}

static uint8_t keyboard_plain_ascii(unsigned key, unsigned modifiers)
{
    const int shift = (modifiers & XXEMUL_MOD_SHIFT) != 0;
    if (key >= 0x04u && key <= 0x1du) {
        const int upper = shift != ((modifiers & XXEMUL_MOD_CAPS_LOCK) != 0);
        return (uint8_t)((upper ? 'A' : 'a') + key - 0x04u);
    }
    if (key >= 0x1eu && key <= 0x27u)
        return (uint8_t)(shift ? "!@#$%^&*()"[key - 0x1eu] : "1234567890"[key - 0x1eu]);
    if (key >= 0x2cu && key <= 0x38u)
        return (uint8_t)(shift ? " _+{}||:\"~<>?"[key - 0x2cu] : " -=[]\\\\;'`,./"[key - 0x2cu]);
    if (key >= 0x54u && key <= 0x57u) return (uint8_t)"/*-+"[key - 0x54u];
    if (key >= 0x59u && key <= 0x63u) return (uint8_t)"1234567890."[key - 0x59u];
    return key == 0x67u ? '=' : 0;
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
    int raw = keyboard_hooked(emulator);
    if (raw || (!event->pressed && keyboard_raw_held(&emulator->dos_keyboard, key))) {
        xxemul_status status = keyboard_queue_raw(emulator, key, event->pressed);
        if (status != XXEMUL_STATUS_OK) return status;
    }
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
            if (raw) keyboard_store_raw_bios(emulator, key, keyboard_plain_ascii(key, modifiers), scan);
            return XXEMUL_STATUS_OK;
        }
    }
    if (raw) {
        keyboard_store_raw_bios(emulator, key, ascii, scan);
        return XXEMUL_STATUS_OK;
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
    if (keyboard_hooked(emulator)) {
        keyboard_store_raw_bios(emulator, event->key, ascii, scan ? scan : ascii_scan(ascii));
        emulator->dos_key_hint = 0;
        return XXEMUL_STATUS_OK;
    }
    xxemul_status status = xxemul_dos_push_key(emulator, ascii, scan ? scan : ascii_scan(ascii));
    if (status == XXEMUL_STATUS_OK) emulator->dos_key_hint = 0;
    return status;
}

static uint16_t mouse_max_y(const xxemul *emulator)
{
    unsigned width, height;
    xxemul_dos_video_dimensions(emulator, &width, &height);
    return xxemul_video_is_text(emulator->video_mode) ? 199u : (uint16_t)(height - 1u);
}

static uint16_t clamp_position(int64_t position, uint16_t low, uint16_t high)
{
    return position < low ? low : position > high ? high : (uint16_t)position;
}

static void mouse_check_mode(xxemul *emulator)
{
    xxemul_dos_mouse *mouse = &emulator->dos_mouse;
    const uint16_t max_y = mouse_max_y(emulator);
    if (mouse->video_mode == emulator->video_mode) {
        /* Direct CRTC writes can change the raster while BIOS mode stays 13h. */
        if (!mouse->min_y && mouse->max_y == mouse->default_max_y)
            mouse->max_y = max_y;
        mouse->default_max_y = max_y;
        mouse->y = clamp_position(mouse->y, mouse->min_y, mouse->max_y);
        return;
    }
    mouse->video_mode = emulator->video_mode;
    mouse->min_x = mouse->min_y = 0;
    mouse->max_x = 639u;
    mouse->max_y = mouse->default_max_y = max_y;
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
        unsigned width, height;
        xxemul_dos_video_dimensions(emulator, &width, &height);
        x = clamp_position(x, 0, (uint16_t)(width - 1u));
        y = clamp_position(y, 0, (uint16_t)(height - 1u));
        x = x * 640 / width - mouse->x;
        y = (text ? y * 200 / height : y) - mouse->y;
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
            keyboard_reset_raw(emulator);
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
        case XXEMUL_INPUT_JOYSTICK_AXIS:
            if (emulator->dos_joystick.enabled && (unsigned)event->button < 4u) {
                /* Map -32768..32767 to the full resistive 0..MAX reading. */
                int32_t value = (int32_t)(((int64_t)event->x + 32768) * XXEMUL_DOS_JOYSTICK_MAX / 65535);
                if (value < 0) value = 0;
                if (value > (int32_t)XXEMUL_DOS_JOYSTICK_MAX) value = (int32_t)XXEMUL_DOS_JOYSTICK_MAX;
                emulator->dos_joystick.axis[event->button] = (uint16_t)value;
            }
            return XXEMUL_STATUS_OK;
        case XXEMUL_INPUT_JOYSTICK_BUTTON:
            if (!event->button || event->button > 4u) return XXEMUL_STATUS_INVALID_ARGUMENT;
            if (emulator->dos_joystick.enabled) {
                uint8_t mask = (uint8_t)(1u << (event->button - 1u));
                if (event->pressed) emulator->dos_joystick.buttons |= mask;
                else emulator->dos_joystick.buttons &= (uint8_t)~mask;
            }
            return XXEMUL_STATUS_OK;
        default: return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
}

xxemul_status xxemul_dos_set_joystick_enabled(xxemul *emulator, int enabled)
{
    if (!emulator || !emulator->dos_mode || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->dos_joystick.enabled = enabled != 0;
    emulator->dos_joystick.buttons = 0u;
    for (unsigned i = 0u; i < 4u; ++i) {
        emulator->dos_joystick.axis[i] = XXEMUL_DOS_JOYSTICK_CENTER;
        emulator->dos_joystick.strobe[i] = 0u;
    }
    return XXEMUL_STATUS_OK;
}

int xxemul_dos_gameport_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    (void)value;
    if (port != 0x201u) return 0;
    /* A write fires the four one-shots: restart every axis pulse. */
    for (unsigned i = 0u; i < 4u; ++i) emulator->dos_joystick.strobe[i] = 0u;
    return 1;
}

int xxemul_dos_gameport_in(xxemul *emulator, uint16_t port, uint8_t *value)
{
    if (port != 0x201u) return 0;
    if (!emulator->dos_joystick.enabled) {
        /* No adapter: the bus floats high, which reads as no joystick. */
        *value = 0xffu;
        return 1;
    }
    /* Bits 0-3: axis one-shots, high while the RC is still charging. A game
     * measures an axis by counting reads until its bit drops, so the pulse
     * length in reads equals the resistive value. Bits 4-7: buttons, 0 while
     * pressed. */
    uint8_t result = 0u;
    for (unsigned i = 0u; i < 4u; ++i) {
        if (emulator->dos_joystick.strobe[i] < emulator->dos_joystick.axis[i]) {
            result |= (uint8_t)(1u << i);
            ++emulator->dos_joystick.strobe[i];
        }
    }
    result |= (uint8_t)((~emulator->dos_joystick.buttons & 0x0fu) << 4u);
    *value = result;
    return 1;
}

/* ---- Sound Blaster DSP (base 0x220) --------------------------------------
 * Enough of the DSP to satisfy auto-detection and keep command parsing in sync.
 * The reset handshake (write 1 then 0 to base+6) queues 0xAA on the read-data
 * port, which is how a game confirms a card is present. DSP commands are parsed
 * so data bytes are consumed in step; playback commands are accepted but produce
 * no audio (no DMA/IRQ) -- a game that only probes, queries version, or toggles
 * the speaker proceeds; one that then waits on a DMA-completion IRQ is unchanged
 * from before (it would not have detected a card at all). */

static void xxemul_dos_sb_push(xxemul_dos_sb *sb, uint8_t byte)
{
    if (sb->read_count >= sizeof sb->read_fifo) return;
    sb->read_fifo[(sb->read_head + sb->read_count) % sizeof sb->read_fifo] = byte;
    ++sb->read_count;
}

static void xxemul_dos_sb_reset(xxemul_dos_sb *sb)
{
    sb->read_head = sb->read_count = 0u;
    sb->command = sb->need = sb->got = 0u;
    sb->last_read = 0xaau;
    xxemul_dos_sb_push(sb, 0xaau); /* Reset acknowledge the host polls for. */
}

/* Begin a DSP command: set how many data bytes follow and emit any reply. */
static void xxemul_dos_sb_command(xxemul_dos_sb *sb, uint8_t cmd)
{
    sb->command = cmd;
    sb->need = 0u;
    sb->got = 0u;
    switch (cmd) {
        case 0x10u: sb->need = 1u; break;              /* Direct DAC output (one sample). */
        case 0x14u: case 0x16u: case 0x17u: sb->need = 2u; break; /* 8-bit single-cycle DMA length. */
        case 0x40u: sb->need = 1u; break;              /* Set time constant. */
        case 0x41u: case 0x42u: sb->need = 2u; break;  /* Set output/input sample rate. */
        case 0x48u: sb->need = 2u; break;              /* Set DMA block size. */
        case 0x80u: sb->need = 2u; break;              /* Silence period. */
        case 0xe0u: sb->need = 1u; break;              /* DSP identification (invert byte). */
        case 0xe4u: sb->need = 1u; break;              /* Write test register. */
        case 0xd1u: sb->speaker = 1u; break;           /* Speaker on. */
        case 0xd3u: sb->speaker = 0u; break;           /* Speaker off. */
        case 0xd8u: xxemul_dos_sb_push(sb, sb->speaker ? 0xffu : 0x00u); break; /* Speaker status. */
        case 0xe1u:                                    /* Get DSP version -> report 2.01 (SB 2.0). */
            xxemul_dos_sb_push(sb, 0x02u);
            xxemul_dos_sb_push(sb, 0x01u);
            break;
        case 0xe8u: xxemul_dos_sb_push(sb, sb->test_reg); break; /* Read test register. */
        default: break;                                /* Halt/auto-init/unknown: no data bytes. */
    }
    if (sb->need == 0u) sb->command = 0u;
}

/* Consume one data byte for the command in progress. */
static void xxemul_dos_sb_data(xxemul_dos_sb *sb, uint8_t byte)
{
    if (sb->got < sizeof sb->data) sb->data[sb->got] = byte;
    ++sb->got;
    if (sb->got < sb->need) return;
    switch (sb->command) {
        case 0xe0u: xxemul_dos_sb_push(sb, (uint8_t)~byte); break; /* Identify: echo inverted. */
        case 0xe4u: sb->test_reg = sb->data[0]; break;
        default: break; /* DAC/DMA/rate/size: accepted, no audio produced. */
    }
    sb->command = sb->need = sb->got = 0u;
}

int xxemul_dos_sb_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    xxemul_dos_sb *sb = &emulator->dos_sb;
    uint16_t off;
    if (!sb->enabled) return 0;
    if (port < sb->base || port >= (uint16_t)(sb->base + 0x10u)) return 0;
    off = (uint16_t)(port - sb->base);
    switch (off) {
        case 0x6u: /* DSP reset: 1 then 0 performs the reset. */
            if (value & 1u) sb->reset_stage = 1u;
            else if (sb->reset_stage) { sb->reset_stage = 0u; xxemul_dos_sb_reset(sb); }
            return 1;
        case 0xcu: /* DSP write (command, then its data bytes). */
            if (sb->need) xxemul_dos_sb_data(sb, value);
            else xxemul_dos_sb_command(sb, value);
            return 1;
        case 0x4u: case 0x5u: /* Mixer address/data: accepted, not modelled. */
            return 1;
        default:
            return 1; /* Other SB registers: swallow writes. */
    }
}

int xxemul_dos_sb_in(xxemul *emulator, uint16_t port, uint8_t *value)
{
    xxemul_dos_sb *sb = &emulator->dos_sb;
    uint16_t off;
    if (!sb->enabled) return 0;
    if (port < sb->base || port >= (uint16_t)(sb->base + 0x10u)) return 0;
    off = (uint16_t)(port - sb->base);
    switch (off) {
        case 0xau: /* DSP read data. */
            if (sb->read_count) {
                sb->last_read = sb->read_fifo[sb->read_head];
                sb->read_head = (uint8_t)((sb->read_head + 1u) % sizeof sb->read_fifo);
                --sb->read_count;
            }
            *value = sb->last_read;
            return 1;
        case 0xcu: /* Write-buffer status: bit7 clear = ready to accept a byte. */
            *value = 0x7fu;
            return 1;
        case 0xeu: /* Read-buffer status: bit7 set = a data byte is waiting. */
            *value = sb->read_count ? 0x80u : 0x00u;
            return 1;
        case 0xfu: /* 16-bit DMA IRQ acknowledge. */
            *value = 0xffu;
            return 1;
        default:
            *value = 0xffu;
            return 1;
    }
}

/* Map an I/O port to a COM index (0-3) and its register (0-7), or -1. */
static int xxemul_dos_uart_select(const xxemul *emulator, uint16_t port, uint8_t *reg)
{
    static const uint16_t base[4] = {0x3f8u, 0x2f8u, 0x3e8u, 0x2e8u};
    unsigned i;
    for (i = 0u; i < 4u && i < emulator->serial_ports; ++i) {
        if (port >= base[i] && port < (uint16_t)(base[i] + 8u)) {
            *reg = (uint8_t)(port - base[i]);
            return (int)i;
        }
    }
    return -1;
}

int xxemul_dos_serial_push(xxemul *emulator, unsigned index, uint8_t byte)
{
    xxemul_dos_uart *uart;
    if (index >= 4u || index >= emulator->serial_ports) return 0;
    uart = &emulator->uart[index];
    if (uart->rx_count >= XXEMUL_DOS_UART_RX) {
        uart->lsr_errors |= 0x02u; /* Overrun: the byte is lost because the FIFO is full. */
        return 0;
    }
    uart->rx[(uart->rx_head + uart->rx_count) % XXEMUL_DOS_UART_RX] = byte;
    ++uart->rx_count;
    return 1;
}

int xxemul_dos_serial_pop(xxemul *emulator, unsigned index, uint8_t *byte)
{
    xxemul_dos_uart *uart;
    if (index >= 4u || index >= emulator->serial_ports) return 0;
    uart = &emulator->uart[index];
    if (!uart->rx_count) return 0;
    *byte = uart->rx[uart->rx_head];
    uart->rx_head = (uint8_t)((uart->rx_head + 1u) % XXEMUL_DOS_UART_RX);
    --uart->rx_count;
    return 1;
}

int xxemul_dos_uart_out(xxemul *emulator, uint16_t port, uint8_t value)
{
    uint8_t reg;
    int index = xxemul_dos_uart_select(emulator, port, &reg);
    xxemul_dos_uart *uart;
    if (index < 0) return 0;
    uart = &emulator->uart[index];
    switch (reg) {
        case 0u:
            if (uart->lcr & 0x80u) { uart->dll = value; break; } /* divisor latch low */
            if (uart->mcr & 0x10u) {
                xxemul_dos_serial_push(emulator, (unsigned)index, value); /* loopback */
            } else if (emulator->echo_serial) {
                xxemul_emit_output(emulator, 1, &value, 1u);
            }
            /* Transmit completes at once, so the holding register is empty again. */
            if (uart->ier & 0x02u) uart->thre_pending = 1u;
            break;
        case 1u:
            if (uart->lcr & 0x80u) { uart->dlm = value; break; }
            uart->ier = value;
            /* Enabling the transmit-empty interrupt asserts it immediately (THR is empty). */
            if (value & 0x02u) uart->thre_pending = 1u;
            break;
        case 2u: uart->fcr = value; break;
        case 3u:
            uart->lcr = value;
            /* Set-break (LCR bit 6) drives the TX line low; in loopback it returns as a break. */
            if ((value & 0x40u) && (uart->mcr & 0x10u)) uart->lsr_errors |= 0x10u;
            break;
        case 4u:
            uart->mcr = value;
            /* In loopback the modem outputs feed the inputs; a changed input line
             * latches its delta bit, which raises a modem-status interrupt. */
            if (value & 0x10u) {
                uint8_t levels = (uint8_t)(((value & 0x02u) ? 0x10u : 0u)   /* RTS  -> CTS */
                                         | ((value & 0x01u) ? 0x20u : 0u)   /* DTR  -> DSR */
                                         | ((value & 0x04u) ? 0x40u : 0u)   /* OUT1 -> RI  */
                                         | ((value & 0x08u) ? 0x80u : 0u)); /* OUT2 -> DCD */
                uint8_t delta = (uint8_t)((levels ^ (uart->msr & 0xF0u)) >> 4u);
                uart->msr = (uint8_t)(levels | (uart->msr & 0x0Fu) | delta);
            }
            break;
        case 7u: uart->scr = value; break;
        default: break; /* LSR/MSR are read-only */
    }
    return 1;
}

int xxemul_dos_uart_in(xxemul *emulator, uint16_t port, uint8_t *value)
{
    uint8_t reg;
    int index = xxemul_dos_uart_select(emulator, port, &reg);
    xxemul_dos_uart *uart;
    if (index < 0) return 0;
    uart = &emulator->uart[index];
    switch (reg) {
        case 0u:
            if (uart->lcr & 0x80u) { *value = uart->dll; break; }
            if (!xxemul_dos_serial_pop(emulator, (unsigned)index, value)) *value = 0u;
            break;
        case 1u: *value = (uart->lcr & 0x80u) ? uart->dlm : uart->ier; break;
        case 2u: /* IIR: highest-priority enabled interrupt. Reading clears THRE. */
            if ((uart->ier & 0x04u) && (uart->lsr_errors & 0x1Eu)) {
                *value = 0x06u; /* Receiver line status (cleared by reading LSR). */
            } else if ((uart->ier & 0x01u) && uart->rx_count) {
                *value = 0x04u; /* Received data available. */
            } else if (uart->thre_pending) {
                *value = 0x02u; /* Transmit holding register empty. */
                uart->thre_pending = 0u;
            } else if ((uart->ier & 0x08u) && ((uart->mcr & 0x10u) || uart->msr_valid) && (uart->msr & 0x0Fu)) {
                *value = 0x00u; /* Modem status change (cleared by reading MSR). */
            } else {
                *value = 0x01u; /* No interrupt pending. */
            }
            break;
        case 3u: *value = uart->lcr; break;
        case 4u: *value = uart->mcr; break;
        case 5u: /* LSR: transmitter always ready; DR when the FIFO has data; latched line errors. */
            *value = (uint8_t)(0x60u | (uart->rx_count ? 0x01u : 0x00u) | (uart->lsr_errors & 0x1Eu));
            uart->lsr_errors = 0u; /* Reading LSR clears the error bits and the line-status interrupt. */
            break;
        case 6u: /* MSR: loopback levels, or frontend-fed external lines; reading clears deltas. */
            if ((uart->mcr & 0x10u) || uart->msr_valid) {
                *value = uart->msr;
                uart->msr &= 0xF0u; /* Clear delta bits and the modem-status interrupt. */
            } else {
                *value = 0x30u; /* No external modem: DSR + CTS asserted, no deltas. */
            }
            break;
        case 7u: *value = uart->scr; break;
        default: *value = 0u; break;
    }
    return 1;
}

/* A UART drives its interrupt line only with OUT2 (MCR bit 3) set and an
 * enabled condition true (received data, or transmit-holding-empty). */
static int xxemul_dos_uart_slot_active(const xxemul *emulator, unsigned slot)
{
    const xxemul_dos_uart *uart;
    if (slot >= emulator->serial_ports) return 0;
    uart = &emulator->uart[slot];
    if (!(uart->mcr & 0x08u)) return 0;
    return ((uart->ier & 0x04u) && (uart->lsr_errors & 0x1Eu))               /* line status */
        || ((uart->ier & 0x01u) && uart->rx_count)                           /* received data */
        || ((uart->ier & 0x02u) && uart->thre_pending)                       /* transmit empty */
        || ((uart->ier & 0x08u) && ((uart->mcr & 0x10u) || uart->msr_valid) && (uart->msr & 0x0Fu)); /* modem status */
}

int xxemul_dos_uart_irq4_active(const xxemul *emulator)
{
    /* COM1 and COM3 share IRQ4. */
    return xxemul_dos_uart_slot_active(emulator, 0u) || xxemul_dos_uart_slot_active(emulator, 2u);
}

int xxemul_dos_uart_irq3_active(const xxemul *emulator)
{
    /* COM2 and COM4 share IRQ3. */
    return xxemul_dos_uart_slot_active(emulator, 1u) || xxemul_dos_uart_slot_active(emulator, 3u);
}

void xxemul_dos_mouse_cursor(xxemul *emulator, xxemul_video_cursor *cursor)
{
    const xxemul_dos_mouse *mouse = &emulator->dos_mouse;
    if (!mouse->enabled || mouse->visibility < 0) return;
    mouse_check_mode(emulator);
    const int text = xxemul_video_is_text(emulator->video_mode);
    if (!text) *cursor = mouse->shape;
    unsigned width, height;
    xxemul_dos_video_dimensions(emulator, &width, &height);
    cursor->x = (int32_t)((uint32_t)mouse->x * width / 640u);
    cursor->y = text ? (int32_t)((uint32_t)mouse->y * height / 200u) : mouse->y;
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
            /* Standard Microsoft two-button mouse: INT 33h AX=0 returns BX=2.
             * Some titles reject a non-2 button count as "not Microsoft compatible". */
            mouse_output(emulator, XXEMUL_X86_RBX, mouse->enabled ? 2u : 0u);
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
        case 0x0006u: {
            /* When no mouse is present a real driver reports zero buttons and
             * zero press/release counts rather than faulting the machine; the
             * fields below are already zero in that state. */
            /* Some callers poll only AX and leave BX unspecified. */
            xxemul_dos_mouse_button *button = &mouse->button[bx < 3u ? bx : 2u];
            mouse_output(emulator, XXEMUL_X86_RAX, mouse->buttons);
            if (function == 0x0005u) {
                mouse_output(emulator, XXEMUL_X86_RBX, button->presses);
                mouse_output(emulator, XXEMUL_X86_RCX, button->press_x);
                mouse_output(emulator, XXEMUL_X86_RDX, button->press_y);
                button->presses = 0;
            } else {
                mouse_output(emulator, XXEMUL_X86_RBX, button->releases);
                mouse_output(emulator, XXEMUL_X86_RCX, button->release_x);
                mouse_output(emulator, XXEMUL_X86_RDX, button->release_y);
                button->releases = 0;
            }
            break;
        }
        case 0x0007u:
            if (mouse->enabled) set_mouse_range(&mouse->min_x, &mouse->max_x, &mouse->x, cx, dx);
            break;
        case 0x0008u:
            if (mouse->enabled) set_mouse_range(&mouse->min_y, &mouse->max_y, &mouse->y, cx, dx);
            break;
        case 0x0009u:
            /* Set graphics cursor shape: a no-op when no mouse is present,
             * never a machine fault. */
            return mouse->enabled ? set_cursor_shape(emulator, bx, cx, dx) : XXEMUL_STATUS_OK;
        case 0x000bu:
            /* Read motion counters: zero when no mouse is present. */
            mouse_output(emulator, XXEMUL_X86_RCX, (uint16_t)mouse->motion_x);
            mouse_output(emulator, XXEMUL_X86_RDX, (uint16_t)mouse->motion_y);
            mouse->motion_x = mouse->motion_y = 0;
            break;
        case 0x001du:
            /* Set CRT page number: accept any page (we always report page 0 on
             * the matching get), never fault the machine. */
            break;
        case 0x001eu:
            mouse_output(emulator, XXEMUL_X86_RBX, 0);
            break;
        default:
            /* A real mouse driver silently ignores functions it does not
             * implement; it never faults the machine. Returning OK (a no-op)
             * lets games that call extended/optional INT 33h services (set event
             * handler 0x0C, sensitivity 0x1A/0x1B, get-version 0x24, exclusion
             * area 0x10, ...) keep running instead of aborting. */
            break;
    }
    return XXEMUL_STATUS_OK;
}
