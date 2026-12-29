/* SPDX-License-Identifier: MIT */
#include "guest_machine.h"

#include <xxemul/xxemul.h>
#include <xxemul/xxemul_audio.h>
#include <xxfclib/io/xx_io.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* How long a typed key stays down, in guest instructions: long enough for a game loop to poll it. */
#define TYPED_KEY_INSTRUCTIONS 2000000u

struct guest_machine {
    xxemul *emulator;
    uint64_t typed_key_left;
    int own_clock; /* guest_set_speed was called */
    xxemul_image_format format;
    uint32_t device_caps;
    const char *floppies[2][GUEST_MAX_FLOPPY_MEDIA];
    size_t floppy_count[2], floppy_disk[2];
    char error[512];
};

static xxemul_image_format detect_format(const char *path)
{
    unsigned char magic[2];
    ssize_t length;
    xx_io_device *file = xx_io_file_open(path, "rb");
    if (!file) return 0;
    length = xx_io_read(file, magic, sizeof(magic));
    xx_io_close(file);
    if (length <= 0) return 0;
    if (length == 2 && ((magic[0] == 'M' && magic[1] == 'Z') || (magic[0] == 'Z' && magic[1] == 'M'))) return XXEMUL_IMAGE_MZ;
    return XXEMUL_IMAGE_COM;
}

guest_machine *guest_open(const guest_options *options, guest_output output, void *context, char *error, size_t error_size)
{
    guest_machine *machine;
    xxemul_image_format format;
    xxemul_status status;
    const char *detail;

    if (error && error_size) error[0] = '\0';
    if (!options || !options->path || !options->path[0]) {
        if (error && error_size) snprintf(error, error_size, "Choose a DOS program to run");
        return NULL;
    }
    if (!options->format || !options->format[0]) {
        format = detect_format(options->path);
        if (!format) {
            if (error && error_size) snprintf(error, error_size, "Cannot read DOS program '%s'", options->path);
            return NULL;
        }
    } else if (strcmp(options->format, "com") == 0) {
        format = XXEMUL_IMAGE_COM;
    } else if (strcmp(options->format, "mz") == 0 || strcmp(options->format, "exe") == 0) {
        format = XXEMUL_IMAGE_MZ;
    } else {
        if (error && error_size) snprintf(error, error_size, "DOS format must be com or mz");
        return NULL;
    }

    machine = calloc(1, sizeof(*machine));
    if (!machine) {
        if (error && error_size) snprintf(error, error_size, "Out of memory");
        return NULL;
    }
    /* MZ programs load as MS-DOS loads them, a bound or extender file included.
     * The DOS-specific loader threads the Options > Memory conventional size. */
    {
        xxemul_dos_format dos_format = format == XXEMUL_IMAGE_COM ? XXEMUL_DOS_COM : XXEMUL_DOS_EXE;
        uint16_t conventional_kib = options->conventional_kib_set ? options->conventional_kib : 0u;
        machine->emulator = xxemul_create_dos_file_at(dos_format, options->path, options->load_address, conventional_kib, &status);
    }
    if (!machine->emulator) {
        if (error && error_size) snprintf(error, error_size, "Cannot load '%s' as %s. %s", options->path,
                                         format == XXEMUL_IMAGE_COM ? "COM" : "MZ", xxemul_status_string(status));
        guest_close(machine);
        return NULL;
    }
    machine->format = format;
    status = xxemul_set_output_callback(machine->emulator, output, context);
    if (status == XXEMUL_STATUS_OK && options->video_adapter_set) {
        /* Before the program loads: the BIOS data area follows the profile then. */
        xxemul_machine_profile profile;
        status = xxemul_get_machine_profile(machine->emulator, &profile);
        if (status == XXEMUL_STATUS_OK) {
            profile.video_adapter = (xxemul_video_adapter)options->video_adapter;
            status = xxemul_set_machine_profile(machine->emulator, &profile);
        }
    }
    if (status == XXEMUL_STATUS_OK) {
        status = xxemul_start_process(machine->emulator, format, options->path, options->workdir, options->argc, options->argv);
    }
    memcpy(machine->floppies, options->floppies, sizeof(machine->floppies));
    memcpy(machine->floppy_count, options->floppy_count, sizeof(machine->floppy_count));
    for (size_t slot = 0; status == XXEMUL_STATUS_OK && slot < 2u; ++slot) {
        if (!options->floppy_count[slot]) continue;
        status = xxemul_dos_mount_floppy(machine->emulator, (char)('A' + slot), options->floppies[slot][0]);
        if (status == XXEMUL_STATUS_OK) machine->floppy_disk[slot] = 1u;
        if (status != XXEMUL_STATUS_OK) {
            snprintf(error, error_size, "Cannot mount floppy %c: %s", (int)('A' + slot), xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
    for (char drive = 'D'; status == XXEMUL_STATUS_OK && drive <= 'Z'; ++drive) {
        const char *host_directory = options->mounts[drive - 'A'];
        if (!host_directory) continue;
        status = xxemul_dos_mount_drive(machine->emulator, drive, host_directory);
        if (status != XXEMUL_STATUS_OK) {
            if (error && error_size) snprintf(error, error_size, "Cannot mount DOS drive %c: from '%s'. %s",
                                             drive, host_directory, xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
    for (size_t index = 0u; status == XXEMUL_STATUS_OK && index < options->image_count; ++index) {
        status = xxemul_dos_mount_image(machine->emulator, options->images[index].drive,
                                        options->images[index].path, options->images[index].writable);
        if (status != XXEMUL_STATUS_OK) {
            if (error && error_size) snprintf(error, error_size, "Cannot mount disk image %c: from '%s'. %s",
                                             options->images[index].drive, options->images[index].path,
                                             xxemul_status_string(status));
            guest_close(machine);
            return NULL;
        }
    }
    if (status == XXEMUL_STATUS_OK) {
        /* The card's install program puts SET BLASTER in AUTOEXEC.BAT, and drivers
         * read the settings from there and do not probe. These are the model's:
         * port 220h, IRQ 7, DMA channel 1, T3 = Sound Blaster 2.0 (DSP 2.01).
         * --env BLASTER=... replaces it. */
        status = xxemul_set_guest_environment(machine->emulator, "BLASTER", "A220 I7 D1 T3");
        if (status == XXEMUL_STATUS_OK) status = xxemul_dos_set_programmed_clock_limit(machine->emulator, 2u);
    }
    for (size_t index = 0u; status == XXEMUL_STATUS_OK && index < options->environment_count; ++index) {
        const char *assignment = options->environment[index];
        const char *equals = strchr(assignment, '=');
        char name[256];
        if (!equals || equals == assignment || (size_t)(equals - assignment) >= sizeof(name)) {
            status = XXEMUL_STATUS_INVALID_ARGUMENT;
        } else {
            size_t length = (size_t)(equals - assignment);
            memcpy(name, assignment, length);
            name[length] = '\0';
            status = xxemul_set_guest_environment(machine->emulator, name, equals + 1u);
        }
    }
    if (status == XXEMUL_STATUS_OK && options->dpmi_memory_mib) {
        status = xxemul_dos_set_dpmi_memory(machine->emulator, options->dpmi_memory_mib);
        if (status != XXEMUL_STATUS_OK) {
            if (error && error_size) snprintf(error, error_size, "DPMI heap size exceeds the available DOS memory");
            guest_close(machine);
            return NULL;
        }
    }
    if (status == XXEMUL_STATUS_OK && options->no_8087) {
        status = xxemul_dos_set_no_8087(machine->emulator, 1);
    }
    if (status == XXEMUL_STATUS_OK) status = xxemul_dos_set_hlt_waits(machine->emulator, 1);
    machine->device_caps = XXEMUL_DEVICE_VIDEO | XXEMUL_DEVICE_KEYBOARD;
    if (status == XXEMUL_STATUS_OK && options->enable_pointer) {
        status = xxemul_dos_set_mouse_enabled(machine->emulator, 1);
        if (status == XXEMUL_STATUS_OK)
            machine->device_caps |= XXEMUL_DEVICE_MOUSE_ABSOLUTE | XXEMUL_DEVICE_MOUSE_RELATIVE;
    }
    if (status == XXEMUL_STATUS_OK && options->enable_joystick) {
        status = xxemul_dos_set_joystick_enabled(machine->emulator, 1);
        if (status == XXEMUL_STATUS_OK)
            machine->device_caps |= XXEMUL_DEVICE_JOYSTICK;
    }
    if (status == XXEMUL_STATUS_OK && options->clock_mode != XXEMUL_CLOCK_HOST) {
        status = xxemul_set_clock(machine->emulator, options->clock_epoch,
                                  (xxemul_clock_mode)options->clock_mode);
    }
    if (status == XXEMUL_STATUS_OK &&
        (options->volume_label || options->volume_serial_set || options->disk_bytes)) {
        xxemul_volume volume;
        xxemul_get_volume(machine->emulator, &volume);
        if (options->volume_label) {
            size_t i;
            memset(volume.label, 0, sizeof(volume.label));
            for (i = 0u; i < sizeof(volume.label) - 1u && options->volume_label[i]; ++i)
                volume.label[i] = options->volume_label[i];
        }
        if (options->volume_serial_set) volume.serial = options->volume_serial;
        if (options->disk_bytes) { volume.total_bytes = options->disk_bytes; volume.free_bytes = options->disk_bytes; }
        status = xxemul_set_volume(machine->emulator, &volume);
    }
    if (status == XXEMUL_STATUS_OK && (options->echo_printer || options->echo_serial)) {
        status = xxemul_set_port_echo(machine->emulator, options->echo_serial, options->echo_printer);
    }
    if (status == XXEMUL_STATUS_OK && options->printer_file) {
        if (xxemul_set_printer_file(machine->emulator, options->printer_file) != 0)
            fprintf(stderr, "[cx] could not open printer file: %s\n", options->printer_file);
    }
    if (status == XXEMUL_STATUS_OK && (options->serial_stdin > 0 || options->serial_ports_min > 0)) {
        /* Make sure every COM port the command line asks for actually exists
           (default is COM1 + COM2): the stdin fan-out ports (serial_stdin is a
           bitmask, bit N = COM(N+1)) and the transmit-echo ports (serial_ports_min,
           e.g. --serial 3,4 -> COM4). Bump the count to the highest of either. */
        unsigned mask = (unsigned)options->serial_stdin, highest = (unsigned)options->serial_ports_min, com;
        unsigned serial_count = 0u, parallel_count = 0u;
        for (com = 0u; com < 4u; ++com) if (mask & (1u << com)) { if (com + 1u > highest) highest = com + 1u; }
        xxemul_get_ports(machine->emulator, &serial_count, &parallel_count);
        if (highest > serial_count)
            status = xxemul_set_ports(machine->emulator, highest, parallel_count);
    }
    if (status == XXEMUL_STATUS_OK && options->serial_error_port > 0) {
        /* Latch a receiver line-status error (parity/framing/overrun/break) on the
           chosen COM port; a guest with IER bit 2 + OUT2 set takes the interrupt. */
        xxemul_serial_line_status(machine->emulator, (unsigned)options->serial_error_port - 1u,
                                  options->serial_error_mask);
    }
    if (status == XXEMUL_STATUS_OK && options->serial_modem_port > 0) {
        /* Assert the external modem handshake lines (CTS/DSR/RI/DCD) a guest reads
           from the MSR, and (with IER bit 3 + OUT2) raise a modem-status interrupt. */
        xxemul_serial_modem_input(machine->emulator, (unsigned)options->serial_modem_port - 1u,
                                  options->serial_modem_levels);
    }
    if (status == XXEMUL_STATUS_OK && options->enable_audio) {
        status = xxemul_dos_set_clock_quantum(machine->emulator, GUEST_DOS_AUDIO_CLOCKS_PER_INSTRUCTION);
        if (status == XXEMUL_STATUS_OK) status = xxemul_audio_enable(machine->emulator, 1);
        if (status == XXEMUL_STATUS_OK) machine->device_caps |= XXEMUL_DEVICE_AUDIO;
    }
    if (status != XXEMUL_STATUS_OK) {
        detail = xxemul_process_error(machine->emulator);
        if (error && error_size) snprintf(error, error_size, "Cannot start DOS program. %s%s%s", xxemul_status_string(status),
                                         detail && detail[0] ? ". " : "", detail ? detail : "");
        guest_close(machine);
        return NULL;
    }
    return machine;
}

xxemul *guest_debug_target(guest_machine *machine, xxemul_image_format *format, uint64_t *entry)
{
    *format = machine->format;
    *entry = 0;
    return machine->emulator;
}

xxemul *guest_cpu(guest_machine *machine)
{
    return machine ? machine->emulator : NULL;
}

void guest_close(guest_machine *machine)
{
    if (!machine) return;
    xxemul_destroy(machine->emulator);
    free(machine);
}

guest_result guest_run(guest_machine *machine, size_t instructions, uint64_t *executed)
{
    uint64_t done = 0;
    xxemul_status status = xxemul_run(machine->emulator, instructions, &done);
    if (executed) *executed = done;
    if (machine->typed_key_left) {
        machine->typed_key_left = done < machine->typed_key_left ? machine->typed_key_left - done : 0u;
        if (!machine->typed_key_left && xxemul_dos_release_typed_key(machine->emulator) != XXEMUL_STATUS_OK) machine->typed_key_left = 1u;
    }
    switch (status) {
        case XXEMUL_STATUS_OK:
        case XXEMUL_STATUS_LIMIT_REACHED: return GUEST_RUNNING;
        case XXEMUL_STATUS_INPUT_REQUIRED: return GUEST_WAITING;
        case XXEMUL_STATUS_HALTED: return GUEST_EXITED;
        default: {
            uint64_t address = 0;
            char instruction[160] = {0};
            const char *detail = xxemul_process_error(machine->emulator);
            xxemul_get_current_address(machine->emulator, &address);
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

int guest_select_floppy(guest_machine *machine, unsigned drive, unsigned disk)
{
    if (!machine || drive >= 2u || !disk || disk > machine->floppy_count[drive]) return 0;
    if (disk == machine->floppy_disk[drive]) return 1;
    if (xxemul_dos_mount_floppy(machine->emulator, (char)('A' + drive), machine->floppies[drive][disk - 1u]) != XXEMUL_STATUS_OK)
        return 0;
    machine->floppy_disk[drive] = disk;
    return 1;
}

int guest_key(guest_machine *machine, uint8_t ascii, uint8_t scan_code)
{
    if (xxemul_dos_type_key(machine->emulator, ascii, scan_code) != XXEMUL_STATUS_OK) return 0;
    machine->typed_key_left = TYPED_KEY_INSTRUCTIONS;
    return 1;
}

uint32_t guest_device_caps(const guest_machine *machine)
{
    return machine->device_caps;
}

xxemul_status guest_device_input(guest_machine *machine, const xxemul_input_event *event)
{
    return xxemul_dos_device_input(machine->emulator, event);
}

xxemul_status guest_publish_video(guest_machine *machine, xxemul_devices *devices)
{
    return xxemul_dos_publish_video(machine->emulator, devices);
}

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
    xxemul_audio_idle(machine->emulator, instructions);
}

int guest_set_speed(guest_machine *machine, size_t instructions_per_ms)
{
    /* The usual speed is that of a fast 386. Programs for a DOS extender are for a 486 or a Pentium. */
    const unsigned speed = instructions_per_ms > 1000000u ? 1000000u : (unsigned)instructions_per_ms;
    machine->own_clock = xxemul_dos_set_speed(machine->emulator, speed ? speed : 3000u, speed ? speed : 12000u) == XXEMUL_STATUS_OK;
    return machine->own_clock;
}

uint64_t guest_time_us(const guest_machine *machine)
{
    const uint64_t clock = xxemul_dos_clock(machine->emulator);
    return machine->own_clock ? 1u + clock / XXEMUL_DOS_AUDIO_PIT_HZ * 1000000u + clock % XXEMUL_DOS_AUDIO_PIT_HZ * 1000000u / XXEMUL_DOS_AUDIO_PIT_HZ : 0u;
}

uint64_t guest_instructions_in(const guest_machine *machine, uint64_t pit_clocks)
{
    return xxemul_dos_instructions_in(machine->emulator, pit_clocks);
}

int guest_text(guest_machine *machine, uint8_t *cells, size_t size)
{
    const size_t text_size = 80u * 25u * 2u;
    const uint8_t mode = xxemul_display_get_mode(machine->emulator);
    if (!cells || size < text_size || (mode != 0x02u && mode != 0x03u && mode != 0x07u)) return 0;
    const uint32_t address = mode == 0x07u ? 0xb0000u : 0xb8000u;
    return xxemul_read_memory(machine->emulator, address, cells, text_size) == XXEMUL_STATUS_OK;
}

/* ---- machine save-state ----------------------------------------------------
 * The core saves the machine and its DOS session. This frontend keeps one more
 * fact beside it: which disk of each --floppy list is in the drive. Stored as
 * "DOSG", u32 version, u32 disk in A:, u32 disk in B: (1-based, 0 = none). */

typedef struct dos_guest_snapshot {
    uint32_t floppy_disk[2];
    int present;
} dos_guest_snapshot;

static void dos_guest_put_u32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static uint32_t dos_guest_get_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* A state written by the bare library has no frontend record: accept it. */
static int dos_guest_accept_state(void *context, const void *extra, size_t size)
{
    dos_guest_snapshot *snapshot = context;
    const uint8_t *bytes = extra;
    if (!bytes) return 1;
    if (size != 16u || memcmp(bytes, "DOSG", 4) != 0 || dos_guest_get_u32(bytes + 4) != 1u) return 0;
    snapshot->floppy_disk[0] = dos_guest_get_u32(bytes + 8);
    snapshot->floppy_disk[1] = dos_guest_get_u32(bytes + 12);
    snapshot->present = 1;
    return 1;
}

xxemul_status guest_save_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    uint8_t extra[16];
    memcpy(extra, "DOSG", 4);
    dos_guest_put_u32(extra + 4, 1u);
    dos_guest_put_u32(extra + 8, (uint32_t)machine->floppy_disk[0]);
    dos_guest_put_u32(extra + 12, (uint32_t)machine->floppy_disk[1]);
    return xxemul_save_state_ex(machine->emulator, path, extra, sizeof(extra), error, error_size);
}

xxemul_status guest_load_state(guest_machine *machine, const char *path, char *error, size_t error_size)
{
    dos_guest_snapshot snapshot = {{0u, 0u}, 0};
    xxemul_status status = xxemul_load_state_ex(machine->emulator, path, dos_guest_accept_state, &snapshot, error, error_size);
    if (status != XXEMUL_STATUS_OK) return status;
    /* The core re-attached the saved floppy images by path; follow with the
     * disk numbers when they still name an entry of this run's --floppy lists. */
    for (size_t slot = 0; snapshot.present && slot < 2u; ++slot)
        machine->floppy_disk[slot] = snapshot.floppy_disk[slot] <= machine->floppy_count[slot] ? snapshot.floppy_disk[slot] : 0u;
    machine->error[0] = '\0';
    return XXEMUL_STATUS_OK;
}
