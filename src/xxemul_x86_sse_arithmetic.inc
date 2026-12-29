/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */

enum { SSE_SQRT = XXEMUL_PACKED128_SCALAR_MIN + 1, SSE_FMA };

#if defined(XXEMUL_PACKED128_SSE2)
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#define SSE_NOINLINE __declspec(noinline)
#pragma float_control(precise, on, push)
#pragma fenv_access(on)
#elif defined(__clang__)
#define SSE_NOINLINE __attribute__((noinline))
#pragma STDC FENV_ACCESS ON
#elif defined(__GNUC__)
#define SSE_NOINLINE __attribute__((noinline))
#pragma GCC push_options
#pragma GCC optimize ("rounding-math", "trapping-math", "fp-contract=off")
#else
#define SSE_NOINLINE
#endif

#if defined(XXEMUL_PACKED128_SSE2)
static SSE_NOINLINE unsigned sse_native_arithmetic(uint32_t control, unsigned operation, unsigned width,
                                                  unsigned lanes, uint8_t *destination, const uint8_t *source)
{
    const unsigned saved = _mm_getcsr();
    unsigned flags;
    _mm_setcsr(sse_host_control(control));
    if (lanes == 1u) {
        const uint64_t rhs = sse_read(source, width);
        if (operation == SSE_SQRT) sse_native_sqrt(destination, rhs, width);
        else {
            const uint64_t lhs = sse_read(destination, width);
            xxemul_packed128_scalar(operation, width == 4u, destination, rhs);
            /* The compiler can commute the add or multiply. */
            if ((operation == XXEMUL_PACKED128_SCALAR_ADD || operation == XXEMUL_PACKED128_SCALAR_MUL) &&
                (lhs & ~sse_sign(width)) > sse_infinity(width))
                sse_write(destination, width, lhs | (UINT64_C(1) << (sse_fraction_bits(width) - 1u)));
        }
    } else if (operation == SSE_SQRT) {
        if (width == 4u) {
            const __m128 value = _mm_loadu_ps((const float *)(const void *)source);
            _mm_storeu_ps((float *)(void *)destination, _mm_sqrt_ps(value));
        } else {
            const __m128d value = _mm_loadu_pd((const double *)(const void *)source);
            _mm_storeu_pd((double *)(void *)destination, _mm_sqrt_pd(value));
        }
    } else {
        static const uint8_t packed[][2] = {
            {XXEMUL_PACKED128_ADDPS, XXEMUL_PACKED128_ADDPD},
            {XXEMUL_PACKED128_SUBPS, XXEMUL_PACKED128_SUBPD},
            {XXEMUL_PACKED128_MULPS, XXEMUL_PACKED128_MULPD},
            {XXEMUL_PACKED128_DIVPS, XXEMUL_PACKED128_DIVPD},
            {XXEMUL_PACKED128_MAXPS, XXEMUL_PACKED128_MAXPD},
            {XXEMUL_PACKED128_MINPS, XXEMUL_PACKED128_MINPD}
        };
        sse_native_packed(packed[operation][width == 8u], destination, source);
    }
    flags = _mm_getcsr() & SSE_FLAGS;
    _mm_setcsr(saved);
    return flags;
}
#endif

/* The x87 integer engine already delivers a normalized significand with
 * guard and sticky bits. Round it once to the SSE format and apply the
 * SSE exception rules, which differ from x87 register writeback. */
static xxemul_x87_wide sse_wide(uint64_t magnitude, unsigned width, unsigned sign)
{
    const sse_finite value = sse_unpack(magnitude, width);
    xxemul_x87_wide result = {0u, 0u, 0, sign};
    if (value.significand) {
        const unsigned top = xxemul_x86_fast_highest_bit(value.significand);
        result.high = value.significand << (63u - top);
        result.exponent = value.scale + (int)top + XXEMUL_X87_BIAS;
    }
    return result;
}

static uint64_t sse_round_wide(uint32_t control, xxemul_x87_wide value, unsigned width, unsigned *flags)
{
    const int bias = width == 4u ? 127 : 1023;
    const unsigned precision = sse_fraction_bits(width) + 1u;
    const unsigned rounding = sse_rounding(control);
    const uint64_t sign = value.sign ? sse_sign(width) : 0u;
    unsigned raised = 0u;

    if (!value.high && !value.low) return sign;
    if (value.exponent <= XXEMUL_X87_BIAS - bias || value.exponent >= XXEMUL_X87_BIAS + bias) {
        unsigned full_flags = 0u;
        const xxemul_x87_finite full = xxemul_x87_round(value, precision, rounding, 0x7fffu, &full_flags);
        const int exponent = (int)(full.se & 0x7fffu) - XXEMUL_X87_BIAS;
        if (exponent > bias && !(control & (SSE_OVERFLOW << 7u))) {
            *flags |= SSE_OVERFLOW | (full_flags & SSE_INEXACT);
            return sign;
        }
        if (exponent < 1 - bias) {
            if (!(control & (SSE_UNDERFLOW << 7u))) {
                *flags |= SSE_UNDERFLOW | (full_flags & SSE_INEXACT);
                return sign;
            }
            if (control & SSE_FTZ) {
                *flags |= SSE_UNDERFLOW | SSE_INEXACT;
                return sign;
            }
        }
    }
    value.exponent += bias - XXEMUL_X87_BIAS;
    const xxemul_x87_finite result = xxemul_x87_round(value, precision, rounding, (unsigned)(2 * bias + 1), &raised);
    *flags |= raised & SSE_FLAGS;
    const uint64_t fraction = (result.significand & ~XXEMUL_X87_ONE_BIT) >> (64u - precision);
    return sign | ((uint64_t)(result.se & 0x7fffu) << (precision - 1u)) | fraction;
}

/* FMA retains both words of the unrounded product when aligning the
 * addend. Close cancellation can leave bits only in the low word. */
static xxemul_x87_wide sse_add_wide(xxemul_x87_wide a, xxemul_x87_wide b, unsigned rounding)
{
    if (!a.high && !b.high) {
        if (a.sign != b.sign) a.sign = rounding == 1u ? 0x8000u : 0u;
        return a;
    }
    if (!a.high) return b;
    if (!b.high) return a;
    if (a.exponent < b.exponent || (a.exponent == b.exponent &&
        (a.high < b.high || (a.high == b.high && a.low < b.low)))) {
        const xxemul_x87_wide swap = a;
        a = b;
        b = swap;
    }
    if (a.exponent != b.exponent) xxemul_x87_shift_right(&b, (unsigned)(a.exponent - b.exponent));
    if (a.sign == b.sign) {
        const uint64_t low = a.low + b.low, high = a.high + b.high;
        const unsigned carry = low < a.low;
        const int top = high < a.high || high + carry < high;
        a.high = high + carry;
        a.low = low;
        if (top) {
            xxemul_x87_shift_right(&a, 1u);
            a.high |= XXEMUL_X87_ONE_BIT;
            ++a.exponent;
        }
    } else {
        const uint64_t low = a.low - b.low;
        a.high -= b.high + (a.low < b.low);
        a.low = low;
        if (!a.high) {
            if (!a.low) {
                a.sign = rounding == 1u ? 0x8000u : 0u;
                return a;
            }
            a.high = a.low;
            a.low = 0u;
            a.exponent -= 64;
        }
        const unsigned shift = 63u - xxemul_x86_fast_highest_bit(a.high);
        if (shift) {
            a.high = (a.high << shift) | (a.low >> (64u - shift));
            a.low <<= shift;
            a.exponent -= (int)shift;
        }
    }
    return a;
}

static uint64_t sse_portable_arithmetic(uint32_t control, unsigned operation, unsigned width,
                                        uint64_t a, uint64_t b, uint64_t c, unsigned *flags)
{
    const uint64_t sign = sse_sign(width), infinity = sse_infinity(width);
    const uint64_t quiet = UINT64_C(1) << (sse_fraction_bits(width) - 1u);
    const unsigned rounding = sse_rounding(control);
    a = sse_daz(control, a, width);
    b = sse_daz(control, b, width);
    c = sse_daz(control, c, width);
    if (operation == XXEMUL_PACKED128_SCALAR_MIN || operation == XXEMUL_PACKED128_SCALAR_MAX) {
        const unsigned relation = sse_relation(control, a, b, width, 1, flags);
        const unsigned select_first = operation == XXEMUL_PACKED128_SCALAR_MIN ? SSE_LESS : SSE_GREATER;
        return relation == select_first ? a : b;
    }
    const uint64_t amag = a & ~sign, bmag = b & ~sign, cmag = c & ~sign;
    if (amag > infinity || bmag > infinity || cmag > infinity) {
        if ((amag > infinity && !(a & quiet)) || (bmag > infinity && !(b & quiet)) ||
            (cmag > infinity && !(c & quiet))) *flags |= SSE_INVALID;
        return (amag > infinity ? a : bmag > infinity ? b : c) | quiet;
    }

    /* Invalid and division by zero take priority over a denormal in the
     * other operand. An infinite numerator divided by zero is exact. */
    const uint64_t product_sign = (a ^ b) & sign;
    const int mul = operation == XXEMUL_PACKED128_SCALAR_MUL || operation == SSE_FMA;
    const int div = operation == XXEMUL_PACKED128_SCALAR_DIV;
    const int sqrt_op = operation == SSE_SQRT;
    const int sub = operation == XXEMUL_PACKED128_SCALAR_SUB;
    const int add = operation == XXEMUL_PACKED128_SCALAR_ADD || sub;
    const int product_inf = mul && (amag == infinity || bmag == infinity);
    if ((sqrt_op && (b & sign) && bmag) ||
        (product_inf && (!amag || !bmag || (cmag == infinity && product_sign != (c & sign)))) ||
        (div && ((!amag && !bmag) || (amag == infinity && bmag == infinity))) ||
        (add && amag == infinity && bmag == infinity && (product_sign != 0u) != sub)) {
        *flags |= SSE_INVALID;
        return sign | infinity | quiet;
    }
    if (div && !bmag && amag != infinity) {
        *flags |= SSE_ZERO_DIVIDE;
        return product_sign | infinity;
    }
    if (sse_denormal(amag, width) || sse_denormal(bmag, width) || sse_denormal(cmag, width))
        *flags |= SSE_DENORMAL;

    if (add && (amag == infinity || bmag == infinity)) return amag == infinity ? a : b ^ (sub ? sign : 0u);
    if (div && (amag == infinity || bmag == infinity)) return product_sign | (amag == infinity ? infinity : 0u);
    if (product_inf) return product_sign | infinity;
    if (cmag == infinity) return c;
    if (sqrt_op) {
        if (!bmag || bmag == infinity) return b;
        const xxemul_x87_wide input = sse_wide(bmag, width, 0u);
        return sse_round_wide(control, xxemul_x87_calculate_sqrt(input.high, input.exponent), width, flags);
    }

    const xxemul_x87_wide lhs = sse_wide(amag, width, a & sign ? 0x8000u : 0u);
    const xxemul_x87_wide rhs = sse_wide(bmag, width, b & sign ? 0x8000u : 0u);
    xxemul_x87_wide result;
    if (add) {
        result = xxemul_x87_calculate(lhs.high, lhs.exponent, lhs.sign, rhs.high, rhs.exponent, rhs.sign,
                                     sub ? XXEMUL_X87_SUB : XXEMUL_X87_ADD, rounding);
    } else {
        result = xxemul_x87_calculate(lhs.high, lhs.exponent, lhs.sign, rhs.high, rhs.exponent, rhs.sign,
                                     mul ? XXEMUL_X87_MUL : XXEMUL_X87_DIV, rounding);
        if (operation == SSE_FMA)
            result = sse_add_wide(result, sse_wide(cmag, width, c & sign ? 0x8000u : 0u), rounding);
    }
    return sse_round_wide(control, result, width, flags);
}

static xxemul_status xxemul_x86_sse_arithmetic(xxemul *e, unsigned operation, unsigned width, unsigned lanes,
                                               uint8_t *destination, const uint8_t *source)
{
    uint8_t result[16];
    unsigned flags = 0u;
    const uint32_t control = e->x86_mxcsr;
    memcpy(result, destination, 16u);
#if defined(XXEMUL_PACKED128_SSE2)
    if (xxemul_x86_sse_masked(e)) flags = sse_native_arithmetic(control, operation, width, lanes, result, source);
    else
#endif
    for (unsigned i = 0u; i < lanes; ++i) {
        const uint64_t a = operation == SSE_SQRT ? 0u : sse_read(destination + i * width, width);
        const uint64_t b = sse_read(source + i * width, width);
        sse_write(result + i * width, width, sse_portable_arithmetic(control, operation, width, a, b, 0u, &flags));
    }
    const xxemul_status status = xxemul_x86_sse_complete(e, flags);
    if (status == XXEMUL_STATUS_OK) memcpy(destination, result, lanes * width);
    return status;
}

enum { SSE_ADDSUB, SSE_HADD, SSE_HSUB, SSE_DOT };

#if defined(XXEMUL_PACKED128_SSE2)
enum { SSE_HOST_SSE3 = 0u, SSE_HOST_SSE41 = 19u, SSE_HOST_FMA = 12u };

static int sse_host_has(unsigned feature)
{
#if defined(_MSC_VER)
    int cpu[4];
    __cpuid(cpu, 1);
    if (feature != SSE_HOST_FMA) return ((unsigned)cpu[2] >> feature) & 1u;
    return (cpu[2] & 0x18001000) == 0x18001000 && (_xgetbv(0) & 6u) == 6u;
#else
    switch (feature) {
        case SSE_HOST_SSE3: return __builtin_cpu_supports("sse3") != 0;
        case SSE_HOST_SSE41: return __builtin_cpu_supports("sse4.1") != 0;
        default: return __builtin_cpu_supports("fma") != 0 && __builtin_cpu_supports("avx") != 0;
    }
#endif
}

#if defined(__clang__) || (defined(__GNUC__) && !defined(_MSC_VER))
__attribute__((target("sse3")))
#endif
static SSE_NOINLINE unsigned sse_native_horizontal(uint32_t control, unsigned operation, unsigned width,
                                                    const uint8_t *a, const uint8_t *b, uint8_t *result)
{
    const unsigned saved = _mm_getcsr();
    unsigned flags;
    _mm_setcsr(sse_host_control(control));
    if (width == 4u) {
        const __m128 lhs = _mm_loadu_ps((const float *)(const void *)a), rhs = _mm_loadu_ps((const float *)(const void *)b);
        const __m128 value = operation == SSE_ADDSUB ? _mm_addsub_ps(lhs, rhs) :
                             operation == SSE_HADD ? _mm_hadd_ps(lhs, rhs) : _mm_hsub_ps(lhs, rhs);
        _mm_storeu_ps((float *)(void *)result, value);
    } else {
        const __m128d lhs = _mm_loadu_pd((const double *)(const void *)a), rhs = _mm_loadu_pd((const double *)(const void *)b);
        const __m128d value = operation == SSE_ADDSUB ? _mm_addsub_pd(lhs, rhs) :
                              operation == SSE_HADD ? _mm_hadd_pd(lhs, rhs) : _mm_hsub_pd(lhs, rhs);
        _mm_storeu_pd((double *)(void *)result, value);
    }
    flags = _mm_getcsr() & SSE_FLAGS;
    _mm_setcsr(saved);
    return flags;
}

#if defined(__clang__) || (defined(__GNUC__) && !defined(_MSC_VER))
__attribute__((target("sse4.1")))
#endif
static SSE_NOINLINE unsigned sse_native_dot(uint32_t control, unsigned width, unsigned imm,
                                             const uint8_t *a, const uint8_t *b, uint8_t *result)
{
    uint8_t mask[16];
    for (unsigned i = 0u; i < 16u / width; ++i)
        memset(mask + i * width, imm & (16u << i) ? 0xff : 0, width);
    const __m128i active = _mm_loadu_si128((const __m128i *)(const void *)mask);
    const __m128i lhs = _mm_and_si128(active, _mm_loadu_si128((const __m128i *)(const void *)a));
    const __m128i rhs = _mm_and_si128(active, _mm_loadu_si128((const __m128i *)(const void *)b));
    const unsigned saved = _mm_getcsr();
    _mm_setcsr(sse_host_control(control));
    /* Zeroing both inputs skips disabled products even for NaNs. Keeping
     * all native outputs lets the caller mask them after checking flags. */
    if (width == 4u)
        _mm_storeu_ps((float *)(void *)result, _mm_dp_ps(_mm_castsi128_ps(lhs), _mm_castsi128_ps(rhs), 0xff));
    else
        _mm_storeu_pd((double *)(void *)result, _mm_dp_pd(_mm_castsi128_pd(lhs), _mm_castsi128_pd(rhs), 0x33));
    const unsigned flags = _mm_getcsr() & SSE_FLAGS;
    _mm_setcsr(saved);
    return flags;
}

#if defined(__clang__) || (defined(__GNUC__) && !defined(_MSC_VER))
__attribute__((target("avx,fma")))
#endif
static SSE_NOINLINE uint64_t sse_native_fma(uint32_t control, unsigned width, uint64_t a, uint64_t b, uint64_t c,
                                             int negate_product, int negate_addend, unsigned *flags)
{
    const __m128i x = _mm_loadl_epi64((const __m128i *)(const void *)&a);
    const __m128i y = _mm_loadl_epi64((const __m128i *)(const void *)&b);
    const __m128i z = _mm_loadl_epi64((const __m128i *)(const void *)&c);
    const unsigned saved = _mm_getcsr();
    uint64_t result = 0u;
    _mm_setcsr(sse_host_control(control));
    if (width == 4u) {
        const __m128 p = _mm_castsi128_ps(x), q = _mm_castsi128_ps(y), r = _mm_castsi128_ps(z);
        const __m128 value = negate_product ? (negate_addend ? _mm_fnmsub_ss(p, q, r) : _mm_fnmadd_ss(p, q, r)) :
                                              (negate_addend ? _mm_fmsub_ss(p, q, r) : _mm_fmadd_ss(p, q, r));
        _mm_store_ss((float *)(void *)&result, value);
    } else {
        const __m128d p = _mm_castsi128_pd(x), q = _mm_castsi128_pd(y), r = _mm_castsi128_pd(z);
        const __m128d value = negate_product ? (negate_addend ? _mm_fnmsub_sd(p, q, r) : _mm_fnmadd_sd(p, q, r)) :
                                               (negate_addend ? _mm_fmsub_sd(p, q, r) : _mm_fmadd_sd(p, q, r));
        _mm_store_sd((double *)(void *)&result, value);
    }
    *flags = _mm_getcsr() & SSE_FLAGS;
    _mm_setcsr(saved);
    return result;
}
#endif

static xxemul_status sse_dot_soft(xxemul *e, unsigned width, unsigned imm,
                                   const uint8_t *a, const uint8_t *b, uint8_t *result)
{
    const unsigned lanes = 16u / width;
    const uint32_t control = e->x86_mxcsr;
    uint64_t products[4] = {0u};
    unsigned flags = 0u;

    /* The products and each level of additions are separate exception
     * stages. A fault can report flags left by an earlier stage. */
    for (unsigned i = 0u; i < lanes; ++i)
        if (imm & (16u << i))
            products[i] = sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_MUL, width,
                                                   sse_read(a + i * width, width), sse_read(b + i * width, width), 0u, &flags);
    xxemul_status status = xxemul_x86_sse_complete(e, flags);
    if (status != XXEMUL_STATUS_OK) return status;

    flags = 0u;
    uint64_t dot = sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_ADD, width, products[0], products[1], 0u, &flags);
    if (lanes == 4u) {
        const uint64_t high = sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_ADD, width, products[2], products[3], 0u, &flags);
        status = xxemul_x86_sse_complete(e, flags);
        if (status != XXEMUL_STATUS_OK) return status;
        flags = 0u;
        dot = sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_ADD, width, dot, high, 0u, &flags);
    }
    status = xxemul_x86_sse_complete(e, flags);
    if (status == XXEMUL_STATUS_OK)
        for (unsigned i = 0u; i < lanes; ++i) sse_write(result + i * width, width, dot);
    return status;
}

static xxemul_status sse_horizontal(xxemul *e, unsigned operation, unsigned width, unsigned imm,
                                     const uint8_t *a, const uint8_t *b, uint8_t *result)
{
    const unsigned lanes = 16u / width;
    const uint32_t control = e->x86_mxcsr;
    unsigned flags = 0u;
    if (operation == SSE_DOT) {
        xxemul_status status;
#if defined(XXEMUL_PACKED128_SSE2)
        if (sse_host_has(SSE_HOST_SSE41)) {
            if (xxemul_x86_sse_masked(e)) status = xxemul_x86_sse_complete(e, sse_native_dot(control, width, imm, a, b, result));
            else {
                status = sse_dot_soft(e, width, imm, a, b, result);
                /* When the operation retires, use the native choice of
                 * NaN payload in each lane. The stages tracked traps. */
                if (status == XXEMUL_STATUS_OK) (void)sse_native_dot(control, width, imm, a, b, result);
            }
        } else
#endif
            status = sse_dot_soft(e, width, imm, a, b, result);
        if (status == XXEMUL_STATUS_OK)
            for (unsigned i = 0u; i < lanes; ++i)
                if (!(imm & (1u << i))) memset(result + i * width, 0, width);
        return status;
    }
#if defined(XXEMUL_PACKED128_SSE2)
    if (xxemul_x86_sse_masked(e) && sse_host_has(SSE_HOST_SSE3))
        return xxemul_x86_sse_complete(e, sse_native_horizontal(control, operation, width, a, b, result));
#endif
    for (unsigned i = 0u; i < lanes; ++i) {
        const uint8_t *lhs = a + i * width, *rhs = b + i * width;
        if (operation != SSE_ADDSUB) {
            lhs = (i < lanes / 2u ? a : b) + (2u * i % lanes) * width;
            rhs = lhs + width;
        }
        const unsigned scalar = operation == SSE_HADD || (operation == SSE_ADDSUB && (i & 1u)) ?
                                XXEMUL_PACKED128_SCALAR_ADD : XXEMUL_PACKED128_SCALAR_SUB;
        const uint64_t bits = sse_portable_arithmetic(control, scalar, width, sse_read(lhs, width), sse_read(rhs, width), 0u, &flags);
        sse_write(result + i * width, width, bits);
    }
    return xxemul_x86_sse_complete(e, flags);
}

static xxemul_status sse_fused(xxemul *e, unsigned width, uint8_t *destination, uint64_t a, uint64_t b, uint64_t c,
                                int negate_product, int negate_addend)
{
    const uint32_t control = e->x86_mxcsr;
    const uint64_t sign = sse_sign(width), infinity = sse_infinity(width);
    unsigned flags = 0u;
    uint64_t bits;
#if defined(XXEMUL_PACKED128_SSE2)
    if (xxemul_x86_sse_masked(e) && sse_host_has(SSE_HOST_FMA)) bits = sse_native_fma(control, width, a, b, c, negate_product, negate_addend, &flags);
    else
#endif
        bits = sse_portable_arithmetic(control, SSE_FMA, width,
                                       negate_product ? a ^ sign : a, b, negate_addend ? c ^ sign : c, &flags);
    /* The implementation can encode an equivalent FMA with a different
     * destination register. Preserve the guest operand's NaN payload. */
    const uint64_t nan = (a & ~sign) > infinity ? a : (b & ~sign) > infinity ? b : (c & ~sign) > infinity ? c : 0u;
    if (nan) bits = nan | (UINT64_C(1) << (sse_fraction_bits(width) - 1u));
    const xxemul_status status = xxemul_x86_sse_complete(e, flags);
    if (status == XXEMUL_STATUS_OK) sse_write(destination, width, bits);
    return status;
}

/* Preserve the interpreter's existing full-precision approximations. The
 * guest's rounding, flushing and exception flags do not affect them. */
static SSE_NOINLINE uint32_t sse_approximate(uint32_t bits, int reciprocal_sqrt)
{
    const uint32_t magnitude = bits & UINT32_C(0x7fffffff);
    if (magnitude > UINT32_C(0x7f800000)) return bits | UINT32_C(0x00400000);
    if (reciprocal_sqrt && magnitude && (bits & UINT32_C(0x80000000))) return UINT32_C(0xffc00000);
#if defined(XXEMUL_PACKED128_SSE2)
    const unsigned host_mxcsr = _mm_getcsr();
    _mm_setcsr(SSE_MASKS);
    const __m128 input = _mm_castsi128_ps(_mm_cvtsi32_si128((int32_t)bits));
    __m128 result;
    if (reciprocal_sqrt) {
        const __m128d widened = _mm_cvtss_sd(_mm_setzero_pd(), input);
        result = _mm_cvtsd_ss(_mm_setzero_ps(), _mm_div_sd(_mm_set_sd(1.0), _mm_sqrt_sd(widened, widened)));
    } else result = _mm_div_ss(_mm_set_ss(1.0f), input);
    bits = (uint32_t)_mm_cvtsi128_si32(_mm_castps_si128(result));
    _mm_setcsr(host_mxcsr);
#else
    fenv_t saved;
    (void)feholdexcept(&saved);
    (void)fesetround(FE_TONEAREST);
    float input;
    memcpy(&input, &bits, sizeof(input));
    volatile float result = reciprocal_sqrt ? (float)(1.0 / sqrt((double)input)) : 1.0f / input;
    const float rounded = result;
    memcpy(&bits, &rounded, sizeof(bits));
    (void)fesetenv(&saved);
#endif
    return bits;
}

#if defined(_MSC_VER) && !defined(__clang__)
#pragma fenv_access(off)
#pragma float_control(pop)
#elif defined(__clang__)
#pragma STDC FENV_ACCESS OFF
#elif defined(__GNUC__)
#pragma GCC pop_options
#endif

#undef SSE_NOINLINE
