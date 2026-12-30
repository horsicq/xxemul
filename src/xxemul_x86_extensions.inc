/* SPDX-License-Identifier: MIT */
/* Individual x86 operations. Byte buffers are in architectural order,
 * with the least significant doubleword at offset zero. */
static uint32_t x86_ror32(uint32_t x, unsigned shift)
{
    return (x >> shift) | (x << (32u - shift));
}

static void x86_sha_instruction(unsigned op, const uint8_t *left, const uint8_t *right,
                                const uint8_t *xmm0, unsigned imm, uint8_t *out)
{
    uint32_t x[4], y[4], z[4];
    for (unsigned i = 0; i < 4; ++i) {
        x[i] = (uint32_t)avx_get(left + 4u * i, 4);
        y[i] = (uint32_t)avx_get(right + 4u * i, 4);
    }
    switch (op) {
        case CDISASM_X86_NAME_SHA1MSG1:
            z[3] = x[3] ^ x[1]; z[2] = x[2] ^ x[0];
            z[1] = x[1] ^ y[3]; z[0] = x[0] ^ y[2];
            break;
        case CDISASM_X86_NAME_SHA1MSG2:
            for (unsigned i = 3; i; --i) z[i] = x86_ror32(x[i] ^ y[i - 1], 31);
            z[0] = x86_ror32(x[0] ^ z[3], 31);
            break;
        case CDISASM_X86_NAME_SHA1NEXTE:
            memcpy(z, y, sizeof(z));
            z[3] += x86_ror32(x[3], 2);
            break;
        case CDISASM_X86_NAME_SHA1RNDS4: {
            static const uint32_t k[4] = {0x5a827999u, 0x6ed9eba1u, 0x8f1bbcdcu, 0xca62c1d6u};
            uint32_t a = x[3], b = x[2], c = x[1], d = x[0], e = 0;
            imm &= 3u;
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t f = imm == 0 ? (b & c) ^ (~b & d) : imm == 2 ? (b & c) ^ (b & d) ^ (c & d) : b ^ c ^ d;
                uint32_t next = x86_ror32(a, 27) + f + e + y[3 - i] + k[imm];
                e = d; d = c; c = x86_ror32(b, 2); b = a; a = next;
            }
            z[3] = a; z[2] = b; z[1] = c; z[0] = d;
            break;
        }
        case CDISASM_X86_NAME_SHA256MSG1:
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t w = i < 3 ? x[i + 1] : y[0];
                z[i] = x[i] + (x86_ror32(w, 7) ^ x86_ror32(w, 18) ^ (w >> 3));
            }
            break;
        case CDISASM_X86_NAME_SHA256MSG2:
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t w = i < 2 ? y[i + 2] : z[i - 2];
                z[i] = x[i] + (x86_ror32(w, 17) ^ x86_ror32(w, 19) ^ (w >> 10));
            }
            break;
        default: { /* SHA256RNDS2 has implicit input XMM0, low two dwords. */
            uint32_t a = y[3], b = y[2], c = x[3], d = x[2], e = y[1], f = y[0], g = x[1], h = x[0];
            for (unsigned i = 0; i < 2; ++i) {
                uint32_t s1 = x86_ror32(e, 6) ^ x86_ror32(e, 11) ^ x86_ror32(e, 25);
                uint32_t s0 = x86_ror32(a, 2) ^ x86_ror32(a, 13) ^ x86_ror32(a, 22);
                uint32_t t1 = h + s1 + ((e & f) ^ (~e & g)) + (uint32_t)avx_get(xmm0 + 4 * i, 4);
                uint32_t t2 = s0 + ((a & b) ^ (a & c) ^ (b & c));
                h = g; g = f; f = e; e = d + t1;
                d = c; c = b; b = a; a = t1 + t2;
            }
            z[3] = a; z[2] = b; z[1] = e; z[0] = f;
            break;
        }
    }
    for (unsigned i = 0; i < 4; ++i) avx_put(out + 4u * i, 4, z[i]);
}

static void x86_inverse_mix(const uint8_t *input, uint8_t *result)
{
    for (unsigned i = 0; i < 16; i += 4) {
        uint8_t v[4], sum = 0;
        for (unsigned j = 0; j < 4; ++j) {
            uint8_t pair = input[i + j] ^ input[i + (j ^ 2u)];
            v[j] = input[i + j] ^ xxemul_x86_aes_xtime(xxemul_x86_aes_xtime(pair));
            sum ^= v[j];
        }
        for (unsigned j = 0; j < 4; ++j)
            result[i + j] = v[j] ^ sum ^ xxemul_x86_aes_xtime(v[j] ^ v[(j + 1u) & 3u]);
    }
}

static void x86_inverse_round(const uint8_t *state, const uint8_t *key, int last, uint8_t *result)
{
    static const uint8_t inverse[256] = {
        0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e, 0x81, 0xf3, 0xd7, 0xfb,
        0x7c, 0xe3, 0x39, 0x82, 0x9b, 0x2f, 0xff, 0x87, 0x34, 0x8e, 0x43, 0x44, 0xc4, 0xde, 0xe9, 0xcb,
        0x54, 0x7b, 0x94, 0x32, 0xa6, 0xc2, 0x23, 0x3d, 0xee, 0x4c, 0x95, 0x0b, 0x42, 0xfa, 0xc3, 0x4e,
        0x08, 0x2e, 0xa1, 0x66, 0x28, 0xd9, 0x24, 0xb2, 0x76, 0x5b, 0xa2, 0x49, 0x6d, 0x8b, 0xd1, 0x25,
        0x72, 0xf8, 0xf6, 0x64, 0x86, 0x68, 0x98, 0x16, 0xd4, 0xa4, 0x5c, 0xcc, 0x5d, 0x65, 0xb6, 0x92,
        0x6c, 0x70, 0x48, 0x50, 0xfd, 0xed, 0xb9, 0xda, 0x5e, 0x15, 0x46, 0x57, 0xa7, 0x8d, 0x9d, 0x84,
        0x90, 0xd8, 0xab, 0x00, 0x8c, 0xbc, 0xd3, 0x0a, 0xf7, 0xe4, 0x58, 0x05, 0xb8, 0xb3, 0x45, 0x06,
        0xd0, 0x2c, 0x1e, 0x8f, 0xca, 0x3f, 0x0f, 0x02, 0xc1, 0xaf, 0xbd, 0x03, 0x01, 0x13, 0x8a, 0x6b,
        0x3a, 0x91, 0x11, 0x41, 0x4f, 0x67, 0xdc, 0xea, 0x97, 0xf2, 0xcf, 0xce, 0xf0, 0xb4, 0xe6, 0x73,
        0x96, 0xac, 0x74, 0x22, 0xe7, 0xad, 0x35, 0x85, 0xe2, 0xf9, 0x37, 0xe8, 0x1c, 0x75, 0xdf, 0x6e,
        0x47, 0xf1, 0x1a, 0x71, 0x1d, 0x29, 0xc5, 0x89, 0x6f, 0xb7, 0x62, 0x0e, 0xaa, 0x18, 0xbe, 0x1b,
        0xfc, 0x56, 0x3e, 0x4b, 0xc6, 0xd2, 0x79, 0x20, 0x9a, 0xdb, 0xc0, 0xfe, 0x78, 0xcd, 0x5a, 0xf4,
        0x1f, 0xdd, 0xa8, 0x33, 0x88, 0x07, 0xc7, 0x31, 0xb1, 0x12, 0x10, 0x59, 0x27, 0x80, 0xec, 0x5f,
        0x60, 0x51, 0x7f, 0xa9, 0x19, 0xb5, 0x4a, 0x0d, 0x2d, 0xe5, 0x7a, 0x9f, 0x93, 0xc9, 0x9c, 0xef,
        0xa0, 0xe0, 0x3b, 0x4d, 0xae, 0x2a, 0xf5, 0xb0, 0xc8, 0xeb, 0xbb, 0x3c, 0x83, 0x53, 0x99, 0x61,
        0x17, 0x2b, 0x04, 0x7e, 0xba, 0x77, 0xd6, 0x26, 0xe1, 0x69, 0x14, 0x63, 0x55, 0x21, 0x0c, 0x7d,
    };
    uint8_t tmp[16];
    for (unsigned i = 0; i < 16; ++i) tmp[i] = inverse[state[(i + 16u - 4u * (i & 3u)) & 15u]];
    if (last) memcpy(result, tmp, sizeof(tmp));
    else x86_inverse_mix(tmp, result);
    for (unsigned i = 0; i < 16; ++i) result[i] ^= key[i];
}

static void x86_clmul_lane(const uint8_t *left, const uint8_t *right, unsigned imm, uint8_t *out)
{
    uint64_t x = avx_get(left + (imm & 1u) * 8u, 8);
    uint64_t y = avx_get(right + ((imm >> 4) & 1u) * 8u, 8);
    uint64_t lo = 0, hi = 0, upper = 0;
    for (unsigned bit = 0; bit < 64; ++bit) {
        uint64_t mask = UINT64_C(0) - (y & 1u);
        lo ^= x & mask;
        hi ^= upper & mask;
        upper = (upper << 1) | (x >> 63);
        x <<= 1;
        y >>= 1;
    }
    avx_put(out, 8, lo);
    avx_put(out + 8, 8, hi);
}

/* Read all inputs before updating the destination. A legacy write retains
 * the high half of YMM, a 128-bit VEX write clears it. */
static xxemul_status x86_vector_extension(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip)
{
    const unsigned op = in->name_id;
    const unsigned n = in->opcode[0].size;
    const int unary = op == CDISASM_X86_NAME_AESIMC || op == CDISASM_X86_NAME_VAESIMC;
    const int vex = (in->opcode_flags & CDISASM_PREFIX_VEX) != 0;
    const unsigned first = vex && !unary ? 1u : 0u;
    const int immediate = op == CDISASM_X86_NAME_PCLMULQDQ || op == CDISASM_X86_NAME_VPCLMULQDQ || op == CDISASM_X86_NAME_SHA1RNDS4;
    uint8_t left[32], right[32], out[32];
    uint64_t imm = 0;
    xxemul_status s;
    if ((n != 16u && (n != 32u || !vex)) || (in->opcode_flags & CDISASM_PREFIX_EVEX) ||
        in->operand_count < first + 2u + (unsigned)immediate) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!unary) {
        s = avx_read(e, in, &in->opcode[first], ip, left, n, 0);
        if (s != XXEMUL_STATUS_OK) return s;
    }
    s = avx_read(e, in, &in->opcode[first + 1u], ip, right, n, 0);
    if (s != XXEMUL_STATUS_OK) return s;
    if (immediate) {
        s = xxemul_x86_read_operand(e, in, &in->opcode[first + 2u], ip, &imm);
        if (s != XXEMUL_STATUS_OK) return s;
    }
    for (unsigned i = 0; i < n; i += 16) {
        switch (op) {
            case CDISASM_X86_NAME_AESIMC:
            case CDISASM_X86_NAME_VAESIMC: x86_inverse_mix(right + i, out + i); break;
            case CDISASM_X86_NAME_AESDEC:
            case CDISASM_X86_NAME_AESDECLAST:
            case CDISASM_X86_NAME_VAESDEC:
            case CDISASM_X86_NAME_VAESDECLAST:
                x86_inverse_round(left + i, right + i, op == CDISASM_X86_NAME_AESDECLAST || op == CDISASM_X86_NAME_VAESDECLAST, out + i);
                break;
            case CDISASM_X86_NAME_VAESENC:
            case CDISASM_X86_NAME_VAESENCLAST:
                xxemul_x86_aes_round(left + i, right + i, op == CDISASM_X86_NAME_VAESENCLAST, out + i);
                break;
            case CDISASM_X86_NAME_PCLMULQDQ:
            case CDISASM_X86_NAME_VPCLMULQDQ: x86_clmul_lane(left + i, right + i, (unsigned)imm, out + i); break;
            default: x86_sha_instruction(op, left, right, e->x86.xmm[0], (unsigned)imm, out); break;
        }
    }
    return avx_write(e, in, &in->opcode[0], ip, out, n, 0);
}

/* Match hardware failure semantics when no system entropy is available.
 * This is independent of the emulated guest's file handles. */
static int x86_random_word(uint64_t *value)
{
#if defined(_WIN32)
    unsigned lo, hi;
    if (rand_s(&lo) || rand_s(&hi)) return 0;
    *value = ((uint64_t)hi << 32) | lo;
    return 1;
#else
    FILE *stream = fopen("/dev/urandom", "rb");
    if (!stream) return 0;
    const int ok = fread(value, sizeof(*value), 1, stream) == 1;
    fclose(stream);
    return ok;
#endif
}

static xxemul_status x86_adx(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip)
{
    uint64_t a, b;
    const unsigned size = in->opcode[0].size;
    const uint64_t flag = in->name_id == CDISASM_X86_NAME_ADCX ? XXEMUL_X86_FLAG_CF : XXEMUL_X86_FLAG_OF;
    if (in->operand_count != 2 || (size != 4 && size != 8)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_scalar_read(e, in, &in->opcode[0], ip, &a);
    if (s != XXEMUL_STATUS_OK) return s;
    s = avx_scalar_read(e, in, &in->opcode[1], ip, &b);
    if (s != XXEMUL_STATUS_OK) return s;
    const uint64_t sum = a + b + ((e->x86.flags & flag) != 0u);
    const int carry = size == 4 ? sum > UINT32_MAX : sum < a || (sum == a && (e->x86.flags & flag));
    s = avx_scalar_write(e, in, &in->opcode[0], ip, sum);
    if (s == XXEMUL_STATUS_OK) e->x86.flags = (e->x86.flags & ~flag) | (carry ? flag : 0u);
    return s;
}
