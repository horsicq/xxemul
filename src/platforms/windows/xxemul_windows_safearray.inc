/* SPDX-License-Identifier: MIT */

#define WIN_SAFEARRAY_DESCRIPTOR_OWNER (UINT64_MAX - 6u)
#define WIN_SAFEARRAY_DATA_OWNER (UINT64_MAX - 7u)
#define WIN_SAFEARRAY_HEADER 16u

typedef struct win_safearray_view {
    uint64_t address, data;
    uint32_t count, unit, locks;
    int32_t lower;
    uint16_t type;
} win_safearray_view;

static uint32_t win_safearray_element_size(uint16_t type, uint8_t width)
{
    switch (type) {
    case 16u: case 17u: return 1u; /* I1/UI1 */
    case 2u: case 11u: case 18u: return 2u; /* I2, BOOL, UI2 */
    case 3u: case 4u: case 10u: case 19u: case 22u: case 23u: return 4u;
    case 5u: case 6u: case 7u: case 20u: case 21u: return 8u;
    case 8u: return width; /* BSTR */
    case 12u: return width == 8u ? 24u : 16u; /* VARIANT */
    default: return 0u;
    }
}

static int win_safearray_owned(xxemul_windows *process, uint64_t address)
{
    win_allocation *entry = address >= WIN_SAFEARRAY_HEADER ? win_find_allocation(process, address - WIN_SAFEARRAY_HEADER) : NULL;
    return entry && entry->heap_owner == WIN_SAFEARRAY_DESCRIPTOR_OWNER;
}

static int win_safearray_read(xxemul_windows *process, uint64_t address, win_safearray_view *view)
{
    uint8_t bytes[32], hidden[WIN_SAFEARRAY_HEADER];
    uint8_t width = win_word_size(process->emulator);
    size_t bound = width == 8u ? 24u : 16u;
    size_t pointer = bound - width;
    if (!win_safearray_owned(process, address) || !win_read(process, address, bytes, bound + 8u) ||
        !win_read(process, address - WIN_SAFEARRAY_HEADER, hidden, sizeof(hidden)) || win_le16(bytes) != 1u) return 0;
    view->address = address;
    view->data = width == 8u ? win_le64(bytes + pointer) : win_le32(bytes + pointer);
    view->type = (uint16_t)win_le32(hidden + 12u);
    view->unit = win_safearray_element_size(view->type, width);
    view->count = win_le32(bytes + bound);
    view->lower = (int32_t)win_le32(bytes + bound + 4u);
    view->locks = win_le32(bytes + 8u);
    win_allocation *allocation = win_find_allocation(process, view->data);
    return view->unit && view->unit == win_le32(bytes + 4u) && view->data == win_le64(hidden) &&
           view->count == win_le32(hidden + 8u) && allocation && allocation->heap_owner == WIN_SAFEARRAY_DATA_OWNER &&
           (uint64_t)view->unit * view->count <= allocation->size;
}

static uint64_t win_safearray_create_one(xxemul_windows *process, uint16_t type, uint32_t count, int32_t lower)
{
    uint8_t width = win_word_size(process->emulator), hidden[WIN_SAFEARRAY_HEADER] = {0}, bytes[32] = {0};
    size_t bound = width == 8u ? 24u : 16u;
    size_t pointer = bound - width;
    uint32_t unit = win_safearray_element_size(type, width);
    uint64_t size = (uint64_t)count * unit;
    if (!unit || size > WIN_MAX_IO || (int64_t)lower + count - 1 > INT32_MAX) return 0u;
    uint64_t descriptor = win_heap_alloc(process, WIN_SAFEARRAY_HEADER + bound + 8u);
    if (!descriptor) return 0u;
    win_allocation *descriptor_block = win_find_allocation(process, descriptor);
    uint64_t data = win_heap_alloc(process, size);
    if (!data) {
        win_allocation_release(process, descriptor_block);
        return 0u;
    }
    win_allocation *data_block = win_find_allocation(process, data);
    uint16_t flags = type == 8u ? 0x180u : type == 12u ? 0x880u : 0x80u;
    win_put64(hidden, data);
    win_put32(hidden + 8u, count);
    win_put32(hidden + 12u, type);
    win_put16(bytes, 1u);
    win_put16(bytes + 2u, flags);
    win_put32(bytes + 4u, unit);
    if (width == 8u) win_put64(bytes + pointer, data);
    else win_put32(bytes + pointer, (uint32_t)data);
    win_put32(bytes + bound, count);
    win_put32(bytes + bound + 4u, (uint32_t)lower);
    if (!win_write(process, descriptor, hidden, sizeof(hidden)) || !win_write(process, descriptor + sizeof(hidden), bytes, bound + 8u) ||
        win_crt_fill(process, data, 0u, size) != XXEMUL_STATUS_OK) {
        win_allocation_release(process, descriptor_block);
        win_allocation_release(process, data_block);
        return 0u;
    }
    descriptor_block->heap_owner = WIN_SAFEARRAY_DESCRIPTOR_OWNER;
    data_block->heap_owner = WIN_SAFEARRAY_DATA_OWNER;
    return descriptor + WIN_SAFEARRAY_HEADER;
}

static xxemul_status win_safearray_release_elements(xxemul_windows *process, const win_safearray_view *view, uint32_t first,
                                                   uint64_t *result)
{
    if (first >= view->count || (view->type != 8u && view->type != 12u)) return XXEMUL_STATUS_OK;
    const uint64_t address = view->data + (uint64_t)first * view->unit;
    const uint64_t bytes = (uint64_t)(view->count - first) * view->unit;
    if (!xxemul_windows_memory_access(process, address, bytes, 0u, 0) ||
        (view->type == 12u && !xxemul_windows_memory_access(process, address, bytes, 1u, 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (view->type == 12u) {
        /* Preflight the element tags before changing ownership. Nested
         * arrays and arbitrary COM interface releases need separate support. */
        const uint8_t width = win_word_size(process->emulator);
        for (uint32_t i = first; i < view->count; ++i) {
            uint64_t type, object;
            uint64_t element = view->data + (uint64_t)i * view->unit;
            if (!win_load(process, element, 2u, &type)) return XXEMUL_STATUS_ADDRESS_FAULT;
            enum win_variant_kind kind = win_variant_kind((uint16_t)type);
            if (kind == WIN_VARIANT_UNSUPPORTED) {
                if (!win_variant_interface_type((uint16_t)type)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                if (!win_load(process, element + 8u, width, &object)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (object) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (kind == WIN_VARIANT_INVALID) {
                *result = 0x80020008u; /* DISP_E_BADVARTYPE */
                return XXEMUL_STATUS_OK;
            }
        }
    }
    for (uint32_t i = first; i < view->count; ++i) {
        uint64_t element = view->data + (uint64_t)i * view->unit;
        if (view->type == 8u) {
            uint64_t bstr;
            if (!win_load(process, element, (uint8_t)view->unit, &bstr)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_bstr_free(process, bstr);
        } else {
            xxemul_status status = win_variant_clear(process, element, result);
            if (status != XXEMUL_STATUS_OK || *result) return status;
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_safearray_destroy(xxemul_windows *process, uint64_t address, uint64_t *result)
{
    if (!address) return XXEMUL_STATUS_OK;
    win_safearray_view view;
    if (!win_safearray_read(process, address, &view)) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (view.locks) {
        *result = 0x8002000du; /* DISP_E_ARRAYISLOCKED */
        return XXEMUL_STATUS_OK;
    }
    xxemul_status status = win_safearray_release_elements(process, &view, 0u, result);
    if (status != XXEMUL_STATUS_OK || *result) return status;
    win_allocation_release(process, win_find_allocation(process, view.data));
    win_allocation_release(process, win_find_allocation(process, address - WIN_SAFEARRAY_HEADER));
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_safearray_redim(xxemul_windows *process, const win_safearray_view *view, uint64_t bounds,
                                         uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const size_t bound_offset = width == 8u ? 24u : 16u;
    const size_t length = WIN_SAFEARRAY_HEADER + bound_offset + 8u;
    const uint64_t descriptor = view->address - WIN_SAFEARRAY_HEADER;
    uint8_t next_bound[8], header[WIN_SAFEARRAY_HEADER + 32u];
    if (!bounds) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (view->locks) {
        *result = 0x8002000du; /* DISP_E_ARRAYISLOCKED */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, bounds, next_bound, sizeof(next_bound)) || !win_read(process, descriptor, header, length) ||
        !xxemul_windows_memory_access(process, descriptor, length, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint32_t count = win_le32(next_bound);
    const int32_t lower = (int32_t)win_le32(next_bound + 4u);
    if ((win_le16(header + WIN_SAFEARRAY_HEADER + 2u) & 0x10u) || (int64_t)lower + count - 1 > INT32_MAX) {
        *result = 0x80070057u; /* A fixed-size array or invalid logical bound. */
        return XXEMUL_STATUS_OK;
    }
    uint8_t *new_bounds = header + WIN_SAFEARRAY_HEADER + bound_offset;
    memcpy(new_bounds, next_bound, sizeof(next_bound));
    if (count == view->count)
        return win_write(process, descriptor, header, length) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;

    const uint64_t size = (uint64_t)count * view->unit;
    if (size > WIN_MAX_IO) {
        *result = 0x8007000eu; /* E_OUTOFMEMORY */
        return XXEMUL_STATUS_OK;
    }
    uint64_t data = win_heap_alloc(process, size);
    if (!data) {
        *result = 0x8007000eu;
        return XXEMUL_STATUS_OK;
    }
    win_allocation *buffer = win_find_allocation(process, data);
    const uint64_t preserved = (uint64_t)(count < view->count ? count : view->count) * view->unit;
    xxemul_status status = win_crt_copy(process, data, view->data, preserved);
    if (status == XXEMUL_STATUS_OK && preserved < size) status = win_crt_fill(process, data + preserved, 0u, size - preserved);
    if (status == XXEMUL_STATUS_OK) status = win_safearray_release_elements(process, view, count, result);
    if (status == XXEMUL_STATUS_OK && !*result) {
        /* The new block owns the kept elements. Update both the guest
         * descriptor and its hidden allocation record together. */
        win_put64(header, data);
        win_put32(header + 8u, count);
        if (width == 8u) win_put64(new_bounds - width, data);
        else win_put32(new_bounds - width, (uint32_t)data);
        if (win_write(process, descriptor, header, length)) {
            buffer->heap_owner = WIN_SAFEARRAY_DATA_OWNER;
            win_allocation_release(process, win_find_allocation(process, view->data));
            return XXEMUL_STATUS_OK;
        }
        status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    win_allocation_release(process, buffer);
    return status;
}

static xxemul_status win_safearray_element(xxemul_windows *process, const win_safearray_view *view, const uint64_t *args, int put,
                                          uint64_t *result)
{
    uint64_t index;
    if (!args[1] || (!args[2] && (!put || view->type != 8u))) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_load(process, args[1], 4u, &index)) return XXEMUL_STATUS_ADDRESS_FAULT;
    int64_t offset = (int64_t)(int32_t)index - view->lower;
    if (offset < 0 || (uint64_t)offset >= view->count) {
        *result = 0x8002000bu; /* DISP_E_BADINDEX */
        return XXEMUL_STATUS_OK;
    }
    uint64_t address = view->data + (uint64_t)offset * view->unit;
    if (view->type == 12u) {
        if (!put && (!xxemul_windows_memory_access(process, args[2], view->unit, 1u, 0) || !win_store(process, args[2], 2u, 0u)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_variant_copy_value(process, put ? address : args[2], put ? args[2] : address, result, 0);
    }
    if (view->type != 8u) return win_crt_copy(process, put ? address : args[2], put ? args[2] : address, view->unit);
    uint64_t previous, copy;
    uint8_t width = (uint8_t)view->unit;
    if (!win_load(process, address, width, &previous)) return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status status = win_variant_bstr_copy(process, put ? args[2] : previous, &copy);
    if (status == XXEMUL_STATUS_OK && put && !args[2]) {
        /* A NULL BSTR passed to PutElement stores an allocated empty BSTR. */
        uint64_t empty = win_heap_alloc(process, 6u);
        if (!empty) status = XXEMUL_STATUS_OUT_OF_MEMORY;
        else if (!win_store(process, empty, 4u, 0u) || !win_store(process, empty + 4u, 2u, 0u)) {
            win_bstr_free(process, empty + 4u);
            status = XXEMUL_STATUS_ADDRESS_FAULT;
        } else copy = empty + 4u;
    }
    if (status == XXEMUL_STATUS_OUT_OF_MEMORY) {
        *result = 0x8007000eu; /* E_OUTOFMEMORY */
        return XXEMUL_STATUS_OK;
    }
    if (status != XXEMUL_STATUS_OK) return status;
    if (!(put ? address : args[2]) || !win_store(process, put ? address : args[2], width, copy)) {
        win_bstr_free(process, copy);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (put) win_bstr_free(process, previous);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_safearray_access(xxemul_windows *process, const win_safearray_view *view, uint64_t output, int lock,
                                         uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    if ((lock && view->locks >= UINT16_MAX) || (!lock && !view->locks)) {
        if (output && !win_store(process, output, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = 0x8000ffffu; /* E_UNEXPECTED */
        return XXEMUL_STATUS_OK;
    }
    if (output && !xxemul_windows_memory_access(process, output, width, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_store(process, view->address + 8u, 4u, lock ? view->locks + 1u : view->locks - 1u) ||
        (output && !win_store(process, output, width, view->data))) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_safearray_clone(xxemul_windows *process, uint64_t source, uint16_t expected_type,
                                         uint64_t *output, uint64_t *result)
{
    uint8_t width = win_word_size(process->emulator);
    *output = 0u;
    if (!source) return XXEMUL_STATUS_OK;
    win_safearray_view original, clone;
    if (!win_safearray_read(process, source, &original) || (expected_type && expected_type != original.type)) {
        *result = 0x80070057u;
        return XXEMUL_STATUS_OK;
    }
    uint64_t address = win_safearray_create_one(process, original.type, original.count, original.lower);
    if (!address) {
        *result = 0x8007000eu; /* E_OUTOFMEMORY */
        return XXEMUL_STATUS_OK;
    }
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!win_safearray_read(process, address, &clone)) status = XXEMUL_STATUS_ADDRESS_FAULT;
    else if (original.type != 8u && original.type != 12u) {
        status = win_crt_copy(process, clone.data, original.data, (uint64_t)original.count * original.unit);
    } else {
        for (uint32_t i = 0u; i < original.count; ++i) {
            uint64_t offset = (uint64_t)i * original.unit;
            if (original.type == 12u) status = win_variant_copy_value(process, clone.data + offset, original.data + offset, result, 0);
            else {
                uint64_t src_bstr = 0u, dst_bstr = 0u;
                if (!win_load(process, original.data + offset, width, &src_bstr)) status = XXEMUL_STATUS_ADDRESS_FAULT;
                else status = win_variant_bstr_copy(process, src_bstr, &dst_bstr);
                if (status == XXEMUL_STATUS_OK && !win_store(process, clone.data + offset, width, dst_bstr)) {
                    win_bstr_free(process, dst_bstr);
                    status = XXEMUL_STATUS_ADDRESS_FAULT;
                }
            }
            if (status != XXEMUL_STATUS_OK || *result) break;
        }
    }
    if (status == XXEMUL_STATUS_OK && !*result) {
        *output = address;
        return XXEMUL_STATUS_OK;
    }
    uint64_t destroyed = 0u;
    (void)win_safearray_destroy(process, address, &destroyed);
    if (status == XXEMUL_STATUS_OUT_OF_MEMORY) {
        *result = 0x8007000eu;
        return XXEMUL_STATUS_OK;
    }
    return status;
}

static xxemul_status win_safearray_copy_array(xxemul_windows *process, uint64_t source, uint64_t output, uint64_t *result)
{
    if (!output) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    const uint8_t width = win_word_size(process->emulator);
    if (!win_store(process, output, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t copy;
    xxemul_status status = win_safearray_clone(process, source, 0u, &copy, result);
    if (status != XXEMUL_STATUS_OK || *result || !copy) return status;
    if (win_store(process, output, width, copy)) return XXEMUL_STATUS_OK;
    uint64_t ignored = 0u;
    (void)win_safearray_destroy(process, copy, &ignored);
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_safearray_api(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result, xxemul_status *status)
{
    if (!win_prefix(name, "SafeArray")) return 0;
    *status = XXEMUL_STATUS_OK;
    if (win_equal(name, "SafeArrayCreate")) {
        uint8_t bounds[8];
        if ((uint32_t)args[1] == 1u && args[2]) {
            if (!win_read(process, args[2], bounds, sizeof(bounds))) *status = XXEMUL_STATUS_ADDRESS_FAULT;
            else *result = win_safearray_create_one(process, (uint16_t)args[0], win_le32(bounds), (int32_t)win_le32(bounds + 4u));
        }
        return 1;
    }
    if (win_equal(name, "SafeArrayDestroy")) {
        *status = win_safearray_destroy(process, args[0], result);
        return 1;
    }
    if (win_equal(name, "SafeArrayCopy")) {
        *status = win_safearray_copy_array(process, args[0], args[1], result);
        return 1;
    }
    int get_dim = win_equal(name, "SafeArrayGetDim"), get_size = win_equal(name, "SafeArrayGetElemsize");
    int redim = win_equal(name, "SafeArrayRedim");
    int get_type = win_equal(name, "SafeArrayGetVartype"), get_lower = win_equal(name, "SafeArrayGetLBound"), get_upper = win_equal(name, "SafeArrayGetUBound");
    int get = win_equal(name, "SafeArrayGetElement"), put = win_equal(name, "SafeArrayPutElement");
    int access = win_equal(name, "SafeArrayAccessData"), lock = win_equal(name, "SafeArrayLock");
    int unlock = win_equal(name, "SafeArrayUnlock") || win_equal(name, "SafeArrayUnaccessData");
    if (!get_dim && !get_size && !get_type && !get_lower && !get_upper && !get && !put && !access && !lock && !unlock && !redim) return 0;
    win_safearray_view view;
    if (!win_safearray_read(process, args[0], &view)) {
        if (!get_dim && !get_size) *result = 0x80070057u;
        return 1;
    }
    if (redim) *status = win_safearray_redim(process, &view, args[1], result);
    else if (get_dim || get_size) *result = get_dim ? 1u : view.unit;
    else if (get_type) {
        if (!args[1]) *result = 0x80070057u;
        else if (!win_store(process, args[1], 2u, view.type)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (get_lower || get_upper) {
        if (!args[2]) *result = 0x80070057u;
        else if ((uint32_t)args[1] != 1u) *result = 0x8002000bu;
        else {
            uint32_t bound = get_lower ? (uint32_t)view.lower : (uint32_t)((int64_t)view.lower + view.count - 1);
            if (!win_store(process, args[2], 4u, bound)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        }
    } else if (get || put) *status = win_safearray_element(process, &view, args, put, result);
    else if (access && !args[1]) *result = 0x80070057u;
    else *status = win_safearray_access(process, &view, access ? args[1] : 0u, access || lock, result);
    return 1;
}
