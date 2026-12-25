/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_resources.h"

#include <stdlib.h>
#include <string.h>

enum { RT_ICON = 3, RT_DIALOG = 5, RT_STRING = 6, RT_GROUP_ICON = 14, DS_SETFONT = 0x40,
       RESOURCE_TYPE_SIZE = 8, RESOURCE_ENTRY_SIZE = 12 };

typedef struct win16_resource {
    const uint8_t *data;
    size_t size;
    uint32_t offset;
    uint16_t type, id;
    char *type_name, *name;
} win16_resource;

struct win16_resources {
    win16_resource *entries;
    size_t count;
    uint8_t *image;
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

static int resource_name(const uint8_t *table, size_t length, uint16_t index)
{
    if (index >= length) return 0;
    size_t count = table[index];
    return count && count < length - index && !memchr(table + index + 1u, 0, count);
}

static char *copy_resource_name(const uint8_t *table, uint16_t index)
{
    size_t count = table[index];
    char *name = malloc(count + 1u);
    if (!name) return NULL;
    memcpy(name, table + index + 1u, count);
    name[count] = '\0';
    return name;
}

static xxemul_status collect_resources(const uint8_t *image, size_t size, resource_input directory,
                                       unsigned shift, win16_resources *resources)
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
        int named_type = !(type & 0x8000u);
        if (named_type && !resource_name(table, table_length, type)) return XXEMUL_STATUS_INVALID_IMAGE;
        for (unsigned i = 0; i < count; ++i, entry += RESOURCE_ENTRY_SIZE) {
            uint16_t id = read_word(entry + 6);
            int named = !(id & 0x8000u);
            if (named && !resource_name(table, table_length, id)) return XXEMUL_STATUS_INVALID_IMAGE;
            size_t offset = (size_t)read_word(entry) << shift;
            size_t length = (size_t)read_word(entry + 2) << shift;
            if (!length || offset > size || length > size - offset) return XXEMUL_STATUS_INVALID_IMAGE;
            win16_resource *resource = &resources->entries[resources->count++];
            if (named_type && !(resource->type_name = copy_resource_name(table, type))) return XXEMUL_STATUS_OUT_OF_MEMORY;
            if (named && !(resource->name = copy_resource_name(table, id))) return XXEMUL_STATUS_OUT_OF_MEMORY;
            resource->data = image + offset;
            resource->offset = (uint32_t)offset;
            resource->size = length;
            resource->type = type & 0x7fffu;
            resource->id = id & 0x7fffu;
        }
    }
    return XXEMUL_STATUS_INVALID_IMAGE;
}

void xxemul_win16_resources_free(win16_resources *resources)
{
    if (!resources) return;
    for (size_t i = 0; i < resources->count; ++i) {
        free(resources->entries[i].type_name);
        free(resources->entries[i].name);
    }
    free(resources->entries);
    free(resources->image);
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
    unsigned shift = read_word(image + ne_offset + first);
    if (shift > 16) return XXEMUL_STATUS_INVALID_IMAGE;
    win16_resources *resources = calloc(1, sizeof(*resources));
    if (!resources) return XXEMUL_STATUS_OUT_OF_MEMORY;
    size_t directory_size = limit - first - 2u;
    resources->image = malloc(size);
    resources->entries = calloc(directory_size / RESOURCE_ENTRY_SIZE + 1u, sizeof(*resources->entries));
    xxemul_status status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (resources->image && resources->entries) {
        memcpy(resources->image, image, size);
        resource_input directory = {resources->image + ne_offset + first + 2u, directory_size};
        status = collect_resources(resources->image, size, directory, shift, resources);
    }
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
        if (!resource->type_name && resource->type == type && !resource->name && resource->id == id) {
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

static int resource_key(uint16_t actual, const char *actual_name, uint16_t wanted, const char *wanted_name)
{
    if (wanted_name) return actual_name && equal_name(actual_name, wanted_name);
    return !actual_name && actual == wanted;
}

static const char *normalize_resource_name(const char *text, uint16_t *ordinal)
{
    if (!text || text[0] != '#' || text[1] < '0' || text[1] > '9') return text;
    uint32_t value = 0u;
    for (const char *digit = text + 1u; *digit; ++digit) {
        if (*digit < '0' || *digit > '9') return text;
        value = value * 10u + (uint32_t)(*digit - '0');
        if (value > UINT16_MAX) return text;
    }
    *ordinal = (uint16_t)(value & 0x7fffu);
    return NULL;
}

uint16_t win16_resource_find(const win16_resources *resources, uint16_t type, const char *type_name,
                            uint16_t id, const char *name)
{
    if (!resources) return 0u;
    type_name = normalize_resource_name(type_name, &type);
    name = normalize_resource_name(name, &id);
    for (size_t i = 0; i < resources->count; ++i) {
        const win16_resource *resource = &resources->entries[i];
        if (resource_key(resource->type, resource->type_name, type, type_name) &&
            resource_key(resource->id, resource->name, id, name))
            return (uint16_t)(i + 1u);
    }
    /* Older linkers number every resource and keep the names in a separate table. */
    enum { RT_NAMETABLE = 15 };
    for (size_t i = 0; name && !type_name && i < resources->count; ++i) {
        const win16_resource *table = &resources->entries[i];
        if (table->type_name || table->type != RT_NAMETABLE) continue;
        for (size_t at = 0; at + 6u < table->size;) {
            const uint8_t *entry = table->data + at;
            size_t length = (size_t)(entry[0] | entry[1] << 8u);
            if (length < 8u || length > table->size - at || entry[length - 1u]) break;
            uint16_t entry_type = (uint16_t)((entry[2] | entry[3] << 8u) & 0x7fff);
            const char *entry_type_name = (const char *)entry + 6u, *entry_name = entry_type_name + strlen(entry_type_name) + 1u;
            if (entry_type == type && entry_name < (const char *)entry + length && equal_name(entry_name, name))
                return win16_resource_find(resources, type, NULL, (uint16_t)((entry[4] | entry[5] << 8u) & 0x7fff), NULL);
            at += length;
        }
    }
    return 0u;
}

const uint8_t *win16_resource_data(const win16_resources *resources, uint16_t handle, size_t *length, uint32_t *offset)
{
    if (!resources || !handle || handle > resources->count) return NULL;
    const win16_resource *resource = &resources->entries[handle - 1u];
    if (length) *length = resource->size;
    if (offset) *offset = resource->offset;
    return resource->data;
}

xxemul_status xxemul_win16_resources_named_slice(const win16_resources *resources, uint16_t type, const char *name,
                                               const uint8_t **bytes, size_t *length)
{
    if (!resources || !name || !bytes || !length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < resources->count; ++i) {
        const win16_resource *resource = &resources->entries[i];
        if (!resource->type_name && resource->type == type && resource->name && equal_name(resource->name, name)) {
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
