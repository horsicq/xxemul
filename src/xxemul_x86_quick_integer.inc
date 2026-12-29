/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */

#if XXEMUL_FLAT_WINDOWS
#define XXEMUL_INTEGER_DATA(address, bytes, access) xxemul_x86_fast_windows_stack_data(emulator, view, address, bytes, access)
#else
#define XXEMUL_INTEGER_DATA(address, bytes, access) XXEMUL_FLAT_DATA(emulator, view, address, bytes, access)
#endif

case XXEMUL_FAST_QUICK_IMUL:
case XXEMUL_FAST_QUICK_IMUL_SAR_4: {
    int overflow;
    const int flags_dead = fast->stack_size != 0u && fast->stack_size < last - fast;
    left = fast->condition != 0u ? fast->immediate : gpr[fast->destination];
    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, 0x66u);
        if (data == NULL) goto stopped;
        right = xxemul_x86_fast_load(data, size);
    } else right = gpr[fast->source];
    if (size == 4u) {
        const int64_t product = (int64_t)(int32_t)left * (int32_t)right;
        overflow = product < INT32_MIN || product > INT32_MAX;
        result = (uint32_t)product;
    } else result = xxemul_x86_fast_signed_product(left, right, size, &overflow);
    if (fast->kind == XXEMUL_FAST_QUICK_IMUL_SAR_4 && fast + 1 != last) {
        const unsigned count = (unsigned)fast[1].immediate & 31u;
        const uint32_t value = (uint32_t)result;
        const uint32_t fill = UINT32_C(0) - (value >> 31u);
        ++fast;
        result = ((value ^ fill) >> count) ^ fill;
        if (!flags_dead) {
            const uint64_t carry = (value >> (count - 1u)) & 1u;
            const uint64_t flags = xxemul_x86_pending_shift_flags(emulator, &pending, 0) | carry |
                                   (count != 1u && overflow ? XXEMUL_X86_FLAG_OF : 0u);
            XXEMUL_FAST_PENDING(XXEMUL_PENDING_SHIFT, flags, 0u, result, 4u);
        }
        gpr[fast->destination] = result;
        goto finished;
    }
    if (!flags_dead) {
        const uint64_t bits = XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF;
        xxemul_x86_settle_flags(emulator, &pending);
        emulator->x86.flags = (emulator->x86.flags & ~bits) | (overflow ? bits : 0u);
    }
    xxemul_x86_fast_set_register(&gpr[fast->destination], result, size, 0u, address_mask);
    goto finished;
}
case XXEMUL_FAST_QUICK_SHIFT: {
    const unsigned bits = size * 8u;
    const unsigned count = (unsigned)(fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : gpr[fast->source]) & (size == 8u ? 63u : 31u);
    const uint64_t mask = xxemul_x86_size_mask[size];
    uint64_t carry, overflow;
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, 0x44u);
        if (data == NULL) goto stopped;
        left = xxemul_x86_fast_load(data, size);
    } else left = (gpr[fast->destination] >> fast->destination_shift) & mask;
    if (count == 0u) {
        if (width == 8u && size == 4u && data == NULL) gpr[fast->destination] = left;
        goto finished;
    }
    if (fast->condition == XXEMUL_FAST_SHL) {
        result = (left << count) & mask;
        carry = count <= bits ? (left >> (bits - count)) & 1u : 0u;
        overflow = (result >> (bits - 1u)) ^ carry;
    } else if (fast->condition == XXEMUL_FAST_SHR) {
        result = left >> count;
        carry = (left >> (count - 1u)) & 1u;
        overflow = left >> (bits - 1u);
    } else {
        const uint64_t fill = UINT64_C(0) - (left >> (bits - 1u));
        const uint64_t positive = left ^ (fill & mask);
        result = ((positive >> count) ^ fill) & mask;
        carry = ((positive >> (count - 1u)) ^ fill) & 1u;
        overflow = 0u;
    }
    if (fast->stack_size == 0u || fast->stack_size >= last - fast) {
        const uint64_t flags = xxemul_x86_pending_shift_flags(emulator, &pending, count != 1u) | carry |
                               (count == 1u ? overflow * XXEMUL_X86_FLAG_OF : 0u);
        XXEMUL_FAST_PENDING(XXEMUL_PENDING_SHIFT, flags, 0u, result, size);
    }
    goto quick_integer_write;
}
case XXEMUL_FAST_QUICK_RMW_ADD_4:
    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
    data = XXEMUL_INTEGER_DATA(address, 4u, 0x44u);
    if (data == NULL) goto stopped;
    left = xxemul_x86_fast_load(data, 4u);
    right = (uint32_t)(fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : gpr[fast->source]);
    result = (uint32_t)(left + right);
    XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, 4u);
    xxemul_x86_fast_store(data, result, 4u);
    if (xxemul_x86_block_overlaps(block, here, data, 4u)) last = fast + 1;
    goto finished;
case XXEMUL_FAST_QUICK_RMW_INC_DEC_4: {
    const int increment = fast->condition == XXEMUL_FAST_INC;
    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
    data = XXEMUL_INTEGER_DATA(address, 4u, 0x44u);
    if (data == NULL) goto stopped;
    left = xxemul_x86_fast_load(data, 4u);
    right = xxemul_x86_pending_carry(emulator, &pending);
    result = increment ? (uint32_t)(left + 1u) : (uint32_t)(left - 1u);
    XXEMUL_FAST_PENDING(increment ? XXEMUL_PENDING_INC : XXEMUL_PENDING_DEC, left, right, result, 4u);
    xxemul_x86_fast_store(data, result, 4u);
    if (xxemul_x86_block_overlaps(block, here, data, 4u)) last = fast + 1;
    else if (fast + 1 != last && fast[1].kind == XXEMUL_FAST_QUICK_JCC && (fast[1].condition >> 1u) == 2u) {
        ++fast;
        if ((unsigned)(result == 0u) ^ (fast->condition & 1u)) goto branch_taken;
    }
    goto finished;
}
case XXEMUL_FAST_QUICK_INTEGER_ALU: {
    const uint64_t mask = xxemul_x86_size_mask[size];
    const unsigned op = fast->condition;
    const int compare = op == XXEMUL_FAST_CMP || op == XXEMUL_FAST_TEST;
    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, 0x66u);
        if (data == NULL) goto stopped;
        right = xxemul_x86_fast_load(data, size);
        data = NULL;
    } else if (fast->source == XXEMUL_FAST_NO_REGISTER) right = fast->immediate & mask;
    else right = (gpr[fast->source] >> fast->source_shift) & mask;
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, compare ? 0x66u : 0x44u);
        if (data == NULL) goto stopped;
        left = xxemul_x86_fast_load(data, size);
    } else left = (gpr[fast->destination] >> fast->destination_shift) & mask;
    switch (op) {
        case XXEMUL_FAST_ADD:
            result = (left + right) & mask;
            XXEMUL_FAST_PENDING(XXEMUL_PENDING_ADD, left, right, result, size);
            break;
        case XXEMUL_FAST_SUB: case XXEMUL_FAST_CMP:
            result = (left - right) & mask;
            XXEMUL_FAST_PENDING(XXEMUL_PENDING_SUB, left, right, result, size);
            break;
        case XXEMUL_FAST_ADC: case XXEMUL_FAST_SBB: {
            const uint64_t carry = xxemul_x86_pending_carry(emulator, &pending);
            result = (op == XXEMUL_FAST_ADC ? left + right + carry : left - right - carry) & mask;
            XXEMUL_FAST_PENDING(op == XXEMUL_FAST_ADC ? XXEMUL_PENDING_ADC : XXEMUL_PENDING_SBB, left, right, result, size);
            break;
        }
        case XXEMUL_FAST_INC: case XXEMUL_FAST_DEC:
            result = (op == XXEMUL_FAST_INC ? left + 1u : left - 1u) & mask;
            right = xxemul_x86_pending_carry(emulator, &pending);
            XXEMUL_FAST_PENDING(op == XXEMUL_FAST_INC ? XXEMUL_PENDING_INC : XXEMUL_PENDING_DEC, left, right, result, size);
            break;
        default:
            result = op == XXEMUL_FAST_OR ? left | right : op == XXEMUL_FAST_XOR ? left ^ right : left & right;
            XXEMUL_FAST_PENDING(XXEMUL_PENDING_LOGIC, 0u, 0u, result, size);
            break;
    }
    if (compare) {
        XXEMUL_FAST_JUMP_NEXT();
        goto finished;
    }
    if (data != NULL && (op == XXEMUL_FAST_INC || op == XXEMUL_FAST_DEC)) {
        xxemul_x86_fast_store(data, result, size);
        if (xxemul_x86_block_overlaps(block, here, data, size)) last = fast + 1;
        else XXEMUL_FAST_JUMP_NEXT();
        goto finished;
    }
    goto quick_integer_write;
}
case XXEMUL_FAST_QUICK_STORE_IMMEDIATE:
case XXEMUL_FAST_QUICK_STORE_HIGH_BYTE:
    address = xxemul_x86_quick_address(gpr, fast) & address_mask;
    data = XXEMUL_INTEGER_DATA(address, size, 0x44u);
    if (data == NULL) goto stopped;
    result = fast->kind == XXEMUL_FAST_QUICK_STORE_IMMEDIATE ? fast->immediate : gpr[fast->source] >> 8u;
    goto quick_integer_write;
case XXEMUL_FAST_QUICK_ROTATE_OTHER: {
    const unsigned bits = size * 8u;
    const unsigned count = (unsigned)(fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : gpr[fast->source]) & (bits - 1u);
    const uint64_t mask = xxemul_x86_size_mask[size];
    uint64_t carry, overflow;
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, 0x44u);
        if (data == NULL) goto stopped;
        left = xxemul_x86_fast_load(data, size);
    } else left = (gpr[fast->destination] >> fast->destination_shift) & mask;
    if (count == 0u) {
        if (width == 8u && size == 4u && data == NULL) gpr[fast->destination] = left;
        goto finished;
    }
    if (fast->condition != 0u) {
        result = ((left >> count) | (left << (bits - count))) & mask;
        carry = result >> (bits - 1u);
        overflow = carry ^ ((result >> (bits - 2u)) & 1u);
    } else {
        result = ((left << count) | (left >> (bits - count))) & mask;
        carry = result & 1u;
        overflow = carry ^ (result >> (bits - 1u));
    }
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | carry;
    if (count == 1u) emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | (overflow * XXEMUL_X86_FLAG_OF);
    goto quick_integer_write;
}
case XXEMUL_FAST_QUICK_XCHG_OTHER:
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, 0x44u);
        if (data == NULL) goto stopped;
        left = xxemul_x86_fast_load(data, size);
    } else left = gpr[fast->destination] >> fast->destination_shift;
    result = gpr[fast->source] >> fast->source_shift;
    xxemul_x86_fast_set_register(&gpr[fast->source], left, size, fast->source_shift, address_mask);
    goto quick_integer_write;
case XXEMUL_FAST_QUICK_BSWAP:
    result = gpr[fast->destination];
    result = ((result & UINT64_C(0x00ff00ff00ff00ff)) << 8u) | ((result >> 8u) & UINT64_C(0x00ff00ff00ff00ff));
    result = ((result & UINT64_C(0x0000ffff0000ffff)) << 16u) | ((result >> 16u) & UINT64_C(0x0000ffff0000ffff));
    gpr[fast->destination] = size == 4u ? (uint32_t)result : (result << 32u) | (result >> 32u);
    goto finished;
case XXEMUL_FAST_QUICK_BT:
    right = fast->source == XXEMUL_FAST_NO_REGISTER ? fast->immediate : gpr[fast->source] & xxemul_x86_size_mask[size];
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        address = xxemul_x86_quick_address(gpr, fast);
        if (fast->source != XXEMUL_FAST_NO_REGISTER) {
            const uint64_t offset = (right >> 3u) & ~(uint64_t)(size - 1u);
            const uint64_t sign = UINT64_C(1) << (size * 8u - 4u);
            address += (offset ^ sign) - sign;
        }
        data = XXEMUL_INTEGER_DATA(address & address_mask, size, 0x66u);
        if (data == NULL) goto stopped;
        left = xxemul_x86_fast_load(data, size);
    } else left = gpr[fast->destination];
    xxemul_x86_settle_flags(emulator, &pending);
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | ((left >> (right & (size * 8u - 1u))) & 1u);
    goto finished;
case XXEMUL_FAST_QUICK_CMOV:
    if (fast->memory == XXEMUL_FAST_MEMORY_SOURCE) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, size, 0x66u);
        if (data == NULL) goto stopped;
        right = xxemul_x86_fast_load(data, size);
    } else right = gpr[fast->source];
    result = xxemul_x86_pending_condition(emulator, &pending, fast->condition) ? right : gpr[fast->destination];
    xxemul_x86_fast_set_register(&gpr[fast->destination], result, size, 0u, address_mask);
    goto finished;
case XXEMUL_FAST_QUICK_SET_OTHER:
    if (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION) {
        address = xxemul_x86_quick_address(gpr, fast) & address_mask;
        data = XXEMUL_INTEGER_DATA(address, 1u, 0x44u);
        if (data == NULL) goto stopped;
    }
    result = (uint64_t)xxemul_x86_pending_condition(emulator, &pending, fast->condition);
quick_integer_write:
    if (data != NULL) {
        xxemul_x86_fast_store(data, result, size);
        if (xxemul_x86_block_overlaps(block, here, data, size)) last = fast + 1;
    } else xxemul_x86_fast_set_register(&gpr[fast->destination], result, size, fast->destination_shift, address_mask);
    goto finished;

#undef XXEMUL_INTEGER_DATA
