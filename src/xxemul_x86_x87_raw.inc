/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

static inline uint16_t xxemul_x87_flags(const xxemul *emulator, unsigned flags, unsigned replace)
{
    const unsigned pending = flags & ~emulator->x87_control & 0x3fu;
    return (uint16_t)((emulator->x87_status & ~replace) | flags | (pending ? 0x8080u : 0u));
}

static inline xxemul_status xxemul_x87_write_result(xxemul *emulator, unsigned slot, xxemul_x87_finite result,
                                                   unsigned flags, unsigned replace, unsigned pops)
{
    emulator->x87_status = xxemul_x87_flags(emulator, flags, replace);
    /* A waiting instruction delivers the exception. Only the operand
     * exceptions prevent the register result and stack changes. */
    if ((flags & 7u) && (flags & ~xxemul_x87_exception_masks(emulator) & 7u)) return XXEMUL_STATUS_OK;
    xxemul_x87_put_raw(emulator, slot, result);
    if (pops) xxemul_x87_pop_raw(emulator, pops);
    return XXEMUL_STATUS_OK;
}

static inline unsigned xxemul_x87_rounding(const xxemul *emulator)
{
    return (emulator->x87_control >> 10u) & 3u;
}

static inline unsigned xxemul_x87_precision(const xxemul *emulator)
{
    const unsigned pc = (emulator->x87_control >> 8u) & 3u;
    return pc == 0u ? 24u : pc == 2u ? 53u : 64u;
}

static inline int xxemul_x87_round_up(unsigned rounding, unsigned sign, uint64_t retained, uint64_t tail)
{
    if (!tail) return 0;
    if (rounding == 0u) return tail > XXEMUL_X87_ONE_BIT || (tail == XXEMUL_X87_ONE_BIT && (retained & 1u));
    return (rounding == 1u && sign) || (rounding == 2u && !sign);
}

/* Shift both words together. Any bits lost below the low word still affect a tie. */
static inline void xxemul_x87_shift_right(xxemul_x87_wide *value, unsigned shift)
{
    const uint64_t high = value->high, low = value->low;
    if (shift < 64u) {
        value->high = high >> shift;
        value->low = (high << (64u - shift)) | (low >> shift) | ((low << (64u - shift)) != 0u);
    } else {
        value->high = 0u;
        if (shift == 64u) value->low = high | (low != 0u);
        else if (shift < 128u)
            value->low = (high >> (shift - 64u)) | (low != 0u || (high << (128u - shift)) != 0u);
        else value->low = (high | low) != 0u;
    }
}

/* The high word is normalized before rounding. This also handles IEEE stores
 * by using the destination exponent range and significand size. */
static inline xxemul_x87_finite xxemul_x87_round(xxemul_x87_wide wide, unsigned precision, unsigned rounding,
                                               unsigned limit, unsigned *flags)
{
    const unsigned discard = 64u - precision;
    const uint64_t unit = UINT64_C(1) << discard;
    uint64_t tail, mantissa;
    int up;
    int tiny = wide.exponent < 1;
    xxemul_x87_finite result = {0u, wide.sign};
    if (!wide.high && !wide.low) return result;
    if (tiny) {
        /* Tininess is tested after rounding at the selected precision with
         * an unlimited exponent, before shifting to the denormal encoding. */
        if (wide.exponent == 0 && (wide.high & ~(unit - 1u)) == ~(unit - 1u)) {
            const uint64_t full_tail = discard ? (wide.high << (64u - discard)) | (wide.low != 0u) : wide.low;
            tiny = !xxemul_x87_round_up(rounding, wide.sign, wide.high >> discard, full_tail);
        }
        xxemul_x87_shift_right(&wide, (unsigned)(1 - wide.exponent));
        wide.exponent = 0;
    }
    mantissa = wide.high & ~(unit - 1u);
    tail = discard ? (wide.high << (64u - discard)) | (wide.low != 0u) : wide.low;
    up = xxemul_x87_round_up(rounding, wide.sign, mantissa >> discard, tail);
    if (up) {
        mantissa += unit;
        if (!mantissa) {
            mantissa = XXEMUL_X87_ONE_BIT;
            ++wide.exponent;
        } else if (wide.exponent == 0 && (mantissa & XXEMUL_X87_ONE_BIT)) wide.exponent = 1;
    }
    if (wide.exponent >= (int)limit) {
        up = rounding == 0u || (rounding == 1u && wide.sign) || (rounding == 2u && !wide.sign);
        wide.exponent = (int)limit - !up;
        mantissa = up ? XXEMUL_X87_ONE_BIT : ~(unit - 1u);
        *flags |= XXEMUL_X87_OE | XXEMUL_X87_PE;
    } else if (tail) {
        *flags |= XXEMUL_X87_PE;
        if (tiny) *flags |= XXEMUL_X87_UE;
    }
    if (up) *flags |= XXEMUL_X87_C1;
    result.significand = mantissa;
    result.se |= (unsigned)wide.exponent;
    return result;
}

static XXEMUL_FAST_OUT_OF_LINE xxemul_x87_finite xxemul_x87_round_unmasked(const xxemul *emulator, xxemul_x87_wide wide,
                                                                        unsigned precision, unsigned rounding, unsigned *flags)
{
    const unsigned unmasked = ~xxemul_x87_exception_masks(emulator);
    if (*flags & unmasked & XXEMUL_X87_DE) {
        const xxemul_x87_finite unused = {0u, wide.sign};
        return unused;
    }
    if ((wide.high || wide.low) && wide.exponent < 1 && (unmasked & XXEMUL_X87_UE)) {
        /* An unmasked underflow keeps the normalized significand, even when
         * the result would have been an exact denormal with the mask set. */
        xxemul_x87_wide wrapped = wide;
        unsigned rounded = *flags;
        wrapped.exponent = wide.exponent % 0x6000 + 0x6000;
        const xxemul_x87_finite result = xxemul_x87_round(wrapped, precision, rounding, 0x7fffu, &rounded);
        if ((result.se & 0x7fffu) <= 0x6000u || wide.exponent < 0) {
            *flags = rounded | XXEMUL_X87_UE;
            return result;
        }
    }
    unsigned rounded = *flags;
    xxemul_x87_finite result = xxemul_x87_round(wide, precision, rounding, 0x7fffu, &rounded);
    if (rounded & unmasked & XXEMUL_X87_OE) {
        /* Round in range so only a real loss of significand bits sets PE. */
        wide.exponent = 1 + (wide.exponent - 0x6001) % 0x6000;
        rounded = *flags;
        result = xxemul_x87_round(wide, precision, rounding, 0x7fffu, &rounded);
        rounded |= XXEMUL_X87_OE;
    }
    *flags = rounded;
    return result;
}

static inline xxemul_x87_finite xxemul_x87_round_register(const xxemul *emulator, xxemul_x87_wide wide, unsigned precision,
                                                        unsigned rounding, unsigned *flags)
{
    const unsigned exponent_masks = XXEMUL_X87_DE | XXEMUL_X87_OE | XXEMUL_X87_UE;
    if ((emulator->x87_control & exponent_masks) == exponent_masks)
        return xxemul_x87_round(wide, precision, rounding, 0x7fffu, flags);
    return xxemul_x87_round_unmasked(emulator, wide, precision, rounding, flags);
}

static inline int xxemul_x87_normalize(xxemul_x87_finite *value)
{
    if (value->se & 0x7fffu) return (int)(value->se & 0x7fffu);
    if (!value->significand) return -127;
    const unsigned shift = 63u - xxemul_x86_fast_highest_bit(value->significand);
    value->significand <<= shift;
    return 1 - (int)shift;
}

static inline xxemul_x87_finite xxemul_x87_unpack_ieee(uint64_t bits, uint8_t bytes, unsigned *flags)
{
    const unsigned width = bytes == 4u ? 23u : 52u;
    const unsigned limit = bytes == 4u ? 255u : 2047u;
    const unsigned sign = (unsigned)(bits >> (width + (bytes == 4u ? 8u : 11u))) << 15u;
    const unsigned exponent = (unsigned)(bits >> width) & limit;
    const uint64_t mantissa = (bits & ((UINT64_C(1) << width) - 1u)) << (63u - width);
    xxemul_x87_finite value = {mantissa, sign};
    if (exponent == limit) {
        value.significand |= XXEMUL_X87_ONE_BIT;
        value.se |= 0x7fffu;
    } else if (exponent) {
        value.significand |= XXEMUL_X87_ONE_BIT;
        value.se |= exponent + XXEMUL_X87_BIAS - (limit >> 1u);
    } else if (mantissa) {
        const unsigned shift = 63u - xxemul_x86_fast_highest_bit(mantissa);
        value.significand <<= shift;
        value.se |= XXEMUL_X87_BIAS + 1u - (limit >> 1u) - shift;
        *flags |= XXEMUL_X87_DE;
    }
    return value;
}

static inline xxemul_x87_finite xxemul_x87_infinity(unsigned sign)
{
    const xxemul_x87_finite result = {XXEMUL_X87_ONE_BIT, sign | 0x7fffu};
    return result;
}

/* A quiet NaN wins over a signaling NaN. For two of the same kind the
 * largest significand wins, with a positive sign breaking a tie. */
static inline xxemul_x87_finite xxemul_x87_nan(xxemul_x87_finite left, xxemul_x87_class lc,
                                             xxemul_x87_finite right, xxemul_x87_class rc, unsigned *flags)
{
    if (lc == XXEMUL_X87_EMPTY || rc == XXEMUL_X87_EMPTY) {
        *flags = XXEMUL_X87_IE | XXEMUL_X87_SF;
        return xxemul_x87_indefinite;
    }
    if (lc == XXEMUL_X87_UNSUPPORTED || rc == XXEMUL_X87_UNSUPPORTED) {
        *flags = XXEMUL_X87_IE;
        return xxemul_x87_indefinite;
    }
    *flags = lc == XXEMUL_X87_SNAN || rc == XXEMUL_X87_SNAN ? XXEMUL_X87_IE : 0u;
    if (lc < XXEMUL_X87_QNAN || (rc >= XXEMUL_X87_QNAN &&
        (rc < lc || (rc == lc && (right.significand > left.significand ||
         (right.significand == left.significand && right.se < left.se)))))) left = right;
    left.significand |= XXEMUL_X87_QUIET_BIT;
    return left;
}

static XXEMUL_FAST_OUT_OF_LINE xxemul_status xxemul_x87_binary_raw(xxemul *emulator, unsigned slot,
        xxemul_x87_finite right, xxemul_x87_class rc, unsigned operation, unsigned flags, unsigned pop)
{
    xxemul_x87_finite left = xxemul_x87_get_raw(emulator, slot);
    xxemul_x87_class lc = xxemul_x87_class_at(emulator, slot, left);
    xxemul_x87_finite result = {0u, 0u};
    unsigned sign;
    if (lc >= XXEMUL_X87_QNAN || rc >= XXEMUL_X87_QNAN) {
        result = xxemul_x87_nan(left, lc, right, rc, &flags);
        goto done;
    }
    if (operation == XXEMUL_X87_RSUB || operation == XXEMUL_X87_RDIV) {
        const xxemul_x87_finite swap = left;
        const xxemul_x87_class sc = lc;
        left = right;
        lc = rc;
        right = swap;
        rc = sc;
    }
    sign = (left.se ^ right.se) & 0x8000u;
    if (lc == XXEMUL_X87_DENORMAL || rc == XXEMUL_X87_DENORMAL) flags |= XXEMUL_X87_DE;
    if (operation <= XXEMUL_X87_RSUB) {
        const unsigned right_sign = (right.se ^ (operation == XXEMUL_X87_ADD ? 0u : 0x8000u)) & 0x8000u;
        if (lc == XXEMUL_X87_INFINITY || rc == XXEMUL_X87_INFINITY) {
            if (lc == rc && (left.se & 0x8000u) != right_sign) goto invalid;
            result = lc == XXEMUL_X87_INFINITY ? left : xxemul_x87_infinity(right_sign);
            goto done;
        }
        if (lc == XXEMUL_X87_ZERO && rc == XXEMUL_X87_ZERO) {
            result.se = (left.se & 0x8000u) == right_sign ? right_sign : xxemul_x87_rounding(emulator) == 1u ? 0x8000u : 0u;
            goto done;
        }
    } else if (operation == XXEMUL_X87_MUL) {
        if (lc == XXEMUL_X87_INFINITY || rc == XXEMUL_X87_INFINITY) {
            if (lc == XXEMUL_X87_ZERO || rc == XXEMUL_X87_ZERO) goto invalid;
            result = xxemul_x87_infinity(sign);
            goto done;
        }
    } else {
        if (lc == rc && (lc == XXEMUL_X87_INFINITY || lc == XXEMUL_X87_ZERO)) goto invalid;
        if (lc == XXEMUL_X87_INFINITY || rc == XXEMUL_X87_ZERO) {
            if (lc != XXEMUL_X87_INFINITY) flags = XXEMUL_X87_ZE;
            result = xxemul_x87_infinity(sign);
            goto done;
        }
        if (rc == XXEMUL_X87_INFINITY) {
            result.se = sign;
            goto done;
        }
    }
    const int le = xxemul_x87_normalize(&left);
    const int re = xxemul_x87_normalize(&right);
    const unsigned rounding = xxemul_x87_rounding(emulator);
    const xxemul_x87_wide wide = xxemul_x87_calculate(left.significand, le, left.se & 0x8000u,
                                                    right.significand, re, right.se & 0x8000u, operation, rounding);
    result = xxemul_x87_round_register(emulator, wide, xxemul_x87_precision(emulator), rounding, &flags);
    goto done;
invalid:
    flags = XXEMUL_X87_IE;
    result = xxemul_x87_indefinite;
done:
    return xxemul_x87_write_result(emulator, slot, result, flags, XXEMUL_X87_C1, pop);
}

static xxemul_status xxemul_x87_compare_raw(xxemul *emulator, xxemul_x87_finite right, xxemul_x87_class rc,
                                           unsigned flags, int ordered, unsigned pops, unsigned *integer_conditions)
{
    const xxemul_x87_finite left = xxemul_x87_get_raw(emulator, emulator->x87_top);
    const xxemul_x87_class lc = xxemul_x87_class_at(emulator, emulator->x87_top, left);
    unsigned conditions;
    if (lc >= XXEMUL_X87_QNAN || rc >= XXEMUL_X87_QNAN) {
        (void)xxemul_x87_nan(left, lc, right, rc, &flags);
        if (ordered) flags |= XXEMUL_X87_IE;
        conditions = 0x4500u;
    } else {
        xxemul_x87_finite l = left, r = right;
        if (lc == XXEMUL_X87_DENORMAL || rc == XXEMUL_X87_DENORMAL) flags |= XXEMUL_X87_DE;
        /* A pseudo-denormal encodes the same value as the lowest normal exponent. */
        if (lc == XXEMUL_X87_DENORMAL) l.se |= 1u;
        if (rc == XXEMUL_X87_DENORMAL) r.se |= 1u;
        conditions = xxemul_x87_finite_conditions(l, r);
    }
    /* A pending operand exception inhibits the pop, but the comparison
     * still reports its condition codes. FCOMI clears C1 for a stack fault. */
    const unsigned replace = !integer_conditions || (flags & XXEMUL_X87_SF) ? XXEMUL_X87_C1 : 0u;
    if (integer_conditions) *integer_conditions = conditions;
    emulator->x87_status = xxemul_x87_flags(emulator, flags, replace);
    if (!integer_conditions) emulator->x87_status = (uint16_t)((emulator->x87_status & ~XXEMUL_X87_CONDITIONS) | conditions);
    if ((flags & 7u) && (flags & ~xxemul_x87_exception_masks(emulator) & 7u)) return XXEMUL_STATUS_OK;
    if (pops) xxemul_x87_pop_raw(emulator, pops);
    return XXEMUL_STATUS_OK;
}

static inline xxemul_x87_finite xxemul_x87_unsigned(uint64_t magnitude, unsigned sign)
{
    xxemul_x87_finite result = {0u, sign};
    if (magnitude) {
        const unsigned bit = xxemul_x86_fast_highest_bit(magnitude);
        result.significand = magnitude << (63u - bit);
        result.se |= XXEMUL_X87_BIAS + bit;
    }
    return result;
}

static inline uint64_t xxemul_x87_round_to_integer(xxemul_x87_finite value, int exponent, unsigned rounding, unsigned *flags)
{
    const int shift = XXEMUL_X87_BIAS + 63 - exponent;
    xxemul_x87_wide wide = {value.significand, 0u, exponent, value.se & 0x8000u};
    if (shift > 0) xxemul_x87_shift_right(&wide, (unsigned)shift);
    if (wide.low) *flags |= XXEMUL_X87_PE;
    if (xxemul_x87_round_up(rounding, wide.sign, wide.high, wide.low)) {
        ++wide.high;
        *flags |= XXEMUL_X87_C1;
    }
    return wide.high;
}

static int xxemul_x87_store_raw_integer(const xxemul *emulator, uint8_t bytes, int truncate, uint64_t *bits, uint16_t *status)
{
    const unsigned slot = emulator->x87_top;
    const xxemul_x87_finite value = xxemul_x87_get_raw(emulator, slot);
    const xxemul_x87_class kind = xxemul_x87_class_at(emulator, slot, value);
    const unsigned sign = value.se & 0x8000u;
    const int exponent = (int)(value.se & 0x7fffu);
    const uint64_t bound = UINT64_C(1) << (bytes * 8u - 1u);
    unsigned flags = 0u;
    uint64_t magnitude = 0u;
    if (kind >= XXEMUL_X87_INFINITY || exponent > XXEMUL_X87_BIAS + bytes * 8 - 1)
        flags = XXEMUL_X87_IE | (kind == XXEMUL_X87_EMPTY ? XXEMUL_X87_SF : 0u);
    else {
        magnitude = xxemul_x87_round_to_integer(value, exponent, truncate ? 3u : xxemul_x87_rounding(emulator), &flags);
        if (magnitude > bound || (magnitude == bound && !sign)) flags = XXEMUL_X87_IE;
    }
    *bits = flags & XXEMUL_X87_IE ? bound : sign ? 0u - magnitude : magnitude;
    *status = xxemul_x87_flags(emulator, flags, XXEMUL_X87_C1);
    return !(flags & XXEMUL_X87_IE) || (xxemul_x87_exception_masks(emulator) & XXEMUL_X87_IE);
}

static xxemul_status xxemul_x87_load_raw(xxemul *emulator, xxemul_x87_finite value, unsigned flags)
{
    const unsigned slot = (emulator->x87_top + 7u) & 7u;
    /* FLD ST(i) checks an empty source before it checks the push slot. */
    if (xxemul_x87_tag(emulator, slot) != 3u && !(flags & XXEMUL_X87_SF)) {
        flags = XXEMUL_X87_IE | XXEMUL_X87_SF | XXEMUL_X87_C1;
        value = xxemul_x87_indefinite;
    }
    emulator->x87_status = xxemul_x87_flags(emulator, flags, XXEMUL_X87_C1);
    if ((flags & 7u) && (flags & ~xxemul_x87_exception_masks(emulator) & 7u)) return XXEMUL_STATUS_OK;
    xxemul_x87_put_raw(emulator, slot, value);
    emulator->x87_top = (uint8_t)slot;
    return XXEMUL_STATUS_OK;
}

/* Intel partial reduction uses a quotient window of 32 to 63 bits. This
 * leaves the next reduction aligned to a multiple of 32 exponent steps. */
static xxemul_x87_finite xxemul_x87_remainder(const xxemul *emulator, xxemul_x87_finite left, xxemul_x87_finite right,
                                              int nearest, unsigned *flags)
{
    unsigned sign = left.se & 0x8000u;
    const int le = xxemul_x87_normalize(&left), re = xxemul_x87_normalize(&right);
    const int distance = le - re;
    const int partial = distance >= 64;
    const unsigned shift = (unsigned)distance & (partial ? 31u : 63u);
    int exponent = re + (partial ? distance - (int)(32u + shift) : 0);
    uint64_t quotient = 0u, rem = left.significand;
    if (distance < 0) {
        exponent = le;
        if (nearest && distance == -1 && left.significand > right.significand) {
            rem = (right.significand << 1u) - left.significand;
            quotient = 1u;
            sign ^= 0x8000u;
        }
    } else {
        const unsigned steps = shift + (partial ? 32u : 0u);
        if (steps) quotient = xxemul_x87_wide_divide(left.significand >> (64u - steps),
                                                     left.significand << steps, right.significand, &rem);
        else if (rem >= right.significand) {
            ++quotient;
            rem -= right.significand;
        }
        if (!partial && nearest && (rem > right.significand - rem ||
            (rem == right.significand - rem && (quotient & 1u)))) {
            ++quotient;
            rem = right.significand - rem;
            sign ^= 0x8000u;
        }
    }
    if (partial) *flags |= 0x0400u;
    else *flags |= (unsigned)(((quotient & 4u) << 6u) | ((quotient & 2u) << 13u) | ((quotient & 1u) << 9u));
    if (rem) {
        const unsigned normalize = 63u - xxemul_x86_fast_highest_bit(rem);
        const xxemul_x87_wide wide = {rem << normalize, 0u, exponent - (int)normalize, sign};
        if (wide.exponent < 1) return xxemul_x87_round_register(emulator, wide, 64u, 0u, flags);
        return xxemul_x87_round(wide, 64u, 0u, 0x7fffu, flags);
    }
    const xxemul_x87_finite zero = {0u, sign};
    return zero;
}

static XXEMUL_FAST_OUT_OF_LINE xxemul_status xxemul_x87_special_arithmetic(xxemul *emulator, cdisasm_x86_name_id name)
{
    const unsigned top = emulator->x87_top, other = (top + 1u) & 7u, push = (top + 7u) & 7u;
    xxemul_x87_finite left = xxemul_x87_get_raw(emulator, top), right = {0u, 0u};
    const xxemul_x87_class lc = xxemul_x87_class_at(emulator, top, left);
    xxemul_x87_class rc = XXEMUL_X87_ZERO;
    const unsigned sign = left.se & 0x8000u;
    const unsigned rounding = xxemul_x87_rounding(emulator);
    const int extract = name == CDISASM_X86_NAME_FXTRACT;
    const int remainder = name == CDISASM_X86_NAME_FPREM || name == CDISASM_X86_NAME_FPREM1;
    unsigned flags = 0u, replace = XXEMUL_X87_C1 | (remainder ? 0x0400u : 0u);
    xxemul_x87_finite result = left, pushed = left;
    if (remainder || name == CDISASM_X86_NAME_FSCALE) {
        right = xxemul_x87_get_raw(emulator, other);
        rc = xxemul_x87_class_at(emulator, other, right);
    }
    if (extract && lc != XXEMUL_X87_EMPTY && xxemul_x87_tag(emulator, push) != 3u) {
        flags = XXEMUL_X87_IE | XXEMUL_X87_SF | XXEMUL_X87_C1;
        result = pushed = xxemul_x87_indefinite;
        goto done;
    }
    if (lc >= XXEMUL_X87_QNAN || rc >= XXEMUL_X87_QNAN) {
        result = xxemul_x87_nan(left, lc, right, rc, &flags);
        pushed = result;
        goto done;
    }
    if (lc == XXEMUL_X87_DENORMAL || rc == XXEMUL_X87_DENORMAL) flags = XXEMUL_X87_DE;
    const int le = xxemul_x87_normalize(&left);
    switch (name) {
        case CDISASM_X86_NAME_FSQRT:
            if (sign && lc != XXEMUL_X87_ZERO) goto invalid;
            if (lc == XXEMUL_X87_NORMAL || lc == XXEMUL_X87_DENORMAL)
                result = xxemul_x87_round_register(emulator, xxemul_x87_calculate_sqrt(left.significand, le),
                                                  xxemul_x87_precision(emulator), rounding, &flags);
            break;
        case CDISASM_X86_NAME_FRNDINT:
            if ((flags & XXEMUL_X87_DE) && !(xxemul_x87_exception_masks(emulator) & XXEMUL_X87_DE)) break;
            if (lc != XXEMUL_X87_INFINITY && le < XXEMUL_X87_BIAS + 63)
                result = xxemul_x87_unsigned(xxemul_x87_round_to_integer(left, le, rounding, &flags), sign);
            break;
        case CDISASM_X86_NAME_FXTRACT:
            if (lc == XXEMUL_X87_ZERO) {
                result = xxemul_x87_infinity(0x8000u);
                flags = XXEMUL_X87_ZE;
            } else if (lc == XXEMUL_X87_INFINITY) result = xxemul_x87_infinity(0u);
            else {
                const int exponent = le - XXEMUL_X87_BIAS;
                result = xxemul_x87_unsigned((uint64_t)(exponent < 0 ? -exponent : exponent), exponent < 0 ? 0x8000u : 0u);
                pushed.significand = left.significand;
                pushed.se = sign | XXEMUL_X87_BIAS;
            }
            break;
        case CDISASM_X86_NAME_FSCALE:
            if (rc == XXEMUL_X87_INFINITY) {
                const int down = (right.se & 0x8000u) != 0u;
                if ((lc == XXEMUL_X87_INFINITY && down) || (lc == XXEMUL_X87_ZERO && !down)) goto invalid;
                if (!down) result = xxemul_x87_infinity(sign);
                else {
                    result.significand = 0u;
                    result.se = sign;
                }
            } else if (lc != XXEMUL_X87_ZERO && lc != XXEMUL_X87_INFINITY) {
                const int re = (int)(right.se & 0x7fffu) - XXEMUL_X87_BIAS;
                const int amount = re < 0 ? 0 : re >= 16 ? 65536 : (int)(right.significand >> (63 - re));
                const xxemul_x87_wide wide = {left.significand, 0u, le + ((right.se & 0x8000u) ? -amount : amount), sign};
                result = xxemul_x87_round_register(emulator, wide, 64u, rounding, &flags);
            }
            break;
        default:
            if (lc == XXEMUL_X87_INFINITY || rc == XXEMUL_X87_ZERO) goto invalid;
            /* With an unmasked denormal operand there is no quotient to report. */
            if ((flags & XXEMUL_X87_DE) && !(xxemul_x87_exception_masks(emulator) & XXEMUL_X87_DE)) break;
            replace = XXEMUL_X87_CONDITIONS;
            if (lc != XXEMUL_X87_ZERO && rc != XXEMUL_X87_INFINITY) {
                /* Pass the original encoding so normalization is done exactly once. */
                result = xxemul_x87_remainder(emulator, result, right, name == CDISASM_X86_NAME_FPREM1, &flags);
            } else if (lc == XXEMUL_X87_DENORMAL) {
                /* An infinite divisor still produces a canonical register result. */
                if (result.significand & XXEMUL_X87_ONE_BIT) result.se |= 1u;
                else if (!(xxemul_x87_exception_masks(emulator) & XXEMUL_X87_UE)) {
                    const xxemul_x87_wide wide = {left.significand, 0u, le, sign};
                    result = xxemul_x87_round_register(emulator, wide, 64u, 0u, &flags);
                }
            }
            break;
    }
    goto done;
invalid:
    flags = XXEMUL_X87_IE;
    result = xxemul_x87_indefinite;
done:;
    const xxemul_status status = xxemul_x87_write_result(emulator, top, result, flags, replace, 0u);
    if (status == XXEMUL_STATUS_OK && extract) {
        if ((flags & 7u) && (flags & ~xxemul_x87_exception_masks(emulator) & 7u)) return status;
        xxemul_x87_put_raw(emulator, push, pushed);
        emulator->x87_top = (uint8_t)push;
    }
    return status;
}
