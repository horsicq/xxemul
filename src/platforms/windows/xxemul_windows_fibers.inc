/* Fiber handles are guest allocations. The first pointer is the argument
 * exposed by GetFiberData. The running fiber uses its thread's CPU and TEB. */
static win_fiber *win_fiber_find(xxemul_windows *p, uint64_t address)
{
    if (!address) return NULL;
    for (size_t i = 0u; i < WIN_MAX_FIBERS; ++i)
        if (p->fibers[i].address == address) return &p->fibers[i];
    return NULL;
}

static void win_fiber_release(xxemul_windows *p, win_fiber *fiber)
{
    if (fiber->owns_stack) win_stack_release(p, fiber->stack_allocation);
    win_allocation *allocation = win_find_allocation(p, fiber->address);
    if (allocation) win_allocation_release(p, allocation);
    memset(fiber, 0, sizeof(*fiber));
}

static int win_fiber_context(xxemul_windows *p, win_thread_context *thread, win_fiber *fiber, int save)
{
    xxemul *e = p->emulator;
    uint8_t width = win_word_size(e);
    const xxemul_windows_process_layout *layout = xxemul_windows_process_get_layout(width == 8u);
    uint64_t teb = win_current_teb(p);
    if (save && (!win_load(p, teb, width, &thread->seh_head) || !win_load(p, teb + width, width, &thread->stack_base) ||
                 !win_load(p, teb + 2u * width, width, &thread->stack_limit))) return 0;
    /* Thread identity, TLS, LastError, debug registers and scheduling state
     * stay on the thread. Capture the registers and stack that can resume. */
#define WIN_FIBER_TRANSFER(object, member) do { \
    if (save) memcpy(&fiber->member, &object->member, sizeof(fiber->member)); \
    else memcpy(&object->member, &fiber->member, sizeof(fiber->member)); \
} while (0)
    WIN_FIBER_TRANSFER(e, x86);
    WIN_FIBER_TRANSFER(e, x87_raw);
    WIN_FIBER_TRANSFER(e, x87_stack);
    WIN_FIBER_TRANSFER(e, x87_is_int);
    WIN_FIBER_TRANSFER(e, x87_int_val);
    WIN_FIBER_TRANSFER(e, x87_tags);
    WIN_FIBER_TRANSFER(e, x87_depth);
    WIN_FIBER_TRANSFER(e, x87_top);
    WIN_FIBER_TRANSFER(e, x87_control);
    WIN_FIBER_TRANSFER(e, x87_status);
    WIN_FIBER_TRANSFER(e, x86_mxcsr);
    WIN_FIBER_TRANSFER(thread, stack_base);
    WIN_FIBER_TRANSFER(thread, stack_limit);
    WIN_FIBER_TRANSFER(thread, stack_allocation);
    WIN_FIBER_TRANSFER(thread, stack_top);
    WIN_FIBER_TRANSFER(thread, seh_head);
#undef WIN_FIBER_TRANSFER
    if (save) {
        fiber->running = 0u;
        return 1;
    }
    fiber->running = 1u;
    thread->fiber = (uint16_t)(fiber - p->fibers + 1u);
    return win_store(p, teb, width, thread->seh_head) && win_store(p, teb + width, width, thread->stack_base) &&
           win_store(p, teb + 2u * width, width, thread->stack_limit) && win_store(p, teb + 4u * width, width, fiber->address) &&
           win_store(p, teb + layout->deallocation_stack, width, thread->stack_allocation);
}

static xxemul_status win_fiber_switch(xxemul_windows *p, uint64_t address, uint64_t return_ip)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    win_fiber *target = win_fiber_find(p, address);
    if (!thread->fiber || thread->fiber > WIN_MAX_FIBERS || !target || target->deleting) return XXEMUL_STATUS_INVALID_ARGUMENT;
    win_fiber *current = &p->fibers[thread->fiber - 1u];
    xxemul *e = p->emulator;
    if (target != current && target->running) return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->x86.ip = return_ip;
    e->x86.gpr[XXEMUL_X86_RSP] += 8u; /* x86 stdcall with one argument, or x64 return address */
    if (target == current) return XXEMUL_STATUS_OK;
    return win_fiber_context(p, thread, current, 1) && win_fiber_context(p, thread, target, 0)
        ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_fiber_stack(xxemul_windows *p, win_fiber *fiber, uint64_t commit, uint64_t reserve,
                           uint64_t start, uint64_t parameter)
{
    const uint8_t width = win_word_size(p->emulator);
    win_thread_context *stack = calloc(1u, sizeof(*stack));
    if (!stack) return 0;
    stack->seh_head = width == 4u ? UINT32_MAX : UINT64_MAX;
    int ok = win_stack_worker(p, stack, reserve ? reserve : commit, reserve ? commit : 0u, reserve != 0u, 0) &&
             win_bootstrap_seh(p, stack);
    fiber->owns_stack = 1u;
    fiber->stack_allocation = stack->stack_allocation;
    fiber->stack_top = stack->stack_top;
    fiber->stack_base = stack->stack_base;
    fiber->stack_limit = stack->stack_limit;
    fiber->seh_head = stack->seh_head;
    free(stack);
    if (!ok) return 0;
    uint64_t sp = (fiber->stack_base & ~UINT64_C(15)) - (width == 8u ? 40u : 72u);
    if (!win_store(p, sp, width, p->runtime_base + WIN_THREAD_RETURN_OFFSET)) return 0;
    if (width == 8u) fiber->x86.gpr[XXEMUL_X86_RCX] = parameter;
    else if (!win_store(p, sp + width, width, parameter)) return 0;
    fiber->x86.ip = start;
    fiber->x86.gpr[XXEMUL_X86_RSP] = sp;
    fiber->x86.flags = 0x202u;
    memcpy(fiber->x86.segment, p->emulator->x86.segment, sizeof(fiber->x86.segment));
    fiber->x87_control = p->emulator->x87_control;
    fiber->x87_tags = UINT16_MAX;
    fiber->x86_mxcsr = p->emulator->x86_mxcsr;
    return 1;
}

static xxemul_status win_fiber_api(xxemul_windows *p, const char *name, const uint64_t *a, uint64_t *result)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    const uint8_t width = win_word_size(p->emulator);
    const uint64_t data = win_current_teb(p) + width * 4u;
    *result = 0u;
    if (win_equal(name, "IsThreadAFiber")) {
        *result = thread->fiber != 0u;
        return XXEMUL_STATUS_OK;
    }
    if (p->emulator->arch != XXEMUL_ARCH_X86 || win_equal(name, "SwitchToFiber")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (win_equal(name, "ConvertFiberToThread")) {
        if (!thread->fiber || thread->fiber > WIN_MAX_FIBERS) { p->last_error = 1281u; return XXEMUL_STATUS_OK; }
        win_fiber *fiber = &p->fibers[thread->fiber - 1u];
        if (!win_store(p, data, width, fiber->previous_data)) return XXEMUL_STATUS_ADDRESS_FAULT;
        thread->fiber = 0u;
        memcpy(thread->fls_values, fiber->fls_values, sizeof(thread->fls_values));
        fiber->owns_stack = 0u; /* The current stack remains with the thread. */
        win_fiber_release(p, fiber);
        *result = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (win_equal(name, "DeleteFiber")) {
        win_fiber *fiber = win_fiber_find(p, a[0]);
        if (!fiber || fiber->running || fiber->deleting) { p->last_error = 87u; return XXEMUL_STATUS_OK; }
        win_fls_frame *frame = win_fls_new_frame(p, WIN_FLS_FIBER_DELETE);
        if (!frame) { p->last_error = 8u; return XXEMUL_STATUS_OK; }
        fiber->deleting = 1u;
        frame->cursor = 1u;
        frame->exit_code = (uint32_t)(fiber - p->fibers);
        for (size_t i = 1u; i < WIN_FLS_SLOTS; ++i) frame->generations[i] = p->fls_slots[i].generation;
        p->fls_pending = (uint8_t)(frame - p->fls_frames + 1u);
        return XXEMUL_STATUS_OK;
    }
    int convert = win_prefix(name, "ConvertThreadToFiber"), extended = win_suffix(name, "Ex");
    uint64_t parameter = convert ? a[0] : a[extended ? 4u : 2u];
    uint32_t flags = extended ? (uint32_t)a[convert ? 1u : 2u] : 0u;
    if (flags & ~1u) { p->last_error = 87u; return XXEMUL_STATUS_OK; }
    if (convert && thread->fiber) { p->last_error = 1280u; return XXEMUL_STATUS_OK; }
    size_t i = 0u;
    while (i < WIN_MAX_FIBERS && p->fibers[i].address) ++i;
    if (i == WIN_MAX_FIBERS) { p->last_error = 8u; return XXEMUL_STATUS_OK; }
    win_fiber *fiber = &p->fibers[i];
    fiber->address = win_heap_alloc(p, width);
    if (!fiber->address) { p->last_error = 8u; return XXEMUL_STATUS_OK; }
    if (!win_store(p, fiber->address, width, parameter)) {
        win_fiber_release(p, fiber);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (convert) {
        if (!win_load(p, data, width, &fiber->previous_data) || !win_store(p, data, width, fiber->address)) {
            win_fiber_release(p, fiber);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        fiber->running = 1u;
        thread->fiber = (uint16_t)(i + 1u);
        memcpy(fiber->fls_values, thread->fls_values, sizeof(fiber->fls_values));
        memset(thread->fls_values, 0, sizeof(thread->fls_values));
    } else if (!win_fiber_stack(p, fiber, a[0], extended ? a[1] : 0u, a[extended ? 3u : 1u], parameter)) {
        win_fiber_release(p, fiber);
        p->last_error = 8u;
        return XXEMUL_STATUS_OK;
    }
    *result = fiber->address;
    return XXEMUL_STATUS_OK;
}
