/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include <string.h>
#include "xxemul_internal.h"
#include "xxemul_dos_files.h"

#include <limits.h>

#define XXEMUL_DOS_MEMORY_SIZE 0x2200000u
#define XXEMUL_DOS_PSP_SEGMENT 0x0814u
#define XXEMUL_DOS_SHELL_PSP_SEGMENT 0x07e0u /* free paragraphs between the DOS tables and the first MCB */
#define XXEMUL_DOS_CONVENTIONAL_END 0xa000u

uint32_t xxemul_dos_physical(const xxemul *emulator, uint16_t segment, uint16_t offset)
{
    uint32_t address = ((uint32_t)segment << 4) + offset;
    return (emulator->dos_port_92 & 2u) != 0u ? address : address & 0xfffffu;
}

/* A service that returns a segment (ES:BX of 35h/52h/2Fh, ...) writes the register only. In real mode the
 * hidden base must follow, as a MOV to the register would: base = segment * 16, limit and rights kept. */
void xxemul_dos_refresh_segments(xxemul *emulator, const uint16_t saved[6])
{
    unsigned index;
    if (!emulator->dos_mode || (emulator->dos_cr0 & 1u) || emulator->mode != XXEMUL_MODE_X86_16) return;
    for (index = 0u; index < 6u; ++index)
        if (emulator->x86.segment[index] != saved[index] && emulator->dos_segments[index].valid)
            emulator->dos_segments[index].base = (uint32_t)emulator->x86.segment[index] << 4u;
}

uint32_t xxemul_dos_guest_address(xxemul *emulator, uint16_t segment, uint16_t offset)
{
    uint32_t base;
    if (xxemul_dpmi_client_active(emulator) && xxemul_dpmi_selector_base(emulator, segment, &base) &&
        (uint64_t)base + offset < emulator->region_size)
        return base + offset;
    return xxemul_dos_physical(emulator, segment, offset);
}

/* Conventional-memory top in paragraphs: the machine profile's RAM size
 * (KiB -> paragraphs), clamped to the 0xa000 video boundary. The default
 * 640 KiB yields exactly 0xa000, so the memory layout is unchanged unless the
 * user chooses a smaller size in the Options dialog. */
static uint16_t xxemul_dos_conventional_end(const xxemul *emulator)
{
    uint32_t kib = emulator->machine_profile.conventional_kib;
    uint32_t end = (kib && kib <= 640u) ? kib * 64u : XXEMUL_DOS_CONVENTIONAL_END;
    return (uint16_t)(end > XXEMUL_DOS_CONVENTIONAL_END ? XXEMUL_DOS_CONVENTIONAL_END : end);
}

static void xxemul_dos_make_psp(xxemul *emulator)
{
    uint16_t conventional_end = xxemul_dos_conventional_end(emulator);
    uint8_t *psp = emulator->region_data + xxemul_dos_linear(emulator->psp_segment, 0u);
    uint8_t *mcb = emulator->region_data + xxemul_dos_linear((uint16_t)(emulator->psp_segment - 1u), 0u);
    uint16_t block_size = (uint16_t)(conventional_end - emulator->psp_segment);

    mcb[0] = 'Z';
    mcb[1] = (uint8_t)emulator->psp_segment;
    mcb[2] = (uint8_t)(emulator->psp_segment >> 8);
    mcb[3] = (uint8_t)block_size;
    mcb[4] = (uint8_t)(block_size >> 8);
    psp[0] = 0xcdu;
    psp[1] = 0x20u;
    psp[2] = (uint8_t)conventional_end;
    psp[3] = (uint8_t)(conventional_end >> 8);
    /* The parent is a command shell PSP, as under COMMAND.COM: its own parent field points to itself.
     * Borland's RTM.EXE tells "started by a stub" from "started from the prompt" by this. */
    {
        uint8_t *shell = emulator->region_data + xxemul_dos_linear(XXEMUL_DOS_SHELL_PSP_SEGMENT, 0u);
        memset(shell, 0, 0x100u);
        shell[0] = 0xcdu;
        shell[1] = 0x20u;
        shell[2] = (uint8_t)conventional_end;
        shell[3] = (uint8_t)(conventional_end >> 8);
        shell[0x16] = (uint8_t)XXEMUL_DOS_SHELL_PSP_SEGMENT;
        shell[0x17] = (uint8_t)(XXEMUL_DOS_SHELL_PSP_SEGMENT >> 8);
        memset(shell + 0x18u, 0xffu, 20u);
        shell[0x18] = 1u;
        shell[0x19] = 1u;
        shell[0x1a] = 1u;
        shell[0x1b] = 0u;
        shell[0x1c] = 2u;
        shell[0x32] = 20u;
        shell[0x34] = 0x18u;
        shell[0x36] = (uint8_t)XXEMUL_DOS_SHELL_PSP_SEGMENT;
        shell[0x37] = (uint8_t)(XXEMUL_DOS_SHELL_PSP_SEGMENT >> 8);
        shell[0x50] = 0xcdu;
        shell[0x51] = 0x21u;
        shell[0x52] = 0xcbu;
        shell[0x81] = 0x0du;
    }
    psp[0x16] = (uint8_t)XXEMUL_DOS_SHELL_PSP_SEGMENT;
    psp[0x17] = (uint8_t)(XXEMUL_DOS_SHELL_PSP_SEGMENT >> 8);
    psp[0x50] = 0xcdu;
    psp[0x51] = 0x21u;
    psp[0x52] = 0xcbu;
    psp[0x81] = 0x0du;
}

xxemul *xxemul_create_dos_at(xxemul_dos_format format, const void *image, size_t image_size, uint64_t image_base,
                             uint16_t conventional_kib, xxemul_status *status)
{
    xx_io_device *io;
    xxemul *emulator;
    int loaded;
    int dos_rules = format == XXEMUL_DOS_EXE;

    if (status != NULL) {
        *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (dos_rules) format = XXEMUL_DOS_MZ;
    if ((format != XXEMUL_DOS_COM && format != XXEMUL_DOS_MZ) || image == NULL || image_size == 0u || image_size > (size_t)LONG_MAX) {
        return NULL;
    }
    /* Keep the PSP and its preceding MCB above the fixed DOS kernel/SFT,
     * environment, list-of-lists and JFT regions. COM also needs its full
     * 64 KiB PSP segment because SS:SP starts at PSP:FFFE. MZ image, stack
     * and allocation bounds are checked by the MZ loader itself. */
    if (image_base != 0 && ((image_base & 15u) != 0u || image_base < ((uint64_t)XXEMUL_DOS_PSP_SEGMENT + 0x10u) * 16u || image_base >= 0xa0000u ||
                            (format == XXEMUL_DOS_COM && image_base > 0xa0000u - 0xff00u)))
        return NULL;
    io = xx_io_mem_open_ro(image, image_size);
    if (io == NULL) {
        if (status != NULL) {
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        return NULL;
    }
    emulator = xxemul_create_empty(XXEMUL_ARCH_X86, XXEMUL_MODE_X86_16, 0u, XXEMUL_DOS_MEMORY_SIZE, status);
    if (emulator == NULL) {
        xx_io_close(io);
        return NULL;
    }
    emulator->dos_mode = 1;
    emulator->dos_exe_rules = dos_rules;
    /* Options > Memory: cap conventional RAM below the 640 KiB default so a few
     * programs that misbehave with a full 640 KiB free run. Out-of-range (incl.
     * 0) keeps the default, which lays out memory exactly as before. */
    if (conventional_kib >= 64u && conventional_kib <= 640u)
        emulator->machine_profile.conventional_kib = conventional_kib;
    emulator->psp_segment = image_base ? (uint16_t)((image_base >> 4) - 0x10u) : XXEMUL_DOS_PSP_SEGMENT;
    emulator->dos_dta_segment = emulator->psp_segment;
    emulator->dos_dta_selector = 0u;
    emulator->dos_dta_offset = 0x80u;
    /* A Sound Blaster responds at the default base so games detect a card. */
    emulator->dos_sb.enabled = 1u;
    emulator->dos_sb.base = 0x220u;
    emulator->dos_sb.irq = 7u;
    emulator->dos_sb.dma_mask = 0x0fu;
    emulator->dos_sb.last_read = 0xaau;
    /* Plain DOS starts without an XMS/HMA driver: retain 8086 wraparound. */
    emulator->dos_port_92 = 0u;
    emulator->dos_kbc_output = 1u;
    emulator->x86.flags = 0x202u;
    xxemul_dos_make_psp(emulator);
    xxemul_dos_files_initialize_kernel(emulator);
    xxemul_bios_initialize_timer(emulator);
    xxemul_bios_initialize_vectors(emulator);
    emulator->region_data[0x449u] = 3u;
    xxemul_vga_reset_attribute(emulator);
    emulator->region_data[0x44au] = 80u;
    {
        /* Equipment word (incl. serial/parallel counts) and the BDA COM/LPT
         * base-address tables programs probe to find their ports. */
        static const uint16_t com_base[4] = {0x03f8u, 0x02f8u, 0x03e8u, 0x02e8u};
        static const uint16_t lpt_base[3] = {0x0378u, 0x0278u, 0x03bcu};
        uint16_t equipment = xxemul_equipment_word(emulator);
        unsigned i;
        emulator->region_data[0x410u] = (uint8_t)equipment;
        emulator->region_data[0x411u] = (uint8_t)(equipment >> 8u);
        for (i = 0u; i < 4u; ++i) {
            uint16_t base = i < emulator->serial_ports ? com_base[i] : 0u;
            emulator->region_data[0x400u + i * 2u] = (uint8_t)base;
            emulator->region_data[0x400u + i * 2u + 1u] = (uint8_t)(base >> 8u);
        }
        for (i = 0u; i < 3u; ++i) {
            uint16_t base = i < emulator->parallel_ports ? lpt_base[i] : 0u;
            emulator->region_data[0x408u + i * 2u] = (uint8_t)base;
            emulator->region_data[0x408u + i * 2u + 1u] = (uint8_t)(base >> 8u);
        }
    }
    emulator->region_data[0x413u] = (uint8_t)(emulator->machine_profile.conventional_kib & 0xffu);
    emulator->region_data[0x414u] = (uint8_t)(emulator->machine_profile.conventional_kib >> 8u);
    /* Default color text adapter. Programs use the BDA CRT base to find
     * status port 3DAh; leaving it zero sends retrace polling to port 6. */
    emulator->region_data[0x44cu] = 0x00u;
    emulator->region_data[0x44du] = 0x10u;
    emulator->region_data[0x460u] = 0x0du;
    emulator->region_data[0x461u] = 0x0cu;
    emulator->region_data[0x463u] = 0xd4u;
    emulator->region_data[0x464u] = 0x03u;
    emulator->region_data[0x484u] = 24u;
    emulator->region_data[0x485u] = 16u;
    xxemul_dos_store_video_switches(emulator);
    /* Number of fixed disks installed, from the machine profile, so programs
     * that read the BIOS data area (or INT 13h) see a hard disk present. */
    emulator->region_data[0x475u] = emulator->machine_profile.fixed_disk_count;
    loaded = format == XXEMUL_DOS_COM ? xxemul_load_com(emulator, image, image_size, io) : xxemul_load_msdos_exe(emulator, image, image_size, io, image_base != 0u);
    xx_io_close(io);
    if (!loaded) {
        xxemul_destroy(emulator);
        if (status != NULL) {
            *status = XXEMUL_STATUS_INVALID_IMAGE;
        }
        return NULL;
    }
    (void)xxemul_video_set_mode(emulator, 3u);
    if (status != NULL) {
        *status = XXEMUL_STATUS_OK;
    }
    return emulator;
}
