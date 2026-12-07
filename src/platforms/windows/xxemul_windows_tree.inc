/* SPDX-License-Identifier: MIT */

enum {
    WIN_TREE_LIMIT = 4096,
    WIN_TREE_SELECTED = 2,
    WIN_TREE_DROPHILITED = 8,
    WIN_TREE_EXPANDED = 0x20,
    WIN_TREE_EXPANDED_ONCE = 0x40,
    WIN_TREE_STATE_IMAGE_MASK = 0xf000,
    WIN_TREE_HAS_BUTTONS = 0x01,
    WIN_TREE_HAS_LINES = 0x02,
    WIN_TREE_LINES_AT_ROOT = 0x04
};

struct win_tree_item {
    uint64_t data;
    uint32_t handle, parent, previous, next, first, last, state;
    int32_t children, image, selected_image;
    uint16_t text[256];
    uint8_t has_children_hint, callback_text;
};

struct win_tree_view {
    uint64_t image_list[2], tooltips;
    uint32_t count, capacity, first, last, caret, drop, first_visible;
    uint32_t background, text_color, line_color, extended_style;
    uint16_t indent, row_height;
    uint8_t unicode, redraw, height_set;
    struct win_tree_item items[];
};

static int win_tree_stock_name(const win_gui_object *object)
{
    static const uint16_t name[] = {'S','y','s','T','r','e','e','V','i','e','w','3','2',0};
    return win_reg_name_equal(object->class_name, name);
}

static uint64_t win_tree_special(unsigned width, int32_t value)
{
    return width == 8u ? (uint64_t)(int64_t)value : (uint32_t)value;
}

static struct win_tree_item *win_tree_at(struct win_tree_view *tree, uint32_t slot)
{
    return slot ? &tree->items[slot - 1u] : NULL;
}

static uint32_t win_tree_slot(const struct win_tree_view *tree, uint64_t handle)
{
    if (!tree || !handle || handle > UINT32_MAX) return 0u;
    for (uint32_t i = 0u; i < tree->capacity; ++i)
        if (tree->items[i].handle == handle) return i + 1u;
    return 0u;
}

static uint32_t win_tree_handle(struct win_tree_view *tree, uint32_t slot)
{
    return slot ? win_tree_at(tree, slot)->handle : 0u;
}

static struct win_tree_view *win_tree_state(win_gui_object *control, int wide)
{
    if (control->tree_view) return control->tree_view;
    struct win_tree_view *tree = calloc(1u, sizeof(*tree));
    if (!tree) return NULL;
    tree->unicode = (uint8_t)wide;
    tree->redraw = 1u;
    tree->indent = 19u;
    tree->row_height = 16u;
    tree->background = tree->text_color = tree->line_color = UINT32_MAX;
    control->tree_view = tree;
    return tree;
}

static int win_tree_item_fields(xxemul_windows *process, struct win_tree_item *item, uint64_t address,
                                int wide, int write, xxemul_status *status)
{
    const unsigned width = win_word_size(process->emulator);
    const unsigned state_offset = width == 8u ? 16u : 8u, text_offset = state_offset + 8u;
    const unsigned image_offset = text_offset + width + 4u, data_offset = width == 8u ? 48u : 36u;
    uint8_t bytes[56];
    if (!address || !win_read(process, address, bytes, data_offset + width)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0;
    }
    const uint32_t mask = win_le32(bytes), state_mask = win_le32(bytes + state_offset + 4u);
    const uint64_t text = width == 8u ? win_le64(bytes + text_offset) : win_le32(bytes + text_offset);
    if (write) {
        if (mask & 1u) {
            uint64_t ignored;
            int32_t count = (int32_t)win_le32(bytes + text_offset + width);
            if (count > 0) {
                *status = win_gui_write_text(process, item->text, text, (uint32_t)count, wide, &ignored);
                if (*status != XXEMUL_STATUS_OK) return 0;
            }
        }
        if (mask & 2u) win_put32(bytes + image_offset, (uint32_t)item->image);
        if (mask & 4u) {
            if (width == 8u) win_put64(bytes + data_offset, item->data);
            else win_put32(bytes + data_offset, (uint32_t)item->data);
        }
        if (mask & 8u) win_put32(bytes + state_offset, item->state & state_mask);
        if (mask & 0x20u) win_put32(bytes + image_offset + 4u, (uint32_t)item->selected_image);
        if (mask & 0x40u)
            win_put32(bytes + image_offset + 8u, item->has_children_hint ? (uint32_t)item->children : item->first != 0u);
        if (!win_write(process, address, bytes, data_offset + width)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 0;
        }
    } else {
        if (mask & 1u) {
            item->callback_text = text == win_tree_special(width, -1);
            if (!text || item->callback_text) item->text[0] = 0u;
            else {
                *status = win_gui_read_text_value(process, text, wide, 256u, item->text);
                if (*status != XXEMUL_STATUS_OK) return 0;
            }
        }
        if (mask & 2u) item->image = (int32_t)win_le32(bytes + image_offset);
        if (mask & 4u) item->data = width == 8u ? win_le64(bytes + data_offset) : win_le32(bytes + data_offset);
        if (mask & 8u) item->state = (item->state & ~state_mask) | (win_le32(bytes + state_offset) & state_mask);
        if (mask & 0x20u) item->selected_image = (int32_t)win_le32(bytes + image_offset + 4u);
        if (mask & 0x40u) {
            item->has_children_hint = 1u;
            item->children = (int32_t)win_le32(bytes + image_offset + 8u);
        }
    }
    return 1;
}

static void win_tree_apply_selection(struct win_tree_view *tree, uint32_t *position, uint32_t item, uint32_t flag)
{
    if (*position) win_tree_at(tree, *position)->state &= ~flag;
    if (item) win_tree_at(tree, item)->state |= flag;
    *position = item;
}

static void win_tree_sync_selection(struct win_tree_view *tree, uint32_t slot)
{
    const uint32_t flags = win_tree_at(tree, slot)->state;
    if (flags & WIN_TREE_SELECTED)
        win_tree_apply_selection(tree, &tree->caret, slot, WIN_TREE_SELECTED);
    else if (tree->caret == slot) tree->caret = 0u;
    if (flags & WIN_TREE_DROPHILITED)
        win_tree_apply_selection(tree, &tree->drop, slot, WIN_TREE_DROPHILITED);
    else if (tree->drop == slot) tree->drop = 0u;
}

static uint32_t win_tree_insert(xxemul_windows *process, win_gui_object *control, uint64_t address, int wide,
                               xxemul_status *status)
{
    struct win_tree_view *tree = control->tree_view;
    uint64_t parent, after;
    const unsigned width = win_word_size(process->emulator);
    if (!address || !win_load(process, address, width, &parent) ||
        !win_load(process, address + width, width, &after)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    uint32_t parent_slot = win_tree_slot(tree, parent);
    if (parent && parent != win_tree_special(width, -65536) && !parent_slot) return 0u;
    struct win_tree_item item = {0};
    item.image = item.selected_image = -2; /* I_IMAGENONE */
    if (!win_tree_item_fields(process, &item, address + width * 2u, wide, 0, status)) return 0u;
    struct win_tree_item *group = win_tree_at(tree, parent_slot);
    uint32_t first = group ? group->first : tree->first, last = group ? group->last : tree->last;
    uint32_t previous = 0u;
    if (!after || after == win_tree_special(width, -65534)) previous = last;
    else if (after == win_tree_special(width, -65533)) {
        for (uint32_t candidate = first; candidate; candidate = win_tree_at(tree, candidate)->next) {
            if (win_listbox_text_order(item.text, win_tree_at(tree, candidate)->text) < 0) break;
            previous = candidate;
        }
    } else if (after != win_tree_special(width, -65535)) {
        previous = win_tree_slot(tree, after);
        if (!previous || win_tree_at(tree, previous)->parent != parent_slot) return 0u;
    }
    if (tree->count == WIN_TREE_LIMIT || process->tree_item_sequence == 0x0fffffffu) return 0u;
    uint32_t slot = 1u;
    while (slot <= tree->capacity && win_tree_at(tree, slot)->handle) ++slot;
    if (slot > tree->capacity) {
        uint32_t capacity = tree->capacity ? 2u * tree->capacity : 8u;
        struct win_tree_view *grown = realloc(tree, sizeof(*tree) + capacity * sizeof(item));
        if (!grown) return 0u;
        memset(&grown->items[grown->capacity], 0, (capacity - grown->capacity) * sizeof(item));
        grown->capacity = capacity;
        control->tree_view = tree = grown;
        group = win_tree_at(tree, parent_slot);
    }
    item.handle = UINT32_C(0x30000000) + ++process->tree_item_sequence;
    item.parent = parent_slot;
    item.previous = previous;
    item.next = previous ? win_tree_at(tree, previous)->next : first;
    *win_tree_at(tree, slot) = item;
    if (previous) win_tree_at(tree, previous)->next = slot;
    else if (group) group->first = slot;
    else tree->first = slot;
    if (item.next) win_tree_at(tree, item.next)->previous = slot;
    else if (group) group->last = slot;
    else tree->last = slot;
    ++tree->count;
    win_tree_sync_selection(tree, slot);
    return item.handle;
}

static void win_tree_remove(struct win_tree_view *tree, uint32_t slot)
{
    struct win_tree_item *item = win_tree_at(tree, slot);
    struct win_tree_item *parent = win_tree_at(tree, item->parent);
    while (item->first) win_tree_remove(tree, item->first);
    if (item->previous) win_tree_at(tree, item->previous)->next = item->next;
    else if (parent) parent->first = item->next;
    else tree->first = item->next;
    if (item->next) win_tree_at(tree, item->next)->previous = item->previous;
    else if (parent) parent->last = item->previous;
    else tree->last = item->previous;
    if (tree->caret == slot) tree->caret = 0u;
    if (tree->drop == slot) tree->drop = 0u;
    if (tree->first_visible == slot) tree->first_visible = 0u;
    memset(item, 0, sizeof(*item));
    --tree->count;
}

static uint32_t win_tree_next_visible(struct win_tree_view *tree, uint32_t slot)
{
    struct win_tree_item *item = win_tree_at(tree, slot);
    if (item && item->first && (item->state & WIN_TREE_EXPANDED)) return item->first;
    for (; item; item = win_tree_at(tree, item->parent))
        if (item->next) return item->next;
    return 0u;
}

static uint32_t win_tree_first_visible(struct win_tree_view *tree)
{
    uint32_t slot = tree->first_visible;
    for (struct win_tree_item *item = win_tree_at(tree, slot); item && item->parent; ) {
        uint32_t parent = item->parent;
        item = win_tree_at(tree, parent);
        if (!(item->state & WIN_TREE_EXPANDED)) slot = parent;
    }
    return slot ? slot : tree->first;
}

static void win_tree_reveal_ancestors(struct win_tree_view *tree, uint32_t slot)
{
    struct win_tree_item *item = win_tree_at(tree, slot);
    for (; item && item->parent; item = win_tree_at(tree, item->parent))
        win_tree_at(tree, item->parent)->state |= WIN_TREE_EXPANDED | WIN_TREE_EXPANDED_ONCE;
}

static uint32_t win_tree_relative(struct win_tree_view *tree, uint32_t slot, unsigned request)
{
    struct win_tree_item *item = win_tree_at(tree, slot);
    switch (request) {
    case 0u: return tree->first;
    case 1u: return item ? item->next : 0u;
    case 2u: return item ? item->previous : 0u;
    case 3u: return item ? item->parent : 0u;
    case 4u: return item ? item->first : tree->first;
    case 5u: return win_tree_first_visible(tree);
    case 6u: return win_tree_next_visible(tree, slot);
    case 7u: {
        if (!item) return 0u;
        if (!item->previous) return item->parent;
        slot = item->previous;
        while ((item = win_tree_at(tree, slot))->last && (item->state & WIN_TREE_EXPANDED)) slot = item->last;
        return slot;
    }
    case 8u: return tree->drop;
    case 9u: return tree->caret;
    case 10u:
        for (slot = tree->first; slot && win_tree_next_visible(tree, slot); slot = win_tree_next_visible(tree, slot)) {}
        return slot;
    default: return 0u;
    }
}

static void win_gdi_font_measure(const win_gui_object *font, int64_t *height, int64_t *advance, int64_t *leading);

struct win_tree_metrics {
    int32_t state_x, image_x, text_x, text_end;
};

static const win_gui_object *win_tree_image_list(xxemul_windows *process, struct win_tree_view *tree, unsigned kind)
{
    const win_gui_object *list = win_gui_at(process, tree->image_list[kind]);
    return list && list->kind == WIN_GUI_IMAGE_LIST ? list : NULL;
}

static int32_t win_tree_row_height(xxemul_windows *process, const win_gui_object *control, struct win_tree_view *tree)
{
    if (tree->height_set) return tree->row_height;
    const win_gui_object *normal = win_tree_image_list(process, tree, 0u);
    const win_gui_object *state = win_tree_image_list(process, tree, 1u);
    int64_t height, advance, leading;
    win_gdi_font_measure(win_gui_at(process, control->font), &height, &advance, &leading);
    if (normal && normal->height > height) height = normal->height;
    if (state && state->height > height) height = state->height;
    return height > INT16_MAX ? INT16_MAX : (int32_t)height;
}

static struct win_tree_metrics win_tree_item_metrics(xxemul_windows *process, const win_gui_object *control,
                                                     struct win_tree_view *tree, const struct win_tree_item *item)
{
    const win_gui_object *normal = win_tree_image_list(process, tree, 0u);
    const win_gui_object *state = win_tree_image_list(process, tree, 1u);
    const uint32_t style = control->style;
    unsigned level = (style & WIN_TREE_LINES_AT_ROOT) && (style & (WIN_TREE_HAS_BUTTONS | WIN_TREE_HAS_LINES));
    for (uint32_t slot = item->parent; slot; slot = win_tree_at(tree, slot)->parent) ++level;

    struct win_tree_metrics metrics;
    metrics.state_x = (int32_t)(level * tree->indent);
    metrics.image_x = metrics.state_x + (state && (item->state & WIN_TREE_STATE_IMAGE_MASK) ? state->width : 0);
    metrics.text_x = metrics.image_x + (normal ? normal->width : 0);
    int64_t height, advance, leading;
    win_gdi_font_measure(win_gui_at(process, control->font), &height, &advance, &leading);
    unsigned glyphs = 0u;
    for (size_t i = 0u; i < sizeof(item->text) / sizeof(item->text[0]) && item->text[i]; ++i) {
        if (item->text[i] >= 0xdc00u && item->text[i] <= 0xdfffu && i &&
            item->text[i - 1u] >= 0xd800u && item->text[i - 1u] <= 0xdbffu)
            continue;
        ++glyphs;
    }
    const int64_t text_end = metrics.text_x + advance * glyphs;
    metrics.text_end = text_end > INT32_MAX - 4 ? INT32_MAX - 4 : (int32_t)text_end;
    return metrics;
}

static uint64_t win_tree_item_rect(xxemul_windows *process, const win_gui_object *control,
                                  struct win_tree_view *tree, uint64_t address, int text_only, xxemul_status *status)
{
    const unsigned width = win_word_size(process->emulator);
    uint64_t handle;
    if (!address) return 0u;
    if (!win_load(process, address, (uint8_t)width, &handle)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    const uint32_t target = win_tree_slot(tree, handle);
    if (!target || control->height <= 0 || control->width <= 0) return 0u;

    const int32_t height = win_tree_row_height(process, control, tree);
    int32_t top = 0;
    uint32_t slot = win_tree_first_visible(tree);
    while (slot && slot != target && top < control->height) {
        slot = win_tree_next_visible(tree, slot);
        top += height;
    }
    if (slot != target || top >= control->height) return 0u;

    int32_t left = 0, right = control->width;
    if (text_only) {
        const struct win_tree_metrics metrics = win_tree_item_metrics(process, control, tree, win_tree_at(tree, slot));
        left = metrics.text_x;
        right = metrics.text_end + 4;
    }
    uint8_t rectangle[16];
    win_put32(rectangle, (uint32_t)left);
    win_put32(rectangle + 4u, (uint32_t)top);
    win_put32(rectangle + 8u, (uint32_t)right);
    win_put32(rectangle + 12u, (uint32_t)(top + height));
    if (win_write(process, address, rectangle, sizeof(rectangle))) return 1u;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 0u;
}

static uint64_t win_tree_hit_test(xxemul_windows *process, const win_gui_object *control,
                                 struct win_tree_view *tree, uint64_t address, xxemul_status *status)
{
    enum {
        HIT_NOWHERE = 0x0001, HIT_ICON = 0x0002, HIT_LABEL = 0x0004, HIT_INDENT = 0x0008,
        HIT_BUTTON = 0x0010, HIT_RIGHT = 0x0020, HIT_STATE_ICON = 0x0040,
        HIT_ABOVE = 0x0100, HIT_BELOW = 0x0200, HIT_TO_RIGHT = 0x0400, HIT_TO_LEFT = 0x0800
    };
    const unsigned width = win_word_size(process->emulator);
    const unsigned handle_offset = width == 8u ? 16u : 12u;
    uint8_t hit[24];
    if (!address) return 0u;
    if (!win_read(process, address, hit, handle_offset + width)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0u;
    }
    const int32_t x = (int32_t)win_le32(hit), y = (int32_t)win_le32(hit + 4u);
    uint32_t flags = x < 0 ? HIT_TO_LEFT : x >= control->width ? HIT_TO_RIGHT : 0u;
    flags |= y < 0 ? HIT_ABOVE : y >= control->height ? HIT_BELOW : 0u;
    uint32_t handle = 0u;
    if (!flags) {
        const int32_t height = win_tree_row_height(process, control, tree);
        int32_t row = y / height;
        uint32_t slot = win_tree_first_visible(tree);
        while (slot && row-- > 0) slot = win_tree_next_visible(tree, slot);
        const struct win_tree_item *item = win_tree_at(tree, slot);
        if (!item) flags = HIT_NOWHERE;
        else {
            const struct win_tree_metrics metrics = win_tree_item_metrics(process, control, tree, item);
            handle = item->handle;
            if (x >= metrics.text_end) flags = HIT_RIGHT;
            else if (x >= metrics.text_x) flags = HIT_LABEL;
            else if (x >= metrics.image_x) flags = HIT_ICON;
            else if (x >= metrics.state_x) flags = HIT_STATE_ICON;
            else if ((control->style & WIN_TREE_HAS_BUTTONS) && x >= metrics.state_x - tree->indent &&
                     (item->first || item->children))
                flags = HIT_BUTTON;
            else flags = HIT_INDENT;
        }
    }
    win_put32(hit + 8u, flags);
    if (width == 8u) win_put64(hit + handle_offset, handle);
    else win_put32(hit + handle_offset, handle);
    if (win_write(process, address, hit, handle_offset + width)) return handle;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 0u;
}

static int win_tree_message(xxemul_windows *process, win_gui_object *control, const uint64_t *arguments,
                            int wide_procedure, uint64_t *result, xxemul_status *status)
{
    const uint32_t message = (uint32_t)arguments[1], request = (uint32_t)arguments[2];
    const uint64_t parameter = arguments[3];
    const unsigned width = win_word_size(process->emulator);
    if ((message < 0x1100u || message > 0x1148u) && message != 0x2005u && message != 0x2006u && message != 0x000bu)
        return 0;
    struct win_tree_view *tree = win_tree_state(control, wide_procedure);
    if (!tree) return 1;
    uint32_t slot = win_tree_slot(tree, parameter);
    struct win_tree_item *item = win_tree_at(tree, slot);
    switch (message) {
    case 0x1100u: case 0x1132u: /* TVM_INSERTITEMA/W */
        *result = win_tree_insert(process, control, parameter, message == 0x1132u, status);
        return 1;
    case 0x1101u: /* TVM_DELETEITEM */
        if (parameter == win_tree_special(width, -65536)) {
            while (tree->first) win_tree_remove(tree, tree->first);
            *result = 1u;
        } else if (slot) {
            win_tree_remove(tree, slot);
            *result = 1u;
        }
        return 1;
    case 0x1102u: { /* TVM_EXPAND */
        const unsigned action = request & 3u;
        if (!item || !action || (!item->first && !(item->has_children_hint && item->children))) return 1;
        if (action == 2u || (action == 3u && !(item->state & WIN_TREE_EXPANDED)))
            item->state |= WIN_TREE_EXPANDED | WIN_TREE_EXPANDED_ONCE;
        else {
            item->state &= ~WIN_TREE_EXPANDED;
            if (request & 0x8000u) {
                while (item->first) win_tree_remove(tree, item->first);
                item->state &= ~WIN_TREE_EXPANDED_ONCE;
            }
        }
        *result = 1u;
        return 1;
    }
    case 0x1104u: /* TVM_GETITEMRECT */
        *result = win_tree_item_rect(process, control, tree, parameter, request != 0u, status);
        return 1;
    case 0x1105u: *result = tree->count; return 1; /* TVM_GETCOUNT */
    case 0x1106u: *result = tree->indent; return 1;
    case 0x1107u: tree->indent = request < 5u ? 5u : (uint16_t)request; return 1;
    case 0x1108u: case 0x1109u: /* TVM_[GET|SET]IMAGELIST */
        if (request == 0u || request == 2u) { /* TVSIL_NORMAL, TVSIL_STATE */
            const unsigned kind = request == 2u;
            *result = tree->image_list[kind];
            if (message == 0x1109u) tree->image_list[kind] = parameter;
        }
        return 1;
    case 0x110au: /* TVM_GETNEXTITEM */
        if (parameter && !slot && (request == 4u || request == 7u)) return 1;
        *result = win_tree_handle(tree, win_tree_relative(tree, slot, request));
        return 1;
    case 0x110bu: /* TVM_SELECTITEM */
        if (parameter && !slot) return 1;
        if (request == 9u) {
            win_tree_reveal_ancestors(tree, slot);
            win_tree_apply_selection(tree, &tree->caret, slot, WIN_TREE_SELECTED);
        } else if (request == 8u) win_tree_apply_selection(tree, &tree->drop, slot, WIN_TREE_DROPHILITED);
        else if (request == 5u && slot) {
            win_tree_reveal_ancestors(tree, slot);
            tree->first_visible = slot;
        } else return 1;
        *result = 1u;
        return 1;
    case 0x110cu: case 0x110du: case 0x113eu: case 0x113fu: {
        const int get = message == 0x110cu || message == 0x113eu;
        uint64_t handle;
        if (!parameter || !win_load(process, parameter + width, width, &handle)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        slot = win_tree_slot(tree, handle);
        if (!slot) return 1;
        item = win_tree_at(tree, slot);
        struct win_tree_item update = *item;
        if (!win_tree_item_fields(process, &update, parameter, message >= 0x113eu, get, status)) return 1;
        if (!get) {
            *item = update;
            win_tree_sync_selection(tree, slot);
        }
        *result = 1u;
        return 1;
    }
    case 0x1110u: /* TVM_GETVISIBLECOUNT */
        *result = control->height > 0 ? (uint32_t)(control->height / win_tree_row_height(process, control, tree)) : 0u;
        return 1;
    case 0x1111u: /* TVM_HITTEST */
        *result = win_tree_hit_test(process, control, tree, parameter, status);
        return 1;
    case 0x1114u: /* TVM_ENSUREVISIBLE */
        if (slot) {
            win_tree_reveal_ancestors(tree, slot);
            *result = tree->first_visible != slot;
            tree->first_visible = slot;
        }
        return 1;
    case 0x1118u: *result = tree->tooltips; tree->tooltips = parameter; return 1;
    case 0x1119u: *result = tree->tooltips; return 1;
    case 0x111bu: /* TVM_SETITEMHEIGHT */
        *result = (uint32_t)win_tree_row_height(process, control, tree);
        tree->height_set = request != UINT32_MAX;
        tree->row_height = request == 0u ? 1u : (uint16_t)(request <= INT16_MAX ? request : INT16_MAX);
        return 1;
    case 0x111cu: *result = (uint32_t)win_tree_row_height(process, control, tree); return 1;
    case 0x111du: *result = tree->background; tree->background = (uint32_t)parameter; return 1;
    case 0x111eu: *result = tree->text_color; tree->text_color = (uint32_t)parameter; return 1;
    case 0x111fu: *result = tree->background; return 1;
    case 0x1120u: *result = tree->text_color; return 1;
    case 0x1127u: /* TVM_GETITEMSTATE does not take a TVITEM. */
        item = win_tree_at(tree, win_tree_slot(tree, arguments[2]));
        if (item) *result = item->state & (uint32_t)parameter;
        return 1;
    case 0x1128u: *result = tree->line_color; tree->line_color = (uint32_t)parameter; return 1;
    case 0x1129u: *result = tree->line_color; return 1;
    case 0x112cu: /* TVM_SETEXTENDEDSTYLE */
        *result = tree->extended_style;
        tree->extended_style = (tree->extended_style & ~request) | ((uint32_t)parameter & request);
        return 1;
    case 0x112du: *result = tree->extended_style; return 1;
    case 0x2005u: *result = tree->unicode; tree->unicode = (uint8_t)(request != 0u); return 1;
    case 0x2006u: *result = tree->unicode; return 1;
    case 0x000bu: tree->redraw = (uint8_t)(request != 0u); return 1; /* WM_SETREDRAW */
    default:
        return 0;
    }
}

static int win_window_tree_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    const uint64_t ip = emulator->x86.ip;
    const int wide = ip == win_gui_stock_tree_procedure(process, 1);
    uint64_t arguments[4], result = 0u, return_address;
    if (!wide && ip != win_gui_stock_tree_procedure(process, 0)) return 0;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0u; i < 4u; ++i)
        if (!win_get_arg(process, i, &arguments[i])) return 1;
    win_gui_object *control = win_hwnd_at(process, arguments[0]);
    *status = XXEMUL_STATUS_OK;
    if (!control || !win_tree_message(process, control, arguments, wide, &result, status)) {
        uint64_t fallback = win_resolve_entry(process, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
        if (!fallback) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        emulator->x86.ip = fallback;
    } else if (*status == XXEMUL_STATUS_OK) {
        const unsigned width = win_word_size(emulator);
        if (!win_load(process, emulator->x86.gpr[XXEMUL_X86_RSP], (uint8_t)width, &return_address)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        emulator->x86.ip = return_address;
        emulator->x86.gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 20u;
        emulator->x86.gpr[XXEMUL_X86_RAX] = result;
    }
    if (info) info->next_address = emulator->x86.ip;
    return 1;
}
