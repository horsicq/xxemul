/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_MIPS_FCSR_BITS_H
#define XXEMUL_MIPS_FCSR_BITS_H

/* Branches and comparisons keep the eight condition codes packed together.
 * FCSR separates FCC0 from FCC1..7 with the flush-to-zero bit. */
static inline uint32_t mips_fcsr_read(const xxemul *e)
{
    return e->mips_fcsr | (uint32_t)(e->mips_fcc & 1u) << 23 | (uint32_t)(e->mips_fcc >> 1) << 25;
}

static inline void mips_fcsr_write(xxemul *e, uint32_t value)
{
    e->mips_fcc = (uint8_t)((value >> 23 & 1u) | (value >> 24 & 0xfeu));
    e->mips_fcsr = value & UINT32_C(0x017fffff);
}

#endif
