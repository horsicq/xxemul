/* The C++ exception base class stores its message and an ownership byte in
 * guest memory. A borrowed message must keep its original address. */
static xxemul_status win_crt_exception_data(xxemul_windows *process, uint64_t from, uint64_t to, int destroy)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t output[9] = {0};
    uint64_t message, owned;
    win_allocation *allocation = NULL;
    if (!win_load(process, from, width, &message) || !win_load(process, from + width, 1u, &owned))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (destroy) {
        if (owned && message) {
            allocation = win_find_allocation(process, message);
            if (!allocation) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (!win_write(process, from, output, width + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (allocation) win_allocation_release(process, allocation);
        return XXEMUL_STATUS_OK;
    }
    if (owned && message) {
        uint64_t length;
        xxemul_status status = win_crt_string_length(process, message, 1u, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        const uint64_t copy = win_heap_alloc(process, length + 1u);
        if (!copy) return XXEMUL_STATUS_OK;
        allocation = win_find_allocation(process, copy);
        status = win_crt_copy(process, copy, message, length + 1u);
        if (status != XXEMUL_STATUS_OK) {
            win_allocation_release(process, allocation);
            return status;
        }
        message = copy;
        output[width] = 1u;
    }
    if (width == 8u) win_put64(output, message);
    else win_put32(output, (uint32_t)message);
    if (win_write(process, to, output, width + 1u)) return XXEMUL_STATUS_OK;
    if (allocation) win_allocation_release(process, allocation);
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

/* A personality contributes to the count while it invokes a local cleanup.
 * Keeping this on the live dispatch stack also covers nested cleanups and
 * automatically retires the count when control leaves an abandoned frame. */
static uint32_t win_crt_uncaught(xxemul_windows *process)
{
    uint32_t count = 0u;
    for (size_t i = 0u; i < process->seh_depth; ++i) {
        const win_seh_frame *frame = win_seh_frame_at(process, i);
        /* Dropping the old exception object ends its catch. The new throw
         * contributes to the count during frame cleanup, not object release. */
        if (frame->call_kind == WIN_SEH_CALL_CXX_ACTION)
            ++count;
    }
    return count;
}

static uint64_t win_crt_processing_throw(const xxemul_windows *process, size_t thread)
{
    return win_crt_exception_slots(process, WIN_MAX_THREADS) + thread * 4u;
}

/* abort raises SIGABRT first when the program installed a handler. The
 * handler can leave with exit or longjmp. When it returns, abort goes on. */
static int win_crt_abort_signal(xxemul_windows *process, xxemul_status *status)
{
    uint64_t *slot = &process->crt_process_signals[1];
    const uint64_t callback = *slot;
    win_fls_frame *frame;
    if (callback <= 1u) return 0;
    *status = XXEMUL_STATUS_OK;
    if (process->fls_pending) *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else if (!(frame = win_fls_new_frame(process, WIN_FLS_CRT_INVALID))) *status = XXEMUL_STATUS_LIMIT_REACHED;
    else {
        frame->callback = callback;
        frame->values[0] = 22u;
        frame->exit_code = UINT32_C(0xc0000409);
        frame->terminating = 1u;
        *slot = 0u;
        process->fls_pending = (uint8_t)(frame - process->fls_frames + 1u);
    }
    return 1;
}

static xxemul_status win_crt_terminate(xxemul_windows *process)
{
    const uint32_t code = UINT32_C(0xc0000409);
    const uint64_t handler = process->threads[process->thread_current].terminate_handler;
    const win_fls_frame *current = win_fls_current(process);
    xxemul_status signalled;
    if (!handler && win_crt_abort_signal(process, &signalled)) return signalled;
    if (!handler && !win_crt_terminate_reports_fault(process)) return win_onexit_halt(process, 3u);
    if (!handler || (current && current->callback == handler && current->exit_code == code))
        return win_seh_terminate(process, code);
    if (process->fls_pending) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_fls_frame *frame = win_fls_new_frame(process, WIN_FLS_CRT_INVALID);
    if (!frame) return XXEMUL_STATUS_LIMIT_REACHED;
    frame->callback = handler;
    frame->exit_code = code;
    frame->terminating = 1u;
    process->fls_pending = (uint8_t)(frame - process->fls_frames + 1u);
    return XXEMUL_STATUS_OK;
}

static int win_crt_same_rtti_type(xxemul_windows *process, uint64_t first, uint64_t second, uint8_t width)
{
    char first_name[1024], second_name[1024];
    return first == second ||
           (win_guest_string(process, first + 2u * width, first_name, sizeof(first_name), 0) &&
            win_guest_string(process, second + 2u * width, second_name, sizeof(second_name), 0) &&
            !strcmp(first_name, second_name));
}

enum {
    WIN_RTTI_NOT_VISIBLE = 1u, WIN_RTTI_AMBIGUOUS = 2u,
    WIN_RTTI_PRIVATE_BASE = 4u, WIN_RTTI_PRIVATE_OBJECT = 8u, WIN_RTTI_HAS_HIERARCHY = 64u
};

static int win_crt_rtti_base(xxemul_windows *process, uint64_t base, uint64_t array, uint32_t index,
                            uint64_t *descriptor, uint8_t bytes[24])
{
    uint64_t offset;
    if (!win_load(process, array + index * 4u, 4u, &offset)) return 0;
    *descriptor = base + offset;
    return win_read(process, *descriptor, bytes, 24u);
}

static int win_crt_rtti_subobject(xxemul_windows *process, uint64_t object, uint8_t width,
                                 const uint8_t bytes[24], uint64_t *subobject)
{
    const int32_t pdisp = (int32_t)win_le32(bytes + 12u);
    *subobject = object + (uint64_t)(int64_t)(int32_t)win_le32(bytes + 8u);
    if (pdisp >= 0) {
        uint64_t table, offset;
        if (!win_load(process, object + (uint32_t)pdisp, width, &table) ||
            !win_load(process, table + win_le32(bytes + 16u), 4u, &offset)) return 0;
        *subobject += (uint32_t)pdisp + (uint64_t)(int64_t)(int32_t)(uint32_t)offset;
    }
    return 1;
}

static int win_crt_rtti_complete_object(xxemul_windows *process, uint64_t source,
                                        const uint8_t locator[12], uint64_t *object)
{
    const uint32_t constructor_offset = win_le32(locator + 8u);
    *object = source - win_le32(locator + 4u);
    if (constructor_offset) {
        uint64_t displacement;
        if (!win_load(process, source - constructor_offset, 4u, &displacement)) return 0;
        *object -= (uint64_t)(int64_t)(int32_t)(uint32_t)displacement;
    }
    return 1;
}

static xxemul_status win_crt_cast_to_void(xxemul_windows *process, uint64_t source, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t vtable, locator;
    uint8_t bytes[12];
    if (!source) return XXEMUL_STATUS_OK;
    /* A void cast needs the complete-object offsets but no type or hierarchy
     * descriptors. These fields precede the x64 relative addresses. */
    if (!win_load(process, source, width, &vtable) ||
        !win_load(process, vtable - width, width, &locator) ||
        !win_read(process, locator, bytes, sizeof(bytes)) ||
        !win_crt_rtti_complete_object(process, source, bytes, result))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

/* Downcasts test accessibility in the destination's own hierarchy. A
 * crosscast instead requires public subobjects in the complete object. */
static xxemul_status win_crt_dynamic_cast(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const unsigned inaccessible = WIN_RTTI_NOT_VISIBLE | WIN_RTTI_PRIVATE_BASE | WIN_RTTI_PRIVATE_OBJECT;
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t source = args[0] - (uint64_t)(int64_t)(int32_t)args[1];
    uint64_t vtable, locator, base = 0u, object, array, downcast = 0u, crosscast = 0u;
    uint8_t bytes[28];
    int public_source = 0, ambiguous_crosscast = 0;
    if (!args[0]) return XXEMUL_STATUS_OK;
    if (!win_load(process, args[0], width, &vtable) || !win_load(process, vtable - width, width, &locator) ||
        !win_read(process, locator, bytes, 20u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (win_le32(bytes) == 1u) {
        uint64_t self;
        if (!win_load(process, locator + 20u, 4u, &self) || self > locator) return XXEMUL_STATUS_INVALID_IMAGE;
        base = locator - self;
    } else if (win_le32(bytes) || width != 4u) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!win_crt_rtti_complete_object(process, args[0], bytes, &object)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_read(process, base + win_le32(bytes + 16u), bytes, 16u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint32_t count = win_le32(bytes + 8u);
    if (count > 1024u) return XXEMUL_STATUS_INVALID_IMAGE;
    array = base + win_le32(bytes + 12u);
    for (uint32_t i = 0u; i < count; ++i) {
        uint64_t descriptor, subobject;
        if (!win_crt_rtti_base(process, base, array, i, &descriptor, bytes)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const uint64_t type = base + win_le32(bytes);
        const int from = win_crt_same_rtti_type(process, type, args[2], width);
        const int to = win_crt_same_rtti_type(process, type, args[3], width);
        if (!from && !to) continue;
        if (!win_crt_rtti_subobject(process, object, width, bytes, &subobject)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const uint32_t flags = win_le32(bytes + 20u);
        if (from && subobject == source && !(flags & inaccessible)) public_source = 1;
        if (!to) continue;
        if (!(flags & (inaccessible | WIN_RTTI_AMBIGUOUS))) {
            if (crosscast && crosscast != subobject) ambiguous_crosscast = 1;
            crosscast = subobject;
        }
        const uint32_t descendants = win_le32(bytes + 4u);
        uint64_t relative_array = 0u;
        if (descendants >= count - i) return XXEMUL_STATUS_INVALID_IMAGE;
        if (descendants && (flags & WIN_RTTI_HAS_HIERARCHY)) {
            uint64_t hierarchy;
            if (!win_load(process, descriptor + 24u, 4u, &hierarchy) ||
                !win_read(process, base + hierarchy, bytes, 16u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (win_le32(bytes + 8u) != descendants + 1u) return XXEMUL_STATUS_INVALID_IMAGE;
            relative_array = base + win_le32(bytes + 12u);
        }
        for (uint32_t j = 0; j <= descendants; ++j) {
            uint64_t candidate;
            if (!win_crt_rtti_base(process, base, array, i + j, &descriptor, bytes)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!win_crt_same_rtti_type(process, base + win_le32(bytes), args[2], width)) continue;
            if (!win_crt_rtti_subobject(process, object, width, bytes, &candidate)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (candidate != source) continue;
            if (relative_array && !win_crt_rtti_base(process, base, relative_array, j, &descriptor, bytes))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (j && (win_le32(bytes + 20u) & inaccessible)) continue;
            if (downcast && downcast != subobject) return XXEMUL_STATUS_OK;
            downcast = subobject;
            break;
        }
    }
    if (downcast) *result = downcast;
    else if (public_source && !ambiguous_crosscast) *result = crosscast;
    return XXEMUL_STATUS_OK;
}

/* Hardware exception actions are per thread in the Microsoft CRT. The
 * process signals share their dispositions, including both SIGABRT numbers. */
static uint64_t *win_crt_signal_slot(xxemul_windows *process, unsigned signal)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    switch (signal) {
    case 2u: return &process->crt_process_signals[0];
    case 4u: return &thread->crt_exception_signals[0];
    case 6u: case 22u: return &process->crt_process_signals[1];
    case 8u: return &thread->crt_exception_signals[1];
    case 11u: return &thread->crt_exception_signals[2];
    case 15u: return &process->crt_process_signals[2];
    case 21u: return &process->crt_process_signals[3];
    default: return NULL;
    }
}

static xxemul_status win_crt_signal_invoke(xxemul_windows *process, uint64_t callback, unsigned signal, unsigned reason)
{
    if (process->fls_pending) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_fls_frame *frame = win_fls_new_frame(process, WIN_FLS_CRT_INVALID);
    if (!frame) return XXEMUL_STATUS_LIMIT_REACHED;
    frame->callback = callback;
    frame->values[0] = signal;
    frame->values[1] = reason;
    process->fls_pending = (uint8_t)(frame - process->fls_frames + 1u);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_signal_api(xxemul_windows *process, unsigned signal, uint64_t handler, int raising, uint64_t *result)
{
    uint64_t *slot = win_crt_signal_slot(process, signal), callback;
    if (!slot || (!raising && (handler == 3u || handler == 4u || (uint32_t)handler == UINT32_MAX))) {
        *result = UINT64_MAX;
        /* Only raise reports an invalid parameter. signal fails quietly, and
         * for the two reserved numbers 1 and 3 it leaves errno alone. */
        if (raising) return win_crt_invalid_errno(process, "ucrtbase.dll", 22u);
        return signal == 1u || signal == 3u ? XXEMUL_STATUS_OK : win_crt_errno(process, 22u);
    }
    callback = *slot;
    if (!raising) {
        *result = callback;
        if (handler != 2u) *slot = handler;
        return XXEMUL_STATUS_OK;
    }
    if (!callback) return win_onexit_halt(process, 3u);
    if (callback == 1u) return XXEMUL_STATUS_OK;
    xxemul_status status = win_crt_signal_invoke(process, callback, signal, signal == 8u ? 0x8cu : 0u);
    if (status == XXEMUL_STATUS_OK && signal != 4u && signal != 11u) *slot = 0u;
    return status;
}

static xxemul_status win_crt_signal_filter(xxemul_windows *process, uint32_t code, uint64_t *result)
{
    static const unsigned float_reasons[] = {0x82u, 0x83u, 0x86u, 0x81u, 0x84u, 0x8au, 0x85u};
    unsigned signal, reason = 0u;
    if (code == 0xc0000005u) signal = 11u;
    else if (code == 0xc000001du || code == 0xc0000096u) signal = 4u;
    else if (code >= 0xc000008du && code <= 0xc0000093u) {
        signal = 8u;
        reason = float_reasons[code - 0xc000008du];
    } else return XXEMUL_STATUS_OK;
    uint64_t *slot = win_crt_signal_slot(process, signal), callback = *slot;
    if (!callback) return XXEMUL_STATUS_OK;
    *result = UINT64_MAX; /* EXCEPTION_CONTINUE_EXECUTION if the handler returns. */
    if (callback == 1u) return XXEMUL_STATUS_OK;
    xxemul_status status = win_crt_signal_invoke(process, callback, signal, reason);
    if (status == XXEMUL_STATUS_OK) *slot = 0u;
    return status;
}

static int win_crt_exception_api(xxemul_windows *process, const char *module, const char *name, const uint64_t *arg,
                                 uint64_t *result, xxemul_status *status)
{
    const uint8_t width = win_word_size(process->emulator);
    win_thread_context *thread = &process->threads[process->thread_current];
    if (win_prefix(name, "_o_")) name += 3u;
    *status = XXEMUL_STATUS_OK;
    if (!strcmp(name, "__RTDynamicCast")) {
        *status = win_crt_dynamic_cast(process, arg, result);
    } else if (!strcmp(name, "__RTCastToVoid")) {
        *status = win_crt_cast_to_void(process, arg[0], result);
    } else if (!strcmp(name, "__std_exception_copy") || !strcmp(name, "__std_exception_destroy")) {
        *status = win_crt_exception_data(process, arg[0], arg[1], !strcmp(name, "__std_exception_destroy"));
    } else if (!strcmp(name, "__uncaught_exception") || !strcmp(name, "__uncaught_exceptions") ||
               !strcmp(name, "?uncaught_exception@std@@YA_NXZ") || !strcmp(name, "?uncaught_exceptions@std@@YAHXZ")) {
        uint64_t guest = 0u;
        (void)win_load(process, win_crt_processing_throw(process, process->thread_current), 4u, &guest);
        const uint32_t count = win_crt_uncaught(process) + (uint32_t)guest;
        *result = !strcmp(name, "__uncaught_exception") || !strcmp(name, "?uncaught_exception@std@@YA_NXZ") ? count != 0u : count;
    } else if (!strcmp(name, "__processing_throw")) {
        *result = win_crt_processing_throw(process, process->thread_current);
    } else if (!strcmp(name, "__current_exception") || !strcmp(name, "__current_exception_context")) {
        const int context = !strcmp(name, "__current_exception_context");
        uint64_t slots = win_crt_exception_slots(process, process->thread_current), published;
        /* Native guest CRT code can publish the current pair in its writable
         * slots. Emulated catch funclets already have a pair on the stack. */
        if (win_load(process, slots, width, &published) && !published) {
            for (size_t i = process->seh_depth; i; --i) {
                const win_seh_frame *frame = win_seh_frame_at(process, i - 1u);
                if (frame->call_kind != WIN_SEH_CALL_CXX_CATCH && frame->call_kind != WIN_SEH_CALL_CXX_DESTROY) continue;
                slots = frame->pointers;
                break;
            }
        }
        *result = slots + (context ? width : 0u);
    } else if (!strcmp(name, "_get_terminate") || !strcmp(name, "set_terminate")) {
        *result = thread->terminate_handler ? thread->terminate_handler : win_resolve(process, "ucrtbase.dll", "abort");
        if (name[0] == 's') thread->terminate_handler = arg[0];
    } else if (!strcmp(name, "_set_se_translator")) {
        *result = thread->se_translator;
        thread->se_translator = arg[0];
    } else if (!strcmp(name, "_set_abort_behavior")) {
        const int debug = win_equal(module, "ucrtbased.dll");
        uint32_t *flags = debug ? &process->crt_debug_abort_flags : &process->crt_abort_flags;
        const uint32_t defaults = debug ? 1u : 2u;
        const uint32_t previous = *flags ^ defaults;
        const uint32_t mask = (uint32_t)arg[1];
        *result = previous;
        *flags = ((previous & ~mask) | ((uint32_t)arg[0] & mask)) ^ defaults;
    } else if (!strcmp(name, "raise") || !strcmp(name, "signal")) {
        *status = win_crt_signal_api(process, (unsigned)arg[0], arg[1], name[0] == 'r', result);
    } else if (!strcmp(name, "_seh_filter_exe") || !strcmp(name, "_seh_filter_dll") || !strcmp(name, "_XcptFilter")) {
        *status = win_crt_signal_filter(process, (uint32_t)arg[0], result);
    } else if (!strcmp(name, "_resetstkoflw")) {
        const xxemul *e = process->emulator;
        const uint64_t sp = e->arch == XXEMUL_ARCH_ARM ? e->arm.sp : e->x86.gpr[XXEMUL_X86_RSP];
        *result = win_stack_reset(process, sp);
    } else if (!strcmp(name, "terminate") || !strcmp(name, "?terminate@@YAXXZ") || !strcmp(name, "__std_terminate")) {
        *status = win_crt_terminate(process);
    } else if (!strcmp(name, "abort")) {
        const uint32_t flags = win_equal(module, "ucrtbased.dll") ? process->crt_debug_abort_flags ^ 1u : process->crt_abort_flags ^ 2u;
        /* Both paths abandon the process before any exit callback can run. */
        if (!win_crt_abort_signal(process, status))
            *status = flags & 2u ? win_seh_terminate(process, UINT32_C(0xc0000409)) : win_onexit_halt(process, 3u);
    } else if (win_prefix(name, "__xxemul_CxxException")) {
        const int thiscall = process->emulator->arch == XXEMUL_ARCH_X86 && width == 4u;
        const uint64_t object = thiscall ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : arg[0];
        if (!strcmp(name, "__xxemul_CxxExceptionWhat")) {
            if (!win_load(process, object + width, width, result)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        } else if (win_prefix(name, "__xxemul_CxxExceptionCopy")) {
            const uint64_t source = arg[thiscall ? 0u : 1u];
            uint64_t vtable;
            if (!win_load(process, source, width, &vtable) || !win_store(process, object, width, vtable))
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
            else *status = win_crt_exception_data(process, source + width, object + width, 0);
            if (*status == XXEMUL_STATUS_OK && !strcmp(name, "__xxemul_CxxExceptionCopyRegex")) {
                uint64_t code;
                if (!win_load(process, source + 3u * width, 4u, &code) || !win_store(process, object + 3u * width, 4u, code))
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
            }
            if (*status == XXEMUL_STATUS_OK && !strcmp(name, "__xxemul_CxxExceptionCopyIoFailure"))
                *status = win_crt_copy(process, object + 3u * width, source + 3u * width, 2u * width);
        } else {
            *status = win_crt_exception_data(process, object + width, 0u, 1);
            if (!strcmp(name, "__xxemul_CxxExceptionDelete")) {
                if (*status == XXEMUL_STATUS_OK && (arg[thiscall ? 0u : 1u] & 1u)) {
                    win_allocation *entry = win_find_allocation(process, object);
                    if (entry) win_allocation_release(process, entry);
                }
                *result = object;
            }
        }
    } else return 0;
    return 1;
}
