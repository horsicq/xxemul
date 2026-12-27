/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The same block executor for each system at both address widths. The host can fold
 * address truncation, stack widths and the choice of guest memory lookup. */

static uint64_t XXEMUL_FLAT_LOOP(xxemul *emulator, XXEMUL_FLAT_VIEW *view, uint64_t limit)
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
        if ((block->ip != ip || block->mode != emulator->mode || !block->complete || block->length > code_high - ip || !xxemul_x86_same_block(block, here)) &&
            !xxemul_x86_build_block(emulator, block, ip, ip, here, code_high)) break;
        last = block->operation + (block->count < limit - done ? block->count : (size_t)(limit - done));
        next = (ip + block->length) & address_mask;
        for (fast = block->operation; fast != last; ++fast) {
            uint8_t size = fast->size;
            uint64_t left = 0u, right, result, address = 0u;
            uint8_t *data = NULL;

            switch (fast->kind) {
#include "xxemul_x86_quick.inc"
#include "xxemul_x86_fast_flags.inc"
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
        if (fast == block->operation + block->count) ip = next;
        else ip = xxemul_x86_block_address(block, fast);
    next_block:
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
