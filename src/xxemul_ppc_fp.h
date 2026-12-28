/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* The PowerPC floating unit and the scalar and vector instructions compilers
 * use (VSX, AltiVec): round to nearest, no exception flags. A register of the
 * 64 is two doublewords, [0] the first in the processor's own numbering; the
 * floating registers are the first doublewords of 0..31, the vector ones are
 * 32..63. Included by xxemul_ppc.c. */
#ifndef XXEMUL_PPC_FP_H
#define XXEMUL_PPC_FP_H
#include <math.h>

static double ppc_fp_get(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, 8);
    return value;
}
static uint64_t ppc_fp_bits(double value)
{
    uint64_t bits;
    memcpy(&bits, &value, 8);
    return bits;
}
static float ppc_fp_get32(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, 4);
    return value;
}
static uint32_t ppc_fp_bits32(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    return bits;
}
/* A double as the single a store writes, and back. */
static uint32_t ppc_fp_single_bits(uint64_t bits)
{
    return ppc_fp_bits32((float)ppc_fp_get(bits));
}
static uint64_t ppc_fp_double_bits(uint32_t bits)
{
    return ppc_fp_bits((double)ppc_fp_get32(bits));
}
static inline uint64_t ppc_fp_store_vsr(const uint64_t vsr[2], int single)
{
    return single ? ppc_fp_single_bits(vsr[0]) : vsr[0];
}
static inline void ppc_fp_load_vsr(uint64_t vsr[2], uint64_t value, int single)
{
    vsr[0] = single ? ppc_fp_double_bits((uint32_t)value) : value;
    vsr[1] = 0;
}
static uint64_t ppc_fp_to_int(double v, int wide, int is_signed)
{
    if (v != v) return is_signed ? (wide ? UINT64_C(0x8000000000000000) : UINT64_C(0xffffffff80000000)) : 0;
    if (is_signed) {
        if (wide) return v >= 9223372036854775808.0 ? UINT64_C(0x7fffffffffffffff) : v < -9223372036854775808.0 ? UINT64_C(0x8000000000000000) : (uint64_t)(int64_t)v;
        return v >= 2147483648.0 ? UINT64_C(0x7fffffff) : v <= -2147483649.0 ? UINT64_C(0xffffffff80000000) : (uint64_t)(int64_t)(int32_t)v;
    }
    if (v <= -1.0) return 0;
    if (wide) return v >= 18446744073709551616.0 ? UINT64_MAX : (uint64_t)v;
    return v >= 4294967296.0 ? UINT64_C(0xffffffff) : (uint64_t)(uint32_t)v;
}
static unsigned ppc_fp_relation(double a, double b)
{
    return a < b ? 8u : a > b ? 4u : a == b ? 2u : 1u;
}
static xxemul_status ppc_fp_execute(xxemul *e, uint32_t word)
{
    const unsigned major = word >> 26, frt = word >> 21 & 31u, fra = word >> 16 & 31u, frb = word >> 11 & 31u, frc = word >> 6 & 31u, xo = word >> 1 & 1023u;
    const int single = major == 59;
    const uint64_t ab = e->ppc_vsr[fra][0], bb = e->ppc_vsr[frb][0], cb = e->ppc_vsr[frc][0];
    const double a = ppc_fp_get(ab), b = ppc_fp_get(bb), c = ppc_fp_get(cb);
    double v;
    uint64_t bits;
    if (xo & 16u) { /* The forms with three sources. */
        switch (xo & 31u) {
            case 18: v = a / b; break;
            case 20: v = a - b; break;
            case 21: v = a + b; break;
            case 22: v = sqrt(b); break;
            case 23: /* fsel */
                if (single) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                e->ppc_vsr[frt][0] = a >= 0.0 ? cb : bb;
                return XXEMUL_STATUS_OK;
            case 25: v = a * c; break;
            case 28: v = single ? (double)fmaf((float)a, (float)c, -(float)b) : fma(a, c, -b); break;
            case 29: v = single ? (double)fmaf((float)a, (float)c, (float)b) : fma(a, c, b); break;
            case 30: v = single ? -(double)fmaf((float)a, (float)c, -(float)b) : -fma(a, c, -b); break;
            case 31: v = single ? -(double)fmaf((float)a, (float)c, (float)b) : -fma(a, c, b); break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        e->ppc_vsr[frt][0] = ppc_fp_bits(single ? (double)(float)v : v);
        return XXEMUL_STATUS_OK;
    }
    if (single) {
        if (xo == 846) bits = ppc_fp_bits((double)(float)(int64_t)bb);
        else if (xo == 974) bits = ppc_fp_bits((double)(float)bb);
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        e->ppc_vsr[frt][0] = bits;
        return XXEMUL_STATUS_OK;
    }
    switch (xo) {
        case 0:
        case 32: { /* fcmpu, fcmpo */
            const unsigned shift = 28u - 4u * (word >> 23 & 7u);
            e->ppc.cr = (e->ppc.cr & ~(UINT32_C(15) << shift)) | (uint32_t)ppc_fp_relation(a, b) << shift;
            return XXEMUL_STATUS_OK;
        }
        case 8: bits = (bb & ~UINT64_C(0x8000000000000000)) | (ab & UINT64_C(0x8000000000000000)); break; /* fcpsgn */
        case 12: bits = ppc_fp_bits((double)(float)b); break;
        case 14: bits = ppc_fp_to_int(nearbyint(b), 0, 1); break;
        case 15: bits = ppc_fp_to_int(b, 0, 1); break;
        case 142: bits = ppc_fp_to_int(nearbyint(b), 0, 0); break;
        case 143: bits = ppc_fp_to_int(b, 0, 0); break;
        case 814: bits = ppc_fp_to_int(nearbyint(b), 1, 1); break;
        case 815: bits = ppc_fp_to_int(b, 1, 1); break;
        case 942: bits = ppc_fp_to_int(nearbyint(b), 1, 0); break;
        case 943: bits = ppc_fp_to_int(b, 1, 0); break;
        case 846: bits = ppc_fp_bits((double)(int64_t)bb); break;
        case 974: bits = ppc_fp_bits((double)bb); break;
        case 40: bits = bb ^ UINT64_C(0x8000000000000000); break;
        case 72: bits = bb; break;
        case 136: bits = bb | UINT64_C(0x8000000000000000); break;
        case 264: bits = bb & ~UINT64_C(0x8000000000000000); break;
        case 392: bits = ppc_fp_bits(round(b)); break;
        case 424: bits = ppc_fp_bits(trunc(b)); break;
        case 456: bits = ppc_fp_bits(ceil(b)); break;
        case 488: bits = ppc_fp_bits(floor(b)); break;
        case 583: bits = 0; break; /* mffs: nothing is ever raised */
        case 38:
        case 70:
        case 134:
        case 711: return XXEMUL_STATUS_OK; /* mtfsb1, mtfsb0, mtfsfi, mtfsf: the mode stays */
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    e->ppc_vsr[frt][0] = bits;
    return XXEMUL_STATUS_OK;
}
#include "xxemul_ppc_vsx.h"
#endif
