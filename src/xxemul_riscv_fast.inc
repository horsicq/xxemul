/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Linux integer instructions, including the integer instructions produced
 * by the compressed decoder shared with single stepping. */
#if XXEMUL_ENABLE_ELF
#include "xxemul_ppc_riscv_memory.inc"

static inline uint64_t rv_fast_width(uint64_t value, int wide)
{
    return wide ? value : (uint64_t)(int64_t)(int32_t)value;
}

uint64_t xxemul_riscv_run_fast(xxemul *e, uint64_t limit)
{
    xxemul_linux_integer_view view;
    xxemul_riscv_state *const r = &e->riscv;
    const int wide = e->mode == XXEMUL_MODE_RISCV64;
    const unsigned bits = wide ? 64u : 32u;
    xxemul_linux_integer_code code = {1u, NULL};
    uint64_t pc = r->pc, done = 0;

    if (!limit || (!wide && e->mode != XXEMUL_MODE_RISCV32) || !xxemul_linux_integer_begin(e, &view))
        return 0;
    while (done < limit) {
        const uint8_t *p;
        uint32_t w;
        unsigned size, op, rd, funct3, funct7;
        uint64_t a, b, next, value;

        if (pc & 1u) break;
        p = xxemul_linux_integer_fetch(e, &view, &code, pc, 4u);
        if (p) {
            w = xxemul_integer_word(p, 1);
        } else {
            /* A compressed instruction can end at a page edge. Leave a
             * full instruction spanning two pages to the general fetch. */
            p = xxemul_linux_integer_fetch(e, &view, &code, pc, 2u);
            if (!p) break;
            w = p[0] | (uint32_t)p[1] << 8;
            if ((w & 3u) == 3u) break;
        }
        size = 4;
        if ((w & 3u) != 3u) {
            size = 2;
            rd = (w >> 7) & 31u;
            next = pc + 2u;
            switch ((w & 3u) << 3 | (w >> 13 & 7u)) {
                case 8: /* addi and nop */
                case 10: /* li */
                    a = r->x[w & 0x4000u ? 0u : rd];
                    value = rv_fast_width(a + rv_sext((w >> 7 & 32u) | (w >> 2 & 31u), 6u), wide);
                    goto write;
                case 20: { /* add, mv, jr, jalr */
                    const unsigned source = (w >> 2) & 31u;
                    const int high = (w & 0x1000u) != 0;
                    if (source != 0) {
                        value = rv_fast_width(r->x[high ? rd : 0u] + r->x[source], wide);
                        goto write;
                    }
                    if (!rd) goto stop;
                    a = r->x[rd];
                    if (high) r->x[1] = rv_fast_width(next, wide);
                    next = a & ~UINT64_C(1);
                    goto complete;
                }
                default: break;
            }
            w = rv_expand((uint16_t)w, wide);
        }
        op = w & 127u;
        rd = (w >> 7) & 31u;
        funct3 = (w >> 12) & 7u;
        funct7 = w >> 25;
        a = rv_fast_width(r->x[(w >> 15) & 31u], wide);
        b = rv_fast_width(r->x[(w >> 20) & 31u], wide);
        next = pc + size;

        switch (op) {
            case 0x37: value = rv_sext(w & UINT32_C(0xfffff000), 32u); break;
            case 0x17: value = rv_fast_width(pc + rv_sext(w & UINT32_C(0xfffff000), 32u), wide); break;
            case 0x6f:
                value = rv_fast_width(next, wide);
                next = pc + rv_sext((w >> 31) << 20 | (w & 0xff000u) | (w >> 9 & 0x800u) | (w >> 20 & 0x7feu), 21u);
                break;
            case 0x67:
                if (funct3) goto stop;
                value = rv_fast_width(next, wide);
                next = (a + rv_sext(w >> 20, 12u)) & ~UINT64_C(1);
                break;
            case 0x63: {
                int taken;
                switch (funct3) {
                    case 0: taken = a == b; break;
                    case 1: taken = a != b; break;
                    case 4: taken = (int64_t)a < (int64_t)b; break;
                    case 5: taken = (int64_t)a >= (int64_t)b; break;
                    case 6: taken = a < b; break;
                    case 7: taken = a >= b; break;
                    default: goto stop;
                }
                if (taken) next = pc + rv_sext((w >> 31) << 12 | (w << 4 & 0x800u) | (w >> 20 & 0x7e0u) | (w >> 7 & 0x1eu), 13u);
                goto complete;
            }
            case 0x03:
            case 0x23: {
                const int store = op == 0x23;
                const unsigned width = 1u << (funct3 & 3u);
                const uint64_t displacement = rv_sext(store ? funct7 << 5 | rd : w >> 20, 12u);
                uint64_t address = a + displacement;
                uint8_t *data;
                if (funct3 == 7u || (store && funct3 >= 4u) || (!wide && (width == 8u || funct3 == 6u))) goto stop;
                if (!wide) address = (uint32_t)address;
                if (address & (width - 1u)) goto stop;
                data = xxemul_linux_integer_data(&view, address, width, store);
                if (!data) goto stop;
                if (store) {
                    xxemul_integer_store(data, width, b, 1);
                    goto complete;
                }
                value = xxemul_integer_load(data, width, 1);
                if (!(funct3 & 4u)) value = rv_sext(value, 8u * width);
                break;
            }
            case 0x13:
                if (funct3 == 1u || funct3 == 5u) {
                    const unsigned rest = (w >> 20) & ~(bits - 1u);
                    if (rest && !(funct3 == 5u && rest == 0x400u)) goto stop;
                    value = rv_alu(funct3, rest != 0, a, (w >> 20) & (bits - 1u), bits);
                } else {
                    value = rv_alu(funct3, 0, a, rv_sext(w >> 20, 12u), bits);
                }
                break;
            case 0x1b:
                if (!wide) goto stop;
                if (funct3 == 0) value = rv_sext(a + rv_sext(w >> 20, 12u), 32u);
                else if ((funct3 == 1 && !funct7) || (funct3 == 5 && !(funct7 & ~0x20u)))
                    value = rv_alu(funct3, funct7 != 0, a, (w >> 20) & 31u, 32u);
                else goto stop;
                break;
            case 0x33:
            case 0x3b: {
                const unsigned width = op == 0x3b ? 32u : bits;
                if (op == 0x3b && (!wide || (funct7 == 1u ? funct3 && funct3 < 4u : funct3 != 0u && funct3 != 1u && funct3 != 5u)))
                    goto stop;
                if (!funct7 || (funct7 == 0x20u && (funct3 == 0u || funct3 == 5u)))
                    value = rv_alu(funct3, funct7 != 0, a, b, width);
                else if (funct7 == 1u) value = rv_multiply(funct3, a, b, width);
                else goto stop;
                break;
            }
            case 0x0f:
                if ((w & UINT32_C(0xf00fffff)) != 0x0fu && w != 0x100fu) goto stop;
                goto complete;
            default: goto stop;
        }
write:
        if (rd) r->x[rd] = value;
complete:
        r->x[0] = 0;
        pc = wide ? next : (uint32_t)next;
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
