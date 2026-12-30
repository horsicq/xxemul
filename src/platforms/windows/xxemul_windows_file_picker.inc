/* SPDX-License-Identifier: MIT */
/* Built-in Open/Save dialog of comdlg32. It is a message box (same modal wait,
 * buttons and text screen) with a file list, a name field and a file type. */

enum { WIN_PICKER_ROWS = 13, WIN_PICKER_FILTERS = 12, WIN_PICKER_COLS = 76, WIN_PICKER_LINES = 23 };

typedef struct win_file_picker {
    uint64_t record; /* OPENFILENAME */
    char directory[1024], name[1024], extension[64];
    char labels[WIN_PICKER_FILTERS][256], patterns[WIN_PICKER_FILTERS][1024];
    const char *note;
    win_find_state list;
    size_t selected, top;
    unsigned filters, filter;
    uint8_t wide, save, done;
} win_file_picker;

static void win_file_picker_destroy(win_message_box *box)
{
    if (!box->picker) return;
    free(box->picker->list.records);
    free(box->picker);
    box->picker = NULL;
}

static const char *win_picker_name(const win_file_picker *picker, size_t index)
{
    return picker->list.records[index].name;
}

static int win_picker_folder(const win_file_picker *picker, size_t index)
{
    return (win_le32(picker->list.records[index].metadata) & 0x10u) != 0;
}

/* "C:\" and "\" are the only roots; every other directory has no trailing separator. */
static int win_picker_root(const char *path)
{
    size_t length = strlen(path);
    return length <= 1u || (length == 3u && path[1] == ':');
}

static int win_picker_collect(xxemul_windows *p, const char *directory, const char *pattern, win_find_state *state)
{
    char guest[1024], host[WIN_HOST_PATH_CAPACITY];
    const char *relative = NULL;
    if (!win_copy(guest, sizeof(guest), directory)) return 0;
    for (char *at = guest; *at; ++at)
        if (*at == '\\') *at = '/';
    struct xxemul_fat *image = win_drive_image(p, guest, &relative);
    if (image) return win_find_collect_fat(p, image, relative, pattern, state);
    return win_guest_path(p, guest, host, sizeof(host)) && win_find_collect(p, host, pattern, state, 0);
}

/* As above, but an existing directory without a match is an empty list, not an error. */
static int win_picker_list(xxemul_windows *p, const char *directory, const char *pattern, win_find_state *state)
{
    p->last_error = 0;
    return win_picker_collect(p, directory, pattern, state) || (!state->count && (p->last_error == 2u || p->last_error == 18u));
}

/* A filter is a list of patterns such as "*.exe;*.dll". */
static int win_picker_matches(const char *patterns, const char *name)
{
    char pattern[1024];
    while (*patterns) {
        size_t length = strcspn(patterns, ";");
        while (length && *patterns == ' ') ++patterns, --length;
        if (length && length < sizeof(pattern)) {
            memcpy(pattern, patterns, length);
            while (length && pattern[length - 1u] == ' ') --length;
            pattern[length] = 0;
            if (win_find_match(pattern, name)) return 1;
        }
        patterns += strcspn(patterns, ";");
        if (*patterns) ++patterns;
    }
    return 0;
}

static int win_picker_open_directory(xxemul_windows *p, win_file_picker *picker, const char *directory)
{
    win_find_state all = {0}, list = {0};
    win_find_record parent = {0};
    int ok = win_picker_list(p, directory, "*", &all);
    if (ok && !win_picker_root(directory)) {
        win_put32(parent.metadata, 0x10u);
        memcpy(parent.name, "..", 3u);
        ok = win_find_add(p, &list, &parent);
    }
    for (int files = 0; ok && files < 2; ++files) {
        for (size_t i = 0; ok && i < all.count; ++i) {
            const win_find_record *record = &all.records[i];
            int folder = (win_le32(record->metadata) & 0x10u) != 0;
            if (folder == files || (files && picker->filters && !win_picker_matches(picker->patterns[picker->filter], record->name))) continue;
            ok = win_find_add(p, &list, record);
        }
    }
    free(all.records);
    if (!ok || (directory != picker->directory && !win_copy(picker->directory, sizeof(picker->directory), directory))) {
        free(list.records);
        return 0;
    }
    for (char *at = picker->directory; *at; ++at)
        if (*at == '/') *at = '\\';
    free(picker->list.records);
    picker->list = list;
    picker->selected = SIZE_MAX;
    picker->top = 0;
    return 1;
}

static void win_picker_select(win_file_picker *picker, size_t index)
{
    if (index >= picker->list.count) return;
    picker->selected = index;
    if (index < picker->top) picker->top = index;
    if (index >= picker->top + WIN_PICKER_ROWS) picker->top = index - WIN_PICKER_ROWS + 1u;
    (void)win_copy(picker->name, sizeof(picker->name), win_picker_name(picker, index));
    picker->note = NULL;
}

static size_t win_picker_units(const char *text, int wide)
{
    return wide ? win_path_to_utf16(text, NULL, 0u) : win_path_to_ansi(text, NULL, 0u);
}

/* Store the chosen path; a buffer that is too small fails the call as FNERR_BUFFERTOOSMALL. */
static void win_picker_finish(xxemul_windows *p, win_file_picker *picker, const char *path)
{
    const uint8_t width = win_word_size(p->emulator);
    const unsigned big = width == 8u;
    const uint64_t record = picker->record;
    uint64_t file = 0, capacity = 0, title = 0, title_capacity = 0;
    const char *slash = strrchr(path, '\\'), *base = slash ? slash + 1 : path, *dot = strrchr(base, '.');
    size_t units = win_picker_units(path, picker->wide);
    size_t title_units = win_picker_units(base, picker->wide);
    size_t extension_units = dot ? win_picker_units(dot + 1, picker->wide) : 0u;
    if (!win_load(p, record + (big ? 48u : 28u), width, &file) || !win_load(p, record + (big ? 56u : 32u), 4u, &capacity) ||
        !win_load(p, record + (big ? 64u : 36u), width, &title) || !win_load(p, record + (big ? 72u : 40u), 4u, &title_capacity)) {
        p->dialog_error = 0xffffu;
        return;
    }
    if (units == SIZE_MAX || title_units == SIZE_MAX || extension_units == SIZE_MAX) {
        p->dialog_error = 0xffffu;
        return;
    }
    if (file && units >= capacity) {
        p->dialog_error = 0x3003u;
        if (capacity * (picker->wide ? 2u : 1u) >= 2u) (void)win_store(p, file, 2u, units + 1u);
        return;
    }
    if ((file && !win_write_path(p, file, path, (size_t)capacity, picker->wide)) ||
        (title && title_units < title_capacity && !win_write_path(p, title, base, (size_t)title_capacity, picker->wide)) ||
        !win_store(p, record + (big ? 100u : 56u), 2u, units - title_units) ||
        !win_store(p, record + (big ? 102u : 58u), 2u, dot ? units - extension_units : 0u) ||
        !win_store(p, record + (big ? 44u : 24u), 4u, picker->filters ? picker->filter + 1u : 0u)) {
        p->dialog_error = 0xffffu;
        return;
    }
    picker->done = 1u;
}

/* The Open/Save button: enter a folder, apply a typed pattern or take the file.
 * Returns 1 when the dialog should close. */
static int win_file_picker_accept(xxemul_windows *p, win_message_box *box)
{
    win_file_picker *picker = box->picker;
    char path[2048], folder[2048], *slash;
    win_find_state found = {0};
    picker->note = NULL;
    if (!picker->name[0]) return 0;
    if (strpbrk(picker->name, "*?") && !strpbrk(picker->name, "\\/:")) {
        if (!picker->filters) picker->filters = 1u, picker->labels[0][0] = 0;
        (void)win_copy(picker->patterns[picker->filter], sizeof(picker->patterns[0]), picker->name);
        (void)win_picker_open_directory(p, picker, picker->directory);
        return 0;
    }
    if (!strcmp(picker->name, "..")) {
        if (!win_copy(path, sizeof(path), picker->directory)) return 0;
        slash = strrchr(path, '\\');
        if (slash) slash[slash == path || slash[-1] == ':' ? 1 : 0] = 0;
    } else if (picker->name[0] == '\\' || picker->name[0] == '/' || picker->name[1] == ':') {
        snprintf(path, sizeof(path), "%s", picker->name);
    } else {
        snprintf(path, sizeof(path), "%s%s%s", picker->directory, win_picker_root(picker->directory) ? "" : "\\", picker->name);
    }
    for (char *at = path; *at; ++at)
        if (*at == '/') *at = '\\';
    size_t length = strlen(path);
    while (length > 1u && path[length - 1u] == '\\') path[--length] = 0;
    if (length == 2u && path[1] == ':') memcpy(path + 2, "\\", 2u);
    if (win_picker_open_directory(p, picker, path)) {
        picker->name[0] = 0;
        return 0;
    }
    slash = strrchr(path, '\\');
    for (int retry = 0; slash; retry = 1) {
        memcpy(folder, path, sizeof(folder));
        slash = strrchr(folder, '\\');
        *slash = 0;
        const char *base = path + (slash - folder) + 1;
        if (!folder[0] || (folder[1] == ':' && !folder[2])) strcat(folder, "\\");
        found.count = 0;
        int known = *base && win_picker_list(p, folder, base, &found);
        int extend = !retry && !strchr(base, '.') && picker->extension[0];
        int exists = known && found.count != 0;
        if (picker->save ? known && !extend : exists) {
            free(found.records);
            win_picker_finish(p, picker, path);
            return 1;
        }
        if (!extend || strlen(path) + strlen(picker->extension) + 2u > sizeof(path)) break;
        strcat(path, ".");
        strcat(path, picker->extension);
    }
    free(found.records);
    picker->note = picker->save ? "That folder does not exist." : "File not found.";
    return 0;
}

static void win_picker_set_filter(xxemul_windows *p, win_file_picker *picker, unsigned index)
{
    if (!picker->filters) return;
    picker->filter = index % picker->filters;
    picker->name[0] = 0;
    (void)win_picker_open_directory(p, picker, picker->directory);
}

/* Returns 1 when the event is used up, 0 to let the message box handle its buttons. */
static int win_file_picker_input(xxemul_windows *p, win_message_box *box, const xxemul_input_event *event)
{
    win_file_picker *picker = box->picker;
    const win_gui_object *root = win_message_box_root(p, box);
    const size_t count = picker->list.count, selected = picker->selected;
    if (!root) return 0;
    if (event->type == XXEMUL_INPUT_TEXT) {
        size_t length = strlen(picker->name);
        uint32_t scalar = event->codepoint;
        if (scalar >= 32u && scalar != 127u && scalar <= 0x10ffffu && (scalar < 0xd800u || scalar > 0xdfffu)) {
            uint8_t bytes[4];
            size_t byte_count = win_encode_utf8(scalar, bytes);
            if (byte_count < sizeof(picker->name) - length) {
                memcpy(picker->name + length, bytes, byte_count);
                picker->name[length + byte_count] = 0;
                picker->note = NULL;
            }
        }
        return 1;
    }
    if (event->type == XXEMUL_INPUT_POINTER_WHEEL) {
        const size_t last = count > WIN_PICKER_ROWS ? count - WIN_PICKER_ROWS : 0u;
        if (event->y > 0) picker->top = picker->top > 3u ? picker->top - 3u : 0u;
        if (event->y < 0) picker->top = picker->top + 3u < last ? picker->top + 3u : last;
        return 1;
    }
    if (event->type == XXEMUL_INPUT_POINTER_BUTTON && event->button == 1u && event->pressed) {
        const int64_t x = ((int64_t)box->pointer_x - root->x) / WIN_MESSAGE_CELL_W, y = (int64_t)box->pointer_y - root->y;
        const int64_t row = y < 0 ? -1 : y / WIN_MESSAGE_CELL_H;
        if (x < 1 || x >= WIN_PICKER_COLS - 1) return 0;
        if (row >= 3 && row < 3 + WIN_PICKER_ROWS) {
            const size_t index = picker->top + (size_t)(row - 3);
            if (index < count && index == selected) (void)win_message_box_choose(p, box, 0); /* second click opens */
            else win_picker_select(picker, index);
            return 1;
        }
        if (row == 18) {
            win_picker_set_filter(p, picker, picker->filter + 1u);
            return 1;
        }
        return 0;
    }
    if (event->type != XXEMUL_INPUT_KEY || !event->pressed) return 0;
    switch (event->key) {
    case 0x2c: return 1; /* Space arrives as text */
    case 0x28: case 0x58:
        (void)win_message_box_choose(p, box, box->focus);
        return 1;
    case 0x2a: { /* Backspace */
        size_t length = strlen(picker->name);
        if (length) {
            do { --length; } while (length && ((uint8_t)picker->name[length] & 0xc0u) == 0x80u);
            picker->name[length] = 0;
        }
        return 1;
    }
    case 0x4a: win_picker_select(picker, 0); return 1;
    case 0x4d: win_picker_select(picker, count - 1u); return 1;
    case 0x4b: win_picker_select(picker, selected < count && selected > WIN_PICKER_ROWS ? selected - WIN_PICKER_ROWS : 0u); return 1;
    case 0x4e: win_picker_select(picker, selected < count && selected + WIN_PICKER_ROWS < count ? selected + WIN_PICKER_ROWS : count - 1u); return 1;
    case 0x51: win_picker_select(picker, selected < count ? selected + 1u : 0u); return 1;
    case 0x52: win_picker_select(picker, selected < count && selected ? selected - 1u : 0u); return 1;
    case 0x4f: win_picker_set_filter(p, picker, picker->filter + 1u); return 1;
    case 0x50: win_picker_set_filter(p, picker, picker->filter + picker->filters - 1u); return 1;
    default: return 0;
    }
}

static void win_picker_line(uint8_t *cells, int x, int y, int width, const char *label, const char *text, uint8_t color)
{
    int column = 0;
    win_message_fill(cells, x, y, width, 1, color);
    for (int part = 0; part < 2; ++part) {
        const char *at = part ? text : label;
        while (*at && column < width) {
            uint32_t scalar;
            size_t length;
            if (!win_utf8_scalar((const uint8_t *)at, 4u, &scalar, &length)) scalar = '?', length = 1u;
            win_message_put(cells, x + column++, y, scalar >= 32u && scalar < 127u ? (uint8_t)scalar : '?', color);
            at += length;
        }
    }
}

static void win_file_picker_paint(const win_file_picker *picker, uint8_t *cells, int x, int y)
{
    char text[1284];
    const int width = WIN_PICKER_COLS - 2;
    win_picker_line(cells, x + 1, y + 1, width, "Folder: ", picker->directory, 0x70u);
    for (int row = 0; row < WIN_PICKER_ROWS; ++row) {
        const size_t index = picker->top + (size_t)row;
        text[0] = 0;
        if (index < picker->list.count) snprintf(text, sizeof(text), win_picker_folder(picker, index) ? "[%s]" : "%s", win_picker_name(picker, index));
        win_picker_line(cells, x + 1, y + 3 + row, width, " ", text, index < picker->list.count && index == picker->selected ? 0x1fu : 0xf0u);
    }
    snprintf(text, sizeof(text), "%s_", picker->name);
    win_picker_line(cells, x + 1, y + 17, 11, "File name:", "", 0x70u);
    win_picker_line(cells, x + 12, y + 17, width - 11, "", text, 0xf0u);
    if (picker->filters) {
        snprintf(text, sizeof(text), "%s (%s)", picker->labels[picker->filter], picker->patterns[picker->filter]);
        win_picker_line(cells, x + 1, y + 18, width, "File type: ", text, 0x70u);
    }
    if (picker->note) win_picker_line(cells, x + 1, y + 19, width, "", picker->note, 0x74u);
}

static win_path_read win_picker_text(xxemul_windows *p, uint64_t record, unsigned offset, char *out, size_t capacity, int wide)
{
    uint64_t address = 0;
    out[0] = 0;
    if (!win_load(p, record + offset, win_word_size(p->emulator), &address)) return WIN_PATH_BAD_POINTER;
    if (!address) return WIN_PATH_OK;
    win_path_read read = win_guest_path_text(p, address, out, capacity, wide);
    if (read != WIN_PATH_OK) out[0] = 0;
    return read;
}

static void win_picker_filters(xxemul_windows *p, win_file_picker *picker, uint64_t address)
{
    const uint8_t unit = picker->wide ? 2u : 1u;
    while (address && picker->filters < WIN_PICKER_FILTERS) {
        for (int part = 0; part < 2; ++part) {
            char *out = part ? picker->patterns[picker->filters] : picker->labels[picker->filters];
            const size_t capacity = part ? sizeof(picker->patterns[0]) : sizeof(picker->labels[0]);
            uint64_t start = address, ch;
            do {
                if (address - start > 1024u * unit || !win_load(p, address, unit, &ch)) return;
                address += unit;
            } while (ch);
            if (win_guest_path_text(p, start, out, capacity, picker->wide) != WIN_PATH_OK) {
                out[0] = 0;
                return;
            }
            if (!part && !out[0]) return; /* the list ends with an empty string */
        }
        ++picker->filters;
    }
}

/* GetOpenFileName and GetSaveFileName. */
static xxemul_status win_file_picker_begin(xxemul_windows *p, uint64_t record, int wide, int save)
{
    const uint8_t width = win_word_size(p->emulator);
    const unsigned big = width == 8u;
    uint64_t owner = 0, filter = 0, index = 0, structure = 0;
    char title[256], directory[1024], name[1024];
    p->dialog_error = 0;
    if (!record || !win_load(p, record, 4u, &structure) || !win_load(p, record + width, width, &owner) ||
        !win_load(p, record + (big ? 24u : 12u), width, &filter) || !win_load(p, record + (big ? 44u : 24u), 4u, &index))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (structure < (big ? 136u : 76u)) {
        p->dialog_error = 1u; /* CDERR_STRUCTSIZE */
        return XXEMUL_STATUS_OK;
    }
    if (!p->device_enabled) return XXEMUL_STATUS_OK; /* without a display the dialog is cancelled */
    win_path_read read = win_picker_text(p, record, big ? 88u : 48u, title, sizeof(title), wide);
    if (read == WIN_PATH_OK) read = win_picker_text(p, record, big ? 80u : 44u, directory, sizeof(directory), wide);
    if (read == WIN_PATH_OK) read = win_picker_text(p, record, big ? 48u : 28u, name, sizeof(name), wide);
    if (read == WIN_PATH_BAD_POINTER) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (read != WIN_PATH_OK) {
        p->dialog_error = read == WIN_PATH_TOO_LONG ? 0x3003u : 0x3002u;
        return XXEMUL_STATUS_OK;
    }
    win_file_picker *picker = calloc(1u, sizeof(*picker));
    if (!picker) {
        p->dialog_error = 2u;
        return XXEMUL_STATUS_OK;
    }
    picker->record = record;
    picker->wide = (uint8_t)wide;
    picker->save = (uint8_t)save;
    (void)win_picker_text(p, record, big ? 104u : 60u, picker->extension, sizeof(picker->extension), wide);
    win_picker_filters(p, picker, filter);
    picker->filter = index && index <= picker->filters ? (unsigned)index - 1u : 0u;
    char *slash = strrchr(name, '\\');
    if (slash) {
        (void)win_copy(picker->name, sizeof(picker->name), slash + 1);
        slash[slash == name || slash[-1] == ':' ? 1 : 0] = 0;
    } else (void)win_copy(picker->name, sizeof(picker->name), name);
    for (char *at = directory; *at; ++at)
        if (*at == '/') *at = '\\';
    size_t length = strlen(directory);
    if (length > 1u && directory[length - 1u] == '\\' && !win_picker_root(directory)) directory[length - 1u] = 0;
    if (!(slash && win_picker_open_directory(p, picker, name)) && !(directory[0] && win_picker_open_directory(p, picker, directory)) &&
        !win_picker_open_directory(p, picker, p->guest_directory) && !win_picker_open_directory(p, picker, "C:\\")) {
        free(picker);
        p->dialog_error = 2u; /* CDERR_INITIALIZATION */
        return XXEMUL_STATUS_OK;
    }

    const uint64_t arg[4] = {win_hwnd_at(p, owner) ? owner : 0u, 0u, 0u, 1u};
    win_message_box *box = &p->message_boxes[p->thread_current];
    const int busy = box->handle != 0;
    xxemul_status status = win_message_box_begin(p, arg, wide);
    win_gui_object *root = busy ? NULL : win_message_box_root(p, box);
    if (!root) {
        free(picker->list.records);
        free(picker);
        p->dialog_error = 2u;
        return status;
    }
    box->picker = picker;
    root->width = WIN_PICKER_COLS * WIN_MESSAGE_CELL_W;
    root->height = WIN_PICKER_LINES * WIN_MESSAGE_CELL_H;
    root->x = (WIN_MESSAGE_WIDTH - root->width) / 2;
    root->y = WIN_MESSAGE_TEXT_TOP + WIN_MESSAGE_CELL_H;
    win_message_box_label(root->text, title[0] ? title : save ? "Save As" : "Open");
    for (unsigned i = 0; i < box->count; ++i) {
        win_gui_object *button = win_message_box_button(p, box, i);
        if (!button) continue;
        button->x += (root->width - 480) / 2;
        button->y = root->height - 3 * WIN_MESSAGE_CELL_H;
        if (!i) win_message_box_label(button->text, save ? "Save" : "Open");
    }
    win_gui_object *body = win_hwnd_at(p, box->body), *close = win_message_box_button(p, box, WIN_MESSAGE_CLOSE);
    if (body) {
        body->width = root->width - 32;
        body->height = WIN_PICKER_ROWS * WIN_MESSAGE_CELL_H;
    }
    if (close) close->x = root->width - 24;
    return status;
}
