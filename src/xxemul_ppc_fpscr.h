/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_PPC_FPSCR_H
#define XXEMUL_PPC_FPSCR_H

#include "xxemul_fp_env.h"

#define PPC_FX UINT32_C(0x80000000)
enum {
    PPC_FEX = 0x40000000, PPC_VX = 0x20000000, PPC_OX = 0x10000000,
    PPC_UX = 0x08000000, PPC_ZX = 0x04000000, PPC_XX = 0x02000000,
    PPC_VXSNAN = 0x01000000, PPC_VXISI = 0x00800000, PPC_VXIDI = 0x00400000,
    PPC_VXZDZ = 0x00200000, PPC_VXIMZ = 0x00100000, PPC_VXVC = 0x00080000,
    PPC_VXSOFT = 0x400, PPC_VXSQRT = 0x200, PPC_VXCVI = 0x100,
    PPC_INVALID_CAUSES = 0x01f80700
};

/* VX and FEX are derived even on a partial FPSCR write. FX is sticky and
 * set on a transition of any individual exception bit from zero to one. */
static inline void ppc_fpscr_write(xxemul *e, uint32_t mask, uint32_t bits)
{
    uint32_t value = ((e->ppc_fpscr & ~mask) | (bits & mask)) & ~(uint32_t)(PPC_VX | PPC_FEX);
    if (value & PPC_INVALID_CAUSES) value |= PPC_VX;
    if (value & (value << 22) & UINT32_C(0x3e000000)) value |= PPC_FEX;
    e->ppc_fpscr = value;
}

static inline void ppc_fp_raise(xxemul *e, uint32_t flags)
{
    if (flags & ~e->ppc_fpscr) ppc_fpscr_write(e, flags | PPC_FX, flags | PPC_FX);
}

static inline void ppc_fp_begin(const xxemul *e, fenv_t *saved)
{
    static const int modes[] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
    xxemul_fp_begin(saved, modes[e->ppc_fpscr & 3u]);
}

static inline void ppc_fp_end(xxemul *e, const fenv_t *saved)
{
    const int flags = xxemul_fp_end(saved);
    uint32_t raised = 0;
    if (flags & FE_INEXACT) raised |= PPC_XX;
    if (flags & FE_UNDERFLOW) raised |= PPC_UX;
    if (flags & FE_OVERFLOW) raised |= PPC_OX;
    if (flags & FE_DIVBYZERO) raised |= PPC_ZX;
    /* Scalar instructions supply the specific invalid-operation cause.
     * Preserve an invalid indication for other host arithmetic as well. */
    if ((flags & FE_INVALID) && !(e->ppc_fpscr & PPC_VX)) raised |= PPC_VXSOFT;
    ppc_fp_raise(e, raised);
}

static int ppc_fp_snan(uint64_t bits)
{
    return (bits & UINT64_C(0x7ff8000000000000)) == UINT64_C(0x7ff0000000000000) &&
           (bits & UINT64_C(0x0007ffffffffffff));
}

/* Called only for a NaN result. A quiet NaN argument propagates without
 * an invalid exception. For the other inputs the operation determines it. */
static void ppc_fp_nan(xxemul *e, double x, double y, unsigned cause)
{
    if (ppc_fp_snan(ppc_fp_bits(x)) || ppc_fp_snan(ppc_fp_bits(y))) ppc_fp_raise(e, PPC_VXSNAN);
    else if (!isnan(x) && !isnan(y)) ppc_fp_raise(e, cause);
}

static void ppc_fp_fma_nan(xxemul *e, double x, double y, double z)
{
    if (ppc_fp_snan(ppc_fp_bits(z))) ppc_fp_raise(e, PPC_VXSNAN);
    if ((x == 0 && isinf(y)) || (y == 0 && isinf(x))) ppc_fp_raise(e, PPC_VXIMZ);
    else if (!isnan(z)) ppc_fp_nan(e, x, y, PPC_VXISI);
}

#endif
