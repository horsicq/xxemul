/* Copyright (c) 2026 hors<horsicq@gmail.com> */

enum { AM_FULL, AM_ALIGNED, AM_SCALAR, AM_INTEGER, AM_LOW, AM_HIGH, AM_HL, AM_LH,
       AM_BROADCAST, AM_DUP, AM_INSERT, AM_EXTRACT, AM_INSERTPS, AM_INSERT128, AM_EXTRACT128,
       AM_PERM2, AM_PERMD, AM_PERMQ, AM_PERMIL, AM_WIDEN, AM_MOVMASK, AM_TEST, AM_TESTFP };

static xxemul_status avx_move(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, unsigned kind, unsigned w, unsigned extra)
{
    uint8_t a[32] = {0}, b[32] = {0}, r[32] = {0};
    const cdisasm_x86_operand *dst = &in->opcode[0], *src = &in->opcode[1];
    const unsigned vex = (in->opcode_flags & CDISASM_PREFIX_VEX) != 0u;
    unsigned n = avx_reg(dst) >= 0 ? dst->size : src->size;
    unsigned imm = (unsigned)in->opcode[in->operand_count - 1u].imm & 255u;
    uint64_t value = 0;
    xxemul_status s;
    if (kind == AM_FULL || kind == AM_ALIGNED) {
        s = avx_read(e, in, src, ip, r, n, kind == AM_ALIGNED ? n : 0u);
        return s == XXEMUL_STATUS_OK ? avx_write(e, in, dst, ip, r, n, kind == AM_ALIGNED ? n : 0u) : s;
    }
    if (kind == AM_SCALAR) {
        if (in->operand_count == 3u) {
            s = avx_read(e, in, src, ip, r, 16u, 0u);
            if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[2], ip, r, w, 0u);
        } else s = avx_read(e, in, src, ip, r, w, 0u);
        return s == XXEMUL_STATUS_OK ? avx_write(e, in, dst, ip, r, avx_reg(dst) >= 0 ? 16u : w, 0u) : s;
    }
    if (kind == AM_INTEGER) {
        if (avx_reg(src) >= 0) {
            s = avx_read(e, in, src, ip, r, w, 0u);
            if (s != XXEMUL_STATUS_OK) return s;
            if (dst->type == CDISASM_OPERAND_REGISTER && avx_reg(dst) < 0)
                return avx_scalar_write(e, in, dst, ip, avx_get(r, w));
        } else {
            s = avx_scalar_read(e, in, src, ip, &value);
            if (s != XXEMUL_STATUS_OK) return s;
            avx_put(r, w, value);
        }
        return avx_write(e, in, dst, ip, r, avx_reg(dst) >= 0 ? 16u : w, 0u);
    }
    if (kind == AM_HIGH || kind == AM_LOW || kind == AM_HL || kind == AM_LH) {
        if (in->operand_count == 2u) {
            s = avx_read(e, in, src, ip, a, 16u, 0u);
            return s == XXEMUL_STATUS_OK ? avx_write(e, in, dst, ip, a + (kind == AM_HIGH ? 8u : 0u), 8u, 0u) : s;
        }
        s = avx_read(e, in, src, ip, r, 16u, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[2], ip, b, kind == AM_HL || kind == AM_LH ? 16u : 8u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        memcpy(r + (kind == AM_HIGH || kind == AM_LH ? 8u : 0u), b + (kind == AM_HL ? 8u : 0u), 8u);
        return avx_write(e, in, dst, ip, r, 16u, 0u);
    }
    if (kind == AM_BROADCAST) {
        s = avx_read(e, in, src, ip, a, w, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < n; i += w) memcpy(r + i, a, w);
    } else if (kind == AM_DUP) {
        s = avx_read(e, in, src, ip, a, w == 8u && n == 16u ? 8u : n, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < n / w; ++i) memcpy(r + i * w, a + ((i & ~1u) + extra) * w, w);
    } else if (kind == AM_WIDEN) {
        unsigned to = extra & 15u, bytes = n / to * w;
        s = avx_read(e, in, src, ip, a, bytes, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < n / to; ++i) {
            value = avx_get(a + i * w, w);
            avx_put(r + i * to, to, extra & 16u ? (uint64_t)avx_signed(value, w) : value);
        }
    } else if (kind == AM_INSERT || kind == AM_INSERTPS) {
        const cdisasm_x86_operand *input = &in->opcode[vex ? 2u : 1u];
        s = avx_read(e, in, &in->opcode[vex ? 1u : 0u], ip, r, 16u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        if (kind == AM_INSERTPS && avx_reg(input) >= 0) {
            s = avx_read(e, in, input, ip, a, 16u, 0u);
            value = avx_get(a + ((imm >> 6u) & 3u) * 4u, 4u);
        } else s = avx_scalar_read(e, in, input, ip, &value);
        if (s != XXEMUL_STATUS_OK) return s;
        if (kind == AM_INSERTPS) {
            avx_put(r + ((imm >> 4u) & 3u) * 4u, 4u, value);
            for (unsigned i = 0; i < 4u; ++i) if (imm & (1u << i)) memset(r + i * 4u, 0, 4u);
        } else avx_put(r + (imm & (16u / w - 1u)) * w, w, value);
        n = 16u;
    } else if (kind == AM_EXTRACT) {
        s = avx_read(e, in, src, ip, a, 16u, 0u);
        return s == XXEMUL_STATUS_OK ? avx_scalar_write(e, in, dst, ip, avx_get(a + (imm & (16u / w - 1u)) * w, w)) : s;
    } else if (kind == AM_INSERT128) {
        s = avx_read(e, in, src, ip, r, 32u, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[2], ip, r + (imm & 1u) * 16u, 16u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        n = 32u;
    } else if (kind == AM_EXTRACT128) {
        s = avx_read(e, in, src, ip, a, 32u, 0u);
        return s == XXEMUL_STATUS_OK ? avx_write(e, in, dst, ip, a + (imm & 1u) * 16u, 16u, 0u) : s;
    } else if (kind == AM_PERM2) {
        s = avx_read(e, in, src, ip, a, 32u, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[2], ip, b, 32u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < 2u; ++i) {
            unsigned ctl = (imm >> (i * 4u)) & 15u;
            if (!(ctl & 8u)) memcpy(r + i * 16u, (ctl & 2u ? b : a) + (ctl & 1u) * 16u, 16u);
        }
    } else if (kind == AM_PERMD) {
        s = avx_read(e, in, src, ip, a, 32u, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[2], ip, b, 32u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < 8u; ++i) memcpy(r + i * 4u, b + (avx_get(a + i * 4u, 4u) & 7u) * 4u, 4u);
    } else if (kind == AM_PERMQ) {
        s = avx_read(e, in, src, ip, a, 32u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < 4u; ++i) memcpy(r + i * 8u, a + ((imm >> (2u * i)) & 3u) * 8u, 8u);
    } else if (kind == AM_PERMIL) {
        const cdisasm_x86_operand *ctl = &in->opcode[2];
        s = avx_read(e, in, src, ip, a, n, 0u);
        if (s == XXEMUL_STATUS_OK && ctl->type != CDISASM_OPERAND_IMMEDIATE) s = avx_read(e, in, ctl, ip, b, n, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < n / w; ++i) {
            unsigned select = ctl->type == CDISASM_OPERAND_IMMEDIATE ? (imm >> (w == 4u ? (i % 4u) * 2u : i)) :
                              (unsigned)(avx_get(b + i * w, w) >> (w == 8u ? 1u : 0u));
            memcpy(r + i * w, a + (i * w / 16u) * 16u + (select & (16u / w - 1u)) * w, w);
        }
    } else if (kind == AM_MOVMASK) {
        n = src->size;
        s = avx_read(e, in, src, ip, a, n, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        for (unsigned i = 0; i < n / w; ++i) value |= (uint64_t)(a[(i + 1u) * w - 1u] >> 7u) << i;
        return avx_scalar_write(e, in, dst, ip, value);
    } else if (kind == AM_TEST || kind == AM_TESTFP) {
        n = dst->size;
        s = avx_read(e, in, dst, ip, a, n, 0u);
        if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, src, ip, b, n, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
        unsigned both = 0, other = 0;
        for (unsigned i = 0; i < n; ++i) {
            unsigned mask = kind == AM_TEST ? 255u : (i % w == w - 1u ? 128u : 0u);
            both |= a[i] & b[i] & mask; other |= ~a[i] & b[i] & mask;
        }
        e->x86.flags = (e->x86.flags & ~UINT64_C(0x8d5)) | (both ? 0u : 0x40u) | (other ? 0u : 1u);
        return XXEMUL_STATUS_OK;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return avx_write(e, in, dst, ip, r, n, 0u);
}

static xxemul_status avx_gather(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, unsigned data_w, unsigned index_w)
{
    uint8_t values[32] = {0}, indices[32] = {0}, mask[32] = {0};
    const cdisasm_x86_operand *dst = &in->opcode[0], *mem = &in->opcode[1], *msk = &in->opcode[2];
    cdisasm_x86_operand index = *dst, base = *mem;
    index.reg = mem->index_reg;
    index.size = index.reg >= CDISASM_X86_REG_YMM0 && index.reg <= CDISASM_X86_REG_YMM15 ? 32u : 16u;
    const int d = avx_reg(dst), k = avx_reg(msk), j = avx_reg(&index);
    if (in->operand_count != 3u || mem->type != CDISASM_OPERAND_MEMORY || d < 0 || k < 0 || j < 0 || d == k || d == j || k == j)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    unsigned lanes = dst->size / data_w;
    if (index.size / index_w < lanes) lanes = index.size / index_w;
    xxemul_status s = avx_read(e, in, dst, ip, values, dst->size, 0u);
    if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, msk, ip, mask, msk->size, 0u);
    if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &index, ip, indices, index.size, 0u);
    if (s != XXEMUL_STATUS_OK) return s;
    base.index_reg = CDISASM_X86_REG_NONE;
    base.size = (uint8_t)data_w;
    uint64_t offset;
    s = xxemul_x86_effective_offset(e, in, &base, ip, &offset);
    if (s != XXEMUL_STATUS_OK) return s;
    for (unsigned i = 0; i < lanes; ++i)
        memset(mask + i * data_w, mask[(i + 1u) * data_w - 1u] & 128u ? 255 : 0, data_w);
    /* Successful lanes and the cleared mask survive a later lane fault. */
    for (unsigned i = 0; i < lanes; ++i) {
        if (mask[(i + 1u) * data_w - 1u] & 128u) {
            uint64_t disp = (uint64_t)avx_signed(avx_get(indices + i * index_w, index_w), index_w);
            cdisasm_x86_operand element = base;
            element.flags = CDISASM_OPERAND_FLAG_HAS_ADDRESS;
            element.address = (offset + disp * (mem->scale ? mem->scale : 1u)) & xxemul_x86_operand_address_mask(e, in);
            element.base_reg = CDISASM_X86_REG_NONE;
            s = avx_read(e, in, &element, ip, values + i * data_w, data_w, 0u);
            if (s != XXEMUL_STATUS_OK) break;
        }
        memset(mask + i * data_w, 0, data_w);
    }
    memset(values + lanes * data_w, 0, 32u - lanes * data_w);
    memset(mask + lanes * data_w, 0, 32u - lanes * data_w);
    (void)avx_write(e, in, dst, ip, values, dst->size, 0u);
    (void)avx_write(e, in, msk, ip, mask, msk->size, 0u);
    if (s != XXEMUL_STATUS_OK) {
        e->x86.flags |= UINT64_C(0x10000);
        e->x86_rep_partial = 1;
    }
    return s;
}

static xxemul_status avx_maskmove(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, unsigned w)
{
    const int store = in->opcode[0].type == CDISASM_OPERAND_MEMORY;
    const cdisasm_x86_operand *mem = &in->opcode[store ? 0u : 2u], *vec = &in->opcode[store ? 2u : 0u];
    uint8_t mask[32] = {0}, data[32] = {0};
    unsigned n = vec->size;
    uint64_t base;
    xxemul_status s = avx_read(e, in, &in->opcode[1], ip, mask, n, 0u);
    if (s == XXEMUL_STATUS_OK && store) s = avx_read(e, in, vec, ip, data, n, 0u);
    if (s != XXEMUL_STATUS_OK) return s;
    s = xxemul_x86_effective_offset(e, in, mem, ip, &base);
    if (s != XXEMUL_STATUS_OK) return s;
    for (unsigned i = 0; i < n; i += w) if (mask[i + w - 1u] & 128u) {
        cdisasm_x86_operand element = *mem;
        element.base_reg = element.index_reg = CDISASM_X86_REG_NONE;
        element.flags = CDISASM_OPERAND_FLAG_HAS_ADDRESS;
        element.address = base + i;
        s = store ? avx_write(e, in, &element, ip, data + i, w, 0u) : avx_read(e, in, &element, ip, data + i, w, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
    }
    return store ? XXEMUL_STATUS_OK : avx_write(e, in, vec, ip, data, n, 0u);
}

static xxemul_status avx_maskmovdqu(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, cdisasm_x86_reg_id segment)
{
    uint8_t bytes[16], mask[16];
    xxemul_status s = avx_read(e, in, &in->opcode[0], ip, bytes, 16u, 0u);
    if (s == XXEMUL_STATUS_OK) s = avx_read(e, in, &in->opcode[1], ip, mask, 16u, 0u);
    if (s != XXEMUL_STATUS_OK) return s;
    cdisasm_x86_operand mem = {0};
    mem.type = CDISASM_OPERAND_MEMORY;
    mem.segment_reg = segment;
    mem.flags = CDISASM_OPERAND_FLAG_HAS_ADDRESS;
    for (unsigned i = 0; i < 16u; ++i) if (mask[i] & 128u) {
        mem.address = e->x86.gpr[XXEMUL_X86_RDI] + i;
        s = avx_write(e, in, &mem, ip, bytes + i, 1u, 0u);
        if (s != XXEMUL_STATUS_OK) return s;
    }
    return XXEMUL_STATUS_OK;
}
