/* SPDX-License-Identifier: MIT */

static xxemul_status win_device_edit_event(xxemul_windows *, win_gui_object *, const xxemul_input_event *);

static int win_edit_stock_name(const win_gui_object *object)
{
    static const uint16_t name[] = {'E', 'd', 'i', 't', 0};
    return object->class_ordinal == 0x81u || win_reg_name_equal(object->class_name, name);
}

static int win_richedit_stock_name(const win_gui_object *object)
{
    static const uint16_t name[] = {'R', 'i', 'c', 'h', 'E', 'd', 'i', 't', 0};
    return object->class_ordinal == WIN_GUI_RICHEDIT_ORDINAL || win_reg_name_equal(object->class_name, name);
}

static unsigned win_richedit_text_size(const uint16_t *text)
{
    unsigned size = 0u;
    while (size < 255u && text[size]) ++size;
    return size;
}

static unsigned win_richedit_clamp(int32_t position, unsigned length)
{
    if (position < 0) return 0u;
    if ((unsigned)position > length) return length;
    return (unsigned)position;
}

static int win_richedit_word(uint16_t c)
{
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || win_reg_fold(c) != c;
}

static xxemul_status win_richedit_find(xxemul_windows *process, const win_gui_object *editor, uint32_t message,
                                       uint32_t flags, uint64_t address, uint64_t *result)
{
    const unsigned width = win_word_size(process->emulator);
    unsigned length;
    const uint16_t *text = win_gui_whole_text(editor, &length);
    const int extended = message == 0x44fu || message == 0x47cu;
    const int wide = message == 0x47bu || message == 0x47cu;
    uint64_t first, last, needle_address;
    uint16_t needle[256];
    *result = width == 8u ? UINT64_MAX : UINT32_MAX;
    if (!address || !win_load(process, address, 4u, &first) || !win_load(process, address + 4u, 4u, &last) ||
        !win_load(process, address + 8u, (uint8_t)width, &needle_address)) return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status read = needle_address ? win_gui_read_text_value(process, needle_address, wide, 256u, needle) : XXEMUL_STATUS_LIMIT_REACHED;
    if (read == XXEMUL_STATUS_ADDRESS_FAULT) return read;
    unsigned needle_length = read == XXEMUL_STATUS_OK ? win_richedit_text_size(needle) : 0u;
    unsigned start = win_richedit_clamp((int32_t)first, length);
    unsigned end = (int32_t)last == -1 ? length : win_richedit_clamp((int32_t)last, length);
    uint32_t match_begin = UINT32_MAX, match_end = UINT32_MAX;
    if (needle_length && end >= start && needle_length <= end - start) {
        for (unsigned at = start; at <= end - needle_length; ++at) {
            unsigned after = at + needle_length;
            if ((flags & 2u) && ((at && win_richedit_word(text[at - 1u])) || win_richedit_word(text[after]))) continue;
            unsigned i = 0u;
            for (; i < needle_length; ++i) {
                uint16_t actual = text[at + i], expected = needle[i];
                if (flags & 4u ? actual != expected : win_reg_fold(actual) != win_reg_fold(expected)) break;
            }
            if (i != needle_length) continue;
            match_begin = at;
            match_end = after;
            *result = at;
            break;
        }
    }
    if (extended && (!win_store(process, address + 8u + width, 4u, match_begin) ||
                     !win_store(process, address + 12u + width, 4u, match_end))) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static int win_richedit_message(xxemul_windows *process, win_gui_object *editor, const uint64_t *args,
                                int wide, uint64_t *result, xxemul_status *status)
{
    const uint32_t message = (uint32_t)args[1];
    unsigned length;
    const uint16_t *text = win_gui_whole_text(editor, &length);
    unsigned start = win_richedit_clamp(editor->rich_selection_start, length);
    unsigned end = win_richedit_clamp(editor->rich_selection_end, length);
    if (message == 0x438u || message == 0x44fu || message == 0x47bu || message == 0x47cu) {
        *status = win_richedit_find(process, editor, message, (uint32_t)args[2], args[3], result);
    } else if (message == 0xb0u || message == 0x434u) { /* EM_GETSEL / EM_EXGETSEL */
        uint64_t first = message == 0xb0u ? args[2] : args[3];
        uint64_t last = message == 0xb0u ? args[3] : args[3] + 4u;
        if ((first && !win_store(process, first, 4u, start)) || (last && !win_store(process, last, 4u, end)))
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (message == 0xb0u) *result = start > 65535u || end > 65535u ? UINT64_C(0xffffffff) : start | (end << 16u);
    } else if (message == 0xb1u || message == 0x437u) { /* EM_SETSEL / EM_EXSETSEL */
        uint64_t first = args[2], last = args[3];
        if (message == 0x437u && (!win_load(process, args[3], 4u, &first) || !win_load(process, args[3] + 4u, 4u, &last))) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        start = (int32_t)first == -1 ? end : win_richedit_clamp((int32_t)first, length);
        end = (int32_t)first == -1 ? start : ((int32_t)last == -1 ? length : win_richedit_clamp((int32_t)last, length));
        editor->rich_selection_start = start < end ? start : end;
        editor->rich_selection_end = end < start ? start : end;
        if (message == 0x437u) *result = editor->rich_selection_end;
    } else if (message == 0xc2u) { /* EM_REPLACESEL */
        uint16_t *inserted, *joined;
        uint32_t count;
        *status = win_gui_read_whole_text(process, args[3], wide, &inserted, &count);
        if (*status != XXEMUL_STATUS_OK) return 1;
        const unsigned tail = length - end;
        joined = (uint16_t *)malloc(((size_t)start + count + tail + 1u) * sizeof(*joined));
        if (joined) {
            memcpy(joined, text, start * sizeof(*joined));
            memcpy(joined + start, inserted, count * sizeof(*joined));
            memcpy(joined + start + count, text + end, tail * sizeof(*joined));
        }
        if (!joined || !win_gui_store_text(editor, joined, start + count + tail)) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        else editor->rich_selection_start = editor->rich_selection_end = start + count;
        free(joined);
        free(inserted);
    } else if (message == 0xcu) { /* WM_SETTEXT */
        *status = win_gui_message(process, args[0], message, args[2], args[3], wide, result);
        if (*status == XXEMUL_STATUS_OK && *result) editor->rich_selection_start = editor->rich_selection_end = 0u;
    } else return 0;
    return 1;
}

/* All three edit messages count offsets in the stored text. The CR and
 * LF of a CRLF pair belong to the preceding line, and a final line break
 * starts one more (empty) line. */
static int win_edit_line_message(const win_gui_object *editor, uint32_t message, int32_t index, uint64_t *result)
{
    enum { LINE_COUNT = 0xbau, LINE_INDEX = 0xbbu, LINE_FROM_CHAR = 0xc9u };
    if (message != LINE_COUNT && message != LINE_INDEX && message != LINE_FROM_CHAR) return 0;
    unsigned line = 0u, start = 0u;
    unsigned position = index == -1 ? editor->rich_selection_start : (unsigned)index;
    if (editor->style & 4u) {
        const uint16_t *text = win_gui_whole_text(editor, NULL);
        for (unsigned i = 0u; text[i]; ++i) {
            if (text[i] != '\r' && text[i] != '\n') continue;
            if (text[i] == '\r' && text[i + 1u] == '\n') ++i;
            if (message == LINE_INDEX && index != -1) {
                if (line == (unsigned)index) break;
            } else if (message != LINE_COUNT && i >= position) break;
            ++line;
            start = i + 1u;
        }
    }
    if (message == LINE_COUNT) *result = line + 1u;
    else if (message == LINE_FROM_CHAR) *result = line;
    else *result = index == -1 || line == (unsigned)index ? start : UINT64_MAX;
    return 1;
}

static int win_edit_message(xxemul_windows *process, win_gui_object *editor, const uint64_t *args,
                            int wide, uint64_t *result, xxemul_status *status)
{
    uint32_t message = (uint32_t)args[1];
    if (win_edit_line_message(editor, message, (int32_t)args[2], result)) return 1;
    if (message == 0x102u) { /* WM_CHAR */
        uint32_t value = wide ? (uint16_t)args[2] : win_reg_ansi((uint8_t)args[2]);
        uint16_t high = editor->edit_pending_surrogate;
        editor->edit_pending_surrogate = 0u;
        if (value >= 0xd800u && value <= 0xdbffu) {
            editor->edit_pending_surrogate = (uint16_t)value;
            return 1;
        }
        if (value >= 0xdc00u && value <= 0xdfffu) {
            if (!high) return 1;
            value = 0x10000u + ((uint32_t)(high - 0xd800u) << 10u) + value - 0xdc00u;
        }
        if (value == 8u) {
            const xxemul_input_event event = {.type = XXEMUL_INPUT_KEY, .key = 0x2au, .pressed = 1u};
            *status = win_device_edit_event(process, editor, &event);
        } else if (value >= 32u && value != 127u) {
            const xxemul_input_event event = {.type = XXEMUL_INPUT_TEXT, .codepoint = value};
            *status = win_device_edit_event(process, editor, &event);
        }
        return 1;
    }
    if (message == 0xc5u || message == 0xd5u) { /* EM_SETLIMITTEXT / EM_GETLIMITTEXT */
        if (message == 0xc5u) {
            uint32_t maximum = (editor->style & 0x0004u) ? UINT32_MAX : 0x7ffffffeu;
            editor->edit_limit = !args[2] || args[2] > maximum ? maximum : (uint32_t)args[2];
        } else *result = editor->edit_limit ? editor->edit_limit : 32767u;
        return 1;
    }
    return (message == 0xcu || message == 0xb0u || message == 0xb1u || message == 0xc2u) &&
        win_richedit_message(process, editor, args, wide, result, status);
}

static int win_window_text_control_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    uint64_t ip = emulator->x86.ip, args[4], result = 0u, return_address;
    int edit = ip == win_gui_stock_edit_procedure(process, 0) || ip == win_gui_stock_edit_procedure(process, 1);
    int wide = ip == (edit ? win_gui_stock_edit_procedure(process, 1) : win_gui_stock_richedit_procedure(process, 1));
    if (!edit && !wide && ip != win_gui_stock_richedit_procedure(process, 0)) return 0;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0; i < 4u; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    win_gui_object *editor = win_hwnd_at(process, args[0]);
    *status = XXEMUL_STATUS_OK;
    if (!editor || !(edit ? win_edit_message(process, editor, args, wide, &result, status) :
                           win_richedit_message(process, editor, args, wide, &result, status))) {
        uint64_t fallback = win_resolve_entry(process, "user32.dll", wide ? "DefWindowProcW" : "DefWindowProcA", NULL);
        if (!fallback) {
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        emulator->x86.ip = fallback;
    } else if (*status == XXEMUL_STATUS_OK) {
        uint8_t width = win_word_size(emulator);
        if (!win_load(process, emulator->x86.gpr[XXEMUL_X86_RSP], width, &return_address)) {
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
