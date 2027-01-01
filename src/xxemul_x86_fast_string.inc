/* SPDX-License-Identifier: MIT */

/* Move or fill a checked span. MOVS reads an entire element before storing
 * it. In the direction that clobbers a later source element, keep that order. */
static void xxemul_x86_fast_repeat(uint8_t *target, const uint8_t *source, uint64_t value, uint64_t count, uint8_t size, int down)
{
    const size_t bytes = (size_t)count * size;
    size_t at;

    if (count == 1u) {
        xxemul_x86_fast_store(target, source != NULL ? xxemul_x86_fast_load(source, size) : value, size);
    } else if (source == NULL) {
        uint64_t pattern = value & xxemul_mask_for_size(size);
        if (size == 1u) {
            memset(target, (int)pattern, bytes);
            return;
        }
        if (size == 2u) pattern |= pattern << 16u;
        if (size < 8u) pattern |= pattern << 32u;
        for (at = 0u; at + 8u <= bytes; at += 8u) xxemul_x86_fast_store(target + at, pattern, 8u);
        for (; at < bytes; at += size) xxemul_x86_fast_store(target + at, value, size);
    } else {
        const uintptr_t distance = down ? (uintptr_t)source - (uintptr_t)target : (uintptr_t)target - (uintptr_t)source;
        if (distance == 0u || distance >= bytes) {
            memmove(target, source, bytes);
        } else if (down) {
            for (at = bytes; at != 0u; at -= size) xxemul_x86_fast_store(target + at - size, xxemul_x86_fast_load(source + at - size, size), size);
        } else {
            for (at = 0u; at < bytes; at += size) xxemul_x86_fast_store(target + at, xxemul_x86_fast_load(source + at, size), size);
        }
    }
}

#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_OS2 || XXEMUL_ENABLE_DARWIN
/* One ordinary host span. Check all pages before a store so the interpreter
 * can replay from the original state if a later element might fault. */
static uint8_t *xxemul_x86_fast_string_span(const xxemul *emulator, void *memory_view, uint64_t address, size_t bytes, int writing)
{
    const uint64_t offset = address - emulator->region_address;
    (void)memory_view;
    (void)writing;
#if XXEMUL_ENABLE_ELF
    if (emulator->linux_process != NULL) {
        const xxemul_linux_fast_mapping *range = xxemul_x86_fast_linux_range(memory_view, address);
        /* File-backed shared stores and a transfer between mappings may have side effects. */
        if (range == NULL || bytes > range->high - address || (writing && !range->writable)) return NULL;
        return range->data + (size_t)(address - range->low);
    }
#endif
    if (bytes > emulator->region_size || offset > emulator->region_size - bytes) return NULL;
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows != NULL) {
        const xxemul_x86_flat_view *view = memory_view;
        const uint64_t shared = XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS;
        const uint32_t allowed = writing ? 0x44u : 0xfeu;
        size_t at = (size_t)(offset >> 12u);
        const size_t last = (size_t)((offset + bytes - 1u) >> 12u);
        if (address < shared + XXEMUL_WINDOWS_KUSER_SHARED_SIZE && (address >= shared || bytes > shared - address)) return NULL;
        do {
            const xxemul_windows_page *page = &view->windows.pages[at];
            const uint32_t protect = page->protect & 0x1ffu;
            if (page->state != 0x1000u || !(protect & allowed) || (protect & (protect - 1u))) return NULL;
        } while (at++ < last);
    }
#endif
    return emulator->region_data + (size_t)offset;
}

static uint8_t *xxemul_x86_fast_string_operand(const xxemul *emulator, void *view, uint64_t offset, uint64_t mask, uint8_t segment,
                                               size_t bytes, uint8_t size, int down, int writing)
{
    const size_t distance = bytes - size;
    uint64_t address = offset, linear_mask = UINT64_MAX;

    /* A wrap after the last element is fine. A wrapped element address in
     * the middle of the slice would need more than one span. */
    if (down) {
        if (offset < distance) return NULL;
        address -= distance;
    } else if (distance > mask - offset) return NULL;
    if (segment == XXEMUL_X86_FS || segment == XXEMUL_X86_GS) {
        uint64_t base = 0u;
        (void)xxemul_x86_get_segment_base(emulator, segment, &base);
        if (emulator->linux_process != NULL && mask == UINT32_MAX) linear_mask = UINT32_MAX;
        address = (address + base) & linear_mask;
    }
    if (bytes - 1u > linear_mask - address) return NULL;
    return xxemul_x86_fast_string_span(emulator, view, address, bytes, writing);
}

/* The first differing element, counting in the direction of CMPS. */
static size_t xxemul_x86_fast_string_mismatch(const uint8_t *source, const uint8_t *target, size_t count, uint8_t size, int down)
{
    const size_t chunk = 128u / size;
    size_t matched = 0u;

    while (matched < count) {
        size_t remaining = count - matched;
        if (remaining > chunk) remaining = chunk;
        const size_t at = (down ? count - matched - remaining : matched) * size;
        if (memcmp(source + at, target + at, remaining * size) != 0) {
            /* The first different chunk holds at most 128 bytes. */
            while (remaining > 1u) {
                const size_t half = remaining / 2u;
                const size_t part = (down ? count - matched - half : matched) * size;
                if (memcmp(source + part, target + part, half * size) != 0) remaining = half;
                else {
                    matched += half;
                    remaining -= half;
                }
            }
            return matched + 1u;
        }
        matched += remaining;
    }
    return count;
}

static size_t xxemul_x86_fast_string_compare(const uint8_t *source, const uint8_t *target, size_t count, uint8_t size,
                                             uint64_t accumulator, uint8_t condition, int down)
{
    const int repeat_equal = condition == XXEMUL_STRING_REPE;
    if (count == 1u) return count;
    if (source != NULL && repeat_equal) return xxemul_x86_fast_string_mismatch(source, target, count, size, down);
    if (source == NULL && !down && size == 1u && !repeat_equal) {
        const uint8_t *found = memchr(target, (int)accumulator, count);
        return found != NULL ? (size_t)(found - target) + 1u : count;
    }
    for (size_t used = 1u; used < count; ++used) {
        const size_t at = (down ? count - used : used - 1u) * size;
        const uint64_t left = source != NULL ? xxemul_x86_fast_load(source + at, size) : accumulator;
        if ((left == xxemul_x86_fast_load(target + at, size)) != repeat_equal) return used;
    }
    return count;
}

enum { XXEMUL_STRING_RETIRED = 1u, XXEMUL_STRING_PROGRESS = 2u, XXEMUL_STRING_RESUME = 4u, XXEMUL_STRING_MODIFIED = 8u };

/* A zero result leaves the instruction to step. The other results retire one slice. */
static XXEMUL_FAST_OUT_OF_LINE unsigned xxemul_x86_fast_flat_string(xxemul *emulator, void *view, const xxemul_x86_fast_operation *fast, xxemul_x86_pending_flags *pending,
                                            uint64_t mask, const uint8_t *code, size_t code_size)
{
    uint64_t *const gpr = emulator->x86.gpr;
    const uint64_t opcode = fast->immediate;
    const uint8_t size = fast->size;
    const int repeated = fast->condition != XXEMUL_STRING_ONCE;
    const int down = (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u;
    const int has_source = opcode == XXEMUL_STRING_MOVS || opcode == XXEMUL_STRING_LODS || opcode == XXEMUL_STRING_CMPS;
    const int writes = opcode == XXEMUL_STRING_MOVS || opcode == XXEMUL_STRING_STOS;
    const uint64_t count = repeated ? gpr[XXEMUL_X86_RCX] & mask : 1u;
    const size_t iterations = (size_t)(count > UINT64_C(65536) ? UINT64_C(65536) : count);
    const size_t bytes = iterations * size;
    const uint64_t element_mask = xxemul_mask_for_size(size);
    const uint64_t accumulator = gpr[XXEMUL_X86_RAX] & element_mask;
    uint8_t *source = NULL, *target = NULL;
    size_t used = iterations;
    uint64_t step;
    int continues = 1;
    unsigned retired = XXEMUL_STRING_RETIRED;

    if (count == 0u) return retired;
    if (has_source) {
        source = xxemul_x86_fast_string_operand(emulator, view, gpr[XXEMUL_X86_RSI] & mask, mask, fast->segment, bytes, size, down, 0);
        if (source == NULL) return 0;
    }
    if (opcode != XXEMUL_STRING_LODS) {
        target = xxemul_x86_fast_string_operand(emulator, view, gpr[XXEMUL_X86_RDI] & mask, mask, XXEMUL_X86_ES, bytes, size, down, writes);
        if (target == NULL) return 0;
    }

    if (writes) {
        xxemul_x86_fast_repeat(target, source, accumulator, iterations, size, down);
        if ((uintptr_t)target - (uintptr_t)code < code_size || (uintptr_t)code - (uintptr_t)target < bytes)
            retired |= XXEMUL_STRING_MODIFIED;
    } else if (opcode == XXEMUL_STRING_LODS) {
        const uint64_t value = xxemul_x86_fast_load(source + (down ? 0u : bytes - size), size);
        const uint64_t preserve = (size == 4u && mask == UINT64_MAX) ? 0u : ~element_mask;
        gpr[XXEMUL_X86_RAX] = (gpr[XXEMUL_X86_RAX] & preserve) | value;
    } else {
        size_t at;
        used = xxemul_x86_fast_string_compare(source, target, iterations, size, accumulator, fast->condition, down);
        at = (down ? iterations - used : used - 1u) * size;
        pending->left = source != NULL ? xxemul_x86_fast_load(source + at, size) : accumulator;
        pending->right = xxemul_x86_fast_load(target + at, size);
        pending->result = (pending->left - pending->right) & element_mask;
        pending->size = size;
        pending->kind = XXEMUL_PENDING_SUB;
        continues = (pending->result == 0u) == (fast->condition == XXEMUL_STRING_REPE);
    }

    step = (uint64_t)used * size;
    if (down) step = UINT64_C(0) - step;
    if (has_source) gpr[XXEMUL_X86_RSI] = (gpr[XXEMUL_X86_RSI] & ~mask) | ((gpr[XXEMUL_X86_RSI] + step) & mask);
    if (target != NULL) gpr[XXEMUL_X86_RDI] = (gpr[XXEMUL_X86_RDI] & ~mask) | ((gpr[XXEMUL_X86_RDI] + step) & mask);
    if (!repeated) return retired;
    gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~mask) | (count - used);
    if (continues && count > used && used == iterations) retired |= XXEMUL_STRING_RESUME;
    return retired | XXEMUL_STRING_PROGRESS;
}
#endif
