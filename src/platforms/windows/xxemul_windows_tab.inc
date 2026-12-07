static int win_tab_item_fields(xxemul_windows *process, win_tab_item *item, uint64_t address, int wide, int write,
                               xxemul_status *status)
{
    unsigned width = win_word_size(process->emulator);
    unsigned text_offset = width == 8u ? 16u : 12u;
    unsigned data_offset = width == 8u ? 32u : 24u;
    uint8_t fields[40];
    if (!win_read(process, address, fields, data_offset + width)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 0;
    }
    uint32_t mask = win_le32(fields), state_mask = win_le32(fields + 8u);
    uint64_t text = width == 8u ? win_le64(fields + text_offset) : win_le32(fields + text_offset);
    if (write) {
        if (mask & 1u) {
            uint64_t ignored;
            *status = win_gui_write_text(process, item->text, text, win_le32(fields + text_offset + width), wide, &ignored);
            if (*status != XXEMUL_STATUS_OK) return 0;
        }
        if (mask & 2u) win_put32(fields + text_offset + width + 4u, (uint32_t)item->image);
        if (mask & 8u) {
            if (width == 8u) win_put64(fields + data_offset, item->data);
            else win_put32(fields + data_offset, (uint32_t)item->data);
        }
        if (mask & 16u) win_put32(fields + 4u, item->state & state_mask);
        if (!win_write(process, address, fields, data_offset + width)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 0;
        }
    } else {
        if (mask & 1u) {
            *status = win_gui_read_text_value(process, text, wide, 256u, item->text);
            if (*status != XXEMUL_STATUS_OK) return 0;
        }
        if (mask & 2u) item->image = (int32_t)win_le32(fields + text_offset + width + 4u);
        if (mask & 8u) item->data = width == 8u ? win_le64(fields + data_offset) : win_le32(fields + data_offset);
        if (mask & 16u) item->state = (item->state & ~state_mask) | (win_le32(fields + 4u) & state_mask);
    }
    return 1;
}

static int win_tab_message(xxemul_windows *process, win_gui_object *tab, const uint64_t *arg,
                           uint64_t *result, xxemul_status *status)
{
    uint32_t message = (uint32_t)arg[1], index = (uint32_t)arg[2];
    int wide = message >= 0x133cu;
    switch (message) {
    case 0x1304u: /* TCM_GETITEMCOUNT */
        *result = tab->tab_count;
        return 1;
    case 0x1305u: case 0x133cu: /* TCM_GETITEMA/W */
        *result = index < tab->tab_count && win_tab_item_fields(process, &tab->tab_items[index], arg[3], wide, 1, status);
        return 1;
    case 0x1306u: case 0x133du: { /* TCM_SETITEMA/W */
        if (index >= tab->tab_count) return 1;
        win_tab_item item = tab->tab_items[index];
        if (win_tab_item_fields(process, &item, arg[3], wide, 0, status)) {
            tab->tab_items[index] = item;
            *result = 1u;
        }
        return 1;
    }
    case 0x1307u: case 0x133eu: { /* TCM_INSERTITEMA/W */
        win_tab_item item = {0};
        item.image = -1;
        *result = UINT64_MAX;
        if ((int32_t)index < 0 || !win_tab_item_fields(process, &item, arg[3], wide, 0, status)) return 1;
        if (index > tab->tab_count) index = tab->tab_count;
        if (tab->tab_count == tab->tab_capacity) {
            uint32_t capacity = tab->tab_capacity ? tab->tab_capacity * 2u : 8u;
            win_tab_item *items = capacity <= 4096u ? realloc(tab->tab_items, capacity * sizeof(*items)) : NULL;
            if (!items) return 1;
            tab->tab_items = items;
            tab->tab_capacity = capacity;
        }
        memmove(&tab->tab_items[index + 1u], &tab->tab_items[index], (tab->tab_count - index) * sizeof(item));
        tab->tab_items[index] = item;
        if (!tab->tab_count || (tab->tab_selection && index < tab->tab_selection)) ++tab->tab_selection;
        ++tab->tab_count;
        *result = index;
        return 1;
    }
    case 0x1308u: /* TCM_DELETEITEM */
        if (index < tab->tab_count) {
            --tab->tab_count;
            memmove(&tab->tab_items[index], &tab->tab_items[index + 1u], (tab->tab_count - index) * sizeof(*tab->tab_items));
            if (index + 1u < tab->tab_selection || tab->tab_selection > tab->tab_count) --tab->tab_selection;
            *result = 1u;
        }
        return 1;
    case 0x1309u: /* TCM_DELETEALLITEMS */
        tab->tab_count = tab->tab_selection = 0u;
        *result = 1u;
        return 1;
    case 0x130bu: /* TCM_GETCURSEL */
    case 0x130cu: /* TCM_SETCURSEL */
        *result = tab->tab_selection ? tab->tab_selection - 1u : UINT64_MAX;
        if (message == 0x130cu) {
            if (index < tab->tab_count) tab->tab_selection = index + 1u;
            else if (index == UINT32_MAX) tab->tab_selection = 0u;
            else *result = UINT64_MAX;
        }
        return 1;
    case 0x1328u: { /* TCM_ADJUSTRECT */
        uint8_t rect[16];
        if (!win_read(process, arg[3], rect, sizeof(rect))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        int32_t border[4] = {2, 2, -2, -2};
        unsigned edge = (tab->style & 0x80u) ? 0u : 1u; /* TCS_VERTICAL */
        if (tab->style & 2u) edge += 2u; /* TCS_BOTTOM or TCS_RIGHT */
        border[edge] *= 11;
        for (size_t side = 0u; side < 4u; ++side)
            win_put32(rect + side * 4u, win_le32(rect + side * 4u) + (uint32_t)(arg[2] ? -border[side] : border[side]));
        if (!win_write(process, arg[3], rect, sizeof(rect))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    case 0x132cu: /* TCM_GETROWCOUNT */
        *result = tab->tab_count ? 1u : 0u;
        return 1;
    default:
        return 0;
    }
}

static int win_window_tab_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    uint64_t ip = emulator->x86.ip, arguments[4], result = 0u, return_address, fallback;
    int wide = ip == win_gui_stock_tab_procedure(process, 1);
    if (!wide && ip != win_gui_stock_tab_procedure(process, 0)) return 0;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0; i < 4u; ++i)
        if (!win_get_arg(process, (unsigned)i, &arguments[i])) return 1;
    win_gui_object *tab = win_hwnd_at(process, arguments[0]);
    *status = XXEMUL_STATUS_OK;
    if (!tab || !win_tab_message(process, tab, arguments, &result, status)) {
        fallback = win_resolve_entry(process, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
        if (!fallback) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        emulator->x86.ip = fallback;
    } else if (*status == XXEMUL_STATUS_OK) {
        unsigned width = win_word_size(emulator);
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
