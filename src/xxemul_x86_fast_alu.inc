/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * The cases of the fast paths' switch that work on registers, flags and
 * operands already read: the same for a Windows and a DOS guest. Each one
 * leaves its value in "result" or goes to "finished". The including file says
 * how flags are set: XXEMUL_FAST_ADD_FLAGS, _SUB_FLAGS and _LOGIC_FLAGS replace
 * all status flags, XXEMUL_FAST_FLAGS_NOW() stands before any other use. */

case XXEMUL_FAST_NOP: goto finished;
case XXEMUL_FAST_MOV: result = right; break;
case XXEMUL_FAST_MOVSX: result = xxemul_sign_extend(right, fast->source_size); break;
case XXEMUL_FAST_LEA: result = address; break;
case XXEMUL_FAST_ADD:
    result = (left + right) & xxemul_mask_for_size(size);
    XXEMUL_FAST_ADD_FLAGS(left, right, result, size);
    break;
case XXEMUL_FAST_SUB:
    result = (left - right) & xxemul_mask_for_size(size);
    XXEMUL_FAST_SUB_FLAGS(left, right, result, size);
    break;
case XXEMUL_FAST_CMP:
    XXEMUL_FAST_SUB_FLAGS(left, right, (left - right) & xxemul_mask_for_size(size), size);
    goto finished;
#if !defined(XXEMUL_FAST_DOS_MEMORY_FLAGS)
case XXEMUL_FAST_ADC:
case XXEMUL_FAST_SBB: {
    const uint64_t mask = xxemul_mask_for_size(size), sign = UINT64_C(1) << (size * 8u - 1u);
    uint64_t carry_in;
    int carry_out, overflow;
    XXEMUL_FAST_FLAGS_NOW();
    carry_in = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u;
    right &= mask;
    if (fast->kind == XXEMUL_FAST_ADC) {
        result = (left + right + carry_in) & mask;
        carry_out = result < left || (carry_in != 0u && result == left);
        overflow = ((~(left ^ right) & (left ^ result)) & sign) != 0u;
    } else {
        result = (left - right - carry_in) & mask;
        carry_out = left < right || (carry_in != 0u && left == right);
        overflow = (((left ^ right) & (left ^ result)) & sign) != 0u;
    }
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_AF)) | (carry_out ? XXEMUL_X86_FLAG_CF : 0u) |
                          (overflow ? XXEMUL_X86_FLAG_OF : 0u) | ((left ^ right ^ result) & XXEMUL_X86_FLAG_AF);
    xxemul_x86_set_szp_flags(emulator, result, size);
    break;
}
#endif
case XXEMUL_FAST_AND:
    result = (left & right) & xxemul_mask_for_size(size);
    XXEMUL_FAST_LOGIC_FLAGS(result, size);
    break;
case XXEMUL_FAST_OR:
    result = (left | right) & xxemul_mask_for_size(size);
    XXEMUL_FAST_LOGIC_FLAGS(result, size);
    break;
case XXEMUL_FAST_XOR:
    result = (left ^ right) & xxemul_mask_for_size(size);
    XXEMUL_FAST_LOGIC_FLAGS(result, size);
    break;
case XXEMUL_FAST_TEST:
    XXEMUL_FAST_LOGIC_FLAGS((left & right) & xxemul_mask_for_size(size), size);
    goto finished;
#if !defined(XXEMUL_FAST_DOS_MEMORY_FLAGS)
case XXEMUL_FAST_INC:
case XXEMUL_FAST_DEC: {
    uint64_t carry;
    XXEMUL_FAST_FLAGS_NOW();
    carry = emulator->x86.flags & XXEMUL_X86_FLAG_CF;
    if (fast->kind == XXEMUL_FAST_INC) {
        result = (left + 1u) & xxemul_mask_for_size(size);
        xxemul_x86_set_add_flags(emulator, left, 1u, result, size);
    } else {
        result = (left - 1u) & xxemul_mask_for_size(size);
        xxemul_x86_set_sub_flags(emulator, left, 1u, result, size);
    }
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | carry;
    break;
}
#endif
case XXEMUL_FAST_NOT: result = ~left; break;
case XXEMUL_FAST_NEG:
    result = (UINT64_C(0) - left) & xxemul_mask_for_size(size);
    XXEMUL_FAST_SUB_FLAGS(0u, left, result, size);
    break;
case XXEMUL_FAST_SHL:
case XXEMUL_FAST_SHR:
case XXEMUL_FAST_SAR: {
    const uint64_t mask = xxemul_mask_for_size(size), sign = UINT64_C(1) << (size * 8u - 1u);
    const unsigned bits = size * 8u, count = (unsigned)right & (size == 8u ? 63u : 31u);
    const int negative = (left & sign) != 0u;
    uint64_t carry;
    int overflow = 0;
    if (count == 0u) {
#ifdef XXEMUL_FLAT_OTHER
    zero_shift:
        /* Step skips the write when the count is zero, except for a dword
         * register in long mode, which still clears its high half. */
        if (address_mask == UINT64_MAX && size == 4u && fast->memory == XXEMUL_FAST_MEMORY_NONE)
            gpr[fast->destination] = left;
        goto finished;
#else
        result = left;
        break;
#endif
    }
    XXEMUL_FAST_FLAGS_NOW();
    if (fast->kind == XXEMUL_FAST_SHL) {
        carry = count <= bits ? (left >> (bits - count)) & 1u : 0u;
        result = (left << count) & mask;
        overflow = ((result & sign) != 0u) != (carry != 0u);
    } else if (fast->kind == XXEMUL_FAST_SHR) {
        carry = (left >> (count - 1u)) & 1u;
        result = left >> count;
        overflow = negative;
    } else {
        const uint64_t flip = negative ? UINT64_MAX : UINT64_C(0), wide = negative ? left | ~mask : left;
        carry = (((wide ^ flip) >> (count - 1u)) ^ flip) & 1u;
        result = (((wide ^ flip) >> count) ^ flip) & mask;
    }
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | (carry ? XXEMUL_X86_FLAG_CF : 0u);
    xxemul_x86_set_szp_flags(emulator, result, size);
    if (count == 1u) emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | (overflow ? XXEMUL_X86_FLAG_OF : 0u);
    break;
}
case XXEMUL_FAST_ROL:
case XXEMUL_FAST_ROR: {
    const uint64_t sign = UINT64_C(1) << (size * 8u - 1u);
    const unsigned bits = size * 8u, count = ((unsigned)right & (size == 8u ? 63u : 31u)) % bits;
    int carry, overflow;
    if (count == 0u) {
#ifdef XXEMUL_FLAT_OTHER
        goto zero_shift;
#else
        result = left;
        break;
#endif
    }
    XXEMUL_FAST_FLAGS_NOW();
    if (fast->kind == XXEMUL_FAST_ROL) {
        result = ((left << count) | (left >> (bits - count))) & xxemul_mask_for_size(size);
        carry = (int)(result & 1u);
        overflow = ((result & sign) != 0u) != carry;
    } else {
        result = ((left >> count) | (left << (bits - count))) & xxemul_mask_for_size(size);
        carry = (result & sign) != 0u;
        overflow = carry != ((result & (sign >> 1u)) != 0u);
    }
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | (carry ? XXEMUL_X86_FLAG_CF : 0u);
    if (count == 1u) emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | (overflow ? XXEMUL_X86_FLAG_OF : 0u);
    break;
}
case XXEMUL_FAST_RCL:
case XXEMUL_FAST_RCR: {
    const uint64_t sign = UINT64_C(1) << (size * 8u - 1u);
    const unsigned bits = size * 8u, count = ((unsigned)right & (size == 8u ? 63u : 31u)) % (bits + 1u);
    uint64_t carry, carry_in;
    unsigned back;
#ifdef XXEMUL_FLAT_OTHER
    if (count == 0u) goto zero_shift;
#else
    result = left;
    if (count == 0u) break;
#endif
    XXEMUL_FAST_FLAGS_NOW();
    carry_in = (emulator->x86.flags & XXEMUL_X86_FLAG_CF) != 0u;
    back = bits - count;
    /* Across the carry bit, the wrapped part travels one bit farther. */
    if (fast->kind == XXEMUL_FAST_RCL) {
        carry = (left >> back) & 1u;
        result = ((left << count) | (carry_in << (count - 1u)) | ((left >> back) >> 1u)) & xxemul_mask_for_size(size);
    } else {
        carry = (left >> (count - 1u)) & 1u;
        result = ((left >> count) | (carry_in << back) | ((left << back) << 1u)) & xxemul_mask_for_size(size);
    }
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | (carry ? XXEMUL_X86_FLAG_CF : 0u);
    if (count == 1u) {
        const int second = fast->kind == XXEMUL_FAST_RCL ? carry != 0u : (result & (sign >> 1u)) != 0u;
        emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_OF) | (((result & sign) != 0u) != second ? XXEMUL_X86_FLAG_OF : 0u);
    }
    break;
}
case XXEMUL_FAST_DIV:
case XXEMUL_FAST_IDIV: {
    const uint8_t operand = fast->source_size;
    const uint64_t mask = xxemul_mask_for_size(operand), low = gpr[XXEMUL_X86_RAX], high = gpr[XXEMUL_X86_RDX];
    uint64_t quotient, remainder;
    uint64_t dividend;
    if (operand == 8u) {
        if (!xxemul_x86_divide_wide(high, low, right, fast->kind == XXEMUL_FAST_IDIV, &quotient, &remainder)) goto stopped;
        gpr[XXEMUL_X86_RAX] = quotient;
        gpr[XXEMUL_X86_RDX] = remainder;
        goto finished;
    }
    dividend = operand == 1u ? low & UINT16_MAX : ((high & mask) << (operand * 8u)) | (low & mask);
    right &= mask;
    if (right == 0u) goto stopped; /* a divide error */
    if (fast->kind == XXEMUL_FAST_DIV) {
        quotient = dividend / right;
        remainder = dividend % right;
        if (quotient > mask) goto stopped;
    } else {
        const int64_t numerator = (int64_t)xxemul_sign_extend(dividend, (uint8_t)(operand * 2u)), divisor = (int64_t)xxemul_sign_extend(right, operand);
        const int64_t bound = INT64_C(1) << (operand * 8u - 1u);
        int64_t signed_quotient;
        if (numerator == INT64_MIN && divisor == -1) goto stopped;
        signed_quotient = numerator / divisor;
        if (signed_quotient < -bound || signed_quotient >= bound) goto stopped;
        quotient = (uint64_t)signed_quotient & mask;
        remainder = (uint64_t)(numerator % divisor) & mask;
    }
    if (operand == 1u) {
        xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], quotient | (remainder << 8u), 2u, 0u, address_mask);
    } else {
        xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RAX], quotient, operand, 0u, address_mask);
        xxemul_x86_fast_set_register(&gpr[XXEMUL_X86_RDX], remainder, operand, 0u, address_mask);
    }
    goto finished;
}
case XXEMUL_FAST_IMUL_IMMEDIATE: left = fast->immediate; /* fall through */
case XXEMUL_FAST_IMUL: {
    int overflow;
    result = xxemul_x86_fast_signed_product(left, right, size, &overflow);
    XXEMUL_FAST_FLAGS_NOW();
    emulator->x86.flags = (emulator->x86.flags & ~(XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF)) | (overflow ? XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_OF : 0u);
    break;
}
case XXEMUL_FAST_MUL_WIDE:
case XXEMUL_FAST_IMUL_WIDE:
    XXEMUL_FAST_FLAGS_NOW();
    xxemul_x86_fast_wide_product(emulator, right, fast->source_size, fast->kind == XXEMUL_FAST_IMUL_WIDE, address_mask);
    goto finished;
case XXEMUL_FAST_SET: result = (uint64_t)XXEMUL_FAST_CONDITION(fast->condition); break;
case XXEMUL_FAST_CMOV: result = XXEMUL_FAST_CONDITION(fast->condition) ? right : left; break;
case XXEMUL_FAST_XCHG:
    xxemul_x86_fast_set_register(&gpr[fast->source], left, size, fast->source_shift, address_mask);
    result = right;
    break;
case XXEMUL_FAST_BSWAP: {
    uint8_t i;
    result = 0u;
    for (i = 0u; i < size; ++i) result = (result << 8u) | ((left >> (i * 8u)) & 0xffu);
    break;
}
case XXEMUL_FAST_CDQ: result = (right >> (size * 8u - 1u)) != 0u ? UINT64_MAX : UINT64_C(0); break;
case XXEMUL_FAST_CLC: XXEMUL_FAST_FLAGS_NOW(); emulator->x86.flags &= ~XXEMUL_X86_FLAG_CF; goto finished;
case XXEMUL_FAST_STC: XXEMUL_FAST_FLAGS_NOW(); emulator->x86.flags |= XXEMUL_X86_FLAG_CF; goto finished;
case XXEMUL_FAST_CMC: XXEMUL_FAST_FLAGS_NOW(); emulator->x86.flags ^= XXEMUL_X86_FLAG_CF; goto finished;
case XXEMUL_FAST_CLD: emulator->x86.flags &= ~XXEMUL_X86_FLAG_DF; goto finished;
case XXEMUL_FAST_STD: emulator->x86.flags |= XXEMUL_X86_FLAG_DF; goto finished;
