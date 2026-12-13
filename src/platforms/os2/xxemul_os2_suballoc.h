/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_SUBALLOC_H
#define XXEMUL_OS2_SUBALLOC_H
#include <stdint.h>

/* Host-side bookkeeping for a single process's private OS/2 suballocation
 * pools. Guest pages, object validity, and shared pools are the caller's
 * responsibility. The structures never dereference guest addresses. */
typedef struct xxemul_os2_subpool xxemul_os2_subpool;
typedef struct xxemul_os2_suballoc { xxemul_os2_subpool *pools; } xxemul_os2_suballoc;
void xxemul_os2_suballoc_destroy(xxemul_os2_suballoc *state);
unsigned xxemul_os2_suballoc_set(xxemul_os2_suballoc *state, uint32_t base, uint32_t object_size,
                               uint32_t flags, uint32_t size);
unsigned xxemul_os2_suballoc_alloc(xxemul_os2_suballoc *state, uint32_t base, uint32_t size, uint32_t *address);
unsigned xxemul_os2_suballoc_free(xxemul_os2_suballoc *state, uint32_t base, uint32_t address, uint32_t size);
unsigned xxemul_os2_suballoc_unset(xxemul_os2_suballoc *state, uint32_t base);
#endif
