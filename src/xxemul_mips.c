/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#if XXEMUL_ENABLE_ELF
#include "platforms/linux/xxemul_linux.h"
#endif
#include <cdisasm/cdisasm_mips_v2.h>

#include <limits.h>
#include <string.h>
#include "xxemul_mips_fp.h"

/* Standard fixed-width MIPS I/II/MIPS32r2 integer execution. Instruction
 * recognition and presentation share cdisasm's real MIPS decoder. */
static xxemul_status mips_decode(xxemul *e, cdisasm_mips_instruction *instruction)
{
    uint8_t code[4];
    xxemul_status status;
    if (e->mips.pc & 3u) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_read_memory(e, e->mips.pc, code, sizeof(code));
    if (status != XXEMUL_STATUS_OK) return status;
    return cdisasm_mips_decode(e->cpu_id, CDISASM_MIPS_MODE_32, code, sizeof(code), e->mips.pc, &e->decode_flags, instruction) == 4u ? XXEMUL_STATUS_OK
                                                                                                                                      : XXEMUL_STATUS_DECODE_ERROR;
}

int xxemul_mips_nano_profile(const xxemul *e)
{
    return e->cpu_id == CDISASM_MIPS_CPU_I7200 || e->cpu_id == CDISASM_MIPS_CPU_I7200_DSP;
}

/* The fixed-width executors below interpret R2 fields. A named CPU can give
 * the same word different registers, control flow, or a new operation. */
int xxemul_mips_has_classic_semantics(const xxemul *e, const cdisasm_mips_instruction *selected)
{
    cdisasm_mips_instruction baseline;
    cdisasm_mips_decode_flags flags = CDISASM_MIPS_DECODE_FLAGS_NONE_INITIALIZER;
    uint8_t bytes[4];
    unsigned i;
    if (e->cpu_id == CDISASM_MIPS_CPU_ANY) return 1;
    /* R2000/R3000 GPR loads retire after one intervening instruction.
     * The classic engine currently models only interlocked GPR loads. */
    if (selected->revision == CDISASM_MIPS_REVISION_I &&
        (selected->raw_instruction >> 26) >= 32 && (selected->raw_instruction >> 26) <= 38) return 0;
    flags.bitmap[0] = CDISASM_MIPS_DECODE_FLAG_EXPLICIT_FAMILIES |
        (e->decode_mode == 64 ? CDISASM_MIPS_DECODE_FLAG_ISA_64R2 : CDISASM_MIPS_DECODE_FLAG_ISA_32R2) |
        (e->decode_flags.bitmap[0] & CDISASM_MIPS_DECODE_FLAG_BIG_ENDIAN);
    for (i = 0; i < 4; ++i) {
        unsigned shift = (flags.bitmap[0] & CDISASM_MIPS_DECODE_FLAG_BIG_ENDIAN) ? 3 - i : i;
        bytes[i] = (uint8_t)(selected->raw_instruction >> (shift * 8));
    }
    return cdisasm_mips_decode(CDISASM_MIPS_CPU_ANY, e->decode_mode, bytes, sizeof(bytes), selected->address, &flags, &baseline) == 4 &&
           selected->form_id == baseline.form_id && selected->name_id == baseline.name_id &&
           ((selected->instruction_flags ^ baseline.instruction_flags) & ~CDISASM_MIPS_INSTRUCTION_FLAG_FPR32) == 0 &&
           selected->operand_count == baseline.operand_count &&
           memcmp(selected->operand, baseline.operand, selected->operand_count * sizeof(selected->operand[0])) == 0;
}

static xxemul_status nano_decode(xxemul *e, cdisasm_mips_instruction_v2 *decoded)
{
    uint8_t bytes[CDISASM_MIPS_V2_MAX_INSTRUCTION_SIZE];
    cdisasm_mips_decode_flags flags = e->decode_flags;
    size_t available;
    if (e->mips.pc & 1u) return XXEMUL_STATUS_ADDRESS_FAULT;
    available = xxemul_fetch_bytes(e, e->mips.pc, bytes, sizeof(bytes));
    if (!available) return XXEMUL_STATUS_ADDRESS_FAULT;
    flags.bitmap[0] |= CDISASM_MIPS_DECODE_FLAG_NANOMIPS;
    if (cdisasm_mips_decode_v2(e->cpu_id, CDISASM_MIPS_MODE_32, bytes, available, e->mips.pc, &flags, decoded))
        return XXEMUL_STATUS_OK;
    return decoded->instruction.last_error_id == CDISASM_STATUS_TRUNCATED ? XXEMUL_STATUS_ADDRESS_FAULT : XXEMUL_STATUS_DECODE_ERROR;
}

static xxemul_status mips_load(xxemul *e, uint32_t address, unsigned size, uint32_t *value)
{
    uint8_t bytes[4];
    unsigned i;
    xxemul_status status;
    if (!size || size > 4 || (uint64_t)address + size > UINT64_C(0x100000000)) return XXEMUL_STATUS_ADDRESS_FAULT;
    status = xxemul_read_memory(e, address, bytes, size);
    if (status != XXEMUL_STATUS_OK) return status;
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 0);
    *value = 0;
    for (i = 0; i < size; ++i) {
        unsigned shift = e->mode == XXEMUL_MODE_MIPS32_BE ? (size - 1u - i) * 8u : i * 8u;
        *value |= (uint32_t)bytes[i] << shift;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status mips_store(xxemul *e, uint32_t address, unsigned size, uint32_t value)
{
    uint8_t bytes[4];
    unsigned i;
    xxemul_status status;
    if (!size || size > 4 || (uint64_t)address + size > UINT64_C(0x100000000)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (i = 0; i < size; ++i) {
        unsigned shift = e->mode == XXEMUL_MODE_MIPS32_BE ? (size - 1u - i) * 8u : i * 8u;
        bytes[i] = (uint8_t)(value >> shift);
    }
    e->mips_reservation_valid = 0;
    status = xxemul_write_memory(e, address, bytes, size);
    if (status == XXEMUL_STATUS_OK && e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 1);
    return status;
}

static int gpr_index(cdisasm_mips_reg_id reg)
{
    return reg >= CDISASM_MIPS_REG_GPR0 && reg <= CDISASM_MIPS_REG_GPR31 ? reg - CDISASM_MIPS_REG_GPR0 : -1;
}

static int nano_value(const xxemul_mips_state *r, const cdisasm_mips_operand *op, uint32_t *value)
{
    if (op->type == CDISASM_OPERAND_IMMEDIATE) {
        *value = (uint32_t)op->imm;
        return 1;
    }
    if (op->type == CDISASM_OPERAND_REGISTER) {
        int index = gpr_index(op->reg);
        if (index >= 0) {
            *value = r->gpr[index];
            return 1;
        }
    }
    return 0;
}

static xxemul_status nano_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_mips_instruction_v2 decoded;
    const cdisasm_mips_instruction *ins = &decoded.instruction;
    const cdisasm_mips_operand *op = ins->operand;
    xxemul_mips_state r = e->mips;
    xxemul_status status = nano_decode(e, &decoded);
    uint32_t a = 0, b = 0, result = 0, next;
    int dst, write = 0;
    if (info) info->address = info->next_address = r.pc;
    if (status != XXEMUL_STATUS_OK) return status;
    next = r.pc + ins->opcode_size;
    if (info) {
        info->size = ins->opcode_size;
        info->instruction_id = ins->name_id;
    }
    r.gpr[0] = 0;
    dst = gpr_index(op[0].reg);
#define VALUE(n,v) do { if ((n) >= ins->operand_count || !nano_value(&r, &op[n], &(v))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; } while (0)
    switch (ins->name_id) {
    case CDISASM_MIPS_NAME_NOP: case CDISASM_MIPS_NAME_SYNC: case CDISASM_MIPS_NAME_EHB: break;
    case CDISASM_MIPS_NAME_BREAK:
        status = e->debug_traps ? XXEMUL_STATUS_BREAKPOINT : XXEMUL_STATUS_HALTED;
        if (status == XXEMUL_STATUS_HALTED) e->halted = 1;
        break;
    case CDISASM_MIPS_NAME_MOVE: case CDISASM_MIPS_NAME_LI: case CDISASM_MIPS_NAME_LI_48:
    case CDISASM_MIPS_NAME_ADDIUPC: case CDISASM_MIPS_NAME_LAPC_H:
        VALUE(1, result);
        write = 1;
        break;
    case CDISASM_MIPS_NAME_ADDU: case CDISASM_MIPS_NAME_ADDIU: case CDISASM_MIPS_NAME_ADDIU_32:
    case CDISASM_MIPS_NAME_ADDIU_48: case CDISASM_MIPS_NAME_SUBU:
    case CDISASM_MIPS_NAME_AND: case CDISASM_MIPS_NAME_ANDI: case CDISASM_MIPS_NAME_OR: case CDISASM_MIPS_NAME_ORI:
    case CDISASM_MIPS_NAME_XOR: case CDISASM_MIPS_NAME_XORI:
        VALUE(1, a); VALUE(2, b);
        switch (ins->name_id) {
        case CDISASM_MIPS_NAME_AND: case CDISASM_MIPS_NAME_ANDI: result = a & b; break;
        case CDISASM_MIPS_NAME_OR: case CDISASM_MIPS_NAME_ORI: result = a | b; break;
        case CDISASM_MIPS_NAME_XOR: case CDISASM_MIPS_NAME_XORI: result = a ^ b; break;
        case CDISASM_MIPS_NAME_SUBU: result = a - b; break;
        default: result = a + b; break;
        }
        write = 1;
        break;
    case CDISASM_MIPS_NAME_LB: case CDISASM_MIPS_NAME_LBU: case CDISASM_MIPS_NAME_LH: case CDISASM_MIPS_NAME_LHU:
    case CDISASM_MIPS_NAME_LW: case CDISASM_MIPS_NAME_LWXS:
    case CDISASM_MIPS_NAME_SB: case CDISASM_MIPS_NAME_SH: case CDISASM_MIPS_NAME_SW: {
        int base = gpr_index(op[1].base_reg), index = gpr_index(op[1].index_reg);
        unsigned size = op[1].size;
        uint32_t address;
        if (ins->operand_count != 2 || dst < 0 || op[1].type != CDISASM_OPERAND_MEMORY || base < 0 ||
            (size != 1 && size != 2 && size != 4) || (op[1].index_reg && index < 0) || op[1].detail.index_shift > 3)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        address = r.gpr[base] + (uint32_t)op[1].imm;
        if (index >= 0) address += r.gpr[index] << op[1].detail.index_shift;
        if (address & (size - 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (ins->name_id == CDISASM_MIPS_NAME_SB || ins->name_id == CDISASM_MIPS_NAME_SH || ins->name_id == CDISASM_MIPS_NAME_SW) {
            status = mips_store(e, address, size, r.gpr[dst]);
        } else {
            status = mips_load(e, address, size, &result);
            if (ins->name_id == CDISASM_MIPS_NAME_LB) result = (uint32_t)(int32_t)(int8_t)result;
            if (ins->name_id == CDISASM_MIPS_NAME_LH) result = (uint32_t)(int32_t)(int16_t)result;
            write = 1;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        break;
    }
    case CDISASM_MIPS_NAME_BALC:
        r.gpr[31] = next;
        /* fall through */
    case CDISASM_MIPS_NAME_BC:
        next = (uint32_t)ins->branch_target;
        break;
    case CDISASM_MIPS_NAME_BEQC: case CDISASM_MIPS_NAME_BNEC:
        VALUE(0, a); VALUE(1, b);
        if ((a == b) == (ins->name_id == CDISASM_MIPS_NAME_BEQC)) next = (uint32_t)ins->branch_target;
        break;
    case CDISASM_MIPS_NAME_BEQZC: case CDISASM_MIPS_NAME_BNEZC:
        VALUE(0, a);
        if ((a == 0) == (ins->name_id == CDISASM_MIPS_NAME_BEQZC)) next = (uint32_t)ins->branch_target;
        break;
    case CDISASM_MIPS_NAME_JRC:
        VALUE(0, next);
        break;
    case CDISASM_MIPS_NAME_JALRC: case CDISASM_MIPS_NAME_JALRC_HB:
        VALUE(1, a);
        result = next;
        next = a;
        write = 1;
        break;
    default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
#undef VALUE
    if (write) {
        if (dst < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        r.gpr[dst] = result;
    }
    r.gpr[0] = 0;
    r.pc = next;
    e->mips = r;
    if (info) info->next_address = next;
    return status;
}

static uint32_t mips_ror(uint32_t value, unsigned shift)
{
    shift &= 31u;
    return shift ? (value >> shift) | (value << (32u - shift)) : value;
}

static uint32_t mips_sar(uint32_t value, unsigned shift)
{
    shift &= 31u;
    return shift && (value & 0x80000000u) ? (value >> shift) | (UINT32_MAX << (32u - shift)) : value >> shift;
}

static uint32_t mips_low_mask(unsigned bits)
{
    return bits >= 32u ? UINT32_MAX : ((UINT32_C(1) << bits) - 1u);
}

xxemul_status xxemul_mips_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_mips_instruction decoded;
    xxemul_mips_state r;
    xxemul_status status;
    uint32_t instruction, pc, next, target = 0, a, b, value = 0, address;
    uint32_t op, rs, rt, rd, sa, fn, imm;
    int delayed, branch = 0, taken = 0, likely = 0;
    unsigned size;
    if (xxemul_mips_nano_profile(e)) return nano_step(e, info);
    pc = e->mips.pc;
    if (e->mips_seen_flags != e->decode_flags.bitmap[0] || e->mips_seen_cpu != (uint32_t)e->cpu_id) {
        memset(e->mips_seen, 0, sizeof(e->mips_seen));
        e->mips_seen_flags = e->decode_flags.bitmap[0];
        e->mips_seen_cpu = (uint32_t)e->cpu_id;
    }
    if (pc & 3u) return XXEMUL_STATUS_ADDRESS_FAULT;
    {
        uint8_t code[4];
        uint32_t slot;
        status = xxemul_read_memory(e, pc, code, sizeof(code));
        if (status != XXEMUL_STATUS_OK) return status;
        instruction = e->mode == XXEMUL_MODE_MIPS32_BE ? (uint32_t)code[0] << 24 | (uint32_t)code[1] << 16 | (uint32_t)code[2] << 8 | code[3]
                                                      : (uint32_t)code[3] << 24 | (uint32_t)code[2] << 16 | (uint32_t)code[1] << 8 | code[0];
        slot = (instruction * UINT32_C(0x9e3779b1)) >> 22;
        if (instruction && e->mips_seen[slot].word == instruction) decoded.name_id = (cdisasm_mips_name_id)e->mips_seen[slot].name; /* An empty slot holds 0, a nop. */
        else {
            status = mips_decode(e, &decoded);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!xxemul_mips_has_classic_semantics(e, &decoded)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            instruction = decoded.raw_instruction;
            e->mips_seen[slot].word = instruction;
            e->mips_seen[slot].name = (uint32_t)decoded.name_id;
        }
    }
    delayed = e->mips_delay_pending;
    next = delayed ? e->mips_branch_target : pc + 4u;
    r = e->mips;
    r.gpr[0] = 0;
    op = instruction >> 26;
    rs = (instruction >> 21) & 31u;
    rt = (instruction >> 16) & 31u;
    rd = (instruction >> 11) & 31u;
    sa = (instruction >> 6) & 31u;
    fn = instruction & 63u;
    imm = instruction & 0xffffu;
    a = r.gpr[rs];
    b = r.gpr[rt];
    address = a + (uint32_t)(int32_t)(int16_t)imm;
    if (info) {
        info->address = pc;
        info->size = 4;
        info->instruction_id = decoded.name_id;
    }
#define MIPS_MEMORY(call)                              \
    do {                                               \
        status = (call);                               \
        if (status != XXEMUL_STATUS_OK) return status; \
    } while (0)
#define MIPS_BRANCH(condition)                                                      \
    do {                                                                            \
        branch = 1;                                                                 \
        taken = (condition);                                                        \
        target = taken ? pc + 4u + (uint32_t)((int32_t)(int16_t)imm * 4) : pc + 8u; \
    } while (0)
    switch (op) {
        case 0:
            switch (fn) {
                case 0: r.gpr[rd] = b << sa; break; /* sll/nop */
                case 1: /* movf, movt */
                    if ((e->mips_fcc >> (rt >> 2) & 1u) == (rt & 1u)) r.gpr[rd] = a;
                    break;
                case 52: /* teq: a trap ends the program, as a fault does */
                    if (a == b) return XXEMUL_STATUS_ADDRESS_FAULT;
                    break;
                case 2: r.gpr[rd] = rs == 1u ? mips_ror(b, sa) : b >> sa; break;
                case 3: r.gpr[rd] = mips_sar(b, sa); break;
                case 4: r.gpr[rd] = b << (a & 31u); break;
                case 6: r.gpr[rd] = sa == 1u ? mips_ror(b, a) : b >> (a & 31u); break;
                case 7: r.gpr[rd] = mips_sar(b, a); break;
                case 8:
                    branch = 1;
                    target = a;
                    break; /* jr */
                case 9:
                    branch = 1;
                    target = a;
                    r.gpr[rd] = pc + 8u;
                    break;
                case 10:
                    if (!b) r.gpr[rd] = a;
                    break;
                case 11:
                    if (b) r.gpr[rd] = a;
                    break;
                case 12:
#if XXEMUL_ENABLE_ELF
                    if (!e->linux_process) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    r.pc = next;
                    e->mips = r;
                    e->mips_delay_pending = 0;
                    status = xxemul_linux_dispatch(e->linux_process);
                    if (status == XXEMUL_STATUS_INPUT_REQUIRED) { /* repeat the call */
                        e->mips.pc = pc;
                        e->mips_delay_pending = delayed;
                        return status;
                    }
                    if (xxemul_linux_has_exited(e->linux_process)) {
                        e->halted = 1;
                        status = XXEMUL_STATUS_HALTED;
                    }
                    e->mips.gpr[0] = 0;
                    if (info) info->next_address = e->mips.pc;
                    return status;
#else
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
                case 13:
                    r.pc = next;
                    e->mips = r;
                    e->mips_delay_pending = 0;
                    if (info) info->next_address = next;
                    if (e->debug_traps) return XXEMUL_STATUS_BREAKPOINT;
                    e->halted = 1;
                    return XXEMUL_STATUS_HALTED;
                case 15: break; /* sync: memory is coherent */
                case 16: r.gpr[rd] = r.hi; break;
                case 17: r.hi = a; break;
                case 18: r.gpr[rd] = r.lo; break;
                case 19: r.lo = a; break;
                case 24:
                case 25: {
                    uint64_t product = fn == 24u ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : (uint64_t)a * b;
                    r.hi = (uint32_t)(product >> 32);
                    r.lo = (uint32_t)product;
                    break;
                }
                case 26:
                    if (!b) {
                        r.hi = a;
                        r.lo = (int32_t)a < 0 ? 1u : UINT32_MAX;
                    } else if (a == 0x80000000u && b == UINT32_MAX) {
                        r.hi = 0;
                        r.lo = a;
                    } else {
                        r.lo = (uint32_t)((int32_t)a / (int32_t)b);
                        r.hi = (uint32_t)((int32_t)a % (int32_t)b);
                    }
                    break;
                case 27:
                    r.hi = b ? a % b : a;
                    r.lo = b ? a / b : UINT32_MAX;
                    break;
                case 32:
                case 34: {
                    int64_t result = (int64_t)(int32_t)a + (fn == 32u ? (int64_t)(int32_t)b : -(int64_t)(int32_t)b);
                    if (result < INT32_MIN || result > INT32_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    r.gpr[rd] = (uint32_t)result;
                    break;
                }
                case 33: r.gpr[rd] = a + b; break;
                case 35: r.gpr[rd] = a - b; break;
                case 36: r.gpr[rd] = a & b; break;
                case 37: r.gpr[rd] = a | b; break;
                case 38: r.gpr[rd] = a ^ b; break;
                case 39: r.gpr[rd] = ~(a | b); break;
                case 42: r.gpr[rd] = (int32_t)a < (int32_t)b; break;
                case 43: r.gpr[rd] = a < b; break;
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case 1:
            if (rt == 31u) break; /* synci */
            if (rt != 0u && rt != 1u && rt != 2u && rt != 3u && rt != 16u && rt != 17u && rt != 18u && rt != 19u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            likely = (rt & 2u) != 0u;
            if (rt & 16u) r.gpr[31] = pc + 8u;
            MIPS_BRANCH((rt & 1u) ? (int32_t)a >= 0 : (int32_t)a < 0);
            break;
        case 2:
        case 3:
            branch = 1;
            target = ((pc + 4u) & 0xf0000000u) | ((instruction & 0x03ffffffu) << 2);
            if (op == 3u) r.gpr[31] = pc + 8u;
            break;
        case 4:
        case 20:
            MIPS_BRANCH(a == b);
            likely = op == 20u;
            break;
        case 5:
        case 21:
            MIPS_BRANCH(a != b);
            likely = op == 21u;
            break;
        case 6:
        case 22:
            MIPS_BRANCH((int32_t)a <= 0);
            likely = op == 22u;
            break;
        case 7:
        case 23:
            MIPS_BRANCH((int32_t)a > 0);
            likely = op == 23u;
            break;
        case 8: {
            int64_t result = (int64_t)(int32_t)a + (int16_t)imm;
            if (result < INT32_MIN || result > INT32_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            r.gpr[rt] = (uint32_t)result;
            break;
        }
        case 9: r.gpr[rt] = address; break;
        case 10: r.gpr[rt] = (int32_t)a < (int32_t)(int16_t)imm; break;
        case 11: r.gpr[rt] = a < (uint32_t)(int32_t)(int16_t)imm; break;
        case 12: r.gpr[rt] = a & imm; break;
        case 13: r.gpr[rt] = a | imm; break;
        case 14: r.gpr[rt] = a ^ imm; break;
        case 15: r.gpr[rt] = imm << 16; break;
        case 28:
            if (fn == 0u || fn == 1u || fn == 4u || fn == 5u) {
                uint64_t accumulator = ((uint64_t)r.hi << 32) | r.lo;
                uint64_t product = (fn & 1u) ? (uint64_t)a * b : (uint64_t)((int64_t)(int32_t)a * (int32_t)b);
                accumulator = (fn & 4u) ? accumulator - product : accumulator + product;
                r.hi = (uint32_t)(accumulator >> 32);
                r.lo = (uint32_t)accumulator;
            } else if (fn == 2u) r.gpr[rd] = (uint32_t)((uint64_t)a * b);
            else if (fn == 32u || fn == 33u) {
                unsigned count = 0;
                value = fn == 33u ? ~a : a;
                while (count < 32u && !(value & 0x80000000u)) {
                    ++count;
                    value <<= 1;
                }
                r.gpr[rd] = count;
            } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            break;
        case 31:
            if (fn == 0u) { /* ext */
                size = rd + 1u;
                if (sa + size > 32u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                r.gpr[rt] = (a >> sa) & mips_low_mask(size);
            } else if (fn == 4u) { /* ins */
                uint32_t mask;
                if (rd < sa) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                mask = mips_low_mask(rd - sa + 1u) << sa;
                r.gpr[rt] = (b & ~mask) | ((a << sa) & mask);
            } else if (fn == 32u && sa == 2u) r.gpr[rd] = ((b & 0x00ff00ffu) << 8) | ((b & 0xff00ff00u) >> 8);
            else if (fn == 32u && sa == 16u) r.gpr[rd] = (uint32_t)(int32_t)(int8_t)b;
            else if (fn == 32u && sa == 24u) r.gpr[rd] = (uint32_t)(int32_t)(int16_t)b;
            else if (fn == 59u && !rs && !sa && e->linux_process) { /* rdhwr: what Linux lets a program read */
                if (rd == 29u) r.gpr[rt] = (uint32_t)e->mips_thread_pointer;
                else if (rd == 0u) r.gpr[rt] = 0u;       /* the processor's number */
                else if (rd == 1u) r.gpr[rt] = 32u;      /* the step of synci */
                else if (rd == 3u) r.gpr[rt] = 1u;       /* cycles for a tick of the counter */
                else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            break;
        case 32:
        case 33:
        case 35:
        case 36:
        case 37:
        case 48:
            size = (op == 32u || op == 36u) ? 1u : (op == 33u || op == 37u) ? 2u : 4u;
            if (address & (size - 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            MIPS_MEMORY(mips_load(e, address, size, &value));
            if (op == 32u) value = (uint32_t)(int32_t)(int8_t)value;
            if (op == 33u) value = (uint32_t)(int32_t)(int16_t)value;
            r.gpr[rt] = value;
            if (op == 48u) {
                e->mips_reservation = address;
                e->mips_reservation_valid = 1;
            }
            break;
        case 34:
        case 38:
        case 42:
        case 46: {
            unsigned offset = address & 3u, shift;
            int left = op == 34u || op == 42u;
            int big = e->mode == XXEMUL_MODE_MIPS32_BE;
            uint32_t mask;
            size = left ? (big ? 4u - offset : offset + 1u) : (big ? offset + 1u : 4u - offset);
            if ((left && !big) || (!left && big)) address &= ~3u;
            shift = left ? (4u - size) * 8u : 0u;
            mask = mips_low_mask(size * 8u) << shift;
            if (op == 34u || op == 38u) {
                MIPS_MEMORY(mips_load(e, address, size, &value));
                r.gpr[rt] = (b & ~mask) | (value << shift);
            } else MIPS_MEMORY(mips_store(e, address, size, b >> shift));
            break;
        }
        case 40:
        case 41:
        case 43:
        case 56:
            size = op == 40u ? 1u : op == 41u ? 2u : 4u;
            if (address & (size - 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (op == 56u) {
                int reserved = e->mips_reservation_valid && e->mips_reservation == address;
                e->mips_reservation_valid = 0;
                if (reserved) MIPS_MEMORY(mips_store(e, address, size, b));
                r.gpr[rt] = reserved != 0;
            } else MIPS_MEMORY(mips_store(e, address, size, b));
            break;
        case 17:
            if (rs == 8u) { /* bc1f, bc1t and their likely forms */
                MIPS_BRANCH((e->mips_fcc >> (rt >> 2) & 1u) == (rt & 1u));
                likely = (rt & 2u) != 0u;
            } else {
                fenv_t saved;
                mips_fp_begin(e, &saved);
                const int handled = mips_fp_cop1(e, instruction, r.gpr);
                mips_fp_end(e, &saved);
                if (!handled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        case 19:
            if (fn >= 32u) {
                fenv_t saved;
                mips_fp_begin(e, &saved);
                const int handled = mips_fp_multiply_add(e, instruction);
                mips_fp_end(e, &saved);
                if (!handled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                break;
            }
            address = a + b;
            /* fall through */
        case 49:
        case 53:
        case 57:
        case 61: {
            const int wide = op == 19u ? (fn & 1u) != 0 : op == 53u || op == 61u, store = op == 19u ? fn >= 8u : op >= 57u;
            const unsigned f = op != 19u ? rt : store ? rd : sa, big = e->mode == XXEMUL_MODE_MIPS32_BE;
            unsigned half;
            if ((op == 19u && fn != 0u && fn != 1u && fn != 8u && fn != 9u) || (wide && f & 1u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (address & (wide ? 7u : 3u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (half = 0; half < (wide ? 2u : 1u); ++half) {
                const unsigned at = f + (wide && big ? 1u - half : half);
                if (store) MIPS_MEMORY(mips_store(e, address + 4u * half, 4u, e->mips_fpr[at]));
                else {
                    MIPS_MEMORY(mips_load(e, address + 4u * half, 4u, &value));
                    e->mips_fpr[at] = value;
                }
            }
            break;
        }
        case 47:
        case 51: break; /* cache/pref: no separate data cache */
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (branch) {
        /* Branches in a branch delay slot are architecturally unpredictable. */
        if (delayed) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (likely && target == pc + 8u && !taken) {
            branch = 0;
            next = pc + 8u;
        } else next = pc + 4u;
    }
    r.gpr[0] = 0;
    r.pc = next;
    e->mips = r;
    e->mips_delay_pending = branch;
    if (branch) e->mips_branch_target = target;
    if (info) info->next_address = next;
#undef MIPS_MEMORY
#undef MIPS_BRANCH
    return XXEMUL_STATUS_OK;
}

size_t xxemul_mips_format_current(xxemul *e, char *buffer, size_t size)
{
    cdisasm_mips_instruction instruction;
    if (xxemul_mips_nano_profile(e)) {
        cdisasm_mips_instruction_v2 decoded;
        if (nano_decode(e, &decoded) != XXEMUL_STATUS_OK) return 0;
        return cdisasm_mips_format_v2(&decoded, 0, buffer, size);
    }
    if (mips_decode(e, &instruction) != XXEMUL_STATUS_OK) return 0;
    return cdisasm_mips_format(&instruction, 0, buffer, size);
}

#include "xxemul_mips_fast.inc"
