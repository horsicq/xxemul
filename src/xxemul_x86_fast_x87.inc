/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * 32-bit flat x87 operands use the same checked memory view as scalar SSE.
 * The stack operations share the step interpreter's numeric and raw state. */

static inline int xxemul_x87_pending_exception(const xxemul *emulator);
static inline uint16_t xxemul_x87_status_word(const xxemul *emulator);
static inline double xxemul_x87_ieee_value(uint64_t bits, uint8_t size);
static inline double xxemul_x87_stack_value(const xxemul *emulator, unsigned index);
static xxemul_status xxemul_x87_push_int(xxemul *emulator, uint64_t int_val, uint8_t size);
static uint64_t xxemul_x87_integer_result(xxemul *emulator, uint8_t size, int truncate_mode);
static uint64_t xxemul_x87_numeric_store_bits(const xxemul *emulator, uint8_t size);
static void xxemul_x87_exchange(xxemul *emulator, unsigned index);
static xxemul_status xxemul_x87_set_compare_flags(xxemul *emulator, cdisasm_x86_name_id name, unsigned index);
static int xxemul_x87_copy_register(xxemul *emulator, cdisasm_x86_name_id name, unsigned index);
static int xxemul_x87_extended_slot(const xxemul *emulator, int writing);
static void xxemul_x87_finish_extended(xxemul *emulator, unsigned physical, int writing);
static int xxemul_x87_ieee_store_bits(const xxemul *emulator, unsigned size, uint64_t *bits, uint16_t *new_status,
                                     xxemul_status *status);
static void xxemul_x87_finish_ieee_store(xxemul *emulator, uint16_t new_status, int pop);
static int xxemul_x87_apply_binary_pop_extended(xxemul *emulator, cdisasm_x86_name_id name, unsigned destination, xxemul_status *status);
static xxemul_status xxemul_x87_binary_numeric(xxemul *emulator, cdisasm_x86_name_id name, unsigned destination, double operand);

static int xxemul_x86_fast_x87_register(const cdisasm_x86_operand *operand)
{
    return operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_ST0 && operand->reg <= CDISASM_X86_REG_ST7;
}

static int xxemul_x86_fast_translate_x87(const xxemul *emulator, const cdisasm_x86_instruction *instruction, xxemul_x86_fast_operation *fast)
{
    const cdisasm_x86_operand *operand = &instruction->opcode[0];
    const unsigned count = instruction->operand_count;
    if (count != 1u && count != 2u) return 0;
    fast->kind = XXEMUL_FAST_X87;
    fast->immediate = instruction->name_id;

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_FNSTSW:
        case CDISASM_X86_NAME_FSTSW:
            if (operand->type != CDISASM_OPERAND_MEMORY && (operand->type != CDISASM_OPERAND_REGISTER || operand->reg != CDISASM_X86_REG_AX)) return 0;
            fast->kind = XXEMUL_FAST_X87_GET_STATUS;
            return count == 1u && operand->size == 2u && xxemul_x86_fast_destination(emulator, operand, fast);
        case CDISASM_X86_NAME_FNSTCW:
        case CDISASM_X86_NAME_FSTCW:
            fast->kind = XXEMUL_FAST_X87_GET_CONTROL;
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && operand->size == 2u && xxemul_x86_fast_destination(emulator, operand, fast);
        case CDISASM_X86_NAME_FLDCW:
            fast->kind = XXEMUL_FAST_X87_SET_CONTROL;
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && operand->size == 2u && xxemul_x86_fast_source(emulator, operand, fast);
        case CDISASM_X86_NAME_FLD:
        case CDISASM_X86_NAME_FST:
        case CDISASM_X86_NAME_FSTP:
            if (count != 1u) return 0;
            if (operand->type == CDISASM_OPERAND_MEMORY) {
                const int load = instruction->name_id == CDISASM_X86_NAME_FLD;
                if (operand->size != 4u && operand->size != 8u &&
                    (operand->size != 10u || instruction->name_id == CDISASM_X86_NAME_FST)) return 0;
                fast->memory = load ? XXEMUL_FAST_MEMORY_SOURCE : XXEMUL_FAST_MEMORY_DESTINATION;
                fast->size = fast->source_size = operand->size;
                return xxemul_x86_fast_memory_operand(emulator, operand, fast);
            }
            goto stack_operand;
        case CDISASM_X86_NAME_FXCH:
            if (count != 1u) return 0;
        stack_operand:
            if (!xxemul_x86_fast_x87_register(operand)) return 0;
            fast->condition = (uint8_t)(operand->reg - CDISASM_X86_REG_ST0);
            return 1;
        case CDISASM_X86_NAME_FCOMI: case CDISASM_X86_NAME_FCOMIP:
        case CDISASM_X86_NAME_FUCOMI: case CDISASM_X86_NAME_FUCOMIP:
            fast->kind = XXEMUL_FAST_X87_FLAGS;
            operand = &instruction->opcode[count - 1u];
            goto stack_operand;
        case CDISASM_X86_NAME_FILD:
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && (operand->size == 2u || operand->size == 4u || operand->size == 8u) &&
                   xxemul_x86_fast_source(emulator, operand, fast);
        case CDISASM_X86_NAME_FIST:
        case CDISASM_X86_NAME_FISTP:
        case CDISASM_X86_NAME_FISTTP:
            return count == 1u && operand->type == CDISASM_OPERAND_MEMORY && (operand->size == 2u || operand->size == 4u || operand->size == 8u) &&
                   xxemul_x86_fast_destination(emulator, operand, fast);
        case CDISASM_X86_NAME_FADD: case CDISASM_X86_NAME_FADDP:
        case CDISASM_X86_NAME_FMUL: case CDISASM_X86_NAME_FMULP:
        case CDISASM_X86_NAME_FSUB: case CDISASM_X86_NAME_FSUBP:
        case CDISASM_X86_NAME_FSUBR: case CDISASM_X86_NAME_FSUBRP:
        case CDISASM_X86_NAME_FDIV: case CDISASM_X86_NAME_FDIVP:
        case CDISASM_X86_NAME_FDIVR: case CDISASM_X86_NAME_FDIVRP:
            if (count == 2u) {
                if (!xxemul_x86_fast_x87_register(operand)) return 0;
                fast->condition = (uint8_t)(operand->reg - CDISASM_X86_REG_ST0);
                ++operand;
            }
            if (operand->type == CDISASM_OPERAND_MEMORY)
                return (operand->size == 4u || operand->size == 8u) && xxemul_x86_fast_source(emulator, operand, fast);
            if (!xxemul_x86_fast_x87_register(operand)) return 0;
            fast->stack_size = (uint8_t)(operand->reg - CDISASM_X86_REG_ST0);
            /* The raw arithmetic path in step requires the explicit pair. */
            fast->address_size = (uint8_t)(count == 2u && fast->stack_size == 0u);
            return 1;
        default: return 0;
    }
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_compare_x87(xxemul *emulator, const xxemul_x86_fast_operation *fast)
{
    /* With all exceptions masked the compare can always replace EFLAGS. */
    if ((emulator->x87_control & 0x003fu) != 0x003fu) return 0;
    return xxemul_x87_set_compare_flags(emulator, (cdisasm_x86_name_id)fast->immediate, fast->condition) == XXEMUL_STATUS_OK;
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_execute_x87(xxemul *emulator, const xxemul_x86_fast_operation *fast, uint8_t *data, uint64_t bits)
{
    const cdisasm_x86_name_id name = (cdisasm_x86_name_id)fast->immediate;
    xxemul_status status;
    if (xxemul_x87_pending_exception(emulator)) return 0;
    if (fast->size == 10u) {
        const int writing = fast->memory == XXEMUL_FAST_MEMORY_DESTINATION;
        const int physical = xxemul_x87_extended_slot(emulator, writing);
        if (physical < 0) return 0;
        if (writing) memcpy(data, emulator->x87_raw[physical], 10u);
        else memcpy(emulator->x87_raw[physical], data, 10u);
        xxemul_x87_finish_extended(emulator, (unsigned)physical, writing);
        return 1;
    }
    switch (name) {
        case CDISASM_X86_NAME_FXCH:
            xxemul_x87_exchange(emulator, fast->condition);
            return 1;
        case CDISASM_X86_NAME_FLD:
        case CDISASM_X86_NAME_FILD: {
            const unsigned slot = (emulator->x87_top + 7u) & 7u;
            if (data == NULL) return xxemul_x87_copy_register(emulator, name, fast->condition);
            if (emulator->x87_depth >= 8u || ((emulator->x87_tags >> (slot * 2u)) & 3u) != 3u) return 0;
            if (xxemul_x87_prepare_numeric(emulator) != XXEMUL_STATUS_OK) return 0;
            if (name == CDISASM_X86_NAME_FLD) (void)xxemul_x87_push(emulator, xxemul_x87_ieee_value(bits, fast->source_size));
            else (void)xxemul_x87_push_int(emulator, bits, fast->source_size);
            break;
        }
        case CDISASM_X86_NAME_FST:
        case CDISASM_X86_NAME_FSTP: {
            uint16_t new_status;
            const int pop = name == CDISASM_X86_NAME_FSTP;
            if (data == NULL) return xxemul_x87_copy_register(emulator, name, fast->condition);
            if (xxemul_x87_ieee_store_bits(emulator, fast->size, &bits, &new_status, &status)) {
                if (status != XXEMUL_STATUS_OK) return 0;
                xxemul_x86_fast_store(data, bits, fast->size);
                xxemul_x87_finish_ieee_store(emulator, new_status, pop);
                return 1;
            }
            if (xxemul_x87_prepare_numeric(emulator) != XXEMUL_STATUS_OK) return 0;
            xxemul_x86_fast_store(data, xxemul_x87_numeric_store_bits(emulator, fast->size), fast->size);
            if (pop) (void)xxemul_x87_pop(emulator);
            break;
        }
        case CDISASM_X86_NAME_FIST:
        case CDISASM_X86_NAME_FISTP:
        case CDISASM_X86_NAME_FISTTP:
            if ((emulator->x87_control & 0x003fu) != 0x003fu) return 0;
            if (xxemul_x87_prepare_numeric(emulator) != XXEMUL_STATUS_OK) return 0;
            if (emulator->x87_depth != 0u) {
                bits = xxemul_x87_integer_result(emulator, fast->size, name == CDISASM_X86_NAME_FISTTP);
                xxemul_x86_fast_store(data, bits, fast->size);
                if (name != CDISASM_X86_NAME_FIST) (void)xxemul_x87_pop(emulator);
            }
            break;
        default: { /* Arithmetic */
            const unsigned destination = fast->condition;
            double operand;
            if ((emulator->x87_control & 0x003fu) != 0x003fu) return 0;
            if (fast->address_size == 1u && (name == CDISASM_X86_NAME_FADDP || name == CDISASM_X86_NAME_FMULP) &&
                xxemul_x87_apply_binary_pop_extended(emulator, name, destination, &status)) return status == XXEMUL_STATUS_OK;
            if (xxemul_x87_prepare_numeric(emulator) != XXEMUL_STATUS_OK) return 0;
            if (destination >= emulator->x87_depth) emulator->x87_depth = (uint8_t)(destination + 1u);
            operand = data == NULL ? xxemul_x87_stack_value(emulator, fast->stack_size) : xxemul_x87_ieee_value(bits, fast->source_size);
            (void)xxemul_x87_binary_numeric(emulator, name, destination, operand);
            break;
        }
    }
    xxemul_x87_commit_numeric(emulator);
    return 1;
}
