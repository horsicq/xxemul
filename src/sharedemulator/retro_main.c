#include "retro_frontend.h"
#include "retro_disasm.h"
#include "guest_mounts.h"
#include "windows_versions.h"
#include <xxemul/xxemul_file.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
#include <time.h>
#endif

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

uint8_t retro_pc_scan(uint8_t ascii)
{
    static const uint8_t letters[] = {30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50,
                                      49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44};
    static const char digits[] = "1234567890";
    static const char digit_shift[] = "!@#$%^&*()";
    static const char punctuation[] = "-=[]\\;',./`";
    static const char punct_shift[] = "_+{}|:\"<>?~";
    static const uint8_t punct_scans[] = {12, 13, 26, 27, 43, 39, 40, 51, 52, 53, 41};
    switch (ascii) {
    case 0: return 0;
    case 27: return 1;
    case 8: return 14;
    case 9: return 15;
    case 10:
    case 13: return 28;
    case 32: return 57;
    }
    if (ascii >= 'a' && ascii <= 'z') return letters[ascii - 'a'];
    if (ascii >= 'A' && ascii <= 'Z') return letters[ascii - 'A'];
    if (ascii >= 1 && ascii <= 26) return letters[ascii - 1];
    const char *key = strchr(digits, ascii);
    if (key) return (uint8_t)(key - digits + 2);
    key = strchr(digit_shift, ascii);
    if (key) return (uint8_t)(key - digit_shift + 2);
    key = strchr(punctuation, ascii);
    if (key) return punct_scans[key - punctuation];
    key = strchr(punct_shift, ascii);
    return key ? punct_scans[key - punct_shift] : 0;
}

int retro_forward_key(guest_machine *guest, uint8_t ascii, uint8_t scan)
{
#ifdef CX_RETRO_CPM
    if (!ascii) {
        int suffix = scan == 0x48 ? 'A' : scan == 0x50 ? 'B' : scan == 0x4d ? 'C' : scan == 0x4b ? 'D' : 0;
        if (!suffix) return 1;
        guest_key(guest, 27, 0);
        guest_key(guest, '[', 0);
        ascii = (uint8_t)suffix;
    }
#elif defined(CX_RETRO_DOS)
    if (!scan) scan = retro_pc_scan(ascii);
#elif defined(CX_RETRO_UNIVERSAL)
    /* The loaded guest decides: DOS wants scan codes, CP/M (no CPU to borrow)
     * the escape sequences of a terminal. */
    xxemul *cpu = guest_cpu(guest);
    if (cpu && !scan && !xxemul_console_program(cpu)) scan = retro_pc_scan(ascii);
    if (!cpu && !ascii) {
        int suffix = scan == 0x48 ? 'A' : scan == 0x50 ? 'B' : scan == 0x4d ? 'C' : scan == 0x4b ? 'D' : 0;
        if (!suffix) return 1;
        guest_key(guest, 27, 0);
        guest_key(guest, '[', 0);
        ascii = (uint8_t)suffix;
    }
#endif
    return guest_key(guest, ascii, scan);
}

#if defined(CX_RETRO_CPM) || defined(CX_RETRO_UNIVERSAL)
static int file_exists(const char *path)
{
#ifdef _WIN32
    /* Arguments are UTF-8 here, which fopen does not take. */
    int result = 0;
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *wide = length > 0 ? malloc((size_t)length * sizeof(*wide)) : NULL;
    if (wide && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, length)) {
        const DWORD attributes = GetFileAttributesW(wide);
        result = attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    }
    free(wide);
    return result;
#else
    FILE *file = fopen(path, "rb");
    if (file) fclose(file);
    return file != NULL;
#endif
}

/* As at the CP/M prompt, NAME runs NAME.COM. NULL: use the name as it is, because
 * it has an extension, or such a file exists, or there is no .com file either. */
static char *program_with_extension(const char *path)
{
    const size_t length = strlen(path);
    size_t name = length;
    while (name && path[name - 1] != '/' && path[name - 1] != '\\' && path[name - 1] != ':') --name;
    if (name == length || strchr(path + name, '.') || file_exists(path)) return NULL;
    char *program = malloc(length + 5);
    if (!program) return NULL;
    memcpy(program, path, length);
    memcpy(program + length, ".com", 5);
    if (file_exists(program)) return program;
    memcpy(program + length, ".COM", 5);
    if (file_exists(program)) return program;
    free(program);
    return NULL;
}
#endif

#if !defined(CX_NATIVE_ANDROID) && !defined(CX_RETRO_DOS)
static char *program_directory(const char *path)
{
    size_t end = strlen(path);
    while (end && path[end - 1] != '/' && path[end - 1] != '\\') --end;
    if (!end) {
        char *dot = malloc(2);
        if (dot) memcpy(dot, ".", 2);
        return dot;
    }
    char *directory = malloc(end + 1);
    if (directory) {
        memcpy(directory, path, end);
        directory[end] = '\0';
    }
    return directory;
}
#endif

#ifdef CX_NATIVE_WINDOWS
static char *script_registry_path(const char *workdir)
{
    static const char name[] = "/Registry.ini";
    const char *directory = workdir && *workdir ? workdir : ".";
    size_t length = strlen(directory);
    const char *suffix = name + (directory[length - 1] == '/' || directory[length - 1] == '\\');
    size_t suffix_size = strlen(suffix) + 1;
    if (length > SIZE_MAX - suffix_size) return NULL;
    char *path = malloc(length + suffix_size);
    if (path) {
        memcpy(path, directory, length);
        memcpy(path + length, suffix, suffix_size);
    }
    return path;
}
#endif

static void usage(void)
{
    puts(CX_RETRO_NAME " " CX_RETRO_VERSION);
    puts("Usage: " CX_RETRO_NAME " [OPTIONS] [--] PROGRAM [ARG ...]");
#if defined(CX_RETRO_CPM) || defined(CX_RETRO_UNIVERSAL)
    puts("  The .COM at the end of PROGRAM may be left out.");
#endif
    puts("  --script PATH     Run a .ds script with this emulator's guest");
    puts("  --script-options NAME=value[;NAME=value...]  Override .ds script options");
#ifdef CX_NATIVE_WINDOWS
    puts("  --ui-script PATH  Run a .ds Windows guest UI automation script");
#endif
#ifdef CX_NATIVE_ANDROID
    puts("  --workdir DIR     Use this existing directory for app files (default: in memory)");
    puts("  --entry SELECTOR  Select a DEX method, e.g. 'Lpkg/Main;->main([Ljava/lang/String;)V'");
    puts("  --abi ABI         Select an APK native ABI (default: automatic)");
    puts("  --locale LOCALE   Select Android resource locale, e.g. de or de-DE");
    puts("  --density SCALE   Android display density (0.25 to 4, default 1)");
#elif defined(CX_RETRO_DOS)
    puts("  --workdir DIR     Map this host directory as DOS drive C: (default: program directory)");
#elif defined(CX_NATIVE_WIN16)
    puts("  --workdir DIR     Map this host directory as Win16 drive C: (default: program directory)");
    puts("  --image X=IMAGE   Mount a FAT12/16/32 disk image as drive X with file access (writable).");
    puts("  --image-ro X=IMAGE  Mount a FAT disk image as drive X read-only.");
    puts("  --win16-profile PROFILE  Report win31 (default) or win95 Windows and DOS versions");
#else
    puts("  --workdir DIR     Map this host directory as the guest working directory");
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_RETRO_UNIVERSAL)
#if defined(CX_NATIVE_LINUX)
    puts("  --root DIR        Folder with the Linux system files (lib, bin, ...), for dynamically linked programs");
#elif defined(CX_NATIVE_FREEBSD)
    puts("  --root DIR        Folder with the FreeBSD system files (libexec, lib, ...), for dynamically linked programs");
#elif defined(CX_NATIVE_OPENBSD)
    puts("  --root DIR        Folder with the OpenBSD system files (usr/libexec, usr/lib, ...), for dynamically linked programs");
#elif defined(CX_NATIVE_NETBSD)
    puts("  --root DIR        Folder with the NetBSD system files (libexec, lib, usr/lib, ...), for dynamically linked programs");
#else
    puts("  --root DIR        Folder with the Linux, FreeBSD, NetBSD or OpenBSD system files (lib, libexec, ...), for dynamically linked programs");
#endif
#endif
#endif
#ifdef CX_RETRO_CPM
    puts("  --format FORMAT   cpm, 8080, or z80");
    puts("  --image A=IMAGE   Serve CP/M drive A: from a FAT12/16/32 disk image (writable).");
    puts("  --image-ro A=IMAGE  Serve CP/M drive A: from a FAT disk image read-only.");
#elif defined(CX_RETRO_DOS)
    puts("  --format FORMAT   com or mz (default: inspect the file)");
    puts("  --floppy A=IMAGE  Attach an existing writable raw floppy image. Repeat in disk order.");
    puts("  --image X=IMAGE   Mount a FAT12/16/32 disk image as drive X with file access (writable).");
    puts("  --image-ro X=IMAGE  Mount a FAT disk image as drive X read-only.");
    puts("  --load-address N  Set the paragraph-aligned DOS image address (e.g. 0x10000)");
    puts("  --dpmi-memory MIB  DPMI heap size in MiB (default 16, maximum 254)");
    puts("  --no-8087         Run with no x87 math coprocessor");
    puts("  --env NAME=VALUE  Set a DOS environment variable. Repeat for more variables.");
#elif defined(CX_RETRO_NATIVE)
    printf("  --format FORMAT   %s (default: inspect the file)\n", guest_format_names());
#ifdef CX_NATIVE_WINDOWS
    puts("  --guest-admin     Use an administrator token in the Windows guest");
    puts("  --guest-native-amd64  Report an AMD64 system to x86 Windows guests");
    puts("  --windows-analysis MODE  host (default) or deterministic clock and UUID profile");
    puts("  --windows-epoch UNIX   Deterministic profile epoch (default 2024-01-01 UTC)");
    puts("  --windows-timezone-bias MIN  Fixed UTC-minus-local bias (default 0)");
    puts("  --windows-uuid-seed N  Seeded UUID sequence for the deterministic profile");
    puts("  --windows-command-line TEXT  Pass TEXT to the program unchanged, with its quotes, instead of arguments");
    puts("  --windows-dep MODE  Run code from data pages: auto (default, as Windows does), off (always) or on (never)");
    puts("  --windows-version VERSION  Run under win95, win98, winxp, win7, win10 or win11, with only the system functions it has");
    puts("  --native-dll NAME  Execute a guest DLL from the guest filesystem. Repeat for more DLLs.");
    puts("  --registry-file PATH  Use a guest registry INI. UI scripts default to Registry.ini in --workdir.");
    puts("  --image X=IMAGE   Mount a FAT12/16/32 disk image as drive X with file access (writable).");
    puts("  --image-ro X=IMAGE  Mount a FAT disk image as drive X read-only.");
#endif
#ifdef CX_NATIVE_OS2
    puts("  --env NAME=VALUE  Set an OS/2 environment variable. Repeat for more variables.");
    puts("  --image X=IMAGE   Mount a FAT12/16/32 disk image as drive X with file access (writable).");
    puts("  --image-ro X=IMAGE  Mount a FAT disk image as drive X read-only.");
#endif
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS)
    puts("  --image X=IMAGE   Mount a FAT12/16/32 disk image at guest path /mnt/x (writable).");
    puts("  --image-ro X=IMAGE  Mount a FAT disk image at guest path /mnt/x read-only.");
#endif
#endif
#ifdef CX_NATIVE_ATARIST
    puts("  --floppy A=IMAGE  Put a .ST or .MSA floppy disk into drive A: or B: (a .ST image is written back)");
#endif
#ifdef CX_HAS_ATARI
    puts("  --tos FILE        Atari ST: boot this TOS or EmuTOS ROM image instead of the built-in system");
    puts("  --mono            Atari ST: use the monochrome monitor (640x400)");
#endif
#ifdef CX_RETRO_UNIVERSAL
    printf("  --format FORMAT   %s (default: inspect the file)\n", guest_format_names());
    puts("  --image X=IMAGE   Mount a FAT12/16/32 disk image as drive X (/mnt/x for Unix guests; writable).");
    puts("  --image-ro X=IMAGE  Mount a FAT disk image as drive X read-only.");
    puts("  --env NAME=VALUE  Set an environment variable of a DOS or OS/2 guest. Repeat for more variables.");
    puts("  --floppy A=IMAGE  DOS, Atari ST: attach a writable raw floppy image. Repeat in disk order (DOS).");
    puts("  --load-address N  DOS: set the paragraph-aligned image address (e.g. 0x10000)");
    puts("  --dpmi-memory MIB  DOS: DPMI heap size in MiB (default 16, maximum 254)");
    puts("  --no-8087         DOS: run with no x87 math coprocessor");
    puts("  --guest-admin     Windows: use an administrator token in the guest");
    puts("  --guest-native-amd64  Windows: report an AMD64 system to x86 guests");
    puts("  --windows-analysis MODE  Windows: host (default) or deterministic clock and UUID profile");
    puts("  --windows-epoch UNIX   Windows: deterministic epoch (default 2024-01-01 UTC)");
    puts("  --windows-timezone-bias MIN  Windows: fixed UTC-minus-local bias");
    puts("  --windows-uuid-seed N  Windows: seeded UUID sequence");
    puts("  --windows-command-line TEXT  Windows: pass TEXT to the program unchanged, with its quotes, instead of arguments");
    puts("  --windows-dep MODE  Windows: run code from data pages: auto (default, as Windows does), off (always) or on (never)");
    puts("  --windows-version VERSION  Windows: run under win95, win98, winxp, win7, win10 or win11, with only the system functions it has");
    puts("  --native-dll NAME  Windows: execute a guest DLL from the guest filesystem. Repeat for more DLLs.");
    puts("  --registry-file PATH  Windows: use a guest registry INI");
    puts("  --win16-profile PROFILE  Win16: report win31 (default) or win95 Windows and DOS versions");
#endif
#ifdef CX_HAS_FOLDER_MOUNTS
#if defined(CX_NATIVE_ATARIST)
    puts("  --mount D=DIR     Map a host folder as drive D: through P: (not with --tos). Repeat for more drives.");
#elif defined(CX_RETRO_CPM)
    puts("  --mount B=DIR     Map a host folder as CP/M drive B: through P:. Repeat for more drives.");
#elif defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS)
    puts("  --mount D=DIR     Map a host folder at guest path /mnt/d (C to Z). Repeat for more folders.");
#elif defined(CX_NATIVE_AMIGAOS)
    puts("  --mount DH1=DIR   Map a host folder as volume DH1: through DH9:. Repeat for more volumes.");
#elif defined(CX_RETRO_UNIVERSAL)
    puts("  --mount D=DIR     Map a host folder as guest drive D: through Z: (/mnt/d for Unix guests,");
    puts("                    DH1: and up for AmigaDOS guests). Repeat for more folders.");
#else
    puts("  --mount D=DIR     Map a host folder as guest drive D: through Z:. Repeat for more drives.");
#endif
#endif
#ifdef CX_NATIVE_ANDROID
    puts("  --max-steps N     Dalvik instruction limit (default 100000, also used for 0)");
#else
    puts("  --max-steps N     Instruction limit, 0 for unlimited");
#endif
    puts("  --cycles N        Throttle to ~N instructions per millisecond (DOSBox-style);");
    puts("                    0 or 'max' runs unthrottled (default)");
#if defined(CX_RETRO_DOS) || defined(CX_HAS_ATARI)
    puts("                    A DOS or Atari ST program then runs in real time");
#endif
    puts("  --trace[=N]       Print each executed instruction (address, bytes, cdisasm text),");
    puts("                    at most N (default 100000). Off by default");
    puts("  --trace-file PATH  Write the --trace lines to PATH instead of stderr");
    puts("  --disasm-file PATH  Save the Disassembly view (instructions around the current");
    puts("                    address) to PATH when the guest exits, faults or stops");
#ifdef CX_RETRO_SAVE_STATE
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_CPM)
    puts("  --save-state PATH  Save the whole machine state (CPU, memory, devices, open files)");
    puts("                    to PATH when the run ends: guest exit, --max-steps limit or close");
    puts("  --load-state PATH  Restore a saved machine state right after PROGRAM is loaded,");
    puts("                    then continue from there. Use the same PROGRAM and options");
    puts("  --state-slot N    Slot N (0-99) is the file PROGRAM.N.xst: resume from it when it");
    puts("                    exists and save to it when the run ends");
#elif defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD)
    puts("  --save-state PATH  Save the whole machine state (CPU, memory, mappings, open files)");
    puts("                    to PATH when the run ends: guest exit, --max-steps limit or close");
    puts("  --load-state PATH  Restore a saved machine state right after PROGRAM is loaded,");
    puts("                    then continue from there. Use the same PROGRAM");
    puts("  --state-slot N    Slot N (0-99) is the file PROGRAM.N.xst: resume from it when it");
    puts("                    exists and save to it when the run ends");
#else
    puts("  --save-state PATH  Save the whole machine state to PATH when the run ends");
    puts("  --load-state PATH  Restore a saved machine state right after PROGRAM is loaded");
    puts("  --state-slot N    Slot N (0-99) is the file PROGRAM.N.xst, for both of the above");
#ifdef CX_RETRO_UNIVERSAL
    puts("                    (MS-DOS, CP/M, Linux and BSD guests; the others report an error)");
#else
    puts("                    (not supported for this guest system yet: reports an error)");
#endif
#endif
#endif
#if defined(CX_RETRO_GUI)
    puts("  --smoke-test     Exit after guest termination");
    puts("  --frame PATH     Save the final 640x480 framebuffer as a PPM image");
    puts("  --host-key KEY   Release captured input with right-ctrl, left-ctrl, right-alt, left-alt, or f12");
#ifdef CX_NATIVE_WINDOWS
    puts("  --ui-tree PATH    Publish a live guest window/control snapshot as JSON");
    puts("  --ui-input PATH   Read sequenced guest UI commands alongside --ui-tree");
#endif
#elif defined(CX_RETRO_TUI)
    puts("  --smoke-test     Exit after guest termination");
    puts("  Ctrl+]          Close the terminal display");
#elif defined(CX_HAS_FLOPPIES)
#ifndef CX_NATIVE_ATARIST
    puts("  --screen-text PATH  Save the final DOS VGA text screen as OEM bytes");
#endif
    puts("  --screenshot PATH   Save the final video frame as a PPM image");
    puts("  --run-ms N          Stop after N ms of run time, keeping the current frame");
    puts("  --autokey N         Inject Space/Enter every N ms (advance input-gated titles)");
    puts("  --autokeys TEXT     Keys --autokey cycles through instead of Space/Enter");
#endif
#if defined(CX_HAS_FLOPPIES) && !defined(CX_RETRO_GUI)
    puts("  --audio-wav PATH   Save the guest's sound in guest time");
#endif
#if (defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)) && !defined(CX_RETRO_GUI)
    puts("  --mouse / --no-mouse  Attach or detach the emulated mouse (INT 33h);");
    puts("                    on by default for the TUI, off for the plain console");
    puts("  --joystick       Attach the emulated joystick (INT 15h AH=84h, port 201h)");
    puts("  --date STR       Set the guest clock (\"YYYY-MM-DD[ HH:MM:SS]\"), advancing");
    puts("  --frozen-clock   Hold the guest clock still (at --date, else now)");
    puts("  --volume-label N Set the disk volume label (INT 21h 69h)");
    puts("  --volume-serial H  Set the 32-bit disk serial (hex)");
    puts("  --disk-free MIB  Report a fixed, all-free disk of MIB megabytes (INT 21h 36h)");
    puts("  --printer        Echo LPT output (INT 17h) to stdout");
    puts("  --printer-file F Capture LPT output (INT 17h / PRN) to file F");
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    puts("  --drop PATH      Drop a file on the window (WM_DROPFILES); repeatable. PATH is a guest path, e.g. C:\\FILE.EXE");
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_UNIVERSAL)
    puts("  --serial [LIST]  Echo COM transmit to stdout; a list (e.g. 3,4) also enables those ports");
    puts("  --serial-stdin [LIST]  Feed host stdin into COM receive FIFOs (e.g. 2 or 3,4; default COM1)");
    puts("  --serial-error N[:MASK]  Raise a COM line-status error (N=1-4; MASK hex OE/PE/FE/BI, default PE+FE)");
    puts("  --serial-modem N[:MASK]  Assert COM modem lines (N=1-4; MASK hex CTS/DSR/RI/DCD, default CTS+DSR+DCD)");
#endif
}

#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
/* Parse "YYYY-MM-DD" or "YYYY-MM-DD HH:MM:SS" (space or 'T') as local time
 * into a Unix epoch. Returns 1 on success. */
static int retro_parse_date(const char *text, int64_t *epoch)
{
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    struct tm parts;
    time_t result;
    if (sscanf(text, "%d-%d-%d%*[ T]%d:%d:%d", &year, &month, &day, &hour, &minute, &second) < 3)
        return 0;
    if (month < 1 || month > 12 || day < 1 || day > 31) return 0;
    memset(&parts, 0, sizeof(parts));
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min = minute;
    parts.tm_sec = second;
    parts.tm_isdst = -1;
    result = mktime(&parts);
    if (result == (time_t)-1) return 0;
    *epoch = (int64_t)result;
    return 1;
}
#endif

static int start(int argc, const char *const *argv)
{
    retro_options options = {0};
    char *directory = NULL;
    char *state_slot_path = NULL; /* owned: PROGRAM.N.xst of --state-slot */
    char *program = NULL; /* owned: PROGRAM with .com added */
    int state_slot = -1;
    (void)state_slot;
#ifdef CX_NATIVE_WINDOWS
    char *script_registry = NULL;
#endif
    int index = 1;
    int result;

#if defined(CX_NATIVE_ANDROID)
    options.max_steps = RETRO_DEFAULT_MAX_STEPS;
    options.guest.resource_density = 1.0f;
#elif defined(CX_RETRO_CONSOLE) || defined(CX_RETRO_TUI)
    options.max_steps = 100000000u;
#endif
#if defined(CX_RETRO_TUI) && (defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL))
    /* The TUI is an interactive display, so attach the universal pointer by
     * default the same way the GUI does (the DOS backend installs INT 33h).
     * --no-mouse opts out; the headless console leaves it off so batch runs
     * match a machine with no mouse driver loaded. */
    options.guest.enable_pointer = 1;
#endif
    while (index < argc && argv[index][0] == '-') {
        const char *argument = argv[index++];
        if (strcmp(argument, "--") == 0) break;
        if (strcmp(argument, "--help") == 0 || strcmp(argument, "-h") == 0) {
            usage();
            return 0;
        }
        if (strcmp(argument, "--version") == 0) {
            puts(CX_RETRO_NAME " " CX_RETRO_VERSION);
            return 0;
        }
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
        if (strcmp(argument, "--no-8087") == 0) {
            options.guest.no_8087 = 1;
            continue;
        }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
        if (strcmp(argument, "--mouse") == 0) {
            options.guest.enable_pointer = 1;
            continue;
        }
        if (strcmp(argument, "--no-mouse") == 0) {
            options.guest.enable_pointer = 0;
            continue;
        }
        if (strcmp(argument, "--joystick") == 0) {
            options.guest.enable_joystick = 1;
            continue;
        }
        if (strcmp(argument, "--frozen-clock") == 0) {
            if (options.guest.clock_mode == XXEMUL_CLOCK_HOST)
                options.guest.clock_epoch = (int64_t)time(NULL);
            options.guest.clock_mode = XXEMUL_CLOCK_FROZEN;
            continue;
        }
        if (strcmp(argument, "--printer") == 0) {
            options.guest.echo_printer = 1;
            continue;
        }
        if (strcmp(argument, "--printer-file") == 0) {
            if (index < argc) options.guest.printer_file = argv[index++];
            continue;
        }
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        if (strcmp(argument, "--drop") == 0) {
            if (index < argc && options.guest.drop_count <
                sizeof(options.guest.drop_files) / sizeof(options.guest.drop_files[0]))
                options.guest.drop_files[options.guest.drop_count++] = argv[index++];
            else if (index < argc) ++index;
            continue;
        }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_UNIVERSAL)
        if (strcmp(argument, "--serial") == 0) {
            options.guest.echo_serial = 1;
            /* Optional COM list 1-4 echoes transmit on those ports, bringing
               higher ports into existence (e.g. --serial 3,4 -> COM3/COM4 TX). */
            if (index < argc) {
                const char *spec = argv[index];
                unsigned highest = 0u;
                int ok = 1;
                size_t i;
                for (i = 0u; spec[i]; ++i) {
                    if (spec[i] >= '1' && spec[i] <= '4') {
                        unsigned port = (unsigned)(spec[i] - '0');
                        if (port > highest) highest = port;
                    } else if (spec[i] == ',' || spec[i] == '+') continue;
                    else { ok = 0; break; }
                }
                if (ok && highest) { options.guest.serial_ports_min = (int)highest; ++index; }
            }
            continue;
        }
        if (strcmp(argument, "--serial-stdin") == 0) {
            options.guest.serial_stdin = 1; /* Default COM1 (bit 0). */
            /* Optional COM list 1-4 selects the ports as a bitmask; several ports
               fan one stdin out at once, e.g. --serial-stdin 2 or --serial-stdin 3,4. */
            if (index < argc) {
                const char *spec = argv[index];
                unsigned mask = 0u;
                int ok = 1;
                size_t i;
                for (i = 0u; spec[i]; ++i) {
                    if (spec[i] >= '1' && spec[i] <= '4') mask |= 1u << (unsigned)(spec[i] - '1');
                    else if (spec[i] == ',' || spec[i] == '+') continue;
                    else { ok = 0; break; }
                }
                if (ok && mask) { options.guest.serial_stdin = (int)mask; ++index; }
            }
            continue;
        }
        if (strcmp(argument, "--serial-error") == 0) {
            /* Inject a receiver line-status error on a COM port so a guest ISR
               can be exercised: --serial-error N[:MASK], MASK hex (default PE+FE).
               N 1-4 selects the port; the port is brought into existence. */
            if (index < argc) {
                const char *spec = argv[index];
                if (spec[0] >= '1' && spec[0] <= '4' && (spec[1] == '\0' || spec[1] == ':')) {
                    unsigned mask = 0x0Cu; /* Parity + framing. */
                    if (spec[1] == ':') mask = (unsigned)strtoul(spec + 2, NULL, 0) & 0x1Eu;
                    if (mask) {
                        options.guest.serial_error_port = spec[0] - '0';
                        options.guest.serial_error_mask = mask;
                        if (spec[0] - '0' > options.guest.serial_ports_min)
                            options.guest.serial_ports_min = spec[0] - '0';
                        ++index;
                    }
                }
            }
            continue;
        }
        if (strcmp(argument, "--serial-modem") == 0) {
            /* Assert external modem input lines a guest sees on a COM port:
               --serial-modem N[:MASK], N 1-4, MASK hex over 0x10 CTS/0x20 DSR/
               0x40 RI/0x80 DCD (default CTS+DSR+DCD). Brings the port into being. */
            if (index < argc) {
                const char *spec = argv[index];
                if (spec[0] >= '1' && spec[0] <= '4' && (spec[1] == '\0' || spec[1] == ':')) {
                    unsigned mask = 0xB0u; /* CTS + DSR + DCD asserted. */
                    if (spec[1] == ':') mask = (unsigned)strtoul(spec + 2, NULL, 0) & 0xF0u;
                    options.guest.serial_modem_port = spec[0] - '0';
                    options.guest.serial_modem_levels = mask;
                    if (spec[0] - '0' > options.guest.serial_ports_min)
                        options.guest.serial_ports_min = spec[0] - '0';
                    ++index;
                }
            }
            continue;
        }
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        if (strcmp(argument, "--guest-admin") == 0) {
            options.guest.administrator = 1;
            continue;
        }
        if (strcmp(argument, "--guest-native-amd64") == 0) {
            options.guest.native_amd64 = 1;
            continue;
        }
#endif
        if (strcmp(argument, "--trace") == 0 || strncmp(argument, "--trace=", 8) == 0) {
            if (options.trace_limit) goto invalid;
            options.trace_limit = RETRO_TRACE_DEFAULT_LIMIT;
            if (argument[7] == '=') {
                char *end;
                const char *count = argument + 8;
                errno = 0;
                unsigned long long parsed = strtoull(count, &end, 10);
                if (*count < '0' || *count > '9' || *end || errno || parsed == 0) goto invalid;
                options.trace_limit = (uint64_t)parsed;
            }
            continue;
        }
#if !defined(CX_RETRO_CONSOLE)
        if (strcmp(argument, "--smoke-test") == 0) {
            options.smoke = 1;
            continue;
        }
#endif
#ifdef CX_HAS_ATARI
        if (strcmp(argument, "--mono") == 0) {
            options.guest.monochrome = 1;
            continue;
        }
#endif
        if (index == argc) goto invalid;
        if (strcmp(argument, "--workdir") == 0) options.guest.workdir = argv[index++];
#if defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--root") == 0) options.guest.system_root = argv[index++];
#endif
        else if (strcmp(argument, "--format") == 0) options.guest.format = argv[index++];
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--windows-analysis") == 0) {
            const char *mode = argv[index++];
            if (!options.guest.windows_analysis_configured) {
                xxemul_windows_analysis_profile_default(&options.guest.windows_analysis);
                options.guest.windows_analysis_configured = 1;
            }
            if (strcmp(mode, "host") == 0) options.guest.windows_analysis.deterministic = 0;
            else if (strcmp(mode, "deterministic") == 0) options.guest.windows_analysis.deterministic = 1;
            else goto invalid;
        }
        else if (strcmp(argument, "--windows-epoch") == 0 || strcmp(argument, "--windows-uuid-seed") == 0) {
            const int seed = strcmp(argument, "--windows-uuid-seed") == 0;
            const char *text = argv[index++];
            char *end = NULL;
            unsigned long long value;
            errno = 0;
            value = strtoull(text, &end, 0);
            if (!*text || *text == '-' || !end || *end || errno == ERANGE || (!seed && value > UINT64_C(253402300799))) goto invalid;
            if (!options.guest.windows_analysis_configured) {
                xxemul_windows_analysis_profile_default(&options.guest.windows_analysis);
                options.guest.windows_analysis_configured = 1;
            }
            if (seed) options.guest.windows_analysis.uuid_seed = (uint64_t)value;
            else options.guest.windows_analysis.epoch_unix = (int64_t)value;
            options.guest.windows_analysis.deterministic = 1;
        }
        else if (strcmp(argument, "--windows-timezone-bias") == 0) {
            const char *text = argv[index++];
            char *end = NULL;
            long value;
            errno = 0;
            value = strtol(text, &end, 10);
            if (!*text || !end || *end || errno == ERANGE || value < -1440 || value > 1440) goto invalid;
            if (!options.guest.windows_analysis_configured) {
                xxemul_windows_analysis_profile_default(&options.guest.windows_analysis);
                options.guest.windows_analysis_configured = 1;
            }
            options.guest.windows_analysis.timezone_bias_minutes = (int32_t)value;
            options.guest.windows_analysis.deterministic = 1;
        }
#endif
        else if (strcmp(argument, "--script") == 0) {
            if (options.script_path || !argv[index][0]) goto invalid;
            options.script_path = argv[index++];
        } else if (strcmp(argument, "--trace-file") == 0) {
            if (options.trace_path || !argv[index][0]) goto invalid;
            options.trace_path = argv[index++];
        } else if (strcmp(argument, "--disasm-file") == 0) {
            if (options.disasm_path || !argv[index][0]) goto invalid;
            options.disasm_path = argv[index++];
        } else if (strcmp(argument, "--script-options") == 0) {
            if (options.script_options) goto invalid;
            options.script_options = argv[index++];
        }
#ifdef CX_RETRO_SAVE_STATE
        else if (strcmp(argument, "--save-state") == 0) {
            if (options.save_state_path || !argv[index][0]) goto invalid;
            options.save_state_path = argv[index++];
        } else if (strcmp(argument, "--load-state") == 0) {
            if (options.load_state_path || !argv[index][0]) goto invalid;
            options.load_state_path = argv[index++];
        } else if (strcmp(argument, "--state-slot") == 0) {
            const char *slot = argv[index++];
            if (state_slot >= 0 || slot[0] < '0' || slot[0] > '9' || (slot[1] && (slot[1] < '0' || slot[1] > '9' || slot[2]))) goto invalid;
            state_slot = slot[1] ? (slot[0] - '0') * 10 + (slot[1] - '0') : slot[0] - '0';
        }
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--native-dll") == 0) {
            if (!argv[index][0] || options.guest.native_dll_count == sizeof(options.guest.native_dlls) / sizeof(options.guest.native_dlls[0])) goto invalid;
            options.guest.native_dlls[options.guest.native_dll_count++] = argv[index++];
        }
        else if (strcmp(argument, "--registry-file") == 0) {
            if (options.guest.registry_file || !argv[index][0]) goto invalid;
            options.guest.registry_file = argv[index++];
        }
#endif
#ifdef CX_NATIVE_WINDOWS
        else if (strcmp(argument, "--ui-script") == 0) {
            if (options.ui_script_path || !argv[index][0]) goto invalid;
            options.ui_script_path = argv[index++];
        }
#endif
#ifdef CX_NATIVE_ANDROID
        else if (strcmp(argument, "--entry") == 0) {
            if (options.guest.entry || !argv[index][0]) goto invalid;
            options.guest.entry = argv[index++];
        }
        else if (strcmp(argument, "--abi") == 0) {
            if (options.guest.native_abi || !argv[index][0]) goto invalid;
            options.guest.native_abi = argv[index++];
        }
        else if (strcmp(argument, "--locale") == 0) {
            if (options.guest.resource_locale || !argv[index][0]) goto invalid;
            options.guest.resource_locale = argv[index++];
        }
        else if (strcmp(argument, "--density") == 0) {
            char *end = NULL;
            float value;
            const char *text = argv[index++];
            errno = 0;
            value = strtof(text, &end);
            if (!*text || !end || *end || errno == ERANGE || !(value >= 0.25f && value <= 4.0f)) goto invalid;
            options.guest.resource_density = value;
        }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_OS2) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--env") == 0) {
            const char *assignment = argv[index++];
            const char *equals = strchr(assignment, '=');
            if (!equals || equals == assignment || options.guest.environment_count == sizeof(options.guest.environment) / sizeof(options.guest.environment[0]))
                goto invalid;
            options.guest.environment[options.guest.environment_count++] = assignment;
        }
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--windows-version") == 0) {
            if (!windows_version_parse(argv[index++], &options.guest.windows_version)) goto invalid;
            options.guest.windows_version_set = 1;
        } else if (strcmp(argument, "--windows-command-line") == 0) {
            if (options.guest.windows_command_line) goto invalid;
            options.guest.windows_command_line = argv[index++];
        } else if (strcmp(argument, "--windows-dep") == 0) {
            if (!windows_dep_parse(argv[index++], &options.guest.windows_dep)) goto invalid;
            options.guest.windows_dep_set = 1;
        }
#endif
#if defined(CX_NATIVE_WIN16) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--win16-profile") == 0) {
            const char *profile = argv[index++];
            if (strcmp(profile, "win31") == 0) options.guest.win16_profile = XXEMUL_WIN16_PROFILE_WIN31;
            else if (strcmp(profile, "win95") == 0) options.guest.win16_profile = XXEMUL_WIN16_PROFILE_WIN95;
            else goto invalid;
        }
#endif
#ifdef CX_HAS_FOLDER_MOUNTS
        else if (strcmp(argument, "--mount") == 0) {
            const char *directory = NULL;
            /* The program comes later on the command line, so the universal
             * emulator accepts the names of every guest system here. */
#if defined(CX_RETRO_UNIVERSAL)
            static const guest_mount_style styles[] = {GUEST_MOUNTS_ANY, GUEST_MOUNTS_UNIX, GUEST_MOUNTS_AMIGA, GUEST_MOUNTS_CPM};
#else
            static const guest_mount_style styles[] = {GUEST_MOUNT_STYLE(NULL)};
#endif
            int slot = -1;
            for (size_t i = 0; slot < 0 && i < sizeof(styles) / sizeof(styles[0]); ++i)
                slot = guest_mount_parse(styles[i], argv[index], &directory);
            ++index;
            if (slot < 0 || options.guest.mounts[slot]) goto invalid;
            options.guest.mounts[slot] = directory;
        }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--date") == 0) {
            int64_t epoch;
            if (!retro_parse_date(argv[index++], &epoch)) goto invalid;
            options.guest.clock_epoch = epoch;
            if (options.guest.clock_mode == XXEMUL_CLOCK_HOST)
                options.guest.clock_mode = XXEMUL_CLOCK_VIRTUAL;
        }
        else if (strcmp(argument, "--volume-label") == 0) {
            options.guest.volume_label = argv[index++];
        }
        else if (strcmp(argument, "--volume-serial") == 0) {
            char *end = NULL;
            const char *text = argv[index++];
            unsigned long value;
            errno = 0;
            value = strtoul(text, &end, 16);
            if (!*text || !end || *end || errno == ERANGE) goto invalid;
            options.guest.volume_serial = (uint32_t)value;
            options.guest.volume_serial_set = 1;
        }
        else if (strcmp(argument, "--disk-free") == 0) {
            char *end = NULL;
            const char *text = argv[index++];
            unsigned long long mib;
            errno = 0;
            mib = strtoull(text, &end, 10);
            if (!*text || !end || *end || errno == ERANGE || mib == 0u || mib > 2048u) goto invalid;
            options.guest.disk_bytes = (uint64_t)mib * 1024u * 1024u;
        }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_RETRO_CPM) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--image") == 0 || strcmp(argument, "--image-ro") == 0) {
            int writable = strcmp(argument, "--image") == 0;
            const char *spec = argv[index++];
            char drive = spec[0];
            if (drive >= 'a' && drive <= 'z') drive = (char)(drive - 'a' + 'A');
            if (drive < 'A' || drive > 'Z' || spec[1] != '=' || !spec[2]) goto invalid;
            if (options.guest.image_count == GUEST_MAX_IMAGE_MOUNTS) goto invalid;
            for (size_t slot = 0; slot < options.guest.image_count; ++slot)
                if (options.guest.images[slot].drive == drive) goto invalid;
            options.guest.images[options.guest.image_count].drive = drive;
            options.guest.images[options.guest.image_count].path = spec + 2;
            options.guest.images[options.guest.image_count].writable = writable;
            ++options.guest.image_count;
        }
#endif
#ifdef CX_HAS_ATARI
        else if (strcmp(argument, "--tos") == 0) {
            if (options.guest.tos_rom || !argv[index][0]) goto invalid;
            options.guest.tos_rom = argv[index++];
        }
#endif
#ifdef CX_HAS_FLOPPIES
        else if (strcmp(argument, "--floppy") == 0) {
            const char *mount = argv[index++];
            char drive = mount[0];
            if (drive == 'a' || drive == 'b') drive -= 'a' - 'A';
            if ((drive != 'A' && drive != 'B') || mount[1] != '=' || !mount[2]) goto invalid;
            size_t slot = (size_t)(drive - 'A');
            size_t count = options.guest.floppy_count[slot];
            if (count == GUEST_MAX_FLOPPY_MEDIA) goto invalid;
            for (size_t index = 0; index < count; ++index)
                if (strcmp(options.guest.floppies[slot][index], mount + 2) == 0) goto invalid;
            options.guest.floppies[slot][options.guest.floppy_count[slot]++] = mount + 2;
        }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
        else if (strcmp(argument, "--load-address") == 0) {
            char *end;
            const char *address = argv[index++];
            errno = 0;
            unsigned long long parsed = strtoull(address, &end, 0);
            if (*address < '0' || *address > '9' || *end || errno || parsed == 0 || parsed >= 0x100000u || (parsed & 15u)) goto invalid;
            options.guest.load_address = (uint32_t)parsed;
        } else if (strcmp(argument, "--dpmi-memory") == 0) {
            char *end;
            const char *size = argv[index++];
            errno = 0;
            unsigned long long parsed = strtoull(size, &end, 10);
            if (*size < '0' || *size > '9' || *end || errno || parsed == 0 || parsed > UINT32_MAX) goto invalid;
            options.guest.dpmi_memory_mib = (uint32_t)parsed;
        }
#endif
#if defined(CX_HAS_FLOPPIES) && !defined(CX_RETRO_GUI)
        else if (strcmp(argument, "--audio-wav") == 0) {
            if (!argv[index][0] || options.audio_wav_path) goto invalid;
            options.audio_wav_path = argv[index++];
            options.guest.enable_audio = 1;
        }
#endif
#if defined(CX_RETRO_GUI)
        else if (strcmp(argument, "--frame") == 0) options.frame_path = argv[index++];
#ifdef CX_NATIVE_WINDOWS
        else if (strcmp(argument, "--ui-tree") == 0) {
            if (options.ui_tree_path || !argv[index][0]) goto invalid;
            options.ui_tree_path = argv[index++];
        } else if (strcmp(argument, "--ui-input") == 0) {
            if (options.ui_input_path || !argv[index][0]) goto invalid;
            options.ui_input_path = argv[index++];
        }
#endif
        else if (strcmp(argument, "--host-key") == 0) {
            static const struct { const char *name; unsigned usage; } keys[] = {
                {"right-ctrl", 0xe4u}, {"left-ctrl", 0xe0u}, {"right-alt", 0xe6u}, {"left-alt", 0xe2u}, {"f12", 0x45u}
            };
            const char *name = argv[index++];
            if (options.host_key) goto invalid;
            for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
                if (!strcmp(name, keys[i].name)) options.host_key = keys[i].usage;
            }
            if (!options.host_key) goto invalid;
            options.host_key_name = name;
        }
#elif defined(CX_RETRO_CONSOLE) && defined(CX_HAS_FLOPPIES)
        else if (strcmp(argument, "--screen-text") == 0) options.screen_text_path = argv[index++];
        else if (strcmp(argument, "--screenshot") == 0) {
            if (!argv[index] || !argv[index][0]) goto invalid;
            options.screenshot_path = argv[index++];
        }
#endif
        else if (strcmp(argument, "--max-steps") == 0) {
            char *end;
            const char *count = argv[index++];
            errno = 0;
            unsigned long long parsed = strtoull(count, &end, 10);
            if (*count < '0' || *count > '9' || *end || errno || parsed > SIZE_MAX) goto invalid;
            options.max_steps = (size_t)parsed;
#ifdef CX_NATIVE_ANDROID
            if (!options.max_steps) options.max_steps = RETRO_DEFAULT_MAX_STEPS;
#endif
        } else if (strcmp(argument, "--run-ms") == 0) {
            char *end;
            const char *count = argv[index++];
            errno = 0;
            unsigned long long parsed = strtoull(count, &end, 10);
            if (*count < '0' || *count > '9' || *end || errno) goto invalid;
            options.max_ms = (uint64_t)parsed;
        } else if (strcmp(argument, "--cycles") == 0) {
            const char *count = argv[index++];
            if (strcmp(count, "max") == 0) options.cycles = 0u;
            else {
                char *end;
                errno = 0;
                unsigned long long parsed = strtoull(count, &end, 10);
                if (*count < '0' || *count > '9' || *end || errno || parsed > SIZE_MAX) goto invalid;
                options.cycles = (size_t)parsed;
            }
        } else if (strcmp(argument, "--autokey") == 0) {
            char *end;
            const char *count = argv[index++];
            errno = 0;
            unsigned long long parsed = strtoull(count, &end, 10);
            if (*count < '0' || *count > '9' || *end || errno) goto invalid;
            options.autokey_ms = (uint64_t)parsed;
        } else if (strcmp(argument, "--autokeys") == 0) {
            options.autokey_keys = argv[index++];
            if (!options.autokey_keys || !options.autokey_keys[0]) goto invalid;
        } else goto invalid;
    }

    if (index < argc) {
        options.guest.path = argv[index];
        options.guest.argc = argc - index;
        options.guest.argv = argv + index;
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        if (options.guest.windows_command_line && options.guest.argc > 1) goto invalid;
#endif
#if defined(CX_RETRO_CPM) || defined(CX_RETRO_UNIVERSAL)
        program = program_with_extension(options.guest.path);
        if (program) options.guest.path = program;
#endif
#if !defined(CX_NATIVE_ANDROID) && !defined(CX_RETRO_DOS)
        if (!options.guest.workdir) {
            directory = program_directory(options.guest.path);
            if (!directory) {
                free(program);
                return 2;
            }
            options.guest.workdir = directory;
        }
#endif
    }
#ifdef CX_RETRO_SAVE_STATE
    if (state_slot >= 0) {
        /* A slot is a state file beside the program: resume from it when it is
         * there, and write it when the run ends. Explicit paths take precedence. */
        size_t size;
        FILE *existing;
        if (!options.guest.path) goto invalid;
        size = strlen(options.guest.path) + 16u;
        state_slot_path = malloc(size);
        if (!state_slot_path) {
            free(directory);
            free(program);
            return 2;
        }
        snprintf(state_slot_path, size, "%s.%d.xst", options.guest.path, state_slot);
        if (!options.save_state_path) options.save_state_path = state_slot_path;
        existing = options.load_state_path ? NULL : xxemul_fopen_utf8(state_slot_path, "rb");
        if (existing) {
            fclose(existing);
            options.load_state_path = state_slot_path;
        }
    }
    if ((options.save_state_path || options.load_state_path) && !options.guest.path) goto invalid;
#endif
    int use_script = options.script_path != NULL;
#ifdef CX_NATIVE_WINDOWS
    if (use_script && options.ui_script_path) goto invalid;
    use_script |= options.ui_script_path != NULL;
#endif
    if ((use_script && !options.guest.path) || (options.script_options && !use_script)) goto invalid;
    if (options.trace_path && !options.trace_limit) options.trace_limit = RETRO_TRACE_DEFAULT_LIMIT;
#ifdef CX_NATIVE_WINDOWS
    if (options.ui_script_path && !options.guest.registry_file) {
        script_registry = script_registry_path(options.guest.workdir);
        if (!script_registry) {
            fputs(CX_RETRO_NAME ": cannot allocate the guest registry path\n", stderr);
            free(directory);
            free(state_slot_path);
            free(program);
            return 2;
        }
        options.default_registry_file = script_registry;
    }
#endif
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    /* A .NET program runs to its end within one step, where the step count of
     * the frontend cannot stop it. */
    options.guest.managed_limit = options.max_steps ? options.max_steps : UINT64_MAX;
#ifdef CX_RETRO_GUI
    /* The window does not answer meanwhile, so it always needs an end. */
    if (!options.max_steps) options.guest.managed_limit = UINT64_C(100000000);
#endif
#endif
    if (options.script_path) {
        int frontend_output = options.smoke || options.frame_path || options.trace_limit || options.disasm_path ||
                              options.save_state_path || options.load_state_path;
#ifdef CX_RETRO_GUI
        frontend_output |= options.host_key != 0;
#ifdef CX_NATIVE_WINDOWS
        frontend_output |= options.ui_tree_path || options.ui_input_path;
#endif
#endif
#ifdef CX_HAS_FLOPPIES
        frontend_output |= options.screen_text_path || options.screenshot_path || options.audio_wav_path;
#endif
        if (frontend_output) {
            fputs(CX_RETRO_NAME ": --script cannot be combined with interactive frontend or capture options\n", stderr);
            free(directory);
            free(state_slot_path);
            free(program);
            return 2;
        }
        result = retro_script_run(&options);
    } else {
#if defined(CX_RETRO_GUI)
        if (options.smoke && !options.guest.path) goto invalid;
#ifdef CX_NATIVE_WINDOWS
        if (options.ui_input_path && !options.ui_tree_path) goto invalid;
#endif
        result = retro_gui_run(&options);
#else
        if (!options.guest.path) goto invalid;
#ifdef CX_NATIVE_WINDOWS
        if (options.ui_script_path) result = retro_windows_script_run(&options);
        else
#endif
            result = retro_terminal_run(&options);
#endif
    }
#ifdef CX_NATIVE_WINDOWS
    free(script_registry);
#endif
    free(directory);
    free(state_slot_path);
    free(program);
    return result;

invalid:
#ifdef CX_NATIVE_WINDOWS
    free(script_registry);
#endif
    free(directory);
    free(state_slot_path);
    free(program);
    fputs(CX_RETRO_NAME ": invalid arguments (see --help)\n", stderr);
    return 2;
}

#ifdef _WIN32
/* CommandLineToArgvW() for a line without quotes behind the program's name;
 * NULL for any other. That function brings SHELL32, USER32 and GDI32 into
 * the process, which takes longer than the rest of a short run. */
static wchar_t **split_simple_command(const wchar_t *line, int *count)
{
    const wchar_t *at = line, *rest;
    const int quoted = *line == L'"';
    size_t length;
    wchar_t **list, *text;
    if (quoted) {
        for (at = ++line; *at != L'"'; ++at)
            if (*at < L' ') return NULL;
        rest = at + 1;
        if (*rest && *rest != L' ' && *rest != L'\t') return NULL;
    } else {
        if (*line <= L' ') return NULL;
        while (*at > L' ' && *at != L'"') ++at;
        rest = at;
    }
    for (length = 0; rest[length]; ++length)
        if (rest[length] == L'"' || (rest[length] < L' ' && rest[length] != L'\t')) return NULL;
    /* No more arguments than every second character, and the program. */
    list = LocalAlloc(LMEM_FIXED, (length / 2 + 3) * sizeof(*list) + ((size_t)(at - line) + length + 2) * sizeof(*text));
    if (!list) return NULL;
    text = (wchar_t *)(void *)(list + length / 2 + 3);
    *count = 0;
    list[(*count)++] = text;
    memcpy(text, line, (size_t)(at - line) * sizeof(*text));
    text += at - line;
    *text++ = 0;
    while (*rest) {
        if (*rest == L' ' || *rest == L'\t') {
            ++rest;
            continue;
        }
        list[(*count)++] = text;
        while (*rest && *rest != L' ' && *rest != L'\t') *text++ = *rest++;
        *text++ = 0;
    }
    list[*count] = NULL;
    return list;
}

static int windows_start(void)
{
    int argc = 0;
    int result = 2;
    wchar_t **wide = split_simple_command(GetCommandLineW(), &argc);
    if (!wide) wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wide) return result;
    char **argv = calloc((size_t)argc + 1, sizeof(*argv));
    if (argv) {
        int i = 0;
        for (; i < argc; ++i) {
            int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, NULL, 0, NULL, NULL);
            if (!length || !(argv[i] = malloc((size_t)length))) break;
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, argv[i], length, NULL, NULL)) break;
        }
        if (i == argc) result = start(argc, (const char *const *)argv);
        for (i = 0; i < argc; ++i) free(argv[i]);
        free(argv);
    }
    LocalFree(wide);
    return result;
}

#ifdef CX_RETRO_GUI
int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    (void)instance;
    (void)previous;
    (void)command;
    (void)show;
    return windows_start();
}
#else
int main(void)
{
    return windows_start();
}
#endif
#else
int main(int argc, char **argv)
{
    return start(argc, (const char *const *)argv);
}
#endif
