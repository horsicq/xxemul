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

/* Materialized object contents are not relocated, linked or executable yet. */
typedef struct xxemul_os2_lx_module_object {
    uint8_t *data;
    uint32_t size, preferred_base, flags;
} xxemul_os2_lx_module_object;

typedef struct xxemul_os2_lx_module_image {
    xxemul_os2_lx_module_object *objects;
    uint32_t object_count, start_object, entry_offset, module_flags;
} xxemul_os2_lx_module_image;

xxemul_status xxemul_os2_lx_materialize_module(const uint8_t *bytes, size_t size,
                                                xxemul_os2_lx_module_image *result);
void xxemul_os2_lx_free_module_image(xxemul_os2_lx_module_image *image);

/* Apply flat relocations to a freshly materialized image. The resolver supplies
 * already-loaded dependency exports; returning an error aborts relocation.
 * Segmented fixups require process-wide descriptors and are rejected here.
 * On failure object data is unchanged. Supply one guest address per object. */
typedef xxemul_status (*xxemul_os2_lx_resolver)(void *context, const char *module,
                                               const char *name, uint16_t ordinal, uint8_t source_type, uint32_t *target);
xxemul_status xxemul_os2_lx_relocate_module(const uint8_t *bytes, size_t size,
    xxemul_os2_lx_module_image *module, const uint32_t *object_addresses, size_t address_count,
    xxemul_os2_lx_resolver resolve, void *context);

/* Materialize and relocate a library into caller-reserved guest ranges.
 * This does not initialize the library or reserve memory. No guest bytes are
 * changed when validation, materialization, or relocation fails. */
xxemul_status xxemul_os2_lx_map_module(xxemul *emulator, const uint8_t *bytes, size_t size,
    const uint32_t *object_addresses, size_t address_count, xxemul_os2_lx_resolver resolve, void *context,
    uint32_t *entry_address);

/* Supply exactly one of name or a nonzero ordinal. An absent export returns
 * OK with *found false. Malformed input and unsupported entry formats return
 * explicit errors. Names are case-sensitive, as required by the LX format. */
xxemul_status xxemul_os2_lx_lookup_export(const uint8_t *bytes, size_t size, const char *name, uint32_t ordinal,
                                           xxemul_os2_lx_export *result, bool *found);

#endif
