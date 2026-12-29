/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
/* SPARC V9 in user mode (and V8 with 32-bit registers): the integer
 * instructions, single and double floating point, register windows. A window
 * is written to the guest's stack at every SAVE and read back at RESTORE, as
 * a processor with one window would do; nothing of quadruple precision, VIS
 * or separate alternate address spaces. The FSR controls arithmetic rounding.
 * Floating-point exception flags and traps are unimplemented. */

#include "xxemul_internal.h"
#if XXEMUL_ENABLE_ELF
#include "platforms/linux/xxemul_linux.h"
#endif
#include <cdisasm/cdisasm_sparc.h>
#include <fenv.h>
#include <math.h>
#include <string.h>

#if defined(_MSC_VER) && !defined(__clang__)
#pragma fenv_access(on)
#elif defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif

static uint64_t sp_sext(uint64_t value, unsigned bits)
{
    const uint64_t sign = UINT64_C(1) << (bits - 1);
    value &= (sign << 1) - 1;
    return (value ^ sign) - sign;
}
static xxemul_status sp_address_fault(xxemul *e, uint64_t address, unsigned access)
{
    e->fault_address = address;
    e->fault_access = access;
    e->fault_address_valid = 1;
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status sp_load_order(xxemul *e, uint64_t address, unsigned size, int little, uint64_t *value)
{
    uint8_t bytes[8];
    xxemul_status status;
    if (e->mode == XXEMUL_MODE_SPARC32) address = (uint32_t)address;
    if (address & (size - 1u)) return sp_address_fault(e, address, 0u);
    status = xxemul_read_memory(e, address, bytes, size);
    if (status == XXEMUL_STATUS_ADDRESS_FAULT) return sp_address_fault(e, address, 0u);
    if (status != XXEMUL_STATUS_OK) return status;
    *value = 0;
    for (unsigned i = 0; i < size; ++i) *value = *value << 8 | bytes[little ? size - 1u - i : i];
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 0);
    return XXEMUL_STATUS_OK;
}
static xxemul_status sp_load(xxemul *e, uint64_t address, unsigned size, uint64_t *value)
{
    return sp_load_order(e, address, size, 0, value);
}
static xxemul_status sp_store_order(xxemul *e, uint64_t address, unsigned size, int little, uint64_t value)
{
    uint8_t bytes[8];
    xxemul_status status;
    if (e->mode == XXEMUL_MODE_SPARC32) address = (uint32_t)address;
    if (address & (size - 1u)) return sp_address_fault(e, address, 1u);
    for (unsigned i = 0; i < size; ++i) bytes[little ? i : size - 1u - i] = (uint8_t)(value >> (8u * i));
    status = xxemul_write_memory(e, address, bytes, size);
    if (status == XXEMUL_STATUS_ADDRESS_FAULT) return sp_address_fault(e, address, 1u);
    if (status == XXEMUL_STATUS_OK && e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 1);
    return status;
}
static xxemul_status sp_store(xxemul *e, uint64_t address, unsigned size, uint64_t value)
{
    return sp_store_order(e, address, size, 0, value);
}

/* Primary ASIs use the regular user mapping in either byte order. */
static int sp_cas_order(uint32_t w)
{
    const unsigned asi = w >> 5 & 0x1ffu;
    if (asi == 0x80u) return 0;
    if (asi == 0x88u) return 1;
    return -1;
}

static int sp_v8_instruction(uint32_t w)
{
    const unsigned op3 = w >> 19 & 63u, rd = w >> 25 & 31u, rs1 = w >> 14 & 31u, rs2 = w & 31u;
    switch (w >> 30) {
        case 0: {
            const unsigned kind = w >> 22 & 7u;
            return kind == 2u || kind == 4u || kind == 6u;
        }
        case 1:
            return 1;
        case 2:
            switch (op3) {
                case 0x09: case 0x0d: case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f:
                case 0x39: /* The V8 encoding here is privileged RETT. */
                    return 0;
                case 0x25: case 0x26: case 0x27: return (w & 0x1000u) == 0;
                case 0x28: return rs1 == 0u || (rs1 == 15u && rd == 0u && (w & 0x3fffu) == 0);
                case 0x30: return rd == 0u;
                case 0x34:
                    switch (w >> 5 & 0x1ffu) {
                        case 0x02: case 0x06: case 0x0a: /* Double moves were added in V9. */
                        case 0x81: case 0x82: case 0x84: case 0x88: return 0; /* 64-bit integer conversions */
                        case 0x2a: case 0xc6: case 0xd2:
                            return !(rs2 & 1u) && ((w >> 5 & 0x1ffu) != 0x2a || !(rd & 1u));
                        case 0x42: case 0x46: case 0x4a: case 0x4e: return !((rd | rs1 | rs2) & 1u);
                        case 0x69: case 0xc8: case 0xc9: return !(rd & 1u);
                        default: return 1;
                    }
                case 0x35:
                    switch (w >> 5 & 0x1ffu) {
                        case 0x51: case 0x55: return rd == 0u;
                        case 0x52: case 0x56: return rd == 0u && !((rs1 | rs2) & 1u);
                        default: return 0;
                    }
                case 0x3a: return (w & 0x1800u) == 0;
                default: return 1;
            }
        default:
            switch (op3) {
                case 0x08: case 0x0b: case 0x0e: case 0x2d: case 0x3c: case 0x3e: return 0;
                case 0x21: case 0x25: return rd == 0u;
                case 0x23: case 0x27: return !(rd & 1u);
                default: return 1;
            }
    }
}
static float sp_single(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, 4);
    return value;
}
static uint32_t sp_single_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, 4);
    return bits;
}
static unsigned sp_double_at(unsigned field)
{
    return (field & 0x1eu) | (field & 1u) << 5;
}
static uint64_t sp_double_bits(const xxemul_sparc_state *s, unsigned field)
{
    const unsigned n = sp_double_at(field);
    return (uint64_t)s->f[n] << 32 | s->f[n + 1];
}
static void sp_set_double_bits(xxemul_sparc_state *s, unsigned field, uint64_t bits)
{
    const unsigned n = sp_double_at(field);
    s->f[n] = (uint32_t)(bits >> 32);
    s->f[n + 1] = (uint32_t)bits;
}
static double sp_double(const xxemul_sparc_state *s, unsigned field)
{
    const uint64_t bits = sp_double_bits(s, field);
    double value;
    memcpy(&value, &bits, 8);
    return value;
}
static void sp_set_double(xxemul_sparc_state *s, unsigned field, double value)
{
    uint64_t bits;
    memcpy(&bits, &value, 8);
    sp_set_double_bits(s, field, bits);
}
/* A conversion to an integer truncates, and keeps to the range. */
static int64_t sp_whole(double value, unsigned bits)
{
    const double limit = bits == 32 ? 2147483648.0 : 9223372036854775808.0;
    if (value != value) { /* The sign of a NaN selects the bound (V9 manual, B.5). */
        if (signbit(value)) return bits == 32 ? INT32_MIN : INT64_MIN;
        return bits == 32 ? INT32_MAX : INT64_MAX;
    }
    if (value <= -limit) return bits == 32 ? INT32_MIN : INT64_MIN;
    if (value >= limit) return bits == 32 ? INT32_MAX : INT64_MAX;
    return (int64_t)value;
}
static int sp_integer_condition(unsigned condition, unsigned flags)
{
    const int n = flags >> 3 & 1, z = flags >> 2 & 1, v = flags >> 1 & 1, c = flags & 1;
    int taken;
    switch (condition & 7) {
        case 0: taken = 0; break;
        case 1: taken = z; break;
        case 2: taken = z | (n ^ v); break;
        case 3: taken = n ^ v; break;
        case 4: taken = c | z; break;
        case 5: taken = c; break;
        case 6: taken = n; break;
        default: taken = v; break;
    }
    return condition & 8 ? !taken : taken;
}
/* The relation: 0 equal, 1 less, 2 greater, 3 unordered. */
static int sp_float_condition(unsigned condition, unsigned relation)
{
    int taken;
    switch (condition & 7) {
        case 0: taken = 0; break;
        case 1: taken = relation != 0; break;
        case 2: taken = relation == 1 || relation == 2; break;
        case 3: taken = relation == 1 || relation == 3; break;
        case 4: taken = relation == 1; break;
        case 5: taken = relation == 2 || relation == 3; break;
        case 6: taken = relation == 2; break;
        default: taken = relation == 3; break;
    }
    return condition & 8 ? !taken : taken;
}
static int sp_register_condition(unsigned condition, uint64_t value, int *valid)
{
    const int64_t x = (int64_t)value;
    *valid = 1;
    switch (condition & 7) {
        case 1: return x == 0;
        case 2: return x <= 0;
        case 3: return x < 0;
        case 5: return x != 0;
        case 6: return x > 0;
        case 7: return x >= 0;
        default: *valid = 0; return 0;
    }
}
static unsigned sp_relation(const xxemul_sparc_state *s, unsigned field)
{
    return (unsigned)(s->fsr >> (field ? 30 + 2 * field : 10) & 3);
}
static void sp_set_relation(xxemul_sparc_state *s, unsigned field, double a, double b)
{
    const unsigned shift = field ? 30 + 2 * field : 10;
    const uint64_t relation = a != a || b != b ? 3 : a == b ? 0 : a < b ? 1 : 2;
    s->fsr = (s->fsr & ~(UINT64_C(3) << shift)) | relation << shift;
}
/* The flags of a sum or a difference, in 32 and in 64 bits. */
static uint32_t sp_flags(uint64_t a, uint64_t b, uint64_t result, int subtract)
{
    const uint64_t carry = subtract ? (~a & b) | ((~a | b) & result) : (a & b) | ((a | b) & ~result);
    const uint64_t overflow = subtract ? (a ^ b) & (a ^ result) : (a ^ result) & (b ^ result);
    uint32_t flags = 0;
    for (unsigned half = 0; half < 2; ++half) {
        const unsigned top = half ? 63 : 31, at = half ? 4 : 0;
        const uint64_t part = half ? result : (uint32_t)result;
        flags |= (uint32_t)((result >> top & 1) << 3 | (uint64_t)(part == 0) << 2 | (overflow >> top & 1) << 1 | (carry >> top & 1)) << at;
    }
    return flags;
}
static uint32_t sp_logic_flags(uint64_t result)
{
    return (uint32_t)((result >> 63 & 1) << 7 | (uint64_t)(result == 0) << 6 | (result >> 31 & 1) << 3 | (uint64_t)((uint32_t)result == 0) << 2);
}

static uint64_t sp_divide_word(xxemul_sparc_state *s, uint64_t a, uint32_t b, int is_signed, int set_cc)
{
    const uint64_t dividend = s->y << 32 | (uint32_t)a;
    uint64_t result;
    int overflow;
    if (is_signed) {
        const int64_t x = (int64_t)dividend;
        const int32_t y = (int32_t)b;
        const int64_t q = x == INT64_MIN && y == -1 ? INT64_MAX : x / y;
        overflow = q > INT32_MAX || q < INT32_MIN;
        result = (uint64_t)(q > INT32_MAX ? INT32_MAX : q < INT32_MIN ? INT32_MIN : q);
    } else {
        const uint64_t q = dividend / b;
        overflow = q > UINT32_MAX;
        result = overflow ? UINT32_MAX : q;
    }
    if (set_cc) s->ccr = sp_logic_flags(result) | (overflow ? 2u : 0u);
    return result;
}

static uint64_t sp_shift_right_arithmetic(uint64_t value, uint64_t count, int extended)
{
    uint64_t sign;
    if (!extended) value = sp_sext(value, 32);
    sign = 0u - (value >> 63);
    return ((value ^ sign) >> (count & (extended ? 63u : 31u))) ^ sign;
}

void xxemul_sparc_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    const int wide = e->mode == XXEMUL_MODE_SPARC64;
    e->sparc.pc = entry;
    e->sparc.npc = entry + 4;
    /* Room for a window above the stack pointer, which is biased in 64 bits. */
    e->sparc.r[14] = ((stack_top & ~UINT64_C(15)) - (wide ? 192 : 96)) - (wide ? 2047 : 0);
}

size_t xxemul_sparc_format_current(xxemul *e, char *buffer, size_t size)
{
    const int wide = e->mode == XXEMUL_MODE_SPARC64;
    cdisasm_sparc_instruction instruction;
    uint8_t bytes[4];
    if (xxemul_fetch_bytes(e, e->sparc.pc, bytes, 4) < 4) return 0;
    if (!cdisasm_sparc_decode(wide ? CDISASM_SPARC_CPU_V9 : CDISASM_SPARC_CPU_V8, wide ? 64 : 32, bytes, 4, e->sparc.pc, NULL, &instruction)) return 0;
    return cdisasm_sparc_format(&instruction, 0, buffer, size);
}

/* The window of the frame at the stack pointer goes to, or comes from, the
 * sixteen words that frame keeps for it. */
static xxemul_status sp_window(xxemul *e, int write)
{
    const int wide = e->mode == XXEMUL_MODE_SPARC64;
    const unsigned size = wide ? 8 : 4;
    const uint64_t base = e->sparc.r[write ? 14 : 30] + (wide ? 2047u : 0u);
    uint64_t loaded[16];
    for (unsigned i = 0; i < 16; ++i) {
        const xxemul_status status = write ? sp_store(e, base + i * size, size, e->sparc.r[16 + i]) : sp_load(e, base + i * size, size, loaded + i);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (!write) {
        memcpy(e->sparc.r + 8, e->sparc.r + 24, 8 * sizeof(e->sparc.r[0]));
        memcpy(e->sparc.r + 16, loaded, sizeof(loaded));
    }
    return XXEMUL_STATUS_OK;
}

/* Volatile operands keep the arithmetic inside the fenv scope on compilers
 * that do not implement FENV_ACCESS. */
static int sp_float_calculate(xxemul_sparc_state *s, unsigned opf, unsigned rd, unsigned rs1, unsigned rs2)
{
    const volatile float a = sp_single(s->f[rs1]), b = sp_single(s->f[rs2]);
    const volatile double x = sp_double(s, rs1), y = sp_double(s, rs2);
    switch (opf) {
        case 0x29: s->f[rd] = sp_single_bits(sqrtf(b)); break;
        case 0x2a: sp_set_double(s, rd, sqrt(y)); break;
        case 0x41: s->f[rd] = sp_single_bits(a + b); break;
        case 0x42: sp_set_double(s, rd, x + y); break;
        case 0x45: s->f[rd] = sp_single_bits(a - b); break;
        case 0x46: sp_set_double(s, rd, x - y); break;
        case 0x49: s->f[rd] = sp_single_bits(a * b); break;
        case 0x4a: sp_set_double(s, rd, x * y); break;
        case 0x4d: s->f[rd] = sp_single_bits(a / b); break;
        case 0x4e: sp_set_double(s, rd, x / y); break;
        case 0x69: sp_set_double(s, rd, (double)a * (double)b); break;
        case 0x81: sp_set_double_bits(s, rd, (uint64_t)sp_whole(b, 64)); break;
        case 0x82: sp_set_double_bits(s, rd, (uint64_t)sp_whole(y, 64)); break;
        case 0x84: {
            const volatile int64_t integer = (int64_t)sp_double_bits(s, rs2);
            s->f[rd] = sp_single_bits((float)integer);
            break;
        }
        case 0x88: {
            const volatile int64_t integer = (int64_t)sp_double_bits(s, rs2);
            sp_set_double(s, rd, (double)integer);
            break;
        }
        case 0xc4: {
            const volatile int32_t integer = (int32_t)s->f[rs2];
            s->f[rd] = sp_single_bits((float)integer);
            break;
        }
        case 0xc6: s->f[rd] = sp_single_bits((float)y); break;
        case 0xc8: sp_set_double(s, rd, (double)(int32_t)s->f[rs2]); break;
        case 0xc9: sp_set_double(s, rd, (double)b); break;
        case 0xd1: s->f[rd] = (uint32_t)sp_whole(b, 32); break;
        case 0xd2: s->f[rd] = (uint32_t)sp_whole(y, 32); break;
        default: return 0;
    }
    return 1;
}

static int sp_float_one(xxemul_sparc_state *s, uint32_t w)
{
    const unsigned opf = w >> 5 & 0x1ffu, rd = w >> 25 & 31u, rs1 = w >> 14 & 31u, rs2 = w & 31u;
    switch (opf) {
        case 0x01: s->f[rd] = s->f[rs2]; break;
        case 0x02: sp_set_double_bits(s, rd, sp_double_bits(s, rs2)); break;
        case 0x05: s->f[rd] = s->f[rs2] ^ UINT32_C(0x80000000); break;
        case 0x06: sp_set_double_bits(s, rd, sp_double_bits(s, rs2) ^ UINT64_C(0x8000000000000000)); break;
        case 0x09: s->f[rd] = s->f[rs2] & UINT32_C(0x7fffffff); break;
        case 0x0a: sp_set_double_bits(s, rd, sp_double_bits(s, rs2) & UINT64_C(0x7fffffffffffffff)); break;
        default: {
            static const int rounding[4] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
            const int direction = rounding[s->fsr >> 30 & 3u];
            fenv_t environment;
            const int saved = feholdexcept(&environment) == 0;
            const int configured = saved && fesetround(direction) == 0;
            const int executed = configured && sp_float_calculate(s, opf, rd, rs1, rs2);
            if (saved) (void)fesetenv(&environment);
            return executed;
        }
    }
    return 1;
}

/* Compares, and the moves on a condition. */
static int sp_float_two(xxemul_sparc_state *s, uint32_t w)
{
    const unsigned opf = w >> 5 & 0x1ff, rd = w >> 25 & 31, rs1 = w >> 14 & 31, rs2 = w & 31;
    int take, valid = 1;
    if ((opf == 0x51 || opf == 0x55) && rd < 4u) {
        sp_set_relation(s, rd & 3, sp_single(s->f[rs1]), sp_single(s->f[rs2]));
        return 1;
    }
    if ((opf == 0x52 || opf == 0x56) && rd < 4u) {
        sp_set_relation(s, rd & 3, sp_double(s, rs1), sp_double(s, rs2));
        return 1;
    }
    if (opf < 0x100u && ((opf & 0x1f) == 0x05 || (opf & 0x1f) == 0x06)) { /* On a register. */
        take = sp_register_condition(w >> 10 & 7, s->r[rs1], &valid);
    } else if (rs1 < 16u && ((opf & 0x3f) == 0x01 || (opf & 0x3f) == 0x02)) { /* On a condition. */
        const unsigned which = opf >> 6 & 7, condition = w >> 14 & 15;
        if (which < 4) take = sp_float_condition(condition, sp_relation(s, which));
        else if (which == 4 || which == 6) take = sp_integer_condition(condition, which == 4 ? s->ccr & 15 : s->ccr >> 4);
        else return 0;
    } else return 0;
    if (!valid) return 0;
    if (take) {
        if (opf & 1) s->f[rd] = s->f[rs2];
        else sp_set_double_bits(s, rd, sp_double_bits(s, rs2));
    }
    return 1;
}

xxemul_status xxemul_sparc_step(xxemul *e, xxemul_step_info *info)
{
    const int wide = e->mode == XXEMUL_MODE_SPARC64;
    xxemul_sparc_state *const s = &e->sparc;
    const uint64_t pc = s->pc;
    uint64_t next = s->npc, after = s->npc + 4, a, b, value = 0;
    uint8_t bytes[4];
    uint32_t w;
    unsigned rd, rs1, op3;
    int write = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    if ((pc & 3u) || xxemul_fetch_bytes(e, pc, bytes, 4) < 4) return sp_address_fault(e, pc, 8u);
    w = (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3];
    if (info) {
        info->address = pc;
        info->size = 4;
        info->instruction_id = w >> 30 << 6 | (w >> 19 & 63);
    }
    rd = w >> 25 & 31;
    rs1 = w >> 14 & 31;
    op3 = w >> 19 & 63;
    a = s->r[rs1];
    b = w >> 13 & 1 ? sp_sext(w, 13) : s->r[w & 31];
#define SP_UNSUPPORTED return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION
#define SP_CHECK(x) do { status = (x); if (status != XXEMUL_STATUS_OK) return status; } while (0)
    if (!wide && !sp_v8_instruction(w)) SP_UNSUPPORTED;
    switch (w >> 30) {
        case 1:
            s->r[15] = pc;
            after = pc + (sp_sext(w, 30) << 2);
            break;
        case 0: {
            const unsigned kind = w >> 22 & 7, condition = w >> 25 & 15;
            const int annul = w >> 29 & 1;
            int taken, valid = 1;
            uint64_t target;
            if (kind == 4) { /* sethi */
                value = (uint64_t)(w & 0x3fffff) << 10, write = 1;
                break;
            }
            switch (kind) {
                case 2:
                    taken = sp_integer_condition(condition, s->ccr & 15);
                    target = pc + (sp_sext(w, 22) << 2);
                    break;
                case 1:
                    if (w >> 20 & 1) SP_UNSUPPORTED;
                    taken = sp_integer_condition(condition, w >> 21 & 1 ? s->ccr >> 4 : s->ccr & 15);
                    target = pc + (sp_sext(w, 19) << 2);
                    break;
                case 3:
                    if (w >> 28 & 1) SP_UNSUPPORTED;
                    taken = sp_register_condition(w >> 25 & 7, a, &valid);
                    target = pc + (sp_sext((w >> 20 & 3) << 14 | (w & 0x3fff), 16) << 2);
                    break;
                case 6:
                    taken = sp_float_condition(condition, sp_relation(s, 0));
                    target = pc + (sp_sext(w, 22) << 2);
                    break;
                case 5:
                    taken = sp_float_condition(condition, sp_relation(s, w >> 20 & 3));
                    target = pc + (sp_sext(w, 19) << 2);
                    break;
                default: SP_UNSUPPORTED;
            }
            if (!valid) SP_UNSUPPORTED;
            if (kind != 3 && (condition & 7) == 0) { /* Always, or never. */
                if (taken && annul) next = target, after = target + 4;
                else if (taken) after = target;
                else if (annul) next = s->npc + 4, after = s->npc + 8;
            } else if (taken) after = target;
            else if (annul) next = s->npc + 4, after = s->npc + 8;
            break;
        }
        case 2:
            switch (op3) {
                case 0x00: value = a + b, write = 1; break;
                case 0x01: value = a & b, write = 1; break;
                case 0x02: value = a | b, write = 1; break;
                case 0x03: value = a ^ b, write = 1; break;
                case 0x04: value = a - b, write = 1; break;
                case 0x05: value = a & ~b, write = 1; break;
                case 0x06: value = a | ~b, write = 1; break;
                case 0x07: value = ~(a ^ b), write = 1; break;
                case 0x08: value = a + b + (s->ccr & 1), write = 1; break;
                case 0x0c: value = a - b - (s->ccr & 1), write = 1; break;
                case 0x10: value = a + b, write = 1, s->ccr = sp_flags(a, b, value, 0); break;
                case 0x14: value = a - b, write = 1, s->ccr = sp_flags(a, b, value, 1); break;
                case 0x18: value = a + b + (s->ccr & 1), write = 1, s->ccr = sp_flags(a, b, value, 0); break;
                case 0x1c: value = a - b - (s->ccr & 1), write = 1, s->ccr = sp_flags(a, b, value, 1); break;
                case 0x11: value = a & b, write = 1, s->ccr = sp_logic_flags(value); break;
                case 0x12: value = a | b, write = 1, s->ccr = sp_logic_flags(value); break;
                case 0x13: value = a ^ b, write = 1, s->ccr = sp_logic_flags(value); break;
                case 0x15: value = a & ~b, write = 1, s->ccr = sp_logic_flags(value); break;
                case 0x16: value = a | ~b, write = 1, s->ccr = sp_logic_flags(value); break;
                case 0x17: value = ~(a ^ b), write = 1, s->ccr = sp_logic_flags(value); break;
                case 0x09: value = a * b, write = 1; break;
                case 0x0a:
                case 0x1a:
                    value = (uint64_t)(uint32_t)a * (uint32_t)b, write = 1;
                    s->y = value >> 32;
                    if (op3 & 0x10) s->ccr = sp_logic_flags(value);
                    break;
                case 0x0b:
                case 0x1b:
                    value = (uint64_t)((int64_t)(int32_t)a * (int32_t)b), write = 1;
                    s->y = value >> 32 & UINT32_MAX;
                    if (op3 & 0x10) s->ccr = sp_logic_flags(value);
                    break;
                case 0x0d:
                    if (!b) SP_UNSUPPORTED; /* Division by zero traps. */
                    value = a / b, write = 1;
                    break;
                case 0x2d:
                    if (!b) SP_UNSUPPORTED;
                    value = (int64_t)a == INT64_MIN && (int64_t)b == -1 ? a : (uint64_t)((int64_t)a / (int64_t)b), write = 1;
                    break;
                case 0x0e:
                case 0x1e:
                case 0x0f:
                case 0x1f:
                    if (!(uint32_t)b) SP_UNSUPPORTED;
                    value = sp_divide_word(s, a, (uint32_t)b, (op3 & 1u) != 0, (op3 & 0x10u) != 0);
                    write = 1;
                    break;
                case 0x25: value = w >> 12 & 1 ? a << (b & 63) : a << (b & 31), write = 1; break;
                case 0x26: value = w >> 12 & 1 ? a >> (b & 63) : (uint64_t)((uint32_t)a >> (b & 31)), write = 1; break;
                case 0x27: value = sp_shift_right_arithmetic(a, b, (w & 0x1000u) != 0), write = 1; break;
                case 0x28:
                    if (rs1 == 0) value = s->y;
                    else if (rs1 == 2) value = s->ccr;
                    else if (rs1 == 5) value = pc;
                    else if (rs1 == 15 && !rd) break; /* membar */
                    else SP_UNSUPPORTED;
                    write = 1;
                    break;
                case 0x30:
                    if (rd == 0) s->y = (a ^ b) & UINT32_MAX;
                    else if (rd == 2) s->ccr = (uint32_t)(a ^ b) & 0xff;
                    else SP_UNSUPPORTED;
                    break;
                case 0x2b: break; /* flushw: every window is in memory already */
                case 0x2c: { /* movcc */
                    const unsigned which = (w >> 18 & 1) << 2 | (w >> 11 & 3), condition = w >> 14 & 15;
                    int take;
                    if (which < 4) take = sp_float_condition(condition, sp_relation(s, which));
                    else if (which == 4 || which == 6) take = sp_integer_condition(condition, which == 4 ? s->ccr & 15 : s->ccr >> 4);
                    else SP_UNSUPPORTED;
                    if (take) value = w >> 13 & 1 ? sp_sext(w, 11) : s->r[w & 31], write = 1;
                    break;
                }
                case 0x2e: {
                    uint64_t x = b;
                    if (rs1) SP_UNSUPPORTED;
                    for (value = 0; x; x &= x - 1) ++value;
                    write = 1;
                    break;
                }
                case 0x2f: { /* movr */
                    int valid;
                    const int take = sp_register_condition(w >> 10 & 7, a, &valid);
                    if (!valid) SP_UNSUPPORTED;
                    if (take) value = w >> 13 & 1 ? sp_sext(w, 10) : s->r[w & 31], write = 1;
                    break;
                }
                case 0x34:
                    if (!sp_float_one(s, w)) SP_UNSUPPORTED;
                    break;
                case 0x35:
                    if (!sp_float_two(s, w)) SP_UNSUPPORTED;
                    break;
                case 0x38:
                    after = a + b;
                    if (after & 3u) return sp_address_fault(e, wide ? after : (uint32_t)after, 8u);
                    value = pc, write = 1;
                    break;
                case 0x39: /* return */
                    if (rd) SP_UNSUPPORTED;
                    after = a + b;
                    if (after & 3u) return sp_address_fault(e, after, 8u);
                    SP_CHECK(sp_window(e, 0));
                    break;
                case 0x3a: { /* Tcc */
                    const unsigned condition = w >> 25 & 15, number = (unsigned)(a + (w >> 13 & 1 ? w & 0x7f : s->r[w & 31])) & 0x7f;
                    if (w & 0x800u) SP_UNSUPPORTED;
                    if (!sp_integer_condition(condition, w >> 12 & 1 ? s->ccr >> 4 : s->ccr & 15)) break;
                    if (number == 3) break; /* Flush the windows: they are in memory. */
#if XXEMUL_ENABLE_ELF
                    if ((number == 0x6d || number == 0x10) && e->linux_process) {
                        const uint64_t call = s->pc, following = s->npc;
                        s->pc = next;
                        s->npc = after;
                        status = xxemul_linux_dispatch(e->linux_process);
                        if (status == XXEMUL_STATUS_INPUT_REQUIRED) { /* repeat the call */
                            s->pc = call;
                            s->npc = following;
                            return status;
                        }
                        if (xxemul_linux_has_exited(e->linux_process)) {
                            e->halted = 1;
                            status = XXEMUL_STATUS_HALTED;
                        }
                        s->r[0] = 0;
                        if (info) info->next_address = s->pc;
                        return status;
                    }
#endif
                    SP_UNSUPPORTED;
                }
                case 0x3b: /* FLUSH: fetch always reads current guest memory. */
                    break;
                case 0x3c: /* save */
                    value = a + b, write = 1;
                    SP_CHECK(sp_window(e, 1));
                    memcpy(s->r + 24, s->r + 8, 8 * sizeof(s->r[0]));
                    break;
                case 0x3d: /* restore */
                    value = a + b, write = 1;
                    SP_CHECK(sp_window(e, 0));
                    break;
                default: SP_UNSUPPORTED;
            }
            break;
        default: {
            const uint64_t address = a + b;
            uint64_t loaded = 0;
            if (op3 >= 0x10 && op3 < 0x20) SP_UNSUPPORTED; /* Another address space. */
            switch (op3) {
                case 0x00: SP_CHECK(sp_load(e, address, 4, &value)); write = 1; break;
                case 0x01: SP_CHECK(sp_load(e, address, 1, &value)); write = 1; break;
                case 0x02: SP_CHECK(sp_load(e, address, 2, &value)); write = 1; break;
                case 0x08: SP_CHECK(sp_load(e, address, 4, &value)); value = sp_sext(value, 32), write = 1; break;
                case 0x09: SP_CHECK(sp_load(e, address, 1, &value)); value = sp_sext(value, 8), write = 1; break;
                case 0x0a: SP_CHECK(sp_load(e, address, 2, &value)); value = sp_sext(value, 16), write = 1; break;
                case 0x0b: SP_CHECK(sp_load(e, address, 8, &value)); write = 1; break;
                case 0x03: /* ldd: a pair of words */
                    if (rd & 1) SP_UNSUPPORTED;
                    SP_CHECK(sp_load(e, address, 8, &loaded));
                    if (rd) s->r[rd] = loaded >> 32;
                    s->r[rd + 1] = (uint32_t)loaded;
                    break;
                case 0x04: SP_CHECK(sp_store(e, address, 4, s->r[rd])); break;
                case 0x05: SP_CHECK(sp_store(e, address, 1, s->r[rd])); break;
                case 0x06: SP_CHECK(sp_store(e, address, 2, s->r[rd])); break;
                case 0x0e: SP_CHECK(sp_store(e, address, 8, s->r[rd])); break;
                case 0x07:
                    if (rd & 1) SP_UNSUPPORTED;
                    SP_CHECK(sp_store(e, address, 8, s->r[rd] << 32 | (uint32_t)s->r[rd + 1]));
                    break;
                case 0x0d: /* ldstub */
                    SP_CHECK(sp_load(e, address, 1, &value));
                    SP_CHECK(sp_store(e, address, 1, 0xff));
                    write = 1;
                    break;
                case 0x0f: { /* swap */
                    const uint64_t replacement = s->r[rd];
                    SP_CHECK(sp_load(e, address, 4, &value));
                    SP_CHECK(sp_store(e, address, 4, replacement));
                    write = 1;
                    break;
                }
                case 0x20: SP_CHECK(sp_load(e, address, 4, &loaded)); s->f[rd] = (uint32_t)loaded; break;
                case 0x23: SP_CHECK(sp_load(e, address, 8, &loaded)); sp_set_double_bits(s, rd, loaded); break;
                case 0x21:
                    if (rd > 1) SP_UNSUPPORTED;
                    SP_CHECK(sp_load(e, address, rd ? 8 : 4, &loaded));
                    s->fsr = rd ? loaded : (s->fsr & ~UINT64_C(0xffffffff)) | loaded;
                    break;
                case 0x24: SP_CHECK(sp_store(e, address, 4, s->f[rd])); break;
                case 0x27: SP_CHECK(sp_store(e, address, 8, sp_double_bits(s, rd))); break;
                case 0x25:
                    if (rd > 1) SP_UNSUPPORTED;
                    SP_CHECK(sp_store(e, address, rd ? 8 : 4, s->fsr));
                    break;
                case 0x2d: break; /* prefetch */
                case 0x3c: case 0x3e: { /* CASA/CASXA */
                    const unsigned size = op3 == 0x3c ? 4u : 8u;
                    const int little = sp_cas_order(w);
                    const uint64_t compare = size == 4u ? (uint32_t)b : b, replacement = s->r[rd];
                    if (little < 0) SP_UNSUPPORTED;
                    SP_CHECK(sp_load_order(e, a, size, little, &value));
                    if (value == compare) SP_CHECK(sp_store_order(e, a, size, little, replacement));
                    write = 1;
                    break;
                }
                default: SP_UNSUPPORTED;
            }
            break;
        }
    }
#undef SP_UNSUPPORTED
#undef SP_CHECK
    if (write && rd) s->r[rd] = value;
    s->r[0] = 0;
    if (!wide) {
        for (unsigned i = 0; i < 32; ++i) s->r[i] = (uint32_t)s->r[i];
        next = (uint32_t)next;
        after = (uint32_t)after;
    }
    s->pc = next;
    s->npc = after;
    if (info) info->next_address = s->pc;
    return status;
}

#include "xxemul_sparc_fast.inc"

xxemul_status xxemul_get_sparc_state(const xxemul *e, xxemul_sparc_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_SPARC) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->sparc;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_sparc_state(xxemul *e, const xxemul_sparc_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_SPARC || (state->pc & 3) || (state->npc & 3)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->sparc = *state;
    e->sparc.r[0] = 0;
    e->halted = 0;
    return XXEMUL_STATUS_OK;
}
