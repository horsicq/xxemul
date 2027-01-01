/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Fast path for ordinary A64 instructions of Windows, Linux and macOS guests,
 * included by xxemul_arm.c. Common instructions are decoded once per block.
 * The run stops before any instruction that needs xxemul_step(). */
#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN
typedef struct xxemul_arm64_view {
    uintptr_t block_start;
    unsigned block_length;
    int flat; /* macOS, host-driven libraries: one region without permissions */
    int paged; /* Windows: pages with protections */
#if XXEMUL_ENABLE_WINDOWS
    xxemul_windows_fast_view windows;
#endif
#if XXEMUL_ENABLE_ELF
    xxemul_linux_process *linux_process;
    struct xxemul_arm64_range {
        uint64_t low, high;
        uint8_t *data;
        int writable;
    } range[4]; /* the mappings used last: image, stack, heap */
    unsigned hot;
    unsigned next;
#endif
} xxemul_arm64_view;

#if XXEMUL_ENABLE_ELF
static inline const struct xxemul_arm64_range *xxemul_arm64_linux_range(xxemul_arm64_view *view, uint64_t address)
{
    unsigned i;
    struct xxemul_arm64_range *range;

    range = &view->range[view->hot];
    if (address >= range->low && address < range->high) return range;
    for (i = 0u; i < 4u; ++i) {
        if (address >= view->range[i].low && address < view->range[i].high) {
            view->hot = i;
            return &view->range[i];
        }
    }
    view->hot = view->next & 3u;
    range = &view->range[view->next++ & 3u];
    if (xxemul_linux_fast_range(view->linux_process, address, &range->low, &range->high, &range->data, &range->writable)) return range;
    range->low = range->high = 0u;
    return NULL;
}
#endif

#if XXEMUL_ENABLE_WINDOWS
/* Windows guests: the table of pages with their protection. */
static inline uint8_t *xxemul_arm64_page_data(const xxemul *emulator, const xxemul_arm64_view *view, uint64_t address, unsigned size, int writing)
{
    const uint64_t offset = address - emulator->region_address;
    const xxemul_windows_page *page;
    uint32_t protect;

    if (offset >= view->windows.span || (offset & 4095u) + size > 4096u) return NULL;
    page = &view->windows.pages[offset >> 12u];
    protect = page->protect & 0x1ffu; /* bit 8 is PAGE_GUARD */
    if (page->state != 0x1000u || !(protect & (writing ? 0x44u : 0xfeu)) || (protect & (protect - 1u))) return NULL;
    if (address - (XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS - 15u) < (uint64_t)XXEMUL_WINDOWS_KUSER_SHARED_SIZE + 15u) return NULL;
    return emulator->region_data + (size_t)offset;
}
#endif

/* Host address of guest data inside one ordinary page or mapping, or NULL. */
static inline uint8_t *xxemul_arm64_data(const xxemul *emulator, xxemul_arm64_view *view, uint64_t address, unsigned size, int writing)
{
    if (view->flat) {
        const uint64_t offset = address - emulator->region_address;
        return offset < emulator->region_size && size <= emulator->region_size - offset ? emulator->region_data + (size_t)offset : NULL;
    }
#if XXEMUL_ENABLE_ELF
    if (view->linux_process != NULL) {
        const struct xxemul_arm64_range *range = xxemul_arm64_linux_range(view, address);
        if (range == NULL || size > range->high - address || (writing && !range->writable)) return NULL;
        return range->data + (size_t)(address - range->low);
    }
#endif
#if XXEMUL_ENABLE_WINDOWS
    return xxemul_arm64_page_data(emulator, view, address, size, writing);
#else
    (void)emulator;
    return NULL;
#endif
}

static inline uint64_t xxemul_arm64_load(const uint8_t *data, unsigned size)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    switch (size) {
        case 1u: return *data;
        case 2u: { uint16_t value; memcpy(&value, data, 2u); return value; }
        case 4u: { uint32_t value; memcpy(&value, data, 4u); return value; }
        default: { uint64_t value; memcpy(&value, data, 8u); return value; }
    }
#else
    uint64_t value = 0u;
    for (unsigned i = 0u; i < size; ++i) value |= (uint64_t)data[i] << (i * 8u);
    return value;
#endif
}

static inline void xxemul_arm64_store(uint8_t *data, uint64_t value, unsigned size)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    switch (size) {
        case 1u: *data = (uint8_t)value; break;
        case 2u: { const uint16_t half = (uint16_t)value; memcpy(data, &half, 2u); break; }
        case 4u: { const uint32_t word = (uint32_t)value; memcpy(data, &word, 4u); break; }
        default: memcpy(data, &value, 8u); break;
    }
#else
    for (unsigned i = 0u; i < size; ++i) data[i] = (uint8_t)(value >> (i * 8u));
#endif
}

/* Entries retain decoded values and the original bytes, and are used only
 * after checking address, instruction set and bytes. */
enum {
    XXEMUL_ARM_BLOCK_LENGTH = 16, XXEMUL_ARM_BLOCK_SLOTS = 2048,
    XXEMUL_ARM64_BLOCK_BITS = 13, XXEMUL_ARM64_BLOCK_SLOTS = 1u << XXEMUL_ARM64_BLOCK_BITS
};
/* The blocks follow the decoded instructions, on a 16-byte boundary. */
#define XXEMUL_ARM_BLOCKS_OFFSET ((XXEMUL_ARM_DECODE_CACHE_SIZE * sizeof(xxemul_arm_decode_cache_entry) + 15u) & ~(size_t)15u)

typedef struct xxemul_arm_block_op {
    uint64_t immediate; /* also holds the raw word for the original decoder */
    uint8_t kind, d, n, m, aux, size, flags, condition;
} xxemul_arm_block_op;

typedef struct xxemul_arm_block {
    xxemul_arm_block_op op[XXEMUL_ARM_BLOCK_LENGTH];
    uint8_t bytes[4u * XXEMUL_ARM_BLOCK_LENGTH];
    uint64_t key; /* address and instruction set; zero for an unused block */
    unsigned count, length, fetch_offset, uses_fp;
} xxemul_arm_block;

static inline xxemul_arm_block *xxemul_arm_blocks(xxemul *emulator)
{
    xxemul_arm_decode_cache_entry *cache = xxemul_arm_cache(emulator);
    return cache == NULL ? NULL : (xxemul_arm_block *)(void *)((uint8_t *)cache + XXEMUL_ARM_BLOCKS_OFFSET);
}

/* Compare the saved code in chunks without requiring alignment. */
static inline int xxemul_arm_same_block(const xxemul_arm_block *block, const uint8_t *start)
{
    unsigned offset = 0u;
    for (; offset + 8u <= block->length; offset += 8u) {
        uint64_t saved, actual;
        memcpy(&saved, block->bytes + offset, 8u);
        memcpy(&actual, start + offset, 8u);
        if (saved != actual) return 0;
    }
    if (offset + 4u <= block->length) {
        uint32_t saved, actual;
        memcpy(&saved, block->bytes + offset, 4u);
        memcpy(&actual, start + offset, 4u);
        if (saved != actual) return 0;
        offset += 4u;
    }
    if (offset != block->length) {
        uint16_t saved, actual;
        memcpy(&saved, block->bytes + offset, 2u);
        memcpy(&actual, start + offset, 2u);
        return saved == actual;
    }
    return 1;
}

static inline unsigned xxemul_arm64_block_slot(uint64_t pc)
{
    /* Multiplication also mixes the high bits of the shared libraries. */
    return (unsigned)(((pc >> 2u) * UINT64_C(0x9e3779b97f4a7c15)) >> (64u - XXEMUL_ARM64_BLOCK_BITS));
}

static inline unsigned xxemul_arm_block_slot(uint64_t key)
{
    return (unsigned)((key ^ (key >> 7u) ^ (key >> 13u)) & (XXEMUL_ARM_BLOCK_SLOTS - 1u));
}

/* Compare host addresses so alternate guest mappings of the same bytes
 * also end the block. The writing instruction still finishes normally. */
static inline void xxemul_arm_block_written(xxemul_arm64_view *view, const uint8_t *data, unsigned size)
{
    const uintptr_t address = (uintptr_t)data;
    if (address - view->block_start < view->block_length || view->block_start - address < size)
        view->block_length = 0u;
}

/* Register 31 is zero here and the stack pointer in the _sp variants. */
static inline uint64_t xxemul_arm64_x(const xxemul *emulator, unsigned index) { return index == 31u ? UINT64_C(0) : emulator->arm.gpr[index]; }
static inline uint64_t xxemul_arm64_x_sp(const xxemul *emulator, unsigned index) { return index == 31u ? emulator->arm.sp : emulator->arm.gpr[index]; }
static inline void xxemul_arm64_set(xxemul *emulator, unsigned index, uint64_t value)
{
    if (index != 31u) emulator->arm.gpr[index] = value;
}
static inline void xxemul_arm64_set_sp(xxemul *emulator, unsigned index, uint64_t value)
{
    if (index == 31u) emulator->arm.sp = value;
    else emulator->arm.gpr[index] = value;
}

/* Byte offsets name X0-X30 and SP without indexing past the GPR array. */
_Static_assert(offsetof(xxemul_arm_state, sp) <= UINT8_MAX, "A64 register slot must fit");
static inline uint8_t xxemul_arm64_sp_slot(unsigned reg)
{
    return (uint8_t)(reg == 31u ? offsetof(xxemul_arm_state, sp) : offsetof(xxemul_arm_state, gpr) + reg * sizeof(uint64_t));
}

static inline uint64_t xxemul_arm64_slot_get(const xxemul_arm_state *state, unsigned slot)
{
    uint64_t value;
    memcpy(&value, (const uint8_t *)(const void *)state + slot, sizeof(value));
    return value;
}

static inline void xxemul_arm64_slot_set(xxemul_arm_state *state, unsigned slot, uint64_t value)
{
    memcpy((uint8_t *)(void *)state + slot, &value, sizeof(value));
}

static inline uint64_t xxemul_arm64_extend(uint64_t value, unsigned bits)
{
    const uint64_t sign = UINT64_C(1) << (bits - 1u);
    value &= sign | (sign - 1u);
    return (value ^ sign) - sign;
}

static inline uint64_t xxemul_arm64_ones(unsigned bits) { return bits >= 64u ? UINT64_MAX : (UINT64_C(1) << bits) - 1u; }

/* left + right + carry on 32 or 64 bits; SUB passes ~right and 1. */
static inline uint64_t xxemul_arm64_add(xxemul *emulator, uint64_t left, uint64_t right, unsigned carry, int wide, int flags)
{
    const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
    uint64_t result;
    left &= mask;
    right &= mask;
    result = (left + right + carry) & mask;
    if (flags) {
        const unsigned top = wide ? 63u : 31u;
        const int out = result < left || (carry && result == left);
        emulator->arm.pstate = (emulator->arm.pstate & ~(XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z | XXEMUL_ARM_FLAG_C | XXEMUL_ARM_FLAG_V)) |
                               ((result >> top) & 1u ? XXEMUL_ARM_FLAG_N : 0u) | (result == 0u ? XXEMUL_ARM_FLAG_Z : 0u) | (out ? XXEMUL_ARM_FLAG_C : 0u) |
                               ((((left ^ result) & (right ^ result)) >> top) & 1u ? XXEMUL_ARM_FLAG_V : 0u);
    }
    return result;
}

static inline void xxemul_arm64_logic_flags(xxemul *emulator, uint64_t result, int wide)
{
    emulator->arm.pstate = (emulator->arm.pstate & ~(XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z | XXEMUL_ARM_FLAG_C | XXEMUL_ARM_FLAG_V)) |
                           ((result >> (wide ? 63u : 31u)) & 1u ? XXEMUL_ARM_FLAG_N : 0u) | (result == 0u ? XXEMUL_ARM_FLAG_Z : 0u);
}

static inline int xxemul_arm64_condition(uint32_t pstate, unsigned code)
{
    const int n = (pstate & XXEMUL_ARM_FLAG_N) != 0u, z = (pstate & XXEMUL_ARM_FLAG_Z) != 0u, c = (pstate & XXEMUL_ARM_FLAG_C) != 0u, v = (pstate & XXEMUL_ARM_FLAG_V) != 0u;
    int result;
    switch (code >> 1u) {
        case 0u: result = z; break;
        case 1u: result = c; break;
        case 2u: result = n; break;
        case 3u: result = v; break;
        case 4u: result = c && !z; break;
        case 5u: result = n == v; break;
        case 6u: result = n == v && !z; break;
        default: return 1;
    }
    return (code & 1u) ? !result : result;
}

/* Keep the operands of a subtraction for conditions that can use a direct
 * comparison, and settle all of NZCV before handing the machine back. */
typedef struct xxemul_arm_comparison {
    uint64_t left, right;
    unsigned width; /* zero when PSTATE is current */
} xxemul_arm_comparison;

static inline void xxemul_arm_settle_comparison(xxemul *emulator, xxemul_arm_comparison *cmp)
{
    if (cmp->width) {
        (void)xxemul_arm64_add(emulator, cmp->left, ~cmp->right, 1u, cmp->width == 64u, 1);
        cmp->width = 0u;
    }
}

static inline int xxemul_arm_compare_equal(const xxemul *emulator, const xxemul_arm_comparison *cmp)
{
    return cmp->width ? cmp->left == cmp->right : (emulator->arm.pstate & XXEMUL_ARM_FLAG_Z) != 0u;
}

static XXEMUL_ARM_NOINLINE int xxemul_arm_compare_condition(xxemul *emulator, xxemul_arm_comparison *cmp, unsigned code)
{
    if (cmp->width) {
        unsigned result;
        if (code < 2u) return (cmp->left == cmp->right) ^ (int)code;
        switch (code >> 1u) {
            case 1u: result = cmp->left >= cmp->right; break;
            case 4u: result = cmp->left > cmp->right; break;
            case 5u:
            case 6u: {
                const uint64_t sign = UINT64_C(1) << (cmp->width - 1u);
                const uint64_t left = cmp->left ^ sign, right = cmp->right ^ sign;
                result = (code >> 1u) == 5u ? left >= right : left > right;
                break;
            }
            case 7u: return 1;
            default:
                xxemul_arm_settle_comparison(emulator, cmp);
                return xxemul_arm64_condition(emulator->arm.pstate, code);
        }
        return (int)(result ^ (code & 1u));
    }
    return xxemul_arm64_condition(emulator->arm.pstate, code);
}

/* A register operand shifted by a constant or by a register's low bits. */
static inline uint64_t xxemul_arm64_shift(uint64_t value, unsigned kind, unsigned amount, int wide)
{
    if (!wide) value &= UINT32_MAX;
    if (amount == 0u) return value;
    switch (kind) {
        case 0u: value <<= amount; break;
        case 1u: value >>= amount; break;
        case 2u:
            if (!wide) value = xxemul_arm64_extend(value, 32u);
            value = (value >> 63u) != 0u ? ~(~value >> amount) : value >> amount;
            break;
        default: value = (value >> amount) | (value << ((wide ? 64u : 32u) - amount)); break;
    }
    return wide ? value : value & UINT32_MAX;
}

static inline uint64_t xxemul_arm64_extend_register(uint64_t value, unsigned option)
{
    const unsigned bits = 8u << (option & 3u);
    if (bits == 64u) return value;
    return (option & 4u) != 0u ? xxemul_arm64_extend(value, bits) : value & xxemul_arm64_ones(bits);
}

/* The immediate of AND, ORR, EOR and ANDS; 0 when the encoding is reserved. */
static int xxemul_arm64_bitmask(uint32_t word, uint64_t *value)
{
    const unsigned n = (word >> 22u) & 1u, immr = (word >> 16u) & 63u, imms = (word >> 10u) & 63u, code = n << 6u | (~imms & 63u);
    unsigned length = 6u, size, ones, rotation;
    uint64_t element;

    while (length != 0u && !(code >> length)) --length;
    if (length == 0u || (n && !(word >> 31u))) return 0;
    size = 1u << length;
    ones = imms & (size - 1u);
    rotation = immr & (size - 1u);
    if (ones == size - 1u) return 0;
    element = xxemul_arm64_ones(ones + 1u);
    if (rotation != 0u) element = ((element >> rotation) | (element << (size - rotation))) & xxemul_arm64_ones(size);
    for (; size < 64u; size *= 2u) element |= element << size;
    *value = element;
    return 1;
}

/* One data-processing instruction with registers; 0 when it is left to the interpreter. */
static XXEMUL_ARM_NOINLINE int xxemul_arm64_registers(xxemul *emulator, uint32_t word)
{
    const unsigned d = word & 31u, n = (word >> 5u) & 31u, m = (word >> 16u) & 31u;
    const int wide = (word >> 31u) != 0u;
    const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
    uint64_t left, right, result;

    if ((word & UINT32_C(0x1f000000)) == UINT32_C(0x0a000000)) { /* logical */
        const unsigned amount = (word >> 10u) & 63u, operation = (word >> 29u) & 3u;
        if (!wide && amount > 31u) return 0;
        left = xxemul_arm64_x(emulator, n);
        right = xxemul_arm64_shift(xxemul_arm64_x(emulator, m), (word >> 22u) & 3u, amount, wide);
        if ((word >> 21u) & 1u) right = ~right;
        result = (operation == 1u ? left | right : operation == 2u ? left ^ right : left & right) & mask;
        xxemul_arm64_set(emulator, d, result);
        if (operation == 3u) xxemul_arm64_logic_flags(emulator, result, wide);
        return 1;
    }
    if ((word & UINT32_C(0x1f000000)) == UINT32_C(0x0b000000)) { /* add and subtract */
        const int subtract = (word >> 30u) & 1u, flags = (word >> 29u) & 1u;
        const unsigned amount = (word >> 10u) & 63u;
        if ((word >> 21u) & 1u) {
            const unsigned shift = amount & 7u;
            if (((word >> 22u) & 3u) != 0u || shift > 4u) return 0;
            right = xxemul_arm64_extend_register(xxemul_arm64_x(emulator, m), amount >> 3u) << shift;
            result = xxemul_arm64_add(emulator, xxemul_arm64_x_sp(emulator, n), subtract ? ~right : right, (unsigned)subtract, wide, flags);
            if (flags) xxemul_arm64_set(emulator, d, result);
            else xxemul_arm64_set_sp(emulator, d, result);
            return 1;
        }
        if (((word >> 22u) & 3u) == 3u || (!wide && amount > 31u)) return 0;
        right = xxemul_arm64_shift(xxemul_arm64_x(emulator, m), (word >> 22u) & 3u, amount, wide);
        xxemul_arm64_set(emulator, d, xxemul_arm64_add(emulator, xxemul_arm64_x(emulator, n), subtract ? ~right : right, (unsigned)subtract, wide, flags));
        return 1;
    }
    if ((word & UINT32_C(0x1f000000)) == UINT32_C(0x1b000000)) { /* multiply */
        const unsigned a = (word >> 10u) & 31u;
        const int subtract = (word >> 15u) & 1u;
        left = xxemul_arm64_x(emulator, n);
        right = xxemul_arm64_x(emulator, m);
        switch ((word >> 21u) & 0x3ffu) {
            case 0x0d8u:
            case 0x4d8u: break;
            case 0x4d9u:
                left = xxemul_arm64_extend(left, 32u);
                right = xxemul_arm64_extend(right, 32u);
                break;
            case 0x4ddu:
                left &= UINT32_MAX;
                right &= UINT32_MAX;
                break;
            default: return 0;
        }
        result = left * right;
        result = xxemul_arm64_x(emulator, a) + (subtract ? UINT64_C(0) - result : result);
        xxemul_arm64_set(emulator, d, result & mask);
        return 1;
    }
    if ((word & UINT32_C(0x3fe00800)) == UINT32_C(0x1a800000)) { /* conditional select */
        if (xxemul_arm64_condition(emulator->arm.pstate, (word >> 12u) & 15u)) {
            result = xxemul_arm64_x(emulator, n);
        } else {
            result = xxemul_arm64_x(emulator, m);
            if ((word >> 30u) & 1u) result = ~result;
            if ((word >> 10u) & 1u) ++result;
        }
        xxemul_arm64_set(emulator, d, result & mask);
        return 1;
    }
    if ((word & UINT32_C(0x3fe00410)) == UINT32_C(0x3a400000)) { /* conditional compare */
        const int subtract = (word >> 30u) & 1u;
        if (xxemul_arm64_condition(emulator->arm.pstate, (word >> 12u) & 15u)) {
            right = (word >> 11u) & 1u ? m : xxemul_arm64_x(emulator, m);
            (void)xxemul_arm64_add(emulator, xxemul_arm64_x(emulator, n), subtract ? ~right : right, (unsigned)subtract, wide, 1);
        } else {
            emulator->arm.pstate = (emulator->arm.pstate & UINT32_C(0x0fffffff)) | (word & 15u) << 28u;
        }
        return 1;
    }
    if ((word & UINT32_C(0x7fe00000)) == UINT32_C(0x1ac00000)) { /* two sources */
        const unsigned operation = (word >> 10u) & 63u;
        left = xxemul_arm64_x(emulator, n) & mask;
        right = xxemul_arm64_x(emulator, m) & mask;
        if (operation == 2u) {
            result = right != 0u ? left / right : 0u;
        } else if (operation == 3u) {
            const uint64_t top = UINT64_C(1) << (wide ? 63u : 31u);
            const uint64_t numerator = left & top ? (UINT64_C(0) - left) & mask : left, divisor = right & top ? (UINT64_C(0) - right) & mask : right;
            result = divisor != 0u ? numerator / divisor : 0u;
            if ((left ^ right) & top) result = UINT64_C(0) - result;
        } else if (operation >= 8u && operation <= 11u) {
            result = xxemul_arm64_shift(left, operation & 3u, (unsigned)right & (wide ? 63u : 31u), wide);
        } else {
            return 0;
        }
        xxemul_arm64_set(emulator, d, result & mask);
        return 1;
    }
    return 0;
}

static XXEMUL_ARM_NOINLINE int xxemul_arm64_immediate(xxemul *emulator, uint32_t word, uint64_t pc)
{
    const unsigned d = word & 31u, n = (word >> 5u) & 31u;
    const int wide = (word >> 31u) != 0u;
    const uint64_t mask = wide ? UINT64_MAX : UINT32_MAX;
    uint64_t value, result;

    switch ((word >> 23u) & 7u) {
        case 0u:
        case 1u:
            value = xxemul_arm64_extend((uint64_t)((word >> 5u) & 0x7ffffu) << 2u | ((word >> 29u) & 3u), 21u);
            xxemul_arm64_set(emulator, d, wide ? (pc & ~UINT64_C(4095)) + (value << 12u) : pc + value);
            return 1;
        case 2u: {
            const int subtract = (word >> 30u) & 1u, flags = (word >> 29u) & 1u;
            value = (uint64_t)((word >> 10u) & 4095u) << ((word >> 22u) & 1u ? 12u : 0u);
            result = xxemul_arm64_add(emulator, xxemul_arm64_x_sp(emulator, n), subtract ? ~value : value, (unsigned)subtract, wide, flags);
            if (flags) xxemul_arm64_set(emulator, d, result);
            else xxemul_arm64_set_sp(emulator, d, result);
            return 1;
        }
        case 4u: {
            const unsigned operation = (word >> 29u) & 3u;
            if (!xxemul_arm64_bitmask(word, &value)) return 0;
            result = xxemul_arm64_x(emulator, n);
            result = (operation == 1u ? result | value : operation == 2u ? result ^ value : result & value) & mask;
            if (operation == 3u) {
                xxemul_arm64_set(emulator, d, result);
                xxemul_arm64_logic_flags(emulator, result, wide);
            } else {
                xxemul_arm64_set_sp(emulator, d, result);
            }
            return 1;
        }
        case 5u: {
            const unsigned shift = ((word >> 21u) & 3u) * 16u, operation = (word >> 29u) & 3u;
            if (operation == 1u || (!wide && shift > 16u)) return 0;
            value = (uint64_t)((word >> 5u) & 0xffffu) << shift;
            result = operation == 0u ? ~value : operation == 2u ? value : (xxemul_arm64_x(emulator, d) & ~(UINT64_C(0xffff) << shift)) | value;
            xxemul_arm64_set(emulator, d, result & mask);
            return 1;
        }
        case 6u: {
            const unsigned width = wide ? 64u : 32u, rotation = (word >> 16u) & 63u, last = (word >> 10u) & 63u, operation = (word >> 29u) & 3u;
            unsigned length, position;
            if (operation == 3u || ((word >> 22u) & 1u) != (unsigned)wide || rotation >= width || last >= width) return 0;
            value = xxemul_arm64_x(emulator, n) & mask;
            if (last >= rotation) {
                length = last - rotation + 1u;
                position = 0u;
                value >>= rotation;
            } else {
                length = last + 1u;
                position = width - rotation;
            }
            value &= xxemul_arm64_ones(length);
            if (operation == 0u) value = xxemul_arm64_extend(value, length);
            result = value << position;
            if (operation == 1u) result |= xxemul_arm64_x(emulator, d) & ~(xxemul_arm64_ones(length) << position);
            xxemul_arm64_set(emulator, d, result & mask);
            return 1;
        }
        case 7u: {
            const unsigned amount = (word >> 10u) & 63u;
            const uint64_t low = xxemul_arm64_x(emulator, (word >> 16u) & 31u) & mask, high = xxemul_arm64_x(emulator, n) & mask;
            if ((word & UINT32_C(0x60200000)) != 0u || ((word >> 22u) & 1u) != (unsigned)wide || (!wide && amount > 31u)) return 0;
            result = amount == 0u ? low : (low >> amount) | (high << ((wide ? 64u : 32u) - amount));
            xxemul_arm64_set(emulator, d, result & mask);
            return 1;
        }
        default: return 0;
    }
}

/* Loads and stores of general registers. */
/* Loads and stores of the S, D and Q registers. */
static XXEMUL_ARM_NOINLINE int xxemul_arm64_vector_memory(xxemul *emulator, xxemul_arm64_view *view, uint32_t word)
{
    const unsigned t = word & 31u, n = (word >> 5u) & 31u, top = word >> 30u;
    uint64_t address, base, next;
    uint8_t *data;
    unsigned size;
    int load, writeback;

    base = address = next = xxemul_arm64_x_sp(emulator, n);
    if ((word & UINT32_C(0x3e000000)) == UINT32_C(0x2c000000)) { /* pairs */
        const unsigned t2 = (word >> 10u) & 31u, mode = (word >> 23u) & 3u;
        load = (word >> 22u) & 1u;
        if (top == 3u || mode == 0u || (load && t == t2)) return 0;
        size = 4u << top;
        next = base + xxemul_arm64_extend((word >> 15u) & 127u, 7u) * size;
        if (mode != 1u) address = next;
        data = xxemul_arm64_data(emulator, view, address, size * 2u, !load);
        if (data == NULL) return 0;
        if (load) {
            memset(emulator->arm.v[t], 0, 16u);
            memset(emulator->arm.v[t2], 0, 16u);
            memcpy(emulator->arm.v[t], data, size);
            memcpy(emulator->arm.v[t2], data + size, size);
        } else {
            memcpy(data, emulator->arm.v[t], size);
            memcpy(data + size, emulator->arm.v[t2], size);
            xxemul_arm_block_written(view, data, size * 2u);
        }
        if (mode != 2u) xxemul_arm64_set_sp(emulator, n, next);
        return 1;
    }
    if ((word & UINT32_C(0x3e000000)) != UINT32_C(0x3c000000)) return 0;
    {
        const unsigned quad = (word >> 23u) & 1u, scale = quad ? 4u : top;
        if (scale < 2u || (quad && top != 0u)) return 0;
        size = 1u << scale;
        load = (word >> 22u) & 1u;
        writeback = 0;
        if ((word >> 24u) & 1u) address += (uint64_t)((word >> 10u) & 4095u) << scale;
        else if ((word >> 21u) & 1u) {
            const unsigned option = (word >> 13u) & 7u;
            if (((word >> 10u) & 3u) != 2u || !(option & 2u)) return 0;
            address += xxemul_arm64_extend_register(xxemul_arm64_x(emulator, (word >> 16u) & 31u), option) << ((word >> 12u) & 1u ? scale : 0u);
        } else {
            const unsigned mode = (word >> 10u) & 3u;
            if (mode == 2u) return 0;
            next = base + xxemul_arm64_extend((word >> 12u) & 511u, 9u);
            writeback = mode != 0u;
            if (mode != 1u) address = next;
        }
    }
    data = xxemul_arm64_data(emulator, view, address, size, !load);
    if (data == NULL) return 0;
    if (load) {
        memset(emulator->arm.v[t], 0, 16u);
        memcpy(emulator->arm.v[t], data, size);
    } else {
        memcpy(data, emulator->arm.v[t], size);
        xxemul_arm_block_written(view, data, size);
    }
    if (writeback) xxemul_arm64_set_sp(emulator, n, next);
    return 1;
}

static XXEMUL_ARM_NOINLINE int xxemul_arm64_memory(xxemul *emulator, xxemul_arm64_view *view, uint32_t word, uint64_t pc)
{
    const unsigned t = word & 31u, n = (word >> 5u) & 31u;
    uint64_t address, base, value;
    uint8_t *data;
    int writeback = 0;

    if ((word >> 26u) & 1u) return xxemul_arm64_vector_memory(emulator, view, word);
    if ((word & UINT32_C(0x3b000000)) == UINT32_C(0x18000000)) { /* literal */
        const unsigned operation = word >> 30u;
        if (operation == 3u) return 0;
        address = pc + xxemul_arm64_extend((word >> 5u) & 0x7ffffu, 19u) * 4u;
        data = xxemul_arm64_data(emulator, view, address, operation == 1u ? 8u : 4u, 0);
        if (data == NULL) return 0;
        value = xxemul_arm64_load(data, operation == 1u ? 8u : 4u);
        xxemul_arm64_set(emulator, t, operation == 2u ? xxemul_arm64_extend(value, 32u) : value);
        return 1;
    }
    if ((word & UINT32_C(0x38000000)) == UINT32_C(0x38000000)) {
        const unsigned scale = word >> 30u, operation = (word >> 22u) & 3u, size = 1u << scale;
        if ((operation == 2u && scale == 3u) || (operation == 3u && scale >= 2u)) return 0; /* PRFM and reserved */
        base = address = xxemul_arm64_x_sp(emulator, n);
        if ((word >> 24u) & 1u) {
            address += (uint64_t)((word >> 10u) & 4095u) << scale;
        } else if ((word >> 21u) & 1u) {
            const unsigned option = (word >> 13u) & 7u;
            if (((word >> 10u) & 3u) != 2u || !(option & 2u)) return 0;
            address += xxemul_arm64_extend_register(xxemul_arm64_x(emulator, (word >> 16u) & 31u), option) << ((word >> 12u) & 1u ? scale : 0u);
        } else {
            const uint64_t offset = xxemul_arm64_extend((word >> 12u) & 511u, 9u);
            const unsigned mode = (word >> 10u) & 3u;
            if (mode == 2u) return 0; /* unprivileged */
            writeback = mode != 0u;
            if (writeback && n == t && n != 31u) return 0;
            base += offset;
            if (mode != 1u) address = base;
        }
        data = xxemul_arm64_data(emulator, view, address, size, operation == 0u);
        if (data == NULL) return 0;
        if (operation == 0u) {
            xxemul_arm64_store(data, xxemul_arm64_x(emulator, t), size);
            xxemul_arm_block_written(view, data, size);
        } else {
            value = xxemul_arm64_load(data, size);
            if (operation >= 2u) value = xxemul_arm64_extend(value, size * 8u);
            xxemul_arm64_set(emulator, t, operation == 3u ? value & UINT32_MAX : value);
        }
        if (writeback) xxemul_arm64_set_sp(emulator, n, base);
        return 1;
    }
    return 0;
}

/* The code around pc that this path may run: where it starts, where the last
 * whole word of it ends, and its bytes. */
static int xxemul_arm64_code(const xxemul *emulator, xxemul_arm64_view *view, uint64_t pc, uint64_t *code_low, uint64_t *code_high, const uint8_t **code)
{
    (void)emulator;
    if (view->flat) {
        if (pc < emulator->region_address || emulator->region_size < 4u || pc - emulator->region_address > emulator->region_size - 4u) return 0;
        *code_low = emulator->region_address;
        *code_high = emulator->region_address + emulator->region_size - 3u;
#if XXEMUL_ENABLE_DARWIN
        if (emulator->darwin != NULL && !xxemul_darwin_fast_code(emulator->darwin, pc, code_low, code_high)) return 0;
#endif
        *code = emulator->region_data + (size_t)(*code_low - emulator->region_address);
    } else
#if XXEMUL_ENABLE_ELF
    if (view->linux_process != NULL) {
        const struct xxemul_arm64_range *range = xxemul_arm64_linux_range(view, pc);
        if (range == NULL || range->high - range->low < 4u) return 0;
        *code_low = range->low;
        *code_high = range->high - 3u;
        if (pc >= *code_high) return 0;
        *code = range->data;
    } else
#endif
    {
#if XXEMUL_ENABLE_WINDOWS
        if (!xxemul_windows_fast_code(emulator->windows, pc, code_low, code_high)) return 0;
        *code = emulator->region_data + (size_t)(*code_low - emulator->region_address);
#endif
    }
    return 1;
}

#include "xxemul_arm_structure.inc"

enum {
    XXEMUL_A64_STOP, XXEMUL_A64_FP, XXEMUL_A64_IMMEDIATE, XXEMUL_A64_REGISTERS, XXEMUL_A64_MEMORY,
    XXEMUL_A64_NOP, XXEMUL_A64_MOVE, XXEMUL_A64_ADDI, XXEMUL_A64_ADD_X, XXEMUL_A64_ADD_W,
    XXEMUL_A64_LOGIC, XXEMUL_A64_LOGICI, XXEMUL_A64_FIELD,
    XXEMUL_A64_LOAD, XXEMUL_A64_STORE, XXEMUL_A64_LOAD_REG, XXEMUL_A64_STORE_REG,
    XXEMUL_A64_B, XXEMUL_A64_BCOND, XXEMUL_A64_B_EQNE, XXEMUL_A64_CB, XXEMUL_A64_TB, XXEMUL_A64_BR,
    XXEMUL_A64_MOV_X, XXEMUL_A64_MOV_W, XXEMUL_A64_SUBSI, XXEMUL_A64_SUBSR, XXEMUL_A64_SELECT, XXEMUL_A64_CSET, XXEMUL_A64_CSELECT_ONES, XXEMUL_A64_MADD,
    XXEMUL_A64_LOAD_INDEX, XXEMUL_A64_STORE_INDEX, XXEMUL_A64_PAIR, XXEMUL_A64_LOAD_W, XXEMUL_A64_LOAD_B, XXEMUL_A64_STORE_POST_B, XXEMUL_A64_ADDI_X, XXEMUL_A64_ADDI_W,
    XXEMUL_A64_FP_ELEMENT, XXEMUL_A64_FP_SCALAR, XXEMUL_A64_FP_FUSED, XXEMUL_A64_FP_BINARY,
    XXEMUL_A64_FMUL_S, XXEMUL_A64_FDIV_S, XXEMUL_A64_FADD_S, XXEMUL_A64_FSUB_S,
    XXEMUL_A64_FMUL_D, XXEMUL_A64_FDIV_D, XXEMUL_A64_FADD_D, XXEMUL_A64_FSUB_D, XXEMUL_A64_FP_COMPARE,
    XXEMUL_A64_VECTOR_MEMORY, XXEMUL_A64_VECTOR, XXEMUL_A64_VECTOR_IMM, XXEMUL_A64_FCSEL, XXEMUL_A64_STRUCTURE, XXEMUL_A64_PAIR_Q, XXEMUL_A64_COPY, XXEMUL_A64_TABLE,
    XXEMUL_A64_REV_W, XXEMUL_A64_RBIT_W, XXEMUL_A64_CLZ, XXEMUL_A64_UMULH,
    XXEMUL_A64_MULL, XXEMUL_A64_SYS_READ, XXEMUL_A64_FMOV_LANE, XXEMUL_A64_EXCLUSIVE
};

static void xxemul_arm64_decode(xxemul_arm_block_op *op, uint32_t word, uint64_t pc)
{
    const unsigned d = word & 31u, n = (word >> 5u) & 31u, m = (word >> 16u) & 31u;
    const unsigned wide = word >> 31u, amount = (word >> 10u) & 63u;
    unsigned operation;
    uint64_t value;

    op->immediate = word;
    op->d = (uint8_t)d;
    op->n = (uint8_t)n;
    op->m = (uint8_t)m;
    op->aux = 0;
    op->flags = 0;
    op->condition = 0;
    switch ((word >> 25u) & 15u) {
        case 8u:
        case 9u:
            op->kind = XXEMUL_A64_IMMEDIATE;
            switch ((word >> 23u) & 7u) {
                case 0u:
                case 1u:
                    value = xxemul_arm64_extend((uint64_t)((word >> 5u) & 0x7ffffu) << 2u | ((word >> 29u) & 3u), 21u);
                    op->immediate = wide ? (pc & ~UINT64_C(4095)) + (value << 12u) : pc + value;
                    op->kind = XXEMUL_A64_MOVE;
                    break;
                case 2u:
                    op->immediate = (uint64_t)((word >> 10u) & 4095u) << ((word >> 22u) & 1u ? 12u : 0u);
                    op->aux = (uint8_t)(word >> 29u);
                    if (!(op->aux & 1u)) {
                        op->kind = wide ? XXEMUL_A64_ADDI_X : XXEMUL_A64_ADDI_W;
                        op->d = xxemul_arm64_sp_slot(d);
                        op->n = xxemul_arm64_sp_slot(n);
                        if (op->aux & 2u) op->immediate = UINT64_C(0) - op->immediate;
                    } else {
                        op->kind = (op->aux & 2u) ? XXEMUL_A64_SUBSI : XXEMUL_A64_ADDI;
                        op->n = xxemul_arm64_sp_slot(n);
                    }
                    break;
                case 4u:
                    if (xxemul_arm64_bitmask(word, &value)) {
                        op->kind = XXEMUL_A64_LOGICI;
                        op->immediate = value;
                        op->aux = (uint8_t)(word >> 29u);
                    }
                    break;
                case 5u: {
                    const unsigned shift = ((word >> 21u) & 3u) * 16u;
                    operation = (word >> 29u) & 3u;
                    if ((operation == 0u || operation == 2u) && (wide || shift <= 16u)) {
                        value = (uint64_t)((word >> 5u) & 0xffffu) << shift;
                        if (operation == 0u) value = ~value;
                        op->kind = XXEMUL_A64_MOVE;
                        op->immediate = wide ? value : (uint32_t)value;
                    }
                    break;
                }
                case 6u: {
                    const unsigned width = wide ? 64u : 32u, rotation = (word >> 16u) & 63u, last = amount;
                    if (((word >> 29u) & 3u) == 2u && ((word >> 22u) & 1u) == wide && rotation < width && last < width) {
                        op->kind = XXEMUL_A64_FIELD;
                        op->m = (uint8_t)(last >= rotation ? rotation : 0u);
                        op->aux = (uint8_t)(last >= rotation ? 0u : width - rotation);
                        op->immediate = xxemul_arm64_ones(last + 1u - op->m);
                    }
                    break;
                }
                default: break;
            }
            break;
        case 5u:
        case 13u:
            op->kind = XXEMUL_A64_REGISTERS;
            if ((word & 0x7fe0ffe0u) == 0x2a0003e0u && d != 31u && m != 31u) {
                op->kind = wide ? XXEMUL_A64_MOV_X : XXEMUL_A64_MOV_W;
            } else if ((word & 0xfffffc00u) == 0x5ac00800u) {
                op->kind = XXEMUL_A64_REV_W;
            } else if ((word & 0xfffffc00u) == 0x5ac00000u) {
                op->kind = XXEMUL_A64_RBIT_W;
            } else if ((word & 0x7ffffc00u) == 0x5ac01000u) {
                op->kind = XXEMUL_A64_CLZ;
                op->aux = (uint8_t)wide;
            } else if ((word & 0xffe0fc00u) == 0x9bc07c00u) {
                op->kind = XXEMUL_A64_UMULH;
            } else if ((word & 0xff60fc00u) == 0x9b207c00u) {
                op->kind = XXEMUL_A64_MULL;
                op->aux = (uint8_t)((word >> 23u) & 1u);
            } else if ((word & 0x7fe0fc00u) == 0x6b000000u) {
                op->kind = XXEMUL_A64_SUBSR;
                op->aux = (uint8_t)(wide << 2u);
            } else if ((word & 0x3fe00800u) == 0x1a800000u) {
                op->kind = XXEMUL_A64_SELECT;
                op->aux = (uint8_t)((word >> 12u) & 15u);
                op->flags = (uint8_t)((word >> 30u) | ((word >> 8u) & 4u));
                if (d != 31u && m == 31u) {
                    if (n == 31u && (op->flags & 5u) == 4u) op->kind = XXEMUL_A64_CSET;
                    else if (n != 31u && (op->flags & 5u) == 1u) op->kind = XXEMUL_A64_CSELECT_ONES;
                }
            } else if ((word & 0x7fe08000u) == 0x1b000000u) {
                op->kind = XXEMUL_A64_MADD;
                op->aux = (uint8_t)((word >> 10u) & 31u);
                op->flags = (uint8_t)wide;
            } else if ((word & 0x1f200000u) == 0x0a000000u && (wide || amount < 32u)) {
                op->kind = XXEMUL_A64_LOGIC;
                op->immediate = amount;
                op->aux = (uint8_t)((word >> 29u) | ((word >> 19u) & 24u));
            } else if ((word & 0x3fe0fc00u) == 0x0b000000u && d != 31u && n != 31u && m != 31u) {
                op->kind = wide ? XXEMUL_A64_ADD_X : XXEMUL_A64_ADD_W;
                op->aux = (uint8_t)((word >> 30u) & 1u);
            }
            break;
        case 4u:
        case 6u:
        case 12u:
        case 14u: {
            const unsigned scale = word >> 30u;
            op->kind = XXEMUL_A64_MEMORY;
            if ((word & 0x3fa07c00u) == 0x08007c00u &&
                ((word & 0x00400000u) ? m == 31u : (m == 31u || (m != d && m != n)))) {
                /* Single exclusive transfers, including acquire/release. */
                op->kind = XXEMUL_A64_EXCLUSIVE;
                op->size = (uint8_t)(1u << scale);
                op->aux = (uint8_t)((word >> 22u) & 1u);
                break;
            }
            if ((word & 0xbe000000u) == 0x0c000000u) {
                if (xxemul_arm64_decode_structure(op, word)) op->kind = XXEMUL_A64_STRUCTURE;
                break;
            }
            operation = (word >> 22u) & 3u;
            if ((word & 0xff800000u) == 0xad000000u && (!(word & 0x00400000u) || d != (amount & 31u))) {
                op->kind = XXEMUL_A64_PAIR_Q;
                op->m = (uint8_t)(amount & 31u);
                op->flags = (uint8_t)(word >> 22u & 1u);
                op->immediate = xxemul_arm64_extend(word >> 15u & 127u, 7u) * 16u;
            } else if ((word & 0x3e000000u) == 0x28000000u) {
                const unsigned mode = (word >> 23u) & 3u, t2 = amount & 31u, load = operation & 1u;
                op->kind = XXEMUL_A64_STOP;
                if (scale != 3u && mode != 0u && (scale != 1u || load) &&
                    (!load || d != t2) && (mode == 2u || n == 31u || (n != d && n != t2))) {
                    op->kind = XXEMUL_A64_PAIR;
                    op->n = xxemul_arm64_sp_slot(n);
                    op->m = (uint8_t)t2;
                    op->size = (uint8_t)(scale == 2u ? 8u : 4u);
                    op->flags = (uint8_t)(mode | (load << 2u) | (scale == 1u ? 8u : 0u));
                    op->immediate = xxemul_arm64_extend(word >> 15u & 127u, 7u) * op->size;
                }
            } else if ((word & 0x3f000000u) == 0x3d000000u && scale >= 2u && operation < 2u) {
                op->kind = XXEMUL_A64_VECTOR_MEMORY;
                op->size = (uint8_t)(1u << scale);
                op->flags = (uint8_t)operation;
                op->immediate = (uint64_t)((word >> 10u) & 4095u) << scale;
            } else if ((word & 0x3f20ec00u) == 0x3c206800u && scale >= 2u && operation < 2u) {
                /* S or D with a register offset and optional LSL. */
                op->kind = XXEMUL_A64_VECTOR_MEMORY;
                op->size = (uint8_t)(1u << scale);
                op->flags = (uint8_t)(operation | 2u);
                op->immediate = (word & 0x1000u) ? scale : 0u;
            } else if ((word & 0x3f000000u) == 0x39000000u && operation < 2u) {
                op->kind = operation ? XXEMUL_A64_LOAD : XXEMUL_A64_STORE;
                if (operation && d != 31u) {
                    if (scale == 2u) op->kind = XXEMUL_A64_LOAD_W;
                    else if (scale == 0u) op->kind = XXEMUL_A64_LOAD_B;
                }
                op->n = xxemul_arm64_sp_slot(n);
                op->aux = (uint8_t)(1u << scale);
                op->immediate = (uint64_t)((word >> 10u) & 4095u) << scale;
            } else if ((word & 0x3f20cc00u) == 0x38204800u && operation < 2u) {
                /* Register offset with UXTW or LSL. */
                op->kind = operation ? XXEMUL_A64_LOAD_REG : XXEMUL_A64_STORE_REG;
                op->aux = (uint8_t)(1u << scale);
                op->n = xxemul_arm64_sp_slot(n);
                op->flags = (uint8_t)((word >> 12u) & 1u ? scale : 0u);
                op->immediate = (word & 0x2000u) ? UINT64_MAX : UINT32_MAX;
            } else if ((word & 0x3f200000u) == 0x38000000u && operation < 2u) {
                const unsigned mode = (word >> 10u) & 3u;
                if (mode != 2u && (mode == 0u || n != d || n == 31u)) {
                    op->kind = mode == 0u ? (operation ? XXEMUL_A64_LOAD : XXEMUL_A64_STORE) :
                               (operation ? XXEMUL_A64_LOAD_INDEX : XXEMUL_A64_STORE_INDEX);
                    if (!operation && mode == 1u && scale == 0u && d != 31u) op->kind = XXEMUL_A64_STORE_POST_B;
                    op->n = xxemul_arm64_sp_slot(n);
                    op->aux = (uint8_t)(1u << scale);
                    op->flags = (uint8_t)mode;
                    op->immediate = xxemul_arm64_extend((word >> 12u) & 511u, 9u);
                }
            }
            break;
        }
        case 10u:
        case 11u:
            if ((word & 0x7c000000u) == 0x14000000u) {
                op->kind = XXEMUL_A64_B;
                op->aux = (uint8_t)wide;
                op->immediate = pc + xxemul_arm64_extend(word & 0x3ffffffu, 26u) * 4u;
            } else if ((word & 0xff000010u) == 0x54000000u) {
                op->aux = (uint8_t)(word & 15u);
                op->kind = op->aux < 2u ? XXEMUL_A64_B_EQNE : XXEMUL_A64_BCOND;
                op->immediate = pc + xxemul_arm64_extend((word >> 5u) & 0x7ffffu, 19u) * 4u;
            } else if ((word & 0x7e000000u) == 0x34000000u) {
                op->kind = XXEMUL_A64_CB;
                op->aux = (uint8_t)(((word >> 24u) & 1u) | (wide << 1u));
                op->immediate = pc + xxemul_arm64_extend((word >> 5u) & 0x7ffffu, 19u) * 4u;
            } else if ((word & 0x7e000000u) == 0x36000000u) {
                op->kind = XXEMUL_A64_TB;
                op->aux = (uint8_t)((wide << 5u) | ((word >> 19u) & 31u));
                op->m = (uint8_t)((word >> 24u) & 1u);
                op->immediate = pc + xxemul_arm64_extend((word >> 5u) & 0x3fffu, 14u) * 4u;
            } else if ((word & 0xff9ffc1fu) == 0xd61f0000u && ((word >> 21u) & 3u) != 3u) {
                op->kind = XXEMUL_A64_BR;
                op->aux = (uint8_t)(((word >> 21u) & 3u) == 1u);
            } else if ((word & 0xffffffe0u) == 0xd53bd040u ||
                       (word & 0xffffffe0u) == 0xd53b4400u ||
                       (word & 0xffffffe0u) == 0xd53b4420u) {
                op->kind = XXEMUL_A64_SYS_READ;
                op->aux = (uint8_t)((word >> 5u) & 3u);
            } else if ((word & 0xffffffe0u) == 0xd53b00e0u ||
                       (word & 0xffffffe0u) == 0xd53b0020u) {
                op->kind = XXEMUL_A64_MOVE;
                op->immediate = (word & 0x80u) ? UINT64_C(0x14) : UINT64_C(0x8004c004);
            } else if (word == 0xd503201fu || (word & 0xffffff3fu) == 0xd503241fu ||
                       (word & 0xfffff0ffu) == 0xd50330bfu ||
                       (word & 0xfffff0ffu) == 0xd503309fu || word == 0xd5033fdfu) {
                op->kind = XXEMUL_A64_NOP;
            } else op->kind = XXEMUL_A64_STOP;
            break;
        case 7u:
        case 15u: {
            const fp_element_operation element = fp_element_decode(word);
            const fp_scalar_operation scalar = fp_scalar_decode(word);
            op->kind = XXEMUL_A64_FP;
            if (element.kind) {
                op->kind = XXEMUL_A64_FP_ELEMENT;
                op->aux = element.kind;
                op->size = element.size;
                op->flags = element.count;
                op->immediate = element.index;
            } else if (scalar.kind) {
                op->kind = XXEMUL_A64_FP_SCALAR;
                if (scalar.kind == FP_SCALAR_FUSED) op->kind = XXEMUL_A64_FP_FUSED;
                else if (scalar.kind == FP_SCALAR_BINARY) {
                    /* Scalar binary operations 0..3 are FMUL, FDIV, FADD, FSUB. */
                    const unsigned first = scalar.size == 8 ? XXEMUL_A64_FMUL_D : XXEMUL_A64_FMUL_S;
                    op->kind = scalar.argument < 4 ? (uint8_t)(first + scalar.argument) : XXEMUL_A64_FP_BINARY;
                } else if (scalar.kind == FP_SCALAR_COMPARE) op->kind = XXEMUL_A64_FP_COMPARE;
                op->aux = scalar.kind;
                op->size = scalar.size;
                op->flags = scalar.control;
                op->immediate = scalar.argument;
            } else if ((word & 0xfffffc00u) == 0x9eaf0000u) {
                op->kind = XXEMUL_A64_FMOV_LANE;
            } else if ((word & 0xffa00c00u) == 0x1e200c00u) {
                op->kind = XXEMUL_A64_FCSEL;
                op->size = (uint8_t)(word & 0x00400000u ? 8u : 4u);
                op->aux = (uint8_t)(word >> 12u & 15u);
            } else if ((word & 0xbfe08c00u) == 0x0e000000u) {
                op->kind = XXEMUL_A64_TABLE;
                op->aux = (uint8_t)((word >> 13u & 3u) + 1u);
                op->size = (uint8_t)(word & 0x40000000u ? 16u : 8u);
                op->flags = (uint8_t)(word >> 12u & 1u);
            } else {
                arm_vec_op vector = arm_vec_a64_copy(word);
                if (vector.kind) {
                    op->kind = XXEMUL_A64_COPY;
                    xxemul_arm_set_vector(op, &vector);
                    break;
                }
                vector = arm_vec_a64_decode(word);
                if (vector.kind) {
                    op->kind = vector.kind == ARM_VEC_IMMEDIATE ? XXEMUL_A64_VECTOR_IMM : XXEMUL_A64_VECTOR;
                    xxemul_arm_set_vector(op, &vector);
                }
            }
            break;
        }
        default: op->kind = XXEMUL_A64_STOP; break;
    }
}

/* The functions for the floating-point and vector registers do not look at
 * every reserved bit: the decoder, which a step asks first, does. */
static int xxemul_arm_fast_valid(xxemul *emulator, cdisasm_arm_mode mode, const uint8_t *bytes, uint64_t pc)
{
    cdisasm_arm_instruction instruction;
    cdisasm_arm_decode_flags flags = CDISASM_ARM_DECODE_FLAGS_NONE_INITIALIZER;
    return cdisasm_arm_decode(emulator->cpu_id, mode, bytes, 4u, pc, &flags, &instruction) == 4u &&
           !(instruction.instruction_flags & (CDISASM_ARM_INSTRUCTION_FLAG_ILLEGAL | CDISASM_ARM_INSTRUCTION_FLAG_UNPREDICTABLE));
}

static void xxemul_arm64_build_block(xxemul *emulator, xxemul_arm_block *block, const uint8_t *code, uint64_t pc, uint64_t end)
{
    unsigned count = 0u;
    block->uses_fp = 0u;
    do {
        xxemul_arm_block_op *op = &block->op[count];
        const unsigned offset = count * 4u;
        const uint32_t word = (uint32_t)xxemul_arm64_load(code + offset, 4u);
        xxemul_arm64_decode(op, word, pc + offset);
        if (arm_fp_data(word)) block->uses_fp = 1u;
        if ((op->kind == XXEMUL_A64_FP || (op->kind >= XXEMUL_A64_FP_SCALAR && op->kind <= XXEMUL_A64_FP_COMPARE) ||
             op->kind == XXEMUL_A64_VECTOR_MEMORY || op->kind == XXEMUL_A64_VECTOR ||
             op->kind == XXEMUL_A64_FCSEL || op->kind == XXEMUL_A64_STRUCTURE ||
             op->kind == XXEMUL_A64_COPY || op->kind == XXEMUL_A64_TABLE ||
             (op->kind == XXEMUL_A64_MEMORY && ((word >> 26u) & 1u))) &&
            !xxemul_arm_fast_valid(emulator, CDISASM_ARM_MODE_A64, code + offset, pc + offset))
            op->kind = XXEMUL_A64_STOP;
        if (count != 0u && (op->kind == XXEMUL_A64_BCOND || op->kind == XXEMUL_A64_B_EQNE)) {
            xxemul_arm_block_op *prev = op - 1;
            if (prev->kind == XXEMUL_A64_SUBSI || prev->kind == XXEMUL_A64_SUBSR) prev->condition = (uint8_t)(op->aux + 1u);
        }
        ++count;
        if (op->kind == XXEMUL_A64_B || op->kind == XXEMUL_A64_BR || op->kind == XXEMUL_A64_STOP) break;
    } while (count < XXEMUL_ARM_BLOCK_LENGTH && count * 4u < end - pc);
    block->count = count;
    block->length = count * 4u;
    memcpy(block->bytes, code, block->length);
}


typedef struct xxemul_arm64_data_range {
    uint64_t low, length;
    uint8_t *data;
} xxemul_arm64_data_range;

/* Instruction fetches and writes need not evict the last range read. Linux
 * mappings cannot change until the fast run returns to the guest system. */
static XXEMUL_ARM_NOINLINE uint8_t *xxemul_arm64_find_data(const xxemul *emulator, xxemul_arm64_view *view, xxemul_arm64_data_range *cached,
                                                        uint64_t address, unsigned size, int writing)
{
#if XXEMUL_ENABLE_ELF
    if (view->linux_process != NULL) {
        const struct xxemul_arm64_range *range = xxemul_arm64_linux_range(view, address);
        if (range == NULL || (writing && !range->writable)) return NULL;
        cached->low = range->low;
        cached->length = range->high - range->low;
        cached->data = range->data;
        return size <= range->high - address ? range->data + (size_t)(address - range->low) : NULL;
    }
#endif
    if (view->flat) {
        /* One region, readable and writable, that stays for the whole run. */
        cached->low = emulator->region_address;
        cached->length = emulator->region_size;
        cached->data = emulator->region_data;
        return xxemul_arm64_data(emulator, view, address, size, writing);
    }
    return NULL;
}

static inline uint8_t *xxemul_arm64_cached_data(const xxemul *emulator, xxemul_arm64_view *view, xxemul_arm64_data_range *cached,
                                               uint64_t address, unsigned size, int writing)
{
    const uint64_t offset = address - cached->low;
    if (offset < cached->length && size <= cached->length - offset) return cached->data + (size_t)offset;
#if XXEMUL_ENABLE_WINDOWS
    /* Nothing is ever cached for Windows guests: one page would be lost at
     * every change between two streams, and the table is as quick. */
    if (view->paged) return xxemul_arm64_page_data(emulator, view, address, size, writing);
#endif
    return xxemul_arm64_find_data(emulator, view, cached, address, size, writing);
}

typedef struct xxemul_arm64_data_cache {
    xxemul_arm64_data_range read, write;
} xxemul_arm64_data_cache;

/* The entire pair must be accessible before either register or memory
 * changes. The step path handles a transfer that straddles a boundary. */
static XXEMUL_ARM_NOINLINE int xxemul_arm64_pair(xxemul *emulator, xxemul_arm64_view *view, xxemul_arm64_data_cache *cache,
                                                const xxemul_arm_block_op *op)
{
    const unsigned size = op->size, mode = op->flags & 3u;
    const int load = (op->flags & 4u) != 0u;
    const uint64_t base = xxemul_arm64_slot_get(&emulator->arm, op->n);
    const uint64_t address = mode == 1u ? base : base + op->immediate;
    uint8_t *data = xxemul_arm64_cached_data(emulator, view, load ? &cache->read : &cache->write, address, 2u * size, !load);
    if (data == NULL) return 0;
    if (load) {
        uint64_t first = xxemul_arm64_load(data, size);
        uint64_t second = xxemul_arm64_load(data + size, size);
        if (op->flags & 8u) {
            first = xxemul_arm64_extend(first, 32u);
            second = xxemul_arm64_extend(second, 32u);
        }
        xxemul_arm64_set(emulator, op->d, first);
        xxemul_arm64_set(emulator, op->m, second);
    } else {
        xxemul_arm64_store(data, xxemul_arm64_x(emulator, op->d), size);
        xxemul_arm64_store(data + size, xxemul_arm64_x(emulator, op->m), size);
        xxemul_arm_block_written(view, data, 2u * size);
    }
    if (mode != 2u) xxemul_arm64_slot_set(&emulator->arm, op->n, base + op->immediate);
    return 1;
}

/* Use the same reservation and comparison as the step path. A write to a
 * file-backed shared range still needs the guest memory path. */
static XXEMUL_ARM_NOINLINE int xxemul_arm64_exclusive(xxemul *emulator, xxemul_arm64_view *view, xxemul_arm64_data_cache *cache,
                                                     const xxemul_arm_block_op *op)
{
    const unsigned size = op->size;
    const uint64_t address = xxemul_arm64_x_sp(emulator, op->n);
    uint8_t *data;
    uint64_t value;
    int stored = 0;
    if (address & (size - 1u)) return 0;
    if (op->aux || (emulator->arm_exclusive_size == size && emulator->arm_exclusive_address == address)) {
        data = xxemul_arm64_cached_data(emulator, view, &cache->read, address, size, 0);
        if (data == NULL) return 0;
        value = xxemul_arm64_load(data, size);
        if (op->aux) {
            xxemul_arm64_set(emulator, op->d, value);
            emulator->arm_exclusive_address = address;
            emulator->arm_exclusive_value[0] = value;
            emulator->arm_exclusive_value[1] = 0u;
            emulator->arm_exclusive_size = size;
            return 1;
        }
        if (value == emulator->arm_exclusive_value[0] && emulator->arm_exclusive_value[1] == 0u) {
            data = xxemul_arm64_cached_data(emulator, view, &cache->write, address, size, 1);
            if (data == NULL) return 0;
            xxemul_arm64_store(data, xxemul_arm64_x(emulator, op->d), size);
            xxemul_arm_block_written(view, data, size);
            stored = 1;
        }
    }
    emulator->arm_exclusive_size = 0u;
    xxemul_arm64_set(emulator, op->m, (unsigned)!stored);
    return 1;
}

static inline uint32_t xxemul_arm64_rev_w(uint32_t value)
{
    value = ((value & UINT32_C(0x00ff00ff)) << 8u) | ((value >> 8u) & UINT32_C(0x00ff00ff));
    return (value << 16u) | (value >> 16u);
}

static unsigned xxemul_arm64_clz(uint64_t value, unsigned wide)
{
    unsigned count = 0u;
    if (!wide) value = (uint32_t)value;
    if (value == 0u) return wide ? 64u : 32u;
    if (wide && value <= UINT32_MAX) count += 32u;
    else if (wide) value >>= 32u;
    if (value <= UINT16_MAX) count += 16u;
    else value >>= 16u;
    if (value <= UINT8_MAX) count += 8u;
    else value >>= 8u;
    if (value <= 15u) count += 4u;
    else value >>= 4u;
    if (value <= 3u) count += 2u;
    else value >>= 2u;
    return count + (value == 1u);
}

/* Keep the less frequent operations out of the dispatch loop. */
static XXEMUL_ARM_NOINLINE int xxemul_arm64_other(xxemul *emulator, xxemul_arm64_view *view, xxemul_arm64_data_cache *cache,
                                                const xxemul_arm_block_op *op)
{
    xxemul_arm_state *const state = &emulator->arm;
    const unsigned d = op->d, n = op->n, m = op->m, aux = op->aux;
    uint64_t value, right;
    switch (op->kind) {
        case XXEMUL_A64_REV_W:
            xxemul_arm64_set(emulator, d, xxemul_arm64_rev_w((uint32_t)xxemul_arm64_x(emulator, n)));
            break;
        case XXEMUL_A64_RBIT_W:
            value = (uint32_t)xxemul_arm64_x(emulator, n);
            value = ((value & UINT32_C(0x55555555)) << 1u) | ((value >> 1u) & UINT32_C(0x55555555));
            value = ((value & UINT32_C(0x33333333)) << 2u) | ((value >> 2u) & UINT32_C(0x33333333));
            value = ((value & UINT32_C(0x0f0f0f0f)) << 4u) | ((value >> 4u) & UINT32_C(0x0f0f0f0f));
            xxemul_arm64_set(emulator, d, xxemul_arm64_rev_w((uint32_t)value));
            break;
        case XXEMUL_A64_CLZ:
            xxemul_arm64_set(emulator, d, xxemul_arm64_clz(xxemul_arm64_x(emulator, n), aux));
            break;
        case XXEMUL_A64_UMULH:
            value = xxemul_arm_unsigned_multiply_high(xxemul_arm64_x(emulator, n), xxemul_arm64_x(emulator, m));
            xxemul_arm64_set(emulator, d, value);
            break;
        case XXEMUL_A64_MULL:
            value = (uint32_t)xxemul_arm64_x(emulator, n);
            right = (uint32_t)xxemul_arm64_x(emulator, m);
            if (!aux) {
                value = xxemul_arm64_extend(value, 32u);
                right = xxemul_arm64_extend(right, 32u);
            }
            value *= right;
            xxemul_arm64_set(emulator, d, value);
            break;
        case XXEMUL_A64_SYS_READ:
            if (aux == 2u) {
                if (!emulator->windows && !emulator->linux_process && !emulator->arm_flat) return 0;
                value = emulator->arm_thread_pointer_valid ? emulator->arm_thread_pointer : 0u;
            } else value = aux ? state->fpsr : state->fpcr;
            xxemul_arm64_set(emulator, d, value);
            break;
        case XXEMUL_A64_FMOV_LANE:
            xxemul_arm64_store(state->v[d] + 8u, xxemul_arm64_x(emulator, n), 8u);
            break;
        case XXEMUL_A64_EXCLUSIVE:
            if (!xxemul_arm64_exclusive(emulator, view, cache, op)) return 0;
            break;
        default: return 0;
    }
    return 1;
}

static uint64_t xxemul_arm64_run_blocks(xxemul *emulator, xxemul_arm64_view *view, uint64_t *at, uint64_t limit)
{
    xxemul_arm_block *const blocks = xxemul_arm_blocks(emulator);
    const uint8_t *code = NULL;
    uint64_t pc = *at, done = 0u, code_low = 1u, code_high = 0u;
    xxemul_arm_state *const state = &emulator->arm;
    uint64_t *const r = state->gpr;
    /* MSR ends the run, so a single host environment covers all the
     * arithmetic until the next write to FPCR or FPSR. */
    fenv_t saved;
    int fp_active = 0;
    xxemul_arm_comparison cmp = {0};
    xxemul_arm64_data_cache cache = {0};
    unsigned i = 0u;

    if (blocks == NULL) return 0u;
    while (done < limit) {
        const uint64_t block_pc = pc;
        const uint64_t key = pc + 3u; /* A32 uses pc + 1 and Thumb pc + 2 */
        const unsigned slot = xxemul_arm64_block_slot(pc);
        xxemul_arm_block *block = &blocks[slot];
        const uint8_t *start;
        unsigned count;

        if ((pc < code_low || pc >= code_high) && ((pc & 3u) != 0u || !xxemul_arm64_code(emulator, view, pc, &code_low, &code_high, &code))) break;
        start = code + (size_t)(pc - code_low);
        if (block->key != key || block->length - 4u >= code_high - pc || !xxemul_arm_same_block(block, start)) {
            xxemul_arm64_build_block(emulator, block, start, pc, code_high);
            block->key = key;
        }
        if (block->uses_fp && !fp_active) {
            arm_fp_begin(state, &saved);
            fp_active = 1;
        }
        view->block_start = (uintptr_t)start;
        view->block_length = block->length;
    replay:
        count = block->count;
        if (limit - done < count) count = (unsigned)(limit - done);

        for (i = 0u; i < count; ++i) {
            const xxemul_arm_block_op *op = &block->op[i];
            const unsigned d = op->d, n = op->n, m = op->m, aux = op->aux;
            const uint64_t imm = op->immediate;
            uint64_t value, address, right, target, base;
            uint8_t *data;
            switch (op->kind) {
                case XXEMUL_A64_NOP: break;
                case XXEMUL_A64_MOVE: xxemul_arm64_set(emulator, d, imm); break;
                case XXEMUL_A64_MOV_X: r[d] = r[m]; break;
                case XXEMUL_A64_MOV_W: r[d] = (uint32_t)r[m]; break;
                case XXEMUL_A64_SUBSI:
                case XXEMUL_A64_SUBSR:
                    cmp.left = op->kind == XXEMUL_A64_SUBSI ? xxemul_arm64_slot_get(state, n) : xxemul_arm64_x(emulator, n);
                    cmp.right = op->kind == XXEMUL_A64_SUBSI ? imm : xxemul_arm64_x(emulator, m);
                    cmp.width = (aux & 4u) ? 64u : 32u;
                    if (!(aux & 4u)) {
                        cmp.left = (uint32_t)cmp.left;
                        cmp.right = (uint32_t)cmp.right;
                    }
                    if (d != 31u) r[d] = (aux & 4u) ? cmp.left - cmp.right : (uint32_t)(cmp.left - cmp.right);
                    /* Retire the decoded branch only when the limit includes it. */
                    if (op->condition && i + 1u < count) {
                        const xxemul_arm_block_op *branch = &block->op[++i];
                        const unsigned condition = op->condition - 1u;
                        if (condition < 2u ? (cmp.left == cmp.right) != (int)condition :
                                             xxemul_arm_compare_condition(emulator, &cmp, condition)) {
                            target = branch->immediate;
                            goto jump;
                        }
                    }
                    break;
                case XXEMUL_A64_CSET:
                    r[d] = !xxemul_arm_compare_condition(emulator, &cmp, aux);
                    break;
                case XXEMUL_A64_CSELECT_ONES:
                    value = xxemul_arm_compare_condition(emulator, &cmp, aux) ? r[n] : UINT64_MAX;
                    r[d] = (op->flags & 2u) ? value : (uint32_t)value;
                    break;
                case XXEMUL_A64_SELECT:
                    if (xxemul_arm_compare_condition(emulator, &cmp, aux)) value = xxemul_arm64_x(emulator, n);
                    else {
                        value = xxemul_arm64_x(emulator, m);
                        if (op->flags & 1u) value = ~value;
                        if (op->flags & 4u) ++value;
                    }
                    xxemul_arm64_set(emulator, d, (op->flags & 2u) ? value : (uint32_t)value);
                    break;
                case XXEMUL_A64_MADD:
                    value = xxemul_arm64_x(emulator, n) * xxemul_arm64_x(emulator, m) + xxemul_arm64_x(emulator, aux);
                    xxemul_arm64_set(emulator, d, op->flags ? value : (uint32_t)value);
                    break;
                case XXEMUL_A64_ADDI_X: xxemul_arm64_slot_set(state, d, xxemul_arm64_slot_get(state, n) + imm); break;
                case XXEMUL_A64_ADDI_W: xxemul_arm64_slot_set(state, d, (uint32_t)(xxemul_arm64_slot_get(state, n) + imm)); break;
                case XXEMUL_A64_ADDI:
                    cmp.width = 0u;
                    value = xxemul_arm64_add(emulator, xxemul_arm64_slot_get(state, n), imm, 0u, aux & 4u, 1);
                    xxemul_arm64_set(emulator, d, value);
                    break;
                case XXEMUL_A64_ADD_X: r[d] = aux ? r[n] - r[m] : r[n] + r[m]; break;
                case XXEMUL_A64_ADD_W: r[d] = (uint32_t)(aux ? r[n] - r[m] : r[n] + r[m]); break;
                case XXEMUL_A64_LOGIC:
                case XXEMUL_A64_LOGICI:
                    value = xxemul_arm64_x(emulator, n);
                    right = op->kind == XXEMUL_A64_LOGIC ? xxemul_arm64_shift(xxemul_arm64_x(emulator, m), aux >> 3u, (unsigned)imm, aux & 4u) : imm;
                    value = (aux & 3u) == 1u ? value | right : (aux & 3u) == 2u ? value ^ right : value & right;
                    if (!(aux & 4u)) value = (uint32_t)value;
                    if (op->kind == XXEMUL_A64_LOGICI && (aux & 3u) != 3u) xxemul_arm64_set_sp(emulator, d, value);
                    else xxemul_arm64_set(emulator, d, value);
                    if ((aux & 3u) == 3u) {
                        cmp.width = 0u;
                        xxemul_arm64_logic_flags(emulator, value, aux & 4u);
                    }
                    break;
                case XXEMUL_A64_FIELD:
                    value = ((xxemul_arm64_x(emulator, n) >> m) & imm) << aux;
                    xxemul_arm64_set(emulator, d, value);
                    break;
                case XXEMUL_A64_LOAD_REG:
                    value = xxemul_arm64_x(emulator, m) & imm;
                    address = xxemul_arm64_slot_get(state, n) + (value << op->flags);
                    goto load;
                case XXEMUL_A64_LOAD_INDEX:
                    base = xxemul_arm64_slot_get(state, n);
                    address = base + (op->flags == 1u ? 0u : imm);
                    data = xxemul_arm64_cached_data(emulator, view, &cache.read, address, aux, 0);
                    if (data == NULL) goto stopped;
                    xxemul_arm64_set(emulator, d, xxemul_arm64_load(data, aux));
                    if (op->flags) xxemul_arm64_slot_set(state, n, base + imm);
                    break;
                case XXEMUL_A64_LOAD_W:
                    address = xxemul_arm64_slot_get(state, n) + imm;
                    data = xxemul_arm64_cached_data(emulator, view, &cache.read, address, 4u, 0);
                    if (data == NULL) goto stopped;
                    r[d] = xxemul_arm64_load(data, 4u);
                    break;
                case XXEMUL_A64_LOAD_B:
                    address = xxemul_arm64_slot_get(state, n) + imm;
                    data = xxemul_arm64_cached_data(emulator, view, &cache.read, address, 1u, 0);
                    if (data == NULL) goto stopped;
                    r[d] = *data;
                    break;
                case XXEMUL_A64_LOAD:
                    address = xxemul_arm64_slot_get(state, n) + imm;
                load:
                    data = xxemul_arm64_cached_data(emulator, view, &cache.read, address, aux, 0);
                    if (data == NULL) goto stopped;
                    xxemul_arm64_set(emulator, d, xxemul_arm64_load(data, aux));
                    break;
                case XXEMUL_A64_STORE_REG:
                    value = xxemul_arm64_x(emulator, m) & imm;
                    address = xxemul_arm64_slot_get(state, n) + (value << op->flags);
                    goto store;
                case XXEMUL_A64_STORE_POST_B:
                    address = xxemul_arm64_slot_get(state, n);
                    data = xxemul_arm64_cached_data(emulator, view, &cache.write, address, 1u, 1);
                    if (data == NULL) goto stopped;
                    *data = (uint8_t)r[d];
                    xxemul_arm64_slot_set(state, n, address + imm);
                    xxemul_arm_block_written(view, data, 1u);
                    if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    break;
                case XXEMUL_A64_STORE_INDEX:
                    base = xxemul_arm64_slot_get(state, n);
                    address = base + (op->flags == 1u ? 0u : imm);
                    data = xxemul_arm64_cached_data(emulator, view, &cache.write, address, aux, 1);
                    if (data == NULL) goto stopped;
                    xxemul_arm64_store(data, xxemul_arm64_x(emulator, d), aux);
                    if (op->flags) xxemul_arm64_slot_set(state, n, base + imm);
                    goto written;
                case XXEMUL_A64_STORE:
                    address = xxemul_arm64_slot_get(state, n) + imm;
                store:
                    data = xxemul_arm64_cached_data(emulator, view, &cache.write, address, aux, 1);
                    if (data == NULL) goto stopped;
                    xxemul_arm64_store(data, xxemul_arm64_x(emulator, d), aux);
                written:
                    xxemul_arm_block_written(view, data, aux);
                    if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    break;
                case XXEMUL_A64_B:
                    if (aux) r[30] = block_pc + (i + 1u) * 4u;
                    target = imm;
                    goto jump;
                case XXEMUL_A64_B_EQNE:
                    if (xxemul_arm_compare_equal(emulator, &cmp) == (int)aux) break;
                    target = imm;
                    goto jump;
                case XXEMUL_A64_BCOND:
                    if (!xxemul_arm_compare_condition(emulator, &cmp, aux)) break;
                    target = imm;
                    goto jump;
                case XXEMUL_A64_CB:
                    value = xxemul_arm64_x(emulator, d);
                    if (!(aux & 2u)) value = (uint32_t)value;
                    if ((value != 0u) != ((aux & 1u) != 0u)) break;
                    target = imm;
                    goto jump;
                case XXEMUL_A64_TB:
                    if (((xxemul_arm64_x(emulator, d) >> aux) & 1u) != m) break;
                    target = imm;
                    goto jump;
                case XXEMUL_A64_BR:
                    target = xxemul_arm64_x(emulator, n);
                    if (target & 3u) goto stopped;
                    if (aux) r[30] = block_pc + (i + 1u) * 4u;
                    goto jump;
                case XXEMUL_A64_IMMEDIATE:
                    xxemul_arm_settle_comparison(emulator, &cmp);
                    if (!xxemul_arm64_immediate(emulator, (uint32_t)imm, block_pc + i * 4u)) goto stopped;
                    break;
                case XXEMUL_A64_REGISTERS:
                    xxemul_arm_settle_comparison(emulator, &cmp);
                    if (!xxemul_arm64_registers(emulator, (uint32_t)imm)) goto stopped;
                    break;
                case XXEMUL_A64_FP:
                    /* The same functions as in a step, without its decoding. */
                    xxemul_arm_settle_comparison(emulator, &cmp);
                    if (!fp_scalar(emulator, (uint32_t)imm) && !fp_vector(emulator, (uint32_t)imm)) goto stopped;
                    break;
                case XXEMUL_A64_FP_ELEMENT:
                    fp_element_execute(emulator, aux, d, n, m, op->size, (unsigned)imm, op->flags);
                    break;
                case XXEMUL_A64_FP_FUSED:
                    fp_scalar_fused(emulator, d, n, m, op->size, op->flags, (unsigned)imm);
                    break;
                case XXEMUL_A64_FMUL_S: fp_scalar_arithmetic(emulator, d, n, m, 4, 0); break;
                case XXEMUL_A64_FDIV_S: fp_scalar_arithmetic(emulator, d, n, m, 4, 1); break;
                case XXEMUL_A64_FADD_S: fp_scalar_arithmetic(emulator, d, n, m, 4, 2); break;
                case XXEMUL_A64_FSUB_S: fp_scalar_arithmetic(emulator, d, n, m, 4, 3); break;
                case XXEMUL_A64_FMUL_D: fp_scalar_arithmetic(emulator, d, n, m, 8, 0); break;
                case XXEMUL_A64_FDIV_D: fp_scalar_arithmetic(emulator, d, n, m, 8, 1); break;
                case XXEMUL_A64_FADD_D: fp_scalar_arithmetic(emulator, d, n, m, 8, 2); break;
                case XXEMUL_A64_FSUB_D: fp_scalar_arithmetic(emulator, d, n, m, 8, 3); break;
                case XXEMUL_A64_FP_BINARY:
                    fp_scalar_binary(emulator, d, n, m, op->size, (unsigned)imm);
                    break;
                case XXEMUL_A64_FP_COMPARE:
                    cmp.width = 0u;
                    fp_scalar_compare(emulator, n, m, op->size, op->flags);
                    break;
                case XXEMUL_A64_FP_SCALAR:
                    fp_scalar_execute(emulator, aux, d, n, m, op->size, op->flags, (unsigned)imm);
                    break;
                case XXEMUL_A64_FCSEL: {
                    const unsigned from = xxemul_arm_compare_condition(emulator, &cmp, aux) ? n : m;
                    memmove(emulator->arm.v[d], emulator->arm.v[from], op->size);
                    memset(emulator->arm.v[d] + op->size, 0, 16u - op->size);
                    break;
                }
                case XXEMUL_A64_VECTOR_IMM:
                    arm_vec_immediate(emulator->arm.v[d], imm, aux, op->flags & ARM_VEC_QUAD ? 16u : 8u);
                    if (!(op->flags & ARM_VEC_QUAD)) memset(emulator->arm.v[d] + 8u, 0, 8u);
                    break;
                case XXEMUL_A64_COPY:
                    arm_vec_a64_move(emulator, d, n, m, aux, op->size, op->flags & ARM_VEC_QUAD ? 16u : 8u, (unsigned)imm);
                    break;
                case XXEMUL_A64_TABLE:
                    arm_vec_table(emulator->arm.v[d], (const uint8_t *)(const void *)&emulator->arm.v,
                                  emulator->arm.v[m], n, aux, op->size, 16u, op->flags);
                    break;
                case XXEMUL_A64_VECTOR:
                    arm_vec_execute(emulator->arm.v[d], emulator->arm.v[n], emulator->arm.v[m],
                                    op->condition, aux, op->size, op->flags, imm, 1);
                    break;
                case XXEMUL_A64_STRUCTURE:
                    if (!xxemul_arm_structure(emulator, view, op, 1)) goto stopped;
                    if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    break;
                case XXEMUL_A64_PAIR:
                    if (!xxemul_arm64_pair(emulator, view, &cache, op)) goto stopped;
                    if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    break;
                case XXEMUL_A64_PAIR_Q:
                    address = xxemul_arm64_x_sp(emulator, n) + imm;
                    data = xxemul_arm64_data(emulator, view, address, 32u, !op->flags);
                    if (data == NULL) goto stopped;
                    if (op->flags) {
                        memcpy(emulator->arm.v[d], data, 16u);
                        memcpy(emulator->arm.v[m], data + 16u, 16u);
                    } else {
                        memcpy(data, emulator->arm.v[d], 16u);
                        memcpy(data + 16u, emulator->arm.v[m], 16u);
                        xxemul_arm_block_written(view, data, 32u);
                        if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    }
                    break;
                case XXEMUL_A64_VECTOR_MEMORY: {
                    const unsigned size = op->size, flags = op->flags;
                    base = xxemul_arm64_x_sp(emulator, n);
                    address = base + (flags & 2u ? xxemul_arm64_x(emulator, m) << imm : imm);
                    data = xxemul_arm64_data(emulator, view, address, size, !(flags & 1u));
                    if (data == NULL) goto stopped;
                    if (flags & 1u) {
                        if (size == 8u) {
                            memcpy(emulator->arm.v[d], data, 8u);
                            memset(emulator->arm.v[d] + 8, 0, 8u);
                        } else {
                            memcpy(emulator->arm.v[d], data, 4u);
                            memset(emulator->arm.v[d] + 4, 0, 12u);
                        }
                    } else {
                        if (size == 8u) memcpy(data, emulator->arm.v[d], 8u);
                        else memcpy(data, emulator->arm.v[d], 4u);
                        xxemul_arm_block_written(view, data, size);
                        if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    }
                    break;
                }
                case XXEMUL_A64_MEMORY:
                    if (!xxemul_arm64_memory(emulator, view, (uint32_t)imm, block_pc + i * 4u)) goto stopped;
                    if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    break;
                default:
                    if (op->kind == XXEMUL_A64_SYS_READ && aux == 1u && fp_active)
                        arm_fp_accrue(state, fetestexcept(FE_ALL_EXCEPT));
                    if (op->kind == XXEMUL_A64_STOP || !xxemul_arm64_other(emulator, view, &cache, op)) goto stopped;
                    if (!view->block_length) { target = block_pc + (i + 1u) * 4u; goto jump; }
                    break;
            }
            continue;
        jump:
            ++i;
            pc = target;
            goto departed;
        }
        pc = block_pc + i * 4u;
    departed:
        done += i;
        i = 0u;
        if (done < limit && pc == block_pc && view->block_length) goto replay;
    }
stopped:
    if (fp_active) arm_fp_end(state, &saved);
    xxemul_arm_settle_comparison(emulator, &cmp);
    *at = pc + i * 4u;
    return done + i;
}

#include "xxemul_arm32_fast.inc"

uint64_t xxemul_arm64_run_fast(xxemul *emulator, uint64_t limit)
{
    xxemul_arm64_view view;
    uint64_t pc = emulator->arm.pc, done;

    if (emulator->halted || emulator->memory_hook != NULL || emulator->step_trace >= 0) return 0u;
    if (emulator->cpu_id != CDISASM_ARM_CPU_ANY) return 0u; /* a named processor lacks instructions done here */
    view.block_start = 0u;
    view.block_length = 0u;
    view.flat = 0;
    view.paged = 0;
#if XXEMUL_ENABLE_ELF
    view.linux_process = NULL;
#endif
#if XXEMUL_ENABLE_DARWIN
    if (emulator->darwin != NULL) {
        if (emulator->windows != NULL || emulator->linux_process != NULL || emulator->elf_primary != NULL) return 0u;
        view.flat = 1;
    } else
#endif
#if XXEMUL_ENABLE_ELF
    if (emulator->linux_process != NULL) {
        if (emulator->windows != NULL || !xxemul_elf_primary_quiet(emulator)) return 0u;
        view.linux_process = emulator->linux_process;
        memset(view.range, 0, sizeof(view.range));
        view.next = 0u;
        view.hot = 0u;
    } else if (emulator->elf_primary != NULL) return 0u;
    else if (emulator->arm_flat && emulator->windows == NULL) view.flat = 1;
    else
#endif
    {
#if XXEMUL_ENABLE_WINDOWS
        if (!xxemul_windows_fast_begin_arm(emulator->windows, &view.windows)) return 0u;
        view.paged = 1;
#else
        return 0u;
#endif
    }

    if (emulator->mode != XXEMUL_MODE_ARM_A64) {
        xxemul_arm32_run run;
        if (view.flat) return 0u;
        run.view = view;
        done = xxemul_arm32_run_fast(emulator, &run, limit);
        pc = emulator->arm.pc;
        goto stopped;
    }
    done = xxemul_arm64_run_blocks(emulator, &view, &pc, limit);
stopped:
    if (done != 0u) {
        emulator->arm.pc = pc;
        emulator->x86_rep_partial = 0;
        emulator->x86_fetching = 0u;
        emulator->windows_native_policy_locked = 1u;
#if XXEMUL_ENABLE_WINDOWS
        if (emulator->windows != NULL) {
            emulator->fault_address_valid = 0;
            emulator->windows_exception_code = 0;
            xxemul_windows_fast_commit_arm(emulator->windows, done);
        }
#endif
    }
    return done;
}
#endif /* XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN */

static xxemul_arm_decode_cache_entry *xxemul_arm_cache(xxemul *emulator)
{
    /* An ARM emulator has no x86 cache; its slot holds this one. */
    if (emulator->x86_decode_cache == NULL) {
#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN
        /* Room for the A64 blocks in every mode, so that no change of the mode
         * can index past the end. A32 never touches the rest. */
        const size_t size = XXEMUL_ARM_BLOCKS_OFFSET + (size_t)XXEMUL_ARM64_BLOCK_SLOTS * sizeof(xxemul_arm_block);
#else
        const size_t size = XXEMUL_ARM_DECODE_CACHE_SIZE * sizeof(xxemul_arm_decode_cache_entry);
#endif
        emulator->x86_decode_cache = (xxemul_x86_decode_cache_entry *)xx_mem_calloc(1u, size);
    }
    return (xxemul_arm_decode_cache_entry *)(void *)emulator->x86_decode_cache;
}
