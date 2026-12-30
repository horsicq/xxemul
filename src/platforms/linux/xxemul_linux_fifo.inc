/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Named pipes exist only in the guest family. Open descriptions carry the
 * inode so an unlink, followed by another mkfifo, cannot join two pipes. */
static int tux_fifo_live(const xxemul_linux_process *process, uint64_t inode)
{
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        const linux_file *file = &process->files[i];
        if (file->open && file->pipe == TUX_FIFO && file->inode_hash == inode) return 1;
    }
    return 0;
}

static uint64_t tux_mkfifo(xxemul_linux_process *process, uint64_t directory, uint64_t address, unsigned mode)
{
    char path[1100], host[1100];
    uint64_t error, size;
    bsd_link_entry *entry;
    if ((mode & 0170000u) != 0010000u) return linux_error(LINUX_EPERM);
    error = freebsd_path_at(process, directory, address, path, sizeof(path));
    if (error) return error;
    error = bsd_resolve_links(process, path, BSD_NAME_ONLY);
    if (error) return error;
    if (bsd_link_at(process, path) || freebsd_find(process, path, host, sizeof(host), &size)) return linux_error(17);
    error = bsd_link_parent(process, path);
    if (error) return error;
    if (!freebsd_host_path(process, path, host, sizeof(host))) return linux_error(LINUX_ENOENT);
    entry = (bsd_link_entry *)calloc(1u, sizeof(*entry));
    if (!entry) return linux_error(LINUX_ENOMEM);
    entry->kind = TUX_LINK_FIFO;
    entry->fifo_mode = mode & 07777u & ~(process->bsd_umask ^ 022u);
    entry->inode = bsd_new_inode(process, path);
    strcpy(entry->name, path);
    entry->next = process->family->links;
    process->family->links = entry;
    tux_notify(process, path, 0x100u, 0);
    return 0;
}

static void tux_fifo_chmod(xxemul_linux_process *process, uint64_t inode, unsigned mode)
{
    bsd_link_entry *entry;
    for (entry = process->family->links; entry; entry = entry->next)
        if (entry->kind == TUX_LINK_FIFO && entry->inode == inode) entry->fifo_mode = mode & 07777u;
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (file->pipe == TUX_FIFO && file->inode_hash == inode) file->detached_mode = 0010000u | (mode & 07777u);
    }
}

/* Any number of readers and writers share one buffer. Only the description
 * holding that buffer owns its storage, including across fork and dup. */
static linux_file *tux_fifo_buffer(const xxemul_linux_process *process, const linux_file *file)
{
    linux_file *first = NULL;
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *candidate = &process->files[i];
        if (!candidate->open || candidate->pipe != TUX_FIFO || candidate->inode_hash != file->inode_hash) continue;
        if (candidate->data) return candidate;
        if (!first) first = candidate;
    }
    return first;
}

static void tux_fifo_peers(xxemul_linux_process *process, uint64_t inode)
{
    int reader = -1, writer = -1;
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        const linux_file *file = &process->files[i];
        if (!file->open || file->pipe != TUX_FIFO || file->inode_hash != inode) continue;
        if ((file->status & 3u) != 3u) reader = i;
        if ((file->status & 3u) != 2u) writer = i;
    }
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (file->open && file->pipe == TUX_FIFO && file->inode_hash == inode)
            if ((file->status & 3u) == 3u) file->peer = reader;
            else if (writer >= 0 || file->peer != TUX_FIFO_NEW) file->peer = writer;
    }
}

static void tux_close_fifo(xxemul_linux_process *process, linux_file *file)
{
    linux_file *other = tux_fifo_buffer(process, file);
    if (file->data && other && !other->data) {
        other->data = file->data;
        other->size = file->size;
        other->offset = file->offset;
        other->capacity = file->capacity;
        file->data = NULL;
        file->size = file->capacity = 0;
        file->offset = 0;
    }
    tux_fifo_peers(process, file->inode_hash);
}

/* Reserve the descriptor before blocking. A writer may finish and close
 * before the reader next runs, so wake it at open, not on a later retry. */
static int tux_open_fifo(xxemul_linux_process *process, const char *path, uint64_t flags, uint64_t *result)
{
    const bsd_link_entry *entry = bsd_link_at(process, path);
    linux_file *file;
    int fd;
    if (!entry || entry->kind != TUX_LINK_FIFO) return 0;
    if (flags & 0x20000u) { *result = linux_error(20); return 1; }
    fd = linux_new_fd(process);
    if (fd < 0) { *result = linux_error(LINUX_EMFILE); return 1; }
    file = linux_fd(process, fd);
    file->pipe = TUX_FIFO;
    file->status = ((unsigned)flags & 15u) ^ 2u;
    file->writable = (flags & 3u) != 0;
    file->inode_hash = entry->inode;
    file->detached_mode = 0010000u | entry->fifo_mode;
    (void)linux_copy_string(file->guest_path, sizeof(file->guest_path), path);
    tux_fifo_peers(process, entry->inode);
    *result = (uint64_t)fd;
    if (file->peer < 0) {
        if (!(flags & 4u)) {
            freebsd_self(process)->fifo_fd = (uint64_t)fd;
            (void)freebsd_wait(process, TUX_FIFO_CHANNEL, BSD_FOREVER, 0, 0);
        } else if (file->writable) {
            (void)linux_close(process, fd);
            *result = linux_error(6); /* ENXIO */
        } else file->peer = TUX_FIFO_NEW;
    } else {
        for (unsigned i = 0; i < process->family->count; ++i) {
            xxemul_linux_process *member = process->family->member[i];
            for (unsigned j = 0; j < BSD_MAX_THREADS; ++j) {
                freebsd_thread *thread = &member->threads[j];
                if (thread->state == BSD_THREAD_WAITING && thread->channel == TUX_FIFO_CHANNEL) {
                    const linux_file *waiting = linux_fd(member, (int)thread->fifo_fd);
                    if (waiting && waiting->pipe == TUX_FIFO && waiting->inode_hash == entry->inode && waiting->peer >= 0)
                        freebsd_ready(member, thread, 0);
                }
            }
        }
    }
    return 1;
}
