/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_internal.h"
#include <cdisasm/cdisasm_ia64.h>
#include <string.h>

/* This is deliberately a small architectural foundation, not a complete
 * Itanium processor. Unsupported instructions do not advance guest state. */
void xxemul_ia64_init(xxemul *e, uint64_t entry, uint64_t top)
{
    memset(&e->ia64, 0, sizeof(e->ia64));
    e->ia64.ip = entry;
    e->ia64.gr[12] = top & ~UINT64_C(15);
    e->ia64.predicates = 1u;
}

static xxemul_status decode(xxemul *e, cdisasm_ia64_bundle *bundle)
{
    uint8_t bytes[16];
    uint64_t address = e->ia64.ip & ~UINT64_C(15);
    xxemul_status status = xxemul_read_memory(e, address, bytes, sizeof(bytes));
    if (status != XXEMUL_STATUS_OK) return status;
    if (!cdisasm_ia64_decode_bundle(e->cpu_id, CDISASM_IA64_MODE_64, bytes, sizeof(bytes), address, &e->decode_flags, bundle))
        return XXEMUL_STATUS_DECODE_ERROR;
    return XXEMUL_STATUS_OK;
}

static const cdisasm_ia64_form *form_of(uint32_t id)
{
    const cdisasm_ia64_form *forms = cdisasm_ia64_forms();
    uint32_t count = cdisasm_ia64_form_count();
    for (uint32_t i = 0; i < count; ++i) if (forms[i].id == id) return &forms[i];
    return NULL;
}

static int operand_value(const xxemul *e, const cdisasm_ia64_operand *op, uint64_t *value)
{
    if (op->kind == CDISASM_IA64_OP_IMMEDIATE) { *value = op->value; return 1; }
    if (op->kind != CDISASM_IA64_OP_GR || op->value >= 32u) return 0;
    *value = e->ia64.gr[op->value];
    return 1;
}

xxemul_status xxemul_ia64_step(xxemul *e, xxemul_step_info *info)
{
    cdisasm_ia64_bundle bundle;
    const cdisasm_ia64_instruction *ins;
    const cdisasm_ia64_form *form;
    uint64_t ip = e->ia64.ip, next, left, right, value;
    unsigned slot = (unsigned)(ip & 15u);
    xxemul_status status;
    if (slot > 2u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = decode(e, &bundle);
    if (status != XXEMUL_STATUS_OK) return status;
    ins = NULL;
    for (unsigned i = 0; i < bundle.logical_count; ++i)
        if (bundle.instruction[i].slot_index == slot) { ins = &bundle.instruction[i]; break; }
    if (!ins) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    form = form_of(ins->form_id);
    if (!form || ins->slot_index != slot || !ins->slot_span) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (strncmp(form->name, "nop.", 4) != 0) {
        /* Do not implement rotation, stacked registers, or bundle dependency
         * speculation. Other instructions in this bundle must be nops. */
        for (unsigned i = 0; i < bundle.logical_count; ++i) {
            const cdisasm_ia64_instruction *other = &bundle.instruction[i];
            const cdisasm_ia64_form *f;
            if (other == ins) continue;
            f = form_of(other->form_id);
            if (!f || strncmp(f->name, "nop.", 4)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        /* Rotating predicates and stacked GRs require CFM/RSE support. */
        if (ins->qp >= 16u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(form->name, "movl")) {
            if (ins->operand_count != 2u || ins->operand[0].kind != CDISASM_IA64_OP_GR ||
                ins->operand[0].value >= 32u || ins->operand[1].kind != CDISASM_IA64_OP_IMMEDIATE)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if ((e->ia64.predicates & (UINT64_C(1) << ins->qp)) && ins->operand[0].value)
                e->ia64.gr[ins->operand[0].value] = ins->operand[1].value;
        } else if (ins->form_id == 1u || ins->form_id == 3u || (ins->form_id >= 6u && ins->form_id <= 9u) ||
                   (ins->form_id >= 12u && ins->form_id <= 17u) || ins->form_id == 19u) {
            if (ins->operand_count != 3u || ins->operand[0].kind != CDISASM_IA64_OP_GR || ins->operand[0].value >= 32u ||
                !operand_value(e, &ins->operand[1], &left) || !operand_value(e, &ins->operand[2], &right))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (!strcmp(form->name, "add") || !strcmp(form->name, "adds") || !strcmp(form->name, "addl")) value = left + right;
            else if (!strcmp(form->name, "sub")) value = left - right;
            else if (!strcmp(form->name, "and")) value = left & right;
            else if (!strcmp(form->name, "andcm")) value = left & ~right;
            else if (!strcmp(form->name, "or")) value = left | right;
            else if (!strcmp(form->name, "xor")) value = left ^ right;
            else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if ((e->ia64.predicates & (UINT64_C(1) << ins->qp)) && ins->operand[0].value)
                e->ia64.gr[ins->operand[0].value] = value;
        } else if (ins->form_id == 20u || ins->form_id == 21u || ins->form_id == 32u || ins->form_id == 33u ||
                   ins->form_id == 44u || ins->form_id == 45u) {
            unsigned p1, p2; int condition;
            if (ins->operand_count != 4u || ins->operand[0].kind != CDISASM_IA64_OP_PR || ins->operand[1].kind != CDISASM_IA64_OP_PR ||
                ins->operand[0].value >= 16u || ins->operand[1].value >= 16u ||
                !operand_value(e, &ins->operand[2], &left) || !operand_value(e, &ins->operand[3], &right))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            p1 = (unsigned)ins->operand[0].value; p2 = (unsigned)ins->operand[1].value;
            condition = !strcmp(form->name, "cmp.eq") ? left == right :
                !strcmp(form->name, "cmp.ltu") ? left < right : (left ^ (UINT64_C(1) << 63u)) < (right ^ (UINT64_C(1) << 63u));
            if (e->ia64.predicates & (UINT64_C(1) << ins->qp)) {
                if (p1) e->ia64.predicates = (e->ia64.predicates & ~(UINT64_C(1) << p1)) | ((uint64_t)condition << p1);
                if (p2) e->ia64.predicates = (e->ia64.predicates & ~(UINT64_C(1) << p2)) | ((uint64_t)!condition << p2);
            }
        } else if (ins->form_id == 117u || ins->form_id == 143u) {
            if (ins->operand_count != 1u || ins->operand[0].kind != CDISASM_IA64_OP_TARGET)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (e->ia64.predicates & (UINT64_C(1) << ins->qp)) {
                next = ins->operand[0].target;
                if (next & 15u) return XXEMUL_STATUS_ADDRESS_FAULT;
                e->ia64.ip = next;
                if (info) { info->address = ip; info->next_address = next; info->size = ins->slot_span; info->instruction_id = ins->semantic_id; }
                return XXEMUL_STATUS_OK;
            }
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    next = slot + ins->slot_span;
    next = next >= 3u ? (ip & ~UINT64_C(15)) + 16u : (ip & ~UINT64_C(15)) + next;
    e->ia64.ip = next;
    if (info) { info->address = ip; info->next_address = next; info->size = ins->slot_span; info->instruction_id = ins->semantic_id; }
    return XXEMUL_STATUS_OK;
}

size_t xxemul_ia64_format_current(xxemul *e, char *buffer, size_t size)
{
    cdisasm_ia64_bundle bundle;
    unsigned slot = (unsigned)(e->ia64.ip & 15u);
    if (slot > 2u || decode(e, &bundle) != XXEMUL_STATUS_OK) return 0;
    for (unsigned i = 0; i < bundle.logical_count; ++i)
        if (bundle.instruction[i].slot_index == slot) return cdisasm_ia64_format_instruction(&bundle.instruction[i], buffer, size);
    return 0;
}
