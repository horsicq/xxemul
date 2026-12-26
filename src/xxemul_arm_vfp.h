/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* AArch32 VFP and Advanced SIMD (A32 and T32), read from the instruction word.
 * D and S registers lie one after another in the low half of the vector
 * registers. Round to nearest, no exception flags; the status register keeps
 * its condition flags in fpsr. Included by xxemul_arm.c after xxemul_arm_fp.h. */
#ifndef XXEMUL_ARM_VFP_H
#define XXEMUL_ARM_VFP_H

static uint8_t *vfp_d(xxemul *e, unsigned i) { return e->arm.v[0] + (i & 31) * 8; }
static uint8_t *vfp_s(xxemul *e, unsigned i) { return e->arm.v[0] + (i & 31) * 4; }
static double vfp_get(xxemul *e, unsigned four, unsigned one, unsigned size)
{
    return fp_get(size == 8 ? vfp_d(e, one << 4 | four) : vfp_s(e, four << 1 | one), 0, size);
}
static uint64_t vfp_core(const xxemul *e, unsigned r) { return (uint32_t)(r == 13 ? e->arm.sp : e->arm.gpr[r]); }
static void vfp_core_put(xxemul *e, unsigned r, uint64_t value)
{
    if (r == 13) e->arm.sp = (uint32_t)value;
    else e->arm.gpr[r] = (uint32_t)value;
}
static double vfp_negated(double x)
{
    uint64_t bits;
    memcpy(&bits, &x, 8);
    bits ^= UINT64_C(1) << 63;
    memcpy(&x, &bits, 8);
    return x;
}
/* Advanced SIMD takes and gives zero for a denormal single. */
static double vfp_flush(double x)
{
    const double limit = ldexp(1.0, -126);
    return x != 0 && x > -limit && x < limit ? copysign(0.0, x) : x;
}
static double simd_get(const uint8_t *v, unsigned i) { return vfp_flush(fp_get(v, i, 4)); }
static double simd_binary(unsigned op, double x, double y)
{
    const double r = x != x || y != y ? (double)NAN : fp_binary(op, x, y, 4);
    return r != r ? (double)NAN : vfp_flush(r);
}
static uint64_t simd_saturate(int64_t value, unsigned size, int is_signed)
{
    const int64_t top = is_signed ? (INT64_C(1) << (size * 8 - 1)) - 1 : (INT64_C(1) << size * 8) - 1, low = is_signed ? -top - 1 : 0;
    return (uint64_t)(value > top ? top : value < low ? low : value);
}

static int vfp_transfer(xxemul *e, uint32_t w)
{
    const unsigned rt = w >> 12 & 15, vn = w >> 16 & 15, n = w >> 7 & 1;
    if ((w & 0x0fff0fffu) == 0x0ef10a10u) { /* VMRS */
        if (rt == 15) e->arm.pstate = (e->arm.pstate & UINT32_C(0x0fffffff)) | (e->arm.fpsr & UINT32_C(0xf0000000));
        else vfp_core_put(e, rt, e->arm.fpsr);
        return 1;
    }
    if ((w & 0x0fff0fffu) == 0x0ee10a10u) { /* VMSR */
        e->arm.fpsr = (uint32_t)vfp_core(e, rt);
        return !(e->arm.fpsr & UINT32_C(0x07c00000)); /* Only the default rounding. */
    }
    if ((w & 0x0fe00f7fu) == 0x0e000a10u) {
        uint8_t *s = vfp_s(e, vn << 1 | n);
        if (w >> 20 & 1) vfp_core_put(e, rt, arm_vector_lane(s, 0, 4));
        else arm_vector_put(s, 0, 4, vfp_core(e, rt));
        return 1;
    }
    if ((w & 0x0f900f5fu) == 0x0e800b10u) { /* VDUP */
        const unsigned size = w >> 22 & 1 ? 1 : w >> 5 & 1 ? 2 : 4;
        for (unsigned i = 0; i < (w >> 21 & 1 ? 16u : 8u); i += size) arm_vector_put(vfp_d(e, n << 4 | vn), i, size, vfp_core(e, rt));
        return 1;
    }
    if ((w & 0x0f000f1fu) == 0x0e000b10u) { /* One element */
        const unsigned index = (w >> 21 & 3) << 2 | (w >> 5 & 3), size = index & 8 ? 1 : index & 1 ? 2 : 4;
        const unsigned at = index & 8 ? index & 7 : index & 1 ? (index >> 1 & 3) * 2 : (index >> 2 & 1) * 4;
        uint8_t *d = vfp_d(e, n << 4 | vn);
        if (!(index & 9) && index & 2) return 0;
        if (w >> 20 & 1) {
            if (size == 4 && w >> 23 & 1) return 0;
            uint64_t value = arm_vector_lane(d, at, size);
            if (size < 4 && !(w >> 23 & 1)) value = (uint64_t)xxemul_sign_extend(value, (uint8_t)size);
            vfp_core_put(e, rt, value);
        } else {
            if (w >> 23 & 1) return 0;
            arm_vector_put(d, at, size, vfp_core(e, rt));
        }
        return 1;
    }
    if ((w & 0x0fe00ed0u) == 0x0c400a10u) { /* Two core registers */
        const unsigned m = w >> 5 & 1, vm = w & 15;
        uint8_t *v = w >> 8 & 1 ? vfp_d(e, m << 4 | vm) : vfp_s(e, vm << 1 | m);
        if (!(w >> 8 & 1) && (vm << 1 | m) == 31) return 0;
        if (w >> 20 & 1) {
            const uint64_t low = arm_vector_lane(v, 0, 4), high = arm_vector_lane(v, 4, 4);
            vfp_core_put(e, rt, low), vfp_core_put(e, vn, high);
        } else arm_vector_put(v, 0, 4, vfp_core(e, rt)), arm_vector_put(v, 4, 4, vfp_core(e, vn));
        return 1;
    }
    return 0;
}
static int vfp_data(xxemul *e, uint32_t w)
{
    const unsigned size = w >> 8 & 1 ? 8 : 4, vd = w >> 12 & 15, d = w >> 22 & 1, vn = w >> 16 & 15, n = w >> 7 & 1, vm = w & 15, m = w >> 5 & 1;
    const int op = w >> 6 & 1;
    uint8_t *to = size == 8 ? vfp_d(e, d << 4 | vd) : vfp_s(e, vd << 1 | d);
    const double x = vfp_get(e, vn, n, size), y = vfp_get(e, vm, m, size), a = fp_get(to, 0, size);
    double r;
    if ((w & 0x0f000e10u) != 0x0e000a00u) return 0;
    switch (w >> 20 & 11) {
        case 0:
        case 1: /* Two roundings. */
            r = fp_binary(0, x, y, size);
            r = fp_binary(2, w >> 20 & 1 ? vfp_negated(a) : a, op ? vfp_negated(r) : r, size);
            break;
        case 2: r = fp_binary(op ? 8 : 0, x, y, size); break;
        case 3: r = fp_binary(op ? 3 : 2, x, y, size); break;
        case 8:
            if (op) return 0;
            r = fp_binary(1, x, y, size);
            break;
        case 9: r = fp_fused(op ? vfp_negated(x) : x, y, vfp_negated(a), size); break;
        case 10: r = fp_fused(op ? vfp_negated(x) : x, y, a, size); break;
        default: {
            const uint8_t *from = size == 8 ? vfp_d(e, m << 4 | vm) : vfp_s(e, vm << 1 | m);
            uint8_t out[8] = {0};
            uint64_t value;
            if (!op) { /* VMOV immediate */
                value = fp_constant(vn << 4 | vm, size);
                arm_vector_put(to, 0, size, value);
                return 1;
            }
            memcpy(out, from, size);
            switch (vn) {
                case 0: if (n) out[size - 1] &= 0x7f; break;
                case 1:
                    if (n) fp_put(out, 0, size, y < 0 ? (double)NAN : size == 4 ? (double)sqrtf((float)y) : sqrt(y));
                    else out[size - 1] ^= 0x80;
                    break;
                case 4:
                case 5: {
                    const double z = vn == 5 ? 0.0 : y;
                    e->arm.fpsr = (e->arm.fpsr & UINT32_C(0x0fffffff)) | (a != a || z != z ? UINT32_C(0x30000000) : a == z ? UINT32_C(0x60000000) : a < z ? UINT32_C(0x80000000) : UINT32_C(0x20000000));
                    return 1;
                }
                case 7:
                    if (!n) return 0;
                    if (size == 8) fp_put(vfp_s(e, vd << 1 | d), 0, 4, y);
                    else fp_put(vfp_d(e, d << 4 | vd), 0, 8, y);
                    return 1;
                case 8:
                    value = arm_vector_lane(vfp_s(e, vm << 1 | m), 0, 4);
                    fp_from_integer(out, 0, size, n ? (uint64_t)(int64_t)(int32_t)value : value, (int)n, 0);
                    break;
                case 12:
                case 13:
                    value = fp_to_integer(y, 32, vn & 1, n ? 3 : 0);
                    arm_vector_put(vfp_s(e, vd << 1 | d), 0, 4, value);
                    return 1;
                case 10:
                case 11:
                case 14:
                case 15: { /* Fixed point, in place */
                    const unsigned width = n ? 32 : 16;
                    const int fraction = (int)width - (int)(vm << 1 | m);
                    if (fraction < 0) return 0;
                    if (vn & 4) {
                        value = fp_to_integer(ldexp(a, fraction), 64, 1, 3);
                        value = simd_saturate((int64_t)value, width / 8, !(vn & 1));
                        if (!(vn & 1)) value = (uint64_t)xxemul_sign_extend(value, (uint8_t)(width / 8));
                        memset(to, 0, size);
                        arm_vector_put(to, 0, size, value);
                    } else {
                        value = fp_lane(to, 0, width / 8, !(vn & 1));
                        fp_from_integer(to, 0, size, value, !(vn & 1), (unsigned)fraction);
                    }
                    return 1;
                }
                default: return 0;
            }
            memcpy(to, out, size);
            return 1;
        }
    }
    fp_put(to, 0, size, r);
    return 1;
}
static int vfp_memory(xxemul *e, uint32_t w, uint64_t pc, xxemul_status *status)
{
    const unsigned rn = w >> 16 & 15, wide = w >> 8 & 1, bytes = (w & 255) * 4;
    const int up = w >> 23 & 1, before = w >> 24 & 1, back = w >> 21 & 1, load = w >> 20 & 1;
    const unsigned first = wide ? (w >> 22 & 1) << 4 | (w >> 12 & 15) : (w >> 12 & 15) << 1 | (w >> 22 & 1);
    const uint64_t base = rn == 15 ? (e->mode == XXEMUL_MODE_ARM_T32 ? pc + 4 : pc + 8) & ~UINT64_C(3) : vfp_core(e, rn);
    if ((w & 0x0e000e00u) != 0x0c000a00u || (!before && !up)) return 0;
    if (before && !back) { /* VLDR, VSTR */
        const uint64_t at = (uint32_t)(up ? base + bytes : base - bytes);
        uint8_t *v = wide ? vfp_d(e, first) : vfp_s(e, first);
        *status = load ? xxemul_arm_guest_read_memory(e, at, v, wide ? 8 : 4) : xxemul_arm_guest_write_memory(e, at, v, wide ? 8 : 4);
        return 1;
    }
    if (before == up || rn == 15) return 0;
    const unsigned size = bytes & ~(wide ? 7u : 0u);
    const uint64_t at = (uint32_t)(up ? base : base - bytes);
    uint8_t *v = wide ? vfp_d(e, first) : vfp_s(e, first);
    if (!size || first * (wide ? 8 : 4) + size > (wide ? 256u : 128u)) return 0;
    *status = load ? xxemul_arm_guest_read_memory(e, at, v, size) : xxemul_arm_guest_write_memory(e, at, v, size);
    if (*status == XXEMUL_STATUS_OK && back) vfp_core_put(e, rn, up ? base + bytes : base - bytes);
    return 1;
}
static int simd_memory(xxemul *e, uint32_t w, xxemul_status *status)
{
    static const uint8_t layout[11][3] = {{1, 4, 1}, {1, 4, 2}, {4, 1, 1}, {2, 2, 2}, {1, 3, 1}, {1, 3, 2}, {3, 1, 1}, {1, 1, 1}, {1, 2, 1}, {1, 2, 2}, {2, 1, 1}};
    const unsigned rn = w >> 16 & 15, rm = w & 15, vd = (w >> 22 & 1) << 4 | (w >> 12 & 15), type = w >> 8 & 15;
    const int load = w >> 21 & 1;
    const uint64_t base = vfp_core(e, rn);
    uint64_t at = base;
    if ((w & 0xff100000u) != 0xf4000000u || rn == 15) return 0;
    *status = XXEMUL_STATUS_OK;
    if (!(w >> 23 & 1)) {
        const unsigned size = 1u << (w >> 6 & 3);
        if (type > 10) return 0;
        const unsigned repeats = layout[type][0], elements = layout[type][1], step = layout[type][2];
        if (vd + (type == 3 ? 4 : repeats > 1 ? repeats : (elements - 1) * step + 1) > 32 || (size == 8 && elements > 1)) return 0;
        for (unsigned r = 0; r < repeats; r++)
            for (unsigned i = 0; i < 8 / size; i++)
                for (unsigned k = 0; k < elements && *status == XXEMUL_STATUS_OK; k++, at = (uint32_t)(at + size)) {
                    uint8_t *v = vfp_d(e, vd + r + k * step) + i * size;
                    *status = load ? xxemul_arm_guest_read_memory(e, at, v, size) : xxemul_arm_guest_write_memory(e, at, v, size);
                }
    } else {
        const unsigned scale = w >> 10 & 3, elements = (type & 3) + 1, all = scale == 3, size = all ? 1u << (w >> 6 & 3) : 1u << scale;
        const unsigned index = w >> (5 + scale) & (7 >> scale), step = all ? 1 + (w >> 5 & 1) : scale && w >> (4 + scale) & 1 ? 2 : 1;
        if (size == 8 || (all && !load) || vd + (elements - 1) * (all && elements == 1 ? 1 : step) > 31) return 0;
        for (unsigned k = 0; k < elements && *status == XXEMUL_STATUS_OK; k++, at = (uint32_t)(at + size)) {
            if (all) {
                uint8_t one[8];
                *status = xxemul_arm_guest_read_memory(e, at, one, size);
                if (*status != XXEMUL_STATUS_OK) break;
                for (unsigned r = 0; r < (elements == 1 ? step : 1); r++)
                    for (unsigned i = 0; i < 8; i += size) memcpy(vfp_d(e, vd + r + k * step) + i, one, size);
            } else {
                uint8_t *v = vfp_d(e, vd + k * step) + index * size;
                *status = load ? xxemul_arm_guest_read_memory(e, at, v, size) : xxemul_arm_guest_write_memory(e, at, v, size);
            }
        }
    }
    if (*status == XXEMUL_STATUS_OK && rm != 15) vfp_core_put(e, rn, base + (rm == 13 ? at - base : vfp_core(e, rm)));
    return 1;
}
static uint64_t simd_constant(unsigned mode, unsigned op, unsigned v)
{
    uint64_t r = 0;
    if (mode < 8) r = (uint64_t)v << (mode >> 1) * 8, r |= r << 32;
    else if (mode < 12) r = (uint64_t)v << (mode >> 1 & 1) * 8, r |= r << 16, r |= r << 32;
    else if (mode < 14) r = mode & 1 ? (uint64_t)v << 16 | 0xffff : (uint64_t)v << 8 | 0xff, r |= r << 32;
    else if (mode == 14 && !op)
        for (unsigned i = 0; i < 8; i++) r |= (uint64_t)v << i * 8;
    else if (mode == 14)
        for (unsigned i = 0; i < 8; i++) r |= (uint64_t)(v >> i & 1 ? 255 : 0) << i * 8;
    else r = fp_constant(v, 4), r |= r << 32;
    return r;
}
static int simd_data(xxemul *e, uint32_t w)
{
    if ((w & 0xfe000000u) != 0xf2000000u) return 0;
    const unsigned vd = (w >> 22 & 1) << 4 | (w >> 12 & 15), vn = (w >> 7 & 1) << 4 | (w >> 16 & 15), vm = (w >> 5 & 1) << 4 | (w & 15);
    const unsigned total = w >> 6 & 1 ? 16 : 8, code = w >> 20 & 3, size = 1u << code, opc = w >> 8 & 15;
    const int u = w >> 24 & 1;
    uint8_t n[16], m[16], d[16], out[16] = {0};
    unsigned written = total;
    int ok = 1;
    memcpy(n, vfp_d(e, vn), vn == 31 ? 8 : 16);
    memcpy(m, vfp_d(e, vm), vm == 31 ? 8 : 16);
    memcpy(d, vfp_d(e, vd), vd == 31 ? 8 : 16);
    if (!(w >> 23 & 1)) { /* Three registers of the same length */
        const unsigned op = opc << 1 | (w >> 4 & 1);
        if (total == 16 && (vd | vn | vm) & 1) return 0;
        if (op == 3) {
            const unsigned which = (unsigned)u << 2 | code;
            for (unsigned i = 0; i < total; i++)
                out[i] = which == 0   ? n[i] & m[i]
                         : which == 1 ? n[i] & ~m[i]
                         : which == 2 ? n[i] | m[i]
                         : which == 3 ? n[i] | ~m[i]
                         : which == 4 ? n[i] ^ m[i]
                         : which == 5 ? (uint8_t)((d[i] & n[i]) | (~d[i] & m[i]))
                         : which == 6 ? (uint8_t)((d[i] & ~m[i]) | (n[i] & m[i]))
                                      : (uint8_t)((d[i] & m[i]) | (n[i] & ~m[i]));
        } else if (op >= 25) {
            const unsigned high = code >> 1;
            if (code & 1) return 0;
            for (unsigned i = 0; i < total / 4; i++) {
                const double x = simd_get(n, i), y = simd_get(m, i);
                double r = 0;
                int compared = -1;
                if (u && (op == 30 || (op == 26 && !high))) { /* Pairwise */
                    const uint8_t *from = i ? m : n;
                    if (total == 16) return 0;
                    r = simd_binary(op == 26 ? 2 : high ? 5 : 4, simd_get(from, 0), simd_get(from, 1));
                } else if (op == 25 && !u) r = vfp_flush(fp_fused(high ? -x : x, y, simd_get(d, i), 4));
                else if (op == 26) r = simd_binary(u || high ? 3 : 2, x, y), r = u ? fabs(r) : r;
                else if (op == 27 && u && !high) r = simd_binary(0, x, y);
                else if (op == 27 && !u) r = simd_binary(0, x, y), r = simd_binary(2, simd_get(d, i), high ? -r : r);
                else if (op == 28 && (u || !high)) compared = !u ? x == y : high ? x > y : x >= y;
                else if (op == 29 && u) compared = high ? fabs(x) > fabs(y) : fabs(x) >= fabs(y);
                else if (op == 30) r = simd_binary(high ? 5 : 4, x, y);
                else return 0;
                if (compared >= 0) memset(out + i * 4, compared ? 255 : 0, 4);
                else fp_put(out, i, 4, r != r ? (double)NAN : r);
            }
        } else if (op == 23 || op == 20 || op == 21) {
            if (total == 16 || size == 8 || (op == 23 && u)) return 0;
            for (unsigned i = 0; i < 8 / size; i++) {
                const uint8_t *from = i < 4 / size ? n : m;
                const unsigned at = i % (4 / size) * 2;
                const uint64_t a = size == 4 ? fp_lane(i ? m : n, 0, 4, 0) : fp_lane(from, at, size, 0), b = size == 4 ? fp_lane(i ? m : n, 1, 4, 0) : fp_lane(from, at + 1, size, 0);
                arm_vector_put(out, i * size, size, op == 23 ? a + b : fp_lanes(op == 20 ? 12 : 13, u, a, b, 0, size, &ok));
            }
        } else if (op == 1 || op == 5) { /* Saturating */
            if (size == 8) return 0;
            for (unsigned i = 0; i < total / size; i++) {
                const int64_t a = (int64_t)fp_lane(n, i, size, !u), b = (int64_t)fp_lane(m, i, size, !u);
                arm_vector_put(out, i * size, size, simd_saturate(op == 1 ? a + b : a - b, size, !u));
            }
        } else {
            if (size == 8 && op != 8 && op != 16) return 0;
            for (unsigned i = 0; i < total / size; i++) {
                const uint64_t a = fp_lane(n, i, size, 0), b = fp_lane(m, i, size, 0);
                arm_vector_put(out, i * size, size, fp_lanes(op, u, op == 8 ? b : a, op == 8 ? a : b, fp_lane(d, i, size, 0), size, &ok));
            }
        }
    } else if (w >> 4 & 1) {
        if (!(w & 0x00380080u)) { /* A constant */
            const unsigned op = w >> 5 & 1;
            const uint64_t value = simd_constant(opc, op, (unsigned)u << 7 | (w >> 16 & 7) << 4 | (w & 15));
            if (total == 16 && vd & 1) return 0;
            for (unsigned i = 0; i < total; i += 8) {
                const uint64_t old = arm_vector_lane(d, i, 8);
                if (opc == 15 && op) return 0;
                arm_vector_put(out, i, 8, opc < 12 && opc & 1 ? (op ? old & ~value : old | value) : op && opc != 14 ? ~value : value);
            }
        } else { /* Shifts by a constant */
            const unsigned amount = (w >> 7 & 1) << 6 | (w >> 16 & 63), lane = amount >> 6 ? 8 : amount >> 5 ? 4 : amount >> 4 ? 2 : 1;
            const unsigned right = lane * 16 - amount, left = amount - lane * 8;
            if (opc == 8 || opc == 9) {
                if (lane == 8 || vm & 1) return 0;
                written = 8;
                for (unsigned i = 0; i < 8 / lane; i++) {
                    const int is_signed = opc == 8 || !u;
                    uint64_t a = fp_lane(m, i, lane * 2, is_signed);
                    if (total == 16) a += UINT64_C(1) << (right - 1);
                    a = is_signed ? (uint64_t)((int64_t)a >> right) : a >> right;
                    if (opc == 9 || u) {
                        if (lane == 4) return 0;
                        a = simd_saturate((int64_t)a, lane, opc == 9 && !u);
                    }
                    arm_vector_put(out, i * lane, lane, a);
                }
            } else if (opc == 10) {
                if (lane == 8 || total == 16 || vd & 1) return 0;
                written = 16;
                for (unsigned i = 0; i < 8 / lane; i++) arm_vector_put(out, i * lane * 2, lane * 2, fp_lane(m, i, lane, !u) << left);
            } else {
                if (total == 16 && (vd | vm) & 1) return 0;
                for (unsigned i = 0; i < total / lane; i++) {
                    const uint64_t a = fp_lane(m, i, lane, !u), c = fp_lane(d, i, lane, 0);
                    const uint64_t shifted = right >= 64 ? (u ? 0 : (uint64_t)((int64_t)a >> 63)) : u ? a >> right : (uint64_t)((int64_t)a >> right);
                    const uint64_t rounded = shifted + (a >> (right - 1) & 1);
                    uint64_t r;
                    if (opc == 0) r = shifted;
                    else if (opc == 1) r = c + shifted;
                    else if (opc == 2) r = rounded;
                    else if (opc == 3) r = c + rounded;
                    else if (opc == 5 && !u) r = a << left;
                    else if (opc == 5) r = (c & ~(UINT64_MAX << left)) | a << left;
                    else if (opc == 4 && u) r = right >= lane * 8 ? c : (c & ~((lane == 8 ? UINT64_MAX : (UINT64_C(1) << lane * 8) - 1) >> right)) | a >> right;
                    else return 0;
                    arm_vector_put(out, i * lane, lane, r);
                }
            }
        }
    } else if (code != 3 && !(w >> 6 & 1)) { /* Of different lengths */
        written = opc == 4 || opc == 6 ? 8 : 16;
        if (written == 16 && vd & 1) return 0;
        for (unsigned i = 0; i < 8 / size; i++) {
            if (written == 8) {
                const uint64_t a = fp_lane(n, i, size * 2, 0), b = fp_lane(m, i, size * 2, 0);
                arm_vector_put(out, i * size, size, ((opc == 4 ? a + b : a - b) + (u ? UINT64_C(1) << (size * 8 - 1) : 0)) >> size * 8);
                continue;
            }
            const uint64_t a = fp_lane(n, i, opc == 1 || opc == 3 ? size * 2 : size, !u), b = fp_lane(m, i, size, !u), c = fp_lane(d, i, size * 2, 0);
            const uint64_t apart = (u ? a > b : (int64_t)a > (int64_t)b) ? a - b : b - a;
            arm_vector_put(out, i * size * 2, size * 2, opc < 2 ? a + b : opc < 4 ? a - b : opc == 5 ? c + apart : opc == 7 ? apart : opc == 8 ? c + a * b : opc == 10 ? c - a * b : a * b);
        }
        if (opc == 9 || opc == 11 || opc > 12) return 0;
    } else if (code != 3) { /* By an element */
        const unsigned at = size == 2 ? (w >> 5 & 1) << 1 | (w >> 3 & 1) : w >> 5 & 1;
        const uint8_t *element = vfp_d(e, size == 2 ? w & 7 : w & 15);
        const int wide = (opc & 3) == 2;
        const unsigned length = wide ? 8 : u ? 16 : 8;
        if (size == 1) return 0;
        written = wide ? 16 : length;
        if (written == 16 && vd & 1) return 0;
        if (opc == 1 || opc == 5 || opc == 9) {
            if (size != 4) return 0;
            for (unsigned i = 0; i < length / 4; i++) {
                const double r = simd_binary(0, simd_get(n, i), simd_get(element, at));
                fp_put(out, i, 4, opc == 9 ? r : simd_binary(2, simd_get(d, i), opc == 5 ? -r : r));
            }
        } else if (opc == 0 || opc == 4 || opc == 8 || opc == 2 || opc == 6 || opc == 10) {
            const unsigned result = wide ? size * 2 : size;
            for (unsigned i = 0; i < length / size; i++) {
                const uint64_t a = fp_lane(n, i, size, wide && !u), b = fp_lane(element, at, size, wide && !u), c = fp_lane(d, i, result, 0);
                arm_vector_put(out, i * result, result, opc >= 8 ? a * b : opc < 4 ? c + a * b : c - a * b);
            }
        } else return 0;
    } else if (!u) { /* VEXT */
        if (opc >= total) return 0;
        for (unsigned i = 0; i < total; i++) out[i] = i + opc < total ? n[i + opc] : m[i + opc - total];
    } else if (!(w >> 11 & 1)) { /* Two registers, miscellaneous */
        const unsigned group = w >> 16 & 3, op = w >> 7 & 15, lane = 1u << (w >> 18 & 3), count = total / lane;
        if (group == 0) {
            if (op <= 2) {
                const unsigned whole = 8u >> op;
                if (lane >= whole) return 0;
                for (unsigned i = 0; i < total; i += lane) memcpy(out + (i / whole * whole + whole - lane - i % whole), m + i, lane);
            } else if ((op & 6) == 4) { /* VPADDL, VPADAL */
                if (lane == 8) return 0;
                for (unsigned i = 0; i < count / 2; i++)
                    arm_vector_put(out, i * lane * 2, lane * 2, fp_lane(m, i * 2, lane, !(op & 1)) + fp_lane(m, i * 2 + 1, lane, !(op & 1)) + (op & 8 ? fp_lane(d, i, lane * 2, 0) : 0));
            } else if (op == 9)
                for (unsigned i = 0; i < count; i++) {
                    const uint64_t a = fp_lane(m, i, lane, 0);
                    unsigned zeros = 0;
                    while (zeros < lane * 8 && !(a >> (lane * 8 - 1 - zeros) & 1)) zeros++;
                    arm_vector_put(out, i * lane, lane, zeros);
                }
            else if (op == 10) for (unsigned i = 0; i < total; i++) for (unsigned k = 0; k < 8; k++) out[i] = (uint8_t)(out[i] + (m[i] >> k & 1));
            else if (op == 11) for (unsigned i = 0; i < total; i++) out[i] = (uint8_t)~m[i];
            else return 0;
        } else if (group == 1) {
            const unsigned which = op & 7;
            if (op & 8 && lane != 4) return 0;
            for (unsigned i = 0; i < count; i++) {
                if (which == 5) return 0;
                if (op & 8) {
                    const double x = simd_get(m, i);
                    if (which >= 6) memcpy(out + i * 4, m + i * 4, 4), out[i * 4 + 3] = which == 7 ? out[i * 4 + 3] ^ 0x80 : out[i * 4 + 3] & 0x7f;
                    else memset(out + i * 4, (which == 0 ? x > 0 : which == 1 ? x >= 0 : which == 2 ? x == 0 : which == 3 ? x <= 0 : x < 0) ? 255 : 0, 4);
                } else {
                    const int64_t x = (int64_t)fp_lane(m, i, lane, 1);
                    arm_vector_put(out, i * lane, lane,
                                   which == 7   ? 0 - (uint64_t)x
                                   : which == 6 ? (x < 0 ? 0 - (uint64_t)x : (uint64_t)x)
                                   : (which == 0 ? x > 0 : which == 1 ? x >= 0 : which == 2 ? x == 0 : which == 3 ? x <= 0 : x < 0) ? UINT64_MAX
                                                                                                                                      : 0);
                }
            }
        } else if (group == 2 && op < 4) { /* VSWP, VTRN, VUZP, VZIP change both */
            uint8_t other[16];
            if (total == 16 && (vd | vm) & 1) return 0;
            if (op && lane == 8) return 0;
            for (unsigned i = 0; i < count; i++) {
                const unsigned from[2] = {op == 0 ? count + i : op == 1 ? (i & 1 ? count + i - 1 : i) : op == 2 ? i * 2 : i / 2 + (i & 1 ? count : 0),
                                          op == 0 ? i : op == 1 ? (i & 1 ? count + i : i + 1) : op == 2 ? i * 2 + 1 : count / 2 + i / 2 + (i & 1 ? count : 0)};
                for (unsigned k = 0; k < 2; k++) memcpy((k ? other : out) + i * lane, from[k] < count ? d + from[k] * lane : m + (from[k] - count) * lane, lane);
            }
            memcpy(vfp_d(e, vm), other, total);
        } else if (group == 2 && (op == 4 || op == 5)) { /* VMOVN, VQMOVN */
            if (lane == 8) return 0;
            written = 8;
            for (unsigned i = 0; i < 8 / lane; i++) {
                const int is_signed = op == 4 || total == 8;
                uint64_t a = fp_lane(m, i, lane * 2, is_signed);
                if (op == 5 || total == 16) {
                    if (lane == 4) return 0;
                    a = simd_saturate((int64_t)a, lane, op == 5 && total == 8);
                }
                arm_vector_put(out, i * lane, lane, a);
            }
        } else if (group == 2 && op == 6 && total == 8) { /* VSHLL by the size */
            if (lane == 8) return 0;
            written = 16;
            for (unsigned i = 0; i < 8 / lane; i++) arm_vector_put(out, i * lane * 2, lane * 2, fp_lane(m, i, lane, 0) << lane * 8);
        } else if (group == 3 && op >= 12 && lane == 4) {
            for (unsigned i = 0; i < count; i++)
                if (op < 14) fp_from_integer(out, i, 4, fp_lane(m, i, 4, op == 12), op == 12, 0);
                else arm_vector_put(out, i * 4, 4, fp_to_integer(simd_get(m, i), 32, op == 14, 3));
        } else return 0;
    } else if (!(w >> 10 & 1)) { /* VTBL, VTBX */
        const unsigned bytes = ((w >> 8 & 3) + 1) * 8;
        if (vn * 8 + bytes > 256) return 0;
        written = 8;
        for (unsigned i = 0; i < 8; i++) out[i] = m[i] < bytes ? vfp_d(e, vn)[m[i]] : w >> 6 & 1 ? d[i] : 0;
    } else if ((w >> 7 & 31) == 24) { /* VDUP */
        const unsigned index = w >> 16 & 15, lane = index & 1 ? 1 : index & 2 ? 2 : 4;
        if (!(index & 7)) return 0;
        for (unsigned i = 0; i < total; i += lane) memcpy(out + i, m + index / (lane * 2) * lane, lane);
    } else return 0;
    if (!ok || vd * 8 + written > 256) return 0;
    memcpy(vfp_d(e, vd), out, written);
    return 1;
}
/* Core instructions the decoder names but the integer path does not run. */
static int arm32_core(xxemul *e, uint32_t w, uint64_t pc, xxemul_status *status)
{
    const int thumb = e->mode == XXEMUL_MODE_ARM_T32;
    unsigned rn, rm, rd, ra;
    int64_t product;
    *status = XXEMUL_STATUS_OK;
    if (thumb && (w & 0xfff0ffe0u) == 0xe8d0f000u) { /* TBB, TBH */
        const unsigned half = w >> 4 & 1;
        uint64_t entry;
        rn = w >> 16 & 15, rm = w & 15;
        *status = xxemul_arm_guest_load_integer(e, (uint32_t)((rn == 15 ? pc + 4 : vfp_core(e, rn)) + (vfp_core(e, rm) << half)), half ? 2 : 1, &entry);
        if (*status == XXEMUL_STATUS_OK) e->arm.pc = (uint32_t)(pc + 4 + entry * 2);
        return 1;
    }
    if (thumb ? (w & 0xff80f0c0u) == 0xfa00f080u : (w & 0x0f8003f0u) == 0x06800070u) { /* Extend and add */
        const unsigned op = w >> 20 & 7, turn = (thumb ? w >> 4 & 3 : w >> 10 & 3) * 8;
        rn = w >> 16 & 15, rm = w & 15, rd = thumb ? w >> 8 & 15 : w >> 12 & 15;
        const uint32_t x = (uint32_t)vfp_core(e, rm), v = turn ? x >> turn | x << (32 - turn) : x;
        const int wide = thumb ? op < 2 : (op & 3) == 3, is_signed = thumb ? !(op & 1) : !(op >> 2);
        if (thumb ? op > 5 || op == 2 || op == 3 : (op & 3) < 2) return 0;
        /* Not a choice of casts: MSVC 19.44 /O2 made SXTAH add the zero extended half of it. */
        const uint32_t top = wide ? 0x8000u : 0x80u, low = v & (top * 2 - 1), part = is_signed ? (low ^ top) - top : low;
        vfp_core_put(e, rd, (rn == 15 ? 0 : vfp_core(e, rn)) + part);
        return 1;
    }
    if (thumb ? (w & 0xfff000c0u) == 0xfb100000u : (w & 0x0ff00090u) == 0x01000080u || (w & 0x0ff0f090u) == 0x01600080u) { /* SMLAxy, SMULxy */
        const int high_n = w >> 5 & 1, high_m = thumb ? w >> 4 & 1 : w >> 6 & 1;
        rn = thumb ? w >> 16 & 15 : w & 15, rm = thumb ? w & 15 : w >> 8 & 15, rd = thumb ? w >> 8 & 15 : w >> 16 & 15, ra = w >> 12 & 15;
        product = (int64_t)(int16_t)(vfp_core(e, rn) >> (high_n * 16)) * (int16_t)(vfp_core(e, rm) >> (high_m * 16));
        if (thumb) product = (int64_t)(int16_t)(vfp_core(e, rn) >> ((w >> 5 & 1) * 16)) * (int16_t)(vfp_core(e, rm) >> ((w >> 4 & 1) * 16));
        if (thumb ? ra != 15 : !(w >> 21 & 3)) product += (int64_t)vfp_core(e, ra);
        vfp_core_put(e, rd, (uint64_t)product);
        return 1;
    }
    if (thumb ? (w & 0xfff000e0u) == 0xfb500000u || (w & 0xfff000e0u) == 0xfb600000u : (w & 0x0ff00090u) == 0x07500010u && (w >> 5 & 3) != 1 && (w >> 5 & 3) != 2) { /* SMMUL, SMMLA, SMMLS */
        const int minus = thumb ? w >> 21 & 1 : w >> 6 & 1, rounded = thumb ? w >> 4 & 1 : w >> 5 & 1;
        rn = thumb ? w >> 16 & 15 : w & 15, rm = thumb ? w & 15 : w >> 8 & 15, rd = thumb ? w >> 8 & 15 : w >> 16 & 15, ra = w >> 12 & 15;
        product = (int64_t)(int32_t)vfp_core(e, rn) * (int32_t)vfp_core(e, rm);
        uint64_t sum = ra == 15 && !minus ? 0 : vfp_core(e, ra) << 32;
        sum = minus ? sum - (uint64_t)product : sum + (uint64_t)product;
        if (rounded) sum += UINT64_C(0x80000000);
        vfp_core_put(e, rd, sum >> 32);
        return 1;
    }
    if (thumb ? (w & 0xffd000f0u) == 0xfbc00000u || (w & 0xfff000f0u) == 0xfbe00060u : (w & 0x0fb000f0u) == 0x00a00090u || (w & 0x0ff000f0u) == 0x00400090u) { /* SMLAL, UMLAL, UMAAL */
        const int both = thumb ? (w >> 4 & 15) == 6 : (w >> 20 & 15) == 4, is_signed = thumb ? !(w >> 21 & 1) : w >> 22 & 1 && !both;
        const unsigned low = w >> 12 & 15, high = thumb ? w >> 8 & 15 : w >> 16 & 15;
        rn = thumb ? w >> 16 & 15 : w & 15, rm = thumb ? w & 15 : w >> 8 & 15;
        const uint64_t a = vfp_core(e, rn), b = vfp_core(e, rm), c = vfp_core(e, low) | vfp_core(e, high) << 32;
        const uint64_t sum = both ? a * b + (uint32_t)c + (c >> 32) : c + (is_signed ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : a * b);
        vfp_core_put(e, low, sum), vfp_core_put(e, high, sum >> 32);
        if (!thumb && w >> 20 & 1) e->arm.pstate = (e->arm.pstate & UINT32_C(0x3fffffff)) | (sum >> 63 ? UINT32_C(0x80000000) : 0) | (sum ? 0 : UINT32_C(0x40000000));
        return 1;
    }
    if (thumb ? (w & 0xfff08010u) == 0xeac00000u : (w & 0x0ff00030u) == 0x06800010u) { /* PKH */
        const unsigned amount = thumb ? (w >> 10 & 28) | (w >> 6 & 3) : w >> 7 & 31;
        const int top = thumb ? w >> 5 & 1 : w >> 6 & 1;
        rn = w >> 16 & 15, rm = w & 15, rd = thumb ? w >> 8 & 15 : w >> 12 & 15;
        const uint32_t x = (uint32_t)vfp_core(e, rm), y = (uint32_t)vfp_core(e, rn), v = top ? (uint32_t)((int32_t)x >> (amount ? amount : 31)) : x << amount;
        vfp_core_put(e, rd, top ? (y & 0xffff0000u) | (v & 0xffff) : (v & 0xffff0000u) | (y & 0xffff));
        return 1;
    }
    if (thumb ? (w & 0xff408020u) == 0xf3000000u && (w >> 20 & 15) != 1 : (w & 0x0fa00030u) == 0x06a00010u) { /* SSAT, USAT */
        const int is_unsigned = thumb ? w >> 23 & 1 : w >> 22 & 1, right = thumb ? w >> 21 & 1 : w >> 6 & 1;
        const unsigned amount = thumb ? (w >> 10 & 28) | (w >> 6 & 3) : w >> 7 & 31, bits = thumb ? w & 31 : w >> 16 & 31;
        rn = thumb ? w >> 16 & 15 : w & 15, rd = thumb ? w >> 8 & 15 : w >> 12 & 15;
        const int32_t x = (int32_t)vfp_core(e, rn);
        const int64_t v = right ? x >> (amount ? amount : 31) : (int32_t)((uint32_t)x << amount);
        const int64_t top = is_unsigned ? (INT64_C(1) << bits) - 1 : (INT64_C(1) << bits) - 1, least = is_unsigned ? 0 : -top - 1;
        if (thumb && w & 0x04000000u) return 0;
        if (v > top || v < least) e->arm.pstate |= UINT32_C(1) << 27;
        vfp_core_put(e, rd, (uint64_t)(v > top ? top : v < least ? least : v));
        return 1;
    }
    if (thumb ? (w & 0xfff0ff00u) == 0xf3b08f00u : (w & 0xfff0ff00u) == 0xf570f000u) return 1; /* DMB, DSB, ISB */
    return 0;
}
/* 0: not one of these. */
static int xxemul_arm_vfp(xxemul *e, uint64_t pc, xxemul_status *status)
{
    uint8_t b[4];
    uint32_t w;
    if (xxemul_read_memory(e, pc, b, 4) != XXEMUL_STATUS_OK) return 0;
    if (e->mode == XXEMUL_MODE_ARM_T32) {
        w = (uint32_t)b[1] << 24 | (uint32_t)b[0] << 16 | (uint32_t)b[3] << 8 | b[2];
        if (w >> 29 != 7 || !(w >> 27 & 3)) return 0;
        if (arm32_core(e, w, pc, status)) return 1;
        if ((w >> 24 & 0xef) == 0xef) w = (w & 0x00ffffffu) | 0xf2000000u | (w >> 28 & 1) << 24;
        else if (w >> 24 == 0xf9) w = (w & 0x00ffffffu) | 0xf4000000u;
        else if (w >> 28 != 0xe) return 0;
    } else w = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    if (e->mode == XXEMUL_MODE_ARM_A32 && arm32_core(e, w, pc, status)) return 1;
    if (w >> 28 == 15) {
        if (simd_memory(e, w, status)) return 1;
        if (!simd_data(e, w)) return 0;
    } else {
        if ((w >> 25 & 7) != 6 && (w >> 24 & 15) != 14) return 0;
        if (!vfp_transfer(e, w)) {
            if (vfp_memory(e, w, pc, status)) return 1;
            if (!vfp_data(e, w)) return 0;
        }
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}
#endif
