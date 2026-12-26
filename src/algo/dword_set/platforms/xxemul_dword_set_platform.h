/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */
#ifndef XXEMUL_DWORD_SET_PLATFORM_H
#define XXEMUL_DWORD_SET_PLATFORM_H

#include <stdint.h>

/* Only instruction sets that every CPU of the build target has. */
#if defined(_M_X64) || defined(__x86_64__) || defined(__SSE2__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define XXEMUL_DWORD_SET_SSE2 1
#include <emmintrin.h>
#elif (defined(_M_ARM64) && !defined(_M_ARM64EC)) || defined(__aarch64__)
#define XXEMUL_DWORD_SET_NEON 1
#include <arm_neon.h>
#endif

#endif /* XXEMUL_DWORD_SET_PLATFORM_H */
