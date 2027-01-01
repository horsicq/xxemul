/* SPDX-License-Identifier: MIT */
#include "guest_machine.h"
#include "guest_mounts.h"

#include <xxemul/xxemul.h>
#include <xxemul/xxemul_config.h>
#if (defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)) && XXEMUL_ENABLE_ELF
#include <xxemul/xxemul_elf.h>
#endif
#include <xxfclib/codepages/xx_codepage.h>
#include <xxfclib/io/xx_io.h>
#ifdef CX_NATIVE_WIN16
#include "win16_display.h"
#include <xxemul/xxemul_audio.h>
#endif

#ifdef CX_NATIVE_ATARIST
#include <xxemul/xxemul_atarist.h>
#include <xxemul/xxemul_audio.h>
#endif

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct guest_machine {
    xxemul *emulator;
#ifdef CX_NATIVE_WIN16
    guest_output output;
    void *output_context;
    int display_enabled, dialog_reported, window_reported;
    unsigned reported_resource, answered_resource;
    win16_display display;
#endif
#ifdef CX_RETRO_DEBUG_TARGET
    xxemul_image_format format;
    uint64_t image_entry;
#endif
    char error[512];
#ifdef CX_NATIVE_ATARIST
    int display; /* a window shows the screen and sends the keys themselves */
#endif
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
    unsigned exec_transitions;
#endif
};

const char *guest_format_names(void)
{
#if defined(CX_NATIVE_WINDOWS) && XXEMUL_ENABLE_WINDOWS
    return "pe32 or pe64";
#elif defined(CX_NATIVE_WIN16) && XXEMUL_ENABLE_WIN16
    return "ne (16-bit Windows)";
#elif defined(CX_NATIVE_LINUX) && XXEMUL_ENABLE_ELF
    return "elf32 or elf64";
#elif defined(CX_NATIVE_FREEBSD) && XXEMUL_ENABLE_ELF
    return "elf32 or elf64";
#elif defined(CX_NATIVE_NETBSD) && XXEMUL_ENABLE_ELF
    return "a NetBSD program for x86 or x86-64";
#elif defined(CX_NATIVE_OPENBSD) && XXEMUL_ENABLE_ELF
    return "an OpenBSD program for x86 or x86-64";
#elif defined(CX_NATIVE_MACOS) && XXEMUL_ENABLE_DARWIN
    return "macho64";
#elif defined(CX_NATIVE_AMIGAOS) && XXEMUL_ENABLE_AMIGAOS
    return "hunk";
#elif defined(CX_NATIVE_OS2) && XXEMUL_ENABLE_OS2
    return "lx";
#elif defined(CX_NATIVE_ATARIST) && XXEMUL_ENABLE_ATARIST
    return "atari (program, .ST or .MSA disk, TOS ROM)";
#else
#error The guest platform must be enabled in the xxemul build
#endif
}

static const char *format_name(xxemul_image_format format)
{
    switch (format) {
    case XXEMUL_IMAGE_PE32: return "pe32";
    case XXEMUL_IMAGE_PE64: return "pe64";
    case XXEMUL_IMAGE_ELF32: return "elf32";
    case XXEMUL_IMAGE_ELF64: return "elf64";
    case XXEMUL_IMAGE_MACHO64: return "macho64";
    case XXEMUL_IMAGE_AMIGA_HUNK: return "hunk";
    case XXEMUL_IMAGE_OS2_LX: return "lx";
    case XXEMUL_IMAGE_ATARI_PRG: return "atari";
#ifdef CX_NATIVE_WIN16
    case XXEMUL_IMAGE_WINDOWS_NE: return "ne";
#endif
    default: return NULL;
    }
}

#if defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_WIN16)
static int mz_header_offset(xx_io_device *file, uint32_t minimum, uint32_t *offset)
{
    uint8_t dos[64];
    if (!xx_io_read_at(file, 0, dos, sizeof(dos)) || memcmp(dos, "MZ", 2)) return 0;
    *offset = (uint32_t)dos[60] | (uint32_t)dos[61] << 8 | (uint32_t)dos[62] << 16 | (uint32_t)dos[63] << 24;
    return *offset >= minimum;
}
#endif

#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
#ifdef CX_NATIVE_FREEBSD
#define DYNAMIC_REFUSED "'%s' is dynamically linked and needs %s. Name the folder with the FreeBSD system files for this processor: --root DIR"
#elif defined(CX_NATIVE_NETBSD)
#define DYNAMIC_REFUSED "'%s' is dynamically linked and needs %s. Name the folder with the NetBSD system files (x86 or x86-64): --root DIR"
#elif defined(CX_NATIVE_OPENBSD)
#define DYNAMIC_REFUSED "'%s' is dynamically linked and needs %s. Name the folder with the OpenBSD system files for this processor: --root DIR"
#else
#define DYNAMIC_REFUSED "'%s' is dynamically linked and needs %s. Name the folder with the Linux system files for this processor (x86, x86-64, ARM or ARM64): --root DIR"
#endif
#if (defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)) && XXEMUL_ENABLE_ELF
/* NetBSD and OpenBSD programs may have no ABI byte: a note or the name of the dynamic linker tells them. */
#if defined(CX_NATIVE_NETBSD)
#define BSD_KIND(image, size) xxemul_elf_netbsd(image, size)
#elif defined(CX_NATIVE_OPENBSD)
#define BSD_KIND(image, size) xxemul_elf_openbsd(image, size)
#else
#define BSD_KIND(image, size) (xxemul_elf_netbsd(image, size) || xxemul_elf_openbsd(image, size))
#endif
static int elf_bsd(xx_io_device *file)
{
    const int64_t length = xx_io_size(file);
    const size_t size = length > 65536 ? 65536u : length > 0 ? (size_t)length : 0u;
    uint8_t *head = size ? malloc(size) : NULL;
    const int kind = head && xx_io_read_at(file, 0, head, size) ? BSD_KIND(head, size) : 0;
    free(head);
    return kind;
}
#endif

/* The dynamic linker a little-endian ELF program asks for (PT_INTERP), if any. */
static int elf_interpreter(const char *path, char *name, size_t size)
{
    uint8_t h[64], ph[56];
    xx_io_device *file = xx_io_file_open(path, "rb");
    int found = 0;
    name[0] = 0;
    if (!file) return 0;
    if (xx_io_read_at(file, 0, h, 52u) && !memcmp(h, "\177ELF", 4) && h[5] == 1 && (h[4] == 1 || (h[4] == 2 && xx_io_read_at(file, 0, h, 64u)))) {
        const int wide = h[4] == 2;
        const uint8_t *q = h + (wide ? 32 : 28), *n = h + (wide ? 54 : 42);
        const unsigned entry = n[0] | (unsigned)n[1] << 8, count = n[2] | (unsigned)n[3] << 8;
        const uint32_t table = q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24;
        for (unsigned i = 0; i < count && i < 64u && !found && entry >= (wide ? 56u : 32u); ++i) {
            if (!xx_io_read_at(file, (uint64_t)table + (uint64_t)i * entry, ph, wide ? 56u : 32u)) break;
            if (ph[0] != 3 || ph[1] || ph[2] || ph[3]) continue;
            q = ph + (wide ? 8 : 4);
            n = ph + (wide ? 32 : 16);
            found = 1;
            {
                const size_t length = n[0] | (size_t)n[1] << 8;
                if (length && length <= size && xx_io_read_at(file, q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24, name, length)) name[length - 1u] = 0;
            }
        }
    }
    xx_io_close(file);
    for (char *c = name; *c; ++c)
        if ((unsigned char)*c < 32u || (unsigned char)*c > 126u) *c = '?';
    return found;
}
#endif

#ifdef CX_NATIVE_ATARIST
static uint8_t *read_image(xx_io_device *file, size_t *size)
{
    int64_t length = xx_io_size(file);
    uint8_t *image = length > 0 && length <= 4 * 1024 * 1024 ? malloc((size_t)length) : NULL;
    if (image && !xx_io_read_at(file, 0, image, (size_t)length)) {
        free(image);
        image = NULL;
    }
    *size = image ? (size_t)length : 0u;
    return image;
}

/* Everything about the machine that must be known before it starts. */
static int atari_setup(xxemul *emulator, const guest_options *options, char *error, size_t error_size)
{
    xxemul_status status = XXEMUL_STATUS_OK;
    if (options->monochrome) status = xxemul_atari_set_monochrome(emulator, 1);
    if (status != XXEMUL_STATUS_OK) {
        snprintf(error, error_size, "Cannot use the monochrome monitor. %s", xxemul_status_string(status));
        return 0;
    }
    if (options->tos_rom && options->tos_rom[0]) {
        size_t size = 0;
        xx_io_device *file = xx_io_file_open(options->tos_rom, "rb");
        uint8_t *rom = file ? read_image(file, &size) : NULL;
        if (file) xx_io_close(file);
        status = rom ? xxemul_atari_set_rom(emulator, rom, size) : XXEMUL_STATUS_INVALID_IMAGE;
        free(rom);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "'%s' is not a TOS ROM of an Atari ST (192 or 256 KB)", options->tos_rom);
            return 0;
        }
    }
    for (unsigned drive = 0; drive < 2u; ++drive) {
        if (!options->floppy_count[drive]) continue;
        status = xxemul_atari_insert_disk(emulator, drive, options->floppies[drive][0], 1);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot use '%s' as floppy disk %c:. It must be a .ST or .MSA file", options->floppies[drive][0], (int)('A' + drive));
            return 0;
        }
    }
    if (options->enable_audio) status = xxemul_audio_enable(emulator, 1);
    if (status != XXEMUL_STATUS_OK) snprintf(error, error_size, "Cannot turn on the sound. %s", xxemul_status_string(status));
    return status == XXEMUL_STATUS_OK;
}
#endif

static xxemul_image_format detect_format(xx_io_device *file)
{
#if defined(CX_NATIVE_WINDOWS)
    uint8_t pe[26];
    uint32_t offset;
    /* Compact PE32 headers can overlap the DOS header, including the legacy stub. */
    if (!mz_header_offset(file, 4u, &offset) || !xx_io_read_at(file, offset, pe, sizeof(pe)) || memcmp(pe, "PE\0\0", 4) || pe[24] != 0x0b) return 0;
    if (pe[25] == 1) return XXEMUL_IMAGE_PE32;
    if (pe[25] == 2) return XXEMUL_IMAGE_PE64;
#elif defined(CX_NATIVE_WIN16)
    uint8_t ne[64];
    uint32_t offset;
    if (mz_header_offset(file, 64u, &offset) && xx_io_read_at(file, offset, ne, sizeof(ne)) &&
        !memcmp(ne, "NE", 2) && ne[0x36] == 2) return XXEMUL_IMAGE_WINDOWS_NE;
#elif defined(CX_NATIVE_OS2)
    uint8_t magic[2];
    uint32_t offset;
    if (!xx_io_read_at(file, 0, magic, sizeof(magic))) return 0;
    if (!memcmp(magic, "MZ", 2) &&
        (!mz_header_offset(file, 64u, &offset) || !xx_io_read_at(file, offset, magic, sizeof(magic)))) return 0;
    if (!memcmp(magic, "LX", 2)) return XXEMUL_IMAGE_OS2_LX;
#elif defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
    uint8_t id[16];
    if (!xx_io_read_at(file, 0, id, sizeof(id)) || memcmp(id, "\177ELF", 4)) return 0;
#if defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
    {
        uint8_t machine[2];
        if (!elf_bsd(file) || !xx_io_read_at(file, 18, machine, sizeof(machine)) || machine[1] || (machine[0] != 3 && machine[0] != 62)) return 0;
    }
    return id[4] == 2 ? XXEMUL_IMAGE_ELF64 : XXEMUL_IMAGE_ELF32;
#elif defined(CX_NATIVE_FREEBSD)
    if (id[7] == 9 && id[4] == 1) return XXEMUL_IMAGE_ELF32;
    if (id[7] == 9 && id[4] == 2) return XXEMUL_IMAGE_ELF64;
#else
    if (id[7] != 0 && id[7] != 3 && id[7] != 97) return 0;
    if (id[7] == 0 && !memcmp(id + 8, "FreeBSD", 7)) return 0;
    if (elf_bsd(file)) return 0;
    if (id[4] == 1) return XXEMUL_IMAGE_ELF32;
    if (id[4] == 2) return XXEMUL_IMAGE_ELF64;
#endif
#elif defined(CX_NATIVE_MACOS)
    uint8_t magic[4];
    static const uint8_t supported_magic[][4] = {
        {0xcf, 0xfa, 0xed, 0xfe},
        {0xca, 0xfe, 0xba, 0xbe}, {0xbe, 0xba, 0xfe, 0xca},
        {0xca, 0xfe, 0xba, 0xbf}, {0xbf, 0xba, 0xfe, 0xca}
    };
    if (!xx_io_read_at(file, 0, magic, sizeof(magic))) return 0;
    for (size_t i = 0; i < sizeof(supported_magic) / sizeof(supported_magic[0]); ++i) {
        if (!memcmp(magic, supported_magic[i], sizeof(magic))) return XXEMUL_IMAGE_MACHO64;
    }
#elif defined(CX_NATIVE_AMIGAOS)
    uint8_t magic[4];
    if (xx_io_read_at(file, 0, magic, sizeof(magic)) && !memcmp(magic, "\0\0\x03\xf3", 4)) return XXEMUL_IMAGE_AMIGA_HUNK;
#elif defined(CX_NATIVE_ATARIST)
    size_t size;
    uint8_t *image = read_image(file, &size);
    int kind = image ? xxemul_atari_image_kind(image, size) : XXEMUL_ATARI_UNKNOWN;
    free(image);
    if (kind != XXEMUL_ATARI_UNKNOWN) return XXEMUL_IMAGE_ATARI_PRG;
#endif
    return 0;
}

#ifdef CX_HAS_FOLDER_MOUNTS
/* Give the guest the host folders of options->mounts under its own names. */
static int mount_folders(xxemul *emulator, const guest_options *options, char *error, size_t error_size)
{
    const guest_mount_style style = GUEST_MOUNT_STYLE(options);
    for (size_t slot = 0; slot < GUEST_MOUNT_SLOTS; ++slot) {
        const char *directory = options->mounts[slot];
        char name[32];
        xxemul_status status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        if (!directory || !guest_mount_valid(style, slot)) continue;
        guest_mount_name(style, slot, name, sizeof(name));
#if defined(CX_NATIVE_WIN16)
        status = xxemul_win16_mount_drive(emulator, (char)('A' + slot), directory);
#elif defined(CX_NATIVE_WINDOWS) && XXEMUL_ENABLE_WINDOWS
        status = xxemul_windows_mount_drive(emulator, (char)('A' + slot), directory);
#elif defined(CX_NATIVE_OS2)
        status = xxemul_os2_mount_drive(emulator, (char)('A' + slot), directory);
#elif (defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)) && XXEMUL_ENABLE_ELF
        status = xxemul_linux_mount_directory(emulator, name, directory);
#elif defined(CX_NATIVE_MACOS) && XXEMUL_ENABLE_DARWIN
        status = xxemul_darwin_mount_directory(emulator, name, directory);
#elif defined(CX_NATIVE_AMIGAOS)
        {
            char volume[32];
            strcpy(volume, name);
            volume[strlen(volume) - 1u] = '\0'; /* without the colon */
            status = xxemul_amigaos_mount_volume(emulator, volume, directory);
        }
#elif defined(CX_NATIVE_ATARIST)
        status = options->tos_rom ? XXEMUL_STATUS_OK : xxemul_atari_mount(emulator, (char)('A' + slot), directory); /* a TOS ROM knows no host folders */
#else
        (void)emulator;
#endif
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount the folder '%s' as %s. %s", directory, name, xxemul_status_string(status));
            return 0;
        }
    }
    return 1;
}
#endif

guest_machine *guest_open(const guest_options *options, guest_output output, void *context, char *error, size_t error_size)
{
    if (!error) error_size = 0;
    else if (error_size) error[0] = '\0';
    if (!options || !options->path || !options->path[0]) {
        snprintf(error, error_size, "Choose a guest program to run");
        return NULL;
    }

    xx_io_device *file = xx_io_file_open(options->path, "rb");
    if (!file) {
        snprintf(error, error_size, "Cannot open guest program '%s'", options->path);
        return NULL;
    }
    xxemul_image_format format = detect_format(file);
#if defined(CX_NATIVE_FREEBSD)
    if (!format) { /* the linker of some toolchains leaves the ABI byte zero */
        char linker[128];
        uint8_t id[5];
        if (elf_interpreter(options->path, linker, sizeof(linker)) && !strncmp(linker, "/libexec/ld-elf", 15) && xx_io_read_at(file, 0, id, sizeof(id)))
            format = id[4] == 2 ? XXEMUL_IMAGE_ELF64 : XXEMUL_IMAGE_ELF32;
    }
#endif
    xx_io_close(file);
    const char *name = format_name(format);
    if (!name) {
        snprintf(error, error_size, "Unsupported guest image '%s'. Expected %s", options->path, guest_format_names());
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD)
        {
            char linker[128];
            if (elf_interpreter(options->path, linker, sizeof(linker)))
                snprintf(error, error_size, DYNAMIC_REFUSED, options->path, linker[0] ? linker : "a dynamic linker");
        }
#endif
        return NULL;
    }
    if (options->format && strcmp(options->format, name) != 0) {
        snprintf(error, error_size, "Guest image is %s. --format must match the image", name);
        return NULL;
    }

    guest_machine *machine = calloc(1, sizeof(*machine));
    if (!machine) {
        snprintf(error, error_size, "Out of memory");
        return NULL;
    }
#ifdef CX_NATIVE_WIN16
    machine->output = output;
    machine->output_context = context;
    machine->display_enabled = options->enable_display;
#endif
    xxemul_status status;
    machine->emulator = xxemul_create_image_file(format, options->path, &status);
    if (!machine->emulator) {
        const char *reason = xxemul_status_string(status);
#ifdef CX_NATIVE_WIN16
        if (status == XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE)
            reason = "unsupported Win16 NE layout or relocation (including self-loading stubs)";
#endif
        snprintf(error, error_size, "Cannot load '%s' as %s. %s", options->path, name, reason);
        guest_close(machine);
        return NULL;
    }

#ifdef CX_NATIVE_ATARIST
    if (!atari_setup(machine->emulator, options, error, error_size)) {
        guest_close(machine);
        return NULL;
    }
#endif
#ifdef CX_NATIVE_WIN16
    status = xxemul_win16_set_profile(machine->emulator, options->win16_profile);
    if (status != XXEMUL_STATUS_OK) {
        snprintf(error, error_size, "Cannot configure Win16 profile. %s", xxemul_status_string(status));
        guest_close(machine);
        return NULL;
    }
    if (!mount_folders(machine->emulator, options, error, error_size)) {
        guest_close(machine);
        return NULL;
    }
    for (size_t index = 0u; index < options->image_count; ++index) {
        status = xxemul_win16_mount_image(machine->emulator, options->images[index].drive,
                                          options->images[index].path, options->images[index].writable);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount disk image %c: from '%s'. %s", options->images[index].drive,
                     options->images[index].path, xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
#endif
#if defined(CX_NATIVE_WINDOWS) && XXEMUL_ENABLE_WINDOWS
    if (!mount_folders(machine->emulator, options, error, error_size)) {
        guest_close(machine);
        return NULL;
    }
    for (size_t index = 0u; index < options->image_count; ++index) {
        status = xxemul_windows_mount_image(machine->emulator, options->images[index].drive,
                                            options->images[index].path, options->images[index].writable);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount disk image %c: from '%s'. %s", options->images[index].drive,
                     options->images[index].path, xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
#endif

    const char *workdir = options->workdir && options->workdir[0] ? options->workdir : ".";
#ifdef CX_NATIVE_WINDOWS
    if (options->native_dll_count) {
        status = xxemul_set_windows_native_dlls(machine->emulator, options->native_dlls, options->native_dll_count);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot configure guest DLL selection. %s", xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
#endif
#ifdef CX_NATIVE_WINDOWS
    if (options->windows_analysis_configured) {
        status = xxemul_set_windows_analysis_profile(machine->emulator, &options->windows_analysis);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot configure the Windows analysis profile. %s", xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
#endif
#if defined(CX_NATIVE_WINDOWS) && XXEMUL_ENABLE_WINDOWS
    if (options->windows_dep) (void)xxemul_windows_set_dep(machine->emulator, options->windows_dep);
    status = options->windows_version ? xxemul_windows_set_version(machine->emulator, options->windows_version) : XXEMUL_STATUS_OK;
    if (status != XXEMUL_STATUS_OK) {
        snprintf(error, error_size, options->windows_version >= XXEMUL_WINDOWS_VERSION_XP ? "This Windows version does not run programs for this processor" :
                 "Windows 95 and 98 run 32-bit x86 programs only");
        guest_close(machine);
        return NULL;
    }
#endif
    const char *fallback_argv[] = {options->path};
    int argc = options->argc > 0 ? options->argc : 1;
    const char *const *argv = options->argc > 0 ? options->argv : fallback_argv;
#ifdef CX_RETRO_DEBUG_TARGET
    machine->format = format;
    if (format == XXEMUL_IMAGE_PE32 || format == XXEMUL_IMAGE_PE64)
        xxemul_get_current_address(machine->emulator, &machine->image_entry);
#endif
    status = xxemul_set_output_callback(machine->emulator, output, context);
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
    if (status == XXEMUL_STATUS_OK && options->system_root && options->system_root[0]) status = xxemul_linux_set_root(machine->emulator, options->system_root);
#endif
    if (status == XXEMUL_STATUS_OK) {
        status = xxemul_start_process(machine->emulator, format, options->path, workdir, argc, argv);
    }
#if defined(CX_NATIVE_WINDOWS)
#if XXEMUL_ENABLE_WINDOWS
    if (status == XXEMUL_STATUS_OK && options->windows_command_line)
        status = xxemul_windows_set_command_line(machine->emulator, options->windows_command_line);
#endif
    if (status == XXEMUL_STATUS_OK && options->administrator)
        status = xxemul_windows_set_guest_administrator(machine->emulator, 1);
    if (status == XXEMUL_STATUS_OK && options->native_amd64)
        status = xxemul_windows_set_native_amd64(machine->emulator, 1);
    if (status == XXEMUL_STATUS_OK && options->managed_limit)
        status = xxemul_windows_set_managed_limit(machine->emulator, options->managed_limit);
    if (status == XXEMUL_STATUS_OK && (options->registry_file || options->registry_in_memory)) {
        status = xxemul_windows_set_registry_file(machine->emulator, options->registry_file);
        if (status != XXEMUL_STATUS_OK) {
            const char *detail = xxemul_process_error(machine->emulator);
            const char *store = options->registry_file ? options->registry_file : "in memory";
            snprintf(error, error_size, "Cannot configure guest registry (%s). %s%s%s", store,
                     xxemul_status_string(status), detail && detail[0] ? ". " : "", detail ? detail : "");
            guest_close(machine);
            return NULL;
        }
    }
    if (status == XXEMUL_STATUS_OK && options->enable_display)
        status = xxemul_windows_enable_display(machine->emulator);
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS)
    /* COM ports: honour --serial echo, bring extra ports into existence for
       --serial 3,4 / --serial-stdin 3,4 / --serial-error N, and latch a
       startup line-status error so a guest sees it. The Win32 guest reaches
       the data through the serial comm API, the Win16 guest through the USER
       comm API (OpenComm/ReadComm/GetCommError/...), the OS/2 guest through
       DosOpen("COMn") + DosRead/DosWrite and category-1 DosDevIOCtl. */
    if (status == XXEMUL_STATUS_OK) {
        unsigned com_count = 0u, lpt_count = 0u;
        xxemul_get_ports(machine->emulator, &com_count, &lpt_count);
        if (options->serial_ports_min > 0 && (unsigned)options->serial_ports_min > com_count)
            xxemul_set_ports(machine->emulator, (unsigned)options->serial_ports_min, lpt_count);
        xxemul_set_port_echo(machine->emulator, options->echo_serial, 0);
        if (options->serial_error_port > 0)
            xxemul_serial_line_status(machine->emulator, (unsigned)(options->serial_error_port - 1), options->serial_error_mask);
    }
#endif
#if defined(CX_NATIVE_OS2)
    for (size_t index = 0; status == XXEMUL_STATUS_OK && index < options->image_count; ++index) {
        status = xxemul_os2_mount_image(machine->emulator, options->images[index].drive,
                                        options->images[index].path, options->images[index].writable);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount disk image %c: from '%s'. %s", options->images[index].drive,
                     options->images[index].path, xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
    for (size_t index = 0; status == XXEMUL_STATUS_OK && index < options->environment_count; ++index) {
        const char *assignment = options->environment[index];
        const char *equals = strchr(assignment, '=');
        char name[256];
        if (!equals || equals == assignment || (size_t)(equals - assignment) >= sizeof(name)) {
            status = XXEMUL_STATUS_INVALID_ARGUMENT;
        } else {
            size_t length = (size_t)(equals - assignment);
            memcpy(name, assignment, length);
            name[length] = '\0';
            status = xxemul_set_guest_environment(machine->emulator, name, equals + 1);
        }
    }
#endif
#if (defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)) && XXEMUL_ENABLE_ELF
    /* Unix guests have no drive letters: a mounted image drive X is served at
     * the guest path "/mnt/x" (lower-cased). One image is supported. */
    for (size_t index = 0; status == XXEMUL_STATUS_OK && index < options->image_count; ++index) {
        char prefix[16];
        char letter = options->images[index].drive;
        if (letter >= 'A' && letter <= 'Z') letter = (char)(letter - 'A' + 'a');
        snprintf(prefix, sizeof(prefix), "/mnt/%c", letter);
        status = xxemul_linux_mount_image(machine->emulator, prefix,
                                          options->images[index].path, options->images[index].writable);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount disk image at %s from '%s'. %s", prefix,
                     options->images[index].path, xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
#endif
#if defined(CX_NATIVE_MACOS) && XXEMUL_ENABLE_DARWIN
    /* Darwin (Mach-O) is Unix too: image drive X → guest path /mnt/x. */
    for (size_t index = 0; status == XXEMUL_STATUS_OK && index < options->image_count; ++index) {
        char prefix[16];
        char letter = options->images[index].drive;
        if (letter >= 'A' && letter <= 'Z') letter = (char)(letter - 'A' + 'a');
        snprintf(prefix, sizeof(prefix), "/mnt/%c", letter);
        status = xxemul_darwin_mount_image(machine->emulator, prefix,
                                           options->images[index].path, options->images[index].writable);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount disk image at %s from '%s'. %s", prefix,
                     options->images[index].path, xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
#endif
#if defined(CX_HAS_FOLDER_MOUNTS) && !defined(CX_NATIVE_WINDOWS) && !defined(CX_NATIVE_WIN16)
    /* These systems keep the mounts in the process, which exists only now. */
    if (status == XXEMUL_STATUS_OK && !mount_folders(machine->emulator, options, error, error_size)) {
        guest_close(machine);
        return NULL;
    }
#endif
    if (status != XXEMUL_STATUS_OK) {
        const char *detail = xxemul_process_error(machine->emulator);
#if defined(CX_NATIVE_WINDOWS)
        if (status == XXEMUL_STATUS_UNSUPPORTED_IMAGE && xxemul_get_arch(machine->emulator) == XXEMUL_ARCH_IA64) {
            snprintf(error, error_size, "Cannot start guest process. Windows IA-64 imports, DLL startup, TLS callbacks, and managed images are not implemented");
            guest_close(machine);
            return NULL;
        }
#endif
        snprintf(error, error_size, "Cannot start guest process. %s%s%s", xxemul_status_string(status),
                 detail && detail[0] ? ". " : "", detail ? detail : "");
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
        {
            char linker[128];
            if (elf_interpreter(options->path, linker, sizeof(linker)))
                snprintf(error, error_size, DYNAMIC_REFUSED, options->path, linker[0] ? linker : "a dynamic linker");
        }
#endif
        guest_close(machine);
        return NULL;
    }
    return machine;
}

#ifdef CX_RETRO_DEBUG_TARGET
xxemul *guest_debug_target(guest_machine *machine, xxemul_image_format *format, uint64_t *entry)
{
    *format = machine->format;
    *entry = machine->image_entry;
    return machine->emulator;
}
#endif

xxemul *guest_cpu(guest_machine *machine)
{
    return machine ? machine->emulator : NULL;
}

void guest_close(guest_machine *machine)
{
    if (machine) {
        xxemul_destroy(machine->emulator);
        free(machine);
    }
}

#ifdef CX_NATIVE_WIN16
static int win16_console_control(const guest_machine *machine, uint16_t index, xxemul_win16_dialog_control *control)
{
    return xxemul_win16_get_dialog_control(machine->emulator, index, control) && control->visible &&
           control->x >= 0 && control->y >= 0 && control->width > 0 && control->height > 0;
}

static void win16_console_resource_dialog(const guest_machine *machine, const xxemul_win16_resource_dialog *dialog)
{
    if (!machine->output) return;
    char line[320];
    snprintf(line, sizeof(line), "\r\n[%s]\r\nWin16 resource dialog %u\r\n", dialog->caption,
             (unsigned)dialog->resource_id);
    machine->output(machine->output_context, 1, line, strlen(line));
    for (uint16_t i = 0; i < dialog->control_count; ++i) {
        xxemul_win16_dialog_control control;
        if (!win16_console_control(machine, i, &control)) continue;
        if (control.class_atom == 0x80u)
            snprintf(line, sizeof(line), "[%u] %s%s\r\n", (unsigned)control.id, control.text,
                     control.enabled ? "" : " (disabled)");
        else if (control.class_atom == 0x81u)
            snprintf(line, sizeof(line), "[%u] Edit field\r\n", (unsigned)control.id);
        else if (control.class_atom == 0x82u && *control.text)
            snprintf(line, sizeof(line), "%s\r\n", control.text);
        else
            continue;
        machine->output(machine->output_context, 1, line, strlen(line));
    }
}

static int win16_resource_dialog_key(guest_machine *machine, uint8_t ascii)
{
    xxemul_win16_resource_dialog dialog;
    if (!xxemul_win16_get_resource_dialog(machine->emulator, &dialog)) return 0;
    if (ascii != '\r' && ascii != '\n' && ascii != 27u) return 1;

    uint16_t choice = 0;
    unsigned matches = 0;
    for (uint16_t i = 0; i < dialog.control_count; ++i) {
        xxemul_win16_dialog_control control;
        if (win16_console_control(machine, i, &control) && control.class_atom == 0x80u &&
            control.enabled && (ascii != 27u || control.id == 2u)) {
            choice = control.id;
            ++matches;
        }
    }
    /* No resource default is guessed. Enter needs one button, Escape one IDCANCEL. */
    return matches != 1 || guest_win16_dialog_click(machine, choice) == XXEMUL_STATUS_OK;
}
#endif

guest_result guest_run(guest_machine *machine, size_t instructions, uint64_t *executed)
{
    xxemul_status status = xxemul_run(machine->emulator, instructions, executed);
#ifdef CX_NATIVE_WIN16
    if (!machine->display_enabled) {
        xxemul_win16_dialog dialog;
        int visible_window = xxemul_win16_get_window(machine->emulator, &dialog);
        if (visible_window && !machine->window_reported)
            win16_console_dialog(&dialog, machine->output, machine->output_context);
        machine->window_reported = visible_window;
        int message_box = status == XXEMUL_STATUS_INPUT_REQUIRED && xxemul_win16_get_dialog(machine->emulator, &dialog);
        if (message_box && !machine->dialog_reported) {
            /* Mark the modal box with the same token the Win32 backend uses, so a
             * headless harness sees a GUI program really showed its MessageBox. */
            if (machine->output) machine->output(machine->output_context, 1, "[MessageBox]\r\n", 14u);
            win16_console_dialog(&dialog, machine->output, machine->output_context);
            machine->dialog_reported = 1;
        }
        xxemul_win16_resource_dialog resource;
        unsigned reported = 0;
        if (status == XXEMUL_STATUS_INPUT_REQUIRED && !message_box &&
            xxemul_win16_get_resource_dialog(machine->emulator, &resource)) {
            reported = 1u + resource.resource_id;
            if (reported != machine->reported_resource) win16_console_resource_dialog(machine, &resource);
        }
        machine->reported_resource = reported;
        if (reported != machine->answered_resource) machine->answered_resource = 0;
    }
#endif
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
    if (status == XXEMUL_STATUS_HALTED) {
        xxemul_status next_status;
        xxemul *next = xxemul_create_exec_successor(machine->emulator, &next_status);
        if (next) {
            if (machine->exec_transitions == 8) {
                xxemul_destroy(next);
                snprintf(machine->error, sizeof(machine->error), "Guest exceeded eight exec transitions");
                return GUEST_FAILED;
            }
            xxemul_destroy(machine->emulator);
            machine->emulator = next;
            ++machine->exec_transitions;
            return GUEST_RUNNING;
        }
        if (next_status != XXEMUL_STATUS_INVALID_ARGUMENT) status = next_status;
    }
#endif
    switch (status) {
    case XXEMUL_STATUS_OK:
    case XXEMUL_STATUS_LIMIT_REACHED: return GUEST_RUNNING;
    case XXEMUL_STATUS_HALTED: return GUEST_EXITED;
#if !defined(CX_NATIVE_ANDROID)
    case XXEMUL_STATUS_INPUT_REQUIRED: return GUEST_WAITING;
#endif
    default: {
        uint64_t address = 0;
        char instruction[160] = {0};
        const char *detail = xxemul_process_error(machine->emulator);
        xxemul_get_current_address(machine->emulator, &address);
#ifdef CX_NATIVE_WINDOWS
        const char *symbol = xxemul_symbol_qualified_name(machine->emulator, address);
        if (symbol && symbol[0]) snprintf(instruction, sizeof(instruction), "%s", symbol);
        else
#endif
            xxemul_format_current(machine->emulator, instruction, sizeof(instruction));
        snprintf(machine->error, sizeof(machine->error), "%s at 0x%" PRIx64 "%s%s%s%s%s", xxemul_status_string(status), address,
                 instruction[0] ? " (" : "", instruction, instruction[0] ? ")" : "", detail && detail[0] ? ". " : "", detail ? detail : "");
        return GUEST_FAILED;
    }
    }
}

int guest_exit_code(const guest_machine *machine)
{
    return xxemul_process_exit_code(machine->emulator);
}

const char *guest_error(const guest_machine *machine)
{
    return machine->error;
}

#ifdef CX_NATIVE_ATARIST
/* Press and release the key of a US keyboard that types the character. */
static xxemul_status atari_type(xxemul *emulator, uint8_t ascii, uint8_t scan_code)
{
    static const char plain[] = "1234567890\r\033\b\t -=[]\\\1;'`,./", shifted[] = "!@#$%^&*()\1\1\1\1\1_+{}|\1:\"~<>?";
    xxemul_input_event event = {.type = XXEMUL_INPUT_KEY, .modifiers = XXEMUL_MOD_NUM_LOCK};
    const char *found;
    int shift = 0;
    if (ascii >= 'a' && ascii <= 'z') event.key = (uint16_t)(4 + ascii - 'a');
    else if (ascii >= 'A' && ascii <= 'Z') event.key = (uint16_t)(4 + ascii - 'A'), shift = 1;
    else if (ascii == 127) event.key = 0x4c;
    else if (ascii && ascii != 1 && (found = strchr(plain, ascii)) != NULL) event.key = (uint16_t)(0x1e + (found - plain));
    else if (ascii && ascii != 1 && (found = strchr(shifted, ascii)) != NULL) event.key = (uint16_t)(0x1e + (found - shifted)), shift = 1;
    else if (scan_code >= 0x3b && scan_code <= 0x44) event.key = (uint16_t)(0x3a + scan_code - 0x3b);
    else event.key = scan_code == 0x48 ? 0x52 : scan_code == 0x50 ? 0x51 : scan_code == 0x4b ? 0x50 : scan_code == 0x4d ? 0x4f : 0;
    if (!event.key) return XXEMUL_STATUS_OK;
    for (int step = shift ? 0 : 1; step < (shift ? 4 : 3); ++step) {
        xxemul_input_event key = event;
        if (step == 0 || step == 3) key.key = 0xe1;
        key.pressed = step < 2;
        xxemul_status status = xxemul_atari_device_input(emulator, &key);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}
#endif

int guest_key(guest_machine *machine, uint8_t ascii, uint8_t scan_code)
{
    (void)scan_code;
#ifdef CX_NATIVE_ATARIST
    if (machine->display || (!ascii && !scan_code)) return 1;
    if (!xxemul_console_program(machine->emulator)) return atari_type(machine->emulator, ascii, scan_code) == XXEMUL_STATUS_OK;
    return xxemul_console_push_key(machine->emulator, ascii, scan_code) == XXEMUL_STATUS_OK;
#else
#if defined(CX_NATIVE_OS2)
    return (!ascii && !scan_code) || xxemul_os2_push_key_event(machine->emulator, ascii, scan_code) == XXEMUL_STATUS_OK;
#elif defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS)
    return (!ascii && !scan_code) || xxemul_console_push_key(machine->emulator, ascii, scan_code) == XXEMUL_STATUS_OK;
#elif defined(CX_NATIVE_WIN16)
    if (!ascii) return 1;
    xxemul_win16_dialog dialog;
    if (!xxemul_win16_get_dialog(machine->emulator, &dialog)) return win16_resource_dialog_key(machine, ascii);
    uint16_t button = win16_dialog_key(&dialog, ascii);
    if (!button) return 1;
    if (xxemul_win16_respond_dialog(machine->emulator, button) != XXEMUL_STATUS_OK) return 0;
    machine->dialog_reported = 0;
    return 1;
#else
    (void)machine;
    (void)ascii;
    return 1;
#endif
#endif
}

#ifdef CX_NATIVE_WIN16
/* Batch runs have nobody to answer a dialog, so the run would stop there. The
 * front end asks for this only after the input has ended: a script, piped keys
 * and a person at the terminal all answer for themselves. */
int guest_answer_default(guest_machine *machine)
{
    xxemul_win16_dialog dialog;
    xxemul_win16_resource_dialog resource;
    if (machine->display_enabled) return 0;
    if (xxemul_win16_get_dialog(machine->emulator, &dialog)) {
        if (xxemul_win16_respond_dialog(machine->emulator, dialog.default_button) != XXEMUL_STATUS_OK) return 0;
        machine->dialog_reported = 0;
        return 1;
    }
    /* IDOK, and only once, so that a dialog that ignores it cannot spin. */
    if (!xxemul_win16_get_resource_dialog(machine->emulator, &resource) ||
        machine->answered_resource == 1u + resource.resource_id ||
        xxemul_win16_dialog_click(machine->emulator, 1u) != XXEMUL_STATUS_OK) return 0;
    machine->answered_resource = 1u + resource.resource_id;
    return 1;
}

int guest_win16_dialog(const guest_machine *machine, xxemul_win16_dialog *dialog)
{
    return xxemul_win16_get_dialog(machine->emulator, dialog);
}

int guest_win16_resource_dialog(const guest_machine *machine, xxemul_win16_resource_dialog *dialog)
{
    return xxemul_win16_get_resource_dialog(machine->emulator, dialog);
}

int guest_win16_dialog_control(const guest_machine *machine, uint16_t index, xxemul_win16_dialog_control *control)
{
    return xxemul_win16_get_dialog_control(machine->emulator, index, control);
}

xxemul_status guest_win16_dialog_click(guest_machine *machine, uint16_t id)
{
    xxemul_status status = xxemul_win16_dialog_click(machine->emulator, id);
    if (status == XXEMUL_STATUS_OK) machine->reported_resource = 0;
    return status;
}

xxemul_status guest_win16_dialog_click_at(guest_machine *machine, uint16_t index, uint16_t x, uint16_t y)
{
    xxemul_status status = xxemul_win16_dialog_click_at(machine->emulator, index, x, y);
    if (status == XXEMUL_STATUS_OK) machine->reported_resource = 0;
    return status;
}

int guest_win16_dialog_check_state(const guest_machine *machine, uint16_t id, uint16_t *state)
{
    return xxemul_win16_dialog_check_state(machine->emulator, id, state);
}

const char *guest_win16_dialog_list_item(const guest_machine *machine, uint16_t id, uint16_t row, int *selected)
{
    return xxemul_win16_dialog_list_item(machine->emulator, id, row, selected);
}

xxemul_status guest_win16_dialog_set_text(guest_machine *machine, uint16_t id, const char *text)
{
    return xxemul_win16_dialog_set_text(machine->emulator, id, text);
}

xxemul_status guest_win16_dialog_select(guest_machine *machine, uint16_t id, const char *text)
{
    return xxemul_win16_dialog_select(machine->emulator, id, text);
}
#endif

#ifdef CX_NATIVE_WIN16
xxemul_status guest_win16_set_interactive(guest_machine *machine, int sound)
{
    xxemul_status status = xxemul_win16_set_real_time(machine->emulator, 1);
    return status == XXEMUL_STATUS_OK ? xxemul_audio_enable(machine->emulator, sound != 0) : status;
}
#endif

#if defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_ATARIST)
size_t guest_audio_read(guest_machine *machine, int16_t *samples, size_t frames)
{
    return xxemul_audio_read(machine->emulator, samples, frames);
}

void guest_audio_discard(guest_machine *machine)
{
    if (machine) xxemul_audio_discard(machine->emulator);
}

void guest_audio_idle(guest_machine *machine, size_t instructions)
{
    (void)machine; /* the sound follows the guest's clock */
    (void)instructions;
}
#endif

uint32_t guest_device_caps(const guest_machine *machine)
{
    (void)machine;
#if defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16)
    return XXEMUL_DEVICE_VIDEO | XXEMUL_DEVICE_KEYBOARD | XXEMUL_DEVICE_MOUSE_ABSOLUTE;
#elif defined(CX_NATIVE_ATARIST)
    return XXEMUL_DEVICE_VIDEO | XXEMUL_DEVICE_KEYBOARD | XXEMUL_DEVICE_MOUSE_RELATIVE;
#elif defined(CX_NATIVE_ANDROID)
    return 0;
#else
    return XXEMUL_DEVICE_VIDEO | XXEMUL_DEVICE_KEYBOARD;
#endif
}

xxemul_status guest_device_input(guest_machine *machine, const xxemul_input_event *event)
{
#if defined(CX_NATIVE_WINDOWS)
    return xxemul_windows_device_input(machine->emulator, event);
#elif defined(CX_NATIVE_WIN16)
    return win16_display_input(&machine->display, machine->emulator, event);
#elif defined(CX_NATIVE_ATARIST)
    machine->display = 1;
    return xxemul_atari_device_input(machine->emulator, event);
#else
    (void)machine;
    (void)event;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
}

xxemul_status guest_publish_video(guest_machine *machine, xxemul_devices *devices)
{
#if defined(CX_NATIVE_WINDOWS)
    return xxemul_windows_publish_video(machine->emulator, devices);
#elif defined(CX_NATIVE_WIN16)
    return win16_display_publish(&machine->display, machine->emulator, devices);
#elif defined(CX_NATIVE_OS2)
    return xxemul_os2_publish_video(machine->emulator, devices);
#elif defined(CX_NATIVE_ATARIST)
    machine->display = 1;
    return xxemul_atari_publish_video(machine->emulator, devices);
#else
    (void)machine;
    (void)devices;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
}

#ifdef CX_NATIVE_ATARIST
uint64_t guest_time_us(const guest_machine *machine)
{
    const uint64_t clock = xxemul_atari_clock(machine->emulator);
    return 1u + clock / XXEMUL_ATARI_CLOCK_HZ * 1000000u + clock % XXEMUL_ATARI_CLOCK_HZ * 1000000u / XXEMUL_ATARI_CLOCK_HZ;
}

int guest_set_speed(guest_machine *machine, size_t instructions_per_ms)
{
    /* The 68000 at 8 MHz does about a thousand instructions in a millisecond. */
    const unsigned times = instructions_per_ms < 2000u ? 1u : instructions_per_ms < 4000u ? 2u : instructions_per_ms < 8000u ? 4u : 8u;
    return xxemul_atari_set_speed(machine->emulator, times) == XXEMUL_STATUS_OK;
}

int guest_insert_disk(guest_machine *machine, unsigned drive, const char *path)
{
    return xxemul_atari_insert_disk(machine->emulator, drive, path, 1) == XXEMUL_STATUS_OK;
}
#endif

#ifdef CX_NATIVE_WINDOWS
xxemul_status guest_windows_analysis_profile(guest_machine *guest, xxemul_windows_analysis_profile *profile)
{
    return xxemul_get_windows_analysis_profile(guest->emulator, profile);
}

xxemul_status guest_windows_ui_snapshot(guest_machine *guest, xxemul_windows_gui_object *objects,
                                        size_t capacity, size_t *count)
{
    return xxemul_windows_gui_snapshot(guest->emulator, objects, capacity, count);
}

xxemul_status guest_windows_ui_input(guest_machine *guest, const char *uuid, const xxemul_input_event *event)
{
    return xxemul_windows_gui_input(guest->emulator, uuid, event);
}

xxemul_status guest_windows_drop_files(guest_machine *guest, int32_t x, int32_t y,
                                       const char *const *paths, size_t count)
{
    return xxemul_windows_drop_files(guest->emulator, x, y, paths, count);
}

xxemul_status guest_windows_ui_type_text(guest_machine *guest, const char *uuid, const char *text)
{
    const xx_codepage *utf8 = xx_codepage_by_number(65001u);
    const unsigned char *bytes = (const unsigned char *)text;
    const size_t length = text ? strlen(text) : 0u;
    if (!length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (size_t offset = 0u; offset < length;) {
        size_t used;
        uint32_t codepoint;
        if (xx_codepage_decode(utf8, bytes + offset, length - offset, &used, &codepoint) != XX_CODEPAGE_OK)
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        offset += used;
    }
    for (size_t offset = 0u; offset < length;) {
        size_t used;
        xxemul_input_event event = {.type = XXEMUL_INPUT_TEXT};
        if (xx_codepage_decode(utf8, bytes + offset, length - offset, &used, &event.codepoint) != XX_CODEPAGE_OK)
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (event.codepoint == '\b') { /* Backspace is a key: it lets a caller replace the text that is there. */
            event = (xxemul_input_event){.type = XXEMUL_INPUT_KEY, .key = 0x2au, .pressed = 1};
            const xxemul_status pressed = guest_windows_ui_input(guest, uuid, &event);
            if (pressed != XXEMUL_STATUS_OK) return pressed;
            event.pressed = 0;
        }
        xxemul_status status = guest_windows_ui_input(guest, uuid, &event);
        if (status != XXEMUL_STATUS_OK) return status;
        offset += used;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status guest_windows_ui_activate(guest_machine *guest, const char *uuid)
{
    return xxemul_windows_gui_activate(guest->emulator, uuid);
}

xxemul_status guest_windows_ui_request_close(guest_machine *guest, const char *uuid)
{
    return xxemul_windows_gui_request_close(guest->emulator, uuid);
}

xxemul_status guest_windows_ui_set_check_state(guest_machine *guest, const char *uuid, unsigned state)
{
    return xxemul_windows_gui_set_check_state(guest->emulator, uuid, state);
}

xxemul_status guest_windows_export_registry(guest_machine *guest, const char *guest_directory)
{
    return xxemul_windows_export_registry(guest->emulator, guest_directory);
}

xxemul_status guest_windows_scratch_enable(guest_machine *guest, const xxemul_windows_scratch_config *config)
{
    return xxemul_windows_scratch_enable(guest->emulator, config);
}

xxemul_status guest_windows_scratch_visit(guest_machine *guest, xxemul_windows_scratch_visitor visitor, void *user)
{
    return xxemul_windows_scratch_visit(guest->emulator, visitor, user);
}

xxemul_status guest_windows_scratch_list(guest_machine *guest, const char *guest_directory,
                                         xxemul_windows_scratch_file_visitor visitor, void *user)
{
    return xxemul_windows_scratch_list(guest->emulator, guest_directory, visitor, user);
}

xxemul_status guest_windows_registry_visit(guest_machine *guest, xxemul_windows_registry_visitor visitor, void *user)
{
    return xxemul_windows_registry_visit(guest->emulator, visitor, user);
}

xxemul_status guest_windows_scratch_validate_host_path(guest_machine *guest, const char *path)
{
    return xxemul_windows_scratch_validate_host_path(guest->emulator, path);
}

xxemul_status guest_windows_scratch_require_fresh(guest_machine *guest, const char *guest_directory)
{
    return xxemul_windows_scratch_require_fresh(guest->emulator, guest_directory);
}

xxemul_status guest_windows_scratch_commit(guest_machine *guest, const char *destination)
{
    return xxemul_windows_scratch_commit(guest->emulator, destination);
}
#endif

/* ---- machine save-state ----------------------------------------------------
 * Every guest of this file runs on an OS personality, whose process state lives
 * in a host object graph. The core serializes the Linux/FreeBSD process; for the
 * others (Windows, Win16, OS/2, Darwin, AmigaOS, Atari ST) it reports
 * XXEMUL_STATUS_UNSUPPORTED_IMAGE with a diagnostic and changes nothing. */

xxemul_status guest_save_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    return xxemul_save_state_ex(machine->emulator, path, NULL, 0u, error, error_size);
}

xxemul_status guest_load_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    xxemul_status status = xxemul_load_state_ex(machine->emulator, path, NULL, NULL, error, error_size);
    if (status == XXEMUL_STATUS_OK) machine->error[0] = '\0';
    return status;
}
