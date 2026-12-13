/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_PROFILE_H
#define XXEMUL_OS2_PROFILE_H
#include <stdint.h>

/* A read-only, empty virtual profile model, not an INI implementation.
 * Returns 1 when the missing-key case is handled, setting *pm_error to
 * PMERR_NOT_IN_IDX; the guest API result is FALSE. Returns 0 with pm_error
 * unchanged for unsupported handles or enumeration. The caller validates
 * guest pointers and must not modify the caller's initialized data buffer. */
int xxemul_os2_empty_profile_query(uint32_t handle, int has_application, int has_key, uint32_t *pm_error);
#endif
