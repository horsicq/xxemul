/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Classic integer instructions in Linux. Blocks hold only decoded operations
 * that can run without entering the general executor. Memory operands are
 * checked just before each transfer. */
#if XXEMUL_ENABLE_ELF
#include "xxemul_ppc_riscv_memory.inc"
#include "xxemul_risc_block.h"

enum ppc_fast_kind {
    PPC_FAST_MULLI, PPC_FAST_SUBFIC, PPC_FAST_ADDIC, PPC_FAST_LI, PPC_FAST_ADDI,
    PPC_FAST_CMPI, PPC_FAST_CMP, PPC_FAST_B, PPC_FAST_BC_CR, PPC_FAST_BC, PPC_FAST_BCLR, PPC_FAST_BCCTR,
    PPC_FAST_RLW, PPC_FAST_RLW_INSERT, PPC_FAST_RLW_VAR,
    PPC_FAST_RLD, PPC_FAST_RLD_INSERT, PPC_FAST_RLD_VAR,
    PPC_FAST_ORI, PPC_FAST_XORI, PPC_FAST_ANDI, PPC_FAST_ISEL,
    PPC_FAST_ADD, PPC_FAST_SUBF, PPC_FAST_NEG, PPC_FAST_ADDC, PPC_FAST_ADDE,
    PPC_FAST_SUBFC, PPC_FAST_SUBFE, PPC_FAST_MULLW, PPC_FAST_MULLD,
    PPC_FAST_AND, PPC_FAST_ANDC, PPC_FAST_OR, PPC_FAST_ORC, PPC_FAST_XOR,
    PPC_FAST_NAND, PPC_FAST_NOR, PPC_FAST_EQV,
    PPC_FAST_SLW, PPC_FAST_SRW, PPC_FAST_SLD, PPC_FAST_SRD,
    PPC_FAST_SRAW, PPC_FAST_SRAWI, PPC_FAST_EXTSB, PPC_FAST_EXTSH, PPC_FAST_EXTSW,
    PPC_FAST_MFXER, PPC_FAST_MFLR, PPC_FAST_MFCTR, PPC_FAST_MTXER, PPC_FAST_MTLR, PPC_FAST_MTCTR,
    PPC_FAST_LOAD_IMMEDIATE, PPC_FAST_LOAD_INDEXED, PPC_FAST_LOAD, PPC_FAST_STORE
};

enum {
    PPC_FAST_RECORD = 1u,
    PPC_FAST_SIGN = 1u, PPC_FAST_WIDE = 2u,
    PPC_FAST_LINK = 1u,
    PPC_FAST_UPDATE = 2u, PPC_FAST_REVERSE = 4u, PPC_FAST_INDEXED = 8u,
    PPC_FAST_BLOCK_LENGTH = 16,
    PPC_FAST_BLOCK_SLOTS = 2048
};

typedef struct ppc_fast_op {
    uint64_t immediate;
    uint8_t kind, d, a, b, flags, size;
} ppc_fast_op;

typedef struct ppc_fast_block {
    ppc_fast_op op[PPC_FAST_BLOCK_LENGTH];
    uint8_t bytes[4u * PPC_FAST_BLOCK_LENGTH];
    uint64_t pc;
    unsigned count;
} ppc_fast_block;

typedef struct ppc_fast_cache {
    unsigned mode;
    ppc_fast_block block[PPC_FAST_BLOCK_SLOTS];
} ppc_fast_cache;

static inline uint64_t ppc_fast_sext(uint64_t value, unsigned bits)
{
    const uint64_t sign = UINT64_C(1) << (bits - 1u);
    return ((value & (sign * 2u - 1u)) ^ sign) - sign;
}

/* BO patterns shared by the generic classic PPC32 and PPC64 profiles. */
static inline int ppc_fast_bo(unsigned bo)
{
    return (UINT32_C(0x00155f5f) >> bo) & 1u;
}

static int ppc_fast_decode(ppc_fast_op *out, uint32_t word, uint64_t pc, int wide)
{
    const unsigned op = word >> 26, rt = (word >> 21) & 31u, ra = (word >> 16) & 31u;
    const unsigned rb = (word >> 11) & 31u, rc = word & 1u;
    const uint64_t imm = ppc_fast_sext(word, 16u);
    ppc_access access;
    int indexed = 0;

    *out = (ppc_fast_op){imm, 0, (uint8_t)rt, (uint8_t)ra, (uint8_t)rb, 0, 0};
    switch (op) {
        case 7: out->kind = PPC_FAST_MULLI; return 1;
        case 8: out->kind = PPC_FAST_SUBFIC; return 1;
        case 12:
        case 13:
            out->kind = PPC_FAST_ADDIC;
            out->flags = op == 13 ? PPC_FAST_RECORD : 0;
            return 1;
        case 14:
        case 15:
            out->kind = ra ? PPC_FAST_ADDI : PPC_FAST_LI;
            out->immediate = op == 14 ? imm : imm << 16;
            return 1;
        case 10:
        case 11:
            out->kind = PPC_FAST_CMPI;
            out->flags = op == 11 ? PPC_FAST_SIGN : 0;
            if (op == 10) out->immediate = word & 0xffffu;
            goto compare_fields;
        case 16:
        case 18:
        case 19:
            if (op != 18 && !ppc_fast_bo(rt)) return 0;
            out->flags = (uint8_t)rc;
            out->a = (uint8_t)(31u - ra);
            if (op == 19) {
                const unsigned xo = (word >> 1) & 1023u;
                if ((xo != 16u && xo != 528u) || rb || (xo == 528u && !(rt & 4u))) return 0;
                out->kind = xo == 16u ? PPC_FAST_BCLR : PPC_FAST_BCCTR;
            } else {
                if (op == 18 || (rt & 20u) == 20u) out->kind = PPC_FAST_B;
                else if (rt & 4u) {
                    out->kind = PPC_FAST_BC_CR;
                    out->d = (uint8_t)((rt >> 3) & 1u);
                } else out->kind = PPC_FAST_BC;
                out->immediate = (word & 2u ? 0u : pc) + (op == 16
                    ? ppc_fast_sext(word & 0xfffcu, 16u) : ppc_fast_sext(word & 0x03fffffcu, 26u));
            }
            return 1;
        case 20:
        case 21:
        case 23:
            out->kind = op == 20 ? PPC_FAST_RLW_INSERT : op == 21 ? PPC_FAST_RLW : PPC_FAST_RLW_VAR;
            out->immediate = ppc_mask(((word >> 6) & 31u) + 32u, ((word >> 1) & 31u) + 32u);
            goto logical_fields;
        case 24:
        case 25:
        case 26:
        case 27:
        case 28:
        case 29:
            out->kind = op < 26 ? PPC_FAST_ORI : op < 28 ? PPC_FAST_XORI : PPC_FAST_ANDI;
            out->flags = op >= 28 ? PPC_FAST_RECORD : 0;
            out->immediate = (uint64_t)(word & 0xffffu) << (op & 1u ? 16u : 0u);
            out->d = (uint8_t)ra;
            out->a = (uint8_t)rt;
            return 1;
        case 30: {
            const unsigned shift = rb | ((word >> 1) & 1u) << 5, mb = ((word >> 6) & 31u) | (word & 32u);
            if (!wide) return 0;
            out->kind = PPC_FAST_RLD;
            out->b = (uint8_t)shift;
            switch ((word >> 2) & 7u) {
                case 0: out->immediate = ppc_mask(mb, 63u); break;
                case 1: out->immediate = ppc_mask(0u, mb); break;
                case 2:
                case 3:
                    out->immediate = ppc_mask(mb, 63u - shift);
                    if (word & 4u) out->kind = PPC_FAST_RLD_INSERT;
                    break;
                case 4:
                    out->kind = PPC_FAST_RLD_VAR;
                    out->b = (uint8_t)rb;
                    out->immediate = word & 2u ? ppc_mask(0u, mb) : ppc_mask(mb, 63u);
                    break;
                default: return 0;
            }
            goto logical_fields;
        }
        case 32: case 33: case 34: case 35: case 36: case 37: case 38:
        case 39: case 40: case 41: case 42: case 43: case 44: case 45: {
            static const ppc_access immediate[] = {
                {4,0,0,0,0,0}, {4,0,1,0,0,0}, {1,0,0,0,0,0}, {1,0,1,0,0,0},
                {4,0,0,1,0,0}, {4,0,1,1,0,0}, {1,0,0,1,0,0}, {1,0,1,1,0,0},
                {2,0,0,0,0,0}, {2,0,1,0,0,0}, {2,1,0,0,0,0}, {2,1,1,0,0,0},
                {2,0,0,1,0,0}, {2,0,1,1,0,0}
            };
            access = immediate[op - 32u];
            goto memory_fields;
        }
        case 58:
        case 62: {
            const unsigned kind = word & 3u;
            const int sign = op == 58 && kind == 2;
            if (!wide || kind == 3 || (op == 62 && kind == 2)) return 0;
            access = (ppc_access){(uint8_t)(sign ? 4 : 8), sign != 0, kind == 1, op == 62, 0, 0};
            out->immediate &= ~UINT64_C(3);
            goto memory_fields;
        }
        case 31: {
            static const ppc_access indexed_access[1024] = {
                [23] = {4,0,0,0,0,0}, [55] = {4,0,1,0,0,0}, [87] = {1,0,0,0,0,0}, [119] = {1,0,1,0,0,0},
                [279] = {2,0,0,0,0,0}, [311] = {2,0,1,0,0,0}, [343] = {2,1,0,0,0,0}, [375] = {2,1,1,0,0,0},
                [341] = {4,1,0,0,0,0}, [373] = {4,1,1,0,0,0}, [21] = {8,0,0,0,0,0}, [53] = {8,0,1,0,0,0},
                [151] = {4,0,0,1,0,0}, [183] = {4,0,1,1,0,0}, [215] = {1,0,0,1,0,0}, [247] = {1,0,1,1,0,0},
                [407] = {2,0,0,1,0,0}, [439] = {2,0,1,1,0,0}, [149] = {8,0,0,1,0,0}, [181] = {8,0,1,1,0,0},
                [534] = {4,0,0,0,1,0}, [790] = {2,0,0,0,1,0}, [662] = {4,0,0,1,1,0}, [918] = {2,0,0,1,1,0}
            };
            const unsigned xo = (word >> 1) & 1023u;
            if ((xo & 31u) == 15u) {
                if (rc) return 0;
                out->kind = PPC_FAST_ISEL;
                out->immediate = 31u - (xo >> 5);
                return 1;
            }
            access = indexed_access[xo];
            if (access.bytes) {
                if (rc || ((access.bytes == 8 || (access.bytes == 4 && access.sign)) && !wide)) return 0;
                indexed = 1;
                goto memory_fields;
            }
            switch (xo) {
                case 0:
                case 32:
                    if (rc) return 0;
                    out->kind = PPC_FAST_CMP;
                    out->flags = xo == 0 ? PPC_FAST_SIGN : 0;
                    goto compare_fields;
                case 266: out->kind = PPC_FAST_ADD; break;
                case 40: out->kind = PPC_FAST_SUBF; break;
                case 104: if (rb) return 0; out->kind = PPC_FAST_NEG; break;
                case 10: out->kind = PPC_FAST_ADDC; break;
                case 138: out->kind = PPC_FAST_ADDE; break;
                case 8: out->kind = PPC_FAST_SUBFC; break;
                case 136: out->kind = PPC_FAST_SUBFE; break;
                case 235: out->kind = PPC_FAST_MULLW; break;
                case 233: if (!wide) return 0; out->kind = PPC_FAST_MULLD; break;
                case 28: out->kind = PPC_FAST_AND; goto logical_fields;
                case 60: out->kind = PPC_FAST_ANDC; goto logical_fields;
                case 444: out->kind = PPC_FAST_OR; goto logical_fields;
                case 412: out->kind = PPC_FAST_ORC; goto logical_fields;
                case 316: out->kind = PPC_FAST_XOR; goto logical_fields;
                case 476: out->kind = PPC_FAST_NAND; goto logical_fields;
                case 124: out->kind = PPC_FAST_NOR; goto logical_fields;
                case 284: out->kind = PPC_FAST_EQV; goto logical_fields;
                case 24: out->kind = PPC_FAST_SLW; goto logical_fields;
                case 536: out->kind = PPC_FAST_SRW; goto logical_fields;
                case 27: if (!wide) return 0; out->kind = PPC_FAST_SLD; goto logical_fields;
                case 539: if (!wide) return 0; out->kind = PPC_FAST_SRD; goto logical_fields;
                case 792: out->kind = PPC_FAST_SRAW; goto logical_fields;
                case 824: out->kind = PPC_FAST_SRAWI; goto logical_fields;
                case 954: if (rb) return 0; out->kind = PPC_FAST_EXTSB; goto logical_fields;
                case 922: if (rb) return 0; out->kind = PPC_FAST_EXTSH; goto logical_fields;
                case 986: if (rb || !wide) return 0; out->kind = PPC_FAST_EXTSW; goto logical_fields;
                case 339:
                case 467:
                    if (rc || rb || (ra != 1 && ra != 8 && ra != 9)) return 0;
                    if (xo == 339) out->kind = ra == 1 ? PPC_FAST_MFXER : ra == 8 ? PPC_FAST_MFLR : PPC_FAST_MFCTR;
                    else out->kind = ra == 1 ? PPC_FAST_MTXER : ra == 8 ? PPC_FAST_MTLR : PPC_FAST_MTCTR;
                    return 1;
                default: return 0;
            }
            out->flags = (uint8_t)rc;
            return 1;
        }
        default: return 0;
    }

compare_fields:
    if ((rt & 2u) || ((rt & 1u) && !wide)) return 0;
    out->d = (uint8_t)(rt >> 2);
    out->flags |= rt & 1u ? PPC_FAST_WIDE : 0;
    return 1;

logical_fields:
    out->d = (uint8_t)ra;
    out->a = (uint8_t)rt;
    out->flags = (uint8_t)rc;
    return 1;

memory_fields:
    if (access.update && (!ra || (!access.store && ra == rt))) return 0;
    out->size = access.bytes;
    if (!access.store && ra && !access.sign && !access.update && !access.reverse) {
        out->kind = indexed ? PPC_FAST_LOAD_INDEXED : PPC_FAST_LOAD_IMMEDIATE;
        return 1;
    }
    out->kind = access.store ? PPC_FAST_STORE : PPC_FAST_LOAD;
    out->flags = (uint8_t)((access.sign ? PPC_FAST_SIGN : 0) |
                 (access.update ? PPC_FAST_UPDATE : 0) | (access.reverse ? PPC_FAST_REVERSE : 0) |
                 (indexed ? PPC_FAST_INDEXED : 0));
    return 1;
}

static inline uint8_t *ppc_fast_data(const xxemul_linux_integer_view *view, uint64_t address, unsigned size, int store)
{
    const uint64_t page = address & ~UINT64_C(4095);
    const unsigned offset = (unsigned)address & 4095u;
    const xxemul_linux_fast_page *entry;
    /* A naturally aligned transfer also stays within its page. */
    if (offset & (size - 1u)) return NULL;
    entry = &view->memory->page[(page >> 12u) % XXEMUL_LINUX_FAST_PAGES];
    if (entry->tag == page) return store && !entry->writable ? NULL : entry->data + offset;
    return xxemul_linux_integer_lookup(view, address, size, store);
}

static void ppc_fast_build(ppc_fast_block *block, uint64_t pc, const uint8_t *start,
                           unsigned capacity, int little, int wide)
{
    unsigned count = 0;
    while (count < capacity) {
        const uint32_t word = xxemul_integer_word(start + 4u * count, little);
        ppc_fast_op *out = &block->op[count];
        if (!ppc_fast_decode(out, word, pc + 4u * count, wide)) break;
        ++count;
        if (out->kind >= PPC_FAST_B && out->kind <= PPC_FAST_BCCTR) break;
    }
    block->pc = pc;
    block->count = count;
    memcpy(block->bytes, start, 4u * count);
}

/* Compare the guest bytes even when a run ends partway through this block. */
static inline int ppc_fast_same_block(const ppc_fast_block *block, const uint8_t *start)
{
    unsigned offset = 0;
    const unsigned size = 4u * block->count;
    for (; offset + 8u <= size; offset += 8u) {
        uint64_t saved, actual;
        memcpy(&saved, block->bytes + offset, 8u);
        memcpy(&actual, start + offset, 8u);
        if (saved != actual) return 0;
    }
    if (offset != size) {
        uint32_t saved, actual;
        memcpy(&saved, block->bytes + offset, 4u);
        memcpy(&actual, start + offset, 4u);
        return saved == actual;
    }
    return 1;
}

uint64_t xxemul_ppc_run_fast(xxemul *e, uint64_t limit)
{
    xxemul_linux_integer_view view;
    xxemul_linux_integer_code code = {1u, NULL};
    xxemul_ppc_state *const r = &e->ppc;
    uint64_t *const gpr = r->gpr;
    const int wide = e->decode_mode == 64, little = ppc_little(e);
    const int wide_registers = e->cpu_id == CDISASM_PPC_CPU_PPC64;
    const uint64_t address_mask = wide ? UINT64_MAX : UINT32_MAX;
    const uint64_t register_mask = wide_registers ? UINT64_MAX : UINT32_MAX;
    const unsigned mode = (unsigned)(wide | (little << 1) | (wide_registers << 2));
    uint64_t pc = r->pc, done = 0;
    ppc_fast_cache *cache;

    if ((!wide_registers && e->cpu_id != CDISASM_PPC_CPU_PPC32) ||
        (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) ||
        !limit || !xxemul_linux_integer_begin(e, &view))
        return 0;
    cache = xxemul_risc_blocks(e, sizeof(*cache));
    if (!cache) return 0;
    if (cache->mode != mode) {
        memset(cache->block, 0, sizeof(cache->block));
        cache->mode = mode;
    }

    while (done < limit) {
        const uint8_t *start;
        ppc_fast_block *block;
        const ppc_fast_op *insn, *last;
        unsigned count;
        int full_page;
        if (pc & 3u) break;
        start = xxemul_linux_integer_fetch(e, &view, &code, pc, 4u);
        if (!start) break;
        full_page = (pc & ~UINT64_C(4095)) == code.tag && pc <= address_mask;
        block = &cache->block[((pc >> 2u) ^ (pc >> 11u) ^ (pc >> 17u)) & (PPC_FAST_BLOCK_SLOTS - 1u)];
        if (block->pc != pc || !block->count || (block->count > 1u && !full_page) || !ppc_fast_same_block(block, start)) {
            unsigned capacity = full_page ? (4096u - ((unsigned)pc & 4095u)) / 4u : 1u;
            if (capacity > PPC_FAST_BLOCK_LENGTH) capacity = PPC_FAST_BLOCK_LENGTH;
            ppc_fast_build(block, pc, start, capacity, little, wide && wide_registers);
        }
        count = block->count;
        if (!count) break;

        insn = block->op;
        last = insn + (count < limit - done ? count : (unsigned)(limit - done));
        for (; insn != last; ++insn) {
            const unsigned d = insn->d, a = insn->a, b = insn->b;
            uint64_t value, address;
            switch (insn->kind) {
                case PPC_FAST_LI: value = insn->immediate; break;
                case PPC_FAST_ADDI: value = gpr[a] + insn->immediate; break;
                case PPC_FAST_MULLI: value = gpr[a] * insn->immediate; break;
                case PPC_FAST_SUBFIC: value = ppc_sum(e, ~gpr[a], insn->immediate, 1, 1, 0); break;
                case PPC_FAST_ADDIC: value = ppc_sum(e, gpr[a], insn->immediate, 0, 1, 0); break;
                case PPC_FAST_CMPI:
                case PPC_FAST_CMP:
                    compare(r, d, gpr[a], insn->kind == PPC_FAST_CMPI ? insn->immediate : gpr[b],
                            insn->flags & PPC_FAST_WIDE, insn->flags & PPC_FAST_SIGN);
                    continue;
                case PPC_FAST_B:
                    value = insn->immediate;
                    goto branch;
                case PPC_FAST_BC_CR:
                    value = ((r->cr >> a) & 1u) == d ? insn->immediate : pc + 4u * count;
                    goto branch;
                case PPC_FAST_BC:
                case PPC_FAST_BCLR:
                case PPC_FAST_BCCTR: {
                    int take = 1;
                    if (!(d & 4u)) {
                        r->ctr = (r->ctr - 1u) & register_mask;
                        take = ((r->ctr & address_mask) != 0) != ((d & 2u) != 0);
                    }
                    take = take && ((d & 16u) || ((r->cr >> a) & 1u) == ((d >> 3) & 1u));
                    if (!take) value = pc + 4u * count;
                    else if (insn->kind == PPC_FAST_BCLR) value = r->lr & ~UINT64_C(3);
                    else if (insn->kind == PPC_FAST_BCCTR) value = r->ctr & ~UINT64_C(3);
                    else value = insn->immediate;
                    goto branch;
                }
                case PPC_FAST_RLW: value = ppc_turn_word(gpr[a], b) & insn->immediate; break;
                case PPC_FAST_RLW_INSERT:
                    value = (ppc_turn_word(gpr[a], b) & insn->immediate) | (gpr[d] & ~insn->immediate);
                    break;
                case PPC_FAST_RLW_VAR: value = ppc_turn_word(gpr[a], (unsigned)gpr[b] & 31u) & insn->immediate; break;
                case PPC_FAST_RLD: value = ppc_turn(gpr[a], b) & insn->immediate; break;
                case PPC_FAST_RLD_INSERT:
                    value = (ppc_turn(gpr[a], b) & insn->immediate) | (gpr[d] & ~insn->immediate);
                    break;
                case PPC_FAST_RLD_VAR: value = ppc_turn(gpr[a], (unsigned)gpr[b] & 63u) & insn->immediate; break;
                case PPC_FAST_ORI: value = gpr[a] | insn->immediate; break;
                case PPC_FAST_XORI: value = gpr[a] ^ insn->immediate; break;
                case PPC_FAST_ANDI: value = gpr[a] & insn->immediate; break;
                case PPC_FAST_ISEL:
                    value = (r->cr >> (unsigned)insn->immediate) & 1u ? (a ? gpr[a] : 0) : gpr[b];
                    break;
                case PPC_FAST_ADD: value = gpr[a] + gpr[b]; break;
                case PPC_FAST_SUBF: value = gpr[b] - gpr[a]; break;
                case PPC_FAST_NEG: value = 0u - gpr[a]; break;
                case PPC_FAST_ADDC: value = ppc_sum(e, gpr[a], gpr[b], 0, 1, 0); break;
                case PPC_FAST_ADDE: value = ppc_sum(e, gpr[a], gpr[b], (r->xer >> 29) & 1u, 1, 0); break;
                case PPC_FAST_SUBFC: value = ppc_sum(e, ~gpr[a], gpr[b], 1, 1, 0); break;
                case PPC_FAST_SUBFE: value = ppc_sum(e, ~gpr[a], gpr[b], (r->xer >> 29) & 1u, 1, 0); break;
                case PPC_FAST_MULLW: value = (uint64_t)((int64_t)(int32_t)gpr[a] * (int64_t)(int32_t)gpr[b]); break;
                case PPC_FAST_MULLD: value = gpr[a] * gpr[b]; break;
                case PPC_FAST_AND: value = gpr[a] & gpr[b]; break;
                case PPC_FAST_ANDC: value = gpr[a] & ~gpr[b]; break;
                case PPC_FAST_OR: value = gpr[a] | gpr[b]; break;
                case PPC_FAST_ORC: value = gpr[a] | ~gpr[b]; break;
                case PPC_FAST_XOR: value = gpr[a] ^ gpr[b]; break;
                case PPC_FAST_NAND: value = ~(gpr[a] & gpr[b]); break;
                case PPC_FAST_NOR: value = ~(gpr[a] | gpr[b]); break;
                case PPC_FAST_EQV: value = ~(gpr[a] ^ gpr[b]); break;
                case PPC_FAST_SLW: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 32u ? 0u : (uint32_t)gpr[a] << (shift & 31u);
                    break;
                }
                case PPC_FAST_SRW: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 32u ? 0u : (uint32_t)gpr[a] >> (shift & 31u);
                    break;
                }
                case PPC_FAST_SLD: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 64u ? 0u : gpr[a] << (shift & 63u);
                    break;
                }
                case PPC_FAST_SRD: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 64u ? 0u : gpr[a] >> (shift & 63u);
                    break;
                }
                case PPC_FAST_SRAW:
                case PPC_FAST_SRAWI: {
                    const unsigned n = insn->kind == PPC_FAST_SRAWI ? b : (unsigned)gpr[b] & 63u;
                    const int32_t v = (int32_t)gpr[a];
                    value = (uint64_t)(int64_t)(n > 31 ? v >> 31 : v >> n);
                    ppc_carry(e, v < 0 && n && (n > 31 || ((uint32_t)v & (UINT32_MAX >> (32u - n)))));
                    break;
                }
                case PPC_FAST_EXTSB: value = ppc_fast_sext(gpr[a], 8u); break;
                case PPC_FAST_EXTSH: value = ppc_fast_sext(gpr[a], 16u); break;
                case PPC_FAST_EXTSW: value = ppc_fast_sext(gpr[a], 32u); break;
                case PPC_FAST_MFXER: value = r->xer; break;
                case PPC_FAST_MFLR: value = r->lr; break;
                case PPC_FAST_MFCTR: value = r->ctr; break;
                case PPC_FAST_MTXER: r->xer = (uint32_t)gpr[d]; continue;
                case PPC_FAST_MTLR: r->lr = gpr[d] & register_mask; continue;
                case PPC_FAST_MTCTR: r->ctr = gpr[d] & register_mask; continue;
                case PPC_FAST_LOAD_IMMEDIATE: address = gpr[a] + insn->immediate; goto plain_load;
                case PPC_FAST_LOAD_INDEXED: address = gpr[a] + gpr[b]; goto plain_load;
                case PPC_FAST_LOAD:
                case PPC_FAST_STORE: {
                    const unsigned size = insn->size, flags = insn->flags;
                    const unsigned store = insn->kind == PPC_FAST_STORE;
                    const uint64_t offset = flags & PPC_FAST_INDEXED ? gpr[b] : insn->immediate;
                    const uint64_t effective = ((a ? gpr[a] : 0) + offset) & address_mask;
                    uint8_t *data = ppc_fast_data(&view, effective, size, store != 0);
                    const int order = little ^ ((flags & PPC_FAST_REVERSE) != 0);
                    if (!data) goto stop_before_op;
                    if (!store) {
                        value = xxemul_integer_load(data, size, order);
                        if (flags & PPC_FAST_SIGN) value = ppc_fast_sext(value, 8u * size);
                        gpr[d] = value & register_mask;
                    } else {
                        xxemul_integer_store(data, size, gpr[d], order);
                        if (xxemul_risc_block_written(start, 4u * count, data, size)) {
                            if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                            ++insn;
                            goto next_op;
                        }
                    }
                    if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                    continue;
                }
                default: goto stop_before_op;
            }
            gpr[d] = value & register_mask;
            if (insn->flags & PPC_FAST_RECORD) compare(r, 0, gpr[d], 0, wide, 1);
            continue;
plain_load: {
            const unsigned size = insn->size;
            const uint8_t *data = ppc_fast_data(&view, address & address_mask, size, 0);
            if (!data) goto stop_before_op;
            gpr[d] = xxemul_integer_load(data, size, little);
            continue;
        }
branch:
            if (insn->flags & PPC_FAST_LINK) r->lr = (pc + 4u * count) & address_mask;
            done += count;
            pc = value & address_mask;
            goto enter_block;
        }
next_op:
        done += (uint64_t)(insn - block->op);
        pc = (pc + 4u * (uint64_t)(insn - block->op)) & address_mask;
enter_block:
        continue;
stop_before_op:
        done += (uint64_t)(insn - block->op);
        if (insn != block->op) pc = (pc + 4u * (uint64_t)(insn - block->op)) & address_mask;
        break;
    }
    if (done) {
        r->pc = pc;
        xxemul_linux_integer_end(e);
    }
    return done;
}
#endif
