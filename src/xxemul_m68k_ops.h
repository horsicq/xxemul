/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_M68K_OPS_H
#define XXEMUL_M68K_OPS_H

#include "xxemul_internal.h"

/* The interpreter and the translated loop share the CCR calculations. */
#define C XXEMUL_M68K_SR_C
#define V XXEMUL_M68K_SR_V
#define Z XXEMUL_M68K_SR_Z
#define N XXEMUL_M68K_SR_N
#define X XXEMUL_M68K_SR_X
#define S XXEMUL_M68K_SR_S
#define T XXEMUL_M68K_SR_T

#define M68K_LEAD 0x80u

static inline uint32_t mask_for(unsigned size)
{
    return size == 1 ? UINT32_C(0xff) : size == 2 ? UINT32_C(0xffff) : UINT32_MAX;
}

static inline uint32_t sext(uint32_t value, unsigned size)
{
    uint32_t sign = UINT32_C(1) << (size * 8u - 1u);
    return ((value & mask_for(size)) ^ sign) - sign;
}

/* The instructions execute() tells apart. */
#define M68K_OPERATIONS(X) \
    X(nop) X(reset) X(illegal) X(trap) X(trapv) X(stop) X(rts) X(rtr) X(rte) X(link) \
    X(unlk) X(lea) X(pea) X(jmp) X(jsr) X(movem) X(movep) X(move) X(movea) X(moveq) \
    X(exg) X(swap) X(ext) X(extb) X(btst) X(bchg) X(bclr) X(bset) X(mulu) X(muls) \
    X(divu) X(divs) X(chk) X(abcd) X(sbcd) X(nbcd) X(clr) X(tst) X(tas) X(not) \
    X(neg) X(negx) X(adda) X(suba) X(cmpa) X(add) X(addi) X(addq) X(addx) X(sub) \
    X(subi) X(subq) X(subx) X(cmp) X(cmpi) X(cmpm) X(and) X(andi) X(or) X(ori) \
    X(eor) X(eori)
enum {
    OP_other,
#define X_ENUM(name) OP_##name,
    M68K_OPERATIONS(X_ENUM)
#undef X_ENUM
    OP_count
};

static inline void logic_flags(uint16_t *sr, uint32_t value, unsigned size)
{
    value &= mask_for(size);
    *sr = (uint16_t)((*sr & ~(N | Z | V | C)) | (!value ? Z : 0u) |
                     ((value >> (size * 8u - 4u)) & N));
}

static inline uint32_t arithmetic(uint16_t *sr, uint32_t dst, uint32_t src, unsigned size, int sub, int extend, int compare)
{
    uint32_t mask = mask_for(size), sign = UINT32_C(1) << (size * 8u - 1u);
    unsigned carry_in = extend && (*sr & X) ? 1u : 0u;
    uint16_t old = *sr;
    uint32_t result;
    int carry, overflow;
    dst &= mask;
    src &= mask;
    result = (sub ? dst - src - carry_in : dst + src + carry_in) & mask;
    /* A carry can wrap to the original destination when the addend plus X
     * is exactly one past the operand width. */
    carry = sub ? src > dst || (carry_in && src == dst) : result < dst || (carry_in && result == dst);
    overflow = sub ? ((dst ^ src) & (dst ^ result) & sign) != 0 : ((~(dst ^ src)) & (dst ^ result) & sign) != 0;
    logic_flags(sr, result, size);
    if (extend && !(old & Z)) *sr &= (uint16_t)~Z;
    if (overflow) *sr |= V;
    if (carry) *sr |= C;
    if (!compare) *sr = (uint16_t)((*sr & ~X) | (carry ? X : 0));
    return result;
}

static inline int condition(uint16_t sr, unsigned cc)
{
    int c = !!(sr & C), z = !!(sr & Z), n = !!(sr & N), v = !!(sr & V);
    switch (cc) {
        case 0: return 1;
        case 1: return 0;
        case 2: return !c && !z;
        case 3: return c || z;
        case 4: return !c;
        case 5: return c;
        case 6: return !z;
        case 7: return z;
        case 8: return !v;
        case 9: return v;
        case 10: return !n;
        case 11: return n;
        case 12: return n == v;
        case 13: return n != v;
        case 14: return !z && n == v;
        default: return z || n != v;
    }
}

static inline uint32_t shift_value(uint16_t *sr, uint32_t value, unsigned size, unsigned count, unsigned type, int left)
{
    uint32_t mask = mask_for(size), sign = UINT32_C(1) << (size * 8u - 1u);
    unsigned i, carry = type == 2 && (*sr & X) ? 1 : 0, extend = !!(*sr & X), overflow = 0;
    value &= mask;
    for (i = 0; i < count; ++i) {
        uint32_t old = value;
        carry = left ? !!(value & sign) : value & 1u;
        value = left ? (value << 1) & mask : value >> 1;
        if (type == 0 && !left) value |= old & sign;
        if (type == 0 && left && ((old ^ value) & sign)) overflow = 1;
        if (type == 2) value |= left ? extend : (extend ? sign : 0);
        if (type == 3) value |= left ? carry : (carry ? sign : 0);
        if (type != 3) extend = carry;
    }
    logic_flags(sr, value, size);
    if (carry) *sr |= C;
    if (overflow) *sr |= V;
    if (type != 3 && count) *sr = (uint16_t)((*sr & ~X) | (extend ? X : 0));
    return value;
}

uint8_t xxemul_m68k_operation(unsigned name_id);
void xxemul_step_trace_init(xxemul *emulator);
#if XXEMUL_ENABLE_ATARIST
uint8_t xxemul_m68k_internal_cycles(const cdisasm_m68k_instruction *ins, unsigned operation);
#endif

#endif
