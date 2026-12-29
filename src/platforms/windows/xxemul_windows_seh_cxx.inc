/* x86 MSVC C++ exception personality (__CxxFrameHandler, __CxxFrameHandler2,
 * __CxxFrameHandler3) and _CxxThrowException for guests that import them from
 * a dynamic CRT.  Included after the common OS dispatcher and the compiler SEH
 * personalities.  Independently implemented from the published compiler
 * metadata ABI (FuncInfo, TryBlockMap, HandlerType, UnwindMap, ThrowInfo,
 * CatchableType); no CRT implementation code.  Copy constructors, unwind
 * funclets, catch funclets and destructors execute as ordinary guest
 * instructions.
 *
 * Not modelled: dynamic exception specifications (ESTypeList) and structured
 * exception translators.
 */
enum { WIN_CXX_MAX_ENTRIES = 0x10000, WIN_CXX_MAX_NAME = 1024 };

static int win_seh_cxx_words(xxemul_windows *process, uint64_t address, uint32_t *words, unsigned count)
{
    uint8_t bytes[32];
    unsigned index;
    if (count > 8u || !address || address > UINT32_MAX - count * 4u || !win_read(process, address, bytes, count * 4u)) return 0;
    for (index = 0; index < count; ++index) words[index] = win_le32(bytes + index * 4u);
    return 1;
}

static int win_seh_cxx_is_cxx(const win_seh_frame *frame)
{
    return frame->code == 0xe06d7363u && frame->parameter_count == 3u && frame->information[0] >= 0x19930520u && frame->information[0] <= 0x19930522u;
}

/* A HandlerType without a type descriptor, or with an empty decorated name,
 * is catch (...). */
static int win_seh_cxx_ellipsis(xxemul_windows *process, uint32_t type)
{
    uint8_t first;
    return !type || !win_read(process, (uint64_t)type + 8u, &first, 1u) || !first;
}

static int win_seh_cxx_same_type(xxemul_windows *process, uint32_t left, uint32_t right)
{
    unsigned index;
    if (left == right) return 1;
    if (!left || !right) return 0;
    for (index = 0; index < WIN_CXX_MAX_NAME; ++index) {
        uint8_t a, b;
        if (!win_read(process, (uint64_t)left + 8u + index, &a, 1u) || !win_read(process, (uint64_t)right + 8u + index, &b, 1u) || a != b) return 0;
        if (!a) return 1;
    }
    return 0;
}

/* Pointer-to-member-data adjustment {mdisp, pdisp, vdisp}. */
static int win_seh_cxx_adjust(xxemul_windows *process, uint64_t object, const uint32_t *pmd, uint64_t *adjusted)
{
    uint64_t result = object + (uint64_t)(int64_t)(int32_t)pmd[0];
    if ((int32_t)pmd[1] >= 0) {
        uint64_t table, offset;
        if (!win_load(process, (object + pmd[1]) & UINT32_MAX, 4u, &table) || !win_load(process, (table + (uint64_t)(int64_t)(int32_t)pmd[2]) & UINT32_MAX, 4u, &offset))
            return 0;
        result += pmd[1] + (uint64_t)(int64_t)(int32_t)offset;
    }
    *adjusted = result & UINT32_MAX;
    return 1;
}

static xxemul_status win_seh_cxx_disposition(xxemul_windows *process, win_seh_frame *frame, unsigned disposition)
{
    frame->cxx.active = 0u;
    frame->call_kind = WIN_SEH_CALL_FRAME;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[0] = disposition;
    else process->emulator->x86.gpr[XXEMUL_X86_RAX] = disposition;
    return win_seh_return(process, NULL);
}

#include "xxemul_windows_seh_fh4.inc"
#include "xxemul_windows_seh_cxx64.inc"
#include "xxemul_windows_seh_cxx_arm.inc"

static xxemul_status win_seh_cxx_funclet(xxemul_windows *process, win_seh_frame *frame, uint64_t address, unsigned kind, const uint64_t *arguments, unsigned count)
{
    xxemul_status status = win_seh_invoke(process, frame, address, kind, arguments, count);
    if (status == XXEMUL_STATUS_OK) {
        process->emulator->x86.gpr[XXEMUL_X86_RBP] = frame->cxx.frame_pointer;
        process->emulator->x86.flags &= ~UINT64_C(0x400);
    }
    return status;
}

/* Leave the handler at the catch block's continuation address. */
static xxemul_status win_seh_cxx_transfer(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_cxx_state *state = &frame->cxx;
    xxemul *emulator = process->emulator;
    uint64_t saved_sp, stack_low, stack_high, bottom;
    win_thread_context *thread = &process->threads[process->thread_current];
    if (!win_load(process, state->registration - 4u, 4u, &saved_sp) || !win_load(process, win_current_teb(process) + 4u, 4u, &stack_high) ||
        !win_load(process, win_current_teb(process) + 8u, 4u, &stack_low))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    bottom = thread->stack_allocation && thread->stack_allocation < stack_low ? thread->stack_allocation : stack_low;
    if (stack_high <= bottom || saved_sp < bottom || saved_sp > stack_high - 4u) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!win_store(process, win_current_teb(process), 4u, state->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86.gpr[XXEMUL_X86_RBP] = state->frame_pointer;
    emulator->x86.gpr[XXEMUL_X86_RSP] = saved_sp;
    emulator->x86.flags &= ~UINT64_C(0x500);
    emulator->x86.ip = state->continuation;
    emulator->halted = 0u;
    state->active = 0u;
    --process->seh_depth;
    /* Any abandoned nested dispatcher below the catching frame must retire. */
    while (process->seh_depth && saved_sp >= win_seh_saved_sp(process, &process->seh_frames[process->seh_depth - 1u])) --process->seh_depth;
    return XXEMUL_STATUS_OK;
}

/* An exception left the catch block that `other` is running, because the try
 * block that caught it encloses that catch block in the same function. */
static int win_seh_cxx_left(const win_seh_frame *other, const win_seh_cxx_state *state)
{
    return other->cxx.active && other->call_kind == WIN_SEH_CALL_CXX_CATCH && other->cxx.registration == state->registration &&
           state->target_state <= other->cxx.target_state;
}

/* Destroy the object of a catch block of this function that the exception
 * left, unless it is the same object (a rethrow) or an enclosing catch block
 * owns it too.  Returns 1 when a guest destructor was started. */
static int win_seh_cxx_drop_left(xxemul_windows *process, win_seh_frame *frame, xxemul_status *status)
{
    size_t index, owner;
    for (index = process->seh_depth; index; --index) {
        win_seh_frame *other = &process->seh_frames[index - 1u];
        uint64_t object = other->cxx.object;
        uint32_t info[2];
        if (other == frame || !object || !win_seh_cxx_left(other, &frame->cxx)) continue;
        if (frame->cxx.is_cxx && frame->cxx.object == object) continue;
        for (owner = 0; owner < index - 1u; ++owner)
            if (process->seh_frames[owner].cxx.active && process->seh_frames[owner].call_kind == WIN_SEH_CALL_CXX_CATCH && process->seh_frames[owner].cxx.object == object) break;
        other->cxx.object = 0u;
        if (owner < index - 1u || !win_seh_cxx_words(process, other->cxx.throw_info, info, 2u) || !info[1]) continue;
        *status = win_seh_cxx_funclet(process, frame, info[1], WIN_SEH_CALL_CXX_DROP, NULL, 0u);
        if (*status == XXEMUL_STATUS_OK) process->emulator->x86.gpr[XXEMUL_X86_RCX] = object;
        return 1;
    }
    return 0;
}

/* Run the unwind map from the registration's current state down to the target
 * state, then either report ExceptionContinueSearch or enter the catch block. */
static xxemul_status win_seh_cxx_local(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_cxx_state *state = &frame->cxx;
    size_t index;
    xxemul_status status;
    if (win_seh_cxx_drop_left(process, frame, &status)) return status;
    for (;;) {
        uint64_t current;
        uint32_t entry[2];
        int32_t level;
        if (!win_load(process, state->registration + 8u, 4u, &current)) return XXEMUL_STATUS_ADDRESS_FAULT;
        level = (int32_t)(uint32_t)current;
        if (level == state->target_state || level < 0 || level >= state->max_state || ++state->visited > WIN_CXX_MAX_ENTRIES) break;
        if (!win_seh_cxx_words(process, state->unwind_map + (uint64_t)(uint32_t)level * 8u, entry, 2u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        
        if (!win_store(process, state->registration + 8u, 4u, entry[0])) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (entry[1]) return win_seh_cxx_funclet(process, frame, entry[1], WIN_SEH_CALL_CXX_ACTION, NULL, 0u);
    }
    if (frame->longjmp_buffer && state->registration == frame->target_frame) {
        uint8_t jump[WIN_JUMP_DATA];
        status = win_longjmp_read(process, frame->longjmp_buffer, jump);
        return status == XXEMUL_STATUS_OK ? win_longjmp_commit(process, frame, jump) : status;
    }
    if (!state->catching) return win_seh_cxx_disposition(process, frame, 1u);
    /* The catch funclet runs on the handler's stack with the function's frame
     * pointer; the function's own registration is the chain head, so a throw
     * inside the catch block reaches the enclosing try blocks.  The saved
     * stack pointer slot is preserved across the funclet. */
    if (!win_load(process, state->registration - 4u, 4u, &state->saved_sp)) return XXEMUL_STATUS_ADDRESS_FAULT;
    /* A catch block that was left had its own value in the slot; the outermost
     * one still knows the function's. */
    for (index = 0; index < process->seh_depth; ++index) {
        const win_seh_frame *other = &process->seh_frames[index];
        if (other == frame || !win_seh_cxx_left(other, state)) continue;
        state->saved_sp = other->cxx.saved_sp;
        break;
    }
    if (!win_store(process, state->registration - 4u, 4u, state->saved_sp) || !win_store(process, state->registration + 8u, 4u, (uint32_t)(state->try_high + 1)) ||
        !win_store(process, win_current_teb(process), 4u, state->registration))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_seh_cxx_funclet(process, frame, state->catch_handler, WIN_SEH_CALL_CXX_CATCH, NULL, 0u);
}

/* Global unwind to the catching frame; win_seh_cxx_finish_target resumes. */
static xxemul_status win_seh_cxx_unwind(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_cxx_state *state = &frame->cxx;
    frame->cxx_target = *state;
    frame->cxx_target.transferring = 1u;
    frame->target_frame = state->registration;
    frame->target_ip = state->catch_handler;
    frame->kind = WIN_SEH_UNWIND;
    frame->phase = WIN_SEH_FRAMES;
    frame->flags |= 2u;
    frame->registration = frame->original_registration;
    frame->searched = 0u;
    state->active = 0u;
    frame->call_kind = WIN_SEH_CALL_NONE;
    if (!win_store(process, win_current_teb(process), 4u, frame->registration)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_seh_next(process, frame);
}

static int win_seh_cxx_finish_target(xxemul_windows *process, win_seh_frame *frame, xxemul_status *status)
{
    if (!frame->cxx_target.active || !frame->cxx_target.transferring) return 0;
    if (frame->cxx_target.wide) {
        *status = win_seh_cxx64_catch(process, frame);
        return 1;
    }
    frame->cxx = frame->cxx_target;
    frame->cxx_target.active = 0u;
    frame->cxx.visited = 0u;
    /* The target registration stays linked while its local cleanups run,
     * behind the same nested-dispatch guard used around OS handlers. */
    if (!win_store(process, frame->dispatcher, 4u, frame->cxx.registration) ||
        !win_store(process, frame->dispatcher + 4u, 4u, process->runtime_base + WIN_SEH_NESTED_OFFSET) ||
        !win_store(process, frame->dispatcher + 8u, 4u, frame->cxx.registration) || !win_store(process, win_current_teb(process), 4u, frame->dispatcher)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    *status = win_seh_cxx_local(process, frame);
    return 1;
}

/* The exception object is still owned by an enclosing catch block when that
 * block rethrew it (throw;) and a handler nested in it caught it again.  A
 * catch block of a function below the catching frame was left by the unwind
 * and owns nothing any more. */
static int win_seh_cxx_object_shared(xxemul_windows *process, const win_seh_frame *frame)
{
    size_t index;
    for (index = 0; index < process->seh_depth; ++index) {
        const win_seh_frame *other = &process->seh_frames[index];
        if (other != frame && other->cxx.active && other->call_kind == WIN_SEH_CALL_CXX_CATCH && other->cxx.is_cxx && other->cxx.object == frame->cxx.object &&
            other->cxx.registration >= frame->cxx.registration && !win_seh_cxx_left(other, &frame->cxx))
            return 1;
    }
    return 0;
}

static int win_seh_cxx_return(xxemul_windows *process, win_seh_frame *frame, uint32_t result, xxemul_status *status)
{
    win_seh_cxx_state *state = &frame->cxx;
    if (frame->call_kind != WIN_SEH_CALL_CXX_COPY && frame->call_kind != WIN_SEH_CALL_CXX_ACTION && frame->call_kind != WIN_SEH_CALL_CXX_CATCH &&
        frame->call_kind != WIN_SEH_CALL_CXX_DESTROY && frame->call_kind != WIN_SEH_CALL_CXX_DROP)
        return 0;
    if (!state->active) {
        *status = XXEMUL_STATUS_INVALID_IMAGE;
        return 1;
    }
    if (state->wide) *status = win_seh_cxx64_return(process, frame);
    else if (frame->call_kind == WIN_SEH_CALL_CXX_COPY) *status = win_seh_cxx_unwind(process, frame);
    else if (frame->call_kind == WIN_SEH_CALL_CXX_ACTION || frame->call_kind == WIN_SEH_CALL_CXX_DROP) *status = win_seh_cxx_local(process, frame);
    else if (frame->call_kind == WIN_SEH_CALL_CXX_CATCH) {
        uint32_t info[2];
        state->continuation = result;
        if (!win_store(process, state->registration - 4u, 4u, state->saved_sp)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (state->is_cxx && state->object && state->throw_info && win_seh_cxx_words(process, state->throw_info, info, 2u) && info[1] &&
            !win_seh_cxx_object_shared(process, frame)) {
            /* thiscall destructor of the exception object. */
            *status = win_seh_invoke(process, frame, info[1], WIN_SEH_CALL_CXX_DESTROY, NULL, 0u);
            if (*status == XXEMUL_STATUS_OK) {
                process->emulator->x86.gpr[XXEMUL_X86_RCX] = state->object;
                process->emulator->x86.flags &= ~UINT64_C(0x400);
            }
        } else *status = win_seh_cxx_transfer(process, frame);
    } else *status = win_seh_cxx_transfer(process, frame);
    return 1;
}

/* Initialise the catch parameter at [frame pointer + displacement] from the
 * matching CatchableType.  Returns 1 when a guest copy constructor was
 * started (the unwind then follows its return). */
static int win_seh_cxx_build_object(xxemul_windows *process, win_seh_frame *frame, uint32_t adjectives, int32_t displacement, const uint32_t *catchable,
                                    xxemul_status *status)
{
    win_seh_cxx_state *state = &frame->cxx;
    uint64_t destination = (state->frame_pointer + (uint64_t)(int64_t)displacement) & UINT32_MAX, source, value;
    uint8_t bytes[256];
    uint32_t size = catchable[5];
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (adjectives & 8u) { /* by reference */
        if (!win_seh_cxx_adjust(process, state->object, catchable + 2u, &source) || !win_store(process, destination, 4u, source)) return 0;
    } else if (catchable[0] & 1u) { /* simple type */
        uint32_t offset = 0u;
        while (offset < size) {
            uint32_t chunk = size - offset < sizeof(bytes) ? size - offset : (uint32_t)sizeof(bytes);
            if (!win_read(process, state->object + offset, bytes, chunk) || !win_write(process, destination + offset, bytes, chunk)) return 0;
            offset += chunk;
        }
        if (size == 4u) {
            if (!win_load(process, destination, 4u, &value)) return 0;
            if (value && (!win_seh_cxx_adjust(process, value, catchable + 2u, &source) || !win_store(process, destination, 4u, source))) return 0;
        }
    } else {
        if (!win_seh_cxx_adjust(process, state->object, catchable + 2u, &source)) return 0;
        if (catchable[6]) { /* thiscall copy constructor, optional virtual-base flag */
            uint64_t arguments[2];
            arguments[0] = source;
            arguments[1] = 1u;
            *status = win_seh_invoke(process, frame, catchable[6], WIN_SEH_CALL_CXX_COPY, arguments, catchable[0] & 4u ? 2u : 1u);
            if (*status != XXEMUL_STATUS_OK) return 0;
            process->emulator->x86.gpr[XXEMUL_X86_RCX] = destination;
            process->emulator->x86.flags &= ~UINT64_C(0x400);
            return 1;
        } else {
            uint32_t offset = 0u;
            while (offset < size) {
                uint32_t chunk = size - offset < sizeof(bytes) ? size - offset : (uint32_t)sizeof(bytes);
                if (!win_read(process, source + offset, bytes, chunk) || !win_write(process, destination + offset, bytes, chunk)) return 0;
                offset += chunk;
            }
        }
    }
    *status = XXEMUL_STATUS_OK;
    return 0;
}

/* Does this HandlerType accept the exception?  For a typed match the matching
 * CatchableType is returned in catchable[7]. */
static int win_seh_cxx_match(xxemul_windows *process, const win_seh_frame *frame, const uint32_t *handler, uint32_t *catchable, int *typed)
{
    const win_seh_cxx_state *state = &frame->cxx;
    uint32_t info[4], count, index;
    *typed = 0;
    if (win_seh_cxx_ellipsis(process, handler[1])) return state->is_cxx || !(handler[0] & 0x40u);
    if (!state->is_cxx || !state->object || !win_seh_cxx_words(process, state->throw_info, info, 4u) || !win_seh_cxx_words(process, info[3], &count, 1u)) return 0;
    if (count > 64u) count = 64u;
    for (index = 0; index < count; ++index) {
        uint32_t pointer;
        if (!win_seh_cxx_words(process, (uint64_t)info[3] + 4u + index * 4u, &pointer, 1u) || !win_seh_cxx_words(process, pointer, catchable, 7u)) return 0;
        if (!win_seh_cxx_same_type(process, handler[1], catchable[1])) continue;
        if ((catchable[0] & 2u) && !(handler[0] & 8u)) continue; /* by reference only */
        if ((info[0] & 1u) && !(handler[0] & 1u)) continue;      /* const */
        if ((info[0] & 4u) && !(handler[0] & 4u)) continue;      /* unaligned */
        if ((info[0] & 2u) && !(handler[0] & 2u)) continue;      /* volatile */
        *typed = 1;
        return 1;
    }
    return 0;
}

static int win_seh_cxx_api(xxemul_windows *process, const char *name, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    win_seh_frame *frame;
    win_seh_cxx_state *state;
    uint32_t stack[5], function[5], flags = 0u, try_index, catch_index;
    uint64_t level;
    if (win_equal(name, "__CxxLongjmpUnwind") && emulator->arch == XXEMUL_ARCH_X86 &&
        win_word_size(emulator) == 4u && process->seh_depth) {
        frame = &process->seh_frames[process->seh_depth - 1u];
        if (frame->call_kind != WIN_SEH_CALL_LONGJMP) return 0;
        /* _setjmp3 recorded the target C++ state and FuncInfo in the
         * jump buffer. Run the same local cleanups as the frame handler. */
        uint32_t metadata[3];
        uint64_t info, target;
        if (!win_load(process, frame->longjmp_buffer + WIN_JUMP_DATA, 4u, &info) ||
            !win_load(process, frame->longjmp_buffer + WIN_JUMP_TRY_LEVEL, 4u, &target) ||
            !win_seh_cxx_words(process, info, metadata, 3u)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        const uint32_t magic = metadata[0] & UINT32_C(0x1fffffff);
        if (magic < UINT32_C(0x19930520) || magic > UINT32_C(0x19930522) || metadata[1] > WIN_CXX_MAX_ENTRIES) {
            *status = XXEMUL_STATUS_INVALID_IMAGE;
            return 1;
        }
        state = &frame->cxx;
        memset(state, 0, sizeof(*state));
        state->registration = frame->target_frame;
        state->frame_pointer = state->registration + 12u;
        state->target_state = (int32_t)target;
        state->max_state = (int32_t)metadata[1];
        state->unwind_map = metadata[2];
        state->active = 1u;
        *status = win_seh_cxx_local(process, frame);
        return 1;
    }
    if (win_equal(name, "__CxxFrameHandler4")) {
        if (emulator->arch == XXEMUL_ARCH_ARM) return win_seh_cxx_arm_api(process, 1, status);
        return emulator->arch == XXEMUL_ARCH_X86 && win_word_size(emulator) == 8u && win_seh_cxx64_api(process, 1, status);
    }
    if (!win_equal(name, "__CxxFrameHandler3") && !win_equal(name, "__CxxFrameHandler2") && !win_equal(name, "__CxxFrameHandler")) return 0;
    if (emulator->arch == XXEMUL_ARCH_ARM) return win_seh_cxx_arm_api(process, 0, status);
    if (emulator->arch == XXEMUL_ARCH_X86 && win_word_size(emulator) == 8u) return win_seh_cxx64_api(process, 0, status);
    if (emulator->arch != XXEMUL_ARCH_X86 || win_word_size(emulator) != 4u || !process->seh_depth) return 0;
    frame = &process->seh_frames[process->seh_depth - 1u];
    /* cdecl (record, registration, context, dispatcher); EAX = FuncInfo. */
    if (frame->call_kind != WIN_SEH_CALL_FRAME || !win_seh_cxx_words(process, emulator->x86.gpr[XXEMUL_X86_RSP] & UINT32_MAX, stack, 5u) ||
        stack[1] != frame->record || stack[2] != frame->registration || stack[3] != frame->context)
        return 0;
    state = &frame->cxx;
    memset(state, 0, sizeof(*state));
    state->registration = frame->registration;
    state->frame_pointer = state->registration + 12u;
    state->active = 1u;
    if (!win_seh_cxx_words(process, emulator->x86.gpr[XXEMUL_X86_RAX] & UINT32_MAX, function, 5u) || (function[0] & 0x1fffffffu) < 0x19930520u ||
        (function[0] & 0x1fffffffu) > 0x19930522u || function[1] > WIN_CXX_MAX_ENTRIES || function[3] > WIN_CXX_MAX_ENTRIES ||
        !win_load(process, state->registration + 8u, 4u, &level)) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }
    if ((function[0] & 0x1fffffffu) >= 0x19930522u) (void)win_seh_cxx_words(process, (emulator->x86.gpr[XXEMUL_X86_RAX] & UINT32_MAX) + 0x20u, &flags, 1u);
    state->max_state = (int32_t)function[1];
    state->unwind_map = function[2];
    state->is_cxx = (uint8_t)win_seh_cxx_is_cxx(frame);
    if (state->is_cxx) {
        state->object = frame->information[1];
        state->throw_info = frame->information[2];
    }
    /* Functions compiled without asynchronous EH ignore foreign exceptions,
     * in the search pass and in the unwind pass alike. */
    if (!state->is_cxx && !frame->longjmp_buffer && (flags & 1u)) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }
    if (frame->flags & 6u) { /* unwinding: destroy every live local */
        state->target_state = -1;
        *status = win_seh_cxx_local(process, frame);
        return 1;
    }
    if (!function[3]) {
        *status = win_seh_cxx_disposition(process, frame, 1u);
        return 1;
    }
    for (try_index = 0; try_index < function[3]; ++try_index) {
        uint32_t block[5];
        if (!win_seh_cxx_words(process, (uint64_t)function[4] + try_index * 20u, block, 5u)) break;
        if ((int32_t)(uint32_t)level < (int32_t)block[0] || (int32_t)(uint32_t)level > (int32_t)block[1] || block[3] > WIN_CXX_MAX_ENTRIES) continue;
        for (catch_index = 0; catch_index < block[3]; ++catch_index) {
            uint32_t handler[4], catchable[7] = {0};
            int typed;
            if (!win_seh_cxx_words(process, (uint64_t)block[4] + catch_index * 16u, handler, 4u)) break;
            if (!handler[3] || !win_seh_cxx_match(process, frame, handler, catchable, &typed)) continue;
            state->catching = 1u;
            state->target_state = (int32_t)block[0];
            state->try_high = (int32_t)block[1];
            state->catch_handler = handler[3];
            if (typed && handler[2]) {
                if (win_seh_cxx_build_object(process, frame, handler[0], (int32_t)handler[2], catchable, status)) return 1;
                if (*status != XXEMUL_STATUS_OK) return 1;
            }
            *status = win_seh_cxx_unwind(process, frame);
            return 1;
        }
    }
    *status = win_seh_cxx_disposition(process, frame, 1u);
    return 1;
}

/* _CxxThrowException(object, throw info): raise the compiler's exception.  A
 * rethrow (both NULL) re-raises the exception of the innermost live catch. */
static int win_seh_cxx_throw(xxemul_windows *process, const char *name, const xxemul_x86_state *caller, const xxemul_arm_state *arm, uint64_t return_address,
                             xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    xxemul_x86_state cpu;
    uint32_t stack[3], code = 0xe06d7363u, flags = 1u;
    uint64_t parameters[15];
    unsigned count = 3u;
    size_t index;
    int wide = win_word_size(emulator) == 8u;
    const int is_arm = emulator->arch == XXEMUL_ARCH_ARM;
    if (!win_equal(name, "_CxxThrowException") || (!is_arm && emulator->arch != XXEMUL_ARCH_X86)) return 0;
    parameters[0] = 0x19930520u;
    if (is_arm) {
        parameters[1] = emulator->arm.gpr[0];
        parameters[2] = emulator->arm.gpr[1];
    } else if (wide) {
        parameters[1] = emulator->x86.gpr[XXEMUL_X86_RCX];
        parameters[2] = emulator->x86.gpr[XXEMUL_X86_RDX];
    } else {
        if (!win_seh_cxx_words(process, emulator->x86.gpr[XXEMUL_X86_RSP] & UINT32_MAX, stack, 3u)) return 0;
        parameters[1] = stack[1];
        parameters[2] = stack[2];
    }
    if (!parameters[1] && !parameters[2]) {
        for (index = process->seh_depth; index; --index) {
            const win_seh_frame *frame = &process->seh_frames[index - 1u];
            if (!frame->cxx.active || frame->call_kind != WIN_SEH_CALL_CXX_CATCH) continue;
            if (frame->cxx.is_cxx) {
                parameters[1] = frame->cxx.object;
                parameters[2] = frame->cxx.throw_info;
            } else { /* catch (...) of a foreign exception: raise it again */
                code = frame->code;
                flags = frame->flags & 1u;
                count = frame->parameter_count;
                memcpy(parameters, frame->information, sizeof(parameters));
            }
            break;
        }
    }
    cpu = *caller;
    if (!wide && !is_arm) cpu.gpr[XXEMUL_X86_RSP] = (emulator->x86.gpr[XXEMUL_X86_RSP] + 12u) & UINT32_MAX; /* stdcall, two arguments */
    else if (code == 0xe06d7363u && count == 3u) {
        parameters[3] = win_seh_cxx64_module(process, parameters[2]);
        count = 4u;
    }
    if (is_arm) {
        xxemul_arm_state at_call = *arm;
        at_call.pc -= wide ? 4u : 2u;
        *status = win_seh_begin(process, &cpu, &at_call, code, flags, at_call.pc, 0u, count, parameters, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, 1);
    } else {
        *status = win_seh_begin(process, &cpu, arm, code, flags, return_address, 0u, count, parameters, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, 1);
    }
    return 1;
}
