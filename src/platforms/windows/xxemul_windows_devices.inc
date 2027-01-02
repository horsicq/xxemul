void xxemul_windows_device_enable(xxemul_windows *process)
{
    process->device_enabled = 1;
    for (size_t i = 0; i < WIN_MAX_CHILDREN; ++i) {
        win_child_process *child = &process->children[i];
        if (child->active && child->emulator && child->emulator->windows)
            xxemul_windows_device_enable(child->emulator->windows);
    }
}

static xxemul_windows *win_object_display_process(xxemul_windows *);
static win_object_origin win_object_desktop_position(xxemul_windows *, win_gui_object *);
static uint32_t win_object_flags(xxemul_windows *, win_gui_object *, const win_gui_object *);
static xxemul_windows_gui_role win_object_role(const win_gui_object *, const char *);
static void win_object_utf8(char *, size_t, const uint16_t *);
static void win_object_set_focus(xxemul_windows *, win_gui_object *);
static int win_object_can_input(xxemul_windows *, win_gui_object *);
static int win_object_stock_button(const win_gui_object *);
static xxemul_status win_object_stock_event(xxemul_windows *, win_gui_object *, const xxemul_input_event *, win_object_origin);

static int win_device_is_child(const win_gui_object *object)
{
    return (object->style & 0x40000000u) != 0 ||
        (object->kind == WIN_GUI_CONTROL && object->parent && !(object->style & 0x80000000u));
}

static int win_device_top_level(const win_gui_object *object)
{
    return object && object->active && object->visible && !object->destroying &&
        (object->kind == WIN_GUI_WINDOW || object->kind == WIN_GUI_DIALOG || object->kind == WIN_GUI_CONTROL) &&
        !win_device_is_child(object) &&
        object->width > 0 && object->height > 0;
}

static win_gui_object *win_device_modal_dialog(xxemul_windows *process)
{
    win_gui_object *selected = NULL;
    uint64_t sequence = 0;
    for (size_t i = 0; i < WIN_GUI_DIALOGS; ++i) {
        const win_dialog_frame *dialog = &process->dialogs[i];
        if (!dialog->active || dialog->modeless || dialog->ended || dialog->sequence <= sequence) continue;
        win_gui_object *window = win_hwnd_at(process, dialog->handle);
        if (win_device_top_level(window) && window->generation == dialog->root_generation) {
            selected = window;
            sequence = dialog->sequence;
        }
    }
    return selected;
}

static win_gui_object *win_device_find_target(xxemul_windows *process)
{
    win_gui_object *modal = win_device_modal_dialog(process);
    if (modal) return modal;

    win_gui_object *focus = win_hwnd_at(process, process->gui_input_focus);
    if (focus && focus->generation == process->gui_input_focus_generation && win_object_can_input(process, focus)) {
        uint64_t root = win_window_focus_root(process, process->gui_input_focus);
        win_gui_object *window = win_hwnd_at(process, root);
        if (win_device_top_level(window)) return window;
    }

    win_gui_object *selected = NULL, *disabled = NULL;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *candidate = &process->gui_objects[i];
        if (!win_device_top_level(candidate)) continue;
        win_gui_object **group = (candidate->style & 0x08000000u) ? &disabled : &selected; /* WS_DISABLED */
        if (!*group || candidate->generation > (*group)->generation) *group = candidate;
    }

    return selected ? selected : disabled;
}

static win_gui_object *win_device_target(xxemul_windows *process)
{
    win_gui_object *selected = win_device_find_target(process);
    uint64_t handle = selected ? win_window_handle(process, selected) : 0;
    if (selected && process->device_window == handle && process->device_generation == selected->generation) return selected;
    process->device_window = handle;
    process->device_generation = selected ? selected->generation : 0;
    process->device_x = process->device_y = 0;
    process->device_buttons = 0;
    process->device_modifiers = 0;
    process->gui_pressed_control = 0;
    memset(process->device_keys, 0, sizeof(process->device_keys));
    return selected;
}

static win_gui_object *win_device_bitmap(xxemul_windows *process, const win_gui_object *window)
{
    win_gui_object *bitmap = window ? win_gui_at(process, window->canvas) : NULL;
    if (!bitmap || bitmap->kind != WIN_GUI_BITMAP || bitmap->style != 32u ||
        bitmap->width <= 0 || bitmap->height <= 0 || bitmap->width > 4096 || bitmap->height > 4096) return NULL;
    return bitmap;
}

static win_gui_object *win_device_window_raster(xxemul_windows *process, const win_gui_object *window)
{
    return window && window->kind == WIN_GUI_WINDOW ? win_device_bitmap(process, window) : NULL;
}

static void win_device_raster_origin(xxemul_windows *process, const win_gui_object *window, int64_t *x, int64_t *y)
{
    const int window_raster = win_device_window_raster(process, window) != NULL;
    *x = window_raster ? window->x : 0;
    *y = window_raster ? window->y : 0;
}

static win_gui_object *win_device_focused(xxemul_windows *process)
{
    win_gui_object *object = win_hwnd_at(process, process->gui_input_focus);
    return object && object->generation == process->gui_input_focus_generation ? object : NULL;
}

static xxemul_windows_gui_role win_device_role(const win_gui_object *object)
{
    char name[XXEMUL_WINDOWS_GUI_CLASS_SIZE];
    win_object_utf8(name, sizeof(name), object->class_name);
    return win_object_role(object, name);
}

#include "xxemul_windows_desktop.inc"

xxemul_status xxemul_windows_device_frame(xxemul_windows *process, xxemul_devices *devices)
{
    process = win_object_display_process(process);
    if (!process->device_enabled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_message_box_current(process)) return win_message_box_publish(process, devices);
    win_gui_object *window = win_device_target(process);
    if (!window && !process->desktop_bitmap) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return win_device_paint(process, devices, window, win_device_window_raster(process, window));
}

typedef struct win_device_key {
    uint8_t vk, scan, extended;
} win_device_key;

static win_device_key win_device_physical_key(unsigned usage)
{
    static const uint8_t letters[] = {30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50, 49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44};
    static const win_device_key controls[] = {
        [0x28] = {0x0d, 28}, [0x29] = {0x1b, 1}, [0x2a] = {0x08, 14}, [0x2b] = {0x09, 15}, [0x2c] = {0x20, 57},
        [0x2d] = {0xbd, 12}, [0x2e] = {0xbb, 13}, [0x2f] = {0xdb, 26}, [0x30] = {0xdd, 27}, [0x31] = {0xdc, 43},
        [0x33] = {0xba, 39}, [0x34] = {0xde, 40}, [0x35] = {0xc0, 41}, [0x36] = {0xbc, 51}, [0x37] = {0xbe, 52}, [0x38] = {0xbf, 53},
        [0x39] = {0x14, 58}, [0x44] = {0x7a, 87}, [0x45] = {0x7b, 88},
        [0x49] = {0x2d, 82, 1}, [0x4a] = {0x24, 71, 1}, [0x4b] = {0x21, 73, 1}, [0x4c] = {0x2e, 83, 1},
        [0x4d] = {0x23, 79, 1}, [0x4e] = {0x22, 81, 1}, [0x4f] = {0x27, 77, 1}, [0x50] = {0x25, 75, 1},
        [0x51] = {0x28, 80, 1}, [0x52] = {0x26, 72, 1}, [0x53] = {0x90, 69, 1},
        [0x54] = {0x6f, 53, 1}, [0x55] = {0x6a, 55}, [0x56] = {0x6d, 74}, [0x57] = {0x6b, 78}, [0x58] = {0x0d, 28, 1},
        [0x59] = {0x61, 79}, [0x5a] = {0x62, 80}, [0x5b] = {0x63, 81}, [0x5c] = {0x64, 75}, [0x5d] = {0x65, 76},
        [0x5e] = {0x66, 77}, [0x5f] = {0x67, 71}, [0x60] = {0x68, 72}, [0x61] = {0x69, 73}, [0x62] = {0x60, 82},
        [0x63] = {0x6e, 83},
        [0xe0] = {0x11, 29}, [0xe1] = {0x10, 42}, [0xe2] = {0x12, 56}, [0xe3] = {0x5b, 91, 1},
        [0xe4] = {0x11, 29, 1}, [0xe5] = {0x10, 54}, [0xe6] = {0x12, 56, 1}, [0xe7] = {0x5c, 92, 1}
    };
    if (usage >= 4u && usage < 30u) return (win_device_key){(uint8_t)('A' + usage - 4u), letters[usage - 4u], 0};
    if (usage >= 30u && usage <= 39u) return (win_device_key){(uint8_t)(usage == 39u ? '0' : '1' + usage - 30u), (uint8_t)(usage - 28u), 0};
    if (usage >= 0x3au && usage <= 0x43u) return (win_device_key){(uint8_t)(0x70u + usage - 0x3au), (uint8_t)(59u + usage - 0x3au), 0};
    if (usage < sizeof(controls) / sizeof(controls[0])) return controls[usage];
    return (win_device_key){0};
}

/* Synchronous state of a virtual key as the device events reported it. */
static int win_device_key_down(const xxemul_windows *process, uint8_t vk)
{
    switch (vk) {
    case 0x01: return (process->device_buttons & 1u) != 0;
    case 0x02: return (process->device_buttons & 2u) != 0;
    case 0x04: return (process->device_buttons & 4u) != 0;
    case 0x10: return (process->device_modifiers & XXEMUL_MOD_SHIFT) != 0;
    case 0x11: return (process->device_modifiers & XXEMUL_MOD_CTRL) != 0;
    case 0x12: return (process->device_modifiers & XXEMUL_MOD_ALT) != 0;
    default: break;
    }
    for (unsigned usage = 0; vk && usage < sizeof(process->device_keys); ++usage)
        if (process->device_keys[usage] == vk) return 1;
    return 0;
}

static void win_device_post_key(xxemul_windows *process, uint64_t handle, unsigned usage, int pressed)
{
    win_device_key key = win_device_physical_key(usage);
    if (!key.vk || (!pressed && !process->device_keys[usage])) return;
    uint32_t parameter = 1u | ((uint32_t)key.scan << 16u) | ((uint32_t)key.extended << 24u);
    if (process->device_keys[usage]) {
        /* Repeats and key-up refer to the original key, even if Num Lock changed. */
        key.vk = process->device_keys[usage];
        parameter |= 0x40000000u;
    } else if (usage >= 0x59u && usage <= 0x63u && !(process->device_modifiers & XXEMUL_MOD_NUM_LOCK)) {
        /* Keypad 1-9, 0 and decimal, without the extended flag of dedicated navigation keys. */
        static const uint8_t navigation[] = {0x23, 0x28, 0x22, 0x25, 0x0c, 0x27, 0x24, 0x26, 0x21, 0x2d, 0x2e};
        key.vk = navigation[usage - 0x59u];
    }
    if (!pressed) parameter |= 0x80000000u;
    if (win_window_post(process, handle, pressed ? 0x100u : 0x101u, key.vk, parameter))
        process->device_keys[usage] = pressed ? key.vk : 0;
}

static uint32_t win_device_mouse_flags(const xxemul_windows *process)
{
    unsigned buttons = process->device_buttons;
    return (buttons & 3u) | ((buttons & 0x1cu) << 2u) |
           ((process->device_modifiers & XXEMUL_MOD_SHIFT) ? 4u : 0u) |
           ((process->device_modifiers & XXEMUL_MOD_CTRL) ? 8u : 0u);
}

static uint32_t win_device_mouse_position(int64_t x, int64_t y)
{
    return (uint16_t)x | ((uint32_t)(uint16_t)y << 16u);
}

static void win_device_post_button(xxemul_windows *process, uint64_t handle, unsigned button, int pressed, uint32_t position)
{
    static const uint16_t down[] = {0, 0x201, 0x204, 0x207, 0x20b, 0x20b};
    if (!button || button >= sizeof(down) / sizeof(down[0])) return;
    unsigned mask = 1u << (button - 1u);
    if (pressed) process->device_buttons |= (uint8_t)mask;
    else process->device_buttons &= (uint8_t)~mask;
    uint32_t parameter = win_device_mouse_flags(process);
    if (button >= 4u) parameter |= (button - 3u) << 16u;
    (void)win_window_post(process, handle, down[button] + (pressed ? 0u : 1u), parameter, position);
}

static xxemul_status win_device_reset(xxemul_windows *process, uint64_t handle, uint32_t position)
{
    /* A full guest message queue is retried at the next step boundary. */
    for (unsigned i = 0; i < sizeof(process->device_keys); ++i) {
        if (!process->device_keys[i]) continue;
        if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
        win_device_post_key(process, handle, i, 0);
    }
    process->device_modifiers = 0;
    for (unsigned button = 1; button <= 5u; ++button) {
        if (!(process->device_buttons & (1u << (button - 1u)))) continue;
        if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
        win_device_post_button(process, handle, button, 0, position);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_device_event_for(xxemul_windows *process, win_gui_object *window, const xxemul_input_event *event,
                                         int64_t target_x, int64_t target_y, int64_t desktop_x, int64_t desktop_y)
{
    uint64_t handle = win_window_handle(process, window);
    uint32_t position = win_device_mouse_position(process->device_x - target_x, process->device_y - target_y);
    if (event->type == XXEMUL_INPUT_RESET) return win_device_reset(process, handle, position);

    unsigned slots = 1u;
    if ((event->type == XXEMUL_INPUT_TEXT && event->codepoint > 0xffffu) ||
        (event->type == XXEMUL_INPUT_POINTER_WHEEL && event->x && event->y)) slots = 2u;
    if (process->window_message_count > WIN_WINDOW_MESSAGES - slots) return XXEMUL_STATUS_LIMIT_REACHED;

    process->device_modifiers = event->modifiers;
    switch (event->type) {
    case XXEMUL_INPUT_KEY:
        if (event->key < sizeof(process->device_keys)) win_device_post_key(process, handle, event->key, event->pressed);
        break;
    case XXEMUL_INPUT_TEXT: {
        uint32_t codepoint = event->codepoint;
        if (!window->wide && codepoint > 127u) {
            unsigned ansi;
            for (ansi = 128u; ansi < 256u && win_reg_ansi((uint8_t)ansi) != codepoint; ++ansi) {}
            codepoint = ansi < 256u ? ansi : '?';
        }
        if (codepoint > 0xffffu) {
            codepoint -= 0x10000u;
            (void)win_window_post(process, handle, 0x102u, 0xd800u + (codepoint >> 10u), 1u);
            codepoint = 0xdc00u + (codepoint & 0x3ffu);
        }
        (void)win_window_post(process, handle, 0x102u, codepoint, 1u);
        break;
    }
    case XXEMUL_INPUT_POINTER_ABSOLUTE:
        process->device_x = event->x;
        process->device_y = event->y;
        position = win_device_mouse_position(process->device_x - target_x, process->device_y - target_y);
        (void)win_window_post(process, handle, 0x200u, win_device_mouse_flags(process), position);
        break;
    case XXEMUL_INPUT_POINTER_BUTTON:
        win_device_post_button(process, handle, event->button, event->pressed, position);
        break;
    case XXEMUL_INPUT_POINTER_WHEEL: {
        int32_t deltas[] = {event->y, event->x};
        for (unsigned i = 0; i < 2; ++i) {
            int32_t delta = deltas[i];
            uint32_t parameter;
            if (!delta) continue;
            if (delta > INT16_MAX) delta = INT16_MAX;
            if (delta < INT16_MIN) delta = INT16_MIN;
            parameter = win_device_mouse_flags(process) | (uint32_t)(uint16_t)delta << 16u;
            uint32_t screen_position = win_device_mouse_position(process->device_x + desktop_x, process->device_y + desktop_y);
            (void)win_window_post(process, handle, i ? 0x20eu : 0x20au, parameter, screen_position);
        }
        break;
    }
    case XXEMUL_INPUT_POINTER_RELATIVE:
    case XXEMUL_INPUT_JOYSTICK_AXIS:
    case XXEMUL_INPUT_JOYSTICK_BUTTON:
    case XXEMUL_INPUT_RESET:
        break;
    }
    return XXEMUL_STATUS_OK;
}

static int win_device_stock_control(const win_gui_object *object)
{
    return object && (object->kind == WIN_GUI_CONTROL || object->kind == WIN_GUI_WINDOW) && !object->dialog_proc &&
        (!object->procedure || object->procedure == object->stock_procedure);
}

static int win_device_stock_edit(const win_gui_object *object)
{
    return win_device_stock_control(object) && win_device_role(object) == XXEMUL_WINDOWS_GUI_ROLE_EDIT;
}

/* A combo box with an edit field: CBS_SIMPLE or CBS_DROPDOWN. */
static int win_device_stock_combo(const win_gui_object *object)
{
    return win_device_stock_control(object) && win_device_role(object) == XXEMUL_WINDOWS_GUI_ROLE_COMBO &&
        ((object->style & 3u) == 1u || (object->style & 3u) == 2u);
}

static xxemul_status win_device_edit_event(xxemul_windows *process, win_gui_object *object, const xxemul_input_event *event)
{
    if (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE) {
        process->device_x = event->x;
        process->device_y = event->y;
        return XXEMUL_STATUS_OK;
    }
    if (event->type == XXEMUL_INPUT_POINTER_BUTTON) {
        if (event->button == 1u && event->pressed) win_object_set_focus(process, object);
        return XXEMUL_STATUS_OK;
    }
    int backspace = event->type == XXEMUL_INPUT_KEY && event->key == 0x2au && event->pressed;
    const int combo = win_device_stock_combo(object);
    if ((!backspace && event->type != XXEMUL_INPUT_TEXT) || (!combo && (object->style & 0x0800u))) return XXEMUL_STATUS_OK;
    uint32_t length = 0u;
    const uint16_t *whole = win_gui_whole_text(object, &length);
    size_t start = length;
    uint16_t text[2] = {0};
    size_t units = 0;
    if (backspace) {
        if (!length) return XXEMUL_STATUS_OK;
        --start;
        if (start && whole[start] >= 0xdc00u && whole[start] <= 0xdfffu &&
            whole[start - 1u] >= 0xd800u && whole[start - 1u] <= 0xdbffu) --start;
    } else {
        const uint32_t scalar = event->codepoint;
        if (scalar < 32u || scalar == 127u || scalar > 0x10ffffu || (scalar >= 0xd800u && scalar < 0xe000u))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (!combo && (object->style & 0x2000u) && (scalar < '0' || scalar > '9')) return XXEMUL_STATUS_OK;
        if (scalar <= 0xffffu) {
            text[0] = (uint16_t)scalar;
            units = 1u;
        } else {
            text[0] = (uint16_t)(0xd800u + ((scalar - 0x10000u) >> 10u));
            text[1] = (uint16_t)(0xdc00u + ((scalar - 0x10000u) & 0x3ffu));
            units = 2u;
        }
        if (object->edit_limit && start + units > object->edit_limit) return XXEMUL_STATUS_OK;
        if (start >= WIN_GUI_TEXT_LIMIT - units) return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    win_gui_object *parent = win_hwnd_at(process, object->parent);
    if (parent && (parent->dialog_proc || parent->procedure)) {
        if (process->window_message_count > WIN_WINDOW_MESSAGES - (combo ? 2u : 1u)) return XXEMUL_STATUS_LIMIT_REACHED;
        uint32_t command = (combo ? 0x00050000u : 0x03000000u) | (object->id & 0xffffu); /* CBN_EDITCHANGE or EN_CHANGE */
        if (combo) (void)win_window_post(process, object->parent, 0x0111u, 0x00060000u | (object->id & 0xffffu), /* CBN_EDITUPDATE */
                                         win_window_handle(process, object));
        if (!win_window_post(process, object->parent, 0x0111u, command, win_window_handle(process, object)))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    uint16_t *changed = (uint16_t *)malloc((start + units + 1u) * sizeof(*changed));
    if (!changed) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(changed, whole, start * sizeof(*changed));
    memcpy(changed + start, text, units * sizeof(*changed));
    const int stored = win_gui_store_text(object, changed, (uint32_t)(start + units));
    free(changed);
    if (!stored) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (combo) object->combo_selection = 0u;
    win_object_set_focus(process, object);
    return XXEMUL_STATUS_OK;
}

static int win_device_can_input(xxemul_windows *process, win_gui_object *object)
{
    const uint32_t flags = XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ENABLED;
    return object && object->active && (win_object_flags(process, object, NULL) & flags) == flags;
}

static int win_device_contains(xxemul_windows *process, win_gui_object *root, win_gui_object *object)
{
    for (size_t depth = 0; object && depth < WIN_GUI_OBJECTS; ++depth) {
        if (object == root) return 1;
        object = win_device_is_child(object) ? win_hwnd_at(process, object->parent) : NULL;
    }
    return 0;
}

static int win_device_hit_at(xxemul_windows *process, win_gui_object *object, int64_t x, int64_t y)
{
    win_object_origin position = win_object_desktop_position(process, object);
    return x >= position.x && x < position.x + object->width && y >= position.y && y < position.y + object->height;
}

static win_gui_object *win_device_hit(xxemul_windows *process, win_gui_object *root, int64_t x, int64_t y, int desktop)
{
    if (!win_device_hit_at(process, root, x, y)) {
        if (!desktop || win_device_modal_dialog(process)) return NULL;
        win_gui_object *selected = NULL;
        for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
            win_gui_object *window = &process->gui_objects[i];
            if (win_device_top_level(window) && win_device_hit_at(process, window, x, y) &&
                (!selected || window->generation > selected->generation)) selected = window;
        }
        root = selected;
        if (!root) return NULL;
    }
    for (size_t depth = 0; depth < WIN_GUI_OBJECTS; ++depth) {
        const uint64_t parent = win_window_handle(process, root);
        win_gui_object *child = NULL;
        for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
            win_gui_object *object = &process->gui_objects[i];
            if ((object->kind == WIN_GUI_CONTROL || object->kind == WIN_GUI_WINDOW || object->kind == WIN_GUI_DIALOG) &&
                object != root && win_device_is_child(object) && object->parent == parent && object->active &&
                (win_object_flags(process, object, NULL) & XXEMUL_WINDOWS_GUI_VISIBLE) &&
                win_device_hit_at(process, object, x, y) && (!child || object->generation > child->generation)) child = object;
        }
        if (!child) return root;
        root = child;
    }
    return NULL;
}

static win_gui_object *win_device_tab_stop(xxemul_windows *process, win_gui_object *root, win_gui_object *focus, int reverse)
{
    win_gui_object *edge = NULL, *next = NULL;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *object = &process->gui_objects[i];
        if (!(object->style & 0x10000u) || object == root || !win_device_can_input(process, object) ||
            !win_device_contains(process, root, object)) continue;
        if (!edge || (reverse ? object->generation > edge->generation : object->generation < edge->generation)) edge = object;
        if (!focus || (reverse ? object->generation >= focus->generation : object->generation <= focus->generation)) continue;
        if (!next || (reverse ? object->generation > next->generation : object->generation < next->generation)) next = object;
    }
    return next ? next : edge;
}

static win_gui_object *win_device_default_button(xxemul_windows *process, win_gui_object *root)
{
    win_gui_object *fallback = NULL;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *object = &process->gui_objects[i];
        if (!win_device_can_input(process, object) || !win_device_contains(process, root, object) ||
            !win_object_stock_button(object)) continue;
        if ((object->style & 0xfu) == 1u) return object;
        if (object->id == 1u) fallback = object;
    }
    return fallback;
}

static xxemul_status win_device_event_local(xxemul_windows *process, const xxemul_input_event *event)
{
    if (!process->device_enabled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_message_box_input(process, event)) return XXEMUL_STATUS_OK;
    win_gui_object *root = win_device_target(process);
    if (!root) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const int window_raster = win_device_window_raster(process, root) != NULL;
    win_object_origin origin;
    win_device_raster_origin(process, root, &origin.x, &origin.y);
    win_gui_object *focus = win_device_focused(process);
    if (!win_device_can_input(process, focus) ||
        ((window_raster || win_device_modal_dialog(process)) && !win_device_contains(process, root, focus))) focus = NULL;

    win_gui_object *target = focus ? focus : root;
    if (event->type == XXEMUL_INPUT_RESET) process->gui_pressed_control = 0;
    if (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE || event->type == XXEMUL_INPUT_POINTER_BUTTON ||
        event->type == XXEMUL_INPUT_POINTER_WHEEL) {
        if (event->type == XXEMUL_INPUT_POINTER_ABSOLUTE) {
            process->device_x = event->x;
            process->device_y = event->y;
        }
        target = win_device_hit(process, root, origin.x + process->device_x, origin.y + process->device_y, !window_raster);
        if (event->type == XXEMUL_INPUT_POINTER_BUTTON && event->button == 1u && !event->pressed) {
            win_gui_object *pressed = win_hwnd_at(process, process->gui_pressed_control);
            if (win_device_can_input(process, pressed) && pressed->generation == process->gui_pressed_generation)
                target = pressed;
            else process->gui_pressed_control = 0;
        }
        if (event->type != XXEMUL_INPUT_POINTER_WHEEL && win_window_capture(process)) target = win_window_capture(process);
        if (!win_device_can_input(process, target)) return XXEMUL_STATUS_OK;
        if (event->type == XXEMUL_INPUT_POINTER_BUTTON && event->button == 1u && event->pressed)
            win_object_set_focus(process, target);
    }
    if (root->kind == WIN_GUI_DIALOG && event->type == XXEMUL_INPUT_KEY) {
        if (event->key == 0x2bu) { /* Tab or Shift+Tab. */
            if (event->pressed && !event->repeat) {
                win_gui_object *next = win_device_tab_stop(process, root, focus, (event->modifiers & XXEMUL_MOD_SHIFT) != 0);
                if (next) win_object_set_focus(process, next);
            }
            return XXEMUL_STATUS_OK;
        }
        if (event->key == 0x29u) {
            if (!event->pressed || event->repeat) return XXEMUL_STATUS_OK;
            if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
            return win_window_post(process, win_window_handle(process, root), 0x0010u, 0, 0)
                ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
        }
        if ((event->key == 0x28u || event->key == 0x58u) && !win_object_stock_button(target)) {
            win_gui_object *button = win_device_default_button(process, root);
            if (button) target = button;
        }
    }
    if (win_device_stock_edit(target)) return win_device_edit_event(process, target, event);
    if (win_object_stock_button(target)) {
        xxemul_status status = win_object_stock_event(process, target, event, origin);
        return status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION ? XXEMUL_STATUS_OK : status;
    }
    if (!target->procedure && !target->dialog_proc) return XXEMUL_STATUS_OK;
    win_object_origin position = win_object_desktop_position(process, target);
    return win_device_event_for(process, target, event, position.x - origin.x, position.y - origin.y, origin.x, origin.y);
}

xxemul_status xxemul_windows_device_event(xxemul_windows *process, const xxemul_input_event *event)
{
    return xxemul_windows_object_event(process, NULL, event);
}
