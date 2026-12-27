/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_m68k_ops.h"
#if XXEMUL_ENABLE_ATARIST
#include "platforms/atarist/xxemul_atarist.h"
#endif

#include <limits.h>
#include <string.h>

/* MC68000 architectural interpreter. cdisasm owns instruction recognition,
 * extension words and legality; this file owns execution and bus accesses.
 * Undefined CCR bits (BCD N/V, DIV overflow N/Z, CHK Z/V/C) are preserved.
 * No prefetch queue is modeled. On its own the core has no external devices or
 * interrupt source, and RESET is a privileged no-op; an Atari ST (e->atari)
 * adds its 24-bit bus, interrupts and an approximate cycle count. */
#define SR_MASK UINT16_C(0xa71f)

static int original_frames(const xxemul *e)
{
    return e->cpu_id == CDISASM_M68K_CPU_68000 || e->cpu_id == CDISASM_M68K_CPU_68008;
}

static void sync_sp(xxemul_m68k_state *r)
{
    if (r->sr & S) r->ssp = r->a[7];
    else r->usp = r->a[7];
}

static void set_sr(xxemul_m68k_state *r, uint16_t sr)
{
    sync_sp(r);
    if ((r->sr ^ sr) & S) r->a[7] = (sr & S) ? r->ssp : r->usp;
    r->sr = sr & SR_MASK;
}

xxemul_m68k_state *xxemul_m68k_regs(xxemul *e)
{
    return e && e->arch == XXEMUL_ARCH_M68K ? &e->m68k : NULL;
}

xxemul_status xxemul_get_m68k_state(const xxemul *e, xxemul_m68k_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_M68K) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->m68k;
    sync_sp(state);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_m68k_state(xxemul *e, const xxemul_m68k_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_M68K || (state->pc & 1u)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->m68k = *state;
    e->m68k.sr &= SR_MASK;
    e->m68k.reserved = 0;
    sync_sp(&e->m68k);
    e->halted = 0;
    return XXEMUL_STATUS_OK;
}

uint8_t xxemul_m68k_operation(unsigned name_id)
{
    static const char *const names[] = {
#define X_NAME(name) #name,
        M68K_OPERATIONS(X_NAME)
#undef X_NAME
    };
    const char *name = cdisasm_m68k_name(name_id);
    for (unsigned i = 0; name && i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(names[i], name)) return (uint8_t)(i + 1u);
    return OP_other;
}

/* Decoded instructions by address. An entry counts only while the bytes in
 * memory are still the same, so code may change under it. */
#define CACHE_SLOTS 4096u
typedef struct cache_entry {
    cdisasm_m68k_instruction ins;
    uint32_t cpu_id;
    uint8_t operation, internal;
} cache_entry;

static xxemul_status fault(xxemul *e, uint32_t address, unsigned access)
{
    e->fault_address = address;
    e->fault_access = access; /* 1 read, 2 write, 8 instruction */
    e->fault_address_valid = 1;
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status data_alignment(xxemul *e, uint32_t address, unsigned size, unsigned access)
{
    uint64_t features;
    if (size == 1 || !(address & 1u)) return XXEMUL_STATUS_OK;
    features = cdisasm_m68k_cpu_features(e->cpu_id);
    if (features & CDISASM_M68K_FEATURE_FULLEA) return XXEMUL_STATUS_OK; /* 68020 and later */
    if (features & CDISASM_M68K_FEATURE_CF) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return fault(e, address, access);
}

static xxemul_status load(xxemul *e, uint32_t address, unsigned size, uint32_t *value)
{
    uint8_t bytes[4];
    unsigned i;
    xxemul_status status = data_alignment(e, address, size, 1);
    if (status != XXEMUL_STATUS_OK) return status;
#if XXEMUL_ENABLE_ATARIST
    if (e->atari) {
        if (!xxemul_atari_read(e, address, size, value)) {
            e->m68k_bus_error = 1;
            return fault(e, address, 1);
        }
        if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 0);
        return XXEMUL_STATUS_OK;
    }
#endif
    if ((uint64_t)address + size > UINT64_C(0x100000000) || xxemul_read_memory(e, address, bytes, size) != XXEMUL_STATUS_OK)
        return fault(e, address, 1);
    *value = 0;
    for (i = 0; i < size; ++i) *value = (*value << 8) | bytes[i];
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 0);
    return XXEMUL_STATUS_OK;
}

static xxemul_status store_value(xxemul *e, uint32_t address, unsigned size, uint32_t value)
{
    uint8_t bytes[4];
    unsigned i;
    xxemul_status status = data_alignment(e, address, size, 2);
    if (status != XXEMUL_STATUS_OK) return status;
#if XXEMUL_ENABLE_ATARIST
    if (e->atari) {
        if (!xxemul_atari_write(e, address, size, value)) {
            e->m68k_bus_error = 1;
            return fault(e, address, 2);
        }
        if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 1);
        return XXEMUL_STATUS_OK;
    }
#endif
    if ((uint64_t)address + size > UINT64_C(0x100000000)) return fault(e, address, 2);
    for (i = 0; i < size; ++i) bytes[i] = (uint8_t)(value >> ((size - 1u - i) * 8u));
    if (xxemul_write_memory(e, address, bytes, size) != XXEMUL_STATUS_OK) return fault(e, address, 2);
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, address, size, 1);
    return XXEMUL_STATUS_OK;
}

#if XXEMUL_ENABLE_ATARIST
static int is_memory(const cdisasm_m68k_operand *op)
{
    return (op->type >= CDISASM_M68K_OP_PREDEC && op->type <= CDISASM_M68K_OP_IND) || (op->type == CDISASM_M68K_OP_EA && op->ea_mode != CDISASM_M68K_EA_DN && op->ea_mode != CDISASM_M68K_EA_AN);
}

/* The low bits hold the cycles, this one says that two of them come before the
 * first access to the bus. */
/* Cycles of an MC68000 besides four for each word on the bus (MC68000 User's
 * Manual, section 8). What depends on data is added in execute(). */
uint8_t xxemul_m68k_internal_cycles(const cdisasm_m68k_instruction *ins, unsigned operation)
{
    const cdisasm_m68k_operand *ops = ins->operand, *last = ins->operand_count ? &ops[ins->operand_count - 1] : ops;
    const unsigned opcode = ins->opcode, count = ins->operand_count;
    const int is_long = ins->size == 'l', to_memory = count && is_memory(last);
    unsigned cycles = 0, lead = 0;
    if (operation == OP_lea || operation == OP_pea || operation == OP_jmp || operation == OP_jsr) {
        unsigned mode = ops[0].ea_mode;
        int index = mode == CDISASM_M68K_EA_INDEX || mode == CDISASM_M68K_EA_PC_INDEX;
        if (operation == OP_lea || operation == OP_pea) return index ? M68K_LEAD | 4 : 0;
        return index ? M68K_LEAD | 6 : mode == CDISASM_M68K_EA_IND ? 4 : mode == CDISASM_M68K_EA_ABS_L ? 0 : M68K_LEAD | 2;
    }
    for (unsigned i = 0; i < count && i < 2; ++i) {
        unsigned mode = ops[i].type == CDISASM_M68K_OP_PREDEC ? CDISASM_M68K_EA_PREDEC : ops[i].type == CDISASM_M68K_OP_EA ? ops[i].ea_mode : 0xffu;
        int first = i == 0 || ops[0].type == CDISASM_M68K_OP_DREG || ops[0].type == CDISASM_M68K_OP_AREG || ops[0].type == CDISASM_M68K_OP_QUICK;
        if (mode == CDISASM_M68K_EA_INDEX || mode == CDISASM_M68K_EA_PC_INDEX) {
            cycles += first ? 2 : 4;
            if (first) lead = M68K_LEAD;
        } else if (mode == CDISASM_M68K_EA_PREDEC && operation != OP_movem && !(i == 1 && (operation == OP_move || operation == OP_abcd || operation == OP_sbcd || operation == OP_addx || operation == OP_subx))) {
            cycles += first ? 2 : 4;
            if (first) lead = M68K_LEAD;
        }
    }
    switch (operation) {
        case OP_rts: case OP_rte: case OP_rtr: return 4;
        case OP_reset: return 128;
        case OP_exg: return 2;
        case OP_movem: return (uint8_t)((cycles + (ops[0].type == CDISASM_M68K_OP_EA ? 4 : 0)) | lead);
        case OP_move:
            if (last->type == CDISASM_M68K_OP_SR || last->type == CDISASM_M68K_OP_CCR) cycles += 8;
            else if (ops[0].type == CDISASM_M68K_OP_SR) cycles += to_memory ? 4 : 2;
            break;
        case OP_btst: cycles += to_memory ? 0 : 2; break;
        case OP_bchg: case OP_bset: cycles += to_memory ? 0 : 2; break;
        case OP_bclr: cycles += to_memory ? 0 : 4; break;
        case OP_chk: cycles += 6; break;
        case OP_abcd: case OP_sbcd: cycles += to_memory ? 0 : 2; break;
        case OP_nbcd: cycles += to_memory ? 0 : 2; break;
        case OP_addx: case OP_subx: cycles += is_long && !to_memory ? 4 : 0; break;
        case OP_clr: case OP_not: case OP_neg: case OP_negx: cycles += is_long && !to_memory ? 2 : 0; break;
        case OP_tas: cycles += to_memory ? 2 : 0; break;
        case OP_cmpa: cycles += 2; break;
        case OP_adda: case OP_suba: cycles += is_long && is_memory(&ops[0]) ? 2 : 4; break;
        case OP_cmp: case OP_cmpi: cycles += is_long && !to_memory ? 2 : 0; break;
        case OP_addq: case OP_subq: cycles += !to_memory && (is_long || (opcode & 0x38u) == 8u) ? 4 : 0; break;
        case OP_andi: case OP_ori: case OP_eori:
            if (last->type == CDISASM_M68K_OP_SR || last->type == CDISASM_M68K_OP_CCR) cycles += 12;
            else cycles += is_long && !to_memory ? (operation == OP_andi ? 2 : 4) : 0;
            break;
        case OP_addi: case OP_subi: cycles += is_long && !to_memory ? 4 : 0; break;
        case OP_add: case OP_sub: case OP_and: case OP_or: case OP_eor:
            cycles += is_long && !to_memory ? (is_memory(&ops[0]) ? 2 : 4) : 0;
            break;
        default: break;
    }
    if ((opcode & 0xf0c0u) == 0x50c0u && (opcode & 0x38u) != 8u && to_memory) cycles += 4; /* Scc reads first */
    return (uint8_t)(cycles | lead);
}
#endif

/* The instruction at pc. *decoded points into the cache, or at scratch. */
static xxemul_status decode(xxemul *e, cache_entry *scratch, const cache_entry **decoded)
{
    uint8_t bytes[CDISASM_M68K_MAX_LENGTH];
    uint32_t pc = e->m68k.pc;
    size_t available;
    const uint8_t *code = NULL;
    cache_entry *entry;
    cdisasm_m68k_instruction *ins;
    *decoded = scratch;
    ins = &scratch->ins;
#if XXEMUL_ENABLE_ATARIST
    if (e->atari) {
        if (!(pc & 1u)) code = xxemul_atari_code(e, pc, &available);
        if (!code) {
            e->m68k_bus_error = !(pc & 1u);
            return fault(e, pc, 8);
        }
    }
#endif
    if (!code) {
        if ((pc & 1u) || pc < e->region_address || (uint64_t)pc - e->region_address >= e->region_size) return fault(e, pc, 8);
        available = e->region_size - (size_t)((uint64_t)pc - e->region_address);
        code = e->region_data + (size_t)((uint64_t)pc - e->region_address);
    }
    if (available < 2) return fault(e, pc, 8);
    if (!e->x86_decode_cache) e->x86_decode_cache = xx_mem_calloc(CACHE_SLOTS, sizeof(cache_entry));
    entry = e->x86_decode_cache ? (cache_entry *)(void *)e->x86_decode_cache + ((pc >> 1) & (CACHE_SLOTS - 1u)) : NULL;
    if (entry && entry->ins.length && entry->ins.address == pc && entry->cpu_id == e->cpu_id && entry->ins.length <= available &&
        !memcmp(entry->ins.bytes, code, entry->ins.length)) {
        *decoded = entry;
        return XXEMUL_STATUS_OK;
    }
    if (available > sizeof(bytes)) available = sizeof(bytes);
    memset(bytes, 0, sizeof(bytes));
    memcpy(bytes, code, available);
    memset(scratch, 0, sizeof(*scratch));
    if (cdisasm_m68k_decode(e->cpu_id, 0, bytes, available, pc, NULL, ins)) {
        scratch->cpu_id = e->cpu_id;
        scratch->operation = xxemul_m68k_operation(ins->name_id);
#if XXEMUL_ENABLE_ATARIST
        if (e->atari) scratch->internal = xxemul_m68k_internal_cycles(ins, scratch->operation);
#endif
        if (entry) {
            *entry = *scratch;
            memcpy(entry->ins.bytes, bytes, sizeof(bytes));
        }
        return XXEMUL_STATUS_OK;
    }
    /* Distinguish a valid instruction with missing extension words from an
     * illegal encoding. Padding is used only for this length probe. */
    if (available < sizeof(bytes) && cdisasm_m68k_decode(e->cpu_id, 0, bytes, sizeof(bytes), pc, NULL, ins))
        return fault(e, pc + (uint32_t)(available & ~(size_t)1), 8);
    memset(scratch, 0, sizeof(*scratch));
    ins->opcode = (uint16_t)((bytes[0] << 8) | bytes[1]);
    ins->address = pc;
    ins->length = 2;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

typedef struct operand_ref {
    unsigned kind; /* 0 immediate, 1 Dn, 2 An, 3 memory, 4 CCR, 5 SR, 6 USP */
    unsigned reg, size;
    uint32_t address, value;
} operand_ref;

static operand_ref resolve(xxemul_m68k_state *r, const cdisasm_m68k_operand *op, unsigned size, int update)
{
    operand_ref ref = {0, op->reg, size, 0, (uint32_t)op->imm};
    unsigned mode = op->ea_mode, step = size == 1 && op->reg == 7 ? 2 : size;
    uint32_t index;
    switch (op->type) {
        case CDISASM_M68K_OP_DREG: ref.kind = 1; return ref;
        case CDISASM_M68K_OP_AREG: ref.kind = 2; return ref;
        case CDISASM_M68K_OP_RREG:
            ref.kind = op->reg < 8 ? 1 : 2;
            ref.reg &= 7;
            return ref;
        case CDISASM_M68K_OP_CCR: ref.kind = 4; return ref;
        case CDISASM_M68K_OP_SR: ref.kind = 5; return ref;
        case CDISASM_M68K_OP_USP: ref.kind = 6; return ref;
        case CDISASM_M68K_OP_PREDEC: mode = CDISASM_M68K_EA_PREDEC; break;
        case CDISASM_M68K_OP_POSTINC: mode = CDISASM_M68K_EA_POSTINC; break;
        case CDISASM_M68K_OP_DISP: mode = CDISASM_M68K_EA_DISP; break;
        case CDISASM_M68K_OP_IND: mode = CDISASM_M68K_EA_IND; break;
        case CDISASM_M68K_OP_EA: break;
        default: return ref;
    }
    ref.kind = 3;
    switch (mode) {
        case CDISASM_M68K_EA_DN: ref.kind = 1; break;
        case CDISASM_M68K_EA_AN: ref.kind = 2; break;
        case CDISASM_M68K_EA_IND: ref.address = r->a[op->reg]; break;
        case CDISASM_M68K_EA_POSTINC:
            ref.address = r->a[op->reg];
            if (update) r->a[op->reg] += step;
            break;
        case CDISASM_M68K_EA_PREDEC:
            if (update) r->a[op->reg] -= step;
            ref.address = r->a[op->reg];
            break;
        case CDISASM_M68K_EA_DISP: ref.address = r->a[op->reg] + (uint32_t)op->disp; break;
        case CDISASM_M68K_EA_INDEX:
        case CDISASM_M68K_EA_PC_INDEX:
            index = op->reg2 < 8 ? r->d[op->reg2] : r->a[op->reg2 - 8];
            if (op->index_size == 2) index = sext(index, 2);
            ref.address = (mode == CDISASM_M68K_EA_INDEX ? r->a[op->reg] : op->ext_address) + (uint32_t)op->disp + index * op->scale;
            break;
        case CDISASM_M68K_EA_ABS_W: ref.address = sext((uint32_t)op->imm, 2); break;
        case CDISASM_M68K_EA_ABS_L:
        case CDISASM_M68K_EA_PC_DISP: ref.address = (uint32_t)op->imm; break;
        default: ref.kind = 0; break;
    }
    return ref;
}

static xxemul_status read_ref(xxemul *e, operand_ref ref, uint32_t *value)
{
    xxemul_m68k_state *r = &e->m68k;
    switch (ref.kind) {
        case 1: *value = r->d[ref.reg]; break;
        case 2: *value = r->a[ref.reg]; break;
        case 3: return load(e, ref.address, ref.size, value);
        case 4: *value = r->sr & 31u; break;
        case 5: *value = r->sr; break;
        case 6: *value = r->usp; break;
        default: *value = ref.value; break;
    }
    *value &= mask_for(ref.size);
    return XXEMUL_STATUS_OK;
}

static xxemul_status write_ref(xxemul *e, operand_ref ref, uint32_t value)
{
    xxemul_m68k_state *r = &e->m68k;
    uint32_t mask = mask_for(ref.size);
    switch (ref.kind) {
        case 1: r->d[ref.reg] = (r->d[ref.reg] & ~mask) | (value & mask); break;
        case 2: r->a[ref.reg] = ref.size == 2 ? sext(value, 2) : value; break;
        case 3: return store_value(e, ref.address, ref.size, value);
        case 4: r->sr = (uint16_t)((r->sr & ~31u) | (value & 31u)); break;
        case 5: set_sr(r, (uint16_t)value); break;
        case 6: r->usp = value; break;
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status push(xxemul *e, unsigned size, uint32_t value)
{
    e->m68k.a[7] -= size;
    return store_value(e, e->m68k.a[7], size, value);
}

static xxemul_status pop(xxemul *e, unsigned size, uint32_t *value)
{
    xxemul_status status = load(e, e->m68k.a[7], size, value);
    if (status == XXEMUL_STATUS_OK) e->m68k.a[7] += size;
    return status;
}

static xxemul_status exception(xxemul *e, unsigned vector, uint16_t opcode, uint32_t saved_pc)
{
    xxemul_m68k_state *r = &e->m68k;
    uint32_t target, sp;
    uint16_t old_sr = r->sr;
    uint32_t access_address = (uint32_t)e->fault_address;
    unsigned access = e->fault_access;
    uint8_t bytes[4];
    const int access_error = vector == 2 || vector == 3;
    xxemul_status fallback = vector == 4 ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : access_error ? XXEMUL_STATUS_ADDRESS_FAULT : XXEMUL_STATUS_HALTED;
    e->m68k_exception_vector = vector;
    e->m68k_exception_opcode = opcode;
    /* Later CPUs push a format/vector word and use different bus fault
     * frames and vector bases. Never enter a handler with a 68000 frame. */
    if (!original_frames(e)) return access_error ? XXEMUL_STATUS_ADDRESS_FAULT : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* An absent table/zero vector is a host-visible stop, not a recursive
     * fault while trying to read an unmapped vector table. */
    if (e->region_address != 0 || xxemul_read_memory(e, vector * 4u, bytes, 4) != XXEMUL_STATUS_OK) goto unhandled;
    target = ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) | ((uint32_t)bytes[2] << 8) | bytes[3];
    if (!target) goto unhandled;
    if (e->memory_hook && e->in_step) e->memory_hook(e->memory_hook_context, vector * 4u, 4, 0);
    set_sr(r, (uint16_t)((old_sr | S) & ~T));
    sp = r->a[7] - (access_error ? 14u : 6u);
    if (access_error) {
        /* PRM B-2: SSW, access address, IR, SR, PC (seven words). */
        /* I/N is zero while processing an instruction (including its
         * data cycles); function code distinguishes data from program. */
        uint16_t ssw = (uint16_t)((access == 2 ? 0 : 16) | (old_sr & S ? 4 : 0) | (access == 8 ? 2 : 1));
        if (store_value(e, sp, 2, ssw) != XXEMUL_STATUS_OK || store_value(e, sp + 2, 4, access_address) != XXEMUL_STATUS_OK ||
            store_value(e, sp + 6, 2, opcode) != XXEMUL_STATUS_OK)
            goto double_fault;
    }
    if (store_value(e, sp + (access_error ? 8u : 0u), 2, old_sr) != XXEMUL_STATUS_OK || store_value(e, sp + (access_error ? 10u : 2u), 4, saved_pc) != XXEMUL_STATUS_OK)
        goto double_fault;
    r->a[7] = sp;
    r->pc = target;
    /* 34 in all with the frame: the vector, two words of code and six idle cycles. */
    e->m68k_extra_cycles += vector >= 32 || (vector >= 4 && vector <= 11 && vector != 5 && vector != 6 && vector != 9) ? 18u : 22u;
    sync_sp(r);
    return XXEMUL_STATUS_OK;
double_fault:
    e->halted = 1;
    return XXEMUL_STATUS_ADDRESS_FAULT;
unhandled:
    if (fallback == XXEMUL_STATUS_HALTED) e->halted = 1;
    return fallback;
}

xxemul_status xxemul_m68k_interrupt(xxemul *e, unsigned level, unsigned vector)
{
    xxemul_status status;
    e->fault_address_valid = 0;
    status = exception(e, vector, 0, e->m68k.pc);
    if (status == XXEMUL_STATUS_OK) e->m68k.sr = (uint16_t)((e->m68k.sr & ~0x0700u) | (level << 8));
    return status;
}

static uint32_t decimal(xxemul_m68k_state *r, uint32_t dst, uint32_t src, int sub)
{
    int x = !!(r->sr & X), carry, result;
    dst &= 255u;
    src &= 255u;
    if (sub) {
        result = (int)dst - (int)src - x;
        if ((int)(dst & 15u) - (int)(src & 15u) - x < 0) result -= 6;
        carry = (int)dst - (int)src - x < 0;
        if (carry) result -= 0x60;
    } else {
        result = (int)dst + (int)src + x;
        if ((dst & 15u) + (src & 15u) + (unsigned)x > 9) result += 6;
        carry = result > 0x99;
        if (carry) result += 0x60;
    }
    r->sr = (uint16_t)((r->sr & ~(X | C)) | (carry ? X | C : 0));
    if (result & 255) r->sr &= (uint16_t)~Z;
    return (uint32_t)result & 255u;
}

/* The time of a division on an MC68000 besides the opcode's fetch: it makes 15
 * steps, and a step takes longer when it cannot subtract at once. */
static unsigned divide_cycles(uint32_t dividend, uint32_t divisor, int is_signed)
{
    unsigned half = 0; /* pairs of cycles */
    uint32_t high;
    if (is_signed) {
        int negative = dividend >> 31, other = (divisor >> 15) & 1u;
        uint32_t quotient;
        if (negative) dividend = 0u - dividend;
        divisor = other ? 0x10000u - (divisor & 0xffffu) : divisor & 0xffffu;
        if (dividend >> 16 >= divisor) return negative ? 14u : 12u;
        quotient = dividend / divisor;
        half = 59u + (unsigned)negative;
        if (!other) half = negative ? half + 1u : half - 1u;
        for (unsigned i = 1; i < 16; ++i) half += !(quotient >> i & 1u);
        return half * 2u;
    }
    if (dividend >> 16 >= divisor) return 6;
    high = divisor << 16;
    half = 36;
    for (unsigned i = 0; i < 15; ++i) {
        int carry = dividend >> 31;
        dividend <<= 1;
        if (carry) dividend -= high;
        else {
            half += 2;
            if (dividend >= high) {
                dividend -= high;
                --half;
            }
        }
    }
    return half * 2u;
}

static xxemul_status execute(xxemul *e, const cdisasm_m68k_instruction *ins, unsigned operation, uint32_t *next)
{
    xxemul_m68k_state *r = &e->m68k;
    const cdisasm_m68k_operand *ops = ins->operand;
    unsigned size = ins->size == 'b' ? 1u : ins->size == 'w' ? 2u : 4u;
    unsigned count = ins->operand_count, opcode = ins->opcode;
    operand_ref src, dst;
    uint32_t a = 0, b = 0, result = 0;
    xxemul_status status;
#define IS(name) (operation == OP_##name)
#define TRY(call)                                      \
    do {                                               \
        status = (call);                               \
        if (status != XXEMUL_STATUS_OK) return status; \
    } while (0)
#define SOURCE(i, n)                       \
    do {                                   \
        src = resolve(r, &ops[i], (n), 1); \
        TRY(read_ref(e, src, &a));         \
    } while (0)
#define DEST(i, n)                         \
    do {                                   \
        dst = resolve(r, &ops[i], (n), 1); \
        TRY(read_ref(e, dst, &b));         \
    } while (0)
#define WRITE(v) TRY(write_ref(e, dst, (v)))
    if ((ins->flags & CDISASM_M68K_FLAG_PRIVILEGED) && !(r->sr & S)) return exception(e, 8, ins->opcode, r->pc);
    if (IS(nop) || IS(reset)) return XXEMUL_STATUS_OK;
    if (IS(illegal)) {
        if (e->debug_traps) {
            r->pc = *next;
            return XXEMUL_STATUS_BREAKPOINT;
        }
        return exception(e, 4, ins->opcode, r->pc);
    }
    if (IS(trap)) return exception(e, 32u + (opcode & 15u), ins->opcode, *next);
    if (IS(trapv)) return r->sr & V ? exception(e, 7, ins->opcode, *next) : XXEMUL_STATUS_OK;
    if (IS(stop)) {
        set_sr(r, (uint16_t)ops[0].imm);
        r->pc = *next;
#if XXEMUL_ENABLE_ATARIST
        if (e->atari) { /* wait for an interrupt */
            xxemul_atari_stop(e);
            return XXEMUL_STATUS_OK;
        }
#endif
        e->halted = 1;
        return XXEMUL_STATUS_HALTED;
    }
    if (IS(rts) || IS(rtr) || IS(rte)) {
        if (!IS(rts)) TRY(pop(e, 2, &a));
        TRY(pop(e, 4, next));
        if (IS(rtr)) r->sr = (uint16_t)((r->sr & ~31u) | (a & 31u));
        if (IS(rte)) set_sr(r, (uint16_t)a);
        return XXEMUL_STATUS_OK;
    }
    if (IS(link)) {
        unsigned reg = ops[0].reg;
        a = r->a[reg];
        TRY(push(e, 4, a));
        r->a[reg] = r->a[7];
        r->a[7] += (uint32_t)ops[1].imm;
        return XXEMUL_STATUS_OK;
    }
    if (IS(unlk)) {
        r->a[7] = r->a[ops[0].reg];
        TRY(pop(e, 4, &a));
        r->a[ops[0].reg] = a;
        return XXEMUL_STATUS_OK;
    }
    if (IS(lea) || IS(pea) || IS(jmp) || IS(jsr)) {
        src = resolve(r, &ops[0], 4, 0);
        if (IS(lea)) r->a[ops[1].reg] = src.address;
        else if (IS(pea)) TRY(push(e, 4, src.address));
        else {
            if (IS(jsr)) TRY(push(e, 4, *next));
            *next = src.address;
        }
        return XXEMUL_STATUS_OK;
    }
    if ((opcode & 0xf000u) == 0x6000u) {
        unsigned cc = (opcode >> 8) & 15u;
        if (cc == 1) TRY(push(e, 4, *next));
        if (cc <= 1 || condition(r->sr, cc)) {
            *next = (uint32_t)ins->branch_target;
            e->m68k_lead_cycles = 2;
            if (ins->length == 2) e->m68k_extra_cycles += 6;
            else e->m68k_extra_cycles += 2;
        } else e->m68k_extra_cycles += 4;
        return XXEMUL_STATUS_OK;
    }
    if ((opcode & 0xf0f8u) == 0x50c8u) { /* DBcc never changes CCR. */
        if (!condition(r->sr, (opcode >> 8) & 15u)) {
            unsigned reg = opcode & 7u;
            uint32_t low = (r->d[reg] - 1u) & 0xffffu;
            r->d[reg] = (r->d[reg] & 0xffff0000u) | low;
            if (low != 0xffffu) *next = (uint32_t)ins->branch_target;
            e->m68k_lead_cycles = 2;
            e->m68k_extra_cycles += low != 0xffffu ? 2u : 6u;
        } else e->m68k_extra_cycles += 4;
        return XXEMUL_STATUS_OK;
    }
    if ((opcode & 0xf0c0u) == 0x50c0u) {
        dst = resolve(r, &ops[0], 1, 1);
        a = condition(r->sr, (opcode >> 8) & 15u) ? 255u : 0u;
        if (a && dst.kind == 1) e->m68k_extra_cycles += 2;
        WRITE(a);
        return XXEMUL_STATUS_OK;
    }
    if (IS(movem)) {
        int from_memory = ops[0].type == CDISASM_M68K_OP_EA;
        const cdisasm_m68k_operand *mem = &ops[from_memory ? 0 : 1];
        uint32_t list = ops[from_memory ? 1 : 0].value;
        uint32_t original[16];
        int i, predec = mem->ea_mode == CDISASM_M68K_EA_PREDEC;
        src = resolve(r, mem, size, 0);
        a = src.address;
        for (i = 0; i < 16; ++i) original[i] = i < 8 ? r->d[i] : r->a[i - 8];
        for (i = 0; i < 16; ++i) {
            unsigned reg = predec ? 15u - (unsigned)i : (unsigned)i;
            if (!(list & (1u << reg))) continue;
            if (predec) a -= size;
            if (from_memory) {
                TRY(load(e, a, size, &b));
                if (size == 2) b = sext(b, 2);
                if (reg < 8) r->d[reg] = b;
                else r->a[reg - 8] = b;
            } else TRY(store_value(e, a, size, original[reg]));
            if (!predec) a += size;
        }
        if (predec || mem->ea_mode == CDISASM_M68K_EA_POSTINC) r->a[mem->reg] = a;
        return XXEMUL_STATUS_OK;
    }
    if (IS(movep)) {
        int from_memory = ops[0].type == CDISASM_M68K_OP_DISP;
        const cdisasm_m68k_operand *mem = &ops[from_memory ? 0 : 1];
        unsigned reg = ops[from_memory ? 1 : 0].reg, i;
        a = r->a[mem->reg] + (uint32_t)mem->disp;
        for (i = 0; i < size; ++i) {
            if (from_memory) {
                TRY(load(e, a + i * 2u, 1, &b));
                result = (result << 8) | b;
            } else TRY(store_value(e, a + i * 2u, 1, r->d[reg] >> ((size - 1u - i) * 8u)));
        }
        if (from_memory) r->d[reg] = (r->d[reg] & ~mask_for(size)) | result;
        return XXEMUL_STATUS_OK;
    }
    if (IS(move) || IS(movea) || IS(moveq)) {
        SOURCE(0, size);
        dst = resolve(r, &ops[1], size, 1);
        WRITE(a);
        if (IS(moveq) || (IS(move) && src.kind != 4 && src.kind != 5 && src.kind != 6 && dst.kind < 4)) logic_flags(&r->sr, a, size);
        return XXEMUL_STATUS_OK;
    }
    if (IS(exg)) {
        SOURCE(0, 4);
        DEST(1, 4);
        WRITE(a);
        TRY(write_ref(e, src, b));
        return XXEMUL_STATUS_OK;
    }
    if (IS(swap) || IS(ext) || IS(extb)) {
        DEST(0, IS(swap) ? 4 : size);
        result = IS(swap) ? (b << 16) | (b >> 16) : sext(b, size == 2 || IS(extb) ? 1 : 2);
        WRITE(result);
        logic_flags(&r->sr, result, dst.size);
        return XXEMUL_STATUS_OK;
    }
    if (IS(btst) || IS(bchg) || IS(bclr) || IS(bset)) {
        SOURCE(0, 4);
        DEST(1, size);
        if (size == 4 && a & 16u && !IS(btst)) e->m68k_extra_cycles += 2;
        a = UINT32_C(1) << (a % (size == 4 ? 32u : 8u));
        r->sr = (uint16_t)((r->sr & ~Z) | (b & a ? 0 : Z));
        if (IS(bchg)) WRITE(b ^ a);
        if (IS(bclr)) WRITE(b & ~a);
        if (IS(bset)) WRITE(b | a);
        return XXEMUL_STATUS_OK;
    }
    if ((opcode & 0xf000u) == 0xe000u) {
        unsigned type, shifts;
        int left = !!(opcode & 0x100u);
        if (count == 1) {
            DEST(0, 2);
            type = (opcode >> 9) & 3u;
            shifts = 1;
        } else {
            SOURCE(0, 4);
            shifts = a & 63u;
            DEST(1, size);
            type = (opcode >> 3) & 3u;
        }
        e->m68k_extra_cycles += count == 1 ? 0u : 2u * shifts + (size == 4 ? 4u : 2u);
        result = shift_value(&r->sr, b, dst.size, shifts, type, left);
        WRITE(result);
        return XXEMUL_STATUS_OK;
    }
    if (IS(mulu) || IS(muls) || IS(divu) || IS(divs)) {
        SOURCE(0, 2);
        DEST(1, 4);
        if (IS(mulu) || IS(muls)) {
            e->m68k_extra_cycles += 34;
            for (uint32_t bits = IS(mulu) ? a & 0xffffu : (a ^ (a << 1)) & 0xffffu; bits; bits &= bits - 1u) e->m68k_extra_cycles += 2;
            result = IS(mulu) ? a * (b & 0xffffu) : (uint32_t)((int32_t)(int16_t)a * (int32_t)(int16_t)b);
            WRITE(result);
            logic_flags(&r->sr, result, 4);
        } else {
            int64_t dividend = IS(divs) ? (int32_t)b : (int64_t)b;
            int64_t divisor = IS(divs) ? (int16_t)a : (int64_t)a;
            int64_t quotient, remainder;
            if (!divisor) return exception(e, 5, ins->opcode, *next);
            e->m68k_extra_cycles += divide_cycles(b, a, IS(divs));
            quotient = dividend / divisor;
            remainder = dividend % divisor;
            r->sr &= (uint16_t)~C;
            if (IS(divs) ? quotient < -32768 || quotient > 32767 : quotient > 65535) r->sr |= V;
            else {
                result = ((uint32_t)remainder << 16) | ((uint32_t)quotient & 0xffffu);
                WRITE(result);
                logic_flags(&r->sr, (uint32_t)quotient, 2);
            }
        }
        return XXEMUL_STATUS_OK;
    }
    if (IS(chk)) {
        SOURCE(0, 2);
        DEST(1, 2);
        if ((int16_t)b < 0 || (int16_t)b > (int16_t)a) {
            r->sr = (uint16_t)((r->sr & ~N) | ((int16_t)b < 0 ? N : 0));
            return exception(e, 6, ins->opcode, *next);
        }
        return XXEMUL_STATUS_OK;
    }
    if (IS(abcd) || IS(sbcd) || IS(nbcd)) {
        if (count == 2) {
            SOURCE(0, 1);
            DEST(1, 1);
        } else {
            DEST(0, 1);
            a = b;
            b = 0;
        }
        result = decimal(r, b, a, !IS(abcd));
        WRITE(result);
        return XXEMUL_STATUS_OK;
    }
    if (IS(clr) || IS(tst) || IS(tas) || IS(not) || IS(neg) || IS(negx)) {
        /* MC68000 CLR performs a read bus cycle even though it discards data. */
        if (IS(clr) && !original_frames(e)) dst = resolve(r, &ops[0], size, 1);
        else DEST(0, size);
        if (IS(neg) || IS(negx)) result = arithmetic(&r->sr, 0, b, size, 1, IS(negx), 0);
        else {
            result = IS(clr) ? 0 : IS(not) ? ~b : b;
            logic_flags(&r->sr, result, size);
        }
        if (IS(tas)) result |= 128u;
        if (!IS(tst)) WRITE(result);
        return XXEMUL_STATUS_OK;
    }
    if (IS(adda) || IS(suba) || IS(cmpa)) {
        SOURCE(0, size);
        DEST(1, 4);
        if (size == 2) a = sext(a, 2);
        if (IS(cmpa)) (void)arithmetic(&r->sr, b, a, 4, 1, 0, 1);
        else WRITE(IS(adda) ? b + a : b - a);
        return XXEMUL_STATUS_OK;
    }
    if (IS(add) || IS(addi) || IS(addq) || IS(addx) || IS(sub) || IS(subi) || IS(subq) || IS(subx) || IS(cmp) || IS(cmpi) || IS(cmpm)) {
        int compare = IS(cmp) || IS(cmpi) || IS(cmpm), sub = !(IS(add) || IS(addi) || IS(addq) || IS(addx)), extended = IS(addx) || IS(subx);
        SOURCE(0, size);
        dst = resolve(r, &ops[1], size, 1);
        if (dst.kind == 2) dst.size = 4; /* ADDQ/SUBQ An is always long. */
        TRY(read_ref(e, dst, &b));
        result = dst.kind == 2 ? (sub ? b - a : b + a) : arithmetic(&r->sr, b, a, size, sub, extended, compare);
        if (!compare) WRITE(result);
        return XXEMUL_STATUS_OK;
    }
    if (IS(and) || IS(andi) || IS(or) || IS(ori) || IS(eor) || IS(eori)) {
        SOURCE(0, size);
        DEST(1, size);
        result = IS(and) || IS(andi) ? b & a : IS(or) || IS(ori) ? b | a : b ^ a;
        WRITE(result);
        if (dst.kind < 4) logic_flags(&r->sr, result, size);
        return XXEMUL_STATUS_OK;
    }
    return exception(e, 4, ins->opcode, r->pc);
#undef IS
#undef TRY
#undef SOURCE
#undef DEST
#undef WRITE
}

/* Several extensions reuse a 68000 opcode (bitfields versus shifts, TRAPcc
 * versus Scc) or mnemonic (long multiply and divide). Only share execution
 * after matching a form understood by the interpreter. */
static int shared_form(const cdisasm_m68k_instruction *ins)
{
    const char *name = cdisasm_m68k_name(ins->name_id);
    unsigned i;
    if (!strcmp(name, "rte") || !strcmp(name, "stop")) return 0;
    for (i = 0; i < ins->operand_count; ++i) {
        const cdisasm_m68k_operand *op = &ins->operand[i];
        if (op->type == CDISASM_M68K_OP_SR || (op->ext_flags & CDISASM_M68K_EXT_FULL)) return 0;
        if (op->type == CDISASM_M68K_OP_EA && op->ea_mode == CDISASM_M68K_EA_PREDEC && !strcmp(name, "movem") &&
            (ins->operand[0].value & (1u << (8u + op->reg)))) return 0;
        /* Leave ColdFire byte-sized stack adjustments to a ColdFire implementation. */
        if ((ins->features & CDISASM_M68K_FEATURE_CF) && ins->size == 'b' && op->reg == 7 &&
            (op->ea_mode == CDISASM_M68K_EA_POSTINC || op->ea_mode == CDISASM_M68K_EA_PREDEC)) return 0;
    }
    if (!strcmp(name, "extb") || ((ins->opcode & 0xf000u) == 0x6000u && ins->size == 'l') ||
        (ins->opcode & 0xffc0u) == 0x42c0u) return 1; /* MOVE from CCR */
    if (!(ins->features & CDISASM_M68K_FEATURE_CF))
        return !(ins->features & ~(uint64_t)(CDISASM_M68K_FEATURE_BASE | CDISASM_M68K_FEATURE_MOVEP));
    /* ColdFire has a separate form table, including encodings shared with
     * classic integer instructions and others with entirely new meanings. */
    {
        cdisasm_m68k_instruction classic;
        if (!cdisasm_m68k_decode(CDISASM_M68K_CPU_68000, 0, ins->bytes, ins->length, ins->address, NULL, &classic) ||
            classic.name_id != ins->name_id || classic.size != ins->size || classic.length != ins->length ||
            classic.operand_count != ins->operand_count) return 0;
        for (i = 0; i < ins->operand_count; ++i)
            if (classic.operand[i].type != ins->operand[i].type) return 0;
        return 1;
    }
}

xxemul_status xxemul_m68k_step(xxemul *e, xxemul_step_info *info)
{
    cache_entry scratch;
    const cache_entry *decoded;
    const cdisasm_m68k_instruction *ins;
    uint32_t pc = e->m68k.pc, next, fault_pc = pc;
    uint16_t initial_sr = e->m68k.sr;
    int later_cpu = !original_frames(e);
    xxemul_m68k_state before;
    xxemul_status status;
    unsigned trap_vector = 0;
    if (later_cpu) before = e->m68k;
    e->m68k_exception_vector = 0;
    e->fault_address_valid = 0;
    e->m68k_bus_error = 0;
    e->m68k_extra_cycles = 0;
    e->m68k_lead_cycles = 0;
    scratch.ins.length = 0;
    scratch.ins.name_id = 0;
    scratch.ins.opcode = 0;
    status = decode(e, &scratch, &decoded);
    ins = &decoded->ins;
    next = pc + ins->length;
    if (info) {
        info->address = pc;
        info->size = ins->length;
        info->instruction_id = ins->name_id;
    }
    if (status == XXEMUL_STATUS_ADDRESS_FAULT) {
        fault_pc = (uint32_t)e->fault_address;
        goto address_error;
    }
    fault_pc = next;
    if (later_cpu) {
        if (status != XXEMUL_STATUS_OK) { status = XXEMUL_STATUS_DECODE_ERROR; goto finish; }
        if ((initial_sr & T) || !shared_form(ins)) { status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; goto finish; }
    }
    if ((ins->opcode & 0xf000u) == 0xa000u) trap_vector = 10;
    else if ((ins->opcode & 0xf000u) == 0xf000u) trap_vector = 11;
    else if ((ins->opcode & 0xfff0u) == 0x4e40u) trap_vector = 32u + (ins->opcode & 15u);
#if XXEMUL_ENABLE_ATARIST
    if (e->atari) {
        e->m68k_extra_cycles += 2u * ins->length + (decoded->internal & ~M68K_LEAD);
        e->m68k_lead_cycles = decoded->internal & M68K_LEAD ? 2u : 0u;
        int handled = trap_vector ? xxemul_atari_trap(e, trap_vector, ins->opcode) : 0;
        if (handled) { /* 2: the call waits and is made again */
            if (e->m68k.pc == pc && handled != 2) e->m68k.pc = next;
            status = XXEMUL_STATUS_OK;
            goto completed;
        }
    } else
#endif
    if (trap_vector && e->m68k_trap_hook && e->m68k_trap_hook(e, trap_vector, ins->opcode, e->m68k_trap_context) == XXEMUL_STATUS_OK) {
        if (e->m68k.pc == pc) e->m68k.pc = next;
        status = XXEMUL_STATUS_OK;
        goto completed;
    }
    if (trap_vector == 10 || trap_vector == 11) status = exception(e, trap_vector, ins->opcode, pc);
    else if (status != XXEMUL_STATUS_OK) status = exception(e, 4, ins->opcode, pc);
    else status = execute(e, ins, decoded->operation, &next);
    if (status == XXEMUL_STATUS_ADDRESS_FAULT && !e->m68k_exception_vector) goto address_error;
    if (status == XXEMUL_STATUS_OK && !e->m68k_exception_vector) e->m68k.pc = next;
completed:
    if (status == XXEMUL_STATUS_OK && !e->m68k_exception_vector && (e->m68k.pc & 1u)) {
        fault(e, e->m68k.pc, 8);
        goto address_error;
    }
    /* Trace follows a completed STOP or group-2 instruction trap, but not
     * an illegal instruction, privilege violation or aborted bus access.
     * A TRAP with T set therefore creates two ordinary exception frames. */
    if ((initial_sr & T) && (status == XXEMUL_STATUS_OK || (status == XXEMUL_STATUS_HALTED && ins->opcode == 0x4e72 && !e->m68k_exception_vector)) &&
        (!e->m68k_exception_vector || e->m68k_exception_vector == 5 || e->m68k_exception_vector == 6 || e->m68k_exception_vector == 7 ||
         e->m68k_exception_vector >= 32)) {
        e->halted = 0;
        status = exception(e, 9, ins->opcode, e->m68k.pc);
    }
    goto finish;
address_error:
    /* Without a prefetch queue the fault-frame PC is the decode cursor:
     * after consumed instruction words, or the failing fetch address. */
    status = exception(e, e->m68k_bus_error ? 2 : 3, ins->opcode, fault_pc);
finish:
    if (later_cpu && (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION || status == XXEMUL_STATUS_ADDRESS_FAULT)) e->m68k = before;
    sync_sp(&e->m68k);
    if (info) info->next_address = e->m68k.pc;
    return status;
}

size_t xxemul_m68k_format_current(xxemul *e, char *buffer, size_t capacity)
{
    cache_entry scratch;
    const cache_entry *decoded;
    if (decode(e, &scratch, &decoded) != XXEMUL_STATUS_OK) return 0;
    return cdisasm_m68k_format(&decoded->ins, 0, buffer, capacity);
}
