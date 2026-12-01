/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_PPC_STATE_H
#define XXEMUL_PPC_STATE_H

#include <stdint.h>

/** PowerPC general-purpose state. The condition fields CR0..CR7 occupy
 * successive nibbles starting at the most significant end of cr. */
typedef struct xxemul_ppc_state {
    uint64_t gpr[32];
    uint64_t pc, lr, ctr;
    uint32_t cr, xer;
} xxemul_ppc_state;

#endif
