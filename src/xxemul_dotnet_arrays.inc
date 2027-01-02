/* Copyright (c) 2027 hors<horsicq@gmail.com> */
/* Arrays made from a Type, and the bytes of arrays of numbers (System.Buffer). */

xxemul_status xxemul_dotnet_vm_create_array(xxemul_dotnet_vm *vm, const char *element, unsigned rank, const int32_t *lengths, const int32_t *lowers,
                                            uint32_t *reference)
{
    net_array_dimension dimensions[NET_ARRAY_MAX_RANK];
    const size_t bytes = strlen(element);
    uint64_t total = 1;
    unsigned i;
    char *name;
    xxemul_status status;
    if (rank == 1 && !lowers[0]) return xxemul_dotnet_vm_new_array(vm, element, (size_t)lengths[0], reference);
    if (!rank || rank > NET_ARRAY_MAX_RANK) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (i = 0; i < rank; ++i) {
        dimensions[i] = (net_array_dimension){lowers[i], (uint32_t)lengths[i]};
        total *= (uint32_t)lengths[i];
        if (total > INT32_MAX) return XXEMUL_STATUS_LIMIT_REACHED;
    }
    name = (char *)malloc(bytes + rank + 2);
    if (!name) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(name, element, bytes);
    name[bytes] = '[';
    memset(name + bytes + 1, rank == 1 ? '*' : ',', rank);
    memcpy(name + bytes + (rank == 1 ? 2 : rank), "]", 2);
    status = net_create_array(vm, name, bytes, (size_t)total, dimensions, rank, reference);
    free(name);
    return status;
}

/* The size of an item, 0 for an array of another type than numbers, bool and char. */
unsigned xxemul_dotnet_vm_array_item_size(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    static const uint8_t widths[] = {0, 0, 1, 2, 1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
    const net_object *array = net_object_at(vm, reference);
    unsigned element;
    if (!array || !net_is_array(array)) return 0;
    element = array->element_type.element_type;
    if (element == 24 || element == 25) return vm->program->pointer_size;
    return element < sizeof(widths) ? widths[element] : 0;
}
static uint64_t net_item_bits(const net_object *array, size_t index)
{
    uint64_t bits = array->elements[index].bits;
    if (array->element_type.element_type == 12) {
        double number;
        float packed;
        uint32_t raw;
        memcpy(&number, &bits, sizeof(number));
        packed = (float)number;
        memcpy(&raw, &packed, sizeof(raw));
        return raw;
    }
    return bits;
}
static void net_set_item_bits(net_object *array, size_t index, uint64_t bits)
{
    unsigned element = array->element_type.element_type;
    if (element == 12) {
        uint32_t packed = (uint32_t)bits;
        float number;
        memcpy(&number, &packed, sizeof(number));
        bits = net_double_bits(number);
    } else if (element <= 9) bits = net_coerce_i4(element, (uint32_t)bits);
    array->elements[index].bits = bits;
}
/* The offsets and the count are bytes inside the arrays: the caller checks them. */
xxemul_status xxemul_dotnet_vm_copy_bytes(xxemul_dotnet_vm *vm, uint32_t source, size_t from, uint32_t target, size_t to, size_t count)
{
    const unsigned width = xxemul_dotnet_vm_array_item_size(vm, source), size = xxemul_dotnet_vm_array_item_size(vm, target);
    const net_object *a = net_object_at(vm, source);
    net_object *b = net_object_at(vm, target);
    uint8_t *bytes;
    size_t i;
    if (!width || !size) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!count) return XXEMUL_STATUS_OK;
    bytes = (uint8_t *)malloc(count);
    if (!bytes) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (i = 0; i < count;) {
        size_t skip = (from + i) % width;
        uint64_t bits = net_item_bits(a, (from + i) / width) >> skip * 8;
        for (; skip < width && i < count; ++skip, ++i, bits >>= 8) bytes[i] = (uint8_t)bits;
    }
    for (i = 0; i < count;) {
        size_t index = (to + i) / size, skip = (to + i) % size;
        uint64_t bits = skip || count - i < size ? net_item_bits(b, index) : 0;
        for (; skip < size && i < count; ++skip, ++i) bits = (bits & ~(UINT64_C(0xff) << skip * 8)) | (uint64_t)bytes[i] << skip * 8;
        net_set_item_bits(b, index, bits);
    }
    free(bytes);
    return XXEMUL_STATUS_OK;
}
