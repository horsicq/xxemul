/* Copyright (c) 2026 hors<horsicq@gmail.com> */

enum {
    AI_ADD, AI_SUB, AI_ADDS, AI_ADDUS, AI_SUBS, AI_SUBUS, AI_EQ, AI_GT,
    AI_MIN, AI_MINU, AI_MAX, AI_MAXU, AI_AVG, AI_MULLO, AI_MULHI, AI_MULHIU,
    AI_MULHRS, AI_SIGN, AI_ABS, AI_AND, AI_ANDN, AI_OR, AI_XOR,
    AI_UNPACKL, AI_UNPACKH, AI_PACKSS, AI_PACKUS, AI_MADD, AI_MADDUS,
    AI_MULDQ, AI_MULUDQ, AI_SAD, AI_HADD, AI_HSUB, AI_HADDS, AI_HSUBS,
    AI_SHL, AI_SHR, AI_SAR, AI_SHLV, AI_SHRV, AI_SARV, AI_SHUFB, AI_SHUFD,
    AI_SHUFLW, AI_SHUFHW, AI_ALIGN, AI_BLEND, AI_BLENDV, AI_SLLDQ, AI_SRLDQ,
    AI_SHUFPS, AI_SHUFPD, AI_MPSAD, AI_MINPOS
};

static int64_t avx_signed(uint64_t x, unsigned w)
{
    if (w == 8u) return x <= INT64_MAX ? (int64_t)x : -1 - (int64_t)(~x);
    const uint64_t sign = UINT64_C(1) << (w * 8u - 1u);
    return (int64_t)(x & (sign - 1u)) - (int64_t)(x & sign);
}

static uint64_t avx_saturate(int64_t v, unsigned bits, int unsigned_result)
{
    const int64_t high = (INT64_C(1) << (bits - (unsigned_result ? 0u : 1u))) - 1;
    const int64_t low = unsigned_result ? 0 : -high - 1;
    return (uint64_t)(v < low ? low : v > high ? high : v);
}

static uint64_t avx_shift(uint64_t a, uint64_t count, unsigned w, unsigned op)
{
    unsigned bits = w * 8u;
    if (op == AI_SAR || op == AI_SARV) {
        const uint64_t fill = a & (UINT64_C(1) << (bits - 1u)) ? UINT64_MAX : 0u;
        if (count >= bits) return fill;
        return count ? (a >> count) | (fill << (bits - (unsigned)count)) : a;
    }
    if (count >= bits) return 0u;
    return op == AI_SHL || op == AI_SHLV ? a << count : a >> count;
}

static xxemul_status avx_integer(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, unsigned op, unsigned w)
{
    uint8_t a[32] = {0}, b[32] = {0}, m[32] = {0}, r[32] = {0};
    unsigned n = in->opcode[0].size;
    const int vex = (in->opcode_flags & CDISASM_PREFIX_VEX) != 0u;
    unsigned unary = op == AI_ABS || op == AI_SHUFD || op == AI_SHUFLW || op == AI_SHUFHW || op == AI_MINPOS;
    unsigned immediate = op == AI_SHUFD || op == AI_SHUFLW || op == AI_SHUFHW || op == AI_ALIGN || op == AI_BLEND ||
                         op == AI_SLLDQ || op == AI_SRLDQ || op == AI_SHUFPS || op == AI_SHUFPD || op == AI_MPSAD;
    unsigned uniform = op == AI_SHL || op == AI_SHR || op == AI_SAR;
    unsigned imm = 0u;
    uint64_t count = 0;
    if ((n != 16u && n != 32u) || avx_reg(&in->opcode[0]) < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    const cdisasm_x86_operand *src1 = &in->opcode[unary ? 1u : vex ? 1u : 0u];
    const cdisasm_x86_operand *src2 = &in->opcode[vex ? 2u : 1u];
    if (immediate) imm = (unsigned)in->opcode[in->operand_count - 1u].imm & 255u;
    /* Legacy SSE forms need aligned memory; VEX forms do not. */
    const unsigned alignment = vex ? 0u : 16u;
    xxemul_status s = avx_read(e, in, src1, ip, a, n, alignment);
    if (s != XXEMUL_STATUS_OK) return s;
    if (uniform) {
        if (src2->type == CDISASM_OPERAND_IMMEDIATE) count = src2->imm & 255u;
        else {
            s = avx_read(e, in, src2, ip, b, 16u, alignment);
            count = avx_get(b, 8u);
        }
    } else if (!unary && op != AI_SLLDQ && op != AI_SRLDQ) s = avx_read(e, in, src2, ip, b, n, alignment);
    if (s != XXEMUL_STATUS_OK) return s;
    if (op == AI_BLENDV) {
        s = avx_read(e, in, &in->opcode[3], ip, m, n, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
    }
    if (op == AI_MINPOS) {
        unsigned minimum = 65535u, at = 0;
        for (unsigned i = 0; i < 8u; ++i) {
            unsigned x = (unsigned)avx_get(a + i * 2u, 2u);
            if (x < minimum) { minimum = x; at = i; }
        }
        avx_put(r, 2u, minimum); avx_put(r + 2u, 2u, at);
        return avx_write(e, in, &in->opcode[0], ip, r, 16u, 0u);
    }
    for (unsigned lane = 0; lane < n; lane += 16u) {
        const uint8_t *aa = a + lane, *bb = b + lane;
        uint8_t *rr = r + lane;
        if (op == AI_ALIGN || op == AI_SLLDQ || op == AI_SRLDQ || op == AI_SHUFB) {
            for (unsigned i = 0; i < 16u; ++i) {
                unsigned k = i + imm;
                if (op == AI_ALIGN) rr[i] = k < 16u ? bb[k] : k < 32u ? aa[k - 16u] : 0;
                else if (op == AI_SLLDQ) rr[i] = imm <= i ? aa[i - imm] : 0;
                else if (op == AI_SRLDQ) rr[i] = k < 16u ? aa[k] : 0;
                else rr[i] = bb[i] & 128u ? 0 : aa[bb[i] & 15u];
            }
            continue;
        }
        if (op == AI_SHUFD || op == AI_SHUFLW || op == AI_SHUFHW) {
            memcpy(rr, aa, 16u);
            unsigned start = op == AI_SHUFHW ? 8u : 0u, width = op == AI_SHUFD ? 4u : 2u;
            for (unsigned i = 0; i < 4u; ++i) memcpy(rr + start + i * width, aa + start + ((imm >> (2u * i)) & 3u) * width, width);
            continue;
        }
        if (op == AI_MPSAD) {
            unsigned control = (imm >> (lane ? 3u : 0u)) & 7u;
            for (unsigned i = 0; i < 8u; ++i) {
                unsigned sum = 0;
                for (unsigned j = 0; j < 4u; ++j) {
                    int d = (int)aa[((control >> 2u) * 4u) + i + j] - bb[(control & 3u) * 4u + j];
                    sum += (unsigned)(d < 0 ? -d : d);
                }
                avx_put(rr + i * 2u, 2u, sum);
            }
            continue;
        }
        for (unsigned i = 0; i < 16u; i += w) {
            uint64_t x = avx_get(aa + i, w), y = avx_get(bb + i, w), v = 0;
            int64_t sx = avx_signed(x, w), sy = avx_signed(y, w);
            switch (op) {
                case AI_ADD: v = x + y; break;
                case AI_SUB: v = x - y; break;
                case AI_ADDS: v = avx_saturate(sx + sy, w * 8u, 0); break;
                case AI_SUBS: v = avx_saturate(sx - sy, w * 8u, 0); break;
                case AI_ADDUS: v = avx_saturate((int64_t)x + (int64_t)y, w * 8u, 1); break;
                case AI_SUBUS: v = x > y ? x - y : 0u; break;
                case AI_EQ: v = x == y ? UINT64_MAX : 0u; break;
                case AI_GT: v = sx > sy ? UINT64_MAX : 0u; break;
                case AI_MIN: v = sx < sy ? x : y; break;
                case AI_MAX: v = sx > sy ? x : y; break;
                case AI_MINU: v = x < y ? x : y; break;
                case AI_MAXU: v = x > y ? x : y; break;
                case AI_AVG: v = (x + y + 1u) >> 1u; break;
                case AI_MULLO: v = x * y; break;
                case AI_MULHI: v = (uint64_t)(sx * sy) >> 16u; break;
                case AI_MULHIU: v = x * y >> 16u; break;
                case AI_MULHRS: v = (uint64_t)(sx * sy + 16384) >> 15u; break;
                case AI_SIGN: v = sy < 0 ? 0u - x : sy ? x : 0u; break;
                case AI_ABS: v = sx < 0 ? 0u - x : x; break;
                case AI_AND: v = x & y; break;
                case AI_ANDN: v = ~x & y; break;
                case AI_OR: v = x | y; break;
                case AI_XOR: v = x ^ y; break;
                case AI_SHL: case AI_SHR: case AI_SAR: v = avx_shift(x, count, w, op); break;
                case AI_SHLV: case AI_SHRV: case AI_SARV: v = avx_shift(x, y, w, op); break;
                case AI_BLEND: {
                    unsigned bit = i / w + (w == 2u ? 0u : lane / w);
                    v = imm & (1u << bit) ? y : x;
                    break;
                }
                case AI_BLENDV: v = m[lane + i + w - 1u] & 128u ? y : x; break;
                case AI_UNPACKL: case AI_UNPACKH: {
                    unsigned from = (op == AI_UNPACKH ? 8u : 0u) + (i / (2u * w)) * w;
                    v = avx_get((i / w & 1u ? bb : aa) + from, w);
                    break;
                }
                case AI_PACKSS: case AI_PACKUS: {
                    int64_t va = avx_signed(avx_get(aa + i, w), w), vb = avx_signed(avx_get(bb + i, w), w);
                    avx_put(rr + i / 2u, w / 2u, avx_saturate(va, w * 4u, op == AI_PACKUS));
                    avx_put(rr + 8u + i / 2u, w / 2u, avx_saturate(vb, w * 4u, op == AI_PACKUS));
                    continue;
                }
                case AI_MULDQ: case AI_MULUDQ:
                    v = op == AI_MULDQ ? (uint64_t)(avx_signed(x & UINT32_MAX, 4u) * avx_signed(y & UINT32_MAX, 4u)) :
                                         (x & UINT32_MAX) * (y & UINT32_MAX);
                    break;
                case AI_MADD: {
                    int64_t z = avx_signed(x & 65535u, 2u) * avx_signed(y & 65535u, 2u) +
                                avx_signed(x >> 16u, 2u) * avx_signed(y >> 16u, 2u);
                    v = (uint64_t)z;
                    break;
                }
                case AI_MADDUS:
                    v = avx_saturate((int64_t)(x & 255u) * avx_signed(y & 255u, 1u) +
                                     (int64_t)(x >> 8u) * avx_signed(y >> 8u, 1u), 16u, 0);
                    break;
                case AI_SAD:
                    for (unsigned j = 0; j < 8u; ++j) {
                        int d = (int)aa[i + j] - bb[i + j];
                        v += (unsigned)(d < 0 ? -d : d);
                    }
                    break;
                case AI_HADD: case AI_HSUB: case AI_HADDS: case AI_HSUBS: {
                    const uint8_t *from = (i < 8u ? aa : bb) + (i % 8u) * 2u;
                    int64_t left = avx_signed(avx_get(from, w), w), right = avx_signed(avx_get(from + w, w), w);
                    int64_t value = op == AI_HADD || op == AI_HADDS ? left + right : left - right;
                    v = op == AI_HADDS || op == AI_HSUBS ? avx_saturate(value, 16u, 0) : (uint64_t)value;
                    break;
                }
                case AI_SHUFPS: v = avx_get((i < 8u ? aa : bb) + ((imm >> (i / 2u)) & 3u) * 4u, 4u); break;
                case AI_SHUFPD: v = avx_get((i ? bb : aa) + ((imm >> ((lane + i) / 8u)) & 1u) * 8u, 8u); break;
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            avx_put(rr + i, w, v);
        }
    }
    return avx_write(e, in, &in->opcode[0], ip, r, n, 0u);
}
