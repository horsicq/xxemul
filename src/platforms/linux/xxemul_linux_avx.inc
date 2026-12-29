/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static void tux_avx_save(xxemul_linux_process *p, uint8_t *fx, unsigned legacy_prefix)
{
    linux_put_value(p, fx, 464u, UINT32_C(0x46505853), 4u);
    linux_put_value(p, fx, 468u, 836u + legacy_prefix, 4u);
    linux_put_value(p, fx, 472u, 7u, 8u);
    linux_put_value(p, fx, 480u, 832u, 4u);
    linux_put_value(p, fx, 512u, 7u, 8u);
    memcpy(fx + 576u, p->emulator->x86.ymm_hi, p->is_64 ? 256u : 128u);
    linux_put_value(p, fx, 832u, UINT32_C(0x46505845), 4u);
}

static int tux_avx_restore(xxemul_linux_process *p, uint64_t address, const uint8_t fx[512])
{
    uint8_t upper[256] = {0}, header[64], magic[4], legacy[512];
    uint64_t present = 3u;
    if (linux_load_value(p, fx + 464u, 4u) == UINT32_C(0x46505853)) {
        if (linux_load_value(p, fx + 468u, 4u) != (p->is_64 ? 836u : 948u) ||
            linux_load_value(p, fx + 480u, 4u) != 832u || (linux_load_value(p, fx + 472u, 8u) & ~UINT64_C(7)) ||
            !linux_guest_read(p, address + 512u, header, 64u) || !linux_guest_read(p, address + 832u, magic, 4u) ||
            linux_load_value(p, magic, 4u) != UINT32_C(0x46505845)) return 0;
        present = linux_load_value(p, header, 8u);
        if ((present & ~UINT64_C(7)) || (present & ~linux_load_value(p, fx + 472u, 8u))) return 0;
        for (unsigned i = 8u; i < 64u; ++i) if (header[i]) return 0;
        if ((present & 4u) && !linux_guest_read(p, address + 576u, upper, p->is_64 ? 256u : 128u)) return 0;
    }
    memcpy(legacy, fx, sizeof(legacy));
    if (!(present & 1u)) {
        memset(legacy, 0, 24u); memset(legacy + 32u, 0, 128u);
        linux_put_value(p, legacy, 0u, 0x37fu, 2u);
    }
    if (!(present & 2u)) memset(legacy + 160u, 0, p->is_64 ? 256u : 128u);
    if (xxemul_windows_fxrstor(p->emulator, legacy) != XXEMUL_STATUS_OK) return 0;
    memcpy(p->emulator->x86.ymm_hi, upper, p->is_64 ? 256u : 128u);
    return 1;
}
