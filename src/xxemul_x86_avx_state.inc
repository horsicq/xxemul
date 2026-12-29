/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static xxemul_status avx_state_memory(xxemul *e, uint64_t base, unsigned offset, void *bytes, size_t size, int writing)
{
    uint64_t address = base + offset, last = address + size - 1u;
    if (address < base || last < address) return avx_fault(e, base, writing);
    if (e->mode == XXEMUL_MODE_X86_64 &&
        (((address >> 47u) != 0u && (address >> 47u) != UINT64_C(0x1ffff)) ||
         ((last >> 47u) != 0u && (last >> 47u) != UINT64_C(0x1ffff)))) return avx_fault(e, address, writing);
    return xxemul_x86_guest_memory(e, address, bytes, size, writing);
}

static xxemul_status avx_xstate(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, unsigned restore, unsigned saving, unsigned wide)
{
    uint8_t fx[512], header[64] = {0}, upper[256] = {0};
    uint64_t address, present, format = 0;
    const uint64_t request = e->x86.gpr[XXEMUL_X86_RAX] & 7u;
    const unsigned registers = e->mode == XXEMUL_MODE_X86_64 ? 16u : 8u;
    const unsigned compact = saving == 1u;
    if (in->operand_count != 1u || in->opcode[0].type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_address(e, in, &in->opcode[0], ip, 1u, 64u, !restore, &address);
    if (s != XXEMUL_STATUS_OK) return s;
    s = xxemul_windows_fxsave(e, fx);
    if (s != XXEMUL_STATUS_OK) return s;
    avx_put(fx + 6u, 2u, e->x87_env.opcode);
    avx_put(fx + 8u, wide ? 8u : 4u, e->x87_env.ip);
    avx_put(fx + 16u, wide ? 8u : 4u, e->x87_env.data);
    if (!wide) { avx_put(fx + 12u, 2u, e->x87_env.cs); avx_put(fx + 20u, 2u, e->x87_env.ds); }
    if (!restore) {
        unsigned in_use = 0u;
        if (avx_get(fx, 2u) != 0x37fu || avx_get(fx + 2u, 2u) || fx[4]) in_use |= 1u;
        for (unsigned i = 6u; i < 24u; ++i) if (fx[i]) in_use |= 1u;
        for (unsigned i = 32u; i < 160u; ++i) if (fx[i]) in_use |= 1u;
        if (avx_get(fx + 24u, 4u) != 0x1f80u) in_use |= 2u;
        for (unsigned i = 160u; i < 160u + registers * 16u; ++i) if (fx[i]) in_use |= 2u;
        for (unsigned i = 0u; i < registers; ++i)
            for (unsigned j = 0u; j < 16u; ++j) if (e->x86.ymm_hi[i][j]) in_use |= 4u;
        const uint64_t saved = request & (saving ? in_use : 7u);
        if (!compact) {
            if (address > UINT64_MAX - 519u) return avx_fault(e, address, 1);
            s = avx_preflight_memory(e, address + 512u, 8u);
            if (s != XXEMUL_STATUS_OK) return s;
            s = avx_state_memory(e, address, 512u, header, 8u, 0);
            if (s != XXEMUL_STATUS_OK) return s;
        }
        present = (avx_get(header, 8u) & ~request) | (request & in_use);
        avx_put(header, 8u, present);
        if (compact) avx_put(header + 8u, 8u, UINT64_C(0x8000000000000000) | request);
        if (saved & 1u) {
            s = avx_state_memory(e, address, 0u, fx, 24u, 1);
            if (s == XXEMUL_STATUS_OK) s = avx_state_memory(e, address, 32u, fx + 32u, 128u, 1);
        }
        if (s == XXEMUL_STATUS_OK && (request & 6u)) s = avx_state_memory(e, address, 24u, fx + 24u, 8u, 1);
        if (s == XXEMUL_STATUS_OK && (saved & 2u)) s = avx_state_memory(e, address, 160u, fx + 160u, registers * 16u, 1);
        if (s == XXEMUL_STATUS_OK && (saved & 4u)) {
            memcpy(upper, e->x86.ymm_hi, registers * 16u);
            s = avx_state_memory(e, address, 576u, upper, registers * 16u, 1);
        }
        if (s == XXEMUL_STATUS_OK) s = avx_state_memory(e, address, 512u, header, compact ? 64u : 8u, 1);
        return s;
    }
    s = avx_state_memory(e, address, 512u, header, 64u, 0);
    if (s != XXEMUL_STATUS_OK) return s;
    present = avx_get(header, 8u); format = avx_get(header + 8u, 8u);
    if (present & ~UINT64_C(7)) return avx_fault(e, address, 0);
    if (format && (!(format >> 63u) || (format & UINT64_C(0x7ffffffffffffff8)) || (present & ~format))) return avx_fault(e, address, 0);
    for (unsigned i = 16u; i < 64u; ++i) if (header[i]) return avx_fault(e, address, 0);
    if (request & 1u) {
        if (present & 1u) {
            s = avx_state_memory(e, address, 0u, fx, 24u, 0);
            if (s == XXEMUL_STATUS_OK) s = avx_state_memory(e, address, 32u, fx + 32u, 128u, 0);
        } else {
            memset(fx, 0, 24u); memset(fx + 32u, 0, 128u); avx_put(fx, 2u, 0x37fu);
        }
    }
    if (s == XXEMUL_STATUS_OK && (request & 6u)) s = avx_state_memory(e, address, 24u, fx + 24u, 4u, 0);
    if (s != XXEMUL_STATUS_OK) return s;
    if (avx_get(fx + 24u, 4u) & UINT64_C(0xffff0000)) return avx_fault(e, address, 0);
    if (request & 2u) {
        if (present & 2u) s = avx_state_memory(e, address, 160u, fx + 160u, registers * 16u, 0);
        else memset(fx + 160u, 0, registers * 16u);
    }
    if (s == XXEMUL_STATUS_OK && (request & present & 4u)) s = avx_state_memory(e, address, 576u, upper, registers * 16u, 0);
    if (s != XXEMUL_STATUS_OK) return s;
    if (request & 1u) {
        s = xxemul_windows_fxrstor(e, fx);
        if (s != XXEMUL_STATUS_OK) return s;
        e->x87_env.opcode = (uint16_t)avx_get(fx + 6u, 2u) & 0x7ffu;
        e->x87_env.ip = avx_get(fx + 8u, wide ? 8u : 4u);
        e->x87_env.data = avx_get(fx + 16u, wide ? 8u : 4u);
        e->x87_env.cs = wide ? 0u : (uint16_t)avx_get(fx + 12u, 2u);
        e->x87_env.ds = wide ? 0u : (uint16_t)avx_get(fx + 20u, 2u);
    } else {
        if (request & 6u) e->x86_mxcsr = (uint32_t)avx_get(fx + 24u, 4u);
        if (request & 2u) memcpy(e->x86.xmm, fx + 160u, registers * 16u);
    }
    if (request & 4u) memcpy(e->x86.ymm_hi, upper, registers * 16u);
    return XXEMUL_STATUS_OK;
}
