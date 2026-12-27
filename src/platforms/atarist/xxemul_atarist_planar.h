/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
#ifndef XXEMUL_ATARIST_PLANAR_H
#define XXEMUL_ATARIST_PLANAR_H

#include "xxemul_atarist_machine.h"

/* Put each bit of a plane into its own nibble so the planes can be combined
 * before looking up the sixteen pixels. The most significant bit is first. */
static inline uint64_t atari_expand_plane(uint64_t plane)
{
    plane = (plane | (plane << 24)) & UINT64_C(0x000000ff000000ff);
    plane = (plane | (plane << 12)) & UINT64_C(0x000f000f000f000f);
    plane = (plane | (plane << 6)) & UINT64_C(0x0303030303030303);
    return (plane | (plane << 3)) & UINT64_C(0x1111111111111111);
}

static inline void atari_render_planar(uint32_t *out, const uint8_t *p, const uint32_t *colors, int medium)
{
    if (medium) {
        for (unsigned x = 0; x < 640; x += 16, p += 4) {
            uint32_t planes;
            memcpy(&planes, p, sizeof(planes));
            if (!planes) {
                for (unsigned i = 0; i < 16; ++i) out[x + i] = colors[0];
                continue;
            }
            uint64_t pixels = atari_expand_plane(get16(p)) | atari_expand_plane(get16(p + 2)) << 1;
            for (unsigned i = 0; i < 16; ++i, pixels <<= 4) out[x + i] = colors[pixels >> 60];
        }
    } else {
        for (unsigned x = 0; x < 640; x += 32, p += 8) {
            uint64_t planes;
            memcpy(&planes, p, sizeof(planes));
            if (!planes) {
                for (unsigned i = 0; i < 32; ++i) out[x + i] = colors[0];
                continue;
            }
            uint64_t pixels = atari_expand_plane(get16(p)) | atari_expand_plane(get16(p + 2)) << 1 |
                              atari_expand_plane(get16(p + 4)) << 2 | atari_expand_plane(get16(p + 6)) << 3;
            for (unsigned i = 0; i < 32; i += 2, pixels <<= 4)
                out[x + i] = out[x + i + 1] = colors[pixels >> 60];
        }
    }
}

#endif
