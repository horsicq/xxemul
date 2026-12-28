/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* The MIPS32r2 floating unit with registers in pairs (FR = 0, what o32 "fp32"
 * and "fpxx" programs run with): a double is an even register and the odd one
 * above it, its high half. Round to nearest, no exception flags; a multiply
 * and add rounds twice, as release 2 does. Included by xxemul_mips.c. */
#ifndef XXEMUL_MIPS_FP_H
#define XXEMUL_MIPS_FP_H
#include <math.h>

/* Keep the arithmetic out of the integer loop and use the same compiled
 * operations in both paths, including the host's choice of NaN operand. */
#if defined(_MSC_VER)
#define MIPS_FP_OUT_OF_LINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define MIPS_FP_OUT_OF_LINE __attribute__((noinline))
#else
#define MIPS_FP_OUT_OF_LINE
#endif

static uint64_t mips_fp_pair(const xxemul *e, unsigned f)
{
    return (uint64_t)e->mips_fpr[f | 1u] << 32 | e->mips_fpr[f & 30u];
}
static void mips_fp_set_pair(xxemul *e, unsigned f, uint64_t value)
{
    e->mips_fpr[f & 30u] = (uint32_t)value;
    e->mips_fpr[f | 1u] = (uint32_t)(value >> 32);
}
static double mips_fp_get(const xxemul *e, unsigned f, int wide)
{
    if (wide) {
        const uint64_t bits = mips_fp_pair(e, f);
        double value;
        memcpy(&value, &bits, 8);
        return value;
    }
    float value;
    memcpy(&value, &e->mips_fpr[f], 4);
    return value;
}
static void mips_fp_put(xxemul *e, unsigned f, int wide, double value)
{
    if (wide) {
        uint64_t bits;
        memcpy(&bits, &value, 8);
        mips_fp_set_pair(e, f, bits);
    } else {
        const float narrow = (float)value;
        memcpy(&e->mips_fpr[f], &narrow, 4);
    }
}
static uint32_t mips_fp_word(double value)
{
    return value >= -2147483648.0 && value < 2147483648.0 ? (uint32_t)(int32_t)value : 0x7fffffffu;
}
/* COP1 but its branches; 0 when it is not described. */
static MIPS_FP_OUT_OF_LINE int mips_fp_cop1(xxemul *e, uint32_t w, uint32_t *general)
{
    const unsigned form = w >> 21 & 31u, ft = w >> 16 & 31u, fs = w >> 11 & 31u, fd = w >> 6 & 31u, fn = w & 63u;
    const int wide = form == 17u;
    double a, b;
    switch (form) {
        case 0: general[ft] = e->mips_fpr[fs]; return 1;
        case 2: general[ft] = fs == 31u ? (uint32_t)(e->mips_fcc & 1u) << 23 | (uint32_t)(e->mips_fcc >> 1) << 25 : 0; return fs == 31u;
        case 3: general[ft] = e->mips_fpr[fs | 1u]; return 1;
        case 4: e->mips_fpr[fs] = general[ft]; return 1;
        case 7: e->mips_fpr[fs | 1u] = general[ft]; return 1;
        case 20:
            if (fn != 32u && fn != 33u) return 0;
            mips_fp_put(e, fd, fn == 33u, (double)(int32_t)e->mips_fpr[fs]);
            return 1;
        case 16:
        case 17: break;
        default: return 0;
    }
    if (wide && fs & 1u) return 0;
    a = mips_fp_get(e, fs, wide);
    if (fn >= 48u) {
        const unsigned cc = w >> 8 & 7u;
        if (wide && ft & 1u) return 0;
        b = mips_fp_get(e, ft, wide);
        const int holds = a != a || b != b ? fn & 1u : ((fn & 2u) && a == b) || ((fn & 4u) && a < b);
        e->mips_fcc = (uint8_t)((e->mips_fcc & ~(1u << cc)) | (unsigned)holds << cc);
        return 1;
    }
    switch (fn) {
        case 0:
        case 1:
        case 2:
        case 3:
            if (wide && (ft | fd) & 1u) return 0;
            b = mips_fp_get(e, ft, wide);
            if (wide) mips_fp_put(e, fd, 1, fn == 0u ? a + b : fn == 1u ? a - b : fn == 2u ? a * b : a / b);
            else {
                const float x = (float)a, y = (float)b, z = fn == 0u ? x + y : fn == 1u ? x - y : fn == 2u ? x * y : x / y;
                memcpy(&e->mips_fpr[fd], &z, 4);
            }
            return 1;
        case 4: mips_fp_put(e, fd, wide, wide ? sqrt(a) : (double)sqrtf((float)a)); return 1;
        case 5:
        case 6:
        case 7: { /* The sign alone changes, whatever the value. */
            const uint32_t high = e->mips_fpr[wide ? fs | 1u : fs], low = e->mips_fpr[fs];
            const uint32_t changed = fn == 5u ? high & 0x7fffffffu : fn == 7u ? high ^ 0x80000000u : high;
            if (wide) mips_fp_set_pair(e, fd, (uint64_t)changed << 32 | low);
            else e->mips_fpr[fd] = changed;
            return 1;
        }
        case 12:
        case 13:
        case 14:
        case 15:
        case 36: e->mips_fpr[fd] = a != a ? 0x7fffffffu : mips_fp_word(fn == 13u ? trunc(a) : fn == 14u ? ceil(a) : fn == 15u ? floor(a) : nearbyint(a)); return 1;
        case 17:
        case 18:
        case 19: {
            const int move = fn == 17u ? (e->mips_fcc >> (ft >> 2) & 1u) == (ft & 1u) : (general[ft] != 0) == (fn == 19u);
            if (!move) return 1;
            if (wide) mips_fp_set_pair(e, fd, mips_fp_pair(e, fs));
            else e->mips_fpr[fd] = e->mips_fpr[fs];
            return 1;
        }
        case 32:
            if (!wide) return 0;
            mips_fp_put(e, fd, 0, a);
            return 1;
        case 33:
            if (wide) return 0;
            mips_fp_put(e, fd, 1, a);
            return 1;
        default: return 0;
    }
}
/* COP1X: indexed memory is the caller's; 1 done, 0 not described. */
static MIPS_FP_OUT_OF_LINE int mips_fp_multiply_add(xxemul *e, uint32_t w)
{
    const unsigned fr = w >> 21 & 31u, ft = w >> 16 & 31u, fs = w >> 11 & 31u, fd = w >> 6 & 31u, kind = w >> 3 & 7u, form = w & 7u;
    const int wide = form == 1u;
    if (kind < 4u || form > 1u || (wide && (fr | ft | fs | fd) & 1u)) return 0;
    const double a = mips_fp_get(e, fs, wide), b = mips_fp_get(e, ft, wide), c = mips_fp_get(e, fr, wide);
    if (wide) {
        const double product = a * b, sum = kind & 1u ? product - c : product + c;
        mips_fp_put(e, fd, 1, kind >= 6u ? -sum : sum);
    } else {
        const float product = (float)a * (float)b, sum = kind & 1u ? product - (float)c : product + (float)c;
        mips_fp_put(e, fd, 0, kind >= 6u ? -sum : sum);
    }
    return 1;
}
#undef MIPS_FP_OUT_OF_LINE
#endif
