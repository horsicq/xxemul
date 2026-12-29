/* SPDX-License-Identifier: MIT */
/* Win16 (NE) backend registrar. Built with GUEST_SYMBOL_PREFIX=win16,
 * CX_NATIVE_WIN16, CX_RETRO_NATIVE, CX_RETRO_UNIVERSAL, CX_RETRO_GUEST_CPU,
 * alongside native_guest.c and win16_display.c. Win16 has no debug-target. */

#include "guest_backend.h"

static const char *const win16_formats[] = {"ne", NULL};

const guest_backend *win16_backend(void);
const guest_backend *win16_backend(void)
{
    static const guest_backend vt = {
        .name = "win16",
        .formats = win16_formats,
        .open = guest_open,
        .close = guest_close,
        .run = guest_run,
        .exit_code = guest_exit_code,
        .error = guest_error,
        .key = guest_key,
        .answer_default = guest_answer_default,
        .cpu = guest_cpu,
        .publish_video = guest_publish_video,
        .device_caps = guest_device_caps,
        .device_input = guest_device_input,
        .audio_read = guest_audio_read,
        .audio_discard = guest_audio_discard,
        .audio_idle = guest_audio_idle,
        .win16_set_interactive = guest_win16_set_interactive,
        .save_state = guest_save_state,
        .load_state = guest_load_state,
    };
    return &vt;
}
