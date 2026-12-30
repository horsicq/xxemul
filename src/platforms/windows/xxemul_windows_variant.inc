/* SPDX-License-Identifier: MIT */

enum win_variant_kind { WIN_VARIANT_INVALID, WIN_VARIANT_SCALAR, WIN_VARIANT_BSTR, WIN_VARIANT_UNSUPPORTED };

static int win_variant_interface_type(uint16_t type)
{
    return type == 9u || type == 13u; /* VT_DISPATCH or VT_UNKNOWN */
}

static int win_variant_owned_array(uint16_t type)
{
    return (type & 0x6000u) == 0x2000u;
}

static enum win_variant_kind win_variant_kind(uint16_t type)
{
    const uint16_t base = type & 0xfffu;
    int scalar = (base >= 2u && base <= 7u) || base == 10u || base == 11u || base == 14u || (base >= 16u && base <= 23u);
    int reference = base == 8u || base == 9u || base == 12u || base == 13u || base == 36u;
    if (type & 0x9000u) return WIN_VARIANT_INVALID;
    if (type & 0x6000u) {
        if (!scalar && !reference) return WIN_VARIANT_INVALID;
        return type & 0x4000u ? WIN_VARIANT_SCALAR : WIN_VARIANT_UNSUPPORTED; /* BYREF does not retain or own its target. */
    }
    if (base <= 1u || scalar) return WIN_VARIANT_SCALAR;
    if (base == 8u) return WIN_VARIANT_BSTR;
    if (reference && base != 12u) return WIN_VARIANT_UNSUPPORTED;
    return WIN_VARIANT_INVALID;
}

static void win_bstr_free(xxemul_windows *process, uint64_t bstr)
{
    win_allocation *allocation = bstr >= 4u ? win_find_allocation(process, bstr - 4u) : NULL;
    if (allocation) win_allocation_release(process, allocation);
}

static xxemul_status win_variant_clear(xxemul_windows *process, uint64_t address, uint64_t *result)
{
    uint8_t bytes[24];
    uint8_t width = win_word_size(process->emulator);
    uint64_t bstr = 0u;
    if (!address) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, address, bytes, width == 8u ? 24u : 16u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t type = win_le16(bytes);
    enum win_variant_kind kind = win_variant_kind(type);
    if (kind == WIN_VARIANT_UNSUPPORTED) {
        uint64_t array = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
        if (type & 0x2000u) {
            if (array && !win_safearray_owned(process, array)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (!xxemul_windows_memory_access(process, address, 2u, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
            xxemul_status status = win_safearray_destroy(process, array, result);
            if (status != XXEMUL_STATUS_OK || *result) return status;
        } else if (!win_variant_interface_type(type) || array) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (kind == WIN_VARIANT_INVALID) {
        *result = 0x80020008u; /* DISP_E_BADVARTYPE */
        return XXEMUL_STATUS_OK;
    }
    if (kind == WIN_VARIANT_BSTR) bstr = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
    if (!win_store(process, address, 2u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_bstr_free(process, bstr);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_variant_bstr_copy(xxemul_windows *process, uint64_t source, uint64_t *copy)
{
    uint64_t length;
    *copy = 0u;
    if (!source) return XXEMUL_STATUS_OK;
    if (!win_bstr_byte_length(process, source, &length)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (length > WIN_MAX_IO) return XXEMUL_STATUS_OUT_OF_MEMORY;
    uint64_t allocation = win_heap_alloc(process, length + 6u);
    if (!allocation) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!win_store(process, allocation, 4u, length) || !win_store(process, allocation + 4u + length, 2u, 0u)) {
        win_bstr_free(process, allocation + 4u);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    xxemul_status status = win_crt_copy(process, allocation + 4u, source, length);
    if (status != XXEMUL_STATUS_OK) {
        win_bstr_free(process, allocation + 4u);
        return status;
    }
    *copy = allocation + 4u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_variant_copy_value(xxemul_windows *process, uint64_t destination, uint64_t source, uint64_t *result,
                                            int copy_array)
{
    uint8_t bytes[24];
    uint8_t width = win_word_size(process->emulator);
    size_t size = width == 8u ? 24u : 16u;
    uint64_t copied_bstr = 0u, copied_array = 0u;
    if (!source || !destination) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, source, bytes, size) ||
        !xxemul_windows_memory_access(process, destination, size, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t type = win_le16(bytes);
    enum win_variant_kind kind = win_variant_kind(type);
    if (kind == WIN_VARIANT_INVALID) {
        *result = 0x80020008u; /* DISP_E_BADVARTYPE */
        return XXEMUL_STATUS_OK;
    }
    if (source == destination) return XXEMUL_STATUS_OK;
    uint64_t payload = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
    if (kind == WIN_VARIANT_UNSUPPORTED) {
        if (copy_array && win_variant_owned_array(type)) {
            if (payload && !win_safearray_owned(process, payload)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            xxemul_status status = win_safearray_clone(process, payload, (uint16_t)(type & 0xfffu), &copied_array, result);
            if (status != XXEMUL_STATUS_OK || *result) return status;
            if (width == 8u) win_put64(bytes + 8u, copied_array);
            else win_put32(bytes + 8u, (uint32_t)copied_array);
        } else if (!win_variant_interface_type(type) || payload) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (kind == WIN_VARIANT_BSTR) {
        xxemul_status status = win_variant_bstr_copy(process, payload, &copied_bstr);
        if (status == XXEMUL_STATUS_OUT_OF_MEMORY) {
            *result = 0x8007000eu; /* E_OUTOFMEMORY */
            return XXEMUL_STATUS_OK;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (width == 8u) win_put64(bytes + 8u, copied_bstr);
        else win_put32(bytes + 8u, (uint32_t)copied_bstr);
    }
    xxemul_status status = win_variant_clear(process, destination, result);
    if (status == XXEMUL_STATUS_OK && !*result) {
        if (win_write(process, destination, bytes, size)) return XXEMUL_STATUS_OK;
        status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    win_bstr_free(process, copied_bstr);
    uint64_t ignored = 0u;
    (void)win_safearray_destroy(process, copied_array, &ignored);
    return status;
}

static xxemul_status win_variant_copy(xxemul_windows *process, uint64_t destination, uint64_t source, uint64_t *result)
{
    return win_variant_copy_value(process, destination, source, result, 1);
}

static xxemul_status win_variant_change_type_portable(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t bytes[24];
    uint8_t width = win_word_size(process->emulator);
    size_t size = width == 8u ? 24u : 16u;
    uint16_t target = (uint16_t)args[3];
    uint64_t value = 0u, bstr = 0u;
    if (!args[0] || !args[1]) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if ((uint16_t)args[2]) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (target & 0x9000u) {
        *result = 0x80020008u; /* DISP_E_BADVARTYPE */
        return XXEMUL_STATUS_OK;
    }
    if (target & 0x6000u) {
        *result = 0x80020005u; /* DISP_E_TYPEMISMATCH */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, args[1], bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t type = win_le16(bytes);
    if (type == target) return win_variant_copy(process, args[0], args[1], result);
    if ((type == 1u && (target == 3u || target == 8u || target == 11u)) ||
        (type == 10u && (target == 8u || target == 11u))) {
        *result = 0x80020005u; /* DISP_E_TYPEMISMATCH */
        return XXEMUL_STATUS_OK;
    }
    uint16_t base = type & (uint16_t)~0x4000u;
    if (target != 3u && target != 8u && target != 11u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (base == 2u || base == 18u || base == 3u || base == 19u || (target == 8u && base == 11u)) {
        uint8_t source_width = base == 3u || base == 19u ? 4u : 2u;
        if (type & 0x4000u) {
            uint64_t pointer = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
            if (!pointer || !win_load(process, pointer, source_width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else value = source_width == 2u ? win_le16(bytes + 8u) : win_le32(bytes + 8u);
        if (base == 2u) value = (uint32_t)(int32_t)(int16_t)value; /* VT_I2 sign extension. */
    } else if (type != 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!xxemul_windows_memory_access(process, args[0], size, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (target == 8u) {
        char text[16] = {0};
        if (base == 11u) (void)snprintf(text, sizeof(text), "%d", (int)(int16_t)value);
        else if (base == 2u || base == 3u) (void)snprintf(text, sizeof(text), "%ld", (long)(int32_t)value);
        else if (base) (void)snprintf(text, sizeof(text), "%lu", (unsigned long)(uint32_t)value);
        size_t length = strlen(text);
        uint64_t allocation = win_heap_alloc(process, length * 2u + 6u);
        if (!allocation) {
            *result = 0x8007000eu; /* E_OUTOFMEMORY */
            return XXEMUL_STATUS_OK;
        }
        bstr = allocation + 4u;
        if (!win_store(process, allocation, 4u, length * 2u) || !win_write_wide(process, bstr, text, length + 1u)) {
            win_bstr_free(process, bstr);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    xxemul_status status = win_variant_clear(process, args[0], result);
    if (status != XXEMUL_STATUS_OK || *result) {
        win_bstr_free(process, bstr);
        return status;
    }
    memset(bytes, 0, size);
    win_put16(bytes, target);
    if (target == 11u) win_put16(bytes + 8u, value ? UINT16_MAX : 0u); /* VARIANT_TRUE equals -1. */
    else if (target == 8u && width == 8u) win_put64(bytes + 8u, bstr);
    else win_put32(bytes + 8u, (uint32_t)(target == 8u ? bstr : value)); /* UI4-to-I4 retains all 32 bits. */
    if (win_write(process, args[0], bytes, size)) return XXEMUL_STATUS_OK;
    win_bstr_free(process, bstr);
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

#if defined(_WIN32)
#include "xxemul_windows_variant_scalar.inc"
#endif

static xxemul_status win_variant_change_type(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    xxemul_status status = win_variant_change_type_portable(process, args, result);
#if defined(_WIN32)
    if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return win_variant_change_type_native(process, args, WIN_DEFAULT_LANGID, result);
#endif
    return status;
}

static xxemul_status win_variant_change_type_ex(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const uint64_t compact[] = {args[0], args[1], args[3], args[4]};
#if defined(_WIN32)
    if (compact[0] && compact[1]) {
        uint32_t locale = (uint32_t)args[2];
        if (locale == LOCALE_USER_DEFAULT || locale == LOCALE_SYSTEM_DEFAULT) locale = WIN_DEFAULT_LANGID;
        xxemul_status status = win_variant_change_type_native(process, compact, locale, result);
        if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
    }
#endif
    return win_variant_change_type_portable(process, compact, result);
}

static xxemul_status win_disp_get_param(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    uint8_t bytes[24];
    uint8_t width = win_word_size(process->emulator);
    size_t size = width == 8u ? 24u : 16u;
    const uint32_t position = (uint32_t)args[1];
    if (!args[0]) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, args[0], bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t values = width == 8u ? win_le64(bytes) : win_le32(bytes);
    uint64_t names = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 4u);
    uint32_t count = win_le32(bytes + 2u * width), named = win_le32(bytes + 2u * width + 4u);
    if (named > count || count > WIN_MAX_IO / size || (named && !names)) {
        *result = 0x80070057u;
        return XXEMUL_STATUS_OK;
    }

    uint32_t index;
    for (index = 0u; index < named; ++index) {
        uint64_t id;
        if (names > UINT64_MAX - index * 4u || !win_load(process, names + index * 4u, 4u, &id))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        if ((uint32_t)id == position) break;
    }
    if (index == named) {
        if (position >= count - named) {
            *result = 0x80020004u; /* DISP_E_PARAMNOTFOUND */
            return XXEMUL_STATUS_OK;
        }
        index = count - position - 1u;
    }
    if (values > UINT64_MAX - index * size) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint64_t coerce[] = {args[3], values ? values + index * size : 0u, 0u, args[2]};
    xxemul_status status = win_variant_change_type(process, coerce, result);
    if (status == XXEMUL_STATUS_OK && *result && args[4] && !win_store(process, args[4], 4u, index))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return status;
}

static xxemul_status win_variant_copy_indirect(xxemul_windows *process, uint64_t destination, uint64_t source, uint64_t *result)
{
    uint8_t bytes[24];
    uint8_t width = win_word_size(process->emulator);
    size_t size = width == 8u ? 24u : 16u;
    uint64_t copied_bstr = 0u;
    if (!source || !destination) {
        *result = 0x80070057u; /* E_INVALIDARG */
        return XXEMUL_STATUS_OK;
    }
    if (!win_read(process, source, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint16_t type = win_le16(bytes);
    if (type == 0x400cu) { /* VT_BYREF | VT_VARIANT: unwrap one VARIANT argument. */
        source = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
        if (!source || !win_read(process, source, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        type = win_le16(bytes);
        if (type == 0x400cu) {
            *result = 0x80070057u;
            return XXEMUL_STATUS_OK;
        }
    }
    if (!(type & 0x4000u)) return win_variant_copy(process, destination, source, result);
    if (type & 0x2000u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    uint16_t base = type & (uint16_t)~0x4000u;
    uint32_t element_size = base == 14u ? 16u : win_safearray_element_size(base, width);
    if (!element_size) {
        if (base == 9u || base == 13u || base == 36u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *result = 0x80020008u; /* DISP_E_BADVARTYPE */
        return XXEMUL_STATUS_OK;
    }
    uint64_t pointer = width == 8u ? win_le64(bytes + 8u) : win_le32(bytes + 8u);
    if (!pointer || !xxemul_windows_memory_access(process, destination, size, 1u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(bytes, 0, size);
    if (base == 8u) {
        uint64_t bstr;
        if (!win_load(process, pointer, width, &bstr)) return XXEMUL_STATUS_ADDRESS_FAULT;
        xxemul_status status = win_variant_bstr_copy(process, bstr, &copied_bstr);
        if (status == XXEMUL_STATUS_OUT_OF_MEMORY) {
            *result = 0x8007000eu; /* E_OUTOFMEMORY */
            return XXEMUL_STATUS_OK;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (width == 8u) win_put64(bytes + 8u, copied_bstr);
        else win_put32(bytes + 8u, (uint32_t)copied_bstr);
    } else if (!win_read(process, pointer, base == 14u ? bytes : bytes + 8u, element_size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_put16(bytes, base);
    xxemul_status status = win_variant_clear(process, destination, result);
    if (status != XXEMUL_STATUS_OK || *result) {
        win_bstr_free(process, copied_bstr);
        return status;
    }
    if (!win_write(process, destination, bytes, size)) {
        win_bstr_free(process, copied_bstr);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}
