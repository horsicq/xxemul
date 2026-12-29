/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * Integer instructions whose fast cases need DOS segments or paging. */

#if XXEMUL_DOS_PROTECTED
case XXEMUL_FAST_ADC:
case XXEMUL_FAST_SBB: {
    const uint64_t carry = xxemul_x86_pending_carry(emulator, &pending);
    const int subtract = fast->kind == XXEMUL_FAST_SBB;
    right &= xxemul_x86_size_mask[size];
    result = (subtract ? left - right - carry : left + right + carry) & xxemul_x86_size_mask[size];
    XXEMUL_FAST_PENDING(subtract ? XXEMUL_PENDING_SBB : XXEMUL_PENDING_ADC, left, right, result, size);
    break;
}
case XXEMUL_FAST_INC:
case XXEMUL_FAST_DEC: {
    const int increments = fast->kind == XXEMUL_FAST_INC;
    result = (increments ? left + 1u : left - 1u) & xxemul_x86_size_mask[size];
    if (fast->condition && data != NULL && queued != last && limit - done >= 2u) {
        const xxemul_x86_fast_operation *compare = queued++;
        /* The compare reads exactly the word just written. A store that
         * could change the next instruction has already discarded queued. */
        xxemul_x86_fast_store(data, result, size);
        right = compare->immediate;
        if (compare->condition) XXEMUL_FAST_LOGIC_FLAGS(result & right, size);
        else XXEMUL_FAST_SUB_FLAGS(result, right, (result - right) & xxemul_x86_size_mask[size], size);
        next = (next + compare->length) & ip_mask;
        ++done;
        if (queued != last && limit - done >= 2u &&
            (queued->kind == XXEMUL_FAST_QUICK_JCC || queued->kind == XXEMUL_FAST_QUICK_SPIN_JCC)) {
            const xxemul_x86_fast_operation *branch = queued++;
            fallen = (next + branch->length) & ip_mask;
            next = XXEMUL_FAST_CONDITION(branch->condition) ? branch->immediate & ip_mask : fallen;
            ++done;
            goto branched;
        }
        goto finished;
    }
    right = xxemul_x86_pending_carry(emulator, &pending);
    XXEMUL_FAST_PENDING(increments ? XXEMUL_PENDING_INC : XXEMUL_PENDING_DEC, left, right, result, size);
    break;
}
#endif

case XXEMUL_FAST_POP_MEMORY: {
    const uint64_t sp = gpr[XXEMUL_X86_RSP] & stack_mask, advanced = (sp + fast->stack_size) & stack_mask;
    const uint8_t *stack = xxemul_x86_fast_dos_data(emulator, &view, XXEMUL_X86_SS, sp, fast->stack_size, 0);

    if (stack == NULL) goto stopped;
    /* A POP that refers to ESP uses the value after the pop. */
    if (fast->base == XXEMUL_X86_RSP) address = (address - gpr[XXEMUL_X86_RSP] + advanced) & UINT32_MAX;
    data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, size, 1);
    if (data == NULL && !xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, size, 1, &place)) goto stopped;
    result = xxemul_x86_fast_load(stack, fast->stack_size);
    gpr[XXEMUL_X86_RSP] = advanced;
    if (data != NULL) {
        if (xxemul_x86_block_holds(block, block_code, data)) {
            queued = last;
            block_code = NULL;
        }
        xxemul_x86_fast_store(data, result, size);
    } else xxemul_vga_planar_store(emulator->vga_planar, place, result, size);
    goto finished;
}
case XXEMUL_FAST_STORE_SEGMENT:
    result = emulator->x86.segment[fast->condition];
    break;
case XXEMUL_FAST_LAR: {
    const uint16_t selector = (uint16_t)right;
    const uint32_t index = selector & ~7u;
    const int local = (selector & 4u) != 0u;
    const uint32_t table_limit = local ? emulator->dos_ldtr_limit : emulator->dos_gdtr_limit;
    int valid = 0;

    if (real_mode || (emulator->x86.flags & XXEMUL_X86_FLAG_VM) != 0u) goto stopped;
    if ((selector & ~3u) != 0u && (!local || emulator->dos_ldtr_selector != 0u) && index <= table_limit && table_limit - index >= 7u) {
        const uint8_t cpl = emulator->x86.segment[XXEMUL_X86_CS] & 3u;
        uint32_t linear = (local ? emulator->dos_ldtr_base : emulator->dos_gdtr_base) + index;
        const uint8_t *descriptor;
        uint8_t access, type, dpl;

        if ((linear & 0xfffu) > 0xff8u) goto stopped;
        if (view.paging) {
            /* Reading a descriptor is a supervisor access, even at CPL 3. */
            xxemul_x86_dos_fast_view system = view;
            system.readable = 0x21u;
            if (!xxemul_x86_fast_dos_page(&system, &linear, 0)) goto stopped;
        }
        linear &= view.a20;
        if ((uint64_t)linear + 8u > view.size ||
            (view.planar && linear >= XXEMUL_X86_FAST_GRAPHICS_BASE && linear < XXEMUL_X86_FAST_GRAPHICS_END)) goto stopped;
        descriptor = view.data + linear;
        access = descriptor[5];
        type = access & 0x0fu;
        dpl = (access >> 5u) & 3u;
        valid = ((access & 0x10u) != 0u || type == 1u || type == 2u || type == 3u || type == 9u || type == 11u) &&
                ((access & 0x1cu) == 0x1cu || (cpl <= dpl && (selector & 3u) <= dpl));
        result = ((uint32_t)access << 8u) | (((uint32_t)descriptor[6] & 0xf0u) << 16u);
    } else result = 0u;
    XXEMUL_FAST_FLAGS_NOW();
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_ZF) | (valid ? XXEMUL_X86_FLAG_ZF : 0u);
    if (valid) break;
    goto finished;
}
case XXEMUL_FAST_DOS_BT: {
    const uint8_t bit = (uint8_t)(right & (size * 8u - 1u));

    if (fast->condition) {
        const xxemul_x86_segment_cache *segment = &emulator->dos_segments[fast->segment];
        if (segment->valid) {
            /* The slow path checks the encoded operand before the bit index moves it. */
            if (!xxemul_x86_dos_segment_contains(segment, address, size)) goto stopped;
        } else {
            if (emulator->x86_segmented) goto stopped;
            address &= view.offset;
        }
        if (fast->source != XXEMUL_FAST_NO_REGISTER) {
            const int64_t index = (int64_t)xxemul_sign_extend(right, fast->source_size);
            address += (uint64_t)((index - bit) / 8);
        }
        if (address > (segment->valid ? UINT32_MAX : view.offset)) goto stopped;
        data = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, address, size, 0);
        if (data != NULL) left = xxemul_x86_fast_load(data, size);
        else if (xxemul_x86_fast_dos_screen(emulator, &view, fast->segment, address, size, 0, &place))
            left = xxemul_vga_planar_load(emulator->vga_planar, place, size);
        else goto stopped;
    }
    XXEMUL_FAST_FLAGS_NOW();
    emulator->x86.flags = (emulator->x86.flags & ~XXEMUL_X86_FLAG_CF) | ((left >> bit) & 1u);
    goto finished;
}
