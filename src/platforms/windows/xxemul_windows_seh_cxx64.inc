/* Table-based MSVC C++ exception personality (__CxxFrameHandler, __CxxFrameHandler2,
 * __CxxFrameHandler3) and _CxxThrowException for guests that import them from
 * a dynamic CRT.  Included by xxemul_windows_seh_cxx.inc.  Independently
 * implemented from the published compiler metadata ABI (FuncInfo, IP-to-state
 * map, TryBlockMap, HandlerType, UnwindMap, ThrowInfo, CatchableType); no CRT
 * implementation code.  The metadata holds image-relative addresses.  Copy
 * constructors, unwind funclets, catch funclets and destructors execute as
 * ordinary guest instructions.
 *
 * A catch block is a funclet with its own stack frame and its own unwind
 * entry that names the parent's FuncInfo.  It runs on the dispatcher's stack
 * before the thrower's frames are released; an exception that leaves it is
 * therefore walked through the funclet and then, by win_seh_walk_next, on
 * through the parent function in the state recorded in cxx.level.
 *
 * The ARM personality shares the object matching, unwind and funclet
 * continuations here. Its metadata reader also handles compressed tables.
 */
static int win_seh_cxx64_words(xxemul_windows *process, uint64_t address, uint32_t *words, unsigned count)
{
    uint8_t bytes[40];
    unsigned index;
    if (count > 10u || !address || !win_read(process, address, bytes, count * 4u)) return 0;
    for (index = 0; index < count; ++index) words[index] = win_le32(bytes + index * 4u);
    return 1;
}

static int win_seh_cxx64_is_cxx(const win_seh_frame *frame)
{
    return frame->code == 0xe06d7363u && frame->parameter_count == 4u && frame->information[0] >= 0x19930520u && frame->information[0] <= 0x19930522u;
}

static int win_seh_cxx64_same_type(xxemul_windows *process, uint64_t left, uint64_t right, uint32_t *budget)
{
    unsigned index;
    const uint64_t header = 2u * win_word_size(process->emulator);
    if (left == right) return 1;
    for (index = 0; index < WIN_CXX_MAX_NAME; ++index) {
        uint8_t a, b;
        if (budget) {
            if (!*budget) return 0;
            --*budget;
        }
        if (!win_read(process, left + header + index, &a, 1u) || !win_read(process, right + header + index, &b, 1u) || a != b) return 0;
        if (!a) return 1;
    }
    return 0;
}

static int win_seh_cxx64_adjust(xxemul_windows *process, uint64_t object, const uint32_t *pmd, uint64_t *adjusted)
{
    uint64_t result = object + (uint64_t)(int64_t)(int32_t)pmd[0];
    if ((int32_t)pmd[1] >= 0) {
        uint64_t table, offset;
        if (!win_load(process, object + pmd[1], win_word_size(process->emulator), &table) ||
            !win_load(process, table + (uint64_t)(int64_t)(int32_t)pmd[2], 4u, &offset)) return 0;
        result += pmd[1] + (uint64_t)(int64_t)(int32_t)(uint32_t)offset;
    }
    *adjusted = result;
    return 1;
}

/* State of the code at control_pc; -1 outside every scope. */
static int win_seh_cxx64_state(xxemul_windows *process, const win_seh_frame *frame, uint64_t pc, uint32_t count, uint64_t map, int32_t *level)
{
    uint32_t low = 0u, high = count, rva = (uint32_t)(pc - frame->image_base), entry[2];
    const uint32_t mask = process->emulator->arch == XXEMUL_ARCH_ARM && win_word_size(process->emulator) == 4u ? ~UINT32_C(1) : UINT32_MAX;
    while (low < high) { /* first entry that starts after the address */
        uint32_t middle = low + (high - low) / 2u;
        if (!win_seh_cxx64_words(process, map + (uint64_t)middle * 8u, entry, 2u)) return 0;
        if (rva < (entry[0] & mask)) high = middle;
        else low = middle + 1u;
    }
    *level = -1;
    if (!low) return 1;
    if (!win_seh_cxx64_words(process, map + (uint64_t)(low - 1u) * 8u, entry, 2u)) return 0;
    *level = (int32_t)entry[1];
    return 1;
}

/* Run the unwind map down to the floor state, then continue the OS unwind. */
static xxemul_status win_seh_cxx64_local(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_cxx_state *state = &frame->cxx;
    while (state->level > state->target_state) {
        uint32_t entry[2];
        if (state->level >= state->max_state) return XXEMUL_STATUS_INVALID_IMAGE;
        if (state->compressed) {
            win_fh4_action action;
            int32_t next;
            if (!win_fh4_unwind_entry(process, state, state->level, &next, &action)) return XXEMUL_STATUS_INVALID_IMAGE;
            state->level = next;
            if (action.target) {
                uint64_t args[2] = {0u, state->frame_pointer};
                if (action.kind == 1u || action.kind == 2u) {
                    if (state->frame_pointer > UINT64_MAX - action.object) return XXEMUL_STATUS_INVALID_IMAGE;
                    args[0] = state->frame_pointer + action.object;
                    if (action.kind == 2u && !win_load(process, args[0], win_word_size(process->emulator), &args[0]))
                        return XXEMUL_STATUS_ADDRESS_FAULT;
                }
                return win_seh_invoke(process, frame, state->image_base + action.target, WIN_SEH_CALL_CXX_ACTION, args, 2u);
            }
            continue;
        }
        if (!win_seh_cxx64_words(process, state->unwind_map + (uint64_t)(uint32_t)state->level * 8u, entry, 2u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if ((int32_t)entry[0] >= state->level || (process->emulator->arch == XXEMUL_ARCH_ARM && (int32_t)entry[0] < -1))
            return XXEMUL_STATUS_INVALID_IMAGE;
        state->level = (int32_t)entry[0];
        if (entry[1]) {
            uint64_t arguments[2];
            arguments[0] = 0u;
            arguments[1] = state->frame_pointer;
            return win_seh_invoke(process, frame, state->image_base + entry[1], WIN_SEH_CALL_CXX_ACTION, arguments, 2u);
        }
    }
    return win_seh_cxx_disposition(process, frame, 1u);
}

/* Unwind to the frame that holds the matching try block. */
static xxemul_status win_seh_cxx64_unwind(xxemul_windows *process, win_seh_frame *frame)
{
    frame->cxx_target = frame->cxx;
    frame->cxx_target.transferring = 1u;
    frame->cxx.active = 0u;
    frame->kind = WIN_SEH_UNWIND;
    frame->phase = WIN_SEH_FRAMES;
    frame->flags |= 2u;
    frame->target_frame = frame->establisher_frame;
    frame->target_ip = frame->control_pc;
    frame->walk = frame->saved;
    frame->walk_arm = frame->saved_arm;
    frame->walk_started = 0u;
    frame->searched = 0u;
    frame->scope_mode = 0u;
    frame->cxx_level_state = 0u;
    frame->call_kind = WIN_SEH_CALL_NONE;
    return win_seh_next(process, frame);
}

/* The unwind reached the catching frame: call the catch funclet.  The saved
 * context becomes that frame's, as in a consolidating RtlUnwindEx. */
static xxemul_status win_seh_cxx64_catch(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_cxx_state *state = &frame->cxx;
    size_t size = win_avx_context_size(process->emulator);
    uint8_t bytes[XXEMUL_WINDOWS_CONTEXT_XSTATE_SIZE];
    uint32_t entry[2];
    uint64_t arguments[2];
    xxemul_status status;
    *state = frame->cxx_target;
    frame->cxx_target.active = 0u;
    frame->cxx_target.transferring = 0u;
    state->transferring = 0u;
    if (state->target_state < 0 || state->target_state >= state->max_state) return XXEMUL_STATUS_INVALID_IMAGE;
    /* An exception leaving the catch block finds the function outside this try
     * block, but still inside the enclosing ones. */
    if (state->compressed && process->emulator->arch == XXEMUL_ARCH_X86) {
        /* FH4 resumes unwinding the parent at the state where it stopped.
         * Its search state on a new throw from the catch is catchHigh. */
        state->level = state->target_state;
    } else if (state->compressed) {
        win_fh4_action unused;
        if (!win_fh4_unwind_entry(process, state, state->target_state, &state->level, &unused)) return XXEMUL_STATUS_INVALID_IMAGE;
    } else {
        if (!win_seh_cxx64_words(process, state->unwind_map + (uint64_t)(uint32_t)state->target_state * 8u, entry, 2u))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        state->level = (int32_t)entry[0];
    }
    if (process->emulator->arch == XXEMUL_ARCH_ARM) frame->walk_arm.pc = frame->target_ip;
    else {
        frame->walk.ip = frame->target_ip;
        frame->walk.gpr[XXEMUL_X86_RSP] = frame->target_frame;
    }
    status = win_seh_frame_context(process, frame, &frame->walk, &frame->walk_arm, bytes, size);
    if (status != XXEMUL_STATUS_OK) return status;
    memcpy(frame->saved_context, bytes, size);
    frame->saved = frame->walk;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) frame->saved_arm = frame->walk_arm;
    frame->kind = WIN_SEH_CONSOLIDATE;
    arguments[0] = frame->record;
    arguments[1] = state->frame_pointer;
    return win_seh_invoke(process, frame, state->catch_handler, WIN_SEH_CALL_CXX_CATCH, arguments, 2u);
}

static xxemul_status win_seh_cxx64_resume(xxemul_windows *process, win_seh_frame *frame)
{
    size_t size = win_avx_context_size(process->emulator);
    xxemul_status status;
    if (process->emulator->arch == XXEMUL_ARCH_ARM && win_word_size(process->emulator) == 4u && !(frame->cxx.continuation & 1u))
        win_put32(frame->saved_context + 68u, win_le32(frame->saved_context + 68u) & ~UINT32_C(0x20));
    win_seh_set_context_pc(process, frame->saved_context, frame->cxx.continuation);
    status = xxemul_windows_context_restore(process->emulator, frame->saved_context, size);
    if (status != XXEMUL_STATUS_OK) return status;
    process->emulator->halted = 0u;
    frame->cxx.active = 0u;
    --process->seh_depth;
    win_seh_abandon(process);
    return XXEMUL_STATUS_OK;
}

/* An enclosing catch block still owns the object when it rethrew it and a
 * handler nested in that block caught it again.  A catch block whose own stack
 * lies below the catching frame was left by the unwind and owns nothing. */
static int win_seh_cxx64_object_shared(xxemul_windows *process, const win_seh_frame *frame)
{
    size_t index;
    for (index = 0; index < process->seh_depth; ++index) {
        const win_seh_frame *other = win_seh_frame_at(process, index);
        if (other != frame && other->cxx.active && other->call_kind == WIN_SEH_CALL_CXX_CATCH && other->cxx.is_cxx && other->cxx.object == frame->cxx.object &&
            other->call_sp > frame->target_frame)
            return 1;
    }
    return 0;
}

static xxemul_status win_seh_cxx64_return(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_cxx_state *state = &frame->cxx;
    uint32_t info[2];
    if (frame->call_kind == WIN_SEH_CALL_CXX_COPY) return win_seh_cxx64_unwind(process, frame);
    if (frame->call_kind == WIN_SEH_CALL_CXX_ACTION || frame->call_kind == WIN_SEH_CALL_CXX_DROP) return win_seh_cxx64_local(process, frame);
    if (frame->call_kind == WIN_SEH_CALL_CXX_CATCH) {
        state->continuation = process->emulator->arch == XXEMUL_ARCH_ARM ? process->emulator->arm.gpr[0] : process->emulator->x86.gpr[XXEMUL_X86_RAX];
        if (state->compressed && state->continuation < state->continuation_count)
            state->continuation = state->continuations[state->continuation];
        else if (state->compressed && process->emulator->arch == XXEMUL_ARCH_X86 && state->continuation < 2u)
            return XXEMUL_STATUS_INVALID_IMAGE;
        if (process->emulator->arch == XXEMUL_ARCH_ARM && !win_arm_valid_target(process, state->continuation)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (state->is_cxx && state->object && state->throw_info && win_seh_cxx64_words(process, state->throw_info, info, 2u) && info[1] &&
            !win_seh_cxx64_object_shared(process, frame))
            return win_seh_invoke(process, frame, state->throw_base + info[1], WIN_SEH_CALL_CXX_DESTROY, &state->object, 1u);
    }
    return win_seh_cxx64_resume(process, frame);
}

/* The unwind has just left the catch block run by seh_frames[cxx_left - 1]:
 * destroy its exception object, unless this is a rethrow of the same object or
 * an enclosing catch block owns it too.  Returns 1 when a guest destructor was
 * started. */
static int win_seh_cxx64_drop_left(xxemul_windows *process, win_seh_frame *frame, xxemul_status *status)
{
    size_t index = frame->cxx_left, owner;
    win_seh_cxx_state *other;
    uint64_t object;
    uint32_t info[2];
    frame->cxx_left = 0u;
    if (!index--) return 0;
    other = &win_seh_frame_at(process, index)->cxx;
    object = other->object;
    if (!object || (frame->cxx.is_cxx && frame->cxx.object == object)) return 0;
    for (owner = 0; owner < index; ++owner)
        if (win_seh_frame_at(process, owner)->cxx.active && win_seh_frame_at(process, owner)->call_kind == WIN_SEH_CALL_CXX_CATCH && win_seh_frame_at(process, owner)->cxx.object == object) return 0;
    other->object = 0u;
    if (!win_seh_cxx64_words(process, other->throw_info, info, 2u) || !info[1]) return 0;
    *status = win_seh_invoke(process, frame, other->throw_base + info[1], WIN_SEH_CALL_CXX_DROP, &object, 1u);
    return 1;
}

static int win_seh_cxx64_copy(xxemul_windows *process, uint64_t destination, uint64_t source, uint32_t size)
{
    uint8_t bytes[256];
    uint32_t offset = 0u;
    while (offset < size) {
        uint32_t chunk = size - offset < sizeof(bytes) ? size - offset : (uint32_t)sizeof(bytes);
        if (!win_read(process, source + offset, bytes, chunk) || !win_write(process, destination + offset, bytes, chunk)) return 0;
        offset += chunk;
    }
    return 1;
}

/* Initialise the catch parameter from the matching CatchableType.  Returns 1
 * when a guest copy constructor was started (the unwind follows its return). */
static int win_seh_cxx64_build_object(xxemul_windows *process, win_seh_frame *frame, uint32_t adjectives, int32_t displacement, const uint32_t *catchable,
                                      xxemul_status *status)
{
    win_seh_cxx_state *state = &frame->cxx;
    const uint8_t width = win_word_size(process->emulator);
    uint64_t destination = state->frame_pointer + (uint64_t)(int64_t)displacement, source, value;
    if (!(adjectives & 8u) && (!catchable[5] || catchable[5] > WIN_MAX_IO)) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return 0;
    }
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (adjectives & 8u) { /* by reference */
        if (!win_seh_cxx64_adjust(process, state->object, catchable + 2u, &source) || !win_store(process, destination, width, source)) return 0;
    } else if (catchable[0] & 1u) { /* simple type */
        if (!win_seh_cxx64_copy(process, destination, state->object, catchable[5])) return 0;
        if (catchable[5] == width) {
            if (!win_load(process, destination, width, &value)) return 0;
            if (value && (!win_seh_cxx64_adjust(process, value, catchable + 2u, &source) || !win_store(process, destination, width, source))) return 0;
        }
    } else {
        if (!win_seh_cxx64_adjust(process, state->object, catchable + 2u, &source)) return 0;
        if (catchable[6]) { /* copy constructor, optional virtual-base flag */
            uint64_t arguments[3];
            arguments[0] = destination;
            arguments[1] = source;
            arguments[2] = 1u;
            *status = win_seh_invoke(process, frame, state->throw_base + catchable[6], WIN_SEH_CALL_CXX_COPY, arguments, catchable[0] & 4u ? 3u : 2u);
            return *status == XXEMUL_STATUS_OK;
        }
        if (!win_seh_cxx64_copy(process, destination, source, catchable[5])) return 0;
    }
    *status = XXEMUL_STATUS_OK;
    return 0;
}

static int win_seh_cxx64_match(xxemul_windows *process, const win_seh_frame *frame, const uint32_t *handler, uint32_t *catchable,
                               int *typed, uint32_t *budget)
{
    const win_seh_cxx_state *state = &frame->cxx;
    uint32_t info[4], count, index;
    uint64_t type = state->image_base + handler[1];
    uint8_t first;
    const uint64_t header = 2u * win_word_size(process->emulator);
    *typed = 0;
    /* No type descriptor, or an empty decorated name, is catch (...). */
    if (process->emulator->arch == XXEMUL_ARCH_ARM && handler[1] && !win_read(process, type + header, &first, 1u)) return 0;
    if (!handler[1] || !win_read(process, type + header, &first, 1u) || !first) return state->is_cxx || !(handler[0] & 0x40u);
    if (!state->is_cxx || !state->object || !win_seh_cxx64_words(process, state->throw_info, info, 4u) || !info[3] ||
        !win_seh_cxx64_words(process, state->throw_base + info[3], &count, 1u))
        return 0;
    if (count > 64u) count = 64u;
    for (index = 0; index < count; ++index) {
        uint32_t pointer;
        if (budget) {
            if (!*budget) return 0;
            --*budget;
        }
        if (!win_seh_cxx64_words(process, state->throw_base + info[3] + 4u + index * 4u, &pointer, 1u) ||
            !win_seh_cxx64_words(process, state->throw_base + pointer, catchable, 7u))
            return 0;
        if (!win_seh_cxx64_same_type(process, type, state->throw_base + catchable[1], budget)) continue;
        if ((catchable[0] & 2u) && !(handler[0] & 8u)) continue; /* by reference only */
        if ((info[0] & 1u) && !(handler[0] & 1u)) continue;      /* const */
        if ((info[0] & 4u) && !(handler[0] & 4u)) continue;      /* unaligned */
        if ((info[0] & 2u) && !(handler[0] & 2u)) continue;      /* volatile */
        *typed = 1;
        return 1;
    }
    return 0;
}

static int win_seh_cxx64_api(xxemul_windows *process, int compressed, xxemul_status *status)
{
    const uint64_t *gpr = process->emulator->x86.gpr;
    win_seh_frame *frame;
    win_seh_cxx_state *state;
    uint32_t function[10], rva, begin = 0u, try_index, catch_index;
    int32_t low = -1, high = INT32_MAX; /* states of the running catch funclet */
    if (!process->seh_depth) return 0;
    frame = win_seh_frame_at(process, process->seh_depth - 1u);
    if (frame->call_kind != WIN_SEH_CALL_FRAME || gpr[XXEMUL_X86_RCX] != frame->record || gpr[XXEMUL_X86_RDX] != frame->establisher_frame ||
        gpr[XXEMUL_X86_R8] != frame->context || gpr[XXEMUL_X86_R9] != frame->dispatcher || !frame->handler_data)
        return 0;
    if (win_seh_empty_rethrow(frame)) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }
    if (compressed) {
        *status = win_fh4_dispatch(process, frame);
        return 1;
    }
    state = &frame->cxx;
    memset(state, 0, sizeof(*state));
    state->active = state->wide = 1u;
    state->image_base = frame->image_base;
    state->frame_pointer = frame->establisher_frame;
    if (!win_seh_cxx64_words(process, frame->handler_data, &rva, 1u) || !win_seh_cxx64_words(process, state->image_base + rva, function, 10u) ||
        (function[0] & 0x1fffffffu) < 0x19930520u || (function[0] & 0x1fffffffu) > 0x19930522u || function[1] > WIN_CXX_MAX_ENTRIES ||
        function[3] > WIN_CXX_MAX_ENTRIES || function[5] > WIN_CXX_MAX_ENTRIES) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }
    state->max_state = (int32_t)function[1];
    state->unwind_map = state->image_base + function[2];
    state->is_cxx = (uint8_t)win_seh_cxx64_is_cxx(frame);
    if (state->is_cxx) {
        state->object = frame->information[1];
        state->throw_info = frame->information[2];
        state->throw_base = frame->information[3];
    }
    /* Functions compiled without asynchronous EH ignore foreign exceptions. */
    if (!state->is_cxx && !frame->longjmp_buffer && (function[0] & 0x1fffffffu) >= 0x19930522u && (function[9] & 1u)) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (frame->cxx_level_state) state->level = frame->cxx_level;
    else if (!win_seh_cxx64_state(process, frame, frame->control_pc, function[5], state->image_base + function[6], &state->level)) return 1;
    /* Is this the frame of one of the function's catch blocks? */
    if (frame->function_entry && !win_seh_cxx64_words(process, frame->function_entry, &begin, 1u)) return 1;
    for (try_index = 0; begin && try_index < function[3]; ++try_index) {
        uint32_t block[5];
        if (!win_seh_cxx64_words(process, state->image_base + function[4] + (uint64_t)try_index * 20u, block, 5u) || block[3] > WIN_CXX_MAX_ENTRIES) return 1;
        for (catch_index = 0; catch_index < block[3]; ++catch_index) {
            uint32_t handler[5];
            if (!win_seh_cxx64_words(process, state->image_base + block[4] + (uint64_t)catch_index * 20u, handler, 5u)) return 1;
            if (handler[3] != begin) continue;
            if (!win_load(process, frame->establisher_frame + handler[4], 8u, &state->frame_pointer)) return 1;
            low = (int32_t)block[1];
            high = (int32_t)block[2];
            begin = 0u;
            break;
        }
    }
    if (frame->flags & 6u) { /* unwinding: destroy the live locals of this frame */
        state->target_state = low;
        if (frame->at_target && frame->longjmp_buffer &&
            !win_seh_cxx64_state(process, frame, frame->target_ip, function[5], state->image_base + function[6], &state->target_state))
            return 1;
        if (frame->at_target && frame->cxx_target.transferring && frame->cxx_target.wide) state->target_state = frame->cxx_target.target_state;
        if (!win_seh_cxx64_drop_left(process, frame, status)) *status = win_seh_cxx64_local(process, frame);
        return 1;
    }
    for (try_index = 0; try_index < function[3]; ++try_index) {
        uint32_t block[5];
        if (!win_seh_cxx64_words(process, state->image_base + function[4] + (uint64_t)try_index * 20u, block, 5u)) return 1;
        if (state->level < (int32_t)block[0] || state->level > (int32_t)block[1] || block[3] > WIN_CXX_MAX_ENTRIES) continue;
        /* Enclosing try blocks belong to the parent's own frame. */
        if ((int32_t)block[0] <= low || (int32_t)block[1] > high) continue;
        if (block[3] && win_seh_cxx_translate(process, frame, status)) return 1;
        for (catch_index = 0; catch_index < block[3]; ++catch_index) {
            uint32_t handler[5], catchable[7] = {0};
            int typed;
            if (!win_seh_cxx64_words(process, state->image_base + block[4] + (uint64_t)catch_index * 20u, handler, 5u)) return 1;
            if (!handler[3] || !win_seh_cxx64_match(process, frame, handler, catchable, &typed, NULL)) continue;
            state->target_state = (int32_t)block[0];
            state->catch_handler = state->image_base + handler[3];
            if (typed && handler[2]) {
                if (win_seh_cxx64_build_object(process, frame, handler[0], (int32_t)handler[2], catchable, status)) return 1;
                if (*status != XXEMUL_STATUS_OK) return 1;
            }
            *status = win_seh_cxx64_unwind(process, frame);
            return 1;
        }
    }
    *status = state->is_cxx && low == -1 && (function[0] & 0x1fffffffu) >= 0x19930522u && (function[9] & 4u) ?
        win_seh_cxx_terminate(process, frame) : win_seh_cxx_disposition(process, frame, 1u);
    return 1;
}

/* Base of the module that holds the throw information. */
static uint64_t win_seh_cxx64_module(const xxemul_windows *process, uint64_t address)
{
    size_t index;
    if (address >= process->image_base && address - process->image_base < process->image_size) return process->image_base;
    for (index = 0; index < process->module_count; ++index) {
        const win_module *module = &process->modules[index];
        if (module->live && address >= module->base && address - module->base < module->image_size) return module->base;
    }
    return 0u;
}
