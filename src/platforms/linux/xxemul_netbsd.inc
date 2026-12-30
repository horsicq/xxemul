/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* NetBSD programs for x86 and x86-64: the numbers and structures of NetBSD 10
 * and 11 over the code shared with FreeBSD (files, threads, time). Included by
 * xxemul_linux.c after xxemul_freebsd.inc.
 *
 * What differs: 64-bit time_t everywhere, padding words before 64-bit file
 * offsets, threads that start from a ucontext_t and wait by "parking", and
 * signal handlers that return through code of libc and setcontext(2).
 *
 * fork, posix_spawn and wait are in xxemul_bsd_processes.inc. */

#define NETBSD_VERSION 1101000000u
#define NETBSD_WAIT_CHANNEL(lid) ((uint64_t)(lid) | UINT64_C(1) << 40)
#define NETBSD_SEMAPHORE_CHANNEL(id) ((uint64_t)(id) | UINT64_C(1) << 42)

static unsigned netbsd_errno(unsigned number)
{
    switch (number) {
        case 75: return 84;  /* EOVERFLOW */
        case 84: return 85;  /* EILSEQ */
        case 125: return 87; /* ECANCELED */
        default: return freebsd_errno(number);
    }
}

/* struct stat of NetBSD 6 and later; without times, as for FreeBSD. */
static uint64_t netbsd_stat(xxemul_linux_process *process, uint64_t address, uint64_t size, unsigned mode, uint64_t inode)
{
    uint8_t data[152];
    const int wide = process->is_64;
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, 1, 8);
    linux_put_value(process, data, 8, mode, 4);
    linux_put_value(process, data, wide ? 16 : 12, inode, 8);
    linux_put_value(process, data, wide ? 24 : 20, bsd_link_count(process, inode), 4);
    linux_put_value(process, data, wide ? 28 : 24, 1000, 4);
    linux_put_value(process, data, wide ? 32 : 28, 1000, 4);
    linux_put_value(process, data, wide ? 112 : 88, size, 8);
    linux_put_value(process, data, wide ? 120 : 96, (size + 511u) / 512u, 8);
    linux_put_value(process, data, wide ? 128 : 104, 4096, 4);
    return linux_guest_write(process, address, data, wide ? 152u : 124u) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t netbsd_statvfs(xxemul_linux_process *process, uint64_t address)
{
    uint8_t data[3296];
    const unsigned width = process->is_64 ? 8u : 4u, counts = 4u * width;
    const unsigned names = process->is_64 ? 192u : 164u, tail = counts + 96u + 8u;
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, width, 4096, width);
    linux_put_value(process, data, 2u * width, 4096, width);
    linux_put_value(process, data, 3u * width, 4096, width);
    linux_put_value(process, data, counts, 1u << 20, 8);
    linux_put_value(process, data, counts + 8u, 1u << 19, 8);
    linux_put_value(process, data, counts + 16u, 1u << 19, 8);
    linux_put_value(process, data, counts + 32u, 1u << 20, 8);
    linux_put_value(process, data, counts + 40u, 1u << 19, 8);
    linux_put_value(process, data, counts + 48u, 1u << 19, 8);
    linux_put_value(process, data, tail - 8u, 1, 4);
    linux_put_value(process, data, tail, 1, width);
    linux_put_value(process, data, tail + width, 255, width);
    memcpy(data + names, "ffs", 3u);
    memcpy(data + names + 32u, "/", 1u);
    memcpy(data + names + 1056u, "/dev/wd0a", 9u);
    return linux_guest_write(process, address, data, names + 3104u) ? 0 : linux_error(LINUX_EFAULT);
}

static int netbsd_clock(uint64_t id) /* as freebsd_clock */
{
    return id == 0 ? 1 : id <= 3u || (uint32_t)id >= UINT32_C(0x20000000) ? 0 : -1;
}

/* The deadline of an absolute or relative struct timespec. Returns 0 or an error. */
static uint64_t netbsd_deadline(xxemul_linux_process *process, uint64_t address, int clock, int absolute, uint64_t *deadline)
{
    uint64_t value;
    int got;
    *deadline = BSD_FOREVER;
    if (!address) return 0;
    got = freebsd_get_time(process, address, &value);
    if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
    if (absolute) {
        const uint64_t start = clock == 1 ? freebsd_epoch(process) * 1000000000u : 0u;
        *deadline = value > start ? value - start : 0u;
    } else *deadline = freebsd_after(freebsd_now(process), value);
    return 0;
}

/* struct timeval: microseconds are an int. */
static int netbsd_get_timeval(xxemul_linux_process *process, uint64_t address, uint64_t *nanoseconds)
{
    uint64_t seconds, fraction;
    const unsigned width = freebsd_time_width(process);
    if (!linux_guest_value(process, address, width, &seconds) || !linux_guest_value(process, address + width, 4u, &fraction)) return 0;
    if (width == 4u) seconds = (uint64_t)(int64_t)(int32_t)(uint32_t)seconds;
    if ((int64_t)seconds < 0 || fraction >= 1000000u) return -1;
    *nanoseconds = seconds > UINT64_C(4000000000) ? UINT64_C(4000000000000000000) : seconds * 1000000000u + fraction * 1000u;
    return 1;
}

static int netbsd_put_timeval(xxemul_linux_process *process, uint64_t address, uint64_t nanoseconds)
{
    const unsigned width = freebsd_time_width(process);
    return linux_guest_store(process, address, width, nanoseconds / 1000000000u) &&
           linux_guest_store(process, address + width, process->is_64 ? 8u : 4u, nanoseconds % 1000000000u / 1000u);
}

/* ---- machine contexts and signals ----------------------------------------- */

#define NETBSD_UC_SIGMASK 1u
#define NETBSD_UC_CPU 4u
#define NETBSD_UC_FPU 8u
#define NETBSD_UC_TLSBASE UINT32_C(0x80000)
#define NETBSD_UC_SIZE64 784u
#define NETBSD_UC_SIZE32 776u

static const uint8_t netbsd_registers64[15] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_R8, XXEMUL_X86_R9, XXEMUL_X86_R10,
                                               XXEMUL_X86_R11, XXEMUL_X86_R12, XXEMUL_X86_R13, XXEMUL_X86_R14, XXEMUL_X86_R15, XXEMUL_X86_RBP, XXEMUL_X86_RBX,
                                               XXEMUL_X86_RAX};
static const uint8_t netbsd_registers32[8] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RBP, 255u, XXEMUL_X86_RBX, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_RAX}; /* from slot 4 on */

/* Where the calling thread goes on after this call. */
static uint64_t netbsd_resume(const xxemul_linux_process *process)
{
    const xxemul *e = process->emulator;
    return e->dos_context_transfer ? e->x86.ip : process->is_64 ? e->x86.gpr[XXEMUL_X86_RCX] : (uint32_t)(e->x86.ip + 2u);
}

static int netbsd_put_context(xxemul_linux_process *process, uint64_t address, uint64_t resume, uint64_t mask)
{
    const xxemul *e = process->emulator;
    const uint64_t *g = e->x86.gpr;
    const int wide = process->is_64;
    const unsigned at = wide ? 56u : 36u;
    uint8_t data[NETBSD_UC_SIZE64], fx[512];
    unsigned i;
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, NETBSD_UC_SIGMASK | NETBSD_UC_CPU | NETBSD_UC_FPU | NETBSD_UC_TLSBASE | (wide ? 0u : 0x20u), 4);
    linux_put_value(process, data, wide ? 8 : 4, freebsd_self(process)->context_link, wide ? 8 : 4);
    linux_put_value(process, data, wide ? 16 : 8, mask, 8);
    if (wide) {
        for (i = 0; i < 15u; ++i) linux_put_value(process, data, at + i * 8u, g[netbsd_registers64[i]], 8);
        linux_put_value(process, data, at + 21u * 8u, resume, 8);
        linux_put_value(process, data, at + 22u * 8u, e->x86.segment[XXEMUL_X86_CS], 8);
        linux_put_value(process, data, at + 23u * 8u, e->x86.flags, 8);
        linux_put_value(process, data, at + 24u * 8u, g[XXEMUL_X86_RSP], 8);
        linux_put_value(process, data, at + 25u * 8u, e->x86.segment[XXEMUL_X86_SS], 8);
        linux_put_value(process, data, at + 26u * 8u, process->fs_base, 8);
    } else {
        static const uint8_t segments[4] = {XXEMUL_X86_GS, XXEMUL_X86_FS, XXEMUL_X86_ES, XXEMUL_X86_DS};
        for (i = 0; i < 4u; ++i) linux_put_value(process, data, at + i * 4u, e->x86.segment[segments[i]], 4);
        for (i = 0; i < 8u; ++i)
            if (netbsd_registers32[i] != 255u) linux_put_value(process, data, at + 16u + i * 4u, g[netbsd_registers32[i]], 4);
        linux_put_value(process, data, at + 28u, g[XXEMUL_X86_RSP], 4);
        linux_put_value(process, data, at + 56u, resume, 4);
        linux_put_value(process, data, at + 60u, e->x86.segment[XXEMUL_X86_CS], 4);
        linux_put_value(process, data, at + 64u, e->x86.flags, 4);
        linux_put_value(process, data, at + 68u, g[XXEMUL_X86_RSP], 4);
        linux_put_value(process, data, at + 72u, e->x86.segment[XXEMUL_X86_SS], 4);
        linux_put_value(process, data, 756u, process->gs_base, 4);
    }
    memset(fx, 0, sizeof(fx));
    if (xxemul_get_x86_fxsave(e, fx) == XXEMUL_STATUS_OK) memcpy(data + (wide ? 272u : 112u), fx, sizeof(fx));
    return linux_guest_write(process, address, data, wide ? NETBSD_UC_SIZE64 : NETBSD_UC_SIZE32);
}

/* The registers of a ucontext_t. For the running thread x is the CPU's own state. */
static int netbsd_get_context(xxemul_linux_process *process, uint64_t address, xxemul_x86_state *x, uint64_t *thread_base, freebsd_thread *thread, uint32_t *flags, uint8_t fx[512])
{
    const int wide = process->is_64;
    const unsigned at = wide ? 56u : 36u;
    uint8_t data[NETBSD_UC_SIZE64];
    unsigned i;
    if (!linux_guest_read(process, address, data, wide ? NETBSD_UC_SIZE64 : NETBSD_UC_SIZE32)) return 0;
    *flags = (uint32_t)linux_load_value(process, data, 4);
    if ((*flags & NETBSD_UC_FPU) && !bsd_avx_restore_private(process, data + (wide ? 272u : 112u), x)) return 0;
    thread->context_link = linux_load_value(process, data + (wide ? 8 : 4), wide ? 8 : 4);
    if (*flags & NETBSD_UC_SIGMASK) thread->sigmask = linux_load_value(process, data + (wide ? 16 : 8), 8) & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16);
    if (*flags & NETBSD_UC_CPU) {
        const uint64_t keep = UINT64_C(0xcd5); /* the arithmetic flags and DF: a program cannot change the others */
        if (wide) {
            for (i = 0; i < 15u; ++i) x->gpr[netbsd_registers64[i]] = linux_load_value(process, data + at + i * 8u, 8);
            x->ip = linux_load_value(process, data + at + 21u * 8u, 8);
            x->flags = (x->flags & ~keep) | (linux_load_value(process, data + at + 23u * 8u, 8) & keep);
            x->gpr[XXEMUL_X86_RSP] = linux_load_value(process, data + at + 24u * 8u, 8);
        } else {
            for (i = 0; i < 8u; ++i)
                if (netbsd_registers32[i] != 255u) x->gpr[netbsd_registers32[i]] = linux_load_value(process, data + at + 16u + i * 4u, 4);
            x->ip = linux_load_value(process, data + at + 56u, 4);
            x->flags = (x->flags & ~keep) | (linux_load_value(process, data + at + 64u, 4) & keep);
            x->gpr[XXEMUL_X86_RSP] = linux_load_value(process, data + at + 68u, 4);
        }
    }
    if (*flags & NETBSD_UC_TLSBASE) *thread_base = linux_load_value(process, data + (wide ? at + 26u * 8u : 756u), wide ? 8 : 4);
    memcpy(fx, data + (wide ? 272u : 112u), 512u);
    return 1;
}

static uint64_t netbsd_setcontext(xxemul_linux_process *process, uint64_t address)
{
    xxemul *e = process->emulator;
    freebsd_thread *self = freebsd_self(process);
    uint8_t fx[512];
    uint32_t flags;
    if (!netbsd_get_context(process, address, &e->x86, process->is_64 ? &process->fs_base : &process->gs_base, self, &flags, fx)) return linux_error(LINUX_EFAULT);
#if XXEMUL_ENABLE_X86
    if (flags & NETBSD_UC_FPU) (void)xxemul_windows_fxrstor(e, fx);
#endif
    if (!(flags & NETBSD_UC_CPU)) return 0;
    e->dos_context_transfer = 1u;
    process->signal_return = 1; /* the registers are complete */
    return 0;
}

/* Enter a handler: siginfo_t and ucontext_t on the stack, and the trampoline
 * libc gave with the handler as the return address. */
static void netbsd_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr;
    freebsd_thread *self = freebsd_self(process);
    const int wide = process->is_64;
    const uint64_t handler = process->sigaction_table[sig].handler, flags = process->sigaction_table[sig].flags;
    const uint64_t limit = wide ? UINT64_MAX : UINT32_MAX, sp = g[XXEMUL_X86_RSP] & limit;
    const int alternate = (flags & 1u) && self->alt_size && (sp <= self->alt_stack || sp - self->alt_stack > self->alt_size); /* SA_ONSTACK */
    const uint64_t top = alternate ? self->alt_stack + self->alt_size : sp - (wide ? 128u : 0u);
    const unsigned head = wide ? 8u : 16u;
    const uint64_t frame = (((top - 0x500u) & ~UINT64_C(15)) - (wide ? 8u : 0u)) & limit, info = frame + head, context = info + 128u;
    uint8_t data[144];
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, process->sigaction_table[sig].restorer, wide ? 8 : 4);
    if (!wide) {
        linux_put_value(process, data, 4, sig, 4);
        linux_put_value(process, data, 8, info, 4);
        linux_put_value(process, data, 12, context, 4);
    }
    linux_put_value(process, data, head, sig, 4);
    linux_put_value(process, data, head + 4u, code == 0x10007u ? UINT32_C(0xfffffffb) : code, 4); /* SI_LWP */
    if (sig == 11u && code != 0x10007u) linux_put_value(process, data, head + (wide ? 16u : 12u), fault, wide ? 8 : 4);
    else {
        linux_put_value(process, data, head + (wide ? 16u : 12u), 1000, 4);
        linux_put_value(process, data, head + (wide ? 20u : 16u), 1000, 4);
    }
    if (!linux_guest_write(process, frame, data, head + 128u) || !netbsd_put_context(process, context, resume, self->mask_saved ? self->saved_mask : self->sigmask) ||
        !bsd_avx_save_private(process, context + (wide ? 272u : 112u), context + NETBSD_UC_SIZE64)) {
        process->exited = 1; /* no stack for it */
        process->exit_code = 128 + 11;
        e->halted = 1;
        return;
    }
    self->mask_saved = 0;
    self->retrying = 0;
    self->sigmask |= process->sigaction_table[sig].mask;
    if (!(flags & 0x10u)) self->sigmask |= UINT64_C(1) << (sig - 1u); /* SA_NODEFER */
    if (flags & 4u) process->sigaction_table[sig].handler = 0;        /* SA_RESETHAND */
    g[XXEMUL_X86_RSP] = frame;
    if (wide) {
        g[XXEMUL_X86_RDI] = sig;
        g[XXEMUL_X86_RSI] = info;
        g[XXEMUL_X86_RDX] = context;
        g[XXEMUL_X86_R15] = context; /* for the trampoline */
    }
    e->x86.flags &= ~UINT64_C(0x400); /* DF */
    e->x86.ip = handler;
    e->dos_context_transfer = 1u;
}

static uint64_t netbsd_sigaction(xxemul_linux_process *process, const uint64_t *args)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const uint64_t sig = args[0];
    uint64_t handler = 0, mask = 0, flags = 0;
    if (sig < 1u || sig >= LINUX_NSIG) return linux_error(LINUX_EINVAL);
    if (args[1] && (!linux_guest_value(process, args[1], width, &handler) || !linux_guest_value(process, args[1] + width, 8u, &mask) ||
                    !linux_guest_value(process, args[1] + width + 16u, 4u, &flags))) return linux_error(LINUX_EFAULT);
    if (args[2] && (!linux_guest_store(process, args[2], width, process->sigaction_table[sig].handler) ||
                    !linux_guest_store(process, args[2] + width, 8u, process->sigaction_table[sig].mask) || !linux_guest_store(process, args[2] + width + 8u, 8u, 0) ||
                    !linux_guest_store(process, args[2] + width + 16u, 4u, process->sigaction_table[sig].flags))) return linux_error(LINUX_EFAULT);
    if (!args[1]) return 0;
    if (sig == 9u || sig == 17u) return linux_error(LINUX_EINVAL); /* KILL, STOP */
    process->sigaction_table[sig].handler = handler;
    process->sigaction_table[sig].flags = flags;
    process->sigaction_table[sig].restorer = args[3];
    process->sigaction_table[sig].mask = mask & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16);
    return 0;
}

/* ---- threads -------------------------------------------------------------- */

static uint64_t netbsd_lwp_create(xxemul_linux_process *process, uint64_t context, uint64_t flags, uint64_t result)
{
    freebsd_thread *thread = NULL;
    uint8_t fx[512];
    uint32_t used;
    unsigned i;
    for (i = 0; i < BSD_MAX_THREADS && thread == NULL; ++i)
        if (!process->threads[i].state) thread = &process->threads[i];
    if (thread == NULL) return linux_error(BSD_EAGAIN);
    memset(thread, 0, sizeof(*thread));
    freebsd_context_save(process, thread);
    thread->sigmask = freebsd_self(process)->sigmask;
    if (!netbsd_get_context(process, context, &thread->x86, process->is_64 ? &thread->fs_base : &thread->gs_base, thread, &used, fx) ||
        !linux_guest_store(process, result, 4u, process->thread_next_tid)) return linux_error(LINUX_EFAULT);
    if (!(used & NETBSD_UC_CPU)) return linux_error(LINUX_EINVAL);
    thread->tid = process->thread_next_tid++;
    thread->deadline = BSD_FOREVER;
    thread->state = BSD_THREAD_READY;
    if (flags & 0x80u) { /* LWP_SUSPENDED */
        thread->state = BSD_THREAD_WAITING;
        thread->channel = NETBSD_SUSPEND_CHANNEL(thread->tid);
        thread->retry_ip = thread->x86.ip;
        thread->retry = 1; /* it begins at its first instruction with its registers as they are */
    }
    return 0;
}

static uint64_t netbsd_unpark(xxemul_linux_process *process, uint64_t lid)
{
    freebsd_thread *thread = freebsd_find_thread(process, lid);
    if (thread == NULL) return linux_error(BSD_ESRCH);
    if (thread->state == BSD_THREAD_WAITING && thread->channel == thread->tid) freebsd_ready(process, thread, 0);
    else thread->awake = 1;
    return 0;
}

/* ___lwp_park60(clock, flags, time, thread to wake first, hint, its hint) */
static uint64_t netbsd_park(xxemul_linux_process *process, const uint64_t *args)
{
    freebsd_thread *self = freebsd_self(process);
    uint64_t deadline, error = netbsd_deadline(process, args[2], netbsd_clock(args[0]), (args[1] & 1u) != 0, &deadline);
    if (error) return error;
    if ((uint32_t)args[3]) (void)netbsd_unpark(process, args[3]);
    if (self->awake) {
        self->awake = 0;
        return linux_error(114); /* EALREADY */
    }
    return freebsd_wait(process, self->tid, deadline, BSD_ETIMEDOUT, 0);
}

/* A few words the threads library shares with the kernel: whether a thread runs, and how often it got the CPU. */
static uint64_t netbsd_lwp_ctl(xxemul_linux_process *process, uint64_t result)
{
    freebsd_thread *self = freebsd_self(process);
    if (!process->lwpctl_page) {
        const uint64_t page = linux_mmap(process, 0, LINUX_PAGE, 0x22u, -1, 0);
        if (page >= (uint64_t)-(int64_t)4095) return page;
        process->lwpctl_page = page;
    }
    if (!self->lwpctl) self->lwpctl = process->lwpctl_page + 8u * process->thread_current;
    if (!linux_guest_store(process, self->lwpctl, 8u, 0) || !linux_guest_store(process, result, process->is_64 ? 8u : 4u, self->lwpctl)) return linux_error(LINUX_EFAULT);
    return 0;
}

static uint64_t netbsd_futex(xxemul_linux_process *process, const uint64_t *args)
{
    const uint64_t operation = args[1] & 0x7fu, value = (uint32_t)args[2];
    uint64_t word, deadline, error, count, moved = 0;
    unsigned i;
    switch (operation) {
        case 0: case 9: /* WAIT, WAIT_BITSET */
            if (!linux_guest_value(process, args[0], 4u, &word)) return linux_error(LINUX_EFAULT);
            if (word != value) return linux_error(BSD_EAGAIN);
            error = netbsd_deadline(process, args[3], args[1] & 0x100u ? 1 : 0, operation == 9, &deadline);
            return error ? error : freebsd_wait(process, args[0], deadline, BSD_ETIMEDOUT, 0);
        case 1: case 10: return freebsd_wake(process, args[0], value); /* WAKE, WAKE_BITSET */
        case 3: case 4: /* REQUEUE, CMP_REQUEUE */
            if (!linux_guest_value(process, args[0], 4u, &word)) return linux_error(LINUX_EFAULT);
            if (operation == 4 && word != (uint32_t)args[6]) return linux_error(BSD_EAGAIN);
            count = freebsd_wake(process, args[0], value);
            for (i = 0; i < BSD_MAX_THREADS && moved < (uint32_t)args[5]; ++i)
                if (process->threads[i].state == BSD_THREAD_WAITING && process->threads[i].channel == args[0]) process->threads[i].channel = args[4], ++moved;
            return count + moved;
        default: return linux_error(LINUX_ENOSYS);
    }
}

static uint64_t netbsd_semaphore(xxemul_linux_process *process, uint32_t number, const uint64_t *args)
{
    const uint64_t id = (uint32_t)args[0];
    uint64_t deadline = BSD_FOREVER, error;
    unsigned i;
    if (number == 247) { /* _ksem_init(value, id *) */
        for (i = 0; i < BSD_MAX_SEMAPHORES && process->semaphores[i].used; ++i) {}
        if (i == BSD_MAX_SEMAPHORES) return linux_error(28); /* ENOSPC */
        if (args[0] > INT32_MAX) return linux_error(LINUX_EINVAL);
        if (!linux_guest_store(process, args[1], process->is_64 ? 8u : 4u, i + 1u)) return linux_error(LINUX_EFAULT);
        process->semaphores[i].used = 1;
        process->semaphores[i].value = (uint32_t)args[0];
        return 0;
    }
    if (id < 1u || id > BSD_MAX_SEMAPHORES || !process->semaphores[id - 1u].used) return linux_error(LINUX_EINVAL);
    i = (unsigned)id - 1u;
    switch (number) {
        case 251: /* post */
            ++process->semaphores[i].value;
            (void)freebsd_wake(process, NETBSD_SEMAPHORE_CHANNEL(id), 1u);
            return 0;
        case 254: return linux_guest_store(process, args[1], 4u, process->semaphores[i].value) ? 0 : linux_error(LINUX_EFAULT);
        case 255: /* destroy */
            if (freebsd_waiters(process, NETBSD_SEMAPHORE_CHANNEL(id))) return linux_error(BSD_EBUSY);
            process->semaphores[i].used = 0;
            return 0;
        default: break;
    }
    if (number == 256 && !freebsd_self(process)->retrying) {
        error = netbsd_deadline(process, args[1], 1, 1, &deadline);
        if (error) return error;
    }
    deadline = freebsd_deadline(process, deadline);
    if (process->semaphores[i].value) {
        --process->semaphores[i].value;
        return 0;
    }
    return number == 253 ? linux_error(BSD_EAGAIN) : freebsd_wait(process, NETBSD_SEMAPHORE_CHANNEL(id), deadline, BSD_ETIMEDOUT, 1);
}

/* ---- waiting for files ---------------------------------------------------- */

static int bsd_typed(xxemul_linux_process *process);

static int netbsd_file_ready(xxemul_linux_process *process, int fd, int writing)
{
    const linux_file *file = linux_fd(process, fd);
    freebsd_event event;
    uint64_t data;
    if (file == NULL && !writing && linux_stdio(process, fd) == 0 && BSD_AT_TERMINAL(process)) return bsd_typed(process);
    if (file == NULL) return linux_stdio(process, fd) >= 0; /* reading the console waits for the keys itself */
    if (BSD_LOCAL_FILE(file)) return (bsd_local_ready(process, file) & (writing ? 4u : 1u)) != 0;
    if (file->kind >= TUX_EVENTFD) return (tux_device_ready(process, file) & (writing ? 4u : 1u)) != 0;
    if (file->kind == BSD_KQUEUE) return !writing && freebsd_kq_ready(process, process->fd_table[fd]);
    if (file->pipe > 1) return bsd_pipe_ready(process, file, writing, &data) && (file->peer != TUX_FIFO_NEW || data);
    if (file->pipe && !writing && file->refs <= 1) return 1; /* the end of it */
    if (file->net_sock < 0 && file->comm_port < 0 && !file->pipe) return 1;
    memset(&event, 0, sizeof(event));
    event.filter = writing ? -2 : -1;
    event.ident = (uint64_t)fd;
    return freebsd_event_ready(process, &event, &data);
}

/* Nothing is ready: look again a little later. When no thread can change
 * anything any more, this is a wait for ever. */
static uint64_t netbsd_wait_files(xxemul_linux_process *process, uint64_t deadline)
{
    freebsd_thread *self = freebsd_self(process);
    const uint64_t soon = freebsd_after(freebsd_now(process), 1000000u), timer = freebsd_next_timer(process, -1);
    uint64_t step = timer < soon ? soon : timer; /* until then only another thread or a serial port can change something */
    int others = 0;
    unsigned i;
    for (i = 0; i < BSD_MAX_THREADS && !others; ++i) {
        const freebsd_thread *thread = &process->threads[i];
        if (thread == self || !thread->state) continue;
        others = thread->state == BSD_THREAD_READY || (thread->late == BSD_LATE_RETRY ? thread->final_deadline : thread->deadline) != BSD_FOREVER;
    }
    for (i = 3; i < (unsigned)LINUX_FILES_END(process) && !others; ++i) others = process->files[i].used && process->files[i].comm_port >= 0;
    if (others) step = soon;
    if (process->tux) {
        const uint64_t expiry = tux_next_timer(process, freebsd_now(process));
        if (expiry < step) step = expiry;
    }
    self->final_deadline = deadline;
    return freebsd_wait(process, BSD_SLEEP_CHANNEL, deadline < step ? deadline : step, BSD_LATE_RETRY, 1);
}

static int netbsd_wait_again(xxemul_linux_process *process, uint64_t *deadline)
{
    freebsd_thread *self = freebsd_self(process);
    if (!self->retrying) return 0;
    self->retrying = 0;
    self->deadline = BSD_FOREVER;
    *deadline = self->final_deadline;
    return 1;
}

/* ppoll and pselect wait with this signal mask. Returns 1 when a signal that it lets in is there already. */
static int netbsd_wait_mask(xxemul_linux_process *process, uint64_t mask)
{
    freebsd_thread *self = freebsd_self(process);
    self->saved_mask = self->sigmask;
    self->mask_saved = 1;
    self->sigmask = mask;
    return ((self->pending | process->bsd_pending) >> 1 & ~mask) != 0;
}

/* And when they did not wait, the old one is back at once. */
static uint64_t netbsd_wait_done(xxemul_linux_process *process, uint64_t result)
{
    freebsd_thread *self = freebsd_self(process);
    if (self->state != BSD_THREAD_WAITING && self->mask_saved) {
        self->sigmask = self->saved_mask;
        self->mask_saved = 0;
    }
    return result;
}

static uint64_t netbsd_poll(xxemul_linux_process *process, uint64_t list, uint64_t count, uint64_t deadline)
{
    uint64_t i, ready = 0, value;
    (void)netbsd_wait_again(process, &deadline);
    if (count > 4096u) return linux_error(LINUX_EINVAL);
    for (i = 0; i < count; ++i) {
        const uint64_t at = list + i * 8u;
        unsigned events, found = 0;
        int fd;
        if (!linux_guest_value(process, at, 8u, &value)) return linux_error(LINUX_EFAULT);
        fd = (int)(int32_t)(uint32_t)value;
        events = (unsigned)(value >> 32) & 0xffffu;
        if (fd >= 0) {
            const linux_file *file = linux_fd(process, fd);
            if (file == NULL && linux_stdio(process, fd) < 0) found = 0x20u; /* NVAL */
            else {
                if ((events & 0x41u) && netbsd_file_ready(process, fd, 0)) found |= events & 0x41u; /* IN, RDNORM */
                if ((events & 4u) && netbsd_file_ready(process, fd, 1)) found |= 4u;                /* OUT */
                if (file != NULL && BSD_LOCAL_FILE(file)) found |= bsd_local_ready(process, file) & (0x18u | (events & 0x2000u));
                if (file != NULL && (file->pipe > 1 ? file->peer == -1 : file->pipe && file->refs <= 1)) found |= 0x10u; /* HUP */
            }
        }
        if (!linux_guest_store(process, at + 6u, 2u, found)) return linux_error(LINUX_EFAULT);
        ready += found != 0;
    }
    if (ready || deadline <= freebsd_now(process)) return ready;
    return netbsd_wait_files(process, deadline);
}

static uint64_t netbsd_select(xxemul_linux_process *process, const uint64_t *args, uint64_t deadline)
{
    uint32_t in[3][LINUX_MAX_FDS / 32u + 1u], out[3][LINUX_MAX_FDS / 32u + 1u];
    uint64_t value, ready = 0;
    unsigned set, fd, words, all, count = (int32_t)args[0] < 0 ? 0u : (uint32_t)args[0];
    (void)netbsd_wait_again(process, &deadline);
    if ((int32_t)args[0] < 0) return linux_error(LINUX_EINVAL);
    all = count > 65536u ? 2048u : (count + 31u) / 32u;
    if (count > LINUX_MAX_FDS) count = LINUX_MAX_FDS;
    words = (count + 31u) / 32u;
    memset(in, 0, sizeof(in));
    memset(out, 0, sizeof(out));
    for (set = 0; set < 3u; ++set)
        for (fd = 0; args[1u + set] && fd < words; ++fd) {
            if (!linux_guest_value(process, args[1u + set] + fd * 4u, 4u, &value)) return linux_error(LINUX_EFAULT);
            in[set][fd] = (uint32_t)value;
        }
    for (set = 0; set < 3u; ++set)
        for (fd = 0; fd < count; ++fd) {
            if (!(in[set][fd / 32u] >> (fd % 32u) & 1u)) continue;
            if (linux_fd(process, (int)fd) == NULL && linux_stdio(process, (int)fd) < 0) return linux_error(LINUX_EBADF);
            if (set == 2u || !netbsd_file_ready(process, (int)fd, set == 1u)) continue;
            out[set][fd / 32u] |= UINT32_C(1) << (fd % 32u);
            ++ready;
        }
    if (!ready && deadline > freebsd_now(process)) return netbsd_wait_files(process, deadline);
    for (set = 0; set < 3u; ++set)
        for (fd = 0; args[1u + set] && fd < all; ++fd)
            if (!linux_guest_store(process, args[1u + set] + fd * 4u, 4u, fd < sizeof(out[0]) / sizeof(out[0][0]) ? out[set][fd] : 0u)) return linux_error(LINUX_EFAULT);
    return ready;
}

/* ---- sysctl --------------------------------------------------------------- */

typedef struct netbsd_node {
    int16_t parent, number; /* parent: the number of the top node, -1 for one of those */
    char type;              /* n node, i int, s string, q 64-bit, b structure */
    const char *name;
    const char *text;       /* a string's value */
    int64_t value;
} netbsd_node;

static const netbsd_node netbsd_nodes[] = {
    {-1, 1, 'n', "kern", NULL, 0}, {-1, 2, 'n', "vm", NULL, 0}, {-1, 6, 'n', "hw", NULL, 0}, {-1, 7, 'n', "machdep", NULL, 0},
    {1, 1, 's', "ostype", "NetBSD", 0}, {1, 2, 's', "osrelease", "11.1", 0}, {1, 3, 'i', "osrevision", NULL, NETBSD_VERSION},
    {1, 4, 's', "version", "NetBSD 11.1 (GENERIC)\n", 0}, {1, 6, 'i', "maxproc", NULL, 1044}, {1, 7, 'i', "maxfiles", NULL, LINUX_MAX_FDS},
    {1, 8, 'i', "argmax", NULL, 262144}, {1, 9, 'i', "securelevel", NULL, -1}, {1, 10, 's', "hostname", "localhost", 0}, {1, 11, 'i', "hostid", NULL, 0},
    {1, 12, 'b', "clockrate", NULL, 0}, {1, 17, 'i', "posix1version", NULL, 200112}, {1, 18, 'i', "ngroups", NULL, 16}, {1, 19, 'i', "job_control", NULL, 1},
    {1, 20, 'i', "saved_ids", NULL, 1}, {1, 22, 's', "domainname", "", 0}, {1, 32, 'i', "fsync", NULL, 1}, {1, 40, 'i', "mapped_files", NULL, 1},
    {1, 41, 'i', "memlock", NULL, 1}, {1, 42, 'i', "memlock_range", NULL, 1}, {1, 43, 'i', "memory_protection", NULL, 1},
    {1, 44, 'i', "login_name_max", NULL, 17}, {1, 38, 'i', "iov_max", NULL, 1024}, {1, 60, 'i', "monotonic_clock", NULL, 200112},
    {1, 61, 'i', "urandom", NULL, 0}, {1, 81, 'b', "arandom", NULL, 0}, {1, 83, 'b', "boottime", NULL, 0},
    {6, 1, 's', "machine", NULL, 0}, {6, 2, 's', "model", "xxemul", 0}, {6, 3, 'i', "ncpu", NULL, 1}, {6, 4, 'i', "byteorder", NULL, 1234},
    {6, 5, 'i', "physmem", NULL, 0x40000000}, {6, 6, 'i', "usermem", NULL, 0x3c000000}, {6, 7, 'i', "pagesize", NULL, 4096}, {6, 10, 's', "machine_arch", NULL, 0},
    {6, 11, 'i', "alignbytes", NULL, 15}, {6, 13, 'q', "physmem64", NULL, 0x40000000}, {6, 14, 'q', "usermem64", NULL, 0x3c000000}, {6, 16, 'i', "ncpuonline", NULL, 1},
    {7, 7, 'i', "fpu_present", NULL, 1}, {7, 8, 'i', "osfxsr", NULL, 1}, {7, 9, 'i', "sse", NULL, 1}, {7, 10, 'i', "sse2", NULL, 1}};

#define NETBSD_NODES (sizeof(netbsd_nodes) / sizeof(netbsd_nodes[0]))

/* CTL_QUERY: the children of a node, as struct sysctlnode. */
static uint64_t netbsd_sysctl_query(xxemul_linux_process *process, int parent, uint64_t old, uint64_t old_size, uint64_t room)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    uint64_t length = 0;
    int cut = 0;
    size_t i, k;
    for (i = 0; i < NETBSD_NODES; ++i) {
        const netbsd_node *node = &netbsd_nodes[i];
        static const char types[] = "?nisqb";
        uint8_t data[96];
        uint32_t children = 0, type = (uint32_t)(strchr(types, node->type) - types);
        if (node->parent != parent) continue;
        memset(data, 0, sizeof(data));
        linux_put_value(process, data, 0, UINT32_C(0x01000000) | type, 4);
        linux_put_value(process, data, 4, (uint32_t)node->number, 4);
        memcpy(data + 8, node->name, strlen(node->name));
        linux_put_value(process, data, 40, 1, 4);
        if (node->type == 'n') {
            for (k = 0; k < NETBSD_NODES; ++k) children += netbsd_nodes[k].parent == node->number;
            linux_put_value(process, data, 48, children, 4);
            linux_put_value(process, data, 52, children, 4);
        }
        linux_put_value(process, data, 64, node->type == 'n' ? 96u : node->type == 'i' ? 4u : node->type == 'q' ? 8u : node->type == 's' && node->text ? strlen(node->text) + 1u : 16u, 8);
        if (old && length + sizeof(data) <= room) {
            if (!linux_guest_write(process, old + length, data, sizeof(data))) return linux_error(LINUX_EFAULT);
        } else cut = old != 0;
        length += sizeof(data);
    }
    if (!length) return linux_error(LINUX_ENOENT);
    if (old_size && !linux_guest_store(process, old_size, width, length)) return linux_error(LINUX_EFAULT);
    return cut ? linux_error(LINUX_ENOMEM) : 0;
}

static uint64_t netbsd_sysctl(xxemul_linux_process *process, const uint64_t *args)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const uint64_t count = args[1], old = args[2], old_size = args[3];
    uint64_t room = 0, length = 0, number = 0, value;
    const netbsd_node *node = NULL;
    const char *text = NULL;
    uint8_t data[1024];
    int32_t id[12];
    size_t i;
    if (count < 1u || count > 12u) return linux_error(LINUX_EINVAL);
    memset(id, 0, sizeof(id));
    memset(data, 0, sizeof(data));
    for (i = 0; i < count; ++i) {
        if (!linux_guest_value(process, args[0] + i * 4u, 4u, &value)) return linux_error(LINUX_EFAULT);
        id[i] = (int32_t)(uint32_t)value;
    }
    if (old_size && !linux_guest_value(process, old_size, width, &room)) return linux_error(LINUX_EFAULT);
    if (id[count - 1u] == -2) return count > 2u ? linux_error(LINUX_ENOENT) : netbsd_sysctl_query(process, count == 1u ? -1 : id[0], old, old_size, room);
    if (args[4]) return linux_error(LINUX_EPERM);
    if (count == 2u && id[0] == 1 && (id[1] == 81 || id[1] == 61)) { /* random bytes, as many as wanted */
        if (!old) return old_size && linux_guest_store(process, old_size, width, 4u) ? 0 : linux_error(LINUX_EFAULT);
        if (room > 65536u) return linux_error(LINUX_EINVAL);
        for (i = 0; i < room; ++i)
            if (!linux_guest_store(process, old + i, 1u, freebsd_random(process) >> 56)) return linux_error(LINUX_EFAULT);
        return 0;
    }
    if (count == 4u && id[0] == 1 && id[1] == 48 && id[3] == 5) text = process->self_path; /* KERN_PROC_ARGS, pathname */
    else {
        for (i = 0; i < NETBSD_NODES && count == 2u; ++i)
            if (netbsd_nodes[i].parent == id[0] && netbsd_nodes[i].number == id[1]) node = &netbsd_nodes[i];
        if (node == NULL) return linux_error(LINUX_ENOENT);
        text = node->text;
        if (id[0] == 6 && id[1] == 1) text = process->is_64 ? "amd64" : "i386";
        else if (id[0] == 6 && id[1] == 10) text = process->is_64 ? "x86_64" : "i386";
        else if (id[0] == 1 && id[1] == 83) length = process->is_64 ? 16u : 12u, number = freebsd_epoch(process);
        else if (id[0] == 1 && id[1] == 12) { /* struct clockinfo: hz, tick, tickadj, stathz, profhz */
            static const uint16_t clock[5] = {100, 10000, 40, 100, 100};
            for (i = 0; i < 5u; ++i) linux_put_value(process, data, i * 4u, clock[i], 4);
            length = 20u;
        } else if (node->type == 'i') length = 4u, number = (uint64_t)node->value;
        else if (node->type == 'q') length = 8u, number = (uint64_t)node->value;
    }
    if (text != NULL) {
        length = strlen(text) + 1u;
        if (length > sizeof(data)) return linux_error(LINUX_ENOMEM);
        memcpy(data, text, (size_t)length);
    } else if (number) linux_put_value(process, data, 0, number, length < 8u ? 4 : 8);
    if (old && room && !linux_guest_write(process, old, data, (size_t)(room < length ? room : length))) return linux_error(LINUX_EFAULT);
    if (old_size && !linux_guest_store(process, old_size, width, length)) return linux_error(LINUX_EFAULT);
    return old && room < length ? linux_error(LINUX_ENOMEM) : 0;
}

/* ---- files and memory ----------------------------------------------------- */

static uint64_t netbsd_open(xxemul_linux_process *process, uint64_t directory, uint64_t path, uint64_t flags, uint64_t mode)
{
    /* The low bits are FreeBSD's; of the others only DIRECTORY matters. SHLOCK,
     * EXLOCK and ASYNC change nothing: no other program is there. */
    if (flags & ~UINT64_C(0x3efffff)) return linux_error(LINUX_EINVAL);
    const uint64_t terminal = bsd_open_terminal(process, path);
    const uint64_t fd = terminal ? terminal - 1u : freebsd_open(process, directory, path, (flags & 0xf8fu) | (flags & 0x200000u ? 0x20000u : 0u), mode);
    if (fd < LINUX_MAX_FDS) process->fd_cloexec[fd] = (uint8_t)bsd_cloexec(process, flags);
    return fd;
}

static uint64_t netbsd_mmap(xxemul_linux_process *process, const uint64_t *args)
{
    uint64_t call[5];
    memcpy(call, args, sizeof(call));
    call[2] &= 7u; /* above it is what mprotect may ask for later */
    call[3] = args[3] & UINT64_C(0xff001013);
    if ((call[3] >> 24) < 12u) call[3] &= 0xffffffu; /* the alignment is a power of two; a page has it */
    if (args[3] & 0x3000u) { /* ANON, STACK */
        call[3] |= 0x1000u;
        call[4] = UINT32_MAX;
        return freebsd_mmap(process, call, 0);
    }
    if (!(call[3] & 3u)) call[3] |= 2u;
    return freebsd_mmap(process, call, args[6]);
}

static uint64_t netbsd_fcntl(xxemul_linux_process *process, int fd, uint64_t command, uint64_t argument)
{
    const linux_file *file = linux_fd(process, fd);
    uint64_t i;
    if (command != 10u && file == NULL && linux_stdio(process, fd) < 0) return linux_error(LINUX_EBADF);
    switch (command) {
        case 7: return freebsd_fcntl(process, fd, 11, argument);
        case 8: case 9: return 0;                       /* locks: nobody else is there */
        case 10:                                        /* CLOSEM */
            for (i = (uint32_t)fd; i < LINUX_MAX_FDS; ++i) (void)linux_close(process, (int)i);
            return 0;
        case 11:                                        /* MAXFD */
            for (i = LINUX_MAX_FDS; i > 0 && process->fd_table[i - 1u] < 0; --i) {}
            return i - 1u;
        case 12: return freebsd_fcntl(process, fd, 17, argument);
        case 13: case 14: return 0;                     /* NOSIGPIPE */
        case 15: {                                      /* GETPATH: 1024 bytes */
            const char *path = file == NULL ? "/dev/console" : file->guest_path;
            if (!path[0]) return linux_error(LINUX_ENOENT);
            return linux_guest_write(process, argument, path, strlen(path) + 1u) ? 0 : linux_error(LINUX_EFAULT);
        }
        default: return command <= 6u ? freebsd_fcntl(process, fd, command, argument) : linux_error(LINUX_EINVAL);
    }
}

static uint64_t netbsd_truncate(xxemul_linux_process *process, int fd, uint64_t size)
{
    linux_file *file = linux_fd(process, fd);
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (!file->writable || file->pipe || file->kind >= BSD_LOCAL_STREAM) return linux_error(LINUX_EINVAL);
    if (size > LINUX_MAX_FILE) return linux_error(LINUX_EFBIG);
    if (!linux_file_reserve(file, (size_t)size)) return linux_error(LINUX_ENOMEM);
    file->size = (size_t)size;
    bsd_same_file(process, file, file->size, 0);
    file->dirty = file->host_path[0] != '\0';
    linux_file_changed(process, file);
    return 0;
}

static uint64_t netbsd_path_name(uint64_t name) /* _PC_*, as FreeBSD numbers them */
{
    static const uint8_t names[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 18, 0, 59, 21};
    return name < 16u ? names[name] : 0;
}

static int bsd_own_program(const xxemul_linux_process *process, const uint8_t *image, size_t size)
{
    if (process->netbsd) return xxemul_elf_netbsd(image, size) != 0;
    if (process->openbsd) return xxemul_elf_openbsd(image, size) != 0;
    if (process->tux)
        return !memcmp(image, "\177ELF", 4) && image[5] == 1u && !image[19] && (image[18] == 3u || image[18] == 62u || image[18] == 40u || image[18] == 183u) &&
               (image[7] == 0u || image[7] == 3u || image[7] == 97u) && !xxemul_elf_netbsd(image, size) && !xxemul_elf_openbsd(image, size) && !xxemul_elf_freebsd_dynamic(image, size);
    return !memcmp(image, "\177ELF", 4) && (image[7] == 9u || xxemul_elf_freebsd_dynamic(image, size));
}

/* All three systems use it. */
static uint64_t bsd_execve(xxemul_linux_process *process, int at, uint64_t path, uint64_t arguments, uint64_t environment, uint64_t flags)
{
    const uint64_t result = linux_exec(process, at, path, arguments, environment, flags);
    const uint8_t *image;
    unsigned error;
    if (result) return result;
    if (process->exec_owned_image == NULL && process->exec_fd >= 0) return 0;
    error = bsd_exec_script(process);
    image = process->exec_owned_image;
    if (!error && image != NULL && process->exec_owned_size >= 64u && bsd_own_program(process, image, process->exec_owned_size)) return 0;
    /* A program of another system, or a text: this one goes on. */
    linux_clear_exec_vectors(process);
    free(process->exec_owned_image);
    process->exec_owned_image = NULL;
    process->exec_owned_size = 0;
    process->exec_path[0] = '\0';
    process->exited = 0;
    process->emulator->halted = 0;
    return linux_error(error ? error : 8u); /* ENOEXEC */
}

static uint64_t netbsd_execve(xxemul_linux_process *process, uint64_t path, uint64_t arguments, uint64_t environment)
{
    return bsd_execve(process, 0, path, arguments, environment, 0);
}

static uint64_t netbsd_sysarch(xxemul_linux_process *process, uint64_t operation, uint64_t parameter)
{
    uint64_t *base = operation & 1u ? &process->fs_base : &process->gs_base, value;
    const unsigned width = process->is_64 ? 8u : 4u;
    if (operation < 14u || operation > 17u) return linux_error(LINUX_EINVAL);
    if (operation < 16u) return linux_guest_store(process, parameter, width, *base) ? 0 : linux_error(LINUX_EFAULT); /* GET_GSBASE, GET_FSBASE */
    if (!linux_guest_value(process, parameter, width, &value)) return linux_error(LINUX_EFAULT);
    if (process->is_64 && value >= UINT64_C(0x800000000000)) return linux_error(LINUX_EINVAL);
    *base = value;
    return 0;
}

/* setitimer: only the timer of real time, which sends SIGALRM. */
static uint64_t netbsd_timer(xxemul_linux_process *process, uint64_t which, uint64_t fresh, uint64_t old)
{
    const unsigned size = process->netbsd || process->openbsd ? (process->is_64 ? 16u : 12u) : freebsd_time_width(process) * 2u;
    uint64_t period = 0, first = 0;
    if (which > 3u) return linux_error(LINUX_EINVAL);
    if (fresh) {
        const int a = netbsd_get_timeval(process, fresh, &period), b = netbsd_get_timeval(process, fresh + size, &first);
        if (a <= 0 || b <= 0) return linux_error(!a || !b ? LINUX_EFAULT : LINUX_EINVAL);
    }
    if (old) {
        const uint64_t now = freebsd_now(process), left = which || !process->bsd_alarm ? 0 : process->bsd_alarm > now ? process->bsd_alarm - now : 1000u;
        if (!netbsd_put_timeval(process, old, which ? 0 : process->bsd_alarm_period) || !netbsd_put_timeval(process, old + size, left)) return linux_error(LINUX_EFAULT);
    }
    if (!fresh) return 0;
    if (which) return first ? linux_error(LINUX_EINVAL) : 0; /* processor time is not counted */
    process->bsd_alarm = first ? freebsd_after(freebsd_now(process), first) : 0;
    process->bsd_alarm_period = period;
    return 0;
}

/* ---- the calls ------------------------------------------------------------ */

typedef struct netbsd_call {
    uint16_t number;
    uint16_t same;       /* the FreeBSD call that does it, or 0 */
    const char *args;    /* w: a word, q: 64 bits (two words on i386) */
} netbsd_call;

static const netbsd_call netbsd_calls[] = {
    {1, 0, "w"}, {2, 0, ""}, {3, 0, "www"}, {4, 0, "www"}, {5, 0, "www"}, {6, 0, "w"}, {9, 9, "ww"}, {10, 10, "w"}, {12, 12, "w"}, {13, 13, "w"}, {15, 15, "ww"}, {16, 16, "www"},
    {17, 0, "w"}, {20, 0, ""}, {24, 24, ""}, {25, 25, ""}, {29, 0, "wwwwww"}, {30, 0, "www"}, {31, 0, "www"}, {32, 0, "www"}, {33, 33, "ww"}, {36, 0, ""},
    {37, 0, "ww"}, {39, 0, ""}, {41, 41, "w"}, {42, 0, ""}, {43, 43, ""}, {47, 47, ""}, {49, 0, "ww"}, {54, 0, "www"}, {57, 57, "ww"}, {58, 58, "www"}, {59, 0, "www"},
    {60, 60, "w"}, {66, 0, ""}, {73, 0, "ww"}, {74, 0, "www"}, {75, 75, "www"}, {79, 0, "ww"}, {81, 0, ""}, {82, 0, "ww"}, {90, 90, "ww"}, {91, 563, "www"}, {92, 0, "www"},
    {95, 95, "w"}, {96, 0, "www"}, {98, 0, "www"}, {100, 0, "ww"}, {104, 0, "www"}, {105, 0, "wwwww"}, {106, 0, "ww"}, {118, 0, "wwwww"}, {120, 120, "www"},
    {121, 0, "www"}, {123, 123, "www"}, {124, 124, "ww"}, {128, 128, "ww"}, {131, 0, "ww"}, {133, 0, "wwwwww"}, {134, 0, "ww"}, {135, 135, "wwww"}, {136, 136, "ww"}, {137, 137, "w"},
    {147, 0, ""}, {165, 0, "ww"}, {166, 0, "wwwwwww"}, {173, 0, "wwwwq"}, {174, 0, "wwwwq"}, {191, 0, "ww"}, {192, 0, "ww"}, {194, 194, "ww"}, {195, 195, "ww"},
    {197, 0, "wwwwwwq"}, {199, 0, "wwqw"}, {200, 0, "wwq"}, {201, 0, "wwq"}, {202, 0, "wwwwww"}, {203, 203, "ww"}, {204, 204, "ww"}, {207, 0, "w"}, {209, 0, "www"},
    {241, 95, "w"}, {242, 0, "w"}, {243, 0, ""}, {247, 0, "ww"}, {251, 0, "w"}, {252, 0, "w"}, {253, 0, "w"}, {254, 0, "ww"}, {255, 0, "w"}, {256, 0, "ww"},
    {270, 128, "ww"}, {273, 250, "www"}, {274, 15, "ww"}, {275, 16, "www"}, {277, 65, "www"}, {281, 53, "ww"}, {282, 0, ""}, {283, 16, "www"}, {284, 123, "www"}, {285, 16, "www"},
    {286, 0, "w"}, {292, 0, "w"}, {293, 340, "www"}, {294, 0, "w"}, {296, 0, "ww"}, {305, 253, ""}, {307, 0, "w"}, {308, 0, "w"}, {309, 0, "www"}, {310, 0, ""},
    {311, 0, ""}, {312, 0, "ww"}, {313, 0, "w"}, {314, 0, "w"}, {315, 0, "w"}, {316, 0, ""}, {317, 0, "w"}, {318, 433, "ww"}, {319, 0, "w"}, {321, 0, "ww"},
    {322, 0, "www"}, {323, 0, "ww"}, {324, 0, "www"}, {325, 0, "ww"}, {340, 0, "wwwww"}, {343, 0, "www"}, {344, 0, ""}, {346, 0, "wwww"}, {347, 0, "wwww"},
    {348, 0, "wwww"}, {349, 0, "wwww"}, {350, 331, ""}, {354, 95, "w"}, {390, 0, "www"}, {394, 0, "www"}, {411, 0, "wwwww"}, {416, 0, "wwqqw"}, {417, 0, "wwwww"},
    {418, 0, "ww"}, {420, 138, "ww"}, {423, 206, "ww"}, {424, 138, "ww"}, {425, 0, "www"}, {426, 0, "ww"}, {427, 0, "ww"}, {429, 0, "ww"}, {430, 240, "ww"},
    {435, 0, "wwwwww"}, {436, 0, "wwwwww"}, {437, 0, "wwww"}, {439, 0, "ww"}, {440, 0, "ww"}, {441, 0, "ww"}, {445, 0, "ww"}, {449, 0, "wwww"}, {453, 542, "ww"},
    {454, 90, "ww"}, {455, 0, "w"}, {456, 0, "wwwww"}, {457, 495, "wwwww"}, {458, 501, "wwww"}, {461, 496, "www"}, {462, 489, "wwww"}, {463, 490, "wwww"}, {464, 491, "wwwww"},
    {466, 552, "wwww"}, {467, 547, "wwww"}, {468, 0, "wwww"}, {469, 500, "wwww"}, {470, 502, "www"}, {471, 503, "www"}, {472, 546, "ww"}, {474, 0, "wwwwww"}, {477, 0, "wwww"}, {478, 0, "wwwwww"},
    {483, 0, "www"}, {484, 0, "www"}, {485, 0, "www"}, {499, 0, "ww"}, {501, 0, "wwwwww"}, {505, 90, "ww"}};

static uint64_t netbsd_dispatch(xxemul_linux_process *process, uint32_t number)
{
    xxemul *cpu = process->emulator;
    freebsd_thread *self = freebsd_self(process), *thread;
    const int wide = process->is_64;
    const uint64_t sp = cpu->x86.gpr[XXEMUL_X86_RSP] & (wide ? UINT64_MAX : UINT32_MAX);
    const uint64_t here = (uint32_t)-100;
    uint64_t *args = process->freebsd_arguments, call[6] = {0}, value, deadline;
    const netbsd_call *entry = NULL;
    unsigned slot = 0, index;
    size_t low = 0, high = sizeof(netbsd_calls) / sizeof(netbsd_calls[0]);
    int fd, got;
    memset(args, 0, sizeof(process->freebsd_arguments));
    self->plain_error = 0;
    if (self->mask_saved) { /* sigsuspend ended without a handler */
        self->sigmask = self->saved_mask;
        self->mask_saved = 0;
    }
    if (number == 0 || number == 198) { /* syscall, __syscall: the number is the first argument, a word or 64 bits */
        if (wide) value = linux_arg(process, 0);
        else if (!linux_guest_value(process, sp + 4u, 4u, &value)) return linux_error(LINUX_EFAULT);
        slot = number == 198 && !wide ? 2u : 1u;
        number = (uint32_t)value;
    }
    while (low < high) {
        const size_t middle = (low + high) / 2u;
        if (netbsd_calls[middle].number < number) low = middle + 1u;
        else high = middle;
    }
    if (low < sizeof(netbsd_calls) / sizeof(netbsd_calls[0]) && netbsd_calls[low].number == number) entry = &netbsd_calls[low];
    if (entry == NULL) {
        if (process->syscall_stats_enabled) fprintf(stderr, "netbsd: system call %u is not there\n", number);
        return linux_error((number >= 361u && number <= 372u) || (number >= 487u && number <= 498u) ? 95 : LINUX_ENOSYS); /* no extended attributes or ACLs */
    }
    for (index = 0; entry->args[index]; ++index) {
        const unsigned width = wide || entry->args[index] == 'q' ? 8u : 4u;
        if (wide && slot < 6u) args[index] = linux_arg(process, slot);
        else if (!linux_guest_value(process, sp + (wide ? slot - 5u : slot + 1u) * (wide ? 8u : 4u), width, &args[index])) return linux_error(LINUX_EFAULT);
        slot += wide ? 1u : width / 4u;
    }
    if (entry->same) return freebsd_extra(process, entry->same, args);
    fd = (int)(int32_t)args[0];
    switch (number) {
        case 1:
            process->exited = 1;
            process->exit_code = (int)(args[0] & 255u);
            cpu->halted = 1;
            return 0;
        case 3: return bsd_read(process, fd, args[1], args[2], 0);
        case 4: return bsd_write(process, fd, args[1], args[2], 0);
        case 5: return netbsd_open(process, here, args[0], args[1], args[2]);
        case 468: return netbsd_open(process, args[0], args[1], args[2], args[3]);
        case 6: return linux_close(process, fd);
        case 17: return linux_error(LINUX_ENOMEM);        /* brk: the allocator then maps memory */
        case 2: return bsd_fork(process, 0);
        case 66: case 282: return bsd_fork(process, 1);   /* vfork */
        case 20: return process->pid;
        case 37: return bsd_kill(process, args[0], args[1]);
        case 39: return process->parent;
        case 81: return process->group;
        case 82: return bsd_setpgid(process, args[0], args[1]);
        case 147: return bsd_setsid(process);
        case 207: case 286: return bsd_group_of(process, args[0], number == 286);
        case 474: return netbsd_spawn(process, args);
        case 36: case 96: case 100: case 131: case 242: case 243: case 319: case 323: case 346: case 348: case 416:
            return 0;                                     /* sync, priorities, flock, mlockall, detach, names, scheduling, fadvise */
        case 42:                                          /* pipe: the second descriptor comes in EDX */
            value = bsd_pipe(process, 0, &deadline);
            if (value > UINT32_MAX) return value;
            cpu->x86.gpr[XXEMUL_X86_RDX] = deadline;
            return value;
        case 49: return args[1] < 5u ? linux_error(34) : linux_guest_write(process, args[0], "user", 5u) ? 0 : linux_error(LINUX_EFAULT); /* __getlogin */
        case 54:
            if (bsd_is_foreground(args[1])) return bsd_foreground_ioctl(process, fd, args[1], args[2]);
            return freebsd_ioctl(process, fd, args[1], args[2]);
        case 59: return netbsd_execve(process, args[0], args[1], args[2]);
        case 73: return linux_munmap(process, args[0], args[1]);
        case 74: return freebsd_mprotect(args[0], args[1], wide);
        case 79: return !args[0] || linux_guest_store(process, args[1], 4u, 1000u) ? 1 : linux_error(LINUX_EFAULT); /* getgroups */
        case 92: return netbsd_fcntl(process, fd, args[1], args[2]);
        case 98: return linux_sys_connect(process, fd, args[1], args[2]);
        case 104: return linux_sys_bind(process, fd, args[1], args[2]);
        case 106: return linux_sys_listen(process, fd, args[1]);
        case 30:
            bsd_socket_begin(process);
            return bsd_socket_wait(process, fd, 0, linux_sys_accept(process, fd, args[1], args[2], 0));
        case 456:
            bsd_socket_begin(process);
            return bsd_socket_wait(process, fd, 0, linux_sys_accept(process, fd, args[1], args[2], args[4] & UINT32_C(0x20000000) ? 0x800u : 0u));
        case 394: return linux_sys_socket(process, args[0], (args[1] & 0xffu) | (args[1] & UINT32_C(0x20000000) ? 0x800u : 0u), args[2]);
        case 29: case 133: case 134: return bsd_socket_transfer(process, number, args);
        case 32: return linux_sys_getsockname(process, fd, args[1], args[2], 0);
        case 31: return linux_sys_getsockname(process, fd, args[1], args[2], 1);
        case 105: return linux_sys_setsockopt(process, fd);
        case 118: return linux_sys_getsockopt(process, fd, args[3], args[4]);
        case 121: return bsd_write(process, fd, args[1], args[2], 1);
        case 165: return netbsd_sysarch(process, args[0], args[1]);
        case 166: return netbsd_futex(process, args);
        case 173: return linux_pread(process, fd, args[1], args[2], args[4]);
        case 174: return linux_file_write(process, fd, args[1], args[2], args[4], 0);
        case 191: case 499:                               /* pathconf */
            call[0] = args[0];
            call[1] = netbsd_path_name(args[1]);
            return freebsd_extra(process, 191, call);
        case 192: return linux_stdio(process, fd) >= 0 || linux_fd(process, fd) != NULL ? freebsd_path_limit(netbsd_path_name(args[1])) : linux_error(LINUX_EBADF);
        case 197: return netbsd_mmap(process, args);
        case 199:
            value = linux_lseek(process, fd, (int64_t)args[2], args[3]);
            if (!wide && value < (uint64_t)-(int64_t)4095) cpu->x86.gpr[XXEMUL_X86_RDX] = value >> 32;
            return value;
        case 200:                                         /* truncate */
            value = netbsd_open(process, here, args[0], 1, 0);
            if (value >= (uint64_t)-(int64_t)4095) return value;
            deadline = netbsd_truncate(process, (int)value, args[2]);
            (void)linux_close(process, (int)value);
            return deadline;
        case 201: return netbsd_truncate(process, fd, args[2]);
        case 202: return netbsd_sysctl(process, args);
        case 209:                                         /* poll: milliseconds, or a negative number for ever */
            deadline = (int32_t)args[2] < 0 ? BSD_FOREVER : freebsd_after(freebsd_now(process), (uint64_t)(uint32_t)args[2] * 1000000u);
            return netbsd_poll(process, args[0], args[1], deadline);
        case 437:
            value = netbsd_deadline(process, args[2], 0, 0, &deadline);
            if (value) return value;
            if (args[3]) {
                if (!linux_guest_value(process, args[3], 8u, &value)) return linux_error(LINUX_EFAULT);
                if (netbsd_wait_mask(process, value & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16))) return linux_error(BSD_EINTR);
            }
            return netbsd_wait_done(process, netbsd_poll(process, args[0], args[1], deadline));
        case 417:
            deadline = BSD_FOREVER;
            if (args[4]) {
                got = netbsd_get_timeval(process, args[4], &value);
                if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
                deadline = freebsd_after(freebsd_now(process), value);
            }
            return netbsd_select(process, args, deadline);
        case 436:
            value = netbsd_deadline(process, args[4], 0, 0, &deadline);
            if (value) return value;
            if (args[5]) {
                if (!linux_guest_value(process, args[5], 8u, &value)) return linux_error(LINUX_EFAULT);
                if (netbsd_wait_mask(process, value & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16))) return linux_error(BSD_EINTR);
            }
            return netbsd_wait_done(process, netbsd_select(process, args, deadline));
        case 247: case 251: case 252: case 253: case 254: case 255: case 256: return netbsd_semaphore(process, number, args);
        case 292:                                         /* sigpending */
            return linux_guest_store(process, args[0], 8u, (self->pending | process->bsd_pending) >> 1) && linux_guest_store(process, args[0] + 8u, 8u, 0) ? 0 : linux_error(LINUX_EFAULT);
        case 294:                                         /* sigsuspend: with this mask until a handler has run */
            if (!linux_guest_value(process, args[0], 8u, &value)) return linux_error(LINUX_EFAULT);
            if (netbsd_wait_mask(process, value & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16))) return linux_error(BSD_EINTR);
            return freebsd_wait(process, BSD_SLEEP_CHANNEL, BSD_FOREVER, BSD_EINTR, 0);
        case 296:                                         /* __getcwd returns the length */
        {
            char folder[1100];
            value = bsd_folder(process, folder) + 1u;
            deadline = freebsd_extra(process, 326, args);
            return deadline ? deadline : value;
        }
        case 307: return netbsd_put_context(process, args[0], netbsd_resume(process), self->sigmask) ? 0 : linux_error(LINUX_EFAULT);
        case 308: return netbsd_setcontext(process, args[0]);
        case 309: return netbsd_lwp_create(process, args[0], args[1], args[2]);
        case 310:
            if (self->lwpctl) (void)linux_guest_store(process, self->lwpctl, 4u, UINT32_C(0xfffffffe)); /* exited */
            (void)freebsd_wake(process, NETBSD_WAIT_CHANNEL(self->tid), BSD_MAX_THREADS);
            for (index = 0; index < BSD_MAX_THREADS; ++index) { /* one that waits for any thread */
                thread = &process->threads[index];
                if (thread->state != BSD_THREAD_WAITING || thread->channel != NETBSD_WAIT_CHANNEL(0)) continue;
                if (thread->departed) (void)linux_guest_store(process, thread->departed, 4u, self->tid);
                freebsd_ready(process, thread, 0);
                break;
            }
            return freebsd_extra(process, 431, call);
        case 311: return self->tid;
        case 312:                                         /* _lwp_wait(thread, which one it was) */
            thread = freebsd_find_thread(process, args[0]);
            if (args[0] && !thread && ((uint32_t)args[0] < 100101u || (uint32_t)args[0] >= process->thread_next_tid)) return linux_error(BSD_ESRCH);
            if (thread == self) return linux_error(35); /* EDEADLK */
            if (args[1] && !linux_guest_store(process, args[1], 4u, args[0])) return linux_error(LINUX_EFAULT);
            for (index = 0; index < BSD_MAX_THREADS && !args[0]; ++index)
                if (&process->threads[index] != self && process->threads[index].state) break;
            if (!args[0] && index == BSD_MAX_THREADS) return linux_error(BSD_ESRCH);
            self->departed = args[1];
            return thread || !args[0] ? freebsd_wait(process, NETBSD_WAIT_CHANNEL((uint32_t)args[0]), BSD_FOREVER, 0, 0) : 0;
        case 313: case 314:                               /* _lwp_suspend: only itself; _lwp_continue */
            thread = freebsd_find_thread(process, args[0]);
            if (!thread) return linux_error(BSD_ESRCH);
            if (number == 313) return thread == self ? freebsd_wait(process, NETBSD_SUSPEND_CHANNEL(self->tid), BSD_FOREVER, 0, 0) : linux_error(LINUX_ENOSYS);
            if (freebsd_wake(process, NETBSD_SUSPEND_CHANNEL(thread->tid), 1u)) thread->retrying = 0;
            return 0;
        case 315:                                         /* _lwp_wakeup */
            thread = freebsd_find_thread(process, args[0]);
            if (!thread) return linux_error(BSD_ESRCH);
            if (thread->state != BSD_THREAD_WAITING) return linux_error(16);
            freebsd_ready(process, thread, BSD_EINTR);
            return 0;
        case 316: return wide ? process->fs_base : process->gs_base;
        case 317:
            if (wide && args[0] >= UINT64_C(0x800000000000)) return linux_error(LINUX_EINVAL);
            *(wide ? &process->fs_base : &process->gs_base) = args[0];
            if (!wide) cpu->x86.segment[XXEMUL_X86_GS] = 0x1bu;
            return 0;
        case 321: return netbsd_unpark(process, args[0]);
        case 322:                                         /* _lwp_unpark_all(list, how many, hint) */
            if (!args[0]) return 1024;
            if (args[1] > 1024u) return linux_error(LINUX_EINVAL);
            for (index = 0; index < args[1]; ++index) {
                if (!linux_guest_value(process, args[0] + index * 4u, 4u, &value)) return linux_error(LINUX_EFAULT);
                (void)netbsd_unpark(process, value);
            }
            return 0;
        case 324: return args[2] && linux_guest_store(process, args[1], 1u, 0) ? 0 : linux_error(LINUX_EFAULT); /* no name */
        case 325: return netbsd_lwp_ctl(process, args[1]);
        case 340: return netbsd_sigaction(process, args);
        case 343: return linux_error(95);                 /* rasctl: x86 has no use for it */
        case 344: case 455: return freebsd_kqueue(process);
        case 347:                                         /* _sched_getparam(process, thread, policy *, priority *) */
            return linux_guest_store(process, args[2], 4u, 0) && linux_guest_store(process, args[3], 4u, 0) ? 0 : linux_error(LINUX_EFAULT);
        case 349:                                         /* _sched_getaffinity(process, thread, size, set) */
            if (args[2] > 1024u) return linux_error(LINUX_EINVAL);
            for (index = 0; index < args[2]; ++index)
                if (!linux_guest_store(process, args[3] + index, 1u, index == 0)) return linux_error(LINUX_EFAULT);
            return 0;
        case 390: return freebsd_getdirentries(process, fd, args[1], args[2], 0);
        case 411: return args[3] && args[3] <= args[1] ? args[0] : linux_error(LINUX_ENOMEM); /* mremap: programs then copy */
        case 418:
            return !args[0] || netbsd_put_timeval(process, args[0], freebsd_epoch(process) * 1000000000u + freebsd_now(process)) ? 0 : linux_error(LINUX_EFAULT);
        case 425: return netbsd_timer(process, args[0], args[1], args[2]);
        case 426: return netbsd_timer(process, args[0], 0, args[1]);
        case 427: case 429:                               /* clock_gettime, clock_getres */
            got = netbsd_clock(args[0]);
            if (got < 0) return linux_error(LINUX_EINVAL);
            value = number == 429 ? 1000u : freebsd_now(process) + (got ? freebsd_epoch(process) * 1000000000u : 0u);
            return (number == 429 && !args[1]) || freebsd_put_time(process, args[1], value, 1u) ? 0 : linux_error(LINUX_EFAULT);
        case 477:                                         /* clock_nanosleep(clock, flags, time, rest) */
            /* The error is the result, not errno. */
            if (netbsd_clock(args[0]) < 0 || !args[2]) return LINUX_EINVAL;
            value = netbsd_deadline(process, args[2], netbsd_clock(args[0]), (args[1] & 1u) != 0, &deadline);
            self->plain_error = 1;
            if (value) return 0u - value;
            (void)freebsd_wait(process, BSD_SLEEP_CHANNEL, deadline, 0, 0);
            self->remain_at = args[1] & 1u ? 0u : args[3];
            return 0;
        case 435: case 501: return freebsd_kevent(process, args, number == 435);
        case 439: case 441:                               /* stat, lstat */
            call[0] = here;
            call[1] = args[0];
            call[2] = args[1];
            call[3] = number == 441 ? 0x200u : 0;
            return freebsd_extra(process, 552, call);
        case 440: return freebsd_fstat(process, fd, args[1]);
        case 445: {                                       /* getrusage: nothing is counted */
            uint8_t none[144] = {0};
            return linux_guest_write(process, args[1], none, wide ? 144u : 80u) ? 0 : linux_error(LINUX_EFAULT);
        }
        case 449: return bsd_wait4(process, args);
        case 478: return netbsd_park(process, args);
        case 483:                                         /* getvfsstat: one file system */
            if (!args[0]) return 1;
            if (args[1] < (wide ? 3296u : 3268u)) return 0;
            value = netbsd_statvfs(process, args[0]);
            return value ? value : 1;
        case 484:
            call[0] = args[0];
            value = freebsd_extra(process, 33, call);     /* is it there? */
            return value ? value : netbsd_statvfs(process, args[1]);
        case 485: return linux_stdio(process, fd) >= 0 || linux_fd(process, fd) != NULL ? netbsd_statvfs(process, args[1]) : linux_error(LINUX_EBADF);
        default: return linux_error(LINUX_ENOSYS);
    }
}
