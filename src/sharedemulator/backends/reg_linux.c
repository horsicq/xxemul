/* SPDX-License-Identifier: MIT */
/* Linux (ELF) backend registrar. Built with GUEST_SYMBOL_PREFIX=linux,
 * CX_NATIVE_LINUX, CX_RETRO_NATIVE, CX_RETRO_UNIVERSAL, CX_RETRO_GUEST_CPU. */

#include "guest_backend.h"

static const char *const linux_formats[] = {"elf32", "elf64", NULL};

const guest_backend *linux_backend(void);
const guest_backend *linux_backend(void)
{
    static const guest_backend vt = {
        .name = "linux",
        .formats = linux_formats,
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
