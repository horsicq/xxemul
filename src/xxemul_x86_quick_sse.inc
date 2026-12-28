/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The block builder selects operand widths, memory forms and alignment
 * checks. Keep the memory validation and code-write checks of the flat loop. */

#define XXEMUL_QX_DEST (emulator->x86.xmm[fast->condition])
#define XXEMUL_QX_SRC (emulator->x86.xmm[fast->stack_size])
#define XXEMUL_QX_DATA(bytes, allowed) \
    XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, bytes, allowed)
#define XXEMUL_QX_LOAD(bytes) \
    data = XXEMUL_QX_DATA(bytes, 0x66u); \
    if (data == NULL) goto stopped
#define XXEMUL_QX_ALIGNED_DATA(allowed) \
    address = xxemul_x86_quick_address(gpr, fast) & address_mask; \
    if ((address & 15u) != 0u) goto stopped; \
    data = XXEMUL_FLAT_DATA(emulator, view, address, 16u, allowed); \
    if (data == NULL) goto stopped
/* See xxemul_x86_rounds_to_nearest(). The low six bits of MXCSR only record
 * past exceptions; they do not change how anything is computed. */
#define XXEMUL_QX_DEFAULT_MXCSR() \
    if (!default_mxcsr) goto stopped

/* A scalar register move preserves its upper bytes. A memory load zeros
 * them. Read each register source before writing, including self-moves. */
case XXEMUL_FAST_QUICK_XMM_MOVE_4:
    xxemul_x86_fast_store(XXEMUL_QX_DEST, xxemul_x86_fast_load(XXEMUL_QX_SRC, 4u), 4u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_MOVE_8:
    xxemul_x86_fast_store(XXEMUL_QX_DEST, xxemul_x86_fast_load(XXEMUL_QX_SRC, 8u), 8u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_MOVE_PADDD:
case XXEMUL_FAST_QUICK_XMM_MOVE_16: {
    uint64_t low, high;
    memcpy(&low, XXEMUL_QX_SRC, 8u);
    memcpy(&high, XXEMUL_QX_SRC + 8u, 8u);
    memcpy(XXEMUL_QX_DEST, &low, 8u);
    memcpy(XXEMUL_QX_DEST + 8u, &high, 8u);
    if (fast->kind == XXEMUL_FAST_QUICK_XMM_MOVE_PADDD) goto xmm_second_add;
    goto finished;
}
case XXEMUL_FAST_QUICK_XMM_MAXSS_CHAIN:
    if (last - fast >= 8 && default_mxcsr) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        if (address <= address_mask - 15u) data = XXEMUL_FLAT_DATA(emulator, view, address, 16u, 0x66u);
        if (data != NULL) {
            float maximum;
            memcpy(&maximum, emulator->x86.xmm[fast[1].stack_size], 4u);
            maximum = xxemul_x86_xmm_maxss_loaded(XXEMUL_QX_DEST, data, maximum);
            maximum = xxemul_x86_xmm_maxss_loaded(emulator->x86.xmm[fast[2].condition], data + 4u, maximum);
            maximum = xxemul_x86_xmm_maxss_loaded(emulator->x86.xmm[fast[4].condition], data + 8u, maximum);
            (void)xxemul_x86_xmm_maxss_loaded(emulator->x86.xmm[fast[6].condition], data + 12u, maximum);
            fast += 7;
            goto finished;
        }
    }
    /* A fault in a later lane must leave the preceding instructions retired. */
    /* fall through */
case XXEMUL_FAST_QUICK_XMM_LOAD_MAXSS:
case XXEMUL_FAST_QUICK_XMM_LOAD_4:
    XXEMUL_QX_LOAD(4u);
    xxemul_x86_fast_store(XXEMUL_QX_DEST, xxemul_x86_fast_load(data, 4u), 8u);
    memset(XXEMUL_QX_DEST + 8u, 0, 8u);
    if (fast->kind != XXEMUL_FAST_QUICK_XMM_LOAD_4 && fast + 1 != last) {
        ++fast;
        XXEMUL_QX_DEFAULT_MXCSR();
        xxemul_x86_xmm_maxss(XXEMUL_QX_DEST, XXEMUL_QX_SRC);
    }
    goto finished;
case XXEMUL_FAST_QUICK_XMM_LOAD_8:
    XXEMUL_QX_LOAD(8u);
    memcpy(XXEMUL_QX_DEST, data, 8u);
    memset(XXEMUL_QX_DEST + 8u, 0, 8u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_LOAD_16:
    XXEMUL_QX_LOAD(16u);
    memcpy(XXEMUL_QX_DEST, data, 16u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_LOAD_PAIR_16:
    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
    if (fast->address_size && (address & 15u) != 0u) goto stopped;
    if (fast + 1 != last && address <= address_mask - 31u) {
        data = XXEMUL_FLAT_DATA(emulator, view, address, 32u, 0x66u);
        if (data != NULL) {
            memcpy(XXEMUL_QX_DEST, data, 16u);
            ++fast;
            memcpy(XXEMUL_QX_DEST, data + 16u, 16u);
            goto finished;
        }
    }
    /* The narrower lookup still permits the first instruction to finish. */
    data = XXEMUL_FLAT_DATA(emulator, view, address, 16u, 0x66u);
    if (data == NULL) goto stopped;
    memcpy(XXEMUL_QX_DEST, data, 16u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_ALIGNED_LOAD:
    XXEMUL_QX_ALIGNED_DATA(0x66u);
    memcpy(XXEMUL_QX_DEST, data, 16u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_STORE_4:
    data = XXEMUL_QX_DATA(4u, 0x44u);
    if (data == NULL) goto stopped;
    memcpy(data, XXEMUL_QX_SRC, 4u);
    goto xmm_written;
case XXEMUL_FAST_QUICK_XMM_STORE_8:
    data = XXEMUL_QX_DATA(8u, 0x44u);
    if (data == NULL) goto stopped;
    memcpy(data, XXEMUL_QX_SRC, 8u);
    goto xmm_written;
case XXEMUL_FAST_QUICK_XMM_STORE_16:
    data = XXEMUL_QX_DATA(16u, 0x44u);
    if (data == NULL) goto stopped;
    memcpy(data, XXEMUL_QX_SRC, 16u);
    goto xmm_written;
case XXEMUL_FAST_QUICK_XMM_STORE_PAIR_16:
    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
    if (fast->address_size && (address & 15u) != 0u) goto stopped;
    if (fast + 1 != last && address <= address_mask - 31u) {
        data = XXEMUL_FLAT_DATA(emulator, view, address, 32u, 0x44u);
        /* A store to the running block must refetch its successor. */
        if (data != NULL && !xxemul_x86_block_holds(block, here, data)) {
            memcpy(data, XXEMUL_QX_SRC, 16u);
            ++fast;
            data += 16u;
            memcpy(data, XXEMUL_QX_SRC, 16u);
            goto xmm_written;
        }
    }
    data = XXEMUL_FLAT_DATA(emulator, view, address, 16u, 0x44u);
    if (data == NULL) goto stopped;
    memcpy(data, XXEMUL_QX_SRC, 16u);
    goto xmm_written;
case XXEMUL_FAST_QUICK_XMM_ALIGNED_STORE:
    XXEMUL_QX_ALIGNED_DATA(0x44u);
    memcpy(data, XXEMUL_QX_SRC, 16u);
xmm_written:
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    goto finished;

/* Both labels share the operation. Only the memory label resolves an
 * address, and scalar loads accept every alignment. */
#define XXEMUL_QX_SOURCE(name, bytes) \
case XXEMUL_FAST_QUICK_XMM_##name##_MEM: \
    XXEMUL_QX_LOAD(bytes); \
    goto xmm_##name; \
case XXEMUL_FAST_QUICK_XMM_##name: \
    data = XXEMUL_QX_SRC; \
xmm_##name:

#define XXEMUL_QX_NAN_NONE(bits)
#define XXEMUL_QX_NAN_4(bits) \
    if (((bits) & UINT32_C(0x7fffffff)) > UINT32_C(0x7f800000)) goto stopped
#define XXEMUL_QX_NAN_8(bits) \
    if (((bits) & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7ff0000000000000)) goto stopped

/* Host compilers can commute addition and multiplication. Leave NaN
 * sources to the general interpreter to retain its operand priority. */
#define XXEMUL_QX_ARITH(name, op, single, bytes, nan) \
    XXEMUL_QX_SOURCE(name, bytes) \
    XXEMUL_QX_DEFAULT_MXCSR(); \
    right = xxemul_x86_fast_load(data, bytes); \
    nan(right); \
    xxemul_packed128_scalar(XXEMUL_PACKED128_SCALAR_##op, single, XXEMUL_QX_DEST, right); \
    goto finished

XXEMUL_QX_ARITH(ADDSS, ADD, 1, 4u, XXEMUL_QX_NAN_4);
XXEMUL_QX_ARITH(SUBSS, SUB, 1, 4u, XXEMUL_QX_NAN_NONE);
XXEMUL_QX_ARITH(MULSS, MUL, 1, 4u, XXEMUL_QX_NAN_4);
XXEMUL_QX_ARITH(DIVSS, DIV, 1, 4u, XXEMUL_QX_NAN_NONE);
XXEMUL_QX_ARITH(ADDSD, ADD, 0, 8u, XXEMUL_QX_NAN_8);
XXEMUL_QX_ARITH(SUBSD, SUB, 0, 8u, XXEMUL_QX_NAN_NONE);
XXEMUL_QX_ARITH(MULSD, MUL, 0, 8u, XXEMUL_QX_NAN_8);
XXEMUL_QX_ARITH(DIVSD, DIV, 0, 8u, XXEMUL_QX_NAN_NONE);

XXEMUL_QX_ARITH(MINSS, MIN, 1, 4u, XXEMUL_QX_NAN_NONE);
XXEMUL_QX_ARITH(MAXSD, MAX, 0, 8u, XXEMUL_QX_NAN_NONE);
XXEMUL_QX_ARITH(MINSD, MIN, 0, 8u, XXEMUL_QX_NAN_NONE);
#undef XXEMUL_QX_ARITH
XXEMUL_QX_SOURCE(MAXSS, 4u)
    XXEMUL_QX_DEFAULT_MXCSR();
    xxemul_x86_xmm_maxss(XXEMUL_QX_DEST, data);
    goto finished;
#undef XXEMUL_QX_NAN_8
#undef XXEMUL_QX_NAN_4
#undef XXEMUL_QX_NAN_NONE

/* The old register path copies into a native-order bit container. */
#define XXEMUL_QX_SQRT(name, bytes) \
case XXEMUL_FAST_QUICK_XMM_##name##_MEM: \
    XXEMUL_QX_LOAD(bytes); \
    right = xxemul_x86_fast_load(data, bytes); \
    goto xmm_##name; \
case XXEMUL_FAST_QUICK_XMM_##name: \
    right = 0u; \
    memcpy(&right, XXEMUL_QX_SRC, bytes); \
xmm_##name: \
    XXEMUL_QX_DEFAULT_MXCSR(); \
    xxemul_x86_sse_sqrt(XXEMUL_QX_DEST, right, bytes); \
    goto finished

XXEMUL_QX_SQRT(SQRTSS, 4u);
XXEMUL_QX_SQRT(SQRTSD, 8u);
#undef XXEMUL_QX_SQRT

case XXEMUL_FAST_QUICK_XMM_UCOMISS_JCC:
    data = XXEMUL_QX_SRC;
    goto xmm_UCOMISS;
XXEMUL_QX_SOURCE(UCOMISS, 4u)
    XXEMUL_QX_DEFAULT_MXCSR();
    result = xxemul_x86_quick_xmm_flags(xxemul_x86_fast_single(xxemul_x86_fast_load(XXEMUL_QX_DEST, 4u)),
                                       xxemul_x86_fast_single(xxemul_x86_fast_load(data, 4u)));
    pending.kind = XXEMUL_PENDING_NONE;
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FAST_STATUS) | result;
    if (fast->kind == XXEMUL_FAST_QUICK_XMM_UCOMISS_JCC && fast + 1 != last) {
        ++fast;
        if (xxemul_x86_pending_condition(emulator, &pending, fast->condition)) next = fast->immediate & address_mask;
    }
    goto finished;
case XXEMUL_FAST_QUICK_XMM_UCOMISD_JCC:
    data = XXEMUL_QX_SRC;
    goto xmm_UCOMISD;
XXEMUL_QX_SOURCE(UCOMISD, 8u)
    XXEMUL_QX_DEFAULT_MXCSR();
    result = xxemul_x86_quick_xmm_flags(xxemul_x86_fast_double(xxemul_x86_fast_load(XXEMUL_QX_DEST, 8u)),
                                       xxemul_x86_fast_double(xxemul_x86_fast_load(data, 8u)));
    pending.kind = XXEMUL_PENDING_NONE;
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FAST_STATUS) | result;
    if (fast->kind == XXEMUL_FAST_QUICK_XMM_UCOMISD_JCC && fast + 1 != last) {
        ++fast;
        if (xxemul_x86_pending_condition(emulator, &pending, fast->condition)) next = fast->immediate & address_mask;
    }
    goto finished;

case XXEMUL_FAST_QUICK_XMM_XOR_MEM:
    XXEMUL_QX_ALIGNED_DATA(0x66u);
    goto xmm_xor;
case XXEMUL_FAST_QUICK_XMM_XOR:
    data = XXEMUL_QX_SRC;
xmm_xor:
    xxemul_packed128_binary(XXEMUL_PACKED128_XOR, XXEMUL_QX_DEST, data);
    goto finished;
XXEMUL_QX_SOURCE(UNPCKLPD, 16u)
    xxemul_x86_fast_store(XXEMUL_QX_DEST + 8u, xxemul_x86_fast_load(data, 8u), 8u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_PSHUFD_MEM:
    XXEMUL_QX_ALIGNED_DATA(0x66u);
    goto xmm_PSHUFD;
case XXEMUL_FAST_QUICK_XMM_PSHUFD:
    data = XXEMUL_QX_SRC;
xmm_PSHUFD:
    xxemul_x86_shuffle_dwords(XXEMUL_QX_DEST, data, data, (unsigned)fast->immediate);
    goto finished;
XXEMUL_QX_SOURCE(SHUFPS, 16u)
    xxemul_x86_shuffle_dwords(XXEMUL_QX_DEST, XXEMUL_QX_DEST, data, (unsigned)fast->immediate);
    goto finished;

#if defined(XXEMUL_PACKED128_SSE2)
#define XXEMUL_QX_PACKED_BINARY xxemul_packed128_binary
#else
#define XXEMUL_QX_PACKED_BINARY(operation, destination, source) xxemul_x86_xmm_packed_general(destination, source, operation)
#endif
#define XXEMUL_QX_PACKED(name) \
    XXEMUL_QX_SOURCE(name, 16u) \
    XXEMUL_QX_DEFAULT_MXCSR(); \
    XXEMUL_QX_PACKED_BINARY(XXEMUL_PACKED128_##name, XXEMUL_QX_DEST, data); \
    goto finished

XXEMUL_QX_PACKED(ADDPS);
XXEMUL_QX_PACKED(ADDPD);
XXEMUL_QX_PACKED(MULPS);
XXEMUL_QX_PACKED(MULPD);
XXEMUL_QX_PACKED(SUBPS);
XXEMUL_QX_PACKED(SUBPD);
XXEMUL_QX_PACKED(DIVPS);
XXEMUL_QX_PACKED(DIVPD);
XXEMUL_QX_PACKED(MINPS);
XXEMUL_QX_PACKED(MINPD);
XXEMUL_QX_PACKED(MAXPS);
XXEMUL_QX_PACKED(MAXPD);
#undef XXEMUL_QX_PACKED
#undef XXEMUL_QX_PACKED_BINARY

/* These instructions dominate the packed integer loops. Compile the
 * operation into each case so dispatch needs no second lookup. */
#define XXEMUL_QX_INTEGER(name) \
case XXEMUL_FAST_QUICK_XMM_##name##_MEM: \
    XXEMUL_QX_ALIGNED_DATA(0x66u); \
    goto xmm_##name; \
case XXEMUL_FAST_QUICK_XMM_##name: \
    data = XXEMUL_QX_SRC; \
xmm_##name: \
    xxemul_packed128_binary(XXEMUL_PACKED128_##name, XXEMUL_QX_DEST, data); \
    goto finished

XXEMUL_QX_INTEGER(OR);
XXEMUL_QX_INTEGER(AND);
XXEMUL_QX_INTEGER(ANDN);
XXEMUL_QX_INTEGER(PADDB);
XXEMUL_QX_INTEGER(PADDW);

XXEMUL_QX_INTEGER(PSUBW);
XXEMUL_QX_INTEGER(PSUBD);
XXEMUL_QX_INTEGER(PCMPEQB);
XXEMUL_QX_INTEGER(PCMPGTW);
XXEMUL_QX_INTEGER(PUNPCKLBW);
XXEMUL_QX_INTEGER(PUNPCKLWD);
XXEMUL_QX_INTEGER(PUNPCKLDQ);
XXEMUL_QX_INTEGER(PUNPCKHBW);
XXEMUL_QX_INTEGER(PUNPCKHWD);
XXEMUL_QX_INTEGER(PAVGB);
#undef XXEMUL_QX_INTEGER

case XXEMUL_FAST_QUICK_XMM_PADDD_MEM:
    XXEMUL_QX_ALIGNED_DATA(0x66u);
    xxemul_packed128_binary(XXEMUL_PACKED128_PADDD, XXEMUL_QX_DEST, data);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_ZXBD_PADDD:
    XXEMUL_QX_LOAD(4u);
    xxemul_x86_xmm_widen(XXEMUL_QX_DEST, data, XXEMUL_X86_WIDEN_ZXBD);
    goto xmm_second_add;
case XXEMUL_FAST_QUICK_XMM_PADDD_PAIR:
    xxemul_packed128_binary(XXEMUL_PACKED128_PADDD, XXEMUL_QX_DEST, XXEMUL_QX_SRC);
xmm_second_add:
    if (fast + 1 == last) goto finished;
    ++fast;
    /* fall through */
case XXEMUL_FAST_QUICK_XMM_PADDD:
    xxemul_packed128_binary(XXEMUL_PACKED128_PADDD, XXEMUL_QX_DEST, XXEMUL_QX_SRC);
    goto finished;

case XXEMUL_FAST_QUICK_XMM_PSRAD_IMM:
    xxemul_x86_xmm_shift(XXEMUL_PACKED128_PSRAD, XXEMUL_QX_DEST, (unsigned)fast->immediate);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_SHIFT_IMM:
    xxemul_x86_xmm_shift_general(XXEMUL_QX_DEST, fast);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_PACKED_ALIGNED:
    XXEMUL_QX_ALIGNED_DATA(0x66u);
    goto xmm_packed;
case XXEMUL_FAST_QUICK_XMM_PACKED_UNALIGNED:
    XXEMUL_QX_LOAD(16u);
    goto xmm_packed;
case XXEMUL_FAST_QUICK_XMM_PACKED_REG:
    data = XXEMUL_QX_SRC;
xmm_packed:
    if (xxemul_x86_xmm_packed_float(fast->address_size)) {
        XXEMUL_QX_DEFAULT_MXCSR();
    }
    xxemul_x86_xmm_packed_general(XXEMUL_QX_DEST, data, fast->address_size);
    goto finished;

XXEMUL_QX_SOURCE(PMOVZXBD, 4u)
    xxemul_x86_xmm_widen(XXEMUL_QX_DEST, data, XXEMUL_X86_WIDEN_ZXBD);
    goto finished;
XXEMUL_QX_SOURCE(PBLENDVB, 16u)
    xxemul_x86_xmm_blend_bytes(XXEMUL_QX_DEST, data, emulator->x86.xmm[0]);
    goto finished;

case XXEMUL_FAST_QUICK_XMM_MOVD_IN_MEM:
    XXEMUL_QX_LOAD(4u);
    right = xxemul_x86_fast_load(data, 4u);
    goto xmm_mov_in;
case XXEMUL_FAST_QUICK_XMM_MOVD_IN:
    right = (uint32_t)gpr[fast->source];
    goto xmm_mov_in;
case XXEMUL_FAST_QUICK_XMM_MOVQ_IN_MEM:
    XXEMUL_QX_LOAD(8u);
    right = xxemul_x86_fast_load(data, 8u);
    goto xmm_mov_in;
case XXEMUL_FAST_QUICK_XMM_MOVQ_IN:
    right = gpr[fast->source];
xmm_mov_in:
    xxemul_x86_fast_store(XXEMUL_QX_DEST, right, 8u);
    memset(XXEMUL_QX_DEST + 8u, 0, 8u);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_TO_GPR:
    gpr[fast->destination] = xxemul_x86_fast_load(XXEMUL_QX_SRC, fast->size);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_TO_MEMORY:
    data = XXEMUL_QX_DATA(fast->size, 0x44u);
    if (data == NULL) goto stopped;
    memcpy(data, XXEMUL_QX_SRC, fast->size);
    goto xmm_written;
case XXEMUL_FAST_QUICK_XMM_SIGNS:
    gpr[fast->destination] = xxemul_packed128_byte_signs(XXEMUL_QX_SRC);
    goto finished;

case XXEMUL_FAST_QUICK_XMM_PINSR:
    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        XXEMUL_QX_LOAD(fast->source_size);
        right = xxemul_x86_fast_load(data, fast->source_size);
    } else right = gpr[fast->source];
    xxemul_x86_fast_store(XXEMUL_QX_DEST + fast->immediate, right, fast->size);
    goto finished;
case XXEMUL_FAST_QUICK_XMM_PEXTR:
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        data = XXEMUL_QX_DATA(fast->size, 0x44u);
        if (data == NULL) goto stopped;
        memcpy(data, XXEMUL_QX_SRC + fast->immediate, fast->size);
        goto xmm_written;
    }
    gpr[fast->destination] = xxemul_x86_fast_load(XXEMUL_QX_SRC + fast->immediate, fast->source_size);
    goto finished;

case XXEMUL_FAST_QUICK_XMM_OTHER:
    if (fast->destination_shift == XXEMUL_FAST_XMM_CONVERT || fast->destination_shift == XXEMUL_FAST_XMM_COMPARE) {
        XXEMUL_QX_DEFAULT_MXCSR();
    }
    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        XXEMUL_QX_LOAD(fast->source_size);
    } else data = XXEMUL_QX_SRC;
    if (fast->destination_shift == XXEMUL_FAST_XMM_TEST) pending.kind = XXEMUL_PENDING_NONE;
    xxemul_x86_xmm_execute_extended(emulator, fast, data, fast->destination_shift);
    goto finished;

#define XXEMUL_QX_CVTI(name, bytes, integer, fp, store) \
case XXEMUL_FAST_QUICK_XMM_##name##_MEM: \
    XXEMUL_QX_LOAD(bytes); \
    right = xxemul_x86_fast_load(data, bytes); \
    goto xmm_##name; \
case XXEMUL_FAST_QUICK_XMM_##name: \
    right = gpr[fast->source]; \
xmm_##name: \
    XXEMUL_QX_DEFAULT_MXCSR(); \
    store(XXEMUL_QX_DEST, (fp)(integer)right); \
    goto finished

XXEMUL_QX_CVTI(CVTI32SS, 4u, int32_t, float, xxemul_x86_fast_store_single);
XXEMUL_QX_CVTI(CVTI64SS, 8u, int64_t, float, xxemul_x86_fast_store_single);
XXEMUL_QX_CVTI(CVTI32SD, 4u, int32_t, double, xxemul_x86_fast_store_double);
XXEMUL_QX_CVTI(CVTI64SD, 8u, int64_t, double, xxemul_x86_fast_store_double);
#undef XXEMUL_QX_CVTI

#define XXEMUL_QX_CVTT(name, source_bytes, target_bytes, fp) \
    XXEMUL_QX_SOURCE(name, source_bytes) \
    XXEMUL_QX_DEFAULT_MXCSR(); \
    right = xxemul_x86_fast_load(data, source_bytes); \
    result = xxemul_x86_quick_xmm_truncate(emulator, (double)fp(right), target_bytes); \
    xxemul_x86_fast_set_register(&gpr[fast->destination], result, target_bytes, 0u, address_mask); \
    goto finished

XXEMUL_QX_CVTT(CVTTSS32, 4u, 4u, xxemul_x86_fast_single);
XXEMUL_QX_CVTT(CVTTSS64, 4u, 8u, xxemul_x86_fast_single);
XXEMUL_QX_CVTT(CVTTSD32, 8u, 4u, xxemul_x86_fast_double);
XXEMUL_QX_CVTT(CVTTSD64, 8u, 8u, xxemul_x86_fast_double);
#undef XXEMUL_QX_CVTT

XXEMUL_QX_SOURCE(CVTSS2SD, 4u)
    XXEMUL_QX_DEFAULT_MXCSR();
    xxemul_x86_fast_store_double(XXEMUL_QX_DEST, (double)xxemul_x86_fast_single(xxemul_x86_fast_load(data, 4u)));
    goto finished;
XXEMUL_QX_SOURCE(CVTSD2SS, 8u)
    XXEMUL_QX_DEFAULT_MXCSR();
    xxemul_x86_fast_store_single(XXEMUL_QX_DEST, (float)xxemul_x86_fast_double(xxemul_x86_fast_load(data, 8u)));
    goto finished;

#undef XXEMUL_QX_SOURCE
#undef XXEMUL_QX_DEFAULT_MXCSR
#undef XXEMUL_QX_ALIGNED_DATA
#undef XXEMUL_QX_LOAD
#undef XXEMUL_QX_DATA
#undef XXEMUL_QX_SRC
#undef XXEMUL_QX_DEST

