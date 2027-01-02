/* Copyright (c) 2027 hors<horsicq@gmail.com> */
/* System.Math of .NET Framework: sine, cosine and tangent come from the x87 on
 * x86 and x64, and on x86 most of the other functions too. Its precision is set
 * to 53 bits there, which the transcendental instructions ignore. */

#include "xxemul_extended_math.inc"

/* Rounded to the 64 bits of a register, then to a Double. */
static double math_result(xm_pair number)
{
    uint64_t high, low;
    int exponent, negative = number.high < 0.0;
    double result;
    if (number.high == 0.0) return number.high;
    exponent = xm_bits(negative ? xm_negative(number) : number, &high, &low);
    high += low >> 63;
    result = high ? (double)high : 18446744073709551616.0;
    result = ldexp(result, exponent - 63);
    return negative ? -result : result;
}

/* Rounded to the 64 bits of a register. */
static xm_pair math_extended(xm_pair number)
{
    uint64_t high, low;
    int exponent, negative = number.high < 0.0;
    if (number.high == 0.0) return number;
    exponent = xm_bits(negative ? xm_negative(number) : number, &high, &low);
    high += low >> 63;
    if (!high) {
        high = UINT64_C(1) << 63;
        ++exponent;
    }
    number = xm_integer(high, exponent - 63);
    return negative ? xm_negative(number) : number;
}

static double math_trigonometric(char name, double x)
{
    const double size = fabs(x);
    xm_pair sine, cosine;
    int exponent;
    double mantissa;
    if (!isfinite(x)) return -(double)NAN;
    if (size >= 9223372036854775808.0) return name == 't' ? -(double)NAN : x; /* the x87 leaves the number as it is */
    if (size < 1e-9) return name == 'c' ? 1.0 : x;
    mantissa = frexp(size, &exponent);
    xm_sine_cosine((uint64_t)ldexp(mantissa, 64), exponent - 64, &sine, &cosine);
    if (x < 0) sine = xm_negative(sine);
    return math_result(name == 's' ? sine : name == 'c' ? cosine : xm_divide(math_extended(sine), math_extended(cosine)));
}

/* FPATAN for any numbers. */
static double math_atan2(double y, double x)
{
    xm_pair angle;
    int exponent;
    if (!isfinite(x) || !isfinite(y) || x == 0.0 || y == 0.0) return atan2(y, x);
    frexp(fabs(x), &exponent);
    if (ilogb(y) - ilogb(x) > 60 || ilogb(y) - ilogb(x) < -60) return atan2(y, x);
    angle = xm_arctangent(xm_number(ldexp(fabs(y), -exponent)), xm_number(ldexp(fabs(x), -exponent)));
    if (x < 0) angle = xm_add(xm_pi, xm_negative(angle));
    return math_result(y < 0 ? xm_negative(angle) : angle);
}

/* factor * log2(x), as FYL2X does it. */
static double math_logarithm(double x, uint64_t factor, int power)
{
    int exponent;
    xm_pair number;
    if (!(x > 0.0) || !isfinite(x)) return log(x);
    x = frexp(x, &exponent);
    if (x < 0.70710678118654752) {
        x *= 2;
        --exponent;
    }
    number = xm_divide(xm_log_plus_one(xm_number(x - 1.0)), xm_ln2);
    return math_result(xm_multiply(xm_add(number, xm_number(exponent)), xm_integer(factor, power)));
}

static double math_exponential(double x)
{
    double whole;
    xm_pair rest;
    if (!isfinite(x) || fabs(x) > 700.0 || x == 0.0) return exp(x);
    whole = rint(x / 0.69314718055994530942);
    rest = xm_add(xm_number(x), xm_negative(xm_multiply(xm_ln2, xm_number(whole))));
    return ldexp(math_result(xm_add(xm_exp_minus_one(rest), xm_number(1.0))), (int)whole);
}

/* The other side of a triangle with a hypotenuse of 1, in a register. */
static xm_pair math_side(double x)
{
    return math_extended(xm_square_root(xm_multiply(xm_two(1.0, -x), xm_two(1.0, x))));
}

static double math_asin(double x)
{
    xm_pair angle;
    if (!(fabs(x) < 1.0) || fabs(x) < 1e-9) return asin(x);
    angle = xm_arctangent(xm_number(fabs(x)), math_side(x));
    return math_result(x < 0 ? xm_negative(angle) : angle);
}

static double math_acos(double x)
{
    xm_pair angle;
    if (!(fabs(x) < 1.0) || fabs(x) < 1e-9) return acos(x);
    angle = xm_arctangent(math_side(x), xm_number(fabs(x)));
    return math_result(x < 0 ? xm_add(xm_pi, xm_negative(angle)) : angle);
}
static double math_atan(double x) { return math_atan2(x, 1.0); }
static double math_sin(double x) { return math_trigonometric('s', x); }
static double math_cos(double x) { return math_trigonometric('c', x); }
static double math_tan(double x) { return math_trigonometric('t', x); }
static double math_log(double x) { return math_logarithm(x, UINT64_C(0xb17217f7d1cf79ac), -64); }
static double math_log10(double x) { return !(x > 0.0) || !isfinite(x) ? log10(x) : math_logarithm(x, UINT64_C(0x9a209a84fbcff799), -65); }

/* The nearest Double, whatever library the emulator is built with. */
static double math_pow(double x, double y)
{
    const double size = fabs(x), plain = pow(x, y);
    int exponent;
    double mantissa, whole;
    xm_pair number;
    /* Unlike C, also for the power 0 and the base 1. */
    if (isnan(x) || isnan(y)) return isnan(x) ? x : y;
    if (x == -1.0 && isinf(y)) return -(double)NAN;
    if (!isfinite(plain) || plain == 0.0 || size == 1.0 || y == 0.0 || y == 1.0 || fabs(plain) < 1e-290 || fabs(plain) > 1e300) return plain;
    mantissa = frexp(size, &exponent);
    if (mantissa < 0.70710678118654752) {
        mantissa *= 2;
        --exponent;
    }
    number = xm_add(xm_log_plus_one(xm_number(mantissa - 1.0)), xm_multiply(xm_ln2, xm_number(exponent)));
    number = xm_multiply(number, xm_number(y));
    whole = rint(number.high / 0.69314718055994530942);
    number = xm_add(number, xm_negative(xm_multiply(xm_ln2, xm_number(whole))));
    number = xm_add(xm_exp_minus_one(number), xm_number(1.0));
    mantissa = ldexp(number.high, (int)whole);
    return plain < 0 ? -mantissa : mantissa;
}

/* A NaN that a calculation makes has the sign bit. */
static double math_nan(double result, double x, double y)
{
    return isnan(result) && !isnan(x) && !isnan(y) ? -fabs(result) : result;
}
