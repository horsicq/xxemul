/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static size_t win_avx_context_size(const xxemul *e)
{
    return e->arch == XXEMUL_ARCH_X86 ? (e->mode == XXEMUL_MODE_X86_64 ? 0x640u : 0x440u) : xxemul_windows_context_size(e);
}

static uint32_t win_avx_context_flags(const xxemul *e)
{
    return xxemul_windows_context_all(e) | (e->arch == XXEMUL_ARCH_X86 ? 0x40u : 0u);
}

static int win_avx_context_read_for(xxemul_windows *p, const xxemul *e, uint64_t address, uint8_t *bytes, size_t *size)
{
    size_t base = xxemul_windows_context_size(e);
    if (!win_read(p, address, bytes, base)) return 0;
    *size = base;
    if (e->arch != XXEMUL_ARCH_X86 || !(win_le32(bytes + (e->mode == XXEMUL_MODE_X86_64 ? 48u : 0u)) & 0x40u)) return 1;
    if (!win_read(p, address + base, bytes + base, 24u)) return 0;
    uint32_t offset = win_le32(bytes + base + 16u), length = win_le32(bytes + base + 20u);
    if (offset < 24u || offset > XXEMUL_WINDOWS_CONTEXT_XSTATE_SIZE - base ||
        length < 320u || length > XXEMUL_WINDOWS_CONTEXT_XSTATE_SIZE - base - offset) return 0;
    *size = base + offset + length;
    return win_read(p, address + base + 24u, bytes + base + 24u, *size - base - 24u);
}

static int win_avx_context_read(xxemul_windows *p, uint64_t address, uint8_t *bytes, size_t *size)
{
    return win_avx_context_read_for(p, p->emulator, address, bytes, size);
}

static xxemul_status win_avx_restore_saved(xxemul *e, const uint8_t *bytes)
{
    size_t size = xxemul_windows_context_size(e);
    if (e->arch == XXEMUL_ARCH_X86 && (win_le32(bytes + (e->mode == XXEMUL_MODE_X86_64 ? 48u : 0u)) & 0x40u))
        size = XXEMUL_WINDOWS_CONTEXT_XSTATE_SIZE;
    return xxemul_windows_context_restore(e, bytes, size);
}
