#ifndef CX_RETRO_FRONTEND_H
#define CX_RETRO_FRONTEND_H

#include "guest_machine.h"

#ifdef CX_NATIVE_ANDROID
/* The Dalvik VM takes a budget for a complete method invocation. */
#define RETRO_BATCH SIZE_MAX
#define RETRO_DEFAULT_MAX_STEPS 100000u
#else
#define RETRO_BATCH 10000u
#endif

typedef struct retro_options {
    guest_options guest;
    size_t max_steps;
    /* --run-ms N: stop after N milliseconds of wall-clock run time and keep the
     * current frame (so --screenshot captures what is on screen then, like a
     * real screen grab), instead of only writing at a clean step-limit exit.
     * 0 (default) disables it. Useful for games that reach their title after a
     * long load the step budget would cut short. */
    uint64_t max_ms;
    /* --cycles N: DOSBox-style throttle, target guest instructions per
     * millisecond. 0 (default) runs as fast as the host allows. Honoured by
     * every emulator, since they share this run loop. */
    size_t cycles;
    /* --autokey N: inject a benign keypress (alternating Space / Enter) into the
     * guest keyboard FIFO every N milliseconds of wall-clock. 0 (default) off.
     * Lets a headless capture advance past an input-gated title ("press a key")
     * that would otherwise never draw its main screen. Timer-based so it hits the
     * guest's INT 16h poll windows regardless of when they occur. */
    uint64_t autokey_ms;
    /* --autokeys TEXT: the keys --autokey cycles through instead of Space/Enter
     * (for prompts that want a letter, e.g. "CGA or EGA (type C or E)?"). */
    const char *autokey_keys;
    const char *script_path;
    const char *script_options;
#ifdef CX_NATIVE_WINDOWS
    const char *ui_script_path;
    const char *default_registry_file;
#endif
    const char *frame_path;
    uint64_t trace_limit;      /* --trace[=N]: instructions to trace, 0 when off. */
    const char *trace_path;    /* --trace-file: NULL writes the trace to stderr. */
    const char *disasm_path;   /* --disasm-file: Disassembly view saved when the guest stops. */
    const char *save_state_path; /* --save-state / --state-slot: machine state written when the run ends. */
    const char *load_state_path; /* --load-state / --state-slot: machine state restored after the program loads. */
#ifdef CX_RETRO_GUI
    unsigned host_key;
    const char *host_key_name;
#ifdef CX_NATIVE_WINDOWS
    const char *ui_tree_path;
    const char *ui_input_path;
#endif
#endif
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
    const char *screen_text_path;
    const char *screenshot_path;
    const char *audio_wav_path;
#endif
    int smoke;
} retro_options;

uint8_t retro_pc_scan(uint8_t ascii);
int retro_forward_key(guest_machine *guest, uint8_t ascii, uint8_t scan);
int retro_terminal_run(const retro_options *options);
int retro_gui_run(const retro_options *options);
int retro_script_run(const retro_options *options);
#ifdef CX_NATIVE_WINDOWS
int retro_windows_script_run(const retro_options *options);
#endif

#endif
