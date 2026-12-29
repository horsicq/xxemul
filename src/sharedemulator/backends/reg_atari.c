/* SPDX-License-Identifier: MIT */
/* Atari ST backend registrar. Built with GUEST_SYMBOL_PREFIX=atari,
 * CX_NATIVE_ATARIST, CX_RETRO_NATIVE, CX_RETRO_UNIVERSAL, CX_RETRO_GUEST_CPU.
 * It has no debug-target. */

#include "guest_backend.h"

static const char *const atari_formats[] = {"atari", NULL};

const guest_backend *atari_backend(void);
const guest_backend *atari_backend(void)
{
    static const guest_backend vt = {
        .name = "atari",
        .formats = atari_formats,
        .open = guest_open,
        .close = guest_close,
        .run = guest_run,
        .exit_code = guest_exit_code,
        .error = guest_error,
        .key = guest_key,
        .cpu = guest_cpu,
        .publish_video = guest_publish_video,
        .device_caps = guest_device_caps,
        .device_input = guest_device_input,
        .audio_read = guest_audio_read,
        .audio_discard = guest_audio_discard,
        .audio_idle = guest_audio_idle,
        .time_us = guest_time_us,
        .set_speed = guest_set_speed,
        .insert_disk = guest_insert_disk,
        .save_state = guest_save_state,
        .load_state = guest_load_state,
    };
    return &vt;
}
