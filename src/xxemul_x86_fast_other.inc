/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Operand preparation and the less common cases of the flat loop. Keep this
 * out of the quick dispatch so the latter has fewer live values. */

static XXEMUL_ALWAYS_INLINE int XXEMUL_FLAT_OTHER(xxemul *emulator, XXEMUL_FLAT_VIEW *view, const xxemul_x86_fast_operation *fast,
                                xxemul_x86_pending_flags *deferred, uint64_t address_mask, uint8_t width, uint64_t *next, uint8_t **written)
{
    uint64_t *const gpr = emulator->x86.gpr;
    const uint8_t size = fast->size;
    uint64_t left = 0u, right, result, address = 0u;
    uint8_t *data = NULL;
#define pending (*deferred)
    if (fast->base != XXEMUL_FAST_NO_REGISTER) address = gpr[fast->base] & address_mask;
    if (fast->index != XXEMUL_FAST_NO_REGISTER) address += (gpr[fast->index] & address_mask) * fast->scale;
    address = (address + fast->displacement) & address_mask;
    if (fast->segment != XXEMUL_X86_DS) address = xxemul_x86_fast_segment_address(emulator, fast, address);

    right = fast->immediate;
    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        data = XXEMUL_FLAT_OTHER_DATA(emulator, view, address, fast->source_size, 0x66u);
        if (data == NULL) goto stopped;
        if (fast->source_size <= 8u) right = xxemul_x86_fast_load(data, fast->source_size);
    } else if (fast->source != XXEMUL_FAST_NO_REGISTER) {
        right = (gpr[fast->source] >> fast->source_shift) & xxemul_mask_for_size(fast->source_size);
    }
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        const int read_only = fast->kind == XXEMUL_FAST_CMP || fast->kind == XXEMUL_FAST_TEST || fast->kind == XXEMUL_FAST_BIT_TEST;
        if (fast->kind >= XXEMUL_FAST_BIT_TEST && fast->kind <= XXEMUL_FAST_BIT_COMPLEMENT && fast->source != XXEMUL_FAST_NO_REGISTER) {
            const uint64_t byte_offset = (right >> 3u) & ~(uint64_t)(size - 1u);
            const uint64_t sign = UINT64_C(1) << (fast->source_size * 8u - 4u);
            /* Round down to the containing operand and sign-extend the byte
             * displacement. Step adds this after applying the FS/GS base. */
            address = (address + (byte_offset ^ sign) - sign) & address_mask;
        }
        data = XXEMUL_FLAT_OTHER_DATA(emulator, view, address, size, read_only ? 0x66u : 0x44u);
        if (data == NULL) goto stopped;
        if (!read_only) *written = data;
        if (size <= 8u) left = xxemul_x86_fast_load(data, size);
    } else if (fast->destination != XXEMUL_FAST_NO_REGISTER) {
        left = (gpr[fast->destination] >> fast->destination_shift) & xxemul_mask_for_size(size);
    }

    switch (fast->kind) {
#define XXEMUL_FAST_ADD_FLAGS(left, right, result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size)
#define XXEMUL_FAST_SUB_FLAGS(left, right, result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size)
#define XXEMUL_FAST_LOGIC_FLAGS(result, size) XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size)
#define XXEMUL_FAST_FLAGS_NOW() xxemul_x86_settle_flags(emulator, &pending)
#define XXEMUL_FAST_CONDITION(code) xxemul_x86_pending_condition(emulator, &pending, code)
#include "xxemul_x86_fast_alu.inc"
        case XXEMUL_FAST_LODS:
        case XXEMUL_FAST_STOS:
        case XXEMUL_FAST_MOVS: {
            const uint64_t advance = (emulator->x86.flags & XXEMUL_X86_FLAG_DF) != 0u ? UINT64_C(0) - size : (uint64_t)size;
            uint8_t *target = NULL;
            result = gpr[XXEMUL_X86_RAX];
            if (fast->kind != XXEMUL_FAST_STOS) {
                data = XXEMUL_FLAT_OTHER_DATA(emulator, view, gpr[XXEMUL_X86_RSI] & address_mask, size, 0x66u);
                if (data == NULL) goto stopped;
            }
            if (fast->kind != XXEMUL_FAST_LODS) {
                target = XXEMUL_FLAT_OTHER_DATA(emulator, view, gpr[XXEMUL_X86_RDI] & address_mask, size, 0x44u);
                if (target == NULL) goto stopped;
                *written = target;
            }
            if (data != NULL) {
                result = xxemul_x86_fast_load(data, size);
                gpr[XXEMUL_X86_RSI] = (gpr[XXEMUL_X86_RSI] + advance) & address_mask;
            }
            if (target != NULL) {
                xxemul_x86_fast_store(target, result, size);
                gpr[XXEMUL_X86_RDI] = (gpr[XXEMUL_X86_RDI] + advance) & address_mask;
            } else {
                xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], result, size, 0u, address_mask);
            }
            goto finished;
        }
        case XXEMUL_FAST_LEAVE:
            address = gpr[XXEMUL_X86_RBP] & address_mask;
            data = XXEMUL_FLAT_OTHER_DATA(emulator, view, address, width, 0x66u);
            if (data == NULL) goto stopped;
            gpr[XXEMUL_X86_RBP] = xxemul_x86_fast_load(data, width);
            gpr[XXEMUL_X86_RSP] = (address + width) & address_mask;
            goto finished;
        case XXEMUL_FAST_LOOP:
            gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] - 1u) & address_mask;
            if (gpr[XXEMUL_X86_RCX] != 0u) *next = right & address_mask;
            goto finished;
        case XXEMUL_FAST_JCXZ:
            if ((gpr[XXEMUL_X86_RCX] & address_mask) == 0u) *next = right & address_mask;
            goto finished;
        case XXEMUL_FAST_CALL:
        case XXEMUL_FAST_PUSHF:
        case XXEMUL_FAST_PUSH: {
            const uint8_t bytes = fast->kind == XXEMUL_FAST_PUSHF ? fast->stack_size : width;
            address = (gpr[XXEMUL_X86_RSP] - bytes) & address_mask;
            data = XXEMUL_FLAT_OTHER_DATA(emulator, view, address, bytes, 0x44u);
            if (data == NULL) goto stopped;
            *written = data;
            if (fast->kind == XXEMUL_FAST_PUSHF) XXEMUL_FAST_FLAGS_NOW();
            xxemul_x86_fast_store(data, fast->kind == XXEMUL_FAST_CALL ? *next : fast->kind == XXEMUL_FAST_PUSHF ? emulator->x86.flags : right, bytes);
            gpr[XXEMUL_X86_RSP] = address;
            if (fast->kind == XXEMUL_FAST_CALL) *next = right & address_mask;
            goto finished;
        }
        case XXEMUL_FAST_POP:
        case XXEMUL_FAST_RET:
            address = gpr[XXEMUL_X86_RSP] & address_mask;
            data = XXEMUL_FLAT_OTHER_DATA(emulator, view, address, width, 0x66u);
            if (data == NULL) goto stopped;
            result = xxemul_x86_fast_load(data, width);
            gpr[XXEMUL_X86_RSP] = (address + width + (fast->kind == XXEMUL_FAST_RET ? right : 0u)) & address_mask;
            if (fast->kind == XXEMUL_FAST_POP) gpr[fast->destination] = result;
            else *next = result;
            goto finished;
        case XXEMUL_FAST_JMP: *next = right & address_mask; goto finished;
        case XXEMUL_FAST_JCC:
            if (XXEMUL_FAST_CONDITION(fast->condition)) *next = right & address_mask;
            goto finished;
        case XXEMUL_FAST_BIT_TEST:
        case XXEMUL_FAST_BIT_SET:
        case XXEMUL_FAST_BIT_RESET:
        case XXEMUL_FAST_BIT_COMPLEMENT: {
            const uint64_t bit = UINT64_C(1) << (right & (size * 8u - 1u));
            XXEMUL_FAST_FLAGS_NOW();
            emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | ((left & bit) != 0u ? XXEMUL_X86_FLAG_CF : 0u);
            if (fast->kind == XXEMUL_FAST_BIT_TEST) goto finished;
            result = fast->kind == XXEMUL_FAST_BIT_SET ? left | bit : fast->kind == XXEMUL_FAST_BIT_RESET ? left & ~bit : left ^ bit;
            break;
        }
        case XXEMUL_FAST_SHLD:
        case XXEMUL_FAST_SHRD: {
            const unsigned bits = size * 8u;
            unsigned count = (unsigned)(fast->condition ? gpr[XXEMUL_X86_RCX] : fast->immediate) & (size == 8u ? 63u : 31u);
            const int is_left = fast->kind == XXEMUL_FAST_SHLD;
            const int single = count == 1u;
            uint64_t carry, overflow;
            if (count == 0u) {
                if (width == 8u && size == 4u && data == NULL) gpr[fast->destination] = left;
                goto finished;
            }
            if (count > bits) {
                /* The same 16-bit source rotation as in step. */
                count -= bits;
                left = right;
            }
            if (is_left) {
                result = count == bits ? right : (left << count) | (right >> (bits - count));
                carry = (left >> (bits - count)) & 1u;
            } else {
                result = count == bits ? right : (left >> count) | (right << (bits - count));
                carry = (left >> (count - 1u)) & 1u;
            }
            overflow = single ? ((left ^ result) >> (bits - 1u)) & 1u : 0u;
            XXEMUL_FAST_FLAGS_NOW();
            emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF)) |
                                  (carry * XXEMUL_X86_FLAG_CF) | (overflow * XXEMUL_X86_FLAG_OF);
            xxemul_x86_set_szp_flags(emulator, result, size);
            break;
        }
        case XXEMUL_FAST_XADD:
            result = (left + right) & xxemul_mask_for_size(size);
            XXEMUL_FAST_ADD_FLAGS(left, right, result, size);
            xxemul_x86_fast_set_register(&gpr[fast->source], left, size, fast->source_shift, address_mask);
            break;
        case XXEMUL_FAST_CMPXCHG: {
            const uint64_t accumulator = gpr[XXEMUL_X86_RAX] & xxemul_mask_for_size(size);
            XXEMUL_FAST_SUB_FLAGS(accumulator, left, (accumulator - left) & xxemul_mask_for_size(size), size);
            if (accumulator != left) {
                xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], left, size, 0u, address_mask);
                goto finished;
            }
            result = right;
            break;
        }
        case XXEMUL_FAST_CMPXCHG8B: {
            const uint64_t compare = ((uint64_t)(uint32_t)gpr[XXEMUL_X86_RDX] << 32u) | (uint32_t)gpr[XXEMUL_X86_RAX];
            XXEMUL_FAST_FLAGS_NOW();
            if (left == compare) {
                result = ((uint64_t)(uint32_t)gpr[XXEMUL_X86_RCX] << 32u) | (uint32_t)gpr[XXEMUL_X86_RBX];
                emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
                break;
            }
            gpr[XXEMUL_X86_RAX] = (uint32_t)left;
            gpr[XXEMUL_X86_RDX] = left >> 32u;
            emulator->x86.flags &= ~XXEMUL_X86_FLAG_ZF;
            goto finished;
        }
        case XXEMUL_FAST_BIT_FORWARD:
        case XXEMUL_FAST_BIT_REVERSE:
            XXEMUL_FAST_FLAGS_NOW();
            if (right == 0u) {
                emulator->x86.flags |= XXEMUL_X86_FLAG_ZF;
                goto finished;
            }
            emulator->x86.flags &= ~XXEMUL_X86_FLAG_ZF;
            result = fast->kind == XXEMUL_FAST_BIT_FORWARD ? xxemul_x86_fast_lowest_bit(right) : xxemul_x86_fast_highest_bit(right);
            break;
        case XXEMUL_FAST_TRAILING_ZEROS:
        case XXEMUL_FAST_LEADING_ZEROS:
            pending.kind = XXEMUL_PENDING_NONE; /* all status flags are replaced */
            result = right == 0u ? size * 8u : fast->kind == XXEMUL_FAST_TRAILING_ZEROS ? xxemul_x86_fast_lowest_bit(right) : size * 8u - 1u - xxemul_x86_fast_highest_bit(right);
            emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FAST_STATUS) | (right == 0u ? XXEMUL_X86_FLAG_CF : 0u) | (result == 0u ? XXEMUL_X86_FLAG_ZF : 0u);
            break;
        case XXEMUL_FAST_ONES:
            pending.kind = XXEMUL_PENDING_NONE;
            emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FAST_STATUS) | (right == 0u ? XXEMUL_X86_FLAG_ZF : 0u);
            right -= right >> 1u & UINT64_C(0x5555555555555555);
            right = (right & UINT64_C(0x3333333333333333)) + (right >> 2u & UINT64_C(0x3333333333333333));
            result = ((right + (right >> 4u)) & UINT64_C(0x0f0f0f0f0f0f0f0f)) * UINT64_C(0x0101010101010101) >> 56u;
            break;
        case XXEMUL_FAST_X87:
            if (!xxemul_x86_fast_execute_x87(emulator, fast, data, right)) goto stopped;
            goto finished;
        case XXEMUL_FAST_X87_FLAGS:
            if (!xxemul_x86_fast_compare_x87(emulator, fast)) goto stopped;
            pending.kind = XXEMUL_PENDING_NONE; /* FCOMI replaces all deferred status flags. */
            goto finished;
        case XXEMUL_FAST_X87_GET_STATUS: result = xxemul_x87_status_word(emulator); break;
        case XXEMUL_FAST_X87_GET_CONTROL: result = emulator->x87_control; break;
        case XXEMUL_FAST_X87_SET_CONTROL: emulator->x87_control = (uint16_t)right; goto finished;
        case XXEMUL_FAST_MMX_MOVE:
        case XXEMUL_FAST_MMX_LOAD:
        case XXEMUL_FAST_MMX_STORE:
        case XXEMUL_FAST_MMX_SIGNS:
        case XXEMUL_FAST_MMX_PACKED:
        case XXEMUL_FAST_MMX_SHIFT:
        case XXEMUL_FAST_MMX_SHUFFLE_WORDS:
        case XXEMUL_FAST_MMX_SHUFFLE_BYTES:
        case XXEMUL_FAST_MMX_ALIGN_RIGHT:
        case XXEMUL_FAST_EMMS:
            if (!xxemul_mmx_available(emulator)) goto stopped;
            if (!xxemul_x86_fast_execute_mmx(emulator, fast, data, right, &result)) goto finished;
            break;
        default:
            if (fast->kind < XXEMUL_FAST_XMM_LOAD_ALL) goto stopped;
            if (data != NULL && (address & 15u) != 0u && xxemul_x86_fast_xmm_needs_alignment(fast)) goto stopped;
            if (fast->kind == XXEMUL_FAST_XMM_FLAGS_SINGLE || fast->kind == XXEMUL_FAST_XMM_FLAGS_DOUBLE) pending.kind = XXEMUL_PENDING_NONE;
            if (!xxemul_x86_fast_execute_xmm(emulator, fast, data, right, &result)) goto finished;
            break;
    }
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) xxemul_x86_fast_store(data, result, size);
    else xxemul_x86_fast_set_register(&gpr[fast->destination], result, size, fast->destination_shift, address_mask);
finished:
    return 1;
stopped:
    return 0;
#undef XXEMUL_FAST_ADD_FLAGS
#undef XXEMUL_FAST_SUB_FLAGS
#undef XXEMUL_FAST_LOGIC_FLAGS
#undef XXEMUL_FAST_FLAGS_NOW
#undef XXEMUL_FAST_CONDITION
#undef pending
}
