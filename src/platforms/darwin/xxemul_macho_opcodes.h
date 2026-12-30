/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The rebase and bind opcode streams of LC_DYLD_INFO[_ONLY], which programs for
 * systems older than macOS 12 carry in place of chained fixups. Pointers of 64
 * bits only. Included by xxemul_macho.c after xxemul_macho_fixups.h. */
#ifndef XXEMUL_MACHO_OPCODES_H
#define XXEMUL_MACHO_OPCODES_H

#define MACHO_OPCODE_STORES 4000000u /* a stream may name one place again and again */

typedef struct macho_opcodes {
    xxemul *emulator;
    const uint8_t *image;
    const xxemul_macho_linkedit *linkedit;
    const xx_macho *macho;
    int64_t slide;
    const uint8_t *next, *end;
    const xx_macho_segment *segment;
    uint64_t offset; /* in the segment; wraps, as dyld's does */
    uint32_t stores;
} macho_opcodes;

static int macho_uleb(macho_opcodes *o, uint64_t *value)
{
    unsigned shift = 0u;
    *value = 0u;
    while (o->next < o->end) {
        const uint8_t byte = *o->next++;
        if (shift >= 64u ? (byte & 0x7fu) != 0u : shift == 63u && (byte & 0x7eu)) return 0;
        if (shift < 64u) *value |= (uint64_t)(byte & 0x7fu) << shift;
        if (!(byte & 0x80u)) return 1;
        shift += 7u;
    }
    return 0;
}

static int macho_sleb(macho_opcodes *o, int64_t *value)
{
    uint64_t bits = 0u;
    unsigned shift = 0u;
    while (o->next < o->end) {
        const uint8_t byte = *o->next++;
        if (shift < 64u) bits |= (uint64_t)(byte & 0x7fu) << shift;
        shift += 7u;
        if (!(byte & 0x80u)) {
            if ((byte & 0x40u) && shift < 64u) bits |= UINT64_MAX << shift;
            *value = bits <= INT64_MAX ? (int64_t)bits : -1 - (int64_t)(UINT64_MAX - bits);
            return 1;
        }
        if (shift > 70u) return 0;
    }
    return 0;
}

static int macho_opcode_segment(macho_opcodes *o, unsigned index)
{
    if (index >= xx_macho_get_number_of_segments(o->macho)) return 0;
    o->segment = xx_macho_get_segment(o->macho, index);
    return o->segment != NULL && !xxemul_macho_is_pagezero(o->segment) && macho_uleb(o, &o->offset);
}

/* Where the pointer at the current offset is in memory. */
static int macho_opcode_place(macho_opcodes *o, uint64_t *location)
{
    if (o->segment == NULL || ++o->stores > MACHO_OPCODE_STORES || o->offset > o->segment->virtual_size || 8u > o->segment->virtual_size - o->offset) return 0;
    return macho_add_signed(o->segment->virtual_address + o->offset, o->slide, location) == XXEMUL_STATUS_OK;
}

static int macho_opcode_rebase(macho_opcodes *o, uint64_t count, uint64_t skip)
{
    while (count--) {
        uint64_t location, value;
        if (!macho_opcode_place(o, &location) || xxemul_load_integer(o->emulator, location, 8u, &value) != XXEMUL_STATUS_OK ||
            macho_add_signed(value, o->slide, &value) != XXEMUL_STATUS_OK || !macho_rebase_target(o->macho, value, o->slide) ||
            xxemul_store_integer(o->emulator, location, 8u, value) != XXEMUL_STATUS_OK)
            return 0;
        o->offset += 8u + skip;
    }
    return 1;
}

static xxemul_status macho_rebase_stream(macho_opcodes *o)
{
    uint64_t count, skip;
    while (o->next < o->end) {
        const uint8_t opcode = *o->next & 0xf0u, immediate = *o->next & 0x0fu;
        ++o->next;
        switch (opcode) {
            case 0x00: return XXEMUL_STATUS_OK;
            case 0x10:
                if (immediate != 1u) return XXEMUL_STATUS_UNSUPPORTED_IMAGE; /* i386's text relocations */
                break;
            case 0x20:
                if (!macho_opcode_segment(o, immediate)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0x30:
                if (!macho_uleb(o, &skip)) return XXEMUL_STATUS_INVALID_IMAGE;
                o->offset += skip;
                break;
            case 0x40: o->offset += immediate * 8u; break;
            case 0x50:
                if (!macho_opcode_rebase(o, immediate, 0u)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0x60:
                if (!macho_uleb(o, &count) || !macho_opcode_rebase(o, count, 0u)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0x70:
                if (!macho_uleb(o, &skip) || !macho_opcode_rebase(o, 1u, skip)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0x80:
                if (!macho_uleb(o, &count) || !macho_uleb(o, &skip) || !macho_opcode_rebase(o, count, skip)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            default: return XXEMUL_STATUS_INVALID_IMAGE;
        }
    }
    return XXEMUL_STATUS_OK;
}

enum macho_bind_kind { MACHO_BIND, MACHO_BIND_WEAK, MACHO_BIND_LAZY };

static xxemul_status macho_bind_stream(macho_opcodes *o, enum macho_bind_kind kind)
{
    const char *name = NULL;
    uint64_t target = 0u, count, skip;
    int64_t addend = 0;
    int ordinal = 0, resolved = 0, present = 0;
    xxemul_status status;
    while (o->next < o->end) {
        const uint8_t opcode = *o->next & 0xf0u, immediate = *o->next & 0x0fu;
        ++o->next;
        count = 0u;
        skip = 0u;
        switch (opcode) {
            case 0x00:
                if (kind != MACHO_BIND_LAZY) return XXEMUL_STATUS_OK;
                break; /* ends one symbol there; zeros pad the stream */
            case 0x10: ordinal = immediate; resolved = 0; break;
            case 0x20:
                if (!macho_uleb(o, &skip) || skip > INT32_MAX) return XXEMUL_STATUS_INVALID_IMAGE;
                ordinal = (int)skip;
                resolved = 0;
                break;
            case 0x30: ordinal = immediate ? (int)immediate - 16 : 0; resolved = 0; break;
            case 0x40: {
                const uint8_t *zero = memchr(o->next, 0, (size_t)(o->end - o->next));
                if (zero == NULL || zero == o->next) return XXEMUL_STATUS_INVALID_IMAGE;
                name = (const char *)o->next;
                o->next = zero + 1;
                resolved = 0;
                break;
            }
            case 0x50:
                if (immediate != 1u) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
                break;
            case 0x60:
                if (!macho_sleb(o, &addend)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0x70:
                if (!macho_opcode_segment(o, immediate)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0x80:
                if (!macho_uleb(o, &skip)) return XXEMUL_STATUS_INVALID_IMAGE;
                o->offset += skip;
                break;
            case 0x90: count = 1u; break;
            case 0xa0:
                count = 1u;
                if (!macho_uleb(o, &skip)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0xb0:
                count = 1u;
                skip = immediate * 8u;
                break;
            case 0xc0:
                if (!macho_uleb(o, &count) || !macho_uleb(o, &skip)) return XXEMUL_STATUS_INVALID_IMAGE;
                break;
            case 0xd0: return XXEMUL_STATUS_UNSUPPORTED_IMAGE; /* arm64e's threaded binds */
            default: return XXEMUL_STATUS_INVALID_IMAGE;
        }
        if (count && !resolved) {
            if (name == NULL) return XXEMUL_STATUS_INVALID_IMAGE;
            if (kind == MACHO_BIND_WEAK) {
                /* Only a definition in the program itself replaces what the plain binding gave. */
                status = macho_defined_symbol(o->image, o->linkedit, o->macho, name, &target, &present);
                if (status == XXEMUL_STATUS_OK && present) status = macho_add_signed(target, o->slide, &target);
            } else {
                status = macho_import_address(o->emulator, o->image, o->linkedit, o->macho, name, ordinal, o->slide, &target);
                present = 1;
            }
            if (status != XXEMUL_STATUS_OK) return status;
            resolved = 1;
        }
        while (count--) {
            uint64_t location, value;
            if (!macho_opcode_place(o, &location) || macho_add_signed(target, addend, &value) != XXEMUL_STATUS_OK ||
                (present && xxemul_store_integer(o->emulator, location, 8u, value) != XXEMUL_STATUS_OK))
                return XXEMUL_STATUS_INVALID_IMAGE;
            o->offset += 8u + skip;
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status macho_opcode_fixups(xxemul *emulator, const uint8_t *image, const xxemul_macho_linkedit *linkedit, const xx_macho *macho, int64_t slide)
{
    unsigned stream;
    for (stream = 0u; stream < 4u; ++stream) { /* rebase, bind, weak, lazy */
        macho_opcodes o;
        xxemul_status status;
        if (!linkedit->streams[stream].size) continue;
        memset(&o, 0, sizeof(o));
        o.emulator = emulator;
        o.image = image;
        o.linkedit = linkedit;
        o.macho = macho;
        o.slide = slide;
        o.next = image + linkedit->streams[stream].offset;
        o.end = o.next + linkedit->streams[stream].size;
        status = stream == 0u ? macho_rebase_stream(&o) : macho_bind_stream(&o, stream == 1u ? MACHO_BIND : stream == 2u ? MACHO_BIND_WEAK : MACHO_BIND_LAZY);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

/* Hand the functions to run before main to the process; the pointers are bound by now. */
static xxemul_status macho_initializers(xxemul *emulator, const uint8_t *image, uint64_t header_address)
{
    size_t offset = 32u;
    uint32_t i, count = macho_u32(image + 16);
    for (i = 0; i < count; ++i) { /* macho_linkedit() has checked the commands */
        const uint32_t length = macho_u32(image + offset + 4u);
        if (macho_u32(image + offset) == 0x19u) {
            const uint32_t sections = macho_u32(image + offset + 64u);
            uint32_t section;
            for (section = 0; section < sections; ++section) {
                const uint8_t *record = image + offset + 72u + (size_t)section * 80u;
                const uint32_t kind = macho_u32(record + 64u) & 0xffu;
                const unsigned width = kind == 9u ? 8u : 4u;
                uint64_t address = macho_u64(record + 32u), size = macho_u64(record + 40u), value;
                if (kind >= 0x11u && kind <= 0x15u && size) {
                    const uint64_t base = macho_u64(image + offset + 24u), span = macho_u64(image + offset + 32u);
                    xxemul_status status;
                    if (address < base || address - base > span || size > span - (address - base)) return XXEMUL_STATUS_INVALID_IMAGE;
                    status = xxemul_darwin_tls_section(emulator->darwin, kind, address, size, macho_u32(record + 52u));
                    if (status != XXEMUL_STATUS_OK) return status;
                    continue;
                }
                if (kind != 9u && kind != 0x16u) continue;
                if (size % width) return XXEMUL_STATUS_INVALID_IMAGE;
                for (; size; size -= width, address += width) {
                    if (xxemul_load_integer(emulator, address, (uint8_t)width, &value) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_INVALID_IMAGE;
                    if (kind == 0x16u) value += header_address;
                    if (!xxemul_darwin_add_initializer(emulator->darwin, value)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
                }
            }
        }
        offset += length;
    }
    return XXEMUL_STATUS_OK;
}

#endif
