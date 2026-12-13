/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_COUNTRY_H
#define XXEMUL_OS2_COUNTRY_H

#include <stddef.h>
#include <stdint.h>

/* A host-side country file is explicit configuration, never guest-selected.
 * country and codepage must be resolved to nonzero IDs by the caller.
 * Returns 1 on success, 0 on malformed/missing data; map is unchanged on
 * failure. This reads the MS-DOS/PC-DOS/OS/2 COUNTRY.SYS UCASE record. */
int xxemul_os2_country_upper_map(const uint8_t *bytes, size_t size, uint16_t country,
                                 uint16_t codepage, uint8_t map[256]);

/* Virtual default: CP437 characters mapped through Unicode simple uppercase
 * where the result is representable as one CP437 byte. This is deterministic
 * and locale-independent, but is not claimed to match any IBM COUNTRY.SYS. */
void xxemul_os2_country_virtual_cp437(uint8_t map[256]);

#endif
