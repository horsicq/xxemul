/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* The PowerPC floating unit and the scalar and vector instructions compilers
 * use (VSX, AltiVec). Each of the 64 registers is two doublewords,
 * [0] the first in the processor's own numbering; the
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
#include "xxemul_ppc_fpscr.h"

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
/* Classic fcti encodes the use of RN or truncation in its low opcode bit.
 * VSX truncates and VMX saturates without touching FPSCR. */
static uint64_t ppc_fp_to_int(xxemul *e, double x, int wide, int is_signed, int use_rn)
{
    const double limit = wide ? 9223372036854775808.0 : 2147483648.0;
    const double min = is_signed ? -limit : 0.0, max = is_signed ? limit : 2 * limit;
    double v;
    if (use_rn) v = nearbyint(x);
    else (void)xxemul_fp_split(x, &v);
    if (!(v >= min && v < max)) {
        if (e) ppc_fp_raise(e, PPC_VXCVI | (ppc_fp_snan(ppc_fp_bits(x)) ? PPC_VXSNAN : 0));
        if (!is_signed) return v >= max ? (wide ? UINT64_MAX : UINT32_MAX) : 0;
        if (v >= max) return wide ? INT64_MAX : INT32_MAX;
        return wide ? (uint64_t)INT64_MIN : (uint64_t)INT32_MIN;
    }
    if (e && x != v) ppc_fp_raise(e, PPC_XX);
    return is_signed ? (uint64_t)(int64_t)v : (uint64_t)v;
}

static unsigned ppc_fp_relation(xxemul *e, double a, double b, int ordered)
{
    if (isnan(a) || isnan(b)) {
        if (ppc_fp_snan(ppc_fp_bits(a)) || ppc_fp_snan(ppc_fp_bits(b))) ppc_fp_raise(e, PPC_VXSNAN);
        if (ordered) ppc_fp_raise(e, PPC_VXVC);
        return 1u;
    }
    return a < b ? 8u : a > b ? 4u : 2u;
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
        if (isnan(v)) {
            switch (xo & 31u) {
                case 18: ppc_fp_nan(e, a, b, a == 0 ? PPC_VXZDZ : PPC_VXIDI); break;
                case 20: case 21: ppc_fp_nan(e, a, b, PPC_VXISI); break;
                case 22: ppc_fp_nan(e, b, b, PPC_VXSQRT); break;
                case 25: ppc_fp_nan(e, a, c, PPC_VXIMZ); break;
                default: ppc_fp_fma_nan(e, a, c, b); break;
            }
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
            e->ppc.cr = (e->ppc.cr & ~(UINT32_C(15) << shift)) | (uint32_t)ppc_fp_relation(e, a, b, xo == 32) << shift;
            return XXEMUL_STATUS_OK;
        }
        case 8: bits = (bb & ~UINT64_C(0x8000000000000000)) | (ab & UINT64_C(0x8000000000000000)); break; /* fcpsgn */
        case 12: bits = ppc_fp_bits((double)(float)b); break;
        case 14: case 15: case 142: case 143:
        case 814: case 815: case 942: case 943:
            bits = ppc_fp_to_int(e, b, xo >= 814, !(xo & 128u), !(xo & 1u));
            break;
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
        case 583: bits = e->ppc_fpscr; break; /* mffs */
        case 38: case 70: { /* mtfsb1, mtfsb0 */
            const uint32_t mask = UINT32_C(1) << (31u - frt);
            ppc_fpscr_write(e, mask, xo == 38 ? mask : 0);
            return XXEMUL_STATUS_OK;
        }
        case 134: { /* mtfsfi */
            const unsigned shift = 28u - 4u * (word >> 23 & 7u);
            ppc_fpscr_write(e, UINT32_C(15) << shift, (word >> 12 & 15u) << shift);
            return XXEMUL_STATUS_OK;
        }
        case 711: { /* mtfsf: one mask bit per four-bit field */
            const unsigned fields = word & 0x02000000u ? 255u : (word >> 17 & 255u);
            uint32_t mask = 0;
            for (unsigned i = 0; i < 8; ++i)
                if (fields & (1u << i)) mask |= UINT32_C(15) << (4u * i);
            ppc_fpscr_write(e, mask, (uint32_t)bb);
            return XXEMUL_STATUS_OK;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    e->ppc_vsr[frt][0] = bits;
    return XXEMUL_STATUS_OK;
}
#include "xxemul_ppc_vsx.h"
#endif
