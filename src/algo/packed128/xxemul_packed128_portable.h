/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_PACKED128_PORTABLE_H
#define XXEMUL_PACKED128_PORTABLE_H

static inline uint64_t xxemul_packed_get(const uint8_t *bytes, unsigned size)
{
    uint64_t value = 0u;
    for (unsigned i = 0u; i < size; ++i) value |= (uint64_t)bytes[i] << (8u * i);
    return value;
}

static inline void xxemul_packed_put(uint8_t *bytes, unsigned size, uint64_t value)
{
    for (unsigned i = 0u; i < size; ++i) bytes[i] = (uint8_t)(value >> (8u * i));
}

static inline int64_t xxemul_packed_signed(uint64_t value, unsigned size)
{
    const uint64_t sign = UINT64_C(1) << (size * 8u - 1u);
    return (int64_t)(value ^ sign) - (int64_t)sign;
}

static inline int64_t xxemul_packed_clamp(int64_t value, int64_t low, int64_t high)
{
    return value < low ? low : value > high ? high : value;
}

static inline void xxemul_packed_shift(unsigned operation, uint8_t *dest, unsigned size, uint64_t count)
{
    const int left = operation <= XXEMUL_PACKED128_PSLLQ;
    const int arithmetic = operation >= XXEMUL_PACKED128_PSRAW;
    const unsigned lane = operation == XXEMUL_PACKED128_PSLLQ || operation == XXEMUL_PACKED128_PSRLQ ? 8u :
                          operation == XXEMUL_PACKED128_PSLLW || operation == XXEMUL_PACKED128_PSRLW ||
                          operation == XXEMUL_PACKED128_PSRAW ? 2u : 4u;
    const unsigned bits = 8u * lane;
    const uint64_t mask = UINT64_MAX >> (64u - bits);

    for (unsigned i = 0u; i < size; i += lane) {
        uint64_t value = xxemul_packed_get(dest + i, lane);
        const int negative = arithmetic && (value >> (bits - 1u));
        if (count >= bits) value = negative ? mask : 0u;
        else if (count != 0u) {
            if (left) value <<= (unsigned)count;
            else {
                value >>= (unsigned)count;
                if (negative) value |= mask << (bits - (unsigned)count);
            }
        }
        xxemul_packed_put(dest + i, lane, value);
    }
}

/* Read every lane in guest byte order. A register may be both operands. */
static inline void xxemul_packed_binary_portable(unsigned operation, uint8_t *dest, const uint8_t *src, unsigned size)
{
    unsigned lane;
    uint8_t result[16];

    switch (operation) {
#define LANES(width, expression) \
        for (unsigned i = 0u; i < size; i += (width)) { \
            const uint64_t a = xxemul_packed_get(dest + i, (width)); \
            const uint64_t b = xxemul_packed_get(src + i, (width)); \
            xxemul_packed_put(dest + i, (width), (uint64_t)(expression)); \
        } \
        return
#define SIGNED_LANES(width, expression) \
        for (unsigned i = 0u; i < size; i += (width)) { \
            const int64_t a = xxemul_packed_signed(xxemul_packed_get(dest + i, (width)), (width)); \
            const int64_t b = xxemul_packed_signed(xxemul_packed_get(src + i, (width)), (width)); \
            xxemul_packed_put(dest + i, (width), (uint64_t)(expression)); \
        } \
        return
        case XXEMUL_PACKED128_XOR: LANES(8u, a ^ b);
        case XXEMUL_PACKED128_OR: LANES(8u, a | b);
        case XXEMUL_PACKED128_AND: LANES(8u, a & b);
        case XXEMUL_PACKED128_ANDN: LANES(8u, ~a & b);
        case XXEMUL_PACKED128_PADDB: LANES(1u, a + b);
        case XXEMUL_PACKED128_PADDW: LANES(2u, a + b);
        case XXEMUL_PACKED128_PADDD: LANES(4u, a + b);
        case XXEMUL_PACKED128_PADDQ: LANES(8u, a + b);
        case XXEMUL_PACKED128_PSUBB: LANES(1u, a - b);
        case XXEMUL_PACKED128_PSUBW: LANES(2u, a - b);
        case XXEMUL_PACKED128_PSUBD: LANES(4u, a - b);
        case XXEMUL_PACKED128_PSUBQ: LANES(8u, a - b);
        case XXEMUL_PACKED128_PCMPEQB: LANES(1u, a == b ? UINT64_MAX : 0u);
        case XXEMUL_PACKED128_PCMPEQW: LANES(2u, a == b ? UINT64_MAX : 0u);
        case XXEMUL_PACKED128_PCMPEQD: LANES(4u, a == b ? UINT64_MAX : 0u);
        case XXEMUL_PACKED128_PCMPGTB: SIGNED_LANES(1u, a > b ? -1 : 0);
        case XXEMUL_PACKED128_PCMPGTW: SIGNED_LANES(2u, a > b ? -1 : 0);
        case XXEMUL_PACKED128_PCMPGTD: SIGNED_LANES(4u, a > b ? -1 : 0);
        case XXEMUL_PACKED128_PMINUB: LANES(1u, a < b ? a : b);
        case XXEMUL_PACKED128_PMAXUB: LANES(1u, a > b ? a : b);
        case XXEMUL_PACKED128_PMINSW: SIGNED_LANES(2u, a < b ? a : b);
        case XXEMUL_PACKED128_PMAXSW: SIGNED_LANES(2u, a > b ? a : b);
        case XXEMUL_PACKED128_PADDUSB: LANES(1u, a + b > 255u ? 255u : a + b);
        case XXEMUL_PACKED128_PADDUSW: LANES(2u, a + b > 65535u ? 65535u : a + b);
        case XXEMUL_PACKED128_PADDSB: SIGNED_LANES(1u, xxemul_packed_clamp(a + b, -128, 127));
        case XXEMUL_PACKED128_PADDSW: SIGNED_LANES(2u, xxemul_packed_clamp(a + b, -32768, 32767));
        case XXEMUL_PACKED128_PSUBUSB: LANES(1u, a > b ? a - b : 0u);
        case XXEMUL_PACKED128_PSUBUSW: LANES(2u, a > b ? a - b : 0u);
        case XXEMUL_PACKED128_PSUBSB: SIGNED_LANES(1u, xxemul_packed_clamp(a - b, -128, 127));
        case XXEMUL_PACKED128_PSUBSW: SIGNED_LANES(2u, xxemul_packed_clamp(a - b, -32768, 32767));
        case XXEMUL_PACKED128_PMULLW: LANES(2u, a * b);
        case XXEMUL_PACKED128_PMULHW: SIGNED_LANES(2u, (uint32_t)(a * b) >> 16u);
        case XXEMUL_PACKED128_PMULHUW: LANES(2u, (a * b) >> 16u);
        case XXEMUL_PACKED128_PAVGB: LANES(1u, (a + b + 1u) >> 1u);
        case XXEMUL_PACKED128_PAVGW: LANES(2u, (a + b + 1u) >> 1u);
#undef SIGNED_LANES
#undef LANES
        case XXEMUL_PACKED128_PMULUDQ:
            for (unsigned i = 0u; i < size; i += 8u)
                xxemul_packed_put(dest + i, 8u, xxemul_packed_get(dest + i, 4u) * xxemul_packed_get(src + i, 4u));
            return;
        case XXEMUL_PACKED128_PMADDWD:
            for (unsigned i = 0u; i < size; i += 4u) {
                const int64_t a0 = xxemul_packed_signed(xxemul_packed_get(dest + i, 2u), 2u);
                const int64_t a1 = xxemul_packed_signed(xxemul_packed_get(dest + i + 2u, 2u), 2u);
                const int64_t b0 = xxemul_packed_signed(xxemul_packed_get(src + i, 2u), 2u);
                const int64_t b1 = xxemul_packed_signed(xxemul_packed_get(src + i + 2u, 2u), 2u);
                xxemul_packed_put(dest + i, 4u, (uint64_t)(a0 * b0 + a1 * b1));
            }
            return;
        case XXEMUL_PACKED128_PSADBW:
            for (unsigned i = 0u; i < size; i += 8u) {
                unsigned sum = 0u;
                for (unsigned j = i; j < i + 8u; ++j)
                    sum += (unsigned)(dest[j] > src[j] ? dest[j] - src[j] : src[j] - dest[j]);
                xxemul_packed_put(dest + i, 8u, sum);
            }
            return;
        case XXEMUL_PACKED128_PSLLW: case XXEMUL_PACKED128_PSLLD: case XXEMUL_PACKED128_PSLLQ:
        case XXEMUL_PACKED128_PSRLW: case XXEMUL_PACKED128_PSRLD: case XXEMUL_PACKED128_PSRLQ:
        case XXEMUL_PACKED128_PSRAW: case XXEMUL_PACKED128_PSRAD:
            xxemul_packed_shift(operation, dest, size, xxemul_packed_get(src, 8u));
            return;
        case XXEMUL_PACKED128_PUNPCKLBW: case XXEMUL_PACKED128_PUNPCKLWD:
        case XXEMUL_PACKED128_PUNPCKLDQ: case XXEMUL_PACKED128_PUNPCKLQDQ:
        case XXEMUL_PACKED128_PUNPCKHBW: case XXEMUL_PACKED128_PUNPCKHWD:
        case XXEMUL_PACKED128_PUNPCKHDQ: case XXEMUL_PACKED128_PUNPCKHQDQ: {
            const unsigned high = operation >= XXEMUL_PACKED128_PUNPCKHBW;
            lane = 1u << (operation - (high ? XXEMUL_PACKED128_PUNPCKHBW : XXEMUL_PACKED128_PUNPCKLBW));
            for (unsigned i = 0u, from = high * (size / 2u); i < size; i += 2u * lane, from += lane) {
                memcpy(result + i, dest + from, lane);
                memcpy(result + i + lane, src + from, lane);
            }
            break;
        }
        case XXEMUL_PACKED128_PACKUSWB: case XXEMUL_PACKED128_PACKSSWB: case XXEMUL_PACKED128_PACKSSDW: {
            const int is_unsigned = operation == XXEMUL_PACKED128_PACKUSWB;
            lane = operation == XXEMUL_PACKED128_PACKSSDW ? 2u : 1u;
            const int64_t signed_limit = INT64_C(1) << (lane * 8u - 1u);
            const int64_t min = is_unsigned ? 0 : -signed_limit;
            const int64_t max = is_unsigned ? signed_limit * 2 - 1 : signed_limit - 1;
            for (unsigned i = 0u; i < size / 2u; i += lane) {
                const int64_t a = xxemul_packed_signed(xxemul_packed_get(dest + 2u * i, 2u * lane), 2u * lane);
                const int64_t b = xxemul_packed_signed(xxemul_packed_get(src + 2u * i, 2u * lane), 2u * lane);
                xxemul_packed_put(result + i, lane, (uint64_t)xxemul_packed_clamp(a, min, max));
                xxemul_packed_put(result + size / 2u + i, lane, (uint64_t)xxemul_packed_clamp(b, min, max));
            }
            break;
        }
        default: return;
    }
    memcpy(dest, result, size);
}

#endif /* XXEMUL_PACKED128_PORTABLE_H */
