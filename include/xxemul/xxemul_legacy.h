/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_LEGACY_H
#define XXEMUL_LEGACY_H

#include <xxemul/xxemul.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MS-DOS only. Return buffer with the built-in timer routine and
 * displacement, or NULL if the address or current handler does not match. */
XXEMUL_API const char *xxemul_dos_timer_label(const xxemul *emulator, uint64_t address, char *buffer, size_t capacity);

/* Check the Amiga Hunk segment table, bodies and relocations without
 * allocating guest memory. read_at returns nonzero on a complete read. */
XXEMUL_API int xxemul_probe_hunk_layout(uint64_t size, int (*read_at)(void *, uint64_t, void *, size_t), void *context);
/* Validate the initial instruction offset against decoded data, excluding
 * zero padding. These probes are available with WIN16 and OS2 respectively. */
/* Header is the 64-byte NE header at offset. read_at returns nonzero
 * on a complete read. No references are retained. */
XXEMUL_API int xxemul_probe_ne_layout(uint64_t size, uint32_t offset, const void *header, size_t length,
                                 int (*read_at)(void *, uint64_t, void *, size_t), void *context);
/* Inspect an LX at the given offset in a borrowed xxfclib device. */
struct xx_io_device;
XXEMUL_API int xxemul_probe_lx_layout(struct xx_io_device *io, uint32_t offset);

#ifdef __cplusplus
}
#endif
#endif
