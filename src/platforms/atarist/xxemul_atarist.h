/* Copyright (c) 2026 hors<horsicq@gmail.com>. SPDX-License-Identifier: MIT */
#ifndef XXEMUL_ATARIST_INTERNAL_H
#define XXEMUL_ATARIST_INTERNAL_H

#include "xxemul_internal.h"
#include <xxemul/xxemul_atarist.h>

typedef struct xxemul_atari xxemul_atari;

xxemul_status xxemul_atarist_start(xxemul *e, const char *program, const char *workdir, int argc, const char *const *argv);
void xxemul_atari_destroy(xxemul_atari *at);
int xxemul_atari_exit_code(const xxemul_atari *at);
const char *xxemul_atari_error(const xxemul_atari *at);
int xxemul_atari_console(const xxemul_atari *at);

/* Bus accesses of the CPU. 0: bus error. */
int xxemul_atari_read(xxemul *e, uint32_t address, unsigned size, uint32_t *value);
int xxemul_atari_write(xxemul *e, uint32_t address, unsigned size, uint32_t value);
const uint8_t *xxemul_atari_code(xxemul *e, uint32_t address, size_t *available);
/* STOP: wait for an interrupt. */
void xxemul_atari_stop(xxemul *e);
/* TRAP, line A and line F before exception processing. 0: an ordinary
 * exception, 1: done, 2: not yet done, execute the instruction again. */
int xxemul_atari_trap(xxemul *e, uint32_t vector, uint16_t opcode);
/* One step of the machine: an instruction, or a wait for the next event. */
xxemul_status xxemul_atari_step(xxemul *e, xxemul_step_info *info);

#endif
