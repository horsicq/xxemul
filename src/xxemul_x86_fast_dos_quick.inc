/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The DOS block cases which already know how to fetch their operands. */

#define DOS_QUICK_SOURCE() ((gpr[fast->source] >> fast->source_shift) & xxemul_x86_size_mask[fast->source_size])
#define DOS_QUICK_LEFT() ((gpr[fast->destination] >> fast->destination_shift) & xxemul_x86_size_mask[size])
#define DOS_QUICK_WRITE(value) xxemul_x86_fast_dos_set_register(&gpr[fast->destination], (value), size, fast->destination_shift)
#define DOS_QUICK_ADDRESS() (xxemul_x86_quick_address(gpr, fast) & xxemul_x86_size_mask[fast->address_size])

case XXEMUL_FAST_QUICK_NOP: goto finished;
case XXEMUL_FAST_QUICK_MOVE: DOS_QUICK_WRITE(DOS_QUICK_SOURCE()); goto finished;
case XXEMUL_FAST_QUICK_CONSTANT: DOS_QUICK_WRITE(fast->immediate); goto finished;
case XXEMUL_FAST_QUICK_MOVSX: DOS_QUICK_WRITE(xxemul_sign_extend(DOS_QUICK_SOURCE(), fast->source_size)); goto finished;
case XXEMUL_FAST_QUICK_LEA: DOS_QUICK_WRITE(DOS_QUICK_ADDRESS()); goto finished;

#define DOS_QUICK_LOAD(width)                                                                                         \
    do {                                                                                                              \
        address = DOS_QUICK_ADDRESS();                                                                                \
        data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, (width), 0);                            \
        if (data != NULL) result = xxemul_x86_fast_load(data, (width));                                                 \
        else if (xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, (width), 0, &place))                \
            result = xxemul_vga_planar_load(emulator->vga_planar, place, (width));                                       \
        else goto stopped;                                                                                            \
        DOS_QUICK_WRITE(result);                                                                                      \
        goto finished;                                                                                                \
    } while (0)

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

case XXEMUL_FAST_QUICK_CMP_LOAD:
case XXEMUL_FAST_QUICK_CMP_MEMORY:
case XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT:
    address = DOS_QUICK_ADDRESS();
    data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, size, 0);
    if (data != NULL) result = xxemul_x86_fast_load(data, size);
    else if (xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, size, 0, &place))
        result = xxemul_vga_planar_load(emulator->vga_planar, place, size);
    else goto stopped;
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
    if (queued != last && done + 1u < limit && queued->kind == XXEMUL_FAST_QUICK_JCC) {
        const xxemul_x86_fast_operation *branch = queued++;
        const int taken = branch->condition == 4u ? pending.result == 0u : branch->condition == 5u ? pending.result != 0u :
                          XXEMUL_FAST_CONDITION(branch->condition);
        next = (next + branch->length) & ip_mask;
        ++done;
        if (!taken) goto quick_not_taken;
        fallen = next;
        next = branch->immediate & ip_mask;
        if (next == ip) done += ((limit - done - 1u) / 2u) * 2u;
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
case XXEMUL_FAST_QUICK_POP:
case XXEMUL_FAST_QUICK_RET: {
    const uint8_t slot = fast->stack_size;
    address = gpr[XXEMUL_X86_RSP] & stack_mask;
    data = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, address, slot, 0);
    if (data == NULL) goto stopped;
    result = slot == 2u ? xxemul_x86_fast_load(data, 2u) : xxemul_x86_fast_load(data, 4u);
    if (fast->kind == XXEMUL_FAST_QUICK_POP) {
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
    if (done + 1u < limit && next >= code_low && next < code_high) {
        const uint8_t *jump = code + (size_t)next;
        if (*jump == 0xebu || *jump == 0xe9u) {
            const uint8_t width = *jump == 0xebu ? 1u : ip_mask == UINT16_MAX ? 2u : 4u;
            const uint64_t displacement = xxemul_sign_extend(xxemul_x86_fast_load(jump + 1u, width), width);
            fallen = (next + width + 1u) & ip_mask;
            next = (fallen + displacement) & ip_mask;
            ++done;
            goto branched;
        }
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
