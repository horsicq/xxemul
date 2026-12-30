/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Fast path for ordinary A32 and T32 instructions of Windows and Linux guests,
 * included by xxemul_arm.c after xxemul_arm64_fast.inc, whose memory view it
 * uses. The same contract holds: whatever is not plain integer work inside
 * ordinary memory ends the run before that instruction, for xxemul_step(). */
#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_DARWIN
#define XXEMUL_ARM32_NZCV (XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z | XXEMUL_ARM_FLAG_C | XXEMUL_ARM_FLAG_V)

/* What became of an instruction. */
enum { XXEMUL_ARM32_STOP = 0, XXEMUL_ARM32_NEXT = 1, XXEMUL_ARM32_JUMP = 2 };

typedef struct xxemul_arm32_data_range {
    uint32_t low, length;
    uint8_t *data;
} xxemul_arm32_data_range;

typedef struct xxemul_arm32_run {
    xxemul_arm64_view view;
    xxemul_arm32_data_range read, write;
#if XXEMUL_ENABLE_ELF
    xxemul_linux_fast_memory *linux_memory;
#endif
    uint32_t pc;     /* of the current instruction */
    uint32_t target; /* of a jump; bit 0 selects Thumb */
    fenv_t fp_saved;
    unsigned fp_mode;
} xxemul_arm32_run;

/* VMSR ends a run. Within it, only switching between scalar VFP and NEON
 * with a non-default rounding mode can require changing the host fenv. */
static inline void xxemul_arm32_fp_enter(xxemul_arm_state *state, xxemul_arm32_run *run, int neon)
{
    enum { USE_VFP = 1, USE_NEON = 2 };
    const unsigned mode = neon && (state->fpcr & 0x00c00000u) ? USE_NEON : USE_VFP;
    if (run->fp_mode == mode) return;
    if (run->fp_mode) arm_fp_end(state, &run->fp_saved);
    if (mode == USE_NEON) xxemul_fp_begin(&run->fp_saved, FE_TONEAREST);
    else arm_fp_begin(state, &run->fp_saved);
    run->fp_mode = mode;
}

/* VFP register numbers in the block are byte offsets. Store only that
 * register, preserving the adjacent S or D register in its vector. */
static inline void xxemul_arm32_arithmetic(xxemul_arm_state *state, xxemul_arm32_run *run, const xxemul_arm_block_op *op, unsigned size)
{
    uint8_t *bank = (uint8_t *)(void *)&state->v;
    double x, y, result;
    xxemul_arm32_fp_enter(state, run, 0);
    x = fp_get(bank + op->n, 0, size);
    y = fp_get(bank + op->m, 0, size);
    switch (op->aux) {
        case VFP_MUL: result = fp_arithmetic(0, x, y, size); break;
        case VFP_DIV: result = fp_arithmetic(1, x, y, size); break;
        case VFP_ADD: result = fp_arithmetic(2, x, y, size); break;
        case VFP_SUB: result = fp_arithmetic(3, x, y, size); break;
        default: { /* VMLA/VMLS round the product before the add. */
            const double acc = fp_get(bank + op->d, 0, size);
            double product = fp_arithmetic(0, x, y, size);
            if (size == 4) product = (float)product;
            result = fp_arithmetic(2, acc, op->aux == VFP_MLS ? vfp_negated(product) : product, size);
            break;
        }
    }
    fp_put(bank + op->d, 0, size, result);
}

static inline void xxemul_arm32_vfp_copy(xxemul_arm_state *state, const xxemul_arm_block_op *op)
{
    uint8_t *bank = (uint8_t *)(void *)&state->v;
    if (op->flags == 8) memmove(bank + op->d, bank + op->m, 8);
    else memmove(bank + op->d, bank + op->m, 4);
}

static inline uint32_t xxemul_arm32_fpscr(xxemul_arm_state *state, const xxemul_arm32_run *run)
{
    if (run->fp_mode) arm_fp_accrue(state, fetestexcept(FE_ALL_EXCEPT));
    return vfp_fpscr(state);
}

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

#if XXEMUL_ENABLE_ELF
/* Keep the last read and write range in the interpreter and reuse the
 * process's ranges on a miss. Linux clears them when its mappings change. */
static const xxemul_linux_fast_mapping *xxemul_thumb_linux_range(xxemul_arm32_run *run, uint64_t address)
{
    xxemul_linux_fast_memory *const memory = run->linux_memory;
    xxemul_linux_fast_mapping *range;

    for (unsigned i = 0u; i < XXEMUL_LINUX_FAST_MAPPINGS; ++i) {
        range = &memory->mapping[i];
        if (address >= range->low && address < range->high) return range;
    }
    range = &memory->mapping[memory->next++ % XXEMUL_LINUX_FAST_MAPPINGS];
    if (xxemul_linux_fast_range(run->view.linux_process, address, &range->low, &range->high, &range->data, &range->writable)) return range;
    range->low = range->high = 0u;
    return NULL;
}
#endif

/* Keep data lookups independent of instruction fetches. A cached range
 * cannot change until the fast run returns to the guest system. */
static XXEMUL_ARM_NOINLINE uint8_t *xxemul_arm32_find_data(const xxemul *emulator, xxemul_arm32_run *run, xxemul_arm32_data_range *cached,
                                                       uint64_t address, unsigned size, int writing)
{
#if XXEMUL_ENABLE_ELF
    if (run->view.linux_process != NULL) {
        uint64_t low, high;
        uint8_t *data;
        if (run->linux_memory != NULL) {
            const xxemul_linux_fast_mapping *range = xxemul_thumb_linux_range(run, address);
            if (range == NULL || (writing && !range->writable)) return NULL;
            low = range->low;
            high = range->high;
            data = range->data;
        } else {
            const struct xxemul_arm64_range *range = xxemul_arm64_linux_range(&run->view, address);
            if (range == NULL || (writing && !range->writable)) return NULL;
            low = range->low;
            high = range->high;
            data = range->data;
        }
        /* A 32-bit offset below low wraps past the end of this range. */
        if (high <= (uint64_t)UINT32_MAX + 1u && high - low <= UINT32_MAX) {
            cached->low = (uint32_t)low;
            cached->length = (uint32_t)(high - low);
            cached->data = data;
        }
        return size <= high - address ? data + (size_t)(address - low) : NULL;
    }
#endif
    (void)cached;
    return xxemul_arm64_data(emulator, &run->view, address, size, writing);
}

static inline uint8_t *xxemul_arm32_data(const xxemul *emulator, xxemul_arm32_run *run, uint32_t address, unsigned size, int writing)
{
    xxemul_arm32_data_range *cached = writing ? &run->write : &run->read;
    const uint32_t offset = address - cached->low;
    if ((uint64_t)offset + size <= cached->length) return cached->data + offset;
#if XXEMUL_ENABLE_WINDOWS
    if (run->view.paged) return xxemul_arm64_page_data(emulator, &run->view, address, size, writing); /* never cached, as for ARM64 */
#endif
    return xxemul_arm32_find_data(emulator, run, cached, address, size, writing);
}

static inline int xxemul_arm32_load(const xxemul *emulator, xxemul_arm32_run *run, uint32_t address, unsigned size, int is_signed, uint32_t *value)
{
    const uint8_t *data = xxemul_arm32_data(emulator, run, address, size, 0);
    if (data == NULL) return 0;
    *value = size == 4u ? (uint32_t)xxemul_arm64_load(data, 4u) : size == 1u ? *data : (uint32_t)xxemul_arm64_load(data, 2u);
    if (is_signed && size < 4u) *value = (uint32_t)xxemul_arm64_extend(*value, size * 8u);
    return 1;
}

static inline int xxemul_arm32_save(const xxemul *emulator, xxemul_arm32_run *run, uint32_t address, unsigned size, uint32_t value)
{
    uint8_t *data = xxemul_arm32_data(emulator, run, address, size, 1);
    if (data == NULL) return 0;
    if (size == 1u) *data = (uint8_t)value;
    else if (size == 4u) xxemul_arm64_store(data, value, 4u);
    else xxemul_arm64_store(data, value, 2u);
    xxemul_arm_block_written(&run->view, data, size);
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
    data = xxemul_arm32_data(emulator, run, address, count * 4u, !load);
    if (data == NULL) return XXEMUL_ARM32_STOP;
    if (load && (list >> 15u) != 0u) {
        target = (uint32_t)xxemul_arm64_load(data + (count - 1u) * 4u, 4u);
        if ((target & 3u) == 2u) return XXEMUL_ARM32_STOP;
    }
    if (!load) xxemul_arm_block_written(&run->view, data, count * 4u);
    for (index = 0u; (list & 0x7fffu) != 0u; ++index)
        if ((list >> index) & 1u) {
            if (load) emulator->arm.gpr[index] = xxemul_arm64_load(data, 4u);
            else xxemul_arm64_store(data, emulator->arm.gpr[index], 4u);
            data += 4;
            list &= ~(1u << index);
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

static XXEMUL_ARM_NOINLINE int xxemul_arm32_a32(xxemul *emulator, xxemul_arm32_run *run, uint32_t word)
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
                            xxemul_arm_block_written(&run->view, data, 8u);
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
static XXEMUL_ARM_NOINLINE int xxemul_arm32_t16(xxemul *emulator, xxemul_arm32_run *run, uint32_t word, int in_it)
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
static XXEMUL_ARM_NOINLINE int xxemul_arm32_t32(xxemul *emulator, xxemul_arm32_run *run, uint32_t word, int in_it)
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
            xxemul_arm_block_written(&run->view, data, 8u);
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

enum {
    XXEMUL_A32_RAW, XXEMUL_A32_IT, XXEMUL_A32_ALU, XXEMUL_A32_LOAD, XXEMUL_A32_STORE,
    XXEMUL_A32_LOAD_REG, XXEMUL_A32_STORE_REG, XXEMUL_A32_LITERAL, XXEMUL_A32_BRANCH,
    XXEMUL_A32_EXCHANGE, XXEMUL_A32_CB, XXEMUL_A32_LOAD_INDEX, XXEMUL_A32_STORE_INDEX,
    XXEMUL_A32_MOVE_REG, XXEMUL_A32_MOVE_IMM, XXEMUL_A32_ADD_REG, XXEMUL_A32_ADD_IMM, XXEMUL_A32_SUB_REG, XXEMUL_A32_SUB_IMM, XXEMUL_A32_ALU_NO_FLAGS,
    XXEMUL_A32_VFP_S, XXEMUL_A32_VFP_D, XXEMUL_A32_VFP_COPY,
    XXEMUL_A32_VFP, XXEMUL_A32_VFP_MEMORY, XXEMUL_A32_VFP_READ, XXEMUL_A32_VFP_WRITE, XXEMUL_A32_VMRS,
    XXEMUL_A32_VECTOR, XXEMUL_A32_STRUCTURE, XXEMUL_A32_NEON, XXEMUL_A32_MULTIPLE,
    XXEMUL_A32_MOVW, XXEMUL_A32_MOVT, XXEMUL_A32_UXTB, XXEMUL_A32_MUL, XXEMUL_A32_MLA,
    XXEMUL_A32_EOR_REG, XXEMUL_A32_EOR_LSL, XXEMUL_A32_EOR_LSR, XXEMUL_A32_EOR_ASR,
    XXEMUL_T32_TABLE, XXEMUL_T32_TLS, XXEMUL_T32_NOP, XXEMUL_T32_PAIR,
    XXEMUL_T32_EXTRACT, XXEMUL_T32_INSERT, XXEMUL_T32_EXTEND, XXEMUL_T32_CLZ,
    XXEMUL_T32_DIVIDE, XXEMUL_T32_LONG, XXEMUL_T32_MLS, XXEMUL_T32_EXCLUSIVE,
    XXEMUL_T32_CLEAR_EXCLUSIVE, XXEMUL_T32_STOP, XXEMUL_T32_VFP_PAIR,
    XXEMUL_T32_ADDS_REG, XXEMUL_T32_ADDS_IMM, XXEMUL_T32_MOVS_IMM,
    XXEMUL_T32_EOR_ROR, XXEMUL_T32_ROR, XXEMUL_T32_AND_IMM,
    XXEMUL_T32_BIC_IMM, XXEMUL_T32_ORR_IMM, XXEMUL_T32_EOR_IMM,
    XXEMUL_ARM32_LOAD_WORD, XXEMUL_ARM32_LOAD_BYTE, XXEMUL_ARM32_STORE_WORD, XXEMUL_ARM32_STORE_BYTE,
    XXEMUL_ARM32_LOAD_WORD_REG, XXEMUL_ARM32_STORE_BYTE_INDEX,
    XXEMUL_T32_PUSH_PAIR, XXEMUL_T32_POP_RETURN
};

enum {
    XXEMUL_A32_FLAGS = 1u, XXEMUL_A32_CONSTANT = 2u, XXEMUL_A32_SET_CARRY = 4u, XXEMUL_A32_FOLLOW_BRANCH = 64u,
    XXEMUL_A32_FOLLOW_REPLAY = 128u,
    XXEMUL_A32_LINK = 1u, XXEMUL_A32_BRANCH_ALWAYS = 2u, XXEMUL_A32_REPLAY = 4u, XXEMUL_A32_POST_INDEX = 1u,
    XXEMUL_T32_SIGNED = 16u, XXEMUL_T32_PAIR_LOAD = 1u, XXEMUL_T32_PAIR_WRITEBACK = 2u,
    XXEMUL_T32_PAIR_AFTER = 4u
};

/* Small register lists fit in five nibbles. The execution path checks the
 * entire range and the loaded PC before it changes any registers. */
static void xxemul_arm32_decode_multiple(xxemul_arm_block_op *op, unsigned base, unsigned list, unsigned flags)
{
    const unsigned load = flags & 1u, writeback = flags & 2u;
    unsigned count = 0u, registers = 0u;
    if (base == 15u || list == 0u || (list & (load ? 0x2000u : 0xa000u)) ||
        (writeback && ((list >> base) & 1u))) return;
    for (unsigned index = 0u; list; list >>= 1u, ++index) {
        if (!(list & 1u)) continue;
        if (count == 5u) return;
        registers |= index << (count++ * 4u);
    }
    op->kind = XXEMUL_A32_MULTIPLE;
    op->n = (uint8_t)base;
    op->flags = (uint8_t)flags;
    op->aux = (uint8_t)count;
    op->immediate = registers;
}

static XXEMUL_ARM_NOINLINE int xxemul_arm32_small_multiple(xxemul *emulator, xxemul_arm32_run *run, const xxemul_arm_block_op *op)
{
    const unsigned flags = op->flags, count = op->aux, bytes = count * 4u;
    const unsigned base_register = op->n;
    const uint32_t base = xxemul_arm32_r(emulator, base_register);
    const uint32_t next = (flags & 4u) ? base + bytes : base - bytes;
    const uint32_t address = ((flags & 4u) ? base : next) + ((1u ^ (flags >> 2u) ^ (flags >> 3u)) & 1u) * 4u;
    const unsigned registers = (unsigned)op->immediate;
    unsigned transfer = count;
    uint32_t target = 0u;
    int jump = 0;
    uint8_t *data;

    if (address > UINT32_MAX - bytes) return XXEMUL_ARM32_STOP;
    data = xxemul_arm32_data(emulator, run, address, bytes, !(flags & 1u));
    if (data == NULL) return XXEMUL_ARM32_STOP;
    if (flags & 1u) {
        if ((registers >> ((count - 1u) * 4u)) == 15u) {
            target = (uint32_t)xxemul_arm64_load(data + (--transfer * 4u), 4u);
            if ((target & 3u) == 2u) return XXEMUL_ARM32_STOP;
            jump = 1;
        }
        switch (transfer) {
            case 5u: emulator->arm.gpr[registers >> 16u] = xxemul_arm64_load(data + 16, 4u); /* fall through */
            case 4u: emulator->arm.gpr[(registers >> 12u) & 15u] = xxemul_arm64_load(data + 12, 4u); /* fall through */
            case 3u: emulator->arm.gpr[(registers >> 8u) & 15u] = xxemul_arm64_load(data + 8, 4u); /* fall through */
            case 2u: emulator->arm.gpr[(registers >> 4u) & 15u] = xxemul_arm64_load(data + 4, 4u); /* fall through */
            case 1u: emulator->arm.gpr[registers & 15u] = xxemul_arm64_load(data, 4u); /* fall through */
            default: break;
        }
    } else {
        xxemul_arm_block_written(&run->view, data, bytes);
        switch (transfer) {
            case 5u: xxemul_arm64_store(data + 16, emulator->arm.gpr[registers >> 16u], 4u); /* fall through */
            case 4u: xxemul_arm64_store(data + 12, emulator->arm.gpr[(registers >> 12u) & 15u], 4u); /* fall through */
            case 3u: xxemul_arm64_store(data + 8, emulator->arm.gpr[(registers >> 8u) & 15u], 4u); /* fall through */
            case 2u: xxemul_arm64_store(data + 4, emulator->arm.gpr[(registers >> 4u) & 15u], 4u); /* fall through */
            case 1u: xxemul_arm64_store(data, emulator->arm.gpr[registers & 15u], 4u); /* fall through */
            default: break;
        }
    }
    if (flags & 2u) xxemul_arm32_set(emulator, base_register, next);
    if (!jump) return XXEMUL_ARM32_NEXT;
    run->target = target;
    return XXEMUL_ARM32_JUMP;
}

static void xxemul_arm32_decode_a32(xxemul_arm_block_op *op, uint32_t word, uint32_t pc)
{
    const unsigned n = (word >> 16u) & 15u, d = (word >> 12u) & 15u, m = word & 15u;
    const unsigned group = (word >> 25u) & 7u;
    if (word >> 28u == 15u) return;

    op->condition = (uint8_t)(word >> 28u);
    op->d = (uint8_t)d;
    op->n = (uint8_t)n;
    op->m = (uint8_t)m;
    if (group == 5u) {
        op->kind = XXEMUL_A32_BRANCH;
        op->immediate = pc + 8u + (uint32_t)xxemul_arm64_extend(word & 0xffffffu, 24u) * 4u;
        op->flags = (uint8_t)(((word >> 24u) & 1u) | (op->condition == 14u ? XXEMUL_A32_BRANCH_ALWAYS : 0u));
    } else if ((word & 0x0fffffd0u) == 0x012fff10u && m != 15u) {
        op->kind = XXEMUL_A32_EXCHANGE;
        op->flags = (uint8_t)((word >> 5u) & 1u);
    } else if ((word & 0x0fb00000u) == 0x03000000u && xxemul_arm32_plain(d)) {
        op->kind = (word & 0x00400000u) ? XXEMUL_A32_MOVT : XXEMUL_A32_MOVW;
        op->immediate = n << 12u | (word & 0xfffu);
    } else if ((word & 0x0fff0ff0u) == 0x06ef0070u && xxemul_arm32_plain(d) && xxemul_arm32_plain(m)) {
        op->kind = XXEMUL_A32_UXTB;
    } else if ((word & 0x0fd000f0u) == 0x00000090u) {
        const unsigned source = (word >> 8u) & 15u;
        if (xxemul_arm32_plain(n) && xxemul_arm32_plain(d) && xxemul_arm32_plain(m) && xxemul_arm32_plain(source) &&
            ((word & 0x00200000u) || d == 0u)) {
            op->kind = (word & 0x00200000u) ? XXEMUL_A32_MLA : XXEMUL_A32_MUL;
            op->aux = (uint8_t)source;
        }
    } else if ((group < 2u) && (group == 1u || (word & 0x10u) == 0u) && (word & 0x01900000u) != 0x01000000u) {
        const unsigned operation = (word >> 21u) & 15u;
        const int compare = operation - 8u < 4u;
        if ((compare ? d != 0u : d == 15u) || n == 15u || (group == 0u && m == 15u)) return;
        if ((operation == 13u || operation == 15u) && n != 0u) return;
        op->kind = XXEMUL_A32_ALU;
        op->aux = (uint8_t)operation;
        op->d = compare ? 15u : (uint8_t)d;
        op->flags = (uint8_t)((word >> 20u) & 1u);
        if (group == 0u) {
            op->immediate = (word >> 7u) & 31u;
            op->flags |= (uint8_t)((word & 0x60u) >> 2u);
        } else {
            const unsigned rotation = ((word >> 8u) & 15u) * 2u;
            const uint32_t low = word & 255u;
            op->immediate = rotation != 0u ? low >> rotation | low << (32u - rotation) : low;
            op->flags |= (uint8_t)(XXEMUL_A32_CONSTANT | (rotation != 0u ? XXEMUL_A32_SET_CARRY : 0u));
        }
    } else if (group == 4u && !(word & 0x00400000u)) {
        xxemul_arm32_decode_multiple(op, n, word & 0xffffu, ((word >> 20u) & 3u) | ((word >> 21u) & 12u));
    } else if (group == 2u && ((word & 0x01200000u) != 0x00200000u) &&
               d != 13u && d != 15u && n != 15u && n != d && (word & 0x01200000u) != 0x01000000u) {
        const uint32_t offset = word & 4095u;
        op->aux = (word & 0x00400000u) ? 1u : 4u;
        op->kind = (word & 0x00100000u) ? XXEMUL_A32_LOAD_INDEX : XXEMUL_A32_STORE_INDEX;
        op->flags = (word & 0x01000000u) ? 0u : XXEMUL_A32_POST_INDEX;
        op->immediate = (word & 0x00800000u) ? offset : 0u - offset;
    } else if ((word & 0x0d200000u) == 0x05000000u && d != 13u && d != 15u) {
        const unsigned load = (word >> 20u) & 1u;
        op->aux = (word & 0x00400000u) ? 1u : 4u;
        if (group == 2u) {
            const uint32_t offset = word & 4095u;
            op->immediate = (word & 0x00800000u) ? offset : 0u - offset;
            if (n != 15u) op->kind = load ? XXEMUL_A32_LOAD : XXEMUL_A32_STORE;
            else if (load) {
                op->kind = XXEMUL_A32_LITERAL;
                op->immediate = pc + 8u + (uint32_t)op->immediate;
            }
        } else if ((word & 0x00800070u) == 0x00800000u && xxemul_arm32_plain(m) && n != 15u) {
            op->kind = load ? XXEMUL_A32_LOAD_REG : XXEMUL_A32_STORE_REG;
            op->immediate = (word >> 7u) & 31u;
        }
    }
}

static void xxemul_arm32_decode_t16(xxemul_arm_block_op *op, uint32_t word, uint32_t pc)
{
    const unsigned a = word & 7u, b = (word >> 3u) & 7u, c = (word >> 6u) & 7u;
    const unsigned group = word >> 11u, high = (word >> 8u) & 7u;
    const unsigned imm5 = (word >> 6u) & 31u;
    op->d = (uint8_t)a;
    op->n = (uint8_t)b;
    op->m = (uint8_t)c;

    switch (group) {
        case 0u:
        case 1u:
        case 2u:
            op->kind = XXEMUL_A32_ALU;
            op->m = (uint8_t)b;
            op->aux = 13u;
            op->flags = (uint8_t)(XXEMUL_A32_FLAGS | (group << 3u));
            op->immediate = imm5;
            break;
        case 3u:
            op->kind = XXEMUL_A32_ALU;
            op->aux = (word & 0x200u) ? 2u : 4u;
            op->flags = (word & 0x400u) ? XXEMUL_A32_FLAGS | XXEMUL_A32_CONSTANT : XXEMUL_A32_FLAGS;
            op->immediate = (word & 0x400u) ? c : 0u;
            break;
        case 4u:
        case 5u:
        case 6u:
        case 7u: {
            static const uint8_t alu[] = {13, 10, 4, 2};
            op->kind = XXEMUL_A32_ALU;
            op->aux = alu[group - 4u];
            op->flags = XXEMUL_A32_FLAGS | XXEMUL_A32_CONSTANT;
            op->n = (uint8_t)high;
            op->d = group == 5u ? 15u : (uint8_t)high;
            op->immediate = word & 255u;
            break;
        }
        case 8u:
            if (!(word & 0x400u)) {
                static const uint8_t alu[] = {0, 1, 255, 255, 255, 5, 6, 255, 8, 255, 10, 11, 12, 255, 14, 15};
                const unsigned operation = alu[(word >> 6u) & 15u];
                if (operation == 255u) break;
                op->kind = XXEMUL_A32_ALU;
                op->aux = (uint8_t)operation;
                op->flags = XXEMUL_A32_FLAGS;
                op->n = (uint8_t)a;
                op->m = (uint8_t)b;
                op->d = operation - 8u < 4u ? 15u : (uint8_t)a;
                op->immediate = 0u;
            } else if (high == 7u) {
                if (word == 0x4778u && !(pc & 3u)) {
                    op->kind = XXEMUL_A32_BRANCH; /* BX PC */
                    op->flags = XXEMUL_A32_BRANCH_ALWAYS;
                    op->immediate = pc + 4u;
                } else if (a == 0u && ((word >> 3u) & 15u) != 15u) {
                    op->kind = XXEMUL_A32_EXCHANGE;
                    op->m = (uint8_t)((word >> 3u) & 15u);
                    op->flags = (uint8_t)((word >> 7u) & 1u);
                }
            } else {
                const unsigned dest = (word >> 4u & 8u) | a, source = (word >> 3u) & 15u;
                const unsigned kind = (word >> 8u) & 3u;
                if (dest != 15u && source == 15u && (kind == 0u || kind == 2u)) {
                    op->kind = kind == 0u ? XXEMUL_A32_ADD_IMM : XXEMUL_A32_MOVE_IMM;
                    op->d = op->n = (uint8_t)dest;
                    op->immediate = pc + 4u;
                    break;
                }
                if (dest == 15u || source == 15u || (kind == 1u && dest < 8u && source < 8u)) break;
                op->kind = XXEMUL_A32_ALU;
                op->aux = kind == 0u ? 4u : kind == 1u ? 10u : 13u;
                op->flags = kind == 1u ? XXEMUL_A32_FLAGS : 0u;
                op->d = kind == 1u ? 15u : (uint8_t)dest;
                op->n = (uint8_t)dest;
                op->m = (uint8_t)source;
                op->immediate = 0u;
            }
            break;
        case 9u:
            op->kind = XXEMUL_A32_LITERAL;
            op->aux = 4u;
            op->d = (uint8_t)high;
            op->immediate = ((pc + 4u) & ~3u) + (word & 255u) * 4u;
            break;
        case 10u:
        case 11u: {
            static const uint8_t sizes[] = {4, 2, 1, 0, 4, 2, 1, 0};
            const unsigned operation = (word >> 9u) & 7u;
            if (sizes[operation] == 0u) break;
            op->kind = operation < 3u ? XXEMUL_A32_STORE_REG : XXEMUL_A32_LOAD_REG;
            op->aux = sizes[operation];
            op->immediate = 0u;
            break;
        }
        case 12u:
        case 13u:
        case 14u:
        case 15u:
        case 16u:
        case 17u:
            op->kind = (group & 1u) ? XXEMUL_A32_LOAD : XXEMUL_A32_STORE;
            op->aux = group < 14u ? 4u : group < 16u ? 1u : 2u;
            op->immediate = imm5 * op->aux;
            break;
        case 18u:
        case 19u:
            op->kind = (group & 1u) ? XXEMUL_A32_LOAD : XXEMUL_A32_STORE;
            op->aux = 4u;
            op->n = 13u;
            op->d = (uint8_t)high;
            op->immediate = (word & 255u) * 4u;
            break;
        case 20u:
            op->kind = XXEMUL_A32_MOVE_IMM;
            op->d = (uint8_t)high;
            op->immediate = ((pc + 4u) & ~3u) + (word & 255u) * 4u;
            break;
        case 21u:
            op->kind = XXEMUL_A32_ADD_IMM;
            op->d = (uint8_t)high;
            op->n = 13u;
            op->immediate = (word & 255u) * 4u;
            break;
        case 24u:
        case 25u: {
            const unsigned load = group & 1u;
            const unsigned list = word & 255u;
            xxemul_arm32_decode_multiple(op, high, list, 4u | load | ((load && (list & (1u << high))) ? 0u : 2u));
            break;
        }
        case 22u:
        case 23u:
            if ((word & 0xff00u) == 0xb000u) {
                const uint32_t offset = (word & 127u) * 4u;
                op->kind = XXEMUL_A32_ADD_IMM;
                op->d = op->n = 13u;
                op->immediate = word & 128u ? 0u - offset : offset;
            } else if ((word & 0xff00u) == 0xb200u) {
                op->kind = XXEMUL_T32_EXTEND;
                op->d = (uint8_t)a;
                op->m = (uint8_t)b;
                op->n = 15u;
                op->aux = word & 64u ? 8u : 16u;
                op->flags = !(word & 128u);
                op->immediate = 0u;
            } else if (word == 0xbf00u) op->kind = XXEMUL_T32_NOP;
            else if ((word & 0xf500u) == 0xb100u) {
                op->kind = XXEMUL_A32_CB;
                op->flags = (uint8_t)((word >> 11u) & 1u);
                op->immediate = (pc + 4u + ((word >> 3u & 0x40u) | (word >> 2u & 0x3eu))) | 1u;
            } else if ((word & 0xf600u) == 0xb400u) {
                const unsigned load = (word >> 11u) & 1u;
                const unsigned list = (word & 255u) | (((word >> 8u) & 1u) << (14u + load));
                xxemul_arm32_decode_multiple(op, 13u, list, load ? 7u : 10u);
            } else if ((word & 0xff00u) == 0xbf00u && (word & 15u) != 0u) op->kind = XXEMUL_A32_IT;
            break;
        case 26u:
        case 27u:
            if (((word >> 8u) & 15u) >= 14u) break;
            op->kind = XXEMUL_A32_BRANCH;
            op->condition = (uint8_t)((word >> 8u) & 15u);
            op->immediate = (pc + 4u + (uint32_t)xxemul_arm64_extend(word & 255u, 8u) * 2u) | 1u;
            break;
        case 28u:
            op->kind = XXEMUL_A32_BRANCH;
            op->flags = XXEMUL_A32_BRANCH_ALWAYS;
            op->immediate = (pc + 4u + (uint32_t)xxemul_arm64_extend(word & 0x7ffu, 11u) * 2u) | 1u;
            break;
        default: break;
    }
}

static void xxemul_arm32_decode_t32(xxemul_arm_block_op *op, uint32_t word, uint32_t pc)
{
    const unsigned n = (word >> 16u) & 15u, t = (word >> 12u) & 15u, m = word & 15u, d = (word >> 8u) & 15u;
    if ((word & 0xfe000000u) == 0xf8000000u && t != 13u && t != 15u) {
        const unsigned size = 1u << ((word >> 21u) & 3u);
        const int load = (word >> 20u) & 1u;
        const int is_signed = (word & 0x01000000u) != 0u;
        if (size == 8u || (is_signed && (!load || size == 4u))) return;
        op->aux = (uint8_t)(size | (is_signed ? XXEMUL_T32_SIGNED : 0u));
        op->d = (uint8_t)t;
        op->n = (uint8_t)n;
        if (n == 15u && load) {
            const uint32_t offset = word & 4095u;
            op->kind = XXEMUL_A32_LITERAL;
            op->immediate = ((pc + 4u) & ~3u) + ((word & 0x00800000u) ? offset : 0u - offset);
        } else if (n != 15u && (word & 0x00800000u)) {
            op->kind = load ? XXEMUL_A32_LOAD : XXEMUL_A32_STORE;
            op->immediate = word & 4095u;
        } else if (n != 15u && (word & 0xfc0u) == 0u && xxemul_arm32_plain(m)) {
            op->kind = load ? XXEMUL_A32_LOAD_REG : XXEMUL_A32_STORE_REG;
            op->m = (uint8_t)m;
            op->immediate = (word >> 4u) & 3u;
        } else if (n != 15u && (word & 0x0f00u) == 0x0c00u) {
            op->kind = load ? XXEMUL_A32_LOAD : XXEMUL_A32_STORE;
            op->immediate = 0u - (word & 255u);
        } else if (n != 15u && n != t && (word & 0x0900u) == 0x0900u) {
            const uint32_t offset = word & 255u;
            op->kind = load ? XXEMUL_A32_LOAD_INDEX : XXEMUL_A32_STORE_INDEX;
            op->flags = (word & 0x0400u) ? 0u : XXEMUL_A32_POST_INDEX;
            op->immediate = (word & 0x0200u) ? offset : 0u - offset;
        }
    } else if ((word & 0xfe008000u) == 0xea000000u || (word & 0xfa008000u) == 0xf0000000u) {
        static const uint8_t operations[] = {0, 14, 12, 16, 1, 255, 255, 255, 4, 255, 5, 6, 255, 2, 3, 255};
        unsigned operation = operations[(word >> 21u) & 15u], flags = (word >> 20u) & 1u;
        uint32_t immediate;
        if (operation == 255u) return;
        if (n == 15u) {
            if (operation == 12u) operation = 13u;
            else if (operation == 16u) operation = 15u;
            else return;
        } else if (n == 13u && operation != 2u && operation != 4u) return;
        if (d == 15u) {
            if (!flags || (operation != 0u && operation != 1u && operation != 2u && operation != 4u)) return;
        } else if (d == 13u && !(n == 13u && ((word >> 28u) & 1u))) return;
        if ((word >> 28u) & 1u) {
            const unsigned code = (word >> 15u & 0x800u) | (word >> 4u & 0x700u) | (word & 0xffu);
            immediate = code & 255u;
            if (code < 0x400u) {
                if (code >= 0x100u && immediate == 0u) return;
                if (code >= 0x300u) immediate *= 0x01010101u;
                else if (code >= 0x200u) immediate = immediate << 24u | immediate << 8u;
                else if (code >= 0x100u) immediate |= immediate << 16u;
            } else {
                const unsigned rotation = code >> 7u;
                immediate = (code & 127u) | 128u;
                immediate = immediate >> rotation | immediate << (32u - rotation);
                flags |= XXEMUL_A32_SET_CARRY;
            }
            flags |= XXEMUL_A32_CONSTANT;
        } else {
            if (!xxemul_arm32_plain(m)) return;
            immediate = (word >> 10u & 0x1cu) | (word >> 6u & 3u);
            flags |= (word & 0x30u) >> 1u;
        }
        op->kind = XXEMUL_A32_ALU;
        op->aux = (uint8_t)operation;
        op->d = (uint8_t)d;
        op->n = n == 15u ? 0u : (uint8_t)n;
        op->m = (uint8_t)m;
        op->flags = (uint8_t)flags;
        op->immediate = immediate;
    } else if ((word & 0xfa008000u) == 0xf2000000u && xxemul_arm32_plain(d)) {
        const unsigned code = (word >> 20u) & 31u;
        const unsigned low = (word >> 10u & 0x1cu) | (word >> 6u & 3u), last = word & 31u;
        const uint32_t immediate = (word >> 15u & 0x800u) | (word >> 4u & 0x700u) | (word & 255u);
        op->d = (uint8_t)d;
        op->n = (uint8_t)n;
        if (code == 4u || code == 12u) {
            op->kind = code == 4u ? XXEMUL_A32_MOVW : XXEMUL_A32_MOVT;
            op->immediate = immediate | n << 12u;
        } else if ((code == 0u || code == 10u) && n != 15u) {
            op->kind = XXEMUL_A32_ADD_IMM;
            op->immediate = code == 0u ? immediate : 0u - immediate;
        } else if ((code == 20u || code == 28u) && !(word & 0x04000020u) &&
                   xxemul_arm32_plain(n) && low + last <= 31u) {
            op->kind = XXEMUL_T32_EXTRACT;
            op->immediate = low;
            op->aux = (uint8_t)(last + 1u);
            op->flags = code == 20u;
        } else if (code == 22u && !(word & 0x04000020u) && n != 13u && last >= low) {
            op->kind = XXEMUL_T32_INSERT;
            op->immediate = low;
            op->aux = (uint8_t)last;
        }
    } else if ((word & 0xf8008000u) == 0xf0008000u) {
        const unsigned sign = (word >> 26u) & 1u, j1 = (word >> 13u) & 1u, j2 = (word >> 11u) & 1u;
        const unsigned form = word & 0x5000u;
        uint32_t offset, target;
        if (form == 0u) {
            const unsigned condition = (word >> 22u) & 15u;
            if (condition >= 14u) {
                /* DSB and DMB with every option, ISB only as SY. */
                if ((word & 0xffffffe0u) == 0xf3bf8f40u || word == 0xf3bf8f6fu)
                    op->kind = XXEMUL_T32_NOP;
                else if (word == 0xf3bf8f2fu) op->kind = XXEMUL_T32_CLEAR_EXCLUSIVE;
                return;
            }
            offset = (word & 0x7ffu) << 1u | (word >> 16u & 63u) << 12u | j1 << 18u | j2 << 19u | sign << 20u;
            offset = (uint32_t)xxemul_arm64_extend(offset, 21u);
            op->condition = (uint8_t)condition;
            target = (pc + 4u + offset) | 1u;
        } else {
            int64_t checked;
            if (form == 0x4000u && (word & 1u)) return;
            offset = (word & 0x7ffu) << 1u | (word >> 16u & 0x3ffu) << 12u |
                     (~(j2 ^ sign) & 1u) << 22u | (~(j1 ^ sign) & 1u) << 23u | sign << 24u;
            checked = (int64_t)pc + 4 + (int32_t)xxemul_arm64_extend(offset, 25u);
            if (checked < 0 || checked > (int64_t)UINT32_MAX) return;
            target = form == 0x4000u ? (uint32_t)checked & ~3u : (uint32_t)checked | 1u;
            op->flags = (uint8_t)(XXEMUL_A32_BRANCH_ALWAYS | ((word >> 14u) & 1u));
        }
        op->kind = XXEMUL_A32_BRANCH;
        op->immediate = target;
    } else if ((word & 0xfff0ffe0u) == 0xe8d0f000u && n != 13u && xxemul_arm32_plain(m)) {
        op->kind = XXEMUL_T32_TABLE;
        op->n = (uint8_t)n;
        op->m = (uint8_t)m;
        op->aux = (uint8_t)((word >> 4u) & 1u);
        op->immediate = pc + 4u;
    } else if ((word & 0xffe00000u) == 0xe8400000u && xxemul_arm32_plain(n) && xxemul_arm32_plain(t)) {
        const unsigned load = (word >> 20u) & 1u;
        if (load ? d != 15u : !xxemul_arm32_plain(d) || d == n || d == t) return;
        op->kind = XXEMUL_T32_EXCLUSIVE;
        op->n = (uint8_t)n;
        op->d = (uint8_t)d;
        op->m = (uint8_t)t;
        op->flags = (uint8_t)load;
        op->immediate = (word & 255u) * 4u;
    } else if ((word & 0xfe400000u) == 0xe8400000u) {
        const unsigned before = (word >> 24u) & 1u, writeback = (word >> 21u) & 1u, load = (word >> 20u) & 1u;
        const uint32_t offset = (word & 255u) * 4u;
        if ((!before && !writeback) || !xxemul_arm32_plain(t) || !xxemul_arm32_plain(d) ||
            n == 15u || (load && t == d) || (writeback && (n == t || n == d))) return;
        op->kind = XXEMUL_T32_PAIR;
        op->n = (uint8_t)n;
        op->d = (uint8_t)t;
        op->m = (uint8_t)d;
        op->flags = (uint8_t)(load | writeback * XXEMUL_T32_PAIR_WRITEBACK | (!before ? XXEMUL_T32_PAIR_AFTER : 0u));
        op->immediate = (word & 0x00800000u) ? offset : 0u - offset;
    } else if ((word & 0xfe400000u) == 0xe8000000u) {
        const unsigned mode = (word >> 23u) & 3u, list = word & 0xffffu;
        if ((mode == 1u || mode == 2u) && (list & (list - 1u)) && (list & 0xc000u) != 0xc000u)
            xxemul_arm32_decode_multiple(op, n, list, ((word >> 20u) & 3u) | (mode == 1u ? 4u : 8u));
    } else if ((word & 0xff80f0c0u) == 0xfa00f080u) {
        const unsigned code = (word >> 20u) & 7u;
        if ((code & 6u) == 2u || code > 5u || n == 13u || !xxemul_arm32_plain(d) || !xxemul_arm32_plain(m)) return;
        op->kind = XXEMUL_T32_EXTEND;
        op->n = (uint8_t)n;
        op->d = (uint8_t)d;
        op->m = (uint8_t)m;
        op->aux = code & 4u ? 8u : 16u;
        op->flags = !(code & 1u);
        op->immediate = ((word >> 4u) & 3u) * 8u;
    } else if ((word & 0xfff0f0f0u) == 0xfab0f080u && n == m && xxemul_arm32_plain(d) && xxemul_arm32_plain(m)) {
        op->kind = XXEMUL_T32_CLZ;
        op->d = (uint8_t)d;
        op->m = (uint8_t)m;
    } else if ((word & 0xfff000e0u) == 0xfb000000u && xxemul_arm32_plain(n) && xxemul_arm32_plain(d) && xxemul_arm32_plain(m) && t != 13u) {
        if (t == 15u && (word & 16u)) return;
        op->kind = t == 15u ? XXEMUL_A32_MUL : (word & 16u) ? XXEMUL_T32_MLS : XXEMUL_A32_MLA;
        op->n = (uint8_t)d;
        op->d = (uint8_t)t;
        op->m = (uint8_t)m;
        op->aux = (uint8_t)n;
    } else if ((word & 0xff800000u) == 0xfb800000u && xxemul_arm32_plain(n) && xxemul_arm32_plain(d) && xxemul_arm32_plain(m)) {
        const unsigned code = (word >> 20u) & 7u;
        op->n = (uint8_t)n;
        op->d = (uint8_t)d;
        op->m = (uint8_t)m;
        if ((word & 0xd0f0f0u) == 0x90f0f0u) {
            op->kind = XXEMUL_T32_DIVIDE;
            op->flags = code == 1u;
        } else if (!(word & 0xf0u) && !(code & 1u) && xxemul_arm32_plain(t) && t != d) {
            op->kind = XXEMUL_T32_LONG;
            op->aux = (uint8_t)t;
            op->flags = (uint8_t)code;
        }
    } else if ((word & 0xffff0fdfu) == 0xee1d0f50u && t != 15u) {
        op->kind = XXEMUL_T32_TLS;
        op->d = (uint8_t)t;
    }
}

static int xxemul_arm32_decode_vfp(xxemul_arm_block_op *op, uint32_t word, int thumb)
{
    const unsigned rt = word >> 12u & 15u;
    if ((word & 0x0fff0fffu) == 0x0ef10a10u) {
        op->kind = XXEMUL_A32_VMRS;
        op->d = (uint8_t)rt;
    } else if ((word & 0x0fe00f7fu) == 0x0e000a10u && rt != 15u) {
        op->kind = (word & 0x00100000u) ? XXEMUL_A32_VFP_READ : XXEMUL_A32_VFP_WRITE;
        op->d = (uint8_t)rt;
        op->m = (uint8_t)((((word >> 16u) & 15u) * 2u + ((word >> 7u) & 1u)) * 4u);
    } else if (thumb && (word & 0x0fe00ed0u) == 0x0c400a10u) {
        const unsigned n = (word >> 16u) & 15u, m = word & 15u, high = (word >> 5u) & 1u;
        const int from_vfp = (word & 0x00100000u) != 0u;
        const unsigned slot = (word & 0x100u) ? (m | (high << 4u)) * 2u : m * 2u + high;
        if (rt == 15u || n == 15u || (from_vfp && rt == n) || (!(word & 0x100u) && slot == 31u)) return 0;
        op->kind = XXEMUL_T32_VFP_PAIR;
        op->d = (uint8_t)rt;
        op->n = (uint8_t)n;
        op->m = (uint8_t)(slot * 4u);
        op->flags = (uint8_t)from_vfp;
    } else {
        const vfp_operation fp = vfp_decode(word);
        if (fp.kind && fp.kind != VFP_FIXED) {
            switch (fp.kind) {
                case VFP_MOV: op->kind = XXEMUL_A32_VFP_COPY; break;
                case VFP_ADD: case VFP_SUB: case VFP_MUL: case VFP_DIV: case VFP_MLA: case VFP_MLS:
                    op->kind = fp.size == 8 ? XXEMUL_A32_VFP_D : XXEMUL_A32_VFP_S;
                    break;
                default: op->kind = XXEMUL_A32_VFP; break;
            }
            op->aux = fp.kind;
            op->d = fp.d;
            op->n = fp.n;
            op->m = fp.m;
            op->flags = fp.size;
        } else {
            const vfp_mem_operation mem = vfp_mem_decode(word);
            if (!mem.size_words) return 0;
            op->kind = XXEMUL_A32_VFP_MEMORY;
            op->d = mem.d;
            op->n = mem.n;
            op->aux = mem.size_words;
            op->flags = mem.flags;
            op->immediate = mem.offset;
        }
    }
    op->condition = (uint8_t)(word >> 28u);
    return 1;
}

/* Resolve the stack pointer as a register slot at decode time. */
#define XXEMUL_ARM32_PC_SLOT (15u * sizeof(uint64_t))
_Static_assert(offsetof(xxemul_arm_state, sp) <= UINT8_MAX, "ARM32 register slot must fit");
_Static_assert(offsetof(xxemul_arm_state, gpr) == 0u && sizeof(((xxemul_arm_state *)0)->gpr[0]) == sizeof(uint64_t) &&
                   offsetof(xxemul_arm_state, sp) != XXEMUL_ARM32_PC_SLOT, "ARM32 slots are offsets of 64-bit registers");
static inline uint8_t xxemul_arm32_slot(unsigned reg)
{
    return (uint8_t)(reg == 13u ? offsetof(xxemul_arm_state, sp) : reg * sizeof(uint64_t));
}

static inline uint32_t xxemul_arm32_slot_get(const xxemul_arm_state *state, unsigned slot)
{
    uint64_t value;
    memcpy(&value, (const uint8_t *)(const void *)state + slot, sizeof(value));
    return (uint32_t)value;
}

static inline void xxemul_arm32_slot_set(xxemul_arm_state *state, unsigned slot, uint32_t value)
{
    const uint64_t wide = value;
    memcpy((uint8_t *)(void *)state + slot, &wide, sizeof(wide));
}

/* IT changes both the condition and some narrow encodings' flag behavior.
 * Verify the instruction with the same IT decode option as the step path. */
static XXEMUL_ARM_NOINLINE int xxemul_thumb_it_decode(xxemul *emulator, xxemul_arm_block_op *op, const uint8_t *code,
                                                     uint32_t pc, uint8_t it)
{
    cdisasm_arm_instruction instruction;
    cdisasm_arm_decode_flags flags = CDISASM_ARM_DECODE_FLAGS_NONE_INITIALIZER;
    flags.bitmap[CDISASM_ARM_DECODE_FLAGS_OPTION_BITMAP] |= CDISASM_ARM_DECODE_OPTION_IN_IT_BLOCK;
    if (op->kind == XXEMUL_A32_IT || op->kind == XXEMUL_A32_CB || op->condition != 14u ||
        op->kind == XXEMUL_A32_VECTOR || op->kind == XXEMUL_A32_NEON || op->kind == XXEMUL_A32_STRUCTURE) return 0;
    if (cdisasm_arm_decode(emulator->cpu_id, CDISASM_ARM_MODE_T32, code, op->size, pc, &flags, &instruction) != op->size ||
        (instruction.instruction_flags & (CDISASM_ARM_INSTRUCTION_FLAG_ILLEGAL | CDISASM_ARM_INSTRUCTION_FLAG_UNPREDICTABLE)) ||
        instruction.name_id == CDISASM_ARM_NAME_IT || instruction.name_id == CDISASM_ARM_NAME_CBZ ||
        instruction.name_id == CDISASM_ARM_NAME_CBNZ || ((it & 7u) && xxemul_arm_writes_pc(&instruction))) return 0;
    if (op->kind == XXEMUL_A32_ALU && op->size == 2u &&
        !(instruction.instruction_flags & CDISASM_ARM_INSTRUCTION_FLAG_SETS_FLAGS) &&
        instruction.name_id != CDISASM_ARM_NAME_CMP && instruction.name_id != CDISASM_ARM_NAME_CMN &&
        instruction.name_id != CDISASM_ARM_NAME_TST)
        op->flags &= (uint8_t)~XXEMUL_A32_FLAGS;
    return 1;
}

#define XXEMUL_T32_IN_IT 16u
/* Sixteen instructions occupy at most 64 bytes. Store the start offset in
 * halfwords, so the dispatch loop only needs the guest PC on exits and for
 * operations that read it. */
static inline unsigned xxemul_arm32_op_offset(const xxemul_arm_block_op *op) { return (op->size >> 3u) * 2u; }
static inline unsigned xxemul_arm32_op_size(const xxemul_arm_block_op *op) { return op->size & 7u; }

static void xxemul_arm32_build_block(xxemul *emulator, xxemul_arm_block *block, const uint8_t *code, uint32_t pc, uint64_t end, int thumb)
{
    unsigned count = 0u, length = 0u;
    uint8_t it = 0u;
    while (count < XXEMUL_ARM_BLOCK_LENGTH && length + (thumb ? 2u : 4u) <= end - pc && length <= UINT32_MAX - pc) {
        xxemul_arm_block_op *op = &block->op[count];
        uint32_t word = (uint32_t)xxemul_arm64_load(code + length, thumb ? 2u : 4u);
        const int wide = !thumb || (word & 0xffffu) >= 0xe800u;

        if (wide && end - pc - length < 4u) break;
#if XXEMUL_ENABLE_ELF
        /* The four-byte fetch of xxemul_step() records a fault address for a
         * narrow instruction in the last two bytes of a mapping. Leave it one. */
        if (!wide && emulator->linux_process != NULL && end - pc - length < 4u) break;
#endif
        if (thumb && wide) word = word << 16u | (uint32_t)xxemul_arm64_load(code + length + 2u, 2u);
        op->kind = XXEMUL_A32_RAW;
        op->condition = 14u;
        op->flags = 0u;
        op->size = wide ? 4u : 2u;
        op->immediate = word;
        op->d = op->n = op->m = op->aux = 0u;
        if (!thumb) xxemul_arm32_decode_a32(op, word, pc + length);
        else if (!wide) xxemul_arm32_decode_t16(op, word, pc + length);
        else xxemul_arm32_decode_t32(op, word, pc + length);
        if (op->kind == XXEMUL_T32_EXCLUSIVE &&
            !xxemul_arm_fast_valid(emulator, CDISASM_ARM_MODE_T32, code + length, pc + length))
            op->kind = XXEMUL_T32_STOP;
        if (op->kind == XXEMUL_A32_RAW && wide && word >> 28u != 15u &&
            (word & 0x0c000e00u) == 0x0c000a00u && xxemul_arm32_decode_vfp(op, word, thumb) &&
            !xxemul_arm_fast_valid(emulator, thumb ? CDISASM_ARM_MODE_T32 : CDISASM_ARM_MODE_A32, code + length, pc + length))
            op->kind = XXEMUL_A32_RAW;
        if (op->kind == XXEMUL_A32_RAW && wide && word >> 28u >= 14u) {
            const uint32_t neon = arm_neon_word(word, thumb);
            if ((!thumb || neon != word) && (neon & 0xfe000000u) == 0xf2000000u) {
                const arm_vec_op vector = arm_vec_a32_decode(neon);
                /* The kind shares op->flags with other fields: four bits. */
                if (vector.kind && vector.kind < 16u && xxemul_arm_fast_valid(emulator, thumb ? CDISASM_ARM_MODE_T32 : CDISASM_ARM_MODE_A32,
                                                        code + length, pc + length)) {
                    op->kind = XXEMUL_A32_VECTOR;
                    xxemul_arm_set_vector(op, &vector);
                    op->condition = 14u;
                    const unsigned lane = vector.size == 8u ? 3u : vector.size == 4u ? 2u : vector.size == 2u;
                    op->flags |= (uint8_t)((vector.kind << 2u) | (lane << 6u));
                    op->size = 4u;
                } else if (!vector.kind && xxemul_arm_fast_valid(emulator, thumb ? CDISASM_ARM_MODE_T32 : CDISASM_ARM_MODE_A32,
                                                                code + length, pc + length)) {
                    op->kind = XXEMUL_A32_NEON;
                    op->immediate = neon;
                }
            } else if ((!thumb || neon != word) && (neon & 0xff100000u) == 0xf4000000u && xxemul_arm32_decode_structure(op, neon) &&
                       xxemul_arm_fast_valid(emulator, thumb ? CDISASM_ARM_MODE_T32 : CDISASM_ARM_MODE_A32,
                                             code + length, pc + length)) {
                op->kind = XXEMUL_A32_STRUCTURE;
                op->size = 4u;
            } else if (op->kind == XXEMUL_A32_RAW) op->size = 4u;
        }
        if (it && !xxemul_thumb_it_decode(emulator, op, code + length, pc + length, it)) break;
        if (thumb && op->kind == XXEMUL_A32_ALU && op->d != 13u && op->d != 15u && op->n != 13u) {
            const int constant = (op->flags & XXEMUL_A32_CONSTANT) != 0u;
            const unsigned shift = op->flags >> 3u;
            if (op->flags & XXEMUL_A32_FLAGS) {
                if (op->aux == 4u && op->m != 13u && (constant || (shift == 0u && op->immediate == 0u)))
                    op->kind = constant ? XXEMUL_T32_ADDS_IMM : XXEMUL_T32_ADDS_REG;
                else if (op->aux == 13u && constant && !(op->flags & XXEMUL_A32_SET_CARRY) && op->immediate <= 255u)
                    op->kind = XXEMUL_T32_MOVS_IMM;
            } else if (constant) {
                switch (op->aux) {
                    case 0u: op->kind = XXEMUL_T32_AND_IMM; break;
                    case 1u: op->kind = XXEMUL_T32_EOR_IMM; break;
                    case 12u: op->kind = XXEMUL_T32_ORR_IMM; break;
                    case 14u: op->kind = XXEMUL_T32_BIC_IMM; break;
                    default: break;
                }
            } else if (shift == 3u && op->immediate != 0u) {
                if (op->aux == 1u) op->kind = XXEMUL_T32_EOR_ROR;
                else if (op->aux == 13u) op->kind = XXEMUL_T32_ROR;
            }
        }
        if (thumb && op->kind == XXEMUL_A32_MULTIPLE && op->n == 13u && op->aux == 2u) {
            if (op->flags == 10u || (op->flags == 7u && op->immediate >> 4u == 15u)) {
                op->kind = op->flags == 10u ? XXEMUL_T32_PUSH_PAIR : XXEMUL_T32_POP_RETURN;
                op->d = (uint8_t)(op->immediate & 15u);
                op->m = (uint8_t)(op->immediate >> 4u);
            }
        }
        if (thumb) {
            if (op->kind == XXEMUL_A32_LOAD && (op->aux == 4u || op->aux == 1u))
                op->kind = op->aux == 4u ? XXEMUL_ARM32_LOAD_WORD : XXEMUL_ARM32_LOAD_BYTE;
            else if (op->kind == XXEMUL_A32_STORE && (op->aux == 4u || op->aux == 1u))
                op->kind = op->aux == 4u ? XXEMUL_ARM32_STORE_WORD : XXEMUL_ARM32_STORE_BYTE;
            else if (op->kind == XXEMUL_A32_LOAD_REG && op->aux == 4u)
                op->kind = XXEMUL_ARM32_LOAD_WORD_REG;
            else if (op->kind == XXEMUL_A32_STORE_INDEX && op->aux == 1u)
                op->kind = XXEMUL_ARM32_STORE_BYTE_INDEX;
        }
        if (op->kind == XXEMUL_A32_ALU) {
            const int constant = (op->flags & XXEMUL_A32_CONSTANT) != 0u;
            if (constant || (op->immediate == 0u && !(op->flags >> 3u))) {
                if (op->aux == 2u || op->aux == 10u) op->kind = constant ? XXEMUL_A32_SUB_IMM : XXEMUL_A32_SUB_REG;
                else if (op->aux == 13u && !(op->flags & XXEMUL_A32_FLAGS)) op->kind = constant ? XXEMUL_A32_MOVE_IMM : XXEMUL_A32_MOVE_REG;
                else if (op->aux == 4u && !(op->flags & XXEMUL_A32_FLAGS)) op->kind = constant ? XXEMUL_A32_ADD_IMM : XXEMUL_A32_ADD_REG;
            }
            if (op->kind == XXEMUL_A32_ALU && op->aux == 1u && !constant &&
                !(op->flags & XXEMUL_A32_FLAGS) && op->d != 13u && op->n != 13u && op->m != 13u) {
                const unsigned shift = op->flags >> 3u;
                if (op->immediate == 0u && shift == 0u) op->kind = XXEMUL_A32_EOR_REG;
                else if (op->immediate != 0u && shift < 3u) op->kind = (uint8_t)(XXEMUL_A32_EOR_LSL + shift);
            }
            if (op->kind == XXEMUL_A32_ALU && !(op->flags & XXEMUL_A32_FLAGS) &&
                (op->aux < 5u || op->aux > 11u) &&
                (constant || (op->flags >> 3u) != 3u || op->immediate != 0u))
                op->kind = XXEMUL_A32_ALU_NO_FLAGS;
        } else if (op->kind == XXEMUL_A32_RAW) {
            op->condition = 14u;
            op->immediate = word;
        }
        if (op->kind == XXEMUL_A32_BRANCH && op->immediate == (pc | (unsigned)thumb)) op->flags |= XXEMUL_A32_REPLAY;
        if (!it && count != 0u && op->kind == XXEMUL_A32_BRANCH && !(op->flags & XXEMUL_A32_LINK)) {
            xxemul_arm_block_op *prev = op - 1;
            if ((prev->kind == XXEMUL_A32_SUB_REG || prev->kind == XXEMUL_A32_SUB_IMM) &&
                (prev->flags & XXEMUL_A32_FLAGS) && !(prev->condition & XXEMUL_T32_IN_IT)) {
                prev->flags |= (uint8_t)(XXEMUL_A32_FOLLOW_BRANCH | ((op->flags & XXEMUL_A32_REPLAY) ? XXEMUL_A32_FOLLOW_REPLAY : 0u));
                prev->aux = op->condition;
            }
        }
        switch (op->kind) {
            case XXEMUL_A32_MOVE_REG:
            case XXEMUL_A32_MOVE_IMM:
            case XXEMUL_A32_ADD_REG:
            case XXEMUL_A32_ADD_IMM:
            case XXEMUL_A32_SUB_REG:
            case XXEMUL_A32_SUB_IMM:
                op->d = xxemul_arm32_slot(op->d);
                op->m = xxemul_arm32_slot(op->m);
                /* fall through */
            case XXEMUL_ARM32_LOAD_WORD:
            case XXEMUL_ARM32_LOAD_BYTE:
            case XXEMUL_ARM32_STORE_WORD:
            case XXEMUL_ARM32_STORE_BYTE:
            case XXEMUL_ARM32_LOAD_WORD_REG:
            case XXEMUL_ARM32_STORE_BYTE_INDEX:
            case XXEMUL_A32_LOAD:
            case XXEMUL_A32_LOAD_REG:
            case XXEMUL_A32_LOAD_INDEX:
            case XXEMUL_A32_STORE:
            case XXEMUL_A32_STORE_REG:
            case XXEMUL_A32_STORE_INDEX:
                op->n = xxemul_arm32_slot(op->n);
                break;
            default: break;
        }
        ++count;
        length += op->size;
        if (it) {
            op->condition = (uint8_t)(XXEMUL_T32_IN_IT | (it >> 4u));
            op->immediate |= (uint64_t)it << 56u;
            it = (it & 7u) ? (uint8_t)((it & 0xe0u) | ((it << 1u) & 0x1fu)) : 0u;
        } else if (op->kind == XXEMUL_A32_IT) {
            if (((word >> 4u) & 15u) >= 14u) break;
            it = (uint8_t)word;
        }
        if (op->kind == XXEMUL_A32_EXCHANGE || op->kind == XXEMUL_T32_TABLE ||
            (op->kind == XXEMUL_A32_BRANCH && (op->flags & XXEMUL_A32_BRANCH_ALWAYS))) break;
    }
    block->count = count;
    block->length = length;
    block->fetch_offset = count ? length - block->op[count - 1u].size : 0u;
    memcpy(block->bytes, code, length);
    if (thumb) {
        unsigned offset_in_block = 0u;
        for (unsigned i = 0u; i < count; ++i) {
            xxemul_arm_block_op *op = &block->op[i];
            const unsigned size = op->size;
            op->size = (uint8_t)(size | (offset_in_block << 2u));
            offset_in_block += size;
        }
        for (unsigned i = 0u; i < count; ++i) {
            xxemul_arm_block_op *branch = &block->op[i];
            const uint32_t target = (uint32_t)branch->immediate;
            const uint32_t offset = (target & ~1u) - pc;
            if ((branch->kind != XXEMUL_A32_BRANCH && branch->kind != XXEMUL_A32_CB) ||
                !(target & 1u) || offset >= length || (branch->condition & XXEMUL_T32_IN_IT)) continue;
            for (unsigned j = 1u; j < count; ++j) {
                const xxemul_arm_block_op *destination = &block->op[j];
                if (xxemul_arm32_op_offset(destination) == offset && !(destination->condition & XXEMUL_T32_IN_IT)) {
                    branch->aux = (uint8_t)(j + 1u);
                    break;
                }
            }
        }
    }
}

/* Inside IT, both the condition and which instructions may change flags
 * depend on the live IT state. Leave that validation to the original path. */
static int xxemul_arm32_thumb_it(xxemul *emulator, xxemul_arm32_run *run, uint32_t word, unsigned *size)
{
    const uint8_t it = xxemul_arm_itstate(emulator);
    const int wide = (word & 0xffffu) >= 0xe800u;
    int outcome;

    if (!(it & 15u) || (wide && (run->pc & 0xfffu) == 0xffeu)) return XXEMUL_ARM32_STOP;
    word = wide ? word << 16u | word >> 16u : word & 0xffffu;
    if (!wide && (word & 0xff00u) == 0xbf00u && (word & 15u) != 0u) return XXEMUL_ARM32_STOP;
    if ((it & 7u) != 0u && xxemul_arm32_jumps(word, wide)) return XXEMUL_ARM32_STOP;
    if (!xxemul_arm64_condition(emulator->arm.pstate, it >> 4u)) {
        /* These simple encodings are valid in IT even when skipped. A skipped
         * instruction with other constraints still goes through the decoder. */
        if (wide || ((word & 0xf800u) != 0x2000u &&
                     (word & 0xff00u) != 0x4600u &&
                     (word & 0xff87u) != 0x4700u)) return XXEMUL_ARM32_STOP;
        if ((word & 0xff00u) == 0x4600u && (!xxemul_arm32_plain((word >> 3u) & 15u) || !xxemul_arm32_plain((word >> 4u & 8u) | (word & 7u)))) return XXEMUL_ARM32_STOP;
        if ((word & 0xff00u) == 0x4700u && !xxemul_arm32_plain((word >> 3u) & 15u)) return XXEMUL_ARM32_STOP;
        xxemul_arm_advance_it(emulator, it);
        *size = 2u;
        return XXEMUL_ARM32_NEXT;
    }
    outcome = wide ? xxemul_arm32_t32(emulator, run, word, 1) : xxemul_arm32_t16(emulator, run, word, 1);
    if (outcome != XXEMUL_ARM32_STOP) xxemul_arm_advance_it(emulator, it);
    *size = wide ? 4u : 2u;
    return outcome;
}

/* Keep the register-list copies and mapping checks out of the integer loop. */
static XXEMUL_ARM_NOINLINE int xxemul_arm32_vfp_memory(xxemul *emulator, xxemul_arm32_run *run,
                                                      const xxemul_arm_block_op *op, uint32_t pc, int thumb)
{
    const unsigned flags = op->flags, bytes = op->aux * 4u;
    const int load = (flags & VFP_LOAD) != 0u;
    const uint32_t base = op->n == 15u ? (pc + (thumb ? 4u : 8u)) & ~3u : xxemul_arm32_r(emulator, op->n);
    const uint32_t next = base + (uint32_t)op->immediate;
    const uint32_t address = flags & VFP_INCREMENT_AFTER ? base : next;
    uint8_t *reg = (uint8_t *)(void *)&emulator->arm.v + op->d;
    uint8_t *data, *to;
    const uint8_t *from;
    if (address > UINT32_MAX - (bytes - 1u)) return 0;
    data = xxemul_arm64_data(emulator, &run->view, address, bytes, !load);
    if (data == NULL) return 0;
    to = load ? reg : data;
    from = load ? data : reg;
    if (bytes == 8u) memcpy(to, from, 8u);
    else if (bytes == 4u) memcpy(to, from, 4u);
    else memcpy(to, from, bytes);
    if (!load) xxemul_arm_block_written(&run->view, data, bytes);
    if (flags & VFP_WRITEBACK) xxemul_arm32_set(emulator, op->n, next);
    return 1;
}

/* Keep the 32-bit operands of a subtraction for later conditions. This
 * includes the signed result and overflow tests, so a branch need not write
 * flags that the next iteration will replace. */
typedef struct xxemul_arm32_comparison {
    uint32_t left, right;
    int pending;
} xxemul_arm32_comparison;

static XXEMUL_ARM_NOINLINE void xxemul_arm32_settle(xxemul *emulator, xxemul_arm32_comparison *cmp)
{
    (void)xxemul_arm64_add(emulator, cmp->left, ~cmp->right, 1u, 0, 1);
    cmp->pending = 0;
}

static inline unsigned xxemul_arm32_compare(uint32_t left, uint32_t right, unsigned condition)
{
    unsigned passed;
    if (condition < 2u) return (left == right) ^ condition;
    switch (condition >> 1u) {
        case 1u: passed = left >= right; break;
        case 2u: passed = (left - right) >> 31u; break;
        case 3u: passed = ((left ^ right) & (left ^ (left - right))) >> 31u; break;
        case 4u: passed = left > right; break;
        case 5u: passed = (left ^ XXEMUL_ARM_FLAG_N) >= (right ^ XXEMUL_ARM_FLAG_N); break;
        case 6u: passed = (left ^ XXEMUL_ARM_FLAG_N) > (right ^ XXEMUL_ARM_FLAG_N); break;
        default: return 1u;
    }
    return passed ^ (condition & 1u);
}

/* Use two choices for Thumb, where the image and shared libraries compete
 * for slots. The primary slot's high key bit identifies the older way. */
#define XXEMUL_ARM32_OLDER_PRIMARY (UINT64_C(1) << 63u)
static inline xxemul_arm_block *xxemul_thumb_block(xxemul_arm_block *blocks, uint64_t key)
{
    uint32_t hash = (uint32_t)(key >> 1u);
    xxemul_arm_block *primary, *secondary;
    uint64_t saved;
    hash = (hash ^ (hash >> 16u)) * UINT32_C(0x7feb352d);
    hash ^= hash >> 15u;
    primary = blocks + (hash & (XXEMUL_ARM_BLOCK_SLOTS / 2u - 1u));
    secondary = primary + XXEMUL_ARM_BLOCK_SLOTS / 2u;
    saved = primary->key;
    if ((saved & ~XXEMUL_ARM32_OLDER_PRIMARY) == key) {
        if (saved != key) primary->key = key;
        return primary;
    }
    if (secondary->key == key) {
        if (!(saved & XXEMUL_ARM32_OLDER_PRIMARY)) primary->key = saved | XXEMUL_ARM32_OLDER_PRIMARY;
        return secondary;
    }
    if (!saved || (saved & XXEMUL_ARM32_OLDER_PRIMARY)) return primary;
    primary->key = saved | XXEMUL_ARM32_OLDER_PRIMARY;
    return secondary;
}

static XXEMUL_ARM_NOINLINE int xxemul_thumb_pair(xxemul *emulator, xxemul_arm32_run *run, const xxemul_arm_block_op *op)
{
    const unsigned flags = op->flags;
    const int load = (flags & XXEMUL_T32_PAIR_LOAD) != 0u;
    const uint32_t base = xxemul_arm32_r(emulator, op->n);
    const uint32_t next = base + (uint32_t)op->immediate;
    const uint32_t address = flags & XXEMUL_T32_PAIR_AFTER ? base : next;
    uint8_t *data;
    if (address > UINT32_MAX - 7u) return 0;
    data = xxemul_arm32_data(emulator, run, address, 8u, !load);
    if (data == NULL) return 0;
    if (load) {
        emulator->arm.gpr[op->d] = xxemul_arm64_load(data, 4u);
        emulator->arm.gpr[op->m] = xxemul_arm64_load(data + 4, 4u);
    } else {
        xxemul_arm64_store(data, emulator->arm.gpr[op->d], 4u);
        xxemul_arm64_store(data + 4, emulator->arm.gpr[op->m], 4u);
        xxemul_arm_block_written(&run->view, data, 8u);
    }
    if (flags & XXEMUL_T32_PAIR_WRITEBACK) xxemul_arm32_set(emulator, op->n, next);
    return 1;
}

static XXEMUL_ARM_NOINLINE int xxemul_thumb_exclusive(xxemul *emulator, xxemul_arm32_run *run, const xxemul_arm_block_op *op)
{
    const uint32_t address = (uint32_t)emulator->arm.gpr[op->n] + (uint32_t)op->immediate;
    uint32_t value;
    int success;
    if ((address & 3u) || !xxemul_arm32_load(emulator, run, address, 4u, 0, &value)) return 0;
    if (op->flags) {
        emulator->arm.gpr[op->m] = value;
        emulator->arm_exclusive_address = address;
        emulator->arm_exclusive_value[0] = value;
        emulator->arm_exclusive_size = 4u;
        return 1;
    }
    success = emulator->arm_exclusive_size == 4u && emulator->arm_exclusive_address == address && emulator->arm_exclusive_value[0] == value;
    if (success && !xxemul_arm32_save(emulator, run, address, 4u, (uint32_t)emulator->arm.gpr[op->m])) return 0;
    emulator->arm_exclusive_size = 0u;
    emulator->arm.gpr[op->d] = !success;
    return 1;
}

static XXEMUL_ARM_NOINLINE uint64_t xxemul_thumb_run_blocks(xxemul *emulator, xxemul_arm32_run *run, uint64_t limit)
{
    xxemul_arm_block *const blocks = xxemul_arm_blocks(emulator);
    const uint8_t *code = NULL; /* host address of code_low */
    uint64_t done = 0u, code_low = 1u, code_high = 0u;
    uint64_t *const r = emulator->arm.gpr;
    int exit_thumb = 1;
    unsigned i = 0u, first = 0u;
    xxemul_arm_block_op *link = NULL;
    uint32_t pc;
    xxemul_arm32_comparison cmp = {0};

    if (blocks == NULL || emulator->arm.pc > UINT32_MAX) return 0u;
#if XXEMUL_ENABLE_ELF
    run->linux_memory = run->view.linux_process ? xxemul_linux_fast_memory_get(run->view.linux_process) : NULL;
#endif
    run->read.length = run->write.length = 0u;
    run->read.low = run->write.low = 0u;
    pc = (uint32_t)emulator->arm.pc;
    while (done < limit) {
        const uint32_t block_pc = pc;
        const uint64_t key = (uint64_t)pc + 2u;
        xxemul_arm_block *block;
        const uint8_t *start;
        unsigned count;

        if (pc < code_low || pc >= code_high) {
            if ((pc & 1u) || !xxemul_arm64_code(emulator, &run->view, pc, &code_low, &code_high, &code)) break;
        }

        start = code + (size_t)(pc - code_low);
        if (emulator->arm.pstate & XXEMUL_ARM_IT_MASK) {
            unsigned size = 0u;
            int outcome;
            if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
            run->pc = pc;
            /* code_high is where the last whole word may start, except on
             * Windows, where it is the end of the page. Only there can the
             * second half of the word be missing. */
            outcome = xxemul_arm32_thumb_it(emulator, run, (uint32_t)xxemul_arm64_load(start, (pc & 0xfffu) == 0xffeu ? 2u : 4u), &size);
            if (outcome == XXEMUL_ARM32_STOP) break;
            if (outcome == XXEMUL_ARM32_NEXT) pc += size;
            else {
                exit_thumb = (int)(run->target & 1u);
                pc = run->target & ~1u;
                if (!exit_thumb) { ++done; break; }
            }
            ++done;
            link = NULL;
            continue;
        }
        /* A link is only a prediction of the slot. The target still has to
         * match the current instruction set, fetch bounds and code bytes. */
        block = NULL;
        if (link != NULL) {
            const unsigned hint = (unsigned)(link->immediate >> 32u) & 0xffffu;
            if (hint != 0u && (blocks[hint - 1u].key & ~XXEMUL_ARM32_OLDER_PRIMARY) == key)
                block = &blocks[hint - 1u];
            else {
                block = xxemul_thumb_block(blocks, key);
                link->immediate = (link->immediate & ~UINT64_C(0xffff00000000)) |
                                  (uint64_t)(block - blocks + 1) << 32u;
            }
            link = NULL;
        } else block = xxemul_thumb_block(blocks, key);
        if ((block->key & ~XXEMUL_ARM32_OLDER_PRIMARY) != key || block->fetch_offset >= code_high - pc || memcmp(block->bytes, start, block->length) != 0) {
            uint64_t end = code_high;
#if XXEMUL_ENABLE_ELF
            if (run->view.linux_process != NULL) end += 3u;
#endif
            xxemul_arm32_build_block(emulator, block, start, pc, end, 1);
            block->key = block->count != 0u ? key : 0u;
        }
        if (block->count == 0u) break;
        run->view.block_start = (uintptr_t)start;
        run->view.block_length = block->length;
    replay:
        count = block->count;
        if (limit - done < count - first) count = first + (unsigned)(limit - done);
        for (i = first; i < count; ++i) {
            xxemul_arm_block_op *op = &block->op[i];
            unsigned local_target;
            const unsigned d = op->d, n = op->n, m = op->m, aux = op->aux, flags = op->flags;
            const uint32_t imm = (uint32_t)op->immediate;
            uint32_t value, address, base;
            unsigned carry;
            int outcome;
            if (op->condition != 14u) {
                const unsigned condition = op->condition & 15u;
                if (op->condition & XXEMUL_T32_IN_IT)
                    xxemul_arm_advance_it(emulator, (uint8_t)(op->immediate >> 56u));
                if (!(cmp.pending ? xxemul_arm32_compare(cmp.left, cmp.right, condition) :
                      (unsigned)xxemul_arm64_condition(emulator->arm.pstate, condition))) goto next;
            }
            switch (op->kind) {
                case XXEMUL_ARM32_LOAD_WORD_REG:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + ((uint32_t)r[m] << imm);
                    goto load_word;
                case XXEMUL_ARM32_LOAD_WORD:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                load_word:
                    if (!xxemul_arm32_load(emulator, run, address, 4u, 0, &value)) goto instruction_stopped;
                    r[d] = value;
                    break;
                case XXEMUL_ARM32_LOAD_BYTE:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                    if (!xxemul_arm32_load(emulator, run, address, 1u, 0, &value)) goto instruction_stopped;
                    r[d] = value;
                    break;
                case XXEMUL_ARM32_STORE_WORD:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                    if (!xxemul_arm32_save(emulator, run, address, 4u, (uint32_t)r[d])) goto instruction_stopped;
                    goto written;
                case XXEMUL_ARM32_STORE_BYTE_INDEX:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    address = base + (flags ? 0u : imm);
                    if (!xxemul_arm32_save(emulator, run, address, 1u, (uint32_t)r[d])) goto instruction_stopped;
                    xxemul_arm32_slot_set(&emulator->arm, n, base + imm);
                    goto written;
                case XXEMUL_ARM32_STORE_BYTE:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                    if (!xxemul_arm32_save(emulator, run, address, 1u, (uint32_t)r[d])) goto instruction_stopped;
                    goto written;
                case XXEMUL_T32_PUSH_PAIR: {
                    uint8_t *data;
                    address = (uint32_t)emulator->arm.sp - 8u;
                    if (address > UINT32_MAX - 8u) goto instruction_stopped;
                    data = xxemul_arm32_data(emulator, run, address, 8u, 1);
                    if (data == NULL) goto instruction_stopped;
                    xxemul_arm64_store(data, r[d], 4u);
                    xxemul_arm64_store(data + 4, r[m], 4u);
                    xxemul_arm_block_written(&run->view, data, 8u);
                    emulator->arm.sp = address;
                    goto written;
                }
                case XXEMUL_T32_POP_RETURN: {
                    const uint8_t *data;
                    address = (uint32_t)emulator->arm.sp;
                    if (address > UINT32_MAX - 8u) goto instruction_stopped;
                    data = xxemul_arm32_data(emulator, run, address, 8u, 0);
                    if (data == NULL) goto instruction_stopped;
                    value = (uint32_t)xxemul_arm64_load(data + 4, 4u);
                    if ((value & 3u) == 2u) goto instruction_stopped;
                    r[d] = xxemul_arm64_load(data, 4u);
                    emulator->arm.sp = address + 8u;
                    run->target = value;
                    goto jump;
                }
                case XXEMUL_T32_ADDS_REG:
                case XXEMUL_T32_ADDS_IMM:
                    cmp.pending = 0;
                    r[d] = xxemul_arm64_add(emulator, (uint32_t)r[n], op->kind == XXEMUL_T32_ADDS_IMM ? imm : (uint32_t)r[m], 0u, 0, 1);
                    break;
                case XXEMUL_T32_MOVS_IMM:
                    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
                    r[d] = imm;
                    emulator->arm.pstate = (emulator->arm.pstate & ~(XXEMUL_ARM_FLAG_N | XXEMUL_ARM_FLAG_Z)) | (imm == 0u ? XXEMUL_ARM_FLAG_Z : 0u);
                    break;
                case XXEMUL_T32_EOR_ROR:
                    value = (uint32_t)r[m];
                    r[d] = (uint32_t)r[n] ^ (value >> imm | value << (32u - imm));
                    break;
                case XXEMUL_T32_ROR:
                    value = (uint32_t)r[m];
                    r[d] = value >> imm | value << (32u - imm);
                    break;
                case XXEMUL_T32_AND_IMM:
                    r[d] = (uint32_t)r[n] & imm; break;
                case XXEMUL_T32_BIC_IMM:
                    r[d] = (uint32_t)r[n] & ~imm; break;
                case XXEMUL_T32_ORR_IMM:
                    r[d] = (uint32_t)r[n] | imm; break;
                case XXEMUL_T32_EOR_IMM:
                    r[d] = (uint32_t)r[n] ^ imm; break;
                case XXEMUL_T32_VFP_PAIR: {
                    uint8_t *const reg = (uint8_t *)(void *)&emulator->arm.v + m;
                    if (flags) {
                        xxemul_arm32_set(emulator, d, (uint32_t)xxemul_arm64_load(reg, 4u));
                        xxemul_arm32_set(emulator, n, (uint32_t)xxemul_arm64_load(reg + 4, 4u));
                    } else {
                        xxemul_arm64_store(reg, xxemul_arm32_r(emulator, d), 4u);
                        xxemul_arm64_store(reg + 4, xxemul_arm32_r(emulator, n), 4u);
                    }
                    break;
                }
                case XXEMUL_T32_STOP: goto instruction_stopped;
                case XXEMUL_T32_NOP:
                    break;
                case XXEMUL_T32_TLS:
                    if (run->view.flat || emulator->linux_process == NULL) goto instruction_stopped;
                    r[d] = emulator->arm_thread_pointer_valid ? (uint32_t)emulator->arm_thread_pointer : 0u;
                    break;
                case XXEMUL_T32_TABLE:
                    address = (n == 15u ? imm : (uint32_t)r[n]) + ((uint32_t)r[m] << aux);
                    if (!xxemul_arm32_load(emulator, run, address, 1u << aux, 0, &value)) goto instruction_stopped;
                    run->target = (imm + value * 2u) | 1u;
                    goto jump;
                case XXEMUL_T32_PAIR:
                    if (!xxemul_thumb_pair(emulator, run, op)) goto instruction_stopped;
                    goto written;
                case XXEMUL_T32_EXCLUSIVE:
                    if (!xxemul_thumb_exclusive(emulator, run, op)) goto instruction_stopped;
                    goto written;
                case XXEMUL_T32_CLEAR_EXCLUSIVE:
                    emulator->arm_exclusive_size = 0u;
                    break;
                case XXEMUL_T32_EXTRACT:
                    r[d] = xxemul_arm32_extract((uint32_t)r[n], imm, aux, flags != 0u);
                    break;
                case XXEMUL_T32_INSERT:
                    r[d] = xxemul_arm32_insert((uint32_t)r[d], n == 15u ? 0u : (uint32_t)r[n], imm, aux);
                    break;
                case XXEMUL_T32_EXTEND:
                    carry = 0u;
                    value = xxemul_arm32_shift((uint32_t)r[m], 3u, imm, &carry);
                    value = xxemul_arm32_extract(value, 0u, aux, flags != 0u);
                    r[d] = value + (n == 15u ? 0u : (uint32_t)r[n]);
                    break;
                case XXEMUL_T32_CLZ:
                    value = (uint32_t)r[m];
                    carry = 0u;
                    while (carry < 32u && !(value >> 31u)) { value <<= 1u; ++carry; }
                    r[d] = carry;
                    break;
                case XXEMUL_T32_DIVIDE:
                    r[d] = xxemul_arm32_divide((uint32_t)r[n], (uint32_t)r[m], flags != 0u);
                    break;
                case XXEMUL_T32_LONG:
                    xxemul_arm32_multiply_long(emulator, aux, d, (uint32_t)r[n], (uint32_t)r[m], !(flags & 2u), flags >= 4u, 0);
                    break;
                case XXEMUL_T32_MLS:
                    r[n] = (uint32_t)r[d] - (uint32_t)r[m] * (uint32_t)r[aux];
                    break;
                case XXEMUL_A32_VECTOR: {
                    const unsigned kind = flags >> 2u & 15u;
                    if (kind == ARM_VEC_FLOAT || kind == ARM_VEC_CONVERT) xxemul_arm32_fp_enter(&emulator->arm, run, 1);
                    arm_vec_execute(vfp_d(emulator, d), vfp_d(emulator, n), vfp_d(emulator, m),
                                    kind, aux, 1u << (flags >> 6u), flags, op->immediate, 0);
                    break;
                }
                case XXEMUL_A32_NEON:
                    xxemul_arm32_fp_enter(&emulator->arm, run, 1);
                    if (!simd_data(emulator, imm)) goto instruction_stopped;
                    break;
                case XXEMUL_A32_STRUCTURE:
                    if (!xxemul_arm_structure(emulator, &run->view, op, 0)) goto instruction_stopped;
                    goto written;
                case XXEMUL_A32_VFP_S: xxemul_arm32_arithmetic(&emulator->arm, run, op, 4); break;
                case XXEMUL_A32_VFP_D: xxemul_arm32_arithmetic(&emulator->arm, run, op, 8); break;
                case XXEMUL_A32_VFP_COPY: xxemul_arm32_vfp_copy(&emulator->arm, op); break;
                case XXEMUL_A32_VFP:
                    xxemul_arm32_fp_enter(&emulator->arm, run, 0);
                    vfp_execute(emulator, aux, d, n, m, flags);
                    break;
                case XXEMUL_A32_VFP_MEMORY:
                    if (!xxemul_arm32_vfp_memory(emulator, run, op, block_pc + xxemul_arm32_op_offset(op), 1)) goto instruction_stopped;
                    goto written;
                case XXEMUL_A32_VFP_READ:
                    xxemul_arm32_set(emulator, d, (uint32_t)xxemul_arm64_load((const uint8_t *)(const void *)&emulator->arm.v + m, 4u));
                    break;
                case XXEMUL_A32_VFP_WRITE:
                    xxemul_arm64_store((uint8_t *)(void *)&emulator->arm.v + m, xxemul_arm32_r(emulator, d), 4u);
                    break;
                case XXEMUL_A32_VMRS:
                    if (d == 15u) {
                        cmp.pending = 0;
                        emulator->arm.pstate = (emulator->arm.pstate & UINT32_C(0x0fffffff)) | (emulator->arm.fpsr & UINT32_C(0xf0000000));
                    } else xxemul_arm32_set(emulator, d, xxemul_arm32_fpscr(&emulator->arm, run));
                    break;
                case XXEMUL_A32_MOVW: r[d] = imm; break;
                case XXEMUL_A32_MOVT: r[d] = (uint32_t)(imm << 16u) | ((uint32_t)r[d] & 0xffffu); break;
                case XXEMUL_A32_UXTB: r[d] = (uint8_t)r[m]; break;
                case XXEMUL_A32_MUL: r[n] = (uint32_t)r[m] * (uint32_t)r[aux]; break;
                case XXEMUL_A32_MLA: r[n] = (uint32_t)r[m] * (uint32_t)r[aux] + (uint32_t)r[d]; break;
                case XXEMUL_A32_EOR_REG: r[d] = (uint32_t)r[n] ^ (uint32_t)r[m]; break;
                case XXEMUL_A32_EOR_LSL: r[d] = (uint32_t)r[n] ^ ((uint32_t)r[m] << imm); break;
                case XXEMUL_A32_EOR_LSR: r[d] = (uint32_t)r[n] ^ ((uint32_t)r[m] >> imm); break;
                case XXEMUL_A32_EOR_ASR: r[d] = (uint32_t)r[n] ^ (uint32_t)xxemul_arm64_extend((uint32_t)r[m] >> imm, 32u - imm); break;
                case XXEMUL_A32_MOVE_REG: xxemul_arm32_slot_set(&emulator->arm, d, xxemul_arm32_slot_get(&emulator->arm, m)); break;
                case XXEMUL_A32_MOVE_IMM: xxemul_arm32_slot_set(&emulator->arm, d, imm); break;
                case XXEMUL_A32_ADD_REG: xxemul_arm32_slot_set(&emulator->arm, d, xxemul_arm32_slot_get(&emulator->arm, n) + xxemul_arm32_slot_get(&emulator->arm, m)); break;
                case XXEMUL_A32_ADD_IMM: xxemul_arm32_slot_set(&emulator->arm, d, xxemul_arm32_slot_get(&emulator->arm, n) + imm); break;
                case XXEMUL_A32_SUB_REG:
                case XXEMUL_A32_SUB_IMM:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    value = op->kind == XXEMUL_A32_SUB_IMM ? imm : xxemul_arm32_slot_get(&emulator->arm, m);
                    if (d != XXEMUL_ARM32_PC_SLOT) xxemul_arm32_slot_set(&emulator->arm, d, base - value);
                    if (flags & XXEMUL_A32_FLAGS) {
                        cmp.left = base;
                        cmp.right = value;
                        cmp.pending = 1;
                        if ((flags & XXEMUL_A32_FOLLOW_BRANCH) && i + 1u < count) {
                            ++i;
                            if (xxemul_arm32_compare(base, value, aux)) {
                                xxemul_arm_block_op *branch;
                                if (flags & XXEMUL_A32_FOLLOW_REPLAY) goto restart;
                                branch = &block->op[i];
                                run->target = (uint32_t)branch->immediate;
                                local_target = branch->aux;
                                if (local_target != 0u) goto local;
                                link = branch;
                                goto jump;
                            }
                        }
                    }
                    break;
                case XXEMUL_A32_ALU_NO_FLAGS:
                    if (flags & XXEMUL_A32_CONSTANT) value = imm;
                    else {
                        carry = 0u;
                        value = xxemul_arm32_operand(emulator, xxemul_arm32_r(emulator, m), flags >> 3u, imm, &carry);
                    }
                    value = xxemul_arm32_alu(emulator, aux, xxemul_arm32_r(emulator, n), value, 0, 0u);
                    xxemul_arm32_set(emulator, d, value);
                    break;
                case XXEMUL_A32_ALU:
                    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
                    carry = xxemul_arm32_carry(emulator);
                    if (flags & XXEMUL_A32_CONSTANT) {
                        value = imm;
                        if (flags & XXEMUL_A32_SET_CARRY) carry = value >> 31u;
                    } else {
                        value = xxemul_arm32_r(emulator, m);
                        if (imm || (flags >> 3u)) value = xxemul_arm32_operand(emulator, value, flags >> 3u, imm, &carry);
                    }
                    value = xxemul_arm32_alu(emulator, aux, xxemul_arm32_r(emulator, n), value, flags & XXEMUL_A32_FLAGS, carry);
                    if (d != 15u) xxemul_arm32_set(emulator, d, value);
                    break;
                case XXEMUL_A32_LOAD_INDEX:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    address = base + (flags ? 0u : imm);
                    if (!xxemul_arm32_load(emulator, run, address, aux & 7u, aux & XXEMUL_T32_SIGNED, &value)) goto instruction_stopped;
                    r[d] = value;
                    xxemul_arm32_slot_set(&emulator->arm, n, base + imm);
                    break;
                case XXEMUL_A32_LOAD_REG:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + ((uint32_t)r[m] << imm);
                    goto load;
                case XXEMUL_A32_LOAD:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                    goto load;
                case XXEMUL_A32_LITERAL:
                    address = imm;
                load:
                    if (!xxemul_arm32_load(emulator, run, address, aux & 7u, aux & XXEMUL_T32_SIGNED, &value)) goto instruction_stopped;
                    r[d] = value;
                    break;
                case XXEMUL_A32_STORE_INDEX:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    address = base + (flags ? 0u : imm);
                    if (!xxemul_arm32_save(emulator, run, address, aux, (uint32_t)r[d])) goto instruction_stopped;
                    xxemul_arm32_slot_set(&emulator->arm, n, base + imm);
                    goto written;
                case XXEMUL_A32_STORE_REG:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + ((uint32_t)r[m] << imm);
                    goto store;
                case XXEMUL_A32_STORE:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                store:
                    if (!xxemul_arm32_save(emulator, run, address, aux, (uint32_t)r[d])) goto instruction_stopped;
                    goto written;
                case XXEMUL_A32_CB:
                    if (((uint32_t)r[d] != 0u) != (flags != 0u)) break;
                    run->target = imm;
                    local_target = aux;
                    if (local_target != 0u) goto local;
                    link = op;
                    goto jump;
                case XXEMUL_A32_BRANCH:
                    if (flags & XXEMUL_A32_LINK)
                        r[14] = (block_pc + xxemul_arm32_op_offset(op) + xxemul_arm32_op_size(op)) | 1u;
                    if (flags & XXEMUL_A32_REPLAY) goto restart;
                    run->target = imm;
                    local_target = aux;
                    if (local_target != 0u) goto local;
                    link = op;
                    goto jump;
                case XXEMUL_A32_EXCHANGE:
                    value = xxemul_arm32_r(emulator, m);
                    if ((value & 3u) == 2u) goto instruction_stopped;
                    if (flags & XXEMUL_A32_LINK)
                        r[14] = (block_pc + xxemul_arm32_op_offset(op) + xxemul_arm32_op_size(op)) | 1u;
                    run->target = value;
                    goto jump;
                case XXEMUL_A32_MULTIPLE:
                    outcome = xxemul_arm32_small_multiple(emulator, run, op);
                    if (outcome == XXEMUL_ARM32_STOP) goto instruction_stopped;
                    if (outcome == XXEMUL_ARM32_JUMP) goto jump;
                    goto written;
                case XXEMUL_A32_IT:
                    if (((imm >> 4u) & 15u) >= 14u) goto instruction_stopped;
                    xxemul_arm_set_itstate(emulator, (uint8_t)imm);
                    break;
                default:
                    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
                    run->pc = block_pc + xxemul_arm32_op_offset(op);
                    if (xxemul_arm32_op_size(op) == 4u) outcome = xxemul_arm32_t32(emulator, run, imm, op->condition & XXEMUL_T32_IN_IT);
                    else outcome = xxemul_arm32_t16(emulator, run, imm, op->condition & XXEMUL_T32_IN_IT);
                    if (outcome == XXEMUL_ARM32_STOP) goto instruction_stopped;
                    if (outcome == XXEMUL_ARM32_JUMP) goto jump;
                written:
                    if (!run->view.block_length) {
                        ++i;
                        goto sequential;
                    }
                    break;
            }
            goto next;
        instruction_stopped:
            pc = block_pc + xxemul_arm32_op_offset(op);
            if (op->condition & XXEMUL_T32_IN_IT)
                xxemul_arm_set_itstate(emulator, (uint8_t)(op->immediate >> 56u));
            goto stopped;
        next:
            continue;
        local:
            done += i + 1u - first;
            first = local_target - 1u;
            if (done < limit) goto replay;
            i = first;
            pc = run->target & ~1u;
            goto block_done;
        jump:
            ++i;
            exit_thumb = (int)(run->target & 1u);
            pc = run->target & ~1u;
            if (!exit_thumb) goto stopped;
            goto block_done;
        restart:
            done += i + 1u - first;
            first = 0u;
            pc = block_pc;
            if (done < limit) goto replay;
            i = 0u;
            goto block_done;
        }
    sequential:
        pc = block_pc + (i == block->count ? block->length : xxemul_arm32_op_offset(&block->op[i]));
    block_done:
        done += i - first;
        i = first = 0u;
        if (done < limit && pc == block_pc && run->view.block_length) goto replay;
    }
stopped:
    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
    done += i - first;
    if (done != 0u) {
        emulator->arm.pc = pc;
        emulator->mode = exit_thumb ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        emulator->arm.pstate = (emulator->arm.pstate & ~XXEMUL_ARM_FLAG_T) | (exit_thumb ? XXEMUL_ARM_FLAG_T : 0u);
    }
    return done;
}
/* A32 has fixed-width instructions and uses the original direct dispatch.
 * Keep the Thumb cache and link bookkeeping out of this hot path. */
static XXEMUL_ARM_NOINLINE uint64_t xxemul_a32_run_blocks(xxemul *emulator, xxemul_arm32_run *run, uint64_t limit)
{
    xxemul_arm_block *const blocks = xxemul_arm_blocks(emulator);
    const uint8_t *code = NULL; /* host address of code_low */
    uint64_t done = 0u, code_low = 1u, code_high = 0u;
    uint64_t *const r = emulator->arm.gpr;
    int next_thumb = 0;
    unsigned i = 0u;
    uint32_t pc;
    xxemul_arm32_comparison cmp = {0};

    if (blocks == NULL || emulator->arm.pc > UINT32_MAX) return 0u;
#if XXEMUL_ENABLE_ELF
    run->linux_memory = NULL;
#endif
    run->read.length = run->write.length = 0u;
    run->read.low = run->write.low = 0u;
    pc = (uint32_t)emulator->arm.pc;
    while (done < limit) {
        const uint32_t block_pc = pc;
        const uint64_t key = (uint64_t)pc + 1u;
        const unsigned slot = xxemul_arm_block_slot(key >> 1u);
        xxemul_arm_block *block = &blocks[slot];
        const uint8_t *start;
        unsigned count;

        if (pc < code_low || pc >= code_high) {
            if ((pc & 3u) != 0u || !xxemul_arm64_code(emulator, &run->view, pc, &code_low, &code_high, &code)) break;
        } else if ((pc & 3u) != 0u) break;

        start = code + (size_t)(pc - code_low);
        if (block->key != key || block->fetch_offset >= code_high - pc || memcmp(block->bytes, start, block->length) != 0) {
            uint64_t end = code_high;
#if XXEMUL_ENABLE_ELF
            if (run->view.linux_process != NULL) end += 3u;
#endif
            xxemul_arm32_build_block(emulator, block, start, pc, end, 0);
            block->key = block->count != 0u ? key : 0u;
        }
        if (block->count == 0u) break;
        run->view.block_start = (uintptr_t)start;
        run->view.block_length = block->length;
    replay:
        count = block->count;
        if (limit - done < count) count = (unsigned)(limit - done);
        for (i = 0u; i < count; ++i) {
            const xxemul_arm_block_op *op = &block->op[i];
            const unsigned d = op->d, n = op->n, m = op->m, aux = op->aux, flags = op->flags;
            const uint32_t imm = (uint32_t)op->immediate;
            uint32_t value, address, base;
            unsigned carry;
            int outcome;
            if (op->condition != 14u &&
                !(cmp.pending ? xxemul_arm32_compare(cmp.left, cmp.right, op->condition) :
                  (unsigned)xxemul_arm64_condition(emulator->arm.pstate, op->condition))) goto next;
            switch (op->kind) {
                case XXEMUL_A32_VECTOR: {
                    const unsigned kind = flags >> 2u & 15u;
                    if (kind == ARM_VEC_FLOAT || kind == ARM_VEC_CONVERT) xxemul_arm32_fp_enter(&emulator->arm, run, 1);
                    arm_vec_execute(vfp_d(emulator, d), vfp_d(emulator, n), vfp_d(emulator, m),
                                    kind, aux, 1u << (flags >> 6u), flags, op->immediate, 0);
                    break;
                }
                case XXEMUL_A32_NEON:
                    xxemul_arm32_fp_enter(&emulator->arm, run, 1);
                    if (!simd_data(emulator, imm)) goto stopped;
                    break;
                case XXEMUL_A32_STRUCTURE:
                    if (!xxemul_arm_structure(emulator, &run->view, op, 0)) goto stopped;
                    goto written;
                case XXEMUL_A32_VFP_S: xxemul_arm32_arithmetic(&emulator->arm, run, op, 4); break;
                case XXEMUL_A32_VFP_D: xxemul_arm32_arithmetic(&emulator->arm, run, op, 8); break;
                case XXEMUL_A32_VFP_COPY: xxemul_arm32_vfp_copy(&emulator->arm, op); break;
                case XXEMUL_A32_VFP:
                    xxemul_arm32_fp_enter(&emulator->arm, run, 0);
                    vfp_execute(emulator, aux, d, n, m, flags);
                    break;
                case XXEMUL_A32_VFP_MEMORY:
                    if (!xxemul_arm32_vfp_memory(emulator, run, op, pc, 0)) goto stopped;
                    goto written;
                case XXEMUL_A32_VFP_READ:
                    xxemul_arm32_set(emulator, d, (uint32_t)xxemul_arm64_load((const uint8_t *)(const void *)&emulator->arm.v + m, 4u));
                    break;
                case XXEMUL_A32_VFP_WRITE:
                    xxemul_arm64_store((uint8_t *)(void *)&emulator->arm.v + m, xxemul_arm32_r(emulator, d), 4u);
                    break;
                case XXEMUL_A32_VMRS:
                    if (d == 15u) {
                        cmp.pending = 0;
                        emulator->arm.pstate = (emulator->arm.pstate & UINT32_C(0x0fffffff)) | (emulator->arm.fpsr & UINT32_C(0xf0000000));
                    } else xxemul_arm32_set(emulator, d, xxemul_arm32_fpscr(&emulator->arm, run));
                    break;
                case XXEMUL_A32_MOVW: r[d] = imm; break;
                case XXEMUL_A32_MOVT: r[d] = (uint32_t)(imm << 16u) | ((uint32_t)r[d] & 0xffffu); break;
                case XXEMUL_A32_UXTB: r[d] = (uint8_t)r[m]; break;
                case XXEMUL_A32_MUL: r[n] = (uint32_t)r[m] * (uint32_t)r[aux]; break;
                case XXEMUL_A32_MLA: r[n] = (uint32_t)r[m] * (uint32_t)r[aux] + (uint32_t)r[d]; break;
                case XXEMUL_A32_EOR_REG: r[d] = (uint32_t)r[n] ^ (uint32_t)r[m]; break;
                case XXEMUL_A32_EOR_LSL: r[d] = (uint32_t)r[n] ^ ((uint32_t)r[m] << imm); break;
                case XXEMUL_A32_EOR_LSR: r[d] = (uint32_t)r[n] ^ ((uint32_t)r[m] >> imm); break;
                case XXEMUL_A32_EOR_ASR: r[d] = (uint32_t)r[n] ^ (uint32_t)xxemul_arm64_extend((uint32_t)r[m] >> imm, 32u - imm); break;
                case XXEMUL_A32_MOVE_REG: xxemul_arm32_slot_set(&emulator->arm, d, xxemul_arm32_slot_get(&emulator->arm, m)); break;
                case XXEMUL_A32_MOVE_IMM: xxemul_arm32_slot_set(&emulator->arm, d, imm); break;
                case XXEMUL_A32_ADD_REG: xxemul_arm32_slot_set(&emulator->arm, d, xxemul_arm32_slot_get(&emulator->arm, n) + xxemul_arm32_slot_get(&emulator->arm, m)); break;
                case XXEMUL_A32_ADD_IMM: xxemul_arm32_slot_set(&emulator->arm, d, xxemul_arm32_slot_get(&emulator->arm, n) + imm); break;
                case XXEMUL_A32_SUB_REG:
                    value = xxemul_arm32_slot_get(&emulator->arm, m);
                    goto subtract;
                case XXEMUL_A32_SUB_IMM:
                    value = imm;
                subtract:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    if (d != XXEMUL_ARM32_PC_SLOT) xxemul_arm32_slot_set(&emulator->arm, d, base - value);
                    if (flags & XXEMUL_A32_FLAGS) {
                        cmp.left = base;
                        cmp.right = value;
                        cmp.pending = 1;
                        if ((flags & XXEMUL_A32_FOLLOW_BRANCH) && i + 1u < count) {
                            ++i;
                            if (xxemul_arm32_compare(base, value, aux)) {
                                if (flags & XXEMUL_A32_FOLLOW_REPLAY) goto restart;
                                run->target = (uint32_t)block->op[i].immediate;
                                goto jump;
                            }
                            pc += 4u;
                        }
                    }
                    break;
                case XXEMUL_A32_ALU_NO_FLAGS:
                    if (flags & XXEMUL_A32_CONSTANT) value = imm;
                    else {
                        carry = 0u;
                        value = xxemul_arm32_operand(emulator, xxemul_arm32_r(emulator, m), flags >> 3u, imm, &carry);
                    }
                    value = xxemul_arm32_alu(emulator, aux, xxemul_arm32_r(emulator, n), value, 0, 0u);
                    xxemul_arm32_set(emulator, d, value);
                    break;
                case XXEMUL_A32_ALU:
                    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
                    carry = xxemul_arm32_carry(emulator);
                    if (flags & XXEMUL_A32_CONSTANT) {
                        value = imm;
                        if (flags & XXEMUL_A32_SET_CARRY) carry = value >> 31u;
                    } else {
                        value = xxemul_arm32_r(emulator, m);
                        if (imm || (flags >> 3u)) value = xxemul_arm32_operand(emulator, value, flags >> 3u, imm, &carry);
                    }
                    value = xxemul_arm32_alu(emulator, aux, xxemul_arm32_r(emulator, n), value, flags & XXEMUL_A32_FLAGS, carry);
                    if (d != 15u) xxemul_arm32_set(emulator, d, value);
                    break;
                case XXEMUL_A32_LOAD_INDEX:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    address = base + (flags ? 0u : imm);
                    if (!xxemul_arm32_load(emulator, run, address, aux, 0, &value)) goto stopped;
                    r[d] = value;
                    xxemul_arm32_slot_set(&emulator->arm, n, base + imm);
                    break;
                case XXEMUL_A32_LOAD_REG:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + ((uint32_t)r[m] << imm);
                    goto load;
                case XXEMUL_A32_LOAD:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                    goto load;
                case XXEMUL_A32_LITERAL:
                    address = imm;
                load:
                    if (!xxemul_arm32_load(emulator, run, address, aux, 0, &value)) goto stopped;
                    r[d] = value;
                    break;
                case XXEMUL_A32_STORE_INDEX:
                    base = xxemul_arm32_slot_get(&emulator->arm, n);
                    address = base + (flags ? 0u : imm);
                    if (!xxemul_arm32_save(emulator, run, address, aux, (uint32_t)r[d])) goto stopped;
                    xxemul_arm32_slot_set(&emulator->arm, n, base + imm);
                    goto written;
                case XXEMUL_A32_STORE_REG:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + ((uint32_t)r[m] << imm);
                    goto store;
                case XXEMUL_A32_STORE:
                    address = xxemul_arm32_slot_get(&emulator->arm, n) + imm;
                store:
                    if (!xxemul_arm32_save(emulator, run, address, aux, (uint32_t)r[d])) goto stopped;
                    goto written;
                case XXEMUL_A32_BRANCH:
                    if (flags & XXEMUL_A32_LINK) r[14] = pc + 4u;
                    if (flags & XXEMUL_A32_REPLAY) goto restart;
                    run->target = imm;
                    goto jump;
                case XXEMUL_A32_EXCHANGE:
                    value = xxemul_arm32_r(emulator, m);
                    if ((value & 3u) == 2u) goto stopped;
                    if (flags & XXEMUL_A32_LINK) r[14] = pc + 4u;
                    run->target = value;
                    goto jump;
                case XXEMUL_A32_MULTIPLE:
                    outcome = xxemul_arm32_small_multiple(emulator, run, op);
                    if (outcome == XXEMUL_ARM32_STOP) goto stopped;
                    if (outcome == XXEMUL_ARM32_JUMP) goto jump;
                    goto written;
                default:
                    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
                    run->pc = pc;
                    outcome = xxemul_arm32_a32(emulator, run, imm);
                    if (outcome == XXEMUL_ARM32_STOP) goto stopped;
                    if (outcome == XXEMUL_ARM32_JUMP) goto jump;
                written:
                    if (!run->view.block_length) { pc += 4u; ++i; goto block_done; }
                    break;
            }
        next:
            pc += 4u;
            continue;
        jump:
            ++i;
            pc = run->target & ~1u;
            if (run->target & 1u) {
                next_thumb = 1;
                goto stopped;
            }
            break;
        restart:
            done += i + 1u;
            pc = block_pc;
            if (done < limit) goto replay;
            i = 0u;
            break;
        }
    block_done:
        done += i;
        i = 0u;
        if (done < limit && pc == block_pc && run->view.block_length) goto replay;
    }
stopped:
    if (cmp.pending) xxemul_arm32_settle(emulator, &cmp);
    done += i;
    if (done != 0u) {
        emulator->arm.pc = pc;
        emulator->mode = next_thumb ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        emulator->arm.pstate = (emulator->arm.pstate & ~XXEMUL_ARM_FLAG_T) | (next_thumb ? XXEMUL_ARM_FLAG_T : 0u);
    }
    return done;
}
static uint64_t xxemul_arm32_run_fast(xxemul *emulator, xxemul_arm32_run *run, uint64_t limit)
{
    uint64_t done = 0u;
    run->fp_mode = 0u;
    while (done < limit) {
        const xxemul_mode mode = emulator->mode;
        if (mode == XXEMUL_MODE_ARM_T32) done += xxemul_thumb_run_blocks(emulator, run, limit - done);
        else done += xxemul_a32_run_blocks(emulator, run, limit - done);
        if (emulator->mode == mode) break;
    }
    if (run->fp_mode) arm_fp_end(&emulator->arm, &run->fp_saved);
    return done;
}
#undef XXEMUL_T32_IN_IT
#undef XXEMUL_ARM32_OLDER_PRIMARY
#undef XXEMUL_ARM32_IF_CONDITION
#undef XXEMUL_ARM32_NZCV
#endif
