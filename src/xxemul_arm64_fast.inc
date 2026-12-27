/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Fast path for ordinary A64 instructions of Windows, Linux and macOS guests,
 * included by xxemul_arm.c. The instruction word is decoded directly. Whatever is not
 * plain integer work inside ordinary memory ends the run, with the machine as it
 * was before that instruction, and is left to xxemul_step(). */
#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN
typedef struct xxemul_arm64_view {
    int flat; /* macOS: one region without permissions */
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
    unsigned next;
#endif
} xxemul_arm64_view;

#if XXEMUL_ENABLE_ELF
static const struct xxemul_arm64_range *xxemul_arm64_linux_range(xxemul_arm64_view *view, uint64_t address)
{
    unsigned i;
    struct xxemul_arm64_range *range;

    for (i = 0u; i < 4u; ++i)
        if (address >= view->range[i].low && address < view->range[i].high) return &view->range[i];
    range = &view->range[view->next++ & 3u];
    if (xxemul_linux_fast_range(view->linux_process, address, &range->low, &range->high, &range->data, &range->writable)) return range;
    range->low = range->high = 0u;
    return NULL;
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
    {
        const uint64_t offset = address - emulator->region_address;
        const xxemul_windows_page *page;
        uint32_t protect;

        if (offset >= view->windows.span || (offset & 4095u) + size > 4096u) return NULL;
        page = &view->windows.pages[offset >> 12u];
        protect = page->protect & 0x1ffu; /* bit 8 is PAGE_GUARD */
        if (page->state != 0x1000u || !(protect & (writing ? 0x44u : 0x66u)) || (protect & (protect - 1u))) return NULL;
        if (address - (XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS - 15u) < (uint64_t)XXEMUL_WINDOWS_KUSER_SHARED_SIZE + 15u) return NULL;
        return emulator->region_data + (size_t)offset;
    }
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
    for (unsigned i = 0u; i < size; ++i) data[i] = (uint8_t)(value >> (i * 8u));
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
static inline int xxemul_arm64_registers(xxemul *emulator, uint32_t word)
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

static inline int xxemul_arm64_immediate(xxemul *emulator, uint32_t word, uint64_t pc)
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
static inline int xxemul_arm64_memory(xxemul *emulator, xxemul_arm64_view *view, uint32_t word, uint64_t pc)
{
    const unsigned t = word & 31u, n = (word >> 5u) & 31u;
    uint64_t address, base, value;
    uint8_t *data;
    int writeback = 0;

    if ((word >> 26u) & 1u) return 0; /* vector registers */
    if ((word & UINT32_C(0x38000000)) == UINT32_C(0x28000000)) { /* pairs */
        const unsigned t2 = (word >> 10u) & 31u, operation = word >> 30u, mode = (word >> 23u) & 3u, size = operation == 2u ? 8u : 4u;
        const int load = (word >> 22u) & 1u;
        const uint64_t offset = xxemul_arm64_extend((word >> 15u) & 127u, 7u) * size;
        if (operation == 3u || mode == 0u || (operation == 1u && !load)) return 0;
        writeback = mode != 2u;
        if ((load && t == t2) || (writeback && n != 31u && (n == t || n == t2))) return 0;
        base = xxemul_arm64_x_sp(emulator, n);
        address = mode == 1u ? base : base + offset;
        data = xxemul_arm64_data(emulator, view, address, size * 2u, !load);
        if (data == NULL) return 0;
        if (load) {
            uint64_t second = xxemul_arm64_load(data + size, size);
            value = xxemul_arm64_load(data, size);
            if (operation == 1u) {
                value = xxemul_arm64_extend(value, 32u);
                second = xxemul_arm64_extend(second, 32u);
            }
            xxemul_arm64_set(emulator, t, value);
            xxemul_arm64_set(emulator, t2, second);
        } else {
            const uint64_t second = xxemul_arm64_x(emulator, t2);
            xxemul_arm64_store(data, xxemul_arm64_x(emulator, t), size);
            xxemul_arm64_store(data + size, second, size);
        }
        if (writeback) xxemul_arm64_set_sp(emulator, n, base + offset);
        return 1;
    }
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
#if XXEMUL_ENABLE_DARWIN
    if (view->flat) {
        if (pc < emulator->region_address || emulator->region_size < 4u || pc - emulator->region_address > emulator->region_size - 4u) return 0;
        *code_low = emulator->region_address;
        *code_high = emulator->region_address + emulator->region_size - 3u;
        if (!xxemul_darwin_fast_code(emulator->darwin, pc, code_low, code_high)) return 0;
        *code = emulator->region_data + (size_t)(*code_low - emulator->region_address);
    } else
#endif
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

#include "xxemul_arm32_fast.inc"

uint64_t xxemul_arm64_run_fast(xxemul *emulator, uint64_t limit)
{
    xxemul_arm64_view view;
    const uint8_t *code = NULL; /* host address of code_low */
    uint64_t pc = emulator->arm.pc, done = 0u, code_low = 1u, code_high = 0u;

    if (emulator->halted || emulator->memory_hook != NULL || emulator->step_trace >= 0) return 0u;
    view.flat = 0;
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
    } else if (emulator->elf_primary != NULL) return 0u;
    else
#endif
    {
#if XXEMUL_ENABLE_WINDOWS
        if (!xxemul_windows_fast_begin_arm(emulator->windows, &view.windows)) return 0u;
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
    while (done < limit) {
        uint32_t word;
        uint64_t next = pc + 4u;

        if ((pc < code_low || pc >= code_high) && ((pc & 3u) != 0u || !xxemul_arm64_code(emulator, &view, pc, &code_low, &code_high, &code))) break;
        word = (uint32_t)xxemul_arm64_load(code + (size_t)(pc - code_low), 4u);

        switch ((word >> 25u) & 15u) {
            case 8u:
            case 9u:
                if (!xxemul_arm64_immediate(emulator, word, pc)) goto stopped;
                break;
            case 5u:
            case 13u:
                if (!xxemul_arm64_registers(emulator, word)) goto stopped;
                break;
            case 4u:
            case 6u:
            case 12u:
            case 14u:
                if (!xxemul_arm64_memory(emulator, &view, word, pc)) goto stopped;
                break;
            case 10u:
            case 11u:
                if ((word & UINT32_C(0x7c000000)) == UINT32_C(0x14000000)) { /* B, BL */
                    if (word >> 31u) emulator->arm.gpr[30] = next;
                    next = pc + xxemul_arm64_extend(word & UINT32_C(0x3ffffff), 26u) * 4u;
                } else if ((word & UINT32_C(0xff000010)) == UINT32_C(0x54000000)) {
                    if (xxemul_arm64_condition(emulator->arm.pstate, word & 15u)) next = pc + xxemul_arm64_extend((word >> 5u) & 0x7ffffu, 19u) * 4u;
                } else if ((word & UINT32_C(0x7e000000)) == UINT32_C(0x34000000)) { /* CBZ, CBNZ */
                    const uint64_t value = xxemul_arm64_x(emulator, word & 31u) & (word >> 31u ? UINT64_MAX : UINT32_MAX);
                    if ((value != 0u) == (((word >> 24u) & 1u) != 0u)) next = pc + xxemul_arm64_extend((word >> 5u) & 0x7ffffu, 19u) * 4u;
                } else if ((word & UINT32_C(0x7e000000)) == UINT32_C(0x36000000)) { /* TBZ, TBNZ */
                    const unsigned bit = (word >> 31u) << 5u | ((word >> 19u) & 31u);
                    if (((xxemul_arm64_x(emulator, word & 31u) >> bit) & 1u) == ((word >> 24u) & 1u)) next = pc + xxemul_arm64_extend((word >> 5u) & 0x3fffu, 14u) * 4u;
                } else if ((word & UINT32_C(0xff9ffc1f)) == UINT32_C(0xd61f0000) && ((word >> 21u) & 3u) != 3u) { /* BR, BLR, RET */
                    const uint64_t target = xxemul_arm64_x(emulator, (word >> 5u) & 31u);
                    if ((target & 3u) != 0u) goto stopped;
                    if (((word >> 21u) & 3u) == 1u) emulator->arm.gpr[30] = next;
                    next = target;
                } else if (word != UINT32_C(0xd503201f)) goto stopped; /* NOP */
                break;
            default: goto stopped;
        }
        pc = next;
        ++done;
    }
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
