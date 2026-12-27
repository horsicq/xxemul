/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* A32 and T32 load-exclusive and store-exclusive, barriers and the thread
 * pointers, included by xxemul_arm.c. The reservation is the one of
 * xxemul_arm64_atomic.inc: a store succeeds if its address is the one reserved
 * last and the memory still holds what was read. */

static int xxemul_arm32_exclusive(xxemul *emulator, unsigned load, unsigned size, unsigned n, unsigned t, unsigned t2, unsigned d, uint32_t offset,
                                  xxemul_status *status)
{
    const uint32_t address = (uint32_t)emulator->arm.gpr[n] + offset;
    uint8_t bytes[8];
    uint64_t value = 0;
    unsigned i;
    if (address % size) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    *status = xxemul_read_memory(emulator, address, bytes, size);
    if (*status != XXEMUL_STATUS_OK) return 1;
    for (i = 0; i < size; ++i) value |= (uint64_t)bytes[i] << (8u * i);
    if (load) {
        emulator->arm.gpr[t] = (uint32_t)value;
        if (size == 8u) emulator->arm.gpr[t2] = value >> 32;
        emulator->arm_exclusive_address = address;
        emulator->arm_exclusive_value[0] = value;
        emulator->arm_exclusive_size = size;
        return 1;
    }
    i = emulator->arm_exclusive_size == size && emulator->arm_exclusive_address == address && emulator->arm_exclusive_value[0] == value;
    emulator->arm_exclusive_size = 0u;
    if (i) {
        value = (uint32_t)emulator->arm.gpr[t] | (size == 8u ? emulator->arm.gpr[t2] << 32 : 0u);
        for (n = 0; n < size; ++n) bytes[n] = (uint8_t)(value >> (8u * n));
        *status = xxemul_write_memory(emulator, address, bytes, size);
        if (*status != XXEMUL_STATUS_OK) return 1;
    }
    emulator->arm.gpr[d] = !i;
    return 1;
}

/* SMLA<x><y> 0, SMLAW<y> 1, SMULW<y> 2, SMLAL<x><y> 3, SMUL<x><y> 4: d and a
 * are the high and low halves for SMLAL. */
static int xxemul_arm32_halfwords(xxemul *emulator, unsigned op, unsigned d, unsigned a, unsigned n, unsigned m, unsigned x, unsigned y, xxemul_status *status)
{
    uint64_t *g = emulator->arm.gpr;
    const int64_t right = (int16_t)((uint32_t)g[m] >> (y ? 16u : 0u));
    int64_t value = op == 1u || op == 2u ? ((int64_t)(int32_t)g[n] * right) >> 16 : (int16_t)((uint32_t)g[n] >> (x ? 16u : 0u)) * right;
    if (d == 15u || n == 15u || m == 15u || ((op == 0u || op == 1u || op == 3u) && a == 15u) || (op == 3u && a == d)) return 0;
    if (op == 3u) {
        const uint64_t sum = ((uint64_t)(uint32_t)g[d] << 32 | (uint32_t)g[a]) + (uint64_t)value;
        g[a] = (uint32_t)sum;
        g[d] = sum >> 32;
    } else {
        if (op < 2u) {
            value += (int32_t)g[a];
            if (value != (int32_t)value) emulator->arm.pstate |= UINT32_C(1) << 27; /* Q */
        }
        g[d] = (uint32_t)value;
    }
    *status = XXEMUL_STATUS_OK;
    return 1;
}

static int xxemul_arm32_system(xxemul *emulator, uint64_t pc, unsigned length, xxemul_status *status)
{
    uint8_t b[4];
    uint32_t w;
    if (length != 4u || xxemul_read_memory(emulator, pc, b, 4u) != XXEMUL_STATUS_OK) return 0;
    if (emulator->mode == XXEMUL_MODE_ARM_A32) {
        static const uint8_t sizes[4] = {4u, 8u, 1u, 2u};
        w = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        if (w == UINT32_C(0xf57ff01f)) goto clear;
        if ((w & UINT32_C(0xffffffc0)) == UINT32_C(0xf57ff040) && (w & 0x30u) != 0x30u) goto done; /* DSB, DMB, ISB */
        if (w >> 28 == 15u) return 0;
        if ((w & UINT32_C(0x0f900090)) == UINT32_C(0x01000080)) {
            const unsigned kind = (w >> 21) & 3u, x = (w >> 5) & 1u, a = (w >> 12) & 15u;
            if (a && (kind == 3u || (kind == 1u && x))) return 0;
            return xxemul_arm32_halfwords(emulator, kind == 0u ? 0u : kind == 1u ? 1u + x : kind == 2u ? 3u : 4u, (w >> 16) & 15u, a, w & 15u, (w >> 8) & 15u, x, (w >> 6) & 1u, status);
        }
        if ((w & UINT32_C(0x0f800ff0)) == UINT32_C(0x01800f90)) {
            const unsigned load = (w >> 20) & 1u, size = sizes[(w >> 21) & 3u], n = (w >> 16) & 15u, d = (w >> 12) & 15u, t = w & 15u;
            if (n == 15u || d == 15u || (load ? t != 15u || (size == 8u && ((d & 1u) || d == 14u)) : t == 15u || d == n || d == t || (size == 8u && ((t & 1u) || t == 14u || d == t + 1u)))) return 0;
            return xxemul_arm32_exclusive(emulator, load, size, n, load ? d : t, (load ? d : t) + 1u, d, 0u, status);
        }
        w &= UINT32_C(0x0fffffff);
    } else {
        w = (uint32_t)b[0] << 16 | (uint32_t)b[1] << 24 | b[2] | (uint32_t)b[3] << 8;
        if (w == UINT32_C(0xf3bf8f2f)) goto clear;
        if ((w & UINT32_C(0xffffffc0)) == UINT32_C(0xf3bf8f40) && (w & 0x30u) != 0x30u) goto done;
        if ((w & UINT32_C(0xffe00000)) == UINT32_C(0xe8400000)) {
            const unsigned load = (w >> 20) & 1u, n = (w >> 16) & 15u, t = (w >> 12) & 15u, d = (w >> 8) & 15u;
            if (n == 15u || t == 13u || t == 15u || (load ? d != 15u : d == 13u || d == 15u || d == n || d == t)) return 0;
            return xxemul_arm32_exclusive(emulator, load, 4u, n, t, 0u, d, (w & 0xffu) * 4u, status);
        }
        if ((w & UINT32_C(0xffe000c0)) == UINT32_C(0xe8c00040)) {
            const unsigned load = (w >> 20) & 1u, n = (w >> 16) & 15u, t = (w >> 12) & 15u, t2 = (w >> 8) & 15u, d = w & 15u, op = (w >> 4) & 3u;
            if (op == 2u || n == 15u || t == 13u || t == 15u || (op == 3u ? t2 == 13u || t2 == 15u : t2 != 15u) || (load ? d != 15u || t == t2 : d == 13u || d == 15u || d == n || d == t || d == t2)) return 0;
            return xxemul_arm32_exclusive(emulator, load, op == 3u ? 8u : op + 1u, n, t, t2, d, 0u, status);
        }
        if ((w & UINT32_C(0xfff000c0)) == UINT32_C(0xfb100000) || (w & UINT32_C(0xfff000e0)) == UINT32_C(0xfb300000) || (w & UINT32_C(0xfff000c0)) == UINT32_C(0xfbc00080)) {
            const unsigned a = (w >> 12) & 15u, word = (w >> 20) & 15u, d = (w >> 8) & 15u;
            return xxemul_arm32_halfwords(emulator, word == 12u ? 3u : word == 1u ? (a == 15u ? 4u : 0u) : a == 15u ? 2u : 1u, d, a, (w >> 16) & 15u, w & 15u, (w >> 5) & 1u, (w >> 4) & 1u, status);
        }
        if (w >> 28 != 14u) return 0;
        w &= UINT32_C(0x0fffffff);
    }
    /* MRC p15, 0, Rt, c13, c0, 2 or 3: the thread pointers, one here. MCR sets the first. */
    if (emulator->linux_process != NULL && ((w & UINT32_C(0x0fff0fdf)) == UINT32_C(0x0e1d0f50) || (w & UINT32_C(0x0fff0fff)) == UINT32_C(0x0e0d0f50))) {
        const unsigned t = (w >> 12) & 15u;
        if (t == 15u) return 0;
        if (w & UINT32_C(0x00100000)) emulator->arm.gpr[t] = emulator->arm_thread_pointer_valid ? (uint32_t)emulator->arm_thread_pointer : 0u;
        else {
            emulator->arm_thread_pointer = (uint32_t)emulator->arm.gpr[t];
            emulator->arm_thread_pointer_valid = 1u;
        }
        goto done;
    }
    return 0;
clear:
    emulator->arm_exclusive_size = 0u;
done:
    *status = XXEMUL_STATUS_OK;
    return 1;
}
