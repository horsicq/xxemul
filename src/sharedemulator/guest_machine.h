#ifndef CX_RETRO_GUEST_MACHINE_H
#define CX_RETRO_GUEST_MACHINE_H

#include <stddef.h>
#include <stdint.h>
#include <xxemul/xxemul_devices.h>
#if defined(CX_NATIVE_WIN16) || defined(CX_RETRO_UNIVERSAL)
#include <xxemul/xxemul_win16.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifdef GUEST_SYMBOL_PREFIX
#define GUEST_PASTE2(a, b) a##b
#define GUEST_PASTE(a, b) GUEST_PASTE2(a, b)
#define GUEST_SYM(n) GUEST_PASTE(GUEST_SYMBOL_PREFIX, n)
#define guest_open GUEST_SYM(_open)
#define guest_close GUEST_SYM(_close)
#define guest_run GUEST_SYM(_run)
#define guest_exit_code GUEST_SYM(_exit_code)
#define guest_error GUEST_SYM(_error)
#define guest_key GUEST_SYM(_key)
#define guest_answer_default GUEST_SYM(_answer_default)
#define guest_cpu GUEST_SYM(_cpu)
#define guest_debug_target GUEST_SYM(_debug_target)
#define guest_select_floppy GUEST_SYM(_select_floppy)
#define guest_text GUEST_SYM(_text)
#define guest_time_us GUEST_SYM(_time_us)
#define guest_set_speed GUEST_SYM(_set_speed)
#define guest_instructions_in GUEST_SYM(_instructions_in)
#define guest_insert_disk GUEST_SYM(_insert_disk)
#define guest_win16_set_interactive GUEST_SYM(_win16_set_interactive)
#define guest_audio_read GUEST_SYM(_audio_read)
#define guest_audio_discard GUEST_SYM(_audio_discard)
#define guest_audio_idle GUEST_SYM(_audio_idle)
#define guest_format_names GUEST_SYM(_format_names)
#define guest_device_caps GUEST_SYM(_device_caps)
#define guest_device_input GUEST_SYM(_device_input)
#define guest_publish_video GUEST_SYM(_publish_video)
#define guest_win16_dialog GUEST_SYM(_win16_dialog)
#define guest_win16_resource_dialog GUEST_SYM(_win16_resource_dialog)
#define guest_win16_dialog_control GUEST_SYM(_win16_dialog_control)
#define guest_win16_dialog_click GUEST_SYM(_win16_dialog_click)
#define guest_win16_dialog_click_at GUEST_SYM(_win16_dialog_click_at)
#define guest_win16_dialog_check_state GUEST_SYM(_win16_dialog_check_state)
#define guest_win16_dialog_list_item GUEST_SYM(_win16_dialog_list_item)
#define guest_win16_dialog_set_text GUEST_SYM(_win16_dialog_set_text)
#define guest_win16_dialog_select GUEST_SYM(_win16_dialog_select)
#define guest_windows_ui_snapshot GUEST_SYM(_windows_ui_snapshot)
#define guest_windows_ui_input GUEST_SYM(_windows_ui_input)
#define guest_windows_drop_files GUEST_SYM(_windows_drop_files)
#define guest_windows_ui_type_text GUEST_SYM(_windows_ui_type_text)
#define guest_windows_ui_activate GUEST_SYM(_windows_ui_activate)
#define guest_windows_ui_request_close GUEST_SYM(_windows_ui_request_close)
#define guest_windows_ui_set_check_state GUEST_SYM(_windows_ui_set_check_state)
#define guest_windows_export_registry GUEST_SYM(_windows_export_registry)
#define guest_windows_scratch_enable GUEST_SYM(_windows_scratch_enable)
#define guest_windows_scratch_visit GUEST_SYM(_windows_scratch_visit)
#define guest_windows_scratch_list GUEST_SYM(_windows_scratch_list)
#define guest_windows_registry_visit GUEST_SYM(_windows_registry_visit)
#define guest_windows_scratch_validate_host_path GUEST_SYM(_windows_scratch_validate_host_path)
#define guest_windows_scratch_require_fresh GUEST_SYM(_windows_scratch_require_fresh)
#define guest_windows_scratch_commit GUEST_SYM(_windows_scratch_commit)
#define guest_android_view_geometry GUEST_SYM(_android_view_geometry)
#define guest_android_view_count GUEST_SYM(_android_view_count)
#define guest_android_view_info GUEST_SYM(_android_view_info)
#define guest_save_state GUEST_SYM(_save_state)
#define guest_load_state GUEST_SYM(_load_state)
#endif

enum { GUEST_VGA_WIDTH = 640, GUEST_VGA_HEIGHT = 480 };
#ifdef CX_RETRO_DOS
enum { GUEST_DOS_AUDIO_CLOCKS_PER_INSTRUCTION = 3 };
#endif
/* Every guest but Android can see host folders as drives; see guest_mounts.h. */
#if !defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL)
#define CX_HAS_FOLDER_MOUNTS 1
#define GUEST_MOUNT_SLOTS 26u
#endif

typedef struct guest_machine guest_machine;

/* How the window shares its thread with the program. */
typedef enum guest_pace_kind {
    GUEST_PACE_SHORT,  /* one short batch between two polls */
    GUEST_PACE_FULL,   /* nearly all the time while the program runs */
    GUEST_PACE_WINDOWS /* the same, but not in a scripted run */
} guest_pace_kind;

#if defined(CX_NATIVE_ATARIST) || defined(CX_RETRO_UNIVERSAL)
#define CX_HAS_ATARI 1
#endif
#if defined(CX_RETRO_DOS) || defined(CX_HAS_ATARI)
#define CX_HAS_FLOPPIES 1
#endif

#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_LINUX) || \
    defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_OS2) || \
    defined(CX_RETRO_UNIVERSAL)
#define CX_RETRO_DEBUG_TARGET 1
#endif

typedef struct guest_options {
    const char *path;
    const char *workdir;
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_RETRO_UNIVERSAL)
    const char *system_root; /* folder with the system files of Linux or a BSD system, for dynamically linked programs */
#endif
    const char *format;
    int enable_display;
    int argc;
    const char *const *argv;
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    const char *registry_file;
    const char *native_dlls[16];
    size_t native_dll_count;
    int registry_in_memory;
    int administrator;
    int native_amd64;
    uint64_t managed_limit; /* CIL instructions of a .NET program; 0 = library default */
    xxemul_windows_version windows_version;
    int windows_version_set; /* chosen on the command line, the default too */
    const char *windows_command_line; /* exact text after the program name, instead of argv */
    xxemul_windows_dep windows_dep;
    int windows_dep_set; /* chosen on the command line, auto too */
    xxemul_windows_analysis_profile windows_analysis;
    int windows_analysis_configured;
#endif
#if defined(CX_NATIVE_WIN16) || defined(CX_RETRO_UNIVERSAL)
    xxemul_win16_profile win16_profile;
#endif
#if defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL)
    const char *entry;
    const char *native_abi;
    const char *resource_locale;
    float resource_density;
    int smoke_test;
    /* Optional observer called before each native JNI instruction (--trace). */
    void (*native_trace)(void *context, xxemul *cpu);
    void *native_trace_context;
#endif
#ifdef CX_HAS_FOLDER_MOUNTS
    const char *mounts[GUEST_MOUNT_SLOTS]; /* host folder per drive letter, or NULL */
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_RETRO_CPM) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_UNIVERSAL)
    /* FAT disk images mounted as drive letters (A..Z). Each gives the guest
     * file-level access to the image's FAT file system through that letter.
     * Unix guests (no drive letters) serve the image at guest path /mnt/<letter>. */
#define GUEST_MAX_IMAGE_MOUNTS 26u
    struct {
        char drive;         /* 'A'..'Z' */
        const char *path;   /* host path of the image file */
        int writable;       /* nonzero to open the image read/write */
    } images[GUEST_MAX_IMAGE_MOUNTS];
    size_t image_count;
#endif
#ifdef CX_HAS_FLOPPIES
#define GUEST_MAX_FLOPPY_MEDIA 16u
    const char *floppies[2][GUEST_MAX_FLOPPY_MEDIA];
    size_t floppy_count[2];
    int enable_audio;
#endif
#ifdef CX_HAS_ATARI
    const char *tos_rom;      /* ROM image to boot instead of the built-in TOS */
    int monochrome;           /* the 640x400 monochrome monitor */
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
    uint32_t load_address;
    uint32_t dpmi_memory_mib;
    int no_8087;
    int enable_pointer;
    int enable_joystick;
    int clock_mode;        /* xxemul_clock_mode: 0 host (default), 1 virtual, 2 frozen. */
    int64_t clock_epoch;   /* Guest Unix seconds for a set clock. */
    const char *volume_label; /* NULL = keep default volume label. */
    int volume_serial_set;    /* Nonzero when volume_serial overrides the default. */
    uint32_t volume_serial;   /* 32-bit volume serial, when set. */
    uint64_t disk_bytes;      /* 0 = report real capacity; else a fixed, all-free disk. */
    int echo_printer;         /* Echo LPT (INT 17h) output to stdout. */
    const char *printer_file; /* If set, capture LPT output to this file. */
    int video_adapter_set;    /* Nonzero when video_adapter overrides the machine profile. */
    int video_adapter;        /* xxemul_video_adapter reported to the guest, when set. */
    int conventional_kib_set; /* Nonzero when conventional_kib overrides the 640 KiB default. */
    uint16_t conventional_kib;/* Conventional memory in KiB (<= 640) reported and offered, when set. */
#endif
    /* COM port options: DOS consumes them through the UART/INT 14h; the Win32
     * emulator through the serial comm API (CreateFile "COMn"); the Win16
     * emulator through the USER comm API (OpenComm/ReadComm/...). */
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_UNIVERSAL)
    int echo_serial;          /* Echo COM (INT 14h / UART THR / WriteFile) transmit to stdout. */
    int serial_ports_min;     /* Ensure at least this many COM ports exist (e.g. --serial 3,4 -> COM3/COM4). */
    int serial_stdin;         /* Fan host stdin into COM receive FIFOs: bitmask, bit N = COM(N+1); 0 = off. */
    int serial_error_port;    /* Inject a line-status error on this COM port (1-4); 0 = off. */
    unsigned serial_error_mask; /* LSR error bits to raise (0x02 OE, 0x04 PE, 0x08 FE, 0x10 BI); default PE+FE. */
    int serial_modem_port;    /* Assert external modem input lines on this COM port (1-4); 0 = off. */
    unsigned serial_modem_levels; /* Modem lines to assert (0x10 CTS, 0x20 DSR, 0x40 RI, 0x80 DCD). */
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_OS2) || defined(CX_RETRO_UNIVERSAL)
    const char *environment[32];
    size_t environment_count;
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    const char *drop_files[8]; /* Guest paths to drop onto the accept-files window (WM_DROPFILES). */
    size_t drop_count;
#endif
} guest_options;

typedef void (*guest_output)(void *context, int stream, const void *bytes, size_t size);

typedef enum guest_result {
    GUEST_RUNNING,
    GUEST_WAITING,
    GUEST_EXITED,
    GUEST_FAILED
} guest_result;

guest_machine *guest_open(const guest_options *options, guest_output output,
                          void *context, char *error, size_t error_size);
void guest_close(guest_machine *guest);
/* Saved UI reports include the selected Windows analysis profile. */
xxemul_status guest_windows_analysis_profile(guest_machine *guest, xxemul_windows_analysis_profile *profile);
guest_result guest_run(guest_machine *guest, size_t instructions, uint64_t *executed);
int guest_exit_code(const guest_machine *guest);
const char *guest_error(const guest_machine *guest);
#ifdef CX_RETRO_DEBUG_TARGET
xxemul *guest_debug_target(guest_machine *guest, xxemul_image_format *format, uint64_t *entry);
#endif
#ifdef CX_RETRO_GUEST_CPU
/* Borrowed CPU core for the instruction trace and the Disassembly view, valid
 * until the next guest_run or guest_close; NULL when the guest has no native
 * CPU state. Only read and disassemble through it; run with guest_run. */
xxemul *guest_cpu(guest_machine *guest);
#endif
#ifdef CX_RETRO_DOS
int guest_select_floppy(guest_machine *machine, unsigned drive, unsigned disk);
#endif
int guest_key(guest_machine *guest, uint8_t ascii, uint8_t scan_code);
#if defined(CX_NATIVE_WIN16) || defined(CX_RETRO_UNIVERSAL)
/* The input is over and nobody can answer: press the default button of the
 * dialog the guest waits on. 0 when there is none to press. */
int guest_answer_default(guest_machine *guest);
#endif
#ifndef CX_NATIVE_ANDROID
/* Machine save-state (xxemul_save_state): write the whole guest machine to a
 * file, or restore it into this guest, between guest_run calls. Self-contained
 * machines (DOS, CP/M) support it; a guest with an OS personality reports
 * XXEMUL_STATUS_UNSUPPORTED_IMAGE. A failed load leaves the guest running.
 * error always receives a terminated diagnostic (empty on success). */
#define CX_RETRO_SAVE_STATE 1
xxemul_status guest_save_state(guest_machine *guest, const char *path, char *error, size_t error_size);
xxemul_status guest_load_state(guest_machine *guest, const char *path, char *error, size_t error_size);
#endif
#if defined(CX_NATIVE_WIN16) || defined(CX_RETRO_UNIVERSAL)
/* For a window on the host's desktop: waiting takes real time, and sound is produced when asked for.
 * The universal emulator leaves its other guests as they are. */
xxemul_status guest_win16_set_interactive(guest_machine *guest, int sound);
#endif
#ifdef CX_NATIVE_WIN16
int guest_win16_dialog(const guest_machine *guest, xxemul_win16_dialog *dialog);
int guest_win16_resource_dialog(const guest_machine *guest, xxemul_win16_resource_dialog *dialog);
int guest_win16_dialog_control(const guest_machine *guest, uint16_t index, xxemul_win16_dialog_control *control);
xxemul_status guest_win16_dialog_click(guest_machine *guest, uint16_t id);
xxemul_status guest_win16_dialog_click_at(guest_machine *guest, uint16_t index, uint16_t x, uint16_t y);
int guest_win16_dialog_check_state(const guest_machine *guest, uint16_t id, uint16_t *state);
const char *guest_win16_dialog_list_item(const guest_machine *guest, uint16_t id, uint16_t row, int *selected);
xxemul_status guest_win16_dialog_set_text(guest_machine *guest, uint16_t id, const char *text);
xxemul_status guest_win16_dialog_select(guest_machine *guest, uint16_t id, const char *text);
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
/* Read the DOS 80x25 interleaved video text cells in modes 02h and 03h.
 * (Universal build: declared for the dispatcher; only the DOS backend implements
 * them, other backends leave the matching vtable slots NULL.) */
int guest_text(guest_machine *guest, uint8_t *cells, size_t size);
#endif
#if defined(CX_HAS_ATARI) || defined(CX_RETRO_DOS)
#define CX_HAS_GUEST_CLOCK 1
/* The next number of steps between two looks at the guest's clock. A step is one instruction, or the whole time
 * to the next event when the guest waits for one: follow what the last steps took. */
static inline size_t guest_clock_steps(size_t steps, uint64_t took_us)
{
    if (took_us > 2000u) steps /= 4u;
    else if (took_us < 500u) steps *= 2u;
    return steps < 1u ? 1u : steps > 1000u ? 1000u : steps;
}
/* Guest time in microseconds of a machine whose programs count on its speed: a
 * window runs it no faster than the host clock. 0 for the other guests, and for
 * a DOS machine before guest_set_speed. */
uint64_t guest_time_us(const guest_machine *guest);
/* The processor speed of such a machine, about so many instructions in a millisecond
 * of its clock; 0 is its usual speed. Returns 0 for the other guests. */
int guest_set_speed(guest_machine *guest, size_t instructions_per_ms);
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
/* About how many instructions the guest runs in some PIT clocks; 0 for the guests other than DOS. */
uint64_t guest_instructions_in(const guest_machine *guest, uint64_t pit_clocks);
#endif
#ifdef CX_HAS_ATARI
/* Change the floppy disk in drive 0 or 1 while the guest runs; a NULL path takes it out. */
int guest_insert_disk(guest_machine *guest, unsigned drive, const char *path);
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WIN16) || defined(CX_HAS_ATARI) || defined(CX_NATIVE_ANDROID)
size_t guest_audio_read(guest_machine *guest, int16_t *samples, size_t frames);
void guest_audio_discard(guest_machine *guest);
void guest_audio_idle(guest_machine *guest, size_t instructions);
#endif
#if defined(CX_RETRO_NATIVE) || defined(CX_RETRO_UNIVERSAL)
#ifdef CX_RETRO_UNIVERSAL
int guest_raw_line_feed(const guest_machine *machine); /* DOS and CP/M programs end a line with CR and LF */
int guest_windows_stdin(const guest_machine *machine);
guest_pace_kind guest_pace(const guest_machine *machine);
int guest_has_sound(const guest_machine *machine);
#endif
const char *guest_format_names(void);
#endif
#ifdef CX_NATIVE_ANDROID
/* Android resource view geometry in display pixels, available after publishing a frame. */
int guest_android_view_geometry(const guest_machine *guest, uint32_t id, unsigned *x, unsigned *y, unsigned *width, unsigned *height);
/* Returns a borrowed UTF-8 string valid until the view is changed or guest closes. */
size_t guest_android_view_count(const guest_machine *guest);
int guest_android_view_info(const guest_machine *guest, size_t index, uint32_t *id, const char **text, int *checked,
                            unsigned *x, unsigned *y, unsigned *width, unsigned *height);
xxemul_status guest_publish_video(guest_machine *guest, xxemul_devices *devices);
uint32_t guest_device_caps(const guest_machine *guest);
xxemul_status guest_device_input(guest_machine *guest, const xxemul_input_event *event);
#endif
#if defined(CX_RETRO_DOS) || (defined(CX_RETRO_NATIVE) && !defined(CX_NATIVE_ANDROID)) || defined(CX_RETRO_UNIVERSAL)
uint32_t guest_device_caps(const guest_machine *guest);
xxemul_status guest_device_input(guest_machine *guest, const xxemul_input_event *event);
xxemul_status guest_publish_video(guest_machine *guest, xxemul_devices *devices);
#endif
#ifdef CX_NATIVE_WINDOWS
xxemul_status guest_windows_ui_snapshot(guest_machine *guest, xxemul_windows_gui_object *objects,
                                        size_t capacity, size_t *count);
xxemul_status guest_windows_ui_input(guest_machine *guest, const char *uuid, const xxemul_input_event *event);
xxemul_status guest_windows_drop_files(guest_machine *guest, int32_t x, int32_t y, const char *const *paths, size_t count);
xxemul_status guest_windows_ui_type_text(guest_machine *guest, const char *uuid, const char *text);
xxemul_status guest_windows_ui_activate(guest_machine *guest, const char *uuid);
xxemul_status guest_windows_ui_request_close(guest_machine *guest, const char *uuid);
xxemul_status guest_windows_ui_set_check_state(guest_machine *guest, const char *uuid, unsigned state);
xxemul_status guest_windows_export_registry(guest_machine *guest, const char *guest_directory);
xxemul_status guest_windows_scratch_enable(guest_machine *guest, const xxemul_windows_scratch_config *config);
xxemul_status guest_windows_scratch_visit(guest_machine *guest, xxemul_windows_scratch_visitor visitor, void *user);
xxemul_status guest_windows_scratch_list(guest_machine *guest, const char *guest_directory,
                                         xxemul_windows_scratch_file_visitor visitor, void *user);
xxemul_status guest_windows_registry_visit(guest_machine *guest, xxemul_windows_registry_visitor visitor, void *user);
xxemul_status guest_windows_scratch_validate_host_path(guest_machine *guest, const char *path);
xxemul_status guest_windows_scratch_require_fresh(guest_machine *guest, const char *guest_directory);
xxemul_status guest_windows_scratch_commit(guest_machine *guest, const char *destination);
#endif

#if defined(CX_RETRO_UNIVERSAL)
xxemul_status guest_windows_drop_files(guest_machine *guest, int32_t x, int32_t y, const char *const *paths, size_t count);
#endif

#ifdef __cplusplus
}
#endif

#endif
