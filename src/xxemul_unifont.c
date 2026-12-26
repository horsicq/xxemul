/* SPDX-License-Identifier: MIT */
/* GNU Unifont glyph store: a zlib-compressed plane-0 table (see
 * xxemul_unifont_data.inc, SIL OFL-1.1) is inflated once with xxfclib and
 * indexed by code point. Used by the model-owned GUI painter to draw CJK and
 * other non-ASCII text that the ASCII VGA atlas cannot. */
#include "xxemul/xxemul_unifont.h"
#include "xxfclib/algo/deflate/xx_deflate.h"
#include <stdlib.h>

#include "xxemul_unifont_data.inc" /* xxemul_unifont_zlib[], _zlib_size, _raw_size */

#define XXEMUL_UNIFONT_CP_COUNT 0x10000u
#define XXEMUL_UNIFONT_ABSENT 0xFFFFFFFFu

static unsigned char *unifont_raw;    /* width[0x10000] followed by glyph rows */
static uint32_t *unifont_offset;      /* byte offset of each glyph, or ABSENT */
static int unifont_tried;
static int unifont_ok;

static void unifont_load(void)
{
    unsigned char *raw;
    uint32_t *offset;
    size_t written = 0u;
    uint32_t position = 0u, cp;

    unifont_tried = 1;
    raw = (unsigned char *)malloc(xxemul_unifont_raw_size);
    if (!raw) return;
    if (!xx_zlib_stream_decode_memory(xxemul_unifont_zlib, xxemul_unifont_zlib_size, raw,
                                      xxemul_unifont_raw_size, &written) ||
        written != xxemul_unifont_raw_size) {
        free(raw);
        return;
    }
    offset = (uint32_t *)malloc(XXEMUL_UNIFONT_CP_COUNT * sizeof(*offset));
    if (!offset) {
        free(raw);
        return;
    }
    for (cp = 0u; cp < XXEMUL_UNIFONT_CP_COUNT; ++cp) {
        unsigned char width = raw[cp];
        if (width == 8u) {
            offset[cp] = position;
            position += 16u;
        } else if (width == 16u) {
            offset[cp] = position;
            position += 32u;
        } else {
            offset[cp] = XXEMUL_UNIFONT_ABSENT;
        }
    }
    unifont_raw = raw;
    unifont_offset = offset;
    unifont_ok = 1;
}

const uint8_t *xxemul_unifont_glyph(uint32_t cp, int *width)
{
    uint32_t offset;
    if (!unifont_tried) unifont_load();
    if (!unifont_ok || cp >= XXEMUL_UNIFONT_CP_COUNT) return NULL;
    offset = unifont_offset[cp];
    if (offset == XXEMUL_UNIFONT_ABSENT) return NULL;
    if (width) *width = unifont_raw[cp];
    return unifont_raw + XXEMUL_UNIFONT_CP_COUNT + offset;
}
