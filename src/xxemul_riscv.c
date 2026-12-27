/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* RV32/RV64 IMAFDC with Zicsr (floating-point CSRs) and Zifencei, user mode.
 * Arithmetic rounds to nearest even; other rounding modes are accepted only
 * where a conversion to integer names one. Exception flags are never raised. */

#include "xxemul_internal.h"
#if XXEMUL_ENABLE_ELF
#include "platforms/linux/xxemul_linux.h"
#endif
#include <cdisasm/cdisasm_riscv.h>
#include <math.h>
#include <string.h>

#define RV_CANONICAL32 UINT32_C(0x7fc00000)
#define RV_CANONICAL64 UINT64_C(0x7ff8000000000000)

static uint64_t rv_sext(uint64_t value, unsigned bits)
{
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    if (bits < 64) value &= (UINT64_C(1) << bits) - 1;
    return (value ^ sign) - sign;
}

static uint32_t rv_field(uint32_t word, unsigned high, unsigned low)
{
    return word >> low & ((UINT32_C(1) << (high - low + 1)) - 1);
}

/* 32-bit encodings used to expand the compressed ones. */
static uint32_t rv_i(uint32_t imm, uint32_t rs1, uint32_t funct3, uint32_t rd, uint32_t op)
{
    return (imm & 0xfff) << 20 | rs1 << 15 | funct3 << 12 | rd << 7 | op;
}
static uint32_t rv_s(uint32_t imm, uint32_t rs2, uint32_t rs1, uint32_t funct3, uint32_t op)
{
    return (imm >> 5 & 0x7f) << 25 | rs2 << 20 | rs1 << 15 | funct3 << 12 | (imm & 31) << 7 | op;
}
static uint32_t rv_r(uint32_t funct7, uint32_t rs2, uint32_t rs1, uint32_t funct3, uint32_t rd, uint32_t op)
{
    return funct7 << 25 | rs2 << 20 | rs1 << 15 | funct3 << 12 | rd << 7 | op;
}
static uint32_t rv_j(uint32_t imm, uint32_t rd)
{
    return (imm >> 20 & 1) << 31 | (imm >> 1 & 0x3ff) << 21 | (imm >> 11 & 1) << 20 | (imm >> 12 & 0xff) << 12 | rd << 7 | 0x6f;
}
static uint32_t rv_b(uint32_t imm, uint32_t rs1, uint32_t funct3)
{
    return (imm >> 12 & 1) << 31 | (imm >> 5 & 0x3f) << 25 | rs1 << 15 | funct3 << 12 | (imm >> 1 & 15) << 8 | (imm >> 11 & 1) << 7 | 0x63;
}

/* The 32-bit instruction a compressed one stands for, or 0 (never valid). */
static uint32_t rv_expand(uint32_t c, int wide)
{
    const uint32_t rd = rv_field(c, 11, 7), rs2 = rv_field(c, 6, 2), rdc = 8 + rv_field(c, 4, 2), rsc = 8 + rv_field(c, 9, 7);
    const uint32_t imm6 = (uint32_t)rv_sext(rv_field(c, 12, 12) << 5 | rs2, 6), shift = rv_field(c, 12, 12) << 5 | rs2;
    const uint32_t word = rv_field(c, 12, 10) << 3 | rv_field(c, 6, 6) << 2 | rv_field(c, 5, 5) << 6;
    const uint32_t twin = rv_field(c, 12, 10) << 3 | rv_field(c, 6, 5) << 6;
    uint32_t imm;
    if (!c) return 0;
    switch ((c & 3) << 3 | c >> 13) {
        case 0: /* c.addi4spn */
            imm = rv_field(c, 12, 11) << 4 | rv_field(c, 10, 7) << 6 | rv_field(c, 6, 6) << 2 | rv_field(c, 5, 5) << 3;
            return imm ? rv_i(imm, 2, 0, rdc, 0x13) : 0;
        case 1: return rv_i(twin, rsc, 3, rdc, 0x07);
        case 2: return rv_i(word, rsc, 2, rdc, 0x03);
        case 3: return wide ? rv_i(twin, rsc, 3, rdc, 0x03) : rv_i(word, rsc, 2, rdc, 0x07);
        case 5: return rv_s(twin, rdc, rsc, 3, 0x27);
        case 6: return rv_s(word, rdc, rsc, 2, 0x23);
        case 7: return wide ? rv_s(twin, rdc, rsc, 3, 0x23) : rv_s(word, rdc, rsc, 2, 0x27);
        case 8: return rv_i(imm6, rd, 0, rd, 0x13);
        case 9:
        case 13:
            if (wide && c >> 13 == 1) return rd ? rv_i(imm6, rd, 0, rd, 0x1b) : 0;
            imm = rv_field(c, 12, 12) << 11 | rv_field(c, 11, 11) << 4 | rv_field(c, 10, 9) << 8 | rv_field(c, 8, 8) << 10 | rv_field(c, 7, 7) << 6 |
                  rv_field(c, 6, 6) << 7 | rv_field(c, 5, 3) << 1 | rv_field(c, 2, 2) << 5;
            return rv_j((uint32_t)rv_sext(imm, 12), c >> 13 == 1 ? 1 : 0);
        case 10: return rv_i(imm6, 0, 0, rd, 0x13);
        case 11:
            if (rd == 2) {
                imm = rv_field(c, 12, 12) << 9 | rv_field(c, 6, 6) << 4 | rv_field(c, 5, 5) << 6 | rv_field(c, 4, 3) << 7 | rv_field(c, 2, 2) << 5;
                return imm ? rv_i((uint32_t)rv_sext(imm, 10), 2, 0, 2, 0x13) : 0;
            }
            return imm6 ? imm6 << 12 | rd << 7 | 0x37 : 0;
        case 12:
            switch (rv_field(c, 11, 10)) {
                case 0: return !wide && shift > 31 ? 0 : rv_i(shift, rsc, 5, rsc, 0x13);
                case 1: return !wide && shift > 31 ? 0 : rv_i(shift | 0x400, rsc, 5, rsc, 0x13);
                case 2: return rv_i(imm6, rsc, 7, rsc, 0x13);
                default:
                    if (rv_field(c, 12, 12)) {
                        if (!wide || rv_field(c, 6, 5) > 1) return 0;
                        return rv_r(rv_field(c, 6, 5) ? 0 : 0x20, rdc, rsc, 0, rsc, 0x3b);
                    }
                    switch (rv_field(c, 6, 5)) {
                        case 0: return rv_r(0x20, rdc, rsc, 0, rsc, 0x33);
                        case 1: return rv_r(0, rdc, rsc, 4, rsc, 0x33);
                        case 2: return rv_r(0, rdc, rsc, 6, rsc, 0x33);
                        default: return rv_r(0, rdc, rsc, 7, rsc, 0x33);
                    }
            }
        case 14:
        case 15:
            imm = rv_field(c, 12, 12) << 8 | rv_field(c, 11, 10) << 3 | rv_field(c, 6, 5) << 6 | rv_field(c, 4, 3) << 1 | rv_field(c, 2, 2) << 5;
            return rv_b((uint32_t)rv_sext(imm, 9), rsc, c >> 13 == 6 ? 0 : 1);
        case 16: return !wide && shift > 31 ? 0 : rv_i(shift, rd, 1, rd, 0x13);
        case 17: return rv_i(rv_field(c, 12, 12) << 5 | rv_field(c, 6, 5) << 3 | rv_field(c, 4, 2) << 6, 2, 3, rd, 0x07);
        case 18:
            imm = rv_field(c, 12, 12) << 5 | rv_field(c, 6, 4) << 2 | rv_field(c, 3, 2) << 6;
            return rd ? rv_i(imm, 2, 2, rd, 0x03) : 0;
        case 19:
            if (!wide) return rv_i(rv_field(c, 12, 12) << 5 | rv_field(c, 6, 4) << 2 | rv_field(c, 3, 2) << 6, 2, 2, rd, 0x07);
            return rd ? rv_i(rv_field(c, 12, 12) << 5 | rv_field(c, 6, 5) << 3 | rv_field(c, 4, 2) << 6, 2, 3, rd, 0x03) : 0;
        case 20:
            if (!rv_field(c, 12, 12)) return rs2 ? rv_r(0, rs2, 0, 0, rd, 0x33) : rd ? rv_i(0, rd, 0, 0, 0x67) : 0;
            return rs2 ? rv_r(0, rs2, rd, 0, rd, 0x33) : rd ? rv_i(0, rd, 0, 1, 0x67) : UINT32_C(0x00100073);
        case 21: return rv_s(rv_field(c, 12, 10) << 3 | rv_field(c, 9, 7) << 6, rs2, 2, 3, 0x27);
        case 22: return rv_s(rv_field(c, 12, 9) << 2 | rv_field(c, 8, 7) << 6, rs2, 2, 2, 0x23);
        case 23:
            return wide ? rv_s(rv_field(c, 12, 10) << 3 | rv_field(c, 9, 7) << 6, rs2, 2, 3, 0x23)
                        : rv_s(rv_field(c, 12, 9) << 2 | rv_field(c, 8, 7) << 6, rs2, 2, 2, 0x27);
        default: return 0;
    }
}

static uint64_t rv_high_unsigned(uint64_t a, uint64_t b)
{
    const uint64_t al = (uint32_t)a, ah = a >> 32, bl = (uint32_t)b, bh = b >> 32;
    const uint64_t low = al * bl, m1 = ah * bl + (low >> 32), m2 = al * bh + (uint32_t)m1;
    return ah * bh + (m1 >> 32) + (m2 >> 32);
}

/* M extension; `bits` is the operation width, the result is sign-extended. */
static uint64_t rv_multiply(unsigned funct3, uint64_t a, uint64_t b, unsigned bits)
{
    const uint64_t sa = rv_sext(a, bits), sb = rv_sext(b, bits);
    const uint64_t ua = bits == 32 ? (uint32_t)a : a, ub = bits == 32 ? (uint32_t)b : b;
    const uint64_t lowest = rv_sext(UINT64_C(1) << (bits - 1), bits);
    uint64_t r;
    switch (funct3) {
        case 0: r = a * b; break;
        case 1:
            if (bits == 32) r = (sa * sb) >> 32;
            else r = rv_high_unsigned(a, b) - ((int64_t)a < 0 ? b : 0) - ((int64_t)b < 0 ? a : 0);
            break;
        case 2:
            if (bits == 32) r = (sa * ub) >> 32;
            else r = rv_high_unsigned(a, b) - ((int64_t)a < 0 ? b : 0);
            break;
        case 3: r = bits == 32 ? (ua * ub) >> 32 : rv_high_unsigned(a, b); break;
        case 4: r = !ub ? UINT64_MAX : sa == lowest && sb == UINT64_MAX ? sa : (uint64_t)((int64_t)sa / (int64_t)sb); break;
        case 5: r = !ub ? UINT64_MAX : ua / ub; break;
        case 6: r = !ub ? sa : sa == lowest && sb == UINT64_MAX ? 0 : (uint64_t)((int64_t)sa % (int64_t)sb); break;
        default: r = !ub ? ua : ua % ub; break;
    }
    return rv_sext(r, bits);
}

static uint64_t rv_alu(unsigned funct3, int alternate, uint64_t a, uint64_t b, unsigned bits)
{
    const unsigned shift = (unsigned)b & (bits - 1);
    uint64_t r;
    switch (funct3) {
        case 0: r = alternate ? a - b : a + b; break;
        case 1: r = a << shift; break;
        case 2: return (int64_t)a < (int64_t)b;
        case 3: return a < b;
        case 4: r = a ^ b; break;
        case 5:
            if (alternate) r = shift ? rv_sext(rv_sext(a, bits) >> shift, bits - shift) : a;
            else r = (bits == 32 ? (uint32_t)a : a) >> shift;
            break;
        case 6: r = a | b; break;
        default: r = a & b; break;
    }
    return rv_sext(r, bits);
}

static uint32_t rv_f32_bits(uint64_t boxed)
{
    return boxed >> 32 == UINT32_MAX ? (uint32_t)boxed : RV_CANONICAL32;
}
static float rv_f32(uint64_t boxed)
{
    const uint32_t bits = rv_f32_bits(boxed);
    float value;
    memcpy(&value, &bits, 4);
    return value;
}
static double rv_f64(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, 8);
    return value;
}
static uint64_t rv_box(uint32_t bits)
{
    return bits | UINT64_C(0xffffffff00000000);
}
static uint64_t rv_put32(float value)
{
    uint32_t bits;
    if (value != value) return rv_box(RV_CANONICAL32);
    memcpy(&bits, &value, 4);
    return rv_box(bits);
}
static uint64_t rv_put64(double value)
{
    uint64_t bits;
    if (value != value) return RV_CANONICAL64;
    memcpy(&bits, &value, 8);
    return bits;
}
static double rv_get(uint64_t raw, int twice)
{
    return twice ? rv_f64(raw) : (double)rv_f32(raw);
}

static uint64_t rv_class(uint64_t raw, int twice)
{
    const uint64_t bits = twice ? raw : rv_f32_bits(raw);
    const unsigned fraction_bits = twice ? 52 : 23, exponent_mask = twice ? 0x7ff : 0xff;
    const uint64_t fraction = bits & ((UINT64_C(1) << fraction_bits) - 1);
    const unsigned exponent = (unsigned)(bits >> fraction_bits) & exponent_mask;
    const int negative = (int)(bits >> (twice ? 63 : 31) & 1);
    if (exponent == exponent_mask) return fraction ? (fraction >> (fraction_bits - 1) ? 1u << 9 : 1u << 8) : negative ? 1u << 0 : 1u << 7;
    if (!exponent) return fraction ? (negative ? 1u << 2 : 1u << 5) : negative ? 1u << 3 : 1u << 4;
    return negative ? 1u << 1 : 1u << 6;
}

/* Conversion to integer: out of range saturates and NaN gives the largest. */
static uint64_t rv_to_integer(double x, unsigned kind, unsigned mode)
{
    const unsigned bits = kind & 2 ? 64 : 32;
    const double top = kind & 1 ? (bits == 64 ? 18446744073709551616.0 : 4294967296.0) : (bits == 64 ? 9223372036854775808.0 : 2147483648.0);
    uint64_t r;
    if (x != x) r = kind & 1 ? UINT64_MAX : (UINT64_C(1) << (bits - 1)) - 1;
    else {
        switch (mode) {
            case 0: x = nearbyint(x); break;
            case 1: x = trunc(x); break;
            case 2: x = floor(x); break;
            case 3: x = ceil(x); break;
            default: x = round(x); break;
        }
        if (x >= top) r = kind & 1 ? UINT64_MAX : (UINT64_C(1) << (bits - 1)) - 1;
        else if (kind & 1) r = x <= 0 ? 0 : (uint64_t)x;
        else r = x <= -top ? UINT64_C(1) << (bits - 1) : (uint64_t)(int64_t)x;
    }
    return rv_sext(r, bits);
}

/* An integer converted straight to single: through double it would round twice. */
static float rv_single(uint64_t value, int is_unsigned)
{
    uint64_t magnitude = value;
    const int negative = !is_unsigned && (int64_t)value < 0;
    unsigned shift = 0;
    float r;
    if (negative) magnitude = 0 - magnitude;
    if (magnitude >> 53) { /* keep a sticky bit, then double holds it exactly */
        while (magnitude >> shift >> 40) ++shift;
        magnitude = magnitude >> shift | ((magnitude & ((UINT64_C(1) << shift) - 1)) != 0);
    }
    r = (float)ldexp((double)magnitude, (int)shift);
    return negative ? -r : r;
}
static double rv_double(uint64_t value, int is_unsigned)
{
    if (!is_unsigned) return (double)(int64_t)value;
    if (!(value >> 63)) return (double)(int64_t)value;
    return 2.0 * (double)(int64_t)(value >> 1 | (value & 1));
}

static uint64_t rv_minmax(uint64_t ra, uint64_t rb, int twice, int maximum)
{
    const double a = rv_get(ra, twice), b = rv_get(rb, twice);
    int first;
    if (a != a && b != b) return twice ? RV_CANONICAL64 : rv_box(RV_CANONICAL32);
    if (a != a) first = 0;
    else if (b != b) first = 1;
    else if (a == b) first = (signbit(a) != 0) != maximum;
    else first = (a < b) != maximum;
    return first ? (twice ? ra : rv_box(rv_f32_bits(ra))) : (twice ? rb : rv_box(rv_f32_bits(rb)));
}

/* OP-FP. Returns 0 when the encoding is not one of F or D. */
static int rv_float(xxemul_riscv_state *r, uint32_t w, int wide, uint64_t *general, int *to_general)
{
    const unsigned rd = rv_field(w, 11, 7), rs1 = rv_field(w, 19, 15), rs2 = rv_field(w, 24, 20), funct5 = rv_field(w, 31, 27), format = rv_field(w, 26, 25);
    const int twice = format == 1;
    unsigned rm = rv_field(w, 14, 12);
    const unsigned small = rm;
    const uint64_t a = r->f[rs1], b = r->f[rs2];
    uint64_t value;
    if (format > 1) return 0;
    if (rm == 7) rm = r->fcsr >> 5 & 7;
    *to_general = 0;
    switch (funct5) {
        case 0:
        case 1:
        case 2:
        case 3:
        case 11: {
            if (rm) return 0;
            if (twice) {
                const double x = rv_f64(a), y = rv_f64(b);
                if (funct5 == 11 && rs2) return 0;
                value = rv_put64(funct5 == 0 ? x + y : funct5 == 1 ? x - y : funct5 == 2 ? x * y : funct5 == 3 ? x / y : sqrt(x));
            } else {
                const float x = rv_f32(a), y = rv_f32(b);
                if (funct5 == 11 && rs2) return 0;
                value = rv_put32(funct5 == 0 ? x + y : funct5 == 1 ? x - y : funct5 == 2 ? x * y : funct5 == 3 ? x / y : sqrtf(x));
            }
            break;
        }
        case 4: { /* fsgnj, fsgnjn, fsgnjx */
            const uint64_t sign = twice ? UINT64_C(1) << 63 : UINT64_C(1) << 31;
            const uint64_t x = twice ? a : rv_f32_bits(a), y = twice ? b : rv_f32_bits(b);
            if (small > 2) return 0;
            value = (x & ~sign) | ((small == 0 ? y : small == 1 ? ~y : x ^ y) & sign);
            if (!twice) value = rv_box((uint32_t)value);
            break;
        }
        case 5:
            if (small > 1) return 0;
            value = rv_minmax(a, b, twice, (int)small);
            break;
        case 8: /* fcvt.s.d, fcvt.d.s */
            if (rs2 == (unsigned)twice || rs2 > 1) return 0;
            if (twice) value = rv_put64((double)rv_f32(a));
            else {
                if (rm) return 0;
                value = rv_put32((float)rv_f64(a));
            }
            break;
        case 20: {
            const double x = rv_get(a, twice), y = rv_get(b, twice);
            if (small > 2) return 0;
            *general = (uint64_t)(small == 0 ? x <= y : small == 1 ? x < y : x == y);
            *to_general = 1;
            return 1;
        }
        case 24:
            if (rs2 > (wide ? 3u : 1u) || rm > 4) return 0;
            *general = rv_to_integer(rv_get(a, twice), rs2, rm);
            *to_general = 1;
            return 1;
        case 26: {
            uint64_t x = r->x[rs1];
            if (rs2 > (wide ? 3u : 1u) || rm) return 0;
            if (rs2 < 2) x = rs2 ? (uint32_t)x : rv_sext(x, 32);
            value = twice ? rv_put64(rv_double(x, rs2 & 1)) : rv_put32(rv_single(x, rs2 & 1));
            break;
        }
        case 28:
            if (rs2 || small > 1 || (small == 0 && twice && !wide)) return 0;
            *general = small ? rv_class(a, twice) : twice ? a : rv_sext(a, 32);
            *to_general = 1;
            return 1;
        case 30:
            if (rs2 || small || (twice && !wide)) return 0;
            value = twice ? r->x[rs1] : rv_box((uint32_t)r->x[rs1]);
            break;
        default: return 0;
    }
    r->f[rd] = value;
    return 1;
}

static int rv_fused(xxemul_riscv_state *r, uint32_t w)
{
    const unsigned rd = rv_field(w, 11, 7), format = rv_field(w, 26, 25), op = rv_field(w, 3, 2);
    const uint64_t a = r->f[rv_field(w, 19, 15)], b = r->f[rv_field(w, 24, 20)], c = r->f[rv_field(w, 31, 27)];
    unsigned rm = rv_field(w, 14, 12);
    /* fmadd a*b+c, fmsub a*b-c, fnmsub -(a*b)+c, fnmadd -(a*b)-c */
    const int negate_product = op >= 2, negate_addend = op == 1 || op == 3;
    if (rm == 7) rm = r->fcsr >> 5 & 7;
    if (format > 1 || rm) return 0;
    if (format) r->f[rd] = rv_put64(fma(negate_product ? -rv_f64(a) : rv_f64(a), rv_f64(b), negate_addend ? -rv_f64(c) : rv_f64(c)));
    else r->f[rd] = rv_put32(fmaf(negate_product ? -rv_f32(a) : rv_f32(a), rv_f32(b), negate_addend ? -rv_f32(c) : rv_f32(c)));
    return 1;
}

static xxemul_status rv_load(xxemul *e, uint64_t address, unsigned size, uint64_t *value)
{
    uint8_t bytes[8];
    unsigned i;
    const xxemul_status status = xxemul_read_memory(e, address, bytes, size);
    if (status != XXEMUL_STATUS_OK) return status;
    *value = 0;
    for (i = 0; i < size; ++i) *value |= (uint64_t)bytes[i] << (8 * i);
    return XXEMUL_STATUS_OK;
}
static xxemul_status rv_store(xxemul *e, uint64_t address, unsigned size, uint64_t value)
{
    uint8_t bytes[8];
    unsigned i;
    for (i = 0; i < size; ++i) bytes[i] = (uint8_t)(value >> (8 * i));
    return xxemul_write_memory(e, address, bytes, size);
}

void xxemul_riscv_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    e->riscv.pc = entry;
    e->riscv.x[2] = stack_top & ~UINT64_C(15);
}

static uint32_t rv_fetch(xxemul *e, unsigned *size, uint32_t *raw)
{
    const int wide = e->mode == XXEMUL_MODE_RISCV64;
    uint8_t bytes[4] = {0};
    size_t count;
    if (e->riscv.pc & 1) return 0;
    count = xxemul_fetch_bytes(e, e->riscv.pc, bytes, 4);
    if (count < 2 && (count = xxemul_fetch_bytes(e, e->riscv.pc, bytes, 2)) < 2) return 0;
    *size = 2;
    *raw = bytes[0] | (uint32_t)bytes[1] << 8;
    if ((bytes[0] & 3) != 3) return rv_expand(*raw, wide);
    if ((bytes[0] & 0x1c) == 0x1c || (count < 4 && xxemul_fetch_bytes(e, e->riscv.pc + 2, bytes + 2, 2) != 2)) return 0;
    *size = 4;
    return *raw |= (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

size_t xxemul_riscv_format_current(xxemul *e, char *buffer, size_t size)
{
    const int wide = e->mode == XXEMUL_MODE_RISCV64;
    cdisasm_riscv_instruction instruction;
    uint8_t bytes[4];
    const size_t count = xxemul_fetch_bytes(e, e->riscv.pc, bytes, sizeof(bytes));
    if (!count || !cdisasm_riscv_decode(wide ? CDISASM_RISCV_CPU_RISCV64 : CDISASM_RISCV_CPU_RISCV32, wide ? 64 : 32, bytes, count, e->riscv.pc, NULL, &instruction))
        return 0;
    return cdisasm_riscv_format(&instruction, 0, buffer, size);
}

/* LR, SC and the read-modify-write operations. */
static xxemul_status rv_atomic(xxemul *e, xxemul_riscv_state *r, uint32_t w, unsigned bits, uint64_t *result)
{
    const unsigned funct5 = rv_field(w, 31, 27), size = bits / 8;
    const uint64_t base = r->x[rv_field(w, 19, 15)];
    const uint64_t address = e->mode == XXEMUL_MODE_RISCV32 ? (uint32_t)base : base;
    const uint64_t source = rv_sext(r->x[rv_field(w, 24, 20)], bits);
    const uint64_t mask = bits == 64 ? UINT64_MAX : UINT32_MAX;
    uint64_t old, value;
    xxemul_status status;
    if (address & (size - 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (funct5 == 3) {
        *result = !(r->reservation_size == size && r->reservation == address);
        r->reservation_size = 0;
        return *result ? XXEMUL_STATUS_OK : rv_store(e, address, size, source);
    }
    status = rv_load(e, address, size, &old);
    if (status != XXEMUL_STATUS_OK) return status;
    old = rv_sext(old, bits);
    *result = old;
    switch (funct5) {
        case 2:
            if (rv_field(w, 24, 20)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            r->reservation = address;
            r->reservation_size = size;
            return XXEMUL_STATUS_OK;
        case 0: value = old + source; break;
        case 1: value = source; break;
        case 4: value = old ^ source; break;
        case 8: value = old | source; break;
        case 12: value = old & source; break;
        case 16: value = (int64_t)old < (int64_t)source ? old : source; break;
        case 20: value = (int64_t)old > (int64_t)source ? old : source; break;
        case 24: value = (old & mask) < (source & mask) ? old : source; break;
        case 28: value = (old & mask) > (source & mask) ? old : source; break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return rv_store(e, address, size, value);
}

xxemul_status xxemul_riscv_step(xxemul *e, xxemul_step_info *info)
{
    const int wide = e->mode == XXEMUL_MODE_RISCV64;
    const unsigned bits = wide ? 64 : 32;
    /* Changed in place: every way to fail comes before the first change. */
    xxemul_riscv_state *const r = &e->riscv;
    unsigned size = 0;
    uint32_t raw = 0;
    const uint32_t w = rv_fetch(e, &size, &raw);
    const uint64_t pc = e->riscv.pc;
    const unsigned rd = rv_field(w, 11, 7), funct3 = rv_field(w, 14, 12), funct7 = rv_field(w, 31, 25);
    const uint64_t immediate = rv_sext(w >> 20, 12);
    uint64_t a, b, address, next, value = 0;
    int write = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!w) return size ? XXEMUL_STATUS_DECODE_ERROR : XXEMUL_STATUS_ADDRESS_FAULT;
    if (info) {
        info->address = pc;
        info->size = (uint8_t)size;
        info->instruction_id = w & 0x7f;
    }
    /* Linux startup and externally supplied registers can contain
     * zero-extended RV32 pointers. Compare operands at guest XLEN. */
    a = rv_sext(r->x[rv_field(w, 19, 15)], bits);
    b = rv_sext(r->x[rv_field(w, 24, 20)], bits);
    next = pc + size;
#define RV_UNSUPPORTED return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION
#define RV_ADDRESS(x) (wide ? (x) : (uint64_t)(uint32_t)(x))
    switch (w & 0x7f) {
        case 0x37: value = rv_sext(w & UINT32_C(0xfffff000), 32), write = 1; break;
        case 0x17: value = rv_sext(pc + rv_sext(w & UINT32_C(0xfffff000), 32), bits), write = 1; break;
        case 0x6f:
            value = rv_sext(next, bits), write = 1;
            next = pc + rv_sext(rv_field(w, 31, 31) << 20 | rv_field(w, 19, 12) << 12 | rv_field(w, 20, 20) << 11 | rv_field(w, 30, 21) << 1, 21);
            break;
        case 0x67:
            if (funct3) RV_UNSUPPORTED;
            value = rv_sext(next, bits), write = 1;
            next = (a + immediate) & ~UINT64_C(1);
            break;
        case 0x63: {
            int taken;
            switch (funct3) {
                case 0: taken = a == b; break;
                case 1: taken = a != b; break;
                case 4: taken = (int64_t)a < (int64_t)b; break;
                case 5: taken = (int64_t)a >= (int64_t)b; break;
                case 6: taken = a < b; break; /* sign extension keeps the RV32 order */
                case 7: taken = a >= b; break;
                default: RV_UNSUPPORTED;
            }
            if (taken) next = pc + rv_sext(rv_field(w, 31, 31) << 12 | rv_field(w, 7, 7) << 11 | rv_field(w, 30, 25) << 5 | rv_field(w, 11, 8) << 1, 13);
            break;
        }
        case 0x03: /* loads */
            if (funct3 == 7 || (!wide && (funct3 == 3 || funct3 == 6))) RV_UNSUPPORTED;
            status = rv_load(e, RV_ADDRESS(a + immediate), 1u << (funct3 & 3), &value);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!(funct3 & 4)) value = rv_sext(value, 8u << (funct3 & 3));
            write = 1;
            break;
        case 0x23: /* stores */
        case 0x27:
            address = RV_ADDRESS(a + rv_sext(funct7 << 5 | rd, 12));
            if ((w & 0x7f) == 0x27) {
                if (funct3 != 2 && funct3 != 3) RV_UNSUPPORTED;
                b = r->f[rv_field(w, 24, 20)];
            } else if (funct3 > (wide ? 3u : 2u)) RV_UNSUPPORTED;
            status = rv_store(e, address, 1u << funct3, b);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        case 0x07:
            if (funct3 != 2 && funct3 != 3) RV_UNSUPPORTED;
            status = rv_load(e, RV_ADDRESS(a + immediate), 1u << funct3, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            r->f[rd] = funct3 == 3 ? value : rv_box((uint32_t)value);
            break;
        case 0x13:
            if (funct3 == 1 || funct3 == 5) {
                const unsigned rest = w >> 20 & ~(bits - 1);
                if (rest && !(funct3 == 5 && rest == 0x400)) RV_UNSUPPORTED;
                value = rv_alu(funct3, rest != 0, a, w >> 20 & (bits - 1), bits);
            } else value = rv_alu(funct3, 0, a, immediate, bits);
            write = 1;
            break;
        case 0x1b:
            if (!wide) RV_UNSUPPORTED;
            if (funct3 == 0) value = rv_sext(a + immediate, 32);
            else if ((funct3 == 1 && !funct7) || (funct3 == 5 && !(funct7 & ~0x20u))) value = rv_alu(funct3, funct7 != 0, a, rv_field(w, 24, 20), 32);
            else RV_UNSUPPORTED;
            write = 1;
            break;
        case 0x33:
        case 0x3b: {
            const unsigned width = (w & 0x7f) == 0x3b ? 32 : bits;
            if ((w & 0x7f) == 0x3b && (!wide || (funct7 == 1 ? funct3 && funct3 < 4 : funct3 != 0 && funct3 != 1 && funct3 != 5))) RV_UNSUPPORTED;
            if (funct7 == 1) value = rv_multiply(funct3, a, b, width);
            else if (!funct7 || (funct7 == 0x20 && (funct3 == 0 || funct3 == 5))) value = rv_alu(funct3, funct7 != 0, a, b, width);
            else RV_UNSUPPORTED;
            write = 1;
            break;
        }
        case 0x0f: break; /* fence, fence.i: one hart, no instruction cache */
        case 0x2f:
            if (funct3 != 2 && (funct3 != 3 || !wide)) RV_UNSUPPORTED;
            status = rv_atomic(e, r, w, 8u << funct3, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            write = 1;
            break;
        case 0x53:
            if (!rv_float(r, w, wide, &value, &write)) RV_UNSUPPORTED;
            break;
        case 0x43:
        case 0x47:
        case 0x4b:
        case 0x4f:
            if (!rv_fused(r, w)) RV_UNSUPPORTED;
            break;
        case 0x73:
            if (w == 0x73) { /* ecall */
#if XXEMUL_ENABLE_ELF
                if (!e->linux_process) RV_UNSUPPORTED;
                const uint64_t call = r->pc;
                r->pc = next;
                status = xxemul_linux_dispatch(e->linux_process);
                if (status == XXEMUL_STATUS_INPUT_REQUIRED) { /* repeat the call */
                    r->pc = call;
                    return status;
                }
                if (xxemul_linux_has_exited(e->linux_process)) {
                    e->halted = 1;
                    status = XXEMUL_STATUS_HALTED;
                }
                if (info) info->next_address = e->riscv.pc;
                return status;
#else
                RV_UNSUPPORTED;
#endif
            } else {
                const unsigned csr = w >> 20, shift = csr == 2 ? 5 : 0;
                const uint32_t mask = csr == 1 ? 31 : csr == 2 ? 7 : 255;
                const uint32_t source = funct3 & 4 ? rv_field(w, 19, 15) : (uint32_t)a;
                uint32_t field = r->fcsr >> shift & mask;
                if (!(funct3 & 3) || csr < 1 || csr > 3) RV_UNSUPPORTED;
                value = field, write = 1;
                field = (funct3 & 3) == 1 ? source : (funct3 & 3) == 2 ? field | source : field & ~source;
                r->fcsr = (r->fcsr & ~(mask << shift)) | (field & mask) << shift;
            }
            break;
        default: RV_UNSUPPORTED;
    }
#undef RV_UNSUPPORTED
#undef RV_ADDRESS
    if (write && rd) r->x[rd] = value;
    r->x[0] = 0;
    r->pc = wide ? next : (uint32_t)next;
    if (info) info->next_address = r->pc;
    return status;
}

xxemul_status xxemul_get_riscv_state(const xxemul *e, xxemul_riscv_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_RISCV) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->riscv;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_riscv_state(xxemul *e, const xxemul_riscv_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_RISCV || (state->pc & 1)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->riscv = *state;
    e->riscv.x[0] = 0;
    e->halted = 0;
    return XXEMUL_STATUS_OK;
}

#include "xxemul_riscv_fast.inc"
