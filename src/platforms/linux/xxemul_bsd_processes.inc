/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Processes of FreeBSD, NetBSD, OpenBSD and Linux programs: fork, vfork, posix_spawn, wait4,
 * exec, kill, process groups and pipes. Included by xxemul_linux.c.
 *
 * Every process is a machine of its own (struct xxemul) with a copy of the
 * memory. The processes that come from one program are a family: they share the
 * open files, the clock, the terminal and the loopback network, and
 * xxemul_run() of the first one, which the host knows, runs them in turn. The
 * first one stays when it has ended, for its exit code; the others go. */

#define BSD_MAX_PROCESSES 64u
#define BSD_FIRST_PID 1000u
#define BSD_PROCESS_SLICE UINT64_C(100000)
#define BSD_PIPE_ROOM 65536u

typedef struct bsd_zombie {
    uint32_t pid, parent, group, status;
} bsd_zombie;

typedef struct bsd_mode_entry {
    struct bsd_mode_entry *next;
    unsigned mode;
    char path[1100];
} bsd_mode_entry;

enum { BSD_LINK_FILE, BSD_LINK_ALIAS, BSD_LINK_SYMLINK, TUX_LINK_FIFO };
typedef struct bsd_link_entry {
    struct bsd_link_entry *next;
    unsigned kind, fifo_mode;
    uint64_t inode;
    char name[1100], target[1100];
} bsd_link_entry;

struct bsd_family {
    bsd_mode_entry *modes;
    bsd_link_entry *links;
    xxemul_linux_process *member[BSD_MAX_PROCESSES]; /* [0] is the one of the host */
    unsigned count, turn;
    int first_gone;    /* member[0] has ended, others go on */
    bsd_zombie zombie[BSD_MAX_PROCESSES * 2u];
    unsigned zombies;
    uint32_t next_pid, foreground;
    uint64_t changes;  /* calls that did something: one that waits looks again */
    uint64_t clock;
    uint64_t idle_at; /* at a terminal: when everybody was last seen waiting, in ms of the host */
};

#include "xxemul_bsd_modes.inc"
#include "xxemul_bsd_links.inc"
#include "xxemul_linux_fifo.inc"

static int bsd_family_new(xxemul_linux_process *process)
{
    bsd_family *family;
    if (!process->freebsd) return 1; /* set for all of them */
    family = (bsd_family *)calloc(1u, sizeof(*family));
    if (family == NULL) return 0;
    family->member[0] = process;
    family->count = 1u;
    family->next_pid = BSD_FIRST_PID + 1u;
    family->foreground = BSD_FIRST_PID;
    process->family = family;
    process->pid = process->group = process->session = BSD_FIRST_PID;
    process->parent = 999u;
    return 1;
}

/* The other living processes, by number; NULL after the last. */
static xxemul_linux_process *bsd_member(const xxemul_linux_process *process, unsigned index)
{
    const bsd_family *family = process->family;
    unsigned i;
    if (family == NULL) return NULL;
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i)
        if (family->member[i] != process && index-- == 0u) return family->member[i];
    return NULL;
}

static int bsd_family_others(const xxemul_linux_process *process)
{
    return process->family != NULL && process->family->count > (process->family->first_gone ? 2u : 1u);
}

static xxemul_linux_process *bsd_find(const xxemul_linux_process *process, uint32_t pid)
{
    unsigned i;
    for (i = process->family->first_gone ? 1u : 0u; i < process->family->count; ++i)
        if (process->family->member[i]->pid == pid) return process->family->member[i];
    return NULL;
}

static void bsd_close_all(xxemul_linux_process *process);

/* A machine goes; what it shares stays with the others. */
static void bsd_family_leave(xxemul_linux_process *process)
{
    bsd_family *family = process->family;
    unsigned i;
    process->family = NULL;
    if (family == NULL) return;
    if (family->member[0] == process) { /* the host ends all of it */
        for (i = 1; i < family->count; ++i) {
            xxemul_linux_process *member = family->member[i];
            member->family = NULL;
            member->files = NULL;
            member->image = NULL;
            xxemul_destroy(member->emulator);
        }
        bsd_modes_free(family->modes);
        bsd_links_free(family->links);
        free(family);
        return;
    }
    for (i = 1; i < family->count; ++i)
        if (family->member[i] == process) {
            memmove(&family->member[i], &family->member[i + 1u], (family->count - i - 1u) * sizeof(family->member[0]));
            --family->count;
            break;
        }
    process->files = NULL;
    process->image = NULL;
}

/* A saved state replaces the first process: nothing is left of the others. */
static void bsd_family_alone(xxemul_linux_process *process)
{
    bsd_family *family = process->family;
    if (family == NULL) return;
    while (family->count > 1u) {
        xxemul_linux_process *member = family->member[family->count - 1u];
        bsd_close_all(member);
        xxemul_destroy(member->emulator); /* leaves the family */
    }
    family->first_gone = 0;
    family->zombies = 0;
    family->turn = 0;
    family->clock = 0;
    family->next_pid = BSD_FIRST_PID + 1u;
    family->foreground = BSD_FIRST_PID;
    process->vfork_child = NULL;
}

static void bsd_close_all(xxemul_linux_process *process)
{
    int fd;
    for (fd = 0; fd < LINUX_MAX_FDS; ++fd)
        if (process->fd_table[fd] >= 0) {
            const int index = process->fd_table[fd];
            (void)linux_close(process, fd);
            if (process->fd_table[fd] >= 0) { /* it could not be written; it goes all the same */
                process->fd_table[fd] = -1;
                if (index >= 3) linux_file_release(process, index);
            }
        }
}

/* ---- signals and time between processes ------------------------------------ */

static int bsd_signal_due(const xxemul_linux_process *process)
{
    const freebsd_thread *self = &process->threads[process->thread_current];
    return !self->in_signal && ((process->bsd_pending | self->pending) & ~self->sigwait & ~(self->sigmask << 1) & ~bsd_held(process)) != 0;
}

static void bsd_family_time(xxemul_linux_process *process)
{
    const uint64_t now = freebsd_now(process);
    if (now < process->family->clock) process->bsd_time_skipped += process->family->clock - now;
}

/* Wait until another process or thread has done something. A signal with
 * SA_RESTART does not end the call. */
static uint64_t bsd_wait_change(xxemul_linux_process *process)
{
    (void)netbsd_wait_files(process, BSD_FOREVER);
    freebsd_self(process)->channel = BSD_CHANGE_CHANNEL;
    return 0;
}

static uint64_t bsd_kill(xxemul_linux_process *process, uint64_t target, uint64_t sig)
{
    const int32_t pid = (int32_t)(uint32_t)target;
    const bsd_family *family = process->family;
    uint64_t found = 0;
    unsigned i;
    if ((uint32_t)sig >= (process->openbsd ? 33u : LINUX_NSIG)) return linux_error(LINUX_EINVAL);
    sig = (uint32_t)sig;
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) {
        xxemul_linux_process *member = family->member[i];
        if (pid > 0 ? member->pid != (uint32_t)pid
            : pid == 0 ? member->group != process->group
            : pid == -1 ? member == process
                        : member->group != 0u - (uint32_t)pid) continue;
        found = 1;
        if (!member->exited) (void)freebsd_signal(member, NULL, sig);
    }
    for (i = 0; i < family->zombies && !found; ++i) found = pid > 0 ? family->zombie[i].pid == (uint32_t)pid : pid < -1 && family->zombie[i].group == 0u - (uint32_t)pid;
    return found ? 0 : linux_error(BSD_ESRCH);
}

/* ---- processes that stop and go on ----------------------------------- */

/* Nobody could let a process of this group go on: no member has a parent in another group of
 * its session. `outside`: the shell that started the first program counts as such a parent. */
static int bsd_orphaned(const bsd_family *family, uint32_t group, int outside)
{
    unsigned i;
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) {
        const xxemul_linux_process *member = family->member[i], *parent;
        if (member->group != group) continue;
        if (i == 0u && outside) return 0;
        parent = bsd_find(family->member[0], member->parent);
        if (parent != NULL && parent->group != group && parent->session == member->session) return 0;
    }
    return 1;
}

/* Its parent hears that it has stopped or goes on, unless it does not want to (SA_NOCLDSTOP). */
static int bsd_in_front(const xxemul_linux_process *process)
{
    return process->family != NULL && process->group == process->family->foreground;
}

static void bsd_stop_report(xxemul_linux_process *process, unsigned what)
{
    xxemul_linux_process *parent = bsd_find(process, process->parent);
    process->stop_report = what;
    ++process->family->changes;
    if (parent != NULL && !parent->exited && !(parent->sigaction_table[BSD_SIGCHLD(parent)].flags & (parent->tux ? 1u : 8u))) (void)freebsd_signal(parent, NULL, BSD_SIGCHLD(parent));
}

/* The default action of STOP, TSTP, TTIN and TTOU. 0: it is ignored here. */
static int bsd_stop(xxemul_linux_process *process, uint64_t sig)
{
    if (process->family == NULL || process->exited || process->stopped) return 0;
    if (sig != BSD_SIGSTOP(process) && bsd_orphaned(process->family, process->group, 0)) return 0;
    process->stopped = (unsigned)sig;
    bsd_stop_report(process, 1u);
    return 1;
}

static void bsd_continue(xxemul_linux_process *process)
{
    uint64_t due;
    unsigned sig, i;
    if (!process->stopped) return;
    process->stopped = 0;
    process->tried = 0;
    bsd_stop_report(process, 2u);
    /* what has come in the meantime, each once: a signal of the process moves to a thread */
    for (i = 0; i < BSD_MAX_THREADS; ++i) {
        freebsd_thread *thread = &process->threads[i];
        due = thread->pending & ~thread->sigwait;
        thread->pending &= thread->sigwait;
        for (sig = 1; sig < LINUX_NSIG && !process->exited; ++sig)
            if (thread->state && (due >> sig & 1u)) (void)freebsd_signal(process, thread, sig);
    }
    due = process->bsd_pending;
    process->bsd_pending = 0;
    for (sig = 1; sig < LINUX_NSIG && !process->exited; ++sig)
        if (due >> sig & 1u) (void)freebsd_signal(process, NULL, sig);
}

/* It has stopped in a call of its own: it goes on after that call. */
static xxemul_status bsd_park(xxemul_linux_process *process)
{
    freebsd_thread *self = freebsd_self(process);
    freebsd_context_save(process, self);
    if (process->emulator->arch == XXEMUL_ARCH_X86) self->x86.ip = netbsd_resume(process);
    process->parked = 1;
    process->park_until = BSD_FOREVER;
    return XXEMUL_STATUS_INPUT_REQUIRED;
}

static void bsd_signal_group(bsd_family *family, uint32_t group, uint32_t session, uint64_t sig)
{
    unsigned i;
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i)
        if (family->member[i]->group == group && (!session || family->member[i]->session == session) && !family->member[i]->exited)
            (void)freebsd_signal(family->member[i], NULL, sig);
}

/* A process that is not in the foreground group reads the terminal (TTIN) or changes it (TTOU).
 * 0: it may, or, with console_blocked, it has stopped and makes the call again when it goes on. */
static uint64_t bsd_background(xxemul_linux_process *process, uint64_t sig)
{
    bsd_family *family = process->family;
    if (family == NULL || process->session != BSD_FIRST_PID || process->group == family->foreground) return 0;
    if (process->sigaction_table[sig].handler == 1u || (freebsd_self(process)->sigmask >> (sig - 1u) & 1u)) return sig == BSD_SIGTTOU(process) ? 0 : linux_error(5); /* EIO */
    if (bsd_orphaned(family, process->group, 0)) return linux_error(5);
    if (BSD_GUEST(process) && process->vfork_parent != NULL) return process->netbsd || process->openbsd ? 0 : linux_error(5);
    bsd_signal_group(family, process->group, 0, sig);
    if (!process->stopped && (!(process->sigaction_table[sig].flags & BSD_SA_RESTART(process)) || !bsd_signal_due(process))) return linux_error(BSD_EINTR); /* it has a handler */
    process->console_blocked = 1;
    return 0;
}

/* read() of the terminal waits, and a handler is about to run that does not want the call made again. */
static void bsd_interrupt_read(xxemul_linux_process *process)
{
    const freebsd_thread *self = freebsd_self(process);
    const uint64_t due = (process->bsd_pending | self->pending) & ~self->sigwait & ~(self->sigmask << 1);
    xxemul *e = process->emulator;
    unsigned sig;
    for (sig = 1; sig < LINUX_NSIG; ++sig)
        if ((due >> sig & 1u) && process->sigaction_table[sig].handler > 1u) break;
    if (sig == LINUX_NSIG || (process->sigaction_table[sig].flags & BSD_SA_RESTART(process))) return;
    process->console_blocked = 0;
    linux_result(process, linux_error(BSD_EINTR));
    if (e->arch == XXEMUL_ARCH_ARM) e->arm.pc += e->mode == XXEMUL_MODE_ARM_T32 ? 2u : 4u;
    else if (e->arch == XXEMUL_ARCH_PPC) e->ppc.pc += 4u;
    else if (e->arch == XXEMUL_ARCH_RISCV) e->riscv.pc += 4u;
    else if (TUX_MIPS(process) && process->is_64) e->mips64.pc += 4u;
    else if (TUX_MIPS(process)) e->mips.pc += 4u;
    else e->x86.ip += 2u;
}

/* The keys of the terminal that are signals for the foreground group: Ctrl+C, Ctrl+\, Ctrl+Z.
 * They act when they are typed, not when somebody reads. */
static void bsd_terminal_signals(bsd_family *family)
{
    xxemul_linux_process *first = family->member[0];
    xxemul *e = first->emulator;
    const unsigned capacity = sizeof(e->key_queue) / sizeof(e->key_queue[0]);
    const uint8_t *keys = first->terminal_stored ? first->console_termios + (first->tux ? 17 : 16) : first->tux ? tux_terminal_keys : bsd_terminal_keys;
    const uint8_t interrupt = keys[first->tux ? 0 : 8], quit = keys[first->tux ? 1 : 9], suspend = keys[10], none = first->tux ? 0u : 255u;
    uint32_t flags = first->tux ? 0x8A3Bu : 0x5CBu;
    unsigned i;
    if (first->terminal_stored) memcpy(&flags, first->console_termios + 12, 4);
    if (!(flags & (first->tux ? 1u : 0x80u))) return; /* ISIG */
    for (i = 0; i < e->key_count;) {
        const uint8_t key = (uint8_t)e->key_queue[(e->key_head + i) % capacity];
        const unsigned sig = !key || key == none ? 0u : key == interrupt ? 2u : key == quit ? 3u : key == suspend ? BSD_SIGTSTP(first) : 0u;
        ++i;
        if (!sig) continue;
        if ((flags & 8u) && first->output != NULL) { /* ECHO */
            const char text[2] = {'^', (char)(key ^ 64u)};
            first->output(first->output_context, 1, text, sizeof(text));
        }
        if (!(flags & (first->tux ? 0x80u : 0x80000000u))) { /* without NOFLSH what was typed before is gone */
            e->console_size = e->console_taken = 0;
            e->console_ready = e->console_after_cr = 0;
            e->key_head = (uint8_t)((e->key_head + i) % capacity);
            e->key_count = (uint8_t)(e->key_count - i);
            i = 0;
        } else {
            unsigned at;
            for (at = i; at < e->key_count; ++at) e->key_queue[(e->key_head + at - 1u) % capacity] = e->key_queue[(e->key_head + at) % capacity];
            --e->key_count;
            --i;
        }
        bsd_signal_group(family, family->foreground, BSD_FIRST_PID, sig);
    }
}

/* ---- groups, sessions, the terminal ---------------------------------------- */

static uint64_t bsd_setpgid(xxemul_linux_process *process, uint64_t pid, uint64_t group)
{
    xxemul_linux_process *target = (uint32_t)pid ? bsd_find(process, (uint32_t)pid) : process;
    if (target == NULL || (target != process && target->parent != process->pid)) return linux_error(BSD_ESRCH);
    if ((int32_t)(uint32_t)group < 0) return linux_error(LINUX_EINVAL);
    target->group = (uint32_t)group ? (uint32_t)group : target->pid;
    return 0;
}

static uint64_t bsd_setsid(xxemul_linux_process *process)
{
    process->group = process->session = process->pid;
    return process->pid;
}

static uint64_t bsd_group_of(xxemul_linux_process *process, uint64_t pid, int session)
{
    const xxemul_linux_process *target = (uint32_t)pid ? bsd_find(process, (uint32_t)pid) : process;
    if (target == NULL) return linux_error(BSD_ESRCH);
    return session ? target->session : target->group;
}

/* TIOCGPGRP and TIOCSPGRP on the terminal. */
static uint64_t bsd_foreground(xxemul_linux_process *process, int set, uint64_t address)
{
    uint64_t value;
    if (!set) return linux_guest_store(process, address, 4u, process->family->foreground) ? 0 : linux_error(LINUX_EFAULT);
    if (!linux_guest_value(process, address, 4u, &value)) return linux_error(LINUX_EFAULT);
    process->family->foreground = (uint32_t)value;
    return 0;
}

/* The BSD requests for it: TIOCGPGRP, TIOCSPGRP and TIOCGSID. */
static int bsd_is_foreground(uint64_t request)
{
    return (uint32_t)request == UINT32_C(0x40047477) || (uint32_t)request == UINT32_C(0x80047476) || (uint32_t)request == UINT32_C(0x40047463);
}

static uint64_t bsd_foreground_ioctl(xxemul_linux_process *process, int fd, uint64_t request, uint64_t address)
{
    const int set = (uint32_t)request >> 31;
    if (linux_stdio(process, fd) < 0 || !xxemul_console_interactive(process->emulator)) return linux_error(LINUX_ENOTTY);
    if ((uint32_t)request == UINT32_C(0x40047463)) return linux_guest_store(process, address, 4u, process->session) ? 0 : linux_error(LINUX_EFAULT);
    if (set) {
        const uint64_t error = bsd_background(process, BSD_SIGTTOU(process)); /* TTOU */
        if (error || process->console_blocked) return error;
    }
    return bsd_foreground(process, set, address);
}

/* /dev/tty: a descriptor for the terminal, for both directions. /dev/stdin and
 * /dev/fd/0 and so on: another one for an open file. Returns the
 * result of the call + 1, or 0 for another path. */
static uint64_t bsd_open_terminal(xxemul_linux_process *process, uint64_t address)
{
    char path[16];
    int fd;
    if (!linux_guest_string(process, address, path, sizeof(path)) || strncmp(path, "/dev/", 5)) return 0;
    fd = !strcmp(path + 5, "stdin") ? 0 : !strcmp(path + 5, "stdout") ? 1 : !strcmp(path + 5, "stderr") ? 2 : -1;
    if (!strncmp(path + 5, "fd/", 3) && path[8] >= '0' && path[8] <= '9') {
        char *end;
        const unsigned long value = strtoul(path + 8, &end, 10);
        if (!*end) fd = value < LINUX_MAX_FDS ? (int)value : LINUX_MAX_FDS;
    }
    if (fd >= 0) return linux_dup(process, fd, -1, 0, 0) + 1u;
    if (strcmp(path + 5, "tty")) return 0;
    if (!xxemul_console_interactive(process->emulator)) return linux_error(6) + 1u; /* ENXIO */
    fd = linux_lowest_free_fd(process);
    if (fd < 0) return linux_error(LINUX_EMFILE) + 1u;
    process->fd_table[fd] = 0;
    process->fd_cloexec[fd] = 0;
    return (uint64_t)fd + 1u;
}

/* ---- pipes: two descriptions; the bytes are with the one that reads --------- */

static uint64_t bsd_pipe(xxemul_linux_process *process, uint64_t flags, uint64_t *writer)
{
    const uint64_t in = linux_open(process, "", 0, 1);
    uint64_t out;
    linux_file *file = linux_fd(process, (int)in);
    if (in > UINT32_MAX || file == NULL) return in;
    out = linux_open(process, "", 0, 1);
    if (out > UINT32_MAX || linux_fd(process, (int)out) == NULL) {
        (void)linux_close(process, (int)in);
        return out;
    }
    file->pipe = BSD_PIPE_READ;
    file->peer = process->fd_table[out];
    file->status = (unsigned)(flags & 12u) | (process->netbsd || process->tux ? 2u : 0u); /* OpenBSD opens both ends for both */
    file->dirty = 0;
    file = linux_fd(process, (int)out);
    file->pipe = BSD_PIPE_WRITE;
    file->peer = process->fd_table[in];
    file->status = (unsigned)(flags & 12u) | (process->netbsd || process->tux ? 3u : 0u);
    file->dirty = 0;
    process->fd_cloexec[in] = process->fd_cloexec[out] = (uint8_t)bsd_cloexec(process, flags);
    *writer = out;
    return in;
}

/* The last descriptor of one end is closed. */
static void bsd_pipe_end(xxemul_linux_process *process, linux_file *file)
{
    if (file->pipe == TUX_FIFO) tux_close_fifo(process, file);
    else if (file->peer >= 3 && file->peer < LINUX_MAX_FILES) process->files[file->peer].peer = -1;
    file->peer = -1;
    if (process->family) ++process->family->changes;
}

static int bsd_pipe_ready(const xxemul_linux_process *process, const linux_file *file, int writing, uint64_t *data)
{
    const linux_file *reader = file->pipe == TUX_FIFO ? tux_fifo_buffer(process, file) :
                               file->pipe == BSD_PIPE_READ ? file : file->peer >= 0 ? &process->files[file->peer] : NULL;
    const uint64_t held = reader == NULL ? 0u : reader->size - (size_t)reader->offset;
    if (file->pipe == TUX_FIFO) {
        if ((file->status & 3u) == (writing ? 2u : 3u)) return 0;
    } else if (writing != (file->pipe == BSD_PIPE_WRITE)) return 0;
    *data = writing ? (held < BSD_PIPE_ROOM ? BSD_PIPE_ROOM - held : 0u) : held;
    return *data != 0u || file->peer < 0;
}

static uint64_t bsd_pipe_take(xxemul_linux_process *process, linux_file *file, uint64_t address, uint64_t count)
{
    size_t held;
    const int eof = file->peer < 0;
    if (file->pipe == TUX_FIFO) {
        if ((file->status & 3u) == 3u) return linux_error(LINUX_EBADF);
        file = tux_fifo_buffer(process, file);
    } else if (file->pipe != BSD_PIPE_READ) return linux_error(LINUX_EBADF);
    held = file->offset < file->size ? file->size - (size_t)file->offset : 0u;
    if (!count) return 0;
    if (!held) return eof ? 0 : linux_error(BSD_EAGAIN);
    if (count < held) held = (size_t)count;
    if (!linux_guest_write(process, address, file->data + (size_t)file->offset, held)) return linux_error(LINUX_EFAULT);
    file->offset += held;
    if (file->offset == file->size) file->offset = file->size = 0;
    return held;
}

/* A write goes in as a whole once there is room for a part of it. */
static uint64_t bsd_pipe_put(xxemul_linux_process *process, linux_file *file, uint64_t address, uint64_t count)
{
    linux_file *reader;
    if (file->pipe != BSD_PIPE_WRITE && !(file->pipe == TUX_FIFO && (file->status & 3u) != 2u)) return linux_error(LINUX_EBADF);
    if (file->peer < 0) return linux_error(32); /* EPIPE */
    if (count > 16u * 1024u * 1024u) count = 16u * 1024u * 1024u;
    if (!count) return 0;
    reader = file->pipe == TUX_FIFO ? tux_fifo_buffer(process, file) : &process->files[file->peer];
    if (reader->offset) {
        memmove(reader->data, reader->data + (size_t)reader->offset, reader->size - (size_t)reader->offset);
        reader->size -= (size_t)reader->offset;
        reader->offset = 0;
    }
    if (reader->size + (size_t)count > reader->capacity) {
        const size_t capacity = reader->size + (size_t)count < BSD_PIPE_ROOM ? BSD_PIPE_ROOM : (reader->size + (size_t)count) * 2u;
        uint8_t *data = (uint8_t *)realloc(reader->data, capacity);
        if (data == NULL) return linux_error(LINUX_ENOMEM);
        reader->data = data;
        reader->capacity = capacity;
    }
    if (!linux_guest_read(process, address, reader->data + reader->size, (size_t)count)) return linux_error(LINUX_EFAULT);
    reader->size += (size_t)count;
    if (process->tux && reader->size >= BSD_PIPE_ROOM) tux_epoll_reset(process, file, 4u);
    return count;
}

/* Before a call that may wait in a socket, and after it: when another process
 * can send something, a socket in blocking mode waits for it. */
static void bsd_socket_begin(xxemul_linux_process *process)
{
    uint64_t data;
    (void)netbsd_wait_again(process, &data);
}

static uint64_t bsd_socket_wait(xxemul_linux_process *process, int fd, uint64_t flags, uint64_t result)
{
    const linux_file *file;
    if (result != linux_error(BSD_EAGAIN) || (flags & 0x80u) /* MSG_DONTWAIT */ || !bsd_family_others(process)) return result;
    file = linux_fd(process, fd);
    return file == NULL || file->net_sock < 0 || (file->status & 4u) ? result : bsd_wait_change(process);
}

/* write and writev */
static uint64_t bsd_write(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count, int vector)
{
    const linux_file *file = linux_fd(process, fd);
    uint64_t data;
    (void)netbsd_wait_again(process, &data);
    if (file != NULL && (file->pipe == BSD_PIPE_WRITE || (file->pipe == TUX_FIFO && (file->status & 3u) != 2u))) {
        if (file->peer < 0) {
            (void)freebsd_signal(process, freebsd_self(process), 13u); /* SIGPIPE */
            return linux_error(32);
        }
        if (count && !bsd_pipe_ready(process, file, 1, &data)) return file->status & 4u ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
    }
    return vector ? linux_writev(process, fd, address, count) : linux_write(process, fd, address, count);
}

/* ---- fork ------------------------------------------------------------------ */

/* Shared memory without a file: from now on two processes have it, so it gets a
 * file that lives as long as one of them maps it. */
static int bsd_share_memory(xxemul_linux_process *process)
{
    unsigned i;
    for (i = 0; i < LINUX_MAX_MAPS; ++i) {
        linux_map *map = &process->maps[i];
        linux_file *file;
        uint64_t fd;
        if (!map->used || !map->common || map->size > LINUX_MAX_FILE) continue;
        fd = linux_open(process, "", 0, 1);
        file = fd > UINT32_MAX ? NULL : linux_fd(process, (int)fd);
        if (file == NULL) return 0;
        free(file->data);
        file->data = (uint8_t *)malloc((size_t)map->size);
        if (file->data == NULL) {
            file->size = file->capacity = 0;
            (void)linux_close(process, (int)fd);
            return 0;
        }
        memcpy(file->data, map->data, (size_t)map->size);
        file->size = file->capacity = (size_t)map->size;
        map->fd = process->fd_table[fd];
        map->file_offset = 0;
        map->shared = 1;
        map->common = 0;
        (void)linux_close(process, (int)fd);
    }
    linux_forget_fast_memory(process);
    return 1;
}

static uint8_t *bsd_copy_memory(const uint8_t *data, size_t size)
{
    uint8_t *copy = (uint8_t *)calloc(1u, size ? size : 1u);
    size_t at;
    if (copy == NULL || data == NULL) return copy;
    for (at = 0; at < size; at += 4096u) { /* what is still zero costs no memory */
        const size_t part = size - at < 4096u ? size - at : 4096u;
        size_t i = 0;
        while (i < part && !data[at + i]) ++i;
        if (i < part) memcpy(copy + at, data + at, part);
    }
    return copy;
}

/* A second process that goes on after the call that is being made. */
static xxemul_linux_process *bsd_clone(xxemul_linux_process *process, unsigned *error)
{
    bsd_family *family = process->family;
    xxemul *machine;
    xxemul_linux_process *child;
    freebsd_thread thread;
    unsigned i;
    int fd;
    *error = BSD_EAGAIN;
    if (family->count == BSD_MAX_PROCESSES || !xxemul_elf_primary_quiet(process->emulator)) return NULL;
    *error = LINUX_ENOMEM;
    if (!bsd_share_memory(process)) return NULL;
    machine = xxemul_clone_machine(process->emulator);
    if (machine == NULL) return NULL;
    child = (xxemul_linux_process *)malloc(sizeof(*child));
    if (child == NULL) {
        xxemul_destroy(machine);
        return NULL;
    }
    *child = *process;
    machine->linux_process = child;
    child->emulator = machine;
    memset(child->exec_argv, 0, sizeof(child->exec_argv));
    memset(child->exec_envp, 0, sizeof(child->exec_envp));
    child->exec_argc = child->exec_envc = 0;
    child->exec_owned_image = NULL;
    child->exec_owned_size = 0;
    child->exec_fd = -1;
    child->fast_memory = NULL;
    child->vfork_child = child->vfork_parent = NULL;
    memset(&child->mounts, 0, sizeof(child->mounts));
    if (process->output_context == process->emulator) child->output_context = machine;
    child->syscall_stats_enabled = process->syscall_stats_enabled;
    for (i = 0; i < LINUX_MAX_MAPS; ++i) child->maps[i].data = NULL;
    for (fd = 0; fd < LINUX_MAX_FDS; ++fd) {
        const int index = child->fd_table[fd];
        if (index < 3) continue;
        if (child->files[index].kind == BSD_KQUEUE) child->fd_table[fd] = -1; /* not for the child */
        else ++child->files[index].refs;
    }
    memset(child->events, 0, sizeof(child->events));
    child->pid = family->next_pid++;
    child->parent = process->pid;
    child->reaper = 0;
    child->stopped = child->stop_report = 0;
    family->member[family->count++] = child;
    child->self_data = (uint8_t *)malloc(process->self_size ? process->self_size : 1u);
    if (child->self_data == NULL || !xxemul_host_mounts_copy(&child->mounts, &process->mounts)) goto failed;
    memcpy(child->self_data, process->self_data, process->self_size);
    for (i = 0; i < LINUX_MAX_MAPS; ++i) {
        if (!child->maps[i].used) continue;
        child->maps[i].data = bsd_copy_memory(process->maps[i].data, (size_t)process->maps[i].size);
        if (child->maps[i].data == NULL) goto failed;
    }
    /* One thread: the one that made the call. */
    thread = process->threads[process->thread_current];
    freebsd_context_save(process, &thread);
    if (process->emulator->arch != XXEMUL_ARCH_X86) { /* PC is past the call already */
        freebsd_result_in(process, &thread, 0);
        if (!process->tux) thread.arm.gpr[1] = 0;
    } else {
        thread.x86.ip = netbsd_resume(process);
        thread.x86.gpr[XXEMUL_X86_RAX] = 0;
        if (!process->tux) {
            thread.x86.gpr[XXEMUL_X86_RDX] = 1; /* NetBSD's fork() makes 0 of it */
            thread.x86.flags &= ~UINT64_C(1);
        }
    }
    thread.pending = 0;
    thread.lwpctl = 0;
    if (process->tux) thread.tid = child->pid;
    thread.clear_tid = 0;
    thread.state = BSD_THREAD_READY;
    memset(child->threads, 0, sizeof(child->threads));
    for (i = 0; i < BSD_MAX_THREADS; ++i) child->threads[i].deadline = BSD_FOREVER;
    child->threads[child->thread_current] = thread;
    child->threads[child->thread_current].deadline = BSD_FOREVER;
    child->thread_slice = 0;
    child->thread_yield = 0;
    child->bsd_pending = child->bsd_alarm = child->bsd_alarm_period = 0;
    child->bsd_random ^= child->pid * UINT64_C(0x9E3779B97F4A7C15);
    child->parked = 1;
    child->park_until = BSD_FOREVER;
    child->seen_changes = family->changes;
    return child;
failed:
    bsd_close_all(child);
    xxemul_destroy(machine);
    return NULL;
}

static uint64_t bsd_fork(xxemul_linux_process *process, int wait)
{
    unsigned error;
    xxemul_linux_process *child = bsd_clone(process, &error);
    if (child == NULL) return linux_error(error);
    if (process->tux) {} /* its other registers stay */
    else if (process->emulator->arch == XXEMUL_ARCH_ARM) process->emulator->arm.gpr[1] = 0;
    else process->emulator->x86.gpr[XXEMUL_X86_RDX] = 0;
    if (wait) {
        process->vfork_child = child;
        child->vfork_parent = process;
        (void)freebsd_wait(process, BSD_VFORK_CHANNEL, BSD_FOREVER, 0, 0);
    }
    return child->pid;
}

/* The child of vfork has a new program or has ended: the parent goes on.
 * The child of FreeBSD and NetBSD has used the parent's memory, which stays as it left it;
 * OpenBSD's has a copy (its stack guard in vfork() counts on that). */
static void bsd_vfork_return(xxemul_linux_process *child)
{
    xxemul_linux_process *parent = child->vfork_parent;
    freebsd_thread *thread;
    xxemul *from = child->emulator, *to;
    uint8_t *region;
    unsigned i;
    if (parent == NULL) return;
    child->vfork_parent = NULL;
    parent->vfork_child = NULL;
    to = parent->emulator;
    for (i = 0; i < LINUX_MAX_MAPS && !parent->openbsd; ++i) {
        linux_map map = parent->maps[i];
        parent->maps[i] = child->maps[i];
        child->maps[i] = map;
    }
    if (!parent->openbsd) {
        region = to->region_data;
        to->region_data = from->region_data;
        from->region_data = region;
        parent->map_limit = child->map_limit;
        parent->next_map = child->next_map;
        parent->map_generation = (child->map_generation > parent->map_generation ? child->map_generation : parent->map_generation) + 1u;
        parent->brk_base = child->brk_base;
        parent->brk_current = child->brk_current;
        linux_forget_fast_memory(parent);
        xxemul_forget_code(to);
    }
    for (i = 0; i < BSD_MAX_THREADS; ++i) {
        thread = &parent->threads[i];
        if (thread->state != BSD_THREAD_WAITING || thread->channel != BSD_VFORK_CHANNEL) continue;
        freebsd_ready(parent, thread, 0);
        if (to->arch == XXEMUL_ARCH_ARM) thread->arm.gpr[0] = child->pid;
        else if (to->arch == XXEMUL_ARCH_PPC) linux_ppc_result(&thread->ppc, parent->is_64, child->pid);
        else if (to->arch == XXEMUL_ARCH_RISCV) thread->riscv.x[10] = child->pid;
        else if (TUX_MIPS(parent)) linux_mips_result(&thread->mips, &thread->mips64, parent->is_64, child->pid);
        else thread->x86.gpr[XXEMUL_X86_RAX] = child->pid;
    }
}

/* ---- the end, and wait4 ---------------------------------------------------- */

/* Who gets the orphans: the nearest reaper from `pid` up, or init. */
static uint32_t bsd_reaper(const xxemul_linux_process *process, uint32_t pid)
{
    unsigned steps;
    for (steps = 0; steps <= BSD_MAX_PROCESSES; ++steps) {
        const xxemul_linux_process *member = bsd_find(process, pid);
        if (member == NULL) break;
        if (member->reaper && !member->exited) return member->pid;
        pid = member->parent;
    }
    return 1u;
}

/* Stopped processes that nobody can let go on any more get HUP and CONT. */
static void bsd_left_alone(bsd_family *family, const uint32_t *groups, unsigned count)
{
    unsigned i;
    for (i = 0; i < count; ++i)
        if (bsd_orphaned(family, groups[i], 1)) {
            bsd_signal_group(family, groups[i], 0, 1u);
            bsd_signal_group(family, groups[i], 0, BSD_SIGCONT(family->member[0]));
        }
}

static void bsd_end(xxemul_linux_process *process)
{
    bsd_family *family = process->family;
    xxemul_linux_process *parent = bsd_find(process, process->parent);
    const uint32_t pid = process->pid, reaper = bsd_reaper(process, process->parent);
    uint32_t left[BSD_MAX_PROCESSES];
    unsigned lefts = 0, k;
    bsd_zombie zombie;
    unsigned i;
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) { /* groups with stopped ones that lose their shell now */
        const xxemul_linux_process *member = family->member[i];
        if (member == process || !member->stopped || (member->parent != pid && member->group != process->group)) continue;
        for (k = 0; k < lefts && left[k] != member->group; ++k) {}
        if (k == lefts && !bsd_orphaned(family, member->group, 1)) left[lefts++] = member->group;
    }
    zombie.pid = pid;
    zombie.parent = process->parent;
    zombie.group = process->group;
    zombie.status = process->end_signal ? (uint32_t)process->end_signal : (uint32_t)(process->exit_code & 255) << 8;
    bsd_vfork_return(process);
    if (process->vfork_child) { /* it was killed while its child ran */
        process->vfork_child->vfork_parent = NULL;
        process->vfork_child = NULL;
    }
    if (process != family->member[0]) process->emulator->net = family->member[0]->emulator->net; /* its sockets are there */
    bsd_close_all(process);
    if (process != family->member[0]) process->emulator->net = NULL;
    for (i = 0; i < family->count; ++i)
        if (family->member[i]->parent == pid) family->member[i]->parent = reaper;
    for (i = 0; i < family->zombies;) {
        if (family->zombie[i].parent == pid && reaper != 1u) family->zombie[i++].parent = reaper;
        else if (family->zombie[i].parent == pid) family->zombie[i] = family->zombie[--family->zombies];
        else ++i;
    }
    ++family->changes;
    if (process == family->member[0]) {
        family->first_gone = 1;
        bsd_left_alone(family, left, lefts);
        return;
    }
    if (parent != NULL && parent->sigaction_table[BSD_SIGCHLD(parent)].handler != 1u && !(parent->sigaction_table[BSD_SIGCHLD(parent)].flags & (TUX_MIPS(parent) ? 0x10000u : parent->tux ? 2u : 0x20u)) /* SA_NOCLDWAIT */ &&
        family->zombies < sizeof(family->zombie) / sizeof(family->zombie[0])) family->zombie[family->zombies++] = zombie;
    xxemul_destroy(process->emulator);
    if (parent != NULL && !parent->exited) (void)freebsd_signal(parent, NULL, BSD_SIGCHLD(parent));
    bsd_left_alone(family, left, lefts);
}

/* Whether the process `parent` is `root` or comes from it. */
static int bsd_below(const xxemul_linux_process *process, uint32_t parent, uint32_t root)
{
    unsigned steps;
    for (steps = 0; steps <= BSD_MAX_PROCESSES; ++steps) {
        const xxemul_linux_process *member;
        if (parent == root) return 1;
        member = bsd_find(process, parent);
        if (member == NULL) return 0;
        parent = member->parent;
    }
    return 0;
}

/* procctl(P_PID, itself, command, data): the reaper commands, which timeout(1) uses. */
static uint64_t freebsd_procctl(xxemul_linux_process *process, uint64_t kind, uint64_t id, uint64_t command, uint64_t data)
{
    const bsd_family *family = process->family;
    uint64_t sig, flags, subtree;
    uint32_t reaper = process->pid, killed = 0, children = 0, below = 0, some = UINT32_MAX;
    unsigned i;
    if ((uint32_t)kind != 0) return linux_error(LINUX_EINVAL);
    if ((uint32_t)id != 0 && (uint32_t)id != process->pid) return linux_error(LINUX_EPERM);
    switch ((uint32_t)command) {
        case 2: /* PROC_REAP_ACQUIRE */
            if (process->reaper) return linux_error(16); /* EBUSY */
            process->reaper = 1;
            return 0;
        case 3: /* PROC_REAP_RELEASE */
            if (!process->reaper) return linux_error(LINUX_EINVAL);
            process->reaper = 0;
            return 0;
        case 4: { /* PROC_REAP_STATUS */
            uint8_t status[80];
            if (!process->reaper) reaper = bsd_reaper(process, process->parent);
            for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) {
                const xxemul_linux_process *member = family->member[i];
                if (member->pid == reaper || !bsd_below(process, member->parent, reaper)) continue;
                ++below;
                if (member->parent == reaper) {
                    ++children;
                    some = member->pid;
                }
            }
            memset(status, 0, sizeof(status));
            linux_put_value(process, status, 0, process->reaper ? 1u : 0u, 4u); /* OWNED */
            linux_put_value(process, status, 4u, children, 4u);
            linux_put_value(process, status, 8u, below, 4u);
            linux_put_value(process, status, 12u, reaper, 4u);
            linux_put_value(process, status, 16u, some, 4u);
            return linux_guest_write(process, data, status, sizeof(status)) ? 0 : linux_error(LINUX_EFAULT);
        }
        case 6: /* PROC_REAP_KILL */
            if (!linux_guest_value(process, data, 4u, &sig) || !linux_guest_value(process, data + 4u, 4u, &flags) || !linux_guest_value(process, data + 8u, 4u, &subtree)) return linux_error(LINUX_EFAULT);
            if (!process->reaper) return linux_error(LINUX_EPERM);
            if (!sig || sig >= LINUX_NSIG || (flags & ~UINT64_C(3)) || flags == 3u) return linux_error(LINUX_EINVAL);
            for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) {
                xxemul_linux_process *member = family->member[i];
                if (member == process || member->exited) continue;
                if (flags & 1u ? member->parent != reaper : !bsd_below(process, member->parent, reaper)) continue;
                if ((flags & 2u) && member->pid != (uint32_t)subtree && !bsd_below(process, member->parent, (uint32_t)subtree)) continue;
                (void)freebsd_signal(member, NULL, sig);
                ++killed;
            }
            if (!linux_guest_store(process, data + 12u, 4u, killed) || !linux_guest_store(process, data + 16u, 4u, UINT32_MAX)) return linux_error(LINUX_EFAULT);
            return killed ? 0 : linux_error(BSD_ESRCH);
        default: return linux_error(LINUX_EINVAL);
    }
}

static int bsd_wait_match(const xxemul_linux_process *process, int32_t which, uint32_t pid, uint32_t parent, uint32_t group)
{
    if (parent != process->pid) return 0;
    return which > 0 ? pid == (uint32_t)which : which == -1 ? 1 : group == (which ? 0u - (uint32_t)which : process->group);
}

#define BSD_WAIT_ENDED 1u
#define BSD_WAIT_STOPPED 2u
#define BSD_WAIT_CONTINUED 4u
#define BSD_WENT_ON(process) (BSD_GUEST(process) && !(process)->netbsd && !(process)->openbsd ? 19u : 0xffffu) /* the status of one that goes on */

/* The number of a process that has ended (or stopped, or goes on again), 0 for none yet (or the call waits). */
static uint64_t bsd_wait_for(xxemul_linux_process *process, int32_t which, unsigned events, int now, int keep, uint32_t *status)
{
    bsd_family *family = process->family;
    uint64_t data;
    unsigned i;
    int any = 0;
    (void)netbsd_wait_again(process, &data);
    for (i = 0; i < family->zombies && (events & BSD_WAIT_ENDED); ++i) { /* else an ended one is no child, as in Linux */
        const bsd_zombie zombie = family->zombie[i];
        if (!bsd_wait_match(process, which, zombie.pid, zombie.parent, zombie.group)) continue;
        *status = zombie.status;
        if (!keep) {
            --family->zombies;
            memmove(&family->zombie[i], &family->zombie[i + 1u], (family->zombies - i) * sizeof(family->zombie[0]));
        }
        return zombie.pid;
    }
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) {
        xxemul_linux_process *member = family->member[i];
        if (!bsd_wait_match(process, which, member->pid, member->parent, member->group)) continue;
        any = 1;
        if (member->exited || !(member->stop_report == 1u ? events & BSD_WAIT_STOPPED : member->stop_report == 2u ? events & BSD_WAIT_CONTINUED : 0u)) continue;
        *status = member->stop_report == 1u ? member->stopped << 8 | 0x7fu : BSD_WENT_ON(process);
        if (!keep) member->stop_report = 0;
        return member->pid;
    }
    if (!any) return linux_error(10); /* ECHILD */
    return now ? 0 : bsd_wait_change(process);
}

/* struct rusage: nothing is counted. */
static unsigned bsd_usage_size(const xxemul_linux_process *process)
{
    return process->is_64 ? 144u : process->tux ? 72u : process->netbsd || process->openbsd ? 80u : process->emulator->arch == XXEMUL_ARCH_ARM ? 88u : 72u;
}

/* wait4(which, status *, options, rusage *) */
static uint64_t bsd_wait4(xxemul_linux_process *process, const uint64_t *args)
{
    static const uint8_t none[144] = {0};
    const unsigned nowait = process->tux ? 0x1000000u : process->openbsd ? 0x10u : process->netbsd ? 0x10000u : 8u; /* WNOWAIT */
    uint32_t status = 0;
    const unsigned went_on = process->tux || process->openbsd ? 8u : process->netbsd ? 16u : 4u; /* WCONTINUED */
    const unsigned events = BSD_WAIT_ENDED | (args[2] & 2u ? BSD_WAIT_STOPPED : 0u) /* WUNTRACED */ | (args[2] & went_on ? BSD_WAIT_CONTINUED : 0u);
    const uint64_t pid = bsd_wait_for(process, (int32_t)(uint32_t)args[0], events, (args[2] & 1u) != 0 /* WNOHANG */, (args[2] & nowait) != 0, &status);
    if (!pid || pid > UINT32_MAX) return pid;
    if (args[1] && !linux_guest_store(process, args[1], 4u, status)) return linux_error(LINUX_EFAULT);
    if (args[3] && !linux_guest_write(process, args[3], none, bsd_usage_size(process))) return linux_error(LINUX_EFAULT);
    return pid;
}

/* FreeBSD's wait6(kind, number, status *, options, usage[2] *, siginfo *) */
static uint64_t freebsd_wait6(xxemul_linux_process *process, const uint64_t *args)
{
    static const uint8_t none[144] = {0};
    const int wide = process->is_64;
    const uint64_t *rest = args + (wide ? 2 : process->emulator->arch == XXEMUL_ARCH_ARM ? 4 : 3);
    const uint64_t number = wide ? args[1] : rest[-2] | rest[-1] << 32;
    const unsigned size = bsd_usage_size(process);
    uint8_t info[80] = {0};
    uint32_t status = 0;
    uint64_t pid;
    int32_t which;
    if (((uint32_t)rest[1] & ~UINT32_C(0x3f)) || !(rest[1] & 0x36u)) return linux_error(LINUX_EINVAL);
    if ((uint32_t)args[0] == 7u) which = -1;                                        /* P_ALL */
    else if (number > INT32_MAX || ((uint32_t)args[0] == 2u && number == 1u)) return linux_error(10); /* ECHILD */
    else if ((uint32_t)args[0] == 0u) which = number ? (int32_t)number : INT32_MAX; /* P_PID */
    else if ((uint32_t)args[0] == 2u) which = -(int32_t)number;                     /* P_PGID */
    else return linux_error(LINUX_EINVAL);
    pid = bsd_wait_for(process, which, (rest[1] & 16u ? BSD_WAIT_ENDED : 0u) | (rest[1] & 2u ? BSD_WAIT_STOPPED : 0u) | (rest[1] & 4u ? BSD_WAIT_CONTINUED : 0u), (rest[1] & 1u) != 0, (rest[1] & 8u) != 0, &status);
    if (pid > UINT32_MAX || freebsd_self(process)->state == BSD_THREAD_WAITING) return pid;
    if (pid) {
        const int went_on = status == BSD_WENT_ON(process), stopped = (status & 255u) == 127u;
        linux_put_value(process, info, 0, BSD_SIGCHLD(process), 4);
        linux_put_value(process, info, 8, went_on ? 6 : stopped ? 5 : status & 127u ? 2 : 1, 4); /* CLD_CONTINUED, CLD_STOPPED, CLD_KILLED, CLD_EXITED */
        linux_put_value(process, info, 12, pid, 4);
        linux_put_value(process, info, 16, 1000, 4);
        linux_put_value(process, info, 20, stopped || !(status & 127u) ? status >> 8 : status & 127u, 4);
        if (rest[0] && !linux_guest_store(process, rest[0], 4u, status)) return linux_error(LINUX_EFAULT);
        if (rest[2] && (!linux_guest_write(process, rest[2], none, size) || !linux_guest_write(process, rest[2] + size, none, size))) return linux_error(LINUX_EFAULT);
    }
    if (rest[3] && !linux_guest_write(process, rest[3], info, wide ? 80u : 64u)) return linux_error(LINUX_EFAULT);
    return pid;
}

/* FreeBSD's rfork: only what fork and vfork do, and RFSPAWN for posix_spawn. */
static uint64_t freebsd_rfork(xxemul_linux_process *process, uint64_t flags)
{
    uint64_t pid;
    unsigned i;
    flags = (uint32_t)flags;
    if (flags == UINT32_C(0x80000000)) { /* RFSPAWN: the child has no handlers */
        pid = bsd_fork(process, 1);
        for (i = 1; pid <= UINT32_MAX && i < LINUX_NSIG; ++i)
            if (process->vfork_child->sigaction_table[i].handler > 1u) process->vfork_child->sigaction_table[i].handler = 0;
        return pid;
    }
    if (flags == 0x14u) return bsd_fork(process, 0);                                        /* RFPROC | RFFDG */
    if ((flags & ~UINT64_C(0x20)) == UINT32_C(0x80000014)) return bsd_fork(process, 1); /* RFMEM, RFPPWAIT */
    return linux_error(LINUX_EINVAL);
}

/* ---- exec ------------------------------------------------------------------ */

/* "#!interpreter argument": the interpreter gets the path of the text and the
 * arguments. Returns an error number. */
static unsigned bsd_exec_script(xxemul_linux_process *process)
{
    const uint8_t *image = process->exec_owned_image;
    char line[1024], host[1024], *interpreter, *argument, *end, *text[3];
    size_t length = 0, size, i, count = 0;
    uint8_t *program;
    if (image == NULL || process->exec_owned_size < 3u || image[0] != '#' || image[1] != '!') return 0;
    while (length + 2u < process->exec_owned_size && image[length + 2u] != '\n') {
        if (length + 1u == sizeof(line)) return 8u;
        line[length] = (char)image[length + 2u];
        ++length;
    }
    line[length] = '\0';
    interpreter = line + strspn(line, " \t");
    end = interpreter + strcspn(interpreter, " \t\r");
    argument = end + strspn(end, " \t\r");
    *end = '\0';
    end = argument + strlen(argument);
    while (end > argument && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) *--end = '\0';
    if (!*interpreter) return 8u;
    if (linux_program_path(process, interpreter, host, sizeof(host))) return LINUX_ENOENT;
    if (process->exec_argc + 2u > LINUX_MAX_EXEC_STRINGS) return 7u; /* E2BIG */
    program = linux_read_file(host, &size);
    if (program == NULL) return LINUX_ENOENT;
    text[count++] = interpreter;
    if (*argument) text[count++] = argument;
    text[count++] = process->exec_path;
    for (i = 0; i < count; ++i) {
        const size_t bytes = strlen(text[i]) + 1u;
        char *copy = (char *)malloc(bytes);
        if (copy == NULL) {
            while (i > 0) free(text[--i]);
            free(program);
            return LINUX_ENOMEM;
        }
        memcpy(copy, text[i], bytes);
        text[i] = copy;
    }
    if (process->exec_argc) {
        free(process->exec_argv[0]);
        memmove(&process->exec_argv[count], &process->exec_argv[1], (process->exec_argc - 1u) * sizeof(process->exec_argv[0]));
        process->exec_argc += count - 1u;
    } else process->exec_argc = count;
    memcpy(process->exec_argv, text, count * sizeof(text[0]));
    free(process->exec_owned_image);
    process->exec_owned_image = program;
    process->exec_owned_size = size;
    memcpy(process->exec_path, text[0], strlen(text[0]) + 1u);
    return 0;
}

/* The program is replaced; the process and its machine keep their place. */
static xxemul_status bsd_exec(xxemul_linux_process *old)
{
    xxemul *machine = old->emulator, *next;
    xxemul_linux_process *process;
    bsd_family *family = old->family;
    freebsd_thread *self, *before = freebsd_self(old);
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    unsigned i;
    int fd;
    next = xxemul_create_exec_successor(machine, &status);
    if (next == NULL) return status == XXEMUL_STATUS_OK ? XXEMUL_STATUS_INVALID_IMAGE : status;
    process = next->linux_process;
    if (process->family == NULL) {
        xxemul_destroy(next);
        return XXEMUL_STATUS_INVALID_IMAGE;
    }
    bsd_vfork_return(old);
    for (fd = 0; fd < LINUX_MAX_FDS; ++fd)
        if (old->fd_table[fd] >= 0 && old->fd_cloexec[fd]) (void)linux_close(old, fd);
    old->exec_fd = -1;
    bsd_modes_free(process->family->modes);
    bsd_links_free(process->family->links);
    free(process->family);
    free(process->files);
    process->family = family;
    process->files = old->files;
    old->family = NULL;
    old->files = NULL;
    memcpy(process->fd_table, old->fd_table, sizeof(process->fd_table));
    process->pid = old->pid;
    process->parent = old->parent;
    process->reaper = old->reaper;
    process->bsd_umask = old->bsd_umask;
    process->group = old->group;
    process->session = old->session;
    memcpy(process->cwd, old->cwd, sizeof(process->cwd));
    process->image = old->image;
    old->image = NULL;
    process->image_writable = old->image_writable;
    memcpy(process->image_prefix, old->image_prefix, sizeof(process->image_prefix));
    memcpy(process->image_path, old->image_path, sizeof(process->image_path));
    process->terminal_stored = old->terminal_stored;
    memcpy(process->console_termios, old->console_termios, sizeof(process->console_termios));
    if (old->output_context != machine) {
        process->output = old->output;
        process->output_context = old->output_context;
    } else process->output_context = machine;
    for (i = 1; i < LINUX_NSIG; ++i)
        if (old->sigaction_table[i].handler == 1u) process->sigaction_table[i].handler = 1u;
    freebsd_threads_begin(process);
    self = freebsd_self(process);
    self->sigmask = before->mask_saved ? before->saved_mask : before->sigmask;
    process->bsd_pending = old->bsd_pending | before->pending;
    process->stopped = old->stopped;
    process->stop_report = old->stop_report;
    process->bsd_alarm = old->bsd_alarm;
    process->bsd_alarm_period = old->bsd_alarm_period;
    process->bsd_epoch = old->bsd_epoch;
    process->bsd_random = old->bsd_random + UINT64_C(0x9E3779B97F4A7C15);
    process->bsd_time_skipped = freebsd_now(old);
    process->bsd_time_skipped -= next->x86_tsc * 10u;
    for (i = 0; i < family->count; ++i)
        if (family->member[i] == old) family->member[i] = process;
    xxemul_exchange_machines(machine, next); /* the host and the others know this address */
    process->emulator = machine;
    old->emulator = next;
    ++family->changes;
    xxemul_destroy(next);
    for (i = 17; i <= 22u; ++i) { /* what the child of vfork had to put off */
        if (!BSD_GUEST(process) || !bsd_signal_stops(process, i) || !(process->bsd_pending >> i & 1u)) continue;
        process->bsd_pending &= ~(UINT64_C(1) << i);
        (void)freebsd_signal(process, NULL, i);
    }
    return XXEMUL_STATUS_OK;
}

/* posix_spawn(pid *, path, file actions, attributes, argv, envp): the result is
 * the error. */
static uint64_t netbsd_spawn(xxemul_linux_process *process, const uint64_t *arguments)
{
    const unsigned width = process->is_64 ? 8u : 4u;
    const uint64_t here = (uint32_t)-100;
    uint64_t args[6], error = 0, value, list = 0, count = 0, i;
    unsigned number;
    xxemul_linux_process *child;
    memcpy(args, arguments, sizeof(args));
    freebsd_self(process)->plain_error = 1;
    child = bsd_clone(process, &number);
    if (child == NULL) return number;
    if (args[3]) {
        uint64_t flags = 0, group = 0, defaults = 0, mask = 0;
        if (!linux_guest_value(child, args[3], 2u, &flags) || !linux_guest_value(child, args[3] + 4u, 4u, &group) ||
            !linux_guest_value(child, args[3] + 16u, 8u, &defaults) || !linux_guest_value(child, args[3] + 32u, 8u, &mask)) error = linux_error(LINUX_EFAULT);
        if (!error && (flags & 2u)) child->group = group ? (uint32_t)group : child->pid;
        for (i = 1; i < LINUX_NSIG && !error; ++i) {
            const int handled = child->sigaction_table[i].handler > 1u;
            if (handled || ((flags & 0x10u) && (defaults >> (i - 1u) & 1u))) memset(&child->sigaction_table[i], 0, sizeof(child->sigaction_table[i]));
        }
        if (!error && (flags & 0x20u)) freebsd_self(child)->sigmask = mask & ~(UINT64_C(1) << 8 | UINT64_C(1) << 16);
    }
    if (!error && args[2] && (!linux_guest_value(child, args[2] + 4u, 4u, &count) || !linux_guest_value(child, args[2] + 8u, width, &list) || count > 1024u))
        error = linux_error(LINUX_EFAULT);
    for (i = 0; i < count && !error; ++i) {
        const uint64_t at = list + i * (process->is_64 ? 24u : 20u);
        uint64_t action, fd, path, flags, call[6] = {0};
        if (!linux_guest_value(child, at, 4u, &action) || !linux_guest_value(child, at + 4u, 4u, &fd) || !linux_guest_value(child, at + 8u, width, &path) ||
            !linux_guest_value(child, at + 8u + width, 4u, &flags)) {
            error = linux_error(LINUX_EFAULT);
            break;
        }
        switch (action) {
            case 0:
                if (!linux_guest_value(child, at + 12u + width, 4u, &call[0])) { error = linux_error(LINUX_EFAULT); break; }
                value = netbsd_open(child, here, path, flags, call[0]);
                if (value < LINUX_MAX_FDS && value != fd) {
                    const uint64_t opened = value;
                    value = linux_dup(child, (int)opened, (int)(uint32_t)fd, 2, 0);
                    (void)linux_close(child, (int)opened);
                }
                break;
            case 1:
                value = linux_dup(child, (int)(uint32_t)fd, (int)(uint32_t)path, 2, 0);
                if (value < LINUX_MAX_FDS) child->fd_cloexec[value] = 0;
                break;
            case 2: value = linux_close(child, (int)(uint32_t)fd); break;
            case 3:
                call[0] = path;
                value = freebsd_extra(child, 12, call);
                break;
            case 4:
                call[0] = fd;
                value = freebsd_extra(child, 13, call);
                break;
            default: value = linux_error(LINUX_EINVAL); break;
        }
        if (value > (uint64_t)-(int64_t)4096) error = value;
    }
    if (!error) error = netbsd_execve(child, args[1], args[4], args[5]);
    if (!error && args[0] && !linux_guest_store(process, args[0], 4u, child->pid)) error = linux_error(LINUX_EFAULT);
    if (!error) return 0; /* it starts at its turn */
    bsd_close_all(child);
    xxemul_destroy(child->emulator);
    return 0u - error;
}

/* ---- running the family ---------------------------------------------------- */

/* The terminal, the network and the callbacks of the host are with the process that runs. */
static void bsd_hand_over(xxemul_linux_process *from, xxemul_linux_process *to)
{
    xxemul *a = from->emulator, *b = to->emulator;
    if (from == to) return;
    memcpy(b->key_queue, a->key_queue, sizeof(b->key_queue));
    b->key_head = a->key_head;
    b->key_count = a->key_count;
    b->console_mode = a->console_mode;
    b->console_ready = a->console_ready;
    b->console_after_cr = a->console_after_cr;
    b->console_used = a->console_used;
    b->console_size = a->console_size;
    b->console_taken = a->console_taken;
    memcpy(b->console_line, a->console_line, sizeof(b->console_line));
    memcpy(b->uart, a->uart, sizeof(b->uart));
    b->stream_output = a->stream_output;
    b->stream_output_context = a->stream_output_context;
    b->net = a->net;
    a->net = NULL;
    to->terminal_stored = from->terminal_stored;
    memcpy(to->console_termios, from->console_termios, sizeof(to->console_termios));
}

/* Can it run? One whose threads all wait looks whether that has changed. */
static int bsd_unpark(xxemul_linux_process *process)
{
    unsigned i;
    if (!process->parked) return 1;
    if (process->vfork_child) {
        process->park_until = BSD_FOREVER;
        return 0;
    }
    if (process->seen_changes != process->family->changes) {
        process->seen_changes = process->family->changes;
        for (i = 0; i < BSD_MAX_THREADS; ++i)
            if (process->threads[i].state == BSD_THREAD_WAITING && process->threads[i].late == BSD_LATE_RETRY) freebsd_ready(process, &process->threads[i], 0);
    }
    bsd_alarm_check(process);
    if (process->exited) return 1;
    if (!freebsd_next(process)) return 0;
    process->parked = 0;
    process->emulator->dos_context_transfer = 0; /* it goes on between two instructions */
    return 1;
}

static void bsd_report(xxemul_linux_process *process, xxemul_status status)
{
    char text[256];
    uint64_t address = 0;
    int size;
    (void)xxemul_get_current_address(process->emulator, &address);
    size = snprintf(text, sizeof(text), "process %u: %s at 0x%" PRIx64 "\n", (unsigned)process->pid, xxemul_status_string(status), address);
    if (size > 0 && process->output != NULL) process->output(process->output_context, 2, text, (size_t)size < sizeof(text) ? (size_t)size : sizeof(text) - 1u);
}

/* XXEMUL_LINUX_SYSCALL_STATS: who waits for what when nothing goes on any more. */
static void bsd_explain(const bsd_family *family)
{
    unsigned i;
    int fd;
    for (i = family->first_gone ? 1u : 0u; i < family->count; ++i) {
        const xxemul_linux_process *process = family->member[i];
        const freebsd_thread *thread = &process->threads[process->thread_current];
        fprintf(stderr, "bsd process %u of %u: %s parked=%d stopped=%u state=%u channel=0x%" PRIx64 " mask=0x%" PRIx64 " files", (unsigned)process->pid, (unsigned)process->parent,
                process->self_path, process->parked, process->stopped, (unsigned)thread->state, thread->channel, thread->sigmask);
        for (fd = 0; fd < LINUX_MAX_FDS; ++fd)
            if (process->fd_table[fd] >= 3) fprintf(stderr, " %d=%d/%d%s", fd, process->fd_table[fd], process->files[process->fd_table[fd]].refs,
                                                    process->files[process->fd_table[fd]].pipe == BSD_PIPE_READ ? "r" : process->files[process->fd_table[fd]].pipe == BSD_PIPE_WRITE ? "w" : "");
            else if (process->fd_table[fd] >= 0) fprintf(stderr, " %d=stream%d", fd, process->fd_table[fd]);
        fputc('\n', stderr);
    }
}

int xxemul_linux_job_control(const xxemul_linux_process *process)
{
    return process != NULL && process->freebsd && process->family != NULL;
}

int xxemul_linux_in_family(const xxemul_linux_process *process)
{
    return process != NULL && process->family != NULL && process->family->member[0] == process;
}

xxemul_status xxemul_linux_run_family(xxemul *machine, uint64_t limit, uint64_t *executed)
{
    bsd_family *family = machine->linux_process->family;
    uint64_t done = 0;
    unsigned i;
    xxemul_status result = XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < family->count; ++i) family->member[i]->tried = 0;
    if (machine->key_count) ++family->changes; /* poll() of the terminal looks again */
    while (done < limit) {
        xxemul_linux_process *process = NULL, *first = family->member[0];
        uint64_t until = BSD_FOREVER, slice = limit - done, count = 0;
        int console = 0, waits;
        xxemul *other;
        xxemul_status status;
        if (first->emulator->key_count && xxemul_console_interactive(first->emulator)) bsd_terminal_signals(family);
        if (family->first_gone && family->count == 1u) {
            result = XXEMUL_STATUS_HALTED;
            break;
        }
        for (i = 0; i < family->count && process == NULL; ++i) {
            const unsigned index = (family->turn + i) % family->count;
            xxemul_linux_process *member = family->member[index];
            if (index == 0u && family->first_gone) continue;
            bsd_family_time(member);
            if (member->stopped && !member->exited) continue;
            if (member->tried && !member->exited && !bsd_signal_due(member)) {
                console = 1;
                if (member->bsd_alarm && member->bsd_alarm < until && bsd_alarm_counts(member)) until = member->bsd_alarm;
                if (!member->bsd_alarm || member->bsd_alarm > freebsd_now(member)) continue;
            }
            if (member != first) member->emulator->net = first->emulator->net; /* to see which sockets are ready */
            waits = !member->exited && !bsd_unpark(member);
            if (member != first) member->emulator->net = NULL;
            if (!waits) {
                process = member;
                family->turn = index + 1u;
            } else if (member->park_until < until) until = member->park_until;
        }
        if (process == NULL && until != BSD_FOREVER && !family->first_gone && xxemul_console_interactive(machine)) {
            /* A person is there: time passes as on the host, so that a sleep can be stopped with a key. */
            const uint64_t now = xxemul_host_milliseconds() + 1u;
            uint64_t passed = family->idle_at && now > family->idle_at ? now - family->idle_at : 0u;
            family->idle_at = now;
            if (passed > 100u) passed = 100u; /* the machine was stopped, or a program ran */
            passed = freebsd_after(family->clock, passed * 1000000u);
            if (passed < until) {
                const uint64_t left = (until - passed) / 1000000u + 1u;
                if (passed > family->clock) family->clock = passed;
                xxemul_host_pause(left < 5u ? (unsigned)left : 5u);
                break; /* LIMIT_REACHED: the host may bring a key */
            }
        }
        if (process == NULL && until != BSD_FOREVER) { /* they all wait: time passes */
            if (until > family->clock) family->clock = until;
            continue;
        }
        if (process == NULL && console) {
            result = XXEMUL_STATUS_INPUT_REQUIRED;
            break;
        }
        if (process == NULL && !family->first_gone && xxemul_console_interactive(machine)) { /* a key may wake or end one that waits */
            for (i = 0; i < family->count && family->member[i]->stopped; ++i) {}
            if (i < family->count) {
                result = XXEMUL_STATUS_INPUT_REQUIRED;
                break;
            }
        }
        if (process == NULL) { /* for ever */
            if (first->syscall_stats_enabled) bsd_explain(family);
            if (!family->first_gone) {
                first->exited = 1;
                first->exit_code = first->stopped ? (int)(128u + first->stopped) : 255;
                machine->halted = 1;
            }
            result = XXEMUL_STATUS_HALTED;
            break;
        }
        if (process->exited) status = XXEMUL_STATUS_HALTED;
        else {
            /* Only x86 has its own time counter. Advance other clocks after each slice. */
            if ((bsd_family_others(process) || process->bsd_alarm || process->emulator->arch != XXEMUL_ARCH_X86) && slice > BSD_PROCESS_SLICE) slice = BSD_PROCESS_SLICE;
            process->tried = 0;
            bsd_hand_over(first, process);
            status = xxemul_run_alone(process->emulator, slice, &count);
            if (process->emulator->arch != XXEMUL_ARCH_X86) process->bsd_time_skipped += count * 10u;
            bsd_hand_over(process, first);
            done += count;
            if (!count && (status == XXEMUL_STATUS_LIMIT_REACHED || status == XXEMUL_STATUS_INPUT_REQUIRED || status == XXEMUL_STATUS_HALTED)) ++done; /* one that looks and waits again takes time, too */
            if (freebsd_now(process) > family->clock) family->clock = freebsd_now(process);
        }
        if (status == XXEMUL_STATUS_LIMIT_REACHED || status == XXEMUL_STATUS_OK) continue;
        if (status == XXEMUL_STATUS_INPUT_REQUIRED) {
            if (!process->parked) process->tried = 1; /* no key: look again in the next run */
            continue;
        }
        if (status == XXEMUL_STATUS_HALTED && process->exited) {
            if (!process->end_signal && xxemul_linux_exec_image(process, NULL) != NULL) {
                if (process != first) process->emulator->net = first->emulator->net;
                other = process->emulator;
                status = bsd_exec(process); /* `process` is gone when it worked, its machine is not */
                if (other != machine) other->net = NULL;
                if (status == XXEMUL_STATUS_OK) continue;
                process->exec_fd = -1;
            } else {
                bsd_end(process);
                continue;
            }
        }
        if (first->syscall_stats_enabled) bsd_explain(family), fprintf(stderr, "bsd process %u stops with %s, ip=0x%" PRIx64 " sp=0x%" PRIx64 " rax=0x%" PRIx64 "\n", (unsigned)process->pid, xxemul_status_string(status), process->emulator->x86.ip, process->emulator->x86.gpr[XXEMUL_X86_RSP], process->emulator->x86.gpr[XXEMUL_X86_RAX]);
        if (process == first) { /* the host shows what is wrong */
            result = status;
            break;
        }
        bsd_report(process, status);
        process->exited = 1;
        process->end_signal = status == XXEMUL_STATUS_ADDRESS_FAULT ? 11 : 4; /* SEGV, ILL */
        bsd_end(process);
    }
    if (executed != NULL) *executed = done;
    return result;
}
