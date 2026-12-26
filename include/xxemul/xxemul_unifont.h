/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_UNIFONT_H
#define XXEMUL_UNIFONT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* GNU Unifont glyph access for BMP code points (U+0000..U+FFFF).
 *
 * Returns a pointer to the glyph bitmap for @p cp, or NULL when the font has
 * no glyph (or could not be decoded). Every glyph is 16 rows tall. *width is
 * set to 8 for a halfwidth glyph (16 bytes, one byte per row, leftmost pixel
 * is bit 0x80) or 16 for a fullwidth glyph (32 bytes, two bytes per row, the
 * first byte covering columns 0..7). The compressed font is inflated once on
 * first use; callers must not free the returned pointer. Not reentrant on the
 * first call, which matches the emulator's single-threaded device rendering. */
const uint8_t *xxemul_unifont_glyph(uint32_t cp, int *width);
#ifdef __cplusplus
}
#endif
#endif
