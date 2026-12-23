/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_internal.h"
#include "xxemul_ia64_frame.h"

/* Non-updating IA-64 M1 loads and M4 stores. The 32-bit acquire/release
 * forms use the same ordered access in the single-threaded guest execution
 * model. Speculative, advanced and most post-increment variants remain unsupported;
 * a concurrent guest model must provide cross-thread ordering for acq/rel.
 * The ordinary 64-bit M3 immediate post-update load is also supported. */
xxemul_status xxemul_ia64_memory_step(xxemul *e, const cdisasm_ia64_instruction *ins, int *handled)
{
    uint64_t address, value = 0;
    uint8_t bytes[8];
    unsigned width, memory_operand, value_operand, address_reg, value_reg;
    int store, updating = 0;
    xxemul_status status;
    *handled = 1;
    switch (ins->form_id) {
    case 700u: width = 1u; store = 0; break;
    case 709u: width = 2u; store = 0; break;
    case 718u: width = 4u; store = 0; break;
    case 898u: width = 4u; store = 0; break; /* ld4.acq, M1 */
    case 727u: width = 8u; store = 0; break;
    case 729u: width = 8u; store = 0; updating = 1; break; /* ld8 r1=[r3],imm9 */
    case 1033u: width = 1u; store = 1; break;
    case 1037u: width = 2u; store = 1; break;
    case 1041u: width = 4u; store = 1; break;
    case 1057u: width = 4u; store = 1; break; /* st4.rel, M4 */
    case 1045u: width = 8u; store = 1; break;
    default: *handled = 0; return XXEMUL_STATUS_OK;
    }
    memory_operand = store ? 0u : 1u;
    value_operand = store ? 1u : 0u;
    if (ins->operand_count != (updating ? 3u : 2u) || ins->operand[memory_operand].kind != CDISASM_IA64_OP_MEMORY ||
        ins->operand[value_operand].kind != CDISASM_IA64_OP_GR ||
        !xxemul_ia64_gr_in_frame(e->ia64.rse_sof, ins->operand[memory_operand].value) ||
        !xxemul_ia64_gr_in_frame(e->ia64.rse_sof, ins->operand[value_operand].value) ||
        (updating && (ins->operand[2].kind != CDISASM_IA64_OP_IMMEDIATE ||
                      !ins->operand[memory_operand].value ||
                      ins->operand[memory_operand].value == ins->operand[value_operand].value)))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!(e->ia64.predicates & (UINT64_C(1) << ins->qp))) return XXEMUL_STATUS_OK;
    address_reg = (unsigned)ins->operand[memory_operand].value;
    value_reg = (unsigned)ins->operand[value_operand].value;
    if (address_reg >= 32u) address_reg += e->ia64.rse_base;
    if (value_reg >= 32u) value_reg += e->ia64.rse_base;
    if (address_reg >= 128u || value_reg >= 128u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    address = e->ia64.gr[address_reg];
    if (address & (width - 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (store) {
        value = e->ia64.gr[value_reg];
        for (unsigned i = 0; i < width; ++i) bytes[i] = (uint8_t)(value >> (i * 8u));
        return xxemul_write_memory(e, address, bytes, width);
    }
    status = xxemul_read_memory(e, address, bytes, width);
    if (status != XXEMUL_STATUS_OK) return status;
    for (unsigned i = 0; i < width; ++i) value |= (uint64_t)bytes[i] << (i * 8u);
    if (value_reg) e->ia64.gr[value_reg] = value;
    if (updating) e->ia64.gr[address_reg] = address + ins->operand[2].value;
    return XXEMUL_STATUS_OK;
}
