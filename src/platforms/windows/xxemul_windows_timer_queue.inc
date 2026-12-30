/* A timer queue groups legacy callbacks in the guest default pool. Its
 * running count includes all callbacks dispatched on its member timers. */
static void win_timer_queue_arm(xxemul_windows *p, win_tp_object *timer, uint32_t due, uint32_t period)
{
    timer->armed = due != UINT32_MAX;
    timer->deadline = timer->armed ? win_tp_add_delay(p->scheduler_tick, due) : UINT64_MAX;
    timer->period = period;
    if (timer->armed) p->threadpool_active = 1u;
}

static void win_timer_queue_stop(win_tp_state *state, win_tp_object *object)
{
    object->closed = 1u;
    object->armed = 0u;
    win_tp_cancel(state, object);
}

static uint32_t win_timer_queue_call(xxemul_windows *p, win_tp_operation op, const uint64_t *a, uint64_t *result)
{
    win_tp_state *state = p->threadpool;
    const uint8_t width = win_word_size(p->emulator);
    if (op == WIN_TP_LEGACY_WORK) {
        const uint64_t request[] = {a[0], a[1], 0u};
        uint32_t error = win_tp_create_object(p, WIN_TP_SIMPLE, request, result);
        if (!error) {
            win_tp_object *object = state->objects;
            object->legacy = 1u;
            object->flags = (a[2] & 0x10u) ? 1u : 0u; /* WT_EXECUTELONGFUNCTION */
        }
        return error;
    }
    if (op == WIN_TP_LEGACY_CREATE_QUEUE) {
        const uint64_t request[] = {0u, 0u, 0u};
        return win_tp_create_object(p, WIN_TP_QUEUE, request, result);
    }
    const uint64_t queue_id = op == WIN_TP_LEGACY_CREATE_TIMER ? a[1] : a[0];
    win_tp_object *queue = queue_id ? win_tp_object_at(state, queue_id, WIN_TP_QUEUE) : NULL;
    if (queue_id && !queue) return 6u;
    if (op == WIN_TP_LEGACY_CREATE_TIMER) {
        uint64_t id;
        const uint64_t request[] = {a[2], a[3], 0u};
        if (!a[0]) return 87u;
        uint32_t error = win_tp_create_object(p, WIN_TP_TIMER, request, &id);
        if (error) return error;
        win_tp_object *timer = state->objects;
        if (!win_store(p, a[0], width, id)) {
            timer->closed = 1u;
            win_tp_reap(state);
            return 998u;
        }
        timer->legacy = 1u;
        timer->queue_owner = queue;
        timer->flags = (a[6] & 0x10u) ? 1u : 0u;
        win_timer_queue_arm(p, timer, (uint32_t)a[4], (a[6] & 8u) ? 0u : (uint32_t)a[5]);
        *result = 1u;
        return 0u;
    }
    const int member = op == WIN_TP_LEGACY_CHANGE_TIMER || op == WIN_TP_LEGACY_DELETE_TIMER;
    win_tp_object *object = member ? win_tp_object_at(state, a[1], WIN_TP_TIMER) : queue;
    if (!object || (member && (!object->legacy || object->queue_owner != queue))) return 6u;
    if (op == WIN_TP_LEGACY_CHANGE_TIMER) {
        win_timer_queue_arm(p, object, (uint32_t)a[2], (uint32_t)a[3]);
        *result = 1u;
        return 0u;
    }
    uint64_t completion = member ? a[2] : op == WIN_TP_LEGACY_DELETE_QUEUE_EX ? a[1] : 0u;
    int wait = completion == (width == 8u ? UINT64_MAX : UINT32_MAX);
    win_handle *event = !wait && completion ? win_handle_at(p, completion) : NULL;
    if (!wait && completion && (!event || event->kind != WIN_HANDLE_EVENT)) return 6u;
    win_thread_context *thread = &p->threads[p->thread_current];
    if (wait && object->running && (win_dll_thread_active(p) ||
        (thread->tp_job && (thread->tp_job->object == object || thread->tp_job->object->queue_owner == object)))) return 170u;
    if (!member) {
        for (win_tp_object *timer = state->objects; timer; timer = timer->next)
            if (timer->queue_owner == queue) win_timer_queue_stop(state, timer);
    }
    win_timer_queue_stop(state, object);
    if (object->running && wait) {
        ++object->waiters;
        thread->tp_wait = object;
        thread->blocked = WIN_TP_CALLBACK_WAIT;
        thread->deadline = UINT64_MAX;
    } else if (object->running) {
        object->completion = completion;
        if (member || event) return 997u; /* ERROR_IO_PENDING */
    } else if (event) event->signaled = 1u;
    win_tp_reap(state);
    *result = 1u;
    return 0u;
}
