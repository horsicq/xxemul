/* _Thrd_result from the MSVC STL headers. */
enum {
    WIN_MSVC_THRD_SUCCESS = 0u,
    WIN_MSVC_THRD_BUSY = 3u,
    WIN_MSVC_THRD_ERROR = 4u
};

enum {
    WIN_MSVC_MUTEX_WAIT = 6u,
    WIN_MSVC_COND_WAIT = 7u
};

static void win_msvcp_sync_return(xxemul *emulator, uint64_t return_ip, uint64_t value)
{
    emulator->x86.ip = return_ip;
    emulator->x86.gpr[XXEMUL_X86_RSP] += win_word_size(emulator);
    emulator->x86.gpr[XXEMUL_X86_RAX] = value;
}

static xxemul_status win_msvcp_thread_call(xxemul_windows *process, win_msvcp_sync_op operation,
                                         const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    unsigned result = WIN_MSVC_THRD_ERROR;
    if (operation == WIN_MSVC_THRD_ID) {
        result = thread->id;
    } else if (operation == WIN_MSVC_THRD_YIELD) {
        win_msvcp_sync_return(emulator, return_ip, 0u);
        return win_thread_yield(process, info);
    } else {
        const uint8_t width = (uint8_t)win_word_size(emulator);
        uint64_t handle = args[0];
        /* _Thrd_t holds a HANDLE and a 32-bit ID. The x64 ABI passes the
         * 16-byte object by address, while Win32 puts both words on the stack. */
        if (width == 8u && !win_load(process, args[0], width, &handle)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const win_handle *entry = win_handle_at(process, handle);
        if (entry && entry->kind == WIN_HANDLE_THREAD && !entry->child_slot) {
            if (operation == WIN_MSVC_THRD_DETACH) {
                if (win_close_handle(process, handle)) result = WIN_MSVC_THRD_SUCCESS;
            } else if (entry->thread_finished) {
                const uint64_t code = args[width == 8u ? 1u : 2u];
                if (code && !win_store(process, code, 4u, entry->thread_exit)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (win_close_handle(process, handle)) result = WIN_MSVC_THRD_SUCCESS;
            } else if (entry->thread_slot != process->thread_current) {
                /* Retry the same guest API instruction after the scheduler
                 * observes the signaled thread handle. The argument slots live
                 * until we actually return to the guest caller. */
                thread->blocked = 2u;
                thread->deadline = UINT64_MAX;
                thread->wait_count = 1u;
                thread->wait_handles[0] = handle;
                thread->wait_all = 0u;
                thread->wait_messages = 0u;
                thread->wait_message_mask = 0u;
                thread->native_wait = 0u;
                return win_thread_yield(process, info);
            }
        }
    }
    win_msvcp_sync_return(emulator, return_ip, result);
    return XXEMUL_STATUS_OK;
}

static unsigned win_msvcp_mutex_owner_offset(const xxemul_windows *process)
{
    /* _Type is followed by aligned critical-section storage. _Thread_id
     * and _Count follow that storage in __msvc_threads_core.hpp. */
    return win_word_size(process->emulator) == 8u ? 72u : 40u;
}

static uint64_t win_msvcp_mutex_srw(const xxemul_windows *process, uint64_t mutex)
{
    /* The timed-wait helper can be linked into the guest executable and
     * calls SleepConditionVariableSRW on this embedded lock directly. */
    return mutex + 2u * win_word_size(process->emulator);
}

static int win_msvcp_mutex_read(xxemul_windows *process, uint64_t address, uint32_t *owner, uint32_t *count)
{
    uint8_t bytes[8];
    if (!address || !win_read(process, address + win_msvcp_mutex_owner_offset(process), bytes, sizeof(bytes))) return 0;
    *owner = win_le32(bytes);
    *count = win_le32(bytes + 4u);
    return 1;
}

static int win_msvcp_mutex_write(xxemul_windows *process, uint64_t address, uint32_t owner, uint32_t count)
{
    uint8_t bytes[8];
    win_put32(bytes, owner);
    win_put32(bytes + 4u, count);
    return win_write(process, address + win_msvcp_mutex_owner_offset(process), bytes, sizeof(bytes));
}

static xxemul_status win_msvcp_mutex_release(xxemul_windows *process, uint64_t mutex, uint32_t owner, uint32_t count)
{
    if (--count == 0u) {
        const xxemul_status status = win_windows_srw_release(process, win_msvcp_mutex_srw(process, mutex), 0);
        if (status != XXEMUL_STATUS_OK) return status;
        owner = UINT32_MAX;
    }
    return win_msvcp_mutex_write(process, mutex, owner, count) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_msvcp_mutex_ready(xxemul_windows *process, win_thread_context *thread)
{
    uint32_t owner, count;
    const uint64_t mutex = thread->wait_handles[0];
    if (!win_msvcp_mutex_read(process, mutex, &owner, &count)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (count) return XXEMUL_STATUS_OK;
    const int taken = win_windows_srw_take(process, win_msvcp_mutex_srw(process, mutex), 0);
    if (taken < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!taken) return XXEMUL_STATUS_OK;
    if (!win_msvcp_mutex_write(process, mutex, thread->id, 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    thread->blocked = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_msvcp_sync_block(xxemul_windows *process, uint64_t mutex, uint64_t condition,
                                         uint64_t return_ip, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    thread->blocked = condition ? WIN_MSVC_COND_WAIT : WIN_MSVC_MUTEX_WAIT;
    thread->deadline = UINT64_MAX;
    thread->wait_handles[0] = mutex;
    thread->wait_handles[1] = condition;
    win_msvcp_sync_return(process->emulator, return_ip, WIN_MSVC_THRD_SUCCESS);
    return win_thread_yield(process, info);
}

static xxemul_status win_msvcp_mutex_call(xxemul_windows *process, win_msvcp_sync_op operation,
                                         const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    const uint64_t mutex = args[0];
    const uint32_t current_id = process->threads[process->thread_current].id;
    unsigned result = WIN_MSVC_THRD_SUCCESS;
    if (operation == WIN_MSVC_MTX_INIT) {
        uint8_t bytes[80] = {0};
        const unsigned owner_offset = win_msvcp_mutex_owner_offset(process);
        win_put32(bytes, (uint32_t)args[1]);
        win_put32(bytes + owner_offset, UINT32_MAX);
        if (!mutex || !win_write(process, mutex, bytes, owner_offset + 8u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        uint32_t owner, count;
        if (!win_msvcp_mutex_read(process, mutex, &owner, &count)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (operation == WIN_MSVC_MTX_OWNS) {
            result = (unsigned)(count && owner == current_id);
        } else if (operation == WIN_MSVC_MTX_UNLOCK) {
            if (!count || owner != current_id) return XXEMUL_STATUS_INVALID_ARGUMENT;
            const xxemul_status status = win_msvcp_mutex_release(process, mutex, current_id, count);
            if (status != XXEMUL_STATUS_OK) return status;
        } else {
            const int taken = count ? 0 : win_windows_srw_take(process, win_msvcp_mutex_srw(process, mutex), 0);
            if (taken < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (taken) {
                if (!win_msvcp_mutex_write(process, mutex, current_id, 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            } else if (count && owner == current_id) {
                uint64_t type;
                if (!win_load(process, mutex, 4u, &type)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (((type & 0x100u) || type == 1u) && count < INT32_MAX) {
                    if (!win_msvcp_mutex_write(process, mutex, current_id, count + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
                } else result = WIN_MSVC_THRD_BUSY;
            } else if (operation == WIN_MSVC_MTX_TRYLOCK) {
                result = WIN_MSVC_THRD_BUSY;
            } else return win_msvcp_sync_block(process, mutex, 0u, return_ip, info);
        }
    }
    win_msvcp_sync_return(process->emulator, return_ip, result);
    return XXEMUL_STATUS_OK;
}

static void win_condition_notify(xxemul_windows *process, uint64_t condition, int broadcast)
{
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) {
        win_thread_context *thread = &process->threads[i];
        if (!thread->active || thread->wait_handles[1] != condition) continue;
        /* A signaled waiter still needs to reacquire the associated lock. */
        if (thread->blocked == WIN_MSVC_COND_WAIT) thread->blocked = WIN_MSVC_MUTEX_WAIT;
        else if (thread->blocked == WIN_WINDOWS_COND_WAIT) win_windows_lock_resume(thread);
        else continue;
        if (!broadcast) break;
    }
}

static xxemul_status win_msvcp_condition_call(xxemul_windows *process, win_msvcp_sync_op operation,
                                             const uint64_t *args, uint64_t return_ip, xxemul_step_info *info)
{
    const uint64_t condition = args[0];
    if (!condition) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint64_t condition_variable = condition + win_word_size(process->emulator);
    if (operation == WIN_MSVC_CND_INIT) {
        const unsigned size = win_word_size(process->emulator) == 8u ? 72u : 40u;
        const uint8_t bytes[72] = {0};
        if (!win_write(process, condition, bytes, size)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (operation == WIN_MSVC_CND_WAIT) {
        const uint64_t mutex = args[1];
        uint32_t owner, count;
        if (!win_msvcp_mutex_read(process, mutex, &owner, &count)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (count != 1u || owner != process->threads[process->thread_current].id) return XXEMUL_STATUS_INVALID_ARGUMENT;
        const xxemul_status status = win_msvcp_mutex_release(process, mutex, owner, count);
        if (status != XXEMUL_STATUS_OK) return status;
        return win_msvcp_sync_block(process, mutex, condition_variable, return_ip, info);
    } else {
        win_condition_notify(process, condition_variable, operation == WIN_MSVC_CND_BROADCAST);
    }
    win_msvcp_sync_return(process->emulator, return_ip, WIN_MSVC_THRD_SUCCESS);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_msvcp_condition_exit(xxemul_windows *process, win_msvcp_sync_op operation,
                                             const uint64_t *args, uint64_t return_ip)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    if (operation == WIN_MSVC_CND_REGISTER_EXIT) {
        unsigned pending = 0u;
        for (const win_stl_exit_notification *item = thread->stl_exit_notifications; item; item = item->next)
            if (++pending == 4096u) return XXEMUL_STATUS_OUT_OF_MEMORY;
        win_stl_exit_notification *item = malloc(sizeof(*item));
        if (item) {
            *item = (win_stl_exit_notification){thread->stl_exit_notifications, args[0], args[1], args[2]};
            thread->stl_exit_notifications = item;
        }
    } else if (operation == WIN_MSVC_CND_UNREGISTER_EXIT) {
        for (size_t i = 0; i < WIN_MAX_THREADS; ++i) {
            win_stl_exit_notification **link = &process->threads[i].stl_exit_notifications;
            while (*link) {
                win_stl_exit_notification *item = *link;
                if (item->mutex != args[0]) {
                    link = &item->next;
                } else {
                    *link = item->next;
                    free(item);
                }
            }
        }
    } else {
        while (thread->stl_exit_notifications) {
            win_stl_exit_notification *item = thread->stl_exit_notifications;
            uint32_t owner, count;
            if (!win_msvcp_mutex_read(process, item->mutex, &owner, &count)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!count || owner != thread->id) return XXEMUL_STATUS_INVALID_ARGUMENT;
            if (item->ready && !win_store(process, item->ready, 4u, 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            const xxemul_status status = win_msvcp_mutex_release(process, item->mutex, owner, count);
            if (status != XXEMUL_STATUS_OK) return status;
            win_condition_notify(process, item->condition + win_word_size(process->emulator), 1);
            thread->stl_exit_notifications = item->next;
            free(item);
        }
    }
    win_msvcp_sync_return(process->emulator, return_ip, 0u);
    return XXEMUL_STATUS_OK;
}

static int win_msvcp_sync_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                              xxemul_step_info *info, xxemul_status *status)
{
    const win_msvcp_sync_export *entry = api->cpp_ready ?
        (const win_msvcp_sync_export *)api->cpp_sync : win_msvcp_sync_export_of(api->module, api->name);
    if (!entry) return 0;
    const uint64_t api_ip = process->emulator->x86.ip;
    if (entry->operation >= WIN_MSVC_PERF_FREQUENCY) {
        /* The passive clock advances with both execution and guest wait time. */
        const uint64_t value = entry->operation == WIN_MSVC_PERF_FREQUENCY ? 1000000u : process->tick_clock;
        xxemul *emulator = process->emulator;
        if (win_word_size(emulator) == 4u) {
            emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(value >> 32u);
            win_msvcp_sync_return(emulator, return_ip, (uint32_t)value);
        } else {
            win_msvcp_sync_return(emulator, return_ip, value);
        }
        *status = XXEMUL_STATUS_OK;
    } else if (entry->operation <= WIN_MSVC_THRD_YIELD)
        *status = win_msvcp_thread_call(process, entry->operation, args, return_ip, info);
    else if (entry->operation <= WIN_MSVC_MTX_OWNS)
        *status = win_msvcp_mutex_call(process, entry->operation, args, return_ip, info);
    else if (entry->operation <= WIN_MSVC_CND_BROADCAST)
        *status = win_msvcp_condition_call(process, entry->operation, args, return_ip, info);
    else
        *status = win_msvcp_condition_exit(process, entry->operation, args, return_ip);
    if (*status == XXEMUL_STATUS_OK) win_seh_step_info(process, info, api_ip);
    return 1;
}

static void win_syncstream_free(xxemul_windows *process, win_syncstream_mutex *mutex)
{
    win_allocation *allocation = win_find_allocation(process, mutex->lock);
    if (allocation) win_allocation_release(process, allocation);
    free(mutex);
}

static uint64_t win_syncstream_call(xxemul_windows *process, const win_api *api, win_syncstream_op operation, uint64_t instance)
{
    const uint8_t debug = (uint8_t)win_equal(api->module, "msvcp140d_atomic_wait.dll");
    win_syncstream_mutex **link = &process->syncstream_mutexes;
    while (*link && ((*link)->instance != instance || (*link)->debug != debug)) link = &(*link)->next;
    win_syncstream_mutex *mutex = *link;
    if (operation == WIN_SYNCSTREAM_RELEASE) {
        if (mutex && --mutex->references == 0u) {
            *link = mutex->next;
            win_syncstream_free(process, mutex);
        }
        return 0u;
    }
    if (!mutex) {
        /* std::shared_mutex contains one SRWLOCK. Return guest storage so
         * the inline lock operations use the same scheduler as Win32. */
        const uint8_t width = win_word_size(process->emulator);
        mutex = (win_syncstream_mutex *)calloc(1u, sizeof(*mutex));
        if (!mutex) return 0u;
        mutex->lock = win_heap_alloc(process, width);
        if (!mutex->lock || !win_store(process, mutex->lock, width, 0u)) {
            win_syncstream_free(process, mutex);
            return 0u;
        }
        mutex->instance = instance;
        mutex->debug = debug;
        *link = mutex;
    }
    if (mutex->references == SIZE_MAX) return 0u;
    ++mutex->references;
    return mutex->lock;
}
