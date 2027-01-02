#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "retro_frontend.h"
#include "retro_disasm.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>

#if defined(CX_RETRO_TUI) || (defined(CX_RETRO_CONSOLE) && defined(CX_HAS_FLOPPIES))
#include "retro_screen.h"
#endif
#if defined(CX_RETRO_CONSOLE) && defined(CX_HAS_FLOPPIES)
#include <xxfclib/io/xx_io.h>
#include <stdlib.h>
#include <xxemul/xxemul.h>
#endif
#ifdef CX_HAS_FLOPPIES
#include <xxemul/xxemul_audio.h>
#endif

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#define TERMINAL_FD(stream) _fileno(stream)
#define TERMINAL_ISATTY(fd) _isatty(fd)
#else
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#define TERMINAL_FD(stream) fileno(stream)
#define TERMINAL_ISATTY(fd) isatty(fd)
#endif

#ifdef CX_RETRO_GUEST_CPU
static xxemul_console_mode terminal_input_mode(void)
{
    const int fd = TERMINAL_FD(stdin);
    if (fd < 0) return XXEMUL_CONSOLE_LIVE;
#ifdef _WIN32
    DWORD type = GetFileType((HANDLE)_get_osfhandle(fd));
    if (type == FILE_TYPE_DISK) return XXEMUL_CONSOLE_FILE;
    if (type == FILE_TYPE_CHAR) return XXEMUL_CONSOLE_DEVICE;
#else
    struct stat status;
    if (!fstat(fd, &status)) {
        if (S_ISREG(status.st_mode)) return XXEMUL_CONSOLE_FILE;
        if (S_ISCHR(status.st_mode)) return XXEMUL_CONSOLE_DEVICE;
    }
#endif
    return XXEMUL_CONSOLE_LIVE;
}

/* A guest can ask for the size of a redirected input file. */
static void terminal_input_size(xxemul *emulator)
{
    const int fd = TERMINAL_FD(stdin);
#ifdef _WIN32
    const __int64 size = _filelengthi64(fd), position = _telli64(fd);
#else
    struct stat status;
    const off_t position = lseek(fd, 0, SEEK_CUR);
    /* The files of /proc report no size and still have data. */
    const off_t size = fstat(fd, &status) || !status.st_size ? -1 : status.st_size;
#endif
    if (size >= 0 && position >= 0 && position <= size)
        (void)xxemul_console_set_input_size(emulator, (uint64_t)size, (uint64_t)position);
}

static int terminal_output_kind(FILE *stream)
{
    const int fd = TERMINAL_FD(stream);
    if (fd < 0) return XXEMUL_OUTPUT_FILE;
#ifdef _WIN32
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    DWORD type = GetFileType(handle), mode;
    if (type == FILE_TYPE_PIPE) return XXEMUL_OUTPUT_PIPE;
    /* _isatty also succeeds for NUL. Only a console has a mode. */
    if (type == FILE_TYPE_CHAR) return GetConsoleMode(handle, &mode) ? XXEMUL_OUTPUT_CONSOLE : XXEMUL_OUTPUT_DEVICE;
#else
    if (TERMINAL_ISATTY(fd)) return XXEMUL_OUTPUT_CONSOLE;
    struct stat status;
    if (!fstat(fd, &status)) {
        if (S_ISFIFO(status.st_mode) || S_ISSOCK(status.st_mode)) return XXEMUL_OUTPUT_PIPE;
        if (S_ISCHR(status.st_mode)) return XXEMUL_OUTPUT_DEVICE;
    }
#endif
    return XXEMUL_OUTPUT_FILE;
}

/* Where a redirected standard stream is in its file. The context counts the
 * moves of the input: the bytes read before one are out of date. */
static int64_t terminal_file(void *context, int channel, xxemul_console_file_op op, int64_t offset)
{
    FILE *stream = channel == 0 ? stdin : channel == 1 ? stdout : stderr;
    const int fd = TERMINAL_FD(stream);
    if (fd < 0) return -1;
    if (channel) fflush(stream);
#ifdef _WIN32
    if (GetFileType((HANDLE)_get_osfhandle(fd)) != FILE_TYPE_DISK) return -1;
    if (op == XXEMUL_CONSOLE_FILE_SIZE) return _filelengthi64(fd);
    if (op >= XXEMUL_CONSOLE_FILE_CREATED) {
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(fd), &info)) return -1;
        const FILETIME time = op == XXEMUL_CONSOLE_FILE_CREATED ? info.ftCreationTime :
                              op == XXEMUL_CONSOLE_FILE_ACCESSED ? info.ftLastAccessTime : info.ftLastWriteTime;
        if (op == XXEMUL_CONSOLE_FILE_INDEX) return (int64_t)((uint64_t)info.nFileIndexHigh << 32 | info.nFileIndexLow);
        return (int64_t)((uint64_t)time.dwHighDateTime << 32 | time.dwLowDateTime);
    }
    if (op == XXEMUL_CONSOLE_FILE_RESIZE) return _chsize_s(fd, offset) ? -1 : offset;
    const int64_t position = _lseeki64(fd, op == XXEMUL_CONSOLE_FILE_SEEK ? offset : 0,
                                       op == XXEMUL_CONSOLE_FILE_SEEK ? SEEK_SET : SEEK_CUR);
#else
    struct stat status;
    if (fstat(fd, &status) || !S_ISREG(status.st_mode)) return -1;
    if (op == XXEMUL_CONSOLE_FILE_SIZE) return (int64_t)status.st_size;
    if (op >= XXEMUL_CONSOLE_FILE_CREATED) {
        /* POSIX has no time of creation. */
        if (op == XXEMUL_CONSOLE_FILE_INDEX) return (int64_t)((uint64_t)status.st_ino & INT64_MAX);
        return ((int64_t)(op == XXEMUL_CONSOLE_FILE_ACCESSED ? status.st_atime : status.st_mtime) + INT64_C(11644473600)) * 10000000;
    }
    if ((int64_t)(off_t)offset != offset) return -1;
    if (op == XXEMUL_CONSOLE_FILE_RESIZE) return ftruncate(fd, (off_t)offset) ? -1 : offset;
    const int64_t position = (int64_t)lseek(fd, op == XXEMUL_CONSOLE_FILE_SEEK ? (off_t)offset : 0,
                                            op == XXEMUL_CONSOLE_FILE_SEEK ? SEEK_SET : SEEK_CUR);
#endif
    if (!channel && op == XXEMUL_CONSOLE_FILE_SEEK && position >= 0) ++*(unsigned *)context;
    return position;
}
#endif

/* Monotonic millisecond clock and sleep, used for DOSBox-style cycle pacing.
 * Shared by every CX*Emulator through retro_terminal_run. */
static uint64_t retro_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

static void retro_sleep_ms(unsigned milliseconds)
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

typedef struct terminal_input {
    int tty, restore;
#ifdef _WIN32
    HANDLE handle;
    DWORD original_mode;
    ULONGLONG empty_at; /* when there was no key */
    unsigned repetitions;
    uint8_t ascii, scan;
#else
    struct termios original;
#endif
} terminal_input;

static volatile sig_atomic_t terminal_interrupted;

#ifndef _WIN32
static void terminal_interrupt(int signal_number)
{
    terminal_interrupted = signal_number;
}
#endif

static terminal_input input_start(int interactive)
{
    terminal_input input = {0};
    input.tty = interactive && TERMINAL_ISATTY(TERMINAL_FD(stdin));
#ifdef _WIN32
    int input_fd = TERMINAL_FD(stdin);
    int output_fd = TERMINAL_FD(stdout);
    int error_fd = TERMINAL_FD(stderr);
    if (input.tty) {
        input.handle = (HANDLE)_get_osfhandle(input_fd);
        input.tty = GetConsoleMode(input.handle, &input.original_mode) != 0;
        if (input.tty) {
            DWORD raw = input.original_mode & ~(ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
            input.restore = SetConsoleMode(input.handle, raw) != 0;
        }
    }
    if (interactive && !input.tty && input_fd >= 0) _setmode(input_fd, _O_BINARY);
    if (output_fd >= 0 && !TERMINAL_ISATTY(output_fd)) _setmode(output_fd, _O_BINARY);
    if (error_fd >= 0 && !TERMINAL_ISATTY(error_fd)) _setmode(error_fd, _O_BINARY);
#else
    if (input.tty && tcgetattr(STDIN_FILENO, &input.original) == 0) {
        struct termios raw = input.original;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
#ifdef CX_RETRO_TUI
        raw.c_lflag &= (tcflag_t)~ISIG;
#endif
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        input.restore = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
    }
#endif
    return input;
}

static void input_finish(const terminal_input *input)
{
#ifdef _WIN32
    if (input->restore) SetConsoleMode(input->handle, input->original_mode);
#else
    if (input->restore) tcsetattr(STDIN_FILENO, TCSANOW, &input->original);
#endif
}

#ifdef _WIN32
static int windows_console_key(terminal_input *input, int wait, uint8_t *ascii, uint8_t *scan)
{
    while (!input->repetitions) {
        DWORD count;
        if (!wait) {
            /* Asking the console takes long when the computer is busy. */
            if (input->empty_at && GetTickCount64() - input->empty_at < 20u) return 0;
            if (!GetNumberOfConsoleInputEvents(input->handle, &count)) return -1;
            if (!count) {
                input->empty_at = GetTickCount64();
                return 0;
            }
        }
        INPUT_RECORD event;
        if (!ReadConsoleInputW(input->handle, &event, 1, &count)) return -1;
        input->empty_at = 0;
        if (event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown) continue;

        const KEY_EVENT_RECORD *key = &event.Event.KeyEvent;
        WCHAR character = key->uChar.UnicodeChar;
        WORD virtual_key = key->wVirtualKeyCode;
        char byte = 0;
        if (character >= 128) {
            BOOL substituted = FALSE;
            if (WideCharToMultiByte(CP_OEMCP, WC_NO_BEST_FIT_CHARS, &character, 1, &byte, 1, NULL, &substituted) != 1 ||
                substituted) continue;
        } else if (character) {
            byte = (char)character;
        } else if (!((virtual_key >= VK_PRIOR && virtual_key <= VK_DOWN) ||
                     (virtual_key >= VK_F1 && virtual_key <= VK_F12) || virtual_key == VK_INSERT || virtual_key == VK_DELETE)) {
            continue;
        }
        input->ascii = (uint8_t)byte;
        input->scan = (uint8_t)key->wVirtualScanCode;
        input->repetitions = key->wRepeatCount ? key->wRepeatCount : 1;
    }
    --input->repetitions;
    *ascii = input->ascii;
    *scan = input->scan;
    return 1;
}
#endif

/* -1 means end/error, zero means no key, 1 means a byte or extended key. */
static int input_key(terminal_input *input, int wait, uint8_t *ascii, uint8_t *scan)
{
    int value;
    *scan = 0;
#ifdef _WIN32
    if (input->tty) return windows_console_key(input, wait, ascii, scan);
    int fd = TERMINAL_FD(stdin);
    if (fd < 0) return -1;
    intptr_t os_handle = _get_osfhandle(fd);
    if (os_handle == -1) return -1;
    HANDLE handle = (HANDLE)os_handle;
    DWORD type = GetFileType(handle);
    if (!wait && type == FILE_TYPE_PIPE) {
        DWORD available = 0;
        if (!PeekNamedPipe(handle, NULL, 0, NULL, &available, NULL)) return -1;
        if (!available) return 0;
    } else if (!wait && type != FILE_TYPE_DISK) {
        return 0;
    }
    unsigned char byte;
    if (_read(fd, &byte, 1) != 1) return -1;
    value = byte;
#else
    (void)input;
    fd_set readers;
    struct timeval zero = {0, 0};
    FD_ZERO(&readers);
    FD_SET(STDIN_FILENO, &readers);
    int available = select(STDIN_FILENO + 1, &readers, NULL, NULL, wait ? NULL : &zero);
    if (available < 0) return errno == EINTR ? 0 : -1;
    if (!available) return 0;
    unsigned char byte;
    ssize_t count = read(STDIN_FILENO, &byte, 1);
    if (count < 0 && errno == EINTR) return 0;
    if (count != 1) return -1;
    value = byte;
#endif
    *ascii = (uint8_t)value;
    return 1;
}

/* A person sits at the terminal of a guest that writes escape sequences. */
static int console_escapes;

static void console_output(void *context, int stream, const void *bytes, size_t size)
{
    (void)context;
    FILE *target = stream == 2 ? stderr : stdout;
    /* A shell asks where the cursor is before it reads a line. Nobody answers: the reply would come as typed keys. */
    if (console_escapes && size >= 4u && !memcmp((const char *)bytes + size - 4u, "\033[6n", 4u)) size -= 4u;
    fwrite(bytes, 1, size, target);
    fflush(target);
}

#ifdef CX_RETRO_TUI
static void display_size(unsigned *columns, unsigned *rows)
{
    *columns = RETRO_COLS;
    *rows = RETRO_ROWS + 1;
#ifdef _WIN32
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
        *columns = (unsigned)(info.srWindow.Right - info.srWindow.Left + 1);
        *rows = (unsigned)(info.srWindow.Bottom - info.srWindow.Top + 1);
    }
#else
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row && size.ws_col) {
        *columns = size.ws_col;
        *rows = size.ws_row;
    }
#endif
}

static void draw(const retro_screen *screen, const char *status)
{
    unsigned width, height;
    display_size(&width, &height);
    unsigned columns = width < RETRO_COLS ? width : RETRO_COLS;
    unsigned rows = height > RETRO_ROWS ? RETRO_ROWS : height - 1;
    unsigned first = screen->row >= rows ? screen->row + 1 - rows : 0;
    char frame[RETRO_ROWS * (RETRO_COLS + 2)];
    size_t position = 0;
    for (unsigned row = first; row < first + rows; ++row) {
        for (unsigned column = 0; column < columns; ++column) {
            unsigned byte = screen->cells[row][column][0];
            frame[position++] = byte >= 32 && byte < 127 ? (char)byte : '?';
        }
        frame[position++] = '\r';
        frame[position++] = '\n';
    }
    fputs("\033[H", stdout);
    fwrite(frame, 1, position, stdout);
    fputs("\033[J", stdout);
    printf("%.*s", (int)width, status);
    fflush(stdout);
}

/* The Disassembly view replaces the guest screen after the guest stopped. */
static void draw_disassembly(guest_machine *guest, const char *status)
{
    unsigned width, height;
    char text[RETRO_DISASM_LINE];
    retro_disasm_line lines[RETRO_ROWS];
    display_size(&width, &height);
    unsigned rows = height > RETRO_ROWS + 1 ? RETRO_ROWS : height > 2 ? height - 2 : 1;
    size_t count = 0;
#ifdef CX_RETRO_GUEST_CPU
    xxemul *cpu = guest_cpu(guest);
    if (cpu) count = retro_disasm_window(cpu, rows / 2, rows - rows / 2 - 1, lines, rows);
#else
    xxemul *cpu = NULL;
    (void)guest;
#endif
    fputs("\033[H\033[J", stdout);
    if (cpu) {
        uint64_t address = 0;
        xxemul_get_current_address(cpu, &address);
        snprintf(text, sizeof(text), "Disassembly: %s, current 0x%llX", retro_disasm_mode_name(cpu), (unsigned long long)address);
    } else {
        snprintf(text, sizeof(text), "Disassembly: not available for this guest");
    }
    printf("%.*s\r\n", (int)width, text);
    for (size_t i = 0; i < count; ++i) {
        char row[RETRO_DISASM_LINE + 4];
        retro_disasm_format(cpu, &lines[i], text, sizeof(text));
        snprintf(row, sizeof(row), "%s%s", lines[i].current ? "=> " : "   ", text);
        printf("%.*s\r\n", (int)width, row);
    }
    printf("%.*s", (int)width, status);
    fflush(stdout);
}
#endif

#ifdef CX_NATIVE_ANDROID
static void native_trace_hook(void *context, xxemul *cpu)
{
    (void)retro_trace_instruction((retro_trace *)context, cpu);
}
#endif

#if defined(CX_RETRO_CONSOLE) && defined(CX_HAS_FLOPPIES)
static int save_ppm(const char *path, const uint32_t *pixels, unsigned width, unsigned height)
{
    char header[48];
    int length = snprintf(header, sizeof(header), "P6\n%u %u\n255\n", width, height), ok;
    uint8_t *row = malloc((size_t)width * 3u);
    xx_io_device *file = row ? xx_io_file_open(path, "wb") : NULL;
    if (!file) {
        free(row);
        return 0;
    }
    ok = length > 0 && xx_io_write(file, header, (size_t)length) == (ssize_t)length;
    for (unsigned y = 0; ok && y < height; ++y, pixels += width) {
        for (unsigned x = 0; x < width; ++x) {
            row[x * 3 + 0] = (uint8_t)(pixels[x] >> 16);
            row[x * 3 + 1] = (uint8_t)(pixels[x] >> 8);
            row[x * 3 + 2] = (uint8_t)pixels[x];
        }
        ok = xx_io_write(file, row, (size_t)width * 3u) == (ssize_t)((size_t)width * 3u);
    }
    if (xx_io_close(file) != 0) ok = 0;
    free(row);
    return ok;
}

#ifdef CX_HAS_ATARI
/* The picture as the guest has it. Returns -1 when the guest shows none. */
static int save_frame(guest_machine *guest, const char *path)
{
    xxemul_devices *devices = xxemul_devices_create();
    xxemul_video_frame frame;
    unsigned width, height;
    int result = -1;
    if (devices && guest_publish_video(guest, devices) == XXEMUL_STATUS_OK && xxemul_devices_get_frame(devices, &frame) &&
        frame.format == XXEMUL_VIDEO_ARGB32 && xxemul_video_frame_output_size(&frame, &width, &height) == XXEMUL_STATUS_OK) {
        uint32_t *pixels = malloc((size_t)width * height * sizeof(*pixels));
        result = pixels && xxemul_video_render_argb(&frame, pixels, width, NULL, NULL) == XXEMUL_STATUS_OK && save_ppm(path, pixels, width, height);
        free(pixels);
    }
    xxemul_devices_destroy(devices);
    return result;
}
#endif

#ifndef CX_NATIVE_ATARIST
static int save_text_display(guest_machine *guest, const char *path)
{
    uint8_t cells[RETRO_ROWS * RETRO_COLS * 2];
    uint8_t text[RETRO_ROWS * (RETRO_COLS + 1)];
    if (!guest_text(guest, cells, sizeof(cells))) return 0;

    size_t position = 0;
    for (size_t row = 0; row < RETRO_ROWS; ++row) {
        for (size_t column = 0; column < RETRO_COLS; ++column) {
            text[position++] = cells[(row * RETRO_COLS + column) * 2];
        }
        text[position++] = '\n';
    }
    xx_io_device *file = xx_io_file_open(path, "wb");
    if (!file) return 0;
    ssize_t written = xx_io_write(file, text, sizeof(text));
    int closed = xx_io_close(file);
    return written == (ssize_t)sizeof(text) && closed == 0;
}

/* Capture the current emulated video frame (any text or graphics mode) as a
 * binary PPM (P6) at the fixed 640x480 display raster, for visual comparison
 * against a reference emulator. Returns 1 on success. */
static int save_screenshot(guest_machine *guest, const char *path)
{
    xxemul *emulator = guest_cpu(guest);
    uint32_t *pixels;
    int ok;
    if (!emulator) return 0;
    pixels = (uint32_t *)malloc((size_t)XXEMUL_DISPLAY_WIDTH * XXEMUL_DISPLAY_HEIGHT * sizeof(*pixels));
    if (!pixels) return 0;
    if (xxemul_display_render(emulator, pixels, XXEMUL_DISPLAY_WIDTH) != XXEMUL_STATUS_OK) {
        free(pixels);
        return 0;
    }
    ok = save_ppm(path, pixels, XXEMUL_DISPLAY_WIDTH, XXEMUL_DISPLAY_HEIGHT);
    free(pixels);
    return ok;
}
#endif
#endif

/* Human-readable instructions/second, e.g. "1.7M instr/s". */
static void retro_format_ips(char *buffer, size_t size, uint64_t ips)
{
    if (ips >= 1000000000ull) snprintf(buffer, size, "%.1fG instr/s", (double)ips / 1e9);
    else if (ips >= 1000000ull) snprintf(buffer, size, "%.1fM instr/s", (double)ips / 1e6);
    else if (ips >= 1000ull) snprintf(buffer, size, "%.0fK instr/s", (double)ips / 1e3);
    else snprintf(buffer, size, "%llu instr/s", (unsigned long long)ips);
}

#ifndef CX_RETRO_TUI
/* The plain console streams the guest's own output, so the live speed goes in
 * the terminal title, where it does not disturb that stream. */
static void retro_set_title(const char *text)
{
#ifdef _WIN32
    /* A title request waits for the console host; skip it for redirected output. */
    DWORD mode;
    if (GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode)) SetConsoleTitleA(text);
#else
    if (TERMINAL_ISATTY(1)) {
        fputs("\033]0;", stdout);
        fputs(text, stdout);
        fputs("\a", stdout);
        fflush(stdout);
    }
#endif
}
#endif

int retro_terminal_run(const retro_options *options)
{
    char error[512] = {0};
    size_t remaining = options->max_steps;
    int eof = 0, stopped = 0, result = 2;
    uint64_t total_instr = 0u;
    uint64_t speed_start_ms = 0u;
    uint64_t live_accum = 0u, live_ms = 0u, live_ips = 0u;
#ifdef CX_RETRO_SAVE_STATE
    int state_ready = 0; /* the guest holds a machine worth saving (not a failed --load-state) */
#endif
#ifndef CX_NATIVE_OS2
    int previous_cr = 0;
#ifdef CX_RETRO_GUEST_CPU
    unsigned input_moves = 0;
#endif
#endif
    guest_result state = GUEST_RUNNING;
    retro_trace trace = {0};
    guest_options program = options->guest;
#ifdef CX_HAS_FLOPPIES
    xxemul_audio_wav *wav = NULL;
#endif
#ifndef _WIN32
    struct sigaction action = {0}, original_int, original_term;
    action.sa_handler = terminal_interrupt;
    sigemptyset(&action.sa_mask);
    int restore_int = sigaction(SIGINT, &action, &original_int) == 0;
    int restore_term = sigaction(SIGTERM, &action, &original_term) == 0;
#endif
#if defined(CX_NATIVE_ANDROID)
    terminal_input input = input_start(0);
#else
    terminal_input input = input_start(1);
#endif
    /* Native console guests read stdin through the forwarded-key FIFO (the guest's
     * ReadFile/ReadConsoleW on the console-input handle drains it), exactly like the
     * DOS/OS2/Win16 frontends. Do not pre-mark non-tty stdin as EOF: a pipe or a
     * redirected file is valid input and must be forwarded, not discarded. */
    guest_machine *guest = NULL;
#ifdef _WIN32
    HANDLE plain_output = NULL; /* its mode is to be put back */
    DWORD plain_mode = 0;
#endif
#ifdef CX_NATIVE_ANDROID
    if (options->trace_limit) {
        program.native_trace = native_trace_hook;
        program.native_trace_context = &trace;
    }
#endif
#ifdef CX_RETRO_TUI
    retro_screen screen;
    const retro_screen *visible = &screen;
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_OS2)
    retro_screen video;
    retro_screen_clear(&video);
#endif
#ifdef CX_NATIVE_OS2
    xxemul_devices *vio_devices = xxemul_devices_create();
#endif
    retro_screen_clear(&screen);
    int display = input.tty && TERMINAL_ISATTY(TERMINAL_FD(stdout));
#ifdef _WIN32
    HANDLE output_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD output_mode = 0;
    display = display && GetConsoleMode(output_handle, &output_mode) &&
              SetConsoleMode(output_handle, output_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
    guest = guest_open(&program, display ? retro_screen_output : console_output, &screen, error, sizeof(error));
#ifdef CX_RETRO_UNIVERSAL
    if (guest) screen.raw_line_feed = guest_raw_line_feed(guest);
#endif
    if (guest && display) {
        fputs("\033[?1049h\033[?25l\033[?7l\033[2J", stdout);
        draw(&screen, CX_RETRO_NAME "   Ctrl+] Close");
        screen.dirty = 0;
    }
#else
    guest = guest_open(&program, console_output, NULL, error, sizeof(error));
#endif
    if (!guest) goto done;
#ifdef CX_RETRO_SAVE_STATE
    if (options->load_state_path) {
        /* --load-state: the program is loaded and configured; replace its machine
         * with the saved one before the first instruction runs. */
        char state_error[512];
        xxemul_status loaded = guest_load_state(guest, options->load_state_path, state_error, sizeof(state_error));
        if (loaded != XXEMUL_STATUS_OK) {
            snprintf(error, sizeof(error), "cannot load the machine state from '%.200s'. %.200s", options->load_state_path,
                     state_error[0] ? state_error : xxemul_status_string(loaded));
            goto done;
        }
    }
    state_ready = 1;
#endif
    if (!retro_trace_open(&trace, options->trace_limit, options->trace_path, error, sizeof(error))) goto done;
#ifdef CX_RETRO_GUEST_CPU
    if (guest_cpu(guest)) {
        const xxemul_console_mode input_mode = input.tty ? XXEMUL_CONSOLE_INTERACTIVE : terminal_input_mode();
        if (xxemul_console_set_mode(guest_cpu(guest), input_mode) == XXEMUL_STATUS_OK && input_mode == XXEMUL_CONSOLE_FILE)
            terminal_input_size(guest_cpu(guest));
        (void)xxemul_console_set_output_redirected(guest_cpu(guest), terminal_output_kind(stdout), terminal_output_kind(stderr));
        (void)xxemul_console_set_file_callback(guest_cpu(guest), terminal_file, &input_moves);
    }
    console_escapes = input.tty && guest_cpu(guest) && xxemul_console_signals(guest_cpu(guest));
#ifdef _WIN32
    if (console_escapes) {
        HANDLE plain = GetStdHandle(STD_OUTPUT_HANDLE);
        if (GetConsoleMode(plain, &plain_mode) && SetConsoleMode(plain, plain_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) plain_output = plain;
    }
#else
    if (input.restore && guest_cpu(guest) && xxemul_console_signals(guest_cpu(guest))) { /* Ctrl+C and Ctrl+Z are keys for the guest */
        struct termios raw;
        if (tcgetattr(STDIN_FILENO, &raw) == 0) {
            raw.c_lflag &= (tcflag_t)~ISIG;
            (void)tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        }
    }
#endif
#endif
#ifdef CX_HAS_FLOPPIES
    if (options->audio_wav_path) {
        xxemul_status open_status;
        wav = xxemul_audio_wav_open(options->audio_wav_path, &open_status);
        if (!wav) {
            snprintf(error, sizeof(error), "Cannot open audio capture. %s", xxemul_status_string(open_status));
            goto done;
        }
    }
#endif

    int pending = 0;
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_UNIVERSAL)
    unsigned serial_deliver = 0u; /* COM ports still awaiting the current stdin byte. */
#endif
    uint8_t ascii = 0, scan = 0;
    uint16_t ahead[1024];
    size_t ahead_first = 0, ahead_count = 0;
    /* DOSBox-style pacing: run at most (cycles * slice) instructions per time
     * slice, then sleep out the rest of the slice. 0 cycles disables it. */
    const unsigned pace_slice_ms = 10u;
    uint64_t pace_slice_start = options->cycles ? retro_now_ms() : 0u;
    size_t pace_budget = options->cycles ? options->cycles * pace_slice_ms : 0u;
#ifdef CX_HAS_GUEST_CLOCK
    /* A machine with a clock takes the speed itself, and waits when its time is ahead of the host's. */
    const int own_speed = options->cycles && guest_set_speed(guest, options->cycles);
    size_t clock_steps = 1u;
    int hold = 0; /* the guest is ahead of the host */
    uint64_t clock_host = pace_slice_start, clock_guest = own_speed ? guest_time_us(guest) / 1000u : 0u;
#endif
    uint64_t run_start_ms = options->max_ms ? retro_now_ms() : 0u;
    uint64_t autokey_next_ms = options->autokey_ms ? retro_now_ms() + options->autokey_ms : 0u;
    speed_start_ms = retro_now_ms();
    unsigned autokey_toggle = 0u;
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
    int files_dropped = 0;
#endif
    while (!stopped && !terminal_interrupted) {
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
        if (!files_dropped && options->guest.drop_count &&
            guest_windows_drop_files(guest, 8, 8, options->guest.drop_files,
                                     options->guest.drop_count) == XXEMUL_STATUS_OK)
            files_dropped = 1;
#endif
        if (options->autokey_ms && (state == GUEST_RUNNING || state == GUEST_WAITING) &&
            retro_now_ms() >= autokey_next_ms) {
            /* Inject one benign key so an input-gated title advances. Alternate
             * Space and Enter: between them they satisfy "press any key" prompts
             * and single-choice confirms without the destructive effect a guessed
             * key (Esc/Q/Y) could have. Routed through the same forward-key path
             * host input uses, so it lands in the guest's keyboard FIFO. */
            if (options->autokey_keys && options->autokey_keys[0]) {
                size_t count = strlen(options->autokey_keys);
                retro_forward_key(guest, (unsigned char)options->autokey_keys[autokey_toggle++ % count], 0);
            } else {
                retro_forward_key(guest, (autokey_toggle++ & 1u) ? '\r' : ' ', 0);
            }
            autokey_next_ms = retro_now_ms() + options->autokey_ms;
        }
        if (options->max_ms && (state == GUEST_RUNNING || state == GUEST_WAITING) &&
            retro_now_ms() - run_start_ms >= options->max_ms) {
            /* Wall-clock limit reached: leave the loop with the guest still live so
             * the post-loop --screenshot grabs the current frame. */
            if (result == 2) result = 0;
            break;
        }
#ifdef CX_HAS_GUEST_CLOCK
        if (own_speed) {
            const uint64_t guest_ms = guest_time_us(guest) / 1000u - clock_guest, host_ms = retro_now_ms() - clock_host;
            hold = guest_ms > host_ms + 20u;
            if (guest_ms > host_ms) retro_sleep_ms(hold ? 20u : (unsigned)(guest_ms - host_ms));
            else if (host_ms > guest_ms + 200u) clock_host += host_ms - guest_ms; /* it was held up */
            pace_budget = RETRO_BATCH;
        } else
#endif
        if (options->cycles && state == GUEST_RUNNING && pace_budget == 0u) {
            uint64_t now = retro_now_ms();
            uint64_t slice_end = pace_slice_start + pace_slice_ms;
            if (now < slice_end) retro_sleep_ms((unsigned)(slice_end - now));
            pace_slice_start = retro_now_ms();
            pace_budget = options->cycles * pace_slice_ms;
        }
#ifdef CX_RETRO_GUEST_CPU
        if (input_moves) { /* the guest moved in its input file */
            input_moves = 0;
            pending = eof = previous_cr = 0;
            ahead_count = 0;
        }
#endif
#if defined(CX_NATIVE_WIN16) || defined(CX_RETRO_UNIVERSAL)
        if (state == GUEST_WAITING && eof && guest_answer_default(guest)) state = GUEST_RUNNING;
#endif
        if (state == GUEST_WAITING && eof) {
            /* Under --run-ms (headless frame grab), a title that reaches a
             * "press a key" wait has already drawn: keep it on screen until the
             * wall-clock limit instead of aborting, so --screenshot captures it.
             * With --autokey, do NOT skip the step: fall through so the guest
             * runs and drains the keyboard FIFO (the injected Space/Enter above),
             * advancing past the prompt; a short sleep avoids a busy spin. */
            if (options->max_ms) {
                if (!options->autokey_ms) { retro_sleep_ms(5); continue; }
                retro_sleep_ms(2);
            } else {
                snprintf(error, sizeof(error), "guest is waiting for input but stdin is exhausted");
                break;
            }
        }
        /* A program that reads nothing: what is typed waits here, but Ctrl+C, Ctrl+Z and Ctrl+\ reach it. */
        uint8_t next, next_scan;
        while (pending && console_escapes && !eof && input_key(&input, 0, &next, &next_scan) > 0) {
            if (next == 3 || next == 26 || next == 28) {
                ascii = next;
                scan = 0;
                ahead_count = 0;
                break;
            }
            if (ahead_count < sizeof(ahead) / sizeof(ahead[0])) ahead[(ahead_first + ahead_count++) % (sizeof(ahead) / sizeof(ahead[0]))] = (uint16_t)(next | next_scan << 8);
        }
        int typed_ahead = !pending && ahead_count;
        if (typed_ahead) {
            ascii = (uint8_t)ahead[ahead_first];
            scan = (uint8_t)(ahead[ahead_first] >> 8);
            ahead_first = (ahead_first + 1u) % (sizeof(ahead) / sizeof(ahead[0]));
            --ahead_count;
        }
        /* Fill one character per batch so long-running keyboard polls also see input. */
        int available = pending || typed_ahead ? 1 : eof ? 0 : input_key(&input, state == GUEST_WAITING, &ascii, &scan);
        if (available < 0) {
            eof = 1;
#ifdef CX_RETRO_GUEST_CPU
            /* A terminal guest now reads what is left and then end of file. */
            if (guest_cpu(guest) && xxemul_console_set_mode(guest_cpu(guest), XXEMUL_CONSOLE_ENDED) == XXEMUL_STATUS_OK) state = GUEST_RUNNING;
#endif
            if (state == GUEST_WAITING) continue;
        }
        if (available > 0) {
#ifdef CX_RETRO_GUEST_CPU
            /* Raw keyboard: Ctrl+C stops a terminal guest, as it would its shell job. A Linux or BSD
             * guest gets the key: its own terminal sends the signal to the program in front. */
            if (input.tty && ascii == 3 && guest_cpu(guest) && xxemul_console_program(guest_cpu(guest)) && !xxemul_console_signals(guest_cpu(guest))) {
                terminal_interrupted = SIGINT;
                break;
            }
#endif
#ifdef CX_RETRO_TUI
            if (display && ascii == 29) {
                result = 0;
                break;
            }
#endif
#if defined(CX_RETRO_DOS) || defined(CX_NATIVE_WINDOWS) || defined(CX_NATIVE_WIN16) || defined(CX_NATIVE_OS2) || defined(CX_NATIVE_LINUX) || defined(CX_NATIVE_FREEBSD) || defined(CX_NATIVE_NETBSD) || defined(CX_NATIVE_OPENBSD) || defined(CX_NATIVE_MACOS) || defined(CX_NATIVE_AMIGAOS) || defined(CX_RETRO_UNIVERSAL)
            if (program.serial_stdin) {
                /* Fan host stdin into every selected COM port's receive FIFO
                   (serial_stdin is a bitmask, bit N = COM(N+1)). A fresh byte
                   targets all selected ports; serial_deliver tracks the ports
                   that have not taken this byte yet, so a full FIFO on one port
                   never duplicates the byte on another. Windows guests read these
                   through a ReadFile on a COMn handle. */
                xxemul *cpu = guest_cpu(guest);
                unsigned com;
                if (!pending) serial_deliver = (unsigned)program.serial_stdin;
                for (com = 0u; cpu && com < 4u; ++com) {
                    if ((serial_deliver & (1u << com)) &&
                        xxemul_serial_input(cpu, com, &ascii, 1u) != 0u)
                        serial_deliver &= ~(1u << com);
                }
                pending = cpu ? (serial_deliver != 0u) : 0;
            } else
#endif
            {
#ifdef CX_NATIVE_OS2
            pending = !retro_forward_key(guest, ascii, scan);
#else
            /* Redirected Windows input is a byte stream. Its CRT decides
             * whether to translate CRLF, including across reads. */
#if defined(CX_NATIVE_WINDOWS) || defined(CX_RETRO_UNIVERSAL)
            if (!input.tty
#ifdef CX_RETRO_UNIVERSAL
                && guest_windows_stdin(guest)
#endif
            ) {
                /* Fill the reader's queue with available bytes only.
                 * A pipe writer may still be waiting for the guest's reply. */
                do {
                    /* Keyboard frontends discard an empty key. A redirected NUL is data. */
                    pending = xxemul_console_push_key(guest_cpu(guest), ascii, 0) != XXEMUL_STATUS_OK;
                } while (!pending && input_key(&input, 0, &ascii, &scan) > 0);
            } else
#endif
            if (pending || ascii != '\n' || !previous_cr || input.tty) {
                pending = !retro_forward_key(guest, ascii == '\n' ? '\r' : ascii, scan);
            }
            previous_cr = ascii == '\r';
#endif
            }
        }
        size_t batch = remaining && remaining < RETRO_BATCH ? remaining : RETRO_BATCH;
        if (options->cycles && pace_budget && pace_budget < batch) batch = pace_budget;
#ifdef CX_HAS_ATARI
        if (!own_speed && wav && batch > 100u && guest_time_us(guest)) batch = 100u; /* a waiting guest steps from event to event */
#endif
        uint64_t executed = 0;
#ifdef CX_HAS_GUEST_CLOCK
        if (own_speed) { /* in small parts: the time of a step changes on the way */
            const uint64_t begin = guest_time_us(guest);
            uint64_t now = begin;
            while (!hold && executed < batch && now - begin < 10000u) {
                const uint64_t before = now;
                const size_t steps = batch - (size_t)executed < clock_steps ? batch - (size_t)executed : clock_steps;
                uint64_t done = 0;
                state = retro_trace_run(&trace, guest, steps, &done);
                executed += done;
                now = guest_time_us(guest);
                clock_steps = guest_clock_steps(clock_steps, now - before);
                if (state > GUEST_WAITING || done < steps) break;
            }
        } else
#endif
        state = retro_trace_run(&trace, guest, batch, &executed);
        total_instr += executed;
        live_accum += executed;
        if (options->cycles) pace_budget -= executed < pace_budget ? (size_t)executed : pace_budget;
#ifdef CX_HAS_FLOPPIES
        if (wav) {
            int16_t pcm[1024];
            size_t frames;
            xxemul_status write_status = XXEMUL_STATUS_OK;
            while (write_status == XXEMUL_STATUS_OK &&
                   (frames = guest_audio_read(guest, pcm, sizeof(pcm) / sizeof(pcm[0]))) != 0)
                write_status = xxemul_audio_wav_write(wav, pcm, frames);
            if (write_status != XXEMUL_STATUS_OK) {
                snprintf(error, sizeof(error), "Cannot write audio capture. %s", xxemul_status_string(write_status));
                break;
            }
        }
#endif
        if (remaining) {
            remaining -= (size_t)executed;
            if (!remaining && (state == GUEST_RUNNING || state == GUEST_WAITING)) {
                snprintf(error, sizeof(error), "guest instruction limit reached");
                break;
            }
        }
        int speed_tick = 0;
        {
            uint64_t speed_now = retro_now_ms();
            if (!live_ms) live_ms = speed_now;
            else if (speed_now - live_ms >= 500u) {
                live_ips = live_accum * 1000u / (speed_now - live_ms);
                live_accum = 0u;
                live_ms = speed_now;
                speed_tick = 1;
            }
        }
#ifndef CX_RETRO_TUI
        if (speed_tick) {
            char ips[32], title[96];
            retro_format_ips(ips, sizeof(ips), live_ips);
            snprintf(title, sizeof(title), CX_RETRO_NAME " - %s", ips);
            retro_set_title(title);
        }
#endif
#ifdef CX_RETRO_TUI
        if (display) {
            int redraw = screen.dirty;
#ifdef CX_RETRO_DOS
            retro_screen snapshot = screen;
            if (guest_text(guest, &snapshot.cells[0][0][0], sizeof(snapshot.cells))) {
                redraw = redraw || visible != &video || memcmp(video.cells, snapshot.cells, sizeof(video.cells)) != 0;
                video = snapshot;
                visible = &video;
            } else {
                redraw = redraw || visible != &screen;
                visible = &screen;
            }
#endif
#ifdef CX_NATIVE_OS2
            if (vio_devices && guest_publish_video(guest, vio_devices) == XXEMUL_STATUS_OK) {
                xxemul_video_frame frame;
                if (xxemul_devices_get_frame(vio_devices, &frame) && frame.format == XXEMUL_VIDEO_TEXT_VGA &&
                    frame.width == RETRO_COLS && frame.height == RETRO_ROWS && frame.stride == RETRO_COLS * 2u) {
                    redraw = redraw || visible != &video || memcmp(video.cells, frame.pixels, sizeof(video.cells)) != 0;
                    memcpy(video.cells, frame.pixels, sizeof(video.cells));
                    video.row = screen.row;
                    visible = &video;
                }
            }
#endif
            char tui_ips[32], tui_status[96];
            retro_format_ips(tui_ips, sizeof(tui_ips), live_ips);
            snprintf(tui_status, sizeof(tui_status), CX_RETRO_NAME "   Ctrl+] Close   %s", tui_ips);
            if (redraw || speed_tick) draw(visible, tui_status);
            screen.dirty = 0;
        }
#endif
        switch (state) {
        case GUEST_EXITED:
            result = guest_exit_code(guest);
#if defined(CX_RETRO_CONSOLE) && (defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL))
            if (options->screen_text_path && !save_text_display(guest, options->screen_text_path)) {
                snprintf(error, sizeof(error), "cannot save the VGA text screen to '%s'", options->screen_text_path);
                if (!result) result = 2;
            }
#endif
            stopped = 1;
            break;
        case GUEST_FAILED:
            snprintf(error, sizeof(error), "%s", guest_error(guest));
            stopped = 1;
            break;
        case GUEST_RUNNING:
        case GUEST_WAITING:
            break;
        }
    }

#ifdef CX_RETRO_TUI
    if (display) {
        /* --smoke-test draws the Disassembly view once so the TUI path is exercised. */
        if (options->smoke && stopped) draw_disassembly(guest, "Disassembly view smoke test");
        if (!options->smoke && stopped) {
            const char *screen_status = *error ? "Guest stopped   D Disassembly   Ctrl+] Close" : "Guest exited   D Disassembly   Ctrl+] Close";
            const char *disasm_status = *error ? "Guest stopped   D Screen   Ctrl+] Close" : "Guest exited   D Screen   Ctrl+] Close";
            int disassembly = *error != 0;
            if (disassembly) draw_disassembly(guest, disasm_status);
            else draw(visible, screen_status);
            while (!terminal_interrupted) {
                uint8_t ascii, scan;
                int available = input_key(&input, 1, &ascii, &scan);
                if (available < 0 || (available > 0 && ascii == 29)) break;
                if (available > 0 && (ascii == 'd' || ascii == 'D')) {
                    disassembly = !disassembly;
                    if (disassembly) draw_disassembly(guest, disasm_status);
                    else draw(visible, screen_status);
                }
            }
        }
        fputs("\033[?7h\033[?25h\033[?1049l", stdout);
        fflush(stdout);
    }
#endif

done:
    {
        uint64_t elapsed = speed_start_ms ? retro_now_ms() - speed_start_ms : 0u;
        if (total_instr && elapsed)
            fprintf(stderr, "%s: %llu instructions in %.1fs (%.0f instr/s)\n",
                    CX_RETRO_NAME, (unsigned long long)total_instr, (double)elapsed / 1000.0,
                    (double)total_instr * 1000.0 / (double)elapsed);
        else if (total_instr) /* over before the clock advanced: a count, but no speed */
            fprintf(stderr, "%s: %llu instructions in 0.0s\n", CX_RETRO_NAME, (unsigned long long)total_instr);
    }
#if defined(CX_RETRO_TUI) && defined(CX_NATIVE_OS2)
    xxemul_devices_destroy(vio_devices);
#endif
#ifdef CX_HAS_FLOPPIES
    if (wav && xxemul_audio_wav_close(wav) != XXEMUL_STATUS_OK && !*error) {
        snprintf(error, sizeof(error), "Cannot finalize audio capture");
        if (!result) result = 2;
    }
#endif
#ifdef _WIN32
    if (plain_output) SetConsoleMode(plain_output, plain_mode);
#endif
#if defined(CX_RETRO_TUI) && defined(_WIN32)
    if (display) SetConsoleMode(output_handle, output_mode);
#endif
    if (guest && options->disasm_path && !retro_disasm_write_view(guest, CX_RETRO_NAME, options->disasm_path)) {
        if (!*error) snprintf(error, sizeof(error), "cannot save the Disassembly view to '%s'", options->disasm_path);
        if (!result) result = 2;
    }
    retro_trace_close(&trace);
    if (trace.failed) {
        if (!*error) snprintf(error, sizeof(error), "cannot write the instruction trace");
        if (!result) result = 2;
    }
#if defined(CX_RETRO_CONSOLE) && defined(CX_HAS_FLOPPIES)
    if (guest && options->screenshot_path) {
        int saved = -1;
#ifdef CX_HAS_ATARI
        saved = save_frame(guest, options->screenshot_path);
#endif
#ifndef CX_NATIVE_ATARIST
        if (saved < 0) saved = save_screenshot(guest, options->screenshot_path);
#endif
        if (saved <= 0) {
            if (!*error) snprintf(error, sizeof(error), "cannot save the screenshot to '%s'", options->screenshot_path);
            if (!result) result = 2;
        }
    }
#endif
#ifdef CX_RETRO_GUEST_CPU
    if (guest && guest_cpu(guest)) (void)xxemul_flush_output(guest_cpu(guest));
#endif
#ifdef CX_RETRO_SAVE_STATE
    if (guest && state_ready && options->save_state_path) {
        /* --save-state: however the run ended (exit, instruction limit, fault, close). */
        char state_error[512];
        xxemul_status saved = guest_save_state(guest, options->save_state_path, state_error, sizeof(state_error));
        if (saved != XXEMUL_STATUS_OK) {
            fprintf(stderr, CX_RETRO_NAME ": cannot save the machine state to '%s'. %s\n", options->save_state_path,
                    state_error[0] ? state_error : xxemul_status_string(saved));
            if (!result) result = 2;
        }
    }
#endif
    if (guest) guest_close(guest);
    input_finish(&input);
#ifndef _WIN32
    if (restore_int) sigaction(SIGINT, &original_int, NULL);
    if (restore_term) sigaction(SIGTERM, &original_term, NULL);
    if (terminal_interrupted) return 128 + (int)terminal_interrupted;
#endif
    if (*error) fprintf(stderr, CX_RETRO_NAME ": %s\n", error);
    return result;
}
