/* SPDX-License-Identifier: MIT */
/* Win32 (PE) backend registrar for the universal CXEmulator. Compiled with
 * GUEST_SYMBOL_PREFIX=win32 (plus CX_NATIVE_WINDOWS / CX_RETRO_NATIVE /
 * CX_RETRO_UNIVERSAL / CX_RETRO_GUEST_CPU) alongside native_guest.c, so the
 * guest_* names resolve to the prefixed win32_* symbols. */

#include "guest_backend.h"

static const char *const win32_formats[] = {"pe32", "pe64", NULL};

const guest_backend *win32_backend(void);
const guest_backend *win32_backend(void)
{
    static const guest_backend vt = {
        .name = "win32",
        .formats = win32_formats,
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
