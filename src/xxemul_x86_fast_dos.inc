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
} xxemul_x86_dos_fast_view;

#define XXEMUL_X86_FAST_GRAPHICS_BASE UINT32_C(0xa0000)
#define XXEMUL_X86_FAST_GRAPHICS_END UINT32_C(0xb0000)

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

/* Host address of guest data inside one page of ordinary memory, or NULL. */
static XXEMUL_ALWAYS_INLINE uint8_t *xxemul_x86_fast_dos_data(const xxemul *emulator, const xxemul_x86_dos_fast_view *view, uint8_t index, uint64_t offset, uint8_t size, int writing)
{
    uint32_t address;

    if (!xxemul_x86_fast_dos_address(emulator, view, index, offset, size, writing, &address)) return NULL;
    if (view->planar && address >= XXEMUL_X86_FAST_GRAPHICS_BASE && address < XXEMUL_X86_FAST_GRAPHICS_END) return NULL;
    return view->data + address;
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

/* REP MOVS and REP STOS of count elements from the lowest address up, or down. */
static void xxemul_x86_fast_repeat(uint8_t *target, const uint8_t *source, uint64_t value, uint64_t count, uint8_t size, int down)
{
    const uint64_t bytes = count * size;
    uint64_t at;

    if (source == NULL) {
        uint64_t pattern = value & xxemul_mask_for_size(size);
        if (size == 1u) {
            memset(target, (int)pattern, (size_t)bytes);
            return;
        }
        if (size == 2u) pattern |= pattern << 16u;
        pattern |= pattern << 32u;
        for (at = 0u; at + 8u <= bytes; at += 8u) xxemul_x86_fast_store(target + at, pattern, 8u);
        for (; at < bytes; at += size) xxemul_x86_fast_store(target + at, value, size);
    } else if (target + bytes <= source || source + bytes <= target) {
        memcpy(target, source, (size_t)bytes);
    } else if (down) { /* overlapping: later elements may read earlier ones */
        for (at = bytes; at != 0u; at -= size) xxemul_x86_fast_store(target + at - size, xxemul_x86_fast_load(source + at - size, size), size);
    } else {
        for (at = 0u; at < bytes; at += size) xxemul_x86_fast_store(target + at, xxemul_x86_fast_load(source + at, size), size);
    }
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

/* Whether a shift or a rotation comes to nothing; then it does not write either. */
static int xxemul_x86_fast_shifts_nothing(uint8_t kind, uint64_t count, uint8_t size)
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
    (void)xxemul_bios_interrupt(emulator, 0x1au);
    flags = (flags & ~XXEMUL_X86_FLAG_CF) | (emulator->x86.flags & XXEMUL_X86_FLAG_CF);
    xxemul_x86_fast_store(saved_flags, flags, 2u);
    emulator->dos_int21_frame = 0u;
    return flags;
}
#endif

/* A run within one code segment; *again is set when it ended by leaving it. */
static uint64_t xxemul_x86_run_dos_segment(xxemul *emulator, uint64_t limit, int *again)
{
    uint64_t *const gpr = emulator->x86.gpr;
    const uint64_t address_mask = UINT32_MAX; /* of a register */
    const uint64_t ip_mask = xxemul_x86_address_mask(emulator);
    const int real_mode = (emulator->dos_cr0 & 1u) == 0u;
    const uint8_t *code = NULL;
    xxemul_x86_dos_fast_view view;
    uint64_t ip = emulator->x86.ip, done = 0u, code_low = 1u, code_high = 0u, base, stack_mask, fallen = 0u, repeated = UINT64_MAX;
    xxemul_x86_block *const blocks = xxemul_x86_blocks(emulator);
    const xxemul_x86_block *block = NULL;
    const xxemul_x86_fast_operation *queued = NULL, *last = NULL; /* what follows in the block */
    const uint8_t *block_code = NULL;
    xxemul_x86_pending_flags pending;
#if XXEMUL_ENABLE_MSDOS
    uint64_t clocked = 0u;
    uint64_t retired_tsc = 0u;
    int bios_clock = 0;
#endif

    if (emulator->x86_decode_cache == NULL || emulator->halted || emulator->memory_hook != NULL || emulator->step_trace >= 0 || !emulator->dos_mode ||
        emulator->windows != NULL || emulator->os2 != NULL || emulator->linux_process != NULL || emulator->elf_primary != NULL ||
        emulator->region_address != 0u || emulator->mode == XXEMUL_MODE_X86_64 || (emulator->x86.flags & XXEMUL_X86_FLAG_TF) != 0u ||
        emulator->dos_hlt_waiting || emulator->dos_bios_irq_window || emulator->dos_context_transfer) return 0u;
    /* The hosts' entry points. */
    if (real_mode && emulator->x86.segment[XXEMUL_X86_CS] == 0xf000u) {
#if XXEMUL_ENABLE_MSDOS
        if (emulator->win16 || ip != XXEMUL_DOS_INT1A_THUNK_OFFSET || (emulator->dos_cr0 & UINT32_C(0x80000000)) != 0u ||
            (gpr[XXEMUL_X86_RAX] & 0xff00u) != 0u) return 0u;
        bios_clock = 1;
#else
        return 0u;
#endif
    } else if (!real_mode && emulator->x86.segment[XXEMUL_X86_CS] == XXEMUL_DPMI_HOST_SELECTOR) return 0u;
    if (emulator->win16 != NULL) {
        /* No devices and no interrupts; what xxemul_win16_try_step() acts on is left to it. */
#if XXEMUL_ENABLE_WIN16
        if (real_mode || !xxemul_win16_quiet(emulator->win16)) return 0u;
#endif
    } else {
#if XXEMUL_ENABLE_MSDOS
        if (emulator->dos_irq_shadow) return 0u;
        /* The conditions of xxemul_x86_dos_dispatch_irqs(), a little wider. */
        if ((emulator->x86.flags & XXEMUL_X86_FLAG_IF) != 0u && !emulator->dos_irq0_in_service &&
            (emulator->dos_irq8_pending || (xxemul_x86_dos_pic_irr(emulator) & (uint8_t)~emulator->dos_pic_master_mask) != 0u)) return 0u;
        limit = xxemul_dos_quiet_instructions(emulator, limit);
#endif
    }

    view.data = emulator->region_data;
    view.size = emulator->region_size;
    view.a20 = (emulator->dos_port_92 & 2u) != 0u ? UINT32_MAX : ~UINT32_C(0x100000);
    view.planar = xxemul_vga_planar_active(emulator);
    view.paging = (emulator->dos_cr0 & UINT32_C(0x80000000)) != 0u;
    if (view.paging) {
        const int user = !real_mode && (emulator->x86.segment[XXEMUL_X86_CS] & 3u) == 3u;
        view.directory = emulator->dos_cr3 & UINT32_C(0xfffff000);
        view.readable = user ? 0x25u : 0x21u; /* present, accessed, for users */
        view.writable = (uint8_t)(view.readable | (user || (emulator->dos_cr0 & UINT32_C(0x10000)) != 0u ? 2u : 0u));
    }
    view.offset = emulator->mode == XXEMUL_MODE_X86_16 ? UINT16_MAX : UINT32_MAX;
    base = emulator->dos_segments[XXEMUL_X86_CS].valid ? emulator->dos_segments[XXEMUL_X86_CS].base : (uint32_t)emulator->x86.segment[XXEMUL_X86_CS] << 4u;
    stack_mask = xxemul_x86_stack_mask(emulator);
    pending.kind = XXEMUL_PENDING_NONE;

    while (done < limit) {
        const xxemul_x86_fast_operation *fast;
        uint8_t size;
        uint64_t next, left = 0u, right, result, address = 0u;
        uint8_t *data = NULL;
        uint32_t place = 0u; /* in the planes, of a destination without data */

        if (view.paging && code != NULL &&
            ((uint32_t)xxemul_x86_fast_load(view.code_entry[0], 4u) != view.code_value[0] || (uint32_t)xxemul_x86_fast_load(view.code_entry[1], 4u) != view.code_value[1])) {
            queued = last;
            code_high = 0u;
        }
        if (queued == last) {
            const uint64_t linear = base + ip;
            xxemul_x86_block *const found = &blocks[xxemul_x86_block_slot(linear)];
            if ((ip < code_low || ip >= code_high) && !xxemul_x86_fast_dos_code(emulator, &view, ip, &code_low, &code_high, &code)) break;
            block_code = code + (size_t)ip;
            if ((found->fetch_address != linear || found->ip != ip || found->mode != emulator->mode || !found->complete || found->start >= code_high - ip ||
                 !xxemul_x86_same_block(found, block_code)) && !xxemul_x86_build_block(emulator, found, linear, ip, block_code, code_high)) break;
            block = found;
            queued = found->operation;
            last = queued + found->count;
#if XXEMUL_ENABLE_MSDOS
            /* Guests can replace the ROM bytes. Only the original IRET runs the service. */
            if (bios_clock && (queued->kind != XXEMUL_FAST_IRET || queued->length != 1u || queued->stack_size != 2u)) break;
#endif
        }
        fast = queued++;
        size = fast->size;
        next = (ip + fast->length) & ip_mask;

        right = fast->immediate;
        if (fast->kind < XXEMUL_FAST_QUICK_MOVE) {
            if (fast->base != XXEMUL_FAST_NO_REGISTER) address = gpr[fast->base];
            if (fast->index != XXEMUL_FAST_NO_REGISTER) address += gpr[fast->index] * fast->scale;
            address = (address + fast->displacement) & (fast->address_size == 2u ? UINT16_MAX : UINT32_MAX);

            if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
                data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, fast->source_size, 0);
                if (data != NULL) right = xxemul_x86_fast_load(data, fast->source_size);
                else if (fast->kind != XXEMUL_FAST_LOAD_FAR && fast->kind != XXEMUL_FAST_LAR && fast->kind != XXEMUL_FAST_LOAD_SEGMENT &&
                         fast->kind != XXEMUL_FAST_DIV && fast->kind != XXEMUL_FAST_IDIV &&
                         xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, fast->source_size, 0, &place))
                    right = xxemul_vga_planar_load(emulator->vga_planar, place, fast->source_size);
                else break;
            } else if (fast->memory == XXEMUL_FAST_SEGMENT_SOURCE) {
                right = emulator->x86.segment[fast->source];
            } else if (fast->source != XXEMUL_FAST_NO_REGISTER) {
                right = (gpr[fast->source] >> fast->source_shift) & xxemul_mask_for_size(fast->source_size);
            }
            if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
                data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, size, fast->kind != XXEMUL_FAST_CMP && fast->kind != XXEMUL_FAST_TEST);
                if (data != NULL) {
                    if (xxemul_x86_block_holds(block, block_code, data)) {
                        queued = last;
                        block_code = NULL;
                    }
                    if (fast->kind != XXEMUL_FAST_MOV && fast->kind != XXEMUL_FAST_SET && fast->kind != XXEMUL_FAST_STORE_SEGMENT && fast->kind != XXEMUL_FAST_FSTSW)
                        left = xxemul_x86_fast_load(data, size);
                } else if (!xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, size, fast->kind != XXEMUL_FAST_CMP && fast->kind != XXEMUL_FAST_TEST, &place)) break;
                else if (xxemul_x86_fast_shifts_nothing(fast->kind, right, size)) break; /* a write would matter here */
                /* A read fills the latches, so there is none unless the instruction reads. */
                else if (fast->kind != XXEMUL_FAST_MOV && fast->kind != XXEMUL_FAST_SET && fast->kind != XXEMUL_FAST_STORE_SEGMENT && fast->kind != XXEMUL_FAST_FSTSW)
                    left = xxemul_vga_planar_load(emulator->vga_planar, place, size);
            } else if (fast->destination != XXEMUL_FAST_NO_REGISTER) {
                left = (gpr[fast->destination] >> fast->destination_shift) & xxemul_mask_for_size(size);
            }
        }

        switch (fast->kind) {
#define XXEMUL_FAST_ADD_FLAGS(left, right, result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size)
#define XXEMUL_FAST_SUB_FLAGS(left, right, result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size)
#define XXEMUL_FAST_LOGIC_FLAGS(result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size)
#define XXEMUL_FAST_FLAGS_NOW() xxemul_x86_settle_flags(emulator, &pending)
#define XXEMUL_FAST_CONDITION(code) xxemul_x86_pending_condition(emulator, &pending, code)
#include "xxemul_x86_fast_dos_quick.inc"
#include "xxemul_x86_fast_alu.inc"
#include "xxemul_x86_fast_dos_alu.inc"
#if XXEMUL_ENABLE_MSDOS
#include "xxemul_x86_fast_dos_x87.inc"
#endif
            case XXEMUL_FAST_LODS:
            case XXEMUL_FAST_STOS:
            case XXEMUL_FAST_MOVS: {
                const int down = (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u;
                const uint64_t advance = down ? UINT64_C(0) - size : (uint64_t)size;
                const uint64_t mask = xxemul_mask_for_size(fast->address_size);
                uint64_t *const source = &gpr[XXEMUL_X86_RSI], *const destination = &gpr[XXEMUL_X86_RDI];
                uint8_t *target = NULL;
                uint32_t from = 0u;

                if (!view.paging && fast == block->operation && queued != last && last[-1].kind == XXEMUL_FAST_QUICK_LOOP &&
                    (last[-1].immediate & ip_mask) == ip) {
                    /* MOVS/STOS followed by LOOP is a counted string operation.
                     * LODSW; MOV AL,AH; STOSB; LOOP copies the high byte of each word. */
                    const int extract = fast->kind == XXEMUL_FAST_LODS;
                    const xxemul_x86_fast_operation *loop = last - 1;
                    const uint64_t counter = xxemul_mask_for_size(loop->address_size);
                    const uint64_t count = gpr[XXEMUL_X86_RCX] & counter, remaining = count ? count : counter + 1u;
                    const uint64_t operations = extract ? 4u : 2u;
                    uint64_t iterations = (limit - done) / operations;
                    if (iterations > remaining) iterations = remaining;
                    if (iterations > 1u && ((!extract && loop == queued) ||
                        (extract && size == 2u && last - queued == 3 && queued[0].kind == XXEMUL_FAST_QUICK_MOVE && queued[0].size == 1u &&
                         queued[0].source == XXEMUL_X86_RAX && queued[0].source_shift == 8u && queued[0].destination == XXEMUL_X86_RAX &&
                         queued[0].destination_shift == 0u && queued[1].kind == XXEMUL_FAST_STOS && queued[1].size == 1u))) {
                        const uint64_t target_mask = extract ? xxemul_mask_for_size(queued[1].address_size) : mask;
                        const uint8_t target_width = extract ? 1u : size;
                        const uint64_t source_bytes = iterations * size, target_bytes = iterations * target_width;
                        const uint64_t source_back = down ? source_bytes - size : 0u, target_back = down ? target_bytes - target_width : 0u;
                        const uint64_t si = *source & mask, di = *destination & target_mask;
                        const uint8_t *input = NULL;

                        if (di >= target_back && di - target_back + target_bytes <= target_mask + 1u)
                            target = xxemul_x86_fast_dos_range(emulator, &view, XXEMUL_X86_ES, di - target_back, target_bytes, 1);
                        if (target && (target + target_bytes <= block_code || target >= block_code + block->compared)) {
                            if (fast->kind != XXEMUL_FAST_STOS && si >= source_back && si - source_back + source_bytes <= mask + 1u)
                                input = xxemul_x86_fast_dos_range(emulator, &view, fast->segment, si - source_back, source_bytes, 0);
                            if (extract && input && (target + target_bytes <= input || input + source_bytes <= target)) {
                                uint64_t i;
                                for (i = 0u; i < iterations; ++i) target[i] = input[i * 2u + 1u];
                                result = target[down ? 0u : iterations - 1u];
                                xxemul_x86_fast_dos_set_register(&gpr[XXEMUL_X86_RAX], result * 0x101u, 2u, 0u);
                            } else if (!extract && (input || fast->kind == XXEMUL_FAST_STOS)) {
                                xxemul_x86_fast_repeat(target, input, gpr[XXEMUL_X86_RAX], iterations, size, down);
                            } else goto one_string_element;
                            if (input) *source = (*source & ~mask) | ((si + (down ? UINT64_C(0) - source_bytes : source_bytes)) & mask);
                            *destination = (*destination & ~target_mask) | ((di + (down ? UINT64_C(0) - target_bytes : target_bytes)) & target_mask);
                            gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~counter) | ((count - iterations) & counter);
                            fallen = (ip + block->length) & ip_mask;
                            next = iterations == remaining ? fallen : ip;
                            queued = last;
                            done += iterations * operations - 1u;
                            goto branched;
                        }
                    }
                }
            one_string_element:
                target = NULL;
                result = gpr[XXEMUL_X86_RAX];
                if (fast->kind != XXEMUL_FAST_STOS) {
                    data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, *source & mask, size, 0);
                    if (data == NULL && !xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, *source & mask, size, 0, &from)) goto stopped;
                }
                if (fast->kind != XXEMUL_FAST_LODS) {
                    target = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_ES, *destination & mask, size, 1);
                    if (target == NULL && !xxemul_x86_fast_dos_screen(emulator, &view, XXEMUL_X86_ES, *destination & mask, size, 1, &place)) goto stopped;
                }
                if (fast->kind != XXEMUL_FAST_STOS) {
                    result = data != NULL ? xxemul_x86_fast_load(data, size) : xxemul_vga_planar_load(emulator->vga_planar, from, size);
                    *source = (*source & ~mask) | ((*source + advance) & mask);
                }
                if (fast->kind != XXEMUL_FAST_LODS) {
                    if (target != NULL) {
                        if (xxemul_x86_block_holds(block, block_code, target)) {
                            queued = last;
                            block_code = NULL;
                        }
                        xxemul_x86_fast_store(target, result, size);
                    } else xxemul_vga_planar_store(emulator->vga_planar, place, result, size);
                    *destination = (*destination & ~mask) | ((*destination + advance) & mask);
                } else {
                    xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], result, size, 0u, address_mask);
                }
                goto finished;
            }
            case XXEMUL_FAST_REP_STOS:
            case XXEMUL_FAST_REP_MOVS: {
                const uint64_t mask = xxemul_mask_for_size(fast->address_size), count = gpr[XXEMUL_X86_RCX] & mask, bytes = count * size;
                const int down = (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u;
                const uint64_t back = down ? bytes - size : 0u, advance = down ? UINT64_C(0) - bytes : bytes;
                uint64_t *const source = &gpr[XXEMUL_X86_RSI], *const destination = &gpr[XXEMUL_X86_RDI];
                uint8_t *target;
                if (count == 0u) goto finished;
                if (count > 65536u) goto stopped; /* more than one step */
                address = *destination & mask;
                if (address < back || address - back + bytes > mask + 1u) goto stopped;
                if (view.planar && !view.paging) {
                    const uint64_t origin = *source & mask;
                    const int moves = fast->kind == XXEMUL_FAST_REP_MOVS;
                    uint32_t from = 0u;
                    if (!xxemul_x86_fast_dos_piece(emulator, &view, XXEMUL_X86_ES, address - back, bytes, 1, &place)) goto stopped;
                    if (moves && (origin < back || origin - back + bytes > mask + 1u ||
                                  !xxemul_x86_fast_dos_piece(emulator, &view, fast->segment, origin - back, bytes, 0, &from))) goto stopped;
                    if ((place < XXEMUL_X86_FAST_GRAPHICS_END && place + bytes > XXEMUL_X86_FAST_GRAPHICS_BASE) ||
                        (moves && from < XXEMUL_X86_FAST_GRAPHICS_END && from + bytes > XXEMUL_X86_FAST_GRAPHICS_BASE)) {
                        if (!xxemul_x86_fast_dos_screen_repeat(emulator, &view, place, moves ? &from : NULL, gpr[XXEMUL_X86_RAX], count, size, down)) goto stopped;
                        if (moves) *source = (*source & ~mask) | ((*source + advance) & mask);
                        goto repeated_all;
                    }
                }
                target = xxemul_x86_fast_dos_range(emulator, &view, XXEMUL_X86_ES, address - back, bytes, 1);
                if (target == NULL || xxemul_x86_fast_dos_remaps(emulator, &view, target, bytes, XXEMUL_X86_ES, address - back, bytes)) goto stopped;
                if (fast->kind == XXEMUL_FAST_REP_MOVS) {
                    address = *source & mask;
                    if (address < back || address - back + bytes > mask + 1u) goto stopped;
                    data = xxemul_x86_fast_dos_range(emulator, &view, fast->segment, address - back, bytes, 0);
                    if (data == NULL || xxemul_x86_fast_dos_remaps(emulator, &view, target, bytes, fast->segment, address - back, bytes)) goto stopped;
                    *source = (*source & ~mask) | ((*source + advance) & mask);
                }
                /* As xxemul_x86_win16_string_block() does. */
                if (emulator->win16 != NULL && fast->kind == XXEMUL_FAST_REP_STOS && !down && bytes >= 4096u && address + bytes <= mask) emulator->win16_filled_bytes += bytes;
                xxemul_x86_fast_repeat(target, data, gpr[XXEMUL_X86_RAX], count, size, down);
            repeated_all:
                *destination = (*destination & ~mask) | ((*destination + advance) & mask);
                gpr[XXEMUL_X86_RCX] &= ~mask;
                repeated = done + 1u;
                goto finished;
            }
#if XXEMUL_ENABLE_MSDOS
            case XXEMUL_FAST_REP_CMPS:
            case XXEMUL_FAST_REP_SCAS: {
                const int compares = fast->kind == XXEMUL_FAST_REP_CMPS;
                const int down = (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u;
                const uint64_t mask = xxemul_mask_for_size(fast->address_size);
                const uint64_t count = gpr[XXEMUL_X86_RCX] & mask, bytes = count * size;
                const uint64_t origin = gpr[XXEMUL_X86_RSI] & mask, target = gpr[XXEMUL_X86_RDI] & mask;
                const uint64_t back = down ? bytes - size : 0u;
                const uint8_t *source = NULL, *destination;
                uint64_t used, distance, advance;

                if (!count) goto finished;
                left = gpr[XXEMUL_X86_RAX] & xxemul_mask_for_size(size);
                if (!compares && !down && size == 1u && !fast->condition) {
                    const xxemul_x86_segment_cache *es = &emulator->dos_segments[XXEMUL_X86_ES];
                    uint32_t physical;
                    /* A C string can end before the segment limit even when
                     * CX is initialized to FFFFh. Search the first page before
                     * requiring the full range to be valid. */
                    if ((!es->valid || (es->access & 0x1cu) != 0x14u) &&
                        xxemul_x86_fast_dos_address(emulator, &view, XXEMUL_X86_ES, target, 1u, 0, &physical) &&
                        (!view.planar || physical < XXEMUL_X86_FAST_GRAPHICS_BASE || physical >= XXEMUL_X86_FAST_GRAPHICS_END)) {
                        uint64_t extent = 0x1000u - (physical & 0xfffu);
                        const uint64_t end = es->valid ? es->limit : view.offset;
                        const uint64_t segment_left = end - (es->valid ? target : target & view.offset) + 1u;
                        const uint8_t *found;
                        if (extent > view.size - physical) extent = view.size - physical;
                        if (extent > segment_left) extent = segment_left;
                        if (extent > mask - target + 1u) extent = mask - target + 1u;
                        if (extent > count) extent = count;
                        destination = view.data + physical;
                        found = memchr(destination, (int)left, (size_t)extent);
                        if (found || extent == count) {
                            used = found ? (uint64_t)(found - destination) + 1u : count;
                            right = destination[used - 1u];
                            goto compared_string;
                        }
                    }
                }
                if (count > 65536u || target < back || target - back + bytes > mask + 1u) goto stopped;
                destination = xxemul_x86_fast_dos_range(emulator, &view, XXEMUL_X86_ES, target - back, bytes, 0);
                if (destination == NULL) goto stopped;
                if (compares) {
                    if (origin < back || origin - back + bytes > mask + 1u) goto stopped;
                    source = xxemul_x86_fast_dos_range(emulator, &view, fast->segment, origin - back, bytes, 0);
                    if (source == NULL) goto stopped;
                }
                if (!compares && !down && size == 1u && !fast->condition) {
                    const uint8_t *found = memchr(destination, (int)left, (size_t)count);
                    used = found ? (uint64_t)(found - destination) + 1u : count;
                    right = destination[used - 1u];
                } else {
                    distance = back;
                    for (used = 1u; ; ++used) {
                        if (compares) left = xxemul_x86_fast_load(source + distance, size);
                        right = xxemul_x86_fast_load(destination + distance, size);
                        if ((left == right) != fast->condition || used == count) break;
                        distance = down ? distance - size : distance + size;
                    }
                }
            compared_string:
                advance = down ? UINT64_C(0) - used * size : used * size;
                if (compares) gpr[XXEMUL_X86_RSI] = (gpr[XXEMUL_X86_RSI] & ~mask) | ((origin + advance) & mask);
                gpr[XXEMUL_X86_RDI] = (gpr[XXEMUL_X86_RDI] & ~mask) | ((target + advance) & mask);
                gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~mask) | (count - used);
                XXEMUL_FAST_SUB_FLAGS(left, right, left - right, size);
                repeated = done + 1u;
                goto finished;
            }
#endif
            case XXEMUL_FAST_LEAVE:
                address = gpr[XXEMUL_X86_RBP] & stack_mask;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 0);
                if (data == NULL) goto stopped;
                gpr[XXEMUL_X86_RBP] = xxemul_x86_fast_load(data, fast->stack_size);
                gpr[XXEMUL_X86_RSP] = (address + fast->stack_size) & stack_mask;
                goto finished;
            case XXEMUL_FAST_LOOP: {
                const uint64_t mask = xxemul_mask_for_size(fast->address_size);
                uint64_t count = gpr[XXEMUL_X86_RCX] & mask, iterations = 1u;
                if ((right & ip_mask) == ip) {
                    const uint64_t remaining = count ? count : mask + 1u;
                    iterations = remaining < limit - done ? remaining : limit - done;
                }
                count = (count - iterations) & mask;
                done += iterations - 1u;
                gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~mask) | count;
                fallen = next;
                if (count != 0u) next = right & ip_mask;
                goto branched;
            }
            case XXEMUL_FAST_JCXZ:
                fallen = next;
                if ((gpr[XXEMUL_X86_RCX] & xxemul_mask_for_size(size)) == 0u) next = right & ip_mask;
                goto branched;
            case XXEMUL_FAST_CALL:
            case XXEMUL_FAST_PUSHF:
            case XXEMUL_FAST_PUSH:
                address = (gpr[XXEMUL_X86_RSP] - fast->stack_size) & stack_mask;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 1);
                if (data == NULL) goto stopped;
                if (xxemul_x86_block_holds(block, block_code, data)) {
                    queued = last;
                    block_code = NULL;
                }
                if (fast->kind == XXEMUL_FAST_PUSHF) XXEMUL_FAST_FLAGS_NOW();
                xxemul_x86_fast_store(data, fast->kind == XXEMUL_FAST_CALL ? next : fast->kind == XXEMUL_FAST_PUSHF ? emulator->x86.flags : right, fast->stack_size);
                gpr[XXEMUL_X86_RSP] = address;
                if (fast->kind != XXEMUL_FAST_CALL) goto finished;
                fallen = next;
                next = right & ip_mask;
                goto branched;
            case XXEMUL_FAST_POP:
            case XXEMUL_FAST_POP_SEGMENT:
            case XXEMUL_FAST_RET:
                address = gpr[XXEMUL_X86_RSP] & stack_mask;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 0);
                if (data == NULL) goto stopped;
                result = xxemul_x86_fast_load(data, fast->stack_size);
                /* A segment load that faults changes nothing. */
                if (fast->kind == XXEMUL_FAST_POP_SEGMENT && xxemul_x86_load_dos_segment(emulator, fast->destination, (uint16_t)result) != XXEMUL_STATUS_OK) goto stopped;
                gpr[XXEMUL_X86_RSP] = (address + fast->stack_size) & stack_mask;
                if (fast->kind == XXEMUL_FAST_POP_SEGMENT) {
                    if (!real_mode) { /* the load may have marked a descriptor in the code */
                        queued = last;
                        block_code = NULL;
                    }
                    goto finished;
                }
                if (fast->kind == XXEMUL_FAST_POP) break;
                gpr[XXEMUL_X86_RSP] = (gpr[XXEMUL_X86_RSP] + right) & stack_mask;
                fallen = next;
                next = result & ip_mask;
                goto branched;
            case XXEMUL_FAST_LOAD_SEGMENT:
                if (xxemul_x86_load_dos_segment(emulator, fast->destination, (uint16_t)right) != XXEMUL_STATUS_OK) goto stopped;
                if (!real_mode) {
                    queued = last;
                    block_code = NULL;
                }
                goto finished;
            case XXEMUL_FAST_LOAD_FAR:
                if (xxemul_x86_load_dos_segment(emulator, fast->condition, (uint16_t)(right >> (size * 8u))) != XXEMUL_STATUS_OK) goto stopped;
                if (!real_mode) {
                    queued = last;
                    block_code = NULL;
                }
                result = right;
                break;
            case XXEMUL_FAST_CALL_FAR:
            case XXEMUL_FAST_JMP_FAR: {
                const uint8_t bits = (uint8_t)(fast->stack_size * 8u);
                const uint16_t selector = (uint16_t)(right >> bits);
                if (fast->kind == XXEMUL_FAST_CALL_FAR) {
                    const uint64_t caller = (gpr[XXEMUL_X86_RSP] - fast->stack_size) & stack_mask;
                    xxemul_x86_segment_cache cache;
                    uint64_t segment_saved, offset_saved;
                    uint8_t *segment_slot;
                    address = (caller - fast->stack_size) & stack_mask;
                    segment_slot = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, caller, fast->stack_size, 1);
                    data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 1);
                    if (segment_slot == NULL || data == NULL || xxemul_x86_fast_dos_remaps(emulator, &view, segment_slot, fast->stack_size, XXEMUL_X86_SS, address, fast->stack_size) ||
                        xxemul_x86_decode_dos_segment(emulator, XXEMUL_X86_CS, selector, emulator->dos_ldtr_selector, emulator->dos_ldtr_base, emulator->dos_ldtr_limit, &cache) !=
                            XXEMUL_STATUS_OK) goto stopped;
                    /* A gate or a task is not a code segment, so it ended above. */
                    segment_saved = xxemul_x86_fast_load(segment_slot, fast->stack_size);
                    offset_saved = xxemul_x86_fast_load(data, fast->stack_size);
                    xxemul_x86_fast_store(segment_slot, emulator->x86.segment[XXEMUL_X86_CS], fast->stack_size);
                    xxemul_x86_fast_store(data, next, fast->stack_size);
                    if (xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, selector) != XXEMUL_STATUS_OK) {
                        /* The pushes hit the descriptor itself. */
                        xxemul_x86_fast_store(data, offset_saved, fast->stack_size);
                        xxemul_x86_fast_store(segment_slot, segment_saved, fast->stack_size);
                        goto stopped;
                    }
                    gpr[XXEMUL_X86_RSP] = address;
                } else if (xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, selector) != XXEMUL_STATUS_OK) goto stopped;
                fallen = next;
                next = right & xxemul_mask_for_size(fast->stack_size);
                goto left_segment;
            }
            case XXEMUL_FAST_RET_FAR: {
                const uint8_t *offset_slot;
                address = gpr[XXEMUL_X86_RSP] & stack_mask;
                offset_slot = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 0);
                address = (address + fast->stack_size) & stack_mask;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 0);
                if (offset_slot == NULL || data == NULL) goto stopped;
                result = xxemul_x86_fast_load(data, fast->stack_size);
                /* To an outer ring it pops another stack. */
                if (!real_mode && (result & 3u) > (emulator->x86.segment[XXEMUL_X86_CS] & 3u)) goto stopped;
                if (xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)result) != XXEMUL_STATUS_OK) goto stopped;
                gpr[XXEMUL_X86_RSP] = (address + fast->stack_size + right) & stack_mask;
                fallen = next;
                /* The new segment's default size decides how much of IP counts. */
                next = xxemul_x86_fast_load(offset_slot, fast->stack_size) & xxemul_x86_address_mask(emulator);
                goto left_segment;
            }
            case XXEMUL_FAST_ENTER:
                address = (gpr[XXEMUL_X86_RSP] - fast->stack_size) & stack_mask;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, fast->stack_size, 1);
                if (data == NULL) goto stopped;
                queued = last;
                block_code = NULL;
                xxemul_x86_fast_store(data, gpr[XXEMUL_X86_RBP] & stack_mask, fast->stack_size);
                gpr[XXEMUL_X86_RBP] = (gpr[XXEMUL_X86_RBP] & ~stack_mask) | address;
                gpr[XXEMUL_X86_RSP] = (address - right) & stack_mask;
                goto finished;
            case XXEMUL_FAST_PUSHA:
            case XXEMUL_FAST_POPA: {
                const uint8_t slot = fast->stack_size, frame = (uint8_t)(slot * 8u);
                unsigned i;
                address = gpr[XXEMUL_X86_RSP] & stack_mask;
                if (fast->kind == XXEMUL_FAST_PUSHA) {
                    if (address < frame) goto stopped;
                    address -= frame;
                } else if (address + frame > stack_mask) goto stopped;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, frame, fast->kind == XXEMUL_FAST_PUSHA);
                if (data == NULL || (fast->kind == XXEMUL_FAST_PUSHA && xxemul_x86_fast_dos_remaps(emulator, &view, data, frame, XXEMUL_X86_SS, address, frame))) goto stopped;
                queued = last;
                block_code = NULL;
                if (fast->kind == XXEMUL_FAST_PUSHA) { /* EDI is lowest, EAX highest */
                    for (i = 0u; i < 8u; ++i) xxemul_x86_fast_store(data + i * slot, gpr[7u - i], slot);
                    gpr[XXEMUL_X86_RSP] = address;
                } else {
                    for (i = 0u; i < 8u; ++i)
                        if (7u - i != XXEMUL_X86_RSP) xxemul_x86_fast_set_register(&gpr[7u - i], xxemul_x86_fast_load(data + i * slot, slot), slot, 0u, address_mask);
                    gpr[XXEMUL_X86_RSP] = address + frame;
                }
                goto finished;
            }
            case XXEMUL_FAST_CLI: emulator->x86.flags &= ~XXEMUL_X86_FLAG_IF; goto finished;
#if XXEMUL_ENABLE_MSDOS
            case XXEMUL_FAST_INT: {
                const uint32_t rom_clock = (UINT32_C(0xf000) << 16u) | XXEMUL_DOS_INT1A_THUNK_OFFSET;
                const uint32_t rom_address = UINT32_C(0xf0000) + XXEMUL_DOS_INT1A_THUNK_OFFSET;
                uint32_t vector;
                uint64_t sp = gpr[XXEMUL_X86_RSP] & stack_mask;
                uint8_t *frame;
                int synchronous = 0;
                if (!real_mode || view.paging || view.size < 1024u || sp < 6u || (sp & 0xfffu) < 6u) goto stopped;
                vector = (uint32_t)xxemul_x86_fast_load(view.data + right * 4u, 4u);
                if (!vector) goto stopped;
                if ((vector >> 16u) == XXEMUL_DOS_ROM_SEGMENT) {
                    const unsigned function = (uint8_t)(gpr[XXEMUL_X86_RAX] >> 8u);
                    if (right == 0x15u || right == 0x2fu || right == 0x33u) goto stopped;
                    if (right == 0x16u || right == 0x21u) {
                        if (xxemul_x86_dos_rom_vector((uint16_t)vector) != right) goto stopped;
                        /* Only calls that always complete, leave IF alone and
                         * cannot start a device or supply an interrupt. */
                        if (right == 0x21u ? function != 0x0bu && function != 0x2cu && function != 0x30u :
                                             function != 0x01u && function != 0x02u && function != 0x11u && function != 0x12u) goto stopped;
                        synchronous = 1;
                    }
                }
                frame = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, sp - 6u, 6u, 1);
                if (!frame) goto stopped;
                XXEMUL_FAST_FLAGS_NOW();
                if (synchronous) {
                    if (clocked != done) xxemul_dos_advance_quiet(emulator, done - clocked);
                    clocked = done;
                    emulator->x86_tsc += done - retired_tsc;
                    retired_tsc = done;
                    emulator->x86.ip = ip;
                    emulator->dos_call_next_ip = next;
                    emulator->windows_native_policy_locked = 1u;
                }
                xxemul_x86_fast_store(frame + 4u, emulator->x86.flags, 2u);
                xxemul_x86_fast_store(frame + 2u, emulator->x86.segment[XXEMUL_X86_CS], 2u);
                xxemul_x86_fast_store(frame, next, 2u);
                if (synchronous) {
                    const int in_step = emulator->in_step;
                    emulator->in_step = 1;
                    if (right == 0x21u) {
                        emulator->dos_int21_frame = UINT32_C(0x10000) | (uint16_t)(sp - 6u);
                        (void)xxemul_msdos_interrupt(emulator, 0x21u);
                    } else {
                        emulator->dos_int21_frame = 0u;
                        (void)xxemul_bios_interrupt(emulator, 0x16u);
                    }
                    emulator->dos_int21_frame = 0u;
                    emulator->in_step = in_step;
                    goto finished;
                }
                if (right == 0x1au && vector == rom_clock && limit - done >= 2u && sp <= 0xffffu && ip_mask == UINT16_MAX &&
                    base == ((uint32_t)emulator->x86.segment[XXEMUL_X86_CS] << 4u) &&
                    (gpr[XXEMUL_X86_RAX] & 0xff00u) == 0u && view.size > rom_address + 14u && view.data[rom_address] == 0xcfu &&
                    (frame >= view.data + 0x471u || frame + 6u <= view.data + 0x46cu) &&
                    (frame > view.data + rom_address || frame + 6u <= view.data + rom_address) &&
                    (emulator->dos_irq0_in_service || (!emulator->dos_irq8_pending && !xxemul_x86_dos_irq_ready(emulator)))) {
                    /* Retire both instructions only when the ROM byte and the
                     * saved frame are ordinary memory. Neither boundary has
                     * a clock edge or an IRQ that the BIOS window can deliver. */
                    gpr[XXEMUL_X86_RSP] = sp;
                    emulator->x86.flags = xxemul_x86_fast_dos_bios_clock(emulator, frame + 4u) | UINT64_C(2);
                    (void)xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, emulator->x86.segment[XXEMUL_X86_CS]);
                    fallen = XXEMUL_DOS_INT1A_THUNK_OFFSET + 1u;
                    ++done;
                    goto left_segment;
                }
                gpr[XXEMUL_X86_RSP] = sp - 6u;
                (void)xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)(vector >> 16u));
                emulator->x86.flags &= ~(XXEMUL_X86_FLAG_IF | XXEMUL_X86_FLAG_TF);
                fallen = next;
                next = (uint16_t)vector;
                goto left_segment;
            }
            case XXEMUL_FAST_POPF:
            case XXEMUL_FAST_IRET: {
                const int iret = fast->kind == XXEMUL_FAST_IRET;
                const uint8_t width = fast->stack_size;
                const uint8_t bytes = iret ? (uint8_t)(3u * width) : width;
                const uint64_t sp = gpr[XXEMUL_X86_RSP] & stack_mask;
                uint64_t flags;
                if (!real_mode || (iret && width != 2u) || sp + bytes > stack_mask + 1u) goto stopped;
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, sp, bytes, 0);
                if (data == NULL) goto stopped;
                flags = xxemul_x86_fast_load(data + (iret ? 2u * width : 0u), width);
                /* The quiet budget excludes new requests. A pending request
                 * must still be dispatched at this instruction if it sets IF. */
                if (((flags & XXEMUL_X86_FLAG_IF) != 0u || bios_clock) && !emulator->dos_irq0_in_service &&
                    (emulator->dos_irq8_pending || xxemul_x86_dos_irq_ready(emulator))) goto stopped;
                if (bios_clock && sp > 0xfffau) goto stopped; /* the host thunk finds saved FLAGS using SP */
                XXEMUL_FAST_FLAGS_NOW();
                if (bios_clock) flags = xxemul_x86_fast_dos_bios_clock(emulator, data + 4u);
                gpr[XXEMUL_X86_RSP] = (sp + bytes) & stack_mask;
                fallen = next;
                if (iret) {
                    (void)xxemul_x86_load_dos_segment(emulator, XXEMUL_X86_CS, (uint16_t)xxemul_x86_fast_load(data + width, width));
                    next = xxemul_x86_fast_load(data, width);
                    emulator->x86.flags = flags | UINT64_C(2);
                } else {
                    const uint64_t mask = width == 2u ? UINT64_C(0x7fd5) : UINT64_C(0x247fd5);
                    emulator->x86.flags = ((emulator->x86.flags & ~mask) | (flags & mask) | UINT64_C(2)) & ~UINT64_C(0x18028);
                    if ((emulator->x86.flags & XXEMUL_X86_FLAG_TF) == 0u) goto finished;
                }
                goto left_segment;
            }
#endif
            case XXEMUL_FAST_IN:
            case XXEMUL_FAST_OUT: {
                const uint16_t port = (uint16_t)address;
                uint8_t value;
#if XXEMUL_ENABLE_MSDOS
                if (fast->kind == XXEMUL_FAST_IN && emulator->win16 == NULL) {
                    const xxemul_dos_opl *opl = &emulator->dos_opl;
                    const uint16_t sb_offset = (uint16_t)(port - emulator->dos_sb.base);
                    if (port != 0x60u && xxemul_x86_dos_read_controller(emulator, port, &value)) {
                        result = value;
                        goto stable_input;
                    }
                    if (port == 0x201u && xxemul_dos_gameport_in(emulator, port, &value)) {
                        result = value;
                        break;
                    }
                    if ((port >= 0x388u && port <= 0x38bu && (!emulator->dos_sb.enabled || sb_offset >= 16u)) ||
                        (emulator->dos_sb.enabled && (sb_offset == 8u || sb_offset == 9u) && port >= 0x220u && port < 0x380u)) {
                        const int stable = (!opl->t1_running || opl->t1_mask || (opl->status & 0xc0u) == 0xc0u) &&
                                           (!opl->t2_running || opl->t2_mask || (opl->status & 0xa0u) == 0xa0u);
                        /* The status read observes time through the preceding instruction. */
                        if ((!opl->enabled || !stable) && clocked != done) {
                            xxemul_dos_advance_quiet(emulator, done - clocked);
                            clocked = done;
                        }
                        (void)xxemul_dos_opl_in(emulator, port, &value);
                        result = value;
                        if (stable) goto stable_input;
                        break;
                    }
                } else if (emulator->win16 == NULL && port == 0x201u && xxemul_dos_gameport_out(emulator, port, (uint8_t)gpr[XXEMUL_X86_RAX])) goto finished;
#endif
                if (port < 0x3b0u || port > 0x3dfu || emulator->win16 != NULL) goto stopped;
                if (fast->kind == XXEMUL_FAST_IN) {
                    if (port == 0x3dau || port == 0x3bau) {
                        result = xxemul_vga_status_in(emulator);
                        break;
                    }
                    if (!xxemul_vga_port_in(emulator, port, &value)) goto stopped;
                    result = value;
                    if (size >= 2u) {
                        if (!xxemul_vga_port_in(emulator, (uint16_t)(port + 1u), &value)) value = 0xffu;
                        result |= (uint64_t)value << 8u;
                    }
                    break;
                }
                if (!xxemul_vga_port_out(emulator, port, (uint8_t)gpr[XXEMUL_X86_RAX])) goto stopped;
                if (size >= 2u) xxemul_vga_port_out(emulator, (uint16_t)(port + 1u), (uint8_t)(gpr[XXEMUL_X86_RAX] >> 8u));
                if (view.planar != xxemul_vga_planar_active(emulator)) {
                    view.planar = !view.planar;
                    code_low = 1u; /* the code may be in the window */
                    code_high = 0u;
                }
                goto finished;
#if XXEMUL_ENABLE_MSDOS
            stable_input:
                /* Short delay loops keep reading the same device value.
                 * The quiet limit still bounds both instruction boundaries. */
                if (fast == block->operation && last - queued >= 1 && last - queued <= 3 && last[-1].kind == XXEMUL_FAST_QUICK_LOOP &&
                    (last[-1].immediate & ip_mask) == ip) {
                    const xxemul_x86_fast_operation *loop = last - 1, *read = queued;
                    const uint64_t operations = (uint64_t)(last - fast);
                    const uint64_t mask = xxemul_mask_for_size(loop->address_size);
                    const uint64_t count = gpr[XXEMUL_X86_RCX] & mask, remaining = count ? count : mask + 1u;
                    uint64_t iterations = (limit - done) / operations;
                    uint64_t updated;
                    while (read != loop && read->kind == XXEMUL_FAST_IN && read->size == size && read->base == fast->base && read->displacement == fast->displacement) ++read;
                    if (read != loop || iterations == 0u) break;
                    if (iterations > remaining) iterations = remaining;
                    updated = (count - iterations) & mask;
                    gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~mask) | updated;
                    xxemul_x86_fast_dos_set_register(&gpr[XXEMUL_X86_RAX], result, size, 0u);
                    fallen = (ip + block->length) & ip_mask;
                    next = updated ? ip : fallen;
                    queued = last;
                    done += operations * iterations - 1u;
                    goto branched;
                }
#endif
                break;
            }
            case XXEMUL_FAST_XLAT:
                address = (gpr[XXEMUL_X86_RBX] + (uint8_t)gpr[XXEMUL_X86_RAX]) & xxemul_mask_for_size(fast->address_size);
                data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_DS, address, 1u, 0);
                if (data == NULL) goto stopped;
                gpr[XXEMUL_X86_RAX] = (gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | *data;
                goto finished;
            case XXEMUL_FAST_JMP:
                fallen = next;
                next = right & ip_mask;
                if (next == ip && fast->memory == XXEMUL_FAST_MEMORY_NONE) done = limit - 1u;
                goto branched;
            case XXEMUL_FAST_JCC:
                fallen = next;
                if (XXEMUL_FAST_CONDITION(fast->condition)) next = right & ip_mask;
                goto branched;
            default: goto stopped;
        }
        if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
            if (data != NULL) xxemul_x86_fast_store(data, result, size);
            else xxemul_vga_planar_store(emulator->vga_planar, place, result, size);
        }
        else xxemul_x86_fast_dos_set_register(&gpr[fast->destination], result, size, fast->destination_shift);
    finished:
        fallen = next;
        goto retired;
    branched:
        /* A back edge to this block does not need another lookup unless a
         * store discarded its instructions. The code page is still checked. */
        if (block_code != NULL && next == block->ip) queued = block->operation;
    retired:
        ip = next;
        ++done;
        continue;
    left_segment:
        ip = next;
        ++done;
        *again = 1;
        break;
    }
stopped:
#undef XXEMUL_FAST_ADD_FLAGS
#undef XXEMUL_FAST_SUB_FLAGS
#undef XXEMUL_FAST_LOGIC_FLAGS
#undef XXEMUL_FAST_FLAGS_NOW
#undef XXEMUL_FAST_CONDITION
    xxemul_x86_settle_flags(emulator, &pending);
    if (done != 0u) {
        /* What xxemul_step() leaves behind after a successful instruction. */
        emulator->x86.ip = ip;
        emulator->x86.flags |= UINT64_C(2);
#if XXEMUL_ENABLE_MSDOS
        emulator->x86_tsc += done - retired_tsc;
#else
        emulator->x86_tsc += done;
#endif
        emulator->x86_rep_partial = repeated == done;
        emulator->dos_call_next_ip = fallen;
        emulator->fault_address_valid = 0;
        emulator->windows_exception_code = 0;
        emulator->dos_pending_segment_fault = 0u;
        emulator->dos_pending_page_fault_error = UINT32_MAX;
        emulator->windows_native_policy_locked = 1u;
        if (emulator->win16 != NULL) emulator->win16->error[0] = 0;
#if XXEMUL_ENABLE_MSDOS
        else xxemul_dos_advance_quiet(emulator, done - clocked);
#endif
    }
    return done;
}

uint64_t xxemul_x86_run_fast_dos(xxemul *emulator, uint64_t limit)
{
    uint64_t done = 0u;
    int again;

    do {
        again = 0;
        done += xxemul_x86_run_dos_segment(emulator, limit - done, &again);
    } while (again && done < limit);
    return done;
}
#endif /* XXEMUL_ENABLE_MSDOS || XXEMUL_ENABLE_WIN16 */
