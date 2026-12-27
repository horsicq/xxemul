/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

#ifndef XXEMUL_VGA_REPEAT_H
#define XXEMUL_VGA_REPEAT_H

int xxemul_vga_planar_repeat(xxemul_vga_planar *vga, uint8_t *ram, const uint32_t *source, uint32_t target,
                            uint64_t value, uint32_t bytes, uint8_t element, int down);

#endif
