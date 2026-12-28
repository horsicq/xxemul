/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Decode x87 operand forms once. The register file belongs to the step
 * interpreter as well, so switching between loops needs no synchronization. */

static xxemul_status xxemul_x87_set_compare_flags(xxemul *emulator, cdisasm_x86_name_id name, unsigned index);
static int xxemul_x87_extended_slot(const xxemul *emulator, int writing);
static void xxemul_x87_finish_extended(xxemul *emulator, unsigned physical, int writing);
static int xxemul_x87_ieee_store_bits(const xxemul *emulator, unsigned size, uint64_t *bits, uint16_t *new_status);
static xxemul_status xxemul_x87_move_register(xxemul *emulator, cdisasm_x86_name_id name, unsigned index);
static void xxemul_x87_finish_ieee_store(xxemul *emulator, uint16_t new_status, int pop);

static int xxemul_x86_fast_translate_x87(const xxemul *emulator, const cdisasm_x86_instruction *instruction, xxemul_x86_fast_operation *fast)
{
    const cdisasm_x86_operand *operand = &instruction->opcode[0];
    const unsigned count = instruction->operand_count;
    const cdisasm_x86_name_id name = instruction->name_id;
    fast->immediate = name;
    fast->stack_size = 0u;

    switch (name) {
        case CDISASM_X86_NAME_FNSTSW: case CDISASM_X86_NAME_FSTSW:
            if (operand->type != CDISASM_OPERAND_MEMORY && (operand->type != CDISASM_OPERAND_REGISTER || operand->reg != CDISASM_X86_REG_AX)) return 0;
            fast->kind = XXEMUL_FAST_X87_GET_STATUS;
            return count == 1u && operand->size == 2u && xxemul_x86_fast_destination(emulator, operand, fast);
        case CDISASM_X86_NAME_FNSTCW: case CDISASM_X86_NAME_FSTCW:
            fast->kind = XXEMUL_FAST_X87_GET_CONTROL;
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && operand->size == 2u && xxemul_x86_fast_destination(emulator, operand, fast);
        case CDISASM_X86_NAME_FLDCW:
            fast->kind = XXEMUL_FAST_X87_SET_CONTROL;
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && operand->size == 2u && xxemul_x86_fast_source(emulator, operand, fast);
        case CDISASM_X86_NAME_FLD: case CDISASM_X86_NAME_FST: case CDISASM_X86_NAME_FSTP:
            if (count != 1u) return 0;
            if (operand->type == CDISASM_OPERAND_MEMORY) {
                const int load = name == CDISASM_X86_NAME_FLD;
                if (operand->size != 4u && operand->size != 8u && (operand->size != 10u || name == CDISASM_X86_NAME_FST)) return 0;
                fast->kind = load ? XXEMUL_FAST_X87_LOAD : XXEMUL_FAST_X87_STORE;
                fast->memory = load ? XXEMUL_FAST_MEMORY_SOURCE : XXEMUL_FAST_MEMORY_DESTINATION;
                fast->size = fast->source_size = operand->size;
                return xxemul_x86_fast_memory_operand(emulator, operand, fast);
            }
            /* Fall through for moves between physical stack slots. */
        case CDISASM_X86_NAME_FXCH: case CDISASM_X86_NAME_FFREE:
            fast->kind = XXEMUL_FAST_X87_MOVE;
            if (count != 1u) return 0;
        stack_operand:
            if (!xxemul_x86_fast_x87_register(operand)) return 0;
            fast->condition = (uint8_t)(operand->reg - CDISASM_X86_REG_ST0);
            return 1;
        case CDISASM_X86_NAME_FLD1: case CDISASM_X86_NAME_FLDZ:
        case CDISASM_X86_NAME_FABS: case CDISASM_X86_NAME_FCHS:
        case CDISASM_X86_NAME_FINCSTP: case CDISASM_X86_NAME_FDECSTP:
        case CDISASM_X86_NAME_FSQRT: case CDISASM_X86_NAME_FRNDINT: case CDISASM_X86_NAME_FSCALE:
        case CDISASM_X86_NAME_FPREM: case CDISASM_X86_NAME_FPREM1: case CDISASM_X86_NAME_FXTRACT:
            fast->kind = XXEMUL_FAST_X87_SIMPLE;
            return count == 0u;
        case CDISASM_X86_NAME_FCOMI: case CDISASM_X86_NAME_FCOMIP:
        case CDISASM_X86_NAME_FUCOMI: case CDISASM_X86_NAME_FUCOMIP:
            if (count == 0u || count > 2u) return 0;
            fast->kind = XXEMUL_FAST_X87_FLAGS;
            operand = &instruction->opcode[count - 1u];
            goto stack_operand;
        case CDISASM_X86_NAME_FILD:
            fast->kind = XXEMUL_FAST_X87_LOAD;
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && (operand->size == 2u || operand->size == 4u || operand->size == 8u) &&
                   xxemul_x86_fast_source(emulator, operand, fast);
        case CDISASM_X86_NAME_FIST: case CDISASM_X86_NAME_FISTP: case CDISASM_X86_NAME_FISTTP:
            fast->kind = XXEMUL_FAST_X87_STORE;
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && (operand->size == 2u || operand->size == 4u || operand->size == 8u) &&
                   xxemul_x86_fast_destination(emulator, operand, fast);
        case CDISASM_X86_NAME_FCOM: case CDISASM_X86_NAME_FCOMP: case CDISASM_X86_NAME_FCOMPP:
        case CDISASM_X86_NAME_FUCOM: case CDISASM_X86_NAME_FUCOMP: case CDISASM_X86_NAME_FUCOMPP:
        case CDISASM_X86_NAME_FICOM: case CDISASM_X86_NAME_FICOMP:
            fast->kind = XXEMUL_FAST_X87_COMPARE;
            fast->destination_shift = (uint8_t)(name == CDISASM_X86_NAME_FCOMPP || name == CDISASM_X86_NAME_FUCOMPP ? 2u :
                                      name == CDISASM_X86_NAME_FCOMP || name == CDISASM_X86_NAME_FUCOMP || name == CDISASM_X86_NAME_FICOMP ? 1u : 0u);
            fast->source_shift = (uint8_t)(name == CDISASM_X86_NAME_FICOM || name == CDISASM_X86_NAME_FICOMP);
            if (count == 0u) {
                fast->stack_size = 1u;
                return !fast->source_shift;
            }
            if (count != 1u) return 0;
            goto binary_source;
        case CDISASM_X86_NAME_FIADD: case CDISASM_X86_NAME_FIMUL:
        case CDISASM_X86_NAME_FISUB: case CDISASM_X86_NAME_FISUBR:
        case CDISASM_X86_NAME_FIDIV: case CDISASM_X86_NAME_FIDIVR:
            fast->source_shift = 1u;
            if (count != 1u || operand->type != CDISASM_OPERAND_MEMORY) return 0;
            goto describe_binary;
        case CDISASM_X86_NAME_FADD: case CDISASM_X86_NAME_FADDP:
        case CDISASM_X86_NAME_FMUL: case CDISASM_X86_NAME_FMULP:
        case CDISASM_X86_NAME_FSUB: case CDISASM_X86_NAME_FSUBP:
        case CDISASM_X86_NAME_FSUBR: case CDISASM_X86_NAME_FSUBRP:
        case CDISASM_X86_NAME_FDIV: case CDISASM_X86_NAME_FDIVP:
        case CDISASM_X86_NAME_FDIVR: case CDISASM_X86_NAME_FDIVRP:
            if (count != 1u && count != 2u) return 0;
            if (count == 2u) {
                if (!xxemul_x86_fast_x87_register(operand)) return 0;
                fast->condition = (uint8_t)(operand->reg - CDISASM_X86_REG_ST0);
                ++operand;
            }
        describe_binary:
            fast->kind = XXEMUL_FAST_X87_BINARY;
            fast->immediate = xxemul_x87_binary_operation(name);
            fast->destination_shift = (uint8_t)xxemul_x87_binary_pops(name);
        binary_source:
            if (operand->type == CDISASM_OPERAND_MEMORY)
                return (fast->source_shift ? operand->size == 2u || operand->size == 4u : operand->size == 4u || operand->size == 8u) &&
                       xxemul_x86_fast_source(emulator, operand, fast);
            if (!xxemul_x86_fast_x87_register(operand)) return 0;
            fast->stack_size = (uint8_t)(operand->reg - CDISASM_X86_REG_ST0);
            return 1;
        default: return 0;
    }
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_compare_x87(xxemul *emulator, const xxemul_x86_fast_operation *fast)
{
    if ((emulator->x87_control & 0x3fu) != 0x3fu) return 0;
    return xxemul_x87_set_compare_flags(emulator, (cdisasm_x86_name_id)fast->immediate, fast->condition) == XXEMUL_STATUS_OK;
}

static inline int xxemul_x86_fast_x87_move(xxemul *emulator, const xxemul_x86_fast_operation *fast)
{
    const unsigned slot = (emulator->x87_top + fast->condition) & 7u;
    const cdisasm_x86_name_id name = (cdisasm_x86_name_id)fast->immediate;
    if ((emulator->x87_control & 0x003fu) != 0x003fu) return 0;
    if (name == CDISASM_X86_NAME_FFREE) {
        xxemul_x87_set_tag(emulator, slot, 3u);
        emulator->x87_status &= 0xfdffu;
        return 1;
    }
    if (name == CDISASM_X86_NAME_FXCH) {
        if (xxemul_x87_tag(emulator, slot) >= 2u || xxemul_x87_tag(emulator, emulator->x87_top) >= 2u) return 0;
        xxemul_x87_exchange(emulator, fast->condition);
        return 1;
    }
    if (xxemul_x87_copy_register(emulator, name, fast->condition)) return 1;
    return xxemul_x87_move_register(emulator, name, fast->condition) == XXEMUL_STATUS_OK;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_x87_store_normal(xxemul *emulator, const xxemul_x86_fast_operation *fast, uint8_t *data)
{
    const cdisasm_x86_name_id name = (cdisasm_x86_name_id)fast->immediate;
    uint64_t bits;
    uint16_t status;
    if (fast->size == 10u) return 0;
    if (name == CDISASM_X86_NAME_FST || name == CDISASM_X86_NAME_FSTP) {
        if (!xxemul_x87_nearest_control(emulator) || !xxemul_x87_store_ieee_normal(emulator, fast->size, &bits, &status)) return 0;
    } else if (!xxemul_x87_integer_store(emulator, fast->size, name == CDISASM_X86_NAME_FISTTP, &bits, &status)) return 0;
    xxemul_x86_fast_store(data, bits, fast->size);
    emulator->x87_status = status;
    if (name != CDISASM_X86_NAME_FST && name != CDISASM_X86_NAME_FIST) xxemul_x87_pop_raw(emulator, 1u);
    return 1;
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_x87_memory(xxemul *emulator, const xxemul_x86_fast_operation *fast,
                                                          uint8_t *data)
{
    const int writing = fast->kind == XXEMUL_FAST_X87_STORE;
    const uint8_t size = writing ? fast->size : fast->source_size;
    const cdisasm_x86_name_id name = (cdisasm_x86_name_id)fast->immediate;
    uint64_t bits;
    uint16_t new_status;
    if ((emulator->x87_control & 0x3fu) != 0x3fu) return 0;
    if (!writing && size != 10u) {
        const uint64_t raw = xxemul_x86_fast_load(data, size);
        unsigned flags = 0u;
        xxemul_x87_finite value = name == CDISASM_X86_NAME_FILD ? xxemul_x87_from_integer(raw, size) : xxemul_x87_unpack_ieee(raw, size, &flags);
        if (xxemul_x87_classify(value) == XXEMUL_X87_SNAN) {
            flags = XXEMUL_X87_IE;
            value.significand |= XXEMUL_X87_QUIET_BIT;
        }
        return xxemul_x87_load_raw(emulator, value, flags) == XXEMUL_STATUS_OK;
    }
    if (size == 10u) {
        const int slot = xxemul_x87_extended_slot(emulator, writing);
        if (slot < 0) return 0;
        if (writing) memcpy(data, emulator->x87_raw[slot], 10u);
        else memcpy(emulator->x87_raw[slot], data, 10u);
        xxemul_x87_finish_extended(emulator, (unsigned)slot, writing);
        return 1;
    }
    if (name == CDISASM_X86_NAME_FST || name == CDISASM_X86_NAME_FSTP) {
        if (!xxemul_x87_ieee_store_bits(emulator, size, &bits, &new_status)) return 0;
    } else if (!xxemul_x87_integer_store(emulator, size, name == CDISASM_X86_NAME_FISTTP, &bits, &new_status) &&
               !xxemul_x87_store_raw_integer(emulator, size, name == CDISASM_X86_NAME_FISTTP, &bits, &new_status)) return 0;
    xxemul_x86_fast_store(data, bits, size);
    xxemul_x87_finish_ieee_store(emulator, new_status, name != CDISASM_X86_NAME_FST && name != CDISASM_X86_NAME_FIST);
    return 1;
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_x87_raw_binary(xxemul *emulator, const xxemul_x86_fast_operation *fast, const uint8_t *data)
{
    const unsigned top = emulator->x87_top;
    unsigned flags = 0u;
    xxemul_x87_finite right;
    xxemul_x87_class kind;
    if ((emulator->x87_control & 0x3fu) != 0x3fu) return 0;
    if (data) {
        const uint64_t raw = xxemul_x86_fast_load(data, fast->source_size);
        right = fast->source_shift ? xxemul_x87_from_integer(raw, fast->source_size) : xxemul_x87_unpack_ieee(raw, fast->source_size, &flags);
        kind = xxemul_x87_classify(right);
    } else {
        const unsigned slot = (top + fast->stack_size) & 7u;
        right = xxemul_x87_get_raw(emulator, slot);
        kind = xxemul_x87_class_at(emulator, slot, right);
    }
    if (fast->kind == XXEMUL_FAST_X87_COMPARE) {
        const int ordered = fast->immediate == CDISASM_X86_NAME_FCOM || fast->immediate == CDISASM_X86_NAME_FCOMP ||
                            fast->immediate == CDISASM_X86_NAME_FCOMPP || fast->source_shift;
        return xxemul_x87_compare_raw(emulator, right, kind, flags, ordered, fast->destination_shift, NULL) == XXEMUL_STATUS_OK;
    }
    return xxemul_x87_binary_raw(emulator, (top + fast->condition) & 7u, right, kind, (unsigned)fast->immediate,
                                 flags, fast->destination_shift) == XXEMUL_STATUS_OK;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_x87_add(xxemul *emulator, unsigned slot, xxemul_x87_finite right,
                                                       unsigned operation, int pop)
{
    xxemul_x87_finite left;
    if (!xxemul_x87_get_finite(emulator, slot, &left)) return 0;
    if (operation == XXEMUL_X87_RSUB) {
        const xxemul_x87_finite swap = left;
        left = right;
        right = swap;
    }
    if (operation != XXEMUL_X87_ADD) right.se ^= 0x8000u;
    const xxemul_x87_wide result = xxemul_x87_calculate(left.significand, (int)(left.se & 0x7fffu), left.se & 0x8000u,
                                                      right.significand, (int)(right.se & 0x7fffu), right.se & 0x8000u,
                                                      XXEMUL_X87_ADD, 0u);
    return xxemul_x87_round_finite(emulator, slot, result.sign, result.exponent, result.high, result.low, pop);
}

/* Commit both instructions by writing their shared stack slot once. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_x87_multiply_push(xxemul *emulator,
                                                                xxemul_x87_finite left, xxemul_x87_finite right)
{
    const unsigned slot = (emulator->x87_top + 7u) & 7u;
    if (xxemul_x87_tag(emulator, slot) != 3u) return 0;
    const xxemul_x87_wide result = xxemul_x87_calculate(left.significand, (int)(left.se & 0x7fffu), left.se & 0x8000u,
                                                      right.significand, (int)(right.se & 0x7fffu), right.se & 0x8000u,
                                                      XXEMUL_X87_MUL, 0u);
    if (!xxemul_x87_round_finite(emulator, slot, result.sign, result.exponent, result.high, result.low, 0)) return 0;
    emulator->x87_top = (uint8_t)slot;
    return 1;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_x87_load_multiply(xxemul *emulator, const uint8_t *load, const uint8_t *factor)
{
    xxemul_x87_finite left, right;
    return xxemul_x87_nearest_control(emulator) &&
           xxemul_x87_from_ieee(xxemul_x86_fast_load(load, 8u), 8u, &left) &&
           xxemul_x87_from_ieee(xxemul_x86_fast_load(factor, 8u), 8u, &right) &&
           xxemul_x86_fast_x87_multiply_push(emulator, left, right);
}

static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_x87_register_multiply(xxemul *emulator, const xxemul_x86_fast_operation *fast)
{
    const unsigned top = emulator->x87_top;
    const unsigned index = fast[1].stack_size;
    xxemul_x87_finite left, right;
    if (!xxemul_x87_nearest_control(emulator) || !xxemul_x87_get_finite(emulator, (top + fast->condition) & 7u, &left)) return 0;
    if (!index) right = left;
    else if (!xxemul_x87_get_finite(emulator, (top + index - 1u) & 7u, &right)) return 0;
    return xxemul_x86_fast_x87_multiply_push(emulator, left, right);
}

static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_x87_binary(xxemul *emulator, const xxemul_x86_fast_operation *fast, const uint8_t *data)
{
    const unsigned top = emulator->x87_top;
    xxemul_x87_finite right;
    if (!xxemul_x87_nearest_control(emulator)) return 0;
    if (data != NULL) {
        const uint64_t bits = xxemul_x86_fast_load(data, fast->source_size);
        if (fast->source_shift) right = xxemul_x87_from_integer(bits, fast->source_size);
        else if (!xxemul_x87_from_ieee(bits, fast->source_size, &right)) return 0;
    } else if (!xxemul_x87_get_finite(emulator, (top + fast->stack_size) & 7u, &right)) return 0;
    if (fast->kind == XXEMUL_FAST_X87_COMPARE) return xxemul_x87_compare_finite(emulator, right, fast->destination_shift);
    if (fast->immediate <= XXEMUL_X87_RSUB)
        return xxemul_x86_fast_x87_add(emulator, (top + fast->condition) & 7u, right, (unsigned)fast->immediate, fast->destination_shift);
    if (fast->immediate == XXEMUL_X87_MUL)
        return xxemul_x87_binary_finite_core(emulator, (top + fast->condition) & 7u, right, XXEMUL_X87_MUL, fast->destination_shift);
    return xxemul_x87_binary_finite(emulator, (top + fast->condition) & 7u, right, (unsigned)fast->immediate, fast->destination_shift);
}
