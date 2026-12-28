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
case XXEMUL_FAST_QUICK_PARTIAL_LOAD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, fast->source_size, 0x66u);
    if (data == NULL) goto stopped;
    xxemul_x86_fast_set_register(&gpr[fast->destination], xxemul_x86_fast_load(data, fast->source_size), size,
                                 fast->destination_shift, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_NOT:
    gpr[fast->destination] = ~gpr[fast->destination] & xxemul_x86_size_mask[size];
    goto finished;
case XXEMUL_FAST_QUICK_XCHG:
    left = gpr[fast->destination];
    gpr[fast->destination] = gpr[fast->source] & xxemul_x86_size_mask[size];
    gpr[fast->source] = left & xxemul_x86_size_mask[size];
    goto finished;
case XXEMUL_FAST_QUICK_ROTATE: {
    const unsigned count = (unsigned)fast->immediate;
    const uint64_t value = gpr[fast->destination];
    uint64_t flags;
    if (size == 4u) {
        const uint32_t word = (uint32_t)value;
        result = (word >> count) | (word << (32u - count));
    } else result = (value >> count) | (value << (64u - count));
    xxemul_x86_settle_flags(emulator, &pending);
    flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | ((result >> fast->source_shift) & 1u);
    if (fast->condition != 255u) {
        const uint64_t overflow = (result >> (size * 8u - 1u)) ^ (result >> fast->condition);
        flags = (flags & ~XXEMUL_X86_FLAG_OF) | ((overflow & 1u) * XXEMUL_X86_FLAG_OF);
    }
    emulator->x86.flags = flags;
    gpr[fast->destination] = result;
    goto finished;
}
case XXEMUL_FAST_QUICK_PARTIAL_MOVE:
    xxemul_x86_fast_set_register(&gpr[fast->destination], gpr[fast->source] & xxemul_x86_size_mask[fast->source_size], size, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_PARTIAL_CONSTANT:
    xxemul_x86_fast_set_register(&gpr[fast->destination], fast->immediate, size, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_SHL_CONSTANT:
case XXEMUL_FAST_QUICK_SHR_CONSTANT:
case XXEMUL_FAST_QUICK_SAR_CONSTANT:
case XXEMUL_FAST_QUICK_SHL_REGISTER:
case XXEMUL_FAST_QUICK_SHR_REGISTER:
case XXEMUL_FAST_QUICK_SAR_REGISTER: {
    const unsigned count = (unsigned)(fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : gpr[fast->source]) & (size * 8u - 1u);
    const uint64_t mask = xxemul_x86_size_mask[size];
    const unsigned sign_bit = size * 8u - 1u;
    left = gpr[fast->destination] & mask;
    result = left;
    if (count != 0u) {
        uint64_t carry, overflow = 0u;
        if (fast->kind == XXEMUL_FAST_QUICK_SHL_CONSTANT || fast->kind == XXEMUL_FAST_QUICK_SHL_REGISTER) {
            carry = (left >> (sign_bit + 1u - count)) & 1u;
            result = (left << count) & mask;
            overflow = (result >> sign_bit) ^ carry;
        } else {
            carry = (left >> (count - 1u)) & 1u;
            if (fast->kind == XXEMUL_FAST_QUICK_SAR_CONSTANT || fast->kind == XXEMUL_FAST_QUICK_SAR_REGISTER) {
                const uint64_t sign_fill = UINT64_C(0) - (left >> sign_bit);
                result = (((left ^ (sign_fill & mask)) >> count) ^ sign_fill) & mask;
            } else {
                result = left >> count;
                overflow = left >> sign_bit;
            }
        }
        xxemul_x86_settle_flags(emulator, &pending);
        emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | carry;
        xxemul_x86_set_szp_flags(emulator, result, size);
        if (count == 1u)
            emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | (overflow * XXEMUL_X86_FLAG_OF);
    }
    if (width == 8u || count != 0u) gpr[fast->destination] = result;
    goto finished;
}
case XXEMUL_FAST_QUICK_IMUL_4:
case XXEMUL_FAST_QUICK_IMUL_IMMEDIATE_4: {
    const uint64_t factor = fast->kind == XXEMUL_FAST_QUICK_IMUL_4 ? gpr[fast->destination] : fast->immediate;
    const int64_t product = (int64_t)(int32_t)factor * (int32_t)gpr[fast->source];
    const uint64_t bits = XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~bits) | (product < INT32_MIN || product > INT32_MAX ? bits : 0u);
    gpr[fast->destination] = (uint32_t)product;
    goto finished;
}
case XXEMUL_FAST_QUICK_MUL_WIDE_4: {
    const uint64_t product = (uint64_t)(uint32_t)gpr[XXEMUL_X86_RAX] * (uint32_t)gpr[fast->source];
    const uint64_t flags = XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~flags) | ((product >> 32u) != 0u ? flags : 0u);
    gpr[XXEMUL_X86_RAX] = (uint32_t)product;
    gpr[XXEMUL_X86_RDX] = product >> 32u;
    goto finished;
}
case XXEMUL_FAST_QUICK_PUSH_LOAD:
case XXEMUL_FAST_QUICK_FLAT_PUSH_CONSTANT:
    right = fast->immediate;
    if (fast->kind == XXEMUL_FAST_QUICK_PUSH_LOAD) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x66u);
        if (data == NULL) goto stopped;
        right = xxemul_x86_fast_load(data, width);
    }
    address = (gpr[XXEMUL_X86_RSP] - width) & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x44u);
    if (data == NULL) goto stopped;
    xxemul_x86_fast_store(data, right, width);
    gpr[XXEMUL_X86_RSP] = address;
    if (xxemul_x86_block_overlaps(block, here, data, width)) last = fast + 1;
    goto finished;
case XXEMUL_FAST_QUICK_DIV_4: {
    const uint32_t divisor = (uint32_t)gpr[fast->source];
    const uint32_t high = (uint32_t)gpr[XXEMUL_X86_RDX];
    const uint32_t low = (uint32_t)gpr[XXEMUL_X86_RAX];
    /* A quotient overflow or zero divisor belongs to step. */
    if (high >= divisor) goto stopped;
    if (high == 0u) {
        gpr[XXEMUL_X86_RAX] = low / divisor;
        gpr[XXEMUL_X86_RDX] = low % divisor;
    } else {
        const uint64_t dividend = ((uint64_t)high << 32u) | low;
        gpr[XXEMUL_X86_RAX] = dividend / divisor;
        gpr[XXEMUL_X86_RDX] = dividend % divisor;
    }
    goto finished;
}
case XXEMUL_FAST_QUICK_SHLD_4:
case XXEMUL_FAST_QUICK_SHRD_4: {
    const uint32_t a = (uint32_t)gpr[fast->destination], b = (uint32_t)gpr[fast->source];
    const unsigned count = (unsigned)(fast->condition ? gpr[XXEMUL_X86_RCX] : fast->immediate) & 31u;
    uint32_t shifted, carry;
    if (!count) {
        if (width == 8u) gpr[fast->destination] = a;
        goto finished;
    }
    if (fast->kind == XXEMUL_FAST_QUICK_SHLD_4) {
        shifted = (a << count) | (b >> (32u - count));
        carry = a >> (32u - count);
    } else {
        shifted = (a >> count) | (b << (32u - count));
        carry = a >> (count - 1u);
    }
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF)) |
                          (carry & 1u) | (count == 1u && ((a ^ shifted) >> 31u) ? XXEMUL_X86_FLAG_OF : 0u);
    xxemul_x86_set_szp_flags(emulator, shifted, 4u);
    gpr[fast->destination] = shifted;
    goto finished;
}
case XXEMUL_FAST_QUICK_MOVE_PAIR:
    gpr[fast->destination] = gpr[fast->source] & xxemul_x86_size_mask[fast->source_size];
    if (fast + 1 == last) goto finished;
    ++fast;
    /* fall through */
case XXEMUL_FAST_QUICK_MOVE:
quick_move:
    gpr[fast->destination] = gpr[fast->source] & xxemul_x86_size_mask[fast->source_size];
    goto finished;
case XXEMUL_FAST_QUICK_MOVE_SUB:
    gpr[fast->destination] = gpr[fast->source] & xxemul_x86_size_mask[fast->source_size];
    if (fast + 1 == last) goto finished;
    ++fast;
    size = fast->size;
    goto quick_sub;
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
case XXEMUL_FAST_QUICK_LOAD_PAIR_4:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 4u, 0x66u);
    if (data == NULL) goto stopped;
    gpr[fast->destination] = xxemul_x86_fast_load(data, 4u);
    if (fast + 1 == last) goto finished;
    ++fast;
    /* fall through */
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
case XXEMUL_FAST_QUICK_STORE_IMMEDIATE_1:
case XXEMUL_FAST_QUICK_STORE_ADD:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, 1u, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, fast->immediate, 1u);
    if (fast->kind == XXEMUL_FAST_QUICK_STORE_ADD && fast + 1 != last) {
        ++fast;
        size = fast->size;
        goto quick_add;
    }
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
case XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT:
quick_add:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = gpr[fast->source] & xxemul_x86_size_mask[size];
    result = (left + right) & xxemul_x86_size_mask[size];
    gpr[fast->destination] = result;
    if (fast->kind == XXEMUL_FAST_QUICK_ADD_CMP_CONSTANT && fast + 1 != last) {
        /* The non-faulting compare replaces all of the add's status flags. */
        ++fast;
        size = fast->size;
        goto quick_cmp_constant;
    }
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size);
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
case XXEMUL_FAST_QUICK_SBB:
case XXEMUL_FAST_QUICK_SBB_CONSTANT:
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = fast->kind == XXEMUL_FAST_QUICK_SBB ? gpr[fast->source] & xxemul_x86_size_mask[size] : fast->immediate;
    result = (left - right - xxemul_x86_pending_carry(emulator, &pending)) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SBB, left, right, result, size);
    gpr[fast->destination] = result;
    goto finished;
case XXEMUL_FAST_QUICK_SET:
quick_set:
    result = (uint64_t)xxemul_x86_pending_condition(emulator, &pending, fast->condition);
    xxemul_x86_fast_set_register(&gpr[fast->destination], result, 1u, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_SUB:
quick_sub:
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
quick_cmp_constant:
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
case XXEMUL_FAST_QUICK_TEST_HIGH_CONSTANT:
    result = (gpr[fast->destination] >> 8u) & fast->immediate;
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, 1u);
    XXEMUL_FAST_JUMP_NEXT();
    goto finished;
case XXEMUL_FAST_QUICK_CMP_LOAD:
case XXEMUL_FAST_QUICK_CMP_LOAD_SET:
    data = XXEMUL_FLAT_DATA(emulator, view, xxemul_x86_quick_address(gpr, fast) & address_mask, size, 0x66u);
    if (data == NULL) goto stopped;
    left = gpr[fast->destination] & xxemul_x86_size_mask[size];
    right = xxemul_x86_fast_load(data, size);
    result = (left - right) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
    if (fast->kind == XXEMUL_FAST_QUICK_CMP_LOAD_SET && fast + 1 != last) {
        ++fast;
        goto quick_set;
    }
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
case XXEMUL_FAST_QUICK_PUSH_PAIR:
case XXEMUL_FAST_QUICK_PUSH_MOVE:
quick_push_register:
    result = gpr[fast->source];
quick_push:
    address = (gpr[XXEMUL_X86_RSP] - width) & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x44u);
    if (data == NULL) goto stopped;
    if (xxemul_x86_block_holds(block, here, data)) last = fast + 1;
    xxemul_x86_fast_store(data, result, width);
    gpr[XXEMUL_X86_RSP] = address;
    if (fast + 1 != last) {
        if (fast->kind == XXEMUL_FAST_QUICK_PUSH_PAIR) {
            ++fast;
            goto quick_push_register;
        }
        if (fast->kind == XXEMUL_FAST_QUICK_PUSH_MOVE) {
            ++fast;
            goto quick_move;
        }
    }
    goto finished;
case XXEMUL_FAST_QUICK_POP:
case XXEMUL_FAST_QUICK_POP_PAIR:
case XXEMUL_FAST_QUICK_POP_RET:
quick_pop:
    address = gpr[XXEMUL_X86_RSP] & address_mask;
    data = XXEMUL_FLAT_DATA(emulator, view, address, width, 0x66u);
    if (data == NULL) goto stopped;
    gpr[XXEMUL_X86_RSP] = (address + width) & address_mask;
    gpr[fast->destination] = xxemul_x86_fast_load(data, width); /* last: it may be the stack pointer */
    if (fast + 1 != last) {
        if (fast->kind == XXEMUL_FAST_QUICK_POP_PAIR) {
            ++fast;
            goto quick_pop;
        }
        if (fast->kind == XXEMUL_FAST_QUICK_POP_RET) {
            ++fast;
            goto quick_ret;
        }
    }
    goto finished;
case XXEMUL_FAST_QUICK_RET:
quick_ret:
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
