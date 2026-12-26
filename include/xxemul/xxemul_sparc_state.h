/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_SPARC_STATE_H
#define XXEMUL_SPARC_STATE_H

#include <stdint.h>

/** The registers of the current window: r[0..7] global, r[8..15] out,
 * r[16..23] local, r[24..31] in. The windows below it are in the guest's
 * memory, each at its frame's stack pointer, as the convention keeps them
 * when the processor runs out of windows. A double is f[n] (upper word) and
 * f[n + 1]. */
typedef struct xxemul_sparc_state {
    uint64_t r[32];
    uint64_t pc;
    uint64_t npc;
    uint64_t y;
    uint64_t fsr;    /* fcc0 in bits 11:10, fcc1..3 from bit 32 */
    uint32_t f[64];
    uint32_t ccr;    /* xcc in bits 7:4, icc in bits 3:0: N Z V C */
} xxemul_sparc_state;

#endif
