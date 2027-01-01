/* _aligned_malloc and its relatives. The 16 bytes before the block hold its
 * size and the address of the underlying allocation. */

static xxemul_status win_crt_aligned_failed(xxemul_windows *process, uint64_t *result, uint32_t error)
{
    *result = 0u;
    return win_crt_errno(process, error);
}

static xxemul_status win_crt_aligned_alloc(xxemul_windows *process, const char *module, unsigned call,
                                           const uint64_t *arg, uint64_t *result)
{
    const uint64_t word = win_word_size(process->emulator), top = word == 8u ? UINT64_MAX : UINT32_MAX;
    const uint64_t old = call & WIN_ALIGNED_RESIZE ? *arg++ : 0u;
    const uint64_t count = call & WIN_ALIGNED_COUNTED ? *arg++ & top : 1u;
    uint64_t size = *arg++ & top, align = *arg++ & top;
    const uint64_t offset = call & WIN_ALIGNED_OFFSET ? *arg & top : 0u;
    uint64_t old_raw = 0u, old_size = 0u, raw, address;
    win_allocation *previous = NULL;
    /* The C library takes the largest request as the limit of a product. */
    if (count && (call & WIN_ALIGNED_COUNTED) && (top - 31u) / count < size) return win_crt_aligned_failed(process, result, 12u);
    size *= count;
    if (old) {
        if (!win_load(process, old - 8u, 8u, &old_raw) || !win_load(process, old - 16u, 8u, &old_size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        previous = win_find_allocation(process, old_raw);
        if (!previous) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!size) {
            win_allocation_release(process, previous);
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
    }
    *result = 0u;
    if (!align || (align & (align - 1u)) || (offset && offset >= size)) return win_crt_invalid_errno(process, module, 22u);
    /* Windows keeps one pointer before the block, rounded for the offset. */
    const uint64_t least = align > word ? align : word, windows = ((0u - offset) & (word - 1u)) + least - 1u + word;
    if (windows > top - size) return win_crt_aligned_failed(process, result, 12u);
    if (align < 16u) align = 16u;
    const uint64_t shift = offset & (align - 1u), extra = align + 16u + shift;
    if (size > top - 31u || extra > top - 31u - size) return win_crt_aligned_failed(process, result, 12u);
    raw = win_heap_alloc(process, size + extra);
    if (!raw) return win_crt_aligned_failed(process, result, 12u);
    address = ((raw + 16u + shift + (align - 1u)) & ~(align - 1u)) - shift;
    if (!win_store(process, address - 8u, 8u, raw) || !win_store(process, address - 16u, 8u, size)) {
        win_allocation_release(process, win_find_allocation(process, raw));
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (old) {
        if (!win_guest_move(process, address, old, old_size < size ? old_size : size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_allocation_release(process, win_find_allocation(process, old_raw));
    }
    if ((call & WIN_ALIGNED_COUNTED) && size > old_size) {
        const xxemul_status status = win_crt_fill(process, address + old_size, 0u, size - old_size);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    *result = address;
    return XXEMUL_STATUS_OK;
}
