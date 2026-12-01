/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_internal.h"
#include <cdisasm/cdisasm_z80.h>
#include <string.h>

enum { FC = 1, FN = 2, FP = 4, FX = 8, FH = 16, FY = 32, FZ = 64, FS = 128 };

static int intel(const xxemul *e)
{
    return e->cpu_id == CDISASM_Z80_CPU_8080 || e->cpu_id == CDISASM_Z80_CPU_8085;
}

static uint32_t word_mask(const xxemul *e)
{
    return e->decode_mode == 24 ? 0xffffffu : 0xffffu;
}

static uint32_t physical(const xxemul *e, uint32_t offset)
{
    if (e->decode_mode == 16 && (e->cpu_id == CDISASM_Z80_CPU_EZ80 || e->cpu_id == CDISASM_Z80_CPU_EZ80_ADL))
        return ((uint32_t)e->z80.mbase << 16) | (offset & 0xffffu);
    return offset & word_mask(e);
}

void xxemul_z80_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    e->z80.mbase = (uint8_t)(entry >> 16);
    e->z80.pc = physical(e, (uint32_t)entry);
    e->z80.sp = (uint32_t)stack_top & word_mask(e);
    if (intel(e)) e->z80.f = 2;
}

uint64_t xxemul_z80_stack_address(const xxemul *e)
{
    return physical(e, e->z80.sp);
}

static xxemul_status decode(xxemul *e, cdisasm_z80_instruction *ins)
{
    uint8_t bytes[CDISASM_Z80_MAX_LENGTH];
    uint32_t mask = word_mask(e), pc = e->z80.pc & mask;
    size_t before_wrap = mask - pc + 1u;
    size_t limit = before_wrap < sizeof(bytes) ? before_wrap : sizeof(bytes);
    size_t available = xxemul_fetch_bytes(e, e->z80.pc, bytes, limit);
    if (available == before_wrap && available < sizeof(bytes))
        available += xxemul_fetch_bytes(e, physical(e, 0), bytes + available, sizeof(bytes) - available);
    if (available && cdisasm_z80_decode(xxemul_decode_cpu(e), e->decode_mode, bytes, available, pc, &e->decode_flags, ins))
        return XXEMUL_STATUS_OK;
    if (available && ins->status != CDISASM_STATUS_TRUNCATED) return XXEMUL_STATUS_DECODE_ERROR;
    if (e->in_step) {
        e->fault_address = physical(e, pc + (uint32_t)available);
        e->fault_access = 8;
        e->fault_address_valid = 1;
    }
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

/* Work in Z80 flag positions internally and expose each processor's layout. */
static unsigned flags(const xxemul *e)
{
    unsigned f = e->z80.f;
    if (e->cpu_id == CDISASM_Z80_CPU_SM83)
        return ((f & 0x80) ? FZ : 0) | ((f & 0x40) ? FN : 0) | ((f & 0x20) ? FH : 0) | ((f & 0x10) ? FC : 0);
    return f;
}

static void set_flags(xxemul *e, unsigned f)
{
    if (e->cpu_id == CDISASM_Z80_CPU_SM83)
        f = ((f & FZ) ? 0x80 : 0) | ((f & FN) ? 0x40 : 0) | ((f & FH) ? 0x20 : 0) | ((f & FC) ? 0x10 : 0);
    else if (intel(e))
        f = (f & (FS | FZ | FH | FP | FC)) | 2;
    e->z80.f = (uint8_t)f;
}

static unsigned szxy(unsigned value)
{
    value &= 0xffu;
    return (value & (FS | FY | FX)) | (!value ? FZ : 0);
}

static unsigned parity(unsigned value)
{
    value ^= value >> 4;
    return (0x9669u >> (value & 15u)) & 1u ? FP : 0;
}

/* A byte register is a slice of a register pair. */
static uint32_t *pair(xxemul_z80_state *r, unsigned reg, unsigned *shift)
{
    *shift = 0;
    switch (reg) {
    case CDISASM_Z80_REG_B: *shift = 8; /* fall through */
    case CDISASM_Z80_REG_C: case CDISASM_Z80_REG_BC: return &r->bc;
    case CDISASM_Z80_REG_D: *shift = 8; /* fall through */
    case CDISASM_Z80_REG_E: case CDISASM_Z80_REG_DE: return &r->de;
    case CDISASM_Z80_REG_H: *shift = 8; /* fall through */
    case CDISASM_Z80_REG_L: case CDISASM_Z80_REG_HL: return &r->hl;
    case CDISASM_Z80_REG_IXH: *shift = 8; /* fall through */
    case CDISASM_Z80_REG_IXL: case CDISASM_Z80_REG_IX: return &r->ix;
    case CDISASM_Z80_REG_IYH: *shift = 8; /* fall through */
    case CDISASM_Z80_REG_IYL: case CDISASM_Z80_REG_IY: return &r->iy;
    case CDISASM_Z80_REG_SP: return &r->sp;
    default: return NULL;
    }
}

static uint32_t reg_mask(const xxemul *e, unsigned reg)
{
    if (reg == CDISASM_Z80_REG_AF) return 0xffffu;
    if ((reg >= CDISASM_Z80_REG_BC && reg <= CDISASM_Z80_REG_SP) || reg == CDISASM_Z80_REG_IX || reg == CDISASM_Z80_REG_IY)
        return word_mask(e);
    return 0xffu;
}

static xxemul_status reg_access(xxemul *e, unsigned reg, uint32_t *value, int write)
{
    uint32_t mask = reg_mask(e, reg);
    uint8_t *byte = NULL;
    uint32_t *p;
    unsigned shift;
    if (reg == CDISASM_Z80_REG_A) byte = &e->z80.a;
    if (reg == CDISASM_Z80_REG_F) byte = &e->z80.f;
    if (reg == CDISASM_Z80_REG_MB && e->decode_mode == 24) byte = &e->z80.mbase;
    if (byte) {
        if (write) *byte = (uint8_t)*value;
        else *value = *byte;
    } else if (reg == CDISASM_Z80_REG_AF) {
        if (write) {
            e->z80.a = (uint8_t)(*value >> 8);
            e->z80.f = (uint8_t)*value;
            set_flags(e, flags(e));
        } else *value = ((unsigned)e->z80.a << 8) | e->z80.f;
    } else {
        p = pair(&e->z80, reg, &shift);
        if (!p) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (write) *p = (*p & ~(mask << shift)) | ((*value & mask) << shift);
        else *value = (*p >> shift) & mask;
    }
    return XXEMUL_STATUS_OK;
}

/* A multibyte access wraps at the address-width boundary. Preflight both
 * halves of a wrapped store before changing the first mapped byte. */
static xxemul_status memory(xxemul *e, uint32_t offset, unsigned size, uint32_t *value, int write)
{
    uint8_t bytes[3], previous[3];
    uint32_t address = physical(e, offset), wrapped = physical(e, 0);
    uint32_t span = word_mask(e) - (offset & word_mask(e)) + 1;
    unsigned first = span < size ? span : size, i;
    xxemul_status status;
    if (size == 0 || size > sizeof(bytes)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (write) {
        if (first < size) {
            status = xxemul_read_memory(e, address, previous, first);
            if (status == XXEMUL_STATUS_OK) status = xxemul_read_memory(e, wrapped, previous, size - first);
            if (status != XXEMUL_STATUS_OK) {
                if (e->in_step) e->fault_access = 1;
                return status;
            }
        }
        for (i = 0; i < size; ++i) bytes[i] = (uint8_t)(*value >> (8 * i));
        status = xxemul_write_memory(e, address, bytes, first);
        if (status == XXEMUL_STATUS_OK && first < size) status = xxemul_write_memory(e, wrapped, bytes + first, size - first);
    } else {
        status = xxemul_read_memory(e, address, bytes, first);
        if (status == XXEMUL_STATUS_OK && first < size) status = xxemul_read_memory(e, wrapped, bytes + first, size - first);
        if (status == XXEMUL_STATUS_OK) {
            *value = 0;
            for (i = 0; i < size; ++i) *value |= (uint32_t)bytes[i] << (8 * i);
        }
    }
    if (status == XXEMUL_STATUS_OK && e->in_step && e->memory_hook) {
        e->memory_hook(e->memory_hook_context, address, first, write);
        if (first < size) e->memory_hook(e->memory_hook_context, wrapped, size - first, write);
    }
    return status;
}

static xxemul_status access_operand(xxemul *e, const cdisasm_z80_operand *op, unsigned size, uint32_t *value, int write)
{
    uint32_t base = 0, address;
    unsigned reg = op->index ? op->index : op->reg;
    xxemul_status status;
    if (op->type == CDISASM_Z80_OP_REGISTER) return reg_access(e, op->reg, value, write);
    if (!write && (op->type == CDISASM_Z80_OP_IMMEDIATE || op->type == CDISASM_Z80_OP_ADDRESS)) {
        *value = op->type == CDISASM_Z80_OP_ADDRESS ? (uint32_t)op->target : op->raw;
        return XXEMUL_STATUS_OK;
    }
    if (op->type != CDISASM_Z80_OP_MEMORY && op->address_mode != CDISASM_Z80_AM_HIGH_IO)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (reg && (status = reg_access(e, reg, &base, 0)) != XXEMUL_STATUS_OK) return status;
    address = base + (uint32_t)op->value + (op->address_mode == CDISASM_Z80_AM_HIGH_IO ? 0xff00u : 0u);
    status = memory(e, address, size, value, write);
    if (status == XXEMUL_STATUS_OK && op->update) {
        base += op->update;
        status = reg_access(e, reg, &base, 1);
    }
    return status;
}

static unsigned operand_size(const xxemul *e, const cdisasm_z80_operand *op)
{
    if (op->type != CDISASM_Z80_OP_REGISTER) return op->size ? op->size : 1;
    return reg_mask(e, op->reg) == 0xff ? 1 : reg_mask(e, op->reg) == 0xffff ? 2 : 3;
}

static xxemul_status stack(xxemul *e, uint32_t *value, int push)
{
    unsigned size = e->decode_mode == 24 ? 3 : 2;
    uint32_t pos = push ? e->z80.sp - size : e->z80.sp;
    xxemul_status status = memory(e, pos, size, value, push);
    if (status == XXEMUL_STATUS_OK) e->z80.sp = (push ? pos : pos + size) & word_mask(e);
    return status;
}

static unsigned arithmetic_flags(const xxemul *e, unsigned a, unsigned b, unsigned result, int subtract)
{
    unsigned half = (a ^ b ^ result) & FH;
    unsigned overflow = (subtract ? a ^ b : ~(a ^ b)) & (a ^ result) & 0x80;
    if (subtract && intel(e)) half ^= FH;
    return szxy(result) | half | (result & 0x100u ? FC : 0) | (subtract ? FN : 0) |
           (intel(e) ? parity(result & 0xffu) : overflow ? FP : 0);
}

static int condition(unsigned opcode, unsigned f)
{
    static const unsigned bits[] = {FZ, FC, FP, FS};
    unsigned index = (opcode >> 3) & 7;
    return !!(f & bits[index >> 1]) == (int)(index & 1);
}

static xxemul_status accumulator(xxemul *e, const cdisasm_z80_instruction *ins, unsigned operation)
{
    unsigned a = e->z80.a, f = flags(e), r;
    uint32_t b;
    xxemul_status status = access_operand(e, &ins->operand[ins->operand_count - 1], 1, &b, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    switch (operation) {
    case 0: case 1:
        r = a + b + (operation == 1 && (f & FC));
        f = arithmetic_flags(e, a, b, r, 0);
        break;
    case 2: case 3: case 7:
        r = a - b - (operation == 3 && (f & FC));
        f = arithmetic_flags(e, a, b, r, 1);
        if (operation == 7) f = (f & ~(FX | FY)) | (b & (FX | FY));
        break;
    default:
        r = operation == 4 ? a & b : operation == 5 ? a ^ b : a | b;
        f = szxy(r) | parity(r);
        if (operation == 4 && (e->cpu_id != CDISASM_Z80_CPU_8080 || ((a | b) & 8))) f |= FH;
        break;
    }
    set_flags(e, f);
    if (operation != 7) e->z80.a = (uint8_t)r;
    return XXEMUL_STATUS_OK;
}

static xxemul_status bit_operation(xxemul *e, const cdisasm_z80_instruction *ins, const cdisasm_z80_form *form)
{
    unsigned operation = (form->opcode >> 3) & 7, group = form->opcode >> 6;
    unsigned src = group ? 1 : 0, f = flags(e), mask = 1u << operation;
    uint32_t v, result = 0;
    xxemul_status status = access_operand(e, &ins->operand[src], 1, &v, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    if (group == 1) {
        unsigned xy = v;
        if (ins->operand[src].index) {
            uint32_t index;
            status = reg_access(e, ins->operand[src].index, &index, 0);
            if (status != XXEMUL_STATUS_OK) return status;
            xy = (index + (uint32_t)ins->operand[src].value) >> 8;
        }
        set_flags(e, (f & FC) | FH | (xy & (FX | FY)) | (!(v & mask) ? FZ | FP : 0) | (v & mask & FS));
        return XXEMUL_STATUS_OK;
    }
    if (group) {
        result = group == 2 ? v & ~mask : v | mask;
    } else {
        unsigned carry = 0;
        switch (operation) {
        case 0: carry = v >> 7; result = (v << 1) | carry; break;
        case 1: carry = v & 1; result = (v >> 1) | (carry << 7); break;
        case 2: carry = v >> 7; result = (v << 1) | (f & FC); break;
        case 3: carry = v & 1; result = (v >> 1) | ((f & FC) << 7); break;
        case 4: carry = v >> 7; result = v << 1; break;
        case 5: carry = v & 1; result = (v >> 1) | (v & FS); break;
        case 6:
            if (e->cpu_id == CDISASM_Z80_CPU_SM83) result = (v << 4) | (v >> 4);
            else { carry = v >> 7; result = (v << 1) | 1; }
            break;
        case 7: carry = v & 1; result = v >> 1; break;
        }
        result &= 0xffu;
        set_flags(e, szxy(result) | parity(result) | carry);
    }
    status = access_operand(e, &ins->operand[src], 1, &result, 1);
    /* Undocumented indexed forms also copy the result into a register. */
    if (status == XXEMUL_STATUS_OK && ins->operand_count > src + 1)
        status = access_operand(e, &ins->operand[src + 1], 1, &result, 1);
    return status;
}

static xxemul_status execute(xxemul *e, const cdisasm_z80_instruction *ins, uint32_t *next)
{
    const cdisasm_z80_form *form = &cdisasm_z80_forms()[ins->form_id];
    const cdisasm_z80_operand *dst = &ins->operand[0], *src = &ins->operand[1];
    const char *name = cdisasm_z80_name(ins->name_id);
    unsigned op = form->opcode, size, f = flags(e);
    uint32_t v = 0, other = 0, result;
    xxemul_status status;
#define IS(s) (strcmp(name, (s)) == 0)
#define TRY(call) do { status = (call); if (status != XXEMUL_STATUS_OK) return status; } while (0)
    if (form->width_prefix) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (form->page == CDISASM_Z80_PAGE_CB || form->page == CDISASM_Z80_PAGE_DDCB || form->page == CDISASM_Z80_PAGE_FDCB)
        return bit_operation(e, ins, form);
    if (IS("nop")) return XXEMUL_STATUS_OK;
    if (IS("halt") || IS("stop") || IS("slp")) return XXEMUL_STATUS_HALTED;
    if (IS("mlt")) {
        TRY(access_operand(e, dst, 2, &v, 0));
        v = (v & 255) * ((v >> 8) & 255);
        return access_operand(e, dst, 2, &v, 1);
    }
    if (e->cpu_id == CDISASM_Z80_CPU_SM83 && form->page == CDISASM_Z80_PAGE_BASE && (op == 0xe8 || op == 0xf8)) {
        uint32_t sp = e->z80.sp;
        result = (sp + (uint32_t)src->value) & 0xffffu;
        set_flags(e, (((sp & 15) + (src->raw & 15)) > 15 ? FH : 0) | (((sp & 255) + (src->raw & 255)) > 255 ? FC : 0));
        return access_operand(e, dst, 2, &result, 1);
    }
    if (IS("ld") || IS("ldh")) {
        if (ins->operand_count != 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        size = dst->type == CDISASM_Z80_OP_REGISTER ? operand_size(e, dst) :
               src->type == CDISASM_Z80_OP_REGISTER ? operand_size(e, src) : operand_size(e, dst);
        TRY(access_operand(e, src, size, &v, 0));
        return access_operand(e, dst, size, &v, 1);
    }
    if (IS("inc") || IS("dec")) {
        int dec = IS("dec");
        size = operand_size(e, dst);
        TRY(access_operand(e, dst, size, &v, 0));
        result = dec ? v - 1 : v + 1;
        if (size == 1) set_flags(e, (f & FC) | (arithmetic_flags(e, v, 1, result, dec) & ~FC));
        return access_operand(e, dst, size, &result, 1);
    }
    if (IS("add") && operand_size(e, dst) > 1) {
        unsigned mask = word_mask(e);
        TRY(access_operand(e, dst, operand_size(e, dst), &v, 0));
        TRY(access_operand(e, src, operand_size(e, src), &other, 0));
        result = v + other;
        if (intel(e)) f = (f & ~FC) | (result > mask ? FC : 0);
        else {
            unsigned half = mask == 0xffffffu ? 0x100000u : 0x1000u;
            f = (f & (FS | FZ | FP)) | (((v ^ other ^ result) & half) ? FH : 0) |
                (result > mask ? FC : 0) | ((result >> (mask == 0xffffffu ? 16 : 8)) & (FX | FY));
        }
        set_flags(e, f);
        return access_operand(e, dst, operand_size(e, dst), &result, 1);
    }
    if (form->page != CDISASM_Z80_PAGE_ED && ((op >= 0x80 && op <= 0xbf) || (op & 0xc7) == 0xc6))
        return accumulator(e, ins, (op >> 3) & 7);
    if (IS("push") || IS("pop")) {
        if (IS("push")) {
            TRY(access_operand(e, dst, operand_size(e, dst), &v, 0));
            return stack(e, &v, 1);
        }
        TRY(stack(e, &v, 0));
        return access_operand(e, dst, operand_size(e, dst), &v, 1);
    }
    if (IS("djnz")) {
        TRY(reg_access(e, CDISASM_Z80_REG_B, &v, 0));
        v = (v - 1) & 255;
        TRY(reg_access(e, CDISASM_Z80_REG_B, &v, 1));
        if (v) *next = (uint32_t)dst->target;
        return XXEMUL_STATUS_OK;
    }
    if (IS("jr") || IS("jp") || IS("ret") || IS("call") || IS("rst")) {
        const cdisasm_z80_operand *target = dst;
        if (dst->type == CDISASM_Z80_OP_CONDITION) {
            if (!condition(IS("jr") ? op - 0x20 : op, f)) return XXEMUL_STATUS_OK;
            target = src;
        }
        if (IS("ret")) {
            TRY(stack(e, &v, 0));
        } else {
            TRY(access_operand(e, target, 1, &v, 0));
            if (IS("call") || IS("rst")) TRY(stack(e, next, 1));
        }
        *next = v;
        return XXEMUL_STATUS_OK;
    }
    if (IS("rlca") || IS("rla") || IS("rrca") || IS("rra")) {
        unsigned a = e->z80.a, left = !(op & 8);
        unsigned c = left ? a >> 7 : a & 1;
        unsigned incoming = op & 0x10 ? f & FC : c;
        e->z80.a = (uint8_t)(left ? (a << 1) | incoming : (a >> 1) | (incoming << 7));
        if (intel(e)) f = (f & ~FC) | c;
        else f = (e->cpu_id == CDISASM_Z80_CPU_SM83 ? 0 : f & (FS | FZ | FP)) | (e->z80.a & (FY | FX)) | c;
        set_flags(e, f);
        return XXEMUL_STATUS_OK;
    }
    if (IS("cpl") || IS("scf") || IS("ccf")) {
        if (IS("cpl")) {
            e->z80.a = (uint8_t)~e->z80.a;
            if (intel(e)) return XXEMUL_STATUS_OK;
            f = (f & (FS | FZ | FP | FC)) | FH | FN;
        } else if (intel(e)) {
            f = IS("scf") ? f | FC : f ^ FC;
        } else {
            f = (f & (FS | FZ | FP)) | (IS("scf") || !(f & FC) ? FC : e->cpu_id == CDISASM_Z80_CPU_SM83 ? 0 : FH);
        }
        set_flags(e, f | (e->z80.a & (FX | FY)));
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#undef TRY
#undef IS
}

xxemul_status xxemul_z80_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_z80_instruction ins;
    xxemul_z80_state before = e->z80;
    xxemul_status status = decode(e, &ins);
    uint32_t next;
    if (info) info->address = info->next_address = before.pc;
    if (status != XXEMUL_STATUS_OK) return status;
    if (info) {
        info->size = ins.length;
        info->instruction_id = ins.name_id;
    }
    next = (before.pc + ins.length) & word_mask(e);
    status = execute(e, &ins, &next);
    if (status == XXEMUL_STATUS_OK || status == XXEMUL_STATUS_HALTED) {
        e->z80.pc = physical(e, next);
        if (info) info->next_address = e->z80.pc;
        if (status == XXEMUL_STATUS_HALTED) e->halted = 1;
    } else {
        e->z80 = before;
    }
    return status;
}

size_t xxemul_z80_format_current(xxemul *e, char *buffer, size_t size)
{
    cdisasm_z80_instruction ins;
    if (decode(e, &ins) != XXEMUL_STATUS_OK) return 0;
    return cdisasm_z80_format(&ins, intel(e) ? CDISASM_Z80_FORMAT_INTEL_MNEMONICS : 0, buffer, size);
}
