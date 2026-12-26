/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_DWORD_SET_SSE2_H
#define XXEMUL_DWORD_SET_SSE2_H

static inline int xxemul_dword_set_contains_sse2(const uint32_t set[16], uint32_t value)
{
    const __m128i needle = _mm_set1_epi32((int)value);
    const __m128i a = _mm_cmpeq_epi32(needle, _mm_loadu_si128((const __m128i *)(const void *)set));
    const __m128i b = _mm_cmpeq_epi32(needle, _mm_loadu_si128((const __m128i *)(const void *)(set + 4)));
    const __m128i c = _mm_cmpeq_epi32(needle, _mm_loadu_si128((const __m128i *)(const void *)(set + 8)));
    const __m128i d = _mm_cmpeq_epi32(needle, _mm_loadu_si128((const __m128i *)(const void *)(set + 12)));
    return _mm_movemask_epi8(_mm_or_si128(_mm_or_si128(a, b), _mm_or_si128(c, d))) != 0;
}

#endif /* XXEMUL_DWORD_SET_SSE2_H */
