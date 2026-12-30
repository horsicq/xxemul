/* SPDX-License-Identifier: MIT */
#include <xxemul/xxemul_legacy.h>
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    NE_HEADER_SIZE = 64,
    NE_MAX_SEGMENTS = 254,
    NE_DATA = 0x0001,
    NE_ITERATED = 0x0008,
    NE_RELOCATIONS = 0x0100,
    NE_32BIT_SEGMENT = 0x2000,
    NE_MULTIPLE_DATA = 0x0002,
    NE_LIBRARY = 0x8000,
    NE_SELFLOAD = 0x0800,
    NE_UNSUPPORTED_MODULE = 0x2010, /* Linker error or Win32. */
    NE_ORDINAL_COUNT = 65536
};

_Static_assert(WIN16_FIRST_IMAGE_SLOT + NE_MAX_SEGMENTS + 1 + WIN16_DYNAMIC_SEGMENTS <= WIN16_GDT_SLOTS,
               "NE image and dynamic segments must fit in the Win16 GDT");

typedef struct ne_segment {
    uint32_t minimum, length, allocated;
    uint16_t flags;
    size_t file_offset, initialized;
} ne_segment;

typedef struct ne_image {
    const uint8_t *bytes;
    size_t size, header, names, names_end, modules;
    size_t entry_table, entries_end;
    unsigned segment_count, module_count, first_slot, cs, ss, data_segment;
    unsigned self_loading;
    uint16_t ip, sp, heap, stack;
    ne_segment segment[NE_MAX_SEGMENTS];
    uint32_t *entries;
    uint8_t *entry_flags;
} ne_image;

static int within(size_t total, size_t offset, size_t count)
{
    return offset <= total && count <= total - offset;
}

static unsigned image_slot(const ne_image *ne, unsigned segment)
{
    return ne->first_slot + segment - 1u;
}

static int read_name(const ne_image *ne, uint16_t offset, char *out, size_t capacity)
{
    size_t at = ne->names + offset;
    if (!within(ne->names_end, at, 1u)) return 0;
    size_t count = ne->bytes[at++];
    if (!count || count >= capacity || !within(ne->names_end, at, count) || memchr(ne->bytes + at, 0, count)) return 0;
    memcpy(out, ne->bytes + at, count);
    out[count] = 0;
    return 1;
}

static int read_entries(ne_image *ne)
{
    size_t at = ne->entry_table;
    unsigned ordinal = 1u;
    while (at < ne->entries_end) {
        unsigned count = ne->bytes[at++];
        if (!count) return 1;
        if (at >= ne->entries_end || count > NE_ORDINAL_COUNT - ordinal) return 0;
        unsigned fixed = ne->bytes[at++];
        if (!fixed) {
            ordinal += count;
            continue;
        }
        size_t record_size = fixed == 0xffu ? 6u : 3u;
        if (!within(ne->entries_end, at, count * record_size)) return 0;
        for (unsigned j = 0; j < count; ++j, ++ordinal, at += record_size) {
            unsigned segment = fixed == 0xffu ? ne->bytes[at + 3u] : fixed;
            uint16_t offset = win16_u16(ne->bytes + at + (fixed == 0xffu ? 4u : 1u));
            if (!segment || segment > ne->segment_count || offset >= ne->segment[segment - 1u].allocated) return 0;
            ne->entries[ordinal] = (uint32_t)segment << 16u | offset;
            if (ne->entry_flags) ne->entry_flags[ordinal] = ne->bytes[at];
        }
    }
    return 1;
}

static int unpack_iterations(uint8_t *out, size_t capacity, const uint8_t *source, size_t count, size_t *written)
{
    size_t at = 0, to = 0;
    while (at < count) {
        if (!within(count, at, 4)) return 0;
        unsigned repeat = win16_u16(source + at);
        unsigned width = win16_u16(source + at + 2u);
        at += 4u;
        if (!repeat || !width || !within(count, at, width) || repeat > (capacity - to) / width) return 0;
        if (out) {
            for (unsigned j = 0; j < repeat; ++j) memcpy(out + to + j * width, source + at, width);
        }
        to += repeat * width;
        at += width;
    }
    *written = to;
    return 1;
}

static int xxemul_ne_iterated_entry(const void *data, size_t size, unsigned capacity, unsigned ip)
{
    size_t written;
    return data && size && size <= WIN16_SEGMENT_SIZE && capacity <= WIN16_SEGMENT_SIZE && ip < capacity &&
           unpack_iterations(NULL, capacity, data, size, &written) && ip < written;
}

static int resolve_target(xxemul_win16 *process, const ne_image *ne, const uint8_t *record, uint16_t *selector, uint16_t *offset)
{
    unsigned type = record[1] & 3u;
    uint16_t first = win16_u16(record + 4u), second = win16_u16(record + 6u);
    if (type == 0u) {
        unsigned segment = first;
        if (segment == 0xffu) {
            uint32_t target = ne->entries[second];
            segment = target >> 16u;
            second = (uint16_t)target;
        }
        if (!segment || segment > ne->segment_count || second >= ne->segment[segment - 1u].allocated) return 0;
        *selector = win16_selector(image_slot(ne, segment));
        *offset = second;
        return 1;
    }
    if (type == 3u || !first || first > ne->module_count) return 0;
    uint16_t name_offset = win16_u16(ne->bytes + ne->modules + (first - 1u) * 2u);
    char module[32], name[256] = {0};
    if (!read_name(ne, name_offset, module, sizeof(module))) return 0;
    if (type == 2u && !read_name(ne, second, name, sizeof(name))) return 0;
    if (type == 1u && !second) return 0;
    return win16_bind_import(process, module, name, type == 1u ? second : 0u, selector, offset);
}

static xxemul_status relocate_x87(uint8_t *data, size_t initialized, const uint8_t *record, int self_loading)
{
    enum { NE_X87_UNPREFIXED = 5, NE_X87_WAIT = 6 };
    static const uint8_t override_prefix[] = {0x3e, 0x36, 0x2e, 0x26}; /* DS, SS, CS, ES. */
    /* Watcom uses a three-bit patch number. With sign extension the ES
       override (4) is -4. Validate its prefix and opcode as for positive 4. */
    const uint32_t raw = win16_u32(record + 4u);
    const uint32_t fixup = raw == UINT32_C(0xfffffffc) ? 4u : raw;
    const uint16_t source = win16_u16(record + 2u);
    if ((record[0] & 0x7fu) != 5u || record[1] != 7u) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    /* Preserve the native FPU instructions for the signed -3 and -2 forms. */
    if (fixup == UINT32_C(0xfffffffd) || fixup == UINT32_C(0xfffffffe)) {
        if (!within(initialized, source, 2u)) return XXEMUL_STATUS_INVALID_IMAGE;
        const uint8_t *code = data + source;
        return (fixup == UINT32_C(0xfffffffd) ? code[0] == 0x9bu && code[1] >= 0xd8u && code[1] <= 0xdfu : code[0] == 0x90u && code[1] == 0x9bu) ?
               XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_IMAGE;
    }
    if (!fixup || fixup > NE_X87_WAIT) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    const size_t width = fixup == NE_X87_WAIT ? 2u : fixup == NE_X87_UNPREFIXED ? 3u : 4u;
    if (!within(initialized, source, width)) return XXEMUL_STATUS_INVALID_IMAGE;
    uint8_t *place = data + source;

    /* A bootstrap can request the additive x87 adjustment in a data table.
       Its loader removes the high-word bias before applying the result to code. */
    if (self_loading && raw == fixup && source == 0x28u + 4u * fixup && within(initialized, source, 4u) &&
        win16_u32(place) == UINT32_C(0x2fff0000)) {
        if (fixup == NE_X87_WAIT) win16_put16(place, (0x10000u + 0x3dcdu - 0x9b90u) & UINT16_MAX);
        return XXEMUL_STATUS_OK;
    }

    /* Windows 3.1 SDK §13.1.2. The CPU emulates an installed coprocessor,
       so ordinary ESC instructions keep their hardware encoding. A dedicated
       NOP/FWAIT pair still becomes the WIN87EM exception poll (INT 3Dh). */
    if (fixup == NE_X87_WAIT) {
        if (place[0] != 0x90u || place[1] != 0x9bu) return XXEMUL_STATUS_INVALID_IMAGE;
        place[0] = 0xcdu;
        place[1] = WIN16_X87_WAIT_INTERRUPT;
    } else {
        uint8_t opcode = place[1];
        if (fixup < NE_X87_UNPREFIXED) {
            if (place[1] != override_prefix[fixup - 1u]) return XXEMUL_STATUS_INVALID_IMAGE;
            opcode = place[2];
        }
        if (place[0] != 0x9bu || opcode < 0xd8u || opcode > 0xdfu) return XXEMUL_STATUS_INVALID_IMAGE;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status relocate_segment(xxemul_win16 *process, const ne_image *ne, unsigned index, size_t initialized, size_t *budget)
{
    const ne_segment *segment = &ne->segment[index];
    size_t at = segment->file_offset + segment->length;
    if (!within(ne->size, at, 2u)) return XXEMUL_STATUS_INVALID_IMAGE;
    unsigned count = win16_u16(ne->bytes + at);
    at += 2u;
    if (!within(ne->size, at, count * 8u)) return XXEMUL_STATUS_INVALID_IMAGE;
    uint8_t *data = win16_slot_memory(process, image_slot(ne, index + 1u));
    for (unsigned i = 0; i < count; ++i, at += 8u) {
        const uint8_t *record = ne->bytes + at;
        if ((record[1] & 3u) == 3u) {
            if (!*budget) return XXEMUL_STATUS_INVALID_IMAGE;
            --*budget;
            xxemul_status status = relocate_x87(data, initialized, record, ne->self_loading != 0u);
            if (status != XXEMUL_STATUS_OK) return status;
            continue;
        }
        unsigned type = record[0] & 0x7fu;
        int additive = (record[1] & 4u) != 0u;
        uint16_t source = win16_u16(record + 2u), selector, offset;
        size_t width;
        switch (type) {
            case 0u: width = 1u; break;
            case 2u: case 5u: width = 2u; break;
            case 3u: case 13u: width = 4u; break;
            case 11u: width = 6u; break;
            default: return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
        }
        if (!resolve_target(process, ne, record, &selector, &offset)) return XXEMUL_STATUS_INVALID_IMAGE;
        do {
            /* A chain link is stored in the image. Its relocated value may extend into the zero-filled segment tail. */
            if (!*budget || !within(segment->allocated, source, width) ||
                (!additive && !within(initialized, source, 2u))) return XXEMUL_STATUS_INVALID_IMAGE;
            --*budget;
            uint8_t *place = data + source;
            uint16_t next = additive ? 0xffffu : win16_u16(place);
            if (!process->started && (record[1] & 3u) != 0u && (type == 2u || type == 3u || type == 5u) &&
                !win16_record_import_fixup(process, image_slot(ne, index + 1u), source, (uint8_t)type, selector, offset))
                return XXEMUL_STATUS_OUT_OF_MEMORY;
            switch (type) {
                case 0u: place[0] = (uint8_t)(offset + (additive ? place[0] : 0u)); break;
                case 2u:
                    if (additive && win16_u16(place)) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
                    win16_put16(place, selector);
                    break;
                case 3u: case 5u:
                    win16_put16(place, (uint16_t)(offset + (additive ? win16_u16(place) : 0u)));
                    if (type == 3u) win16_put16(place + 2u, selector);
                    break;
                case 11u: case 13u:
                    win16_put32(place, offset + (additive ? win16_u32(place) : 0u));
                    if (type == 11u) win16_put16(place + 4u, selector);
                    break;
            }
            if (next == source) return XXEMUL_STATUS_INVALID_IMAGE;
            source = next;
        } while (source != 0xffffu);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status read_layout(ne_image *ne, const uint8_t *header, const uint8_t *records, size_t size, int library)
{
    uint16_t flags = win16_u16(header + 0x0cu);
    if (header[0x36u] != 2u || (flags & NE_UNSUPPORTED_MODULE) || !!(flags & NE_LIBRARY) != library ||
        (library && (flags & (NE_MULTIPLE_DATA | NE_SELFLOAD)))) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    ne->self_loading = (flags & NE_SELFLOAD) != 0u;
    ne->size = size;
    ne->segment_count = win16_u16(header + 0x1cu);
    ne->module_count = win16_u16(header + 0x1eu);
    size_t segment_table = ne->header + win16_u16(header + 0x22u);
    ne->modules = ne->header + win16_u16(header + 0x28u);
    ne->names = ne->header + win16_u16(header + 0x2au);
    ne->entry_table = ne->header + win16_u16(header + 4u);
    uint16_t entry_length = win16_u16(header + 6u);
    ne->entries_end = ne->entry_table + entry_length;
    size_t names_end = ne->entry_table > ne->names ? ne->entry_table : size;
    unsigned shift = win16_u16(header + 0x32u);
    if (!shift) shift = 9u;
    ne->data_segment = win16_u16(header + 0x0eu);
    ne->cs = win16_u16(header + 0x16u);
    ne->ss = win16_u16(header + 0x1au);
    ne->ip = win16_u16(header + 0x14u);
    ne->sp = win16_u16(header + 0x18u);
    ne->heap = win16_u16(header + 0x10u);
    ne->stack = win16_u16(header + 0x12u);
    if (!library && !ne->ss) ne->ss = ne->data_segment;
    if (!ne->segment_count || ne->segment_count > NE_MAX_SEGMENTS || ne->cs > ne->segment_count || ne->ss > ne->segment_count ||
        (!ne->cs && (!library || ne->ip)) || (library && (ne->ss || ne->sp || ne->stack || (!ne->data_segment && ne->heap))) ||
        ne->data_segment > ne->segment_count || shift > 16u || segment_table < ne->header + NE_HEADER_SIZE ||
        !within(size, segment_table, ne->segment_count * 8u) || !within(size, ne->modules, ne->module_count * 2u) ||
        !within(size, ne->entry_table, entry_length) || ne->names > size) return XXEMUL_STATUS_INVALID_IMAGE;
    for (unsigned i = 0; i < ne->segment_count; ++i) {
        ne_segment *segment = &ne->segment[i];
        const uint8_t *record = records + i * 8u;
        segment->minimum = win16_u16(record + 6u);
        if (!segment->minimum) segment->minimum = WIN16_SEGMENT_SIZE;
        segment->flags = win16_u16(record + 4u);
        segment->file_offset = (size_t)win16_u16(record) << shift;
        if (segment->file_offset) {
            segment->length = win16_u16(record + 2u);
            if (!segment->length) segment->length = segment->minimum;
            if (!within(size, segment->file_offset, segment->length)) return XXEMUL_STATUS_INVALID_IMAGE;
            if (segment->file_offset < names_end) names_end = segment->file_offset;
        } else if (segment->flags & (NE_ITERATED | NE_RELOCATIONS)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (segment->flags & NE_32BIT_SEGMENT) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
        segment->allocated = segment->minimum;
        if (!(segment->flags & NE_ITERATED) && segment->length > segment->allocated) segment->allocated = segment->length;
        if (i + 1u == ne->ss) {
            if (!ne->sp && segment->allocated + ne->stack > WIN16_SEGMENT_SIZE) return XXEMUL_STATUS_INVALID_IMAGE;
            if (ne->sp > segment->allocated) segment->allocated = ne->sp;
            else if (!ne->sp) segment->allocated += ne->stack;
        }
        if (i + 1u == ne->data_segment) segment->allocated += ne->heap;
        if (segment->allocated > WIN16_SEGMENT_SIZE) return XXEMUL_STATUS_INVALID_IMAGE;
    }
    ne->names_end = names_end;
    if ((ne->module_count && ne->names >= ne->names_end) ||
        (ne->cs && ((ne->segment[ne->cs - 1u].flags & NE_DATA) || ne->ip >= ne->segment[ne->cs - 1u].allocated)) ||
        (ne->ss && !(ne->segment[ne->ss - 1u].flags & NE_DATA)) ||
        (ne->data_segment && !(ne->segment[ne->data_segment - 1u].flags & NE_DATA))) return XXEMUL_STATUS_INVALID_IMAGE;
    return XXEMUL_STATUS_OK;
}

static xxemul_status read_image(ne_image *ne, const uint8_t *image, size_t size, int library)
{
    if (size < 64u || memcmp(image, "MZ", 2u)) return XXEMUL_STATUS_INVALID_IMAGE;
    ne->header = win16_u32(image + 0x3cu);
    if (ne->header < 64u || !within(size, ne->header, NE_HEADER_SIZE) || memcmp(image + ne->header, "NE", 2u))
        return XXEMUL_STATUS_INVALID_IMAGE;
    const uint8_t *header = image + ne->header;
    unsigned table = win16_u16(header + 0x22u);
    if (table > size - ne->header) return XXEMUL_STATUS_INVALID_IMAGE;
    ne->bytes = image;
    return read_layout(ne, header, header + table, size, library);
}

static unsigned stack_pointer(const ne_image *ne)
{
    if (ne->sp) return ne->sp;
    if (!ne->ss) return 0xfffcu;
    unsigned top = ne->segment[ne->ss - 1u].allocated;
    if (ne->ss == ne->data_segment) top -= ne->heap;
    return top == WIN16_SEGMENT_SIZE ? 0xfffeu : top & ~1u;
}

int xxemul_probe_ne_layout(uint64_t size, uint32_t offset, const void *header, size_t length,
                                 int (*read_at)(void *, uint64_t, void *, size_t), void *context)
{
    ne_image ne = {0};
    uint8_t records[NE_MAX_SEGMENTS * 8u];
    const uint8_t *bytes = header;
    if (!bytes || length < NE_HEADER_SIZE || !read_at || size > SIZE_MAX || offset < 64u ||
        !within((size_t)size, offset, NE_HEADER_SIZE) || memcmp(bytes, "NE", 2u)) return 0;
    unsigned count = win16_u16(bytes + 0x1cu), table = win16_u16(bytes + 0x22u);
    if (!count || count > NE_MAX_SEGMENTS || table < NE_HEADER_SIZE ||
        (uint64_t)offset + table + count * 8u > size ||
        !read_at(context, (uint64_t)offset + table, records, count * 8u)) return 0;
    ne.header = offset;
    if (read_layout(&ne, bytes, records, (size_t)size, 0) != XXEMUL_STATUS_OK) return 0;
    /* Self-loaders supply their final CS:IP and SS:SP after boot. */
    if (ne.self_loading) return ne.segment[0].length != 0;
    const ne_segment *code = &ne.segment[ne.cs - 1u];
    if (stack_pointer(&ne) < 4u || !code->length) return 0;
    if (!(code->flags & NE_ITERATED)) return ne.ip < code->length;
    uint8_t *data = malloc(code->length);
    if (!data) return 0;
    int valid = read_at(context, code->file_offset, data, code->length) &&
                xxemul_ne_iterated_entry(data, code->length, code->allocated, ne.ip);
    free(data);
    return valid;
}

static xxemul_status map_segments(xxemul_win16 *process, ne_image *ne)
{
    unsigned count = ne->self_loading ? 1u : ne->segment_count;
    for (unsigned i = 0; i < count; ++i) {
        ne_segment *segment = &ne->segment[i];
        unsigned slot = image_slot(ne, i + 1u);
        win16_set_descriptor(process, slot, segment->allocated, !(segment->flags & NE_DATA));
        uint8_t *destination = win16_slot_memory(process, slot);
        memset(destination, 0, segment->allocated);
        if (!segment->file_offset) continue;
        const uint8_t *source = ne->bytes + segment->file_offset;
        segment->initialized = segment->length;
        if (segment->flags & NE_ITERATED) {
            if (!unpack_iterations(destination, segment->allocated, source, segment->length, &segment->initialized))
                return XXEMUL_STATUS_INVALID_IMAGE;
        } else memcpy(destination, source, segment->length);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status apply_relocations(xxemul_win16 *process, const ne_image *ne)
{
    size_t budget = (size_t)ne->segment_count * WIN16_SEGMENT_SIZE;
    unsigned count = ne->self_loading ? 1u : ne->segment_count;
    for (unsigned i = 0; i < count; ++i) {
        const ne_segment *segment = &ne->segment[i];
        if (segment->flags & NE_RELOCATIONS) {
            xxemul_status status = relocate_segment(process, ne, i, segment->initialized, &budget);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    return XXEMUL_STATUS_OK;
}

static unsigned free_library_slots(const xxemul_win16 *process, unsigned count)
{
    unsigned available = 0;
    unsigned end = process->first_dynamic_slot + WIN16_DYNAMIC_SEGMENTS;
    for (unsigned slot = process->first_dynamic_slot; slot < end; ++slot) {
        if (!win16_dynamic_slot_available(process, slot)) available = 0;
        else if (++available == count) return slot + 1u - count;
    }
    return 0;
}

static xxemul_status read_library_names(const ne_image *ne, win16_library *library, size_t at, size_t end, int resident)
{
    if (at >= end || end > ne->size) return XXEMUL_STATUS_INVALID_IMAGE;
    int module_name = resident;
    while (at < end) {
        unsigned length = ne->bytes[at++];
        if (!length) return module_name ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_OK;
        if (!within(end, at, length + 2u) || memchr(ne->bytes + at, 0, length)) return XXEMUL_STATUS_INVALID_IMAGE;
        uint16_t ordinal = win16_u16(ne->bytes + at + length);
        if (module_name) {
            if (ordinal || length >= sizeof(library->name)) return XXEMUL_STATUS_INVALID_IMAGE;
            memcpy(library->name, ne->bytes + at, length);
            library->name[length] = 0;
            module_name = 0;
        } else if (ordinal) {
            /* Windows ignores a name without an entry. Some linkers leave one on the module description. */
            if (!ne->entries[ordinal] && resident) return XXEMUL_STATUS_INVALID_IMAGE;
            if (ne->entries[ordinal] && (ne->entry_flags[ordinal] & 1u)) {
                win16_library_export_name *entry = malloc(sizeof(*entry));
                if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
                memcpy(entry->name, ne->bytes + at, length);
                entry->name[length] = 0;
                entry->ordinal = ordinal;
                entry->next = library->export_names;
                library->export_names = entry;
            }
        }
        at += length + 2u;
    }
    return XXEMUL_STATUS_INVALID_IMAGE;
}

static void fix_library_prologues(xxemul_win16 *process, const ne_image *ne, uint16_t data_selector)
{
    if (!data_selector) return;
    for (unsigned ordinal = 1u; ordinal < NE_ORDINAL_COUNT; ++ordinal) {
        uint32_t entry = ne->entries[ordinal];
        if (!entry || !(ne->entry_flags[ordinal] & 2u)) continue;
        unsigned segment = entry >> 16u;
        uint16_t offset = (uint16_t)entry;
        const ne_segment *section = &ne->segment[segment - 1u];
        if ((section->flags & NE_DATA) || !within(section->initialized, offset, 3u)) continue;
        uint8_t *code = win16_slot_memory(process, image_slot(ne, segment)) + offset;
        /* The linker marks an export that needs the library's shared DGROUP.
           Replace MOV AX,DS / NOP or PUSH DS / POP AX / NOP by MOV AX,DGROUP. */
        uint16_t first = win16_u16(code);
        if (code[2] == 0x90u && (first == 0xd88cu || first == 0x581eu)) {
            code[0] = 0xb8u;
            win16_put16(code + 1u, data_selector);
        }
    }
}

static void save_application_prologues(xxemul_win16 *process, ne_image *ne)
{
    size_t count = 0;
    for (unsigned ordinal = 1u; ordinal < NE_ORDINAL_COUNT; ++ordinal) {
        uint32_t entry = ne->entries[ordinal];
        if (!entry || !(ne->entry_flags[ordinal] & 1u)) continue;
        unsigned segment = entry >> 16u;
        uint16_t offset = (uint16_t)entry;
        const ne_segment *section = &ne->segment[segment - 1u];
        if ((section->flags & NE_DATA) || !within(section->initialized, offset, 4u)) continue;
        unsigned slot = image_slot(ne, segment);
        const uint8_t *code = win16_slot_memory(process, slot) + offset;
        uint16_t first = win16_u16(code);
        if (code[2] == 0x90u && (first == 0xd88cu || first == 0x581eu))
            ne->entries[count++] = (uint32_t)win16_selector(slot) << 16u | offset;
    }
    if (count) {
        uint32_t *entries = realloc(ne->entries, count * sizeof(*entries));
        process->instance_prologues = entries ? entries : ne->entries;
        process->instance_prologue_count = count;
        ne->entries = NULL;
    }
}

enum {
    SELFLOAD_VERSION_A0 = 0x3041, SELFLOAD_HEADER_SIZE = 40,
    SELFLOAD_BOOT = 4, SELFLOAD_LOAD_SEGMENT = 8, SELFLOAD_ALLOC = 16,
    SELFLOAD_ENTRY = 20, SELFLOAD_OWNER = 36,
    MODULE_SEGMENT_SIZE = 10, MODULE_SEGMENT_ALLOCATED = 2, MODULE_SEGMENT_LOADED = 4,
    SELFLOAD_FIRST_IMPORT = 0xfe00, SELFLOAD_STACK_TOP = 0xff00
};

struct win16_selfload {
    uint8_t *image;
    size_t image_size;
    uint32_t *entries;
    uint8_t *entry_flags;
    char (*modules)[32];
    uint16_t module, segment_table, segment_count, module_count, current_segment, file;
    uint16_t owner[WIN16_GDT_SLOTS];
    uint8_t movable[WIN16_GDT_SLOTS];
    uint8_t active, started;
};

static uint8_t *selfload_header(const xxemul_win16 *process)
{
    return win16_slot_memory(process, process->selfload->module >> 3u);
}

static uint8_t *selfload_segment(const xxemul_win16 *process, unsigned number)
{
    return selfload_header(process) + process->selfload->segment_table + (number - 1u) * MODULE_SEGMENT_SIZE;
}

static uint32_t selfload_far_pointer(uint16_t selector, uint16_t offset)
{
    return (uint32_t)selector << 16u | offset;
}

uint16_t win16_selfload_register_global(xxemul_win16 *process, uint16_t selector, int movable)
{
    struct win16_selfload *loader = process->selfload;
    unsigned slot = selector >> 3u;
    if (!loader || slot >= WIN16_GDT_SLOTS || selector != win16_selector(slot)) return selector;
    loader->movable[slot] = (uint8_t)(loader->active && movable);
    loader->owner[slot] = 0u;
    return loader->movable[slot] ? (uint16_t)(selector - 1u) : selector;
}

uint16_t win16_selfload_global_handle(const xxemul_win16 *process, uint16_t selector)
{
    const struct win16_selfload *loader = process->selfload;
    unsigned slot = selector >> 3u;
    return loader && slot < WIN16_GDT_SLOTS && loader->movable[slot] && selector == win16_selector(slot) ?
        (uint16_t)(selector - 1u) : selector;
}

uint16_t win16_selfload_global_selector(const xxemul_win16 *process, uint16_t handle)
{
    const struct win16_selfload *loader = process->selfload;
    unsigned slot = handle >> 3u;
    return loader && slot < WIN16_GDT_SLOTS && loader->movable[slot] && handle + 1u == win16_selector(slot) ?
        (uint16_t)(handle + 1u) : handle;
}

uint16_t win16_selfload_module(const xxemul_win16 *process)
{
    return process->selfload ? process->selfload->module : 0u;
}

void win16_selfload_file_closed(xxemul_win16 *process, uint16_t file)
{
    if (process->selfload && process->selfload->file == file) process->selfload->file = UINT16_MAX;
}

void win16_selfload_destroy(xxemul_win16 *process)
{
    struct win16_selfload *loader = process->selfload;
    if (!loader) return;
    free(loader->image);
    free(loader->entries);
    free(loader->entry_flags);
    free(loader->modules);
    free(loader);
    process->selfload = NULL;
}

int win16_selfload_import(xxemul_win16 *process, uint16_t module, uint16_t ordinal, const char *name, uint32_t *value)
{
    const struct win16_selfload *loader = process->selfload;
    unsigned index = module - SELFLOAD_FIRST_IMPORT;
    if (!loader || index >= loader->module_count) return 0;
    uint16_t selector, offset;
    *value = win16_bind_import(process, loader->modules[index], name, ordinal, &selector, &offset) ?
             selfload_far_pointer(selector, offset) : 0u;
    return 1;
}

uint32_t win16_selfload_entry(xxemul_win16 *process, uint16_t module, uint16_t ordinal)
{
    uint32_t result = 0u;
    if (!ordinal || !process->selfload) return 0u;
    if (win16_selfload_import(process, module, ordinal, "", &result)) return result;
    if (module != process->selfload->module) return 0u;
    uint32_t entry = process->selfload->entries[ordinal];
    if (!entry) return 0u;
    uint16_t selector = win16_selfload_global_selector(process, win16_u16(selfload_segment(process, entry >> 16u) + 8u));
    return selector ? selfload_far_pointer(selector, (uint16_t)entry) : 0u;
}

void win16_selfload_set_owner(xxemul_win16 *process, uint16_t handle, uint16_t module)
{
    struct win16_selfload *loader = process->selfload;
    handle = win16_selfload_global_selector(process, handle);
    unsigned slot = handle >> 3u;
    if (!loader || module != loader->module || slot < WIN16_FIRST_IMAGE_SLOT || slot >= WIN16_GDT_SLOTS ||
        handle != win16_selector(slot)) return;
    loader->owner[slot] = module;
}

int win16_selfload_owns_segment(const xxemul_win16 *process, uint16_t handle)
{
    const struct win16_selfload *loader = process->selfload;
    handle = win16_selfload_global_selector(process, handle);
    unsigned slot = handle >> 3u;
    return loader && slot < WIN16_GDT_SLOTS && handle == win16_selector(slot) && loader->owner[slot] == loader->module;
}

uint32_t win16_selfload_patch_code(xxemul_win16 *process, uint16_t handle)
{
    struct win16_selfload *loader = process->selfload;
    uint16_t selector = win16_selfload_global_selector(process, handle);
    if (!win16_selfload_owns_segment(process, handle) || !win16_guest_segment_size(process, selector)) return 0u;
    uint8_t *header = selfload_header(process);
    unsigned autodata = win16_u16(header + 0x0eu);
    if (!autodata || autodata > loader->segment_count) return selfload_far_pointer(selector, handle);
    uint16_t data = win16_selfload_global_selector(process, win16_u16(selfload_segment(process, autodata) + 8u));
    for (unsigned ordinal = 1u; ordinal < NE_ORDINAL_COUNT && data; ++ordinal) {
        uint32_t entry = loader->entries[ordinal];
        if (!entry || win16_selfload_global_selector(process, win16_u16(selfload_segment(process, entry >> 16u) + 8u)) != selector) continue;
        uint32_t address = selfload_far_pointer(selector, (uint16_t)entry);
        uint8_t *code = win16_guest_pointer(process, address, 3u, 0);
        if (!code || code[2] != 0x90u || (win16_u16(code) != 0xd88cu && win16_u16(code) != 0x581eu)) continue;
        if (loader->entry_flags[ordinal] & 2u) {
            code[0] = 0xb8u;
            win16_put16(code + 1u, data);
        } else if ((loader->entry_flags[ordinal] & 1u) && (win16_u16(header + 0x0cu) & NE_MULTIPLE_DATA)) {
            code[0] = code[1] = 0x90u;
        }
    }
    return selfload_far_pointer(selector, handle);
}

static xxemul_status prepare_selfload(xxemul_win16 *process, ne_image *ne, unsigned module_slot)
{
    size_t table = win16_u16(ne->bytes + ne->header + 0x22u);
    size_t table_end = table + ne->segment_count * 8u;
    size_t disk_end = ne->entries_end - ne->header;
    size_t delta = ne->segment_count * 2u;
    if (ne->segment[0].initialized < SELFLOAD_HEADER_SIZE || ne->module_count > 256u || table_end > disk_end ||
        disk_end > WIN16_SEGMENT_SIZE - delta || ne->modules < ne->header + table_end ||
        ne->names < ne->modules + ne->module_count * 2u || ne->entry_table < ne->names)
        return XXEMUL_STATUS_INVALID_IMAGE;
    uint8_t *boot = win16_slot_memory(process, ne->first_slot);
    if (win16_u16(boot) != SELFLOAD_VERSION_A0) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    if (!win16_guest_code(process, win16_u32(boot + SELFLOAD_BOOT)) ||
        !win16_guest_code(process, win16_u32(boot + SELFLOAD_LOAD_SEGMENT))) return XXEMUL_STATUS_INVALID_IMAGE;
    struct win16_selfload *loader = calloc(1u, sizeof(*loader));
    if (!loader) return XXEMUL_STATUS_OUT_OF_MEMORY;
    process->selfload = loader;
    loader->image = malloc(ne->size);
    loader->modules = ne->module_count ? calloc(ne->module_count, sizeof(*loader->modules)) : NULL;
    if (!loader->image || (ne->module_count && !loader->modules)) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(loader->image, ne->bytes, ne->size);
    loader->image_size = ne->size;
    loader->module = win16_selector(module_slot);
    loader->module_count = (uint16_t)ne->module_count;
    loader->segment_count = (uint16_t)ne->segment_count;
    loader->segment_table = (uint16_t)table;
    loader->file = UINT16_MAX;
    loader->active = 1u;
    uint8_t *module = selfload_header(process);
    const uint8_t *disk = ne->bytes + ne->header;
    win16_set_descriptor(process, module_slot, (uint32_t)(disk_end + delta), 0);
    memcpy(module, disk, table);
    for (unsigned i = 0; i < ne->segment_count; ++i) memcpy(selfload_segment(process, i + 1u), disk + table + i * 8u, 8u);
    memcpy(module + table_end + delta, disk + table_end, disk_end - table_end);
    win16_put16(module + 8u, ne->data_segment ? (uint16_t)(table + (ne->data_segment - 1u) * MODULE_SEGMENT_SIZE) : 0u);
    win16_put16(module + 10u, 0u);
    static const unsigned tables[] = {4u, 0x24u, 0x26u, 0x28u, 0x2au};
    for (unsigned i = 0; i < sizeof(tables) / sizeof(*tables); ++i) {
        unsigned offset = win16_u16(disk + tables[i]);
        if (offset >= table_end) win16_put16(module + tables[i], (uint16_t)(offset + delta));
    }
    uint8_t *modules = module + win16_u16(module + 0x28u);
    for (unsigned i = 0; i < ne->module_count; ++i) {
        uint16_t name = win16_u16(ne->bytes + ne->modules + i * 2u);
        if (!read_name(ne, name, loader->modules[i], sizeof(*loader->modules)))
            return XXEMUL_STATUS_INVALID_IMAGE;
        win16_put16(modules + i * 2u, (uint16_t)(SELFLOAD_FIRST_IMPORT + i));
    }
    uint8_t *first = selfload_segment(process, 1u);
    uint16_t first_selector = win16_selector(ne->first_slot);
    uint16_t first_flags = win16_u16(first + 4u);
    win16_put16(first + 4u, first_flags | MODULE_SEGMENT_ALLOCATED | MODULE_SEGMENT_LOADED);
    win16_put16(first + 8u, win16_selfload_register_global(process, first_selector, (first_flags & 0x0010u) != 0u));
    win16_selfload_set_owner(process, first_selector, loader->module);
    static const unsigned offsets[] = {SELFLOAD_ALLOC, SELFLOAD_ENTRY, SELFLOAD_OWNER};
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
        uint16_t selector, offset;
        if (!win16_bind_import(process, "NESELF", "", (uint16_t)(i + 1u), &selector, &offset)) return XXEMUL_STATUS_OUT_OF_MEMORY;
        win16_put32(boot + offsets[i], selfload_far_pointer(selector, offset));
    }
    loader->entries = ne->entries;
    loader->entry_flags = ne->entry_flags;
    ne->entries = NULL;
    ne->entry_flags = NULL;
    return XXEMUL_STATUS_OK;
}

static xxemul_status enter_win16_application(xxemul_win16 *process, uint16_t cs, uint16_t ip, uint16_t ss,
                                            uint16_t preferred_sp, uint16_t data, uint16_t heap)
{
    uint32_t stack_limit = win16_guest_segment_size(process, ss);
    uint32_t data_limit = data ? win16_guest_segment_size(process, data) : 0u;
    if (!stack_limit || (data && (!data_limit || heap > data_limit)) || !win16_guest_code(process, selfload_far_pointer(cs, ip)))
        return XXEMUL_STATUS_INVALID_IMAGE;
    uint32_t top = preferred_sp ? preferred_sp : stack_limit - (ss == data ? heap : 0u);
    if (!preferred_sp) top &= ~UINT32_C(1);
    if (top == WIN16_SEGMENT_SIZE) top -= 2u;
    if (top < 4u || top > stack_limit) return XXEMUL_STATUS_INVALID_IMAGE;
    uint8_t *frame = win16_guest_pointer(process, selfload_far_pointer(ss, (uint16_t)(top - 4u)), 4u, 1);
    if (!frame) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!data) data = win16_selector(WIN16_STACK_SLOT);
    if (!win16_load_register(process, XXEMUL_X86_CS, cs) || !win16_load_register(process, XXEMUL_X86_SS, ss) ||
        !win16_load_register(process, XXEMUL_X86_DS, data) ||
        !win16_load_register(process, XXEMUL_X86_ES, win16_selector(WIN16_PSP_SLOT)) ||
        !win16_load_register(process, XXEMUL_X86_FS, 0u) || !win16_load_register(process, XXEMUL_X86_GS, 0u))
        return XXEMUL_STATUS_INVALID_IMAGE;
    process->instance_slot = data >> 3u;
    process->stack_top = (uint16_t)top;
    process->heap_start = process->local_next = (uint16_t)(data_limit - heap);
    process->heap_limit = heap ? (uint16_t)(data_limit - 1u) : 0u;
    win16_put16(frame, 0u);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    xxemul_x86_state *state = &process->cpu->x86;
    memset(state->gpr, 0, sizeof(state->gpr));
    state->ip = ip;
    state->flags = 0x202u;
    state->gpr[XXEMUL_X86_RSP] = top - 4u;
    state->gpr[XXEMUL_X86_RBX] = process->stack_size;
    state->gpr[XXEMUL_X86_RCX] = heap;
    state->gpr[XXEMUL_X86_RDI] = data;
    return XXEMUL_STATUS_OK;
}

static xxemul_status call_selfload(xxemul_win16 *process, uint32_t procedure, uint16_t segment)
{
    struct win16_selfload *loader = process->selfload;
    if (!win16_guest_code(process, procedure)) return XXEMUL_STATUS_INVALID_IMAGE;
    if (loader->file == UINT16_MAX) {
        for (unsigned index = WIN16_MAX_FILES - 1u; index >= 3u; --index) {
            if (process->files[index]) continue;
            process->files[index] = xx_io_buffer_open_memory(loader->image, loader->image_size, 4096u);
            if (!process->files[index]) return XXEMUL_STATUS_OUT_OF_MEMORY;
            loader->file = (uint16_t)index;
            break;
        }
        if (loader->file == UINT16_MAX) return XXEMUL_STATUS_OUT_OF_MEMORY;
    } else if (xx_io_seek(process->files[loader->file], 0, SEEK_SET) != 0) return XXEMUL_STATUS_IO_ERROR;
    uint16_t stack = win16_selector(WIN16_STACK_SLOT);
    unsigned bytes = segment ? 10u : 8u;
    uint8_t *frame = win16_slot_memory(process, WIN16_STACK_SLOT) + SELFLOAD_STACK_TOP - bytes;
    win16_put16(frame, WIN16_SELFLOAD_RETURN_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    win16_put16(frame + bytes - 2u, loader->module);
    win16_put16(frame + bytes - 4u, loader->file);
    if (segment) win16_put16(frame + 4u, segment);
    if (!win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(procedure >> 16u)) ||
        !win16_load_register(process, XXEMUL_X86_SS, stack) || !win16_load_register(process, XXEMUL_X86_DS, loader->module) ||
        !win16_load_register(process, XXEMUL_X86_ES, win16_selector(WIN16_PSP_SLOT))) return XXEMUL_STATUS_INVALID_IMAGE;
    xxemul_x86_state *state = &process->cpu->x86;
    state->ip = (uint16_t)procedure;
    state->gpr[XXEMUL_X86_RSP] = SELFLOAD_STACK_TOP - bytes;
    state->flags = 0x202u;
    return XXEMUL_STATUS_OK;
}

int win16_selfload_active(const xxemul_win16 *process)
{
    return process->selfload && process->selfload->active;
}

int win16_selfload_step(xxemul_win16 *process, xxemul_status *status)
{
    struct win16_selfload *loader = process->selfload;
    if (!loader || !loader->active) return 0;
    const uint8_t *boot = win16_slot_memory(process, WIN16_FIRST_IMAGE_SLOT);
    if (!loader->started) {
        loader->started = 1u;
        *status = call_selfload(process, win16_u32(boot + SELFLOAD_BOOT), 0u);
        return 1;
    }
    const xxemul_x86_state *state = &process->cpu->x86;
    if (state->segment[XXEMUL_X86_CS] != win16_selector(WIN16_GATE_SLOT) || state->ip != WIN16_SELFLOAD_RETURN_GATE) return 0;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (state->segment[XXEMUL_X86_SS] != win16_selector(WIN16_STACK_SLOT) || (uint16_t)state->gpr[XXEMUL_X86_RSP] != SELFLOAD_STACK_TOP)
        return 1;
    if (loader->current_segment) {
        uint16_t handle = (uint16_t)state->gpr[XXEMUL_X86_RAX];
        if (!win16_guest_segment_size(process, win16_selfload_global_selector(process, handle))) return 1;
        uint8_t *segment = selfload_segment(process, loader->current_segment);
        win16_put16(segment + 8u, handle);
        win16_put16(segment + 4u, win16_u16(segment + 4u) | MODULE_SEGMENT_ALLOCATED | MODULE_SEGMENT_LOADED);
    } else loader->current_segment = 1u;
    while (++loader->current_segment <= loader->segment_count) {
        const uint8_t *segment = selfload_segment(process, loader->current_segment);
        if (!win16_u16(segment) || (win16_u16(segment + 4u) & MODULE_SEGMENT_LOADED)) continue;
        *status = call_selfload(process, win16_u32(boot + SELFLOAD_LOAD_SEGMENT), loader->current_segment);
        return 1;
    }
    if (loader->file != UINT16_MAX) {
        (void)xx_io_close(process->files[loader->file]);
        process->files[loader->file] = NULL;
        loader->file = UINT16_MAX;
    }
    const uint8_t *module = selfload_header(process);
    unsigned code = win16_u16(module + 0x16u), stack = win16_u16(module + 0x1au), data = win16_u16(module + 0x0eu);
    if (!stack) stack = data;
    if (!code || code > loader->segment_count || stack > loader->segment_count || data > loader->segment_count) return 1;
    uint16_t cs = win16_selfload_global_selector(process, win16_u16(selfload_segment(process, code) + 8u));
    uint16_t ss = stack ? win16_selfload_global_selector(process, win16_u16(selfload_segment(process, stack) + 8u)) : win16_selector(WIN16_STACK_SLOT);
    uint16_t ds = data ? win16_selfload_global_selector(process, win16_u16(selfload_segment(process, data) + 8u)) : 0u;
    if (data && !ds) return 1;
    *status = enter_win16_application(process, cs, win16_u16(module + 0x14u), ss, win16_u16(module + 0x18u),
                                      ds, win16_u16(module + 0x10u));
    loader->active = *status != XXEMUL_STATUS_OK;
    return 1;
}

void win16_ne_unmap_library(xxemul_win16 *process, win16_library *library)
{
    for (unsigned i = 0; i < library->segment_count; ++i) {
        unsigned slot = library->first_slot + i;
        win16_set_descriptor(process, slot, 0u, 0);
        memset(win16_slot_memory(process, slot), 0, WIN16_SEGMENT_SIZE);
    }
    library->first_slot = library->segment_count = 0u;
    library->data_selector = library->init_selector = library->init_ip = 0u;
    library->heap_size = library->heap_start = library->heap_limit = 0u;
    while (library->export_names) {
        win16_library_export_name *entry = library->export_names;
        library->export_names = entry->next;
        free(entry);
    }
    free(library->exports);
    library->exports = NULL;
    xxemul_win16_resources_free(library->resources);
    library->resources = NULL;
}

xxemul_status win16_ne_map_library(xxemul_win16 *process, const uint8_t *image, size_t size, win16_library *library)
{
    if (!process || !image || !library || library->segment_count || library->exports || library->export_names || library->resources)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    ne_image ne = {0};
    xxemul_status status = read_image(&ne, image, size, 1);
    if (status != XXEMUL_STATUS_OK) return status;
    ne.first_slot = free_library_slots(process, ne.segment_count);
    if (!ne.first_slot) return XXEMUL_STATUS_OUT_OF_MEMORY;

    const uint8_t *header = image + ne.header;
    const size_t resident = ne.header + win16_u16(header + 0x26u);
    const size_t nonresident = win16_u32(header + 0x2cu);
    const size_t nonresident_size = win16_u16(header + 0x20u);
    size_t import_count = process->import_count;
    ne.entries = calloc(NE_ORDINAL_COUNT, sizeof(*ne.entries));
    ne.entry_flags = calloc(NE_ORDINAL_COUNT, sizeof(*ne.entry_flags));
    status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!ne.entries || !ne.entry_flags) goto fail;
    status = XXEMUL_STATUS_INVALID_IMAGE;
    if (!read_entries(&ne) || resident < ne.header + NE_HEADER_SIZE ||
        !within(size, nonresident, nonresident_size)) goto fail;
    status = read_library_names(&ne, library, resident, ne.modules, 1);
    if (status != XXEMUL_STATUS_OK) goto fail;
    if (nonresident_size) {
        status = read_library_names(&ne, library, nonresident, nonresident + nonresident_size, 0);
        if (status != XXEMUL_STATUS_OK) goto fail;
    }
    status = xxemul_win16_resources_read(image, size, ne.header, &library->resources);
    if (status != XXEMUL_STATUS_OK) goto fail;

    library->first_slot = ne.first_slot;
    library->segment_count = ne.segment_count;
    if (ne.data_segment) {
        library->data_selector = win16_selector(image_slot(&ne, ne.data_segment));
        library->heap_size = ne.heap;
        if (ne.heap) {
            uint32_t allocated = ne.segment[ne.data_segment - 1u].allocated;
            library->heap_start = (uint16_t)(allocated - ne.heap);
            library->heap_limit = (uint16_t)(allocated - 1u);
        }
    }
    if (ne.cs) {
        library->init_selector = win16_selector(image_slot(&ne, ne.cs));
        library->init_ip = ne.ip;
    }
    status = map_segments(process, &ne);
    if (status != XXEMUL_STATUS_OK) goto fail;
    fix_library_prologues(process, &ne, library->data_selector);
    status = apply_relocations(process, &ne);
    if (status != XXEMUL_STATUS_OK) goto fail;
    for (unsigned ordinal = 1u; ordinal < NE_ORDINAL_COUNT; ++ordinal) {
        uint32_t entry = ne.entries[ordinal];
        ne.entries[ordinal] = (entry && (ne.entry_flags[ordinal] & 1u)) ?
            (uint32_t)win16_selector(image_slot(&ne, entry >> 16u)) << 16u | (uint16_t)entry : 0u;
    }
    library->exports = ne.entries;
    free(ne.entry_flags);
    return XXEMUL_STATUS_OK;

fail:
    process->import_count = import_count;
    free(ne.entries);
    free(ne.entry_flags);
    win16_ne_unmap_library(process, library);
    library->name[0] = 0;
    return status;
}

xxemul *xxemul_load_win16_ne(const uint8_t *image, size_t size, xxemul_status *status)
{
    ne_image ne = {0};
    xxemul *cpu = NULL;
    xxemul_win16 *process = NULL;
    *status = read_image(&ne, image, size, 0);
    if (*status != XXEMUL_STATUS_OK) return NULL;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    ne.first_slot = WIN16_FIRST_IMAGE_SLOT;
    const uint8_t *header = image + ne.header;
    const unsigned data_segment = ne.data_segment, cs = ne.cs, ss = ne.ss;
    const uint16_t ip = ne.ip, heap = ne.heap, stack = ne.stack;
    uint16_t sp;
    ne.entries = calloc(NE_ORDINAL_COUNT, sizeof(*ne.entries));
    ne.entry_flags = calloc(NE_ORDINAL_COUNT, sizeof(*ne.entry_flags));
    if (!ne.entries || !ne.entry_flags) { *status = XXEMUL_STATUS_OUT_OF_MEMORY; goto fail; }
    if (!read_entries(&ne)) goto fail;
    unsigned dynamic = WIN16_FIRST_IMAGE_SLOT + ne.segment_count + ne.self_loading;
    cpu = xxemul_create_empty(XXEMUL_ARCH_X86, XXEMUL_MODE_X86_16, 0u,
                              (dynamic + WIN16_DYNAMIC_SEGMENTS) * WIN16_SEGMENT_SIZE, status);
    if (!cpu) goto fail;
    process = calloc(1u, sizeof(*process));
    if (!process) { *status = XXEMUL_STATUS_OUT_OF_MEMORY; goto fail; }
    cpu->win16 = process;
    process->cpu = cpu;
    process->first_dynamic_slot = dynamic;
    process->instance_slot = data_segment && !ne.self_loading ? image_slot(&ne, data_segment) : WIN16_STACK_SLOT;
    process->resource_status = xxemul_win16_resources_read(image, size, ne.header, &process->resources);
    if (process->resource_status == XXEMUL_STATUS_OUT_OF_MEMORY) { *status = process->resource_status; goto fail; }
    size_t names = ne.header + win16_u16(header + 0x26u);
    if (names < ne.modules && within(ne.modules, names, 1u)) {
        unsigned length = image[names];
        if (length && within(ne.modules, names + 1u, length + 2u) && !win16_u16(image + names + 1u + length))
            memcpy(process->module_name, image + names + 1u, length);
    }
    process->stack_size = stack;
    process->exit_code = -1;
    cpu->dos_mode = 1; /* Select the x86 segmented CPU path, without DOS device services. */
    cpu->dos_cr0 = 0x11u;
    cpu->dos_port_92 = 2u;
    cpu->dos_gdtr_base = WIN16_GDT_BASE;
    cpu->dos_gdtr_limit = WIN16_GDT_SLOTS * 8u - 1u;
    win16_set_descriptor(process, WIN16_GATE_SLOT, WIN16_SEGMENT_SIZE, 1);
    memset(win16_slot_memory(process, WIN16_GATE_SLOT), 0xcc, WIN16_SEGMENT_SIZE);
    win16_slot_memory(process, WIN16_GATE_SLOT)[WIN16_UNHOOKED_EMS_GATE] = 0xcfu; /* IRET */
    win16_set_descriptor(process, WIN16_PSP_SLOT, 256u, 0);
    win16_set_descriptor(process, WIN16_ENV_SLOT, 1024u, 0);
    win16_set_descriptor(process, WIN16_STACK_SLOT, WIN16_SEGMENT_SIZE, 0);
    *status = map_segments(process, &ne);
    if (*status != XXEMUL_STATUS_OK) goto fail;
    /* Self-loaders start in their boot routine and supply CS:IP later. */
    if (!ne.self_loading && ip >= ne.segment[cs - 1u].initialized) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        goto fail;
    }
    *status = apply_relocations(process, &ne);
    if (*status != XXEMUL_STATUS_OK) goto fail;
    if (ne.self_loading) {
        *status = prepare_selfload(process, &ne, dynamic - 1u);
        if (*status != XXEMUL_STATUS_OK) goto fail;
        uint32_t boot = win16_u32(win16_slot_memory(process, WIN16_FIRST_IMAGE_SLOT) + SELFLOAD_BOOT);
        if (!win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(boot >> 16u)) ||
            !win16_load_register(process, XXEMUL_X86_SS, win16_selector(WIN16_STACK_SLOT))) {
            *status = XXEMUL_STATUS_INVALID_IMAGE;
            goto fail;
        }
        cpu->x86.ip = (uint16_t)boot;
        cpu->x86.gpr[XXEMUL_X86_RSP] = SELFLOAD_STACK_TOP;
        return cpu;
    }
    save_application_prologues(process, &ne);
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    sp = (uint16_t)stack_pointer(&ne);
    if (sp < 4u) goto fail;
    process->stack_top = sp;
    process->heap_start = process->local_next =
        data_segment ? (uint16_t)(ne.segment[data_segment - 1u].allocated - heap) : 0u;
    process->heap_limit = data_segment && heap ? (uint16_t)(ne.segment[data_segment - 1u].allocated - 1u) : 0u;
    const unsigned stack_slot = ss ? image_slot(&ne, ss) : WIN16_STACK_SLOT;
    if (!win16_load_register(process, XXEMUL_X86_CS, win16_selector(image_slot(&ne, cs))) ||
        !win16_load_register(process, XXEMUL_X86_SS, win16_selector(stack_slot)) ||
        !win16_load_register(process, XXEMUL_X86_DS, win16_selector(process->instance_slot)) ||
        !win16_load_register(process, XXEMUL_X86_ES, win16_selector(WIN16_PSP_SLOT)) ||
        !win16_load_register(process, XXEMUL_X86_FS, 0u) || !win16_load_register(process, XXEMUL_X86_GS, 0u)) goto fail;
    uint8_t *return_frame = win16_slot_memory(process, stack_slot) + sp - 4u;
    win16_put16(return_frame, 0u);
    win16_put16(return_frame + 2u, win16_selector(WIN16_GATE_SLOT));
    cpu->x86.ip = ip;
    cpu->x86.flags = 0x202u;
    cpu->x86.gpr[XXEMUL_X86_RSP] = sp - 4u;
    cpu->x86.gpr[XXEMUL_X86_RBX] = stack;
    cpu->x86.gpr[XXEMUL_X86_RCX] = heap;
    cpu->x86.gpr[XXEMUL_X86_RDI] = win16_selector(process->instance_slot);
    free(ne.entry_flags);
    free(ne.entries);
    *status = XXEMUL_STATUS_OK;
    return cpu;

fail:
    free(ne.entry_flags);
    free(ne.entries);
    xxemul_destroy(cpu);
    return NULL;
}
