/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_X86_X87_ENV_H
#define XXEMUL_X86_X87_ENV_H

#include "xxemul_internal.h"
#include <string.h>

/* An older state only used 0 and 1 as integer-cache flags. Clear its
 * obsolete floating-point cache before it can be read as an environment. */
static inline void xxemul_x87_check_env_layout(xxemul *emulator)
{
    if (emulator->x87_is_int[0] != 2u) {
        memset(&emulator->x87_env, 0, sizeof(emulator->x87_env));
        emulator->x87_is_int[0] = 2u;
    }
}

static inline uint16_t xxemul_x87_instruction_opcode(const uint8_t *escape)
{
    return (uint16_t)(((escape[0] & 7u) << 8u) | escape[1]);
}

static inline void xxemul_x87_retire_register(xxemul *emulator, uint64_t ip, uint16_t opcode)
{
    emulator->x87_env.ip = ip;
    emulator->x87_env.cs = emulator->x86.segment[XXEMUL_X86_CS];
    emulator->x87_env.opcode = opcode;
}

static inline void xxemul_x87_retire_memory(xxemul *emulator, uint64_t offset, unsigned segment)
{
    emulator->x87_env.data = offset;
    emulator->x87_env.ds = emulator->x86.segment[segment];
}

/* The exception summary and busy bits reflect currently unmasked flags. */
static inline uint16_t xxemul_x87_summarize(uint16_t status, uint16_t control)
{
    const unsigned pending = status & ~control & 0x003fu;
    return (uint16_t)((status & 0x7f7fu) | (pending ? 0x8080u : 0u));
}

static inline uint16_t xxemul_x87_status_word(const xxemul *emulator)
{
    const uint16_t status = xxemul_x87_summarize(emulator->x87_status, emulator->x87_control);
    return (uint16_t)((status & 0xc7ffu) | ((unsigned)emulator->x87_top << 11u));
}

static inline void xxemul_x87_set_control(xxemul *emulator, uint16_t control)
{
    emulator->x87_control = control | 0x0040u;
    emulator->x87_status = xxemul_x87_summarize(emulator->x87_status, control);
}

#endif
