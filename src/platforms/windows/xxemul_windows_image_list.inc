/* SPDX-License-Identifier: MIT */

enum {
    WIN_IL_HEADER, WIN_IL_BITMAP_HEADER, WIN_IL_PALETTE, WIN_IL_PIXELS,
    WIN_IL_HAS_MASK = 1u, WIN_IL_SCRATCH = 64u, WIN_IL_STACK_RESERVE = 1152u
};

_Static_assert(WIN_IMAGE_LIST_READ_RETURN_OFFSET == WIN_LOCALE_ENUM_RETURN_OFFSET + WIN_THUNK_STRIDE,
               "The image-list callback must have a private runtime slot");

static void win_image_list_discard_bitmap(xxemul_windows *process, uint64_t handle)
{
    if (!handle) return;
    uint64_t result = 0u;
    xxemul_status status = XXEMUL_STATUS_OK;
    (void)win_gdi_call(process, "DeleteObject", &handle, &result, &status);
}

static uint64_t win_image_list_new(xxemul_windows *process, uint32_t width, uint32_t height, uint32_t flags)
{
    if (!width || !height || width > 8192u || height > 8192u) return 0u;
    uint64_t handle = win_gui_new(process, WIN_GUI_IMAGE_LIST, 0u);
    win_gui_object *list = win_gui_at(process, handle);
    if (list) {
        list->width = (int32_t)width;
        list->height = (int32_t)height;
        list->style = flags;
        list->id = UINT32_MAX; /* CLR_NONE */
    }
    return handle;
}

static uint64_t win_image_list_load_bitmap(xxemul_windows *process, const uint64_t *args, int wide)
{
    /* LR_DEFAULTSIZE and LR_CREATEDIBSECTION leave a module bitmap's pixel data intact. */
    if (args[5] != 0u || (args[6] & ~UINT64_C(0x2040))) return 0u;
    uint64_t color_handle = win_gdi_load_bitmap(process, args[0], args[1], wide);
    win_gui_object *color = win_gui_at(process, color_handle);
    if (!color) return 0u;
    uint32_t width = args[2] ? (uint32_t)args[2] : (uint32_t)color->width;
    uint64_t mask_handle = 0u;
    if (width > (uint32_t)color->width) goto failed;
    if ((uint32_t)args[4] != UINT32_MAX) {
        uint32_t key = (uint32_t)args[4] == 0xff000000u ? win_gdi_pixel(process, color, 0, 0) : win_gdi_rgb((uint32_t)args[4]);
        mask_handle = win_gdi_bitmap(process, color->width, color->height, 1u);
        win_gui_object *mask = win_gui_at(process, mask_handle);
        if (!mask) goto failed;
        for (int32_t y = 0; y < color->height; ++y) {
            for (int32_t x = 0; x < color->width; ++x) {
                if (win_gdi_pixel(process, color, x, y) != key) continue;
                win_gdi_pixel_store(process, color, x, y, 0u);
                win_gdi_pixel_store(process, mask, x, y, 1u);
            }
        }
    }
    uint64_t handle = win_image_list_new(process, width, (uint32_t)color->height, 0x20u | (mask_handle ? WIN_IL_HAS_MASK : 0u));
    win_gui_object *list = win_gui_at(process, handle);
    if (!list) goto failed;
    list->resource = color_handle;
    list->icon[0] = mask_handle;
    list->position = color->width / (int32_t)width;
    list->increment = (int32_t)args[3];
    return handle;

failed:
    win_image_list_discard_bitmap(process, mask_handle);
    win_image_list_discard_bitmap(process, color_handle);
    return 0u;
}

static void win_image_list_copy_strip(xxemul_windows *process, win_gui_object *source, win_gui_object *destination,
                                      int32_t source_x, int32_t dest_x, int32_t dest_y, int32_t width, int32_t height)
{
    for (int32_t y = 0; y < height; ++y) {
        for (int32_t x = 0; x < width; ++x) {
            uint32_t color = win_gdi_pixel(process, source, source_x + x, y);
            win_gdi_pixel_store(process, destination, dest_x + x, dest_y + y, color);
        }
    }
}

static void win_image_list_copy_cell(xxemul_windows *process, win_gui_object *color, win_gui_object *mask,
                                    win_gui_object *source_color, win_gui_object *source_mask,
                                    int32_t source_x, int32_t x, int32_t y, int32_t width, int32_t height)
{
    win_image_list_copy_strip(process, source_color, color, source_x, x, y, width, height);
    if (source_mask && mask) {
        win_image_list_copy_strip(process, source_mask, mask, source_x, x, y, width, height);
    } else if (mask) {
        for (int32_t row = 0; row < height; ++row)
            for (int32_t column = 0; column < width; ++column)
                win_gdi_pixel_store(process, mask, x + column, y + row, 0u);
    }
}

static uint32_t win_image_list_add(xxemul_windows *process, win_gui_object *list, const uint64_t *args)
{
    win_gui_object *source_color = win_gui_at(process, args[1]);
    win_gui_object *source_mask = (list->style & WIN_IL_HAS_MASK) ? win_gui_at(process, args[2]) : NULL;
    if (!source_color || source_color->kind != WIN_GUI_BITMAP || source_color->height != list->height ||
        source_color->width < list->width || source_color->width % list->width) return UINT32_MAX;
    if ((list->style & WIN_IL_HAS_MASK) && args[2] && (!source_mask || source_mask->kind != WIN_GUI_BITMAP ||
        source_mask->width < source_color->width || source_mask->height < source_color->height)) return UINT32_MAX;

    uint64_t color_handle = list->resource, mask_handle = list->icon[0];
    win_gui_object *color = win_gui_at(process, color_handle), *mask = win_gui_at(process, mask_handle);
    if (source_color == color || source_color == mask || (source_mask && (source_mask == color || source_mask == mask)) ||
        (mask && (!color || mask->width != color->width || mask->height != color->height))) return UINT32_MAX;
    int32_t start = list->position, added = source_color->width / list->width;
    int32_t columns = color ? color->width / list->width : 8192 / list->width;
    if (!color && columns > 4) columns = 4;
    if (columns <= 0 || start < 0 || start > INT32_MAX - added) return UINT32_MAX;
    int32_t rows = (start + added - 1) / columns + 1;
    if (rows > 8192 / list->height) return UINT32_MAX;
    int32_t width = color ? color->width : columns * list->width;
    int32_t height = rows * list->height;
    if (!color || height > color->height) {
        uint64_t expanded_color = win_gdi_bitmap(process, width, height, 32u), expanded_mask = 0u;
        if (!expanded_color) return UINT32_MAX;
        if (list->style & WIN_IL_HAS_MASK) {
            expanded_mask = win_gdi_bitmap(process, width, height, 1u);
            if (!expanded_mask) {
                win_image_list_discard_bitmap(process, expanded_color);
                return UINT32_MAX;
            }
        }
        win_gui_object *new_color = win_gui_at(process, expanded_color), *new_mask = win_gui_at(process, expanded_mask);
        if (color) win_image_list_copy_strip(process, color, new_color, 0, 0, 0, color->width, color->height);
        if (mask && new_mask) win_image_list_copy_strip(process, mask, new_mask, 0, 0, 0, mask->width, mask->height);
        win_image_list_discard_bitmap(process, color_handle);
        win_image_list_discard_bitmap(process, mask_handle);
        color = new_color;
        mask = new_mask;
        list->resource = expanded_color;
        list->icon[0] = expanded_mask;
    }
    for (int32_t i = 0; i < added; ++i) {
        int32_t column = (start + i) % columns, row = (start + i) / columns;
        win_image_list_copy_cell(process, color, mask, source_color, source_mask, i * list->width,
                                column * list->width, row * list->height, list->width, list->height);
    }
    list->position += added;
    return (uint32_t)start;
}

static uint32_t win_image_list_add_masked(xxemul_windows *p, win_gui_object *list, const uint64_t *args)
{
    uint64_t add[] = {args[0], args[1], 0u};
    uint32_t first = win_image_list_add(p, list, add);
    if (first == UINT32_MAX || !(list->style & WIN_IL_HAS_MASK)) return first;
    win_gui_object *color = win_gui_at(p, list->resource), *mask = win_gui_at(p, list->icon[0]);
    int32_t columns = color->width / list->width;
    uint32_t key = (uint32_t)args[2] == 0xff000000u ? win_gdi_pixel(p, win_gui_at(p, args[1]), 0, 0)
                                                   : win_gdi_rgb((uint32_t)args[2]);
    for (int32_t i = (int32_t)first; i < list->position; ++i) {
        int32_t left = (i % columns) * list->width, top = (i / columns) * list->height;
        for (int32_t y = top; y < top + list->height; ++y) {
            for (int32_t x = left; x < left + list->width; ++x) {
                if (((win_gdi_pixel(p, color, x, y) ^ key) & 0x00ffffffu) != 0u) continue;
                win_gdi_pixel_store(p, color, x, y, 0u);
                win_gdi_pixel_store(p, mask, x, y, 1u);
            }
        }
    }
    return first;
}

static void win_image_list_clear(xxemul_windows *p, win_gui_object *list)
{
    win_image_list_discard_bitmap(p, list->resource);
    win_image_list_discard_bitmap(p, list->icon[0]);
    list->resource = list->icon[0] = 0u;
    list->position = 0;
}

static int win_image_list_remove(xxemul_windows *p, win_gui_object *list, int32_t index)
{
    if (index < -1 || index >= list->position) return 0;
    if (index == -1 || list->position == 1) {
        win_image_list_clear(p, list);
        return 1;
    }
    win_gui_object *color = win_gui_at(p, list->resource), *mask = win_gui_at(p, list->icon[0]);
    if (!color || list->width <= 0 || color->width < list->width) return 0;
    int32_t columns = color->width / list->width;
    /* The next cell may begin on a different row in the backing bitmaps. */
    for (int32_t i = index; i < list->position - 1; ++i) {
        int32_t dx = (i % columns) * list->width, dy = (i / columns) * list->height;
        int32_t sx = ((i + 1) % columns) * list->width, sy = ((i + 1) / columns) * list->height;
        for (int32_t y = 0; y < list->height; ++y) {
            for (int32_t x = 0; x < list->width; ++x) {
                win_gdi_pixel_store(p, color, dx + x, dy + y, win_gdi_pixel(p, color, sx + x, sy + y));
                if (mask) win_gdi_pixel_store(p, mask, dx + x, dy + y, win_gdi_pixel(p, mask, sx + x, sy + y));
            }
        }
    }
    --list->position;
    return 1;
}

static int win_image_list_info(xxemul_windows *p, win_gui_object *list, int32_t index, uint64_t output, xxemul_status *status)
{
    win_gui_object *color = win_gui_at(p, list->resource);
    if (!color || !output || index < 0 || index >= list->position || list->width <= 0 || color->width < list->width)
        return 0;
    int32_t columns = color->width / list->width;
    int32_t left = (index % columns) * list->width, top = (index / columns) * list->height;
    uint8_t bytes[40] = {0};
    unsigned width = win_word_size(p->emulator);
    unsigned rect = width * 2u + 8u;
    if (width == 8u) {
        win_put64(bytes, list->resource);
        win_put64(bytes + 8u, list->icon[0]);
    } else {
        win_put32(bytes, (uint32_t)list->resource);
        win_put32(bytes + 4u, (uint32_t)list->icon[0]);
    }
    win_put32(bytes + rect, (uint32_t)left);
    win_put32(bytes + rect + 4u, (uint32_t)top);
    win_put32(bytes + rect + 8u, (uint32_t)(left + list->width));
    win_put32(bytes + rect + 12u, (uint32_t)(top + list->height));
    if (win_write(p, output, bytes, rect + 16u)) return 1;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 0;
}

static int win_image_list_replace(xxemul_windows *process, win_gui_object *list, const uint64_t *args)
{
    int32_t index = (int32_t)args[1];
    win_gui_object *color = win_gui_at(process, list->resource), *mask = win_gui_at(process, list->icon[0]);
    win_gui_object *source = win_gui_at(process, args[2]);
    win_gui_object *source_mask = mask ? win_gui_at(process, args[3]) : NULL;
    if (!color || !source || list->width <= 0 || list->height <= 0 || source->kind != WIN_GUI_BITMAP ||
        source == color || source == mask ||
        index < 0 || index >= list->position || source->width < list->width || source->height < list->height) return 0;
    if (mask && args[3] && (!source_mask || source_mask->kind != WIN_GUI_BITMAP || source_mask == color ||
        source_mask == mask || source_mask->width < list->width || source_mask->height < list->height)) return 0;
    int32_t columns = color->width / list->width;
    if (columns <= 0 || index / columns >= color->height / list->height) return 0;
    win_image_list_copy_cell(process, color, mask, source, source_mask, 0, (index % columns) * list->width,
                            (index / columns) * list->height, list->width, list->height);
    return 1;
}

static int win_image_list_draw(xxemul_windows *process, const win_gui_object *list, const uint64_t *args, int extended, xxemul_status *status)
{
    enum { transparent = 1u, mask_only = 0x10u, image_only = 0x20u };
    uint32_t style = (uint32_t)args[extended ? 9u : 5u];
    uint32_t background = extended && (uint32_t)args[7] != 0xff000000u ? (uint32_t)args[7] : list->id;
    int32_t index = (int32_t)args[1];
    int32_t width = extended ? (int32_t)args[5] : 0, height = extended ? (int32_t)args[6] : 0;
    win_gui_object *color = win_gui_at(process, list->resource);
    win_gui_object *mask = win_gui_at(process, list->icon[0]);
    win_gui_object *dc = win_gui_at(process, args[2]);
    if (!color || !dc || dc->kind != WIN_GUI_DC || index < 0 || index >= list->position || width < 0 || height < 0 ||
        list->width <= 0 || list->height <= 0 || (style & ~(transparent | mask_only | image_only)) ||
        (mask && (mask->width < color->width || mask->height < color->height))) return 0;
    int32_t columns = color->width / list->width;
    if (columns <= 0) return 0;
    int32_t start_x = (index % columns) * list->width, start_y = (index / columns) * list->height;
    if (start_y > color->height - list->height) return 0;
    win_gui_object *destination = win_gdi_surface(process, dc, status);
    if (!destination) {
        /* An unavailable DC surface is a GDI failure returned to the caller. */
        *status = XXEMUL_STATUS_OK;
        return 0;
    }
    int64_t left = (int32_t)args[3], top = (int32_t)args[4];
    if (!width || width > list->width) width = list->width;
    if (!height || height > list->height) height = list->height;
    for (int32_t y = 0; y < height; ++y) {
        int64_t dest_y = top + y;
        if (dest_y < 0 || dest_y >= destination->height) continue;
        for (int32_t x = 0; x < width; ++x) {
            int64_t dest_x = left + x;
            if (dest_x < 0 || dest_x >= destination->width || !win_gdi_clip(process, dc, (int32_t)dest_x, (int32_t)dest_y)) continue;
            int32_t source_x = start_x + x, source_y = start_y + y;
            int masked = mask && win_gdi_pixel(process, mask, source_x, source_y);
            uint32_t pixel = win_gdi_pixel(process, color, source_x, source_y);
            if (style & mask_only) pixel = masked ? 0x00ffffffu : 0u;
            else if (masked && !(style & image_only)) {
                if ((style & transparent) || background == UINT32_MAX) continue;
                pixel = win_gdi_rgb(background);
            }
            win_gdi_pixel_store(process, destination, (int32_t)dest_x, (int32_t)dest_y, pixel);
        }
    }
    return 1;
}

static void win_image_list_read_return(xxemul_windows *process, uint64_t target, uint64_t value, xxemul_step_info *info)
{
    xxemul_x86_state *state = &process->emulator->x86;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = state->ip;
        info->next_address = target;
        info->size = 1u;
    }
    state->gpr[XXEMUL_X86_RAX] = value;
    state->gpr[XXEMUL_X86_RSP] += 8u; /* x86 stdcall with one argument or Win64 return address. */
    state->ip = target;
}

static void win_image_list_read_restore(xxemul *emulator, const win_image_list_read_frame *frame)
{
    emulator->x86 = frame->caller;
    emulator->x87_control = frame->control;
    emulator->x86_mxcsr = frame->mxcsr;
}

static void win_image_list_read_drop(xxemul_windows *process, win_image_list_read_frame *frame)
{
    win_image_list_discard_bitmap(process, frame->color);
    win_image_list_discard_bitmap(process, frame->mask);
    --process->threads[process->thread_current].image_list_read_depth;
}

static int win_image_list_stream_read(xxemul_windows *process, win_image_list_read_frame *frame,
                                      unsigned phase, uint64_t target, uint32_t length, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    uint8_t width = win_word_size(emulator);
    uint64_t count = frame->call_sp + 48u;
    uint64_t sentinel = process->runtime_base + WIN_IMAGE_LIST_READ_RETURN_OFFSET;
    if (!win_store(process, count, 4u, 0u) || !win_store(process, frame->call_sp, width, sentinel)) return 0;
    if (width == 4u && (!win_store(process, frame->call_sp + 4u, 4u, frame->stream) ||
                        !win_store(process, frame->call_sp + 8u, 4u, target) ||
                        !win_store(process, frame->call_sp + 12u, 4u, length) ||
                        !win_store(process, frame->call_sp + 16u, 4u, count))) return 0;
    frame->phase = (uint8_t)phase;
    frame->length = length;
    win_image_list_read_restore(emulator, frame);
    if (width == 8u) {
        emulator->x86.gpr[XXEMUL_X86_RCX] = frame->stream;
        emulator->x86.gpr[XXEMUL_X86_RDX] = target;
        emulator->x86.gpr[XXEMUL_X86_R8] = length;
        emulator->x86.gpr[XXEMUL_X86_R9] = count;
    }
    emulator->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp;
    emulator->x86.ip = frame->method;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = frame->caller.ip;
        info->next_address = frame->method;
        info->size = 1u;
    }
    return 1;
}

static int win_image_list_bitmap_header(win_image_list_read_frame *frame, const uint8_t *header)
{
    const uint8_t *dib = header + 14u;
    uint32_t bits = win_le16(dib + 14u);
    int32_t width = (int32_t)win_le32(dib + 4u);
    int32_t height = (int32_t)win_le32(dib + 8u);
    if (win_le16(header) != 0x4d42u || win_le32(dib) != 40u || win_le16(dib + 12u) != 1u || win_le32(dib + 16u) ||
        (bits != 1u && bits != 4u && bits != 8u && bits != 16u && bits != 24u && bits != 32u) ||
        width <= 0 || width > 8192 || !height || height < -8192 || height > 8192 || (frame->reading_mask && bits != 1u))
        return 0;

    uint32_t rows = (uint32_t)(height < 0 ? -height : height);
    if (width % frame->width || rows % frame->height ||
        (uint32_t)(width / frame->width) * (rows / frame->height) < frame->count) return 0;
    memcpy(frame->dib.header, dib, sizeof(frame->dib.header));
    frame->dib.color_count = bits <= 8u ? 1u << bits : 0u;
    return 1;
}

static int win_image_list_read_pixels(xxemul_windows *process, win_image_list_read_frame *frame, xxemul_step_info *info)
{
    int32_t width = (int32_t)win_le32(frame->dib.header + 4u), height = (int32_t)win_le32(frame->dib.header + 8u);
    uint64_t handle = win_gdi_dib_bitmap(process, width, height, &frame->dib);
    const win_gui_object *bitmap = win_gui_at(process, handle);
    if (!bitmap) return 0;
    if (frame->reading_mask) frame->mask = handle;
    else frame->color = handle;
    return win_image_list_stream_read(process, frame, WIN_IL_PIXELS, bitmap->resource, bitmap->resource_size, info);
}

static int win_image_list_read_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    uint8_t width = win_word_size(emulator);
    if (ip != process->runtime_base + WIN_IMAGE_LIST_READ_RETURN_OFFSET) {
        while (thread->image_list_read_depth && emulator->x86.gpr[XXEMUL_X86_RSP] >=
               thread->image_list_reads[thread->image_list_read_depth - 1u].caller.gpr[XXEMUL_X86_RSP])
            win_image_list_read_drop(process, &thread->image_list_reads[thread->image_list_read_depth - 1u]);
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->image_list_read_depth) return 1;
    win_image_list_read_frame *frame = &thread->image_list_reads[thread->image_list_read_depth - 1u];
    if (emulator->x86.gpr[XXEMUL_X86_RSP] != frame->call_sp + (width == 8u ? 8u : 20u)) return 1;

    uint64_t result = 0u, got = 0u, scratch = frame->call_sp + WIN_IL_SCRATCH;
    uint8_t bytes[1024];
    if ((int32_t)emulator->x86.gpr[XXEMUL_X86_RAX] >= 0 && win_load(process, frame->call_sp + 48u, 4u, &got) && got == frame->length &&
        (frame->phase == WIN_IL_PIXELS || win_read(process, scratch, bytes, frame->length))) {
        switch (frame->phase) {
        case WIN_IL_HEADER:
            frame->width = win_le16(bytes + 10u);
            frame->height = win_le16(bytes + 12u);
            frame->count = win_le16(bytes + 4u);
            frame->flags = win_le16(bytes + 18u);
            frame->background = win_le32(bytes + 14u);
            if (win_le16(bytes) == 0x4c49u && win_le16(bytes + 2u) == 0x0101u && frame->width && frame->height &&
                frame->count <= win_le16(bytes + 6u) && win_image_list_stream_read(process, frame, WIN_IL_BITMAP_HEADER, scratch, 54u, info)) {
                *status = XXEMUL_STATUS_OK;
                return 1;
            }
            break;
        case WIN_IL_BITMAP_HEADER:
            if (win_image_list_bitmap_header(frame, bytes) &&
                (frame->dib.color_count ? win_image_list_stream_read(process, frame, WIN_IL_PALETTE, scratch, frame->dib.color_count * 4u, info)
                                        : win_image_list_read_pixels(process, frame, info))) {
                *status = XXEMUL_STATUS_OK;
                return 1;
            }
            break;
        case WIN_IL_PALETTE:
            for (unsigned i = 0; i < frame->dib.color_count; ++i) frame->dib.colors[i] = win_le32(bytes + i * 4u) & 0x00ffffffu;
            if (win_image_list_read_pixels(process, frame, info)) {
                *status = XXEMUL_STATUS_OK;
                return 1;
            }
            break;
        case WIN_IL_PIXELS:
            if ((frame->flags & WIN_IL_HAS_MASK) && !frame->reading_mask) {
                frame->reading_mask = 1u;
                if (win_image_list_stream_read(process, frame, WIN_IL_BITMAP_HEADER, scratch, 54u, info)) {
                    *status = XXEMUL_STATUS_OK;
                    return 1;
                }
                break;
            }
            if (frame->mask) {
                const win_gui_object *color = win_gui_at(process, frame->color), *mask = win_gui_at(process, frame->mask);
                if (!color || !mask || color->width != mask->width || color->height != mask->height) break;
            }
            result = win_image_list_new(process, frame->width, frame->height, frame->flags);
            if (result) {
                win_gui_object *list = win_gui_at(process, result);
                list->position = frame->count;
                list->id = frame->background;
                list->resource = frame->color;
                list->icon[0] = frame->mask;
                frame->color = frame->mask = 0u;
            }
            break;
        }
    }
    win_image_list_read_restore(emulator, frame);
    win_image_list_read_return(process, frame->return_ip, result, info);
    win_image_list_read_drop(process, frame);
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static int win_image_list_read_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                                   xxemul_step_info *info, xxemul_status *status)
{
    if (!win_equal(api->module, "comctl32.dll") || !win_equal(api->name, "ImageList_Read")) return 0;
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    uint8_t width = win_word_size(emulator);
    uint64_t vtable = 0u, method = 0u, outer_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    *status = XXEMUL_STATUS_OK;
    if (thread->image_list_read_depth < WIN_IMAGE_LIST_READ_DEPTH && outer_sp >= WIN_IL_STACK_RESERVE + 16u &&
        args[0] && win_load(process, args[0], width, &vtable) && vtable <= UINT64_MAX - 3u * width &&
        win_load(process, vtable + 3u * width, width, &method) && method &&
        xxemul_windows_memory_access(process, method, 1u, 8u, 1)) {
        win_image_list_read_frame *frame = &thread->image_list_reads[thread->image_list_read_depth];
        *frame = (win_image_list_read_frame){.caller = emulator->x86, .return_ip = return_ip, .stream = args[0],
            .method = method, .control = emulator->x87_control, .mxcsr = emulator->x86_mxcsr,
            .call_sp = (outer_sp & ~UINT64_C(15)) - WIN_IL_STACK_RESERVE - (width == 8u ? 8u : 0u)};
        if (win_image_list_stream_read(process, frame, WIN_IL_HEADER, frame->call_sp + WIN_IL_SCRATCH, 28u, info)) {
            ++thread->image_list_read_depth;
            return 1;
        }
    }
    win_image_list_read_return(process, return_ip, 0u, info);
    return 1;
}

static int win_image_list_call(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result, xxemul_status *status)
{
    win_gui_object *list = win_gui_at(process, args[0]);
    int valid = list && list->kind == WIN_GUI_IMAGE_LIST;
    if (win_equal(name, "ImageList_Create")) {
        *result = win_image_list_new(process, (uint32_t)args[0], (uint32_t)args[1], (uint32_t)args[2]);
    } else if (win_equal(name, "ImageList_AddMasked")) {
        *result = valid ? win_image_list_add_masked(process, list, args) : UINT32_MAX;
    } else if (win_equal(name, "ImageList_GetImageInfo")) {
        if (valid) *result = win_image_list_info(process, list, (int32_t)args[1], args[2], status);
    } else if (win_equal(name, "ImageList_Remove")) {
        if (valid) *result = win_image_list_remove(process, list, (int32_t)args[1]);
    } else if (win_equal(name, "ImageList_SetIconSize")) {
        if (valid && (uint32_t)args[1] > 0u && (uint32_t)args[1] <= 8192u &&
            (uint32_t)args[2] > 0u && (uint32_t)args[2] <= 8192u) {
            win_image_list_clear(process, list);
            list->width = (int32_t)args[1];
            list->height = (int32_t)args[2];
            *result = 1u;
        }
    } else if (win_equal(name, "ImageList_Add")) {
        *result = valid ? win_image_list_add(process, list, args) : UINT32_MAX;
    } else if (win_equal(name, "ImageList_LoadImage") || win_equal(name, "ImageList_LoadImageA") || win_equal(name, "ImageList_LoadImageW")) {
        *result = win_image_list_load_bitmap(process, args, win_suffix(name, "W"));
    } else if (win_equal(name, "ImageList_Destroy")) {
        if (valid) {
            win_image_list_clear(process, list);
            memset(list, 0, sizeof(*list));
            *result = 1u;
        }
    } else if (win_equal(name, "ImageList_GetIconSize")) {
        if (valid && args[1] && args[2]) {
            if (win_store(process, args[1], 4u, (uint32_t)list->width) && win_store(process, args[2], 4u, (uint32_t)list->height)) *result = 1u;
            else *status = XXEMUL_STATUS_ADDRESS_FAULT;
        }
    } else if (win_equal(name, "ImageList_GetImageCount")) {
        if (valid) *result = (uint32_t)list->position;
    } else if (win_equal(name, "ImageList_Draw") || win_equal(name, "ImageList_DrawEx")) {
        if (valid) *result = win_image_list_draw(process, list, args, win_suffix(name, "Ex"), status);
    } else if (win_equal(name, "ImageList_Replace")) {
        if (valid) *result = win_image_list_replace(process, list, args);
    } else if (win_equal(name, "ImageList_ReplaceIcon")) {
        /* Icon replacement requires a writable icon atlas. */
        *result = UINT32_MAX;
    } else if (win_equal(name, "ImageList_GetBkColor") || win_equal(name, "ImageList_SetBkColor")) {
        *result = valid ? list->id : UINT32_MAX;
        if (valid && win_equal(name, "ImageList_SetBkColor")) list->id = (uint32_t)args[1];
    } else return 0;
    return 1;
}
