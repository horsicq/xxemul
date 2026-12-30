/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* BSD sendto, recvfrom and shutdown. Local pairs use the same queues as
 * read and write. Translate the per-call flags into the shared I/O bits. */
static uint64_t bsd_socket_transfer(xxemul_linux_process *process, uint32_t number, const uint64_t *args)
{
    const int fd = (int)(int32_t)args[0];
    linux_file *file = linux_fd(process, fd);
    if (number == 134) return file && BSD_LOCAL_FILE(file) ? bsd_local_shutdown(process, file, args[1]) : linux_sys_shutdown(process, fd, args[1]);
    bsd_socket_begin(process);
    if (file && BSD_LOCAL_FILE(file)) {
        const unsigned nosignal = process->netbsd || process->openbsd ? 0x400u : 0x20000u;
        const unsigned flags = (unsigned)(args[3] & 2u) | (args[3] & 0x80u ? 0x40u : 0u) | (args[3] & nosignal ? 0x4000u : 0u);
        if (file->kind >= BSD_PTY_MASTER) return linux_error(88);
        return bsd_local_io(process, file, number == 133, args[1], args[2], flags);
    }
    if (number == 133) return linux_sys_sendto(process, fd, args[1], args[2], args[4], args[5]);
    return bsd_socket_wait(process, fd, args[3], linux_sys_recvfrom(process, fd, args[1], args[2], args[4], args[5]));
}

/* /dev/ptm allocates two descriptions per PTMGET. NetBSD's TIOCPTSNAME
 * uses the same structure but only asks for the names of an existing pair. */
static uint64_t bsd_ptmget(xxemul_linux_process *process, linux_file *master, uint64_t address, int allocate)
{
    uint8_t data[8 + 2 * 1024] = {0};
    const size_t width = process->openbsd ? 16u : 1024u;
    uint64_t cfd = UINT32_MAX, sfd = UINT32_MAX;
    if (allocate) {
        cfd = bsd_pty_open(process, "/dev/ptmx", 0, 0);
        if (cfd >= LINUX_MAX_FDS) return cfd;
        master = linux_fd(process, (int)cfd);
        sfd = bsd_pty_slave(process, master, 0, 0);
        if (sfd >= LINUX_MAX_FDS) {
            (void)linux_close(process, (int)cfd);
            return sfd;
        }
    }
    linux_put_value(process, data, 0, cfd, 4);
    linux_put_value(process, data, 4, sfd, 4);
    snprintf((char *)data + 8, width, "/dev/ptmx");
    snprintf((char *)data + 8 + width, width, "/dev/pts/%u", (unsigned)(master - process->files) - 3u);
    if (linux_guest_write(process, address, data, 8u + 2u * width)) return 0;
    if (allocate) {
        (void)linux_close(process, (int)sfd);
        (void)linux_close(process, (int)cfd);
    }
    return linux_error(LINUX_EFAULT);
}

static uint64_t bsd_pty_ioctl(xxemul_linux_process *process, linux_file *file, linux_file *master, uint32_t request, uint64_t arg)
{
    bsd_local_state *state;
    uint64_t value;
    if (request == 0x4004667fu) /* FIONREAD */
        return linux_guest_store(process, arg, 4, bsd_local_available(process, file)) ? 0 : linux_error(LINUX_EFAULT);
    if (request == 0x8004667eu) { /* FIONBIO */
        if (!linux_guest_value(process, arg, 4, &value)) return linux_error(LINUX_EFAULT);
        file->status = (file->status & ~4u) | (value ? 4u : 0u);
        return 0;
    }
    if (file->kind < BSD_PTY_MASTER) return linux_error(LINUX_ENOTTY);
    if (!master) return linux_error(LINUX_EIO);
    state = (bsd_local_state *)master->data;
    switch (request) {
        case 0x402c7413: /* TIOCGETA */
            return linux_guest_write(process, arg, master->comm_termios, 44u) ? 0 : linux_error(LINUX_EFAULT);
        case 0x802c7414u: case 0x802c7415u: case 0x802c7416u: /* TIOCSETA, TIOCSETAW, TIOCSETAF */
            if (!linux_guest_read(process, arg, master->comm_termios, 44u)) return linux_error(LINUX_EFAULT);
            if (request == 0x802c7416u && master->peer >= 3) process->files[master->peer].size = sizeof(*state);
            return 0;
        case 0x40087468: return linux_guest_write(process, arg, state->window, 8) ? 0 : linux_error(LINUX_EFAULT);
        case 0x80087467u: return linux_guest_read(process, arg, state->window, 8) ? 0 : linux_error(LINUX_EFAULT);
        default: break;
    }
    if (file != master) return linux_error(LINUX_ENOTTY);
    if (process->netbsd) {
        if (request == 0x20007447u) return 0; /* TIOCGRANTPT, already owned by the guest */
        if (request == 0x48087446u || request == 0x48087448u) return bsd_ptmget(process, master, arg, request == 0x48087446u);
    } else if (process->openbsd) {
        if (request == 0x40287401u) return bsd_ptmget(process, master, arg, 1);
    } else {
        const unsigned number = (unsigned)(master - process->files) - 3u;
        if (request == 0x2000741cu) return 0; /* TIOCPTMASTER */
        if (request == 0x4004740fu) return linux_guest_store(process, arg, 4, number) ? 0 : linux_error(LINUX_EFAULT);
        if (request == 0x80106678u || request == 0x80086678u) { /* FIODGNAME */
            const unsigned width = request == 0x80106678u ? 8u : 4u;
            char name[24];
            uint64_t output;
            const size_t size = (size_t)snprintf(name, sizeof(name), "pts/%u", number) + 1u;
            if (!linux_guest_value(process, arg, 4, &value) || !linux_guest_value(process, arg + width, width, &output)) return linux_error(LINUX_EFAULT);
            if (value < size) return linux_error(LINUX_EINVAL);
            return linux_guest_write(process, output, name, size) ? 0 : linux_error(LINUX_EFAULT);
        }
    }
    return linux_error(LINUX_ENOTTY);
}
