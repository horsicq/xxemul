/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Register operations shared by the block executor and xxemul_step().
 * Callers read and validate guest memory before entering these routines. */

static uint64_t xxemul_x86_sse_convert_to_integer(xxemul *emulator, double value, size_t width, int truncate);

enum {
    XXEMUL_X86_WIDEN_ZXBW, XXEMUL_X86_WIDEN_ZXBD, XXEMUL_X86_WIDEN_ZXBQ,
    XXEMUL_X86_WIDEN_ZXWD, XXEMUL_X86_WIDEN_ZXWQ, XXEMUL_X86_WIDEN_ZXDQ,
    XXEMUL_X86_WIDEN_SXBW, XXEMUL_X86_WIDEN_SXBD, XXEMUL_X86_WIDEN_SXBQ,
    XXEMUL_X86_WIDEN_SXWD, XXEMUL_X86_WIDEN_SXWQ, XXEMUL_X86_WIDEN_SXDQ
};

static int xxemul_x86_xmm_widen_operation(unsigned name)
{
    switch (name) {
        case CDISASM_X86_NAME_PMOVZXBW: return XXEMUL_X86_WIDEN_ZXBW;
        case CDISASM_X86_NAME_PMOVZXBD: return XXEMUL_X86_WIDEN_ZXBD;
        case CDISASM_X86_NAME_PMOVZXBQ: return XXEMUL_X86_WIDEN_ZXBQ;
        case CDISASM_X86_NAME_PMOVZXWD: return XXEMUL_X86_WIDEN_ZXWD;
        case CDISASM_X86_NAME_PMOVZXWQ: return XXEMUL_X86_WIDEN_ZXWQ;
        case CDISASM_X86_NAME_PMOVZXDQ: return XXEMUL_X86_WIDEN_ZXDQ;
        case CDISASM_X86_NAME_PMOVSXBW: return XXEMUL_X86_WIDEN_SXBW;
        case CDISASM_X86_NAME_PMOVSXBD: return XXEMUL_X86_WIDEN_SXBD;
        case CDISASM_X86_NAME_PMOVSXBQ: return XXEMUL_X86_WIDEN_SXBQ;
        case CDISASM_X86_NAME_PMOVSXWD: return XXEMUL_X86_WIDEN_SXWD;
        case CDISASM_X86_NAME_PMOVSXWQ: return XXEMUL_X86_WIDEN_SXWQ;
        case CDISASM_X86_NAME_PMOVSXDQ: return XXEMUL_X86_WIDEN_SXDQ;
        default: return -1;
    }
}

static const uint8_t xxemul_x86_xmm_widen_bytes[] = {8u, 4u, 2u, 8u, 4u, 8u, 8u, 4u, 2u, 8u, 4u, 8u};

static XXEMUL_ALWAYS_INLINE void xxemul_x86_xmm_widen(uint8_t *destination, const uint8_t *source, unsigned operation)
{
    uint8_t result[16];
#if defined(XXEMUL_PACKED128_SSE2)
    if (operation == XXEMUL_X86_WIDEN_ZXBD) {
        const __m128i zero = _mm_setzero_si128();
        int32_t bytes;
        memcpy(&bytes, source, sizeof(bytes));
        _mm_storeu_si128((__m128i *)(void *)destination, _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(bytes), zero), zero));
        return;
    }
#endif
    /* Read every input before writing. The two register operands can alias,
     * and memory operands contain only the bytes that are widened. */
#define WIDEN(input, output) \
    for (unsigned lane = 0u; lane < 16u / sizeof(output); ++lane) { \
        input value; \
        output widened; \
        memcpy(&value, source + lane * sizeof(input), sizeof(input)); \
        widened = (output)value; \
        memcpy(result + lane * sizeof(output), &widened, sizeof(output)); \
    } \
    break
    switch (operation) {
        case XXEMUL_X86_WIDEN_ZXBW: WIDEN(uint8_t, uint16_t);
        case XXEMUL_X86_WIDEN_ZXBD: WIDEN(uint8_t, uint32_t);
        case XXEMUL_X86_WIDEN_ZXBQ: WIDEN(uint8_t, uint64_t);
        case XXEMUL_X86_WIDEN_ZXWD: WIDEN(uint16_t, uint32_t);
        case XXEMUL_X86_WIDEN_ZXWQ: WIDEN(uint16_t, uint64_t);
        case XXEMUL_X86_WIDEN_ZXDQ: WIDEN(uint32_t, uint64_t);
        case XXEMUL_X86_WIDEN_SXBW: WIDEN(int8_t, int16_t);
        case XXEMUL_X86_WIDEN_SXBD: WIDEN(int8_t, int32_t);
        case XXEMUL_X86_WIDEN_SXBQ: WIDEN(int8_t, int64_t);
        case XXEMUL_X86_WIDEN_SXWD: WIDEN(int16_t, int32_t);
        case XXEMUL_X86_WIDEN_SXWQ: WIDEN(int16_t, int64_t);
        case XXEMUL_X86_WIDEN_SXDQ: WIDEN(int32_t, int64_t);
        default: return;
    }
#undef WIDEN
    memcpy(destination, result, sizeof(result));
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_xmm_blend_bytes(uint8_t *destination, const uint8_t *source, const uint8_t *mask)
{
#if defined(XXEMUL_PACKED128_SSE2)
    const __m128i left = _mm_loadu_si128((const __m128i *)(const void *)destination);
    const __m128i right = _mm_loadu_si128((const __m128i *)(const void *)source);
    const __m128i select = _mm_cmpgt_epi8(_mm_setzero_si128(), _mm_loadu_si128((const __m128i *)(const void *)mask));
    _mm_storeu_si128((__m128i *)(void *)destination, _mm_or_si128(_mm_and_si128(select, right), _mm_andnot_si128(select, left)));
#else
    for (unsigned i = 0u; i < 16u; ++i)
        if ((mask[i] & 0x80u) != 0u) destination[i] = source[i];
#endif
}

static inline uint64_t xxemul_x86_xmm_test_flags(const uint8_t *left, const uint8_t *right)
{
    uint64_t a[2], b[2];
    memcpy(a, left, sizeof(a));
    memcpy(b, right, sizeof(b));
    return ((((a[0] & b[0]) | (a[1] & b[1])) == 0u) ? XXEMUL_X86_FLAG_ZF : 0u) |
           ((((~a[0] & b[0]) | (~a[1] & b[1])) == 0u) ? XXEMUL_X86_FLAG_CF : 0u);
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_shuffle_dwords(uint8_t *destination, const uint8_t *low, const uint8_t *high, unsigned offsets)
{
    uint32_t words[4];
    memcpy(&words[0], low + (offsets & 12u), 4u);
    memcpy(&words[1], low + ((offsets >> 8u) & 12u), 4u);
    memcpy(&words[2], high + ((offsets >> 16u) & 12u), 4u);
    memcpy(&words[3], high + (offsets >> 24u), 4u);
    memcpy(destination, words, sizeof(words));
}

static void xxemul_x86_xmm_convert_packed(xxemul *emulator, unsigned name, uint8_t *destination, const uint8_t *source)
{
    uint8_t result[16] = {0};
    switch (name) {
        case CDISASM_X86_NAME_CVTDQ2PS:
#if defined(XXEMUL_PACKED128_SSE2)
            _mm_storeu_ps((float *)(void *)result, _mm_cvtepi32_ps(_mm_loadu_si128((const __m128i *)(const void *)source)));
#else
            for (unsigned i = 0u; i < 4u; ++i) {
                int32_t integer;
                float converted;
                memcpy(&integer, source + i * 4u, 4u);
                converted = (float)integer;
                memcpy(result + i * 4u, &converted, 4u);
            }
#endif
            break;
        case CDISASM_X86_NAME_CVTPS2PD:
        case CDISASM_X86_NAME_CVTDQ2PD:
            for (unsigned i = 0u; i < 2u; ++i) {
                uint32_t bits;
                double converted;
                memcpy(&bits, source + i * 4u, 4u);
                if (name == CDISASM_X86_NAME_CVTPS2PD) {
                    float value;
                    memcpy(&value, &bits, 4u);
                    converted = (double)value;
                } else converted = (double)(int32_t)bits;
                memcpy(result + i * 8u, &converted, 8u);
            }
            break;
        case CDISASM_X86_NAME_CVTPD2PS:
            for (unsigned i = 0u; i < 2u; ++i) {
                double value;
                float converted;
                memcpy(&value, source + i * 8u, 8u);
                converted = (float)value;
                memcpy(result + i * 4u, &converted, 4u);
            }
            break;
        default: {
            const int single = name == CDISASM_X86_NAME_CVTPS2DQ || name == CDISASM_X86_NAME_CVTTPS2DQ;
            const int truncate = name == CDISASM_X86_NAME_CVTTPS2DQ || name == CDISASM_X86_NAME_CVTTPD2DQ;
            for (unsigned i = 0u; i < (single ? 4u : 2u); ++i) {
                double value;
                uint32_t converted;
                if (single) {
                    float sc;
                    memcpy(&sc, source + i * 4u, 4u);
                    value = (double)sc;
                } else memcpy(&value, source + i * 8u, 8u);
                converted = (uint32_t)xxemul_x86_sse_convert_to_integer(emulator, value, 4u, truncate);
                memcpy(result + i * 4u, &converted, 4u);
            }
            break;
        }
    }
    memcpy(destination, result, sizeof(result));
}

static void xxemul_x86_xmm_compare(uint8_t *destination, const uint8_t *source, unsigned width, unsigned lanes, unsigned predicate)
{
    for (unsigned i = 0u; i < lanes; ++i) {
        uint8_t *const a = destination + i * width;
        const uint8_t *const b = source + i * width;
        int unordered, less, equal, result;
        if (width == 4u) {
            float left, right;
            memcpy(&left, a, 4u);
            memcpy(&right, b, 4u);
            unordered = left != left || right != right;
            less = left < right;
            equal = left == right;
        } else {
            double left, right;
            memcpy(&left, a, 8u);
            memcpy(&right, b, 8u);
            unordered = left != left || right != right;
            less = left < right;
            equal = left == right;
        }
        switch (predicate & 3u) {
            case 0u: result = equal; break;
            case 1u: result = less; break;
            case 2u: result = less || equal; break;
            default: result = unordered; break;
        }
        memset(a, (result ^ (int)((predicate >> 2u) & 1u)) ? 0xff : 0, width);
    }
}
