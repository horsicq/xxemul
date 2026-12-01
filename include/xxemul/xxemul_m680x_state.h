/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_M680X_STATE_H
#define XXEMUL_M680X_STATE_H
#include <stdint.h>

/* SP includes the 6809 system-stack register S. D is represented by A:B,
 * and the HC08 H:X register pair uses H and the low byte of X. */
typedef struct xxemul_m680x_state {
    uint16_t pc, sp, x, y, u, v;
    uint8_t a, b, e, f, cc, dp, h;
} xxemul_m680x_state;
#endif
