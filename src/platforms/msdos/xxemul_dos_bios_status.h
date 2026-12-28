/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

#ifndef XXEMUL_DOS_BIOS_STATUS_H
#define XXEMUL_DOS_BIOS_STATUS_H

static inline uint32_t xxemul_dos_bios_ticks(const xxemul *emulator)
{
    const uint8_t *p = emulator->region_data + 0x46cu;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) | ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

static inline void xxemul_dos_bios_read_clock(xxemul *emulator)
{
    const uint32_t ticks = xxemul_dos_bios_ticks(emulator);
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RCX, ticks >> 16u);
    xxemul_x86_set_reg16(emulator, XXEMUL_X86_RDX, ticks & 0xffffu);
    emulator->x86.gpr[XXEMUL_X86_RAX] = (emulator->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | emulator->region_data[0x470u];
    emulator->region_data[0x470u] = 0u;
    emulator->x86.flags &= ~UINT64_C(1);
}

static inline void xxemul_dos_bios_peek_key(xxemul *emulator)
{
    if (emulator->key_count == 0u) {
        emulator->x86.flags |= UINT64_C(0x40);
    } else {
        emulator->x86.flags &= ~UINT64_C(0x40);
        xxemul_x86_set_reg16(emulator, XXEMUL_X86_RAX, emulator->key_queue[emulator->key_head]);
    }
}

#endif
