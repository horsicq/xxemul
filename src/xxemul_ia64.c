/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#include "xxemul_internal.h"
#include "xxemul_ia64_frame.h"
#include <string.h>

xxemul_status xxemul_ia64_memory_step(xxemul *e, const cdisasm_ia64_instruction *ins, int *handled);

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
    if (op->kind != CDISASM_IA64_OP_GR || !xxemul_ia64_gr_in_frame(e->ia64.rse_sof, op->value)) return 0;
    *value = e->ia64.gr[op->value < 32u ? op->value : op->value + e->ia64.rse_base];
    return 1;
}

static unsigned gr_index(const xxemul *e, uint64_t reg)
{
    return (unsigned)(reg < 32u ? reg : reg + e->ia64.rse_base);
}

static int arithmetic_form(uint32_t id)
{
    return id == 1u || id == 3u || (id >= 6u && id <= 9u) || (id >= 12u && id <= 17u) || id == 19u;
}

/* A multi-operation bundle is safe to execute slot-by-slot only when every
 * represented operation is a supported independent integer operation. More
 * complicated groups remain unsupported until group snapshots are modeled. */
static int independent_bundle(const xxemul *e, const cdisasm_ia64_bundle *bundle, const cdisasm_ia64_instruction *current)
{
    uint8_t reads[128] = {0}, writes[128] = {0};
    uint8_t br_reads[8] = {0}, br_writes[8] = {0};
    uint64_t frame_size = e->ia64.rse_sof;
    unsigned alloc_count = 0, memory_count = 0, index = (unsigned)(current - bundle->instruction), start = 0, end, operations = 0;
    for (unsigned i = 0; i < index; ++i) if (bundle->instruction[i].stop_after) start = i + 1u;
    end = index + 1u;
    while (end < bundle->logical_count && !bundle->instruction[end - 1u].stop_after) ++end;
    for (unsigned i = start; i < end; ++i) {
        const cdisasm_ia64_form *f = form_of(bundle->instruction[i].form_id);
        if (!f) return 0;
        if (strncmp(f->name, "nop.", 4)) ++operations;
    }
    if (operations <= 1u) return 1;
    /* alloc defines the frame visible to the entire instruction group. Only
     * the first-slot, nonrotating, no-spill form is currently supported. */
    for (unsigned i = start; i < end; ++i) {
        const cdisasm_ia64_instruction *op = &bundle->instruction[i];
        if (op->form_id != 1706u) continue;
        if (++alloc_count != 1u || op->slot_index != 0u || op->qp || op->operand_count != 6u ||
            op->operand[0].kind != CDISASM_IA64_OP_GR || op->operand[1].kind != CDISASM_IA64_OP_AR ||
            op->operand[1].value != 64u || op->operand[2].value || op->operand[5].value ||
            op->operand[3].value > 96u || op->operand[4].value > 96u - op->operand[3].value)
            return 0;
        frame_size = op->operand[3].value + op->operand[4].value;
        if (frame_size > 96u - e->ia64.rse_base) return 0;
    }
    for (unsigned i = start; i < end; ++i) {
        const cdisasm_ia64_instruction *op = &bundle->instruction[i];
        const cdisasm_ia64_form *f = form_of(op->form_id);
        uint64_t reg;
        if (!f) return 0;
        if (!strncmp(f->name, "nop.", 4)) continue;
        if (op->qp >= 16u) return 0;
        if (op->form_id == 682u) {
            if (op->operand_count != 3u || op->operand[0].kind != CDISASM_IA64_OP_BR || op->operand[0].value >= 8u ||
                op->operand[1].kind != CDISASM_IA64_OP_GR || !xxemul_ia64_gr_in_frame(frame_size, op->operand[1].value)) return 0;
            reg = op->operand[0].value;
            if (br_writes[reg] || br_reads[reg]) return 0;
            br_writes[reg] = 1u;
            if (op->operand[1].value) reads[op->operand[1].value] = 1u;
            continue;
        }
        if (op->form_id == 127u || op->form_id == 153u || op->form_id == 257u) {
            uint64_t dest, source;
            if (alloc_count || i + 1u != end || op->operand_count != 2u || op->operand[0].kind != CDISASM_IA64_OP_BR ||
                op->operand[1].kind != CDISASM_IA64_OP_BR || op->operand[0].value >= 8u || op->operand[1].value >= 8u) return 0;
            dest = op->operand[0].value; source = op->operand[1].value;
            if (br_writes[dest] || br_reads[dest]) return 0;
            br_writes[dest] = 1u; br_reads[source] = 1u; /* Prior non-branch writes are visible to a branch. */
            continue;
        }
        if (op->qp >= 16u || op->operand[0].kind != CDISASM_IA64_OP_GR ||
            !(reg = op->operand[0].value) || !xxemul_ia64_gr_in_frame(frame_size, reg))
            return 0;
        if (op->form_id == 1706u) {
            /* ar.pfs is independent of the other supported forms below. */
        } else if (op->form_id == 692u) {
            if (op->operand_count != 2u || op->operand[1].kind != CDISASM_IA64_OP_BR || op->operand[1].value >= 8u) return 0;
            if (br_writes[op->operand[1].value]) return 0;
            br_reads[op->operand[1].value] = 1u;
        } else if (op->form_id == 727u) {
            if (++memory_count > 1u || op->operand_count != 2u || op->operand[1].kind != CDISASM_IA64_OP_MEMORY ||
                !xxemul_ia64_gr_in_frame(frame_size, op->operand[1].value)) return 0;
            if (op->operand[1].value) reads[op->operand[1].value] = 1u;
        } else if (!arithmetic_form(op->form_id) || op->operand_count != 3u) return 0;
        if (writes[reg]) return 0;
        writes[reg] = 1u;
        if (!arithmetic_form(op->form_id)) continue;
        for (unsigned j = 1; j < 3; ++j) {
            if (op->operand[j].kind == CDISASM_IA64_OP_GR) {
                reg = op->operand[j].value;
                if (!xxemul_ia64_gr_in_frame(frame_size, reg)) return 0;
                if (reg) reads[reg] = 1u;
            } else if (op->operand[j].kind != CDISASM_IA64_OP_IMMEDIATE) return 0;
        }
    }
    for (unsigned i = 1; i < 128; ++i) if (reads[i] && writes[i]) return 0;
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
        unsigned other_operations = 0;
        /* Nontrivial bundles require proven-independent integer operations. */
        for (unsigned i = 0; i < bundle.logical_count; ++i) {
            const cdisasm_ia64_instruction *other = &bundle.instruction[i];
            const cdisasm_ia64_form *f;
            if (other == ins) continue;
            f = form_of(other->form_id);
            if (!f) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (strncmp(f->name, "nop.", 4)) ++other_operations;
        }
        if (other_operations && !independent_bundle(e, &bundle, ins)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        /* Rotating predicates require CFM/RSE rotation support. */
        if (ins->qp >= 16u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(form->name, "movl")) {
            if (ins->operand_count != 2u || ins->operand[0].kind != CDISASM_IA64_OP_GR ||
                !xxemul_ia64_gr_in_frame(e->ia64.rse_sof, ins->operand[0].value) || ins->operand[1].kind != CDISASM_IA64_OP_IMMEDIATE)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if ((e->ia64.predicates & (UINT64_C(1) << ins->qp)) && ins->operand[0].value)
                e->ia64.gr[gr_index(e, ins->operand[0].value)] = ins->operand[1].value;
        } else if (arithmetic_form(ins->form_id)) {
            if (ins->operand_count != 3u || ins->operand[0].kind != CDISASM_IA64_OP_GR || !xxemul_ia64_gr_in_frame(e->ia64.rse_sof, ins->operand[0].value) ||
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
                e->ia64.gr[gr_index(e, ins->operand[0].value)] = value;
        } else if (ins->form_id == 20u || ins->form_id == 21u || ins->form_id == 32u || ins->form_id == 33u ||
                   ins->form_id == 44u || ins->form_id == 45u || ins->form_id == 83u || ins->form_id == 84u) {
            unsigned p1, p2; int condition, active;
            if (ins->operand_count != 4u || ins->operand[0].kind != CDISASM_IA64_OP_PR || ins->operand[1].kind != CDISASM_IA64_OP_PR ||
                ins->operand[0].value >= 16u || ins->operand[1].value >= 16u ||
                !operand_value(e, &ins->operand[2], &left) || !operand_value(e, &ins->operand[3], &right))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            p1 = (unsigned)ins->operand[0].value; p2 = (unsigned)ins->operand[1].value;
            if (!strcmp(form->name, "cmp4.eq.unc")) condition = (uint32_t)left == (uint32_t)right;
            else if (!strcmp(form->name, "cmp.eq")) condition = left == right;
            else if (!strcmp(form->name, "cmp.ltu")) condition = left < right;
            else if (!strcmp(form->name, "cmp.lt")) condition = (left ^ (UINT64_C(1) << 63u)) < (right ^ (UINT64_C(1) << 63u));
            else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            active = (e->ia64.predicates & (UINT64_C(1) << ins->qp)) != 0;
            if (ins->form_id == 83u || ins->form_id == 84u) {
                if (p1) e->ia64.predicates &= ~(UINT64_C(1) << p1);
                if (p2) e->ia64.predicates &= ~(UINT64_C(1) << p2);
            }
            if (active) {
                if (p1) e->ia64.predicates = (e->ia64.predicates & ~(UINT64_C(1) << p1)) | ((uint64_t)condition << p1);
                if (p2) e->ia64.predicates = (e->ia64.predicates & ~(UINT64_C(1) << p2)) | ((uint64_t)!condition << p2);
            }
        } else if (ins->form_id == 682u) {
            /* I21: to branch register. The tag is a prediction hint. */
            if (ins->operand_count != 3u || ins->operand[0].kind != CDISASM_IA64_OP_BR || ins->operand[0].value >= 8u ||
                ins->operand[1].kind != CDISASM_IA64_OP_GR || !operand_value(e, &ins->operand[1], &value) ||
                ins->operand[2].kind != CDISASM_IA64_OP_TAG) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (e->ia64.predicates & (UINT64_C(1) << ins->qp)) e->ia64.br[ins->operand[0].value] = value;
        } else if (ins->form_id == 692u) {
            if (ins->operand_count != 2u || ins->operand[0].kind != CDISASM_IA64_OP_GR ||
                !xxemul_ia64_gr_in_frame(e->ia64.rse_sof, ins->operand[0].value) || ins->operand[1].kind != CDISASM_IA64_OP_BR ||
                ins->operand[1].value >= 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if ((e->ia64.predicates & (UINT64_C(1) << ins->qp)) && ins->operand[0].value)
                e->ia64.gr[gr_index(e, ins->operand[0].value)] = e->ia64.br[ins->operand[1].value];
        } else if (ins->form_id == 1706u) {
            uint64_t dest, sol, output;
            /* alloc adjusts the current frame and copies ar.pfs to r1. The
             * no-spill implementation handles non-rotating frames only. */
            if (ins->qp || ins->operand_count != 6u || ins->operand[0].kind != CDISASM_IA64_OP_GR ||
                ins->operand[1].kind != CDISASM_IA64_OP_AR || ins->operand[1].value != 64u ||
                ins->operand[2].value || ins->operand[5].value) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            dest = ins->operand[0].value; sol = ins->operand[3].value; output = ins->operand[4].value;
            if (!dest || sol > 96u || output > 96u - sol || sol + output > 96u - e->ia64.rse_base || !xxemul_ia64_gr_in_frame(sol + output, dest))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            e->ia64.rse_sof = (uint8_t)(sol + output); e->ia64.rse_sol = (uint8_t)sol;
            e->ia64.gr[gr_index(e, dest)] = e->ia64.pfs;
        } else if (ins->form_id == 123u || ins->form_id == 149u || ins->form_id == 253u ||
                   ins->form_id == 127u || ins->form_id == 153u || ins->form_id == 257u) {
            /* A bounded, non-rotating register stack; no RSE spilling. */
            if (ins->operand_count != 2u || ins->operand[0].kind != CDISASM_IA64_OP_BR || ins->operand[0].value >= 8u ||
                (ins->operand[1].kind != CDISASM_IA64_OP_TARGET &&
                 (ins->operand[1].kind != CDISASM_IA64_OP_BR || ins->operand[1].value >= 8u))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (e->ia64.predicates & (UINT64_C(1) << ins->qp)) {
                next = ins->operand[1].kind == CDISASM_IA64_OP_BR ? e->ia64.br[ins->operand[1].value] : ins->operand[1].target;
                if (next & 15u) return XXEMUL_STATUS_ADDRESS_FAULT;
                if ((ip & ~UINT64_C(15)) > UINT64_MAX - 16u) return XXEMUL_STATUS_ADDRESS_FAULT;
                e->ia64.br[ins->operand[0].value] = (ip & ~UINT64_C(15)) + 16u;
                e->ia64.pfs = (uint64_t)e->ia64.rse_sof | ((uint64_t)e->ia64.rse_sol << 7u);
                e->ia64.rse_base += e->ia64.rse_sol;
                e->ia64.rse_sof -= e->ia64.rse_sol; e->ia64.rse_sol = 0;
                e->ia64.ip = next;
                if (info) { info->address = ip; info->next_address = next; info->size = ins->slot_span; info->instruction_id = ins->semantic_id; }
                return XXEMUL_STATUS_OK;
            }
        } else if (ins->form_id == 126u || ins->form_id == 152u) {
            uint64_t sof = e->ia64.pfs & 127u, sol = (e->ia64.pfs >> 7u) & 127u;
            if (ins->operand_count != 1u || ins->operand[0].kind != CDISASM_IA64_OP_BR || ins->operand[0].value >= 8u)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (e->ia64.predicates & (UINT64_C(1) << ins->qp)) {
                next = e->ia64.br[ins->operand[0].value];
                if ((next & 15u) || (e->ia64.pfs & ~UINT64_C(0x3fff)) || sol > sof || sol > e->ia64.rse_base ||
                    sof > 96u - (e->ia64.rse_base - sol)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                e->ia64.rse_base -= (uint8_t)sol; e->ia64.rse_sof = (uint8_t)sof; e->ia64.rse_sol = (uint8_t)sol;
                e->ia64.ip = next;
                if (info) { info->address = ip; info->next_address = next; info->size = ins->slot_span; info->instruction_id = ins->semantic_id; }
                return XXEMUL_STATUS_OK;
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
        } else {
            int handled = 0;
            status = xxemul_ia64_memory_step(e, ins, &handled);
            if (!handled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (status != XXEMUL_STATUS_OK) return status;
        }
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
