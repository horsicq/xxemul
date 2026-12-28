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

static double sse_square_root(double value)
{
    if (value < 0.0) { /* the invalid operation gives the negative quiet NaN */
        const uint64_t bits = UINT64_C(0xfff8000000000000);
        memcpy(&value, &bits, 8u);
        return value;
    }
    return sqrt(value);
}

static void xxemul_x86_sse_sqrt(uint8_t *xmm, uint64_t bits, size_t width)
{
    if (width == 8u) {
        double value;
        memcpy(&value, &bits, sizeof(value));
        value = sse_square_root(value);
        memcpy(xmm, &value, sizeof(value));
    } else {
        float value;
        memcpy(&value, &bits, sizeof(value));
        value = (float)sse_square_root(value);
        memcpy(xmm, &value, sizeof(value));
    }
}

/* mode: 0 nearest even, 1 down, 2 up, 3 to zero. The host rounds to nearest. */
static double sse_round(double value, unsigned mode)
{
    double r = mode == 1u ? floor(value) : mode == 2u ? ceil(value) : mode == 3u ? trunc(value) : nearbyint(value);
    return r == 0.0 ? copysign(0.0, value) : r;
}

static int sse_float(unsigned name, const uint8_t *a, const uint8_t *b, uint8_t *r)
{
    unsigned i;
    float x[4], y[4], f[4];
    double dx[2], dy[2], d[2];
    memcpy(x, a, 16u); memcpy(y, b, 16u); memcpy(f, a, 16u);
    memcpy(dx, a, 16u); memcpy(dy, b, 16u); memcpy(d, a, 16u);
    switch (name) {
        case CDISASM_X86_NAME_UNPCKLPS: memcpy(r, a, 4u); memcpy(r + 4, b, 4u); memcpy(r + 8, a + 4, 4u); memcpy(r + 12, b + 4, 4u); return 1;
        case CDISASM_X86_NAME_UNPCKHPS: memcpy(r, a + 8, 4u); memcpy(r + 4, b + 8, 4u); memcpy(r + 8, a + 12, 4u); memcpy(r + 12, b + 12, 4u); return 1;
        case CDISASM_X86_NAME_UNPCKLPD: memcpy(r, a, 8u); memcpy(r + 8, b, 8u); return 1;
        case CDISASM_X86_NAME_UNPCKHPD: memcpy(r, a + 8, 8u); memcpy(r + 8, b + 8, 8u); return 1;
        case CDISASM_X86_NAME_MOVSHDUP: for (i = 0; i < 4u; ++i) memcpy(r + i * 4u, b + (i | 1u) * 4u, 4u); return 1;
        case CDISASM_X86_NAME_MOVSLDUP: for (i = 0; i < 4u; ++i) memcpy(r + i * 4u, b + (i & 2u) * 4u, 4u); return 1;
        case CDISASM_X86_NAME_HADDPS: f[0] = x[0] + x[1]; f[1] = x[2] + x[3]; f[2] = y[0] + y[1]; f[3] = y[2] + y[3]; break;
        case CDISASM_X86_NAME_HSUBPS: f[0] = x[0] - x[1]; f[1] = x[2] - x[3]; f[2] = y[0] - y[1]; f[3] = y[2] - y[3]; break;
        case CDISASM_X86_NAME_ADDSUBPS: for (i = 0; i < 4u; ++i) f[i] = i & 1u ? x[i] + y[i] : x[i] - y[i]; break;
        case CDISASM_X86_NAME_SQRTPS: for (i = 0; i < 4u; ++i) f[i] = (float)sse_square_root(y[i]); break;
        case CDISASM_X86_NAME_RCPPS: for (i = 0; i < 4u; ++i) f[i] = 1.0f / y[i]; break; /* the processor gives 12 bits only */
        case CDISASM_X86_NAME_RSQRTPS: for (i = 0; i < 4u; ++i) f[i] = (float)(1.0 / sse_square_root(y[i])); break;
        case CDISASM_X86_NAME_HADDPD: d[0] = dx[0] + dx[1]; d[1] = dy[0] + dy[1]; memcpy(r, d, 16u); return 1;
        case CDISASM_X86_NAME_HSUBPD: d[0] = dx[0] - dx[1]; d[1] = dy[0] - dy[1]; memcpy(r, d, 16u); return 1;
        case CDISASM_X86_NAME_ADDSUBPD: d[0] = dx[0] - dy[0]; d[1] = dx[1] + dy[1]; memcpy(r, d, 16u); return 1;
        case CDISASM_X86_NAME_SQRTPD: d[0] = sse_square_root(dy[0]); d[1] = sse_square_root(dy[1]); memcpy(r, d, 16u); return 1;
        default: return 0;
    }
    memcpy(r, f, 16u);
    return 1;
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

    /* One value into a register. */
    switch (name) {
        case CDISASM_X86_NAME_SQRTSD:
        case CDISASM_X86_NAME_SQRTSS:
        case CDISASM_X86_NAME_RCPSS:
        case CDISASM_X86_NAME_RSQRTSS:
        case CDISASM_X86_NAME_ROUNDSD:
        case CDISASM_X86_NAME_ROUNDSS: {
            const unsigned mode = imm & 4u ? e->x86_mxcsr >> 13 & 3u : (unsigned)imm & 3u;
            width = name == CDISASM_X86_NAME_SQRTSD || name == CDISASM_X86_NAME_ROUNDSD ? 8u : 4u;
            if (x == NULL) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = xxemul_x86_read_xmm_scalar(e, insn, src, next_ip, width, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            if (name == CDISASM_X86_NAME_SQRTSD || name == CDISASM_X86_NAME_SQRTSS) {
                xxemul_x86_sse_sqrt(x, value, width);
            } else if (width == 8u) {
                double d;
                memcpy(&d, &value, 8u);
                d = sse_round(d, mode);
                memcpy(x, &d, 8u);
            } else {
                float f;
                memcpy(&f, &value, 4u);
                f = name == CDISASM_X86_NAME_RCPSS ? 1.0f / f :
                    name == CDISASM_X86_NAME_RSQRTSS ? (float)(1.0 / sse_square_root(f)) : (float)sse_round(f, mode);
                memcpy(x, &f, 4u);
            }
            return XXEMUL_STATUS_OK;
        }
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
    if (!sse_packed(name, a, b, width, r) && (width == 8u || !sse_float(name, a, b, r))) {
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
            case CDISASM_X86_NAME_ROUNDPS:
            case CDISASM_X86_NAME_ROUNDPD: {
                const unsigned mode = imm & 4u ? e->x86_mxcsr >> 13 & 3u : (unsigned)imm & 3u;
                for (i = 0; i < 4u && name == CDISASM_X86_NAME_ROUNDPS; ++i) {
                    float f;
                    memcpy(&f, b + i * 4u, 4u);
                    f = (float)sse_round(f, mode);
                    memcpy(r + i * 4u, &f, 4u);
                }
                for (i = 0; i < 2u && name == CDISASM_X86_NAME_ROUNDPD; ++i) {
                    double d;
                    memcpy(&d, b + i * 8u, 8u);
                    d = sse_round(d, mode);
                    memcpy(r + i * 8u, &d, 8u);
                }
                break;
            }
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
