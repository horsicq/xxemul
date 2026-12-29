/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */

enum {
    SSE_INVALID = 1u, SSE_DENORMAL = 2u, SSE_ZERO_DIVIDE = 4u,
    SSE_OVERFLOW = 8u, SSE_UNDERFLOW = 16u, SSE_INEXACT = 32u,
    SSE_FLAGS = 0x3fu, SSE_MASKS = 0x1f80u, SSE_DAZ = 0x40u, SSE_FTZ = 0x8000u
};

static xxemul_status xxemul_x86_sse_raise(xxemul *e, unsigned pending);

/* The input exceptions are detected across all lanes before any result
 * exception. A fault at that stage suppresses the result exceptions. */
static xxemul_status xxemul_x86_sse_complete(xxemul *e, unsigned flags)
{
    const unsigned unmasked = ~(e->x86_mxcsr >> 7u) & SSE_FLAGS;
    if (flags & unmasked & (SSE_INVALID | SSE_DENORMAL | SSE_ZERO_DIVIDE))
        flags &= SSE_INVALID | SSE_DENORMAL | SSE_ZERO_DIVIDE;
    e->x86_mxcsr |= flags;
    return (flags & unmasked) ? xxemul_x86_sse_raise(e, flags & unmasked) : XXEMUL_STATUS_OK;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x86_sse_masked(const xxemul *e)
{
    return (e->x86_mxcsr & SSE_MASKS) == SSE_MASKS;
}

/* XMM state is stored in guest byte order, even on a big-endian host. */
static XXEMUL_ALWAYS_INLINE uint64_t sse_read(const uint8_t *p, unsigned width)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    if (width == 4u) {
        uint32_t bits;
        memcpy(&bits, p, sizeof(bits));
        return bits;
    }
    uint64_t bits;
    memcpy(&bits, p, sizeof(bits));
    return bits;
#else
    uint64_t bits = 0;
    for (unsigned i = 0; i < width; ++i) bits |= (uint64_t)p[i] << (8u * i);
    return bits;
#endif
}

static XXEMUL_ALWAYS_INLINE void sse_write(uint8_t *p, unsigned width, uint64_t bits)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    memcpy(p, &bits, width);
#else
    for (unsigned i = 0; i < width; ++i) p[i] = (uint8_t)(bits >> (8u * i));
#endif
}

static XXEMUL_ALWAYS_INLINE uint64_t sse_sign(unsigned width)
{
    return width == 4u ? UINT64_C(0x80000000) : UINT64_C(0x8000000000000000);
}

static XXEMUL_ALWAYS_INLINE unsigned sse_fraction_bits(unsigned width)
{
    return width == 4u ? 23u : 52u;
}

static XXEMUL_ALWAYS_INLINE uint64_t sse_infinity(unsigned width)
{
    return width == 4u ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
}

static XXEMUL_ALWAYS_INLINE int sse_denormal(uint64_t magnitude, unsigned width)
{
    return magnitude != 0u && magnitude < (UINT64_C(1) << sse_fraction_bits(width));
}

static XXEMUL_ALWAYS_INLINE uint64_t sse_daz(uint32_t control, uint64_t bits, unsigned width)
{
    const uint64_t sign = sse_sign(width);
    return (control & SSE_DAZ) && sse_denormal(bits & ~sign, width) ? bits & sign : bits;
}

static inline unsigned sse_rounding(uint32_t control)
{
    return (control >> 13u) & 3u;
}

/* Discard bits and round an unsigned magnitude in the direction selected
 * for the original signed value. The shift can exceed the word width. */
static uint64_t sse_round_shift(uint64_t magnitude, unsigned shift, unsigned mode, int negative, int *inexact)
{
    if (shift == 0u) return magnitude;
    const uint64_t kept = shift < 64u ? magnitude >> shift : 0u;
    const uint64_t lost = shift < 64u ? magnitude & ((UINT64_C(1) << shift) - 1u) : magnitude;
    if (lost == 0u) return kept;
    *inexact = 1;
    if (mode == 0u && shift <= 64u) {
        const uint64_t half = UINT64_C(1) << (shift - 1u);
        return kept + (uint64_t)(lost > half || (lost == half && (kept & 1u)));
    }
    return kept + (uint64_t)(mode == (negative ? 1u : 2u));
}

typedef struct sse_finite {
    uint64_t significand;
    int scale;
} sse_finite;

/* A finite magnitude is significand times 2 to the power of scale. */
static sse_finite sse_unpack(uint64_t magnitude, unsigned width)
{
    const unsigned fraction = sse_fraction_bits(width);
    const uint64_t unit = UINT64_C(1) << fraction;
    const int exponent = (int)(magnitude >> fraction);
    const int bias = width == 4u ? 127 : 1023;
    const sse_finite value = {
        (magnitude & (unit - 1u)) | (exponent ? unit : 0u),
        (exponent ? exponent : 1) - bias - (int)fraction
    };
    return value;
}

static uint64_t sse_pack(uint32_t control, sse_finite value, int negative, unsigned width, unsigned *flags)
{
    const uint64_t sign = negative ? sse_sign(width) : 0u;
    const unsigned mode = sse_rounding(control);
    const int fraction = (int)sse_fraction_bits(width);
    const int bias = width == 4u ? 127 : 1023;
    const int minimum = 1 - bias;
    const uint64_t unit = UINT64_C(1) << fraction;
    int top = 0, exponent, shift, inexact = 0;
    uint64_t rounded;
    if (!value.significand) return sign;
    for (uint64_t m = value.significand; m >>= 1u;) ++top;
    exponent = top + value.scale;
    shift = (exponent < minimum ? minimum : exponent) - fraction - value.scale;
    rounded = shift > 0 ? sse_round_shift(value.significand, (unsigned)shift, mode, negative, &inexact) :
                          value.significand << (unsigned)-shift;
    if (exponent < minimum) {
        /* Tininess is tested after rounding with the full significand,
         * before shifting to the subnormal encoding. */
        const int full_shift = top - fraction;
        int full_inexact = 0;
        const uint64_t full = full_shift > 0 ? sse_round_shift(value.significand, (unsigned)full_shift, mode, negative, &full_inexact) :
                                               value.significand << (unsigned)-full_shift;
        const int tiny = exponent + (full == unit * 2u) < minimum;
        if (tiny && !(control & (SSE_UNDERFLOW << 7u))) {
            *flags |= SSE_UNDERFLOW | (full_inexact ? SSE_INEXACT : 0u);
            return sign;
        }
        if (tiny && (control & SSE_FTZ)) {
            *flags |= SSE_UNDERFLOW | SSE_INEXACT;
            return sign;
        }
        if (tiny && inexact) *flags |= SSE_UNDERFLOW;
        if (inexact) *flags |= SSE_INEXACT;
        return sign | rounded;
    }
    if (rounded == unit * 2u) {
        rounded >>= 1u;
        ++exponent;
    }
    if (exponent > bias) {
        *flags |= SSE_OVERFLOW;
        if (inexact || (control & (SSE_OVERFLOW << 7u))) *flags |= SSE_INEXACT;
        return sign | (sse_infinity(width) - (uint64_t)(mode != 0u && mode != (negative ? 1u : 2u)));
    }
    if (inexact) *flags |= SSE_INEXACT;
    return sign | ((uint64_t)(exponent + bias) << fraction) | (rounded & (unit - 1u));
}

static uint64_t sse_from_integer(uint32_t control, int64_t integer, unsigned width, unsigned *flags)
{
    const int negative = integer < 0;
    const sse_finite value = {negative ? 0u - (uint64_t)integer : (uint64_t)integer, 0};
    return sse_pack(control, value, negative, width, flags);
}

static uint64_t sse_to_integer(uint32_t control, uint64_t bits, unsigned from, unsigned to, int truncate, unsigned *flags)
{
    const uint64_t sign = sse_sign(from), limit = sse_sign(to);
    const int negative = (bits & sign) != 0u;
    const uint64_t magnitude = sse_daz(control, bits, from) & ~sign;
    const sse_finite value = sse_unpack(magnitude, from);
    uint64_t rounded;
    int inexact = 0;

    /* CVT to integer does not report denormal operands, only their loss of
     * precision. An out-of-range conversion reports invalid alone. */
    if (magnitude >= sse_infinity(from) || value.scale > (int)(to * 8u - 1u) ||
        (value.scale >= 0 && value.significand > limit >> (unsigned)value.scale)) {
        *flags |= SSE_INVALID;
        return limit;
    }
    rounded = value.scale < 0 ? sse_round_shift(value.significand, (unsigned)-value.scale,
                                               truncate ? 3u : sse_rounding(control), negative, &inexact) :
                               value.significand << (unsigned)value.scale;
    if (rounded > limit || (rounded == limit && !negative)) {
        *flags |= SSE_INVALID;
        return limit;
    }
    if (inexact) *flags |= SSE_INEXACT;
    return (negative ? 0u - rounded : rounded) & (to == 4u ? UINT32_MAX : UINT64_MAX);
}

static uint64_t sse_convert(uint32_t control, uint64_t bits, unsigned from, unsigned to, unsigned *flags)
{
    const int negative = (bits & sse_sign(from)) != 0u;
    const uint64_t magnitude = sse_daz(control, bits, from) & ~sse_sign(from);
    const uint64_t infinity = sse_infinity(from);
    if (magnitude >= infinity) {
        uint64_t payload = magnitude - infinity;
        if (payload) {
            const uint64_t quiet = UINT64_C(1) << (sse_fraction_bits(from) - 1u);
            if (!(payload & quiet)) *flags |= SSE_INVALID;
            payload |= quiet;
            payload = from < to ? payload << 29u : payload >> 29u;
        }
        return (negative ? sse_sign(to) : 0u) | sse_infinity(to) | payload;
    }
    if (sse_denormal(magnitude, from)) *flags |= SSE_DENORMAL;
    return sse_pack(control, sse_unpack(magnitude, from), negative, to, flags);
}

static uint64_t sse_round_integral(uint32_t control, uint64_t bits, unsigned width, unsigned imm, unsigned *flags)
{
    const uint64_t sign = sse_sign(width);
    bits = sse_daz(control, bits, width);
    const uint64_t magnitude = bits & ~sign;
    const uint64_t infinity = sse_infinity(width);
    if (magnitude >= infinity) {
        const uint64_t quiet = UINT64_C(1) << (sse_fraction_bits(width) - 1u);
        if (magnitude > infinity && !(bits & quiet)) {
            *flags |= SSE_INVALID;
            bits |= quiet;
        }
        return bits;
    }
    sse_finite value = sse_unpack(magnitude, width);
    if (value.scale < 0) {
        int inexact = 0;
        value.significand = sse_round_shift(value.significand, (unsigned)-value.scale,
                                           imm & 4u ? sse_rounding(control) : imm & 3u, (bits & sign) != 0u, &inexact);
        value.scale = 0;
        if (inexact && !(imm & 8u)) *flags |= SSE_INEXACT;
        bits = sse_pack(control, value, (bits & sign) != 0u, width, flags);
    }
    return bits;
}

enum { SSE_LESS = 1u, SSE_EQUAL = 2u, SSE_GREATER = 4u, SSE_UNORDERED = 8u };

/* Bit tests avoid quieting a signaling NaN when reading it and avoid the
 * host's comparison flags (the x86 predicates differ in when they signal). */
static XXEMUL_ALWAYS_INLINE unsigned sse_relation(uint32_t control, uint64_t a, uint64_t b, unsigned width,
                                                  int signaling, unsigned *flags)
{
    const uint64_t sign = sse_sign(width), infinity = sse_infinity(width);
    const uint64_t amag = a & ~sign, bmag = b & ~sign;
    if (amag > infinity || bmag > infinity) {
        const uint64_t quiet = UINT64_C(1) << (sse_fraction_bits(width) - 1u);
        if (signaling || (amag > infinity && !(amag & quiet)) || (bmag > infinity && !(bmag & quiet)))
            *flags |= SSE_INVALID;
        return SSE_UNORDERED;
    }
    if (sse_denormal(amag, width) || sse_denormal(bmag, width)) {
        if (control & SSE_DAZ) {
            a = sse_daz(control, a, width);
            b = sse_daz(control, b, width);
        } else *flags |= SSE_DENORMAL;
    }
    if (a == b || ((a | b) & ~sign) == 0u) return SSE_EQUAL;
    if ((a ^ b) & sign) return a & sign ? SSE_LESS : SSE_GREATER;
    return ((a < b) != ((a & sign) != 0u)) ? SSE_LESS : SSE_GREATER;
}

static XXEMUL_ALWAYS_INLINE uint64_t sse_comi(uint32_t control, uint64_t a, uint64_t b, unsigned width,
                                              int signaling, unsigned *flags)
{
    switch (sse_relation(control, a, b, width, signaling, flags)) {
        case SSE_LESS: return XXEMUL_X86_FLAG_CF;
        case SSE_EQUAL: return XXEMUL_X86_FLAG_ZF;
        case SSE_UNORDERED: return XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_ZF;
        default: return 0u;
    }
}

#if defined(XXEMUL_PACKED128_SSE2)
static XXEMUL_ALWAYS_INLINE unsigned sse_host_control(uint32_t control)
{
    /* With underflow unmasked, FTZ has no effect, even on an exact
     * subnormal result. The host traps remain masked throughout. */
    if (!(control & (SSE_UNDERFLOW << 7u))) control &= ~(unsigned)SSE_FTZ;
    return (control & 0xe040u) | SSE_MASKS;
}

static XXEMUL_ALWAYS_INLINE void sse_native_sqrt(uint8_t *destination, uint64_t bits, unsigned width)
{
    const __m128i source = _mm_loadl_epi64((const __m128i *)(const void *)&bits);
    if (width == 4u) {
        const __m128 value = _mm_castsi128_ps(source);
        _mm_store_ss((float *)(void *)destination, _mm_sqrt_ss(value));
    } else {
        const __m128d value = _mm_castsi128_pd(source);
        _mm_store_sd((double *)(void *)destination, _mm_sqrt_sd(value, value));
    }
}

/* Keep the constant operations in the flat loop. Inlining the general
 * packed dispatcher would also pull in all of its integer cases. */
static XXEMUL_ALWAYS_INLINE void sse_native_packed(unsigned op, uint8_t *destination, const uint8_t *source)
{
    const __m128i a = _mm_loadu_si128((const __m128i *)(const void *)destination);
    const __m128i b = _mm_loadu_si128((const __m128i *)(const void *)source);
    const __m128 aps = _mm_castsi128_ps(a), bps = _mm_castsi128_ps(b);
    const __m128d apd = _mm_castsi128_pd(a), bpd = _mm_castsi128_pd(b);
    __m128i result;

    switch (op) {
        case XXEMUL_PACKED128_ADDPS: result = xxemul_packed128_first_nan_ps(a, _mm_castps_si128(_mm_add_ps(aps, bps))); break;
        case XXEMUL_PACKED128_ADDPD: result = xxemul_packed128_first_nan_pd(a, _mm_castpd_si128(_mm_add_pd(apd, bpd))); break;
        case XXEMUL_PACKED128_MULPS: result = xxemul_packed128_first_nan_ps(a, _mm_castps_si128(_mm_mul_ps(aps, bps))); break;
        case XXEMUL_PACKED128_MULPD: result = xxemul_packed128_first_nan_pd(a, _mm_castpd_si128(_mm_mul_pd(apd, bpd))); break;
        case XXEMUL_PACKED128_SUBPS: result = _mm_castps_si128(_mm_sub_ps(aps, bps)); break;
        case XXEMUL_PACKED128_SUBPD: result = _mm_castpd_si128(_mm_sub_pd(apd, bpd)); break;
        case XXEMUL_PACKED128_DIVPS: result = _mm_castps_si128(_mm_div_ps(aps, bps)); break;
        case XXEMUL_PACKED128_DIVPD: result = _mm_castpd_si128(_mm_div_pd(apd, bpd)); break;
        case XXEMUL_PACKED128_MAXPS: result = _mm_castps_si128(_mm_max_ps(aps, bps)); break;
        case XXEMUL_PACKED128_MAXPD: result = _mm_castpd_si128(_mm_max_pd(apd, bpd)); break;
        case XXEMUL_PACKED128_MINPS: result = _mm_castps_si128(_mm_min_ps(aps, bps)); break;
        default: result = _mm_castpd_si128(_mm_min_pd(apd, bpd)); break;
    }
    _mm_storeu_si128((__m128i *)(void *)destination, result);
}

/* These two need the guest's control bits in the host MXCSR as well. A scalar source can be 4 or 8 readable bytes. */
static void sse_native_compare(uint8_t *destination, const uint8_t *source, unsigned width, int scalar, unsigned predicate)
{
    if (width == 4u && scalar) {
        const __m128 a = _mm_load_ss((const float *)(const void *)destination), b = _mm_load_ss((const float *)(const void *)source);
        __m128 r;
        switch (predicate) {
            case 0u: r = _mm_cmpeq_ss(a, b); break;
            case 1u: r = _mm_cmplt_ss(a, b); break;
            case 2u: r = _mm_cmple_ss(a, b); break;
            case 3u: r = _mm_cmpunord_ss(a, b); break;
            case 4u: r = _mm_cmpneq_ss(a, b); break;
            case 5u: r = _mm_cmpnlt_ss(a, b); break;
            case 6u: r = _mm_cmpnle_ss(a, b); break;
            default: r = _mm_cmpord_ss(a, b); break;
        }
        _mm_store_ss((float *)(void *)destination, r);
    } else if (scalar) {
        const __m128d a = _mm_load_sd((const double *)(const void *)destination), b = _mm_load_sd((const double *)(const void *)source);
        __m128d r;
        switch (predicate) {
            case 0u: r = _mm_cmpeq_sd(a, b); break;
            case 1u: r = _mm_cmplt_sd(a, b); break;
            case 2u: r = _mm_cmple_sd(a, b); break;
            case 3u: r = _mm_cmpunord_sd(a, b); break;
            case 4u: r = _mm_cmpneq_sd(a, b); break;
            case 5u: r = _mm_cmpnlt_sd(a, b); break;
            case 6u: r = _mm_cmpnle_sd(a, b); break;
            default: r = _mm_cmpord_sd(a, b); break;
        }
        _mm_store_sd((double *)(void *)destination, r);
    } else if (width == 4u) {
        const __m128 a = _mm_loadu_ps((const float *)(const void *)destination), b = _mm_loadu_ps((const float *)(const void *)source);
        __m128 r;
        switch (predicate) {
            case 0u: r = _mm_cmpeq_ps(a, b); break;
            case 1u: r = _mm_cmplt_ps(a, b); break;
            case 2u: r = _mm_cmple_ps(a, b); break;
            case 3u: r = _mm_cmpunord_ps(a, b); break;
            case 4u: r = _mm_cmpneq_ps(a, b); break;
            case 5u: r = _mm_cmpnlt_ps(a, b); break;
            case 6u: r = _mm_cmpnle_ps(a, b); break;
            default: r = _mm_cmpord_ps(a, b); break;
        }
        _mm_storeu_ps((float *)(void *)destination, r);
    } else {
        const __m128d a = _mm_loadu_pd((const double *)(const void *)destination), b = _mm_loadu_pd((const double *)(const void *)source);
        __m128d r;
        switch (predicate) {
            case 0u: r = _mm_cmpeq_pd(a, b); break;
            case 1u: r = _mm_cmplt_pd(a, b); break;
            case 2u: r = _mm_cmple_pd(a, b); break;
            case 3u: r = _mm_cmpunord_pd(a, b); break;
            case 4u: r = _mm_cmpneq_pd(a, b); break;
            case 5u: r = _mm_cmpnlt_pd(a, b); break;
            case 6u: r = _mm_cmpnle_pd(a, b); break;
            default: r = _mm_cmpord_pd(a, b); break;
        }
        _mm_storeu_pd((double *)(void *)destination, r);
    }
}

static void sse_native_convert(unsigned name, uint8_t *destination, const uint8_t *source)
{
    /* CVTPS2PD and CVTDQ2PD read 8 bytes. */
    const __m128i input = name == CDISASM_X86_NAME_CVTPS2PD || name == CDISASM_X86_NAME_CVTDQ2PD ?
                              _mm_loadl_epi64((const __m128i *)(const void *)source) :
                              _mm_loadu_si128((const __m128i *)(const void *)source);
    __m128i result;
    switch (name) {
        case CDISASM_X86_NAME_CVTDQ2PS: result = _mm_castps_si128(_mm_cvtepi32_ps(input)); break;
        case CDISASM_X86_NAME_CVTDQ2PD: result = _mm_castpd_si128(_mm_cvtepi32_pd(input)); break;
        case CDISASM_X86_NAME_CVTPS2PD: result = _mm_castpd_si128(_mm_cvtps_pd(_mm_castsi128_ps(input))); break;
        case CDISASM_X86_NAME_CVTPD2PS: result = _mm_castps_si128(_mm_cvtpd_ps(_mm_castsi128_pd(input))); break;
        case CDISASM_X86_NAME_CVTPS2DQ: result = _mm_cvtps_epi32(_mm_castsi128_ps(input)); break;
        case CDISASM_X86_NAME_CVTTPS2DQ: result = _mm_cvttps_epi32(_mm_castsi128_ps(input)); break;
        case CDISASM_X86_NAME_CVTPD2DQ: result = _mm_cvtpd_epi32(_mm_castsi128_pd(input)); break;
        default: result = _mm_cvttpd_epi32(_mm_castsi128_pd(input)); break;
    }
    _mm_storeu_si128((__m128i *)(void *)destination, result);
}
#endif
