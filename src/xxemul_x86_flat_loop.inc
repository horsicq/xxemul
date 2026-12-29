/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The same block executor for each system at both address widths. The host can fold
 * address truncation, stack widths and the choice of guest memory lookup. */

#define XXEMUL_FLAT_BODY_NAME_(name) name##_body
#define XXEMUL_FLAT_BODY_NAME(name) XXEMUL_FLAT_BODY_NAME_(name)
#define XXEMUL_FLAT_BODY XXEMUL_FLAT_BODY_NAME(XXEMUL_FLAT_LOOP)

/* The call boundary keeps the compiler from moving arithmetic outside
 * the host MXCSR scope. Block construction only reads cached decodes. */
static XXEMUL_FAST_OUT_OF_LINE uint64_t XXEMUL_FLAT_BODY(xxemul *emulator, XXEMUL_FLAT_VIEW *view,
                                                        uint64_t limit, int fast_sse)
{
    const uint8_t width = XXEMUL_FLAT_WIDTH;
    const uint64_t address_mask = xxemul_mask_for_size(width);
    const uint8_t *code = NULL;
    uint64_t *const gpr = emulator->x86.gpr;
    uint64_t ip = emulator->x86.ip, done = 0u, repeated = 0u, code_low = 1u, code_high = 0u, code_base = 0u;
    xxemul_x86_block *const blocks = xxemul_x86_blocks(emulator);
    xxemul_x86_pending_flags pending;
    pending.kind = XXEMUL_PENDING_NONE;

    while (done < limit) {
        xxemul_x86_block *const block = &blocks[xxemul_x86_block_slot(ip)];
        const xxemul_x86_fast_operation *fast, *last;
        const uint8_t *here;
        uint64_t next;

        if (ip < code_low || ip >= code_high) {
#if defined(XXEMUL_FLAT_CODE)
            code_low = view->base;
            code_high = code_low + view->size - 14u; /* a whole fetch fits */
            if (ip < code_low || ip >= code_high || !XXEMUL_FLAT_CODE(emulator, ip, &code_low, &code_high)) break;
            code = view->data;
            code_base = view->base;
#elif !XXEMUL_FLAT_WINDOWS
            {
                const xxemul_linux_fast_mapping *range = xxemul_x86_fast_linux_range(view, ip);
                if (range == NULL || range->high - range->low < 15u) break;
                code_low = range->low;
                code_high = range->high - 14u; /* a whole fetch fits */
                if (ip >= code_high) break;
                code = range->data;
                code_base = range->low;
            }
#else
            {
                if (!xxemul_windows_fast_code(emulator->windows, ip, &code_low, &code_high)) break;
                code = emulator->region_data;
                code_base = emulator->region_address;
            }
#endif
#if !defined(XXEMUL_FLAT_CODE)
            if ((emulator->x86_debug[5] & 0xffu) != 0u && !xxemul_x86_fast_avoid_breakpoints(emulator, ip, address_mask, &code_low, &code_high)) break;
#endif
        }
        here = code + (size_t)(ip - code_base);
        if ((block->ip != ip || block->mode != emulator->mode || !block->complete ||
#if XXEMUL_FLAT_WINDOWS && XXEMUL_FLAT_WIDTH == 4u
             (block->repeat == XXEMUL_REPEAT_CLAMP && XXEMUL_CLAMP_BYTES > code_high - ip) ||
#endif
             block->length > code_high - ip || !xxemul_x86_same_block(block, here)) &&
            !xxemul_x86_build_block(emulator, block, ip, ip, here, code_high)) break;
    execute_block:
#if XXEMUL_FLAT_WINDOWS && XXEMUL_FLAT_WIDTH == 4u
        if (block->repeat != XXEMUL_REPEAT_NONE && limit - done >= block->count) {
            uint64_t retired;
            if (block->repeat == XXEMUL_REPEAT_CLAMP)
                retired = xxemul_x86_repeat_clamp(emulator, view, block, here, limit - done, &pending, &next);
            else if (block->repeat == XXEMUL_REPEAT_DOUBLE_ACCUMULATE)
                retired = xxemul_x86_repeat_double_accumulate(emulator, view, block, here, limit - done, &pending, &next);
            else if (block->repeat == XXEMUL_REPEAT_MULTIPLY_ACCUMULATE)
                retired = xxemul_x86_repeat_accumulate(emulator, view, block, here, limit - done, &pending, &next);
            else retired = xxemul_x86_repeat_store_multiply(emulator, view, block, here, limit - done, &pending, &next);
            if (retired != 0u) {
                done += retired;
                if (next == ip && done < limit) goto execute_block;
                ip = next;
                continue;
            }
        }
#endif
        last = block->operation + (block->count < limit - done ? block->count : (size_t)(limit - done));
        next = (ip + block->length) & address_mask;
        for (fast = block->operation; fast != last; ++fast) {
            uint8_t size = fast->size;
            uint64_t left = 0u, right, result, address = 0u;
            uint8_t *data = NULL;

            switch (fast->kind) {
#include "xxemul_x86_quick.inc"
#ifdef XXEMUL_FLAT_VECTOR_DATA
#undef XXEMUL_FLAT_DATA
#define XXEMUL_FLAT_DATA(emulator, view, address, size, allowed) XXEMUL_FLAT_VECTOR_DATA(view, address, size, (allowed) == 0x44u)
#endif
#include "xxemul_x86_quick_sse.inc"
#ifdef XXEMUL_FLAT_VECTOR_DATA
#undef XXEMUL_FLAT_DATA
#define XXEMUL_FLAT_DATA(emulator, view, address, size, allowed) XXEMUL_FLAT_SCALAR_DATA(view, address, size, (allowed) == 0x44u)
#endif
#include "xxemul_x86_fast_flags.inc"
#if XXEMUL_FLAT_WIDTH == 4u
                case XXEMUL_FAST_X87_MOVE:
                    if (fast->source == 2u && fast + 1 != last && xxemul_x86_fast_x87_register_multiply(emulator, fast)) {
                        ++fast;
                        goto x87_next;
                    }
                    if (!xxemul_x86_fast_x87_move(emulator, fast)) goto stopped;
                    goto x87_next;
                case XXEMUL_FAST_X87_SIMPLE:
                    if (!xxemul_x87_simple_finite(emulator, (cdisasm_x86_name_id)fast->immediate)) {
                        if ((emulator->x87_control & 0x3fu) != 0x3fu) goto stopped;
                        switch (fast->immediate) {
                            case CDISASM_X86_NAME_FSQRT: case CDISASM_X86_NAME_FRNDINT: case CDISASM_X86_NAME_FSCALE:
                            case CDISASM_X86_NAME_FPREM: case CDISASM_X86_NAME_FPREM1: case CDISASM_X86_NAME_FXTRACT:
                                if (xxemul_x87_special_arithmetic(emulator, (cdisasm_x86_name_id)fast->immediate) == XXEMUL_STATUS_OK) break;
                                goto stopped;
                            default: goto stopped;
                        }
                    }
                    goto finished;
                case XXEMUL_FAST_X87_FLAGS:
                    if (!xxemul_x86_fast_compare_x87(emulator, fast)) goto stopped;
                    pending.kind = XXEMUL_PENDING_NONE; /* FCOMI replaces the arithmetic flags. */
                    goto finished;
                case XXEMUL_FAST_X87_GET_STATUS:
                    if (fast->immediate == CDISASM_X86_NAME_FSTSW && xxemul_x87_pending_exception(emulator)) goto stopped;
                    if (fast->memory == XXEMUL_FAST_MEMORY_NONE) {
                        const uint16_t status = xxemul_x87_status_word(emulator);
                        xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], status, 2u, 0u, address_mask);
                        if (fast->source == 0u && fast + 1 != last) {
                            ++fast;
                            if (fast->kind == XXEMUL_FAST_QUICK_TEST_HIGH_CONSTANT) {
                                result = (status >> 8u) & fast->immediate;
                                XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, 1u);
                                if (fast + 1 != last && fast[1].kind == XXEMUL_FAST_QUICK_JCC) {
                                    ++fast;
                                    if (xxemul_x86_pending_condition(emulator, &pending, fast->condition)) goto branch_taken;
                                }
                            } else {
                                const uint64_t mask = XXEMUL_X86_FAST_STATUS & ~XXEMUL_X86_FLAG_OF;
                                xxemul_x86_settle_flags(emulator, &pending);
                                emulator->x86.flags = (emulator->x86.flags & ~mask) | ((status >> 8u) & mask) | 2u;
                            }
                        }
                        goto finished;
                    }
                    /* Fall through for the memory form. */
                case XXEMUL_FAST_X87_GET_CONTROL:
                case XXEMUL_FAST_X87_SET_CONTROL: {
                    const int load_control = fast->kind == XXEMUL_FAST_X87_SET_CONTROL;
                    if ((load_control || fast->immediate == CDISASM_X86_NAME_FSTCW) && xxemul_x87_pending_exception(emulator)) goto stopped;
                    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
                    if (fast->segment != XXEMUL_X86_DS) address = xxemul_x86_fast_segment_address(emulator, fast, address);
                    data = XXEMUL_FLAT_DATA(emulator, view, address, 2u, load_control ? 0x66u : 0x44u);
                    if (data == NULL) goto stopped;
                    if (load_control) xxemul_x87_set_control(emulator, (uint16_t)xxemul_x86_fast_load(data, 2u));
                    else {
                        xxemul_x86_fast_store(data, fast->kind == XXEMUL_FAST_X87_GET_CONTROL ? emulator->x87_control :
                                              xxemul_x87_status_word(emulator), 2u);
                        if (xxemul_x86_block_overlaps(block, here, data, 2u)) last = fast + 1;
                    }
                    goto finished;
                }
                case XXEMUL_FAST_X87_BINARY:
                case XXEMUL_FAST_X87_COMPARE:
                x87_binary:
                    if (fast->memory != XXEMUL_FAST_MEMORY_NONE) {
                        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
                        if (fast->segment != XXEMUL_X86_DS) address = xxemul_x86_fast_segment_address(emulator, fast, address);
                        data = XXEMUL_FLAT_DATA(emulator, view, address, fast->source_size, 0x66u);
                        if (data == NULL) goto stopped;
                    }
                    if (!xxemul_x86_fast_x87_binary(emulator, fast, data) &&
                        !xxemul_x86_fast_x87_raw_binary(emulator, fast, data)) goto stopped;
                x87_next:
                    /* Account for the first operation before testing the second one's operands. */
                    if (fast->source != XXEMUL_FAST_NO_REGISTER && fast + 1 != last) {
                        ++fast;
                        data = NULL;
                        goto x87_binary;
                    }
                    goto finished;
                case XXEMUL_FAST_X87_LOAD:
                case XXEMUL_FAST_X87_STORE: {
                    const int store = fast->kind == XXEMUL_FAST_X87_STORE;
                    const uint8_t bytes = store ? size : fast->source_size;
                    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
                    if (fast->segment != XXEMUL_X86_DS) address = xxemul_x86_fast_segment_address(emulator, fast, address);
                    data = XXEMUL_FLAT_DATA(emulator, view, address, bytes, store ? 0x44u : 0x66u);
                    if (data == NULL) goto stopped;
                    if (!store && fast->source == 1u && fast + 1 != last) {
                        const uint64_t second_address = xxemul_x86_quick_address(gpr, fast + 1) & address_mask;
                        const uint8_t *factor = XXEMUL_FLAT_DATA(emulator, view, second_address, 8u, 0x66u);
                        if (factor != NULL && xxemul_x86_fast_x87_load_multiply(emulator, data, factor)) {
                            ++fast;
                            goto x87_next;
                        }
                    }
                    if (store ? !xxemul_x86_fast_x87_store_normal(emulator, fast, data) :
                        bytes == 10u || !xxemul_x87_load_finite(emulator, xxemul_x86_fast_load(data, bytes), bytes,
                                                               fast->immediate == CDISASM_X86_NAME_FILD)) {
                        if (!xxemul_x86_fast_x87_memory(emulator, fast, data)) goto stopped;
                    }
                    if (!store) goto x87_next;
                    if (xxemul_x86_block_overlaps(block, here, data, bytes)) last = fast + 1;
                    goto finished;
                }
#endif
                case XXEMUL_FAST_FLAT_STRING: {
                    const unsigned retired = xxemul_x86_fast_flat_string(emulator, view, fast, &pending, address_mask, here, block->compared);
                    if (retired == 0u) goto stopped;
                    if ((retired & XXEMUL_STRING_PROGRESS) != 0u) {
                        repeated = done + (uint64_t)(fast - block->operation) + 1u;
                        if ((retired & XXEMUL_STRING_RESUME) != 0u) {
                            /* A long REP refetches this instruction for its next slice. */
                            ip = xxemul_x86_block_address(block, fast);
                            done = repeated;
                            goto next_block;
                        }
                    }
                    if ((retired & XXEMUL_STRING_MODIFIED) != 0u) last = fast + 1;
                    goto finished;
                }
                default: break;
            }
            if (!XXEMUL_FLAT_OTHER(emulator, view, fast, &pending, address_mask, width, &next, &data)) goto stopped;
            if (data != NULL && xxemul_x86_block_holds(block, here, data)) last = fast + 1;
        finished:;
        }
        done += (uint64_t)(fast - block->operation);
        if (fast == block->operation + block->count) {
            /* A store into this block ends it before the branch. A direct
             * branch back to its start can reuse the validated bytes. */
            if (next == ip && done < limit && fast[-1].kind == XXEMUL_FAST_QUICK_JMP) goto execute_block;
            if (block->complete == 2u) block->complete = 0u;
            ip = next;
        } else ip = xxemul_x86_block_address(block, fast);
    next_block:
        continue;
    branch_taken:
        done += (uint64_t)(fast - block->operation) + 1u;
        next = fast->immediate & address_mask;
        if (next == ip && done < limit) goto execute_block;
        ip = next;
        continue;
    stopped:
        done += (uint64_t)(fast - block->operation);
        ip = xxemul_x86_block_address(block, fast);
        break;
    }
    xxemul_x86_settle_flags(emulator, &pending);
    if (done != 0u) {
        /* What xxemul_step() leaves behind after a successful instruction. */
        emulator->x86.ip = ip;
        emulator->x86.flags |= UINT64_C(2);
        emulator->x86_tsc += done;
        emulator->x86_rep_partial = repeated == done;
        emulator->fault_address_valid = 0;
        emulator->windows_exception_code = 0;
        emulator->dos_pending_segment_fault = 0u;
        emulator->dos_pending_page_fault_error = UINT32_MAX;
        emulator->windows_native_policy_locked = 1u;
    }
    return done;
}

static uint64_t XXEMUL_FLAT_LOOP(xxemul *emulator, XXEMUL_FLAT_VIEW *view, uint64_t limit)
{
#if defined(XXEMUL_PACKED128_SSE2)
    if (xxemul_x86_sse_masked(emulator)) {
        const unsigned saved = _mm_getcsr();
        const unsigned control = sse_host_control(emulator->x86_mxcsr);
        if (saved != control) _mm_setcsr(control);
        const uint64_t done = XXEMUL_FLAT_BODY(emulator, view, limit, 1);
        const unsigned retired_mxcsr = _mm_getcsr();
        emulator->x86_mxcsr |= retired_mxcsr & SSE_FLAGS;
        if (saved != retired_mxcsr) _mm_setcsr(saved);
        return done;
    }
#endif
    return XXEMUL_FLAT_BODY(emulator, view, limit, 0);
}

#undef XXEMUL_FLAT_BODY
#undef XXEMUL_FLAT_BODY_NAME
#undef XXEMUL_FLAT_BODY_NAME_
