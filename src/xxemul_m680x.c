/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_retro_memory.h"
#include <cdisasm/cdisasm_m680x.h>

static int small_core(const xxemul *e)
{
    return e->cpu_id >= CDISASM_M680X_CPU_6805 && e->cpu_id <= CDISASM_M680X_CPU_68HCS08;
}

static int hc08(const xxemul *e)
{
    return e->cpu_id == CDISASM_M680X_CPU_68HC08 || e->cpu_id == CDISASM_M680X_CPU_68HCS08;
}

static int core09(const xxemul *e)
{
    return e->cpu_id == CDISASM_M680X_CPU_6809 || e->cpu_id == CDISASM_M680X_CPU_HD6309;
}

typedef struct { uint8_t n, z, v, h, i; } condition_bits;

static condition_bits conditions(const xxemul *e)
{
    if (small_core(e)) return (condition_bits){4, 2, hc08(e) ? 128 : 0, 16, 8};
    return (condition_bits){8, 4, 2, 32, 16};
}

void xxemul_m680x_init(xxemul *e, uint64_t entry, uint64_t top)
{
    e->m680x.pc = (uint16_t)entry;
    e->m680x.cc = conditions(e).i;
    if (core09(e) || e->cpu_id == CDISASM_M680X_CPU_68HC12) e->m680x.sp = (uint16_t)top;
    else if (e->cpu_id == CDISASM_M680X_CPU_6805) e->m680x.sp = 0x7f;
    else if (e->cpu_id == CDISASM_M680X_CPU_68HC05) e->m680x.sp = 0xff;
    else e->m680x.sp = (uint16_t)(top - 1);
    if (small_core(e)) e->m680x.cc |= hc08(e) ? 0x60 : 0xe0;
}

static xxemul_status decode(xxemul *e, cdisasm_m680x_instruction *ins)
{
    uint8_t bytes[CDISASM_M680X_MAX_LENGTH];
    uint16_t pc = e->m680x.pc;
    size_t n = retro_fetch(e, pc, bytes, sizeof(bytes));
    if (cdisasm_m680x_decode(e->cpu_id, e->decode_mode, bytes, n, pc, &e->decode_flags, ins))
        return XXEMUL_STATUS_OK;
    return retro_decode_error(e, pc, n, ins->status);
}

size_t xxemul_m680x_format_current(xxemul *e, char *out, size_t size)
{
    cdisasm_m680x_instruction ins;
    return decode(e, &ins) == XXEMUL_STATUS_OK ? cdisasm_m680x_format(&ins, 0, out, size) : 0;
}

static xxemul_status memory(xxemul *e, uint16_t address, unsigned width, unsigned *value, int write)
{
    uint8_t bytes[2] = {(uint8_t)(width == 2 ? *value >> 8 : *value), (uint8_t)*value};
    xxemul_status status = retro_access(e, address, (uint16_t)(address + 1), bytes, width, write);
    if (status == XXEMUL_STATUS_OK && !write) *value = width == 2 ? (unsigned)bytes[0] << 8 | bytes[1] : bytes[0];
    return status;
}

static unsigned getreg(const xxemul_m680x_state *r, unsigned reg)
{
    switch (reg) {
    case CDISASM_M680X_REG_A: return r->a;
    case CDISASM_M680X_REG_B: return r->b;
    case CDISASM_M680X_REG_E: return r->e;
    case CDISASM_M680X_REG_F: return r->f;
    case CDISASM_M680X_REG_D: return r->a << 8 | r->b;
    case CDISASM_M680X_REG_W: return r->e << 8 | r->f;
    case CDISASM_M680X_REG_X: return r->x;
    case CDISASM_M680X_REG_Y: return r->y;
    case CDISASM_M680X_REG_U: return r->u;
    case CDISASM_M680X_REG_V: return r->v;
    case CDISASM_M680X_REG_S: case CDISASM_M680X_REG_SP: return r->sp;
    case CDISASM_M680X_REG_PC: return r->pc;
    case CDISASM_M680X_REG_HX: return r->h << 8 | (r->x & 255);
    default: return 0;
    }
}

static void setreg(xxemul_m680x_state *r, unsigned reg, unsigned value)
{
    switch (reg) {
    case CDISASM_M680X_REG_A: r->a = (uint8_t)value; break;
    case CDISASM_M680X_REG_B: r->b = (uint8_t)value; break;
    case CDISASM_M680X_REG_E: r->e = (uint8_t)value; break;
    case CDISASM_M680X_REG_F: r->f = (uint8_t)value; break;
    case CDISASM_M680X_REG_D: r->a = (uint8_t)(value >> 8); r->b = (uint8_t)value; break;
    case CDISASM_M680X_REG_W: r->e = (uint8_t)(value >> 8); r->f = (uint8_t)value; break;
    case CDISASM_M680X_REG_X: r->x = (uint16_t)value; break;
    case CDISASM_M680X_REG_Y: r->y = (uint16_t)value; break;
    case CDISASM_M680X_REG_U: r->u = (uint16_t)value; break;
    case CDISASM_M680X_REG_S: r->sp = (uint16_t)value; break;
    case CDISASM_M680X_REG_HX: r->h = (uint8_t)(value >> 8); r->x = (uint8_t)value; break;
    }
}

static xxemul_status effective_address(xxemul *e, const xxemul_m680x_state *r, const cdisasm_m680x_operand *o, uint16_t *address)
{
    unsigned v;
    switch (o->address_mode) {
    case CDISASM_M680X_AM_DIRECT:
        v = (core09(e) ? (unsigned)r->dp << 8 : 0) | o->raw;
        break;
    case CDISASM_M680X_AM_EXTENDED: v = o->raw; break;
    case CDISASM_M680X_AM_INDEXED:
        if (o->update) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (o->flags & CDISASM_M680X_OPERAND_RELATIVE) v = (unsigned)o->target;
        else {
            unsigned base = getreg(r, o->index), offset = (unsigned)o->value;
            if (small_core(e) && o->index == CDISASM_M680X_REG_X)
                base = hc08(e) ? getreg(r, CDISASM_M680X_REG_HX) : (uint8_t)r->x;
            if (o->offset_reg) {
                unsigned reg = o->offset_reg;
                offset = getreg(r, reg);
                if (e->cpu_id != CDISASM_M680X_CPU_68HC12 &&
                    (reg == CDISASM_M680X_REG_A || reg == CDISASM_M680X_REG_B ||
                     reg == CDISASM_M680X_REG_E || reg == CDISASM_M680X_REG_F) && (offset & 128))
                    offset -= 256;
            }
            v = base + offset;
        }
        break;
    default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (o->indirect) {
        xxemul_status status = memory(e, (uint16_t)v, 2, &v, 0);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    *address = (uint16_t)v;
    return XXEMUL_STATUS_OK;
}

typedef enum { OP_LOAD, OP_STORE, OP_ADD, OP_ADC, OP_SUB, OP_SBC, OP_CMP, OP_AND, OP_OR, OP_EOR, OP_BIT } operation;
typedef struct { const char *name; operation op; unsigned reg; } data_op;
#define DATA(name, op, reg) {name, op, CDISASM_M680X_REG_##reg}
static const data_op data_ops[] = {
    DATA("lda",OP_LOAD,A), DATA("ldaa",OP_LOAD,A), DATA("ldb",OP_LOAD,B), DATA("ldab",OP_LOAD,B),
    DATA("ldd",OP_LOAD,D), DATA("ldx",OP_LOAD,X), DATA("ldy",OP_LOAD,Y), DATA("ldu",OP_LOAD,U), DATA("lds",OP_LOAD,S),
    DATA("lde",OP_LOAD,E), DATA("ldf",OP_LOAD,F), DATA("ldw",OP_LOAD,W), DATA("ldhx",OP_LOAD,HX),
    DATA("sta",OP_STORE,A), DATA("staa",OP_STORE,A), DATA("stb",OP_STORE,B), DATA("stab",OP_STORE,B),
    DATA("std",OP_STORE,D), DATA("stx",OP_STORE,X), DATA("sty",OP_STORE,Y), DATA("stu",OP_STORE,U), DATA("sts",OP_STORE,S),
    DATA("ste",OP_STORE,E), DATA("stf",OP_STORE,F), DATA("stw",OP_STORE,W), DATA("sthx",OP_STORE,HX),
    DATA("add",OP_ADD,A), DATA("adda",OP_ADD,A), DATA("addb",OP_ADD,B), DATA("addd",OP_ADD,D),
    DATA("adde",OP_ADD,E), DATA("addf",OP_ADD,F), DATA("addw",OP_ADD,W),
    DATA("adc",OP_ADC,A), DATA("adca",OP_ADC,A), DATA("adcb",OP_ADC,B), DATA("adcd",OP_ADC,D),
    DATA("sub",OP_SUB,A), DATA("suba",OP_SUB,A), DATA("subb",OP_SUB,B), DATA("subd",OP_SUB,D),
    DATA("sube",OP_SUB,E), DATA("subf",OP_SUB,F), DATA("subw",OP_SUB,W),
    DATA("sbc",OP_SBC,A), DATA("sbca",OP_SBC,A), DATA("sbcb",OP_SBC,B), DATA("sbcd",OP_SBC,D),
    DATA("cmp",OP_CMP,A), DATA("cmpa",OP_CMP,A), DATA("cmpb",OP_CMP,B), DATA("cmpd",OP_CMP,D),
    DATA("cmpx",OP_CMP,X), DATA("cmpy",OP_CMP,Y), DATA("cmps",OP_CMP,S), DATA("cmpu",OP_CMP,U),
    DATA("cmpw",OP_CMP,W), DATA("cmpe",OP_CMP,E), DATA("cmpf",OP_CMP,F),
    DATA("cpx",OP_CMP,X), DATA("cpy",OP_CMP,Y), DATA("cpd",OP_CMP,D), DATA("cps",OP_CMP,S), DATA("cphx",OP_CMP,HX),
    DATA("and",OP_AND,A), DATA("anda",OP_AND,A), DATA("andb",OP_AND,B), DATA("andd",OP_AND,D),
    DATA("ora",OP_OR,A), DATA("oraa",OP_OR,A), DATA("orb",OP_OR,B), DATA("orab",OP_OR,B), DATA("ord",OP_OR,D),
    DATA("eor",OP_EOR,A), DATA("eora",OP_EOR,A), DATA("eorb",OP_EOR,B), DATA("eord",OP_EOR,D),
    DATA("bit",OP_BIT,A), DATA("bita",OP_BIT,A), DATA("bitb",OP_BIT,B), DATA("bitd",OP_BIT,D)
};
#undef DATA

static void flag(xxemul_m680x_state *r, unsigned bit, int set)
{
    r->cc = (uint8_t)(set ? r->cc | bit : r->cc & ~bit);
}

static void nz(xxemul_m680x_state *r, condition_bits f, unsigned value, unsigned mask)
{
    flag(r, f.z, !(value & mask));
    flag(r, f.n, (value & ((mask + 1) >> 1)) != 0);
}

static xxemul_status execute_data(xxemul *e, xxemul_m680x_state *r, const cdisasm_m680x_operand *o, const data_op *op)
{
    const unsigned reg = op->reg;
    unsigned width = (reg == CDISASM_M680X_REG_A || reg == CDISASM_M680X_REG_B ||
                      reg == CDISASM_M680X_REG_E || reg == CDISASM_M680X_REG_F ||
                      (reg == CDISASM_M680X_REG_X && small_core(e))) ? 1 : 2;
    unsigned mask = width == 1 ? 255 : 65535, sign = (mask + 1) >> 1;
    unsigned a = getreg(r, reg) & mask, val = 0, result = 0, carry = r->cc & 1;
    condition_bits f = conditions(e);
    uint16_t address;
    xxemul_status status;
    if (o->type == CDISASM_M680X_OP_IMMEDIATE) val = o->raw;
    else if (o->type == CDISASM_M680X_OP_MEMORY) {
        status = effective_address(e, r, o, &address);
        if (status != XXEMUL_STATUS_OK) return status;
        if (op->op == OP_STORE) val = a;
        status = memory(e, address, width, &val, op->op == OP_STORE);
        if (status != XXEMUL_STATUS_OK) return status;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    flag(r, f.v, 0);
    switch (op->op) {
    case OP_STORE: case OP_LOAD: result = val; break;
    case OP_BIT: case OP_AND: result = a & val; break;
    case OP_OR: result = a | val; break;
    case OP_EOR: result = a ^ val; break;
    case OP_ADD: case OP_ADC:
        if (op->op != OP_ADC) carry = 0;
        result = a + val + carry;
        flag(r, 1, result > mask);
        flag(r, f.v, (~(a ^ val) & (a ^ result) & sign) != 0);
        if (width == 1) flag(r, f.h, ((a & 15) + (val & 15) + carry) > 15);
        break;
    case OP_SUB: case OP_SBC: case OP_CMP:
        if (op->op != OP_SBC) carry = 0;
        result = a - val - carry;
        /* Original MC6800 CPX subtracts each byte independently and
         * preserves carry. Later MC6801-family parts use a word subtraction. */
        if (e->cpu_id == CDISASM_M680X_CPU_6800 && reg == CDISASM_M680X_REG_X) {
            unsigned high_result = (a & 0xff00) - (val & 0xff00);
            flag(r, f.z, a == val);
            flag(r, f.n, (high_result & sign) != 0);
            flag(r, f.v, ((a ^ val) & (a ^ high_result) & sign) != 0);
            return XXEMUL_STATUS_OK;
        }
        flag(r, 1, a < val + carry);
        flag(r, f.v, ((a ^ val) & (a ^ result) & sign) != 0);
        break;
    }
    nz(r, f, result, mask);
    if (op->op != OP_STORE && op->op != OP_BIT && op->op != OP_CMP) setreg(r, reg, result & mask);
    return XXEMUL_STATUS_OK;
}

static int branch(const xxemul_m680x_state *r, condition_bits f, const char *name)
{
    int c = r->cc & 1, z = (r->cc & f.z) != 0, n = (r->cc & f.n) != 0, v = (r->cc & f.v) != 0;
    if (name[0] == 'l') ++name;
    if (!strcmp(name, "bra")) return 1;
    if (!strcmp(name, "brn")) return 0;
    if (!strcmp(name, "beq")) return z;
    if (!strcmp(name, "bne")) return !z;
    if (!strcmp(name, "bcc")) return !c;
    if (!strcmp(name, "bcs")) return c;
    if (!strcmp(name, "bmi")) return n;
    if (!strcmp(name, "bpl")) return !n;
    if (!strcmp(name, "bvs")) return v;
    if (!strcmp(name, "bvc")) return !v;
    if (!strcmp(name, "bhi")) return !c && !z;
    if (!strcmp(name, "bls")) return c || z;
    if (!strcmp(name, "bge")) return n == v;
    if (!strcmp(name, "blt")) return n != v;
    if (!strcmp(name, "bgt")) return !z && n == v;
    if (!strcmp(name, "ble")) return z || n != v;
    if (!strcmp(name, "bhcs")) return (r->cc & f.h) != 0;
    if (!strcmp(name, "bhcc")) return !(r->cc & f.h);
    if (!strcmp(name, "bms")) return (r->cc & f.i) != 0;
    if (!strcmp(name, "bmc")) return !(r->cc & f.i);
    return -1;
}

/* The 6809 and CPU12 leave SP at the last byte pushed. On the other
 * cores SP points to the next vacant byte. Stack words are big endian. */
static xxemul_status stack_data(xxemul *e, xxemul_m680x_state *r, unsigned width, unsigned *value, int push)
{
    int full = core09(e) || e->cpu_id == CDISASM_M680X_CPU_68HC12;
    uint16_t new_sp = (uint16_t)(r->sp + (push ? -(int)width : (int)width));
    uint16_t address = (uint16_t)((push ? new_sp : r->sp) + !full);
    uint16_t next = (uint16_t)(address + 1);
    uint8_t bytes[2] = {(uint8_t)(width == 2 ? *value >> 8 : *value), (uint8_t)*value};
    xxemul_status status;
    /* The original 6805 parts vary in their stack size and overflow
     * behavior. Only execute accesses within their common stack range. */
    if (e->cpu_id == CDISASM_M680X_CPU_6805 &&
        (new_sp < 0x60 || new_sp > 0x7f || r->sp < 0x60 || r->sp > 0x7f))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (e->cpu_id == CDISASM_M680X_CPU_68HC05) {
        new_sp = (uint16_t)(0xc0 | (new_sp & 63));
        address = (uint16_t)(0xc0 | (address & 63));
        next = (uint16_t)(0xc0 | (next & 63));
    }
    status = retro_access(e, address, next, bytes, width, push);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!push) *value = width == 2 ? (unsigned)bytes[0] << 8 | bytes[1] : bytes[0];
    r->sp = new_sp;
    return XXEMUL_STATUS_OK;
}

static xxemul_status execute(xxemul *e, xxemul_m680x_state *r, const cdisasm_m680x_instruction *ins)
{
    const char *name = cdisasm_m680x_name(ins->name_id);
    const cdisasm_m680x_operand *o = ins->operand;
    condition_bits f = conditions(e);
    unsigned i;
    if (ins->operand_count == 1) {
        for (i = 0; i < sizeof(data_ops)/sizeof(*data_ops); i++)
            if (!strcmp(name, data_ops[i].name)) return execute_data(e, r, o, &data_ops[i]);
        if (o->address_mode == CDISASM_M680X_AM_RELATIVE) {
            int take = branch(r, f, name);
            if (take >= 0) {
                if (take) r->pc = (uint16_t)o->target;
                return XXEMUL_STATUS_OK;
            }
        }
        if (!strcmp(name, "jmp")) return effective_address(e, r, o, &r->pc);
        if (!strcmp(name, "jsr") || !strcmp(name, "bsr") || !strcmp(name, "lbsr")) {
            uint16_t target = (uint16_t)o->target;
            unsigned return_pc = r->pc;
            xxemul_status status;
            if (o->address_mode != CDISASM_M680X_AM_RELATIVE) {
                status = effective_address(e, r, o, &target);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            status = stack_data(e, r, 2, &return_pc, 1);
            if (status == XXEMUL_STATUS_OK) r->pc = target;
            return status;
        }
    }
    if (!strcmp(name, "rts")) {
        unsigned pc = 0;
        /* S19 harness only. A 6800 points at the free byte below the
         * stack, a 6809 at the first occupied byte. */
        if (e->s19_format && r->sp == (core09(e) ? 0u : UINT16_MAX)) return XXEMUL_STATUS_HALTED;
        xxemul_status status = stack_data(e, r, 2, &pc, 0);
        if (status == XXEMUL_STATUS_OK) r->pc = (uint16_t)pc;
        return status;
    }
    if ((!strncmp(name, "psh", 3) || !strncmp(name, "pul", 3)) && strlen(name) == 4 && !ins->operand_count) {
        static const struct { char letter; unsigned reg; } regs[] = {
            {'a', CDISASM_M680X_REG_A}, {'b', CDISASM_M680X_REG_B}, {'d', CDISASM_M680X_REG_D},
            {'x', CDISASM_M680X_REG_X}, {'y', CDISASM_M680X_REG_Y}
        };
        for (i = 0; i < sizeof(regs)/sizeof(*regs); i++) {
            if (name[3] == regs[i].letter) {
                unsigned value = getreg(r, regs[i].reg);
                int push = name[1] == 's';
                unsigned width = (name[3] == 'a' || name[3] == 'b' || (name[3] == 'x' && small_core(e))) ? 1 : 2;
                xxemul_status status = stack_data(e, r, width, &value, push);
                if (status == XXEMUL_STATUS_OK && !push) setreg(r, regs[i].reg, value);
                return status;
            }
        }
    }
    if (!strcmp(name, "clc") || !strcmp(name, "sec")) flag(r, 1, name[0] == 's');
    else if (!strcmp(name, "cli") || !strcmp(name, "sei")) flag(r, f.i, name[0] == 's');
    else if (!strcmp(name, "clv") || !strcmp(name, "sev")) flag(r, f.v, name[0] == 's');
    else if (!strcmp(name, "inca") || !strcmp(name, "incb") || !strcmp(name, "incx") ||
             !strcmp(name, "deca") || !strcmp(name, "decb") || !strcmp(name, "decx")) {
        unsigned reg = name[3] == 'a' ? CDISASM_M680X_REG_A : name[3] == 'b' ? CDISASM_M680X_REG_B : CDISASM_M680X_REG_X;
        unsigned v = (getreg(r, reg) + (name[0] == 'i' ? 1u : (unsigned)-1)) & 255;
        flag(r, f.v, v == (name[0] == 'i' ? 128u : 127u));
        nz(r, f, v, 255);
        setreg(r, reg, v);
    } else if (!strcmp(name, "inx") || !strcmp(name, "dex") || !strcmp(name, "iny") || !strcmp(name, "dey")) {
        unsigned reg = name[2] == 'x' ? CDISASM_M680X_REG_X : CDISASM_M680X_REG_Y;
        unsigned v = (getreg(r, reg) + (name[0] == 'i' ? 1u : (unsigned)-1)) & 65535;
        setreg(r, reg, v);
        flag(r, f.z, v == 0);
    } else if (!strcmp(name, "tax") || !strcmp(name, "txa")) {
        if (name[1] == 'a') r->x = r->a;
        else r->a = (uint8_t)r->x;
    } else if (strcmp(name, "nop")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_m680x_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_m680x_instruction ins;
    xxemul_m680x_state r = e->m680x;
    xxemul_status status = decode(e, &ins);
    if (info) {
        info->address = info->next_address = r.pc;
        info->size = ins.length;
        info->instruction_id = ins.form_id;
    }
    if (status != XXEMUL_STATUS_OK) return status;
    r.pc = (uint16_t)(r.pc + ins.length);
    status = execute(e, &r, &ins);
    if (status == XXEMUL_STATUS_OK || status == XXEMUL_STATUS_HALTED) {
        if (status == XXEMUL_STATUS_HALTED) e->halted = 1;
        e->m680x = r;
        if (info) info->next_address = r.pc;
    }
    return status;
}
