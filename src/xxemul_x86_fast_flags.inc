/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Flag transfers in the flat loop. */

case XXEMUL_FAST_FLAT_LAHF: {
    const uint64_t mask = XXEMUL_X86_FAST_STATUS & ~XXEMUL_X86_FLAG_OF;
    xxemul_x86_settle_flags(emulator, &pending);
    gpr[XXEMUL_X86_RAX] = (gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff00)) | (((emulator->x86.flags & mask) | 2u) << 8u);
    goto finished;
}
case XXEMUL_FAST_FLAT_SAHF: {
    const uint64_t mask = XXEMUL_X86_FAST_STATUS & ~XXEMUL_X86_FLAG_OF;
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~mask) | ((gpr[XXEMUL_X86_RAX] >> 8u) & mask) | 2u;
    goto finished;
}
case XXEMUL_FAST_FLAT_POPF: {
    uint64_t mask = size == 2u ? UINT64_C(0x7fd5) : UINT64_C(0x247fd5);
    address = gpr[XXEMUL_X86_RSP] & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, size, 0x66u);
    if (data == NULL) goto stopped;
    right = xxemul_x86_fast_load(data, size);
    if ((right & XXEMUL_X86_FLAG_TF) != 0u) goto stopped; /* the next instruction must be single-stepped */
    if (emulator->windows != NULL || emulator->linux_process != NULL) {
        mask &= ~UINT64_C(0x3000);
        if ((emulator->x86.flags & UINT64_C(0x3000)) != UINT64_C(0x3000)) mask &= ~XXEMUL_X86_FLAG_IF;
    }
    pending.kind = XXEMUL_PENDING_NONE; /* POPF writes all six status flags */
    emulator->x86.flags = ((emulator->x86.flags & ~mask) | (right & mask) | 2u) & UINT64_C(0x3f7fd7);
    if (size != 2u) emulator->x86.flags &= ~XXEMUL_X86_FLAG_RF;
    gpr[XXEMUL_X86_RSP] = (address + size) & address_mask;
    goto finished;
}
