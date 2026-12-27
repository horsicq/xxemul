/* SPDX-License-Identifier: MIT */
/* OpenBSD (ELF for x86 and x86-64) backend registrar. Built with
 * GUEST_SYMBOL_PREFIX=openbsd, CX_NATIVE_OPENBSD, CX_RETRO_NATIVE,
 * CX_RETRO_UNIVERSAL, CX_RETRO_GUEST_CPU. */

#include "guest_backend.h"

static const char *const openbsd_formats[] = {"elf-openbsd", NULL};

const guest_backend *openbsd_backend(void);
const guest_backend *openbsd_backend(void)
{
    static const guest_backend vt = {
        .name = "openbsd",
        .formats = openbsd_formats,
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
