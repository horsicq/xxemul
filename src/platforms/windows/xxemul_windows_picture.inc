/* SPDX-License-Identifier: MIT */

/* OleLoadPicture for bitmap files. The whole IPicture object lives in guest
 * memory, so a saved state needs nothing else:
 *   +0 vtable, +8 references, +16 bitmap handle. */
#define WIN_PICTURE_VTABLE_OFFSET UINT64_C(0x9820)
#define WIN_PICTURE_THUNK_OFFSET UINT64_C(0x98b0)
#define WIN_PICTURE_REFERENCES 8u
#define WIN_PICTURE_BITMAP 16u
#define WIN_PICTURE_SIZE 24u
#define WIN_PICTURE_DPI 96

static const uint8_t win_picture_abi[] = {3u, 1u, 1u, 2u, 2u, 2u, 2u, 2u, 11u, 2u, 2u, 4u, 2u, 2u, 1u, 4u, 2u};
static const uint8_t win_picture_iid[16] = {0x80, 0x09, 0xf8, 0x7b, 0x32, 0xbf, 0x1a, 0x10, 0x8b, 0xbb, 0x00, 0xaa, 0x00, 0x30, 0x0c, 0xab};
static const uint8_t win_picture_disp_iid[16] = {0x81, 0x09, 0xf8, 0x7b, 0x32, 0xbf, 0x1a, 0x10, 0x8b, 0xbb, 0x00, 0xaa, 0x00, 0x30, 0x0c, 0xab};
static const uint8_t win_picture_dispatch_iid[16] = {0x00, 0x04, 0x02, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};
static const uint8_t win_picture_persist_iid[16] = {0x09, 0x01, 0, 0, 0, 0, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46};

_Static_assert(WIN_PICTURE_VTABLE_OFFSET + sizeof(win_picture_abi) * 8u <= WIN_PICTURE_THUNK_OFFSET &&
                   WIN_PICTURE_THUNK_OFFSET + sizeof(win_picture_abi) * WIN_THUNK_STRIDE <= WIN_RUNTIME_DISPATCH_MAX &&
                   WIN_RUNTIME_DISPATCH_MAX <= WIN_IA64_EXIT_LABEL_OFFSET,
               "Picture entrypoints must stay inside the dispatched runtime range");

static int win_picture_implemented(const uint8_t iid[16])
{
    return !memcmp(iid, win_rpc_iunknown, 16u) || !memcmp(iid, win_picture_iid, 16u);
}

#if defined(_WIN32)
static int win_picture_read(xxemul_windows *process, win_storage_object *stream, uint64_t buffer, uint32_t size)
{
    const uint64_t transfer[4] = {stream->address, buffer, size, 0u};
    const HRESULT status = stream->memory ? win_storage_memory_transfer(process, stream, transfer, 1) :
                                            win_storage_stream_transfer(process, (IStream *)stream->native, transfer, 1);
    return SUCCEEDED(status);
}

/* Returns 0 when the picture is not a plain bitmap, which the caller reports
 * as a picture that could not be loaded. */
static int win_picture_load(xxemul_windows *process, const uint64_t *arg, uint64_t *result, xxemul_status *status)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t iid[16], head[54];
    if (process->emulator->arch != XXEMUL_ARCH_X86 || !arg[4]) return 0;
    win_storage_object *stream = win_storage_at(process, arg[0], 1);
    if (arg[0] && !stream) return 0;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[3] || !win_read(process, arg[3], iid, sizeof(iid)) || !win_store(process, arg[4], width, 0u)) return 1;
    *status = XXEMUL_STATUS_OK;
    if (!stream) {
        *result = UINT32_C(0x80004003); /* E_POINTER */
        return 1;
    }
    if (!memcmp(iid, win_picture_disp_iid, 16u) || !memcmp(iid, win_picture_dispatch_iid, 16u) ||
        !memcmp(iid, win_picture_persist_iid, 16u)) return 0;
    if (!win_picture_implemented(iid)) {
        *result = UINT32_C(0x80004002); /* E_NOINTERFACE */
        return 1;
    }

    /* A size of zero means that the file header tells the length. */
    uint32_t size = (uint32_t)arg[1];
    if (size > WIN_MAX_IO) return 0;
    uint64_t buffer = win_heap_alloc(process, size ? size : sizeof(head));
    if (!buffer) goto memory;
    if (win_crt_fill(process, buffer, 0u, size ? size : sizeof(head)) != XXEMUL_STATUS_OK ||
        !win_picture_read(process, stream, buffer, size ? size : 14u)) goto invalid;
    memset(head, 0, sizeof(head));
    if (!win_read(process, buffer, head, size && size < sizeof(head) ? size : sizeof(head))) goto invalid;
    if (head[0] != 'B' || head[1] != 'M') {
        /* Formats without a decoder here are told apart from plain garbage. */
        const int known = !memcmp(head, "GIF8", 4u) || (head[0] == 0xffu && head[1] == 0xd8u) ||
                          win_le32(head) == UINT32_C(0x9ac6cdd7) || win_le32(head) == 1u || win_le32(head) == 0x10000u ||
                          win_le32(head) == 0x20000u || win_le32(head) == 0x90001u;
        win_allocation_release(process, win_find_allocation(process, buffer));
        if (known) return 0;
        *result = UINT32_C(0x800a01e1); /* CTL_E_INVALIDPICTURE */
        return 1;
    }
    const uint32_t total = win_le32(head + 2u), offset = win_le32(head + 10u);
    if (total < sizeof(head) || total > WIN_MAX_IO) goto invalid;
    if (!size) {
        win_allocation_release(process, win_find_allocation(process, buffer));
        buffer = win_heap_alloc(process, total);
        if (!buffer) goto memory;
        if (win_crt_fill(process, buffer, 0u, total) != XXEMUL_STATUS_OK || !win_write(process, buffer, head, 14u) ||
            !win_picture_read(process, stream, buffer + 14u, total - 14u) || !win_read(process, buffer, head, sizeof(head))) goto invalid;
        size = total;
    }
    const uint8_t *header = head + 14u;
    const int32_t cx = (int32_t)win_le32(header + 4u), cy = (int32_t)win_le32(header + 8u);
    const unsigned bits = win_le16(header + 14u);
    uint32_t colors = win_le32(header + 32u);
    if (win_le32(header) != 40u || win_le32(header + 16u) ||
        (bits != 1u && bits != 4u && bits != 8u && bits != 16u && bits != 24u && bits != 32u)) {
        win_allocation_release(process, win_find_allocation(process, buffer));
        return 0; /* Core, V4 and V5 headers, compression and bit fields. */
    }
    if (bits > 8u) colors = 0u;
    else if (!colors || colors > (1u << bits)) colors = 1u << bits;
    if (cx <= 0 || cx > 8192 || !cy || cy > 8192 || cy < -8192) goto invalid;
    const uint64_t pixels = (((uint64_t)(uint32_t)cx * bits + 31u) / 32u * 4u) * (uint32_t)(cy < 0 ? -cy : cy);
    if (sizeof(head) + colors * 4u > size || offset > size || pixels > size - offset) goto invalid;

    win_dib_section info = {0};
    uint8_t table[1024];
    memcpy(info.header, header, sizeof(info.header));
    info.color_count = colors;
    if (colors && !win_read(process, buffer + sizeof(head), table, colors * 4u)) goto invalid;
    for (uint32_t i = 0u; i < colors; ++i) info.colors[i] = win_le32(table + i * 4u) & 0xffffffu;
    const uint64_t bitmap = win_gdi_dib_bitmap(process, cx, cy, &info);
    if (!bitmap) goto memory;
    const int copied = win_crt_copy(process, win_gui_at(process, bitmap)->resource, buffer + offset, pixels) == XXEMUL_STATUS_OK;
    win_allocation_release(process, win_find_allocation(process, buffer));
    buffer = 0u;
    const uint64_t vtable = process->runtime_base + WIN_PICTURE_VTABLE_OFFSET, thunks = process->runtime_base + WIN_PICTURE_THUNK_OFFSET;
    const uint64_t object = copied ? win_heap_alloc(process, WIN_PICTURE_SIZE) : 0u;
    int stored = object && win_store(process, object, 8u, vtable) && win_store(process, object + WIN_PICTURE_REFERENCES, 8u, 1u) &&
                 win_store(process, object + WIN_PICTURE_BITMAP, 8u, bitmap) && win_store(process, arg[4], width, object);
    for (size_t i = 0u; stored && i < sizeof(win_picture_abi); ++i)
        stored = win_store(process, vtable + i * width, width, thunks + i * WIN_THUNK_STRIDE);
    if (stored) {
        *result = 0u;
        return 1;
    }
    uint64_t ignored = 0u;
    (void)win_gdi_call(process, "DeleteObject", &bitmap, &ignored, status);
    if (object) win_allocation_release(process, win_find_allocation(process, object));
memory:
    if (buffer) win_allocation_release(process, win_find_allocation(process, buffer));
    *result = UINT32_C(0x8007000e); /* E_OUTOFMEMORY */
    return 1;
invalid:
    win_allocation_release(process, win_find_allocation(process, buffer));
    *result = UINT32_C(0x80070057); /* E_INVALIDARG */
    return 1;
}
#endif

static uint32_t win_picture_himetric(int32_t pixels)
{
    return (uint32_t)(((int64_t)pixels * 2540 + WIN_PICTURE_DPI / 2) / WIN_PICTURE_DPI);
}

static int32_t win_picture_pixels(uint64_t himetric)
{
    const int64_t scaled = (int64_t)(int32_t)himetric * WIN_PICTURE_DPI;
    return (int32_t)((scaled + (scaled < 0 ? -1270 : 1270)) / 2540);
}

/* Draws through StretchBlt, so that clipping and scaling follow its rules. */
static uint32_t win_picture_render(xxemul_windows *process, const win_gui_object *bitmap, uint64_t handle, const uint64_t *arg,
                                   xxemul_status *status)
{
    const win_gui_object *target = win_gui_at(process, arg[1]);
    if (!target || target->kind != WIN_GUI_DC) return UINT32_C(0x80070057);
    if (!(int32_t)arg[4] || !(int32_t)arg[5] || !(int32_t)arg[8] || !(int32_t)arg[9])
        return UINT32_C(0x800a017c); /* CTL_E_INVALIDPROPERTYVALUE */
    /* The source rectangle counts from the bottom edge of the picture. */
    const int32_t top = bitmap->height - win_picture_pixels(arg[7]), rows = -win_picture_pixels(arg[9]);
    uint64_t dc = 0u, previous = 0u, ignored = 0u, drawn = 0u;
    if (!win_gdi_call(process, "CreateCompatibleDC", &arg[1], &dc, status) || *status != XXEMUL_STATUS_OK || !dc) return UINT32_C(0x8007000e);
    const uint64_t select[2] = {dc, handle};
    const uint64_t blit[11] = {arg[1], arg[2], arg[3], arg[4], arg[5], dc, (uint32_t)win_picture_pixels(arg[6]), (uint32_t)top,
                               (uint32_t)win_picture_pixels(arg[8]), (uint32_t)rows, 0xcc0020u};
    (void)win_gdi_call(process, "SelectObject", select, &previous, status);
    if (*status == XXEMUL_STATUS_OK) (void)win_gdi_call(process, "StretchBlt", blit, &drawn, status);
    xxemul_status cleanup = XXEMUL_STATUS_OK;
    (void)win_gdi_call(process, "DeleteDC", &dc, &ignored, &cleanup);
    return drawn ? 0u : UINT32_C(0x80004005);
}

static xxemul_status win_picture_method(xxemul_windows *process, unsigned method, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t references, handle;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!win_load(process, arg[0] + WIN_PICTURE_REFERENCES, 8u, &references) || !references ||
        !win_load(process, arg[0] + WIN_PICTURE_BITMAP, 8u, &handle)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const win_gui_object *bitmap = win_gui_at(process, handle);
    *result = UINT32_C(0x80004003); /* E_POINTER */
    if (method == 0u) {
        uint8_t iid[16];
        if (!arg[1] || !arg[2]) return XXEMUL_STATUS_OK;
        if (!win_read(process, arg[1], iid, sizeof(iid)) || !win_store(process, arg[2], width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_picture_implemented(iid)) {
            if (!memcmp(iid, win_picture_disp_iid, 16u) || !memcmp(iid, win_picture_dispatch_iid, 16u) ||
                !memcmp(iid, win_picture_persist_iid, 16u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *result = UINT32_C(0x80004002);
            return XXEMUL_STATUS_OK;
        }
        if (!win_store(process, arg[2], width, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (method <= 2u) {
        references += method == 2u ? UINT64_MAX : 1u;
        if (!win_store(process, arg[0] + WIN_PICTURE_REFERENCES, 8u, references)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = method ? references : 0u;
        if (!references) {
            uint64_t ignored = 0u;
            (void)win_gdi_call(process, "DeleteObject", &handle, &ignored, &status);
            win_allocation *allocation = win_find_allocation(process, arg[0]);
            if (allocation) win_allocation_release(process, allocation);
        }
        return status;
    }
    if (!bitmap || bitmap->kind != WIN_GUI_BITMAP) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* The guest deleted it. */
    if (method == 8u) {
        *result = win_picture_render(process, bitmap, handle, arg, &status);
        return status;
    }
    uint64_t value = 0u;
    uint8_t bytes = 4u;
    switch (method) {
        case 3u: value = handle; break;
        case 4u: break; /* no palette */
        case 5u: value = 1u; bytes = 2u; break; /* PICTYPE_BITMAP */
        case 6u: value = win_picture_himetric(bitmap->width); break;
        case 7u: value = win_picture_himetric(bitmap->height); break;
        case 10u: bytes = width; break; /* selected into no device context */
        case 12u: value = 1u; break;
        case 16u: break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (!arg[1]) return XXEMUL_STATUS_OK;
    if (!win_store(process, arg[1], bytes, value)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 0u;
    return XXEMUL_STATUS_OK;
}

static int win_picture_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    const uint64_t first = process->runtime_base + WIN_PICTURE_THUNK_OFFSET;
    if (ip < first || ip - first >= sizeof(win_picture_abi) * WIN_THUNK_STRIDE || (ip - first) % WIN_THUNK_STRIDE) return 0;
    const unsigned method = (unsigned)((ip - first) / WIN_THUNK_STRIDE);
    const uint8_t count = win_picture_abi[method], width = win_word_size(process->emulator);
    uint64_t args[11] = {0}, return_ip, vtable, result = 0u;
    xxemul_x86_state *cpu = &process->emulator->x86;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_load(process, cpu->gpr[XXEMUL_X86_RSP], width, &return_ip)) return 1;
    for (uint8_t i = 0u; i < count; ++i)
        if (!win_get_arg(process, i, &args[i])) return 1;
    if (!win_load(process, args[0], 8u, &vtable) || vtable != process->runtime_base + WIN_PICTURE_VTABLE_OFFSET) return 1;
    *status = win_picture_method(process, method, args, &result);
    if (*status != XXEMUL_STATUS_OK) return 1;
    cpu->gpr[XXEMUL_X86_RAX] = result;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u * (count + 1u);
    cpu->ip = return_ip;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = return_ip;
        info->size = 1u;
    }
    return 1;
}
