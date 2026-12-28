/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* The MIPS64r2 floating unit with 32 registers of 64 bits (FR = 1, what n64
 * programs run with). Round to nearest, no exception flags; a multiply and add
 * rounds twice, as release 2 does. A value of 32 bits leaves the high half of
 * its register clear. Included by xxemul_mips64.c. */
#ifndef XXEMUL_MIPS64_FP_H
#define XXEMUL_MIPS64_FP_H
#include <math.h>

/* Both execution paths use the same compiled arithmetic, including NaNs. */
#if defined(_MSC_VER)
#define M64_FP_OUT_OF_LINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define M64_FP_OUT_OF_LINE __attribute__((noinline))
#else
#define M64_FP_OUT_OF_LINE
#endif

static double m64_fp_get(const xxemul *e, unsigned f, int wide)
{
    double value;
    float narrow;
    if (!wide) {
        const uint32_t bits = (uint32_t)e->mips64_fpr[f];
        memcpy(&narrow, &bits, 4);
        return narrow;
    }
    memcpy(&value, &e->mips64_fpr[f], 8);
    return value;
}
static void m64_fp_put(xxemul *e, unsigned f, int wide, double value)
{
    if (wide) memcpy(&e->mips64_fpr[f], &value, 8);
    else {
        const float narrow = (float)value;
        uint32_t bits;
        memcpy(&bits, &narrow, 4);
        e->mips64_fpr[f] = bits;
    }
}
/* round, trunc, ceil, floor: the order of the function codes */
static double m64_fp_round(double value, unsigned how)
{
    return how == 0u ? nearbyint(value) : how == 1u ? trunc(value) : how == 2u ? ceil(value) : floor(value);
}
static uint32_t m64_fp_word(double value)
{
    return value >= -2147483648.0 && value < 2147483648.0 ? (uint32_t)(int32_t)value : 0x7fffffffu;
}
static uint64_t m64_fp_long(double value)
{
    return value >= -9223372036854775808.0 && value < 9223372036854775808.0 ? (uint64_t)(int64_t)value : (uint64_t)INT64_MAX;
}
/* COP1 but its branches; 0 when it is not described. */
static M64_FP_OUT_OF_LINE int m64_fp_cop1(xxemul *e, uint32_t w, uint64_t *general)
{
    const unsigned form = w >> 21 & 31u, ft = w >> 16 & 31u, fs = w >> 11 & 31u, fd = w >> 6 & 31u, fn = w & 63u;
    const int wide = form == 17u;
    uint64_t *r = e->mips64_fpr;
    double a, b;
    switch (form) {
        case 0: general[ft] = (uint64_t)(int64_t)(int32_t)(uint32_t)r[fs]; return 1;
        case 1: general[ft] = r[fs]; return 1;
        case 2: general[ft] = fs == 31u ? (uint32_t)(e->mips_fcc & 1u) << 23 | (uint32_t)(e->mips_fcc >> 1) << 25 : 0; return fs == 31u;
        case 3: general[ft] = (uint64_t)(int64_t)(int32_t)(uint32_t)(r[fs] >> 32); return 1;
        case 4: r[fs] = (uint32_t)general[ft]; return 1;
        case 5: r[fs] = general[ft]; return 1;
        case 6: /* The rounding mode stays "to nearest": anything else is refused. */
            if (fs != 31u || (general[ft] & 3u)) return 0;
            e->mips_fcc = (uint8_t)((general[ft] >> 23 & 1u) | (general[ft] >> 25 & 0x7fu) << 1);
            return 1;
        case 7: r[fs] = (uint32_t)r[fs] | general[ft] << 32; return 1;
        case 20:
            if (fn != 32u && fn != 33u) return 0;
            m64_fp_put(e, fd, fn == 33u, (double)(int32_t)(uint32_t)r[fs]);
            return 1;
        case 21:
            if (fn == 32u) { /* one rounding only: not through a double */
                const float narrow = (float)(int64_t)r[fs];
                uint32_t bits;
                memcpy(&bits, &narrow, 4);
                r[fd] = bits;
            } else if (fn == 33u) m64_fp_put(e, fd, 1, (double)(int64_t)r[fs]);
            else return 0;
            return 1;
        case 16:
        case 17: break;
        default: return 0;
    }
    a = m64_fp_get(e, fs, wide);
    if (fn >= 48u) {
        const unsigned cc = w >> 8 & 7u;
        int holds;
        b = m64_fp_get(e, ft, wide);
        holds = a != a || b != b ? fn & 1u : ((fn & 2u) && a == b) || ((fn & 4u) && a < b);
        e->mips_fcc = (uint8_t)((e->mips_fcc & ~(1u << cc)) | (unsigned)holds << cc);
        return 1;
    }
    switch (fn) {
        case 0:
        case 1:
        case 2:
        case 3:
            b = m64_fp_get(e, ft, wide);
            if (wide) m64_fp_put(e, fd, 1, fn == 0u ? a + b : fn == 1u ? a - b : fn == 2u ? a * b : a / b);
            else {
                const float x = (float)a, y = (float)b, z = fn == 0u ? x + y : fn == 1u ? x - y : fn == 2u ? x * y : x / y;
                uint32_t bits;
                memcpy(&bits, &z, 4);
                r[fd] = bits;
            }
            return 1;
        case 4: m64_fp_put(e, fd, wide, wide ? sqrt(a) : (double)sqrtf((float)a)); return 1;
        case 5:
        case 6:
        case 7: { /* The sign alone changes, whatever the value. */
            const uint64_t sign = wide ? UINT64_C(1) << 63 : UINT64_C(1) << 31, bits = wide ? r[fs] : (uint32_t)r[fs];
            r[fd] = fn == 5u ? bits & ~sign : fn == 7u ? bits ^ sign : bits;
            return 1;
        }
        case 8:
        case 9:
        case 10:
        case 11: r[fd] = a != a ? (uint64_t)INT64_MAX : m64_fp_long(m64_fp_round(a, fn - 8u)); return 1;
        case 37: r[fd] = a != a ? (uint64_t)INT64_MAX : m64_fp_long(nearbyint(a)); return 1;
        case 12:
        case 13:
        case 14:
        case 15: r[fd] = a != a ? 0x7fffffffu : m64_fp_word(m64_fp_round(a, fn - 12u)); return 1;
        case 36: r[fd] = a != a ? 0x7fffffffu : m64_fp_word(nearbyint(a)); return 1;
        case 17:
        case 18:
        case 19:
            if (fn == 17u ? (e->mips_fcc >> (ft >> 2) & 1u) == (ft & 1u) : (general[ft] != 0) == (fn == 19u)) r[fd] = wide ? r[fs] : (uint32_t)r[fs];
            return 1;
        case 32:
            if (!wide) return 0;
            m64_fp_put(e, fd, 0, a);
            return 1;
        case 33:
            if (wide) return 0;
            m64_fp_put(e, fd, 1, a);
            return 1;
        default: return 0;
    }
}
/* COP1X: indexed memory is the caller's; 1 done, 0 not described. */
static M64_FP_OUT_OF_LINE int m64_fp_multiply_add(xxemul *e, uint32_t w)
{
    const unsigned fr = w >> 21 & 31u, ft = w >> 16 & 31u, fs = w >> 11 & 31u, fd = w >> 6 & 31u, kind = w >> 3 & 7u, form = w & 7u;
    const int wide = form == 1u;
    double a, b, c;
    if (kind < 4u || form > 1u) return 0;
    a = m64_fp_get(e, fs, wide);
    b = m64_fp_get(e, ft, wide);
    c = m64_fp_get(e, fr, wide);
    if (wide) {
        const double product = a * b, sum = kind & 1u ? product - c : product + c;
        m64_fp_put(e, fd, 1, kind >= 6u ? -sum : sum);
    } else {
        const float product = (float)a * (float)b, sum = kind & 1u ? product - (float)c : product + (float)c;
        m64_fp_put(e, fd, 0, kind >= 6u ? -sum : sum);
    }
    return 1;
}
#undef M64_FP_OUT_OF_LINE
#endif
