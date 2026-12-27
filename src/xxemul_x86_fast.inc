/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Fast path for runs of ordinary integer instructions: what the Windows,
 * Linux, FreeBSD and DOS guests share, and the loop of the flat ones (DOS is in
 * xxemul_x86_fast_dos.inc). Included by xxemul_x86.c.
 *
 * It executes only what cannot fault, trap or reach the guest system. In any
 * other case it stops in front of the instruction without having changed
 * anything, and xxemul_step() handles that instruction as always. */

enum {
    XXEMUL_FAST_NONE = 0, /* always left to xxemul_step() */
    XXEMUL_FAST_NOP, XXEMUL_FAST_MOV, XXEMUL_FAST_MOVSX, XXEMUL_FAST_LEA,
    XXEMUL_FAST_ADD, XXEMUL_FAST_ADC, XXEMUL_FAST_SUB, XXEMUL_FAST_SBB, XXEMUL_FAST_CMP,
    XXEMUL_FAST_AND, XXEMUL_FAST_OR, XXEMUL_FAST_XOR, XXEMUL_FAST_TEST,
    XXEMUL_FAST_INC, XXEMUL_FAST_DEC, XXEMUL_FAST_NOT, XXEMUL_FAST_NEG,
    XXEMUL_FAST_SHL, XXEMUL_FAST_SHR, XXEMUL_FAST_SAR,
    XXEMUL_FAST_PUSH, XXEMUL_FAST_POP, XXEMUL_FAST_CALL, XXEMUL_FAST_RET, XXEMUL_FAST_JMP, XXEMUL_FAST_JCC,
    XXEMUL_FAST_IMUL, XXEMUL_FAST_IMUL_IMMEDIATE, XXEMUL_FAST_MUL_WIDE, XXEMUL_FAST_IMUL_WIDE,
    XXEMUL_FAST_SET, XXEMUL_FAST_CMOV, XXEMUL_FAST_ROL, XXEMUL_FAST_ROR, XXEMUL_FAST_XCHG, XXEMUL_FAST_BSWAP, XXEMUL_FAST_CDQ,
    XXEMUL_FAST_CLC, XXEMUL_FAST_STC, XXEMUL_FAST_CMC, XXEMUL_FAST_CLD, XXEMUL_FAST_STD, XXEMUL_FAST_PUSHF, XXEMUL_FAST_LEAVE,
    XXEMUL_FAST_LODS, XXEMUL_FAST_STOS, XXEMUL_FAST_MOVS, XXEMUL_FAST_LOOP, XXEMUL_FAST_JCXZ,
    XXEMUL_FAST_DIV, XXEMUL_FAST_IDIV, XXEMUL_FAST_RCL, XXEMUL_FAST_RCR,
    XXEMUL_FAST_LOAD_SEGMENT, XXEMUL_FAST_POP_SEGMENT, XXEMUL_FAST_LOAD_FAR, /* from here on DOS only */
    XXEMUL_FAST_CALL_FAR, XXEMUL_FAST_JMP_FAR, XXEMUL_FAST_RET_FAR, XXEMUL_FAST_ENTER, XXEMUL_FAST_PUSHA, XXEMUL_FAST_POPA, XXEMUL_FAST_CLI, XXEMUL_FAST_XLAT, XXEMUL_FAST_REP_STOS, XXEMUL_FAST_REP_MOVS,
    XXEMUL_FAST_IN, XXEMUL_FAST_OUT,
    XXEMUL_FAST_BIT_TEST, XXEMUL_FAST_BIT_SET, XXEMUL_FAST_BIT_RESET, XXEMUL_FAST_BIT_COMPLEMENT, /* from here on flat guests only */
    XXEMUL_FAST_BIT_FORWARD, XXEMUL_FAST_BIT_REVERSE, XXEMUL_FAST_TRAILING_ZEROS, XXEMUL_FAST_LEADING_ZEROS, XXEMUL_FAST_ONES,
    XXEMUL_FAST_XMM_LOAD_ALL, XXEMUL_FAST_XMM_STORE_ALL, XXEMUL_FAST_XMM_PACKED, XXEMUL_FAST_XMM_SHIFT, XXEMUL_FAST_XMM_LOAD,
    XXEMUL_FAST_XMM_LOAD_LOW, XXEMUL_FAST_XMM_STORE_LOW, XXEMUL_FAST_XMM_STORE_HIGH, XXEMUL_FAST_XMM_MERGE_LOW, XXEMUL_FAST_XMM_MERGE_HIGH,
    XXEMUL_FAST_XMM_TO_INTEGER, XXEMUL_FAST_XMM_BYTE_SIGNS, XXEMUL_FAST_XMM_SHUFFLE_DWORDS, XXEMUL_FAST_XMM_SHUFFLE_SINGLES, XXEMUL_FAST_XMM_SHUFFLE_DOUBLES,
    XXEMUL_FAST_XMM_BYTES_LEFT, XXEMUL_FAST_XMM_BYTES_RIGHT, XXEMUL_FAST_XMM_SCALAR_SINGLE, XXEMUL_FAST_XMM_SCALAR_DOUBLE, XXEMUL_FAST_XMM_FLAGS_SINGLE,
    XXEMUL_FAST_XMM_FLAGS_DOUBLE, XXEMUL_FAST_XMM_COMPARE_SINGLE, XXEMUL_FAST_XMM_COMPARE_DOUBLE, XXEMUL_FAST_XMM_INTEGER_TO_SINGLE, XXEMUL_FAST_XMM_INTEGER_TO_DOUBLE,
    XXEMUL_FAST_XMM_SINGLE_TO_DOUBLE, XXEMUL_FAST_XMM_DOUBLE_TO_SINGLE, XXEMUL_FAST_XMM_TO_ROUNDED,
    /* Common forms of the above, which only a block holds (xxemul_x86_blocks.inc). */
    XXEMUL_FAST_QUICK_MOVE, XXEMUL_FAST_QUICK_CONSTANT, XXEMUL_FAST_QUICK_LEA,
    XXEMUL_FAST_QUICK_LOAD_1, XXEMUL_FAST_QUICK_LOAD_2, XXEMUL_FAST_QUICK_LOAD_4, XXEMUL_FAST_QUICK_LOAD_8,
    XXEMUL_FAST_QUICK_STORE_1, XXEMUL_FAST_QUICK_STORE_4, XXEMUL_FAST_QUICK_STORE_8,
    XXEMUL_FAST_QUICK_ADD, XXEMUL_FAST_QUICK_ADD_CONSTANT, XXEMUL_FAST_QUICK_SUB, XXEMUL_FAST_QUICK_SUB_CONSTANT,
    XXEMUL_FAST_QUICK_AND, XXEMUL_FAST_QUICK_AND_CONSTANT, XXEMUL_FAST_QUICK_OR, XXEMUL_FAST_QUICK_XOR,
    XXEMUL_FAST_QUICK_CMP, XXEMUL_FAST_QUICK_CMP_CONSTANT, XXEMUL_FAST_QUICK_TEST, XXEMUL_FAST_QUICK_TEST_CONSTANT,
    XXEMUL_FAST_QUICK_CMP_LOAD, XXEMUL_FAST_QUICK_CMP_MEMORY, XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT, XXEMUL_FAST_QUICK_TEST_MEMORY,
    XXEMUL_FAST_QUICK_TEST_MEMORY_CONSTANT, XXEMUL_FAST_QUICK_ADD_LOAD, XXEMUL_FAST_QUICK_SUB_LOAD, XXEMUL_FAST_QUICK_AND_LOAD,
    XXEMUL_FAST_QUICK_OR_LOAD, XXEMUL_FAST_QUICK_XOR_LOAD, XXEMUL_FAST_QUICK_INC, XXEMUL_FAST_QUICK_DEC,
    XXEMUL_FAST_QUICK_MOVSX, XXEMUL_FAST_QUICK_MOVSX_LOAD, XXEMUL_FAST_QUICK_PUSH, XXEMUL_FAST_QUICK_POP,
    XXEMUL_FAST_QUICK_CALL, XXEMUL_FAST_QUICK_RET, XXEMUL_FAST_QUICK_JMP, XXEMUL_FAST_QUICK_JCC
};

#define XXEMUL_FAST_NO_REGISTER 0xffu

#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16
/* Which operand is in memory, or that the source is a segment register (DOS). */
enum { XXEMUL_FAST_MEMORY_NONE = 0, XXEMUL_FAST_MEMORY_SOURCE, XXEMUL_FAST_MEMORY_DESTINATION, XXEMUL_FAST_SEGMENT_SOURCE };

/* A register usable as an operand: a general register whose width is the operand's. */
static int xxemul_x86_fast_register(const cdisasm_x86_operand *operand, uint8_t *index, uint8_t *shift)
{
    xxemul_x86_register_view view;
    if (!xxemul_x86_register_view_get(operand->reg, &view) || view.is_ip || view.is_segment || view.size != operand->size) return 0;
    *index = view.index;
    *shift = view.shift;
    return 1;
}

static int xxemul_x86_fast_memory_operand(const xxemul *emulator, const cdisasm_x86_operand *operand, xxemul_x86_fast_operation *fast)
{
    const uint8_t width = emulator->dos_mode ? fast->address_size : xxemul_x86_mode_size(emulator);
    xxemul_x86_register_view view;

    if (emulator->dos_mode) {
        /* As in xxemul_x86_effective_address(). */
        fast->segment = XXEMUL_X86_DS;
        if (operand->segment_reg >= CDISASM_X86_REG_ES && operand->segment_reg <= CDISASM_X86_REG_GS) fast->segment = (uint8_t)(operand->segment_reg - CDISASM_X86_REG_ES);
        else if (operand->base_reg == CDISASM_X86_REG_BP || operand->base_reg == CDISASM_X86_REG_SP || operand->base_reg == CDISASM_X86_REG_EBP ||
                 operand->base_reg == CDISASM_X86_REG_ESP) fast->segment = XXEMUL_X86_SS;
    } else if (operand->segment_reg == CDISASM_X86_REG_FS || operand->segment_reg == CDISASM_X86_REG_GS) fast->segment = (uint8_t)(operand->segment_reg - CDISASM_X86_REG_ES);
    if ((operand->flags & CDISASM_OPERAND_FLAG_HAS_ADDRESS) != 0u) {
        fast->displacement = operand->address;
        return 1;
    }
    if (operand->base_reg != CDISASM_X86_REG_NONE) {
        if (!xxemul_x86_register_view_get(operand->base_reg, &view) || view.is_ip || view.size != width) return 0;
        fast->base = view.index;
    }
    if (operand->index_reg != CDISASM_X86_REG_NONE) {
        if (!xxemul_x86_register_view_get(operand->index_reg, &view) || view.is_ip || view.size != width) return 0;
        fast->index = view.index;
        fast->scale = operand->scale == 0u ? 1u : operand->scale;
    }
    if ((operand->flags & CDISASM_OPERAND_FLAG_HAS_DISPLACEMENT) != 0u) fast->displacement = operand->imm;
    return 1;
}

static int xxemul_x86_fast_source(const xxemul *emulator, const cdisasm_x86_operand *operand, xxemul_x86_fast_operation *fast)
{
    fast->source_size = operand->size;
    switch (operand->type) {
        case CDISASM_OPERAND_REGISTER:
            if (emulator->dos_mode && operand->size == 2u && operand->reg >= CDISASM_X86_REG_ES && operand->reg <= CDISASM_X86_REG_GS) {
                if (fast->memory != XXEMUL_FAST_MEMORY_NONE) return 0;
                fast->memory = XXEMUL_FAST_SEGMENT_SOURCE;
                fast->source = (uint8_t)(operand->reg - CDISASM_X86_REG_ES);
                return 1;
            }
            return xxemul_x86_fast_register(operand, &fast->source, &fast->source_shift);
        case CDISASM_OPERAND_IMMEDIATE:
            fast->immediate = (operand->flags & (CDISASM_OPERAND_FLAG_PC_RELATIVE | CDISASM_OPERAND_FLAG_SIGNED)) == CDISASM_OPERAND_FLAG_SIGNED
                                  ? xxemul_sign_extend(operand->imm, operand->size) : operand->imm;
            return 1;
        case CDISASM_OPERAND_MEMORY:
            if (fast->memory != XXEMUL_FAST_MEMORY_NONE || (operand->size != 1u && operand->size != 2u && operand->size != 4u && operand->size != 8u)) return 0;
            fast->memory = XXEMUL_FAST_MEMORY_SOURCE;
            return xxemul_x86_fast_memory_operand(emulator, operand, fast);
        default: return 0;
    }
}

static int xxemul_x86_fast_destination(const xxemul *emulator, const cdisasm_x86_operand *operand, xxemul_x86_fast_operation *fast)
{
    fast->size = operand->size;
    if (operand->size != 1u && operand->size != 2u && operand->size != 4u && operand->size != 8u) return 0;
    if (operand->type == CDISASM_OPERAND_REGISTER) return xxemul_x86_fast_register(operand, &fast->destination, &fast->destination_shift);
    if (operand->type != CDISASM_OPERAND_MEMORY) return 0;
    fast->memory = XXEMUL_FAST_MEMORY_DESTINATION;
    return xxemul_x86_fast_memory_operand(emulator, operand, fast);
}

/* Condition code as in the opcode: bit 0 inverts the test. */
static int xxemul_x86_fast_condition_code(cdisasm_x86_name_id name)
{
    switch (name) {
        case CDISASM_X86_NAME_JO:
        case CDISASM_X86_NAME_SETO:
        case CDISASM_X86_NAME_CMOVO: return 0;
        case CDISASM_X86_NAME_JNO:
        case CDISASM_X86_NAME_SETNO:
        case CDISASM_X86_NAME_CMOVNO: return 1;
        case CDISASM_X86_NAME_JB:
        case CDISASM_X86_NAME_SETB:
        case CDISASM_X86_NAME_CMOVB: return 2;
        case CDISASM_X86_NAME_JAE:
        case CDISASM_X86_NAME_SETAE:
        case CDISASM_X86_NAME_CMOVAE: return 3;
        case CDISASM_X86_NAME_JE:
        case CDISASM_X86_NAME_SETE:
        case CDISASM_X86_NAME_CMOVE: return 4;
        case CDISASM_X86_NAME_JNE:
        case CDISASM_X86_NAME_SETNE:
        case CDISASM_X86_NAME_CMOVNE: return 5;
        case CDISASM_X86_NAME_JBE:
        case CDISASM_X86_NAME_SETBE:
        case CDISASM_X86_NAME_CMOVBE: return 6;
        case CDISASM_X86_NAME_JA:
        case CDISASM_X86_NAME_SETA:
        case CDISASM_X86_NAME_CMOVA: return 7;
        case CDISASM_X86_NAME_JS:
        case CDISASM_X86_NAME_SETS:
        case CDISASM_X86_NAME_CMOVS: return 8;
        case CDISASM_X86_NAME_JNS:
        case CDISASM_X86_NAME_SETNS:
        case CDISASM_X86_NAME_CMOVNS: return 9;
        case CDISASM_X86_NAME_JP:
        case CDISASM_X86_NAME_SETP:
        case CDISASM_X86_NAME_CMOVP: return 10;
        case CDISASM_X86_NAME_JNP:
        case CDISASM_X86_NAME_SETNP:
        case CDISASM_X86_NAME_CMOVNP: return 11;
        case CDISASM_X86_NAME_JL:
        case CDISASM_X86_NAME_SETL:
        case CDISASM_X86_NAME_CMOVL: return 12;
        case CDISASM_X86_NAME_JGE:
        case CDISASM_X86_NAME_SETGE:
        case CDISASM_X86_NAME_CMOVGE: return 13;
        case CDISASM_X86_NAME_JLE:
        case CDISASM_X86_NAME_SETLE:
        case CDISASM_X86_NAME_CMOVLE: return 14;
        case CDISASM_X86_NAME_JG:
        case CDISASM_X86_NAME_SETG:
        case CDISASM_X86_NAME_CMOVG: return 15;
        default: return -1;
    }
}

/* Size of a string instruction without prefixes; 0 for the SSE2 MOVSD. */
static uint8_t xxemul_x86_fast_string_size(const cdisasm_x86_instruction *instruction, const xxemul *emulator, int source, int destination)
{
    const cdisasm_x86_operand *memory = &instruction->opcode[destination ? 0 : 1];
    if (instruction->operand_count != 2u || memory->type != CDISASM_OPERAND_MEMORY || (memory->flags & CDISASM_OPERAND_FLAG_IMPLICIT) == 0u) return 0u;
    if (source && !emulator->dos_mode && (instruction->opcode[1].segment_reg == CDISASM_X86_REG_FS || instruction->opcode[1].segment_reg == CDISASM_X86_REG_GS)) return 0u;
    if (memory->size > (emulator->dos_mode ? 4u : xxemul_x86_mode_size(emulator))) return 0u;
    return memory->size == 1u || memory->size == 2u || memory->size == 4u || memory->size == 8u ? memory->size : 0u;
}

static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_fast_load(const uint8_t *data, uint8_t size);
static XXEMUL_ALWAYS_INLINE void xxemul_x86_fast_store(uint8_t *data, uint64_t value, uint8_t size);
#include "xxemul_x86_fast_sse.inc"

/* Translate a decoded instruction, or leave kind at XXEMUL_FAST_NONE. */
static void xxemul_x86_fast_translate(const xxemul *emulator, const cdisasm_x86_instruction *instruction, const uint8_t *code, xxemul_x86_fast_operation *result)
{
    const uint8_t width = xxemul_x86_mode_size(emulator);
    const cdisasm_x86_operand *first = &instruction->opcode[0], *second = &instruction->opcode[1];
    xxemul_x86_fast_operation fast;
    const int dos = emulator->dos_mode && emulator->windows == NULL;
    const uint8_t largest = dos ? 4u : width; /* operand */
    const int resized = (instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) != 0u;
    uint8_t stack = width;
    int kind, code_number, valid = 0, repeated = 0, vector;
    uint32_t accepted = CDISASM_PREFIX_SEGMENT | CDISASM_PREFIX_OPERAND_SIZE;

    memset(result, 0, sizeof(*result));
    if (dos) {
        if (width == 8u) return;
        if (resized) stack = width == 2u ? 4u : 2u;
    } else if ((emulator->windows == NULL && emulator->linux_process == NULL) || emulator->dos_mode || emulator->x86_segmented || (width != 4u && width != 8u)) return;
    if (dos && instruction->name_id != CDISASM_X86_NAME_NONE && (instruction->opcode_flags & (CDISASM_PREFIX_EFFECTIVE_REP | CDISASM_PREFIX_EFFECTIVE_REPNE)) != 0u) {
        switch (instruction->name_id) {
            case CDISASM_X86_NAME_MOVSB: case CDISASM_X86_NAME_MOVSW: case CDISASM_X86_NAME_MOVSD:
            case CDISASM_X86_NAME_STOSB: case CDISASM_X86_NAME_STOSW: case CDISASM_X86_NAME_STOSD: repeated = 1; break;
            default: return;
        }
    }
    vector = !dos && xxemul_x86_fast_uses_xmm(instruction);
    if (dos) accepted |= CDISASM_PREFIX_ADDRESS_SIZE;
    else if (instruction->name_id == CDISASM_X86_NAME_TZCNT || instruction->name_id == CDISASM_X86_NAME_LZCNT || instruction->name_id == CDISASM_X86_NAME_POPCNT)
        accepted |= CDISASM_PREFIX_REP | CDISASM_PREFIX_EFFECTIVE_REP; /* a part of the opcode */
    if (!repeated && !vector && (instruction->opcode_flags & ~(uint32_t)(accepted | CDISASM_PREFIX_REX | CDISASM_PREFIX_REX_W |
                                                         CDISASM_X86_INSTRUCTION_FLAG_READS_STATUS_FLAGS | CDISASM_X86_INSTRUCTION_FLAG_WRITES_STATUS_FLAGS)) != 0u) return;
    /* xxemul_run() offers these to the loop matcher first. */
#if XXEMUL_ENABLE_WINDOWS
    if (emulator->windows != NULL && width == 4u && xxemul_windows_loop_head(code)) return;
#else
    (void)code;
#endif
    memset(&fast, 0, sizeof(fast));
    fast.destination = fast.source = fast.base = fast.index = XXEMUL_FAST_NO_REGISTER;
    fast.length = (uint8_t)instruction->opcode_size;
    fast.stack_size = stack;
    fast.segment = XXEMUL_X86_DS;
    fast.address_size = dos ? (uint8_t)((instruction->opcode_flags & CDISASM_PREFIX_ADDRESS_SIZE) != 0u ? 6u - width : width) : width;

    if (vector) {
        fast.stack_size = 0u;
        if (xxemul_x86_fast_translate_xmm(emulator, instruction, &fast)) *result = fast;
        return;
    }

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_BT: kind = XXEMUL_FAST_BIT_TEST; goto bits;
        case CDISASM_X86_NAME_BTS: kind = XXEMUL_FAST_BIT_SET; goto bits;
        case CDISASM_X86_NAME_BTR: kind = XXEMUL_FAST_BIT_RESET; goto bits;
        case CDISASM_X86_NAME_BTC: kind = XXEMUL_FAST_BIT_COMPLEMENT;
        bits:
            if (dos || instruction->operand_count != 2u || first->size < 2u) return;
            if (first->type == CDISASM_OPERAND_MEMORY) {
                /* A register may select a bit far from the operand. */
                if (second->type != CDISASM_OPERAND_IMMEDIATE) return;
                if (kind == XXEMUL_FAST_BIT_TEST) {
                    fast.size = first->size;
                    valid = xxemul_x86_fast_source(emulator, first, &fast);
                    fast.immediate = second->imm;
                    break;
                }
            }
            goto two;
        case CDISASM_X86_NAME_BSF: kind = XXEMUL_FAST_BIT_FORWARD; goto count;
        case CDISASM_X86_NAME_BSR: kind = XXEMUL_FAST_BIT_REVERSE; goto count;
        case CDISASM_X86_NAME_TZCNT: kind = XXEMUL_FAST_TRAILING_ZEROS; goto count;
        case CDISASM_X86_NAME_LZCNT: kind = XXEMUL_FAST_LEADING_ZEROS; goto count;
        case CDISASM_X86_NAME_POPCNT: kind = XXEMUL_FAST_ONES;
        count:
            if (dos || first->type != CDISASM_OPERAND_REGISTER || first->size < 2u || second->type == CDISASM_OPERAND_IMMEDIATE) return;
            goto two;
        case CDISASM_X86_NAME_MOVNTI:
        case CDISASM_X86_NAME_MOVABS:
            if (dos) return;
            kind = XXEMUL_FAST_MOV;
            goto two;
        case CDISASM_X86_NAME_NOP: kind = XXEMUL_FAST_NOP; valid = 1; break;
        case CDISASM_X86_NAME_MOV:
            kind = XXEMUL_FAST_MOV;
            if (dos && first->type == CDISASM_OPERAND_REGISTER && first->reg >= CDISASM_X86_REG_ES && first->reg <= CDISASM_X86_REG_GS) {
                /* SS holds interrupts off, and CS cannot be loaded. */
                if (first->reg == CDISASM_X86_REG_SS || first->reg == CDISASM_X86_REG_CS || instruction->operand_count != 2u || second->size != 2u ||
                    second->type == CDISASM_OPERAND_IMMEDIATE) return;
                kind = XXEMUL_FAST_LOAD_SEGMENT;
                fast.destination = (uint8_t)(first->reg - CDISASM_X86_REG_ES);
                valid = xxemul_x86_fast_source(emulator, second, &fast) && fast.memory != XXEMUL_FAST_SEGMENT_SOURCE;
                break;
            }
            goto two;
        case CDISASM_X86_NAME_LES:
        case CDISASM_X86_NAME_LDS:
            if (!dos || instruction->operand_count != 2u || first->type != CDISASM_OPERAND_REGISTER || first->size != 2u || second->type != CDISASM_OPERAND_MEMORY ||
                second->size != 4u) return;
            kind = XXEMUL_FAST_LOAD_FAR;
            valid = xxemul_x86_fast_destination(emulator, first, &fast) && xxemul_x86_fast_source(emulator, second, &fast);
            fast.condition = instruction->name_id == CDISASM_X86_NAME_LES ? XXEMUL_X86_ES : XXEMUL_X86_DS;
            break;
        case CDISASM_X86_NAME_ADD: kind = XXEMUL_FAST_ADD; goto two;
        case CDISASM_X86_NAME_ADC: kind = XXEMUL_FAST_ADC; goto two;
        case CDISASM_X86_NAME_SUB: kind = XXEMUL_FAST_SUB; goto two;
        case CDISASM_X86_NAME_SBB: kind = XXEMUL_FAST_SBB; goto two;
        case CDISASM_X86_NAME_CMP: kind = XXEMUL_FAST_CMP; goto two;
        case CDISASM_X86_NAME_AND: kind = XXEMUL_FAST_AND; goto two;
        case CDISASM_X86_NAME_OR: kind = XXEMUL_FAST_OR; goto two;
        case CDISASM_X86_NAME_XOR: kind = XXEMUL_FAST_XOR; goto two;
        case CDISASM_X86_NAME_TEST: kind = XXEMUL_FAST_TEST; goto two;
        two:
            valid = instruction->operand_count == 2u && xxemul_x86_fast_destination(emulator, first, &fast) && xxemul_x86_fast_source(emulator, second, &fast) &&
                    (second->type == CDISASM_OPERAND_IMMEDIATE || second->size == first->size);
            break;
        case CDISASM_X86_NAME_SHL: kind = XXEMUL_FAST_SHL; goto shift;
        case CDISASM_X86_NAME_SHR: kind = XXEMUL_FAST_SHR; goto shift;
        case CDISASM_X86_NAME_SAR: kind = XXEMUL_FAST_SAR;
        shift:
            valid = instruction->operand_count == 2u && xxemul_x86_fast_destination(emulator, first, &fast) && second->type != CDISASM_OPERAND_MEMORY &&
                    xxemul_x86_fast_source(emulator, second, &fast);
            break;
        case CDISASM_X86_NAME_MOVZX: kind = XXEMUL_FAST_MOV; goto extend;
        case CDISASM_X86_NAME_MOVSXD:
        case CDISASM_X86_NAME_MOVSX: kind = XXEMUL_FAST_MOVSX;
        extend:
            valid = instruction->operand_count == 2u && first->type == CDISASM_OPERAND_REGISTER && xxemul_x86_fast_destination(emulator, first, &fast) &&
                    second->type != CDISASM_OPERAND_IMMEDIATE && xxemul_x86_fast_source(emulator, second, &fast);
            break;
        case CDISASM_X86_NAME_LEA:
            kind = XXEMUL_FAST_LEA;
            valid = instruction->operand_count == 2u && first->type == CDISASM_OPERAND_REGISTER && xxemul_x86_fast_destination(emulator, first, &fast) &&
                    second->type == CDISASM_OPERAND_MEMORY && xxemul_x86_fast_memory_operand(emulator, second, &fast);
            break;
        case CDISASM_X86_NAME_INC: kind = XXEMUL_FAST_INC; goto one;
        case CDISASM_X86_NAME_DEC: kind = XXEMUL_FAST_DEC; goto one;
        case CDISASM_X86_NAME_NOT: kind = XXEMUL_FAST_NOT; goto one;
        case CDISASM_X86_NAME_NEG: kind = XXEMUL_FAST_NEG;
        one:
            valid = instruction->operand_count == 1u && xxemul_x86_fast_destination(emulator, first, &fast);
            break;
        case CDISASM_X86_NAME_PUSH:
            kind = XXEMUL_FAST_PUSH;
            valid = instruction->operand_count == 1u && (dos || !resized) && xxemul_x86_fast_source(emulator, first, &fast) &&
                    (first->type == CDISASM_OPERAND_IMMEDIATE || first->size == stack);
            break;
        case CDISASM_X86_NAME_POP:
            kind = XXEMUL_FAST_POP;
            if (dos && instruction->operand_count == 1u && first->type == CDISASM_OPERAND_REGISTER && first->reg >= CDISASM_X86_REG_ES &&
                first->reg <= CDISASM_X86_REG_GS) {
                if (first->reg == CDISASM_X86_REG_SS || first->reg == CDISASM_X86_REG_CS) return;
                kind = XXEMUL_FAST_POP_SEGMENT;
                fast.destination = (uint8_t)(first->reg - CDISASM_X86_REG_ES);
                valid = 1;
                break;
            }
            valid = instruction->operand_count == 1u && (dos || !resized) && first->type == CDISASM_OPERAND_REGISTER &&
                    first->size == stack && xxemul_x86_fast_destination(emulator, first, &fast);
            break;
        case CDISASM_X86_NAME_RET:
            kind = XXEMUL_FAST_RET;
            valid = (instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) == 0u &&
                    (instruction->operand_count == 0u || (instruction->operand_count == 1u && first->type == CDISASM_OPERAND_IMMEDIATE));
            if (valid && instruction->operand_count != 0u) fast.immediate = (uint16_t)first->imm;
            break;
        case CDISASM_X86_NAME_ROL: kind = XXEMUL_FAST_ROL; goto shift;
        case CDISASM_X86_NAME_ROR: kind = XXEMUL_FAST_ROR; goto shift;
        case CDISASM_X86_NAME_RCL: kind = XXEMUL_FAST_RCL; goto shift;
        case CDISASM_X86_NAME_RCR: kind = XXEMUL_FAST_RCR; goto shift;
        case CDISASM_X86_NAME_XCHG:
            kind = XXEMUL_FAST_XCHG;
            /* The order of the operands does not matter: keep memory first. */
            if (second->type == CDISASM_OPERAND_MEMORY) {
                const cdisasm_x86_operand *swapped = first;
                first = second;
                second = swapped;
            }
            if (second->type == CDISASM_OPERAND_REGISTER) goto two;
            break;
        case CDISASM_X86_NAME_IMUL:
            if (instruction->operand_count == 1u) {
                kind = XXEMUL_FAST_IMUL_WIDE;
                goto wide;
            }
            if (first->type != CDISASM_OPERAND_REGISTER || first->size < 2u) return;
            if (instruction->operand_count == 2u) {
                kind = XXEMUL_FAST_IMUL;
                goto two;
            }
            kind = XXEMUL_FAST_IMUL_IMMEDIATE;
            valid = instruction->operand_count == 3u && xxemul_x86_fast_destination(emulator, first, &fast) && second->type != CDISASM_OPERAND_IMMEDIATE &&
                    second->size == first->size && instruction->opcode[2].type == CDISASM_OPERAND_IMMEDIATE &&
                    xxemul_x86_fast_source(emulator, &instruction->opcode[2], &fast) && xxemul_x86_fast_source(emulator, second, &fast);
            break;
        case CDISASM_X86_NAME_DIV:
        case CDISASM_X86_NAME_IDIV:
            if (first->size == 8u) return;
            kind = instruction->name_id == CDISASM_X86_NAME_DIV ? XXEMUL_FAST_DIV : XXEMUL_FAST_IDIV;
            goto wide;
        case CDISASM_X86_NAME_MUL:
            kind = XXEMUL_FAST_MUL_WIDE;
        wide:
            valid = instruction->operand_count == 1u && first->type != CDISASM_OPERAND_IMMEDIATE && xxemul_x86_fast_source(emulator, first, &fast);
            break;
        case CDISASM_X86_NAME_BSWAP:
            kind = XXEMUL_FAST_BSWAP;
            valid = first->type == CDISASM_OPERAND_REGISTER && first->size >= 4u && xxemul_x86_fast_destination(emulator, first, &fast);
            break;
        case CDISASM_X86_NAME_CWDE:
        case CDISASM_X86_NAME_CDQE:
            kind = XXEMUL_FAST_MOVSX;
            fast.destination = fast.source = XXEMUL_X86_RAX;
            fast.size = instruction->name_id == CDISASM_X86_NAME_CWDE ? 4u : 8u;
            fast.source_size = fast.size / 2u;
            valid = fast.size <= largest;
            break;
        case CDISASM_X86_NAME_CBW:
            if (!dos) return;
            kind = XXEMUL_FAST_MOVSX;
            fast.destination = fast.source = XXEMUL_X86_RAX;
            fast.size = 2u;
            fast.source_size = 1u;
            valid = 1;
            break;
        case CDISASM_X86_NAME_CWD:
            if (!dos) return;
            kind = XXEMUL_FAST_CDQ;
            fast.destination = XXEMUL_X86_RDX;
            fast.source = XXEMUL_X86_RAX;
            fast.size = fast.source_size = 2u;
            valid = 1;
            break;
        case CDISASM_X86_NAME_CDQ:
        case CDISASM_X86_NAME_CQO:
            kind = XXEMUL_FAST_CDQ;
            fast.destination = XXEMUL_X86_RDX;
            fast.source = XXEMUL_X86_RAX;
            fast.size = fast.source_size = instruction->name_id == CDISASM_X86_NAME_CDQ ? 4u : 8u;
            valid = fast.size <= largest;
            break;
        case CDISASM_X86_NAME_CLC: kind = XXEMUL_FAST_CLC; valid = 1; break;
        case CDISASM_X86_NAME_STC: kind = XXEMUL_FAST_STC; valid = 1; break;
        case CDISASM_X86_NAME_CMC: kind = XXEMUL_FAST_CMC; valid = 1; break;
        case CDISASM_X86_NAME_CLD: kind = XXEMUL_FAST_CLD; valid = 1; break;
        case CDISASM_X86_NAME_STD: kind = XXEMUL_FAST_STD; valid = 1; break;
        case CDISASM_X86_NAME_PUSHF:
            kind = XXEMUL_FAST_PUSHF;
            fast.stack_size = 2u;
            valid = dos;
            break;
        case CDISASM_X86_NAME_PUSHFD:
            kind = XXEMUL_FAST_PUSHF;
            fast.stack_size = 4u;
            valid = dos || width == 4u;
            break;
        case CDISASM_X86_NAME_PUSHFQ: kind = XXEMUL_FAST_PUSHF; valid = width == 8u; break;
        case CDISASM_X86_NAME_LEAVE: kind = XXEMUL_FAST_LEAVE; valid = (instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) == 0u; break;
        case CDISASM_X86_NAME_LODSB:
        case CDISASM_X86_NAME_LODSW:
        case CDISASM_X86_NAME_LODSD:
        case CDISASM_X86_NAME_LODSQ:
            kind = XXEMUL_FAST_LODS;
            fast.size = xxemul_x86_fast_string_size(instruction, emulator, 1, 0);
            if (dos && second->segment_reg >= CDISASM_X86_REG_ES && second->segment_reg <= CDISASM_X86_REG_GS) fast.segment = (uint8_t)(second->segment_reg - CDISASM_X86_REG_ES);
            valid = fast.size != 0u;
            break;
        case CDISASM_X86_NAME_STOSB:
        case CDISASM_X86_NAME_STOSW:
        case CDISASM_X86_NAME_STOSD:
        case CDISASM_X86_NAME_STOSQ:
            kind = repeated ? XXEMUL_FAST_REP_STOS : XXEMUL_FAST_STOS;
            fast.size = xxemul_x86_fast_string_size(instruction, emulator, 0, 1);
            valid = fast.size != 0u;
            break;
        case CDISASM_X86_NAME_MOVSB:
        case CDISASM_X86_NAME_MOVSW:
        case CDISASM_X86_NAME_MOVSD:
        case CDISASM_X86_NAME_MOVSQ:
            kind = repeated ? XXEMUL_FAST_REP_MOVS : XXEMUL_FAST_MOVS;
            fast.size = xxemul_x86_fast_string_size(instruction, emulator, 1, 1);
            if (dos && second->segment_reg >= CDISASM_X86_REG_ES && second->segment_reg <= CDISASM_X86_REG_GS) fast.segment = (uint8_t)(second->segment_reg - CDISASM_X86_REG_ES);
            valid = fast.size != 0u;
            break;
        case CDISASM_X86_NAME_LOOP: kind = XXEMUL_FAST_LOOP; goto branch;
        case CDISASM_X86_NAME_JECXZ:
            if (!dos && width != 4u) return;
            fast.size = 4u;
            kind = XXEMUL_FAST_JCXZ;
            goto branch;
        case CDISASM_X86_NAME_JCXZ:
            if (!dos) return;
            fast.size = 2u;
            kind = XXEMUL_FAST_JCXZ;
            goto branch;
        case CDISASM_X86_NAME_JRCXZ: kind = XXEMUL_FAST_JCXZ; goto branch;
        case CDISASM_X86_NAME_CALL_FAR:
        case CDISASM_X86_NAME_JMP_FAR:
            if (!dos) return;
            kind = instruction->name_id == CDISASM_X86_NAME_CALL_FAR ? XXEMUL_FAST_CALL_FAR : XXEMUL_FAST_JMP_FAR;
            if (instruction->operand_count == 1u && first->type == CDISASM_OPERAND_MEMORY && first->size == 4u) {
                fast.stack_size = 2u;
                valid = xxemul_x86_fast_source(emulator, first, &fast);
            } else if (instruction->operand_count == 2u && first->type == CDISASM_OPERAND_IMMEDIATE && second->type == CDISASM_OPERAND_IMMEDIATE &&
                       (first->size == 2u || first->size == 4u) && second->size == 2u) {
                fast.stack_size = first->size;
                fast.immediate = (first->imm & xxemul_mask_for_size(first->size)) | ((second->imm & UINT64_C(0xffff)) << (first->size * 8u));
                valid = 1;
            }
            break;
        case CDISASM_X86_NAME_RETF:
            kind = XXEMUL_FAST_RET_FAR;
            valid = dos && (instruction->operand_count == 0u || (instruction->operand_count == 1u && first->type == CDISASM_OPERAND_IMMEDIATE));
            if (valid && instruction->operand_count != 0u) fast.immediate = (uint16_t)first->imm;
            break;
        case CDISASM_X86_NAME_ENTER:
            kind = XXEMUL_FAST_ENTER;
            valid = dos && !resized && instruction->operand_count == 2u && first->type == CDISASM_OPERAND_IMMEDIATE && second->type == CDISASM_OPERAND_IMMEDIATE &&
                    (second->imm & 31u) == 0u;
            if (valid) fast.immediate = (uint16_t)first->imm;
            break;
        case CDISASM_X86_NAME_PUSHA:
        case CDISASM_X86_NAME_PUSHAD:
            kind = XXEMUL_FAST_PUSHA;
            fast.stack_size = instruction->name_id == CDISASM_X86_NAME_PUSHA ? 2u : 4u;
            valid = dos;
            break;
        case CDISASM_X86_NAME_POPA:
        case CDISASM_X86_NAME_POPAD:
            kind = XXEMUL_FAST_POPA;
            fast.stack_size = instruction->name_id == CDISASM_X86_NAME_POPA ? 2u : 4u;
            valid = dos;
            break;
        case CDISASM_X86_NAME_CLI: kind = XXEMUL_FAST_CLI; valid = dos; break;
        case CDISASM_X86_NAME_IN:
        case CDISASM_X86_NAME_OUT: {
            /* The port is what the address comes to. */
            const cdisasm_x86_operand *port = instruction->name_id == CDISASM_X86_NAME_IN ? second : first;
            kind = instruction->name_id == CDISASM_X86_NAME_IN ? XXEMUL_FAST_IN : XXEMUL_FAST_OUT;
            if (!dos || instruction->operand_count != 2u) return;
            fast.address_size = 2u;
            fast.size = (kind == XXEMUL_FAST_IN ? first : second)->size;
            if (port->type == CDISASM_OPERAND_IMMEDIATE) fast.displacement = (uint8_t)port->imm;
            else if (port->type == CDISASM_OPERAND_REGISTER && port->reg == CDISASM_X86_REG_DX) fast.base = XXEMUL_X86_RDX;
            else return;
            if (kind == XXEMUL_FAST_IN) {
                fast.destination = XXEMUL_X86_RAX;
                fast.destination_shift = 0u;
            }
            valid = 1;
            break;
        }
        case CDISASM_X86_NAME_XLATB:
            kind = XXEMUL_FAST_XLAT;
            valid = dos && (instruction->opcode_flags & CDISASM_PREFIX_SEGMENT) == 0u;
            break;
        case CDISASM_X86_NAME_CALL: kind = XXEMUL_FAST_CALL; goto branch;
        case CDISASM_X86_NAME_JMP: kind = XXEMUL_FAST_JMP; goto branch;
        default:
            code_number = xxemul_x86_fast_condition_code(instruction->name_id);
            if (code_number < 0) return;
            fast.condition = (uint8_t)code_number;
            if (instruction->operand_count == 2u) {
                kind = XXEMUL_FAST_CMOV;
                if (first->type != CDISASM_OPERAND_REGISTER || first->size < 2u) return;
                goto two;
            }
            if (instruction->operand_count == 1u && (first->type == CDISASM_OPERAND_REGISTER || first->type == CDISASM_OPERAND_MEMORY)) {
                kind = XXEMUL_FAST_SET;
                valid = first->size == 1u && xxemul_x86_fast_destination(emulator, first, &fast);
                break;
            }
            kind = XXEMUL_FAST_JCC;
        branch:
            if ((instruction->opcode_flags & CDISASM_PREFIX_OPERAND_SIZE) != 0u) return;
            if (instruction->operand_count == 0u) {
                fast.immediate = instruction->branch_target;
                valid = 1;
            } else {
                valid = instruction->operand_count == 1u && xxemul_x86_fast_source(emulator, first, &fast) &&
                        (first->type == CDISASM_OPERAND_IMMEDIATE || ((kind == XXEMUL_FAST_CALL || kind == XXEMUL_FAST_JMP) && first->size == width));
            }
            break;
    }
    if (!valid) return;
    fast.kind = (uint8_t)kind;
    *result = fast;
}

static inline int xxemul_x86_fast_condition(uint64_t flags, uint8_t code);

#include "xxemul_x86_blocks.inc"

#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF
/* Memory of a flat guest during one run. */
typedef struct xxemul_x86_flat_view {
#if XXEMUL_ENABLE_WINDOWS
    xxemul_windows_fast_view windows;
#endif
#if XXEMUL_ENABLE_ELF
    xxemul_linux_process *linux_process;
    xxemul_linux_fast_memory *memory; /* kept by the process until its mappings change */
#endif
} xxemul_x86_flat_view;

#if XXEMUL_ENABLE_ELF
static const xxemul_linux_fast_mapping *xxemul_x86_fast_linux_range(xxemul_x86_flat_view *view, uint64_t address)
{
    xxemul_linux_fast_memory *memory = view->memory;
    xxemul_linux_fast_mapping *range;
    unsigned i;

    for (i = 0u; i < XXEMUL_LINUX_FAST_MAPPINGS; ++i)
        if (address >= memory->mapping[i].low && address < memory->mapping[i].high) return &memory->mapping[i];
    range = &memory->mapping[memory->next++ % XXEMUL_LINUX_FAST_MAPPINGS];
    if (xxemul_linux_fast_range(view->linux_process, address, &range->low, &range->high, &range->data, &range->writable)) return range;
    range->low = range->high = 0u;
    return NULL;
}

/* What the page table below does not answer. */
static uint8_t *xxemul_x86_fast_linux_lookup(xxemul_x86_flat_view *view, uint64_t address, uint8_t size, int writing)
{
    const xxemul_linux_fast_mapping *range = xxemul_x86_fast_linux_range(view, address);
    const uint64_t page = address & ~UINT64_C(4095);

    if (range == NULL || size > range->high - address || (writing && !range->writable)) return NULL;
    if (page >= range->low && range->high - page >= 4096u) {
        xxemul_linux_fast_page *entry = &view->memory->page[(page >> 12u) % XXEMUL_LINUX_FAST_PAGES];
        entry->tag = page;
        entry->data = range->data + (size_t)(page - range->low);
        entry->writable = range->writable;
    }
    return range->data + (size_t)(address - range->low);
}

static XXEMUL_ALWAYS_INLINE uint8_t *xxemul_x86_fast_linux_data(xxemul_x86_flat_view *view, uint64_t address, uint8_t size, int writing)
{
    const xxemul_linux_fast_page *entry = &view->memory->page[(address >> 12u) % XXEMUL_LINUX_FAST_PAGES];
    const unsigned offset = (unsigned)address & 4095u;

    if (entry->tag == address - offset && offset + size <= 4096u && (!writing || entry->writable)) return entry->data + offset;
    return xxemul_x86_fast_linux_lookup(view, address, size, writing);
}
#endif

/* Host address of guest data inside one ordinary page, or NULL. */
static XXEMUL_ALWAYS_INLINE uint8_t *xxemul_x86_fast_data(const xxemul *emulator, xxemul_x86_flat_view *view, uint64_t address, uint8_t size, uint32_t allowed)
{
#if XXEMUL_ENABLE_ELF
    if (view->linux_process != NULL) return xxemul_x86_fast_linux_data(view, address, size, allowed == 0x44u);
#endif
#if XXEMUL_ENABLE_WINDOWS
    {
        const uint64_t offset = address - emulator->region_address;
        const xxemul_windows_page *page;
        uint32_t protect;

        if (offset >= view->windows.span || (offset & 4095u) + size > 4096u) return NULL;
        page = &view->windows.pages[offset >> 12u];
        protect = page->protect & 0x1ffu; /* bit 8 is PAGE_GUARD */
        if (page->state != 0x1000u || !(protect & allowed) || (protect & (protect - 1u))) return NULL;
        if (address - (XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS - 15u) < (uint64_t)XXEMUL_WINDOWS_KUSER_SHARED_SIZE + 15u) return NULL;
        return emulator->region_data + (size_t)offset;
    }
#else
    (void)emulator;
    return NULL;
#endif
}
#endif

static inline uint64_t xxemul_x86_fast_load(const uint8_t *data, uint8_t size)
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
    for (uint8_t i = 0u; i < size; ++i) value |= (uint64_t)data[i] << (i * 8u);
    return value;
#endif
}

static inline void xxemul_x86_fast_store(uint8_t *data, uint64_t value, uint8_t size)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    xxemul_copy_small(data, &value, size);
#else
    for (uint8_t i = 0u; i < size; ++i) data[i] = (uint8_t)(value >> (i * 8u));
#endif
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_fast_set_register(uint64_t *reg, uint64_t value, uint8_t size, uint8_t shift, uint64_t address_mask)
{
    const uint64_t mask = xxemul_mask_for_size(size);
    if (size == 8u || size == 4u) *reg = value & mask; /* 32-bit results are zero-extended */
    else *reg = ((*reg & ~(mask << shift)) | ((value & mask) << shift)) & address_mask;
}

static inline int xxemul_x86_fast_condition(uint64_t flags, uint8_t code)
{
    const unsigned cf = (flags & XXEMUL_X86_FLAG_CF) != 0u, zf = (flags & XXEMUL_X86_FLAG_ZF) != 0u;
    const unsigned less = ((flags & XXEMUL_X86_FLAG_SF) != 0u) != ((flags & XXEMUL_X86_FLAG_OF) != 0u);
    unsigned result;
    switch (code >> 1u) {
        case 0u: result = (flags & XXEMUL_X86_FLAG_OF) != 0u; break;
        case 1u: result = cf; break;
        case 2u: result = zf; break;
        case 3u: result = cf | zf; break;
        case 4u: result = (flags & XXEMUL_X86_FLAG_SF) != 0u; break;
        case 5u: result = (flags & XXEMUL_X86_FLAG_PF) != 0u; break;
        case 6u: result = less; break;
        default: result = less | zf; break;
    }
    return (int)(result ^ (code & 1u));
}

/* The low part of a signed product; overflow is set if it does not fit. */
static uint64_t xxemul_x86_fast_signed_product(uint64_t left, uint64_t right, uint8_t size, int *overflow)
{
    if (size < 8u) {
        const int64_t product = (int64_t)xxemul_sign_extend(left, size) * (int64_t)xxemul_sign_extend(right, size);
        const int64_t limit = INT64_C(1) << (size * 8u - 1u);
        *overflow = product < -limit || product >= limit;
        return (uint64_t)product & xxemul_mask_for_size(size);
    } else {
        const int left_negative = (left >> 63u) != 0u, right_negative = (right >> 63u) != 0u;
        const uint64_t left_magnitude = left_negative ? UINT64_C(0) - left : left, right_magnitude = right_negative ? UINT64_C(0) - right : right;
        const uint64_t limit = left_negative != right_negative ? UINT64_C(0x8000000000000000) : UINT64_C(0x7fffffffffffffff);
        *overflow = left_magnitude != 0u && right_magnitude > limit / left_magnitude;
        return left * right;
    }
}

/* MUL and one-operand IMUL: the double-width product goes to AX or DX:AX. */
static void xxemul_x86_fast_wide_product(xxemul *emulator, uint64_t right, uint8_t size, int is_signed, uint64_t address_mask)
{
    const uint64_t mask = xxemul_mask_for_size(size), left = emulator->x86.gpr[XXEMUL_X86_RAX] & mask;
    uint64_t low, high;
    int overflow;

    if (size == 8u) {
        xxemul_x86_multiply_u64(left, right, &low, &high);
        if (is_signed && (left >> 63u) != 0u) high -= right;
        if (is_signed && (right >> 63u) != 0u) high -= left;
        overflow = high != (is_signed && (low >> 63u) != 0u ? UINT64_MAX : UINT64_C(0));
    } else {
        const uint64_t product = is_signed ? xxemul_sign_extend(left, size) * xxemul_sign_extend(right, size) : left * right;
        low = product & mask;
        high = (product >> (size * 8u)) & mask;
        overflow = high != (is_signed && (low >> (size * 8u - 1u)) != 0u ? mask : UINT64_C(0));
    }
    if (size == 1u) {
        xxemul_x86_fast_set_register(&emulator->x86.gpr[XXEMUL_X86_RAX], low | (high << 8u), 2u, 0u, address_mask);
    } else {
        xxemul_x86_fast_set_register(&emulator->x86.gpr[XXEMUL_X86_RAX], low, size, 0u, address_mask);
        xxemul_x86_fast_set_register(&emulator->x86.gpr[XXEMUL_X86_RDX], high, size, 0u, address_mask);
    }
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF)) | (overflow ? XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF : 0u);
}

#if XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF
/* Shrink [low, high) around ip so that no armed execution breakpoint
 * (DR0..DR3) lies in it; 0 if ip is one. xxemul_step() raises them; like
 * there, data breakpoints are ignored. */
static int xxemul_x86_fast_avoid_breakpoints(const xxemul *emulator, uint64_t ip, uint64_t address_mask, uint64_t *low, uint64_t *high)
{
    const uint64_t control = emulator->x86_debug[5];
    unsigned i;

    for (i = 0u; i < 4u; ++i) {
        const uint64_t address = emulator->x86_debug[i] & address_mask;
        if (((control >> (i * 2u)) & 3u) == 0u || ((control >> (16u + i * 4u)) & 0xfu) != 0u) continue;
        if (address == ip) return 0;
        if (address > ip && address < *high) *high = address;
        if (address < ip && address >= *low) *low = address + 1u;
    }
    return 1;
}

#define XXEMUL_X86_FAST_STATUS (XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_ZF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_OF)

/* Of a value that is not 0. */
static inline unsigned xxemul_x86_fast_lowest_bit(uint64_t value)
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
    unsigned long index;
    (void)_BitScanForward64(&index, value);
    return (unsigned)index;
#elif defined(__GNUC__)
    return (unsigned)__builtin_ctzll(value);
#else
    unsigned index = 0u;
    while ((value >> index & 1u) == 0u) ++index;
    return index;
#endif
}

static inline unsigned xxemul_x86_fast_highest_bit(uint64_t value)
{
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
    unsigned long index;
    (void)_BitScanReverse64(&index, value);
    return (unsigned)index;
#elif defined(__GNUC__)
    return 63u - (unsigned)__builtin_clzll(value);
#else
    unsigned index = 63u;
    while ((value >> index & 1u) == 0u) --index;
    return index;
#endif
}

/* As xxemul_x86_flat_segment_address(); LEA does not use segments. */
static uint64_t xxemul_x86_fast_segment_address(const xxemul *emulator, const xxemul_x86_fast_operation *fast, uint64_t address)
{
    uint64_t base = 0u;
    if (fast->memory == XXEMUL_FAST_MEMORY_NONE) return address;
    (void)xxemul_x86_get_segment_base(emulator, fast->segment, &base);
    address += base;
    if (emulator->linux_process != NULL && emulator->mode != XXEMUL_MODE_X86_64) address = (uint32_t)address;
    return address;
}

uint64_t xxemul_x86_run_fast(xxemul *emulator, uint64_t limit)
{
    xxemul_x86_flat_view view;
    const uint8_t *code = NULL; /* host address of guest address 0 in the current range of code */
    uint64_t *const gpr = emulator->x86.gpr;
    const uint8_t width = xxemul_x86_mode_size(emulator);
    const uint64_t address_mask = xxemul_mask_for_size(width);
    uint64_t ip = emulator->x86.ip, done = 0u, code_low = 1u, code_high = 0u;
    xxemul_x86_block *const blocks = xxemul_x86_blocks(emulator);
    xxemul_x86_pending_flags pending;

    pending.kind = XXEMUL_PENDING_NONE;
    if (emulator->x86_decode_cache == NULL || emulator->halted || emulator->memory_hook != NULL || emulator->step_trace >= 0 || emulator->dos_mode ||
        emulator->x86_segmented || emulator->win16 != NULL || emulator->os2 != NULL ||
        (emulator->x86.flags & UINT64_C(0x10100)) != 0u || (width != 4u && width != 8u)) return 0u;
#if XXEMUL_ENABLE_ELF
    view.linux_process = NULL;
    if (emulator->linux_process != NULL) {
        /* The system only acts on system calls, which end a run. */
        if (emulator->windows != NULL || !xxemul_elf_primary_quiet(emulator)) return 0u;
        view.linux_process = emulator->linux_process;
        view.memory = xxemul_linux_fast_memory_get(emulator->linux_process);
        if (view.memory == NULL) return 0u;
    } else if (emulator->elf_primary != NULL) return 0u;
    else
#endif
    {
#if XXEMUL_ENABLE_WINDOWS
        if (!xxemul_windows_fast_begin(emulator->windows, &view.windows)) return 0u;
        if (limit > view.windows.budget) limit = view.windows.budget;
#else
        return 0u;
#endif
    }

    while (done < limit) {
        xxemul_x86_block *const block = &blocks[xxemul_x86_block_slot(ip)];
        const xxemul_x86_fast_operation *fast, *last;
        const uint8_t *here;
        uint64_t next;

        if (ip < code_low || ip >= code_high) {
#if XXEMUL_ENABLE_ELF
            if (view.linux_process != NULL) {
                const xxemul_linux_fast_mapping *range = xxemul_x86_fast_linux_range(&view, ip);
                if (range == NULL || range->high - range->low < 15u) break;
                code_low = range->low;
                code_high = range->high - 14u; /* a whole fetch fits */
                if (ip >= code_high) break;
                code = range->data - (size_t)range->low;
            } else
#endif
            {
#if XXEMUL_ENABLE_WINDOWS
                if (!xxemul_windows_fast_code(emulator->windows, ip, &code_low, &code_high)) break;
                code = emulator->region_data - (size_t)emulator->region_address;
#endif
            }
            if ((emulator->x86_debug[5] & 0xffu) != 0u && !xxemul_x86_fast_avoid_breakpoints(emulator, ip, address_mask, &code_low, &code_high)) break;
        }
        here = code + (size_t)ip;
        if ((block->ip != ip || block->mode != emulator->mode || !block->complete || block->length > code_high - ip || !xxemul_x86_same_block(block, here)) &&
            !xxemul_x86_build_block(emulator, block, ip, ip, here, code_high)) break;
        last = block->operation + (block->count < limit - done ? block->count : (size_t)(limit - done));
        /* Only the last instruction of a block may go elsewhere. */
        next = (ip + block->length) & address_mask;
        for (fast = block->operation; fast != last; ++fast) {
            const uint8_t size = fast->size;
            uint64_t left = 0u, right, result, address = 0u;
            uint8_t *data = NULL;

            switch (fast->kind) {
#include "xxemul_x86_quick.inc"
                default: break;
            }
            if (fast->base != XXEMUL_FAST_NO_REGISTER) address = gpr[fast->base] & address_mask;
            if (fast->index != XXEMUL_FAST_NO_REGISTER) address += (gpr[fast->index] & address_mask) * fast->scale;
            address = (address + fast->displacement) & address_mask;
            if (fast->segment != XXEMUL_X86_DS) address = xxemul_x86_fast_segment_address(emulator, fast, address);

            right = fast->immediate;
            if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
                data = xxemul_x86_fast_data(emulator, &view, address, fast->source_size, 0x66u);
                if (data == NULL) goto stopped;
                right = xxemul_x86_fast_load(data, fast->source_size);
            } else if (fast->source != XXEMUL_FAST_NO_REGISTER) {
                right = (gpr[fast->source] >> fast->source_shift) & xxemul_mask_for_size(fast->source_size);
            }
            if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
                /* CMP and TEST only read. */
                data = xxemul_x86_fast_data(emulator, &view, address, size, fast->kind == XXEMUL_FAST_CMP || fast->kind == XXEMUL_FAST_TEST ? 0x66u : 0x44u);
                if (data == NULL) goto stopped;
                if (xxemul_x86_block_holds(block, here, data)) last = fast + 1; /* what follows may be new code */
                left = xxemul_x86_fast_load(data, size);
            } else if (fast->destination != XXEMUL_FAST_NO_REGISTER) {
                left = (gpr[fast->destination] >> fast->destination_shift) & xxemul_mask_for_size(size);
            }

            switch (fast->kind) {
#define XXEMUL_FAST_ADD_FLAGS(left, right, result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size)
#define XXEMUL_FAST_SUB_FLAGS(left, right, result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size)
#define XXEMUL_FAST_LOGIC_FLAGS(result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size)
#define XXEMUL_FAST_FLAGS_NOW() xxemul_x86_settle_flags(emulator, &pending)
#define XXEMUL_FAST_CONDITION(code) xxemul_x86_pending_condition(emulator, &pending, code)
#include "xxemul_x86_fast_alu.inc"
                case XXEMUL_FAST_LODS:
                case XXEMUL_FAST_STOS:
                case XXEMUL_FAST_MOVS: {
                    const uint64_t advance = (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u ? UINT64_C(0) - size : (uint64_t)size;
                    uint8_t *target = NULL;
                    result = gpr[XXEMUL_X86_RAX];
                    if (fast->kind != XXEMUL_FAST_STOS) {
                        data = xxemul_x86_fast_data(emulator, &view, gpr[XXEMUL_X86_RSI] & address_mask, size, 0x66u);
                        if (data == NULL) goto stopped;
                    }
                    if (fast->kind != XXEMUL_FAST_LODS) {
                        target = xxemul_x86_fast_data(emulator, &view, gpr[XXEMUL_X86_RDI] & address_mask, size, 0x44u);
                        if (target == NULL) goto stopped;
                        if (xxemul_x86_block_holds(block, here, target)) last = fast + 1; /* what follows may be new code */
                    }
                    if (data != NULL) {
                        result = xxemul_x86_fast_load(data, size);
                        gpr[XXEMUL_X86_RSI] = (gpr[XXEMUL_X86_RSI] + advance) & address_mask;
                    }
                    if (target != NULL) {
                        xxemul_x86_fast_store(target, result, size);
                        gpr[XXEMUL_X86_RDI] = (gpr[XXEMUL_X86_RDI] + advance) & address_mask;
                    } else {
                        xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], result, size, 0u, address_mask);
                    }
                    goto finished;
                }
                case XXEMUL_FAST_LEAVE:
                    address = gpr[XXEMUL_X86_RBP] & address_mask;
                    data = xxemul_x86_fast_data(emulator, &view, address, width, 0x66u);
                    if (data == NULL) goto stopped;
                    gpr[XXEMUL_X86_RBP] = xxemul_x86_fast_load(data, width);
                    gpr[XXEMUL_X86_RSP] = (address + width) & address_mask;
                    goto finished;
                case XXEMUL_FAST_LOOP:
                    gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] - 1u) & address_mask;
                    if (gpr[XXEMUL_X86_RCX] != 0u) next = right & address_mask;
                    goto finished;
                case XXEMUL_FAST_JCXZ:
                    if ((gpr[XXEMUL_X86_RCX] & address_mask) == 0u) next = right & address_mask;
                    goto finished;
                case XXEMUL_FAST_CALL:
                case XXEMUL_FAST_PUSHF:
                case XXEMUL_FAST_PUSH:
                    address = (gpr[XXEMUL_X86_RSP] - width) & address_mask;
                    data = xxemul_x86_fast_data(emulator, &view, address, width, 0x44u);
                    if (data == NULL) goto stopped;
                    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1; /* what follows may be new code */
                    if (fast->kind == XXEMUL_FAST_PUSHF) XXEMUL_FAST_FLAGS_NOW();
                    xxemul_x86_fast_store(data, fast->kind == XXEMUL_FAST_CALL ? next : fast->kind == XXEMUL_FAST_PUSHF ? emulator->x86.flags : right, width);
                    gpr[XXEMUL_X86_RSP] = address;
                    if (fast->kind == XXEMUL_FAST_CALL) next = right & address_mask;
                    goto finished;
                case XXEMUL_FAST_POP:
                case XXEMUL_FAST_RET:
                    address = gpr[XXEMUL_X86_RSP] & address_mask;
                    data = xxemul_x86_fast_data(emulator, &view, address, width, 0x66u);
                    if (data == NULL) goto stopped;
                    result = xxemul_x86_fast_load(data, width);
                    gpr[XXEMUL_X86_RSP] = (address + width + (fast->kind == XXEMUL_FAST_RET ? right : 0u)) & address_mask;
                    if (fast->kind == XXEMUL_FAST_POP) gpr[fast->destination] = result;
                    else next = result;
                    goto finished;
                case XXEMUL_FAST_JMP: next = right & address_mask; goto finished;
                case XXEMUL_FAST_JCC:
                    if (XXEMUL_FAST_CONDITION(fast->condition)) next = right & address_mask;
                    goto finished;
                case XXEMUL_FAST_BIT_TEST:
                case XXEMUL_FAST_BIT_SET:
                case XXEMUL_FAST_BIT_RESET:
                case XXEMUL_FAST_BIT_COMPLEMENT: {
                    const uint64_t bit = UINT64_C(1) << ((fast->memory == XXEMUL_FAST_MEMORY_SOURCE ? fast->immediate : right) & (size * 8u - 1u));
                    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) left = right;
                    XXEMUL_FAST_FLAGS_NOW();
                    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | ((left & bit) != 0u ? XXEMUL_X86_FLAG_CF : 0u);
                    if (fast->kind == XXEMUL_FAST_BIT_TEST) goto finished;
                    result = fast->kind == XXEMUL_FAST_BIT_SET ? left | bit : fast->kind == XXEMUL_FAST_BIT_RESET ? left & ~bit : left ^ bit;
                    break;
                }
                case XXEMUL_FAST_BIT_FORWARD:
                case XXEMUL_FAST_BIT_REVERSE:
                    XXEMUL_FAST_FLAGS_NOW();
                    if (right == 0u) {
                        emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
                        goto finished;
                    }
                    emulator->x86.flags &= ~XXEMUL_X86_FLAG_ZF;
                    result = fast->kind == XXEMUL_FAST_BIT_FORWARD ? xxemul_x86_fast_lowest_bit(right) : xxemul_x86_fast_highest_bit(right);
                    break;
                case XXEMUL_FAST_TRAILING_ZEROS:
                case XXEMUL_FAST_LEADING_ZEROS:
                    pending.kind = XXEMUL_PENDING_NONE; /* all status flags are replaced */
                    result = right == 0u ? size * 8u : fast->kind == XXEMUL_FAST_TRAILING_ZEROS ? xxemul_x86_fast_lowest_bit(right) : size * 8u - 1u - xxemul_x86_fast_highest_bit(right);
                    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FAST_STATUS) | (right == 0u ? XXEMUL_X86_FLAG_CF : 0u) | (result == 0u ? XXEMUL_X86_FLAG_ZF : 0u);
                    break;
                case XXEMUL_FAST_ONES:
                    pending.kind = XXEMUL_PENDING_NONE;
                    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FAST_STATUS) | (right == 0u ? XXEMUL_X86_FLAG_ZF : 0u);
                    right -= right >> 1u & UINT64_C(0x5555555555555555);
                    right = (right & UINT64_C(0x3333333333333333)) + (right >> 2u & UINT64_C(0x3333333333333333));
                    result = ((right + (right >> 4u)) & UINT64_C(0x0f0f0f0f0f0f0f0f)) * UINT64_C(0x0101010101010101) >> 56u;
                    break;
                default:
                    if (fast->kind < XXEMUL_FAST_XMM_LOAD_ALL) goto stopped;
                    if (fast->kind == XXEMUL_FAST_XMM_FLAGS_SINGLE || fast->kind == XXEMUL_FAST_XMM_FLAGS_DOUBLE) pending.kind = XXEMUL_PENDING_NONE;
                    if (!xxemul_x86_fast_execute_xmm(emulator, fast, data, right, &result)) goto finished;
                    break;
            }
            if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) xxemul_x86_fast_store(data, result, size);
            else xxemul_x86_fast_set_register(&gpr[fast->destination], result, size, fast->destination_shift, address_mask);
        finished:;
        }
        done += (uint64_t)(fast - block->operation);
        if (fast == block->operation + block->count) ip = next;
        else ip = xxemul_x86_block_address(block, fast);
        continue;
    stopped:
        done += (uint64_t)(fast - block->operation);
        ip = xxemul_x86_block_address(block, fast);
        break;
    }
#undef XXEMUL_FAST_ADD_FLAGS
#undef XXEMUL_FAST_SUB_FLAGS
#undef XXEMUL_FAST_LOGIC_FLAGS
#undef XXEMUL_FAST_FLAGS_NOW
#undef XXEMUL_FAST_CONDITION
    xxemul_x86_settle_flags(emulator, &pending);
    if (done != 0u) {
        /* What xxemul_step() leaves behind after a successful instruction. */
        emulator->x86.ip = ip;
        emulator->x86.flags |= UINT64_C(2);
        emulator->x86_tsc += done;
        emulator->x86_rep_partial = 0;
        emulator->fault_address_valid = 0;
        emulator->windows_exception_code = 0;
        emulator->dos_pending_segment_fault = 0u;
        emulator->dos_pending_page_fault_error = UINT32_MAX;
        emulator->windows_native_policy_locked = 1u;
#if XXEMUL_ENABLE_WINDOWS
        if (emulator->windows != NULL) xxemul_windows_fast_commit(emulator->windows, done);
#endif
    }
    return done;
}
#endif /* XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF */
#endif /* XXEMUL_ENABLE_WINDOWS || XXEMUL_ENABLE_ELF || XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16 */
