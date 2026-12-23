/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_retro_memory.h"
#include <cdisasm/cdisasm_mos65xx.h>

enum { C = 1, Z = 2, I = 4, D = 8, XF = 16, MF = 32, V = 64, N = 128 };

static int wide_cpu(const xxemul *e)
{
    return e->cpu_id == CDISASM_MOS65XX_CPU_65816 || e->cpu_id == CDISASM_MOS65XX_CPU_65802;
}

void xxemul_mos65xx_normalize_state(const xxemul *e, xxemul_mos65xx_state *r)
{
    if (wide_cpu(e)) {
        r->e = r->e != 0;
        if (r->e) {
            r->p |= MF | XF;
            r->sp = (uint16_t)(0x100 | (r->sp & 255));
        }
        if (r->p & XF) { r->x &= 255; r->y &= 255; }
        /* The high accumulator byte survives 8-bit accumulator mode. */
        return;
    }
    r->a &= 255;
    r->x &= 255;
    r->y &= 255;
    r->e = 1;
    /* B is supplied on a status push, never stored in the flag latch. */
    r->p &= (uint8_t)~XF;
    if (e->cpu_id == CDISASM_MOS65XX_CPU_65CE02) return;
    if (e->cpu_id == CDISASM_MOS65XX_CPU_HUC6280) {
        r->sp = (uint16_t)(0x2100 | (r->sp & 255));
    } else {
        r->p |= MF;
        r->sp = (uint16_t)(0x100 | (r->sp & 255));
    }
}

void xxemul_mos65xx_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    (void)stack_top;
    e->mos65xx.pc = (uint32_t)entry;
    e->mos65xx.e = 1;
    e->mos65xx.p = I | (wide_cpu(e) ? MF | XF : MF);
    e->mos65xx.sp = 0x1ff;
    if (e->cpu_id == CDISASM_MOS65XX_CPU_HUC6280) {
        e->mos65xx.sp = 0x21ff;
        e->mos65xx.p = I;
    }
}

static xxemul_status decode(xxemul *e, cdisasm_mos65xx_instruction *ins)
{
    uint8_t bytes[CDISASM_MOS65XX_MAX_LENGTH];
    cdisasm_decode_flags flags = e->decode_flags;
    uint32_t pc = e->mos65xx.pc;
    size_t n = retro_fetch(e, pc, bytes, sizeof(bytes));
    if (wide_cpu(e) && !e->mos65xx.e) {
        flags.bitmap[0] |= CDISASM_MOS65XX_DECODE_NATIVE;
        if (!(e->mos65xx.p & MF)) flags.bitmap[0] |= CDISASM_MOS65XX_DECODE_M16;
        if (!(e->mos65xx.p & XF)) flags.bitmap[0] |= CDISASM_MOS65XX_DECODE_X16;
    }
    if (cdisasm_mos65xx_decode(e->cpu_id, e->decode_mode, bytes, n, pc, &flags, ins))
        return XXEMUL_STATUS_OK;
    return retro_decode_error(e, pc, n, ins->status);
}

size_t xxemul_mos65xx_format_current(xxemul *e, char *out, size_t size)
{
    cdisasm_mos65xx_instruction ins;
    return decode(e, &ins) == XXEMUL_STATUS_OK ? cdisasm_mos65xx_format(&ins, 0, out, size) : 0;
}

static void flag(xxemul_mos65xx_state *r, unsigned bit, int value)
{
    r->p = (uint8_t)(value ? r->p | bit : r->p & ~bit);
}

static void nz(xxemul_mos65xx_state *r, unsigned value, unsigned mask)
{
    flag(r, N, (value & (mask ^ (mask >> 1))) != 0);
    flag(r, Z, (value & mask) == 0);
}

static uint16_t direct_page(const xxemul *e, const xxemul_mos65xx_state *r, unsigned offset)
{
    if (wide_cpu(e)) {
        if (r->e && !(r->d & 0xff)) offset &= 0xff;
        return (uint16_t)(r->d + offset);
    }
    if (e->cpu_id == CDISASM_MOS65XX_CPU_65CE02) return (uint16_t)(r->b << 8 | (offset & 0xff));
    if (e->cpu_id == CDISASM_MOS65XX_CPU_HUC6280) return (uint16_t)(0x2000 | (offset & 0xff));
    return (uint8_t)offset;
}

static xxemul_status memory(xxemul *e, unsigned address, unsigned next, unsigned mask, unsigned *value, int write)
{
    uint8_t bytes[2] = {(uint8_t)*value, (uint8_t)(*value >> 8)};
    xxemul_status status = retro_access(e, address, next, bytes, mask == 0xffff ? 2 : 1, write);
    if (!write && status == XXEMUL_STATUS_OK) *value = (bytes[0] | (unsigned)bytes[1] << 8) & mask;
    return status;
}

static xxemul_status data_address(xxemul *e, const xxemul_mos65xx_state *r, const cdisasm_mos65xx_operand *o,
                                  unsigned *address, unsigned *next)
{
    unsigned bank = wide_cpu(e) ? (unsigned)r->dbr << 16 : 0;
    unsigned mask = wide_cpu(e) ? 0xffffffu : 0xffffu;
    unsigned index = o->index == CDISASM_MOS65XX_REG_X ? r->x : o->index == CDISASM_MOS65XX_REG_Y ? r->y : 0;
    unsigned p, value = 0;
    xxemul_status status;
    switch (o->address_mode) {
    case CDISASM_MOS65XX_AM_DP:
    case CDISASM_MOS65XX_AM_DPX:
    case CDISASM_MOS65XX_AM_DPY:
        *address = direct_page(e, r, o->raw + index);
        mask = 0xffff;
        break;
    case CDISASM_MOS65XX_AM_ABS:
    case CDISASM_MOS65XX_AM_ABSX:
    case CDISASM_MOS65XX_AM_ABSY:
        *address = (bank + o->raw + index) & mask;
        break;
    case CDISASM_MOS65XX_AM_LONG:
    case CDISASM_MOS65XX_AM_LONGX:
        *address = (o->raw + index) & mask;
        break;
    case CDISASM_MOS65XX_AM_STACK:
        *address = (uint16_t)(r->sp + o->raw);
        mask = 0xffff;
        break;
    case CDISASM_MOS65XX_AM_INDX:
    case CDISASM_MOS65XX_AM_INDY:
    case CDISASM_MOS65XX_AM_DPIND:
    case CDISASM_MOS65XX_AM_INDZ:
        p = o->raw + (o->address_mode == CDISASM_MOS65XX_AM_INDX ? index : 0);
        status = memory(e, direct_page(e, r, p), direct_page(e, r, p + 1), 0xffff, &value, 0);
        if (status != XXEMUL_STATUS_OK) return status;
        if (o->address_mode == CDISASM_MOS65XX_AM_INDY) value += r->y;
        if (o->address_mode == CDISASM_MOS65XX_AM_INDZ) value += r->z;
        *address = (bank + value) & mask;
        break;
    default:
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    *next = (*address + 1) & mask;
    return XXEMUL_STATUS_OK;
}

typedef enum operation { OP_LOAD, OP_STORE, OP_ADC, OP_SBC, OP_CMP, OP_AND, OP_ORA, OP_EOR, OP_BIT, OP_INC, OP_DEC, OP_ASL, OP_LSR, OP_ROL, OP_ROR, OP_TSB, OP_TRB, OP_LAX, OP_SAX } operation;
typedef struct { const char *name; operation op; char reg; } data_op;
static const data_op data_ops[] = {
    {"lda",OP_LOAD,'a'}, {"ldx",OP_LOAD,'x'}, {"ldy",OP_LOAD,'y'}, {"ldz",OP_LOAD,'z'},
    {"sta",OP_STORE,'a'}, {"stx",OP_STORE,'x'}, {"sty",OP_STORE,'y'}, {"stz",OP_STORE,'0'},
    {"adc",OP_ADC,'a'}, {"sbc",OP_SBC,'a'}, {"cmp",OP_CMP,'a'}, {"cpx",OP_CMP,'x'}, {"cpy",OP_CMP,'y'}, {"cpz",OP_CMP,'z'},
    {"and",OP_AND,'a'}, {"ora",OP_ORA,'a'}, {"eor",OP_EOR,'a'}, {"bit",OP_BIT,'a'},
    {"inc",OP_INC,'a'}, {"dec",OP_DEC,'a'}, {"asl",OP_ASL,'a'}, {"lsr",OP_LSR,'a'}, {"rol",OP_ROL,'a'}, {"ror",OP_ROR,'a'},
    {"tsb",OP_TSB,'a'}, {"trb",OP_TRB,'a'}, {"lax",OP_LAX,'a'}, {"sax",OP_SAX,'a'}
};

static unsigned reg_value(const xxemul_mos65xx_state *r, char reg)
{
    switch (reg) {
    case 'a': return r->a;
    case 'x': return r->x;
    case 'y': return r->y;
    case 'z': return r->z;
    default: return 0;
    }
}

static void set_reg(xxemul_mos65xx_state *r, char reg, unsigned value, unsigned mask)
{
    value &= mask;
    switch (reg) {
    case 'a': r->a = (uint16_t)((r->a & ~mask) | value); break;
    case 'x': r->x = (uint16_t)value; break;
    case 'y': r->y = (uint16_t)value; break;
    case 'z': r->z = (uint8_t)value; break;
    }
}

static xxemul_status execute_data(xxemul *e, xxemul_mos65xx_state *r, const cdisasm_mos65xx_instruction *ins, const data_op *op)
{
    const cdisasm_mos65xx_operand *o = ins->operand;
    unsigned mask = (op->reg == 'a' || op->reg == '0' ? ins->m : ins->x) ? 0xff : 0xffff;
    unsigned sign = (mask + 1) >> 1;
    unsigned a = reg_value(r, op->reg) & mask, val = 0, result = 0, address = 0, next = 0;
    int carry = (r->p & C) != 0;
    int modifies_operand = op->op >= OP_INC && op->op <= OP_TRB;
    xxemul_status status;
    /* HuC6280 TSB/TRB use different flag rules. */
    if ((e->cpu_id == CDISASM_MOS65XX_CPU_HUC6280 && (op->op == OP_TSB || op->op == OP_TRB)) ||
        ins->operand_count != 1 || ((op->op == OP_ADC || op->op == OP_SBC) && (r->p & D)) ||
        (op->op == OP_LAX && o->type == CDISASM_MOS65XX_OP_IMMEDIATE))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (o->type == CDISASM_MOS65XX_OP_MEMORY) {
        status = data_address(e, r, o, &address, &next);
        if (status != XXEMUL_STATUS_OK) return status;
        if (op->op == OP_STORE || op->op == OP_SAX) {
            val = op->op == OP_SAX ? r->a & r->x : a;
            if (op->reg == '0' && e->cpu_id == CDISASM_MOS65XX_CPU_65CE02) val = r->z;
            return memory(e, address, next, mask, &val, 1);
        }
        status = memory(e, address, next, mask, &val, 0);
        if (status != XXEMUL_STATUS_OK) return status;
    } else if (o->type == CDISASM_MOS65XX_OP_IMMEDIATE) val = o->raw;
    else if (o->type == CDISASM_MOS65XX_OP_REGISTER && o->reg == CDISASM_MOS65XX_REG_A) val = a;
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;

    switch (op->op) {
    case OP_LOAD: case OP_LAX: result = val; break;
    case OP_AND: result = a & val; break;
    case OP_ORA: result = a | val; break;
    case OP_EOR: result = a ^ val; break;
    case OP_ADC: case OP_SBC: {
        unsigned addend = op->op == OP_SBC ? val ^ mask : val;
        result = a + addend + carry;
        flag(r, C, result > mask);
        flag(r, V, (~(a ^ addend) & (a ^ result) & sign) != 0);
        break;
    }
    case OP_CMP:
        flag(r, C, a >= val);
        nz(r, a - val, mask);
        return XXEMUL_STATUS_OK;
    case OP_BIT:
        flag(r, Z, !(a & val));
        if (o->type != CDISASM_MOS65XX_OP_IMMEDIATE || e->cpu_id == CDISASM_MOS65XX_CPU_65CE02) {
            flag(r, N, (val & sign) != 0);
            flag(r, V, (val & (sign >> 1)) != 0);
        }
        return XXEMUL_STATUS_OK;
    case OP_INC: result = val + 1; break;
    case OP_DEC: result = val - 1; break;
    case OP_ASL: case OP_ROL:
        flag(r, C, (val & sign) != 0);
        result = (val << 1) | (op->op == OP_ROL && carry);
        break;
    case OP_LSR: case OP_ROR:
        flag(r, C, val & 1);
        result = (val >> 1) | (op->op == OP_ROR && carry ? sign : 0);
        break;
    case OP_TSB: case OP_TRB:
        flag(r, Z, !(a & val));
        result = op->op == OP_TSB ? val | a : val & ~a;
        break;
    default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (op->op != OP_TSB && op->op != OP_TRB) nz(r, result, mask);
    if (modifies_operand && o->type == CDISASM_MOS65XX_OP_MEMORY)
        return memory(e, address, next, mask, &result, 1);
    set_reg(r, op->reg, result, mask);
    if (op->op == OP_LAX) set_reg(r, 'x', result, mask);
    return XXEMUL_STATUS_OK;
}

static uint16_t stack_offset(const xxemul *e, const xxemul_mos65xx_state *r, int offset)
{
    if ((wide_cpu(e) && !r->e) || (e->cpu_id == CDISASM_MOS65XX_CPU_65CE02 && !(r->p & MF)))
        return (uint16_t)(r->sp + offset);
    return (uint16_t)((r->sp & 0xff00) | (uint8_t)(r->sp + offset));
}

static xxemul_status stack_data(xxemul *e, xxemul_mos65xx_state *r, unsigned mask, unsigned *value, int push)
{
    int width = mask == 65535 ? 2 : 1;
    int low = push ? 1 - width : 1;
    xxemul_status status = memory(e, stack_offset(e, r, low), stack_offset(e, r, low + 1), mask, value, push);
    if (status == XXEMUL_STATUS_OK) r->sp = stack_offset(e, r, push ? -width : width);
    return status;
}

static xxemul_status jump_target(xxemul *e, const xxemul_mos65xx_state *r,
                                 const cdisasm_mos65xx_operand *o, unsigned *target)
{
    unsigned bank = r->pc & 0xff0000u, addr, next, value = 0;
    xxemul_status status;
    if (o->flags & CDISASM_MOS65XX_OPERAND_TARGET_KNOWN) {
        *target = (unsigned)o->target;
        return XXEMUL_STATUS_OK;
    }
    if (o->address_mode == CDISASM_MOS65XX_AM_IND) {
        addr = o->raw;
        next = (uint16_t)(addr + 1);
        if (e->cpu_id == CDISASM_MOS65XX_CPU_6502) next = (addr & 0xff00) | (uint8_t)(addr + 1);
    } else if (o->address_mode == CDISASM_MOS65XX_AM_ABSINDX) {
        addr = bank | (uint16_t)(o->raw + r->x);
        next = bank | (uint16_t)(addr + 1);
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = memory(e, addr, next, 65535, &value, 0);
    if (status == XXEMUL_STATUS_OK) *target = bank | value;
    return status;
}

static xxemul_status execute(xxemul *e, xxemul_mos65xx_state *r, const cdisasm_mos65xx_instruction *ins)
{
    static const struct { const char *name; unsigned bit; int set; } branches[] = {
        {"bcc",C,0},{"bcs",C,1},{"beq",Z,1},{"bne",Z,0},{"bmi",N,1},{"bpl",N,0},{"bvs",V,1},{"bvc",V,0}
    };
    static const struct { const char *name; unsigned bit; int set; } changes[] = {
        {"clc",C,0},{"sec",C,1},{"cli",I,0},{"sei",I,1},{"cld",D,0},{"sed",D,1},{"clv",V,0}
    };
    const char *name = cdisasm_mos65xx_name(ins->name_id);
    const cdisasm_mos65xx_operand *o = ins->operand;
    unsigned i, mask, value;
    if (e->cpu_id == CDISASM_MOS65XX_CPU_HUC6280 && (r->p & MF))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < sizeof(data_ops)/sizeof(*data_ops); i++)
        if (!strcmp(name, data_ops[i].name)) return execute_data(e, r, ins, &data_ops[i]);
    for (i = 0; i < sizeof(branches)/sizeof(*branches); i++) {
        if (!strcmp(name, branches[i].name)) {
            if (((r->p & branches[i].bit) != 0) == branches[i].set) r->pc = (uint32_t)ins->branch_target;
            return XXEMUL_STATUS_OK;
        }
    }
    for (i = 0; i < sizeof(changes)/sizeof(*changes); i++) {
        if (!strcmp(name, changes[i].name)) {
            flag(r, changes[i].bit, changes[i].set);
            return XXEMUL_STATUS_OK;
        }
    }
    if (!strcmp(name, "bra") || !strcmp(name, "brl") || !strcmp(name, "jmp") ||
        !strcmp(name, "jml") || !strcmp(name, "jsr")) {
        unsigned target = 0;
        xxemul_status status = jump_target(e, r, o, &target);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!strcmp(name, "jsr")) {
            value = (uint16_t)(r->pc - 1);
            status = stack_data(e, r, 65535, &value, 1);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        r->pc = target;
    } else if (!strcmp(name, "rts")) {
        xxemul_status status;
        value = 0;
        /* Only the standalone PRG harness treats an empty-stack RTS as a
         * return to the caller. Raw CPU and nested calls retain real RTS. */
        if (e->cbm_prg_loaded && r->sp == 0x1ff) return XXEMUL_STATUS_HALTED;
        status = stack_data(e, r, 65535, &value, 0);
        if (status != XXEMUL_STATUS_OK) return status;
        r->pc = (r->pc & 0xff0000u) | (uint16_t)(value + 1);
    } else if (!strcmp(name, "pha") || !strcmp(name, "phx") || !strcmp(name, "phy") || !strcmp(name, "phz") ||
               !strcmp(name, "pla") || !strcmp(name, "plx") || !strcmp(name, "ply") || !strcmp(name, "plz")) {
        xxemul_status status;
        mask = (name[2] == 'a' ? ins->m : ins->x) ? 255 : 65535;
        value = reg_value(r, name[2]);
        status = stack_data(e, r, mask, &value, name[1] == 'h');
        if (status != XXEMUL_STATUS_OK) return status;
        if (name[1] == 'l') {
            set_reg(r, name[2], value, mask);
            nz(r, value, mask);
        }
    } else if (!strcmp(name, "tax") || !strcmp(name, "tay") || !strcmp(name, "txa") ||
               !strcmp(name, "tya") || !strcmp(name, "txy") || !strcmp(name, "tyx") ||
               !strcmp(name, "taz") || !strcmp(name, "tza")) {
        mask = (name[2] == 'a' ? ins->m : ins->x) ? 0xff : 0xffff;
        value = reg_value(r, name[1]);
        set_reg(r, name[2], value, mask);
        nz(r, value, mask);
    } else if (!strcmp(name, "inx") || !strcmp(name, "iny") || !strcmp(name, "inz") ||
               !strcmp(name, "dex") || !strcmp(name, "dey") || !strcmp(name, "dez")) {
        mask = ins->x ? 0xff : 0xffff;
        value = reg_value(r, name[2]) + (name[0] == 'i' ? 1u : (unsigned)-1);
        set_reg(r, name[2], value, mask);
        nz(r, value, mask);
    } else if (!strcmp(name, "rep") || !strcmp(name, "sep") || !strcmp(name, "xce")) {
        if (!strcmp(name, "xce")) {
            int old_e = r->e;
            r->e = (r->p & C) != 0;
            flag(r, C, old_e);
        } else if (name[0] == 'r') r->p &= (uint8_t)~o->raw;
        else r->p |= (uint8_t)o->raw;
        xxemul_mos65xx_normalize_state(e, r);
    } else if (!strcmp(name, "jam") || !strcmp(name, "stp")) {
        return XXEMUL_STATUS_HALTED;
    } else if (strcmp(name, "nop") || ins->operand_count) {
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_mos65xx_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_mos65xx_instruction ins;
    xxemul_mos65xx_state r = e->mos65xx;
    xxemul_status status = decode(e, &ins);
    if (info) {
        info->address = info->next_address = r.pc;
        info->size = ins.length;
        info->instruction_id = ins.form_id;
    }
    if (status != XXEMUL_STATUS_OK) return status;
    r.pc = (r.pc & 0xff0000u) | (uint16_t)(r.pc + ins.length);
    status = execute(e, &r, &ins);
    if (status == XXEMUL_STATUS_OK || status == XXEMUL_STATUS_HALTED) {
        e->mos65xx = r;
        if (info) info->next_address = r.pc;
        if (status == XXEMUL_STATUS_HALTED) e->halted = 1;
    }
    return status;
}
