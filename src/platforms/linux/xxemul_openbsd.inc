/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* OpenBSD programs for x86 and x86-64: the numbers and structures of OpenBSD
 * 7.8 and 8.0 over the code shared with FreeBSD and NetBSD (files, threads,
 * time). Included by xxemul_linux.c after xxemul_netbsd.inc.
 *
 * What differs: 32-bit signal sets that are passed by value, threads made by
 * __tfork that wait in __thrsleep or futex, a linker that writes its tables
 * through kbind, and handlers that return through code the kernel provides.
 *
 * What only restricts a program (pledge, unveil, pinsyscalls, mimmutable) is
 * accepted and has no effect. fork and wait are in xxemul_bsd_processes.inc. */

#define OPENBSD_SIGNALS 33u
#define OPENBSD_NEVER (UINT64_C(1) << 8 | UINT64_C(1) << 16) /* KILL and STOP are never blocked */

static unsigned openbsd_errno(unsigned number)
{
    switch (number) {
        case 71: return 95;  /* EPROTO */
        case 75: return 87;  /* EOVERFLOW */
        case 125: return 88; /* ECANCELED */
        default: return freebsd_errno(number);
    }
}

static uint64_t openbsd_stat(xxemul_linux_process *process, uint64_t address, uint64_t size, unsigned mode, uint64_t inode)
{
    uint8_t data[128];
    const int wide = process->is_64;
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, mode, 4);
    linux_put_value(process, data, 4, 1, 4);
    linux_put_value(process, data, 8, inode, 8);
    linux_put_value(process, data, 16, 1, 4);
    linux_put_value(process, data, 20, 1000, 4);
    linux_put_value(process, data, 24, 1000, 4);
    linux_put_value(process, data, wide ? 80 : 68, size, 8);
    linux_put_value(process, data, wide ? 88 : 76, (size + 511u) / 512u, 8);
    linux_put_value(process, data, wide ? 96 : 84, 4096, 4);
    return linux_guest_write(process, address, data, wide ? 128u : 108u) ? 0 : linux_error(LINUX_EFAULT);
}

static uint64_t openbsd_statfs(xxemul_linux_process *process, uint64_t address)
{
    uint8_t data[568];
    const unsigned at = process->is_64 ? 16u : 12u, names = at + 104u;
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, 0x1000, 4); /* MNT_LOCAL */
    linux_put_value(process, data, 4, 4096, 4);
    linux_put_value(process, data, 8, 4096, 4);
    linux_put_value(process, data, at, 1u << 20, 8);
    linux_put_value(process, data, at + 8u, 1u << 19, 8);
    linux_put_value(process, data, at + 16u, 1u << 19, 8);
    linux_put_value(process, data, at + 24u, 1u << 20, 8);
    linux_put_value(process, data, at + 32u, 1u << 19, 8);
    linux_put_value(process, data, at + 40u, 1u << 19, 8);
    linux_put_value(process, data, at + 80u, 1, 4);
    linux_put_value(process, data, at + 88u, 255, 4);
    memcpy(data + names, "ffs", 3u);
    memcpy(data + names + 16u, "/", 1u);
    memcpy(data + names + 106u, "/dev/wd0a", 9u);
    memcpy(data + names + 196u, "/dev/wd0a", 9u);
    return linux_guest_write(process, address, data, process->is_64 ? 568u : 564u) ? 0 : linux_error(LINUX_EFAULT);
}

static int openbsd_clock(uint64_t id) /* as freebsd_clock; above the low bits there may be a thread */
{
    id = (uint32_t)id;
    if (id == 0) return 1;
    return (id >= 2u && id <= 6u) || (id >> 12 && ((id & 0xfffu) == 2u || (id & 0xfffu) == 4u)) ? 0 : -1;
}

/* ---- signals -------------------------------------------------------------- */

static const uint8_t openbsd_registers64[15] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_R8, XXEMUL_X86_R9, XXEMUL_X86_R10,
                                                XXEMUL_X86_R11, XXEMUL_X86_R12, XXEMUL_X86_R13, XXEMUL_X86_R14, XXEMUL_X86_R15, XXEMUL_X86_RBP, XXEMUL_X86_RBX,
                                                XXEMUL_X86_RAX};
static const uint8_t openbsd_registers32[7] = {XXEMUL_X86_RDI, XXEMUL_X86_RSI, XXEMUL_X86_RBP, XXEMUL_X86_RBX, XXEMUL_X86_RDX, XXEMUL_X86_RCX, XXEMUL_X86_RAX}; /* from slot 4 on */

/* The code a handler returns to: sigreturn(the sigcontext). It lies above the first strings on the stack. */
static uint64_t openbsd_trampoline(const xxemul_linux_process *process)
{
    return process->emulator->region_address + process->emulator->region_size - 0x80u;
}

static int openbsd_put_trampoline(xxemul_linux_process *process)
{
    static const uint8_t code64[] = {0x48, 0x89, 0xe7,             /* mov %rsp,%rdi */
                                     0xb8, 0x67, 0x00, 0x00, 0x00, /* mov $103,%eax */
                                     0x0f, 0x05, 0xf4};            /* syscall; hlt */
    static const uint8_t code32[] = {0x8d, 0x44, 0x24, 0x10,       /* lea 16(%esp),%eax: the context, above the arguments the handler may have changed */
                                     0x50, 0x50,                   /* push %eax: it, and something in place of a return address */
                                     0xb8, 0x67, 0x00, 0x00, 0x00, /* mov $103,%eax */
                                     0xcd, 0x80, 0xf4};            /* int $0x80; hlt */
    return linux_guest_write(process, openbsd_trampoline(process), process->is_64 ? code64 : code32, process->is_64 ? sizeof(code64) : sizeof(code32));
}

/* Before the first instruction: that code, and random bytes where the program asks for them. */
static int openbsd_start(xxemul_linux_process *process, uint64_t load_bias)
{
    const int wide = process->is_64;
    const unsigned width = wide ? 8u : 4u, entry_size = wide ? 56u : 32u;
    const uint8_t *image = process->self_data;
    const uint64_t table = linux_load_value(process, image + (wide ? 32 : 28), width), count = linux_load_value(process, image + (wide ? 56 : 44), 2);
    uint64_t i, k;
    if (table > process->self_size || count > (process->self_size - table) / entry_size) return 0;
    for (i = 0; i < count; ++i) {
        const uint8_t *p = image + (size_t)(table + i * entry_size);
        const uint64_t address = load_bias + linux_load_value(process, p + (wide ? 16 : 8), width), size = linux_load_value(process, p + (wide ? 40 : 20), width);
        if (linux_load_value(process, p, 4) != UINT64_C(0x65a3dbe6)) continue; /* PT_OPENBSD_RANDOMIZE */
        if (size > 65536u) return 0;
        for (k = 0; k < size; ++k)
            if (!linux_guest_store(process, address + k, 1u, freebsd_random(process) >> 56)) return 0;
    }
    return openbsd_put_trampoline(process);
}

static void openbsd_deliver(xxemul_linux_process *process, unsigned sig, uint64_t resume, unsigned code, uint64_t fault)
{
    xxemul *e = process->emulator;
    uint64_t *g = e->x86.gpr;
    freebsd_thread *self = freebsd_self(process);
    const int wide = process->is_64;
    const uint64_t handler = process->sigaction_table[sig].handler, flags = process->sigaction_table[sig].flags;
    const uint64_t limit = wide ? UINT64_MAX : UINT32_MAX, sp = g[XXEMUL_X86_RSP] & limit;
    const int alternate = (flags & 1u) && self->alt_size && (sp <= self->alt_stack || sp - self->alt_stack > self->alt_size); /* SA_ONSTACK */
    const uint64_t top = alternate ? self->alt_stack + self->alt_size : sp - (wide ? 128u : 0u);
    /* From the bottom: return address, on i386 the arguments, the context, siginfo_t, the FPU state. */
    const unsigned head = wide ? 0u : 16u, info_at = head + 240u, fx_at = info_at + 144u;
    const uint64_t base = ((top - 0x400u) & ~UINT64_C(15)) & limit, context = base + head, info = base + info_at, fx = base + fx_at;
    const uint64_t mask = self->mask_saved ? self->saved_mask : self->sigmask;
    uint8_t data[16u + 240u + 144u + 512u];
    unsigned i;
    memset(data, 0, sizeof(data));
    if (wide) {
        for (i = 0; i < 15u; ++i) linux_put_value(process, data, i * 8u, g[openbsd_registers64[i]], 8);
        linux_put_value(process, data, 20u * 8u, sig == 11u ? 6u : 0u, 8); /* trapno: a page fault or nothing */
        linux_put_value(process, data, 19u * 8u, sig == 11u ? 6u : 0u, 8);
        linux_put_value(process, data, 21u * 8u, resume, 8);
        linux_put_value(process, data, 22u * 8u, e->x86.segment[XXEMUL_X86_CS], 8);
        linux_put_value(process, data, 23u * 8u, e->x86.flags, 8);
        linux_put_value(process, data, 24u * 8u, sp, 8);
        linux_put_value(process, data, 25u * 8u, e->x86.segment[XXEMUL_X86_SS], 8);
        linux_put_value(process, data, 26u * 8u, fx, 8);
        linux_put_value(process, data, 220u, mask, 4);
    } else {
        static const uint8_t segments[4] = {XXEMUL_X86_GS, XXEMUL_X86_FS, XXEMUL_X86_ES, XXEMUL_X86_DS};
        linux_put_value(process, data, 0, sig, 4);
        linux_put_value(process, data, 4, flags & 0x40u ? info : 0u, 4); /* SA_SIGINFO */
        linux_put_value(process, data, 8, context, 4);
        linux_put_value(process, data, 12, handler, 4);
        for (i = 0; i < 4u; ++i) linux_put_value(process, data, head + i * 4u, e->x86.segment[segments[i]], 4);
        for (i = 0; i < 7u; ++i) linux_put_value(process, data, head + 16u + i * 4u, g[openbsd_registers32[i]], 4);
        linux_put_value(process, data, head + 44u, resume, 4);
        linux_put_value(process, data, head + 48u, e->x86.segment[XXEMUL_X86_CS], 4);
        linux_put_value(process, data, head + 52u, e->x86.flags, 4);
        linux_put_value(process, data, head + 56u, sp, 4);
        linux_put_value(process, data, head + 60u, e->x86.segment[XXEMUL_X86_SS], 4);
        linux_put_value(process, data, head + 68u, mask, 4);
        linux_put_value(process, data, head + 72u, sig == 11u ? 6u : 0u, 4);
        linux_put_value(process, data, head + 80u, fx, 4);
    }
    linux_put_value(process, data, info_at, sig, 4);
    if (code != 0x10007u) linux_put_value(process, data, info_at + 4u, code, 4); /* else SI_USER, 0 */
    if (sig == 11u && code != 0x10007u) linux_put_value(process, data, info_at + (wide ? 16u : 12u), fault, wide ? 8 : 4);
    else {
        linux_put_value(process, data, info_at + (wide ? 16u : 12u), 1000, 4);
        linux_put_value(process, data, info_at + (wide ? 20u : 16u), 1000, 4);
    }
    (void)xxemul_get_x86_fxsave(e, data + fx_at);
    if (!linux_guest_write(process, base, data, fx_at + 512u) || !linux_guest_store(process, base - (wide ? 8u : 4u), wide ? 8u : 4u, openbsd_trampoline(process))) {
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
    g[XXEMUL_X86_RSP] = base - (wide ? 8u : 4u);
    if (wide) {
        g[XXEMUL_X86_RAX] = handler;
        g[XXEMUL_X86_RDI] = sig;
        g[XXEMUL_X86_RSI] = flags & 0x40u ? info : 0u;
        g[XXEMUL_X86_RDX] = context;
    }
    e->x86.flags &= ~UINT64_C(0x400); /* DF */
    e->x86.ip = handler;
    e->dos_context_transfer = 1u;
}

static uint64_t openbsd_sigreturn(xxemul_linux_process *process, uint64_t address)
{
    const uint64_t keep = UINT64_C(0xcd5); /* the arithmetic flags and DF: a program cannot change the others */
    xxemul_x86_state *x = &process->emulator->x86;
    const int wide = process->is_64;
    const unsigned size = wide ? 232u : 84u;
    uint8_t data[232], fx[512];
    uint64_t state;
    unsigned i;
    if (!linux_guest_read(process, address, data, size)) return linux_error(LINUX_EFAULT);
    state = linux_load_value(process, data + (wide ? 208 : 80), wide ? 8 : 4);
    if (state && !linux_guest_read(process, state, fx, sizeof(fx))) return linux_error(LINUX_EFAULT);
    if (wide) {
        for (i = 0; i < 15u; ++i) x->gpr[openbsd_registers64[i]] = linux_load_value(process, data + i * 8u, 8);
        x->ip = linux_load_value(process, data + 21u * 8u, 8);
        x->flags = (x->flags & ~keep) | (linux_load_value(process, data + 23u * 8u, 8) & keep);
        x->gpr[XXEMUL_X86_RSP] = linux_load_value(process, data + 24u * 8u, 8);
    } else {
        for (i = 0; i < 7u; ++i) x->gpr[openbsd_registers32[i]] = linux_load_value(process, data + 16u + i * 4u, 4);
        x->ip = linux_load_value(process, data + 44, 4);
        x->flags = (x->flags & ~keep) | (linux_load_value(process, data + 52, 4) & keep);
        x->gpr[XXEMUL_X86_RSP] = linux_load_value(process, data + 56, 4);
    }
#if XXEMUL_ENABLE_X86
    if (state) (void)xxemul_windows_fxrstor(process->emulator, fx);
#endif
    freebsd_self(process)->sigmask = linux_load_value(process, data + (wide ? 220 : 68), 4) & ~OPENBSD_NEVER;
    process->emulator->dos_context_transfer = 1u;
    process->signal_return = 1; /* the registers are complete */
    return 0;
}

static uint64_t openbsd_sigaction(xxemul_linux_process *process, const uint64_t *args)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const uint64_t sig = (uint32_t)args[0];
    uint64_t handler = 0, mask = 0, flags = 0;
    if (sig < 1u || sig >= OPENBSD_SIGNALS || (args[1] && (sig == 9u || sig == 17u))) return linux_error(LINUX_EINVAL);
    if (args[1] && (!linux_guest_value(process, args[1], width, &handler) || !linux_guest_value(process, args[1] + width, 4u, &mask) ||
                    !linux_guest_value(process, args[1] + width + 4u, 4u, &flags))) return linux_error(LINUX_EFAULT);
    if (args[2] && (!linux_guest_store(process, args[2], width, process->sigaction_table[sig].handler) ||
                    !linux_guest_store(process, args[2] + width, 4u, process->sigaction_table[sig].mask) ||
                    !linux_guest_store(process, args[2] + width + 4u, 4u, process->sigaction_table[sig].flags))) return linux_error(LINUX_EFAULT);
    if (!args[1]) return 0;
    process->sigaction_table[sig].handler = handler;
    process->sigaction_table[sig].flags = flags;
    process->sigaction_table[sig].mask = mask & ~OPENBSD_NEVER;
    return 0;
}

/* ---- threads -------------------------------------------------------------- */

/* __tfork(TCB, where to put the thread's number, stack): the new thread returns 0 from the same call. */
static uint64_t openbsd_tfork(xxemul_linux_process *process, uint64_t parameter, uint64_t size)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    freebsd_thread *thread = NULL;
    uint64_t field[3];
    unsigned i;
    if (size != 3u * width) return linux_error(LINUX_EINVAL);
    for (i = 0; i < 3u; ++i)
        if (!linux_guest_value(process, parameter + (uint64_t)i * width, width, &field[i])) return linux_error(LINUX_EFAULT);
    if (process->is_64 && field[0] >= UINT64_C(0x800000000000)) return linux_error(LINUX_EINVAL);
    for (i = 0; i < BSD_MAX_THREADS && thread == NULL; ++i)
        if (!process->threads[i].state) thread = &process->threads[i];
    if (thread == NULL) return linux_error(BSD_EAGAIN);
    if (field[1] && !linux_guest_store(process, field[1], 4u, process->thread_next_tid)) return linux_error(LINUX_EFAULT);
    memset(thread, 0, sizeof(*thread));
    freebsd_context_save(process, thread);
    thread->x86.ip = netbsd_resume(process);
    thread->x86.gpr[XXEMUL_X86_RAX] = 0;
    thread->x86.flags &= ~UINT64_C(1);
    if (field[2]) thread->x86.gpr[XXEMUL_X86_RSP] = field[2];
    *(process->is_64 ? &thread->fs_base : &thread->gs_base) = field[0];
    if (!process->is_64) thread->x86.segment[XXEMUL_X86_GS] = 0x1bu;
    thread->sigmask = freebsd_self(process)->sigmask;
    thread->tid = process->thread_next_tid++;
    thread->deadline = BSD_FOREVER;
    thread->state = BSD_THREAD_READY;
    return thread->tid;
}

/* What __thrsleep waits for is any number, apart from the futexes and the waits inside other calls. */
#define OPENBSD_THREAD_CHANNEL(id) ((id) | UINT64_C(1) << 63)

/* __thrsleep(what for, clock, until, a lock to open, abort flag): the result is the error itself. */
static uint64_t openbsd_thrsleep(xxemul_linux_process *process, const uint64_t *args)
{
    freebsd_thread *self = freebsd_self(process);
    uint64_t deadline = BSD_FOREVER, value;
    if (!args[0]) return LINUX_EINVAL;
    if (args[2]) {
        const int clock = openbsd_clock(args[1]);
        if (clock < 0) return LINUX_EINVAL;
        value = netbsd_deadline(process, args[2], clock, 1, &deadline);
        if (value) return 0u - value;
    }
    if (args[3] && !linux_guest_store(process, args[3], 4u, 0)) return LINUX_EFAULT; /* _ATOMIC_LOCK_UNLOCKED */
    if (deadline <= freebsd_now(process)) return openbsd_errno(BSD_EAGAIN);
    if (args[4]) {
        if (!linux_guest_value(process, args[4], 4u, &value)) return LINUX_EFAULT;
        if (value) return BSD_EINTR;
    }
    self->plain_error = 1;
    return freebsd_wait(process, OPENBSD_THREAD_CHANNEL(args[0]), deadline, BSD_EAGAIN, 0);
}

/* __thrsigdivert(set, siginfo_t, timeout), which is sigwait: returns the signal's number. */
static uint64_t openbsd_sigwait(xxemul_linux_process *process, const uint64_t *args)
{
    freebsd_thread *self = freebsd_self(process);
    const uint64_t set = ((uint32_t)args[0] & ~OPENBSD_NEVER) << 1;
    uint64_t deadline, found, error = netbsd_deadline(process, args[2], 0, 0, &deadline);
    unsigned sig;
    if (error) return error;
    deadline = freebsd_deadline(process, deadline);
    found = (self->pending | process->bsd_pending) & set;
    if (found) {
        uint8_t info[136] = {0};
        for (sig = 1; !(found >> sig & 1u); ++sig) {}
        if (self->pending >> sig & 1u) self->pending &= ~(UINT64_C(1) << sig);
        else process->bsd_pending &= ~(UINT64_C(1) << sig);
        linux_put_value(process, info, 0, sig, 4);
        if (args[1] && !linux_guest_write(process, args[1], info, process->is_64 ? 136u : 128u)) return linux_error(LINUX_EFAULT);
        return sig;
    }
    if (deadline <= freebsd_now(process)) return linux_error(BSD_EAGAIN);
    self->sigwait = set;
    return freebsd_wait(process, BSD_SLEEP_CHANNEL, deadline, BSD_EAGAIN, 1);
}

static uint64_t openbsd_futex(xxemul_linux_process *process, const uint64_t *args)
{
    uint64_t word, deadline, error, count, moved = 0;
    unsigned i;
    if (args[1] & ~UINT64_C(0x83)) return linux_error(LINUX_ENOSYS);
    if (args[0] < LINUX_PAGE || ((args[1] & 0x7fu) == 3u && args[4] < LINUX_PAGE)) return linux_error(LINUX_EFAULT); /* the numbers of other waits */
    switch (args[1] & 0x7fu) {
        case 1: /* WAIT */
            if (!linux_guest_value(process, args[0], 4u, &word)) return linux_error(LINUX_EFAULT);
            if (word != (uint32_t)args[2]) return linux_error(BSD_EAGAIN);
            error = netbsd_deadline(process, args[3], 0, 0, &deadline);
            return error ? error : freebsd_wait(process, args[0], deadline, BSD_ETIMEDOUT, 0);
        case 2: return freebsd_wake(process, args[0], (uint32_t)args[2]);
        case 3: /* REQUEUE: the fourth argument is a number */
            count = freebsd_wake(process, args[0], (uint32_t)args[2]);
            for (i = 0; i < BSD_MAX_THREADS && moved < (uint32_t)args[3]; ++i)
                if (process->threads[i].state == BSD_THREAD_WAITING && process->threads[i].channel == args[0]) process->threads[i].channel = args[4], ++moved;
            return count + moved;
        default: return linux_error(LINUX_ENOSYS);
    }
}

/* ---- sysctl --------------------------------------------------------------- */

/* i int, q 64-bit, s string */
static const netbsd_node openbsd_nodes[] = {
    {1, 1, 's', "ostype", "OpenBSD", 0}, {1, 2, 's', "osrelease", "8.0", 0}, {1, 3, 'i', "osrevision", NULL, 202610},
    {1, 4, 's', "version", "OpenBSD 8.0 (GENERIC) #0\n", 0}, {1, 5, 'i', "maxvnodes", NULL, 1024}, {1, 6, 'i', "maxproc", NULL, 1310},
    {1, 7, 'i', "maxfiles", NULL, LINUX_MAX_FDS}, {1, 8, 'i', "argmax", NULL, 524288}, {1, 9, 'i', "securelevel", NULL, 1}, {1, 10, 's', "hostname", "localhost", 0},
    {1, 11, 'i', "hostid", NULL, 0}, {1, 17, 'i', "posix1version", NULL, 200809}, {1, 18, 'i', "ngroups", NULL, 16}, {1, 19, 'i', "job_control", NULL, 1},
    {1, 20, 'i', "saved_ids", NULL, 1}, {1, 22, 's', "domainname", "", 0}, {1, 23, 'i', "maxpartitions", NULL, 16}, {1, 24, 'i', "rawpartition", NULL, 2},
    {1, 25, 'i', "maxthread", NULL, BSD_MAX_THREADS}, {1, 26, 'i', "nthreads", NULL, 1}, {1, 27, 's', "osversion", "GENERIC#0", 0}, {1, 28, 'i', "somaxconn", NULL, 128},
    {1, 29, 'i', "sominconn", NULL, 80}, {1, 32, 'i', "nosuidcoredump", NULL, 1}, {1, 33, 'i', "fsync", NULL, 1}, {1, 34, 'i', "sysvmsg", NULL, 0},
    {1, 35, 'i', "sysvsem", NULL, 0}, {1, 36, 'i', "sysvshm", NULL, 0}, {1, 45, 'i', "ccpu", NULL, 1948}, {1, 46, 'i', "fscale", NULL, 2048},
    {1, 47, 'i', "nprocs", NULL, 1}, {1, 56, 'i', "nfiles", NULL, 3}, {1, 74, 'i', "wxabort", NULL, 0}, {1, 88, 'i', "utc_offset", NULL, 0},
    {2, 7, 'i', "anonmin", NULL, 10}, {2, 8, 'i', "vtextmin", NULL, 5}, {2, 9, 'i', "vnodemin", NULL, 10}, {2, 10, 'i', "maxslp", NULL, 20},
    {2, 11, 'i', "uspace", NULL, 24576}, {2, 12, 's', "malloc_conf", "", 0},
    {6, 1, 's', "machine", NULL, 0}, {6, 2, 's', "model", "xxemul", 0}, {6, 3, 'i', "ncpu", NULL, 1}, {6, 4, 'i', "byteorder", NULL, 1234},
    {6, 5, 'i', "physmem", NULL, 0x40000000}, {6, 6, 'i', "usermem", NULL, 0x3c000000}, {6, 7, 'i', "pagesize", NULL, 4096}, {6, 8, 's', "disknames", "", 0},
    {6, 10, 'i', "diskcount", NULL, 0}, {6, 14, 's', "vendor", "xxemul", 0}, {6, 15, 's', "product", "xxemul", 0}, {6, 19, 'q', "physmem", NULL, 0x40000000},
    {6, 20, 'q', "usermem", NULL, 0x3c000000}, {6, 21, 'i', "ncpufound", NULL, 1}, {6, 24, 'i', "smt", NULL, 0}, {6, 25, 'i', "ncpuonline", NULL, 1}, {6, 26, 'i', "power", NULL, 1}};

static uint64_t openbsd_sysctl(xxemul_linux_process *process, const uint64_t *args)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const uint64_t count = args[1], old = args[2], old_size = args[3];
    uint64_t room = 0, length = 0, value;
    const char *text = NULL;
    uint8_t data[256];
    int32_t id[2] = {0, 0};
    size_t i;
    if (count < 2u || count > 12u) return linux_error(LINUX_EINVAL);
    memset(data, 0, sizeof(data));
    for (i = 0; i < 2u; ++i) {
        if (!linux_guest_value(process, args[0] + i * 4u, 4u, &value)) return linux_error(LINUX_EFAULT);
        id[i] = (int32_t)(uint32_t)value;
    }
    if (old_size && !linux_guest_value(process, old_size, width, &room)) return linux_error(LINUX_EFAULT);
    if (args[4]) return linux_error(LINUX_EPERM);
    if (count != 2u) return linux_error(95);
    if (id[0] == 1 && id[1] == 21) { /* boottime */
        linux_put_value(process, data, 0, freebsd_epoch(process), 8);
        length = process->is_64 ? 16u : 12u;
    } else if (id[0] == 1 && id[1] == 12) { /* struct clockinfo: hz, tick, stathz, profhz */
        static const uint16_t clock[4] = {100, 10000, 100, 1000};
        for (i = 0; i < 4u; ++i) linux_put_value(process, data, i * 4u, clock[i], 4);
        length = 16u;
    } else if (id[0] == 2 && id[1] == 2) { /* loadavg: nothing else runs */
        linux_put_value(process, data, process->is_64 ? 16 : 12, 2048, width);
        length = process->is_64 ? 24u : 16u;
    } else if (id[0] == 2 && id[1] == 3) { /* psstrings */
        linux_put_value(process, data, 0, process->emulator->region_address + process->emulator->region_size - 0xc0u, width);
        length = width;
    } else {
        const netbsd_node *node = NULL;
        for (i = 0; i < sizeof(openbsd_nodes) / sizeof(openbsd_nodes[0]) && node == NULL; ++i)
            if (openbsd_nodes[i].parent == id[0] && openbsd_nodes[i].number == id[1]) node = &openbsd_nodes[i];
        if (node == NULL) return linux_error(95);
        text = id[0] == 6 && id[1] == 1 ? (process->is_64 ? "amd64" : "i386") : node->text;
        if (text != NULL) {
            length = strlen(text) + 1u;
            memcpy(data, text, (size_t)length);
        } else {
            length = node->type == 'q' ? 8u : 4u;
            linux_put_value(process, data, 0, (uint64_t)node->value, (unsigned)length);
        }
    }
    if (old && room && !linux_guest_write(process, old, data, (size_t)(room < length ? room : length))) return linux_error(LINUX_EFAULT);
    if (old_size && !linux_guest_store(process, old_size, width, old && room < length ? room : length)) return linux_error(LINUX_EFAULT);
    return old && room < length ? linux_error(LINUX_ENOMEM) : 0;
}

/* ---- files and memory ----------------------------------------------------- */

static uint64_t openbsd_open(xxemul_linux_process *process, uint64_t directory, uint64_t path, uint64_t flags)
{
    /* The low bits and DIRECTORY are FreeBSD's; locks and ASYNC change nothing. */
    const uint64_t terminal = bsd_open_terminal(process, path);
    const uint64_t fd = terminal ? terminal - 1u : freebsd_open(process, directory, path, flags & 0x20f8fu);
    if (fd < LINUX_MAX_FDS) process->fd_cloexec[fd] = (uint8_t)bsd_cloexec(process, flags);
    return fd;
}

/* The dynamic linker gives back parts of its mappings and asks for those addresses again. */
static uint64_t openbsd_munmap(xxemul_linux_process *process, uint64_t address, uint64_t size)
{
    const uint64_t start = address & ~(uint64_t)(LINUX_PAGE - 1u);
    uint64_t end;
    int i, k;
    if (!size || address > UINT64_MAX - LINUX_PAGE || size > UINT64_MAX - LINUX_PAGE - address) return linux_error(LINUX_EINVAL);
    end = linux_align_up(address + size, LINUX_PAGE);
    for (i = 0; i < process->map_limit; ++i) {
        linux_map *map = &process->maps[i];
        const uint64_t last = map->base + map->size;
        if (!map->used || map->base >= end || last <= start || (map->base >= start && last <= end)) continue; /* the whole ones below */
        if (map->base < start && last > end) { /* a hole: what is above it becomes a mapping of its own */
            uint8_t *data;
            for (k = 0; k < LINUX_MAX_MAPS && process->maps[k].used; ++k) {}
            if (k == LINUX_MAX_MAPS) return linux_error(LINUX_ENOMEM);
            data = (uint8_t *)malloc((size_t)(last - end));
            if (data == NULL) return linux_error(LINUX_ENOMEM);
            memcpy(data, map->data + (end - map->base), (size_t)(last - end));
            process->maps[k] = *map;
            process->maps[k].data = data;
            process->maps[k].base = end;
            process->maps[k].size = last - end;
            process->maps[k].file_offset += end - map->base;
            if (k >= process->map_limit) process->map_limit = k + 1;
            map->size = start - map->base;
        } else if (map->base < start) map->size = start - map->base;
        else {
            memmove(map->data, map->data + (end - map->base), (size_t)(last - end));
            map->file_offset += end - map->base;
            map->base = end;
            map->size = last - end;
        }
    }
    return linux_munmap(process, start, end - start);
}

static int openbsd_range_free(const xxemul_linux_process *process, uint64_t address, uint64_t size)
{
    const uint64_t start = process->emulator->region_address, end = start + process->emulator->region_size;
    int i;
    if (address < end && start < address + size) return 0;
    for (i = 0; i < process->map_limit; ++i)
        if (process->maps[i].used && address < process->maps[i].base + process->maps[i].size && process->maps[i].base < address + size) return 0;
    return 1;
}

static uint64_t openbsd_mmap(xxemul_linux_process *process, const uint64_t *args)
{
    /* A file position inside a page: the pages around it, and the address of that position. */
    const uint64_t inside = args[3] & 0x1000u ? 0u : args[5] & (LINUX_PAGE - 1u);
    uint64_t call[5], result;
    memcpy(call, args, sizeof(call));
    if (args[2] & ~UINT64_C(7) || !args[1] || args[1] > UINT64_MAX - LINUX_PAGE) return linux_error(LINUX_EINVAL);
    if (args[3] & 0x810u) call[0] -= inside;
    call[1] += inside;
    call[3] = args[3] & 0x1013u;
    if (args[3] & 0x800u) { /* __MAP_NOREPLACE */
        if (call[1] > UINT64_MAX - call[0] || !openbsd_range_free(process, call[0], call[1])) return linux_error(LINUX_ENOMEM);
        call[3] |= 0x10u;
    }
    if (args[3] & 0x1000u) {
        call[4] = UINT32_MAX;
        return freebsd_mmap(process, call, 0);
    }
    if (!(call[3] & 3u)) call[3] |= 2u;
    result = freebsd_mmap(process, call, args[5] - inside);
    return result >= (uint64_t)-(int64_t)4095 ? result : result + inside;
}

/* mquery: where mmap would put it. */
static uint64_t openbsd_mquery(xxemul_linux_process *process, const uint64_t *args)
{
    const uint64_t next = process->next_map;
    uint64_t size, result;
    if (!args[1] || args[1] > LINUX_MAX_FILE) return linux_error(args[1] ? LINUX_ENOMEM : LINUX_EINVAL);
    size = linux_align_up(args[1], LINUX_PAGE);
    if (args[3] & 0x10u) {
        if (args[0] & (LINUX_PAGE - 1u)) return linux_error(LINUX_EINVAL);
        return args[0] && args[0] <= (process->is_64 ? UINT64_C(0x7f0000000000) : UINT64_C(0xf0000000)) - size && openbsd_range_free(process, args[0], size)
                   ? args[0] : linux_error(LINUX_ENOMEM);
    }
    result = linux_mmap(process, args[0], size, 0x22u, -1, 0);
    if (result < (uint64_t)-(int64_t)4095) (void)linux_munmap(process, result, size);
    process->next_map = next;
    return result;
}

/* kbind: the linker's way to write to its tables. One or two pairs of address and size, then what to write. */
static uint64_t openbsd_kbind(xxemul_linux_process *process, uint64_t parameter, uint64_t size)
{
    const unsigned width = process->is_64 ? 8u : 4u, pair = 2u * width;
    uint8_t data[128];
    uint64_t at[2], length[2], left = size, from;
    unsigned i, count = 0;
    if (!parameter) return 0;
    if (size < pair || size > sizeof(data)) return linux_error(LINUX_EINVAL);
    if (!linux_guest_read(process, parameter, data, (size_t)size)) return linux_error(LINUX_EFAULT);
    while (left) {
        if (count == 2u || left < pair || (count + 1u) * pair > size) return linux_error(LINUX_EINVAL);
        at[count] = linux_load_value(process, data + count * pair, width);
        length[count] = linux_load_value(process, data + count * pair + width, width);
        if (!length[count] || length[count] > left - pair) return linux_error(LINUX_EINVAL);
        left -= pair + length[count++];
    }
    from = (uint64_t)count * pair;
    for (i = 0; i < count; from += length[i++])
        if (!linux_guest_write(process, at[i], data + from, (size_t)length[i])) return linux_error(LINUX_EFAULT);
    return 0;
}

static uint64_t openbsd_fcntl(xxemul_linux_process *process, int fd, uint64_t command, uint64_t argument)
{
    if (linux_fd(process, fd) == NULL && linux_stdio(process, fd) < 0) return linux_error(LINUX_EBADF);
    switch (command) {
        case 7: return freebsd_fcntl(process, fd, 11, argument);
        case 8: case 9: return 0; /* locks: nobody else is there */
        case 10: case 12: return freebsd_fcntl(process, fd, 17, argument);
        case 11: return linux_stdio(process, fd) >= 0 && xxemul_console_interactive(process->emulator) ? 1u : linux_error(LINUX_ENOTTY);
        default: return command <= 6u ? freebsd_fcntl(process, fd, command, argument) : linux_error(LINUX_EINVAL);
    }
}

/* preadv and pwritev: from a position, which the descriptor keeps. */
static uint64_t openbsd_vector_at(xxemul_linux_process *process, int fd, const uint64_t *args, int writing)
{
    linux_file *file = linux_fd(process, fd);
    uint64_t kept, result;
    if (file == NULL || !file->open) return linux_error(linux_stdio(process, fd) >= 0 ? 29 : LINUX_EBADF); /* ESPIPE */
    if (args[3] > INT64_MAX) return linux_error(LINUX_EINVAL);
    kept = file->offset;
    file->offset = args[3];
    result = writing ? linux_writev(process, fd, args[1], args[2]) : linux_readv(process, fd, args[1], args[2]);
    file->offset = kept;
    return result;
}

static uint64_t openbsd_realpath(xxemul_linux_process *process, uint64_t name, uint64_t result)
{
    uint64_t call[2] = {name, 0}, error = freebsd_extra(process, 33, call); /* is it there? */
    char path[1024], full[1024];
    if (error) return error;
    error = freebsd_path_at(process, (uint32_t)-100, name, path, sizeof(path));
    if (error) return error;
    if (!freebsd_full_path(process, NULL, path, full, sizeof(full))) return linux_error(36);
    if (!full[0]) memcpy(full, "/", 2u);
    return linux_guest_write(process, result, full, strlen(full) + 1u) ? 0 : linux_error(LINUX_EFAULT);
}

/* ---- the calls ------------------------------------------------------------ */

static const netbsd_call openbsd_calls[] = {
    {1, 0, "w"}, {2, 0, ""}, {3, 0, "www"}, {4, 0, "www"}, {5, 0, "www"}, {6, 0, "w"}, {7, 0, "ww"}, {8, 0, "ww"}, {9, 0, ""}, {10, 10, "w"}, {11, 0, "wwww"},
    {12, 12, "w"}, {13, 13, "w"}, {14, 0, ""}, {15, 15, "ww"}, {16, 16, "www"}, {17, 0, ""}, {18, 0, ""}, {19, 0, "ww"}, {20, 0, ""}, {23, 0, ""},
    {24, 24, ""}, {25, 25, ""}, {29, 0, "wwwwww"}, {30, 0, "www"}, {31, 0, "www"}, {32, 0, "www"}, {33, 33, "ww"}, {34, 0, ""}, {35, 0, ""}, {36, 0, ""},
    {38, 0, "ww"}, {39, 0, ""}, {40, 0, "ww"}, {41, 41, "w"}, {42, 0, "wwww"}, {43, 43, ""}, {46, 0, "www"}, {47, 47, ""}, {48, 0, "ww"}, {49, 0, "wwwwwq"},
    {52, 0, ""}, {53, 0, "ww"}, {54, 0, "www"}, {57, 0, ""}, {58, 58, "www"}, {59, 0, "www"}, {60, 60, "w"}, {62, 0, "wwww"}, {63, 0, "ww"}, {64, 0, "ww"},
    {66, 0, ""}, {67, 0, "ww"}, {69, 0, "www"}, {70, 0, "ww"}, {71, 0, "wwwww"}, {72, 0, "wwwwww"}, {73, 0, "ww"}, {74, 0, "www"}, {75, 75, "www"}, {76, 138, "ww"},
    {77, 206, "ww"}, {78, 0, "wwwwwq"}, {79, 0, "ww"}, {80, 0, ""}, {81, 0, ""}, {82, 0, "ww"}, {83, 0, "wwwww"}, {84, 547, "wwww"}, {85, 546, "ww"}, {86, 0, "wwq"},
    {87, 0, "ww"}, {89, 0, "ww"}, {90, 90, "ww"}, {91, 240, "ww"}, {92, 0, "www"}, {93, 0, "wwww"}, {94, 0, "wwwww"}, {95, 95, "w"}, {96, 0, ""}, {97, 0, "www"},
    {98, 0, "www"}, {99, 0, "www"}, {100, 0, ""}, {101, 542, "ww"}, {102, 0, "www"}, {103, 0, "w"}, {104, 0, "www"}, {105, 0, "wwwww"}, {106, 0, "ww"}, {107, 0, ""},
    {108, 0, ""}, {109, 0, "wwww"}, {110, 0, "wwwwww"}, {111, 0, "w"}, {112, 0, ""}, {114, 0, ""}, {115, 0, "ww"}, {118, 0, "wwwww"}, {119, 0, "www"},
    {120, 120, "www"}, {121, 0, "www"}, {122, 0, "ww"}, {123, 123, "www"}, {124, 124, "ww"}, {125, 0, "www"}, {126, 0, ""}, {127, 0, ""}, {128, 128, "ww"}, {131, 0, ""},
    {132, 0, ""}, {133, 0, "wwwwww"}, {134, 0, "ww"}, {136, 136, "ww"}, {137, 137, "w"}, {141, 0, "ww"}, {142, 0, "www"}, {143, 0, ""}, {147, 0, ""}, {158, 0, ""},
    {159, 0, ""}, {165, 0, "ww"}, {166, 0, "wqw"}, {167, 0, "wq"}, {168, 0, "wq"}, {169, 0, "wwwq"}, {170, 0, "wwwq"}, {171, 0, "wwwq"}, {172, 0, "wwwq"},
    {181, 0, ""}, {182, 0, ""}, {183, 0, ""}, {190, 0, "wwww"}, {191, 0, "ww"}, {192, 0, "ww"}, {194, 194, "ww"}, {195, 195, "ww"}, {202, 0, "wwwwww"}, {203, 203, "ww"},
    {204, 204, "ww"}, {207, 0, "w"}, {209, 0, ""}, {250, 250, "www"}, {252, 0, "www"}, {253, 253, ""}, {254, 16, "www"}, {255, 0, "w"}, {256, 65, "www"},
    {263, 542, "w"}, {269, 0, ""}, {270, 0, ""}, {271, 0, ""}, {272, 0, ""}, {281, 0, "www"}, {282, 0, ""}, {283, 0, "www"}, {284, 0, ""}, {287, 509, "w"},
    {288, 53, "ww"}, {298, 331, ""}, {299, 0, ""}, {301, 0, "ww"}, {302, 0, "w"}, {303, 0, "www"}, {304, 0, "ww"}, {310, 0, ""}, {311, 0, ""}, {313, 489, "wwww"}, {314, 490, "wwww"},
    {315, 491, "wwwww"}, {317, 0, ""}, {318, 496, "www"}, {319, 0, ""}, {320, 0, ""}, {321, 0, "wwww"}, {322, 500, "wwww"}, {323, 501, "wwww"}, {324, 0, ""},
    {325, 0, "www"}, {329, 0, "w"}, {330, 0, ""}};

static uint64_t openbsd_dispatch(xxemul_linux_process *process, uint32_t number)
{
    xxemul *cpu = process->emulator;
    freebsd_thread *self = freebsd_self(process), *thread;
    const int wide = process->is_64;
    const uint64_t here = (uint32_t)-100;
    uint64_t *args = process->freebsd_arguments, call[6] = {0}, value, deadline;
    uint64_t *base = wide ? &process->fs_base : &process->gs_base;
    const netbsd_call *entry = NULL;
    unsigned slot = 0, index;
    size_t low = 0, high = sizeof(openbsd_calls) / sizeof(openbsd_calls[0]);
    int fd, got;
    memset(args, 0, sizeof(process->freebsd_arguments));
    self->plain_error = 0;
    self->sigwait = 0;
    if (self->mask_saved) { /* sigsuspend ended without a handler */
        self->sigmask = self->saved_mask;
        self->mask_saved = 0;
    }
    while (low < high) {
        const size_t middle = (low + high) / 2u;
        if (openbsd_calls[middle].number < number) low = middle + 1u;
        else high = middle;
    }
    if (low < sizeof(openbsd_calls) / sizeof(openbsd_calls[0]) && openbsd_calls[low].number == number) entry = &openbsd_calls[low];
    if (entry == NULL) {
        if (process->syscall_stats_enabled) fprintf(stderr, "openbsd: system call %u is not there\n", number);
        return linux_error(LINUX_ENOSYS);
    }
    for (index = 0; entry->args[index]; ++index) {
        const unsigned width = wide || entry->args[index] == 'q' ? 8u : 4u;
        if (wide) args[index] = linux_arg(process, slot);
        else if (!linux_guest_value(process, (uint32_t)cpu->x86.gpr[XXEMUL_X86_RSP] + (slot + 1u) * 4u, width, &args[index])) return linux_error(LINUX_EFAULT);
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
        case 5: case 125: return openbsd_open(process, here, args[0], args[1]); /* open, __pledge_open */
        case 321: return openbsd_open(process, args[0], args[1], args[2]);
        case 6: return linux_close(process, fd);
        case 7:                                           /* getentropy */
            if (args[1] > 256u) return linux_error(LINUX_EIO);
            value = freebsd_extra(process, 563, args);
            return value <= 256u ? 0 : value;
        case 8: return openbsd_tfork(process, args[0], args[1]);
        case 9: case 14: case 57: case 132: case 317: case 319: case 320: case 324: return linux_error(95); /* links and special files */
        case 11: return bsd_wait4(process, args);
        case 17: return linux_error(LINUX_ENOMEM);        /* break */
        case 18:                                          /* getdtablecount */
            for (index = 0, value = 0; index < LINUX_MAX_FDS; ++index) value += process->fd_table[index] >= 0;
            return value;
        case 19: {                                        /* getrusage: nothing is counted */
            uint8_t none[144] = {0};
            return linux_guest_write(process, args[1], none, wide ? 144u : 80u) ? 0 : linux_error(LINUX_EFAULT);
        }
        case 2: return bsd_fork(process, 0);
        case 66: return bsd_fork(process, 1);             /* vfork */
        case 20: return process->pid;
        case 39: return process->parent;
        case 81: return process->group;
        case 82: return bsd_setpgid(process, args[0], args[1]);
        case 122: return bsd_kill(process, args[0], args[1]);
        case 147: return bsd_setsid(process);
        case 207: case 255: return bsd_group_of(process, args[0], number == 255);
        case 23: case 34: case 35: case 36: case 80: case 96: case 100: case 107: case 108: case 112: case 114: case 126: case 127: case 131: case 143:
        case 158: case 159: case 181: case 182: case 183: case 209: case 271: case 272: case 282: case 284: case 310: case 311:
            return 0;                                     /* identities, file flags, sync, priorities, pledge, syslog, unveil, locks, names, pins, routing tables */
        case 29:
            bsd_socket_begin(process);
            return bsd_socket_wait(process, fd, args[3], linux_sys_recvfrom(process, fd, args[1], args[2], args[4], args[5]));
        case 30:
            bsd_socket_begin(process);
            return bsd_socket_wait(process, fd, 0, linux_sys_accept(process, fd, args[1], args[2], 0));
        case 93:
            bsd_socket_begin(process);
            return bsd_socket_wait(process, fd, 0, linux_sys_accept(process, fd, args[1], args[2], args[3] & 0x4000u ? 0x800u : 0u));
        case 31: return linux_sys_getsockname(process, fd, args[1], args[2], 1);
        case 32: return linux_sys_getsockname(process, fd, args[1], args[2], 0);
        case 97: return linux_sys_socket(process, args[0], (args[1] & 0xfu) | (args[1] & 0x4000u ? 0x800u : 0u), args[2]);
        case 98: return linux_sys_connect(process, fd, args[1], args[2]);
        case 104: return linux_sys_bind(process, fd, args[1], args[2]);
        case 105: return linux_sys_setsockopt(process, fd);
        case 106: return linux_sys_listen(process, fd, args[1]);
        case 118: return linux_sys_getsockopt(process, fd, args[3], args[4]);
        case 133: return linux_sys_sendto(process, fd, args[1], args[2], args[4], args[5]);
        case 134: return linux_sys_shutdown(process, fd, args[1]);
        case 38: case 40:                                 /* stat, lstat */
            call[0] = here;
            call[1] = args[0];
            call[2] = args[1];
            return freebsd_extra(process, 552, call);
        case 42:
            memcpy(call, args, 3u * sizeof(call[0]));
            return freebsd_extra(process, 552, call);
        case 53: return freebsd_fstat(process, fd, args[1]);
        case 46: return openbsd_sigaction(process, args);
        case 48:                                          /* sigprocmask: the sets are values */
            value = self->sigmask;
            deadline = (uint32_t)args[1] & ~OPENBSD_NEVER;
            if (args[0] == 1) self->sigmask |= deadline;
            else if (args[0] == 2) self->sigmask &= ~deadline;
            else if (args[0] == 3) self->sigmask = deadline;
            else return linux_error(LINUX_EINVAL);
            return (uint32_t)value;
        case 52: return (uint32_t)((self->pending | process->bsd_pending) >> 1);   /* sigpending */
        case 111:                                         /* sigsuspend: with this mask until a handler has run */
            if (netbsd_wait_mask(process, (uint32_t)args[0] & ~OPENBSD_NEVER)) return linux_error(BSD_EINTR);
            return freebsd_wait(process, BSD_SLEEP_CHANNEL, BSD_FOREVER, BSD_EINTR, 0);
        case 303: return openbsd_sigwait(process, args);
        case 103: return openbsd_sigreturn(process, args[0]);
        case 49: return openbsd_mmap(process, args);
        case 78: return openbsd_mquery(process, args);
        case 73: case 74:                                 /* munmap, mprotect: from the start of the page */
            value = args[0] & (LINUX_PAGE - 1u);
            if (args[1] > UINT64_MAX - value) return linux_error(LINUX_EINVAL);
            return number == 73 ? openbsd_munmap(process, args[0], args[1]) : freebsd_mprotect(args[0] - value, args[1] + value, wide);
        case 86: return openbsd_kbind(process, args[0], args[1]);
        case 54:
            if (args[1] == UINT32_C(0x40047477) || args[1] == UINT32_C(0x80047476)) { /* TIOCGPGRP, TIOCSPGRP */
                if (linux_stdio(process, fd) < 0 || !xxemul_console_interactive(cpu)) return linux_error(LINUX_ENOTTY);
                return bsd_foreground(process, (args[1] >> 31) != 0, args[2]);
            }
            return freebsd_ioctl(process, fd, args[1], args[2]);
        case 59: return netbsd_execve(process, args[0], args[1], args[2]);
        case 62:                                          /* getfsstat: one file system */
            if (!args[0]) return 1;
            if (args[1] < (wide ? 568u : 564u)) return 0;
            value = openbsd_statfs(process, args[0]);
            return value ? value : 1;
        case 63:
            call[0] = args[0];
            value = freebsd_extra(process, 33, call);     /* is it there? */
            return value ? value : openbsd_statfs(process, args[1]);
        case 64: return linux_stdio(process, fd) >= 0 || linux_fd(process, fd) != NULL ? openbsd_statfs(process, args[1]) : linux_error(LINUX_EBADF);
        case 67: return !args[0] || netbsd_put_timeval(process, args[0], freebsd_epoch(process) * 1000000000u + freebsd_now(process)) ? 0 : linux_error(LINUX_EFAULT);
        case 69: return netbsd_timer(process, args[0], args[1], args[2]);
        case 70: return netbsd_timer(process, args[0], 0, args[1]);
        case 87: case 89:                                 /* clock_gettime, clock_getres */
            got = openbsd_clock(args[0]);
            if (got < 0) return linux_error(LINUX_EINVAL);
            value = number == 89 ? 1000u : freebsd_now(process) + (got ? freebsd_epoch(process) * 1000000000u : 0u);
            return (number == 89 && !args[1]) || freebsd_put_time(process, args[1], value, 1u) ? 0 : linux_error(LINUX_EFAULT);
        case 252:                                         /* poll: milliseconds, or a negative number for ever */
            deadline = (int32_t)args[2] < 0 ? BSD_FOREVER : freebsd_after(freebsd_now(process), (uint64_t)(uint32_t)args[2] * 1000000u);
            return netbsd_poll(process, args[0], (uint32_t)args[1], deadline);
        case 109:
            value = netbsd_deadline(process, args[2], 0, 0, &deadline);
            if (value) return value;
            if (args[3]) {
                if (!linux_guest_value(process, args[3], 4u, &value)) return linux_error(LINUX_EFAULT);
                if (netbsd_wait_mask(process, value & ~OPENBSD_NEVER)) return linux_error(BSD_EINTR);
            }
            return netbsd_wait_done(process, netbsd_poll(process, args[0], (uint32_t)args[1], deadline));
        case 71:
            deadline = BSD_FOREVER;
            if (args[4]) {
                got = netbsd_get_timeval(process, args[4], &value);
                if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
                deadline = freebsd_after(freebsd_now(process), value);
            }
            return netbsd_select(process, args, deadline);
        case 110:
            value = netbsd_deadline(process, args[4], 0, 0, &deadline);
            if (value) return value;
            if (args[5]) {
                if (!linux_guest_value(process, args[5], 4u, &value)) return linux_error(LINUX_EFAULT);
                if (netbsd_wait_mask(process, value & ~OPENBSD_NEVER)) return linux_error(BSD_EINTR);
            }
            return netbsd_wait_done(process, netbsd_select(process, args, deadline));
        case 72: return freebsd_kevent(process, args, 1);
        case 269: case 270: return freebsd_kqueue(process);
        case 79: return !args[0] || linux_guest_store(process, args[1], 4u, 1000u) ? 1 : linux_error(LINUX_EFAULT); /* getgroups */
        case 281: case 283:                               /* getresuid, getresgid */
            for (index = 0; index < 3u; ++index)
                if (args[index] && !linux_guest_store(process, args[index], 4u, 1000u)) return linux_error(LINUX_EFAULT);
            return 0;
        case 83: return openbsd_futex(process, args);
        case 94: return openbsd_thrsleep(process, args);
        case 301:                                         /* __thrwakeup(what, how many): the result is the error */
            if (!args[0]) return LINUX_EINVAL;
            return freebsd_wake(process, OPENBSD_THREAD_CHANNEL(args[0]), (uint32_t)args[1] ? (uint32_t)args[1] : BSD_MAX_THREADS) ? 0 : BSD_ESRCH;
        case 302:                                         /* __threxit: clears the word that says the stack is in use */
            if (args[0]) (void)linux_guest_store(process, args[0], 4u, 0);
            return freebsd_extra(process, 431, call);
        case 299: return self->tid;
        case 119:                                         /* thrkill(thread or 0, signal, its TCB or 0) */
            thread = args[0] ? freebsd_find_thread(process, args[0]) : self;
            if (thread == NULL || (args[2] && args[2] != (thread == self ? *base : wide ? thread->fs_base : thread->gs_base))) return linux_error(BSD_ESRCH);
            return args[1] < OPENBSD_SIGNALS ? freebsd_signal(process, thread, args[1]) : linux_error(LINUX_EINVAL);
        case 142: {                                       /* getthrname: the program's name; the error is the result */
            const char *name = strrchr(process->self_path, '/');
            char text[24] = {0};
            if (args[0] && freebsd_find_thread(process, args[0]) == NULL) return BSD_ESRCH;
            name = name ? name + 1 : process->self_path;
            for (index = 0; index + 1u < sizeof(text) && name[index]; ++index) text[index] = name[index];
            if (args[2] <= index) return 34; /* ERANGE */
            return linux_guest_write(process, args[1], text, index + 1u) ? 0 : LINUX_EFAULT;
        }
        case 141: return args[1] < 5u ? 34u : linux_guest_write(process, args[0], "user", 5u) ? 0u : LINUX_EFAULT; /* getlogin_r: the error is the result */
        case 329:
            if (wide && args[0] >= UINT64_C(0x800000000000)) return linux_error(LINUX_EINVAL);
            *base = args[0];
            if (!wide) cpu->x86.segment[XXEMUL_X86_GS] = 0x1bu;
            return 0;
        case 330: return *base;
        case 92: return openbsd_fcntl(process, fd, args[1], args[2]);
        case 99: return freebsd_getdirentries(process, fd, args[1], args[2], 0);
        case 102:                                         /* dup3 */
            if (args[0] == args[1]) return linux_error(LINUX_EINVAL);
            value = freebsd_extra(process, 90, args);
            if (value < LINUX_MAX_FDS) process->fd_cloexec[value] = (uint8_t)bsd_cloexec(process, args[2]);
            return value;
        case 115: return openbsd_realpath(process, args[0], args[1]);
        case 121: return bsd_write(process, fd, args[1], args[2], 1);
        case 165:                                         /* sysarch: the thread pointers of i386 */
            if (wide || args[0] < 6u || args[0] > 9u) return linux_error(LINUX_EINVAL);
            base = args[0] < 8u ? &process->fs_base : &process->gs_base;
            if (!(args[0] & 1u)) return linux_guest_store(process, args[1], 4u, *base) ? 0 : linux_error(LINUX_EFAULT);
            if (!linux_guest_value(process, args[1], 4u, &value)) return linux_error(LINUX_EFAULT);
            *base = value;
            return 0;
        case 166:
            value = linux_lseek(process, fd, (int64_t)args[1], args[2]);
            if (!wide && value < (uint64_t)-(int64_t)4095) cpu->x86.gpr[XXEMUL_X86_RDX] = value >> 32;
            return value;
        case 167:                                         /* truncate */
            value = openbsd_open(process, here, args[0], 1);
            if (value >= (uint64_t)-(int64_t)4095) return value;
            deadline = netbsd_truncate(process, (int)value, args[1]);
            (void)linux_close(process, (int)value);
            return deadline;
        case 168: return netbsd_truncate(process, fd, args[1]);
        case 169: return linux_pread(process, fd, args[1], args[2], args[3]);
        case 170: return linux_file_write(process, fd, args[1], args[2], args[3], 0);
        case 171: case 172: return openbsd_vector_at(process, fd, args, number == 172);
        case 190: case 191:                               /* pathconfat(directory, path, name, flags), pathconf */
            if (number == 190 && (int32_t)args[0] != -100) return linux_error(LINUX_ENOSYS);
            call[0] = args[number == 190];
            call[1] = args[number == 190 ? 2 : 1];
            call[1] = call[1] == 13u ? 12u : call[1] < 10u ? call[1] : 0u;
            return freebsd_extra(process, 191, call);
        case 192:
            if (linux_stdio(process, fd) < 0 && linux_fd(process, fd) == NULL) return linux_error(LINUX_EBADF);
            return freebsd_path_limit(args[1] == 13u ? 12u : args[1] < 10u ? args[1] : 0u);
        case 202: return openbsd_sysctl(process, args);
        case 304:                                         /* __getcwd returns the length */
        {
            char folder[1100];
            value = bsd_folder(process, folder) + 1u;
            deadline = freebsd_extra(process, 326, args);
            return deadline ? deadline : value;
        }
        case 325:                                         /* unlinkat: REMOVEDIR is another bit */
            memcpy(call, args, 2u * sizeof(call[0]));
            call[2] = args[2] & 8u ? 0x800u : 0u;
            return freebsd_extra(process, 503, call);
        default: return linux_error(LINUX_ENOSYS);
    }
}
