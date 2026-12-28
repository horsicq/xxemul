/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include "platforms/linux/xxemul_linux.h"

#include <xxfclib/formats/executable/elf/xx_elf.h>
#include "xxemul/xxemul_elf.h"

#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static xxemul *xxemul_load_elf_primary(xx_elf *elf, xxemul_image_format format, const uint8_t *image, const char *path, size_t image_size, uint64_t image_base, xxemul_status *status);

static void elf_index_static(xxemul *cpu, xx_elf *elf, const uint8_t *image, size_t size, xxemul_elf_shared *module, const char *dependency, int ppc_descriptor);
static void elf_index_exports(xxemul *cpu, xxemul_elf_shared *module, int take_strings, const char *dependency);

typedef struct xxemul_elf_image {
    struct xxemul_elf_image *next;
    uint64_t base, end, code;
    char path[];
} xxemul_elf_image;

static void elf_record_image(xxemul *cpu, const char *path, uint64_t base, uint64_t end, uint64_t code)
{
    if (!path || !*path || base >= end) return;
    size_t len = strlen(path) + 1;
    xxemul_elf_image *item = xx_mem_alloc(sizeof(*item) + len);
    if (!item) return;
    item->base = base;
    item->end = end;
    item->code = code;
    memcpy(item->path, path, len);
    item->next = cpu->elf_images;
    cpu->elf_images = item;
}

int xxemul_elf_visit_images(const xxemul *cpu, xxemul_elf_image_fn visit, void *user)
{
    if (!cpu || !visit || !cpu->elf_images) return 0;
    for (const xxemul_elf_image *m = cpu->elf_images; m; m = m->next) visit(user, m->path, m->base, m->end, m->code);
    return 1;
}

static int xxemul_elf_machine_mode(uint16_t machine, xxemul_image_format format, uint64_t *entry, xxemul_arch *arch, xxemul_mode *mode)
{
    switch (machine) {
        case 3u:
            if (format != XXEMUL_IMAGE_ELF32) return 0;
            *arch = XXEMUL_ARCH_X86;
            *mode = XXEMUL_MODE_X86_32;
            return 1;
        case 62u:
            if (format != XXEMUL_IMAGE_ELF64) return 0;
            *arch = XXEMUL_ARCH_X86;
            *mode = XXEMUL_MODE_X86_64;
            return 1;
        case 40u:
            if (format != XXEMUL_IMAGE_ELF32) return 0;
            *arch = XXEMUL_ARCH_ARM;
            *mode = (*entry & 1u) != 0u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            *entry &= ~UINT64_C(1);
            return 1;
        case 183u:
            if (format != XXEMUL_IMAGE_ELF64) return 0;
            *arch = XXEMUL_ARCH_ARM;
            *mode = XXEMUL_MODE_ARM_A64;
            return 1;
        case 8u:
            *arch = XXEMUL_ARCH_MIPS;
            *mode = format == XXEMUL_IMAGE_ELF64 ? XXEMUL_MODE_MIPS64 : XXEMUL_MODE_MIPS32;
            return 1;
        case 243u:
            if (!XXEMUL_ENABLE_RISCV) return 0;
            *arch = XXEMUL_ARCH_RISCV;
            *mode = format == XXEMUL_IMAGE_ELF64 ? XXEMUL_MODE_RISCV64 : XXEMUL_MODE_RISCV32;
            return 1;
        case 2u:
        case 18u:
        case 43u: /* EM_SPARC, EM_SPARC32PLUS, EM_SPARCV9 */
            if (!XXEMUL_ENABLE_SPARC || (format == XXEMUL_IMAGE_ELF64) != (machine == 43u)) return 0;
            *arch = XXEMUL_ARCH_SPARC;
            *mode = format == XXEMUL_IMAGE_ELF64 ? XXEMUL_MODE_SPARC64 : XXEMUL_MODE_SPARC32;
            return 1;
        default: return 0;
    }
}

static int shared_mips_flags_valid(uint32_t flags, unsigned width);
static uint64_t shared_word(const uint8_t *p, unsigned width, int big);
static xxemul *arm_link_executable(xx_elf *elf, const uint8_t *image, size_t size, const char *path, uint64_t entry, xxemul_mode mode, xxemul_status *status);

/* Both ELF paths require the complete first instruction in the file.
 * A 32-bit instruction can start on a halfword boundary with RVC. */
static int riscv_entry_backed(const uint8_t *code, uint64_t available)
{
    return available >= 2u && ((code[0] & 3u) != 3u || available >= 4u);
}

/* The FreeBSD dynamic linker's path in PT_INTERP: such a program is mapped as it
 * is, and the linker (xxemul_linux.c maps that) relocates it in the guest. */
int xxemul_elf_freebsd_dynamic(const uint8_t *image, size_t size)
{
    const int wide = size > 64u && image[4] == 2u;
    uint64_t table, i, count;
    if (size < 64u || memcmp(image, "\177ELF", 4) || image[5] != 1u || (image[4] != 1u && image[4] != 2u) || (image[7] != 9u && image[7] != 0u) ||
        (image[16] != 2u && image[16] != 3u) || image[17])
        return 0;
    table = shared_word(image + (wide ? 32 : 28), wide ? 8 : 4, 0);
    count = shared_word(image + (wide ? 56 : 44), 2, 0);
    if (shared_word(image + (wide ? 54 : 42), 2, 0) != (wide ? 56u : 32u) || table > size || count > (size - table) / (wide ? 56u : 32u)) return 0;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)table + (size_t)i * (wide ? 56u : 32u);
        uint64_t offset = shared_word(p + (wide ? 8 : 4), wide ? 8 : 4, 0), length = shared_word(p + (wide ? 32 : 16), wide ? 8 : 4, 0);
        if (shared_word(p, 4, 0) != 3u || offset > size || length > size - offset || length < 2u || image[offset + length - 1u]) continue;
        return !strcmp((const char *)image + (size_t)offset, "/libexec/ld-elf.so.1") || !strcmp((const char *)image + (size_t)offset, "/libexec/ld-elf32.so.1");
    }
    return 0;
}

/* A Linux program for x86 or ARM with a dynamic linker: its path goes to `name`. */
int xxemul_elf_linux_dynamic(const uint8_t *image, size_t size, char *name, size_t capacity)
{
    const int wide = size > 64u && image[4] == 2u;
    uint64_t table, i, count, machine;
    if (size < 64u || memcmp(image, "\177ELF", 4) || image[5] != 1u || (image[4] != 1u && image[4] != 2u) || (image[7] && image[7] != 3u && image[7] != 97u) ||
        (image[16] != 2u && image[16] != 3u) || image[17])
        return 0;
    machine = shared_word(image + 18, 2, 0);
    if (machine != (wide ? 62u : 3u) && machine != (wide ? 183u : 40u)) return 0;
    table = shared_word(image + (wide ? 32 : 28), wide ? 8 : 4, 0);
    count = shared_word(image + (wide ? 56 : 44), 2, 0);
    if (shared_word(image + (wide ? 54 : 42), 2, 0) != (wide ? 56u : 32u) || table > size || count > (size - table) / (wide ? 56u : 32u)) return 0;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)table + (size_t)i * (wide ? 56u : 32u);
        const uint64_t offset = shared_word(p + (wide ? 8 : 4), wide ? 8 : 4, 0), length = shared_word(p + (wide ? 32 : 16), wide ? 8 : 4, 0);
        if (shared_word(p, 4, 0) != 3u) continue;
        if (offset > size || length > size - offset || length < 6u || length > capacity || image[offset + length - 1u] || memcmp(image + (size_t)offset, "/lib", 4) ||
            strstr((const char *)image + (size_t)offset, "/ld") == NULL)
            return 0;
        memcpy(name, image + (size_t)offset, (size_t)length);
        return 1;
    }
    return 0;
}

/* The Linux dynamic linker started as a program: a library with an entry whose
 * own name is that of a linker (musl has it in its C library). It relocates
 * itself and maps the program from its arguments. */
int xxemul_elf_linux_linker(const uint8_t *image, size_t size)
{
    static const char *const names[] = {"ld-linux", "ld-musl-", "libc.musl-", "ld.so.", "ld64.so."};
    const int wide = size > 64u && image[4] == 2u;
    const unsigned width = wide ? 8u : 4u, entry_size = wide ? 56u : 32u;
    uint64_t table, i, count, machine, dynamic = 0, length = 0, strings = 0, name = 0;
    size_t k;
    if (size < 64u || memcmp(image, "\177ELF", 4) || image[5] != 1u || (image[4] != 1u && image[4] != 2u) || (image[7] && image[7] != 3u) || image[16] != 3u || image[17])
        return 0;
    machine = shared_word(image + 18, 2, 0);
    if (machine != (wide ? 62u : 3u) && machine != (wide ? 183u : 40u)) return 0;
    if (!shared_word(image + 24, width, 0)) return 0;
    table = shared_word(image + (wide ? 32 : 28), width, 0);
    count = shared_word(image + (wide ? 56 : 44), 2, 0);
    if (shared_word(image + (wide ? 54 : 42), 2, 0) != entry_size || table > size || count > (size - table) / entry_size) return 0;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)table + (size_t)i * entry_size;
        const uint64_t type = shared_word(p, 4, 0);
        if (type == 3u) return 0;
        if (type != 2u) continue;
        dynamic = shared_word(p + (wide ? 8 : 4), width, 0);
        length = shared_word(p + (wide ? 32 : 16), width, 0);
        if (dynamic > size || length > size - dynamic) return 0;
    }
    for (i = 0; i + 2u * width <= length; i += 2u * width) {
        const uint64_t tag = shared_word(image + (size_t)(dynamic + i), width, 0), value = shared_word(image + (size_t)(dynamic + i) + width, width, 0);
        if (!tag) break;
        if (tag == 5u) strings = value; /* DT_STRTAB */
        else if (tag == 14u) name = value; /* DT_SONAME */
    }
    if (!strings || !name) return 0;
    for (i = 0; i < count; ++i) { /* the address of the string table in the file */
        const uint8_t *p = image + (size_t)table + (size_t)i * entry_size;
        const uint64_t offset = shared_word(p + (wide ? 8 : 4), width, 0), address = shared_word(p + (wide ? 16 : 8), width, 0);
        const uint64_t file_size = shared_word(p + (wide ? 32 : 16), width, 0);
        if (shared_word(p, 4, 0) != 1u || strings < address || strings - address >= file_size || offset > size || file_size > size - offset) continue;
        length = file_size - (strings - address);
        if (name >= length) return 0;
        length -= name;
        p = image + (size_t)(offset + (strings - address) + name);
        if (memchr(p, 0, (size_t)length) == NULL) return 0;
        for (k = 0; k < sizeof(names) / sizeof(names[0]); ++k)
            if (!strncmp((const char *)p, names[k], strlen(names[k]))) return 1;
        return !strcmp((const char *)p, "libc.so");
    }
    return 0;
}

/* A NetBSD or OpenBSD program names its dynamic linker, or carries the note of that system:
 * 0 none, 1 with the linker, 2 static. Both are mapped as they are; the start
 * code of a static one relocates itself. */
static int elf_bsd_note(const uint8_t *image, size_t size, int open)
{
    const int wide = size > 64u && image[4] == 2u;
    uint64_t table, i, count;
    int found = 0;
    if (size < 64u || memcmp(image, "\177ELF", 4) || image[5] != 1u || (image[4] != 1u && image[4] != 2u) || (image[7] && !(open && image[7] == 12u)) || (image[16] != 2u && image[16] != 3u) || image[17]) return 0;
    table = shared_word(image + (wide ? 32 : 28), wide ? 8 : 4, 0);
    count = shared_word(image + (wide ? 56 : 44), 2, 0);
    if (shared_word(image + (wide ? 54 : 42), 2, 0) != (wide ? 56u : 32u) || table > size || count > (size - table) / (wide ? 56u : 32u)) return 0;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)table + (size_t)i * (wide ? 56u : 32u);
        const uint64_t offset = shared_word(p + (wide ? 8 : 4), wide ? 8 : 4, 0), length = shared_word(p + (wide ? 32 : 16), wide ? 8 : 4, 0);
        const uint64_t type = shared_word(p, 4, 0);
        uint64_t at = 0;
        if (offset > size || length > size - offset) continue;
        if (type == 3u && length >= 2u && !image[offset + length - 1u])
            return open ? !strcmp((const char *)image + (size_t)offset, "/usr/libexec/ld.so")
                        : !strcmp((const char *)image + (size_t)offset, "/libexec/ld.elf_so") || !strcmp((const char *)image + (size_t)offset, "/usr/libexec/ld.elf_so");
        while (type == 4u && length - at >= 12u) { /* name size, content size, type */
            const uint8_t *note = image + (size_t)(offset + at);
            const uint64_t name = shared_word(note, 4, 0), content = shared_word(note + 4, 4, 0);
            const uint64_t whole = 12u + ((name + 3u) & ~UINT64_C(3)) + ((content + 3u) & ~UINT64_C(3));
            if (whole > length - at) break;
            if (name == (open ? 8u : 7u) && content == 4u && shared_word(note + 8, 4, 0) == 1u && !memcmp(note + 12, open ? "OpenBSD" : "NetBSD", (size_t)name)) found = 2;
            at += whole;
        }
    }
    return shared_word(image + 24, wide ? 8 : 4, 0) ? found : 0; /* a library has no entry */
}

int xxemul_elf_netbsd(const uint8_t *image, size_t size)
{
    return elf_bsd_note(image, size, 0);
}

int xxemul_elf_openbsd(const uint8_t *image, size_t size)
{
    return elf_bsd_note(image, size, 1);
}

static xxemul *elf_map_dynamic(const uint8_t *image, size_t size, const char *path, xxemul_status *status)
{
    const int wide = image[4] == 2u;
    const unsigned width = wide ? 8u : 4u, entry_size = wide ? 56u : 32u;
    const uint64_t table = shared_word(image + (wide ? 32 : 28), width, 0), count = shared_word(image + (wide ? 56 : 44), 2, 0);
    uint64_t entry = shared_word(image + 24, width, 0), low = UINT64_MAX, high = 0, bias = 0, i;
    xxemul_arch arch;
    xxemul_mode mode;
    xxemul *emulator;
    int pass;
    *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (!xxemul_elf_machine_mode((uint16_t)shared_word(image + 18, 2, 0), wide ? XXEMUL_IMAGE_ELF64 : XXEMUL_IMAGE_ELF32, &entry, &arch, &mode) ||
        (arch != XXEMUL_ARCH_X86 && arch != XXEMUL_ARCH_ARM))
        return NULL;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    emulator = NULL;
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < count; ++i) {
            const uint8_t *p = image + (size_t)table + (size_t)i * entry_size;
            const uint64_t offset = shared_word(p + (wide ? 8 : 4), width, 0), address = shared_word(p + (wide ? 16 : 8), width, 0);
            const uint64_t file_size = shared_word(p + (wide ? 32 : 16), width, 0), memory = shared_word(p + (wide ? 40 : 20), width, 0);
            if (shared_word(p, 4, 0) != 1u || !memory) continue;
            if (file_size > memory || offset > size || file_size > size - offset || address > (UINT64_C(1) << 46) || memory > (UINT64_C(1) << 46)) goto invalid;
            if (pass) xx_mem_copy(emulator->region_data + (size_t)(address - low), image + (size_t)offset, (size_t)file_size);
            else {
                if (address < low) low = address;
                if (address + memory > high) high = address + memory;
            }
        }
        if (pass) break;
        if (high <= low) goto invalid;
        low &= ~UINT64_C(0xfff);
        if (image[16] == 3u) bias = (wide ? UINT64_C(0x200000) : UINT64_C(0x400000)) - (low < 0x200000u ? 0u : low);
        /* A linker leaves the usual place to the program it is going to map. */
        if (xxemul_elf_linux_linker(image, size)) bias = UINT64_C(0x40000000) - low;
        emulator = xxemul_image_allocate(arch, mode, low + bias, high - low, entry + bias, 1, status);
        if (emulator == NULL) return NULL;
    }
    elf_record_image(emulator, path, low + bias, high + bias, entry + bias);
    emulator->elf_as_is = 1u;
    *status = XXEMUL_STATUS_OK;
    return emulator;
invalid:
    xxemul_destroy(emulator);
    return NULL;
}

xxemul *xxemul_load_elf(xxemul_image_format format, const uint8_t *image, size_t image_size, xx_io_device *io, uint64_t image_base, const char *path, xxemul_status *status)
{
    xx_elf elf;
    xxemul *emulator = NULL;
    xxemul_arch arch;
    xxemul_mode mode;
    uint64_t entry;
    uint64_t base = UINT64_MAX;
    uint64_t end = 0u;
    uint64_t index;
    uint64_t ppc_toc = 0;
    int ppc_descriptor = 0;
    int entry_mapped = 0, needs_libraries = 0;
    char linker[256];

    xx_elf_init(&elf, io, 0);
    if (xxemul_elf_freebsd_dynamic(image, image_size) || xxemul_elf_netbsd(image, image_size) || xxemul_elf_openbsd(image, image_size)) {
        emulator = image_base ? NULL : elf_map_dynamic(image, image_size, path, status);
        if (image_base) *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        goto done;
    }
    if (image_base == 0u && xxemul_elf_linux_dynamic(image, image_size, linker, sizeof(linker)) && (path == NULL || image[18] == 3u || image[18] == 62u)) {
        /* Its dynamic linker does the work. For ARM the libraries next to the program come first (arm_link_executable). */
        emulator = elf_map_dynamic(image, image_size, path, status);
        goto done;
    }
    if (image_base == 0u && xxemul_elf_linux_linker(image, image_size)) {
        emulator = elf_map_dynamic(image, image_size, path, status);
        goto done;
    }
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    /* Runtime loading of ET_DYN is governed by its program/dynamic tables.
     * Packed objects can retain an out-of-file section table that the full
     * format parser rejects, although DT_HASH bounds all required symbols. */
    if (image_size >= 20u && !memcmp(image, "\177ELF", 4) && image[4] == (format == XXEMUL_IMAGE_ELF64 ? 2u : 1u) &&
        ((image[5] == 1u && image[16] == 3u && image[17] == 0u) || (image[5] == 2u && image[16] == 0u && image[17] == 3u))) {
        emulator = xxemul_load_elf_primary(&elf, format, image, path, image_size, image_base, status);
        goto done;
    }
    if (!xx_elf_handle_base_info(&elf.format, NULL) || xx_elf_is_64(&elf) != (format == XXEMUL_IMAGE_ELF64)) {
        goto done;
    }
    if (xx_elf_get_type(&elf) == 3u) {
        emulator = xxemul_load_elf_primary(&elf, format, image, path, image_size, image_base, status);
        goto done;
    }
    if (image_base != 0u) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        goto done;
    }
    if (xx_elf_get_type(&elf) != XX_ELF_TYPE_EXEC || (elf.data_encoding != XX_ELF_DATA_LSB && elf.data_encoding != XX_ELF_DATA_MSB)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        goto done;
    }
    entry = xx_elf_get_entry_point(&elf);
    if (xx_elf_get_machine(&elf) == 23u) { /* EM_SPU, standalone local-store image */
        if (!XXEMUL_ENABLE_SPU || format != XXEMUL_IMAGE_ELF32 || elf.data_encoding != XX_ELF_DATA_MSB ||
            image_size < 52u || image[7] != 0 || shared_word(image + 36, 4, 1) || xx_elf_get_number_of_program_headers(&elf) > 128u) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
        /* The general ELF parser clips p_filesz at EOF for packed Linux
         * executables. Standalone SPU segments must actually be present. */
        uint64_t phoff = shared_word(image + 28, 4, 1);
        uint64_t count = shared_word(image + 44, 2, 1);
        if ((entry & 3u) || phoff < 52 || phoff > image_size || shared_word(image + 42, 2, 1) != 32 ||
            count != xx_elf_get_number_of_program_headers(&elf) || count > (image_size - phoff) / 32u) goto done;
        for (index = 0; index < count; ++index) {
            const xx_elf_program_header *ph = xx_elf_get_program_header(&elf, index);
            if (!ph || (ph->type == XX_ELF_PROGRAM_LOAD && ph->file_size != shared_word(image + phoff + 32 * index + 16, 4, 1))) goto done;
        }
        arch = XXEMUL_ARCH_SPU;
        mode = XXEMUL_MODE_SPU_32;
    } else if (xx_elf_get_machine(&elf) == 20u || xx_elf_get_machine(&elf) == 21u) {
        int wide = format == XXEMUL_IMAGE_ELF64;
        int big = elf.data_encoding == XX_ELF_DATA_MSB;
        uint32_t flags;
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        if (!XXEMUL_ENABLE_PPC || wide != (xx_elf_get_machine(&elf) == 21u) ||
            image_size < (wide ? 64u : 52u) || (image[7] != 0 && image[7] != 3)) goto done;
        flags = (uint32_t)shared_word(image + (wide ? 48 : 36), 4, big);
        if ((!wide && flags) || (wide && flags > 2u)) goto done;
        arch = XXEMUL_ARCH_PPC;
        mode = wide ? (big ? XXEMUL_MODE_PPC64_BE : XXEMUL_MODE_PPC64_LE)
                    : (big ? XXEMUL_MODE_PPC32_BE : XXEMUL_MODE_PPC32_LE);
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        /* ELFv1 entry is an OPD descriptor. For an unspecified ABI accept a
         * direct entry in executable code or a BE descriptor in data. */
        if (wide && (flags == 1 || (!flags && big))) {
            for (index = 0; index < xx_elf_get_number_of_program_headers(&elf); ++index) {
                const xx_elf_program_header *ph = xx_elf_get_program_header(&elf, index);
                uint64_t delta;
                const uint8_t *opd;
                if (!ph || ph->type != XX_ELF_PROGRAM_LOAD || entry < ph->virtual_address) continue;
                delta = entry - ph->virtual_address;
                if (delta >= ph->file_size || (!flags && (ph->flags & 1u))) continue;
                if ((entry & 7u) || ph->offset > image_size || ph->file_size > image_size - ph->offset || ph->file_size - delta < 24u) goto done;
                opd = image + ph->offset + delta;
                entry = shared_word(opd, 8, big);
                ppc_toc = shared_word(opd + 8, 8, big);
                ppc_descriptor = 1;
                break;
            }
            if (flags == 1 && !ppc_descriptor) goto done;
        }
    } else if (xx_elf_get_machine(&elf) == 8u && format == XXEMUL_IMAGE_ELF64) {
        int big = elf.data_encoding == XX_ELF_DATA_MSB;
        if (image_size < 64u || !shared_mips_flags_valid((uint32_t)shared_word(image + 48, 4, big), 8u)) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
        arch = XXEMUL_ARCH_MIPS;
        mode = big ? XXEMUL_MODE_MIPS64_BE : XXEMUL_MODE_MIPS64;
    } else if (xx_elf_get_machine(&elf) == 8u && format == XXEMUL_IMAGE_ELF32) {
        uint32_t flags, isa, abi;
        int big = elf.data_encoding == XX_ELF_DATA_MSB;
        if (image_size < 52u) goto done;
        flags = big ? ((uint32_t)image[36] << 24) | ((uint32_t)image[37] << 16) | ((uint32_t)image[38] << 8) | image[39]
                    : image[36] | ((uint32_t)image[37] << 8) | ((uint32_t)image[38] << 16) | ((uint32_t)image[39] << 24);
        isa = flags & 0xf0000000u;
        abi = flags & 0x0000f000u;
        /* Standard MIPS I/II or MIPS32/r2, o32 only. Compressed encodings,
         * n32/n64 and release6 have different execution/ABI semantics. */
        if ((flags & 0x06000020u) || (abi && abi != 0x1000u) || (isa != 0u && isa != 0x10000000u && isa != 0x50000000u && isa != 0x70000000u)) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
        arch = XXEMUL_ARCH_MIPS;
        mode = big ? XXEMUL_MODE_MIPS32_BE : XXEMUL_MODE_MIPS32;
    } else if (!xxemul_elf_machine_mode(xx_elf_get_machine(&elf), format, &entry, &arch, &mode) || (elf.data_encoding != XX_ELF_DATA_LSB) != (arch == XXEMUL_ARCH_SPARC)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        goto done;
    }
    if (arch == XXEMUL_ARCH_RISCV) {
        size_t offset = format == XXEMUL_IMAGE_ELF64 ? 48u : 36u;
        if (image_size < offset + 4u || (image[7] != 0 && image[7] != 3) || (entry & 1u) ||
            (shared_word(image + offset, 4, 0) & ~UINT64_C(7))) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
    }
    for (index = 0u; index < xx_elf_get_number_of_program_headers(&elf); ++index) {
        const xx_elf_program_header *program = xx_elf_get_program_header(&elf, index);
        uint64_t program_end;

        if (program == NULL) {
            goto done;
        }
        /* The static MIPS/PPC/SPU loader has no guest interpreter or dynamic linker. */
        if ((arch == XXEMUL_ARCH_MIPS || arch == XXEMUL_ARCH_PPC || arch == XXEMUL_ARCH_SPU || arch == XXEMUL_ARCH_RISCV || arch == XXEMUL_ARCH_SPARC) && (program->type == 2u || program->type == 3u)) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            goto done;
        }
        if (arch == XXEMUL_ARCH_ARM && path && program->type == 2u) { /* PT_DYNAMIC */
            unsigned width = format == XXEMUL_IMAGE_ELF64 ? 8u : 4u;
            uint64_t pos;
            if (program->offset > image_size || program->file_size > image_size - program->offset ||
                program->file_size % (2u * width) || program->file_size > 4096u * 2u * width) goto done;
            for (pos = 0; pos < program->file_size; pos += 2u * width) {
                uint64_t tag = shared_word(image + program->offset + pos, width, 0);
                if (!tag) break;
                if (tag == 1u) needs_libraries = 1; /* DT_NEEDED */
            }
        }
        if (program->type != XX_ELF_PROGRAM_LOAD) {
            continue;
        }
        if (program->file_size > program->memory_size || program->offset > image_size || program->virtual_address > UINT64_MAX - program->memory_size) {
            goto done;
        }
        if ((arch == XXEMUL_ARCH_PPC || arch == XXEMUL_ARCH_SPU) && program->file_size > image_size - program->offset) goto done;
        if (program->memory_size == 0u) {
            continue;
        }
        /* UPX-packed ELFs give the first PT_LOAD a file_size rounded up to a
         * page, which can run a few bytes past the physical end of the file;
         * the kernel simply zero-fills the tail. Tolerate that here rather
         * than rejecting the image - the copy below clamps to what exists. */
        program_end = program->virtual_address + program->memory_size;
        if (arch == XXEMUL_ARCH_SPU) {
            /* The SPU has 256 KiB of local store. An overlay needs a manager
             * and must not silently overwrite an earlier segment. */
            if (program_end > 0x40000u) goto done;
            for (uint64_t j = 0; j < index; ++j) {
                const xx_elf_program_header *prev = xx_elf_get_program_header(&elf, j);
                if (prev->type == XX_ELF_PROGRAM_LOAD && prev->memory_size && prev->virtual_address < program_end &&
                    program->virtual_address < prev->virtual_address + prev->memory_size) {
                    *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
                    goto done;
                }
            }
        }
        if (program->virtual_address < base) {
            base = program->virtual_address;
        }
        if (program_end > end) {
            end = program_end;
        }
        if (entry >= program->virtual_address && entry < program_end && (program->flags & 1u) != 0u) {
            if ((arch == XXEMUL_ARCH_PPC || arch == XXEMUL_ARCH_SPU) &&
                (program->file_size < 4u || entry - program->virtual_address > program->file_size - 4u)) goto done;
            if (arch == XXEMUL_ARCH_RISCV) {
                uint64_t delta = entry - program->virtual_address;
                if (program->file_size > image_size - program->offset || delta >= program->file_size ||
                    !riscv_entry_backed(image + program->offset + delta, program->file_size - delta))
                    goto done;
            }
            entry_mapped = 1;
        }
    }
    if (base == UINT64_MAX || !entry_mapped) {
        goto done;
    }
    if (needs_libraries) {
        emulator = arm_link_executable(&elf, image, image_size, path, entry, mode, status);
        goto done;
    }
    base &= ~UINT64_C(0xfff);
#if XXEMUL_ENABLE_SPU
    if (arch == XXEMUL_ARCH_SPU) {
        base = 0;
        emulator = xxemul_create_empty(arch, mode, 0, 0x40000u, status);
        if (emulator) xxemul_spu_init(emulator, entry, 0x40000u);
    } else
#endif
    {
        emulator = xxemul_image_allocate(arch, mode, base, end - base, entry, 1, status);
    }
    /* MIPS PIC entry prologues derive the GOT from the function address
     * in t9 (EF_MIPS_PIC / EF_MIPS_CPIC). Keep non-PIC startup unchanged. */
    if (emulator && arch == XXEMUL_ARCH_MIPS &&
        (shared_word(image + (format == XXEMUL_IMAGE_ELF64 ? 48 : 36), 4, elf.data_encoding == XX_ELF_DATA_MSB) & 6u)) {
        if (format == XXEMUL_IMAGE_ELF64) emulator->mips64.gpr[25] = entry;
        else emulator->mips.gpr[25] = (uint32_t)entry;
    }
    if (emulator && arch == XXEMUL_ARCH_PPC && format == XXEMUL_IMAGE_ELF64) {
        if (ppc_descriptor) emulator->ppc.gpr[2] = ppc_toc;
        else emulator->ppc.gpr[12] = entry;
    }
    if (emulator == NULL) {
        goto done;
    }
    for (index = 0u; index < xx_elf_get_number_of_program_headers(&elf); ++index) {
        const xx_elf_program_header *program = xx_elf_get_program_header(&elf, index);

        if (program->type == XX_ELF_PROGRAM_LOAD && program->file_size != 0u) {
            uint64_t copy = program->file_size;
            if (copy > image_size - program->offset) copy = image_size - program->offset; /* clamp to the file */
            xx_mem_copy(emulator->region_data + (size_t)(program->virtual_address - base), image + (size_t)program->offset, (size_t)copy);
        }
    }
    elf_record_image(emulator, path, base, end, entry);
    elf_index_static(emulator, &elf, image, image_size, NULL, NULL, ppc_descriptor);
done:
    if (emulator == NULL && image_base == 0u) { /* a Linux program that needs its dynamic linker */
        if (xxemul_elf_linux_dynamic(image, image_size, linker, sizeof(linker))) emulator = elf_map_dynamic(image, image_size, path, status);
    }
    xx_elf_destroy(&elf);
    return emulator;
}

/* Shared objects deliberately have a separate API: no dependency loading,
 * host execution, implicit symbol stubs, or executable-entry assumptions. */
#define ELF_SHARED_MAX_PHDRS 128u
#define ELF_SHARED_MAX_DYNAMIC 4096u
#define ELF_SHARED_MAX_INITIALIZERS 4096u

typedef struct shared_segment {
    uint64_t address, offset, file_size, memory_size;
    uint32_t flags;
} shared_segment;

typedef struct shared_symbol {
    uint64_t value, size, resolved;
    uint32_t name;
    uint16_t section, version;
    uint8_t info, other, was_resolved;
} shared_symbol;

typedef struct shared_dynamic {
    uint64_t hash, gnu_hash, strings, string_size, symbols, symbol_size;
    uint64_t rel, rel_size, rel_entry, rela, rela_size, rela_entry;
    uint64_t jump_rel, jump_size, jump_kind, init, init_array, init_array_size;
    uint64_t versions, version_need, version_need_count, version_def, version_def_count;
    uint64_t plt_got, mips_local_gotno, mips_symtabno, mips_gotsym;
    uint64_t mips_rld_version, mips_flags, mips_gp_value;
    uint64_t seen;
} shared_dynamic;

struct xxemul_elf_shared {
    xxemul *emulator;
    xxemul_elf_shared_info info;
    xxemul_elf_shared_config config;
    shared_segment segments[ELF_SHARED_MAX_PHDRS];
    size_t segment_count, allocated;
    shared_symbol *symbols;
    uint32_t symbol_count;
    char *strings;
    size_t string_size;
    const char **version_names;
    size_t version_count;
    uint64_t *initializers;
    size_t initializer_count;
    uint64_t dynamic_address, dynamic_size, init;
    uint64_t primary_return, primary_stack, primary_expected_sp, selected_function;
    uint64_t primary_argc, primary_argv, primary_envp;
    uint64_t primary_array, primary_array_count, primary_array_index;
    unsigned primary_stage;
    char primary_error[256];
    unsigned width, big_endian;
    int executable;
    uint64_t mips_got, mips_got_size, mips_gotsym, mips_gp;
};

typedef struct shared_input {
    const uint8_t *data;
    size_t size;
    xxemul_elf_shared *module;
    xxemul_elf_result *result;
} shared_input;

static uint64_t shared_word(const uint8_t *p, unsigned width, int big)
{
    uint64_t value = 0;
    unsigned i;
    for (i = 0; i < width; ++i) value |= (uint64_t)p[i] << ((big ? width - 1u - i : i) * 8u);
    return value;
}
static uint16_t shared_u16(const uint8_t *p, int big)
{
    return (uint16_t)shared_word(p, 2u, big);
}
static uint32_t shared_u32(const uint8_t *p, int big)
{
    return (uint32_t)shared_word(p, 4u, big);
}
static uint64_t shared_u64(const uint8_t *p, int big)
{
    return shared_word(p, 8u, big);
}
static void shared_store(uint8_t *p, uint64_t value, unsigned width, int big)
{
    unsigned i;
    for (i = 0; i < width; ++i) p[i] = (uint8_t)(value >> ((big ? width - 1u - i : i) * 8u));
}
static int shared_mips_flags_valid(uint32_t flags, unsigned width)
{
    uint32_t isa = flags & UINT32_C(0xf0000000), abi = flags & UINT32_C(0x0000f000);
    /* Standard fixed-width MIPS I/II or MIPS32/r2, o32. Compressed ASEs,
     * n32/on32, the old FP64 ABI and other register-width profiles differ. */
    if (width == 8u) return !(flags & UINT32_C(0x0f000260)) && !abi && (isa == UINT32_C(0x60000000) || isa == UINT32_C(0x80000000));
    return !(flags & UINT32_C(0x0f000260)) && (!abi || abi == UINT32_C(0x1000)) &&
           (!isa || isa == UINT32_C(0x10000000) || isa == UINT32_C(0x50000000) || isa == UINT32_C(0x70000000));
}
static int shared_fail(shared_input *input, xxemul_status status, const char *format, ...)
{
    va_list arguments;
    input->result->status = status;
    va_start(arguments, format);
    (void)vsnprintf(input->result->diagnostic, sizeof(input->result->diagnostic), format, arguments);
    va_end(arguments);
    return 0;
}
static int shared_file_range(const shared_input *input, uint64_t offset, uint64_t size)
{
    return offset <= input->size && size <= input->size - (size_t)offset;
}
/* Dynamic metadata must have physical file bytes, not merely zero-filled BSS. */
static const uint8_t *shared_raw(const shared_input *input, uint64_t address, uint64_t size)
{
    size_t i;
    for (i = 0; i < input->module->segment_count; ++i) {
        const shared_segment *segment = &input->module->segments[i];
        uint64_t relative;
        if (address < segment->address) continue;
        relative = address - segment->address;
        if (relative <= segment->file_size && size <= segment->file_size - relative && shared_file_range(input, segment->offset + relative, size))
            return input->data + (size_t)(segment->offset + relative);
    }
    return NULL;
}
static uint8_t *shared_mapped(xxemul_elf_shared *module, uint64_t address, uint64_t size, int executable)
{
    size_t i;
    for (i = 0; i < module->segment_count; ++i) {
        const shared_segment *segment = &module->segments[i];
        uint64_t relative;
        if (address < segment->address || (executable && !(segment->flags & 1u))) continue;
        relative = address - segment->address;
        if (relative <= segment->memory_size && size <= segment->memory_size - relative)
            return module->emulator->region_data + (size_t)(module->info.load_bias + address - module->info.image_address);
    }
    return NULL;
}
/* RISC-V function pointers use even byte addresses. Check the first
 * instruction again when calling a live initializer array entry. */
static int shared_callable(xxemul_elf_shared *module, uint64_t address)
{
    if (module->info.arch != XXEMUL_ARCH_RISCV) return shared_mapped(module, address, 1, 1) != NULL;
    if (address & 1u) return 0;
    const uint8_t *code = shared_mapped(module, address, 2, 1);
    return code && ((code[0] & 3u) != 3u || shared_mapped(module, address, 4, 1));
}

static void *shared_alloc(shared_input *input, size_t count, size_t size)
{
    size_t bytes;
    void *memory;
    if (size && count > SIZE_MAX / size) {
        shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF metadata allocation overflow");
        return NULL;
    }
    bytes = count * size;
    if (bytes > input->module->config.max_memory_bytes - input->module->allocated) {
        shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF memory budget exceeded");
        return NULL;
    }
    memory = xx_mem_calloc(count ? count : 1, size ? size : 1);
    if (!memory) {
        shared_fail(input, XXEMUL_STATUS_OUT_OF_MEMORY, "ELF metadata allocation failed");
        return NULL;
    }
    input->module->allocated += bytes;
    return memory;
}
static int shared_page_size(size_t requested, size_t *rounded)
{
    if (requested > SIZE_MAX - 4095u) return 0;
    *rounded = (requested + 4095u) & ~(size_t)4095u;
    return *rounded != 0;
}

static int shared_headers(shared_input *input, uint64_t *dynamic_address, uint64_t *dynamic_size, uint64_t *section_offset, uint16_t *section_count,
                          uint16_t *section_entry, int primary)
{
    xxemul_elf_shared *module = input->module;
    const uint8_t *data = input->data;
    uint64_t phoff, low = UINT64_MAX, high = 0, entry = 0, first_exec = UINT64_MAX;
    uint64_t dynamic_offset = 0;
    uint16_t phcount, phsize;
    unsigned i;
    int is64;
    if (input->size < 52 || memcmp(data, "\177ELF", 4) || (data[4] != 1 && data[4] != 2) || (data[5] != 1 && data[5] != 2) || data[6] != 1)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "expected supported ELF32/ELF64 byte order");
    is64 = data[4] == 2;
    module->width = is64 ? 8u : 4u;
    module->big_endian = data[5] == 2;
    if (input->size < (is64 ? 64u : 52u) || shared_u16(data + 16, module->big_endian) != (module->executable ? 2 : 3) || shared_u32(data + 20, module->big_endian) != 1)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "expected an ET_DYN shared ELF image");
    module->info.machine = shared_u16(data + 18, module->big_endian);
    if (!xxemul_elf_machine_mode(module->info.machine, is64 ? XXEMUL_IMAGE_ELF64 : XXEMUL_IMAGE_ELF32, &entry, &module->info.arch, &module->info.mode))
        return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported shared ELF machine %u", module->info.machine);
    /* RISC-V call setup belongs to the primary Linux process loader.
     * Do not offer the separate host-driven shared library API. */
    if (module->info.arch == XXEMUL_ARCH_RISCV &&
        (!primary || (shared_u32(data + (is64 ? 48u : 36u), 0) & ~7u)))
        return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "expected a supported primary RISC-V ELF");
    if (module->info.machine == 8u) {
        if (!shared_mips_flags_valid(shared_u32(data + (is64 ? 48u : 36u), module->big_endian), module->width))
            return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported MIPS shared ELF ISA or ABI flags");
        module->info.mode = is64 ? (module->big_endian ? XXEMUL_MODE_MIPS64_BE : XXEMUL_MODE_MIPS64) : (module->big_endian ? XXEMUL_MODE_MIPS32_BE : XXEMUL_MODE_MIPS32);
    } else if (module->big_endian) return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "big-endian shared ELF is supported only for MIPS");
    phoff = is64 ? shared_u64(data + 32, module->big_endian) : shared_u32(data + 28, module->big_endian);
    phsize = shared_u16(data + (is64 ? 54 : 42), module->big_endian);
    phcount = shared_u16(data + (is64 ? 56 : 44), module->big_endian);
    *section_offset = is64 ? shared_u64(data + 40, module->big_endian) : shared_u32(data + 32, module->big_endian);
    *section_entry = shared_u16(data + (is64 ? 58 : 46), module->big_endian);
    *section_count = shared_u16(data + (is64 ? 60 : 48), module->big_endian);
    if (shared_u16(data + (is64 ? 52 : 40), module->big_endian) != (is64 ? 64u : 52u) || phsize != (is64 ? 56u : 32u) || !phcount || phcount > ELF_SHARED_MAX_PHDRS ||
        !shared_file_range(input, phoff, (uint64_t)phsize * phcount))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid/bounded ELF program header table");
    for (i = 0; i < phcount; ++i) {
        const uint8_t *p = data + (size_t)phoff + (size_t)i * phsize;
        uint32_t type = shared_u32(p, module->big_endian), flags = shared_u32(p + (is64 ? 4 : 24), module->big_endian);
        uint64_t offset = is64 ? shared_u64(p + 8, module->big_endian) : shared_u32(p + 4, module->big_endian);
        uint64_t address = is64 ? shared_u64(p + 16, module->big_endian) : shared_u32(p + 8, module->big_endian);
        uint64_t file_size = is64 ? shared_u64(p + 32, module->big_endian) : shared_u32(p + 16, module->big_endian);
        uint64_t memory_size = is64 ? shared_u64(p + 40, module->big_endian) : shared_u32(p + 20, module->big_endian);
        uint64_t alignment = is64 ? shared_u64(p + 48, module->big_endian) : shared_u32(p + 28, module->big_endian);
        if (type == 7 && memory_size) return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "ELF TLS is not supported");
        if (type == 2) {
            if (*dynamic_size || !file_size || file_size > memory_size) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid/duplicate PT_DYNAMIC");
            *dynamic_address = address;
            *dynamic_size = file_size;
            dynamic_offset = offset;
        }
        if (type != 1 || !memory_size) continue;
        if (file_size > memory_size || !shared_file_range(input, offset, file_size) || address > UINT64_MAX - memory_size ||
            (alignment > 1 && ((alignment & (alignment - 1)) || (address & (alignment - 1)) != (offset & (alignment - 1)))))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid PT_LOAD extent/alignment");
        {
            size_t j;
            for (j = 0; j < module->segment_count; ++j) {
                const shared_segment *s = &module->segments[j];
                if (address < s->address + s->memory_size && s->address < address + memory_size)
                    return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "overlapping PT_LOAD segments are not supported");
            }
        }
        module->segments[module->segment_count].address = address;
        module->segments[module->segment_count].offset = offset;
        module->segments[module->segment_count].file_size = file_size;
        module->segments[module->segment_count].memory_size = memory_size;
        module->segments[module->segment_count++].flags = flags;
        if (address < low) low = address;
        if (address + memory_size > high) high = address + memory_size;
        if ((flags & 1u) && address < first_exec) first_exec = address;
    }
    if (!module->segment_count || !*dynamic_size || first_exec == UINT64_MAX || high > UINT64_MAX - 4095)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "shared ELF needs loadable code and dynamic metadata");
    if (!shared_file_range(input, dynamic_offset, *dynamic_size) || shared_raw(input, *dynamic_address, *dynamic_size) != data + (size_t)dynamic_offset)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "PT_DYNAMIC does not match its file-backed PT_LOAD range");
    low &= ~UINT64_C(4095);
    high = (high + 4095) & ~UINT64_C(4095);
    if (module->info.load_bias & 4095u) return shared_fail(input, XXEMUL_STATUS_INVALID_ARGUMENT, "ELF load bias must be page aligned");
    {
        uint64_t span = high - low, total;
        size_t auxiliary, stack;
        xxemul_status status;
        if (!shared_page_size(module->config.auxiliary_bytes, &auxiliary) || !shared_page_size(module->config.stack_bytes, &stack) || span > SIZE_MAX ||
            span > UINT64_MAX - auxiliary || span + auxiliary > UINT64_MAX - stack)
            return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF arena size overflow");
        total = span + auxiliary + stack;
        if (total > module->config.max_memory_bytes - module->allocated || module->info.load_bias > UINT64_MAX - low ||
            module->info.load_bias + low > UINT64_MAX - total || (!is64 && module->info.load_bias + low + total - 1 > UINT32_MAX))
            return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF mapped memory exceeds budget/address width");
        module->info.image_address = module->info.load_bias + low;
        module->info.image_size = (size_t)span;
        module->info.auxiliary_address = module->info.image_address + span;
        module->info.auxiliary_size = auxiliary;
        module->info.stack_address = module->info.auxiliary_address + auxiliary;
        module->info.stack_size = stack;
        module->emulator = xxemul_create_empty(module->info.arch, module->info.mode, module->info.image_address, (size_t)total, &status);
        if (!module->emulator) return shared_fail(input, status, "ELF guest CPU allocation failed");
        module->allocated += (size_t)total;
        if (module->info.arch == XXEMUL_ARCH_X86) {
            module->emulator->x86.ip = module->info.load_bias + first_exec;
            module->emulator->x86.flags = 2;
            module->emulator->x86.gpr[XXEMUL_X86_RSP] = (module->info.image_address + total) & ~UINT64_C(15);
        } else if (module->info.arch == XXEMUL_ARCH_ARM) {
            module->emulator->arm.pc = module->info.load_bias + first_exec;
            module->emulator->arm_flat = module->info.mode == XXEMUL_MODE_ARM_A64;
            module->emulator->arm.sp = (module->info.image_address + total) & ~UINT64_C(15);
        } else if (module->info.arch == XXEMUL_ARCH_RISCV) {
#if XXEMUL_ENABLE_RISCV
            xxemul_riscv_init(module->emulator, module->info.load_bias + first_exec, module->info.image_address + total);
#endif
        } else if (is64) {
            module->emulator->mips64.pc = module->info.load_bias + first_exec;
            module->emulator->mips64.gpr[29] = (module->info.image_address + total) & ~UINT64_C(15);
        } else {
            module->emulator->mips.pc = (uint32_t)(module->info.load_bias + first_exec);
            module->emulator->mips.gpr[29] = (uint32_t)((module->info.image_address + total) & ~UINT64_C(7));
        }
    }
    for (i = 0; i < module->segment_count; ++i) {
        const shared_segment *s = &module->segments[i];
        xx_mem_copy(shared_mapped(module, s->address, s->file_size, 0), data + (size_t)s->offset, (size_t)s->file_size);
    }
    return 1;
}

static int shared_dynamic_info(shared_input *input, uint64_t address, uint64_t size, shared_dynamic *dynamic)
{
    xxemul_elf_shared *module = input->module;
    unsigned width = module->width;
    uint64_t i, count = size / (width * 2u);
    const uint8_t *data = shared_raw(input, address, size);
    if (!data || size % (width * 2u) || count > ELF_SHARED_MAX_DYNAMIC) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid/bounded PT_DYNAMIC extent");
    for (i = 0; i < count; ++i) {
        uint64_t tag = shared_word(data + (size_t)i * width * 2u, width, module->big_endian);
        uint64_t value = shared_word(data + (size_t)i * width * 2u + width, width, module->big_endian);
        uint64_t *destination = NULL;
        unsigned bit = 0;
        if (!tag) {
            if ((dynamic->rel && ((dynamic->seen & (UINT64_C(1) << 12)) == 0 || (dynamic->seen & (UINT64_C(1) << 13)) == 0)) ||
                (dynamic->rela && ((dynamic->seen & (UINT64_C(1) << 6)) == 0 || (dynamic->seen & (UINT64_C(1) << 7)) == 0)) ||
                (dynamic->jump_rel && ((dynamic->seen & (UINT64_C(1) << 1)) == 0 || (dynamic->seen & (UINT64_C(1) << 14)) == 0)) ||
                (dynamic->init_array && (dynamic->seen & (UINT64_C(1) << 17)) == 0))
                return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "missing companion ELF dynamic size/entry tags");
            return 1;
        }
        switch (tag) {
            case 3:
                destination = &dynamic->plt_got;
                bit = 24;
                break;
            case 2:
                destination = &dynamic->jump_size;
                bit = 1;
                break;
            case 4:
                destination = &dynamic->hash;
                bit = 2;
                break;
            case 5:
                destination = &dynamic->strings;
                bit = 3;
                break;
            case 6:
                destination = &dynamic->symbols;
                bit = 4;
                break;
            case 7:
                destination = &dynamic->rela;
                bit = 5;
                break;
            case 8:
                destination = &dynamic->rela_size;
                bit = 6;
                break;
            case 9:
                destination = &dynamic->rela_entry;
                bit = 7;
                break;
            case 10:
                destination = &dynamic->string_size;
                bit = 8;
                break;
            case 11:
                destination = &dynamic->symbol_size;
                bit = 9;
                break;
            case 12:
                destination = &dynamic->init;
                bit = 10;
                break;
            case 17:
                destination = &dynamic->rel;
                bit = 11;
                break;
            case 18:
                destination = &dynamic->rel_size;
                bit = 12;
                break;
            case 19:
                destination = &dynamic->rel_entry;
                bit = 13;
                break;
            case 20:
                destination = &dynamic->jump_kind;
                bit = 14;
                break;
            case 23:
                destination = &dynamic->jump_rel;
                bit = 15;
                break;
            case 25:
                destination = &dynamic->init_array;
                bit = 16;
                break;
            case 27:
                destination = &dynamic->init_array_size;
                bit = 17;
                break;
            case UINT64_C(0x6ffffef5):
                destination = &dynamic->gnu_hash;
                bit = 18;
                break;
            case UINT64_C(0x6ffffff0):
                destination = &dynamic->versions;
                bit = 19;
                break;
            case UINT64_C(0x6ffffffe):
                destination = &dynamic->version_need;
                bit = 20;
                break;
            case UINT64_C(0x6fffffff):
                destination = &dynamic->version_need_count;
                bit = 21;
                break;
            case UINT64_C(0x6ffffffc):
                destination = &dynamic->version_def;
                bit = 22;
                break;
            case UINT64_C(0x6ffffffd):
                destination = &dynamic->version_def_count;
                bit = 23;
                break;
            case UINT64_C(0x70000001):
                if (module->info.machine != 8u) break;
                destination = &dynamic->mips_rld_version;
                bit = 25;
                break;
            case UINT64_C(0x70000005):
                if (module->info.machine != 8u) break;
                destination = &dynamic->mips_flags;
                bit = 26;
                break;
            case UINT64_C(0x7000000a):
                if (module->info.machine != 8u) break;
                destination = &dynamic->mips_local_gotno;
                bit = 27;
                break;
            case UINT64_C(0x70000011):
                if (module->info.machine != 8u) break;
                destination = &dynamic->mips_symtabno;
                bit = 28;
                break;
            case UINT64_C(0x70000013):
                if (module->info.machine != 8u) break;
                destination = &dynamic->mips_gotsym;
                bit = 29;
                break;
            case UINT64_C(0x70000030):
                if (module->info.machine != 8u) break;
                destination = &dynamic->mips_gp_value;
                bit = 30;
                break;
            case UINT64_C(0x70000008): /* MIPS conflict/liblist processing */
            case UINT64_C(0x70000009):
            case UINT64_C(0x70000032): /* Alternate PLT GOT/RWPLT */
            case UINT64_C(0x70000034):
            case UINT64_C(0x70000036): /* MIPS XHASH index translation */
                if (module->info.machine == 8u && value)
                    return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported MIPS dynamic tag 0x%llx", (unsigned long long)tag);
                break;
            case 32:
            case 33: /* ET_DYN cannot acquire executable preinitializers. */
            case 35:
            case 36:
            case 37: /* RELR */
            case UINT64_C(0x6000000f):
            case UINT64_C(0x60000010):
            case UINT64_C(0x60000011):
            case UINT64_C(0x60000012):
            case UINT64_C(0x6fffe000):
            case UINT64_C(0x6fffe001):
            case UINT64_C(0x6fffe003):
            case UINT64_C(0x6ffffefb):
            case UINT64_C(0x6ffffefc): /* Audit modules */
            case UINT64_C(0x7ffffffd):
            case UINT64_C(0x7fffffff): /* Symbol filters */
                if (value) return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported ELF dynamic tag 0x%llx", (unsigned long long)tag);
                break;
            default: break; /* Binding/lifetime hints do not execute code. */
        }
        if (destination) {
            if (dynamic->seen & (UINT64_C(1) << bit)) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "duplicate ELF dynamic tag 0x%llx", (unsigned long long)tag);
            dynamic->seen |= UINT64_C(1) << bit;
            *destination = value;
        }
    }
    return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "unterminated PT_DYNAMIC");
}

static int shared_symbol_count(shared_input *input, const shared_dynamic *dynamic, uint64_t section_offset, uint16_t section_count, uint16_t section_entry,
                               uint32_t *symbol_count)
{
    xxemul_elf_shared *module = input->module;
    const uint8_t *data;
    uint32_t count = 0, limit = module->config.max_symbols;
    if (dynamic->hash) {
        uint32_t buckets;
        uint64_t i;
        data = shared_raw(input, dynamic->hash, 8);
        if (!data) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid DT_HASH header");
        buckets = shared_u32(data, module->big_endian);
        count = shared_u32(data + 4, module->big_endian);
        if (!buckets || buckets > limit || !count || count > limit || !shared_raw(input, dynamic->hash, 8 + ((uint64_t)buckets + count) * 4))
            return shared_fail(input, count > limit ? XXEMUL_STATUS_LIMIT_REACHED : XXEMUL_STATUS_INVALID_IMAGE, "invalid/bounded DT_HASH symbol count");
        data = shared_raw(input, dynamic->hash, 8 + ((uint64_t)buckets + count) * 4);
        for (i = 0; i < (uint64_t)buckets + count; ++i)
            if (shared_u32(data + 8 + (size_t)i * 4, module->big_endian) >= count)
                return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "DT_HASH index is outside the symbol table");
    } else if (dynamic->gnu_hash) {
        uint32_t buckets, first, bloom, highest = 0, i;
        uint64_t buckets_address, chain_address;
        data = shared_raw(input, dynamic->gnu_hash, 16);
        if (!data) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid GNU hash header");
        buckets = shared_u32(data, module->big_endian);
        first = shared_u32(data + 4, module->big_endian);
        bloom = shared_u32(data + 8, module->big_endian);
        if (!buckets || !bloom || (bloom & (bloom - 1u)) || buckets > limit || first > limit || bloom > limit ||
            dynamic->gnu_hash > UINT64_MAX - 16 - (uint64_t)bloom * input->module->width - (uint64_t)buckets * 4)
            return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "GNU hash dimensions exceed limits");
        buckets_address = dynamic->gnu_hash + 16 + (uint64_t)bloom * input->module->width;
        chain_address = buckets_address + (uint64_t)buckets * 4;
        if (!shared_raw(input, dynamic->gnu_hash, chain_address - dynamic->gnu_hash))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "truncated GNU hash bloom/buckets");
        data = shared_raw(input, buckets_address, (uint64_t)buckets * 4);
        if (!data) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "truncated GNU hash buckets");
        for (i = 0; i < buckets; ++i) {
            uint32_t symbol = shared_u32(data + (size_t)i * 4, module->big_endian);
            if (symbol && (symbol < first || symbol >= limit)) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid GNU hash bucket index");
            if (symbol > highest) highest = symbol;
        }
        count = first;
        if (highest) {
            uint32_t symbol = highest;
            for (;;) {
                uint64_t offset = (uint64_t)(symbol - first) * 4;
                if (symbol >= limit || chain_address > UINT64_MAX - offset || !(data = shared_raw(input, chain_address + offset, 4)))
                    return shared_fail(input, symbol >= limit ? XXEMUL_STATUS_LIMIT_REACHED : XXEMUL_STATUS_INVALID_IMAGE, "unterminated/bounded GNU hash chain");
                ++symbol;
                if (shared_u32(data, module->big_endian) & 1u) {
                    count = symbol;
                    break;
                }
            }
        }
    } else if (module->info.machine == 8u && dynamic->mips_symtabno) {
        if (dynamic->mips_symtabno > limit) return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "MIPS symbol count exceeds limit");
        count = (uint32_t)dynamic->mips_symtabno;
    } else if (section_count && section_offset) {
        uint16_t i;
        unsigned expected = input->module->width == 8 ? 64u : 40u;
        if (section_entry != expected || !shared_file_range(input, section_offset, (uint64_t)section_count * section_entry))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF section table for dynamic symbols");
        for (i = 0; i < section_count; ++i) {
            const uint8_t *p = input->data + (size_t)section_offset + (size_t)i * section_entry;
            uint64_t address, size, entry;
            if (shared_u32(p + 4, module->big_endian) != 11) continue;
            address = input->module->width == 8 ? shared_u64(p + 16, module->big_endian) : shared_u32(p + 12, module->big_endian);
            size = input->module->width == 8 ? shared_u64(p + 32, module->big_endian) : shared_u32(p + 20, module->big_endian);
            entry = input->module->width == 8 ? shared_u64(p + 56, module->big_endian) : shared_u32(p + 36, module->big_endian);
            if (address != dynamic->symbols) continue;
            if (count || !entry || entry != dynamic->symbol_size || size % entry || size / entry > limit)
                return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid dynamic symbol section");
            count = (uint32_t)(size / entry);
        }
    }
    if (!count || count > limit) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "cannot bound dynamic symbol table (hash/section required)");
    if (module->info.machine == 8u && dynamic->mips_symtabno != count)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "DT_MIPS_SYMTABNO disagrees with bounded dynamic symbols");
    *symbol_count = count;
    return 1;
}

static int shared_version_name(shared_input *input, uint16_t index, uint32_t name)
{
    xxemul_elf_shared *module = input->module;
    if (!index || index >= 0x8000 || name >= module->string_size || !module->strings[name] ||
        !memchr(module->strings + name, 0, module->string_size - name > 4096 ? 4096 : module->string_size - name))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF symbol version index/name");
    if (index < module->version_count) {
        if (module->version_names[index]) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "duplicate ELF symbol version index");
        module->version_names[index] = module->strings + name;
    }
    return 1;
}

static int shared_version_next(shared_input *input, uint64_t *address, uint32_t next, unsigned minimum)
{
    if (next < minimum || *address > UINT64_MAX - next) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF symbol version chain offset");
    *address += next;
    return 1;
}

static int shared_versions(shared_input *input, const shared_dynamic *dynamic)
{
    xxemul_elf_shared *module = input->module;
    uint64_t address;
    uint32_t i, work = 0;
    if (dynamic->version_need_count > ELF_SHARED_MAX_DYNAMIC || dynamic->version_def_count > ELF_SHARED_MAX_DYNAMIC)
        return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF symbol version record limit reached");
    if ((dynamic->version_need_count && !dynamic->version_need) || (dynamic->version_def_count && !dynamic->version_def) ||
        (module->version_count > 2 && !dynamic->version_need_count && !dynamic->version_def_count))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "missing ELF symbol version records");
    address = dynamic->version_need;
    for (i = 0; i < dynamic->version_need_count; ++i) {
        const uint8_t *p = shared_raw(input, address, 16);
        uint64_t auxiliary = address;
        uint16_t count, j;
        uint32_t next;
        if (!p || shared_u16(p, module->big_endian) != 1 || !(count = shared_u16(p + 2, module->big_endian)) ||
            shared_u32(p + 4, module->big_endian) >= module->string_size)
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF Verneed record");
        next = shared_u32(p + 12, module->big_endian);
        if (!shared_version_next(input, &auxiliary, shared_u32(p + 8, module->big_endian), 16)) return 0;
        for (j = 0; j < count; ++j) {
            uint32_t auxiliary_next;
            uint16_t index;
            if (++work > module->config.max_symbols) return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF symbol version work limit reached");
            p = shared_raw(input, auxiliary, 16);
            if (!p || (index = shared_u16(p + 6, module->big_endian) & 0x7fffu) < 2 || !shared_version_name(input, index, p ? shared_u32(p + 8, module->big_endian) : 0))
                return input->result->status ? 0 : shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF Vernaux record");
            auxiliary_next = shared_u32(p + 12, module->big_endian);
            if (j + 1 == count) {
                if (auxiliary_next) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "unterminated ELF Vernaux chain");
            } else if (!shared_version_next(input, &auxiliary, auxiliary_next, 16)) return 0;
        }
        if (i + 1 == dynamic->version_need_count) {
            if (next) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "unterminated ELF Verneed chain");
        } else if (!shared_version_next(input, &address, next, 16)) return 0;
    }
    address = dynamic->version_def;
    for (i = 0; i < dynamic->version_def_count; ++i) {
        const uint8_t *p = shared_raw(input, address, 20);
        uint64_t auxiliary = address;
        uint16_t count, index, j;
        uint32_t next;
        if (!p || shared_u16(p, module->big_endian) != 1 || !(count = shared_u16(p + 6, module->big_endian)))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF Verdef record");
        index = shared_u16(p + 4, module->big_endian);
        next = shared_u32(p + 16, module->big_endian);
        if (!shared_version_next(input, &auxiliary, shared_u32(p + 12, module->big_endian), 20)) return 0;
        for (j = 0; j < count; ++j) {
            uint32_t auxiliary_next;
            if (++work > module->config.max_symbols) return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF symbol version work limit reached");
            p = shared_raw(input, auxiliary, 8);
            if (!p || shared_u32(p, module->big_endian) >= module->string_size) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF Verdaux record");
            if (!j && !shared_version_name(input, index, shared_u32(p, module->big_endian))) return 0;
            auxiliary_next = shared_u32(p + 4, module->big_endian);
            if (j + 1 == count) {
                if (auxiliary_next) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "unterminated ELF Verdaux chain");
            } else if (!shared_version_next(input, &auxiliary, auxiliary_next, 8)) return 0;
        }
        if (i + 1 == dynamic->version_def_count) {
            if (next) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "unterminated ELF Verdef chain");
        } else if (!shared_version_next(input, &address, next, 20)) return 0;
    }
    for (i = 0; i < module->symbol_count; ++i) {
        uint16_t version = module->symbols[i].version & 0x7fffu;
        if (version > 1 && !module->version_names[version]) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "ELF symbol version index has no definition");
    }
    return 1;
}

static int shared_symbols(shared_input *input, const shared_dynamic *dynamic, uint64_t section_offset, uint16_t section_count, uint16_t section_entry)
{
    xxemul_elf_shared *module = input->module;
    const uint8_t *strings, *symbols, *versions = NULL;
    uint32_t count, i;
    unsigned entry = module->width == 8 ? 24u : 16u;
    if (!dynamic->symbols || !dynamic->strings || !dynamic->string_size || dynamic->string_size > SIZE_MAX || dynamic->symbol_size != entry ||
        !shared_symbol_count(input, dynamic, section_offset, section_count, section_entry, &count))
        return input->result->status ? 0 : shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "missing/invalid dynamic symbol metadata");
    strings = shared_raw(input, dynamic->strings, dynamic->string_size);
    symbols = shared_raw(input, dynamic->symbols, (uint64_t)count * entry);
    if (dynamic->versions) versions = shared_raw(input, dynamic->versions, (uint64_t)count * 2);
    if (!strings || !symbols || (dynamic->versions && !versions) || strings[0] || strings[dynamic->string_size - 1])
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid dynamic string/symbol/version table extent");
    module->strings = (char *)shared_alloc(input, (size_t)dynamic->string_size, 1);
    module->symbols = (shared_symbol *)shared_alloc(input, count, sizeof(*module->symbols));
    if (!module->strings || !module->symbols) return 0;
    xx_mem_copy(module->strings, strings, (size_t)dynamic->string_size);
    module->string_size = (size_t)dynamic->string_size;
    module->symbol_count = count;
    for (i = 0; i < count; ++i) {
        shared_symbol *symbol = &module->symbols[i];
        const uint8_t *p = symbols + (size_t)i * entry;
        symbol->name = shared_u32(p, module->big_endian);
        symbol->value = module->width == 8 ? shared_u64(p + 8, module->big_endian) : shared_u32(p + 4, module->big_endian);
        symbol->size = module->width == 8 ? shared_u64(p + 16, module->big_endian) : shared_u32(p + 8, module->big_endian);
        symbol->info = p[module->width == 8 ? 4 : 12];
        symbol->other = p[module->width == 8 ? 5 : 13];
        if (module->info.machine == 8u && (symbol->other & 0xc0u))
            return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "MIPS16/microMIPS dynamic symbols are unsupported");
        symbol->section = shared_u16(p + (module->width == 8 ? 6 : 14), module->big_endian);
        if (symbol->name >= module->string_size ||
            !memchr(module->strings + symbol->name, 0, module->string_size - symbol->name > 4096 ? 4096 : module->string_size - symbol->name))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "dynamic symbol %u has invalid name offset", i);
        symbol->version = versions ? shared_u16(versions + (size_t)i * 2, module->big_endian) : 1;
        if ((size_t)(symbol->version & 0x7fffu) + 1 > module->version_count) module->version_count = (size_t)(symbol->version & 0x7fffu) + 1;
    }
    if (module->symbols[0].name || module->symbols[0].value || module->symbols[0].size || module->symbols[0].info || module->symbols[0].other ||
        module->symbols[0].section)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "dynamic symbol zero must be the null symbol");
    if (module->version_count < 2) module->version_count = 2;
    module->version_names = (const char **)shared_alloc(input, module->version_count, sizeof(*module->version_names));
    return module->version_names && shared_versions(input, dynamic);
}

static int shared_symbol_address(shared_input *input, uint32_t index, uint64_t *address)
{
    xxemul_elf_shared *module = input->module;
    shared_symbol *symbol;
    unsigned type;
    if (index >= module->symbol_count) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "relocation symbol index %u is out of bounds", index);
    if (!index) {
        *address = 0;
        return 1;
    }
    symbol = &module->symbols[index];
    type = symbol->info & 15u;
    if (type == 6 || type == 10 || symbol->section == 0xfff2)
        return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported ELF TLS/IFUNC/common symbol %s", module->strings + symbol->name);
    if (!symbol->section) {
        xxemul_status status;
        if (!symbol->was_resolved) {
            uint64_t resolved = 0;
            int weak = (symbol->info >> 4) == 2;
            if (!module->config.import_resolver) return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unresolved ELF import: %s", module->strings + symbol->name);
            status = module->config.import_resolver(module->config.import_context, module->emulator, &module->info, module->strings + symbol->name,
                                                    (symbol->version & 0x7fffu) > 1 ? module->version_names[symbol->version & 0x7fffu] : NULL, weak, &resolved);
            if (status != XXEMUL_STATUS_OK)
                return shared_fail(input, status, "ELF import resolver rejected %s (status %u)", module->strings + symbol->name, (unsigned)status);
            if ((!resolved && !weak) || (module->width == 4 && resolved > UINT32_MAX))
                return shared_fail(input, XXEMUL_STATUS_ADDRESS_FAULT, "invalid guest address for ELF import %s", module->strings + symbol->name);
            symbol->resolved = resolved;
            symbol->was_resolved = 1;
            ++input->result->imports;
        }
        *address = symbol->resolved;
    } else if (symbol->section == 0xfff1) *address = symbol->value;
    else {
        if (symbol->section >= 0xff00 || symbol->value > UINT64_MAX - module->info.load_bias ||
            !shared_mapped(module, module->info.machine == 40 ? symbol->value & ~UINT64_C(1) : symbol->value, 1, 0))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "defined ELF symbol is outside PT_LOAD: %s", module->strings + symbol->name);
        *address = module->info.load_bias + symbol->value;
    }
    return 1;
}

static int shared_mips_got_exclude_raw(shared_input *input, const uint8_t *got, uint64_t got_size, const uint8_t *metadata, uint64_t size)
{
    uint64_t got_offset, offset;
    if (!size) return 1;
    if (!metadata) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS loader metadata is not file backed");
    got_offset = (uint64_t)(got - input->data);
    offset = (uint64_t)(metadata - input->data);
    if (got_offset < offset + size && offset < got_offset + got_size) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS GOT overlaps ELF loader metadata");
    return 1;
}

static int shared_mips_got_exclude(shared_input *input, const uint8_t *got, uint64_t got_size, uint64_t address, uint64_t size)
{
    return shared_mips_got_exclude_raw(input, got, got_size, size ? shared_raw(input, address, size) : NULL, size);
}

static int shared_mips_got_metadata(shared_input *input, const shared_dynamic *dynamic, const uint8_t *got, uint64_t got_size)
{
    xxemul_elf_shared *module = input->module;
    int is64 = module->width == 8u;
    unsigned phsize = is64 ? 56u : 32u;
    uint64_t phoff = shared_word(input->data + (is64 ? 32u : 28u), module->width, module->big_endian);
    uint16_t phnum = shared_u16(input->data + (is64 ? 56u : 44u), module->big_endian);
    uint64_t address, i, j;
    const uint8_t *p;
#define MIPS_GOT_PROTECT(a, n)                                                  \
    do {                                                                        \
        if (!shared_mips_got_exclude(input, got, got_size, (a), (n))) return 0; \
    } while (0)
#define MIPS_GOT_PROTECT_RAW(p, n)                                                  \
    do {                                                                            \
        if (!shared_mips_got_exclude_raw(input, got, got_size, (p), (n))) return 0; \
    } while (0)
    MIPS_GOT_PROTECT_RAW(input->data, is64 ? 64u : 52u);
    MIPS_GOT_PROTECT_RAW(input->data + phoff, (uint64_t)phnum * phsize);
    for (i = 0; i < phnum; ++i) {
        p = input->data + phoff + i * phsize;
        if (shared_u32(p, module->big_endian) == 2u) {
            uint64_t offset = shared_word(p + (is64 ? 8u : 4u), module->width, module->big_endian);
            uint64_t size = shared_word(p + (is64 ? 32u : 16u), module->width, module->big_endian);
            MIPS_GOT_PROTECT_RAW(input->data + offset, size);
        }
    }
    MIPS_GOT_PROTECT(dynamic->symbols, (uint64_t)module->symbol_count * dynamic->symbol_size);
    MIPS_GOT_PROTECT(dynamic->strings, dynamic->string_size);
    MIPS_GOT_PROTECT(dynamic->rel, dynamic->rel_size);
    MIPS_GOT_PROTECT(dynamic->rela, dynamic->rela_size);
    MIPS_GOT_PROTECT(dynamic->jump_rel, dynamic->jump_size);
    if (dynamic->versions) MIPS_GOT_PROTECT(dynamic->versions, (uint64_t)module->symbol_count * 2u);
    if (dynamic->hash) {
        p = shared_raw(input, dynamic->hash, 8u);
        if (!p) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid MIPS SysV hash metadata");
        MIPS_GOT_PROTECT(dynamic->hash, 8u + ((uint64_t)shared_u32(p, module->big_endian) + shared_u32(p + 4u, module->big_endian)) * 4u);
    }
    if (dynamic->gnu_hash) {
        uint64_t buckets, first, bloom, size;
        p = shared_raw(input, dynamic->gnu_hash, 16u);
        if (!p) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid MIPS GNU hash metadata");
        buckets = shared_u32(p, module->big_endian);
        first = shared_u32(p + 4u, module->big_endian);
        bloom = shared_u32(p + 8u, module->big_endian);
        if (!buckets || !bloom || buckets > module->config.max_symbols || bloom > module->config.max_symbols || (bloom & (bloom - 1u)) || first > module->symbol_count)
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid MIPS GNU hash dimensions");
        size = 16u + bloom * module->width + buckets * 4u + ((uint64_t)module->symbol_count - first) * 4u;
        MIPS_GOT_PROTECT(dynamic->gnu_hash, size);
    }
    /* These chains were validated against the immutable input while symbols
     * were inventoried. Protect every record before applying GOT writes. */
    address = dynamic->version_need;
    for (i = 0; i < dynamic->version_need_count; ++i) {
        uint64_t auxiliary, next;
        unsigned count;
        p = shared_raw(input, address, 16u);
        MIPS_GOT_PROTECT_RAW(p, 16u);
        count = shared_u16(p + 2u, module->big_endian);
        auxiliary = address + shared_u32(p + 8u, module->big_endian);
        next = shared_u32(p + 12u, module->big_endian);
        for (j = 0; j < count; ++j) {
            p = shared_raw(input, auxiliary, 16u);
            MIPS_GOT_PROTECT_RAW(p, 16u);
            auxiliary += shared_u32(p + 12u, module->big_endian);
        }
        address += next;
    }
    address = dynamic->version_def;
    for (i = 0; i < dynamic->version_def_count; ++i) {
        uint64_t auxiliary, next;
        unsigned count;
        p = shared_raw(input, address, 20u);
        MIPS_GOT_PROTECT_RAW(p, 20u);
        count = shared_u16(p + 6u, module->big_endian);
        auxiliary = address + shared_u32(p + 12u, module->big_endian);
        next = shared_u32(p + 16u, module->big_endian);
        for (j = 0; j < count; ++j) {
            p = shared_raw(input, auxiliary, 8u);
            MIPS_GOT_PROTECT_RAW(p, 8u);
            auxiliary += shared_u32(p + 4u, module->big_endian);
        }
        address += next;
    }
    return 1;
#undef MIPS_GOT_PROTECT
#undef MIPS_GOT_PROTECT_RAW
}

static int shared_mips_got(shared_input *input, const shared_dynamic *dynamic)
{
    xxemul_elf_shared *module = input->module;
    uint64_t required = (UINT64_C(1) << 24) | (UINT64_C(1) << 25) | (UINT64_C(1) << 27) | (UINT64_C(1) << 28) | (UINT64_C(1) << 29);
    uint64_t count, skip = 1, i, fixups, global_count, gp_link;
    unsigned width = module->width;
    uint8_t *got;
    if (module->info.machine != 8u) return 1;
    if ((dynamic->seen & required) != required || dynamic->mips_rld_version != 1u || !dynamic->plt_got || (dynamic->plt_got & (width - 1u)) ||
        !dynamic->mips_local_gotno || dynamic->mips_symtabno != module->symbol_count || dynamic->mips_gotsym > module->symbol_count)
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "missing/invalid MIPS primary GOT dimensions");
    /* RHF_NOTPOT is a hash-layout hint. Other quickstart/reordering modes
     * need dynamic linker actions that this bounded loader does not model. */
    if (dynamic->mips_flags & ~UINT64_C(2)) return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported MIPS runtime-loader flags");
    global_count = module->symbol_count - dynamic->mips_gotsym;
    if (dynamic->mips_local_gotno > UINT64_MAX - global_count) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS GOT count overflows");
    count = dynamic->mips_local_gotno + global_count;
    if (count > UINT64_MAX / width || !shared_raw(input, dynamic->plt_got, count * width) || !(got = shared_mapped(module, dynamic->plt_got, count * width, 0)))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS GOT exceeds its bounded file-backed mapping");
    /* GOT[0] is reserved. GNU objects reserve GOT[1] too and identify it
     * with its high bit; other objects relocate local entry one normally. */
    if (dynamic->mips_local_gotno >= 2u && (shared_word(got + width, width, module->big_endian) & (UINT64_C(1) << (width * 8u - 1u)))) skip = 2;
    if (dynamic->mips_local_gotno < skip) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS GOT omits reserved local entries");
    fixups = count - skip;
    if (fixups > module->config.max_relocations - input->result->relocations)
        return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "MIPS implicit GOT relocation limit exceeded");
    if (!shared_mips_got_metadata(input, dynamic, shared_raw(input, dynamic->plt_got, count * width), count * width)) return 0;
    module->mips_got = dynamic->plt_got;
    module->mips_got_size = count * width;
    module->mips_gotsym = dynamic->mips_gotsym;
    if (!(dynamic->seen & (UINT64_C(1) << 30)) && dynamic->plt_got > UINT64_MAX - UINT64_C(0x7ff0))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS GP offset overflows");
    gp_link = (dynamic->seen & (UINT64_C(1) << 30)) ? dynamic->mips_gp_value : dynamic->plt_got + UINT64_C(0x7ff0);
    if (gp_link > UINT64_MAX - module->info.load_bias || (width == 4u && gp_link + module->info.load_bias > UINT32_MAX))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "MIPS initial GP exceeds its address width");
    module->mips_gp = module->info.load_bias + gp_link;
    for (i = skip; i < dynamic->mips_local_gotno; ++i) {
        uint64_t value = shared_word(got + i * width, width, module->big_endian) + module->info.load_bias;
        shared_store(got + i * width, value, width, module->big_endian);
    }
    for (i = dynamic->mips_gotsym; i < module->symbol_count; ++i) {
        uint64_t address;
        if (!shared_symbol_address(input, (uint32_t)i, &address)) return 0;
        shared_store(got + (dynamic->mips_local_gotno + i - dynamic->mips_gotsym) * width, address, width, module->big_endian);
    }
    input->result->relocations += (uint32_t)fixups;
    if (width == 8u) module->emulator->mips64.gpr[28] = module->mips_gp;
    else module->emulator->mips.gpr[28] = (uint32_t)module->mips_gp;
    return 1;
}

static int shared_relocate_one(shared_input *input, const uint8_t *p, int rela)
{
    xxemul_elf_shared *module = input->module;
    uint64_t offset = shared_word(p, module->width, module->big_endian), info = shared_word(p + module->width, module->width, module->big_endian);
    uint32_t type = module->width == 8 ? (uint32_t)info : (uint32_t)(info & 255u);
    uint32_t symbol = module->width == 8 ? (uint32_t)(info >> 32) : (uint32_t)(info >> 8);
    uint64_t addend, value = 0, address = 0, place, thumb = 0;
    uint8_t *target;
    unsigned width = module->width;
    int operation = 0, check = 0; /* 1 relative, 2 S+A, 3 S, 4 S+A-P */
    if (module->info.machine == 8u && module->width == 8u) {
        unsigned ssym = p[12], type3 = p[13], type2 = p[14];
        /* Elf64_Mips_Rel stores a target-endian 32-bit symbol followed by
         * four individual bytes, even for little-endian ELF. */
        symbol = shared_u32(p + 8u, module->big_endian);
        type = p[15];
        if (ssym || type3 || (type2 && (type2 != 18u || (type != 3u && type != 51u))) || (type == 3u && type2 != 18u))
            return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported MIPS n64 relocation operation chain");
    }
    if (!type || (module->info.machine == 183 && type == 256)) return 1;
    switch (module->info.machine) {
        case 243: /* R_RISCV_RELATIVE, explicit addend and XLEN-sized pointer */
            if (type == 3 && rela && !(offset & (width - 1u))) operation = 1;
            break;
        case 62:
            switch (type) {
                case 1: operation = 2; break;
                case 2:
                    width = 4;
                    operation = 4;
                    check = 2;
                    break;
                case 6:
                case 7: operation = 3; break;
                case 8: operation = 1; break;
                case 10:
                    width = 4;
                    operation = 2;
                    check = 1;
                    break;
                case 11:
                    width = 4;
                    operation = 2;
                    check = 2;
                    break;
                default: break;
            }
            break;
        case 3:
            switch (type) {
                case 1: operation = 2; break;
                case 2: operation = 4; break;
                case 6:
                case 7: operation = 3; break;
                case 8: operation = 1; break;
                default: break;
            }
            break;
        case 40:
            switch (type) {
                case 2: operation = 2; break;
                case 3: operation = 4; break;
                case 21:
                case 22: operation = 2; break;
                case 23: operation = 1; break;
                default: break;
            }
            break;
        case 183:
            switch (type) {
                case 257: operation = 2; break;
                case 258:
                    width = 4;
                    operation = 2;
                    check = 3;
                    break;
                case 260: operation = 4; break;
                case 261:
                    width = 4;
                    operation = 4;
                    check = 2;
                    break;
                case 1025:
                case 1026: operation = 2; break;
                case 1027: operation = 1; break;
                default: break;
            }
            break;
        case 8:
            switch (type) {
                case 2:
                    operation = 2; /* R_MIPS_32: S + A */
                    if (module->width == 8u) {
                        width = 4u;
                        check = 3;
                    }
                    break;
                case 3: operation = symbol ? 2 : 1; break; /* R_MIPS_REL32 */
                case 18:
                    if (module->width == 8u) operation = 2; /* R_MIPS_64 */
                    break;
                case 51:
                case 127: operation = 3; break; /* GLOB_DAT / eager JUMP_SLOT */
                default: break;
            }
            break;
        default: break;
    }
    if (!operation) return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported ELF relocation %u for machine %u", type, module->info.machine);
    target = shared_mapped(module, offset, width, 0);
    if (!target || offset > UINT64_MAX - module->info.load_bias || (operation == 1 && symbol))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF relocation target/symbol at 0x%llx", (unsigned long long)offset);
    if (module->info.machine == 8u && module->mips_got_size && offset < module->mips_got + module->mips_got_size && module->mips_got < offset + width)
        return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "explicit MIPS relocation overlaps its implicit GOT fixups");
    if ((module->info.machine == 40 && type >= 21 && type <= 23 && (offset & 3u)) || (module->info.machine == 183 && type >= 1025 && type <= 1027 && (offset & 7u)))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "unaligned ELF dynamic relocation target");
    if (rela) addend = shared_word(p + module->width * 2u, module->width, module->big_endian);
    else {
        addend = shared_word(target, width, module->big_endian);
        if (module->width == 8 && width == 4 && (addend & UINT64_C(0x80000000))) addend |= UINT64_C(0xffffffff00000000);
    }
    /* AAELF32: a REL JUMP_SLOT always has A=0. Its initial GOT word is a
     * lazy-binding trampoline, not an implicit addend. */
    if (module->info.machine == 40 && type == 22 && !rela) addend = 0;
    place = module->info.load_bias + offset;
    if (operation != 1 && !shared_symbol_address(input, symbol, &address)) return 0;
    if (module->info.machine == 40 && symbol < module->symbol_count && (module->symbols[symbol].info & 15u) == 2) {
        thumb = address & 1u;
        address &= ~UINT64_C(1);
    }
    switch (operation) {
        case 1: value = module->info.load_bias + addend; break;
        case 2: value = (address + addend) | thumb; break;
        case 3: value = address; break;
        case 4: value = ((address + addend) | thumb) - place; break;
        default: break;
    }
    if ((check == 1 && value > UINT32_MAX) || (check == 2 && value != (uint64_t)(int64_t)(int32_t)(uint32_t)value) ||
        (check == 3 && value > UINT32_MAX && value < UINT64_C(0xffffffff80000000)))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "ELF relocation %u overflows its 32-bit result", type);
    shared_store(target, value, width, module->big_endian);
    return 1;
}

static int shared_relocation_table(shared_input *input, uint64_t address, uint64_t size, uint64_t entry, int rela)
{
    uint64_t expected = input->module->width * (rela ? 3u : 2u), i, count;
    const uint8_t *data;
    if (!size) {
        if (entry && entry != expected) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF relocation entry size");
        return 1;
    }
    if (!address || entry != expected || size % expected || !(data = shared_raw(input, address, size)))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid ELF %s relocation table", rela ? "RELA" : "REL");
    count = size / expected;
    if (count > input->module->config.max_relocations - input->result->relocations)
        return shared_fail(input, XXEMUL_STATUS_LIMIT_REACHED, "ELF relocation count limit reached");
    for (i = 0; i < count; ++i) {
        if (!shared_relocate_one(input, data + (size_t)(i * expected), rela)) return 0;
        ++input->result->relocations;
    }
    return 1;
}

static int shared_initializers(shared_input *input, const shared_dynamic *dynamic)
{
    xxemul_elf_shared *module = input->module;
    uint64_t count = dynamic->init_array_size / module->width, i;
    uint8_t *array = NULL;
    if (dynamic->init_array_size % module->width || count >= ELF_SHARED_MAX_INITIALIZERS ||
        (dynamic->init_array_size && (!dynamic->init_array || !(array = shared_mapped(module, dynamic->init_array, dynamic->init_array_size, 0)))))
        return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid/bounded DT_INIT_ARRAY");
    if (!count && !dynamic->init) return 1;
    module->initializers = (uint64_t *)shared_alloc(input, (size_t)count + (dynamic->init ? 1u : 0u), sizeof(uint64_t));
    if (!module->initializers) return 0;
    if (dynamic->init) {
        uint64_t code = module->info.machine == 40 ? dynamic->init & ~UINT64_C(1) : dynamic->init;
        if (!shared_callable(module, code) || dynamic->init > UINT64_MAX - module->info.load_bias)
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "DT_INIT is outside executable PT_LOAD");
        module->initializers[module->initializer_count++] = module->info.load_bias + dynamic->init;
    }
    for (i = 0; i < count; ++i) {
        uint64_t address = shared_word(array + (size_t)i * module->width, module->width, module->big_endian);
        uint64_t code = module->info.machine == 40 ? address & ~UINT64_C(1) : address;
        if (!address || address == (module->width == 8 ? UINT64_MAX : UINT32_MAX)) continue;
        if (code < module->info.load_bias || !shared_callable(module, code - module->info.load_bias))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "DT_INIT_ARRAY entry is outside executable PT_LOAD");
        module->initializers[module->initializer_count++] = address;
    }
    return 1;
}

/* Bind direct sibling libraries in guest memory only. Do not search host
 * library paths, invoke a host linker or interpret arbitrary RUNPATHs. */
typedef struct arm_link_context {
    const char *path;
    xxemul_elf_shared *libraries[8];
    const char *needed[8];
    size_t count;
} arm_link_context;

static xxemul_status arm_resolve_import(void *opaque, xxemul *cpu, const xxemul_elf_shared_info *info, const char *name,
                                        const char *version, int weak, uint64_t *address)
{
    arm_link_context *ctx = (arm_link_context *)opaque;
    size_t i;
    (void)cpu;
    (void)info;
    if (version) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    for (i = 0; i < ctx->count; ++i)
        if (xxemul_elf_shared_find_export(ctx->libraries[i], name, address) == XXEMUL_STATUS_OK) return XXEMUL_STATUS_OK;
    *address = 0;
    return weak ? XXEMUL_STATUS_OK : XXEMUL_STATUS_UNSUPPORTED_IMAGE;
}

static void elf_record_module(xxemul *cpu, const char *path, const xxemul_elf_shared *module, uint64_t code)
{
    if (!code) {
        for (size_t i = 0; i < module->segment_count; ++i) {
            const shared_segment *seg = &module->segments[i];
            uint64_t start = module->info.load_bias + seg->address;
            if ((seg->flags & 1u) && seg->file_size && (!code || start < code)) code = start;
        }
    }
    elf_record_image(cpu, path, module->info.image_address, module->info.auxiliary_address, code);
}

static int arm_load_needed(shared_input *input, uint64_t address, uint64_t size)
{
    xxemul_elf_shared *main_image = input->module;
    arm_link_context *ctx = (arm_link_context *)main_image->config.import_context;
    const uint8_t *table = shared_raw(input, address, size);
    const char *base = ctx->path, *p;
    unsigned width = main_image->width;
    uint64_t pos;
    size_t used = 0;
    for (p = ctx->path; *p; ++p) {
        if (*p == '/') base = p + 1;
#ifdef _WIN32
        if (*p == '\\') base = p + 1;
#endif
    }
    if (!table) return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid dynamic table");
    for (pos = 0; pos < size; pos += width * 2u) {
        uint64_t tag = shared_word(table + pos, width, 0), offset;
        char path[4096];
        xx_io_device *io;
        int64_t length;
        uint8_t *data;
        xxemul_elf_shared_config cfg = {0};
        xxemul_elf_result result;
        xxemul_elf_shared *lib;
        const char *name;
        size_t prefix = (size_t)(base - ctx->path);
        if (!tag) break;
        if (tag != 1) continue;
        offset = shared_word(table + pos + width, width, 0);
        if (offset >= main_image->string_size || !memchr(main_image->strings + offset, 0, main_image->string_size - offset))
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid DT_NEEDED offset");
        name = main_image->strings + offset;
        if (!*name || *name == '.' || strpbrk(name, "/\\:") || strlen(name) > 255 || prefix >= sizeof(path) - strlen(name) ||
            ctx->count >= sizeof(ctx->libraries) / sizeof(ctx->libraries[0]))
            return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "unsupported dependency name or count");
        memcpy(path, ctx->path, prefix);
        memcpy(path + prefix, name, strlen(name) + 1);
        io = xx_io_file_open(path, "rb");
        if (!io) return shared_fail(input, XXEMUL_STATUS_IO_ERROR, "missing ELF dependency");
        length = xx_io_total_size(io);
        if (length <= 0 || length > 16 * 1024 * 1024) {
            xx_io_close(io);
            return shared_fail(input, XXEMUL_STATUS_INVALID_IMAGE, "invalid dependency size");
        }
        data = (uint8_t *)xx_mem_alloc((size_t)length);
        if (!data || xx_io_read(io, data, (size_t)length) != length) {
            xx_io_close(io);
            xx_mem_free(data);
            return shared_fail(input, XXEMUL_STATUS_IO_ERROR, "cannot read dependency");
        }
        xx_io_close(io);
        cfg.load_bias = main_image->info.auxiliary_address + used;
        cfg.max_memory_bytes = 16u * 1024u * 1024u;
        cfg.stack_bytes = cfg.auxiliary_bytes = 4096;
        lib = xxemul_elf_shared_create(data, (size_t)length, &cfg, &result);
        if (!lib) {
            xx_mem_free(data);
            return shared_fail(input, result.status, "invalid dependency: %s", result.diagnostic);
        }
        ctx->needed[ctx->count] = name;
        ctx->libraries[ctx->count++] = lib;
        if (lib->info.machine != main_image->info.machine || lib->initializer_count ||
            lib->info.image_address != cfg.load_bias || lib->info.image_size > main_image->info.auxiliary_size - used) {
            xx_mem_free(data);
            return shared_fail(input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "incompatible dependency layout, CPU or constructor");
        }
        /* The dependency CPU will be released after linking. Store local
         * labels on the main CPU while the file bytes are still available. */
        elf_record_module(main_image->emulator, path, lib, 0);
        io = xx_io_mem_open_ro(data, (size_t)length);
        if (io) {
            xx_elf elf;
            xx_elf_init(&elf, io, 0);
            elf_index_static(main_image->emulator, &elf, data, (size_t)length, lib, name, 0);
            xx_elf_destroy(&elf);
            xx_io_close(io);
        }
        xx_mem_free(data);
        memcpy(main_image->emulator->region_data + main_image->info.image_size + used, lib->emulator->region_data, lib->info.image_size);
        used += lib->info.image_size;
    }
    return 1;
}

enum {
    ELF_EXPLICIT_BIAS = 1u,
    ELF_PRIMARY_LIBRARY = 2u,
    ELF_FIXED_EXECUTABLE = 4u,
    ELF_ARM_DEPENDENCIES = 8u,
    ELF_PRIMARY_PIE = 16u
};

static xxemul_elf_shared *shared_create(const void *image, size_t image_size, const xxemul_elf_shared_config *config, xxemul_elf_result *result, unsigned flags)
{
    xxemul_elf_result local_result;
    xxemul_elf_shared *module;
    shared_input input;
    shared_dynamic dynamic;
    uint64_t dynamic_address = 0, dynamic_size = 0, section_offset = 0;
    uint16_t section_count = 0, section_entry = 0;
    if (!result) result = &local_result;
    xx_mem_zero(result, sizeof(*result));
    result->status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!image || !image_size) {
        (void)snprintf(result->diagnostic, sizeof(result->diagnostic), "invalid ELF image argument");
        return NULL;
    }
    module = (xxemul_elf_shared *)xx_mem_calloc(1, sizeof(*module));
    if (!module) {
        result->status = XXEMUL_STATUS_OUT_OF_MEMORY;
        (void)snprintf(result->diagnostic, sizeof(result->diagnostic), "ELF module allocation failed");
        return NULL;
    }
    module->executable = (flags & ELF_FIXED_EXECUTABLE) != 0;
    if (config) module->config = *config;
    if (!module->config.load_bias && !(flags & ELF_EXPLICIT_BIAS)) module->config.load_bias = UINT64_C(0x10000000);
    if (!module->config.max_memory_bytes) module->config.max_memory_bytes = 64u * 1024u * 1024u;
    if (!module->config.stack_bytes) module->config.stack_bytes = 1024u * 1024u;
    if (!module->config.auxiliary_bytes) module->config.auxiliary_bytes = 1024u * 1024u;
    if (!module->config.max_symbols) module->config.max_symbols = 65536;
    if (!module->config.max_relocations) module->config.max_relocations = 1048576;
    module->info.load_bias = module->config.load_bias;
    module->allocated = sizeof(*module) + sizeof(xxemul);
    input.data = (const uint8_t *)image;
    input.size = image_size;
    input.module = module;
    input.result = result;
    xx_mem_zero(&dynamic, sizeof(dynamic));
    result->status = XXEMUL_STATUS_OK;
    if (module->allocated > module->config.max_memory_bytes || image_size > module->config.max_memory_bytes) {
        shared_fail(&input, XXEMUL_STATUS_LIMIT_REACHED, "ELF input/metadata exceeds memory budget");
        goto failed;
    }
    if (!shared_headers(&input, &dynamic_address, &dynamic_size, &section_offset, &section_count, &section_entry, (flags & (ELF_PRIMARY_PIE | ELF_PRIMARY_LIBRARY)) != 0) ||
        !shared_dynamic_info(&input, dynamic_address, dynamic_size, &dynamic) || !shared_symbols(&input, &dynamic, section_offset, section_count, section_entry))
        goto failed;
    if ((flags & ELF_ARM_DEPENDENCIES) && !arm_load_needed(&input, dynamic_address, dynamic_size)) goto failed;
    if (dynamic.jump_size && dynamic.jump_kind != 7 && dynamic.jump_kind != 17) {
        shared_fail(&input, XXEMUL_STATUS_INVALID_IMAGE, "invalid DT_PLTREL kind");
        goto failed;
    }
    /* Do not apply an overlapping table twice: REL implicit addends change. */
    if ((dynamic.rel_size && dynamic.rela_size && dynamic.rel < dynamic.rela + dynamic.rela_size && dynamic.rela < dynamic.rel + dynamic.rel_size) ||
        (dynamic.jump_size && dynamic.rel_size && dynamic.jump_rel < dynamic.rel + dynamic.rel_size && dynamic.rel < dynamic.jump_rel + dynamic.jump_size) ||
        (dynamic.jump_size && dynamic.rela_size && dynamic.jump_rel < dynamic.rela + dynamic.rela_size && dynamic.rela < dynamic.jump_rel + dynamic.jump_size)) {
        shared_fail(&input, XXEMUL_STATUS_UNSUPPORTED_IMAGE, "overlapping ELF relocation tables");
        goto failed;
    }
    if (!shared_mips_got(&input, &dynamic) || !shared_relocation_table(&input, dynamic.rel, dynamic.rel_size, dynamic.rel_entry, 0) ||
        !shared_relocation_table(&input, dynamic.rela, dynamic.rela_size, dynamic.rela_entry, 1) ||
        !shared_relocation_table(&input, dynamic.jump_rel, dynamic.jump_size, module->width * (dynamic.jump_kind == 7 ? 3u : 2u), dynamic.jump_kind == 7))
        goto failed;
    if ((flags & ELF_PRIMARY_LIBRARY) && dynamic.init) {
        shared_dynamic first = dynamic;
        /* A primary DT_INIT can repair/change its later array. Only admit
         * the first function now; array metadata and cells are read live
         * after its return. The explicit shared API keeps its strict snapshot. */
        first.init_array = first.init_array_size = 0;
        if (!shared_initializers(&input, &first)) goto failed;
    } else if (!shared_initializers(&input, &dynamic)) goto failed;
    module->dynamic_address = dynamic_address;
    module->dynamic_size = dynamic_size;
    module->init = dynamic.init;
    (void)snprintf(result->diagnostic, sizeof(result->diagnostic), "shared ELF loaded and relocated; constructors not executed");
    return module;
failed:
    xxemul_elf_shared_destroy(module);
    return NULL;
}

xxemul_elf_shared *xxemul_elf_shared_create(const void *image, size_t image_size, const xxemul_elf_shared_config *config, xxemul_elf_result *result)
{
    return shared_create(image, image_size, config, result, 0);
}

void xxemul_elf_shared_destroy(xxemul_elf_shared *module)
{
    if (!module) return;
    xxemul_destroy(module->emulator);
    xx_mem_free(module->symbols);
    xx_mem_free(module->strings);
    xx_mem_free(module->version_names);
    xx_mem_free(module->initializers);
    xx_mem_free(module);
}
xxemul *xxemul_elf_shared_emulator(xxemul_elf_shared *module)
{
    return module ? module->emulator : NULL;
}
const xxemul_elf_shared_info *xxemul_elf_shared_get_info(const xxemul_elf_shared *module)
{
    return module ? &module->info : NULL;
}
typedef struct elf_export_name {
    uint64_t address, symbol_size;
    uint32_t name, ordinal;
    int thumb;
} elf_export_name;

typedef struct xxemul_elf_names {
    struct xxemul_elf_names *next;
    const char *strings;
    char *owned_strings;
    char dependency[256];
    elf_export_name *entries;
    size_t count;
} xxemul_elf_names;

static int elf_export_compare(const void *left, const void *right)
{
    const elf_export_name *a = (const elf_export_name *)left, *b = (const elf_export_name *)right;
    if (a->address != b->address) return a->address < b->address ? -1 : 1;
    return a->ordinal < b->ordinal ? -1 : a->ordinal > b->ordinal;
}

static void elf_set_dependency(xxemul_elf_names *names, const char *dependency)
{
    /* DT_NEEDED points into the executable's string table, which need
     * not survive linking if the executable has no exported names. */
    names->dependency[0] = 0;
    if (dependency) {
        size_t length = strcspn(dependency, "\r\n\t");
        if (length < sizeof(names->dependency) && !dependency[length])
            memcpy(names->dependency, dependency, length + 1);
    }
}

/* PowerPC64 ELFv1 function symbols name descriptors. Keep those data
 * addresses and add a second lookup at the instruction address. */
static const xx_elf_section_header *elf_opd_section(const xx_elf *elf, const uint8_t *image, size_t size)
{
    if (elf->section_name_index >= elf->section_header_count) return NULL;
    const xx_elf_section_header *strings = &elf->section_headers[elf->section_name_index];
    if (strings->type != XX_ELF_SECTION_STRTAB || strings->offset > size || strings->size > size - strings->offset ||
        (strings->flags & XX_ELF_SECTION_FLAG_COMPRESSED)) return NULL;
    for (uint64_t i = 0; i < elf->section_header_count; ++i) {
        const xx_elf_section_header *s = &elf->section_headers[i];
        if (s->type == XX_ELF_SECTION_PROGBITS && (s->flags & XX_ELF_SECTION_FLAG_ALLOC) &&
            !(s->flags & XX_ELF_SECTION_FLAG_COMPRESSED) && s->offset <= size && s->size <= size - s->offset &&
            s->name_offset < strings->size && strings->size - s->name_offset >= sizeof(".opd") &&
            !memcmp(image + strings->offset + s->name_offset, ".opd", sizeof(".opd"))) return s;
    }
    return NULL;
}

static void elf_add_opd_code(xxemul_elf_names *names, const xx_elf *elf, const uint8_t *descriptor, uint64_t length)
{
    uint64_t pc = shared_word(descriptor, 8, elf->data_encoding == XX_ELF_DATA_MSB);
    if ((pc & 3u) || xx_elf_get_number_of_program_headers(elf) > 256u) return;
    for (uint64_t i = 0; i < xx_elf_get_number_of_program_headers(elf); ++i) {
        const xx_elf_program_header *ph = xx_elf_get_program_header(elf, i);
        if (!ph || ph->type != XX_ELF_PROGRAM_LOAD || !(ph->flags & 1u) || pc < ph->virtual_address) continue;
        uint64_t delta = pc - ph->virtual_address;
        if (delta >= ph->file_size || ph->file_size - delta < 4) continue;
        elf_export_name *alias = &names->entries[names->count++];
        *alias = alias[-1];
        alias->address = pc;
        alias->symbol_size = length <= ph->file_size - delta ? length : 0;
        alias->ordinal |= 1u << 28; /* Prefer a directly named code function. */
        return;
    }
}

/* Static symbols are optional. Keep the loader independent of
 * debug metadata and retain only an address index and its string table. */
static void elf_index_static(xxemul *cpu, xx_elf *elf, const uint8_t *image, size_t size, xxemul_elf_shared *module, const char *dependency, int ppc_descriptor)
{
    uint64_t table = 0;
    uint64_t bias = module ? module->info.load_bias : 0;
    /* ET_DYN loading uses program headers only. Read optional sections
     * after linking and never make them a prerequisite for execution. */
    if (!elf->format.base_info_handled && !xx_elf_handle_base_info(&elf->format, NULL)) return;
    while (table < elf->section_header_count && elf->section_headers[table].type != XX_ELF_SECTION_SYMTAB) ++table;
    if (table == elf->section_header_count) return;
    const xx_elf_section_header *sym = &elf->section_headers[table];
    if (sym->link >= elf->section_header_count || sym->entry_size != (xx_elf_is_64(elf) ? 24u : 16u)) return;
    const xx_elf_section_header *str = &elf->section_headers[sym->link];
    uint64_t count = sym->size / sym->entry_size;
    if (!count || count > 262144u || str->type != XX_ELF_SECTION_STRTAB || !str->size || str->size > 16u * 1024u * 1024u ||
        str->offset > size || str->size > size - str->offset || ((str->flags | sym->flags) & XX_ELF_SECTION_FLAG_COMPRESSED)) return;

    xxemul_elf_names *names = (xxemul_elf_names *)xx_mem_calloc(1, sizeof(*names));
    if (!names) return;
    const xx_elf_section_header *opd = ppc_descriptor ? elf_opd_section(elf, image, size) : NULL;
    size_t capacity = (size_t)count * (opd ? 2u : 1u);
    names->entries = (elf_export_name *)xx_mem_alloc(capacity * sizeof(*names->entries));
    if (!names->entries) goto discard;
    xx_pd_struct pd = xx_pd_init();
    xx_elf_symbol_details_state *cursor = xx_elf_create_symbol_details_reading(elf, table, &pd);
    if (!cursor) goto discard;
    do {
        const xx_elf_symbol_details *s = xx_elf_get_current_symbol_details(elf, cursor);
        if (!s || names->count >= capacity) break;
        /* Include assembler labels but not local mapping symbols ($a, $t,
         * $d), section names or file records. */
        if (s->type > 2 || (!s->type && !s->binding) || !s->section_index ||
            s->section_index >= elf->section_header_count || s->name_offset >= str->size) continue;
        const xx_elf_section_header *section = &elf->section_headers[s->section_index];
        int thumb = cpu->arch == XXEMUL_ARCH_ARM && !xx_elf_is_64(elf) && s->type == 2 && (s->value & 1);
        uint64_t value = thumb ? s->value - 1 : s->value;
        if (!(section->flags & XX_ELF_SECTION_FLAG_ALLOC) || value < section->address || value - section->address >= section->size ||
            value > UINT64_MAX - bias || (module && !shared_mapped(module, value, 1, 0))) continue;
        uint64_t address = bias + value;
        if (address < cpu->region_address || address - cpu->region_address >= cpu->region_size) continue;
        const uint8_t *start = image + str->offset + s->name_offset;
        size_t available = (size_t)(str->size - s->name_offset);
        const uint8_t *end = memchr(start, 0, available < 4096 ? available : 4096);
        if (!end || end == start) continue;
        const uint8_t *p = start;
        while (p < end && *p >= 32 && *p != 127) ++p;
        if (p != end) continue;
        elf_export_name *record = &names->entries[names->count++];
        record->address = address;
        record->name = s->name_offset;
        record->thumb = thumb;
        /* Only a declared object or code extent can describe an interior
         * address. Assembly labels remain exact even in allocated sections. */
        int sized = s->type == 1 || (s->type == 2 && (section->flags & 4u));
        record->symbol_size = sized && s->size && s->size <= section->size - (value - section->address) &&
                              s->size <= cpu->region_size - (address - cpu->region_address) &&
                              (!module || shared_mapped(module, value, s->size, s->type == 2)) ? s->size : 0;
        /* Prefer named functions/objects to labels and global to local aliases. */
        record->ordinal = (s->type ? 0u : 1u << 30) | (s->binding ? 0u : 1u << 29) | (uint32_t)s->index;
        if (section == opd && s->type == 2 && !(value & 7u) && names->count < capacity) {
            uint64_t delta = value - section->address;
            if (section->size - delta >= 24) elf_add_opd_code(names, elf, image + section->offset + delta, s->size);
        }
    } while (xx_elf_symbol_details_move_to_next(elf, cursor, &pd));
    xx_elf_free_symbol_details_reading(elf, cursor);
    if (pd.last_error || !names->count) goto discard;
    names->owned_strings = (char *)xx_mem_alloc((size_t)str->size);
    if (!names->owned_strings) goto discard;
    memcpy(names->owned_strings, image + str->offset, (size_t)str->size);
    names->strings = names->owned_strings;
    elf_set_dependency(names, dependency);
    qsort(names->entries, names->count, sizeof(*names->entries), elf_export_compare);
    names->next = cpu->elf_names;
    cpu->elf_names = names;
    return;
discard:
    xx_mem_free(names->entries);
    xx_mem_free(names);
}

/* Index validated metadata only after linking. Standalone libraries retain
 * their own string table. For linked images keep the strings, not the
 * dependency CPU, loader context or a second copy of guest memory. */
static void elf_index_exports(xxemul *cpu, xxemul_elf_shared *module, int take_strings, const char *dependency)
{
    xxemul_elf_names *names;
    size_t bytes, budget;
    uint32_t i;
    if (module->symbol_count < 2 || !module->strings || module->allocated >= module->config.max_memory_bytes) return;
    budget = module->config.max_memory_bytes - module->allocated;
    if (budget <= sizeof(*names) || module->symbol_count > (budget - sizeof(*names)) / sizeof(elf_export_name)) return;
    bytes = module->symbol_count * sizeof(elf_export_name);
    names = (xxemul_elf_names *)xx_mem_alloc(sizeof(*names));
    if (!names) return;
    names->entries = (elf_export_name *)xx_mem_alloc(bytes);
    names->count = 0;
    if (names->entries) {
        for (i = 1; i < module->symbol_count; ++i) {
            const shared_symbol *symbol = &module->symbols[i];
            unsigned type = symbol->info & 15u, binding = symbol->info >> 4, visibility = symbol->other & 3u;
            uint64_t value = symbol->value;
            const char *name = module->strings + symbol->name;
            elf_export_name *record;
            if (!*name || !symbol->section || symbol->section >= 0xff00 || type > 2 || (binding != 1 && binding != 2) ||
                visibility == 1 || visibility == 2 || !(symbol->version & 0x7fffu) || (symbol->version & 0x8000u)) continue;
            if (module->info.machine == 40 && type == 2) value &= ~UINT64_C(1);
            if (value > UINT64_MAX - module->info.load_bias || !shared_mapped(module, value, 1, type == 2)) continue;
            while (*name && (unsigned char)*name >= 32 && (unsigned char)*name != 127) ++name;
            if (*name) continue;
            record = names->entries + names->count++;
            record->address = module->info.load_bias + value;
            record->thumb = module->info.machine == 40 && type == 2 && (symbol->value & 1u);
            record->symbol_size = (type == 1 || type == 2) && symbol->size &&
                                  shared_mapped(module, value, symbol->size, type == 2) ? symbol->size : 0;
            record->name = symbol->name;
            record->ordinal = i;
        }
    }
    if (!names->count) {
        xx_mem_free(names->entries);
        xx_mem_free(names);
        return;
    }
    qsort(names->entries, names->count, sizeof(elf_export_name), elf_export_compare);
    elf_set_dependency(names, dependency);
    names->strings = module->strings;
    names->owned_strings = take_strings ? module->strings : NULL;
    if (take_strings) module->strings = NULL;
    names->next = cpu->elf_names;
    cpu->elf_names = names;
}

const char *xxemul_elf_lookup_symbol(const xxemul *emulator, uint64_t address, uint64_t *offset, const char **dependency)
{
    if (dependency) *dependency = NULL;
    const xxemul_elf_names *names;
    const char *match = NULL;
    if (offset) *offset = 0;
    if (!emulator) return NULL;
    for (names = emulator->elf_names; names; names = names->next) {
        size_t first = 0, end = names->count;
        while (first < end) {
            size_t mid = first + (end - first) / 2;
            if (names->entries[mid].address < address) first = mid + 1;
            else end = mid;
        }
        if (first < names->count && names->entries[first].address == address) {
            if (offset) *offset = 0;
            if (dependency) *dependency = names->dependency[0] ? names->dependency : NULL;
            return names->strings + names->entries[first].name;
        }
        if (offset && first) {
            /* Stop at the next symbol. Never infer a size from alignment
             * padding or another export. Prefer the first matching alias. */
            size_t last = first;
            uint64_t base = names->entries[first - 1].address;
            while (first && names->entries[first - 1].address == base) --first;
            for (; first < last; ++first) {
                const elf_export_name *record = &names->entries[first];
                /* Function pointers can retain the Thumb state bit. Exact
                 * object symbols at odd addresses already took precedence. */
                uint64_t delta = (record->thumb ? address & ~UINT64_C(1) : address) - base;
                /* A later table can have an exact local name inside an
                 * exported function. Keep the nearest match until then. */
                if ((!delta || delta < record->symbol_size) && (!match || delta < *offset)) {
                    if (dependency) *dependency = names->dependency[0] ? names->dependency : NULL;
                    *offset = delta;
                    match = names->strings + record->name;
                    break;
                }
            }
        }
    }
    return match;
}

const char *xxemul_elf_symbol_at(const xxemul *emulator, uint64_t address, uint64_t *offset)
{
    return xxemul_elf_lookup_symbol(emulator, address, offset, NULL);
}

const char *xxemul_elf_describe_symbol(const xxemul *emulator, uint64_t address, char *buffer, size_t capacity)
{
    uint64_t offset;
    const char *library;
    const char *name = xxemul_elf_lookup_symbol(emulator, address, &offset, &library);
    if (name) {
        char suffix[24] = {0};
        if (!buffer || !capacity || (!offset && !library)) return name;
        if (offset) snprintf(suffix, sizeof(suffix), "+0x%llX", (unsigned long long)offset);
        if (library) {
            int n = snprintf(buffer, capacity, "%s!%s%s", library, name, suffix);
            if (n > 0 && (size_t)n < capacity) return buffer;
        }
        if (!offset) return name;
        int n = snprintf(buffer, capacity, "%s%s", name, suffix);
        return n > 0 && (size_t)n < capacity ? buffer : name;
    }
    return NULL;
}

const char *xxemul_elf_symbol_name(const xxemul *emulator, uint64_t address)
{
    return xxemul_elf_symbol_at(emulator, address, NULL);
}

xxemul_status xxemul_elf_shared_find_export(const xxemul_elf_shared *module, const char *name, uint64_t *address)
{
    uint32_t i;
    if (address) *address = 0;
    if (!module || !name || !*name || !address) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (i = 1; i < module->symbol_count; ++i) {
        const shared_symbol *symbol = &module->symbols[i];
        unsigned binding = symbol->info >> 4, visibility = symbol->other & 3u;
        if (!symbol->section || (binding != 1 && binding != 2) || visibility == 1 || visibility == 2 || !(symbol->version & 0x7fffu) || (symbol->version & 0x8000u) ||
            strcmp(module->strings + symbol->name, name))
            continue;
        if ((symbol->info & 15u) == 6 || (symbol->info & 15u) == 10 || symbol->section == 0xfff2) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        if (symbol->section == 0xfff1) {
            *address = symbol->value;
            return XXEMUL_STATUS_OK;
        }
        if (symbol->section >= 0xff00 || symbol->value > UINT64_MAX - module->info.load_bias ||
            !shared_mapped((xxemul_elf_shared *)module, module->info.machine == 40 ? symbol->value & ~UINT64_C(1) : symbol->value, 1, 0))
            return XXEMUL_STATUS_INVALID_IMAGE;
        *address = module->info.load_bias + symbol->value;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_ADDRESS_FAULT;
}
size_t xxemul_elf_shared_initializer_count(const xxemul_elf_shared *module)
{
    return module ? module->initializer_count : 0;
}
xxemul_status xxemul_elf_shared_initializer_at(const xxemul_elf_shared *module, size_t index, uint64_t *address)
{
    if (address) *address = 0;
    if (!module || !address) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (index >= module->initializer_count) return XXEMUL_STATUS_ADDRESS_FAULT;
    *address = module->initializers[index];
    return XXEMUL_STATUS_OK;
}

enum {
    PRIMARY_BEFORE_INIT = 1,
    PRIMARY_WAIT_INIT,
    PRIMARY_ARRAY,
    PRIMARY_WAIT_ARRAY,
    PRIMARY_WAIT_FUNCTION,
    PRIMARY_COMPLETE,
    PRIMARY_FAILED
};

static uint64_t primary_pc(const xxemul *emulator)
{
    if (emulator->arch == XXEMUL_ARCH_RISCV) return emulator->riscv.pc;
    if (emulator->arch == XXEMUL_ARCH_ARM) return emulator->arm.pc;
    if (emulator->arch == XXEMUL_ARCH_MIPS)
        return emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ? emulator->mips64.pc : emulator->mips.pc;
    return emulator->x86.ip;
}

static uint64_t primary_sp(const xxemul *emulator)
{
    if (emulator->arch == XXEMUL_ARCH_RISCV) return emulator->mode == XXEMUL_MODE_RISCV32 ? (uint32_t)emulator->riscv.x[2] : emulator->riscv.x[2];
    if (emulator->arch == XXEMUL_ARCH_ARM) return emulator->arm.sp;
    if (emulator->arch == XXEMUL_ARCH_MIPS)
        return emulator->mode == XXEMUL_MODE_MIPS64 || emulator->mode == XXEMUL_MODE_MIPS64_BE ? emulator->mips64.gpr[29] : emulator->mips.gpr[29];
    return emulator->x86.gpr[XXEMUL_X86_RSP];
}

static void primary_loader_pc(xxemul_elf_shared *module)
{
    xxemul *emulator = module->emulator;
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        if (module->width == 4u) {
            /* The abstract loader's return address is an ARM-state address.
             * Each subsequent callback selects its own ARM/Thumb state. */
            emulator->mode = XXEMUL_MODE_ARM_A32;
            emulator->arm.pstate &= ~UINT32_C(0x0600fc20);
        }
        emulator->arm.pc = module->primary_return;
    } else if (emulator->arch == XXEMUL_ARCH_MIPS) {
        if (module->width == 8u) {
            emulator->mips64.pc = module->primary_return;
            emulator->mips64_delay_pending = 0;
        } else {
            emulator->mips.pc = (uint32_t)module->primary_return;
            emulator->mips_delay_pending = 0;
        }
    } else if (emulator->arch == XXEMUL_ARCH_RISCV) emulator->riscv.pc = module->primary_return;
    else emulator->x86.ip = module->primary_return;
}

static xxemul *xxemul_load_elf_primary(xx_elf *elf, xxemul_image_format format, const uint8_t *image, const char *path, size_t size, uint64_t image_base, xxemul_status *status)
{
    xxemul_elf_shared_config config;
    xxemul_elf_result result;
    xxemul_elf_shared *module;
    uint64_t phoff, low = UINT64_MAX, dynamic_offset = 0, dynamic_size = 0, i;
    uint64_t entry, init = 0, soname = UINT64_MAX;
    uint16_t phsize, phcount;
    unsigned width = format == XXEMUL_IMAGE_ELF64 ? 8u : 4u;
    int found_dynamic = 0, big, pie = 0, needed = 0;
    arm_link_context ctx = {0};
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (size < (width == 8u ? 64u : 52u) || image[4] != (width == 8u ? 2u : 1u) || (image[5] != 1u && image[5] != 2u)) return NULL;
    big = image[5] == 2u;
    entry = shared_word(image + 24u, width, big);
    uint16_t machine = shared_u16(image + 18u, big);
    int freebsd_image = image[7] == 9u;
    if ((!freebsd_image && image[7] != 0u && image[7] != 3u) || (big && machine != 8u) ||
        (freebsd_image && (machine == 8u || machine == 243u || (machine == 40u && image[39] != 5u))) ||
        (machine != 8u && machine != 243u && (width == 8u ? machine != 62u && machine != 183u : machine != 3u && machine != 40u))) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    phoff = width == 8u ? shared_u64(image + 32u, big) : shared_u32(image + 28u, big);
    phsize = shared_u16(image + (width == 8u ? 54u : 42u), big);
    phcount = shared_u16(image + (width == 8u ? 56u : 44u), big);
    if (phsize != (width == 8u ? 56u : 32u) || !phcount || phcount > ELF_SHARED_MAX_PHDRS || phoff > size || (uint64_t)phsize * phcount > size - phoff) return NULL;
    for (i = 0; i < phcount; ++i) {
        const uint8_t *p = image + (size_t)phoff + (size_t)i * phsize;
        uint32_t type = shared_u32(p, big);
        uint64_t address = width == 8u ? shared_u64(p + 16u, big) : shared_u32(p + 8u, big);
        uint64_t memory = width == 8u ? shared_u64(p + 40u, big) : shared_u32(p + 20u, big);
        if (type == 3u) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
            return NULL;
        }
        if (type == 1u && memory && address < low) low = address;
        if (type == 2u) {
            if (found_dynamic++) return NULL;
            dynamic_offset = width == 8u ? shared_u64(p + 8u, big) : shared_u32(p + 4u, big);
            dynamic_size = width == 8u ? shared_u64(p + 32u, big) : shared_u32(p + 16u, big);
        }
    }
    if (!found_dynamic || !dynamic_size || dynamic_size % (width * 2u) || dynamic_offset > size || dynamic_size > size - dynamic_offset ||
        dynamic_size / (width * 2u) > ELF_SHARED_MAX_DYNAMIC || low == UINT64_MAX)
        return NULL;
    for (i = 0; i < dynamic_size / (width * 2u); ++i) {
        const uint8_t *p = image + (size_t)dynamic_offset + (size_t)i * width * 2u;
        uint64_t tag = shared_word(p, width, big), value = shared_word(p + width, width, big);
        if (!tag) break;
        if (tag == 12u) init = value;
        if (tag == 14u) soname = value;
        if (tag == UINT64_C(0x6ffffffb) && (value & UINT64_C(0x08000000))) pie = 1; /* DF_1_PIE */
        if (tag == 1u) needed = 1;
    }
    /* Use the existing direct ARM dependency resolver only with a real
     * executable and a source directory. Never resolve a standalone SO. */
    /* FreeBSD uses the same relative relocations, but no Linux dependency resolver. */
    if (freebsd_image && (!pie || needed)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    if (needed && (!pie || !path || !*path || (machine != 40u && machine != 183u))) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    /* Some library packers publish their DT_INIT wrapper in e_entry too.
     * Require a self-named library and an exact initializer alias; this does
     * not admit arbitrary nonzero-entry ET_DYN executables. */
    if (pie && (!entry || soname != UINT64_MAX)) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    if (!pie && entry && (!init || soname == UINT64_MAX || (machine == 40u ? (entry & ~UINT64_C(1)) != (init & ~UINT64_C(1)) : entry != init))) {
        *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        return NULL;
    }
    memset(&config, 0, sizeof(config));
    low &= ~UINT64_C(4095);
    if (image_base) {
        if (image_base < low) {
            *status = XXEMUL_STATUS_INVALID_ARGUMENT;
            return NULL;
        }
        config.load_bias = image_base - low;
    }
    if (needed) {
        ctx.path = path;
        config.auxiliary_bytes = 8u * 1024u * 1024u;
        config.import_resolver = arm_resolve_import;
        config.import_context = &ctx;
    }
    unsigned flags = pie ? ELF_PRIMARY_PIE : ELF_PRIMARY_LIBRARY;
    if (image_base) flags |= ELF_EXPLICIT_BIAS;
    if (needed) flags |= ELF_ARM_DEPENDENCIES;
    module = shared_create(image, size, &config, &result, flags);
    if (needed) {
        if (module) {
            for (size_t j = 0; j < ctx.count; ++j) elf_index_exports(module->emulator, ctx.libraries[j], 1, ctx.needed[j]);
        }
        while (ctx.count) xxemul_elf_shared_destroy(ctx.libraries[--ctx.count]);
    }
    if (!module) {
        *status = result.status;
        return NULL;
    }
    if (pie) {
        /* Reuse the bounded REL/RELA loader, but hand control to the real
         * process entry. No shared-library return stub or initializer ABI. */
        xxemul *cpu = module->emulator;
        int thumb = machine == 40u && (entry & 1u);
        uint64_t pc = thumb ? entry - 1u : entry;
        int riscv = module->info.arch == XXEMUL_ARCH_RISCV;
        unsigned unit = module->info.arch == XXEMUL_ARCH_X86 ? 1u : (thumb || riscv) ? 2u : 4u;
        int backed = 0;
        for (size_t j = 0; j < module->segment_count; ++j) {
            const shared_segment *seg = &module->segments[j];
            if ((seg->flags & 1u) && pc >= seg->address && seg->file_size >= unit &&
                pc - seg->address <= seg->file_size - unit) {
                uint64_t delta = pc - seg->address;
                if (!riscv || riscv_entry_backed(image + seg->offset + delta, seg->file_size - delta)) backed = 1;
            }
        }
        if (!backed || pc % unit || module->initializer_count) {
            *status = module->initializer_count ? XXEMUL_STATUS_UNSUPPORTED_IMAGE : XXEMUL_STATUS_INVALID_IMAGE;
            xxemul_elf_shared_destroy(module);
            return NULL;
        }
        pc += module->info.load_bias;
        if (module->info.arch == XXEMUL_ARCH_X86) cpu->x86.ip = pc;
        else if (module->info.arch == XXEMUL_ARCH_ARM) {
            cpu->arm.pc = pc;
            if (thumb) {
                cpu->mode = XXEMUL_MODE_ARM_T32;
                cpu->arm.pstate |= 0x20u;
            }
        } else if (riscv) cpu->riscv.pc = pc;
        else if (width == 8u) cpu->mips64.gpr[25] = cpu->mips64.pc = pc;
        else cpu->mips.gpr[25] = cpu->mips.pc = (uint32_t)pc;
        elf_record_module(cpu, path, module, pc);
        elf_index_static(cpu, elf, image, size, module, NULL, 0);
        elf_index_exports(cpu, module, 1, NULL);
        module->emulator = NULL;
        xxemul_elf_shared_destroy(module);
        *status = XXEMUL_STATUS_OK;
        return cpu;
    }
    if (entry && (soname >= module->string_size || !module->strings[soname] || !memchr(module->strings + soname, 0, module->string_size - (size_t)soname))) {
        xxemul_elf_shared_destroy(module);
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return NULL;
    }
    module->primary_return = module->info.auxiliary_address + 0x80u;
    module->emulator->elf_primary = module;
    elf_record_module(module->emulator, path, module, 0);
    elf_index_static(module->emulator, elf, image, size, module, NULL, 0);
    elf_index_exports(module->emulator, module, 0, NULL);
    primary_loader_pc(module);
    *status = XXEMUL_STATUS_OK;
    return module->emulator;
}

const xxemul_elf_shared_info *xxemul_elf_primary_get_info(const xxemul *emulator)
{
    return emulator && emulator->elf_primary ? &emulator->elf_primary->info : NULL;
}

xxemul_status xxemul_elf_primary_find_export(const xxemul *emulator, const char *name, uint64_t *address)
{
    if (address) *address = 0;
    if (!emulator || !name || !address) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!emulator->elf_primary) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return xxemul_elf_shared_find_export(emulator->elf_primary, name, address);
}

const char *xxemul_elf_primary_next_function(const xxemul *emulator, size_t *cursor, uint64_t *address)
{
    xxemul_elf_shared *module = emulator ? emulator->elf_primary : NULL;
    if (address) *address = 0;
    if (!module || !cursor || !address) return NULL;
    while (*cursor < module->symbol_count) {
        const shared_symbol *symbol = &module->symbols[(*cursor)++];
        unsigned binding = symbol->info >> 4, visibility = symbol->other & 3u;
        uint64_t value = symbol->value;
        const char *name = module->strings + symbol->name;
        if ((symbol->info & 15u) != 2 || !symbol->section || symbol->section >= 0xff00 || !*name ||
            (binding != 1 && binding != 2) || visibility == 1 || visibility == 2 ||
            !(symbol->version & 0x7fffu) || (symbol->version & 0x8000u)) continue;
        if (module->info.machine == 40) value &= ~UINT64_C(1);
        if (symbol->value > UINT64_MAX - module->info.load_bias || !shared_callable(module, value)) continue;
        uint64_t target = module->info.load_bias + symbol->value;
        if ((module->width == 4 && target > UINT32_MAX) ||
            ((module->info.machine == 8 || module->info.machine == 183) && (target & 3u)) ||
            (module->info.machine == 40 && (target & 3u) == 2u)) continue;
        *address = target;
        return name;
    }
    return NULL;
}

xxemul_status xxemul_elf_primary_select_function(xxemul *emulator, const char *name, uint64_t *address)
{
    size_t cursor = 0;
    const char *candidate;
    if (!address) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *address = 0;
    if (!emulator || !emulator->elf_primary || emulator->elf_primary->primary_stage || !name || !*name)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    emulator->elf_primary->selected_function = 0;
    while ((candidate = xxemul_elf_primary_next_function(emulator, &cursor, address)) != NULL) {
        if (strcmp(candidate, name) == 0) {
            emulator->elf_primary->selected_function = *address;
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

xxemul_status xxemul_elf_primary_launch_args(xxemul *emulator, int *argc, const char *const **argv,
                                              const char **storage, size_t capacity, uint64_t *selected)
{
    xxemul_status status;
    const char *const *args;
    if (!emulator || !selected || !argc || *argc < 0 || !argv || (*argc && !*argv)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *selected = 0;
    args = *argv;
    if (!emulator->elf_primary || *argc < 2 || !args[1] || strncmp(args[1], "--export=", 9)) return XXEMUL_STATUS_OK;
    if (!args[1][9] || *argc > 129 || !storage || capacity < (size_t)*argc) return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = xxemul_elf_primary_select_function(emulator, args[1] + 9, selected);
    if (status != XXEMUL_STATUS_OK) return status;
    storage[0] = args[0];
    for (int i = 2; i < *argc; ++i) storage[i - 1] = args[i];
    storage[--*argc] = NULL;
    *argv = storage;
    return XXEMUL_STATUS_OK;
}

int xxemul_elf_primary_function_pending(const xxemul *emulator)
{
    const xxemul_elf_shared *module = emulator ? emulator->elf_primary : NULL;
    return module && module->selected_function && module->primary_stage < PRIMARY_WAIT_FUNCTION;
}

xxemul_status xxemul_elf_primary_get_entry(const xxemul *emulator, uint64_t *address)
{
    if (address) *address = 0;
    if (!emulator || !address) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!emulator->elf_primary) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (emulator->elf_primary->initializer_count) *address = emulator->elf_primary->initializers[0];
    return XXEMUL_STATUS_OK;
}

void xxemul_elf_primary_destroy(xxemul *emulator)
{
    xxemul_elf_shared *module;
    if (!emulator) return;
    while (emulator->elf_images) {
        xxemul_elf_image *image = emulator->elf_images;
        emulator->elf_images = image->next;
        xx_mem_free(image);
    }
    while (emulator->elf_names) {
        xxemul_elf_names *names = emulator->elf_names;
        emulator->elf_names = names->next;
        xx_mem_free(names->owned_strings);
        xx_mem_free(names->entries);
        xx_mem_free(names);
    }
    if (!(module = emulator->elf_primary)) return;
    emulator->elf_primary = NULL;
    /* The containing emulator owns its CPU. Release only module metadata. */
    module->emulator = NULL;
    xxemul_elf_shared_destroy(module);
}

static xxemul_status primary_fail(xxemul_elf_shared *module, xxemul_status status, const char *message)
{
    (void)snprintf(module->primary_error, sizeof(module->primary_error), "%s", message);
    module->primary_stage = PRIMARY_FAILED;
    module->emulator->halted = 1;
    return status;
}

static int primary_word(xxemul_elf_shared *module, uint64_t address, uint64_t *value)
{
    uint8_t bytes[8];
    if (xxemul_read_memory(module->emulator, address, bytes, module->width) != XXEMUL_STATUS_OK) return 0;
    *value = shared_word(bytes, module->width, module->big_endian);
    return 1;
}

xxemul_status xxemul_elf_primary_start(xxemul *emulator)
{
    xxemul_elf_shared *module = emulator->elf_primary;
    uint64_t sp = primary_sp(emulator), argc;
    if (!module || module->primary_stage) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (sp < module->info.stack_address + 0x100u || !primary_word(module, sp, &argc) || argc > 1024u || sp > UINT64_MAX - (argc + 3u) * module->width)
        return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "invalid primary ELF initial process stack");
    module->primary_argc = argc;
    module->primary_argv = sp + module->width;
    module->primary_envp = sp + (argc + 2u) * module->width;
    module->primary_stack = (sp - 0x100u) & ~UINT64_C(15);
    module->primary_stage = PRIMARY_BEFORE_INIT;
    primary_loader_pc(module);
    return XXEMUL_STATUS_OK;
}

static xxemul_status primary_array(xxemul_elf_shared *module)
{
    uint64_t i, array = 0, size = 0;
    unsigned seen = 0;
    for (i = 0; i < module->dynamic_size / (module->width * 2u); ++i) {
        uint64_t address = module->info.load_bias + module->dynamic_address + i * module->width * 2u, tag, value;
        if (!primary_word(module, address, &tag) || !primary_word(module, address + module->width, &value))
            return primary_fail(module, XXEMUL_STATUS_ADDRESS_FAULT, "cannot read live ELF initializer metadata");
        if (!tag) break;
        if (tag == 25u) {
            if (seen & 1u) return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "duplicate live DT_INIT_ARRAY");
            seen |= 1u;
            array = value;
        } else if (tag == 27u) {
            if (seen & 2u) return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "duplicate live DT_INIT_ARRAYSZ");
            seen |= 2u;
            size = value;
        }
    }
    if (i == module->dynamic_size / (module->width * 2u) || size % module->width || size / module->width >= ELF_SHARED_MAX_INITIALIZERS || (array && !(seen & 2u)) ||
        (size && (!array || !shared_mapped(module, array, size, 0))) || array > UINT64_MAX - module->info.load_bias)
        return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "invalid live ELF initializer array");
    module->primary_array = module->info.load_bias + array;
    module->primary_array_count = size / module->width;
    module->primary_array_index = 0;
    module->primary_stage = PRIMARY_ARRAY;
    return XXEMUL_STATUS_OK;
}

static xxemul_status primary_call(xxemul_elf_shared *module, uint64_t target)
{
    xxemul *emulator = module->emulator;
    uint64_t sp = module->primary_stack - module->width;
    uint64_t physical = module->info.machine == 40u ? target & ~UINT64_C(1) : target;
    uint8_t frame[16];
    if (physical < module->info.load_bias || !shared_callable(module, physical - module->info.load_bias))
        return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "ELF initializer is outside executable PT_LOAD");
    if (emulator->arch == XXEMUL_ARCH_RISCV) {
        /* psABI: x1=ra, x2=sp, a0..a2 carry argc, argv, envp. */
        sp = module->primary_stack & ~UINT64_C(15);
        emulator->riscv.x[1] = module->primary_return;
        emulator->riscv.x[2] = sp;
        emulator->riscv.x[10] = module->primary_argc;
        emulator->riscv.x[11] = module->primary_argv;
        emulator->riscv.x[12] = module->primary_envp;
        for (unsigned i = 13; i <= 17; ++i) emulator->riscv.x[i] = 0;
        emulator->riscv.pc = target;
        module->primary_expected_sp = sp;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_MIPS) {
        if ((module->width == 4u && target > UINT32_MAX) || (target & 3u))
            return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "ELF initializer violates MIPS instruction alignment");
        if (module->width == 8u) {
            unsigned i;
            sp = module->primary_stack & ~UINT64_C(15);
            emulator->mips64.gpr[4] = module->primary_argc;
            emulator->mips64.gpr[5] = module->primary_argv;
            emulator->mips64.gpr[6] = module->primary_envp;
            for (i = 7u; i < 12u; ++i) emulator->mips64.gpr[i] = 0;
            emulator->mips64.gpr[25] = target;
            emulator->mips64.gpr[28] = module->mips_gp;
            emulator->mips64.gpr[29] = sp;
            emulator->mips64.gpr[31] = module->primary_return;
            emulator->mips64.pc = target;
            emulator->mips64_delay_pending = 0;
            module->primary_expected_sp = sp;
            return XXEMUL_STATUS_OK;
        }
        /* o32 reserves four argument home words even when a0-a3 carry the
         * arguments. PIC entry needs t9; the callee can derive its own GP. */
        sp = (module->primary_stack - UINT64_C(16)) & ~UINT64_C(7);
        emulator->mips.gpr[4] = (uint32_t)module->primary_argc;
        emulator->mips.gpr[5] = (uint32_t)module->primary_argv;
        emulator->mips.gpr[6] = (uint32_t)module->primary_envp;
        emulator->mips.gpr[7] = 0;
        emulator->mips.gpr[25] = (uint32_t)target;
        emulator->mips.gpr[28] = (uint32_t)module->mips_gp;
        emulator->mips.gpr[29] = (uint32_t)sp;
        emulator->mips.gpr[31] = (uint32_t)module->primary_return;
        emulator->mips.pc = (uint32_t)target;
        emulator->mips_delay_pending = 0;
        module->primary_expected_sp = sp;
        return XXEMUL_STATUS_OK;
    }
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        if ((module->width == 8u && (target & 3u)) || (module->width == 4u && (target > UINT32_MAX || (target & 3u) == 2u)))
            return primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, "ELF initializer violates ARM instruction alignment");
        /* AAPCS passes argc/argv/envp in r0-r2 or x0-x2. The return
         * address is in LR, and no synthetic x86-style frame is pushed. */
        sp = module->primary_stack;
        emulator->arm.gpr[0] = module->primary_argc;
        emulator->arm.gpr[1] = module->primary_argv;
        emulator->arm.gpr[2] = module->primary_envp;
        emulator->arm.gpr[module->width == 8u ? 30u : 14u] = module->primary_return;
        emulator->arm.sp = sp;
        if (module->width == 4u) {
            emulator->mode = (target & 1u) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            emulator->arm.pstate = (emulator->arm.pstate & ~UINT32_C(0x0600fc20)) | ((target & 1u) ? UINT32_C(0x20) : 0u);
        }
        emulator->arm.pc = physical;
        module->primary_expected_sp = sp;
        return XXEMUL_STATUS_OK;
    }
    if (module->width == 8u) {
        uint64_t value = module->primary_return;
        unsigned i;
        for (i = 0; i < 8u; ++i) frame[i] = (uint8_t)(value >> (8u * i));
        if (xxemul_write_memory(emulator, sp, frame, 8u) != XXEMUL_STATUS_OK)
            return primary_fail(module, XXEMUL_STATUS_ADDRESS_FAULT, "cannot build ELF initializer return frame");
        emulator->x86.gpr[XXEMUL_X86_RDI] = module->primary_argc;
        emulator->x86.gpr[XXEMUL_X86_RSI] = module->primary_argv;
        emulator->x86.gpr[XXEMUL_X86_RDX] = module->primary_envp;
    } else {
        uint64_t values[4];
        unsigned i, j;
        values[0] = module->primary_return;
        values[1] = module->primary_argc;
        values[2] = module->primary_argv;
        values[3] = module->primary_envp;
        for (i = 0; i < 4u; ++i)
            for (j = 0; j < 4u; ++j) frame[i * 4u + j] = (uint8_t)(values[i] >> (8u * j));
        if (xxemul_write_memory(emulator, sp, frame, 16u) != XXEMUL_STATUS_OK)
            return primary_fail(module, XXEMUL_STATUS_ADDRESS_FAULT, "cannot build ELF initializer arguments");
    }
    module->primary_expected_sp = sp + module->width;
    emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
    emulator->x86.ip = target;
    return XXEMUL_STATUS_OK;
}

/* The machine has another address now. */
void xxemul_elf_primary_moved(xxemul *emulator)
{
    if (emulator->elf_primary != NULL) emulator->elf_primary->emulator = emulator;
}

/* Whether xxemul_elf_primary_try_step() has nothing left to do. */
int xxemul_elf_primary_quiet(const xxemul *emulator)
{
    return emulator->elf_primary == NULL || !emulator->elf_primary->primary_stage || emulator->elf_primary->primary_stage >= PRIMARY_COMPLETE;
}

int xxemul_elf_primary_is_dispatch(const xxemul *emulator, uint64_t address)
{
    if (!emulator || xxemul_elf_primary_quiet(emulator)) return 0;
    const xxemul_elf_shared *module = emulator->elf_primary;
    if (address != module->primary_return) return 0;
    if (emulator->arch != XXEMUL_ARCH_MIPS) return 1;
    return !(module->width == 8u ? emulator->mips64_delay_pending : emulator->mips_delay_pending);
}

int xxemul_elf_primary_try_step(xxemul *emulator, xxemul_step_info *info, xxemul_status *status)
{
    xxemul_elf_shared *module = emulator->elf_primary;
    uint64_t target;
    if (!module || !module->primary_stage || module->primary_stage >= PRIMARY_COMPLETE || primary_pc(emulator) != module->primary_return) return 0;
    if (emulator->arch == XXEMUL_ARCH_MIPS && (module->width == 8u ? emulator->mips64_delay_pending : emulator->mips_delay_pending)) return 0;
    if (info) info->address = module->primary_return;
    if ((module->primary_stage == PRIMARY_WAIT_INIT || module->primary_stage == PRIMARY_WAIT_ARRAY ||
         module->primary_stage == PRIMARY_WAIT_FUNCTION) && primary_sp(emulator) != module->primary_expected_sp) {
        char detail[160];
        (void)snprintf(detail, sizeof(detail), "ELF %s did not restore SP (expected 0x%llx, got 0x%llx)",
                       module->primary_stage == PRIMARY_WAIT_FUNCTION ? "export" : "initializer",
                       (unsigned long long)module->primary_expected_sp, (unsigned long long)primary_sp(emulator));
        *status = primary_fail(module, XXEMUL_STATUS_INVALID_IMAGE, detail);
        return 1;
    }
    primary_loader_pc(module);
    if (module->primary_stage == PRIMARY_BEFORE_INIT && module->init) {
        module->primary_stage = PRIMARY_WAIT_INIT;
        *status = primary_call(module, module->info.load_bias + module->init);
        if (info) info->next_address = primary_pc(emulator);
        return 1;
    }
    if (module->primary_stage == PRIMARY_BEFORE_INIT || module->primary_stage == PRIMARY_WAIT_INIT) {
        *status = primary_array(module);
        if (*status != XXEMUL_STATUS_OK) return 1;
    } else if (module->primary_stage == PRIMARY_WAIT_ARRAY) {
        ++module->primary_array_index;
        module->primary_stage = PRIMARY_ARRAY;
    }
    while (module->primary_array_index < module->primary_array_count) {
        if (!primary_word(module, module->primary_array + module->primary_array_index * module->width, &target)) {
            *status = primary_fail(module, XXEMUL_STATUS_ADDRESS_FAULT, "cannot read live ELF initializer pointer");
            return 1;
        }
        if (!target || target == (module->width == 8u ? UINT64_MAX : UINT32_MAX)) {
            ++module->primary_array_index;
            continue;
        }
        module->primary_stage = PRIMARY_WAIT_ARRAY;
        *status = primary_call(module, target);
        if (info) info->next_address = primary_pc(emulator);
        return 1;
    }
    if (module->selected_function && module->primary_stage != PRIMARY_WAIT_FUNCTION) {
        module->primary_stage = PRIMARY_WAIT_FUNCTION;
        *status = primary_call(module, module->selected_function);
        if (info) info->next_address = primary_pc(emulator);
        return 1;
    }
    module->primary_stage = PRIMARY_COMPLETE;
    emulator->halted = 1;
    *status = XXEMUL_STATUS_HALTED;
    return 1;
}

xxemul_status xxemul_elf_primary_after_step(xxemul *emulator, xxemul_status status)
{
    xxemul_elf_shared *module = emulator->elf_primary;
    if (module && module->primary_stage && module->primary_stage < PRIMARY_COMPLETE && status == XXEMUL_STATUS_HALTED) {
        /* An explicit guest exit terminates the whole process. It does
         * not return to the loader or run any subsequent initializers. */
        if (xxemul_linux_has_exited(emulator->linux_process) && !xxemul_linux_exec_image(emulator->linux_process, NULL)) {
            module->primary_stage = PRIMARY_COMPLETE;
            return status;
        }
        return primary_fail(module, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, module->primary_stage == PRIMARY_WAIT_FUNCTION
                                ? "ELF export halted before returning to its loader" : "ELF initializer halted before returning to its loader");
    }
    return status;
}

const char *xxemul_elf_primary_error(const xxemul *emulator)
{
    return emulator && emulator->elf_primary && emulator->elf_primary->primary_error[0] ? emulator->elf_primary->primary_error : NULL;
}

static xxemul *arm_link_executable(xx_elf *elf, const uint8_t *image, size_t size, const char *path, uint64_t entry, xxemul_mode mode, xxemul_status *status)
{
    arm_link_context ctx = {0};
    xxemul_elf_shared_config cfg = {0};
    xxemul_elf_result result;
    xxemul_elf_shared *module;
    xxemul *cpu = NULL;
    ctx.path = path;
    cfg.auxiliary_bytes = 8u * 1024u * 1024u;
    cfg.import_resolver = arm_resolve_import;
    cfg.import_context = &ctx;
    module = shared_create(image, size, &cfg, &result, ELF_EXPLICIT_BIAS | ELF_FIXED_EXECUTABLE | ELF_ARM_DEPENDENCIES);
    *status = result.status;
    if (module) {
        if (module->initializer_count || (mode != XXEMUL_MODE_ARM_T32 && (entry & 3u))) {
            *status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        } else {
            cpu = module->emulator;
            elf_record_module(cpu, path, module, entry);
            elf_index_static(cpu, elf, image, size, module, NULL, 0);
            elf_index_exports(cpu, module, 1, NULL);
            for (size_t i = 0; i < ctx.count; ++i) elf_index_exports(cpu, ctx.libraries[i], 1, ctx.needed[i]);
            module->emulator = NULL;
            cpu->mode = mode;
            cpu->arm.pc = entry;
            cpu->arm.sp = (cpu->arm.sp - 5u * module->width) & ~UINT64_C(15);
            if (mode == XXEMUL_MODE_ARM_T32) cpu->arm.pstate |= 0x20u;
        }
        xxemul_elf_shared_destroy(module);
    }
    while (ctx.count) xxemul_elf_shared_destroy(ctx.libraries[--ctx.count]);
    return cpu;
}

/* ---- save-state cursor of the primary loader --------------------------------
 * Layout (little-endian): u32 version, u32 stage, then u64 words: four identity
 * words (width, load bias, loader return address, DT_INIT) and nine cursor
 * words (stack, expected SP, selected function, argc, argv, envp, array, array
 * count, array index); then the 256-byte diagnostic. */
#define PRIMARY_CURSOR_VERSION UINT32_C(1)
#define PRIMARY_CURSOR_WORDS 13u

static void primary_cursor_words(const xxemul_elf_shared *module, uint64_t words[PRIMARY_CURSOR_WORDS])
{
    words[0] = module->width;
    words[1] = module->info.load_bias;
    words[2] = module->primary_return;
    words[3] = module->init;
    words[4] = module->primary_stack;
    words[5] = module->primary_expected_sp;
    words[6] = module->selected_function;
    words[7] = module->primary_argc;
    words[8] = module->primary_argv;
    words[9] = module->primary_envp;
    words[10] = module->primary_array;
    words[11] = module->primary_array_count;
    words[12] = module->primary_array_index;
}

size_t xxemul_elf_primary_save_cursor(const xxemul *emulator, void *buffer, size_t capacity)
{
    const xxemul_elf_shared *module = emulator ? emulator->elf_primary : NULL;
    uint64_t words[PRIMARY_CURSOR_WORDS];
    uint8_t *out = (uint8_t *)buffer;
    size_t index, length;
    if (!module || !buffer || capacity < XXEMUL_ELF_PRIMARY_CURSOR_SIZE) return 0;
    primary_cursor_words(module, words);
    memset(out, 0, XXEMUL_ELF_PRIMARY_CURSOR_SIZE);
    shared_store(out, PRIMARY_CURSOR_VERSION, 4u, 0);
    shared_store(out + 4u, module->primary_stage, 4u, 0);
    for (index = 0; index < PRIMARY_CURSOR_WORDS; ++index) shared_store(out + 8u + index * 8u, words[index], 8u, 0);
    /* Only the text: bytes after the terminator are stale storage. */
    for (length = 0; length + 1u < sizeof(module->primary_error) && module->primary_error[length]; ++length) {}
    memcpy(out + 8u + PRIMARY_CURSOR_WORDS * 8u, module->primary_error, length);
    return XXEMUL_ELF_PRIMARY_CURSOR_SIZE;
}

xxemul_status xxemul_elf_primary_check_cursor(const xxemul *emulator, const void *buffer, size_t size)
{
    const xxemul_elf_shared *module;
    const uint8_t *in = (const uint8_t *)buffer;
    uint64_t words[PRIMARY_CURSOR_WORDS];
    uint32_t stage;
    size_t index;
    if (!emulator) return XXEMUL_STATUS_INVALID_ARGUMENT;
    module = emulator->elf_primary;
    if (!module) return size ? XXEMUL_STATUS_UNSUPPORTED_IMAGE : XXEMUL_STATUS_OK;
    if (!buffer || size != XXEMUL_ELF_PRIMARY_CURSOR_SIZE) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (shared_u32(in, 0) != PRIMARY_CURSOR_VERSION) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    stage = shared_u32(in + 4u, 0);
    if (stage > PRIMARY_FAILED) return XXEMUL_STATUS_INVALID_IMAGE;
    /* The identity words: the same image, loaded at the same place. */
    primary_cursor_words(module, words);
    for (index = 0; index < 4u; ++index)
        if (shared_u64(in + 8u + index * 8u, 0) != words[index]) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_elf_primary_load_cursor(xxemul *emulator, const void *buffer, size_t size)
{
    xxemul_status status = xxemul_elf_primary_check_cursor(emulator, buffer, size);
    const uint8_t *in = (const uint8_t *)buffer;
    xxemul_elf_shared *module;
    if (status != XXEMUL_STATUS_OK || !(module = emulator->elf_primary)) return status;
    module->primary_stage = shared_u32(in + 4u, 0);
    module->primary_stack = shared_u64(in + 8u + 4u * 8u, 0);
    module->primary_expected_sp = shared_u64(in + 8u + 5u * 8u, 0);
    module->selected_function = shared_u64(in + 8u + 6u * 8u, 0);
    module->primary_argc = shared_u64(in + 8u + 7u * 8u, 0);
    module->primary_argv = shared_u64(in + 8u + 8u * 8u, 0);
    module->primary_envp = shared_u64(in + 8u + 9u * 8u, 0);
    module->primary_array = shared_u64(in + 8u + 10u * 8u, 0);
    module->primary_array_count = shared_u64(in + 8u + 11u * 8u, 0);
    module->primary_array_index = shared_u64(in + 8u + 12u * 8u, 0);
    memset(module->primary_error, 0, sizeof(module->primary_error));
    memcpy(module->primary_error, in + 8u + PRIMARY_CURSOR_WORDS * 8u, sizeof(module->primary_error) - 1u);
    return XXEMUL_STATUS_OK;
}
