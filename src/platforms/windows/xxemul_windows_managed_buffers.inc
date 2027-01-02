/* SPDX-License-Identifier: MIT */

/* Temporary allocations belong to the guest heap. Only their guest
 * addresses enter the native calling convention. A synchronous P/Invoke
 * cannot re-enter this VM while we borrow the StringBuilder storage. */
typedef struct win_managed_buffer {
    uint64_t address;
    size_t bytes, capacity, *length;
    uint16_t *builder;
    const xxemul_dotnet_class *layout;
    int numbers; /* An array, a reference or a pointer to numbers; 2: to a Boolean, which has four bytes outside. */
} win_managed_buffer;

static uint8_t *win_managed_bytes(xxemul_windows *process, const win_managed_buffer *buffer, int write)
{
    if (!win_memory_flat_span(process, buffer->address, buffer->bytes) ||
        !xxemul_windows_memory_access(process, buffer->address, buffer->bytes, write, 1)) return NULL;
    return process->emulator->region_data + (size_t)(buffer->address - process->emulator->region_address);
}

static xxemul_status win_managed_text(xxemul_windows *process, xxemul_dotnet_vm *vm,
                                      win_managed_buffer *buffer, uint32_t reference, int builder, int wide)
{
    size_t length, i, unit_size = wide ? 2u : 1u;
    utf16_reader reader = {0};
    uint8_t *bytes;
    if (!reference) return XXEMUL_STATUS_OK;
    if (builder) {
        if (!xxemul_dotnet_bcl_builder_buffer(vm, reference, &buffer->builder, &buffer->length, &buffer->capacity))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        length = *buffer->length;
    } else {
        reader.text = (const unsigned char *)xxemul_dotnet_vm_get_string(vm, reference, &reader.size);
        if (!reader.text) return XXEMUL_STATUS_INVALID_ARGUMENT;
        length = buffer->capacity = xxemul_dotnet_vm_string_units(vm, reference, NULL);
    }
    if (length > buffer->capacity || buffer->capacity >= SIZE_MAX / unit_size) return XXEMUL_STATUS_LIMIT_REACHED;
    buffer->bytes = (buffer->capacity + 1u) * unit_size;
    buffer->address = win_heap_alloc(process, buffer->bytes);
    if (!buffer->address) return XXEMUL_STATUS_OUT_OF_MEMORY;
    bytes = win_managed_bytes(process, buffer, 1);
    if (!bytes) return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(bytes, 0, buffer->bytes);
    for (i = 0; i < length; ++i) {
        uint16_t unit;
        int substituted = 0;
        if (builder) unit = buffer->builder[i];
        else if (utf16_next(&reader, &unit) != 1) return XXEMUL_STATUS_DECODE_ERROR;
        if (wide) {
            bytes[2 * i] = (uint8_t)unit;
            bytes[2 * i + 1] = (uint8_t)(unit >> 8);
        } else bytes[i] = win_cp1252_byte(unit, '?', &substituted);
    }
    return XXEMUL_STATUS_OK;
}

static void win_managed_builder_result(win_managed_buffer *buffer, const uint8_t *bytes, int wide)
{
    size_t i;
    for (i = 0; i < buffer->capacity; ++i) {
        uint16_t unit = wide ? xxemul_dotnet_u16(bytes + 2 * i) : bytes[i];
        if (!unit) break;
        if (!wide && unit >= 0x80 && unit < 0xa0) unit = win_cp1252_upper[unit - 0x80];
        buffer->builder[i] = unit;
    }
    *buffer->length = i;
}

/* First compute and validate a sequential layout, then pack or unpack the
 * same fields. Respect ClassLayout packing and skip static fields. */
static xxemul_status win_managed_structure(xxemul_dotnet_vm *vm, win_managed_buffer *buffer,
                                          xxemul_dotnet_value argument, unsigned word, uint8_t *bytes, int unpack)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_class *type = buffer->layout;
    unsigned pack = type->layout_pack ? type->layout_pack : 8u, alignment = 1u;
    size_t offset = 0;
    uint32_t rid;
    if (!type->is_value_type || type->is_generic || (type->flags & 0x18u) != 8u || (pack & (pack - 1u)) || pack > 128u)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (rid = type->field_begin; rid < type->field_end; ++rid) {
        const xxemul_dotnet_field *field = program->fields + rid - 1u;
        uint8_t kind = field->type.element_type;
        unsigned width, align;
        if (field->flags & 0x10u) continue;
        if (field->type.token || (field->flags & 0x1000u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        switch (kind) {
            case 4: case 5: width = 1; break;
            case 6: case 7: width = 2; break;
            case 2: case 8: case 9: width = 4; break;
            case 10: case 11: width = 8; break;
            case 24: case 25: width = word; break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        align = width < pack ? width : pack;
        if (alignment < align) alignment = align;
        offset = (offset + align - 1u) & ~(size_t)(align - 1u);
        if (bytes) {
            unsigned i;
            xxemul_dotnet_value item = xxemul_dotnet_vm_default_value(vm, &field->type);
            xxemul_status status;
            if (offset > buffer->bytes || width > buffer->bytes - offset) return XXEMUL_STATUS_INVALID_IMAGE;
            if (unpack) {
                for (i = 0; i < width; ++i) item.bits |= (uint64_t)bytes[offset + i] << (8 * i);
                if (kind == 2) item.bits = !!item.bits;
                status = xxemul_dotnet_vm_write_field(vm, NULL, rid - 1u, argument, item);
            } else {
                status = xxemul_dotnet_vm_read_field(vm, rid - 1u, argument, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                for (i = 0; i < width; ++i) bytes[offset + i] = (uint8_t)(item.bits >> (8 * i));
            }
            if (status != XXEMUL_STATUS_OK) return status;
        }
        offset += width;
    }
    if (!offset) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    offset = (offset + alignment - 1u) & ~(size_t)(alignment - 1u);
    buffer->bytes = offset < type->layout_size ? type->layout_size : offset;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_managed_numbers(xxemul_windows *process, xxemul_dotnet_vm *vm, win_managed_buffer *buffer,
                                         const xxemul_dotnet_type *type, xxemul_dotnet_value argument, int wide)
{
    const xxemul_dotnet_type *item = type->argument_count == 1 ? type->arguments : NULL;
    size_t size = 0;
    uint8_t *bytes;
    xxemul_status status;
    if (type->element_type != 15 && item && ((item->element_type == 3 && !wide) || (item->element_type == 2 && type->element_type == 29)))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_dotnet_vm_native_bytes(vm, argument, NULL, &size, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!size && type->element_type == 15) {
        buffer->address = 0;
        return XXEMUL_STATUS_OK;
    }
    buffer->numbers = type->element_type == 16 && item && item->element_type == 2 ? 2 : 1;
    buffer->bytes = size;
    buffer->capacity = buffer->numbers == 2 ? 4 : size ? size : 1;
    buffer->address = win_heap_alloc(process, buffer->capacity);
    if (!buffer->address) return XXEMUL_STATUS_OUT_OF_MEMORY;
    size = buffer->bytes;
    buffer->bytes = buffer->capacity;
    bytes = win_managed_bytes(process, buffer, 1);
    buffer->bytes = size;
    if (!bytes) return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(bytes, 0, buffer->capacity);
    if (buffer->numbers == 2) buffer->bytes = size = 1;
    return size ? xxemul_dotnet_vm_native_bytes(vm, argument, bytes, &size, 0) : XXEMUL_STATUS_OK;
}
/* The element type of a number outside, 0 for something else. */
static uint8_t win_managed_number(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type)
{
    uint8_t kind;
    if (type->element_type == 15) return 0x18;
    if (!type->token) return type->element_type;
    kind = xxemul_dotnet_vm_enum_kind(vm, type->name);
    if (!kind && (!strcmp(type->name, "System.IntPtr") || !strcmp(type->name, "System.UIntPtr"))) kind = 0x18;
    return kind;
}

static xxemul_status win_managed_native(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method,
                                        const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *value,
                                        uint32_t *last_error, uint64_t *remaining_budget)
{
    const xxemul_dotnet_method *definition = (const xxemul_dotnet_method *)method;
    xxemul_windows *process = context;
    xxemul_dotnet_method_info mapped = *method;
    xxemul_dotnet_pinvoke_info binding = *method->pinvoke;
    win_managed_buffer buffers[16] = {0};
    xxemul_dotnet_value native[16];
    uint8_t types[16];
    size_t i;
    unsigned word = win_word_size(process->emulator);
    int wide = !!(binding.flags & 4u); /* CharSet.Unicode and CharSet.Auto */
    xxemul_status status = XXEMUL_STATUS_OK;
    if (binding.supported)
        return win_managed_scalar(context, vm, method, arguments, count, value, last_error, remaining_budget);
    if (!definition->windows_marshalling || count > 16u || count != binding.parameter_count)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < count; ++i) {
        const xxemul_dotnet_type *type = definition->signature.parameters + i;
        win_managed_buffer *buffer = buffers + i;
        native[i] = arguments[i];
        types[i] = binding.parameter_types[i];
        if (type->element_type == 14 || type->element_type == 18) {
            status = win_managed_text(process, vm, buffer, (uint32_t)arguments[i].bits, type->element_type == 18, wide);
            if (status != XXEMUL_STATUS_OK) goto done;
        } else if (type->element_type == 15 || type->element_type == 29 ||
                   (type->element_type == 16 && type->argument_count == 1 && win_managed_number(vm, type->arguments))) {
            if (!arguments[i].bits) native[i].bits = 0;
            else {
                status = win_managed_numbers(process, vm, buffer, type, arguments[i], wide);
                if (status != XXEMUL_STATUS_OK) goto done;
            }
            types[i] = 0x18;
            native[i].kind = XXEMUL_DOTNET_VALUE_NATIVE;
            if (buffer->address) native[i].bits = buffer->address;
            continue;
        } else if (type->token && win_managed_number(vm, type)) {
            types[i] = win_managed_number(vm, type);
            continue;
        } else if (type->element_type == 16 || type->element_type == 17) {
            if (((type->element_type == 16 ? type->arguments : type)->token >> 24) != 2) {
                status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                goto done;
            }
            uint8_t *bytes;
            int byref = type->element_type == 16;
            if (byref) type = type->arguments;
            buffer->layout = xxemul_dotnet_vm_get_program(vm)->types + (type->token & 0xffffffu) - 1u;
            status = win_managed_structure(vm, buffer, arguments[i], word, NULL, 0);
            if (status != XXEMUL_STATUS_OK) goto done;
            buffer->address = win_heap_alloc(process, buffer->bytes);
            if (!buffer->address) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
            bytes = win_managed_bytes(process, buffer, 1);
            if (!bytes) { status = XXEMUL_STATUS_ADDRESS_FAULT; goto done; }
            memset(bytes, 0, buffer->bytes);
            status = win_managed_structure(vm, buffer, arguments[i], word, bytes, 0);
            if (status != XXEMUL_STATUS_OK) goto done;
            if (!byref) {
                size_t n = buffer->bytes, j;
                if (n <= 8 && (word == 4 || !(n & (n - 1)))) {
                    types[i] = n <= 4 ? 9 : 11;
                    native[i].kind = n <= 4 ? XXEMUL_DOTNET_VALUE_I4 : XXEMUL_DOTNET_VALUE_I8;
                    native[i].bits = 0;
                    for (j = 0; j < n; ++j) native[i].bits |= (uint64_t)bytes[j] << (8 * j);
                    continue;
                }
                if (word == 4) { status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; goto done; }
            }
        } else continue;
        types[i] = 0x18;
        native[i].kind = XXEMUL_DOTNET_VALUE_NATIVE;
        native[i].bits = buffer->address;
    }
    mapped.pinvoke = &binding;
    binding.supported = 1;
    binding.parameter_types = types;
    if (binding.return_type == 15 || definition->signature.return_type.token) {
        binding.return_type = win_managed_number(vm, &definition->signature.return_type);
        if (!binding.return_type) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            goto done;
        }
    }
    status = win_managed_scalar(context, vm, &mapped, native, count, value, last_error, remaining_budget);
    if (status != XXEMUL_STATUS_OK) goto done;
    for (i = 0; i < count; ++i) {
        win_managed_buffer *buffer = buffers + i;
        uint8_t *bytes;
        if (buffer->numbers) {
            size_t size = buffer->bytes;
            uint8_t flag;
            if (!size) continue;
            bytes = win_managed_bytes(process, buffer, 0);
            if (!bytes) { status = XXEMUL_STATUS_ADDRESS_FAULT; goto done; }
            if (buffer->numbers == 2) {
                flag = xxemul_dotnet_u32(bytes) != 0;
                bytes = &flag;
            }
            status = xxemul_dotnet_vm_native_bytes(vm, arguments[i], bytes, &size, 1);
            if (status != XXEMUL_STATUS_OK) goto done;
            continue;
        }
        if (!buffer->builder && !(buffer->layout && definition->signature.parameters[i].element_type == 16)) continue;
        bytes = win_managed_bytes(process, buffer, 0);
        if (!bytes) { status = XXEMUL_STATUS_ADDRESS_FAULT; goto done; }
        if (buffer->builder) win_managed_builder_result(buffer, bytes, wide);
        else {
            status = win_managed_structure(vm, buffer, arguments[i], word, bytes, 1);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
    }
done:
    for (i = 0; i < count; ++i) {
        if (buffers[i].address) {
            win_allocation *allocation = win_find_allocation(process, buffers[i].address);
            if (allocation) win_allocation_release(process, allocation);
        }
    }
    return status;
}
