/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Pollable Linux descriptors. Deadlines are on the same virtual clock as
 * nanosleep, so waiting for a timer never sleeps the host. */
typedef struct tux_counter {
    uint64_t value, interval;
    unsigned flags;
} tux_counter;

typedef struct tux_interest {
    int fd, file;
    unsigned events, last;
    int disabled;
    uint64_t data;
} tux_interest;

typedef struct tux_epoll {
    unsigned cursor;
    tux_interest items[LINUX_MAX_FDS];
} tux_epoll;

#define TUX_EDGE UINT32_C(0x80000000)
#define TUX_ONESHOT UINT32_C(0x40000000)
#define TUX_NONBLOCK 0x800u
#define TUX_CLOEXEC 0x80000u

static uint64_t tux_new_fd(xxemul_linux_process *process, int kind, unsigned flags, size_t size)
{
    if (flags & ~(TUX_NONBLOCK | TUX_CLOEXEC)) return linux_error(LINUX_EINVAL);
    return bsd_device_new(process, kind, (flags & TUX_NONBLOCK) != 0, (flags & TUX_CLOEXEC) != 0, size);
}

/* Timer value is an absolute virtual deadline, or BSD_FOREVER when disarmed. */
static uint64_t tux_next_timer(const xxemul_linux_process *process, uint64_t now)
{
    uint64_t first = BSD_FOREVER;
    int i;
    for (i = 3; i < LINUX_FILES_END(process); ++i) {
        const linux_file *file = &process->files[i];
        if (file->open && file->kind == TUX_TIMERFD) {
            const tux_counter *timer = (const tux_counter *)file->data;
            if (timer->value > now && timer->value < first) first = timer->value;
        }
    }
    return first;
}

static uint64_t tux_timer_call(xxemul_linux_process *process, uint32_t service, const uint64_t *args)
{
    const int fd = (int)(int32_t)args[0];
    const unsigned step = 2u * freebsd_time_width(process);
    const uint64_t now = freebsd_now(process);
    const uint64_t output = service == 287 ? args[1] : args[3];
    uint64_t period = 0, deadline = BSD_FOREVER;
    linux_file *file = linux_fd(process, fd);
    tux_counter *timer;
    if (service == 283) {
        uint64_t result;
        if (fd != 0 && fd != 1 && fd != 7) return linux_error(LINUX_EINVAL);
        result = tux_new_fd(process, TUX_TIMERFD, (unsigned)args[1], sizeof(*timer));
        if (result >= LINUX_MAX_FDS) return result;
        timer = (tux_counter *)linux_fd(process, (int)result)->data;
        timer->flags = (unsigned)fd; /* CLOCK_REALTIME, MONOTONIC, BOOTTIME */
        timer->value = BSD_FOREVER;
        return result;
    }
    if (!file) return linux_error(LINUX_EBADF);
    if (file->kind != TUX_TIMERFD || (service == 286 && (args[1] & ~UINT64_C(3)))) return linux_error(LINUX_EINVAL);
    timer = (tux_counter *)file->data;
    if (service == 286) {
        uint64_t value, seconds;
        int got;
        for (unsigned i = 0; i < 2; ++i) {
            if (!linux_guest_value(process, args[2] + step * i, step / 2u, &seconds)) return linux_error(LINUX_EFAULT);
            if (seconds >> (4u * step - 1u)) return linux_error(LINUX_EINVAL);
        }
        got = freebsd_get_time(process, args[2], &period);
        if (got > 0) got = freebsd_get_time(process, args[2] + step, &value);
        if (got <= 0) return linux_error(got ? LINUX_EINVAL : LINUX_EFAULT);
        if (value) {
            if (args[1] & 1u) {
                const uint64_t base = timer->flags == 0 ? freebsd_epoch(process) * UINT64_C(1000000000) : 0;
                deadline = value > base ? value - base : 0;
            } else deadline = freebsd_after(now, value);
        }
    }
    if (service == 287 || output) {
        uint64_t left = 0;
        if (timer->value != BSD_FOREVER) {
            if (timer->value > now) left = timer->value - now;
            else if (timer->interval) left = timer->interval - (now - timer->value) % timer->interval;
        }
        if (!freebsd_put_time(process, output, timer->interval, 1) ||
            !freebsd_put_time(process, output + step, left, 1)) return linux_error(LINUX_EFAULT);
    }
    if (service == 286) {
        timer->interval = period;
        timer->value = deadline;
        tux_epoll_reset(process, file, 1u);
    }
    return 0;
}

static uint64_t tux_signal_fd(xxemul_linux_process *process, const uint64_t *args, unsigned flags)
{
    const int fd = (int)(int32_t)args[0];
    linux_file *file;
    uint64_t mask, result;
    if (args[2] != tux_mask_size(process) || (flags & ~(TUX_CLOEXEC | TUX_NONBLOCK))) return linux_error(LINUX_EINVAL);
    if (!tux_read_mask(process, args[1], &mask)) return linux_error(LINUX_EFAULT);
    if (fd == -1) {
        result = tux_new_fd(process, TUX_SIGNALFD, flags, sizeof(tux_counter));
        if (result >= LINUX_MAX_FDS) return result;
        file = linux_fd(process, (int)result);
    } else {
        file = linux_fd(process, fd);
        if (!file) return linux_error(LINUX_EBADF);
        if (file->kind != TUX_SIGNALFD) return linux_error(LINUX_EINVAL);
        result = (uint64_t)fd;
    }
    ((tux_counter *)file->data)->value = (mask & ~TUX_NEVER(process)) << 1;
    tux_epoll_reset(process, file, 1u);
    return result;
}

static uint64_t tux_pending(xxemul_linux_process *process, const tux_counter *counter)
{
    return (freebsd_self(process)->pending | process->bsd_pending) & counter->value;
}

static uint64_t tux_signal_read(xxemul_linux_process *process, linux_file *file, uint64_t address, uint64_t count)
{
    const tux_counter *counter = (const tux_counter *)file->data;
    freebsd_thread *self = freebsd_self(process);
    uint64_t pending, done = 0;
    if (count < 128u) return linux_error(LINUX_EINVAL);
    while (count - done >= 128u && (pending = tux_pending(process, counter)) != 0) {
        uint8_t info[128] = {0};
        unsigned sig = 1;
        uint64_t bit;
        while (!(pending >> sig & 1u)) ++sig;
        bit = UINT64_C(1) << sig;
        linux_put_value(process, info, 0, sig, 4);
        linux_put_value(process, info, 8, self->pending & bit ? UINT32_C(0xfffffffa) : 0u, 4); /* SI_TKILL or SI_USER */
        linux_put_value(process, info, 12, process->pid, 4);
        linux_put_value(process, info, 16, 1000, 4);
        if (!linux_guest_write(process, address + done, info, sizeof(info))) return done ? done : linux_error(LINUX_EFAULT);
        if (self->pending & bit) self->pending &= ~bit;
        else process->bsd_pending &= ~bit;
        done += sizeof(info);
    }
    if (!done) return file->status & 4u ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
    if (!tux_pending(process, counter)) tux_epoll_reset(process, file, 1u);
    return done;
}

static uint64_t tux_device_io(xxemul_linux_process *process, linux_file *file, int writing, uint64_t address, uint64_t count)
{
    tux_counter *counter = (tux_counter *)file->data;
    const uint64_t now = freebsd_now(process);
    uint64_t n;
    if (file->kind == TUX_SIGNALFD && !writing) return tux_signal_read(process, file, address, count);
    if (file->kind == TUX_INOTIFY && !writing) return tux_inotify_read(process, file, address, count);
    if (file->kind != TUX_EVENTFD && file->kind != TUX_TIMERFD) return linux_error(LINUX_EINVAL);
    if (count < 8u) return linux_error(LINUX_EINVAL);
    if (writing) {
        if (file->kind != TUX_EVENTFD || count != 8u) return linux_error(LINUX_EINVAL);
        if (!linux_guest_value(process, address, 8, &n)) return linux_error(LINUX_EFAULT);
        if (n == UINT64_MAX) return linux_error(LINUX_EINVAL);
        if (n >= UINT64_MAX - counter->value) return file->status & 4u ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
        counter->value += n;
        if (counter->value == UINT64_MAX - 1u) tux_epoll_reset(process, file, 4u);
        return 8;
    }
    if (file->kind == TUX_TIMERFD) {
        if (counter->value > now) {
            if (file->status & 4u) return linux_error(BSD_EAGAIN);
            return netbsd_wait_files(process, BSD_FOREVER);
        }
        n = counter->interval ? 1u + (now - counter->value) / counter->interval : 1u;
        if (!linux_guest_store(process, address, 8, n)) return linux_error(LINUX_EFAULT);
        counter->value = counter->interval ? freebsd_after(now, counter->interval - (now - counter->value) % counter->interval) : BSD_FOREVER;
    } else {
        if (!counter->value) return file->status & 4u ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
        n = counter->flags ? 1u : counter->value; /* EFD_SEMAPHORE */
        if (!linux_guest_store(process, address, 8, n)) return linux_error(LINUX_EFAULT);
        counter->value -= n;
        if (counter->value) return 8;
    }
    tux_epoll_reset(process, file, 1u);
    return 8;
}

/* Registrations key on both the descriptor number and open description.
 * Last close removes an interest. Consuming readiness rearms an edge. */
static void tux_epoll_reset(xxemul_linux_process *process, const linux_file *file, unsigned events)
{
    const int index = (int)(file - process->files);
    int i;
    for (i = 3; i < LINUX_FILES_END(process); ++i) {
        const linux_file *ep = &process->files[i];
        if (ep->open && ep->kind == TUX_EPOLL) {
            tux_epoll *queue = (tux_epoll *)ep->data;
            for (unsigned j = 0; j < LINUX_MAX_FDS; ++j) {
                tux_interest *item = &queue->items[j];
                if (item->file != index) continue;
                if (!events) item->file = 0;
                else item->last &= ~(events | ((events & 1u) ? 0x40u : 0u));
            }
        }
    }
}

static uint64_t tux_epoll_ctl(xxemul_linux_process *process, const uint64_t *args)
{
    const int op = (int)(int32_t)args[1], fd = (int)(int32_t)args[2];
    linux_file *ep = linux_fd(process, (int)(int32_t)args[0]), *file = linux_fd(process, fd);
    tux_epoll *queue;
    tux_interest *found = NULL, *empty = NULL;
    uint64_t events, data;
    if (!ep || !file) return linux_error(LINUX_EBADF);
    if (ep->kind != TUX_EPOLL || ep == file || op < 1 || op > 3) return linux_error(LINUX_EINVAL);
    if (file->kind == TUX_EPOLL) return linux_error(40); /* ELOOP */
    if (!file->kind && !file->pipe && file->net_sock < 0 && file->comm_port < 0) return linux_error(LINUX_EPERM);
    queue = (tux_epoll *)ep->data;
    for (unsigned i = 0; i < LINUX_MAX_FDS; ++i) {
        tux_interest *item = &queue->items[i];
        if (!item->file && !empty) empty = item;
        if (item->fd == fd && item->file == process->fd_table[fd]) found = item;
    }
    if (op == 1 && found) return linux_error(17); /* EEXIST */
    if (op != 1 && !found) return linux_error(LINUX_ENOENT);
    if (op == 2) {
        found->file = 0;
        return 0;
    }
    if (!found) found = empty;
    if (!found) return linux_error(28); /* ENOSPC */
    if (!linux_guest_value(process, args[3], 4, &events) ||
        !linux_guest_value(process, args[3] + (process->emulator->arch == XXEMUL_ARCH_X86 ? 4u : 8u), 8, &data)) return linux_error(LINUX_EFAULT);
    found->fd = fd;
    found->file = process->fd_table[fd];
    found->events = (unsigned)events;
    found->last = 0;
    found->disabled = 0;
    found->data = data;
    return 0;
}

static unsigned tux_epoll_events(xxemul_linux_process *process, const tux_interest *item)
{
    const linux_file *file = &process->files[item->file];
    unsigned ready = 0;
    uint64_t n;
    if (!file->open || item->disabled) return 0;
    if (BSD_LOCAL_FILE(file)) ready = bsd_local_ready(process, file);
    else if (file->kind > BSD_KQUEUE && file->kind != TUX_EPOLL) ready = tux_device_ready(process, file);
    else if (file->pipe > 1) {
        if (bsd_pipe_ready(process, file, 0, &n) && n) ready |= 1u;
        if (bsd_pipe_ready(process, file, 1, &n) && n) ready |= 4u;
        if (file->peer == -1) ready |= (file->pipe == BSD_PIPE_READ || (file->pipe == TUX_FIFO && !file->writable)) ? 16u : 8u;
    } else if (file->kind != TUX_EPOLL) {
        int fd = item->fd;
        if (process->fd_table[fd] != item->file)
            for (fd = 0; fd < LINUX_MAX_FDS && process->fd_table[fd] != item->file; ++fd) {}
        if (fd < LINUX_MAX_FDS) {
            if (netbsd_file_ready(process, fd, 0)) ready |= 1u;
            if (netbsd_file_ready(process, fd, 1)) ready |= 4u;
        }
    }
    if (ready & 1u) ready |= 0x40u;
    return ready & (item->events | 0x18u); /* ERR and HUP are unconditional */
}

static unsigned tux_device_ready(xxemul_linux_process *process, const linux_file *file)
{
    const tux_counter *counter = (const tux_counter *)file->data;
    switch (file->kind) {
        case TUX_EVENTFD: return (counter->value ? 1u : 0u) | (counter->value < UINT64_MAX - 1u ? 4u : 0u);
        case TUX_TIMERFD: return counter->value <= freebsd_now(process);
        case TUX_SIGNALFD: return tux_pending(process, counter) != 0;
        case TUX_INOTIFY: return file->size > sizeof(tux_inotify);
        case TUX_EPOLL: {
            const tux_epoll *queue = (const tux_epoll *)file->data;
            for (unsigned i = 0; i < LINUX_MAX_FDS; ++i) {
                const tux_interest *item = &queue->items[i];
                if (item->file && (tux_epoll_events(process, item) & ~item->last)) return 1;
            }
            return 0;
        }
        default: return 0;
    }
}

static uint64_t tux_epoll_wait(xxemul_linux_process *process, uint32_t service, const uint64_t *args)
{
    const int maxevents = (int)(int32_t)args[2];
    const unsigned stride = process->emulator->arch == XXEMUL_ARCH_X86 ? 12u : 16u;
    linux_file *ep = linux_fd(process, (int)(int32_t)args[0]);
    tux_epoll *queue;
    uint64_t deadline, value;
    unsigned count = 0, start;
    if (!ep) return linux_error(LINUX_EBADF);
    if (ep->kind != TUX_EPOLL || maxevents <= 0 || (unsigned)maxevents > INT32_MAX / stride) return linux_error(LINUX_EINVAL);
    if (!netbsd_wait_again(process, &deadline)) {
        if (service == 441) {
            value = netbsd_deadline(process, args[3], 0, 0, &deadline);
            if (value) return value;
        } else deadline = (int32_t)args[3] < 0 ? BSD_FOREVER : freebsd_after(freebsd_now(process), (uint64_t)(uint32_t)args[3] * 1000000u);
    }
    if (service != 232 && args[4]) {
        if (args[5] != tux_mask_size(process)) return linux_error(LINUX_EINVAL);
        if (!tux_read_mask(process, args[4], &value)) return linux_error(LINUX_EFAULT);
        if (netbsd_wait_mask(process, value & ~TUX_NEVER(process))) return linux_error(BSD_EINTR);
    }
    queue = (tux_epoll *)ep->data;
    start = queue->cursor;
    for (unsigned i = 0; i < LINUX_MAX_FDS && count < (unsigned)maxevents; ++i) {
        const unsigned slot = (start + i) % LINUX_MAX_FDS;
        tux_interest *item = &queue->items[slot];
        uint8_t record[16] = {0};
        unsigned ready;
        if (!item->file) continue;
        ready = tux_epoll_events(process, item);
        item->last &= ready;
        if (!(ready & ~item->last)) continue;
        linux_put_value(process, record, 0, ready, 4);
        linux_put_value(process, record, stride - 8u, item->data, 8);
        if (!linux_guest_write(process, args[1] + count * stride, record, stride))
            return netbsd_wait_done(process, count ? count : linux_error(LINUX_EFAULT));
        if (item->events & TUX_EDGE) item->last = ready;
        if (item->events & TUX_ONESHOT) item->disabled = 1;
        ++count;
        queue->cursor = slot + 1u;
    }
    if (count || deadline <= freebsd_now(process)) return netbsd_wait_done(process, count);
    return netbsd_wait_files(process, deadline);
}

static uint64_t tux_event_call(xxemul_linux_process *process, uint32_t service, const uint64_t *args)
{
    switch (service) {
        case 213: case 291: /* epoll_create, epoll_create1 */
            if (service == 213 ? (int32_t)args[0] <= 0 : (args[0] & ~UINT64_C(0x80000)) != 0) return linux_error(LINUX_EINVAL);
            return tux_new_fd(process, TUX_EPOLL, service == 213 ? 0u : (unsigned)args[0], sizeof(tux_epoll));
        case 233: return tux_epoll_ctl(process, args);
        case 232: case 281: case 441: return tux_epoll_wait(process, service, args);
        case 283: case 286: case 287: return tux_timer_call(process, service, args);
        case 282: case 289: return tux_signal_fd(process, args, service == 282 ? 0u : (unsigned)args[3]);
        case 284: case 290: {
            const unsigned flags = service == 290 ? (unsigned)args[1] : 0u;
            const uint64_t fd = tux_new_fd(process, TUX_EVENTFD, flags & ~1u, sizeof(tux_counter));
            if (fd < LINUX_MAX_FDS) {
                tux_counter *counter = (tux_counter *)linux_fd(process, (int)fd)->data;
                counter->value = (uint32_t)args[0];
                counter->flags = flags & 1u;
            }
            return fd;
        }
        case 253: case 294: return tux_new_fd(process, TUX_INOTIFY, service == 253 ? 0u : (unsigned)args[0], sizeof(tux_inotify));
        case 254: case 255: return tux_watch(process, args, service == 255);
        case 309: /* getcpu: the guest has a single logical CPU and NUMA node */
            if ((args[0] && !linux_guest_store(process, args[0], 4u, 0)) || (args[1] && !linux_guest_store(process, args[1], 4u, 0)))
                return linux_error(LINUX_EFAULT);
            return 0;
        default: return linux_error(LINUX_ENOSYS);
    }
}
