/* SPDX-License-Identifier: MIT */
#include "xxemul_win16_dialogs.h"
#include "platforms/xxemul_host_path.h"

#include <xxfclib/formats/executable/pe/xx_pe.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RT_VERSION = 16, VS_VERSION_INFO = 1 };

typedef struct win16_version_location {
    uint32_t offset, size;
} win16_version_location;

static xx_io_device *open_version_file(const xxemul_win16 *process, const char *path)
{
    char host[sizeof(process->workdir)];
    if (!win16_resolve_path(process, path, host, sizeof(host), 0))
        return xxemul_host_file_open(host, "rb");
    if (strpbrk(path, ":\\/")) return NULL;

    char candidate[WIN16_PATH_SIZE];
    const char *image = process->image_path;
    const char *directory_end = strrchr(image, '\\');
    if (directory_end) {
        int length = snprintf(candidate, sizeof(candidate), "%.*s%s", (int)(directory_end - image) + 1, image, path);
        if (length > 0 && (size_t)length < sizeof(candidate) &&
            !win16_resolve_path(process, candidate, host, sizeof(host), 0)) return xxemul_host_file_open(host, "rb");
    }
    static const char *const directories[] = {"C:\\WINDOWS\\SYSTEM\\", "C:\\WINDOWS\\"};
    for (size_t i = 0u; i < sizeof(directories) / sizeof(*directories); ++i) {
        int length = snprintf(candidate, sizeof(candidate), "%s%s", directories[i], path);
        if (length > 0 && (size_t)length < sizeof(candidate) &&
            !win16_resolve_path(process, candidate, host, sizeof(host), 0)) return xxemul_host_file_open(host, "rb");
    }
    return NULL;
}

static win16_version_location ne_version_location(xx_io_device *file, uint32_t header)
{
    win16_version_location result = {0};
    uint8_t offsets[4];
    if (!xx_io_read_at(file, (int64_t)header + 0x24, offsets, sizeof(offsets))) return result;
    uint16_t start = win16_u16(offsets), end = win16_u16(offsets + 2u);
    if (start < 64u || end <= start || end - start < 4) return result;

    size_t size = (size_t)(end - start);
    uint8_t *table = malloc(size);
    if (!table) return result;
    if (!xx_io_read_at(file, (int64_t)header + start, table, size)) goto done;
    unsigned shift = win16_u16(table);
    if (shift > 16u) goto done;
    for (size_t at = 2u; size - at >= 8u;) {
        uint16_t type = win16_u16(table + at), count = win16_u16(table + at + 2u);
        if (!type) break;
        at += 8u;
        if (count > (size - at) / 12u) break;
        if (type == (0x8000u | RT_VERSION)) {
            for (unsigned i = 0u; i < count; ++i) {
                const uint8_t *entry = table + at + (size_t)i * 12u;
                if (win16_u16(entry + 6u) != (0x8000u | VS_VERSION_INFO)) continue;
                result.offset = (uint32_t)win16_u16(entry) << shift;
                result.size = (uint32_t)win16_u16(entry + 2u) << shift;
                goto done;
            }
        }
        at += (size_t)count * 12u;
    }
done:
    free(table);
    return result;
}

static win16_version_location pe_version_location(xx_io_device *file)
{
    win16_version_location result = {0};
    xx_pe pe;
    xx_pe_init(&pe, file, 0);
    xx_resource_state *cursor = xx_pe_create_resources_reading(&pe.format, NULL);
    if (cursor) {
        int best_rank = 4;
        do {
            const xx_resource_record *resource = xx_pe_get_current_resource(&pe.format, cursor);
            if (!resource || resource->type_id != RT_VERSION || resource->name_id != VS_VERSION_INFO ||
                resource->offset <= 0 || resource->offset > UINT32_MAX ||
                resource->size < 4 || resource->size > UINT32_MAX) continue;
            unsigned language = resource->language_id;
            int rank = language == 0u ? 0 : language == 0x409u ? 1 : language == 9u ? 2 : 3;
            if (rank >= best_rank) continue;
            best_rank = rank;
            result.offset = (uint32_t)resource->offset;
            result.size = (uint32_t)resource->size;
        } while (xx_pe_resource_move_to_next(&pe.format, cursor, NULL));
        if (cursor->failed) result = (win16_version_location){0};
        xx_pe_free_resources_reading(&pe.format, cursor);
    }
    xx_pe_destroy(&pe);
    return result;
}

static win16_version_location version_location(xx_io_device *file)
{
    win16_version_location result = {0};
    uint8_t header[64], signature[4];
    if (!xx_io_read_at(file, 0, header, sizeof(header)) || memcmp(header, "MZ", 2u)) return result;
    uint32_t offset = win16_u32(header + 0x3cu);
    if (!xx_io_read_at(file, offset, signature, sizeof(signature))) return result;
    if (!memcmp(signature, "NE", 2u)) result = ne_version_location(file, offset);
    else if (!memcmp(signature, "PE\0\0", 4u)) result = pe_version_location(file);
    int64_t file_size = xx_io_size(file);
    if (!result.offset || file_size < 0 || (uint64_t)result.offset + result.size > (uint64_t)file_size)
        result = (win16_version_location){0};
    return result;
}

xxemul_status win16_file_version(const xxemul_win16 *process, const uint8_t *args, int size_only, uint32_t *result)
{
    uint32_t output = win16_u32(args);
    uint32_t filename = win16_u32(args + (size_only ? 4u : 12u));
    const char *path = win16_guest_string(process, filename, NULL);
    *result = 0u;
    if (!filename) return XXEMUL_STATUS_OK;
    if (!path) return XXEMUL_STATUS_ADDRESS_FAULT;
    xx_io_device *file = open_version_file(process, path);
    if (!file) return XXEMUL_STATUS_OK;
    win16_version_location resource = version_location(file);
    xxemul_status status = XXEMUL_STATUS_OK;
    if (resource.size && size_only) {
        uint8_t *handle = output ? win16_guest_pointer(process, output, 4u, 1) : NULL;
        if (output && !handle) status = XXEMUL_STATUS_ADDRESS_FAULT;
        else {
            if (handle) win16_put32(handle, resource.offset);
            *result = resource.size;
        }
    } else if (resource.size && output) {
        uint32_t size = win16_u32(args + 4u), handle = win16_u32(args + 8u);
        if (size > resource.size) size = resource.size;
        if (size && (!handle || handle == resource.offset)) {
            uint8_t *destination = win16_guest_pointer(process, output, size, 1);
            if (!destination) status = XXEMUL_STATUS_ADDRESS_FAULT;
            else if (xx_io_read_at(file, resource.offset, destination, size)) *result = size;
        }
    }
    xx_io_close(file);
    return status;
}

typedef struct win16_version_node {
    size_t end, key, key_length, value, children;
    uint16_t length, text;
} win16_version_node;

static size_t align_version_field(size_t offset)
{
    return (offset + 3u) & ~(size_t)3u;
}

static int read_version_node(const uint8_t *bytes, size_t start, size_t limit, unsigned width, win16_version_node *node)
{
    size_t header_size = width == 2u ? 6u : 4u;
    if (start > limit || limit - start < header_size + width) return 0;
    uint16_t span = win16_u16(bytes + start);
    if (span < header_size + width || span > limit - start) return 0;
    node->end = start + span;
    node->length = win16_u16(bytes + start + 2u);
    node->text = width == 2u ? win16_u16(bytes + start + 4u) : 0u;
    if (node->text > 1u) return 0;
    node->key = start + header_size;
    size_t end = node->key;
    while (node->end - end >= width && (width == 2u ? win16_u16(bytes + end) : bytes[end])) end += width;
    if (node->end - end < width) return 0;
    node->key_length = (end - node->key) / width;
    node->value = align_version_field(end + width);
    if (!node->length && node->value > node->end) node->value = end + width;
    size_t value_bytes = (size_t)node->length * (node->text ? width : 1u);
    if (node->value > node->end || value_bytes > node->end - node->value) return 0;
    node->children = align_version_field(node->value + value_bytes);
    return 1;
}

static unsigned upper_version_letter(unsigned value)
{
    return value >= 'a' && value <= 'z' ? value - ('a' - 'A') : value;
}

static int version_key_equal(const uint8_t *bytes, const win16_version_node *node, unsigned width,
                             const char *key, size_t count)
{
    if (node->key_length != count) return 0;
    for (size_t i = 0u; i < count; ++i) {
        const uint8_t *character = bytes + node->key + i * width;
        unsigned value = width == 2u ? win16_u16(character) : *character;
        if (upper_version_letter(value) != upper_version_letter((uint8_t)key[i])) return 0;
    }
    return 1;
}

static int find_version_child(const uint8_t *bytes, win16_version_node *parent, unsigned width, const char *key, size_t count)
{
    for (size_t offset = parent->children; offset < parent->end;) {
        win16_version_node candidate;
        if (!read_version_node(bytes, offset, parent->end, width, &candidate)) return 0;
        if (version_key_equal(bytes, &candidate, width, key, count)) {
            *parent = candidate;
            return 1;
        }
        offset = align_version_field(candidate.end);
    }
    return 0;
}

xxemul_status win16_query_version(const xxemul_win16 *process, const uint8_t *args, uint32_t *result)
{
    static const char root_key[] = "VS_VERSION_INFO";
    uint32_t address = win16_u32(args + 12u), query = win16_u32(args + 8u), pointer = win16_u32(args + 4u);
    *result = 0u;
    if (!address || !query || !pointer) return XXEMUL_STATUS_OK;
    const uint8_t *header = win16_guest_pointer(process, address, 2u, 0);
    const char *component = win16_guest_string(process, query, NULL);
    if (!header || !component) return XXEMUL_STATUS_ADDRESS_FAULT;
    size_t size = win16_u16(header);
    const uint8_t *bytes = win16_guest_pointer(process, address, size, 0);
    if (!bytes) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_version_node node;
    unsigned width = 1u;
    if (!read_version_node(bytes, 0u, size, width, &node) ||
        !version_key_equal(bytes, &node, width, root_key, sizeof(root_key) - 1u)) {
        width = 2u;
        if (!read_version_node(bytes, 0u, size, width, &node) ||
            !version_key_equal(bytes, &node, width, root_key, sizeof(root_key) - 1u)) return XXEMUL_STATUS_OK;
    }
    while (*component) {
        while (*component == '\\') ++component;
        if (!*component) break;
        size_t length = strcspn(component, "\\");
        if (!find_version_child(bytes, &node, width, component, length)) return XXEMUL_STATUS_OK;
        component += length;
    }
    if (node.text || node.value > (size_t)UINT16_MAX - (uint16_t)address) return XXEMUL_STATUS_OK;
    uint32_t length_address = win16_u32(args);
    uint8_t *output = win16_guest_pointer(process, pointer, 4u, 1);
    uint8_t *length = length_address ? win16_guest_pointer(process, length_address, 2u, 1) : NULL;
    if (!output || (length_address && !length)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_put32(output, address + (uint32_t)node.value);
    if (length) win16_put16(length, node.length);
    *result = 1u;
    return XXEMUL_STATUS_OK;
}
