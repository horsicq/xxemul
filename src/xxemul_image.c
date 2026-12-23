/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include "platforms/win16/xxemul_win16.h"

#include <limits.h>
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

xxemul *xxemul_image_allocate(xxemul_arch arch, xxemul_mode mode, uint64_t base, uint64_t image_span, uint64_t entry, int unix_stack, xxemul_status *status)
{
    uint64_t total;
    uint64_t extra = XXEMUL_IMAGE_STACK_SIZE;
    int mips64 = mode == XXEMUL_MODE_MIPS64 || mode == XXEMUL_MODE_MIPS64_BE;
    uint64_t stack_top;
    xxemul *emulator;

    uint64_t max_region = xxemul_image_max_region_size();
    if (!unix_stack && image_span <= max_region - XXEMUL_PE_ARENA_SIZE) extra = XXEMUL_PE_ARENA_SIZE;
    if (image_span == 0u || image_span > max_region - extra || base > UINT64_MAX - image_span - extra) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    total = image_span + extra;
    if (entry < base || entry >= base + image_span ||
        ((mode == XXEMUL_MODE_X86_32 || mode == XXEMUL_MODE_ARM_A32 || mode == XXEMUL_MODE_ARM_T32 || (arch == XXEMUL_ARCH_MIPS && !mips64)) && base + total > UINT32_MAX)) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    if (((mode == XXEMUL_MODE_ARM_A32 || mode == XXEMUL_MODE_ARM_A64 || arch == XXEMUL_ARCH_MIPS) && (entry & 3u) != 0u) ||
        (mode == XXEMUL_MODE_ARM_T32 && (entry & 1u) != 0u)) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    emulator = xxemul_create_empty(arch, mode, base, (size_t)total, status);
    if (emulator == NULL) {
        return NULL;
    }
    stack_top = (base + total) & ~UINT64_C(15);
    if (unix_stack) {
        size_t word_size = (mode == XXEMUL_MODE_X86_64 || mode == XXEMUL_MODE_ARM_A64 || mips64) ? 8u : 4u;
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

static int image_format_enabled(xxemul_image_format format)
{
    switch (format) {
        case XXEMUL_IMAGE_COM:
        case XXEMUL_IMAGE_MZ: return XXEMUL_ENABLE_MSDOS;
        case XXEMUL_IMAGE_PE32:
        case XXEMUL_IMAGE_PE64: return XXEMUL_ENABLE_WINDOWS;
        case XXEMUL_IMAGE_ELF32:
        case XXEMUL_IMAGE_ELF64: return XXEMUL_ENABLE_ELF;
        case XXEMUL_IMAGE_MACHO32:
        case XXEMUL_IMAGE_MACHO64: return XXEMUL_ENABLE_DARWIN;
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
        if (!XXEMUL_ENABLE_MSDOS) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return NULL;
        }
        if (image == NULL || image_size == 0u || image_size > (size_t)LONG_MAX) return NULL;
        return xxemul_create_dos_at(XXEMUL_DOS_EXE, image, image_size, image_base, 0u, status);
    }
    if (format < XXEMUL_IMAGE_COM || format > XXEMUL_IMAGE_WINDOWS_NE || image == NULL || image_size == 0u || image_size > (size_t)LONG_MAX) {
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
    if (XXEMUL_ENABLE_MSDOS && (format == XXEMUL_IMAGE_COM || format == XXEMUL_IMAGE_MZ)) {
        return xxemul_create_dos_at((xxemul_dos_format)format, image, image_size, image_base, 0u, status);
    }
#if XXEMUL_ENABLE_WIN16
    if (format == XXEMUL_IMAGE_WINDOWS_NE) return xxemul_load_win16_ne(image, image_size, status);
#endif
    io = xx_io_mem_open_ro(image, image_size);
    if (io == NULL) {
        *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    switch (format) {
#if XXEMUL_ENABLE_OS2
        case XXEMUL_IMAGE_OS2_LX: emulator = xxemul_load_os2_lx((const uint8_t *)image, image_size, io, status); break;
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
        case XXEMUL_IMAGE_MACHO32:
        case XXEMUL_IMAGE_MACHO64: emulator = xxemul_load_macho(format, (const uint8_t *)image, image_size, io, status); break;
#endif
        default: *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE; emulator = NULL; break;
    }
    xx_io_close(io);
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
    if (path == NULL || format < XXEMUL_IMAGE_COM || format > XXEMUL_IMAGE_DOS_EXE) {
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
    if (size <= 0 || size > (int64_t)xxemul_image_max_file_size()) {
        xx_io_close(io);
        *status = format == XXEMUL_IMAGE_AMIGA_HUNK ? XXEMUL_STATUS_INVALID_IMAGE : XXEMUL_STATUS_UNSUPPORTED_IMAGE;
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
    emulator = create_image_from_source(format, image, (size_t)size, image_base, path, status);
    xx_mem_free(image);
    return emulator;
}

xxemul *xxemul_create_dos_file_at(xxemul_dos_format format, const char *path, uint64_t image_base,
                                  uint16_t conventional_kib, xxemul_status *status)
{
    xx_io_device *io;
    xxemul *emulator;
    uint8_t *image;
    int64_t size;
    xxemul_status local_status;

    if (status == NULL) status = &local_status;
    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!XXEMUL_ENABLE_MSDOS) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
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
