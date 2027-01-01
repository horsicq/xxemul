/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32)
#include <stdatomic.h>
#endif

static int win_object_live(const win_gui_object *object)
{
    return object && object->active && !object->destroying &&
        (object->kind == WIN_GUI_WINDOW || object->kind == WIN_GUI_DIALOG || object->kind == WIN_GUI_CONTROL);
}

static uint64_t win_object_namespace(void)
{
#if defined(_WIN32)
    static _Alignas(8) volatile LONG64 counter;
    uint64_t sequence = (uint64_t)InterlockedIncrement64(&counter);
    uint64_t pid = GetCurrentProcessId();
#else
    static atomic_uint_fast64_t counter;
    uint64_t sequence = atomic_fetch_add_explicit(&counter, 1, memory_order_relaxed) + 1u;
    uint64_t pid = (uint64_t)getpid();
#endif
    struct timespec now = {0};
    (void)timespec_get(&now, TIME_UTC);
    uint64_t seed = ((uint64_t)now.tv_sec << 32u) ^ (uint64_t)now.tv_nsec ^ (uint64_t)(uintptr_t)&counter ^ pid;
    seed = (seed ^ (seed >> 30u)) * UINT64_C(0xbf58476d1ce4e5b9);
    seed = (seed ^ (seed >> 27u)) * UINT64_C(0x94d049bb133111eb);
    return ((seed ^ (seed >> 31u)) & UINT64_C(0x3fffffff)) << 28u | (sequence & UINT64_C(0xfffffff));
}

static void win_object_uuid(xxemul_windows *process, const win_gui_object *object, char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE])
{
    if (!process->gui_uuid_namespace) process->gui_uuid_namespace = win_object_namespace();
    /* UUIDv8 with an RFC variant. The namespace and all generation bits
     * distinguish a handle's current occupant from prior occupants. */
    uint64_t generation = object->generation;
    uint64_t high = (process->gui_uuid_namespace << 2u) | (generation >> 62u);
    (void)snprintf(uuid, XXEMUL_WINDOWS_GUI_UUID_SIZE, "%08x-%04x-8%03x-%04x-%012llx",
                   (unsigned)(high >> 28u), (unsigned)(high >> 12u) & 0xffffu, (unsigned)high & 0xfffu,
                   0x8000u | ((unsigned)(generation >> 48u) & 0x3fffu),
                   (unsigned long long)(generation & UINT64_C(0xffffffffffff)));
}

static void win_object_utf8(char *output, size_t capacity, const uint16_t *input)
{
    size_t written = 0;
    for (size_t i = 0; i < 256u && input[i]; ++i) {
        uint32_t scalar = input[i];
        uint8_t bytes[4];
        if (scalar >= 0xd800u && scalar < 0xdc00u && i + 1u < 256u && input[i + 1u] >= 0xdc00u && input[i + 1u] < 0xe000u) {
            scalar = 0x10000u + ((scalar - 0xd800u) << 10u) + (input[++i] - 0xdc00u);
        } else if (scalar >= 0xd800u && scalar < 0xe000u) {
            scalar = 0xfffdu;
        }
        size_t length = win_encode_utf8(scalar, bytes);
        if (length >= capacity - written) break;
        memcpy(output + written, bytes, length);
        written += length;
    }
    output[written] = '\0';
}

static xxemul_windows_gui_role win_object_role(const win_gui_object *object, const char *class_name)
{
    if (object->kind == WIN_GUI_DIALOG || win_equal(class_name, "#32770")) return XXEMUL_WINDOWS_GUI_ROLE_DIALOG;
    if (win_equal(class_name, "Button") || (object->delegates_button && win_window_button_check_limit(object))) {
        switch (object->style & 0x0fu) {
        case 2u: case 3u: case 5u: case 6u: return XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX;
        case 4u: case 9u: return XXEMUL_WINDOWS_GUI_ROLE_RADIO;
        case 7u: return XXEMUL_WINDOWS_GUI_ROLE_GROUP;
        default: return XXEMUL_WINDOWS_GUI_ROLE_BUTTON;
        }
    }
    if (win_equal(class_name, "Edit") || win_equal(class_name, "RichEdit") ||
        win_equal(class_name, "RichEdit20A") || win_equal(class_name, "RichEdit20W")) return XXEMUL_WINDOWS_GUI_ROLE_EDIT;
    if (win_equal(class_name, "Static")) return XXEMUL_WINDOWS_GUI_ROLE_LABEL;
    if (win_equal(class_name, "ListBox")) return XXEMUL_WINDOWS_GUI_ROLE_LIST;
    if (win_equal(class_name, "ComboBox")) return XXEMUL_WINDOWS_GUI_ROLE_COMBO;
    if (win_equal(class_name, "ScrollBar")) return XXEMUL_WINDOWS_GUI_ROLE_SCROLLBAR;
    return object->kind == WIN_GUI_CONTROL || (object->style & 0x40000000u)
        ? XXEMUL_WINDOWS_GUI_ROLE_CONTROL : XXEMUL_WINDOWS_GUI_ROLE_WINDOW;
}

static win_gui_object *win_object_geometric_parent(xxemul_windows *process, const win_gui_object *object)
{
    if (win_device_is_child(object)) return win_hwnd_at(process, object->parent);
    return NULL; /* The owner of a top-level window does not offset its bounds. */
}

static win_object_origin win_object_desktop_position(xxemul_windows *process, win_gui_object *object)
{
    win_object_origin position = {0};
    for (size_t depth = 0; object && depth < WIN_GUI_OBJECTS; ++depth) {
        position.x += object->x;
        position.y += object->y;
        object = win_object_geometric_parent(process, object);
    }
    return position;
}

static int32_t win_object_coordinate(int64_t pixel)
{
    if (pixel < INT32_MIN) return INT32_MIN;
    if (pixel > INT32_MAX) return INT32_MAX;
    return (int32_t)pixel;
}

static uint32_t win_object_flags(xxemul_windows *process, win_gui_object *object, const win_gui_object *root)
{
    uint32_t flags = XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ENABLED;
    if (object && object->host_managed) flags |= XXEMUL_WINDOWS_GUI_HOST_MANAGED;
    for (size_t depth = 0; object && depth < WIN_GUI_OBJECTS; ++depth) {
        if (!object->visible || object->destroying) flags &= ~(uint32_t)XXEMUL_WINDOWS_GUI_VISIBLE;
        if ((object->style & 0x08000000u) || object->destroying) flags &= ~(uint32_t)XXEMUL_WINDOWS_GUI_ENABLED;
        if (object == root) flags |= XXEMUL_WINDOWS_GUI_ACTIVE;
        object = win_object_geometric_parent(process, object);
    }
    return flags;
}

static win_gui_object *win_object_display_root(xxemul_windows *process, const win_message_box *box)
{
    if (box) return win_hwnd_at(process, box->handle);
    return process->device_enabled ? win_device_find_target(process) : NULL;
}

static win_object_origin win_object_raster_origin(xxemul_windows *process, const win_message_box *box, win_gui_object *root)
{
    /* A MessageBox uses the whole 640x480 guest desktop, including its backdrop. */
    win_object_origin origin = {0};
    if (!box) win_device_raster_origin(process, root, &origin.x, &origin.y);
    return origin;
}

static xxemul_windows *win_object_child_process(const win_child_process *child)
{
    return child->active && child->emulator ? child->emulator->windows : NULL;
}

static void win_object_select_display(xxemul_windows *process, xxemul_windows **selected, int *selected_modal)
{
    if (process->device_enabled && !process->process_terminated) {
        const win_message_box *box = win_message_box_current(process);
        if (win_object_display_root(process, box)) {
            int modal = box != NULL || win_device_modal_dialog(process) != NULL;
            if (!*selected || modal > *selected_modal ||
                (modal == *selected_modal && process->process_id > (*selected)->process_id)) {
                *selected = process;
                *selected_modal = modal;
            }
        }
    }
    for (size_t i = 0; i < WIN_MAX_CHILDREN; ++i) {
        xxemul_windows *child = win_object_child_process(&process->children[i]);
        if (child) win_object_select_display(child, selected, selected_modal);
    }
}

static xxemul_windows *win_object_display_process(xxemul_windows *process)
{
    xxemul_windows *selected = NULL;
    int modal = 0;
    win_object_select_display(process, &selected, &modal);
    return selected ? selected : process;
}

static win_object_origin win_object_process_origin(xxemul_windows *process)
{
    const win_message_box *box = win_message_box_current(process);
    return win_object_raster_origin(process, box, win_object_display_root(process, box));
}

static void win_object_snapshot_local(xxemul_windows *process, xxemul_windows *display,
                                      win_object_origin origin, xxemul_windows_gui_object *out, size_t *index)
{
    const win_message_box *box = out && process == display ? win_message_box_current(process) : NULL;
    win_gui_object *root = out && process == display ? win_object_display_root(process, box) : NULL;
    uint64_t focus = box && box->focus < box->count ? box->buttons[box->focus] : process->gui_input_focus;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *object = &process->gui_objects[i];
        if (!win_object_live(object)) continue;
        size_t slot = (*index)++;
        if (!out) continue;
        xxemul_windows_gui_object *entry = &out[slot];
        memset(entry, 0, sizeof(*entry));
        win_object_uuid(process, object, entry->uuid);
        win_gui_object *parent = win_hwnd_at(process, object->parent);
        if (win_object_live(parent)) win_object_uuid(process, parent, entry->parent_uuid);
        win_object_utf8(entry->title, sizeof(entry->title), object->text);
        win_object_utf8(entry->class_name, sizeof(entry->class_name), object->class_name);
        entry->role = win_object_role(object, entry->class_name);
        entry->flags = win_object_flags(process, object, root);
        if (win_window_button_check_limit(object)) {
            entry->flags |= XXEMUL_WINDOWS_GUI_HAS_CHECK_STATE;
            if (object->button_check_state == 1u) entry->flags |= XXEMUL_WINDOWS_GUI_CHECKED;
            if (object->button_check_state == 2u) entry->flags |= XXEMUL_WINDOWS_GUI_INDETERMINATE;
        }
        if ((object->style & 0x0fu) == 1u &&
            (entry->role == XXEMUL_WINDOWS_GUI_ROLE_BUTTON || win_equal(entry->class_name, "TButton") ||
             win_equal(entry->class_name, "TNewButton")))
            entry->flags |= XXEMUL_WINDOWS_GUI_DEFAULT_BUTTON;
        if (process == display && focus == win_window_handle(process, object) && (box || process->gui_input_focus_generation == object->generation))
            entry->flags |= XXEMUL_WINDOWS_GUI_FOCUSED;
        entry->control_id = object->id;
        win_object_origin position = win_object_desktop_position(process, object);
        entry->x = win_object_coordinate(position.x - origin.x);
        entry->y = win_object_coordinate(position.y - origin.y);
        entry->width = object->width;
        entry->height = object->height;
    }
}

static void win_object_snapshot_tree(xxemul_windows *process, xxemul_windows *display, win_object_origin origin,
                                     xxemul_windows_gui_object *out, size_t *index, int include_process)
{
    if (include_process) win_object_snapshot_local(process, display, origin, out, index);
    for (size_t i = 0; i < WIN_MAX_CHILDREN; ++i) {
        win_child_process *slot = &process->children[i];
        xxemul_windows *child = win_object_child_process(slot);
        if (child) win_object_snapshot_tree(child, display, origin, out, index, !slot->finished);
    }
}

xxemul_status xxemul_windows_object_snapshot(xxemul_windows *process, xxemul_windows_gui_object *out, size_t capacity, size_t *count)
{
    size_t index = 0;
    win_object_snapshot_tree(process, NULL, (win_object_origin){0}, NULL, &index, 1);
    *count = index;
    if (!out) return XXEMUL_STATUS_OK;
    if (capacity < *count) return XXEMUL_STATUS_LIMIT_REACHED;

    xxemul_windows *display = win_object_display_process(process);
    index = 0;
    win_object_snapshot_tree(process, display, win_object_process_origin(display), out, &index, 1);
    return XXEMUL_STATUS_OK;
}

static win_gui_object *win_object_from_uuid(xxemul_windows *process, const char *uuid)
{
    if (strlen(uuid) != XXEMUL_WINDOWS_GUI_UUID_SIZE - 1u) return NULL;
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *object = &process->gui_objects[i];
        if (win_object_live(object)) {
            char identifier[XXEMUL_WINDOWS_GUI_UUID_SIZE];
            win_object_uuid(process, object, identifier);
            if (win_equal(identifier, uuid)) return object;
        }
    }
    return NULL;
}

static xxemul_windows *win_object_process_from_uuid(xxemul_windows *process, const char *uuid, win_gui_object **object)
{
    if (!process->process_terminated && (*object = win_object_from_uuid(process, uuid))) return process;
    for (size_t i = 0; i < WIN_MAX_CHILDREN; ++i) {
        xxemul_windows *child = win_object_child_process(&process->children[i]);
        if (!child) continue;
        xxemul_windows *owner = win_object_process_from_uuid(child, uuid, object);
        if (owner) return owner;
    }
    return NULL;
}

static int win_object_point_inside(xxemul_windows *process, win_gui_object *object, win_object_origin origin,
                                   int32_t pointer_x, int32_t pointer_y)
{
    win_object_origin position = win_object_desktop_position(process, object);
    int64_t x = origin.x + pointer_x - position.x;
    int64_t y = origin.y + pointer_y - position.y;
    return x >= 0 && x < object->width && y >= 0 && y < object->height;
}

static int win_object_modal_button(const win_message_box *box, uint64_t handle)
{
    if (handle && handle == box->close_button) return WIN_MESSAGE_CLOSE;
    for (unsigned i = 0; i < box->count; ++i) if (box->buttons[i] == handle) return (int)i;
    return -1;
}

static int win_object_activation_key(unsigned key)
{
    return key == 0x28u || key == 0x58u || key == 0x2cu; /* Enter, keypad Enter, Space. */
}

static xxemul_status win_object_modal_event(xxemul_windows *process, win_message_box *box, win_gui_object *object,
                                           const xxemul_input_event *event)
{
    uint64_t handle = win_window_handle(process, object);
    if (handle != box->handle) {
        int button = win_object_modal_button(box, handle);
        if (button < 0 && event->type != XXEMUL_INPUT_POINTER_ABSOLUTE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (button == WIN_MESSAGE_CLOSE && event->type == XXEMUL_INPUT_KEY && win_object_activation_key(event->key)) {
            if (event->pressed && !event->repeat) (void)win_message_box_choose(process, box, WIN_MESSAGE_CLOSE);
            return XXEMUL_STATUS_OK;
        }
        if (button >= 0 && button != WIN_MESSAGE_CLOSE && event->type == XXEMUL_INPUT_KEY && event->pressed)
            box->focus = (uint8_t)button;
        if (event->type == XXEMUL_INPUT_POINTER_BUTTON &&
            !win_object_point_inside(process, object, (win_object_origin){0}, box->pointer_x, box->pointer_y)) {
            if (event->pressed) return XXEMUL_STATUS_INVALID_ARGUMENT;
            box->pressed = 0;
            return XXEMUL_STATUS_OK;
        }
    }
    (void)win_message_box_input(process, event);
    return XXEMUL_STATUS_OK;
}

static void win_object_set_focus(xxemul_windows *process, win_gui_object *object)
{
    if (object->owner_id == process->threads[process->thread_current].id) {
        (void)win_window_set_focus(process, win_window_handle(process, object));
        return;
    }
    process->gui_input_focus = win_window_handle(process, object);
    process->gui_input_focus_generation = object->generation;
}

static int win_object_stock_button(const win_gui_object *object)
{
    if (!object->parent || !win_device_stock_control(object)) return 0;
    char name[XXEMUL_WINDOWS_GUI_CLASS_SIZE];
    win_object_utf8(name, sizeof(name), object->class_name);
    switch (win_object_role(object, name)) {
    case XXEMUL_WINDOWS_GUI_ROLE_BUTTON:
    case XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX:
    case XXEMUL_WINDOWS_GUI_ROLE_RADIO:
        return 1;
    default:
        return 0;
    }
}

static xxemul_status win_object_notify_button(xxemul_windows *process, win_gui_object *object)
{
    if (!win_object_live(win_hwnd_at(process, object->parent))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_object_set_focus(process, object);
    if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
    /* WM_COMMAND with BN_CLICKED reaches the modeled parent dialog procedure. */
    if (!win_window_post(process, object->parent, 0x111u, object->id & 0xffffu, win_window_handle(process, object)))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_window_button_auto_check(process, object);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_object_stock_event(xxemul_windows *process, win_gui_object *object,
                                           const xxemul_input_event *event, win_object_origin origin)
{
    switch (event->type) {
    case XXEMUL_INPUT_POINTER_ABSOLUTE:
        process->device_x = event->x;
        process->device_y = event->y;
        return XXEMUL_STATUS_OK;
    case XXEMUL_INPUT_POINTER_BUTTON: {
        if (event->button != 1u || !win_object_stock_button(object)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        uint64_t handle = win_window_handle(process, object);
        int inside = win_object_point_inside(process, object, origin, process->device_x, process->device_y);
        if (event->pressed) {
            if (!inside) return XXEMUL_STATUS_INVALID_ARGUMENT;
            process->gui_pressed_control = handle;
            process->gui_pressed_generation = object->generation;
            win_object_set_focus(process, object);
        } else if (process->gui_pressed_control == handle && process->gui_pressed_generation == object->generation) {
            if (inside) {
                xxemul_status status = win_object_notify_button(process, object);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            process->gui_pressed_control = 0;
        }
        return XXEMUL_STATUS_OK;
    }
    case XXEMUL_INPUT_KEY:
        if (!win_object_stock_button(object) || !win_object_activation_key(event->key))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return event->pressed && !event->repeat ? win_object_notify_button(process, object) : XXEMUL_STATUS_OK;
    default:
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}

static int win_object_can_input(xxemul_windows *process, win_gui_object *object)
{
    const uint32_t needed = XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ENABLED;
    return object && (win_object_flags(process, object, NULL) & needed) == needed;
}

static xxemul_status win_object_event_local(xxemul_windows *process, win_gui_object *object, const xxemul_input_event *event)
{
    if (process->native_call_active || (unsigned)event->type > XXEMUL_INPUT_RESET) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (event->type == XXEMUL_INPUT_TEXT && (event->codepoint > 0x10ffffu || (event->codepoint >= 0xd800u && event->codepoint <= 0xdfffu)))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!object) {
        if (event->type == XXEMUL_INPUT_RESET) process->gui_pressed_control = 0;
        return win_device_event_local(process, event);
    }
    if (!win_object_can_input(process, object)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_message_box *box = win_message_box_current(process);
    win_gui_object *root = win_object_display_root(process, box);
    if (box) {
        if (!(win_object_flags(process, object, root) & XXEMUL_WINDOWS_GUI_ACTIVE))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (box->result) {
            /* Keep a normalized down/up pair valid until the guest retires
             * the already chosen dialog and invalidates these UUIDs. */
            if (event->type == XXEMUL_INPUT_RESET ||
                ((event->type == XXEMUL_INPUT_KEY || event->type == XXEMUL_INPUT_POINTER_BUTTON) && !event->pressed))
                return XXEMUL_STATUS_OK;
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        }
        return win_object_modal_event(process, box, object, event);
    }
    win_gui_object *modal = win_device_modal_dialog(process);
    if (modal && !(win_object_flags(process, object, modal) & XXEMUL_WINDOWS_GUI_ACTIVE))
        return XXEMUL_STATUS_INVALID_ARGUMENT;

    if (event->type == XXEMUL_INPUT_RESET) process->gui_pressed_control = 0;
    win_object_origin origin = win_object_raster_origin(process, NULL, root);
    if (win_device_stock_edit(object) || win_device_stock_combo(object)) {
        return event->type == XXEMUL_INPUT_RESET ? XXEMUL_STATUS_OK : win_device_edit_event(process, object, event);
    }
    if (win_device_stock_control(object) || (!object->procedure && !object->dialog_proc)) {
        if (event->type == XXEMUL_INPUT_RESET) return XXEMUL_STATUS_OK;
        return win_object_stock_event(process, object, event, origin);
    }
    if (event->type == XXEMUL_INPUT_POINTER_RELATIVE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_object_origin position = win_object_desktop_position(process, object);
    xxemul_status status = win_device_event_for(process, object, event, position.x - origin.x, position.y - origin.y, origin.x, origin.y);
    if (status == XXEMUL_STATUS_OK && ((event->type == XXEMUL_INPUT_KEY && event->pressed) ||
        (event->type == XXEMUL_INPUT_POINTER_BUTTON && event->pressed) || event->type == XXEMUL_INPUT_TEXT))
        win_object_set_focus(process, object);
    return status;
}

static xxemul_status win_object_activate_local(xxemul_windows *process, win_gui_object *object)
{
    if (process->native_call_active) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!win_object_can_input(process, object)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_message_box *box = win_message_box_current(process);
    if (box) {
        int button = win_object_modal_button(box, win_window_handle(process, object));
        if (button < 0) return XXEMUL_STATUS_INVALID_ARGUMENT;
        return win_message_box_choose(process, box, (unsigned)button) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    win_gui_object *modal = win_device_modal_dialog(process);
    if (modal && !(win_object_flags(process, object, modal) & XXEMUL_WINDOWS_GUI_ACTIVE))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (win_object_stock_button(object)) return win_object_notify_button(process, object);
    if (win_device_stock_edit(object)) {
        win_object_set_focus(process, object);
        return XXEMUL_STATUS_OK;
    }
    if (win_device_stock_control(object) || (!object->procedure && !object->dialog_proc) ||
        object->width <= 0 || object->height <= 0)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_object_set_focus(process, object);
    if (process->window_message_count > WIN_WINDOW_MESSAGES - 3u) return XXEMUL_STATUS_LIMIT_REACHED;

    win_gui_object *root = win_object_display_root(process, NULL);
    win_object_origin origin = win_object_raster_origin(process, NULL, root);
    win_object_origin position = win_object_desktop_position(process, object);
    xxemul_input_event event = {
        .type = XXEMUL_INPUT_POINTER_ABSOLUTE,
        .x = win_object_coordinate(position.x - origin.x + object->width / 2),
        .y = win_object_coordinate(position.y - origin.y + object->height / 2),
        .modifiers = process->device_modifiers
    };
    (void)win_device_event_for(process, object, &event, position.x - origin.x, position.y - origin.y, origin.x, origin.y);
    event.type = XXEMUL_INPUT_POINTER_BUTTON;
    event.button = 1u;
    event.pressed = 1u;
    (void)win_device_event_for(process, object, &event, position.x - origin.x, position.y - origin.y, origin.x, origin.y);
    event.pressed = 0u;
    (void)win_device_event_for(process, object, &event, position.x - origin.x, position.y - origin.y, origin.x, origin.y);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_object_event(xxemul_windows *session, const char *uuid, const xxemul_input_event *event)
{
    win_gui_object *object = NULL;
    xxemul_windows *display = win_object_display_process(session);
    xxemul_windows *process = uuid ? win_object_process_from_uuid(session, uuid, &object) : display;
    if (!process) return XXEMUL_STATUS_INVALID_ARGUMENT;

    xxemul_input_event local = *event;
    if (process != display && event->type == XXEMUL_INPUT_POINTER_ABSOLUTE) {
        win_object_origin source = win_object_process_origin(display);
        win_object_origin target = win_object_process_origin(process);
        local.x = win_object_coordinate((int64_t)local.x + source.x - target.x);
        local.y = win_object_coordinate((int64_t)local.y + source.y - target.y);
    }
    xxemul_status status = win_object_event_local(process, object, &local);
    if (status == XXEMUL_STATUS_OK) (void)win_child_resume_input(session, process);
    return status;
}

xxemul_status xxemul_windows_object_activate(xxemul_windows *session, const char *uuid)
{
    win_gui_object *object = NULL;
    xxemul_windows *process = win_object_process_from_uuid(session, uuid, &object);
    if (!process) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_status status = win_object_activate_local(process, object);
    if (status == XXEMUL_STATUS_OK) (void)win_child_resume_input(session, process);
    return status;
}

xxemul_status xxemul_windows_object_request_close(xxemul_windows *session, const char *uuid)
{
    win_gui_object *object = NULL;
    xxemul_windows *process = win_object_process_from_uuid(session, uuid, &object);
    if (!process || process->native_call_active || !win_object_can_input(process, object) ||
        (object->kind != WIN_GUI_WINDOW && object->kind != WIN_GUI_DIALOG) || (object->style & 0x40000000u) ||
        win_message_box_current(process)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_gui_object *modal = win_device_modal_dialog(process);
    if (modal && !(win_object_flags(process, object, modal) & XXEMUL_WINDOWS_GUI_ACTIVE))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (process->window_message_count == WIN_WINDOW_MESSAGES) return XXEMUL_STATUS_LIMIT_REACHED;
    if (!win_window_post(process, win_window_handle(process, object), 0x0010u, 0u, 0u)) /* WM_CLOSE */
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    (void)win_child_resume_input(session, process);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_object_set_check_state(xxemul_windows *session, const char *uuid, unsigned state)
{
    win_gui_object *object = NULL;
    xxemul_windows *process = win_object_process_from_uuid(session, uuid, &object);
    if (!process || process->native_call_active || !object || !win_device_stock_control(object))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    unsigned limit = win_window_button_check_limit(object);
    if (!limit || state > limit) return XXEMUL_STATUS_INVALID_ARGUMENT;
    uint64_t ignored = 0;
    return win_window_button_message(object, 0x00f1u, state, &ignored) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
}

typedef struct win_create_class {
    const char *name;
    uint32_t style;
    uint16_t ordinal;
    uint8_t kind;
} win_create_class;

static int win_object_decode_title(const char *title, uint16_t text[256])
{
    if (!title) return 1;
    size_t bytes = 0;
    while (bytes < XXEMUL_WINDOWS_GUI_TITLE_SIZE && title[bytes]) ++bytes;
    if (bytes == XXEMUL_WINDOWS_GUI_TITLE_SIZE) return 0;
    size_t units = 0;
    for (size_t offset = 0; offset < bytes;) {
        uint32_t scalar;
        size_t length;
        if (!win_utf8_scalar((const uint8_t *)title + offset, bytes - offset, &scalar, &length)) return 0;
        offset += length;
        if (scalar > 0xffffu) {
            scalar -= 0x10000u;
            text[units++] = (uint16_t)(0xd800u | (scalar >> 10u));
            scalar = 0xdc00u | (scalar & 0x3ffu);
        }
        text[units++] = (uint16_t)scalar;
    }
    return 1;
}

xxemul_status xxemul_windows_object_create(xxemul_windows *process, const xxemul_windows_gui_create_options *options,
                                          char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE])
{
    static const win_create_class classes[] = {
        [XXEMUL_WINDOWS_GUI_ROLE_WINDOW] = {"XXEmulWindow", 0x00c00000u, 0, WIN_GUI_WINDOW},
        [XXEMUL_WINDOWS_GUI_ROLE_DIALOG] = {"#32770", 0x80c00000u, 0x8002u, WIN_GUI_DIALOG},
        [XXEMUL_WINDOWS_GUI_ROLE_BUTTON] = {"Button", 0x00010000u, 0x80u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_EDIT] = {"Edit", 0x00010000u, 0x81u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_LABEL] = {"Static", 0, 0x82u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_LIST] = {"ListBox", 0x00010000u, 0x83u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_COMBO] = {"ComboBox", 0x00010002u, 0x85u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX] = {"Button", 0x00010003u, 0x80u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_RADIO] = {"Button", 0x00010009u, 0x80u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_GROUP] = {"Button", 7u, 0x80u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_SCROLLBAR] = {"ScrollBar", 0x00010000u, 0x84u, WIN_GUI_CONTROL},
        [XXEMUL_WINDOWS_GUI_ROLE_CONTROL] = {"XXEmulControl", 0, 0, WIN_GUI_CONTROL}
    };
    const uint32_t initial_flags = XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ENABLED;
    unsigned role = (unsigned)options->role;
    if (process->native_call_active || role >= sizeof(classes) / sizeof(classes[0]) ||
        (options->flags & ~initial_flags) || options->width <= 0 || options->height <= 0)
        return XXEMUL_STATUS_INVALID_ARGUMENT;

    win_gui_object *parent = options->parent_uuid ? win_object_from_uuid(process, options->parent_uuid) : NULL;
    const win_create_class *spec = &classes[role];
    if (!parent && (options->parent_uuid || spec->kind == WIN_GUI_CONTROL)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    uint16_t text[256] = {0};
    if (!win_object_decode_title(options->title, text)) return XXEMUL_STATUS_INVALID_ARGUMENT;

    uint64_t parent_handle = parent ? win_window_handle(process, parent) : 0;
    uint64_t handle = win_gui_new(process, spec->kind, parent_handle);
    if (!handle) return XXEMUL_STATUS_LIMIT_REACHED;
    win_gui_object *object = win_hwnd_at(process, handle);
    object->x = options->x;
    object->y = options->y;
    object->width = options->width;
    object->height = options->height;
    object->id = options->control_id;
    object->style = spec->style;
    object->owner_id = parent ? parent->owner_id : process->threads[process->thread_current].id;
    object->visible = (options->flags & XXEMUL_WINDOWS_GUI_VISIBLE) != 0;
    if (object->visible) object->style |= 0x10000000u; /* WS_VISIBLE */
    if (!(options->flags & XXEMUL_WINDOWS_GUI_ENABLED)) object->style |= 0x08000000u; /* WS_DISABLED */
    if (spec->kind == WIN_GUI_CONTROL) object->style |= 0x40000000u; /* WS_CHILD */
    object->class_ordinal = spec->ordinal;
    for (size_t i = 0; spec->name[i]; ++i) object->class_name[i] = (uint8_t)spec->name[i];
    memcpy(object->text, text, sizeof(text));
    object->wide = 1;
    object->host_managed = 1;
    win_object_uuid(process, object, uuid);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_windows_object_destroy(xxemul_windows *process, const char *uuid)
{
    if (process->native_call_active) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_gui_object *root = win_object_from_uuid(process, uuid);
    if (!root || !root->host_managed) return XXEMUL_STATUS_INVALID_ARGUMENT;
    uint64_t handle = win_window_handle(process, root);
    for (size_t i = 0; i < WIN_GUI_OBJECTS; ++i) {
        win_gui_object *candidate = win_hwnd_at(process, UINT64_C(0x10000) + i);
        if (!candidate || candidate == root || (candidate->host_managed && !candidate->destroying)) continue;
        win_gui_object *ancestor = candidate;
        for (size_t depth = 0; ancestor && depth < WIN_GUI_OBJECTS; ++depth) {
            if (ancestor->parent == handle) return XXEMUL_STATUS_INVALID_ARGUMENT;
            ancestor = win_hwnd_at(process, ancestor->parent);
        }
    }
    win_window_discard_tree(process, handle, 0);
    return XXEMUL_STATUS_OK;
}
