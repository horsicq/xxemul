/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Fast path for runs of ordinary integer instructions of a DOS or Win16 guest, in real
 * mode and in 16- and 32-bit protected mode, paged or not. Included by
 * xxemul_x86.c after xxemul_x86_fast.inc.
 *
 * A run is only as long as no device of the machine has anything to do and no
 * interrupt can be delivered, so interrupts arrive in front of exactly the
 * same instruction as with xxemul_step(). Faults and host operations outside
 * the guarded cases are left to xxemul_step(). */

#if XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16
#include "xxemul_vga_repeat.h"
#if XXEMUL_ENABLE_MSDOS
#include "platforms/msdos/xxemul_dos_bios_status.h"
#endif

typedef struct xxemul_x86_dos_direct_segment {
    uint8_t *base;
    uint64_t span;
} xxemul_x86_dos_direct_segment;

typedef struct xxemul_x86_dos_fast_view {
    uint8_t *data;
    uint64_t size;
    uint32_t a20;    /* mask of the address lines in use */
    int planar;      /* the graphics window is not ordinary memory */
    uint32_t offset; /* mask of an offset in a segment without a descriptor */
    int paging;
    uint32_t directory;    /* physical address of the page directory */
    uint8_t readable;      /* bits a page's two entries need for an access that changes neither */
    uint8_t writable;
    const uint8_t *code_entry[2]; /* where the entries of the current page of code are, */
    uint32_t code_value[2];       /* and what they were */
    xxemul_x86_dos_direct_segment direct[XXEMUL_X86_SEGMENT_COUNT];
    uint64_t data_descriptor[XXEMUL_X86_SEGMENT_COUNT];
    unsigned seen_descriptors;
} xxemul_x86_dos_fast_view;

#define XXEMUL_X86_FAST_GRAPHICS_BASE UINT32_C(0xa0000)
#define XXEMUL_X86_FAST_GRAPHICS_END UINT32_C(0xb0000)

/* Cache the ordinary memory that starts at offset zero in an unpaged segment.
 * Beyond this span, A20, the display window or a segment limit can intervene. */
static void xxemul_x86_fast_dos_direct(const xxemul *emulator, xxemul_x86_dos_fast_view *view, uint8_t index)
{
    const xxemul_x86_segment_cache *segment = &emulator->dos_segments[index];
    xxemul_x86_dos_direct_segment *direct = &view->direct[index];
    const uint32_t linear = segment->valid ? segment->base : (uint32_t)emulator->x86.segment[index] << 4u;
    const uint32_t physical = linear & view->a20;
    uint64_t span = (uint64_t)(segment->valid ? segment->limit : view->offset) + 1u;
    uint64_t room;

    direct->span = 0u;
    if (view->paging || physical >= view->size ||
        (segment->valid && (segment->access == 0u || (segment->access & 0x1cu) == 0x14u))) return;
    room = UINT64_C(0x100000000) - linear;
    if (view->a20 != UINT32_MAX) room = 0x100000u - (linear & 0xfffffu);
    if (span > room) span = room;
    room = view->size - physical;
    if (span > room) span = room;
    if (view->planar && physical < XXEMUL_X86_FAST_GRAPHICS_END) {
        if (physical >= XXEMUL_X86_FAST_GRAPHICS_BASE) return;
        room = XXEMUL_X86_FAST_GRAPHICS_BASE - physical;
        if (span > room) span = room;
    }
    direct->base = view->data + physical;
    direct->span = span;
}

#if XXEMUL_ENABLE_MSDOS
/* An unpaged data-segment load reads the current descriptor even when the
 * selector did not change. Reuse its decoded span only if the bytes match. */
static xxemul_status xxemul_x86_fast_dos_load_data_segment(xxemul *emulator, xxemul_x86_dos_fast_view *view,
                                                         uint8_t segment, uint16_t selector)
{
    const uint32_t index = selector & ~UINT32_C(7);
    const unsigned seen = 1u << segment;
    uint32_t base = emulator->dos_gdtr_base;
    uint32_t limit = emulator->dos_gdtr_limit;
    uint32_t linear, physical;
    uint64_t bytes;
    const uint8_t *descriptor;
    xxemul_x86_segment_cache *cache;
    uint8_t access;

    if ((selector & 4u) != 0u) {
        if (emulator->dos_ldtr_selector == 0u) return XXEMUL_STATUS_ADDRESS_FAULT;
        base = emulator->dos_ldtr_base;
        limit = emulator->dos_ldtr_limit;
    }
    if ((selector & ~3u) == 0u) goto other;
    if (index + 7u > limit) return XXEMUL_STATUS_ADDRESS_FAULT;
    linear = base + index;
    physical = linear & view->a20;
    if ((linear & 0xfffu) > 0xff8u || (uint64_t)physical + 8u > view->size ||
        (view->planar && physical >= XXEMUL_X86_FAST_GRAPHICS_BASE && physical < XXEMUL_X86_FAST_GRAPHICS_END))
        goto other;
    descriptor = view->data + physical;
    bytes = xxemul_x86_fast_load(descriptor, 8u);
    if (selector == emulator->x86.segment[segment] && (view->seen_descriptors & seen) != 0u && view->data_descriptor[segment] == bytes)
        return XXEMUL_STATUS_OK;
    access = descriptor[5];
    if ((access & 0x90u) != 0x90u || (access & 0x0au) == 8u) return XXEMUL_STATUS_ADDRESS_FAULT;

    cache = &emulator->dos_segments[segment];
    cache->base = xxemul_x86_dos_descriptor_base(descriptor);
    cache->limit = xxemul_x86_dos_descriptor_limit(descriptor);
    cache->access = access;
    cache->flags = descriptor[6] >> 4u;
    cache->valid = 1u;
    emulator->x86.segment[segment] = selector;
    emulator->dos_pending_segment_fault = 0u;
    view->seen_descriptors |= seen;
    view->data_descriptor[segment] = bytes;
    xxemul_x86_fast_dos_direct(emulator, view, segment);
    return XXEMUL_STATUS_OK;

other:
    if (xxemul_x86_load_dos_segment(emulator, segment, selector) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
    view->seen_descriptors &= ~seen;
    xxemul_x86_fast_dos_direct(emulator, view, segment);
    return XXEMUL_STATUS_OK;
}
#endif

/* The entries of a linear address when nothing about them has to change: they
 * are read for every access, as xxemul_x86_dos_translate() does, so a guest
 * may edit its tables at any time. Other cases, faults too, are left to it. */
static inline int xxemul_x86_fast_dos_entries(const xxemul_x86_dos_fast_view *view, uint32_t linear, int writing, const uint8_t *entry[2], uint32_t value[2])
{
    const uint8_t need = writing ? view->writable : view->readable;
    uint32_t address = (view->directory + (linear >> 22u) * 4u) & view->a20;

    if ((uint64_t)address + 4u > view->size) return 0;
    entry[0] = view->data + address;
    value[0] = (uint32_t)xxemul_x86_fast_load(entry[0], 4u);
    if ((value[0] & (need | 0x80u)) != need) return 0;
    address = ((value[0] & UINT32_C(0xfffff000)) + ((linear >> 12u) & 0x3ffu) * 4u) & view->a20;
    if ((uint64_t)address + 4u > view->size) return 0;
    entry[1] = view->data + address;
    value[1] = (uint32_t)xxemul_x86_fast_load(entry[1], 4u);
    return (value[1] & (need | (writing ? 0x40u : 0u))) == (need | (writing ? 0x40u : 0u));
}

static inline int xxemul_x86_fast_dos_page(const xxemul_x86_dos_fast_view *view, uint32_t *address, int writing)
{
    const uint8_t *entry[2];
    uint32_t value[2];

    if (!xxemul_x86_fast_dos_entries(view, *address, writing, entry, value)) return 0;
    *address = (value[1] & UINT32_C(0xfffff000)) | (*address & 0xfffu);
    return 1;
}

/* Physical address of guest data inside one page, or 0 when it is not simple. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_dos_address(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index, uint64_t offset, uint8_t size, int writing,
                                              uint32_t *physical)
{
    const xxemul_x86_segment_cache *segment = &emulator->dos_segments[index];
    uint32_t address;

    if (segment->valid) {
        if (!xxemul_x86_dos_segment_contains(segment, offset, size)) return 0;
        address = segment->base + (uint32_t)offset;
    } else {
        address = ((uint32_t)emulator->x86.segment[index] << 4u) + ((uint32_t)offset & view->offset);
    }
    if ((address & 0xfffu) + size > 0x1000u) return 0;
    if (view->paging && !xxemul_x86_fast_dos_page(view, &address, writing)) return 0;
    *physical = address & view->a20;
    return (uint64_t)*physical + size <= view->size;
}

static XXEMUL_FAST_OUT_OF_LINE uint8_t *xxemul_x86_fast_dos_data_other(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index,
                                                                    uint64_t offset, uint8_t size, int writing)
{
    uint32_t address;

    if (!xxemul_x86_fast_dos_address(emulator, view, index, offset, size, writing, &address)) return NULL;
    if (view->planar && address >= XXEMUL_X86_FAST_GRAPHICS_BASE && address < XXEMUL_X86_FAST_GRAPHICS_END) return NULL;
    return view->data + address;
}

/* The decoded operand and stack address forms supply at most a 32-bit offset. */
static XXEMUL_ALWAYS_INLINE uint8_t *xxemul_x86_fast_dos_data(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index, uint64_t offset, uint8_t size, int writing)
{
    const xxemul_x86_dos_direct_segment *direct = &view->direct[index];

    if (offset + size <= direct->span) return direct->base + (size_t)offset;
    return xxemul_x86_fast_dos_data_other(emulator, view, index, offset, size, writing);
}

/* The same for data in the planar graphics window: where it is in the planes. */
static int xxemul_x86_fast_dos_screen(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index, uint64_t offset, uint8_t size, int writing, uint32_t *place)
{
    if (!view->planar || !xxemul_x86_fast_dos_address(emulator, view, index, offset, size, writing, place) || *place < XXEMUL_X86_FAST_GRAPHICS_BASE ||
        *place >= XXEMUL_X86_FAST_GRAPHICS_END) return 0;
    *place -= XXEMUL_X86_FAST_GRAPHICS_BASE;
    return 1;
}

/* As xxemul_x86_fast_dos_address() for a longer piece, which may cross pages but not an edge of the segment. */
static int xxemul_x86_fast_dos_piece(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index, uint64_t offset, uint64_t bytes, int writing, uint32_t *physical_address)
{
    const xxemul_x86_segment_cache *segment = &emulator->dos_segments[index];
    uint64_t address;

    if (segment->valid) {
        if (!xxemul_x86_dos_segment_contains(segment, offset, (size_t)bytes)) return 0;
        address = (uint64_t)segment->base + offset;
    } else {
        if (offset + bytes > (uint64_t)view->offset + 1u) return 0;
        address = ((uint64_t)emulator->x86.segment[index] << 4u) + offset;
    }
    if (address + bytes > UINT64_C(0x100000000)) return 0;
    if (view->paging) { /* all pages, and they have to be neighbours */
        uint32_t physical = (uint32_t)address, page;
        uint64_t at = 0x1000u - (address & 0xfffu);
        if (!xxemul_x86_fast_dos_page(view, &physical, writing)) return 0;
        for (; at < bytes; at += 0x1000u) {
            page = (uint32_t)(address + at);
            if (!xxemul_x86_fast_dos_page(view, &page, writing) || page != physical + (uint32_t)at) return 0;
        }
        address = physical;
        if (address + bytes > UINT64_C(0x100000000)) return 0;
    }
    if (view->a20 != UINT32_MAX && (address >> 20u) != ((address + bytes - 1u) >> 20u)) return 0;
    address &= view->a20;
    if (address + bytes > view->size) return 0;
    *physical_address = (uint32_t)address;
    return 1;
}

/* Its host address when all of it is ordinary memory, or NULL. */
static uint8_t *xxemul_x86_fast_dos_range(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index, uint64_t offset, uint64_t bytes, int writing)
{
    uint32_t address;

    if (!xxemul_x86_fast_dos_piece(emulator, view, index, offset, bytes, writing, &address)) return NULL;
    if (view->planar && address + bytes > XXEMUL_X86_FAST_GRAPHICS_BASE && address < XXEMUL_X86_FAST_GRAPHICS_END) return NULL;
    return view->data + address;
}

/* REP STOS and REP MOVS to or from the planar window. Use a bulk transfer
 * when it produces the same plane and latch state as the per-element loop.
 * Addresses are of the lowest byte. Without paging, no write moves a page. */
static int xxemul_x86_fast_dos_screen_repeat(xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint32_t target, const uint32_t *source, uint64_t value, uint64_t count,
                                             uint8_t size, int down)
{
    const uint64_t bytes = count * size;
    const uint32_t begin = XXEMUL_X86_FAST_GRAPHICS_BASE, end = XXEMUL_X86_FAST_GRAPHICS_END;
    const int to_screen = target >= begin && target < end, from_screen = source != NULL && *source >= begin && *source < end;
    uint64_t i;

    /* Each piece is on one side of the window's edges. */
    if (target < end && target + bytes > (to_screen ? end : begin)) return 0;
    if (source != NULL && *source < end && *source + bytes > (from_screen ? end : begin)) return 0;
    if (xxemul_vga_planar_repeat(emulator->vga_planar, view->data, source, target, value, (uint32_t)bytes, size, down)) return 1;
    for (i = 0u; i < count; ++i) {
        const uint32_t at = (uint32_t)((down ? count - 1u - i : i) * size);
        if (source != NULL)
            value = from_screen ? xxemul_vga_planar_load(emulator->vga_planar, *source - begin + at, size) : xxemul_x86_fast_load(view->data + *source + at, size);
        if (to_screen) xxemul_vga_planar_store(emulator->vga_planar, target - begin + at, value, size);
        else xxemul_x86_fast_store(view->data + target + at, value, size);
    }
    return 1;
}

/* Whether a write of size bytes at target changes the translation of the bytes
 * at offset: an instruction that writes several times would notice. At most
 * 256 KB, so the first and the last byte know all the tables. */
static int xxemul_x86_fast_dos_remaps(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, const uint8_t *target, uint64_t size, uint8_t index, uint64_t offset, uint64_t bytes)
{
    const uint32_t base = emulator->dos_segments[index].valid ? emulator->dos_segments[index].base : (uint32_t)emulator->x86.segment[index] << 4u;
    const uint64_t begin = (uint64_t)(target - view->data), end = begin + size;
    unsigned i, level;

    if (!view->paging) return 0;
    for (i = 0u; i < 2u; ++i) {
        const uint8_t *entry[2];
        uint32_t value[2];
        if (!xxemul_x86_fast_dos_entries(view, base + (uint32_t)offset + (i ? (uint32_t)bytes - 1u : 0u), 0, entry, value)) return 1;
        for (level = 0u; level < 2u; ++level) {
            const uint64_t table = (uint64_t)(entry[level] - view->data) & ~UINT64_C(0xfff);
            if (begin < table + 0x1000u && end > table) return 1;
        }
    }
    return 0;
}

/* The offsets [low, high) around ip where a whole 15-byte fetch comes from one
 * piece of ordinary memory; code + offset is the host address there. */
static int xxemul_x86_fast_dos_code(const xxemul *emulator, xxemul_x86_dos_fast_view *view, uint64_t ip, uint64_t *low, uint64_t *high, const uint8_t **code)
{
    const xxemul_x86_segment_cache *segment = &emulator->dos_segments[XXEMUL_X86_CS];
    uint64_t base, linear, begin, end;

    if (segment->valid) {
        if (segment->access == 0u || (segment->access & 0x1cu) == 0x14u) return 0;
        base = segment->base;
        *high = (uint64_t)segment->limit + 1u;
    } else {
        base = (uint32_t)emulator->x86.segment[XXEMUL_X86_CS] << 4u;
        *high = (uint64_t)view->offset + 1u;
    }
    /* Real mode continues a fetch past FFFFh at offset 0. */
    if ((emulator->dos_cr0 & 1u) == 0u && *high > 0x10000u - 14u) *high = 0x10000u - 14u;
    if (ip >= *high) return 0;
    linear = base + ip;
    if (view->paging) { /* one page */
        uint32_t physical;
        if (linear > UINT32_MAX || (linear & 0xfffu) > 0x1000u - 15u) return 0;
        if (!xxemul_x86_fast_dos_entries(view, (uint32_t)linear, 0, view->code_entry, view->code_value)) return 0;
        physical = ((view->code_value[1] & UINT32_C(0xfffff000)) | ((uint32_t)linear & 0xfffu)) & view->a20;
        if ((uint64_t)physical + 15u > view->size) return 0;
        if (view->planar && physical + 15u > XXEMUL_X86_FAST_GRAPHICS_BASE && physical < XXEMUL_X86_FAST_GRAPHICS_END) return 0;
        begin = linear & ~UINT64_C(0xfff);
        end = begin + 0x1000u;
        *low = begin > base ? begin - base : 0u;
        if (*high > end - 14u - base) *high = end - 14u - base;
        *code = view->data + physical - (size_t)ip;
        return 1;
    }
    begin = 0u;
    end = view->size;
    if (view->a20 != UINT32_MAX) { /* one half of 2 MB */
        begin = linear & ~UINT64_C(0xfffff);
        if (end > begin + 0x100000u) end = begin + 0x100000u;
    }
    if (view->planar) {
        if (linear < XXEMUL_X86_FAST_GRAPHICS_BASE) {
            if (end > XXEMUL_X86_FAST_GRAPHICS_BASE) end = XXEMUL_X86_FAST_GRAPHICS_BASE;
        } else if (begin < XXEMUL_X86_FAST_GRAPHICS_END) {
            begin = XXEMUL_X86_FAST_GRAPHICS_END;
        }
    }
    if (linear < begin || linear + 15u > end) return 0;
    *low = begin > base ? begin - base : 0u;
    if (*high > end - 14u - base) *high = end - 14u - base;
    *code = view->data + (size_t)((uint32_t)linear & view->a20) - (size_t)ip;
    return 1;
}

/* The window guarantees a full first fetch. A short block can compare one
 * word here and ignore the bytes beyond the last decoded instruction. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_dos_same_block(const xxemul_x86_block *block, const uint8_t *code)
{
    const unsigned count = block->compared;
    if (count > 8u) return xxemul_x86_same_block(block, code);
    if (count == 0u) return 1;
    const uint64_t difference = xxemul_x86_code_difference(block->code, code);
#if XXEMUL_LITTLE_ENDIAN_HOST
    return (difference << ((8u - count) * 8u)) == 0u;
#else
    return (difference >> ((8u - count) * 8u)) == 0u;
#endif
}

/* An unprefixed direct JMP whose whole fetch is in the checked code window. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_fast_dos_jump(const uint8_t *code, uint64_t ip, uint64_t mask, uint64_t *next, uint64_t *fallen)
{
    const uint8_t *jump = code + (size_t)ip;
    uint8_t width;

    if (*jump == 0xebu) width = 1u;
    else if (*jump == 0xe9u) width = mask == UINT16_MAX ? 2u : 4u;
    else return 0;
    *fallen = (ip + width + 1u) & mask;
    *next = (*fallen + xxemul_sign_extend(xxemul_x86_fast_load(jump + 1u, width), width)) & mask;
    return 1;
}

/* Whether a shift or a rotation comes to nothing; then it does not write either. */
static int xxemul_x86_fast_shifts_nothing(uint16_t kind, uint64_t count, uint8_t size)
{
    count &= 31u;
    switch (kind) {
        case XXEMUL_FAST_SHL:
        case XXEMUL_FAST_SHR:
        case XXEMUL_FAST_SAR: return count == 0u;
        case XXEMUL_FAST_ROL:
        case XXEMUL_FAST_ROR: return count % (size * 8u) == 0u;
        case XXEMUL_FAST_RCL:
        case XXEMUL_FAST_RCR: return count % (size * 8u + 1u) == 0u;
        default: return 0;
    }
}

#if XXEMUL_ENABLE_MSDOS
static uint64_t xxemul_x86_fast_dos_bios_clock(xxemul *emulator, uint8_t *saved_flags)
{
    uint64_t flags = xxemul_x86_fast_load(saved_flags, 2u);
    /* INT 1Ah, AH=0 only reads the BIOS tick count, clears the rollover
     * byte, and reports carry in the existing interrupt frame. */
    xxemul_dos_bios_read_clock(emulator);
    flags &= ~XXEMUL_X86_FLAG_CF;
    xxemul_x86_fast_store(saved_flags, flags, 2u);
    emulator->dos_int21_frame = 0u;
    return flags;
}

/* With any exception unmasked, the step path records the instruction and
 * operand addresses in the x87 environment. Only ordinary operands and
 * successful stack changes are handled here. */
static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_dos_x87(xxemul *emulator, const xxemul_x86_dos_fast_view *view,
                                                         const xxemul_x86_fast_operation *fast, uint64_t ip, uint8_t **written)
{
    const unsigned top = emulator->x87_top;
    const int track = (emulator->x87_control & 0x003fu) != 0x003fu;
    uint64_t offset = 0u;
    int memory = 0;

    if (emulator->dos_no_8087 || (track && xxemul_x87_pending_exception(emulator))) return 0;
    if (fast->kind == XXEMUL_FAST_FXCH) {
        const unsigned other = (top + fast->condition) & 7u;
        if (xxemul_x87_tag(emulator, top) >= 2u || xxemul_x87_tag(emulator, other) >= 2u) return 0;
        xxemul_x87_exchange(emulator, fast->condition);
    } else if (fast->kind == XXEMUL_FAST_FCOMPP) {
        xxemul_x87_finite right;
        if (!xxemul_x87_get_finite(emulator, (top + 1u) & 7u, &right) || !xxemul_x87_compare_finite(emulator, right, 2u)) {
            if (track) return 0;
            (void)xxemul_x87_compare_registers(emulator, 1u, 1, 2u, NULL);
        }
    } else {
        uint8_t *data;
        const int writing = fast->kind == XXEMUL_FAST_DOS_FISTP;
        if (emulator->x86_segmented) return 0;
        offset = xxemul_x86_quick_address(emulator->x86.gpr, fast) & xxemul_mask_for_size(fast->address_size);
        data = xxemul_x86_fast_dos_data(emulator, view, fast->segment, offset, fast->size, writing);
        if (data == NULL) return 0;
        memory = 1;
        if (writing) {
            uint64_t bits;
            uint16_t status = emulator->x87_status;
            xxemul_x87_finite value;
            if (!xxemul_x87_integer_store(emulator, fast->size, 0, &bits, &status) &&
                (!xxemul_x87_get_finite(emulator, top, &value) ||
                 !xxemul_x87_store_raw_integer(emulator, fast->size, 0, &bits, &status) || (status & XXEMUL_X87_IE))) return 0;
            xxemul_x86_fast_store(data, bits, fast->size);
            xxemul_x87_finish_ieee_store(emulator, status, 1);
            *written = data;
        } else {
            const uint64_t bits = xxemul_x86_fast_load(data, fast->size);
            xxemul_x87_finite value;
            if (fast->kind == XXEMUL_FAST_FILD_DWORD) value = xxemul_x87_from_integer(bits, fast->size);
            else if (!xxemul_x87_from_ieee(bits, fast->size, &value)) return 0;
            if (!xxemul_x87_push_finite(emulator, value)) return 0;
            emulator->x87_status &= 0xfdffu;
        }
    }
    if (track) {
        xxemul_x87_retire_register(emulator, ip, (uint16_t)fast->immediate);
        if (memory) xxemul_x87_retire_memory(emulator, offset, fast->segment);
    }
    return 1;
}
#endif

#define XXEMUL_DOS_PROTECTED 0
#define XXEMUL_DOS_REAL 0
#define XXEMUL_DOS_RUN_SEGMENT xxemul_x86_run_dos_segment
#include "xxemul_x86_fast_dos_loop.inc"
#undef XXEMUL_DOS_RUN_SEGMENT
#undef XXEMUL_DOS_REAL
#undef XXEMUL_DOS_PROTECTED

#if XXEMUL_ENABLE_MSDOS
#define XXEMUL_DOS_PROTECTED 0
#define XXEMUL_DOS_REAL 1
#define XXEMUL_DOS_RUN_SEGMENT xxemul_x86_run_dos_real
#include "xxemul_x86_fast_dos_loop.inc"
#undef XXEMUL_DOS_RUN_SEGMENT
#undef XXEMUL_DOS_REAL
#undef XXEMUL_DOS_PROTECTED

/* Ordinary DOS protected-mode code keeps its current mode and paging state
 * until a transfer or an instruction handled by the step path. */
#define XXEMUL_DOS_PROTECTED 1
#define XXEMUL_DOS_REAL 0
#define XXEMUL_DOS_RUN_SEGMENT xxemul_x86_run_dos_protected
#include "xxemul_x86_fast_dos_loop.inc"
#undef XXEMUL_DOS_RUN_SEGMENT
#undef XXEMUL_DOS_REAL
#undef XXEMUL_DOS_PROTECTED
#endif

uint64_t xxemul_x86_run_fast_dos(xxemul *emulator, uint64_t limit)
{
    uint64_t done = 0u;
    int again;

    do {
        again = 0;
#if XXEMUL_ENABLE_MSDOS
        if ((emulator->dos_cr0 & UINT32_C(0x80000001)) == 0u && emulator->mode == XXEMUL_MODE_X86_16 &&
            emulator->win16 == NULL && emulator->x86.segment[XXEMUL_X86_CS] != XXEMUL_DOS_ROM_SEGMENT &&
            (!emulator->dos_segments[XXEMUL_X86_SS].valid || (emulator->dos_segments[XXEMUL_X86_SS].flags & 4u) == 0u))
            done += xxemul_x86_run_dos_real(emulator, limit - done, &again);
        else if ((emulator->dos_cr0 & UINT32_C(0x80000001)) == 1u && emulator->win16 == NULL && !emulator->x86_segmented)
            done += xxemul_x86_run_dos_protected(emulator, limit - done, &again);
        else
#endif
            done += xxemul_x86_run_dos_segment(emulator, limit - done, &again);
    } while (again && done < limit);
    return done;
}
#endif /* XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16 */
