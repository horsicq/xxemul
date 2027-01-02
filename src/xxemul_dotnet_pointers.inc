/* SPDX-License-Identifier: MIT */

/* CIL native integers are guest addresses. Only ranges established by a
 * live frame are addressable. Slot-backed ranges alias the actual managed
 * values, so changes through either view are visible through the other. */
static xxemul_status net_pointer_allocate(xxemul_dotnet_vm *vm, size_t length, int storage, net_pointer_range **out)
{
    net_frame *frame = vm->frame, *parent;
    net_pointer_range *range;
    uint64_t base = 0x10000;
    size_t bytes = sizeof(*range);
    for (parent = frame; parent; parent = parent->caller) {
        if (parent->ranges) {
            base = (parent->ranges->base + parent->ranges->length + 15) & ~UINT64_C(15);
            break;
        }
    }
    if (length > SIZE_MAX - bytes || base > net_native_mask(vm, UINT64_MAX) - 16 ||
        length > net_native_mask(vm, UINT64_MAX) - 16 - base)
        return net_frame_limit(vm, "CIL native address space exhausted");
    if (storage) bytes += length;
    if (bytes > vm->config.max_frame_bytes - vm->frame_bytes)
        return net_frame_limit(vm, "CIL pointer storage exceeds frame budget");
    range = calloc(1, bytes);
    if (!range) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    range->next = frame->ranges;
    range->length = length;
    range->base = base;
    frame->ranges = range;
    frame->bytes += bytes;
    vm->frame_bytes += bytes;
    *out = range;
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_localloc(xxemul_dotnet_vm *vm, net_frame *frame)
{
    xxemul_dotnet_value size;
    net_pointer_range *range;
    xxemul_status status = net_pop(vm, frame, &size);
    if (status != XXEMUL_STATUS_OK) return status;
    if (frame->count || (size.kind != XXEMUL_DOTNET_VALUE_NATIVE && size.kind != XXEMUL_DOTNET_VALUE_I4))
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "localloc requires a single native size");
    if (!size.bits) return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, 0));
    if (size.bits > SIZE_MAX) return net_frame_limit(vm, "localloc exceeds frame budget");
    status = net_pointer_allocate(vm, (size_t)size.bits, 1, &range);
    if (status != XXEMUL_STATUS_OK) return status;
    return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, range->base));
}

static unsigned net_pointer_width(const xxemul_dotnet_vm *vm, uint8_t element)
{
    switch (element) {
        case 2: case 4: case 5: return 1;
        case 3: case 6: case 7: return 2;
        case 8: case 9: case 12: return 4;
        case 10: case 11: case 13: return 8;
        case 15: case 24: case 25: return vm->pointer_size;
        default: return 0;
    }
}

static xxemul_status net_pointer_convert(xxemul_dotnet_vm *vm, xxemul_dotnet_value input, xxemul_dotnet_value *out)
{
    net_frame *frame;
    net_pointer_range *range;
    net_object *object = NULL;
    xxemul_dotnet_value *slots = NULL;
    const xxemul_dotnet_type *type = NULL;
    size_t length, offset = 0;
    unsigned width = 0;
    xxemul_status status;
    *out = net_value(XXEMUL_DOTNET_VALUE_NATIVE, 0);
    if (!input.bits) return XXEMUL_STATUS_OK;
    if (input.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        /* Framework compilers add RuntimeHelpers.OffsetToStringData to
         * this virtual object address. Include space for the final NUL. */
        size_t header = vm->pointer_size + 4;
        object = net_object_at(vm, input.bits);
        if (!object || object->kind != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (object->text.units > (SIZE_MAX - header) / 2 - 1) return net_frame_limit(vm, "pinned string too long");
        length = header + 2 * (object->text.units + 1);
    } else {
        const net_heap_slot *heap;
        slots = net_managed_slot(vm, input, &type);
        if (!slots) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "invalid managed pointer source");
        width = net_pointer_width(vm, type->element_type);
        if (!width) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "pointer to %s", type->name);
        length = width;
        heap = net_find_heap_slot(vm, (uintptr_t)slots);
        if (heap) object = heap->owner;
        if (object && object->kind == 2) {
            if (object->length > SIZE_MAX / width) return net_frame_limit(vm, "pinned array too long");
            offset = (size_t)(slots - object->elements) * width;
            slots = object->elements;
            type = &object->element_type;
            length = object->length * width;
        }
    }
    for (frame = vm->frame; frame; frame = frame->caller)
        for (range = frame->ranges; range; range = range->next)
            if (range->owner == object && range->slots == slots) {
                out->bits = range->base + offset;
                return XXEMUL_STATUS_OK;
            }
    status = net_pointer_allocate(vm, length, !slots, &range);
    if (status != XXEMUL_STATUS_OK) return status;
    range->slots = slots;
    range->type = type;
    range->width = width;
    range->owner = object;
    if (!slots) {
        utf16_reader reader = {(const unsigned char *)object->string, 0, object->length, 0};
        size_t i, at = vm->pointer_size + 4;
        uint16_t unit;
        for (i = 0; i < object->text.units; ++i) {
            if (utf16_next(&reader, &unit) != 1) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid pinned string");
            range->data[at++] = (uint8_t)unit;
            range->data[at++] = (uint8_t)(unit >> 8);
        }
    }
    out->bits = range->base + offset;
    return XXEMUL_STATUS_OK;
}

/* The VM stores singles as rounded doubles and small integers as I4.
 * Convert one slot at a time to the little-endian guest representation. */
static uint64_t net_pointer_bits(xxemul_dotnet_value value, int single)
{
    if (single) {
        uint32_t bits;
        float number = (float)net_double(value.bits);
        memcpy(&bits, &number, sizeof(bits));
        return bits;
    }
    return value.bits;
}

static uint64_t net_pointer_single(uint32_t bits)
{
    float number;
    memcpy(&number, &bits, sizeof(number));
    return net_double_bits(number);
}

static xxemul_status net_pointer_indirect(xxemul_dotnet_vm *vm, uint32_t opcode,
                                          uint64_t address, xxemul_dotnet_value *value)
{
    net_frame *parent;
    net_pointer_range *range = NULL;
    unsigned width, i;
    size_t offset;
    int store = opcode >= 0x51;
    xxemul_dotnet_value_kind kind = XXEMUL_DOTNET_VALUE_I4;
    uint64_t bits = 0;
    switch (opcode) {
        case 0x46: case 0x47: case 0x52: width = 1; break;
        case 0x48: case 0x49: case 0x53: width = 2; break;
        case 0x4a: case 0x4b: case 0x54: width = 4; break;
        case 0x4c: case 0x55: width = 8; kind = XXEMUL_DOTNET_VALUE_I8; break;
        case 0x4d: case 0xdf: width = vm->pointer_size; kind = XXEMUL_DOTNET_VALUE_NATIVE; break;
        case 0x4e: case 0x56: width = 4; kind = XXEMUL_DOTNET_VALUE_F; break;
        case 0x4f: case 0x57: width = 8; kind = XXEMUL_DOTNET_VALUE_F; break;
        default: return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "native pointer to managed object");
    }
    if (!address) return net_managed_fail(vm, "System.NullReferenceException");
    for (parent = vm->frame; parent && !range; parent = parent->caller)
        for (range = parent->ranges; range; range = range->next)
            if (address >= range->base && width <= range->length && address - range->base <= range->length - width) break;
    if (!range) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "pointer outside a live CIL range");
    offset = (size_t)(address - range->base);
    if (range->owner && !range->slots && (store || offset < vm->pointer_size + 4u))
        return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "invalid access to pinned string");
    if (store) {
        if (net_public_kind(value->kind) != kind) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid pointer store kind");
        bits = net_pointer_bits(*value, opcode == 0x56);
    }
    if (!range->slots) {
        for (i = 0; i < width; ++i) {
            if (store) range->data[offset + i] = (uint8_t)(bits >> (i * 8));
            else bits |= (uint64_t)range->data[offset + i] << (i * 8);
        }
    } else {
        unsigned unit = range->width;
        int single = range->type->element_type == 12;
        i = 0;
        while (i < width) {
            xxemul_dotnet_value *slot = range->slots + offset / unit;
            unsigned byte = (unsigned)(offset % unit);
            uint64_t raw = net_pointer_bits(*slot, single);
            while (byte < unit && i < width) {
                if (store) raw = (raw & ~(UINT64_C(255) << (byte * 8))) | (((bits >> (i * 8)) & 255) << (byte * 8));
                else bits |= ((raw >> (byte * 8)) & 255) << (i * 8);
                ++byte;
                ++offset;
                ++i;
            }
            if (store) {
                if (single) raw = net_pointer_single((uint32_t)raw);
                else if (unit < 4) raw = net_coerce_i4(range->type->element_type, (uint32_t)raw);
                slot->bits = raw;
            }
        }
    }
    if (store) return XXEMUL_STATUS_OK;
    if (opcode == 0x46) bits = (uint32_t)(int32_t)(int8_t)bits;
    if (opcode == 0x48) bits = (uint32_t)(int32_t)(int16_t)bits;
    if (opcode == 0x4e) {
        bits = net_pointer_single((uint32_t)bits);
        if (vm->pointer_size == 8) kind = NET_VALUE_F32;
    }
    *value = net_value(kind, bits);
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_pointer_receiver(xxemul_dotnet_vm *vm, uint8_t primitive, xxemul_dotnet_value *value)
{
    static const uint8_t loads[] = {
        0, 0, 0x47, 0x49, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4c, 0x4e, 0x4f
    };
    unsigned opcode = primitive == 24 || primitive == 25 ? 0x4d :
                      primitive < sizeof(loads) ? loads[primitive] : 0;
    if (!opcode) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return net_pointer_indirect(vm, opcode, value->bits, value);
}

static unsigned net_native_width(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type)
{
    return net_pointer_width(vm, type->element_type == 17 ? xxemul_dotnet_vm_enum_kind(vm, type->name) : type->element_type);
}
/* The bytes behind an argument of a native function: an array, a reference or a pointer to numbers. A call without
 * bytes sets *size to what there is from that address on, 0 if the address is not known. */
xxemul_status xxemul_dotnet_vm_native_bytes(xxemul_dotnet_vm *vm, xxemul_dotnet_value argument, uint8_t *bytes, size_t *size, int write)
{
    xxemul_dotnet_value *slots = NULL;
    const xxemul_dotnet_type *type = NULL;
    size_t offset = 0, length = 0, i;
    unsigned width = 0;
    int single;
    if (argument.kind == XXEMUL_DOTNET_VALUE_NATIVE) {
        net_frame *frame;
        net_pointer_range *range = NULL;
        for (frame = vm->frame; frame && !range; frame = frame->caller)
            for (range = frame->ranges; range; range = range->next)
                if (argument.bits >= range->base && argument.bits - range->base < range->length) break;
        if (!range) {
            *size = 0;
            return bytes ? XXEMUL_STATUS_ADDRESS_FAULT : XXEMUL_STATUS_OK;
        }
        offset = (size_t)(argument.bits - range->base);
        length = range->length;
        if (!range->slots) {
            if (!bytes) *size = length - offset;
            else if (*size > length - offset) return XXEMUL_STATUS_ADDRESS_FAULT;
            else if (!write) memcpy(bytes, range->data + offset, *size);
            else if (!range->owner) memcpy(range->data + offset, bytes, *size);
            return XXEMUL_STATUS_OK;
        }
        slots = range->slots;
        type = range->type;
        width = range->width;
    } else {
        net_object *object = NULL;
        if (argument.kind == XXEMUL_DOTNET_VALUE_OBJECT) object = net_object_at(vm, argument.bits);
        else {
            const net_heap_slot *heap;
            slots = net_managed_slot(vm, argument, &type);
            if (!slots) return XXEMUL_STATUS_ADDRESS_FAULT;
            heap = net_find_heap_slot(vm, (uintptr_t)slots);
            if (heap && heap->owner && heap->owner->kind == 2) object = heap->owner;
            width = net_native_width(vm, type);
            length = width;
        }
        if (object) {
            if (object->kind != 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            type = &object->element_type;
            width = net_native_width(vm, type);
            if (!width || object->length > SIZE_MAX / width) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (slots) offset = (size_t)(slots - object->elements) * width;
            slots = object->elements;
            length = object->length * width;
        }
        if (!width) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (!bytes) {
        *size = length - offset;
        return XXEMUL_STATUS_OK;
    }
    if (*size > length - offset) return XXEMUL_STATUS_ADDRESS_FAULT;
    single = type->element_type == 12;
    for (i = 0; i < *size;) {
        xxemul_dotnet_value *slot = slots + (offset + i) / width;
        unsigned byte = (unsigned)((offset + i) % width);
        uint64_t raw = net_pointer_bits(*slot, single);
        for (; byte < width && i < *size; ++byte, ++i) {
            if (write) raw = (raw & ~(UINT64_C(255) << (byte * 8))) | (uint64_t)bytes[i] << (byte * 8);
            else bytes[i] = (uint8_t)(raw >> (byte * 8));
        }
        if (!write) continue;
        if (single) raw = net_pointer_single((uint32_t)raw);
        else if (width < 4)
            raw = net_coerce_i4(type->element_type == 17 ? xxemul_dotnet_vm_enum_kind(vm, type->name) : type->element_type, (uint32_t)raw);
        slot->bits = raw;
    }
    return XXEMUL_STATUS_OK;
}
