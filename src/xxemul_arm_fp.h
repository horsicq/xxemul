/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* AArch64 floating point and Advanced SIMD, read from the instruction word.
 * It serves what xxemul_arm_simd.h does not describe. Included by xxemul_arm.c. */
#ifndef XXEMUL_ARM_FP_H
#define XXEMUL_ARM_FP_H
#include <math.h>

static inline int arm_fp_data(uint32_t word)
{
    return (word & 0x0e000000u) == 0x0e000000u;
}

static inline void arm_fp_begin(const xxemul_arm_state *state, fenv_t *saved)
{
    static const int modes[] = { FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO };
    xxemul_fp_begin(saved, modes[state->fpcr >> 22 & 3u]);
}

static inline void arm_fp_accrue(xxemul_arm_state *state, int flags)
{
    if (flags & FE_INVALID) state->fpsr |= 1u;
    if (flags & FE_DIVBYZERO) state->fpsr |= 2u;
    if (flags & FE_OVERFLOW) state->fpsr |= 4u;
    if (flags & FE_UNDERFLOW) state->fpsr |= 8u;
    if (flags & FE_INEXACT) state->fpsr |= 16u;
}

static inline void arm_fp_end(xxemul_arm_state *state, const fenv_t *saved)
{
    arm_fp_accrue(state, xxemul_fp_end(saved));
}

static double fp_get(const uint8_t *v, unsigned i, unsigned size)
{
    if (size == 4) {
        float f;
        memcpy(&f, v + i * 4, 4);
        return f;
    }
    double d;
    memcpy(&d, v + i * 8, 8);
    return d;
}
static void fp_put(uint8_t *v, unsigned i, unsigned size, double value)
{
    if (size == 4) {
        const float f = (float)value;
        memcpy(v + i * 4, &f, 4);
    } else memcpy(v + i * 8, &value, 8);
}
static double fp_fused(double a, double b, double c, unsigned size)
{
    return size == 4 ? (double)fmaf((float)a, (float)b, (float)c) : fma(a, b, c);
}
/* The NAN macro of MSVC is an expression that overflows. With access to the
 * floating-point environment it runs here and raises flags the guest sees. */
static double fp_default_nan(void)
{
    const uint64_t bits = UINT64_C(0x7ff8000000000000);
    double value;
    memcpy(&value, &bits, 8);
    return value;
}
/* A NaN operand gives itself, made quiet; an invalid operation the default. */
static double fp_binary(unsigned op, double x, double y, unsigned size)
{
    double r;
    if (op != 6 && op != 7) {
        if (x != x) return op == 8 ? -(x + x) : x + x;
        if (y != y) return op == 8 ? -(y + y) : y + y;
    } else {
        if (x != x) return y;
        if (y != y) return x;
    }
#define FP_DO(expression) (size == 4 ? (double)(float)(expression) : (expression))
    switch (op) {
        case 0: r = FP_DO(x * y); break;
        case 1: r = FP_DO(x / y); break;
        case 2: r = FP_DO(x + y); break;
        case 3: r = FP_DO(x - y); break;
        case 4:
        case 6: return x == y ? (signbit(x) ? y : x) : x > y ? x : y;
        case 5:
        case 7: return x == y ? (signbit(x) ? x : y) : x < y ? x : y;
        default: r = -FP_DO(x * y); break;
    }
#undef FP_DO
    return r != r ? fp_default_nan() : r;
}
/* Cached scalar arithmetic has a known width and operation. Test only the
 * result on the common path. For a NaN, retain the same operand priority,
 * quieting and default value as the general interpreter. */
static inline double fp_arithmetic(unsigned op, double x, double y, unsigned size)
{
    double result;
    switch (op) {
        case 0: result = x * y; break;
        case 1: result = x / y; break;
        case 2: result = x + y; break;
        default: result = x - y; break;
    }
    return result == result ? result : fp_binary(op, x, y, size);
}

/* Explicit rounding instructions ignore FPCR. Separating the fraction
 * also avoids a spurious inexact from floor/ceil on invalid conversions. */
static double fp_integral(double x, unsigned mode)
{
    double integral;
    const double fraction = xxemul_fp_split(x, &integral);
    if (fraction == 0.0 || fraction != fraction) return integral;
    const double magnitude = fabs(fraction);
    /* With a nonzero fraction the integral part fits in int64_t. */
    if ((mode == 0 && (magnitude > 0.5 || (magnitude == 0.5 && ((int64_t)integral & 1)))) ||
        (mode == 1 && fraction > 0) || (mode == 2 && fraction < 0) || (mode == 4 && magnitude >= 0.5))
        integral += copysign(1.0, fraction);
    return copysign(integral, x);
}

static uint64_t fp_to_integer(double x, unsigned bits, int is_signed, unsigned mode)
{
    const double top = bits == 32 ? (is_signed ? 2147483648.0 : 4294967296.0)
                                  : (is_signed ? 9223372036854775808.0 : 18446744073709551616.0);
    const double low = is_signed ? -top : 0;
    const double rounded = fp_integral(x, mode);
    if (!(rounded >= low && rounded < top)) {
        (void)feraiseexcept(FE_INVALID);
        if (x != x) return 0;
        if (rounded >= top) return is_signed ? (UINT64_C(1) << (bits - 1)) - 1 : bits == 64 ? UINT64_MAX : UINT32_MAX;
        return is_signed ? UINT64_C(1) << (bits - 1) : 0;
    }
    if (rounded != x) (void)feraiseexcept(FE_INEXACT);
    return is_signed ? (uint64_t)(int64_t)rounded & (bits == 64 ? UINT64_MAX : UINT32_MAX) : (uint64_t)rounded;
}
static void fp_from_integer(uint8_t *v, unsigned i, unsigned size, uint64_t value, int is_signed, unsigned fraction)
{
    if (size == 4) {
        float f = is_signed ? (float)(int64_t)value : (float)value;
        if (fraction) f = ldexpf(f, -(int)fraction);
        memcpy(v + i * 4, &f, 4);
    } else {
        double d = is_signed ? (double)(int64_t)value : (double)value;
        if (fraction) d = ldexp(d, -(int)fraction);
        fp_put(v, i, 8, d);
    }
}
static uint32_t fp_nzcv(double x, double y)
{
    return x != x || y != y ? UINT32_C(0x30000000) : x == y ? UINT32_C(0x60000000)
                                          : x < y ? UINT32_C(0x80000000) : UINT32_C(0x20000000);
}
static void fp_flags(xxemul *e, double x, double y, int signal_nan)
{
    if (signal_nan && (x != x || y != y)) e->arm.fpsr |= 1u; /* FCMPE/FCCMPE */
    e->arm.pstate = (e->arm.pstate & UINT32_C(0x0fffffff)) | fp_nzcv(x, y);
}
static double fp_sqrt(double x, unsigned size)
{
    if (x < 0) {
        (void)feraiseexcept(FE_INVALID);
        return fp_default_nan();
    }
    return size == 4 ? (double)sqrtf((float)x) : sqrt(x);
}
static uint64_t fp_constant(unsigned v, unsigned size)
{
    return size == 8 ? (uint64_t)(v >> 7) << 63 | (v >> 6 & 1 ? UINT64_C(0x3fc0) : UINT64_C(0x4000)) << 48 | (uint64_t)(v & 63) << 48
                     : (uint64_t)(v >> 7) << 31 | (v >> 6 & 1 ? UINT64_C(0x3e000000) : UINT64_C(0x40000000)) | (uint64_t)(v & 63) << 19;
}
static uint64_t fp_x(const xxemul *e, unsigned r) { return r == 31 ? 0 : e->arm.gpr[r]; }
static uint64_t fp_lane(const uint8_t *v, unsigned i, unsigned size, int is_signed)
{
    const uint64_t value = arm_vector_lane(v, i * size, size);
    return is_signed ? (uint64_t)xxemul_sign_extend(value, (uint8_t)size) : value;
}

enum { FP_ELEMENT_MUL = 1, FP_ELEMENT_MLA, FP_ELEMENT_MLS, FP_ELEMENT_MULX };
typedef struct fp_element_operation {
    uint8_t kind, d, n, m, size, index, count;
} fp_element_operation;

static fp_element_operation fp_element_decode(uint32_t w)
{
    const unsigned scalar = (w >> 28) & 1;
    const unsigned q = (w >> 30) & 1, u = (w >> 29) & 1;
    const unsigned wide = (w >> 22) & 1, l = (w >> 21) & 1, h = (w >> 11) & 1;
    const unsigned opcode = (w >> 12) & 15;
    fp_element_operation op = {0};
    /* H:L names the S lane. D uses H alone and requires L to be zero.
     * The vector D arrangement requires Q, as does the scalar encoding. */
    if ((w & 0x8f800400u) != 0x0f800000u || (scalar && !q) || (wide && (!q || l))) return op;
    if (opcode == 9) op.kind = u ? FP_ELEMENT_MULX : FP_ELEMENT_MUL;
    else if (!u && opcode == 1) op.kind = FP_ELEMENT_MLA;
    else if (!u && opcode == 5) op.kind = FP_ELEMENT_MLS;
    else return op;
    op.d = (uint8_t)(w & 31);
    op.n = (uint8_t)(w >> 5 & 31);
    op.m = (uint8_t)(w >> 16 & 31);
    op.size = wide ? 8 : 4;
    op.index = (uint8_t)(wide ? h : h * 2 + l);
    op.count = (uint8_t)(scalar ? 1 : (q ? 16 : 8) / op.size);
    return op;
}

static inline double fp_element_get(const uint8_t *v, unsigned index, unsigned size)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    return fp_get(v, index, size);
#else
    const uint64_t bits = arm_vector_lane(v, index * size, size);
    if (size == 4) {
        const uint32_t word = (uint32_t)bits;
        float f;
        memcpy(&f, &word, 4);
        return f;
    }
    double d;
    memcpy(&d, &bits, 8);
    return d;
#endif
}

static inline void fp_element_put(uint8_t *v, unsigned index, unsigned size, double value)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    fp_put(v, index, size, value);
#else
    uint64_t bits;
    if (size == 4) {
        const float single = (float)value;
        uint32_t word;
        memcpy(&word, &single, 4);
        bits = word;
    } else memcpy(&bits, &value, 8);
    arm_vector_put(v, index * size, size, bits);
#endif
}

static void fp_element_execute(xxemul *e, unsigned op, unsigned d, unsigned n, unsigned m,
                               unsigned size, unsigned index, unsigned count)
{
    uint8_t out[16] = {0};
    const double y = fp_element_get(e->arm.v[m], index, size);
    for (unsigned i = 0; i < count; ++i) {
        const double x = fp_element_get(e->arm.v[n], i, size);
        double result;
        if (op == FP_ELEMENT_MLA || op == FP_ELEMENT_MLS)
            result = fp_fused(op == FP_ELEMENT_MLS ? -x : x, y, fp_element_get(e->arm.v[d], i, size), size);
        else if (op == FP_ELEMENT_MULX && ((x == 0.0 && isinf(y)) || (y == 0.0 && isinf(x))))
            result = !!signbit(x) == !!signbit(y) ? 2.0 : -2.0;
        else result = fp_binary(0, x, y, size);
        fp_element_put(out, i, size, result);
    }
    memcpy(e->arm.v[d], out, sizeof(out));
}

static int fp_element_step(xxemul *e, uint32_t w)
{
    const fp_element_operation op = fp_element_decode(w);
    if (!op.kind) return 0;
    fp_element_execute(e, op.kind, op.d, op.n, op.m, op.size, op.index, op.count);
    return 1;
}

enum {
    FP_SCALAR_NONE, FP_SCALAR_FUSED, FP_SCALAR_BINARY, FP_SCALAR_COMPARE,
    FP_SCALAR_MOVE, FP_SCALAR_ABS, FP_SCALAR_NEG, FP_SCALAR_SQRT,
    FP_SCALAR_WIDTH, FP_SCALAR_FROM_INT, FP_SCALAR_TO_INT,
    FP_SCALAR_READ, FP_SCALAR_WRITE, FP_SCALAR_IMMEDIATE
};
enum { FP_SCALAR_SIGNED = 1, FP_SCALAR_WIDE = 2, FP_SCALAR_ZERO = 1, FP_SCALAR_SIGNAL_NAN = 2 };
typedef struct fp_scalar_operation {
    uint8_t kind, size, control, argument;
} fp_scalar_operation;

static fp_scalar_operation fp_scalar_decode(uint32_t w)
{
    fp_scalar_operation op = {0};
    op.size = w >> 22 & 1 ? 8 : 4;
    if (w & 0x00800000u) return op;
    if ((w & 0x7f000000u) == 0x1f000000u) {
        op.kind = FP_SCALAR_FUSED;
        op.argument = (uint8_t)(w >> 10 & 31);
        op.control = (uint8_t)((w >> 14 & 2) | (w >> 21 & 1));
    } else if ((w & 0x7f200000u) == 0x1e200000u) {
        if (!(w >> 10 & 63)) {
            const unsigned code = w >> 16 & 7, mode = w >> 19 & 3;
            op.control = (uint8_t)((code & 1 ? 0 : FP_SCALAR_SIGNED) | (w >> 31 ? FP_SCALAR_WIDE : 0));
            if (code == 2 || code == 3) op.kind = FP_SCALAR_FROM_INT;
            else if (code == 6 && !mode) op.kind = FP_SCALAR_READ;
            else if (code == 7 && !mode) op.kind = FP_SCALAR_WRITE;
            else if (code < 2 || code == 4 || code == 5) {
                op.kind = FP_SCALAR_TO_INT;
                op.argument = (uint8_t)(code >= 4 ? 4 : mode);
            }
        } else if ((w & 0xfc07u) == 0x2000u) {
            op.kind = FP_SCALAR_COMPARE;
            if (w & 8) op.control = FP_SCALAR_ZERO;
            if (w & 16) op.control |= FP_SCALAR_SIGNAL_NAN;
        } else if ((w & 0x1fe0u) == 0x1000u) {
            op.kind = FP_SCALAR_IMMEDIATE;
            op.argument = (uint8_t)(w >> 13);
        } else if ((w & 0x7c00u) == 0x4000u) {
            const unsigned code = w >> 15 & 63;
            if (code <= 3) op.kind = (uint8_t)(FP_SCALAR_MOVE + code);
            else if (code == 4 || code == 5) {
                op.kind = FP_SCALAR_WIDTH;
                op.argument = code == 4 ? 4 : 8;
            }
        } else if ((w >> 10 & 3) == 2 && (w >> 12 & 15) <= 8) {
            op.kind = FP_SCALAR_BINARY;
            op.argument = (uint8_t)(w >> 12 & 15);
        }
    }
    return op;
}

static inline void fp_scalar_put(uint8_t *v, unsigned size, double value)
{
    fp_put(v, 0, size, value);
    if (size == 8) memset(v + 8, 0, 8);
    else memset(v + 4, 0, 12);
}

static inline void fp_scalar_fused(xxemul *e, unsigned d, unsigned n, unsigned m, unsigned size, unsigned control, unsigned addend)
{
    const double x = fp_get(e->arm.v[n], 0, size), y = fp_get(e->arm.v[m], 0, size);
    const double a = fp_get(e->arm.v[addend], 0, size);
    fp_scalar_put(e->arm.v[d], size, fp_fused(control == 1 || control == 2 ? -x : x, y, control & 1 ? -a : a, size));
}

static inline void fp_scalar_binary(xxemul *e, unsigned d, unsigned n, unsigned m, unsigned size, unsigned op)
{
    const double x = fp_get(e->arm.v[n], 0, size), y = fp_get(e->arm.v[m], 0, size);
    fp_scalar_put(e->arm.v[d], size, fp_binary(op, x, y, size));
}

static inline void fp_scalar_arithmetic(xxemul *e, unsigned d, unsigned n, unsigned m, unsigned size, unsigned op)
{
    const double x = fp_get(e->arm.v[n], 0, size), y = fp_get(e->arm.v[m], 0, size);
    fp_scalar_put(e->arm.v[d], size, fp_arithmetic(op, x, y, size));
}

static inline void fp_scalar_compare(xxemul *e, unsigned n, unsigned m, unsigned size, unsigned control)
{
    fp_flags(e, fp_get(e->arm.v[n], 0, size), control & FP_SCALAR_ZERO ? 0.0 : fp_get(e->arm.v[m], 0, size),
             control & FP_SCALAR_SIGNAL_NAN);
}

static void fp_scalar_execute(xxemul *e, unsigned kind, unsigned d, unsigned n, unsigned m,
                              unsigned size, unsigned control, unsigned argument)
{
    uint8_t *to = e->arm.v[d];
    const uint8_t *from = e->arm.v[n];
    uint64_t value;
    switch (kind) {
        case FP_SCALAR_FUSED:
            fp_scalar_fused(e, d, n, m, size, control, argument);
            return;
        case FP_SCALAR_BINARY:
            fp_scalar_binary(e, d, n, m, size, argument);
            return;
        case FP_SCALAR_COMPARE:
            fp_scalar_compare(e, n, m, size, control);
            return;
        case FP_SCALAR_MOVE:
        case FP_SCALAR_ABS:
        case FP_SCALAR_NEG:
            memmove(to, from, size);
            if (kind == FP_SCALAR_ABS) to[size - 1] &= 0x7f;
            else if (kind == FP_SCALAR_NEG) to[size - 1] ^= 0x80;
            break;
        case FP_SCALAR_SQRT:
            fp_scalar_put(to, size, fp_sqrt(fp_get(from, 0, size), size));
            return;
        case FP_SCALAR_WIDTH:
            fp_scalar_put(to, argument, fp_get(from, 0, size));
            return;
        case FP_SCALAR_FROM_INT:
            value = fp_x(e, n);
            if (!(control & FP_SCALAR_WIDE)) value = control & FP_SCALAR_SIGNED ? (uint64_t)(int64_t)(int32_t)value : (uint32_t)value;
            fp_from_integer(to, 0, size, value, control & FP_SCALAR_SIGNED, 0);
            break;
        case FP_SCALAR_TO_INT:
            value = fp_to_integer(fp_get(from, 0, size), control & FP_SCALAR_WIDE ? 64 : 32, control & FP_SCALAR_SIGNED, argument);
            if (d != 31) e->arm.gpr[d] = value;
            return;
        case FP_SCALAR_READ:
            if (d != 31) e->arm.gpr[d] = arm_vector_lane(from, 0, size);
            return;
        case FP_SCALAR_WRITE:
            arm_vector_put(to, 0, size, fp_x(e, n));
            break;
        case FP_SCALAR_IMMEDIATE:
            arm_vector_put(to, 0, size, fp_constant(argument, size));
            break;
        default: return;
    }
    memset(to + size, 0, 16 - size);
}

static int fp_scalar(xxemul *e, uint32_t w)
{
    const unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31;
    const unsigned size = w >> 22 & 1 ? 8 : 4, whole = w >> 31 ? 64 : 32;
    const fp_scalar_operation decoded = fp_scalar_decode(w);
    uint8_t *to = e->arm.v[rd];
    const uint8_t *from = e->arm.v[rn], *m = e->arm.v[rm];
    uint64_t value;
    if (decoded.kind) {
        fp_scalar_execute(e, decoded.kind, rd, rn, rm, decoded.size, decoded.control, decoded.argument);
        return 1;
    }
    if ((w & 0x7f800000u) != 0x1e000000u) return 0;
    if (!(w >> 21 & 1)) { /* Fixed point */
        const unsigned op = w >> 16 & 31, scale = 64 - (w >> 10 & 63);
        if (op == 2 || op == 3) {
            value = fp_x(e, rn);
            if (whole == 32) value = op == 2 ? (uint64_t)(int64_t)(int32_t)value : (uint32_t)value;
            fp_from_integer(to, 0, size, value, op == 2, scale);
            memset(to + size, 0, 16 - size);
            return 1;
        }
        if (op != 24 && op != 25) return 0;
        value = fp_to_integer(ldexp(fp_get(from, 0, size), (int)scale), whole, op == 24, 3);
        if (rd != 31) e->arm.gpr[rd] = value;
        return 1;
    }
    if (!(w >> 10 & 63) || (w >> 10 & 3) == 2) return 0;
    if ((w & 0x7c00u) == 0x4000u) {
        const unsigned op = w >> 15 & 63;
        const double x = fp_get(from, 0, size);
        if (op < 8 || op > 15 || op == 13) return 0;
        /* FRINTX and FRINTI use FPCR. Only FRINTX signals inexact. */
        const double rounded = fp_integral(x, op >= 14 ? (e->arm.fpcr >> 22 & 3u) : op - 8);
        if (op == 14 && x == x && rounded != x) (void)feraiseexcept(FE_INEXACT);
        fp_scalar_put(to, size, rounded);
    } else if ((w >> 10 & 3) == 3) {
        memmove(to, xxemul_arm_condition_passed(e, (cdisasm_arm_condition)(w >> 12 & 15)) ? from : m, size);
        memset(to + size, 0, 16 - size);
    } else {
        if (xxemul_arm_condition_passed(e, (cdisasm_arm_condition)(w >> 12 & 15))) fp_flags(e, fp_get(from, 0, size), fp_get(m, 0, size), w & 16u);
        else e->arm.pstate = (e->arm.pstate & UINT32_C(0x0fffffff)) | (w & 15) << 28;
    }
    return 1;
}
/* An integer operation on two lanes; *ok is cleared for an unknown one. */
static uint64_t fp_lanes(unsigned op, int u, uint64_t a, uint64_t b, uint64_t d, unsigned size, int *ok)
{
    const int64_t x = (int64_t)xxemul_sign_extend(a, (uint8_t)size), y = (int64_t)xxemul_sign_extend(b, (uint8_t)size);
    switch (op) {
        case 0: return u ? (a + b) >> 1 : (uint64_t)((x + y) >> 1);
        case 2: return u ? (a + b + 1) >> 1 : (uint64_t)((x + y + 1) >> 1);
        case 4: return u ? (a >= b ? (a - b) >> 1 : (uint64_t)(((int64_t)a - (int64_t)b) >> 1)) : (uint64_t)((x - y) >> 1);
        case 6: return (u ? a > b : x > y) ? UINT64_MAX : 0;
        case 7: return (u ? a >= b : x >= y) ? UINT64_MAX : 0;
        case 8: {
            const int shift = (int8_t)b;
            if (shift >= 0) return (unsigned)shift >= size * 8 ? 0 : a << shift;
            if (u) return (unsigned)-shift >= size * 8 ? 0 : a >> -shift;
            return (uint64_t)(x >> ((unsigned)-shift >= size * 8 ? 63 : -shift));
        }
        case 12: return (u ? a > b : x > y) ? a : b;
        case 13: return (u ? a < b : x < y) ? a : b;
        case 14: return u ? (a > b ? a - b : b - a) : (uint64_t)(x > y ? x - y : y - x);
        case 15: return d + (u ? (a > b ? a - b : b - a) : (uint64_t)(x > y ? x - y : y - x));
        case 16: return u ? a - b : a + b;
        case 17: return u ? (a == b ? UINT64_MAX : 0) : (a & b) ? UINT64_MAX : 0;
        case 18: return u ? d - a * b : d + a * b;
        case 19:
            if (u) break;
            return a * b;
    }
    *ok = 0;
    return 0;
}
#include "xxemul_arm_vectors.h"

static int fp_vector(xxemul *e, uint32_t w)
{
    const unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31, total = w >> 30 & 1 ? 16 : 8;
    const int u = w >> 29 & 1;
    const unsigned size = 1u << (w >> 22 & 3);
    uint8_t out[16] = {0}, n[16], m[16], d[16];
    int ok = 1;
    const arm_vec_op decoded = arm_vec_a64_decode(w);
    if (decoded.kind) {
        arm_vec_execute(e->arm.v[decoded.d], e->arm.v[decoded.n], e->arm.v[decoded.m],
                        decoded.kind, decoded.aux, decoded.size, decoded.flags, decoded.immediate, 1);
        return 1;
    }
    memcpy(n, e->arm.v[rn], 16);
    memcpy(m, e->arm.v[rm], 16);
    memcpy(d, e->arm.v[rd], 16);
    if ((w & 0xdf200000u) == 0x5e200000u && (w >> 10 & 3) != 0) { /* Scalar */
        const unsigned op = w >> 11 & 31;
        if (w >> 10 & 1) {
            if (op >= 24) {
                const unsigned width = w >> 22 & 1 ? 8 : 4;
                const double x = fp_get(n, 0, width), y = fp_get(m, 0, width);
                const unsigned high = w >> 23 & 1;
                if (op == 26 && u && high) fp_put(out, 0, width, fabs(fp_binary(3, x, y, width)));
                else if (op == 28) {
                    const uint64_t r = (!u ? x == y : high ? x > y : x >= y) ? UINT64_MAX : 0;
                    memcpy(out, &r, width);
                } else return 0;
            } else arm_vector_put(out, 0, size, fp_lanes(op, u, fp_lane(n, 0, size, 0), fp_lane(m, 0, size, 0), fp_lane(d, 0, size, 0), size, &ok));
        } else if ((w >> 17 & 31) == 16) {
            const unsigned misc = w >> 12 & 31, width = w >> 22 & 1 ? 8 : 4;
            if (misc == 29 && !(w >> 23 & 1)) fp_from_integer(out, 0, width, fp_lane(n, 0, width, !u), !u, 0);
            else if (misc == 27 && w >> 23 & 1) arm_vector_put(out, 0, width, fp_to_integer(fp_get(n, 0, width), width * 8, !u, 3));
            else return 0;
        } else if ((w >> 17 & 31) == 24) {
            if ((w >> 12 & 31) == 27 && !u) arm_vector_put(out, 0, size, fp_lane(n, 0, size, 0) + fp_lane(n, 1, size, 0));
            else if ((w >> 12 & 31) == 13 && u) {
                const unsigned width = w >> 22 & 1 ? 8 : 4;
                fp_put(out, 0, width, fp_binary(2, fp_get(n, 0, width), fp_get(n, 1, width), width));
            } else return 0;
        } else return 0;
        if (ok) memcpy(e->arm.v[rd], out, 16);
        return ok;
    }
    if ((w & 0x9f200400u) == 0x0e200400u) { /* Three same */
        const unsigned op = w >> 11 & 31;
        if (op == 3) {
            const unsigned which = (unsigned)u << 2 | (w >> 22 & 3);
            for (unsigned i = 0; i < total; i++)
                out[i] = which == 0   ? n[i] & m[i]
                         : which == 1 ? n[i] & ~m[i]
                         : which == 2 ? n[i] | m[i]
                         : which == 3 ? n[i] | ~m[i]
                         : which == 4 ? n[i] ^ m[i]
                         : which == 5 ? (uint8_t)((d[i] & n[i]) | (~d[i] & m[i]))
                         : which == 6 ? (uint8_t)((d[i] & ~m[i]) | (n[i] & m[i]))
                                      : (uint8_t)((d[i] & m[i]) | (n[i] & ~m[i]));
        } else if (op >= 24) {
            const unsigned width = w >> 22 & 1 ? 8 : 4, high = w >> 23 & 1, count = total / width;
            for (unsigned i = 0; i < count; i++) {
                const double x = fp_get(n, i, width), y = fp_get(m, i, width);
                double r;
                int compared = -1;
                if (u && (op == 26 || op == 30 || op == 24) && !(op == 26 && high)) { /* Pairwise */
                    const uint8_t *from = i < count / 2 ? n : m;
                    const unsigned at = i % (count / 2) * 2;
                    r = fp_binary(op == 26 ? 2 : op == 30 ? (high ? 5 : 4) : high ? 7 : 6, fp_get(from, at, width), fp_get(from, at + 1, width), width);
                } else if (op == 26) r = u ? fabs(fp_binary(3, x, y, width)) : fp_binary(high ? 3 : 2, x, y, width);
                else if (op == 27) r = fp_binary(0, x, y, width);
                else if (op == 31 && u) r = fp_binary(1, x, y, width);
                else if (op == 25 && !u) r = fp_fused(high ? -x : x, y, fp_get(d, i, width), width);
                else if (op == 30) r = fp_binary(high ? 5 : 4, x, y, width);
                else if (op == 24) r = fp_binary(high ? 7 : 6, x, y, width);
                else if (op == 28) r = 0, compared = !u ? x == y : high ? x > y : x >= y;
                else return 0;
                if (compared >= 0) memset(out + i * width, compared ? 255 : 0, width);
                else fp_put(out, i, width, r);
            }
        } else if (op == 23 || op == 20 || op == 21) {
            const unsigned count = total / size;
            for (unsigned i = 0; i < count; i++) {
                const uint8_t *from = i < count / 2 ? n : m;
                const unsigned at = i % (count / 2) * 2;
                const uint64_t a = fp_lane(from, at, size, 0), b = fp_lane(from, at + 1, size, 0);
                if (op == 23 && u) return 0;
                arm_vector_put(out, i * size, size, op == 23 ? a + b : fp_lanes(op == 20 ? 12 : 13, u, a, b, 0, size, &ok));
            }
        } else
            for (unsigned i = 0; i < total / size; i++) arm_vector_put(out, i * size, size, fp_lanes(op, u, fp_lane(n, i, size, 0), fp_lane(m, i, size, 0), fp_lane(d, i, size, 0), size, &ok));
    } else if ((w & 0x9f3e0c00u) == 0x0e200800u) { /* Two registers, miscellaneous */
        const unsigned op = w >> 12 & 31, width = w >> 22 & 1 ? 8 : 4, high = w >> 23 & 1;
        if (op == 5 && !u) for (unsigned i = 0; i < total; i++) for (unsigned k = 0; k < 8; k++) out[i] = (uint8_t)(out[i] + (n[i] >> k & 1));
        else if (op == 5 && size == 1) for (unsigned i = 0; i < total; i++) out[i] = (uint8_t)~n[i];
        else if (op <= 1) {
            const unsigned group = op == 1 ? 2 : u ? 4 : 8;
            if (size >= group) return 0;
            for (unsigned i = 0; i < total; i += size) memcpy(out + (i / group * group + group - size - i % group), n + i, size);
        } else if (op == 18) { /* XTN */
            memcpy(out, d, total == 16 ? 8 : 0);
            if (u || size == 8) return 0;
            for (unsigned i = 0; i < 8 / size; i++) arm_vector_put(out, (total == 16 ? 8 : 0) + i * size, size, fp_lane(n, i, size * 2, 0));
        } else if (op == 2 || op == 6) {
            for (unsigned i = 0; i < total / size / 2; i++)
                arm_vector_put(out, i * size * 2, size * 2, fp_lane(n, i * 2, size, !u) + fp_lane(n, i * 2 + 1, size, !u) + (op == 6 ? fp_lane(d, i, size * 2, 0) : 0));
        } else if (op >= 8 && op <= 11)
            for (unsigned i = 0; i < total / size; i++) {
                const int64_t x = (int64_t)fp_lane(n, i, size, 1);
                arm_vector_put(out, i * size, size,
                               op == 11 ? (uint64_t)(u ? -x : x < 0 ? -x : x) : (op == 8 ? (u ? x >= 0 : x > 0) : op == 9 ? (u ? x <= 0 : x == 0) : !u && x < 0) ? UINT64_MAX : 0);
            }
        else if (op == 15 && high)
            for (unsigned i = 0; i < total; i++) out[i] = (i + 1) % width ? n[i] : u ? n[i] ^ 0x80 : n[i] & 0x7f;
        else if (op == 29 && !high)
            for (unsigned i = 0; i < total / width; i++) fp_from_integer(out, i, width, fp_lane(n, i, width, !u), !u, 0);
        else if (op == 27 && high)
            for (unsigned i = 0; i < total / width; i++) arm_vector_put(out, i * width, width, fp_to_integer(fp_get(n, i, width), width * 8, !u, 3));
        else if (op == 23 && !u && !high && width == 8)
            for (unsigned i = 0; i < 2; i++) fp_put(out, i, 8, fp_get(n, i + (total == 16 ? 2 : 0), 4));
        else if (op == 22 && !u && !high && width == 8) {
            if (total == 16) memcpy(out, d, 8);
            for (unsigned i = 0; i < 2; i++) fp_put(out, i + (total == 16 ? 2 : 0), 4, fp_get(n, i, 8));
        } else if (op >= 12 && op <= 14 && high)
            for (unsigned i = 0; i < total / width; i++) {
                const double x = fp_get(n, i, width);
                memset(out + i * width, (op == 12 ? (u ? x >= 0 : x > 0) : op == 13 ? (u ? x <= 0 : x == 0) : !u && x < 0) ? 255 : 0, width);
            }
        else return 0;
    } else if ((w & 0x9f3e0c00u) == 0x0e300800u) { /* Across lanes */
        const unsigned op = w >> 12 & 31;
        uint64_t r = fp_lane(n, 0, size, !u && op != 27);
        if (op == 12 || op == 15) {
            double x = fp_get(n, 0, 4);
            for (unsigned i = 1; i < total / 4; i++) x = fp_binary(op == 12 ? (w >> 23 & 1 ? 7 : 6) : w >> 23 & 1 ? 5 : 4, x, fp_get(n, i, 4), 4);
            fp_put(out, 0, 4, x);
        } else {
            for (unsigned i = 1; i < total / size; i++) {
                const uint64_t x = fp_lane(n, i, size, !u);
                if (op == 27 || op == 3) r += x;
                else if (op == 10) r = (u ? x > r : (int64_t)x > (int64_t)r) ? x : r;
                else if (op == 26) r = (u ? x < r : (int64_t)x < (int64_t)r) ? x : r;
                else return 0;
            }
            arm_vector_put(out, 0, op == 3 ? size * 2 : size, r);
        }
    } else if ((w & 0x9f200c00u) == 0x0e200000u) { /* Three different */
        const unsigned op = w >> 12 & 15, from = total == 16 ? 8 / size : 0;
        if (size == 8) return 0;
        if (op == 4 || op == 6) {
            if (u) return 0;
            if (total == 16) memcpy(out, d, 8);
            for (unsigned i = 0; i < 8 / size; i++) {
                const uint64_t a = fp_lane(n, i, size * 2, 0), b = fp_lane(m, i, size * 2, 0);
                arm_vector_put(out, (total == 16 ? 8 : 0) + i * size, size, (op == 4 ? a + b : a - b) >> size * 8);
            }
        } else
            for (unsigned i = 0; i < 8 / size; i++) {
                const uint64_t a = fp_lane(n, op == 1 || op == 3 ? i : from + i, op == 1 || op == 3 ? size * 2 : size, !u), b = fp_lane(m, from + i, size, !u), c = fp_lane(d, i, size * 2, 0);
                const uint64_t apart = (u ? a > b : (int64_t)a > (int64_t)b) ? a - b : b - a;
                uint64_t r;
                switch (op) {
                    case 0:
                    case 1: r = a + b; break;
                    case 2:
                    case 3: r = a - b; break;
                    case 5: r = c + apart; break;
                    case 7: r = apart; break;
                    case 8: r = c + a * b; break;
                    case 10: r = c - a * b; break;
                    case 12: r = a * b; break;
                    default: return 0;
                }
                arm_vector_put(out, i * size * 2, size * 2, r);
            }
    } else if ((w & 0xbf208c00u) == 0x0e000800u) { /* UZP, TRN, ZIP */
        const unsigned op = w >> 12 & 7, count = total / size, second = op >> 2;
        for (unsigned i = 0; i < count; i++) {
            const uint8_t *from;
            unsigned at;
            if ((op & 3) == 1) from = i < count / 2 ? n : m, at = i % (count / 2) * 2 + second;
            else if ((op & 3) == 2) from = i & 1 ? m : n, at = (i & ~1u) + second;
            else if ((op & 3) == 3) from = i & 1 ? m : n, at = i / 2 + (second ? count / 2 : 0);
            else return 0;
            memcpy(out + i * size, from + at * size, size);
        }
    } else if ((w & 0xbfe08c00u) == 0x0e000000u) { /* TBL, TBX */
        const unsigned registers = (w >> 13 & 3) + 1;
        for (unsigned i = 0; i < total; i++) {
            if (m[i] < registers * 16) out[i] = e->arm.v[(rn + m[i] / 16) & 31][m[i] % 16];
            else if (w >> 12 & 1) out[i] = d[i];
        }
    } else if ((w & 0x9f800400u) == 0x0f000400u && w >> 19 & 15) { /* Shifts by a constant */
        const unsigned op = w >> 11 & 31, code = w >> 16 & 127, lane = code >> 6 ? 8 : code >> 5 ? 4 : code >> 4 ? 2 : 1, right = lane * 16 - code, left = code - lane * 8;
        if (op == 16 || op == 17) {
            if (total == 16) memcpy(out, d, 8);
            if (u || lane == 8) return 0;
            for (unsigned i = 0; i < 8 / lane; i++) {
                uint64_t a = fp_lane(n, i, lane * 2, 0);
                if (op == 17) a += UINT64_C(1) << (right - 1);
                arm_vector_put(out, (total == 16 ? 8 : 0) + i * lane, lane, a >> right);
            }
        } else
            for (unsigned i = 0; i < total / lane; i++) {
                const uint64_t a = fp_lane(n, i, lane, !u), c = fp_lane(d, i, lane, 0);
                const uint64_t shifted = right >= 64 ? (u ? 0 : (uint64_t)((int64_t)a >> 63)) : u ? a >> right : (uint64_t)((int64_t)a >> right);
                uint64_t r;
                if (op == 0) r = shifted;
                else if (op == 2) r = c + shifted;
                else if (op == 10 && !u) r = a << left;
                else if (op == 10) r = (c & ~(UINT64_MAX << left)) | a << left;
                else if (op == 8 && u) r = right >= lane * 8 ? c : (c & ~((lane == 8 ? UINT64_MAX : (UINT64_C(1) << lane * 8) - 1) >> right)) | a >> right;
                else return 0;
                arm_vector_put(out, i * lane, lane, r);
            }
    } else if ((w & 0x9f000400u) == 0x0f000000u) { /* By an element */
        const unsigned op = w >> 12 & 15, high = w >> 11 & 1, low = w >> 21 & 1, third = w >> 20 & 1;
        /* The S and D forms have their own decoder. Keep the existing
         * interpretation of FP encodings outside that decoder, including H. */
        if (!u && (op == 1 || op == 5 || op == 9)) {
            const unsigned width = w >> 22 & 1 ? 8 : 4;
            const double y = fp_get(e->arm.v[rm], width == 8 ? high : high << 1 | low, width);
            for (unsigned i = 0; i < total / width; ++i) {
                const double x = fp_get(n, i, width);
                fp_put(out, i, width, op == 9 ? fp_binary(0, x, y, width)
                                             : fp_fused(op == 5 ? -x : x, y, fp_get(d, i, width), width));
            }
            memcpy(e->arm.v[rd], out, 16);
            return 1;
        }
        if (size != 2 && size != 4) return 0;
        const uint8_t *element = size == 2 ? e->arm.v[rm & 15] : m;
        const unsigned at = size == 2 ? high << 2 | low << 1 | third : high << 1 | low;
        const int wide = op == 2 || op == 6 || op == 10;
        const uint64_t b = fp_lane(element, at, size, wide && !u);
        if (!wide && !(op == 8 && !u) && !((op == 0 || op == 4) && u)) return 0;
        for (unsigned i = 0; i < (wide ? 8 : total) / size; i++) {
            const uint64_t a = fp_lane(n, i + (wide && total == 16 ? 8 / size : 0), size, wide && !u), c = fp_lane(d, i, wide ? size * 2 : size, 0);
            arm_vector_put(out, i * (wide ? size * 2 : size), wide ? size * 2 : size, op == 8 || op == 10 ? a * b : op == 0 || op == 2 ? c + a * b : c - a * b);
        }
    } else return 0;
    if (ok) memcpy(e->arm.v[rd], out, 16);
    return ok;
}
/* LD1..LD4, ST1..ST4 of whole registers and of one element, and LD1R..LD4R. */
static int fp_structures(xxemul *e, uint32_t w, xxemul_status *status)
{
    const unsigned rt = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31, total = w >> 30 & 1 ? 16 : 8;
    const int load = w >> 22 & 1, post = w >> 23 & 1;
    if ((w & 0xbe000000u) != 0x0c000000u) return 0;
    const uint64_t base = rn == 31 ? e->arm.sp : e->arm.gpr[rn];
    uint64_t at = base;
    *status = XXEMUL_STATUS_OK;
    if (!(w >> 24 & 1)) {
        const unsigned op = w >> 12 & 15, size = 1u << (w >> 10 & 3);
        const unsigned registers = op == 0 || op == 2 ? 4 : op == 4 || op == 6 ? 3 : op == 7 ? 1 : op == 8 || op == 10 ? 2 : 0;
        const int whole = op == 2 || op == 6 || op == 7 || op == 10;
        if (!registers || w >> 21 & 1) return 0;
        for (unsigned i = 0; i < (whole ? registers : total / size) && *status == XXEMUL_STATUS_OK; i++)
            for (unsigned k = 0; k < (whole ? total / size : registers) && *status == XXEMUL_STATUS_OK; k++, at += size) {
                uint8_t *v = e->arm.v[(rt + (whole ? i : k)) & 31] + (whole ? k : i) * size;
                *status = load ? xxemul_read_memory(e, at, v, size) : xxemul_write_memory(e, at, v, size);
            }
        for (unsigned i = 0; load && total == 8 && i < registers; i++) memset(e->arm.v[(rt + i) & 31] + 8, 0, 8);
    } else {
        const unsigned op = w >> 13 & 7, registers = ((op & 1) << 1 | (w >> 21 & 1)) + 1, scale = op >> 1;
        unsigned size = 1u << scale, index = (w >> 30 & 1) << 3 | (w >> 12 & 1) << 2 | (w >> 10 & 3);
        if (scale == 3) size = 1u << (w >> 10 & 3);
        else if (scale == 2 && w >> 10 & 1) size = 8;
        index /= scale == 3 ? 1 : size;
        for (unsigned k = 0; k < registers && *status == XXEMUL_STATUS_OK; k++, at += size) {
            uint8_t *v = e->arm.v[(rt + k) & 31];
            if (scale == 3) {
                uint8_t one[8];
                if (!load) return 0;
                *status = xxemul_read_memory(e, at, one, size);
                if (*status != XXEMUL_STATUS_OK) break; /* a fault leaves the register as it was */
                memset(v, 0, 16);
                for (unsigned i = 0; i < total; i += size) memcpy(v + i, one, size);
            } else *status = load ? xxemul_read_memory(e, at, v + index * size, size) : xxemul_write_memory(e, at, v + index * size, size);
        }
    }
    if (*status == XXEMUL_STATUS_OK && post) {
        const uint64_t next = base + (rm == 31 ? at - base : e->arm.gpr[rm]);
        if (rn == 31) e->arm.sp = next;
        else e->arm.gpr[rn] = next;
    }
    return 1;
}
static int xxemul_arm_fp(xxemul *e, uint64_t pc, xxemul_status *status)
{
    uint8_t b[4];
    if (xxemul_read_memory(e, pc, b, 4) != XXEMUL_STATUS_OK) return 0;
    const uint32_t w = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    if (fp_structures(e, w, status)) return 1;
    /* Hints that change nothing here: BTI and the prefetches. */
    const int hint = (w & 0xffffff3fu) == 0xd503241fu || (w & 0xffc00000u) == 0xf9800000u || (w & 0xffe00c00u) == 0xf8a00800u || (w & 0xffe00c00u) == 0xf8800000u;
    if (!hint && !fp_scalar(e, w) && !fp_vector(e, w)) return 0;
    *status = XXEMUL_STATUS_OK;
    return 1;
}
#endif
