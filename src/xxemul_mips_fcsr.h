/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_MIPS_FCSR_H
#define XXEMUL_MIPS_FCSR_H

#include "xxemul_fp_env.h"

enum {
    MIPS_FP_INEXACT = 4u, MIPS_FP_UNDERFLOW = 8u, MIPS_FP_OVERFLOW = 16u,
    MIPS_FP_DIVBYZERO = 32u, MIPS_FP_INVALID = 64u
};

#include "xxemul_mips_fcsr_bits.h"

static inline void mips_fp_begin(const xxemul *e, fenv_t *saved)
{
    static const int modes[] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
    xxemul_fp_begin(saved, modes[e->mips_fcsr & 3u]);
}

static inline void mips_fp_end(xxemul *e, const fenv_t *saved)
{
    const int flags = xxemul_fp_end(saved);
    if (flags & FE_INEXACT) e->mips_fcsr |= MIPS_FP_INEXACT;
    if (flags & FE_UNDERFLOW) e->mips_fcsr |= MIPS_FP_UNDERFLOW;
    if (flags & FE_OVERFLOW) e->mips_fcsr |= MIPS_FP_OVERFLOW;
    if (flags & FE_DIVBYZERO) e->mips_fcsr |= MIPS_FP_DIVBYZERO;
    if (flags & FE_INVALID) e->mips_fcsr |= MIPS_FP_INVALID;
}

/* CVT uses FCSR.RM. ROUND, TRUNC, CEIL and FLOOR encode their own mode in
 * the low two function bits, in the same order. Only valid conversions
 * signal inexact, even if the out-of-range input had a fractional part. */
static uint64_t mips_fp_integer(xxemul *e, double x, int wide, unsigned mode)
{
    const double limit = wide ? 9223372036854775808.0 : 2147483648.0;
    double rounded;
    const double fraction = xxemul_fp_split(x, &rounded);
    if (fraction != 0.0 && fraction == fraction) {
        const double magnitude = fabs(fraction);
        /* Values with a fractional part always fit in int64_t. */
        if ((mode == 0u && (magnitude > 0.5 || (magnitude == 0.5 && ((int64_t)rounded & 1)))) ||
            (mode == 2u && fraction > 0) || (mode == 3u && fraction < 0))
            rounded += copysign(1.0, fraction);
    }
    if (!(rounded >= -limit && rounded < limit)) {
        e->mips_fcsr |= MIPS_FP_INVALID;
        return wide ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX;
    }
    if (fraction != 0.0) e->mips_fcsr |= MIPS_FP_INEXACT;
    return wide ? (uint64_t)(int64_t)rounded : (uint32_t)(int32_t)rounded;
}

#endif
