/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include "platforms/win16/xxemul_win16.h"
#include <xxfclib/algo/sha/xx_sha.h>

#if XXEMUL_ENABLE_M680X
#include <cdisasm/cdisasm_m680x.h>
#include <xxfclib/formats/firmware/srec/xx_srec.h>
#endif

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XXEMUL_IMAGE_STACK_SIZE (1024u * 1024u)
#define XXEMUL_PE_ARENA_SIZE (32u * 1024u * 1024u)
/* Mapped memory includes runtime arenas and stack as well as file segments.
 * Packed Darwin ARM64 reserves 16 + 128 + 32 + 1 MiB; retain a separate,
 * smaller file-input bound so the runtime budget cannot enlarge file reads.
 * Packer corpora contain 100-670 MB installers whose mapped image must fit in
 * the 32-bit address space; the defaults cover them and can be lowered for
 * smaller hosts with XXEMUL_IMAGE_MAX_MB / XXEMUL_REGION_MAX_MB. */
#define XXEMUL_IMAGE_DEFAULT_MAX_FILE_MB 1024u
#define XXEMUL_IMAGE_DEFAULT_MAX_REGION_MB 2048u

static uint64_t xxemul_image_limit_mb(const char *name, uint64_t fallback_mb)
{
    const char *value = getenv(name);
    char *end = NULL;
    unsigned long long mb;
    if (value == NULL || value[0] == '\0') return fallback_mb * UINT64_C(1024) * UINT64_C(1024);
    mb = strtoull(value, &end, 10);
    if (end == value || *end != '\0' || mb == 0u || mb > 4096u) return fallback_mb * UINT64_C(1024) * UINT64_C(1024);
    return (uint64_t)mb * UINT64_C(1024) * UINT64_C(1024);
}

static uint64_t xxemul_image_max_file_size(void)
{
    return xxemul_image_limit_mb("XXEMUL_IMAGE_MAX_MB", XXEMUL_IMAGE_DEFAULT_MAX_FILE_MB);
}

static uint64_t xxemul_image_max_region_size(void)
{
    return xxemul_image_limit_mb("XXEMUL_REGION_MAX_MB", XXEMUL_IMAGE_DEFAULT_MAX_REGION_MB);
}

/* Contiguous arena added beyond a PE image for the Windows runtime, TEBs,
 * stack and process heap. The 32 MiB default fits the whole sample corpus and
 * keeps per-run host memory small; memory-hungry guests (a compressor loading
 * a file into a growing TMemoryStream, say) can raise it with
 * XXEMUL_PE_ARENA_MB without changing default behaviour. */
static uint64_t xxemul_image_pe_arena_size(void)
{
    uint64_t arena = xxemul_image_limit_mb("XXEMUL_PE_ARENA_MB", XXEMUL_PE_ARENA_SIZE / (1024u * 1024u));
    return arena < XXEMUL_PE_ARENA_SIZE ? XXEMUL_PE_ARENA_SIZE : arena;
}

static xxemul *xxemul_image_allocate_sized(xxemul_arch arch, xxemul_mode mode, uint64_t base, uint64_t image_span, uint64_t entry, int unix_stack,
                                           uint64_t stack_reserve, xxemul_status *status)
{
    uint64_t total;
    uint64_t extra = XXEMUL_IMAGE_STACK_SIZE, stack_room = 0u;
    int ppc64 = mode == XXEMUL_MODE_PPC64_BE || mode == XXEMUL_MODE_PPC64_LE;
    int mips64 = mode == XXEMUL_MODE_MIPS64 || mode == XXEMUL_MODE_MIPS64_BE;
    uint64_t stack_top;
    xxemul *emulator;

    uint64_t max_region = xxemul_image_max_region_size();
    uint64_t pe_arena = xxemul_image_pe_arena_size();
    if (!unix_stack && pe_arena <= max_region && image_span <= max_region - pe_arena) {
        extra = pe_arena;
        /* Room for a large main stack, where the address space has it. */
        if (stack_reserve <= max_region - pe_arena - image_span && base <= UINT64_MAX - image_span - pe_arena - stack_reserve &&
            (mode == XXEMUL_MODE_X86_64 || mode == XXEMUL_MODE_ARM_A64 || base + image_span + pe_arena + stack_reserve <= UINT32_MAX))
            stack_room = stack_reserve;
        extra += stack_room;
    }
    if (image_span == 0u || image_span > max_region - extra || base > UINT64_MAX - image_span - extra) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    total = image_span + extra;
    if (entry < base || entry >= base + image_span ||
        ((mode == XXEMUL_MODE_X86_32 || mode == XXEMUL_MODE_ARM_A32 || mode == XXEMUL_MODE_ARM_T32 || mode == XXEMUL_MODE_RISCV32 || mode == XXEMUL_MODE_SPARC32 ||
          (arch == XXEMUL_ARCH_PPC && !ppc64) || (arch == XXEMUL_ARCH_MIPS && !mips64)) && base + total > UINT32_MAX)) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    if (((mode == XXEMUL_MODE_ARM_A32 || mode == XXEMUL_MODE_ARM_A64 || arch == XXEMUL_ARCH_MIPS || arch == XXEMUL_ARCH_PPC || arch == XXEMUL_ARCH_SPARC) && (entry & 3u) != 0u) ||
        ((mode == XXEMUL_MODE_ARM_T32 || arch == XXEMUL_ARCH_RISCV) && (entry & 1u) != 0u)) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    emulator = xxemul_create_empty(arch, mode, base, (size_t)total, status);
    if (emulator == NULL) {
        return NULL;
    }
    emulator->image_stack_room = stack_room;
    stack_top = (base + total) & ~UINT64_C(15);
    if (unix_stack) {
        size_t word_size = (mode == XXEMUL_MODE_X86_64 || mode == XXEMUL_MODE_ARM_A64 || mode == XXEMUL_MODE_RISCV64 || mode == XXEMUL_MODE_SPARC64 || mips64 || ppc64) ? 8u : 4u;
        stack_top = (stack_top - 5u * word_size) & ~UINT64_C(15);
    }
    if (arch == XXEMUL_ARCH_X86) {
        emulator->x86.ip = entry;
        emulator->x86.flags = 2u;
        emulator->x86.gpr[XXEMUL_X86_RSP] = stack_top;
    } else if (arch == XXEMUL_ARCH_IA64) {
        emulator->ia64.ip = entry;
        emulator->ia64.gr[12] = stack_top;
        emulator->ia64.predicates = 1u;
    } else if (arch == XXEMUL_ARCH_RISCV) {
        emulator->riscv.pc = entry;
        emulator->riscv.x[2] = stack_top;
#if XXEMUL_ENABLE_SPARC
    } else if (arch == XXEMUL_ARCH_SPARC) {
        xxemul_sparc_init(emulator, entry, stack_top);
#endif
    } else if (arch == XXEMUL_ARCH_PPC) {
        emulator->ppc.pc = entry;
        emulator->ppc.gpr[1] = stack_top;
    } else if (arch == XXEMUL_ARCH_MIPS && mips64) {
        emulator->mips64.pc = entry;
        emulator->mips64.gpr[29] = stack_top;
    } else if (arch == XXEMUL_ARCH_MIPS) {
        emulator->mips.pc = (uint32_t)entry;
        emulator->mips.gpr[29] = (uint32_t)stack_top;
    } else {
        emulator->arm.pc = entry;
        emulator->arm.sp = stack_top;
        /* CPSR.T must agree with the execution state the loader selected. */
        if (mode == XXEMUL_MODE_ARM_T32) emulator->arm.pstate |= UINT32_C(0x20);
    }
    *status = XXEMUL_STATUS_OK;
    return emulator;
}

xxemul *xxemul_image_allocate(xxemul_arch arch, xxemul_mode mode, uint64_t base, uint64_t image_span, uint64_t entry, int unix_stack, xxemul_status *status)
{
    return xxemul_image_allocate_sized(arch, mode, base, image_span, entry, unix_stack, 0u, status);
}

xxemul *xxemul_image_allocate_pe(xxemul_arch arch, xxemul_mode mode, uint64_t base, uint64_t image_span, uint64_t entry, uint64_t stack_reserve, xxemul_status *status)
{
    return xxemul_image_allocate_sized(arch, mode, base, image_span, entry, 0, stack_reserve, status);
}

#if XXEMUL_ENABLE_MOS65XX
/* Flat machine-code PRG. A conventional BASIC stub at $0801 consists of
 * one linked line containing SYS <decimal>, then two zero link bytes. */
static xxemul *load_cbm_prg(const uint8_t *image, size_t size, xxemul_status *status)
{
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (size < 3) return NULL;
    unsigned base = image[0] | (unsigned)image[1] << 8;
    unsigned entry = base;
    if (size - 2 > 65536u - base) return NULL;
    if (base == 0x0801 && size >= 7) {
        unsigned next = image[2] | (unsigned)image[3] << 8;
        if ((next > base && next < base + size - 2) || image[6] == 0x9e) {
            size_t pos = 6;
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            if (next < base + 7 || next + 2 >= base + size - 2) return NULL;
            size_t end = next - base + 2;
            if (image[end] || image[end + 1] || image[end - 1]) return NULL;
            while (pos < end && image[pos] == ' ') ++pos;
            if (pos >= end || image[pos++] != 0x9e) return NULL;
            while (pos < end && image[pos] == ' ') ++pos;
            entry = 0;
            while (pos < end && image[pos] >= '0' && image[pos] <= '9') {
                entry = entry * 10 + image[pos++] - '0';
                if (entry > 65535) return NULL;
            }
            while (pos < end && image[pos] == ' ') ++pos;
            if (pos != end - 1 || entry < next + 2 || entry >= base + size - 2) return NULL;
        }
    }
    xxemul *e = xxemul_create_empty(XXEMUL_ARCH_MOS65XX, XXEMUL_MODE_MOS65XX_16, 0, 65536u, status);
    if (e) {
        xx_mem_copy(e->region_data + base, image + 2, size - 2);
        xxemul_mos65xx_init(e, entry, 0x200);
        e->cbm_prg_loaded = 1;
    }
    return e;
}
#endif

#if XXEMUL_ENABLE_M680X
/* The archive parser accepts gaps, overlapping records and trailing data.
 * For execution require an unambiguous S1 map and a mapped S9 entry. */
static int s19_map_valid(const uint8_t *image, size_t size, const xx_srec *srec)
{
    uint8_t occupied[8192] = {0};
    unsigned records = 0;
    int ended = 0, counted = 0, header = 0;
    for (size_t pos = 0; pos < size;) {
        if (image[pos] == '\n' || image[pos] == '\r') { ++pos; continue; }
        if (ended || size - pos < 10 || image[pos] != 'S') return 0;
        unsigned kind = image[pos + 1], field = 0;
        for (size_t i = 2; i < 8; ++i) {
            unsigned c = image[pos + i];
            if (c >= '0' && c <= '9') c -= '0';
            else if ((c | 32u) >= 'a' && (c | 32u) <= 'f') c = (c | 32u) - 'a' + 10;
            else return 0;
            field = (field << 4) | c;
        }
        unsigned count = field >> 16, address = field & 65535u;
        if (count < 3 || 4 + 2 * count > size - pos) return 0;
        if (kind == '0') {
            if (header || records) return 0;
            header = 1;
        } else if (kind == '1') {
            if (counted || count == 3 || count - 3 > 65536u - address) return 0;
            for (unsigned j = address; j < address + count - 3; ++j) {
                unsigned bit = 1u << (j & 7);
                if (occupied[j >> 3] & bit) return 0;
                occupied[j >> 3] |= (uint8_t)bit;
            }
            ++records;
        } else if (kind == '5' && count == 3 && !counted && records && address == records) counted = 1;
        else if (kind == '9' && count == 3 && address == srec->entry_point && (occupied[address >> 3] & (1u << (address & 7)))) ended = 1;
        else return 0;
        pos += 4 + 2 * count;
        if (pos < size && image[pos] != '\r' && image[pos] != '\n') return 0;
    }
    return ended && records == srec->number_of_data_records;
}

static xxemul *load_s19(xxemul_image_format format, xx_io_device *io, const uint8_t *image, size_t size, xxemul_status *status)
{
    xx_srec srec;
    xxemul *e = NULL;
    uint8_t zero = 0;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (size > 1024u * 1024u) return NULL;
    xx_srec_init(&srec, io, 0);
    if (xx_srec_handle_base_info(&srec.format, NULL) && srec.has_entry_point && srec.address_width == 2 &&
        srec.end_address <= UINT16_MAX && srec.stream_end == (int64_t)size && s19_map_valid(image, size, &srec)) {
        uint32_t cpu = format == XXEMUL_IMAGE_S19_6809 ? CDISASM_M680X_CPU_6809 : CDISASM_M680X_CPU_6800;
        xxemul_config config = {XXEMUL_ARCH_M680X, XXEMUL_MODE_M680X_16, 0, srec.entry_point, &zero, 1, 65536};
        e = xxemul_create_cpu(&config, cpu, status);
        if (e) {
            xx_io_device *out = xx_io_mem_open(e->region_data + srec.load_address, (size_t)srec.image_size);
            if (out && xx_srec_unpack_to_device(&srec, out, NULL)) e->s19_format = format;
            else {
                *status = out ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_OUT_OF_MEMORY;
                xxemul_destroy(e);
                e = NULL;
            }
            if (out) xx_io_close(out);
        }
    }
    xx_srec_destroy(&srec);
    return e;
}
#endif

static int image_format_enabled(xxemul_image_format format)
{
    switch (format) {
        case XXEMUL_IMAGE_COM:
        case XXEMUL_IMAGE_MZ: return XXEMUL_ENABLE_MSDOS;
        case XXEMUL_IMAGE_PE32:
        case XXEMUL_IMAGE_PE64: return XXEMUL_ENABLE_WINDOWS;
        case XXEMUL_IMAGE_ELF32:
        case XXEMUL_IMAGE_ELF64: return XXEMUL_ENABLE_ELF;
        case XXEMUL_IMAGE_MACHO_I386:
        case XXEMUL_IMAGE_MACHO_ARM:
        case XXEMUL_IMAGE_MACHO_X64:
        case XXEMUL_IMAGE_MACHO_ARM64:
        case XXEMUL_IMAGE_MACHO_ARM64E:
        case XXEMUL_IMAGE_MACHO32:
        case XXEMUL_IMAGE_MACHO64: return XXEMUL_ENABLE_DARWIN;
        case XXEMUL_IMAGE_S19_6800:
        case XXEMUL_IMAGE_S19_6809: return XXEMUL_ENABLE_M680X;
        case XXEMUL_IMAGE_CBM_PRG: return XXEMUL_ENABLE_MOS65XX;
        case XXEMUL_IMAGE_ATARI_PRG: return XXEMUL_ENABLE_ATARIST;
        case XXEMUL_IMAGE_AMIGA_HUNK: return XXEMUL_ENABLE_AMIGAOS;
        case XXEMUL_IMAGE_OS2_LX: return XXEMUL_ENABLE_OS2;
        case XXEMUL_IMAGE_WINDOWS_NE: return XXEMUL_ENABLE_WIN16;
        default: return 0;
    }
}

xxemul *xxemul_create_image(xxemul_image_format format, const void *image, size_t image_size, xxemul_status *status)
{
    return xxemul_create_image_at(format, image, image_size, 0, status);
}

static xxemul *create_image_from_source(xxemul_image_format format, const void *image, size_t image_size, uint64_t image_base,
                                        const char *path, xxemul_status *status)
{
    xx_io_device *io;
    xxemul *emulator;
    xxemul_status local_status;
#if !XXEMUL_ENABLE_ELF
    (void)path;
#endif

    if (status == NULL) {
        status = &local_status;
    }
    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (format == XXEMUL_IMAGE_DOS_EXE) {
#if !XXEMUL_ENABLE_MSDOS
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
#else
        if (image == NULL || image_size == 0u || image_size > (size_t)LONG_MAX) return NULL;
        return xxemul_create_dos_at(XXEMUL_DOS_EXE, image, image_size, image_base, 0u, status);
#endif
    }
    if (format < XXEMUL_IMAGE_COM || format > XXEMUL_IMAGE_MACHO_ARM64E || image == NULL || image_size == 0u || image_size > (size_t)LONG_MAX) {
        if (format == XXEMUL_IMAGE_AMIGA_HUNK && image != NULL && image_size == 0u) *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    if (!image_format_enabled(format)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    if (image_base != 0 && format != XXEMUL_IMAGE_PE32 && format != XXEMUL_IMAGE_PE64 && format != XXEMUL_IMAGE_COM && format != XXEMUL_IMAGE_MZ &&
        format != XXEMUL_IMAGE_ELF32 && format != XXEMUL_IMAGE_ELF64 && format != XXEMUL_IMAGE_AMIGA_HUNK) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
#if XXEMUL_ENABLE_MOS65XX
    if (format == XXEMUL_IMAGE_CBM_PRG) return load_cbm_prg((const uint8_t *)image, image_size, status);
#endif
#if XXEMUL_ENABLE_MSDOS
    if (format == XXEMUL_IMAGE_COM || format == XXEMUL_IMAGE_MZ) {
        return xxemul_create_dos_at((xxemul_dos_format)format, image, image_size, image_base, 0u, status);
    }
#endif
#if XXEMUL_ENABLE_WIN16
    if (format == XXEMUL_IMAGE_WINDOWS_NE) return xxemul_load_win16_ne(image, image_size, status);
#endif
    io = xx_io_mem_open_ro(image, image_size);
    if (io == NULL) {
        *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    switch (format) {
#if XXEMUL_ENABLE_M680X
        case XXEMUL_IMAGE_S19_6800:
        case XXEMUL_IMAGE_S19_6809: emulator = load_s19(format, io, (const uint8_t *)image, image_size, status); break;
#endif
#if XXEMUL_ENABLE_OS2
        case XXEMUL_IMAGE_OS2_LX: emulator = xxemul_load_os2_lx((const uint8_t *)image, image_size, io, status); break;
#endif
#if XXEMUL_ENABLE_ATARIST
        case XXEMUL_IMAGE_ATARI_PRG: emulator = xxemul_load_atarist(image, image_size, status); break;
#endif
#if XXEMUL_ENABLE_AMIGAOS
        case XXEMUL_IMAGE_AMIGA_HUNK: emulator = xxemul_load_amigahunk(image, image_size, image_base, status); break;
#endif
#if XXEMUL_ENABLE_WINDOWS
        case XXEMUL_IMAGE_PE32:
        case XXEMUL_IMAGE_PE64: emulator = xxemul_load_pe(format, (const uint8_t *)image, image_size, io, image_base, status); break;
#endif
#if XXEMUL_ENABLE_ELF
        case XXEMUL_IMAGE_ELF32:
        case XXEMUL_IMAGE_ELF64: emulator = xxemul_load_elf(format, (const uint8_t *)image, image_size, io, image_base, path, status); break;
#endif
#if XXEMUL_ENABLE_DARWIN
        case XXEMUL_IMAGE_MACHO_I386:
        case XXEMUL_IMAGE_MACHO_ARM:
        case XXEMUL_IMAGE_MACHO_X64:
        case XXEMUL_IMAGE_MACHO_ARM64:
        case XXEMUL_IMAGE_MACHO_ARM64E:
        case XXEMUL_IMAGE_MACHO32:
        case XXEMUL_IMAGE_MACHO64: emulator = xxemul_load_macho(format, (const uint8_t *)image, image_size, io, status); break;
#endif
        default: *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE; emulator = NULL; break;
    }
    xx_io_close(io);
#if XXEMUL_ENABLE_WINDOWS
    if (emulator && (format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64)) {
        if (!xx_sha256_memory(image, image_size, emulator->original_image_sha256)) {
            xxemul_destroy(emulator);
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
            return NULL;
        }
        emulator->original_image_size = image_size;
        emulator->original_image_hash_valid = 1u;
    }
#endif
    return emulator;
}

xxemul *xxemul_create_image_at(xxemul_image_format format, const void *image, size_t image_size, uint64_t image_base, xxemul_status *status)
{
    return create_image_from_source(format, image, image_size, image_base, NULL, status);
}

xxemul *xxemul_create_image_file(xxemul_image_format format, const char *path, xxemul_status *status)
{
    return xxemul_create_image_file_at(format, path, 0, status);
}


static uint16_t xxemul_image_u16le(const uint8_t *data)
{
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static uint32_t xxemul_image_u32le(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

/* Windows maps a PE image from section raw ranges and SizeOfHeaders; trailing
 * overlay never participates in mapping. Packers such as CryptRes extend the
 * host file to 1.4-2.9 GB without adding mapped data. Compute the shortest
 * prefix that makes the in-memory PE loader read and validate the exact same
 * header and section bytes as the whole file, leaving all header checks in
 * xxemul_load_pe unchanged. */
static int xxemul_pe_overlay_prefix_size(xx_io_device *io, uint64_t file_size, uint64_t max_file,
                                         xxemul_image_format format, size_t *out_size)
{
    uint8_t dos[64], nt_fixed[24], *headers = NULL;
    uint32_t pe_offset, size_of_image, size_of_headers, section_alignment, file_alignment;
    uint16_t number_of_sections, optional_size, magic;
    uint64_t table_end, prefix, mapped_size;
    size_t index;

    if (file_size < 64u || !xx_io_read_at(io, 0, dos, sizeof(dos)) || dos[0] != 'M' || dos[1] != 'Z') return 0;
    pe_offset = xxemul_image_u32le(dos + 0x3cu);
    if ((uint64_t)pe_offset > file_size - 24u || (uint64_t)pe_offset > max_file - 24u) return 0;
    if (!xx_io_read_at(io, pe_offset, nt_fixed, sizeof(nt_fixed)) || memcmp(nt_fixed, "PE\0\0", 4u) != 0) return 0;
    number_of_sections = xxemul_image_u16le(nt_fixed + 6u);
    optional_size = xxemul_image_u16le(nt_fixed + 20u);
    table_end = (uint64_t)pe_offset + 24u + optional_size + (uint64_t)number_of_sections * 40u;
    if (optional_size < 64u || number_of_sections > 4096u || table_end > file_size || table_end > max_file) return 0;
    headers = (uint8_t *)xx_mem_alloc((size_t)(table_end - pe_offset));
    if (!headers || !xx_io_read_at(io, pe_offset, headers, (size_t)(table_end - pe_offset))) {
        xx_mem_free(headers);
        return 0;
    }
    magic = xxemul_image_u16le(headers + 24u);
    if ((format == XXEMUL_IMAGE_PE32 && magic != 0x10bu) || (format == XXEMUL_IMAGE_PE64 && magic != 0x20bu)) {
        xx_mem_free(headers);
        return 0;
    }
    section_alignment = xxemul_image_u32le(headers + 24u + 32u);
    file_alignment = xxemul_image_u32le(headers + 24u + 36u);
    size_of_image = xxemul_image_u32le(headers + 24u + 56u);
    size_of_headers = xxemul_image_u32le(headers + 24u + 60u);
    mapped_size = ((uint64_t)size_of_image + 0xfffu) & ~UINT64_C(0xfff);
    prefix = size_of_headers < file_size ? size_of_headers : file_size;
    if (prefix < table_end) prefix = table_end;
    for (index = 0u; index < number_of_sections; ++index) {
        const uint8_t *section = headers + 24u + optional_size + index * 40u;
        uint32_t virtual_size = xxemul_image_u32le(section + 8u);
        uint32_t virtual_address = xxemul_image_u32le(section + 12u);
        uint32_t raw_size = xxemul_image_u32le(section + 16u);
        uint32_t raw_offset = xxemul_image_u32le(section + 20u);
        uint64_t section_size = virtual_size ? virtual_size : raw_size;
        uint64_t map_size = (section_size + 0xfffu) & ~UINT64_C(0xfff);
        uint64_t raw_start, copy_size;
        if (!raw_size) continue;
        if (virtual_address > mapped_size || section_size > mapped_size - virtual_address) continue;
        if ((uint64_t)raw_offset >= file_size) continue;
        raw_start = raw_offset;
        copy_size = raw_size;
        if (section_alignment >= 0x1000u && file_alignment >= 0x200u) {
            raw_start = raw_offset & ~UINT64_C(0x1ff);
            copy_size = (copy_size + (raw_offset & 0x1ffu) + 0x1ffu) & ~UINT64_C(0x1ff);
            if (copy_size > map_size) copy_size = map_size;
        }
        if (copy_size > file_size - raw_start) copy_size = file_size - raw_start;
        if (copy_size > mapped_size - virtual_address) copy_size = mapped_size - virtual_address;
        if (prefix < raw_start + copy_size) prefix = raw_start + copy_size;
        if (prefix < (uint64_t)raw_offset + 1u) prefix = (uint64_t)raw_offset + 1u;
    }
    xx_mem_free(headers);
    if (!prefix || prefix > max_file || prefix > file_size) return 0;
    *out_size = (size_t)prefix;
    return 1;
}

xxemul *xxemul_create_image_file_at(xxemul_image_format format, const char *path, uint64_t image_base, xxemul_status *status)
{
    xx_io_device *io;
    xxemul *emulator;
    uint8_t *image;
    int64_t size;
    xxemul_status local_status;

    if (status == NULL) {
        status = &local_status;
    }
    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (path == NULL || format < XXEMUL_IMAGE_COM || format > XXEMUL_IMAGE_MACHO_ARM64E) {
        return NULL;
    }
    if (!image_format_enabled(format == XXEMUL_IMAGE_DOS_EXE ? XXEMUL_IMAGE_MZ : format)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    if (image_base != 0 && format != XXEMUL_IMAGE_PE32 && format != XXEMUL_IMAGE_PE64 && format != XXEMUL_IMAGE_COM && format != XXEMUL_IMAGE_MZ &&
        format != XXEMUL_IMAGE_DOS_EXE && format != XXEMUL_IMAGE_ELF32 && format != XXEMUL_IMAGE_ELF64 && format != XXEMUL_IMAGE_AMIGA_HUNK) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    io = xx_io_file_open(path, "rb");
    if (io == NULL) {
        *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    size = xx_io_total_size(io);
    {
        uint64_t max_file = xxemul_image_max_file_size();
        size_t input_size = 0u;
        if (size <= 0) {
            xx_io_close(io);
            *status = format == XXEMUL_IMAGE_AMIGA_HUNK ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return NULL;
        }
        if ((uint64_t)size <= max_file) {
            input_size = (size_t)size;
        } else if ((format != XXEMUL_IMAGE_PE32 && format != XXEMUL_IMAGE_PE64) ||
                   !xxemul_pe_overlay_prefix_size(io, (uint64_t)size, max_file, format, &input_size)) {
            xx_io_close(io);
            *status = format == XXEMUL_IMAGE_AMIGA_HUNK ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return NULL;
        }
        image = (uint8_t *)xx_mem_alloc(input_size);
        if (image == NULL) {
            xx_io_close(io);
            *status = XXEMUL_STATUS_OUT_OF_MEMORY;
            return NULL;
        }
        if (xx_io_seek64(io, 0, SEEK_SET) != 0 || xx_io_read(io, image, input_size) != (ssize_t)input_size) {
            xx_mem_free(image);
            xx_io_close(io);
            *status = XXEMUL_STATUS_IO_ERROR;
            return NULL;
        }
        xx_io_close(io);
        emulator = create_image_from_source(format, image, input_size, image_base, path, status);
    }
    xx_mem_free(image);
    return emulator;
}

xxemul *xxemul_create_dos_file_at(xxemul_dos_format format, const char *path, uint64_t image_base,
                                  uint16_t conventional_kib, xxemul_status *status)
{
#if XXEMUL_ENABLE_MSDOS
    xx_io_device *io;
    xxemul *emulator;
    uint8_t *image;
    int64_t size;
    xxemul_status local_status;

    if (status == NULL) status = &local_status;
    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (path == NULL || (format != XXEMUL_DOS_COM && format != XXEMUL_DOS_MZ && format != XXEMUL_DOS_EXE)) return NULL;
    io = xx_io_file_open(path, "rb");
    if (io == NULL) {
        *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    size = xx_io_total_size(io);
    if (size <= 0 || size > (int64_t)xxemul_image_max_file_size()) {
        xx_io_close(io);
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    image = (uint8_t *)xx_mem_alloc((size_t)size);
    if (image == NULL) {
        xx_io_close(io);
        *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    if (xx_io_read(io, image, (size_t)size) != (ssize_t)size) {
        xx_mem_free(image);
        xx_io_close(io);
        *status = XXEMUL_STATUS_IO_ERROR;
        return NULL;
    }
    xx_io_close(io);
    emulator = xxemul_create_dos_at(format, image, (size_t)size, image_base, conventional_kib, status);
    xx_mem_free(image);
    return emulator;
#else
    (void)format;
    (void)path;
    (void)image_base;
    (void)conventional_kib;
    if (status) *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return NULL;
#endif
}

uint32_t xxemul_dos_linear(uint16_t segment, uint16_t offset)
{
    return (((uint32_t)segment << 4) + offset) & 0xfffffu;
}

xxemul *xxemul_create_dos(xxemul_dos_format format, const void *image, size_t image_size, xxemul_status *status)
{
    if (format != XXEMUL_DOS_COM && format != XXEMUL_DOS_MZ && format != XXEMUL_DOS_EXE) {
        if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
        return NULL;
    }
    return xxemul_create_image(format == XXEMUL_DOS_EXE ? XXEMUL_IMAGE_DOS_EXE : (xxemul_image_format)format, image, image_size, status);
}

xxemul_status xxemul_dos_get_exit_code(const xxemul *emulator, uint8_t *exit_code)
{
    if (!XXEMUL_ENABLE_MSDOS || emulator == NULL || !emulator->dos_mode || exit_code == NULL) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    *exit_code = emulator->exit_code;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_push_key(xxemul *emulator, uint8_t ascii, uint8_t scan_code)
{
    uint8_t tail;

    if (!XXEMUL_ENABLE_MSDOS || emulator == NULL || !emulator->dos_mode) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (emulator->key_count == 32u) {
        return XXEMUL_STATUS_LIMIT_REACHED;
    }
    tail = (uint8_t)((emulator->key_head + emulator->key_count) % 32u);
    emulator->key_queue[tail] = (uint16_t)(ascii | ((uint16_t)scan_code << 8));
    ++emulator->key_count;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_set_output_callback(xxemul *emulator, xxemul_dos_output_callback callback, void *context)
{
    if (!XXEMUL_ENABLE_MSDOS || emulator == NULL || !emulator->dos_mode) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    emulator->output_callback = callback;
    emulator->output_context = context;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_set_no_8087(xxemul *emulator, int disabled)
{
    if (!XXEMUL_ENABLE_MSDOS || emulator == NULL || !emulator->dos_mode || emulator->mode != XXEMUL_MODE_X86_16 ||
        (emulator->dos_cr0 & 1u) != 0u || emulator->in_step) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    emulator->dos_no_8087 = disabled != 0;
    if (emulator->region_size > 0x411u) {
        /* Programs also read the equipment word from the BIOS data area. */
        const uint16_t equipment = xxemul_equipment_word(emulator);
        emulator->region_data[0x410u] = (uint8_t)equipment;
        emulator->region_data[0x411u] = (uint8_t)(equipment >> 8u);
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_set_hlt_waits(xxemul *emulator, int waits)
{
    if (!XXEMUL_ENABLE_MSDOS || emulator == NULL || !emulator->dos_mode || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->dos_hlt_waits = waits != 0;
    if (!waits) emulator->dos_hlt_waiting = 0u;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dos_set_dpmi_memory(xxemul *emulator, uint32_t mib)
{
    const uint32_t mib_bytes = UINT32_C(1024) * 1024u;
    uint32_t limit;
    if (!XXEMUL_ENABLE_MSDOS || !emulator || !emulator->dos_mode || emulator->mode != XXEMUL_MODE_X86_16 ||
        (emulator->dos_cr0 & 1u) || emulator->dos_dpmi_next_selector || emulator->in_step ||
        !mib || (uint64_t)mib * mib_bytes > xxemul_image_max_region_size() - XXEMUL_DPMI_HEAP_BASE) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    limit = XXEMUL_DPMI_HEAP_BASE + mib * mib_bytes;
    if (limit > emulator->region_size) {
        uint8_t *region = (uint8_t *)xx_mem_realloc(emulator->region_data, limit);
        if (!region) return XXEMUL_STATUS_OUT_OF_MEMORY;
        memset(region + emulator->region_size, 0, limit - emulator->region_size);
        emulator->region_data = region;
        emulator->region_size = limit;
    }
    emulator->dos_dpmi_heap_limit = limit;
    return XXEMUL_STATUS_OK;
}

xxemul *xxemul_create_dos_file(xxemul_dos_format format, const char *path, xxemul_status *status)
{
    if (status != NULL) {
        *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (path == NULL || (format != XXEMUL_DOS_COM && format != XXEMUL_DOS_MZ && format != XXEMUL_DOS_EXE)) {
        return NULL;
    }
    return xxemul_create_image_file(format == XXEMUL_DOS_COM ? XXEMUL_IMAGE_COM : format == XXEMUL_DOS_EXE ? XXEMUL_IMAGE_DOS_EXE : XXEMUL_IMAGE_MZ, path,
                                    status);
}
