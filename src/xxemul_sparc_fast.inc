/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

#include "xxemul_risc_block.h"
#if XXEMUL_ENABLE_ELF
#include "xxemul_ppc_riscv_memory.inc"
#endif

enum sp_fast_kind {
    SP_FAST_ADD, SP_FAST_AND, SP_FAST_OR, SP_FAST_XOR,
    SP_FAST_SUB, SP_FAST_ANDN, SP_FAST_ORN, SP_FAST_XNOR,
    SP_FAST_ADDC, SP_FAST_UMUL, SP_FAST_SMUL, SP_FAST_MULX, SP_FAST_SUBC,
    SP_FAST_UDIVX, SP_FAST_UDIV, SP_FAST_SDIV, SP_FAST_SDIVX,
    SP_FAST_SLL, SP_FAST_SRL, SP_FAST_SRA,
    SP_FAST_SETHI, SP_FAST_NOP, SP_FAST_READ_Y, SP_FAST_READ_CCR, SP_FAST_READ_PC,
    SP_FAST_WRITE_Y, SP_FAST_WRITE_CCR, SP_FAST_POPC,
    SP_FAST_MOV_CC, SP_FAST_MOV_FCC, SP_FAST_MOV_R, SP_FAST_FLOAT_ONE, SP_FAST_FLOAT_TWO,
    SP_FAST_LOAD, SP_FAST_LOAD_SIGNED, SP_FAST_LOAD_PAIR, SP_FAST_STORE, SP_FAST_STORE_PAIR,
    SP_FAST_LOAD_FLOAT, SP_FAST_LOAD_DOUBLE, SP_FAST_LOAD_FSR,
    SP_FAST_STORE_FLOAT, SP_FAST_STORE_DOUBLE, SP_FAST_STORE_FSR,
    SP_FAST_LDSTUB, SP_FAST_SWAP, SP_FAST_CAS,
    SP_FAST_FLUSH,
    SP_FAST_SAVE, SP_FAST_RESTORE,
    SP_FAST_JMPL, SP_FAST_RETURN, SP_FAST_CALL,
    SP_FAST_BRANCH_CC, SP_FAST_BRANCH_FCC, SP_FAST_BRANCH_R
};

enum {
    SP_FAST_SET_CC = 1u,
    SP_FAST_SHIFT_X = 2u,
    SP_FAST_ANNUL = 1u,
    SP_FAST_ALWAYS = 2u,
    SP_FAST_BLOCK_LENGTH = 16,
    SP_FAST_BLOCK_SLOTS = 1024
};

typedef struct {
    uint32_t immediate;
    uint16_t condition;
    uint8_t kind, rd, rs1, rs2, flags, size;
} sp_fast_op;

typedef struct {
    uint64_t pc;
    unsigned count;
    uint8_t bytes[SP_FAST_BLOCK_LENGTH * 4u];
    sp_fast_op op[SP_FAST_BLOCK_LENGTH];
} sp_fast_block;

typedef struct {
    uint64_t base;
    size_t size;
    uint8_t *flat;
#if XXEMUL_ENABLE_ELF
    xxemul_linux_integer_view linux_view;
#endif
} sp_fast_memory;

static inline uint32_t sp_fast_word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline uint64_t sp_fast_load(const uint8_t *p, unsigned size)
{
    switch (size) {
        case 1: return p[0];
        case 2: return (uint32_t)p[0] << 8 | p[1];
        case 4: return sp_fast_word(p);
        default: return (uint64_t)sp_fast_word(p) << 32 | sp_fast_word(p + 4);
    }
}

static inline void sp_fast_store_word(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static inline void sp_fast_store(uint8_t *p, unsigned size, uint64_t value)
{
    switch (size) {
        case 1: p[0] = (uint8_t)value; break;
        case 2: p[0] = (uint8_t)(value >> 8); p[1] = (uint8_t)value; break;
        case 4: sp_fast_store_word(p, (uint32_t)value); break;
        default: sp_fast_store_word(p, (uint32_t)(value >> 32)); sp_fast_store_word(p + 4, (uint32_t)value); break;
    }
}

static inline uint8_t *sp_fast_data(const sp_fast_memory *memory, uint64_t address, unsigned size, int write)
{
    const uint64_t offset = address - memory->base;
#if XXEMUL_ENABLE_ELF
    if (memory->linux_view.memory)
        return xxemul_linux_integer_data(&memory->linux_view, address, size, write);
#else
    (void)write;
#endif
    if (address < memory->base || offset >= memory->size || size > memory->size - offset) return NULL;
    return memory->flat + (size_t)offset;
}

/* A mask has one bit for each NZVC combination, or each FP relation. */
static void sp_fast_condition(sp_fast_op *op, unsigned condition, unsigned which)
{
    enum { N = 0xff00, Z = 0xf0f0, V = 0xcccc, C = 0xaaaa };
    static const uint16_t integer[16] = {
        0, Z, Z | (N ^ V), N ^ V, C | Z, C, N, V,
        0xffff, (uint16_t)~Z, (uint16_t)~(Z | (N ^ V)), (uint16_t)~(N ^ V),
        (uint16_t)~(C | Z), (uint16_t)~C, (uint16_t)~N, (uint16_t)~V
    };
    static const uint16_t floating[16] = {0, 14, 6, 10, 2, 12, 4, 8, 15, 1, 9, 5, 13, 3, 11, 7};
    op->condition = which >= 4 ? integer[condition] : floating[condition];
    op->size = (uint8_t)(which >= 4 ? (which == 4 ? 0u : 4u) : (which ? 30u + 2u * which : 10u));
}

static int sp_fast_decode(sp_fast_op *op, uint32_t w, int wide)
{
    const unsigned rd = w >> 25 & 31u, rs1 = w >> 14 & 31u, op3 = w >> 19 & 63u;
    const unsigned immediate = w >> 13 & 1u;
    if (!wide && !sp_v8_instruction(w)) return 0;
    *op = (sp_fast_op){immediate ? (uint32_t)sp_sext(w, 13) : 0u, 0, 0,
                       (uint8_t)rd, (uint8_t)rs1, (uint8_t)(immediate ? 0u : w & 31u), 0, 0};
    switch (w >> 30) {
        case 0: {
            const unsigned kind = w >> 22 & 7u, cond = rd & 15u;
            if (kind == 4) {
                op->kind = rd ? SP_FAST_SETHI : SP_FAST_NOP;
                op->immediate = (w & 0x3fffffu) << 10;
                return 1;
            }
            op->flags = (uint8_t)(w >> 29 & SP_FAST_ANNUL);
            if (kind == 3) {
                if ((rd & 8u) || !(cond & 3u)) return 0;
                op->kind = SP_FAST_BRANCH_R;
                op->condition = (uint16_t)cond;
                op->immediate = (uint32_t)(sp_sext((w >> 20 & 3u) << 14 | (w & 0x3fffu), 16) << 2);
                return 1;
            }
            if (kind != 1 && kind != 2 && kind != 5 && kind != 6) return 0;
            if (kind == 1 && (w & 0x100000u)) return 0;
            op->kind = kind < 4 ? SP_FAST_BRANCH_CC : SP_FAST_BRANCH_FCC;
            sp_fast_condition(op, cond, kind < 4 ? (kind == 1 && (w & 0x200000u) ? 6u : 4u)
                                                : (kind == 5 ? w >> 20 & 3u : 0u));
            op->immediate = (uint32_t)(sp_sext(w, (kind & 1u) ? 19u : 22u) << 2);
            if (cond == 8u) op->flags |= SP_FAST_ALWAYS;
            return 1;
        }
        case 1:
            op->kind = SP_FAST_CALL;
            op->immediate = w << 2;
            return 1;
        case 2: {
            const unsigned base = op3 & ~0x10u;
            if (op3 < 0x20 && base < 8u) {
                op->kind = (uint8_t)(SP_FAST_ADD + base);
                op->flags = op3 & 0x10u ? SP_FAST_SET_CC : 0;
                return 1;
            }
            switch (op3) {
                case 0x08: case 0x18: op->kind = SP_FAST_ADDC; break;
                case 0x09: op->kind = SP_FAST_MULX; return 1;
                case 0x0a: case 0x1a: op->kind = SP_FAST_UMUL; break;
                case 0x0b: case 0x1b: op->kind = SP_FAST_SMUL; break;
                case 0x0c: case 0x1c: op->kind = SP_FAST_SUBC; break;
                case 0x0d: op->kind = SP_FAST_UDIVX; return 1;
                case 0x0e: case 0x1e: op->kind = SP_FAST_UDIV; break;
                case 0x0f: case 0x1f: op->kind = SP_FAST_SDIV; break;
                case 0x25: case 0x26: case 0x27:
                    op->kind = (uint8_t)(SP_FAST_SLL + op3 - 0x25u);
                    op->flags = w & 0x1000u ? SP_FAST_SHIFT_X : 0;
                    return 1;
                case 0x28:
                    if (rs1 == 0) op->kind = SP_FAST_READ_Y;
                    else if (rs1 == 2) op->kind = SP_FAST_READ_CCR;
                    else if (rs1 == 5) op->kind = SP_FAST_READ_PC;
                    else if (rs1 == 15 && !rd) op->kind = SP_FAST_NOP;
                    else return 0;
                    return 1;
                case 0x2b: op->kind = SP_FAST_NOP; return 1; /* flushw */
                case 0x2c: {
                    const unsigned which = (w >> 18 & 1u) << 2 | (w >> 11 & 3u);
                    if (which == 5 || which == 7) return 0;
                    op->kind = which < 4 ? SP_FAST_MOV_FCC : SP_FAST_MOV_CC;
                    sp_fast_condition(op, w >> 14 & 15u, which);
                    if (immediate) op->immediate = (uint32_t)sp_sext(w, 11);
                    return 1;
                }
                case 0x2d: op->kind = SP_FAST_SDIVX; return 1;
                case 0x2e: op->kind = SP_FAST_POPC; return rs1 == 0;
                case 0x2f:
                    op->kind = SP_FAST_MOV_R;
                    op->condition = (uint16_t)(w >> 10 & 7u);
                    if (immediate) op->immediate = (uint32_t)sp_sext(w, 10);
                    return (op->condition & 3u) != 0;
                case 0x30:
                    if (rd != 0 && rd != 2) return 0;
                    op->kind = rd ? SP_FAST_WRITE_CCR : SP_FAST_WRITE_Y;
                    return 1;
                case 0x34: case 0x35:
                    op->kind = op3 == 0x34 ? SP_FAST_FLOAT_ONE : SP_FAST_FLOAT_TWO;
                    op->immediate = w;
                    return 1;
                case 0x38: op->kind = SP_FAST_JMPL; return 1;
                case 0x39: op->kind = SP_FAST_RETURN; return rd == 0;
                case 0x3b: op->kind = SP_FAST_FLUSH; return 1;
                case 0x3c: op->kind = SP_FAST_SAVE; return 1;
                case 0x3d: op->kind = SP_FAST_RESTORE; return 1;
                default: return 0;
            }
            op->flags = op3 & 0x10u ? SP_FAST_SET_CC : 0;
            return 1;
        }
        default: {
            static const uint8_t bytes[64] = {
                [0x00] = 4, [0x01] = 1, [0x02] = 2, [0x03] = 8,
                [0x04] = 4, [0x05] = 1, [0x06] = 2, [0x07] = 8,
                [0x08] = 4, [0x09] = 1, [0x0a] = 2, [0x0b] = 8, [0x0d] = 1, [0x0e] = 8, [0x0f] = 4,
                [0x20] = 4, [0x23] = 8, [0x24] = 4, [0x27] = 8
            };
            static const uint8_t kinds[64] = {
                [0x00] = SP_FAST_LOAD, [0x01] = SP_FAST_LOAD, [0x02] = SP_FAST_LOAD, [0x03] = SP_FAST_LOAD_PAIR,
                [0x04] = SP_FAST_STORE, [0x05] = SP_FAST_STORE, [0x06] = SP_FAST_STORE, [0x07] = SP_FAST_STORE_PAIR,
                [0x08] = SP_FAST_LOAD_SIGNED, [0x09] = SP_FAST_LOAD_SIGNED, [0x0a] = SP_FAST_LOAD_SIGNED,
                [0x0b] = SP_FAST_LOAD, [0x0d] = SP_FAST_LDSTUB, [0x0e] = SP_FAST_STORE, [0x0f] = SP_FAST_SWAP,
                [0x20] = SP_FAST_LOAD_FLOAT, [0x23] = SP_FAST_LOAD_DOUBLE,
                [0x24] = SP_FAST_STORE_FLOAT, [0x27] = SP_FAST_STORE_DOUBLE
            };
            if (op3 == 0x2d) {
                op->kind = SP_FAST_NOP; /* prefetch */
                return 1;
            }
            if (op3 == 0x3c || op3 == 0x3e) {
                const int little = sp_cas_order(w);
                if (little < 0) return 0;
                op->kind = SP_FAST_CAS;
                op->size = (uint8_t)(op3 == 0x3c ? 4u : 8u);
                op->flags = (uint8_t)little;
                return 1;
            }
            if (op3 == 0x21 || op3 == 0x25) {
                op->kind = op3 == 0x21 ? SP_FAST_LOAD_FSR : SP_FAST_STORE_FSR;
                op->size = rd ? 8 : 4;
                return rd < 2;
            }
            op->size = bytes[op3];
            op->kind = kinds[op3];
            return op->size != 0 && ((op3 != 3u && op3 != 7u) || !(rd & 1u));
        }
    }
}

static void sp_fast_build(sp_fast_block *block, uint64_t pc, const uint8_t *code, unsigned available, int wide)
{
    unsigned count = 0;
    int slot = 0;
    while (count < available && sp_fast_decode(&block->op[count], sp_fast_word(code + count * 4u), wide)) {
        const unsigned kind = block->op[count++].kind;
        if (slot) break;
        slot = kind >= SP_FAST_JMPL;
    }
    block->pc = pc;
    block->count = count;
    memcpy(block->bytes, code, count * 4u);
}

uint64_t xxemul_sparc_run_fast(xxemul *e, uint64_t limit)
{
    xxemul_sparc_state *s;
    sp_fast_block *blocks;
    sp_fast_memory memory;
    const uint8_t *code_page = NULL;
    uint64_t code_tag = 1u;
    uint64_t pc, npc, mask, done = 0;
    unsigned window_size;

    if (!e || !limit || e->arch != XXEMUL_ARCH_SPARC || e->halted || e->in_step || e->memory_hook ||
        e->step_trace >= 0 || e->debug_traps || e->windows || e->dos_mode || e->dos_hlt_waiting ||
        (e->mode != XXEMUL_MODE_SPARC32 && e->mode != XXEMUL_MODE_SPARC64)) return 0;
    s = &e->sparc;
    if (s->r[0]) return 0;
    mask = e->mode == XXEMUL_MODE_SPARC64 ? UINT64_MAX : UINT32_MAX;
    window_size = e->mode == XXEMUL_MODE_SPARC64 ? 8u : 4u;
    if (window_size == 4u) {
        /* State loaded by the caller can still have high halves. The first
         * general step reads them before narrowing all registers. */
        if ((s->pc | s->npc) > mask) return 0;
        for (unsigned r = 1; r < 32u; ++r)
            if (s->r[r] > mask) return 0;
    }

    memory = (sp_fast_memory){.base = e->region_address, .size = e->region_size, .flat = e->region_data};
#if XXEMUL_ENABLE_ELF
    if (!xxemul_elf_primary_quiet(e)) return 0;
    if (e->linux_process) {
        memory.linux_view.process = e->linux_process;
        memory.linux_view.memory = xxemul_linux_fast_memory_get(e->linux_process);
        if (!memory.linux_view.memory) return 0;
    }
#endif
    blocks = xxemul_risc_blocks(e, SP_FAST_BLOCK_SLOTS * sizeof(*blocks));
    if (!blocks) return 0;

    pc = s->pc;
    npc = s->npc;
    while (done < limit) {
        const uint64_t block_pc = pc, word_pc = pc >> 2u, offset = pc - memory.base;
        const unsigned page_offset = (unsigned)pc & 4095u;
        const uint64_t page = pc - page_offset, flat_page = page - memory.base;
        sp_fast_block *const block = &blocks[(word_pc ^ (word_pc >> 8u)) & (SP_FAST_BLOCK_SLOTS - 1u)];
        const uint8_t *code;
        unsigned available = (4096u - page_offset) / 4u, count, i, delay;
        int changed;

        if ((pc & 3u) || pc < memory.base || offset >= memory.size || memory.size - offset < 4u) break;
        if (available > SP_FAST_BLOCK_LENGTH) available = SP_FAST_BLOCK_LENGTH;
        if (available > (memory.size - offset) / 4u) available = (unsigned)((memory.size - offset) / 4u);
        if (page != code_tag) {
            code_tag = page;
            code_page = page >= memory.base && flat_page < memory.size && memory.size - flat_page >= 4096u
                ? sp_fast_data(&memory, page, 4096u, 0) : NULL;
        }
        code = code_page ? code_page + page_offset : sp_fast_data(&memory, pc, available * 4u, 0);
        if (!code && available > 1u) {
            available = 1u;
            code = sp_fast_data(&memory, pc, 4u, 0);
        }
        if (!code) break;
        if (block->pc != pc || !block->count || block->count > available ||
            memcmp(block->bytes, code, block->count * 4u) != 0)
            sp_fast_build(block, pc, code, available, window_size == 8u);
        if (!block->count) break;

    execute_block:
        i = 0;
        changed = 0;
        count = block->count;
        delay = SP_FAST_BLOCK_LENGTH + 1u;
        /* With a nonsequential nPC, only the first instruction belongs to
         * this block. It can itself branch using that nPC as its delay slot. */
        if (npc != ((pc + 4u) & mask)) {
            count = 1u;
            delay = 0;
        }
        if (count > limit - done) count = (unsigned)(limit - done);

        for (; i < count; ++i) {
            const sp_fast_op *const op = &block->op[i];
            const unsigned kind = op->kind, rd = op->rd;
            const uint64_t a = s->r[op->rs1], disp = (uint64_t)(int64_t)(int32_t)op->immediate;
            const uint64_t b = s->r[op->rs2] + disp, here = block_pc + i * 4u;
            uint64_t value, target, next, address;
            unsigned write_size;
            uint8_t *data;
            int taken, valid;

            switch (kind) {
                case SP_FAST_ADD: value = a + b; goto add_flags;
                case SP_FAST_ADDC: value = a + b + (s->ccr & 1u); goto add_flags;
                case SP_FAST_SUB: value = a - b; goto sub_flags;
                case SP_FAST_SUBC: value = a - b - (s->ccr & 1u); goto sub_flags;
                case SP_FAST_AND: value = a & b; goto logic_flags;
                case SP_FAST_OR: value = a | b; goto logic_flags;
                case SP_FAST_XOR: value = a ^ b; goto logic_flags;
                case SP_FAST_ANDN: value = a & ~b; goto logic_flags;
                case SP_FAST_ORN: value = a | ~b; goto logic_flags;
                case SP_FAST_XNOR: value = ~(a ^ b); goto logic_flags;
                case SP_FAST_MULX: value = a * b; break;
                case SP_FAST_UMUL:
                    value = (uint64_t)(uint32_t)a * (uint32_t)b;
                    s->y = value >> 32;
                    goto logic_flags;
                case SP_FAST_SMUL:
                    value = (uint64_t)((int64_t)(int32_t)a * (int32_t)b);
                    s->y = value >> 32;
                    goto logic_flags;
                case SP_FAST_UDIVX:
                    if (!b) goto unsupported;
                    value = a / b;
                    break;
                case SP_FAST_SDIVX:
                    if (!b) goto unsupported;
                    value = a == (uint64_t)INT64_MIN && b == UINT64_MAX ? a : (uint64_t)((int64_t)a / (int64_t)b);
                    break;
                case SP_FAST_UDIV:
                case SP_FAST_SDIV:
                    if (!(uint32_t)b) goto unsupported;
                    value = sp_divide_word(s, a, (uint32_t)b, kind == SP_FAST_SDIV, op->flags != 0);
                    break;
                case SP_FAST_SLL:
                    value = a << (b & (op->flags ? 63u : 31u));
                    break;
                case SP_FAST_SRL:
                    value = op->flags ? a >> (b & 63u) : (uint32_t)a >> (b & 31u);
                    break;
                case SP_FAST_SRA:
                    value = sp_shift_right_arithmetic(a, b, op->flags != 0);
                    break;
                case SP_FAST_SETHI: value = op->immediate; break;
                case SP_FAST_NOP: continue;
                case SP_FAST_READ_Y: value = s->y; break;
                case SP_FAST_READ_CCR: value = s->ccr; break;
                case SP_FAST_READ_PC: value = here; break;
                case SP_FAST_WRITE_Y: s->y = (uint32_t)(a ^ b); continue;
                case SP_FAST_WRITE_CCR: s->ccr = (uint32_t)(a ^ b) & 0xffu; continue;
                case SP_FAST_POPC:
                    value = 0;
                    for (uint64_t x = b; x; x &= x - 1u) ++value;
                    break;
                case SP_FAST_MOV_CC:
                    if (!(op->condition >> (s->ccr >> op->size & 15u) & 1u)) continue;
                    value = b;
                    break;
                case SP_FAST_MOV_FCC:
                    if (!(op->condition >> (s->fsr >> op->size & 3u) & 1u)) continue;
                    value = b;
                    break;
                case SP_FAST_MOV_R:
                    if (!sp_register_condition(op->condition, a, &valid)) continue;
                    value = b;
                    break;
                case SP_FAST_FLOAT_ONE:
                    if (!sp_float_one(s, op->immediate)) goto unsupported;
                    continue;
                case SP_FAST_FLOAT_TWO:
                    if (!sp_float_two(s, op->immediate)) goto unsupported;
                    continue;

                case SP_FAST_LOAD: case SP_FAST_LOAD_SIGNED: case SP_FAST_LOAD_PAIR:
                case SP_FAST_LOAD_FLOAT: case SP_FAST_LOAD_DOUBLE: case SP_FAST_LOAD_FSR:
                    address = (a + b) & mask;
                    if (address & (op->size - 1u)) goto unsupported;
                    data = sp_fast_data(&memory, address, op->size, 0);
                    if (!data) goto unsupported;
                    value = sp_fast_load(data, op->size);
                    switch (kind) {
                        case SP_FAST_LOAD_SIGNED: value = sp_sext(value, op->size * 8u); break;
                        case SP_FAST_LOAD_PAIR:
                            if (rd) s->r[rd] = value >> 32;
                            s->r[rd + 1] = (uint32_t)value;
                            continue;
                        case SP_FAST_LOAD_FLOAT: s->f[rd] = (uint32_t)value; continue;
                        case SP_FAST_LOAD_DOUBLE: sp_set_double_bits(s, rd, value); continue;
                        case SP_FAST_LOAD_FSR:
                            s->fsr = rd ? value : (s->fsr & ~UINT64_C(0xffffffff)) | value;
                            continue;
                        default: break;
                    }
                    break;
                case SP_FAST_STORE: case SP_FAST_STORE_PAIR: case SP_FAST_STORE_FLOAT:
                case SP_FAST_STORE_DOUBLE: case SP_FAST_STORE_FSR: case SP_FAST_LDSTUB: case SP_FAST_SWAP:
                    write_size = op->size;
                    address = (a + b) & mask;
                    if (address & (write_size - 1u)) goto unsupported;
                    data = sp_fast_data(&memory, address, write_size, 1);
                    if (!data) goto unsupported;
                    switch (kind) {
                        case SP_FAST_STORE_PAIR: value = s->r[rd] << 32 | (uint32_t)s->r[rd + 1]; break;
                        case SP_FAST_STORE_FLOAT: value = s->f[rd]; break;
                        case SP_FAST_STORE_DOUBLE: value = sp_double_bits(s, rd); break;
                        case SP_FAST_STORE_FSR: value = s->fsr; break;
                        default: value = s->r[rd]; break;
                    }
                    if (kind == SP_FAST_LDSTUB || kind == SP_FAST_SWAP) {
                        if (rd) s->r[rd] = sp_fast_load(data, write_size);
                        if (kind == SP_FAST_LDSTUB) value = 0xffu;
                    }
                    sp_fast_store(data, write_size, value);
                    goto check_write;
                case SP_FAST_CAS: {
                    const uint64_t compare = op->size == 4u ? (uint32_t)b : b;
                    const uint64_t replacement = s->r[rd];
                    write_size = op->size;
                    if (a & (write_size - 1u)) goto unsupported;
                    data = sp_fast_data(&memory, a, write_size, 0);
                    if (!data) goto unsupported;
                    if (op->flags) {
                        value = 0;
                        for (unsigned j = write_size; j; --j) value = value << 8 | data[j - 1u];
                    } else value = sp_fast_load(data, write_size);
                    if (value != compare) break;
                    data = sp_fast_data(&memory, a, write_size, 1);
                    if (!data) goto unsupported;
                    if (op->flags) {
                        for (unsigned j = 0; j < write_size; ++j) data[j] = (uint8_t)(replacement >> (8u * j));
                    } else sp_fast_store(data, write_size, replacement);
                    if (rd) s->r[rd] = value;
                    goto check_write;
                }
                case SP_FAST_SAVE: case SP_FAST_RESTORE: case SP_FAST_RETURN:
                    /* RESTORE and RETURN fill using the caller's stack
                     * pointer, which is still in the incoming registers. */
                    value = a + b;
                    if (kind == SP_FAST_RETURN && (value & 3u)) goto unsupported;
                    write_size = window_size * 16u;
                    address = s->r[kind == SP_FAST_SAVE ? 14 : 30];
                    if (window_size == 8u) address += 2047u;
                    address &= mask;
                    if ((address & (window_size - 1u)) || write_size - 1u > mask - address) goto unsupported;
                    data = sp_fast_data(&memory, address, write_size, kind == SP_FAST_SAVE);
                    if (!data) goto unsupported;
                    if (kind == SP_FAST_SAVE) {
                        for (unsigned r = 0; r < 16u; ++r)
                            sp_fast_store(data + r * window_size, window_size, s->r[16u + r]);
                        memcpy(s->r + 24, s->r + 8, 8u * sizeof(s->r[0]));
                        if (rd) s->r[rd] = value & mask;
                        goto check_write;
                    }
                    memcpy(s->r + 8, s->r + 24, 8u * sizeof(s->r[0]));
                    for (unsigned r = 0; r < 16u; ++r)
                        s->r[16u + r] = sp_fast_load(data + r * window_size, window_size);
                    if (kind != SP_FAST_RETURN) break;
                    target = value;
                    goto take_branch;
                case SP_FAST_JMPL:
                    target = a + b;
                    if (target & 3u) goto unsupported;
                    if (rd) s->r[rd] = here;
                    goto take_branch;
                case SP_FAST_FLUSH:
                    goto reload_code;
                case SP_FAST_CALL:
                    s->r[15] = here;
                    target = here + disp;
                    goto take_branch;
                case SP_FAST_BRANCH_CC:
                    taken = (op->condition >> (s->ccr >> op->size & 15u) & 1u) != 0;
                    goto branch;
                case SP_FAST_BRANCH_FCC:
                    taken = (op->condition >> (s->fsr >> op->size & 3u) & 1u) != 0;
                    goto branch;
                case SP_FAST_BRANCH_R:
                    taken = sp_register_condition(op->condition, a, &valid);
                    goto branch;
                default: goto unsupported;
            }
        write_register:
            if (rd) s->r[rd] = value & mask;
            continue;
        add_flags:
            if (op->flags) s->ccr = sp_flags(a, b, value, 0);
            goto write_register;
        sub_flags:
            if (op->flags) s->ccr = sp_flags(a, b, value, 1);
            goto write_register;
        logic_flags:
            if (op->flags) s->ccr = sp_logic_flags(value);
            goto write_register;
        check_write:
            if (!xxemul_risc_block_written(code, block->count * 4u, data, write_size)) continue;
        reload_code:
            /* Revalidate instruction bytes after FLUSH or a store into
             * this block, including either instruction in a delay slot. */
            changed = 1;
            ++i;
            break;
        branch:
            target = here + disp;
            if (taken) {
                if ((op->flags & (SP_FAST_ALWAYS | SP_FAST_ANNUL)) == (SP_FAST_ALWAYS | SP_FAST_ANNUL)) {
                    next = target;
                    target += 4u;
                    goto redirect;
                }
                goto take_branch;
            }
            if (op->flags & SP_FAST_ANNUL) {
                next = (i == delay ? npc : here + 4u) + 4u;
                target = next + 4u;
                goto redirect;
            }
            continue;
        take_branch:
            if (i == delay) {
                next = npc;
                goto redirect;
            }
            npc = target & mask;
            delay = i + 1u;
            continue;
        redirect:
            pc = next & mask;
            npc = target & mask;
            ++i;
            goto block_complete;
        }
        if (i > delay) {
            pc = npc;
            npc = (pc + 4u) & mask;
        } else {
            pc = (block_pc + i * 4u) & mask;
            if (i != delay) npc = (pc + 4u) & mask;
        }
    block_complete:
        done += i;
        if (pc == block_pc && !changed && done < limit) goto execute_block;
        continue;

    unsupported:
        /* No effects from this instruction reached the guest. Keep the
         * delayed target only when the unfinished instruction is its slot. */
        pc = (block_pc + i * 4u) & mask;
        if (i != delay) npc = (pc + 4u) & mask;
        done += i;
        break;
    }

    if (done) {
        s->pc = pc;
        s->npc = npc;
        e->windows_native_policy_locked = 1u;
        e->x86_rep_partial = 0;
        e->x86_fetching = 0;
    }
    return done;
}
