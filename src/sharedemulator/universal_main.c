/* SPDX-License-Identifier: MIT */
/* Entry point for the universal CXEmulator console build (CX_RETRO_UNIVERSAL).
 *
 * It fills a retro_options and calls the shared retro_terminal_run(), the same
 * run loop every per-platform CX*Emulator uses, so tracing, cycle pacing and
 * exit-code handling behave identically. The backend is chosen at run time by
 * guest_dispatch.c from the program's image format. */

#include "retro_frontend.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *guest_format_names(void);

/* retro_terminal_run() needs these two key helpers; the per-platform build gets
 * them from retro_main.c, which the universal build does not compile (it has its
 * own main below), so provide them here. In the universal build the CPM/DOS
 * branches compile out and retro_forward_key is a plain guest_key. */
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
    (void)retro_pc_scan; /* used only by the DOS build's branch */
    return guest_key(guest, ascii, scan);
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "%s " CX_RETRO_VERSION " \xe2\x80\x94 universal emulator\n"
            "Usage: %s [OPTIONS] [--] PROGRAM [ARG ...]\n"
            "  --format FMT     force the image format (%s)\n"
            "  --workdir DIR    guest working directory\n"
            "  --root DIR       Linux, FreeBSD, NetBSD or OpenBSD system files (lib, libexec, ...) for dynamically linked programs\n"
            "  --max-steps N    instruction limit (0 or 'max' = unlimited)\n"
            "  --cycles N       DOSBox-style pacing, guest instructions per ms (0 = full speed)\n"
            "  --trace[=N]      trace instructions (N limits the count)\n"
            "  --trace-file F   write the trace to F instead of stderr\n"
            "  --save-state F   save the whole machine state to F when the run ends\n"
            "  --load-state F   restore a saved machine state right after PROGRAM is loaded\n"
            "                   (MS-DOS and CP/M guests; other backends report an error)\n"
            "The backend is selected automatically from the program's format.\n",
            CX_RETRO_NAME, argv0, guest_format_names());
}

int main(int argc, char **argv)
{
    retro_options options;
    memset(&options, 0, sizeof(options));
    options.max_steps = 1000000u;

    int index = 1;
    for (; index < argc; ++index) {
        const char *arg = argv[index];
        if (strcmp(arg, "--") == 0) {
            ++index;
            break;
        }
        if (arg[0] != '-' || arg[1] == '\0') break; /* program path */

        if (strcmp(arg, "--format") == 0 && index + 1 < argc) {
            options.guest.format = argv[++index];
        } else if (strcmp(arg, "--workdir") == 0 && index + 1 < argc) {
            options.guest.workdir = argv[++index];
        } else if (strcmp(arg, "--root") == 0 && index + 1 < argc) {
            options.guest.system_root = argv[++index];
        } else if ((strcmp(arg, "--max-steps") == 0 || strcmp(arg, "--steps") == 0) && index + 1 < argc) {
            const char *value = argv[++index];
            options.max_steps = (strcmp(value, "max") == 0) ? 0u : (size_t)strtoull(value, NULL, 10);
        } else if (strcmp(arg, "--cycles") == 0 && index + 1 < argc) {
            const char *value = argv[++index];
            options.cycles = (strcmp(value, "max") == 0) ? 0u : (size_t)strtoull(value, NULL, 10);
        } else if (strcmp(arg, "--trace") == 0) {
            options.trace_limit = UINT64_MAX;
        } else if (strncmp(arg, "--trace=", 8) == 0) {
            options.trace_limit = strtoull(arg + 8, NULL, 10);
        } else if (strcmp(arg, "--trace-file") == 0 && index + 1 < argc) {
            options.trace_path = argv[++index];
        } else if (strcmp(arg, "--save-state") == 0 && index + 1 < argc) {
            options.save_state_path = argv[++index];
        } else if (strcmp(arg, "--load-state") == 0 && index + 1 < argc) {
            options.load_state_path = argv[++index];
        } else if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "%s: unknown option '%s' (see --help)\n", CX_RETRO_NAME, arg);
            return 2;
        }
    }

    if (index >= argc) {
        usage(argv[0]);
        return 2;
    }

    options.guest.path = argv[index];
    options.guest.argc = argc - index;        /* argv[0] is the program itself */
    options.guest.argv = (const char *const *)(argv + index);
    options.guest.enable_display = 0;
    /* A .NET program runs to its end within one step. */
    options.guest.managed_limit = options.max_steps ? options.max_steps : UINT64_MAX;

    return retro_terminal_run(&options);
}
