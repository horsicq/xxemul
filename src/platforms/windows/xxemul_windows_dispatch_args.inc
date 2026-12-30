/* SPDX-License-Identifier: MIT */

/* The caller and server share guest memory. Copy the Automation argument
 * vector and named IDs. Explicit by-reference scalar arguments retain their
 * guest addresses, as they are also the caller's result locations. */
static uint32_t win_rpc_guest_copy_dispatch_arguments(xxemul_windows *process, uint64_t parameters, uint64_t *allocation)
{
    enum { ARGUMENT_LIMIT = 64, VT_TYPEMASK = 0xfff, VT_BYREF = 0x4000 };
    const uint8_t width = win_word_size(process->emulator);
    const size_t header_size = 2u * width + 8u, variant_size = width == 8u ? 24u : 16u;
    uint8_t header[24], values[ARGUMENT_LIMIT * 24u], names[ARGUMENT_LIMIT * 4u];
    *allocation = 0u;
    if (!parameters || !win_read(process, parameters, header, header_size)) return 0x80004003u; /* E_POINTER */
    const unsigned count = win_le32(header + 2u * width), named = win_le32(header + 2u * width + 4u);
    if (named > count) return 0x80020005u; /* DISP_E_TYPEMISMATCH */
    if (count > ARGUMENT_LIMIT) return 0x80004001u; /* E_NOTIMPL */
    const uint64_t vector = width == 8u ? win_le64(header) : win_le32(header);
    const uint8_t *named_pointer = header + width;
    const uint64_t named_ids = width == 8u ? win_le64(named_pointer) : win_le32(named_pointer);
    const size_t value_bytes = (size_t)count * variant_size, name_bytes = (size_t)named * 4u;
    if ((count && (!vector || !win_read(process, vector, values, value_bytes))) ||
        (named && (!named_ids || !win_read(process, named_ids, names, name_bytes)))) return 0x80004003u;
    for (unsigned i = 0u; i < count; ++i) {
        const uint8_t *variant = values + i * variant_size;
        const uint16_t type = win_le16(variant), base = type & VT_TYPEMASK;
        const enum win_variant_kind kind = win_variant_kind(type);
        if (kind == WIN_VARIANT_INVALID) return 0x80020008u; /* DISP_E_BADVARTYPE */
        if (kind == WIN_VARIANT_UNSUPPORTED || (type & 0x2000u) || base == 9u || base == 12u || base == 13u || base == 36u)
            return 0x80004001u; /* Nested Automation interfaces need their own apartment transfer. */
        if ((type & VT_BYREF) && !win_memory_span(process, width == 8u ? win_le64(variant + 8u) : win_le32(variant + 8u), 1u))
            return 0x80004003u;
    }
    const uint64_t copy = win_heap_alloc(process, header_size + value_bytes + name_bytes);
    if (!copy) return 0x8007000eu; /* E_OUTOFMEMORY */
    const uint64_t copy_values = count ? copy + header_size : 0u;
    const uint64_t copy_names = named ? copy + header_size + value_bytes : 0u;
    if (width == 8u) {
        win_put64(header, copy_values);
        win_put64(header + width, copy_names);
    } else {
        win_put32(header, (uint32_t)copy_values);
        win_put32(header + width, (uint32_t)copy_names);
    }
    if (!win_write(process, copy, header, header_size) || (count && !win_write(process, copy_values, values, value_bytes)) ||
        (named && !win_write(process, copy_names, names, name_bytes))) {
        win_allocation *entry = win_find_allocation(process, copy);
        if (entry) win_allocation_release(process, entry);
        return 0x80004003u;
    }
    *allocation = copy;
    return 0u;
}
