/* Copyright (c) 2027 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

/* The transcendental functions of the x87 with its 64 bits of precision, from
 * pairs of binary64 numbers (106 bits). The x87 reduces angles by a pi of 66
 * bits, so that its sines of large numbers differ from the mathematical ones.
 * A program includes this file in every source that needs it. */

typedef struct xm_pair {
    double high, low;
} xm_pair;

static xm_pair xm_quick(double a, double b)
{
    const double s = a + b;
    const xm_pair r = {s, b - (s - a)};
    return r;
}

static xm_pair xm_two(double a, double b)
{
    const double s = a + b, t = s - a;
    const xm_pair r = {s, (a - (s - t)) + (b - t)};
    return r;
}

static xm_pair xm_add(xm_pair a, xm_pair b)
{
    xm_pair s = xm_two(a.high, b.high), t = xm_two(a.low, b.low);
    s = xm_quick(s.high, s.low + t.high);
    return xm_quick(s.high, s.low + t.low);
}

static xm_pair xm_negative(xm_pair a)
{
    const xm_pair r = {-a.high, -a.low};
    return r;
}

static xm_pair xm_multiply(xm_pair a, xm_pair b)
{
    const double p = a.high * b.high, e = fma(a.high, b.high, -p), x = a.high * b.low, y = a.low * b.high;
    return xm_quick(p, e + (x + y));
}

static xm_pair xm_divide(xm_pair a, xm_pair b)
{
    const double q = a.high / b.high;
    xm_pair part = {q, 0.0}, rest = xm_add(a, xm_negative(xm_multiply(b, part)));
    const double q2 = rest.high / b.high;
    part.high = q2;
    rest = xm_add(rest, xm_negative(xm_multiply(b, part)));
    part = xm_quick(q, q2);
    {
        const xm_pair last = {rest.high / b.high, 0.0};
        return xm_add(part, last);
    }
}

static xm_pair xm_scale(xm_pair a, int power)
{
    const xm_pair r = {ldexp(a.high, power), ldexp(a.low, power)};
    return r;
}

static xm_pair xm_number(double a)
{
    const xm_pair r = {a, 0.0};
    return r;
}

/* significand * 2^power */
static xm_pair xm_integer(uint64_t significand, int power)
{
    return xm_scale(xm_quick((double)(significand & ~UINT64_C(0x7ff)), (double)(significand & 0x7ffu)), power);
}

/* A positive number as 128 bits from the highest one: high:low * 2^(result - 127).
 * The lowest bit is set, for the inexact rest. */
static int xm_bits(xm_pair a, uint64_t *high, uint64_t *low)
{
    int exponent;
    double whole, down, rest;
    frexp(a.high, &exponent);
    whole = ldexp(a.high, 64 - exponent);
    rest = ldexp(a.low, 64 - exponent);
    down = floor(rest);
    *high = (uint64_t)whole + (uint64_t)(int64_t)down;
    rest = ldexp(rest - down, 53);
    *low = (uint64_t)rest << 11u | 1u;
    if (!(*high >> 63u)) {
        *high = *high << 1u | *low >> 63u;
        *low = *low << 1u | 1u;
        --exponent;
    }
    return exponent - 1;
}

static xm_pair xm_series(xm_pair square, xm_pair first, unsigned factor)
{
    xm_pair sum = first, term = first;
    unsigned i;
    for (i = 0u; i < 16u; ++i, factor += 2u) {
        term = xm_negative(xm_divide(xm_multiply(term, square), xm_number((double)(factor * (factor + 1u)))));
        sum = xm_add(sum, term);
        if (fabs(term.high) < fabs(sum.high) * 1e-33) break;
    }
    return sum;
}

/* Sine and cosine of significand * 2^power, below 2^63. */
static void xm_sine_cosine(uint64_t significand, int power, xm_pair *sine, xm_pair *cosine)
{
    /* pi / 2 = 0xc90fdaa22168c234c * 2^-67 */
    const uint64_t pi_high = 0xcu, pi_low = UINT64_C(0x90fdaa22168c234c);
    unsigned quarter = 0u;
    int negative = 0;
    xm_pair rest = xm_integer(significand, power), square, s, c;
    if (power > -65) {
        uint64_t high = 0u, low = 0u;
        int bit;
        /* The remainder of significand * 2^(power + 67), bit by bit from the top. */
        for (bit = 63 + power + 67; bit >= 0; --bit) {
            const int from = bit - (power + 67);
            high = high << 1u | low >> 63u;
            low = low << 1u | (from >= 0 ? significand >> from & 1u : 0u);
            quarter <<= 1u;
            if (high > pi_high || (high == pi_high && low >= pi_low)) {
                high -= pi_high + (low < pi_low);
                low -= pi_low;
                quarter |= 1u;
            }
        }
        /* The nearest multiple. */
        if (high > 6u || (high == 6u && low >= UINT64_C(0x487ed5110b4611a6))) {
            const uint64_t old = low;
            low = pi_low - low;
            high = pi_high - high - (pi_low < old);
            negative = 1;
            ++quarter;
        }
        rest = xm_add(xm_scale(xm_integer(high, 0), 64 - 67), xm_integer(low, -67));
    }
    square = xm_multiply(rest, rest);
    s = xm_series(square, rest, 2u);
    c = xm_series(square, xm_number(1.0), 1u);
    if (negative) s = xm_negative(s);
    switch (quarter & 3u) {
        case 0u: *sine = s; *cosine = c; break;
        case 1u: *sine = c; *cosine = xm_negative(s); break;
        case 2u: *sine = xm_negative(s); *cosine = xm_negative(c); break;
        default: *sine = xm_negative(c); *cosine = s; break;
    }
}

static const xm_pair xm_pi = {3.141592653589793116, 1.2246467991473532072e-16};
static const xm_pair xm_ln2 = {0.69314718055994530942, 2.319046813846299558e-17};

/* exp(a) - 1 for small numbers */
static xm_pair xm_exp_minus_one(xm_pair a)
{
    xm_pair sum, term;
    unsigned i;
    /* (1 + s)^2 - 1 = s * (2 + s), three times */
    a = xm_scale(a, -3);
    sum = term = a;
    for (i = 2u; i < 24u; ++i) {
        term = xm_divide(xm_multiply(term, a), xm_number((double)i));
        sum = xm_add(sum, term);
        if (fabs(term.high) <= fabs(sum.high) * 1e-33) break;
    }
    for (i = 0u; i < 3u; ++i) sum = xm_multiply(sum, xm_add(xm_number(2.0), sum));
    return sum;
}

/* log(1 + a), also for a of any size above -1 */
static xm_pair xm_log_plus_one(xm_pair a)
{
    int exponent = 0;
    xm_pair y, s, square, sum, term;
    unsigned i;
    if (fabs(a.high) > 0.25) {
        const xm_pair m = xm_add(xm_number(1.0), a);
        frexp(m.high * 0.70710678118654752, &exponent);
        a = xm_add(xm_scale(m, -exponent), xm_number(-1.0));
    }
    /* A first approximation y, then log(1 + a) = y + log((1 + a) / exp(y)). */
    y = xm_number(log1p(a.high));
    s = xm_exp_minus_one(y);
    s = xm_divide(xm_add(a, xm_negative(s)), xm_add(xm_number(1.0), s));
    square = s;
    sum = s;
    term = s;
    for (i = 2u; i < 6u; ++i) {
        term = xm_negative(xm_multiply(term, square));
        sum = xm_add(sum, xm_divide(term, xm_number((double)i)));
    }
    y = xm_add(y, sum);
    return exponent ? xm_add(y, xm_multiply(xm_ln2, xm_number((double)exponent))) : y;
}

/* atan2 of positive numbers */
static xm_pair xm_arctangent(xm_pair y, xm_pair x)
{
    const int swap = y.high > x.high || (y.high == x.high && y.low > x.low);
    const xm_pair t = swap ? xm_divide(x, y) : xm_divide(y, x);
    const double first = atan(t.high);
    xm_pair s, c, a = xm_number(first), square = xm_multiply(a, a), d;
    s = xm_series(square, a, 2u);
    c = xm_series(square, xm_number(1.0), 1u);
    /* tan(atan(t) - a) = (t * c - s) / (c + t * s) */
    d = xm_divide(xm_add(xm_multiply(t, c), xm_negative(s)), xm_add(c, xm_multiply(t, s)));
    a = xm_add(a, xm_add(d, xm_negative(xm_divide(xm_multiply(d, xm_multiply(d, d)), xm_number(3.0)))));
    return swap ? xm_add(xm_scale(xm_pi, -1), xm_negative(a)) : a;
}

static xm_pair xm_square_root(xm_pair a)
{
    const double first = sqrt(a.high);
    xm_pair r = xm_number(first), rest;
    if (!(a.high > 0.0)) return xm_number(first);
    rest = xm_add(a, xm_negative(xm_multiply(r, r)));
    return xm_add(r, xm_number(rest.high / (2.0 * first)));
}
