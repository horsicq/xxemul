/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include <cdisasm/cdisasm_spu.h>
#include <string.h>

static uint32_t read_lane(const uint8_t *bytes, unsigned size)
{
    uint32_t value = 0;
    unsigned i;
    for (i = 0; i < size; ++i) value = (value << 8) | bytes[i];
    return value;
}

static void write_lane(uint8_t *bytes, unsigned size, uint32_t value)
{
    while (size) {
        bytes[--size] = (uint8_t)value;
        value >>= 8;
    }
}

void xxemul_spu_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    e->spu.pc = (uint32_t)entry;
    write_lane(e->spu.gpr[1], 4, (uint32_t)stack_top & ~UINT32_C(15));
}

uint64_t xxemul_spu_stack_address(const xxemul *e)
{
    return read_lane(e->spu.gpr[1], 4);
}

static xxemul_status decode(xxemul *e, cdisasm_spu_instruction *insn)
{
    uint8_t bytes[4];
    if ((e->spu.pc & 3u) || xxemul_fetch_bytes(e, e->spu.pc, bytes, 4) != 4) return XXEMUL_STATUS_ADDRESS_FAULT;
    return cdisasm_spu_decode(e->cpu_id, e->decode_mode, bytes, 4, e->spu.pc, &e->decode_flags, insn) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_DECODE_ERROR;
}

size_t xxemul_spu_format_current(xxemul *e, char *buffer, size_t size)
{
    cdisasm_spu_instruction insn;
    if (decode(e, &insn) != XXEMUL_STATUS_OK) return 0;
    return cdisasm_spu_format(&insn, CDISASM_SPU_FORMAT_REGISTER_NAMES, buffer, size);
}

enum lane_operation {
    ADD,
    SUBTRACT_FROM,
    AND,
    OR,
    XOR,
    ANDC,
    ORC,
    EQV,
    NAND,
    NOR,
    EQUAL,
    GREATER_SIGNED,
    GREATER_UNSIGNED,
    AVERAGE_BYTE,
    ABS_DIFFERENCE,
    ROTATE_LEFT,
    SHIFT_LEFT,
    CARRY,
    NO_BORROW,
    SIGNED_MULTIPLY,
    UNSIGNED_MULTIPLY
};

static const struct lane_instruction {
    uint32_t opcode;
    enum lane_operation operation;
    unsigned width;
} lane_instructions[] = {
    /* SPU form match values contain the fixed opcode bits independent of operand encoding. */
    {0x18000000, ADD, 4},
    {0x1c000000, ADD, 4}, /* a, ai */
    {0x19000000, ADD, 2},
    {0x1d000000, ADD, 2}, /* ah, ahi */
    {0x08000000, SUBTRACT_FROM, 4},
    {0x0c000000, SUBTRACT_FROM, 4}, /* sf, sfi */
    {0x09000000, SUBTRACT_FROM, 2},
    {0x0d000000, SUBTRACT_FROM, 2}, /* sfh, sfhi */
    {0x18200000, AND, 4},
    {0x14000000, AND, 4},
    {0x15000000, AND, 2},
    {0x16000000, AND, 1},
    {0x08200000, OR, 4},
    {0x04000000, OR, 4},
    {0x05000000, OR, 2},
    {0x06000000, OR, 1},
    {0x48200000, XOR, 4},
    {0x44000000, XOR, 4},
    {0x45000000, XOR, 2},
    {0x46000000, XOR, 1},
    {0x58200000, ANDC, 4},
    {0x59200000, ORC, 4},
    {0x49200000, EQV, 4},
    {0x19200000, NAND, 4},
    {0x09200000, NOR, 4},
    {0x78000000, EQUAL, 4},
    {0x7c000000, EQUAL, 4},
    {0x79000000, EQUAL, 2},
    {0x7d000000, EQUAL, 2},
    {0x7a000000, EQUAL, 1},
    {0x7e000000, EQUAL, 1},
    {0x48000000, GREATER_SIGNED, 4},
    {0x4c000000, GREATER_SIGNED, 4},
    {0x49000000, GREATER_SIGNED, 2},
    {0x4d000000, GREATER_SIGNED, 2},
    {0x4a000000, GREATER_SIGNED, 1},
    {0x4e000000, GREATER_SIGNED, 1},
    {0x58000000, GREATER_UNSIGNED, 4},
    {0x5c000000, GREATER_UNSIGNED, 4},
    {0x59000000, GREATER_UNSIGNED, 2},
    {0x5d000000, GREATER_UNSIGNED, 2},
    {0x5a000000, GREATER_UNSIGNED, 1},
    {0x5e000000, GREATER_UNSIGNED, 1},
    {0x1a600000, AVERAGE_BYTE, 1},
    {0x0a600000, ABS_DIFFERENCE, 1},
    {0x0b000000, ROTATE_LEFT, 4},
    {0x0f000000, ROTATE_LEFT, 4},
    {0x0b800000, ROTATE_LEFT, 2},
    {0x0f800000, ROTATE_LEFT, 2},
    {0x0b600000, SHIFT_LEFT, 4},
    {0x0f600000, SHIFT_LEFT, 4},
    {0x0be00000, SHIFT_LEFT, 2},
    {0x0fe00000, SHIFT_LEFT, 2},
    {0x18400000, CARRY, 4},
    {0x08400000, NO_BORROW, 4},
    {0x78800000, SIGNED_MULTIPLY, 4},
    {0x74000000, SIGNED_MULTIPLY, 4},
    {0x79800000, UNSIGNED_MULTIPLY, 4},
    {0x75000000, UNSIGNED_MULTIPLY, 4}};

static uint32_t lane_result(enum lane_operation operation, uint32_t a, uint32_t b, unsigned bits)
{
    uint32_t sign = UINT32_C(1) << (bits - 1);
    unsigned shift;
    switch (operation) {
        case ADD: return a + b;
        case SUBTRACT_FROM: return b - a;
        case AND: return a & b;
        case OR: return a | b;
        case XOR: return a ^ b;
        case ANDC: return a & ~b;
        case ORC: return a | ~b;
        case EQV: return ~(a ^ b);
        case NAND: return ~(a & b);
        case NOR: return ~(a | b);
        case EQUAL: return a == b ? UINT32_MAX : 0;
        case GREATER_SIGNED: return (a ^ sign) > (b ^ sign) ? UINT32_MAX : 0;
        case GREATER_UNSIGNED: return a > b ? UINT32_MAX : 0;
        case AVERAGE_BYTE: return (a + b + 1u) >> 1;
        case ABS_DIFFERENCE: return a > b ? a - b : b - a;
        case ROTATE_LEFT: shift = b & (bits - 1); return (a << shift) | (a >> ((0u - shift) & (bits - 1)));
        case SHIFT_LEFT: shift = b & (bits * 2 - 1); return shift < bits ? a << shift : 0;
        case CARRY: return (uint32_t)(a + b) < a;
        case NO_BORROW: return b >= a;
        case SIGNED_MULTIPLY: return (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b);
        case UNSIGNED_MULTIPLY: return (a & 0xffffu) * (b & 0xffffu);
    }
    return 0;
}

static int execute_lanes(xxemul_spu_state *r, const cdisasm_spu_operand *op, uint32_t opcode)
{
    unsigned i, offset;
    for (i = 0; i < sizeof(lane_instructions) / sizeof(lane_instructions[0]); ++i) {
        const struct lane_instruction *insn = &lane_instructions[i];
        unsigned width = insn->width;
        unsigned bits = width * 8;
        uint32_t mask = UINT32_MAX >> (32 - bits);
        if (insn->opcode != opcode) continue;
        for (offset = 0; offset < 16; offset += width) {
            uint32_t a = read_lane(r->gpr[op[1].reg] + offset, width);
            uint32_t b = op[2].type == CDISASM_SPU_OP_REGISTER ? read_lane(r->gpr[op[2].reg] + offset, width) : (uint32_t)op[2].value & mask;
            write_lane(r->gpr[op[0].reg] + offset, width, lane_result(insn->operation, a, b, bits));
        }
        return 1;
    }
    return 0;
}

static void permute_bytes(xxemul_spu_state *r, const cdisasm_spu_operand *op, int shuffle)
{
    const uint8_t *a = r->gpr[op[1].reg], *b = r->gpr[op[2].reg], *control = r->gpr[op[3].reg];
    uint8_t result[16];
    unsigned i;
    for (i = 0; i < 16; ++i) {
        unsigned c = control[i];
        if (!shuffle) result[i] = (uint8_t)((a[i] & ~c) | (b[i] & c));
        else if (c & 0x80u) result[i] = c < 0xc0 ? 0 : c < 0xe0 ? 0xff : 0x80;
        else result[i] = (c & 16u) ? b[c & 15u] : a[c & 15u];
    }
    memcpy(r->gpr[op[0].reg], result, 16);
}

static xxemul_status transfer(xxemul *e, const cdisasm_spu_instruction *insn)
{
    const cdisasm_spu_operand *op = insn->operand;
    int store = (insn->flags & CDISASM_SPU_FLAG_STORE) != 0;
    xxemul_status status;
    uint32_t address;
    if (op[1].type == CDISASM_SPU_OP_ADDRESS) address = (uint32_t)op[1].target;
    else if (op[1].type == CDISASM_SPU_OP_MEMORY) address = read_lane(e->spu.gpr[op[1].base], 4) + (uint32_t)op[1].value;
    else address = read_lane(e->spu.gpr[op[1].reg], 4) + read_lane(e->spu.gpr[op[2].reg], 4);
    address &= insn->local_store_mask & ~UINT32_C(15);
    if (store) status = xxemul_write_memory(e, address, e->spu.gpr[op[0].reg], 16);
    else status = xxemul_read_memory(e, address, e->spu.gpr[op[0].reg], 16);
    if (status == XXEMUL_STATUS_OK && e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, 16, store);
    return status;
}

static xxemul_status execute(xxemul *e, const cdisasm_spu_instruction *insn, uint32_t *next)
{
    xxemul_spu_state *r = &e->spu;
    const cdisasm_spu_operand *op = insn->operand;
    uint32_t opcode = cdisasm_spu_forms()[insn->form_id].match;
    uint8_t *rt = r->gpr[op[0].reg];
    uint32_t target, value;
    unsigned i;
    if (insn->controls) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (insn->flags & (CDISASM_SPU_FLAG_LOAD | CDISASM_SPU_FLAG_STORE)) return transfer(e, insn);
    switch (opcode) {
        case 0x00000000: /* stop */
            r->stop_code = (uint32_t)op[0].value;
            e->halted = 1;
            return XXEMUL_STATUS_HALTED;
        case 0x00200000:
        case 0x40200000: /* lnop, nop */ break;
        case 0x40800000:
        case 0x42000000:
        case 0x41000000:
        case 0x41800000:
        case 0x60800000: /* il, ila, ilhu, ilh, iohl */
            value = (uint32_t)op[1].value;
            if (opcode == 0x41000000) value <<= 16;
            if (opcode == 0x41800000) value = (value & 0xffffu) * UINT32_C(0x10001);
            for (i = 0; i < 16; i += 4) write_lane(rt + i, 4, opcode == 0x60800000 ? value | read_lane(rt + i, 4) : value);
            break;
        case 0x32000000:
        case 0x30000000: /* br, bra */ *next = (uint32_t)insn->branch_target; break;
        case 0x35000000: /* bi */ *next = read_lane(rt, 4) & insn->local_store_mask & ~UINT32_C(3); break;
        case 0x31000000:
        case 0x33000000:
        case 0x35200000: /* brasl, brsl, bisl */
            target = opcode == 0x35200000 ? read_lane(r->gpr[op[1].reg], 4) & insn->local_store_mask & ~UINT32_C(3) : (uint32_t)insn->branch_target;
            memset(rt, 0, 16);
            write_lane(rt, 4, *next);
            *next = target;
            break;
        case 0x20000000:
        case 0x21000000:
        case 0x22000000:
        case 0x23000000: /* brz/nz, brhz/hnz */
        case 0x25000000:
        case 0x25200000:
        case 0x25400000:
        case 0x25600000: { /* biz/nz, bihz/hnz */
            int indirect = (opcode >> 24) == 0x25;
            unsigned condition = indirect ? (opcode >> 21) & 3u : (opcode >> 24) & 3u;
            value = condition & 2u ? read_lane(rt + 2, 2) : read_lane(rt, 4);
            if ((value != 0) == (int)(condition & 1u))
                *next = indirect ? read_lane(r->gpr[op[1].reg], 4) & insn->local_store_mask & ~UINT32_C(3) : (uint32_t)insn->branch_target;
            break;
        }
        case 0x80000000:
        case 0xb0000000: /* selb, shufb */ permute_bytes(r, op, opcode == 0xb0000000); break;
        default:
            if (!execute_lanes(r, op, opcode)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_spu_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_spu_instruction insn;
    xxemul_status status = decode(e, &insn);
    uint32_t next;
    if (status != XXEMUL_STATUS_OK) return status;
    next = (e->spu.pc + 4u) & insn.local_store_mask;
    if (info) {
        info->address = e->spu.pc;
        info->size = 4;
        info->instruction_id = insn.name_id;
    }
    status = execute(e, &insn, &next);
    if (status != XXEMUL_STATUS_OK && status != XXEMUL_STATUS_HALTED) return status;
    e->spu.pc = next;
    if (info) info->next_address = next;
    return status;
}
