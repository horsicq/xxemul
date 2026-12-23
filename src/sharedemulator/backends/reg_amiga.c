/* SPDX-License-Identifier: MIT */
/* AmigaOS (Hunk) backend registrar. Built with GUEST_SYMBOL_PREFIX=amiga,
 * CX_NATIVE_AMIGAOS, CX_RETRO_NATIVE, CX_RETRO_UNIVERSAL, CX_RETRO_GUEST_CPU.
 * AmigaOS has no debug-target. */

#include "guest_backend.h"

static const char *const amiga_formats[] = {"hunk", NULL};

const guest_backend *amiga_backend(void);
const guest_backend *amiga_backend(void)
{
    static const guest_backend vt = {
        .name = "amiga",
        .formats = amiga_formats,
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
        .save_state = guest_save_state,
        .load_state = guest_load_state,
    };
    return &vt;
}
