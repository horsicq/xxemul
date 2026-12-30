/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_FP_ENV_H
#define XXEMUL_FP_ENV_H

#include <fenv.h>
#include <stdint.h>
#include <string.h>

/* Execute guest arithmetic with exceptions masked and restore the caller's
 * environment, including any pending flags. The fast interpreters can share
 * one scope until the next instruction that observes or modifies FP state. */
#if defined(_MSC_VER) && !defined(__clang__)
#pragma float_control(precise, on)
#pragma fenv_access(on)
#elif defined(__clang__)
#pragma STDC FENV_ACCESS ON
#elif defined(__GNUC__)
#pragma GCC optimize ("rounding-math", "trapping-math", "fp-contract=off")
#endif

static inline void xxemul_fp_begin(fenv_t *saved, int mode)
{
    (void)feholdexcept(saved);
    (void)fesetround(mode);
}

static inline int xxemul_fp_end(const fenv_t *saved)
{
    const int flags = fetestexcept(FE_ALL_EXCEPT);
    (void)fesetenv(saved);
    return flags;
}

/* modf without exceptions: the one of MinGW raises invalid for a fraction.
 * A NaN is made quiet and gives a NaN for both parts. */
static inline double xxemul_fp_split(double value, double *integral)
{
    uint64_t bits;
    memcpy(&bits, &value, 8u);
    const unsigned exponent = (unsigned)(bits >> 52u) & 0x7ffu;
    if (exponent >= 1023u + 52u) {
        *integral = value == value ? value : value + value;
        return value == value ? 0.0 : *integral;
    }
    bits &= exponent < 1023u ? UINT64_C(1) << 63u : ~(UINT64_C(0x000fffffffffffff) >> (exponent - 1023u));
    memcpy(integral, &bits, 8u);
    return value - *integral;
}

#endif
