/* SPDX-License-Identifier: MIT */
/* DOS backend registrar for the universal CXEmulator. Compiled with
 * GUEST_SYMBOL_PREFIX=dos (plus CX_RETRO_DOS / CX_RETRO_UNIVERSAL /
 * CX_RETRO_GUEST_CPU) alongside the DOS guest implementation, so the guest_*
 * names below resolve to the prefixed dos_* symbols. */

#include "guest_backend.h"

static const char *const dos_formats[] = {"mz", "com", NULL};

const guest_backend *dos_backend(void);
const guest_backend *dos_backend(void)
{
    static const guest_backend vt = {
        .name = "dos",
        .formats = dos_formats,
        .open = guest_open,
        .close = guest_close,
        .run = guest_run,
        .exit_code = guest_exit_code,
        .error = guest_error,
        .key = guest_key,
        .cpu = guest_cpu,
        .debug_target = guest_debug_target,
        .publish_video = guest_publish_video,
        .device_caps = guest_device_caps,
        .device_input = guest_device_input,
        .text = guest_text,
        .audio_read = guest_audio_read,
        .audio_discard = guest_audio_discard,
        .audio_idle = guest_audio_idle,
        .time_us = guest_time_us,
        .set_speed = guest_set_speed,
        .instructions_in = guest_instructions_in,
        .save_state = guest_save_state,
        .load_state = guest_load_state,
    };
    return &vt;
}
