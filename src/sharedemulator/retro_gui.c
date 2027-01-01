#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "retro_frontend.h"
#include "retro_screen.h"
#include "display_input.h"
#include "retro_disasm.h"
#include "guest_mounts.h"
#include "windows_versions.h"
#include <xxemul/xxemul_file.h>
#ifdef CX_NATIVE_WINDOWS
#include "windows_ui_automation.h"
#include "windows_script.h"
#endif
#include <xxwidgets/xxwidgets.h>
#include <xxwidgets/xxwidgets_display.h>
#include <xxwidgets/xxwidgets_disasm.h>
#include <xxwidgets/xxwidgets_settings.h>
#include <xxwidgets/xxwidgets_shortcuts_dialog.h>
#include <xxvis/xxvis.h>
#if defined(_WIN32) && defined(CX_RETRO_DOS)
#include "retro_audio.h"
#include <process.h>
#define CX_DOS_AUDIO_WORKER 1
#include <xxemul/xxemul_audio.h>
#endif
#if defined(_WIN32) && defined(CX_NATIVE_WIN16)
/* Wave output follows the clock, so the UI thread can feed the device between guest batches. */
#include "retro_audio.h"
#define CX_UI_AUDIO 1
#endif
#if defined(_WIN32) && (defined(CX_NATIVE_ATARIST) || defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL))
#include "retro_audio.h"
#define CX_UI_AUDIO 1
#endif
#ifdef CX_RETRO_UNIVERSAL
#include <xxemul/xxemul_audio.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_RETRO_CPM)
#define CX_HAS_DISK_IMAGES 1
#endif

/* The File menu keeps a most-recently-opened list, persisted per emulator.
 * Not on Android (no path-based file chooser / config home). */
#ifndef CX_NATIVE_ANDROID
#define CX_RETRO_RECENT 1
#endif

/* Toolbar/menu action IDs. Menu activations arrive as XXWIDGETS_EVENT_SHORTCUT
 * with value=action, the same path the toolbar buttons and keyboard shortcuts
 * use, so one handler serves all three. */
enum { OPEN = 1, RESTART, PAUSE, DISASSEMBLY, TRACE, MOUNT, QUIT, OPTIONS, FULLSCREEN, SAVE_STATE, LOAD_STATE, SCREENSHOT, MOUNT_FOLDER, SHORTCUTS, OPEN_ARGS, VOLUME_UP, VOLUME_DOWN, MUTE, DISK_A, DISK_B, TOS_ROM, TOS_BUILT_IN, MONITOR };
#define RETRO_RECENT_MAX 8u
#define RETRO_RECENT_ACTION_BASE 100 /* recent slot i -> this + i */
/* The largest config directory plus the longest config/shortcuts filename. */
#define RETRO_CONFIG_PATH_SIZE (1536u + sizeof("/shortcuts-" CX_RETRO_NAME ".txt") - 1u)

/* Every menu command, in menu order: its name in the shortcuts file, the
 * standard shortcut and whether a separator precedes it. Ctrl+Alt keeps the
 * standard shortcuts clear of what guest programs use. */
typedef struct retro_command {
    const char *menu, *label, *name, *key;
    int action, separated;
} retro_command;

static const retro_command commands[] = {
    {"File", "Open...", "open", "Ctrl+Alt+O", OPEN, 0},
    {"File", "Open with Arguments...", "open_args", "Ctrl+Alt+A", OPEN_ARGS, 0},
#ifdef CX_RETRO_RECENT
#define RETRO_RECENT_COMMAND(n) {"File", "Recent File " #n, "recent" #n, "Ctrl+Alt+" #n, RETRO_RECENT_ACTION_BASE + n - 1, 0}
    RETRO_RECENT_COMMAND(1), RETRO_RECENT_COMMAND(2), RETRO_RECENT_COMMAND(3), RETRO_RECENT_COMMAND(4),
    RETRO_RECENT_COMMAND(5), RETRO_RECENT_COMMAND(6), RETRO_RECENT_COMMAND(7), RETRO_RECENT_COMMAND(8),
#endif
#ifdef CX_HAS_DISK_IMAGES
    {"File", "Mount Disk Image...", "mount_image", "Ctrl+Alt+M", MOUNT, 0},
#endif
#ifdef CX_HAS_FOLDER_MOUNTS
    {"File", "Mount Folder as Disk...", "mount_folder", "Ctrl+Alt+F", MOUNT_FOLDER, 0},
#endif
    {"File", "Take Screenshot...", "screenshot", "Ctrl+Alt+C", SCREENSHOT, 0},
#ifdef CX_RETRO_SAVE_STATE
    /* A machine state is saved from, and loaded into, a loaded guest. */
    {"File", "Save State...", "save_state", "Ctrl+Alt+S", SAVE_STATE, 1},
    {"File", "Load State...", "load_state", "Ctrl+Alt+L", LOAD_STATE, 0},
#endif
    {"File", "Exit", "exit", "Ctrl+Alt+Q", QUIT, 1},
    {"Emulation", "Restart", "restart", "Ctrl+Alt+R", RESTART, 0},
    {"Emulation", "Pause", "pause", "Ctrl+Alt+P", PAUSE, 0},
#ifdef CX_HAS_ATARI
    {"Atari ST", "Insert Disk in Drive A...", "disk_a", "Ctrl+Alt+I", DISK_A, 0},
    {"Atari ST", "Insert Disk in Drive B...", "disk_b", "Ctrl+Alt+B", DISK_B, 0},
    {"Atari ST", "Start with TOS ROM...", "tos_rom", "Ctrl+Alt+Y", TOS_ROM, 1},
    {"Atari ST", "Start with Built-in TOS", "tos_built_in", "Ctrl+Alt+N", TOS_BUILT_IN, 0},
    {"Atari ST", "Monochrome Monitor", "monitor", "Ctrl+Alt+H", MONITOR, 0},
#endif
    {"Audio", "Volume Up", "volume_up", "Ctrl+Alt+U", VOLUME_UP, 0},
    {"Audio", "Volume Down", "volume_down", "Ctrl+Alt+J", VOLUME_DOWN, 0},
    {"Audio", "Mute", "mute", "Ctrl+Alt+0", MUTE, 0},
    {"Tools", "Disassembly", "disassembly", "Ctrl+Alt+D", DISASSEMBLY, 0},
    {"Tools", "Trace", "trace", "Ctrl+Alt+T", TRACE, 0},
    {"Tools", "Options...", "options", "Ctrl+Alt+G", OPTIONS, 1},
    {"Tools", "Shortcuts Editor...", "shortcuts", "Ctrl+Alt+K", SHORTCUTS, 0},
    {"View", "Fullscreen", "fullscreen", "F11", FULLSCREEN, 0},
};
#define COMMAND_COUNT (sizeof(commands) / sizeof(commands[0]))
enum { DISASM_PAGE_ROWS = 40, DISASM_BEFORE = 16, DISASM_MIN_COLUMNS = 98, DISASM_MIN_ROWS = 26 };
enum { MARGIN = 12, STATUS_HEIGHT = 28, TOOLBAR_HEIGHT = 36 };

#ifdef CX_DOS_AUDIO_WORKER
typedef struct retro_worker {
    CRITICAL_SECTION guest_lock;
    HANDLE thread, wake, ready;
    int audio_ready, stop, reset_audio;
} retro_worker;
#endif

/* Rows of the last page handed to the Disassembly window, borrowed by the
 * browser until the next load. */
typedef struct retro_disasm_page {
    retro_disasm_line lines[DISASM_PAGE_ROWS];
    xxwidgets_disasm_record records[DISASM_PAGE_ROWS];
    char bytes[DISASM_PAGE_ROWS][RETRO_DISASM_MAX_BYTES * 3 + 1];
    char comments[DISASM_PAGE_ROWS][96];
} retro_disasm_page;

/* The CPU family the Options dialog lists before a program is loaded; a
 * running guest reports its own. */
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2)
#define RETRO_DEFAULT_ARCH XXEMUL_ARCH_X86
#elif defined(CX_RETRO_CPM)
#define RETRO_DEFAULT_ARCH XXEMUL_ARCH_Z80
#else
#define RETRO_DEFAULT_ARCH 0u
#endif

/* What the Options dialog edits, persisted per emulator. Every value applies
 * when the guest (re)starts. */
typedef struct retro_settings {
    uint32_t cpu_id; /* cdisasm CPU id from xxemul_cpu_catalog; 0 = the image's default */
    size_t cycles;   /* CPU speed: pacing target in guest instructions/ms; 0 = full speed */
    int adapter;     /* xxemul_video_adapter, or -1 for the machine default (DOS) */
    int sound;       /* PC speaker, AdLib and Sound Blaster (DOS) */
    int ram_kib;     /* Conventional memory in KB (DOS); 0 = the 640 KiB default */
    int volume;      /* host playback level 0..100 */
    int muted;       /* nonzero mutes host playback */
    int windows;     /* xxemul_windows_version (Windows) */
    int dep;         /* xxemul_windows_dep (Windows) */
#ifdef CX_HAS_ATARI
    char tos[600];   /* ROM image, or empty for the built-in TOS */
    int mono;        /* the monochrome monitor */
#endif
} retro_settings;

/* The modal Options or Mount Folder window while it is open. Options has a CPU
 * section for every emulator, Display and Sound sections for DOS. */
enum { OPTIONS_MAX_CONTROLS = 24, OPTIONS_MAX_CPUS = 64 };
typedef struct retro_options_dialog {
    xxwidgets_widget *window, *ok, *cancel;
    xxwidgets_widget *cpu_combo, *cycles_combo, *adapter_combo, *sound_check, *ram_combo, *windows_combo, *dep_combo;
    xxwidgets_widget *controls[OPTIONS_MAX_CONTROLS]; /* every control, for the smoke test */
    size_t control_count;
    const xxemul_cpu_info *cpus; /* borrowed catalog of the guest's family */
    size_t cpu_count;
    int cpu_index, cycles_index, adapter_index, sound, ram_index, windows_index, dep_index; /* the values shown when it opened */
    int done, accepted;
    xxwidgets_widget *browse, *note; /* Browse button + note label, shared by dialogs */
    xxwidgets_widget *run_prog_edit, *run_args_edit; /* Open with Arguments */
    int browsing; /* Browse was clicked */
#ifdef CX_HAS_FOLDER_MOUNTS
    xxwidgets_widget *folder_edit, *drive_combo; /* Mount Folder */
    size_t slots[GUEST_MOUNT_SLOTS]; /* the free guest drives, as listed in drive_combo */
    size_t slot_count;
#endif
} retro_options_dialog;

typedef struct retro_window {
    const retro_options *options;
    guest_options program;
    retro_settings settings;
    int windows_session;  /* the version from the command line, in place of settings.windows; else -1 */
    int dep_session;      /* the same for --windows-dep and settings.dep */
    xxemul_arch cpu_arch; /* family of the last loaded guest, else RETRO_DEFAULT_ARCH */
    retro_options_dialog *dialog;
#define RETRO_MAX_ARGV 64u
    const char *selected_args[RETRO_MAX_ARGV]; /* argv: program path + parsed arguments */
    char *selected_path;
    char *selected_directory;
    char *args_text; /* owned, tokenized in place to back selected_args[1..] */
    xxwidgets_app *app;
    xxwidgets_widget *window, *canvas, *open, *restart, *pause, *status, *disasm_button, *trace_button, *disasm_window;
    xxwidgets_widget *args_label, *args_edit;
#ifdef CX_HAS_DISK_IMAGES
    char *image_paths[GUEST_MAX_IMAGE_MOUNTS]; /* owned backing store for program.images[].path */
#endif
#ifdef CX_HAS_ATARI
    char *disk_paths[2];  /* owned backing store for program.floppies[][0] */
#endif
#ifdef CX_HAS_GUEST_CLOCK
    uint64_t clock_guest, clock_host; /* the two clocks when the guest was last in step, us */
    size_t clock_steps;               /* between two looks at the guest's clock */
    int own_speed;                    /* the guest keeps the chosen speed itself */
#endif
#ifdef CX_HAS_FOLDER_MOUNTS
    char *mount_paths[GUEST_MOUNT_SLOTS]; /* owned backing store for program.mounts[] */
#endif
#ifdef CX_RETRO_RECENT
    char *recent[RETRO_RECENT_MAX]; /* most-recently opened first; owned */
    size_t recent_count;
#endif
    char keys[COMMAND_COUNT][XXWIDGETS_SHORTCUT_TEXT_MAX]; /* each command's shortcut, "" for none */
    unsigned int shortcut_usage; /* the key of a shortcut pressed during capture, kept from the guest */
    int shortcuts_ignored;       /* the shortcuts file could not be used */
    const char *smoke_keys; /* CX_RETRO_SMOKE_KEYS: the text still to type */
    uint64_t smoke_keys_ms; /* when its last key was typed */
    int menu_dirty; /* the File menu (recent list / enables) needs rebuilding */
    int fullscreen; /* the window is in borderless-fullscreen (View -> Fullscreen) */
    xxwidgets_disasm_browser *disasm;
    retro_disasm_page *disasm_page;
    retro_trace trace;
    int disasm_close, disasm_refresh, disasm_saved;
    guest_machine *guest;
    xxemul_devices *devices;
    retro_screen screen;
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    int files_dropped; /* --drop: WM_DROPFILES delivered once the window appeared */
#endif
    guest_result state, shown_state;
    size_t remaining;
    uint64_t speed_accum; /* instructions since the last speed sample */
    uint64_t speed_ms;    /* time of the last speed sample */
    uint64_t speed_ips;   /* last computed instructions/second */
    uint32_t *pixels;
    size_t pixel_capacity;
    uint64_t displayed_generation;
#ifdef CX_DOS_AUDIO_WORKER
    retro_worker worker;
#endif
#ifdef CX_UI_AUDIO
    retro_audio *audio;
#endif
    int action, closed, paused, dirty, result, limit_reached;
    int force_present; /* resize: re-push the current frame even if its generation is unchanged */
} retro_window;

static void guest_lock(retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    if (ui->worker.thread) EnterCriticalSection(&ui->worker.guest_lock);
#else
    (void)ui;
#endif
}

static void guest_unlock(retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    if (ui->worker.thread) LeaveCriticalSection(&ui->worker.guest_lock);
#else
    (void)ui;
#endif
}

static void wake_guest(retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    if (ui->worker.thread) SetEvent(ui->worker.wake);
#else
    (void)ui;
#endif
}

static void place(retro_window *ui)
{
    int width, height;
    if (xxwidgets_window_get_client_size(ui->window, &width, &height) != XXWIDGETS_OK) return;
    /* Fullscreen: no toolbar, no status bar, no menu (set elsewhere); just the
     * display filling the whole window. */
    int chrome = !ui->fullscreen;
    xxwidgets_widget_set_visible(ui->open, chrome);
    xxwidgets_widget_set_visible(ui->restart, chrome);
    xxwidgets_widget_set_visible(ui->pause, chrome);
    xxwidgets_widget_set_visible(ui->disasm_button, chrome);
    xxwidgets_widget_set_visible(ui->trace_button, chrome);
    if (ui->args_label) xxwidgets_widget_set_visible(ui->args_label, chrome);
    if (ui->args_edit) xxwidgets_widget_set_visible(ui->args_edit, chrome);
    xxwidgets_widget_set_visible(ui->status, chrome);
    if (ui->fullscreen) {
        xxwidgets_widget_set_frame(ui->canvas, (xxwidgets_rect){0, 0, width, height});
        return;
    }
    /* One toolbar row, laid out left to right so nothing overlaps; the Args
     * field fills whatever width is left and grows when the window is widened. */
    int x = MARGIN, y = 8, h = 26;
    xxwidgets_widget_set_frame(ui->open, (xxwidgets_rect){x, y, 92, h}); x += 100;
    xxwidgets_widget_set_frame(ui->restart, (xxwidgets_rect){x, y, 92, h}); x += 100;
    xxwidgets_widget_set_frame(ui->pause, (xxwidgets_rect){x, y, 92, h}); x += 100;
    xxwidgets_widget_set_frame(ui->disasm_button, (xxwidgets_rect){x, y, 110, h}); x += 118;
    xxwidgets_widget_set_frame(ui->trace_button, (xxwidgets_rect){x, y, 92, h}); x += 100;
    if (ui->args_label && ui->args_edit) {
        int label_width = 44, edit_x = x + label_width;
        int edit_width = width - MARGIN - edit_x;
        if (edit_width < 80) edit_width = 80;
        xxwidgets_widget_set_frame(ui->args_label, (xxwidgets_rect){x, y, label_width, h});
        xxwidgets_widget_set_frame(ui->args_edit, (xxwidgets_rect){edit_x, y, edit_width, h});
    }
    int canvas_width = width - 2 * MARGIN;
    int canvas_height = height - TOOLBAR_HEIGHT - STATUS_HEIGHT - MARGIN;
    if (canvas_width < GUEST_VGA_WIDTH) canvas_width = GUEST_VGA_WIDTH;
    if (canvas_height < GUEST_VGA_HEIGHT) canvas_height = GUEST_VGA_HEIGHT;
    xxwidgets_widget_set_frame(ui->canvas, (xxwidgets_rect){MARGIN, TOOLBAR_HEIGHT, canvas_width, canvas_height});
    xxwidgets_widget_set_frame(ui->status, (xxwidgets_rect){MARGIN, height - STATUS_HEIGHT, width - 2 * MARGIN, STATUS_HEIGHT});
}

static void status(retro_window *ui, const char *text)
{
    xxwidgets_widget_set_text(ui->status, text);
}

static void display_input(xxwidgets_widget *widget, const xxwidgets_display_input *input, void *context);

/* Human-readable instructions/second suffix, empty when idle. */
static void format_ips(char *buf, size_t size, uint64_t ips)
{
    if (ips >= 1000000000ull) snprintf(buf, size, "  (%.1fG instr/s)", (double)ips / 1e9);
    else if (ips >= 1000000ull) snprintf(buf, size, "  (%.1fM instr/s)", (double)ips / 1e6);
    else if (ips >= 1000ull) snprintf(buf, size, "  (%.0fK instr/s)", (double)ips / 1e3);
    else if (ips) snprintf(buf, size, "  (%llu instr/s)", (unsigned long long)ips);
    else buf[0] = '\0';
}

static void running_status(retro_window *ui)
{
    char ips[48];
    format_ips(ips, sizeof(ips), ui->speed_ips);
    if (xxwidgets_display_is_captured(ui->canvas)) {
        char text[160];
        snprintf(text, sizeof(text), "Input captured. Press %s to release.%s",
                 ui->options->host_key_name ? ui->options->host_key_name : "Right Ctrl", ips);
        status(ui, text);
    } else if (xxemul_devices_get_caps(ui->devices) & XXEMUL_DEVICE_KEYBOARD) {
        char line[160];
        snprintf(line, sizeof(line), "%s%s",
                 ui->shown_state == GUEST_WAITING ? "Waiting for input. Click the display to type."
                                                  : "Running. Click the display to capture input.", ips);
        status(ui, line);
    } else {
        char line[64];
        snprintf(line, sizeof(line), "Running%s", ips);
        status(ui, line);
    }
}

static void release_input(retro_window *ui)
{
    (void)xxwidgets_display_capture(ui->canvas, 0);
    guest_lock(ui);
    xxemul_devices_reset_input(ui->devices);
    guest_unlock(ui);
    wake_guest(ui);
}

static int configure_input(retro_window *ui)
{
    uint32_t caps = XXEMUL_DEVICE_VIDEO;
    guest_lock(ui);
    if (ui->guest && !ui->paused && ui->state <= GUEST_WAITING) {
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_NATIVE) || defined(CX_RETRO_UNIVERSAL)
        caps |= guest_device_caps(ui->guest);
#elif defined(CX_RETRO_CPM)
        caps |= XXEMUL_DEVICE_KEYBOARD;
#endif
    }
    guest_unlock(ui);
    xxemul_devices_set_caps(ui->devices, caps);
    xxwidgets_display_mode mode = XXWIDGETS_DISPLAY_DISABLED;
    if ((caps & XXEMUL_DEVICE_MOUSE_RELATIVE) && xxwidgets_display_supports_mode(ui->canvas, XXWIDGETS_DISPLAY_RELATIVE))
        mode = XXWIDGETS_DISPLAY_RELATIVE;
    else if ((caps & XXEMUL_DEVICE_MOUSE_ABSOLUTE) && xxwidgets_display_supports_mode(ui->canvas, XXWIDGETS_DISPLAY_ABSOLUTE))
        mode = XXWIDGETS_DISPLAY_ABSOLUTE;
    else if ((caps & XXEMUL_DEVICE_KEYBOARD) && xxwidgets_display_supports_mode(ui->canvas, XXWIDGETS_DISPLAY_KEYBOARD))
        mode = XXWIDGETS_DISPLAY_KEYBOARD;
    xxwidgets_display_config config = {
        .on_input = display_input,
        .user_data = ui,
        .mode = mode,
#ifdef CX_NATIVE_ANDROID
        .capture_on_click = 0,
#else
        .capture_on_click = 1,
#endif
        .host_key = ui->options->host_key
    };
    return xxwidgets_display_configure(ui->canvas, &config) == XXWIDGETS_OK;
}

/* Split the toolbar Args field into argv[1..], backed by ui->args_text (owned,
 * tokenized in place). argv[0] (the program path) is filled by the caller. Simple
 * whitespace split with optional "double" or 'single' quoting. Returns argc. */
static int build_arguments(retro_window *ui)
{
    char buffer[512];
    size_t required = 0u;
    int argc = 1;
    char *p;
    free(ui->args_text);
    ui->args_text = NULL;
    if (!ui->args_edit) return argc;
    if (xxwidgets_widget_get_text(ui->args_edit, buffer, sizeof(buffer), &required) != XXWIDGETS_OK || !buffer[0])
        return argc;
    ui->args_text = malloc(strlen(buffer) + 1u);
    if (!ui->args_text) return argc;
    strcpy(ui->args_text, buffer);
    p = ui->args_text;
    while (*p && argc < (int)RETRO_MAX_ARGV) {
        char quote = 0;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '"' || *p == '\'') quote = *p++;
        ui->selected_args[argc++] = p;
        if (quote) while (*p && *p != quote) ++p;
        else while (*p && *p != ' ' && *p != '\t') ++p;
        if (*p) *p++ = 0;
    }
    return argc;
}

#ifdef CX_RETRO_GUEST_CPU
/* Index of cpu_id in the catalog of arch, or -1. */
static int cpu_catalog_index(xxemul_arch arch, uint32_t cpu_id)
{
    const xxemul_cpu_info *list = NULL;
    size_t count = arch ? xxemul_cpu_catalog(arch, &list) : 0u;
    for (size_t i = 0; i < count; ++i)
        if (list[i].cpu_id == cpu_id) return (int)i;
    return -1;
}
#endif

/* Give a freshly opened guest the CPU model chosen in Options. The model is a
 * property of the emulator core, so it is set before the guest first runs.
 * A model of another family (a setting kept from another image type) is
 * skipped. Returns 0 when the core refuses the model for this program. */
static int apply_cpu(retro_window *ui, guest_machine *guest)
{
#ifdef CX_RETRO_GUEST_CPU
    xxemul *cpu = guest_cpu(guest);
    if (!cpu) return 1;
    ui->cpu_arch = xxemul_get_arch(cpu);
    if (!ui->settings.cpu_id || cpu_catalog_index(ui->cpu_arch, ui->settings.cpu_id) < 0) return 1;
    return xxemul_set_cpu(cpu, ui->settings.cpu_id) == XXEMUL_STATUS_OK;
#else
    (void)ui;
    (void)guest;
    return 1;
#endif
}

/* A machine with a clock takes the speed itself, and runs in step with the host's
 * time. Scripted runs keep the engine's own clock and do not wait. */
static void apply_speed(retro_window *ui, guest_machine *guest)
{
#ifdef CX_HAS_GUEST_CLOCK
    ui->own_speed = guest && (!ui->options->smoke || getenv("CX_RETRO_SMOKE_REALTIME")) && guest_set_speed(guest, ui->settings.cycles);
    ui->clock_guest = 0;
    ui->clock_steps = 1u;
#else
    (void)ui;
    (void)guest;
#endif
}

/* The instructions per millisecond this window paces the guest to; 0 = no pacing. */
static size_t paced_cycles(const retro_window *ui)
{
#ifdef CX_HAS_GUEST_CLOCK
    if (ui->own_speed) return 0u;
#endif
    return ui->settings.cycles;
}

static void start_guest(retro_window *ui, char *path, char *directory)
{
    if (!path && !ui->program.path) return;
    release_input(ui);
    /* Detaching under the lock lets the worker reset audio during file loading. */
    guest_lock(ui);
    guest_machine *old_guest = ui->guest;
    ui->guest = NULL;
    ui->paused = 0;
#ifdef CX_DOS_AUDIO_WORKER
    ui->worker.reset_audio = 1;
#endif
    guest_unlock(ui);
    wake_guest(ui);
    if (old_guest) guest_close(old_guest);
    if (path) {
        free(ui->selected_directory);
        ui->selected_directory = directory;
#if defined(CX_NATIVE_ANDROID)
        ui->program.entry = NULL;
#elif !defined(CX_RETRO_DOS)
        ui->program.workdir = directory;
#endif
        free(ui->selected_path);
        ui->selected_path = path;
        ui->selected_args[0] = path;
        ui->program.path = path;
        ui->program.format = NULL;
        ui->program.argc = build_arguments(ui);
        ui->program.argv = ui->selected_args;
    }
    retro_screen_clear(&ui->screen);
    char error[512] = {0};
#if defined(CX_NATIVE_ATARIST) || defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL)
#ifdef CX_UI_AUDIO
    if (!ui->options->smoke) {
        if (!ui->audio) ui->audio = retro_audio_create();
        if (ui->audio) retro_audio_set_volume(ui->audio, ui->settings.volume, ui->settings.muted);
        retro_audio_drop(ui->audio);
#ifndef CX_NATIVE_ANDROID
        ui->program.enable_audio = ui->audio != NULL;
#endif
    }
#endif
#endif
    guest_machine *guest = guest_open(&ui->program, retro_screen_output, &ui->screen, error, sizeof(error));
    apply_speed(ui, guest);
#if defined(CX_RETRO_UNIVERSAL) && defined(CX_UI_AUDIO)
    if (!guest || !guest_has_sound(guest)) {
        retro_audio_destroy(ui->audio);
        ui->audio = NULL;
    }
#endif
#ifdef CX_RETRO_UNIVERSAL
    if (guest && !ui->options->smoke) {
        int sound = 0;
#ifdef CX_UI_AUDIO
        sound = ui->audio != NULL;
#endif
        (void)guest_win16_set_interactive(guest, sound);
    }
    if (guest) ui->screen.raw_line_feed = guest_raw_line_feed(guest);
#endif
    int cpu_rejected = guest && !apply_cpu(ui, guest);
#ifdef CX_RETRO_GUEST_CPU
    if (guest && guest_cpu(guest)) (void)xxemul_console_set_mode(guest_cpu(guest), XXEMUL_CONSOLE_INTERACTIVE);
#endif
#ifdef CX_NATIVE_WIN16
    if (guest && !ui->options->smoke) {
        int sound = 0;
#ifdef CX_UI_AUDIO
        if (!ui->audio) ui->audio = retro_audio_create();
        if (ui->audio) retro_audio_set_volume(ui->audio, ui->settings.volume, ui->settings.muted);
        retro_audio_drop(ui->audio);
        sound = ui->audio != NULL;
#endif
        (void)guest_win16_set_interactive(guest, sound);
    }
#endif
    guest_lock(ui);
    ui->guest = guest;
    ui->state = ui->shown_state = guest ? GUEST_RUNNING : GUEST_FAILED;
    ui->remaining = ui->options->max_steps;
    ui->result = guest ? 0 : 2;
    ui->limit_reached = 0;
    ui->dirty = 1;
    guest_unlock(ui);
    if (!configure_input(ui)) {
        guest_lock(ui);
        ui->state = ui->shown_state = GUEST_FAILED;
        guest_unlock(ui);
        ui->result = 2;
        status(ui, "Cannot configure display input");
    } else if (guest) {
        running_status(ui);
        if (cpu_rejected) status(ui, "The chosen CPU model cannot run this program. Running on its default CPU.");
    } else {
        status(ui, error);
    }
    xxwidgets_widget_set_text(ui->pause, "Pause");
    xxwidgets_widget_set_enabled(ui->pause, ui->shown_state <= GUEST_WAITING);
    xxwidgets_widget_set_enabled(ui->restart, 1);
    xxwidgets_widget_set_enabled(ui->disasm_button, guest != NULL);
    xxwidgets_widget_set_enabled(ui->trace_button, guest != NULL);
    ui->disasm_refresh = ui->disasm_saved = 0;
    ui->menu_dirty = 1; /* menu enables follow the toolbar */
    if (ui->shown_state == GUEST_FAILED && ui->options->smoke) ui->closed = 1;
    wake_guest(ui);
}

#if defined(CX_RETRO_RECENT) || !defined(_WIN32)
/* A per-emulator store under the user's config home: kind is "recent" (the
 * recent-files list) or "options" (the Options dialog settings). */
static int config_path(char *out, size_t size, const char *kind)
{
#ifdef _WIN32
    wchar_t folder[512];
    static const wchar_t suffix[] = L"\\CXEmulator";
    char dir[1536];
    DWORD length = GetEnvironmentVariableW(L"APPDATA", folder, 512);
    if (!length || length + sizeof(suffix) / sizeof(suffix[0]) > 512u) return 0;
    memcpy(folder + length, suffix, sizeof(suffix));
    CreateDirectoryW(folder, NULL); /* ignored when it already exists */
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, folder, -1, dir, sizeof(dir), NULL, NULL)) return 0;
    return (size_t)snprintf(out, size, "%s\\%s-%s.txt", dir, kind, CX_RETRO_NAME) < size;
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    char dir[512];
    if (xdg && xdg[0]) {
        if ((size_t)snprintf(dir, sizeof(dir), "%s/cxemulator", xdg) >= sizeof(dir)) return 0;
    } else {
        const char *home = getenv("HOME");
        if (!home || !home[0]) return 0;
        char parent[512];
        if ((size_t)snprintf(parent, sizeof(parent), "%s/.config", home) >= sizeof(parent)) return 0;
        mkdir(parent, 0700);
        if ((size_t)snprintf(dir, sizeof(dir), "%s/.config/cxemulator", home) >= sizeof(dir)) return 0;
    }
    mkdir(dir, 0700);
    return (size_t)snprintf(out, size, "%s/%s-%s.txt", dir, kind, CX_RETRO_NAME) < size;
#endif
}
#endif

#ifdef CX_RETRO_RECENT
static void recent_load(retro_window *ui)
{
    char path[RETRO_CONFIG_PATH_SIZE], line[1024];
    FILE *file;
    if (!config_path(path, sizeof(path), "recent")) return;
    file = xxemul_fopen_utf8(path, "r");
    if (!file) return;
    while (ui->recent_count < RETRO_RECENT_MAX && fgets(line, sizeof(line), file)) {
        size_t length = strlen(line);
        char *copy;
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r')) line[--length] = '\0';
        if (!length) continue;
        copy = malloc(length + 1u);
        if (!copy) break;
        memcpy(copy, line, length + 1u);
        ui->recent[ui->recent_count++] = copy;
    }
    fclose(file);
}

static void recent_save(retro_window *ui)
{
    char path[RETRO_CONFIG_PATH_SIZE];
    FILE *file;
    size_t i;
    if (!config_path(path, sizeof(path), "recent")) return;
    file = xxemul_fopen_utf8(path, "w");
    if (!file) return;
    for (i = 0; i < ui->recent_count; ++i) fprintf(file, "%s\n", ui->recent[i]);
    fclose(file);
}

/* Move path to the front of the recent list (dedup, cap), then persist. */
static void recent_add(retro_window *ui, const char *path)
{
    size_t i, count = ui->recent_count;
    char *copy;
    for (i = 0; i < count; ++i) {
        if (strcmp(ui->recent[i], path) == 0) {
            free(ui->recent[i]);
            memmove(&ui->recent[i], &ui->recent[i + 1], (count - i - 1) * sizeof(ui->recent[0]));
            --count;
            break;
        }
    }
    copy = malloc(strlen(path) + 1u);
    if (!copy) { ui->recent_count = count; return; }
    strcpy(copy, path);
    if (count == RETRO_RECENT_MAX) free(ui->recent[--count]);
    memmove(&ui->recent[1], &ui->recent[0], count * sizeof(ui->recent[0]));
    ui->recent[0] = copy;
    ui->recent_count = count + 1u;
    recent_save(ui);
}
#endif /* CX_RETRO_RECENT */

/* Rebuild the window menu from the current state: File (Open, recent list,
 * Mount, Exit), Emulation (Restart, Pause) and Tools (Disassembly, Trace,
 * Options).
 * Menu items reuse the toolbar action IDs, so activations route through the
 * existing XXWIDGETS_EVENT_SHORTCUT handler. Item enables mirror the toolbar. */
static int rebuild_menu(retro_window *ui)
{
    if (ui->fullscreen) { /* no menu bar in fullscreen */
        ui->menu_dirty = 0;
        return xxwidgets_window_set_menu(ui->window, NULL, 0) == XXWIDGETS_OK;
    }
    xxwidgets_menu_item items[COMMAND_COUNT + RETRO_RECENT_MAX + 8];
    const char *submenus[COMMAND_COUNT + RETRO_RECENT_MAX + 8];
    char *labels[COMMAND_COUNT + RETRO_RECENT_MAX + 8]; /* "Open...\tCtrl+Alt+O" */
    size_t n = 0;
    int okay = 1;
    int running = ui->guest != NULL;
    for (size_t i = 0; okay && i < COMMAND_COUNT; ++i) {
        const retro_command *command = &commands[i];
        const char *label = command->label, *submenu = NULL;
        int enabled = 1;
#ifdef CX_RETRO_RECENT
        if (command->action >= RETRO_RECENT_ACTION_BASE) {
            size_t recent = (size_t)(command->action - RETRO_RECENT_ACTION_BASE);
            if (recent >= ui->recent_count) continue;
            label = ui->recent[recent];
            submenu = "Recent Files";
        }
#endif
        switch (command->action) {
        case SCREENSHOT: case SAVE_STATE: case LOAD_STATE: case DISASSEMBLY: case TRACE: enabled = running; break;
        case RESTART: enabled = ui->program.path != NULL; break;
        case PAUSE: enabled = running && ui->shown_state <= GUEST_WAITING; break;
#ifdef CX_HAS_ATARI
        case TOS_BUILT_IN: enabled = ui->program.tos_rom != NULL; break;
        case MONITOR: if (ui->program.monochrome) label = "Color Monitor"; break;
#endif
        case FULLSCREEN: if (ui->fullscreen) label = "Exit Fullscreen"; break;
        default: break;
        }
        if (command->separated) {
            items[n] = (xxwidgets_menu_item){command->menu, NULL, 0, 0};
            labels[n] = NULL;
            submenus[n++] = NULL;
        }
        size_t size = strlen(label) + sizeof(ui->keys[i]) + 2u;
        labels[n] = malloc(size);
        if (labels[n]) snprintf(labels[n], size, ui->keys[i][0] ? "%s\t%s" : "%s", label, ui->keys[i]);
        else okay = 0;
        items[n] = (xxwidgets_menu_item){command->menu, labels[n], command->action, enabled};
        submenus[n++] = submenu;
    }
    ui->menu_dirty = 0;
    okay = okay && xxwidgets_window_set_menu_ex(ui->window, items, n, submenus) == XXWIDGETS_OK;
    while (n) free(labels[--n]);
    return okay;
}

/* Load the given program (path is taken over by the guest), remembering it in
 * the recent list. Shared by the Open dialog and the recent-files menu. */
static void open_program(retro_window *ui, char *path)
{
    char *directory = NULL;
#if !defined(CX_NATIVE_ANDROID) && !defined(CX_RETRO_DOS)
    size_t length = strlen(path);
    while (length && path[length - 1] != '/' && path[length - 1] != '\\') --length;
    directory = malloc(length + 2);
    if (!directory) {
        free(path);
        status(ui, "Unable to allocate the program directory");
        return;
    }
    if (length) memcpy(directory, path, length);
    else directory[length++] = '.';
    directory[length] = '\0';
#endif
#ifdef CX_RETRO_RECENT
    if (!ui->options->smoke) { recent_add(ui, path); ui->menu_dirty = 1; }
#endif
    start_guest(ui, path, directory);
}

static void choose_file(retro_window *ui)
{
    char *path = NULL;
    int accepted = 0;
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN,
                                                   "Open guest program", ui->program.path, &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) return;
    open_program(ui, path);
}

#ifdef CX_RETRO_RECENT
/* Open recent slot index from the File menu. */
static void open_recent(retro_window *ui, size_t index)
{
    char *copy;
    if (index >= ui->recent_count) return;
    copy = malloc(strlen(ui->recent[index]) + 1u);
    if (!copy) { status(ui, "Unable to allocate the recent path"); return; }
    strcpy(copy, ui->recent[index]);
    release_input(ui);
    open_program(ui, copy);
}
#endif

static void display_input(xxwidgets_widget *widget, const xxwidgets_display_input *input, void *context)
{
    retro_window *ui = context;
    (void)widget;
    /* The captured display takes every key before the window's shortcuts, so
     * look them up here and raise the same action the menu posts: fullscreen,
     * screenshots and the rest work while the guest has the keyboard. The
     * guest sees neither the press nor the release of that key; capture is
     * left alone, so a game keeps the mouse across the fullscreen toggle. */
    if (input->type == XXWIDGETS_DISPLAY_KEY) {
        unsigned int key, modifiers;
        int action;
        if (ui->shortcut_usage && input->usage == ui->shortcut_usage) {
            if (!input->pressed) ui->shortcut_usage = 0;
            return;
        }
        if (input->pressed && !input->repeat && xxwidgets_display_shortcut_key(input, &key, &modifiers) &&
            xxwidgets_window_find_shortcut(ui->window, key, modifiers, &action)) {
            ui->shortcut_usage = input->usage;
            ui->action = action;
            return;
        }
    }
    guest_lock(ui);
    int running = ui->guest && !ui->paused && ui->state <= GUEST_WAITING;
    if (running && input->type != XXWIDGETS_DISPLAY_CAPTURE) cxe_display_queue_input(ui->devices, input);
    guest_unlock(ui);
    if (!running) return;
    if (input->type == XXWIDGETS_DISPLAY_CAPTURE) running_status(ui);
    else wake_guest(ui);
}

/* CX_RETRO_SMOKE_KEYS=TEXT types TEXT (US keyboard) in a smoke test, through the
 * callback that gets the real keys. A newline is Enter, ^X is Ctrl+X, ^^ is ^.
 * One key at a time: when the guest waits for input, or after 200 ms for a
 * guest that polls the keyboard. */
static void smoke_type(retro_window *ui, uint64_t now)
{
    static const char shifted[] = "!@#$%^&*()", symbols[] = "-=[]\\\0;'`,./", shifted_symbols[] = "_+{}|\0:\"~<>?";
    const char *text = ui->smoke_keys, *found;
    xxwidgets_display_input input = {0};
    unsigned usage = 0, modifiers = 0;
    int waiting;
    if (!text || !*text) return;
    guest_lock(ui);
    waiting = ui->state == GUEST_WAITING;
    guest_unlock(ui);
    if (now < ui->smoke_keys_ms + (waiting ? 10u : 200u)) return;
    ui->smoke_keys_ms = now;
    int c = (unsigned char)*text++;
    if (c == '^' && *text) {
        c = (unsigned char)*text++;
        if (c != '^') modifiers = 1u; /* left Ctrl */
    }
    ui->smoke_keys = text;
    if (c >= 'a' && c <= 'z') usage = 4u + (unsigned)(c - 'a');
    else if (c >= 'A' && c <= 'Z') { usage = 4u + (unsigned)(c - 'A'); if (!modifiers) modifiers = 2u; }
    else if (c >= '1' && c <= '9') usage = 0x1eu + (unsigned)(c - '1');
    else if (c == '0') usage = 0x27u;
    else if (c == '\n') usage = 0x28u;
    else if (c == 27) usage = 0x29u;
    else if (c == '\b') usage = 0x2au;
    else if (c == '\t') usage = 0x2bu;
    else if (c == ' ') usage = 0x2cu;
    else if ((found = strchr(shifted, c)) != NULL) { usage = 0x1eu + (unsigned)(found - shifted); modifiers = 2u; }
    else if ((found = memchr(symbols, c, sizeof(symbols) - 1u)) != NULL) usage = 0x2du + (unsigned)(found - symbols);
    else if ((found = memchr(shifted_symbols, c, sizeof(shifted_symbols) - 1u)) != NULL) {
        usage = 0x2du + (unsigned)(found - shifted_symbols);
        modifiers = 2u;
    } else return;
    input.type = XXWIDGETS_DISPLAY_KEY;
    for (int step = 0; step < 4; ++step) { /* modifier down, key down, key up, modifier up */
        int key = step == 1 || step == 2;
        if (!key && !modifiers) continue;
        input.usage = key ? usage : modifiers == 1u ? 0xe0u : 0xe1u;
        input.modifiers = step == 3 ? 0u : modifiers;
        input.pressed = step < 2;
        display_input(ui->canvas, &input, ui);
        if (step == 1 && modifiers != 1u && usage != 0x28u && usage != 0x29u && usage != 0x2au && usage != 0x2bu) {
            char character[2] = {(char)c, 0};
            input.type = XXWIDGETS_DISPLAY_TEXT;
            input.text = character;
            display_input(ui->canvas, &input, ui);
            input.type = XXWIDGETS_DISPLAY_KEY;
            input.text = NULL;
        }
    }
}

static xxemul_status terminal_input_event(guest_machine *guest, const xxemul_input_event *event)
{
    uint8_t ascii = 0, scan = 0;
    if (event->type == XXEMUL_INPUT_TEXT && event->codepoint >= 32 && event->codepoint < 127) {
        ascii = (uint8_t)event->codepoint;
    } else if (event->type == XXEMUL_INPUT_KEY && event->pressed) {
        switch (event->key) {
        case 0x28: case 0x58: ascii = '\r'; break;
        case 0x29: ascii = 27; break;
        case 0x2a: ascii = '\b'; break;
        case 0x2b: ascii = '\t'; break;
        case 0x4c: ascii = 127; break;
        case 0x4f: scan = 0x4d; break;
        case 0x50: scan = 0x4b; break;
        case 0x51: scan = 0x50; break;
        case 0x52: scan = 0x48; break;
        default:
            if ((event->modifiers & XXEMUL_MOD_CTRL) && event->key >= 4 && event->key <= 29)
                ascii = (uint8_t)(event->key - 3);
            break;
        }
    }
    if (ascii || scan)
        return retro_forward_key(guest, ascii, scan) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    return XXEMUL_STATUS_OK;
}

/* 0: the guest takes device events, 1: characters (a terminal), 2: both. */
static int guest_console_program(guest_machine *guest)
{
#if defined(CX_RETRO_CPM)
    (void)guest;
    return 1;
#elif defined(CX_RETRO_GUEST_CPU)
    xxemul *cpu = guest_cpu(guest);
    if (!cpu) return 1; /* CP/M in the universal emulator */
    return xxemul_console_program(cpu);
#else
    (void)guest;
    return 0;
#endif
}

static void deliver_input(retro_window *ui)
{
    xxemul_input_event event;
    while (xxemul_devices_peek_input(ui->devices, &event)) {
        xxemul_status delivered = XXEMUL_STATUS_OK;
        int program = guest_console_program(ui->guest);
        if (program) delivered = terminal_input_event(ui->guest, &event);
#if !defined(CX_RETRO_CPM)
        /* A Windows console program that shows windows gets their events too. */
        if (program != 1 && delivered == XXEMUL_STATUS_OK) delivered = guest_device_input(ui->guest, &event);
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL)
        if (delivered == XXEMUL_STATUS_OK && (event.type == XXEMUL_INPUT_POINTER_BUTTON ||
            event.type == XXEMUL_INPUT_TEXT || event.type == XXEMUL_INPUT_RESET ||
#if defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_ANDROID) || defined(CX_RETRO_UNIVERSAL)
            event.type == XXEMUL_INPUT_POINTER_ABSOLUTE ||
#endif
            (event.type == XXEMUL_INPUT_KEY && event.pressed))) ui->dirty = 1;
#endif
        if (delivered == XXEMUL_STATUS_LIMIT_REACHED) break;
        xxemul_devices_pop_input(ui->devices, &event);
    }
}

static void dispatch(xxwidgets_app *app, const xxwidgets_event *event, void *context)
{
    retro_window *ui = context;
    (void)app;
    if (ui->dialog && event->widget &&
        (event->widget == ui->dialog->window || xxwidgets_widget_parent(event->widget) == ui->dialog->window)) {
        retro_options_dialog *dialog = ui->dialog;
        if (event->type == XXWIDGETS_EVENT_CLOSE && event->widget == dialog->window) dialog->done = 1;
        else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == dialog->ok) dialog->done = dialog->accepted = 1;
        else if (event->type == XXWIDGETS_EVENT_CLICK && event->widget == dialog->cancel) dialog->done = 1;
        else if (event->type == XXWIDGETS_EVENT_CLICK && dialog->browse && event->widget == dialog->browse) dialog->browsing = 1;
        return;
    }
    if (event->type == XXWIDGETS_EVENT_CLOSE && event->widget == ui->window) {
        ui->closed = 1;
    } else if (event->type == XXWIDGETS_EVENT_RESIZE && event->widget == ui->window) {
        if (ui->canvas && ui->status) {
            place(ui);
            /* The canvas changed size; re-push the current frame so a static
             * screen (menu, config) repaints fully instead of leaving stale
             * pixels from the old size (e.g. after toggling fullscreen). */
            ui->dirty = 1;
            ui->force_present = 1;
        }
    } else if (ui->disasm_window && event->widget == ui->disasm_window) {
        if (event->type == XXWIDGETS_EVENT_CLOSE) ui->disasm_close = 1;
        else if (event->type == XXWIDGETS_EVENT_RESIZE && ui->disasm) {
            xxwidgets_rect bounds = {0};
            if (xxwidgets_widget_get_rect(ui->disasm_window, &bounds) == XXWIDGETS_OK) {
                if (bounds.width < DISASM_MIN_COLUMNS) bounds.width = DISASM_MIN_COLUMNS;
                if (bounds.height < DISASM_MIN_ROWS) bounds.height = DISASM_MIN_ROWS;
                (void)xxwidgets_disasm_browser_set_rect(ui->disasm, (xxwidgets_rect){1, 1, bounds.width - 2, bounds.height - 2});
            }
        }
    } else if (event->type == XXWIDGETS_EVENT_CLICK && (event->widget == ui->open || event->widget == ui->restart ||
                                                         event->widget == ui->pause || event->widget == ui->disasm_button ||
                                                         event->widget == ui->trace_button)) {
        if (event->widget == ui->open) ui->action = OPEN;
        if (event->widget == ui->restart) ui->action = RESTART;
        if (event->widget == ui->pause) ui->action = PAUSE;
        if (event->widget == ui->disasm_button) ui->action = DISASSEMBLY;
        if (event->widget == ui->trace_button) ui->action = TRACE;
    } else if (event->type == XXWIDGETS_EVENT_SHORTCUT) {
        ui->action = event->value;
    } else if (ui->disasm) {
        (void)xxwidgets_disasm_browser_handle_event(ui->disasm, event);
    }
}

/* The file with the user's own shortcuts, UTF-8: shortcuts-<emulator>.ini in
 * the folder of the recent and options files. A smoke test uses a temporary
 * one and never reads the user's. */
static int shortcuts_path(const retro_window *ui, char *out, size_t size)
{
#ifdef _WIN32
    wchar_t base[400], folder[480];
    DWORD length = ui->options->smoke ? GetTempPathW(400, base) : GetEnvironmentVariableW(L"APPDATA", base, 400);
    char utf8[1200];
    if (!length || length >= 400) return 0;
    if (ui->options->smoke) {
        if (!WideCharToMultiByte(CP_UTF8, 0, base, -1, utf8, sizeof(utf8), NULL, NULL)) return 0;
        return (size_t)snprintf(out, size, "%scx-smoke-shortcuts-%lu.ini", utf8, (unsigned long)GetCurrentProcessId()) < size;
    }
    if (_snwprintf_s(folder, 480, _TRUNCATE, L"%ls\\CXEmulator", base) < 0) return 0;
    CreateDirectoryW(folder, NULL); /* ignored when it already exists */
    if (!WideCharToMultiByte(CP_UTF8, 0, folder, -1, utf8, sizeof(utf8), NULL, NULL)) return 0;
    return (size_t)snprintf(out, size, "%s\\shortcuts-%s.ini", utf8, CX_RETRO_NAME) < size;
#else
    size_t length;
    if (ui->options->smoke) return (size_t)snprintf(out, size, "/tmp/cx-smoke-shortcuts-%ld.ini", (long)getpid()) < size;
    if (!config_path(out, size, "shortcuts")) return 0;
    length = strlen(out);
    if (length < 4u) return 0;
    memcpy(out + length - 3u, "ini", 3u); /* config_path names it .txt */
    return 1;
#endif
}

static void default_shortcuts(xx_shortcut *defaults)
{
    for (size_t i = 0; i < COMMAND_COUNT; ++i) defaults[i] = (xx_shortcut){commands[i].name, commands[i].key};
}

/* Install a named list on the window and note each command's key for the menu. */
static int install_shortcuts(retro_window *ui, const xx_shortcuts *list)
{
    xxwidgets_shortcut_action actions[COMMAND_COUNT];
    for (size_t i = 0; i < COMMAND_COUNT; ++i) actions[i] = (xxwidgets_shortcut_action){commands[i].name, commands[i].action};
    if (xxwidgets_settings_install_shortcuts(ui->window, list, actions, COMMAND_COUNT) != XXWIDGETS_OK) return 0;
    for (size_t i = 0; i < COMMAND_COUNT; ++i) {
        ui->keys[i][0] = '\0';
        for (size_t j = 0; j < xx_shortcuts_count(list); ++j) {
            const xx_shortcut *item = xx_shortcuts_at(list, j);
            unsigned int key, modifiers;
            if (!strcmp(item->action, commands[i].name) && xxwidgets_shortcut_parse(item->sequence, &key, &modifiers) == XXWIDGETS_OK)
                (void)xxwidgets_shortcut_format(key, modifiers, ui->keys[i], sizeof(ui->keys[i]));
        }
    }
    ui->menu_dirty = 1;
    return 1;
}

/* The standard shortcuts with the user's changes over them. A damaged file, or
 * one that gives two commands the same key, leaves the standard ones. */
static int load_shortcuts(retro_window *ui)
{
    xx_shortcut defaults[COMMAND_COUNT];
    xx_shortcuts *list = NULL;
    char path[RETRO_CONFIG_PATH_SIZE];
    int okay;
    default_shortcuts(defaults);
    okay = shortcuts_path(ui, path, sizeof(path)) && xx_shortcuts_load(path, defaults, COMMAND_COUNT, &list) == XXFC_OK && install_shortcuts(ui, list);
    xx_shortcuts_destroy(list);
    if (okay) return 1;
    /* The bindings of the table, without a file. */
    xxwidgets_shortcut standard[COMMAND_COUNT];
    for (size_t i = 0; i < COMMAND_COUNT; ++i) {
        standard[i] = (xxwidgets_shortcut){commands[i].key, commands[i].action};
        snprintf(ui->keys[i], sizeof(ui->keys[i]), "%s", commands[i].key);
    }
    ui->menu_dirty = 1;
    ui->shortcuts_ignored = 1;
    return xxwidgets_window_set_shortcuts(ui->window, standard, COMMAND_COUNT) == XXWIDGETS_OK;
}

static int save_shortcuts(retro_window *ui, const xxwidgets_shortcut_edit *edits)
{
    xx_shortcut defaults[COMMAND_COUNT], chosen[COMMAND_COUNT];
    char path[RETRO_CONFIG_PATH_SIZE];
    default_shortcuts(defaults);
    for (size_t i = 0; i < COMMAND_COUNT; ++i) chosen[i] = (xx_shortcut){commands[i].name, edits[i].key};
    return shortcuts_path(ui, path, sizeof(path)) && xx_shortcuts_save(path, chosen, COMMAND_COUNT, defaults, COMMAND_COUNT) == XXFC_OK;
}

static void list_shortcuts(const retro_window *ui, xxwidgets_shortcut_edit *edits)
{
    for (size_t i = 0; i < COMMAND_COUNT; ++i) {
        edits[i].name = commands[i].label;
        edits[i].default_key = commands[i].key;
        memcpy(edits[i].key, ui->keys[i], sizeof(edits[i].key));
    }
}

/* Tools > Shortcuts Editor... */
static void shortcuts_dialog(retro_window *ui)
{
    xxwidgets_shortcut_edit edits[COMMAND_COUNT];
    int accepted = 0;
    release_input(ui);
    list_shortcuts(ui, edits);
    xxwidgets_status shown = xxwidgets_shortcuts_editor(ui->window, edits, COMMAND_COUNT, &accepted);
    if (shown != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(shown));
        return;
    }
    if (!accepted) return;
    if (save_shortcuts(ui, edits)) {
        ui->shortcuts_ignored = 0;
        status(ui, load_shortcuts(ui) && !ui->shortcuts_ignored ? "Shortcuts saved" : "Cannot apply the shortcuts");
    } else {
        /* Still good for this session. */
        xxwidgets_shortcut bindings[COMMAND_COUNT];
        for (size_t i = 0; i < COMMAND_COUNT; ++i) bindings[i] = (xxwidgets_shortcut){edits[i].key, commands[i].action};
        if (xxwidgets_window_set_shortcuts(ui->window, bindings, COMMAND_COUNT) == XXWIDGETS_OK) {
            for (size_t i = 0; i < COMMAND_COUNT; ++i) memcpy(ui->keys[i], edits[i].key, sizeof(ui->keys[i]));
            ui->menu_dirty = 1;
        }
        status(ui, "Cannot save the shortcuts; they last until the emulator closes");
    }
}

static int save_frame(const char *path, const xxemul_video_frame *frame,
                      const uint32_t *pixels, unsigned width, unsigned height)
{
    FILE *file = xxemul_fopen_utf8(path, "wb");
    if (!file) return 0;
    unsigned view_width = GUEST_VGA_WIDTH, view_height = GUEST_VGA_HEIGHT;
    unsigned aspect_width = frame->aspect_width ? frame->aspect_width : width;
    unsigned aspect_height = frame->aspect_height ? frame->aspect_height : height;
    if ((uint64_t)view_width * aspect_height > (uint64_t)view_height * aspect_width)
        view_width = (unsigned)((uint64_t)view_height * aspect_width / aspect_height);
    else
        view_height = (unsigned)((uint64_t)view_width * aspect_height / aspect_width);
    if (!view_width) view_width = 1;
    if (!view_height) view_height = 1;
    unsigned left = (GUEST_VGA_WIDTH - view_width) / 2;
    unsigned top = (GUEST_VGA_HEIGHT - view_height) / 2;
    int ok = fprintf(file, "P6\n%d %d\n255\n", GUEST_VGA_WIDTH, GUEST_VGA_HEIGHT) > 0;
    for (unsigned y = 0; ok && y < GUEST_VGA_HEIGHT; ++y) {
        unsigned char row[GUEST_VGA_WIDTH * 3];
        const uint32_t *source = y >= top && y < top + view_height
                               ? pixels + (size_t)((y - top) * height / view_height) * width : NULL;
        for (unsigned x = 0; x < GUEST_VGA_WIDTH; ++x) {
            uint32_t pixel = source && x >= left && x < left + view_width
                           ? source[(x - left) * width / view_width] : 0;
            row[x * 3] = (uint8_t)(pixel >> 16);
            row[x * 3 + 1] = (uint8_t)(pixel >> 8);
            row[x * 3 + 2] = (uint8_t)pixel;
        }
        ok = fwrite(row, 1, sizeof(row), file) == sizeof(row);
    }
    return fclose(file) == 0 && ok;
}

static int read_frame(retro_window *ui, xxemul_video_frame *frame)
{
    xxemul_status result = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_NATIVE) || defined(CX_RETRO_UNIVERSAL)
    if (ui->guest) result = guest_publish_video(ui->guest, ui->devices);
#endif
    if (result == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) result = retro_screen_publish(&ui->screen, ui->devices);
    return result == XXEMUL_STATUS_OK && xxemul_devices_get_frame(ui->devices, frame);
}

static int render_frame(retro_window *ui, const xxemul_video_frame *frame, unsigned *width, unsigned *height)
{
    if (xxemul_video_frame_output_size(frame, width, height) != XXEMUL_STATUS_OK) return 0;
    if (!*width || *height > SIZE_MAX / sizeof(*ui->pixels) / *width) return 0;
    size_t count = (size_t)*width * *height;
    if (count > ui->pixel_capacity) {
        uint32_t *pixels = realloc(ui->pixels, count * sizeof(*pixels));
        if (!pixels) return 0;
        ui->pixels = pixels;
        ui->pixel_capacity = count;
    }
    return xxemul_video_render_argb(frame, ui->pixels, *width, NULL, NULL) == XXEMUL_STATUS_OK;
}

/* The guest display as an image with square pixels: a frame such as 320x200
 * shown at 4:3 is enlarged, crisply, to 640x480. */
static xx_image_status capture_image(retro_window *ui, xx_image *image)
{
    xxemul_video_frame frame;
    unsigned width, height;
    guest_lock(ui);
    int captured = read_frame(ui, &frame);
    guest_unlock(ui);
    ui->dirty = ui->force_present = 1; /* ui->pixels no longer holds the shown frame */
    if (!captured || !render_frame(ui, &frame, &width, &height)) return XX_IMAGE_ERR_ARGUMENT;
    xx_image_status result = xx_image_create(image, width, height);
    if (result != XX_IMAGE_OK) return result;
    uint8_t *target = image->frames[0].rgba;
    for (size_t i = 0; i < (size_t)width * height; ++i, target += 4) {
        target[0] = (uint8_t)(ui->pixels[i] >> 16);
        target[1] = (uint8_t)(ui->pixels[i] >> 8);
        target[2] = (uint8_t)ui->pixels[i];
        target[3] = 255;
    }
    if (!frame.aspect_width || !frame.aspect_height) return XX_IMAGE_OK;
    uint64_t shown = (uint64_t)width * frame.aspect_height, square = (uint64_t)height * frame.aspect_width;
    uint64_t difference = shown > square ? shown - square : square - shown;
    if (difference * 100u <= square) return XX_IMAGE_OK; /* already square */
    uint32_t scale = width <= 400u ? 2u : 1u;
    uint32_t out_width = width * scale, out_height = height * scale;
    if (shown > square) out_height = (uint32_t)(((uint64_t)out_width * frame.aspect_height + frame.aspect_width / 2u) / frame.aspect_width);
    else out_width = (uint32_t)(((uint64_t)out_height * frame.aspect_width + frame.aspect_height / 2u) / frame.aspect_height);
    result = xxvis_resize(image, width * 4u, height * 4u, XXVIS_RESAMPLE_NEAREST);
    return result == XX_IMAGE_OK ? xxvis_resize(image, out_width, out_height, XXVIS_RESAMPLE_BOX) : result;
}

/* Write image to path; the extension selects the format, .png when there is none. */
static int save_image(const xx_image *image, const char *path, char *message, size_t message_size)
{
    size_t length = strlen(path), dot = length, size = 0;
    uint8_t *data = NULL;
    char *full = malloc(length + 5u);
    int ok = 0;
    if (!full) {
        snprintf(message, message_size, "Cannot save the screenshot. Out of memory");
        return 0;
    }
    strcpy(full, path);
    while (dot && path[dot - 1u] != '.' && path[dot - 1u] != '/' && path[dot - 1u] != '\\') --dot;
    if (!dot || path[dot - 1u] != '.') strcat(full, ".png");
    const xx_image_codec *codec = xx_image_codec_for_path(full);
    if (!codec || !xx_image_codec_can_save(codec)) {
        snprintf(message, message_size, "Cannot save a screenshot in this format. Use .png, .bmp or .jpg");
    } else {
        xx_image_save_options options;
        xx_image_save_options_init(&options);
        xx_image_status saved = xx_image_save_memory(image, codec, &options, &data, &size);
        if (saved != XX_IMAGE_OK) {
            snprintf(message, message_size, "Cannot save the screenshot. %s", xx_image_status_string(saved));
        } else {
            FILE *file = xxemul_fopen_utf8(full, "wb");
            ok = file && fwrite(data, 1, size, file) == size;
            if (file && fclose(file) != 0) ok = 0;
            snprintf(message, message_size, ok ? "Screenshot saved to %.500s" : "Cannot write %.500s", full);
        }
        xx_image_mem_free(data);
    }
    free(full);
    return ok;
}

/* File > Take Screenshot... The picture is taken first, so it
 * shows the guest as it was when the command was given. */
static void take_screenshot(retro_window *ui)
{
    xx_image image = {0};
    char message[600];
    char *path = NULL, *suggested = NULL;
    int accepted = 0;
    if (!ui->guest) {
        status(ui, "Open a guest program before taking a screenshot");
        return;
    }
    xx_image_status captured = capture_image(ui, &image);
    if (captured != XX_IMAGE_OK) {
        status(ui, "Cannot capture the guest display");
        xx_image_free(&image);
        return;
    }
    if (ui->program.path) {
        size_t length = strlen(ui->program.path), end = length;
        while (end && ui->program.path[end - 1u] != '.' && ui->program.path[end - 1u] != '/' && ui->program.path[end - 1u] != '\\') --end;
        if (end > 1u && ui->program.path[end - 1u] == '.') length = end - 1u;
        suggested = malloc(length + sizeof("-screenshot.png"));
        if (suggested) {
            memcpy(suggested, ui->program.path, length);
            strcpy(suggested + length, "-screenshot.png");
        }
    }
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_SAVE, "Save screenshot",
                                                    suggested ? suggested : "screenshot.png", &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
    } else if (accepted) {
        (void)save_image(&image, path, message, sizeof(message));
        status(ui, message);
    }
    free(suggested);
    free(path);
    xx_image_free(&image);
}

static int refresh(retro_window *ui)
{
    xxemul_video_frame frame;
    unsigned width, height;
    guest_lock(ui);
    if (!ui->dirty && !ui->force_present) {
        guest_unlock(ui);
        return 1;
    }
    int captured = read_frame(ui, &frame);
    int force = ui->force_present;
    ui->dirty = ui->screen.dirty = ui->force_present = 0;
    /* The published frame belongs to the GUI; the worker only changes guest memory. */
    guest_unlock(ui);
    if (!captured) return 0;
    if (!force && frame.generation == ui->displayed_generation) return 1;
    if (!render_frame(ui, &frame, &width, &height)) return 0;
    uint32_t *pixel = ui->pixels;
    for (size_t i = 0; i < (size_t)width * height; ++i, ++pixel) {
        uint32_t argb = *pixel;
        *pixel = (argb << 8) | (argb >> 24);
    }
    if (xxwidgets_display_set_frame(ui->canvas, width, height, frame.aspect_width, frame.aspect_height, ui->pixels) != XXWIDGETS_OK)
        return 0;
    ui->displayed_generation = frame.generation;
    return 1;
}

static size_t guest_batch(const retro_window *ui, size_t limit)
{
    return ui->remaining && ui->remaining < limit ? ui->remaining : limit;
}

static uint64_t advance_guest(retro_window *ui, size_t batch)
{
    guest_result old = ui->state;
    uint64_t executed = 0;
    deliver_input(ui);
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    if (!ui->files_dropped && ui->options->guest.drop_count &&
        guest_windows_drop_files(ui->guest, 8, 8, ui->options->guest.drop_files,
                                 ui->options->guest.drop_count) == XXEMUL_STATUS_OK)
        ui->files_dropped = 1;
#endif
    ui->state = retro_trace_run(&ui->trace, ui->guest, batch, &executed);
    if (executed || ui->screen.dirty || old != ui->state) ui->dirty = 1;
    if (ui->remaining) ui->remaining -= (size_t)executed;
    ui->speed_accum += executed;
    if (ui->state <= GUEST_WAITING && ui->options->max_steps && !ui->remaining) {
        ui->state = GUEST_FAILED;
        ui->limit_reached = 1;
    }
    return executed;
}

/* ---------------------------------------------------------------- Disassembly window */

#ifdef CX_RETRO_GUEST_CPU
/* Code-segment base of the current x86 segmented location, else zero. */
static uint64_t disasm_segment_base(xxemul *cpu)
{
    retro_disasm_line line;
    if (!retro_disasm_current(cpu, &line) && !line.size) return 0;
    return line.segmented ? line.address - line.pc : 0;
}
#endif

static xxwidgets_status disasm_load(void *user, uint64_t offset, size_t mode, xxwidgets_disasm_page *page)
{
#ifdef CX_RETRO_GUEST_CPU
    retro_window *ui = user;
    retro_disasm_page *data = ui->disasm_page;
    xxwidgets_status status = XXWIDGETS_OK;
    (void)mode;
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    if (!cpu || !data) {
        guest_unlock(ui);
        return XXWIDGETS_UNAVAILABLE;
    }
    uint64_t space = retro_disasm_space(cpu), base = disasm_segment_base(cpu);
    if (offset >= space) {
        guest_unlock(ui);
        return XXWIDGETS_INVALID_ARGUMENT;
    }
    size_t count = retro_disasm_forward(cpu, offset, offset >= base ? offset - base : offset, DISASM_PAGE_ROWS, data->lines);
    const char *symbol;
    uint64_t end = offset;
    size_t rows = 0;
    for (; rows < count; ++rows) {
        const retro_disasm_line *line = &data->lines[rows];
        size_t used = 0;
        if (line->size > 15u || line->size > space - end) break;
        int unreadable = !line->decoded && !strcmp(line->text, "(unreadable)");
        data->bytes[rows][0] = '\0';
        for (unsigned i = 0; i < line->size; ++i) {
            if (unreadable) used += (size_t)snprintf(data->bytes[rows] + used, sizeof(data->bytes[rows]) - used, "%s??", i ? " " : "");
            else used += (size_t)snprintf(data->bytes[rows] + used, sizeof(data->bytes[rows]) - used, "%s%02X", i ? " " : "", line->bytes[i]);
        }
        symbol = xxemul_symbol_name(cpu, line->address);
        if (line->segmented)
            snprintf(data->comments[rows], sizeof(data->comments[rows]), "%04X:%04llX%s%s%s", line->segment & 0xffffu, (unsigned long long)line->pc,
                     line->current ? "  <- current" : "", symbol ? "  " : "", symbol ? symbol : "");
        else
            snprintf(data->comments[rows], sizeof(data->comments[rows]), "%s%s%s", line->current ? "<- current" : "",
                     symbol && line->current ? "  " : "", symbol ? symbol : "");
        data->records[rows] = (xxwidgets_disasm_record){line->address, line->address, line->size, data->bytes[rows], line->text, data->comments[rows]};
        end += line->size;
    }
    if (!rows) status = XXWIDGETS_INVALID_ARGUMENT;
    page->file_size = space;
    page->offset = offset;
    page->next_offset = end;
    page->records = data->records;
    page->count = rows;
    page->arm = xxemul_get_arch(cpu) == XXEMUL_ARCH_ARM;
    guest_unlock(ui);
    return status;
#else
    (void)user;
    (void)offset;
    (void)mode;
    (void)page;
    return XXWIDGETS_UNAVAILABLE;
#endif
}

/* Shows the instructions around the current address. */
static void disasm_refresh(retro_window *ui)
{
    ui->disasm_refresh = 0;
    if (!ui->disasm) return;
#ifdef CX_RETRO_GUEST_CPU
    char offset[32] = {0};
    retro_disasm_line lines[DISASM_BEFORE + 1];
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    size_t count = cpu ? retro_disasm_window(cpu, DISASM_BEFORE, 0, lines, DISASM_BEFORE + 1) : 0;
    guest_unlock(ui);
    if (!count) return;
    snprintf(offset, sizeof(offset), "0x%llX", (unsigned long long)lines[0].address);
    (void)xxwidgets_disasm_browser_go_to(ui->disasm, offset);
#endif
}

static void disasm_close(retro_window *ui)
{
    ui->disasm_close = 0;
    if (ui->disasm) xxwidgets_disasm_browser_destroy(ui->disasm);
    if (ui->disasm_window) xxwidgets_widget_destroy(ui->disasm_window);
    ui->disasm = NULL;
    ui->disasm_window = NULL;
}

static int disasm_open(retro_window *ui)
{
    static const char *const modes[] = {"Guest CPU mode"};
    char title[128];
    xxwidgets_disasm_source source = {0};
    if (ui->disasm) {
        ui->disasm_refresh = 1;
        return 1;
    }
    if (!ui->guest) return 0;
    if (!ui->disasm_page && !(ui->disasm_page = calloc(1, sizeof(*ui->disasm_page)))) return 0;
    guest_lock(ui);
#ifdef CX_RETRO_GUEST_CPU
    xxemul *cpu = guest_cpu(ui->guest);
#else
    xxemul *cpu = NULL;
#endif
    source.file_size = cpu ? retro_disasm_space(cpu) : 1;
#ifdef CX_RETRO_GUEST_CPU
    if (cpu) {
        retro_disasm_line lines[DISASM_BEFORE + 1];
        if (retro_disasm_window(cpu, DISASM_BEFORE, 0, lines, DISASM_BEFORE + 1)) source.initial_offset = lines[0].address;
    }
#endif
    snprintf(title, sizeof(title), "%s", cpu ? retro_disasm_mode_name(cpu) : "No native CPU state for this guest");
    guest_unlock(ui);
    source.path = ui->program.path ? ui->program.path : "";
    source.description = title;
    source.mode_names = modes;
    source.mode_count = 1;
    source.load = disasm_load;
    source.user = ui;
    if (xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME " - Disassembly", (xxwidgets_rect){4, 4, 108, 32}, &ui->disasm_window) != XXWIDGETS_OK ||
        xxwidgets_window_set_minimum_size(ui->disasm_window, DISASM_MIN_COLUMNS, DISASM_MIN_ROWS) != XXWIDGETS_OK ||
        xxwidgets_disasm_browser_create(ui->disasm_window, (xxwidgets_rect){1, 1, 106, 30}, &source, &ui->disasm) != XXWIDGETS_OK) {
        disasm_close(ui);
        return 0;
    }
    ui->disasm_refresh = 1;
    return 1;
}

#ifdef CX_RETRO_GUEST_CPU
/* Compares the rows the Disassembly window shows with the shared view decoder. */
static int disasm_verify(retro_window *ui, size_t *rows)
{
    retro_disasm_line lines[DISASM_PAGE_ROWS];
    size_t count, shown = ui->disasm ? xxwidgets_disasm_browser_count(ui->disasm) : 0;
    int ok = shown != 0;
    *rows = shown;
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    count = cpu ? retro_disasm_window(cpu, DISASM_BEFORE, DISASM_PAGE_ROWS - DISASM_BEFORE - 1, lines, DISASM_PAGE_ROWS) : 0;
    guest_unlock(ui);
    for (size_t i = 0; ok && i < shown && i < count; ++i) {
        xxwidgets_disasm_record record;
        ok = xxwidgets_disasm_browser_get_record(ui->disasm, i, &record) == XXWIDGETS_OK && record.address == lines[i].address &&
             record.size == lines[i].size && !strcmp(record.instruction, lines[i].text) &&
             (strstr(record.comment, "<- current") != NULL) == (lines[i].current != 0);
    }
    return ok;
}
#endif

/* --disasm-file: open the window at the stop point and save the same view. */
static int disasm_save(retro_window *ui)
{
    size_t rows = 0;
    int ok;
    ui->disasm_saved = 1;
    if (!disasm_open(ui)) return 0;
    disasm_refresh(ui);
    guest_lock(ui);
    ok = retro_disasm_write_view(ui->guest, CX_RETRO_NAME, ui->options->disasm_path);
    guest_unlock(ui);
#ifdef CX_RETRO_GUEST_CPU
    if (ok) {
        int verified = disasm_verify(ui, &rows);
        FILE *file = xxemul_fopen_utf8(ui->options->disasm_path, "ab");
        ok = file && fprintf(file, "; Disassembly window rows: %zu, %s\n", rows, verified ? "match" : "MISMATCH") > 0;
        if (file && fclose(file) != 0) ok = 0;
        ok = ok && verified;
    }
#else
    (void)rows;
#endif
    return ok;
}

static void update_guest_status(retro_window *ui)
{
    char error[512] = {0};
    int exit_code = 0;
    guest_lock(ui);
    guest_result state = ui->state;
    if (state == ui->shown_state) {
        guest_unlock(ui);
        return;
    }
    if (state == GUEST_FAILED) {
        const char *message = ui->limit_reached ? "Guest instruction limit reached" : guest_error(ui->guest);
        snprintf(error, sizeof(error), "%s", message);
    } else if (state == GUEST_EXITED) {
        exit_code = guest_exit_code(ui->guest);
    }
    guest_unlock(ui);
    ui->shown_state = state;
    if (state == GUEST_FAILED) {
        ui->result = 2;
        status(ui, error);
    } else if (state == GUEST_EXITED) {
        char message[64];
        ui->result = exit_code;
        snprintf(message, sizeof(message), "Guest exited with status %d", ui->result);
        status(ui, message);
    } else {
        running_status(ui);
    }
    if (state >= GUEST_EXITED) {
        release_input(ui);
        (void)configure_input(ui);
        xxwidgets_widget_set_enabled(ui->pause, 0);
        ui->menu_dirty = 1;
        ui->disasm_refresh = 1;
        if (ui->options->disasm_path && !ui->disasm_saved && !disasm_save(ui)) {
            fprintf(stderr, CX_RETRO_NAME ": cannot save the Disassembly view to '%s'\n", ui->options->disasm_path);
            ui->result = 2;
        }
        if (ui->options->smoke) ui->closed = 1;
    }
}

#ifdef CX_HAS_GUEST_CLOCK
static uint64_t host_time_us(void)
{
#ifdef _WIN32
    LARGE_INTEGER count, frequency;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&count);
    return (uint64_t)(count.QuadPart / frequency.QuadPart * 1000000 + count.QuadPart % frequency.QuadPart * 1000000 / frequency.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

/* Run a machine with a clock of its own up to the host's time, for at most 20 ms
 * of it. Returns 1 when that was not enough. */
static int run_in_real_time(retro_window *ui)
{
    uint64_t guest = guest_time_us(ui->guest), start = host_time_us(), target;
    if (!ui->clock_guest || guest < ui->clock_guest || start - ui->clock_host > guest - ui->clock_guest + 200000u ||
        guest - ui->clock_guest > start - ui->clock_host + 200000u) { /* started, or was held up */
        ui->clock_guest = guest;
        ui->clock_host = start;
    }
    target = ui->clock_guest + (start - ui->clock_host);
    while (ui->state <= GUEST_WAITING && guest < target && host_time_us() - start < 20000u) {
        const uint64_t before = guest;
        (void)advance_guest(ui, guest_batch(ui, ui->clock_steps));
        guest = guest_time_us(ui->guest);
        ui->clock_steps = guest_clock_steps(ui->clock_steps, guest - before);
        if (guest <= before && ui->state != GUEST_RUNNING) { /* a DOS program that waits for a key: its time stands still */
            ui->clock_guest = 0;
#if defined(CX_RETRO_UNIVERSAL) && defined(CX_UI_AUDIO)
            if (ui->audio && target > guest) { /* but its sound goes on */
                guest_audio_idle(ui->guest, (size_t)guest_instructions_in(ui->guest, (target - guest) * XXEMUL_DOS_AUDIO_PIT_HZ / 1000000u));
                ui->clock_guest = guest;
                ui->clock_host = start;
            }
#endif
            return 0;
        }
    }
    return guest < target && ui->state <= GUEST_WAITING;
}
#endif

#ifdef CX_DOS_AUDIO_WORKER
/* Run the guest for the time the sound device needs, by the guest's clock: the time of a step changes on the way. */
static void run_sound_clocks(retro_window *ui, uint64_t clocks)
{
    const uint64_t begin = guest_time_us(ui->guest), need = clocks * 1000000u / XXEMUL_DOS_AUDIO_PIT_HZ + 1u, start = host_time_us();
    uint64_t now = begin;
    while (ui->state <= GUEST_WAITING && now - begin < need && now - begin < 20000u && host_time_us() - start < 4000u) {
        const uint64_t before = now;
        const size_t batch = guest_batch(ui, ui->clock_steps);
        const uint64_t executed = advance_guest(ui, batch);
        now = guest_time_us(ui->guest);
        ui->clock_steps = guest_clock_steps(ui->clock_steps, now - before);
        if (ui->state == GUEST_WAITING && executed < batch) { /* for a key: the guest's time stands still, the sound goes on */
            if (now - begin < need)
                guest_audio_idle(ui->guest, (size_t)guest_instructions_in(ui->guest, (need - (now - begin)) * XXEMUL_DOS_AUDIO_PIT_HZ / 1000000u));
            break;
        }
    }
}

static unsigned __stdcall run_worker(void *context)
{
    retro_window *ui = context;
    retro_worker *worker = &ui->worker;
    retro_audio *audio = retro_audio_create();
    worker->audio_ready = audio != NULL;
    SetEvent(worker->ready);
    if (!audio) return 0;

    int paused = 0;
    for (;;) {
        DWORD wait_ms = INFINITE;
        EnterCriticalSection(&worker->guest_lock);
        if (worker->stop) {
            LeaveCriticalSection(&worker->guest_lock);
            break;
        }
        if (worker->reset_audio) {
            retro_audio_drop(audio);
            worker->reset_audio = 0;
            paused = 0;
        }
        if (paused != ui->paused) {
            paused = ui->paused;
            retro_audio_pause(audio, paused);
        }
        retro_audio_set_volume(audio, ui->settings.volume, ui->settings.muted);
        /* With sound off the UI thread runs the guest unpaced by audio. */
        if (ui->guest && !paused && ui->program.enable_audio) {
            if (ui->state <= GUEST_WAITING) {
                const uint64_t clocks = retro_audio_missing_clocks(audio);
                size_t batch = ui->own_speed ? 0u : guest_batch(ui, 8192u);
                if (ui->own_speed) {
                    if (clocks == UINT64_MAX) (void)run_in_real_time(ui); /* no device: keep the host's time */
                    else if (clocks) run_sound_clocks(ui, clocks);
                }
                if (clocks != UINT64_MAX) {
                    const uint64_t instructions = clocks ? guest_instructions_in(ui->guest, clocks) : 0u;
                    if (instructions < batch) batch = (size_t)instructions;
                }
                if (batch) {
                    uint64_t executed = advance_guest(ui, batch);
                    if (ui->state == GUEST_WAITING && executed < batch)
                        guest_audio_idle(ui->guest, batch - (size_t)executed);
                }
            }
            retro_audio_pump(audio, ui->guest, ui->state >= GUEST_EXITED);
            wait_ms = ui->state <= GUEST_WAITING ? (retro_audio_needs_work(audio) ? 0u : 4u) : 16u;
        }
        LeaveCriticalSection(&worker->guest_lock);
        WaitForSingleObject(worker->wake, wait_ms);
    }
    retro_audio_destroy(audio);
    return 0;
}

static void close_worker_handles(retro_worker *worker)
{
    if (worker->thread) CloseHandle(worker->thread);
    if (worker->wake) CloseHandle(worker->wake);
    if (worker->ready) CloseHandle(worker->ready);
    DeleteCriticalSection(&worker->guest_lock);
    worker->thread = worker->wake = worker->ready = NULL;
}

static int start_worker(retro_window *ui)
{
    retro_worker *worker = &ui->worker;
    InitializeCriticalSection(&worker->guest_lock);
    worker->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    worker->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (worker->wake && worker->ready) {
        worker->thread = (HANDLE)_beginthreadex(NULL, 0, run_worker, ui, 0, NULL);
        if (worker->thread) {
            WaitForSingleObject(worker->ready, INFINITE);
            if (worker->audio_ready) return 1;
            WaitForSingleObject(worker->thread, INFINITE);
        }
    }
    close_worker_handles(worker);
    return 0;
}

static void stop_worker(retro_window *ui)
{
    retro_worker *worker = &ui->worker;
    if (!worker->thread) return;
    guest_lock(ui);
    worker->stop = 1;
    guest_unlock(ui);
    wake_guest(ui);
    WaitForSingleObject(worker->thread, INFINITE);
    close_worker_handles(worker);
}
#endif


static void toggle_pause(retro_window *ui)
{
    if (ui->shown_state > GUEST_WAITING) return;
    release_input(ui);
    guest_lock(ui);
    if (!ui->guest || ui->state > GUEST_WAITING) {
        guest_unlock(ui);
        return;
    }
    int paused = ui->paused = !ui->paused;
    guest_unlock(ui);
    wake_guest(ui);
    (void)configure_input(ui);
    xxwidgets_widget_set_text(ui->pause, paused ? "Resume" : "Pause");
    if (paused) status(ui, "Paused");
    else running_status(ui);
    if (paused) ui->disasm_refresh = 1;
}

/* Start or stop the instruction trace from the toolbar. Running the trace needs
 * no guest restart: the shared run loop (retro_trace_run) traces whenever the
 * trace is open, so this only opens/closes it under the guest lock. */
static void toggle_trace(retro_window *ui)
{
    if (ui->trace.enabled) {
        guest_lock(ui);
        retro_trace_close(&ui->trace);
        guest_unlock(ui);
        xxwidgets_widget_set_text(ui->trace_button, "Trace");
        status(ui, ui->trace.failed ? "Trace stopped (write error)" : "Trace stopped");
        return;
    }
    char *path = NULL;
    int accepted = 0;
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_SAVE,
                                                    "Save instruction trace", "trace.txt", &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) {
        free(path);
        return;
    }
    char error[512] = {0};
    guest_lock(ui);
    int ok = retro_trace_open(&ui->trace, UINT64_MAX, path, error, sizeof(error));
    if (ok) ui->trace.registers = 1;  /* the GUI trace always includes the register file */
    guest_unlock(ui);
    free(path);
    if (!ok) {
        status(ui, error);
        return;
    }
    xxwidgets_widget_set_text(ui->trace_button, "Stop Trace");
    status(ui, "Tracing instructions to the chosen file");
}

#ifdef CX_NATIVE_ANDROID
static void native_trace_hook(void *context, xxemul *cpu)
{
    (void)retro_trace_instruction((retro_trace *)context, cpu);
}
#endif

#ifdef CX_HAS_DISK_IMAGES
/* Pick a disk image, assign it the next free drive letter (A, B for floppies,
 * then D onward, never C: which models the host working directory), and (re)start
 * the guest so the mount takes effect. Mounts apply only at guest start. */
static void mount_image(retro_window *ui)
{
    static const char letters[] = "ABDEFGHIJKLMNOPQRSTUVWXYZ";
    char *path = NULL;
    int accepted = 0;
    char message[600];
    size_t slot = ui->program.image_count;
    char drive = 0;
    for (const char *letter = letters; !drive && *letter; ++letter) {
        drive = ui->program.mounts[*letter - 'A'] ? 0 : *letter; /* taken by a mounted folder */
        for (size_t i = 0; drive && i < slot; ++i)
            if (ui->program.images[i].drive == drive) drive = 0;
    }
    if (slot >= GUEST_MAX_IMAGE_MOUNTS || !drive) {
        status(ui, "No free drive letter for another image");
        return;
    }
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN,
                                                    "Mount disk image", NULL, &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) {
        free(path);
        return;
    }
    ui->image_paths[slot] = path;
    ui->program.images[slot].drive = drive;
    ui->program.images[slot].path = path;
    ui->program.images[slot].writable = 1;
    ui->program.image_count = slot + 1u;
    if (ui->program.path) {
        snprintf(message, sizeof(message), "Mounted %s as %c: (restarting guest)", path, drive);
        status(ui, message);
        start_guest(ui, NULL, NULL);
    } else {
        snprintf(message, sizeof(message), "%s will mount as %c: when a program is opened", path, drive);
        status(ui, message);
    }
}
#endif

#ifdef CX_RETRO_SAVE_STATE
/* Write the machine state of the loaded guest to path. The guest lock keeps the
 * audio worker from stepping the machine meanwhile. Fills message on failure. */
static int save_state_to(retro_window *ui, const char *path, char *message, size_t message_size)
{
    char detail[512] = {0};
    xxemul_status saved = XXEMUL_STATUS_INVALID_ARGUMENT;
    guest_lock(ui);
    if (ui->guest) saved = guest_save_state(ui->guest, path, detail, sizeof(detail));
    guest_unlock(ui);
    if (saved == XXEMUL_STATUS_OK) return 1;
    snprintf(message, message_size, "Cannot save the machine state. %.400s",
             !ui->guest ? "No guest is loaded" : detail[0] ? detail : xxemul_status_string(saved));
    return 0;
}

/* Replace the machine of the loaded guest with the state in path and let it run
 * on from there. A failed load changes nothing: the guest keeps running. */
static int load_state_from(retro_window *ui, const char *path, char *message, size_t message_size)
{
    char detail[512] = {0};
    xxemul_status loaded = XXEMUL_STATUS_INVALID_ARGUMENT;
    release_input(ui);
    guest_lock(ui);
    if (ui->guest) loaded = guest_load_state(ui->guest, path, detail, sizeof(detail));
    if (loaded == XXEMUL_STATUS_OK) {
        /* The restored machine may be anywhere, also past a guest exit: run it again. */
        apply_speed(ui, ui->guest); /* the saved machine may have had another */
        ui->state = ui->shown_state = GUEST_RUNNING;
        ui->remaining = ui->options->max_steps;
        ui->limit_reached = 0;
        ui->result = 0;
        ui->dirty = 1;
        ui->force_present = 1;
#ifdef CX_DOS_AUDIO_WORKER
        ui->worker.reset_audio = 1;
#endif
#ifdef CX_UI_AUDIO
        retro_audio_drop(ui->audio);
#endif
    }
    guest_unlock(ui);
    if (loaded != XXEMUL_STATUS_OK) {
        snprintf(message, message_size, "Cannot load the machine state. %.400s",
                 !ui->guest ? "No guest is loaded" : detail[0] ? detail : xxemul_status_string(loaded));
        return 0;
    }
    wake_guest(ui);
    (void)configure_input(ui);
    xxwidgets_widget_set_text(ui->pause, ui->paused ? "Resume" : "Pause");
    xxwidgets_widget_set_enabled(ui->pause, 1);
    ui->disasm_refresh = 1;
    ui->disasm_saved = 0;
    ui->menu_dirty = 1;
    return 1;
}

/* File > Save State... / Load State...: pick the
 * state file, defaulting to one beside the program. */
static void state_dialog(retro_window *ui, int saving)
{
    char message[600];
    char *path = NULL, *suggested = NULL;
    int accepted = 0;
    if (!ui->guest) {
        status(ui, saving ? "Open a guest program before saving its state" : "Open a guest program before loading a state");
        return;
    }
    if (ui->program.path) {
        size_t size = strlen(ui->program.path) + 8u;
        suggested = malloc(size);
        if (suggested) snprintf(suggested, size, "%s.xst", ui->program.path);
    }
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, saving ? XXWIDGETS_FILE_DIALOG_SAVE : XXWIDGETS_FILE_DIALOG_OPEN,
                                                    saving ? "Save machine state" : "Load machine state",
                                                    suggested ? suggested : "state.xst", &path, &accepted);
    free(suggested);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted) {
        free(path);
        return;
    }
    if (saving ? save_state_to(ui, path, message, sizeof(message)) : load_state_from(ui, path, message, sizeof(message)))
        snprintf(message, sizeof(message), saving ? "Machine state saved to %.500s" : "Machine state loaded from %.500s", path);
    status(ui, message);
    free(path);
}
#endif

/* Smoke-test geometry check: the canvas and every toolbar control must sit
 * inside the client area with no two controls overlapping. Catches layout
 * regressions such as a control left unplaced at its creation rect. */
static int smoke_frame(xxwidgets_widget *widget, int cw, int ch, xxwidgets_rect *out)
{
    if (xxwidgets_widget_get_native_frame(widget, out) != XXWIDGETS_OK) return 0;
    return out->width > 0 && out->height > 0 && out->x >= 0 && out->y >= 0 &&
           out->x + out->width <= cw && out->y + out->height <= ch;
}

static int smoke_overlap(xxwidgets_rect a, xxwidgets_rect b)
{
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

/* Toggle fullscreen on then off and confirm the client area grows to cover the
 * monitor and returns to its exact prior size. A backend without fullscreen
 * (UNAVAILABLE, e.g. the terminal) passes without the toggle. */
static int smoke_check_fullscreen(retro_window *ui)
{
    int w0, h0, w1, h1, w2, h2;
    xxwidgets_status s;
    if (xxwidgets_window_get_client_size(ui->window, &w0, &h0) != XXWIDGETS_OK) return 0;
    s = xxwidgets_window_set_fullscreen(ui->window, 1);
    if (s == XXWIDGETS_UNAVAILABLE) return 1;
    if (s != XXWIDGETS_OK) return 0;
    if (xxwidgets_window_get_client_size(ui->window, &w1, &h1) != XXWIDGETS_OK) return 0;
    if (w1 < w0 || h1 < h0) return 0; /* fullscreen must not shrink the client */
    if (xxwidgets_window_set_fullscreen(ui->window, 0) != XXWIDGETS_OK) return 0;
    if (xxwidgets_window_get_client_size(ui->window, &w2, &h2) != XXWIDGETS_OK) return 0;
    return w2 == w0 && h2 == h0; /* restored to the exact prior client size */
}

static int smoke_check_controls(retro_window *ui)
{
    xxwidgets_widget *row[6];
    xxwidgets_rect frames[6], canvas;
    int cw, ch;
    size_t count = 0, i, j;
    if (xxwidgets_window_get_client_size(ui->window, &cw, &ch) != XXWIDGETS_OK) return 0;
    if (!smoke_frame(ui->canvas, cw, ch, &canvas) || canvas.width < GUEST_VGA_WIDTH || canvas.height < GUEST_VGA_HEIGHT) return 0;
    row[count++] = ui->open;
    row[count++] = ui->restart;
    row[count++] = ui->pause;
    row[count++] = ui->disasm_button;
    row[count++] = ui->trace_button;
    row[count++] = ui->args_edit;
    for (i = 0; i < count; ++i)
        if (!smoke_frame(row[i], cw, ch, &frames[i])) return 0;
    for (i = 0; i < count; ++i)
        for (j = i + 1; j < count; ++j)
            if (smoke_overlap(frames[i], frames[j])) return 0;
    return 1;
}

/* ---------------------------------------------------------------- Options dialog */

/* Options > CPU speed. DOSBox-style pacing target in guest instructions per
 * millisecond; 0 runs as fast as the host allows (the default, unchanged
 * behaviour). Honoured by the GUI run loop below, like --cycles on the CLI. */
#if defined(CX_NATIVE_ATARIST)
static const size_t cycles_values[] = {0u, 3000u, 5000u, 10000u};
static const char *const cycles_labels[] = {"8 MHz (as in the Atari ST)", "16 MHz", "32 MHz", "64 MHz"};
enum { CYCLES_COUNT = 4 };
#else
static const size_t cycles_values[] = {0u, 100000u, 50000u, 20000u, 10000u, 5000u, 3000u, 1000u};
static const char *const cycles_labels[] = {
#if defined(CX_RETRO_DOS)
    "Automatic (3000; protected mode 12000)",
#elif defined(CX_RETRO_UNIVERSAL)
    "Automatic",
#else
    "Maximum (full speed)",
#endif
    "100000", "50000", "20000", "10000", "5000", "3000", "1000"};
enum { CYCLES_COUNT = 8 };
#endif

static int cycles_catalog_index(size_t cycles)
{
    for (int i = 0; i < CYCLES_COUNT; ++i)
        if (cycles_values[i] == cycles) return i;
    return 0;
}

/* Monotonic millisecond clock and sleep for the GUI run loop's cycle pacing
 * (a GUI-local copy of the terminal frontend's helpers). */
static uint64_t retro_gui_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static void retro_gui_sleep_ms(unsigned milliseconds)
{
    if (!milliseconds) return;
#ifdef _WIN32
    Sleep(milliseconds);
#else
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000u;
    delay.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    nanosleep(&delay, NULL);
#endif
}

#ifdef CX_RETRO_DOS
/* Options > Memory (DOS). Conventional memory the machine reports and makes
 * available to programs; 0 keeps the 640 KiB default. Smaller sizes help a few
 * older programs that misbehave with a full 640 KiB free. */
static const int ram_values[] = {0, 600, 580, 560, 512};
static const char *const ram_labels[] = {"640 KB (default)", "600 KB", "580 KB", "560 KB", "512 KB"};
enum { RAM_COUNT = 5 };

static int ram_catalog_index(int kib)
{
    for (int i = 0; i < RAM_COUNT; ++i)
        if (ram_values[i] == kib) return i;
    return 0;
}

static const char *const adapter_names[] = {"CGA", "EGA", "VGA"};
static const int adapter_values[] = {XXEMUL_VIDEO_ADAPTER_CGA, XXEMUL_VIDEO_ADAPTER_EGA, XXEMUL_VIDEO_ADAPTER_VGA};
enum { ADAPTER_COUNT = 3 };

static int adapter_index(int adapter)
{
    for (int i = 0; i < ADAPTER_COUNT; ++i)
        if (adapter_values[i] == adapter) return i;
    return -1;
}
#endif

#ifdef CX_HAS_WINDOWS_VERSION
static const char *const windows_version_labels[WINDOWS_VERSION_COUNT] = {
    "Windows 10, all functions (default)", "Windows 95 (32-bit programs)", "Windows 98 (32-bit programs)", "Windows XP", "Windows 7", "Windows 10", "Windows 11"};
static const char *const windows_dep_labels[WINDOWS_DEP_COUNT] = {"Auto, as Windows does (default)", "Off, data can run as code", "On for every program"};

static int windows_effective(const retro_window *ui)
{
    return ui->windows_session >= 0 ? ui->windows_session : ui->settings.windows;
}

static int dep_effective(const retro_window *ui)
{
    return ui->dep_session >= 0 ? ui->dep_session : ui->settings.dep;
}
#endif

/* One "key=value" setting, as stored in the options file: cpu=<cdisasm id>,
 * adapter=cga|ega|vga, sound=0|1, windows=win95|...|win11. Unknown keys and bad values are ignored. */
static void settings_parse(retro_settings *settings, const char *text)
{
#ifdef CX_HAS_ATARI
    if (!strncmp(text, "tos=", 4)) snprintf(settings->tos, sizeof(settings->tos), "%s", text + 4);
    else if (!strncmp(text, "mono=", 5)) settings->mono = text[5] == '1' && !text[6];
    else
#endif
    if (!strncmp(text, "cpu=", 4)) {
        char *end = NULL;
        unsigned long id = strtoul(text + 4, &end, 0);
        if (end != text + 4 && !*end && id <= UINT32_MAX) settings->cpu_id = (uint32_t)id;
    } else if (!strncmp(text, "sound=", 6)) {
        if ((text[6] == '0' || text[6] == '1') && !text[7]) settings->sound = text[6] - '0';
    } else if (!strncmp(text, "cycles=", 7)) {
        if (!strcmp(text + 7, "max")) settings->cycles = 0u;
        else {
            char *end = NULL;
            unsigned long value = strtoul(text + 7, &end, 10);
            if (end != text + 7 && !*end) settings->cycles = (size_t)value;
        }
#ifdef CX_HAS_WINDOWS_VERSION
    } else if (!strncmp(text, "windows=", 8)) {
        xxemul_windows_version version;
        if (windows_version_parse(text + 8, &version)) settings->windows = (int)version;
    } else if (!strncmp(text, "dep=", 4)) {
        xxemul_windows_dep dep;
        if (windows_dep_parse(text + 4, &dep)) settings->dep = (int)dep;
#endif
    } else if (!strncmp(text, "volume=", 7)) {
        char *vend = NULL;
        long vvalue = strtol(text + 7, &vend, 10);
        if (vend != text + 7 && !*vend && vvalue >= 0 && vvalue <= 100) settings->volume = (int)vvalue;
    } else if (!strncmp(text, "muted=", 6)) {
        if ((text[6] == '0' || text[6] == '1') && !text[7]) settings->muted = text[6] - '0';
#ifdef CX_RETRO_DOS
    } else if (!strncmp(text, "ram=", 4)) {
        char *end = NULL;
        long value = strtol(text + 4, &end, 10);
        if (end != text + 4 && !*end && value >= 0 && value <= 640) settings->ram_kib = (int)value;
    } else if (!strncmp(text, "adapter=", 8)) {
        for (int i = 0; i < ADAPTER_COUNT; ++i) {
            const char *name = adapter_names[i], *value = text + 8;
            while (*name && *value && (*name | 0x20) == (*value | 0x20)) ++name, ++value;
            if (!*name && !*value) settings->adapter = adapter_values[i];
        }
#endif
    }
}

#ifdef CX_RETRO_RECENT
/* A smoke test leaves the user's options alone unless it names its own folder. */
static int settings_persist(const retro_window *ui)
{
    return !ui->options->smoke || getenv("CX_RETRO_SMOKE_SETTINGS") != NULL;
}

static void settings_load(retro_window *ui)
{
    char path[RETRO_CONFIG_PATH_SIZE], line[700];
    FILE *file;
    if (!config_path(path, sizeof(path), "options")) return;
    file = xxemul_fopen_utf8(path, "r");
    if (!file) return;
    while (fgets(line, sizeof(line), file)) {
        size_t length = strlen(line);
        while (length && (line[length - 1] == '\n' || line[length - 1] == '\r' || line[length - 1] == ' ')) line[--length] = '\0';
        settings_parse(&ui->settings, line);
    }
    fclose(file);
#ifdef CX_NATIVE_ATARIST
    if (cycles_catalog_index(ui->settings.cycles) == 0) ui->settings.cycles = 0u; /* a speed from before the list was in MHz */
#endif
}

static void settings_save(const retro_window *ui)
{
    char path[RETRO_CONFIG_PATH_SIZE];
    FILE *file;
    if (!config_path(path, sizeof(path), "options")) return;
    file = xxemul_fopen_utf8(path, "w");
    if (!file) return;
    if (ui->settings.cpu_id) fprintf(file, "cpu=%lu\n", (unsigned long)ui->settings.cpu_id);
    fprintf(file, "cycles=%zu\n", ui->settings.cycles);
#ifdef CX_HAS_WINDOWS_VERSION
    if (ui->settings.windows) fprintf(file, "windows=%s\n", windows_version_names[ui->settings.windows]);
    if (ui->settings.dep) fprintf(file, "dep=%s\n", windows_dep_names[ui->settings.dep]);
#endif
    fprintf(file, "volume=%d\n", ui->settings.volume);
    fprintf(file, "muted=%d\n", ui->settings.muted != 0);
#ifdef CX_HAS_ATARI
    if (ui->settings.tos[0]) fprintf(file, "tos=%s\n", ui->settings.tos);
    if (ui->settings.mono) fputs("mono=1\n", file);
#endif
#ifdef CX_RETRO_DOS
    if (adapter_index(ui->settings.adapter) >= 0) fprintf(file, "adapter=%s\n", adapter_names[adapter_index(ui->settings.adapter)]);
    fprintf(file, "sound=%d\n", ui->settings.sound != 0);
    if (ui->settings.ram_kib > 0) fprintf(file, "ram=%d\n", ui->settings.ram_kib);
#endif
    fclose(file);
}
#endif

/* Volume Up / Down / Mute from the Audio menu. The level is kept for every
 * emulator; it reaches the host mixer only where audio output exists. */
static void adjust_volume(retro_window *ui, int action)
{
    char text[64];
    if (action == MUTE) {
        ui->settings.muted = !ui->settings.muted;
    } else {
        int level = ui->settings.volume + (action == VOLUME_UP ? 10 : -10);
        ui->settings.volume = level < 0 ? 0 : level > 100 ? 100 : level;
        ui->settings.muted = 0; /* changing the level unmutes */
    }
#ifdef CX_UI_AUDIO
    if (ui->audio) retro_audio_set_volume(ui->audio, ui->settings.volume, ui->settings.muted);
#endif
    if (ui->settings.muted) snprintf(text, sizeof(text), "Sound muted");
    else snprintf(text, sizeof(text), "Volume %d%%", ui->settings.volume);
    status(ui, text);
#ifdef CX_RETRO_RECENT
    if (!ui->options->smoke) settings_save(ui);
#endif
}

#ifdef CX_RETRO_DOS
/* Sound needs the audio worker (a host audio device). */
static int sound_available(const retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    return ui->worker.thread != NULL;
#else
    (void)ui;
    return 0;
#endif
}
#endif

static int worker_runs_guest(const retro_window *ui)
{
#ifdef CX_DOS_AUDIO_WORKER
    return ui->worker.thread && ui->program.enable_audio;
#else
    (void)ui;
    return 0;
#endif
}

/* Copy the settings a backend honors at guest_open into the guest options.
 * The CPU model is applied by start_guest (apply_cpu). */
static void settings_to_program(retro_window *ui)
{
#ifdef CX_RETRO_DOS
    guest_lock(ui);
    ui->program.video_adapter_set = adapter_index(ui->settings.adapter) >= 0;
    ui->program.video_adapter = ui->program.video_adapter_set ? ui->settings.adapter : 0;
    ui->program.enable_audio = ui->settings.sound && sound_available(ui);
    ui->program.conventional_kib_set = ui->settings.ram_kib > 0;
    ui->program.conventional_kib = (uint16_t)(ui->settings.ram_kib > 0 ? ui->settings.ram_kib : 0);
    guest_unlock(ui);
#elif defined(CX_HAS_WINDOWS_VERSION)
    ui->program.windows_version = (xxemul_windows_version)windows_effective(ui);
    ui->program.windows_dep = (xxemul_windows_dep)dep_effective(ui);
#else
    (void)ui;
#endif
}

#ifdef CX_HAS_ATARI
/* Keep the machine chosen in the Atari ST menu and start the program again on it. */
static void atari_machine_changed(retro_window *ui)
{
    ui->settings.mono = ui->program.monochrome;
    ui->menu_dirty = 1;
#ifdef CX_RETRO_RECENT
    if (!ui->options->smoke) settings_save(ui);
#endif
    if (ui->program.path) start_guest(ui, NULL, NULL);
}

/* What the file dialog of a menu command returned; takes the path over. */
static int atari_file_chosen(retro_window *ui, int action, char *path)
{
    char message[700];
    if (action == TOS_ROM) {
        const int fits = strlen(path) < sizeof(ui->settings.tos);
        if (fits) {
            strcpy(ui->settings.tos, path);
            ui->program.tos_rom = ui->settings.tos;
            atari_machine_changed(ui);
        } else status(ui, "The path of the ROM image is too long");
        free(path);
        return fits;
    }
    const unsigned drive = action == DISK_B;
    guest_lock(ui);
    int inserted = !ui->guest || guest_insert_disk(ui->guest, drive, path);
    guest_unlock(ui);
    if (inserted) snprintf(message, sizeof(message), "Disk in drive %c: %s", (int)('A' + drive), path);
    else snprintf(message, sizeof(message), "Cannot use %s as a disk of this guest", path);
    status(ui, message);
    if (inserted && (drive || !ui->guest)) { /* a restart starts from the first disk again */
        free(ui->disk_paths[drive]);
        ui->disk_paths[drive] = path;
        ui->program.floppies[drive][0] = path;
        ui->program.floppy_count[drive] = 1;
    } else free(path);
    return inserted;
}

static void atari_action(retro_window *ui, int action)
{
    char *path = NULL;
    int accepted = 0;
    if (action == MONITOR) {
        ui->program.monochrome = !ui->program.monochrome;
        atari_machine_changed(ui);
        return;
    }
    if (action == TOS_BUILT_IN) {
        ui->settings.tos[0] = '\0';
        ui->program.tos_rom = NULL;
        atari_machine_changed(ui);
        return;
    }
    release_input(ui);
    xxwidgets_status dialog = xxwidgets_file_dialog(ui->window, XXWIDGETS_FILE_DIALOG_OPEN,
                                                    action == TOS_ROM ? "TOS ROM image" : action == DISK_A ? "Disk for drive A" : "Disk for drive B",
                                                    NULL, &path, &accepted);
    if (dialog != XXWIDGETS_OK) {
        status(ui, xxwidgets_status_string(dialog));
        return;
    }
    if (!accepted || !path) {
        free(path);
        return;
    }
    (void)atari_file_chosen(ui, action, path);
}

/* CX_RETRO_SMOKE_ATARI in a smoke test: menu commands separated by semicolons,
 * "MONITOR", "BUILTIN", "TOS=FILE", "A=IMAGE" or "B=IMAGE". A "!" before a file
 * command says that it has to fail. */
static int smoke_atari(retro_window *ui)
{
    const char *next = getenv("CX_RETRO_SMOKE_ATARI");
    int okay = 1;
    while (okay && next && *next) {
        char item[1200], *path;
        const size_t length = strcspn(next, ";");
        if (length >= sizeof(item)) return 0;
        memcpy(item, next, length);
        item[length] = '\0';
        next += length + (next[length] == ';');
        const int fails = item[0] == '!';
        const char *command = item + fails, *file = strchr(command, '=');
        if (!strcmp(command, "MONITOR")) {
            const int before = ui->program.monochrome;
            atari_action(ui, MONITOR);
            okay = ui->program.monochrome == !before && ui->guest != NULL;
        } else if (!strcmp(command, "BUILTIN")) {
            atari_action(ui, TOS_BUILT_IN);
            okay = !ui->program.tos_rom && ui->guest != NULL;
        } else {
            const int action = !strncmp(command, "TOS=", 4) ? TOS_ROM : !strncmp(command, "A=", 2) ? DISK_A : !strncmp(command, "B=", 2) ? DISK_B : 0;
            if (!action || !file || !(path = malloc(strlen(file + 1) + 1u))) return 0;
            strcpy(path, file + 1);
            okay = atari_file_chosen(ui, action, path) && (action != TOS_ROM || ui->guest != NULL);
            if (fails) okay = !okay;
        }
        if (!okay) fprintf(stderr, CX_RETRO_NAME ": '%s' failed\n", item);
    }
    return okay;
}

#endif


static int options_add(retro_window *ui, retro_options_dialog *dialog, xxwidgets_kind kind, const char *text,
                       xxwidgets_rect frame, xxwidgets_widget **out)
{
    xxwidgets_widget *widget = NULL;
    if (dialog->control_count >= OPTIONS_MAX_CONTROLS) return 0;
    if (xxwidgets_widget_create(ui->app, dialog->window, kind, text, (xxwidgets_rect){1, (int)dialog->control_count, 20, 1}, &widget) != XXWIDGETS_OK ||
        xxwidgets_widget_set_frame(widget, frame) != XXWIDGETS_OK) return 0;
    dialog->controls[dialog->control_count++] = widget;
    if (out) *out = widget;
    return 1;
}

/* Build the Options window: section titles on the left margin, their controls
 * indented below, then the note and OK / Cancel. Sections that do not apply to
 * this emulator are left out and the window is sized to what remains. */
static int options_build(retro_window *ui, retro_options_dialog *dialog, int hidden)
{
    enum { WIDTH = 440, LEFT = 16, INDENT = 28, FIELD = 176, ROW = 26, TITLE = 20, GAP = 14, BUTTON = 92 };
    const char *labels[OPTIONS_MAX_CPUS];
    uint32_t current = 0;
    xxemul_arch arch = ui->cpu_arch;
    int y = 12, can_choose = 0, field_width = WIDTH - LEFT - FIELD;
    xxwidgets_status created;

#ifdef CX_RETRO_GUEST_CPU
    guest_lock(ui);
    xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
    if (cpu) {
        arch = xxemul_get_arch(cpu);
        current = xxemul_get_cpu(cpu);
    }
    guest_unlock(ui);
    can_choose = 1;
#endif
    if (!current) current = ui->settings.cpu_id;
    dialog->cpu_count = arch ? xxemul_cpu_catalog(arch, &dialog->cpus) : 0u;
    if (dialog->cpu_count > OPTIONS_MAX_CPUS) dialog->cpu_count = OPTIONS_MAX_CPUS;
    dialog->cpu_index = -1;
    for (size_t i = 0; i < dialog->cpu_count; ++i) {
        labels[i] = dialog->cpus[i].name;
        if (dialog->cpus[i].cpu_id == current) dialog->cpu_index = (int)i;
    }

    /* A smoke test keeps the window off the screen. */
    xxwidgets_app_set_create_hidden(ui->app, hidden);
    created = xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME " - Options", (xxwidgets_rect){8, 5, 56, 16}, &dialog->window);
    xxwidgets_app_set_create_hidden(ui->app, 0);
    if (created != XXWIDGETS_OK) return 0;

    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "CPU", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Model:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->cpu_combo)) return 0;
    if (dialog->cpu_count) {
        if (xxwidgets_combobox_set_items(dialog->cpu_combo, labels, dialog->cpu_count) != XXWIDGETS_OK ||
            xxwidgets_widget_set_value(dialog->cpu_combo, dialog->cpu_index) != XXWIDGETS_OK) return 0;
    } else {
        static const char *const none[] = {"Open a program to list its CPU models"};
        if (xxwidgets_combobox_set_items(dialog->cpu_combo, none, 1) != XXWIDGETS_OK) return 0;
    }
    /* A single model, or a backend whose CPU core is not exposed, is shown for information. */
    xxwidgets_widget_set_enabled(dialog->cpu_combo, can_choose && dialog->cpu_count > 1);
    y += ROW + 4;
    /* CPU speed (pacing). Applies to every emulator; takes effect live. */
    dialog->cycles_index = cycles_catalog_index(ui->settings.cycles);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Speed:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->cycles_combo) ||
        xxwidgets_combobox_set_items(dialog->cycles_combo, cycles_labels, CYCLES_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->cycles_combo, dialog->cycles_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;

#ifdef CX_RETRO_DOS
    {
        xxemul_machine_profile profile;
        int adapter = ui->settings.adapter;
#ifdef CX_RETRO_GUEST_CPU
        guest_lock(ui);
        if (ui->guest && xxemul_get_machine_profile(guest_cpu(ui->guest), &profile) == XXEMUL_STATUS_OK) adapter = (int)profile.video_adapter;
        guest_unlock(ui);
#endif
        if (adapter < 0) {
            xxemul_machine_profile_default(&profile);
            adapter = (int)profile.video_adapter;
        }
        dialog->adapter_index = adapter_index(adapter);
        dialog->sound = ui->settings.sound != 0;
    }
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Display", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Graphics adapter:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->adapter_combo) ||
        xxwidgets_combobox_set_items(dialog->adapter_combo, adapter_names, ADAPTER_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->adapter_combo, dialog->adapter_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Sound", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_CHECKBOX, "Sound", (xxwidgets_rect){INDENT, y, WIDTH - LEFT - INDENT, ROW}, &dialog->sound_check) ||
        xxwidgets_widget_set_value(dialog->sound_check, dialog->sound) != XXWIDGETS_OK) return 0;
    xxwidgets_widget_set_enabled(dialog->sound_check, sound_available(ui));
    y += ROW + GAP;
    /* Memory: conventional RAM the DOS machine offers (<= 640 KiB). */
    dialog->ram_index = ram_catalog_index(ui->settings.ram_kib);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Memory", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Conventional:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->ram_combo) ||
        xxwidgets_combobox_set_items(dialog->ram_combo, ram_labels, RAM_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->ram_combo, dialog->ram_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;
#endif
#ifdef CX_HAS_WINDOWS_VERSION
    /* The Windows whose version numbers and system functions a program sees. */
    dialog->windows_index = windows_effective(ui);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Windows", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + 4;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Version:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->windows_combo) ||
        xxwidgets_combobox_set_items(dialog->windows_combo, windows_version_labels, WINDOWS_VERSION_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->windows_combo, dialog->windows_index) != XXWIDGETS_OK) return 0;
    y += ROW + 6;
    /* Data Execution Prevention: whether data pages can run as code. */
    dialog->dep_index = dep_effective(ui);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "DEP:", (xxwidgets_rect){INDENT, y, FIELD - INDENT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, field_width, ROW}, &dialog->dep_combo) ||
        xxwidgets_combobox_set_items(dialog->dep_combo, windows_dep_labels, WINDOWS_DEP_COUNT) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->dep_combo, dialog->dep_index) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;
#endif

    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Changes restart the running program.", (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, NULL)) return 0;
    y += TITLE + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_BUTTON, "OK", (xxwidgets_rect){WIDTH - LEFT - 2 * BUTTON - 8, y, BUTTON, ROW}, &dialog->ok) ||
        !options_add(ui, dialog, XXWIDGETS_BUTTON, "Cancel", (xxwidgets_rect){WIDTH - LEFT - BUTTON, y, BUTTON, ROW}, &dialog->cancel)) return 0;
    y += ROW + 12;
    return xxwidgets_window_set_minimum_frame(dialog->window, WIDTH, y) == XXWIDGETS_OK &&
           xxwidgets_widget_set_frame(dialog->window, (xxwidgets_rect){0, 0, WIDTH, y}) == XXWIDGETS_OK;
}

/* Take over what OK accepted; a changed setting restarts the guest, the only
 * point where a CPU model, a display adapter or the sound device can change. */
static void options_accept(retro_window *ui, const retro_options_dialog *dialog, int cpu_index, int cycles_index,
                           int adapter, int sound, int ram, int windows, int dep)
{
    int changed = 0;      /* needs a guest restart (CPU, adapter, sound, RAM). */
    int soft_changed = 0; /* persisted but applied live (CPU speed). */
    if (cpu_index >= 0 && (size_t)cpu_index < dialog->cpu_count && cpu_index != dialog->cpu_index) {
        ui->settings.cpu_id = dialog->cpus[cpu_index].cpu_id;
        changed = 1;
    }
    if (cycles_index >= 0 && cycles_index < CYCLES_COUNT && cycles_values[cycles_index] != ui->settings.cycles) {
        ui->settings.cycles = cycles_values[cycles_index];
        soft_changed = 1;
        guest_lock(ui);
        apply_speed(ui, ui->guest);
        guest_unlock(ui);
    }
#ifdef CX_RETRO_DOS
    if (adapter >= 0 && adapter < ADAPTER_COUNT && adapter != dialog->adapter_index) {
        ui->settings.adapter = adapter_values[adapter];
        changed = 1;
    }
    if ((sound != 0) != dialog->sound) {
        ui->settings.sound = sound != 0;
        changed = 1;
    }
    if (ram >= 0 && ram < RAM_COUNT && ram_values[ram] != ui->settings.ram_kib) {
        ui->settings.ram_kib = ram_values[ram];
        changed = 1;
    }
#else
    (void)adapter;
    (void)sound;
    (void)ram;
#endif
#ifdef CX_HAS_WINDOWS_VERSION
    if (windows >= 0 && windows < WINDOWS_VERSION_COUNT && windows != dialog->windows_index) {
        ui->settings.windows = windows;
        ui->windows_session = -1;
        changed = 1;
    }
    if (dep >= 0 && dep < WINDOWS_DEP_COUNT && dep != dialog->dep_index) {
        ui->settings.dep = dep;
        ui->dep_session = -1;
        changed = 1;
    }
#else
    (void)windows;
    (void)dep;
#endif
    if (!changed && !soft_changed) return;
#ifdef CX_RETRO_RECENT
    if (settings_persist(ui)) settings_save(ui);
#endif
    if (!changed) return; /* CPU speed alone: the run loop reads it live, no restart. */
    settings_to_program(ui);
    if (ui->program.path) start_guest(ui, NULL, NULL);
    else status(ui, "The new options apply when a program is opened");
}

static void options_destroy(retro_window *ui, retro_options_dialog *dialog, int modal)
{
    ui->dialog = NULL;
    if (!dialog->window) return;
    if (modal) (void)xxwidgets_window_set_modality(dialog->window, NULL, XXWIDGETS_MODELESS);
    (void)xxwidgets_widget_destroy(dialog->window);
}

/* Tools > Options: modal over the emulator window; the settings change only on OK. */
static int options_dialog(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    int cpu_index = -1, cycles_index = -1, adapter = -1, sound = 0, ram = -1, windows = -1, dep = -1, modal = 0, ok;
    release_input(ui);
    ui->dialog = &dialog;
    ok = options_build(ui, &dialog, 0) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK);
    if (ok) (void)xxwidgets_widget_focus(dialog.ok);
    while (ok && !dialog.done) {
        ok = xxwidgets_app_poll(ui->app, 30) == XXWIDGETS_OK;
        if (ok) (void)refresh(ui); /* the guest display stays live behind the dialog */
    }
    if (ok && dialog.accepted) {
        (void)xxwidgets_widget_get_value(dialog.cpu_combo, &cpu_index);
        if (dialog.cycles_combo) (void)xxwidgets_widget_get_value(dialog.cycles_combo, &cycles_index);
        if (dialog.adapter_combo) (void)xxwidgets_widget_get_value(dialog.adapter_combo, &adapter);
        if (dialog.sound_check) (void)xxwidgets_widget_get_value(dialog.sound_check, &sound);
        if (dialog.ram_combo) (void)xxwidgets_widget_get_value(dialog.ram_combo, &ram);
        if (dialog.windows_combo) (void)xxwidgets_widget_get_value(dialog.windows_combo, &windows);
        if (dialog.dep_combo) (void)xxwidgets_widget_get_value(dialog.dep_combo, &dep);
    }
    options_destroy(ui, &dialog, modal);
    if (!ok) status(ui, "Cannot show the Options window");
    else if (dialog.accepted) options_accept(ui, &dialog, cpu_index, cycles_index, adapter, sound, ram, windows, dep);
    return ok;
}

/* Smoke test of the Options dialog: build it off screen, modal as in use,
 * and check that every section this emulator has is there, with each control
 * inside the window, none overlapping, and the lists filled and preselected.
 * It then closes as Cancel does. The environment variable
 * CX_RETRO_SMOKE_OPTIONS scripts the OK path instead: space-separated
 * "cpu=<id>", "adapter=cga|ega|vga", "sound=0|1", "windows=win95|..." and "dep=auto|off|on" are entered into the
 * controls and accepted (which restarts the guest), and "list" prints the
 * dialog's contents to stderr. A smoke test
 * reads and writes the options file only with CX_RETRO_SMOKE_SETTINGS. */
static int smoke_check_options(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    xxwidgets_rect frames[OPTIONS_MAX_CONTROLS];
    const char *script = getenv("CX_RETRO_SMOKE_OPTIONS");
    retro_settings wanted = {0};
    int cw = 0, ch = 0, cpu_index = -1, cycles_index = -1, adapter = -1, sound = 0, ram = -1, windows = -1, dep = -1, modal = 0, accept = 0, list = 0, ok;
    wanted.cycles = (size_t)-1; /* sentinel: the script did not request a CPU speed */
    wanted.adapter = -1;
    wanted.sound = -1;
    wanted.ram_kib = -1;
    wanted.windows = -1;
    wanted.dep = -1;
    ui->dialog = &dialog;
    ok = options_build(ui, &dialog, 1) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK) &&
         xxwidgets_app_poll(ui->app, 0) == XXWIDGETS_OK && !dialog.done &&
         xxwidgets_window_get_client_size(dialog.window, &cw, &ch) == XXWIDGETS_OK;
    for (size_t i = 0; ok && i < dialog.control_count; ++i) ok = smoke_frame(dialog.controls[i], cw, ch, &frames[i]);
    for (size_t i = 0; ok && i < dialog.control_count; ++i)
        for (size_t j = i + 1; ok && j < dialog.control_count; ++j) ok = !smoke_overlap(frames[i], frames[j]);
    /* CPU section: the list is the engine's catalog and the running CPU is selected. */
    ok = ok && dialog.ok && dialog.cancel && dialog.cpu_combo &&
         xxwidgets_combobox_count(dialog.cpu_combo) == (dialog.cpu_count ? dialog.cpu_count : 1u) &&
         xxwidgets_widget_get_value(dialog.cpu_combo, &cpu_index) == XXWIDGETS_OK && cpu_index == (dialog.cpu_count ? dialog.cpu_index : 0);
    if (RETRO_DEFAULT_ARCH) ok = ok && dialog.cpu_count >= 1u;
#ifdef CX_RETRO_GUEST_CPU
    if (ui->guest && guest_cpu(ui->guest)) ok = ok && dialog.cpu_index >= 0;
#endif
    /* CPU speed: present in every emulator, the full catalog, preselected. */
    ok = ok && dialog.cycles_combo &&
         xxwidgets_combobox_count(dialog.cycles_combo) == (size_t)CYCLES_COUNT &&
         xxwidgets_widget_get_value(dialog.cycles_combo, &cycles_index) == XXWIDGETS_OK && cycles_index == dialog.cycles_index;
#ifdef CX_RETRO_DOS
    ok = ok && dialog.adapter_combo && dialog.sound_check && dialog.ram_combo && dialog.cpu_count > 1u &&
         xxwidgets_combobox_count(dialog.adapter_combo) == (size_t)ADAPTER_COUNT &&
         xxwidgets_widget_get_value(dialog.adapter_combo, &adapter) == XXWIDGETS_OK && adapter == dialog.adapter_index && adapter >= 0 &&
         xxwidgets_widget_get_value(dialog.sound_check, &sound) == XXWIDGETS_OK && sound == dialog.sound &&
         xxwidgets_combobox_count(dialog.ram_combo) == (size_t)RAM_COUNT &&
         xxwidgets_widget_get_value(dialog.ram_combo, &ram) == XXWIDGETS_OK && ram == dialog.ram_index;
#else
    ok = ok && !dialog.adapter_combo && !dialog.sound_check && !dialog.ram_combo;
#endif
#ifdef CX_HAS_WINDOWS_VERSION
    ok = ok && dialog.windows_combo && xxwidgets_combobox_count(dialog.windows_combo) == (size_t)WINDOWS_VERSION_COUNT &&
         xxwidgets_widget_get_value(dialog.windows_combo, &windows) == XXWIDGETS_OK && windows == dialog.windows_index &&
         dialog.dep_combo && xxwidgets_combobox_count(dialog.dep_combo) == (size_t)WINDOWS_DEP_COUNT &&
         xxwidgets_widget_get_value(dialog.dep_combo, &dep) == XXWIDGETS_OK && dep == dialog.dep_index;
#else
    ok = ok && !dialog.windows_combo && !dialog.dep_combo;
#endif
    if (ok && script) {
        char text[256], *token = text;
        snprintf(text, sizeof(text), "%s", script);
        while (*token) {
            char *end = token;
            while (*end && *end != ' ') ++end;
            if (*end) *end++ = '\0';
            if (!strcmp(token, "list")) list = 1;
            else settings_parse(&wanted, token);
            token = end;
        }
        if (list) {
            fprintf(stderr, "Options dialog: %d x %d, %zu controls\n", cw, ch, dialog.control_count);
            for (size_t i = 0; i < dialog.cpu_count; ++i)
                fprintf(stderr, "  CPU %s%s (cpu=%lu)\n", (int)i == dialog.cpu_index ? "* " : "  ", dialog.cpus[i].name, (unsigned long)dialog.cpus[i].cpu_id);
            fprintf(stderr, "  CPU speed: %s\n", cycles_labels[dialog.cycles_index]);
#ifdef CX_HAS_WINDOWS_VERSION
            for (int i = 0; i < WINDOWS_VERSION_COUNT; ++i) fprintf(stderr, "  Windows %s%s\n", i == dialog.windows_index ? "* " : "  ", windows_version_labels[i]);
            for (int i = 0; i < WINDOWS_DEP_COUNT; ++i) fprintf(stderr, "  DEP %s%s\n", i == dialog.dep_index ? "* " : "  ", windows_dep_labels[i]);
#endif
#ifdef CX_RETRO_DOS
            for (int i = 0; i < ADAPTER_COUNT; ++i) fprintf(stderr, "  Adapter %s%s\n", i == dialog.adapter_index ? "* " : "  ", adapter_names[i]);
            fprintf(stderr, "  Sound: %s%s\n", dialog.sound ? "on" : "off", sound_available(ui) ? "" : " (no audio device in a smoke test)");
            fprintf(stderr, "  Conventional memory: %s\n", ram_labels[dialog.ram_index]);
#endif
        }
        if (wanted.cpu_id) {
            int index = -1;
            for (size_t i = 0; i < dialog.cpu_count; ++i)
                if (dialog.cpus[i].cpu_id == wanted.cpu_id) index = (int)i;
            ok = index >= 0 && xxwidgets_widget_set_value(dialog.cpu_combo, index) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.cycles != (size_t)-1) {
            ok = xxwidgets_widget_set_value(dialog.cycles_combo, cycles_catalog_index(wanted.cycles)) == XXWIDGETS_OK;
            accept = 1;
        }
#ifdef CX_HAS_WINDOWS_VERSION
        if (ok && wanted.windows >= 0) {
            ok = xxwidgets_widget_set_value(dialog.windows_combo, wanted.windows) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.dep >= 0) {
            ok = xxwidgets_widget_set_value(dialog.dep_combo, wanted.dep) == XXWIDGETS_OK;
            accept = 1;
        }
#endif
#ifdef CX_RETRO_DOS
        if (ok && adapter_index(wanted.adapter) >= 0) {
            ok = xxwidgets_widget_set_value(dialog.adapter_combo, adapter_index(wanted.adapter)) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.sound >= 0) {
            ok = xxwidgets_widget_set_value(dialog.sound_check, wanted.sound) == XXWIDGETS_OK;
            accept = 1;
        }
        if (ok && wanted.ram_kib >= 0) {
            ok = xxwidgets_widget_set_value(dialog.ram_combo, ram_catalog_index(wanted.ram_kib)) == XXWIDGETS_OK;
            accept = 1;
        }
#endif
        if (ok && accept) {
            ok = xxwidgets_widget_get_value(dialog.cpu_combo, &cpu_index) == XXWIDGETS_OK;
            if (ok && dialog.cycles_combo) ok = xxwidgets_widget_get_value(dialog.cycles_combo, &cycles_index) == XXWIDGETS_OK;
            if (ok && dialog.adapter_combo) ok = xxwidgets_widget_get_value(dialog.adapter_combo, &adapter) == XXWIDGETS_OK;
            if (ok && dialog.sound_check) ok = xxwidgets_widget_get_value(dialog.sound_check, &sound) == XXWIDGETS_OK;
            if (ok && dialog.ram_combo) ok = xxwidgets_widget_get_value(dialog.ram_combo, &ram) == XXWIDGETS_OK;
            if (ok && dialog.windows_combo) ok = xxwidgets_widget_get_value(dialog.windows_combo, &windows) == XXWIDGETS_OK;
            if (ok && dialog.dep_combo) ok = xxwidgets_widget_get_value(dialog.dep_combo, &dep) == XXWIDGETS_OK;
        }
    }
    options_destroy(ui, &dialog, modal);
    if (ok && accept) {
        options_accept(ui, &dialog, cpu_index, cycles_index, adapter, sound, ram, windows, dep);
        if (list) {
#ifdef CX_RETRO_GUEST_CPU
            xxemul *cpu = ui->guest ? guest_cpu(ui->guest) : NULL;
            const char *name = cpu ? xxemul_cpu_name(xxemul_get_cpu(cpu)) : NULL;
            fprintf(stderr, "After OK: guest %s, CPU %s\n", ui->guest ? "restarted" : "not running", name ? name : "(unknown)");
#endif
#if defined(CX_RETRO_DOS) && defined(CX_RETRO_GUEST_CPU)
            xxemul_machine_profile profile;
            if (ui->guest && xxemul_get_machine_profile(guest_cpu(ui->guest), &profile) == XXEMUL_STATUS_OK && adapter_index((int)profile.video_adapter) >= 0)
                fprintf(stderr, "After OK: adapter %s\n", adapter_names[adapter_index((int)profile.video_adapter)]);
#endif
        }
    }
    return ok;
}

#ifdef CX_HAS_FOLDER_MOUNTS
/* ---------------------------------------------------------------- Mount Folder dialog */

/* Is there anything in the guest at this drive already? */
static int mount_slot_taken(const retro_window *ui, guest_mount_style style, size_t slot)
{
    (void)style;
    if (ui->program.mounts[slot]) return 1;
#ifdef CX_HAS_DISK_IMAGES /* CP/M serves its image as A: whatever the letter */
    for (size_t i = 0; style != GUEST_MOUNTS_CPM && i < ui->program.image_count; ++i)
        if (ui->program.images[i].drive == (char)('A' + slot)) return 1;
#endif
    return 0;
}

static int folder_exists(const char *path)
{
#ifdef _WIN32
    wchar_t wide[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096)) return 0;
    DWORD attributes = GetFileAttributesW(wide);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
#endif
}

/* One line for the folder, one for the guest drive; only free drives are listed. */
static int mount_folder_build(retro_window *ui, retro_options_dialog *dialog, int hidden)
{
    enum { WIDTH = 520, LEFT = 16, FIELD = 84, ROW = 26, TITLE = 20, GAP = 14, BUTTON = 92 };
    const guest_mount_style style = GUEST_MOUNT_STYLE(&ui->program);
    char names[GUEST_MOUNT_SLOTS][32];
    const char *labels[GUEST_MOUNT_SLOTS];
    int y = 16;
    for (size_t slot = 0; slot < GUEST_MOUNT_SLOTS; ++slot) {
        if (!guest_mount_valid(style, slot) || mount_slot_taken(ui, style, slot)) continue;
        guest_mount_name(style, slot, names[dialog->slot_count], sizeof(names[0]));
        labels[dialog->slot_count] = names[dialog->slot_count];
        dialog->slots[dialog->slot_count++] = slot;
    }
    if (!dialog->slot_count) return 0;
    xxwidgets_app_set_create_hidden(ui->app, hidden);
    xxwidgets_status created = xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME " - Mount Folder as Disk",
                                                       (xxwidgets_rect){8, 5, 64, 10}, &dialog->window);
    xxwidgets_app_set_create_hidden(ui->app, 0);
    if (created != XXWIDGETS_OK) return 0;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Folder:", (xxwidgets_rect){LEFT, y, FIELD - LEFT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_EDIT, "", (xxwidgets_rect){FIELD, y, WIDTH - FIELD - LEFT - BUTTON - 8, ROW}, &dialog->folder_edit) ||
        !options_add(ui, dialog, XXWIDGETS_BUTTON, "Browse...", (xxwidgets_rect){WIDTH - LEFT - BUTTON, y, BUTTON, ROW}, &dialog->browse)) return 0;
    y += ROW + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Disk:", (xxwidgets_rect){LEFT, y, FIELD - LEFT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_COMBOBOX, "", (xxwidgets_rect){FIELD, y, 150, ROW}, &dialog->drive_combo) ||
        xxwidgets_combobox_set_items(dialog->drive_combo, labels, dialog->slot_count) != XXWIDGETS_OK ||
        xxwidgets_widget_set_value(dialog->drive_combo, 0) != XXWIDGETS_OK) return 0;
    y += ROW + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL,
                     ui->program.path ? "Mounting restarts the running program." : "The disk appears when a program is opened.",
                     (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, &dialog->note)) return 0;
    y += TITLE + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_BUTTON, "OK", (xxwidgets_rect){WIDTH - LEFT - 2 * BUTTON - 8, y, BUTTON, ROW}, &dialog->ok) ||
        !options_add(ui, dialog, XXWIDGETS_BUTTON, "Cancel", (xxwidgets_rect){WIDTH - LEFT - BUTTON, y, BUTTON, ROW}, &dialog->cancel)) return 0;
    y += ROW + 14;
    return xxwidgets_window_set_minimum_frame(dialog->window, WIDTH, y) == XXWIDGETS_OK &&
           xxwidgets_widget_set_frame(dialog->window, (xxwidgets_rect){0, 0, WIDTH, y}) == XXWIDGETS_OK;
}

/* What the dialog holds: an owned folder path and the slot, or NULL when the
 * folder does not exist. */
static char *mount_folder_read(const retro_options_dialog *dialog, size_t *slot)
{
    char text[4096], *start = text, *path;
    size_t required = 0, length;
    int index = -1;
    if (xxwidgets_widget_get_text(dialog->folder_edit, text, sizeof(text), &required) != XXWIDGETS_OK ||
        xxwidgets_widget_get_value(dialog->drive_combo, &index) != XXWIDGETS_OK ||
        index < 0 || (size_t)index >= dialog->slot_count) return NULL;
    length = strlen(text);
    while (length && (text[length - 1u] == ' ' || text[length - 1u] == '"')) text[--length] = '\0';
    while (*start == ' ' || *start == '"') ++start; /* a path pasted with quotes */
    if (!*start || !folder_exists(start)) return NULL;
    path = malloc(strlen(start) + 1u);
    if (!path) return NULL;
    strcpy(path, start);
    *slot = dialog->slots[index];
    return path;
}

/* Take over path as the folder at slot and restart the guest, which reads its
 * mounts only when it starts. A mount the guest refuses is dropped again. */
static int mount_folder_accept(retro_window *ui, size_t slot, char *path)
{
    char name[32], message[600];
    int had_guest = ui->guest != NULL;
    ui->mount_paths[slot] = path;
    ui->program.mounts[slot] = path;
    if (ui->program.path) start_guest(ui, NULL, NULL);
    if (had_guest && !ui->guest) {
        ui->program.mounts[slot] = NULL;
        start_guest(ui, NULL, NULL);
        snprintf(message, sizeof(message), "Cannot mount the folder %.500s", path);
        ui->mount_paths[slot] = NULL;
        free(path);
        status(ui, message);
        return 0;
    }
    if (ui->program.path && !ui->guest) return 0; /* keep the loader's own message */
    guest_mount_name(GUEST_MOUNT_STYLE(&ui->program), slot, name, sizeof(name));
    snprintf(message, sizeof(message), ui->program.path ? "Mounted %.500s as %s" : "%.500s will be mounted as %s when a program is opened", path, name);
    status(ui, message);
    return 1;
}

/* File > Mount Folder as Disk... */
static void mount_folder_dialog(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    char *path = NULL;
    size_t slot = 0;
    int modal = 0, ok;
    release_input(ui);
    ui->dialog = &dialog;
    ok = mount_folder_build(ui, &dialog, 0) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK);
    if (ok) (void)xxwidgets_widget_focus(dialog.folder_edit);
    while (ok && !dialog.done) {
        ok = xxwidgets_app_poll(ui->app, 30) == XXWIDGETS_OK;
        if (ok) (void)refresh(ui);
        if (ok && dialog.browsing) {
            char current[4096] = {0}, *chosen = NULL;
            size_t required = 0;
            int accepted = 0;
            dialog.browsing = 0;
            (void)xxwidgets_widget_get_text(dialog.folder_edit, current, sizeof(current), &required);
            if (xxwidgets_file_dialog(dialog.window, XXWIDGETS_FILE_DIALOG_FOLDER, "Choose a folder to mount",
                                      folder_exists(current) ? current : NULL, &chosen, &accepted) == XXWIDGETS_OK && accepted)
                (void)xxwidgets_widget_set_text(dialog.folder_edit, chosen);
            free(chosen);
        }
        if (ok && dialog.accepted && !(path = mount_folder_read(&dialog, &slot))) {
            dialog.done = dialog.accepted = 0;
            (void)xxwidgets_widget_set_text(dialog.note, "Choose an existing folder.");
            (void)xxwidgets_widget_focus(dialog.folder_edit);
        }
    }
    int no_drives = !dialog.slot_count;
    options_destroy(ui, &dialog, modal);
    if (no_drives) status(ui, "No free disk for another folder");
    else if (!ok) status(ui, "Cannot show the Mount Folder window");
    if (ok && path) (void)mount_folder_accept(ui, slot, path);
    else free(path);
}

/* Smoke test: every control of the dialog is inside the window and apart, only
 * free drives are listed, a missing folder is refused. CX_RETRO_SMOKE_MOUNT
 * "X=DIR" fills the dialog in and accepts it. */
static int smoke_check_mount_folder(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    xxwidgets_rect frames[OPTIONS_MAX_CONTROLS];
    const guest_mount_style style = GUEST_MOUNT_STYLE(&ui->program);
    const char *wanted = getenv("CX_RETRO_SMOKE_MOUNT"), *directory = NULL;
    char *path = NULL;
    size_t slot = 0;
    int modal = 0, cw = 0, ch = 0, ok;
    ui->dialog = &dialog;
    ok = mount_folder_build(ui, &dialog, 1) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK) &&
         xxwidgets_app_poll(ui->app, 0) == XXWIDGETS_OK && !dialog.done &&
         xxwidgets_window_get_client_size(dialog.window, &cw, &ch) == XXWIDGETS_OK;
    for (size_t i = 0; ok && i < dialog.control_count; ++i) ok = smoke_frame(dialog.controls[i], cw, ch, &frames[i]);
    for (size_t i = 0; ok && i < dialog.control_count; ++i)
        for (size_t j = i + 1; ok && j < dialog.control_count; ++j) ok = !smoke_overlap(frames[i], frames[j]);
    for (size_t i = 0; ok && i < dialog.slot_count; ++i)
        ok = guest_mount_valid(style, dialog.slots[i]) && !mount_slot_taken(ui, style, dialog.slots[i]);
    ok = ok && xxwidgets_combobox_count(dialog.drive_combo) == dialog.slot_count &&
         xxwidgets_widget_set_text(dialog.folder_edit, "no such folder / here") == XXWIDGETS_OK &&
         !mount_folder_read(&dialog, &slot);
    if (ok && wanted) {
        int chosen = guest_mount_parse(style, wanted, &directory), index = -1;
        for (size_t i = 0; i < dialog.slot_count; ++i)
            if (chosen >= 0 && dialog.slots[i] == (size_t)chosen) index = (int)i;
        ok = index >= 0 && xxwidgets_widget_set_text(dialog.folder_edit, directory) == XXWIDGETS_OK &&
             xxwidgets_widget_set_value(dialog.drive_combo, index) == XXWIDGETS_OK &&
             (path = mount_folder_read(&dialog, &slot)) != NULL && slot == (size_t)chosen;
    }
    options_destroy(ui, &dialog, modal);
    if (ok && path) return mount_folder_accept(ui, slot, path);
    free(path);
    return ok;
}
#endif

static void remove_shortcuts_file(const char *path)
{
#ifdef _WIN32
    wchar_t wide[1400];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 1400)) (void)_wremove(wide);
#else
    (void)remove(path);
#endif
}

/* Smoke test: every command has a shortcut of its own, and a change made in the
 * editor's list survives saving and loading. CX_RETRO_SMOKE_SHORTCUTS=1 also
 * leaves the editor open on the screen until it is closed. */
static int smoke_check_shortcuts(retro_window *ui)
{
    xxwidgets_shortcut_edit edits[COMMAND_COUNT];
    char path[RETRO_CONFIG_PATH_SIZE];
    int action = 0, okay = xxwidgets_window_shortcut_count(ui->window) == COMMAND_COUNT && !ui->shortcuts_ignored;
    for (size_t i = 0; okay && i < COMMAND_COUNT; ++i) okay = !strcmp(ui->keys[i], commands[i].key);
    list_shortcuts(ui, edits);
    strcpy(edits[0].key, "Ctrl+Shift+F9");
    strcpy(edits[COMMAND_COUNT - 1u].key, "");
    okay = okay && shortcuts_path(ui, path, sizeof(path)) && save_shortcuts(ui, edits) && load_shortcuts(ui) && !ui->shortcuts_ignored &&
           xxwidgets_window_shortcut_count(ui->window) == COMMAND_COUNT - 1u && !strcmp(ui->keys[0], "Ctrl+Shift+F9") &&
           xxwidgets_window_find_shortcut(ui->window, XXWIDGETS_KEY_F1 + 8, XXWIDGETS_MOD_CTRL | XXWIDGETS_MOD_SHIFT, &action) && action == commands[0].action &&
           !xxwidgets_window_find_shortcut(ui->window, XXWIDGETS_KEY_F1 + 10, 0, &action) && rebuild_menu(ui);
    remove_shortcuts_file(path);
    okay = okay && load_shortcuts(ui) && xxwidgets_window_shortcut_count(ui->window) == COMMAND_COUNT && rebuild_menu(ui);
    if (okay && getenv("CX_RETRO_SMOKE_SHORTCUTS")) shortcuts_dialog(ui);
    remove_shortcuts_file(path);
    return okay;
}

/* Build the Open with Arguments window: a program field with a Browse button,
 * an arguments field, a note, then Start / Cancel. Prefilled with the current
 * program and the toolbar Args field so the choice carries over. */
static int open_args_build(retro_window *ui, retro_options_dialog *dialog, int hidden)
{
    enum { WIDTH = 560, LEFT = 16, FIELD = 100, ROW = 26, TITLE = 20, GAP = 14, BUTTON = 92 };
    char args[1024] = {0};
    int y = 16;
    xxwidgets_app_set_create_hidden(ui->app, hidden);
    xxwidgets_status created = xxwidgets_widget_create(ui->app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME " - Open with Arguments",
                                                       (xxwidgets_rect){8, 5, 64, 10}, &dialog->window);
    xxwidgets_app_set_create_hidden(ui->app, 0);
    if (created != XXWIDGETS_OK) return 0;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Program:", (xxwidgets_rect){LEFT, y, FIELD - LEFT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_EDIT, ui->program.path ? ui->program.path : "",
                     (xxwidgets_rect){FIELD, y, WIDTH - FIELD - LEFT - BUTTON - 8, ROW}, &dialog->run_prog_edit) ||
        !options_add(ui, dialog, XXWIDGETS_BUTTON, "Browse...", (xxwidgets_rect){WIDTH - LEFT - BUTTON, y, BUTTON, ROW}, &dialog->browse))
        return 0;
    y += ROW + GAP;
    if (ui->args_edit) (void)xxwidgets_widget_get_text(ui->args_edit, args, sizeof(args), NULL);
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Arguments:", (xxwidgets_rect){LEFT, y, FIELD - LEFT - 8, ROW}, NULL) ||
        !options_add(ui, dialog, XXWIDGETS_EDIT, args, (xxwidgets_rect){FIELD, y, WIDTH - FIELD - LEFT - 8, ROW}, &dialog->run_args_edit))
        return 0;
    y += ROW + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_LABEL, "Choose a program and optional command-line arguments, then Start.",
                     (xxwidgets_rect){LEFT, y, WIDTH - 2 * LEFT, TITLE}, &dialog->note))
        return 0;
    y += TITLE + GAP;
    if (!options_add(ui, dialog, XXWIDGETS_BUTTON, "Start", (xxwidgets_rect){WIDTH - LEFT - 2 * BUTTON - 8, y, BUTTON, ROW}, &dialog->ok) ||
        !options_add(ui, dialog, XXWIDGETS_BUTTON, "Cancel", (xxwidgets_rect){WIDTH - LEFT - BUTTON, y, BUTTON, ROW}, &dialog->cancel))
        return 0;
    y += ROW + 14;
    return xxwidgets_window_set_minimum_frame(dialog->window, WIDTH, y) == XXWIDGETS_OK &&
           xxwidgets_widget_set_frame(dialog->window, (xxwidgets_rect){0, 0, WIDTH, y}) == XXWIDGETS_OK;
}

/* File > Open with Arguments...: modal over the emulator window. Start runs the
 * chosen program with the typed arguments, reusing the toolbar Args field so the
 * existing argv plumbing is shared. */
static void open_args_dialog(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    char *path = NULL;
    int modal = 0, ok;
    release_input(ui);
    ui->dialog = &dialog;
    ok = open_args_build(ui, &dialog, 0) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK);
    if (ok) (void)xxwidgets_widget_focus(dialog.run_prog_edit);
    while (ok && !dialog.done) {
        ok = xxwidgets_app_poll(ui->app, 30) == XXWIDGETS_OK;
        if (ok) (void)refresh(ui); /* the guest display stays live behind the dialog */
        if (ok && dialog.browsing) {
            char current[4096] = {0}, *chosen = NULL;
            size_t required = 0;
            int accepted = 0;
            dialog.browsing = 0;
            (void)xxwidgets_widget_get_text(dialog.run_prog_edit, current, sizeof(current), &required);
            if (xxwidgets_file_dialog(dialog.window, XXWIDGETS_FILE_DIALOG_OPEN, "Choose a program",
                                      current[0] ? current : NULL, &chosen, &accepted) == XXWIDGETS_OK && accepted)
                (void)xxwidgets_widget_set_text(dialog.run_prog_edit, chosen);
            free(chosen);
        }
        if (ok && dialog.accepted) {
            char prog[4096] = {0}, args[1024] = {0}, *start = prog;
            size_t length;
            (void)xxwidgets_widget_get_text(dialog.run_prog_edit, prog, sizeof(prog), NULL);
            while (*start == ' ' || *start == '\t') ++start;
            length = strlen(start);
            while (length && (start[length - 1] == ' ' || start[length - 1] == '\t' || start[length - 1] == '\r' || start[length - 1] == '\n'))
                start[--length] = '\0';
            if (!length) {
                dialog.done = dialog.accepted = 0;
                (void)xxwidgets_widget_set_text(dialog.note, "Enter a program to run.");
                (void)xxwidgets_widget_focus(dialog.run_prog_edit);
            } else {
                (void)xxwidgets_widget_get_text(dialog.run_args_edit, args, sizeof(args), NULL);
                if (ui->args_edit) (void)xxwidgets_widget_set_text(ui->args_edit, args);
                path = malloc(length + 1u);
                if (path) memcpy(path, start, length + 1u);
            }
        }
    }
    options_destroy(ui, &dialog, modal);
    if (ok && path) open_program(ui, path); /* takes ownership of path */
    else free(path);
    if (!ok) status(ui, "Cannot show the Open with Arguments window");
}

/* Smoke test: the Open with Arguments controls sit inside the window and apart,
 * and both fields accept text. It does not start a guest. */
static int smoke_check_open_args(retro_window *ui)
{
    retro_options_dialog dialog = {0};
    xxwidgets_rect frames[OPTIONS_MAX_CONTROLS];
    int modal = 0, cw = 0, ch = 0, ok;
    ui->dialog = &dialog;
    ok = open_args_build(ui, &dialog, 1) &&
         (modal = xxwidgets_window_set_modality(dialog.window, ui->window, XXWIDGETS_WINDOW_MODAL) == XXWIDGETS_OK) &&
         xxwidgets_app_poll(ui->app, 0) == XXWIDGETS_OK && !dialog.done &&
         xxwidgets_window_get_client_size(dialog.window, &cw, &ch) == XXWIDGETS_OK;
    for (size_t i = 0; ok && i < dialog.control_count; ++i) ok = smoke_frame(dialog.controls[i], cw, ch, &frames[i]);
    for (size_t i = 0; ok && i < dialog.control_count; ++i)
        for (size_t j = i + 1; ok && j < dialog.control_count; ++j) ok = !smoke_overlap(frames[i], frames[j]);
    ok = ok && xxwidgets_widget_set_text(dialog.run_prog_edit, "C:\\SAMPLE.EXE") == XXWIDGETS_OK &&
         xxwidgets_widget_set_text(dialog.run_args_edit, "-x 1") == XXWIDGETS_OK;
    options_destroy(ui, &dialog, modal);
    return ok;
}

int retro_gui_run(const retro_options *options)
{
    retro_window ui = {0};
    ui.settings.volume = 100;
#ifdef CX_RETRO_SAVE_STATE
    int state_ready = 0; /* --save-state must not overwrite a state that --load-state failed to restore */
#endif
#ifdef CX_NATIVE_WINDOWS
    cxe_windows_ui *automation = NULL;
    cxe_windows_script *script = NULL;
    char script_error[512] = {0};
    int automation_failed = 0, script_complete = 0;
#endif
    ui.options = options;
    ui.program = options->guest;
    ui.program.enable_display = 1;
#ifdef CX_NATIVE_ANDROID
    ui.program.smoke_test = options->smoke;
#endif
    ui.result = 2;
    retro_screen_clear(&ui.screen);
    ui.devices = xxemul_devices_create();
    if (!ui.devices) goto done;
    ui.cpu_arch = RETRO_DEFAULT_ARCH;
    ui.settings.adapter = -1;
    ui.settings.sound = 1;
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
    ui.program.enable_pointer = 1;
    ui.program.enable_audio = 0;
#endif
    xxwidgets_config config = {XXWIDGETS_BACKEND_NATIVE, dispatch, &ui};
    if (xxwidgets_app_create(&config, &ui.app) != XXWIDGETS_OK) goto done;
    if (xxwidgets_widget_create(ui.app, NULL, XXWIDGETS_WINDOW, CX_RETRO_NAME, (xxwidgets_rect){0, 0, 84, 34}, &ui.window) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_CANVAS, "", (xxwidgets_rect){0, 0, 80, 25}, &ui.canvas) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Open", (xxwidgets_rect){1, 0, 10, 1}, &ui.open) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Restart", (xxwidgets_rect){12, 0, 10, 1}, &ui.restart) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Pause", (xxwidgets_rect){23, 0, 10, 1}, &ui.pause) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Disassembly", (xxwidgets_rect){34, 0, 12, 1}, &ui.disasm_button) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_BUTTON, "Trace", (xxwidgets_rect){47, 0, 10, 1}, &ui.trace_button) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_LABEL, "Open a guest program", (xxwidgets_rect){1, 28, 70, 1}, &ui.status) != XXWIDGETS_OK) goto done;
    /* Optional command-line arguments passed to the launched program (argv[1..]).
     * Disk-image mounting moved to the File menu (Mount Disk Image...). */
    if (xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_LABEL, "Args:", (xxwidgets_rect){58, 0, 5, 1}, &ui.args_label) != XXWIDGETS_OK ||
        xxwidgets_widget_create(ui.app, ui.window, XXWIDGETS_EDIT, "", (xxwidgets_rect){63, 0, 20, 1}, &ui.args_edit) != XXWIDGETS_OK) goto done;
    int window_width = GUEST_VGA_WIDTH + 2 * MARGIN;
    int window_height = GUEST_VGA_HEIGHT + TOOLBAR_HEIGHT + STATUS_HEIGHT + MARGIN;
    if (xxwidgets_window_set_minimum_frame(ui.window, window_width, window_height) != XXWIDGETS_OK ||
        xxwidgets_widget_set_frame(ui.window, (xxwidgets_rect){0, 0, window_width, window_height}) != XXWIDGETS_OK ||
        !load_shortcuts(&ui)) goto done;
    place(&ui);
#ifdef CX_RETRO_RECENT
    if (!options->smoke) recent_load(&ui);
    if (settings_persist(&ui)) settings_load(&ui);
#ifdef CX_HAS_ATARI
    if (!ui.program.tos_rom && ui.settings.tos[0]) ui.program.tos_rom = ui.settings.tos;
    if (ui.settings.mono) ui.program.monochrome = 1;
#endif
#ifdef CX_HAS_WINDOWS_VERSION
    ui.windows_session = options->guest.windows_version_set ? (int)options->guest.windows_version : -1;
    ui.dep_session = options->guest.windows_dep_set ? (int)options->guest.windows_dep : -1;
#endif
#endif
    if (!rebuild_menu(&ui) && options->smoke) goto done;
    if (options->smoke && !smoke_check_controls(&ui)) goto done;
    if (options->smoke && !smoke_check_fullscreen(&ui)) goto done;
    if (options->smoke && !smoke_check_shortcuts(&ui)) {
        fputs(CX_RETRO_NAME ": the shortcuts failed their smoke check\n", stderr);
        goto done;
    }
    /* Marker (before the guest runs) so --smoke-test proves the fullscreen
     * self-check passed even when the guest then blocks or fails to load. */
    if (options->smoke) { fputs(CX_RETRO_NAME ": smoke-fullscreen OK\n", stderr); fflush(stderr); }
    xxwidgets_widget_set_enabled(ui.restart, ui.program.path != NULL);
    xxwidgets_widget_set_enabled(ui.pause, 0);
    xxwidgets_widget_set_enabled(ui.disasm_button, 0);
    xxwidgets_widget_set_enabled(ui.trace_button, 0);
    if (ui.shortcuts_ignored) status(&ui, "Cannot read the saved shortcuts; the standard ones are used");
    {
        char trace_error[512] = {0};
        if (!retro_trace_open(&ui.trace, options->trace_limit, options->trace_path, trace_error, sizeof(trace_error))) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", trace_error);
            goto done;
        }
    }
#ifdef CX_NATIVE_ANDROID
    if (ui.trace.enabled) {
        ui.program.native_trace = native_trace_hook;
        ui.program.native_trace_context = &ui.trace;
    }
#endif
#ifdef CX_NATIVE_WINDOWS
    if (options->ui_script_path) {
        script = cxe_windows_script_open(options->ui_script_path, options->script_options, script_error, sizeof(script_error));
        if (!script) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", script_error);
            goto done;
        }
        if (!cxe_windows_script_configure_arguments(script, &ui.program, script_error, sizeof(script_error))) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", script_error);
            goto done;
        }
        cxe_windows_script_configure_registry(script, &ui.program, options->default_registry_file);
    }
    if (options->ui_tree_path) {
        automation = cxe_windows_ui_open(options->ui_tree_path, options->ui_input_path, options->frame_path,
                                         options->guest.path);
        if (!automation) {
            fputs(CX_RETRO_NAME ": cannot initialize the guest UI tree file\n", stderr);
            goto done;
        }
    }
#endif
    if (options->smoke) ui.smoke_keys = getenv("CX_RETRO_SMOKE_KEYS");
    ui.result = 0;
    ui.dirty = 1;
#ifdef CX_DOS_AUDIO_WORKER
    if (!options->smoke || getenv("CX_RETRO_SMOKE_WORKER")) (void)start_worker(&ui); /* without it there is no sound */
#endif
    settings_to_program(&ui);
    start_guest(&ui, NULL, NULL);
#ifdef CX_RETRO_SAVE_STATE
    if (options->load_state_path && ui.guest) {
        /* --load-state: replace the freshly loaded machine before it runs. */
        char message[600];
        if (load_state_from(&ui, options->load_state_path, message, sizeof(message))) {
            state_ready = 1;
        } else {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", message);
            status(&ui, message);
            ui.result = 2;
            if (options->smoke) ui.closed = 1;
        }
    } else {
        state_ready = 1;
    }
#endif
    if (options->smoke && !smoke_check_options(&ui)) {
        fputs(CX_RETRO_NAME ": the Options dialog failed its smoke check\n", stderr);
        ui.result = 2;
        ui.closed = 1;
    }
    if (options->smoke && !ui.closed && !smoke_check_open_args(&ui)) {
        fputs(CX_RETRO_NAME ": the Open with Arguments dialog failed its smoke check\n", stderr);
        ui.result = 2;
        ui.closed = 1;
    }
#ifdef CX_HAS_FOLDER_MOUNTS
    if (options->smoke && !ui.closed && !smoke_check_mount_folder(&ui)) {
        fputs(CX_RETRO_NAME ": the Mount Folder dialog failed its smoke check\n", stderr);
        ui.result = 2;
        ui.closed = 1;
    }
#endif
#ifdef CX_HAS_ATARI
    if (options->smoke && !ui.closed && !smoke_atari(&ui)) {
        fputs(CX_RETRO_NAME ": the Atari ST menu failed its smoke check\n", stderr);
        ui.result = 2;
        ui.closed = 1;
    }
#endif
#ifdef CX_NATIVE_WINDOWS
    if (script) {
        xxwidgets_widget_set_enabled(ui.open, 0);
        xxwidgets_widget_set_enabled(ui.restart, 0);
        xxwidgets_widget_set_enabled(ui.pause, 0);
    }
#endif
    /* Options > CPU speed (ui.settings.cycles): DOSBox-style pacing of the UI
     * thread's guest run. 0 (the default) leaves the run loop unthrottled. */
    const unsigned pace_slice_ms = 10u;
    uint64_t pace_slice_start = 0u;
    size_t pace_budget = 0u;
#ifdef CX_HAS_GUEST_CLOCK
    int behind = 0; /* the guest needs more time than it got */
#endif
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || \
    defined(CX_NATIVE_OS2) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_CPM)
#define CX_UI_GUEST_PACE(guest) GUEST_PACE_FULL
#elif defined(CX_RETRO_UNIVERSAL)
#define CX_UI_GUEST_PACE(guest) guest_pace(guest)
#endif
#if defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_ANDROID) || defined(CX_UI_GUEST_PACE)
#define CX_UI_LONG_SLICES 1
    /* Give the guest most of the time. Scripted runs keep one batch per pass. */
    uint64_t drawn_ms = 0u;
#if defined(CX_UI_GUEST_PACE)
    int long_slices = 0; /* set on each pass: the program can change */
#elif defined(CX_NATIVE_WINDOWS)
    const int long_slices = !script && !automation && !options->smoke;
#else
    const int long_slices = !options->smoke;
#endif
#endif
    while (!ui.closed) {
        int poll_ms = 16;
#if defined(CX_UI_GUEST_PACE)
        /* A shell runs millions of instructions before its prompt. A program that
         * waits for a key needs no short rests: the key itself ends the poll. The
         * universal emulator treats Windows programs as their own emulators do. */
        guest_pace_kind pace = ui.guest ? CX_UI_GUEST_PACE(ui.guest) : GUEST_PACE_SHORT;
        long_slices = pace == GUEST_PACE_FULL || (pace == GUEST_PACE_WINDOWS && !options->smoke);
        if (long_slices && !ui.paused && !paced_cycles(&ui)) {
            if (ui.state == GUEST_RUNNING) poll_ms = 0;
            else if (ui.state == GUEST_WAITING && pace == GUEST_PACE_WINDOWS) poll_ms = 4;
        }
#elif defined(CX_UI_LONG_SLICES)
        /* Windows 3.1 multimedia programs poll the clock and stream sound, and
         * protected programs decrypt for minutes: no long rests. */
        if (long_slices && ui.guest && !ui.paused && !paced_cycles(&ui) && ui.state <= GUEST_WAITING) poll_ms = ui.state == GUEST_WAITING ? 4 : 0;
#endif
#ifdef CX_HAS_GUEST_CLOCK
        if (ui.guest && ui.own_speed && !ui.paused && ui.state <= GUEST_WAITING && !worker_runs_guest(&ui)) poll_ms = behind ? 0 : 4;
#endif
        if (xxwidgets_app_poll(ui.app, poll_ms) != XXWIDGETS_OK) {
            ui.result = 2;
            break;
        }
        if (ui.closed) break;
        int action = ui.action;
        ui.action = 0;
#ifdef CX_NATIVE_WINDOWS
        if (!script) {
#endif
            if (ui.menu_dirty) rebuild_menu(&ui);
            if (action == OPEN) choose_file(&ui);
            if (action == OPEN_ARGS) open_args_dialog(&ui);
            if (action == RESTART) start_guest(&ui, NULL, NULL);
            if (action == PAUSE) toggle_pause(&ui);
            if (action == VOLUME_UP || action == VOLUME_DOWN || action == MUTE) adjust_volume(&ui, action);
            if (action == DISASSEMBLY && !disasm_open(&ui)) status(&ui, "Cannot open the Disassembly window");
            if (action == TRACE) toggle_trace(&ui);
            if (action == QUIT) ui.closed = 1;
            if (action == OPTIONS) (void)options_dialog(&ui);
            if (action == SCREENSHOT) take_screenshot(&ui);
            if (action == SHORTCUTS) shortcuts_dialog(&ui);
#ifdef CX_HAS_FOLDER_MOUNTS
            if (action == MOUNT_FOLDER) mount_folder_dialog(&ui);
#endif
#ifdef CX_HAS_ATARI
            if (action >= DISK_A && action <= MONITOR) atari_action(&ui, action);
#endif
            if (action == FULLSCREEN) {
                int want = !ui.fullscreen;
                if (xxwidgets_window_set_fullscreen(ui.window, want) == XXWIDGETS_OK) {
                    ui.fullscreen = want;
                    (void)rebuild_menu(&ui); /* hide the menu bar, or restore it */
                    place(&ui);              /* hide/show chrome, resize the display */
                } else {
                    status(&ui, "Fullscreen is not available on this backend");
                }
            }
#ifdef CX_HAS_DISK_IMAGES
            if (action == MOUNT) mount_image(&ui);
#endif
#ifdef CX_RETRO_SAVE_STATE
            if (action == SAVE_STATE || action == LOAD_STATE) state_dialog(&ui, action == SAVE_STATE);
#endif
#ifdef CX_RETRO_RECENT
            if (action >= RETRO_RECENT_ACTION_BASE && action < RETRO_RECENT_ACTION_BASE + (int)RETRO_RECENT_MAX)
                open_recent(&ui, (size_t)(action - RETRO_RECENT_ACTION_BASE));
#endif
#ifdef CX_NATIVE_WINDOWS
        }
#endif
        if (ui.smoke_keys) smoke_type(&ui, retro_gui_now_ms());
        /* The audio worker runs the guest while it makes sound; else this thread does. */
        if (!worker_runs_guest(&ui) && ui.guest && !ui.paused && ui.state <= GUEST_WAITING) {
            size_t pace_batch = RETRO_BATCH;
            /* Throttle to paced_cycles(&ui) guest instructions per millisecond,
             * sleeping out each slice. cycles == 0 keeps the old full-speed path. */
            if (paced_cycles(&ui) && ui.state == GUEST_RUNNING) {
                uint64_t now = retro_gui_now_ms();
                if (!pace_slice_start) { pace_slice_start = now; pace_budget = paced_cycles(&ui) * pace_slice_ms; }
                if (pace_budget == 0u) {
                    uint64_t slice_end = pace_slice_start + pace_slice_ms;
                    if (now < slice_end) retro_gui_sleep_ms((unsigned)(slice_end - now));
                    pace_slice_start = retro_gui_now_ms();
                    pace_budget = paced_cycles(&ui) * pace_slice_ms;
                }
                if (pace_budget < pace_batch) pace_batch = pace_budget;
            }
            guest_lock(&ui);
            uint64_t ran = 0;
#ifdef CX_HAS_GUEST_CLOCK
            if (ui.own_speed) behind = run_in_real_time(&ui);
            else
#endif
            ran = advance_guest(&ui, guest_batch(&ui, pace_batch));
#ifdef CX_UI_LONG_SLICES
            if (!paced_cycles(&ui) && long_slices) {
                uint64_t until = retro_gui_now_ms() + 16u;
                while (ui.state == GUEST_RUNNING && retro_gui_now_ms() < until) {
                    (void)advance_guest(&ui, guest_batch(&ui, pace_batch));
#ifdef CX_UI_AUDIO
                    if (ui.audio) retro_audio_pump(ui.audio, ui.guest, 0);
#endif
                }
            }
#endif
            guest_unlock(&ui);
#ifdef CX_UI_AUDIO
            if (ui.audio) retro_audio_pump(ui.audio, ui.guest, ui.state >= GUEST_EXITED);
#endif
            if (paced_cycles(&ui)) pace_budget -= (size_t)ran < pace_budget ? (size_t)ran : pace_budget;
        }
#ifdef CX_UI_AUDIO
        retro_audio_pause(ui.audio, ui.paused);
#endif
        update_guest_status(&ui);
        {
            /* Refresh the instructions/second readout about twice a second. */
            uint64_t speed_now = retro_gui_now_ms();
            if (!ui.speed_ms) ui.speed_ms = speed_now;
            else if (speed_now - ui.speed_ms >= 500u) {
                guest_lock(&ui);
                uint64_t did = ui.speed_accum;
                ui.speed_accum = 0u;
                guest_unlock(&ui);
                ui.speed_ips = did * 1000u / (speed_now - ui.speed_ms);
                ui.speed_ms = speed_now;
                if (ui.guest && ui.shown_state <= GUEST_WAITING) running_status(&ui);
            }
        }
        if (ui.disasm_close) disasm_close(&ui);
        if (ui.disasm) {
            if (ui.disasm_refresh) disasm_refresh(&ui);
            (void)xxwidgets_disasm_browser_process(ui.disasm);
        }
#ifdef CX_UI_LONG_SLICES
        /* About 30 pictures a second: drawing more often only takes time from the guest. */
        uint64_t drawn_now = retro_gui_now_ms();
        int draw = ui.state != GUEST_RUNNING || ui.paused || ui.force_present || !long_slices || drawn_now - drawn_ms >= 30u;
        if (draw) drawn_ms = drawn_now;
#else
        const int draw = 1;
#endif
        if (draw && !refresh(&ui)) {
            ui.result = 2;
            break;
        }
#ifdef CX_NATIVE_WINDOWS
        if (automation || script) {
            xxemul_video_frame current;
            unsigned width = GUEST_VGA_WIDTH, height = GUEST_VGA_HEIGHT;
            if (xxemul_devices_get_frame(ui.devices, &current) && current.format != XXEMUL_VIDEO_TEXT_VGA) {
                width = current.width;
                height = current.height;
            }
            if (automation) {
                int failed = !cxe_windows_ui_update(automation, ui.guest, ui.state, ui.paused, width, height);
                if (cxe_windows_ui_take_redraw(automation)) ui.dirty = 1;
                if (failed && !automation_failed)
                    fputs(CX_RETRO_NAME ": cannot update the guest UI tree file; will retry\n", stderr);
                automation_failed = failed;
            }
            if (script && !ui.paused) {
                int redraw = 0;
                cxe_windows_script_result update = cxe_windows_script_update(
                    script, ui.guest, ui.state, width, height, &redraw, script_error, sizeof(script_error));
                if (redraw) ui.dirty = 1;
                if (update != CXE_WINDOWS_SCRIPT_PENDING) {
                    script_complete = update == CXE_WINDOWS_SCRIPT_COMPLETE;
                    ui.result = script_complete ? 0 : 2;
                    if (!script_complete) fprintf(stderr, CX_RETRO_NAME ": %s\n", script_error);
                    break;
                }
            }
        }
#endif
    }
#ifdef CX_NATIVE_WINDOWS
    if ((automation_failed || (script && !script_complete)) && ui.result == 0) ui.result = 2;
#endif
    if (options->smoke && getenv("CX_RETRO_SMOKE_SCREENSHOT")) {
        xx_image image = {0};
        char message[600] = "Cannot capture the guest display";
        if (capture_image(&ui, &image) != XX_IMAGE_OK ||
            !save_image(&image, getenv("CX_RETRO_SMOKE_SCREENSHOT"), message, sizeof(message))) ui.result = 2;
        fprintf(stderr, CX_RETRO_NAME ": %s\n", message);
        xx_image_free(&image);
    }
    if (options->frame_path) {
        xxemul_video_frame frame;
        unsigned width, height;
        guest_lock(&ui);
        int captured = read_frame(&ui, &frame);
        guest_unlock(&ui);
        if (!captured || !render_frame(&ui, &frame, &width, &height) ||
            !save_frame(options->frame_path, &frame, ui.pixels, width, height)) ui.result = 2;
    }
#ifdef CX_RETRO_SAVE_STATE
    if (options->save_state_path && state_ready && ui.guest) {
        /* --save-state: however the session ended (guest exit, limit, window closed). */
        char message[600];
        if (!save_state_to(&ui, options->save_state_path, message, sizeof(message))) {
            fprintf(stderr, CX_RETRO_NAME ": %s\n", message);
            if (!ui.result) ui.result = 2;
        }
    }
#endif

done:
#ifdef CX_NATIVE_WINDOWS
    cxe_windows_script_close(script);
    cxe_windows_ui_close(automation);
#endif
    if (ui.canvas) release_input(&ui);
#ifdef CX_DOS_AUDIO_WORKER
    stop_worker(&ui);
#endif
    if (ui.app) disasm_close(&ui);
    free(ui.disasm_page);
    retro_trace_close(&ui.trace);
    if (ui.trace.failed) {
        fputs(CX_RETRO_NAME ": cannot write the instruction trace\n", stderr);
        ui.result = 2;
    }
    if (ui.app) xxwidgets_app_destroy(ui.app);
#ifdef CX_UI_AUDIO
    retro_audio_destroy(ui.audio);
#endif
    if (ui.guest) guest_close(ui.guest);
    xxemul_devices_destroy(ui.devices);
    free(ui.pixels);
    free(ui.selected_path);
    free(ui.selected_directory);
    free(ui.args_text);
#ifdef CX_HAS_ATARI
    free(ui.disk_paths[0]);
    free(ui.disk_paths[1]);
#endif
#ifdef CX_HAS_DISK_IMAGES
    for (size_t image_index = 0u; image_index < GUEST_MAX_IMAGE_MOUNTS; ++image_index) free(ui.image_paths[image_index]);
#endif
#ifdef CX_HAS_FOLDER_MOUNTS
    for (size_t slot = 0; slot < GUEST_MOUNT_SLOTS; ++slot) free(ui.mount_paths[slot]);
#endif
#ifdef CX_RETRO_RECENT
    for (size_t recent_index = 0u; recent_index < ui.recent_count; ++recent_index) free(ui.recent[recent_index]);
#endif
    return ui.result;
}
