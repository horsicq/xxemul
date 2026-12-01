/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_Z80_STATE_H
#define XXEMUL_Z80_STATE_H

#include <stdint.h>

/* Register pairs are 16 bits, or 24 bits in eZ80 ADL mode. PC is the
 * physical fetch address. F uses the selected processor's native layout. */
typedef struct xxemul_z80_state {
    uint32_t pc, sp, bc, de, hl, ix, iy;
    uint8_t a, f, mbase;
} xxemul_z80_state;

#endif
