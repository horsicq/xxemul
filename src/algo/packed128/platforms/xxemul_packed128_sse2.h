/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_PACKED128_SSE2_H
#define XXEMUL_PACKED128_SSE2_H

/* Of two NaNs the processor returns the first, as a quiet one. Addition and
 * multiplication need this said: compilers swap their operands. */
static inline __m128i xxemul_packed128_first_nan_ps(__m128i first, __m128i result)
{
    const __m128i magnitude = _mm_and_si128(first, _mm_set1_epi32(0x7fffffff));
    const __m128i nan = _mm_cmpgt_epi32(magnitude, _mm_set1_epi32(0x7f800000));
    return _mm_or_si128(_mm_andnot_si128(nan, result), _mm_and_si128(nan, _mm_or_si128(first, _mm_set1_epi32(0x00400000))));
}

static inline __m128i xxemul_packed128_first_nan_pd(__m128i first, __m128i result)
{
    /* An FP classification here would add denormal flags of its own. */
    const __m128i high = _mm_and_si128(_mm_shuffle_epi32(first, _MM_SHUFFLE(3, 3, 1, 1)), _mm_set1_epi32(0x7fffffff));
    const __m128i low = _mm_shuffle_epi32(first, _MM_SHUFFLE(2, 2, 0, 0));
    const __m128i infinity = _mm_set1_epi32(0x7ff00000);
    const __m128i nan = _mm_or_si128(_mm_cmpgt_epi32(high, infinity),
                                    _mm_andnot_si128(_mm_cmpeq_epi32(low, _mm_setzero_si128()), _mm_cmpeq_epi32(high, infinity)));
    return _mm_or_si128(_mm_andnot_si128(nan, result), _mm_and_si128(nan, _mm_or_si128(first, _mm_set_epi32(0x00080000, 0, 0x00080000, 0))));
}

/* A packed shift takes its count from the low eight bytes of r. */
static inline __m128i xxemul_packed_binary_sse2(unsigned operation, __m128i l, __m128i r)
{
    __m128i result;

    switch (operation) {
        case XXEMUL_PACKED128_XOR: result = _mm_xor_si128(l, r); break;
        case XXEMUL_PACKED128_OR: result = _mm_or_si128(l, r); break;
        case XXEMUL_PACKED128_AND: result = _mm_and_si128(l, r); break;
        case XXEMUL_PACKED128_ANDN: result = _mm_andnot_si128(l, r); break;
        case XXEMUL_PACKED128_PADDB: result = _mm_add_epi8(l, r); break;
        case XXEMUL_PACKED128_PADDW: result = _mm_add_epi16(l, r); break;
        case XXEMUL_PACKED128_PADDD: result = _mm_add_epi32(l, r); break;
        case XXEMUL_PACKED128_PADDQ: result = _mm_add_epi64(l, r); break;
        case XXEMUL_PACKED128_PSUBB: result = _mm_sub_epi8(l, r); break;
        case XXEMUL_PACKED128_PSUBW: result = _mm_sub_epi16(l, r); break;
        case XXEMUL_PACKED128_PSUBD: result = _mm_sub_epi32(l, r); break;
        case XXEMUL_PACKED128_PSUBQ: result = _mm_sub_epi64(l, r); break;
        case XXEMUL_PACKED128_PCMPEQB: result = _mm_cmpeq_epi8(l, r); break;
        case XXEMUL_PACKED128_PCMPEQW: result = _mm_cmpeq_epi16(l, r); break;
        case XXEMUL_PACKED128_PCMPEQD: result = _mm_cmpeq_epi32(l, r); break;
        case XXEMUL_PACKED128_PCMPGTB: result = _mm_cmpgt_epi8(l, r); break;
        case XXEMUL_PACKED128_PCMPGTW: result = _mm_cmpgt_epi16(l, r); break;
        case XXEMUL_PACKED128_PCMPGTD: result = _mm_cmpgt_epi32(l, r); break;
        case XXEMUL_PACKED128_PUNPCKLBW: result = _mm_unpacklo_epi8(l, r); break;
        case XXEMUL_PACKED128_PUNPCKLWD: result = _mm_unpacklo_epi16(l, r); break;
        case XXEMUL_PACKED128_PUNPCKLDQ: result = _mm_unpacklo_epi32(l, r); break;
        case XXEMUL_PACKED128_PUNPCKLQDQ: result = _mm_unpacklo_epi64(l, r); break;
        case XXEMUL_PACKED128_PUNPCKHBW: result = _mm_unpackhi_epi8(l, r); break;
        case XXEMUL_PACKED128_PUNPCKHWD: result = _mm_unpackhi_epi16(l, r); break;
        case XXEMUL_PACKED128_PUNPCKHDQ: result = _mm_unpackhi_epi32(l, r); break;
        case XXEMUL_PACKED128_PUNPCKHQDQ: result = _mm_unpackhi_epi64(l, r); break;
        case XXEMUL_PACKED128_PMINUB: result = _mm_min_epu8(l, r); break;
        case XXEMUL_PACKED128_PMAXUB: result = _mm_max_epu8(l, r); break;
        case XXEMUL_PACKED128_PMINSW: result = _mm_min_epi16(l, r); break;
        case XXEMUL_PACKED128_PMAXSW: result = _mm_max_epi16(l, r); break;
        case XXEMUL_PACKED128_PADDUSB: result = _mm_adds_epu8(l, r); break;
        case XXEMUL_PACKED128_PADDUSW: result = _mm_adds_epu16(l, r); break;
        case XXEMUL_PACKED128_PADDSB: result = _mm_adds_epi8(l, r); break;
        case XXEMUL_PACKED128_PADDSW: result = _mm_adds_epi16(l, r); break;
        case XXEMUL_PACKED128_PSUBUSB: result = _mm_subs_epu8(l, r); break;
        case XXEMUL_PACKED128_PSUBUSW: result = _mm_subs_epu16(l, r); break;
        case XXEMUL_PACKED128_PSUBSB: result = _mm_subs_epi8(l, r); break;
        case XXEMUL_PACKED128_PSUBSW: result = _mm_subs_epi16(l, r); break;
        case XXEMUL_PACKED128_PACKUSWB: result = _mm_packus_epi16(l, r); break;
        case XXEMUL_PACKED128_PACKSSWB: result = _mm_packs_epi16(l, r); break;
        case XXEMUL_PACKED128_PACKSSDW: result = _mm_packs_epi32(l, r); break;
        case XXEMUL_PACKED128_PMULLW: result = _mm_mullo_epi16(l, r); break;
        case XXEMUL_PACKED128_PMULHW: result = _mm_mulhi_epi16(l, r); break;
        case XXEMUL_PACKED128_PMULHUW: result = _mm_mulhi_epu16(l, r); break;
        case XXEMUL_PACKED128_PMULUDQ: result = _mm_mul_epu32(l, r); break;
        case XXEMUL_PACKED128_PMADDWD: result = _mm_madd_epi16(l, r); break;
        case XXEMUL_PACKED128_PAVGB: result = _mm_avg_epu8(l, r); break;
        case XXEMUL_PACKED128_PAVGW: result = _mm_avg_epu16(l, r); break;
        case XXEMUL_PACKED128_PSADBW: result = _mm_sad_epu8(l, r); break;
        case XXEMUL_PACKED128_PSLLW: result = _mm_sll_epi16(l, r); break;
        case XXEMUL_PACKED128_PSLLD: result = _mm_sll_epi32(l, r); break;
        case XXEMUL_PACKED128_PSLLQ: result = _mm_sll_epi64(l, r); break;
        case XXEMUL_PACKED128_PSRLW: result = _mm_srl_epi16(l, r); break;
        case XXEMUL_PACKED128_PSRLD: result = _mm_srl_epi32(l, r); break;
        case XXEMUL_PACKED128_PSRLQ: result = _mm_srl_epi64(l, r); break;
        case XXEMUL_PACKED128_PSRAW: result = _mm_sra_epi16(l, r); break;
        case XXEMUL_PACKED128_PSRAD: result = _mm_sra_epi32(l, r); break;
        case XXEMUL_PACKED128_ADDPS: result = xxemul_packed128_first_nan_ps(l, _mm_castps_si128(_mm_add_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r)))); break;
        case XXEMUL_PACKED128_ADDPD: result = xxemul_packed128_first_nan_pd(l, _mm_castpd_si128(_mm_add_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r)))); break;
        case XXEMUL_PACKED128_SUBPS: result = _mm_castps_si128(_mm_sub_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r))); break;
        case XXEMUL_PACKED128_SUBPD: result = _mm_castpd_si128(_mm_sub_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r))); break;
        case XXEMUL_PACKED128_MULPS: result = xxemul_packed128_first_nan_ps(l, _mm_castps_si128(_mm_mul_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r)))); break;
        case XXEMUL_PACKED128_MULPD: result = xxemul_packed128_first_nan_pd(l, _mm_castpd_si128(_mm_mul_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r)))); break;
        case XXEMUL_PACKED128_DIVPS: result = _mm_castps_si128(_mm_div_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r))); break;
        case XXEMUL_PACKED128_DIVPD: result = _mm_castpd_si128(_mm_div_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r))); break;
        case XXEMUL_PACKED128_MAXPS: result = _mm_castps_si128(_mm_max_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r))); break;
        case XXEMUL_PACKED128_MAXPD: result = _mm_castpd_si128(_mm_max_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r))); break;
        case XXEMUL_PACKED128_MINPS: result = _mm_castps_si128(_mm_min_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r))); break;
        case XXEMUL_PACKED128_MINPD: result = _mm_castpd_si128(_mm_min_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r))); break;
        case XXEMUL_PACKED128_UNPCKLPS: result = _mm_castps_si128(_mm_unpacklo_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r))); break;
        case XXEMUL_PACKED128_UNPCKHPS: result = _mm_castps_si128(_mm_unpackhi_ps(_mm_castsi128_ps(l), _mm_castsi128_ps(r))); break;
        case XXEMUL_PACKED128_UNPCKLPD: result = _mm_castpd_si128(_mm_unpacklo_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r))); break;
        case XXEMUL_PACKED128_UNPCKHPD: result = _mm_castpd_si128(_mm_unpackhi_pd(_mm_castsi128_pd(l), _mm_castsi128_pd(r))); break;
        default: return l;
    }
    return result;
}

static inline void xxemul_packed128_binary_sse2(unsigned operation, uint8_t destination[16], const uint8_t source[16])
{
    const __m128i l = _mm_loadu_si128((const __m128i *)(const void *)destination);
    const __m128i r = _mm_loadu_si128((const __m128i *)(const void *)source);
    _mm_storeu_si128((__m128i *)(void *)destination, xxemul_packed_binary_sse2(operation, l, r));
}

/* MMX packs both input registers into eight bytes. The high unpack forms
 * start four bytes into each operand, even though the host has wider lanes. */
static inline void xxemul_packed64_binary_sse2(unsigned operation, uint8_t *destination, const uint8_t *source, unsigned source_size)
{
    __m128i l = _mm_loadl_epi64((const __m128i *)(const void *)destination);
    __m128i r;
    if (source_size == 4u) {
        int32_t low;
        memcpy(&low, source, sizeof(low));
        r = _mm_cvtsi32_si128(low);
    } else {
        r = _mm_loadl_epi64((const __m128i *)(const void *)source);
    }
    switch (operation) {
        case XXEMUL_PACKED128_PACKUSWB: case XXEMUL_PACKED128_PACKSSWB: case XXEMUL_PACKED128_PACKSSDW:
            r = l = _mm_unpacklo_epi64(l, r);
            break;
        case XXEMUL_PACKED128_PUNPCKHBW: case XXEMUL_PACKED128_PUNPCKHWD: case XXEMUL_PACKED128_PUNPCKHDQ:
            l = _mm_srli_si128(l, 4);
            r = _mm_srli_si128(r, 4);
            operation -= XXEMUL_PACKED128_PUNPCKHBW - XXEMUL_PACKED128_PUNPCKLBW;
            break;
        default: break;
    }
    _mm_storel_epi64((__m128i *)(void *)destination, xxemul_packed_binary_sse2(operation, l, r));
}

static inline unsigned xxemul_packed64_byte_signs_sse2(const uint8_t *source)
{
    return (unsigned)_mm_movemask_epi8(_mm_loadl_epi64((const __m128i *)(const void *)source));
}

/* destination = destination op value in the low 4 or 8 bytes only. */
static inline void xxemul_packed128_scalar_sse2(unsigned operation, int single, uint8_t destination[16], uint64_t value)
{
    const __m128i l = _mm_loadu_si128((const __m128i *)(const void *)destination);
    const __m128i r = _mm_loadl_epi64((const __m128i *)(const void *)&value);
    __m128i result;

    if (single) {
        const __m128 a = _mm_castsi128_ps(l), b = _mm_castsi128_ps(r);
        switch (operation) {
            case XXEMUL_PACKED128_SCALAR_ADD: result = _mm_castps_si128(_mm_add_ss(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_SUB: result = _mm_castps_si128(_mm_sub_ss(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_MUL: result = _mm_castps_si128(_mm_mul_ss(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_DIV: result = _mm_castps_si128(_mm_div_ss(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_MAX: result = _mm_castps_si128(_mm_max_ss(a, b)); break;
            default: result = _mm_castps_si128(_mm_min_ss(a, b)); break;
        }
    } else {
        const __m128d a = _mm_castsi128_pd(l), b = _mm_castsi128_pd(r);
        switch (operation) {
            case XXEMUL_PACKED128_SCALAR_ADD: result = _mm_castpd_si128(_mm_add_sd(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_SUB: result = _mm_castpd_si128(_mm_sub_sd(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_MUL: result = _mm_castpd_si128(_mm_mul_sd(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_DIV: result = _mm_castpd_si128(_mm_div_sd(a, b)); break;
            case XXEMUL_PACKED128_SCALAR_MAX: result = _mm_castpd_si128(_mm_max_sd(a, b)); break;
            default: result = _mm_castpd_si128(_mm_min_sd(a, b)); break;
        }
    }
    _mm_storeu_si128((__m128i *)(void *)destination, result);
}

static inline unsigned xxemul_packed128_byte_signs_sse2(const uint8_t source[16])
{
    return (unsigned)_mm_movemask_epi8(_mm_loadu_si128((const __m128i *)(const void *)source));
}

#endif /* XXEMUL_PACKED128_SSE2_H */
