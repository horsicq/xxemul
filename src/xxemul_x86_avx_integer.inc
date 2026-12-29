/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static xxemul_status avx_bmi(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip)
{
    const unsigned name = in->name_id, n = in->opcode[0].size, bits = n * 8u;
    const unsigned unary = name == CDISASM_X86_NAME_BLSI || name == CDISASM_X86_NAME_BLSMSK || name == CDISASM_X86_NAME_BLSR;
    const uint64_t mask = n == 8u ? UINT64_MAX : UINT32_MAX;
    uint64_t a, b = 0, r = 0, high, flags = e->x86.flags;
    xxemul_status s;
    if ((n != 4u && n != 8u) || (n == 8u && e->mode != XXEMUL_MODE_X86_64) || in->operand_count != (unary ? 2u : 3u))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (name == CDISASM_X86_NAME_MULX) {
        s = avx_scalar_read(e, in, &in->opcode[2], ip, &b);
        if (s != XXEMUL_STATUS_OK) return s;
        a = e->x86.gpr[XXEMUL_X86_RDX] & mask;
        if (n == 8u) xxemul_x86_multiply_u64(a, b, &r, &high);
        else { r = a * (b & mask); high = r >> 32u; }
        s = avx_scalar_write(e, in, &in->opcode[1], ip, r & mask);
        return s == XXEMUL_STATUS_OK ? avx_scalar_write(e, in, &in->opcode[0], ip, high) : s;
    }
    s = avx_scalar_read(e, in, &in->opcode[1], ip, &a);
    if (s == XXEMUL_STATUS_OK && !unary) s = avx_scalar_read(e, in, &in->opcode[2], ip, &b);
    if (s != XXEMUL_STATUS_OK) return s;
    a &= mask;
    b &= mask;
    switch (name) {
        case CDISASM_X86_NAME_ANDN: r = ~a & b; break;
        case CDISASM_X86_NAME_BEXTR: {
            unsigned start = (unsigned)b & 255u;
            unsigned length = (unsigned)(b >> 8u) & 255u;
            if (start < bits) {
                r = a >> start;
                if (length < bits - start) r &= length ? (UINT64_C(1) << length) - 1u : 0u;
            }
            break;
        }
        case CDISASM_X86_NAME_BLSI: r = a & (0u - a); break;
        case CDISASM_X86_NAME_BLSMSK: r = a ^ (a - 1u); break;
        case CDISASM_X86_NAME_BLSR: r = a & (a - 1u); break;
        case CDISASM_X86_NAME_BZHI: {
            unsigned count = (unsigned)b & 255u;
            r = count >= bits ? a : a & ((UINT64_C(1) << count) - 1u);
            break;
        }
        case CDISASM_X86_NAME_PDEP:
        case CDISASM_X86_NAME_PEXT: {
            unsigned at = 0;
            for (unsigned i = 0; i < bits; ++i) if ((b >> i) & 1u) {
                if (name == CDISASM_X86_NAME_PDEP) r |= ((a >> at) & 1u) << i;
                else r |= ((a >> i) & 1u) << at;
                ++at;
            }
            break;
        }
        case CDISASM_X86_NAME_RORX: {
            unsigned count = (unsigned)b & (bits - 1u);
            r = count ? (a >> count) | (a << (bits - count)) : a;
            break;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    r &= mask;
    if (name != CDISASM_X86_NAME_PDEP && name != CDISASM_X86_NAME_PEXT && name != CDISASM_X86_NAME_RORX) {
        flags &= ~UINT64_C(0x8d5);
        if (!r) flags |= XXEMUL_X86_FLAG_ZF;
        if (name != CDISASM_X86_NAME_BEXTR && (r >> (bits - 1u))) flags |= XXEMUL_X86_FLAG_SF;
        if ((name == CDISASM_X86_NAME_BLSI && a) ||
            ((name == CDISASM_X86_NAME_BLSR || name == CDISASM_X86_NAME_BLSMSK) && !a) ||
            (name == CDISASM_X86_NAME_BZHI && (b & 255u) >= bits)) flags |= XXEMUL_X86_FLAG_CF;
    }
    s = avx_scalar_write(e, in, &in->opcode[0], ip, r);
    if (s == XXEMUL_STATUS_OK) e->x86.flags = flags;
    return s;
}

static xxemul_status avx_cmpxchg16b(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip)
{
    uint8_t old[16], value[16];
    uint64_t address;
    if (e->mode != XXEMUL_MODE_X86_64 || in->operand_count != 1u || in->opcode[0].type != CDISASM_OPERAND_MEMORY)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_address(e, in, &in->opcode[0], ip, 16u, 16u, 1, &address);
    if (s == XXEMUL_STATUS_OK) s = xxemul_x86_guest_memory(e, address, old, 16u, 0);
    if (s != XXEMUL_STATUS_OK) return s;
    const int equal = avx_get(old, 8u) == e->x86.gpr[0] && avx_get(old + 8u, 8u) == e->x86.gpr[2];
    memcpy(value, old, 16u);
    if (equal) { avx_put(value, 8u, e->x86.gpr[3]); avx_put(value + 8u, 8u, e->x86.gpr[1]); }
    /* A failed compare still performs a write cycle and requires write access. */
    s = xxemul_x86_guest_memory(e, address, value, 16u, 1);
    if (s != XXEMUL_STATUS_OK) return s;
    e->x86.flags = (e->x86.flags & ~XXEMUL_X86_FLAG_ZF) | (equal ? XXEMUL_X86_FLAG_ZF : 0u);
    if (!equal) { e->x86.gpr[0] = avx_get(old, 8u); e->x86.gpr[2] = avx_get(old + 8u, 8u); }
    return XXEMUL_STATUS_OK;
}

static xxemul_status avx_crc32(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip)
{
    uint64_t a, b;
    if (in->operand_count != 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_scalar_read(e, in, &in->opcode[0], ip, &a);
    if (s == XXEMUL_STATUS_OK) s = avx_scalar_read(e, in, &in->opcode[1], ip, &b);
    if (s != XXEMUL_STATUS_OK) return s;
    uint32_t crc = (uint32_t)a;
    for (unsigned i = 0; i < in->opcode[1].size * 8u; ++i) {
        unsigned bit = (crc ^ (uint32_t)(b >> i)) & 1u;
        crc = (crc >> 1u) ^ (bit ? UINT32_C(0x82f63b78) : 0u);
    }
    return avx_scalar_write(e, in, &in->opcode[0], ip, crc);
}

static unsigned avx_string_length(uint64_t value, unsigned bits, unsigned maximum)
{
    if (bits == 32u) value &= UINT32_MAX;
    if (value >> (bits - 1u)) value = (0u - value) & (bits == 32u ? UINT32_MAX : UINT64_MAX);
    return value < maximum ? (unsigned)value : maximum;
}

static xxemul_status avx_string(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, unsigned name)
{
    uint8_t a[16], b[16], r[16] = {0};
    int32_t x[16], y[16];
    const unsigned imm = (unsigned)in->opcode[2].imm;
    const unsigned w = (imm & 1u) + 1u, n = 16u / w, operation = (imm >> 2u) & 3u;
    const unsigned explicit_length = name == CDISASM_X86_NAME_PCMPESTRI || name == CDISASM_X86_NAME_PCMPESTRM;
    const unsigned index = name == CDISASM_X86_NAME_PCMPESTRI || name == CDISASM_X86_NAME_PCMPISTRI;
    unsigned la = n, lb = n, mask = 0, all = (1u << n) - 1u;
    if (in->operand_count != 3u || in->opcode[2].type != CDISASM_OPERAND_IMMEDIATE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_read(e, in, &in->opcode[0], ip, a, 16u, 0u);
    if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[1], ip, b, 16u, 0u);
    if (s != XXEMUL_STATUS_OK) return s;
    for (unsigned i = 0; i < n; ++i) {
        unsigned aa = (unsigned)avx_get(a + i * w, w), bb = (unsigned)avx_get(b + i * w, w);
        x[i] = (int32_t)aa; y[i] = (int32_t)bb;
        if ((imm & 2u) && (aa & (1u << (w * 8u - 1u)))) x[i] -= (int32_t)(1u << (w * 8u));
        if ((imm & 2u) && (bb & (1u << (w * 8u - 1u)))) y[i] -= (int32_t)(1u << (w * 8u));
        if (!aa && la == n) la = i;
        if (!bb && lb == n) lb = i;
    }
    if (explicit_length) {
        unsigned wide = (in->opcode_flags & CDISASM_PREFIX_REX_W) || in->name_id == CDISASM_X86_NAME_PCMPESTRI64 ||
                        in->name_id == CDISASM_X86_NAME_PCMPESTRM64 || in->name_id == CDISASM_X86_NAME_VPCMPESTRI64 ||
                        in->name_id == CDISASM_X86_NAME_VPCMPESTRM64;
        unsigned bits = e->mode == XXEMUL_MODE_X86_64 && wide ? 64u : 32u;
        la = avx_string_length(e->x86.gpr[0], bits, n);
        lb = avx_string_length(e->x86.gpr[2], bits, n);
    }
    for (unsigned j = 0; j < n; ++j) {
        unsigned match = 0;
        if (operation == 0u) {
            for (unsigned i = 0; i < la && j < lb; ++i) match |= x[i] == y[j];
        } else if (operation == 1u) {
            for (unsigned i = 0; i + 1u < la && j < lb; i += 2u) match |= x[i] <= y[j] && y[j] <= x[i + 1u];
        } else if (operation == 2u) {
            match = j < la && j < lb ? x[j] == y[j] : j >= la && j >= lb;
        } else {
            match = 1u;
            /* A candidate at the end of the register is a partial match. */
            for (unsigned i = 0; i < n - j; ++i) if (i < la && (i + j >= lb || x[i] != y[i + j])) match = 0u;
        }
        mask |= match << j;
    }
    if ((imm & 0x30u) == 0x10u) mask ^= all;
    else if ((imm & 0x30u) == 0x30u) mask ^= (1u << lb) - 1u;
    e->x86.flags = (e->x86.flags & ~UINT64_C(0x8d5)) | (mask ? 1u : 0u) |
                   (lb < n ? 0x40u : 0u) | (la < n ? 0x80u : 0u) | ((mask & 1u) ? 0x800u : 0u);
    if (index) {
        unsigned at = n;
        if (imm & 0x40u) { for (unsigned i = 0; i < n; ++i) if (mask & (1u << i)) at = i; }
        else { for (unsigned i = n; i-- > 0u;) if (mask & (1u << i)) at = i; }
        e->x86.gpr[XXEMUL_X86_RCX] = at;
    } else {
        if (imm & 0x40u) { for (unsigned i = 0; i < n; ++i) if (mask & (1u << i)) memset(r + i * w, 255, w); }
        else avx_put(r, 2u, mask);
        memcpy(e->x86.xmm[0], r, 16u);
        if (in->opcode_flags & CDISASM_PREFIX_VEX) memset(e->x86.ymm_hi[0], 0, 16u);
    }
    return XXEMUL_STATUS_OK;
}
