/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_LX_MODULE_H
#define XXEMUL_OS2_LX_MODULE_H

#include <xxemul/xxemul.h>
#include <stdbool.h>

/* An export is an object-relative address; it must be relocated when an LX
 * module is mapped. This lookup neither loads a DLL nor runs its initializer. */
typedef struct xxemul_os2_lx_export {
    uint32_t ordinal;
    uint32_t object;
    uint32_t offset;
    unsigned offset_bits; /* Entry-record offset width, not necessarily code bitness. */
} xxemul_os2_lx_export;

/* Supply exactly one of name or a nonzero ordinal. An absent export returns
 * OK with *found false. Malformed input and unsupported entry formats return
 * explicit errors. Names are case-sensitive, as required by the LX format. */
xxemul_status xxemul_os2_lx_lookup_export(const uint8_t *bytes, size_t size, const char *name, uint32_t ordinal,
                                           xxemul_os2_lx_export *result, bool *found);

#endif
