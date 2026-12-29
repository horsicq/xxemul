/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Whole iterations of scalar loops with stable memory operands. A declined
 * iteration has made no changes, so the ordinary block handles its prefix. */

static XXEMUL_ALWAYS_INLINE uint32_t xxemul_x86_repeat_sar(uint32_t value, unsigned count)
{
    const uint32_t fill = UINT32_C(0) - (value >> 31u);
    return ((value ^ fill) >> count) ^ fill;
}

static XXEMUL_FAST_OUT_OF_LINE uint64_t xxemul_x86_repeat_clamp(xxemul *emulator, xxemul_x86_flat_view *view,
                                                               const xxemul_x86_block *block, const uint8_t *code, uint64_t limit,
                                                               xxemul_x86_pending_flags *flags, uint64_t *next)
{
    uint64_t *const gpr = emulator->x86.gpr;
    const uint32_t bp = (uint32_t)gpr[XXEMUL_X86_RBP], input = (uint32_t)gpr[XXEMUL_X86_RSI];
    const uint32_t low = (uint32_t)gpr[XXEMUL_X86_RCX], high = 32767u;
    const uint32_t factor_address = bp + (uint32_t)(int32_t)(int8_t)code[7];
    const uint32_t counter_address = bp + (uint32_t)(int32_t)(int8_t)code[46];
    const uint8_t *const factor = xxemul_x86_fast_windows_stack_data(emulator, view, factor_address, 4u, 0x66u);
    uint8_t *const counter = xxemul_x86_fast_windows_stack_data(emulator, view, counter_address, 4u, 0x44u);
    uint32_t ptr = (uint32_t)gpr[XXEMUL_X86_RDX], old_counter = 0u, new_counter = 0u;
    uint32_t result = 0u, old_sample = 0u;
    uint64_t carry = 0u, done = 0u;

    if (factor == NULL || counter == NULL || xxemul_x86_block_overlaps(block, code, counter, 4u)) return 0u;
    while (limit - done >= 17u) {
        const uint8_t *const source = xxemul_x86_fast_windows_data(emulator, view, input + ptr, 2u, 0x66u);
        uint8_t *const target = xxemul_x86_fast_windows_data(emulator, view, ptr, 2u, 0x44u);
        unsigned instructions = 17u;
        uint32_t product, sample, previous;

        if (source == NULL || target == NULL || xxemul_x86_block_overlaps(block, code, target, 2u)) break;
        product = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(source, 2u) * (uint32_t)xxemul_x86_fast_load(factor, 4u);
        previous = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(target, 2u);
        sample = xxemul_x86_repeat_sar(xxemul_x86_repeat_sar(product << 1u, 16u) + 1u, 1u) + previous;
        if ((sample ^ UINT32_C(0x80000000)) < (low ^ UINT32_C(0x80000000))) {
            sample = low;
            ++instructions;
        }
        if ((sample ^ UINT32_C(0x80000000)) > (high ^ UINT32_C(0x80000000))) {
            result = high;
            ++instructions;
        } else result = sample;
        if (limit - done < instructions) break;
        carry = sample < high;
        old_sample = previous;
        xxemul_x86_fast_store(target, result, 2u);
        ptr += 2u;
        old_counter = (uint32_t)xxemul_x86_fast_load(counter, 4u);
        new_counter = old_counter - 1u;
        xxemul_x86_fast_store(counter, new_counter, 4u);
        gpr[XXEMUL_X86_RAX] = result;
        done += instructions;
        if (new_counter == 0u) break;
    }
    if (done != 0u) {
        gpr[XXEMUL_X86_RBX] = old_sample;
        gpr[XXEMUL_X86_RDX] = ptr;
        flags->left = old_counter;
        flags->right = carry;
        flags->result = new_counter;
        flags->size = 4u;
        flags->kind = XXEMUL_PENDING_DEC;
        *next = new_counter == 0u ? (uint32_t)(block->ip + XXEMUL_CLAMP_BYTES) : block->ip;
    }
    return done;
}

static XXEMUL_FAST_OUT_OF_LINE uint64_t xxemul_x86_repeat_accumulate(xxemul *emulator, xxemul_x86_flat_view *view,
                                                                     const xxemul_x86_block *block, const uint8_t *code, uint64_t limit,
                                                                     xxemul_x86_pending_flags *flags, uint64_t *next)
{
    const xxemul_x86_fast_operation *const op = block->operation;
    uint64_t *const gpr = emulator->x86.gpr;
    const uint8_t first = op[0].destination, second = op[1].destination, counter = op[6].destination;
    const unsigned shift = (unsigned)op[3].immediate & 31u;
    const uint32_t step = (uint32_t)op[5].immediate;
    const uint32_t accumulator_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[4]);
    const uint32_t step_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[5]);
    uint8_t *const accumulator = xxemul_x86_fast_windows_stack_data(emulator, view, accumulator_address, 4u, 0x44u);
    uint8_t *const step_data = xxemul_x86_fast_windows_stack_data(emulator, view, step_address, 4u, 0x44u);
    uint64_t done = 0u;
    uint32_t count = (uint32_t)gpr[counter], old_step = 0u, new_step = 0u;

    if (accumulator == NULL || step_data == NULL || xxemul_x86_block_overlaps(block, code, accumulator, 4u) ||
        xxemul_x86_block_overlaps(block, code, step_data, 4u)) return 0u;
    while (limit - done >= 8u) {
        const uint32_t first_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[0]);
        const uint32_t second_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[1]);
        const uint8_t *const a = xxemul_x86_fast_windows_data(emulator, view, first_address, 2u, 0x66u);
        const uint8_t *const b = xxemul_x86_fast_windows_data(emulator, view, second_address, 2u, 0x66u);
        uint32_t value, other, scaled, sum;
        if (a == NULL || b == NULL) break;
        value = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(a, 2u);
        other = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(b, 2u);
        scaled = xxemul_x86_repeat_sar(value * other, shift);
        sum = (uint32_t)xxemul_x86_fast_load(accumulator, 4u) + scaled;
        xxemul_x86_fast_store(accumulator, sum, 4u);
        old_step = (uint32_t)xxemul_x86_fast_load(step_data, 4u);
        new_step = old_step + step;
        xxemul_x86_fast_store(step_data, new_step, 4u);
        gpr[first] = scaled;
        gpr[second] = other;
        --count;
        gpr[counter] = count;
        done += 8u;
        if (count == 0u) break;
    }
    if (done != 0u) {
        flags->left = count + UINT32_C(1);
        flags->right = new_step < old_step;
        flags->result = count;
        flags->size = 4u;
        flags->kind = XXEMUL_PENDING_DEC;
        *next = count == 0u ? (uint32_t)(block->ip + block->length) : block->ip;
    }
    return done;
}

static XXEMUL_FAST_OUT_OF_LINE uint64_t xxemul_x86_repeat_double_accumulate(xxemul *emulator, xxemul_x86_flat_view *view,
                                                                            const xxemul_x86_block *block, const uint8_t *code, uint64_t limit,
                                                                            xxemul_x86_pending_flags *flags, uint64_t *next)
{
    const xxemul_x86_fast_operation *const op = block->operation;
    uint64_t *const gpr = emulator->x86.gpr;
    const uint8_t value = op[0].destination, sample = op[1].destination, weight = op[2].destination;
    const uint8_t ptr = op[11].destination, counter = op[12].destination;
    const unsigned shift = (unsigned)op[9].immediate & 31u;
    const uint32_t step = (uint32_t)op[11].immediate, weight_step = (uint32_t)op[7].immediate;
    const uint32_t weight_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[2]);
    const uint32_t sum_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[10]);
    uint8_t *const weights = xxemul_x86_fast_windows_stack_data(emulator, view, weight_address, 4u, 0x44u);
    uint8_t *const sum = xxemul_x86_fast_windows_stack_data(emulator, view, sum_address, 4u, 0x44u);
    uint64_t done = 0u, carry = 0u;
    uint32_t count = (uint32_t)gpr[counter];

    if (weights == NULL || sum == NULL || xxemul_x86_block_overlaps(block, code, weights, 4u) ||
        xxemul_x86_block_overlaps(block, code, sum, 4u)) return 0u;
    while (limit - done >= 14u) {
        const uint32_t a_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[0]);
        const uint32_t b_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[1]);
        const uint32_t c_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[4]);
        const uint32_t weight_ptr = (uint32_t)xxemul_x86_fast_load(weights, 4u);
        const uint8_t *const a = xxemul_x86_fast_windows_data(emulator, view, a_address, 2u, 0x66u);
        const uint8_t *const b = xxemul_x86_fast_windows_data(emulator, view, b_address, 2u, 0x66u);
        const uint8_t *const c = xxemul_x86_fast_windows_data(emulator, view, c_address, 2u, 0x66u);
        const uint8_t *const d = xxemul_x86_fast_windows_data(emulator, view, weight_ptr + (uint32_t)op[5].displacement, 2u, 0x66u);
        uint32_t first, second, factor, scaled, position, advanced;

        if (a == NULL || b == NULL || c == NULL || d == NULL) break;
        first = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(a, 2u) * (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(b, 2u);
        factor = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(d, 2u);
        second = (uint32_t)(int32_t)(int16_t)xxemul_x86_fast_load(c, 2u) * factor;
        scaled = xxemul_x86_repeat_sar(first + second, shift);
        xxemul_x86_fast_store(weights, weight_ptr + weight_step, 4u);
        xxemul_x86_fast_store(sum, (uint32_t)xxemul_x86_fast_load(sum, 4u) + scaled, 4u);
        position = (uint32_t)gpr[ptr];
        advanced = position + step;
        carry = advanced < position;
        gpr[value] = scaled;
        gpr[sample] = second;
        gpr[weight] = factor;
        gpr[ptr] = advanced;
        --count;
        gpr[counter] = count;
        done += 14u;
        if (count == 0u) break;
    }
    if (done != 0u) {
        flags->left = count + UINT32_C(1);
        flags->right = carry;
        flags->result = count;
        flags->size = 4u;
        flags->kind = XXEMUL_PENDING_DEC;
        *next = count == 0u ? (uint32_t)(block->ip + block->length) : block->ip;
    }
    return done;
}

static XXEMUL_FAST_OUT_OF_LINE uint64_t xxemul_x86_repeat_store_multiply(xxemul *emulator, xxemul_x86_flat_view *view,
                                                                        const xxemul_x86_block *block, const uint8_t *code, uint64_t limit,
                                                                        xxemul_x86_pending_flags *flags, uint64_t *next)
{
    const unsigned count = block->count, lead = count - 7u;
    const xxemul_x86_fast_operation *const op = block->operation + lead;
    uint64_t *const gpr = emulator->x86.gpr;
    const uint8_t work = op[1].destination, ptr = op[3].destination, index = op[5].destination;
    const uint32_t left_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[1]);
    const uint32_t right_address = (uint32_t)xxemul_x86_quick_address(gpr, &op[2]);
    const uint8_t *const a = xxemul_x86_fast_windows_data(emulator, view, left_address, 4u, 0x66u);
    const uint8_t *const b = xxemul_x86_fast_windows_data(emulator, view, right_address, 4u, 0x66u);
    const uint8_t *word = NULL;
    uint64_t done = 0u;
    uint32_t p = (uint32_t)gpr[ptr], value = (uint32_t)gpr[work], bound = (uint32_t)gpr[index];
    int repeat = 1;

    if (a == NULL || b == NULL) return 0u;
    if (lead != 0u) {
        const uint32_t address = (uint32_t)xxemul_x86_quick_address(gpr, &block->operation[0]);
        word = xxemul_x86_fast_windows_stack_data(emulator, view, address, 2u, 0x66u);
        if (word == NULL) return 0u;
    }
    while (limit - done >= count) {
        uint8_t *const out = xxemul_x86_fast_windows_data(emulator, view, p + (uint32_t)op[0].displacement, 2u, 0x44u);
        if (out == NULL || xxemul_x86_block_overlaps(block, code, out, 2u)) break;
        xxemul_x86_fast_store(out, word != NULL ? xxemul_x86_fast_load(word, 2u) : value, 2u);
        value = (uint32_t)xxemul_x86_fast_load(a, 4u) * (uint32_t)xxemul_x86_fast_load(b, 4u);
        p += 2u;
        bound += lead != 0u;
        done += count;
        repeat = (bound ^ UINT32_C(0x80000000)) < (value ^ UINT32_C(0x80000000));
        if (!repeat) break;
    }
    if (done != 0u) {
        gpr[ptr] = p;
        gpr[work] = value;
        if (lead != 0u) gpr[index] = bound;
        flags->left = bound;
        flags->right = value;
        flags->result = bound - value;
        flags->size = 4u;
        flags->kind = XXEMUL_PENDING_SUB;
        *next = repeat ? block->ip : (uint32_t)(block->ip + block->length);
    }
    return done;
}
