/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"

#include <xxfclib/formats/executable/msdos/xx_msdos.h>

#include <string.h>

#define XXEMUL_DOS_CONVENTIONAL_END 0xa0000u
#define XXEMUL_DOS_CONVENTIONAL_END_SEGMENT 0xa000u

static uint16_t xxemul_dos_word(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

int xxemul_dos_is_ne_family_executable(const uint8_t *image, size_t image_size, size_t ne_offset)
{
    static const char dos_version_check[] = "\xb4\x30\xcd\x21\x86\xe0\x2e\xa3";
    static const char dos_version_branch[] = "\x3d\x00\x02\x73\x1b\xb8";
    static const char dos_version_error[] = "\x8e\xd8\xbe\x70\x00\x8b\x1c\x46\x46\xc7\x00\x24"
                                            "\x00\x8b\xd6\xb4\x09\xcd\x21\x06\x33\xc0\x50\xcb";
    size_t entry;
    const uint8_t *ne;
    const uint8_t *startup;

    if (image_size < 0x40u || xxemul_dos_word(image + 24u) != 0x40u ||
        ne_offset < 0x40u || ne_offset > image_size || image_size - ne_offset < 0x40u) {
        return 0;
    }
    ne = image + ne_offset;
    if (ne[0] != 'N' || ne[1] != 'E' || ne[0x36u] != 1u || (xxemul_dos_word(ne + 0x0cu) & 0x8000u)) {
        return 0;
    }
    entry = (size_t)xxemul_dos_word(image + 8u) * 16u + (size_t)xxemul_dos_word(image + 22u) * 16u +
            xxemul_dos_word(image + 20u);
    if (entry > ne_offset || ne_offset - entry < 18u + sizeof(dos_version_error) - 1u) {
        return 0;
    }
    /* Microsoft's BIND runtime starts with a DOS version check. The two
     * absolute offsets between these byte sequences vary with its layout. */
    startup = image + entry;
    return memcmp(startup, dos_version_check, sizeof(dos_version_check) - 1u) == 0 &&
           memcmp(startup + 10u, dos_version_branch, sizeof(dos_version_branch) - 1u) == 0 &&
           memcmp(startup + 18u, dos_version_error, sizeof(dos_version_error) - 1u) == 0;
}

int xxemul_load_msdos_exe(xxemul *emulator, const uint8_t *image, size_t image_size, xx_io_device *io, int fixed_base)
{
    xx_msdos msdos;
    size_t header_size;
    size_t declared_size;
    size_t body_size;
    size_t present_body_size;
    size_t relocation_count;
    size_t relocation_offset;
    size_t index;
    size_t file_declared_size;
    size_t final_page_start;
    size_t last_page_bytes;
    size_t resident_end;
    size_t body_paragraphs;
    uint32_t block_end;
    uint32_t available_extra;
    uint32_t allocated_extra;
    uint32_t stack_base;
    uint32_t stack_address;
    uint16_t load_segment = (uint16_t)(emulator->psp_segment + 0x10u);
    uint32_t load_address = (uint32_t)load_segment << 4;
    /* Conventional-memory top: the machine profile's RAM size (KiB -> paragraphs),
     * clamped to the 0xa000 video boundary. The default 640 KiB keeps 0xa000 /
     * 0xa0000 exactly, so the arena layout is unchanged unless the user lowers it. */
    uint16_t conv_seg = (uint16_t)(emulator->machine_profile.conventional_kib && emulator->machine_profile.conventional_kib <= 640u
                                       ? emulator->machine_profile.conventional_kib * 64u
                                       : XXEMUL_DOS_CONVENTIONAL_END_SEGMENT);
    uint32_t conv_byte = (uint32_t)conv_seg << 4;
    int valid = 0;

    xx_msdos_init(&msdos, io, 0);
    if (!xx_msdos_check_is_valid(&msdos.format, NULL) || !xx_msdos_handle_base_info(&msdos.format, NULL) || msdos.format.format_size <= 0) {
        goto done;
    }
    if (!emulator->dos_exe_rules && xx_msdos_has_pe_header(&msdos)) {
        /* LE/LX extenders and Family API executables enter their real-mode MZ loader. */
        int64_t offset = xx_msdos_get_pe_offset(&msdos);
        if (offset < 0 || (uint64_t)offset > image_size || image_size - (size_t)offset < 2u) goto done;
        /* NE target OS 5 is Borland's DOS extender: the MZ stub starts RTM, which loads the NE image (TLINK 5, BCC 5). */
        int borland_dpmi16 = image_size - (size_t)offset >= 0x40u && image[offset] == 'N' && image[offset + 1] == 'E' && image[offset + 0x36] == 5u;
        if (!(image[offset] == 'L' && (image[offset + 1] == 'E' || image[offset + 1] == 'X')) && !borland_dpmi16 &&
            !xxemul_dos_is_ne_family_executable(image, image_size, (size_t)offset)) {
            goto done;
        }
    }
    header_size = (size_t)xx_msdos_get_header_size(&msdos) * 16u;
    declared_size = (size_t)msdos.format.format_size;
    if (xx_msdos_get_pages_in_file(&msdos) == 0u) {
        goto done;
    }
    /* MS-DOS sizes the load from the page count alone; a last-page count above
     * 512 (some packers keep other data there) counts as a whole page. */
    last_page_bytes = xx_msdos_get_bytes_on_last_page(&msdos) > 512u ? 512u : xx_msdos_get_bytes_on_last_page(&msdos);
    final_page_start = ((size_t)xx_msdos_get_pages_in_file(&msdos) - 1u) * 512u;
    file_declared_size = final_page_start + (last_page_bytes == 0u ? 512u : last_page_bytes);
    /* Some DOS producers spell a complete final page as 512 instead of 0. */
    if (last_page_bytes == 512u) declared_size = file_declared_size;
    if (file_declared_size > image_size) {
        /* Certain DOS linkers omit trailing zero padding from a partial final
         * page. Keep the declared memory extent and load the bytes present. */
        if (final_page_start == 0u || image_size <= final_page_start) goto done;
        declared_size = file_declared_size;
    } else if (declared_size > image_size) {
        goto done;
    }
    relocation_count = xx_msdos_get_relocations(&msdos);
    relocation_offset = xx_msdos_get_reloc_offset(&msdos);
    if (header_size < 28u || header_size > declared_size || header_size > image_size ||
        (relocation_count && (relocation_offset > header_size || relocation_count > (header_size - relocation_offset) / 4u))) {
        goto done;
    }
    /* DOS reads the bytes present in the last resident page. Some compilers
     * underestimate the final byte count even when that page holds code. */
    resident_end = final_page_start + 512u;
    if (resident_end > image_size) resident_end = image_size;
    if (resident_end > declared_size) declared_size = resident_end;
    body_size = declared_size - header_size;
    present_body_size = resident_end - header_size;
    if (present_body_size < body_size && (size_t)xx_msdos_get_cs(&msdos) * 16u + xx_msdos_get_ip(&msdos) >= present_body_size) goto done;
    if (body_size == 0u || load_address + body_size > conv_byte ||
        ((uint32_t)xx_msdos_get_minalloc(&msdos) << 4) > conv_byte - load_address - body_size) {
        goto done;
    }
    body_paragraphs = (body_size + 15u) / 16u;
    block_end = (uint32_t)load_segment + (uint32_t)body_paragraphs;
    if (block_end > conv_seg) {
        goto done;
    }
    /* DOS sizes the program block from whole 512-byte pages, not from the byte
     * count of the last page, so the block is up to 31 paragraphs larger than
     * the bytes loaded. Programs compare their own needs with PSP:0002. */
    if (final_page_start + 512u > header_size) {
        uint32_t page_end = (uint32_t)load_segment + (uint32_t)((final_page_start + 512u - header_size + 15u) / 16u);
        if (page_end > block_end && page_end <= conv_seg) block_end = page_end;
    }
    available_extra = conv_seg - block_end;
    if (xx_msdos_get_minalloc(&msdos) > available_extra) {
        goto done;
    }
    allocated_extra = xx_msdos_get_maxalloc(&msdos);
    if (allocated_extra > available_extra) {
        allocated_extra = available_extra;
    }
    if (allocated_extra < xx_msdos_get_minalloc(&msdos)) {
        allocated_extra = xx_msdos_get_minalloc(&msdos);
    }
    block_end += allocated_extra;
    /* /HIGH allocates the largest DOS block, keeps the PSP at the low
     * end, and puts the resident image against the upper boundary. */
    if (xx_msdos_get_minalloc(&msdos) == 0u && xx_msdos_get_maxalloc(&msdos) == 0u) {
        block_end = conv_seg;
        if (!fixed_base) {
            load_segment = (uint16_t)(block_end - body_paragraphs);
            load_address = (uint32_t)load_segment << 4;
        }
    }
    for (index = 0u; index < relocation_count; ++index) {
        const uint8_t *entry = image + relocation_offset + index * 4u;
        size_t position = (size_t)xxemul_dos_word(entry + 2u) * 16u + xxemul_dos_word(entry);
        if (position > present_body_size || present_body_size - position < 2u) {
            goto done;
        }
    }
    xx_mem_copy(emulator->region_data + load_address, image + header_size, present_body_size);
    if (present_body_size < body_size) xx_mem_zero(emulator->region_data + load_address + present_body_size, body_size - present_body_size);
    for (index = 0u; index < relocation_count; ++index) {
        const uint8_t *entry = image + relocation_offset + index * 4u;
        uint8_t *target = emulator->region_data + load_address + (size_t)xxemul_dos_word(entry + 2u) * 16u + xxemul_dos_word(entry);
        uint16_t adjusted = (uint16_t)(xxemul_dos_word(target) + load_segment);
        target[0] = (uint8_t)adjusted;
        target[1] = (uint8_t)(adjusted >> 8);
    }
    emulator->x86.segment[XXEMUL_X86_CS] = (uint16_t)(load_segment + xx_msdos_get_cs(&msdos));
    emulator->x86.segment[XXEMUL_X86_SS] = (uint16_t)(load_segment + xx_msdos_get_ss(&msdos));
    emulator->x86.segment[XXEMUL_X86_DS] = emulator->psp_segment;
    emulator->x86.segment[XXEMUL_X86_ES] = emulator->psp_segment;
    emulator->x86.ip = xx_msdos_get_ip(&msdos);
    emulator->x86.gpr[XXEMUL_X86_RSP] = xx_msdos_get_sp(&msdos);
    stack_base = (uint32_t)emulator->x86.segment[XXEMUL_X86_SS] << 4;
    stack_address = stack_base + (uint16_t)emulator->x86.gpr[XXEMUL_X86_RSP];
    /* SP can point just past conventional memory: a descending stack's
     * first PUSH accesses the preceding word. SS itself must remain inside. */
    if (xxemul_dos_linear(emulator->x86.segment[XXEMUL_X86_CS], (uint16_t)emulator->x86.ip) >= conv_byte || stack_base >= conv_byte ||
        stack_address > conv_byte) {
        goto done;
    }
    {
        uint8_t *psp = emulator->region_data + ((uint32_t)emulator->psp_segment << 4);
        uint8_t *mcb = emulator->region_data + (((uint32_t)emulator->psp_segment - 1u) << 4);
        uint16_t block_size = (uint16_t)(block_end - emulator->psp_segment);

        psp[2] = (uint8_t)block_end;
        psp[3] = (uint8_t)(block_end >> 8);
        mcb[0] = block_end == conv_seg ? 'Z' : 'M';
        mcb[3] = (uint8_t)block_size;
        mcb[4] = (uint8_t)(block_size >> 8);
        if (block_end < conv_seg) {
            uint8_t *free_mcb = emulator->region_data + (block_end << 4);
            uint16_t free_size = (uint16_t)(conv_seg - block_end - 1u);

            free_mcb[0] = 'Z';
            free_mcb[1] = 0u;
            free_mcb[2] = 0u;
            free_mcb[3] = (uint8_t)free_size;
            free_mcb[4] = (uint8_t)(free_size >> 8);
        }
    }
    valid = 1;
done:
    xx_msdos_destroy(&msdos);
    return valid;
}
