/* SPDX-License-Identifier: MIT */

static xxemul_status bcl_interlocked(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *type;
    char expected[96];
    xxemul_dotnet_value old, updated;
    xxemul_status status;
    int compare = !strcmp(name, "CompareExchange"), exchange = !strcmp(name, "Exchange");
    int add = !strcmp(name, "Add"), increment = !strcmp(name, "Increment"), decrement = !strcmp(name, "Decrement");
    int read = !strcmp(name, "Read"), wide = !strncmp(m->signature, "(System.Int64&", sizeof("(System.Int64&") - 1);
    if (m->has_this || !(compare || exchange || add || increment || decrement || read) ||
        count != (compare ? 3u : exchange || add ? 2u : 1u) || (read && !wide))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    type = wide ? "System.Int64" : "System.Int32";
    snprintf(expected, sizeof(expected), "(%s&%s%s%s%s)%s", type,
        count > 1 ? "," : "", count > 1 ? type : "", compare ? "," : "", compare ? type : "", type);
    if (strcmp(expected, m->signature)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_dotnet_vm_read_reference(vm, a[0], type, &old);
    if (status != XXEMUL_STATUS_OK) return status;
    *out = old;
    if (read || (compare && old.bits != a[2].bits)) return XXEMUL_STATUS_OK;
    updated = old;
    if (compare || exchange) updated.bits = a[1].bits;
    else if (increment) ++updated.bits;
    else if (decrement) --updated.bits;
    else updated.bits += a[1].bits;
    if (!wide) updated.bits = (uint32_t)updated.bits;
    /* No managed instruction or callback can run between this read and write. */
    status = xxemul_dotnet_vm_write_reference(vm, a[0], updated);
    if (status == XXEMUL_STATUS_OK && !(compare || exchange)) *out = updated;
    return status;
}

static int bcl_runnable(const bcl_object *job)
{
    return (job->kind == BCL_THREAD || job->kind == BCL_TASK || job->kind == BCL_TIMER || job->kind == BCL_WORK_ITEM) &&
           (job->position == BCL_RUNNABLE || job->position == BCL_RUNNING ||
            job->position == BCL_DELAYED || job->position == BCL_SUSPENDED);
}

/* Another thread starts with the culture of the user. */
static void culture_enter(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_root *root, xxemul_dotnet_value cultures[2])
{
    cultures[0] = object_value(h->current_culture);
    cultures[1] = object_value(h->current_ui_culture);
    memset(root, 0, sizeof(*root));
    root->values[0] = cultures;
    root->values[1] = cultures + 1;
    host_root(h, h->culture_vm ? h->culture_vm : vm, root);
    h->current_culture = h->current_ui_culture = 0;
    h->number_current = NULL;
}

static void culture_leave(xxemul_dotnet_bcl_host *h, bcl_root *root, const xxemul_dotnet_value cultures[2])
{
    host_unroot(h, root);
    h->current_culture = (uint32_t)cultures[0].bits;
    h->current_ui_culture = (uint32_t)cultures[1].bits;
    h->number_current = NULL;
}

static xxemul_status bcl_run_job(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *job)
{
    xxemul_dotnet_value result = {0}, argument = job->target;
    uint32_t previous_id = h->thread_id, previous_reference = h->thread_reference;
    bcl_root culture_root;
    xxemul_dotnet_value cultures[2];
    xxemul_status status;
    int resume = job->position == BCL_SUSPENDED;
    if (!resume && job->position != BCL_RUNNABLE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    job->position = BCL_RUNNING;
    h->thread_id = (uint32_t)job->index;
    h->thread_reference = job->kind == BCL_THREAD ? job->reference : 0;
    culture_enter(h, vm, &culture_root, cultures);
    if (resume) status = xxemul_dotnet_vm_async_resume(vm, (uint32_t)argument.bits);
    else status = xxemul_dotnet_vm_invoke_delegate(vm, job->source, &argument, job->codec, &result);
    culture_leave(h, &culture_root, cultures);
    h->thread_id = previous_id;
    h->thread_reference = previous_reference;
    /* MoveNext completed or published its next continuation. */
    if (resume) return status;
    job->position = BCL_FINISHED;
    job->source = 0;
    job->target = result;
    if (status != XXEMUL_STATUS_OK && job->kind == BCL_TASK && xxemul_dotnet_vm_exception(vm)) {
        job->closed = 1;
        job->target = object_value(xxemul_dotnet_vm_exception(vm));
        xxemul_dotnet_vm_clear_exception(vm);
        return XXEMUL_STATUS_OK;
    }
    return status;
}

typedef struct bcl_timer_state {
    uint64_t due;
    uint32_t period;
    int running;
} bcl_timer_state;

typedef struct bcl_monitor_waiter {
    struct bcl_monitor_waiter *previous;
    bcl_object *monitor;
    size_t notified;
} bcl_monitor_waiter;

static xxemul_status bcl_fire_timer(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *timer)
{
    bcl_timer_state *state = (bcl_timer_state *)timer->bytes;
    uint32_t old_id = h->thread_id, old_reference = h->thread_reference;
    xxemul_dotnet_value argument = timer->target, ignored;
    xxemul_status status;
    xxemul_dotnet_root root;
    bcl_root culture_root;
    xxemul_dotnet_value cultures[2];
    /* Schedule the next tick first so a callback can change or cancel it. */
    if (state->period) state->due = h->wait_milliseconds + state->period;
    else timer->position = BCL_FINISHED;
    state->running = 1;
    h->thread_id = ++h->next_thread_id;
    h->thread_reference = 0;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(timer->reference));
    culture_enter(h, vm, &culture_root, cultures);
    status = xxemul_dotnet_vm_invoke_delegate(vm, timer->source, &argument, 1, &ignored);
    culture_leave(h, &culture_root, cultures);
    xxemul_dotnet_vm_pop_root(vm, &root);
    h->thread_id = old_id;
    h->thread_reference = old_reference;
    state->running = 0;
    return status;
}

/* Cooperate at a blocking call. Run queued work in creation order, then
 * advance guest time to the next timer or timeout without sleeping the host.
 * No object-list traversal survives a callback, which may allocate or collect. */
static xxemul_status bcl_wait(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const size_t *signal,
                              const bcl_object *task, int64_t timeout)
{
    uint64_t end = timeout < 0 ? UINT64_MAX : h->wait_milliseconds + (uint64_t)timeout;
    if (timeout < -1) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    if (signal && !timeout) return XXEMUL_STATUS_OK;
    while ((!signal || !*signal) && (!task || task->position != BCL_FINISHED)) {
        bcl_object *o, *job = NULL, *timer = NULL;
        uint64_t due = end;
        xxemul_status status;
        for (o = h->objects; o; o = o->next) {
            if (o->vm != vm) continue;
            if (o->kind == BCL_TASK && o->position == BCL_SUSPENDED) {
                const bcl_object *awaited = lookup(h, vm, o->source);
                if (awaited && awaited->position == BCL_FINISHED) job = o;
                continue;
            }
            if (o->position == BCL_RUNNABLE && (o->kind == BCL_WORK_ITEM || o->kind == BCL_THREAD || o->kind == BCL_TASK))
                job = o;
            if ((o->kind == BCL_TIMER && o->position == BCL_RUNNABLE) ||
                (o->kind == BCL_TASK && o->position == BCL_DELAYED)) {
                const bcl_timer_state *state = (const bcl_timer_state *)o->bytes;
                if (!state->running && state->due != UINT64_MAX && state->due <= due) {
                    timer = o;
                    due = state->due;
                }
            }
        }
        if (job && (!timer || due > h->wait_milliseconds)) status = bcl_run_job(h, vm, job);
        else if (timer) {
            if (h->wait_milliseconds < due) h->wait_milliseconds = due;
            if (timer->kind == BCL_TASK) {
                timer->position = BCL_FINISHED;
                status = XXEMUL_STATUS_OK;
            } else status = bcl_fire_timer(h, vm, timer);
        } else {
            if (timeout < 0)
                return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "managed wait has no runnable thread or timer");
            if (h->wait_milliseconds < end) h->wait_milliseconds = end;
            break;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (h->wait_milliseconds >= end) break;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_monitor_signal(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                         const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                         size_t count, xxemul_dotnet_value *out)
{
    bcl_object *o;
    uint32_t owner = h->thread_id ? h->thread_id : 1;
    int wait = !strcmp(m->name, "Wait"), all = !strcmp(m->name, "PulseAll");
    if (wait) {
        if (!((count == 1 && !strcmp(m->signature, "(System.Object)System.Boolean")) ||
              (count == 2 && !strcmp(m->signature, "(System.Object,System.Int32)System.Boolean"))))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (count != 1 || strcmp(m->signature, "(System.Object)System.Void"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (!o || !o->monitor_depth || o->monitor_owner != owner)
        return xxemul_dotnet_vm_raise_type(vm, "System.Threading.SynchronizationLockException");
    if (wait) {
        bcl_monitor_waiter current = {h->waiters, o, 0};
        uint32_t depth = o->monitor_depth;
        int64_t timeout = -1;
        xxemul_status status;
        if (count == 2 && !integer(a[1], &timeout)) return XXEMUL_STATUS_DECODE_ERROR;
        h->waiters = &current;
        o->monitor_owner = o->monitor_depth = 0;
        status = bcl_wait(h, vm, &current.notified, NULL, timeout);
        h->waiters = current.previous;
        o->monitor_owner = owner;
        o->monitor_depth = depth;
        if (status == XXEMUL_STATUS_OK) *out = value(XXEMUL_DOTNET_VALUE_I4, current.notified);
        return status;
    } else {
        bcl_monitor_waiter *item, *oldest = NULL;
        for (item = h->waiters; item; item = item->previous)
            if (item->monitor == o && !item->notified) {
                oldest = item;
                if (all) item->notified = 1;
            }
        if (oldest) oldest->notified = 1;
        return XXEMUL_STATUS_OK;
    }
}

static xxemul_status bcl_timer_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                    size_t count, xxemul_dotnet_value *out)
{
    int create = !strcmp(m->name, ".ctor");
    bcl_object *o;
    bcl_timer_state *state;
    int64_t due, period;
    if (create) {
        if (count != 5 || strcmp(m->signature, "(System.Threading.TimerCallback,System.Object,System.Int32,System.Int32)System.Void"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    } else if (count != 3 || strcmp(m->name, "Change") || strcmp(m->signature, "(System.Int32,System.Int32)System.Boolean"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!integer(a[count - 2], &due) || !integer(a[count - 1], &period)) return XXEMUL_STATUS_DECODE_ERROR;
    if (due < -1 || period < -1) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    if (create) {
        o = attach(h, vm, (uint32_t)a[0].bits, BCL_TIMER);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
        o->bytes = host_alloc(h, sizeof(*state));
        if (!o->bytes) return XXEMUL_STATUS_LIMIT_REACHED;
        o->capacity = sizeof(*state);
        o->source = (uint32_t)a[1].bits;
        o->target = a[2];
    } else {
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_TIMER) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (o->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
    }
    state = (bcl_timer_state *)o->bytes;
    state->period = period > 0 ? (uint32_t)period : 0;
    state->due = due < 0 ? 0 : h->wait_milliseconds + (uint64_t)due;
    o->position = due < 0 ? BCL_FINISHED : BCL_RUNNABLE;
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_wait_handle(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                     const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                     size_t count, xxemul_dotnet_value *out)
{
    const char *type = m->type_name, *name = m->name, *sig = m->signature;
    bcl_object *o;
    int64_t n, maximum;
    int semaphore;
    if (!strcmp(type, "System.Threading.Timer") && strcmp(name, "Dispose"))
        return bcl_timer_call(h, vm, m, a, count, out);
    if (!strcmp(name, ".ctor")) {
        if (count == 2 && !strcmp(sig, "(System.Boolean)System.Void") &&
            (!strcmp(type, "System.Threading.ManualResetEvent") || !strcmp(type, "System.Threading.AutoResetEvent"))) {
            o = attach(h, vm, (uint32_t)a[0].bits, BCL_WAIT_HANDLE);
            if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
            o->position = !!a[1].bits;
            o->codec = !strcmp(type, "System.Threading.AutoResetEvent");
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(type, "System.Threading.SemaphoreSlim") &&
            ((count == 2 && !strcmp(sig, "(System.Int32)System.Void")) ||
             (count == 3 && !strcmp(sig, "(System.Int32,System.Int32)System.Void")))) {
            maximum = INT32_MAX;
            if (!integer(a[1], &n) || (count == 3 && !integer(a[2], &maximum))) return XXEMUL_STATUS_DECODE_ERROR;
            if (n < 0 || maximum < 1 || n > maximum) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            o = attach(h, vm, (uint32_t)a[0].bits, BCL_SEMAPHORE);
            if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
            o->position = (size_t)n;
            o->index = (size_t)maximum;
            return XXEMUL_STATUS_OK;
        }
    }
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (!o || (o->kind != BCL_WAIT_HANDLE && o->kind != BCL_TIMER && o->kind != BCL_SEMAPHORE))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 1 && (!strcmp(name, "Dispose") || !strcmp(name, "Close")) && !strcmp(sig, "()System.Void")) {
        o->closed = 1;
        if (o->kind == BCL_TIMER) o->position = BCL_FINISHED;
        return XXEMUL_STATUS_OK;
    }
    if (o->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
    semaphore = o->kind == BCL_SEMAPHORE;
    if (semaphore && count == 1 && !strcmp(name, "get_CurrentCount")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, o->position);
        return XXEMUL_STATUS_OK;
    }
    if (semaphore && !strcmp(name, "Release") && ((count == 1 && !strcmp(sig, "()System.Int32")) ||
                                                  (count == 2 && !strcmp(sig, "(System.Int32)System.Int32")))) {
        n = 1;
        if (count == 2 && !integer(a[1], &n)) return XXEMUL_STATUS_DECODE_ERROR;
        if (n < 1) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if ((size_t)n > o->index - o->position) return xxemul_dotnet_vm_raise_type(vm, "System.Threading.SemaphoreFullException");
        *out = value(XXEMUL_DOTNET_VALUE_I4, o->position);
        o->position += (size_t)n;
        return XXEMUL_STATUS_OK;
    }
    if (o->kind == BCL_WAIT_HANDLE && count == 1 && (!strcmp(name, "Set") || !strcmp(name, "Reset"))) {
        o->position = !strcmp(name, "Set");
        *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    if ((semaphore && !strcmp(name, "Wait")) || (o->kind == BCL_WAIT_HANDLE && !strcmp(name, "WaitOne"))) {
        xxemul_status status;
        if (!((count == 1 && !strcmp(sig, semaphore ? "()System.Void" : "()System.Boolean")) ||
              (count == 2 && !strcmp(sig, "(System.Int32)System.Boolean"))))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        n = -1;
        if (count == 2 && !integer(a[1], &n)) return XXEMUL_STATUS_DECODE_ERROR;
        status = bcl_wait(h, vm, &o->position, NULL, n);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!semaphore || count > 1) *out = value(XXEMUL_DOTNET_VALUE_I4, o->position != 0);
        if (o->position && (semaphore || o->codec)) --o->position;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status bcl_thread_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                    size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature, *type = m->type_name;
    bcl_object *o;
    xxemul_status status;
    if (!strcmp(type, "System.Threading.Thread")) {
        if (!m->has_this && count == 1 && !strcmp(name, "Sleep") && !strcmp(sig, "(System.Int32)System.Void")) {
            int64_t delay;
            if (!integer(a[0], &delay)) return XXEMUL_STATUS_DECODE_ERROR;
            return bcl_wait(h, vm, NULL, NULL, delay);
        }
        if (!count && !strcmp(name, "get_CurrentThread") && !strcmp(sig, "()System.Threading.Thread")) {
            if (h->thread_reference) {
                *out = object_value(h->thread_reference);
                return XXEMUL_STATUS_OK;
            }
            for (o = h->objects; o; o = o->next)
                if (o->vm == vm && o->kind == BCL_THREAD && o->index == (h->thread_id ? h->thread_id : 1)) break;
            if (!o) {
                status = new_host_object(h, vm, type, BCL_THREAD, &o);
                if (status != XXEMUL_STATUS_OK) return status;
                o->index = h->thread_id ? h->thread_id : 1;
                o->position = BCL_FINISHED;
            }
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
        if (!count || !m->has_this || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (strlen(name) > 4 && (!strcmp(name + 4, "CurrentCulture") || !strcmp(name + 4, "CurrentUICulture"))) {
            o = lookup(h, vm, (uint32_t)a[0].bits);
            if (!o || o->kind != BCL_THREAD || o->index != (h->thread_id ? h->thread_id : 1))
                return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the culture of another thread is unsupported");
            return culture_current(h, vm, !strcmp(name + 4, "CurrentUICulture"), count == 2 ? a + 1 : NULL, out);
        }
        if (count == 2 && !strcmp(name, ".ctor") &&
            (!strcmp(sig, "(System.Threading.ThreadStart)System.Void") ||
             !strcmp(sig, "(System.Threading.ParameterizedThreadStart)System.Void"))) {
            if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "start");
            o = attach(h, vm, (uint32_t)a[0].bits, BCL_THREAD);
            if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
            o->source = (uint32_t)a[1].bits;
            o->index = ++h->next_thread_id;
            o->codec = (unsigned)(sig[18] == 'P');
            return XXEMUL_STATUS_OK;
        }
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_THREAD) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count == 1 && !strcmp(name, "get_ManagedThreadId") && !strcmp(sig, "()System.Int32")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, o->index);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "Start") && ((count == 1 && !strcmp(sig, "()System.Void")) ||
            (count == 2 && !strcmp(sig, "(System.Object)System.Void")))) {
            if (o->position != BCL_NOT_STARTED)
                return xxemul_dotnet_vm_raise_detail(vm, "System.Threading.ThreadStateException", "Thread is running or terminated; it cannot restart.", NULL);
            if (count == 2 && !o->codec) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            o->target = count == 2 ? a[1] : object_value(0);
            o->position = BCL_RUNNABLE;
            return XXEMUL_STATUS_OK;
        }
        if (count == 1 && !strcmp(name, "Join") && !strcmp(sig, "()System.Void")) {
            if (o->position == BCL_FINISHED) return XXEMUL_STATUS_OK;
            if (o->position == BCL_NOT_STARTED)
                return xxemul_dotnet_vm_raise_detail(vm, "System.Threading.ThreadStateException", "Thread has not been started.", NULL);
            return bcl_run_job(h, vm, o);
        }
    } else if (!strcmp(type, "System.Threading.ThreadPool") && !strcmp(name, "QueueUserWorkItem") && !m->has_this &&
        ((count == 1 && !strcmp(sig, "(System.Threading.WaitCallback)System.Boolean")) ||
         (count == 2 && !strcmp(sig, "(System.Threading.WaitCallback,System.Object)System.Boolean")))) {
        if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "callBack");
        status = new_host_object(h, vm, "System.Object", BCL_WORK_ITEM, &o);
        if (status != XXEMUL_STATUS_OK) return status;
        o->index = ++h->next_thread_id;
        o->source = (uint32_t)a[0].bits;
        o->target = count == 2 ? a[1] : object_value(0);
        o->position = BCL_RUNNABLE;
        o->codec = 1;
        *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    } else if (m->has_this && count && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        return bcl_wait_handle(h, vm, m, a, count, out);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status bcl_aggregate_exception(xxemul_dotnet_vm *vm, uint32_t inner)
{
    uint32_t wrapper;
    xxemul_status status = xxemul_dotnet_vm_new_object(vm, "System.AggregateException", &wrapper);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_set_exception(vm, wrapper, 0, inner);
    return xxemul_dotnet_vm_raise(vm, wrapper);
}

static xxemul_status bcl_task_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                  const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                  size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    const xxemul_dotnet_type *returned = &signature->return_type;
    bcl_object *job;
    xxemul_status status;
    if (!m->has_this && count == 1 && !strcmp(m->type_name, "System.Threading.Tasks.Task")) {
        int delay = !strcmp(m->name, "Delay") && !strcmp(m->signature, "(System.Int32)System.Threading.Tasks.Task");
        int completed = !strcmp(m->name, "FromResult") && collection_type_is(returned->name, "System.Threading.Tasks.Task`1") &&
                        returned->argument_count == 1 && !strcmp(returned->arguments[0].name, signature->parameters[0].name);
        int run = !strcmp(m->name, "Run") &&
                  (!strcmp(m->signature, "(System.Action)System.Threading.Tasks.Task") ||
                   (collection_type_is(signature->parameters[0].name, "System.Func`1") &&
                    collection_type_is(returned->name, "System.Threading.Tasks.Task`1") &&
                    returned->argument_count == 1 && signature->parameters[0].argument_count == 1 &&
                    !strcmp(returned->arguments[0].name, signature->parameters[0].arguments[0].name)));
        int64_t milliseconds = 0;
        if (!run && !completed && !delay) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (run && !a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (delay && (!integer(a[0], &milliseconds) || milliseconds < -1))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        status = new_host_object(h, vm, returned->name, BCL_TASK, &job);
        if (status != XXEMUL_STATUS_OK) return status;
        if (run) {
            job->source = (uint32_t)a[0].bits;
            job->index = ++h->next_thread_id;
            job->position = BCL_RUNNABLE;
        } else if (milliseconds) {
            bcl_timer_state *timer = host_alloc(h, sizeof(*timer));
            if (!timer) return XXEMUL_STATUS_LIMIT_REACHED;
            job->bytes = (uint8_t *)timer;
            job->capacity = sizeof(*timer);
            job->position = BCL_DELAYED;
            timer->due = milliseconds < 0 ? UINT64_MAX : h->wait_milliseconds + (uint64_t)milliseconds;
        } else {
            job->position = BCL_FINISHED;
            if (completed) job->target = a[0];
        }
        *out = object_value(job->reference);
        return XXEMUL_STATUS_OK;
    }
    if (!m->has_this || count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    job = lookup(h, vm, (uint32_t)a[0].bits);
    if (!job || job->kind != BCL_TASK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->name, "GetAwaiter") && returned->element_type == 17) {
        xxemul_dotnet_value task = a[0];
        *out = xxemul_dotnet_vm_default_value(vm, returned);
        return xxemul_dotnet_vm_struct_field(vm, returned, out, &collection_object, 0, 1, &task);
    }
    if (!strcmp(m->name, "get_IsCompleted") || !strcmp(m->name, "get_IsFaulted")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, job->position == BCL_FINISHED && (!strcmp(m->name, "get_IsCompleted") || job->closed));
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(m->name, "get_Result") || !strcmp(m->name, "Wait")) {
        status = bcl_wait(h, vm, NULL, job, -1);
        if (status != XXEMUL_STATUS_OK) return status;
        if (job->closed) return bcl_aggregate_exception(vm, (uint32_t)job->target.bits);
        if (!strcmp(m->name, "get_Result")) *out = job->target;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status bcl_suspend(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *task,
                                const xxemul_dotnet_signature *signature, const xxemul_dotnet_value *a)
{
    const xxemul_dotnet_type *awaiter = signature->parameters[0].arguments, *state = signature->parameters[1].arguments;
    xxemul_dotnet_value address = a[1], awaited, machine;
    bcl_object *dependency;
    xxemul_status status;
    if (!awaiter || !state || (strcmp(awaiter->name, "System.Runtime.CompilerServices.TaskAwaiter") &&
        !collection_type_is(awaiter->name, "System.Runtime.CompilerServices.TaskAwaiter`1")))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_dotnet_vm_struct_field(vm, awaiter, &address, &collection_object, 0, 0, &awaited);
    if (status != XXEMUL_STATUS_OK) return status;
    dependency = lookup(h, vm, (uint32_t)awaited.bits);
    if (!dependency || dependency->kind != BCL_TASK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = xxemul_dotnet_vm_read_reference(vm, a[2], state->name, &machine);
    if (status != XXEMUL_STATUS_OK) return status;
    /* Optimized Roslyn machines are structs in a returning frame. Retain
     * the machine by value, never a pointer into that frame. */
    if (state->element_type == 17) {
        uint32_t reference;
        status = xxemul_dotnet_vm_box(vm, state->name, machine, &reference);
        if (status != XXEMUL_STATUS_OK) return status;
        machine = object_value(reference);
    }
    task->source = dependency->reference;
    task->target = machine;
    task->index = ++h->next_thread_id;
    task->position = BCL_SUSPENDED;
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_async_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                   const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                   size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    const xxemul_dotnet_type simple = {.name = (char *)m->type_name, .element_type = 17, .supported = 1};
    const xxemul_dotnet_type *type = strchr(m->type_name, '`') ? xxemul_dotnet_vm_closed_type(vm, m->type_name) : &simple;
    xxemul_dotnet_value receiver, task;
    bcl_object *job;
    xxemul_status status;
    if (!type || type->element_type != 17 || (type != &simple && type->argument_count != 1))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!m->has_this && !count && !strcmp(m->name, "Create")) {
        const char *name = "System.Threading.Tasks.Task";
        xxemul_dotnet_root root;
        if (type->argument_count) {
            const xxemul_dotnet_type *task_type;
            status = xxemul_dotnet_vm_construct_type(vm, "System.Threading.Tasks.Task`1", 18, type->arguments, 1, &task_type);
            if (status != XXEMUL_STATUS_OK) return status;
            name = task_type->name;
        }
        status = new_host_object(h, vm, name, BCL_TASK, &job);
        if (status != XXEMUL_STATUS_OK) return status;
        task = object_value(job->reference);
        xxemul_dotnet_vm_push_root(vm, &root, task);
        *out = xxemul_dotnet_vm_default_value(vm, type);
        status = xxemul_dotnet_vm_struct_field(vm, type, out, &collection_object, 0, 1, &task);
        xxemul_dotnet_vm_pop_root(vm, &root);
        return status;
    }
    if (!m->has_this || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    receiver = a[0];
    status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_object, 0, 0, &task);
    if (status != XXEMUL_STATUS_OK) return status;
    job = lookup(h, vm, (uint32_t)task.bits);
    if (!job || job->kind != BCL_TASK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 1 && !strcmp(m->name, "get_IsCompleted")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, job->position == BCL_FINISHED);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(m->name, "GetResult")) {
        status = bcl_wait(h, vm, NULL, job, -1);
        if (status != XXEMUL_STATUS_OK) return status;
        if (job->closed) return xxemul_dotnet_vm_raise(vm, (uint32_t)job->target.bits);
        if (type->argument_count) *out = job->target;
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(m->name, "Start") && signature->parameters[0].element_type == 16 &&
        signature->parameters[0].arguments) {
        job->position = BCL_RUNNING;
        status = xxemul_dotnet_vm_async_start(vm, signature->parameters[0].arguments, a[1]);
        if (status == XXEMUL_STATUS_OK && job->position != BCL_FINISHED && job->position != BCL_SUSPENDED)
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "no completion or continuation in %s", m->selector);
        return status;
    }
    if (count == 3 && (!strcmp(m->name, "AwaitUnsafeOnCompleted") || !strcmp(m->name, "AwaitOnCompleted")))
        return bcl_suspend(h, vm, job, signature, a);
    if ((count == 1 + type->argument_count && !strcmp(m->name, "SetResult")) ||
        (count == 2 && !strcmp(m->name, "SetException"))) {
        job->source = 0;
        job->position = BCL_FINISHED;
        job->target = count == 2 ? a[1] : value(XXEMUL_DOTNET_VALUE_VOID, 0);
        job->closed = !strcmp(m->name, "SetException");
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(m->name, "get_Task")) {
        *out = task;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* A single worker is a valid partition for these parallel operations.
 * Execute each delegate and reuse LINQ's checked numeric reduction. */
static xxemul_status bcl_parallel_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                      size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    xxemul_status status;
    if (count == 3 && !strcmp(m->name, "For") &&
        !strcmp(m->signature, "(System.Int32,System.Int32,System.Action`1<System.Int32>)System.Threading.Tasks.ParallelLoopResult")) {
        int64_t i, end;
        xxemul_dotnet_value complete = value(XXEMUL_DOTNET_VALUE_I4, 1);
        if (!a[2].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (!integer(a[0], &i) || !integer(a[1], &end)) return XXEMUL_STATUS_DECODE_ERROR;
        for (; i < end; ++i) {
            xxemul_dotnet_value index = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)i), ignored;
            status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)a[2].bits, &index, 1, &ignored);
            if (status != XXEMUL_STATUS_OK) {
                uint32_t exception = xxemul_dotnet_vm_exception(vm);
                xxemul_dotnet_root root;
                if (!exception) return status;
                xxemul_dotnet_vm_push_root(vm, &root, object_value(exception));
                xxemul_dotnet_vm_clear_exception(vm);
                status = bcl_aggregate_exception(vm, exception);
                xxemul_dotnet_vm_pop_root(vm, &root);
                return status;
            }
        }
        *out = xxemul_dotnet_vm_default_value(vm, &signature->return_type);
        return xxemul_dotnet_vm_struct_field(vm, &signature->return_type, out, &collection_bool, 0, 1, &complete);
    }
    if (count == 1 && !strcmp(m->name, "get_IsCompleted") && !strcmp(m->type_name, "System.Threading.Tasks.ParallelLoopResult")) {
        static const xxemul_dotnet_type loop = {.element_type = 17, .name = "System.Threading.Tasks.ParallelLoopResult", .supported = 1};
        xxemul_dotnet_value receiver = a[0];
        return xxemul_dotnet_vm_struct_field(vm, &loop, &receiver, &collection_bool, 0, 0, out);
    }
    if (count == 1 && !m->has_this && !strcmp(m->type_name, "System.Linq.ParallelEnumerable")) {
        bcl_object *query;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (!strcmp(m->name, "AsParallel") && collection_type_is(signature->parameters[0].name, linq_enumerable) &&
            collection_type_is(signature->return_type.name, "System.Linq.ParallelQuery`1")) {
            status = new_host_object(h, vm, signature->return_type.name, BCL_PARALLEL_QUERY, &query);
            if (status != XXEMUL_STATUS_OK) return status;
            query->source = (uint32_t)a[0].bits;
            *out = object_value(query->reference);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(m->name, "Sum") && collection_type_is(signature->parameters[0].name, "System.Linq.ParallelQuery`1")) {
            xxemul_dotnet_value source;
            query = lookup(h, vm, (uint32_t)a[0].bits);
            if (!query || query->kind != BCL_PARALLEL_QUERY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            source = object_value(query->source);
            return linq_terminal(h, vm, LINQ_SUM, signature, &source, 1, out);
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
