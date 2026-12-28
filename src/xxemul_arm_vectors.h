/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_ARM_VECTORS_H
#define XXEMUL_ARM_VECTORS_H

#if !defined(XXEMUL_ARM_PLAIN_VECTOR) && (defined(_M_X64) || defined(__x86_64__))
#include <emmintrin.h>
#define XXEMUL_ARM_VECTOR_SSE2 1
#else
#define XXEMUL_ARM_VECTOR_SSE2 0
#endif

enum {
    ARM_VEC_LOGIC = 1, ARM_VEC_IMMEDIATE, ARM_VEC_INTEGER, ARM_VEC_SHIFT, ARM_VEC_WIDEN,
    ARM_VEC_NEGATE, ARM_VEC_FLOAT, ARM_VEC_COPY, ARM_VEC_LONG, ARM_VEC_SHUFFLE,
    ARM_VEC_REDUCE, ARM_VEC_PAIR, ARM_VEC_EXT, ARM_VEC_REVERSE, ARM_VEC_NARROW, ARM_VEC_CONVERT
};
enum { ARM_VEC_SIGNED = 1, ARM_VEC_QUAD = 2 };
enum { ARM_VEC_ASSIGN, ARM_VEC_OR, ARM_VEC_BIC };
enum { ARM_VEC_DUP_LANE, ARM_VEC_DUP_CORE, ARM_VEC_INS_LANE, ARM_VEC_INS_CORE,
       ARM_VEC_UMOV, ARM_VEC_SMOV };

typedef struct arm_vec_op {
    uint64_t immediate;
    uint8_t kind, d, n, m, aux, size, flags;
} arm_vec_op;

/* The immediate is a repeated 64-bit bit pattern. o2 selects the half
 * precision FMOV encoding and is reserved for the other arrangements. */
static arm_vec_op arm_vec_a64_immediate(uint32_t word)
{
    arm_vec_op op = {0};
    const unsigned mode = word >> 12u & 15u, invert = word >> 29u & 1u;
    const unsigned quad = word >> 30u & 1u, half = word >> 11u & 1u;
    const unsigned imm = (word >> 5u & 31u) | (word >> 11u & 224u);
    uint64_t pattern;

    if ((word & 0x9ff80400u) != 0x0f000400u) return op;
    if (half && (mode != 15u || invert)) return op;
    if (mode == 15u && invert && !quad) return op;
    op.kind = ARM_VEC_IMMEDIATE;
    op.d = (uint8_t)(word & 31u);
    op.flags = quad ? ARM_VEC_QUAD : 0u;
    if (mode < 8u) {
        pattern = (uint64_t)imm << ((mode >> 1u) * 8u);
        pattern |= pattern << 32u;
    } else if (mode < 12u) {
        pattern = (uint64_t)imm << ((mode >> 1u & 1u) * 8u);
        pattern *= UINT64_C(0x0001000100010001);
    } else if (mode < 14u) {
        pattern = mode == 12u ? ((uint64_t)imm << 8u | 0xffu) : ((uint64_t)imm << 16u | 0xffffu);
        pattern |= pattern << 32u;
    } else if (mode == 14u) {
        pattern = 0u;
        if (!invert) pattern = (uint64_t)imm * UINT64_C(0x0101010101010101);
        else for (unsigned i = 0; i < 8u; ++i)
            if (imm >> i & 1u) pattern |= UINT64_C(0xff) << (i * 8u);
    } else if (half) {
        pattern = (imm >> 7u) << 15u | ((imm & 64u) ? 0x3000u : 0x4000u) | (imm & 63u) << 6u;
        pattern *= UINT64_C(0x0001000100010001);
    } else {
        pattern = fp_constant(imm, invert ? 8u : 4u);
        if (!invert) pattern |= pattern << 32u;
    }
    if (mode < 12u && (mode & 1u)) op.aux = invert ? ARM_VEC_BIC : ARM_VEC_OR;
    else if (mode < 14u && invert) pattern = ~pattern;
    op.immediate = pattern;
    return op;
}

static inline void arm_vec_immediate(uint8_t *d, uint64_t pattern, unsigned operation, unsigned total)
{
    for (unsigned i = 0; i < total; i += 8u) {
        uint64_t value = pattern;
        if (operation == ARM_VEC_OR) value = arm_vector_lane(d, i, 8u) | pattern;
        else if (operation == ARM_VEC_BIC) value = arm_vector_lane(d, i, 8u) & ~pattern;
        arm_vector_put(d, i, 8u, value);
    }
}

static XXEMUL_ARM_NOINLINE void arm_vec_logic(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                             unsigned operation, unsigned total)
{
    /* Operate on halves in host byte order. No lane changes position. */
    for (unsigned i = 0; i < total; i += 8u) {
        uint64_t a, b, old, r;
        memcpy(&a, n + i, 8u);
        memcpy(&b, m + i, 8u);
        switch (operation) {
            case 0: r = a & b; break;
            case 1: r = a & ~b; break;
            case 2: r = a | b; break;
            case 3: r = a | ~b; break;
            case 4: r = a ^ b; break;
            default:
                memcpy(&old, d + i, 8u);
                if (operation == 5u) r = b ^ ((a ^ b) & old);
                else if (operation == 6u) r = old ^ ((a ^ old) & b);
                else r = a ^ ((a ^ old) & b);
                break;
        }
        memcpy(d + i, &r, 8u);
    }
}

#if XXEMUL_ARM_VECTOR_SSE2
static inline __m128i arm_vec_get128(const uint8_t *v, unsigned total)
{
    __m128i x = _mm_setzero_si128();
    if (total == 16u) memcpy(&x, v, 16u);
    else memcpy(&x, v, 8u);
    return x;
}

static inline __m128i arm_vec_mul32(__m128i a, __m128i b)
{
    const __m128i even = _mm_mul_epu32(a, b);
    const __m128i odd = _mm_mul_epu32(_mm_srli_si128(a, 4), _mm_srli_si128(b, 4));
    const __m128i first = _mm_unpacklo_epi32(even, odd);
    const __m128i last = _mm_unpackhi_epi32(even, odd);
    return _mm_unpacklo_epi64(first, last);
}

static inline __m128i arm_vec_add128(__m128i a, __m128i b, unsigned size)
{
    switch (size) {
        case 1: return _mm_add_epi8(a, b);
        case 2: return _mm_add_epi16(a, b);
        case 4: return _mm_add_epi32(a, b);
        default: return _mm_add_epi64(a, b);
    }
}

static inline __m128i arm_vec_sub128(__m128i a, __m128i b, unsigned size)
{
    switch (size) {
        case 1: return _mm_sub_epi8(a, b);
        case 2: return _mm_sub_epi16(a, b);
        case 4: return _mm_sub_epi32(a, b);
        default: return _mm_sub_epi64(a, b);
    }
}

static inline __m128i arm_vec_mul128(__m128i a, __m128i b, unsigned size)
{
    if (size == 4u) return arm_vec_mul32(a, b);
    if (size == 2u) return _mm_mullo_epi16(a, b);
    /* Products of even bytes already have the desired low byte. */
    const __m128i low = _mm_set1_epi16(255);
    const __m128i even = _mm_and_si128(_mm_mullo_epi16(a, b), low);
    const __m128i odd = _mm_mullo_epi16(_mm_srli_epi16(a, 8), _mm_srli_epi16(b, 8));
    return _mm_or_si128(even, _mm_slli_epi16(odd, 8));
}

static inline __m128i arm_vec_equal128(__m128i a, __m128i b, unsigned size)
{
    if (size == 1u) return _mm_cmpeq_epi8(a, b);
    if (size == 2u) return _mm_cmpeq_epi16(a, b);
    const __m128i words = _mm_cmpeq_epi32(a, b);
    if (size == 4u) return words;
    return _mm_and_si128(words, _mm_shuffle_epi32(words, _MM_SHUFFLE(2, 3, 0, 1)));
}

static inline __m128i arm_vec_greater128(__m128i a, __m128i b, unsigned size, int u)
{
    if (u) {
        const __m128i sign = size == 1u ? _mm_set1_epi8(-128) :
                             size == 2u ? _mm_set1_epi16(-32767 - 1) : _mm_set1_epi32(INT32_MIN);
        a = _mm_xor_si128(a, sign);
        b = _mm_xor_si128(b, sign);
    }
    if (size == 1u) return _mm_cmpgt_epi8(a, b);
    if (size == 2u) return _mm_cmpgt_epi16(a, b);
    return _mm_cmpgt_epi32(a, b);
}
#endif

static XXEMUL_ARM_NOINLINE void arm_vec_integer(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                               unsigned op, unsigned size, unsigned total, int u)
{
#if XXEMUL_ARM_VECTOR_SSE2
    const __m128i a = arm_vec_get128(n, total), b = arm_vec_get128(m, total);
    __m128i r;
    const __m128i ones = _mm_set1_epi32(-1);
    switch (op) {
        case 6: case 7: case 12: case 13: case 14: case 15: {
            if (size == 8u) goto plain;
            const __m128i greater = arm_vec_greater128(a, b, size, u);
            if (op == 6u) r = greater;
            else if (op == 7u) r = _mm_xor_si128(arm_vec_greater128(b, a, size, u), ones);
            else if (op == 12u) r = _mm_or_si128(_mm_and_si128(a, greater), _mm_andnot_si128(greater, b));
            else if (op == 13u) r = _mm_or_si128(_mm_and_si128(b, greater), _mm_andnot_si128(greater, a));
            else {
                r = _mm_or_si128(_mm_and_si128(arm_vec_sub128(a, b, size), greater),
                                 _mm_andnot_si128(greater, arm_vec_sub128(b, a, size)));
                if (op == 15u) r = arm_vec_add128(arm_vec_get128(d, total), r, size);
            }
            break;
        }
        case 2:
            if (u && size == 1u) r = _mm_avg_epu8(a, b);
            else if (u && size == 2u) r = _mm_avg_epu16(a, b);
            else goto plain;
            break;
        case 16: r = u ? arm_vec_sub128(a, b, size) : arm_vec_add128(a, b, size); break;
        case 17:
            r = u ? arm_vec_equal128(a, b, size) : _mm_xor_si128(arm_vec_equal128(_mm_and_si128(a, b), _mm_setzero_si128(), size), ones);
            break;
        case 18: case 19:
            r = arm_vec_mul128(a, b, size);
            if (op == 18u) {
                const __m128i old = arm_vec_get128(d, total);
                r = u ? arm_vec_sub128(old, r, size) : arm_vec_add128(old, r, size);
            }
            break;
        default: goto plain;
    }
    memcpy(d, &r, total);
    return;
plain:
#endif
    /* The register arrays hold little-endian lanes even on big-endian hosts. */
    for (unsigned i = 0; i < total; i += size) {
        const uint64_t a_lane = arm_vector_lane(n, i, size), b_lane = arm_vector_lane(m, i, size);
        const uint64_t old_lane = op == 15u || op == 18u ? arm_vector_lane(d, i, size) : 0u;
        int ok = 1;
        arm_vector_put(d, i, size, fp_lanes(op, u, a_lane, b_lane, old_lane, size, &ok));
    }
}

static XXEMUL_ARM_NOINLINE void arm_vec_shift(uint8_t *d, const uint8_t *n, unsigned op,
                                             unsigned size, unsigned total, unsigned amount, int sign)
{
#if XXEMUL_ARM_VECTOR_SSE2
    const __m128i a = arm_vec_get128(n, total), count = _mm_cvtsi32_si128((int)amount);
    __m128i r;
    if (op == 0u) {
        if (size == 2u) r = sign ? _mm_sra_epi16(a, count) : _mm_srl_epi16(a, count);
        else if (size == 4u) r = sign ? _mm_sra_epi32(a, count) : _mm_srl_epi32(a, count);
        else if (size == 8u && !sign) r = _mm_srl_epi64(a, count);
        else if (size == 1u && !sign)
            r = _mm_and_si128(_mm_srl_epi16(a, count), _mm_set1_epi8((char)(255u >> amount)));
        else goto plain;
    } else if (size == 2u) r = _mm_sll_epi16(a, count);
    else if (size == 4u) r = _mm_sll_epi32(a, count);
    else if (size == 8u) r = _mm_sll_epi64(a, count);
    else r = _mm_and_si128(_mm_sll_epi16(a, count), _mm_set1_epi8((char)(255u << amount)));
    memcpy(d, &r, total);
    return;
plain:
#endif
    for (unsigned i = 0; i < total; i += size) {
        const uint64_t a_lane = arm_vector_lane(n, i, size);
        uint64_t result;
        if (op) result = a_lane << amount;
        else if (sign) result = (uint64_t)((int64_t)xxemul_sign_extend(a_lane, (uint8_t)size) >> (amount >= 64u ? 63u : amount));
        else result = amount >= 64u ? 0u : a_lane >> amount;
        arm_vector_put(d, i, size, result);
    }
}

#if XXEMUL_ARM_VECTOR_SSE2
static inline __m128i arm_vec_extend128(const uint8_t *n, unsigned size, int sign)
{
    const __m128i a = arm_vec_get128(n, 8u), zero = _mm_setzero_si128();
    if (size == 1u) return _mm_unpacklo_epi8(a, sign ? _mm_cmpgt_epi8(zero, a) : zero);
    if (size == 2u) return _mm_unpacklo_epi16(a, sign ? _mm_srai_epi16(a, 15) : zero);
    return _mm_unpacklo_epi32(a, sign ? _mm_srai_epi32(a, 31) : zero);
}
#endif

static XXEMUL_ARM_NOINLINE void arm_vec_widen(uint8_t *d, const uint8_t *n, unsigned size, unsigned amount, int sign)
{
#if XXEMUL_ARM_VECTOR_SSE2
    const __m128i a = arm_vec_extend128(n, size, sign);
    const __m128i count = _mm_cvtsi32_si128((int)amount);
    __m128i r;
    if (!amount) r = a;
    else if (size == 1u) r = _mm_sll_epi16(a, count);
    else if (size == 2u) r = _mm_sll_epi32(a, count);
    else r = _mm_sll_epi64(a, count);
    memcpy(d, &r, 16u);
#else
    uint8_t out[16];
    for (unsigned i = 0; i < 8u; i += size) {
        const uint64_t a = arm_vector_lane(n, i, size);
        const uint64_t wide = sign ? xxemul_sign_extend(a, (uint8_t)size) : a;
        arm_vector_put(out, i * 2u, size * 2u, wide << amount);
    }
    memcpy(d, out, 16u);
#endif
}

static XXEMUL_ARM_NOINLINE void arm_vec_long(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                            unsigned op, unsigned size, unsigned offset, int sign)
{
    const unsigned wide = size * 2u;
    const int first_wide = op == 1u || op == 3u;
#if XXEMUL_ARM_VECTOR_SSE2
    if (op <= 3u) {
        const __m128i a = first_wide ? arm_vec_get128(n, 16u) : arm_vec_extend128(n + offset, size, sign);
        const __m128i b = arm_vec_extend128(m + offset, size, sign);
        const __m128i r = op < 2u ? arm_vec_add128(a, b, wide) : arm_vec_sub128(a, b, wide);
        memcpy(d, &r, 16u);
        return;
    }
#endif
    uint8_t out[16];
    for (unsigned i = 0; i < 8u; i += size) {
        const uint64_t a = fp_lane(n + (first_wide ? 0u : offset), i / size, first_wide ? wide : size, sign);
        const uint64_t b = fp_lane(m + offset, i / size, size, sign);
        const uint64_t old = arm_vector_lane(d, i * 2u, wide);
        uint64_t result;
        if (op < 2u) result = a + b;
        else if (op < 4u) result = a - b;
        else if (op == 5u || op == 7u) {
            const uint64_t apart = (sign ? (int64_t)a > (int64_t)b : a > b) ? a - b : b - a;
            result = op == 5u ? old + apart : apart;
        } else if (op == 8u) result = old + a * b;
        else if (op == 10u) result = old - a * b;
        else result = a * b;
        arm_vector_put(out, i * 2u, wide, result);
    }
    memcpy(d, out, 16u);
}

static XXEMUL_ARM_NOINLINE void arm_vec_shuffle(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                               unsigned op, unsigned size, unsigned total)
{
    uint8_t out[16];
    const unsigned half = total / 2u, second = op >= 4u ? size : 0u;
    if ((op & 3u) == 1u) {
        for (unsigned i = 0; i < half; i += size) {
            memcpy(out + i, n + i * 2u + second, size);
            memcpy(out + half + i, m + i * 2u + second, size);
        }
    } else if ((op & 3u) == 2u) {
        for (unsigned i = 0; i < total; i += size * 2u) {
            memcpy(out + i, n + i + second, size);
            memcpy(out + i + size, m + i + second, size);
        }
    } else {
        const unsigned offset = second ? half : 0u;
        for (unsigned i = 0; i < half; i += size) {
            memcpy(out + i * 2u, n + i + offset, size);
            memcpy(out + i * 2u + size, m + i + offset, size);
        }
    }
    memcpy(d, out, total);
}

static XXEMUL_ARM_NOINLINE void arm_vec_reverse(uint8_t *d, const uint8_t *n, unsigned group,
                                               unsigned size, unsigned total)
{
    uint8_t out[16];
    for (unsigned i = 0; i < total; i += size)
        memcpy(out + (i & ~(group - 1u)) + group - size - (i & (group - 1u)), n + i, size);
    memcpy(d, out, total);
}

static XXEMUL_ARM_NOINLINE void arm_vec_table(uint8_t *d, const uint8_t *regs, const uint8_t *m,
                                             unsigned first, unsigned registers, unsigned total,
                                             unsigned reg_size, int extend)
{
    uint8_t out[16];
    for (unsigned i = 0; i < total; ++i) {
        const unsigned k = m[i];
        out[i] = k < registers * reg_size ?
                 regs[((first + k / reg_size) & 31u) * reg_size + k % reg_size] : extend ? d[i] : 0u;
    }
    memcpy(d, out, total);
    if (total < reg_size) memset(d + total, 0, reg_size - total);
}

static XXEMUL_ARM_NOINLINE void arm_vec_convert(uint8_t *d, const uint8_t *n, unsigned size,
                                               unsigned total, int sign, int to_integer)
{
    for (unsigned i = 0; i < total / size; ++i) {
        if (to_integer) arm_vector_put(d, i * size, size, fp_to_integer(fp_get(n, i, size), size * 8u, sign, 3u));
        else fp_from_integer(d, i, size, fp_lane(n, i, size, sign), sign, 0u);
    }
}

static XXEMUL_ARM_NOINLINE void arm_vec_pair(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                            unsigned op, unsigned size, unsigned total, int sign)
{
    uint8_t out[16];
    for (unsigned i = 0; i < total; i += size) {
        const uint8_t *src = i < total / 2u ? n : m;
        const unsigned index = (i % (total / 2u)) * 2u;
        const uint64_t a = arm_vector_lane(src, index, size), b = arm_vector_lane(src, index + size, size);
        int ok = 1;
        arm_vector_put(out, i, size, op == 23u ? a + b : fp_lanes(op == 20u ? 12u : 13u, !sign, a, b, 0u, size, &ok));
    }
    memcpy(d, out, total);
}

static XXEMUL_ARM_NOINLINE void arm_vec_reduce(uint8_t *d, const uint8_t *n, unsigned op,
                                              unsigned size, unsigned total, int sign)
{
    uint64_t result = fp_lane(n, 0u, size, sign);
    for (unsigned i = 1u; i < total / size; ++i) {
        const uint64_t lane = fp_lane(n, i, size, sign);
        if (op == 27u || op == 3u) result += lane;
        else {
            const int greater = sign ? (int64_t)lane > (int64_t)result : lane > result;
            if (greater == (op == 10u)) result = lane;
        }
    }
    memset(d, 0, 16u);
    arm_vector_put(d, 0u, op == 3u ? size * 2u : size, result);
}

static XXEMUL_ARM_NOINLINE void arm_vec_narrow(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                              unsigned op, unsigned size, unsigned offset, unsigned shift)
{
    uint8_t out[8];
    for (unsigned i = 0; i < 8u; i += size) {
        uint64_t value = arm_vector_lane(n, i * 2u, size * 2u);
        if (op == 4u) value += arm_vector_lane(m, i * 2u, size * 2u);
        else if (op == 6u) value -= arm_vector_lane(m, i * 2u, size * 2u);
        else if (op == 17u) value += UINT64_C(1) << (shift - 1u);
        arm_vector_put(out, i, size, value >> shift);
    }
    memcpy(d + offset, out, 8u);
}

static XXEMUL_ARM_NOINLINE void arm_vec_negate(uint8_t *d, const uint8_t *n, unsigned size, unsigned total)
{
#if XXEMUL_ARM_VECTOR_SSE2
    const __m128i r = arm_vec_sub128(_mm_setzero_si128(), arm_vec_get128(n, total), size);
    memcpy(d, &r, total);
#else
    for (unsigned i = 0; i < total; i += size) arm_vector_put(d, i, size, 0u - arm_vector_lane(n, i, size));
#endif
}

/* Use the scalar helpers for every lane. In particular, keep their NaN
 * selection and their single rounding for fused operations. */
static XXEMUL_ARM_NOINLINE void arm_vec_float(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                             unsigned op, unsigned size, unsigned total)
{
    for (unsigned i = 0; i < total / size; ++i) {
        const double a = fp_get(n, i, size), b = fp_get(m, i, size);
        if (op <= 8u) fp_put(d, i, size, fp_binary(op, a, b, size));
        else if (op <= 10u) fp_put(d, i, size, fp_fused(op == 9u ? a : -a, b, fp_get(d, i, size), size));
        else if (op == 11u) fp_put(d, i, size, fabs(fp_binary(3, a, b, size)));
        else memset(d + i * size, (op == 12u ? a == b : op == 13u ? a >= b : a > b) ? 255 : 0, size);
    }
}

/* This is deliberately limited to the non-saturating operations. The
 * remaining arithmetic still uses the original step implementation. */
static int arm_vec_integer_valid(unsigned op, unsigned size, int u)
{
    switch (op) {
        case 0: case 2: case 4: case 12: case 13: case 14: case 15: case 18: return size < 8u;
        case 19: return size < 8u && !u;
        case 6: case 7: case 8: case 16: case 17: return 1;
        default: return 0;
    }
}

static arm_vec_op arm_vec_a64_decode(uint32_t w)
{
    arm_vec_op op = arm_vec_a64_immediate(w);
    const unsigned size = 1u << (w >> 22u & 3u), u = w >> 29u & 1u;
    const unsigned total = w >> 30u & 1u ? 16u : 8u;
    if (op.kind) return op;
    op.d = (uint8_t)(w & 31u);
    op.n = (uint8_t)(w >> 5u & 31u);
    op.m = (uint8_t)(w >> 16u & 31u);
    op.size = (uint8_t)size;
    op.flags = (uint8_t)((total == 16u ? ARM_VEC_QUAD : 0u) | (!u ? ARM_VEC_SIGNED : 0u));
    if ((w & 0x9f200400u) == 0x0e200400u) {
        const unsigned operation = w >> 11u & 31u;
        if (operation == 3u) {
            op.kind = ARM_VEC_LOGIC;
            op.aux = (uint8_t)(u * 4u + (w >> 22u & 3u));
        } else if (arm_vec_integer_valid(operation, size, (int)u) && size < total) {
            op.kind = ARM_VEC_INTEGER;
            op.aux = (uint8_t)operation;
        } else if (operation >= 24u && operation != 29u) {
            const unsigned high = w >> 23u & 1u, width = w >> 22u & 1u ? 8u : 4u;
            if (width == total) return op;
            op.size = (uint8_t)width;
            op.kind = ARM_VEC_FLOAT;
            switch (operation) {
                case 24: if (u) op.kind = 0u; else op.aux = (uint8_t)(6u + high); break;
                case 25: if (u) op.kind = 0u; else op.aux = (uint8_t)(9u + high); break;
                case 26: if (u && !high) op.kind = 0u; else op.aux = (uint8_t)(u ? 11u : 2u + high); break;
                case 27: if (!(u && !high)) op.kind = 0u; break;
                case 28: if (!u && high) op.kind = 0u; else op.aux = (uint8_t)(u ? 13u + high : 12u); break;
                case 30: if (u) op.kind = 0u; else op.aux = (uint8_t)(4u + high); break;
                case 31: if (!u || high) op.kind = 0u; else op.aux = 1u; break;
            }
        }
        else if ((operation == 20u || operation == 21u || (operation == 23u && !u)) && size < total) {
            op.kind = ARM_VEC_PAIR;
            op.aux = (uint8_t)operation;
        }
    } else if ((w & 0x9f200c00u) == 0x0e200000u && size < 8u) {
        const unsigned operation = w >> 12u & 15u;
        switch (operation) {
            case 0: case 1: case 2: case 3: case 5: case 7: case 8: case 10: case 12:
                op.kind = ARM_VEC_LONG;
                op.aux = (uint8_t)operation;
                break;
            case 4: case 6:
                if (u) break;
                op.kind = ARM_VEC_NARROW;
                op.aux = (uint8_t)operation;
                op.immediate = size * 8u;
                break;
        }
    } else if ((w & 0x9f800400u) == 0x0f000400u && (w >> 19u & 15u)) {
        const unsigned operation = w >> 11u & 31u, code = w >> 16u & 127u;
        const unsigned lane = code >= 64u ? 8u : code >= 32u ? 4u : code >= 16u ? 2u : 1u;
        op.size = (uint8_t)lane;
        if (operation == 0u || (operation == 10u && !u)) {
            op.kind = ARM_VEC_SHIFT;
            op.aux = (uint8_t)operation;
            op.immediate = operation ? code - lane * 8u : lane * 16u - code;
        } else if (operation == 20u && lane < 8u) {
            op.kind = ARM_VEC_WIDEN;
            op.aux = (uint8_t)(total - 8u);
            op.immediate = code - lane * 8u;
        } else if ((operation == 16u || operation == 17u) && !u && lane < 8u) {
            op.kind = ARM_VEC_NARROW;
            op.aux = (uint8_t)operation;
            op.immediate = lane * 16u - code;
        }
    } else if ((w & 0xbf3ffc00u) == 0x2e20b800u) {
        op.kind = ARM_VEC_NEGATE;
    } else if ((w & 0xbf208c00u) == 0x0e000800u && (w >> 12u & 3u) && size < total) {
        op.kind = ARM_VEC_SHUFFLE;
        op.aux = (uint8_t)(w >> 12u & 7u);
    } else if ((w & 0x9f3e0c00u) == 0x0e300800u && size < 8u) {
        const unsigned operation = w >> 12u & 31u;
        if (operation == 27u || operation == 3u || operation == 10u || operation == 26u) {
            op.kind = ARM_VEC_REDUCE;
            op.aux = (uint8_t)operation;
        }
    } else if ((w & 0xbf3ffc00u) == 0x0e212800u && size < 8u) {
        op.kind = ARM_VEC_NARROW;
    } else if ((w & 0x9f3e0c00u) == 0x0e200800u) {
        const unsigned operation = w >> 12u & 31u, high = w >> 23u & 1u;
        if (operation <= 1u) {
            const unsigned group = operation == 1u ? 2u : u ? 4u : 8u;
            if (size < group) {
                op.kind = ARM_VEC_REVERSE;
                op.aux = (uint8_t)group;
            }
        } else if ((operation == 29u && !high) || (operation == 27u && high)) {
            op.kind = ARM_VEC_CONVERT;
            op.aux = (uint8_t)(operation == 27u);
            op.size = (uint8_t)(w >> 22u & 1u ? 8u : 4u);
        }
    } else if ((w & 0xbfe08400u) == 0x2e000000u) {
        const unsigned index = w >> 11u & 15u;
        if (index < total) {
            op.kind = ARM_VEC_EXT;
            op.aux = (uint8_t)index;
        }
    }
    return op;
}

static arm_vec_op arm_vec_a64_copy(uint32_t w)
{
    arm_vec_op op = {0};
    const unsigned imm5 = w >> 16u & 31u, imm4 = w >> 11u & 15u;
    const unsigned size = imm5 & 1u ? 1u : imm5 & 2u ? 2u : imm5 & 4u ? 4u : 8u;
    const unsigned quad = w >> 30u & 1u;
    if ((w & 0x9fe08400u) != 0x0e000400u || !(imm5 & 15u)) return op;
    op.d = (uint8_t)(w & 31u);
    op.n = (uint8_t)(w >> 5u & 31u);
    op.size = (uint8_t)size;
    op.flags = quad ? ARM_VEC_QUAD : 0u;
    op.immediate = imm5 / (2u * size) * size;
    if (w >> 29u & 1u) {
        if (!quad) return op;
        op.aux = ARM_VEC_INS_LANE;
        op.m = (uint8_t)(imm4 & ~(size - 1u));
    } else {
        switch (imm4) {
            case 0: case 1:
                if (!quad && size == 8u) return op;
                op.aux = imm4 == 0u ? ARM_VEC_DUP_LANE : ARM_VEC_DUP_CORE;
                break;
            case 3: if (!quad) return op; op.aux = ARM_VEC_INS_CORE; break;
            case 5: if (size >= (quad ? 8u : 4u)) return op; op.aux = ARM_VEC_SMOV; break;
            case 7: if (quad ? size != 8u : size == 8u) return op; op.aux = ARM_VEC_UMOV; break;
            default: return op;
        }
    }
    op.kind = ARM_VEC_COPY;
    return op;
}

static XXEMUL_ARM_NOINLINE void arm_vec_a64_move(xxemul *e, unsigned d, unsigned n, unsigned source,
                                                unsigned op, unsigned size, unsigned total, unsigned index)
{
    uint8_t *v = e->arm.v[d];
    if (op == ARM_VEC_UMOV || op == ARM_VEC_SMOV) {
        uint64_t value = arm_vector_lane(e->arm.v[n], index, size);
        if (op == ARM_VEC_SMOV) value = xxemul_sign_extend(value, (uint8_t)size);
        if (d != 31u) e->arm.gpr[d] = total == 16u ? value : (uint32_t)value;
    } else if (op == ARM_VEC_INS_LANE || op == ARM_VEC_INS_CORE) {
        const uint64_t value = op == ARM_VEC_INS_LANE ? arm_vector_lane(e->arm.v[n], source, size) : fp_x(e, n);
        arm_vector_put(v, index, size, value);
    } else {
        const uint64_t value = op == ARM_VEC_DUP_LANE ? arm_vector_lane(e->arm.v[n], index, size) : fp_x(e, n);
        for (unsigned i = 0; i < total; i += size) arm_vector_put(v, i, size, value);
        if (total == 8u) memset(v + 8u, 0, 8u);
    }
}

static arm_vec_op arm_vec_a32_decode(uint32_t w)
{
    arm_vec_op op = {0};
    const unsigned quad = w >> 6u & 1u, u = w >> 24u & 1u;
    const unsigned code = w >> 20u & 3u, size = 1u << code, opc = w >> 8u & 15u;
    const unsigned d = (w >> 22u & 1u) * 16u + (w >> 12u & 15u);
    const unsigned n = (w >> 7u & 1u) * 16u + (w >> 16u & 15u);
    const unsigned m = (w >> 5u & 1u) * 16u + (w & 15u);
    if ((w & 0xfe000000u) != 0xf2000000u) return op;
    op.d = (uint8_t)d;
    op.n = (uint8_t)n;
    op.m = (uint8_t)m;
    op.size = (uint8_t)size;
    op.flags = (uint8_t)((quad ? ARM_VEC_QUAD : 0u) | (!u ? ARM_VEC_SIGNED : 0u));
    if (!(w & 0x00800000u)) {
        const unsigned operation = opc * 2u + (w >> 4u & 1u);
        if (quad && ((d | n | m) & 1u)) return op;
        if (operation == 3u) {
            op.kind = ARM_VEC_LOGIC;
            op.aux = (uint8_t)(u * 4u + code);
        } else if ((size < 8u || operation == 8u || operation == 16u) &&
                   arm_vec_integer_valid(operation, size, (int)u)) {
            op.kind = ARM_VEC_INTEGER;
            op.aux = (uint8_t)operation;
            if (operation == 8u) { op.n = (uint8_t)m; op.m = (uint8_t)n; }
        } else if (!quad && size < 8u && (operation == 20u || operation == 21u || (operation == 23u && !u))) {
            op.kind = ARM_VEC_PAIR;
            op.aux = (uint8_t)operation;
        }
    } else if ((w & 0x00000010u) && (w & 0x00380080u)) {
        const unsigned amount = (w >> 7u & 1u) * 64u + (w >> 16u & 63u);
        const unsigned lane = amount >= 64u ? 8u : amount >= 32u ? 4u : amount >= 16u ? 2u : 1u;
        op.n = (uint8_t)m;
        op.size = (uint8_t)lane;
        if ((!opc || (opc == 5u && !u)) && (!quad || !((d | m) & 1u))) {
            op.kind = ARM_VEC_SHIFT;
            op.aux = (uint8_t)opc;
            op.immediate = opc ? amount - lane * 8u : lane * 16u - amount;
        } else if (opc == 10u && lane < 8u && !quad && !(d & 1u)) {
            op.kind = ARM_VEC_WIDEN;
            op.immediate = amount - lane * 8u;
        }
    } else if ((w & 0x00000010u) && !(quad && (d & 1u))) {
        const unsigned invert = w >> 5u & 1u;
        if (opc != 15u || !invert) {
            /* The expansion is identical. The immediate bits move between the
             * two instruction sets, and A32 has no vector FP16 or FP64 form. */
            const uint32_t imm = (u << 7u) | (w >> 12u & 0x70u) | (w & 15u);
            return arm_vec_a64_immediate(0x0f000400u | quad << 30u | invert << 29u |
                   (imm & 224u) << 11u | opc << 12u | (imm & 31u) << 5u | (d & 31u));
        }
    } else if (code < 3u && !quad && (opc < 4u || opc == 5u || opc == 7u || opc == 8u || opc == 10u || opc == 12u)) {
        if (!(d & 1u) && (!((opc == 1u || opc == 3u) && (n & 1u)))) {
            op.kind = ARM_VEC_LONG;
            op.aux = (uint8_t)opc;
        }
    } else if (code == 3u && !u && opc < (quad ? 16u : 8u) && (!quad || !((d | n | m) & 1u))) {
        op.kind = ARM_VEC_EXT;
        op.aux = (uint8_t)opc;
    } else if (code == 3u && u && !(w & 0x00030000u) && !(w & 0x800u)) {
        const unsigned operation = w >> 7u & 15u, lane = 1u << (w >> 18u & 3u);
        if (operation <= 2u && lane < (8u >> operation) && (!quad || !((d | m) & 1u))) {
            op.kind = ARM_VEC_REVERSE;
            op.size = (uint8_t)lane;
            op.aux = (uint8_t)(8u >> operation);
            op.n = op.m;
        }
    }
    return op;
}

static XXEMUL_ARM_NOINLINE void arm_vec_execute(uint8_t *d, const uint8_t *n, const uint8_t *m,
                                               unsigned kind, unsigned op, unsigned size, unsigned flags,
                                               uint64_t immediate, int clear)
{
    const unsigned total = flags & ARM_VEC_QUAD ? 16u : 8u;
    const int sign = (flags & ARM_VEC_SIGNED) != 0u;
    switch (kind) {
        case ARM_VEC_LOGIC: arm_vec_logic(d, n, m, op, total); break;
        case ARM_VEC_IMMEDIATE: arm_vec_immediate(d, immediate, op, total); break;
        case ARM_VEC_INTEGER: arm_vec_integer(d, n, m, op, size, total, !sign); break;
        case ARM_VEC_SHIFT: arm_vec_shift(d, n, op, size, total, (unsigned)immediate, sign); break;
        case ARM_VEC_WIDEN: arm_vec_widen(d, n + op, size, (unsigned)immediate, sign); return;
        case ARM_VEC_NEGATE: arm_vec_negate(d, n, size, total); break;
        case ARM_VEC_FLOAT: arm_vec_float(d, n, m, op, size, total); break;
        case ARM_VEC_LONG: arm_vec_long(d, n, m, op, size, total - 8u, sign); return;
        case ARM_VEC_SHUFFLE: arm_vec_shuffle(d, n, m, op, size, total); break;
        case ARM_VEC_PAIR: arm_vec_pair(d, n, m, op, size, total, sign); break;
        case ARM_VEC_REDUCE: arm_vec_reduce(d, n, op, size, total, sign); return;
        case ARM_VEC_REVERSE: arm_vec_reverse(d, n, op, size, total); break;
        case ARM_VEC_CONVERT: arm_vec_convert(d, n, size, total, sign, op != 0u); break;
        case ARM_VEC_NARROW: arm_vec_narrow(d, n, m, op, size, total - 8u, (unsigned)immediate); break;
        case ARM_VEC_EXT: {
            uint8_t out[16];
            memcpy(out, n + op, total - op);
            memcpy(out + total - op, m, op);
            memcpy(d, out, total);
            break;
        }
        default: return;
    }
    if (clear && total == 8u) memset(d + 8u, 0, 8u);
}

#endif
