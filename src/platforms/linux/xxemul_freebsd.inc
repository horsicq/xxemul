/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The FreeBSD system calls beyond plain files, memory and sockets: threads
 * (thr_*, _umtx_op), thread memory (sysarch), time, sysctl, signals, kqueue
 * and the 64-bit inode stat. Included by xxemul_linux.c.
 *
 * Threads run one at a time and change only at a system call: when the running
 * one waits, yields, ends, or has made BSD_SLICE calls. Time is the guest's
 * own: it advances with the work done, and when every thread waits it jumps to
 * the first deadline, so a sleeping program costs no host time.
 *
 * Errors are Linux numbers here, as in the shared code; freebsd_errno turns
 * them into FreeBSD's when the call returns. */

#define BSD_SLICE 32u
#define BSD_FOREVER UINT64_MAX
#define BSD_KQ_CHANNEL UINT64_C(16)  /* + kqueue index: addresses no program can wait on */
#define BSD_SLEEP_CHANNEL UINT64_C(8)
#define BSD_CHANGE_CHANNEL UINT64_C(9) /* until a process does something: reads or writes a pipe, ends */
#define BSD_VFORK_CHANNEL UINT64_C(10)
#define TUX_FIFO_CHANNEL UINT64_C(11)
#define TUX_FIFO 4
#define TUX_FIFO_NEW (-2) /* peer of a reader that opened without waiting: no writer yet, so no hang-up */
#define BSD_PIPE_READ 2
#define BSD_PIPE_WRITE 3
#define NETBSD_SUSPEND_CHANNEL(lid) ((uint64_t)(lid) | UINT64_C(1) << 41)

#define BSD_EAGAIN 11
#define BSD_EBUSY 16
#define BSD_ESRCH 3
#define BSD_EINTR 4
#define BSD_ETIMEDOUT 110
#define BSD_LATE_RETRY 0xffffu /* freebsd_thread.late: make the call again instead */

static unsigned freebsd_errno(unsigned number)
{
    static const uint8_t from_88[] = {38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53,
                                      54, 55, 56, 57, 58, 59, 60, 61, 64, 65, 37, 36}; /* 88 ENOTSOCK .. 115 EINPROGRESS */
    if (number >= 88u && number < 88u + sizeof(from_88)) return from_88[number - 88u];
    switch (number) {
        case 11: return 35;  /* EAGAIN */
        case 35: return 11;  /* EDEADLK */
        case 36: return 63;  /* ENAMETOOLONG */
        case 38: return 78;  /* ENOSYS */
        case 39: return 66;  /* ENOTEMPTY */
        case 40: return 62;  /* ELOOP */
        default: return number;
    }
}

static freebsd_thread *freebsd_self(xxemul_linux_process *process)
{
    return &process->threads[process->thread_current];
}

static void freebsd_threads_begin(xxemul_linux_process *process)
{
    unsigned i;
    if (process->threads[process->thread_current].state) return;
    for (i = 0; i < BSD_MAX_THREADS; ++i) process->threads[i].deadline = BSD_FOREVER;
    process->thread_current = 0;
    process->threads[0].state = BSD_THREAD_READY;
    process->threads[0].tid = process->tux ? process->pid : 100101u;
    process->thread_next_tid = 100102u;
}

/* Nanoseconds since the program started. */
static uint64_t freebsd_now(xxemul_linux_process *process)
{
    return process->bsd_time_skipped + process->emulator->x86_tsc * 10u + process->bsd_calls * 1000u;
}

static uint64_t freebsd_epoch(xxemul_linux_process *process)
{
    if (!process->bsd_epoch) {
        int64_t seconds = 0;
        xxemul_clock_mode mode;
        if (xxemul_get_clock(process->emulator, &seconds, &mode) != XXEMUL_STATUS_OK || seconds <= 0) seconds = 1;
        process->bsd_epoch = (uint64_t)seconds;
    }
    return process->bsd_epoch;
}

/* time_t and long are 32 bits on i386 only; ARM has a 64-bit time_t and pads the pair. */
static unsigned freebsd_time_width(const xxemul_linux_process *process)
{
    if (process->tux) return process->is_64 || process->wide_time ? 8u : 4u;
    return !process->is_64 && process->emulator->arch == XXEMUL_ARCH_X86 && !process->netbsd && !process->openbsd ? 4u : 8u;
}

static int freebsd_put_time(xxemul_linux_process *process, uint64_t address, uint64_t nanoseconds, unsigned unit)
{
    unsigned width = freebsd_time_width(process);
    return linux_guest_store(process, address, width, nanoseconds / 1000000000u) &&
           linux_guest_store(process, address + width, (process->netbsd || process->openbsd) && !process->is_64 ? 4u : width, nanoseconds % 1000000000u / unit);
}

static int freebsd_get_time(xxemul_linux_process *process, uint64_t address, uint64_t *nanoseconds)
{
    unsigned width = freebsd_time_width(process);
    uint64_t seconds, fraction;
    if (!linux_guest_value(process, address, width, &seconds) || !linux_guest_value(process, address + width, process->is_64 || (process->tux && process->wide_time) ? 8u : 4u, &fraction)) return 0;
    if (width == 4u) seconds = (uint64_t)(int64_t)(int32_t)seconds;
    if ((int64_t)seconds < 0) seconds = 0, fraction = 0;
    if (fraction >= 1000000000u) return -1;
    *nanoseconds = seconds > UINT64_C(4000000000) ? UINT64_C(4000000000000000000) : seconds * 1000000000u + fraction;
    return 1;
}

static uint64_t freebsd_after(uint64_t now, uint64_t delay)
{
    return delay >= BSD_FOREVER - 1u - now ? BSD_FOREVER - 1u : now + delay;
}

/* Is it the wall clock? Else the time since the start; -1 for an unknown clock. */
static int freebsd_clock(uint64_t id)
{
    if (id == 0 || id == 9 || id == 10 || id == 13) return 1;
    return id <= 2 || id == 4 || id == 5 || id == 7 || id == 8 || id == 11 || id == 12 || id == 14 || id == 15 || id >= UINT64_C(0x80000000) ? 0 : -1;
}

/* Let the running thread wait. With retry it makes the same call again when it
 * is woken; otherwise the call returns 0. A passed deadline gives `late`. */
static uint64_t freebsd_wait(xxemul_linux_process *process, uint64_t channel, uint64_t deadline, unsigned late, int retry)
{
    freebsd_thread *self = freebsd_self(process);
    self->state = BSD_THREAD_WAITING;
    self->channel = channel;
    self->deadline = deadline;
    self->late = late;
    self->retry = (uint8_t)(retry != 0);
    self->remain_at = 0;
    self->remain_wide = process->wide_time;
    return 0;
}

static unsigned freebsd_waiters(const xxemul_linux_process *process, uint64_t channel)
{
    unsigned i, count = 0;
    for (i = 0; i < BSD_MAX_THREADS; ++i) count += process->threads[i].state == BSD_THREAD_WAITING && process->threads[i].channel == channel;
    return count;
}

static void freebsd_result_in(xxemul_linux_process *process, freebsd_thread *thread, unsigned error)
{
    if (process->tux) {
        const uint64_t value = 0u - (uint64_t)error;
        if (process->emulator->arch == XXEMUL_ARCH_ARM) thread->arm.gpr[0] = process->is_64 ? value : (uint32_t)value;
        else if (process->emulator->arch == XXEMUL_ARCH_PPC) linux_ppc_result(&thread->ppc, process->is_64, value);
        else if (process->emulator->arch == XXEMUL_ARCH_RISCV) thread->riscv.x[10] = value;
        else if (TUX_MIPS(process)) linux_mips_result(&thread->mips, &thread->mips64, process->is_64, value);
        else thread->x86.gpr[XXEMUL_X86_RAX] = process->is_64 ? value : (uint32_t)value;
        return;
    }
    error = error ? freebsd_errno(error) : 0;
    if (process->emulator->arch == XXEMUL_ARCH_ARM) {
        thread->arm.gpr[0] = error;
        thread->arm.pstate = (thread->arm.pstate & ~(UINT32_C(1) << 29)) | (error && !thread->plain_error ? UINT32_C(1) << 29 : 0);
    } else {
        thread->x86.gpr[XXEMUL_X86_RAX] = error;
        thread->x86.flags = (thread->x86.flags & ~UINT64_C(1)) | (error != 0 && !thread->plain_error);
    }
}

/* Make a waiting thread ready: error 0 is a wake-up. */
static void freebsd_ready(xxemul_linux_process *process, freebsd_thread *thread, unsigned error)
{
    if (thread->state != BSD_THREAD_WAITING) return;
    if (error && process->netbsd && thread->channel == NETBSD_SUSPEND_CHANNEL(thread->tid)) return; /* only _lwp_continue starts it */
    if (error && thread->channel == BSD_VFORK_CHANNEL) return;
    if (process->tux && thread->channel == TUX_FIFO_CHANNEL) {
        if (!error) { /* open already left the reserved descriptor in the result register */
            thread->state = BSD_THREAD_READY;
            thread->channel = 0;
            return;
        }
        (void)linux_close(process, (int)thread->fifo_fd);
    }
    thread->state = BSD_THREAD_READY;
    thread->channel = 0;
    if (thread->retry && !error) {
        if (process->emulator->arch == XXEMUL_ARCH_ARM) thread->arm.pc = thread->retry_ip;
        else if (process->emulator->arch == XXEMUL_ARCH_PPC) thread->ppc.pc = thread->retry_ip;
        else if (process->emulator->arch == XXEMUL_ARCH_RISCV) thread->riscv.pc = thread->retry_ip;
        else if (TUX_MIPS(process) && process->is_64) thread->mips64.pc = thread->retry_ip;
        else if (TUX_MIPS(process)) thread->mips.pc = (uint32_t)thread->retry_ip;
        else thread->x86.ip = thread->retry_ip;
        thread->retrying = 1; /* keeps its deadline */
        return;
    }
    if (error == BSD_EINTR && thread->remain_at) { /* the rest of a nanosleep */
        const uint64_t now = freebsd_now(process);
        process->wide_time = thread->remain_wide;
        (void)freebsd_put_time(process, thread->remain_at, thread->deadline > now ? thread->deadline - now : 0u, 1u);
    }
    thread->deadline = BSD_FOREVER;
    thread->retrying = 0;
    thread->sigwait = 0;
    freebsd_result_in(process, thread, error);
}

static uint64_t freebsd_wake(xxemul_linux_process *process, uint64_t channel, uint64_t limit)
{
    unsigned step;
    uint64_t count = 0;
    /* In turn, beginning after the running thread. */
    for (step = 1; step <= BSD_MAX_THREADS && count < limit; ++step) {
        freebsd_thread *thread = &process->threads[(process->thread_current + step) % BSD_MAX_THREADS];
        if (thread->state != BSD_THREAD_WAITING || thread->channel != channel) continue;
        freebsd_ready(process, thread, 0);
        ++count;
    }
    return count;
}

/* The deadline of a call that may be made again: only its first attempt reads the timeout. */
static uint64_t freebsd_deadline(xxemul_linux_process *process, uint64_t fresh)
{
    freebsd_thread *self = freebsd_self(process);
    if (!self->retrying) return fresh;
    self->retrying = 0;
    fresh = self->deadline;
    self->deadline = BSD_FOREVER;
    return fresh;
}

static void freebsd_context_save(xxemul_linux_process *process, freebsd_thread *thread)
{
    xxemul *e = process->emulator;
    thread->mode = e->mode;
    if (e->arch == XXEMUL_ARCH_ARM) {
        thread->arm = e->arm;
        thread->arm_pointer = e->arm_thread_pointer;
        thread->arm_pointer_valid = e->arm_thread_pointer_valid;
    } else if (e->arch == XXEMUL_ARCH_PPC) {
        thread->ppc = e->ppc;
        thread->ppc_fpscr = e->ppc_fpscr;
        memcpy(thread->ppc_vsr, e->ppc_vsr, sizeof(thread->ppc_vsr));
    } else if (e->arch == XXEMUL_ARCH_RISCV) {
        thread->riscv = e->riscv;
    } else if (TUX_MIPS(process)) {
        if (process->is_64) {
            thread->mips64 = e->mips64;
            memcpy(thread->mips64_fpr, e->mips64_fpr, sizeof(thread->mips64_fpr));
        } else {
            thread->mips = e->mips;
            memcpy(thread->mips_fpr, e->mips_fpr, sizeof(thread->mips_fpr));
        }
        thread->mips_thread_pointer = e->mips_thread_pointer;
        thread->mips_fcsr = e->mips_fcsr;
        thread->mips_fcc = e->mips_fcc;
    } else {
        thread->x86 = e->x86;
        memcpy(thread->x87_raw, e->x87_raw, sizeof(thread->x87_raw));
        memcpy(thread->x87_stack, e->x87_stack, sizeof(thread->x87_stack));
        memcpy(thread->x87_int, e->x87_int_val, sizeof(thread->x87_int));
        memcpy(thread->x87_is_int, e->x87_is_int, sizeof(thread->x87_is_int));
        thread->x87_tags = e->x87_tags;
        thread->x87_depth = e->x87_depth;
        thread->x87_top = e->x87_top;
        thread->x87_control = e->x87_control;
        thread->x87_status = e->x87_status;
        thread->mxcsr = e->x86_mxcsr;
        thread->fs_base = process->fs_base;
        thread->gs_base = process->gs_base;
        memcpy(thread->tls_base, process->tls_base, sizeof(thread->tls_base));
    }
}

static void freebsd_context_load(xxemul_linux_process *process, const freebsd_thread *thread)
{
    xxemul *e = process->emulator;
    e->mode = thread->mode;
    if (e->arch == XXEMUL_ARCH_ARM) {
        e->arm = thread->arm;
        e->arm_thread_pointer = thread->arm_pointer;
        e->arm_thread_pointer_valid = thread->arm_pointer_valid;
        e->arm_exclusive_size = 0u;
    } else if (e->arch == XXEMUL_ARCH_PPC) {
        e->ppc = thread->ppc;
        e->ppc_fpscr = thread->ppc_fpscr;
        memcpy(e->ppc_vsr, thread->ppc_vsr, sizeof(e->ppc_vsr));
        e->mips64_reservation_valid = 0; /* shared by lwarx and ldarx */
    } else if (e->arch == XXEMUL_ARCH_RISCV) {
        e->riscv = thread->riscv;
        e->riscv.reservation_size = 0;
    } else if (TUX_MIPS(process)) {
        if (process->is_64) {
            e->mips64 = thread->mips64;
            memcpy(e->mips64_fpr, thread->mips64_fpr, sizeof(e->mips64_fpr));
            e->mips64_reservation_valid = e->mips64_delay_pending = 0;
        } else {
            e->mips = thread->mips;
            memcpy(e->mips_fpr, thread->mips_fpr, sizeof(e->mips_fpr));
            e->mips_reservation_valid = e->mips_delay_pending = 0;
        }
        e->mips_thread_pointer = thread->mips_thread_pointer;
        e->mips_fcsr = thread->mips_fcsr;
        e->mips_fcc = thread->mips_fcc;
    } else {
        e->x86 = thread->x86;
        memcpy(e->x87_raw, thread->x87_raw, sizeof(thread->x87_raw));
        memcpy(e->x87_stack, thread->x87_stack, sizeof(thread->x87_stack));
        memcpy(e->x87_int_val, thread->x87_int, sizeof(thread->x87_int));
        memcpy(e->x87_is_int, thread->x87_is_int, sizeof(thread->x87_is_int));
        xxemul_x87_check_env_layout(e);
        e->x87_tags = thread->x87_tags;
        e->x87_depth = thread->x87_depth;
        e->x87_top = thread->x87_top;
        e->x87_control = thread->x87_control;
        e->x87_status = thread->x87_status;
        e->x86_mxcsr = thread->mxcsr;
        process->fs_base = thread->fs_base;
        process->gs_base = thread->gs_base;
        memcpy(process->tls_base, thread->tls_base, sizeof(process->tls_base));
        e->dos_context_transfer = 1u; /* the core resumes at x86.ip after this call */
    }
}

static int freebsd_kq_ready(xxemul_linux_process *process, int kq);
static uint64_t freebsd_signal(xxemul_linux_process *process, freebsd_thread *thread, uint64_t sig);
static int bsd_family_others(const xxemul_linux_process *process);
static int bsd_signal_due(const xxemul_linux_process *process);
static void bsd_continue(xxemul_linux_process *process);
static uint64_t bsd_fork(xxemul_linux_process *process, int wait);
static uint64_t bsd_wait4(xxemul_linux_process *process, const uint64_t *args);
static uint64_t freebsd_wait6(xxemul_linux_process *process, const uint64_t *args);
static unsigned bsd_usage_size(const xxemul_linux_process *process);
static uint64_t freebsd_procctl(xxemul_linux_process *process, uint64_t kind, uint64_t id, uint64_t command, uint64_t data);
static uint64_t freebsd_rfork(xxemul_linux_process *process, uint64_t flags);
static uint64_t bsd_kill(xxemul_linux_process *process, uint64_t target, uint64_t sig);
static uint64_t bsd_setpgid(xxemul_linux_process *process, uint64_t pid, uint64_t group);
static uint64_t bsd_setsid(xxemul_linux_process *process);
static uint64_t bsd_group_of(xxemul_linux_process *process, uint64_t pid, int session);
static int bsd_is_foreground(uint64_t request);
static uint64_t bsd_foreground_ioctl(xxemul_linux_process *process, int fd, uint64_t request, uint64_t address);
static uint64_t bsd_open_terminal(xxemul_linux_process *process, uint64_t address);
static uint64_t bsd_write(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count, int vector);
static void bsd_socket_begin(xxemul_linux_process *process);
static uint64_t bsd_socket_wait(xxemul_linux_process *process, int fd, uint64_t flags, uint64_t result);
static unsigned bsd_exec_script(xxemul_linux_process *process);
static uint64_t netbsd_resume(const xxemul_linux_process *process);
static uint64_t netbsd_open(xxemul_linux_process *process, uint64_t directory, uint64_t path, uint64_t flags, uint64_t mode);
static uint64_t netbsd_execve(xxemul_linux_process *process, uint64_t path, uint64_t arguments, uint64_t environment);
static uint64_t netbsd_spawn(xxemul_linux_process *process, const uint64_t *arguments);

/* When the next timer of this kqueue fires (of any one for -1). */
static uint64_t freebsd_next_timer(const xxemul_linux_process *process, int kq)
{
    uint64_t first = BSD_FOREVER;
    unsigned i;
    for (i = 0; i < BSD_MAX_EVENTS; ++i) {
        const freebsd_event *event = &process->events[i];
        if (event->used && event->filter == -7 && !(event->flags & 8u) && (kq < 0 || event->kq == kq) && event->data < first) first = event->data;
    }
    return first;
}

/* The thread that takes a signal for the whole program: the running one if it
 * lets the signal in, or another one that does. NULL: it stays pending. */
static freebsd_thread *bsd_signal_thread(xxemul_linux_process *process, uint64_t sig)
{
    unsigned i;
    for (i = 0; i < BSD_MAX_THREADS; ++i) {
        freebsd_thread *thread = &process->threads[(process->thread_current + i) % BSD_MAX_THREADS];
        if (thread->state && !(thread->sigmask >> (sig - 1u) & 1u) &&
            !(thread->state == BSD_THREAD_WAITING && thread->channel == NETBSD_SUSPEND_CHANNEL(thread->tid))) return thread;
    }
    return NULL;
}

/* A thread that waits for it in sigwait. */
static freebsd_thread *bsd_sigwait_thread(xxemul_linux_process *process, uint64_t sig)
{
    unsigned i;
    for (i = 0; i < BSD_MAX_THREADS; ++i)
        if (process->threads[i].state == BSD_THREAD_WAITING && (process->threads[i].sigwait >> sig & 1u)) return &process->threads[i];
    return NULL;
}

/* Does anybody ask a kqueue for this signal? */
static int bsd_signal_watched(const xxemul_linux_process *process, uint64_t sig)
{
    unsigned i;
    for (i = 0; i < BSD_MAX_EVENTS; ++i)
        if (process->events[i].used && process->events[i].filter == -6 && process->events[i].ident == sig) return 1;
    return 0;
}

/* Can the alarm end a wait? */
static int bsd_alarm_counts(xxemul_linux_process *process)
{
    if (!process->bsd_alarm) return 0;
    if (bsd_sigwait_thread(process, 14u) != NULL || bsd_signal_watched(process, 14u)) return 1;
    return process->sigaction_table[14].handler != 1u && bsd_signal_thread(process, 14u) != NULL;
}

static void bsd_alarm_check(xxemul_linux_process *process)
{
    const uint64_t now = freebsd_now(process);
    if (!process->bsd_alarm || process->bsd_alarm > now) return;
    process->bsd_alarm = process->bsd_alarm_period ? freebsd_after(now, process->bsd_alarm_period) : 0;
    (void)freebsd_signal(process, NULL, 14u); /* SIGALRM */
}

/* Run the next thread that can. When all of them wait, time passes until the
 * first deadline, unless another process may do something before: then this
 * one waits as a whole. Returns 0 when there is none. */
static int freebsd_next(xxemul_linux_process *process)
{
    freebsd_thread *next = NULL;
    unsigned step;
    process->park_until = BSD_FOREVER;
    if (process->vfork_child) return 0; /* it has the memory */
    for (;;) {
        uint64_t now = freebsd_now(process), first = BSD_FOREVER;
        for (step = 1; step <= BSD_MAX_THREADS; ++step) {
            freebsd_thread *thread = &process->threads[(process->thread_current + step) % BSD_MAX_THREADS];
            if (thread->state == BSD_THREAD_WAITING) {
                if (thread->channel >= BSD_KQ_CHANNEL && thread->channel < BSD_KQ_CHANNEL + LINUX_MAX_FILES &&
                    freebsd_kq_ready(process, (int)(thread->channel - BSD_KQ_CHANNEL))) freebsd_ready(process, thread, 0);
                else if (thread->deadline <= now) freebsd_ready(process, thread, thread->late == BSD_LATE_RETRY ? 0 : thread->late);
                else {
                    uint64_t until = thread->deadline;
                    if (thread->channel >= BSD_KQ_CHANNEL && thread->channel < BSD_KQ_CHANNEL + LINUX_MAX_FILES) {
                        const uint64_t timer = freebsd_next_timer(process, (int)(thread->channel - BSD_KQ_CHANNEL));
                        if (timer < until) until = timer;
                    }
                    if (until < first) first = until;
                }
            }
            if (thread->state == BSD_THREAD_READY && next == NULL) next = thread;
        }
        if (next != NULL) break;
        if (process->bsd_alarm < first && bsd_alarm_counts(process)) first = process->bsd_alarm;
        process->park_until = first;
        if (first == BSD_FOREVER || bsd_family_others(process) || BSD_AT_TERMINAL(process)) return 0;
        process->bsd_time_skipped += first > now ? first - now : 0u;
        bsd_alarm_check(process);
        if (process->exited) return 1;
    }
    process->thread_slice = 0;
    process->thread_current = (unsigned)(next - process->threads);
    freebsd_context_load(process, next);
    if (next->lwpctl) {
        uint64_t turns = 0;
        (void)linux_guest_value(process, next->lwpctl + 4u, 4u, &turns);
        (void)linux_guest_store(process, next->lwpctl, 4u, 0);
        (void)linux_guest_store(process, next->lwpctl + 4u, 4u, turns + 1u);
    }
    return 1;
}

/* After a call: change the thread when the running one waits, has ended, or has
 * had its share. Returns 0 when no thread can ever run again. */
static int freebsd_schedule(xxemul_linux_process *process)
{
    xxemul *e = process->emulator;
    freebsd_thread *self = freebsd_self(process);
    unsigned i;
    if (self->state != BSD_THREAD_WAITING) bsd_alarm_check(process); /* a waiting one gets its result in the saved registers, below */
    if (process->exited) return 1;
    if (self->state == BSD_THREAD_READY) {
        if (!process->thread_yield && ++process->thread_slice < BSD_SLICE) return 1;
        process->thread_yield = 0;
        process->thread_slice = 0;
        for (i = 0; i < BSD_MAX_THREADS; ++i)
            if (i != process->thread_current && process->threads[i].state) break;
        if (i == BSD_MAX_THREADS) return 1;
    }
    if (self->state) {
        uint64_t resume, call;
        freebsd_context_save(process, self);
        if (e->arch != XXEMUL_ARCH_X86) {
            resume = linux_current_pc(e); /* already past the system call */
            call = resume - (e->mode == XXEMUL_MODE_ARM_T32 ? 2u : 4u);
        } else {
            resume = e->dos_context_transfer ? e->x86.ip : process->is_64 ? e->x86.gpr[XXEMUL_X86_RCX] : (uint32_t)(e->x86.ip + 2u);
            call = process->is_64 ? resume - 2u : e->x86.ip;
            self->x86.ip = resume;
        }
        self->retry_ip = call;
        if (self->lwpctl) (void)linux_guest_store(process, self->lwpctl, 4u, UINT32_MAX); /* it does not run */
        if (self->state == BSD_THREAD_WAITING) bsd_alarm_check(process);
        if (process->exited) return 1;
    }
    return freebsd_next(process);
}

/* ---- threads ---------------------------------------------------------- */

static uint64_t freebsd_thr_new(xxemul_linux_process *process, uint64_t param, uint64_t size)
{
    xxemul *e = process->emulator;
    unsigned width = process->is_64 ? 8u : 4u, i;
    uint64_t field[8]; /* start, argument, stack, its size, TLS, its size, child tid, parent tid */
    freebsd_thread *thread = NULL, *self = freebsd_self(process);
    uint64_t sp;
    if (size < 8u * width || size > 256u) return linux_error(LINUX_EINVAL);
    for (i = 0; i < 8u; ++i)
        if (!linux_guest_value(process, param + (uint64_t)i * width, width, &field[i])) return linux_error(LINUX_EFAULT);
    for (i = 0; i < BSD_MAX_THREADS && thread == NULL; ++i)
        if (!process->threads[i].state) thread = &process->threads[i];
    if (thread == NULL) return linux_error(BSD_EAGAIN);
    sp = (field[2] + field[3]) & ~UINT64_C(15);
    memset(thread, 0, sizeof(*thread));
    freebsd_context_save(process, thread);
    thread->tid = process->thread_next_tid;
    if ((field[6] && !linux_guest_store(process, field[6], width, thread->tid)) || (field[7] && !linux_guest_store(process, field[7], width, thread->tid)))
        return linux_error(LINUX_EFAULT);
    if (e->arch == XXEMUL_ARCH_ARM) {
        thread->arm.sp = sp;
        thread->arm.gpr[0] = field[1];
        thread->arm.pc = field[0] & ~UINT64_C(1);
        thread->arm_pointer = field[4];
        thread->arm_pointer_valid = 1u;
        if (!process->is_64) {
            thread->mode = (field[0] & 1u) ? XXEMUL_MODE_ARM_T32 : XXEMUL_MODE_ARM_A32;
            thread->arm.pstate &= ~UINT32_C(0x0600fc20); /* not inside an IT block */
            if (field[0] & 1u) thread->arm.pstate |= UINT32_C(0x20);
        }
    } else if (process->is_64) {
        sp -= 8u;
        thread->x86.gpr[XXEMUL_X86_RSP] = sp;
        thread->x86.gpr[XXEMUL_X86_RBP] = 0;
        thread->x86.gpr[XXEMUL_X86_RDI] = field[1];
        thread->x86.ip = field[0];
        thread->fs_base = field[4];
    } else {
        sp = (uint32_t)(((field[2] + field[3] - 4u) & ~UINT64_C(15)) - 4u);
        if (!linux_guest_store(process, sp, 4u, 0) || !linux_guest_store(process, sp + 4u, 4u, field[1])) return linux_error(LINUX_EFAULT);
        thread->x86.gpr[XXEMUL_X86_RSP] = sp;
        thread->x86.gpr[XXEMUL_X86_RBP] = 0;
        thread->x86.ip = field[0];
        if (field[4]) {
            thread->gs_base = field[4];
            thread->x86.segment[XXEMUL_X86_GS] = 0x1bu;
        }
    }
    thread->sigmask = self->sigmask;
    thread->deadline = BSD_FOREVER;
    thread->state = BSD_THREAD_READY;
    ++process->thread_next_tid;
    return 0;
}

static freebsd_thread *freebsd_find_thread(xxemul_linux_process *process, uint64_t tid)
{
    unsigned i;
    for (i = 0; i < BSD_MAX_THREADS; ++i)
        if (process->threads[i].state && process->threads[i].tid == (uint32_t)tid) return &process->threads[i];
    return NULL;
}

/* The common tail of kill (thread NULL: whoever lets it in) and thr_kill. */
static uint64_t freebsd_signal(xxemul_linux_process *process, freebsd_thread *thread, uint64_t sig)
{
    freebsd_thread *waiter;
    uint64_t handler, bit;
    unsigned i;
    int ignored;
    if (sig >= LINUX_NSIG) return linux_error(LINUX_EINVAL);
    if (sig == 0) return 0;
    bit = UINT64_C(1) << sig;
    if (sig == BSD_SIGCONT(process) || bsd_signal_stops(process, sig)) { /* CONT and the ones that stop undo each other */
        const uint64_t undone = sig != BSD_SIGCONT(process) ? UINT64_C(1) << BSD_SIGCONT(process)
                                                            : UINT64_C(1) << BSD_SIGSTOP(process) | UINT64_C(1) << BSD_SIGTSTP(process) | UINT64_C(3) << BSD_SIGTTIN(process);
        process->bsd_pending &= ~undone;
        for (i = 0; i < BSD_MAX_THREADS; ++i) process->threads[i].pending &= ~undone;
        if (sig == BSD_SIGCONT(process)) bsd_continue(process); /* also when it is blocked or ignored */
        if (process->exited) return 0;
    }
    waiter = thread == NULL ? bsd_sigwait_thread(process, sig) : thread->state == BSD_THREAD_WAITING && (thread->sigwait & bit) ? thread : NULL;
    handler = process->sigaction_table[sig].handler;
    ignored = handler == 1u || (handler == 0u && bsd_signal_harmless(process, sig));
    if (waiter != NULL || ignored || !process->stopped || sig == 9u) /* else it is counted when it is posted again */
        for (i = 0; i < BSD_MAX_EVENTS; ++i)
            if (process->events[i].used && process->events[i].filter == -6 && process->events[i].ident == sig) ++process->events[i].data;
    if (waiter != NULL) {
        waiter->pending |= bit;
        freebsd_ready(process, waiter, 0); /* its call finds the signal */
        return 0;
    }
    if (ignored) return 0;
    if (process->stopped && sig != 9u) { /* it finds the signal when it goes on */
        if (handler == 0u && bsd_signal_stops(process, sig)) return 0;
        if (thread != NULL) thread->pending |= bit;
        else process->bsd_pending |= bit;
        return 0;
    }
    if (thread == NULL) {
        thread = bsd_signal_thread(process, sig);
        if (thread == NULL) {
            process->bsd_pending |= bit;
            return 0;
        }
    }
    if (handler == 0u && !(thread->sigmask >> (sig - 1u) & 1u)) {
        if (bsd_held(process) & bit) process->bsd_pending |= bit;
        else if (bsd_signal_stops(process, sig)) (void)bsd_stop(process, sig);
        else bsd_signal_end(process, sig);
        return 0;
    }
    thread->pending |= bit;
    if (thread->state == BSD_THREAD_WAITING && !(thread->sigmask >> (sig - 1u) & 1u)) {
        const int again = thread->channel == BSD_CHANGE_CHANNEL && (process->sigaction_table[sig].flags & BSD_SA_RESTART(process));
        freebsd_ready(process, thread, again ? 0 : BSD_EINTR);
        thread->retrying = 0;
    }
    return 0;
}

/* ---- _umtx_op ---------------------------------------------------------- */

static uint64_t freebsd_umtx(xxemul_linux_process *process, uint64_t object, uint64_t operation, uint64_t value, uint64_t extra, uint64_t timeout)
{
    freebsd_thread *self = freebsd_self(process);
    unsigned width = process->is_64 ? 8u : 4u;
    uint64_t word, deadline = BSD_FOREVER, now = freebsd_now(process);
    const uint64_t contested = UINT32_C(0x80000000);
    int retrying = self->retrying;
    operation &= 0xffu; /* the high bits ask for the 32-bit layouts */
    if (operation == 2 || operation == 5 || operation == 8 || operation == 11 || operation == 12 || operation == 13 || operation == 15 ||
        operation == 17 || operation == 23) {
        if (timeout && !retrying) {
            unsigned time_size = freebsd_time_width(process) * 2u;
            uint64_t delay, flags = 0, clock = 0;
            int got = freebsd_get_time(process, timeout, &delay);
            if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
            if (operation != 8 && extra > time_size &&
                (!linux_guest_value(process, timeout + time_size, 4u, &flags) || !linux_guest_value(process, timeout + time_size + 4u, 4u, &clock)))
                return linux_error(LINUX_EFAULT);
            if (operation == 8) flags = value & 2u ? 1u : 0u; /* CVWAIT_ABSTIME */
            if (flags & 1u) {
                uint64_t start = freebsd_clock(clock) == 1 ? freebsd_epoch(process) * 1000000000u : 0u;
                deadline = delay > start ? delay - start : 0u;
            } else deadline = freebsd_after(now, delay);
        }
        deadline = freebsd_deadline(process, deadline);
    }
    switch (operation) {
        case 2: case 11: case 15: /* WAIT, WAIT_UINT, WAIT_UINT_PRIVATE */
            if (operation != 2) width = 4u, value = (uint32_t)value;
            if (!linux_guest_value(process, object, width, &word)) return linux_error(LINUX_EFAULT);
            if (word != value) return 0;
            return freebsd_wait(process, object, deadline, BSD_ETIMEDOUT, 0);
        case 3: case 16: /* WAKE, WAKE_PRIVATE */
            (void)freebsd_wake(process, object, (uint32_t)value > INT32_MAX ? BSD_MAX_THREADS : (uint32_t)value);
            return 0;
        case 21: { /* NWAKE_PRIVATE: value addresses, everyone waiting on each */
            uint64_t i;
            for (i = 0; i < value && i < 4096u; ++i) {
                if (!linux_guest_value(process, object + i * width, width, &word)) return linux_error(LINUX_EFAULT);
                (void)freebsd_wake(process, word, BSD_MAX_THREADS);
            }
            return 0;
        }
        case 4: case 5: case 17: /* MUTEX_TRYLOCK, MUTEX_LOCK, MUTEX_WAIT */
            if (!linux_guest_value(process, object, 4u, &word)) return linux_error(LINUX_EFAULT);
            if ((word & ~contested) == 0u) {
                if (operation == 17) return 0;
                return linux_guest_store(process, object, 4u, self->tid | (word & contested)) ? 0 : linux_error(LINUX_EFAULT);
            }
            if (operation == 4) return linux_error(BSD_EBUSY);
            if ((word & ~contested) == self->tid && operation == 5) return linux_error(35); /* EDEADLK */
            if (!linux_guest_store(process, object, 4u, word | contested)) return linux_error(LINUX_EFAULT);
            return freebsd_wait(process, object, deadline, BSD_ETIMEDOUT, operation == 5);
        case 6: /* MUTEX_UNLOCK */
            if (!linux_guest_value(process, object, 4u, &word)) return linux_error(LINUX_EFAULT);
            if ((word & ~contested) != self->tid) return linux_error(LINUX_EPERM);
            if (!linux_guest_store(process, object, 4u, freebsd_waiters(process, object) > 1u ? contested : 0u)) return linux_error(LINUX_EFAULT);
            (void)freebsd_wake(process, object, 1u);
            return 0;
        case 18: case 22: /* MUTEX_WAKE, MUTEX_WAKE2 */
            if (!linux_guest_value(process, object, 4u, &word)) return linux_error(LINUX_EFAULT);
            if (freebsd_waiters(process, object) <= 1u && (word & ~contested) == 0u && !linux_guest_store(process, object, 4u, 0u)) return linux_error(LINUX_EFAULT);
            (void)freebsd_wake(process, object, 1u);
            return 0;
        case 8: /* CV_WAIT: extra is the mutex, which it releases */
            if (!linux_guest_store(process, object, 4u, 1u) || !linux_guest_value(process, extra, 4u, &word)) return linux_error(LINUX_EFAULT);
            if ((word & ~contested) != self->tid) return linux_error(LINUX_EPERM);
            if (!linux_guest_store(process, extra, 4u, freebsd_waiters(process, extra) > 1u ? contested : 0u)) return linux_error(LINUX_EFAULT);
            (void)freebsd_wake(process, extra, 1u);
            return freebsd_wait(process, object, deadline, BSD_ETIMEDOUT, 0);
        case 9: case 10: /* CV_SIGNAL, CV_BROADCAST */
            (void)freebsd_wake(process, object, operation == 9 ? 1u : BSD_MAX_THREADS);
            if (!freebsd_waiters(process, object) && !linux_guest_store(process, object, 4u, 0u)) return linux_error(LINUX_EFAULT);
            return 0;
        case 12: case 13: { /* RW_RDLOCK, RW_WRLOCK: bit 31 written, 30 writers wait, 29 readers wait, else the readers */
            const uint64_t blocked = operation == 13 ? contested | UINT32_C(0x1fffffff) : contested;
            if (!linux_guest_value(process, object, 4u, &word)) return linux_error(LINUX_EFAULT);
            if (!(word & blocked)) {
                word = operation == 13 ? word | contested : word + 1u;
                return linux_guest_store(process, object, 4u, word) ? 0 : linux_error(LINUX_EFAULT);
            }
            if (!linux_guest_store(process, object, 4u, word | (operation == 13 ? UINT32_C(0x40000000) : UINT32_C(0x20000000)))) return linux_error(LINUX_EFAULT);
            return freebsd_wait(process, object, deadline, BSD_ETIMEDOUT, 1);
        }
        case 14: /* RW_UNLOCK */
            if (!linux_guest_value(process, object, 4u, &word)) return linux_error(LINUX_EFAULT);
            if (word & contested) word &= ~contested;
            else if (word & UINT32_C(0x1fffffff)) --word;
            else return linux_error(LINUX_EPERM);
            if (!(word & UINT32_C(0x1fffffff))) {
                word = 0;
                (void)freebsd_wake(process, object, BSD_MAX_THREADS); /* they set their bits again if they still wait */
            }
            return linux_guest_store(process, object, 4u, word) ? 0 : linux_error(LINUX_EFAULT);
        case 23: /* SEM2_WAIT: the count, bit 31 set while someone waits */
            if (!linux_guest_value(process, object, 4u, &word)) return linux_error(LINUX_EFAULT);
            if (word & ~contested) return 0;
            if (!linux_guest_store(process, object, 4u, contested)) return linux_error(LINUX_EFAULT);
            return freebsd_wait(process, object, deadline, BSD_ETIMEDOUT, 0);
        case 24: /* SEM2_WAKE */
            if (freebsd_waiters(process, object) <= 1u) {
                if (!linux_guest_value(process, object, 4u, &word) || !linux_guest_store(process, object, 4u, word & ~contested)) return linux_error(LINUX_EFAULT);
            }
            (void)freebsd_wake(process, object, 1u);
            return 0;
        case 26: return 0; /* ROBUST_LISTS: only matter when an owner dies */
        default: return linux_error(LINUX_EINVAL);
    }
}

/* ---- kqueue ------------------------------------------------------------ */

static int bsd_pipe_ready(const xxemul_linux_process *process, const linux_file *file, int writing, uint64_t *data);
static int freebsd_event_ready(xxemul_linux_process *process, const freebsd_event *event, uint64_t *data)
{
    linux_file *file;
    *data = 0;
    if (event->flags & 8u) return 0; /* EV_DISABLE */
    switch (event->filter) {
        case -11: return event->triggered; /* EVFILT_USER */
        case -6: return (*data = event->data) != 0; /* EVFILT_SIGNAL: how many came */
        case -7: *data = 1; return freebsd_now(process) >= event->data; /* EVFILT_TIMER */
        case -1: case -2:
            file = linux_fd(process, (int)event->ident);
            if (file == NULL || !file->open) return linux_stdio(process, (int)event->ident) >= 0 && event->filter == -2;
            if (file->net_sock >= 0) return xxemul_net_ready(process->emulator, file->net_sock, event->filter == -2, data);
            if (BSD_LOCAL_FILE(file)) {
                if (event->filter == -1) *data = bsd_local_available(process, file);
                return (bsd_local_ready(process, file) & (event->filter == -2 ? 4u : 1u)) != 0;
            }
            if (file->pipe > 1) return bsd_pipe_ready(process, file, event->filter == -2, data);
            if (event->filter == -2) return 1;
            if (file->comm_port >= 0) return (*data = xxemul_serial_rx_count(process->emulator, (unsigned)file->comm_port)) != 0;
            *data = file->size > file->offset ? file->size - file->offset : 0;
            return *data != 0;
        default: return 0;
    }
}

/* An EV_CLEAR event is reported when its state changes, not as long as it lasts. */
static int freebsd_event_due(xxemul_linux_process *process, freebsd_event *event, uint64_t *data)
{
    int ready = freebsd_event_ready(process, event, data);
    if (!ready) event->reported = 0;
    return ready && (!event->reported || *data != event->reported_data);
}

static int freebsd_kq_ready(xxemul_linux_process *process, int kq)
{
    unsigned i;
    uint64_t data;
    for (i = 0; i < BSD_MAX_EVENTS; ++i)
        if (process->events[i].used && process->events[i].kq == kq && freebsd_event_due(process, &process->events[i], &data)) return 1;
    return 0;
}

static uint64_t freebsd_kqueue(xxemul_linux_process *process)
{
    int fd = linux_new_fd(process);
    unsigned i;
    if (fd < 0) return linux_error(LINUX_EMFILE);
    linux_fd(process, fd)->kind = BSD_KQUEUE;
    for (i = 0; i < BSD_MAX_EVENTS; ++i)
        if (process->events[i].used && process->events[i].kq == process->fd_table[fd]) memset(&process->events[i], 0, sizeof(process->events[i]));
    return (uint64_t)fd;
}

/* NetBSD numbers the kinds of events from zero up. */
static uint64_t freebsd_filter(const xxemul_linux_process *process, uint64_t filter)
{
    if (process->openbsd) return (uint16_t)filter == 0xfff6u ? 0xfff5u : (uint16_t)filter == 0xfff5u ? 0xff9cu : filter; /* USER is -10 */
    if (!process->netbsd) return filter;
    return (uint16_t)(filter == 0 ? -1 : filter == 1 ? -2 : filter == 5 ? -6 : filter == 6 ? -7 : filter == 8 ? -11 : -100);
}
static uint32_t freebsd_filter_out(const xxemul_linux_process *process, int16_t filter)
{
    if (process->openbsd && filter == -11) return 0xfff6u;
    if (!process->netbsd) return (uint16_t)filter;
    return filter == -1 ? 0u : filter == -2 ? 1u : filter == -6 ? 5u : filter == -7 ? 6u : 8u;
}

/* struct kevent: identifier, filter, flags, fflags, data, pointer, and since FreeBSD 12 four spare quads.
 * NetBSD has 32-bit filters and flags, and the quads since version 11. */
static uint64_t freebsd_kevent(xxemul_linux_process *process, const uint64_t *args, int old)
{
    linux_file *file = linux_fd(process, (int)(int32_t)args[0]);
    unsigned width = process->is_64 ? 8u : 4u;
    int i386 = !process->is_64 && process->emulator->arch == XXEMUL_ARCH_X86;
    const int net = process->netbsd;
    const unsigned part = net ? 4u : 2u, at_flags = width + part, at_fflags = width + 2u * part;
    unsigned data_width = old && !net && !process->openbsd ? width : 8u, at_data = net ? (process->is_64 ? 24u : 16u) : process->is_64 || (!old && !i386) ? 16u : 12u;
    unsigned at_pointer = at_data + data_width, size = old ? at_pointer + width : net ? at_pointer + width + 32u : process->is_64 || !i386 ? 64u : 56u;
    uint64_t deadline = BSD_FOREVER, n, count = 0, value, data;
    unsigned i;
    int kq;
    if (file == NULL || !file->open || file->kind != BSD_KQUEUE) return linux_error(LINUX_EBADF);
    kq = process->fd_table[(int)(int32_t)args[0]];
    if (args[2] > 1024u || args[4] > 4096u) return linux_error(LINUX_EINVAL);
    if (args[5]) {
        uint64_t delay;
        int got = freebsd_get_time(process, args[5], &delay);
        if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
        deadline = freebsd_after(freebsd_now(process), delay);
        if (!delay) deadline = 0;
    }
    if (!freebsd_self(process)->retrying) {
        for (n = 0; n < args[2]; ++n) {
            uint64_t at = args[1] + n * size, filter, flags, fflags, ident, pointer, told;
            freebsd_event *event = NULL, *free_slot = NULL;
            unsigned error = 0;
            if (!linux_guest_value(process, at, width, &ident) || !linux_guest_value(process, at + width, part, &filter) ||
                !linux_guest_value(process, at + at_flags, part, &flags) || !linux_guest_value(process, at + at_fflags, 4u, &fflags) ||
                !linux_guest_value(process, at + at_data, data_width, &data) || !linux_guest_value(process, at + at_pointer, width, &pointer))
                return linux_error(LINUX_EFAULT);
            told = filter;
            filter = freebsd_filter(process, filter);
            for (i = 0; i < BSD_MAX_EVENTS; ++i) {
                if (!process->events[i].used) {
                    if (!free_slot) free_slot = &process->events[i];
                } else if (process->events[i].kq == kq && process->events[i].ident == ident && process->events[i].filter == (int16_t)filter) event = &process->events[i];
            }
            if (event == NULL) {
                if (!(flags & 1u)) error = LINUX_ENOENT;
                else if ((int16_t)filter != -1 && (int16_t)filter != -2 && (int16_t)filter != -6 && (int16_t)filter != -7 && (int16_t)filter != -11) error = LINUX_EINVAL;
                else if (((int16_t)filter == -1 || (int16_t)filter == -2) && !linux_fd(process, (int)ident) && linux_stdio(process, (int)ident) < 0) error = LINUX_EBADF;
                else if ((int16_t)filter == -6 && (!ident || ident >= LINUX_NSIG)) error = LINUX_EINVAL;
                else if (!free_slot) error = LINUX_ENOMEM;
                else {
                    event = free_slot;
                    memset(event, 0, sizeof(*event));
                    event->used = 1;
                    event->kq = kq;
                    event->ident = ident;
                    event->filter = (int16_t)filter;
                }
            }
            if (!error) {
                if (flags & 2u) memset(event, 0, sizeof(*event)); /* EV_DELETE */
                else {
                    if (flags & 1u) {
                        event->pointer = pointer;
                        event->flags = (uint16_t)(flags & 0x30u); /* ONESHOT, CLEAR */
                        event->reported = 0;
                        if (event->filter == -7) {
                            static const uint32_t units[] = {1000000u, 1000000000u, 1000000u, 1000u, 1000u, 0u, 0u, 0u, 1u};
                            static const uint32_t netbsd_units[] = {1000000u, 1000000000u, 1000u, 1u};
                            uint64_t unit = net || process->openbsd ? netbsd_units[fflags & 3u] : (fflags & 15u) <= 8u ? units[fflags & 15u] : 1u;
                            event->period = data < UINT64_C(4000000000000000000) / (unit ? unit : 1u) ? data * (unit ? unit : 1u) : UINT64_C(4000000000000000000);
                            event->data = freebsd_after(freebsd_now(process), event->period);
                        }
                    }
                    if (flags & 4u) event->flags = (uint16_t)(event->flags & 0xfff7u);
                    if (flags & 8u) event->flags |= 8u;
                    if (event->filter == -11 && (fflags & UINT32_C(0x01000000))) event->triggered = 1;
                }
            }
            if (error || (flags & 0x40u)) { /* EV_RECEIPT */
                if (count >= args[4]) {
                    if (error) return linux_error(error);
                    continue;
                }
                at = args[3] + count++ * size;
                if (!linux_guest_store(process, at, width, ident) || !linux_guest_store(process, at + width, part, told) ||
                    !linux_guest_store(process, at + at_flags, part, 0x4000u) || !linux_guest_store(process, at + at_fflags, 4u, 0) ||
                    !linux_guest_store(process, at + at_data, data_width, error ? freebsd_errno(error) : 0) || !linux_guest_store(process, at + at_pointer, width, pointer))
                    return linux_error(LINUX_EFAULT);
            }
        }
        if (count) return count;
    }
    deadline = freebsd_deadline(process, deadline);
    if (!args[4]) return 0;
    for (i = 0; i < BSD_MAX_EVENTS && count < args[4]; ++i) {
        freebsd_event *event = &process->events[i];
        uint64_t at = args[3] + count * size;
        if (!event->used || event->kq != kq || !freebsd_event_due(process, event, &data)) continue;
        value = event->flags & 0x30u;
        for (n = at_pointer + width; n < size; n += 4u)
            if (!linux_guest_store(process, at + n, 4u, 0)) return linux_error(LINUX_EFAULT);
        if (!linux_guest_store(process, at, width, event->ident) || !linux_guest_store(process, at + width, part, freebsd_filter_out(process, event->filter)) ||
            !linux_guest_store(process, at + at_flags, part, value) || !linux_guest_store(process, at + at_fflags, 4u, 0) ||
            !linux_guest_store(process, at + at_data, data_width, data) || !linux_guest_store(process, at + at_pointer, width, event->pointer))
            return linux_error(LINUX_EFAULT);
        ++count;
        if (event->filter == -6) event->data = 0;
        if (event->filter == -7) event->data = freebsd_after(freebsd_now(process), event->period ? event->period : 1u);
        if (event->flags & 0x10u) memset(event, 0, sizeof(*event));
        else if (event->flags & 0x20u) {
            event->triggered = 0;
            if (event->filter != -6 && event->filter != -7 && event->filter != -11) event->reported = 1, event->reported_data = data;
        }
    }
    if (count || deadline <= freebsd_now(process)) return count;
    return freebsd_wait(process, BSD_KQ_CHANNEL + (uint64_t)kq, deadline, 0, 1);
}

/* ---- sysctl ------------------------------------------------------------ */

typedef struct freebsd_sysctl_name { const char *name; int32_t id[4]; } freebsd_sysctl_name;

static const freebsd_sysctl_name freebsd_sysctls[] = {
    {"kern.ostype", {1, 1}}, {"kern.osrelease", {1, 2}}, {"kern.osrevision", {1, 3}}, {"kern.version", {1, 4}}, {"kern.maxfiles", {1, 7}},
    {"kern.argmax", {1, 8}}, {"kern.hostname", {1, 10}}, {"kern.ngroups", {1, 18}}, {"kern.osreldate", {1, 24}}, {"kern.maxfilesperproc", {1, 27}},
    {"kern.usrstack", {1, 33}}, {"kern.arandom", {1, 37}}, {"hw.machine", {6, 1}}, {"hw.model", {6, 2}}, {"hw.ncpu", {6, 3}},
    {"hw.byteorder", {6, 4}}, {"hw.physmem", {6, 5}}, {"hw.pagesize", {6, 7}}, {"hw.machine_arch", {6, 11}}, {"hw.realmem", {6, 12}},
    {"kern.smp.cpus", {1, 1000}}, {"kern.smp.maxcpus", {1, 1001}}, {"hw.pagesizes", {6, 1000}}, {"hw.availpages", {6, 1001}}, {"kern.ipc.somaxconn", {1, 32, 3}},
    {"vm.overcommit", {2, 1000}}};

static uint64_t freebsd_sysctl(xxemul_linux_process *process, const int32_t *id, uint64_t count, uint64_t old, uint64_t old_size,
                               uint64_t fresh, uint64_t fresh_size)
{
    uint8_t value[1024];
    const char *text = NULL;
    unsigned width = process->is_64 ? 8u : 4u;
    int arm = process->emulator->arch == XXEMUL_ARCH_ARM;
    uint64_t length = 0, room = 0, number = 0;
    size_t i;
    memset(value, 0, sizeof(value));
    if (count < 1u) return linux_error(LINUX_EINVAL);
#define BSD_KEY(a, b) (count >= 2u && id[0] == (a) && id[1] == (b))
    if (BSD_KEY(0, 3)) { /* from a name to its numbers */
        char name[128];
        if (fresh_size >= sizeof(name) || !linux_guest_read(process, fresh, name, (size_t)fresh_size)) return linux_error(LINUX_EFAULT);
        name[fresh_size] = '\0';
        for (i = 0; i < sizeof(freebsd_sysctls) / sizeof(freebsd_sysctls[0]); ++i)
            if (!strcmp(name, freebsd_sysctls[i].name)) break;
        if (i == sizeof(freebsd_sysctls) / sizeof(freebsd_sysctls[0])) return linux_error(LINUX_ENOENT);
        for (length = 0; length < 4u && freebsd_sysctls[i].id[length]; ++length) linux_put_value(process, value, (size_t)length * 4u, (uint32_t)freebsd_sysctls[i].id[length], 4u);
        length *= 4u;
        fresh = 0;
    } else if (BSD_KEY(1, 1)) text = "FreeBSD";
    else if (BSD_KEY(1, 2)) text = "14.0-RELEASE";
    else if (BSD_KEY(1, 4)) text = "FreeBSD 14.0-RELEASE GENERIC\n";
    else if (BSD_KEY(1, 10)) text = "localhost";
    else if (BSD_KEY(1, 3)) length = 4u, number = 199506u;
    else if (BSD_KEY(1, 7) || BSD_KEY(1, 27)) length = 4u, number = LINUX_MAX_FDS;
    else if (BSD_KEY(1, 8)) length = 4u, number = 262144u;
    else if (BSD_KEY(1, 18)) length = 4u, number = 1023u;
    else if (BSD_KEY(1, 24)) length = 4u, number = 1400097u;
    else if (BSD_KEY(1, 33)) length = width, number = process->emulator->region_address + process->emulator->region_size;
    else if (BSD_KEY(1, 1000) || BSD_KEY(1, 1001) || BSD_KEY(6, 3)) length = 4u, number = 1u;
    else if (count == 3u && id[0] == 1 && id[1] == 32 && id[2] == 3) length = 4u, number = 128u;
    else if (BSD_KEY(1, 37)) { /* random bytes */
        length = 256u;
        for (i = 0; i < 256u; ++i) value[i] = (uint8_t)(freebsd_random(process) >> 56);
    } else if (count == 4u && id[0] == 1 && id[1] == 14 && id[2] == 12) text = process->self_path; /* KERN_PROC_PATHNAME */
    else if (BSD_KEY(6, 1)) text = arm ? process->is_64 ? "arm64" : "arm" : process->is_64 ? "amd64" : "i386";
    else if (BSD_KEY(6, 11)) text = arm ? process->is_64 ? "aarch64" : "armv7" : process->is_64 ? "amd64" : "i386";
    else if (BSD_KEY(6, 2)) text = "xxemul";
    else if (BSD_KEY(6, 4)) length = 4u, number = 1234u;
    else if (BSD_KEY(6, 5) || BSD_KEY(6, 12)) length = width, number = UINT32_C(0x40000000);
    else if (BSD_KEY(6, 7)) length = 4u, number = LINUX_PAGE;
    else if (BSD_KEY(6, 1001)) length = width, number = UINT32_C(0x40000000) / LINUX_PAGE;
    else if (BSD_KEY(6, 1000)) length = 2u * width, number = LINUX_PAGE;
    else if (BSD_KEY(2, 1000)) length = 4u, number = 0;
    else return linux_error(LINUX_ENOENT);
#undef BSD_KEY
    if (fresh) return linux_error(LINUX_EPERM);
    if (text != NULL) {
        length = strlen(text) + 1u;
        if (length > sizeof(value)) return linux_error(LINUX_ENOMEM);
        memcpy(value, text, (size_t)length);
    } else if (number) linux_put_value(process, value, 0, number, length < 8u ? (unsigned)length : width);
    if (!old_size) return 0;
    if (!linux_guest_value(process, old_size, width, &room)) return linux_error(LINUX_EFAULT);
    if (count == 2u && id[0] == 1 && id[1] == 37 && room < length) length = room;
    if (old) {
        if (!linux_guest_write(process, old, value, (size_t)(room < length ? room : length))) return linux_error(LINUX_EFAULT);
        if (!linux_guest_store(process, old_size, width, room < length ? room : length)) return linux_error(LINUX_EFAULT);
        return room < length ? linux_error(LINUX_ENOMEM) : 0;
    }
    return linux_guest_store(process, old_size, width, length) ? 0 : linux_error(LINUX_EFAULT);
}

/* ---- files, memory and thread memory ------------------------------------ */

/* struct stat with 64-bit inodes (FreeBSD 12). */
static uint64_t freebsd_path_hash(const char *path)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (; *path; ++path) hash = (hash ^ (*path == '\\' ? '/' : (uint8_t)*path)) * UINT64_C(0x100000001b3);
    return hash;
}
static uint64_t freebsd_inode(const char *path) /* the dynamic linker tells files apart by it */
{
    return (freebsd_path_hash(path) & UINT32_MAX) + 2u;
}
static uint64_t bsd_file_inode(const xxemul_linux_process *process, const char *path);
static unsigned bsd_link_count(const xxemul_linux_process *process, uint64_t inode);
static uint64_t netbsd_stat(xxemul_linux_process *process, uint64_t address, uint64_t size, unsigned mode, uint64_t inode);
static uint64_t openbsd_stat(xxemul_linux_process *process, uint64_t address, uint64_t size, unsigned mode, uint64_t inode);
static uint64_t freebsd_stat(xxemul_linux_process *process, uint64_t address, uint64_t size, unsigned mode, uint64_t inode)
{
    uint8_t data[224];
    int i386 = !process->is_64 && process->emulator->arch == XXEMUL_ARCH_X86;
    unsigned at = i386 ? 96u : 112u;
    if (process->netbsd) return netbsd_stat(process, address, size, mode, inode);
    if (process->openbsd) return openbsd_stat(process, address, size, mode, inode);
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, 1, 8);
    linux_put_value(process, data, 8, inode, 8);
    linux_put_value(process, data, 16, bsd_link_count(process, inode), 8);
    linux_put_value(process, data, 24, mode, 2);
    linux_put_value(process, data, at, size, 8);
    linux_put_value(process, data, at + 8u, (size + 511u) / 512u, 8);
    linux_put_value(process, data, at + 16u, 4096, 4);
    return linux_guest_write(process, address, data, i386 ? 208u : 224u) ? 0 : linux_error(LINUX_EFAULT);
}

static unsigned bsd_get_mode(const xxemul_linux_process *process, const char *path);
static uint64_t bsd_set_mode(xxemul_linux_process *process, const char *path, uint64_t mode);
static void bsd_forget_mode(xxemul_linux_process *process, const char *path);
static void bsd_move_modes(xxemul_linux_process *process, const char *from, const char *to);

static uint64_t freebsd_fstat(xxemul_linux_process *process, int fd, uint64_t address)
{
    linux_file *file = linux_fd(process, fd);
    if (linux_stdio(process, fd) >= 0) return freebsd_stat(process, address, 0, 0020620u, 1u); /* a terminal */
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (BSD_LOCAL_FILE(file)) return freebsd_stat(process, address, 0, file->kind >= BSD_PTY_MASTER ? 0020620u : 0140666u, 8u + process->fd_table[fd]);
    if (BSD_GUEST(process) && (file->host_path[0] || file->detached_mode)) {
        const unsigned mode = file->detached_mode ? file->detached_mode & 07777u : bsd_get_mode(process, file->host_path);
        const unsigned denied = !file->detached_mode && !file->image_backed && linux_read_only(process, file->host_path) ? 0222u : 0u;
        return freebsd_stat(process, address, file->size, (mode & ~denied) | (file->directory ? 0040000u : 0100000u), bsd_file_inode(process, file->host_path));
    }
    return freebsd_stat(process, address, file->size, file->comm_port >= 0 ? 0020620u : file->net_sock >= 0 ? 0140666u : file->kind || file->pipe ? 0010600u : file->directory ? 0040755u : file->discard ? 0020666u : 0100755u, freebsd_inode(file->host_path));
}

#include "xxemul_freebsd_files.inc"

static uint64_t freebsd_mmap(xxemul_linux_process *process, const uint64_t *args, uint64_t offset)
{
    uint64_t kind = args[3] & 0xffffffu, align = (args[3] >> 24) & 0xffu, flags;
    int anonymous = (kind & 0x3400u) != 0; /* STACK, ANON, GUARD */
    /* Protection may name a maximum in its upper half. Of the flags SHARED,
     * PRIVATE, FIXED, STACK, NOSYNC, ANON, GUARD, EXCL, NOCORE, PREFAULT, 32BIT. */
    if ((args[2] & ~UINT64_C(0x70007)) || (kind & ~UINT64_C(0xe7c13)) || (kind & 3u) == 3u || (!(kind & 3u) && !anonymous)) return linux_error(LINUX_EINVAL);
    if ((offset & 4095u) || (offset & (UINT64_C(1) << 63))) return linux_error(LINUX_EINVAL);
    if (anonymous && ((int32_t)args[4] != -1 || offset)) return linux_error(LINUX_EINVAL);
    flags = (kind & 0x10u) | ((kind & 3u) ? (kind & 3u) : 2u);
    if (anonymous) {
        flags |= 0x20u;
        if ((kind & 0x10u) && args[1] && !(args[0] & (LINUX_PAGE - 1u))) {
            /* Go reserves a range and then maps parts of it: use the range that is there. */
            uint64_t low, high, size = linux_align_up(args[1], LINUX_PAGE);
            uint8_t *data;
            int writable;
            linux_map *map = linux_find_map(process, args[0]);
            if (map != NULL && !map->shared && size >= args[1] &&
                xxemul_linux_fast_range(process, args[0], &low, &high, &data, &writable) && size <= high - args[0]) {
                memset(data + (size_t)(args[0] - low), 0, (size_t)size);
                return args[0];
            }
        }
    }
    if (!anonymous && (kind & 0x10u) && (kind & 2u) && args[1] <= LINUX_MAX_FILE && !(args[0] & (LINUX_PAGE - 1u))) {
        /* The dynamic linker reserves a range for a library and maps the parts of the file over it. */
        uint64_t low, high, size = linux_align_up(args[1], LINUX_PAGE);
        uint8_t *data;
        int writable;
        const linux_file *file = linux_fd(process, (int)(int32_t)args[4]);
        const linux_map *map = linux_find_map(process, args[0]);
        if (file != NULL && file->open && map != NULL && !map->shared && size && xxemul_linux_fast_range(process, args[0], &low, &high, &data, &writable) &&
            size <= high - args[0]) {
            size_t available = offset < file->size ? file->size - (size_t)offset : 0u;
            if (available > size) available = (size_t)size;
            data += (size_t)(args[0] - low);
            if (available) memcpy(data, file->data + offset, available);
            memset(data + available, 0, (size_t)size - available);
            return args[0];
        }
    }
    if (!(kind & 0x10u) && align) {
        uint64_t unit = align == 1u ? UINT64_C(0x200000) : align >= 12u && align < 40u ? UINT64_C(1) << align : 0u;
        if (!unit) return linux_error(LINUX_EINVAL);
        process->next_map = linux_align_up(process->next_map, unit);
        if (args[0] & (unit - 1u)) return linux_mmap(process, 0, args[1], flags, (int)(int32_t)args[4], offset);
    }
    return linux_mmap(process, args[0], args[1], flags, (int)(int32_t)args[4], offset);
}

static uint64_t freebsd_sysarch(xxemul_linux_process *process, uint64_t operation, uint64_t parameter)
{
    xxemul *e = process->emulator;
    uint64_t value, *base;
    unsigned width = process->is_64 ? 8u : 4u;
    if (e->arch == XXEMUL_ARCH_ARM) {
        if (process->is_64) return linux_error(LINUX_EINVAL);
        if (operation == 0 || operation == 1) return 0; /* SYNC_ICACHE, DRAIN_WRITEBUF */
        if (operation == 2) { e->arm_thread_pointer = parameter; e->arm_thread_pointer_valid = 1u; return 0; }
        if (operation == 3) return e->arm_thread_pointer_valid ? e->arm_thread_pointer : 0;
        return linux_error(LINUX_EINVAL);
    }
    if (operation == 1u && !process->is_64) { /* I386_SET_LDT: first entry (or -1 for a free one), descriptors, their number */
        uint64_t start, table, count, low, high, i;
        if (!linux_guest_value(process, parameter, 4u, &start) || !linux_guest_value(process, parameter + 4u, 4u, &table) ||
            !linux_guest_value(process, parameter + 8u, 4u, &count)) return linux_error(LINUX_EFAULT);
        if (start == UINT32_MAX) {
            if (count != 1u) return linux_error(LINUX_EINVAL);
            for (start = 17u; start < BSD_LDT_ENTRIES && process->ldt_used[start]; ++start) {}
        }
        if (start >= BSD_LDT_ENTRIES || count > BSD_LDT_ENTRIES - start) return linux_error(LINUX_EINVAL);
        for (i = 0; i < count; ++i) {
            if (!table) { process->ldt_used[start + i] = 0; continue; }
            if (!linux_guest_value(process, table + i * 8u, 4u, &low) || !linux_guest_value(process, table + i * 8u + 4u, 4u, &high)) return linux_error(LINUX_EFAULT);
            process->ldt_base[start + i] = (uint32_t)(low >> 16 | (high & 0xffu) << 16 | (high & UINT32_C(0xff000000)));
            process->ldt_used[start + i] = 1;
        }
        return start;
    }
    if (operation >= 128u && operation <= 131u && process->is_64) operation -= 121u; /* the amd64 numbers of the same four */
    else if (operation < 7u || operation > 10u) return linux_error(LINUX_EINVAL);
    else width = 4u;
    base = operation <= 8u ? &process->fs_base : &process->gs_base;
    if (operation & 1u) return linux_guest_store(process, parameter, width, *base) ? 0 : linux_error(LINUX_EFAULT);
    if (!linux_guest_value(process, parameter, width, &value)) return linux_error(LINUX_EFAULT);
    if (process->is_64 && value >= UINT64_C(0x800000000000)) return linux_error(LINUX_EINVAL);
    *base = value;
    /* The kernel also loads the selector that stands for the new base. */
    if (!process->is_64) e->x86.segment[operation <= 8u ? XXEMUL_X86_FS : XXEMUL_X86_GS] = operation <= 8u ? 0x13u : 0x1bu;
    return 0;
}

/* The number of arguments of the calls below, or -1 when there is no such call. */
static int freebsd_extra_count(const xxemul_linux_process *process, uint32_t number)
{
    int wide = process->is_64, arm32 = !wide && process->emulator->arch == XXEMUL_ARCH_ARM;
    switch (number) {
        case 24: case 25: case 39: case 43: case 47: case 89: case 253: case 331: case 362: return 0;
        case 2: case 42: case 66: case 81: case 147: return 0;
        case 23: case 181: case 182: case 183: case 207: case 251: case 310: case 341: case 343: return 1;
        case 49: case 79: case 80: case 82: case 86: case 100: case 126: case 127: case 131: case 346: case 429: case 595: case 596: return 2;
        case 59: case 83: case 96: case 209: case 311: case 312: case 345: case 360: case 361: case 456: return 3;
        case 7: case 545: return 4;
        case 93: return 5;
        case 522: return 6;
        case 479: return wide ? 2 : arm32 ? 4 : 3;
        case 532: return wide ? 6 : arm32 ? 8 : 7;
        case 544: return wide ? 4 : arm32 ? 6 : 5;
        case 10: case 12: case 13: case 95: case 124: case 137: return number == 124 ? 2 : 1;
        case 9: case 57: case 15: case 117: case 128: case 136: case 542: case 546: case 555: case 556: return 2;
        case 191: case 192: case 206: case 138: case 513: return 2;
        case 16: case 123: case 496: case 502: case 503: case 557: return 3;
        case 490: case 501: case 547: case 554: return 4;
        case 491: case 495: return 5;
        case 347: case 348: case 349: case 350: case 351: case 352: case 353: case 354: case 355: case 356: case 357: case 358:
        case 371: case 372: case 373: case 412: case 413: case 414: case 437: case 438: case 439: return 0;
        case 569: return 6;
        case 41: case 60: case 431: case 432: case 442: case 443: case 504: case 509: return 1;
        case 33: case 376: case 37: case 53: case 90: case 116: case 165: case 194: case 195: case 203: case 204: case 232: case 234: case 240: case 433:
        case 455: case 464: case 551: return 2;
        case 58: case 65: case 75: case 120: case 250: case 340: case 466: case 563: case 575: return 3;
        case 326: return 2;
        case 135: case 244: case 489: case 499: case 500: case 552: return 4;
        case 454: return 5;
        case 475: case 476: return wide ? 4 : arm32 ? 6 : 5;
        case 480: return wide ? 2 : arm32 ? 4 : 3;
        case 487: return wide ? 5 : arm32 ? 6 : 6;
        case 202: case 363: case 560: case 570: return 6;
        default: return -1;
    }
}

/* fcntl with FreeBSD's numbers. */
static uint64_t freebsd_fcntl(xxemul_linux_process *process, int fd, uint64_t command, uint64_t argument)
{
    const int standard = linux_stdio(process, fd);
    int i;
    if (fd < 0 || fd >= LINUX_MAX_FDS || process->fd_table[fd] < 0) return linux_error(LINUX_EBADF);
    switch (command) {
        case 0: case 17: /* DUPFD, DUPFD_CLOEXEC: the lowest free number from the argument on */
            if (argument >= LINUX_MAX_FDS) return linux_error(LINUX_EINVAL);
            for (i = (int)argument; i < LINUX_MAX_FDS; ++i)
                if (process->fd_table[i] < 0) {
                    const uint64_t copy = linux_dup(process, fd, i, 2, 0);
                    if (copy == (uint64_t)i) process->fd_cloexec[i] = command == 17;
                    return copy;
                }
            return linux_error(LINUX_EMFILE);
        case 10: case 18: { /* DUP2FD, DUP2FD_CLOEXEC */
            const uint64_t copy = linux_dup(process, fd, (int)(int32_t)argument, 2, 0);
            if (command == 18 && copy < LINUX_MAX_FDS) process->fd_cloexec[copy] = 1;
            return copy;
        }
        case 1: return process->fd_cloexec[fd];
        case 2: process->fd_cloexec[fd] = argument & 1u; return 0;
        case 3: {
            const uint64_t flags = standard >= 0 ? 2u : linux_fcntl(process, fd, command, argument);
            const linux_file *file = linux_fd(process, fd);
            return file == NULL || flags >= (uint64_t)-(int64_t)4095 ? flags : (flags & ~UINT64_C(3)) | (file->status ^ 2u);
        }
        case 4: {
            linux_file *file = linux_fd(process, fd);
            if (file != NULL) file->status = (file->status & 3u) | (unsigned)(argument & 12u);
            return linux_fcntl(process, fd, command, argument);
        }
        case 7: case 8: case 9: return 0; /* locks: nobody else is there */
        case 11: return linux_guest_store(process, argument + 20u, 2u, 2u) ? 0 : linux_error(LINUX_EFAULT); /* GETLK: F_UNLCK */
        case 12: case 13: case 15: case 16: return 0;
        default: return linux_fcntl(process, fd, command, argument);
    }
}

static uint64_t netbsd_wait_files(xxemul_linux_process *process, uint64_t deadline);
static int netbsd_wait_again(xxemul_linux_process *process, uint64_t *deadline);

/* read and readv: a pipe with nothing in it makes the thread wait, as long as someone can write to it. */
static uint64_t bsd_pipe(xxemul_linux_process *process, uint64_t flags, uint64_t *writer);
static uint64_t bsd_wait_change(xxemul_linux_process *process);
static uint64_t bsd_read(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count, int vector)
{
    const linux_file *file = linux_fd(process, fd);
    uint64_t forever;
    (void)netbsd_wait_again(process, &forever);
    if (file != NULL && file->pipe > 1) {
        uint64_t data;
        if (file->pipe != BSD_PIPE_READ && !(file->pipe == TUX_FIFO && (file->status & 3u) != 3u)) return linux_error(LINUX_EBADF);
        if (count && !(file->status & 4u) && !bsd_pipe_ready(process, file, 0, &data)) return bsd_wait_change(process);
    }
    if (file != NULL && file->open && file->pipe == 1 && count && file->offset >= file->size && file->refs > 1 && !(file->status & 4u))
        return netbsd_wait_files(process, BSD_FOREVER);
    forever = vector ? linux_readv(process, fd, address, count) : linux_read(process, fd, address, count);
    if (process->tux && file && (file->pipe == BSD_PIPE_READ || file->pipe == TUX_FIFO) && file->offset == file->size)
        tux_epoll_reset(process, file, 1u);
    return process->family ? bsd_socket_wait(process, fd, 0, forever) : forever;
}

/* O_CLOEXEC of open and pipe2. */
static int bsd_cloexec(const xxemul_linux_process *process, uint64_t flags)
{
    return (flags & (process->tux ? 0x80000u : process->openbsd ? 0x10000u : process->netbsd ? 0x400000u : 0x100000u)) != 0;
}

static uint64_t netbsd_poll(xxemul_linux_process *process, uint64_t list, uint64_t count, uint64_t deadline);
static uint64_t netbsd_select(xxemul_linux_process *process, const uint64_t *args, uint64_t deadline);
static uint64_t netbsd_deadline(xxemul_linux_process *process, uint64_t address, int clock, int absolute, uint64_t *deadline);
static int netbsd_get_timeval(xxemul_linux_process *process, uint64_t address, uint64_t *nanoseconds);
static int netbsd_wait_mask(xxemul_linux_process *process, uint64_t mask);
static uint64_t netbsd_wait_done(xxemul_linux_process *process, uint64_t result);
static uint64_t netbsd_timer(xxemul_linux_process *process, uint64_t which, uint64_t fresh, uint64_t old);
static uint64_t netbsd_truncate(xxemul_linux_process *process, int fd, uint64_t size);

/* sigwait, sigtimedwait and sigwaitinfo: the number of a signal of the set. */
static uint64_t freebsd_sigwait(xxemul_linux_process *process, uint64_t set, uint64_t info_at, uint64_t deadline)
{
    freebsd_thread *self = freebsd_self(process);
    uint64_t found;
    unsigned sig;
    (void)netbsd_wait_again(process, &deadline);
    set = (set & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16)) << 1;
    found = (self->pending | process->bsd_pending) & set;
    if (found) {
        uint8_t info[80] = {0};
        for (sig = 1; !(found >> sig & 1u); ++sig) {}
        if (self->pending >> sig & 1u) self->pending &= ~(UINT64_C(1) << sig);
        else process->bsd_pending &= ~(UINT64_C(1) << sig);
        linux_put_value(process, info, 0, sig, 4);
        linux_put_value(process, info, 8, 0x10001u, 4); /* SI_USER */
        if (info_at && !linux_guest_write(process, info_at, info, process->is_64 ? 80u : 64u)) return linux_error(LINUX_EFAULT);
        return sig;
    }
    if (deadline <= freebsd_now(process)) return linux_error(BSD_EAGAIN);
    self->sigwait = set;
    self->final_deadline = deadline;
    return freebsd_wait(process, BSD_SLEEP_CHANNEL, deadline, BSD_EAGAIN, 1);
}

static uint64_t freebsd_extra(xxemul_linux_process *process, uint32_t number, const uint64_t *args)
{
    freebsd_thread *self = freebsd_self(process), *thread;
    unsigned width = process->is_64 ? 8u : 4u;
    int arm32 = !process->is_64 && process->emulator->arch == XXEMUL_ARCH_ARM;
    uint64_t value, size, i;
    char path[1024];
    int fd = (int)(int32_t)args[0], got;
    linux_file *file;
    if (freebsd_path_call(process, number, args, &value)) return value;
    switch (number) {
        case 135: return bsd_local_pair(process, args);
        case 504: /* posix_openpt */
            if ((args[0] & 3u) != 2u || (args[0] & ~UINT64_C(0x108006))) return linux_error(LINUX_EINVAL);
            return bsd_pty_open(process, "/dev/ptmx", (args[0] & 4u) != 0, bsd_cloexec(process, args[0]));
        case 24: case 25: case 43: case 47: return 1000; /* uid, euid, egid, gid */
        case 39: return process->parent;
        case 2: return bsd_fork(process, 0);
        case 66: return bsd_fork(process, 1);
        case 251: return freebsd_rfork(process, args[0]);
        case 7: return bsd_wait4(process, args);
        case 532: return freebsd_wait6(process, args);
        case 544:                                        /* procctl: the 64-bit id takes two places */
            if (process->is_64) return freebsd_procctl(process, args[0], args[1], args[2], args[3]);
            i = process->emulator->arch == XXEMUL_ARCH_ARM ? 2u : 1u;
            return freebsd_procctl(process, args[0], args[i], args[i + 2u], args[i + 3u]);
        case 59: return netbsd_execve(process, args[0], args[1], args[2]);
        case 42:                                         /* the pipe of FreeBSD 10: the second descriptor comes in EDX or R1 */
            value = bsd_pipe(process, 0, &size);
            if (value > UINT32_MAX) return value;
            linux_result(process, value); /* it clears R1 */
            process->signal_return = 1;
            if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[1] = size;
            else process->emulator->x86.gpr[XXEMUL_X86_RDX] = size;
            return value;
        case 81: return process->group;
        case 82: return bsd_setpgid(process, args[0], args[1]);
        case 147: return bsd_setsid(process);
        case 207: case 310: return bsd_group_of(process, args[0], number == 310);
        case 456: return bsd_kill(process, args[0], args[1]); /* sigqueue: without the value */
        case 96: case 100: case 131: return 0;           /* priorities, flock */
        case 49: return args[1] < 5u ? linux_error(34) : linux_guest_write(process, args[0], "user", 5u) ? 0 : linux_error(LINUX_EFAULT); /* getlogin */
        case 23: case 181: case 182: case 183: case 126: case 127: case 311: case 312: { /* set*id: to what it is */
            const unsigned count = number == 126 || number == 127 ? 2u : number >= 311 ? 3u : 1u;
            for (i = 0; i < count; ++i)
                if ((uint32_t)args[i] != 1000u && (count == 1u || (uint32_t)args[i] != UINT32_MAX)) return linux_error(LINUX_EPERM);
            return 0;
        }
        case 360: case 361:                              /* getresuid, getresgid */
            for (i = 0; i < 3u; ++i)
                if (args[i] && !linux_guest_store(process, args[i], 4u, 1000u)) return linux_error(LINUX_EFAULT);
            return 0;
        case 79: case 595: return !args[0] || linux_guest_store(process, args[1], 4u, 1000u) ? 1 : linux_error(LINUX_EFAULT); /* getgroups */
        case 80: case 596: return linux_error(LINUX_EPERM);
        case 83: return netbsd_timer(process, args[0], args[1], args[2]);
        case 86: return netbsd_timer(process, args[0], 0, args[1]);
        case 209:                                        /* poll: milliseconds, or a negative number for ever */
            size = (int32_t)args[2] < 0 ? BSD_FOREVER : freebsd_after(freebsd_now(process), (uint64_t)(uint32_t)args[2] * 1000000u);
            return netbsd_poll(process, args[0], args[1], size);
        case 93:                                         /* select */
            size = BSD_FOREVER;
            if (args[4]) {
                got = netbsd_get_timeval(process, args[4], &value);
                if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
                size = freebsd_after(freebsd_now(process), value);
            }
            return netbsd_select(process, args, size);
        case 545: case 522:                              /* ppoll, pselect */
            value = netbsd_deadline(process, args[number == 545 ? 2 : 4], 0, 0, &size);
            if (value) return value;
            i = args[number == 545 ? 3 : 5];
            if (i) {
                if (!linux_guest_value(process, i, 8u, &value)) return linux_error(LINUX_EFAULT);
                if (netbsd_wait_mask(process, value & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16))) return linux_error(BSD_EINTR);
            }
            return netbsd_wait_done(process, number == 545 ? netbsd_poll(process, args[0], args[1], size) : netbsd_select(process, args, size));
        case 341:                                        /* sigsuspend: with this mask until a handler has run */
            if (!linux_guest_value(process, args[0], 8u, &value)) return linux_error(LINUX_EFAULT);
            if (netbsd_wait_mask(process, value & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16))) return linux_error(BSD_EINTR);
            return freebsd_wait(process, BSD_SLEEP_CHANNEL, BSD_FOREVER, BSD_EINTR, 0);
        case 343:                                        /* sigpending */
            return linux_guest_store(process, args[0], 8u, (self->pending | process->bsd_pending) >> 1) && linux_guest_store(process, args[0] + 8u, 8u, 0) ? 0 : linux_error(LINUX_EFAULT);
        case 345: case 346: case 429:                    /* sigtimedwait, sigwaitinfo, sigwait */
            if (!linux_guest_value(process, args[0], 8u, &value)) return linux_error(LINUX_EFAULT);
            size = BSD_FOREVER;
            if (number == 345) {
                const uint64_t error = netbsd_deadline(process, args[2], 0, 0, &size);
                if (error) return error;
            }
            value = freebsd_sigwait(process, value, number == 429 ? 0 : args[1], size);
            self->plain_error = number == 429; /* a signal that ends the wait */
            if (number != 429 || !value || self->state == BSD_THREAD_WAITING) return value;
            if (value > UINT32_MAX) return freebsd_errno((unsigned)(0u - value)); /* the error is the result */
            return linux_guest_store(process, args[1], 4u, value) ? 0 : freebsd_errno(LINUX_EFAULT);
        case 479:                                        /* truncate */
            size = process->is_64 ? args[1] : arm32 ? args[2] | args[3] << 32 : args[1] | args[2] << 32;
            value = freebsd_open(process, (uint32_t)-100, args[0], 1, 0);
            if (value >= LINUX_MAX_FDS) return value;
            i = netbsd_truncate(process, (int)value, size);
            (void)linux_close(process, (int)value);
            return i;
        case 60: /* umask */
            value = process->bsd_umask ^ 022u;
            process->bsd_umask = ((unsigned)args[0] & 0777u) ^ 022u;
            return value;
        case 89: return LINUX_MAX_FDS;                   /* getdtablesize */
        case 253: return 0;                              /* issetugid */
        case 65: case 75: case 203: case 204: case 250: return 0; /* msync, madvise, mlock, munlock, minherit */
        case 464: case 466: return 0;                    /* thr_set_name, rtprio_thread */
        case 331: process->thread_yield = 1; return 0;   /* sched_yield */
        case 41: return linux_dup(process, fd, -1, 0, 0);
        case 90: return linux_dup(process, fd, (int)(int32_t)args[1], 2, 0);
        case 509: case 575:                              /* closefrom, close_range */
            value = number == 509 ? LINUX_MAX_FDS - 1u : (uint32_t)args[1];
            for (i = (uint32_t)args[0]; i <= value && i < LINUX_MAX_FDS; ++i) {
                if (number == 575 && (args[2] & 4u)) process->fd_cloexec[i] = 1; /* only for exec */
                else (void)linux_close(process, (int)i);
            }
            return 0;
        case 58: case 500: {                             /* readlink, readlinkat */
            const uint64_t *a = args + (number == 500);
            if (!linux_guest_string(process, a[0], path, sizeof(path))) return linux_error(LINUX_EFAULT);
            if (strcmp(path, "/proc/curproc/file") != 0) return linux_error(LINUX_EINVAL);
            size = strlen(process->self_path);
            if (a[2] < size) size = a[2];
            return linux_guest_write(process, a[1], process->self_path, (size_t)size) ? size : linux_error(LINUX_EFAULT);
        }
        case 326:                                        /* __getcwd: the working folder is the root of the guest */
            if (process->family) {
                char folder[1100];
                size = bsd_folder(process, folder) + 1u;
                if (args[1] < size) return linux_error(args[1] ? 34 : LINUX_EINVAL);
                return linux_guest_write(process, args[0], folder, (size_t)size) ? 0 : linux_error(LINUX_EFAULT);
            }
            size = process->cwd[0] == '/' && strncmp(process->cwd, "//w", 3) ? strlen(process->cwd) + 1u : 2u;
            if (args[1] < size) return linux_error(args[1] ? 34 : LINUX_EINVAL); /* ERANGE */
            return linux_guest_write(process, args[0], size > 2u ? process->cwd : "/", (size_t)size) ? 0 : linux_error(LINUX_EFAULT);
        case 499:
            value = bsd_open_terminal(process, args[1]);
            if (value) return value - 1u;
            return freebsd_open(process, args[0], args[1], args[2], args[3]);
        case 347: case 348: case 349: case 350: case 351: case 352: case 353: case 354: /* access lists */
        case 355: case 356: case 357: case 358: case 371: case 372: case 373: case 412: case 413: case 414: case 437: case 438: case 439: /* extended attributes */
            return linux_error(95);                      /* EOPNOTSUPP */
        case 554: return freebsd_getdirentries(process, fd, args[1], args[2], args[3]);
        case 556: return freebsd_statfs(process, args[1]);
        case 557: return !args[0] ? 1 : args[1] < 2344u ? 0 : freebsd_statfs(process, args[0]) ? linux_error(LINUX_EFAULT) : 1; /* getfsstat */
        case 192: return linux_stdio(process, fd) >= 0 || linux_fd(process, fd) != NULL ? freebsd_path_limit(args[1]) : linux_error(LINUX_EBADF);
        case 124: /* fchmod */
            file = linux_fd(process, fd);
            if (!file) return linux_error(LINUX_EBADF);
            if (!file->detached_mode) return bsd_set_mode(process, file->host_path, args[1]);
            file->detached_mode = 010000u | ((unsigned)args[1] & 07777u);
            return 0;
        case 95: case 123: case 206: case 546:           /* fsync, fchown, futimens */
            return linux_stdio(process, fd) >= 0 || linux_fd(process, fd) != NULL ? 0 : linux_error(LINUX_EBADF);
        case 117: {                                      /* getrusage: nothing is counted */
            uint8_t none[144] = {0};
            return linux_guest_write(process, args[1], none, bsd_usage_size(process)) ? 0 : linux_error(LINUX_EFAULT);
        }
        case 542:                                        /* pipe2: one buffer, two descriptors */
            if (process->family) {
                value = bsd_pipe(process, args[1], &size);
                if (value > UINT32_MAX) return value;
                return linux_guest_store(process, args[0], 4u, value) && linux_guest_store(process, args[0] + 4u, 4u, size) ? 0 : linux_error(LINUX_EFAULT);
            }
            value = linux_open(process, "", 0, 1);
            file = linux_fd(process, (int)value);
            if (file == NULL) return value;
            file->pipe = 1;
            file->status = (unsigned)(args[1] & 12u);
            size = linux_dup(process, (int)value, -1, 0, 0);
            if (size > UINT32_MAX) { (void)linux_close(process, (int)value); return size; }
            process->fd_cloexec[value] = process->fd_cloexec[size] = (uint8_t)bsd_cloexec(process, args[1]);
            return linux_guest_store(process, args[0], 4u, value) && linux_guest_store(process, args[0] + 4u, 4u, size) ? 0 : linux_error(LINUX_EFAULT);
        case 569: return linux_error(LINUX_EINVAL);      /* copy_file_range: programs then read and write */
        case 551: return freebsd_fstat(process, fd, args[1]);
        case 120: return bsd_read(process, fd, args[1], args[2], 1);
        case 475: case 476:                              /* pread, pwrite */
            value = process->is_64 ? args[3] : arm32 ? args[4] | args[5] << 32 : args[3] | args[4] << 32;
            return number == 475 ? linux_pread(process, fd, args[1], args[2], value) : linux_file_write(process, fd, args[1], args[2], value, 0);
        case 480:                                        /* ftruncate */
            value = process->is_64 ? args[1] : arm32 ? args[2] | args[3] << 32 : args[1] | args[2] << 32;
            file = linux_fd(process, fd);
            if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
            if (!file->writable || file->pipe) return linux_error(LINUX_EINVAL);
            if (value > LINUX_MAX_FILE) return linux_error(LINUX_EFBIG);
            if (!linux_file_reserve(file, (size_t)value)) return linux_error(LINUX_ENOMEM);
            file->size = (size_t)value;
            bsd_same_file(process, file, file->size, 0);
            file->dirty = file->host_path[0] != '\0';
            linux_file_changed(process, file);
            return 0;
        case 165: return freebsd_sysarch(process, args[0], args[1]);
        case 194:                                        /* getrlimit */
            value = args[0] == 8 ? LINUX_MAX_FDS : args[0] == 3 ? 1024u * 1024u : (uint64_t)INT64_MAX;
            if (args[0] > 14) return linux_error(LINUX_EINVAL);
            return linux_guest_store(process, args[1], 8u, value) && linux_guest_store(process, args[1] + 8u, 8u, value) ? 0 : linux_error(LINUX_EFAULT);
        case 195: return args[0] > 14 ? linux_error(LINUX_EINVAL) : 0;
        case 116:                                        /* gettimeofday */
            if (args[0] && !freebsd_put_time(process, args[0], freebsd_epoch(process) * 1000000000u + freebsd_now(process), 1000u)) return linux_error(LINUX_EFAULT);
            return 0;
        case 232: case 234:                              /* clock_gettime, clock_getres */
            got = freebsd_clock((uint32_t)args[0]);
            if (got < 0) return linux_error(LINUX_EINVAL);
            value = number == 234 ? 1000u : freebsd_now(process) + (got ? freebsd_epoch(process) * 1000000000u : 0u);
            return freebsd_put_time(process, args[1], value, 1u) ? 0 : linux_error(LINUX_EFAULT);
        case 240: case 244:                              /* nanosleep, clock_nanosleep */
            got = freebsd_get_time(process, args[number == 244 ? 2 : 0], &value);
            if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
            if (number == 244 && (args[1] & 1u)) {
                uint64_t start = freebsd_clock((uint32_t)args[0]) == 1 ? freebsd_epoch(process) * 1000000000u : 0u;
                value = value > start ? value - start : 0u;
            } else value = freebsd_after(freebsd_now(process), value);
            (void)freebsd_wait(process, BSD_SLEEP_CHANNEL, value, 0, 0);
            self->remain_at = number == 240 ? args[1] : args[1] & 1u ? 0u : args[3];
            return 0;
        case 53: {                                       /* sigaltstack: pointer, size, flags */
            const xxemul *e = process->emulator;
            const uint64_t sp = e->arch == XXEMUL_ARCH_ARM ? e->arm.sp : process->is_64 ? e->x86.gpr[XXEMUL_X86_RSP] : (uint32_t)e->x86.gpr[XXEMUL_X86_RSP];
            const int used = self->alt_size && sp > self->alt_stack && sp - self->alt_stack <= self->alt_size;
            if (args[1] && (!linux_guest_store(process, args[1], width, self->alt_stack) || !linux_guest_store(process, args[1] + width, width, self->alt_size) ||
                            !linux_guest_store(process, args[1] + 2u * width, 4u, used ? 1u : self->alt_size ? 0u : 4u))) return linux_error(LINUX_EFAULT);
            if (args[0]) {
                uint64_t base, flags;
                if (!linux_guest_value(process, args[0], width, &base) || !linux_guest_value(process, args[0] + width, width, &size) ||
                    !linux_guest_value(process, args[0] + 2u * width, 4u, &flags)) return linux_error(LINUX_EFAULT);
                if (used) return linux_error(LINUX_EPERM); /* not while a handler runs on it */
                if (process->openbsd && !(flags & 4u) && size < 12288u) return linux_error(LINUX_ENOMEM); /* MINSIGSTKSZ */
                self->alt_stack = flags & 4u ? 0 : base;
                self->alt_size = flags & 4u ? 0 : size;
            }
            return 0;
        }
        case 340:                                        /* sigprocmask(how, set, old); signals above 63 are not modelled */
            value = self->sigmask;
            if (args[1]) {
                if (!linux_guest_read(process, args[1], path, 16u)) return linux_error(LINUX_EFAULT);
                size = linux_load_value(process, (const uint8_t *)path, 8u) & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16); /* never KILL and STOP */
                if (args[0] == 1) self->sigmask |= size;
                else if (args[0] == 2) self->sigmask &= ~size;
                else if (args[0] == 3) self->sigmask = size;
                else return linux_error(LINUX_EINVAL);
            }
            if (args[2] && (!linux_guest_store(process, args[2], 8u, value) || !linux_guest_store(process, args[2] + 8u, 8u, 0))) return linux_error(LINUX_EFAULT);
            return 0;
        case 37: return bsd_kill(process, args[0], args[1]);
        case 431:                                        /* thr_exit: tells who joins it */
            if (args[0] && linux_guest_store(process, args[0], width, 1u)) (void)freebsd_wake(process, args[0], BSD_MAX_THREADS);
            memset(self, 0, sizeof(*self));
            self->deadline = BSD_FOREVER;
            for (i = 0; i < BSD_MAX_THREADS; ++i)
                if (process->threads[i].state) return 0;
            process->exited = 1; /* the last one ends the program */
            process->exit_code = 0;
            process->emulator->halted = 1;
            return 0;
        case 432: return linux_guest_store(process, args[0], width, self->tid) ? 0 : linux_error(LINUX_EFAULT);
        case 433:                                        /* thr_kill(id, signal); -1 is every other thread */
            if ((int32_t)args[0] == -1) {
                for (i = 0; i < BSD_MAX_THREADS; ++i)
                    if (process->threads[i].state && &process->threads[i] != self) (void)freebsd_signal(process, &process->threads[i], args[1]);
                return 0;
            }
            thread = freebsd_find_thread(process, args[0]);
            return thread ? freebsd_signal(process, thread, args[1]) : linux_error(BSD_ESRCH);
        case 442:                                        /* thr_suspend: until thr_wake */
            value = BSD_FOREVER;
            if (args[0]) {
                got = freebsd_get_time(process, args[0], &value);
                if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
                value = freebsd_after(freebsd_now(process), value);
            }
            if (self->awake) { self->awake = 0; return 0; }
            return freebsd_wait(process, self->tid, value, BSD_ETIMEDOUT, 0);
        case 443:
            thread = freebsd_find_thread(process, args[0]);
            if (!thread) return linux_error(BSD_ESRCH);
            if (!freebsd_wake(process, thread->tid, 1u)) thread->awake = 1;
            return 0;
        case 455: return freebsd_thr_new(process, args[0], args[1]);
        case 454: return freebsd_umtx(process, args[0], args[1], args[2], args[3], args[4]);
        case 362: return freebsd_kqueue(process);
        case 363: case 560: return freebsd_kevent(process, args, number == 363);
        case 202: {                                      /* __sysctl */
            int32_t id[24];
            if (args[1] > 24u) return linux_error(LINUX_EINVAL);
            memset(id, 0, sizeof(id));
            for (i = 0; i < args[1]; ++i) {
                if (!linux_guest_value(process, args[0] + i * 4u, 4u, &value)) return linux_error(LINUX_EFAULT);
                id[i] = (int32_t)(uint32_t)value;
            }
            return freebsd_sysctl(process, id, args[1], args[2], args[3], args[4], args[5]);
        }
        case 570:                                        /* __sysctlbyname(name, its length, ...) */
            if (args[1] >= sizeof(path) || !linux_guest_read(process, args[0], path, (size_t)args[1])) return linux_error(LINUX_EFAULT);
            path[args[1]] = '\0';
            for (i = 0; i < sizeof(freebsd_sysctls) / sizeof(freebsd_sysctls[0]); ++i) {
                if (strcmp(path, freebsd_sysctls[i].name)) continue;
                for (value = 0; value < 4u && freebsd_sysctls[i].id[value];) ++value;
                return freebsd_sysctl(process, freebsd_sysctls[i].id, value, args[2], args[3], args[4], args[5]);
            }
            return linux_error(LINUX_ENOENT);
        case 487: {                                      /* cpuset_getaffinity: one processor */
            uint64_t set = args[process->is_64 ? 4 : 5];
            size = args[process->is_64 ? 3 : 4];
            if (size < 8u || size > 1024u) return linux_error(34); /* ERANGE */
            for (i = 0; i < size; ++i)
                if (!linux_guest_store(process, set + i, 1u, i == 0)) return linux_error(LINUX_EFAULT);
            return 0;
        }
        case 563:                                        /* getrandom */
            if (args[1] > 65536u) return linux_error(LINUX_EINVAL);
            for (i = 0; i < args[1]; ++i)
                if (!linux_guest_store(process, args[0] + i, 1u, freebsd_random(process) >> 56)) return linux_error(LINUX_EFAULT);
            return args[1];
        default: return linux_error(LINUX_ENOSYS);
    }
}
