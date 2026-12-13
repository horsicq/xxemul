/* SPDX-License-Identifier: MIT */

#include "xxemul_internal.h"
#include "xxemul_os2.h"

#include <xxfclib/formats/executable/lx/xx_lx.h>

#include <string.h>

/* Field layouts follow IBM OS/2 LX revision 10, sections 3.2 and 3.4–3.18. */
enum {
    LX_HEADER_SIZE = 0xc4,
    LX_OBJECT_SIZE = 24,
    LX_PAGE_SIZE = 4096,
    LX_ARENA_SIZE = 16 * 1024 * 1024,
    LX_REGION_LIMIT = 256 * 1024 * 1024,
    LX_MAX_OBJECTS = 4096,
    LX_OBJECT_WRITE = 0x0002,
    LX_OBJECT_EXECUTE = 0x0004,
    LX_OBJECT_RESOURCE = 0x0008,
    LX_OBJECT_BIG = 0x2000,
    LX_MODULE_NOLOAD = 0x2000,
    LX_MODULE_TYPE = 0x38000,
    LX_PAGE_STORED = 0,
    LX_PAGE_ITERATED = 1,
    LX_PAGE_INVALID = 2,
    LX_PAGE_ZERO = 3,
    LX_PAGE_EXEPACK2 = 5,
    LX_SOURCE_ALIAS = 0x10,
    LX_SOURCE_LIST = 0x20,
    LX_TARGET_ADDITIVE = 0x04,
    LX_TARGET_CHAIN = 0x08,
    LX_TARGET_WIDE = 0x10,
    LX_ADDITIVE_WIDE = 0x20,
    LX_OBJECT_WIDE = 0x40,
    LX_ORDINAL_NARROW = 0x80
};

typedef struct lx_input {
    const uint8_t *bytes;
    size_t size;
    xx_lx *image;
} lx_input;

typedef struct lx_fixups {
    const lx_input *input;
    const uint8_t **modules;
    const uint8_t *procedures;
    size_t procedures_size;
} lx_fixups;

static uint32_t lx_read(const uint8_t *bytes, unsigned width)
{
    uint32_t value = 0;
    for (unsigned index = 0; index < width; ++index) value |= (uint32_t)bytes[index] << (8u * index);
    return value;
}

static const uint8_t *lx_range(const lx_input *source, uint64_t offset, uint64_t size)
{
    if (offset > source->size || size > source->size - offset) return NULL;
    return source->bytes + (size_t)offset;
}

static bool lx_take(const uint8_t **cursor, const uint8_t *end, unsigned width, uint32_t *value)
{
    if ((size_t)(end - *cursor) < width) return false;
    *value = lx_read(*cursor, width);
    *cursor += width;
    return true;
}

static void lx_write(uint8_t *bytes, unsigned width, uint32_t value)
{
    for (unsigned index = 0; index < width; ++index) bytes[index] = (uint8_t)(value >> (8u * index));
}

static bool lx_resource_needs_address(const xx_linear_object *object)
{
    /* A resource object may leave the choice of relocation base to the loader. */
    return object->base_address == 0u && (object->flags & LX_OBJECT_RESOURCE) != 0u;
}

static xxemul_status lx_load_iterated(const uint8_t *data, size_t size, uint8_t *page, size_t remaining)
{
    uint8_t expanded[LX_PAGE_SIZE] = {0};
    size_t used = 0;
    const uint8_t *end = data + size;
    while (data != end) {
        uint32_t count, length;
        if (!lx_take(&data, end, 2, &count) || !lx_take(&data, end, 2, &length) ||
            !count || !length || length > (size_t)(end - data) || count > (sizeof(expanded) - used) / length) {
            return XXEMUL_STATUS_INVALID_IMAGE;
        }
        for (uint32_t i = 0; i < count; ++i) {
            memcpy(expanded + used, data, length);
            used += length;
        }
        data += length;
    }
    memcpy(page, expanded, remaining);
    return XXEMUL_STATUS_OK;
}

/* OS/2 LX EXEPACK:2 is a page-local byte-aligned LZ stream. See Wynn and Wu,
 * The Effect of Compression on Performance in a Demand Paging System,
 * section 3.2, and https://github.com/lightelf76/OS2BITS/blob/master/lxunpack.h
 * for the unbiased long-match length and two-byte terminator used in files.
 * The caller zeroes any part of the virtual page not emitted. */
static xxemul_status lx_load_exepack2(const uint8_t *data, size_t size, uint8_t *page, size_t remaining)
{
    uint8_t expanded[LX_PAGE_SIZE] = {0};
    size_t input = 0, output = 0;
    while (input < size) {
        uint32_t token = data[input++];
        size_t roots = 0, length = 0, distance = 0;
        switch (token & 3u) {
            case 0:
                roots = token >> 2u;
                if (!roots) {
                    unsigned count;
                    if (input >= size) return XXEMUL_STATUS_INVALID_IMAGE;
                    count = data[input++];
                    if (!count) {
                        memcpy(page, expanded, remaining);
                        return XXEMUL_STATUS_OK;
                    }
                    if (input >= size || count > sizeof(expanded) - output) return XXEMUL_STATUS_INVALID_IMAGE;
                    memset(expanded + output, data[input++], count);
                    output += count;
                    continue;
                }
                break;
            case 1:
                if (input >= size) return XXEMUL_STATUS_INVALID_IMAGE;
                token |= (uint32_t)data[input++] << 8u;
                roots = (token >> 2u) & 3u;
                length = ((token >> 4u) & 7u) + 3u;
                distance = token >> 7u;
                break;
            case 2:
                if (input >= size) return XXEMUL_STATUS_INVALID_IMAGE;
                token |= (uint32_t)data[input++] << 8u;
                length = ((token >> 2u) & 3u) + 3u;
                distance = token >> 4u;
                break;
            case 3:
                if (size - input < 2u) return XXEMUL_STATUS_INVALID_IMAGE;
                token |= (uint32_t)data[input] << 8u;
                token |= (uint32_t)data[input + 1u] << 16u;
                input += 2u;
                roots = (token >> 2u) & 15u;
                /* Unlike the short and medium forms, this length is not biased. */
                length = (token >> 6u) & 63u;
                distance = token >> 12u;
                break;
        }
        if (roots > size - input || roots > sizeof(expanded) - output) return XXEMUL_STATUS_INVALID_IMAGE;
        memcpy(expanded + output, data + input, roots);
        input += roots;
        output += roots;
        if (length) {
            if (!distance || distance > output || length > sizeof(expanded) - output) return XXEMUL_STATUS_INVALID_IMAGE;
            while (length--) {
                expanded[output] = expanded[output - distance];
                ++output;
            }
        }
    }
    return XXEMUL_STATUS_INVALID_IMAGE; /* Every stream requires an end marker. */
}

static xxemul_status lx_load_pages(const lx_input *source, const xx_linear_object *object, uint8_t *target, uint32_t iterated_offset)
{
    const xx_lx *image = source->image;
    for (uint32_t page_index = 0; page_index < object->page_count; ++page_index) {
        const xx_linear_page *page = &image->pages[object->first_page - 1u + page_index];
        size_t virtual_offset = (size_t)page_index * LX_PAGE_SIZE;
        size_t virtual_size = object->virtual_size - virtual_offset;
        size_t stored_size = page->data_size;
        uint64_t stored_offset = (uint64_t)page->data_offset << (image->last_page_size_or_shift & 31u);
        const uint8_t *data;

        if (virtual_size > LX_PAGE_SIZE) virtual_size = LX_PAGE_SIZE;
        switch (page->flags) {
            case LX_PAGE_ZERO:
            case LX_PAGE_INVALID:
                break;
            case LX_PAGE_STORED:
                if (!image->data_pages_offset) return XXEMUL_STATUS_INVALID_IMAGE;
                if (!stored_size) stored_size = LX_PAGE_SIZE;
                data = lx_range(source, image->data_pages_offset + stored_offset, stored_size);
                if (!data || stored_size > LX_PAGE_SIZE) return XXEMUL_STATUS_INVALID_IMAGE;
                memcpy(target + virtual_offset, data, stored_size < virtual_size ? stored_size : virtual_size);
                break;
            case LX_PAGE_ITERATED:
                data = lx_range(source, iterated_offset + stored_offset, stored_size);
                if (!iterated_offset || !data || !stored_size) return XXEMUL_STATUS_INVALID_IMAGE;
                if (lx_load_iterated(data, stored_size, target + virtual_offset, virtual_size) != XXEMUL_STATUS_OK)
                    return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case LX_PAGE_EXEPACK2:
                data = lx_range(source, image->data_pages_offset + stored_offset, stored_size);
                if (!image->data_pages_offset || !stored_size || !data ||
                    lx_load_exepack2(data, stored_size, target + virtual_offset, virtual_size) != XXEMUL_STATUS_OK)
                    return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            default:
                return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        }
    }
    return XXEMUL_STATUS_OK;
}

static bool lx_string(const uint8_t *bytes, const uint8_t *end, char string[256])
{
    size_t length;
    if (bytes >= end) return false;
    length = *bytes++;
    if (!length || length > (size_t)(end - bytes) || memchr(bytes, 0, length)) return false;
    memcpy(string, bytes, length);
    string[length] = '\0';
    return true;
}

static xxemul_status lx_fixup_target(const lx_fixups *fixups, xxemul *emulator, const uint8_t **cursor,
                                    const uint8_t *end, uint32_t flags, uint32_t *target)
{
    const xx_lx *image = fixups->input->image;
    unsigned kind = flags & 3u;
    unsigned width = (flags & LX_TARGET_WIDE) ? 4u : 2u;
    uint32_t index, value;
    char module[256], name[256];
    const char *procedure = NULL;
    uint16_t ordinal = 0;

    if (!lx_take(cursor, end, (flags & LX_OBJECT_WIDE) ? 2u : 1u, &index) || !index) return XXEMUL_STATUS_INVALID_IMAGE;
    if (kind == 3u) return XXEMUL_STATUS_UNSUPPORTED_IMAGE; /* Local entry-table ordinal. */
    if (kind == 1u && (flags & LX_ORDINAL_NARROW)) width = 1u;
    if (!lx_take(cursor, end, width, &value)) return XXEMUL_STATUS_INVALID_IMAGE;

    if (kind == 0u) {
        const xx_linear_object *object;
        if (index > image->object_count) return XXEMUL_STATUS_INVALID_IMAGE;
        object = &image->objects[index - 1u];
        if (value > object->virtual_size) return XXEMUL_STATUS_INVALID_IMAGE;
        *target = object->base_address + value;
        return XXEMUL_STATUS_OK;
    }
    if (index > image->import_module_count || !lx_string(fixups->modules[index - 1u], fixups->procedures, module))
        return XXEMUL_STATUS_INVALID_IMAGE;
    if (kind == 1u) {
        if (!value || value > UINT16_MAX) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        ordinal = (uint16_t)value;
    } else {
        if (value >= fixups->procedures_size ||
            !lx_string(fixups->procedures + value, fixups->procedures + fixups->procedures_size, name)) return XXEMUL_STATUS_INVALID_IMAGE;
        procedure = name;
    }
    return xxemul_os2_import(emulator, module, procedure, ordinal, target);
}

static xxemul_status lx_apply_chain(uint8_t *object, const xx_linear_object *layout, size_t page_offset, uint32_t offset, uint32_t target)
{
    uint8_t visited[LX_PAGE_SIZE / 8u] = {0};
    bool first = true;
    uint32_t target_base = target;
    for (;;) {
        uint32_t chain, next;
        size_t source = page_offset + offset;
        if (offset > LX_PAGE_SIZE - 4u || source > layout->virtual_size || layout->virtual_size - source < 4u)
            return XXEMUL_STATUS_INVALID_IMAGE;
        for (uint32_t byte = offset; byte < offset + 4u; ++byte) {
            unsigned mask = 1u << (byte & 7u);
            if (visited[byte >> 3u] & mask) return XXEMUL_STATUS_INVALID_IMAGE;
            visited[byte >> 3u] |= (uint8_t)mask;
        }
        chain = lx_read(object + source, 4);
        if (first) {
            target_base -= chain & UINT32_C(0xfffff);
            first = false;
        }
        lx_write(object + source, 4, target_base + (chain & UINT32_C(0xfffff)));
        next = chain >> 20;
        if (next == 0xfffu) return XXEMUL_STATUS_OK;
        offset = next;
    }
}

static xxemul_status lx_apply_page_fixups(const lx_fixups *fixups, xxemul *emulator, const xx_linear_object *object,
                                          size_t page_offset, const uint8_t *cursor, const uint8_t *end)
{
    uint8_t *mapped = emulator->region_data + (object->base_address - emulator->region_address);
    while (cursor != end) {
        uint32_t source_type, flags, source_offset = 0, target, count = 1;
        unsigned width;
        xxemul_status status;
        if (!lx_take(&cursor, end, 1, &source_type) || !lx_take(&cursor, end, 1, &flags)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (source_type & ~(0x0fu | LX_SOURCE_ALIAS | LX_SOURCE_LIST)) return XXEMUL_STATUS_INVALID_IMAGE;
        switch (source_type & 15u) {
            case 0: width = 1; break;
            case 2:
            case 3:
            case 6: return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
            case 5: width = 2; break;
            case 7:
            case 8: width = 4; break;
            default: return XXEMUL_STATUS_INVALID_IMAGE;
        }
        if (source_type & LX_SOURCE_ALIAS) return XXEMUL_STATUS_INVALID_IMAGE; /* Alias requires a selector or far pointer. */
        if (source_type & LX_SOURCE_LIST) {
            if (!lx_take(&cursor, end, 1, &count) || !count) return XXEMUL_STATUS_INVALID_IMAGE;
        } else if (!lx_take(&cursor, end, 2, &source_offset)) {
            return XXEMUL_STATUS_INVALID_IMAGE;
        }
        status = lx_fixup_target(fixups, emulator, &cursor, end, flags, &target);
        if (status != XXEMUL_STATUS_OK) return status;
        if (flags & LX_TARGET_ADDITIVE) {
            uint32_t addend;
            if (!lx_take(&cursor, end, (flags & LX_ADDITIVE_WIDE) ? 4u : 2u, &addend)) return XXEMUL_STATUS_INVALID_IMAGE;
            target += addend;
        }
        if (flags & LX_TARGET_CHAIN) {
            if (source_type != 7u || (flags & 3u) != 0u) return XXEMUL_STATUS_INVALID_IMAGE;
            status = lx_apply_chain(mapped, object, page_offset, source_offset, target);
            if (status != XXEMUL_STATUS_OK) return status;
            continue;
        }
        for (uint32_t index = 0; index < count; ++index) {
            int64_t offset;
            int32_t in_page;
            uint32_t value = target;
            if ((source_type & LX_SOURCE_LIST) && !lx_take(&cursor, end, 2, &source_offset)) return XXEMUL_STATUS_INVALID_IMAGE;
            in_page = (int16_t)source_offset;
            offset = (int64_t)page_offset + in_page;
            if (in_page >= LX_PAGE_SIZE || in_page <= -(int32_t)width || offset < 0 ||
                (uint64_t)offset > object->virtual_size || width > object->virtual_size - (size_t)offset) return XXEMUL_STATUS_INVALID_IMAGE;
            if ((source_type & 15u) == 8u) value -= object->base_address + (uint32_t)offset + width;
            lx_write(mapped + (size_t)offset, width, value);
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status lx_apply_fixups(const lx_input *input, xxemul *emulator)
{
    const xx_lx *image = input->image;
    uint64_t start = (uint64_t)image->linear_offset + image->fixup_page_table_offset;
    uint64_t pages_size = ((uint64_t)image->module_page_count + 1u) * 4u;
    const uint8_t *pages, *records, *modules, *procedures;
    uint32_t records_size;
    lx_fixups fixups = {input, NULL, NULL, 0};
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;

    if (!image->fixup_size) return image->import_module_count ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_OK;
    if (!image->fixup_page_table_offset || !image->fixup_record_table_offset ||
        !image->import_module_table_offset || !image->import_procedure_table_offset ||
        image->import_module_count > UINT16_MAX ||
        image->fixup_record_table_offset < (uint64_t)image->fixup_page_table_offset + pages_size ||
        image->import_module_table_offset < image->fixup_record_table_offset ||
        image->import_procedure_table_offset < image->import_module_table_offset ||
        image->import_procedure_table_offset > (uint64_t)image->fixup_page_table_offset + image->fixup_size ||
        !(pages = lx_range(input, start, image->fixup_size))) return XXEMUL_STATUS_INVALID_IMAGE;

    records = pages + (image->fixup_record_table_offset - image->fixup_page_table_offset);
    modules = pages + (image->import_module_table_offset - image->fixup_page_table_offset);
    procedures = pages + (image->import_procedure_table_offset - image->fixup_page_table_offset);
    records_size = lx_read(pages + pages_size - 4u, 4);
    if (records_size > (size_t)(modules - records)) return XXEMUL_STATUS_INVALID_IMAGE;
    for (uint32_t i = 0; i < image->module_page_count; ++i) {
        if (lx_read(pages + (size_t)i * 4u, 4) > lx_read(pages + ((size_t)i + 1u) * 4u, 4)) return XXEMUL_STATUS_INVALID_IMAGE;
    }

    fixups.procedures = procedures;
    fixups.procedures_size = (size_t)(pages + image->fixup_size - procedures);
    if (image->import_module_count) {
        fixups.modules = xx_mem_calloc(image->import_module_count, sizeof(*fixups.modules));
        if (!fixups.modules) return XXEMUL_STATUS_OUT_OF_MEMORY;
        for (uint32_t i = 0; i < image->import_module_count; ++i) {
            char name[256];
            if (!lx_string(modules, procedures, name)) goto done;
            fixups.modules[i] = modules;
            modules += *modules + 1u;
        }
    }

    status = XXEMUL_STATUS_OK;
    for (uint32_t i = 0; i < image->object_count && status == XXEMUL_STATUS_OK; ++i) {
        const xx_linear_object *object = &image->objects[i];
        for (uint32_t page = 0; page < object->page_count && status == XXEMUL_STATUS_OK; ++page) {
            size_t index = (size_t)(object->first_page - 1u + page) * 4u;
            status = lx_apply_page_fixups(&fixups, emulator, object, (size_t)page * LX_PAGE_SIZE,
                                          records + lx_read(pages + index, 4), records + lx_read(pages + index + 4u, 4));
        }
    }

done:
    xx_mem_free(fixups.modules);
    return status;
}

xxemul *xxemul_load_os2_lx(const uint8_t *bytes, size_t size, xx_io_device *io, xxemul_status *status)
{
    xx_lx image;
    lx_input input = {bytes, size, &image};
    xxemul *emulator = NULL;
    uint32_t header_offset = 0;
    const uint8_t *header, *objects;
    const xx_linear_object *entry, *stack;
    uint32_t base = UINT32_MAX;
    uint64_t end = 0, arena, page_map_end, mapped_pages = 0;

    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (size >= 0x40u && bytes[0] == 'M' && bytes[1] == 'Z') header_offset = lx_read(bytes + 0x3c, 4);
    header = lx_range(&input, header_offset, LX_HEADER_SIZE);
    if (!header || lx_read(header, 2) != XX_LX_SIGNATURE || header[2] || header[3] || lx_read(header + 4u, 4)) return NULL;
    if (lx_read(header + 8u, 2) < 2u || lx_read(header + 8u, 2) > 4u || lx_read(header + 0xau, 2) != 1u ||
        (lx_read(header + 0x10u, 4) & (LX_MODULE_TYPE | LX_MODULE_NOLOAD)) || lx_read(header + 0x28u, 4) != LX_PAGE_SIZE) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    if (!lx_read(header + 0x44u, 4) || lx_read(header + 0x44u, 4) > LX_MAX_OBJECTS ||
        lx_read(header + 0x14u, 4) > LX_REGION_LIMIT / LX_PAGE_SIZE) return NULL;

    xx_lx_init(&image, io, 0);
    if (!xx_lx_handle_base_info(&image.format, NULL) || !image.start_object || image.start_object > image.object_count ||
        !image.stack_object || image.stack_object > image.object_count) goto done;

    objects = lx_range(&input, (uint64_t)header_offset + image.object_table_offset, (uint64_t)image.object_count * LX_OBJECT_SIZE);
    page_map_end = (uint64_t)image.object_page_map_offset + (uint64_t)image.module_page_count * 8u;
    if (!objects || image.object_table_offset < LX_HEADER_SIZE ||
        image.object_page_map_offset < (uint64_t)image.object_table_offset + (uint64_t)image.object_count * LX_OBJECT_SIZE ||
        (image.fixup_size && image.fixup_page_table_offset < page_map_end) ||
        (image.data_pages_offset && image.data_pages_offset < header_offset + page_map_end)) goto done;

    for (uint32_t i = 0; i < image.object_count; ++i) {
        const xx_linear_object *object = &image.objects[i];
        uint64_t object_end = (uint64_t)object->base_address + object->virtual_size;
        uint32_t page_count = lx_read(objects + (size_t)i * LX_OBJECT_SIZE + 16u, 4);
        if (page_count != object->page_count ||
            (uint64_t)page_count * LX_PAGE_SIZE > (uint64_t)object->virtual_size + (LX_PAGE_SIZE - 1u)) goto done;
        mapped_pages += page_count;
        if (!object->virtual_size) continue;
        if (!lx_resource_needs_address(object)) {
            if (object->base_address < base) base = object->base_address;
            if (object_end > end) end = object_end;
        }
        for (uint32_t previous = 0; previous < i; ++previous) {
            const xx_linear_object *other = &image.objects[previous];
            if (!lx_resource_needs_address(object) && !lx_resource_needs_address(other) &&
                other->virtual_size && object_end > other->base_address &&
                (uint64_t)other->base_address + other->virtual_size > object->base_address) goto done;
            if (page_count && other->page_count && (uint64_t)object->first_page + page_count > other->first_page &&
                (uint64_t)other->first_page + other->page_count > object->first_page) goto done;
        }
    }
    if (mapped_pages != image.module_page_count) goto done;

    for (uint32_t i = 0; i < image.object_count; ++i) {
        xx_linear_object *object = &image.objects[i];
        if (object->virtual_size && lx_resource_needs_address(object)) {
            uint64_t address = (end + LX_PAGE_SIZE - 1u) & ~(uint64_t)(LX_PAGE_SIZE - 1u);
            if (address > UINT32_MAX) goto done;
            object->base_address = (uint32_t)address;
            end = address + object->virtual_size;
        }
    }

    entry = &image.objects[image.start_object - 1u];
    stack = &image.objects[image.stack_object - 1u];
    if ((entry->flags & LX_OBJECT_RESOURCE) || !(entry->flags & LX_OBJECT_EXECUTE) || image.entry_offset >= entry->virtual_size ||
        (stack->flags & LX_OBJECT_RESOURCE) || !(stack->flags & LX_OBJECT_WRITE) || image.stack_offset > stack->virtual_size ||
        (image.stack_offset ? image.stack_offset : stack->virtual_size) < 20u) goto done;
    if (!(entry->flags & LX_OBJECT_BIG)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
        goto done;
    }
    arena = (end + LX_PAGE_SIZE - 1u) & ~(uint64_t)(LX_PAGE_SIZE - 1u);
    if (arena + LX_ARENA_SIZE > UINT32_MAX || arena + LX_ARENA_SIZE - base > LX_REGION_LIMIT) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        goto done;
    }
    emulator = xxemul_create_empty(XXEMUL_ARCH_X86, XXEMUL_MODE_X86_32, base, (size_t)(arena + LX_ARENA_SIZE - base), status);
    if (!emulator) goto done;
    emulator->x86.ip = entry->base_address + image.entry_offset;
    emulator->x86.flags = 2u;
    emulator->x86.gpr[XXEMUL_X86_RSP] = stack->base_address + (image.stack_offset ? image.stack_offset : stack->virtual_size);

    for (uint32_t i = 0; i < image.object_count; ++i) {
        const xx_linear_object *object = &image.objects[i];
        if (!object->page_count) continue;
        *status = lx_load_pages(&input, object, emulator->region_data + (object->base_address - base), lx_read(header + 0x4cu, 4));
        if (*status != XXEMUL_STATUS_OK) goto done;
    }
    *status = xxemul_os2_attach(emulator, (uint32_t)arena, stack->base_address);
    if (*status == XXEMUL_STATUS_OK) xxemul_os2_set_module_flags(emulator, image.module_flags);
    if (*status == XXEMUL_STATUS_OK) *status = lx_apply_fixups(&input, emulator);

done:
    xx_lx_destroy(&image);
    if (*status != XXEMUL_STATUS_OK) {
        xxemul_destroy(emulator);
        emulator = NULL;
    }
    return emulator;
}
