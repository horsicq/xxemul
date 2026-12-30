/* SPDX-License-Identifier: MIT */
/* Darwin x86-64 returns strtold in ST(0), including on arm64 hosts
 * where the native long double is binary64. Use strtod to delimit the
 * subject sequence, then round the exact ratio to binary80 once.
 *
 * The smallest rounding midpoint is 2^-16446. Even a 65-bit numerator
 * times 5^16446 has fewer than 11600 decimal digits. Past this bound only
 * a nonzero tail matters. 12000 digits and at most 17000 powers of five
 * each need under 40000 bits before normalization. */
typedef struct {
    uint32_t limb[1280];
    unsigned count;
} darwin_magnitude;

static void magnitude_scale(darwin_magnitude *v, uint32_t multiplier, uint32_t digit)
{
    uint64_t carry = digit;
    for (unsigned i = 0; i < v->count; ++i) {
        carry += (uint64_t)v->limb[i] * multiplier;
        v->limb[i] = (uint32_t)carry;
        carry >>= 32;
    }
    if (carry) v->limb[v->count++] = (uint32_t)carry;
}

static int magnitude_bits(const darwin_magnitude *v)
{
    int n = (int)(v->count - 1u) * 32;
    for (uint32_t hi = v->limb[v->count - 1u]; hi; hi >>= 1) ++n;
    return n;
}

static void magnitude_shift(darwin_magnitude *v, unsigned bits)
{
    const unsigned words = bits / 32u;
    if (words) {
        memmove(v->limb + words, v->limb, v->count * sizeof(uint32_t));
        memset(v->limb, 0, words * sizeof(uint32_t));
        v->count += words;
    }
    if (bits % 32u) magnitude_scale(v, UINT32_C(1) << (bits % 32u), 0);
}

/* One binary digit of a quotient. */
static int magnitude_subtract(darwin_magnitude *n, const darwin_magnitude *d)
{
    if (n->count < d->count) return 0;
    if (n->count == d->count) {
        for (unsigned i = n->count; i-- > 0u;) {
            if (n->limb[i] < d->limb[i]) return 0;
            if (n->limb[i] > d->limb[i]) break;
        }
    }
    uint64_t borrow = 0;
    for (unsigned i = 0; i < n->count; ++i) {
        uint64_t x = (uint64_t)n->limb[i] - (i < d->count ? d->limb[i] : 0u) - borrow;
        n->limb[i] = (uint32_t)x;
        borrow = x >> 63;
    }
    while (n->count && !n->limb[n->count - 1u]) --n->count;
    return 1;
}

static int darwin_extended(const char *p, const char *end, uint64_t *mantissa, unsigned *se)
{
    darwin_magnitude n = {{0}, 0}, d = {{1}, 1};
    const uint64_t one = UINT64_C(1) << 63;
    int digits = 0, fraction = 0, power = 0, sticky = 0;
    *mantissa = *se = 0;
    if (p == end) return 0;
    while (p < end && isspace((unsigned char)*p)) ++p;
    if (*p == '-') *se = 0x8000u;
    if (*p == '+' || *p == '-') ++p;
    if (*p == 'n' || *p == 'N' || *p == 'i' || *p == 'I') {
        *se |= 0x7fffu;
        *mantissa = one | ((*p == 'n' || *p == 'N') ? one >> 1 : 0);
        return 0;
    }
    const int hex = end - p >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X');
    if (hex) p += 2;
    for (; p < end; ++p) {
        unsigned ch = (unsigned char)*p;
        if (ch == '.') { fraction = 1; continue; }
        if (hex ? !isxdigit(ch) : !isdigit(ch)) break;
        unsigned v = ch <= '9' ? ch - '0' : (ch | 32u) - 'a' + 10u;
        power -= fraction;
        if (!digits && !v) continue;
        if (digits < (hex ? 20 : 12000)) {
            magnitude_scale(&n, hex ? 16u : 10u, v);
            ++digits;
        } else {
            sticky |= v != 0;
            ++power;
        }
    }
    if (!digits) return 0;
    if (hex) power *= 4;
    if (p < end) {
        int exponent = 0;
        ++p;
        const int negative = p < end && *p == '-';
        if (p < end && (*p == '+' || *p == '-')) ++p;
        while (p < end && exponent < 10000000) exponent = exponent * 10 + (*p++ - '0');
        power += negative ? -exponent : exponent;
    }
    if (!hex) {
        if (digits + power > 5000) goto overflow;
        if (digits + power < -5000) return ERANGE;
        for (int i = 0; i < abs(power); ++i) magnitude_scale(power < 0 ? &d : &n, 5u, 0u);
    }
    int shift = magnitude_bits(&n) - magnitude_bits(&d);
    if (shift < 0) magnitude_shift(&n, (unsigned)-shift);
    else magnitude_shift(&d, (unsigned)shift);
    int exponent = power + shift;
    if (!magnitude_subtract(&n, &d)) {
        magnitude_scale(&n, 2u, 0u);
        magnitude_subtract(&n, &d);
        --exponent;
    }
    if (exponent > 16383) goto overflow;
    if (exponent < -16446) return ERANGE;
    int bits = exponent >= -16382 ? 64 : exponent + 16446;
    uint64_t value = bits ? 1u : 0u;
    for (int i = 1; i < bits; ++i) {
        magnitude_scale(&n, 2u, 0u);
        value = (value << 1) | (unsigned)magnitude_subtract(&n, &d);
    }
    const int inexact = !bits || n.count || sticky;
    magnitude_scale(&n, 2u, 0u);
    if ((!bits || magnitude_subtract(&n, &d)) && (sticky || n.count || (value & 1u))) {
        if (++value == 0) {
            value = one;
            if (++exponent > 16383) goto overflow;
        }
    }
    if (value >= one) *se |= exponent < -16382 ? 1u : (unsigned)(exponent + 16383);
    *mantissa = value;
    return exponent < -16382 && inexact ? ERANGE : 0;
overflow:
    *se |= 0x7fffu;
    *mantissa = one;
    return ERANGE;
}
