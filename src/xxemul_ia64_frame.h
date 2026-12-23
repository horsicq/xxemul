/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#ifndef XXEMUL_IA64_FRAME_H
#define XXEMUL_IA64_FRAME_H

#include <cdisasm/cdisasm_ia64.h>

/* The core supports nonrotating frames only. cdisasm checks logical frame
 * bounds; rse_base and the bounded physical backing remain emulator policy. */
static inline int xxemul_ia64_gr_in_frame(uint64_t sof, uint64_t reg)
{
    cdisasm_ia64_frame frame = {0};
    cdisasm_ia64_register_state mapped;
    if (sof > 96u) return 0;
    frame.sof = (uint32_t)sof;
    return cdisasm_ia64_frame_map_register(&frame, CDISASM_IA64_OP_GR, reg, &mapped) == 0u;
}

#endif
