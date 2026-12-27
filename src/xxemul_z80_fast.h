/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_Z80_FAST_H
#define XXEMUL_Z80_FAST_H

#include <xxemul/xxemul.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Private platform entry. Stop before the single entry or the contiguous
 * range so CP/M can handle its calls and count them in the usual way. */
XXEMUL_API uint64_t xxemul_z80_run_fast_until(xxemul *emulator, uint64_t limit,
                                            unsigned entry, unsigned first, unsigned count);
void xxemul_step_trace_init(xxemul *emulator);

#ifdef __cplusplus
}
#endif
#endif
