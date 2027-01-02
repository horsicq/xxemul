/* Copyright (c) 2027 hors<horsicq@gmail.com> */
/* The digits of a Double as .NET Framework finds them on x86: the x87 scales
 * the number by a power of ten, rounds it to an integer below 2^58 with 17 or
 * 18 digits, and the text is rounded again to the digits that are wanted. The
 * last digit can differ from the exact one, which x64 prints. */

typedef struct x87_number {
    uint64_t significand; /* the highest bit is set */
    int power;            /* of two */
} x87_number;

/* 10^16, 10^32, ... */
static const x87_number x87_powers[] = {
    {UINT64_C(0x8e1bc9bf04000000), -10}, {UINT64_C(0x9dc5ada82b70b59e), 43}, {UINT64_C(0xaf298d050e4395d7), 96},
    {UINT64_C(0xc2781f49ffcfa6d5), 149}, {UINT64_C(0xd7e77a8f87daf7fc), 202}, {UINT64_C(0xefb3ab16c59b14a3), 255},
    {UINT64_C(0x850fadc09923329e), 309}, {UINT64_C(0x93ba47c980e98ce0), 362}, {UINT64_C(0xa402b9c5a8d3a6e7), 415},
    {UINT64_C(0xb616a12b7fe617aa), 468}, {UINT64_C(0xca28a291859bbf93), 521}, {UINT64_C(0xe070f78d3927556b), 574},
    {UINT64_C(0xf92e0c3537826146), 627}, {UINT64_C(0x8a5296ffe33cc930), 681}, {UINT64_C(0x9991a6f3d6bf1766), 734},
    {UINT64_C(0xaa7eebfb9df9de8e), 787}, {UINT64_C(0xbd49d14aa79dbc82), 840}, {UINT64_C(0xd226fc195c6a2f8c), 893},
    {UINT64_C(0xe950df20247c83fd), 946}, {UINT64_C(0x81842f29f2cce376), 1000}, {UINT64_C(0x8fcac257558ee4e6), 1053},
    {UINT64_C(0x9fa42700db900ad2), 1106}, {UINT64_C(0xb13cc3832ef0c9ac), 1159}
};

static x87_number x87_normal(uint64_t significand, int power)
{
    x87_number result;
    while (!(significand >> 63)) {
        significand <<= 1;
        --power;
    }
    result.significand = significand;
    result.power = power;
    return result;
}

/* high.low * 2^power to 64 bits, half to even. The highest bit of high or the next one is set. */
static x87_number x87_rounded(uint64_t high, uint64_t low, int power)
{
    x87_number result;
    if (!(high >> 63)) {
        high = high << 1 | low >> 63;
        low <<= 1;
        --power;
    }
    if (low > UINT64_C(1) << 63 || (low == UINT64_C(1) << 63 && (high & 1))) {
        if (!++high) {
            high = UINT64_C(1) << 63;
            ++power;
        }
    }
    result.significand = high;
    result.power = power;
    return result;
}

static x87_number x87_product(x87_number a, x87_number b)
{
    const uint64_t a0 = (uint32_t)a.significand, a1 = a.significand >> 32, b0 = (uint32_t)b.significand, b1 = b.significand >> 32;
    const uint64_t cross = (a0 * b0 >> 32) + (uint32_t)(a1 * b0) + a0 * b1;
    return x87_rounded(a1 * b1 + (a1 * b0 >> 32) + (cross >> 32), cross << 32 | (uint32_t)(a0 * b0), a.power + b.power + 64);
}

static x87_number x87_quotient(x87_number a, x87_number b)
{
    uint64_t rest = a.significand, high = 0, low = 0;
    int i, carry = 0;
    for (i = 0; i < 128; ++i) {
        high = high << 1 | low >> 63;
        low <<= 1;
        if (carry || rest >= b.significand) {
            rest -= b.significand;
            low |= 1;
        }
        carry = (int)(rest >> 63);
        rest <<= 1;
    }
    return x87_rounded(high, low | (rest || carry), a.power - b.power - 63);
}

/* Up to 18 digits of a positive number; the decimal point is after the first *scale of them. */
static int x87_digits(double magnitude, char text[20], int *scale)
{
    static const uint64_t tens[] = {1u, 10u, 100u, 1000u, 10000u, 100000u, 1000000u, 10000000u, 100000000u, 1000000000u, UINT64_C(10000000000),
                                    UINT64_C(100000000000), UINT64_C(1000000000000), UINT64_C(10000000000000), UINT64_C(100000000000000),
                                    UINT64_C(1000000000000000)};
    int exponent, shift, count;
    unsigned size;
    uint64_t whole, rest;
    x87_number number;
    const double fraction = frexp(magnitude, &exponent);
    shift = (int)floor((58 - exponent) * 0.30102999566398119521);
    size = (unsigned)abs(shift);
    number = x87_normal((uint64_t)ldexp(fraction, 53), exponent - 53);
    if (size % 16) {
        const x87_number ten = x87_normal(tens[size % 16], 0);
        number = shift > 0 ? x87_product(number, ten) : x87_quotient(number, ten);
    }
    if (size / 16) {
        const x87_number ten = x87_powers[size / 16 - 1];
        number = shift > 0 ? x87_product(number, ten) : x87_quotient(number, ten);
    }
    /* FRNDINT: below 2^58, so at least 6 bits are left over. */
    whole = number.significand >> -number.power;
    rest = number.significand << (64 + number.power);
    if (rest > UINT64_C(1) << 63 || (rest == UINT64_C(1) << 63 && (whole & 1))) ++whole;
    count = snprintf(text, 20, "%llu", (unsigned long long)whole);
    *scale = count - shift;
    return count;
}
