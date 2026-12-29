/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The packed instructions of MMX, SSE to SSE4.1 that the main switch and
 * xxemul_mmx_execute do not know. Included by xxemul_x86.c; both call
 * xxemul_x86_sse_more as their last resort. One lane routine serves the 8-byte
 * and the 16-byte form of an instruction. */

static int32_t sse_get(const uint8_t *p, unsigned lane, unsigned width, int is_signed)
{
    if (width == 1u) return is_signed ? (int8_t)p[lane] : p[lane];
    if (width == 2u) {
        uint16_t v;
        memcpy(&v, p + lane * 2u, 2u);
        return is_signed ? (int16_t)v : v;
    }
    {
        int32_t v;
        memcpy(&v, p + lane * 4u, 4u);
        return v;
    }
}
static void sse_put(uint8_t *p, unsigned lane, unsigned width, int64_t value)
{
    uint32_t v = (uint32_t)value;
    memcpy(p + lane * width, &v, width); /* little-endian hosts, as elsewhere in this file */
}
static int64_t sse_clamp(int64_t value, int64_t low, int64_t high) { return value < low ? low : value > high ? high : value; }

/* r = a op b over n bytes. Returns 0 when the instruction is not one of these. */
static int sse_packed(unsigned name, const uint8_t *a, const uint8_t *b, unsigned n, uint8_t *r)
{
    unsigned i, width = 1u;
    switch (name) {
#define LANES(w, s, expression) \
        for (width = (w), i = 0; i < n / width; ++i) { \
            const int64_t x = sse_get(a, i, width, (s)), y = sse_get(b, i, width, (s)); \
            sse_put(r, i, width, (expression)); \
        } \
        return 1
        case CDISASM_X86_NAME_PADDUSB: LANES(1u, 0, sse_clamp(x + y, 0, 255));
        case CDISASM_X86_NAME_PADDUSW: LANES(2u, 0, sse_clamp(x + y, 0, 65535));
        case CDISASM_X86_NAME_PADDSB: LANES(1u, 1, sse_clamp(x + y, -128, 127));
        case CDISASM_X86_NAME_PADDSW: LANES(2u, 1, sse_clamp(x + y, -32768, 32767));
        case CDISASM_X86_NAME_PSUBUSB: LANES(1u, 0, sse_clamp(x - y, 0, 255));
        case CDISASM_X86_NAME_PSUBUSW: LANES(2u, 0, sse_clamp(x - y, 0, 65535));
        case CDISASM_X86_NAME_PSUBSB: LANES(1u, 1, sse_clamp(x - y, -128, 127));
        case CDISASM_X86_NAME_PSUBSW: LANES(2u, 1, sse_clamp(x - y, -32768, 32767));
        case CDISASM_X86_NAME_PADDB: LANES(1u, 0, x + y);
        case CDISASM_X86_NAME_PADDW: LANES(2u, 0, x + y);
        case CDISASM_X86_NAME_PADDD: LANES(4u, 0, x + y);
        case CDISASM_X86_NAME_PSUBB: LANES(1u, 0, x - y);
        case CDISASM_X86_NAME_PSUBW: LANES(2u, 0, x - y);
        case CDISASM_X86_NAME_PSUBD: LANES(4u, 0, x - y);
        case CDISASM_X86_NAME_PCMPEQW: LANES(2u, 0, x == y ? -1 : 0);
        case CDISASM_X86_NAME_PCMPEQD: LANES(4u, 0, x == y ? -1 : 0);
        case CDISASM_X86_NAME_PCMPGTB: LANES(1u, 1, x > y ? -1 : 0);
        case CDISASM_X86_NAME_PCMPGTW: LANES(2u, 1, x > y ? -1 : 0);
        case CDISASM_X86_NAME_PCMPGTD: LANES(4u, 1, x > y ? -1 : 0);
        case CDISASM_X86_NAME_PMULLW: LANES(2u, 1, x * y);
        case CDISASM_X86_NAME_PMULHW: LANES(2u, 1, (x * y) >> 16);
        case CDISASM_X86_NAME_PMULHUW: LANES(2u, 0, (x * y) >> 16);
        case CDISASM_X86_NAME_PMULHRSW: LANES(2u, 1, (((x * y) >> 14) + 1) >> 1);
        case CDISASM_X86_NAME_PMULLD: LANES(4u, 1, (uint32_t)x * (uint32_t)y);
        case CDISASM_X86_NAME_PAVGB: LANES(1u, 0, (x + y + 1) >> 1);
        case CDISASM_X86_NAME_PAVGW: LANES(2u, 0, (x + y + 1) >> 1);
        case CDISASM_X86_NAME_PMINUB: LANES(1u, 0, x < y ? x : y);
        case CDISASM_X86_NAME_PMAXUB: LANES(1u, 0, x > y ? x : y);
        case CDISASM_X86_NAME_PMINSB: LANES(1u, 1, x < y ? x : y);
        case CDISASM_X86_NAME_PMAXSB: LANES(1u, 1, x > y ? x : y);
        case CDISASM_X86_NAME_PMINUW: LANES(2u, 0, x < y ? x : y);
        case CDISASM_X86_NAME_PMAXUW: LANES(2u, 0, x > y ? x : y);
        case CDISASM_X86_NAME_PMINSW: LANES(2u, 1, x < y ? x : y);
        case CDISASM_X86_NAME_PMAXSW: LANES(2u, 1, x > y ? x : y);
        case CDISASM_X86_NAME_PMINSD: LANES(4u, 1, x < y ? x : y);
        case CDISASM_X86_NAME_PMAXSD: LANES(4u, 1, x > y ? x : y);
        case CDISASM_X86_NAME_PMINUD: LANES(4u, 1, (uint32_t)x < (uint32_t)y ? x : y);
        case CDISASM_X86_NAME_PMAXUD: LANES(4u, 1, (uint32_t)x > (uint32_t)y ? x : y);
        case CDISASM_X86_NAME_PSIGNB: LANES(1u, 1, y < 0 ? -x : y ? x : 0);
        case CDISASM_X86_NAME_PSIGNW: LANES(2u, 1, y < 0 ? -x : y ? x : 0);
        case CDISASM_X86_NAME_PSIGND: LANES(4u, 1, y < 0 ? -x : y ? x : 0);
        case CDISASM_X86_NAME_PABSB: LANES(1u, 1, (y < 0 ? -y : y) + 0 * x);
        case CDISASM_X86_NAME_PABSW: LANES(2u, 1, (y < 0 ? -y : y) + 0 * x);
        case CDISASM_X86_NAME_PABSD: LANES(4u, 1, (y < 0 ? -y : y) + 0 * x);
#undef LANES
        case CDISASM_X86_NAME_PSHUFB:
            for (i = 0; i < n; ++i) r[i] = b[i] & 0x80u ? 0u : a[b[i] & (n - 1u)];
            return 1;
        case CDISASM_X86_NAME_PACKSSWB:
        case CDISASM_X86_NAME_PACKUSWB:
            for (i = 0; i < n; ++i) {
                const int64_t v = sse_get(i < n / 2u ? a : b, i % (n / 2u), 2u, 1);
                r[i] = (uint8_t)(name == CDISASM_X86_NAME_PACKSSWB ? sse_clamp(v, -128, 127) : sse_clamp(v, 0, 255));
            }
            return 1;
        case CDISASM_X86_NAME_PACKSSDW:
        case CDISASM_X86_NAME_PACKUSDW:
            for (i = 0; i < n / 2u; ++i) {
                const int64_t v = sse_get(i < n / 4u ? a : b, i % (n / 4u), 4u, 1);
                sse_put(r, i, 2u, name == CDISASM_X86_NAME_PACKSSDW ? sse_clamp(v, -32768, 32767) : sse_clamp(v, 0, 65535));
            }
            return 1;
        case CDISASM_X86_NAME_PUNPCKLBW:
        case CDISASM_X86_NAME_PUNPCKHBW:
        case CDISASM_X86_NAME_PUNPCKHWD:
        case CDISASM_X86_NAME_PUNPCKLWD: {
            const unsigned from = name == CDISASM_X86_NAME_PUNPCKHBW || name == CDISASM_X86_NAME_PUNPCKHWD ? n / 2u : 0u;
            width = name == CDISASM_X86_NAME_PUNPCKLBW || name == CDISASM_X86_NAME_PUNPCKHBW ? 1u : 2u;
            for (i = 0; i < n / 2u; i += width) {
                memcpy(r + i * 2u, a + from + i, width);
                memcpy(r + i * 2u + width, b + from + i, width);
            }
            return 1;
        }
        case CDISASM_X86_NAME_PMADDWD:
            for (i = 0; i < n / 4u; ++i)
                sse_put(r, i, 4u, (int64_t)sse_get(a, i * 2u, 2u, 1) * sse_get(b, i * 2u, 2u, 1) + (int64_t)sse_get(a, i * 2u + 1u, 2u, 1) * sse_get(b, i * 2u + 1u, 2u, 1));
            return 1;
        case CDISASM_X86_NAME_PMADDUBSW:
            for (i = 0; i < n / 2u; ++i)
                sse_put(r, i, 2u, sse_clamp((int64_t)a[i * 2u] * (int8_t)b[i * 2u] + (int64_t)a[i * 2u + 1u] * (int8_t)b[i * 2u + 1u], -32768, 32767));
            return 1;
        case CDISASM_X86_NAME_PMULUDQ:
        case CDISASM_X86_NAME_PMULDQ:
            for (i = 0; i < n / 8u; ++i) {
                const int32_t x = sse_get(a, i * 2u, 4u, 1), y = sse_get(b, i * 2u, 4u, 1);
                const uint64_t v = name == CDISASM_X86_NAME_PMULDQ ? (uint64_t)((int64_t)x * y) : (uint64_t)(uint32_t)x * (uint32_t)y;
                memcpy(r + i * 8u, &v, 8u);
            }
            return 1;
        case CDISASM_X86_NAME_PSADBW:
            memset(r, 0, n);
            for (i = 0; i < n; i += 8u) {
                unsigned j, sum = 0;
                for (j = i; j < i + 8u; ++j) sum += a[j] > b[j] ? (unsigned)(a[j] - b[j]) : (unsigned)(b[j] - a[j]);
                sse_put(r, i / 2u, 2u, sum);
            }
            return 1;
        case CDISASM_X86_NAME_PHADDW:
        case CDISASM_X86_NAME_PHADDSW:
        case CDISASM_X86_NAME_PHSUBW:
        case CDISASM_X86_NAME_PHSUBSW:
        case CDISASM_X86_NAME_PHADDD:
        case CDISASM_X86_NAME_PHSUBD: {
            const int add = name == CDISASM_X86_NAME_PHADDW || name == CDISASM_X86_NAME_PHADDSW || name == CDISASM_X86_NAME_PHADDD;
            width = name == CDISASM_X86_NAME_PHADDD || name == CDISASM_X86_NAME_PHSUBD ? 4u : 2u;
            for (i = 0; i < n / width; ++i) {
                const uint8_t *from = i < n / width / 2u ? a : b;
                const unsigned at = (i % (n / width / 2u)) * 2u;
                const int64_t x = sse_get(from, at, width, 1), y = sse_get(from, at + 1u, width, 1);
                int64_t v = add ? x + y : x - y;
                if (name == CDISASM_X86_NAME_PHADDSW || name == CDISASM_X86_NAME_PHSUBSW) v = sse_clamp(v, -32768, 32767);
                sse_put(r, i, width, v);
            }
            return 1;
        }
        default: return 0;
    }
}

/* The bitwise moves share this decoder with the less common SSE operations. */
static int sse_float_move(unsigned name, const uint8_t *a, const uint8_t *b, uint8_t *r)
{
    switch (name) {
        case CDISASM_X86_NAME_UNPCKLPS: memcpy(r, a, 4u); memcpy(r + 4, b, 4u); memcpy(r + 8, a + 4, 4u); memcpy(r + 12, b + 4, 4u); return 1;
        case CDISASM_X86_NAME_UNPCKHPS: memcpy(r, a + 8, 4u); memcpy(r + 4, b + 8, 4u); memcpy(r + 8, a + 12, 4u); memcpy(r + 12, b + 12, 4u); return 1;
        case CDISASM_X86_NAME_UNPCKLPD: memcpy(r, a, 8u); memcpy(r + 8, b, 8u); return 1;
        case CDISASM_X86_NAME_UNPCKHPD: memcpy(r, a + 8, 8u); memcpy(r + 8, b + 8, 8u); return 1;
        case CDISASM_X86_NAME_MOVSHDUP: for (unsigned i = 0; i < 4u; ++i) memcpy(r + i * 4u, b + (i | 1u) * 4u, 4u); return 1;
        case CDISASM_X86_NAME_MOVSLDUP: for (unsigned i = 0; i < 4u; ++i) memcpy(r + i * 4u, b + (i & 2u) * 4u, 4u); return 1;
        default: return 0;
    }
}

enum { SSE_FP_ARITHMETIC, SSE_FP_APPROX, SSE_FP_ROUND, SSE_FP_HORIZONTAL, SSE_FP_COMPARE };

static xxemul_status sse_float_instruction(xxemul *e, const cdisasm_x86_instruction *insn, uint64_t next_ip, int *handled)
{
    const cdisasm_x86_operand *dest = &insn->opcode[0], *src;
    unsigned form, operation = 0u, width = 4u, scalar = 0u, merge = 0u, immediate = 0u;
    xxemul_status status;
    uint8_t a[16], b[16], r[16];
    *handled = 0;
    if (dest->type != CDISASM_OPERAND_REGISTER || dest->reg < CDISASM_X86_REG_XMM0 || dest->reg > CDISASM_X86_REG_XMM15)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;

    switch (insn->name_id) {
        case CDISASM_X86_NAME_VCMPPD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_VCMPPS: form = SSE_FP_COMPARE; merge = immediate = 1u; break;
        case CDISASM_X86_NAME_VCMPSD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_VCMPSS: form = SSE_FP_COMPARE; merge = scalar = immediate = 1u; break;
        case CDISASM_X86_NAME_VSQRTSD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_VSQRTSS: merge = 1u; scalar = 1u; form = SSE_FP_ARITHMETIC; operation = SSE_SQRT; break;
        case CDISASM_X86_NAME_SQRTSD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_SQRTSS: scalar = 1u; form = SSE_FP_ARITHMETIC; operation = SSE_SQRT; break;
        case CDISASM_X86_NAME_SQRTPD: case CDISASM_X86_NAME_VSQRTPD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_SQRTPS: case CDISASM_X86_NAME_VSQRTPS: form = SSE_FP_ARITHMETIC; operation = SSE_SQRT; break;
#define SSE_VEX_ARITH(ps, pd, op) \
        case CDISASM_X86_NAME_##pd: width = 8u; /* fall through */ \
        case CDISASM_X86_NAME_##ps: form = SSE_FP_ARITHMETIC; operation = XXEMUL_PACKED128_SCALAR_##op; merge = 1u; break
        SSE_VEX_ARITH(VADDPS, VADDPD, ADD);
        SSE_VEX_ARITH(VSUBPS, VSUBPD, SUB);
        SSE_VEX_ARITH(VMULPS, VMULPD, MUL);
        SSE_VEX_ARITH(VDIVPS, VDIVPD, DIV);
        SSE_VEX_ARITH(VMINPS, VMINPD, MIN);
        SSE_VEX_ARITH(VMAXPS, VMAXPD, MAX);
#undef SSE_VEX_ARITH
        case CDISASM_X86_NAME_VRCPSS: case CDISASM_X86_NAME_VRSQRTSS: merge = 1u; /* fall through */
        case CDISASM_X86_NAME_RCPSS: case CDISASM_X86_NAME_RSQRTSS: scalar = 1u; /* fall through */
        case CDISASM_X86_NAME_RCPPS: case CDISASM_X86_NAME_RSQRTPS: case CDISASM_X86_NAME_VRCPPS: case CDISASM_X86_NAME_VRSQRTPS:
            form = SSE_FP_APPROX;
            operation = insn->name_id == CDISASM_X86_NAME_RSQRTSS || insn->name_id == CDISASM_X86_NAME_RSQRTPS ||
                        insn->name_id == CDISASM_X86_NAME_VRSQRTSS || insn->name_id == CDISASM_X86_NAME_VRSQRTPS;
            break;
        case CDISASM_X86_NAME_VROUNDSD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_VROUNDSS: merge = 1u; scalar = immediate = 1u; form = SSE_FP_ROUND; break;
        case CDISASM_X86_NAME_ROUNDSD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_ROUNDSS: scalar = immediate = 1u; form = SSE_FP_ROUND; break;
        case CDISASM_X86_NAME_ROUNDPD: case CDISASM_X86_NAME_VROUNDPD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_ROUNDPS: case CDISASM_X86_NAME_VROUNDPS: immediate = 1u; form = SSE_FP_ROUND; break;
#define SSE_HORIZONTAL_CASE(ps, pd, vps, vpd, op) \
        case CDISASM_X86_NAME_##vpd: width = 8u; /* fall through */ \
        case CDISASM_X86_NAME_##vps: merge = 1u; operation = op; form = SSE_FP_HORIZONTAL; break; \
        case CDISASM_X86_NAME_##pd: width = 8u; /* fall through */ \
        case CDISASM_X86_NAME_##ps: operation = op; form = SSE_FP_HORIZONTAL; break
        SSE_HORIZONTAL_CASE(ADDSUBPS, ADDSUBPD, VADDSUBPS, VADDSUBPD, SSE_ADDSUB);
        SSE_HORIZONTAL_CASE(HADDPS, HADDPD, VHADDPS, VHADDPD, SSE_HADD);
        SSE_HORIZONTAL_CASE(HSUBPS, HSUBPD, VHSUBPS, VHSUBPD, SSE_HSUB);
#undef SSE_HORIZONTAL_CASE
        case CDISASM_X86_NAME_VDPPD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_VDPPS: merge = 1u; operation = SSE_DOT; immediate = 1u; form = SSE_FP_HORIZONTAL; break;
        case CDISASM_X86_NAME_DPPD: width = 8u; /* fall through */
        case CDISASM_X86_NAME_DPPS: operation = SSE_DOT; immediate = 1u; form = SSE_FP_HORIZONTAL; break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    *handled = 1;
    if (insn->operand_count != 2u + merge + immediate) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    src = &insn->opcode[1u + merge];
    unsigned imm = 0u;
    if (immediate) {
        const cdisasm_x86_operand *op = src + 1;
        if (op->type != CDISASM_OPERAND_IMMEDIATE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        imm = (unsigned)op->imm & 255u;
    }
    uint8_t *const xmm = e->x86.xmm[dest->reg - CDISASM_X86_REG_XMM0];
    if (merge) {
        status = xxemul_x86_read_xmm_operand(e, insn, &insn->opcode[1], next_ip, a);
        if (status != XXEMUL_STATUS_OK) return status;
    } else memcpy(a, xmm, sizeof(a));
    if (scalar) {
        uint64_t bits;
        status = xxemul_x86_read_xmm_scalar(e, insn, src, next_ip, width, &bits);
        if (status == XXEMUL_STATUS_OK) sse_write(b, width, bits);
    } else status = xxemul_x86_read_xmm_operand(e, insn, src, next_ip, b);
    if (status != XXEMUL_STATUS_OK) return status;

    const unsigned lanes = scalar ? 1u : 16u / width;
    memcpy(r, a, sizeof(r));
    switch (form) {
        case SSE_FP_ARITHMETIC: status = xxemul_x86_sse_arithmetic(e, operation, width, lanes, r, b); break;
        case SSE_FP_COMPARE: status = xxemul_x86_xmm_compare(e, r, b, width, lanes, imm & 31u); break;
        case SSE_FP_HORIZONTAL: status = sse_horizontal(e, operation, width, imm, a, b, r); break;
        case SSE_FP_ROUND: {
            unsigned flags = 0u;
            for (unsigned i = 0u; i < lanes; ++i)
                sse_write(r + i * width, width, sse_round_integral(e->x86_mxcsr, sse_read(b + i * width, width), width, imm, &flags));
            status = xxemul_x86_sse_complete(e, flags);
            break;
        }
        default:
            for (unsigned i = 0u; i < lanes; ++i)
                sse_write(r + i * width, width, sse_approximate((uint32_t)sse_read(b + i * width, width), (int)operation));
            break;
    }
    if (status == XXEMUL_STATUS_OK) memcpy(xmm, r, 16u);
    return status;
}

static xxemul_status xxemul_x86_sse_more(xxemul *e, const cdisasm_x86_instruction *insn, uint64_t next_ip)
{
    const cdisasm_x86_operand *dest = &insn->opcode[0], *src = &insn->opcode[1], *third = &insn->opcode[2];
    const unsigned name = insn->name_id;
    uint8_t a[16], b[16], r[16];
    uint64_t value = 0, imm = 0;
    uint8_t *x = NULL;
    unsigned mm = 8u, i, width;
    xxemul_status status;
    if (insn->operand_count < 2u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (dest->type == CDISASM_OPERAND_REGISTER && dest->reg >= CDISASM_X86_REG_XMM0 && dest->reg <= CDISASM_X86_REG_XMM15) x = e->x86.xmm[dest->reg - CDISASM_X86_REG_XMM0];
    else if (xxemul_mmx_register(dest)) mm = dest->reg - CDISASM_X86_REG_MM0;
    if (insn->operand_count > 2u && third->type == CDISASM_OPERAND_IMMEDIATE) imm = third->imm & 255u;

    /* From a register to memory or a general register. */
    switch (name) {
        case CDISASM_X86_NAME_MOVNTPS:
        case CDISASM_X86_NAME_MOVNTPD:
        case CDISASM_X86_NAME_MOVNTDQ:
            status = xxemul_x86_read_xmm_operand(e, insn, src, next_ip, a);
            return status == XXEMUL_STATUS_OK ? xxemul_x86_write_xmm_operand(e, insn, dest, next_ip, a) : status;
        case CDISASM_X86_NAME_MOVNTQ:
            if (!xxemul_mmx_register(src)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_write_operand(e, insn, dest, next_ip, xxemul_mmx_bits(e, src->reg - CDISASM_X86_REG_MM0));
            if (status == XXEMUL_STATUS_OK) xxemul_mmx_enter(e);
            return status;
        case CDISASM_X86_NAME_PMOVMSKB:
            if (!xxemul_mmx_register(src)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            value = xxemul_mmx_bits(e, src->reg - CDISASM_X86_REG_MM0);
            for (i = 0; i < 8u; ++i) imm |= (value >> (i * 8u + 7u) & 1u) << i;
            xxemul_mmx_enter(e);
            return xxemul_x86_write_operand(e, insn, dest, next_ip, imm);
        case CDISASM_X86_NAME_PEXTRW:
        case CDISASM_X86_NAME_PEXTRB:
        case CDISASM_X86_NAME_PEXTRD:
        case CDISASM_X86_NAME_PEXTRQ:
        case CDISASM_X86_NAME_EXTRACTPS:
            memset(a, 0, sizeof(a));
            if (xxemul_mmx_register(src)) {
                value = xxemul_mmx_bits(e, src->reg - CDISASM_X86_REG_MM0);
                memcpy(a, &value, 8u);
                imm &= 3u;
                xxemul_mmx_enter(e);
            } else {
                status = xxemul_x86_read_xmm_operand(e, insn, src, next_ip, a);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            width = name == CDISASM_X86_NAME_PEXTRW ? 2u : name == CDISASM_X86_NAME_PEXTRB ? 1u : name == CDISASM_X86_NAME_PEXTRQ ? 8u : 4u;
            value = 0;
            memcpy(&value, a + ((unsigned)imm & (16u / width - 1u)) * width, width);
            return xxemul_x86_write_operand(e, insn, dest, next_ip, value);
        case CDISASM_X86_NAME_MASKMOVDQU: { /* the marked bytes to DS:rDI */
            uint64_t address = e->x86.gpr[XXEMUL_X86_RDI];
            if (e->mode != XXEMUL_MODE_X86_64) {
                if (e->mode != XXEMUL_MODE_X86_32) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                address &= UINT32_MAX;
            }
            status = xxemul_x86_read_xmm_operand(e, insn, dest, next_ip, a);
            if (status == XXEMUL_STATUS_OK) status = xxemul_x86_read_xmm_operand(e, insn, src, next_ip, b);
            for (i = 0; status == XXEMUL_STATUS_OK && i < 16u; ++i)
                if (b[i] & 0x80u) status = xxemul_x86_guest_memory(e, address + i, a + i, 1u, 1);
            return status;
        }
        case CDISASM_X86_NAME_MOVQ2DQ:
            if (x == NULL || !xxemul_mmx_register(src)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            value = xxemul_mmx_bits(e, src->reg - CDISASM_X86_REG_MM0);
            memset(x, 0, 16u);
            memcpy(x, &value, 8u);
            xxemul_mmx_enter(e);
            return XXEMUL_STATUS_OK;
        default: break;
    }
    if (x == NULL && mm == 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;

    if (x != NULL) {
        int handled;
        status = sse_float_instruction(e, insn, next_ip, &handled);
        if (handled) return status;
    }

    /* One value into a register. */
    switch (name) {
        case CDISASM_X86_NAME_PINSRW:
        case CDISASM_X86_NAME_PINSRB:
        case CDISASM_X86_NAME_PINSRD:
        case CDISASM_X86_NAME_PINSRQ:
            width = name == CDISASM_X86_NAME_PINSRW ? 2u : name == CDISASM_X86_NAME_PINSRB ? 1u : name == CDISASM_X86_NAME_PINSRQ ? 8u : 4u;
            status = xxemul_x86_read_operand(e, insn, src, next_ip, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            if (x != NULL) memcpy(x + ((unsigned)imm & (16u / width - 1u)) * width, &value, width);
            else {
                uint64_t old = xxemul_mmx_bits(e, mm);
                memcpy((uint8_t *)&old + (imm & 3u) * 2u, &value, 2u);
                xxemul_mmx_write(e, mm, old);
            }
            return XXEMUL_STATUS_OK;
        case CDISASM_X86_NAME_PMOVSXBW: case CDISASM_X86_NAME_PMOVSXBD: case CDISASM_X86_NAME_PMOVSXBQ:
        case CDISASM_X86_NAME_PMOVSXWD: case CDISASM_X86_NAME_PMOVSXWQ: case CDISASM_X86_NAME_PMOVSXDQ:
        case CDISASM_X86_NAME_PMOVZXBW: case CDISASM_X86_NAME_PMOVZXBD: case CDISASM_X86_NAME_PMOVZXBQ:
        case CDISASM_X86_NAME_PMOVZXWD: case CDISASM_X86_NAME_PMOVZXWQ: case CDISASM_X86_NAME_PMOVZXDQ: {
            const unsigned operation = (unsigned)xxemul_x86_xmm_widen_operation(name);
            const unsigned bytes = xxemul_x86_xmm_widen_bytes[operation];
            if (x == NULL) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (src->type == CDISASM_OPERAND_REGISTER) memcpy(b, e->x86.xmm[(src->reg - CDISASM_X86_REG_XMM0) & 15u], bytes);
            else {
                status = xxemul_x86_effective_address(e, insn, src, next_ip, &value);
                if (status == XXEMUL_STATUS_OK) status = xxemul_x86_guest_memory(e, value, b, bytes, 0);
                if (status != XXEMUL_STATUS_OK) return status;
            }
#if XXEMUL_LITTLE_ENDIAN_HOST
            xxemul_x86_xmm_widen(x, b, operation);
#else
            const int is_signed = name == CDISASM_X86_NAME_PMOVSXBW || name == CDISASM_X86_NAME_PMOVSXBD || name == CDISASM_X86_NAME_PMOVSXBQ ||
                                  name == CDISASM_X86_NAME_PMOVSXWD || name == CDISASM_X86_NAME_PMOVSXWQ || name == CDISASM_X86_NAME_PMOVSXDQ;
            const unsigned from = name == CDISASM_X86_NAME_PMOVSXDQ || name == CDISASM_X86_NAME_PMOVZXDQ ? 4u :
                                  name == CDISASM_X86_NAME_PMOVSXWD || name == CDISASM_X86_NAME_PMOVSXWQ || name == CDISASM_X86_NAME_PMOVZXWD || name == CDISASM_X86_NAME_PMOVZXWQ ? 2u : 1u;
            const unsigned to = name == CDISASM_X86_NAME_PMOVSXBW || name == CDISASM_X86_NAME_PMOVZXBW ? 2u :
                                name == CDISASM_X86_NAME_PMOVSXBD || name == CDISASM_X86_NAME_PMOVZXBD || name == CDISASM_X86_NAME_PMOVSXWD || name == CDISASM_X86_NAME_PMOVZXWD ? 4u : 8u;
            for (i = 0; i < 16u / to; ++i) {
                const int64_t v = from == 4u && !is_signed ? (int64_t)(uint32_t)sse_get(b, i, 4u, 1) : sse_get(b, i, from, is_signed);
                memcpy(r + i * to, &v, to);
            }
            memcpy(x, r, 16u);
#endif
            return XXEMUL_STATUS_OK;
        }
        case CDISASM_X86_NAME_LDDQU:
        case CDISASM_X86_NAME_MOVNTDQA:
            return x == NULL ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : xxemul_x86_read_xmm_operand(e, insn, src, next_ip, x);
        default: break;
    }

    /* Two whole registers, or a register and memory. */
    if (x != NULL) {
        memcpy(a, x, 16u);
        status = xxemul_x86_read_xmm_operand(e, insn, src, next_ip, b);
        width = 16u;
    } else {
        value = xxemul_mmx_bits(e, mm);
        memcpy(a, &value, 8u);
        if (xxemul_mmx_register(src)) {
            value = xxemul_mmx_bits(e, src->reg - CDISASM_X86_REG_MM0);
            status = XXEMUL_STATUS_OK;
        } else if (src->type == CDISASM_OPERAND_MEMORY) { /* PUNPCKL reads four bytes, the others eight */
            value = 0;
            status = xxemul_x86_read_operand(e, insn, src, next_ip, &value);
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        memcpy(b, &value, 8u);
        width = 8u;
    }
    if (status != XXEMUL_STATUS_OK) return status;
    if (!sse_packed(name, a, b, width, r) && (width == 8u || !sse_float_move(name, a, b, r))) {
        switch (name) {
            case CDISASM_X86_NAME_PALIGNR:
                for (i = 0; i < width; ++i) {
                    const unsigned at = (unsigned)imm + i;
                    r[i] = at < width ? b[at] : at < width * 2u ? a[at - width] : 0u;
                }
                break;
            case CDISASM_X86_NAME_PSHUFW:
                if (width != 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                for (i = 0; i < 4u; ++i) memcpy(r + i * 2u, b + (imm >> (i * 2u) & 3u) * 2u, 2u);
                break;
            case CDISASM_X86_NAME_PBLENDW:
                for (i = 0; i < 8u; ++i) memcpy(r + i * 2u, (imm >> i & 1u ? b : a) + i * 2u, 2u);
                break;
            case CDISASM_X86_NAME_BLENDPS:
                for (i = 0; i < 4u; ++i) memcpy(r + i * 4u, (imm >> i & 1u ? b : a) + i * 4u, 4u);
                break;
            case CDISASM_X86_NAME_BLENDPD:
                for (i = 0; i < 2u; ++i) memcpy(r + i * 8u, (imm >> i & 1u ? b : a) + i * 8u, 8u);
                break;
            case CDISASM_X86_NAME_PBLENDVB: /* the mask is XMM0 */
                memcpy(r, a, sizeof(r));
                xxemul_x86_xmm_blend_bytes(r, b, e->x86.xmm[0]);
                break;
            case CDISASM_X86_NAME_BLENDVPS:
                for (i = 0; i < 16u; ++i) r[i] = e->x86.xmm[0][i | 3u] & 0x80u ? b[i] : a[i];
                break;
            case CDISASM_X86_NAME_BLENDVPD:
                for (i = 0; i < 16u; ++i) r[i] = e->x86.xmm[0][i | 7u] & 0x80u ? b[i] : a[i];
                break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    if (x != NULL) memcpy(x, r, 16u);
    else {
        memcpy(&value, r, 8u);
        xxemul_mmx_write(e, mm, value);
    }
    return XXEMUL_STATUS_OK;
}
