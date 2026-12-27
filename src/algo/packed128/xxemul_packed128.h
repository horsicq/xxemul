/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_PACKED128_H
#define XXEMUL_PACKED128_H

/* Two-operand packed operations on guest byte arrays. Integer operations
 * have a portable implementation. Packed floating point still requires a
 * vector backend, which xxemul_packed128_available() checks. */
#include <stdint.h>
#include <string.h>
#include "platforms/xxemul_packed128_platform.h"

enum {
    XXEMUL_PACKED128_XOR,
    XXEMUL_PACKED128_OR,
    XXEMUL_PACKED128_AND,
    XXEMUL_PACKED128_ANDN,
    XXEMUL_PACKED128_PADDB,
    XXEMUL_PACKED128_PADDW,
    XXEMUL_PACKED128_PADDD,
    XXEMUL_PACKED128_PADDQ,
    XXEMUL_PACKED128_PSUBB,
    XXEMUL_PACKED128_PSUBW,
    XXEMUL_PACKED128_PSUBD,
    XXEMUL_PACKED128_PSUBQ,
    XXEMUL_PACKED128_PCMPEQB,
    XXEMUL_PACKED128_PCMPEQW,
    XXEMUL_PACKED128_PCMPEQD,
    XXEMUL_PACKED128_PCMPGTB,
    XXEMUL_PACKED128_PCMPGTW,
    XXEMUL_PACKED128_PCMPGTD,
    XXEMUL_PACKED128_PUNPCKLBW,
    XXEMUL_PACKED128_PUNPCKLWD,
    XXEMUL_PACKED128_PUNPCKLDQ,
    XXEMUL_PACKED128_PUNPCKLQDQ,
    XXEMUL_PACKED128_PUNPCKHBW,
    XXEMUL_PACKED128_PUNPCKHWD,
    XXEMUL_PACKED128_PUNPCKHDQ,
    XXEMUL_PACKED128_PUNPCKHQDQ,
    XXEMUL_PACKED128_PMINUB,
    XXEMUL_PACKED128_PMAXUB,
    XXEMUL_PACKED128_PMINSW,
    XXEMUL_PACKED128_PMAXSW,
    XXEMUL_PACKED128_PADDUSB,
    XXEMUL_PACKED128_PADDUSW,
    XXEMUL_PACKED128_PADDSB,
    XXEMUL_PACKED128_PADDSW,
    XXEMUL_PACKED128_PSUBUSB,
    XXEMUL_PACKED128_PSUBUSW,
    XXEMUL_PACKED128_PSUBSB,
    XXEMUL_PACKED128_PSUBSW,
    XXEMUL_PACKED128_PACKUSWB,
    XXEMUL_PACKED128_PACKSSWB,
    XXEMUL_PACKED128_PACKSSDW,
    XXEMUL_PACKED128_PMULLW,
    XXEMUL_PACKED128_PMULHW,
    XXEMUL_PACKED128_PMULHUW,
    XXEMUL_PACKED128_PMULUDQ,
    XXEMUL_PACKED128_PMADDWD,
    XXEMUL_PACKED128_PAVGB,
    XXEMUL_PACKED128_PAVGW,
    XXEMUL_PACKED128_PSADBW,
    XXEMUL_PACKED128_PSLLW,
    XXEMUL_PACKED128_PSLLD,
    XXEMUL_PACKED128_PSLLQ,
    XXEMUL_PACKED128_PSRLW,
    XXEMUL_PACKED128_PSRLD,
    XXEMUL_PACKED128_PSRLQ,
    XXEMUL_PACKED128_PSRAW,
    XXEMUL_PACKED128_PSRAD,
    XXEMUL_PACKED128_ADDPS,
    XXEMUL_PACKED128_ADDPD,
    XXEMUL_PACKED128_SUBPS,
    XXEMUL_PACKED128_SUBPD,
    XXEMUL_PACKED128_MULPS,
    XXEMUL_PACKED128_MULPD,
    XXEMUL_PACKED128_DIVPS,
    XXEMUL_PACKED128_DIVPD,
    XXEMUL_PACKED128_MAXPS,
    XXEMUL_PACKED128_MAXPD,
    XXEMUL_PACKED128_MINPS,
    XXEMUL_PACKED128_MINPD,
    XXEMUL_PACKED128_UNPCKLPS,
    XXEMUL_PACKED128_UNPCKHPS,
    XXEMUL_PACKED128_UNPCKLPD,
    XXEMUL_PACKED128_UNPCKHPD,
    XXEMUL_PACKED128_COUNT
};

enum { XXEMUL_PACKED128_SCALAR_ADD = 0, XXEMUL_PACKED128_SCALAR_SUB, XXEMUL_PACKED128_SCALAR_MUL, XXEMUL_PACKED128_SCALAR_DIV, XXEMUL_PACKED128_SCALAR_MAX, XXEMUL_PACKED128_SCALAR_MIN };

#if defined(XXEMUL_PACKED128_SSE2)
#include "platforms/xxemul_packed128_sse2.h"
#else
#include "xxemul_packed128_portable.h"
#endif

static inline void xxemul_packed64_binary(unsigned operation, uint8_t *destination, const uint8_t *source, unsigned source_size)
{
#if defined(XXEMUL_PACKED128_SSE2)
    xxemul_packed64_binary_sse2(operation, destination, source, source_size);
#else
    /* Only the low unpack forms use the four-byte source. */
    (void)source_size;
    xxemul_packed_binary_portable(operation, destination, source, 8u);
#endif
}

static inline unsigned xxemul_packed64_byte_signs(const uint8_t *source)
{
#if defined(XXEMUL_PACKED128_SSE2)
    return xxemul_packed64_byte_signs_sse2(source);
#else
    unsigned result = 0u;
    for (unsigned i = 0u; i < 8u; ++i) result |= (unsigned)(source[i] >> 7u) << i;
    return result;
#endif
}

static inline int xxemul_packed128_available(void)
{
#if defined(XXEMUL_PACKED128_SSE2)
    return 1;
#else
    return 0;
#endif
}

static inline void xxemul_packed128_binary(unsigned operation, uint8_t destination[16], const uint8_t source[16])
{
#if defined(XXEMUL_PACKED128_SSE2)
    xxemul_packed128_binary_sse2(operation, destination, source);
#else
    xxemul_packed_binary_portable(operation, destination, source, 16u);
#endif
}

/* destination = destination op value in the low 4 or 8 bytes only. Of two NaNs
 * the processor keeps the first; a C compiler may swap the operands. */
static inline void xxemul_packed128_scalar(unsigned operation, int single, uint8_t destination[16], uint64_t value)
{
#if defined(XXEMUL_PACKED128_SSE2)
    xxemul_packed128_scalar_sse2(operation, single, destination, value);
#else
    if (single) {
        float left, right;
        const uint32_t low = (uint32_t)value;
        memcpy(&left, destination, sizeof(left));
        memcpy(&right, &low, sizeof(right));
        switch (operation) {
            case XXEMUL_PACKED128_SCALAR_ADD: left += right; break;
            case XXEMUL_PACKED128_SCALAR_SUB: left -= right; break;
            case XXEMUL_PACKED128_SCALAR_MUL: left *= right; break;
            case XXEMUL_PACKED128_SCALAR_DIV: left /= right; break;
            case XXEMUL_PACKED128_SCALAR_MAX: left = left > right ? left : right; break;
            default: left = left < right ? left : right; break;
        }
        memcpy(destination, &left, sizeof(left));
    } else {
        double left, right;
        memcpy(&left, destination, sizeof(left));
        memcpy(&right, &value, sizeof(right));
        switch (operation) {
            case XXEMUL_PACKED128_SCALAR_ADD: left += right; break;
            case XXEMUL_PACKED128_SCALAR_SUB: left -= right; break;
            case XXEMUL_PACKED128_SCALAR_MUL: left *= right; break;
            case XXEMUL_PACKED128_SCALAR_DIV: left /= right; break;
            case XXEMUL_PACKED128_SCALAR_MAX: left = left > right ? left : right; break;
            default: left = left < right ? left : right; break;
        }
        memcpy(destination, &left, sizeof(left));
    }
#endif
}

/* The top bit of every byte. */
static inline unsigned xxemul_packed128_byte_signs(const uint8_t source[16])
{
#if defined(XXEMUL_PACKED128_SSE2)
    return xxemul_packed128_byte_signs_sse2(source);
#else
    unsigned index, result = 0u;
    for (index = 0u; index < 16u; ++index) result |= (unsigned)(source[index] >> 7u) << index;
    return result;
#endif
}

#endif /* XXEMUL_PACKED128_H */
