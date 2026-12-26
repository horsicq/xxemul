/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
#ifndef XXEMUL_ATARIST_H
#define XXEMUL_ATARIST_H

#include <xxemul/xxemul.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Available with XXEMUL_ENABLE_ATARIST. The first four bytes of the
 * relocation stream are a big-endian offset into the combined TEXT/DATA. */
XXEMUL_API int xxemul_atari_relocations_valid(uint32_t length, const void *stream, size_t size);

#ifdef __cplusplus
}
#endif
#endif
