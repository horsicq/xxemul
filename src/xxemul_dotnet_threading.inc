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
    return (job->kind == BCL_THREAD || job->kind == BCL_TASK || job->kind == BCL_WORK_ITEM) &&
           (job->position == BCL_RUNNABLE || job->position == BCL_RUNNING);
}

static xxemul_status bcl_run_job(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *job)
{
    xxemul_dotnet_value result = {0}, argument = job->target;
    uint32_t previous_id = h->thread_id, previous_reference = h->thread_reference;
    xxemul_status status;
    if (job->position != BCL_RUNNABLE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    job->position = BCL_RUNNING;
    h->thread_id = (uint32_t)job->index;
    h->thread_reference = job->kind == BCL_THREAD ? job->reference : 0;
    status = xxemul_dotnet_vm_invoke_delegate(vm, job->source, &argument, job->codec, &result);
    h->thread_id = previous_id;
    h->thread_reference = previous_reference;
    job->position = BCL_FINISHED;
    job->source = 0;
    job->target = result;
    if (status != XXEMUL_STATUS_OK && job->kind == BCL_TASK && xxemul_dotnet_vm_exception(vm)) {
        job->closed = 1;
        job->target = object_value(xxemul_dotnet_vm_exception(vm));
    }
    return status;
}

static xxemul_status bcl_thread_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                    size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature, *type = m->type_name;
    bcl_object *o;
    xxemul_status status;
    if (!strcmp(type, "System.Threading.Thread")) {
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
        if (!strcmp(type, "System.Threading.ManualResetEvent") && count == 2 &&
            !strcmp(name, ".ctor") && !strcmp(sig, "(System.Boolean)System.Void")) {
            o = attach(h, vm, (uint32_t)a[0].bits, BCL_WAIT_HANDLE);
            if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
            o->position = !!a[1].bits;
            return XXEMUL_STATUS_OK;
        }
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_WAIT_HANDLE || count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(name, "Dispose") || !strcmp(name, "Close")) {
            o->closed = 1;
            return XXEMUL_STATUS_OK;
        }
        if (o->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        if (!strcmp(name, "Set") || !strcmp(name, "Reset")) {
            o->position = !strcmp(name, "Set");
            *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "WaitOne") && !strcmp(sig, "()System.Boolean")) {
            while (!o->position) {
                bcl_object *job, *first = NULL;
                for (job = h->objects; job; job = job->next)
                    if (job->vm == vm && job->kind == BCL_WORK_ITEM && job->position == BCL_RUNNABLE) first = job;
                if (!first) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                status = bcl_run_job(h, vm, first);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status bcl_task_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                  const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                  size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    bcl_object *job;
    xxemul_status status;
    if (!m->has_this && count == 1 && !strcmp(m->type_name, "System.Threading.Tasks.Task") && !strcmp(m->name, "Run")) {
        if (!strncmp(m->signature, "(System.Func`1<", sizeof("(System.Func`1<") - 1) &&
            collection_type_is(signature->return_type.name, "System.Threading.Tasks.Task`1") &&
            signature->return_type.argument_count == 1 && signature->parameters[0].argument_count == 1 &&
            !strcmp(signature->return_type.arguments[0].name, signature->parameters[0].arguments[0].name)) {
            if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "function");
            status = new_host_object(h, vm, signature->return_type.name, BCL_TASK, &job);
            if (status != XXEMUL_STATUS_OK) return status;
            job->source = (uint32_t)a[0].bits;
            job->index = ++h->next_thread_id;
            job->position = BCL_RUNNABLE;
            *out = object_value(job->reference);
            return XXEMUL_STATUS_OK;
        }
    } else if (m->has_this && count == 1 && !strcmp(m->name, "GetAwaiter") &&
               collection_type_is(m->type_name, "System.Threading.Tasks.Task`1")) {
        const xxemul_dotnet_type *awaiter = &signature->return_type;
        xxemul_dotnet_value task = a[0];
        job = lookup(h, vm, (uint32_t)task.bits);
        if (!job || job->kind != BCL_TASK || awaiter->element_type != 17) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        /* Drive runnable work at the await boundary. The state machine can
         * then consume a completed awaiter without storing a continuation. */
        if (job->position == BCL_RUNNABLE) {
            status = bcl_run_job(h, vm, job);
            if (job->closed) xxemul_dotnet_vm_clear_exception(vm);
            else if (status != XXEMUL_STATUS_OK) return status;
        }
        if (job->position != BCL_FINISHED) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *out = xxemul_dotnet_vm_default_value(vm, awaiter);
        return xxemul_dotnet_vm_struct_field(vm, awaiter, out, &collection_object, 0, 1, &task);
    } else if (m->has_this && count == 1 && !strcmp(m->name, "get_Result") &&
               collection_type_is(m->type_name, "System.Threading.Tasks.Task`1")) {
        job = lookup(h, vm, (uint32_t)a[0].bits);
        if (!job || job->kind != BCL_TASK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (job->position != BCL_FINISHED) {
            status = bcl_run_job(h, vm, job);
            if (status != XXEMUL_STATUS_OK && !job->closed) return status;
        }
        if (job->closed) {
            uint32_t wrapper;
            status = xxemul_dotnet_vm_new_object(vm, "System.AggregateException", &wrapper);
            if (status != XXEMUL_STATUS_OK) return status;
            xxemul_dotnet_vm_set_exception(vm, wrapper, 0, (uint32_t)job->target.bits);
            return xxemul_dotnet_vm_raise(vm, wrapper);
        }
        *out = job->target;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status bcl_async_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                  const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                  size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    xxemul_dotnet_value receiver, task;
    bcl_object *job;
    xxemul_status status;
    if (!type || type->element_type != 17 || type->argument_count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (collection_type_is(type->name, "System.Runtime.CompilerServices.TaskAwaiter`1")) {
        if (!m->has_this || count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        receiver = a[0];
        status = xxemul_dotnet_vm_struct_field(vm, type, &receiver, &collection_object, 0, 0, &task);
        if (status != XXEMUL_STATUS_OK) return status;
        job = lookup(h, vm, (uint32_t)task.bits);
        if (!job || job->kind != BCL_TASK || job->position != BCL_FINISHED) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(m->name, "get_IsCompleted")) *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        else if (!strcmp(m->name, "GetResult")) {
            if (job->closed) return xxemul_dotnet_vm_raise(vm, (uint32_t)job->target.bits);
            *out = job->target;
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return XXEMUL_STATUS_OK;
    }
    if (!m->has_this && !count && !strcmp(m->name, "Create")) {
        const xxemul_dotnet_type *task_type;
        xxemul_dotnet_root root;
        status = xxemul_dotnet_vm_construct_type(vm, "System.Threading.Tasks.Task`1", 18, type->arguments, 1, &task_type);
        if (status != XXEMUL_STATUS_OK) return status;
        status = new_host_object(h, vm, task_type->name, BCL_TASK, &job);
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
    if (count == 2 && !strcmp(m->name, "Start") && signature->parameters[0].element_type == 16 &&
        signature->parameters[0].arguments) {
        job->position = BCL_RUNNING;
        status = xxemul_dotnet_vm_async_start(vm, signature->parameters[0].arguments, a[1]);
        if (status == XXEMUL_STATUS_OK && job->position != BCL_FINISHED)
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "suspension in %s", m->selector);
        return status;
    }
    if (count == 2 && (!strcmp(m->name, "SetResult") || !strcmp(m->name, "SetException"))) {
        job->position = BCL_FINISHED;
        job->target = a[1];
        job->closed = !strcmp(m->name, "SetException");
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(m->name, "get_Task")) {
        *out = task;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
