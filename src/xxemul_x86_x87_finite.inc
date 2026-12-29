/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Common x87 operations work on the physical register file. */

#define XXEMUL_X87_ONE_BIT (UINT64_C(1) << 63u)
#define XXEMUL_X87_BIAS 16383

typedef struct {
    uint64_t significand;
    unsigned se;
} xxemul_x87_finite;

enum {
    XXEMUL_X87_ADD, XXEMUL_X87_SUB, XXEMUL_X87_RSUB,
    XXEMUL_X87_MUL, XXEMUL_X87_DIV, XXEMUL_X87_RDIV
};

static inline int xxemul_x87_nearest_control(const xxemul *emulator)
{
    /* Bit 8 selects 53 or 64 bits. Sticky flags do not affect masked arithmetic. */
    return (emulator->x87_control & 0x0e3fu) == 0x023fu;
}

static inline unsigned xxemul_x87_tag(const xxemul *emulator, unsigned slot)
{
    return (emulator->x87_tags >> (slot * 2u)) & 3u;
}

static inline void xxemul_x87_set_tag(xxemul *emulator, unsigned slot, unsigned tag)
{
    const unsigned shift = slot * 2u;
    emulator->x87_tags = (uint16_t)((emulator->x87_tags & ~(3u << shift)) | (tag << shift));
}

enum {
    XXEMUL_X87_IE = 1u, XXEMUL_X87_DE = 2u, XXEMUL_X87_ZE = 4u,
    XXEMUL_X87_OE = 8u, XXEMUL_X87_UE = 16u, XXEMUL_X87_PE = 32u,
    XXEMUL_X87_SF = 64u, XXEMUL_X87_C1 = 0x0200u,
    XXEMUL_X87_CONDITIONS = 0x4700u
};

typedef enum {
    XXEMUL_X87_ZERO, XXEMUL_X87_NORMAL, XXEMUL_X87_DENORMAL,
    XXEMUL_X87_INFINITY, XXEMUL_X87_QNAN, XXEMUL_X87_SNAN,
    XXEMUL_X87_UNSUPPORTED, XXEMUL_X87_EMPTY
} xxemul_x87_class;

#define XXEMUL_X87_QUIET_BIT (XXEMUL_X87_ONE_BIT >> 1u)

static const xxemul_x87_finite xxemul_x87_indefinite = {XXEMUL_X87_ONE_BIT | XXEMUL_X87_QUIET_BIT, 0xffffu};

static inline xxemul_x87_finite xxemul_x87_get_raw(const xxemul *emulator, unsigned slot)
{
    const uint8_t *raw = emulator->x87_raw[slot];
    const xxemul_x87_finite value = {xxemul_x86_fast_load(raw, 8u), (unsigned)xxemul_x86_fast_load(raw + 8u, 2u)};
    return value;
}

static inline xxemul_x87_class xxemul_x87_classify(xxemul_x87_finite value)
{
    const unsigned exponent = value.se & 0x7fffu;
    if (!exponent) return value.significand ? XXEMUL_X87_DENORMAL : XXEMUL_X87_ZERO;
    if (!(value.significand & XXEMUL_X87_ONE_BIT)) return XXEMUL_X87_UNSUPPORTED;
    if (exponent != 0x7fffu) return XXEMUL_X87_NORMAL;
    if (value.significand == XXEMUL_X87_ONE_BIT) return XXEMUL_X87_INFINITY;
    return value.significand & XXEMUL_X87_QUIET_BIT ? XXEMUL_X87_QNAN : XXEMUL_X87_SNAN;
}

static inline xxemul_x87_class xxemul_x87_class_at(const xxemul *emulator, unsigned slot, xxemul_x87_finite value)
{
    return xxemul_x87_tag(emulator, slot) == 3u ? XXEMUL_X87_EMPTY : xxemul_x87_classify(value);
}

static inline void xxemul_x87_put_raw(xxemul *emulator, unsigned slot, xxemul_x87_finite value)
{
    const xxemul_x87_class kind = xxemul_x87_classify(value);
    uint8_t *raw = emulator->x87_raw[slot];
    xxemul_x86_fast_store(raw, value.significand, 8u);
    xxemul_x86_fast_store(raw + 8u, value.se, 2u);
    xxemul_x87_set_tag(emulator, slot, kind == XXEMUL_X87_NORMAL ? 0u : kind == XXEMUL_X87_ZERO ? 1u : 2u);
}

static XXEMUL_ALWAYS_INLINE int xxemul_x87_get_finite(const xxemul *emulator, unsigned slot, xxemul_x87_finite *value)
{
    const uint8_t *raw = emulator->x87_raw[slot];
    const unsigned tag = xxemul_x87_tag(emulator, slot);
    unsigned exponent;
    if (tag > 1u) return 0;
    value->se = (unsigned)xxemul_x86_fast_load(raw + 8u, 2u);
    value->significand = xxemul_x86_fast_load(raw, 8u);
    exponent = value->se & 0x7fffu;
    return tag == 0u ? exponent != 0u && exponent != 0x7fffu && (value->significand >> 63u) != 0u :
                       exponent == 0u && value->significand == 0u;
}

static XXEMUL_ALWAYS_INLINE void xxemul_x87_put_finite(xxemul *emulator, unsigned slot, xxemul_x87_finite value)
{
    uint8_t *raw = emulator->x87_raw[slot];
    xxemul_x86_fast_store(raw, value.significand, 8u);
    xxemul_x86_fast_store(raw + 8u, value.se, 2u);
    xxemul_x87_set_tag(emulator, slot, value.significand == 0u ? 1u : 0u);
}

static XXEMUL_ALWAYS_INLINE void xxemul_x87_exchange(xxemul *emulator, unsigned index)
{
    const unsigned top = emulator->x87_top, other = (top + index) & 7u;
    const unsigned different = xxemul_x87_tag(emulator, top) ^ xxemul_x87_tag(emulator, other);
    uint8_t raw[10];
    emulator->x87_status &= 0xfdffu;
    if (top == other) return;
    memcpy(raw, emulator->x87_raw[top], sizeof(raw));
    memcpy(emulator->x87_raw[top], emulator->x87_raw[other], sizeof(raw));
    memcpy(emulator->x87_raw[other], raw, sizeof(raw));
    if (different) emulator->x87_tags ^= (uint16_t)((different << (top * 2u)) | (different << (other * 2u)));
}

static inline void xxemul_x87_pop_raw(xxemul *emulator, unsigned count)
{
    const unsigned top = emulator->x87_top;
    emulator->x87_tags |= (uint16_t)(3u << (top * 2u));
    if (count == 2u) emulator->x87_tags |= (uint16_t)(3u << (((top + 1u) & 7u) * 2u));
    emulator->x87_top = (uint8_t)((top + count) & 7u);
}

static inline int xxemul_x87_push_finite(xxemul *emulator, xxemul_x87_finite value)
{
    const unsigned slot = (emulator->x87_top + 7u) & 7u;
    if (xxemul_x87_tag(emulator, slot) != 3u) return 0;
    xxemul_x87_put_finite(emulator, slot, value);
    emulator->x87_top = (uint8_t)slot;
    return 1;
}

static inline int xxemul_x87_from_ieee(uint64_t bits, unsigned size, xxemul_x87_finite *value)
{
    unsigned exponent, sign;
    uint64_t mantissa;
    if (size == 4u) {
        exponent = (unsigned)(bits >> 23u) & 255u;
        if (exponent == 255u) return 0;
        sign = (unsigned)(bits >> 31u) << 15u;
        mantissa = (bits << 41u) >> 1u;
        if (exponent) exponent += XXEMUL_X87_BIAS - 127u;
    } else {
        exponent = (unsigned)(bits >> 52u) & 2047u;
        if (exponent == 2047u) return 0;
        sign = (unsigned)(bits >> 63u) << 15u;
        mantissa = (bits << 12u) >> 1u;
        if (exponent) exponent += XXEMUL_X87_BIAS - 1023u;
    }
    if (!exponent && mantissa) return 0;
    value->se = sign | exponent;
    value->significand = exponent ? XXEMUL_X87_ONE_BIT | mantissa : 0u;
    return 1;
}

static inline xxemul_x87_finite xxemul_x87_from_integer(uint64_t bits, uint8_t size)
{
    const uint64_t sign_bit = UINT64_C(1) << (size * 8u - 1u);
    const uint64_t extended = (bits ^ sign_bit) - sign_bit;
    const unsigned negative = (unsigned)(extended >> 63u);
    const uint64_t magnitude = negative ? 0u - extended : extended;
    xxemul_x87_finite value = {0u, 0u};
    if (magnitude) {
        const unsigned bit = xxemul_x86_fast_highest_bit(magnitude);
        value.significand = magnitude << (63u - bit);
        value.se = (negative << 15u) | (XXEMUL_X87_BIAS + bit);
    }
    return value;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x87_store_ieee_normal(const xxemul *emulator, unsigned size, uint64_t *bits, uint16_t *status)
{
    const unsigned fraction = size == 4u ? 23u : 52u;
    const unsigned max_exp = size == 4u ? 255u : 2047u;
    const uint64_t unit = UINT64_C(1) << (63u - fraction);
    xxemul_x87_finite value;
    uint64_t body = 0u;
    uint16_t flags = emulator->x87_status & 0xfdffu;
    if (!xxemul_x87_get_finite(emulator, emulator->x87_top, &value)) return 0;
    if (value.significand) {
        const int exponent = (int)(value.se & 0x7fffu) - XXEMUL_X87_BIAS + (int)(max_exp >> 1u);
        const uint64_t mantissa = (value.significand - XXEMUL_X87_ONE_BIT) >> (63u - fraction);
        const uint64_t tail = value.significand & (unit - 1u);
        const int up = tail > (unit >> 1u) || (tail == (unit >> 1u) && (mantissa & 1u));
        if (exponent <= 0 || exponent >= (int)max_exp) return 0;
        /* Adding the rounded fraction carries directly into the exponent. */
        body = ((uint64_t)exponent << fraction) + mantissa + (unsigned)up;
        if ((body >> fraction) == max_exp) return 0;
        flags |= (uint16_t)((up ? 0x0200u : 0u) | (tail ? 0x0020u : 0u));
    }
    *bits = ((uint64_t)(value.se >> 15u) << (size * 8u - 1u)) | body;
    *status = flags;
    return 1;
}

static inline uint64_t xxemul_x87_wide_multiply(uint64_t left, uint64_t right, uint64_t *low)
{
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    uint64_t high;
    *low = _umul128(left, right, &high);
    return high;
#elif defined(__SIZEOF_INT128__)
    const __uint128_t product = (__uint128_t)left * right;
    *low = (uint64_t)product;
    return (uint64_t)(product >> 64u);
#else
    const uint64_t a = (uint64_t)(uint32_t)left * (uint32_t)right;
    const uint64_t b = (uint64_t)(uint32_t)left * (right >> 32u);
    const uint64_t c = (left >> 32u) * (uint32_t)right;
    const uint64_t middle = (a >> 32u) + (uint32_t)b + (uint32_t)c;
    *low = (middle << 32u) | (uint32_t)a;
    return (left >> 32u) * (right >> 32u) + (b >> 32u) + (c >> 32u) + (middle >> 32u);
#endif
}

/* The quotient fits in one word. The divisor is a normalized significand. */
static inline uint64_t xxemul_x87_wide_divide(uint64_t high, uint64_t low, uint64_t divisor, uint64_t *remainder)
{
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    return _udiv128(high, low, divisor, remainder);
#elif defined(__SIZEOF_INT128__)
    const __uint128_t numerator = ((__uint128_t)high << 64u) | low;
    const uint64_t quotient = (uint64_t)(numerator / divisor);
    *remainder = (uint64_t)(numerator - (__uint128_t)quotient * divisor);
    return quotient;
#else
    uint64_t quotient = 0u;
    for (unsigned bit = 64u; bit != 0u; --bit) {
        const uint64_t carry = high >> 63u;
        high = (high << 1u) | (low >> 63u);
        low <<= 1u;
        quotient <<= 1u;
        if (carry || high >= divisor) {
            high -= divisor;
            quotient |= 1u;
        }
    }
    *remainder = high;
    return quotient;
#endif
}

/* The low word includes a sticky bit. One rounding decision serves both
 * guest precision settings and updates C1 and PE without losing sticky PE. */
static XXEMUL_ALWAYS_INLINE int xxemul_x87_round_finite(xxemul *emulator, unsigned slot, unsigned sign,
                                          int exponent, uint64_t high, uint64_t low, int pop)
{
    int up, inexact;
    if (high && (exponent <= 0 || exponent >= 0x7fff)) return 0;
    xxemul_x87_finite value = {high, sign};
    if (emulator->x87_control & 0x0100u) {
        up = low > XXEMUL_X87_ONE_BIT || (low == XXEMUL_X87_ONE_BIT && (high & 1u));
        inexact = low != 0u;
        value.significand += (unsigned)up;
    } else {
        const uint64_t fraction = high & 2047u;
        up = fraction > 1024u || (fraction == 1024u && ((high & 2048u) || low));
        inexact = (fraction | low) != 0u;
        value.significand = high - fraction + ((uint64_t)(unsigned)up << 11u);
    }
    if (up) {
        if (!value.significand) {
            value.significand = XXEMUL_X87_ONE_BIT;
            ++exponent;
        }
    }
    if (value.significand) {
        if (exponent <= 0 || exponent >= 0x7fff) return 0;
        value.se |= (unsigned)exponent;
    }
    emulator->x87_status = (uint16_t)((emulator->x87_status & 0xfdffu) |
                                     (up ? 0x0200u : 0u) | (inexact ? 0x0020u : 0u));
    xxemul_x87_put_finite(emulator, slot, value);
    if (pop) xxemul_x87_pop_raw(emulator, 1u);
    return 1;
}

typedef struct {
    uint64_t high, low;
    int exponent;
    unsigned sign;
} xxemul_x87_wide;

static XXEMUL_ALWAYS_INLINE xxemul_x87_wide xxemul_x87_calculate(uint64_t left_sig, int left_exp, unsigned left_sign,
                                                               uint64_t right_sig, int right_exp, unsigned right_sign,
                                                               unsigned op, unsigned rounding)
{
    uint64_t high = 0u, low = 0u;
    unsigned sign;
    int exponent = 0;
    sign = left_sign ^ right_sign;
    if (op <= XXEMUL_X87_RSUB) {
        const int subtract = (sign != 0u) != (op != XXEMUL_X87_ADD);
        unsigned distance;
        uint64_t aligned = 0u;
        if (left_exp < right_exp || (left_exp == right_exp && left_sig < right_sig)) {
            const uint64_t swap = left_sig;
            const int swap_exp = left_exp;
            left_sig = right_sig;
            right_sig = swap;
            left_exp = right_exp;
            right_exp = swap_exp;
            sign = right_sign ^ (op != XXEMUL_X87_ADD ? 0x8000u : 0u);
        } else sign = left_sign;
        exponent = left_exp;
        distance = (unsigned)(left_exp - right_exp);
        if (!distance) aligned = right_sig;
        else if (distance < 64u) {
            aligned = right_sig >> distance;
            low = right_sig << (64u - distance);
        } else if (distance == 64u) low = right_sig;
        else if (distance < 128u) {
            const unsigned shift = distance - 64u;
            low = (right_sig >> shift) | ((right_sig << (64u - shift)) != 0u);
        } else low = right_sig != 0u;
        if (subtract) {
            high = left_sig - aligned - (low != 0u);
            low = 0u - low;
            if (!high && !low) sign = rounding == 1u ? 0x8000u : 0u;
            else if (!(high >> 63u)) {
                /* Cancellation can move the entire result into the low word. */
                if (!high) {
                    high = low;
                    low = 0u;
                    exponent -= 64;
                }
                const unsigned shift = 63u - xxemul_x86_fast_highest_bit(high);
                if (shift) {
                    high = (high << shift) | (low >> (64u - shift));
                    low <<= shift;
                    exponent -= (int)shift;
                }
            }
        } else {
            high = left_sig + aligned;
            if (high < left_sig) {
                low = (high << 63u) | (low >> 1u) | (low & 1u);
                high = XXEMUL_X87_ONE_BIT | (high >> 1u);
                ++exponent;
            }
        }
    } else if (op == XXEMUL_X87_MUL) {
        if (left_sig && right_sig) {
            high = xxemul_x87_wide_multiply(left_sig, right_sig, &low);
            exponent = left_exp + right_exp - XXEMUL_X87_BIAS;
            if (high >> 63u) ++exponent;
            else {
                high = (high << 1u) | (low >> 63u);
                low <<= 1u;
            }
        }
    } else {
        uint64_t remainder;
        if (left_sig) {
            exponent = left_exp - right_exp + XXEMUL_X87_BIAS;
            if (left_sig >= right_sig) {
                high = xxemul_x87_wide_divide(left_sig >> 1u, left_sig << 63u, right_sig, &remainder);
            } else {
                high = xxemul_x87_wide_divide(left_sig, 0u, right_sig, &remainder);
                --exponent;
            }
            if (remainder) {
                const uint64_t distance = right_sig - remainder;
                low = remainder < distance ? 1u : XXEMUL_X87_ONE_BIT + (remainder > distance);
            }
        }
    }
    const xxemul_x87_wide result = {high, low, exponent, sign};
    return result;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x87_binary_finite_core(xxemul *emulator, unsigned slot,
                                                            xxemul_x87_finite right, unsigned op, int pop)
{
    xxemul_x87_finite left;
    xxemul_x87_wide result;
    if (!xxemul_x87_get_finite(emulator, slot, &left)) return 0;
    if (op == XXEMUL_X87_RSUB || op == XXEMUL_X87_RDIV) {
        const xxemul_x87_finite swap = left;
        left = right;
        right = swap;
    }
    if (op >= XXEMUL_X87_DIV && !right.significand) return 0;
    result = xxemul_x87_calculate(left.significand, (int)(left.se & 0x7fffu), left.se & 0x8000u,
                                  right.significand, (int)(right.se & 0x7fffu), right.se & 0x8000u, op, 0u);
    return xxemul_x87_round_finite(emulator, slot, result.sign, result.exponent, result.high, result.low, pop);
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x87_binary_finite(xxemul *emulator, unsigned slot,
                                                          xxemul_x87_finite right, unsigned operation, int pop)
{
    return xxemul_x87_nearest_control(emulator) && xxemul_x87_binary_finite_core(emulator, slot, right, operation, pop);
}

#if defined(_MSC_VER) && !defined(__clang__)
#pragma float_control(precise, on, push)
#pragma fenv_access(on)
#elif defined(__clang__)
#pragma STDC FENV_ACCESS ON
#elif defined(__GNUC__)
#pragma GCC push_options
#pragma GCC optimize ("rounding-math", "trapping-math", "fp-contract=off")
#endif
static XXEMUL_FAST_OUT_OF_LINE uint64_t xxemul_x87_sqrt_seed(uint64_t high)
{
    /* A flat x86 loop can be running with the guest's MXCSR. The seed
     * must neither depend on that rounding mode nor add guest flags. */
#if defined(XXEMUL_PACKED128_SSE2)
    const unsigned saved = _mm_getcsr();
    _mm_setcsr(0x1f80u);
#else
    fenv_t saved;
    (void)feholdexcept(&saved);
    (void)fesetround(FE_TONEAREST);
#endif
    const double seed = sqrt((double)high * (1.0 / 4611686018427387904.0)) *
                        9223372036854775808.0 + 8192.0;
    const uint64_t root = seed >= 18446744073709551616.0 ? UINT64_MAX : (uint64_t)seed;
#if defined(XXEMUL_PACKED128_SSE2)
    _mm_setcsr(saved);
#else
    (void)fesetenv(&saved);
#endif
    return root;
}
#if defined(_MSC_VER) && !defined(__clang__)
#pragma fenv_access(off)
#pragma float_control(pop)
#elif defined(__clang__)
#pragma STDC FENV_ACCESS OFF
#elif defined(__GNUC__)
#pragma GCC pop_options
#endif

static inline xxemul_x87_wide xxemul_x87_calculate_sqrt(uint64_t significand, int exponent)
{
    uint64_t high, low, root, remainder;
    exponent -= XXEMUL_X87_BIAS;
    if (exponent % 2) {
        high = significand;
        low = 0u;
        --exponent;
    } else {
        high = significand >> 1u;
        low = significand << 63u;
    }
    /* A binary64 seed with an upward margin makes one integer Newton step
     * sufficient. Check the square in full before making the rounding decision. */
    root = xxemul_x87_sqrt_seed(high);
    if (high < root) {
        const uint64_t quotient = xxemul_x87_wide_divide(high, low, root, &remainder);
        if (quotient < root) root -= ((root - quotient) + 1u) >> 1u;
    }
    uint64_t square_low;
    uint64_t square_high = xxemul_x87_wide_multiply(root, root, &square_low);
    if (square_high > high || (square_high == high && square_low > low)) {
        --root;
        square_high = xxemul_x87_wide_multiply(root, root, &square_low);
    }
    remainder = low - square_low;
    const uint64_t remainder_high = high - square_high - (low < square_low);
    const xxemul_x87_wide result = {
        root, remainder_high || remainder > root ? XXEMUL_X87_ONE_BIT + 1u : remainder != 0u,
        exponent / 2 + XXEMUL_X87_BIAS, 0u
    };
    return result;
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x87_sqrt_finite(xxemul *emulator)
{
    const unsigned slot = emulator->x87_top;
    xxemul_x87_finite input;
    if (!xxemul_x87_nearest_control(emulator) || !xxemul_x87_get_finite(emulator, slot, &input)) return 0;
    if (!input.significand) {
        emulator->x87_status &= 0xfdffu;
        return 1;
    }
    if (input.se & 0x8000u) return 0;
    const xxemul_x87_wide result = xxemul_x87_calculate_sqrt(input.significand, (int)input.se);
    return xxemul_x87_round_finite(emulator, slot, 0u, result.exponent, result.high, result.low, 0);
}

static inline unsigned xxemul_x87_finite_conditions(xxemul_x87_finite left, xxemul_x87_finite right)
{
    const unsigned ls = left.se >> 15u, rs = right.se >> 15u;
    if ((!left.significand && !right.significand) ||
        (left.se == right.se && left.significand == right.significand)) return 0x4000u;
    const int less_magnitude = (left.se & 0x7fffu) < (right.se & 0x7fffu) ||
                               (left.se == right.se && left.significand < right.significand);
    return (ls != rs ? ls != 0u : less_magnitude != (ls != 0u)) ? 0x0100u : 0u;
}

static inline int xxemul_x87_compare_finite(xxemul *emulator, xxemul_x87_finite right, unsigned pops)
{
    xxemul_x87_finite left;
    if (!xxemul_x87_get_finite(emulator, emulator->x87_top, &left)) return 0;
    emulator->x87_status = (uint16_t)((emulator->x87_status & 0xb8ffu) | xxemul_x87_finite_conditions(left, right));
    if (pops) xxemul_x87_pop_raw(emulator, pops);
    return 1;
}

static inline int xxemul_x87_integer_store(const xxemul *emulator, uint8_t size, int truncate,
                                           uint64_t *bits, uint16_t *status)
{
    const unsigned rounding = truncate ? 3u : (emulator->x87_control >> 10u) & 3u;
    const uint64_t bound = UINT64_C(1) << (size * 8u - 1u);
    xxemul_x87_finite value;
    uint64_t magnitude = 0u, tail = 0u, half = 0u;
    int up = 0;
    if ((emulator->x87_control & 0x023fu) != 0x023fu || (rounding != 0u && rounding != 3u) ||
        !xxemul_x87_get_finite(emulator, emulator->x87_top, &value)) return 0;
    if (value.significand) {
        const int shift = XXEMUL_X87_BIAS + 63 - (int)(value.se & 0x7fffu);
        if (shift < 0) return 0;
        if (shift == 0) magnitude = value.significand;
        else if (shift < 64) {
            magnitude = value.significand >> shift;
            tail = value.significand & ((UINT64_C(1) << shift) - 1u);
            half = UINT64_C(1) << (shift - 1);
        } else {
            tail = value.significand;
            if (shift == 64) half = XXEMUL_X87_ONE_BIT;
        }
        up = rounding == 0u && half && (tail > half || (tail == half && (magnitude & 1u)));
        magnitude += (unsigned)up;
    }
    if (magnitude > bound || (magnitude == bound && !(value.se & 0x8000u))) return 0;
    *bits = value.se & 0x8000u ? 0u - magnitude : magnitude;
    *status = (uint16_t)((emulator->x87_status & 0xfdffu) | (tail ? 0x0020u : 0u) | (up ? 0x0200u : 0u));
    return 1;
}

static int xxemul_x86_fast_x87_register(const cdisasm_x86_operand *operand)
{
    return operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_ST0 && operand->reg <= CDISASM_X86_REG_ST7;
}

static unsigned xxemul_x87_binary_operation(cdisasm_x86_name_id name)
{
    switch (name) {
        case CDISASM_X86_NAME_FADD: case CDISASM_X86_NAME_FADDP: case CDISASM_X86_NAME_FIADD: return XXEMUL_X87_ADD;
        case CDISASM_X86_NAME_FSUB: case CDISASM_X86_NAME_FSUBP: case CDISASM_X86_NAME_FISUB: return XXEMUL_X87_SUB;
        case CDISASM_X86_NAME_FSUBR: case CDISASM_X86_NAME_FSUBRP: case CDISASM_X86_NAME_FISUBR: return XXEMUL_X87_RSUB;
        case CDISASM_X86_NAME_FMUL: case CDISASM_X86_NAME_FMULP: case CDISASM_X86_NAME_FIMUL: return XXEMUL_X87_MUL;
        case CDISASM_X86_NAME_FDIV: case CDISASM_X86_NAME_FDIVP: case CDISASM_X86_NAME_FIDIV: return XXEMUL_X87_DIV;
        default: return XXEMUL_X87_RDIV;
    }
}

static int xxemul_x87_binary_pops(cdisasm_x86_name_id name)
{
    switch (name) {
        case CDISASM_X86_NAME_FADDP: case CDISASM_X86_NAME_FMULP:
        case CDISASM_X86_NAME_FSUBP: case CDISASM_X86_NAME_FSUBRP:
        case CDISASM_X86_NAME_FDIVP: case CDISASM_X86_NAME_FDIVRP: return 1;
        default: return 0;
    }
}

static inline int xxemul_x87_simple_finite(xxemul *emulator, cdisasm_x86_name_id name)
{
    const unsigned top = emulator->x87_top;
    if ((emulator->x87_control & 0x003fu) != 0x003fu) return 0;
    switch (name) {
        case CDISASM_X86_NAME_FLD1: case CDISASM_X86_NAME_FLDZ: {
            const int one = name == CDISASM_X86_NAME_FLD1;
            const xxemul_x87_finite value = {one ? XXEMUL_X87_ONE_BIT : 0u, one ? XXEMUL_X87_BIAS : 0u};
            if (!xxemul_x87_push_finite(emulator, value)) return 0;
            break;
        }
        case CDISASM_X86_NAME_FABS: case CDISASM_X86_NAME_FCHS:
            if (xxemul_x87_tag(emulator, top) >= 2u) return 0;
            if (name == CDISASM_X86_NAME_FABS) emulator->x87_raw[top][9] &= 0x7fu;
            else emulator->x87_raw[top][9] ^= 0x80u;
            break;
        case CDISASM_X86_NAME_FINCSTP: case CDISASM_X86_NAME_FDECSTP:
            emulator->x87_top = (uint8_t)((top + (name == CDISASM_X86_NAME_FINCSTP ? 1u : 7u)) & 7u);
            break;
        case CDISASM_X86_NAME_FSQRT: return xxemul_x87_sqrt_finite(emulator);
        default: return 0;
    }
    emulator->x87_status &= 0xfdffu;
    return 1;
}

static inline int xxemul_x87_load_finite(xxemul *emulator, uint64_t bits, uint8_t size, int integer)
{
    xxemul_x87_finite value;
    if ((emulator->x87_control & 0x003fu) != 0x003fu) return 0;
    if (integer) value = xxemul_x87_from_integer(bits, size);
    else if (!xxemul_x87_from_ieee(bits, size, &value)) return 0;
    if (!xxemul_x87_push_finite(emulator, value)) return 0;
    emulator->x87_status &= 0xfdffu;
    return 1;
}

static XXEMUL_ALWAYS_INLINE int xxemul_x87_copy_register(xxemul *emulator, cdisasm_x86_name_id name, unsigned index)
{
    int load = name == CDISASM_X86_NAME_FLD;
    unsigned top = emulator->x87_top;
    unsigned other, source, dest;

    other = (top + index) & 7u;
    source = load ? other : top;
    dest = load ? (top + 7u) & 7u : other;
    if (((emulator->x87_tags >> (source * 2u)) & 3u) == 3u) return 0;
    if (load && ((emulator->x87_tags >> (dest * 2u)) & 3u) != 3u) return 0;
    if (dest != source) {
        unsigned tag = (emulator->x87_tags >> (source * 2u)) & 3u;
        memcpy(emulator->x87_raw[dest], emulator->x87_raw[source], sizeof(emulator->x87_raw[dest]));
        emulator->x87_tags = (uint16_t)((emulator->x87_tags & ~(3u << (dest * 2u))) | (tag << (dest * 2u)));
    }
    if (load) emulator->x87_top = (uint8_t)dest;
    else if (name == CDISASM_X86_NAME_FSTP) {
        emulator->x87_tags |= (uint16_t)(3u << (top * 2u));
        emulator->x87_top = (uint8_t)((top + 1u) & 7u);
    }
    emulator->x87_status &= 0xfdffu;
    return 1;
}

#include "xxemul_x86_x87_raw.inc"
