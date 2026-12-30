/* SPDX-License-Identifier: MIT */
/* Win16 USER text calls share the font, clipping and bitmap code with GDI. */
static xxemul_status tabbed_text(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    const win16_dc *dc = get_dc_slot(process, win16_u16(args + 18u));
    const int start = (int16_t)win16_u16(args + 16u), top = (int16_t)win16_u16(args + 14u);
    const int count = (int16_t)win16_u16(args + 8u), stops = (int16_t)win16_u16(args + 6u);
    const int origin = (int16_t)win16_u16(args);
    if (!live_dc(process, dc) || count < 0 || stops < 0) return XXEMUL_STATUS_OK;
    const char *text = (const char *)win16_guest_pointer(process, win16_u32(args + 10u), (size_t)count, 0);
    const uint8_t *tabs = stops ? win16_guest_pointer(process, win16_u32(args + 2u), (size_t)stops * 2u, 0) : NULL;
    if ((count && !text) || (stops && !tabs)) return XXEMUL_STATUS_ADDRESS_FAULT;
    int position = start, next = 0, spacing = stops == 1 ? (int16_t)win16_u16(tabs) : 0;
    if (spacing <= 0) spacing = 8 * WIN16_FONT_WIDTH;
    for (int i = 0; i < count;) {
        if (text[i] == '\t') {
            int stop = position;
            while (stops > 1 && next < stops && stop <= position)
                stop = origin + (int16_t)win16_u16(tabs + 2 * next++);
            if (stop <= position) {
                int remainder = (position - origin) % spacing;
                stop = position + (remainder < 0 ? -remainder : spacing - remainder);
            }
            if (dc->background_mode == OPAQUE) {
                const int32_t rect[] = {position, top, stop, top + WIN16_FONT_HEIGHT};
                uint32_t filled = 0;
                xxemul_status status = fill_dc_rect(process, dc, rect, dc_color_argb(process, dc, dc->background_color), 0u, 0, &filled);
                if (status != XXEMUL_STATUS_OK || !filled) return status;
            }
            position = stop;
            ++i;
        } else {
            int first = i;
            while (i < count && text[i] != '\t') ++i;
            if (position <= INT16_MAX) {
                uint8_t rect[8] = {0};
                uint32_t height = 0;
                win16_put16(rect, (uint16_t)position);
                win16_put16(rect + 2u, (uint16_t)top);
                xxemul_status status = render_draw_text(process, dc, text + first, (size_t)(i - first), rect,
                    WIN16_DT_SINGLELINE | WIN16_DT_NOCLIP | WIN16_DT_NOPREFIX, NULL, NULL, &height);
                if (status != XXEMUL_STATUS_OK || !height) return status;
            }
            position += (i - first) * WIN16_FONT_WIDTH;
        }
    }
    *value = ((uint32_t)WIN16_FONT_HEIGHT << 16u) | (uint16_t)(position - start);
    return XXEMUL_STATUS_OK;
}

/* GrayString lets the application draw into a temporary monochrome DC.
 * Stipple its ink on the destination, leaving the background untouched. */
static int paint_gray_mask(xxemul_win16 *process, const uint8_t *args, const win16_dc *mask, int gray)
{
    const win16_dc *dest = get_dc_slot(process, win16_u16(args + 20u));
    struct win16_blit_surface src = {0}, out = {0};
    uint8_t *dib = NULL;
    uint32_t *canvas = NULL;
    if (!live_dc(process, dest) || !mask || !blit_surface(process, mask, &src) ||
        !blit_surface(process, dest, &out) || !open_blit_target(process, dest, &out, &dib, &canvas)) return 0;
    int left = (int16_t)win16_u16(args + 6u), top = (int16_t)win16_u16(args + 4u);
    uint16_t brush = win16_u16(args + 18u);
    uint32_t rgb = brush_argb(process, dest, brush ? brush : dest->brush);
    if (!rgb) return 0;
    uint32_t ink = blit_color_sample(&out, rgb & 0x00ffffffu);
    unsigned hatch = brush_hatch(process, brush ? brush : dest->brush);
    uint32_t blank = blit_color_sample(&out, dc_color_argb(process, dest, dest->background_color) & 0x00ffffffu);
    int32_t x0 = maximum(left, 0), x1 = minimum(left + src.width, out.width);
    int32_t y0 = maximum(top, 0), y1 = minimum(top + src.height, out.height - out.origin_y);
    clip_dc_bounds(dest, 0, 0, &x0, &y0, &x1, &y1);
    for (int32_t y = y0; y < y1; ++y)
        for (int32_t x = x0; x < x1; ++x)
            if (clip_contains(dest, x, y) && (!gray || !((x + y) & 1)) && !blit_sample(&src, x - left, y - top)) {
                int foreground = hatch_foreground(hatch, x, y);
                if (foreground || dest->background_mode == OPAQUE)
                    blit_store_sample(&out, dib, canvas, x, y, foreground ? ink : blank);
            }
    return 1;
}

xxemul_status win16_user_text(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *callback)
{
    if (ordinal == 196u) return tabbed_text(process, args, value);
    const win16_dc *dest = get_dc_slot(process, win16_u16(args + 20u));
    if (!live_dc(process, dest)) return XXEMUL_STATUS_OK;
    uint32_t proc = win16_u32(args + 14u), data = win16_u32(args + 10u);
    int count = (int16_t)win16_u16(args + 8u);
    int width = (int16_t)win16_u16(args + 2u), height = (int16_t)win16_u16(args);
    const char *text = NULL;
    if (count < -1 || (!proc && count < 0)) return XXEMUL_STATUS_OK;
    if (!count) {
        size_t length;
        text = win16_guest_string(process, data, &length);
        if (!text || length > INT16_MAX) return XXEMUL_STATUS_OK;
        count = (int)length;
    } else if (!proc) {
        text = (const char *)win16_guest_pointer(process, data, (size_t)count, 0);
        if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!width) width = count * WIN16_FONT_WIDTH;
    if (!height) height = WIN16_FONT_HEIGHT;
    if (width <= 0 || height <= 0 || width > INT16_MAX) return XXEMUL_STATUS_OK;
    if (proc && process->gray_depth == sizeof(process->gray_frames) / sizeof(process->gray_frames[0]))
        return XXEMUL_STATUS_LIMIT_REACHED;

    uint16_t handle = allocate_dc(process, MEMORY_DC);
    if (!handle) return XXEMUL_STATUS_OK;
    win16_dc *mask = get_dc_slot(process, handle);
    uint32_t bitmap = 0;
    xxemul_status status = create_bitmap(process, width, height, 1u, 1u, 0u, &bitmap);
    if (status != XXEMUL_STATUS_OK || !bitmap) { release_dc_state(mask); return status; }
    mask->bitmap = (uint16_t)bitmap;
    mask->font = dest->font;
    const int32_t area[] = {0, 0, width, height};
    uint32_t filled = 0;
    status = fill_dc_rect(process, mask, area, UINT32_C(0xffffffff), 0u, 0, &filled);
    if (status == XXEMUL_STATUS_OK && filled && proc) {
        xxemul_x86_state *state = &process->cpu->x86;
        uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP], ss = state->segment[XXEMUL_X86_SS];
        uint8_t *frame = sp >= 12u ? win16_guest_pointer(process, ((uint32_t)ss << 16u) | (sp - 12u), 12u, 1) : NULL;
        if (frame && win16_guest_code(process, proc) && win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(proc >> 16u))) {
            unsigned i = process->gray_depth++;
            process->gray_frames[i].sp = sp;
            process->gray_frames[i].ss = ss;
            process->gray_frames[i].ds = state->segment[XXEMUL_X86_DS];
            process->gray_frames[i].dc = handle;
            process->gray_frames[i].bitmap = (uint16_t)bitmap;
            win16_put16(frame, WIN16_GRAY_RETURN_GATE);
            win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
            win16_put16(frame + 4u, (uint16_t)count);
            win16_put32(frame + 6u, data);
            win16_put16(frame + 10u, handle);
            state->gpr[XXEMUL_X86_RSP] -= 12u;
            state->ip = (uint16_t)proc;
            *callback = 1;
            return XXEMUL_STATUS_OK;
        }
        status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (status == XXEMUL_STATUS_OK && filled && text) {
        uint8_t rect[8] = {0};
        status = render_draw_text(process, mask, text, (size_t)count, rect,
            WIN16_DT_SINGLELINE | WIN16_DT_NOCLIP | WIN16_DT_NOPREFIX, NULL, NULL, &filled);
        if (status == XXEMUL_STATUS_OK && filled) *value = paint_gray_mask(process, args, mask, 1);
    }
    release_dc_state(mask);
    win16_delete_bitmap(process, (uint16_t)bitmap);
    return status;
}

xxemul_status win16_gray_return(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    xxemul_x86_state *state = &process->cpu->x86;
    if (!process->gray_depth) return XXEMUL_STATUS_ADDRESS_FAULT;
    unsigned i = --process->gray_depth;
    if (process->gray_frames[i].sp != (uint16_t)state->gpr[XXEMUL_X86_RSP] ||
        process->gray_frames[i].ss != state->segment[XXEMUL_X86_SS] ||
        !win16_load_register(process, XXEMUL_X86_DS, process->gray_frames[i].ds))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_dc *mask = get_dc_slot(process, process->gray_frames[i].dc);
    int ok = (uint16_t)state->gpr[XXEMUL_X86_RAX] != 0u;
    if (mask && mask->window == MEMORY_DC && mask->bitmap == process->gray_frames[i].bitmap) {
        if (ok || win16_u16(args + 8u) == UINT16_MAX)
            *value = paint_gray_mask(process, args, mask, ok);
        release_dc_state(mask);
    }
    win16_delete_bitmap(process, process->gray_frames[i].bitmap);
    return XXEMUL_STATUS_OK;
}

/* Composite the caret at presentation time. Hiding or moving it must
 * leave the underlying application bitmap exactly as it was. */
void win16_draw_caret(const xxemul_win16 *process, uint32_t *pixels, const int32_t origin[2],
                      int32_t left, int32_t top, int32_t right, int32_t bottom)
{
    uint16_t bitmap = process->caret.bitmap;
    struct win16_blit_surface src = {0};
    if (bitmap > 1u) {
        const win16_dc dc = {.window = MEMORY_DC, .bitmap = bitmap};
        if (!blit_surface(process, &dc, &src)) return;
    }
    right = minimum(right, origin[0] + (bitmap > 1u ? src.width : process->caret.width));
    bottom = minimum(bottom, origin[1] + (bitmap > 1u ? src.height : process->caret.height));
    for (int32_t y = maximum(top, origin[1]); y < bottom; ++y) {
        for (int32_t x = maximum(left, origin[0]); x < right; ++x) {
            uint32_t mask = bitmap == 1u && ((x + y) & 1) ? 0u : UINT32_C(0xffffff);
            if (bitmap > 1u) mask = blit_rgb(&src, blit_sample(&src, x - origin[0], y - origin[1]));
            pixels[y * WIN16_SCREEN_WIDTH + x] ^= mask;
        }
    }
}
