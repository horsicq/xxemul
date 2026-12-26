/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_DWORD_SET_H
#define XXEMUL_DWORD_SET_H

/* Is a 32-bit value one of 16 fixed values? Asked before every guest
 * instruction, so the variants are inline and chosen at compile time:
 * a run-time dispatch call would cost more than the comparison itself. */

#include "platforms/xxemul_dword_set_platform.h"

#define XXEMUL_DWORD_SET_SIZE 16u

static inline int xxemul_dword_set_contains_scalar(const uint32_t set[XXEMUL_DWORD_SET_SIZE], uint32_t value)
{
    uint32_t found = 0u;
    for (unsigned i = 0u; i < XXEMUL_DWORD_SET_SIZE; ++i) found |= (uint32_t)(set[i] == value);
    return found != 0u;
}

#if defined(XXEMUL_DWORD_SET_SSE2)
#include "platforms/xxemul_dword_set_sse2.h"
#define xxemul_dword_set_contains xxemul_dword_set_contains_sse2
#elif defined(XXEMUL_DWORD_SET_NEON)
#include "platforms/xxemul_dword_set_neon.h"
#define xxemul_dword_set_contains xxemul_dword_set_contains_neon
#else
#define xxemul_dword_set_contains xxemul_dword_set_contains_scalar
#endif

#endif /* XXEMUL_DWORD_SET_H */
