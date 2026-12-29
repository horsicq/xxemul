/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static xxemul_status win_xstate_location(const xxemul *e, const uint8_t *bytes, size_t size, size_t *at)
{
    size_t legacy = xxemul_windows_context_size(e);
    if (size < legacy + 24u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    int32_t offset = (int32_t)get(bytes + legacy + 16u, 4u);
    uint32_t length = (uint32_t)get(bytes + legacy + 20u, 4u);
    if (offset < 24 || length < 320u || (size_t)offset > size - legacy || length > size - legacy - (size_t)offset)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    *at = legacy + (size_t)offset;
    uint64_t present = get(bytes + *at, 8u), compact = get(bytes + *at + 8u, 8u);
    if ((present & ~UINT64_C(7)) || compact) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (unsigned i = 16u; i < 64u; ++i) if (bytes[*at + i]) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_xstate_capture(const xxemul *e, const xxemul_x86_state *cpu, uint8_t *bytes, size_t size)
{
    size_t legacy = xxemul_windows_context_size(e), at = e->mode == XXEMUL_MODE_X86_64 ? 0x500u : 0x300u;
    if (get(bytes + (e->mode == XXEMUL_MODE_X86_64 ? 48u : 0u), 4u) & 0x40u) {
        xxemul_status status = win_xstate_location(e, bytes, size, &at);
        if (status != XXEMUL_STATUS_OK) return status;
        if (get(bytes + at, 8u) & 4u) memcpy(bytes + at + 64u, cpu->ymm_hi, e->mode == XXEMUL_MODE_X86_64 ? 256u : 128u);
        return XXEMUL_STATUS_OK;
    }
    if (size < at + 320u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(bytes + legacy, 0, at + 320u - legacy);
    put(bytes + legacy, 4u, (uint32_t)(0u - (uint32_t)legacy));
    put(bytes + legacy + 4u, 4u, at + 320u);
    put(bytes + legacy + 8u, 4u, (uint32_t)(0u - (uint32_t)legacy));
    put(bytes + legacy + 12u, 4u, legacy);
    put(bytes + legacy + 16u, 4u, at - legacy);
    put(bytes + legacy + 20u, 4u, 320u);
    put(bytes + at, 8u, 4u);
    memcpy(bytes + at + 64u, cpu->ymm_hi, e->mode == XXEMUL_MODE_X86_64 ? 256u : 128u);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_xstate_restore(const xxemul *e, const uint8_t *bytes, size_t size, xxemul_x86_state *cpu)
{
    size_t at;
    xxemul_status status = win_xstate_location(e, bytes, size, &at);
    if (status != XXEMUL_STATUS_OK) return status;
    size_t n = e->mode == XXEMUL_MODE_X86_64 ? 256u : 128u;
    if (get(bytes + at, 8u) & 4u) memcpy(cpu->ymm_hi, bytes + at + 64u, n);
    else memset(cpu->ymm_hi, 0, n);
    return XXEMUL_STATUS_OK;
}
