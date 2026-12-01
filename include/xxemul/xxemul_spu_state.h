/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_SPU_STATE_H
#define XXEMUL_SPU_STATE_H

#include <stdint.h>

/** SPU register bytes are in architectural order. The preferred scalar
 * word occupies bytes 0..3, most significant byte first. */
typedef struct xxemul_spu_state {
    uint8_t gpr[128][16];
    uint32_t pc;
    uint32_t stop_code;
} xxemul_spu_state;

#endif
