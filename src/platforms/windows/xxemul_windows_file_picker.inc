/* SPDX-License-Identifier: MIT */
/* Built-in Open/Save dialog of comdlg32. It is a message box (same modal wait,
 * buttons and text screen) with a file list, a name field and a file type. */

enum { WIN_PICKER_ROWS = 13, WIN_PICKER_FILTERS = 12, WIN_PICKER_COLS = 76, WIN_PICKER_LINES = 23 };

typedef struct win_file_picker {
    uint64_t record; /* OPENFILENAME */
    char directory[1024], name[512], extension[16];
    char labels[WIN_PICKER_FILTERS][64], patterns[WIN_PICKER_FILTERS][128];
    const char *note;
    win_find_state list; /* 320-byte WIN32_FIND_DATAA records */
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
    return (const char *)picker->list.records + index * 320u + 44u;
}

static int win_picker_folder(const win_file_picker *picker, size_t index)
{
    return (win_le32(picker->list.records + index * 320u) & 0x10u) != 0;
}

/* "C:\" and "\" are the only roots; every other directory has no trailing separator. */
static int win_picker_root(const char *path)
{
    size_t length = strlen(path);
    return length <= 1u || (length == 3u && path[1] == ':');
}

static int win_picker_collect(xxemul_windows *p, const char *directory, const char *pattern, win_find_state *state)
{
    char guest[1024], host[2048];
    const char *relative = NULL;
    if (!win_copy(guest, sizeof(guest), directory)) return 0;
    for (char *at = guest; *at; ++at)
        if (*at == '\\') *at = '/';
    struct xxemul_fat *image = win_drive_image(p, guest, &relative);
    if (image) return win_find_collect_fat(p, image, relative, pattern, state);
    return win_guest_path(p, guest, host, sizeof(host)) && win_find_collect(p, host, pattern, state);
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
    char pattern[128];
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
    uint8_t parent[320] = {0};
    int ok = win_picker_list(p, directory, "*", &all);
    if (ok && !win_picker_root(directory)) {
        win_put32(parent, 0x10u);
        memcpy(parent + 44u, "..", 3u);
        ok = win_find_add(p, &list, parent);
    }
    for (int files = 0; ok && files < 2; ++files) {
        for (size_t i = 0; ok && i < all.count; ++i) {
            const uint8_t *record = all.records + i * 320u;
            int folder = (win_le32(record) & 0x10u) != 0;
            if (folder == files || (files && picker->filters && !win_picker_matches(picker->patterns[picker->filter], (const char *)record + 44u))) continue;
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

static int win_picker_store_text(xxemul_windows *p, uint64_t address, const char *text, int wide)
{
    for (size_t i = 0;; ++i) {
        uint16_t ch = (uint8_t)text[i];
        if (wide && ch >= 0x80u && ch < 0xa0u) ch = win_cp1252_upper[ch - 0x80u];
        if (!win_store(p, address + i * (wide ? 2u : 1u), wide ? 2u : 1u, ch)) return 0;
        if (!text[i]) return 1;
    }
}

/* Store the chosen path; a buffer that is too small fails the call as FNERR_BUFFERTOOSMALL. */
static void win_picker_finish(xxemul_windows *p, win_file_picker *picker, const char *path)
{
    const uint8_t width = win_word_size(p->emulator);
    const unsigned big = width == 8u;
    const uint64_t record = picker->record;
    uint64_t file = 0, capacity = 0, title = 0, title_capacity = 0;
    const char *slash = strrchr(path, '\\'), *base = slash ? slash + 1 : path, *dot = strrchr(base, '.');
    if (!win_load(p, record + (big ? 48u : 28u), width, &file) || !win_load(p, record + (big ? 56u : 32u), 4u, &capacity) ||
        !win_load(p, record + (big ? 64u : 36u), width, &title) || !win_load(p, record + (big ? 72u : 40u), 4u, &title_capacity)) {
        p->dialog_error = 0xffffu;
        return;
    }
    if (file && strlen(path) >= capacity) {
        p->dialog_error = 0x3003u;
        if (capacity * (picker->wide ? 2u : 1u) >= 2u) (void)win_store(p, file, 2u, strlen(path) + 1u);
        return;
    }
    if ((file && !win_picker_store_text(p, file, path, picker->wide)) ||
        (title && strlen(base) < title_capacity && !win_picker_store_text(p, title, base, picker->wide)) ||
        !win_store(p, record + (big ? 100u : 56u), 2u, (uint64_t)(base - path)) ||
        !win_store(p, record + (big ? 102u : 58u), 2u, dot ? (uint64_t)(dot + 1 - path) : 0u) ||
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
    char path[1600], folder[1600], *slash;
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
        if (event->codepoint >= 32u && event->codepoint < 127u && length + 1u < sizeof(picker->name)) {
            picker->name[length] = (char)event->codepoint;
            picker->name[length + 1u] = 0;
            picker->note = NULL;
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
        if (length) picker->name[length - 1u] = 0;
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
    for (int part = 0; part < 2; ++part)
        for (const char *at = part ? text : label; *at && column < width; ++at)
            win_message_put(cells, x + column++, y, *at >= 32 && *at < 127 ? (uint8_t)*at : '?', color);
}

static void win_file_picker_paint(const win_file_picker *picker, uint8_t *cells, int x, int y)
{
    char text[600];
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

static int win_picker_text(xxemul_windows *p, uint64_t record, unsigned offset, char *out, size_t capacity, int wide)
{
    uint64_t address = 0;
    out[0] = 0;
    return win_load(p, record + offset, win_word_size(p->emulator), &address) && (!address || win_guest_text(p, address, out, capacity, wide));
}

static void win_picker_filters(xxemul_windows *p, win_file_picker *picker, uint64_t address)
{
    const uint8_t unit = picker->wide ? 2u : 1u;
    while (address && picker->filters < WIN_PICKER_FILTERS) {
        for (int part = 0; part < 2; ++part) {
            char *out = part ? picker->patterns[picker->filters] : picker->labels[picker->filters];
            const size_t capacity = part ? sizeof(picker->patterns[0]) : sizeof(picker->labels[0]);
            for (size_t i = 0;; ++i, address += unit) {
                uint64_t ch;
                if (i > 1024u || !win_load(p, address, unit, &ch)) return;
                if (i < capacity) out[i] = i + 1u == capacity || ch > 255u ? (ch ? (i + 1u == capacity ? 0 : '?') : 0) : (char)ch;
                if (!ch) break;
            }
            address += unit;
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
    char title[256], directory[1024], name[512];
    p->dialog_error = 0;
    if (!record || !win_load(p, record, 4u, &structure) || !win_load(p, record + width, width, &owner) ||
        !win_load(p, record + (big ? 24u : 12u), width, &filter) || !win_load(p, record + (big ? 44u : 24u), 4u, &index))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (structure < (big ? 136u : 76u)) {
        p->dialog_error = 1u; /* CDERR_STRUCTSIZE */
        return XXEMUL_STATUS_OK;
    }
    if (!p->device_enabled) return XXEMUL_STATUS_OK; /* without a display the dialog is cancelled */
    if (!win_picker_text(p, record, big ? 88u : 48u, title, sizeof(title), wide) ||
        !win_picker_text(p, record, big ? 80u : 44u, directory, sizeof(directory), wide) ||
        !win_picker_text(p, record, big ? 48u : 28u, name, sizeof(name), wide)) return XXEMUL_STATUS_ADDRESS_FAULT;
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
        !win_picker_open_directory(p, picker, p->working_directory) && !win_picker_open_directory(p, picker, "C:\\")) {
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
