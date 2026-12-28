/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Ordinary Linux integer instructions, including the integer instructions
 * produced by the compressed decoder shared with single stepping. */
#if XXEMUL_ENABLE_ELF
#include "xxemul_ppc_riscv_memory.inc"
#include "xxemul_risc_block.h"

enum { RV_BLOCK_LENGTH = 16, RV_BLOCK_SLOTS = 2048 };

enum rv_block_kind {
    RV_NOP, RV_VALUE, RV_MOVE, RV_MOVEW, RV_ADDI, RV_ADDIW, RV_ADD, RV_ADDW, RV_SUB, RV_XOR, RV_OR, RV_AND,
    RV_XORI, RV_ORI, RV_ANDI, RV_SLLI, RV_SRLI,
    RV_ALUI, RV_ALU, RV_MUL, RV_LOAD, RV_LOAD_BYTE, RV_LOAD_WORD, RV_LOAD_DOUBLE,
    RV_STORE, RV_STORE_BYTE, RV_STORE_WORD, RV_STORE_DOUBLE, RV_JAL, RV_JALR,
    RV_BEQ, RV_BNE, RV_BLT, RV_BGE, RV_BLTU, RV_BGEU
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

uint64_t xxemul_riscv_run_fast(xxemul *e, uint64_t limit)
{
    xxemul_linux_integer_view view;
    xxemul_linux_integer_code code = {1u, NULL};
    uint64_t *const x = e->riscv.x;
    const int wide = e->mode == XXEMUL_MODE_RISCV64;
    const uint64_t address_mask = wide ? UINT64_MAX : UINT32_MAX;
    rv_block *blocks, *block;
    uint64_t pc = e->riscv.pc, done = 0;
    unsigned i = 0u;

    /* Externally supplied states normally have a zero x0. Leave any state
     * that does not to the stepper, which clears it after a successful step. */
    if (!limit || x[0] || (!wide && e->mode != XXEMUL_MODE_RISCV32) || !xxemul_linux_integer_begin(e, &view))
        return 0;
    blocks = xxemul_risc_blocks(e, RV_BLOCK_SLOTS * sizeof(*blocks));
    if (blocks == NULL) return 0;

    while (done < limit) {
        block = &blocks[((pc >> 1) ^ (pc >> 12)) & (RV_BLOCK_SLOTS - 1u)];
        unsigned available, count;
        const uint8_t *start = rv_block_code(e, &view, &code, pc, &available);

        if (start == NULL) break;
        if (block->pc != pc || block->wide != wide || !block->length || block->length > available ||
            memcmp(block->bytes, start, block->length) != 0)
            rv_build_block(block, start, available, pc, wide);
        count = block->count;
        if (!count) break;
        if (limit - done < count) count = (unsigned)(limit - done);

        for (i = 0u; i < count; ++i) {
            const rv_block_op *op = &block->op[i];
            uint64_t value, address, target;
            unsigned width;
            uint8_t *data;

            switch (op->kind) {
                case RV_NOP: break;
                case RV_VALUE: x[op->d] = op->imm; break;
                case RV_MOVE: x[op->d] = x[op->b]; break;
                case RV_MOVEW: x[op->d] = rv_fast_width(x[op->b], 0); break;
                case RV_ADDI: x[op->d] = x[op->a] + op->imm; break;
                case RV_ADDIW: x[op->d] = rv_fast_width(x[op->a] + op->imm, 0); break;
                case RV_ADD: x[op->d] = x[op->a] + x[op->b]; break;
                case RV_ADDW: x[op->d] = rv_fast_width(x[op->a] + x[op->b], 0); break;
                case RV_SUB: value = x[op->a] - x[op->b]; goto write;
                case RV_XOR: value = x[op->a] ^ x[op->b]; goto write;
                case RV_OR: value = x[op->a] | x[op->b]; goto write;
                case RV_AND: value = x[op->a] & x[op->b]; goto write;
                case RV_XORI: value = x[op->a] ^ op->imm; goto write;
                case RV_ORI: value = x[op->a] | op->imm; goto write;
                case RV_ANDI: value = x[op->a] & op->imm; goto write;
                case RV_SLLI:
                    value = x[op->a] << op->imm;
                    x[op->d] = rv_fast_width(value, op->bits == 64u);
                    break;
                case RV_SRLI:
                    value = op->bits == 64u ? x[op->a] >> op->imm : (uint32_t)x[op->a] >> op->imm;
                    x[op->d] = rv_fast_width(value, op->bits == 64u);
                    break;
                case RV_ALUI:
                    x[op->d] = rv_alu(op->funct, op->alternate, rv_fast_width(x[op->a], wide), op->imm, op->bits);
                    break;
                case RV_ALU:
                    x[op->d] = rv_alu(op->funct, op->alternate, rv_fast_width(x[op->a], wide), rv_fast_width(x[op->b], wide), op->bits);
                    break;
                case RV_MUL:
                    x[op->d] = rv_multiply(op->funct, x[op->a], x[op->b], op->bits);
                    break;
                case RV_LOAD_BYTE:
                    address = (x[op->a] + op->imm) & address_mask;
                    data = xxemul_linux_integer_data(&view, address, 1u, 0);
                    if (data == NULL) goto stopped;
                    if (op->d) x[op->d] = *data;
                    break;
                case RV_LOAD_WORD:
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & 3u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 4u, 0);
                    if (data == NULL) goto stopped;
                    if (op->d) x[op->d] = rv_fast_width(xxemul_integer_word(data, 1), 0);
                    break;
                case RV_LOAD_DOUBLE:
                    address = x[op->a] + op->imm;
                    if (address & 7u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 8u, 0);
                    if (data == NULL) goto stopped;
                    if (op->d) x[op->d] = xxemul_integer_load(data, 8u, 1);
                    break;
                case RV_LOAD:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & (width - 1u)) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, width, 0);
                    if (data == NULL) goto stopped;
                    value = xxemul_integer_load(data, width, 1);
                    if (op->d) x[op->d] = op->funct & 4u ? value : rv_sext(value, 8u * width);
                    break;
                case RV_STORE_BYTE:
                    address = (x[op->a] + op->imm) & address_mask;
                    data = xxemul_linux_integer_data(&view, address, 1u, 1);
                    if (data == NULL) goto stopped;
                    *data = (uint8_t)x[op->b];
                    width = 1u;
                    goto stored;
                case RV_STORE_WORD:
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & 3u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 4u, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, 4u, x[op->b], 1);
                    width = 4u;
                    goto stored;
                case RV_STORE_DOUBLE:
                    address = x[op->a] + op->imm;
                    if (address & 7u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 8u, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, 8u, x[op->b], 1);
                    width = 8u;
                    goto stored;
                case RV_STORE:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & (width - 1u)) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, width, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, width, x[op->b], 1);
                stored:
                    if (xxemul_risc_block_written(start, block->length, data, width)) {
                        target = pc + op->end;
                        goto jumped;
                    }
                    break;
                case RV_JALR:
                    target = (x[op->a] + op->imm) & ~UINT64_C(1);
                    goto link;
                case RV_JAL:
                    target = op->imm;
                link:
                    if (op->d) x[op->d] = rv_fast_width(pc + op->end, wide);
                    goto jumped;
                case RV_BEQ:
                    if (!((x[op->a] ^ x[op->b]) & address_mask)) goto taken;
                    break;
                case RV_BNE:
                    if ((x[op->a] ^ x[op->b]) & address_mask) goto taken;
                    break;
                case RV_BLT:
                    if ((int64_t)rv_fast_width(x[op->a], wide) < (int64_t)rv_fast_width(x[op->b], wide)) goto taken;
                    break;
                case RV_BGE:
                    if ((int64_t)rv_fast_width(x[op->a], wide) >= (int64_t)rv_fast_width(x[op->b], wide)) goto taken;
                    break;
                case RV_BLTU:
                    if ((x[op->a] & address_mask) < (x[op->b] & address_mask)) goto taken;
                    break;
                case RV_BGEU:
                    if ((x[op->a] & address_mask) >= (x[op->b] & address_mask)) goto taken;
                    break;
            }
            continue;
        write:
            x[op->d] = rv_fast_width(value, wide);
            continue;
        taken:
            target = op->imm;
        jumped:
            ++i;
            pc = target & address_mask;
            goto next_block;
        }
        pc = (pc + block->op[i - 1u].end) & address_mask;
    next_block:
        done += i;
        i = 0u;
    }
    goto complete;
stopped:
    /* The failing operation has made no changes. Its offset is the end
     * of the last instruction completed in this block. */
    if (i) pc = (pc + block->op[i - 1u].end) & address_mask;
    done += i;
complete:
    if (done) {
        e->riscv.pc = pc;
        xxemul_linux_integer_end(e);
    }
    return done;
}
#endif
