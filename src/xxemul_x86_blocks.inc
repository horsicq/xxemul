/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Blocks of translated instructions for xxemul_x86_run_fast(): the code of a
 * block is compared once, then its instructions run without a lookup. Status
 * flags are computed only when something reads them. */

/* What the last instruction that set all status flags did. */
enum { XXEMUL_PENDING_NONE = 0, XXEMUL_PENDING_ADD, XXEMUL_PENDING_SUB, XXEMUL_PENDING_LOGIC, XXEMUL_PENDING_INC, XXEMUL_PENDING_DEC, XXEMUL_PENDING_ADC,
       XXEMUL_PENDING_SBB };
typedef struct xxemul_x86_pending_flags {
    uint64_t left, right, result; /* INC and DEC keep the carry flag: it is in right */
    uint8_t kind, size;
} xxemul_x86_pending_flags;

#define XXEMUL_FAST_PENDING(what, a, b, c, bytes) \
    do {                                          \
        pending.left = (a);                       \
        pending.right = (b);                      \
        pending.result = (c);                     \
        pending.size = (bytes);                   \
        pending.kind = (what);                    \
    } while (0)

static const uint64_t xxemul_x86_size_mask[9] = {0u, UINT8_MAX, UINT16_MAX, 0u, UINT32_MAX, 0u, 0u, 0u, UINT64_MAX};

static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_adc_carry(const xxemul_x86_pending_flags *pending)
{
    return pending->result < pending->left ||
           (pending->result == pending->left && pending->right == xxemul_x86_size_mask[pending->size]);
}

static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_sbb_carry(const xxemul_x86_pending_flags *pending)
{
    return pending->left < pending->right || (pending->left == pending->right && pending->result != 0u);
}

/* Write the flags that are still owed. */
static inline void xxemul_x86_settle_flags(xxemul *emulator, xxemul_x86_pending_flags *pending)
{
    switch (pending->kind) {
        case XXEMUL_PENDING_NONE: return;
        case XXEMUL_PENDING_ADD: xxemul_x86_set_add_flags(emulator, pending->left, pending->right, pending->result, pending->size); break;
        case XXEMUL_PENDING_SUB: xxemul_x86_set_sub_flags(emulator, pending->left, pending->right, pending->result, pending->size); break;
        case XXEMUL_PENDING_LOGIC: xxemul_x86_set_logic_flags(emulator, pending->result, pending->size); break;
        case XXEMUL_PENDING_ADC:
        case XXEMUL_PENDING_SBB: {
            const uint64_t sign = UINT64_C(1) << (pending->size * 8u - 1u);
            const uint64_t difference = pending->left ^ pending->right;
            const int subtracting = pending->kind == XXEMUL_PENDING_SBB;
            const uint64_t overflow = ((subtracting ? difference : ~difference) & (pending->left ^ pending->result)) & sign;
            const uint64_t carry = subtracting ? xxemul_x86_sbb_carry(pending) : xxemul_x86_adc_carry(pending);
            emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF)) |
                                  (carry * XXEMUL_X86_FLAG_CF) | ((overflow != 0u) ? XXEMUL_X86_FLAG_OF : 0u) |
                                  ((pending->left ^ pending->right ^ pending->result) & XXEMUL_X86_FLAG_AF);
            xxemul_x86_set_szp_flags(emulator, pending->result, pending->size);
            break;
        }
        default:
            if (pending->kind == XXEMUL_PENDING_INC) xxemul_x86_set_add_flags(emulator, pending->left, 1u, pending->result, pending->size);
            else xxemul_x86_set_sub_flags(emulator, pending->left, 1u, pending->result, pending->size);
            emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | (pending->right != 0u ? XXEMUL_X86_FLAG_CF : 0u);
            break;
    }
    pending->kind = XXEMUL_PENDING_NONE;
}

/* The carry flag alone. */
static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_pending_carry(const xxemul *emulator, const xxemul_x86_pending_flags *pending)
{
    switch (pending->kind) {
        case XXEMUL_PENDING_NONE: return (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u;
        case XXEMUL_PENDING_ADD: return pending->result < (pending->left & xxemul_x86_size_mask[pending->size]);
        case XXEMUL_PENDING_SUB: {
            const uint64_t mask = xxemul_x86_size_mask[pending->size];
            return (pending->left & mask) < (pending->right & mask);
        }
        case XXEMUL_PENDING_LOGIC: return 0u;
        case XXEMUL_PENDING_ADC: return xxemul_x86_adc_carry(pending);
        case XXEMUL_PENDING_SBB: return xxemul_x86_sbb_carry(pending);
        default: return pending->right;
    }
}

/* xxemul_x86_fast_condition(), which mostly needs no flags after a comparison. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_pending_condition(xxemul *emulator, xxemul_x86_pending_flags *pending, uint8_t code)
{
    if (pending->kind != XXEMUL_PENDING_NONE) {
        const uint64_t result = pending->result;
        const int not = code & 1;

        switch (code >> 1u) {
            case 1u: return (int)xxemul_x86_pending_carry(emulator, pending) ^ not;
            case 2u: return (result == 0u) ^ not;
            case 3u: return (result == 0u || xxemul_x86_pending_carry(emulator, pending) != 0u) ^ not;
            case 4u: return (int)(result >> (pending->size * 8u - 1u)) ^ not;
            default: break;
        }
        if (pending->kind == XXEMUL_PENDING_SUB) {
            const unsigned up = 64u - pending->size * 8u;
            const uint64_t sign = UINT64_C(1) << 63u;
            const uint64_t left = (pending->left << up) ^ sign, right = (pending->right << up) ^ sign;
            switch (code >> 1u) {
                case 6u: return (left < right) ^ not;
                case 7u: return (left <= right) ^ not;
                default: break;
            }
        } else if (pending->kind == XXEMUL_PENDING_LOGIC) { /* neither carry nor overflow */
            const int negative = (int)(result >> (pending->size * 8u - 1u));
            switch (code >> 1u) {
                case 0u: return not;
                case 6u: return negative ^ not;
                case 7u: return (negative || result == 0u) ^ not;
                default: break;
            }
        }
        xxemul_x86_settle_flags(emulator, pending);
    }
    return xxemul_x86_fast_condition(emulator->x86.flags, code);
}

static inline xxemul_x86_block *xxemul_x86_blocks(const xxemul *emulator)
{
    return emulator->x86_decode_cache == NULL ? NULL : (xxemul_x86_block *)(void *)(emulator->x86_decode_cache + XXEMUL_X86_DECODE_CACHE_SIZE);
}
static inline size_t xxemul_x86_block_slot(uint64_t ip) { return (size_t)((ip ^ (ip >> 12u)) & (XXEMUL_X86_BLOCKS - 1u)); }

static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_code_difference(const uint8_t *saved, const uint8_t *code)
{
    uint64_t a, b;
    memcpy(&a, saved, 8u);
    memcpy(&b, code, 8u);
    return a ^ b;
}

static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_same_long_block(const uint8_t *saved, const uint8_t *code, size_t last)
{
    size_t i;
    for (i = 0u; i < last; i += 8u) {
        if (xxemul_x86_code_difference(saved + i, code + i) != 0u) return 0;
    }
    return xxemul_x86_code_difference(saved + last, code + last) == 0u;
}

/* Compare short blocks from both ends. The loads can overlap so they never
 * read outside the saved span, even at the end of a guest page. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_same_block(const xxemul_x86_block *block, const uint8_t *code)
{
    const uint8_t *saved = block->code;
    const size_t count = block->compared;
    if (count < 8u) return memcmp(saved, code, count) == 0;
    if (count <= 16u)
        return (xxemul_x86_code_difference(saved, code) | xxemul_x86_code_difference(saved + count - 8u, code + count - 8u)) == 0u;
    if (count <= 32u)
        return (xxemul_x86_code_difference(saved, code) | xxemul_x86_code_difference(saved + 8u, code + 8u) |
                xxemul_x86_code_difference(saved + count - 16u, code + count - 16u) |
                xxemul_x86_code_difference(saved + count - 8u, code + count - 8u)) == 0u;
    return xxemul_x86_same_long_block(saved, code, count - 8u);
}

/* Whether a write of up to 16 bytes to data may change the code of the block. */
static XXEMUL_ALWAYS_INLINE int xxemul_x86_block_holds(const xxemul_x86_block *block, const uint8_t *code, const uint8_t *data)
{
    return (uintptr_t)data - (uintptr_t)code + 15u < (uintptr_t)block->compared + 15u;
}

/* Without a segment base, before it is cut to the width of an address. */
static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_quick_address(const uint64_t *gpr, const xxemul_x86_fast_operation *fast)
{
    uint64_t address = fast->displacement;
    if (fast->base != XXEMUL_FAST_NO_REGISTER) address += gpr[fast->base];
    if (fast->index != XXEMUL_FAST_NO_REGISTER) address += gpr[fast->index] * fast->scale;
    return address;
}

/* The guest address of an instruction of the block. */
static inline uint64_t xxemul_x86_block_address(const xxemul_x86_block *block, const xxemul_x86_fast_operation *fast)
{
    const xxemul_x86_fast_operation *i;
    uint64_t address = block->ip;
    for (i = block->operation; i != fast; ++i) address += i->length;
    return address;
}

/* Give a common form its own case in xxemul_x86_quick.inc. */
static void xxemul_x86_quicken(xxemul_x86_fast_operation *fast)
{
    const int from_register = fast->memory == XXEMUL_FAST_MEMORY_NONE && fast->source != XXEMUL_FAST_NO_REGISTER;
    const int constant = fast->memory == XXEMUL_FAST_MEMORY_NONE && fast->source == XXEMUL_FAST_NO_REGISTER;
    uint8_t quick = fast->kind;

    if (fast->segment != XXEMUL_X86_DS) return;
    switch (fast->kind) {
        case XXEMUL_FAST_NOP: fast->kind = XXEMUL_FAST_QUICK_NOP; return;
        case XXEMUL_FAST_PUSHF:
            if (fast->stack_size == fast->address_size) fast->kind = XXEMUL_FAST_QUICK_PUSHF;
            return;
        case XXEMUL_FAST_JCC: fast->kind = XXEMUL_FAST_QUICK_JCC; return;
        case XXEMUL_FAST_RET: fast->kind = XXEMUL_FAST_QUICK_RET; return;
        case XXEMUL_FAST_JMP: if (constant) fast->kind = XXEMUL_FAST_QUICK_JMP; return;
        case XXEMUL_FAST_CALL:
            if (constant) fast->kind = XXEMUL_FAST_QUICK_CALL;
            else if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) fast->kind = XXEMUL_FAST_QUICK_CALL_LOAD;
            return;
        case XXEMUL_FAST_PUSH: if (from_register && fast->source_shift == 0u) fast->kind = XXEMUL_FAST_QUICK_PUSH; return;
        case XXEMUL_FAST_POP: fast->kind = XXEMUL_FAST_QUICK_POP; return;
        default: break;
    }
    if (fast->memory != XXEMUL_FAST_MEMORY_DESTINATION && fast->destination == XXEMUL_FAST_NO_REGISTER) return;
    if (fast->destination_shift != 0u || fast->source_shift != 0u) return;
    if (fast->kind == XXEMUL_FAST_SET && fast->memory == XXEMUL_FAST_MEMORY_NONE) {
        fast->kind = XXEMUL_FAST_QUICK_SET;
        return;
    }
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        if (fast->kind == XXEMUL_FAST_MOV && fast->size == 1u && fast->source == XXEMUL_FAST_NO_REGISTER) {
            fast->kind = XXEMUL_FAST_QUICK_STORE_IMMEDIATE_1;
            return;
        }
        if (fast->kind == XXEMUL_FAST_CMP || fast->kind == XXEMUL_FAST_TEST) {
            const int compare = fast->kind == XXEMUL_FAST_CMP;
            if (fast->source != XXEMUL_FAST_NO_REGISTER) {
                fast->kind = compare ? XXEMUL_FAST_QUICK_CMP_MEMORY : XXEMUL_FAST_QUICK_TEST_MEMORY;
            } else {
                fast->kind = compare ? XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT : XXEMUL_FAST_QUICK_TEST_MEMORY_CONSTANT;
                fast->immediate &= xxemul_x86_size_mask[fast->size];
            }
            return;
        }
        if (fast->kind != XXEMUL_FAST_MOV || fast->source == XXEMUL_FAST_NO_REGISTER) return;
        if (fast->size == 1u) quick = XXEMUL_FAST_QUICK_STORE_1;
        else if (fast->size == 2u) quick = XXEMUL_FAST_QUICK_STORE_2;
        else if (fast->size == 4u) quick = XXEMUL_FAST_QUICK_STORE_4;
        else if (fast->size == 8u) quick = XXEMUL_FAST_QUICK_STORE_8;
        fast->kind = quick;
        return;
    }
    switch (fast->kind) {
        case XXEMUL_FAST_CMP: quick = from_register ? XXEMUL_FAST_QUICK_CMP : constant ? XXEMUL_FAST_QUICK_CMP_CONSTANT : XXEMUL_FAST_QUICK_CMP_LOAD; break;
        case XXEMUL_FAST_TEST: quick = from_register ? XXEMUL_FAST_QUICK_TEST : constant ? XXEMUL_FAST_QUICK_TEST_CONSTANT : quick; break;
        default: break;
    }
    if (fast->kind == XXEMUL_FAST_MOV && fast->size < 4u) {
        if (from_register) quick = XXEMUL_FAST_QUICK_PARTIAL_MOVE;
        else if (constant) quick = XXEMUL_FAST_QUICK_PARTIAL_CONSTANT;
    }
    if (quick == fast->kind && fast->size >= 4u) { /* the whole register is written */
        switch (fast->kind) {
            case XXEMUL_FAST_MOV:
                if (from_register) quick = XXEMUL_FAST_QUICK_MOVE;
                else if (constant) quick = XXEMUL_FAST_QUICK_CONSTANT;
                else if (fast->source_size == 1u) quick = XXEMUL_FAST_QUICK_LOAD_1;
                else if (fast->source_size == 2u) quick = XXEMUL_FAST_QUICK_LOAD_2;
                else if (fast->source_size == 4u) quick = XXEMUL_FAST_QUICK_LOAD_4;
                else quick = XXEMUL_FAST_QUICK_LOAD_8;
                break;
            case XXEMUL_FAST_MOVSX: quick = from_register ? XXEMUL_FAST_QUICK_MOVSX : XXEMUL_FAST_QUICK_MOVSX_LOAD; break;
            case XXEMUL_FAST_SHL: if (constant) quick = XXEMUL_FAST_QUICK_SHL_CONSTANT; break;
            case XXEMUL_FAST_SHR: if (constant) quick = XXEMUL_FAST_QUICK_SHR_CONSTANT; break;
            case XXEMUL_FAST_SAR: if (constant) quick = XXEMUL_FAST_QUICK_SAR_CONSTANT; break;
            case XXEMUL_FAST_IMUL: if (from_register && fast->size == 4u) quick = XXEMUL_FAST_QUICK_IMUL_4; break;
            case XXEMUL_FAST_IMUL_IMMEDIATE: if (from_register && fast->size == 4u) quick = XXEMUL_FAST_QUICK_IMUL_IMMEDIATE_4; break;
            case XXEMUL_FAST_INC: quick = XXEMUL_FAST_QUICK_INC; break;
            case XXEMUL_FAST_DEC: quick = XXEMUL_FAST_QUICK_DEC; break;
            case XXEMUL_FAST_LEA: quick = XXEMUL_FAST_QUICK_LEA; break;
            case XXEMUL_FAST_ADD: quick = from_register ? XXEMUL_FAST_QUICK_ADD : constant ? XXEMUL_FAST_QUICK_ADD_CONSTANT : XXEMUL_FAST_QUICK_ADD_LOAD; break;
            case XXEMUL_FAST_ADC: if (from_register) quick = XXEMUL_FAST_QUICK_ADC; break;
            case XXEMUL_FAST_SBB: quick = from_register ? XXEMUL_FAST_QUICK_SBB : constant ? XXEMUL_FAST_QUICK_SBB_CONSTANT : quick; break;
            case XXEMUL_FAST_SUB: quick = from_register ? XXEMUL_FAST_QUICK_SUB : constant ? XXEMUL_FAST_QUICK_SUB_CONSTANT : XXEMUL_FAST_QUICK_SUB_LOAD; break;
            case XXEMUL_FAST_AND: quick = from_register ? XXEMUL_FAST_QUICK_AND : constant ? XXEMUL_FAST_QUICK_AND_CONSTANT : XXEMUL_FAST_QUICK_AND_LOAD; break;
            case XXEMUL_FAST_OR: quick = from_register ? XXEMUL_FAST_QUICK_OR : constant ? quick : XXEMUL_FAST_QUICK_OR_LOAD; break;
            case XXEMUL_FAST_XOR: quick = from_register ? XXEMUL_FAST_QUICK_XOR : constant ? quick : XXEMUL_FAST_QUICK_XOR_LOAD; break;
            default: break;
        }
    }
    if (quick != fast->kind && constant) fast->immediate &= xxemul_x86_size_mask[fast->size];
    fast->kind = quick;
}

/* Leave the second operation in place for exact limits, faults and refetches. */
static void xxemul_x86_fuse_pairs(xxemul_x86_fast_operation *operation, unsigned count)
{
    unsigned i;
    for (i = 1u; i < count; ++i) {
        uint8_t kind = operation[i - 1u].kind;
        const uint8_t second = operation[i].kind;
        if (kind == XXEMUL_FAST_QUICK_LOAD_4 && second == kind) kind = XXEMUL_FAST_QUICK_LOAD_PAIR_4;
        else if (kind == XXEMUL_FAST_QUICK_PUSH && second == kind) kind = XXEMUL_FAST_QUICK_PUSH_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_POP && second == kind) kind = XXEMUL_FAST_QUICK_POP_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_POP && second == XXEMUL_FAST_QUICK_RET) kind = XXEMUL_FAST_QUICK_POP_RET;
        else if (kind == XXEMUL_FAST_QUICK_ADD && second == XXEMUL_FAST_QUICK_CMP_CONSTANT) kind = XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT;
        else if (kind == XXEMUL_FAST_QUICK_CMP_LOAD && second == XXEMUL_FAST_QUICK_SET) kind = XXEMUL_FAST_QUICK_CMP_LOAD_SET;
        else if (kind == XXEMUL_FAST_QUICK_MOVE && second == kind) kind = XXEMUL_FAST_QUICK_MOVE_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_MOVE && second == XXEMUL_FAST_QUICK_SUB) kind = XXEMUL_FAST_QUICK_MOVE_SUB;
        else if (kind == XXEMUL_FAST_QUICK_PUSH && second == XXEMUL_FAST_QUICK_MOVE) kind = XXEMUL_FAST_QUICK_PUSH_MOVE;
        else if (kind == XXEMUL_FAST_QUICK_STORE_IMMEDIATE_1 && second == XXEMUL_FAST_QUICK_ADD) kind = XXEMUL_FAST_QUICK_STORE_ADD;
        else continue;
        operation[i - 1u].kind = kind;
        /* A store and a run of stack operations check for a stop before
         * each continuation, including where two fusions share an operation. */
        if (kind == XXEMUL_FAST_QUICK_STORE_ADD && i + 1u < count && operation[i + 1u].kind == XXEMUL_FAST_QUICK_CMP_CONSTANT)
            operation[i].kind = XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT;
        if (kind != XXEMUL_FAST_QUICK_PUSH_PAIR && kind != XXEMUL_FAST_QUICK_POP_PAIR) ++i;
    }
}

/* A DOS block can skip general operand decoding for these common forms. */
static void xxemul_x86_quicken_dos(xxemul_x86_fast_operation *fast)
{
    const int constant = fast->source == XXEMUL_FAST_NO_REGISTER;
    if (fast->kind == XXEMUL_FAST_MOV && fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        if (fast->source_size == 1u) fast->kind = XXEMUL_FAST_QUICK_LOAD_1;
        else if (fast->source_size == 2u) fast->kind = XXEMUL_FAST_QUICK_LOAD_2;
        else if (fast->source_size == 4u) fast->kind = XXEMUL_FAST_QUICK_LOAD_4;
        return;
    }
    if (fast->kind == XXEMUL_FAST_MOV && fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        if (constant) fast->kind = XXEMUL_FAST_QUICK_STORE_CONSTANT;
        else if (fast->size == 1u) fast->kind = XXEMUL_FAST_QUICK_STORE_1;
        else if (fast->size == 2u) fast->kind = XXEMUL_FAST_QUICK_STORE_2;
        else if (fast->size == 4u) fast->kind = XXEMUL_FAST_QUICK_STORE_4;
        return;
    }
    if (fast->kind == XXEMUL_FAST_CMP || fast->kind == XXEMUL_FAST_TEST) {
        fast->condition = (uint8_t)(fast->kind == XXEMUL_FAST_TEST);
        if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
            fast->kind = XXEMUL_FAST_QUICK_CMP_LOAD;
            return;
        }
        if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
            fast->kind = constant ? XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT : XXEMUL_FAST_QUICK_CMP_MEMORY;
            return;
        }
    }
    if (fast->kind == XXEMUL_FAST_PUSH && fast->memory == XXEMUL_FAST_SEGMENT_SOURCE) {
        fast->kind = XXEMUL_FAST_QUICK_PUSH_SEGMENT;
        return;
    }
    if (fast->memory != XXEMUL_FAST_MEMORY_NONE) return;
    switch (fast->kind) {
        case XXEMUL_FAST_NOP: fast->kind = XXEMUL_FAST_QUICK_NOP; break;
        case XXEMUL_FAST_MOV: fast->kind = constant ? XXEMUL_FAST_QUICK_CONSTANT : XXEMUL_FAST_QUICK_MOVE; break;
        case XXEMUL_FAST_MOVSX: fast->kind = XXEMUL_FAST_QUICK_MOVSX; break;
        case XXEMUL_FAST_LEA: fast->kind = XXEMUL_FAST_QUICK_LEA; break;
        case XXEMUL_FAST_INC: fast->kind = XXEMUL_FAST_QUICK_INC; break;
        case XXEMUL_FAST_DEC: fast->kind = XXEMUL_FAST_QUICK_DEC; break;
        case XXEMUL_FAST_ADD: fast->kind = constant ? XXEMUL_FAST_QUICK_ADD_CONSTANT : XXEMUL_FAST_QUICK_ADD; break;
        case XXEMUL_FAST_SUB: fast->kind = constant ? XXEMUL_FAST_QUICK_SUB_CONSTANT : XXEMUL_FAST_QUICK_SUB; break;
        case XXEMUL_FAST_AND: fast->kind = constant ? XXEMUL_FAST_QUICK_AND_CONSTANT : XXEMUL_FAST_QUICK_AND; break;
        case XXEMUL_FAST_OR: fast->kind = constant ? XXEMUL_FAST_QUICK_OR_CONSTANT : XXEMUL_FAST_QUICK_OR; break;
        case XXEMUL_FAST_XOR: fast->kind = constant ? XXEMUL_FAST_QUICK_XOR_CONSTANT : XXEMUL_FAST_QUICK_XOR; break;
        case XXEMUL_FAST_TEST: fast->kind = constant ? XXEMUL_FAST_QUICK_TEST_CONSTANT : XXEMUL_FAST_QUICK_TEST; break;
        case XXEMUL_FAST_CMP: fast->kind = constant ? XXEMUL_FAST_QUICK_CMP_CONSTANT : XXEMUL_FAST_QUICK_CMP; break;
        case XXEMUL_FAST_PUSH: fast->kind = constant ? XXEMUL_FAST_QUICK_PUSH_CONSTANT : XXEMUL_FAST_QUICK_PUSH; break;
        case XXEMUL_FAST_POP: fast->kind = XXEMUL_FAST_QUICK_POP; break;
        case XXEMUL_FAST_CALL: if (constant) fast->kind = XXEMUL_FAST_QUICK_CALL; break;
        case XXEMUL_FAST_RET: fast->kind = XXEMUL_FAST_QUICK_RET; break;
        case XXEMUL_FAST_JMP: if (constant) fast->kind = XXEMUL_FAST_QUICK_JMP; break;
        case XXEMUL_FAST_JCC: fast->kind = XXEMUL_FAST_QUICK_JCC; break;
        case XXEMUL_FAST_LOOP: fast->kind = XXEMUL_FAST_QUICK_LOOP; break;
        case XXEMUL_FAST_JCXZ: fast->kind = XXEMUL_FAST_QUICK_JCXZ; break;
        default: break;
    }
}

/* Collect the instructions from ip on that the decode cache already holds. */
static int xxemul_x86_build_block(const xxemul *emulator, xxemul_x86_block *block, uint64_t fetch_address, uint64_t ip, const uint8_t *code, uint64_t code_high)
{
    const int dos = emulator->dos_mode;
    unsigned count = 0u, length = 0u, start = 0u, compared = 0u;
    int complete = 0;

    while (!complete) {
        const uint64_t at = ip + length;
        const xxemul_x86_decode_cache_entry *entry;
        if (at >= code_high) break;
        entry = xxemul_x86_cached(emulator, fetch_address + length, at);
        if (!entry->valid || entry->ip != at || entry->fetch_address != fetch_address + length || entry->mode != emulator->mode || entry->available != 15u) break;
        if (dos ? !xxemul_x86_same_instruction(entry, code + length) : at + entry->fast.length > code_high || !xxemul_x86_same_code(entry->code, code + length, 15u)) break;
        if (entry->fast.kind == XXEMUL_FAST_NONE) {
            complete = 1;
            break;
        }
        block->operation[count] = entry->fast;
        if (!dos) xxemul_x86_quicken(&block->operation[count]);
        else xxemul_x86_quicken_dos(&block->operation[count]);
        start = length;
        length += entry->fast.length;
        if (start + entry->compared > compared) compared = start + entry->compared;
        ++count;
        switch (entry->fast.kind) {
            case XXEMUL_FAST_CALL:
            case XXEMUL_FAST_RET:
            case XXEMUL_FAST_JMP:
            case XXEMUL_FAST_JCC:
            case XXEMUL_FAST_LOOP:
            case XXEMUL_FAST_JCXZ:
            case XXEMUL_FAST_CALL_FAR:
            case XXEMUL_FAST_JMP_FAR:
            case XXEMUL_FAST_RET_FAR:
            case XXEMUL_FAST_INT:
            case XXEMUL_FAST_IRET:
            case XXEMUL_FAST_POPF:
            case XXEMUL_FAST_REP_STOS:
            case XXEMUL_FAST_REP_MOVS:
            case XXEMUL_FAST_REP_CMPS:
            case XXEMUL_FAST_REP_SCAS:
            case XXEMUL_FAST_OUT: complete = 1; break;
            default: complete = count == XXEMUL_X86_BLOCK_OPERATIONS; break;
        }
    }
    block->count = 0u;
    block->complete = 0u;
    if (count == 0u) return 0;
    if (!dos) xxemul_x86_fuse_pairs(block->operation, count);
    block->ip = ip;
    block->fetch_address = fetch_address;
    block->mode = emulator->mode;
    block->count = (uint8_t)count;
    block->complete = (uint8_t)complete;
    block->length = (uint8_t)length;
    block->start = (uint8_t)start;
    block->compared = (uint8_t)compared;
    memcpy(block->code, code, compared);
    return 1;
}
