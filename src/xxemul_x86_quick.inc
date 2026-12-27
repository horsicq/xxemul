/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The common forms chosen by xxemul_x86_quicken(): registers are used from bit
 * 0 on, and a register that is written is written whole. */

/* A comparison mostly stands before the jump that uses it: do both at once. */
#define XXEMUL_FAST_JUMP_NEXT()                                                                                             \
    do {                                                                                                                    \
        if (fast + 1 != last && fast[1].kind == XXEMUL_FAST_QUICK_JCC) {                                                    \
            ++fast;                                                                                                         \
            if (xxemul_x86_pending_condition(emulator, &pending, fast->condition)) next = fast->immediate & address_mask;                       \
        }                                                                                                                   \
    } while (0)

case XXEMUL_FAST_QUICK_NOP: goto finished;
case XXEMUL_FAST_QUICK_PARTIAL_MOVE:
    xxemul_x86_fast_set_register(&gpr[fast->destination], gpr[fast->source] & xxemul_x86_size_mask[fast->source_size], size, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_PARTIAL_CONSTANT:
    xxemul_x86_fast_set_register(&gpr[fast->destination], fast->immediate, size, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_SHR_CONSTANT: {
    const unsigned count = (unsigned)fast->immediate & (size * 8u - 1u);
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    result = left >> count;
    if (count != 0u) {
        const uint64_t carry = (left >> (count - 1u)) & 1u;
        xxemul_x86_settle_flags(emulator, &pending);
        emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | carry;
        xxemul_x86_set_szp_flags(emulator, result, size);
        if (count == 1u)
            emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | ((left >> (size * 8u - 1u)) * XXEMUL_X86_FLAG_OF);
    }
    gpr[fast->destination] = result;
    goto finished;
}
case XXEMUL_FAST_QUICK_IMUL_4: {
    const int64_t product = (int64_t)xxemul_sign_extend(gpr[fast->destination], 4u) * (int64_t)xxemul_sign_extend(gpr[fast->source], 4u);
    const uint64_t bits = XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~bits) | (product < INT32_MIN || product > INT32_MAX ? bits : 0u);
    gpr[fast->destination] = (uint32_t)product;
    goto finished;
}
case XXEMUL_FAST_QUICK_MOVE: gpr[fast->destination] = gpr[fast->source] & xxemul_x86_size_mask[fast->source_size]; goto finished;
case XXEMUL_FAST_QUICK_CONSTANT: gpr[fast->destination] = fast->immediate; goto finished;
case XXEMUL_FAST_QUICK_LEA:
    gpr[fast->destination] = xxemul_x86_quick_address(gpr, fast) & address_mask & xxemul_x86_size_mask[size];
    goto finished;
case XXEMUL_FAST_QUICK_LOAD_1:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 1u, 0x66u);
    if (data == NULL) goto stopped;
    gpr[fast->destination] = xxemul_x86_fast_load(data, 1u);
    goto finished;
case XXEMUL_FAST_QUICK_LOAD_2:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 2u, 0x66u);
    if (data == NULL) goto stopped;
    gpr[fast->destination] = xxemul_x86_fast_load(data, 2u);
    goto finished;
case XXEMUL_FAST_QUICK_LOAD_4:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 4u, 0x66u);
    if (data == NULL) goto stopped;
    gpr[fast->destination] = xxemul_x86_fast_load(data, 4u);
    goto finished;
case XXEMUL_FAST_QUICK_LOAD_8:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 8u, 0x66u);
    if (data == NULL) goto stopped;
    gpr[fast->destination] = xxemul_x86_fast_load(data, 8u);
    goto finished;
case XXEMUL_FAST_QUICK_STORE_1:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 1u, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, gpr[fast->source], 1u);
    goto finished;
case XXEMUL_FAST_QUICK_STORE_2:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 2u, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, gpr[fast->source], 2u);
    goto finished;
case XXEMUL_FAST_QUICK_STORE_4:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 4u, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, gpr[fast->source], 4u);
    goto finished;
case XXEMUL_FAST_QUICK_STORE_8:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 8u, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, gpr[fast->source], 8u);
    goto finished;
case XXEMUL_FAST_QUICK_ADD:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left + right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_ADD_CONSTANT:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = fast->immediate;
    result = (left + right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_ADC:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left + right + xxemul_x86_pending_carry(emulator, &pending)) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADC, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_SET:
    result = (uint64_t)xxemul_x86_pending_condition(emulator, &pending, fast->condition);
    xxemul_x86_fast_set_register(&gpr[fast->destination], result, 1u, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_SUB:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_SUB_CONSTANT:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = fast->immediate;
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_AND:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_AND_CONSTANT:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = fast->immediate;
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_OR:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left | right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_XOR:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left ^ right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_CMP:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_CMP_CONSTANT:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = fast->immediate;
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_TEST:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_TEST_CONSTANT:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = fast->immediate;
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_CMP_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_CMP_MEMORY:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = xxemul_x86_fast_load(data, size);
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_CMP_MEMORY_CONSTANT:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = xxemul_x86_fast_load(data, size);
    right = fast->immediate;
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_TEST_MEMORY:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = xxemul_x86_fast_load(data, size);
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_TEST_MEMORY_CONSTANT:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = xxemul_x86_fast_load(data, size);
    right = fast->immediate;
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_ADD_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left + right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_SUB_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_AND_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left & right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_OR_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left | right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_XOR_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left ^ right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_INC:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_pending_carry(emulator, &pending);
    result = (left + 1u) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_INC, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_DEC:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_pending_carry(emulator, &pending);
    result = (left - 1u) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_DEC, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_MOVSX:
    gpr[fast->destination] = xxemul_sign_extend(gpr[fast->source] & xxemul_x86_size_mask[fast->source_size], fast->source_size) & xxemul_x86_size_mask[size];
    goto finished;
case XXEMUL_FAST_QUICK_MOVSX_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, fast->source_size, 0x66u);
    if (data == NULL) goto stopped;
    gpr[fast->destination] = xxemul_sign_extend(xxemul_x86_fast_load(data, fast->source_size), fast->source_size) & xxemul_x86_size_mask[size];
    goto finished;
case XXEMUL_FAST_QUICK_CALL_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, width, 0x66u);
    if (data == NULL) goto stopped;
    right = xxemul_x86_fast_load(data, width);
    goto quick_call;
case XXEMUL_FAST_QUICK_CALL:
    right = fast->immediate;
quick_call:
    result = next;
    next = right & address_mask;
    goto quick_push;
case XXEMUL_FAST_QUICK_PUSHF:
    xxemul_x86_settle_flags(emulator, &pending);
    result = emulator->x86.flags;
    goto quick_push;
case XXEMUL_FAST_QUICK_PUSH:
    result = gpr[fast->source];
quick_push:
    address = (gpr[XXEMUL_X86_RSP] - width) & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, result, width);
    gpr[XXEMUL_X86_RSP] = address;
    goto finished;
case XXEMUL_FAST_QUICK_POP:
    address = gpr[XXEMUL_X86_RSP] & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x66u);
    if (data == NULL) goto stopped;
    gpr[XXEMUL_X86_RSP] = (address + width) & address_mask;
    gpr[fast->destination] = xxemul_x86_fast_load(data, width); /* last: it may be the stack pointer */
    goto finished;
case XXEMUL_FAST_QUICK_RET:
    address = gpr[XXEMUL_X86_RSP] & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x66u);
    if (data == NULL) goto stopped;
    gpr[XXEMUL_X86_RSP] = (address + width + fast->immediate) & address_mask;
    next = xxemul_x86_fast_load(data, width);
    goto finished;
case XXEMUL_FAST_QUICK_JMP: next = fast->immediate & address_mask; goto finished;
case XXEMUL_FAST_QUICK_JCC:
    if (xxemul_x86_pending_condition(emulator, &pending, fast->condition)) next = fast->immediate & address_mask;
    goto finished;
#undef XXEMUL_FAST_JUMP_NEXT
