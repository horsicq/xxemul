/* SPDX-License-Identifier: MIT */
/* OS/2 LX threads share one address space and take turns on the guest CPU.
 * Waiters keep their original import frame until the call can complete. */
static uint64_t os2_thread_time(const xxemul_os2 *p)
{
    return p->elapsed_ms + p->timer_ticks / XXEMUL_DOS_AUDIO_PIT_HZ * 1000u +
           (p->timer_ticks % XXEMUL_DOS_AUDIO_PIT_HZ) * 1000u / XXEMUL_DOS_AUDIO_PIT_HZ;
}

static unsigned os2_create_thread(xxemul_os2 *p, const uint32_t *a)
{
    os2_thread *thread = NULL;
    uint8_t *out = os2_memory(p, a[0], 4u);
    uint32_t base;
    if (!out || !os2_memory(p, a[1], 1u)) return OS2_INVALID_ADDRESS;
    if (a[3] & ~3u || !a[4]) return OS2_INVALID_PARAMETER;
    if (a[4] > UINT32_MAX - 2u * OS2_PAGE_SIZE || p->last_tid == UINT32_MAX) return OS2_NOT_ENOUGH_MEMORY;
    for (unsigned i = 1u; i < OS2_THREAD_LIMIT; ++i) {
        if (!p->threads[i].tid) { thread = &p->threads[i]; break; }
        if (p->threads[i].done && !thread) thread = &p->threads[i];
    }
    if (!thread) return OS2_TOO_MANY_HANDLES;
    /* Reserve the first page for the TIB and TIB2, below the stack. */
    uint32_t size = (a[4] + OS2_PAGE_SIZE - 1u) & ~(OS2_PAGE_SIZE - 1u);
    unsigned rc = os2_allocate_raw(p, size + OS2_PAGE_SIZE, 0x13u, &base);
    if (rc) return rc;
    *thread = (os2_thread){.tid = ++p->last_tid, .tib = base, .stack_begin = base + OS2_PAGE_SIZE,
                           .stack_top = base + OS2_PAGE_SIZE + size, .suspended = (int)(a[3] & 1u),
                           .priority = p->threads[p->current_thread].priority, .mode = p->emulator->mode,
                           .segmented = p->emulator->x86_segmented};
    uint8_t *tib = os2_memory(p, base, 80u);
    os2_put32(tib, UINT32_MAX);
    os2_put32(tib + 4u, thread->stack_begin);
    os2_put32(tib + 8u, thread->stack_top);
    os2_put32(tib + 12u, base + 64u);
    os2_put32(tib + 16u, 20u);
    os2_put32(tib + 20u, thread->tid);
    os2_put32(tib + 64u, thread->tid);
    os2_put32(tib + 68u, thread->priority);
    os2_put32(tib + 72u, 20u);
    memcpy(thread->cpu.segment, p->emulator->x86.segment, sizeof(thread->cpu.segment));
    memcpy(thread->segments, p->emulator->dos_segments, sizeof(thread->segments));
    thread->cpu.ip = a[1];
    thread->cpu.flags = 2u;
    thread->cpu.gpr[XXEMUL_X86_RSP] = thread->stack_top - 8u;
    uint8_t *frame = os2_memory(p, thread->stack_top - 8u, 8u);
    os2_put32(frame, p->arena + 20u);
    os2_put32(frame + 4u, a[2]);
    os2_put32(out, thread->tid);
    ++p->thread_count;
    return OS2_OK;
}

static unsigned os2_set_priority(xxemul_os2 *p, const uint32_t *a)
{
    int32_t delta = (int32_t)a[2];
    if (a[0] > 2u) return 308u; /* ERROR_INVALID_SCOPE */
    if (a[1] > 4u) return 307u;
    if (delta < -31 || delta > 31) return 304u;
    if (a[0] != 2u && a[3] && a[3] != p->pid) {
        for (unsigned i = 0u; i < OS2_CHILD_LIMIT; ++i) {
            xxemul *machine = p->children[i].machine;
            if (machine && os2_set_priority(machine->os2, a) == OS2_OK) return OS2_OK;
        }
        return OS2_INVALID_PROCID;
    }
    for (unsigned i = 0u; i < OS2_THREAD_LIMIT; ++i) {
        os2_thread *t = &p->threads[i];
        if (!t->tid || t->done) continue;
        if (a[0] == 2u && (a[3] ? t->tid != a[3] : i != p->current_thread)) continue;
        int level = delta + (a[1] ? 0 : (int8_t)t->priority);
        if (level > 31) level = 31;
        if (level < -31) level = -31;
        t->priority = (a[1] ? a[1] << 8u : t->priority & 0xff00u) | (uint8_t)level;
        os2_put32(os2_memory(p, t->tib + 68u, 4u), t->priority);
        if (a[0] == 2u) return OS2_OK;
    }
    if (a[0] == 1u) { /* PRTYS_PROCESSTREE */
        uint32_t child[4] = {1u, a[1], a[2], 0u};
        for (unsigned i = 0u; i < OS2_CHILD_LIMIT; ++i)
            if (p->children[i].machine) os2_set_priority(p->children[i].machine->os2, child);
    }
    return a[0] == 2u ? 309u : OS2_OK;
}

static unsigned os2_suspend_thread(xxemul_os2 *p, uint32_t tid, int suspended)
{
    for (unsigned i = 0u; i < OS2_THREAD_LIMIT; ++i) {
        os2_thread *t = &p->threads[i];
        if (!tid || t->tid != tid || t->done) continue;
        if (suspended && i == p->current_thread) return OS2_INVALID_PARAMETER;
        t->suspended = suspended;
        return OS2_OK;
    }
    return 309u; /* ERROR_INVALID_THREADID */
}

static unsigned os2_sleep(xxemul_os2 *p, uint32_t delay)
{
    if (p->thread_count == 1u || p->critical_depth || p->terminating || p->exception_depth || p->pm_create.stage ||
        p->dll_init.active || p->signal16_call.active) p->elapsed_ms += delay;
    else {
        os2_thread *t = &p->threads[p->current_thread];
        t->wait = 229u;
        t->deadline = os2_thread_time(p) + delay;
    }
    return OS2_OK;
}

static unsigned os2_block_thread(xxemul_os2 *p, unsigned wait, uint32_t target, uint32_t timeout)
{
    os2_thread *t = &p->threads[p->current_thread];
    if (!timeout) return OS2_TIMEOUT;
    if (p->critical_depth || p->terminating || p->exception_depth || p->pm_create.stage || p->dll_init.active || p->signal16_call.active) {
        if (timeout == UINT32_MAX) return OS2_NOT_SUPPORTED;
        p->elapsed_ms += timeout;
        return OS2_TIMEOUT;
    }
    if (!t->wait) {
        t->wait = wait;
        t->target = target;
        t->deadline = timeout == UINT32_MAX ? UINT64_MAX : os2_thread_time(p) + timeout;
    }
    return t->deadline <= os2_thread_time(p) ? OS2_TIMEOUT : OS2_THREAD_PENDING;
}

static os2_thread *os2_find_join(xxemul_os2 *p, uint32_t tid, uint32_t self)
{
    os2_thread *running = NULL;
    for (unsigned i = 0; i < OS2_THREAD_LIMIT; ++i) {
        os2_thread *t = &p->threads[i];
        if (!t->tid || t->tid == self || (tid && tid != t->tid)) continue;
        if (t->done) return t;
        running = t;
    }
    return running;
}

static unsigned os2_wait_thread(xxemul_os2 *p, const uint32_t *a)
{
    uint8_t *out = os2_memory(p, a[0], 4u);
    if (!out) return OS2_INVALID_ADDRESS;
    if (a[1] > 1u) return OS2_INVALID_PARAMETER;
    uint32_t tid = os2_get32(out);
    os2_thread *target = os2_find_join(p, tid, p->threads[p->current_thread].tid);
    if (!target) return 309u;
    if (!target->done) return a[1] ? 294u : os2_block_thread(p, 349u, tid, UINT32_MAX);
    os2_put32(out, target->tid);
    target->tid = 0u;
    return OS2_OK;
}

static int os2_mux_ready(const xxemul_os2 *p, const os2_mux *mux, uint32_t tid);

static int os2_ready(xxemul_os2 *p, const os2_thread *t)
{
    if (!t->wait || t->deadline <= os2_thread_time(p)) return 1;
    switch (t->wait) {
        case 229u: return 0;
        case 329u: {
            unsigned i = t->target - OS2_EVENT_HANDLE_BASE - 1u;
            os2_serial_poll(p);
            return !p->events[i].used || p->events[i].posts;
        }
        case 334u: {
            unsigned i = t->target - OS2_MUTEX_HANDLE_BASE - 1u;
            return !p->mutexes[i].used || !p->mutexes[i].requests || p->mutexes[i].owner == t->tid;
        }
        case 340u: {
            const os2_mux *mux = &p->mux[t->target - OS2_MUX_BASE];
            os2_serial_poll(p);
            return !mux->references || !mux->count || os2_mux_ready(p, mux, t->tid) >= 0;
        }
        case 349u: {
            os2_thread *target = os2_find_join(p, t->target, t->tid);
            return !target || target->done;
        }
        default: return 0;
    }
}

static void os2_switch_thread(xxemul_os2 *p, unsigned index)
{
    os2_thread *old = p->threads + p->current_thread, *next = p->threads + index;
    xxemul *cpu = p->emulator;
    uint8_t *tls = os2_memory(p, p->arena + OS2_TLS_OFFSET, sizeof(old->tls));
    if (old != next) {
        if (!old->done) {
            old->cpu = cpu->x86;
            old->mode = cpu->mode;
            old->segmented = cpu->x86_segmented;
            old->mxcsr = cpu->x86_mxcsr;
            memcpy(old->segments, cpu->dos_segments, sizeof(old->segments));
            memcpy(old->fpu, (uint8_t *)cpu + offsetof(xxemul, x87_raw), sizeof(old->fpu));
            memcpy(old->tls, tls, sizeof(old->tls));
            old->must_complete = p->must_complete_count;
            old->initialized = 1;
        }
        cpu->x86 = next->cpu;
        cpu->mode = next->mode;
        cpu->x86_segmented = next->segmented;
        memcpy(cpu->dos_segments, next->segments, sizeof(next->segments));
        if (next->initialized) {
            memcpy((uint8_t *)cpu + offsetof(xxemul, x87_raw), next->fpu, sizeof(next->fpu));
            cpu->x86_mxcsr = next->mxcsr;
        } else {
            xxemul_x86_reset_x87(cpu);
            cpu->x86_mxcsr = 0x1f80u;
        }
        memcpy(tls, next->tls, sizeof(next->tls));
        p->current_thread = index;
        p->must_complete_count = next->must_complete;
        p->stack_begin = next->stack_begin;
        p->stack_top = next->stack_top;
        if (p->info_allocation) os2_refresh_infoseg(p);
    }
    if (next->wait == 229u) next->wait = 0u;
    /* A higher priority gets a longer time slice without starving peers. */
    p->quantum = (unsigned)(2048 + 512 * (int)(next->priority >> 8u) + 32 * (int8_t)next->priority);
}

static xxemul_status os2_schedule_thread(xxemul_os2 *p)
{
    uint64_t earliest = UINT64_MAX;
    for (unsigned i = 1u; i <= OS2_THREAD_LIMIT; ++i) {
        unsigned index = (p->current_thread + i) % OS2_THREAD_LIMIT;
        os2_thread *t = &p->threads[index];
        if (!t->tid || t->done || t->suspended) continue;
        if (os2_ready(p, t)) {
            os2_switch_thread(p, index);
            return XXEMUL_STATUS_OK;
        }
        if (t->deadline < earliest) earliest = t->deadline;
    }
    if (earliest != UINT64_MAX) {
        /* No runnable peer. Advance guest time to the first pending deadline. */
        p->elapsed_ms += earliest - os2_thread_time(p);
        return os2_schedule_thread(p);
    }
    snprintf(p->error, sizeof(p->error), "OS/2 threads have no runnable peer or pending timeout");
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static int os2_yield_thread(xxemul_os2 *p, xxemul_status *status)
{
    os2_thread *t = p->threads + p->current_thread;
    if (p->terminating || p->draining) return 0;
    if (!t->wait && (p->critical_depth || p->exception_depth || p->dll_init.active || p->signal16_call.active ||
                     p->pm_create.stage || p->thread_count == 1u || (p->quantum && --p->quantum))) return 0;
    if (t->wait && t->wait != 229u && os2_ready(p, t)) return 0;
    *status = os2_schedule_thread(p);
    return 1;
}

static xxemul_status os2_finish_thread(xxemul_os2 *p, uint32_t exit_code)
{
    os2_thread *t = p->threads + p->current_thread;
    if (p->thread_count == 1u) {
        p->exit_code = (int)exit_code;
        return XXEMUL_STATUS_HALTED;
    }
    t->done = 1;
    --p->thread_count;
    p->critical_depth = 0u;
    for (unsigned i = 0u; i < OS2_MUTEX_COUNT; ++i) {
        if (p->mutexes[i].owner == t->tid && p->mutexes[i].requests) {
            p->mutexes[i].requests = 0u;
            p->mutexes[i].abandoned = 1u;
        }
    }
    if (p->current_thread) os2_memory_info(p, 304u, &t->tib);
    return os2_schedule_thread(p);
}
