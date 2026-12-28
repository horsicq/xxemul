/* Keep the suspended host operation on the guest thread. The guest stack
 * has an ordinary callback frame and a synthetic return address in LR. */
_Static_assert(WIN_ARM_CALLBACK_RETURN_OFFSET >= WIN_EDIT_CLASS_NAME_OFFSET + 24u &&
                   WIN_ARM_CALLBACK_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_BSEARCH_RETURN_OFFSET,
               "ARM callback trap must fit between the reserved runtime entries");

static void win_arm_branch(xxemul *e, uint64_t address)
{
    if (win_word_size(e) == 4u) {
        e->arm.pstate = (e->arm.pstate & ~UINT32_C(0x20)) | (address & 1u ? 0x20u : 0u);
        e->mode = address & 1u ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
        address &= UINT32_C(0xfffffffe);
    }
    e->arm.pc = address;
}

static int win_arm_valid_target(xxemul_windows *process, uint64_t address)
{
    const uint8_t width = win_word_size(process->emulator);
    const int thumb = width == 4u && (address & 1u);
    if (width == 4u && address > UINT32_MAX) return 0;
    if (!thumb && (address & 3u)) return 0;
    return xxemul_windows_memory_access(process, address & ~UINT64_C(1), thumb ? 2u : 4u, 8u, 1);
}

static xxemul_status win_arm_invoke(xxemul_windows *process, uint64_t sp, uint64_t target, uint64_t trap,
                                   const uint64_t *arguments, unsigned count)
{
    xxemul *e = process->emulator;
    const uint8_t width = win_word_size(e);
    const unsigned registers = width == 8u ? 8u : 4u;
    if (!win_arm_valid_target(process, target) || !sp || (sp & (width * 2u - 1u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = registers; i < count; ++i)
        if (!win_store(process, sp + (uint64_t)(i - registers) * width, width, arguments[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0u; i < count && i < registers; ++i)
        e->arm.gpr[i] = width == 8u ? arguments[i] : (uint32_t)arguments[i];
    e->arm.sp = sp;
    e->arm.gpr[width == 8u ? 30u : 14u] = (process->runtime_base + trap) | (width == 4u ? target & 1u : 0u);
    win_arm_branch(e, target);
    return XXEMUL_STATUS_OK;
}

/* Compiler funclets use the parent frame's callee-saved registers to
 * address its automatic objects. Restore them after setting up the call. */
static void win_arm_inherit_nonvolatile(xxemul *e, const xxemul_arm_state *parent)
{
    const unsigned first = win_word_size(e) == 8u ? 19u : 4u;
    const unsigned last = win_word_size(e) == 8u ? 29u : 11u;
    for (unsigned i = first; i <= last; ++i) e->arm.gpr[i] = parent->gpr[i];
    for (unsigned i = 8u; i <= 15u; ++i) memcpy(e->arm.v[i], parent->v[i], 8u);
}

static win_thread_context *win_arm_callback_thread(xxemul_windows *process)
{
    return &process->threads[process->thread_current];
}

static void win_arm_callback_abandon(xxemul_windows *process, uint64_t sp)
{
    win_thread_context *thread = win_arm_callback_thread(process);
    while (thread->arm_callback_depth) {
        win_arm_callback_frame *frame = &thread->arm_callbacks[thread->arm_callback_depth - 1u];
        if (sp < frame->caller_sp) break;
        if (frame->kind == WIN_ARM_INIT_ONCE)
            (void)win_store(process, frame->data.once.once, win_word_size(process->emulator), 0u);
        --thread->arm_callback_depth;
    }
}

/* The SEH walker sees the return trap after it unwinds the callback. Its
 * caller is the guest that called the API, with the original SP and LR. */
static int win_arm_callback_unwind(xxemul_windows *process, xxemul_arm_state *state)
{
    const win_thread_context *thread = win_arm_callback_thread(process);
    const uint8_t width = win_word_size(process->emulator);
    for (size_t i = thread->arm_callback_depth; i > 0u; --i) {
        const win_arm_callback_frame *frame = &thread->arm_callbacks[i - 1u];
        if (state->sp != frame->callback_sp) continue;
        state->sp = frame->caller_sp;
        state->pc = frame->return_ip & (width == 8u ? UINT64_MAX : UINT32_C(0xfffffffe));
        if (width == 4u) state->pstate = (state->pstate & ~UINT32_C(0x20)) | (frame->return_ip & 1u ? 0x20u : 0u);
        state->gpr[width == 8u ? 30u : 14u] = frame->return_ip;
        return 1;
    }
    return 0;
}

static void win_arm_callback_finish(xxemul_windows *process, win_arm_callback_frame *frame, uint64_t result)
{
    xxemul *e = process->emulator;
    e->arm.sp = frame->caller_sp;
    e->arm.gpr[0] = win_word_size(e) == 8u ? result : (uint32_t)result;
    e->arm.gpr[win_word_size(e) == 8u ? 30u : 14u] = frame->return_ip;
    win_arm_branch(e, frame->return_ip);
    --win_arm_callback_thread(process)->arm_callback_depth;
}

static xxemul_status win_arm_callback_compare(xxemul_windows *process, const win_arm_callback_frame *frame,
                                             uint64_t comparator, uint64_t left, uint64_t right)
{
    const uint64_t plain[] = {left, right};
    const uint64_t secure[] = {frame->context, left, right};
    return win_arm_invoke(process, frame->callback_sp, comparator, WIN_ARM_CALLBACK_RETURN_OFFSET,
                          frame->secure ? secure : plain, frame->secure ? 3u : 2u);
}

static xxemul_status win_arm_callback_next(xxemul_windows *process, win_arm_callback_frame *frame, int returned)
{
    const uint8_t width = win_word_size(process->emulator);
    const int32_t result = (int32_t)process->emulator->arm.gpr[0];
    uint64_t finish = 0u;
    switch (frame->kind) {
        case WIN_ARM_SORT: {
            win_qsort_frame *sort = &frame->data.sort;
            int64_t left, right;
            int more = win_qsort_next(process, sort, result, &left, &right);
            if (more < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (more)
                return win_arm_callback_compare(process, frame, sort->comparator,
                                                sort->base + (uint64_t)left * sort->size, sort->base + (uint64_t)right * sort->size);
            break;
        }
        case WIN_ARM_SEARCH: {
            win_bsearch_frame *search = &frame->data.search;
            if (search->last && (!returned || win_bsearch_advance(search, result)))
                return win_arm_callback_compare(process, frame, search->comparator, search->key, win_bsearch_element(search));
            if (returned && !result) finish = search->base + search->middle * search->width;
            break;
        }
        case WIN_ARM_LINEAR_FIND:
        case WIN_ARM_LINEAR_SEARCH: {
            win_bsearch_frame *search = &frame->data.search;
            if (returned && !result) {
                finish = search->base + search->first * search->width;
                break;
            }
            if (returned) ++search->first;
            if (search->first < search->last)
                return win_arm_callback_compare(process, frame, search->comparator, search->key,
                                                search->base + search->first * search->width);
            if (frame->kind == WIN_ARM_LINEAR_SEARCH) {
                finish = search->base + search->last * search->width;
                if (!win_guest_move(process, finish, search->key, search->width) ||
                    !win_store(process, frame->context, 4u, search->last + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            break;
        }
        case WIN_ARM_INITTERM:
        case WIN_ARM_INITTERM_E: {
            uint64_t target = 0u;
            if (frame->kind == WIN_ARM_INITTERM_E && returned && result) finish = (uint32_t)result;
            else if (!win_initterm_next_callback(process, &frame->data.init.current, frame->data.init.end, &target))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (target) return win_arm_invoke(process, frame->callback_sp, target, WIN_ARM_CALLBACK_RETURN_OFFSET, NULL, 0u);
            break;
        }
        case WIN_ARM_INIT_ONCE: {
            uint64_t value = 0u;
            if (!returned || (result && frame->data.once.output && !win_load(process, frame->data.once.output, width, &value)))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (result && (value & 3u)) {
                process->last_error = 87u;
                if (!win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, 87u))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (result) finish = 1u;
            if (!win_store(process, frame->data.once.once, width, finish ? value | 2u : 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            break;
        }
        case WIN_ARM_ONEXIT:
            if (process->onexit_count && frame->context < WIN_MAX_ONEXIT) {
                uint64_t target = process->onexit_callbacks[process->onexit_count - 1u];
                xxemul_status status = win_arm_invoke(process, frame->callback_sp, target, WIN_ARM_CALLBACK_RETURN_OFFSET, NULL, 0u);
                if (status == XXEMUL_STATUS_OK) {
                    --process->onexit_count;
                    ++frame->context;
                }
                return status;
            }
            if (process->onexit_count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (frame->data.exit.terminate) {
                uint32_t code = frame->data.exit.code;
                win_arm_callback_finish(process, frame, 0u);
                if (win_dll_exit_needed(process)) return win_dll_exit(process, code, NULL);
                process->exit_code = code;
                process->emulator->exit_code = (uint8_t)code;
                process->emulator->halted = 1u;
                win_runtime_abandon_process(process);
                process->process_terminated = 1u;
                return XXEMUL_STATUS_HALTED;
            }
            break;
    }
    win_arm_callback_finish(process, frame, finish);
    return XXEMUL_STATUS_OK;
}

static void win_arm_callback_info(xxemul_windows *process, uint64_t ip, xxemul_step_info *info)
{
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = process->emulator->arm.pc;
        info->size = (uint8_t)(win_word_size(process->emulator) == 4u ? 2u : 4u);
    }
}

/* Return the semantic parameter count. Unlike the i386 table, this does not
 * describe a stack slot count. A return value of zero means another API. */
static unsigned win_arm_callback_signature(const char *name, win_arm_callback_kind *kind)
{
    if (!strcmp(name, "qsort") || !strcmp(name, "qsort_s")) { *kind = WIN_ARM_SORT; return name[5] ? 5u : 4u; }
    if (!strcmp(name, "bsearch") || !strcmp(name, "bsearch_s")) { *kind = WIN_ARM_SEARCH; return name[7] ? 6u : 5u; }
    if (!strcmp(name, "_lfind")) { *kind = WIN_ARM_LINEAR_FIND; return 5u; }
    if (!strcmp(name, "_lsearch")) { *kind = WIN_ARM_LINEAR_SEARCH; return 5u; }
    if (!strcmp(name, "_initterm")) { *kind = WIN_ARM_INITTERM; return 2u; }
    if (!strcmp(name, "_initterm_e")) { *kind = WIN_ARM_INITTERM_E; return 2u; }
    if (!strcmp(name, "InitOnceExecuteOnce")) { *kind = WIN_ARM_INIT_ONCE; return 4u; }
    if (!strcmp(name, "exit") || !strcmp(name, "_cexit")) { *kind = WIN_ARM_ONEXIT; return 1u; }
    return 0u;
}

static xxemul_status win_arm_callback_begin(xxemul_windows *process, win_arm_callback_kind kind, const char *name, const uint64_t *args,
                                           uint64_t return_ip)
{
    xxemul *e = process->emulator;
    win_thread_context *thread = win_arm_callback_thread(process);
    const uint8_t width = win_word_size(e);
    if (thread->arm_callback_depth == WIN_ARM_CALLBACK_DEPTH || e->arm.sp < 32u)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_arm_callback_frame *frame = &thread->arm_callbacks[thread->arm_callback_depth];
    memset(frame, 0, sizeof(*frame));
    frame->kind = kind;
    frame->caller_sp = e->arm.sp;
    frame->callback_sp = e->arm.sp - 32u;
    frame->return_ip = return_ip;
    xxemul_status status;
    switch (kind) {
        case WIN_ARM_SORT:
            if (args[1] > WIN_MAX_QSORT_ELEMENTS ||
                (args[1] > 1u && (!args[0] || !args[2] || !args[3] || args[2] > WIN_MAX_IO / args[1] ||
                                  !win_memory_span(process, args[0], args[1] * args[2]))))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            frame->data.sort.base = args[0];
            frame->data.sort.high = (int64_t)args[1] - 1;
            frame->data.sort.size = args[2];
            frame->data.sort.comparator = args[3];
            frame->secure = (uint8_t)(name[5] != 0);
            frame->context = args[4];
            break;
        case WIN_ARM_SEARCH:
        case WIN_ARM_LINEAR_FIND:
        case WIN_ARM_LINEAR_SEARCH: {
            uint64_t count = args[2];
            if (kind != WIN_ARM_SEARCH && !win_load(process, args[2], 4u, &count)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!args[0] || !args[3] || !args[4] || count > WIN_MAX_QSORT_ELEMENTS ||
                (count && (!args[1] || args[3] > WIN_MAX_IO / count || !win_memory_span(process, args[1], count * args[3]))))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (kind == WIN_ARM_LINEAR_SEARCH &&
                (args[3] > WIN_MAX_IO / (count + 1u) || !win_memory_span(process, args[1], (count + 1u) * args[3])))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            frame->data.search = (win_bsearch_frame){.key = args[0], .base = args[1], .last = count,
                                                    .width = args[3], .comparator = args[4]};
            frame->secure = (uint8_t)(kind == WIN_ARM_SEARCH && name[7] != 0);
            frame->context = kind == WIN_ARM_SEARCH ? args[5] : args[2];
            break;
        }
        case WIN_ARM_INITTERM:
        case WIN_ARM_INITTERM_E:
            if (args[1] < args[0] || args[1] - args[0] > width * 4096u || (args[1] - args[0]) % width)
                return XXEMUL_STATUS_ADDRESS_FAULT;
            frame->data.init.current = args[0];
            frame->data.init.end = args[1];
            break;
        case WIN_ARM_INIT_ONCE: {
            uint64_t value;
            if (!args[0] || (args[0] & (width - 1u)) || !win_load(process, args[0], width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if ((value & 3u) == 2u) {
                if (args[3] && !win_store(process, args[3], width, value & ~UINT64_C(3))) return XXEMUL_STATUS_ADDRESS_FAULT;
                ++thread->arm_callback_depth;
                win_arm_callback_finish(process, frame, 1u);
                return XXEMUL_STATUS_OK;
            }
            if (value) {
                /* Another emulated thread may be running the initialization.
                 * Leave this thread on the API thunk so it can check again. */
                if (value == 1u) for (size_t t = 0u; t < WIN_MAX_THREADS; ++t) {
                    const win_thread_context *owner = &process->threads[t];
                    if (!owner->active) continue;
                    for (size_t i = 0u; i < owner->arm_callback_depth; ++i)
                        if (owner->arm_callbacks[i].kind == WIN_ARM_INIT_ONCE && owner->arm_callbacks[i].data.once.once == args[0])
                            return owner == thread ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : win_thread_yield(process, NULL);
                }
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            frame->data.once.once = args[0];
            frame->data.once.output = args[3];
            /* The callback gets the caller's own context pointer, NULL too. */
            const uint64_t callback_args[] = {args[0], args[2], args[3]};
            if (!win_store(process, args[0], width, 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            status = win_arm_invoke(process, frame->callback_sp, args[1], WIN_ARM_CALLBACK_RETURN_OFFSET, callback_args, 3u);
            if (status == XXEMUL_STATUS_OK) ++thread->arm_callback_depth;
            else (void)win_store(process, args[0], width, 0u);
            return status;
        }
        case WIN_ARM_ONEXIT:
            frame->data.exit.terminate = (uint8_t)(name[0] == 'e');
            frame->data.exit.code = (uint32_t)args[0];
            break;
    }
    ++thread->arm_callback_depth;
    status = win_arm_callback_next(process, frame, 0);
    if (status != XXEMUL_STATUS_OK && status != XXEMUL_STATUS_HALTED && thread->arm_callback_depth &&
        &thread->arm_callbacks[thread->arm_callback_depth - 1u] == frame)
        --thread->arm_callback_depth;
    return status;
}

static xxemul_status win_arm_callback_return(xxemul_windows *process)
{
    win_thread_context *thread = win_arm_callback_thread(process);
    if (!thread->arm_callback_depth) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_arm_callback_frame *frame = &thread->arm_callbacks[thread->arm_callback_depth - 1u];
    if (frame->callback_sp != process->emulator->arm.sp) return XXEMUL_STATUS_INVALID_IMAGE;
    return win_arm_callback_next(process, frame, 1);
}
