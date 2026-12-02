void xxemul_windows_device_enable(xxemul_windows *process)
{
    process->device_enabled = 1;
}

static win_gui_object *win_device_target(xxemul_windows *process)
{
    win_gui_object *window = win_window_at(process, process->device_window);
    if (window && window->generation == process->device_generation && window->visible && !window->destroying)
        return window;

    win_gui_object *selected = NULL;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *candidate = &process->gui_objects[i];
        if (!candidate->active || candidate->kind != WIN_GUI_WINDOW || candidate->destroying ||
            !candidate->visible || (candidate->style & 0x40000000u) || !candidate->canvas) continue;
        if (!selected || candidate->generation > selected->generation) selected = candidate;
    }

    process->device_window = selected ? win_window_handle(process, selected) : 0;
    process->device_generation = selected ? selected->generation : 0;
    process->device_x = process->device_y = 0;
    process->device_buttons = 0;
    process->device_modifiers = 0;
    memset(process->device_keys, 0, sizeof(process->device_keys));
    return selected;
}

xxemul_status xxemul_windows_device_frame(xxemul_windows *process, xxemul_devices *devices)
{
    if (!process->device_enabled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_gui_object *window = win_device_target(process);
    win_gui_object *bitmap = window ? win_gui_at(process, window->canvas) : NULL;
    if (!bitmap || bitmap->kind != WIN_GUI_BITMAP || bitmap->style != 32u ||
        bitmap->width <= 0 || bitmap->height <= 0 || bitmap->width > 4096 || bitmap->height > 4096)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;

    size_t count = (size_t)bitmap->width * (size_t)bitmap->height;
    if (count > process->device_pixel_capacity) {
        uint32_t *pixels = realloc(process->device_pixels, count * sizeof(*pixels));
        if (!pixels) return XXEMUL_STATUS_OUT_OF_MEMORY;
        process->device_pixels = pixels;
        process->device_pixel_capacity = count;
    }
    for (int32_t y = 0; y < bitmap->height; ++y) {
        uint32_t *row = process->device_pixels + (size_t)y * (size_t)bitmap->width;
        for (int32_t x = 0; x < bitmap->width; ++x)
            row[x] = 0xff000000u | win_gdi_pixel(process, bitmap, x, y);
    }
    xxemul_video_frame frame = {
        .format = XXEMUL_VIDEO_ARGB32,
        .width = (unsigned)bitmap->width,
        .height = (unsigned)bitmap->height,
        .stride = (size_t)bitmap->width * sizeof(uint32_t),
        .pixels = process->device_pixels
    };
    return xxemul_devices_publish_frame(devices, &frame);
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
        [0x51] = {0x28, 80, 1}, [0x52] = {0x26, 72, 1}, [0x53] = {0x90, 69, 1}, [0x58] = {0x0d, 28, 1},
        [0xe0] = {0x11, 29}, [0xe1] = {0x10, 42}, [0xe2] = {0x12, 56}, [0xe3] = {0x5b, 91, 1},
        [0xe4] = {0x11, 29, 1}, [0xe5] = {0x10, 54}, [0xe6] = {0x12, 56, 1}, [0xe7] = {0x5c, 92, 1}
    };
    if (usage >= 4u && usage < 30u) return (win_device_key){(uint8_t)('A' + usage - 4u), letters[usage - 4u]};
    if (usage >= 30u && usage <= 39u) return (win_device_key){(uint8_t)(usage == 39u ? '0' : '1' + usage - 30u), (uint8_t)(usage - 28u)};
    if (usage >= 0x3au && usage <= 0x43u) return (win_device_key){(uint8_t)(0x70u + usage - 0x3au), (uint8_t)(59u + usage - 0x3au)};
    if (usage < sizeof(controls) / sizeof(controls[0])) return controls[usage];
    return (win_device_key){0};
}

static void win_device_post_key(xxemul_windows *process, unsigned usage, int pressed)
{
    win_device_key key = win_device_physical_key(usage);
    if (!key.vk || (!pressed && !process->device_keys[usage])) return;
    uint32_t parameter = 1u | ((uint32_t)key.scan << 16u) | ((uint32_t)key.extended << 24u);
    if (process->device_keys[usage]) parameter |= 0x40000000u;
    if (!pressed) parameter |= 0x80000000u;
    if (win_window_post(process, process->device_window, pressed ? 0x100u : 0x101u, key.vk, parameter))
        process->device_keys[usage] = (uint8_t)pressed;
}

static uint32_t win_device_mouse_flags(const xxemul_windows *process)
{
    unsigned buttons = process->device_buttons;
    return (buttons & 3u) | ((buttons & 0x1cu) << 2u) |
           ((process->device_modifiers & XXEMUL_MOD_SHIFT) ? 4u : 0u) |
           ((process->device_modifiers & XXEMUL_MOD_CTRL) ? 8u : 0u);
}

static uint32_t win_device_mouse_position(const xxemul_windows *process)
{
    return (uint16_t)process->device_x | ((uint32_t)(uint16_t)process->device_y << 16u);
}

static void win_device_post_button(xxemul_windows *process, unsigned button, int pressed)
{
    static const uint16_t down[] = {0, 0x201, 0x204, 0x207, 0x20b, 0x20b};
    if (!button || button >= sizeof(down) / sizeof(down[0])) return;
    unsigned mask = 1u << (button - 1u);
    if (pressed) process->device_buttons |= (uint8_t)mask;
    else process->device_buttons &= (uint8_t)~mask;
    uint32_t parameter = win_device_mouse_flags(process);
    if (button >= 4u) parameter |= (button - 3u) << 16u;
    (void)win_window_post(process, process->device_window, down[button] + (pressed ? 0u : 1u),
                         parameter, win_device_mouse_position(process));
}

static xxemul_status win_device_reset(xxemul_windows *process)
{
    /* A full guest message queue is retried at the next step boundary. */
    for (unsigned i = 0; i < sizeof(process->device_keys); ++i) {
        if (!process->device_keys[i]) continue;
        if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
        win_device_post_key(process, i, 0);
    }
    process->device_modifiers = 0;
    for (unsigned button = 1; button <= 5u; ++button) {
        if (!(process->device_buttons & (1u << (button - 1u)))) continue;
        if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
        win_device_post_button(process, button, 0);
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_device_event(xxemul_windows *process, const xxemul_input_event *event)
{
    if (!process->device_enabled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_gui_object *window = win_device_target(process);
    if (!window) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (event->type == XXEMUL_INPUT_RESET) return win_device_reset(process);

    unsigned slots = 1u;
    if ((event->type == XXEMUL_INPUT_TEXT && event->codepoint > 0xffffu) ||
        (event->type == XXEMUL_INPUT_POINTER_WHEEL && event->x && event->y)) slots = 2u;
    if (process->window_message_count > WIN_WINDOW_MESSAGES - slots) return XXEMUL_STATUS_LIMIT_REACHED;

    process->device_modifiers = event->modifiers;
    uint64_t handle = process->device_window;
    switch (event->type) {
    case XXEMUL_INPUT_KEY:
        if (event->key < sizeof(process->device_keys)) win_device_post_key(process, event->key, event->pressed);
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
        (void)win_window_post(process, handle, 0x200u, win_device_mouse_flags(process), win_device_mouse_position(process));
        break;
    case XXEMUL_INPUT_POINTER_BUTTON:
        win_device_post_button(process, event->button, event->pressed);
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
            uint32_t position = (uint16_t)((int64_t)process->device_x + window->x) |
                                (uint32_t)(uint16_t)((int64_t)process->device_y + window->y) << 16u;
            (void)win_window_post(process, handle, i ? 0x20eu : 0x20au, parameter, position);
        }
        break;
    }
    case XXEMUL_INPUT_POINTER_RELATIVE:
    case XXEMUL_INPUT_RESET:
        break;
    }
    return XXEMUL_STATUS_OK;
}
