/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_m68k_ops.h"
#if XXEMUL_ENABLE_ATARIST
#include "platforms/atarist/xxemul_atarist_machine.h"
#endif
#if XXEMUL_ENABLE_AMIGAOS
#include "platforms/amigaos/xxemul_amigaos.h"
#endif

#include <string.h>

enum fast_operation {
    F_NOP, F_MOVE, F_MOVEA, F_MOVEQ, F_EXG, F_SWAP, F_EXT,
    F_ADD, F_SUB, F_CMP, F_ADDX, F_SUBX, F_ADDA, F_SUBA, F_CMPA,
    F_AND, F_OR, F_EOR, F_CLR, F_TST, F_TAS, F_NOT, F_NEG, F_NEGX,
    F_BTST, F_BCHG, F_BCLR, F_BSET, F_SHIFT, F_MULU, F_MULS,
    F_SCC, F_BRANCH, F_DBCC, F_LEA, F_PEA, F_JMP, F_JSR, F_RTS,
    F_LINK, F_UNLK, F_MOVEM_LOAD, F_MOVEM_STORE,
    F_MOVE_L_REG, F_ADD_L_REG, F_SUB_L_REG, F_CMP_L_REG,
    F_MOVE_SIMPLE, F_ALU_SIMPLE, F_SHIFT_DATA, F_SHIFT_ONE,
    F_TST_SIMPLE, F_QUICK_ADDRESS, F_ALU_REG, F_ALU_IMM_LONG, F_MOVE_STORE, F_MOVE_CCR, F_FALLBACK
};

enum fast_mode {
    EA_NONE, EA_IMMEDIATE, EA_D, EA_A, EA_INDIRECT, EA_POSTINC,
    EA_PREDEC, EA_DISPLACEMENT, EA_INDEX, EA_ABSOLUTE, EA_PC_INDEX
};

enum fast_access {
    READ_SRC = 1, READ_DST = 2, WRITE_DST = 4, ADDRESS_SRC = 8
};

typedef struct fast_operand {
    uint32_t value;
    uint8_t mode, reg, index, scale;
} fast_operand;

typedef struct xxemul_m68k_fast_entry {
    fast_operand src, dst;
    uint32_t pc, target;
    uint16_t opcode_bytes;
    uint8_t tail[8];
    uint8_t length, operation, timing, access;
    uint8_t src_size, dst_size, parameter, bus_words;
} fast_entry;

#define FAST_SLOTS 4096u

typedef struct fast_memory {
    uint8_t *ram;
    size_t size;
    uint32_t base, mask, data_minimum;
} fast_memory;

typedef struct fast_timing {
    uint64_t clock, event;
    uint32_t extra, lead, words, speed, part;
    int atari;
} fast_timing;

/* A reference to an operand, with a deferred update to its address register. */
typedef struct fast_reference {
    uint8_t *memory;
    uint32_t update;
    unsigned reg;
} fast_reference;

static int translate_operand(fast_operand *out, const cdisasm_m68k_operand *op, uint32_t pc)
{
    unsigned mode = op->ea_mode;
    out->reg = op->reg;
    switch (op->type) {
        case CDISASM_M68K_OP_DREG: out->mode = EA_D; return 1;
        case CDISASM_M68K_OP_AREG: out->mode = EA_A; return 1;
        case CDISASM_M68K_OP_RREG:
            out->mode = op->reg < 8 ? EA_D : EA_A;
            out->reg &= 7u;
            return 1;
        case CDISASM_M68K_OP_IMM:
        case CDISASM_M68K_OP_IMM_B:
        case CDISASM_M68K_OP_IMM_W:
        case CDISASM_M68K_OP_IMM_L:
        case CDISASM_M68K_OP_QUICK:
        case CDISASM_M68K_OP_SQ8:
        case CDISASM_M68K_OP_BITIMM:
            out->mode = EA_IMMEDIATE;
            out->value = (uint32_t)op->imm;
            return 1;
        case CDISASM_M68K_OP_PREDEC: mode = CDISASM_M68K_EA_PREDEC; break;
        case CDISASM_M68K_OP_POSTINC: mode = CDISASM_M68K_EA_POSTINC; break;
        case CDISASM_M68K_OP_DISP: mode = CDISASM_M68K_EA_DISP; break;
        case CDISASM_M68K_OP_IND: mode = CDISASM_M68K_EA_IND; break;
        case CDISASM_M68K_OP_EA: break;
        default: return 0;
    }
    switch (mode) {
        case CDISASM_M68K_EA_DN: out->mode = EA_D; break;
        case CDISASM_M68K_EA_AN: out->mode = EA_A; break;
        case CDISASM_M68K_EA_IND: out->mode = EA_INDIRECT; break;
        case CDISASM_M68K_EA_POSTINC: out->mode = EA_POSTINC; break;
        case CDISASM_M68K_EA_PREDEC: out->mode = EA_PREDEC; break;
        case CDISASM_M68K_EA_DISP:
            out->mode = EA_DISPLACEMENT;
            out->value = (uint32_t)op->disp;
            break;
        case CDISASM_M68K_EA_INDEX:
        case CDISASM_M68K_EA_PC_INDEX:
            out->mode = mode == CDISASM_M68K_EA_INDEX ? EA_INDEX : EA_PC_INDEX;
            out->value = (uint32_t)op->disp;
            if (out->mode == EA_PC_INDEX) out->value += (uint32_t)op->ext_address - pc;
            out->index = (uint8_t)(op->reg2 | (op->index_size == 2 ? 16u : 0u));
            out->scale = op->scale;
            break;
        case CDISASM_M68K_EA_ABS_W:
        case CDISASM_M68K_EA_ABS_L:
        case CDISASM_M68K_EA_PC_DISP:
            out->mode = EA_ABSOLUTE;
            out->value = mode == CDISASM_M68K_EA_ABS_W ? sext((uint32_t)op->imm, 2) : (uint32_t)op->imm;
            break;
        case CDISASM_M68K_EA_IMM:
            out->mode = EA_IMMEDIATE;
            out->value = (uint32_t)op->imm;
            break;
        default: return 0;
    }
    return 1;
}

static int simple_operand(fast_operand op)
{
    return op.mode <= EA_INDIRECT || op.mode == EA_DISPLACEMENT || op.mode == EA_ABSOLUTE;
}

/* A bit for each NZVC combination that satisfies the condition. */
static const uint16_t condition_mask[16] = {
    0xffff, 0x0000, 0x0505, 0xfafa, 0x5555, 0xaaaa, 0x0f0f, 0xf0f0,
    0x3333, 0xcccc, 0x00ff, 0xff00, 0xcc33, 0x33cc, 0x0c03, 0xf3fc
};

static int translate(fast_entry *out, const cdisasm_m68k_instruction *ins, uint8_t operation)
{
    const cdisasm_m68k_operand *ops = ins->operand;
    unsigned opcode = ins->opcode;
    uint8_t size = ins->size == 'b' ? 1u : ins->size == 'w' ? 2u : 4u;
    unsigned dst_index = 1;
    uint8_t action, access;
    out->target = (uint32_t)ins->branch_target;
    out->src_size = out->dst_size = size;
    if (ins->flags & CDISASM_M68K_FLAG_PRIVILEGED) return 0;
    if ((opcode & 0xf000u) == 0x6000u) {
        out->operation = F_BRANCH;
        out->parameter = (uint8_t)((opcode >> 8) & 15u);
        out->src.value = condition_mask[out->parameter];
        return 1;
    }
    if ((opcode & 0xf0f8u) == 0x50c8u) {
        out->operation = F_DBCC;
        out->parameter = (uint8_t)((opcode >> 8) & 15u);
        out->src.value = condition_mask[out->parameter];
        out->dst.reg = (uint8_t)(opcode & 7u);
        return 1;
    }
    if ((opcode & 0xf0c0u) == 0x50c0u) {
        action = F_SCC;
        access = WRITE_DST;
        dst_index = 0;
        out->dst_size = 1;
        out->src.value = condition_mask[(opcode >> 8) & 15u];
    } else if ((opcode & 0xf000u) == 0xe000u) {
        action = F_SHIFT;
        access = READ_DST | WRITE_DST;
        if (ins->operand_count == 1) {
            dst_index = 0;
            out->dst_size = 2;
            out->parameter = (uint8_t)((opcode >> 9) & 3u);
        } else {
            access |= READ_SRC;
            out->src_size = 4;
            out->parameter = (uint8_t)((opcode >> 3) & 3u);
        }
        out->parameter |= opcode & 0x0100u ? 4u : 0u;
    } else {
        access = READ_SRC | READ_DST | WRITE_DST;
        switch (operation) {
            case OP_nop: action = F_NOP; access = 0; break;
            case OP_move:
                action = ops[1].type == CDISASM_M68K_OP_CCR ? F_MOVE_CCR : F_MOVE;
                access = action == F_MOVE_CCR ? READ_SRC : READ_SRC | WRITE_DST;
                break;
            case OP_movea: action = F_MOVEA; access = READ_SRC | WRITE_DST; break;
            case OP_moveq: action = F_MOVEQ; access = READ_SRC | WRITE_DST; break;
            case OP_exg: action = F_EXG; break;
            case OP_swap: action = F_SWAP; out->dst_size = 4; break;
            case OP_ext: action = F_EXT; break;
            case OP_add: case OP_addi: case OP_addq: action = F_ADD; break;
            case OP_sub: case OP_subi: case OP_subq: action = F_SUB; break;
            case OP_cmp: case OP_cmpi: case OP_cmpm: action = F_CMP; access &= ~WRITE_DST; break;
            case OP_addx: action = F_ADDX; break;
            case OP_subx: action = F_SUBX; break;
            case OP_adda: action = F_ADDA; out->dst_size = 4; break;
            case OP_suba: action = F_SUBA; out->dst_size = 4; break;
            case OP_cmpa: action = F_CMPA; out->dst_size = 4; access &= ~WRITE_DST; break;
            case OP_and: case OP_andi: action = F_AND; break;
            case OP_or: case OP_ori: action = F_OR; break;
            case OP_eor: case OP_eori: action = F_EOR; break;
            case OP_clr: action = F_CLR; break;
            case OP_tst: action = F_TST; break;
            case OP_tas: action = F_TAS; break;
            case OP_not: action = F_NOT; break;
            case OP_neg: action = F_NEG; break;
            case OP_negx: action = F_NEGX; break;
            case OP_btst: action = F_BTST; out->src_size = 4; access &= ~WRITE_DST; break;
            case OP_bchg: action = F_BCHG; out->src_size = 4; break;
            case OP_bclr: action = F_BCLR; out->src_size = 4; break;
            case OP_bset: action = F_BSET; out->src_size = 4; break;
            case OP_mulu: action = F_MULU; out->src_size = 2; out->dst_size = 4; break;
            case OP_muls: action = F_MULS; out->src_size = 2; out->dst_size = 4; break;
            case OP_lea: action = F_LEA; access = ADDRESS_SRC | WRITE_DST; out->dst_size = 4; break;
            case OP_pea: action = F_PEA; access = ADDRESS_SRC; break;
            case OP_jmp: action = F_JMP; access = ADDRESS_SRC; break;
            case OP_jsr: action = F_JSR; access = ADDRESS_SRC; break;
            case OP_rts: action = F_RTS; access = 0; break;
            case OP_link:
                action = F_LINK;
                access = 0;
                out->parameter = ops[0].reg;
                out->target = (uint32_t)ops[1].imm;
                break;
            case OP_unlk: action = F_UNLK; access = 0; out->parameter = ops[0].reg; break;
            case OP_movem: {
                unsigned from_memory = ops[0].type == CDISASM_M68K_OP_EA;
                out->operation = from_memory ? F_MOVEM_LOAD : F_MOVEM_STORE;
                out->target = ops[from_memory].value;
                for (uint32_t list = out->target; list; list &= list - 1u)
                    out->bus_words = (uint8_t)(out->bus_words + size / 2u);
                return translate_operand(&out->src, &ops[!from_memory], out->pc);
            }
            default: return 0;
        }
        if (action == F_SWAP || action == F_EXT || (action >= F_CLR && action <= F_NEGX)) {
            dst_index = 0;
            access = action == F_TST ? READ_DST : READ_DST | WRITE_DST;
        }
    }
    if ((access & (READ_SRC | ADDRESS_SRC)) && !translate_operand(&out->src, &ops[0], out->pc)) return 0;
    if ((access & (READ_DST | WRITE_DST)) && !translate_operand(&out->dst, &ops[dst_index], out->pc)) return 0;
    if ((action == F_ADD || action == F_SUB) && out->dst.mode == EA_A) out->dst_size = 4;
    if (out->src.mode >= EA_INDIRECT && (access & READ_SRC)) out->bus_words = out->src_size == 4 ? 2 : 1;
    if (out->dst.mode >= EA_INDIRECT) {
        unsigned accesses = (unsigned)!!(access & READ_DST) + (unsigned)!!(access & WRITE_DST);
        out->bus_words = (uint8_t)(out->bus_words + accesses * (out->dst_size == 4 ? 2u : 1u));
    }
    if (out->src.mode == EA_D && out->dst.mode == EA_D && size == 4) {
        if (action == F_MOVE) action = F_MOVE_L_REG;
        else if (action == F_ADD) action = F_ADD_L_REG;
        else if (action == F_SUB) action = F_SUB_L_REG;
        else if (action == F_CMP) action = F_CMP_L_REG;
    }
    if (simple_operand(out->src) && simple_operand(out->dst)) {
        if (action == F_MOVE || action == F_MOVEA) {
            out->parameter = action;
            action = out->src.mode == EA_D && out->dst.mode >= EA_INDIRECT ? F_MOVE_STORE : F_MOVE_SIMPLE;
        } else if ((action == F_ADD || action == F_SUB) && out->dst.mode == EA_A && out->src.mode == EA_IMMEDIATE) {
            out->parameter = action;
            action = F_QUICK_ADDRESS;
        } else if ((action == F_ADD || action == F_SUB) && out->dst.mode == EA_D &&
                   out->src.mode == EA_IMMEDIATE && size == 4) {
            out->parameter = action;
            action = F_ALU_IMM_LONG;
        } else if (out->dst.mode != EA_A &&
                   (action == F_ADD || action == F_SUB || action == F_CMP || action == F_ADDX || action == F_SUBX ||
                    action == F_AND || action == F_OR || action == F_EOR)) {
            out->parameter = action;
            action = out->dst.mode == EA_D && (out->src.mode == EA_D || out->src.mode == EA_IMMEDIATE) ? F_ALU_REG : F_ALU_SIMPLE;
        } else if (action == F_TST) action = F_TST_SIMPLE;
        else if (action == F_SHIFT && out->dst.mode == EA_D && (access & READ_SRC))
            action = out->src.mode == EA_IMMEDIATE && out->src.value == 1 ? F_SHIFT_ONE : F_SHIFT_DATA;
    }
    out->operation = action;
    out->access = access;
    return 1;
}

static int translate_at(fast_entry *entry, const uint8_t *code, size_t available, uint32_t pc)
{
    cdisasm_m68k_instruction ins = {0};
    fast_entry translated = {0};
    uint8_t near_end[CDISASM_M68K_MAX_LENGTH];
    const uint8_t *input = code;
    uint8_t operation;
    if ((code[0] & 0xf0u) == 0xa0u || (code[0] & 0xf0u) == 0xf0u ||
        (code[0] == 0x4eu && (code[1] & 0xf0u) == 0x40u)) return 0;
    if (available < sizeof(near_end)) {
        memset(near_end, 0, sizeof(near_end));
        memcpy(near_end, code, available);
        input = near_end;
    }
    if (available > CDISASM_M68K_MAX_LENGTH) available = CDISASM_M68K_MAX_LENGTH;
    if (!cdisasm_m68k_decode(CDISASM_M68K_CPU_68000, 0, input, available, pc, NULL, &ins) ||
        ins.length < 2 || ins.length > 2 + sizeof(entry->tail)) return 0;
    operation = xxemul_m68k_operation(ins.name_id);
    translated.pc = pc;
    if (!translate(&translated, &ins, operation)) translated.operation = F_FALLBACK;
    translated.length = (uint8_t)ins.length;
#if XXEMUL_ENABLE_ATARIST
    uint8_t internal = xxemul_m68k_internal_cycles(&ins, operation);
    translated.timing = (uint8_t)((internal & M68K_LEAD) | ((internal & ~M68K_LEAD) + 2u * ins.length));
#endif
    memcpy(&translated.opcode_bytes, code, 2);
    memcpy(translated.tail, code + 2, ins.length - 2u);
    *entry = translated;
    return 1;
}

static XXEMUL_ALWAYS_INLINE uint8_t *data_at(const fast_memory *memory, uint32_t address, unsigned size, unsigned span)
{
    uint32_t offset = (address & memory->mask) - memory->base;
    if ((size > 1 && (address & 1u)) || offset < memory->data_minimum ||
        (uint64_t)offset + span > memory->size) return NULL;
    return memory->ram + offset;
}

static XXEMUL_ALWAYS_INLINE uint8_t *simple_address(const xxemul_m68k_state *r, const fast_memory *memory,
                                      fast_operand op, unsigned size)
{
    uint32_t address = op.value;
    if (op.mode != EA_ABSOLUTE) address += r->a[op.reg];
    return data_at(memory, address, size, size);
}

static XXEMUL_ALWAYS_INLINE uint32_t read_be(const uint8_t *p, unsigned size)
{
    if (size == 1) return *p;
    uint32_t value = ((uint32_t)p[0] << 8) | p[1];
    if (size == 4) value = (value << 16) | ((uint32_t)p[2] << 8) | p[3];
    return value;
}

static XXEMUL_ALWAYS_INLINE void write_be(uint8_t *p, unsigned size, uint32_t value)
{
    if (size == 4) {
        *p++ = (uint8_t)(value >> 24);
        *p++ = (uint8_t)(value >> 16);
    }
    if (size != 1) *p++ = (uint8_t)(value >> 8);
    *p = (uint8_t)value;
}

static inline uint32_t address_register(const xxemul_m68k_state *r, unsigned reg, fast_reference prior)
{
    return reg == prior.reg ? prior.update : r->a[reg];
}

/* Decode the address with any earlier update in this instruction visible.
 * The reference is committed only after both operands have been checked. */
static inline uint32_t effective_address(const xxemul_m68k_state *r, fast_operand op, unsigned size,
                                         uint32_t pc, fast_reference prior, fast_reference *ref)
{
    uint32_t base, index;
    unsigned reg;
    switch (op.mode) {
        case EA_INDIRECT: return address_register(r, op.reg, prior);
        case EA_POSTINC:
        case EA_PREDEC:
            base = address_register(r, op.reg, prior);
            reg = size == 1 && op.reg == 7 ? 2u : size;
            ref->reg = op.reg;
            if (op.mode == EA_PREDEC) {
                ref->update = base - reg;
                return ref->update;
            }
            ref->update = base + reg;
            return base;
        case EA_DISPLACEMENT: return address_register(r, op.reg, prior) + op.value;
        case EA_INDEX:
        case EA_PC_INDEX:
            reg = op.index & 15u;
            index = reg < 8 ? r->d[reg] : address_register(r, reg - 8u, prior);
            if (op.index & 16u) index = sext(index, 2);
            base = op.mode == EA_PC_INDEX ? pc : address_register(r, op.reg, prior);
            return base + op.value + index * op.scale;
        default: return op.value;
    }
}

static inline int prepare(const xxemul_m68k_state *r, const fast_memory *memory, fast_operand op, unsigned size,
                          uint32_t pc, fast_reference prior, fast_reference *ref)
{
    if (op.mode < EA_INDIRECT) return 1;
    ref->memory = data_at(memory, effective_address(r, op, size, pc, prior, ref), size, size);
    return ref->memory != NULL;
}

static inline uint32_t read_operand(const xxemul_m68k_state *r, fast_operand op, unsigned size,
                                    fast_reference prior, fast_reference ref)
{
    if (op.mode == EA_D) return r->d[op.reg] & mask_for(size);
    if (op.mode == EA_A) return address_register(r, op.reg, prior) & mask_for(size);
    if (op.mode == EA_IMMEDIATE) return op.value & mask_for(size);
    return read_be(ref.memory, size);
}

static inline void write_data_register(xxemul_m68k_state *r, unsigned reg, unsigned size, uint32_t value)
{
    uint32_t mask = mask_for(size);
    r->d[reg] = (r->d[reg] & ~mask) | (value & mask);
}

static inline void write_operand(xxemul_m68k_state *r, fast_operand op, unsigned size,
                                 fast_reference ref, uint32_t value)
{
    if (op.mode == EA_D) {
        write_data_register(r, op.reg, size, value);
    } else if (op.mode == EA_A) {
        r->a[op.reg] = size == 2 ? sext(value, 2) : value;
    } else {
        write_be(ref.memory, size, value);
    }
}

static XXEMUL_ALWAYS_INLINE int read_simple(const xxemul_m68k_state *r, const fast_memory *memory,
                              fast_operand op, unsigned size, uint32_t *value)
{
    switch (op.mode) {
        case EA_D: *value = r->d[op.reg] & mask_for(size); return 1;
        case EA_A: *value = r->a[op.reg] & mask_for(size); return 1;
        case EA_IMMEDIATE: *value = op.value & mask_for(size); return 1;
        default: {
            const uint8_t *p = simple_address(r, memory, op, size);
            if (!p) return 0;
            *value = read_be(p, size);
            return 1;
        }
    }
}

static inline int fast_condition(uint16_t sr, uint32_t mask)
{
    return (mask >> (sr & 15u)) & 1u;
}

static XXEMUL_ALWAYS_INLINE uint32_t simple_alu(uint16_t *sr, unsigned op, unsigned size, uint32_t a, uint32_t b)
{
    if (op == F_AND || op == F_OR || op == F_EOR) {
        uint32_t value = op == F_AND ? b & a : op == F_OR ? b | a : b ^ a;
        logic_flags(sr, value, size);
        return value;
    }
    return arithmetic(sr, b, a, size, op != F_ADD && op != F_ADDX, op == F_ADDX || op == F_SUBX, op == F_CMP);
}

static XXEMUL_ALWAYS_INLINE uint32_t shift_one(uint16_t *sr, uint32_t value, unsigned size, unsigned type, int left)
{
    uint32_t mask = mask_for(size), sign = UINT32_C(1) << (size * 8u - 1u);
    value &= mask;
    unsigned carry = left ? !!(value & sign) : value & 1u;
    unsigned insert = type == 2 ? !!(*sr & X) : type == 3 ? carry : 0;
    uint32_t result = left ? ((value << 1) & mask) | insert : (value >> 1) | (insert ? sign : 0);
    if (type == 0 && !left) result |= value & sign;
    logic_flags(sr, result, size);
    if (carry) *sr |= C;
    if (type == 0 && left && ((value ^ result) & sign)) *sr |= V;
    if (type != 3) *sr = (uint16_t)((*sr & ~X) | (carry ? X : 0));
    return result;
}

static inline int same_extensions(const fast_entry *ins, const uint8_t *p)
{
    uint16_t a, b;
    if (ins->length == 2) return 1;
    if (ins->length != 4) return !memcmp(ins->tail, p, ins->length - 2u);
    memcpy(&a, ins->tail, 2);
    memcpy(&b, p, 2);
    return a == b;
}

static XXEMUL_ALWAYS_INLINE int advance_clock(fast_timing *t)
{
#if XXEMUL_ENABLE_ATARIST
    if (t->atari) {
        uint32_t part = t->part;
        uint64_t end = atari_processor_clock(t->clock, t->extra, t->lead, t->words, t->speed, &part);
        /* Equality also goes through the interpreter, which delivers the event
         * after the instruction has completed and before accepting interrupts. */
        if (end >= t->event) return 0;
        t->clock = end;
        t->part = part;
    }
#else
    (void)t;
#endif
    return 1;
}

static int movem(xxemul_m68k_state *r, const fast_memory *memory, const fast_entry *ins, fast_timing *t)
{
    fast_reference none = {NULL, 0, 8}, ignored = none;
    unsigned size = ins->src_size, span = ins->bus_words * 2u;
    uint32_t address = effective_address(r, ins->src, size, ins->pc, none, &ignored);
    int predec = ins->src.mode == EA_PREDEC;
    if (span == 0) return advance_clock(t);
    if (predec) address -= span - size; /* effective_address already subtracted one operand */
    uint8_t *p = data_at(memory, address, size, span);
    if (!p || !advance_clock(t)) return 0;
    for (unsigned i = 0, offset = 0; i < 16; ++i) {
        unsigned reg = predec ? 15u - i : i;
        if (!(ins->target & (UINT32_C(1) << reg))) continue;
        uint32_t *value = reg < 8 ? &r->d[reg] : &r->a[reg - 8u];
        uint8_t *element = p + (predec ? span - size - offset : offset);
        if (ins->operation == F_MOVEM_LOAD) *value = sext(read_be(element, size), size);
        else write_be(element, size, *value);
        offset += size;
    }
    if (predec) r->a[ins->src.reg] = address;
    else if (ins->src.mode == EA_POSTINC) r->a[ins->src.reg] = address + span;
    return 1;
}

static int execute_other(xxemul_m68k_state *r, const fast_memory *memory, const fast_entry *ins,
                         fast_timing *timing, uint32_t *next, uint16_t *sr)
{
    fast_reference none = {NULL, 0, 8}, src = none, dst = none;
    unsigned access = ins->access, size = ins->dst_size, action = ins->operation;
    uint32_t a = 0, b = 0, value = 0, stack_address = 0;
    uint8_t *stack = NULL;
    uint16_t flags = *sr;
    if (action == F_MOVEM_LOAD || action == F_MOVEM_STORE) return movem(r, memory, ins, timing);
    if (access & ADDRESS_SRC) a = effective_address(r, ins->src, 4, ins->pc, none, &src);
    if (access & READ_SRC) {
        if (!prepare(r, memory, ins->src, ins->src_size, ins->pc, none, &src)) return 0;
        a = read_operand(r, ins->src, ins->src_size, none, src);
    }
    if (access & (READ_DST | WRITE_DST)) {
        if (!prepare(r, memory, ins->dst, size, ins->pc, src, &dst)) return 0;
        if (access & READ_DST) b = read_operand(r, ins->dst, size, src, dst);
    }
    switch (action) {
        case F_MOVE_CCR: flags = (uint16_t)((flags & ~31u) | (a & 31u)); break;
        case F_LEA: value = a; break;
        case F_SWAP:
            value = (b << 16) | (b >> 16);
            logic_flags(&flags, value, size);
            break;
        case F_EXT:
            value = sext(b, size == 2 ? 1u : 2u);
            logic_flags(&flags, value, size);
            break;
        case F_ADD: case F_SUB:
            if (ins->dst.mode == EA_A) value = action == F_ADD ? b + a : b - a;
            else value = arithmetic(&flags, b, a, size, action == F_SUB, 0, 0);
            break;
        case F_CMP: (void)arithmetic(&flags, b, a, size, 1, 0, 1); break;
        case F_ADDX: case F_SUBX: value = arithmetic(&flags, b, a, size, action == F_SUBX, 1, 0); break;
        case F_ADDA: case F_SUBA: case F_CMPA:
            a = sext(a, ins->src_size);
            if (action == F_CMPA) (void)arithmetic(&flags, b, a, 4, 1, 0, 1);
            else value = action == F_ADDA ? b + a : b - a;
            break;
        case F_AND: case F_OR: case F_EOR:
            value = action == F_AND ? b & a : action == F_OR ? b | a : b ^ a;
            logic_flags(&flags, value, size);
            break;
        case F_CLR: case F_TST: case F_TAS: case F_NOT:
            value = action == F_CLR ? 0 : action == F_NOT ? ~b : b;
            logic_flags(&flags, value, size);
            if (action == F_TAS) value |= 128u;
            break;
        case F_NEG: case F_NEGX: value = arithmetic(&flags, 0, b, size, 1, action == F_NEGX, 0); break;
        case F_BTST: case F_BCHG: case F_BCLR: case F_BSET:
            if (size == 4 && (a & 16u) && action != F_BTST) timing->extra += 2;
            a = UINT32_C(1) << (a % (size == 4 ? 32u : 8u));
            flags = (uint16_t)((flags & ~XXEMUL_M68K_SR_Z) | (b & a ? 0 : XXEMUL_M68K_SR_Z));
            value = action == F_BCHG ? b ^ a : action == F_BCLR ? b & ~a : b | a;
            break;
        case F_SHIFT:
            if (access & READ_SRC) {
                a &= 63u;
                timing->extra += 2u * a + (size == 4 ? 4u : 2u);
            } else a = 1;
            value = shift_value(&flags, b, size, a, ins->parameter & 3u, !!(ins->parameter & 4u));
            break;
        case F_MULU: case F_MULS: {
            uint32_t bits = action == F_MULU ? a : (a ^ (a << 1)) & 0xffffu;
            timing->extra += 34;
            for (; bits; bits &= bits - 1u) timing->extra += 2;
            value = action == F_MULU ? a * (b & 0xffffu) :
                    (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b);
            logic_flags(&flags, value, 4);
            break;
        }
        case F_SCC:
            value = fast_condition(flags, ins->src.value) ? 255u : 0u;
            if (value && ins->dst.mode == EA_D) timing->extra += 2;
            break;
        case F_UNLK:
            stack_address = r->a[ins->parameter];
            stack = data_at(memory, stack_address, 4, 4);
            if (!stack) return 0;
            timing->words += 2;
            value = read_be(stack, 4);
            break;
        case F_JMP: *next = a; break;
        case F_PEA: case F_JSR: case F_LINK:
            stack_address = r->a[7] - 4u;
            stack = data_at(memory, stack_address, 4, 4);
            if (!stack) return 0;
            timing->words += 2;
            if (action == F_JSR) {
                value = *next;
                *next = a;
            } else value = action == F_LINK ? r->a[ins->parameter] : a;
            break;
        default: return 0;
    }
    if ((*next & 1u) || !advance_clock(timing)) return 0;
    if (src.reg < 8) r->a[src.reg] = src.update;
    if (dst.reg < 8) r->a[dst.reg] = dst.update;
    if (access & WRITE_DST) write_operand(r, ins->dst, size, dst, value);
    if (stack) {
        if (action == F_UNLK) {
            r->a[7] = stack_address + 4u;
            r->a[ins->parameter] = value;
        } else {
            write_be(stack, 4, value);
            r->a[7] = stack_address;
            if (action == F_LINK) {
                r->a[ins->parameter] = stack_address;
                r->a[7] += ins->target;
            }
        }
    }
    *sr = flags;
    return 1;
}

uint64_t xxemul_m68k_run_fast(xxemul *e, uint64_t limit)
{
    fast_memory memory;
    fast_timing timing = {0};
    xxemul_m68k_state *r = &e->m68k;
    uint32_t pc = r->pc, last_extra = 0, last_lead = 0, last_words = 0;
    uint16_t sr = r->sr;
    uint64_t done = 0;
    if (!limit || e->arch != XXEMUL_ARCH_M68K || e->cpu_id != CDISASM_M68K_CPU_68000 ||
        (pc & 1u) || e->halted || e->in_step || (sr & XXEMUL_M68K_SR_T) || e->memory_hook || e->debug_traps ||
        e->elf_primary || e->windows || e->linux_process || e->os2 || e->win16 || e->darwin || e->dos_mode ||
        e->dos_hlt_waiting) return 0;
    if (!e->step_trace) xxemul_step_trace_init(e);
    if (e->step_trace > 0) return 0;
    memory.ram = e->region_data;
    memory.mask = UINT32_MAX;
    memory.data_minimum = 0;
    if (e->region_address > UINT32_MAX || !memory.ram) return 0;
    memory.base = (uint32_t)e->region_address;
    memory.size = e->region_size;
    if (memory.size > UINT64_C(0x100000000) - memory.base)
        memory.size = (size_t)(UINT64_C(0x100000000) - memory.base);
#if XXEMUL_ENABLE_ATARIST
    xxemul_atari *at = e->atari;
    if (at) {
        if (at->exit_code >= 0 || at->terminal != XXEMUL_STATUS_OK || at->h.stopped ||
            at->h.irq_level > ((sr >> 8) & 7u) || at->h.next_event <= at->h.clock) return 0;
        timing.atari = 1;
        timing.clock = at->h.clock;
        timing.speed = at->h.speed;
        timing.part = at->h.clock_part;
        timing.event = at->h.next_event;
        memory.base = 0;
        memory.mask = UINT32_C(0xffffff);
        memory.data_minimum = sr & XXEMUL_M68K_SR_S ? 8u : 0x800u;
        if (memory.size > at->h.ram_size) memory.size = at->h.ram_size;
    }
#endif
#if XXEMUL_ENABLE_AMIGAOS
    if (!xxemul_amigaos_step_quiet(e->amigaos)) return 0;
#endif
    if (memory.size < 2) return 0;
    if (!e->m68k_fast_cache) {
        e->m68k_fast_cache = xx_mem_calloc(FAST_SLOTS, sizeof(fast_entry));
        if (!e->m68k_fast_cache) return 0;
    }
    const uint32_t code_mask = memory.mask, code_base = memory.base;
    const uint8_t *ram = memory.ram;
    const size_t code_size = memory.size;
    fast_entry *cache = e->m68k_fast_cache;
    while (done < limit) {
        uint32_t offset = (pc & code_mask) - code_base;
        fast_entry *ins = &cache[(pc >> 1) & (FAST_SLOTS - 1u)];
        const uint8_t *code;
        uint16_t word;
        uint32_t next;
        size_t available;
        if (offset > code_size - 2) break;
        available = code_size - offset;
        code = ram + offset;
        memcpy(&word, code, 2);
        /* A store can change any instruction, including its extension words. */
        if (!ins->length || ins->pc != pc || ins->opcode_bytes != word || ins->length > available ||
            !same_extensions(ins, code + 2)) {
            if (!translate_at(ins, code, available, pc)) break;
        }
        next = pc + ins->length;
        timing.words = ins->bus_words;
        timing.extra = timing.atari ? ins->timing & ~M68K_LEAD : 0u;
        timing.lead = timing.atari ? (ins->timing >> 6) & 2u : 0u;
        switch (ins->operation) {
            case F_FALLBACK: goto finish;
            case F_NOP:
                if (!advance_clock(&timing)) goto finish;
                break;
            case F_MOVE: case F_MOVEA: {
                fast_reference none = {NULL, 0, 8}, src = none, dst = none;
                if (!prepare(r, &memory, ins->src, ins->src_size, pc, none, &src) ||
                    !prepare(r, &memory, ins->dst, ins->dst_size, pc, src, &dst) ||
                    !advance_clock(&timing)) goto finish;
                uint32_t value = read_operand(r, ins->src, ins->src_size, none, src);
                if (src.reg < 8) r->a[src.reg] = src.update;
                if (dst.reg < 8) r->a[dst.reg] = dst.update;
                write_operand(r, ins->dst, ins->dst_size, dst, value);
                if (ins->operation == F_MOVE) logic_flags(&sr, value, ins->dst_size);
                break;
            }
            case F_MOVE_SIMPLE: {
                uint32_t value;
                unsigned size = ins->dst_size;
                uint8_t *p = NULL;
                if (!read_simple(r, &memory, ins->src, ins->src_size, &value)) goto finish;
                if (ins->dst.mode >= EA_INDIRECT) {
                    p = simple_address(r, &memory, ins->dst, size);
                    if (!p) goto finish;
                }
                if (!advance_clock(&timing)) goto finish;
                if (p) write_be(p, size, value);
                else if (ins->dst.mode == EA_D) write_data_register(r, ins->dst.reg, size, value);
                else r->a[ins->dst.reg] = size == 2 ? sext(value, 2) : value;
                if (ins->parameter == F_MOVE) logic_flags(&sr, value, size);
                break;
            }
            case F_MOVE_STORE: {
                unsigned size = ins->dst_size;
                uint8_t *p = simple_address(r, &memory, ins->dst, size);
                if (!p || !advance_clock(&timing)) goto finish;
                uint32_t value = r->d[ins->src.reg];
                write_be(p, size, value);
                logic_flags(&sr, value, size);
                break;
            }
            case F_TST_SIMPLE: {
                uint32_t value;
                unsigned size = ins->dst_size;
                if (!read_simple(r, &memory, ins->dst, size, &value) || !advance_clock(&timing)) goto finish;
                logic_flags(&sr, value, size);
                break;
            }
            case F_QUICK_ADDRESS: {
                if (!advance_clock(&timing)) goto finish;
                uint32_t value = ins->src.value & mask_for(ins->src_size);
                if (ins->parameter == F_ADD) r->a[ins->dst.reg] += value;
                else r->a[ins->dst.reg] -= value;
                break;
            }
            case F_ALU_SIMPLE: {
                unsigned size = ins->dst_size, reg = ins->dst.reg, op = ins->parameter;
                uint32_t a, b, value;
                uint8_t *p = NULL;
                if (!read_simple(r, &memory, ins->src, ins->src_size, &a)) goto finish;
                if (ins->dst.mode == EA_D) b = r->d[reg];
                else {
                    p = simple_address(r, &memory, ins->dst, size);
                    if (!p) goto finish;
                    b = read_be(p, size);
                }
                if (!advance_clock(&timing)) goto finish;
                value = simple_alu(&sr, op, size, a, b);
                if (op != F_CMP) {
                    if (p) write_be(p, size, value);
                    else write_data_register(r, reg, size, value);
                }
                break;
            }
            case F_ALU_REG: {
                unsigned size = ins->dst_size, reg = ins->dst.reg, op = ins->parameter;
                uint32_t a = ins->src.mode == EA_D ? r->d[ins->src.reg] : ins->src.value;
                if (!advance_clock(&timing)) goto finish;
                uint32_t value = simple_alu(&sr, op, size, a, r->d[reg]);
                if (op != F_CMP) write_data_register(r, reg, size, value);
                break;
            }
            case F_ALU_IMM_LONG: {
                unsigned reg = ins->dst.reg;
                if (!advance_clock(&timing)) goto finish;
                r->d[reg] = arithmetic(&sr, r->d[reg], ins->src.value, 4, ins->parameter == F_SUB, 0, 0);
                break;
            }
            case F_SHIFT_ONE: {
                unsigned size = ins->dst_size, reg = ins->dst.reg;
                timing.extra += size == 4 ? 6u : 4u;
                if (!advance_clock(&timing)) goto finish;
                uint32_t value = shift_one(&sr, r->d[reg], size, ins->parameter & 3u, !!(ins->parameter & 4u));
                write_data_register(r, reg, size, value);
                break;
            }
            case F_SHIFT_DATA: {
                unsigned size = ins->dst_size, reg = ins->dst.reg;
                unsigned count = (ins->src.mode == EA_IMMEDIATE ? ins->src.value : r->d[ins->src.reg]) & 63u;
                unsigned type = ins->parameter & 3u;
                int left = !!(ins->parameter & 4u);
                timing.extra += 2u * count + (size == 4 ? 4u : 2u);
                if (!advance_clock(&timing)) goto finish;
                uint32_t value = shift_value(&sr, r->d[reg], size, count, type, left);
                write_data_register(r, reg, size, value);
                break;
            }
            case F_MOVEQ: case F_MOVE_L_REG: {
                uint32_t value = ins->operation == F_MOVEQ ? ins->src.value : r->d[ins->src.reg];
                if (!advance_clock(&timing)) goto finish;
                r->d[ins->dst.reg] = value;
                logic_flags(&sr, value, 4);
                break;
            }
            case F_ADD_L_REG: case F_SUB_L_REG: case F_CMP_L_REG: {
                unsigned op = ins->operation, reg = ins->dst.reg;
                if (!advance_clock(&timing)) goto finish;
                uint32_t value = arithmetic(&sr, r->d[reg], r->d[ins->src.reg], 4, op != F_ADD_L_REG, 0, op == F_CMP_L_REG);
                if (op != F_CMP_L_REG) r->d[reg] = value;
                break;
            }
            case F_BRANCH:
                if (ins->parameter == 1) {
                    uint8_t *p = data_at(&memory, r->a[7] - 4u, 4, 4);
                    if (!p || (ins->target & 1u)) goto finish;
                    timing.words = 2;
                    timing.lead = 2;
                    timing.extra += ins->length == 2 ? 6u : 2u;
                    if (!advance_clock(&timing)) goto finish;
                    write_be(p, 4, next);
                    r->a[7] -= 4;
                    next = ins->target;
                } else {
                    if (fast_condition(sr, ins->src.value)) {
                        next = ins->target;
                        timing.lead = 2;
                        timing.extra += ins->length == 2 ? 6u : 2u;
                    } else timing.extra += 4;
                    if ((next & 1u) || !advance_clock(&timing)) goto finish;
                }
                break;
            case F_DBCC: {
                unsigned reg = ins->dst.reg;
                uint32_t value = r->d[reg], low = (value - 1u) & 0xffffu;
                int decrement = !fast_condition(sr, ins->src.value);
                if (decrement) {
                    if (low != 0xffffu) next = ins->target;
                    timing.lead = 2;
                    timing.extra += low != 0xffffu ? 2u : 6u;
                } else timing.extra += 4;
                if ((next & 1u) || !advance_clock(&timing)) goto finish;
                if (decrement) r->d[reg] = (value & 0xffff0000u) | low;
                break;
            }
            case F_RTS: {
                const uint8_t *p = data_at(&memory, r->a[7], 4, 4);
                if (!p) goto finish;
                next = read_be(p, 4);
                timing.words = 2;
                if ((next & 1u) || !advance_clock(&timing)) goto finish;
                r->a[7] += 4;
                break;
            }
            case F_EXG: {
                uint32_t *a = ins->src.mode == EA_D ? &r->d[ins->src.reg] : &r->a[ins->src.reg];
                uint32_t *b = ins->dst.mode == EA_D ? &r->d[ins->dst.reg] : &r->a[ins->dst.reg];
                if (!advance_clock(&timing)) goto finish;
                uint32_t value = *a;
                *a = *b;
                *b = value;
                break;
            }
            default:
                if (!execute_other(r, &memory, ins, &timing, &next, &sr)) goto finish;
                break;
        }
        pc = next;
        last_extra = timing.extra;
        last_lead = timing.lead;
        last_words = timing.words;
        ++done;
    }
finish:
    if (done) {
        r->pc = pc;
        r->sr = sr;
        if (sr & XXEMUL_M68K_SR_S) r->ssp = r->a[7];
        else r->usp = r->a[7];
        e->m68k_extra_cycles = last_extra;
        e->m68k_lead_cycles = last_lead;
        e->m68k_exception_vector = 0;
        e->m68k_bus_error = 0;
        e->fault_address_valid = 0;
        e->windows_native_policy_locked = 1;
        e->x86_rep_partial = 0;
        e->x86_fetching = 0;
#if XXEMUL_ENABLE_ATARIST
        if (at) {
            at->h.clock = timing.clock;
            at->h.clock_part = timing.part;
            at->h.bus_words = last_words;
            at->waiting = 0;
        }
#else
        (void)last_words;
#endif
    }
    return done;
}
