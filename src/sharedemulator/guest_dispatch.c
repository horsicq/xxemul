/* SPDX-License-Identifier: MIT */
/* Universal backend dispatcher: owns the global guest_* symbols, detects the
 * image format of the chosen program, selects one linked backend, and routes
 * every guest_* call through that backend's guest_backend table.
 *
 * Compiled only for the universal CXEmulator (CX_RETRO_UNIVERSAL), without
 * GUEST_SYMBOL_PREFIX, so the guest_* names below are the real globals the
 * shared front end calls. Each available backend is advertised by a
 * CX_UNIVERSAL_HAS_<PREFIX> define set by the build. */

#include "guest_backend.h"
#include "guest_machine.h"
#include "guest_mounts.h"
#include <xxemul/xxemul_file.h>
#ifdef CX_UNIVERSAL_HAS_CPM
#include "com_kind.h"
#endif
#if defined(CX_UNIVERSAL_HAS_NETBSD) || defined(CX_UNIVERSAL_HAS_OPENBSD)
#include <xxemul/xxemul_elf.h>
#endif

#ifdef CX_UNIVERSAL_HAS_ATARI
#include <xxemul/xxemul_atarist.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- registered backends -------------------------------------------------- */

#define CX_DECL_BACKEND(prefix) extern const guest_backend *prefix##_backend(void);
#ifdef CX_UNIVERSAL_HAS_DOS
CX_DECL_BACKEND(dos)
#endif
#ifdef CX_UNIVERSAL_HAS_WIN32
CX_DECL_BACKEND(win32)
#endif
#ifdef CX_UNIVERSAL_HAS_WIN16
CX_DECL_BACKEND(win16)
#endif
#ifdef CX_UNIVERSAL_HAS_CPM
CX_DECL_BACKEND(cpm)
#endif
#ifdef CX_UNIVERSAL_HAS_LINUX
CX_DECL_BACKEND(linux)
#endif
#ifdef CX_UNIVERSAL_HAS_FREEBSD
CX_DECL_BACKEND(freebsd)
#endif
#ifdef CX_UNIVERSAL_HAS_NETBSD
CX_DECL_BACKEND(netbsd)
#endif
#ifdef CX_UNIVERSAL_HAS_OPENBSD
CX_DECL_BACKEND(openbsd)
#endif
#ifdef CX_UNIVERSAL_HAS_OS2
CX_DECL_BACKEND(os2)
#endif
#ifdef CX_UNIVERSAL_HAS_MACOS
CX_DECL_BACKEND(macos)
#endif
#ifdef CX_UNIVERSAL_HAS_AMIGA
CX_DECL_BACKEND(amiga)
#endif
#ifdef CX_UNIVERSAL_HAS_ATARI
CX_DECL_BACKEND(atari)
#endif

static const guest_backend *const *cx_universal_backends(size_t *count)
{
    static const guest_backend *list[16];
    static size_t n = 0u;
    static int built = 0;
    if (!built) {
#ifdef CX_UNIVERSAL_HAS_DOS
        list[n++] = dos_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_WIN32
        list[n++] = win32_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_WIN16
        list[n++] = win16_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_CPM
        list[n++] = cpm_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_LINUX
        list[n++] = linux_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_FREEBSD
        list[n++] = freebsd_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_NETBSD
        list[n++] = netbsd_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_OPENBSD
        list[n++] = openbsd_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_OS2
        list[n++] = os2_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_MACOS
        list[n++] = macos_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_AMIGA
        list[n++] = amiga_backend();
#endif
#ifdef CX_UNIVERSAL_HAS_ATARI
        list[n++] = atari_backend();
#endif
        built = 1;
    }
    if (count) *count = n;
    return list;
}

/* ---- image-format sniffing ------------------------------------------------ */

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Some toolchains leave the ABI byte of a FreeBSD program zero; the name of its
 * dynamic linker still tells it from a Linux one. */
static int freebsd_linker(FILE *f, const uint8_t *head)
{
    static const char name[] = "/libexec/ld-elf";
    const int wide = head[4] == 2;
    const uint32_t table = rd_u32(head + (wide ? 0x20 : 0x1c));
    const uint32_t size = head[wide ? 0x36 : 0x2a] | (uint32_t)head[wide ? 0x37 : 0x2b] << 8;
    const uint32_t count = head[wide ? 0x38 : 0x2c] | (uint32_t)head[wide ? 0x39 : 0x2d] << 8;
    uint32_t i;
    for (i = 0; i < count && i < 128u; ++i) {
        uint8_t entry[32];
        char text[sizeof(name)];
        if (fseek(f, (long)(table + i * size), SEEK_SET) != 0 || fread(entry, 1, sizeof(entry), f) != sizeof(entry)) return 0;
        if (rd_u32(entry) != 3u) continue; /* PT_INTERP */
        return fseek(f, (long)rd_u32(entry + (wide ? 8 : 4)), SEEK_SET) == 0 &&
               fread(text, 1, sizeof(text) - 1u, f) == sizeof(text) - 1u && !memcmp(text, name, sizeof(text) - 1u);
    }
    return 0;
}

/* A NetBSD or OpenBSD program: a note or the name of its dynamic linker tells it. */
static const char *bsd_program(FILE *f)
{
    const char *kind = NULL;
#if defined(CX_UNIVERSAL_HAS_NETBSD) || defined(CX_UNIVERSAL_HAS_OPENBSD)
    uint8_t *head = malloc(65536u);
    if (head && fseek(f, 0, SEEK_SET) == 0) {
        const size_t size = fread(head, 1, 65536u, f);
        kind = xxemul_elf_netbsd(head, size) ? "elf-netbsd" : xxemul_elf_openbsd(head, size) ? "elf-openbsd" : NULL;
    }
    free(head);
#else
    (void)f;
#endif
    return kind;
}

/* An Atari ST program, floppy disk or TOS ROM. Any FAT floppy image looks like a
 * disk of an ST, so a raw one needs the name of one. */
static int atari_image(FILE *f, const uint8_t *head, const char *path)
{
#ifdef CX_UNIVERSAL_HAS_ATARI
    const char *dot = strrchr(path, '.');
    const int raw = dot && (dot[1] | 32) == 's' && (dot[2] | 32) == 't' && !dot[3];
    const int branch = head[0] == 0x60; /* a program's magic number is a branch too */
    uint8_t *image;
    long size;
    int kind = XXEMUL_ATARI_UNKNOWN;
    if (!raw && !branch && !(head[0] == 0x0e && head[1] == 0x0f)) return 0;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) <= 0 || size > 4 * 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) return 0;
    image = malloc((size_t)size);
    if (image && fread(image, 1, (size_t)size, f) == (size_t)size) kind = xxemul_atari_image_kind(image, (size_t)size);
    free(image);
    return kind != XXEMUL_ATARI_UNKNOWN && (raw || !branch || kind != XXEMUL_ATARI_DISK);
#else
    (void)f, (void)head, (void)path;
    return 0;
#endif
}

/* A .COM file is raw code of DOS or CP/M: the code itself tells which. */
static const char *com_program(FILE *f)
{
    const char *kind = "com";
#ifdef CX_UNIVERSAL_HAS_CPM
    uint8_t *image = malloc(65536u);
    if (image && fseek(f, 0, SEEK_SET) == 0 && com_is_cpm(image, fread(image, 1, 65536u, f))) kind = "cpm";
    free(image);
#else
    (void)f;
#endif
    return kind;
}

/* Returns a static format-name string, or NULL when unrecognised. */
static const char *sniff_format(const char *path)
{
    FILE *f = xxemul_fopen_utf8(path, "rb");
    if (!f) return NULL;
    uint8_t head[64];
    size_t got = fread(head, 1, sizeof(head), f);
    const char *result = NULL;

    if (got >= 2 && head[0] == 'M' && head[1] == 'Z') {
        result = "mz";
        if (got >= 0x40) {
            uint32_t off = rd_u32(head + 0x3c);
            if (off >= 4u) {
                uint8_t sig[0x78];
                if (fseek(f, (long)off, SEEK_SET) == 0) {
                    size_t sg = fread(sig, 1, sizeof(sig), f);
                    if (sg >= 2 && sig[0] == 'N' && sig[1] == 'E') result = "ne";
                    else if (sg >= 2 && sig[0] == 'L' && (sig[1] == 'X' || sig[1] == 'E'))
                        /* An OS/2 program always imports its system calls; one without any
                         * import module is run by the DOS extender in its stub. */
                        result = sg == sizeof(sig) && rd_u32(sig + 0x74) == 0u ? "mz" : "lx";
                    else if (sg >= 26 && !memcmp(sig, "PE\0\0", 4) && sig[24] == 0x0b)
                        result = (sig[25] == 2) ? "pe64" : "pe32";
                }
            }
        }
    } else if (got >= 8 && !memcmp(head, "\177ELF", 4)) {
        /* EI_OSABI 9 (ELFOSABI_FREEBSD) or FreeBSD's dynamic linker routes to the
         * FreeBSD backend, a NetBSD or OpenBSD note or linker to that one; everything
         * else is treated as Linux ELF. */
        if ((head[4] == 1 || head[4] == 2) && (head[7] == 9 || (got == sizeof(head) && head[7] == 0 && freebsd_linker(f, head)))) result = "elf-freebsd";
        else if ((result = bsd_program(f)) == NULL) result = (head[4] == 2) ? "elf64" : "elf32";
    } else if (got >= 8 && !memcmp(head, "dex\n", 4)) {
        result = "dex";
    } else if (got >= 4 && (!memcmp(head, "\xcf\xfa\xed\xfe", 4) ||
                            !memcmp(head, "\xca\xfe\xba\xbe", 4) ||
                            !memcmp(head, "\xbe\xba\xfe\xca", 4) ||
                            !memcmp(head, "\xca\xfe\xba\xbf", 4) ||
                            !memcmp(head, "\xbf\xba\xfe\xca", 4))) {
        result = "macho64";
    } else if (got >= 4 && !memcmp(head, "\0\0\x03\xf3", 4)) {
        result = "hunk";
    } else if (got >= 28 && atari_image(f, head, path)) {
        result = "atari";
    } else {
        /* Raw code: fall back on the extension (COM is DOS/CP-M). */
        const char *dot = strrchr(path, '.');
        if (dot && (dot[1] == 'c' || dot[1] == 'C') && (dot[2] == 'o' || dot[2] == 'O') &&
            (dot[3] == 'm' || dot[3] == 'M') && dot[4] == '\0')
            result = com_program(f);
    }
    fclose(f);
    return result;
}

static const guest_backend *find_backend(const char *format)
{
    if (!format) return NULL;
    size_t n = 0u;
    const guest_backend *const *v = cx_universal_backends(&n);
    for (size_t i = 0u; i < n; ++i) {
        for (const char *const *fmt = v[i]->formats; fmt && *fmt; ++fmt) {
            if (strcmp(*fmt, format) == 0) return v[i];
        }
    }
    return NULL;
}

guest_mount_style guest_program_mount_style(const guest_options *options)
{
    const char *format = options->format && options->format[0] ? options->format
                       : options->path && options->path[0]     ? sniff_format(options->path) : NULL;
    if (!format) return GUEST_MOUNTS_ANY;
    if (!strcmp(format, "cpm") || !strcmp(format, "8080") || !strcmp(format, "z80")) return GUEST_MOUNTS_CPM;
    if (!strncmp(format, "elf", 3) || !strncmp(format, "macho", 5)) return GUEST_MOUNTS_UNIX;
    if (!strcmp(format, "hunk")) return GUEST_MOUNTS_AMIGA;
    if (!strcmp(format, "atari")) return GUEST_MOUNTS_ATARI;
    return GUEST_MOUNTS_DRIVES;
}

/* ---- the dispatching guest_machine --------------------------------------- */

struct guest_machine {
    const guest_backend *vt;
    void *backend; /* the chosen backend's own guest_machine*, kept opaque */
};

const char *guest_format_names(void)
{
    static char buffer[256];
    static int built = 0;
    if (!built) {
        size_t n = 0u;
        const guest_backend *const *v = cx_universal_backends(&n);
        buffer[0] = '\0';
        for (size_t i = 0u; i < n; ++i) {
            for (const char *const *fmt = v[i]->formats; fmt && *fmt; ++fmt) {
                if (buffer[0]) strncat(buffer, ", ", sizeof(buffer) - strlen(buffer) - 1);
                strncat(buffer, *fmt, sizeof(buffer) - strlen(buffer) - 1);
            }
        }
        built = 1;
    }
    return buffer;
}

guest_machine *guest_open(const guest_options *options, guest_output output,
                          void *context, char *error, size_t error_size)
{
    if (!error) error_size = 0;
    else if (error_size) error[0] = '\0';
    if (!options || !options->path || !options->path[0]) {
        snprintf(error, error_size, "Choose a guest program to run");
        return NULL;
    }

    const char *format = (options->format && options->format[0]) ? options->format
                                                                 : sniff_format(options->path);
    const guest_backend *vt = find_backend(format);
    if (!vt) {
        snprintf(error, error_size,
                 "Unsupported guest image '%s'. Known formats: %s",
                 options->path, guest_format_names());
        return NULL;
    }

    void *backend = vt->open(options, output, context, error, error_size);
    if (!backend) return NULL;

    guest_machine *machine = (guest_machine *)calloc(1, sizeof(*machine));
    if (!machine) {
        vt->close((guest_machine *)backend);
        snprintf(error, error_size, "Out of memory");
        return NULL;
    }
    machine->vt = vt;
    machine->backend = backend;
    return machine;
}

int guest_raw_line_feed(const guest_machine *machine)
{
    return !strcmp(machine->vt->name, "dos") || !strcmp(machine->vt->name, "cpm");
}

int guest_windows_stdin(const guest_machine *machine)
{
    return !strcmp(machine->vt->name, "win32");
}

guest_pace_kind guest_pace(const guest_machine *machine)
{
    const char *name = machine->vt->name;
    if (!strcmp(name, "dos") || !strcmp(name, "atari")) return GUEST_PACE_SHORT; /* sound or a clock of its own */
    return !strcmp(name, "win32") || !strcmp(name, "win16") ? GUEST_PACE_WINDOWS : GUEST_PACE_FULL;
}

int guest_has_sound(const guest_machine *machine)
{
    return machine->vt->audio_read != NULL;
}

void guest_close(guest_machine *machine)
{
    if (!machine) return;
    machine->vt->close((guest_machine *)machine->backend);
    free(machine);
}

guest_result guest_run(guest_machine *machine, size_t instructions, uint64_t *executed)
{
    return machine->vt->run((guest_machine *)machine->backend, instructions, executed);
}

int guest_exit_code(const guest_machine *machine)
{
    return machine->vt->exit_code((const guest_machine *)machine->backend);
}

const char *guest_error(const guest_machine *machine)
{
    return machine->vt->error((const guest_machine *)machine->backend);
}

int guest_key(guest_machine *machine, uint8_t ascii, uint8_t scan_code)
{
    return machine->vt->key((guest_machine *)machine->backend, ascii, scan_code);
}

int guest_answer_default(guest_machine *machine)
{
    return machine->vt->answer_default && machine->vt->answer_default((guest_machine *)machine->backend);
}

xxemul *guest_cpu(guest_machine *machine)
{
    if (!machine->vt->cpu) return NULL;
    return machine->vt->cpu((guest_machine *)machine->backend);
}

xxemul_status guest_windows_drop_files(guest_machine *machine, int32_t x, int32_t y,
                                      const char *const *paths, size_t count)
{
    /* Only a loaded Windows (PE) backend has a drop target; others report
     * UNSUPPORTED through xxemul_windows_drop_files. */
    xxemul *cpu = machine->vt->cpu ? machine->vt->cpu((guest_machine *)machine->backend) : NULL;
    if (!cpu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return xxemul_windows_drop_files(cpu, x, y, paths, count);
}

xxemul *guest_debug_target(guest_machine *machine, xxemul_image_format *format, uint64_t *entry)
{
    if (!machine->vt->debug_target) return NULL;
    return machine->vt->debug_target((guest_machine *)machine->backend, format, entry);
}

/* ---- display / input / audio (TUI + GUI) ---------------------------------- */

xxemul_status guest_publish_video(guest_machine *machine, xxemul_devices *devices)
{
    if (!machine->vt->publish_video) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* text output only */
    return machine->vt->publish_video((guest_machine *)machine->backend, devices);
}

uint32_t guest_device_caps(const guest_machine *machine)
{
    if (!machine->vt->device_caps) return XXEMUL_DEVICE_VIDEO | XXEMUL_DEVICE_KEYBOARD; /* a terminal: guest_takes_characters */
    return machine->vt->device_caps((const guest_machine *)machine->backend);
}

xxemul_status guest_device_input(guest_machine *machine, const xxemul_input_event *event)
{
    if (!machine->vt->device_input) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return machine->vt->device_input((guest_machine *)machine->backend, event);
}

int guest_text(guest_machine *machine, uint8_t *cells, size_t size)
{
    if (!machine->vt->text) return 0;
    return machine->vt->text((guest_machine *)machine->backend, cells, size);
}

uint64_t guest_time_us(const guest_machine *machine)
{
    return machine->vt->time_us ? machine->vt->time_us((const guest_machine *)machine->backend) : 0u;
}

uint64_t guest_instructions_in(const guest_machine *machine, uint64_t pit_clocks)
{
    return machine->vt->instructions_in ? machine->vt->instructions_in((const guest_machine *)machine->backend, pit_clocks) : 0u;
}

int guest_set_speed(guest_machine *machine, size_t instructions_per_ms)
{
    return machine->vt->set_speed && machine->vt->set_speed((guest_machine *)machine->backend, instructions_per_ms);
}

int guest_insert_disk(guest_machine *machine, unsigned drive, const char *path)
{
    return machine->vt->insert_disk && machine->vt->insert_disk((guest_machine *)machine->backend, drive, path);
}

size_t guest_audio_read(guest_machine *machine, int16_t *samples, size_t frames)
{
    if (!machine->vt->audio_read) return 0u;
    return machine->vt->audio_read((guest_machine *)machine->backend, samples, frames);
}

void guest_audio_discard(guest_machine *machine)
{
    if (machine->vt->audio_discard) machine->vt->audio_discard((guest_machine *)machine->backend);
}

void guest_audio_idle(guest_machine *machine, size_t instructions)
{
    if (machine->vt->audio_idle) machine->vt->audio_idle((guest_machine *)machine->backend, instructions);
}

xxemul_status guest_win16_set_interactive(guest_machine *machine, int sound)
{
    return machine->vt->win16_set_interactive ? machine->vt->win16_set_interactive((guest_machine *)machine->backend, sound)
                                              : XXEMUL_STATUS_OK;
}

/* ---- machine save-state ---------------------------------------------------- */

xxemul_status guest_save_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    if (!machine->vt->save_state) {
        if (error && error_size) snprintf(error, error_size, "Save state is not supported for the %s backend", machine->vt->name);
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    return machine->vt->save_state((guest_machine *)machine->backend, path, error, error_size);
}

xxemul_status guest_load_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    if (!machine->vt->load_state) {
        if (error && error_size) snprintf(error, error_size, "Load state is not supported for the %s backend", machine->vt->name);
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    return machine->vt->load_state((guest_machine *)machine->backend, path, error, error_size);
}
