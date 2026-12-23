/* SPDX-License-Identifier: MIT */
/* macOS (Mach-O) backend registrar. Built with GUEST_SYMBOL_PREFIX=macos,
 * CX_NATIVE_MACOS, CX_RETRO_NATIVE, CX_RETRO_UNIVERSAL, CX_RETRO_GUEST_CPU. */

#include "guest_backend.h"

static const char *const macos_formats[] = {"macho64", NULL};

const guest_backend *macos_backend(void);
const guest_backend *macos_backend(void)
{
    static const guest_backend vt = {
        .name = "macos",
        .formats = macos_formats,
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
        .save_state = guest_save_state,
        .load_state = guest_load_state,
    };
    return &vt;
}
