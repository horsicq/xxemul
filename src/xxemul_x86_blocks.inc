/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Blocks of translated instructions for xxemul_x86_run_fast(): the code of a
 * block is compared once, then its instructions run without a lookup. Status
 * flags are computed only when something reads them. */

/* What the last instruction that set all status flags did. */
enum { XXEMUL_PENDING_NONE = 0, XXEMUL_PENDING_ADD, XXEMUL_PENDING_SUB, XXEMUL_PENDING_LOGIC, XXEMUL_PENDING_INC, XXEMUL_PENDING_DEC, XXEMUL_PENDING_ADC,
       XXEMUL_PENDING_SBB, XXEMUL_PENDING_SHIFT };
typedef struct xxemul_x86_pending_flags {
    /* INC/DEC keep carry in right. Shifts keep AF, CF and OF in left. */
    uint64_t left, right, result;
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
        case XXEMUL_PENDING_SHIFT:
            emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF)) | pending->left;
            xxemul_x86_set_szp_flags(emulator, pending->result, pending->size);
            break;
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
        case XXEMUL_PENDING_SHIFT: return pending->left & XXEMUL_X86_FLAG_CF;
        case XXEMUL_PENDING_ADC: return xxemul_x86_adc_carry(pending);
        case XXEMUL_PENDING_SBB: return xxemul_x86_sbb_carry(pending);
        default: return pending->right;
    }
}

/* A nonzero shift preserves AF and, for counts greater than one, OF. */
static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_pending_shift_flags(const xxemul *emulator, const xxemul_x86_pending_flags *pending,
                                                                   int keep_overflow)
{
    const uint64_t mask = XXEMUL_X86_FLAG_AF | (keep_overflow ? XXEMUL_X86_FLAG_OF : 0u);
    const unsigned kind = pending->kind;
    uint64_t right, difference, flags;

    if (kind == XXEMUL_PENDING_NONE) return emulator->x86.flags & mask;
    if (kind == XXEMUL_PENDING_SHIFT) return pending->left & mask;
    if (kind == XXEMUL_PENDING_LOGIC) return 0u;
    right = kind == XXEMUL_PENDING_INC || kind == XXEMUL_PENDING_DEC ? 1u : pending->right;
    difference = pending->left ^ right;
    flags = (difference ^ pending->result) & XXEMUL_X86_FLAG_AF;
    if (keep_overflow) {
        const uint64_t sign = UINT64_C(1) << (pending->size * 8u - 1u);
        if (kind == XXEMUL_PENDING_ADD || kind == XXEMUL_PENDING_INC || kind == XXEMUL_PENDING_ADC) difference = ~difference;
        flags |= (uint64_t)((difference & (pending->left ^ pending->result) & sign) != 0u) * XXEMUL_X86_FLAG_OF;
    }
    return flags;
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
            case 5u: return xxemul_x86_parity_even((uint8_t)result) ^ not;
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
        } else if (pending->kind == XXEMUL_PENDING_LOGIC || pending->kind == XXEMUL_PENDING_SHIFT) {
            const int overflow = pending->kind == XXEMUL_PENDING_SHIFT && (pending->left & XXEMUL_X86_FLAG_OF) != 0u;
            const int less = (int)(result >> (pending->size * 8u - 1u)) ^ overflow;
            switch (code >> 1u) {
                case 0u: return overflow ^ not;
                case 6u: return less ^ not;
                case 7u: return (less || result == 0u) ^ not;
                default: break;
            }
        }
        xxemul_x86_settle_flags(emulator, pending);
    }
    return xxemul_x86_fast_condition(emulator->x86.flags, code);
}

static inline xxemul_x86_block *xxemul_x86_blocks(const xxemul *emulator)
{
    return emulator->x86_decode_cache == NULL ? NULL : (xxemul_x86_block *)(void *)((uint8_t *)(void *)emulator->x86_decode_cache + XXEMUL_X86_DECODE_ENTRIES_BYTES);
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
    size_t i = 0u;
#if defined(XXEMUL_PACKED128_SSE2)
    for (; i + 56u <= last; i += 64u) {
        const __m128i a = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(const void *)(saved + i)),
                                        _mm_loadu_si128((const __m128i *)(const void *)(code + i)));
        const __m128i b = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(const void *)(saved + i + 16u)),
                                        _mm_loadu_si128((const __m128i *)(const void *)(code + i + 16u)));
        const __m128i c = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(const void *)(saved + i + 32u)),
                                        _mm_loadu_si128((const __m128i *)(const void *)(code + i + 32u)));
        const __m128i d = _mm_xor_si128(_mm_loadu_si128((const __m128i *)(const void *)(saved + i + 48u)),
                                        _mm_loadu_si128((const __m128i *)(const void *)(code + i + 48u)));
        const __m128i bits = _mm_or_si128(_mm_or_si128(a, b), _mm_or_si128(c, d));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(bits, _mm_setzero_si128())) != 0xffff) return 0;
    }
#endif
    for (; i < last; i += 8u) {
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

static XXEMUL_ALWAYS_INLINE int xxemul_x86_block_overlaps(const xxemul_x86_block *block, const uint8_t *code,
                                                       const uint8_t *data, unsigned size)
{
    /* Shift the unsigned interval to include stores that start before the block. */
    return (uintptr_t)data - (uintptr_t)code + size - 1u < (uintptr_t)block->compared + size - 1u;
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
    uint16_t quick = fast->kind;

    if (fast->segment != XXEMUL_X86_DS) return;
    if (fast->kind >= XXEMUL_FAST_XMM_LOAD_ALL && fast->kind <= XXEMUL_FAST_XMM_TEST) {
        xxemul_x86_quicken_xmm(fast);
        return;
    }
    switch (fast->kind) {
        case XXEMUL_FAST_NOP: fast->kind = XXEMUL_FAST_QUICK_NOP; return;
        case XXEMUL_FAST_PUSHF:
            if (fast->stack_size == fast->address_size) fast->kind = XXEMUL_FAST_QUICK_PUSHF;
            return;
        case XXEMUL_FAST_JCC: fast->kind = XXEMUL_FAST_QUICK_JCC; return;
        case XXEMUL_FAST_RET: fast->kind = XXEMUL_FAST_QUICK_RET; return;
        case XXEMUL_FAST_JMP:
            if (constant) fast->kind = XXEMUL_FAST_QUICK_JMP;
            else if (from_register) fast->kind = XXEMUL_FAST_QUICK_JMP_REGISTER;
            return;
        case XXEMUL_FAST_CALL:
            if (constant) fast->kind = XXEMUL_FAST_QUICK_CALL;
            else if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) fast->kind = XXEMUL_FAST_QUICK_CALL_LOAD;
            else if (from_register) fast->kind = XXEMUL_FAST_QUICK_CALL_REGISTER;
            return;
        case XXEMUL_FAST_IMUL:
        case XXEMUL_FAST_IMUL_IMMEDIATE:
            fast->condition = (uint8_t)(fast->kind == XXEMUL_FAST_IMUL_IMMEDIATE);
            fast->stack_size = 0u;
            fast->kind = XXEMUL_FAST_QUICK_IMUL;
            return;
        case XXEMUL_FAST_SHL: case XXEMUL_FAST_SHR: case XXEMUL_FAST_SAR:
            fast->condition = (uint8_t)fast->kind;
            fast->stack_size = 0u;
            fast->kind = XXEMUL_FAST_QUICK_SHIFT;
            return;
        case XXEMUL_FAST_BSWAP: fast->kind = XXEMUL_FAST_QUICK_BSWAP; return;
        case XXEMUL_FAST_BIT_TEST: fast->kind = XXEMUL_FAST_QUICK_BT; return;
        case XXEMUL_FAST_CMOV: fast->kind = XXEMUL_FAST_QUICK_CMOV; return;
        case XXEMUL_FAST_SET:
            fast->kind = fast->memory == XXEMUL_FAST_MEMORY_NONE && fast->destination_shift == 0u ?
                         XXEMUL_FAST_QUICK_SET : XXEMUL_FAST_QUICK_SET_OTHER;
            return;
        case XXEMUL_FAST_PUSH:
            if (from_register && fast->source_shift == 0u) fast->kind = XXEMUL_FAST_QUICK_PUSH;
            else if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE && fast->source_size == fast->address_size)
                fast->kind = XXEMUL_FAST_QUICK_PUSH_LOAD;
            else if (constant) fast->kind = XXEMUL_FAST_QUICK_FLAT_PUSH_CONSTANT;
            return;
        case XXEMUL_FAST_POP: fast->kind = XXEMUL_FAST_QUICK_POP; return;
        case XXEMUL_FAST_TEST:
            if (constant && fast->destination_shift == 8u) {
                fast->immediate &= UINT8_MAX;
                fast->kind = XXEMUL_FAST_QUICK_TEST_HIGH_CONSTANT;
                return;
            }
            break;
        case XXEMUL_FAST_DIV:
            if (from_register && fast->source_size == 4u) fast->kind = XXEMUL_FAST_QUICK_DIV_4;
            return;
        case XXEMUL_FAST_MUL_WIDE:
            if (from_register && fast->source_size == 4u) fast->kind = XXEMUL_FAST_QUICK_MUL_WIDE_4;
            return;
        case XXEMUL_FAST_SHLD: case XXEMUL_FAST_SHRD:
            if (from_register && fast->size == 4u)
                fast->kind = fast->kind == XXEMUL_FAST_SHLD ? XXEMUL_FAST_QUICK_SHLD_4 : XXEMUL_FAST_QUICK_SHRD_4;
            return;
        default: break;
    }
    if (fast->memory != XXEMUL_FAST_MEMORY_DESTINATION && fast->destination == XXEMUL_FAST_NO_REGISTER) return;
    if (fast->kind == XXEMUL_FAST_MOV && fast->memory == XXEMUL_FAST_MEMORY_SOURCE && fast->size < 4u) {
        fast->kind = XXEMUL_FAST_QUICK_PARTIAL_LOAD;
        return;
    }
    if (fast->kind == XXEMUL_FAST_MOVSX && fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        quick = XXEMUL_FAST_QUICK_MOVSX_LOAD;
        if (fast->size == 4u && fast->source_size == 2u) {
            quick = XXEMUL_FAST_QUICK_MOVSX_WORD_4;
            if (fast->base != XXEMUL_FAST_NO_REGISTER && fast->index == XXEMUL_FAST_NO_REGISTER)
                quick = XXEMUL_FAST_QUICK_MOVSX_WORD_BASE_4;
            else if (fast->base != XXEMUL_FAST_NO_REGISTER && fast->scale == 1u)
                quick = XXEMUL_FAST_QUICK_MOVSX_WORD_INDEX_4;
        }
        fast->kind = quick;
        return;
    }
    if (fast->kind == XXEMUL_FAST_XCHG && (!from_register || fast->size < 4u)) {
        fast->kind = XXEMUL_FAST_QUICK_XCHG_OTHER;
        return;
    }
    if ((fast->kind == XXEMUL_FAST_ROL || fast->kind == XXEMUL_FAST_ROR) && (!constant || fast->size < 4u)) {
        fast->condition = (uint8_t)(fast->kind == XXEMUL_FAST_ROR);
        fast->kind = XXEMUL_FAST_QUICK_ROTATE_OTHER;
        return;
    }
    switch (fast->kind) {
        case XXEMUL_FAST_ADD: case XXEMUL_FAST_SUB:
        case XXEMUL_FAST_AND: case XXEMUL_FAST_OR: case XXEMUL_FAST_XOR:
        case XXEMUL_FAST_ADC: case XXEMUL_FAST_SBB:
        case XXEMUL_FAST_INC: case XXEMUL_FAST_DEC:
        case XXEMUL_FAST_CMP: case XXEMUL_FAST_TEST:
            if (fast->size < 4u || fast->memory == XXEMUL_FAST_MEMORY_DESTINATION ||
                (fast->kind == XXEMUL_FAST_OR && constant) || (fast->kind == XXEMUL_FAST_XOR && constant) ||
                (fast->kind == XXEMUL_FAST_ADC && !from_register) || (fast->kind == XXEMUL_FAST_SBB && !from_register && !constant)) {
                fast->condition = (uint8_t)fast->kind;
                if (fast->size == 4u && fast->memory == XXEMUL_FAST_MEMORY_DESTINATION && fast->kind == XXEMUL_FAST_ADD)
                    fast->kind = XXEMUL_FAST_QUICK_RMW_ADD_4;
                else if (fast->size == 4u && fast->memory == XXEMUL_FAST_MEMORY_DESTINATION &&
                         (fast->kind == XXEMUL_FAST_INC || fast->kind == XXEMUL_FAST_DEC))
                    fast->kind = XXEMUL_FAST_QUICK_RMW_INC_DEC_4;
                else if (fast->kind != XXEMUL_FAST_CMP && fast->kind != XXEMUL_FAST_TEST)
                    fast->kind = XXEMUL_FAST_QUICK_INTEGER_ALU;
                if (fast->kind != XXEMUL_FAST_CMP && fast->kind != XXEMUL_FAST_TEST) return;
                if (fast->destination_shift != 0u || fast->source_shift != 0u ||
                    (fast->kind == XXEMUL_FAST_TEST && fast->memory == XXEMUL_FAST_MEMORY_SOURCE)) {
                    fast->kind = XXEMUL_FAST_QUICK_INTEGER_ALU;
                    return;
                }
            }
            break;
        default: break;
    }
    if (fast->kind == XXEMUL_FAST_MOV && fast->size < 4u && fast->memory == XXEMUL_FAST_MEMORY_NONE) {
        fast->kind = from_register ? XXEMUL_FAST_QUICK_PARTIAL_MOVE : XXEMUL_FAST_QUICK_PARTIAL_CONSTANT;
        return;
    }
    if (fast->kind == XXEMUL_FAST_MOV && fast->memory == XXEMUL_FAST_MEMORY_DESTINATION && fast->source_shift != 0u) {
        fast->kind = XXEMUL_FAST_QUICK_STORE_HIGH_BYTE;
        return;
    }
    if (fast->destination_shift != 0u || fast->source_shift != 0u) return;
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        if (fast->kind == XXEMUL_FAST_MOV && fast->source == XXEMUL_FAST_NO_REGISTER) {
            fast->kind = fast->size == 1u ? XXEMUL_FAST_QUICK_STORE_IMMEDIATE_1 : XXEMUL_FAST_QUICK_STORE_IMMEDIATE;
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
            case XXEMUL_FAST_INC: fast->stack_size = 0u; quick = XXEMUL_FAST_QUICK_INC; break;
            case XXEMUL_FAST_DEC: quick = XXEMUL_FAST_QUICK_DEC; break;
            case XXEMUL_FAST_LEA: quick = XXEMUL_FAST_QUICK_LEA; break;
            case XXEMUL_FAST_ADD: quick = from_register ? XXEMUL_FAST_QUICK_ADD : constant ? XXEMUL_FAST_QUICK_ADD_CONSTANT : XXEMUL_FAST_QUICK_ADD_LOAD; break;
            case XXEMUL_FAST_XCHG: if (from_register) quick = XXEMUL_FAST_QUICK_XCHG; break;
            case XXEMUL_FAST_NOT: if (constant) quick = XXEMUL_FAST_QUICK_NOT; break;
            case XXEMUL_FAST_ROL:
            case XXEMUL_FAST_ROR:
                if (constant) {
                    const unsigned bits = fast->size * 8u, count = (unsigned)fast->immediate & (bits - 1u);
                    if (count == 0u) {
                        /* Step only writes a zero-count result for a dword
                         * register in long mode, to clear its high half. */
                        if (fast->size == 4u && fast->address_size == 8u) {
                            fast->source = fast->destination;
                            fast->source_size = fast->size;
                            fast->kind = XXEMUL_FAST_QUICK_MOVE;
                        } else fast->kind = XXEMUL_FAST_QUICK_NOP;
                        return;
                    }
                    /* Both directions use a right rotate. Retain the positions
                     * of the carry and overflow bits for the original direction. */
                    fast->source_shift = (uint8_t)(fast->kind == XXEMUL_FAST_ROL ? 0u : bits - 1u);
                    fast->condition = (uint8_t)(count != 1u ? 255u : fast->kind == XXEMUL_FAST_ROL ? 0u : bits - 2u);
                    fast->immediate = fast->kind == XXEMUL_FAST_ROL ? bits - count : count;
                    quick = XXEMUL_FAST_QUICK_ROTATE;
                }
                break;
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

static int xxemul_x86_adjacent_vectors(const xxemul_x86_fast_operation *fast)
{
    return fast[0].base == fast[1].base && fast[0].index == fast[1].index &&
           fast[0].scale == fast[1].scale && fast[0].displacement + 16u == fast[1].displacement;
}

/* Four adjacent single-precision loads feeding a max reduction. Leave the
 * individual operations available for a short budget or a failed lookup. */
static int xxemul_x86_maxss_chain(const xxemul_x86_fast_operation *operation)
{
    for (unsigned i = 0u; i < 8u; i += 2u) {
        const xxemul_x86_fast_operation *load = operation + i, *maximum = load + 1;
        if (load->kind != XXEMUL_FAST_QUICK_XMM_LOAD_4 || maximum->kind != XXEMUL_FAST_QUICK_XMM_MAXSS ||
            maximum->condition != load->condition || maximum->stack_size == load->condition ||
            load->base != operation->base || load->index != operation->index || load->scale != operation->scale ||
            load->displacement != operation->displacement + i * 2u ||
            (i != 0u && maximum->stack_size != load[-2].condition)) return 0;
    }
    return 1;
}

/* These first forms do not use the general-purpose source register field. */
static inline void xxemul_x86_fuse_x87_pair(xxemul_x86_fast_operation *first, const xxemul_x86_fast_operation *second)
{
    if (second->kind == XXEMUL_FAST_X87_BINARY) {
        if (first->kind == XXEMUL_FAST_X87_LOAD && first->immediate == CDISASM_X86_NAME_FLD && first->source_size == 8u &&
            second->immediate == XXEMUL_X87_MUL && second->source_size == 8u && second->memory == XXEMUL_FAST_MEMORY_SOURCE &&
            second->segment == XXEMUL_X86_DS && second->condition == 0u) first->source = 1u;
        else if (first->kind == XXEMUL_FAST_X87_MOVE && first->immediate == CDISASM_X86_NAME_FLD &&
                 second->immediate == XXEMUL_X87_MUL && second->condition == 0u && !second->destination_shift &&
                 second->memory == XXEMUL_FAST_MEMORY_NONE) first->source = 2u;
        else if ((first->kind == XXEMUL_FAST_X87_MOVE && (first->immediate == CDISASM_X86_NAME_FXCH ||
             (first->immediate == CDISASM_X86_NAME_FLD && second->immediate == XXEMUL_X87_MUL))) ||
            (first->kind == XXEMUL_FAST_X87_LOAD && first->immediate == CDISASM_X86_NAME_FLD &&
             first->source_size == 8u && second->immediate == XXEMUL_X87_MUL) ||
            (first->kind == XXEMUL_FAST_X87_BINARY && first->immediate == XXEMUL_X87_MUL && first->destination_shift &&
             second->immediate == XXEMUL_X87_ADD && second->destination_shift)) first->source = 0u;
    } else if (first->kind == XXEMUL_FAST_X87_GET_STATUS && first->memory == XXEMUL_FAST_MEMORY_NONE) {
        if (second->kind == XXEMUL_FAST_FLAT_SAHF ||
            (second->kind == XXEMUL_FAST_QUICK_TEST_HIGH_CONSTANT && second->destination == XXEMUL_X86_RAX)) first->source = 0u;
    }
}

/* Leave the second operation in place for exact limits, faults and refetches. */
static void xxemul_x86_fuse_pairs(xxemul_x86_fast_operation *operation, unsigned count)
{
    unsigned i;
    for (i = 1u; i < count; ++i) {
        uint16_t kind = operation[i - 1u].kind;
        const uint16_t second = operation[i].kind;
        if (kind >= XXEMUL_FAST_X87_MOVE && kind <= XXEMUL_FAST_X87_SET_CONTROL) {
            xxemul_x86_fuse_x87_pair(&operation[i - 1u], &operation[i]);
            continue;
        }
        if (kind == XXEMUL_FAST_QUICK_XMM_UCOMISS && second == XXEMUL_FAST_QUICK_JCC) kind = XXEMUL_FAST_QUICK_XMM_UCOMISS_JCC;
        else if (kind == XXEMUL_FAST_QUICK_XMM_UCOMISD && second == XXEMUL_FAST_QUICK_JCC) kind = XXEMUL_FAST_QUICK_XMM_UCOMISD_JCC;
        else if (kind == XXEMUL_FAST_QUICK_XMM_LOAD_4 && second == XXEMUL_FAST_QUICK_XMM_MAXSS) {
            if (i + 6u < count && xxemul_x86_maxss_chain(operation + i - 1u)) {
                operation[i - 1u].kind = XXEMUL_FAST_QUICK_XMM_MAXSS_CHAIN;
                i += 6u;
                continue;
            }
            kind = XXEMUL_FAST_QUICK_XMM_LOAD_MAXSS;
        }
        else if (kind == XXEMUL_FAST_QUICK_XMM_PMOVZXBD_MEM && second == XXEMUL_FAST_QUICK_XMM_PADDD) kind = XXEMUL_FAST_QUICK_XMM_ZXBD_PADDD;
        else if ((kind == XXEMUL_FAST_QUICK_XMM_ALIGNED_LOAD || kind == XXEMUL_FAST_QUICK_XMM_LOAD_16) &&
                 second == kind && xxemul_x86_adjacent_vectors(operation + i - 1u)) kind = XXEMUL_FAST_QUICK_XMM_LOAD_PAIR_16;
        else if ((kind == XXEMUL_FAST_QUICK_XMM_ALIGNED_STORE || kind == XXEMUL_FAST_QUICK_XMM_STORE_16) &&
                 second == kind && xxemul_x86_adjacent_vectors(operation + i - 1u)) kind = XXEMUL_FAST_QUICK_XMM_STORE_PAIR_16;
        else if (kind == XXEMUL_FAST_QUICK_XMM_MOVE_16 && second == XXEMUL_FAST_QUICK_XMM_PADDD) kind = XXEMUL_FAST_QUICK_XMM_MOVE_PADDD;
        else if (kind == XXEMUL_FAST_QUICK_XMM_PADDD && second == kind) kind = XXEMUL_FAST_QUICK_XMM_PADDD_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_LOAD_4 && second == kind) kind = XXEMUL_FAST_QUICK_LOAD_PAIR_4;
        else if (kind == XXEMUL_FAST_QUICK_PUSH && second == kind) kind = XXEMUL_FAST_QUICK_PUSH_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_POP && second == kind) kind = XXEMUL_FAST_QUICK_POP_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_POP && second == XXEMUL_FAST_QUICK_RET) kind = XXEMUL_FAST_QUICK_POP_RET;
        else if (kind == XXEMUL_FAST_QUICK_ADD && second == XXEMUL_FAST_QUICK_CMP_CONSTANT) kind = XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT;
        else if (kind == XXEMUL_FAST_QUICK_CMP_LOAD && second == XXEMUL_FAST_QUICK_SET) kind = XXEMUL_FAST_QUICK_CMP_LOAD_SET;
        else if (kind == XXEMUL_FAST_QUICK_MOVE && second == kind) kind = XXEMUL_FAST_QUICK_MOVE_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_MOVE && second == XXEMUL_FAST_QUICK_SUB) kind = XXEMUL_FAST_QUICK_MOVE_SUB;
        else if (kind == XXEMUL_FAST_QUICK_PUSH && second == XXEMUL_FAST_QUICK_MOVE) kind = XXEMUL_FAST_QUICK_PUSH_MOVE;
        else if (kind == XXEMUL_FAST_QUICK_STORE_IMMEDIATE_1 && second == XXEMUL_FAST_QUICK_ADD) kind = XXEMUL_FAST_QUICK_STORE_ADD;
        else if (kind == XXEMUL_FAST_QUICK_INC && second == kind && operation[i - 1u].size == operation[i].size &&
                 operation[i - 1u].destination == operation[i].destination) kind = XXEMUL_FAST_QUICK_INC_PAIR;
        else if (kind == XXEMUL_FAST_QUICK_IMUL && operation[i - 1u].size == 4u && second == XXEMUL_FAST_QUICK_SHIFT &&
                 operation[i].size == 4u && operation[i].condition == XXEMUL_FAST_SAR && operation[i].memory == XXEMUL_FAST_MEMORY_NONE &&
                 operation[i].source == XXEMUL_FAST_NO_REGISTER && (operation[i].immediate & 31u) != 0u &&
                 operation[i - 1u].destination == operation[i].destination) kind = XXEMUL_FAST_QUICK_IMUL_SAR_4;
        else if (kind == XXEMUL_FAST_QUICK_LEA &&
                 (second == XXEMUL_FAST_QUICK_LOAD_4 || second == XXEMUL_FAST_QUICK_LOAD_8 ||
                  second == XXEMUL_FAST_QUICK_STORE_4 || second == XXEMUL_FAST_QUICK_STORE_8) &&
                 (operation[i].base == operation[i - 1u].destination || operation[i].index == operation[i - 1u].destination))
            kind = XXEMUL_FAST_QUICK_LEA_MOV;
        else continue;
        operation[i - 1u].kind = kind;
        /* A store and a run of stack operations check for a stop before
         * each continuation, including where two fusions share an operation. */
        if (kind == XXEMUL_FAST_QUICK_STORE_ADD && i + 1u < count && operation[i + 1u].kind == XXEMUL_FAST_QUICK_CMP_CONSTANT)
            operation[i].kind = XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT;
        if (kind != XXEMUL_FAST_QUICK_PUSH_PAIR && kind != XXEMUL_FAST_QUICK_POP_PAIR) ++i;
    }
}

/* A pending flag write can be skipped if a nonfaulting instruction replaces
 * all its flags before anything reads them. Record the distance so a short
 * run still materializes the flags at its exact stopping point. */
static void xxemul_x86_mark_dead_flags(xxemul_x86_fast_operation *operation, unsigned count)
{
    unsigned i;
    for (i = 0u; i + 1u < count; ++i) {
        xxemul_x86_fast_operation *first = &operation[i];
        unsigned j = i + 1u;
        if (first->memory == XXEMUL_FAST_MEMORY_DESTINATION) continue;
        if (first->kind == XXEMUL_FAST_QUICK_IMUL_SAR_4 || first->kind == XXEMUL_FAST_QUICK_INC_PAIR) ++j;
        else if (first->kind != XXEMUL_FAST_QUICK_IMUL && first->kind != XXEMUL_FAST_QUICK_SHIFT && first->kind != XXEMUL_FAST_QUICK_INC) continue;
        for (; j < count; ++j) {
            const xxemul_x86_fast_operation *next = &operation[j];
            switch (next->kind) {
                case XXEMUL_FAST_QUICK_MOVE: case XXEMUL_FAST_QUICK_CONSTANT:
                case XXEMUL_FAST_QUICK_PARTIAL_MOVE: case XXEMUL_FAST_QUICK_PARTIAL_CONSTANT:
                case XXEMUL_FAST_QUICK_MOVSX: case XXEMUL_FAST_QUICK_NOP:
                    continue;
                case XXEMUL_FAST_QUICK_ADD: case XXEMUL_FAST_QUICK_ADD_CONSTANT: case XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT:
                case XXEMUL_FAST_QUICK_SUB: case XXEMUL_FAST_QUICK_SUB_CONSTANT:
                case XXEMUL_FAST_QUICK_AND: case XXEMUL_FAST_QUICK_AND_CONSTANT:
                case XXEMUL_FAST_QUICK_OR: case XXEMUL_FAST_QUICK_XOR:
                case XXEMUL_FAST_QUICK_CMP: case XXEMUL_FAST_QUICK_CMP_CONSTANT:
                case XXEMUL_FAST_QUICK_TEST: case XXEMUL_FAST_QUICK_TEST_CONSTANT: case XXEMUL_FAST_QUICK_TEST_HIGH_CONSTANT:
                    first->stack_size = (uint8_t)(j - i);
                    break;
                case XXEMUL_FAST_QUICK_INTEGER_ALU:
                    if (next->memory == XXEMUL_FAST_MEMORY_NONE && next->condition != XXEMUL_FAST_ADC && next->condition != XXEMUL_FAST_SBB &&
                        next->condition != XXEMUL_FAST_INC && next->condition != XXEMUL_FAST_DEC)
                        first->stack_size = (uint8_t)(j - i);
                    break;
                default: break;
            }
            break;
        }
    }
}

#if XXEMUL_ENABLE_WINDOWS
enum { XXEMUL_REPEAT_NONE = 0, XXEMUL_REPEAT_MULTIPLY_ACCUMULATE, XXEMUL_REPEAT_STORE_MULTIPLY,
       XXEMUL_REPEAT_CLAMP, XXEMUL_REPEAT_DOUBLE_ACCUMULATE };

#define XXEMUL_CLAMP_BYTES 49u

/* A rounded signed product added to a sample and clipped to two bounds.
 * Both short forward branches rejoin before the store and back edge. */
static int xxemul_x86_match_clamp(const uint8_t *code)
{
    static const uint8_t loop[XXEMUL_CLAMP_BYTES] = {
        0x0f, 0xbf, 0x04, 0x16,     /* movsx eax,word [esi+edx] */
        0x0f, 0xaf, 0x45, 0,        /* imul eax,[ebp+disp8] */
        0x0f, 0xbf, 0x1a,           /* movsx ebx,word [edx] */
        0xd1, 0xe0, 0xc1, 0xf8, 16, 0x40, 0xd1, 0xf8, /* shl; sar; inc; sar */
        0x03, 0xc3, 0x3b, 0xc1, 0x7d, 2,              /* add; cmp; jge */
        0, 0,                                          /* mov eax,ecx */
        0x3d, 0xff, 0x7f, 0, 0, 0x7e, 5,             /* cmp eax,32767; jle */
        0xb8, 0xff, 0x7f, 0, 0,                       /* mov eax,32767 */
        0x66, 0x89, 0x02, 0x42, 0x42,                 /* mov [edx],ax; inc edx twice */
        0xff, 0x4d, 0, 0x75, 0xcf                     /* dec [ebp+disp8]; jne start */
    };
    return memcmp(code, loop, 7u) == 0 && memcmp(code + 8u, loop + 8u, 17u) == 0 &&
           ((code[25] == 0x8bu && code[26] == 0xc1u) || (code[25] == 0x89u && code[26] == 0xc8u)) &&
           memcmp(code + 27u, loop + 27u, 19u) == 0 && memcmp(code + 47u, loop + 47u, 2u) == 0;
}

static int xxemul_x86_uses_register(const xxemul_x86_fast_operation *fast, uint8_t reg)
{
    return fast->base == reg || fast->index == reg;
}

static int xxemul_x86_signed_word_load(const xxemul_x86_fast_operation *fast)
{
    return fast->kind == XXEMUL_FAST_QUICK_MOVSX_WORD_4 || fast->kind == XXEMUL_FAST_QUICK_MOVSX_WORD_BASE_4 ||
           fast->kind == XXEMUL_FAST_QUICK_MOVSX_WORD_INDEX_4;
}

static int xxemul_x86_address_uses(const xxemul_x86_fast_operation *fast, uint32_t registers)
{
    return (fast->base != XXEMUL_FAST_NO_REGISTER && (registers & (UINT32_C(1) << fast->base)) != 0u) ||
           (fast->index != XXEMUL_FAST_NO_REGISTER && (registers & (UINT32_C(1) << fast->index)) != 0u);
}

static int xxemul_x86_match_double_accumulate(const xxemul_x86_fast_operation *op)
{
    uint8_t value, sample, weight, ptr, counter;
    uint32_t products, written;

    if (!xxemul_x86_signed_word_load(&op[0]) || !xxemul_x86_signed_word_load(&op[1]) ||
        op[2].kind != XXEMUL_FAST_QUICK_LOAD_4 || op[2].source_size != 4u || op[3].kind != XXEMUL_FAST_QUICK_IMUL ||
        !xxemul_x86_signed_word_load(&op[4]) || !xxemul_x86_signed_word_load(&op[5]) || op[6].kind != XXEMUL_FAST_QUICK_IMUL ||
        op[7].kind != XXEMUL_FAST_QUICK_RMW_ADD_4 || op[8].kind != XXEMUL_FAST_QUICK_ADD ||
        op[9].kind != XXEMUL_FAST_QUICK_SHIFT || op[9].condition != XXEMUL_FAST_SAR || op[9].memory != XXEMUL_FAST_MEMORY_NONE ||
        op[9].source != XXEMUL_FAST_NO_REGISTER || op[10].kind != XXEMUL_FAST_QUICK_RMW_ADD_4 || op[11].kind != XXEMUL_FAST_QUICK_ADD_CONSTANT ||
        op[12].kind != XXEMUL_FAST_QUICK_DEC || op[13].condition != 5u) return 0;
    value = op[0].destination;
    sample = op[1].destination;
    weight = op[2].destination;
    ptr = op[11].destination;
    counter = op[12].destination;
    products = (UINT32_C(1) << value) | (UINT32_C(1) << sample) | (UINT32_C(1) << weight);
    written = products | (UINT32_C(1) << ptr) | (UINT32_C(1) << counter);
    return value != sample && value != weight && sample != weight && ptr != counter &&
           (products & ((UINT32_C(1) << ptr) | (UINT32_C(1) << counter))) == 0u &&
           op[3].size == 4u && op[3].condition == 0u && op[3].memory == XXEMUL_FAST_MEMORY_NONE && op[3].destination == value && op[3].source == sample &&
           op[4].destination == sample && op[5].destination == weight && op[5].base == weight && op[5].index == XXEMUL_FAST_NO_REGISTER &&
           op[6].size == 4u && op[6].condition == 0u && op[6].memory == XXEMUL_FAST_MEMORY_NONE && op[6].destination == sample && op[6].source == weight &&
           op[7].source == XXEMUL_FAST_NO_REGISTER && op[7].base == op[2].base && op[7].index == op[2].index &&
           op[7].scale == op[2].scale && op[7].displacement == op[2].displacement &&
           op[8].size == 4u && op[8].destination == value && op[8].source == sample && op[9].size == 4u && op[9].destination == value &&
           op[10].source == value && op[11].size == 4u && op[12].size == 4u && !xxemul_x86_uses_register(&op[1], value) &&
           !xxemul_x86_address_uses(&op[2], written) && !xxemul_x86_address_uses(&op[4], products) && !xxemul_x86_address_uses(&op[10], written);
}

/* The writable addresses in the accumulate loop and the two factors in
 * the store/multiply loop must stay fixed for the duration of a run. */
static uint8_t xxemul_x86_repeat_kind(const xxemul_x86_fast_operation *op, unsigned count, uint64_t ip)
{
    const unsigned lead = count == 9u ? 2u : 0u;
    if (op[count - 1u].kind != XXEMUL_FAST_QUICK_JCC || (uint32_t)op[count - 1u].immediate != (uint32_t)ip)
        return XXEMUL_REPEAT_NONE;
    if (count == 14u && xxemul_x86_match_double_accumulate(op)) return XXEMUL_REPEAT_DOUBLE_ACCUMULATE;
    if (count == 8u && xxemul_x86_signed_word_load(&op[0]) && xxemul_x86_signed_word_load(&op[1]) &&
        op[2].kind == XXEMUL_FAST_QUICK_IMUL_SAR_4 && op[2].condition == 0u && op[2].memory == XXEMUL_FAST_MEMORY_NONE &&
        op[4].kind == XXEMUL_FAST_QUICK_RMW_ADD_4 && op[5].kind == XXEMUL_FAST_QUICK_RMW_ADD_4 &&
        op[6].kind == XXEMUL_FAST_QUICK_DEC && op[6].size == 4u && op[7].condition == 5u) {
        const uint8_t first = op[0].destination, second = op[1].destination, counter = op[6].destination;
        if (first != second && first != counter && second != counter && !xxemul_x86_uses_register(&op[1], first) &&
            op[2].destination == first && op[2].source == second &&
            op[4].source == first && op[5].source == XXEMUL_FAST_NO_REGISTER &&
            !xxemul_x86_uses_register(&op[4], first) && !xxemul_x86_uses_register(&op[4], second) && !xxemul_x86_uses_register(&op[4], counter) &&
            !xxemul_x86_uses_register(&op[5], first) && !xxemul_x86_uses_register(&op[5], second) && !xxemul_x86_uses_register(&op[5], counter))
            return XXEMUL_REPEAT_MULTIPLY_ACCUMULATE;
    }
    if (count == 7u + lead) {
        const xxemul_x86_fast_operation *loop = op + lead;
        const uint8_t work = loop[1].destination, ptr = loop[3].destination, limit = loop[5].destination;
        if (loop[0].kind != XXEMUL_FAST_QUICK_STORE_2 || loop[1].kind != XXEMUL_FAST_QUICK_LOAD_4 || loop[1].source_size != 4u ||
            loop[2].kind != XXEMUL_FAST_QUICK_IMUL || loop[2].size != 4u || loop[2].condition != 0u || loop[2].memory != XXEMUL_FAST_MEMORY_SOURCE ||
            loop[3].kind != XXEMUL_FAST_QUICK_INC_PAIR || loop[3].size != 4u || loop[5].kind != XXEMUL_FAST_QUICK_CMP ||
            loop[5].size != 4u || loop[6].condition != 12u) return XXEMUL_REPEAT_NONE;
        if (work != ptr && work != limit && ptr != limit && loop[0].base == ptr && loop[0].index == XXEMUL_FAST_NO_REGISTER &&
            loop[0].source == work && loop[2].destination == work && loop[5].source == work &&
            !xxemul_x86_uses_register(&loop[1], work) && !xxemul_x86_uses_register(&loop[1], ptr) &&
            !xxemul_x86_uses_register(&loop[2], work) && !xxemul_x86_uses_register(&loop[2], ptr) &&
            (lead == 0u || (op[0].kind == XXEMUL_FAST_QUICK_PARTIAL_LOAD && op[0].destination == work && op[0].size == 2u && op[0].source_size == 2u &&
                           op[1].kind == XXEMUL_FAST_QUICK_INC && op[1].destination == limit && op[1].size == 4u &&
                           !xxemul_x86_uses_register(&op[0], work) && !xxemul_x86_uses_register(&op[0], ptr) && !xxemul_x86_uses_register(&op[0], limit) &&
                           !xxemul_x86_uses_register(&loop[1], limit) && !xxemul_x86_uses_register(&loop[2], limit))))
            return XXEMUL_REPEAT_STORE_MULTIPLY;
    }
    return XXEMUL_REPEAT_NONE;
}
#endif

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
    if (fast->kind == XXEMUL_FAST_ADD && fast->memory != XXEMUL_FAST_MEMORY_NONE) {
        fast->kind = fast->memory == XXEMUL_FAST_MEMORY_SOURCE ? XXEMUL_FAST_QUICK_ADD_LOAD : XXEMUL_FAST_QUICK_ADD_TO_MEMORY;
        return;
    }
    if (fast->kind == XXEMUL_FAST_RCL && fast->size == 1u && fast->memory == XXEMUL_FAST_MEMORY_DESTINATION && constant &&
        (fast->immediate & 31u) == 1u) {
        fast->kind = XXEMUL_FAST_QUICK_RCL_BYTE_ONE;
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
        case XXEMUL_FAST_ADC: fast->kind = XXEMUL_FAST_QUICK_ADC; break;
        case XXEMUL_FAST_XCHG: fast->kind = XXEMUL_FAST_QUICK_XCHG; break;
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

static void xxemul_x86_fuse_dos_loop(xxemul_x86_fast_operation *operation, unsigned count, uint64_t ip, uint64_t mask)
{
    xxemul_x86_fast_operation *const branch = operation + count - 1u;
    uint32_t inputs[8] = {0u}, written[8] = {0u};

    if (count < 2u || (branch->immediate & mask) != ip) return;
    if (count == 2u && operation->kind == XXEMUL_FAST_QUICK_NOP && branch->kind == XXEMUL_FAST_QUICK_LOOP) {
        operation->kind = XXEMUL_FAST_QUICK_DELAY;
        return;
    }
    if (count < 3u || branch->kind != XXEMUL_FAST_QUICK_JCC) return;
    switch (branch[-1].kind) {
        case XXEMUL_FAST_QUICK_CMP:
        case XXEMUL_FAST_QUICK_CMP_CONSTANT:
        case XXEMUL_FAST_QUICK_CMP_LOAD:
        case XXEMUL_FAST_QUICK_CMP_MEMORY:
        case XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT:
        case XXEMUL_FAST_QUICK_TEST:
        case XXEMUL_FAST_QUICK_TEST_CONSTANT: break;
        default: return;
    }
    /* Each trip must see the same inputs. Track which bits of each register
     * are read before any instruction in the trip has written them. */
    for (const xxemul_x86_fast_operation *op = operation; op != branch; ++op) {
        const uint32_t address = (uint32_t)xxemul_x86_size_mask[op->address_size];
        if (op != branch - 1) {
            switch (op->kind) {
                case XXEMUL_FAST_QUICK_NOP:
                case XXEMUL_FAST_QUICK_MOVE:
                case XXEMUL_FAST_QUICK_CONSTANT:
                case XXEMUL_FAST_QUICK_LEA:
                case XXEMUL_FAST_QUICK_LOAD_1:
                case XXEMUL_FAST_QUICK_LOAD_2:
                case XXEMUL_FAST_QUICK_LOAD_4:
                case XXEMUL_FAST_QUICK_MOVSX: break;
                default: return;
            }
        }
        if (op->source != XXEMUL_FAST_NO_REGISTER)
            inputs[op->source] |= ((uint32_t)xxemul_x86_size_mask[op->source_size] << op->source_shift) & ~written[op->source];
        if (op->base != XXEMUL_FAST_NO_REGISTER) inputs[op->base] |= address & ~written[op->base];
        if (op->index != XXEMUL_FAST_NO_REGISTER) inputs[op->index] |= address & ~written[op->index];
        if (op->destination != XXEMUL_FAST_NO_REGISTER) {
            const uint32_t bits = (uint32_t)xxemul_x86_size_mask[op->size] << op->destination_shift;
            if (op == branch - 1) inputs[op->destination] |= bits & ~written[op->destination];
            else written[op->destination] |= bits;
        }
    }
    for (unsigned index = 0u; index < 8u; ++index)
        if ((inputs[index] & written[index]) != 0u) return;
    branch->kind = XXEMUL_FAST_QUICK_SPIN_JCC;
}

static int xxemul_x86_dos_word_push(const xxemul_x86_fast_operation *fast)
{
    return fast->stack_size == 2u &&
           (fast->kind == XXEMUL_FAST_QUICK_PUSH_CONSTANT || fast->kind == XXEMUL_FAST_QUICK_PUSH_SEGMENT ||
            (fast->kind == XXEMUL_FAST_QUICK_PUSH && fast->source != XXEMUL_X86_RSP));
}

static void xxemul_x86_fuse_dos_stack(xxemul_x86_fast_operation *operation, unsigned count)
{
    for (unsigned index = 1u; index < count; ++index) {
        xxemul_x86_fast_operation *first = operation + index - 1u;
        const xxemul_x86_fast_operation *second = first + 1;
        if (xxemul_x86_dos_word_push(first) && xxemul_x86_dos_word_push(second)) {
            first->kind = XXEMUL_FAST_QUICK_DOS_PUSH_PAIR;
            ++index;
        } else if (first->kind == XXEMUL_FAST_QUICK_POP && second->kind == XXEMUL_FAST_QUICK_POP &&
                   first->stack_size == 2u && second->stack_size == 2u &&
                   first->destination != XXEMUL_X86_RSP && second->destination != XXEMUL_X86_RSP) {
            first->kind = XXEMUL_FAST_QUICK_DOS_POP_PAIR;
            ++index;
        }
    }
}

/* A byte can select a word from a table, then that word updates a memory
 * accumulator while ADD/ADC advances a two-register position. */
static void xxemul_x86_fuse_dos_accumulator(xxemul_x86_fast_operation *operation, unsigned count)
{
    for (unsigned index = 0u; index + 4u < count; ++index) {
        xxemul_x86_fast_operation *load = &operation[index];
        const xxemul_x86_fast_operation *word = load + 1u, *memory = load + 2u, *add = load + 3u, *adc = load + 4u;
        if (load->kind == XXEMUL_FAST_QUICK_LOAD_1 && load->size == 1u && load->destination_shift == 0u &&
            word->kind == XXEMUL_FAST_QUICK_LOAD_2 && word->size == 2u &&
            memory->kind == XXEMUL_FAST_QUICK_ADD_TO_MEMORY && memory->size == 2u && memory->source_size == 2u &&
            memory->source != XXEMUL_FAST_NO_REGISTER &&
            add->kind == XXEMUL_FAST_QUICK_ADD && add->size == 4u && add->source_size == 4u &&
            adc->kind == XXEMUL_FAST_QUICK_ADC && adc->size == 4u && adc->source_size == 4u &&
            adc->source != XXEMUL_FAST_NO_REGISTER) {
            load->kind = XXEMUL_FAST_QUICK_DOS_LOAD_LOAD_ADD_ADC;
            index += 4u;
        }
    }
}

static void xxemul_x86_fuse_dos_memory_compare(xxemul_x86_fast_operation *operation, unsigned count)
{
    for (unsigned index = 1u; index < count; ++index) {
        xxemul_x86_fast_operation *write = &operation[index - 1u];
        const xxemul_x86_fast_operation *compare = &operation[index];
        if ((write->kind == XXEMUL_FAST_INC || write->kind == XXEMUL_FAST_DEC) &&
            write->memory == XXEMUL_FAST_MEMORY_DESTINATION && compare->kind == XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT &&
            write->size == compare->size && write->address_size == compare->address_size &&
            write->base == compare->base && write->index == compare->index && write->scale == compare->scale &&
            write->segment == compare->segment && write->displacement == compare->displacement)
            write->condition = 1u;
    }
}

/* Collect the instructions from ip on that the decode cache already holds. */
static int xxemul_x86_build_block(const xxemul *emulator, xxemul_x86_block *block, uint64_t fetch_address, uint64_t ip, const uint8_t *code, uint64_t code_high)
{
    const int dos = emulator->dos_mode;
    unsigned count = 0u, length = 0u, start = 0u, compared = 0u;
    int complete = 0, forward_branch = 0;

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
            case XXEMUL_FAST_JCC:
                if (!dos && entry->fast.immediate > ip + length && entry->fast.immediate - at < 128u &&
                    block->operation[count - 1u].kind == XXEMUL_FAST_QUICK_JCC && count < XXEMUL_X86_BLOCK_OPERATIONS) {
                    forward_branch = 1;
                    break;
                }
                complete = 1;
                break;
            case XXEMUL_FAST_CALL:
            case XXEMUL_FAST_RET:
            case XXEMUL_FAST_JMP:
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
    if (!dos) {
        xxemul_x86_fuse_pairs(block->operation, count);
        xxemul_x86_mark_dead_flags(block->operation, count);
    }
    else {
        xxemul_x86_fuse_dos_loop(block->operation, count, ip, xxemul_x86_address_mask(emulator));
        xxemul_x86_fuse_dos_stack(block->operation, count);
        if ((emulator->dos_cr0 & UINT32_C(0x80000001)) == 1u && !emulator->win16 && !emulator->x86_segmented) {
            xxemul_x86_fuse_dos_accumulator(block->operation, count);
            xxemul_x86_fuse_dos_memory_compare(block->operation, count);
        }
    }
    block->ip = ip;
    block->fetch_address = fetch_address;
    block->mode = emulator->mode;
    block->count = (uint8_t)count;
    /* If the fallthrough decode has not been cached, retry when execution
     * reaches that end. A taken branch can keep using the current prefix. */
    block->complete = (uint8_t)(complete ? 1 : forward_branch ? 2 : 0);
    block->length = (uint8_t)length;
    block->start = (uint8_t)start;
    block->compared = (uint8_t)compared;
    block->repeat = 0u;
#if XXEMUL_ENABLE_WINDOWS
    if (!dos && emulator->windows != NULL && emulator->mode == XXEMUL_MODE_X86_32) {
        if (code_high - ip >= XXEMUL_CLAMP_BYTES && xxemul_x86_match_clamp(code)) {
            block->repeat = XXEMUL_REPEAT_CLAMP;
            if (compared < XXEMUL_CLAMP_BYTES) compared = XXEMUL_CLAMP_BYTES;
            block->compared = (uint8_t)compared;
        } else block->repeat = xxemul_x86_repeat_kind(block->operation, count, ip);
    }
#endif
    memset(block->code, 0, 8u); /* the DOS loop compares a short block as one word */
    memcpy(block->code, code, compared);
    return 1;
}
