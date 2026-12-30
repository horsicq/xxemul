/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

/* Libm uses binary64. Keep the conversions local to the values consumed and
 * produced by the instruction so the rest of the register file stays intact. */
static double xxemul_x87_to_double(xxemul_x87_finite value)
{
    const unsigned exponent = value.se & 0x7fffu;
    const int power = (int)(exponent ? exponent : 1u) - XXEMUL_X87_BIAS - 63;
    const double magnitude = ldexp((double)value.significand, power);
    return value.se & 0x8000u ? -magnitude : magnitude;
}

static xxemul_x87_finite xxemul_x87_from_double(double value)
{
    uint64_t bits;
    unsigned flags = 0u;
    memcpy(&bits, &value, sizeof(bits));
    return xxemul_x87_unpack_ieee(bits, 8u, &flags);
}

int xxemul_x87_read_double(const xxemul *emulator, unsigned index, double *value)
{
    const unsigned slot = (emulator->x87_top + index) & 7u;
    const xxemul_x87_finite raw = xxemul_x87_get_raw(emulator, slot);
    const xxemul_x87_class kind = xxemul_x87_class_at(emulator, slot, raw);
    if (kind == XXEMUL_X87_EMPTY) return 0;
    if (kind >= XXEMUL_X87_INFINITY) {
        uint64_t bits = ((uint64_t)(raw.se >> 15u) << 63u) | UINT64_C(0x7ff0000000000000) |
                        ((raw.significand & ~XXEMUL_X87_ONE_BIT) >> 11u);
        if (kind == XXEMUL_X87_UNSUPPORTED) bits = UINT64_C(0xfff8000000000000);
        else if (kind == XXEMUL_X87_SNAN) bits |= 1u;
        memcpy(value, &bits, sizeof(bits));
    } else {
        *value = xxemul_x87_to_double(raw);
    }
    return 1;
}

void xxemul_x87_push_extended(xxemul *emulator, uint64_t significand, unsigned se)
{
    const xxemul_x87_finite raw = {significand, se};
    const unsigned slot = (emulator->x87_top + 7u) & 7u;
    xxemul_x87_put_raw(emulator, slot, raw);
    emulator->x87_top = (uint8_t)slot;
}

/* The CRT has already checked the required source and destination tags. */
void xxemul_x87_write_double(xxemul *emulator, double value, int replace_pair)
{
    const unsigned slot = (emulator->x87_top + (replace_pair ? 1u : 7u)) & 7u;
    if (replace_pair) xxemul_x87_pop_raw(emulator, 1u);
    xxemul_x87_put_raw(emulator, slot, xxemul_x87_from_double(value));
    emulator->x87_top = (uint8_t)slot;
}

static const xxemul_x87_finite xxemul_x87_transcendental_one = {XXEMUL_X87_ONE_BIT, XXEMUL_X87_BIAS};

/* The next term is too small to affect nearest rounding, but tells the
 * directed rounding modes which side of the stored value the result lies on. */
static xxemul_x87_wide xxemul_x87_just_below(xxemul_x87_finite value)
{
    const int exponent = xxemul_x87_normalize(&value);
    const int boundary = value.significand == XXEMUL_X87_ONE_BIT;
    const xxemul_x87_wide wide = {
        boundary ? UINT64_MAX : value.significand - 1u, UINT64_MAX,
        exponent - boundary, value.se & 0x8000u
    };
    return wide;
}

static xxemul_x87_finite xxemul_x87_trig(xxemul_x87_finite x, cdisasm_x86_name_id name,
                                         unsigned rounding, unsigned *flags, xxemul_x87_finite *pushed)
{
    const int tangent = name == CDISASM_X86_NAME_FPTAN;
    const int cosine = name == CDISASM_X86_NAME_FCOS;
    const int pair = name == CDISASM_X86_NAME_FSINCOS;
    const unsigned exponent = x.se & 0x7fffu;
    const xxemul_x87_finite unit = xxemul_x87_transcendental_one;
    *pushed = unit;
    if (!x.significand) return cosine ? unit : x;
    *flags |= XXEMUL_X87_PE;
    if (exponent < XXEMUL_X87_BIAS - 1022u) {
        if (cosine || pair) {
            unsigned cosine_flags = 0u;
            *pushed = xxemul_x87_round(xxemul_x87_just_below(unit), 64u, rounding, 0x7fffu, &cosine_flags);
            if (cosine) {
                *flags |= cosine_flags;
                return *pushed;
            }
        }
        if (!tangent) return xxemul_x87_round(xxemul_x87_just_below(x), 64u, rounding, 0x7fffu, flags);
        const uint64_t original = x.significand;
        const int normalized = xxemul_x87_normalize(&x);
        const int denormal = normalized < 1;
        /* FPTAN returns the tiny normal argument itself. Denormal results
         * also signal underflow, even when rounding restores the argument. */
        const xxemul_x87_wide wide = {x.significand, denormal && original > 1u ? 1u : 0u,
                                     normalized, x.se & 0x8000u};
        if (denormal) *flags |= XXEMUL_X87_UE;
        return xxemul_x87_round(wide, 64u, rounding, 0x7fffu, flags);
    }
    const double input = xxemul_x87_to_double(x);
    if (pair) *pushed = xxemul_x87_from_double(cos(input));
    return xxemul_x87_from_double(tangent ? tan(input) : cosine ? cos(input) : sin(input));
}

static xxemul_x87_wide xxemul_x87_scale_transcendental(xxemul_x87_finite x, xxemul_x87_wide factor)
{
    const int exponent = xxemul_x87_normalize(&x);
    uint64_t tail, low;
    uint64_t high = xxemul_x87_wide_multiply(x.significand, factor.high, &low);
    const uint64_t middle = xxemul_x87_wide_multiply(x.significand, factor.low, &tail);
    low += middle;
    high += low < middle;
    factor.exponent += exponent - XXEMUL_X87_BIAS + 1;
    if (!(high & XXEMUL_X87_ONE_BIT)) {
        high = (high << 1u) | (low >> 63u);
        low = (low << 1u) | (tail >> 63u);
        --factor.exponent;
    }
    const xxemul_x87_wide result = {high, low | 1u, factor.exponent, x.se & 0x8000u};
    return result;
}

static xxemul_x87_finite xxemul_x87_exp2_minus_one(xxemul_x87_finite x, xxemul_x87_class xc,
                                                  unsigned rounding, unsigned *flags)
{
    if (xc == XXEMUL_X87_ZERO) return x;
    if (xc == XXEMUL_X87_INFINITY) {
        const xxemul_x87_finite minus_one = {XXEMUL_X87_ONE_BIT, 0x8000u | XXEMUL_X87_BIAS};
        return x.se & 0x8000u ? minus_one : x;
    }
    *flags |= XXEMUL_X87_PE;
    if (x.se == XXEMUL_X87_BIAS && x.significand == XXEMUL_X87_ONE_BIT) *flags |= XXEMUL_X87_C1;
    if ((x.se & 0x7fffu) < XXEMUL_X87_BIAS - 1022u) {
        /* For very small x, x * ln(2) gives the extended-precision result
         * without losing the input to binary64 underflow. */
        const xxemul_x87_wide ln2 = {UINT64_C(0xb17217f7d1cf79ab), UINT64_C(0xc9e3b39803f2f6af),
                                     XXEMUL_X87_BIAS - 1, 0u};
        return xxemul_x87_round(xxemul_x87_scale_transcendental(x, ln2), 64u, rounding, 0x7fffu, flags);
    }
    return xxemul_x87_from_double(expm1(xxemul_x87_to_double(x) * 0.69314718055994530942));
}

static xxemul_x87_finite xxemul_x87_pi_fraction(unsigned quarters, unsigned sign, unsigned rounding, unsigned *flags)
{
    /* A 128-bit significand includes the discarded bits needed to round the
     * exact quadrant constants regardless of the host's long double format. */
    const xxemul_x87_wide wide = {
        quarters == 3u ? UINT64_C(0x96cbe3f9990e91a7) : UINT64_C(0xc90fdaa22168c234),
        quarters == 3u ? UINT64_C(0x9394c9e8a0a5159d) : UINT64_C(0xc4c6628b80dc1cd1),
        XXEMUL_X87_BIAS + (quarters >= 3u) - (quarters == 1u), sign
    };
    return xxemul_x87_round(wide, 64u, rounding, 0x7fffu, flags);
}

static xxemul_x87_finite xxemul_x87_atan(xxemul_x87_finite x, xxemul_x87_class xc,
                                         xxemul_x87_finite y, xxemul_x87_class yc,
                                         unsigned rounding, unsigned *flags)
{
    const unsigned sign = y.se & 0x8000u;
    const int negative_x = (x.se & 0x8000u) != 0u;
    const xxemul_x87_finite zero = {0u, sign};
    if (xc == XXEMUL_X87_INFINITY && yc == XXEMUL_X87_INFINITY)
        return xxemul_x87_pi_fraction(negative_x ? 3u : 1u, sign, rounding, flags);
    if (yc == XXEMUL_X87_ZERO || xc == XXEMUL_X87_INFINITY)
        return negative_x ? xxemul_x87_pi_fraction(4u, sign, rounding, flags) : zero;
    if (xc == XXEMUL_X87_ZERO || yc == XXEMUL_X87_INFINITY)
        return xxemul_x87_pi_fraction(2u, sign, rounding, flags);

    *flags |= XXEMUL_X87_PE;
    const unsigned x_exponent = x.se & 0x7fffu, y_exponent = y.se & 0x7fffu;
    if (x_exponent >= XXEMUL_X87_BIAS - 1022u && x_exponent <= XXEMUL_X87_BIAS + 1023u &&
        y_exponent >= XXEMUL_X87_BIAS - 1022u && y_exponent <= XXEMUL_X87_BIAS + 1023u)
        return xxemul_x87_from_double(atan2(xxemul_x87_to_double(y), xxemul_x87_to_double(x)));
    const int xe = xxemul_x87_normalize(&x), ye = xxemul_x87_normalize(&y);
    if (ye - xe > 64) return xxemul_x87_pi_fraction(2u, sign, rounding, flags);
    if (xe - ye > 64) {
        if (negative_x) return xxemul_x87_pi_fraction(4u, sign, rounding, flags);
        xxemul_x87_wide quotient = xxemul_x87_calculate(y.significand, ye, sign, x.significand, xe,
                                                       0u, XXEMUL_X87_DIV, rounding);
        /* atan(r) lies just below the quotient. A quotient exactly at a
         * rounding boundary must be rounded from that side. */
        if (!(quotient.low & 1u)) {
            if (quotient.low) --quotient.low;
            else {
                const int boundary = quotient.high == XXEMUL_X87_ONE_BIT;
                quotient.high = boundary ? UINT64_MAX : quotient.high - 1u;
                quotient.low = UINT64_MAX;
                quotient.exponent -= boundary;
            }
        }
        return xxemul_x87_round(quotient, 64u, rounding, 0x7fffu, flags);
    }
    /* A common power-of-two scale preserves the quadrant even if both
     * operands would convert to zeros or infinities. */
    if (xe == ye && x.significand == y.significand)
        return xxemul_x87_pi_fraction(negative_x ? 3u : 1u, sign, rounding, flags);
    x.se = (x.se & 0x8000u) | XXEMUL_X87_BIAS;
    y.se = sign | (unsigned)(XXEMUL_X87_BIAS + ye - xe);
    return xxemul_x87_from_double(atan2(xxemul_x87_to_double(y), xxemul_x87_to_double(x)));
}

static xxemul_x87_finite xxemul_x87_log(xxemul_x87_finite x, xxemul_x87_class xc,
                                        xxemul_x87_finite y, xxemul_x87_class yc, int plus_one,
                                        unsigned rounding, unsigned masks, unsigned *flags)
{
    const unsigned exponent = x.se & 0x7fffu;
    const int negative_x = (x.se & 0x8000u) != 0u;
    const int one = exponent == XXEMUL_X87_BIAS && x.significand == XXEMUL_X87_ONE_BIT;
    const unsigned log_sign = (plus_one ? negative_x : exponent < XXEMUL_X87_BIAS) ? 0x8000u : 0u;
    const unsigned sign = (y.se & 0x8000u) ^ log_sign;
    const xxemul_x87_finite zero = {0u, sign};
    if ((!plus_one && negative_x && xc != XXEMUL_X87_ZERO) ||
        (xc == XXEMUL_X87_INFINITY && (negative_x || yc == XXEMUL_X87_ZERO)) ||
        (xc == XXEMUL_X87_ZERO && (plus_one ? yc == XXEMUL_X87_INFINITY : yc == XXEMUL_X87_ZERO)) ||
        (!plus_one && one && yc == XXEMUL_X87_INFINITY)) {
        *flags = XXEMUL_X87_IE;
        return xxemul_x87_indefinite;
    }
    if (!plus_one && xc == XXEMUL_X87_ZERO) {
        *flags = yc == XXEMUL_X87_INFINITY ? 0u : XXEMUL_X87_ZE;
        return xxemul_x87_infinity(sign);
    }
    if (xc == XXEMUL_X87_INFINITY || yc == XXEMUL_X87_INFINITY) return xxemul_x87_infinity(sign);
    if (yc == XXEMUL_X87_ZERO || (plus_one ? xc == XXEMUL_X87_ZERO : one)) return zero;
    if (*flags & ~masks & XXEMUL_X87_DE) return zero;

    *flags |= XXEMUL_X87_PE;
    if (plus_one && negative_x && exponent >= XXEMUL_X87_BIAS) return x;
    if (plus_one && exponent < XXEMUL_X87_BIAS - 1022u) {
        const xxemul_x87_wide log2e = {UINT64_C(0xb8aa3b295c17f0bb), UINT64_C(0xbe87fed0691d3e88),
                                       XXEMUL_X87_BIAS, 0u};
        xxemul_x87_wide factor = xxemul_x87_scale_transcendental(x, log2e);
        factor = xxemul_x87_scale_transcendental(y, factor);
        factor.sign = sign;
        return xxemul_x87_round(factor, 64u, rounding, 0x7fffu, flags);
    }
    const unsigned y_exponent = y.se & 0x7fffu;
    const int ordinary_x = exponent >= XXEMUL_X87_BIAS - 1022u && exponent <= XXEMUL_X87_BIAS + 1023u;
    const int ordinary_y = y_exponent >= XXEMUL_X87_BIAS - 1022u && y_exponent <= XXEMUL_X87_BIAS + 1023u;
    double logarithm;
    if (!ordinary_x || (plus_one && !ordinary_y && exponent >= XXEMUL_X87_BIAS + 63u)) {
        const int xe = xxemul_x87_normalize(&x);
        logarithm = log2(ldexp((double)x.significand, -63)) + (double)(xe - XXEMUL_X87_BIAS);
    } else {
        const double input = xxemul_x87_to_double(x);
        if (plus_one && !ordinary_y && input == -1.0) {
            /* The raw argument is above -1, but conversion hid the gap.
             * Recover 1+x at its original binary exponent. */
            logarithm = log2(ldexp((double)(0u - x.significand), -64));
        } else logarithm = plus_one ? log1p(input) * 1.44269504088896340736 : log2(input);
    }
    if (ordinary_x && ordinary_y)
        return xxemul_x87_from_double(xxemul_x87_to_double(y) * logarithm);
    const xxemul_x87_finite log_value = xxemul_x87_from_double(logarithm);
    const int ye = xxemul_x87_normalize(&y);
    const xxemul_x87_wide wide = xxemul_x87_calculate(y.significand, ye, y.se & 0x8000u, log_value.significand,
                                                     (int)(log_value.se & 0x7fffu), log_value.se & 0x8000u,
                                                     XXEMUL_X87_MUL, rounding);
    const xxemul_x87_finite result = xxemul_x87_round(wide, 64u, rounding, 0x7fffu, flags);
    if (wide.high && !(result.se & 0x7fffu)) *flags |= XXEMUL_X87_UE;
    return result;
}

static xxemul_status xxemul_x87_transcendental(xxemul *emulator, cdisasm_x86_name_id name)
{
    const int logarithm = name == CDISASM_X86_NAME_FYL2X || name == CDISASM_X86_NAME_FYL2XP1;
    const int binary = logarithm || name == CDISASM_X86_NAME_FPATAN;
    const int push = name == CDISASM_X86_NAME_FSINCOS || name == CDISASM_X86_NAME_FPTAN;
    const int trig = push || name == CDISASM_X86_NAME_FSIN || name == CDISASM_X86_NAME_FCOS;
    const unsigned top = emulator->x87_top, other = (top + 1u) & 7u, dest = (top + 7u) & 7u;
    const xxemul_x87_finite zero = {0u, 0u};
    const xxemul_x87_finite x = xxemul_x87_get_raw(emulator, top);
    const xxemul_x87_finite y = binary ? xxemul_x87_get_raw(emulator, other) : zero;
    const xxemul_x87_class xc = xxemul_x87_class_at(emulator, top, x);
    const xxemul_x87_class yc = binary ? xxemul_x87_class_at(emulator, other, y) : XXEMUL_X87_ZERO;
    const unsigned replace = XXEMUL_X87_C1 | (trig ? 0x0400u : 0u);
    const unsigned rounding = xxemul_x87_rounding(emulator);
    const unsigned masks = xxemul_x87_exception_masks(emulator);
    unsigned flags = 0u;
    xxemul_x87_finite result, pushed = zero;

    if (push && xc != XXEMUL_X87_EMPTY && xxemul_x87_tag(emulator, dest) != 3u) {
        flags = XXEMUL_X87_IE | XXEMUL_X87_SF | XXEMUL_X87_C1;
        result = pushed = xxemul_x87_indefinite;
    } else if (xc >= XXEMUL_X87_QNAN || yc >= XXEMUL_X87_QNAN) {
        result = pushed = xxemul_x87_nan(x, xc, y, yc, &flags);
    } else if (trig && xc == XXEMUL_X87_INFINITY) {
        flags = XXEMUL_X87_IE;
        result = pushed = xxemul_x87_indefinite;
    } else if (trig && (x.se & 0x7fffu) >= XXEMUL_X87_BIAS + 63u) {
        emulator->x87_status = xxemul_x87_flags(emulator, 0x0400u, replace);
        return XXEMUL_STATUS_OK;
    } else {
        if (xc == XXEMUL_X87_DENORMAL || yc == XXEMUL_X87_DENORMAL) flags = XXEMUL_X87_DE;
        if (!logarithm && (flags & ~masks & XXEMUL_X87_DE)) {
            emulator->x87_status = xxemul_x87_flags(emulator, flags, replace);
            return XXEMUL_STATUS_OK;
        }
        if (trig) result = xxemul_x87_trig(x, name, rounding, &flags, &pushed);
        else if (logarithm)
            result = xxemul_x87_log(x, xc, y, yc, name == CDISASM_X86_NAME_FYL2XP1, rounding, masks, &flags);
        else if (binary) result = xxemul_x87_atan(x, xc, y, yc, rounding, &flags);
        else result = xxemul_x87_exp2_minus_one(x, xc, rounding, &flags);
    }
    if (!push) return xxemul_x87_write_result(emulator, binary ? other : top, result, flags, replace, (unsigned)binary);
    emulator->x87_status = xxemul_x87_flags(emulator, flags, replace);
    if (flags & ~masks & 7u) return XXEMUL_STATUS_OK;
    xxemul_x87_put_raw(emulator, top, result);
    xxemul_x87_put_raw(emulator, dest, pushed);
    emulator->x87_top = (uint8_t)dest;
    return XXEMUL_STATUS_OK;
}
