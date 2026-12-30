/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* VSX and AltiVec, as far as compiled C uses them. Included by xxemul_ppc_fp.h.
 * Elements are numbered as the processor does: 0 is the most significant. */
#ifndef XXEMUL_PPC_VSX_H
#define XXEMUL_PPC_VSX_H

static xxemul_status ppc_load(xxemul *e, uint64_t address, unsigned width, int reverse, uint64_t *value);
static xxemul_status ppc_store(xxemul *e, uint64_t address, unsigned width, int reverse, uint64_t value);
static int ppc_little(const xxemul *e);

static uint64_t ppc_v_get(const uint64_t r[2], unsigned bytes, unsigned index)
{
    const unsigned bits = bytes * 8u, at = index * bits;
    const uint64_t v = r[at >> 6 & 1u] >> (64u - bits - (at & 63u));
    return bits == 64 ? v : v & ((UINT64_C(1) << bits) - 1u);
}
static void ppc_v_set(uint64_t r[2], unsigned bytes, unsigned index, uint64_t value)
{
    const unsigned bits = bytes * 8u, at = index * bits, shift = 64u - bits - (at & 63u);
    const uint64_t mask = bits == 64 ? UINT64_MAX : ((UINT64_C(1) << bits) - 1u);
    r[at >> 6 & 1u] = (r[at >> 6 & 1u] & ~(mask << shift)) | (value & mask) << shift;
}
static int64_t ppc_v_signed(uint64_t value, unsigned bytes)
{
    return bytes == 8 ? (int64_t)value : (int64_t)(value << (64u - bytes * 8u)) >> (64u - bytes * 8u);
}
static float ppc_v_single(const uint64_t r[2], unsigned index)
{
    return ppc_fp_get32((uint32_t)ppc_v_get(r, 4, index));
}
/* CR6 after a vector comparison: all true, none true. */
static void ppc_v_record(xxemul *e, const uint64_t r[2])
{
    const unsigned all = r[0] == UINT64_MAX && r[1] == UINT64_MAX, none = !r[0] && !r[1];
    e->ppc.cr = (e->ppc.cr & ~UINT32_C(0xf0)) | (all ? 0x80u : 0u) | (none ? 0x20u : 0u);
}
static xxemul_status ppc_vsx_execute(xxemul *e, uint32_t word)
{
    const unsigned t = (word >> 21 & 31u) | (word & 1u) << 5, a = (word >> 16 & 31u) | (word >> 2 & 1u) << 5, b = (word >> 11 & 31u) | (word >> 1 & 1u) << 5;
    const unsigned xo = word >> 3 & 255u, xo2 = word >> 2 & 511u;
    uint64_t *rt = e->ppc_vsr[t], ra[2], rb[2], rc[2], out[2] = {0, 0};
    double da, db, dt;
    memcpy(ra, e->ppc_vsr[a], 16);
    memcpy(rb, e->ppc_vsr[b], 16);
    memcpy(rc, rt, 16);
    da = ppc_fp_get(ra[0]), db = ppc_fp_get(rb[0]), dt = ppc_fp_get(rc[0]);
    if ((word >> 4 & 3u) == 3u) { /* xxsel */
        const unsigned c = (word >> 6 & 31u) | (word >> 3 & 1u) << 5;
        const uint64_t c0 = e->ppc_vsr[c][0], c1 = e->ppc_vsr[c][1];
        rt[0] = (ra[0] & ~c0) | (rb[0] & c0);
        rt[1] = (ra[1] & ~c1) | (rb[1] & c1);
        return XXEMUL_STATUS_OK;
    }
    if ((xo & 0x9fu) == 2u) { /* xxsldwi */
        const unsigned by = word >> 8 & 3u;
        for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, i + by < 4 ? ppc_v_get(ra, 4, i + by) : ppc_v_get(rb, 4, i + by - 4));
        memcpy(rt, out, 16);
        return XXEMUL_STATUS_OK;
    }
    if ((xo & 0x9fu) == 10u) { /* xxpermdi */
        rt[0] = ra[word >> 9 & 1u];
        rt[1] = rb[word >> 8 & 1u];
        return XXEMUL_STATUS_OK;
    }
    /* Two sources and a full-width code. */
    switch (xo) {
        case 0:
        case 8:
        case 16:
        case 24:
        case 32:
        case 40:
        case 48:
        case 56: {
            const unsigned what = xo >> 3 & 3u;
            const double v = what == 0 ? da + db : what == 1 ? da - db : what == 2 ? da * db : da / db;
            if (isnan(v)) {
                const unsigned cause = what < 2 ? PPC_VXISI : what == 2 ? PPC_VXIMZ : da == 0 ? PPC_VXZDZ : PPC_VXIDI;
                ppc_fp_nan(e, da, db, cause);
            }
            rt[0] = ppc_fp_bits(xo < 32 ? (double)(float)v : v);
            rt[1] = 0;
            return XXEMUL_STATUS_OK;
        }
        case 1:
        case 9:
        case 17:
        case 25:
        case 129:
        case 137:
        case 145:
        case 153:
        case 33:
        case 41:
        case 49:
        case 57:
        case 161:
        case 169:
        case 177:
        case 185: { /* T = A * B +- T, or A * T +- B; and negated */
            const int single = !(xo & 32u), second = xo >> 3 & 1u, minus = xo >> 4 & 1u, negate = xo >> 7 & 1u;
            const double x = da, y = second ? dt : db, z = second ? db : dt;
            double v = single ? (double)fmaf((float)x, (float)y, minus ? -(float)z : (float)z) : fma(x, y, minus ? -z : z);
            if (isnan(v)) ppc_fp_fma_nan(e, x, y, z);
            if (negate) v = -v;
            rt[0] = ppc_fp_bits(v);
            rt[1] = 0;
            return XXEMUL_STATUS_OK;
        }
        case 35:
        case 43: { /* xscmpudp, xscmpodp */
            const unsigned shift = 28u - 4u * (word >> 23 & 7u);
            e->ppc.cr = (e->ppc.cr & ~(UINT32_C(15) << shift)) | (uint32_t)ppc_fp_relation(e, da, db, xo == 43) << shift;
            return XXEMUL_STATUS_OK;
        }
        case 160:
        case 168:
            rt[0] = da != da ? rb[0] : db != db ? ra[0] : (xo == 160 ? da > db : da < db) ? ra[0] : rb[0];
            rt[1] = 0;
            return XXEMUL_STATUS_OK;
        case 176:
            rt[0] = (rb[0] & ~UINT64_C(0x8000000000000000)) | (ra[0] & UINT64_C(0x8000000000000000));
            rt[1] = 0;
            return XXEMUL_STATUS_OK;
        case 96:
        case 104:
        case 112:
        case 120:
        case 224:
        case 232:
        case 240:
            for (unsigned i = 0; i < 2; ++i) {
                const double x = ppc_fp_get(ra[i]), y = ppc_fp_get(rb[i]);
                if (xo == 240) out[i] = (rb[i] & ~UINT64_C(0x8000000000000000)) | (ra[i] & UINT64_C(0x8000000000000000));
                else if (xo >= 224) out[i] = x != x ? rb[i] : y != y ? ra[i] : (xo == 224 ? x > y : x < y) ? ra[i] : rb[i];
                else out[i] = ppc_fp_bits(xo == 96 ? x + y : xo == 104 ? x - y : xo == 112 ? x * y : x / y);
            }
            break;
        case 64:
        case 72:
        case 80:
        case 88:
        case 192:
        case 200:
        case 208:
            for (unsigned i = 0; i < 4; ++i) {
                const float x = ppc_v_single(ra, i), y = ppc_v_single(rb, i);
                const uint32_t xb = (uint32_t)ppc_v_get(ra, 4, i), yb = (uint32_t)ppc_v_get(rb, 4, i);
                if (xo == 208) ppc_v_set(out, 4, i, (yb & 0x7fffffffu) | (xb & 0x80000000u));
                else if (xo >= 192) ppc_v_set(out, 4, i, x != x ? yb : y != y ? xb : (xo == 192 ? x > y : x < y) ? xb : yb);
                else ppc_v_set(out, 4, i, ppc_fp_bits32(xo == 64 ? x + y : xo == 72 ? x - y : xo == 80 ? x * y : x / y));
            }
            break;
        case 97:
        case 105:
        case 113:
        case 121:
        case 225:
        case 233:
        case 241:
        case 249:
            for (unsigned i = 0; i < 2; ++i) {
                const int second = xo >> 3 & 1u, minus = xo >> 4 & 1u, negate = xo >> 7 & 1u;
                const double x = ppc_fp_get(ra[i]), y = ppc_fp_get(second ? rc[i] : rb[i]), z = ppc_fp_get(second ? rb[i] : rc[i]);
                const double v = fma(x, y, minus ? -z : z);
                out[i] = ppc_fp_bits(negate ? -v : v);
            }
            break;
        case 65:
        case 73:
        case 81:
        case 89:
        case 193:
        case 201:
        case 209:
        case 217:
            for (unsigned i = 0; i < 4; ++i) {
                const int second = xo >> 3 & 1u, minus = xo >> 4 & 1u, negate = xo >> 7 & 1u;
                const float x = ppc_v_single(ra, i), y = ppc_v_single(second ? rc : rb, i), z = ppc_v_single(second ? rb : rc, i);
                const float v = fmaf(x, y, minus ? -z : z);
                ppc_v_set(out, 4, i, ppc_fp_bits32(negate ? -v : v));
            }
            break;
        case 130: out[0] = ra[0] & rb[0], out[1] = ra[1] & rb[1]; break;
        case 138: out[0] = ra[0] & ~rb[0], out[1] = ra[1] & ~rb[1]; break;
        case 146: out[0] = ra[0] | rb[0], out[1] = ra[1] | rb[1]; break;
        case 154: out[0] = ra[0] ^ rb[0], out[1] = ra[1] ^ rb[1]; break;
        case 162: out[0] = ~(ra[0] | rb[0]), out[1] = ~(ra[1] | rb[1]); break;
        case 170: out[0] = ra[0] | ~rb[0], out[1] = ra[1] | ~rb[1]; break;
        case 178: out[0] = ~(ra[0] & rb[0]), out[1] = ~(ra[1] & rb[1]); break;
        case 186: out[0] = ~(ra[0] ^ rb[0]), out[1] = ~(ra[1] ^ rb[1]); break;
        case 18:
        case 50: /* xxmrghw, xxmrglw */
            for (unsigned i = 0; i < 2; ++i) {
                ppc_v_set(out, 4, 2 * i, ppc_v_get(ra, 4, i + (xo == 50 ? 2u : 0u)));
                ppc_v_set(out, 4, 2 * i + 1, ppc_v_get(rb, 4, i + (xo == 50 ? 2u : 0u)));
            }
            break;
        default: {
            const unsigned compare = xo & 127u;
            if (compare == 67 || compare == 75 || compare == 83) {
                for (unsigned i = 0; i < 4; ++i) {
                    const float x = ppc_v_single(ra, i), y = ppc_v_single(rb, i);
                    ppc_v_set(out, 4, i, (compare == 67 ? x == y : compare == 75 ? x > y : x >= y) ? UINT32_MAX : 0);
                }
            } else if (compare == 99 || compare == 107 || compare == 115) {
                for (unsigned i = 0; i < 2; ++i) {
                    const double x = ppc_fp_get(ra[i]), y = ppc_fp_get(rb[i]);
                    out[i] = (compare == 99 ? x == y : compare == 107 ? x > y : x >= y) ? UINT64_MAX : 0;
                }
            } else goto one;
            memcpy(rt, out, 16);
            if (word >> 10 & 1u) ppc_v_record(e, out);
            return XXEMUL_STATUS_OK;
        }
    }
    memcpy(rt, out, 16);
    return XXEMUL_STATUS_OK;
one:
    /* One source. */
    switch (xo2) {
        case 72: out[0] = ppc_fp_to_int(e, db, 0, 0, 0); break;
        case 88: out[0] = ppc_fp_to_int(e, db, 0, 1, 0) & UINT64_C(0xffffffff), out[0] |= out[0] << 32; break;
        case 328: out[0] = ppc_fp_to_int(e, db, 1, 0, 0); break;
        case 344: out[0] = ppc_fp_to_int(e, db, 1, 1, 0); break;
        case 296: out[0] = ppc_fp_bits((double)(float)rb[0]); break;
        case 312: out[0] = ppc_fp_bits((double)(float)(int64_t)rb[0]); break;
        case 360: out[0] = ppc_fp_bits((double)rb[0]); break;
        case 376: out[0] = ppc_fp_bits((double)(int64_t)rb[0]); break;
        case 265:
        case 267: out[0] = ppc_fp_single_bits(rb[0]), out[0] |= out[0] << 32; break;
        case 329:
        case 331: out[0] = ppc_fp_double_bits((uint32_t)(rb[0] >> 32)); break;
        case 281: out[0] = ppc_fp_bits((double)(float)db); break;
        case 345: out[0] = rb[0] & ~UINT64_C(0x8000000000000000); break;
        case 361: out[0] = rb[0] | UINT64_C(0x8000000000000000); break;
        case 377: out[0] = rb[0] ^ UINT64_C(0x8000000000000000); break;
        case 75: case 11: {
            const double v = sqrt(db);
            if (isnan(v)) ppc_fp_nan(e, db, db, PPC_VXSQRT);
            out[0] = ppc_fp_bits(xo2 == 11 ? (double)(float)v : v);
            break;
        }
        case 73: out[0] = ppc_fp_bits(round(db)); break;
        case 89: out[0] = ppc_fp_bits(trunc(db)); break;
        case 105: out[0] = ppc_fp_bits(ceil(db)); break;
        case 121: out[0] = ppc_fp_bits(floor(db)); break;
        case 107: out[0] = ppc_fp_bits(nearbyint(db)); break;
        case 248:
        case 232: /* xvcvsxwdp, xvcvuxwdp */
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_bits(xo2 == 248 ? (double)(int32_t)(rb[i] >> 32) : (double)(uint32_t)(rb[i] >> 32));
            break;
        case 216:
        case 200: /* xvcvdpsxws, xvcvdpuxws */
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_to_int(e, ppc_fp_get(rb[i]), 0, xo2 == 216, 0) & UINT64_C(0xffffffff), out[i] |= out[i] << 32;
            break;
        case 504:
        case 488:
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_bits(xo2 == 504 ? (double)(int64_t)rb[i] : (double)rb[i]);
            break;
        case 472:
        case 456:
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_to_int(e, ppc_fp_get(rb[i]), 1, xo2 == 472, 0);
            break;
        case 184:
        case 168:
            for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_fp_bits32(xo2 == 184 ? (float)(int32_t)ppc_v_get(rb, 4, i) : (float)(uint32_t)ppc_v_get(rb, 4, i)));
            break;
        case 152:
        case 136:
            for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_fp_to_int(e, (double)ppc_v_single(rb, i), 0, xo2 == 152, 0));
            break;
        case 457:
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_double_bits((uint32_t)(rb[i] >> 32));
            break;
        case 393:
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_single_bits(rb[i]), out[i] |= out[i] << 32;
            break;
        case 505: out[0] = rb[0] ^ UINT64_C(0x8000000000000000), out[1] = rb[1] ^ UINT64_C(0x8000000000000000); break;
        case 473: out[0] = rb[0] & ~UINT64_C(0x8000000000000000), out[1] = rb[1] & ~UINT64_C(0x8000000000000000); break;
        case 441: out[0] = rb[0] ^ UINT64_C(0x8000000080000000), out[1] = rb[1] ^ UINT64_C(0x8000000080000000); break;
        case 409: out[0] = rb[0] & ~UINT64_C(0x8000000080000000), out[1] = rb[1] & ~UINT64_C(0x8000000080000000); break;
        case 203:
            for (unsigned i = 0; i < 2; ++i) out[i] = ppc_fp_bits(sqrt(ppc_fp_get(rb[i])));
            break;
        case 139:
            for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_fp_bits32(sqrtf(ppc_v_single(rb, i))));
            break;
        case 164:
            for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_v_get(rb, 4, word >> 16 & 3u));
            break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    memcpy(rt, out, 16);
    return XXEMUL_STATUS_OK;
}
static xxemul_status ppc_vmx_execute(xxemul *e, uint32_t word)
{
    const unsigned t = 32u + (word >> 21 & 31u), a = 32u + (word >> 16 & 31u), b = 32u + (word >> 11 & 31u), c = 32u + (word >> 6 & 31u), xo = word & 0x7ffu, immediate = word >> 16 & 31u;
    uint64_t *rt = e->ppc_vsr[t], ra[2], rb[2], rc[2], out[2] = {0, 0};
    memcpy(ra, e->ppc_vsr[a], 16);
    memcpy(rb, e->ppc_vsr[b], 16);
    memcpy(rc, e->ppc_vsr[c], 16);
    switch (word & 63u) { /* Three sources. */
        case 43: /* vperm */
            for (unsigned i = 0; i < 16; ++i) {
                const unsigned from = (unsigned)ppc_v_get(rc, 1, i) & 31u;
                ppc_v_set(out, 1, i, from < 16 ? ppc_v_get(ra, 1, from) : ppc_v_get(rb, 1, from - 16));
            }
            goto done;
        case 42:
            out[0] = (ra[0] & ~rc[0]) | (rb[0] & rc[0]);
            out[1] = (ra[1] & ~rc[1]) | (rb[1] & rc[1]);
            goto done;
        case 44: { /* vsldoi */
            const unsigned by = word >> 6 & 15u;
            if (word & 0x400u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            for (unsigned i = 0; i < 16; ++i) ppc_v_set(out, 1, i, i + by < 16 ? ppc_v_get(ra, 1, i + by) : ppc_v_get(rb, 1, i + by - 16));
            goto done;
        }
        case 46:
        case 47: /* vmaddfp, vnmsubfp: A * C +- B */
            for (unsigned i = 0; i < 4; ++i) {
                const float v = fmaf(ppc_v_single(ra, i), ppc_v_single(rc, i), (word & 63u) == 47 ? -ppc_v_single(rb, i) : ppc_v_single(rb, i));
                ppc_v_set(out, 4, i, ppc_fp_bits32((word & 63u) == 47 ? -v : v));
            }
            goto done;
        case 38:
        case 40: /* vmsumuhm, vmsumshm */
            for (unsigned i = 0; i < 4; ++i) {
                uint64_t sum = ppc_v_get(rc, 4, i);
                for (unsigned k = 0; k < 2; ++k)
                    sum += (word & 63u) == 38 ? ppc_v_get(ra, 2, 2 * i + k) * ppc_v_get(rb, 2, 2 * i + k)
                                              : (uint64_t)(ppc_v_signed(ppc_v_get(ra, 2, 2 * i + k), 2) * ppc_v_signed(ppc_v_get(rb, 2, 2 * i + k), 2));
                ppc_v_set(out, 4, i, sum);
            }
            goto done;
        case 34: /* vmladduhm */
            for (unsigned i = 0; i < 8; ++i) ppc_v_set(out, 2, i, ppc_v_get(ra, 2, i) * ppc_v_get(rb, 2, i) + ppc_v_get(rc, 2, i));
            goto done;
        default: break;
    }
    {
        const unsigned low = xo & 63u, row = xo >> 6, bytes = 1u << (row & 3u), count = 16u / bytes;
        /* Comparisons, which may record. */
        if (low == 6 || (low == 7 && (row & 3u) == 3u)) {
            const unsigned kind = (xo & 0x3ffu) >> 8, size = low == 7 ? 8u : bytes, n = 16u / size;
            if (kind == 1 || (low == 6 && (row & 3u) == 3u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            for (unsigned i = 0; i < n; ++i) {
                const uint64_t x = ppc_v_get(ra, size, i), y = ppc_v_get(rb, size, i);
                ppc_v_set(out, size, i, (kind == 0 ? x == y : kind == 2 ? x > y : ppc_v_signed(x, size) > ppc_v_signed(y, size)) ? UINT64_MAX : 0);
            }
            if (word & 0x400u) ppc_v_record(e, out);
            goto done;
        }
        switch (xo) {
            case 1028: out[0] = ra[0] & rb[0], out[1] = ra[1] & rb[1]; goto done;
            case 1092: out[0] = ra[0] & ~rb[0], out[1] = ra[1] & ~rb[1]; goto done;
            case 1156: out[0] = ra[0] | rb[0], out[1] = ra[1] | rb[1]; goto done;
            case 1220: out[0] = ra[0] ^ rb[0], out[1] = ra[1] ^ rb[1]; goto done;
            case 1284: out[0] = ~(ra[0] | rb[0]), out[1] = ~(ra[1] | rb[1]); goto done;
            case 1348: out[0] = ra[0] | ~rb[0], out[1] = ra[1] | ~rb[1]; goto done;
            case 1412: out[0] = ~(ra[0] & rb[0]), out[1] = ~(ra[1] & rb[1]); goto done;
            case 1668: out[0] = ~(ra[0] ^ rb[0]), out[1] = ~(ra[1] ^ rb[1]); goto done;
            case 137: /* vmuluwm */
                for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_v_get(ra, 4, i) * ppc_v_get(rb, 4, i));
                goto done;
            case 1476:
            case 1732:
            case 964: /* vsld, vsrd, vsrad */
                for (unsigned i = 0; i < 2; ++i) {
                    const unsigned by = (unsigned)rb[i] & 63u;
                    out[i] = xo == 1476 ? ra[i] << by : xo == 1732 ? ra[i] >> by : (uint64_t)((int64_t)ra[i] >> by);
                }
                goto done;
            case 1102: /* vpkudum */
                for (unsigned i = 0; i < 2; ++i) ppc_v_set(out, 4, i, ra[i]), ppc_v_set(out, 4, i + 2, rb[i]);
                goto done;
            case 1614:
            case 1742: /* vupkhsw, vupklsw */
                for (unsigned i = 0; i < 2; ++i) out[i] = (uint64_t)ppc_v_signed(ppc_v_get(rb, 4, i + (xo == 1742 ? 2u : 0u)), 4);
                goto done;
            case 1932:
            case 1676: /* vmrgew, vmrgow */
                for (unsigned i = 0; i < 2; ++i) {
                    ppc_v_set(out, 4, 2 * i, ppc_v_get(ra, 4, 2 * i + (xo == 1676 ? 1u : 0u)));
                    ppc_v_set(out, 4, 2 * i + 1, ppc_v_get(rb, 4, 2 * i + (xo == 1676 ? 1u : 0u)));
                }
                goto done;
            case 10:
            case 74: /* vaddfp, vsubfp */
                for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_fp_bits32(xo == 10 ? ppc_v_single(ra, i) + ppc_v_single(rb, i) : ppc_v_single(ra, i) - ppc_v_single(rb, i)));
                goto done;
            case 842:
            case 778: /* vcfsx, vcfux */
                for (unsigned i = 0; i < 4; ++i) {
                    const double v = xo == 842 ? (double)(int32_t)ppc_v_get(rb, 4, i) : (double)(uint32_t)ppc_v_get(rb, 4, i);
                    ppc_v_set(out, 4, i, ppc_fp_bits32((float)ldexp(v, -(int)immediate)));
                }
                goto done;
            case 970:
            case 906: /* vctsxs, vctuxs */
                for (unsigned i = 0; i < 4; ++i) ppc_v_set(out, 4, i, ppc_fp_to_int(NULL, ldexp((double)ppc_v_single(rb, i), (int)immediate), 0, xo == 970, 0));
                goto done;
            default: break;
        }
        switch (low) {
            case 0: /* Sums and differences that wrap. */
                if (row >= 4 && (row < 16 || row >= 20)) break;
                for (unsigned i = 0; i < count; ++i) ppc_v_set(out, bytes, i, row < 4 ? ppc_v_get(ra, bytes, i) + ppc_v_get(rb, bytes, i) : ppc_v_get(ra, bytes, i) - ppc_v_get(rb, bytes, i));
                goto done;
            case 2: /* The greater and the lesser. */
                if (row >= 16) break;
                for (unsigned i = 0; i < count; ++i) {
                    const uint64_t x = ppc_v_get(ra, bytes, i), y = ppc_v_get(rb, bytes, i);
                    const int above = row & 4u ? ppc_v_signed(x, bytes) > ppc_v_signed(y, bytes) : x > y;
                    ppc_v_set(out, bytes, i, (row & 8u ? !above : above) ? x : y);
                }
                goto done;
            case 4: /* Rotations and shifts by each element's own count. */
                if (row >= 16 || bytes == 8) {
                    if (row != 3) break;
                    for (unsigned i = 0; i < 2; ++i) {
                        const unsigned by = (unsigned)rb[i] & 63u;
                        out[i] = by ? ra[i] << by | ra[i] >> (64u - by) : ra[i];
                    }
                    goto done;
                }
                for (unsigned i = 0; i < count; ++i) {
                    const unsigned bits = bytes * 8u, by = (unsigned)ppc_v_get(rb, bytes, i) & (bits - 1u), kind = row >> 2;
                    const uint64_t x = ppc_v_get(ra, bytes, i);
                    ppc_v_set(out, bytes, i, kind == 0 ? (by ? x << by | x >> (bits - by) : x) : kind == 1 ? x << by : kind == 2 ? x >> by : (uint64_t)(ppc_v_signed(x, bytes) >> by));
                }
                goto done;
            case 8: /* Products of the odd or the even elements, twice as wide. */
                if (bytes == 8 || row >= 16) break;
                for (unsigned i = 0; i < count / 2; ++i) {
                    const unsigned from = 2 * i + (row & 8u ? 0u : 1u);
                    const uint64_t x = ppc_v_get(ra, bytes, from), y = ppc_v_get(rb, bytes, from);
                    ppc_v_set(out, bytes * 2, i, row & 4u ? (uint64_t)(ppc_v_signed(x, bytes) * ppc_v_signed(y, bytes)) : x * y);
                }
                goto done;
            case 12: /* Merges, and the same element or number in all. */
                if (bytes == 8 || row >= 16) break;
                if (row < 8) {
                    for (unsigned i = 0; i < count / 2; ++i) {
                        ppc_v_set(out, bytes, 2 * i, ppc_v_get(ra, bytes, i + (row & 4u ? count / 2 : 0u)));
                        ppc_v_set(out, bytes, 2 * i + 1, ppc_v_get(rb, bytes, i + (row & 4u ? count / 2 : 0u)));
                    }
                } else
                    for (unsigned i = 0; i < count; ++i) ppc_v_set(out, bytes, i, row < 12 ? ppc_v_get(rb, bytes, immediate & (count - 1u)) : (uint64_t)(int64_t)((int32_t)(immediate << 27) >> 27));
                goto done;
            case 14: /* The low halves of the elements of both; the high or low half's elements, widened. */
                if (row < 2) {
                    for (unsigned i = 0; i < count / 2; ++i) ppc_v_set(out, bytes, i, ppc_v_get(ra, bytes * 2, i)), ppc_v_set(out, bytes, i + count / 2, ppc_v_get(rb, bytes * 2, i));
                    goto done;
                }
                if (row >= 8 && row < 12) {
                    const unsigned narrow = 1u << (row & 1u), half = 8u / narrow;
                    for (unsigned i = 0; i < half; ++i) ppc_v_set(out, narrow * 2, i, (uint64_t)ppc_v_signed(ppc_v_get(rb, narrow, i + (row & 2u ? half : 0u)), narrow));
                    goto done;
                }
                break;
            default: break;
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
done:
    memcpy(rt, out, 16);
    return XXEMUL_STATUS_OK;
}
/* Opcode 31: moves between the register files and vector memory. */
static xxemul_status ppc_vsx_indexed(xxemul *e, uint32_t word)
{
    xxemul_ppc_state *r = &e->ppc;
    const unsigned xo = word >> 1 & 1023u, rt = word >> 21 & 31u, ra = word >> 16 & 31u, rb = word >> 11 & 31u, xt = rt | (word & 1u) << 5;
    const uint64_t address = (ra ? r->gpr[ra] : 0) + r->gpr[rb];
    uint64_t *v = e->ppc_vsr[xt], value = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    switch (xo) {
        case 51: r->gpr[ra] = v[0]; return rb ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_OK;
        case 115: r->gpr[ra] = (uint32_t)v[0]; return rb ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_OK;
        case 179: v[0] = r->gpr[ra], v[1] = 0; return rb ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_OK;
        case 211: v[0] = (uint64_t)(int64_t)(int32_t)r->gpr[ra], v[1] = 0; return rb ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_OK;
        case 243: v[0] = (uint32_t)r->gpr[ra], v[1] = 0; return rb ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_OK;
        case 844: /* lxvd2x */
            status = ppc_load(e, address, 8, 0, &value);
            if (status == XXEMUL_STATUS_OK) v[0] = value, status = ppc_load(e, address + 8, 8, 0, &v[1]);
            return status;
        case 972:
            status = ppc_store(e, address, 8, 0, v[0]);
            return status == XXEMUL_STATUS_OK ? ppc_store(e, address + 8, 8, 0, v[1]) : status;
        case 780: /* lxvw4x */
            for (unsigned i = 0; i < 4 && status == XXEMUL_STATUS_OK; ++i) {
                status = ppc_load(e, address + 4u * i, 4, 0, &value);
                if (status == XXEMUL_STATUS_OK) ppc_v_set(v, 4, i, value);
            }
            return status;
        case 908:
            for (unsigned i = 0; i < 4 && status == XXEMUL_STATUS_OK; ++i) status = ppc_store(e, address + 4u * i, 4, 0, ppc_v_get(v, 4, i));
            return status;
        case 588:
        case 524:
        case 76:
        case 12: /* lxsdx, lxsspx, lxsiwax, lxsiwzx */
            status = ppc_load(e, address, xo == 588 ? 8 : 4, 0, &value);
            if (status != XXEMUL_STATUS_OK) return status;
            if (xo == 76) value = (uint64_t)(int64_t)(int32_t)value;
            ppc_fp_load_vsr(v, value, xo == 524);
            return XXEMUL_STATUS_OK;
        case 716: return ppc_store(e, address, 8, 0, v[0]);
        case 652: return ppc_store(e, address, 4, 0, ppc_fp_store_vsr(v, 1));
        case 140: return ppc_store(e, address, 4, 0, (uint32_t)v[0]);
        case 103:
        case 231: { /* lvx, stvx: sixteen bytes in the order of the memory */
            uint64_t *vr = e->ppc_vsr[32u + rt];
            const uint64_t at = address & ~UINT64_C(15);
            const int little = ppc_little(e);
            if (word & 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (xo == 103) {
                uint64_t first = 0, second = 0;
                status = ppc_load(e, at, 8, 0, &first);
                if (status == XXEMUL_STATUS_OK) status = ppc_load(e, at + 8, 8, 0, &second);
                if (status == XXEMUL_STATUS_OK) vr[0] = little ? second : first, vr[1] = little ? first : second;
                return status;
            }
            status = ppc_store(e, at, 8, 0, little ? vr[1] : vr[0]);
            return status == XXEMUL_STATUS_OK ? ppc_store(e, at + 8, 8, 0, little ? vr[0] : vr[1]) : status;
        }
        case 6:
        case 38: { /* lvsl, lvsr */
            uint64_t *vr = e->ppc_vsr[32u + rt];
            const unsigned by = (unsigned)address & 15u;
            if (word & 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            for (unsigned i = 0; i < 16; ++i) ppc_v_set(vr, 1, i, xo == 6 ? by + i : 16u - by + i);
            return XXEMUL_STATUS_OK;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}
#endif
