/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_RESOURCES_H
#define XXEMUL_OS2_RESOURCES_H
#include <xxemul/xxemul.h>
#include <stddef.h>
#include <stdint.h>
typedef struct xxemul_os2_resource {
    uint16_t type, id;
    uint32_t address, size;
} xxemul_os2_resource;
#define XXEMUL_OS2_MENU_ITEMS 512u
typedef struct xxemul_os2_menu_item {
    uint16_t menu, submenu, style, attribute, id, text_length;
    uint32_t text_offset;
} xxemul_os2_menu_item;
typedef struct xxemul_os2_menu {
    uint16_t menu_count, item_count;
    xxemul_os2_menu_item items[XXEMUL_OS2_MENU_ITEMS];
} xxemul_os2_menu;
xxemul_status xxemul_os2_menu_decode(const uint8_t *bytes, size_t size, xxemul_os2_menu *out);
/* Validate a complete OS/2 ACCELTABLE before copying it into PM state. */
xxemul_status xxemul_os2_accel_validate(const uint8_t *bytes, size_t size, uint16_t *count, uint16_t *codepage);
/* Translate an LX resource directory to already-mapped guest object addresses.
 * Output is untouched on malformed input or insufficient capacity. */
xxemul_status xxemul_os2_resources_read(const uint8_t *image, size_t size,
                                        const uint32_t *object_addresses, const uint32_t *object_sizes,
                                        size_t object_count, xxemul_os2_resource *out,
                                        size_t capacity, size_t *count);
#endif
