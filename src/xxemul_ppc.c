/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include "platforms/linux/xxemul_linux.h"
#include <cdisasm/cdisasm_ppc.h>
#include <string.h>

static uint64_t address_width(const xxemul *e, uint64_t address)
{
    return e->decode_mode == 64 ? address : (uint32_t)address;
}

static uint64_t register_width(const xxemul *e, uint64_t value)
{
    return cdisasm_ppc_cpu_features(e->cpu_id) & CDISASM_PPC_FEATURE_64 ? value : (uint32_t)value;
}

void xxemul_ppc_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    e->ppc.pc = entry;
    e->ppc.gpr[1] = address_width(e, stack_top & ~UINT64_C(15));
}

static xxemul_status decode(xxemul *e, cdisasm_ppc_instruction *insn)
{
    uint8_t bytes[CDISASM_PPC_MAX_LENGTH];
    int vle = (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) != 0;
    size_t count;
    if (e->ppc.pc & (vle ? 1u : 3u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    count = xxemul_fetch_bytes(e, e->ppc.pc, bytes, sizeof(bytes));
    if (count < (vle ? 2u : 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!cdisasm_ppc_decode(e->cpu_id, e->decode_mode, bytes, count, e->ppc.pc, &e->decode_flags, insn)) return XXEMUL_STATUS_DECODE_ERROR;
    return XXEMUL_STATUS_OK;
}

size_t xxemul_ppc_format_current(xxemul *e, char *buffer, size_t size)
{
    cdisasm_ppc_instruction insn;
    if (decode(e, &insn) != XXEMUL_STATUS_OK) return 0;
    return cdisasm_ppc_format(&insn, CDISASM_PPC_FORMAT_REGISTER_NAMES, buffer, size);
}

/* Sign and width are properties of the integer memory mnemonic. The
 * decoder supplies EA operands, scaled offsets, element size and writeback. */
static xxemul_status transfer(xxemul *e, const cdisasm_ppc_instruction *insn, int sign, int reverse)
{
    const cdisasm_ppc_operand *reg = &insn->operand[0], *mem = &insn->operand[1];
    uint64_t value = e->ppc.gpr[reg->reg];
    uint64_t base = mem->zero_base ? 0 : e->ppc.gpr[mem->base];
    uint64_t offset = mem->has_index ? e->ppc.gpr[mem->index] : (uint64_t)mem->disp;
    uint64_t address = address_width(e, base + offset);
    uint8_t bytes[8];
    int little = ((e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_LITTLE_ENDIAN) != 0) ^ reverse;
    unsigned i, width = mem->size;
    xxemul_status status;
    if (reg->type != CDISASM_PPC_OP_GPR || !width || width > sizeof(bytes)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (reg->access & CDISASM_PPC_ACCESS_WRITE) {
        status = xxemul_read_memory(e, address, bytes, width);
        if (status != XXEMUL_STATUS_OK) return status;
        value = 0;
        for (i = 0; i < width; ++i) value = (value << 8) | bytes[little ? width - 1 - i : i];
        if (sign) value = xxemul_sign_extend(value, (uint8_t)width);
        e->ppc.gpr[reg->reg] = register_width(e, value);
    } else {
        for (i = 0; i < width; ++i) bytes[little ? i : width - 1 - i] = (uint8_t)(value >> (8u * i));
        status = xxemul_write_memory(e, address, bytes, width);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, width, !(reg->access & CDISASM_PPC_ACCESS_WRITE));
    if (mem->flags & CDISASM_PPC_OPERAND_UPDATE) e->ppc.gpr[mem->base] = address;
    return XXEMUL_STATUS_OK;
}

static void compare(xxemul_ppc_state *r, unsigned field, uint64_t a, uint64_t b, int wide, int sign)
{
    unsigned shift = 28u - 4u * field;
    unsigned relation;
    if (!wide) {
        a = (uint32_t)a;
        b = (uint32_t)b;
    }
    if (sign) {
        uint64_t sign_bit = UINT64_C(1) << (wide ? 63 : 31);
        a ^= sign_bit;
        b ^= sign_bit;
    }
    relation = a < b ? 8u : a > b ? 4u : 2u;
    r->cr = (r->cr & ~(UINT32_C(15) << shift)) | ((relation | (r->xer >> 31)) << shift);
}

static int branch_condition(xxemul *e, unsigned bo, unsigned bi)
{
    int ctr_ok = 1;
    if (!(bo & 4u)) {
        e->ppc.ctr = register_width(e, e->ppc.ctr - 1);
        ctr_ok = (address_width(e, e->ppc.ctr) != 0) != ((bo & 2u) != 0);
    }
    return ctr_ok && ((bo & 16u) || ((e->ppc.cr >> (31u - bi)) & 1u) == ((bo >> 3) & 1u));
}

/* ---- The classic instruction set, from the word itself ------------------ */

#include "xxemul_ppc_fp.h"

static uint64_t ppc_mask(unsigned mb, unsigned me)
{
    const uint64_t from = UINT64_MAX >> mb, to = UINT64_MAX << (63u - me);
    return mb <= me ? from & to : from | to;
}
static uint64_t ppc_turn(uint64_t v, unsigned n)
{
    return n ? v << n | v >> (64u - n) : v;
}
/* The low word turned, in both halves. */
static uint64_t ppc_turn_word(uint64_t v, unsigned n)
{
    const uint32_t w = (uint32_t)v, r = n ? w << n | w >> (32u - n) : w;
    return (uint64_t)r << 32 | r;
}
static unsigned ppc_ones(uint64_t v)
{
    unsigned n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}
static unsigned ppc_leading(uint64_t v, unsigned bits)
{
    unsigned n = 0;
    while (n < bits && !(v >> (bits - 1u - n) & 1u)) n++;
    return n;
}
static unsigned ppc_trailing(uint64_t v, unsigned bits)
{
    unsigned n = 0;
    while (n < bits && !(v >> n & 1u)) n++;
    return n;
}
/* Classic integer arithmetic. Subtraction is B + ~A + carry, so CA
 * means no borrow. OE updates OV and latches SO before Rc samples it. */
static uint64_t ppc_sum(xxemul *e, uint64_t left, uint64_t right, unsigned carry, int update_ca, int oe)
{
    uint64_t result = left + right + carry;
    uint64_t sign = e->decode_mode == 64 ? UINT64_C(1) << 63 : UINT64_C(1) << 31;
    if (update_ca) {
        uint64_t carries = (left & right) | ((left | right) & ~result);
        e->ppc.xer = (e->ppc.xer & ~UINT32_C(0x20000000)) | ((carries & sign) ? UINT32_C(0x20000000) : 0);
    }
    if (oe) {
        uint64_t overflow = (left ^ result) & (right ^ result);
        e->ppc.xer &= ~UINT32_C(0x40000000);
        if (overflow & sign) e->ppc.xer |= UINT32_C(0xc0000000);
    }
    return result;
}

static void ppc_carry(xxemul *e, int set)
{
    e->ppc.xer = (e->ppc.xer & ~UINT32_C(0x20000000)) | (set ? UINT32_C(0x20000000) : 0);
}
static unsigned ppc_bit(const xxemul *e, unsigned bi)
{
    return e->ppc.cr >> (31u - bi) & 1u;
}
static void ppc_set_bit(xxemul *e, unsigned bi, unsigned v)
{
    e->ppc.cr = (e->ppc.cr & ~(UINT32_C(1) << (31u - bi))) | (uint32_t)(v & 1u) << (31u - bi);
}
static void ppc_field(xxemul *e, unsigned field, unsigned value)
{
    const unsigned shift = 28u - 4u * field;
    e->ppc.cr = (e->ppc.cr & ~(UINT32_C(15) << shift)) | (uint32_t)value << shift;
}
static int ppc_little(const xxemul *e)
{
    return (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_LITTLE_ENDIAN) != 0;
}
static xxemul_status ppc_load(xxemul *e, uint64_t address, unsigned width, int reverse, uint64_t *value)
{
    uint8_t bytes[8];
    const int little = ppc_little(e) ^ reverse;
    xxemul_status status = xxemul_read_memory(e, address_width(e, address), bytes, width);
    if (status != XXEMUL_STATUS_OK) return status;
    *value = 0;
    for (unsigned i = 0; i < width; ++i) *value = *value << 8 | bytes[little ? width - 1 - i : i];
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address_width(e, address), width, 1);
    return XXEMUL_STATUS_OK;
}
static xxemul_status ppc_store(xxemul *e, uint64_t address, unsigned width, int reverse, uint64_t value)
{
    uint8_t bytes[8];
    const int little = ppc_little(e) ^ reverse;
    for (unsigned i = 0; i < width; ++i) bytes[little ? i : width - 1 - i] = (uint8_t)(value >> (8u * i));
    xxemul_status status = xxemul_write_memory(e, address_width(e, address), bytes, width);
    if (status == XXEMUL_STATUS_OK && e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address_width(e, address), width, 0);
    return status;
}
/* What an integer memory instruction does: bytes, sign, update, a store. */
typedef struct ppc_access {
    uint8_t bytes, sign, update, store, reverse, real; /* real: 1 a single, 2 a double, 3 a word of the register's bits */
} ppc_access;
static xxemul_status ppc_memory(xxemul *e, uint32_t word, ppc_access m, int indexed, int64_t offset)
{
    xxemul_ppc_state *r = &e->ppc;
    const unsigned rt = word >> 21 & 31u, ra = word >> 16 & 31u, rb = word >> 11 & 31u;
    const uint64_t base = ra || m.update ? r->gpr[ra] : 0, address = address_width(e, base + (indexed ? r->gpr[rb] : (uint64_t)offset));
    uint64_t value;
    xxemul_status status;
    if (m.store) {
        if (m.real) value = ppc_fp_store_vsr(e->ppc_vsr[rt], m.real == 1);
        else value = r->gpr[rt];
        status = ppc_store(e, address, m.bytes, m.reverse, value);
        if (status != XXEMUL_STATUS_OK) return status;
    } else {
        status = ppc_load(e, address, m.bytes, m.reverse, &value);
        if (status != XXEMUL_STATUS_OK) return status;
        if (m.sign) value = xxemul_sign_extend(value, m.bytes);
        if (m.real) ppc_fp_load_vsr(e->ppc_vsr[rt], value, m.real == 1);
        else r->gpr[rt] = register_width(e, value);
    }
    if (m.update) r->gpr[ra] = address;
    return XXEMUL_STATUS_OK;
}

static xxemul_status execute_classic(xxemul *e, uint32_t word, uint64_t *next)
{
    xxemul_ppc_state *r = &e->ppc;
    const uint32_t major = word >> 26, xo = (word >> 1) & 1023u;
    const unsigned rt = (word >> 21) & 31u, ra = (word >> 16) & 31u, rb = (word >> 11) & 31u;
    const int wide = e->decode_mode == 64;
    const uint64_t a = r->gpr[ra], b = r->gpr[rb], s = r->gpr[rt];
    const unsigned carry = r->xer >> 29 & 1u;
    const int oe = (xo & 512u) != 0;
    uint64_t imm = (uint64_t)(int64_t)(int16_t)word, result = 0;
    unsigned dest = rt;
    int record = 0;
    switch (major) {
        case 7: result = a * imm; break;                 /* mulli */
        case 8: result = ppc_sum(e, ~a, imm, 1, 1, 0); break;  /* subfic */
        case 12:
        case 13: /* addic, addic. */
            result = ppc_sum(e, a, imm, 0, 1, 0);
            record = major == 13;
            break;
        case 14:
        case 15: result = (ra ? a : 0) + (major == 15 ? imm << 16 : imm); break;
        case 10:
        case 11: compare(r, (word >> 23) & 7u, a, major == 11 ? imm : word & 0xffffu, (word >> 21) & 1u, major == 11); return XXEMUL_STATUS_OK;
        case 16:
        case 18:
        case 19: {
            const uint64_t fallthrough = *next, here = *next - 4;
            uint64_t target;
            /* isync ends a cached run. Execution here is already ordered
             * and the next instruction will be fetched again. */
            if (word == UINT32_C(0x4c00012c)) return XXEMUL_STATUS_OK;
            if (major == 19 && xo != 16 && xo != 528) {
                const unsigned x = ppc_bit(e, ra), y = ppc_bit(e, rb);
                switch (xo) {
                    case 0: ppc_field(e, rt >> 2, r->cr >> (28u - 4u * (ra >> 2)) & 15u); return XXEMUL_STATUS_OK; /* mcrf */
                    case 33: ppc_set_bit(e, rt, ~(x | y)); return XXEMUL_STATUS_OK;
                    case 129: ppc_set_bit(e, rt, x & ~y); return XXEMUL_STATUS_OK;
                    case 193: ppc_set_bit(e, rt, x ^ y); return XXEMUL_STATUS_OK;
                    case 225: ppc_set_bit(e, rt, ~(x & y)); return XXEMUL_STATUS_OK;
                    case 257: ppc_set_bit(e, rt, x & y); return XXEMUL_STATUS_OK;
                    case 289: ppc_set_bit(e, rt, ~(x ^ y)); return XXEMUL_STATUS_OK;
                    case 417: ppc_set_bit(e, rt, x | ~y); return XXEMUL_STATUS_OK;
                    case 449: ppc_set_bit(e, rt, x | y); return XXEMUL_STATUS_OK;
                    default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
            }
            if (major == 18) target = (word & 2u ? 0 : here) + (uint64_t)((int64_t)((uint64_t)(word & 0x03fffffcu) << 38) >> 38);
            else if (major == 16) target = (word & 2u ? 0 : here) + (uint64_t)(int64_t)(int16_t)(word & 0xfffcu);
            else target = (xo == 16 ? r->lr : r->ctr) & ~UINT64_C(3);
            if (major == 18 || branch_condition(e, major == 19 && xo == 528 ? rt | 4u : rt, ra)) *next = address_width(e, target);
            if (word & 1u) r->lr = fallthrough;
            return XXEMUL_STATUS_OK;
        }
        case 20:
        case 21:
        case 23: { /* rlwimi, rlwinm, rlwnm */
            const unsigned n = major == 23 ? (unsigned)b & 31u : rb, mb = word >> 6 & 31u, me = word >> 1 & 31u;
            const uint64_t mask = ppc_mask(mb + 32u, me + 32u), turned = ppc_turn_word(s, n);
            dest = ra;
            result = major == 20 ? (turned & mask) | (a & ~mask) : turned & mask;
            record = (int)(word & 1u);
            break;
        }
        case 30: {
            const unsigned sh = rb | (word >> 1 & 1u) << 5, mb = (word >> 6 & 31u) | (word & 0x20u);
            if (!wide) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            dest = ra;
            record = (int)(word & 1u);
            if (word & 0x10u) {
                const uint64_t turned = ppc_turn(s, (unsigned)b & 63u);
                if ((word >> 1 & 15u) == 8u) result = turned & ppc_mask(mb, 63);
                else if ((word >> 1 & 15u) == 9u) result = turned & ppc_mask(0, mb);
                else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                break;
            }
            switch (word >> 2 & 7u) {
                case 0: result = ppc_turn(s, sh) & ppc_mask(mb, 63); break;
                case 1: result = ppc_turn(s, sh) & ppc_mask(0, mb); break;
                case 2: result = ppc_turn(s, sh) & ppc_mask(mb, 63u - sh); break;
                case 3: {
                    const uint64_t mask = ppc_mask(mb, 63u - sh);
                    result = (ppc_turn(s, sh) & mask) | (a & ~mask);
                    break;
                }
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        }
        case 24:
        case 25:
        case 26:
        case 27:
        case 28:
        case 29: /* ori[s], xori[s], andi[s]. */
            imm = (uint64_t)(word & 0xffffu) << (major & 1u ? 16u : 0u);
            dest = ra;
            if (major < 26) result = s | imm;
            else if (major < 28) result = s ^ imm;
            else {
                result = s & imm;
                record = 1;
            }
            break;
        case 32:
        case 33:
        case 34:
        case 35:
        case 36:
        case 37:
        case 38:
        case 39:
        case 40:
        case 41:
        case 42:
        case 43:
        case 44:
        case 45: {
            static const uint8_t bytes[14] = {4, 4, 1, 1, 4, 4, 1, 1, 2, 2, 2, 2, 2, 2};
            ppc_access m = {bytes[major - 32], major == 42 || major == 43, major & 1u, (major >= 36 && major < 40) || major >= 44, 0, 0};
            if (m.update && (!ra || (!m.store && ra == rt))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return ppc_memory(e, word, m, 0, (int16_t)word);
        }
        case 46:
        case 47: { /* lmw, stmw */
            uint64_t at = (ra ? a : 0) + imm, value = 0;
            for (unsigned k = rt; k < 32; ++k, at += 4) {
                xxemul_status status = major == 46 ? ppc_load(e, at, 4, 0, &value) : ppc_store(e, at, 4, 0, r->gpr[k]);
                if (status != XXEMUL_STATUS_OK) return status;
                if (major == 46) r->gpr[k] = value;
            }
            return XXEMUL_STATUS_OK;
        }
        case 48:
        case 49:
        case 50:
        case 51:
        case 52:
        case 53:
        case 54:
        case 55: {
            ppc_access m = {major & 2u ? 8 : 4, 0, major & 1u, major >= 52, 0, major & 2u ? 2 : 1};
            if (m.update && !ra) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return ppc_memory(e, word, m, 0, (int16_t)word);
        }
        case 58:
        case 62: { /* ld, ldu, lwa; std, stdu */
            const unsigned kind = word & 3u;
            ppc_access m = {major == 58 && kind == 2 ? 4 : 8, major == 58 && kind == 2, kind == 1, major == 62, 0, 0};
            if (!wide || kind == 3 || (major == 62 && kind == 2) || (m.update && (!ra || (!m.store && ra == rt)))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return ppc_memory(e, word, m, 0, (int16_t)(word & 0xfffcu));
        }
        case 59:
        case 63:
        case 60: {
            fenv_t saved;
            xxemul_status status;
            ppc_fp_begin(e, &saved);
            status = major == 60 ? ppc_vsx_execute(e, word) : ppc_fp_execute(e, word);
            ppc_fp_end(e, &saved);
            if (major != 60 && (word & 1u) && status == XXEMUL_STATUS_OK)
                r->cr = (r->cr & ~UINT32_C(0x0f000000)) | ((e->ppc_fpscr >> 4) & UINT32_C(0x0f000000));
            return status;
        }
        case 4: return ppc_vmx_execute(e, word);
        case 31:
            record = (int)(word & 1u);
            if ((xo & 31u) == 15u) { /* isel */
                result = ppc_bit(e, word >> 6 & 31u) ? (ra ? a : 0) : b;
                record = 0;
                break;
            }
            if ((xo >> 1) == 413u) { /* sradi */
                const unsigned n = rb | (word >> 1 & 1u) << 5;
                if (!wide) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                dest = ra;
                result = (uint64_t)((int64_t)s >> n);
                ppc_carry(e, (int64_t)s < 0 && n && (s & (UINT64_MAX >> (64u - n))));
                break;
            }
            switch (xo) {
                case 0:
                case 32: compare(r, (word >> 23) & 7u, a, b, (word >> 21) & 1u, xo == 0); return XXEMUL_STATUS_OK;
                case 4: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* tw: a trap */
                case 266: case 778: result = ppc_sum(e, a, b, 0, 0, oe); break;           /* add */
                case 40:  case 552: result = ppc_sum(e, ~a, b, 1, 0, oe); break;          /* subf */
                case 104: case 616: result = ppc_sum(e, ~a, 0, 1, 0, oe); break;          /* neg */
                case 10:  case 522: result = ppc_sum(e, a, b, 0, 1, oe); break;           /* addc */
                case 138: case 650: result = ppc_sum(e, a, b, carry, 1, oe); break;       /* adde */
                case 202: case 714: result = ppc_sum(e, a, 0, carry, 1, oe); break;       /* addze */
                case 234: case 746: result = ppc_sum(e, a, UINT64_MAX, carry, 1, oe); break; /* addme */
                case 8:   case 520: result = ppc_sum(e, ~a, b, 1, 1, oe); break;          /* subfc */
                case 136: case 648: result = ppc_sum(e, ~a, b, carry, 1, oe); break;      /* subfe */
                case 200: case 712: result = ppc_sum(e, ~a, 0, carry, 1, oe); break;      /* subfze */
                case 232: case 744: result = ppc_sum(e, ~a, UINT64_MAX, carry, 1, oe); break; /* subfme */
                case 235: result = (uint64_t)((int64_t)(int32_t)a * (int64_t)(int32_t)b); break; /* mullw */
                case 233: result = a * b; break;
                case 75: result = (uint64_t)(int64_t)(int32_t)(((int64_t)(int32_t)a * (int64_t)(int32_t)b) >> 32); break; /* mulhw */
                case 11: result = ((uint64_t)(uint32_t)a * (uint32_t)b) >> 32; break;                                    /* mulhwu */
                case 73:
                case 9: { /* mulhd, mulhdu */
                    const uint64_t a0 = (uint32_t)a, a1 = a >> 32, b0 = (uint32_t)b, b1 = b >> 32;
                    const uint64_t middle = a1 * b0 + (a0 * b0 >> 32), other = a0 * b1 + (uint32_t)middle;
                    result = a1 * b1 + (middle >> 32) + (other >> 32);
                    if (xo == 73) result -= ((int64_t)a < 0 ? b : 0) + ((int64_t)b < 0 ? a : 0);
                    break;
                }
                case 491: /* divw: a zero divisor leaves the result undefined */
                    if (!(uint32_t)b || ((uint32_t)a == 0x80000000u && (uint32_t)b == 0xffffffffu)) result = 0;
                    else result = (uint64_t)(int64_t)((int32_t)a / (int32_t)b);
                    break;
                case 459: result = (uint32_t)b ? (uint32_t)a / (uint32_t)b : 0; break;
                case 489:
                    if (!b || (a == UINT64_C(0x8000000000000000) && b == UINT64_MAX)) result = 0;
                    else result = (uint64_t)((int64_t)a / (int64_t)b);
                    break;
                case 457: result = b ? a / b : 0; break;
                case 52: case 116: case 20: case 84: { /* lbarx, lharx, lwarx, ldarx */
                    const unsigned size = xo == 52 ? 1u : xo == 116 ? 2u : xo == 20 ? 4u : 8u;
                    const uint64_t address = address_width(e, (ra ? a : 0) + b);
                    xxemul_status status;
                    if (size == 8u && !wide) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    status = ppc_load(e, address, size, 0, &result);
                    if (status != XXEMUL_STATUS_OK) return status;
                    /* One machine runs at a time, so PowerPC shares the reservation with MIPS64. */
                    e->mips64_reservation = address;
                    e->mips64_reservation_size = size;
                    e->mips64_reservation_valid = 1;
                    record = 0;
                    break;
                }
                case 694: case 726: case 150: case 214: { /* stbcx., sthcx., stwcx., stdcx. */
                    const unsigned size = xo == 694 ? 1u : xo == 726 ? 2u : xo == 150 ? 4u : 8u;
                    const uint64_t address = address_width(e, (ra ? a : 0) + b);
                    const int held = e->mips64_reservation_valid && e->mips64_reservation == address && e->mips64_reservation_size == size;
                    if (!record || (size == 8u && !wide)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    if (held) {
                        xxemul_status status = ppc_store(e, address, size, 0, s);
                        if (status != XXEMUL_STATUS_OK) return status;
                    }
                    e->mips64_reservation_valid = 0;
                    ppc_field(e, 0, (held ? 2u : 0u) | (r->xer >> 31 & 1u));
                    return XXEMUL_STATUS_OK;
                }
                case 598: case 854: case 54: case 86: case 246: case 278: case 982:
                    return XXEMUL_STATUS_OK; /* sync, eieio and the cache hints: memory is always in order */
                case 28: dest = ra; result = s & b; break;
                case 60: dest = ra; result = s & ~b; break;
                case 444: dest = ra; result = s | b; break;
                case 412: dest = ra; result = s | ~b; break;
                case 316: dest = ra; result = s ^ b; break;
                case 476: dest = ra; result = ~(s & b); break;
                case 124: dest = ra; result = ~(s | b); break;
                case 284: dest = ra; result = ~(s ^ b); break;
                case 24: dest = ra; result = (b & 32u) ? 0 : (uint32_t)((uint32_t)s << (b & 31u)); break;
                case 536: dest = ra; result = (b & 32u) ? 0 : (uint32_t)s >> (b & 31u); break;
                case 27: dest = ra; result = (b & 64u) ? 0 : s << (b & 63u); break;
                case 539: dest = ra; result = (b & 64u) ? 0 : s >> (b & 63u); break;
                case 792:
                case 824: { /* sraw, srawi */
                    const unsigned n = xo == 824 ? rb : (unsigned)b & 63u;
                    const int32_t v = (int32_t)s;
                    dest = ra;
                    result = (uint64_t)(int64_t)(n > 31 ? v >> 31 : v >> n);
                    ppc_carry(e, v < 0 && n && (n > 31 || ((uint32_t)v & (UINT32_MAX >> (32u - n)))));
                    break;
                }
                case 794: { /* srad */
                    const unsigned n = (unsigned)b & 127u;
                    dest = ra;
                    result = (uint64_t)(n > 63 ? (int64_t)s >> 63 : (int64_t)s >> n);
                    ppc_carry(e, (int64_t)s < 0 && n && (n > 63 || (s & (UINT64_MAX >> (64u - n)))));
                    break;
                }
                case 26: dest = ra; result = ppc_leading((uint32_t)s, 32); break;
                case 58: dest = ra; result = ppc_leading(s, 64); break;
                case 538: dest = ra; result = ppc_trailing((uint32_t)s, 32); break;
                case 570: dest = ra; result = ppc_trailing(s, 64); break;
                case 378: dest = ra; result = ppc_ones((uint32_t)s); break;
                case 506: dest = ra; result = ppc_ones(s); break;
                case 122:
                    dest = ra;
                    for (unsigned k = 0; k < 8; ++k) result |= (uint64_t)ppc_ones(s >> 8 * k & 0xffu) << 8 * k;
                    break;
                case 508:
                    dest = ra;
                    for (unsigned k = 0; k < 8; ++k)
                        if ((s >> 8 * k & 0xffu) == (b >> 8 * k & 0xffu)) result |= UINT64_C(0xff) << 8 * k;
                    break;
                case 954: dest = ra; result = xxemul_sign_extend(s, 1); break;
                case 922: dest = ra; result = xxemul_sign_extend(s, 2); break;
                case 986: dest = ra; result = xxemul_sign_extend(s, 4); break;
                case 19: result = r->cr; record = 0; break; /* mfcr, mfocrf: the other fields are undefined */
                case 144: { /* mtcrf, mtocrf */
                    uint32_t mask = 0;
                    for (unsigned k = 0; k < 8; ++k)
                        if (word >> (12u + k) & 1u) mask |= UINT32_C(15) << 4u * k;
                    r->cr = (r->cr & ~mask) | ((uint32_t)s & mask);
                    return XXEMUL_STATUS_OK;
                }
                case 339:
                case 467: { /* mfspr, mtspr */
                    const unsigned spr = ra | (rb << 5);
                    if (spr != 1 && spr != 8 && spr != 9 && spr != 256) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    if (xo == 339) result = spr == 1 ? r->xer : spr == 8 ? r->lr : spr == 9 ? r->ctr : 0;
                    else {
                        if (spr == 1) r->xer = (uint32_t)s;
                        else if (spr == 8) r->lr = register_width(e, s);
                        else if (spr == 9) r->ctr = register_width(e, s);
                        return XXEMUL_STATUS_OK;
                    }
                    record = 0;
                    break;
                }
                default: {
                    /* Indexed memory: bytes, sign, update, store, byte-reversed, floating. */
                    static const struct {
                        uint16_t xo;
                        ppc_access m;
                    } table[] = {{23, {4, 0, 0, 0, 0, 0}},  {55, {4, 0, 1, 0, 0, 0}},  {87, {1, 0, 0, 0, 0, 0}},  {119, {1, 0, 1, 0, 0, 0}}, {279, {2, 0, 0, 0, 0, 0}}, {311, {2, 0, 1, 0, 0, 0}},
                                 {343, {2, 1, 0, 0, 0, 0}}, {375, {2, 1, 1, 0, 0, 0}}, {341, {4, 1, 0, 0, 0, 0}}, {373, {4, 1, 1, 0, 0, 0}}, {21, {8, 0, 0, 0, 0, 0}},  {53, {8, 0, 1, 0, 0, 0}},
                                 {151, {4, 0, 0, 1, 0, 0}}, {183, {4, 0, 1, 1, 0, 0}}, {215, {1, 0, 0, 1, 0, 0}}, {247, {1, 0, 1, 1, 0, 0}}, {407, {2, 0, 0, 1, 0, 0}}, {439, {2, 0, 1, 1, 0, 0}},
                                 {149, {8, 0, 0, 1, 0, 0}}, {181, {8, 0, 1, 1, 0, 0}}, {534, {4, 0, 0, 0, 1, 0}}, {790, {2, 0, 0, 0, 1, 0}}, {532, {8, 0, 0, 0, 1, 0}}, {662, {4, 0, 0, 1, 1, 0}},
                                 {918, {2, 0, 0, 1, 1, 0}}, {660, {8, 0, 0, 1, 1, 0}}, {535, {4, 0, 0, 0, 0, 1}}, {567, {4, 0, 1, 0, 0, 1}}, {599, {8, 0, 0, 0, 0, 2}}, {631, {8, 0, 1, 0, 0, 2}},
                                 {663, {4, 0, 0, 1, 0, 1}}, {695, {4, 0, 1, 1, 0, 1}}, {727, {8, 0, 0, 1, 0, 2}}, {759, {8, 0, 1, 1, 0, 2}}, {855, {4, 1, 0, 0, 0, 3}}, {887, {4, 0, 0, 0, 0, 3}},
                                 {983, {4, 0, 0, 1, 0, 3}}};
                    for (size_t k = 0; k < sizeof(table) / sizeof(*table); ++k)
                        if (table[k].xo == xo) {
                            if ((table[k].m.bytes == 8 && !table[k].m.real && !wide) || (table[k].m.update && !ra)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                            return ppc_memory(e, word, table[k].m, 1, 0);
                        }
                    return ppc_vsx_indexed(e, word);
                }
            }
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    r->gpr[dest] = register_width(e, result);
    if (record) compare(r, 0, r->gpr[dest], 0, wide, 1);
    return XXEMUL_STATUS_OK;
}

static xxemul_status execute_vle(xxemul *e, const cdisasm_ppc_instruction *insn, uint64_t *next)
{
    const cdisasm_ppc_operand *op = insn->operand;
    const char *name = cdisasm_ppc_name(insn->name_id);
    unsigned dest = op[0].reg;
    uint32_t a = (uint32_t)e->ppc.gpr[dest], b = (uint32_t)e->ppc.gpr[op[1].reg], result;
    if (op[0].type == CDISASM_PPC_OP_GPR && op[1].type == CDISASM_PPC_OP_MEM && (op[1].size == 1 || op[1].size == 2 || op[1].size == 4) && strcmp(name, "e_lmw") &&
        strcmp(name, "e_stmw"))
        return transfer(e, insn, !strncmp(name, "e_lha", 5), 0);
    if (!strcmp(name, "se_li") || !strcmp(name, "e_li")) result = (uint32_t)op[1].value;
    else if (!strcmp(name, "e_lis")) result = (uint32_t)op[1].value << 16;
    else if (!strcmp(name, "se_mr")) result = b;
    else if (!strcmp(name, "se_add")) result = a + b;
    else if (!strcmp(name, "se_addi")) result = a + (uint32_t)op[1].value;
    else if (!strcmp(name, "e_add16i") || !strcmp(name, "e_addi")) result = b + (uint32_t)op[2].value;
    else if (!strcmp(name, "se_sub")) result = a - b;
    else if (!strcmp(name, "se_subf")) result = b - a;
    else if (!strcmp(name, "se_subi")) result = a - (uint32_t)op[1].value;
    else if (!strcmp(name, "se_and")) result = a & b;
    else if (!strcmp(name, "se_or")) result = a | b;
    else if (!strcmp(name, "se_b") || !strcmp(name, "e_b") || !strcmp(name, "se_blr") || !strcmp(name, "se_bctr")) {
        uint64_t target = insn->branch_target;
        if (!strcmp(name, "se_blr")) target = e->ppc.lr;
        if (!strcmp(name, "se_bctr")) target = e->ppc.ctr;
        if (insn->lk) e->ppc.lr = *next;
        *next = (uint32_t)target & ~UINT32_C(1);
        return XXEMUL_STATUS_OK;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    e->ppc.gpr[dest] = result;
    if (insn->rc) compare(&e->ppc, 0, result, 0, 0, 1);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_ppc_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_ppc_instruction insn;
    const int vle = (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) != 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    uint64_t next;
    uint32_t word = 0;
    uint32_t instruction_id = 0;
    uint8_t size = 4u;
    if (vle) {
        status = decode(e, &insn);
        if (status != XXEMUL_STATUS_OK) return status;
        size = (uint8_t)insn.length;
        instruction_id = insn.name_id;
        next = address_width(e, e->ppc.pc + insn.length);
    } else {
        /* The classic set is executed from the word: the decoder's processor tables are not asked. */
        uint8_t bytes[4];
        if (e->ppc.pc & 3u || xxemul_fetch_bytes(e, e->ppc.pc, bytes, 4) < 4u) return XXEMUL_STATUS_ADDRESS_FAULT;
        word = e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_LITTLE_ENDIAN ? (uint32_t)bytes[3] << 24 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[1] << 8 | bytes[0]
                                                                            : (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
        next = address_width(e, e->ppc.pc + 4u);
    }
    if (info) {
        info->address = e->ppc.pc;
        info->size = size;
        info->instruction_id = instruction_id;
    }
#if XXEMUL_ENABLE_ELF
    if (e->linux_process && !vle && word == UINT32_C(0x44000002)) {
        const uint64_t call = e->ppc.pc;
        e->ppc.pc = next;
        if (info) info->next_address = next;
        status = xxemul_linux_dispatch(e->linux_process);
        if (status == XXEMUL_STATUS_INPUT_REQUIRED) e->ppc.pc = call; /* repeat the call */
        return status;
    }
#endif
    if (vle) status = execute_vle(e, &insn, &next);
    else status = execute_classic(e, word, &next);
    if (status != XXEMUL_STATUS_OK) return status;
    e->ppc.pc = next;
    if (info) info->next_address = next;
    return XXEMUL_STATUS_OK;
}

#include "xxemul_ppc_fast.inc"
