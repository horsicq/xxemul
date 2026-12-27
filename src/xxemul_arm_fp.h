/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* AArch64 floating point and Advanced SIMD, read from the instruction word.
 * It serves what xxemul_arm_simd.h does not describe. Round to nearest, no
 * exception flags. Included by xxemul_arm.c. */
#ifndef XXEMUL_ARM_FP_H
#define XXEMUL_ARM_FP_H
#include <math.h>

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
    return r != r ? (double)NAN : r;
}
static uint64_t fp_to_integer(double x, unsigned bits, int is_signed, unsigned mode)
{
    x = mode == 0 ? nearbyint(x) : mode == 1 ? ceil(x) : mode == 2 ? floor(x) : mode == 4 ? (x < 0 ? ceil(x - 0.5) : floor(x + 0.5)) : trunc(x);
    if (x != x) return 0;
    const double top = ldexp(1.0, (int)(is_signed ? bits - 1 : bits)), low = is_signed ? -top : 0;
    if (x >= top) return is_signed ? (UINT64_C(1) << (bits - 1)) - 1 : bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    if (x <= low) return is_signed ? (bits == 64 ? UINT64_C(1) << 63 : UINT64_C(0x80000000)) : 0;
    return is_signed ? (uint64_t)(int64_t)x & (bits == 64 ? UINT64_MAX : UINT32_MAX) : (uint64_t)x;
}
static void fp_from_integer(uint8_t *v, unsigned i, unsigned size, uint64_t value, int is_signed, unsigned fraction)
{
    if (size == 4) {
        const float f = ldexpf(is_signed ? (float)(int64_t)value : (float)value, -(int)fraction);
        memcpy(v + i * 4, &f, 4);
    } else fp_put(v, i, 8, ldexp(is_signed ? (double)(int64_t)value : (double)value, -(int)fraction));
}
static void fp_flags(xxemul *e, double x, double y)
{
    e->arm.pstate = (e->arm.pstate & UINT32_C(0x0fffffff)) | (x != x || y != y ? UINT32_C(0x30000000) : x == y ? UINT32_C(0x60000000) : x < y ? UINT32_C(0x80000000) : UINT32_C(0x20000000));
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
static int fp_scalar(xxemul *e, uint32_t w)
{
    const unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31, ra = w >> 10 & 31, size = w >> 22 & 1 ? 8 : 4, whole = w >> 31 ? 64 : 32;
    uint8_t out[16] = {0};
    const uint8_t *n = e->arm.v[rn], *m = e->arm.v[rm];
    uint64_t value;
    if (w >> 23 & 1) return 0;
    if ((w & 0x7f000000u) == 0x1f000000u) {
        const int minus = w >> 15 & 1, negated = w >> 21 & 1;
        double x = fp_get(n, 0, size), a = fp_get(e->arm.v[ra], 0, size);
        if (minus != negated) x = -x;
        fp_put(out, 0, size, fp_fused(x, fp_get(m, 0, size), negated ? -a : a, size));
        memcpy(e->arm.v[rd], out, 16);
        return 1;
    }
    if ((w & 0x7f000000u) != 0x1e000000u) return 0;
    if (!(w >> 21 & 1)) { /* Fixed point */
        const unsigned op = w >> 16 & 31, fraction = 64 - ra - ((w >> 15 & 1) ? 32 : 0);
        const unsigned scale = 64 - (w >> 10 & 63);
        (void)fraction;
        if (op == 2 || op == 3) {
            value = fp_x(e, rn);
            if (whole == 32) value = op == 2 ? (uint64_t)(int64_t)(int32_t)value : (uint32_t)value;
            fp_from_integer(out, 0, size, value, op == 2, scale);
            memcpy(e->arm.v[rd], out, 16);
            return 1;
        }
        if (op != 24 && op != 25) return 0;
        value = fp_to_integer(ldexp(fp_get(n, 0, size), (int)scale), whole, op == 24, 3);
        if (rd != 31) e->arm.gpr[rd] = value;
        return 1;
    }
    if (!(w >> 10 & 63)) {
        const unsigned op = w >> 16 & 7, mode = w >> 19 & 3;
        if (op == 2 || op == 3) {
            value = fp_x(e, rn);
            if (whole == 32) value = op == 2 ? (uint64_t)(int64_t)(int32_t)value : (uint32_t)value;
            fp_from_integer(out, 0, size, value, op == 2, 0);
        } else if (op == 7 && !mode) {
            value = fp_x(e, rn);
            memcpy(out, &value, size);
        } else {
            if (op == 6 && !mode) value = arm_vector_lane(n, 0, size);
            else if (op < 2 || op == 4 || op == 5) value = fp_to_integer(fp_get(n, 0, size), whole, !(op & 1), op >= 4 ? 4 : mode);
            else return 0;
            if (rd != 31) e->arm.gpr[rd] = value;
            return 1;
        }
    } else if ((w & 0xfc07u) == 0x2000u) {
        fp_flags(e, fp_get(n, 0, size), w >> 3 & 1 ? 0.0 : fp_get(m, 0, size));
        return 1;
    } else if ((w & 0x1fe0u) == 0x1000u) {
        value = fp_constant(w >> 13 & 255, size);
        memcpy(out, &value, size);
    } else if ((w & 0x7c00u) == 0x4000u) {
        const unsigned op = w >> 15 & 63;
        const double x = fp_get(n, 0, size);
        memcpy(out, n, size);
        if (op == 1) out[size - 1] &= 0x7f;
        else if (op == 2) out[size - 1] ^= 0x80;
        else if (op == 3) fp_put(out, 0, size, x < 0 ? (double)NAN : size == 4 ? (double)sqrtf((float)x) : sqrt(x));
        else if (op == 4 || op == 5) memset(out, 0, 16), fp_put(out, 0, op == 4 ? 4 : 8, x);
        else if (op >= 8 && op <= 15 && op != 13) fp_put(out, 0, size, op == 9 ? ceil(x) : op == 10 ? floor(x) : op == 11 ? trunc(x) : op == 12 ? copysign(x < 0 ? ceil(x - 0.5) : floor(x + 0.5), x) : nearbyint(x));
        else if (op) return 0;
    } else if ((w >> 10 & 3) == 2) {
        if ((w >> 12 & 15) > 8) return 0;
        fp_put(out, 0, size, fp_binary(w >> 12 & 15, fp_get(n, 0, size), fp_get(m, 0, size), size));
    } else if ((w >> 10 & 3) == 3) {
        memcpy(out, xxemul_arm_condition_passed(e, (cdisasm_arm_condition)(w >> 12 & 15)) ? n : m, size);
    } else {
        if (xxemul_arm_condition_passed(e, (cdisasm_arm_condition)(w >> 12 & 15))) fp_flags(e, fp_get(n, 0, size), fp_get(m, 0, size));
        else e->arm.pstate = (e->arm.pstate & UINT32_C(0x0fffffff)) | (w & 15) << 28;
        return 1;
    }
    memcpy(e->arm.v[rd], out, 16);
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
static int fp_vector(xxemul *e, uint32_t w)
{
    const unsigned rd = w & 31, rn = w >> 5 & 31, rm = w >> 16 & 31, total = w >> 30 & 1 ? 16 : 8;
    const int u = w >> 29 & 1;
    const unsigned size = 1u << (w >> 22 & 3);
    uint8_t out[16] = {0}, n[16], m[16], d[16];
    int ok = 1;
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
        if ((op == 1 || op == 5 || op == 9) && !u) {
            const unsigned width = w >> 22 & 1 ? 8 : 4;
            const double y = fp_get(e->arm.v[rm], width == 8 ? high : high << 1 | low, width);
            for (unsigned i = 0; i < total / width; i++) {
                const double x = fp_get(n, i, width);
                fp_put(out, i, width, op == 9 ? fp_binary(0, x, y, width) : fp_fused(op == 5 ? -x : x, y, fp_get(d, i, width), width));
            }
        } else {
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
