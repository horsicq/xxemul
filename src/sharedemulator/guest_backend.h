/* SPDX-License-Identifier: MIT */
#ifndef CX_GUEST_BACKEND_H
#define CX_GUEST_BACKEND_H

/* Backend dispatch table for the universal CXEmulator.
 *
 * In a single-platform emulator the front end calls the global guest_* symbols
 * directly and exactly one backend is linked in. The universal build links
 * every backend at once: each backend is compiled with GUEST_SYMBOL_PREFIX set
 * (see guest_machine.h) so its guest_* definitions get a unique prefix, and it
 * exposes one registrar, const guest_backend *<prefix>_backend(void), that wires
 * those prefixed functions into this neutral table. guest_dispatch.c then owns
 * the real global guest_* symbols, picks a backend by the image format, and
 * routes every call through the chosen table.
 *
 * The self pointer passed to the function slots is the backend's own
 * guest_machine*, kept opaque by the dispatcher. */

#include "guest_machine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct guest_backend {
    const char *name;                 /* short backend id, e.g. "dos", "win32" */
    const char *const *formats;       /* NULL-terminated image-format names it handles */

    guest_machine *(*open)(const guest_options *options, guest_output output,
                           void *context, char *error, size_t error_size);
    void (*close)(guest_machine *guest);
    guest_result (*run)(guest_machine *guest, size_t instructions, uint64_t *executed);
    int (*exit_code)(const guest_machine *guest);
    const char *(*error)(const guest_machine *guest);
    int (*key)(guest_machine *guest, uint8_t ascii, uint8_t scan_code);

    /* Optional (NULL when the backend does not provide it). */
    int (*answer_default)(guest_machine *guest);
    xxemul *(*cpu)(guest_machine *guest);
    xxemul *(*debug_target)(guest_machine *guest, xxemul_image_format *format, uint64_t *entry);

    /* Display / input surface for the TUI and GUI (native + DOS backends). */
    xxemul_status (*publish_video)(guest_machine *guest, xxemul_devices *devices);
    uint32_t (*device_caps)(const guest_machine *guest);
    xxemul_status (*device_input)(guest_machine *guest, const xxemul_input_event *event);

    /* DOS text screen, and the sound of DOS, Atari ST and Win16 (NULL elsewhere). */
    int (*text)(guest_machine *guest, uint8_t *cells, size_t size);
    size_t (*audio_read)(guest_machine *guest, int16_t *samples, size_t frames);
    void (*audio_discard)(guest_machine *guest);
    void (*audio_idle)(guest_machine *guest, size_t instructions);
    xxemul_status (*win16_set_interactive)(guest_machine *guest, int sound); /* Win16 only */

    /* A machine with a clock of its own (DOS and Atari ST), and floppy drives (Atari ST only). */
    uint64_t (*time_us)(const guest_machine *guest);
    int (*set_speed)(guest_machine *guest, size_t instructions_per_ms);
    uint64_t (*instructions_in)(const guest_machine *guest, uint64_t pit_clocks); /* DOS only */
    int (*insert_disk)(guest_machine *guest, unsigned drive, const char *path);

    /* Machine save-state (guest_save_state / guest_load_state). */
    xxemul_status (*save_state)(guest_machine *guest, const char *path, char *error, size_t error_size);
    xxemul_status (*load_state)(guest_machine *guest, const char *path, char *error, size_t error_size);
} guest_backend;

#ifdef __cplusplus
}
#endif

#endif
