/* Windows ARM uses image-relative C++ metadata even when pointers are
 * 32 bits. The catch object displacement is relative to the parent
 * function's incoming SP. Catch and cleanup funclets inherit its registers. */
static xxemul_status win_seh_cxx_arm_fh4(xxemul_windows *process, win_seh_frame *frame);

static int win_seh_cxx_arm_api(xxemul_windows *process, int compressed, xxemul_status *status)
{
    const uint64_t *gpr = process->emulator->arm.gpr;
    const uint8_t width = win_word_size(process->emulator);
    const uint32_t mask = width == 4u ? ~UINT32_C(1) : UINT32_MAX;
    /* ARM32 adds four bytes per handler as padding at the end of the
     * array. ARM64 stores the parent displacement in each entry. */
    const unsigned handler_words = width == 4u ? 4u : 5u;
    uint32_t function[10], rva, begin = 0u;
    int32_t low = -1, high = INT32_MAX;
    unsigned budget = WIN_CXX_MAX_ENTRIES;
    if (!process->seh_depth) return 0;
    win_seh_frame *frame = win_seh_frame_at(process, process->seh_depth - 1u);
    if (frame->call_kind != WIN_SEH_CALL_FRAME || gpr[0] != frame->record || gpr[1] != frame->establisher_frame ||
        gpr[2] != frame->context || gpr[3] != frame->dispatcher || !frame->handler_data) return 0;
    if (compressed) {
        *status = win_seh_cxx_arm_fh4(process, frame);
        return 1;
    }

    win_seh_cxx_state *state = &frame->cxx;
    memset(state, 0, sizeof(*state));
    state->active = state->wide = 1u;
    state->image_base = frame->image_base;
    state->frame_pointer = frame->next_walk_arm.sp;
    *status = XXEMUL_STATUS_INVALID_IMAGE;
    if (!win_seh_cxx64_words(process, frame->handler_data, &rva, 1u) || !rva ||
        !win_seh_cxx64_words(process, frame->image_base + rva, function, 10u) ||
        (function[0] & 0x1fffffffu) < 0x19930520u || (function[0] & 0x1fffffffu) > 0x19930522u ||
        function[1] > WIN_CXX_MAX_ENTRIES || function[3] > WIN_CXX_MAX_ENTRIES || function[5] > WIN_CXX_MAX_ENTRIES)
        return 1;

    state->max_state = (int32_t)function[1];
    state->unwind_map = frame->image_base + function[2];
    state->is_cxx = (uint8_t)win_seh_cxx64_is_cxx(frame);
    if (state->is_cxx) {
        state->object = frame->information[1];
        state->throw_info = frame->information[2];
        state->throw_base = frame->information[3];
    } else if (frame->code != 0x80000026u && (function[0] & 0x1fffffffu) >= 0x19930522u && (function[9] & 1u)) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }

    if (frame->cxx_level_state) state->level = frame->cxx_level;
    else if (!win_seh_cxx64_state(process, frame, frame->control_pc, function[5], frame->image_base + function[6], &state->level))
        return 1;
    if (state->level < -1 || state->level >= state->max_state) return 1;
    if (frame->function_entry && !win_seh_cxx64_words(process, frame->function_entry, &begin, 1u)) return 1;

    /* A catch funclet's own table entry names its parent's FuncInfo. Use
     * only the try blocks within that catch until the SEH walker reaches
     * the synthetic return and switches back to the suspended parent. */
    for (unsigned i = 0u; begin && i < function[3]; ++i) {
        uint32_t block[5];
        if (!win_seh_cxx64_words(process, frame->image_base + function[4] + i * 20u, block, 5u) || block[3] > budget) return 1;
        budget -= block[3];
        for (unsigned j = 0u; j < block[3]; ++j) {
            uint32_t handler[5];
            if (!win_seh_cxx64_words(process, frame->image_base + block[4] + j * handler_words * 4u, handler, handler_words)) return 1;
            if ((handler[3] & mask) != (begin & mask)) continue;
            low = (int32_t)block[1];
            high = (int32_t)block[2];
            for (size_t n = process->seh_depth - 1u; n > 0u; --n) {
                const win_seh_frame *owner = win_seh_frame_at(process, n - 1u);
                /* A recursive function can have finished instances of this
                 * catch deeper in the stack. The owner is further out. */
                if (owner->call_kind == WIN_SEH_CALL_CXX_CATCH && owner->cxx.catch_handler == frame->image_base + handler[3] &&
                    owner->call_sp >= frame->walk_arm.sp) {
                    state->frame_pointer = owner->cxx.frame_pointer;
                    break;
                }
            }
            begin = 0u;
            break;
        }
    }

    if (frame->kind == WIN_SEH_UNWIND) {
        state->target_state = low;
        if (frame->at_target && frame->cxx_target.transferring) state->target_state = frame->cxx_target.target_state;
        else if (frame->at_target && frame->longjmp_buffer &&
                 !win_seh_cxx64_state(process, frame, frame->target_ip & ~UINT64_C(1), function[5], frame->image_base + function[6], &state->target_state))
            return 1;
        if (!win_seh_cxx64_drop_left(process, frame, status)) *status = win_seh_cxx64_local(process, frame);
        return 1;
    }

    budget = WIN_CXX_MAX_ENTRIES;
    for (unsigned i = 0u; i < function[3]; ++i) {
        uint32_t block[5];
        if (!win_seh_cxx64_words(process, frame->image_base + function[4] + i * 20u, block, 5u) || block[3] > budget) return 1;
        if (state->level < (int32_t)block[0] || state->level > (int32_t)block[1] ||
            (int32_t)block[0] <= low || (int32_t)block[1] > high) continue;
        budget -= block[3];
        for (unsigned j = 0u; j < block[3]; ++j) {
            uint32_t handler[5], catchable[7] = {0};
            int typed;
            if (!win_seh_cxx64_words(process, frame->image_base + block[4] + j * handler_words * 4u, handler, handler_words)) return 1;
            if (!handler[3] || !win_seh_cxx64_match(process, frame, handler, catchable, &typed, NULL)) continue;
            state->target_state = (int32_t)block[0];
            state->catch_handler = frame->image_base + handler[3];
            if (win_trace_apis())
                fprintf(stderr, "[xxemul ARM catch] pc=%llx frame=%llx displacement=%d object=%llx\n",
                        (unsigned long long)state->catch_handler, (unsigned long long)state->frame_pointer,
                        (int32_t)handler[2], (unsigned long long)state->object);
            if (!win_arm_valid_target(process, state->catch_handler)) return 1;
            if (typed && handler[2]) {
                if (!catchable[5] || catchable[5] > WIN_MAX_IO) return 1;
                if (win_seh_cxx64_build_object(process, frame, handler[0], (int32_t)handler[2], catchable, status)) return 1;
                if (*status != XXEMUL_STATUS_OK) return 1;
            }
            *status = win_seh_cxx64_unwind(process, frame);
            return 1;
        }
    }
    *status = win_seh_cxx_disposition(process, frame, 1u);
    return 1;
}

static xxemul_status win_seh_cxx_arm_fh4(xxemul_windows *process, win_seh_frame *frame)
{
    const uint64_t base = frame->image_base;
    const uint8_t width = win_word_size(process->emulator);
    uint64_t cursor, map, tries, ip_map;
    uint32_t rva, start, header, ignored, unwind_rva = 0u, try_rva = 0u, ip_rva, frame_displacement = 0u;
    if (!frame->function_entry || !win_seh_cxx64_words(process, frame->function_entry, &start, 1u) ||
        !win_seh_cxx64_words(process, frame->handler_data, &rva, 1u) || !rva) return XXEMUL_STATUS_INVALID_IMAGE;
    start &= ~UINT32_C(1);
    cursor = base + rva;
    if (!win_fh4_read(process, &cursor, 1u, &header) || (header & 0x80u) ||
        ((header & 4u) && !win_fh4_unsigned(process, &cursor, &ignored)) ||
        ((header & 8u) && !win_fh4_read(process, &cursor, 4u, &unwind_rva)) ||
        ((header & 16u) && !win_fh4_read(process, &cursor, 4u, &try_rva)) ||
        !win_fh4_read(process, &cursor, 4u, &ip_rva) ||
        ((header & 1u) && !win_fh4_unsigned(process, &cursor, &frame_displacement))) return XXEMUL_STATUS_INVALID_IMAGE;
    if ((header & 2u) && ip_rva) {
        uint32_t segments;
        cursor = base + ip_rva;
        ip_rva = 0u;
        if (!win_fh4_unsigned(process, &cursor, &segments) || segments > WIN_FH4_ENTRY_LIMIT) return XXEMUL_STATUS_INVALID_IMAGE;
        for (uint32_t i = 0u; i < segments; ++i) {
            uint32_t segment, ip_table;
            if (!win_fh4_read(process, &cursor, 4u, &segment) || !win_fh4_read(process, &cursor, 4u, &ip_table))
                return XXEMUL_STATUS_INVALID_IMAGE;
            if ((segment & ~UINT32_C(1)) == start) { ip_rva = ip_table; break; }
        }
    }

    win_seh_cxx_state *state = &frame->cxx;
    memset(state, 0, sizeof(*state));
    state->wide = state->active = state->compressed = 1u;
    state->image_base = base;
    state->frame_pointer = frame->next_walk_arm.sp;
    if (header & 1u) {
        if (!win_load(process, frame->establisher_frame + frame_displacement, width, &state->frame_pointer))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    state->is_cxx = (uint8_t)win_seh_cxx64_is_cxx(frame);
    if (state->is_cxx) {
        state->object = frame->information[1];
        state->throw_info = frame->information[2];
        state->throw_base = frame->information[3];
    } else if ((header & 32u) && frame->code != 0x80000026u) return win_seh_cxx_disposition(process, frame, 1u);

    map = unwind_rva ? base + unwind_rva : 0u;
    if (map) {
        uint32_t count;
        if (!win_fh4_unsigned(process, &map, &count) || count > WIN_FH4_ENTRY_LIMIT) return XXEMUL_STATUS_INVALID_IMAGE;
        state->max_state = (int32_t)count;
    }
    state->unwind_map = map;
    ip_map = ip_rva ? base + ip_rva : 0u;
    if (frame->cxx_level_state) state->level = frame->cxx_level;
    else if (!win_fh4_ip_state(process, ip_map, start, (uint32_t)(frame->control_pc - base), &state->level))
        return XXEMUL_STATUS_INVALID_IMAGE;

    if (frame->kind == WIN_SEH_UNWIND) {
        xxemul_status status;
        state->target_state = -1;
        if (frame->at_target && frame->cxx_target.transferring) state->target_state = frame->cxx_target.target_state;
        else if (frame->at_target && frame->longjmp_buffer &&
                 !win_fh4_ip_state(process, ip_map, start, (uint32_t)((frame->target_ip & ~UINT64_C(1)) - base), &state->target_state))
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (win_seh_cxx64_drop_left(process, frame, &status)) return status;
        return win_seh_cxx64_local(process, frame);
    }

    if (!try_rva) return win_seh_cxx_disposition(process, frame, 1u);
    tries = base + try_rva;
    uint32_t blocks, budget = WIN_FH4_ENTRY_LIMIT, type_budget = WIN_FH4_TYPE_READ_LIMIT;
    if (!win_fh4_unsigned(process, &tries, &blocks) || blocks > WIN_FH4_ENTRY_LIMIT) return XXEMUL_STATUS_INVALID_IMAGE;
    for (uint32_t i = 0u; i < blocks; ++i) {
        uint32_t low, high, catch_high, handlers_rva, count;
        if (!win_fh4_unsigned(process, &tries, &low) || !win_fh4_unsigned(process, &tries, &high) ||
            !win_fh4_unsigned(process, &tries, &catch_high) || !win_fh4_read(process, &tries, 4u, &handlers_rva) ||
            low > high || high > catch_high || catch_high > WIN_FH4_ENTRY_LIMIT) return XXEMUL_STATUS_INVALID_IMAGE;
        if (state->level < (int32_t)low || state->level > (int32_t)high) continue;
        cursor = base + handlers_rva;
        if (!handlers_rva || !win_fh4_unsigned(process, &cursor, &count) || count > budget) return XXEMUL_STATUS_INVALID_IMAGE;
        budget -= count;
        for (uint32_t j = 0u; j < count; ++j) {
            uint32_t handler[4] = {0}, catchable[7] = {0}, flags, continuation_count;
            uint64_t continuations[2] = {0};
            int typed;
            if (!win_fh4_read(process, &cursor, 1u, &flags) || (flags & 0xc0u) ||
                ((flags & 1u) && !win_fh4_unsigned(process, &cursor, &handler[0])) ||
                ((flags & 2u) && !win_fh4_read(process, &cursor, 4u, &handler[1])) ||
                ((flags & 4u) && !win_fh4_unsigned(process, &cursor, &handler[2])) ||
                !win_fh4_read(process, &cursor, 4u, &handler[3])) return XXEMUL_STATUS_INVALID_IMAGE;
            continuation_count = (flags >> 4u) & 3u;
            if (continuation_count > 2u) return XXEMUL_STATUS_INVALID_IMAGE;
            for (uint32_t k = 0u; k < continuation_count; ++k) {
                uint32_t address;
                if (flags & 8u) {
                    if (!win_fh4_read(process, &cursor, 4u, &address)) return XXEMUL_STATUS_INVALID_IMAGE;
                    continuations[k] = base + address;
                } else {
                    if (!win_fh4_unsigned(process, &cursor, &address)) return XXEMUL_STATUS_INVALID_IMAGE;
                    continuations[k] = base + start + address;
                }
                if (width == 4u) continuations[k] |= 1u;
            }
            if (!handler[3] || !win_seh_cxx64_match(process, frame, handler, catchable, &typed, &type_budget)) {
                if (!type_budget) return XXEMUL_STATUS_INVALID_IMAGE;
                continue;
            }
            state->target_state = (int32_t)low;
            state->catch_handler = base + handler[3];
            state->continuation_count = (uint8_t)continuation_count;
            memcpy(state->continuations, continuations, sizeof(continuations));
            if (!win_arm_valid_target(process, state->catch_handler)) return XXEMUL_STATUS_INVALID_IMAGE;
            if (typed && (flags & 4u)) {
                xxemul_status status;
                if (!catchable[5] || catchable[5] > WIN_MAX_IO) return XXEMUL_STATUS_INVALID_IMAGE;
                if (win_seh_cxx64_build_object(process, frame, handler[0], (int32_t)handler[2], catchable, &status) ||
                    status != XXEMUL_STATUS_OK) return status;
            }
            return win_seh_cxx64_unwind(process, frame);
        }
    }
    return win_seh_cxx_disposition(process, frame, 1u);
}
