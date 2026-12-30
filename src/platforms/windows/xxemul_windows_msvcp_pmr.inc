enum {
    WIN_PMR_DEFAULT = 0u, WIN_PMR_NULL_OBJECT = 1u,
    WIN_PMR_ALIGNED_OBJECT = 2u, WIN_PMR_UNALIGNED_OBJECT = 3u,
    WIN_PMR_NULL_VTABLE = 4u, WIN_PMR_HEAP_VTABLE = 8u, WIN_PMR_DATA_WORDS = 12u
};

static const char *win_pmr_base_module(const char *module)
{
    return win_equal(module, "msvcp140_1d.dll") ? "msvcp140d.dll" : "msvcp140.dll";
}

static uint64_t win_pmr_resources(xxemul_windows *process, const win_api *api, uint8_t width)
{
    const char *base_name = win_pmr_base_module(api->module);
    const win_module *base = win_find_module(process, base_name, 1);
    if (!base || base->real) return 0u;
    /* Keep the objects and the override in the existing guest C++ data
     * page, where an export table rebuild preserves their addresses. */
    const uint64_t data = base->base + WIN_MSVCP_DATA_RVA + WIN_MSVCP_DATA_SIZE - 128u;
    uint64_t initialized = 0u;
    if (!win_load(process, data + WIN_PMR_NULL_OBJECT * width, width, &initialized)) return 0u;
    if (initialized) return data;

    uint8_t bytes[WIN_PMR_DATA_WORDS * 8u] = {0};
    const uint64_t destroy = win_resolve(process, api->module, "__xxemul_pmr_destroy");
    const uint64_t allocate = win_resolve(process, api->module, "__xxemul_pmr_allocate");
    const uint64_t null_allocate = win_resolve(process, api->module, "__xxemul_pmr_null_allocate");
    const uint64_t deallocate = win_resolve(process, api->module, "__xxemul_pmr_deallocate");
    const uint64_t null_deallocate = win_resolve(process, api->module, "__xxemul_pmr_null_deallocate");
    const uint64_t equal = win_resolve(process, api->module, "__xxemul_pmr_equal");
    if (!destroy || !allocate || !null_allocate || !deallocate || !null_deallocate || !equal) return 0u;
    const uint64_t words[WIN_PMR_DATA_WORDS] = {
        0u, data + WIN_PMR_NULL_VTABLE * width,
        data + WIN_PMR_HEAP_VTABLE * width, data + WIN_PMR_HEAP_VTABLE * width,
        destroy, null_allocate, null_deallocate, equal,
        destroy, allocate, deallocate, equal
    };
    for (size_t i = 0u; i < WIN_PMR_DATA_WORDS; ++i) {
        if (width == 8u) win_put64(bytes + i * width, words[i]);
        else win_put32(bytes + i * width, (uint32_t)words[i]);
    }
    return win_write(process, data, bytes, WIN_PMR_DATA_WORDS * width) ? data : 0u;
}

static uint64_t win_pmr_allocate(xxemul_windows *process, uint64_t size, uint64_t alignment)
{
    if (!alignment || (alignment & (alignment - 1u))) return 0u;
    /* The guest heap supplies 16-byte alignment. Keep the actual block
     * address in guest memory for allocations with a stronger requirement. */
    if (alignment <= 16u) return win_heap_alloc(process, size);
    const uint8_t width = win_word_size(process->emulator);
    if (!size) size = 1u;
    if (size > UINT64_MAX - alignment - width) return 0u;
    const uint64_t block = win_heap_alloc(process, size + alignment + width - 1u);
    if (!block) return 0u;
    const uint64_t aligned = (block + width + alignment - 1u) & ~(alignment - 1u);
    if (!win_store(process, aligned - width, width, block)) {
        win_allocation *entry = win_find_allocation(process, block);
        if (entry) win_allocation_release(process, entry);
        return 0u;
    }
    return aligned;
}

static xxemul_status win_pmr_call(xxemul_windows *process, const win_api *api,
                                const win_pmr_export *entry, const uint64_t *arg, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const unsigned member_arg = api->abi_x86_32 ? 0u : 1u;
    if (entry->member) {
        const uint64_t object = member_arg ? arg[0] : (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX];
        if (entry->operation == WIN_PMR_EQUAL) *result = (uint64_t)(object == arg[member_arg]);
        else if (entry->operation == WIN_PMR_DESTROY) *result = object;
        else if (entry->operation == WIN_PMR_DEALLOCATE && arg[member_arg]) {
            uint64_t block = arg[member_arg];
            if (arg[member_arg + 2u] > 16u &&
                !win_load(process, block - width, width, &block)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_allocation *allocation = win_find_allocation(process, block);
            if (allocation) win_allocation_release(process, allocation);
        }
        return XXEMUL_STATUS_OK;
    }

    const uint64_t data = win_pmr_resources(process, api, width);
    if (!data) return XXEMUL_STATUS_ADDRESS_FAULT;
    const int unaligned = entry->operation == WIN_PMR_NEW_UNALIGNED || entry->operation == WIN_PMR_GET_UNALIGNED ||
                          entry->operation == WIN_PMR_SET_UNALIGNED;
    const unsigned object = entry->operation == WIN_PMR_NULL ? WIN_PMR_NULL_OBJECT :
                            unaligned ? WIN_PMR_UNALIGNED_OBJECT : WIN_PMR_ALIGNED_OBJECT;
    *result = data + object * width;
    if (entry->operation >= WIN_PMR_GET_ALIGNED && entry->operation <= WIN_PMR_SET_UNALIGNED) {
        uint64_t previous = 0u;
        if (!win_load(process, data + WIN_PMR_DEFAULT * width, width, &previous))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        if ((entry->operation == WIN_PMR_SET_ALIGNED || entry->operation == WIN_PMR_SET_UNALIGNED) &&
            !win_store(process, data + WIN_PMR_DEFAULT * width, width, arg[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (previous) *result = previous;
    }
    return XXEMUL_STATUS_OK;
}
