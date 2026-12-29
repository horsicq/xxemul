/* Copyright (c) 2026 hors<horsicq@gmail.com> */

enum { AF_ARITH, AF_COMPARE, AF_ROUND, AF_APPROX, AF_HORIZONTAL, AF_DOT, AF_FMA, AF_CONVERT, AF_TOINT, AF_FROMINT, AF_COMI };

static xxemul_status avx_float(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip,
                                unsigned kind, unsigned op, unsigned w, unsigned scalar)
{
    uint8_t a[32] = {0}, b[32] = {0}, c[32] = {0}, r[32] = {0};
    unsigned n = scalar ? 16u : in->opcode[0].size, flags = 0u;
    unsigned imm = (unsigned)in->opcode[in->operand_count - 1u].imm & 255u;
    unsigned merge = kind == AF_ARITH ? op != SSE_SQRT || scalar : kind == AF_COMPARE || kind == AF_HORIZONTAL || kind == AF_DOT;
    if ((kind == AF_APPROX || kind == AF_ROUND) && scalar) merge = 1u;
    xxemul_status s;
    if ((n != 16u && n != 32u) || avx_reg(&in->opcode[0]) < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (kind == AF_FMA) {
        s = avx_read(e, in, &in->opcode[0], ip, a, n, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[1], ip, b, n, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[2], ip, c, scalar ? w : n, 0u);
    } else {
        s = XXEMUL_STATUS_OK;
        if (merge) s = avx_read(e, in, &in->opcode[1], ip, a, n, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[merge ? 2u : 1u], ip, b, scalar ? w : n, 0u);
    }
    if (s != XXEMUL_STATUS_OK) return s;
    memcpy(r, a, n);
    const unsigned lanes = scalar ? 1u : n / w;
    const uint32_t control = e->x86_mxcsr;
    if (kind == AF_ARITH && (n == 16u || xxemul_x86_sse_masked(e))) {
        for (unsigned at = 0u; at < n && s == XXEMUL_STATUS_OK; at += 16u)
            s = xxemul_x86_sse_arithmetic(e, op, w, scalar ? 1u : 16u / w, r + at, b + at);
        return s == XXEMUL_STATUS_OK ? avx_write(e, in, &in->opcode[0], ip, r, n, 0u) : s;
    }
    if (kind == AF_FMA && scalar) {
        unsigned order = op & 3u, action = op >> 2u;
        uint64_t x = avx_get(a, w), y = avx_get(b, w), z = avx_get(c, w);
        uint64_t p = order == 0u ? x : y, q = order == 1u ? x : z, addend = order == 0u ? y : order == 1u ? z : x;
        s = sse_fused(e, w, r, p, q, addend, action == 2u || action == 3u, action == 1u || action == 3u);
        return s == XXEMUL_STATUS_OK ? avx_write(e, in, &in->opcode[0], ip, r, n, 0u) : s;
    }
    if (kind == AF_DOT) {
        uint64_t products[8] = {0}, partial[4] = {0}, sums[2] = {0};
        for (unsigned i = 0; i < lanes; ++i) if (imm & (16u << (i % (16u / w))))
            products[i] = sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_MUL, w,
                                                  avx_get(a + i * w, w), avx_get(b + i * w, w), 0u, &flags);
        s = xxemul_x86_sse_complete(e, flags);
        if (s != XXEMUL_STATUS_OK) return s;
        flags = 0;
        for (unsigned i = 0; i < lanes / 2u; ++i)
            partial[i] = sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_ADD, w, products[i * 2u], products[i * 2u + 1u], 0u, &flags);
        s = xxemul_x86_sse_complete(e, flags);
        if (s != XXEMUL_STATUS_OK) return s;
        flags = 0;
        for (unsigned i = 0; i < n / 16u; ++i)
            sums[i] = w == 8u ? partial[i] : sse_portable_arithmetic(control, XXEMUL_PACKED128_SCALAR_ADD, w, partial[i * 2u], partial[i * 2u + 1u], 0u, &flags);
        for (unsigned i = 0; i < lanes; ++i) avx_put(r + i * w, w, (imm & (1u << (i % (16u / w)))) ? sums[i / (16u / w)] : 0u);
    } else for (unsigned i = 0; i < lanes; ++i) {
        uint64_t x = avx_get(a + i * w, w), y = avx_get(b + i * w, w), z = avx_get(c + i * w, w), v;
        if (kind == AF_ARITH) {
            if (op == SSE_SQRT) x = 0u;
            v = sse_portable_arithmetic(control, op, w, x, y, 0u, &flags);
        } else if (kind == AF_COMPARE) {
            static const uint8_t accepted[16] = {2,1,3,8,13,14,12,7,10,9,11,0,5,6,4,15};
            /* Relations are LESS=1, EQUAL=2, GREATER=4, UNORDERED=8. */
            const unsigned predicate = imm & 31u;
            unsigned relation = sse_relation(control, x, y, w, (int)((UINT32_C(0x99996666) >> predicate) & 1u), &flags);
            v = accepted[predicate & 15u] & relation ? UINT64_MAX : 0u;
        } else if (kind == AF_ROUND) v = sse_round_integral(control, y, w, imm, &flags);
        else if (kind == AF_APPROX) {
            uint32_t input = (uint32_t)y;
            if ((input & UINT32_C(0x7fffffff)) < UINT32_C(0x00800000)) input &= UINT32_C(0x80000000);
            v = sse_approximate(input, (int)op);
            if ((v & UINT32_C(0x7fffffff)) < UINT32_C(0x00800000)) v &= UINT32_C(0x80000000);
        }
        else if (kind == AF_HORIZONTAL) {
            unsigned operation = op == SSE_HADD || (op == SSE_ADDSUB && (i & 1u)) ? XXEMUL_PACKED128_SCALAR_ADD : XXEMUL_PACKED128_SCALAR_SUB;
            if (op != SSE_ADDSUB) {
                unsigned lane = i * w / 16u, j = i % (16u / w);
                const uint8_t *source = (j < 8u / w ? a : b) + lane * 16u + (j % (8u / w)) * w * 2u;
                x = avx_get(source, w); y = avx_get(source + w, w);
            }
            v = sse_portable_arithmetic(control, operation, w, x, y, 0u, &flags);
        } else if (kind == AF_FMA) {
            unsigned order = op & 3u, action = op >> 2u;
            uint64_t p = order == 1u ? y : x, q = order == 1u ? x : z, add = order == 2u ? x : order == 1u ? z : y;
            if (order == 2u) p = y;
            unsigned negate_product = action == 2u || action == 3u;
            unsigned negate_addend = action == 1u || action == 3u || (action == 4u && !(i & 1u)) || (action == 5u && (i & 1u));
            v = sse_portable_arithmetic(control, SSE_FMA, w, p ^ (negate_product ? sse_sign(w) : 0u), q,
                                         add ^ (negate_addend ? sse_sign(w) : 0u), &flags);
            const uint64_t infinity = sse_infinity(w), sign = sse_sign(w);
            uint64_t nan = (p & ~sign) > infinity ? p : (q & ~sign) > infinity ? q : (add & ~sign) > infinity ? add : 0u;
            if (nan) v = nan | (UINT64_C(1) << (sse_fraction_bits(w) - 1u));
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        avx_put(r + i * w, w, v);
    }
    s = xxemul_x86_sse_complete(e, flags);
    return s == XXEMUL_STATUS_OK ? avx_write(e, in, &in->opcode[0], ip, r, n, 0u) : s;
}

static uint32_t avx_half_to_single(uint16_t h, unsigned *flags)
{
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16u, fraction = h & 1023u, exponent = (h >> 10u) & 31u;
    if (exponent == 31u) {
        if (fraction) { if (!(fraction & 512u)) *flags |= SSE_INVALID; fraction |= 512u; }
        return sign | UINT32_C(0x7f800000) | (fraction << 13u);
    }
    if (exponent) return sign | ((exponent + 112u) << 23u) | (fraction << 13u);
    if (!fraction) return sign;
    exponent = 113u;
    while (!(fraction & 1024u)) { fraction <<= 1u; --exponent; }
    return sign | (exponent << 23u) | ((fraction & 1023u) << 13u);
}

static uint16_t avx_single_to_half(uint32_t control, uint32_t bits, unsigned imm, unsigned *flags)
{
    const unsigned negative = bits >> 31u, mode = imm & 4u ? sse_rounding(control) : imm & 3u;
    const uint16_t sign = negative ? 0x8000u : 0u;
    uint32_t magnitude = bits & UINT32_C(0x7fffffff);
    if (magnitude >= UINT32_C(0x7f800000)) {
        unsigned payload = magnitude & 0x7fffffu;
        if (payload && !(payload & 0x400000u)) *flags |= SSE_INVALID;
        return sign | 0x7c00u | (payload ? (uint16_t)((payload >> 13u) | 512u) : 0u);
    }
    /* F16C ignores FTZ. DAZ still applies to single-precision inputs. */
    if (sse_denormal(magnitude, 4u)) {
        if (control & SSE_DAZ) return sign;
        *flags |= SSE_DENORMAL;
    }
    if (!magnitude) return sign;
    sse_finite v = sse_unpack(magnitude, 4u);
    int top = 0;
    for (uint64_t t = v.significand; t >>= 1u;) ++top;
    int exponent = top + v.scale;
    int shift = (exponent < -14 ? -14 : exponent) - 10 - v.scale;
    int inexact = 0;
    uint64_t rounded = shift > 0 ? sse_round_shift(v.significand, (unsigned)shift, mode, (int)negative, &inexact) : v.significand << (unsigned)-shift;
    if (exponent < -14) {
        int full_inexact = 0;
        int full_shift = top - 10;
        uint64_t full = full_shift > 0 ? sse_round_shift(v.significand, (unsigned)full_shift, mode, (int)negative, &full_inexact) :
                                        v.significand << (unsigned)-full_shift;
        int tiny = exponent + (full == 2048u) < -14;
        if (tiny && !(control & (SSE_UNDERFLOW << 7u))) {
            *flags |= SSE_UNDERFLOW | (full_inexact ? SSE_INEXACT : 0u);
            return sign;
        }
        if (tiny && inexact) *flags |= SSE_UNDERFLOW;
        if (inexact) *flags |= SSE_INEXACT;
        return sign | (uint16_t)rounded;
    }
    if (rounded == 2048u) { rounded >>= 1u; ++exponent; }
    if (exponent > 15) {
        *flags |= SSE_OVERFLOW;
        if (inexact || (control & (SSE_OVERFLOW << 7u))) *flags |= SSE_INEXACT;
        return sign | (mode == 0u || mode == (negative ? 1u : 2u) ? 0x7c00u : 0x7bffu);
    }
    if (inexact) *flags |= SSE_INEXACT;
    return sign | (uint16_t)((exponent + 15) << 10u) | (uint16_t)(rounded & 1023u);
}

static xxemul_status avx_convert(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip,
                                  unsigned from, unsigned to, unsigned kind, unsigned scalar)
{
    uint8_t a[32] = {0}, r[32] = {0};
    unsigned flags = 0, lanes, output, imm = (unsigned)in->opcode[in->operand_count - 1u].imm & 255u;
    const cdisasm_x86_operand *src = &in->opcode[scalar && kind != AF_TOINT ? 2u : 1u];
    xxemul_status s = XXEMUL_STATUS_OK;
    if (scalar) {
        lanes = 1u; output = 16u;
        if (kind == AF_TOINT) to = in->opcode[0].size;
        if (kind != AF_TOINT) s = avx_read(e, in, &in->opcode[1], ip, r, 16u, 0u);
    } else {
        unsigned vector = in->opcode[0].size > src->size ? in->opcode[0].size : src->size;
        if (vector != 16u && vector != 32u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        lanes = vector / (from > to ? from : to);
        output = lanes * to;
    }
    if (s != XXEMUL_STATUS_OK) return s;
    if (in->opcode[0].type == CDISASM_OPERAND_MEMORY) {
        s = avx_preflight_write(e, in, &in->opcode[0], ip, output);
        if (s != XXEMUL_STATUS_OK) return s;
    }
    if (kind == AF_FROMINT && scalar) {
        uint64_t bits;
        s = avx_scalar_read(e, in, src, ip, &bits);
        if (s != XXEMUL_STATUS_OK) return s;
        from = src->size;
        avx_put(a, from, bits);
    } else s = avx_read(e, in, src, ip, a, lanes * from, 0u);
    if (s != XXEMUL_STATUS_OK) return s;
    for (unsigned i = 0; i < lanes; ++i) {
        uint64_t bits = avx_get(a + i * from, from), v;
        if (from == 2u) v = avx_half_to_single((uint16_t)bits, &flags);
        else if (to == 2u) v = avx_single_to_half(e->x86_mxcsr, (uint32_t)bits, imm, &flags);
        else if (kind == AF_FROMINT) v = sse_from_integer(e->x86_mxcsr, avx_signed(bits, from), to, &flags);
        else if (kind == AF_TOINT) v = sse_to_integer(e->x86_mxcsr, bits, from, scalar ? in->opcode[0].size : to, (int)(scalar >> 1u), &flags);
        else if (kind == AF_TOINT + 16u) v = sse_to_integer(e->x86_mxcsr, bits, from, to, 1, &flags);
        else v = sse_convert(e->x86_mxcsr, bits, from, to, &flags);
        avx_put(r + i * to, to, v);
    }
    s = xxemul_x86_sse_complete(e, flags);
    if (s != XXEMUL_STATUS_OK) return s;
    if (scalar && kind == AF_TOINT) return avx_scalar_write(e, in, &in->opcode[0], ip, avx_get(r, to));
    return avx_write(e, in, &in->opcode[0], ip, r, output, 0u);
}
