/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Classic integer instructions in Linux. Stop before any instruction that
 * needs the general executor or has a potentially faulting memory access. */
#if XXEMUL_ENABLE_ELF
#include "xxemul_ppc_riscv_memory.inc"

static inline uint64_t ppc_fast_width(uint64_t value, int wide)
{
    return wide ? value : (uint32_t)value;
}

static inline uint64_t ppc_fast_sext(uint64_t value, unsigned bits)
{
    const uint64_t sign = UINT64_C(1) << (bits - 1u);
    return ((value & (sign * 2u - 1u)) ^ sign) - sign;
}

/* BO patterns shared by the generic classic PPC32 and PPC64 profiles. */
static inline int ppc_fast_bo(unsigned bo)
{
    return (UINT32_C(0x00155f5f) >> bo) & 1u;
}

uint64_t xxemul_ppc_run_fast(xxemul *e, uint64_t limit)
{
    xxemul_linux_integer_view view;
    xxemul_ppc_state *const r = &e->ppc;
    const int wide = e->decode_mode == 64, little = ppc_little(e);
    const int wide_registers = e->cpu_id == CDISASM_PPC_CPU_PPC64;
    xxemul_linux_integer_code code = {1u, NULL};
    uint64_t pc = r->pc, done = 0;

    if ((!wide_registers && e->cpu_id != CDISASM_PPC_CPU_PPC32) ||
        (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) ||
        !limit || !xxemul_linux_integer_begin(e, &view))
        return 0;
    while (done < limit) {
        const uint8_t *p;
        uint32_t word;
        unsigned op, rt, ra, rb, xo, dest;
        int record = 0;
        uint64_t a, b, s, imm, value, next, address;
        ppc_access access;

        if (pc & 3u) break;
        p = xxemul_linux_integer_fetch(e, &view, &code, pc, 4u);
        if (!p) break;
        word = xxemul_integer_word(p, little);
        op = word >> 26;
        rt = (word >> 21) & 31u;
        ra = (word >> 16) & 31u;
        rb = (word >> 11) & 31u;
        dest = rt;
        next = ppc_fast_width(pc + 4u, wide);
        imm = ppc_fast_sext(word, 16u);
        a = r->gpr[ra];
        s = r->gpr[rt];

        switch (op) {
            case 7: value = a * imm; break;
            case 8: value = ppc_sum(e, ~a, imm, 1, 1, 0); break;
            case 12:
            case 13:
                value = ppc_sum(e, a, imm, 0, 1, 0);
                record = op == 13;
                break;
            case 14: value = (ra ? a : 0) + imm; break;
            case 15: value = (ra ? a : 0) + (imm << 16); break;
            case 10:
            case 11:
                if ((rt & 2u) || ((rt & 1u) && (!wide || !wide_registers))) goto stop;
                compare(r, rt >> 2, a, op == 11 ? imm : word & 0xffffu, rt & 1u, op == 11);
                goto complete;
            case 16:
            case 18:
            case 19: {
                uint64_t target;
                if (op == 19) {
                    xo = (word >> 1) & 1023u;
                    if ((xo != 16u && xo != 528u) || rb || (xo == 528u && !(rt & 4u))) goto stop;
                    target = (xo == 16u ? r->lr : r->ctr) & ~UINT64_C(3);
                } else {
                    const uint64_t displacement = op == 16 ? ppc_fast_sext(word & 0xfffcu, 16u) : ppc_fast_sext(word & 0x03fffffcu, 26u);
                    target = (word & 2u ? 0u : pc) + displacement;
                }
                if (op != 18 && !ppc_fast_bo(rt)) goto stop;
                if (word & 1u) r->lr = next;
                if (op == 18) next = ppc_fast_width(target, wide);
                else {
                    int ctr_ok = 1;
                    if (!(rt & 4u)) {
                        r->ctr = ppc_fast_width(r->ctr - 1u, wide_registers);
                        ctr_ok = (ppc_fast_width(r->ctr, wide) != 0) != ((rt & 2u) != 0);
                    }
                    if (ctr_ok && ((rt & 16u) || ppc_bit(e, ra) == ((rt >> 3) & 1u)))
                        next = ppc_fast_width(target, wide);
                }
                goto complete;
            }
            case 20:
            case 21:
            case 23: {
                const unsigned shift = op == 23 ? (unsigned)r->gpr[rb] & 31u : rb;
                const uint64_t mask = ppc_mask((word >> 6 & 31u) + 32u, (word >> 1 & 31u) + 32u);
                value = ppc_turn_word(s, shift) & mask;
                if (op == 20) value |= a & ~mask;
                dest = ra;
                record = (int)(word & 1u);
                break;
            }
            case 24:
            case 25:
            case 26:
            case 27:
            case 28:
            case 29:
                imm = (uint64_t)(word & 0xffffu) << (op & 1u ? 16u : 0u);
                dest = ra;
                if (op < 26) value = s | imm;
                else if (op < 28) value = s ^ imm;
                else {
                    value = s & imm;
                    record = 1;
                }
                break;
            case 30: {
                const unsigned shift = rb | (word >> 1 & 1u) << 5, mb = (word >> 6 & 31u) | (word & 32u);
                if (!wide || !wide_registers) goto stop;
                dest = ra;
                record = (int)(word & 1u);
                switch ((word >> 2) & 7u) {
                    case 0: value = ppc_turn(s, shift) & ppc_mask(mb, 63u); break;
                    case 1: value = ppc_turn(s, shift) & ppc_mask(0u, mb); break;
                    case 2: value = ppc_turn(s, shift) & ppc_mask(mb, 63u - shift); break;
                    case 3: {
                        const uint64_t mask = ppc_mask(mb, 63u - shift);
                        value = (ppc_turn(s, shift) & mask) | (a & ~mask);
                        break;
                    }
                    case 4:
                        value = ppc_turn(s, (unsigned)r->gpr[rb] & 63u) & (word & 2u ? ppc_mask(0u, mb) : ppc_mask(mb, 63u));
                        break;
                    default: goto stop;
                }
                break;
            }
            case 32: case 33: case 34: case 35: case 36: case 37: case 38:
            case 39: case 40: case 41: case 42: case 43: case 44: case 45: {
                static const ppc_access immediate[] = {
                    {4,0,0,0,0,0}, {4,0,1,0,0,0}, {1,0,0,0,0,0}, {1,0,1,0,0,0},
                    {4,0,0,1,0,0}, {4,0,1,1,0,0}, {1,0,0,1,0,0}, {1,0,1,1,0,0},
                    {2,0,0,0,0,0}, {2,0,1,0,0,0}, {2,1,0,0,0,0}, {2,1,1,0,0,0},
                    {2,0,0,1,0,0}, {2,0,1,1,0,0}
                };
                access = immediate[op - 32u];
                address = (ra ? a : 0) + imm;
                goto transfer;
            }
            case 58:
            case 62: {
                const unsigned kind = word & 3u;
                const int sign = op == 58 && kind == 2;
                if (!wide || !wide_registers || kind == 3 || (op == 62 && kind == 2)) goto stop;
                access = (ppc_access){(uint8_t)(sign ? 4 : 8), sign != 0, kind == 1, op == 62, 0, 0};
                address = (ra ? a : 0) + (imm & ~UINT64_C(3));
                goto transfer;
            }
            case 31: {
                static const ppc_access indexed[1024] = {
                    [23] = {4,0,0,0,0,0}, [55] = {4,0,1,0,0,0}, [87] = {1,0,0,0,0,0}, [119] = {1,0,1,0,0,0},
                    [279] = {2,0,0,0,0,0}, [311] = {2,0,1,0,0,0}, [343] = {2,1,0,0,0,0}, [375] = {2,1,1,0,0,0},
                    [341] = {4,1,0,0,0,0}, [373] = {4,1,1,0,0,0}, [21] = {8,0,0,0,0,0}, [53] = {8,0,1,0,0,0},
                    [151] = {4,0,0,1,0,0}, [183] = {4,0,1,1,0,0}, [215] = {1,0,0,1,0,0}, [247] = {1,0,1,1,0,0},
                    [407] = {2,0,0,1,0,0}, [439] = {2,0,1,1,0,0}, [149] = {8,0,0,1,0,0}, [181] = {8,0,1,1,0,0},
                    [534] = {4,0,0,0,1,0}, [790] = {2,0,0,0,1,0}, [662] = {4,0,0,1,1,0}, [918] = {2,0,0,1,1,0}
                };
                xo = (word >> 1) & 1023u;
                record = (int)(word & 1u);
                b = r->gpr[rb];
                access = indexed[xo];
                if (access.bytes) {
                    if (record || ((access.bytes == 8 || (access.bytes == 4 && access.sign)) && (!wide || !wide_registers))) goto stop;
                    address = (ra ? a : 0) + b;
                    goto transfer;
                }
                switch (xo) {
                    case 0:
                    case 32:
                        if (record || (rt & 2u) || ((rt & 1u) && (!wide || !wide_registers))) goto stop;
                        compare(r, rt >> 2, a, b, rt & 1u, xo == 0);
                        goto complete;
                    case 266: value = a + b; break;
                    case 40: value = b - a; break;
                    case 104: if (rb) goto stop; value = 0u - a; break;
                    case 10: value = ppc_sum(e, a, b, 0, 1, 0); break;
                    case 138: value = ppc_sum(e, a, b, (r->xer >> 29) & 1u, 1, 0); break;
                    case 8: value = ppc_sum(e, ~a, b, 1, 1, 0); break;
                    case 136: value = ppc_sum(e, ~a, b, (r->xer >> 29) & 1u, 1, 0); break;
                    case 235: value = (uint64_t)((int64_t)(int32_t)a * (int64_t)(int32_t)b); break;
                    case 233: if (!wide || !wide_registers) goto stop; value = a * b; break;
                    case 28: dest = ra; value = s & b; break;
                    case 60: dest = ra; value = s & ~b; break;
                    case 444: dest = ra; value = s | b; break;
                    case 412: dest = ra; value = s | ~b; break;
                    case 316: dest = ra; value = s ^ b; break;
                    case 476: dest = ra; value = ~(s & b); break;
                    case 124: dest = ra; value = ~(s | b); break;
                    case 284: dest = ra; value = ~(s ^ b); break;
                    case 24: dest = ra; value = (b & 32u) ? 0u : (uint32_t)s << (b & 31u); break;
                    case 536: dest = ra; value = (b & 32u) ? 0u : (uint32_t)s >> (b & 31u); break;
                    case 27:
                    case 539:
                        if (!wide || !wide_registers) goto stop;
                        dest = ra;
                        value = b & 64u ? 0u : xo == 27 ? s << (b & 63u) : s >> (b & 63u);
                        break;
                    case 792:
                    case 824: {
                        const unsigned n = xo == 824 ? rb : (unsigned)b & 63u;
                        const int32_t v = (int32_t)s;
                        dest = ra;
                        value = (uint64_t)(int64_t)(n > 31 ? v >> 31 : v >> n);
                        ppc_carry(e, v < 0 && n && (n > 31 || ((uint32_t)v & (UINT32_MAX >> (32u - n)))));
                        break;
                    }
                    case 954:
                    case 922:
                    case 986:
                        if (rb || (xo == 986 && (!wide || !wide_registers))) goto stop;
                        dest = ra;
                        value = ppc_fast_sext(s, xo == 954 ? 8u : xo == 922 ? 16u : 32u);
                        break;
                    case 339:
                    case 467: {
                        if (record || rb || (ra != 1 && ra != 8 && ra != 9)) goto stop;
                        if (xo == 339) value = ra == 1 ? r->xer : ra == 8 ? r->lr : r->ctr;
                        else {
                            if (ra == 1) r->xer = (uint32_t)s;
                            else if (ra == 8) r->lr = ppc_fast_width(s, wide_registers);
                            else r->ctr = ppc_fast_width(s, wide_registers);
                            goto complete;
                        }
                        break;
                    }
                    default: goto stop;
                }
                break;
            }
            default: goto stop;
        }
        r->gpr[dest] = ppc_fast_width(value, wide_registers);
        if (record) compare(r, 0, r->gpr[dest], 0, wide, 1);
        goto complete;
transfer: {
        uint8_t *data;
        const unsigned size = access.bytes;
        const int order = little ^ access.reverse;
        if (access.update && (!ra || (!access.store && ra == rt))) goto stop;
        address = ppc_fast_width(address, wide);
        if (address & (size - 1u)) goto stop;
        data = xxemul_linux_integer_data(&view, address, size, access.store);
        if (!data) goto stop;
        if (access.store) {
            xxemul_integer_store(data, size, s, order);
        } else {
            value = xxemul_integer_load(data, size, order);
            if (access.sign) value = ppc_fast_sext(value, 8u * size);
            r->gpr[rt] = ppc_fast_width(value, wide_registers);
        }
        if (access.update) r->gpr[ra] = address;
    }
complete:
        pc = next;
        ++done;
    }
stop:
    if (done) {
        r->pc = pc;
        xxemul_linux_integer_end(e);
    }
    return done;
}
#endif
