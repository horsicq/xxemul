/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

/* Non-default static rounding operates on the IEEE encodings, independently
 * of the host rounding mode. Finite products need at most 106 bits. */
typedef struct {
    uint64_t hi, lo;
} rv_fp_wide;

typedef struct {
    uint64_t mantissa;
    int power, negative;
} rv_fp_parts;

static int rv_fp_high(uint64_t value)
{
    int bit = 0;
    if (value >> 32) { value >>= 32; bit += 32; }
    if (value >> 16) { value >>= 16; bit += 16; }
    if (value >> 8) { value >>= 8; bit += 8; }
    if (value >> 4) { value >>= 4; bit += 4; }
    if (value >> 2) { value >>= 2; bit += 2; }
    return bit + (int)(value >> 1);
}

static int rv_fp_wide_high(rv_fp_wide value)
{
    return value.hi ? 64 + rv_fp_high(value.hi) : rv_fp_high(value.lo);
}

/* Shift a significand while retaining whether any discarded bit was set. */
static rv_fp_wide rv_fp_shift(rv_fp_wide value, int shift)
{
    if (shift <= -64) {
        value.hi = value.lo << (-shift - 64);
        value.lo = 0;
    } else if (shift < 0) {
        value.hi = value.hi << -shift | value.lo >> (64 + shift);
        value.lo <<= -shift;
    } else if (shift >= 128) {
        value.lo = (uint64_t)((value.hi | value.lo) != 0);
        value.hi = 0;
    } else if (shift >= 64) {
        const unsigned n = (unsigned)(shift - 64);
        const int sticky = value.lo != 0 || (n && value.hi << (64u - n) != 0);
        value.lo = (value.hi >> n) | (uint64_t)sticky;
        value.hi = 0;
    } else if (shift) {
        const int sticky = value.lo << (64 - shift) != 0;
        value.lo = (value.lo >> shift | value.hi << (64 - shift)) | (uint64_t)sticky;
        value.hi >>= shift;
    }
    return value;
}

static int rv_fp_unpack(rv_fp_parts *p, uint64_t raw, int twice)
{
    const uint64_t bits = twice ? raw : rv_f32_bits(raw);
    const unsigned fraction = twice ? 52u : 23u;
    const unsigned bias = twice ? 1023u : 127u;
    const unsigned field = (unsigned)(bits >> fraction) & (bias * 2u + 1u);
    const uint64_t hidden = UINT64_C(1) << fraction;
    p->negative = (int)(bits >> (twice ? 63 : 31));
    p->mantissa = (bits & (hidden - 1u)) | (field ? hidden : 0u);
    p->power = (int)(field ? field : 1u) - (int)(bias + fraction);
    return field != bias * 2u + 1u;
}

static uint64_t rv_fp_pack(rv_fp_wide magnitude, int power, int negative, int twice, rv_rounding rm)
{
    const int fraction = twice ? 52 : 23, bias = twice ? 1023 : 127;
    const uint64_t hidden = UINT64_C(1) << fraction;
    const uint64_t sign = (uint64_t)negative << (twice ? 63 : 31);
    const int towards_sign = rm.mode == (negative ? 2u : 3u);
    uint64_t bits = sign;

    if (magnitude.hi || magnitude.lo) {
        const int top = rv_fp_wide_high(magnitude);
        int exponent = top + power, shift = top - fraction;
        uint64_t mantissa;
        unsigned tail;
        if (exponent < 1 - bias) {
            shift += 1 - bias - exponent;
            exponent = 1 - bias;
        }
        if (shift > 1) {
            const uint64_t extended = rv_fp_shift(magnitude, shift - 2).lo;
            mantissa = extended >> 2;
            tail = (unsigned)extended & 3u;
        } else if (shift == 1) {
            mantissa = magnitude.lo >> 1;
            tail = ((unsigned)magnitude.lo & 1u) << 1;
        } else {
            mantissa = magnitude.lo << -shift;
            tail = 0;
        }
        if (tail) *rm.fcsr |= RV_NX;
        if (tail && (towards_sign || (rm.mode == 4u && tail >= 2u))) ++mantissa;
        if (mantissa == hidden * 2u) {
            mantissa >>= 1;
            ++exponent;
        }
        if (exponent > bias) {
            *rm.fcsr |= RV_OF | RV_NX;
            bits |= ((uint64_t)(bias * 2 + 1) << fraction);
            if (rm.mode != 4u && !towards_sign) --bits;
        } else if (mantissa >= hidden) {
            bits |= (uint64_t)(exponent + bias) << fraction | (mantissa - hidden);
        } else {
            /* RISC-V detects tininess after rounding. */
            if (tail) *rm.fcsr |= RV_UF;
            bits |= mantissa;
        }
    }
    return twice ? bits : rv_box((uint32_t)bits);
}

/* Align the operands at bit 126, leaving space for a carry. A shift that
 * loses low bits implies the operands are too far apart to cancel. */
static uint64_t rv_fp_sum(rv_fp_wide a, int pa, int na, rv_fp_wide b, int pb, int nb, int twice, rv_rounding rm)
{
    rv_fp_wide result;
    int ta, tb, power, negative = na;
    if (!(a.hi | a.lo)) {
        if (!(b.hi | b.lo)) nb = na == nb ? na : rm.mode == 2u;
        return rv_fp_pack(b, pb, nb, twice, rm);
    }
    if (!(b.hi | b.lo)) return rv_fp_pack(a, pa, na, twice, rm);
    ta = rv_fp_wide_high(a) + pa;
    tb = rv_fp_wide_high(b) + pb;
    power = (ta > tb ? ta : tb) - 126;
    a = rv_fp_shift(a, power - pa);
    b = rv_fp_shift(b, power - pb);
    if (na == nb) {
        result.lo = a.lo + b.lo;
        result.hi = a.hi + b.hi + (result.lo < a.lo);
    } else {
        if (a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo)) {
            const rv_fp_wide temp = a;
            a = b;
            b = temp;
            negative = nb;
        }
        result.lo = a.lo - b.lo;
        result.hi = a.hi - b.hi - (a.lo < b.lo);
        if (!(result.hi | result.lo)) negative = rm.mode == 2u;
    }
    return rv_fp_pack(result, power, negative, twice, rm);
}

static rv_fp_wide rv_fp_product(uint64_t a, uint64_t b)
{
    const rv_fp_wide product = {rv_high_unsigned(a, b), a * b};
    return product;
}

static uint64_t rv_fp_quotient(rv_fp_parts a, rv_fp_parts b, int twice, rv_rounding rm)
{
    const int fraction = twice ? 52 : 23;
    const int negative = a.negative ^ b.negative;
    rv_fp_wide quotient = {0, 0};
    int shift_a, shift_b;
    if (!a.mantissa) return rv_fp_pack(quotient, 0, negative, twice, rm);
    shift_a = fraction - rv_fp_high(a.mantissa);
    shift_b = fraction - rv_fp_high(b.mantissa);
    a.mantissa <<= shift_a;
    b.mantissa <<= shift_b;
    for (int bit = 0; bit <= fraction + 3; ++bit) {
        quotient.lo <<= 1;
        if (a.mantissa >= b.mantissa) {
            a.mantissa -= b.mantissa;
            quotient.lo |= 1u;
        }
        a.mantissa <<= 1;
    }
    quotient.lo |= (uint64_t)(a.mantissa != 0);
    return rv_fp_pack(quotient, a.power - b.power + shift_b - shift_a - fraction - 3, negative, twice, rm);
}

static uint64_t rv_fp_root(rv_fp_parts a, int twice, rv_rounding rm)
{
    const int fraction = twice ? 52 : 23;
    rv_fp_wide root = {0, 0}, radicand;
    uint64_t remainder = 0;
    int scale;
    if (!a.mantissa) return rv_fp_pack(root, 0, a.negative, twice, rm);
    if (a.power % 2) {
        --a.power;
        a.mantissa <<= 1;
    }
    /* Bring down two bits at a time to produce the result and two rounding
     * bits. The remainder is nonzero exactly when further root bits are set. */
    scale = fraction + 2 - rv_fp_high(a.mantissa) / 2;
    radicand.hi = 0;
    radicand.lo = a.mantissa;
    radicand = rv_fp_shift(radicand, -2 * scale);
    for (int bit = 2 * (fraction + 2); bit >= 0; bit -= 2) {
        const uint64_t trial = root.lo << 2 | 1u;
        const uint64_t pair = bit >= 64 ? radicand.hi >> (bit - 64) : radicand.lo >> bit;
        remainder = (remainder << 2) | (pair & 3u);
        root.lo <<= 1;
        if (remainder >= trial) {
            remainder -= trial;
            root.lo |= 1u;
        }
    }
    root.lo |= (uint64_t)(remainder != 0);
    return rv_fp_pack(root, a.power / 2 - scale, 0, twice, rm);
}

static RV_NOINLINE int rv_fp_round_arithmetic(uint64_t a, uint64_t b, int twice, unsigned op, rv_rounding rm, uint64_t *value)
{
    rv_fp_parts x, y;
    if (!rv_fp_unpack(&x, a, twice)) return 0;
    if (op == 11u) {
        if (x.negative && x.mantissa) return 0;
        *value = rv_fp_root(x, twice, rm);
        return 1;
    }
    if (!rv_fp_unpack(&y, b, twice)) return 0;
    if (op < 2u) {
        const rv_fp_wide ax = {0, x.mantissa}, ay = {0, y.mantissa};
        *value = rv_fp_sum(ax, x.power, x.negative, ay, y.power, y.negative ^ (op == 1u), twice, rm);
    } else if (op == 2u) {
        *value = rv_fp_pack(rv_fp_product(x.mantissa, y.mantissa), x.power + y.power, x.negative ^ y.negative, twice, rm);
    } else {
        if (!y.mantissa) return 0;
        *value = rv_fp_quotient(x, y, twice, rm);
    }
    return 1;
}

static RV_NOINLINE int rv_fp_round_fused(uint64_t a, uint64_t b, uint64_t c, int twice, unsigned op, rv_rounding rm, uint64_t *value)
{
    rv_fp_parts x, y, z;
    rv_fp_wide addend;
    if (!rv_fp_unpack(&x, a, twice) || !rv_fp_unpack(&y, b, twice) || !rv_fp_unpack(&z, c, twice)) return 0;
    addend.hi = 0;
    addend.lo = z.mantissa;
    *value = rv_fp_sum(rv_fp_product(x.mantissa, y.mantissa), x.power + y.power, x.negative ^ y.negative ^ (op >= 2u),
                       addend, z.power, z.negative ^ (int)(op & 1u), twice, rm);
    return 1;
}

static RV_NOINLINE uint64_t rv_fp_from_integer(uint64_t value, int is_unsigned, int twice, rv_rounding rm)
{
    const int negative = !is_unsigned && (int64_t)value < 0;
    const rv_fp_wide magnitude = {0, negative ? 0u - value : value};
    return rv_fp_pack(magnitude, 0, negative, twice, rm);
}

static RV_NOINLINE uint64_t rv_fp_narrow(uint64_t raw, rv_rounding rm)
{
    rv_fp_parts x;
    if (rv_fp_unpack(&x, raw, 1)) {
        const rv_fp_wide magnitude = {0, x.mantissa};
        return rv_fp_pack(magnitude, x.power, x.negative, 0, rm);
    }
    return rv_put32((float)rv_f64(raw));
}
