/* SPDX-License-Identifier: MIT */

/* Native OleAut handles scalar coercion for the emulated Windows locale.
 * These helpers pass copied scalars and host-owned BSTRs to OleAut. */
static xxemul_status win_variant_native_input(xxemul_windows *process, uint64_t address, VARIANT *native, unsigned depth)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t bytes[24];
    if (depth == 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!address || !win_read(process, address, bytes, width == 8u ? 24u : 16u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const VARTYPE type = win_le16(bytes);
    const VARTYPE base = type & VT_TYPEMASK;
    const int by_reference = !!(type & VT_BYREF);
    uint64_t payload = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
    if (type & (VT_ARRAY | VT_VECTOR | VT_RESERVED)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (by_reference && base == VT_VARIANT) return win_variant_native_input(process, payload, native, depth + 1u);
    const enum win_variant_kind kind = win_variant_kind(base);
    if (kind != WIN_VARIANT_SCALAR && kind != WIN_VARIANT_BSTR) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (base == VT_BSTR) {
        if (by_reference && !win_load(process, payload, width, &payload)) return XXEMUL_STATUS_ADDRESS_FAULT;
        BSTR copy = NULL;
        if (payload) {
            uint64_t length;
            if (!win_bstr_byte_length(process, payload, &length)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (length > WIN_MAX_IO) return XXEMUL_STATUS_OUT_OF_MEMORY;
            copy = SysAllocStringByteLen(NULL, (UINT)length);
            if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
            if (length && !win_read(process, payload, copy, (size_t)length)) {
                SysFreeString(copy);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
        }
        V_BSTR(native) = copy;
    } else if (by_reference) {
        if (base == VT_DECIMAL) {
            if (!win_read(process, payload, &V_DECIMAL(native), sizeof(DECIMAL))) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            const uint8_t size = (uint8_t)win_safearray_element_size(base, width);
            uint64_t value;
            if (!size) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (!win_load(process, payload, size, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            memcpy(&V_I8(native), &value, sizeof(value));
        }
    } else {
        /* All admitted inline values have the same first 16 bytes at both widths. */
        memcpy(native, bytes, 16u);
    }
    V_VT(native) = base;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_variant_change_type_native(xxemul_windows *process, const uint64_t *args, uint32_t locale, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const size_t size = width == 8u ? 24u : 16u;
    const VARTYPE target = (VARTYPE)args[3];
    const enum win_variant_kind kind = win_variant_kind(target);
    if ((target & VT_BYREF) || (kind != WIN_VARIANT_SCALAR && kind != WIN_VARIANT_BSTR)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!xxemul_windows_memory_access(process, args[0], size, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;

    VARIANT source = {0}, converted = {0};
    xxemul_status status = win_variant_native_input(process, args[1], &source, 0u);
    if (status != XXEMUL_STATUS_OK) {
        if (status == XXEMUL_STATUS_OUT_OF_MEMORY) {
            *result = 0x8007000eu; /* E_OUTOFMEMORY */
            return XXEMUL_STATUS_OK;
        }
        return status;
    }
    HRESULT converted_status = VariantChangeTypeEx(&converted, &source, locale, (USHORT)args[2], target);
    VariantClear(&source);
    if (FAILED(converted_status)) {
        VariantClear(&converted);
        *result = (uint32_t)converted_status;
        return XXEMUL_STATUS_OK;
    }

    uint8_t bytes[24] = {0};
    uint64_t bstr = 0u;
    if (V_VT(&converted) == VT_BSTR) {
        BSTR string = V_BSTR(&converted);
        if (string) {
            const UINT length = SysStringByteLen(string);
            uint64_t address = length <= WIN_MAX_IO ? win_heap_alloc(process, (uint64_t)length + 6u) : 0u;
            if (!address) {
                VariantClear(&converted);
                *result = 0x8007000eu;
                return XXEMUL_STATUS_OK;
            }
            bstr = address + 4u;
            if (!win_store(process, address, 4u, length) ||
                (length && !win_write(process, bstr, string, length)) || !win_store(process, bstr + length, 2u, 0u)) {
                VariantClear(&converted);
                win_bstr_free(process, bstr);
                return XXEMUL_STATUS_ADDRESS_FAULT;
            }
        }
        win_put16(bytes, VT_BSTR);
        if (width == 8u) win_put64(bytes + 8u, bstr);
        else win_put32(bytes + 8u, (uint32_t)bstr);
    } else memcpy(bytes, &converted, 16u);
    VariantClear(&converted);

    status = win_variant_clear(process, args[0], result);
    if (status == XXEMUL_STATUS_OK && !*result) {
        if (win_write(process, args[0], bytes, size)) return XXEMUL_STATUS_OK;
        status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    win_bstr_free(process, bstr);
    return status;
}
