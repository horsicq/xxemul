/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Local descriptors live in the same open-file table as pipes. A peer
 * is a description index: dup and fork must not split an endpoint. */
static uint64_t bsd_device_new(xxemul_linux_process *process, int kind, int nonblock, int cloexec, size_t size)
{
    const uint64_t fd = linux_open(process, "", 0, 1);
    linux_file *file;
    if (fd >= LINUX_MAX_FDS) return fd;
    file = linux_fd(process, (int)fd);
    if (!linux_file_reserve(file, size)) {
        (void)linux_close(process, (int)fd);
        return linux_error(LINUX_ENOMEM);
    }
    file->kind = kind;
    file->peer = -1;
    file->status = nonblock ? 4u : 0u;
    process->fd_cloexec[fd] = cloexec != 0;
    return fd;
}

typedef struct bsd_local_state {
    unsigned shutdown; /* bit 0 closes input, bit 1 output */
    int locked;
    uint8_t window[8];
} bsd_local_state;

static linux_file *bsd_local_peer(const xxemul_linux_process *process, const linux_file *file)
{
    if (file->peer < 3 || file->peer >= LINUX_MAX_FILES) return NULL;
    return &process->files[file->peer];
}

static void bsd_local_connect(xxemul_linux_process *process, int a, int b)
{
    linux_fd(process, a)->peer = process->fd_table[b];
    linux_fd(process, b)->peer = process->fd_table[a];
}

static uint64_t bsd_local_pair(xxemul_linux_process *process, const uint64_t *args)
{
    const unsigned type = (unsigned)args[1], stream = type & 15u;
    const unsigned nonblock_flag = process->tux ? 0x800u : process->openbsd ? 0x4000u : 0x20000000u;
    const unsigned cloexec_flag = process->tux ? 0x80000u : process->openbsd ? 0x8000u : 0x10000000u;
    const int nonblock = (type & nonblock_flag) != 0, cloexec = (type & cloexec_flag) != 0;
    uint64_t a, b;
    int kind;
    if (args[0] != 1u) return linux_error(97); /* AF_UNIX */
    if (args[2]) return linux_error(93);
    if (type & ~(15u | nonblock_flag | cloexec_flag)) return linux_error(LINUX_EINVAL);
    if (stream == 1) kind = BSD_LOCAL_STREAM;
    else if (stream == 2) kind = BSD_LOCAL_DGRAM;
    else if (stream == 5) kind = BSD_LOCAL_SEQPACKET;
    else return linux_error(94);
    a = bsd_device_new(process, kind, nonblock, cloexec, sizeof(bsd_local_state));
    if (a >= LINUX_MAX_FDS) return a;
    b = bsd_device_new(process, kind, nonblock, cloexec, sizeof(bsd_local_state));
    if (b < LINUX_MAX_FDS) {
        bsd_local_connect(process, (int)a, (int)b);
        if (linux_guest_store(process, args[3], 4, a) && linux_guest_store(process, args[3] + 4u, 4, b)) return 0;
        (void)linux_close(process, (int)b);
        b = linux_error(LINUX_EFAULT);
    }
    (void)linux_close(process, (int)a);
    return b;
}

static uint64_t bsd_local_shutdown(xxemul_linux_process *process, linux_file *file, uint64_t how)
{
    bsd_local_state *state = (bsd_local_state *)file->data;
    if (file->kind >= BSD_PTY_MASTER) return linux_error(88);
    if (how > 2u) return linux_error(LINUX_EINVAL);
    state->shutdown |= (unsigned)how + 1u;
    if (state->shutdown & 1u) file->size = sizeof(*state);
    ++process->family->changes;
    return 0;
}

static uint64_t bsd_pty_slave(xxemul_linux_process *process, linux_file *master, int nonblock, int cloexec)
{
    bsd_local_state *state = (bsd_local_state *)master->data;
    linux_file *slave;
    uint64_t fd;
    if (state->locked) return linux_error(LINUX_EIO);
    if (master->peer >= 3) {
        const int number = linux_lowest_free_fd(process);
        if (number < 0) return linux_error(LINUX_EMFILE);
        process->fd_table[number] = master->peer;
        ++process->files[master->peer].refs;
        process->fd_cloexec[number] = cloexec != 0;
        return (unsigned)number;
    }
    fd = bsd_device_new(process, BSD_PTY_SLAVE, nonblock, cloexec, sizeof(*state));
    if (fd >= LINUX_MAX_FDS) return fd;
    slave = linux_fd(process, (int)fd);
    master->peer = process->fd_table[fd];
    slave->peer = (int)(master - process->files);
    snprintf(slave->guest_path, sizeof(slave->guest_path), "/dev/pts/%d", slave->peer - 3);
    return fd;
}

static linux_file *bsd_pty_master(xxemul_linux_process *process, const char *path)
{
    linux_file *file;
    unsigned number = 0;
    if (strncmp(path, "/dev/pts/", 9) || !path[9]) return NULL;
    for (const char *p = path + 9; *p; ++p) {
        if (*p < '0' || *p > '9') return NULL;
        number = number * 10u + (unsigned)(*p - '0');
        if (number >= LINUX_MAX_FILES - 3u) return NULL;
    }
    file = &process->files[number + 3u];
    return file->open && file->kind == BSD_PTY_MASTER ? file : NULL;
}

static uint64_t bsd_pty_open(xxemul_linux_process *process, const char *path, int nonblock, int cloexec)
{
    linux_file *file;
    bsd_local_state *state;
    uint64_t fd;
    if (!strncmp(path, "/dev/pts/", 9)) {
        file = bsd_pty_master(process, path);
        if (!file) return linux_error(LINUX_ENOENT);
        return bsd_pty_slave(process, file, nonblock, cloexec);
    }
    fd = bsd_device_new(process, BSD_PTY_MASTER, nonblock, cloexec, sizeof(*state));
    if (fd >= LINUX_MAX_FDS) return fd;
    file = linux_fd(process, (int)fd);
    state = (bsd_local_state *)file->data;
    state->locked = process->tux != 0;
    snprintf(file->guest_path, sizeof(file->guest_path), "%s", path);
    bsd_terminal_defaults(process, file->comm_termios);
    return fd;
}

static size_t bsd_local_available(const xxemul_linux_process *process, const linux_file *file)
{
    const size_t size = file->size - sizeof(bsd_local_state);
    const uint8_t *bytes = file->data + sizeof(bsd_local_state);
    if (file->kind == BSD_LOCAL_DGRAM || file->kind == BSD_LOCAL_SEQPACKET) {
        uint32_t length = 0;
        if (size >= 4u) memcpy(&length, bytes, 4);
        return length <= size && size - length >= 4u ? length : 0u;
    }
    if (file->kind == BSD_PTY_SLAVE) {
        const linux_file *master = bsd_local_peer(process, file);
        if (master && (linux_load_value(process, master->comm_termios + 12, 4) & (process->tux ? 2u : 0x100u))) {
            const uint8_t *end = (const uint8_t *)memchr(bytes, '\n', size);
            return end ? (size_t)(end - bytes) + 1u : 0;
        }
    }
    return size;
}

static unsigned bsd_local_ready(const xxemul_linux_process *process, const linux_file *file)
{
    const linux_file *peer = bsd_local_peer(process, file);
    const bsd_local_state *state = (const bsd_local_state *)file->data;
    const bsd_local_state *other = peer ? (const bsd_local_state *)peer->data : NULL;
    const int ended = !peer || (state->shutdown & 1u) || (other->shutdown & 2u);
    const int packet = file->kind == BSD_LOCAL_DGRAM || file->kind == BSD_LOCAL_SEQPACKET;
    unsigned events = ended ? 0x2001u : 0;
    if (packet ? file->size > sizeof(*state) : bsd_local_available(process, file) != 0) events |= 1u;
    if (!peer || peer->size < BSD_PIPE_ROOM + sizeof(*state)) events |= 4u;
    if (!peer || state->shutdown == 3u) events |= 16u;
    return events;
}

#include "xxemul_bsd_pty.inc"

/* Linux tty ioctls. Attributes and window dimensions belong to the pair. */
static uint64_t bsd_local_ioctl(xxemul_linux_process *process, linux_file *file, uint32_t request, uint64_t arg)
{
    linux_file *master = file->kind == BSD_PTY_MASTER ? file : bsd_local_peer(process, file);
    bsd_local_state *state;
    uint64_t value;
    if (BSD_GUEST(process)) return bsd_pty_ioctl(process, file, master, request, arg);
    if (request == 0x541bu) return linux_guest_store(process, arg, 4, bsd_local_available(process, file)) ? 0 : linux_error(LINUX_EFAULT);
    if (file->kind < BSD_PTY_MASTER) return linux_error(LINUX_ENOTTY);
    if (!master) return linux_error(LINUX_EIO);
    state = (bsd_local_state *)master->data;
    switch (request) {
        case 0x5401: return linux_guest_write(process, arg, master->comm_termios, 36) ? 0 : linux_error(LINUX_EFAULT);
        case 0x5402: case 0x5403: case 0x5404:
            if (!linux_guest_read(process, arg, master->comm_termios, 36)) return linux_error(LINUX_EFAULT);
            if (request == 0x5404 && master->peer >= 3) process->files[master->peer].size = sizeof(*state);
            return 0;
        case 0x5413: return linux_guest_write(process, arg, state->window, 8) ? 0 : linux_error(LINUX_EFAULT);
        case 0x5414: return linux_guest_read(process, arg, state->window, 8) ? 0 : linux_error(LINUX_EFAULT);
        case 0x540f: return linux_guest_store(process, arg, 4, process->group) ? 0 : linux_error(LINUX_EFAULT);
        case 0x5429: return linux_guest_store(process, arg, 4, process->session) ? 0 : linux_error(LINUX_EFAULT);
        default: break;
    }
    if (file != master) return linux_error(LINUX_ENOTTY);
    switch (request) {
        case 0x80045430u: return linux_guest_store(process, arg, 4, (unsigned)(master - process->files) - 3u) ? 0 : linux_error(LINUX_EFAULT);
        case 0x80045439u: return linux_guest_store(process, arg, 4, (unsigned)state->locked) ? 0 : linux_error(LINUX_EFAULT);
        case 0x40045431u:
            if (!linux_guest_value(process, arg, 4, &value)) return linux_error(LINUX_EFAULT);
            state->locked = value != 0;
            return 0;
        case 0x5441: return bsd_pty_slave(process, master, (arg & 0x800u) != 0, (arg & 0x80000u) != 0);
        default: return linux_error(LINUX_ENOTTY);
    }
}

static int bsd_local_append(linux_file *file, const uint8_t *bytes, size_t size, int crlf)
{
    const size_t at = file->size;
    size_t i, n = size;
    if (crlf) for (i = 0; i < size; ++i) n += bytes[i] == '\n';
    if (!linux_file_reserve(file, at + n)) return 0;
    if (!crlf) memcpy(file->data + at, bytes, size);
    else {
        n = at;
        for (i = 0; i < size; ++i) {
            if (bytes[i] == '\n') file->data[n++] = '\r';
            file->data[n++] = bytes[i];
        }
    }
    return 1;
}

static uint64_t bsd_local_io(xxemul_linux_process *process, linux_file *file, int writing, uint64_t address, uint64_t count, unsigned flags)
{
    linux_file *peer = bsd_local_peer(process, file);
    const bsd_local_state *state = (const bsd_local_state *)file->data;
    const int nonblock = (file->status & 4u) || (flags & 0x40u);
    const int packet = file->kind == BSD_LOCAL_DGRAM || file->kind == BSD_LOCAL_SEQPACKET;
    size_t size;
    if (!count && !packet) return 0;
    if (!writing) {
        uint8_t *bytes = file->data + sizeof(*state);
        size_t available = bsd_local_available(process, file);
        if (!available && !(packet && file->size > sizeof(*state))) {
            if (bsd_local_ready(process, file) & 0x2000u) return file->kind == BSD_PTY_MASTER ? linux_error(LINUX_EIO) : 0;
            return nonblock ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
        }
        size = count < available ? (size_t)count : available;
        if (size && !linux_guest_write(process, address, bytes + (packet ? 4u : 0u), size)) return linux_error(LINUX_EFAULT);
        if (!(flags & 2u)) { /* MSG_PEEK */
            const size_t used = packet ? 4u + available : size;
            file->size -= used;
            memmove(bytes, bytes + used, file->size - sizeof(*state));
            if (process->tux && !(bsd_local_ready(process, file) & 1u)) tux_epoll_reset(process, file, 1u);
        }
        return packet && (flags & 32u) ? available : size;
    }
    if (!peer || (state->shutdown & 2u) || (((bsd_local_state *)peer->data)->shutdown & 1u)) {
        if (file->kind >= BSD_PTY_MASTER) return linux_error(LINUX_EIO);
        if (!(flags & 0x4000u)) (void)freebsd_signal(process, freebsd_self(process), 13u);
        return linux_error(32); /* EPIPE */
    }
    if (packet && count > BSD_PIPE_ROOM - 4u) return linux_error(90); /* EMSGSIZE */
    size = peer->size - sizeof(*state);
    if (size >= BSD_PIPE_ROOM || (packet && count + 4u > BSD_PIPE_ROOM - size))
        return nonblock ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
    if (count > BSD_PIPE_ROOM - size) count = BSD_PIPE_ROOM - size;
    size = (size_t)count;
    if (file->kind >= BSD_PTY_MASTER) {
        linux_file *master = file->kind == BSD_PTY_MASTER ? file : peer;
        const unsigned nl = process->tux ? 5u : 3u; /* OPOST | ONLCR */
        const int crlf = (linux_load_value(process, master->comm_termios + 4u, 4) & nl) == nl;
        uint8_t *buffer = (uint8_t *)malloc(size);
        int ok;
        if (!buffer) return linux_error(LINUX_ENOMEM);
        if (!linux_guest_read(process, address, buffer, size)) { free(buffer); return linux_error(LINUX_EFAULT); }
        if (master == file && (linux_load_value(process, master->comm_termios, 4) & 0x100u))
            for (size_t i = 0; i < size; ++i) if (buffer[i] == '\r') buffer[i] = '\n';
        ok = bsd_local_append(peer, buffer, size, crlf && peer == master);
        if (ok && master == file && (linux_load_value(process, master->comm_termios + 12u, 4) & 8u))
            ok = bsd_local_append(master, buffer, size, crlf);
        free(buffer);
        if (!ok) return linux_error(LINUX_ENOMEM);
    } else {
        const size_t at = peer->size;
        const uint32_t length = (uint32_t)size;
        if (!linux_file_reserve(peer, at + size + (packet ? 4u : 0u))) return linux_error(LINUX_ENOMEM);
        if (packet) memcpy(peer->data + at, &length, 4);
        if (size && !linux_guest_read(process, address, peer->data + at + (packet ? 4u : 0u), size)) {
            peer->size = at;
            return linux_error(LINUX_EFAULT);
        }
    }
    if (process->tux && !(bsd_local_ready(process, file) & 4u)) tux_epoll_reset(process, file, 4u);
    return count;
}
