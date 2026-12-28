/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Ordinary Linux instructions. The compressed decoder and floating-point
 * arithmetic are shared with single stepping. */
#if XXEMUL_ENABLE_ELF
#include "xxemul_ppc_riscv_memory.inc"
#include "xxemul_risc_block.h"

enum { RV_BLOCK_LENGTH = 16, RV_BLOCK_SLOTS = 2048 };

enum rv_block_kind {
    RV_NOP, RV_VALUE, RV_MOVE, RV_MOVEW, RV_ADDI, RV_ADDIW, RV_ADD, RV_ADDW, RV_SUB, RV_XOR, RV_OR, RV_AND,
    RV_XORI, RV_ORI, RV_ANDI, RV_SLLI, RV_SRLI,
    RV_ALUI, RV_ALU, RV_MUL, RV_LOAD, RV_LOAD_BYTE, RV_LOAD_WORD, RV_LOAD_DOUBLE,
    RV_STORE, RV_STORE_BYTE, RV_STORE_WORD, RV_STORE_DOUBLE, RV_JAL, RV_JALR,
    RV_BEQ, RV_BNE, RV_BLT, RV_BGE, RV_BLTU, RV_BGEU,
    RV_FLOAD, RV_FSTORE, RV_FP, RV_FP_INT, RV_FP_FUSED
};

typedef struct {
    uint64_t imm;
    uint8_t kind, d, a, b, funct, bits, alternate, end;
} rv_block_op;

typedef struct {
    rv_block_op op[RV_BLOCK_LENGTH];
    uint64_t pc;
    uint8_t wide, count, length;
    uint8_t bytes[RV_BLOCK_LENGTH * 4];
} rv_block;

static inline uint64_t rv_fast_width(uint64_t value, int wide)
{
    return wide ? value : (uint64_t)(int64_t)(int32_t)value;
}

static int rv_decode_block_op(rv_block_op *op, uint32_t word, uint64_t pc, int wide)
{
    const unsigned size = (word & 3u) == 3u ? 4u : 2u, bits = wide ? 64u : 32u;
    unsigned opcode, funct3, funct7;

    if (size == 2u) word = rv_expand((uint16_t)word, wide);
    opcode = word & 127u;
    funct3 = (word >> 12) & 7u;
    funct7 = word >> 25;
    op->d = (uint8_t)((word >> 7) & 31u);
    op->a = (uint8_t)((word >> 15) & 31u);
    op->b = (uint8_t)((word >> 20) & 31u);
    op->funct = (uint8_t)funct3;
    op->bits = (uint8_t)bits;
    op->alternate = (uint8_t)(funct7 != 0u);
    op->imm = rv_sext(word >> 20, 12u);

    switch (opcode) {
        case 0x37:
        case 0x17: {
            const uint64_t upper = rv_sext(word & UINT32_C(0xfffff000), 32u);
            op->kind = RV_VALUE;
            op->imm = opcode == 0x37 ? upper : rv_fast_width(pc + upper, wide);
            break;
        }
        case 0x6f:
            op->kind = RV_JAL;
            op->imm = pc + rv_sext((word >> 31) << 20 | (word & 0xff000u) | (word >> 9 & 0x800u) | (word >> 20 & 0x7feu), 21u);
            return 1;
        case 0x67:
            if (funct3) return 0;
            op->kind = RV_JALR;
            return 1;
        case 0x63: {
            static const uint8_t branches[] = {RV_BEQ, RV_BNE, 0, 0, RV_BLT, RV_BGE, RV_BLTU, RV_BGEU};
            if (!branches[funct3]) return 0;
            op->kind = branches[funct3];
            op->imm = pc + rv_sext((word >> 31) << 12 | (word << 4 & 0x800u) | (word >> 20 & 0x7e0u) | (word >> 7 & 0x1eu), 13u);
            return 1;
        }
        case 0x03:
            if (funct3 == 7u || (!wide && (funct3 == 3u || funct3 == 6u))) return 0;
            op->kind = funct3 == 2u ? RV_LOAD_WORD : funct3 == 3u ? RV_LOAD_DOUBLE : funct3 == 4u ? RV_LOAD_BYTE : RV_LOAD;
            op->bits = (uint8_t)(1u << (funct3 & 3u));
            return 1;
        case 0x23:
            if (funct3 > (wide ? 3u : 2u)) return 0;
            op->kind = funct3 == 0u ? RV_STORE_BYTE : funct3 == 2u ? RV_STORE_WORD : funct3 == 3u ? RV_STORE_DOUBLE : RV_STORE;
            op->bits = (uint8_t)(1u << funct3);
            op->imm = rv_sext(funct7 << 5 | op->d, 12u);
            return 1;
        case 0x07:
        case 0x27:
            if (funct3 != 2u && funct3 != 3u) return 0;
            op->bits = (uint8_t)(1u << funct3);
            if (opcode == 0x07) op->kind = RV_FLOAD;
            else {
                op->kind = RV_FSTORE;
                op->imm = rv_sext(funct7 << 5 | op->d, 12u);
            }
            return 1;
        case 0x53: {
            const unsigned format = funct7 & 3u, operation = funct7 >> 2;
            const unsigned rm = funct3 == 7u ? 0u : funct3;
            if (format > 1u || !rv_fp_valid(operation, op->b, funct3, rm, (int)format, wide)) return 0;
            op->kind = rv_fp_writes_integer(operation) ? RV_FP_INT : RV_FP;
            op->alternate = (uint8_t)format;
            op->bits = (uint8_t)operation;
            op->funct = (uint8_t)rm;
            return 1;
        }
        case 0x43:
        case 0x47:
        case 0x4b:
        case 0x4f:
            if ((funct7 & 3u) > 1u || funct3 == 5u || funct3 == 6u) return 0;
            op->kind = RV_FP_FUSED;
            op->alternate = (uint8_t)(funct7 & 1u);
            op->bits = (uint8_t)((opcode >> 2) & 3u);
            op->funct = funct3 == 7u ? 0u : (uint8_t)funct3;
            op->imm = funct7 >> 2;
            return 1;
        case 0x13:
        case 0x1b:
            if (opcode == 0x1b) {
                if (!wide || (funct3 != 0u && funct3 != 1u && funct3 != 5u)) return 0;
                op->bits = 32u;
            }
            if (funct3 == 1u || funct3 == 5u) {
                const unsigned mask = op->bits - 1u, rest = (word >> 20) & ~mask;
                if (rest && !(funct3 == 5u && rest == 0x400u)) return 0;
                op->imm = (word >> 20) & mask;
                op->alternate = (uint8_t)(rest != 0u);
            } else op->alternate = 0u;
            if (!funct3)
                op->kind = !op->a ? RV_VALUE : op->bits == 64u ? RV_ADDI : RV_ADDIW;
            else if (funct3 == 1u) op->kind = RV_SLLI;
            else if (funct3 == 5u && !op->alternate) op->kind = RV_SRLI;
            else if (funct3 == 4u) op->kind = RV_XORI;
            else if (funct3 == 6u) op->kind = RV_ORI;
            else if (funct3 == 7u) op->kind = RV_ANDI;
            else op->kind = RV_ALUI;
            break;
        case 0x33:
        case 0x3b:
            if (opcode == 0x3b) {
                if (!wide || (funct7 == 1u ? funct3 && funct3 < 4u : funct3 != 0u && funct3 != 1u && funct3 != 5u)) return 0;
                op->bits = 32u;
            }
            if (funct7 == 1u) op->kind = RV_MUL;
            else if (!funct7 || (funct7 == 0x20u && (funct3 == 0u || funct3 == 5u))) {
                static const uint8_t alu[] = {RV_ADD, RV_ALU, RV_ALU, RV_ALU, RV_XOR, RV_ALU, RV_OR, RV_AND};
                op->kind = alu[funct3];
                if (!funct3) {
                    if (funct7) op->kind = opcode == 0x33 ? RV_SUB : RV_ALU;
                    else if (!op->a) op->kind = op->bits == 64u ? RV_MOVE : RV_MOVEW;
                    else op->kind = op->bits == 64u ? RV_ADD : RV_ADDW;
                }
            } else return 0;
            break;
        case 0x0f:
            if ((word & UINT32_C(0xf00fffff)) != 0x0fu && word != 0x100fu) return 0;
            op->kind = RV_NOP;
            return 1;
        default: return 0;
    }
    if (!op->d) op->kind = RV_NOP;
    return 1;
}

static void rv_build_block(rv_block *block, const uint8_t *start, unsigned available, uint64_t pc, int wide)
{
    unsigned count = 0u, length = 0u;
    while (count < RV_BLOCK_LENGTH && available - length >= 2u) {
        const uint8_t *p = start + length;
        const unsigned size = (p[0] & 3u) == 3u ? 4u : 2u;
        uint32_t word;
        rv_block_op *op = &block->op[count];
        if (size > available - length) break;
        word = size == 4u ? xxemul_integer_word(p, 1) : (uint32_t)xxemul_integer_load(p, 2u, 1);
        if (!rv_decode_block_op(op, word, pc + length, wide)) break;
        length += size;
        op->end = (uint8_t)length;
        ++count;
        if (op->kind == RV_JAL || op->kind == RV_JALR || (!wide && pc > UINT32_MAX)) break;
    }
    block->pc = pc;
    block->wide = (uint8_t)wide;
    block->count = (uint8_t)count;
    block->length = (uint8_t)length;
    memcpy(block->bytes, start, length);
}

/* Resolve the bytes anew on entry. The current page is reusable, but a
 * partial page only guarantees contiguous memory for the first instruction. */
static inline const uint8_t *rv_block_code(const xxemul *e, const xxemul_linux_integer_view *view,
                                           xxemul_linux_integer_code *code, uint64_t pc, unsigned *available)
{
    const unsigned offset = (unsigned)pc & 4095u;
    const uint64_t page = pc - offset;
    const uint8_t *start;
    if (pc & 1u) return NULL;
    if (code->tag != page) {
        start = xxemul_linux_integer_code_lookup(e, view, code, pc, 2u);
        if (start == NULL) return NULL;
        if (code->tag != page) {
            *available = 2u;
            if ((start[0] & 3u) == 3u) {
                *available = 4u;
                return xxemul_linux_integer_fetch(e, view, code, pc, 4u);
            }
            return start;
        }
    }
    *available = 4096u - offset;
    return code->data + offset;
}

#define RV_BLOCK_RUN rv_run_fast64
#define RV_BLOCK_WIDE 1
#include "xxemul_riscv_fast_run.inc"
#undef RV_BLOCK_WIDE
#undef RV_BLOCK_RUN

#define RV_BLOCK_RUN rv_run_fast32
#define RV_BLOCK_WIDE 0
#include "xxemul_riscv_fast_run.inc"
#undef RV_BLOCK_WIDE
#undef RV_BLOCK_RUN

uint64_t xxemul_riscv_run_fast(xxemul *e, uint64_t limit)
{
    /* The stepper clears x0 after a successful instruction. */
    if (!limit || e->riscv.x[0]) return 0;
    if (e->mode == XXEMUL_MODE_RISCV64) return rv_run_fast64(e, limit);
    if (e->mode == XXEMUL_MODE_RISCV32) return rv_run_fast32(e, limit);
    return 0;
}
#endif
