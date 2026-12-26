/* SPDX-License-Identifier: MIT */

#include "xxemul_internal.h"
#include <xxemul/xxemul_legacy.h>
#include "xxemul_os2.h"
#include "xxemul_os2_lx_module.h"

#include <xxfclib/formats/executable/lx/xx_lx.h>

#include <string.h>

/* Field layouts follow IBM OS/2 LX revision 10, sections 3.2 and 3.4–3.18. */
enum {
    LX_HEADER_SIZE = 0xc4,
    LX_OBJECT_SIZE = 24,
    LX_PAGE_SIZE = 4096,
    LX_ARENA_SIZE = 64 * 1024 * 1024,
    LX_GDT_SIZE = 65536,
    LX_LDT_SIZE = 65536,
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
    uint32_t gdt;
    bool segmented;
    xxemul_os2_lx_module_image *module_image;
    xxemul_os2_lx_resolver resolve;
    void *resolve_context;
    const uint32_t *module_slots, *alias_slots;
} lx_fixups;

typedef struct lx_target {
    uint32_t linear, object, offset, entry_type;
    bool tib_selector;
} lx_target;

static bool lx_is_doscalls(const char *name)
{
    static const char expected[] = "DOSCALLS";
    for (size_t i = 0; i < sizeof(expected) - 1u; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!c) return false;
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - 'a' + 'A');
        if (c != (unsigned char)expected[i]) return false;
    }
    return name[sizeof(expected) - 1u] == '\0';
}

/* Slots 3/4 and 673 match the 32-bit process selectors installed at startup. */
static uint32_t lx_object_slot(const xx_lx *image, uint32_t object, bool alias)
{
    uint32_t slot = 16u + object - 1u + (alias ? image->object_count : 0u);
    return slot >= 673u ? slot + 1u : slot;
}

static void lx_descriptor(uint8_t *d, uint32_t base, uint32_t limit, uint8_t access, bool big)
{
    uint8_t flags = big ? 0x40u : 0u;
    if (limit > 0xfffffu) { limit >>= 12u; flags |= 0x80u; }
    d[0] = (uint8_t)limit; d[1] = (uint8_t)(limit >> 8u);
    d[2] = (uint8_t)base; d[3] = (uint8_t)(base >> 8u); d[4] = (uint8_t)(base >> 16u);
    d[5] = access; d[6] = flags | (uint8_t)((limit >> 16u) & 15u); d[7] = (uint8_t)(base >> 24u);
}

static xxemul_status lx_enable_segmented(lx_fixups *fixups, xxemul *emulator)
{
    const xx_lx *image = fixups->input->image;
    uint8_t *gdt = emulator->region_data + (fixups->gdt - emulator->region_address);
    uint8_t *ldt = gdt + LX_GDT_SIZE;
    uint8_t tile_type[LX_LDT_SIZE / 8u] = {0};
    if (fixups->segmented) return XXEMUL_STATUS_OK;
    if (lx_object_slot(image, image->object_count, true) >= LX_GDT_SIZE / 8u) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    /* A tiled selector has one descriptor for an entire 64 KiB window.
     * Mixed code and data objects in the same window cannot be represented
     * by one descriptor and must not silently acquire the wrong access. */
    for (uint32_t i = 0; i < image->object_count; ++i) {
        const xx_linear_object *obj = &image->objects[i];
        uint64_t end = (uint64_t)obj->base_address + obj->virtual_size;
        uint32_t first, last;
        uint8_t type = (obj->flags & LX_OBJECT_EXECUTE) ? 1u : 2u;
        if (!obj->virtual_size || obj->base_address >= 0x20000000u) continue;
        if (end > 0x20000000u) end = 0x20000000u;
        first = obj->base_address >> 16u;
        last = (uint32_t)((end - 1u) >> 16u);
        for (uint32_t slot = first; slot <= last; ++slot) {
            if (tile_type[slot] && tile_type[slot] != type) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
            tile_type[slot] = type;
        }
    }
    memset(gdt, 0, LX_GDT_SIZE);
    /* OS/2's 16:16 tiled aliases address the first 512 MiB in 64 KiB
     * windows. LDT slots are distinct from the per-object GDT selectors. */
    for (uint32_t slot = 0; slot < LX_LDT_SIZE / 8u; ++slot)
        lx_descriptor(ldt + slot * 8u, slot << 16u, 0xffffu, tile_type[slot] == 1u ? 0xfbu : 0xf3u, false);
    lx_descriptor(gdt + 3u * 8u, 0u, UINT32_MAX, 0xfbu, true);
    lx_descriptor(gdt + 4u * 8u, 0u, UINT32_MAX, 0xf3u, true);
    /* Some OS/2 programs use the conventional flat 32-bit code selector
     * directly when returning from 16-bit code. */
    lx_descriptor(gdt + 11u * 8u, 0u, UINT32_MAX, 0xfbu, true);
    /* A 16-bit import selector covers the OS/2 thunk area. The runtime must
     * diagnose these calls until their far-call ABIs are implemented. */
    lx_descriptor(gdt + 5u * 8u, fixups->gdt + LX_GDT_SIZE + LX_LDT_SIZE, 0xffffu, 0xfbu, false);
    lx_descriptor(gdt + 6u * 8u, fixups->gdt + LX_GDT_SIZE, LX_LDT_SIZE - 1u, 0x82u, false);
    lx_descriptor(gdt + 673u * 8u, xxemul_os2_tib(emulator->os2), 0xfffu, 0xf3u, true);
    for (uint32_t i = 1u; i <= image->object_count; ++i) {
        const xx_linear_object *obj = &image->objects[i - 1u];
        uint32_t limit = obj->virtual_size ? obj->virtual_size - 1u : 0u;
        uint8_t access = (obj->flags & LX_OBJECT_EXECUTE) ? 0xfbu : 0xf3u;
        lx_descriptor(gdt + lx_object_slot(image, i, false) * 8u, obj->base_address, limit, access, (obj->flags & LX_OBJECT_BIG) != 0u);
        lx_descriptor(gdt + lx_object_slot(image, i, true) * 8u, obj->base_address, limit > 0xffffu ? 0xffffu : limit, access, false);
    }
    emulator->dos_gdtr_base = fixups->gdt;
    emulator->dos_gdtr_limit = LX_GDT_SIZE - 1u;
    emulator->dos_ldtr_selector = 6u << 3u;
    emulator->dos_ldtr_base = fixups->gdt + LX_GDT_SIZE;
    emulator->dos_ldtr_limit = LX_LDT_SIZE - 1u;
    emulator->dos_cr0 = 0x11u;
    emulator->x86_segmented = 1;
    if (xxemul_x86_load_segment(emulator, XXEMUL_X86_CS, 0x1bu) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_SS, 0x23u) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_DS, 0x23u) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_ES, 0x23u) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_FS, 0x150bu) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_GS, 0u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_INVALID_IMAGE;
    fixups->segmented = true;
    return XXEMUL_STATUS_OK;
}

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

static xxemul_status lx_load_iterated(const uint8_t *data, size_t size, uint8_t *page, size_t remaining, size_t required)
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
    if (used < required) return XXEMUL_STATUS_INVALID_IMAGE;
    if (page) memcpy(page, expanded, remaining);
    return XXEMUL_STATUS_OK;
}

/* OS/2 LX EXEPACK:2 is a page-local byte-aligned LZ stream. See Wynn and Wu,
 * The Effect of Compression on Performance in a Demand Paging System,
 * section 3.2, and https://github.com/lightelf76/OS2BITS/blob/master/lxunpack.h
 * for the unbiased long-match length and two-byte terminator used in files.
 * The caller zeroes any part of the virtual page not emitted. */
static xxemul_status lx_load_exepack2(const uint8_t *data, size_t size, uint8_t *page, size_t remaining, size_t required)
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
                        if (output < required) return XXEMUL_STATUS_INVALID_IMAGE;
                        if (page) memcpy(page, expanded, remaining);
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

static int lx_packed_entry(const void *data, size_t size, unsigned page_type, unsigned page_offset)
{
    if (!data || !size || size > UINT16_MAX || page_offset >= LX_PAGE_SIZE) return 0;
    if (page_type == LX_PAGE_ITERATED)
        return lx_load_iterated(data, size, NULL, 0, page_offset + 1u) == XXEMUL_STATUS_OK;
    if (page_type == LX_PAGE_EXEPACK2)
        return lx_load_exepack2(data, size, NULL, 0, page_offset + 1u) == XXEMUL_STATUS_OK;
    return 0;
}

static xxemul_status lx_load_pages(const lx_input *source, const xx_linear_object *object, uint8_t *target, uint32_t iterated_offset, bool startup)
{
    const xx_lx *image = source->image;
    for (uint32_t page_index = 0; page_index < object->page_count; ++page_index) {
        const xx_linear_page *page = &image->pages[object->first_page - 1u + page_index];
        size_t virtual_offset = (size_t)page_index * LX_PAGE_SIZE;
        size_t virtual_size = object->virtual_size - virtual_offset;
        size_t stored_size = page->data_size;
        /* The entry instruction must begin in decoded data, before zero padding. */
        size_t required = startup && page_index == image->entry_offset / LX_PAGE_SIZE ?
                          image->entry_offset % LX_PAGE_SIZE + 1u : 0u;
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
                if (lx_load_iterated(data, stored_size, target + virtual_offset, virtual_size, required) != XXEMUL_STATUS_OK)
                    return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case LX_PAGE_EXEPACK2:
                data = lx_range(source, image->data_pages_offset + stored_offset, stored_size);
                if (!image->data_pages_offset || !stored_size || !data ||
                    lx_load_exepack2(data, stored_size, target + virtual_offset, virtual_size, required) != XXEMUL_STATUS_OK)
                    return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            default:
                return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        }
    }
    return XXEMUL_STATUS_OK;
}

void xxemul_os2_lx_free_module_image(xxemul_os2_lx_module_image *module)
{
    if (!module) return;
    for (uint32_t i = 0; i < module->object_count; ++i) xx_mem_free(module->objects[i].data);
    xx_mem_free(module->objects);
    memset(module, 0, sizeof(*module));
}

/* Prepare an LX DLL's pages independently of process mapping.  In
 * particular these bytes must never be executed until relocation, imports,
 * selector installation and module initialization have all succeeded. */
xxemul_status xxemul_os2_lx_materialize_module(const uint8_t *bytes, size_t size,
                                                xxemul_os2_lx_module_image *result)
{
    xxemul_os2_lx_module_image module = {0};
    xx_lx image;
    lx_input input = {bytes, size, &image};
    xx_io_device *io;
    const uint8_t *header, *objects;
    uint32_t header_offset = 0;
    uint64_t page_map_end, mapped_pages = 0, total = 0;
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    if (!bytes || !result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(result, 0, sizeof(*result));
    if (size >= 0x40u && bytes[0] == 'M' && bytes[1] == 'Z') header_offset = lx_read(bytes + 0x3cu, 4u);
    header = lx_range(&input, header_offset, LX_HEADER_SIZE);
    if (!header || lx_read(header, 2u) != XX_LX_SIGNATURE || header[2] || header[3] ||
        lx_read(header + 4u, 4u) || lx_read(header + 8u, 2u) < 2u || lx_read(header + 8u, 2u) > 4u ||
        lx_read(header + 0xau, 2u) != 1u || lx_read(header + 0x28u, 4u) != LX_PAGE_SIZE)
        return XXEMUL_STATUS_INVALID_IMAGE;
    if ((lx_read(header + 0x10u, 4u) & LX_MODULE_TYPE) != 0x8000u ||
        (lx_read(header + 0x10u, 4u) & LX_MODULE_NOLOAD)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (!lx_read(header + 0x44u, 4u) || lx_read(header + 0x44u, 4u) > LX_MAX_OBJECTS ||
        lx_read(header + 0x14u, 4u) > LX_REGION_LIMIT / LX_PAGE_SIZE) return XXEMUL_STATUS_INVALID_IMAGE;
    io = xx_io_mem_open_ro(bytes, size);
    if (!io) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xx_lx_init(&image, io, 0);
    if (!xx_lx_handle_base_info(&image.format, NULL) || image.start_object > image.object_count) goto done;
    objects = lx_range(&input, (uint64_t)header_offset + image.object_table_offset,
                       (uint64_t)image.object_count * LX_OBJECT_SIZE);
    page_map_end = (uint64_t)image.object_page_map_offset + (uint64_t)image.module_page_count * 8u;
    if (!objects || image.object_table_offset < LX_HEADER_SIZE ||
        image.object_page_map_offset < (uint64_t)image.object_table_offset + (uint64_t)image.object_count * LX_OBJECT_SIZE ||
        !lx_range(&input, (uint64_t)header_offset + image.object_page_map_offset, (uint64_t)image.module_page_count * 8u) ||
        (image.fixup_size && image.fixup_page_table_offset < page_map_end) ||
        (image.data_pages_offset && image.data_pages_offset < header_offset + page_map_end)) goto done;
    if (image.start_object) {
        const xx_linear_object *entry = &image.objects[image.start_object - 1u];
        if (!(entry->flags & LX_OBJECT_EXECUTE) || image.entry_offset >= entry->virtual_size) goto done;
    }
    module.objects = xx_mem_calloc(image.object_count, sizeof(*module.objects));
    if (!module.objects) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
    module.object_count = image.object_count;
    module.start_object = image.start_object;
    module.entry_offset = image.entry_offset;
    module.module_flags = image.module_flags;
    for (uint32_t i = 0; i < image.object_count; ++i) {
        const xx_linear_object *object = &image.objects[i];
        xxemul_os2_lx_module_object *out = &module.objects[i];
        uint32_t count = lx_read(objects + (size_t)i * LX_OBJECT_SIZE + 16u, 4u);
        status = XXEMUL_STATUS_INVALID_IMAGE;
        if (count != object->page_count || (count && !object->first_page) ||
            (uint64_t)object->first_page + count > (uint64_t)image.module_page_count + 1u ||
            (uint64_t)count * LX_PAGE_SIZE > (uint64_t)object->virtual_size + (LX_PAGE_SIZE - 1u)) goto done;
        for (uint32_t j = 0; j < i; ++j) {
            const xx_linear_object *other = &image.objects[j];
            if (count && other->page_count && (uint64_t)object->first_page + count > other->first_page &&
                (uint64_t)other->first_page + other->page_count > object->first_page) goto done;
        }
        mapped_pages += count;
        total += object->virtual_size;
        if (total > LX_ARENA_SIZE) { status = XXEMUL_STATUS_UNSUPPORTED_IMAGE; goto done; }
        out->size = object->virtual_size;
        out->preferred_base = object->base_address;
        out->flags = object->flags;
        if (!out->size) continue;
        out->data = xx_mem_calloc(1u, out->size);
        if (!out->data) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
        if (count) {
            status = lx_load_pages(&input, object, out->data, lx_read(header + 0x4cu, 4u), false);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
    }
    if (mapped_pages != image.module_page_count) { status = XXEMUL_STATUS_INVALID_IMAGE; goto done; }
    *result = module;
    memset(&module, 0, sizeof(module));
    status = XXEMUL_STATUS_OK;
done:
    xxemul_os2_lx_free_module_image(&module);
    xx_lx_destroy(&image);
    xx_io_close(io);
    return status;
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

/* Resolve an ordinal within the resident LX entry table. Only ordinary
 * 16-bit and 32-bit entries have local object/offset targets; call gates,
 * forwarders, and parameter typing require facilities not modeled here. */
static xxemul_status lx_local_entry(const lx_input *input, uint32_t ordinal, lx_target *target, bool *found)
{
    const xx_lx *image = input->image;
    uint64_t limit = (uint64_t)image->object_table_offset + image->loader_size;
    uint32_t current = 1u;
    const uint8_t *cursor, *end;
    *found = false;
    if (!ordinal || !image->entry_table_offset || image->entry_table_offset < image->object_table_offset ||
        limit <= image->entry_table_offset) return XXEMUL_STATUS_INVALID_IMAGE;
    if (image->fixup_page_table_offset && image->fixup_page_table_offset < limit) limit = image->fixup_page_table_offset;
    if (limit <= image->entry_table_offset) return XXEMUL_STATUS_INVALID_IMAGE;
    cursor = lx_range(input, (uint64_t)image->linear_offset + image->entry_table_offset,
                      limit - image->entry_table_offset);
    if (!cursor) return XXEMUL_STATUS_INVALID_IMAGE;
    end = cursor + (size_t)(limit - image->entry_table_offset);
    while (cursor < end) {
        uint32_t count, type, object = 0;
        unsigned width;
        if (!lx_take(&cursor, end, 1u, &count)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (!count) return XXEMUL_STATUS_OK;
        if (!lx_take(&cursor, end, 1u, &type)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (count > UINT32_MAX - current) return XXEMUL_STATUS_INVALID_IMAGE;
        if (type & 0x80u) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        if (type == 0u) {
            if (ordinal >= current && ordinal - current < count) return XXEMUL_STATUS_OK;
            current += count;
            continue;
        }
        if (type == 1u) width = 2u;
        else if (type == 3u) width = 4u;
        else return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        if (!lx_take(&cursor, end, 2u, &object) || object > image->object_count) return XXEMUL_STATUS_INVALID_IMAGE;
        if (!object) return XXEMUL_STATUS_UNSUPPORTED_IMAGE; /* Absolute entries do not name an object. */
        for (uint32_t i = 0; i < count; ++i, ++current) {
            uint32_t flags, offset;
            const xx_linear_object *item;
            if (!lx_take(&cursor, end, 1u, &flags) || !lx_take(&cursor, end, width, &offset))
                return XXEMUL_STATUS_INVALID_IMAGE;
            (void)flags;
            if (current != ordinal) continue;
            item = &image->objects[object - 1u];
            if (offset >= item->virtual_size || (uint64_t)item->base_address + offset > UINT32_MAX)
                return XXEMUL_STATUS_INVALID_IMAGE;
            target->linear = item->base_address + offset;
            target->object = object;
            target->offset = offset;
            target->entry_type = type;
            *found = true;
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_INVALID_IMAGE;
}

static xxemul_status lx_export_name(const lx_input *input, uint64_t address, uint64_t size,
                                    const char *name, uint32_t *ordinal)
{
    const uint8_t *cursor = lx_range(input, address, size), *end;
    size_t wanted = strlen(name);
    if (!cursor || !wanted || wanted > 255u) return XXEMUL_STATUS_INVALID_IMAGE;
    end = cursor + (size_t)size;
    while (cursor < end) {
        uint32_t length, value;
        if (!lx_take(&cursor, end, 1u, &length)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (!length) return XXEMUL_STATUS_OK;
        if (length > (size_t)(end - cursor) || (size_t)(end - cursor) - length < 2u)
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (length == wanted && memcmp(cursor, name, wanted) == 0) {
            cursor += length;
            if (!lx_take(&cursor, end, 2u, &value)) return XXEMUL_STATUS_INVALID_IMAGE;
            if (value) { *ordinal = value; return XXEMUL_STATUS_OK; }
            continue; /* Ordinal zero is the module name, not an export. */
        }
        cursor += length + 2u;
    }
    return XXEMUL_STATUS_INVALID_IMAGE;
}

xxemul_status xxemul_os2_lx_lookup_export(const uint8_t *bytes, size_t size, const char *name, uint32_t ordinal,
                                           xxemul_os2_lx_export *result, bool *found)
{
    xx_io_device *io;
    xx_lx image;
    lx_input input = {bytes, size, &image};
    lx_target entry = {0};
    uint32_t offset = 0, resident;
    uint64_t loader_end;
    const uint8_t *header;
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    bool entry_found = false;
    if (!bytes || !result || !found || (!!name == !!ordinal)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(result, 0, sizeof(*result));
    *found = false;
    if (size >= 0x40u && bytes[0] == 'M' && bytes[1] == 'Z') offset = lx_read(bytes + 0x3cu, 4u);
    header = lx_range(&input, offset, LX_HEADER_SIZE);
    if (!header || lx_read(header, 2u) != XX_LX_SIGNATURE || header[2] || header[3] || lx_read(header + 4u, 4u))
        return XXEMUL_STATUS_INVALID_IMAGE;
    io = xx_io_mem_open_ro(bytes, size);
    if (!io) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xx_lx_init(&image, io, 0);
    if (!xx_lx_handle_base_info(&image.format, NULL)) goto done;
    if (!image.entry_table_offset) { status = XXEMUL_STATUS_OK; goto done; }
    loader_end = (uint64_t)image.object_table_offset + image.loader_size;
    if (image.fixup_page_table_offset && image.fixup_page_table_offset < loader_end) loader_end = image.fixup_page_table_offset;
    resident = lx_read(header + 0x58u, 4u);
    if (name && resident) {
        if (resident < image.object_table_offset || resident >= image.entry_table_offset || image.entry_table_offset > loader_end) goto done;
        status = lx_export_name(&input, (uint64_t)image.linear_offset + resident,
                                image.entry_table_offset - resident, name, &ordinal);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    if (name && !ordinal && image.nonresident_name_table_size) {
        status = lx_export_name(&input, image.nonresident_name_table_offset, image.nonresident_name_table_size, name, &ordinal);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    if (!ordinal) { status = XXEMUL_STATUS_OK; goto done; }
    status = lx_local_entry(&input, ordinal, &entry, &entry_found);
    if (status == XXEMUL_STATUS_OK && entry_found) {
        result->ordinal = ordinal;
        result->object = entry.object;
        result->offset = entry.offset;
        result->offset_bits = entry.entry_type == 1u ? 16u : 32u;
        *found = true;
    }
done:
    xx_lx_destroy(&image);
    xx_io_close(io);
    return status;
}

static xxemul_status lx_fixup_target(const lx_fixups *fixups, xxemul *emulator, const uint8_t **cursor,
                                    const uint8_t *end, uint32_t flags, uint32_t source_type, lx_target *target)
{
    const xx_lx *image = fixups->input->image;
    unsigned kind = flags & 3u;
    unsigned width = (flags & LX_TARGET_WIDE) ? 4u : 2u;
    uint32_t index, value;
    char module[256], name[256];
    const char *procedure = NULL;
    uint16_t ordinal = 0;

    if (!lx_take(cursor, end, (flags & LX_OBJECT_WIDE) ? 2u : 1u, &index) || !index) return XXEMUL_STATUS_INVALID_IMAGE;
    if (kind == 3u) {
        bool found;
        xxemul_status status = lx_local_entry(fixups->input, index, target, &found);
        return status == XXEMUL_STATUS_OK && !found ? XXEMUL_STATUS_INVALID_IMAGE : status;
    }
    if (kind == 1u && (flags & LX_ORDINAL_NARROW)) width = 1u;
    value = 0;
    if (!(kind == 0u && (source_type & 15u) == 2u) && !lx_take(cursor, end, width, &value)) return XXEMUL_STATUS_INVALID_IMAGE;

    if (kind == 0u) {
        const xx_linear_object *object;
        if (index > image->object_count) return XXEMUL_STATUS_INVALID_IMAGE;
        object = &image->objects[index - 1u];
        if (value > object->virtual_size) return XXEMUL_STATUS_INVALID_IMAGE;
        target->linear = object->base_address + value;
        target->object = index;
        target->offset = value;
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
    target->object = 0;
    target->offset = 0;
    /* DOSCALLS ordinal 419 is the TIB selector data export, not code. */
    target->tib_selector = kind == 1u && ordinal == 419u && lx_is_doscalls(module);
    if (fixups->module_image && (source_type & 15u) == 5u && !target->tib_selector)
        return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    if (fixups->module_image) {
        if (!fixups->resolve) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return fixups->resolve(fixups->resolve_context, module, procedure, ordinal, (uint8_t)source_type, &target->linear);
    }
    return xxemul_os2_import(emulator, module, procedure, ordinal, &target->linear);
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

/* A relative relocation is treated as a callable import only when every
 * source points immediately after an E8/E9 opcode in an executable object. */
static bool lx_branch_sources(const uint8_t *mapped, const xx_linear_object *object, size_t page_offset,
                              uint32_t source_type, uint32_t flags, uint32_t source_offset, uint32_t count,
                              const uint8_t *cursor, const uint8_t *end)
{
    uint32_t ignored, kind = flags & 3u;
    unsigned width;
    if ((source_type & 15u) != 8u || !(object->flags & LX_OBJECT_EXECUTE)) return false;
    if (source_type & LX_SOURCE_LIST) {
        if (!lx_take(&cursor, end, (flags & LX_OBJECT_WIDE) ? 2u : 1u, &ignored)) return false;
        width = (flags & LX_TARGET_WIDE) ? 4u : 2u;
        if (kind == 1u && (flags & LX_ORDINAL_NARROW)) width = 1u;
        if (kind != 3u && !lx_take(&cursor, end, width, &ignored)) return false;
        if ((flags & LX_TARGET_ADDITIVE) && !lx_take(&cursor, end, (flags & LX_ADDITIVE_WIDE) ? 4u : 2u, &ignored)) return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        int64_t site;
        if ((source_type & LX_SOURCE_LIST) && !lx_take(&cursor, end, 2u, &source_offset)) return false;
        site = (int64_t)page_offset + (int16_t)source_offset;
        if (site <= 0 || (uint64_t)site >= object->virtual_size ||
            (mapped[site - 1] != 0xe8u && mapped[site - 1] != 0xe9u)) return false;
    }
    return true;
}

static xxemul_status lx_apply_page_fixups(lx_fixups *fixups, xxemul *emulator, const xx_linear_object *object,
                                          size_t page_offset, const uint8_t *cursor, const uint8_t *end)
{
    uint8_t *mapped = fixups->module_image
        ? fixups->module_image->objects[object - fixups->input->image->objects].data
        : emulator->region_data + (object->base_address - emulator->region_address);
    while (cursor != end) {
        uint32_t source_type, flags, source_offset = 0, count = 1;
        uint32_t import_thunk = 0;
        lx_target target = {0};
        unsigned width;
        xxemul_status status;
        if (!lx_take(&cursor, end, 1, &source_type) || !lx_take(&cursor, end, 1, &flags)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (source_type & ~(0x0fu | LX_SOURCE_ALIAS | LX_SOURCE_LIST)) return XXEMUL_STATUS_INVALID_IMAGE;
        switch (source_type & 15u) {
            case 0: width = 1; break;
            case 2: width = 2; break;
            case 3: width = 4; break;
            case 6: width = 6; break;
            case 5: width = 2; break;
            case 7:
            case 8: width = 4; break;
            default: return XXEMUL_STATUS_INVALID_IMAGE;
        }
        if ((source_type & LX_SOURCE_ALIAS) && (source_type & 15u) != 2u && (source_type & 15u) != 3u && (source_type & 15u) != 6u)
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (source_type & LX_SOURCE_LIST) {
            if (!lx_take(&cursor, end, 1, &count) || !count) return XXEMUL_STATUS_INVALID_IMAGE;
        } else if (!lx_take(&cursor, end, 2, &source_offset)) {
            return XXEMUL_STATUS_INVALID_IMAGE;
        }
        {
            uint32_t resolver_type = source_type;
            /* Bit 7 is internal metadata, never an LX source flag: an
             * E8/E9 immediate in executable bytes identifies a near branch. */
            if (lx_branch_sources(mapped, object, page_offset, source_type, flags, source_offset, count, cursor, end))
                resolver_type |= 0x80u;
            status = lx_fixup_target(fixups, emulator, &cursor, end, flags, resolver_type, &target);
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (!fixups->module_image && ((flags & 3u) == 1u || (flags & 3u) == 2u)) import_thunk = target.linear;
        /* Other 16-bit offsets depend on an associated selector base. The
         * verified DosTIB export is itself a 16-bit selector constant. */
        if (fixups->module_image && (source_type & 15u) == 5u && !target.tib_selector)
            return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
        if (flags & LX_TARGET_ADDITIVE) {
            uint32_t addend;
            if (!lx_take(&cursor, end, (flags & LX_ADDITIVE_WIDE) ? 4u : 2u, &addend)) return XXEMUL_STATUS_INVALID_IMAGE;
            if (UINT32_MAX - target.linear < addend || UINT32_MAX - target.offset < addend) return XXEMUL_STATUS_INVALID_IMAGE;
            target.linear += addend;
            target.offset += addend;
        }
        if (fixups->module_image && (source_type & 15u) == 5u && target.linear > UINT16_MAX)
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (flags & LX_TARGET_CHAIN) {
            if (source_type != 7u || (flags & 3u) != 0u) return XXEMUL_STATUS_INVALID_IMAGE;
            status = lx_apply_chain(mapped, object, page_offset, source_offset, target.linear);
            if (status != XXEMUL_STATUS_OK) return status;
            continue;
        }
        for (uint32_t index = 0; index < count; ++index) {
            int64_t offset;
            int32_t in_page;
            uint32_t value = target.linear;
            if ((source_type & LX_SOURCE_LIST) && !lx_take(&cursor, end, 2, &source_offset)) return XXEMUL_STATUS_INVALID_IMAGE;
            in_page = (int16_t)source_offset;
            offset = (int64_t)page_offset + in_page;
            if (in_page >= LX_PAGE_SIZE || in_page <= -(int32_t)width || offset < 0 ||
                (uint64_t)offset > object->virtual_size || width > object->virtual_size - (size_t)offset) return XXEMUL_STATUS_INVALID_IMAGE;
            if ((source_type & 15u) == 2u || (source_type & 15u) == 3u || (source_type & 15u) == 6u) {
                bool alias = (source_type & LX_SOURCE_ALIAS) != 0u;
                unsigned kind = source_type & 15u;
                uint32_t slot;
                if (fixups->module_image && (!fixups->module_slots || !fixups->alias_slots))
                    return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
                if (!target.object) {
                    uint32_t base = fixups->gdt + LX_GDT_SIZE + LX_LDT_SIZE;
                    /* Only verified 16:16 imports are mapped to diagnostic
                     * thunks; a 16:32 far call has a different frame. */
                    if (kind != 3u || !alias) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
                    if (target.linear < base || target.linear - base > 0xffffu) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
                    target.offset = target.linear - base;
                }
                if ((alias && target.offset > 0xffffu) || (kind == 3u && target.offset > 0xffffu))
                    return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
                if (fixups->module_image) {
                    slot = target.object ? (alias ? fixups->alias_slots[target.object - 1u] : fixups->module_slots[target.object - 1u]) : 5u;
                    if (!slot) return XXEMUL_STATUS_INVALID_IMAGE;
                } else {
                    status = lx_enable_segmented(fixups, emulator);
                    if (status != XXEMUL_STATUS_OK) return status;
                    slot = target.object ? lx_object_slot(fixups->input->image, target.object, alias) : 5u;
                }
                /* 32-bit OS/2 code runs with the flat CS selector. A far
                 * return from 16-bit code must restore that convention:
                 * near calls and saved return addresses are linear, not
                 * relative to the DLL object's preferred base. */
                if (kind == 6u && !alias && target.object &&
                    (fixups->input->image->objects[target.object - 1u].flags & (LX_OBJECT_BIG | LX_OBJECT_EXECUTE)) ==
                        (LX_OBJECT_BIG | LX_OBJECT_EXECUTE)) {
                    slot = 3u;
                    target.offset = target.linear;
                }
                if (kind != 2u) lx_write(mapped + (size_t)offset, kind == 3u ? 2u : 4u, target.offset);
                lx_write(mapped + (size_t)offset + (kind == 2u ? 0u : kind == 3u ? 2u : 4u), 2u, (slot << 3u) | 3u);
            } else {
                if ((source_type & 15u) == 8u) value -= object->base_address + (uint32_t)offset + width;
                lx_write(mapped + (size_t)offset, width, value);
                if (import_thunk && ((source_type & 15u) == 7u || (source_type & 15u) == 8u)) {
                    status = xxemul_os2_track_import_binding(emulator, import_thunk, object->base_address + (uint32_t)offset);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status lx_apply_fixups_to(const lx_input *input, xxemul *emulator, uint32_t gdt,
                                        xxemul_os2_lx_module_image *module_image,
                                        xxemul_os2_lx_resolver resolve, void *context,
                                        const uint32_t *module_slots, const uint32_t *alias_slots)
{
    const xx_lx *image = input->image;
    uint64_t start = (uint64_t)image->linear_offset + image->fixup_page_table_offset;
    uint64_t pages_size = ((uint64_t)image->module_page_count + 1u) * 4u;
    const uint8_t *pages, *records, *modules, *procedures;
    uint32_t records_size;
    lx_fixups fixups = {input, NULL, NULL, 0, gdt, false, module_image, resolve, context, module_slots, alias_slots};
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

static xxemul_status lx_apply_fixups(const lx_input *input, xxemul *emulator, uint32_t gdt)
{
    return lx_apply_fixups_to(input, emulator, gdt, NULL, NULL, NULL, NULL, NULL);
}

static xxemul_status lx_relocate_module(xxemul *emulator, const uint8_t *bytes, size_t size,
    xxemul_os2_lx_module_image *module, const uint32_t *addresses, size_t address_count,
    xxemul_os2_lx_resolver resolve, void *context)
{
    xxemul_os2_lx_module_image temporary = {0};
    xxemul_status status;
    xx_io_device *io;
    xx_lx image;
    lx_input input = {bytes, size, &image};
    uint8_t *gdt_copy = NULL, *ldt_copy = NULL;
    uint32_t *slots = NULL, *aliases = NULL, gdt = 0;
    if (!bytes || !module || !addresses || !module->objects || address_count != module->object_count)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = xxemul_os2_lx_materialize_module(bytes, size, &temporary);
    if (status != XXEMUL_STATUS_OK) return status;
    if (temporary.object_count != module->object_count) { status = XXEMUL_STATUS_INVALID_ARGUMENT; goto cleanup; }
    for (uint32_t i = 0; i < temporary.object_count; ++i) {
        xxemul_os2_lx_module_object *item = &temporary.objects[i];
        if (module->objects[i].size != item->size || module->objects[i].preferred_base != item->preferred_base ||
            module->objects[i].flags != item->flags || (item->size && !module->objects[i].data) ||
            (uint64_t)addresses[i] + item->size > UINT32_MAX) { status = XXEMUL_STATUS_INVALID_ARGUMENT; goto cleanup; }
        for (uint32_t j = 0; j < i; ++j) {
            if (item->size && temporary.objects[j].size &&
                (uint64_t)addresses[i] + item->size > addresses[j] &&
                (uint64_t)addresses[j] + temporary.objects[j].size > addresses[i]) {
                status = XXEMUL_STATUS_INVALID_ARGUMENT; goto cleanup;
            }
        }
    }
    if (emulator && emulator->x86_segmented) {
        uint32_t next = 16u;
        uint64_t base = emulator->dos_gdtr_base;
        if (emulator->dos_gdtr_limit < LX_GDT_SIZE - 1u || base < emulator->region_address ||
            base - emulator->region_address > emulator->region_size ||
            LX_GDT_SIZE > emulator->region_size - (size_t)(base - emulator->region_address)) {
            status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto cleanup;
        }
        gdt = (uint32_t)base;
        gdt_copy = xx_mem_alloc(LX_GDT_SIZE);
        ldt_copy = xx_mem_alloc(LX_LDT_SIZE);
        slots = xx_mem_calloc(temporary.object_count, sizeof(*slots));
        aliases = xx_mem_calloc(temporary.object_count, sizeof(*aliases));
        if (!gdt_copy || !ldt_copy || !slots || !aliases) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto cleanup; }
        memcpy(gdt_copy, emulator->region_data + (gdt - emulator->region_address), LX_GDT_SIZE);
        if (emulator->dos_ldtr_limit < LX_LDT_SIZE - 1u || emulator->dos_ldtr_base < emulator->region_address ||
            emulator->dos_ldtr_base - emulator->region_address > emulator->region_size ||
            LX_LDT_SIZE > emulator->region_size - (size_t)(emulator->dos_ldtr_base - emulator->region_address)) {
            status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto cleanup;
        }
        memcpy(ldt_copy, emulator->region_data + (emulator->dos_ldtr_base - emulator->region_address), LX_LDT_SIZE);
        for (uint32_t i = 0; i < temporary.object_count; ++i) {
            const xxemul_os2_lx_module_object *object = &temporary.objects[i];
            uint32_t limit = object->size ? object->size - 1u : 0u;
            uint8_t access = (object->flags & LX_OBJECT_EXECUTE) ? 0xfbu : 0xf3u;
            if (!object->size) continue;
            if (addresses[i] < 0x20000000u) {
                uint64_t end = (uint64_t)addresses[i] + object->size;
                uint32_t first = addresses[i] >> 16u, last = (uint32_t)(((end > 0x20000000u ? 0x20000000u : end) - 1u) >> 16u);
                for (uint32_t tile = first; tile <= last; ++tile) {
                    for (uint32_t j = 0; j < i; ++j) {
                        uint64_t other_end = (uint64_t)addresses[j] + temporary.objects[j].size;
                        if (temporary.objects[j].size && addresses[j] < ((uint64_t)tile + 1u) * 65536u &&
                            other_end > (uint64_t)tile * 65536u &&
                            !!(temporary.objects[j].flags & LX_OBJECT_EXECUTE) != !!(object->flags & LX_OBJECT_EXECUTE)) {
                            status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto cleanup;
                        }
                    }
                    if (!(object->flags & LX_OBJECT_EXECUTE) && ldt_copy[tile * 8u + 5u] == 0xfbu) {
                        status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto cleanup;
                    }
                    if (object->flags & LX_OBJECT_EXECUTE)
                        lx_descriptor(ldt_copy + tile * 8u, tile << 16u, 0xffffu, 0xfbu, false);
                }
            }
            while (next < LX_GDT_SIZE / 8u && (gdt_copy[next * 8u + 5u] & 0x80u)) ++next;
            if (next >= LX_GDT_SIZE / 8u) { status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto cleanup; }
            slots[i] = next++;
            lx_descriptor(gdt_copy + slots[i] * 8u, addresses[i], limit, access, (object->flags & LX_OBJECT_BIG) != 0u);
            while (next < LX_GDT_SIZE / 8u && (gdt_copy[next * 8u + 5u] & 0x80u)) ++next;
            if (next >= LX_GDT_SIZE / 8u) { status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto cleanup; }
            aliases[i] = next++;
            lx_descriptor(gdt_copy + aliases[i] * 8u, addresses[i], limit > 0xffffu ? 0xffffu : limit, access, false);
        }
    }
    io = xx_io_mem_open_ro(bytes, size);
    if (!io) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto cleanup; }
    xx_lx_init(&image, io, 0);
    if (!xx_lx_handle_base_info(&image.format, NULL) || image.object_count != temporary.object_count) {
        status = XXEMUL_STATUS_INVALID_IMAGE;
    } else {
        for (uint32_t i = 0; i < image.object_count; ++i) image.objects[i].base_address = addresses[i];
        status = lx_apply_fixups_to(&input, emulator, gdt, &temporary, resolve, context, slots, aliases);
        if (status == XXEMUL_STATUS_OK) {
            for (uint32_t i = 0; i < image.object_count; ++i)
                if (temporary.objects[i].size) memcpy(module->objects[i].data, temporary.objects[i].data, temporary.objects[i].size);
            if (gdt_copy) memcpy(emulator->region_data + (gdt - emulator->region_address), gdt_copy, LX_GDT_SIZE);
            if (ldt_copy) memcpy(emulator->region_data + (emulator->dos_ldtr_base - emulator->region_address), ldt_copy, LX_LDT_SIZE);
        }
    }
    xx_lx_destroy(&image);
    xx_io_close(io);
cleanup:
    xx_mem_free(gdt_copy);
    xx_mem_free(ldt_copy);
    xx_mem_free(slots);
    xx_mem_free(aliases);
    xxemul_os2_lx_free_module_image(&temporary);
    return status;
}

xxemul_status xxemul_os2_lx_relocate_module(const uint8_t *bytes, size_t size,
    xxemul_os2_lx_module_image *module, const uint32_t *addresses, size_t address_count,
    xxemul_os2_lx_resolver resolve, void *context)
{
    return lx_relocate_module(NULL, bytes, size, module, addresses, address_count, resolve, context);
}

/* A flat process may first need segmentation when a dynamically loaded DLL
 * contains far pointers. The main executable did not require object-specific
 * selectors during loading; install the conventional flat, TIB and thunk
 * descriptors plus data tiles. The DLL's own descriptors are added by the
 * relocation stage. The caller rolls this entire setup back on failure. */
static xxemul_status lx_enable_runtime_segments(xxemul *emulator, uint32_t gdt)
{
    uint8_t *table = emulator->region_data + (gdt - emulator->region_address);
    uint8_t *ldt = table + LX_GDT_SIZE;
    memset(table, 0, LX_GDT_SIZE);
    for (uint32_t slot = 0; slot < LX_LDT_SIZE / 8u; ++slot)
        lx_descriptor(ldt + slot * 8u, slot << 16u, 0xffffu, 0xf3u, false);
    lx_descriptor(table + 3u * 8u, 0u, UINT32_MAX, 0xfbu, true);
    lx_descriptor(table + 4u * 8u, 0u, UINT32_MAX, 0xf3u, true);
    lx_descriptor(table + 5u * 8u, gdt + LX_GDT_SIZE + LX_LDT_SIZE, 0xffffu, 0xfbu, false);
    lx_descriptor(table + 6u * 8u, gdt + LX_GDT_SIZE, LX_LDT_SIZE - 1u, 0x82u, false);
    lx_descriptor(table + 11u * 8u, 0u, UINT32_MAX, 0xfbu, true);
    lx_descriptor(table + 673u * 8u, xxemul_os2_tib(emulator->os2), 0xfffu, 0xf3u, true);
    emulator->dos_gdtr_base = gdt; emulator->dos_gdtr_limit = LX_GDT_SIZE - 1u;
    emulator->dos_ldtr_selector = 6u << 3u; emulator->dos_ldtr_base = gdt + LX_GDT_SIZE;
    emulator->dos_ldtr_limit = LX_LDT_SIZE - 1u; emulator->dos_cr0 = 0x11u;
    emulator->x86_segmented = 1;
    if (xxemul_x86_load_segment(emulator, XXEMUL_X86_CS, 0x1bu) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_SS, 0x23u) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_DS, 0x23u) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_ES, 0x23u) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_FS, 0x150bu) != XXEMUL_STATUS_OK ||
        xxemul_x86_load_segment(emulator, XXEMUL_X86_GS, 0u) != XXEMUL_STATUS_OK)
        return XXEMUL_STATUS_INVALID_IMAGE;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_os2_lx_map_module(xxemul *emulator, const uint8_t *bytes, size_t size,
    const uint32_t *addresses, size_t count, xxemul_os2_lx_resolver resolve, void *context, uint32_t *entry_address)
{
    xxemul_os2_lx_module_image module = {0};
    xxemul_status status;
    uint32_t entry = 0;
    uint8_t *table_backup = NULL;
    uint32_t table_address = 0, saved_cr0 = 0, saved_gdt_base = 0, saved_ldt_base = 0, saved_ldt_limit = 0;
    uint16_t saved_gdt_limit = 0, saved_ldt_selector = 0;
    int saved_segmented = 0;
    xxemul_mode saved_mode = emulator ? emulator->mode : XXEMUL_MODE_X86_32;
    xxemul_x86_state saved_x86 = {0};
    xxemul_x86_segment_cache saved_segments[6] = {{0}};
    if (!emulator || !bytes || !addresses || !entry_address || !emulator->os2)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = xxemul_os2_lx_materialize_module(bytes, size, &module);
    if (status != XXEMUL_STATUS_OK) return status;
    if (count != module.object_count) { status = XXEMUL_STATUS_INVALID_ARGUMENT; goto done; }
    for (size_t i = 0; i < count; ++i) {
        uint64_t address = addresses[i];
        if (address < emulator->region_address || address - emulator->region_address > emulator->region_size ||
            module.objects[i].size > emulator->region_size - (size_t)(address - emulator->region_address)) {
            status = XXEMUL_STATUS_ADDRESS_FAULT; goto done;
        }
    }
    if (module.start_object) {
        uint64_t address = (uint64_t)addresses[module.start_object - 1u] + module.entry_offset;
        if (address > UINT32_MAX) { status = XXEMUL_STATUS_INVALID_IMAGE; goto done; }
        entry = (uint32_t)address;
    }
    status = lx_relocate_module(emulator, bytes, size, &module, addresses, count, resolve, context);
    if (status == XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE && !emulator->x86_segmented && emulator->os2_lx_descriptor_reservation) {
        uint32_t tib = xxemul_os2_tib(emulator->os2);
        uint64_t reservation = (uint64_t)LX_GDT_SIZE + LX_LDT_SIZE + 0x4000u;
        if (tib < reservation || (table_address = (uint32_t)(tib - reservation)) < emulator->region_address ||
            (uint64_t)table_address + LX_GDT_SIZE + LX_LDT_SIZE > emulator->region_address + emulator->region_size)
            goto done;
        table_backup = xx_mem_alloc(LX_GDT_SIZE + LX_LDT_SIZE);
        if (!table_backup) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
        memcpy(table_backup, emulator->region_data + (table_address - emulator->region_address), LX_GDT_SIZE + LX_LDT_SIZE);
        saved_x86 = emulator->x86; saved_mode = emulator->mode; saved_segmented = emulator->x86_segmented;
        memcpy(saved_segments, emulator->dos_segments, sizeof(saved_segments));
        saved_gdt_base = emulator->dos_gdtr_base; saved_gdt_limit = emulator->dos_gdtr_limit;
        saved_ldt_base = emulator->dos_ldtr_base; saved_ldt_limit = emulator->dos_ldtr_limit;
        saved_ldt_selector = emulator->dos_ldtr_selector; saved_cr0 = emulator->dos_cr0;
        status = lx_enable_runtime_segments(emulator, table_address);
        if (status == XXEMUL_STATUS_OK) status = lx_relocate_module(emulator, bytes, size, &module, addresses, count, resolve, context);
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    for (size_t i = 0; i < count; ++i) {
        if (module.objects[i].size)
            memcpy(emulator->region_data + (addresses[i] - emulator->region_address), module.objects[i].data,
                   module.objects[i].size);
    }
    *entry_address = entry;
done:
    if (table_backup && status != XXEMUL_STATUS_OK) {
        memcpy(emulator->region_data + (table_address - emulator->region_address), table_backup, LX_GDT_SIZE + LX_LDT_SIZE);
        emulator->x86 = saved_x86; emulator->mode = saved_mode; emulator->x86_segmented = saved_segmented;
        memcpy(emulator->dos_segments, saved_segments, sizeof(saved_segments));
        emulator->dos_gdtr_base = saved_gdt_base; emulator->dos_gdtr_limit = saved_gdt_limit;
        emulator->dos_ldtr_base = saved_ldt_base; emulator->dos_ldtr_limit = saved_ldt_limit;
        emulator->dos_ldtr_selector = saved_ldt_selector; emulator->dos_cr0 = saved_cr0;
    }
    xx_mem_free(table_backup);
    xxemul_os2_lx_free_module_image(&module);
    return status;
}

static xxemul_status lx_register_resources(xxemul *emulator, const uint8_t *bytes, size_t size, const xx_lx *image)
{
    uint32_t *addresses = NULL, *sizes = NULL;
    xxemul_os2_resource *resources = NULL;
    size_t count = 0;
    xxemul_status status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!image->resource_count) return XXEMUL_STATUS_OK;
    if (image->resource_count > 65535u) return XXEMUL_STATUS_INVALID_IMAGE;
    addresses = xx_mem_calloc(image->object_count, sizeof(*addresses));
    sizes = xx_mem_calloc(image->object_count, sizeof(*sizes));
    resources = xx_mem_calloc(image->resource_count, sizeof(*resources));
    if (!addresses || !sizes || !resources) goto done;
    for (uint32_t i = 0; i < image->object_count; ++i) {
        addresses[i] = image->objects[i].base_address; sizes[i] = image->objects[i].virtual_size;
    }
    status = xxemul_os2_resources_read(bytes, size, addresses, sizes, image->object_count, resources, image->resource_count, &count);
    if (status == XXEMUL_STATUS_OK) status = xxemul_os2_set_resources(emulator, resources, count);
done:
    xx_mem_free(addresses); xx_mem_free(sizes); xx_mem_free(resources);
    return status;
}

static xxemul_status lx_program_header(const uint8_t *header)
{
    if (!header || lx_read(header, 2) != XX_LX_SIGNATURE || header[2] || header[3] || lx_read(header + 4u, 4)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (lx_read(header + 8u, 2) < 2u || lx_read(header + 8u, 2) > 4u || lx_read(header + 0xau, 2) != 1u ||
        (lx_read(header + 0x10u, 4) & (LX_MODULE_TYPE | LX_MODULE_NOLOAD)) || lx_read(header + 0x28u, 4) != LX_PAGE_SIZE) {
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    if (!lx_read(header + 0x44u, 4) || lx_read(header + 0x44u, 4) > LX_MAX_OBJECTS ||
        lx_read(header + 0x14u, 4) > LX_REGION_LIMIT / LX_PAGE_SIZE) return XXEMUL_STATUS_INVALID_IMAGE;

    return XXEMUL_STATUS_OK;
}

/* Shared by Open and launch. The generic parser clips out-of-range page
 * counts, so also check the original records before using the layout. */
static xxemul_status lx_program_layout(xx_lx *image, const uint8_t *objects, uint32_t *region_base, uint64_t *process_arena)
{
    const xx_linear_object *entry, *stack;
    uint32_t base = UINT32_MAX;
    uint64_t end = 0, arena, page_map_end, mapped_pages = 0;
    if (!image->start_object || image->start_object > image->object_count ||
        !image->stack_object || image->stack_object > image->object_count) return XXEMUL_STATUS_INVALID_IMAGE;
    page_map_end = (uint64_t)image->object_page_map_offset + (uint64_t)image->module_page_count * 8u;
    if (!objects || image->object_table_offset < LX_HEADER_SIZE ||
        image->object_page_map_offset < (uint64_t)image->object_table_offset + (uint64_t)image->object_count * LX_OBJECT_SIZE ||
        (image->fixup_size && image->fixup_page_table_offset < page_map_end) ||
        (image->data_pages_offset && image->data_pages_offset < image->linear_offset + page_map_end)) return XXEMUL_STATUS_INVALID_IMAGE;

    for (uint32_t i = 0; i < image->object_count; ++i) {
        const xx_linear_object *object = &image->objects[i];
        uint64_t object_end = (uint64_t)object->base_address + object->virtual_size;
        uint32_t page_count = lx_read(objects + (size_t)i * LX_OBJECT_SIZE + 16u, 4);
        if (page_count != object->page_count ||
            (uint64_t)page_count * LX_PAGE_SIZE > (uint64_t)object->virtual_size + (LX_PAGE_SIZE - 1u)) return XXEMUL_STATUS_INVALID_IMAGE;
        mapped_pages += page_count;
        if (!object->virtual_size) continue;
        if (!lx_resource_needs_address(object)) {
            if (object->base_address < base) base = object->base_address;
            if (object_end > end) end = object_end;
        }
        for (uint32_t previous = 0; previous < i; ++previous) {
            const xx_linear_object *other = &image->objects[previous];
            if (!lx_resource_needs_address(object) && !lx_resource_needs_address(other) &&
                other->virtual_size && object_end > other->base_address &&
                (uint64_t)other->base_address + other->virtual_size > object->base_address) return XXEMUL_STATUS_INVALID_IMAGE;
            if (page_count && other->page_count && (uint64_t)object->first_page + page_count > other->first_page &&
                (uint64_t)other->first_page + other->page_count > object->first_page) return XXEMUL_STATUS_INVALID_IMAGE;
        }
    }
    if (mapped_pages != image->module_page_count) return XXEMUL_STATUS_INVALID_IMAGE;

    for (uint32_t i = 0; i < image->object_count; ++i) {
        xx_linear_object *object = &image->objects[i];
        if (object->virtual_size && lx_resource_needs_address(object)) {
            uint64_t address = (end + LX_PAGE_SIZE - 1u) & ~(uint64_t)(LX_PAGE_SIZE - 1u);
            if (address > UINT32_MAX) return XXEMUL_STATUS_INVALID_IMAGE;
            object->base_address = (uint32_t)address;
            end = address + object->virtual_size;
        }
    }

    entry = &image->objects[image->start_object - 1u];
    stack = &image->objects[image->stack_object - 1u];
    if ((entry->flags & LX_OBJECT_RESOURCE) || !(entry->flags & LX_OBJECT_EXECUTE) || image->entry_offset >= entry->virtual_size ||
        (stack->flags & LX_OBJECT_RESOURCE) || !(stack->flags & LX_OBJECT_WRITE) || image->stack_offset > stack->virtual_size ||
        (image->stack_offset ? image->stack_offset : stack->virtual_size) < 20u) return XXEMUL_STATUS_INVALID_IMAGE;
    /* Check the file-backed entry byte before allocating the process arena.
     * Zero-filled and invalid pages cannot provide the initial instruction. */
    uint32_t entry_page = image->entry_offset / LX_PAGE_SIZE;
    if (entry_page >= entry->page_count || !entry->first_page ||
        (uint64_t)entry->first_page - 1u + entry_page >= image->module_page_count || !image->pages) return XXEMUL_STATUS_INVALID_IMAGE;
    const xx_linear_page *page = &image->pages[entry->first_page - 1u + entry_page];
    if (page->flags == LX_PAGE_ZERO || page->flags == LX_PAGE_INVALID ||
        (page->flags == LX_PAGE_STORED && page->data_size && image->entry_offset % LX_PAGE_SIZE >= page->data_size)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!(entry->flags & LX_OBJECT_BIG)) {
        return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    }
    arena = ((end + LX_PAGE_SIZE - 1u) & ~(uint64_t)(LX_PAGE_SIZE - 1u)) + LX_GDT_SIZE + LX_LDT_SIZE;
    if (arena + LX_ARENA_SIZE > UINT32_MAX || arena + LX_ARENA_SIZE - base > LX_REGION_LIMIT) {
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    *region_base = base;
    *process_arena = arena;
    return XXEMUL_STATUS_OK;
}

int xxemul_probe_lx_layout(xx_io_device *io, uint32_t offset)
{
    uint8_t header[LX_HEADER_SIZE];
    uint8_t *objects = NULL, *packed = NULL;
    uint32_t base;
    uint64_t arena;
    xx_lx image;
    int valid = 0;
    if (!io || !xx_io_read_at(io, offset, header, sizeof(header)) || lx_program_header(header) != XXEMUL_STATUS_OK) return 0;
    xx_lx_init(&image, io, 0);
    if (!xx_lx_handle_base_info(&image.format, NULL) || image.linear_offset != offset ||
        !image.object_count || image.object_count > LX_MAX_OBJECTS || image.module_page_count > LX_REGION_LIMIT / LX_PAGE_SIZE) goto done;
    size_t bytes = image.object_count * LX_OBJECT_SIZE;
    objects = xx_mem_alloc(bytes);
    if (!objects || !xx_io_read_at(io, (int64_t)offset + image.object_table_offset, objects, bytes) ||
        lx_program_layout(&image, objects, &base, &arena) != XXEMUL_STATUS_OK) goto done;

    const xx_linear_object *entry = &image.objects[image.start_object - 1u];
    const xx_linear_page *page = &image.pages[entry->first_page - 1u + image.entry_offset / LX_PAGE_SIZE];
    /* The LX parser already checked the file range for stored pages. */
    if (page->flags == LX_PAGE_STORED) {
        valid = image.data_pages_offset && page->data_size <= LX_PAGE_SIZE;
        goto done;
    }
    if ((page->flags != LX_PAGE_ITERATED && page->flags != LX_PAGE_EXEPACK2) || !page->data_size) goto done;
    uint32_t origin = page->flags == LX_PAGE_ITERATED ? lx_read(header + 0x4cu, 4) : image.data_pages_offset;
    uint64_t at = origin + ((uint64_t)page->data_offset << (image.last_page_size_or_shift & 31u));
    int64_t size = xx_io_size(io);
    if (!origin || size < 0 || at + page->data_size > (uint64_t)size) goto done;
    packed = xx_mem_alloc(page->data_size);
    valid = packed && xx_io_read_at(io, (int64_t)at, packed, page->data_size) &&
            lx_packed_entry(packed, page->data_size, page->flags, image.entry_offset % LX_PAGE_SIZE);
done:
    xx_mem_free(packed);
    xx_mem_free(objects);
    xx_lx_destroy(&image);
    return valid;
}

xxemul *xxemul_load_os2_lx(const uint8_t *bytes, size_t size, xx_io_device *io, xxemul_status *status)
{
    xx_lx image;
    lx_input input = {bytes, size, &image};
    xxemul *emulator = NULL;
    uint32_t header_offset = 0;
    const uint8_t *header, *objects;
    const xx_linear_object *entry, *stack;
    uint32_t base;
    uint64_t arena;

    if (size >= 0x40u && bytes[0] == 'M' && bytes[1] == 'Z') header_offset = lx_read(bytes + 0x3c, 4);
    header = lx_range(&input, header_offset, LX_HEADER_SIZE);
    *status = lx_program_header(header);
    if (*status != XXEMUL_STATUS_OK) return NULL;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    xx_lx_init(&image, io, 0);
    if (!xx_lx_handle_base_info(&image.format, NULL) || image.linear_offset != header_offset) goto done;
    objects = lx_range(&input, (uint64_t)header_offset + image.object_table_offset, (uint64_t)image.object_count * LX_OBJECT_SIZE);
    *status = lx_program_layout(&image, objects, &base, &arena);
    if (*status != XXEMUL_STATUS_OK) goto done;
    entry = &image.objects[image.start_object - 1u];
    stack = &image.objects[image.stack_object - 1u];
    emulator = xxemul_create_empty(XXEMUL_ARCH_X86, XXEMUL_MODE_X86_32, base, (size_t)(arena + LX_ARENA_SIZE - base), status);
    if (!emulator) goto done;
    emulator->x86.ip = entry->base_address + image.entry_offset;
    emulator->x86.flags = 2u;
    emulator->x86.gpr[XXEMUL_X86_RSP] = stack->base_address + (image.stack_offset ? image.stack_offset : stack->virtual_size);

    for (uint32_t i = 0; i < image.object_count; ++i) {
        const xx_linear_object *object = &image.objects[i];
        if (!object->page_count) continue;
        *status = lx_load_pages(&input, object, emulator->region_data + (object->base_address - base), lx_read(header + 0x4cu, 4), object == entry);
        if (*status != XXEMUL_STATUS_OK) goto done;
    }
    *status = xxemul_os2_attach(emulator, (uint32_t)arena, stack->base_address);
    if (*status == XXEMUL_STATUS_OK) emulator->os2_lx_descriptor_reservation = 1;
    if (*status == XXEMUL_STATUS_OK) xxemul_os2_set_module_flags(emulator, image.module_flags);
    if (*status == XXEMUL_STATUS_OK) *status = lx_register_resources(emulator, bytes, size, &image);
    if (*status == XXEMUL_STATUS_OK) *status = lx_apply_fixups(&input, emulator, (uint32_t)arena - LX_GDT_SIZE - LX_LDT_SIZE);

done:
    xx_lx_destroy(&image);
    if (*status != XXEMUL_STATUS_OK) {
        xxemul_destroy(emulator);
        emulator = NULL;
    }
    return emulator;
}
