/* Ordinary-thread FLS profile: independent indices and actual guest callbacks.
 * FlsGetValue2 is handled as the apiset twin of FlsGetValue. Explicit fibers
 * remain unsupported. No guest callback runs on abrupt termination or host
 * emulator destruction. */
static xxemul_status win_fls_continue(xxemul_windows *, int, xxemul_step_info *);
static xxemul_status win_seh_terminate(xxemul_windows *, uint32_t);

static win_fls_frame *win_fls_current(xxemul_windows *process)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    win_fls_frame *frame;
    if (!thread->fls_top || thread->fls_top > WIN_FLS_FRAMES) return NULL;
    frame = &process->fls_frames[thread->fls_top - 1u];
    return frame->active && frame->owner_id == thread->id ? frame : NULL;
}

static int win_fls_exit_name(const char *name)
{
    return !strcmp(name, "ExitProcess") || !strcmp(name, "ExitThread") ||
           !strcmp(name, "exit") || !strcmp(name, "_exit") || !strcmp(name, "_Exit") || !strcmp(name, "quick_exit") ||
           !strcmp(name, "TerminateProcess") || !strcmp(name, "TerminateThread") ||
           !strcmp(name, "_endthread") || !strcmp(name, "_endthreadex");
}

static void win_fls_discard_crt_below(xxemul_windows *process, uint64_t sp, int exiting)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    uint8_t *link = &thread->fls_top;
    /* A nonlocal transfer can skip the return thunk. The handler's stack
     * grows down, so an API entered above its frame cannot return to it. */
    while (*link && *link <= WIN_FLS_FRAMES) {
        win_fls_frame *frame = &process->fls_frames[*link - 1u];
        if (!frame->active || frame->owner_id != thread->id) break;
        if (frame->kind == WIN_FLS_CRT_INVALID && frame->invoking && (exiting || frame->call_sp < sp)) {
            if (process->fls_pending == *link) process->fls_pending = 0u;
            *link = frame->previous;
            memset(frame, 0, sizeof(*frame));
        } else link = &frame->previous;
    }
}

static void win_fls_discard_crt(xxemul_windows *process, int exiting)
{
    xxemul *emulator = process->emulator;
    const uint64_t sp = emulator->arch == XXEMUL_ARCH_ARM ? emulator->arm.sp : emulator->x86.gpr[XXEMUL_X86_RSP];
    win_fls_discard_crt_below(process, sp, exiting);
}

static int win_fls_api_name(const char *name)
{
    return !strcmp(name, "FlsAlloc") || !strcmp(name, "FlsFree") ||
           !strcmp(name, "FlsGetValue") || !strcmp(name, "FlsGetValue2") || !strcmp(name, "FlsSetValue");
}

static int win_fls_unsupported_name(const char *name)
{
    return !strcmp(name, "CreateFiber") ||
           !strcmp(name, "CreateFiberEx") || !strcmp(name, "DeleteFiber") ||
           !strcmp(name, "SwitchToFiber") || !strcmp(name, "ConvertThreadToFiber") ||
           !strcmp(name, "ConvertThreadToFiberEx") || !strcmp(name, "ConvertFiberToThread");
}

static win_fls_frame *win_fls_new_frame(xxemul_windows *process, unsigned kind)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    win_fls_frame *frame;
    unsigned index;
    if (thread->fls_top) win_fls_discard_crt(process, 0);
    for (index = 0u; index < WIN_FLS_FRAMES && process->fls_frames[index].active; ++index) {}
    if (index == WIN_FLS_FRAMES) return NULL;
    frame = &process->fls_frames[index];
    memset(frame, 0, sizeof(*frame));
    frame->active = 1u;
    frame->kind = (uint8_t)kind;
    frame->owner_id = thread->id;
    frame->previous = thread->fls_top;
    thread->fls_top = (uint8_t)(index + 1u);
    return frame;
}

static int win_fls_has_values(const xxemul_windows *process)
{
    const win_thread_context *thread = &process->threads[process->thread_current];
    unsigned index;
    if (thread->fls_cleanup_done) return 0;
    for (index = 1u; index < WIN_FLS_SLOTS; ++index)
        if (thread->fls_values[index]) return 1;
    return 0;
}

static void win_fls_abandon_thread(xxemul_windows *process, size_t slot)
{
    win_thread_context *thread = &process->threads[slot];
    unsigned index;
    /* Abrupt death drops owned metadata without manufacturing guest cleanup. */
    for (index = 0u; index < WIN_FLS_FRAMES; ++index) {
        win_fls_frame *frame = &process->fls_frames[index];
        if (!frame->active || frame->owner_id != thread->id) continue;
        if (frame->kind == WIN_FLS_FREE && frame->slot < WIN_FLS_SLOTS) {
            win_fls_slot *entry = &process->fls_slots[frame->slot];
            if (entry->generation == frame->generation && entry->retiring) {
                entry->allocated = entry->retiring = 0u;
                entry->callback = 0u;
            }
        }
        if (process->fls_pending == index + 1u) process->fls_pending = 0u;
        memset(frame, 0, sizeof(*frame));
    }
    memset(thread->fls_values, 0, sizeof(thread->fls_values));
    thread->fls_top = 0u;
    thread->fls_cleanup_done = 1u;
}

static xxemul_status win_fls_api(xxemul_windows *process, const char *name,
                                const uint64_t *arguments, uint64_t *result)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    uint8_t width = win_word_size(process->emulator);
    uint32_t index = (uint32_t)arguments[0];
    win_fls_slot *entry;
    unsigned owner;
    *result = 0u;
    if (process->emulator->arch != XXEMUL_ARCH_X86 && process->emulator->arch != XXEMUL_ARCH_ARM)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "FlsAlloc")) {
        for (index = 1u; index < WIN_FLS_SLOTS; ++index)
            if (!process->fls_slots[index].allocated && process->fls_slots[index].generation != UINT64_MAX) break;
        if (index == WIN_FLS_SLOTS) {
            process->last_error = 8u;
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        entry = &process->fls_slots[index];
        ++entry->generation;
        entry->callback = width == 4u ? (uint32_t)arguments[0] : arguments[0];
        entry->allocated = 1u;
        entry->retiring = 0u;
        for (owner = 0u; owner < WIN_MAX_THREADS; ++owner) process->threads[owner].fls_values[index] = 0u;
        *result = index;
        return XXEMUL_STATUS_OK;
    }
    if (!index || index >= WIN_FLS_SLOTS || !process->fls_slots[index].allocated) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    entry = &process->fls_slots[index];
    if (entry->retiring) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "FlsGetValue") || !strcmp(name, "FlsGetValue2")) {
        /* FlsGetValue2 is the newer apiset twin of FlsGetValue: same slot read. */
        *result = thread->fls_values[index];
        process->last_error = 0u;
    } else if (!strcmp(name, "FlsSetValue")) {
        thread->fls_values[index] = width == 4u ? (uint32_t)arguments[1] : arguments[1];
        *result = 1u;
    } else {
        win_fls_frame *frame;
        int callbacks = 0;
        for (owner = 0u; owner < WIN_MAX_THREADS; ++owner)
            if (process->threads[owner].fls_values[index] && entry->callback) callbacks = 1;
        if (!callbacks) {
            for (owner = 0u; owner < WIN_MAX_THREADS; ++owner) process->threads[owner].fls_values[index] = 0u;
            entry->allocated = 0u;
            entry->callback = 0u;
            *result = 1u;
            return XXEMUL_STATUS_OK;
        }
        frame = win_fls_new_frame(process, WIN_FLS_FREE);
        if (!frame) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
        frame->slot = (uint16_t)index;
        frame->generation = entry->generation;
        frame->callback = entry->callback;
        for (owner = 0u; owner < WIN_MAX_THREADS; ++owner) {
            frame->values[owner] = process->threads[owner].fls_values[index];
            process->threads[owner].fls_values[index] = 0u;
        }
        entry->retiring = 1u;
        process->fls_pending = (uint8_t)(frame - process->fls_frames + 1u);
        *result = 1u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fls_invoke(xxemul_windows *process, win_fls_frame *frame,
                                   uint64_t callback, uint64_t value, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    const int crt = frame->kind == WIN_FLS_CRT_INVALID;
    uint8_t width = win_word_size(emulator), bytes[24] = {0};
    uint64_t stack = frame->caller.gpr[XXEMUL_X86_RSP], sp;
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        if (frame->arm_caller.sp < 32u) return XXEMUL_STATUS_ADDRESS_FAULT;
        frame->call_sp = (frame->arm_caller.sp & ~((uint64_t)width * 2u - 1u)) - 32u;
        const uint64_t arguments[] = {value};
        xxemul_status status = win_arm_invoke(process, frame->call_sp, callback, WIN_FLS_RETURN_OFFSET,
                                             crt ? frame->values : arguments, crt ? 5u : 1u);
        if (status != XXEMUL_STATUS_OK) return status;
        frame->invoking = 1u;
        if (info) {
            memset(info, 0, sizeof(*info));
            info->address = frame->arm_caller.pc;
            info->next_address = emulator->arm.pc;
        }
        return XXEMUL_STATUS_OK;
    }
    if (stack < 0x40u) return XXEMUL_STATUS_ADDRESS_FAULT;
    sp = (stack & ~UINT64_C(15)) - (width == 8u ? crt ? 56u : 40u : crt ? 32u : 16u);
    if (width == 8u) win_put64(bytes, process->runtime_base + WIN_FLS_RETURN_OFFSET);
    else {
        win_put32(bytes, (uint32_t)(process->runtime_base + WIN_FLS_RETURN_OFFSET));
        win_put32(bytes + 4u, (uint32_t)value);
        if (crt)
            for (unsigned i = 0u; i < 5u; ++i) win_put32(bytes + 4u + i * 4u, (uint32_t)frame->values[i]);
    }
    if (!win_write(process, sp, bytes, crt && width == 4u ? sizeof(bytes) : 8u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (crt && width == 8u && !win_store(process, sp + 40u, 8u, frame->values[4])) return XXEMUL_STATUS_ADDRESS_FAULT;
    frame->control = emulator->x87_control;
    frame->mxcsr = emulator->x86_mxcsr;
    frame->call_sp = sp;
    frame->invoking = 1u;
    emulator->x86 = frame->caller;
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
    if (width == 8u) {
        emulator->x86.gpr[XXEMUL_X86_RCX] = value;
        if (crt) {
            emulator->x86.gpr[XXEMUL_X86_RCX] = frame->values[0];
            emulator->x86.gpr[XXEMUL_X86_RDX] = frame->values[1];
            emulator->x86.gpr[XXEMUL_X86_R8] = frame->values[2];
            emulator->x86.gpr[XXEMUL_X86_R9] = frame->values[3];
        }
    }
    emulator->x86.ip = callback;
    if (info) { memset(info, 0, sizeof(*info)); info->address = frame->caller.ip; info->next_address = callback; }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fls_continue(xxemul_windows *process, int returned, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    unsigned index;
    if (returned) {
        /* An inner handler may have jumped into the handler returning now. */
        const uint64_t sp = emulator->arch == XXEMUL_ARCH_ARM ? emulator->arm.sp :
            emulator->x86.gpr[XXEMUL_X86_RSP] - win_word_size(emulator);
        win_fls_discard_crt_below(process, sp, 0);
    }
    win_fls_frame *frame = win_fls_current(process);
    if (!frame) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (returned && emulator->arch == XXEMUL_ARCH_ARM) {
        if (!frame->invoking || emulator->arm.sp != frame->call_sp) return XXEMUL_STATUS_INVALID_IMAGE;
        frame->invoking = 0u;
        emulator->arm = frame->arm_caller;
        const uint64_t thumb = win_word_size(emulator) == 4u && (emulator->arm.pstate & 0x20u) ? 1u : 0u;
        win_arm_branch(emulator, emulator->arm.pc | thumb);
    } else if (returned) {
        static const unsigned nonvolatile32[] = {3u,5u,6u,7u};
        static const unsigned nonvolatile64[] = {3u,5u,6u,7u,12u,13u,14u,15u};
        uint8_t width = win_word_size(emulator);
        const uint64_t returned_sp = frame->call_sp + (width == 4u && frame->kind == WIN_FLS_CRT_INVALID ? 4u : 8u);
        if (!frame->invoking || emulator->x86.gpr[XXEMUL_X86_RSP] != returned_sp ||
            (emulator->x86.flags & UINT64_C(0x400)) ||
            /* An invalid-parameter handler may change the caller's modes. */
            (frame->kind != WIN_FLS_CRT_INVALID && (emulator->x87_control != frame->control ||
            ((emulator->x86_mxcsr ^ frame->mxcsr) & ~UINT32_C(0x3f))))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (index = 0u; index < (width == 8u ? 8u : 4u); ++index) {
            unsigned reg = width == 8u ? nonvolatile64[index] : nonvolatile32[index];
            if (emulator->x86.gpr[reg] != frame->caller.gpr[reg]) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (width == 8u && memcmp(emulator->x86.xmm[6], frame->caller.xmm[6], 10u * 16u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        frame->invoking = 0u;
        /* Exit traversal already removed the old value before invocation.
         * Preserve any callback-created replacement, including a new slot
         * generation, until an explicit free or the real context teardown. */
        emulator->x86 = frame->caller;
        if (frame->kind != WIN_FLS_CRT_INVALID) {
            emulator->x87_control = frame->control;
            emulator->x86_mxcsr = frame->mxcsr;
        }
    }
    if (frame->kind == WIN_FLS_CRT_INVALID) {
        if (!returned) return win_fls_invoke(process, frame, frame->callback, 0u, info);
    } else if (frame->kind == WIN_FLS_FREE) {
        while (frame->cursor < WIN_MAX_THREADS) {
            uint64_t value = frame->values[frame->cursor++];
            if (value) return win_fls_invoke(process, frame, frame->callback, value, info);
        }
        {
            win_fls_slot *entry = &process->fls_slots[frame->slot];
            if (!entry->allocated || !entry->retiring || entry->generation != frame->generation)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            entry->allocated = entry->retiring = 0u;
            entry->callback = 0u;
        }
    } else {
        while (frame->cursor < WIN_FLS_SLOTS) {
            uint64_t value;
            win_fls_slot *entry;
            index = frame->cursor++;
            entry = &process->fls_slots[index];
            if (!entry->allocated || entry->retiring || entry->generation != frame->generations[index]) continue;
            value = thread->fls_values[index];
            thread->fls_values[index] = 0u;
            if (value && entry->callback) {
                frame->slot = (uint16_t)index;
                frame->generation = entry->generation;
                return win_fls_invoke(process, frame, entry->callback, value, info);
            }
        }
        thread->fls_cleanup_done = 1u;
    }
    {
        unsigned kind = frame->kind;
        uint32_t code = frame->exit_code;
        thread->fls_top = frame->previous;
        memset(frame, 0, sizeof(*frame));
        if (kind == WIN_FLS_THREAD_EXIT) return win_thread_finish(process, code, info);
        if (kind == WIN_FLS_PROCESS_EXIT) return win_dll_exit(process, code, info);
        if (kind == WIN_FLS_CRT_INVALID && code) return win_seh_terminate(process, code);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fls_start_exit(xxemul_windows *process, unsigned kind, uint32_t code,
                                       xxemul_step_info *info)
{
    win_fls_frame *frame;
    unsigned index;
    if (win_fls_current(process) || (process->emulator->arch != XXEMUL_ARCH_X86 && process->emulator->arch != XXEMUL_ARCH_ARM))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    frame = win_fls_new_frame(process, kind);
    if (!frame) return XXEMUL_STATUS_LIMIT_REACHED;
    frame->caller = process->emulator->x86;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) frame->arm_caller = process->emulator->arm;
    frame->cursor = 1u;
    frame->exit_code = code;
    for (index = 1u; index < WIN_FLS_SLOTS; ++index)
        frame->generations[index] = process->fls_slots[index].generation;
    return win_fls_continue(process, 0, info);
}

static xxemul_status win_fls_resume_api(xxemul_windows *process, xxemul_step_info *info)
{
    win_fls_frame *frame = win_fls_current(process);
    if (!frame || process->fls_pending != (unsigned)(frame - process->fls_frames) + 1u)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    process->fls_pending = 0u;
    frame->caller = process->emulator->x86;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) frame->arm_caller = process->emulator->arm;
    return win_fls_continue(process, 0, info);
}
