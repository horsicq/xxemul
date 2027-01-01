/* The guest scheduler owns pools and their workers. Queueing a callback never
 * runs guest code synchronously on the submitting thread. */
enum { WIN_TP_IDLE = WIN_WINDOWS_ONCE_WAIT + 1u, WIN_TP_CALLBACK_WAIT };
enum { WIN_MULTIMEDIA_CALLBACK = 1, WIN_MULTIMEDIA_EVENT = 2, WIN_MULTIMEDIA_SYNCHRONOUS = 4 };
typedef enum win_tp_kind { WIN_TP_WORK, WIN_TP_TIMER, WIN_TP_WAIT, WIN_TP_SIMPLE, WIN_TP_QUEUE } win_tp_kind;

struct win_tp_pool {
    win_tp_pool *next;
    uint64_t id, stack_reserve, stack_commit;
    uint32_t minimum, maximum;
    size_t workers, working, objects, queued;
    uint8_t closed;
};

struct win_tp_group {
    win_tp_group *next, *parent;
    uint64_t id, cleanup, return_ip, return_sp;
    uint32_t owner;
    uint8_t cancel_members;
};

struct win_tp_object {
    win_tp_object *next, *queue_owner;
    uint64_t completion;
    win_tp_pool *pool;
    win_tp_group *group;
    win_tp_kind kind;
    uint64_t id, callback, context, cancel, finalizer, deadline, wait_handle;
    size_t pending, running, in_flight, waiters;
    uint32_t period;
    uint8_t armed, closed, priority, flags, timer_set, legacy;
    uint8_t multimedia; /* timeSetEvent: WIN_MULTIMEDIA_* */
};

struct win_tp_job {
    win_tp_job *next;
    win_tp_object *object;
    uint64_t id;
    uint64_t deferred[WIN_TP_RETURN_LIBRARY - WIN_TP_RETURN_EVENT + 1u];
    uint32_t wait_status, semaphore_count;
    uint8_t associated, long_running, finalized;
};

struct win_tp_state {
    win_tp_pool default_pool;
    win_tp_group *groups;
    win_tp_object *objects;
    win_tp_job *queue, **queue_tail;
    uint32_t next_id;
};

static win_tp_state *win_threadpool_state(xxemul_windows *process)
{
    if (!process->threadpool) {
        win_tp_state *state = (win_tp_state *)calloc(1u, sizeof(*state));
        if (!state) return NULL;
        state->queue_tail = &state->queue;
        state->default_pool.maximum = WIN_MAX_THREADS - 1u;
        state->next_id = UINT32_C(0x74000000);
        process->threadpool = state;
    }
    return process->threadpool;
}

static uint64_t win_tp_id(win_tp_state *state)
{
    if (state->next_id >= UINT32_C(0x7ffffff0)) return 0u;
    state->next_id += 16u;
    return state->next_id;
}

static void win_threadpool_destroy(xxemul_windows *process)
{
    win_tp_state *state = process->threadpool;
    if (!state) return;
    while (state->queue) {
        win_tp_job *job = state->queue;
        state->queue = job->next;
        free(job);
    }
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) free(process->threads[i].tp_job);
    while (state->objects) {
        win_tp_object *object = state->objects;
        state->objects = object->next;
        free(object);
    }
    while (state->groups) {
        win_tp_group *group = state->groups;
        state->groups = group->next;
        free(group);
    }
    while (state->default_pool.next) {
        win_tp_pool *pool = state->default_pool.next;
        state->default_pool.next = pool->next;
        free(pool);
    }
    free(state);
}

static win_tp_pool *win_tp_pool_at(win_tp_state *state, uint64_t id)
{
    for (win_tp_pool *pool = &state->default_pool; pool; pool = pool->next)
        if (pool->id == id && !pool->closed) return pool;
    return NULL;
}

static win_tp_group *win_tp_group_at(win_tp_state *state, uint64_t id)
{
    for (win_tp_group *group = state->groups; group; group = group->next)
        if (group->id == id) return group;
    return NULL;
}

static win_tp_object *win_tp_object_at(win_tp_state *state, uint64_t id, win_tp_kind kind)
{
    for (win_tp_object *object = state->objects; object; object = object->next)
        if (object->id == id && !object->closed && object->kind == kind) return object;
    return NULL;
}

static void win_tp_reap(win_tp_state *state)
{
    win_tp_object **object_link = &state->objects;
    win_tp_pool **pool_link = &state->default_pool.next;
    while (*object_link) {
        win_tp_object *object = *object_link;
        if (object->closed && !object->group && !object->pending && !object->in_flight && !object->waiters) {
            --object->pool->objects;
            *object_link = object->next;
            free(object);
        } else object_link = &object->next;
    }
    while (*pool_link) {
        win_tp_pool *pool = *pool_link;
        if (pool->closed && !pool->objects && !pool->workers) {
            *pool_link = pool->next;
            free(pool);
        } else pool_link = &pool->next;
    }
}

static int win_tp_enqueue(xxemul_windows *process, win_tp_object *object, uint32_t wait_status)
{
    win_tp_state *state = process->threadpool;
    const uint64_t id = win_tp_id(state);
    win_tp_job *job = id ? (win_tp_job *)calloc(1u, sizeof(*job)) : NULL;
    if (!job) return 0;
    job->object = object;
    job->id = id;
    job->wait_status = wait_status;
    *state->queue_tail = job;
    state->queue_tail = &job->next;
    ++object->pending;
    ++object->pool->queued;
    process->threadpool_active = 1u;
    return 1;
}

static win_tp_job *win_tp_dequeue(win_tp_state *state, win_tp_job **link)
{
    win_tp_job *job = *link;
    *link = job->next;
    if (!*link) state->queue_tail = link;
    --job->object->pending;
    --job->object->pool->queued;
    return job;
}

static void win_tp_cancel(win_tp_state *state, win_tp_object *object)
{
    win_tp_job **link = &state->queue;
    if (!object->pending) return;
    while (*link && object->pending) {
        if ((*link)->object == object) free(win_tp_dequeue(state, link));
        else link = &(*link)->next;
    }
}

static int win_tp_start_worker(xxemul_windows *process, win_tp_pool *pool)
{
    const uint64_t args[6] = {0u, pool->stack_reserve, process->runtime_base + WIN_TP_WORKER_OFFSET, 0u,
                              pool->stack_reserve ? 0x10000u : 0u, 0u}; /* STACK_SIZE_PARAM_IS_A_RESERVATION */
    const uint32_t last_error = process->last_error;
    uint64_t handle = 0u;
    xxemul_status status = win_thread_create(process, args, &handle, 0u, 0);
    process->last_error = last_error;
    if (status != XXEMUL_STATUS_OK || !handle) return 0;
    win_thread_context *thread = &process->threads[process->handles[(size_t)(handle - 0x100u)].thread_slot];
    thread->tp_pool = pool;
    thread->blocked = WIN_TP_IDLE;
    thread->deadline = UINT64_MAX;
    ++pool->workers;
    (void)win_close_handle(process, handle);
    return 1;
}

static int win_tp_long_running(xxemul_windows *process, win_tp_pool *pool)
{
    return pool->working < pool->workers || (pool->workers < pool->maximum && win_tp_start_worker(process, pool));
}

static uint64_t win_tp_add_delay(uint64_t now, uint64_t delay)
{
    return delay >= UINT64_MAX - now ? UINT64_MAX - 1u : now + delay;
}

static int win_tp_deadline(xxemul_windows *process, uint64_t address, uint64_t *deadline)
{
    uint64_t ticks;
    *deadline = UINT64_MAX;
    if (!address) return 1;
    if (!win_load(process, address, 8u, &ticks)) return 0;
    if (ticks >> 63u) ticks = 0u - ticks;
    else {
        uint64_t now;
        if (!win_current_filetime(process, &now)) return 0;
        ticks = ticks > now ? ticks - now : 0u;
    }
    *deadline = win_tp_add_delay(process->scheduler_tick, ticks / 10000u + (uint64_t)(ticks % 10000u != 0u));
    return 1;
}

static int win_tp_group_busy(const win_tp_state *state, const win_tp_group *group)
{
    for (const win_tp_object *object = state->objects; object; object = object->next)
        /* Disassociation releases waits on the object. The callback remains
         * part of the cleanup group until its worker finishes it. */
        if (object->group == group && (object->pending || object->in_flight)) return 1;
    return 0;
}

static xxemul_status win_threadpool_schedule(xxemul_windows *process, uint64_t *earliest)
{
    win_tp_state *state = process->threadpool;
    if (!state || !process->threadpool_active || process->dll_exiting || process->fls_process_exiting) return XXEMUL_STATUS_OK;
    size_t app = 0u;
    while (app < WIN_MAX_THREADS && (!process->threads[app].active || process->threads[app].tp_pool)) ++app;
    if (app == WIN_MAX_THREADS) return XXEMUL_STATUS_OK;
    int active = 0;
    for (win_tp_object *object = state->objects; object; object = object->next) {
        if (!object->armed || (object->kind == WIN_TP_TIMER && object->pending)) continue;
        win_handle *handle = object->wait_handle ? win_handle_at(process, object->wait_handle) : NULL;
        const int signaled = handle && win_sync_ready(process, handle, 0u);
        if (signaled || object->deadline <= process->scheduler_tick) {
            if (object->multimedia & WIN_MULTIMEDIA_EVENT) {
                win_handle *event = win_handle_at(process, object->context);
                if (event && event->kind == WIN_HANDLE_EVENT) event->signaled = 1u;
                object->closed = !object->period;
            } else if (!win_tp_enqueue(process, object, object->kind == WIN_TP_TIMER || signaled ? 0u : 0x102u))
                return XXEMUL_STATUS_OUT_OF_MEMORY;
            if (signaled) (void)win_sync_consume(handle, 0u);
            if (object->period) object->deadline = win_tp_add_delay(process->scheduler_tick, object->period);
            else object->armed = 0u;
        }
        if (object->armed && !object->pending && object->deadline < *earliest) *earliest = object->deadline;
        active |= object->armed != 0u;
    }
    for (win_tp_pool *pool = &state->default_pool; pool; pool = pool->next) {
        size_t keep_idle = pool->closed && !pool->objects ? 0u : pool->minimum > 1u ? pool->minimum : 1u;
        size_t dispatch = pool->maximum > pool->working ? pool->maximum - pool->working : 0u;
        if (dispatch > pool->queued) dispatch = pool->queued;
        while (pool->workers < pool->maximum &&
               (pool->queued > pool->workers - pool->working || (!pool->closed && pool->workers < pool->minimum)))
            if (!win_tp_start_worker(process, pool)) break;
        for (size_t i = 1u; i < WIN_MAX_THREADS; ++i) {
            win_thread_context *thread = &process->threads[i];
            if (!thread->active || thread->tp_pool != pool) continue;
            active |= thread->tp_retiring != 0u;
            if (thread->blocked != WIN_TP_IDLE) continue;
            if (dispatch) {
                --dispatch;
                thread->blocked = 0u;
            } else if (thread->tp_persistent && !(pool->closed && !pool->objects)) {
                if (keep_idle) --keep_idle;
            } else if (keep_idle) --keep_idle;
            else {
                thread->tp_retiring = 1u;
                thread->blocked = 0u;
                active = 1;
            }
        }
        active |= pool->queued != 0u || pool->working != 0u;
    }
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) {
        win_thread_context *thread = &process->threads[i];
        if (!thread->active || thread->blocked != WIN_TP_CALLBACK_WAIT) continue;
        if (thread->tp_wait) {
            win_tp_object *object = thread->tp_wait;
            if (object->pending || object->running) continue;
            --object->waiters;
            thread->tp_wait = NULL;
        } else if (win_tp_group_busy(state, thread->tp_cleanup)) continue;
        thread->blocked = 0u;
    }
    win_tp_reap(state);
    process->threadpool_active = (uint8_t)active;
    return XXEMUL_STATUS_OK;
}

static void win_timer_queue_signal(xxemul_windows *p, win_tp_object *object)
{
    if (!object->running && object->completion) {
        win_handle *event = win_handle_at(p, object->completion);
        if (event && event->kind == WIN_HANDLE_EVENT) event->signaled = 1u;
        object->completion = 0u;
    }
}

static void win_tp_finish_job(xxemul_windows *process, win_thread_context *thread)
{
    win_tp_job *job = thread->tp_job;
    if (!job) return;
    if (job->associated) --job->object->running;
    --job->object->in_flight;
    if (job->object->legacy) {
        win_timer_queue_signal(process, job->object);
        win_tp_object *queue = job->object->queue_owner;
        if (queue) {
            --queue->running;
            --queue->in_flight;
            win_timer_queue_signal(process, queue);
        }
    }
    --job->object->pool->working;
    if (job->object->kind == WIN_TP_SIMPLE || (job->object->multimedia && !job->object->period)) {
        job->object->closed = 1u;
        job->object->group = NULL;
    }
    free(job);
    thread->tp_job = NULL;
}

static void win_threadpool_abandon_thread(xxemul_windows *process, win_thread_context *thread)
{
    if (thread->tp_wait) {
        --thread->tp_wait->waiters;
        thread->tp_wait = NULL;
    }
    while (thread->tp_cleanup) {
        win_tp_group *group = thread->tp_cleanup;
        for (win_tp_object *object = process->threadpool->objects; object; object = object->next)
            if (object->group == group) object->group = NULL;
        thread->tp_cleanup = group->parent;
        group->owner = 0u;
    }
    if (thread->tp_pool) {
        win_tp_finish_job(process, thread);
        --thread->tp_pool->workers;
        thread->tp_pool = NULL;
    }
}

static xxemul_status win_tp_invoke(xxemul_windows *process, uint64_t sp, uint64_t target, uint64_t trap,
                                  const uint64_t *args, unsigned count)
{
    xxemul *emulator = process->emulator;
    const uint8_t width = win_word_size(emulator);
    if (emulator->arch == XXEMUL_ARCH_ARM)
        return win_arm_invoke(process, sp & ~(uint64_t)(width * 2u - 1u), target, trap, args, count);
    /* A Win64 callee needs its four home slots and arrives eight bytes off the
     * 16-byte boundary. Keep x86 arguments in the ordinary stdcall frame. */
    const uint64_t frame = width == 8u ? (count > 4u ? 56u : 40u) : (uint64_t)(count + 1u) * width;
    sp &= ~(uint64_t)(width == 8u ? 15u : 3u);
    if (sp < frame || !win_store(process, sp - frame, width, process->runtime_base + trap)) return XXEMUL_STATUS_ADDRESS_FAULT;
    sp -= frame;
    if (width == 8u) {
        static const unsigned registers[] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
        for (unsigned i = 0u; i < count; ++i) {
            if (i < 4u) emulator->x86.gpr[registers[i]] = args[i];
            else if (!win_store(process, sp + (uint64_t)(i + 1u) * width, width, args[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    } else {
        for (unsigned i = 0u; i < count; ++i)
            if (!win_store(process, sp + (uint64_t)(i + 1u) * width, width, args[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
    emulator->x86.ip = target;
    return XXEMUL_STATUS_OK;
}

static uint64_t win_tp_return_sp(const xxemul *emulator, const win_api *api)
{
    const uint8_t width = win_word_size(emulator);
    if (emulator->arch == XXEMUL_ARCH_ARM) return emulator->arm.sp;
    return emulator->x86.gpr[XXEMUL_X86_RSP] + width + (width == 4u ? (uint64_t)api->argument_count * 4u : 0u);
}

static void win_tp_return(xxemul *emulator, uint64_t ip, uint64_t sp, uint64_t result)
{
    const uint64_t value = win_word_size(emulator) == 8u ? result : (uint32_t)result;
    if (emulator->arch == XXEMUL_ARCH_ARM) {
        emulator->arm.sp = sp;
        emulator->arm.gpr[0] = value;
        win_arm_branch(emulator, ip);
    } else {
        emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
        emulator->x86.gpr[XXEMUL_X86_RAX] = value;
        emulator->x86.ip = ip;
    }
}

static xxemul_status win_tp_dispatch_job(xxemul_windows *process, win_thread_context *thread, xxemul_step_info *info)
{
    win_tp_state *state = process->threadpool;
    win_tp_job **best = NULL;
    if (thread->tp_retiring) return win_thread_finish(process, 0u, info);
    if (thread->tp_pool->working < thread->tp_pool->maximum) {
        for (win_tp_job **link = &state->queue; *link; link = &(*link)->next) {
            win_tp_object *object = (*link)->object;
            if (object->pool == thread->tp_pool && (!best || object->priority < (*best)->object->priority)) {
                best = link;
                if (!object->priority) break;
            }
        }
    }
    if (!best) {
        thread->blocked = WIN_TP_IDLE;
        thread->deadline = UINT64_MAX;
        return win_thread_yield(process, info);
    }
    win_tp_job *job = win_tp_dequeue(state, best);
    win_tp_object *object = job->object;
    ++object->running;
    ++object->in_flight;
    if (object->queue_owner) {
        ++object->queue_owner->running;
        ++object->queue_owner->in_flight;
    }
    ++object->pool->working;
    job->associated = 1u;
    thread->tp_job = job;
    if (object->flags & 1u) {
        job->long_running = 1u;
        (void)win_tp_long_running(process, thread->tp_pool);
    }
    if (object->flags & 2u) thread->tp_persistent = 1u;
    const uint64_t args[] = {job->id, object->context, object->id, job->wait_status};
    const unsigned count = object->kind == WIN_TP_SIMPLE ? 2u : object->kind == WIN_TP_WAIT ? 4u : 3u;
    const uint64_t anchor = thread->stack_base - 64u;
    if (object->multimedia) {
        /* TimeProc(timer, 0, user, 0, 0); the last argument is reserved and left out on ARM, where it is on the stack. */
        const uint64_t timer[] = {object->id, 0u, object->context, 0u, 0u};
        return win_tp_invoke(process, anchor, object->callback, WIN_TP_CALLBACK_RETURN_OFFSET, timer,
                             process->emulator->arch == XXEMUL_ARCH_ARM ? 4u : 5u);
    }
    if (object->legacy) {
        const uint64_t legacy[] = {object->context, 1u}; /* TimerOrWaitFired */
        return win_tp_invoke(process, anchor, object->callback, WIN_TP_CALLBACK_RETURN_OFFSET, legacy,
                             object->kind == WIN_TP_SIMPLE ? 1u : 2u);
    }
    return win_tp_invoke(process, anchor, object->callback, WIN_TP_CALLBACK_RETURN_OFFSET, args, count);
}

static xxemul_status win_tp_callback_return(xxemul_windows *process, win_thread_context *thread, xxemul_step_info *info)
{
    static const char *const operations[] = {"SetEvent", "ReleaseMutex", "ReleaseSemaphore", "LeaveCriticalSection", "FreeLibrary"};
    win_tp_job *job = thread->tp_job;
    const uint32_t last_error = process->last_error;
    if (!job) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (job->object->finalizer && !job->finalized) {
        const uint64_t args[] = {job->id, job->object->context};
        job->finalized = 1u;
        return win_tp_invoke(process, thread->stack_base - 64u, job->object->finalizer, WIN_TP_CALLBACK_RETURN_OFFSET, args, 2u);
    }
    for (size_t i = 0u; i < sizeof(operations) / sizeof(operations[0]); ++i) {
        if (!job->deferred[i]) continue;
        win_api alias = {0};
        uint64_t result = 0u;
        const uint64_t args[3] = {job->deferred[i], job->semaphore_count, 0u};
        const uint64_t sequence = process->dll_sequence;
        job->deferred[i] = 0u;
        (void)win_copy(alias.name, sizeof(alias.name), operations[i]);
        (void)win_copy(alias.module, sizeof(alias.module), "kernel32.dll");
        xxemul_status status = win_call(process, &alias, args, &result);
        process->last_error = last_error;
        if (status != XXEMUL_STATUS_OK || win_dll_after_api(process, sequence, info, &status)) return status;
    }
    win_tp_finish_job(process, thread);
    if (process->emulator->arch == XXEMUL_ARCH_ARM) win_arm_branch(process->emulator, process->runtime_base + WIN_TP_WORKER_OFFSET);
    else process->emulator->x86.ip = process->runtime_base + WIN_TP_WORKER_OFFSET;
    /* Run other guests between callbacks even if they consume no time. */
    thread->blocked = WIN_TP_IDLE;
    thread->deadline = UINT64_MAX;
    return win_thread_yield(process, info);
}

static xxemul_status win_tp_cleanup_continue(xxemul_windows *process, win_thread_context *thread)
{
    win_tp_group *group = thread->tp_cleanup;
    if (!group || group->owner != thread->id) return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (win_tp_object *object = process->threadpool->objects; object; object = object->next) {
        if (object->group != group) continue;
        object->group = NULL;
        if (group->cancel_members && object->cancel) {
            const uint64_t args[] = {object->context, group->cleanup};
            const uint64_t sp = process->emulator->arch == XXEMUL_ARCH_ARM ? group->return_sp : group->return_sp - 32u;
            return win_tp_invoke(process, sp, object->cancel, WIN_TP_CLEANUP_OFFSET, args, 2u);
        }
    }
    thread->tp_cleanup = group->parent;
    group->owner = 0u;
    group->parent = NULL;
    win_tp_return(process->emulator, group->return_ip, group->return_sp, 0u);
    win_tp_reap(process->threadpool);
    return XXEMUL_STATUS_OK;
}

static int win_threadpool_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    const uint64_t offset = ip - process->runtime_base;
    if (offset != WIN_TP_WORKER_OFFSET && offset != WIN_TP_CALLBACK_RETURN_OFFSET && offset != WIN_TP_CLEANUP_OFFSET) return 0;
    win_thread_context *thread = &process->threads[process->thread_current];
    if (offset == WIN_TP_CLEANUP_OFFSET) *status = win_tp_cleanup_continue(process, thread);
    else if (!thread->tp_pool) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    else if (offset == WIN_TP_WORKER_OFFSET) *status = win_tp_dispatch_job(process, thread, info);
    else *status = win_tp_callback_return(process, thread, info);
    if (*status == XXEMUL_STATUS_OK) win_seh_step_info(process, info, ip);
    return 1;
}

static uint32_t win_tp_create_object(xxemul_windows *process, win_tp_kind kind, const uint64_t *args, uint64_t *result)
{
    win_tp_state *state = process->threadpool;
    const uint8_t width = win_word_size(process->emulator);
    uint64_t pool_id = 0u, group_id = 0u, cancel = 0u, finalizer = 0u, flags = 0u, priority = 1u;
    if (!args[0] && kind != WIN_TP_QUEUE) return 87u;
    if (args[2]) {
        uint64_t version;
        const uint64_t env = args[2];
        if (!win_load(process, env, 4u, &version) ||
            !win_load(process, env + width, width, &pool_id) ||
            !win_load(process, env + 2u * width, width, &group_id) ||
            !win_load(process, env + 3u * width, width, &cancel) ||
            !win_load(process, env + 6u * width, width, &finalizer) ||
            !win_load(process, env + 7u * width, 4u, &flags)) return 998u;
        if (version == 3u) {
            uint64_t size;
            if (!win_load(process, env + 7u * width + 4u, 4u, &priority) ||
                !win_load(process, env + 7u * width + 8u, 4u, &size)) return 998u;
            if (size != (width == 8u ? 72u : 40u) || priority > 2u) return 87u;
        } else if (version != 1u) return 87u;
    }
    win_tp_pool *pool = win_tp_pool_at(state, pool_id);
    win_tp_group *group = group_id ? win_tp_group_at(state, group_id) : NULL;
    if (!pool || (group_id && (!group || group->owner))) return 6u;
    const uint64_t id = win_tp_id(state);
    win_tp_object *object = id ? (win_tp_object *)calloc(1u, sizeof(*object)) : NULL;
    if (!object) return 8u;
    object->pool = pool;
    if (kind == WIN_TP_SIMPLE && ((!pool->workers && !win_tp_start_worker(process, pool)) || !win_tp_enqueue(process, object, 0u))) {
        free(object);
        return 8u;
    }
    object->id = id;
    object->kind = kind;
    object->group = group;
    object->callback = args[0];
    object->context = args[1];
    object->cancel = cancel;
    object->finalizer = finalizer;
    object->flags = (uint8_t)(flags & 3u);
    object->priority = (uint8_t)priority;
    object->next = state->objects;
    state->objects = object;
    ++pool->objects;
    *result = kind == WIN_TP_SIMPLE ? 1u : id;
    return 0u;
}

static uint32_t win_tp_pool_call(xxemul_windows *process, win_tp_operation op, const uint64_t *args, uint64_t *result)
{
    win_tp_state *state = process->threadpool;
    const uint8_t width = win_word_size(process->emulator);
    if (op == WIN_TP_CREATE_POOL) {
        if (args[0]) return 87u;
        const uint64_t id = win_tp_id(state);
        win_tp_pool *pool = id ? (win_tp_pool *)calloc(1u, sizeof(*pool)) : NULL;
        if (!pool) return 8u;
        pool->id = id;
        pool->maximum = WIN_MAX_THREADS - 1u;
        pool->next = state->default_pool.next;
        state->default_pool.next = pool;
        *result = id;
        return 0u;
    }
    win_tp_pool *pool = args[0] ? win_tp_pool_at(state, args[0]) : NULL;
    if (!pool) return 6u;
    if (op == WIN_TP_CLOSE_POOL) {
        pool->closed = 1u;
        pool->minimum = 0u;
        process->threadpool_active = 1u;
    } else if (op == WIN_TP_GET_STACK) {
        if (!win_store(process, args[1], width, pool->stack_reserve ? pool->stack_reserve : 0x100000u) ||
            !win_store(process, args[1] + width, width, pool->stack_commit ? pool->stack_commit : 0x1000u)) return 998u;
        *result = 1u;
    } else if (op == WIN_TP_SET_STACK) {
        uint64_t reserve, commit;
        if (!win_load(process, args[1], width, &reserve) || !win_load(process, args[1] + width, width, &commit)) return 998u;
        if (reserve > WIN_MAX_IO || commit > (reserve ? reserve : 0x100000u)) return 87u;
        pool->stack_reserve = reserve;
        pool->stack_commit = commit;
        *result = 1u;
    } else if (op == WIN_TP_MAXIMUM) {
        const uint32_t maximum = (uint32_t)args[1];
        if (!maximum) return 87u;
        pool->maximum = maximum;
        if (pool->minimum > pool->maximum) pool->minimum = pool->maximum;
        process->threadpool_active = 1u;
    } else {
        const uint32_t minimum = (uint32_t)args[1];
        if (minimum > pool->maximum) return 87u;
        process->threadpool_active = 1u;
        while (pool->workers < minimum)
            if (!win_tp_start_worker(process, pool)) return 8u;
        pool->minimum = minimum;
        *result = 1u;
    }
    return 0u;
}

static uint32_t win_tp_group_call(xxemul_windows *process, win_tp_operation op, const uint64_t *args, uint64_t *result)
{
    win_tp_state *state = process->threadpool;
    if (op == WIN_TP_CREATE_GROUP) {
        const uint64_t id = win_tp_id(state);
        win_tp_group *group = id ? (win_tp_group *)calloc(1u, sizeof(*group)) : NULL;
        if (!group) return 8u;
        group->id = id;
        group->next = state->groups;
        state->groups = group;
        *result = id;
        return 0u;
    }
    win_tp_group **link = &state->groups;
    while (*link && (*link)->id != args[0]) link = &(*link)->next;
    win_tp_group *group = *link;
    if (!group || group->owner) return 6u;
    if (op == WIN_TP_CLOSE_GROUP) {
        for (const win_tp_object *object = state->objects; object; object = object->next)
            if (object->group == group) return 170u;
        *link = group->next;
        free(group);
    } else {
        if (win_dll_thread_active(process) && win_tp_group_busy(state, group)) return 170u;
        win_thread_context *thread = &process->threads[process->thread_current];
        group->cleanup = args[2];
        group->owner = thread->id;
        group->cancel_members = (uint8_t)((uint32_t)args[1] != 0u);
        group->parent = thread->tp_cleanup;
        thread->tp_cleanup = group;
        for (win_tp_object *object = state->objects; object; object = object->next) {
            if (object->group != group) continue;
            object->closed = 1u;
            object->armed = 0u;
            if (group->cancel_members) win_tp_cancel(state, object);
        }
    }
    return 0u;
}

static win_tp_kind win_tp_object_kind(win_tp_operation op)
{
    if (op == WIN_TP_CLOSE_WORK || op == WIN_TP_WAIT_WORK || op == WIN_TP_SUBMIT) return WIN_TP_WORK;
    if (op == WIN_TP_CLOSE_WAIT || op == WIN_TP_WAIT_WAIT || op == WIN_TP_SET_WAIT || op == WIN_TP_SET_WAIT_EX) return WIN_TP_WAIT;
    return WIN_TP_TIMER;
}

static uint32_t win_tp_object_call(xxemul_windows *process, win_tp_operation op, const uint64_t *args, uint64_t *result)
{
    win_tp_state *state = process->threadpool;
    win_tp_object *object = win_tp_object_at(state, args[0], win_tp_object_kind(op));
    if (!object) return 6u;
    if (op == WIN_TP_SUBMIT) return win_tp_enqueue(process, object, 0u) ? 0u : 8u;
    if (op == WIN_TP_IS_TIMER_SET) *result = object->timer_set;
    else if (op >= WIN_TP_CLOSE_WORK && op <= WIN_TP_CLOSE_WAIT) {
        object->armed = 0u;
        object->closed = 1u;
        object->group = NULL;
    } else if (op >= WIN_TP_WAIT_WORK && op <= WIN_TP_WAIT_WAIT) {
        if ((uint32_t)args[1]) win_tp_cancel(state, object);
        if (object->pending || object->running) {
            if (win_dll_thread_active(process)) return 170u;
            win_thread_context *thread = &process->threads[process->thread_current];
            ++object->waiters;
            thread->tp_wait = object;
            thread->blocked = WIN_TP_CALLBACK_WAIT;
            thread->deadline = UINT64_MAX;
        }
    } else {
        uint64_t deadline = UINT64_MAX;
        if (object->kind == WIN_TP_TIMER) {
            if (!win_tp_deadline(process, args[1], &deadline)) return 998u;
            object->period = args[1] ? (uint32_t)args[2] : 0u;
            object->timer_set = (uint8_t)(args[1] != 0u);
        } else if (args[1]) {
            const win_handle *handle = win_handle_at(process, args[1]);
            if (!handle || handle->kind == WIN_HANDLE_FILE || handle->kind == WIN_HANDLE_MUTEX) return 6u;
            if (!win_tp_deadline(process, args[2], &deadline)) return 998u;
        }
        if (op == WIN_TP_SET_TIMER_EX || op == WIN_TP_SET_WAIT_EX)
            *result = (uint64_t)(object->armed && !object->pending && !object->in_flight);
        if (object->kind == WIN_TP_WAIT) object->wait_handle = args[1];
        object->deadline = deadline;
        object->armed = (uint8_t)(args[1] != 0u);
        if (object->armed) process->threadpool_active = 1u;
    }
    win_tp_reap(state);
    return 0u;
}

static uint32_t win_tp_instance_call(xxemul_windows *process, win_tp_operation op, const uint64_t *args, uint64_t *result)
{
    win_tp_job *job = process->threads[process->thread_current].tp_job;
    if (!job || job->id != args[0]) return 6u;
    if (op == WIN_TP_DISASSOCIATE) {
        if (job->associated) --job->object->running;
        job->associated = 0u;
    } else if (op == WIN_TP_MAY_RUN_LONG) {
        win_tp_pool *pool = job->object->pool;
        if (job->long_running) return 87u;
        job->long_running = 1u;
        *result = (uint64_t)win_tp_long_running(process, pool);
    } else {
        const size_t action = (size_t)(op - WIN_TP_RETURN_EVENT);
        if (!args[1] || job->deferred[action]) return 87u;
        if (op == WIN_TP_RETURN_SEMAPHORE) {
            if ((int32_t)args[2] <= 0) return 87u;
            job->semaphore_count = (uint32_t)args[2];
        }
        job->deferred[action] = args[1];
    }
    return 0u;
}

#include "xxemul_windows_timer_queue.inc"

static int win_threadpool_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                             xxemul_step_info *info, xxemul_status *status)
{
    const win_tp_export *entry = win_tp_export_of(api->name);
    if (!entry || entry->op == WIN_TP_IO_UNSUPPORTED ||
        !(win_equal(api->module, "kernel32.dll") || win_equal(api->module, "kernelbase.dll") ||
                    win_prefix(api->module, "api-ms-win-core-threadpool-") ||
          (win_equal(api->module, "winmm.dll") && (entry->op == WIN_TP_MULTIMEDIA_SET || entry->op == WIN_TP_MULTIMEDIA_KILL)))) return 0;
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t ip = win_seh_ip(process);
    const uint64_t return_sp = win_tp_return_sp(emulator, api);
    uint64_t result = 0u;
    uint32_t error;
    const win_tp_operation op = entry->op;
    if (op == WIN_TP_MULTIMEDIA_SET && ((uint32_t)args[4] & ~UINT32_C(0x111))) { /* TIME_CALLBACK_EVENT_PULSE */
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    if (!win_threadpool_state(process)) error = 8u;
    else if (op == WIN_TP_MULTIMEDIA_SET || op == WIN_TP_MULTIMEDIA_KILL) error = win_multimedia_timer(process, op, args, &result);
    else if (op >= WIN_TP_LEGACY_WORK) error = win_timer_queue_call(process, op, args, &result);
    else if (op <= WIN_TP_MAXIMUM) error = win_tp_pool_call(process, op, args, &result);
    else if (op <= WIN_TP_CLOSE_MEMBERS) error = win_tp_group_call(process, op, args, &result);
    else if (op <= WIN_TP_SUBMIT_SIMPLE) error = win_tp_create_object(process, (win_tp_kind)(op - WIN_TP_CREATE_WORK), args, &result);
    else if (op <= WIN_TP_SET_WAIT_EX) error = win_tp_object_call(process, op, args, &result);
    else error = win_tp_instance_call(process, op, args, &result);

    *status = XXEMUL_STATUS_OK;
    if (error) *status = win_set_last_error(process, win_word_size(emulator), error);
    if (*status != XXEMUL_STATUS_OK) return 1;
    if (!error && op == WIN_TP_CLOSE_MEMBERS) {
        win_tp_group *group = thread->tp_cleanup;
        group->return_ip = return_ip;
        group->return_sp = return_sp;
        if (win_tp_group_busy(process->threadpool, group)) {
            thread->blocked = WIN_TP_CALLBACK_WAIT;
            thread->deadline = UINT64_MAX;
            win_tp_return(emulator, process->runtime_base + WIN_TP_CLEANUP_OFFSET, return_sp, 0u);
            *status = win_thread_yield(process, info);
        } else *status = win_tp_cleanup_continue(process, thread);
    } else {
        win_tp_return(emulator, return_ip, return_sp, result);
        if (thread->blocked == WIN_TP_CALLBACK_WAIT) *status = win_thread_yield(process, info);
    }
    if (*status == XXEMUL_STATUS_OK) win_seh_step_info(process, info, ip);
    return 1;
}
