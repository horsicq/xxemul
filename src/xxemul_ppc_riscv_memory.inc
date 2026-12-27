/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* A host pointer is valid until the run returns to the Linux services.
 * The page table is shared with the other Linux fast paths. */
typedef struct {
    xxemul_linux_process *process;
    xxemul_linux_fast_memory *memory;
} xxemul_linux_integer_view;

static inline int xxemul_linux_integer_begin(xxemul *e, xxemul_linux_integer_view *view)
{
    if (!e->linux_process || e->halted || e->memory_hook || e->step_trace >= 0 || e->debug_traps ||
        e->in_step || e->elf_primary || e->windows || e->dos_mode)
        return 0;
    view->process = e->linux_process;
    view->memory = xxemul_linux_fast_memory_get(view->process);
    return view->memory != NULL;
}

static uint8_t *xxemul_linux_integer_lookup(const xxemul_linux_integer_view *view, uint64_t address, unsigned size, int write)
{
    xxemul_linux_fast_memory *memory = view->memory;
    xxemul_linux_fast_mapping *range = NULL;
    const unsigned offset = (unsigned)address & 4095u;
    const uint64_t page = address - offset;

    for (unsigned i = 0; i < XXEMUL_LINUX_FAST_MAPPINGS; ++i) {
        if (address >= memory->mapping[i].low && address < memory->mapping[i].high) {
            range = &memory->mapping[i];
            break;
        }
    }
    if (range == NULL) {
        range = &memory->mapping[memory->next++ % XXEMUL_LINUX_FAST_MAPPINGS];
        if (!xxemul_linux_fast_range(view->process, address, &range->low, &range->high, &range->data, &range->writable)) {
            range->low = range->high = 0;
            return NULL;
        }
    }
    if (size > range->high - address || (write && !range->writable)) return NULL;
    if (page >= range->low && range->high - page >= 4096u) {
        xxemul_linux_fast_page *entry = &memory->page[(page >> 12u) % XXEMUL_LINUX_FAST_PAGES];
        entry->tag = page;
        entry->data = range->data + (size_t)(page - range->low);
        entry->writable = range->writable;
    }
    return range->data + (size_t)(address - range->low);
}

static inline uint8_t *xxemul_linux_integer_data(const xxemul_linux_integer_view *view, uint64_t address, unsigned size, int write)
{
    const xxemul_linux_fast_page *entry = &view->memory->page[(address >> 12u) % XXEMUL_LINUX_FAST_PAGES];
    const unsigned offset = (unsigned)address & 4095u;
    if (offset > 4096u - size) return NULL;
    if (entry->tag == address - offset)
        return write && !entry->writable ? NULL : entry->data + offset;
    return xxemul_linux_integer_lookup(view, address, size, write);
}

typedef struct {
    uint64_t tag;
    const uint8_t *data;
} xxemul_linux_integer_code;

/* The general fetch is restricted to the flat region even for mmap-backed
 * code. Remember a whole code page only if it lies within that region. */
static const uint8_t *xxemul_linux_integer_code_lookup(const xxemul *e, const xxemul_linux_integer_view *view,
                                                       xxemul_linux_integer_code *code, uint64_t pc, unsigned size)
{
    const uint64_t offset = pc - e->region_address, page = pc & ~UINT64_C(4095);
    const uint64_t page_offset = page - e->region_address;
    if (offset >= e->region_size || size > e->region_size - offset) return NULL;
    if (page_offset < e->region_size && e->region_size - page_offset >= 4096u) {
        const uint8_t *base = xxemul_linux_integer_data(view, page, 4096u, 0);
        if (base != NULL) {
            code->tag = page;
            code->data = base;
            return base + (unsigned)(pc - page);
        }
    }
    return xxemul_linux_integer_data(view, pc, size, 0);
}

static inline const uint8_t *xxemul_linux_integer_fetch(const xxemul *e, const xxemul_linux_integer_view *view,
                                                        xxemul_linux_integer_code *code, uint64_t pc, unsigned size)
{
    const unsigned offset = (unsigned)pc & 4095u;
    if (offset > 4096u - size) return NULL;
    if (pc - offset == code->tag) return code->data + offset;
    return xxemul_linux_integer_code_lookup(e, view, code, pc, size);
}

/* Keep the fixed-size transfers visible to the compiler, including the
 * unaligned host pointers of guest-aligned addresses. */
static inline uint16_t xxemul_integer_swap16(uint16_t value)
{
    return (uint16_t)(value << 8 | value >> 8);
}

static inline uint32_t xxemul_integer_swap32(uint32_t value)
{
    return value << 24 | (value & 0xff00u) << 8 | (value >> 8 & 0xff00u) | value >> 24;
}

static inline uint64_t xxemul_integer_swap64(uint64_t value)
{
    return (uint64_t)xxemul_integer_swap32((uint32_t)value) << 32 | xxemul_integer_swap32((uint32_t)(value >> 32));
}

static inline uint32_t xxemul_integer_word(const uint8_t *p, int little)
{
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return little == XXEMUL_LITTLE_ENDIAN_HOST ? value : xxemul_integer_swap32(value);
}

static inline uint64_t xxemul_integer_load(const uint8_t *p, unsigned size, int little)
{
    switch (size) {
        case 1: return *p;
        case 2: {
            uint16_t value;
            memcpy(&value, p, sizeof(value));
            return little == XXEMUL_LITTLE_ENDIAN_HOST ? value : xxemul_integer_swap16(value);
        }
        case 4: return xxemul_integer_word(p, little);
        default: {
            uint64_t value;
            memcpy(&value, p, sizeof(value));
            return little == XXEMUL_LITTLE_ENDIAN_HOST ? value : xxemul_integer_swap64(value);
        }
    }
}

static inline void xxemul_integer_store(uint8_t *p, unsigned size, uint64_t value, int little)
{
    switch (size) {
        case 1: *p = (uint8_t)value; break;
        case 2: {
            uint16_t half = (uint16_t)value;
            if (little != XXEMUL_LITTLE_ENDIAN_HOST) half = xxemul_integer_swap16(half);
            memcpy(p, &half, sizeof(half));
            break;
        }
        case 4: {
            uint32_t word = (uint32_t)value;
            if (little != XXEMUL_LITTLE_ENDIAN_HOST) word = xxemul_integer_swap32(word);
            memcpy(p, &word, sizeof(word));
            break;
        }
        default:
            if (little != XXEMUL_LITTLE_ENDIAN_HOST) value = xxemul_integer_swap64(value);
            memcpy(p, &value, sizeof(value));
            break;
    }
}

/* These are the per-step bookkeeping changes that also apply to a batch. */
static inline void xxemul_linux_integer_end(xxemul *e)
{
    e->windows_native_policy_locked = 1u;
    e->x86_rep_partial = 0;
    e->x86_fetching = 0;
}
