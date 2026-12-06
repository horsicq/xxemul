/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"

#include <stdlib.h>
#include <string.h>

enum {
    NE_HEADER_SIZE = 64,
    NE_MAX_SEGMENTS = 254,
    NE_DATA = 0x0001,
    NE_ITERATED = 0x0008,
    NE_RELOCATIONS = 0x0100,
    NE_32BIT_SEGMENT = 0x2000,
    NE_UNSUPPORTED_MODULE = 0xa810 /* DLL, linker error, self-loading, or Win32 */
};

typedef struct ne_segment {
    uint32_t minimum, length, allocated;
    uint16_t flags;
    size_t file_offset;
} ne_segment;

typedef struct ne_image {
    const uint8_t *bytes;
    size_t size, header, names, names_end, modules;
    size_t entry_table, entries_end;
    unsigned segment_count, module_count;
    ne_segment segment[NE_MAX_SEGMENTS];
    uint32_t *entries;
} ne_image;

static int within(size_t total, size_t offset, size_t count)
{
    return offset <= total && count <= total - offset;
}

static unsigned image_slot(unsigned segment)
{
    return WIN16_FIRST_IMAGE_SLOT + segment - 1u;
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
        if (at >= ne->entries_end || count > 65536u - ordinal) return 0;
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
        for (unsigned j = 0; j < repeat; ++j, to += width) memcpy(out + to, source + at, width);
        at += width;
    }
    *written = to;
    return 1;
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
        *selector = win16_selector(image_slot(segment));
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

static xxemul_status relocate_x87(uint8_t *data, size_t initialized, const uint8_t *record)
{
    enum { NE_X87_UNPREFIXED = 5, NE_X87_WAIT = 6 };
    static const uint8_t override_prefix[] = {0x3e, 0x36, 0x2e, 0x26}; /* DS, SS, CS, ES. */
    const uint16_t fixup = win16_u16(record + 4u);
    const uint16_t source = win16_u16(record + 2u);
    if ((record[0] & 0x7fu) != 5u || record[1] != 7u || win16_u16(record + 6u) ||
        !fixup || fixup > NE_X87_WAIT) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    const size_t width = fixup == NE_X87_WAIT ? 2u : fixup == NE_X87_UNPREFIXED ? 3u : 4u;
    if (!within(initialized, source, width)) return XXEMUL_STATUS_INVALID_IMAGE;
    uint8_t *place = data + source;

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
    uint8_t *data = win16_slot_memory(process, image_slot(index + 1u));
    for (unsigned i = 0; i < count; ++i, at += 8u) {
        const uint8_t *record = ne->bytes + at;
        if ((record[1] & 3u) == 3u) {
            if (!*budget) return XXEMUL_STATUS_INVALID_IMAGE;
            --*budget;
            xxemul_status status = relocate_x87(data, initialized, record);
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
            size_t need = !additive && width < 2u ? 2u : width;
            if (!*budget || !within(initialized, source, need)) return XXEMUL_STATUS_INVALID_IMAGE;
            --*budget;
            uint8_t *place = data + source;
            uint16_t next = additive ? 0xffffu : win16_u16(place);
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

xxemul *xxemul_load_win16_ne(const uint8_t *image, size_t size, xxemul_status *status)
{
    ne_image ne = {0};
    xxemul *cpu = NULL;
    xxemul_win16 *process = NULL;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (size < 64u || memcmp(image, "MZ", 2u)) return NULL;
    ne.header = win16_u32(image + 0x3cu);
    if (ne.header < 64u || !within(size, ne.header, NE_HEADER_SIZE) || memcmp(image + ne.header, "NE", 2u)) return NULL;
    const uint8_t *header = image + ne.header;
    if (header[0x36u] != 2u || (win16_u16(header + 0x0cu) & NE_UNSUPPORTED_MODULE)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
        return NULL;
    }
    ne.bytes = image;
    ne.size = size;
    ne.segment_count = win16_u16(header + 0x1cu);
    ne.module_count = win16_u16(header + 0x1eu);
    size_t segment_table = ne.header + win16_u16(header + 0x22u);
    ne.modules = ne.header + win16_u16(header + 0x28u);
    ne.names = ne.header + win16_u16(header + 0x2au);
    ne.entry_table = ne.header + win16_u16(header + 4u);
    uint16_t entry_length = win16_u16(header + 6u);
    ne.entries_end = ne.entry_table + entry_length;
    size_t names_end = ne.entry_table > ne.names ? ne.entry_table : size;
    unsigned shift = win16_u16(header + 0x32u);
    if (!shift) shift = 9u;
    unsigned data_segment = win16_u16(header + 0x0eu), cs = win16_u16(header + 0x16u), ss = win16_u16(header + 0x1au);
    uint16_t ip = win16_u16(header + 0x14u), sp = win16_u16(header + 0x18u);
    uint16_t heap = win16_u16(header + 0x10u), stack = win16_u16(header + 0x12u);
    if (!ss) ss = data_segment;
    if (!ne.segment_count || ne.segment_count > NE_MAX_SEGMENTS || !cs || cs > ne.segment_count || ss > ne.segment_count ||
        data_segment > ne.segment_count || shift > 16u || segment_table < ne.header + NE_HEADER_SIZE ||
        !within(size, segment_table, ne.segment_count * 8u) || !within(size, ne.modules, ne.module_count * 2u) ||
        !within(size, ne.entry_table, entry_length) || ne.names > size) return NULL;
    for (unsigned i = 0; i < ne.segment_count; ++i) {
        ne_segment *segment = &ne.segment[i];
        const uint8_t *record = image + segment_table + i * 8u;
        segment->minimum = win16_u16(record + 6u);
        if (!segment->minimum) segment->minimum = WIN16_SEGMENT_SIZE;
        segment->flags = win16_u16(record + 4u);
        segment->file_offset = (size_t)win16_u16(record) << shift;
        if (segment->file_offset) {
            segment->length = win16_u16(record + 2u);
            if (!segment->length) segment->length = segment->minimum;
            if (!within(size, segment->file_offset, segment->length)) return NULL;
            if (segment->file_offset < names_end) names_end = segment->file_offset;
        } else if (segment->flags & (NE_ITERATED | NE_RELOCATIONS)) return NULL;
        if (segment->flags & NE_32BIT_SEGMENT) {
            *status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
            return NULL;
        }
        segment->allocated = segment->minimum;
        if (!(segment->flags & NE_ITERATED) && segment->length > segment->allocated) segment->allocated = segment->length;
        if (i + 1u == ss) {
            if (!sp && segment->allocated + stack > WIN16_SEGMENT_SIZE) return NULL;
            if (sp > segment->allocated) segment->allocated = sp;
            else if (!sp) segment->allocated += stack;
        }
        if (i + 1u == data_segment) segment->allocated += heap;
        if (segment->allocated > WIN16_SEGMENT_SIZE) return NULL;
    }
    ne.names_end = names_end;
    if ((ne.module_count && ne.names >= ne.names_end) || (ne.segment[cs - 1u].flags & NE_DATA) ||
        ip >= ne.segment[cs - 1u].allocated || (ss && !(ne.segment[ss - 1u].flags & NE_DATA)) ||
        (data_segment && !(ne.segment[data_segment - 1u].flags & NE_DATA))) return NULL;
    ne.entries = calloc(65536u, sizeof(*ne.entries));
    if (!ne.entries) { *status = XXEMUL_STATUS_OUT_OF_MEMORY; return NULL; }
    if (!read_entries(&ne)) goto fail;
    unsigned dynamic = WIN16_FIRST_IMAGE_SLOT + ne.segment_count;
    cpu = xxemul_create_empty(XXEMUL_ARCH_X86, XXEMUL_MODE_X86_16, 0u,
                              (dynamic + WIN16_DYNAMIC_SEGMENTS) * WIN16_SEGMENT_SIZE, status);
    if (!cpu) goto fail;
    process = calloc(1u, sizeof(*process));
    if (!process) { *status = XXEMUL_STATUS_OUT_OF_MEMORY; goto fail; }
    cpu->win16 = process;
    process->cpu = cpu;
    process->first_dynamic_slot = dynamic;
    process->instance_slot = data_segment ? image_slot(data_segment) : WIN16_STACK_SLOT;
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
    size_t budget = (size_t)ne.segment_count * WIN16_SEGMENT_SIZE;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    for (unsigned i = 0; i < ne.segment_count; ++i) {
        const ne_segment *segment = &ne.segment[i];
        win16_set_descriptor(process, image_slot(i + 1u), segment->allocated, !(segment->flags & NE_DATA));
        if (!segment->file_offset) continue;
        uint8_t *destination = win16_slot_memory(process, image_slot(i + 1u));
        size_t initialized = segment->length;
        if (segment->flags & NE_ITERATED) {
            if (!unpack_iterations(destination, segment->allocated, image + segment->file_offset, segment->length, &initialized)) goto fail;
        } else memcpy(destination, image + segment->file_offset, segment->length);
        if (segment->flags & NE_RELOCATIONS) {
            xxemul_status relocated = relocate_segment(process, &ne, i, initialized, &budget);
            if (relocated != XXEMUL_STATUS_OK) { *status = relocated; goto fail; }
        }
    }
    if (!sp) {
        uint32_t top = ss ? ne.segment[ss - 1u].allocated - (ss == data_segment ? heap : 0u) : 0xfffcu;
        sp = (uint16_t)(top & ~UINT32_C(1));
        if (!sp && top == WIN16_SEGMENT_SIZE) sp = 0xfffeu;
    }
    if (sp < 4u) goto fail;
    process->stack_top = sp;
    process->heap_start = process->local_next =
        data_segment ? (uint16_t)(ne.segment[data_segment - 1u].allocated - heap) : 0u;
    process->heap_limit = data_segment && heap ? (uint16_t)(ne.segment[data_segment - 1u].allocated - 1u) : 0u;
    const unsigned stack_slot = ss ? image_slot(ss) : WIN16_STACK_SLOT;
    if (!win16_load_register(process, XXEMUL_X86_CS, win16_selector(image_slot(cs))) ||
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
    free(ne.entries);
    *status = XXEMUL_STATUS_OK;
    return cpu;

fail:
    free(ne.entries);
    xxemul_destroy(cpu);
    return NULL;
}
