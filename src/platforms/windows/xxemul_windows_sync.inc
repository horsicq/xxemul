enum {
    WIN_WINDOWS_SRW_WAIT_EXCLUSIVE = 8u,
    WIN_WINDOWS_SRW_WAIT_SHARED,
    WIN_WINDOWS_COND_WAIT,
    WIN_WINDOWS_ADDRESS_WAIT,
    WIN_WINDOWS_PIPE_WAIT,
    WIN_WINDOWS_BARRIER_WAIT,
    WIN_WINDOWS_ONCE_WAIT
};

static void win_condition_notify(xxemul_windows *process, uint64_t condition, int broadcast);

static void win_windows_sync_return(xxemul *emulator, const win_api *api, uint64_t return_ip, uint64_t result)
{
    const uint64_t width = win_word_size(emulator);
    emulator->x86.ip = return_ip;
    emulator->x86.gpr[XXEMUL_X86_RSP] += width + (width == 4u && !api->caller_cleans ? api->argument_count * 4u : 0u);
    emulator->x86.gpr[XXEMUL_X86_RAX] = result;
}

static int win_windows_srw_take(xxemul_windows *process, uint64_t lock, int shared)
{
    const uint8_t width = (uint8_t)win_word_size(process->emulator);
    uint64_t state;
    if (!lock || !win_load(process, lock, width, &state)) return -1;
    /* Bit zero denotes an exclusive owner. The other bits count shared owners. */
    if (shared ? (state & 1u) != 0u : state != 0u) return 0;
    if (shared && state > (width == 8u ? UINT64_MAX : UINT32_MAX) - 2u) return -1;
    return win_store(process, lock, width, shared ? state + 2u : 1u) ? 1 : -1;
}

static xxemul_status win_windows_srw_release(xxemul_windows *process, uint64_t lock, int shared)
{
    const uint8_t width = (uint8_t)win_word_size(process->emulator);
    uint64_t state;
    if (!lock || !win_load(process, lock, width, &state)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (shared ? state < 2u || (state & 1u) != 0u : state != 1u) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return win_store(process, lock, width, shared ? state - 2u : 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

/* The third saved wait slot normally holds the SRW shared flag. */
enum { WIN_WINDOWS_COND_CRITICAL = 2u };

static void win_windows_lock_resume(win_thread_context *thread)
{
    if (thread->wait_handles[2] == WIN_WINDOWS_COND_CRITICAL)
        thread->blocked = WIN_WINDOWS_CRITICAL_WAIT;
    else
        thread->blocked = thread->wait_handles[2] ? WIN_WINDOWS_SRW_WAIT_SHARED : WIN_WINDOWS_SRW_WAIT_EXCLUSIVE;
    thread->deadline = UINT64_MAX;
}

static xxemul_status win_windows_sync_ready(xxemul_windows *process, win_thread_context *thread)
{
    if ((thread->blocked == WIN_WINDOWS_COND_WAIT || thread->blocked == WIN_WINDOWS_ADDRESS_WAIT) &&
        thread->deadline <= process->scheduler_tick) {
        thread->last_error = 1460u; /* ERROR_TIMEOUT */
        thread->cpu.gpr[XXEMUL_X86_RAX] = 0u;
        if (thread->blocked == WIN_WINDOWS_COND_WAIT) win_windows_lock_resume(thread);
        else thread->blocked = 0u;
    }
    if (thread->suspended) return XXEMUL_STATUS_OK;
    if (thread->blocked == WIN_WINDOWS_SRW_WAIT_EXCLUSIVE || thread->blocked == WIN_WINDOWS_SRW_WAIT_SHARED) {
        const int taken = win_windows_srw_take(process, thread->wait_handles[0], thread->blocked == WIN_WINDOWS_SRW_WAIT_SHARED);
        if (taken < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (taken) thread->blocked = 0u;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_tp_invoke(xxemul_windows *process, uint64_t sp, uint64_t target, uint64_t trap,
                                   const uint64_t *args, unsigned count);

static void win_windows_sync_wake(xxemul_windows *process, unsigned reason, uint64_t object)
{
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) {
        win_thread_context *thread = &process->threads[i];
        if (thread->active && thread->blocked == reason && thread->wait_handles[0] == object) thread->blocked = 0u;
    }
}

static xxemul_status win_windows_once_invoke(xxemul_windows *process, const uint64_t *args, uint64_t return_ip)
{
    xxemul *emulator = process->emulator;
    const uint8_t width = win_word_size(emulator);
    uint64_t sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    /* Keep the continuation on this worker's stack so callbacks may yield or
     * initialize a second object. The helper adds the Win64 home space below it. */
    if (sp < 4u * width) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t frame = (sp - 4u * width) & ~(uint64_t)(width == 8u ? 15u : 3u);
    uint64_t callback[] = {args[0], args[2], args[3]};
    if (!win_store(process, frame, width, sp) || !win_store(process, frame + width, width, return_ip) ||
        !win_store(process, frame + 2u * width, width, args[0]) || !win_store(process, frame + 3u * width, width, args[3]) ||
        (args[3] && !win_store(process, args[3], width, 0u)) || !win_store(process, args[0], width, 1u))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_tp_invoke(process, frame, args[1], WIN_ONCE_RETURN_OFFSET, callback, 3u);
}

static xxemul_status win_windows_once_return(xxemul_windows *process, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    const uint8_t width = win_word_size(emulator);
    uint64_t frame = emulator->x86.gpr[XXEMUL_X86_RSP] + (width == 8u ? 32u : 0u);
    uint64_t sp, return_ip, once, output, context = 0u, ip = emulator->x86.ip;
    int success = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX] != 0u;
    if (!win_load(process, frame, width, &sp) || !win_load(process, frame + width, width, &return_ip) ||
        !win_load(process, frame + 2u * width, width, &once) || !win_load(process, frame + 3u * width, width, &output) ||
        (success && output && !win_load(process, output, width, &context))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (context & 3u) {
        success = 0;
        if (win_set_last_error(process, width, 87u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!win_store(process, once, width, success ? context | 2u : 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_windows_sync_wake(process, WIN_WINDOWS_ONCE_WAIT, once);
    emulator->x86.gpr[XXEMUL_X86_RAX] = (uint64_t)success;
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp + (width == 8u ? 8u : 20u);
    emulator->x86.ip = return_ip;
    win_seh_step_info(process, info, ip);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_windows_barrier_call(xxemul_windows *process, win_windows_sync_op operation, const win_api *api,
                                             const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    uint64_t barrier = args[0], total, arrived;
    const uint8_t width = win_word_size(process->emulator);
    int valid;
    if (!barrier || !win_memory_span(process, barrier, 8u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    /* The cooperative scheduler always yields instead of burning spin cycles.
     * Store the participant count and number of arrivals in the guest barrier. */
    if (operation == WIN_WINDOWS_BARRIER_INIT) {
        total = (uint32_t)args[1];
        valid = (int32_t)total > 0 && (int32_t)args[2] >= -1;
        if (valid && (!win_store(process, barrier, 4u, total) || !win_store(process, barrier + 4u, 4u, 0u)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        if (!win_load(process, barrier, 4u, &total) || !win_load(process, barrier + 4u, 4u, &arrived))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        valid = total && arrived < total;
        if (operation == WIN_WINDOWS_BARRIER_DELETE) {
            valid = valid && !arrived;
            if (valid && !win_store(process, barrier, 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            uint32_t flags = (uint32_t)args[1];
            valid = valid && !(flags & ~7u) && (flags & 3u) != 3u;
            if (valid && ++arrived < total) {
                if (win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                if (!win_store(process, barrier + 4u, 4u, arrived)) return XXEMUL_STATUS_ADDRESS_FAULT;
                win_thread_context *thread = &process->threads[process->thread_current];
                thread->blocked = WIN_WINDOWS_BARRIER_WAIT;
                thread->wait_handles[0] = barrier;
                thread->deadline = UINT64_MAX;
                win_windows_sync_return(process->emulator, api, return_ip, 0u);
                return win_thread_yield(process, info);
            }
            if (valid) {
                /* Reset before waking this generation. Only the last arrival returns TRUE. */
                if (!win_store(process, barrier + 4u, 4u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                win_windows_sync_wake(process, WIN_WINDOWS_BARRIER_WAIT, barrier);
            }
        }
    }
    if (!valid && win_set_last_error(process, width, 87u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_windows_sync_return(process->emulator, api, return_ip, (uint64_t)valid);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_windows_once_call(xxemul_windows *process, win_windows_sync_op operation, const win_api *api,
                                          const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    enum { CHECK_ONLY = 1u, ASYNC = 2u, INIT_FAILED = 4u, PENDING = 1u, COMPLETE = 2u, PENDING_ASYNC = 3u };
    const uint8_t width = (uint8_t)win_word_size(process->emulator);
    const uint64_t once = args[0];
    const int execute = operation == WIN_WINDOWS_ONCE_EXECUTE;
    const uint32_t flags = execute ? 0u : (uint32_t)args[1];
    uint64_t value;
    uint64_t result = 1u;
    if (!once) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (operation == WIN_WINDOWS_ONCE_INIT) {
        if (!win_store(process, once, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        if (!win_load(process, once, width, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const unsigned state = (unsigned)(value & 3u);
        if (operation == WIN_WINDOWS_ONCE_BEGIN || execute) {
            if ((flags & ~(uint32_t)(CHECK_ONLY | ASYNC)) || flags == (CHECK_ONLY | ASYNC)) {
                result = 0u;
                if (win_set_last_error(process, width, 87u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (state == COMPLETE) {
                if ((!execute && !win_store(process, args[2], 4u, 0u)) ||
                    (args[3] && !win_store(process, args[3], width, value & ~UINT64_C(3)))) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (flags == CHECK_ONLY || (state == PENDING_ASYNC && flags != ASYNC) ||
                       (state == PENDING && flags == ASYNC)) {
                result = 0u;
                if (win_set_last_error(process, width, 31u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (state == PENDING) {
                if (win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                win_thread_context *thread = &process->threads[process->thread_current];
                thread->blocked = WIN_WINDOWS_ONCE_WAIT;
                thread->wait_handles[0] = once;
                thread->deadline = UINT64_MAX;
                /* Complete wakes the waiter to recheck the committed context. */
                return win_thread_yield(process, info);
            } else if (execute) {
                return win_windows_once_invoke(process, args, return_ip);
            } else {
                if (!win_store(process, args[2], 4u, 1u) ||
                    (args[3] && !win_store(process, args[3], width, 0u)) ||
                    !win_store(process, once, width, flags == ASYNC ? PENDING_ASYNC : PENDING))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
            }
        } else {
            const uint64_t context = args[2];
            const int async = state == PENDING_ASYNC;
            if (flags & ~(uint32_t)(ASYNC | INIT_FAILED) || (context & 3u) ||
                ((flags & INIT_FAILED) && (context || (flags & ASYNC))) ||
                (state != PENDING && !async) || async != ((flags & ASYNC) != 0u)) {
                result = 0u;
                if (win_set_last_error(process, width, 87u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else {
                if (!win_store(process, once, width, flags & INIT_FAILED ? 0u : context | COMPLETE))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                win_windows_sync_wake(process, WIN_WINDOWS_ONCE_WAIT, once);
            }
        }
    }
    win_windows_sync_return(process->emulator, api, return_ip, result);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_windows_lock_call(xxemul_windows *process, win_windows_sync_op operation, const win_api *api,
                                          const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    const uint8_t width = (uint8_t)win_word_size(emulator);
    const uint64_t object = args[0];
    uint64_t result = 0u;
    if (!object) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (operation == WIN_WINDOWS_SRW_INIT || operation == WIN_WINDOWS_COND_INIT) {
        if (!win_store(process, object, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (operation == WIN_WINDOWS_COND_SLEEP || operation == WIN_WINDOWS_COND_SLEEP_CS) {
        const int critical = operation == WIN_WINDOWS_COND_SLEEP_CS;
        if (!critical && (args[3] & ~UINT64_C(1))) {
            if (win_set_last_error(process, width, 87u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
        } else {
            if (win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            win_thread_context *thread = &process->threads[process->thread_current];
            xxemul_status released;
            if (critical) {
                win_critical_section *entry = win_critical_at(process, args[1]);
                if (!entry || entry->owner_id != thread->id || entry->recursion != 1u) {
                    if (win_set_last_error(process, width, 87u) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
                    win_windows_sync_return(emulator, api, return_ip, 0u);
                    return XXEMUL_STATUS_OK;
                }
                entry->recursion = 0u;
                entry->owner_id = 0u;
                released = win_critical_write(process, entry);
            } else {
                released = win_windows_srw_release(process, args[1], args[3] != 0u);
            }
            if (released != XXEMUL_STATUS_OK) return released;
            thread->blocked = WIN_WINDOWS_COND_WAIT;
            thread->wait_handles[0] = args[1];
            thread->wait_handles[1] = object;
            thread->wait_handles[2] = critical ? WIN_WINDOWS_COND_CRITICAL : args[3];
            thread->deadline = (uint32_t)args[2] == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + (uint32_t)args[2];
            win_windows_sync_return(emulator, api, return_ip, 1u);
            return win_thread_yield(process, info);
        }
    } else if (operation == WIN_WINDOWS_COND_WAKE_ONE || operation == WIN_WINDOWS_COND_WAKE_ALL) {
        win_condition_notify(process, object, operation == WIN_WINDOWS_COND_WAKE_ALL);
    } else if (operation == WIN_WINDOWS_SRW_RELEASE_EXCLUSIVE || operation == WIN_WINDOWS_SRW_RELEASE_SHARED) {
        const xxemul_status released = win_windows_srw_release(process, object, operation == WIN_WINDOWS_SRW_RELEASE_SHARED);
        if (released != XXEMUL_STATUS_OK) return released;
    } else {
        const int shared = operation == WIN_WINDOWS_SRW_ACQUIRE_SHARED || operation == WIN_WINDOWS_SRW_TRY_SHARED;
        const int attempt = operation == WIN_WINDOWS_SRW_TRY_SHARED || operation == WIN_WINDOWS_SRW_TRY_EXCLUSIVE;
        const int taken = win_windows_srw_take(process, object, shared);
        if (taken < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (attempt) result = (uint64_t)taken;
        else if (!taken) {
            if (win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            win_thread_context *thread = &process->threads[process->thread_current];
            thread->wait_handles[0] = object;
            thread->wait_handles[2] = (uint64_t)shared;
            win_windows_lock_resume(thread);
            win_windows_sync_return(emulator, api, return_ip, 0u);
            return win_thread_yield(process, info);
        }
    }
    win_windows_sync_return(emulator, api, return_ip, result);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_windows_address_call(xxemul_windows *process, win_windows_sync_op operation, const win_api *api,
                                              const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    uint64_t result = 0u;
    if (operation == WIN_WINDOWS_ADDRESS_SLEEP) {
        const uint64_t size = args[2];
        const uint32_t timeout = (uint32_t)args[3];
        uint64_t actual, expected;
        uint32_t error = 0u;
        if (size != 1u && size != 2u && size != 4u && size != 8u) error = 87u;
        else if (!win_load(process, args[0], (uint8_t)size, &actual) ||
                 !win_load(process, args[1], (uint8_t)size, &expected)) error = 998u;
        else if (actual != expected) result = 1u;
        else if (!timeout) error = 1460u;
        else {
            if (win_dll_thread_active(process)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            win_thread_context *thread = &process->threads[process->thread_current];
            /* Comparison and registration happen in one scheduler step, so
             * a notifier cannot run in between and leave a stranded waiter. */
            thread->wait_handles[0] = args[0];
            thread->blocked = WIN_WINDOWS_ADDRESS_WAIT;
            thread->deadline = timeout == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + timeout;
            win_windows_sync_return(emulator, api, return_ip, 1u);
            return win_thread_yield(process, info);
        }
        if (error && win_set_last_error(process, win_word_size(emulator), error) != XXEMUL_STATUS_OK)
            return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) {
            win_thread_context *thread = &process->threads[i];
            if (thread->active && thread->blocked == WIN_WINDOWS_ADDRESS_WAIT && thread->wait_handles[0] == args[0]) {
                thread->blocked = 0u;
                if (operation == WIN_WINDOWS_ADDRESS_WAKE_ONE) break;
            }
        }
    }
    win_windows_sync_return(emulator, api, return_ip, result);
    return XXEMUL_STATUS_OK;
}

static int win_windows_sync_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                                xxemul_step_info *info, xxemul_status *status)
{
    const win_windows_sync_export *entry = win_windows_sync_export_of(api->name);
    if (!entry) return 0;
    const uint64_t ip = process->emulator->x86.ip;
    if (entry->operation <= WIN_WINDOWS_ONCE_COMPLETE)
        *status = win_windows_once_call(process, entry->operation, api, args, return_ip, info);
    else if (entry->operation <= WIN_WINDOWS_BARRIER_DELETE)
        *status = win_windows_barrier_call(process, entry->operation, api, args, return_ip, info);
    else if (entry->operation <= WIN_WINDOWS_COND_WAKE_ALL)
        *status = win_windows_lock_call(process, entry->operation, api, args, return_ip, info);
    else {
        if (api->name[0] == '_' && !win_msvcp_atomic_wait_module(api->module)) return 0;
        *status = win_windows_address_call(process, entry->operation, api, args, return_ip, info);
    }
    if (*status == XXEMUL_STATUS_OK) win_seh_step_info(process, info, ip);
    return 1;
}

static xxemul_status win_msvcp_chore_submit(xxemul_windows *process, win_msvcp_task_op operation, uint64_t chore, uint64_t *result)
{
    const uint8_t width = (uint8_t)win_word_size(process->emulator);
    uint64_t work;
    if (!chore || !win_load(process, chore, width, &work)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (operation == WIN_MSVC_TASK_RELEASE) {
        if (work && (!win_store(process, chore, width, 0u) || !win_close_handle(process, work)))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        return XXEMUL_STATUS_OK;
    }
    if ((operation == WIN_MSVC_TASK_SCHEDULE && work) || (operation == WIN_MSVC_TASK_RESCHEDULE && !work)) {
        *result = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!work && !win_store(process, chore, width, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;

    /* _Threadpool_chore is three pointer-width fields. Its desktop worker
     * invokes the cdecl callback with the stored data on a separate thread. */
    uint64_t args[6] = {0u};
    if (!win_load(process, chore + width, width, &args[2]) ||
        !win_load(process, chore + 2u * width, width, &args[3])) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!args[2]) {
        *result = 87u;
        return XXEMUL_STATUS_OK;
    }
    uint64_t handle = 0u;
    const xxemul_status status = win_thread_create(process, args, &handle, 0u, 1);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!handle) *result = process->last_error ? process->last_error : 8u;
    else if (operation == WIN_MSVC_TASK_RESCHEDULE) {
        (void)win_close_handle(process, handle);
    } else if (!win_store(process, chore, width, handle)) {
        (void)win_close_handle(process, handle);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_msvcp_capture_callstack(xxemul_windows *process, const uint64_t *args, uint64_t return_ip,
                                                uint64_t *result, uint32_t *hash)
{
    const uint8_t width = (uint8_t)win_word_size(process->emulator);
    const uint32_t skip = (uint32_t)args[1];
    const uint32_t requested = (uint32_t)args[2];
    const uint32_t count = requested > UINT16_MAX ? UINT16_MAX : requested;
    if (!count || skip > UINT16_MAX) return XXEMUL_STATUS_OK;

    uint64_t high, low;
    const uint64_t teb = win_current_teb(process);
    if (!win_load(process, teb + width, width, &high) || !win_load(process, teb + 2u * width, width, &low))
        return XXEMUL_STATUS_ADDRESS_FAULT;

    /* The actual STL asks RtlCaptureStackBackTrace to omit its own wrapper.
     * Our wrapper is a thunk, so begin with its guest return state. */
    xxemul_x86_state walk = process->emulator->x86;
    walk.ip = return_ip;
    walk.gpr[XXEMUL_X86_RSP] += width;
    for (uint32_t index = 0u; walk.ip && *result < count; ++index) {
        const uint64_t sp = walk.gpr[XXEMUL_X86_RSP];
        if (sp < low || sp > high || walk.ip == process->process_return || walk.ip == process->thread_return ||
            !xxemul_windows_memory_access(process, walk.ip - 1u, 1u, 8u, 0)) break;
        if (index >= skip) {
            const uint64_t offset = *result * width;
            if (!args[0] || args[0] > UINT64_MAX - offset || !win_store(process, args[0] + offset, width, walk.ip))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (hash) *hash += (uint32_t)walk.ip;
            ++*result;
            if (*result == count) break;
        }
        if (width == 8u) {
            uint64_t base = 0u;
            const uint64_t pc = walk.ip - 1u;
            xxemul_windows_runtime_function64 function = {0};
            xxemul_windows_unwind64_result unwind;
            if (win_seh_lookup64(process, pc, &base, &function) != XXEMUL_STATUS_OK ||
                xxemul_windows_unwind64_virtual_unwind(win_seh_reader, process, base, pc, &function, 0u,
                                                       &walk, &unwind) != XXEMUL_STATUS_OK) break;
            if (walk.gpr[XXEMUL_X86_RSP] <= sp) break;
        } else {
            const uint64_t frame = walk.gpr[XXEMUL_X86_RBP];
            uint64_t older, pc;
            if ((frame & 3u) || frame < sp || frame > high || high - frame < 8u ||
                !win_load(process, frame, 4u, &older) || !win_load(process, frame + 4u, 4u, &pc)) break;
            walk.gpr[XXEMUL_X86_RSP] = frame + 8u;
            walk.gpr[XXEMUL_X86_RBP] = older;
            walk.ip = pc;
        }
    }
    return XXEMUL_STATUS_OK;
}

static int win_msvcp_task_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                              xxemul_step_info *info, xxemul_status *status)
{
    const win_msvcp_task_export *entry = win_msvcp_task_export_of(api);
    const int rtl_capture = !strcmp(api->name, "RtlCaptureStackBackTrace");
    if (!entry && !rtl_capture) return 0;
    xxemul *emulator = process->emulator;
    const uint64_t ip = emulator->x86.ip;
    uint64_t result = 0u;
    *status = XXEMUL_STATUS_OK;
    if (rtl_capture) {
        const uint64_t frame_args[] = {args[2], args[0], args[1]};
        uint32_t hash = 0u;
        *status = win_msvcp_capture_callstack(process, frame_args, return_ip, &result, args[3] ? &hash : NULL);
        if (*status == XXEMUL_STATUS_OK && args[3] && !win_store(process, args[3], 4u, hash))
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (entry->operation == WIN_MSVC_TASK_ID) {
        result = process->threads[process->thread_current].id;
    } else if (entry->operation == WIN_MSVC_TASK_CONTEXT_INIT) {
        const uint8_t width = (uint8_t)win_word_size(emulator);
        const uint8_t bytes[9] = {0}; /* Null desktop context and false inline flag. */
        result = emulator->x86.gpr[XXEMUL_X86_RCX];
        if (!win_write(process, result, bytes, width + 1u)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (entry->operation == WIN_MSVC_TASK_CAPTURE_STACK) {
        *status = win_msvcp_capture_callstack(process, args, return_ip, &result, NULL);
    } else if (entry->operation >= WIN_MSVC_TASK_SCHEDULE && entry->operation <= WIN_MSVC_TASK_RELEASE) {
        *status = win_msvcp_chore_submit(process, entry->operation, args[0], &result);
    } else if (entry->operation == WIN_MSVC_TASK_UNOBSERVED) {
        *status = win_seh_terminate(process, UINT32_C(0xc0000409));
        return 1;
    }
    /* The desktop DLL does not capture COM contexts or emit task log events. */
    if (*status == XXEMUL_STATUS_OK) {
        win_windows_sync_return(emulator, api, return_ip, result);
        win_seh_step_info(process, info, ip);
    }
    return 1;
}
