/* A command may be in a submenu. Return its owning menu too so that edits
   shift entries in the right array and keep the submenu parent consistent. */
static win_menu_item *win_find_menu_item(xxemul_windows *p, win_gui_object **owner, uint32_t item,
                                          int position, unsigned depth)
{
    win_gui_object *menu = *owner;
    if (!menu || menu->kind != WIN_GUI_MENU || depth >= WIN_GUI_OBJECTS) return NULL;
    if (position) return item < menu->menu_count ? &menu->menu_items[item] : NULL;
    for (uint32_t i = 0u; i < menu->menu_count; ++i) {
        win_menu_item *entry = &menu->menu_items[i];
        if (entry->flags & 0x10u) {
            win_gui_object *sub = win_gui_at(p, entry->id);
            win_menu_item *found = win_find_menu_item(p, &sub, item, 0, depth + 1u);
            if (found) { *owner = sub; return found; }
        } else if (entry->id == item) return entry;
    }
    return NULL;
}

static int win_menu_set_item(xxemul_windows *p, win_gui_object *menu, uint32_t index, int replace,
                             const win_menu_item *value)
{
    uint64_t parent = win_window_handle(p, menu), old = 0u;
    win_gui_object *sub = NULL;
    if (replace && (menu->menu_items[index].flags & 0x10u)) old = menu->menu_items[index].id;
    if (value->flags & 0x10u) {
        uint64_t ancestor = parent;
        sub = win_gui_at(p, value->id);
        if (!sub || sub->kind != WIN_GUI_MENU || (sub->parent && old != value->id)) goto invalid;
        for (unsigned i = 0u; ancestor && i < WIN_GUI_OBJECTS; ++i) {
            win_gui_object *node = win_gui_at(p, ancestor);
            if (ancestor == value->id) goto invalid;
            ancestor = node ? node->parent : 0u;
        }
    }
    if (!replace) {
        /* Restored menus only have space for the serialized entries. */
        if (menu->menu_count >= 32u) { p->last_error = 8u; return 0; }
        win_menu_item *items = (win_menu_item *)realloc(menu->menu_items, (menu->menu_count + 1u) * sizeof(*items));
        if (!items) { p->last_error = 8u; return 0; }
        menu->menu_items = items;
        memmove(menu->menu_items + index + 1u, menu->menu_items + index,
                (menu->menu_count - index) * sizeof(*menu->menu_items));
        ++menu->menu_count;
    } else if (old && (!sub || old != value->id)) {
        win_menu_release(p, old, 0u);
    }
    menu->menu_items[index] = *value;
    if (sub) sub->parent = parent;
    return 1;
invalid:
    p->last_error = 1401u;
    return 0;
}

static int win_menu_edit(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result, xxemul_status *status)
{
    int append = win_equal(name, "AppendMenuA") || win_equal(name, "AppendMenuW");
    int insert = win_equal(name, "InsertMenuA") || win_equal(name, "InsertMenuW");
    int by_info = win_equal(name, "InsertMenuItemA") || win_equal(name, "InsertMenuItemW");
    int replace = win_equal(name, "ModifyMenuA") || win_equal(name, "ModifyMenuW");
    int check = win_equal(name, "CheckMenuItem"), enable = win_equal(name, "EnableMenuItem");
    int state = win_equal(name, "GetMenuState"), submenu = win_equal(name, "GetSubMenu");
    int remove = win_equal(name, "RemoveMenu"), erase = win_equal(name, "DeleteMenu");
    int id = win_equal(name, "GetMenuItemID"), count = win_equal(name, "GetMenuItemCount");
    win_gui_object *menu;
    win_menu_item *entry;
    uint32_t index;
    if (!append && !insert && !by_info && !replace && !check && !enable && !state &&
        !submenu && !remove && !erase && !id && !count) return 0;
    menu = win_gui_at(p, a[0]);
    if (check || enable || state || id || count) *result = UINT32_MAX;
    if (!menu || menu->kind != WIN_GUI_MENU) { p->last_error = 1401u; return 1; }
    if (count) { *result = menu->menu_count; return 1; }
    int position = id || submenu || (by_info ? (uint32_t)a[2] != 0u : (a[2] & 0x400u) != 0u);
    entry = append ? NULL : win_find_menu_item(p, &menu, (uint32_t)a[1], position, 0u);
    if (!entry && !append && !insert && !by_info) { p->last_error = 1456u; return 1; }
    index = entry ? (uint32_t)(entry - menu->menu_items) : menu->menu_count;
    if (append || insert || by_info || replace) {
        win_menu_item value = {0};
        uint64_t text = 0u;
        if (by_info) {
            uint8_t bytes[80];
            int wide_ptr = win_word_size(p->emulator) == 8u;
            if (!a[3]) return 1;
            if (!win_read(p, a[3], bytes, 4u)) goto fault;
            uint32_t size = win_le32(bytes);
            if (size != (wide_ptr ? 80u : 48u) && size != (wide_ptr ? 72u : 44u)) {
                p->last_error = 87u;
                return 1;
            }
            if (!win_read(p, a[3], bytes, size)) goto fault;
            uint32_t mask = win_le32(bytes + 4);
            if (mask & 0x110u) value.flags = win_le32(bytes + 8);
            if (mask & 1u) value.flags |= win_le32(bytes + 12);
            if (mask & 2u) value.id = win_le32(bytes + 16);
            if (mask & 4u) {
                uint64_t sub = wide_ptr ? win_le64(bytes + 24) : win_le32(bytes + 20);
                if (sub) { value.flags |= 0x10u; value.id = sub; }
            }
            if (mask & 0x50u) text = wide_ptr ? win_le64(bytes + 56) : win_le32(bytes + 36);
        } else {
            value.flags = (uint32_t)a[append ? 1 : 2] & ~0x400u;
            value.id = a[append ? 2 : 3];
            text = a[append ? 3 : 4];
            if (!text && !(value.flags & 0x104u)) value.flags |= 0x800u;
        }
        if (text && !(value.flags & 0x904u) && !win_gui_text(p, text, win_suffix(name, "W"), value.text)) goto fault;
        *result = win_menu_set_item(p, menu, index, replace, &value);
    } else if (check || enable) {
        uint32_t mask = check ? 8u : 3u;
        *result = entry->flags & mask;
        entry->flags = (entry->flags & ~mask) | ((uint32_t)a[2] & mask);
    } else if (erase || remove) {
        if (entry->flags & 0x10u) {
            win_gui_object *sub = win_gui_at(p, entry->id);
            if (erase) win_menu_release(p, entry->id, 0u);
            else if (sub && sub->kind == WIN_GUI_MENU) sub->parent = 0u;
        }
        --menu->menu_count;
        memmove(entry, entry + 1, (menu->menu_count - index) * sizeof(*entry));
        *result = 1u;
    } else if (state) {
        *result = entry->flags;
        if (entry->flags & 0x10u) {
            win_gui_object *sub = win_gui_at(p, entry->id);
            if (sub) *result = (entry->flags & 0xffu) | (sub->menu_count << 8);
        }
    } else if (id) {
        if (!(entry->flags & 0x10u)) *result = (uint32_t)entry->id;
    } else if (submenu && (entry->flags & 0x10u)) *result = entry->id;
    return 1;
fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}

static uint64_t win_system_menu(xxemul_windows *p, win_gui_object *window, int reset)
{
    static const struct { uint32_t id; const char *label; } commands[] = {
        {0xf120u, "&Restore"}, {0xf010u, "&Move"}, {0xf000u, "&Size"},
        {0xf020u, "Mi&nimize"}, {0xf030u, "Ma&ximize"}, {0u, ""}, {0xf060u, "&Close\tAlt+F4"}
    };
    if (reset) {
        win_menu_release(p, window->system_menu, 0u);
        window->system_menu = 0u;
        return 0u;
    }
    if (window->system_menu || !(window->style & 0x80000u)) return window->system_menu;
    uint64_t handle = win_gui_new(p, WIN_GUI_MENU, win_window_handle(p, window));
    win_gui_object *menu = win_gui_at(p, handle);
    if (!menu) { p->last_error = 8u; return 0u; }
    for (unsigned i = 0u; i < sizeof(commands) / sizeof(*commands); ++i) {
        win_menu_item value = {0};
        value.id = commands[i].id;
        if (!value.id) value.flags = 0x800u;
        if ((!i && !(window->style & 0x21000000u)) || (i == 2u && !(window->style & 0x40000u)) ||
            (i == 3u && !(window->style & 0x20000u)) || (i == 4u && !(window->style & 0x10000u)))
            value.flags |= 1u;
        for (size_t j = 0u; commands[i].label[j]; ++j) value.text[j] = (uint8_t)commands[i].label[j];
        if (!win_menu_set_item(p, menu, i, 0, &value)) { win_menu_release(p, handle, 0u); return 0u; }
    }
    window->system_menu = handle;
    return handle;
}
