/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_OS2_H
#define XXEMUL_OS2_H

#include "xxemul/xxemul.h"
#include "xxemul/xxemul_devices.h"
#include "xxemul_os2_resources.h"

typedef struct xxemul_os2 xxemul_os2;

/* The loader supplies exclusive space after the image objects and sets ESP to
 * the initial top of the guest stack before attaching OS/2 process services. */
xxemul_status xxemul_os2_attach(xxemul *emulator, uint32_t arena_address, uint32_t stack_bottom);
void xxemul_os2_set_module_flags(xxemul *emulator, uint32_t flags);
xxemul_status xxemul_os2_set_resources(xxemul *emulator, const xxemul_os2_resource *resources, size_t count);
xxemul_status xxemul_os2_import(xxemul *emulator, const char *module, const char *name, uint16_t ordinal, uint32_t *target);
xxemul_status xxemul_os2_track_import_binding(xxemul *emulator, uint32_t thunk, uint32_t site);

void xxemul_os2_destroy(xxemul_os2 *process);
xxemul_status xxemul_os2_start(xxemul_os2 *process, const char *program, const char *workdir, int argc, const char *const *argv);
xxemul_status xxemul_os2_set_environment(xxemul_os2 *process, const char *name, const char *value);
int xxemul_os2_try_step(xxemul_os2 *process, xxemul_step_info *info, xxemul_status *status);
uint64_t xxemul_os2_fast_budget(const xxemul_os2 *process, uint64_t limit);
void xxemul_os2_fast_commit(xxemul_os2 *process, uint64_t count);
int xxemul_os2_fast_code(const xxemul_os2 *process, uint64_t ip, uint64_t *low, uint64_t *high);
uint32_t xxemul_os2_tib(const xxemul_os2 *process);
int xxemul_os2_exit_code(const xxemul_os2 *process);
const char *xxemul_os2_error(const xxemul_os2 *process);
const char *xxemul_os2_symbol(const xxemul_os2 *process, uint64_t address);
xxemul_status xxemul_os2_device_frame(const xxemul_os2 *process, xxemul_devices *devices);

#endif
