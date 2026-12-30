/* Enhanced metafiles use little-endian, DWORD-aligned records on both
   architectures. Keep their buffer in the guest heap alongside GDI bitmaps. */
static void win_emf_release(xxemul_windows *p, win_gui_object *o)
{
    win_allocation *storage = win_find_allocation(p, o->resource);
    if (storage) win_allocation_release(p, storage);
    if (o->extra) win_close_handle(p, o->extra);
    memset(o, 0, sizeof(*o));
}

static uint8_t *win_emf_append(xxemul_windows *p, win_gui_object *o, uint32_t type, uint32_t size)
{
    if (size > WIN_MAX_IO || o->resource_size > WIN_MAX_IO - size) { p->last_error = 8u; return NULL; }
    uint32_t required = o->resource_size + size;
    if (required > (uint32_t)o->maximum) {
        uint32_t capacity = required < 1024u ? 1024u : required <= WIN_MAX_IO / 2u ? required * 2u : WIN_MAX_IO;
        uint64_t address = win_heap_alloc(p, capacity);
        if (!address) { p->last_error = 8u; return NULL; }
        win_find_allocation(p, address)->heap_owner = UINT64_MAX;
        if (o->resource) {
            memcpy(win_host_bytes(p, address, capacity), win_host_bytes(p, o->resource, o->resource_size), o->resource_size);
            win_allocation_release(p, win_find_allocation(p, o->resource));
        }
        o->resource = address;
        o->maximum = (int32_t)capacity;
    }
    uint8_t *record = win_host_bytes(p, o->resource + o->resource_size, size);
    if (!record) return NULL;
    memset(record, 0, size);
    win_put32(record, type);
    win_put32(record + 4, size);
    o->resource_size += size;
    ++o->position;
    return record;
}

static uint64_t win_emf_create(xxemul_windows *p, const uint64_t *a, int wide)
{
    uint16_t description[1024];
    uint32_t units = 0u;
    if (a[0]) {
        win_gui_object *reference = win_gui_at(p, a[0]);
        if (!reference || reference->kind != WIN_GUI_DC) { p->last_error = 6u; return 0u; }
    }
    if (a[3]) {
        unsigned width = wide ? 2u : 1u;
        for (;;) {
            uint64_t value;
            if (units >= 1024u) { p->last_error = 87u; return 0u; }
            if (!win_load(p, a[3] + units * width, (uint8_t)width, &value)) { p->last_error = 998u; return 0u; }
            description[units++] = wide ? (uint16_t)value : win_reg_ansi((uint8_t)value);
            if (!value && units > 1u && !description[units - 2u]) break;
        }
    }
    uint64_t handle = win_gui_new(p, WIN_GUI_EMF_DC, 0u);
    win_gui_object *o = win_gui_at(p, handle);
    if (!o) { p->last_error = 8u; return 0u; }
    o->maximum = 0;
    o->paint_rect = (win_region_rect){0, 0, -1, -1};
    uint8_t *header = win_emf_append(p, o, 1u, (108u + 2u * units + 3u) & ~3u);
    if (!header) goto failed;
    if (a[2]) {
        if (!win_read(p, a[2], header + 24, 16u)) { p->last_error = 998u; goto failed; }
        o->style = 1u;
    }
    win_put32(header + 40, 0x464d4520u);
    win_put32(header + 44, 0x10000u);
    win_put16(header + 56, 1u);
    win_put32(header + 60, units);
    if (units) {
        win_put32(header + 64, 108u);
        for (unsigned i = 0; i < units; ++i) win_put16(header + 108 + i * 2u, description[i]);
    }
    win_put32(header + 72, WIN_DESKTOP_WIDTH);
    win_put32(header + 76, WIN_DESKTOP_HEIGHT);
    win_put32(header + 80, (WIN_DESKTOP_WIDTH * 254u + 480u) / 960u);
    win_put32(header + 84, (WIN_DESKTOP_HEIGHT * 254u + 480u) / 960u);
    win_put32(header + 100, WIN_DESKTOP_WIDTH * 25400u / 96u);
    win_put32(header + 104, WIN_DESKTOP_HEIGHT * 25400u / 96u);
    if (a[1]) {
        char path[WIN_HOST_PATH_CAPACITY];
        if (win_guest_path_text(p, a[1], path, sizeof(path), wide) != WIN_PATH_OK) { p->last_error = 87u; goto failed; }
        uint64_t file = win_file_open(p, path, 0x40000000u, 2u);
        if (file == WIN_INVALID_HANDLE) goto failed;
        o->extra = file;
    }
    return handle;
failed:
    win_emf_release(p, o);
    return 0u;
}

static void win_emf_include(win_gui_object *o, int32_t x, int32_t y)
{
    win_region_rect *b = &o->paint_rect;
    if (b->right < b->left) *b = (win_region_rect){x, y, x, y};
    if (x < b->left) b->left = x;
    if (x > b->right) b->right = x;
    if (y < b->top) b->top = y;
    if (y > b->bottom) b->bottom = y;
}

static uint64_t win_emf_close(xxemul_windows *p, win_gui_object *o)
{
    uint8_t *end = win_emf_append(p, o, 14u, 20u);
    if (!end) return 0u;
    win_put32(end + 12, 16u);
    win_put32(end + 16, 20u);
    uint8_t *header = win_host_bytes(p, o->resource, o->resource_size);
    win_region_put_rect(header + 8, &o->paint_rect);
    if (!o->style) {
        for (unsigned i = 0u; i < 4u; ++i) {
            int32_t coord = (int32_t)win_le32(header + 8 + 4 * i);
            win_put32(header + 24 + 4 * i, (uint32_t)((int64_t)coord * 2540 / 96));
        }
    }
    win_put32(header + 48, o->resource_size);
    win_put32(header + 52, (uint32_t)o->position);
    if (o->extra && !win_file_write(p, o->extra, o->resource, o->resource_size, 0u)) {
        win_emf_release(p, o);
        return 0u;
    }
    uint64_t handle = win_gui_new(p, WIN_GUI_EMF, 0u);
    win_gui_object *file = win_gui_at(p, handle);
    if (file) {
        file->resource = o->resource;
        file->resource_size = o->resource_size;
        o->resource = 0u;
    } else p->last_error = 8u;
    win_emf_release(p, o);
    return handle;
}

static int win_emf_call(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result)
{
    if (win_equal(name, "CreateEnhMetaFileA") || win_equal(name, "CreateEnhMetaFileW")) {
        *result = win_emf_create(p, a, win_suffix(name, "W"));
        return 1;
    }
    win_gui_object *o = win_gui_at(p, a[0]);
    if (win_equal(name, "CloseEnhMetaFile")) {
        if (o && o->kind == WIN_GUI_EMF_DC) *result = win_emf_close(p, o);
        else p->last_error = 6u;
        return 1;
    }
    int header = win_equal(name, "GetEnhMetaFileHeader");
    if (header || win_equal(name, "GetEnhMetaFileBits") || win_equal(name, "DeleteEnhMetaFile")) {
        if (!o || o->kind != WIN_GUI_EMF) { p->last_error = 6u; return 1; }
        if (win_equal(name, "DeleteEnhMetaFile")) {
            win_emf_release(p, o);
            *result = 1u;
            return 1;
        }
        uint32_t size = header ? 108u : o->resource_size;
        if (a[2]) {
            if ((uint32_t)a[1] < size) size = (uint32_t)a[1];
            if (!win_write(p, a[2], win_host_bytes(p, o->resource, size), size)) { p->last_error = 998u; return 1; }
        }
        *result = size;
        return 1;
    }
    if (!o || o->kind != WIN_GUI_EMF_DC) return 0;
    if (win_equal(name, "DeleteDC")) { win_emf_release(p, o); *result = 1u; return 1; }
    int move = win_equal(name, "MoveToEx"), line = win_equal(name, "LineTo");
    int set_pixel = win_equal(name, "SetPixel") || win_equal(name, "SetPixelV");
    uint32_t type = move ? 27u : line ? 54u : set_pixel ? 15u : win_equal(name, "Rectangle") ? 43u :
                    win_equal(name, "RoundRect") ? 44u : win_equal(name, "Ellipse") ? 42u : win_equal(name, "Arc") ? 45u : 0u;
    if (!type) return 0;
    if (move && a[3] && (!win_store(p, a[3], 4u, (uint32_t)o->x) || !win_store(p, a[3] + 4, 4u, (uint32_t)o->y))) {
        p->last_error = 998u;
        return 1;
    }
    unsigned count = move || line ? 2u : set_pixel ? 3u : type == 44u ? 6u : type == 45u ? 8u : 4u;
    uint8_t *record = win_emf_append(p, o, type, 8u + 4u * count);
    if (!record) return 1;
    for (unsigned i = 0u; i < count; ++i) win_put32(record + 8 + 4 * i, (uint32_t)a[i + 1u]);
    if (line) win_emf_include(o, o->x, o->y);
    if (!move) win_emf_include(o, (int32_t)a[1], (int32_t)a[2]);
    if (move || line) { o->x = (int32_t)a[1]; o->y = (int32_t)a[2]; }
    if (count >= 4u) win_emf_include(o, (int32_t)a[3], (int32_t)a[4]);
    *result = win_equal(name, "SetPixel") ? (uint32_t)a[3] : 1u;
    return 1;
}
