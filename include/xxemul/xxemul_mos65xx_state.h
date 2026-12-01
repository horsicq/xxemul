/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_MOS65XX_STATE_H
#define XXEMUL_MOS65XX_STATE_H
#include <stdint.h>

/* PC includes the program bank. E selects 65802/65816 emulation mode;
 * P contains the architectural flags including M/X in native mode. D and
 * DBR are the 65802/65816 direct-page and data-bank registers. B and Z are
 * the 65CE02 base-page and index registers. */
typedef struct xxemul_mos65xx_state {
    uint32_t pc;
    uint16_t a, x, y, sp, d;
    uint8_t p, e, dbr, z, b;
} xxemul_mos65xx_state;
#endif
