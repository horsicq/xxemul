/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#include "platforms/linux/xxemul_linux.h"
#include <cdisasm/cdisasm_ppc.h>
#include <string.h>

static uint64_t address_width(const xxemul *e, uint64_t address)
{
    return e->decode_mode == 64 ? address : (uint32_t)address;
}

static uint64_t register_width(const xxemul *e, uint64_t value)
{
    return cdisasm_ppc_cpu_features(e->cpu_id) & CDISASM_PPC_FEATURE_64 ? value : (uint32_t)value;
}

void xxemul_ppc_init(xxemul *e, uint64_t entry, uint64_t stack_top)
{
    e->ppc.pc = entry;
    e->ppc.gpr[1] = address_width(e, stack_top & ~UINT64_C(15));
}

static xxemul_status decode(xxemul *e, cdisasm_ppc_instruction *insn)
{
    uint8_t bytes[CDISASM_PPC_MAX_LENGTH];
    int vle = (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) != 0;
    size_t count;
    if (e->ppc.pc & (vle ? 1u : 3u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    count = xxemul_fetch_bytes(e, e->ppc.pc, bytes, sizeof(bytes));
    if (count < (vle ? 2u : 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!cdisasm_ppc_decode(e->cpu_id, e->decode_mode, bytes, count, e->ppc.pc, &e->decode_flags, insn)) return XXEMUL_STATUS_DECODE_ERROR;
    return XXEMUL_STATUS_OK;
}

size_t xxemul_ppc_format_current(xxemul *e, char *buffer, size_t size)
{
    cdisasm_ppc_instruction insn;
    if (decode(e, &insn) != XXEMUL_STATUS_OK) return 0;
    return cdisasm_ppc_format(&insn, CDISASM_PPC_FORMAT_REGISTER_NAMES, buffer, size);
}

/* Sign and width are properties of the integer memory mnemonic. The
 * decoder supplies EA operands, scaled offsets, element size and writeback. */
static xxemul_status transfer(xxemul *e, const cdisasm_ppc_instruction *insn, int sign, int reverse)
{
    const cdisasm_ppc_operand *reg = &insn->operand[0], *mem = &insn->operand[1];
    uint64_t value = e->ppc.gpr[reg->reg];
    uint64_t base = mem->zero_base ? 0 : e->ppc.gpr[mem->base];
    uint64_t offset = mem->has_index ? e->ppc.gpr[mem->index] : (uint64_t)mem->disp;
    uint64_t address = address_width(e, base + offset);
    uint8_t bytes[8];
    int little = ((e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_LITTLE_ENDIAN) != 0) ^ reverse;
    unsigned i, width = mem->size;
    xxemul_status status;
    if (reg->type != CDISASM_PPC_OP_GPR || !width || width > sizeof(bytes)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (reg->access & CDISASM_PPC_ACCESS_WRITE) {
        status = xxemul_read_memory(e, address, bytes, width);
        if (status != XXEMUL_STATUS_OK) return status;
        value = 0;
        for (i = 0; i < width; ++i) value = (value << 8) | bytes[little ? width - 1 - i : i];
        if (sign) value = xxemul_sign_extend(value, (uint8_t)width);
        e->ppc.gpr[reg->reg] = register_width(e, value);
    } else {
        for (i = 0; i < width; ++i) bytes[little ? i : width - 1 - i] = (uint8_t)(value >> (8u * i));
        status = xxemul_write_memory(e, address, bytes, width);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, width, !(reg->access & CDISASM_PPC_ACCESS_WRITE));
    if (mem->flags & CDISASM_PPC_OPERAND_UPDATE) e->ppc.gpr[mem->base] = address;
    return XXEMUL_STATUS_OK;
}

static void compare(xxemul_ppc_state *r, unsigned field, uint64_t a, uint64_t b, int wide, int sign)
{
    unsigned shift = 28u - 4u * field;
    unsigned relation;
    if (!wide) {
        a = (uint32_t)a;
        b = (uint32_t)b;
    }
    if (sign) {
        uint64_t sign_bit = UINT64_C(1) << (wide ? 63 : 31);
        a ^= sign_bit;
        b ^= sign_bit;
    }
    relation = a < b ? 8u : a > b ? 4u : 2u;
    r->cr = (r->cr & ~(UINT32_C(15) << shift)) | ((relation | (r->xer >> 31)) << shift);
}

static int branch_condition(xxemul *e, unsigned bo, unsigned bi)
{
    int ctr_ok = 1;
    if (!(bo & 4u)) {
        e->ppc.ctr = register_width(e, e->ppc.ctr - 1);
        ctr_ok = (address_width(e, e->ppc.ctr) != 0) != ((bo & 2u) != 0);
    }
    return ctr_ok && ((bo & 16u) || ((e->ppc.cr >> (31u - bi)) & 1u) == ((bo >> 3) & 1u));
}

/* Classic integer arithmetic. Subtraction is B + ~A + carry, so CA
 * means no borrow. OE updates OV and latches SO before Rc samples it. */
static uint64_t ppc_sum(xxemul *e, uint64_t left, uint64_t right, unsigned carry, int update_ca, int oe)
{
    uint64_t result = left + right + carry;
    uint64_t sign = e->decode_mode == 64 ? UINT64_C(1) << 63 : UINT64_C(1) << 31;
    if (update_ca) {
        uint64_t carries = (left & right) | ((left | right) & ~result);
        e->ppc.xer = (e->ppc.xer & ~UINT32_C(0x20000000)) | ((carries & sign) ? UINT32_C(0x20000000) : 0);
    }
    if (oe) {
        uint64_t overflow = (left ^ result) & (right ^ result);
        e->ppc.xer &= ~UINT32_C(0x40000000);
        if (overflow & sign) e->ppc.xer |= UINT32_C(0xc0000000);
    }
    return result;
}

static xxemul_status execute_classic(xxemul *e, const cdisasm_ppc_instruction *insn, uint64_t *next)
{
    xxemul_ppc_state *r = &e->ppc;
    uint32_t word = insn->words[0], major = word >> 26, xo = (word >> 1) & 1023u;
    unsigned rt = (word >> 21) & 31u, ra = (word >> 16) & 31u, rb = (word >> 11) & 31u;
    uint64_t a = r->gpr[ra], b = r->gpr[rb], s = r->gpr[rt], result;
    uint64_t imm = (uint64_t)(int64_t)(int16_t)word;
    unsigned dest = rt;
    int record = 0;
    if (insn->length != 4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    switch (major) {
        case 7: result = a * imm; break; /* mulli */
        case 8: result = ppc_sum(e, ~a, imm, 1, 1, 0); break; /* subfic */
        case 12:
        case 13: /* addic, addic. (RA=0 reads R0 here) */
            result = ppc_sum(e, a, imm, 0, 1, 0);
            record = major == 13;
            break;
        case 14:
        case 15: /* addi, addis (POWER cal, cau) */ result = (ra ? a : 0) + (major == 15 ? imm << 16 : imm); break;
        case 10:
        case 11: /* cmpli, cmpi */ compare(r, (word >> 23) & 7u, a, major == 11 ? imm : word & 0xffffu, (word >> 21) & 1u, major == 11); return XXEMUL_STATUS_OK;
        case 16:
        case 18:
        case 19: { /* bc, b, bclr, bcctr */
            uint64_t target = insn->branch_target;
            uint64_t fallthrough = *next;
            if (major == 19) {
                if (xo == 16) target = r->lr & ~UINT64_C(3);
                else if (xo == 528) target = r->ctr & ~UINT64_C(3);
                else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            if (major == 18 || branch_condition(e, insn->bo, insn->bi)) *next = address_width(e, target);
            if (insn->lk) r->lr = fallthrough;
            return XXEMUL_STATUS_OK;
        }
        case 24:
        case 25:
        case 26:
        case 27:
        case 28:
        case 29: /* ori[s], xori[s], andi[s]. */
            imm = (uint64_t)(word & 0xffffu) << (major & 1u ? 16u : 0u);
            dest = ra;
            if (major < 26) result = s | imm;
            else if (major < 28) result = s ^ imm;
            else {
                result = s & imm;
                record = 1;
            }
            break;
        case 32:
        case 33:
        case 34:
        case 35:
        case 36:
        case 37:
        case 38:
        case 39:
        case 40:
        case 41:
        case 42:
        case 43:
        case 44:
        case 45: return transfer(e, insn, major == 42 || major == 43, 0);
        case 58:
        case 62: /* ld[u], lwa, std[u]; other dialects can use these encodings for FPR memory. */ return transfer(e, insn, major == 58 && (word & 3u) == 2u, 0);
        case 31: {
            unsigned carry = (r->xer >> 29) & 1u;
            int oe = (xo & 512u) != 0;
            record = insn->rc;
            switch (xo) {
                case 0:
                case 32: /* cmp, cmpl */ compare(r, (word >> 23) & 7u, a, b, (word >> 21) & 1u, xo == 0); return XXEMUL_STATUS_OK;
                case 266: case 778: result = ppc_sum(e, a, b, 0, 0, oe); break;           /* add */
                case 40:  case 552: result = ppc_sum(e, ~a, b, 1, 0, oe); break;          /* subf */
                case 104: case 616: result = ppc_sum(e, ~a, 0, 1, 0, oe); break;          /* neg */
                case 10:  case 522: result = ppc_sum(e, a, b, 0, 1, oe); break;           /* addc */
                case 138: case 650: result = ppc_sum(e, a, b, carry, 1, oe); break;       /* adde */
                case 202: case 714: result = ppc_sum(e, a, 0, carry, 1, oe); break;       /* addze */
                case 234: case 746: result = ppc_sum(e, a, UINT64_MAX, carry, 1, oe); break; /* addme */
                case 8:   case 520: result = ppc_sum(e, ~a, b, 1, 1, oe); break;          /* subfc */
                case 136: case 648: result = ppc_sum(e, ~a, b, carry, 1, oe); break;      /* subfe */
                case 200: case 712: result = ppc_sum(e, ~a, 0, carry, 1, oe); break;      /* subfze */
                case 232: case 744: result = ppc_sum(e, ~a, UINT64_MAX, carry, 1, oe); break; /* subfme */
                case 235: result = xxemul_sign_extend((uint32_t)(a * b), 4); break; /* mullw */
                case 233: result = a * b; break;                                    /* mulld */
                case 28:
                    dest = ra;
                    result = s & b;
                    break; /* and */
                case 60:
                    dest = ra;
                    result = s & ~b;
                    break; /* andc */
                case 444:
                    dest = ra;
                    result = s | b;
                    break; /* or */
                case 412:
                    dest = ra;
                    result = s | ~b;
                    break; /* orc */
                case 316:
                    dest = ra;
                    result = s ^ b;
                    break; /* xor */
                case 476:
                    dest = ra;
                    result = ~(s & b);
                    break; /* nand */
                case 124:
                    dest = ra;
                    result = ~(s | b);
                    break; /* nor */
                case 284:
                    dest = ra;
                    result = ~(s ^ b);
                    break; /* eqv */
                case 24:
                    dest = ra;
                    result = (b & 32u) ? 0 : (uint32_t)(s << (b & 31u));
                    break; /* slw */
                case 536:
                    dest = ra;
                    result = (b & 32u) ? 0 : (uint32_t)s >> (b & 31u);
                    break; /* srw */
                case 954:
                    dest = ra;
                    result = xxemul_sign_extend(s, 1);
                    break; /* extsb */
                case 922:
                    dest = ra;
                    result = xxemul_sign_extend(s, 2);
                    break; /* extsh */
                case 986:
                    dest = ra;
                    result = xxemul_sign_extend(s, 4);
                    break; /* extsw */
                case 19:   /* mfcr; the single-field mfocrf uses the same extended opcode */
                    if (word & (1u << 20)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    result = r->cr;
                    break;
                case 339:
                case 467: { /* mfspr, mtspr */
                    unsigned spr = ra | (rb << 5);
                    if (spr != 1 && spr != 8 && spr != 9) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    if (xo == 339) result = spr == 1 ? r->xer : spr == 8 ? r->lr : r->ctr;
                    else {
                        if (spr == 1) r->xer = (uint32_t)s;
                        else if (spr == 8) r->lr = register_width(e, s);
                        else r->ctr = register_width(e, s);
                        return XXEMUL_STATUS_OK;
                    }
                    break;
                }
                case 21:
                case 53:
                case 23:
                case 55:
                case 87:
                case 119:
                case 149:
                case 181:
                case 151:
                case 183:
                case 215:
                case 247:
                case 279:
                case 311:
                case 407:
                case 439: return transfer(e, insn, 0, 0);
                case 341:
                case 373:
                case 343:
                case 375: return transfer(e, insn, 1, 0);
                case 534:
                case 662:
                case 790:
                case 918: return transfer(e, insn, 0, 1);
                default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    r->gpr[dest] = register_width(e, result);
    if (record) compare(r, 0, result, 0, e->decode_mode == 64, 1);
    return XXEMUL_STATUS_OK;
}

static xxemul_status execute_vle(xxemul *e, const cdisasm_ppc_instruction *insn, uint64_t *next)
{
    const cdisasm_ppc_operand *op = insn->operand;
    const char *name = cdisasm_ppc_name(insn->name_id);
    unsigned dest = op[0].reg;
    uint32_t a = (uint32_t)e->ppc.gpr[dest], b = (uint32_t)e->ppc.gpr[op[1].reg], result;
    if (op[0].type == CDISASM_PPC_OP_GPR && op[1].type == CDISASM_PPC_OP_MEM && (op[1].size == 1 || op[1].size == 2 || op[1].size == 4) && strcmp(name, "e_lmw") &&
        strcmp(name, "e_stmw"))
        return transfer(e, insn, !strncmp(name, "e_lha", 5), 0);
    if (!strcmp(name, "se_li") || !strcmp(name, "e_li")) result = (uint32_t)op[1].value;
    else if (!strcmp(name, "e_lis")) result = (uint32_t)op[1].value << 16;
    else if (!strcmp(name, "se_mr")) result = b;
    else if (!strcmp(name, "se_add")) result = a + b;
    else if (!strcmp(name, "se_addi")) result = a + (uint32_t)op[1].value;
    else if (!strcmp(name, "e_add16i") || !strcmp(name, "e_addi")) result = b + (uint32_t)op[2].value;
    else if (!strcmp(name, "se_sub")) result = a - b;
    else if (!strcmp(name, "se_subf")) result = b - a;
    else if (!strcmp(name, "se_subi")) result = a - (uint32_t)op[1].value;
    else if (!strcmp(name, "se_and")) result = a & b;
    else if (!strcmp(name, "se_or")) result = a | b;
    else if (!strcmp(name, "se_b") || !strcmp(name, "e_b") || !strcmp(name, "se_blr") || !strcmp(name, "se_bctr")) {
        uint64_t target = insn->branch_target;
        if (!strcmp(name, "se_blr")) target = e->ppc.lr;
        if (!strcmp(name, "se_bctr")) target = e->ppc.ctr;
        if (insn->lk) e->ppc.lr = *next;
        *next = (uint32_t)target & ~UINT32_C(1);
        return XXEMUL_STATUS_OK;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    e->ppc.gpr[dest] = result;
    if (insn->rc) compare(&e->ppc, 0, result, 0, 0, 1);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_ppc_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_ppc_instruction insn;
    xxemul_status status = decode(e, &insn);
    uint64_t next;
    if (status != XXEMUL_STATUS_OK) return status;
    next = address_width(e, e->ppc.pc + insn.length);
    if (info) {
        info->address = e->ppc.pc;
        info->size = insn.length;
        info->instruction_id = insn.name_id;
    }
#if XXEMUL_ENABLE_ELF
    if (e->linux_process && insn.length == 4 && insn.words[0] == UINT32_C(0x44000002)) {
        e->ppc.pc = next;
        if (info) info->next_address = next;
        return xxemul_linux_dispatch(e->linux_process);
    }
#endif
    if (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) status = execute_vle(e, &insn, &next);
    else status = execute_classic(e, &insn, &next);
    if (status != XXEMUL_STATUS_OK) return status;
    e->ppc.pc = next;
    if (info) info->next_address = next;
    return XXEMUL_STATUS_OK;
}
