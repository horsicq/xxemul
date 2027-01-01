/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_X86_FEATURES_H
#define XXEMUL_X86_FEATURES_H

#define XXEMUL_X86_CPUID_1_EDX UINT32_C(0x078bfbff)

/* The extra decoder and execution paths accept both protected and long mode. */
static inline int xxemul_x86_has_avx(xxemul_mode mode)
{
    return USE_EXTRA_OPCODES && (mode == XXEMUL_MODE_X86_32 || mode == XXEMUL_MODE_X86_64);
}

static inline void xxemul_x86_avx_cpuid(xxemul_mode mode, uint32_t leaf, uint32_t sub,
                                         uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    if (!xxemul_x86_has_avx(mode)) return;
    if (leaf == 0u) *a = 13u;
    else if (leaf == 1u) {
        *c |= UINT32_C(0x3cd81000);
        *c |= (1u << 1) | (1u << 25) | (1u << 30); /* PCLMULQDQ, AES, RDRAND */
        if (mode == XXEMUL_MODE_X86_64) *c |= 0x2000u; /* CMPXCHG16B */
    }
    else if (leaf == 7u && sub == 0u) {
        *b = 0x128u | (1u << 18) | (1u << 19) | (1u << 29); /* RDSEED, ADX, SHA */
        *c |= (1u << 9) | (1u << 10); /* VAES, VPCLMULQDQ */
    }
    else if (leaf == 13u) {
        if (sub == 0u) { *a = 7u; *b = *c = 832u; }
        else if (sub == 1u) { *a = 3u; *b = 832u; }
        else if (sub == 2u) { *a = 256u; *b = 576u; }
    } else if (leaf == UINT32_C(0x80000001)) {
        *c |= 0x20u; /* LZCNT */
        if (mode == XXEMUL_MODE_X86_64) {
            *c |= 1u; /* LAHF/SAHF in long mode */
            *d |= UINT32_C(0x20000000);
        }
    }
}

static inline unsigned xxemul_x86_windows_feature(xxemul_mode mode, unsigned feature)
{
    switch (feature) {
        case 2u: case 3u: case 6u: case 8u: case 9u: case 10u: case 11u: case 12u: case 13u: case 36u: return 1u; /* 12: NX */
        case 14u: return mode == XXEMUL_MODE_X86_64 && USE_EXTRA_OPCODES; /* CMPXCHG16B */
        case 17u: case 37u: case 38u: case 39u: case 40u: return xxemul_x86_has_avx(mode);
        default: return 0u;
    }
}

#endif
