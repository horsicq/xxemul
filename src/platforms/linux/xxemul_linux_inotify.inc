/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Watch the guest namespace. Keep complete records in guest byte order after
 * the watches, so dup, fork and save state all share the same unread events. */
typedef struct tux_watch_item {
    uint32_t wd, mask;
    char path[1100];
} tux_watch_item;

typedef struct tux_inotify {
    uint32_t next_wd;
    int overflow;
    tux_watch_item items[LINUX_MAX_FDS];
} tux_inotify;

static void tux_enqueue(xxemul_linux_process *process, linux_file *file, uint32_t wd, uint32_t mask, uint32_t cookie, const char *name)
{
    const size_t at = file->size;
    size_t length = name ? (strlen(name) + 16u) & ~(size_t)15u : 0;
    if (at >= sizeof(tux_inotify) + 1024u * 1024u) {
        if (((tux_inotify *)file->data)->overflow) return;
        wd = UINT32_MAX;
        mask = 0x4000u; /* IN_Q_OVERFLOW */
        cookie = 0;
        length = 0;
    }
    if (!linux_file_reserve(file, at + 16u + length)) return;
    if (wd == UINT32_MAX) ((tux_inotify *)file->data)->overflow = 1;
    linux_put_value(process, file->data, at, wd, 4);
    linux_put_value(process, file->data, at + 4u, mask, 4);
    linux_put_value(process, file->data, at + 8u, cookie, 4);
    linux_put_value(process, file->data, at + 12u, length, 4);
    if (length) memcpy(file->data + at + 16u, name, strlen(name));
}

static uint64_t tux_watch(xxemul_linux_process *process, const uint64_t *args, int remove)
{
    linux_file *file = linux_fd(process, (int)(int32_t)args[0]);
    tux_inotify *state;
    tux_watch_item *empty = NULL;
    char path[1024], full[1100], host[1100];
    const uint32_t mask = (uint32_t)args[2];
    uint64_t size;
    int kind;
    if (!file) return linux_error(LINUX_EBADF);
    if (file->kind != TUX_INOTIFY) return linux_error(LINUX_EINVAL);
    state = (tux_inotify *)file->data;
    if (remove) {
        for (unsigned i = 0; i < LINUX_MAX_FDS; ++i) {
            tux_watch_item *item = &state->items[i];
            if (item->wd && item->wd == (uint32_t)args[1]) {
                item->wd = 0;
                tux_enqueue(process, file, (uint32_t)args[1], 0x8000u, 0, NULL); /* IN_IGNORED */
                return 0;
            }
        }
        return linux_error(LINUX_EINVAL);
    }
    if (!(mask & 0xfffu) || (mask & ~0xb7000fffu) || (mask & 0x30000000u) == 0x30000000u) return linux_error(LINUX_EINVAL);
    if (!linux_guest_string(process, args[1], path, sizeof(path))) return linux_error(LINUX_EFAULT);
    if (!freebsd_full_path(process, NULL, path, full, sizeof(full))) return linux_error(36);
    kind = freebsd_find(process, path, host, sizeof(host), &size);
    if (!kind) return linux_error(LINUX_ENOENT);
    if ((mask & 0x1000000u) && kind != 2) return linux_error(20);
    for (unsigned i = 0; i < LINUX_MAX_FDS; ++i) {
        tux_watch_item *item = &state->items[i];
        if (!item->wd && !empty) empty = item;
        if (item->wd && !strcmp(item->path, full)) {
            if (mask & 0x10000000u) return linux_error(17); /* MASK_CREATE */
            item->mask = mask & 0x20000000u ? item->mask | mask : mask;
            return item->wd;
        }
    }
    if (!empty) return linux_error(28); /* ENOSPC */
    if (state->next_wd >= INT32_MAX) state->next_wd = 0;
    empty->wd = ++state->next_wd;
    empty->mask = mask;
    memcpy(empty->path, full, strlen(full) + 1u);
    return empty->wd;
}

static void tux_notify(xxemul_linux_process *process, const char *path, uint32_t mask, uint32_t cookie)
{
    char full[1100];
    const char *slash = NULL;
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (!file->open || file->kind != TUX_INOTIFY) continue;
        if (!slash) {
            if (!freebsd_full_path(process, NULL, path, full, sizeof(full))) return;
            slash = strrchr(full, '/');
            if (!slash) return;
        }
        for (unsigned j = 0; j < LINUX_MAX_FDS; ++j) {
            tux_watch_item *item = &((tux_inotify *)file->data)->items[j];
            const uint32_t wd = item->wd;
            const char *name = NULL;
            uint32_t event = mask;
            int remove = 0;
            if (!wd) continue;
            if (strcmp(item->path, full)) {
                const size_t parent = slash == full ? 1u : (size_t)(slash - full);
                if (strlen(item->path) != parent || strncmp(item->path, full, parent)) continue;
                name = slash + 1;
            } else if (mask & 0x200u) {
                event = 0x400u; /* IN_DELETE_SELF */
                remove = 1;
            } else if (mask & 0x40u) event = 0x800u; /* IN_MOVE_SELF */
            if (item->mask & event & 0xfffu) {
                if (item->mask & 0x80000000u) remove = 1;
                tux_enqueue(process, file, wd, event, name ? cookie : 0, name);
            }
            if (remove) {
                ((tux_inotify *)file->data)->items[j].wd = 0;
                tux_enqueue(process, file, wd, 0x8000u, 0, NULL);
            }
        }
    }
}

static void tux_notify_move(xxemul_linux_process *process, const char *from, const char *to, uint32_t dir)
{
    char old[1100], next[1100];
    const uint32_t cookie = (uint32_t)freebsd_now(process) | 1u;
    if (!freebsd_full_path(process, NULL, from, old, sizeof(old)) || !freebsd_full_path(process, NULL, to, next, sizeof(next))) return;
    tux_notify(process, old, 0x40u | dir, cookie);
    tux_notify(process, next, 0x80u | dir, cookie);
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (!file->open) continue;
        if (!strcmp(file->guest_path, old)) linux_copy_string(file->guest_path, sizeof(file->guest_path), next);
        if (file->kind != TUX_INOTIFY) continue;
        for (unsigned j = 0; j < LINUX_MAX_FDS; ++j) {
            tux_watch_item *item = &((tux_inotify *)file->data)->items[j];
            if (item->wd && !strcmp(item->path, old)) linux_copy_string(item->path, sizeof(item->path), next);
        }
    }
}

static uint64_t tux_inotify_read(xxemul_linux_process *process, linux_file *file, uint64_t address, uint64_t count)
{
    uint8_t *bytes = file->data + sizeof(tux_inotify);
    const size_t size = file->size - sizeof(tux_inotify);
    size_t done = 0;
    if (!size) return file->status & 4u ? linux_error(BSD_EAGAIN) : bsd_wait_change(process);
    while (done < size) {
        const size_t entry = 16u + (size_t)linux_load_value(process, bytes + done + 12u, 4);
        if (entry > count - done) break;
        done += entry;
    }
    if (!done) return linux_error(LINUX_EINVAL);
    if (!linux_guest_write(process, address, bytes, done)) return linux_error(LINUX_EFAULT);
    if (((tux_inotify *)file->data)->overflow) {
        for (size_t i = 0; i < done; i += 16u + (size_t)linux_load_value(process, bytes + i + 12u, 4))
            if (linux_load_value(process, bytes + i, 4) == UINT32_MAX) ((tux_inotify *)file->data)->overflow = 0;
    }
    file->size -= done;
    memmove(bytes, bytes + done, size - done);
    if (done == size) tux_epoll_reset(process, file, 1u);
    return done;
}
