/* x86 MSVC C++ exception personality (__CxxFrameHandler, __CxxFrameHandler2,
 * __CxxFrameHandler3) and _CxxThrowException for guests that import them from
 * a dynamic CRT.  Included after the common OS dispatcher and the compiler SEH
 * personalities.  Independently implemented from the published compiler
 * metadata ABI (FuncInfo, TryBlockMap, HandlerType, UnwindMap, ThrowInfo,
 * CatchableType); no CRT implementation code.  Copy constructors, unwind
 * funclets, catch funclets and destructors execute as ordinary guest
 * instructions.
 *
 * Not modelled: dynamic exception specifications (ESTypeList).
 */
enum { WIN_CXX_MAX_ENTRIES = 0x10000, WIN_CXX_MAX_NAME = 1024 };

static xxemul_status win_seh_cxx_terminate(xxemul_windows *process, const win_seh_frame *frame)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t slots = win_crt_exception_slots(process, process->thread_current);
    if (frame && (!win_store(process, slots, width, frame->record) ||
                  !win_store(process, slots + width, width, frame->context)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status status = win_crt_terminate(process);
    if (status == XXEMUL_STATUS_OK) status = win_fls_resume_api(process, NULL);
    return status;
}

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

static int win_seh_cxx_api(xxemul_windows *, const char *, xxemul_status *);
static int win_seh_cxx64_api(xxemul_windows *, int, xxemul_status *);

/* A translator that returns leaves the original exception in search. Reuse
 * the personality's arguments, which the callback was free to overwrite. */
static xxemul_status win_seh_cxx_translate_resume(xxemul_windows *process, win_seh_frame *frame)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    xxemul_status status;
    frame->call_kind = WIN_SEH_CALL_FRAME;
    if (win_word_size(process->emulator) == 8u) {
        cpu->gpr[XXEMUL_X86_RCX] = frame->record;
        cpu->gpr[XXEMUL_X86_RDX] = frame->establisher_frame;
        cpu->gpr[XXEMUL_X86_R8] = frame->context;
        cpu->gpr[XXEMUL_X86_R9] = frame->dispatcher;
        if (win_seh_cxx64_api(process, frame->cxx.compressed, &status)) return status;
    } else {
        const uint64_t sp = frame->call_sp;
        cpu->gpr[XXEMUL_X86_RSP] = sp;
        cpu->gpr[XXEMUL_X86_RAX] = frame->cxx_translate_info;
        if (!win_store(process, sp + 4u, 4u, frame->record) ||
            !win_store(process, sp + 8u, 4u, frame->registration) ||
            !win_store(process, sp + 12u, 4u, frame->context) ||
            !win_store(process, win_current_teb(process), 4u, frame->dispatcher))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        if (win_seh_cxx_api(process, "__CxxFrameHandler3", &status)) return status;
    }
    return XXEMUL_STATUS_INVALID_IMAGE;
}

static int win_seh_cxx_translate(xxemul_windows *process, win_seh_frame *frame, xxemul_status *status)
{
    const uint64_t handler = process->threads[process->thread_current].se_translator;
    if (!handler || frame->cxx.is_cxx || frame->cxx_translated || frame->kind != WIN_SEH_DISPATCH ||
        frame->code == 0x80000003u) return 0;
    const uint64_t args[] = {frame->code, frame->pointers};
    frame->cxx_translated = 1u;
    frame->cxx_translate_info = process->emulator->x86.gpr[XXEMUL_X86_RAX];
    *status = win_seh_invoke(process, frame, handler, WIN_SEH_CALL_CXX_TRANSLATE, args, 2u);
    return 1;
}

static xxemul_status win_seh_cxx_translate_reject(xxemul_windows *process, win_seh_frame *frame)
{
    win_seh_frame *owner = win_seh_frame_at(process, frame->cxx_translation - 1u);
    process->seh_depth = frame->cxx_translation;
    return win_seh_cxx_translate_resume(process, owner);
}

static xxemul_status win_seh_cxx_translate_destroy(xxemul_windows *process, win_seh_frame *frame)
{
    const int wide = win_word_size(process->emulator) == 8u;
    const uint64_t base = wide ? frame->information[3] : 0u;
    uint64_t destroy;
    if (!win_load(process, frame->information[2] + 4u, 4u, &destroy)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (destroy) {
        const uint64_t object = frame->information[1];
        xxemul_status status = win_seh_invoke(process, frame, base + destroy, WIN_SEH_CALL_CXX_TRANSLATE_DROP,
                                               wide ? &object : NULL, wide ? 1u : 0u);
        if (!wide && status == XXEMUL_STATUS_OK) process->emulator->x86.gpr[XXEMUL_X86_RCX] = object;
        return status;
    }
    return win_seh_cxx_translate_reject(process, frame);
}

static xxemul_status win_seh_cxx_disposition(xxemul_windows *process, win_seh_frame *frame, unsigned disposition)
{
    /* Each try frame gets its own translation of the original SEH code. A
     * C++ exception from its translator is offered only to that frame. */
    if (disposition == 1u && frame->kind == WIN_SEH_DISPATCH && frame->cxx_translation &&
        frame->establisher_frame == win_seh_frame_at(process, frame->cxx_translation - 1u)->establisher_frame) {
        /* Unwind the translator's locals up to its callback boundary. The
         * original exception is still searching the interrupted frames. */
        frame->cxx_translation_rejected = 1u;
        frame->kind = WIN_SEH_UNWIND;
        frame->flags |= 2u;
        frame->call_kind = WIN_SEH_CALL_NONE;
        frame->searched = 0u;
        frame->walk = frame->saved;
        frame->walk_started = 0u;
        frame->registration = frame->original_registration;
        if (win_word_size(process->emulator) == 4u && !win_store(process, win_current_teb(process), 4u, frame->registration))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_seh_next(process, frame);
    }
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
    win_seh_abandon(process);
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
        win_seh_frame *other = win_seh_frame_at(process, index - 1u);
        uint64_t object = other->cxx.object;
        uint32_t info[2];
        if (other == frame || !object || !win_seh_cxx_left(other, &frame->cxx)) continue;
        if (frame->cxx.is_cxx && frame->cxx.object == object) continue;
        for (owner = 0; owner < index - 1u; ++owner)
            if (win_seh_frame_at(process, owner)->cxx.active && win_seh_frame_at(process, owner)->call_kind == WIN_SEH_CALL_CXX_CATCH && win_seh_frame_at(process, owner)->cxx.object == object) break;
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
        const win_seh_frame *other = win_seh_frame_at(process, index);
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
        const win_seh_frame *other = win_seh_frame_at(process, index);
        if (other != frame && other->cxx.active && other->call_kind == WIN_SEH_CALL_CXX_CATCH && other->cxx.is_cxx && other->cxx.object == frame->cxx.object &&
            other->cxx.registration >= frame->cxx.registration && !win_seh_cxx_left(other, &frame->cxx))
            return 1;
    }
    return 0;
}

static xxemul_status win_cxx_standard_throw(xxemul_windows *, unsigned, uint64_t, const xxemul_x86_state *, const xxemul_arm_state *);
#include "xxemul_windows_seh_exception_ptr.inc"
#include "xxemul_windows_seh_standard_exception.inc"

static int win_seh_cxx_return(xxemul_windows *process, win_seh_frame *frame, uint32_t result, xxemul_status *status)
{
    win_seh_cxx_state *state = &frame->cxx;
    if (frame->call_kind == WIN_SEH_CALL_CXX_TRANSLATE || frame->call_kind == WIN_SEH_CALL_CXX_TRANSLATE_DROP) {
        *status = frame->call_kind == WIN_SEH_CALL_CXX_TRANSLATE ? win_seh_cxx_translate_resume(process, frame) :
                  win_seh_cxx_translate_reject(process, frame);
        return 1;
    }
    if (frame->call_kind == WIN_SEH_CALL_CXX_PTR_COPY || frame->call_kind == WIN_SEH_CALL_CXX_PTR_DESTROY ||
        frame->call_kind == WIN_SEH_CALL_CXX_PTR_RAISE) {
        *status = win_cxx_ptr_return(process, frame);
        return 1;
    }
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

static size_t win_seh_cxx_x86_catch_scope(xxemul_windows *process, uint64_t registration, size_t index)
{
    for (; index; --index) {
        const win_seh_frame *scope = win_seh_frame_at(process, index - 1u);
        if (scope->call_kind == WIN_SEH_CALL_CXX_CATCH && scope->cxx.active && scope->cxx.registration == registration)
            return index;
    }
    return 0u;
}

static int win_seh_cxx_x86_in_catch(xxemul_windows *process, size_t index, int32_t level)
{
    const win_seh_cxx_state *state = &win_seh_frame_at(process, index - 1u)->cxx;
    return level > state->try_high && level <= state->catch_high;
}

static int win_seh_cxx_x86_tries(xxemul_windows *process, win_seh_frame *frame, const uint32_t *function, int32_t level, xxemul_status *status)
{
    win_seh_cxx_state *state = &frame->cxx;
    const int translate = !state->is_cxx && frame->kind == WIN_SEH_DISPATCH && frame->code != 0x80000003u &&
                          (frame->cxx_translated || process->threads[process->thread_current].se_translator);
    size_t scope = 0u, inner = 0u;
    if (translate) {
        scope = frame->cxx_translated ? frame->cxx_translate_scope :
                win_seh_cxx_x86_catch_scope(process, state->registration, process->seh_depth - 1u);
        if (frame->cxx_translated) inner = frame->cxx_translate_inner;
    } else if (frame->cxx_translation) {
        const win_seh_frame *owner = win_seh_frame_at(process, frame->cxx_translation - 1u);
        if (owner->registration == state->registration) {
            scope = owner->cxx_translate_scope;
            inner = owner->cxx_translate_inner;
        }
    }

    /* On x86 each active catch searches before its enclosing frame. Its
     * translator may throw a type that only the enclosing search can catch. */
    for (;;) {
        frame->cxx_translate_scope = scope;
        frame->cxx_translate_inner = inner;
        if (translate && scope && function[3] && win_seh_cxx_translate(process, frame, status)) return 1;
        for (uint32_t try_index = 0; try_index < function[3] && !win_seh_empty_rethrow(frame); ++try_index) {
            uint32_t block[5];
            if (!win_seh_cxx_words(process, (uint64_t)function[4] + try_index * 20u, block, 5u)) break;
            if (level < (int32_t)block[0] || level > (int32_t)block[1] || block[3] > WIN_CXX_MAX_ENTRIES) continue;
            if ((scope && !win_seh_cxx_x86_in_catch(process, scope, (int32_t)block[0])) ||
                (inner && win_seh_cxx_x86_in_catch(process, inner, (int32_t)block[0]))) continue;
            if (translate && block[3] && win_seh_cxx_translate(process, frame, status)) return 1;
            for (uint32_t catch_index = 0; catch_index < block[3]; ++catch_index) {
                uint32_t handler[4], catchable[7] = {0};
                int typed;
                if (!win_seh_cxx_words(process, (uint64_t)block[4] + catch_index * 16u, handler, 4u)) break;
                if (!handler[3] || !win_seh_cxx_match(process, frame, handler, catchable, &typed)) continue;
                state->catching = 1u;
                state->target_state = (int32_t)block[0];
                state->try_high = (int32_t)block[1];
                state->catch_high = (int32_t)block[2];
                state->catch_handler = handler[3];
                if (typed && handler[2]) {
                    if (win_seh_cxx_build_object(process, frame, handler[0], (int32_t)handler[2], catchable, status)) return 1;
                    if (*status != XXEMUL_STATUS_OK) return 1;
                }
                *status = win_seh_cxx_unwind(process, frame);
                return 1;
            }
        }
        if (!translate || !scope) return 0;
        inner = scope;
        scope = win_seh_cxx_x86_catch_scope(process, state->registration, inner - 1u);
        frame->cxx_translated = 0u;
    }
}

static int win_seh_cxx_api(xxemul_windows *process, const char *name, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    win_seh_frame *frame;
    win_seh_cxx_state *state;
    uint32_t stack[5], function[5], flags = 0u;
    uint64_t level;
    if (win_equal(name, "__CxxLongjmpUnwind") && emulator->arch == XXEMUL_ARCH_X86 &&
        win_word_size(emulator) == 4u && process->seh_depth) {
        frame = win_seh_frame_at(process, process->seh_depth - 1u);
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
    frame = win_seh_frame_at(process, process->seh_depth - 1u);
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
    if (win_seh_cxx_x86_tries(process, frame, function, (int32_t)(uint32_t)level, status)) return 1;
    *status = state->is_cxx && (flags & 4u) ? win_seh_cxx_terminate(process, frame) : win_seh_cxx_disposition(process, frame, 1u);
    return 1;
}

static xxemul_status win_seh_cxx_raise(xxemul_windows *process, const xxemul_x86_state *caller,
                                     const xxemul_arm_state *arm, uint64_t object, uint64_t throw_info)
{
    uint32_t code = 0xe06d7363u, flags = 1u;
    uint64_t parameters[15] = {0x19930520u, object, throw_info};
    unsigned count = 3u;
    size_t index;
    const int wide = win_word_size(process->emulator) == 8u;
    const int is_arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    if (!object && !throw_info) {
        for (index = process->seh_depth; index; --index) {
            const win_seh_frame *frame = win_seh_frame_at(process, index - 1u);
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
        if (!index && is_arm) return win_seh_cxx_terminate(process, NULL);
        /* With no live exception, dispatch the empty CRT rethrow record so
         * the top-level CRT can call the installed terminate handler. */
    }
    if ((wide || is_arm) && code == 0xe06d7363u && count == 3u) {
        parameters[3] = win_seh_cxx64_module(process, parameters[2]);
        count = 4u;
    }
    if (is_arm) {
        xxemul_arm_state at_call = *arm;
        at_call.pc -= wide ? 4u : 2u;
        return win_seh_begin(process, caller, &at_call, code, flags, at_call.pc, 0u, count, parameters, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, 1);
    }
    return win_seh_begin(process, caller, arm, code, flags, caller->ip, 0u, count, parameters, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, 1);
}

/* A null object and throw info re-raise the innermost live catch. */
static int win_seh_cxx_throw(xxemul_windows *process, const xxemul_x86_state *caller, const xxemul_arm_state *arm,
                             xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    xxemul_x86_state cpu = *caller;
    uint64_t object, throw_info;
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        object = emulator->arm.gpr[0];
        throw_info = emulator->arm.gpr[1];
    } else if (emulator->arch != XXEMUL_ARCH_X86) return 0;
    else if (win_word_size(emulator) == 8u) {
        object = emulator->x86.gpr[XXEMUL_X86_RCX];
        throw_info = emulator->x86.gpr[XXEMUL_X86_RDX];
    } else {
        uint32_t stack[3];
        const uint64_t sp = emulator->x86.gpr[XXEMUL_X86_RSP] & UINT32_MAX;
        if (!win_seh_cxx_words(process, sp, stack, 3u)) return 0;
        object = stack[1];
        throw_info = stack[2];
        cpu.gpr[XXEMUL_X86_RSP] = (sp + 12u) & UINT32_MAX;
    }
    *status = win_seh_cxx_raise(process, &cpu, arm, object, throw_info);
    return 1;
}
