/* SPDX-License-Identifier: MIT */
/* CP/M-80 backend registrar. Built with GUEST_SYMBOL_PREFIX=cpm, CX_RETRO_CPM,
 * CX_RETRO_UNIVERSAL alongside the CP/M guest. CP/M .com files share the DOS
 * .com extension and have no magic, so this backend is reached only with an
 * explicit --format cpm. No debug-target or borrowed CPU is exposed. */

#include "guest_backend.h"

static const char *const cpm_formats[] = {"cpm", NULL};

const guest_backend *cpm_backend(void);
const guest_backend *cpm_backend(void)
{
    static const guest_backend vt = {
        .name = "cpm",
        .formats = cpm_formats,
        .open = guest_open,
        .close = guest_close,
        .run = guest_run,
        .exit_code = guest_exit_code,
        .error = guest_error,
        .key = guest_key,
        .save_state = guest_save_state,
        .load_state = guest_load_state,
    };
    return &vt;
}
