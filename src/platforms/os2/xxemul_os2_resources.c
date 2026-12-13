/* SPDX-License-Identifier: MIT */
#include "xxemul_os2_resources.h"
#include <limits.h>
#include <string.h>

static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8u; }
static uint32_t get32(const uint8_t *p) { return get16(p) | get16(p + 2u) << 16u; }

xxemul_status xxemul_os2_accel_validate(const uint8_t *bytes, size_t size, uint16_t *count, uint16_t *codepage)
{
    uint32_t n;
    if (!bytes || !count || !codepage) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (size < 4u) return XXEMUL_STATUS_INVALID_IMAGE;
    n = get16(bytes);
    if (n != (size - 4u) / 6u || (size - 4u) % 6u) return XXEMUL_STATUS_INVALID_IMAGE;
    *count = (uint16_t)n; *codepage = (uint16_t)get16(bytes + 2u);
    return XXEMUL_STATUS_OK;
}

/* OS/2 RT_MENU blocks have a 10-byte header followed by items; submenu
 * items are followed immediately by another complete block. */
static xxemul_status read_menu(const uint8_t *bytes, size_t size, size_t *position, uint16_t menu,
                               unsigned depth, xxemul_os2_menu *parsed)
{
    size_t start = *position, end, pos;
    uint32_t length, count;
    if (depth > 32u || start > size || size - start < 10u) return XXEMUL_STATUS_INVALID_IMAGE;
    length = get32(bytes + start); count = get16(bytes + start + 8u);
    if (length < 10u || length > size - start || get16(bytes + start + 6u) != 4u) return XXEMUL_STATUS_INVALID_IMAGE;
    end = start + length; pos = start + 10u;
    for (uint32_t i = 0; i < count; ++i) {
        xxemul_os2_menu_item *item; uint16_t style; const uint8_t *terminator;
        if (pos > end || end - pos < 6u || parsed->item_count == XXEMUL_OS2_MENU_ITEMS) return XXEMUL_STATUS_INVALID_IMAGE;
        item = &parsed->items[parsed->item_count++]; item->menu = menu;
        style = (uint16_t)get16(bytes + pos); item->style = style;
        item->attribute = (uint16_t)get16(bytes + pos + 2u); item->id = (uint16_t)get16(bytes + pos + 4u);
        pos += 6u;
        if (!(style & 0x0004u)) { /* separators have no trailing text */
            terminator = memchr(bytes + pos, 0, end - pos);
            if (!terminator || (size_t)(terminator - (bytes + pos)) > UINT16_MAX) return XXEMUL_STATUS_INVALID_IMAGE;
            item->text_offset = (uint32_t)pos; item->text_length = (uint16_t)(terminator - (bytes + pos));
            pos += item->text_length + 1u;
        }
        if (style & 0x0010u) {
            xxemul_status status;
            if (parsed->menu_count == UINT16_MAX) return XXEMUL_STATUS_INVALID_IMAGE;
            item->submenu = parsed->menu_count++;
            status = read_menu(bytes, end, &pos, item->submenu, depth + 1u, parsed);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    if (pos != end) return XXEMUL_STATUS_INVALID_IMAGE;
    *position = end;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_os2_menu_decode(const uint8_t *bytes, size_t size, xxemul_os2_menu *out)
{
    xxemul_os2_menu parsed; xxemul_status status; size_t position = 0;
    if (!bytes || !out || size > UINT32_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(&parsed, 0, sizeof(parsed)); parsed.menu_count = 1u;
    status = read_menu(bytes, size, &position, 0u, 0u, &parsed);
    if (status != XXEMUL_STATUS_OK || position != size) return XXEMUL_STATUS_INVALID_IMAGE;
    *out = parsed;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_os2_resources_read(const uint8_t *image, size_t size,
                                        const uint32_t *addresses, const uint32_t *sizes,
                                        size_t object_count, xxemul_os2_resource *out,
                                        size_t capacity, size_t *count)
{
    size_t header = 0, table, n;
    if (!image || !addresses || !sizes || !count || (capacity && !out)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (size >= 2u && image[0] == 'M' && image[1] == 'Z') {
        if (size < 64u) return XXEMUL_STATUS_INVALID_IMAGE;
        header = get32(image + 0x3cu);
    }
    if (header > size || size - header < 0xc4u || image[header] != 'L' || image[header + 1u] != 'X' ||
        image[header + 2u] || image[header + 3u] || get32(image + header + 0x44u) != object_count)
        return XXEMUL_STATUS_INVALID_IMAGE;
    n = get32(image + header + 0x54u);
    table = get32(image + header + 0x50u);
    if (table > size - header || n > (size - header - table) / 14u) return XXEMUL_STATUS_INVALID_IMAGE;
    table += header;
    if (n > capacity) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t *record = image + table + i * 14u;
        uint32_t length = get32(record + 4u), object = get16(record + 8u), offset = get32(record + 10u);
        if (!object || object > object_count || offset > sizes[object - 1u] || length > sizes[object - 1u] - offset ||
            (uint64_t)addresses[object - 1u] + offset > UINT32_MAX ||
            (uint64_t)addresses[object - 1u] + offset + length > (uint64_t)UINT32_MAX + 1u)
            return XXEMUL_STATUS_INVALID_IMAGE;
    }
    for (size_t i = 0; i < n; ++i) {
        const uint8_t *record = image + table + i * 14u;
        uint32_t object = get16(record + 8u);
        out[i].type = (uint16_t)get16(record); out[i].id = (uint16_t)get16(record + 2u);
        out[i].size = get32(record + 4u); out[i].address = addresses[object - 1u] + get32(record + 10u);
    }
    *count = n;
    return XXEMUL_STATUS_OK;
}
