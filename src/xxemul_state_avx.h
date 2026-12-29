/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_STATE_AVX_H
#define XXEMUL_STATE_AVX_H

/* Old raw layouts omit 256 bytes at each embedded CPU's YMM boundary. */
static inline int xxemul_state_avx_size(size_t stored, size_t current, size_t count)
{
    return stored == current || (current >= count * 256u && stored == current - count * 256u);
}

static inline void xxemul_state_avx_expand(void *destination, size_t current, const void *source, size_t stored,
                                           const size_t *boundaries, size_t count)
{
    uint8_t *dst = (uint8_t *)destination;
    const uint8_t *src = (const uint8_t *)source;
    size_t out = 0u, in = 0u;
    if (stored == current) { memcpy(dst, src, current); return; }
    for (size_t i = 0u; i < count; ++i) {
        size_t span = boundaries[i] - out;
        memcpy(dst + out, src + in, span);
        memset(dst + boundaries[i], 0, 256u);
        out = boundaries[i] + 256u;
        in += span;
    }
    memcpy(dst + out, src + in, current - out);
}

#endif
