/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_resources.h"

#include <stdlib.h>
#include <string.h>

enum { RT_ICON = 3, RT_DIALOG = 5, RT_STRING = 6, RT_GROUP_ICON = 14, DS_SETFONT = 0x40,
       RESOURCE_TYPE_SIZE = 8, RESOURCE_ENTRY_SIZE = 12 };

typedef struct win16_resource {
    uint8_t *data;
    size_t size;
    uint16_t type, id;
    char *name;
} win16_resource;

struct win16_resources {
    win16_resource *entries;
    size_t count;
};

typedef struct resource_input {
    const uint8_t *data;
    size_t left;
} resource_input;

static uint16_t read_word(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t read_dword(const uint8_t *bytes)
{
    return (uint32_t)read_word(bytes) | (uint32_t)read_word(bytes + 2) << 16;
}

static const uint8_t *take(resource_input *input, size_t count)
{
    if (count > input->left) return NULL;
    const uint8_t *start = input->data;
    input->data += count;
    input->left -= count;
    return start;
}

static int take_string(resource_input *input, char *out, size_t capacity)
{
    const uint8_t *end = memchr(input->data, 0, input->left);
    if (!end) return 0;
    size_t length = (size_t)(end - input->data);
    size_t copied = length < capacity - 1 ? length : capacity - 1;
    memcpy(out, take(input, length + 1), copied);
    out[copied] = '\0';
    return 1;
}

static int take_name(resource_input *input, uint16_t *id, char *name, size_t capacity)
{
    if (input->left && input->data[0] == 0xff) {
        const uint8_t *ordinal = take(input, 3);
        if (!ordinal) return 0;
        *id = read_word(ordinal + 1);
        return 1;
    }
    return take_string(input, name, capacity);
}

static xxemul_status collect_resources(const uint8_t *image, size_t size, resource_input directory,
                                       unsigned shift, win16_resources *resources, size_t *needed)
{
    const uint8_t *table = directory.data - 2;
    const size_t table_length = directory.left + 2;
    while (directory.left >= 2) {
        uint16_t type = read_word(directory.data);
        if (!type) return XXEMUL_STATUS_OK;
        const uint8_t *group = take(&directory, RESOURCE_TYPE_SIZE);
        if (!group) break;
        unsigned count = read_word(group + 2);
        const uint8_t *entry = take(&directory, (size_t)count * RESOURCE_ENTRY_SIZE);
        if (!entry) break;
        if (!(type & 0x8000u)) continue;
        type &= 0x7fffu;
        if (type != WIN16_RT_BITMAP && type != RT_DIALOG && type != RT_STRING && type != RT_ICON && type != RT_GROUP_ICON) continue;
        for (unsigned i = 0; i < count; ++i, entry += RESOURCE_ENTRY_SIZE) {
            uint16_t id = read_word(entry + 6);
            int named = !(id & 0x8000u);
            size_t name_length = 0;
            if (named) {
                if (id >= table_length) return XXEMUL_STATUS_INVALID_IMAGE;
                name_length = table[id];
                if (!name_length || name_length > table_length - id - 1 || memchr(table + id + 1, 0, name_length))
                    return XXEMUL_STATUS_INVALID_IMAGE;
            }
            size_t offset = (size_t)read_word(entry) << shift;
            size_t length = (size_t)read_word(entry + 2) << shift;
            if (!length || offset > size || length > size - offset) return XXEMUL_STATUS_INVALID_IMAGE;
            if (resources) {
                win16_resource *resource = &resources->entries[resources->count++];
                if (named) {
                    resource->name = malloc(name_length + 1);
                    if (!resource->name) return XXEMUL_STATUS_OUT_OF_MEMORY;
                    memcpy(resource->name, table + id + 1, name_length);
                    resource->name[name_length] = '\0';
                }
                resource->data = malloc(length);
                if (!resource->data) return XXEMUL_STATUS_OUT_OF_MEMORY;
                memcpy(resource->data, image + offset, length);
                resource->size = length;
                resource->type = type;
                resource->id = id & 0x7fffu;
            } else {
                /* Repeated or overlapping ranges may otherwise amplify one image indefinitely. */
                if (length > size - *needed) return XXEMUL_STATUS_INVALID_IMAGE;
                *needed += length;
            }
        }
    }
    return XXEMUL_STATUS_INVALID_IMAGE;
}

void xxemul_win16_resources_free(win16_resources *resources)
{
    if (!resources) return;
    for (size_t i = 0; i < resources->count; ++i) {
        free(resources->entries[i].data);
        free(resources->entries[i].name);
    }
    free(resources->entries);
    free(resources);
}

xxemul_status xxemul_win16_resources_read(const uint8_t *image, size_t size, size_t ne_offset, win16_resources **out)
{
    if (!out || !image) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (ne_offset > size || size - ne_offset < 64 || memcmp(image + ne_offset, "NE", 2)) return XXEMUL_STATUS_INVALID_IMAGE;
    unsigned first = read_word(image + ne_offset + 0x24);
    unsigned limit = read_word(image + ne_offset + 0x26);
    if (!first || first == limit) return XXEMUL_STATUS_OK;
    if (first < 64 || limit <= first || limit > size - ne_offset || limit - first < 4) return XXEMUL_STATUS_INVALID_IMAGE;
    const uint8_t *table = image + ne_offset + first;
    unsigned shift = read_word(table);
    if (shift > 16) return XXEMUL_STATUS_INVALID_IMAGE;
    resource_input directory = {table + 2, limit - first - 2};
    size_t needed = 0;
    xxemul_status status = collect_resources(image, size, directory, shift, NULL, &needed);
    if (status != XXEMUL_STATUS_OK || !needed) return status;

    win16_resources *resources = calloc(1, sizeof(*resources));
    if (!resources) return XXEMUL_STATUS_OUT_OF_MEMORY;
    resources->entries = calloc(directory.left / RESOURCE_ENTRY_SIZE, sizeof(*resources->entries));
    if (!resources->entries) status = XXEMUL_STATUS_OUT_OF_MEMORY;
    else status = collect_resources(image, size, directory, shift, resources, NULL);
    if (status != XXEMUL_STATUS_OK) {
        xxemul_win16_resources_free(resources);
        return status;
    }
    *out = resources;
    return XXEMUL_STATUS_OK;
}

static int parse_control(resource_input *input, win16_dialog_control *control)
{
    const uint8_t *entry = take(input, 14);
    if (!entry || !input->left) return 0;
    control->x = (int16_t)read_word(entry);
    control->y = (int16_t)read_word(entry + 2);
    control->width = (int16_t)read_word(entry + 4);
    control->height = (int16_t)read_word(entry + 6);
    control->id = read_word(entry + 8);
    control->style = read_dword(entry + 10);
    if (input->data[0] & 0x80) control->class_atom = *take(input, 1);
    else if (!take_string(input, control->class_name, sizeof(control->class_name))) return 0;
    if (!take_name(input, &control->text_id, control->text, sizeof(control->text)) || !input->left) return 0;
    control->extra_size = *take(input, 1);
    return take(input, control->extra_size) != NULL;
}

xxemul_status xxemul_win16_parse_dialog(const uint8_t *bytes, size_t length, win16_dialog_template *out)
{
    resource_input input = {bytes, length};
    const uint8_t *header = take(&input, 13);
    if (!header) return XXEMUL_STATUS_INVALID_IMAGE;
    memset(out, 0, sizeof(*out));
    out->style = read_dword(header);
    out->count = header[4];
    out->x = (int16_t)read_word(header + 5);
    out->y = (int16_t)read_word(header + 7);
    out->width = (int16_t)read_word(header + 9);
    out->height = (int16_t)read_word(header + 11);
    if (!take_name(&input, &out->menu_id, out->menu_name, sizeof(out->menu_name)) ||
        !take_string(&input, out->class_name, sizeof(out->class_name)) ||
        !take_string(&input, out->title, sizeof(out->title))) return XXEMUL_STATUS_INVALID_IMAGE;
    if (out->style & DS_SETFONT) {
        const uint8_t *points = take(&input, 2);
        if (!points || !take_string(&input, out->font_name, sizeof(out->font_name))) return XXEMUL_STATUS_INVALID_IMAGE;
        out->point_size = read_word(points);
    }
    for (unsigned i = 0; i < out->count; ++i)
        if (!parse_control(&input, &out->controls[i])) return XXEMUL_STATUS_INVALID_IMAGE;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_win16_resources_dialog(const win16_resources *resources, uint16_t id, win16_dialog_template *out)
{
    if (!out) return XXEMUL_STATUS_INVALID_ARGUMENT;
    const uint8_t *bytes;
    size_t length;
    xxemul_status status = xxemul_win16_resources_slice(resources, RT_DIALOG, id, &bytes, &length);
    return status == XXEMUL_STATUS_OK ? xxemul_win16_parse_dialog(bytes, length, out) : status;
}

xxemul_status xxemul_win16_resources_dialog_named(const win16_resources *resources, const char *name, win16_dialog_template *out)
{
    if (!out) return XXEMUL_STATUS_INVALID_ARGUMENT;
    const uint8_t *bytes;
    size_t length;
    xxemul_status status = xxemul_win16_resources_named_slice(resources, RT_DIALOG, name, &bytes, &length);
    return status == XXEMUL_STATUS_OK ? xxemul_win16_parse_dialog(bytes, length, out) : status;
}

xxemul_status xxemul_win16_resources_slice(const win16_resources *resources, uint16_t type, uint16_t id,
                                         const uint8_t **bytes, size_t *length)
{
    if (!resources || !bytes || !length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < resources->count; ++i) {
        const win16_resource *resource = &resources->entries[i];
        if (resource->type == type && !resource->name && resource->id == id) {
            *bytes = resource->data;
            *length = resource->size;
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

static unsigned upper_ascii(unsigned char character)
{
    return character >= 'a' && character <= 'z' ? (unsigned)character - ('a' - 'A') : character;
}

static int equal_name(const char *a, const char *b)
{
    while (*a && upper_ascii((unsigned char)*a) == upper_ascii((unsigned char)*b)) { ++a; ++b; }
    return !*a && !*b;
}

xxemul_status xxemul_win16_resources_named_slice(const win16_resources *resources, uint16_t type, const char *name,
                                               const uint8_t **bytes, size_t *length)
{
    if (!resources || !name || !bytes || !length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < resources->count; ++i) {
        const win16_resource *resource = &resources->entries[i];
        if (resource->type == type && resource->name && equal_name(resource->name, name)) {
            *bytes = resource->data;
            *length = resource->size;
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_win16_resources_string(const win16_resources *resources, uint16_t id, const uint8_t **bytes, size_t *length)
{
    if (!bytes || !length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    const uint8_t *block;
    size_t block_size;
    xxemul_status status = xxemul_win16_resources_slice(resources, RT_STRING, (uint16_t)(id / 16u + 1u), &block, &block_size);
    if (status != XXEMUL_STATUS_OK) return status;
    resource_input input = {block, block_size};
    for (unsigned index = 0; index <= id % 16u; ++index) {
        const uint8_t *width = take(&input, 1);
        if (!width) return XXEMUL_STATUS_INVALID_IMAGE;
        const uint8_t *string = take(&input, *width);
        if (!string) return XXEMUL_STATUS_INVALID_IMAGE;
        if (index == id % 16u) {
            *bytes = string;
            *length = *width;
        }
    }
    return XXEMUL_STATUS_OK;
}
