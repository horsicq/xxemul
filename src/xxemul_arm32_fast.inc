/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Fast path for ordinary A32 and T32 instructions of Windows and Linux guests,
 * included by xxemul_arm.c after xxemul_arm64_fast.inc, whose memory view it
 * uses. The same contract holds: whatever is not plain integer work inside
 * ordinary memory ends the run before that instruction, for xxemul_step(). */
#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN
#define XXEMUL_ARM32_NZCV (XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z | XXEMUL_ARM_FLAG_C | XXEMUL_ARM_FLAG_V)

/* What became of an instruction. */
enum { XXEMUL_ARM32_STOP = 0, XXEMUL_ARM32_NEXT = 1, XXEMUL_ARM32_JUMP = 2 };

typedef struct xxemul_arm32_run {
    xxemul_arm64_view view;
    uint32_t pc;     /* of the current instruction */
    uint32_t target; /* of a jump; bit 0 selects Thumb */
} xxemul_arm32_run;

static inline uint32_t xxemul_arm32_r(const xxemul *emulator, unsigned index) { return (uint32_t)(index == 13u ? emulator->arm.sp : emulator->arm.gpr[index]); }
static inline void xxemul_arm32_set(xxemul *emulator, unsigned index, uint32_t value)
{
    if (index == 13u) emulator->arm.sp = value;
    else emulator->arm.gpr[index] = value;
}
static inline unsigned xxemul_arm32_carry(const xxemul *emulator) { return (emulator->arm.pstate >> 29u) & 1u; }

/* Shift by 0 to 255; carry keeps its value when the amount is 0. */
static inline uint32_t xxemul_arm32_shift(uint32_t value, unsigned kind, unsigned amount, unsigned *carry)
{
    if (amount == 0u) return value;
    switch (kind) {
        case 0u:
            *carry = amount <= 32u ? (value >> (32u - amount)) & 1u : 0u;
            return amount < 32u ? value << amount : 0u;
        case 1u:
            *carry = amount <= 32u ? (value >> (amount - 1u)) & 1u : 0u;
            return amount < 32u ? value >> amount : 0u;
        case 2u:
            if (amount > 32u) amount = 32u;
            *carry = (value >> (amount - 1u)) & 1u;
            if (amount == 32u) return value >> 31u ? UINT32_MAX : 0u;
            return value >> 31u ? ~(~value >> amount) : value >> amount;
        default:
            amount &= 31u;
            if (amount != 0u) value = value >> amount | value << (32u - amount);
            *carry = value >> 31u;
            return value;
    }
}

/* A register operand with a constant shift: 0 means 32 for LSR and ASR, and RRX for ROR. */
static inline uint32_t xxemul_arm32_operand(const xxemul *emulator, uint32_t value, unsigned kind, unsigned amount, unsigned *carry)
{
    if (amount == 0u && kind != 0u) {
        if (kind == 3u) {
            const uint32_t result = xxemul_arm32_carry(emulator) << 31u | value >> 1u;
            *carry = value & 1u;
            return result;
        }
        amount = 32u;
    }
    return xxemul_arm32_shift(value, kind, amount, carry);
}

static inline void xxemul_arm32_logic_flags(xxemul *emulator, uint32_t result, unsigned carry)
{
    emulator->arm.pstate = (emulator->arm.pstate & ~(XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z | XXEMUL_ARM_FLAG_C)) | (result & XXEMUL_ARM_FLAG_N) |
                           (result == 0u ? XXEMUL_ARM_FLAG_Z : 0u) | (carry ? XXEMUL_ARM_FLAG_C : 0u);
}

/* The A32 data-processing operations, and 16 for ORN. Those from 8 to 11 only
 * set flags, and their result is not to be stored. */
static inline uint32_t xxemul_arm32_alu(xxemul *emulator, unsigned operation, uint32_t left, uint32_t right, int flags, unsigned carry)
{
    uint32_t result;
    switch (operation) {
        case 2u:
        case 10u: return (uint32_t)xxemul_arm64_add(emulator, left, ~right, 1u, 0, flags);
        case 3u: return (uint32_t)xxemul_arm64_add(emulator, right, ~left, 1u, 0, flags);
        case 4u:
        case 11u: return (uint32_t)xxemul_arm64_add(emulator, left, right, 0u, 0, flags);
        case 5u: return (uint32_t)xxemul_arm64_add(emulator, left, right, xxemul_arm32_carry(emulator), 0, flags);
        case 6u: return (uint32_t)xxemul_arm64_add(emulator, left, ~right, xxemul_arm32_carry(emulator), 0, flags);
        case 7u: return (uint32_t)xxemul_arm64_add(emulator, right, ~left, xxemul_arm32_carry(emulator), 0, flags);
        case 0u:
        case 8u: result = left & right; break;
        case 1u:
        case 9u: result = left ^ right; break;
        case 12u: result = left | right; break;
        case 13u: result = right; break;
        case 14u: result = left & ~right; break;
        case 15u: result = ~right; break;
        default: result = left | ~right; break;
    }
    if (flags) xxemul_arm32_logic_flags(emulator, result, carry);
    return result;
}

static inline int xxemul_arm32_load(const xxemul *emulator, xxemul_arm32_run *run, uint32_t address, unsigned size, int is_signed, uint32_t *value)
{
    const uint8_t *data = xxemul_arm64_data(emulator, &run->view, address, size, 0);
    if (data == NULL) return 0;
    *value = (uint32_t)xxemul_arm64_load(data, size);
    if (is_signed && size < 4u) *value = (uint32_t)xxemul_arm64_extend(*value, size * 8u);
    return 1;
}

static inline int xxemul_arm32_save(const xxemul *emulator, xxemul_arm32_run *run, uint32_t address, unsigned size, uint32_t value)
{
    uint8_t *data = xxemul_arm64_data(emulator, &run->view, address, size, 1);
    if (data == NULL) return 0;
    xxemul_arm64_store(data, value, size);
    return 1;
}

/* A jump that may change the instruction set. */
static inline int xxemul_arm32_exchange(xxemul_arm32_run *run, uint32_t target)
{
    if ((target & 3u) == 2u) return XXEMUL_ARM32_STOP;
    run->target = target;
    return XXEMUL_ARM32_JUMP;
}

/* Load or store R0-R12, LR and, for a load, PC from ascending addresses. */
static int xxemul_arm32_multiple(xxemul *emulator, xxemul_arm32_run *run, unsigned base_register, unsigned list, int up, int before, int writeback, int load)
{
    unsigned count = 0u, index;
    const uint32_t base = xxemul_arm32_r(emulator, base_register);
    uint32_t address, target = 0u;
    uint8_t *data;

    for (index = list; index != 0u; index &= index - 1u) ++count;
    if (count == 0u || (list & (load ? 0x2000u : 0xa000u)) != 0u || (writeback && ((list >> base_register) & 1u))) return XXEMUL_ARM32_STOP;
    address = up ? base + (before ? 4u : 0u) : base - count * 4u + (before ? 0u : 4u);
    if (address > UINT32_MAX - count * 4u) return XXEMUL_ARM32_STOP;
    data = xxemul_arm64_data(emulator, &run->view, address, count * 4u, !load);
    if (data == NULL) return XXEMUL_ARM32_STOP;
    if (load && (list >> 15u) != 0u) {
        target = (uint32_t)xxemul_arm64_load(data + (count - 1u) * 4u, 4u);
        if ((target & 3u) == 2u) return XXEMUL_ARM32_STOP;
    }
    for (index = 0u; index < 15u; ++index)
        if ((list >> index) & 1u) {
            if (load) emulator->arm.gpr[index] = xxemul_arm64_load(data, 4u);
            else xxemul_arm64_store(data, emulator->arm.gpr[index], 4u);
            data += 4;
        }
    if (writeback) xxemul_arm32_set(emulator, base_register, up ? base + count * 4u : base - count * 4u);
    if ((list >> 15u) == 0u) return XXEMUL_ARM32_NEXT;
    run->target = target;
    return XXEMUL_ARM32_JUMP;
}

static inline uint32_t xxemul_arm32_reverse(uint32_t value, unsigned kind)
{
    switch (kind) {
        case 0u: return value >> 24u | (value >> 8u & 0xff00u) | (value << 8u & 0xff0000u) | value << 24u;
        case 1u: return (value >> 8u & 0xff00ffu) | (value << 8u & 0xff00ff00u);
        default: return (uint32_t)xxemul_arm64_extend((value >> 8u & 0xffu) | (value << 8u & 0xff00u), 16u);
    }
}

static inline uint32_t xxemul_arm32_divide(uint32_t left, uint32_t right, int is_signed)
{
    if (right == 0u) return 0u;
    if (!is_signed) return left / right;
    if (right == UINT32_MAX) return 0u - left;
    return (uint32_t)((int32_t)left / (int32_t)right);
}

/* UMULL, UMLAL, SMULL and SMLAL. */
static void xxemul_arm32_multiply_long(xxemul *emulator, unsigned low, unsigned high, uint32_t left, uint32_t right, int is_signed, int add, int flags)
{
    uint64_t result = is_signed ? (uint64_t)((int64_t)(int32_t)left * (int32_t)right) : (uint64_t)left * right;
    if (add) result += (uint64_t)xxemul_arm32_r(emulator, high) << 32u | xxemul_arm32_r(emulator, low);
    emulator->arm.gpr[low] = (uint32_t)result;
    emulator->arm.gpr[high] = result >> 32u;
    if (flags)
        emulator->arm.pstate = (emulator->arm.pstate & ~(XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z)) | (result >> 63u ? XXEMUL_ARM_FLAG_N : 0u) |
                               (result == 0u ? XXEMUL_ARM_FLAG_Z : 0u);
}

static inline void xxemul_arm32_nz(xxemul *emulator, uint32_t result)
{
    emulator->arm.pstate = (emulator->arm.pstate & ~(XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z)) | (result & XXEMUL_ARM_FLAG_N) | (result == 0u ? XXEMUL_ARM_FLAG_Z : 0u);
}

/* SBFX and UBFX, or BFI and BFC (source 15 is zero). */
static inline uint32_t xxemul_arm32_extract(uint32_t value, unsigned low, unsigned width, int is_signed)
{
    value >>= low;
    return is_signed ? (uint32_t)xxemul_arm64_extend(value, width) : value & (uint32_t)xxemul_arm64_ones(width);
}
static inline uint32_t xxemul_arm32_insert(uint32_t old, uint32_t value, unsigned low, unsigned high)
{
    const uint32_t mask = (uint32_t)xxemul_arm64_ones(high - low + 1u) << low;
    return (old & ~mask) | (value << low & mask);
}

/* ---- A32 ---- */
#define XXEMUL_ARM32_IF_CONDITION                                                                                     \
    if (!passed) return XXEMUL_ARM32_NEXT

static int xxemul_arm32_a32(xxemul *emulator, xxemul_arm32_run *run, uint32_t word)
{
    const unsigned rn = (word >> 16u) & 15u, rd = (word >> 12u) & 15u, rs = (word >> 8u) & 15u, rm = word & 15u;
    const uint32_t pc = run->pc + 8u;
    const int passed = word >> 28u == 14u || xxemul_arm64_condition(emulator->arm.pstate, word >> 28u);
    unsigned carry = xxemul_arm32_carry(emulator);
    uint32_t value, address;

    if (word >> 28u == 15u) return XXEMUL_ARM32_STOP;
    switch ((word >> 25u) & 7u) {
        case 0u:
            if ((word & 0x90u) == 0x90u) {
                const unsigned kind = (word >> 5u) & 3u;
                if (kind == 0u) {
                    /* MUL, MLA and the long ones: here rn is the destination. */
                    if (rm == 15u || rs == 15u || rn == 15u || rd == 15u || rm == 13u || rs == 13u || rn == 13u || rd == 13u) return XXEMUL_ARM32_STOP;
                    if ((word & 0x0fc00000u) == 0u) {
                        if (!((word >> 21u) & 1u) && rd != 0u) return XXEMUL_ARM32_STOP;
                        XXEMUL_ARM32_IF_CONDITION;
                        value = xxemul_arm32_r(emulator, rm) * xxemul_arm32_r(emulator, rs) + ((word >> 21u) & 1u ? xxemul_arm32_r(emulator, rd) : 0u);
                        emulator->arm.gpr[rn] = value;
                        if ((word >> 20u) & 1u) xxemul_arm32_nz(emulator, value);
                        return XXEMUL_ARM32_NEXT;
                    }
                    if ((word & 0x0f800000u) != 0x00800000u || rn == rd) return XXEMUL_ARM32_STOP;
                    XXEMUL_ARM32_IF_CONDITION;
                    xxemul_arm32_multiply_long(emulator, rd, rn, xxemul_arm32_r(emulator, rm), xxemul_arm32_r(emulator, rs), (word >> 22u) & 1u, (word >> 21u) & 1u,
                                               (word >> 20u) & 1u);
                    return XXEMUL_ARM32_NEXT;
                }
                {
                    /* LDRH, STRH, LDRSB, LDRSH, LDRD, STRD */
                    const int before = (word >> 24u) & 1u, writeback = !before || ((word >> 21u) & 1u), load = (word >> 20u) & 1u, pair = !load && kind != 1u;
                    const unsigned size = kind == 2u && load ? 1u : 2u;
                    uint32_t offset;
                    if (!before && ((word >> 21u) & 1u)) return XXEMUL_ARM32_STOP;
                    if (rd == 15u || rd == 13u || (writeback && (rn == 15u || rn == rd))) return XXEMUL_ARM32_STOP;
                    if (pair && ((rd & 1u) || rd >= 12u || (writeback && rn == rd + 1u))) return XXEMUL_ARM32_STOP;
                    if ((word >> 22u) & 1u) offset = rs << 4u | rm;
                    else {
                        if (rs != 0u || rm == 15u || rm == 13u || rn == 15u || (pair && kind == 2u && (rm == rd || rm == rd + 1u))) return XXEMUL_ARM32_STOP;
                        offset = xxemul_arm32_r(emulator, rm);
                    }
                    XXEMUL_ARM32_IF_CONDITION;
                    value = rn == 15u ? pc : xxemul_arm32_r(emulator, rn);
                    offset = (word >> 23u) & 1u ? value + offset : value - offset;
                    address = before ? offset : value;
                    if (pair) {
                        uint8_t *data;
                        if (address > UINT32_MAX - 8u || (data = xxemul_arm64_data(emulator, &run->view, address, 8u, kind == 3u)) == NULL) return XXEMUL_ARM32_STOP;
                        if (kind == 3u) {
                            xxemul_arm64_store(data, emulator->arm.gpr[rd], 4u);
                            xxemul_arm64_store(data + 4, emulator->arm.gpr[rd + 1u], 4u);
                        } else {
                            emulator->arm.gpr[rd] = xxemul_arm64_load(data, 4u);
                            emulator->arm.gpr[rd + 1u] = xxemul_arm64_load(data + 4, 4u);
                        }
                    } else if (load) {
                        if (!xxemul_arm32_load(emulator, run, address, size, kind != 1u, &value)) return XXEMUL_ARM32_STOP;
                        emulator->arm.gpr[rd] = value;
                    } else if (!xxemul_arm32_save(emulator, run, address, 2u, (uint32_t)emulator->arm.gpr[rd])) return XXEMUL_ARM32_STOP;
                    if (writeback) xxemul_arm32_set(emulator, rn, offset);
                    return XXEMUL_ARM32_NEXT;
                }
            }
            if ((word & 0x01900000u) == 0x01000000u) {
                if ((word & 0x0fffffd0u) == 0x012fff10u) { /* BX, BLX */
                    if (rm == 15u) return XXEMUL_ARM32_STOP;
                    XXEMUL_ARM32_IF_CONDITION;
                    address = xxemul_arm32_r(emulator, rm);
                    if ((address & 3u) == 2u) return XXEMUL_ARM32_STOP;
                    if ((word >> 5u) & 1u) emulator->arm.gpr[14] = run->pc + 4u;
                    return xxemul_arm32_exchange(run, address);
                }
                if ((word & 0x0fff0ff0u) == 0x016f0f10u && rd != 15u && rm != 15u && rd != 13u && rm != 13u) { /* CLZ */
                    unsigned count = 0u;
                    XXEMUL_ARM32_IF_CONDITION;
                    value = xxemul_arm32_r(emulator, rm);
                    while (count < 32u && !(value >> 31u)) { value <<= 1u; ++count; }
                    emulator->arm.gpr[rd] = count;
                    return XXEMUL_ARM32_NEXT;
                }
                return XXEMUL_ARM32_STOP;
            }
            if ((word >> 4u) & 1u) { /* shifted by a register */
                if (rm == 15u || rs == 15u || rn == 15u || rd == 15u) return XXEMUL_ARM32_STOP;
                value = xxemul_arm32_shift(xxemul_arm32_r(emulator, rm), (word >> 5u) & 3u, xxemul_arm32_r(emulator, rs) & 255u, &carry);
            } else value = xxemul_arm32_operand(emulator, rm == 15u ? pc : xxemul_arm32_r(emulator, rm), (word >> 5u) & 3u, (word >> 7u) & 31u, &carry);
            goto data_processing;
        case 1u:
            if ((word & 0x01900000u) == 0x01000000u) {
                if ((word & 0x0fffffffu) == 0x0320f000u) return XXEMUL_ARM32_NEXT; /* NOP */
                if ((word & 0x00300000u) != 0u || rd == 15u || rd == 13u) return XXEMUL_ARM32_STOP;
                XXEMUL_ARM32_IF_CONDITION;
                value = rn << 12u | (word & 0xfffu); /* MOVW, MOVT */
                emulator->arm.gpr[rd] = (word >> 22u) & 1u ? value << 16u | (xxemul_arm32_r(emulator, rd) & 0xffffu) : value;
                return XXEMUL_ARM32_NEXT;
            }
            value = xxemul_arm32_shift(word & 255u, 3u, rs * 2u, &carry);
        data_processing: {
            const unsigned operation = (word >> 21u) & 15u;
            const int only_flags = operation - 8u < 4u, one_operand = operation == 13u || operation == 15u;
            /* A jump by an ordinary instruction is left to the slow path. */
            if ((only_flags ? rd != 0u : rd == 15u) || (one_operand && rn != 0u)) return XXEMUL_ARM32_STOP;
            if (operation == 13u && rd == 0u && rm == 15u && !((word >> 25u) & 1u)) return XXEMUL_ARM32_STOP; /* the slow path has its own MOV R0, PC */
            XXEMUL_ARM32_IF_CONDITION;
            value = xxemul_arm32_alu(emulator, operation, rn == 15u ? pc : xxemul_arm32_r(emulator, rn), value, (word >> 20u) & 1u, carry);
            if (!only_flags) xxemul_arm32_set(emulator, rd, value);
            return XXEMUL_ARM32_NEXT;
        }
        case 3u:
            if ((word >> 4u) & 1u) {
                const unsigned operation = (word >> 20u) & 31u;
                if (rm == 13u || rd == 13u || rn == 13u) return XXEMUL_ARM32_STOP;
                if ((word & 0x0f8003f0u) == 0x06800070u && (operation & 3u) >= 2u && rm != 15u && rd != 15u) { /* SXTB, SXTH, UXTB, UXTH, also with add */
                    const unsigned bits = operation & 1u ? 16u : 8u;
                    XXEMUL_ARM32_IF_CONDITION;
                    value = xxemul_arm32_shift(xxemul_arm32_r(emulator, rm), 3u, (word >> 10u & 3u) * 8u, &carry);
                    value = xxemul_arm32_extract(value, 0u, bits, !(operation & 4u));
                    emulator->arm.gpr[rd] = (uint32_t)(value + (rn == 15u ? 0u : xxemul_arm32_r(emulator, rn)));
                    return XXEMUL_ARM32_NEXT;
                }
                if ((word & 0x0fa00070u) == 0x07a00050u && rm != 15u && rd != 15u) { /* SBFX, UBFX: rn is part of the width */
                    const unsigned low = (word >> 7u) & 31u, width = ((word >> 16u) & 31u) + 1u;
                    if (low + width > 32u) return XXEMUL_ARM32_STOP;
                    XXEMUL_ARM32_IF_CONDITION;
                    emulator->arm.gpr[rd] = xxemul_arm32_extract(xxemul_arm32_r(emulator, rm), low, width, !((word >> 22u) & 1u));
                    return XXEMUL_ARM32_NEXT;
                }
                if ((word & 0x0fe00070u) == 0x07c00010u && rd != 15u) { /* BFI, BFC */
                    const unsigned low = (word >> 7u) & 31u, high = (word >> 16u) & 31u;
                    if (high < low) return XXEMUL_ARM32_STOP;
                    XXEMUL_ARM32_IF_CONDITION;
                    emulator->arm.gpr[rd] = xxemul_arm32_insert(xxemul_arm32_r(emulator, rd), rm == 15u ? 0u : xxemul_arm32_r(emulator, rm), low, high);
                    return XXEMUL_ARM32_NEXT;
                }
                if ((word & 0x0fd0f0f0u) == 0x0710f010u && rm != 15u && rs != 15u && rs != 13u && rn != 15u) { /* SDIV, UDIV into rn */
                    XXEMUL_ARM32_IF_CONDITION;
                    emulator->arm.gpr[rn] = xxemul_arm32_divide(xxemul_arm32_r(emulator, rm), xxemul_arm32_r(emulator, rs), !((word >> 21u) & 1u));
                    return XXEMUL_ARM32_NEXT;
                }
                if (((word & 0x0fff0f70u) == 0x06bf0f30u || (word & 0x0fff0ff0u) == 0x06ff0fb0u) && rm != 15u && rd != 15u) { /* REV, REV16, REVSH */
                    XXEMUL_ARM32_IF_CONDITION;
                    emulator->arm.gpr[rd] = xxemul_arm32_reverse(xxemul_arm32_r(emulator, rm), (word >> 22u) & 1u ? 2u : (word >> 7u) & 1u);
                    return XXEMUL_ARM32_NEXT;
                }
                return XXEMUL_ARM32_STOP;
            }
            /* fall through */
        case 2u: {
            const int before = (word >> 24u) & 1u, writeback = !before || ((word >> 21u) & 1u), load = (word >> 20u) & 1u;
            const unsigned size = (word >> 22u) & 1u ? 1u : 4u;
            uint32_t offset;
            if (!before && ((word >> 21u) & 1u)) return XXEMUL_ARM32_STOP;
            if ((writeback && (rn == 15u || rn == rd)) || rd == 13u || (rd == 15u && !(load && size == 4u))) return XXEMUL_ARM32_STOP;
            if ((word >> 25u) & 1u) {
                if (rm == 15u || rm == 13u || rn == 15u) return XXEMUL_ARM32_STOP;
                offset = xxemul_arm32_operand(emulator, xxemul_arm32_r(emulator, rm), (word >> 5u) & 3u, (word >> 7u) & 31u, &carry);
            } else offset = word & 0xfffu;
            XXEMUL_ARM32_IF_CONDITION;
            value = rn == 15u ? pc : xxemul_arm32_r(emulator, rn);
            offset = (word >> 23u) & 1u ? value + offset : value - offset;
            address = before ? offset : value;
            if (load) {
                if (!xxemul_arm32_load(emulator, run, address, size, 0, &value) || (rd == 15u && (value & 3u) == 2u)) return XXEMUL_ARM32_STOP;
                if (rd != 15u) emulator->arm.gpr[rd] = value;
            } else if (!xxemul_arm32_save(emulator, run, address, size, (uint32_t)emulator->arm.gpr[rd])) return XXEMUL_ARM32_STOP;
            if (writeback) xxemul_arm32_set(emulator, rn, offset);
            return load && rd == 15u ? xxemul_arm32_exchange(run, value) : XXEMUL_ARM32_NEXT;
        }
        case 4u:
            if (((word >> 22u) & 1u) || rn == 15u) return XXEMUL_ARM32_STOP;
            if ((word & 0xffffu) == 0u || (((word >> 21u) & 1u) && ((word >> rn) & 1u))) return XXEMUL_ARM32_STOP;
            XXEMUL_ARM32_IF_CONDITION;
            return xxemul_arm32_multiple(emulator, run, rn, word & 0xffffu, (word >> 23u) & 1u, (word >> 24u) & 1u, (word >> 21u) & 1u, (word >> 20u) & 1u);
        case 5u:
            XXEMUL_ARM32_IF_CONDITION;
            if ((word >> 24u) & 1u) emulator->arm.gpr[14] = run->pc + 4u;
            run->target = pc + (uint32_t)xxemul_arm64_extend(word & 0xffffffu, 24u) * 4u;
            return XXEMUL_ARM32_JUMP;
        default: return XXEMUL_ARM32_STOP;
    }
}

/* ---- T32 ---- */
static int xxemul_arm32_t16(xxemul *emulator, xxemul_arm32_run *run, uint32_t word, int in_it)
{
    const unsigned a = word & 7u, b = (word >> 3u) & 7u, c = (word >> 6u) & 7u, imm5 = (word >> 6u) & 31u, high = (word >> 8u) & 7u;
    uint64_t *const r = emulator->arm.gpr;
    unsigned carry = xxemul_arm32_carry(emulator);
    uint32_t value;

    switch (word >> 11u) {
        case 0u:
        case 1u:
        case 2u:
            if (in_it && imm5 == 0u && word >> 11u == 0u) return XXEMUL_ARM32_STOP;
            value = xxemul_arm32_operand(emulator, (uint32_t)r[b], word >> 11u, imm5, &carry);
            r[a] = value;
            if (!in_it) xxemul_arm32_logic_flags(emulator, value, carry);
            return XXEMUL_ARM32_NEXT;
        case 3u:
            value = (word >> 10u) & 1u ? c : (uint32_t)r[c];
            r[a] = xxemul_arm32_alu(emulator, (word >> 9u) & 1u ? 2u : 4u, (uint32_t)r[b], value, !in_it, 0u);
            return XXEMUL_ARM32_NEXT;
        case 4u: r[high] = xxemul_arm32_alu(emulator, 13u, 0u, word & 255u, !in_it, carry); return XXEMUL_ARM32_NEXT;
        case 5u: (void)xxemul_arm32_alu(emulator, 10u, (uint32_t)r[high], word & 255u, 1, 0u); return XXEMUL_ARM32_NEXT;
        case 6u: r[high] = xxemul_arm32_alu(emulator, 4u, (uint32_t)r[high], word & 255u, !in_it, 0u); return XXEMUL_ARM32_NEXT;
        case 7u: r[high] = xxemul_arm32_alu(emulator, 2u, (uint32_t)r[high], word & 255u, !in_it, 0u); return XXEMUL_ARM32_NEXT;
        case 8u:
            if ((word >> 10u) & 1u) {
                const unsigned d = (word >> 4u & 8u) | a, m = (word >> 3u) & 15u;
                if (m == 15u || (d == 15u && high >> 0u != 7u)) return XXEMUL_ARM32_STOP;
                switch ((word >> 8u) & 3u) {
                    case 0u: xxemul_arm32_set(emulator, d, xxemul_arm32_r(emulator, d) + xxemul_arm32_r(emulator, m)); return XXEMUL_ARM32_NEXT;
                    case 1u:
                        if (d < 8u && m < 8u) return XXEMUL_ARM32_STOP;
                        (void)xxemul_arm32_alu(emulator, 10u, xxemul_arm32_r(emulator, d), xxemul_arm32_r(emulator, m), 1, 0u);
                        return XXEMUL_ARM32_NEXT;
                    case 2u: xxemul_arm32_set(emulator, d, xxemul_arm32_r(emulator, m)); return XXEMUL_ARM32_NEXT;
                    default:
                        if (a != 0u) return XXEMUL_ARM32_STOP;
                        value = xxemul_arm32_r(emulator, m);
                        if ((value & 3u) == 2u) return XXEMUL_ARM32_STOP;
                        if ((word >> 7u) & 1u) r[14] = (run->pc + 2u) | 1u;
                        return xxemul_arm32_exchange(run, value);
                }
            }
            {
                static const uint8_t operations[16] = {0, 1, 32, 33, 34, 5, 6, 35, 8, 3, 10, 11, 12, 36, 14, 15};
                const unsigned operation = operations[(word >> 6u) & 15u];
                if (operation >= 32u && operation < 36u) {
                    value = xxemul_arm32_shift((uint32_t)r[a], operation - 32u, (uint32_t)r[b] & 255u, &carry);
                    r[a] = value;
                    if (!in_it) xxemul_arm32_logic_flags(emulator, value, carry);
                } else if (operation == 36u) {
                    value = (uint32_t)r[a] * (uint32_t)r[b];
                    r[a] = value;
                    if (!in_it) xxemul_arm32_nz(emulator, value);
                } else if (operation == 3u) r[a] = xxemul_arm32_alu(emulator, 3u, (uint32_t)r[b], 0u, !in_it, 0u);
                else {
                    const int only_flags = operation - 8u < 4u;
                    value = xxemul_arm32_alu(emulator, operation, (uint32_t)r[a], (uint32_t)r[b], !in_it || only_flags, carry);
                    if (!only_flags) r[a] = value;
                }
                return XXEMUL_ARM32_NEXT;
            }
        case 9u:
            if (!xxemul_arm32_load(emulator, run, ((run->pc + 4u) & ~3u) + (word & 255u) * 4u, 4u, 0, &value)) return XXEMUL_ARM32_STOP;
            r[high] = value;
            return XXEMUL_ARM32_NEXT;
        case 10u:
        case 11u: {
            static const uint8_t sizes[8] = {4, 2, 1, 1, 4, 2, 1, 2};
            const unsigned operation = (word >> 9u) & 7u;
            const uint32_t address = (uint32_t)(r[b] + r[c]);
            if (operation < 3u) return xxemul_arm32_save(emulator, run, address, sizes[operation], (uint32_t)r[a]);
            if (!xxemul_arm32_load(emulator, run, address, sizes[operation], operation == 3u || operation == 7u, &value)) return XXEMUL_ARM32_STOP;
            r[a] = value;
            return XXEMUL_ARM32_NEXT;
        }
        case 12u: return xxemul_arm32_save(emulator, run, (uint32_t)r[b] + imm5 * 4u, 4u, (uint32_t)r[a]);
        case 14u: return xxemul_arm32_save(emulator, run, (uint32_t)r[b] + imm5, 1u, (uint32_t)r[a]);
        case 16u: return xxemul_arm32_save(emulator, run, (uint32_t)r[b] + imm5 * 2u, 2u, (uint32_t)r[a]);
        case 18u: return xxemul_arm32_save(emulator, run, (uint32_t)emulator->arm.sp + (word & 255u) * 4u, 4u, (uint32_t)r[high]);
        case 13u:
        case 15u:
        case 17u: {
            const unsigned size = word >> 11u == 13u ? 4u : word >> 11u == 15u ? 1u : 2u;
            if (!xxemul_arm32_load(emulator, run, (uint32_t)r[b] + imm5 * size, size, 0, &value)) return XXEMUL_ARM32_STOP;
            r[a] = value;
            return XXEMUL_ARM32_NEXT;
        }
        case 19u:
            if (!xxemul_arm32_load(emulator, run, (uint32_t)emulator->arm.sp + (word & 255u) * 4u, 4u, 0, &value)) return XXEMUL_ARM32_STOP;
            r[high] = value;
            return XXEMUL_ARM32_NEXT;
        case 20u: r[high] = ((run->pc + 4u) & ~3u) + (word & 255u) * 4u; return XXEMUL_ARM32_NEXT;
        case 21u: r[high] = (uint32_t)emulator->arm.sp + (word & 255u) * 4u; return XXEMUL_ARM32_NEXT;
        case 22u:
        case 23u:
            switch ((word >> 8u) & 15u) {
                case 0u:
                    value = (word & 127u) * 4u;
                    emulator->arm.sp = (uint32_t)(emulator->arm.sp + ((word >> 7u) & 1u ? 0u - value : value));
                    return XXEMUL_ARM32_NEXT;
                case 1u:
                case 3u:
                case 9u:
                case 11u: /* CBZ, CBNZ */
                    if (in_it) return XXEMUL_ARM32_STOP;
                    if (((uint32_t)r[a] != 0u) != (((word >> 11u) & 1u) != 0u)) return XXEMUL_ARM32_NEXT;
                    run->target = (run->pc + 4u + ((word >> 3u & 0x40u) | (word >> 2u & 0x3eu))) | 1u;
                    return XXEMUL_ARM32_JUMP;
                case 2u: r[a] = xxemul_arm32_extract((uint32_t)r[b], 0u, (word >> 6u) & 1u ? 8u : 16u, !((word >> 7u) & 1u)); return XXEMUL_ARM32_NEXT;
                case 4u:
                case 5u: return xxemul_arm32_multiple(emulator, run, 13u, (word & 255u) | (word & 256u) << 6u, 0, 1, 1, 0);
                case 12u:
                case 13u: return xxemul_arm32_multiple(emulator, run, 13u, (word & 255u) | (word & 256u) << 7u, 1, 0, 1, 1);
                case 10u:
                    if (((word >> 6u) & 3u) == 2u) return XXEMUL_ARM32_STOP;
                    r[a] = xxemul_arm32_reverse((uint32_t)r[b], (word >> 6u) & 3u);
                    return XXEMUL_ARM32_NEXT;
                default: return word == 0xbf00u ? XXEMUL_ARM32_NEXT : XXEMUL_ARM32_STOP;
            }
        case 24u: return xxemul_arm32_multiple(emulator, run, high, word & 255u, 1, 0, 1, 0);
        case 25u: return xxemul_arm32_multiple(emulator, run, high, word & 255u, 1, 0, !((word >> high) & 1u), 1);
        case 26u:
        case 27u:
            if (in_it || ((word >> 8u) & 15u) >= 14u) return XXEMUL_ARM32_STOP;
            if (!xxemul_arm64_condition(emulator->arm.pstate, (word >> 8u) & 15u)) return XXEMUL_ARM32_NEXT;
            run->target = (run->pc + 4u + (uint32_t)xxemul_arm64_extend(word & 255u, 8u) * 2u) | 1u;
            return XXEMUL_ARM32_JUMP;
        case 28u: run->target = (run->pc + 4u + (uint32_t)xxemul_arm64_extend(word & 0x7ffu, 11u) * 2u) | 1u; return XXEMUL_ARM32_JUMP;
        default: return XXEMUL_ARM32_STOP;
    }
}

static inline int xxemul_arm32_plain(unsigned index) { return index != 13u && index != 15u; }

/* Both halfwords, the first one on top. */
static int xxemul_arm32_t32(xxemul *emulator, xxemul_arm32_run *run, uint32_t word, int in_it)
{
    static const uint8_t operations[16] = {0, 14, 12, 16, 1, 255, 255, 255, 4, 255, 5, 6, 255, 2, 3, 255};
    const unsigned rn = (word >> 16u) & 15u, rt = (word >> 12u) & 15u, rd = (word >> 8u) & 15u, rm = word & 15u;
    uint64_t *const r = emulator->arm.gpr;
    unsigned carry = xxemul_arm32_carry(emulator);
    uint32_t value;

    if ((word & 0xfe000000u) == 0xea000000u) { /* data processing, shifted register */
        if (((word >> 15u) & 1u) || !xxemul_arm32_plain(rm)) return XXEMUL_ARM32_STOP;
        value = xxemul_arm32_operand(emulator, (uint32_t)r[rm], (word >> 4u) & 3u, (word >> 10u & 0x1cu) | (word >> 6u & 3u), &carry);
        goto data_processing;
    }
    if ((word & 0xfa008000u) == 0xf0000000u) { /* data processing, modified immediate */
        const unsigned code = (word >> 15u & 0x800u) | (word >> 4u & 0x700u) | (word & 0xffu);
        value = code & 255u;
        if (code < 0x400u) {
            if (code >= 0x100u && value == 0u) return XXEMUL_ARM32_STOP;
            value = code < 0x100u ? value : code < 0x200u ? value << 16u | value : code < 0x300u ? value << 24u | value << 8u : value * 0x01010101u;
        } else value = xxemul_arm32_shift((code & 127u) | 128u, 3u, code >> 7u, &carry);
    data_processing: {
        unsigned operation = operations[(word >> 21u) & 15u];
        const int flags = (word >> 20u) & 1u, only_flags = rd == 15u && flags;
        uint32_t left = 0u;
        if (operation == 255u) return XXEMUL_ARM32_STOP;
        if (rn == 15u) {
            if (operation == 12u) operation = 13u;
            else if (operation == 16u) operation = 15u;
            else return XXEMUL_ARM32_STOP;
        } else if (rn == 13u) {
            if (operation != 2u && operation != 4u) return XXEMUL_ARM32_STOP;
            left = (uint32_t)emulator->arm.sp;
        } else left = (uint32_t)r[rn];
        if (only_flags) {
            if (operation != 0u && operation != 1u && operation != 2u && operation != 4u) return XXEMUL_ARM32_STOP;
        } else if (rd == 15u || (rd == 13u && !(rn == 13u && ((word >> 28u) & 1u)))) return XXEMUL_ARM32_STOP;
        value = xxemul_arm32_alu(emulator, operation, left, value, flags, carry);
        if (!only_flags) xxemul_arm32_set(emulator, rd, value);
        return XXEMUL_ARM32_NEXT;
    }
    }
    if ((word & 0xfa008000u) == 0xf2000000u) { /* plain immediate */
        const uint32_t immediate = (word >> 15u & 0x800u) | (word >> 4u & 0x700u) | (word & 0xffu);
        const unsigned low = (word >> 10u & 0x1cu) | (word >> 6u & 3u), last = word & 31u;
        if (!xxemul_arm32_plain(rd)) return XXEMUL_ARM32_STOP;
        switch ((word >> 20u) & 31u) {
            case 0u:
            case 10u: /* ADDW, SUBW */
                if (rn == 15u) return XXEMUL_ARM32_STOP;
                value = xxemul_arm32_r(emulator, rn);
                r[rd] = (word >> 23u) & 1u ? value - immediate : value + immediate;
                return XXEMUL_ARM32_NEXT;
            case 4u: r[rd] = immediate | rn << 12u; return XXEMUL_ARM32_NEXT;                                    /* MOVW */
            case 12u: r[rd] = (immediate | rn << 12u) << 16u | ((uint32_t)r[rd] & 0xffffu); return XXEMUL_ARM32_NEXT; /* MOVT */
            case 20u:
            case 28u: /* SBFX, UBFX */
                if (!xxemul_arm32_plain(rn) || (word & 0x04000020u) || low + last > 31u) return XXEMUL_ARM32_STOP;
                r[rd] = xxemul_arm32_extract((uint32_t)r[rn], low, last + 1u, !((word >> 23u) & 1u));
                return XXEMUL_ARM32_NEXT;
            case 22u: /* BFI, BFC */
                if (rn == 13u || (word & 0x04000020u) || last < low) return XXEMUL_ARM32_STOP;
                r[rd] = xxemul_arm32_insert((uint32_t)r[rd], rn == 15u ? 0u : (uint32_t)r[rn], low, last);
                return XXEMUL_ARM32_NEXT;
            default: return XXEMUL_ARM32_STOP;
        }
    }
    if ((word & 0xf8008000u) == 0xf0008000u) { /* branches */
        const unsigned sign = (word >> 26u) & 1u, j1 = (word >> 13u) & 1u, j2 = (word >> 11u) & 1u;
        uint32_t offset;
        if ((word & 0x5000u) == 0u) {
            const unsigned condition = (word >> 22u) & 15u;
            if (in_it || condition >= 14u) return XXEMUL_ARM32_STOP;
            if (!xxemul_arm64_condition(emulator->arm.pstate, condition)) return XXEMUL_ARM32_NEXT;
            offset = (word & 0x7ffu) << 1u | (word >> 16u & 63u) << 12u | j1 << 18u | j2 << 19u | sign << 20u;
            run->target = (run->pc + 4u + (uint32_t)xxemul_arm64_extend(offset, 21u)) | 1u;
            return XXEMUL_ARM32_JUMP;
        }
        offset = (word & 0x7ffu) << 1u | (word >> 16u & 0x3ffu) << 12u | (~(j2 ^ sign) & 1u) << 22u | (~(j1 ^ sign) & 1u) << 23u | sign << 24u;
        offset = (uint32_t)xxemul_arm64_extend(offset, 25u);
        if (run->pc < 0x01000000u || run->pc > 0xfe000000u) { /* the decoder refuses to go around the address space */
            const int64_t target = (int64_t)run->pc + 4 + (int32_t)offset;
            if (target < 0 || target > (int64_t)UINT32_MAX) return XXEMUL_ARM32_STOP;
        }
        if ((word & 0x5000u) == 0x4000u) { /* BLX to A32 */
            if (word & 1u) return XXEMUL_ARM32_STOP;
            r[14] = (run->pc + 4u) | 1u;
            run->target = ((run->pc + 4u) & ~3u) + offset;
            return XXEMUL_ARM32_JUMP;
        }
        if ((word >> 14u) & 1u) r[14] = (run->pc + 4u) | 1u;
        run->target = (run->pc + 4u + offset) | 1u;
        return XXEMUL_ARM32_JUMP;
    }
    if ((word & 0xfe000000u) == 0xf8000000u) { /* loads and stores */
        const unsigned size = 1u << ((word >> 21u) & 3u);
        const int load = (word >> 20u) & 1u, is_signed = (word >> 24u) & 1u;
        uint32_t base, offset;
        int before = 1, writeback = 0;
        if (size == 8u || (is_signed && (!load || size == 4u)) || rt == 13u || (rt == 15u && !(load && size == 4u))) return XXEMUL_ARM32_STOP;
        if (rn == 15u) {
            if (!load) return XXEMUL_ARM32_STOP;
            base = (run->pc + 4u) & ~3u;
            offset = (word >> 23u) & 1u ? base + (word & 0xfffu) : base - (word & 0xfffu);
        } else {
            base = xxemul_arm32_r(emulator, rn);
            if ((word >> 23u) & 1u) offset = base + (word & 0xfffu);
            else if ((word & 0xfc0u) == 0u) {
                if (!xxemul_arm32_plain(rm)) return XXEMUL_ARM32_STOP;
                offset = base + ((uint32_t)r[rm] << ((word >> 4u) & 3u));
            } else {
                const unsigned mode = (word >> 8u) & 15u; /* 1 P U W */
                if (!(mode & 8u) || mode == 8u || mode == 10u || mode == 14u) return XXEMUL_ARM32_STOP;
                before = (mode >> 2u) & 1u;
                writeback = mode & 1u;
                if (writeback && rn == rt) return XXEMUL_ARM32_STOP;
                offset = mode & 2u ? base + (word & 255u) : base - (word & 255u);
            }
        }
        if (load) {
            if (!xxemul_arm32_load(emulator, run, before ? offset : base, size, is_signed, &value) || (rt == 15u && (value & 3u) == 2u)) return XXEMUL_ARM32_STOP;
            if (rt != 15u) r[rt] = value;
        } else if (!xxemul_arm32_save(emulator, run, before ? offset : base, size, (uint32_t)r[rt])) return XXEMUL_ARM32_STOP;
        if (writeback) xxemul_arm32_set(emulator, rn, offset);
        return load && rt == 15u ? xxemul_arm32_exchange(run, value) : XXEMUL_ARM32_NEXT;
    }
    if ((word & 0xfe400000u) == 0xe8400000u) { /* LDRD, STRD */
        const int before = (word >> 24u) & 1u, writeback = (word >> 21u) & 1u, load = (word >> 20u) & 1u;
        uint32_t base, offset, address;
        uint8_t *data;
        if ((!before && !writeback) || !xxemul_arm32_plain(rt) || !xxemul_arm32_plain(rd) || rn == 15u || (load && rt == rd) || (writeback && (rn == rt || rn == rd)))
            return XXEMUL_ARM32_STOP;
        base = xxemul_arm32_r(emulator, rn);
        offset = (word >> 23u) & 1u ? base + (word & 255u) * 4u : base - (word & 255u) * 4u;
        address = before ? offset : base;
        if (address > UINT32_MAX - 8u || (data = xxemul_arm64_data(emulator, &run->view, address, 8u, !load)) == NULL) return XXEMUL_ARM32_STOP;
        if (load) {
            r[rt] = xxemul_arm64_load(data, 4u);
            r[rd] = xxemul_arm64_load(data + 4, 4u);
        } else {
            xxemul_arm64_store(data, r[rt], 4u);
            xxemul_arm64_store(data + 4, r[rd], 4u);
        }
        if (writeback) xxemul_arm32_set(emulator, rn, offset);
        return XXEMUL_ARM32_NEXT;
    }
    if ((word & 0xfe400000u) == 0xe8000000u) { /* LDM, STM */
        const unsigned mode = (word >> 23u) & 3u, list = word & 0xffffu;
        if ((mode != 1u && mode != 2u) || rn == 15u || (list & (list - 1u)) == 0u || (list & 0xc000u) == 0xc000u) return XXEMUL_ARM32_STOP;
        return xxemul_arm32_multiple(emulator, run, rn, list, mode == 1u, mode == 2u, (word >> 21u) & 1u, (word >> 20u) & 1u);
    }
    if ((word & 0xff80f0f0u) == 0xfa00f000u) { /* shifted by a register */
        if (!xxemul_arm32_plain(rn) || !xxemul_arm32_plain(rd) || !xxemul_arm32_plain(rm)) return XXEMUL_ARM32_STOP;
        value = xxemul_arm32_shift((uint32_t)r[rn], (word >> 21u) & 3u, (uint32_t)r[rm] & 255u, &carry);
        r[rd] = value;
        if ((word >> 20u) & 1u) xxemul_arm32_logic_flags(emulator, value, carry);
        return XXEMUL_ARM32_NEXT;
    }
    if ((word & 0xff80f0c0u) == 0xfa00f080u) { /* SXTH, UXTH, SXTB, UXTB, also with add */
        const unsigned operation = (word >> 20u) & 7u;
        if ((operation & 6u) == 2u || operation > 5u || rn == 13u || !xxemul_arm32_plain(rd) || !xxemul_arm32_plain(rm)) return XXEMUL_ARM32_STOP;
        value = xxemul_arm32_shift((uint32_t)r[rm], 3u, (word >> 4u & 3u) * 8u, &carry);
        value = xxemul_arm32_extract(value, 0u, operation & 4u ? 8u : 16u, !(operation & 1u));
        r[rd] = (uint32_t)(value + (rn == 15u ? 0u : (uint32_t)r[rn]));
        return XXEMUL_ARM32_NEXT;
    }
    if ((word & 0xffe0f0c0u) == 0xfaa0f080u || (word & 0xfff0f0c0u) == 0xfa90f080u) { /* CLZ, REV, REV16, REVSH */
        const unsigned kind = (word >> 4u) & 3u;
        if (rn != rm || !xxemul_arm32_plain(rd) || !xxemul_arm32_plain(rm)) return XXEMUL_ARM32_STOP;
        value = (uint32_t)r[rm];
        if ((word & 0xfff000f0u) == 0xfab00080u) {
            unsigned count = 0u;
            while (count < 32u && !(value >> 31u)) { value <<= 1u; ++count; }
            r[rd] = count;
            return XXEMUL_ARM32_NEXT;
        }
        if (((word >> 20u) & 15u) != 9u || kind == 2u) return XXEMUL_ARM32_STOP;
        r[rd] = xxemul_arm32_reverse(value, kind == 3u ? 2u : kind);
        return XXEMUL_ARM32_NEXT;
    }
    if ((word & 0xfff000e0u) == 0xfb000000u) { /* MUL, MLA, MLS */
        if (!xxemul_arm32_plain(rn) || !xxemul_arm32_plain(rd) || !xxemul_arm32_plain(rm) || rt == 13u || (rt == 15u && ((word >> 4u) & 1u))) return XXEMUL_ARM32_STOP;
        value = (uint32_t)r[rn] * (uint32_t)r[rm];
        if ((word >> 4u) & 1u) value = 0u - value;
        r[rd] = (uint32_t)(value + (rt == 15u ? 0u : (uint32_t)r[rt]));
        return XXEMUL_ARM32_NEXT;
    }
    if ((word & 0xff800000u) == 0xfb800000u) { /* long multiplication and division */
        const unsigned operation = (word >> 20u) & 7u;
        if (!xxemul_arm32_plain(rn) || !xxemul_arm32_plain(rd) || !xxemul_arm32_plain(rm)) return XXEMUL_ARM32_STOP;
        if ((word & 0xd0f0f0u) == 0x90f0f0u) {
            r[rd] = xxemul_arm32_divide((uint32_t)r[rn], (uint32_t)r[rm], operation == 1u);
            return XXEMUL_ARM32_NEXT;
        }
        if ((word & 0xf0u) != 0u || (operation & 1u) || !xxemul_arm32_plain(rt) || rt == rd) return XXEMUL_ARM32_STOP;
        xxemul_arm32_multiply_long(emulator, rt, rd, (uint32_t)r[rn], (uint32_t)r[rm], !(operation & 2u), operation >= 4u, 0);
        return XXEMUL_ARM32_NEXT;
    }
    return XXEMUL_ARM32_STOP;
}

/* 1 if the instruction would leave the block that IT started. */
static inline int xxemul_arm32_jumps(uint32_t word, int wide)
{
    if (!wide) return word >> 11u == 28u || (word & 0xff00u) == 0x4700u || (word & 0xff00u) == 0xbd00u;
    return (word & 0xf8008000u) == 0xf0008000u || (word & 0xfe50f000u) == 0xf850f000u || (word & 0xfe508000u) == 0xe8108000u;
}

static uint64_t xxemul_arm32_run_fast(xxemul *emulator, xxemul_arm32_run *run, uint64_t limit)
{
    const uint8_t *code = NULL; /* host address of code_low */
    uint64_t done = 0u, code_low = 1u, code_high = 0u;
    int thumb = emulator->mode == XXEMUL_MODE_ARM_T32;

    if (emulator->arm.pc > UINT32_MAX) return 0u;
    run->pc = (uint32_t)emulator->arm.pc;
    while (done < limit) {
        uint32_t word, size = 4u;
        int outcome;

        if (run->pc < code_low || run->pc >= code_high) {
            if ((run->pc & (thumb ? 1u : 3u)) != 0u || !xxemul_arm64_code(emulator, &run->view, run->pc, &code_low, &code_high, &code)) break;
        } else if (!thumb && (run->pc & 3u) != 0u) break;
        word = (uint32_t)xxemul_arm64_load(code + (size_t)(run->pc - code_low), 4u);
        if (!thumb) outcome = xxemul_arm32_a32(emulator, run, word);
        else {
            const uint8_t it = (emulator->arm.pstate & XXEMUL_ARM_IT_MASK) != 0u ? xxemul_arm_itstate(emulator) : 0u;
            const int in_it = (it & 15u) != 0u;
            const int wide = (word & 0xffffu) >= 0xe800u;

            if ((emulator->arm.pstate & XXEMUL_ARM_IT_MASK) != 0u && !in_it) break;
            if (wide && (run->pc & 0xfffu) == 0xffeu) break; /* its end is in another page */
            word = wide ? word << 16u | word >> 16u : word & 0xffffu;
            if (!wide) size = 2u;
            if (!wide && (word & 0xff00u) == 0xbf00u && (word & 15u) != 0u) { /* IT */
                const unsigned condition = (word >> 4u) & 15u;
                if (in_it || condition >= 14u) break;
                xxemul_arm_set_itstate(emulator, (uint8_t)word);
                outcome = XXEMUL_ARM32_NEXT;
            } else {
                if (in_it) {
                    if ((it & 7u) != 0u && xxemul_arm32_jumps(word, wide)) break;
                    /* A skipped instruction must still be a valid one: leave that to the decoder. */
                    if (!xxemul_arm64_condition(emulator->arm.pstate, it >> 4u)) break;
                }
                outcome = wide ? xxemul_arm32_t32(emulator, run, word, in_it) : xxemul_arm32_t16(emulator, run, word, in_it);
                if (outcome == XXEMUL_ARM32_STOP) break;
                if (in_it) xxemul_arm_advance_it(emulator, it);
            }
        }
        if (outcome == XXEMUL_ARM32_STOP) break;
        if (outcome == XXEMUL_ARM32_NEXT) run->pc += size;
        else if ((run->target & 1u) != 0u) {
            thumb = 1;
            run->pc = run->target & ~1u;
        } else {
            thumb = 0;
            run->pc = run->target;
        }
        ++done;
    }
    if (done != 0u) {
        emulator->arm.pc = run->pc;
        emulator->mode = thumb ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        emulator->arm.pstate = (emulator->arm.pstate & ~XXEMUL_ARM_FLAG_T) | (thumb ? XXEMUL_ARM_FLAG_T : 0u);
    }
    return done;
}
#undef XXEMUL_ARM32_IF_CONDITION
#undef XXEMUL_ARM32_NZCV
#endif
