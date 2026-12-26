/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_DWORD_SET_NEON_H
#define XXEMUL_DWORD_SET_NEON_H

static inline int xxemul_dword_set_contains_neon(const uint32_t set[16], uint32_t value)
{
    const uint32x4_t needle = vdupq_n_u32(value);
    const uint32x4_t a = vorrq_u32(vceqq_u32(needle, vld1q_u32(set)), vceqq_u32(needle, vld1q_u32(set + 4)));
    const uint32x4_t b = vorrq_u32(vceqq_u32(needle, vld1q_u32(set + 8)), vceqq_u32(needle, vld1q_u32(set + 12)));
    return vmaxvq_u32(vorrq_u32(a, b)) != 0u;
}

#endif /* XXEMUL_DWORD_SET_NEON_H */
