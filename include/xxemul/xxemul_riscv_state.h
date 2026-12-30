/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_RISCV_STATE_H
#define XXEMUL_RISCV_STATE_H

#include <stdint.h>

/** RV32 keeps its registers sign-extended to 64 bits. A single-precision value
 * is held NaN-boxed (upper half all ones), as the architecture asks. */
typedef struct xxemul_riscv_state {
    uint64_t x[32];
    uint64_t f[32];
    uint64_t pc;
    uint64_t reservation;
    uint32_t fcsr; /* frm in bits 7:5, accrued fflags in bits 4:0 */
    uint32_t reservation_size;
} xxemul_riscv_state;

#endif
