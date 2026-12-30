/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Classic PowerPC instructions in Linux. Blocks hold only decoded operations
 * that can run without entering the general executor. Memory operands are
 * checked just before each transfer. */
#if XXEMUL_ENABLE_ELF
#include <fenv.h>
#include "xxemul_ppc_riscv_memory.inc"
#include "xxemul_risc_block.h"

enum ppc_fast_kind {
    PPC_FAST_MULLI, PPC_FAST_SUBFIC, PPC_FAST_ADDIC, PPC_FAST_LI, PPC_FAST_ADDI, PPC_FAST_ADDI_CTR,
    PPC_FAST_CMPI, PPC_FAST_CMP, PPC_FAST_B, PPC_FAST_BC_CR, PPC_FAST_BC_CTR, PPC_FAST_BC, PPC_FAST_BCLR, PPC_FAST_BCCTR,
    PPC_FAST_BLR, PPC_FAST_BCTR,
    PPC_FAST_RLW, PPC_FAST_RLW_INSERT, PPC_FAST_RLW_VAR,
    PPC_FAST_RLD, PPC_FAST_RLD_INSERT, PPC_FAST_RLD_VAR,
    PPC_FAST_ORI, PPC_FAST_ORI_PAIR, PPC_FAST_XORI, PPC_FAST_ANDI, PPC_FAST_ISEL,
    PPC_FAST_ADD, PPC_FAST_SUBF, PPC_FAST_NEG, PPC_FAST_ADDC, PPC_FAST_ADDE,
    PPC_FAST_SUBFC, PPC_FAST_SUBFE, PPC_FAST_MULLW, PPC_FAST_MULLD,
    PPC_FAST_AND, PPC_FAST_ANDC, PPC_FAST_MOVE, PPC_FAST_MOVE_PAIR, PPC_FAST_OR, PPC_FAST_ORC, PPC_FAST_XOR,
    PPC_FAST_NAND, PPC_FAST_NOR, PPC_FAST_EQV,
    PPC_FAST_SLW, PPC_FAST_SRW, PPC_FAST_SLD, PPC_FAST_SRD,
    PPC_FAST_SRAW, PPC_FAST_SRAWI, PPC_FAST_EXTSB, PPC_FAST_EXTSH, PPC_FAST_EXTSW,
    PPC_FAST_MFXER, PPC_FAST_MFLR, PPC_FAST_MFCTR, PPC_FAST_MTXER, PPC_FAST_MTLR, PPC_FAST_MTCTR,
    PPC_FAST_LW, PPC_FAST_LWX, PPC_FAST_STW, PPC_FAST_LBZX, PPC_FAST_STBX, PPC_FAST_LD, PPC_FAST_STD,
    PPC_FAST_LOAD_IMMEDIATE, PPC_FAST_LOAD_INDEXED, PPC_FAST_LOAD, PPC_FAST_STORE,
    PPC_FAST_FP, PPC_FAST_VSX, PPC_FAST_VSX_MOVE, PPC_FAST_FP_LOAD, PPC_FAST_FP_STORE
};

enum {
    PPC_FAST_RECORD = 1u,
    PPC_FAST_SIGN = 1u, PPC_FAST_WIDE = 2u, PPC_FAST_COMPARE_BRANCH = 4u,
    PPC_FAST_LINK = 1u,
    PPC_FAST_UPDATE = 2u, PPC_FAST_REVERSE = 4u, PPC_FAST_INDEXED = 8u,
    PPC_FAST_SINGLE = 16u,
    PPC_FAST_BLOCK_LENGTH = 16,
    PPC_FAST_BLOCK_SLOTS = 2048,
    PPC_FAST_CODE_RANGES = 16
};

typedef struct ppc_fast_op {
    uint64_t immediate;
    uint8_t kind, d, a, b, flags, size;
} ppc_fast_op;

typedef struct ppc_fast_block {
    uint64_t pc, generation;
    unsigned count;
    ppc_fast_op op[PPC_FAST_BLOCK_LENGTH];
    uint8_t bytes[4u * PPC_FAST_BLOCK_LENGTH];
} ppc_fast_block;

typedef struct ppc_fast_cache {
    uint64_t generation;
    unsigned mode;
    ppc_fast_block block[PPC_FAST_BLOCK_SLOTS];
} ppc_fast_cache;

typedef struct {
    uintptr_t backing, backing_size;
    uintptr_t low, high;
} ppc_fast_code_range;

typedef struct {
    unsigned count;
    ppc_fast_code_range range[PPC_FAST_CODE_RANGES];
} ppc_fast_code_ranges;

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
            out->a = (uint8_t)(ra >> 2u);
            out->b = (uint8_t)(8u >> (ra & 3u));
            if (op == 19) {
                const unsigned xo = (word >> 1) & 1023u;
                if ((xo != 16u && xo != 528u) || rb || (xo == 528u && !(rt & 4u))) return 0;
                if ((rt & 20u) == 20u) out->kind = xo == 16u ? PPC_FAST_BLR : PPC_FAST_BCTR;
                else out->kind = xo == 16u ? PPC_FAST_BCLR : PPC_FAST_BCCTR;
            } else {
                if (op == 18 || (rt & 20u) == 20u) out->kind = PPC_FAST_B;
                else if (rt & 4u) {
                    out->kind = PPC_FAST_BC_CR;
                    out->d = (uint8_t)((rt >> 3) & 1u);
                } else out->kind = rt & 16u ? PPC_FAST_BC_CTR : PPC_FAST_BC;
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
                out->immediate = xo >> 7;
                out->size = (uint8_t)(8u >> ((xo >> 5) & 3u));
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
                case 444: out->kind = !rc && rt == rb ? PPC_FAST_MOVE : PPC_FAST_OR; goto logical_fields;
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
    if (ra && !access.update && !access.reverse && !access.sign) {
        if (access.bytes == 4 && (!indexed || !access.store)) {
            out->kind = access.store ? PPC_FAST_STW : indexed ? PPC_FAST_LWX : PPC_FAST_LW;
            return 1;
        }
        if (access.bytes == 1 && indexed) {
            out->kind = access.store ? PPC_FAST_STBX : PPC_FAST_LBZX;
            return 1;
        }
        if (access.bytes == 8 && !indexed) {
            out->kind = access.store ? PPC_FAST_STD : PPC_FAST_LD;
            return 1;
        }
    }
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

/* Admit ordinary arithmetic, compare, conversion and register moves. The
 * step's floating helpers also accept reserved fields and FPSCR operations.
 * Leave those encodings at the block boundary. */
static int ppc_fast_fp_word(uint32_t word, unsigned op)
{
    const unsigned xo = (word >> 1) & 1023u;
    const unsigned a = (word >> 16) & 31u, b = (word >> 11) & 31u, c = (word >> 6) & 31u;
    if (word & 1u) return 0;
    if (xo & 16u) {
        switch (xo & 31u) {
            case 18: case 20: case 21: return c == 0;
            case 22: return a == 0 && c == 0;
            case 23: return op == 63;
            case 25: return b == 0;
            case 28: case 29: case 30: case 31: return 1;
            default: return 0;
        }
    }
    if (op == 59) return a == 0 && (xo == 846 || xo == 974);
    switch (xo) {
        case 0: case 32: return (word & 0x00600000u) == 0;
        case 8: return 1;
        case 12: case 14: case 15: case 40: case 72: case 136: case 142: case 143:
        case 264: case 392: case 424: case 456: case 488:
        case 814: case 815: case 846: case 942: case 943: case 974: return a == 0;
        default: return 0;
    }
}

static int ppc_fast_vsx_word(uint32_t word)
{
    const unsigned xo = (word >> 3) & 255u;
    if (((word >> 4) & 3u) == 3u || (xo & 0x9fu) == 2u || (xo & 0x9fu) == 10u) return 1;
    switch (xo) {
        case 35: case 43: return (word & 0x00600001u) == 0;
        case 0: case 8: case 16: case 24: case 32: case 40: case 48: case 56:
        case 1: case 9: case 17: case 25: case 129: case 137: case 145: case 153:
        case 33: case 41: case 49: case 57: case 161: case 169: case 177: case 185:
        case 96: case 104: case 112: case 120: case 97: case 105: case 113: case 121:
        case 130: case 138: case 146: case 154: case 162: case 170: case 178: case 186:
        case 160: case 168: case 176: return 1;
        default: break;
    }
    if (word & 0x001f0000u) return 0;
    switch ((word >> 2) & 511u) {
        case 11: case 72: case 73: case 75: case 88: case 89: case 105: case 107: case 121:
        case 265: case 267: case 281: case 296: case 312: case 328: case 329: case 331:
        case 344: case 345: case 360: case 361: case 376: case 377: return 1;
        default: return 0;
    }
}

/* A failed integer decode can still be an ordinary floating-point op. */
static int ppc_fast_decode_fp(ppc_fast_op *out, uint32_t word, int wide)
{
    const unsigned op = word >> 26, rt = (word >> 21) & 31u, ra = (word >> 16) & 31u;
    const unsigned rb = (word >> 11) & 31u, rc = word & 1u;
    ppc_access access;
    int indexed = 0;

    *out = (ppc_fast_op){ppc_fast_sext(word, 16u), 0, (uint8_t)rt, (uint8_t)ra, (uint8_t)rb, 0, 0};
    switch (op) {
        case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55:
            access = (ppc_access){op & 2u ? 8 : 4, 0, (uint8_t)(op & 1u), op >= 52, 0, op & 2u ? 2 : 1};
            break;
        case 59:
        case 63: {
            const unsigned xo = (word >> 1) & 1023u;
            if (!ppc_fast_fp_word(word, op)) return 0;
            out->kind = PPC_FAST_FP;
            if (xo == 0 || xo == 32) out->flags = PPC_FAST_RECORD; /* fcmpu, fcmpo */
            out->immediate = word;
            return 1;
        }
        case 60:
            if (!wide || !ppc_fast_vsx_word(word)) return 0;
            out->kind = PPC_FAST_VSX;
            if (((word >> 3) & 7u) == 3u) out->flags = PPC_FAST_RECORD; /* compare forms */
            out->immediate = word;
            return 1;
        case 31: {
            const unsigned xo = (word >> 1) & 1023u;
            indexed = 1;
            switch (xo) {
                case 535: case 567: case 599: case 631: case 663: case 695: case 727: case 759: {
                    const int single = !(xo & 64u);
                    if (rc) return 0;
                    access = (ppc_access){single ? 4 : 8, 0, (xo & 32u) != 0, (xo & 128u) != 0, 0, single ? 1 : 2};
                    break;
                }
                case 855: case 887: case 983:
                    if (rc) return 0;
                    access = (ppc_access){4, xo == 855, 0, xo == 983, 0, 3};
                    break;
                default:
                    if (!wide) return 0;
                    out->d = (uint8_t)(rt | (rc << 5));
                    switch (xo) {
                        case 51: case 115: case 179: case 211: case 243:
                            if (rb) return 0;
                            out->kind = PPC_FAST_VSX_MOVE;
                            out->immediate = word;
                            return 1;
                        case 12: access = (ppc_access){4,0,0,0,0,3}; break;
                        case 76: access = (ppc_access){4,1,0,0,0,3}; break;
                        case 140: access = (ppc_access){4,0,0,1,0,3}; break;
                        case 524: access = (ppc_access){4,0,0,0,0,1}; break;
                        case 588: access = (ppc_access){8,0,0,0,0,2}; break;
                        case 652: access = (ppc_access){4,0,0,1,0,1}; break;
                        case 716: access = (ppc_access){8,0,0,1,0,2}; break;
                        case 844: access = (ppc_access){16,0,0,0,0,2}; break;
                        case 972: access = (ppc_access){16,0,0,1,0,2}; break;
                        default: return 0;
                    }
                    break;
            }
            break;
        }
        default: return 0;
    }
    if (access.update && !ra) return 0;
    out->kind = access.store ? PPC_FAST_FP_STORE : PPC_FAST_FP_LOAD;
    out->size = access.bytes;
    out->flags = (uint8_t)((access.sign ? PPC_FAST_SIGN : 0) | (access.update ? PPC_FAST_UPDATE : 0) |
                 (access.real == 1 ? PPC_FAST_SINGLE : 0) | (indexed ? PPC_FAST_INDEXED : 0));
    return 1;
}

static XXEMUL_ALWAYS_INLINE uint8_t *ppc_fast_data(const xxemul_linux_integer_view *view, uint64_t address, unsigned size, int store)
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

/* A byte holds one CR field so updating it does not depend on the other
 * fields. Pack the architectural CR before returning to the general step. */
static inline void ppc_fast_cr_unpack(uint8_t cr[8], uint32_t value)
{
    for (unsigned i = 0; i < 8u; ++i) cr[i] = (uint8_t)((value >> (28u - 4u * i)) & 15u);
}

static inline uint32_t ppc_fast_cr_pack(const uint8_t cr[8])
{
    uint32_t value = 0;
    for (unsigned i = 0; i < 8u; ++i) value = value << 4u | cr[i];
    return value;
}

static inline uint8_t ppc_fast_relation(uint64_t a, uint64_t b, uint32_t xer, int wide, int sign)
{
    if (!wide) {
        a = (uint32_t)a;
        b = (uint32_t)b;
    }
    if (sign) {
        const uint64_t bias = wide ? UINT64_C(1) << 63u : UINT32_C(1) << 31u;
        a ^= bias;
        b ^= bias;
    }
    return (uint8_t)(2u + 6u * (unsigned)(a < b) + 2u * (unsigned)(a > b) + (xer >> 31u));
}

static inline uint64_t ppc_fast_sum(uint64_t a, uint64_t b, unsigned carry, unsigned high_bit, uint32_t *xer)
{
    const uint64_t result = a + b + carry;
    const uint64_t carries = (a & b) | ((a | b) & ~result);
    *xer = (*xer & ~UINT32_C(0x20000000)) | (uint32_t)((carries >> high_bit) & 1u) << 29u;
    return result;
}

static inline uint64_t ppc_fast_generation(ppc_fast_cache *cache)
{
    if (++cache->generation == 0) {
        memset(cache->block, 0, sizeof(cache->block));
        cache->generation = 1u;
    }
    return cache->generation;
}

static inline uint64_t ppc_fast_code_page(uintptr_t address)
{
    return UINT64_C(1) << ((address >> 12u) & 63u);
}

/* Check the first allocation directly. A host page bitmap filters stores
 * against the remaining spans, including stores through guest aliases. */
static XXEMUL_ALWAYS_INLINE int ppc_fast_code_written(uint64_t pages, const ppc_fast_code_ranges *ranges,
                                                      const uint8_t *data, unsigned size)
{
    const uintptr_t start = (uintptr_t)data, end = (uintptr_t)(data + size);
    if (start < ranges->range[0].high && end > ranges->range[0].low) return 1;
    if (!pages || !(pages & ppc_fast_code_page(start))) return 0;
    for (unsigned i = 1; i < ranges->count; ++i) {
        const ppc_fast_code_range *range = &ranges->range[i];
        if (start < range->high && end > range->low) return 1;
    }
    return 0;
}

static ppc_fast_code_range *ppc_fast_find_code_range(ppc_fast_code_ranges *ranges, const xxemul *e,
                                                    uint64_t pc, const uint8_t *start)
{
    const uintptr_t host = (uintptr_t)start, image = (uintptr_t)e->region_data;
    ppc_fast_code_range *range;

    for (unsigned i = 0; i < ranges->count; ++i) {
        range = &ranges->range[i];
        if (host - range->backing < range->backing_size) return range;
    }
    if (ranges->count == PPC_FAST_CODE_RANGES) return NULL;
    range = &ranges->range[ranges->count++];
    range->low = UINTPTR_MAX;
    range->high = 0;
    if (host - image < e->region_size) {
        range->backing = image;
        range->backing_size = e->region_size;
    } else {
        uint64_t low, high;
        uint8_t *data;
        int writable;
        if (xxemul_linux_fast_range(e->linux_process, pc, &low, &high, &data, &writable)) {
            range->backing = (uintptr_t)data;
            range->backing_size = (uintptr_t)(high - low);
        } else {
            range->backing = host;
            range->backing_size = 4u;
        }
    }
    return range;
}

static void ppc_fast_build(ppc_fast_block *block, uint64_t pc, const uint8_t *start,
                           unsigned capacity, int little, int wide)
{
    unsigned count = 0;
    while (count < capacity) {
        const uint32_t word = xxemul_integer_word(start + 4u * count, little);
        ppc_fast_op *out = &block->op[count];
        if (!ppc_fast_decode(out, word, pc + 4u * count, wide) &&
            !ppc_fast_decode_fp(out, word, wide)) break;
        if (count) {
            ppc_fast_op *previous = out - 1;
            if (out->kind == PPC_FAST_BC_CR && out->a == previous->d &&
                (previous->kind == PPC_FAST_CMP || previous->kind == PPC_FAST_CMPI))
                previous->flags |= PPC_FAST_COMPARE_BRANCH;
            else if (out->kind == PPC_FAST_BC_CTR && previous->kind == PPC_FAST_ADDI) previous->kind = PPC_FAST_ADDI_CTR;
            else if (out->kind == PPC_FAST_MOVE && previous->kind == PPC_FAST_MOVE) previous->kind = PPC_FAST_MOVE_PAIR;
            else if (out->kind == PPC_FAST_ORI && previous->kind == PPC_FAST_ORI) previous->kind = PPC_FAST_ORI_PAIR;
        }
        ++count;
        if (out->kind >= PPC_FAST_B && out->kind <= PPC_FAST_BCTR) break;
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

#define PPC_FAST_INCLUDE_FP 1
#include "xxemul_ppc_run.inc"
#undef PPC_FAST_INCLUDE_FP

#define PPC_FAST_INCLUDE_FP 0
#define PPC_FAST_64LE
#include "xxemul_ppc_run.inc"
#undef PPC_FAST_64LE
#define PPC_FAST_32BE
#include "xxemul_ppc_run.inc"
#undef PPC_FAST_32BE
#undef PPC_FAST_INCLUDE_FP

uint64_t xxemul_ppc_run_fast(xxemul *e, uint64_t limit)
{
    if (e->cpu_id == CDISASM_PPC_CPU_PPC32 && e->decode_mode == 32 && !ppc_little(e))
        return ppc_fast_run_integer32(e, limit);
    if (e->cpu_id == CDISASM_PPC_CPU_PPC64 && e->decode_mode == 64 && ppc_little(e))
        return ppc_fast_run_integer64(e, limit);
    return ppc_fast_run_mixed(e, limit);
}
#endif
