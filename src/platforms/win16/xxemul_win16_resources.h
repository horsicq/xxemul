/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_RESOURCES_H
#define XXEMUL_INTERNAL_WIN16_RESOURCES_H

#include <xxemul/xxemul.h>

typedef struct win16_resources win16_resources;

/* Keep the guest strings at the control API's full ANSI capacity.
 * The public dialog caption is a shorter preview. */
enum { WIN16_DIALOG_TEXT_SIZE = 256 };

typedef struct win16_dialog_control {
    uint32_t style;
    int16_t x, y, width, height;
    uint16_t id, text_id;
    uint8_t class_atom, extra_size;
    char class_name[64], text[WIN16_DIALOG_TEXT_SIZE];
} win16_dialog_control;

typedef struct win16_dialog_template {
    uint32_t style;
    int16_t x, y, width, height;
    uint16_t menu_id, point_size;
    uint8_t count;
    char menu_name[64], class_name[64], title[WIN16_DIALOG_TEXT_SIZE], font_name[64];
    win16_dialog_control controls[255];
} win16_dialog_template;

enum { WIN16_RT_BITMAP = 2 };

/* Index the image's named and numeric resources. */
xxemul_status xxemul_win16_resources_read(const uint8_t *image, size_t size, size_t ne_offset, win16_resources **out);
void xxemul_win16_resources_free(win16_resources *resources);
uint16_t win16_resource_find(const win16_resources *resources, uint16_t type, const char *type_name,
                            uint16_t id, const char *name);
const uint8_t *win16_resource_data(const win16_resources *resources, uint16_t handle, size_t *length, uint32_t *offset);
xxemul_status xxemul_win16_parse_dialog(const uint8_t *bytes, size_t length, win16_dialog_template *out);
xxemul_status xxemul_win16_resources_dialog(const win16_resources *resources, uint16_t id, win16_dialog_template *out);
xxemul_status xxemul_win16_resources_dialog_named(const win16_resources *resources, const char *name, win16_dialog_template *out);
/* The returned bytes are owned by resources. Pass resource type without the NE high bit. */
xxemul_status xxemul_win16_resources_slice(const win16_resources *resources, uint16_t type, uint16_t id,
                                         const uint8_t **bytes, size_t *length);
xxemul_status xxemul_win16_resources_named_slice(const win16_resources *resources, uint16_t type, const char *name,
                                               const uint8_t **bytes, size_t *length);
xxemul_status xxemul_win16_resources_string(const win16_resources *resources, uint16_t id, const uint8_t **bytes, size_t *length);

#endif
