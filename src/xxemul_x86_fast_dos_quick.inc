/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The DOS block cases which already know how to fetch their operands. */

#define DOS_QUICK_SOURCE() ((gpr[fast->source] >> fast->source_shift) & xxemul_x86_size_mask[fast->source_size])
#define DOS_QUICK_LEFT() ((gpr[fast->destination] >> fast->destination_shift) & xxemul_x86_size_mask[size])
#define DOS_QUICK_WRITE(value) xxemul_x86_fast_dos_set_register(&gpr[fast->destination], (value), size, fast->destination_shift)
#define DOS_QUICK_ADDRESS() (xxemul_x86_quick_address(gpr, fast) & xxemul_x86_size_mask[fast->address_size])

case XXEMUL_FAST_QUICK_NOP: goto finished;
case XXEMUL_FAST_QUICK_DELAY: {
    const uint64_t mask = xxemul_x86_size_mask[queued->address_size];
    const uint64_t count = gpr[XXEMUL_X86_RCX] & mask;
    const uint64_t remaining = count ? count : mask + 1u;
    uint64_t pairs = (limit - done) / 2u;
    if (pairs == 0u) goto finished;
    if (pairs > remaining) pairs = remaining;
    gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~mask) | ((count - pairs) & mask);
    fallen = (next + queued->length) & ip_mask;
    next = pairs == remaining ? fallen : ip;
    queued = last;
    done += 2u * pairs - 1u;
    goto branched;
}

case XXEMUL_FAST_QUICK_MOVE: DOS_QUICK_WRITE(DOS_QUICK_SOURCE()); goto finished;
case XXEMUL_FAST_QUICK_CONSTANT: DOS_QUICK_WRITE(fast->immediate); goto finished;
case XXEMUL_FAST_QUICK_MOVSX: DOS_QUICK_WRITE(xxemul_sign_extend(DOS_QUICK_SOURCE(), fast->source_size)); goto finished;
case XXEMUL_FAST_QUICK_LEA: DOS_QUICK_WRITE(DOS_QUICK_ADDRESS()); goto finished;

#define DOS_QUICK_READ(width)                                                                                         \
    do {                                                                                                              \
        address = DOS_QUICK_ADDRESS();                                                                                 \
        data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, (width), 0);                            \
        if (data != NULL) result = xxemul_x86_fast_load(data, (width));                                                 \
        else if (xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, (width), 0, &place))                \
            result = xxemul_vga_planar_load(emulator->vga_planar, place, (width));                                       \
        else goto stopped;                                                                                            \
    } while (0)

#define DOS_QUICK_LOAD(width)                                                                                         \
    do {                                                                                                              \
        DOS_QUICK_READ(width);                                                                                        \
        DOS_QUICK_WRITE(result);                                                                                      \
        goto finished;                                                                                                \
    } while (0)

case XXEMUL_FAST_QUICK_DOS_LOAD_LOAD_ADD_ADC:
#if XXEMUL_DOS_PROTECTED
    if (limit - done >= 5u) {
        const xxemul_x86_fast_operation *word = queued, *memory = queued + 1, *add = queued + 2, *adc = queued + 3;
        const uint64_t saved_byte = gpr[fast->destination], saved_word = gpr[word->destination];
        const uint8_t *low = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, DOS_QUICK_ADDRESS(), 1u, 0);
        if (low != NULL) {
            const uint8_t *high;
            const uint64_t byte_value = (saved_byte & ~UINT64_C(0xff)) | *low;
            gpr[fast->destination] = byte_value;
            address = xxemul_x86_quick_address(gpr, word) & xxemul_x86_size_mask[word->address_size];
            high = xxemul_x86_fast_dos_data(emulator, &view, word->segment, address, 2u, 0);
            if (high != NULL) {
                uint8_t *target;
                gpr[word->destination] = (gpr[word->destination] & ~UINT64_C(0xffff)) | xxemul_x86_fast_load(high, 2u);
                address = xxemul_x86_quick_address(gpr, memory) & xxemul_x86_size_mask[memory->address_size];
                target = xxemul_x86_fast_dos_data(emulator, &view, memory->segment, address, 2u, 1);
                if (target != NULL && !xxemul_x86_block_holds(block, block_code, target)) {
                    const uint64_t sum = (uint64_t)(uint32_t)gpr[add->destination] + (uint32_t)gpr[add->source];
                    xxemul_x86_fast_store(target, xxemul_x86_fast_load(target, 2u) + (uint16_t)gpr[memory->source], 2u);
                    gpr[add->destination] = (uint32_t)sum;
                    left = (uint32_t)gpr[adc->destination];
                    right = (uint32_t)gpr[adc->source];
                    result = (uint32_t)(left + right + (sum >> 32u));
                    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADC, left, right, result, 4u);
                    gpr[adc->destination] = result;
                    next = (next + word->length + memory->length + add->length + adc->length) & ip_mask;
                    done += 4u;
                    queued += 4u;
                    goto finished;
                }
                gpr[word->destination] = saved_word;
            }
            gpr[fast->destination] = saved_byte;
        }
    }
#endif
    /* A short budget or an exceptional operand starts with the plain load. */
    /* fall through */
case XXEMUL_FAST_QUICK_LOAD_1: DOS_QUICK_LOAD(1u);
case XXEMUL_FAST_QUICK_LOAD_2: DOS_QUICK_LOAD(2u);
case XXEMUL_FAST_QUICK_LOAD_4: DOS_QUICK_LOAD(4u);

#undef DOS_QUICK_LOAD

#define DOS_QUICK_STORE(width, value)                                                                                 \
    do {                                                                                                              \
        address = DOS_QUICK_ADDRESS();                                                                                \
        data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, (width), 1);                            \
        result = (value);                                                                                             \
        if (data != NULL) {                                                                                           \
            if (xxemul_x86_block_holds(block, block_code, data)) {                                                     \
                queued = last;                                                                                        \
                block_code = NULL;                                                                                    \
            }                                                                                                        \
            xxemul_x86_fast_store(data, result, (width));                                                               \
        } else if (xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, (width), 1, &place))               \
            xxemul_vga_planar_store(emulator->vga_planar, place, result, (width));                                       \
        else goto stopped;                                                                                            \
        goto finished;                                                                                                \
    } while (0)

case XXEMUL_FAST_QUICK_STORE_1: DOS_QUICK_STORE(1u, gpr[fast->source] >> fast->source_shift);
case XXEMUL_FAST_QUICK_STORE_2: DOS_QUICK_STORE(2u, gpr[fast->source]);
case XXEMUL_FAST_QUICK_STORE_4: DOS_QUICK_STORE(4u, gpr[fast->source]);
case XXEMUL_FAST_QUICK_STORE_CONSTANT: DOS_QUICK_STORE(size, fast->immediate);

#undef DOS_QUICK_STORE

#define DOS_QUICK_BINARY(name, op, flags, store, done_label)            \
    case XXEMUL_FAST_QUICK_##name:                                     \
        right = DOS_QUICK_SOURCE();                                   \
        goto quick_##name;                                            \
    case XXEMUL_FAST_QUICK_##name##_CONSTANT:                          \
        right = fast->immediate;                                      \
    quick_##name:                                                     \
        left = DOS_QUICK_LEFT();                                      \
        result = (left op right) & xxemul_x86_size_mask[size];         \
        flags;                                                        \
        store;                                                        \
        goto done_label

DOS_QUICK_BINARY(ADD, +, XXEMUL_FAST_ADD_FLAGS(left, right, result, size), DOS_QUICK_WRITE(result), finished);
DOS_QUICK_BINARY(SUB, -, XXEMUL_FAST_SUB_FLAGS(left, right, result, size), DOS_QUICK_WRITE(result), finished);
DOS_QUICK_BINARY(AND, &, XXEMUL_FAST_LOGIC_FLAGS(result, size), DOS_QUICK_WRITE(result), finished);
DOS_QUICK_BINARY(OR, |, XXEMUL_FAST_LOGIC_FLAGS(result, size), DOS_QUICK_WRITE(result), finished);
DOS_QUICK_BINARY(XOR, ^, XXEMUL_FAST_LOGIC_FLAGS(result, size), DOS_QUICK_WRITE(result), finished);
DOS_QUICK_BINARY(CMP, -, XXEMUL_FAST_SUB_FLAGS(left, right, result, size), (void)0, quick_compare_next);
DOS_QUICK_BINARY(TEST, &, XXEMUL_FAST_LOGIC_FLAGS(result, size), (void)0, quick_compare_next);

#undef DOS_QUICK_BINARY

case XXEMUL_FAST_QUICK_ADC:
    left = DOS_QUICK_LEFT();
    right = (fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : DOS_QUICK_SOURCE()) & xxemul_x86_size_mask[size];
    result = (left + right + xxemul_x86_pending_carry(emulator, &pending)) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADC, left, right, result, size);
    DOS_QUICK_WRITE(result);
    goto finished;
case XXEMUL_FAST_QUICK_XCHG:
    left = DOS_QUICK_LEFT();
    right = DOS_QUICK_SOURCE();
    xxemul_x86_fast_dos_set_register(&gpr[fast->source], left, size, fast->source_shift);
    DOS_QUICK_WRITE(right);
    goto finished;
case XXEMUL_FAST_QUICK_ADD_LOAD:
    DOS_QUICK_READ(size);
    right = result;
    left = DOS_QUICK_LEFT();
    result = (left + right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_ADD_FLAGS(left, right, result, size);
    DOS_QUICK_WRITE(result);
    goto finished;

#define DOS_QUICK_RMW(width)                                                                                          \
    do {                                                                                                              \
        address = DOS_QUICK_ADDRESS();                                                                                \
        data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, (width), 1);                            \
        if (data != NULL) {                                                                                           \
            if (xxemul_x86_block_holds(block, block_code, data)) {                                                     \
                queued = last;                                                                                        \
                block_code = NULL;                                                                                    \
            }                                                                                                        \
            left = xxemul_x86_fast_load(data, (width));                                                                \
        } else if (xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, (width), 1, &place))            \
            left = xxemul_vga_planar_load(emulator->vga_planar, place, (width));                                        \
        else goto stopped;                                                                                            \
    } while (0)

case XXEMUL_FAST_QUICK_ADD_TO_MEMORY:
    DOS_QUICK_RMW(size);
    right = fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : DOS_QUICK_SOURCE();
    result = (left + right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_ADD_FLAGS(left, right, result, size);
    if (data != NULL) xxemul_x86_fast_store(data, result, size);
    else xxemul_vga_planar_store(emulator->vga_planar, place, result, size);
    goto finished;
case XXEMUL_FAST_QUICK_RCL_BYTE_ONE:
    DOS_QUICK_RMW(1u);
    XXEMUL_FAST_FLAGS_NOW();
    result = (uint8_t)((left << 1u) | (emulator->x86.flags & XXEMUL_X86_FLAG_CF));
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF)) |
                          ((left >> 7u) & 1u) | ((((left >> 7u) ^ (left >> 6u)) & 1u) * XXEMUL_X86_FLAG_OF);
    if (data != NULL) xxemul_x86_fast_store(data, result, 1u);
    else xxemul_vga_planar_store(emulator->vga_planar, place, result, 1u);
    goto finished;

#undef DOS_QUICK_RMW

case XXEMUL_FAST_QUICK_CMP_LOAD:
case XXEMUL_FAST_QUICK_CMP_MEMORY:
case XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT:
    DOS_QUICK_READ(size);
    if (fast->kind == XXEMUL_FAST_QUICK_CMP_LOAD) {
        left = DOS_QUICK_LEFT();
        right = result;
    } else {
        left = result;
        right = fast->kind == XXEMUL_FAST_QUICK_CMP_MEMORY ? DOS_QUICK_SOURCE() : fast->immediate;
    }
    if (fast->condition) XXEMUL_FAST_LOGIC_FLAGS(left & right, size);
    else XXEMUL_FAST_SUB_FLAGS(left, right, (left - right) & xxemul_x86_size_mask[size], size);
quick_compare_next:
    /* A following conditional branch can use the pending flags within the same
     * dispatch. The quiet limit still applies to both instructions. */
    if (queued != last && done + 1u < limit &&
        (queued->kind == XXEMUL_FAST_QUICK_JCC || queued->kind == XXEMUL_FAST_QUICK_SPIN_JCC)) {
        const xxemul_x86_fast_operation *branch = queued++;
        const int taken = branch->condition == 4u ? pending.result == 0u : branch->condition == 5u ? pending.result != 0u :
                          XXEMUL_FAST_CONDITION(branch->condition);
        next = (next + branch->length) & ip_mask;
        ++done;
        fallen = next;
        if (taken) next = branch->immediate & ip_mask;
        if (taken && branch->kind == XXEMUL_FAST_QUICK_SPIN_JCC && !view.planar && !view.paging) {
            const uint64_t trip = block->count;
            done += ((limit - done - 1u) / trip) * trip;
        } else if (next == ip) {
            done += ((limit - done - 1u) / 2u) * 2u;
        } else if (done + 1u < limit && next >= code_low && next < code_high &&
                   xxemul_x86_fast_dos_jump(code, next, ip_mask, &next, &fallen)) {
            ++done;
            /* The comparison, conditional branch and direct jump back can
             * only read ordinary memory and leave the same flags each time. */
            if (next == ip && (fast->memory == XXEMUL_FAST_MEMORY_NONE || data != NULL))
                done += ((limit - done - 1u) / 3u) * 3u;
        }
        goto branched;
    }
    goto finished;

case XXEMUL_FAST_QUICK_INC:
case XXEMUL_FAST_QUICK_DEC: {
    const int increments = fast->kind == XXEMUL_FAST_QUICK_INC;
    left = DOS_QUICK_LEFT();
    right = pending.kind == XXEMUL_PENDING_NONE ? (uint64_t)((emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u) :
                                                xxemul_x86_pending_carry(emulator, &pending);
    result = (increments ? left + 1u : left - 1u) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(increments ? XXEMUL_PENDING_INC : XXEMUL_PENDING_DEC, left, right, result, size);
    DOS_QUICK_WRITE(result);
    goto finished;
}
#define DOS_QUICK_PUSH_VALUE(op)                                                                                     \
    ((op)->source == XXEMUL_FAST_NO_REGISTER ? (op)->immediate :                                                      \
     (op)->memory == XXEMUL_FAST_SEGMENT_SOURCE ? emulator->x86.segment[(op)->source] : gpr[(op)->source])

case XXEMUL_FAST_QUICK_DOS_PUSH_PAIR: {
    const uint64_t sp = gpr[XXEMUL_X86_RSP] & stack_mask;
    result = DOS_QUICK_PUSH_VALUE(fast);
    if (!paging && done + 1u < limit && sp >= 4u) {
        address = sp - 4u;
        data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, 4u, 1);
        /* A store to either instruction must go through the ordinary PUSH. */
        if (data != NULL && !xxemul_x86_block_holds(block, block_code, data)) {
            const uint32_t first = (uint16_t)result;
            const uint32_t second = (uint16_t)DOS_QUICK_PUSH_VALUE(queued);
            xxemul_x86_fast_store(data, (first << 16u) | second, 4u);
            gpr[XXEMUL_X86_RSP] = address;
            next = (next + queued->length) & ip_mask;
            ++queued;
            ++done;
            goto finished;
        }
    }
    goto quick_push;
}

#undef DOS_QUICK_PUSH_VALUE

case XXEMUL_FAST_QUICK_PUSH:
    result = DOS_QUICK_SOURCE();
    goto quick_push;
case XXEMUL_FAST_QUICK_PUSH_CONSTANT:
    result = fast->immediate;
    goto quick_push;
case XXEMUL_FAST_QUICK_PUSH_SEGMENT:
    result = emulator->x86.segment[fast->source];
    goto quick_push;
case XXEMUL_FAST_QUICK_CALL:
    result = next;
quick_push: {
    const uint8_t slot = fast->stack_size;
    address = (gpr[XXEMUL_X86_RSP] - slot) & stack_mask;
    data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, slot, 1);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, block_code, data)) {
        queued = last;
        block_code = NULL;
    }
    if (slot == 2u) xxemul_x86_fast_store(data, result, 2u);
    else xxemul_x86_fast_store(data, result, 4u);
    gpr[XXEMUL_X86_RSP] = address;
    if (fast->kind != XXEMUL_FAST_QUICK_CALL) goto finished;
    fallen = next;
    next = fast->immediate & ip_mask;
    goto branched;
}
case XXEMUL_FAST_QUICK_DOS_POP_PAIR: {
    const uint64_t sp = gpr[XXEMUL_X86_RSP] & stack_mask;
    if (!paging && done + 1u < limit && sp + 4u <= stack_mask + 1u) {
        data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, sp, 4u, 0);
        if (data != NULL) {
            result = xxemul_x86_fast_load(data, 4u);
            xxemul_x86_fast_dos_set_register(&gpr[fast->destination], result, 2u, 0u);
            xxemul_x86_fast_dos_set_register(&gpr[queued->destination], result >> 16u, 2u, 0u);
            gpr[XXEMUL_X86_RSP] = (sp + 4u) & stack_mask;
            next = (next + queued->length) & ip_mask;
            ++queued;
            ++done;
            goto finished;
        }
    }
    /* A short budget or stack boundary still allows the first POP. */
} /* fall through */
case XXEMUL_FAST_QUICK_POP:
case XXEMUL_FAST_QUICK_RET: {
    const uint8_t slot = fast->stack_size;
    address = gpr[XXEMUL_X86_RSP] & stack_mask;
    data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, slot, 0);
    if (data == NULL) goto stopped;
    result = slot == 2u ? xxemul_x86_fast_load(data, 2u) : xxemul_x86_fast_load(data, 4u);
    if (fast->kind != XXEMUL_FAST_QUICK_RET) {
        gpr[XXEMUL_X86_RSP] = (address + slot) & stack_mask;
        DOS_QUICK_WRITE(result);
        goto finished;
    }
    gpr[XXEMUL_X86_RSP] = (address + slot + fast->immediate) & stack_mask;
    fallen = next;
    next = result & ip_mask;
    goto branched;
}
case XXEMUL_FAST_QUICK_JMP:
    fallen = next;
    next = fast->immediate & ip_mask;
    if (next == ip) done = limit - 1u;
    goto branched;
case XXEMUL_FAST_QUICK_SPIN_JCC:
case XXEMUL_FAST_QUICK_JCC:
    if (!XXEMUL_FAST_CONDITION(fast->condition)) goto quick_not_taken;
    fallen = next;
    {
        next = fast->immediate & ip_mask;
        if (next == block->ip && fast->condition == 5u && pending.kind == XXEMUL_PENDING_DEC &&
            fast == block->operation + 1u && block->operation[0].kind == XXEMUL_FAST_QUICK_DEC) {
            /* A register DEC followed by JNZ repeats without another memory access.
             * Only whole pairs fit here; the ordinary loop handles an odd budget. */
            const xxemul_x86_fast_operation *decrement = block->operation;
            const uint64_t pairs = (limit - done - 1u) / 2u;
            const uint64_t executed = pending.result < pairs ? pending.result : pairs;
            if (executed != 0u) {
                pending.result -= executed;
                pending.left = pending.result + 1u;
                xxemul_x86_fast_dos_set_register(&gpr[decrement->destination], pending.result, decrement->size, decrement->destination_shift);
                done += executed * 2u;
                if (pending.result == 0u) next = fallen;
            }
        }
    }
    goto branched;
quick_not_taken:
    /* A forward conditional branch over a backward JMP is common in DOS
     * loops. Its unprefixed relative JMP is in the already checked window. */
    if (done + 1u < limit && next >= code_low && next < code_high && xxemul_x86_fast_dos_jump(code, next, ip_mask, &next, &fallen)) {
        ++done;
        goto branched;
    }
    goto finished;
case XXEMUL_FAST_QUICK_LOOP: {
    const uint64_t mask = xxemul_x86_size_mask[fast->address_size], target = fast->immediate & ip_mask;
    uint64_t count = gpr[XXEMUL_X86_RCX] & mask, iterations = 1u;
    if (target == ip) {
        const uint64_t remaining = count ? count : mask + 1u;
        iterations = remaining < limit - done ? remaining : limit - done;
    }
    count = (count - iterations) & mask;
    done += iterations - 1u;
    gpr[XXEMUL_X86_RCX] = (gpr[XXEMUL_X86_RCX] & ~mask) | count;
    fallen = next;
    if (count != 0u) next = target;
    goto branched;
}
case XXEMUL_FAST_QUICK_JCXZ:
    fallen = next;
    if ((gpr[XXEMUL_X86_RCX] & xxemul_x86_size_mask[size]) == 0u) next = fast->immediate & ip_mask;
    goto branched;

#undef DOS_QUICK_SOURCE
#undef DOS_QUICK_LEFT
#undef DOS_QUICK_WRITE
#undef DOS_QUICK_ADDRESS
#undef DOS_QUICK_READ
