/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* FFP holds the explicit 24-bit significand in the high three bytes.
 * The low byte contains the sign and a base-2 exponent biased by 64. */
static double amiga_ffp_value(uint32_t bits)
{
    double fraction = (double)(bits >> 8);
    if (!(bits & 127)) return 0;
    return ldexp(bits & 128 ? -fraction : fraction, (int)(bits & 127) - 64 - 24);
}

static uint32_t amiga_ffp_bits(double value, int *overflow)
{
    const uint32_t sign = signbit(value) ? 128u : 0u;
    int exponent;
    uint32_t fraction;
    if (!isfinite(value) || fabs(value) >= 0x1p63) {
        *overflow = 1;
        return isnan(value) ? 0 : 0xffffff7fu | sign;
    }
    if (value == 0) return 0;
    fraction = (uint32_t)(frexp(fabs(value), &exponent) * 16777216.0 + 0.5);
    if (fraction == 0x1000000) {
        fraction >>= 1;
        ++exponent;
    }
    if (exponent < -63) return 0;
    if (exponent > 63) {
        *overflow = 1;
        return 0xffffff7fu | sign;
    }
    return fraction << 8 | sign | (uint32_t)(exponent + 64);
}

static double amiga_single_value(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static double amiga_double_value(uint32_t hi, uint32_t lo)
{
    uint64_t bits = (uint64_t)hi << 32 | lo;
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static uint64_t amiga_float_bits(unsigned lib, double value, int *overflow)
{
    if (lib == LIB_FFP || lib == LIB_TRANS) return amiga_ffp_bits(value, overflow);
    if (lib == LIB_DP || lib == LIB_DPTRANS) {
        uint64_t bits;
        memcpy(&bits, &value, sizeof(bits));
        return bits;
    } else {
        const float single = (float)value;
        uint32_t bits;
        memcpy(&bits, &single, sizeof(bits));
        if (isfinite(value) && !isfinite(single)) *overflow = 1;
        return bits;
    }
}

static void amiga_math_flags(xxemul_m68k_state *r, double result, int overflow)
{
    r->sr = (uint16_t)((r->sr & ~15u) | (result < 0 ? 8u : result == 0 ? 4u : 0u) | (overflow ? 2u : 0u));
}

static void math_call(xxemul_amigaos *p, unsigned lib, unsigned lvo)
{
    xxemul_m68k_state *r = &p->e->m68k;
    const int ffp = lib == LIB_FFP || lib == LIB_TRANS, wide = lib == LIB_DP || lib == LIB_DPTRANS;
    double x, y, result;
    uint64_t bits;
    int overflow = 0;
    if (wide) {
        x = amiga_double_value(r->d[0], r->d[1]);
        y = amiga_double_value(r->d[2], r->d[3]);
    } else if (ffp) {
        x = amiga_ffp_value(r->d[0]);
        y = amiga_ffp_value(r->d[1]);
    } else {
        x = amiga_single_value(r->d[0]);
        y = amiga_single_value(r->d[1]);
    }
    if (lib == LIB_FFP || lib == LIB_SP || lib == LIB_DP) {
        switch (lvo) {
            case 30: /* Fix */
                result = trunc(x);
                if (isnan(result) || result < INT32_MIN || result > INT32_MAX) {
                    result = result > 0 ? INT32_MAX : INT32_MIN;
                    overflow = 1;
                }
                r->d[0] = (uint32_t)(int32_t)result;
                amiga_math_flags(r, result, overflow);
                return;
            case 36: result = (double)(int32_t)r->d[0]; break;
            case 42: case 48:
                if (lvo == 48) {
                    if (ffp) x = y; /* SPTst takes D1 */
                    y = 0;
                }
                result = x < y ? -1 : x > y ? 1 : 0;
                r->d[0] = (uint32_t)(int32_t)result;
                /* SPCmp branches compare D1 against D0, while the integer
                 * result is the sign of D0 minus D1 (mathffp autodocs). */
                amiga_math_flags(r, ffp && lvo == 42 ? -result : result, isnan(x) || isnan(y));
                return;
            case 54: result = fabs(x); break;
            case 60: result = -x; break;
            case 66: result = x + y; break;
            case 72: result = x - y; break;
            case 78: result = x * y; break;
            case 84: result = x / y; break;
            case 90: result = floor(x); break;
            case 96: result = ceil(x); break;
            default: unknown(p, lib, lvo); return;
        }
    } else {
        switch (lvo) {
            case 30: result = atan(x); break;
            case 36: result = sin(x); break;
            case 42: result = cos(x); break;
            case 48: result = tan(x); break;
            case 54: {
                uint32_t dest = ffp ? r->d[1] : r->a[0];
                bits = amiga_float_bits(lib, cos(x), &overflow);
                if (wide) store_number(p, dest, (uint32_t)(bits >> 32));
                store_number(p, dest + (wide ? 4 : 0), (uint32_t)bits);
                result = sin(x);
                break;
            }
            case 60: result = sinh(x); break;
            case 66: result = cosh(x); break;
            case 72: result = tanh(x); break;
            case 78: result = exp(x); break;
            case 84: result = log(x); break;
            case 90: result = pow(x, y); break;
            case 96: result = sqrt(x); break;
            case 102: /* Tieee and Fieee convert between local and IEEE single. */
                if (lib != LIB_SPTRANS) r->d[0] = (uint32_t)amiga_float_bits(LIB_SP, x, &overflow);
                amiga_math_flags(r, amiga_single_value(r->d[0]), overflow);
                return;
            case 108:
                if (lib == LIB_SPTRANS) {
                    amiga_math_flags(r, x, 0);
                    return;
                }
                result = amiga_single_value(r->d[0]);
                break;
            case 114: result = asin(x); break;
            case 120: result = acos(x); break;
            case 126: result = log10(x); break;
            default: unknown(p, lib, lvo); return;
        }
    }
    bits = amiga_float_bits(lib, result, &overflow);
    if (wide) {
        r->d[0] = (uint32_t)(bits >> 32);
        r->d[1] = (uint32_t)bits;
    } else {
        r->d[0] = (uint32_t)bits;
        result = ffp ? amiga_ffp_value(r->d[0]) : amiga_single_value(r->d[0]);
    }
    amiga_math_flags(r, result, overflow || !isfinite(result));
}
