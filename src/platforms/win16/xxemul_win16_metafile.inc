/* SPDX-License-Identifier: MIT */
/* Win16 WMF records are little-endian arrays of WORDs. Most scalar
 * parameters appear in the same order as in a far Pascal argument frame. */
enum { FIRST_METAFILE = 0x0900, WMF_HEADER_BYTES = 18, WMF_RECORD_BYTES = 6 };

struct win16_metafile {
    xx_io_device *output;
    uint8_t *bytes;
    size_t size, capacity;
    uint16_t slot, objects;
    uint32_t max_record;
    int closed;
};

static void free_metafile(xxemul_win16 *process, struct win16_metafile *file)
{
    if (!file) return;
    if (file->output) xx_io_close(file->output);
    process->metafiles[file->slot] = NULL;
    free(file->bytes);
    free(file);
}

static uint16_t create_metafile(xxemul_win16 *process, uint32_t path)
{
    unsigned slot = 0u;
    while (slot < WIN16_METAFILE_COUNT && process->metafiles[slot]) ++slot;
    if (slot == WIN16_METAFILE_COUNT) return 0u;
    uint16_t handle = allocate_dc(process, METAFILE_DC);
    if (!handle) return 0u;
    win16_dc *dc = get_dc_slot(process, handle);
    struct win16_metafile *file = calloc(1, sizeof(*file));
    if (file) {
        file->slot = (uint16_t)slot;
        file->size = WMF_HEADER_BYTES;
        if (path) file->output = win16_create_output(process, path);
        if (!path || file->output) {
            process->metafiles[slot] = dc->recording = file;
            return handle;
        }
        free(file);
    }
    release_dc_state(dc);
    return 0u;
}

static uint8_t *wmf_record(struct win16_metafile *file, uint16_t type, size_t payload)
{
    size_t size = WMF_RECORD_BYTES + payload;
    if (size > UINT32_MAX - file->size) return NULL;
    if (file->size + size > file->capacity) {
        size_t capacity = file->size + size;
        if (capacity < 256u) capacity = 256u;
        else if (capacity <= UINT32_MAX / 2u) capacity *= 2u;
        uint8_t *bytes = realloc(file->bytes, capacity);
        if (!bytes) return NULL;
        file->bytes = bytes;
        file->capacity = capacity;
    }
    uint8_t *record = file->bytes + file->size;
    uint32_t words = (uint32_t)(size / 2u);
    win16_put32(record, words);
    win16_put16(record + 4u, type);
    if (words > file->max_record) file->max_record = words;
    file->size += size;
    return record + WMF_RECORD_BYTES;
}

static uint16_t close_metafile(xxemul_win16 *process, uint16_t handle)
{
    win16_dc *dc = get_dc_slot(process, handle);
    if (!dc || !dc->recording) return 0u;
    struct win16_metafile *file = dc->recording;
    release_dc_state(dc);
    if (!wmf_record(file, 0u, 0u)) {
        free_metafile(process, file);
        return 0u;
    }
    win16_put16(file->bytes, file->output ? 2u : 1u);
    win16_put16(file->bytes + 2u, WMF_HEADER_BYTES / 2);
    win16_put16(file->bytes + 4u, 0x0300u);
    win16_put32(file->bytes + 6u, (uint32_t)(file->size / 2u));
    win16_put16(file->bytes + 10u, file->objects);
    win16_put32(file->bytes + 12u, file->max_record);
    win16_put16(file->bytes + 16u, 0u);
    if (file->output) {
        int ok = xx_io_write(file->output, file->bytes, file->size) == (ssize_t)file->size;
        if (xx_io_close(file->output)) ok = 0;
        file->output = NULL;
        if (!ok) {
            free_metafile(process, file);
            return 0u;
        }
    }
    file->closed = 1;
    return (uint16_t)(FIRST_METAFILE + file->slot);
}

static uint16_t metafile_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args)
{
    if (ordinal == CREATE_META_FILE) return create_metafile(process, win16_u32(args));
    if (ordinal == CLOSE_META_FILE) return close_metafile(process, win16_u16(args));
    unsigned index = win16_u16(args) - FIRST_METAFILE;
    if (index >= WIN16_METAFILE_COUNT) return 0u;
    struct win16_metafile *file = process->metafiles[index];
    if (!file || !file->closed) return 0u;
    if (ordinal == DELETE_META_FILE) {
        free_metafile(process, file);
        return 1u;
    }
    uint16_t global = win16_global_allocate(process, (uint32_t)file->size);
    if (global) memcpy(win16_slot_memory(process, global >> 3u), file->bytes, file->size);
    return global;
}

/* Snapshot logical objects at selection time. WMF object indices are local
 * to the recording and remain valid after the guest deletes the original. */
static xxemul_status record_selection(xxemul_win16 *process, win16_dc *dc, uint16_t object, uint32_t *value)
{
    struct win16_metafile *file = dc->recording;
    win16_dc selected = *dc;
    uint16_t previous = select_object(process, &selected, object);
    if (!previous || file->objects == UINT16_MAX) return XXEMUL_STATUS_OK;
    uint8_t *record = NULL;
    if (selected.brush == object) {
        uint32_t brush = brush_argb(process, &selected, object);
        unsigned hatch = brush_hatch(process, object);
        record = wmf_record(file, 0x02fcu, 8u); /* META_CREATEBRUSHINDIRECT */
        if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
        win16_put16(record, hatch ? 2u : brush ? 0u : 1u);
        win16_put32(record + 2u, color_argb(brush) & UINT32_C(0x00ffffff));
        win16_put16(record + 6u, hatch ? (uint16_t)(hatch - 1u) : 0u);
    } else if (selected.pen == object) {
        int32_t width;
        uint32_t pen = pen_argb(process, &selected, &width);
        record = wmf_record(file, 0x02fau, 10u); /* META_CREATEPENINDIRECT */
        if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
        win16_put16(record, pen ? 0u : 5u);
        win16_put16(record + 2u, (uint16_t)width);
        win16_put16(record + 4u, 0u);
        win16_put32(record + 6u, color_argb(pen) & UINT32_C(0x00ffffff));
    } else {
        const win16_font *font = get_font(process, object);
        record = wmf_record(file, 0x02fbu, WIN16_LOGFONT_SIZE); /* META_CREATEFONTINDIRECT */
        if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
        if (font) memcpy(record, font->logfont, WIN16_LOGFONT_SIZE);
        else {
            memset(record, 0, WIN16_LOGFONT_SIZE);
            write_system_font(record);
        }
    }
    record = wmf_record(file, 0x012du, 2u); /* META_SELECTOBJECT */
    if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
    win16_put16(record, file->objects++);
    *dc = selected;
    *value = previous;
    return XXEMUL_STATUS_OK;
}

static xxemul_status record_metafile(xxemul_win16 *process, win16_dc *dc, uint16_t ordinal, const uint8_t *args,
                                      unsigned parameter_bytes, uint32_t *value, int *handled)
{
    struct win16_metafile *file = dc->recording;
    *handled = 1;
    switch (ordinal) {
        case SELECT_OBJECT:
            return record_selection(process, dc, win16_u16(args), value);
        case DRAW_POLYGON: case DRAW_POLYLINE: {
            int16_t count = (int16_t)win16_u16(args);
            if (count < 2) return XXEMUL_STATUS_OK;
            size_t bytes = (size_t)count * 4u;
            const uint8_t *points = win16_guest_pointer(process, win16_u32(args + 2u), bytes, 0);
            if (!points) return XXEMUL_STATUS_ADDRESS_FAULT;
            uint8_t *record = wmf_record(file, (uint16_t)(0x0300u | ordinal), bytes + 2u);
            if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
            win16_put16(record, (uint16_t)count);
            memcpy(record + 2u, points, bytes);
            *value = 1u;
            return XXEMUL_STATUS_OK;
        }
        case TEXT_OUT: {
            uint16_t count = win16_u16(args);
            size_t padded = ((size_t)count + 1u) & ~(size_t)1u;
            const uint8_t *text = win16_guest_pointer(process, win16_u32(args + 2u), count, 0);
            if (!text && count) return XXEMUL_STATUS_ADDRESS_FAULT;
            uint8_t *record = wmf_record(file, 0x0521u, padded + 6u);
            if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
            win16_put16(record, count);
            if (count) memcpy(record + 2u, text, count);
            if (padded != count) record[2u + count] = 0;
            memcpy(record + 2u + padded, args + 6u, 4u);
            *value = 1u;
            return XXEMUL_STATUS_OK;
        }
        case DRAW_RECTANGLE: case DRAW_ARC: case DRAW_ELLIPSE: case DRAW_PIE: case DRAW_ROUND_RECT:
        case SET_PIXEL: case LINE_TO: case PAT_BLT:
            *value = ordinal == SET_PIXEL ? win16_u32(args) : 1u;
            if (ordinal == LINE_TO) {
                dc->current_x = (int16_t)win16_u16(args + 2u);
                dc->current_y = (int16_t)win16_u16(args);
            }
            break;
        case INTERSECT_CLIP_RECT: case EXCLUDE_CLIP_RECT:
        case SET_BK_MODE: case SET_BK_COLOR: case SET_TEXT_COLOR: case SET_ROP2: case SET_MAP_MODE:
        case SET_WINDOW_ORG: case SET_WINDOW_EXT: case SET_VIEWPORT_ORG: case SET_VIEWPORT_EXT:
        case SAVE_DC: case RESTORE_DC: case MOVE_TO:
            *handled = 0; /* Update the recording DC's state as well. */
            break;
        default:
            *handled = 0;
            return XXEMUL_STATUS_OK;
    }
    uint16_t type = (uint16_t)((parameter_bytes / 2u) << 8u | ordinal);
    uint8_t *record = wmf_record(file, type, parameter_bytes);
    if (!record) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (parameter_bytes) memcpy(record, args, parameter_bytes);
    return XXEMUL_STATUS_OK;
}
