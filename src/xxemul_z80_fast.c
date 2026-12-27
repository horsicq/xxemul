/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_internal.h"
#include "xxemul_z80_fast.h"
#include <cdisasm/cdisasm_z80.h>

enum { FC = 1, FN = 2, FP = 4, FX = 8, FH = 16, FY = 32, FZ = 64, FS = 128 };

#define EVEN(v) ((0x9669u >> (((v) ^ ((v) >> 4)) & 15u)) & 1u)
#define BYTE_FLAGS(v) (((v) & (FS | FX | FY)) | ((v) == 0 ? FZ : 0) | (EVEN(v) * FP))
#define FLAG_ROW(v) \
    BYTE_FLAGS(v), BYTE_FLAGS((v) + 1), BYTE_FLAGS((v) + 2), BYTE_FLAGS((v) + 3), \
    BYTE_FLAGS((v) + 4), BYTE_FLAGS((v) + 5), BYTE_FLAGS((v) + 6), BYTE_FLAGS((v) + 7), \
    BYTE_FLAGS((v) + 8), BYTE_FLAGS((v) + 9), BYTE_FLAGS((v) + 10), BYTE_FLAGS((v) + 11), \
    BYTE_FLAGS((v) + 12), BYTE_FLAGS((v) + 13), BYTE_FLAGS((v) + 14), BYTE_FLAGS((v) + 15)
static const uint8_t byte_flags[256] = {
    FLAG_ROW(0x00), FLAG_ROW(0x10), FLAG_ROW(0x20), FLAG_ROW(0x30),
    FLAG_ROW(0x40), FLAG_ROW(0x50), FLAG_ROW(0x60), FLAG_ROW(0x70),
    FLAG_ROW(0x80), FLAG_ROW(0x90), FLAG_ROW(0xa0), FLAG_ROW(0xb0),
    FLAG_ROW(0xc0), FLAG_ROW(0xd0), FLAG_ROW(0xe0), FLAG_ROW(0xf0)
};
#undef FLAG_ROW
#undef BYTE_FLAGS
#undef EVEN

static inline uint32_t word(uint32_t value)
{
    return value & 0xffffu;
}

static inline unsigned byte(uint32_t value)
{
    return value & 0xffu;
}

static inline unsigned high(uint32_t pair)
{
    return pair >> 8;
}

static inline uint32_t with_low(uint32_t pair, unsigned value)
{
    return (pair & 0xff00u) | byte(value);
}

static inline uint32_t with_high(uint32_t pair, unsigned value)
{
    return (pair & 0xffu) | (byte(value) << 8);
}

static inline uint32_t displaced(uint32_t base, unsigned offset)
{
    return word(base + (offset ^ 128u) - 128u);
}

static inline uint32_t read_word(const uint8_t *memory, uint32_t address)
{
    return memory[address] | ((uint32_t)memory[word(address + 1)] << 8);
}

static inline void write_word(uint8_t *memory, uint32_t address, uint32_t value)
{
    memory[address] = (uint8_t)value;
    memory[word(address + 1)] = (uint8_t)(value >> 8);
}

static inline unsigned native_flags(unsigned f, int intel)
{
    return intel ? (f & (FS | FZ | FH | FP | FC)) | 2u : f;
}

static inline unsigned arithmetic_flags(unsigned a, unsigned b, unsigned result, int subtract, int intel)
{
    unsigned half = (a ^ b ^ result) & FH;
    unsigned f = byte_flags[byte(result)] | ((result >> 8) & FC);
    if (intel) {
        if (subtract) half ^= FH;
    } else {
        unsigned overflow = (subtract ? a ^ b : ~(a ^ b)) & (a ^ result) & FS;
        f = (f & ~(unsigned)FP) | (overflow ? FP : 0u) | (subtract ? FN : 0u);
    }
    return f | half;
}

static inline unsigned add_word_flags(unsigned f, uint32_t lhs, uint32_t rhs, uint32_t result, int intel)
{
    unsigned carry = (result >> 16) & FC;
    if (intel) return native_flags((f & ~(unsigned)FC) | carry, intel);
    return (f & (FS | FZ | FP)) | (((lhs ^ rhs ^ result) & 0x1000u) >> 8) |
           (high(result) & (FX | FY)) | carry;
}

static inline unsigned get_register(unsigned reg, uint32_t bc, uint32_t de, uint32_t hl, unsigned a)
{
    switch (reg) {
    case 0: return high(bc);
    case 1: return byte(bc);
    case 2: return high(de);
    case 3: return byte(de);
    case 4: return high(hl);
    case 5: return byte(hl);
    default: return a;
    }
}

static inline void put_register(unsigned reg, unsigned value,
                                uint32_t *bc, uint32_t *de, uint32_t *hl, unsigned *a)
{
    switch (reg) {
    case 0: *bc = with_high(*bc, value); break;
    case 1: *bc = with_low(*bc, value); break;
    case 2: *de = with_high(*de, value); break;
    case 3: *de = with_low(*de, value); break;
    case 4: *hl = with_high(*hl, value); break;
    case 5: *hl = with_low(*hl, value); break;
    default: *a = value; break;
    }
}

static inline unsigned rotate_shift(unsigned op, unsigned v, unsigned *f)
{
    unsigned result, carry;
    switch (op) {
    case 0: carry = v >> 7; result = (v << 1) | carry; break;
    case 1: carry = v & 1; result = (v >> 1) | (carry << 7); break;
    case 2: carry = v >> 7; result = (v << 1) | (*f & FC); break;
    case 3: carry = v & 1; result = (v >> 1) | ((*f & FC) << 7); break;
    case 4: carry = v >> 7; result = v << 1; break;
    case 5: carry = v & 1; result = (v >> 1) | (v & FS); break;
    case 6: carry = v >> 7; result = (v << 1) | 1; break;
    default: carry = v & 1; result = v >> 1; break;
    }
    result = byte(result);
    *f = byte_flags[result] | carry;
    return result;
}

static inline unsigned bit_flags(unsigned f, unsigned value, unsigned xy, unsigned mask)
{
    return (f & FC) | FH | (xy & (FX | FY)) | (!(value & mask) ? FZ | FP : 0) | (value & mask & FS);
}

static inline void alu(unsigned operation, unsigned b, unsigned *acc, unsigned *flags, int intel)
{
    const unsigned a = *acc, f = *flags;
    unsigned result, new_flags;
    switch (operation) {
    case 0: case 1:
        result = a + b + (operation == 1 ? f & FC : 0);
        new_flags = arithmetic_flags(a, b, result, 0, intel);
        break;
    case 2: case 3: case 7:
        result = a - b - (operation == 3 ? f & FC : 0);
        new_flags = arithmetic_flags(a, b, result, 1, intel);
        if (operation == 7) new_flags = (new_flags & ~(unsigned)(FX | FY)) | (b & (FX | FY));
        break;
    default:
        result = operation == 4 ? a & b : operation == 5 ? a ^ b : a | b;
        new_flags = byte_flags[result];
        if (operation == 4 && (!intel || ((a | b) & 8))) new_flags |= FH;
        break;
    }
    *flags = native_flags(new_flags, intel);
    if (operation != 7) *acc = byte(result);
}

static inline unsigned change_byte(unsigned value, unsigned *f, int dec, int intel)
{
    unsigned result = dec ? value - 1 : value + 1;
    unsigned new_flags = arithmetic_flags(value, 1, result, dec, intel);
    *f = native_flags((*f & FC) | (new_flags & ~(unsigned)FC), intel);
    return byte(result);
}

/* Read every instruction from current memory so a guest store can change
 * the next instruction without any invalidation. */
uint64_t xxemul_z80_run_fast_until(xxemul *e, uint64_t limit,
                                 unsigned entry, unsigned first, unsigned count)
{
    uint32_t pc, sp, bc, de, hl, ix, iy, alt_bc, alt_de, alt_hl;
    unsigned a, f, alt_af, i, r, iff1, iff2;
    uint64_t executed = 0;
    uint8_t *memory;
    int intel, undocumented;

    if (!e || !limit || e->arch != XXEMUL_ARCH_Z80 || e->decode_mode != CDISASM_Z80_MODE_16 ||
        e->halted || e->in_step || e->memory_hook || e->debug_traps ||
        e->region_address || e->region_size < 0x10000u || !e->region_data ||
        e->elf_primary || e->linux_process || e->windows || e->dos_mode || e->dos_hlt_waiting)
        return 0;
    intel = e->cpu_id == CDISASM_Z80_CPU_8080;
    if (!intel && e->cpu_id != CDISASM_Z80_CPU_Z80) return 0;

    pc = e->z80.pc;
    sp = e->z80.sp;
    bc = e->z80.bc;
    de = e->z80.de;
    hl = e->z80.hl;
    ix = e->z80.ix;
    iy = e->z80.iy;
    alt_bc = e->z80_bc_alt;
    alt_de = e->z80_de_alt;
    alt_hl = e->z80_hl_alt;
    /* The state API accepts wider pairs. The stepper preserves their upper
     * bits for some operations and clears them for others. */
    if ((pc | sp | bc | de | hl | ix | iy | alt_bc | alt_de | alt_hl) > 0xffffu) return 0;

    a = e->z80.a;
    f = e->z80.f;
    alt_af = e->z80_af_alt;
    i = e->z80_i;
    r = e->z80_r;
    iff1 = e->z80_iff1;
    iff2 = e->z80_iff2;
    memory = e->region_data;
    undocumented = (e->decode_flags.bitmap[0] & CDISASM_Z80_DECODE_UNDOCUMENTED) != 0;

#define IMM8 memory[next]
#define IMM16 read_word(memory, next)
#define ADVANCE(n) (next = word(next + (n)))
#define PUSH(v) do { sp = word(sp - 2); write_word(memory, sp, (v)); } while (0)
#define POP(v) do { (v) = read_word(memory, sp); sp = word(sp + 2); } while (0)
#define RELATIVE(taken) do { \
    value = IMM8; ADVANCE(1); if (taken) next = displaced(next, value); \
} while (0)
#define JUMP(taken) do { \
    value = IMM16; ADVANCE(2); if (taken) next = value; \
} while (0)
#define CALL(taken) do { \
    value = IMM16; ADVANCE(2); if (taken) { PUSH(next); next = value; } \
} while (0)
#define LOAD_ROW(base, store) \
    case (base) + 0: store(high(bc)); break; \
    case (base) + 1: store(byte(bc)); break; \
    case (base) + 2: store(high(de)); break; \
    case (base) + 3: store(byte(de)); break; \
    case (base) + 4: store(high(hl)); break; \
    case (base) + 5: store(byte(hl)); break; \
    case (base) + 6: store(memory[hl]); break; \
    case (base) + 7: store(a); break
#define TO_B(v) (bc = with_high(bc, (v)))
#define TO_C(v) (bc = with_low(bc, (v)))
#define TO_D(v) (de = with_high(de, (v)))
#define TO_E(v) (de = with_low(de, (v)))
#define TO_H(v) (hl = with_high(hl, (v)))
#define TO_L(v) (hl = with_low(hl, (v)))
#define TO_M(v) (memory[hl] = (uint8_t)(v))
#define TO_A(v) (a = (v))
#define ALU_CASE(op, kind, v) case (op): alu((kind), (v), &a, &f, intel); break
#define ALU_ROW(op, kind) \
    ALU_CASE((op) + 0, (kind), high(bc)); ALU_CASE((op) + 1, (kind), byte(bc)); \
    ALU_CASE((op) + 2, (kind), high(de)); ALU_CASE((op) + 3, (kind), byte(de)); \
    ALU_CASE((op) + 4, (kind), high(hl)); ALU_CASE((op) + 5, (kind), byte(hl)); \
    ALU_CASE((op) + 6, (kind), memory[hl]); ALU_CASE((op) + 7, (kind), a)
#define INCDEC(op, dest, src, dec) case (op): dest(change_byte((src), &f, (dec), intel)); break
#define ADD_HL(src) do { \
    value = hl + (src); f = add_word_flags(f, hl, (src), value, intel); hl = word(value); \
} while (0)

    while (executed < limit && pc != entry && pc - first >= count) {
        uint32_t next = word(pc + 1), value, result;
        unsigned op = memory[pc], fetches = 1;
        switch (op) {
        case 0x00: break;
        case 0x01: bc = IMM16; ADVANCE(2); break;
        case 0x11: de = IMM16; ADVANCE(2); break;
        case 0x21: hl = IMM16; ADVANCE(2); break;
        case 0x31: sp = IMM16; ADVANCE(2); break;
        case 0x02: memory[bc] = (uint8_t)a; break;
        case 0x12: memory[de] = (uint8_t)a; break;
        case 0x0a: a = memory[bc]; break;
        case 0x1a: a = memory[de]; break;
        case 0x22: value = IMM16; write_word(memory, value, hl); ADVANCE(2); break;
        case 0x2a: hl = read_word(memory, IMM16); ADVANCE(2); break;
        case 0x32: value = IMM16; memory[value] = (uint8_t)a; ADVANCE(2); break;
        case 0x3a: a = memory[IMM16]; ADVANCE(2); break;
        case 0x03: bc = word(bc + 1); break;
        case 0x13: de = word(de + 1); break;
        case 0x23: hl = word(hl + 1); break;
        case 0x33: sp = word(sp + 1); break;
        case 0x0b: bc = word(bc - 1); break;
        case 0x1b: de = word(de - 1); break;
        case 0x2b: hl = word(hl - 1); break;
        case 0x3b: sp = word(sp - 1); break;
        INCDEC(0x04, TO_B, high(bc), 0);
        INCDEC(0x0c, TO_C, byte(bc), 0);
        INCDEC(0x14, TO_D, high(de), 0);
        INCDEC(0x1c, TO_E, byte(de), 0);
        INCDEC(0x24, TO_H, high(hl), 0);
        INCDEC(0x2c, TO_L, byte(hl), 0);
        INCDEC(0x34, TO_M, memory[hl], 0);
        INCDEC(0x3c, TO_A, a, 0);
        INCDEC(0x05, TO_B, high(bc), 1);
        INCDEC(0x0d, TO_C, byte(bc), 1);
        INCDEC(0x15, TO_D, high(de), 1);
        INCDEC(0x1d, TO_E, byte(de), 1);
        INCDEC(0x25, TO_H, high(hl), 1);
        INCDEC(0x2d, TO_L, byte(hl), 1);
        INCDEC(0x35, TO_M, memory[hl], 1);
        INCDEC(0x3d, TO_A, a, 1);
        case 0x06: TO_B(IMM8); ADVANCE(1); break;
        case 0x0e: TO_C(IMM8); ADVANCE(1); break;
        case 0x16: TO_D(IMM8); ADVANCE(1); break;
        case 0x1e: TO_E(IMM8); ADVANCE(1); break;
        case 0x26: TO_H(IMM8); ADVANCE(1); break;
        case 0x2e: TO_L(IMM8); ADVANCE(1); break;
        case 0x36: value = IMM8; TO_M(value); ADVANCE(1); break;
        case 0x3e: a = IMM8; ADVANCE(1); break;
        case 0x07: case 0x0f: case 0x17: case 0x1f: {
            unsigned carry = (op & 8) ? a & 1 : a >> 7;
            unsigned incoming = (op & 0x10) ? f & FC : carry;
            a = (op & 8) ? (a >> 1) | (incoming << 7) : byte((a << 1) | incoming);
            f = intel ? native_flags((f & ~(unsigned)FC) | carry, intel) :
                        (f & (FS | FZ | FP)) | (a & (FX | FY)) | carry;
            break;
        }
        case 0x08:
            if (intel) goto done;
            value = (a << 8) | f;
            a = high(alt_af); f = byte(alt_af); alt_af = value;
            break;
        case 0x09: ADD_HL(bc); break;
        case 0x19: ADD_HL(de); break;
        case 0x29: ADD_HL(hl); break;
        case 0x39: ADD_HL(sp); break;
        case 0x10:
            if (intel) goto done;
            TO_B(high(bc) - 1);
            RELATIVE(high(bc));
            break;
        case 0x18: if (intel) goto done; RELATIVE(1); break;
        case 0x20: if (intel) goto done; RELATIVE(!(f & FZ)); break;
        case 0x28: if (intel) goto done; RELATIVE(f & FZ); break;
        case 0x30: if (intel) goto done; RELATIVE(!(f & FC)); break;
        case 0x38: if (intel) goto done; RELATIVE(f & FC); break;
        case 0x27: {
            const int subtract = !intel && (f & FN);
            const unsigned carry = (f & FC) || a > 0x99 ? FC : 0;
            unsigned correction = (f & FH) || (a & 15) > 9 ? 6 : 0;
            if (carry) correction += 0x60;
            result = byte(subtract ? a - correction : a + correction);
            f = native_flags(byte_flags[result] | carry | (subtract ? FN : 0) | ((a ^ result) & FH), intel);
            a = result;
            break;
        }
        case 0x2f:
            a ^= 0xffu;
            if (!intel) f = (f & (FS | FZ | FP | FC)) | FH | FN | (a & (FX | FY));
            break;
        case 0x37:
            f = intel ? native_flags(f | FC, intel) : (f & (FS | FZ | FP)) | (a & (FX | FY)) | FC;
            break;
        case 0x3f:
            f = intel ? native_flags(f ^ FC, intel) :
                        (f & (FS | FZ | FP)) | (a & (FX | FY)) | ((f & FC) ? FH : FC);
            break;
        LOAD_ROW(0x40, TO_B);
        LOAD_ROW(0x48, TO_C);
        LOAD_ROW(0x50, TO_D);
        LOAD_ROW(0x58, TO_E);
        LOAD_ROW(0x60, TO_H);
        LOAD_ROW(0x68, TO_L);
        case 0x70: TO_M(high(bc)); break;
        case 0x71: TO_M(byte(bc)); break;
        case 0x72: TO_M(high(de)); break;
        case 0x73: TO_M(byte(de)); break;
        case 0x74: TO_M(high(hl)); break;
        case 0x75: TO_M(byte(hl)); break;
        case 0x77: TO_M(a); break;
        LOAD_ROW(0x78, TO_A);
        ALU_ROW(0x80, 0); ALU_ROW(0x88, 1); ALU_ROW(0x90, 2); ALU_ROW(0x98, 3);
        ALU_ROW(0xa0, 4); ALU_ROW(0xa8, 5); ALU_ROW(0xb0, 6); ALU_ROW(0xb8, 7);
        case 0xc6: alu(0, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xce: alu(1, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xd6: alu(2, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xde: alu(3, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xe6: alu(4, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xee: alu(5, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xf6: alu(6, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xfe: alu(7, IMM8, &a, &f, intel); ADVANCE(1); break;
        case 0xc0: if (!(f & FZ)) POP(next); break;
        case 0xc8: if (f & FZ) POP(next); break;
        case 0xd0: if (!(f & FC)) POP(next); break;
        case 0xd8: if (f & FC) POP(next); break;
        case 0xe0: if (!(f & FP)) POP(next); break;
        case 0xe8: if (f & FP) POP(next); break;
        case 0xf0: if (!(f & FS)) POP(next); break;
        case 0xf8: if (f & FS) POP(next); break;
        case 0xc9: POP(next); break;
        case 0xc1: POP(bc); break;
        case 0xd1: POP(de); break;
        case 0xe1: POP(hl); break;
        case 0xf1: POP(value); a = high(value); f = native_flags(byte(value), intel); break;
        case 0xc5: PUSH(bc); break;
        case 0xd5: PUSH(de); break;
        case 0xe5: PUSH(hl); break;
        case 0xf5: PUSH((a << 8) | f); break;
        case 0xc2: JUMP(!(f & FZ)); break;
        case 0xca: JUMP(f & FZ); break;
        case 0xd2: JUMP(!(f & FC)); break;
        case 0xda: JUMP(f & FC); break;
        case 0xe2: JUMP(!(f & FP)); break;
        case 0xea: JUMP(f & FP); break;
        case 0xf2: JUMP(!(f & FS)); break;
        case 0xfa: JUMP(f & FS); break;
        case 0xc3: next = IMM16; break;
        case 0xe9: next = hl; break;
        case 0xc4: CALL(!(f & FZ)); break;
        case 0xcc: CALL(f & FZ); break;
        case 0xd4: CALL(!(f & FC)); break;
        case 0xdc: CALL(f & FC); break;
        case 0xe4: CALL(!(f & FP)); break;
        case 0xec: CALL(f & FP); break;
        case 0xf4: CALL(!(f & FS)); break;
        case 0xfc: CALL(f & FS); break;
        case 0xcd: CALL(1); break;
        case 0xc7: case 0xcf: case 0xd7: case 0xdf: case 0xe7: case 0xef: case 0xf7: case 0xff:
            PUSH(next); next = op & 0x38; break;
        case 0xd9:
            if (intel) goto done;
            value = bc; bc = alt_bc; alt_bc = value;
            value = de; de = alt_de; alt_de = value;
            value = hl; hl = alt_hl; alt_hl = value;
            break;
        case 0xe3: value = read_word(memory, sp); write_word(memory, sp, hl); hl = value; break;
        case 0xeb: value = de; de = hl; hl = value; break;
        case 0xf3: iff1 = iff2 = 0; break;
        case 0xfb: iff1 = iff2 = 1; break;
        case 0xf9: sp = hl; break;
        case 0xcb: {
            unsigned reg, group, bit;
            if (intel) goto done;
            op = IMM8;
            ADVANCE(1);
            fetches = 2;
            reg = op & 7;
            group = op >> 6;
            bit = (op >> 3) & 7;
            if (!group && bit == 6 && !undocumented) goto done;
            value = reg == 6 ? memory[hl] : get_register(reg, bc, de, hl, a);
            if (group == 1) {
                f = bit_flags(f, value, value, 1u << bit);
                break;
            }
            result = !group ? rotate_shift(bit, value, &f) :
                     group == 2 ? value & ~(1u << bit) : value | (1u << bit);
            if (reg == 6) TO_M(result);
            else put_register(reg, result, &bc, &de, &hl, &a);
            break;
        }
        case 0xed: {
            if (intel) goto done;
            op = IMM8;
            ADVANCE(1);
            fetches = 2;
            switch (op) {
            case 0x44:
                result = 0u - a;
                f = arithmetic_flags(0, a, result, 1, 0);
                a = byte(result);
                break;
            case 0x45: case 0x4d: POP(next); iff1 = iff2; break;
            case 0x47: i = a; break;
            case 0x4f: r = a; fetches = 0; break;
            case 0x57: case 0x5f:
                a = op == 0x57 ? i : (r & 0x80u) | ((r + fetches) & 0x7fu);
                f = (f & FC) | (byte_flags[a] & ~(unsigned)FP) | (iff2 ? FP : 0);
                break;
            case 0x43: value = IMM16; write_word(memory, value, bc); ADVANCE(2); break;
            case 0x4b: bc = read_word(memory, IMM16); ADVANCE(2); break;
            case 0x53: value = IMM16; write_word(memory, value, de); ADVANCE(2); break;
            case 0x5b: de = read_word(memory, IMM16); ADVANCE(2); break;
            case 0x63: case 0x6b:
                if (!undocumented) goto done;
                value = IMM16;
                if (op == 0x63) write_word(memory, value, hl);
                else hl = read_word(memory, value);
                ADVANCE(2);
                break;
            case 0x73: value = IMM16; write_word(memory, value, sp); ADVANCE(2); break;
            case 0x7b: sp = read_word(memory, IMM16); ADVANCE(2); break;
            case 0x42: case 0x4a: case 0x52: case 0x5a: case 0x62: case 0x6a: case 0x72: case 0x7a: {
                unsigned pair = (op >> 4) & 3;
                int subtract = !(op & 8);
                value = pair == 0 ? bc : pair == 1 ? de : pair == 2 ? hl : sp;
                result = subtract ? hl - value - (f & FC) : hl + value + (f & FC);
                f = (high(result) & (FS | FX | FY)) | (!word(result) ? FZ : 0) |
                    (((hl ^ value ^ result) & 0x1000u) >> 8) | ((result >> 16) & FC) |
                    (((subtract ? hl ^ value : ~(hl ^ value)) & (hl ^ result) & 0x8000u) ? FP : 0) |
                    (subtract ? FN : 0);
                hl = word(result);
                break;
            }
            case 0x67: case 0x6f:
                value = memory[hl];
                if (op == 0x6f) {
                    TO_M((value << 4) | (a & 15));
                    a = (a & 0xf0) | (value >> 4);
                } else {
                    TO_M(((a & 15) << 4) | (value >> 4));
                    a = (a & 0xf0) | (value & 15);
                }
                f = (f & FC) | byte_flags[a];
                break;
            case 0xa0: case 0xa1: case 0xa8: case 0xa9:
            case 0xb0: case 0xb1: case 0xb8: case 0xb9: {
                unsigned delta = (op & 8) ? 0xffffu : 1;
                unsigned xy, new_flags;
                value = memory[hl];
                if (op & 1) {
                    result = byte(a - value);
                    new_flags = (f & FC) | FN | (byte_flags[result] & (FS | FZ)) | ((a ^ value ^ result) & FH);
                    xy = result - ((new_flags & FH) != 0);
                } else {
                    memory[de] = (uint8_t)value;
                    de = word(de + delta);
                    new_flags = f & (FS | FZ | FC);
                    xy = a + value;
                }
                hl = word(hl + delta);
                bc = word(bc - 1);
                if ((op & 0x10) && bc && (!(op & 1) || !(new_flags & FZ))) {
                    next = pc;
                    f = new_flags | FP | (high(pc) & (FX | FY));
                } else {
                    f = new_flags | (bc ? FP : 0) | (xy & FX) | ((xy & 2) << 4);
                }
                break;
            }
            default: goto done;
            }
            break;
        }
        case 0xdd: case 0xfd: {
            uint32_t *index = op == 0xdd ? &ix : &iy;
            uint32_t address;
            if (intel) goto done;
            op = IMM8;
            ADVANCE(1);
            fetches = 2;
            switch (op) {
            case 0x09: case 0x19: case 0x29: case 0x39:
                value = op == 0x09 ? bc : op == 0x19 ? de : op == 0x29 ? *index : sp;
                result = *index + value;
                f = add_word_flags(f, *index, value, result, 0);
                *index = word(result);
                break;
            case 0x21: *index = IMM16; ADVANCE(2); break;
            case 0x22: value = IMM16; write_word(memory, value, *index); ADVANCE(2); break;
            case 0x2a: *index = read_word(memory, IMM16); ADVANCE(2); break;
            case 0x23: *index = word(*index + 1); break;
            case 0x2b: *index = word(*index - 1); break;
            case 0x24: case 0x25: case 0x26:
            case 0x2c: case 0x2d: case 0x2e:
                if (!undocumented) goto done;
                if ((op & 7) == 6) {
                    value = IMM8; ADVANCE(1);
                } else {
                    value = (op & 8) ? byte(*index) : high(*index);
                    value = change_byte(value, &f, (op & 1) != 0, 0);
                }
                *index = (op & 8) ? with_low(*index, value) : with_high(*index, value);
                break;
            case 0x34: case 0x35: case 0x36:
                address = displaced(*index, IMM8);
                ADVANCE(1);
                if (op == 0x36) {
                    value = IMM8; ADVANCE(1);
                } else {
                    value = change_byte(memory[address], &f, (op & 1) != 0, 0);
                }
                memory[address] = (uint8_t)value;
                break;
            case 0xcb: {
                unsigned reg, group, bit;
                address = displaced(*index, IMM8);
                ADVANCE(1);
                op = IMM8;
                ADVANCE(1);
                reg = op & 7;
                group = op >> 6;
                bit = (op >> 3) & 7;
                if (!undocumented && (reg != 6 || (!group && bit == 6))) goto done;
                value = memory[address];
                if (group == 1) {
                    f = bit_flags(f, value, high(address), 1u << bit);
                } else {
                    result = !group ? rotate_shift(bit, value, &f) :
                             group == 2 ? value & ~(1u << bit) : value | (1u << bit);
                    memory[address] = (uint8_t)result;
                    if (reg != 6) put_register(reg, result, &bc, &de, &hl, &a);
                }
                break;
            }
            case 0xe1: POP(*index); break;
            case 0xe3: value = read_word(memory, sp); write_word(memory, sp, *index); *index = value; break;
            case 0xe5: PUSH(*index); break;
            case 0xe9: next = *index; break;
            case 0xf9: sp = *index; break;
            default:
                if (op >= 0x40 && op < 0x80 && op != 0x76) {
                    unsigned src = op & 7, dst = (op >> 3) & 7;
                    if (src == 6 || dst == 6) {
                        address = displaced(*index, IMM8);
                        ADVANCE(1);
                        if (src == 6) put_register(dst, memory[address], &bc, &de, &hl, &a);
                        else memory[address] = (uint8_t)get_register(src, bc, de, hl, a);
                    } else {
                        if (!undocumented || (src != 4 && src != 5 && dst != 4 && dst != 5)) goto done;
                        value = get_register(src, bc, de, *index, a);
                        put_register(dst, value, &bc, &de, index, &a);
                    }
                } else if (op >= 0x80 && op < 0xc0) {
                    unsigned src = op & 7;
                    if (src == 6) {
                        address = displaced(*index, IMM8);
                        ADVANCE(1);
                        value = memory[address];
                    } else {
                        if (!undocumented || (src != 4 && src != 5)) goto done;
                        value = src == 4 ? high(*index) : byte(*index);
                    }
                    alu((op >> 3) & 7, value, &a, &f, 0);
                } else {
                    goto done;
                }
                break;
            }
            break;
        }
        /* The caller handles HALT, port I/O and decoder errors. */
        default: goto done;
        }
        if (!intel) r = (r & 0x80u) | ((r + fetches) & 0x7fu);
        pc = next;
        ++executed;
    }

done:
#undef ADD_HL
#undef INCDEC
#undef ALU_ROW
#undef ALU_CASE
#undef TO_A
#undef TO_M
#undef TO_L
#undef TO_H
#undef TO_E
#undef TO_D
#undef TO_C
#undef TO_B
#undef LOAD_ROW
#undef CALL
#undef JUMP
#undef RELATIVE
#undef POP
#undef PUSH
#undef ADVANCE
#undef IMM16
#undef IMM8
    if (!executed) return 0;
    e->z80.pc = pc;
    e->z80.sp = sp;
    e->z80.bc = bc;
    e->z80.de = de;
    e->z80.hl = hl;
    e->z80.ix = ix;
    e->z80.iy = iy;
    e->z80.a = (uint8_t)a;
    e->z80.f = (uint8_t)f;
    e->z80_bc_alt = alt_bc;
    e->z80_de_alt = alt_de;
    e->z80_hl_alt = alt_hl;
    e->z80_af_alt = (uint16_t)alt_af;
    e->z80_i = (uint8_t)i;
    e->z80_r = (uint8_t)r;
    e->z80_iff1 = (uint8_t)iff1;
    e->z80_iff2 = (uint8_t)iff2;
    /* Match the shared step wrapper's bookkeeping after any retirement. */
    if (!e->step_trace) xxemul_step_trace_init(e);
    e->windows_native_policy_locked = 1;
    e->x86_rep_partial = 0;
    e->x86_fetching = 0;
    return executed;
}

uint64_t xxemul_z80_run_fast(xxemul *e, uint64_t limit)
{
    return xxemul_z80_run_fast_until(e, limit, 0x10000u, 0, 0);
}
