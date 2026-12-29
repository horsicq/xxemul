/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_X86_FEATURES_H
#define XXEMUL_X86_FEATURES_H

static inline void xxemul_x86_avx_cpuid(xxemul_mode mode, uint32_t leaf, uint32_t sub,
                                         uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    if (mode != XXEMUL_MODE_X86_64 || !USE_EXTRA_OPCODES) return;
    if (leaf == 0u) *a = 13u;
    else if (leaf == 1u) *c |= UINT32_C(0x3cd83000);
    else if (leaf == 7u && sub == 0u) *b = 0x128u;
    else if (leaf == 13u) {
        if (sub == 0u) { *a = 7u; *b = *c = 832u; }
        else if (sub == 1u) { *a = 3u; *b = 832u; }
        else if (sub == 2u) { *a = 256u; *b = 576u; }
    } else if (leaf == UINT32_C(0x80000001)) { *c |= 0x21u; *d |= UINT32_C(0x20000000); }
}

static inline unsigned xxemul_x86_windows_feature(xxemul_mode mode, unsigned feature)
{
    switch (feature) {
        case 2u: case 3u: case 6u: case 8u: case 9u: case 10u: case 11u: case 13u: case 36u: return 1u;
        case 14u: case 17u: case 37u: case 38u: case 39u: case 40u: return mode == XXEMUL_MODE_X86_64 && USE_EXTRA_OPCODES;
        default: return 0u;
    }
}

#endif
