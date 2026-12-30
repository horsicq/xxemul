/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#if XXEMUL_ENABLE_WINDOWS
#include "xxemul_windows.h"
#endif

#include <xxfclib/formats/executable/pe/xx_pe.h>

static uint16_t xxemul_pe_u16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | ((uint16_t)bytes[1] << 8));
}

static uint32_t xxemul_pe_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static uint64_t xxemul_pe_u64(const uint8_t *bytes)
{
    return (uint64_t)xxemul_pe_u32(bytes) | ((uint64_t)xxemul_pe_u32(bytes + 4u) << 32u);
}

/* IMAGE_REL_BASED_THUMB_MOV32 points at a MOVW / MOVT pair. Each
 * immediate is split into imm4:i:imm3:imm8 across two halfwords. */
static uint32_t xxemul_pe_thumb_imm(const uint8_t *p)
{
    uint32_t a = xxemul_pe_u16(p), b = xxemul_pe_u16(p + 2);
    return ((a & 15u) << 12) | ((a & 0x400u) << 1) | ((b & 0x7000u) >> 4) | (b & 255u);
}

static void xxemul_pe_thumb_put(uint8_t *p, uint32_t imm)
{
    p[0] = (uint8_t)((p[0] & 0xf0u) | ((imm >> 12) & 15u));
    p[1] = (uint8_t)((p[1] & 0xfbu) | ((imm >> 9) & 4u));
    p[2] = (uint8_t)imm;
    p[3] = (uint8_t)((p[3] & 0x8fu) | ((imm >> 4) & 0x70u));
}

/* Validate the entire directory before modifying any mapped image bytes.
 * A private copy keeps relocation targets from changing the table while it
 * is being walked, including unusual relocations into the table itself. */
static xxemul_status xxemul_pe_relocate(xxemul *emulator, const xx_pe *pe, xxemul_image_format format)
{
    uint32_t rva, size;
    size_t offset;
    uint64_t delta = emulator->region_address - pe->image_base;
    uint8_t *table;
    unsigned expected_type = format == XXEMUL_IMAGE_PE64 ? 10u : 3u;

    if (emulator->region_address == pe->image_base) return XXEMUL_STATUS_OK;
    if ((pe->characteristics & 1u) != 0u || pe->number_of_data_directories <= 5u) return XXEMUL_STATUS_INVALID_IMAGE;
    rva = pe->data_directory_rva[5];
    size = pe->data_directory_size[5];
    /* Position-independent images, including UPX's PE64 loader stub, can
     * have no loader fixups. A fully absent directory is valid when the PE
     * does not declare relocations stripped; a partial directory is not. */
    if (rva == 0u && size == 0u) return XXEMUL_STATUS_OK;
    if (rva == 0u || size < 8u || rva > pe->size_of_image || size > pe->size_of_image - rva) return XXEMUL_STATUS_INVALID_IMAGE;
    table = (uint8_t *)xx_mem_alloc(size);
    if (table == NULL) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xx_mem_copy(table, emulator->region_data + rva, size);

    offset = 0;
    while (offset < size) {
        uint32_t page, block;
        size_t item;
        if ((size_t)size - offset < 8u) goto invalid;
        page = xxemul_pe_u32(table + offset);
        block = xxemul_pe_u32(table + offset + 4u);
        if ((page & 0xfffu) != 0u || page >= pe->size_of_image || block < 8u || (block & 3u) != 0u || block > (size_t)size - offset) goto invalid;
        for (item = 8u; item < block; item += 2u) {
            uint16_t entry = xxemul_pe_u16(table + offset + item);
            unsigned type = entry >> 12;
            uint64_t target;
            size_t width;
            if (type == 0u) continue; /* IMAGE_REL_BASED_ABSOLUTE padding */
            if (type == 7u && format == XXEMUL_IMAGE_PE32 && emulator->arch == XXEMUL_ARCH_ARM) {
                const uint8_t *pair;
                target = (uint64_t)page + (entry & 0xfffu);
                if ((target & 1u) || target >= pe->size_of_image || pe->size_of_image - target < 8u) goto invalid;
                pair = emulator->region_data + target;
                if ((xxemul_pe_u16(pair) & 0xfbf0u) != 0xf240u ||
                    (xxemul_pe_u16(pair + 4) & 0xfbf0u) != 0xf2c0u ||
                    ((pair[3] | pair[7]) & 0x80u) || ((pair[3] ^ pair[7]) & 15u)) goto invalid;
                continue;
            }
            if (type != 1u && type != 2u && type != expected_type) {
                xx_mem_free(table);
                return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            }
            width = type == 1u || type == 2u ? 2u : (format == XXEMUL_IMAGE_PE64 ? 8u : 4u);
            target = (uint64_t)page + (entry & 0xfffu);
            if (target >= pe->size_of_image || width > pe->size_of_image - target) goto invalid;
        }
        offset += block;
    }

    offset = 0;
    while (offset < size) {
        uint32_t page = xxemul_pe_u32(table + offset);
        uint32_t block = xxemul_pe_u32(table + offset + 4u);
        size_t item;
        for (item = 8u; item < block; item += 2u) {
            uint16_t entry = xxemul_pe_u16(table + offset + item);
            unsigned type = entry >> 12;
            uint8_t *target;
            uint64_t value;
            size_t width;
            size_t byte;
            if (type == 0u) continue;
            target = emulator->region_data + page + (entry & 0xfffu);
            if (type == 7u) {
                uint32_t pointer = xxemul_pe_thumb_imm(target) | (xxemul_pe_thumb_imm(target + 4) << 16);
                pointer += (uint32_t)delta;
                xxemul_pe_thumb_put(target, pointer);
                xxemul_pe_thumb_put(target + 4, pointer >> 16);
                continue;
            }
            width = type == 1u || type == 2u ? 2u : (format == XXEMUL_IMAGE_PE64 ? 8u : 4u);
            value = width == 2u ? xxemul_pe_u16(target) : xxemul_pe_u32(target);
            if (width == 8u) value |= (uint64_t)xxemul_pe_u32(target + 4u) << 32;
            /* Unsigned arithmetic also handles negative deltas. HIGH adds
             * the upper half of the PE32 relocation delta; LOW its low half. */
            value += type == 1u ? delta >> 16 : delta;
            for (byte = 0; byte < width; ++byte) target[byte] = (uint8_t)(value >> (8u * byte));
        }
        offset += block;
    }
    xx_mem_free(table);
    return XXEMUL_STATUS_OK;

invalid:
    xx_mem_free(table);
    return XXEMUL_STATUS_INVALID_IMAGE;
}

static int xxemul_pe_machine_mode(uint16_t machine, xxemul_image_format format, uint64_t *entry, xxemul_arch *arch, xxemul_mode *mode)
{
    switch (machine) {
        case 0x014cu:
            if (format != XXEMUL_IMAGE_PE32) return 0;
            *arch = XXEMUL_ARCH_X86;
            *mode = XXEMUL_MODE_X86_32;
            return 1;
        case 0x8664u:
            if (format != XXEMUL_IMAGE_PE64) return 0;
            *arch = XXEMUL_ARCH_X86;
            *mode = XXEMUL_MODE_X86_64;
            return 1;
        case 0x01c0u:
        case 0x01c2u:
        case 0x01c4u:
            if (format != XXEMUL_IMAGE_PE32) return 0;
            *arch = XXEMUL_ARCH_ARM;
            *mode = (machine != 0x01c0u || (*entry & 1u) != 0u) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            *entry &= ~UINT64_C(1);
            return 1;
        case 0xaa64u:
            if (format != XXEMUL_IMAGE_PE64) return 0;
            *arch = XXEMUL_ARCH_ARM;
            *mode = XXEMUL_MODE_ARM_A64;
            return 1;
        case 0x0200u:
            if (format != XXEMUL_IMAGE_PE64 || (*entry & UINT64_C(7)) != 0u) return 0;
            *arch = XXEMUL_ARCH_IA64;
            *mode = XXEMUL_MODE_IA64;
            return 1;
        default: return 0;
    }
}

/* The flat region holds stacks of up to 1 MiB anyway. A larger one gets room
 * of its own, because only flat memory is open to the fast loops. */
static uint64_t xxemul_pe_stack_room(const uint8_t *image, size_t size, int is_64)
{
    uint64_t reserve = 0u;
    size_t offset, i, width = is_64 ? 8u : 4u;
    if (size < 64u) return 0u;
    offset = (size_t)image[60] | (size_t)image[61] << 8 | (size_t)image[62] << 16 | (size_t)image[63] << 24;
    if (offset > size || size - offset < 24u + 72u + 8u) return 0u;
    for (i = 0u; i < width; ++i) reserve |= (uint64_t)image[offset + 24u + 72u + i] << (8u * i);
    if (reserve <= UINT64_C(0x100000) || reserve > XXEMUL_WINDOWS_FLAT_STACK_MAX) return 0u;
    return (reserve + 0xffffu) & ~UINT64_C(0xffff);
}

xxemul *xxemul_load_pe(xxemul_image_format format, const uint8_t *image, size_t image_size, xx_io_device *io, uint64_t image_base, xxemul_status *status)
{
    xx_pe pe;
    xxemul *emulator = NULL;
    xxemul_arch arch;
    xxemul_mode mode;
    uint64_t entry;
    uint64_t base;
    uint64_t mapped_size;
    uint16_t index;

    xx_pe_init(&pe, io, 0);
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (!xx_pe_handle_base_info(&pe.format, NULL) || xx_pe_is_64(&pe) != (format == XXEMUL_IMAGE_PE64) || pe.size_of_image == 0u ||
        pe.size_of_headers > pe.size_of_image || pe.entry_point_rva >= pe.size_of_image ||
        pe.image_base > UINT64_MAX - pe.entry_point_rva) {
        goto done;
    }
    base = image_base != 0 ? image_base : pe.image_base;
    mapped_size = ((uint64_t)pe.size_of_image + 0xfffu) & ~UINT64_C(0xfff);
    if (base > UINT64_MAX - pe.entry_point_rva) goto done;
    entry = base + pe.entry_point_rva;
    if (!xxemul_pe_machine_mode(xx_pe_get_machine(&pe), format, &entry, &arch, &mode)) {
        if (xx_pe_get_machine(&pe) == 0x0200u) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
        /* Some packers scribble the COFF machine word (NsPack 3.6's
         * GlobalPtr.exe is x64 code carrying machine 0x0200). The
         * optional-header magic already fixes the execution width, so
         * honor it instead of refusing the image. */
        if ((format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64) && xx_pe_is_64(&pe) == (format == XXEMUL_IMAGE_PE64)) {
            arch = XXEMUL_ARCH_X86;
            mode = format == XXEMUL_IMAGE_PE64 ? XXEMUL_MODE_X86_64 : XXEMUL_MODE_X86_32;
        } else {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
    }
    for (index = 0u; index < xx_pe_get_number_of_sections(&pe); ++index) {
        const xx_pe_section *section = xx_pe_get_section(&pe, index);
        uint64_t section_size;

        if (section == NULL) {
            goto done;
        }
        /* Packed images declare absurd SizeOfRawData values (DirTy: 4 GiB in
         * a 0x12000 image). Virtual size is authoritative for mapping; the
         * raw copy below is clamped to the file, so only the raw offset must
         * be inside the file. */
        section_size = section->virtual_size ? section->virtual_size : section->raw_size;
        if (section->virtual_address > mapped_size || section_size > mapped_size - section->virtual_address) {
            goto done;
        }
        /* The raw copy below clamps an over-long SizeOfRawData to the file, but a
         * PointerToRawData that begins at or past EOF has no data to clamp: the
         * section's bytes are simply absent. That is a malformed image, not a
         * packer's absurd-size quirk, so reject it (the comment above promises
         * the raw offset is inside the file). */
        if (section->raw_size != 0u && section->raw_offset >= image_size) {
            goto done;
        }
    }
    /* IA-64 AddressOfEntryPoint addresses a procedure-label descriptor,
     * not executable code. A placeholder aligned bundle address is used
     * until the image is copied and its base relocations have been applied. */
    emulator = xxemul_image_allocate_pe(arch, mode, base, mapped_size, arch == XXEMUL_ARCH_IA64 ? base : entry,
                                        xxemul_pe_stack_room(image, image_size, format == XXEMUL_IMAGE_PE64), status);
    if (emulator == NULL) {
        goto done;
    }
    /* PE's Global Ptr directory contains an RVA, not a pointer to a table.
     * On IA-64 the image global pointer is held in r1. The directory's
     * size must be zero; a zero RVA means no global pointer was supplied. */
    if (arch == XXEMUL_ARCH_IA64 && pe.number_of_data_directories > 8u) {
        uint32_t gp_rva = pe.data_directory_rva[8];
        if (pe.data_directory_size[8] != 0u || (gp_rva && base > UINT64_MAX - gp_rva)) {
            *status = XXEMUL_STATUS_INVALID_IMAGE;
            xxemul_destroy(emulator);
            emulator = NULL;
            goto done;
        }
        if (gp_rva) emulator->ia64.gr[1] = base + gp_rva;
    }
    /* Packers such as NeoLite 2.0 declare a SizeOfHeaders larger than the
     * file (stub-less headers, sections rebuilt at runtime). Clamp the copy
     * like truncated section raws below; image memory is zero-initialized. */
    xx_mem_copy(emulator->region_data, image, pe.size_of_headers > image_size ? image_size : pe.size_of_headers);
    for (index = 0u; index < xx_pe_get_number_of_sections(&pe); ++index) {
        const xx_pe_section *section = xx_pe_get_section(&pe, index);

        if (section->raw_size != 0u && section->raw_offset < image_size) {
            uint64_t raw_start = section->raw_offset, copy_size = section->raw_size;
            if (pe.section_alignment >= 0x1000u && pe.file_alignment >= 0x200u) {
                uint64_t map_size = (((uint64_t)(section->virtual_size ? section->virtual_size : section->raw_size)) + 0xfffu) & ~UINT64_C(0xfff);
                copy_size = (copy_size + (raw_start & 0x1ffu) + 0x1ffu) & ~UINT64_C(0x1ff);
                raw_start &= ~UINT64_C(0x1ff);
                if (copy_size > map_size) copy_size = map_size;
            }
            if (raw_start >= image_size) continue;
            if (copy_size > image_size - raw_start) copy_size = image_size - raw_start;
            if (copy_size > mapped_size - section->virtual_address) copy_size = mapped_size - section->virtual_address;
            xx_mem_copy(emulator->region_data + section->virtual_address, image + raw_start, (size_t)copy_size);
        }
    }
    *status = xxemul_pe_relocate(emulator, &pe, format);
    if (*status != XXEMUL_STATUS_OK) {
        xxemul_destroy(emulator);
        emulator = NULL;
    } else if (arch == XXEMUL_ARCH_IA64) {
        uint64_t target, gp, rva;
        int executable = 0;
        if (pe.entry_point_rva > pe.size_of_image || 16u > pe.size_of_image - pe.entry_point_rva) goto invalid_ia64_entry;
        target = xxemul_pe_u64(emulator->region_data + pe.entry_point_rva);
        gp = xxemul_pe_u64(emulator->region_data + pe.entry_point_rva + 8u);
        if (target < base || (target & 15u) || target - base >= pe.size_of_image ||
            pe.size_of_image - (target - base) < 16u) goto invalid_ia64_entry;
        rva = target - base;
        for (index = 0u; index < xx_pe_get_number_of_sections(&pe); ++index) {
            const xx_pe_section *section = xx_pe_get_section(&pe, index);
            uint64_t span = section->virtual_size ? section->virtual_size : section->raw_size;
            if ((section->characteristics & UINT32_C(0x20000000)) && rva >= section->virtual_address &&
                rva - section->virtual_address <= span && span - (rva - section->virtual_address) >= 16u) {
                executable = 1;
                break;
            }
        }
        if (!executable) goto invalid_ia64_entry;
        emulator->ia64.ip = target;
        emulator->ia64.gr[1] = gp;
    }
    goto done;
invalid_ia64_entry:
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    xxemul_destroy(emulator);
    emulator = NULL;
done:
    xx_pe_destroy(&pe);
    return emulator;
}
