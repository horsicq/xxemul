/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Paths and folders of FreeBSD programs. Included by xxemul_freebsd.inc.
 *
 * A guest path is either absolute, below the folder of xxemul_linux_set_root,
 * or relative to the current folder. The program starts in the host's working
 * folder, which has no name below the root; "//w" stands for it here. NetBSD
 * and OpenBSD programs see it as /workdir: a shell counts from the name that
 * getcwd() gives it. */
#define BSD_WORKDIR "/workdir"

static size_t bsd_folder(const xxemul_linux_process *process, char folder[1100])
{
    const int home = !process->cwd[0] || !strncmp(process->cwd, "//w", 3);
    return (size_t)snprintf(folder, 1100u, "%s%s", home ? BSD_WORKDIR : "", !home ? process->cwd : process->cwd[0] ? process->cwd + 3 : "");
}

/* Where `path` leads from the folder `at` (NULL: the current one), without
 * "." and "..". Returns 0 when it does not fit. */
static int freebsd_full_path(const xxemul_linux_process *process, const char *at, const char *path, char *full, size_t capacity)
{
    char joined[2200];
    size_t used = 0;
    const char *p = joined;
    int home;
    char folder[1100];
    if (at == NULL) at = process->cwd[0] ? process->cwd : "//w";
    if (process->family && !strncmp(at, "//w", 3)) { /* one can leave it upwards */
        if (snprintf(folder, sizeof(folder), "%s%s", BSD_WORKDIR, at + 3) >= (int)sizeof(folder)) return 0;
        at = folder;
    }
    if (path[0] == '/') at = "";
    if (snprintf(joined, sizeof(joined), "%s%s%s", at, path[0] == '/' ? "" : "/", path) >= (int)sizeof(joined)) return 0;
    home = !strncmp(joined, "//w", 3) && (joined[3] == '/' || !joined[3]);
    if (home) p += 3;
    while (*p) {
        size_t length;
        while (*p == '/') ++p;
        length = strcspn(p, "/");
        if (!length || (length == 1u && p[0] == '.')) {
            p += length;
            continue;
        }
        if (length == 2u && p[0] == '.' && p[1] == '.') {
            while (used && full[--used] != '/') {}
        } else {
            if (used + length + 5u > capacity) return 0;
            full[used++] = '/';
            memcpy(full + used, p, length);
            used += length;
        }
        p += length;
    }
    if (home) {
        memmove(full + 3, full, used);
        memcpy(full, "//w", 3u);
        used += 3u;
    } else if (!used) full[used++] = '/';
    full[used] = '\0';
    if (process->family && !strncmp(full, BSD_WORKDIR, sizeof(BSD_WORKDIR) - 1u) && (full[sizeof(BSD_WORKDIR) - 1u] == '/' || !full[sizeof(BSD_WORKDIR) - 1u])) {
        memmove(full + 3, full + sizeof(BSD_WORKDIR) - 1u, used + 2u - sizeof(BSD_WORKDIR));
        memcpy(full, "//w", 3u);
    }
    return 1;
}

/* The host path of a guest path, there or not. */
static int freebsd_host_path(const xxemul_linux_process *process, const char *guest, char *host, size_t capacity)
{
    char full[1100];
    const char *relative = full, *root = process->root;
    size_t length;
    if (!*guest || !freebsd_full_path(process, NULL, guest, full, sizeof(full))) return 0;
    if (!strncmp(full, "//w", 3)) {
        relative += 3;
        root = process->workdir;
    } else {
        const char *mounted = xxemul_host_mounts_unix(&process->mounts, full, &relative);
        if (mounted) root = mounted;
        else if (!full[1] && !root[0]) root = process->workdir;
        else relative = full;
    }
    if (!root[0]) return 0;
    while (*relative == '/') ++relative;
    if (!*relative || xxemul_host_resolve(root, relative, host, capacity, 2) == 0u) {
        length = strlen(root);
        if (*relative) return 1;
        if (length >= capacity) return 0;
        memcpy(host, root, length + 1u);
        return 1;
    }
    return xxemul_host_resolve(root, relative, host, capacity, 1) == 0u;
}

/* 0 when there is nothing, 1 for a file, 2 for a folder. */
static int freebsd_find(xxemul_linux_process *process, const char *guest, char *host, size_t capacity, uint64_t *size)
{
    int kind;
    *size = 0;
    if (freebsd_host_path(process, guest, host, capacity)) {
        if (bsd_family_others(process)) freebsd_flush(process, host, 0); /* what another one has written so far */
        kind = xxemul_host_path_kind(host);
        if (kind == 2) {
            *size = 512;
            return 2;
        }
        if (kind == 1) return linux_host_size(process, guest, size);
    }
    snprintf(host, capacity, "%s", guest);
    return linux_host_size(process, guest, size); /* the program itself */
}

/* A guest path argument that may count from an open folder. */
static int bsd_has_links(const xxemul_linux_process *process);

static uint64_t freebsd_path_at(xxemul_linux_process *process, uint64_t directory, uint64_t address, char *path, size_t capacity)
{
    char given[1024];
    linux_file *file = linux_fd(process, (int)(int32_t)directory);
    if (!linux_guest_string(process, address, given, sizeof(given))) return linux_error(LINUX_EFAULT);
    if (!given[0]) return linux_error(LINUX_ENOENT);
    if (given[0] == '/' || (int32_t)directory == -100) snprintf(path, capacity, "%s", given);
    else if (file == NULL) return linux_error(LINUX_EBADF);
    else if (!file->directory) return linux_error(20); /* ENOTDIR */
    else if (bsd_has_links(process)) { /* ".." depends on the links before it */
        if (snprintf(path, capacity, "%s/%s", file->guest_path[1] ? file->guest_path : "", given) >= (int)capacity) return linux_error(36);
    } else if (!freebsd_full_path(process, file->guest_path, given, path, capacity)) return linux_error(36); /* ENAMETOOLONG */
    return 0;
}

static uint64_t freebsd_path_limit(uint64_t name)
{
    switch (name) {
        case 1: return 32767;  /* LINK_MAX */
        case 4: return 255;    /* NAME_MAX */
        case 5: return 1024;   /* PATH_MAX */
        case 6: return 512;    /* PIPE_BUF */
        case 7: case 8: return 1; /* CHOWN_RESTRICTED, NO_TRUNC */
        case 12: return 64;    /* FILESIZEBITS */
        case 10: case 14: case 16: case 17: return 4096; /* sizes and alignment of transfers */
        case 15: return 65536;
        case 18: return 1023;  /* SYMLINK_MAX */
        case 21: return 0;     /* no sparse files; below: no ACLs, no labels */
        case 58: case 59: case 60: case 63: case 64: return 0;
        default: return linux_error(LINUX_EINVAL);
    }
}

typedef struct freebsd_listing {
    linux_file *file;
    uint64_t parent, link_inode;
    int symbolic, fifo;
    int failed;
    int netbsd, openbsd, tux;
} freebsd_listing;

/* Append one struct dirent of FreeBSD 12, OpenBSD or NetBSD. */
static void freebsd_add_entry(void *context, const char *name, int directory)
{
    freebsd_listing *listing = (freebsd_listing *)context;
    linux_file *file = listing->file;
    size_t length = strlen(name), record = ((listing->netbsd ? 13u : listing->tux ? 19u : 24u) + length + 1u + 7u) & ~(size_t)7;
    uint64_t inode = listing->parent, next;
    uint8_t *p;
    const size_t at = file->size;
    size_t i;
    if (listing->failed || length > 255u) return;
    if (!linux_file_reserve(file, at + record)) { /* this sets the size too */
        listing->failed = 1;
        return;
    }
    if (strcmp(name, ".") && strcmp(name, "..")) { /* the number freebsd_inode gives for the whole path */
        inode = file->inode_hash;
        inode = (inode ^ '/') * UINT64_C(0x100000001b3);
        for (i = 0; i < length; ++i) inode = (inode ^ (uint8_t)name[i]) * UINT64_C(0x100000001b3);
        inode = (inode & UINT32_MAX) + 2u;
    }
    if (listing->link_inode) inode = listing->link_inode;
    p = file->data + at;
    next = at + record;
    if (listing->netbsd) {
        for (i = 0; i < 8u; ++i) p[i] = (uint8_t)(inode >> (i * 8u));
        p[8] = (uint8_t)record;
        p[9] = (uint8_t)(record >> 8);
        p[10] = (uint8_t)length;
        p[12] = listing->symbolic ? 10u : directory ? 4u : 8u;
        memcpy(p + 13, name, length);
        return;
    }
    for (i = 0; i < 8u; ++i) {
        p[i] = (uint8_t)(inode >> (i * 8u));
        p[8u + i] = (uint8_t)(next >> (i * 8u));
    }
    p[16] = (uint8_t)record;
    p[17] = (uint8_t)(record >> 8);
    p[18] = listing->fifo ? 1u : listing->symbolic ? 10u : directory ? 4u : 8u;
    if (listing->tux) {
        memcpy(p + 19, name, length);
        return;
    }
    p[listing->openbsd ? 19 : 20] = (uint8_t)length;
    memcpy(p + 24, name, length);
}

static void bsd_list_links(const xxemul_linux_process *process, freebsd_listing *listing);
static int tux_open_fifo(xxemul_linux_process *process, const char *path, uint64_t flags, uint64_t *result);
static uint64_t bsd_open_links(xxemul_linux_process *process, char *path, uint64_t flags);
static uint64_t bsd_create_link(xxemul_linux_process *process, uint32_t number, const uint64_t *args);
static int bsd_link_call(xxemul_linux_process *process, uint32_t number, const uint64_t *args, char *path, uint64_t *result);

static uint64_t freebsd_open_directory(xxemul_linux_process *process, const char *guest, const char *host)
{
    freebsd_listing listing;
    uint64_t fd = linux_open(process, "", 0, 1);
    linux_file *file = linux_fd(process, (int)fd);
    if (file == NULL) return fd;
    memset(&listing, 0, sizeof(listing));
    file->directory = 1;
    listing.netbsd = process->netbsd;
    listing.openbsd = process->openbsd;
    listing.tux = process->tux;
    file->writable = 0;
    if (!freebsd_full_path(process, NULL, guest, file->guest_path, sizeof(file->guest_path))) return linux_open_failed(process, (int)fd, 36);
    snprintf(file->host_path, sizeof(file->host_path), "%s", host);
    file->inode_hash = freebsd_path_hash(host);
    listing.file = file;
    listing.parent = freebsd_inode(host);
    freebsd_add_entry(&listing, ".", 1);
    freebsd_add_entry(&listing, "..", 1);
    if (!xxemul_host_directory_list(host, freebsd_add_entry, &listing)) return linux_open_failed(process, (int)fd, LINUX_EIO);
    if (process->family) bsd_list_links(process, &listing);
    if (listing.failed) return linux_open_failed(process, (int)fd, LINUX_EIO);
    return fd;
}

/* Whole records only, from the position of the descriptor. */
static uint64_t freebsd_getdirentries(xxemul_linux_process *process, int fd, uint64_t address, uint64_t count, uint64_t base)
{
    linux_file *file = linux_fd(process, fd);
    const unsigned smallest = process->netbsd ? 16u : 24u, at_record = process->netbsd ? 8u : 16u;
    size_t at, length = 0;
    if (file == NULL || !file->open) return linux_error(LINUX_EBADF);
    if (!file->directory) return linux_error(LINUX_EINVAL);
    if (base && !linux_guest_store(process, base, 8u, file->offset)) return linux_error(LINUX_EFAULT);
    if (file->offset >= file->size) return 0;
    at = (size_t)file->offset;
    while (at + length + smallest <= file->size) {
        const uint8_t *p = file->data + at + length;
        const size_t record = p[at_record] | (size_t)p[at_record + 1u] << 8;
        if (record < smallest || length + record > count || at + length + record > file->size) break;
        length += record;
    }
    if (!length) return linux_error(LINUX_EINVAL);
    if (!linux_guest_write(process, address, file->data + at, length)) return linux_error(LINUX_EFAULT);
    file->offset += length;
    return length;
}

static uint64_t freebsd_statfs(xxemul_linux_process *process, uint64_t address)
{
    uint8_t data[2344];
    memset(data, 0, sizeof(data));
    linux_put_value(process, data, 0, UINT32_C(0x20140518), 4);
    linux_put_value(process, data, 4, 0x35, 4);
    linux_put_value(process, data, 16, 4096, 8);
    linux_put_value(process, data, 24, 4096, 8);
    linux_put_value(process, data, 32, 1u << 20, 8);
    linux_put_value(process, data, 40, 1u << 19, 8);
    linux_put_value(process, data, 48, 1u << 19, 8);
    linux_put_value(process, data, 56, 1u << 20, 8);
    linux_put_value(process, data, 64, 1u << 19, 8);
    linux_put_value(process, data, 184, 255, 4);
    linux_put_value(process, data, 192, 1, 8);
    memcpy(data + 280, "ufs", 3u);
    memcpy(data + 296, "/dev/ada0p2", 11u);
    memcpy(data + 1320, "/", 1u);
    return linux_guest_write(process, address, data, sizeof(data)) ? 0 : linux_error(LINUX_EFAULT);
}

/* Files are written when they are closed: write those with this path now. */
static unsigned tux_mode(const xxemul_linux_process *process, const char *path, unsigned fallback);

static void freebsd_flush(xxemul_linux_process *process, const char *host, int forget)
{
    int i;
    for (i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (!file->used || !file->host_path[0] || strcmp(file->host_path, host)) continue;
        if (forget) {
            if (BSD_GUEST(process)) file->detached_mode = 010000u | bsd_get_mode(process, host);
            else if (process->tux) {
                file->detached_mode = tux_mode(process, host, 0);
                file->inode_hash = bsd_file_inode(process, host);
            }
            file->dirty = 0;
            file->host_path[0] = '\0';
        } else (void)linux_file_save(file);
    }
}

static uint64_t freebsd_open_path(xxemul_linux_process *process, const char *path, uint64_t guest_flags, uint64_t mode)
{
    char host[1100];
    uint64_t flags = guest_flags & 3u, size, fd;
    linux_file *file;
    int kind;
    /* Known and without an effect here: NONBLOCK, SYNC, NOFOLLOW, NOCTTY, DIRECT, CLOEXEC, VERIFY, SEARCH, PATH, RESOLVE_BENEATH. */
    if ((guest_flags & ~UINT64_C(0xf79fbf) /* with SHLOCK, EXLOCK: nobody else has a lock */) || (guest_flags & 3u) == 3u) return linux_error(LINUX_EINVAL);
    if (guest_flags & 0x200u) flags |= 0x40u;
    if (guest_flags & 0x400u) flags |= 0x200u;
    if (guest_flags & 0x8u) flags |= 0x400u;
    if (BSD_GUEST(process) && (!strcmp(path, "/dev/ptmx") || !strcmp(path, "/dev/ptm") || !strncmp(path, "/dev/pts/", 9)))
        return bsd_pty_open(process, path, (guest_flags & 4u) != 0, 0);
    if (!strcmp(path, "/dev/null") || (BSD_GUEST(process) && (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random")))) {
        fd = linux_open(process, "", 0, 1);
        file = linux_fd(process, (int)fd);
        if (file != NULL) file->discard = !strcmp(path, "/dev/null") ? 1 : 3;
        return fd;
    }
    kind = strncmp(path, "/dev/", 5) ? freebsd_find(process, path, host, sizeof(host), &size) : 0;
    if (kind == 2) {
        if (guest_flags & 3u) return linux_error(21); /* EISDIR */
        return freebsd_open_directory(process, path, host);
    }
    if (kind == 1) {
        if (guest_flags & 0x20000u) return linux_error(20); /* DIRECTORY: ENOTDIR */
        if ((guest_flags & 0xa00u) == 0xa00u) return linux_error(17); /* CREAT and EXCL: EEXIST */
        freebsd_flush(process, host, 0);
    }
    fd = linux_open(process, path, flags, 0);
    if (fd == linux_error(LINUX_EPERM)) return linux_error(LINUX_ENOENT); /* outside the folders the guest may see */
    file = linux_fd(process, (int)fd);
    if (file != NULL && file->dirty && !kind) (void)linux_file_save(file); /* the name is there from now on */
    if (file && !kind && (flags & 0x40u)) {
        if (process->tux) tux_notify(process, path, 0x100u, 0);
        else if (file->host_path[0]) {
            const uint64_t error = bsd_set_mode(process, file->host_path, mode & ~(process->bsd_umask ^ 022u));
            if (error) {
                (void)linux_close(process, (int)fd);
                return error;
            }
        }
    }
    return fd;
}

static uint64_t freebsd_open(xxemul_linux_process *process, uint64_t directory, uint64_t address, uint64_t guest_flags, uint64_t mode)
{
    char path[1100];
    uint64_t error = freebsd_path_at(process, directory, address, path, sizeof(path));
    linux_file *file;
    if (error) return error;
    if (process->family) {
        error = bsd_open_links(process, path, guest_flags);
        if (error) return error;
        if (process->tux && tux_open_fifo(process, path, guest_flags, &error)) return error;
    }
    error = freebsd_open_path(process, path, guest_flags, mode); /* or the descriptor */
    file = error < LINUX_MAX_FDS ? linux_fd(process, (int)error) : NULL;
    if (file != NULL) file->status = (unsigned)(((guest_flags & 3u) ^ 2u) | (guest_flags & 12u));
    if (error < LINUX_MAX_FDS && !process->netbsd && !process->openbsd) process->fd_cloexec[error] = (guest_flags & 0x100000u) != 0;
    return error;
}

/* The calls about names. Returns 0 when `number` is not one of them. */
static int freebsd_path_call(xxemul_linux_process *process, uint32_t number, const uint64_t *args, uint64_t *result)
{
    const uint64_t here = (uint32_t)-100;
    char path[1100], host[1100], other[1100];
    uint64_t size, directory = here, address = args[0];
    linux_file *file;
    int kind, read_only, done = 1;
    switch (number) {
        case 9: case 57: case 495: case 502:
            if (!BSD_GUEST(process)) return 0;
            *result = bsd_create_link(process, number, args);
            return 1;
        case 10: case 12: case 15: case 16: case 33: case 58: case 128: case 136: case 137: case 138: case 191: case 513: case 376: case 555: break;
        case 489: case 490: case 491: case 496: case 500: case 501: case 503: case 547: case 552:
            directory = args[0];
            address = args[1];
            break;
        case 13: /* fchdir */
            file = linux_fd(process, (int)(int32_t)args[0]);
            if (file == NULL) *result = linux_error(LINUX_EBADF);
            else if (!file->directory) *result = linux_error(20);
            else {
                snprintf(process->cwd, sizeof(process->cwd), "%s", file->guest_path);
                *result = 0;
            }
            return 1;
        default: return 0;
    }
    if (number == 552 && (args[3] & 0x4000u) && linux_guest_string(process, address, path, sizeof(path)) && !path[0]) { /* EMPTY_PATH */
        *result = freebsd_fstat(process, (int)(int32_t)args[0], args[2]);
        return 1;
    }
    *result = freebsd_path_at(process, directory, address, path, sizeof(path));
    if (*result) return 1;
    if (process->family && bsd_link_call(process, number, args, path, result)) return 1;
    if (!strcmp(path, "/dev/null") || !strcmp(path, "/dev/tty") ||
        (BSD_GUEST(process) && (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random") || !strcmp(path, "/dev/ptmx") || !strcmp(path, "/dev/ptm") || bsd_pty_master(process, path)))) {
        *result = number == 552 ? freebsd_stat(process, args[2], 0, 0020666u, 3u) : number == 33 || number == 376 || number == 489 ? 0 : linux_error(LINUX_EINVAL);
        return 1;
    }
    kind = freebsd_find(process, path, host, sizeof(host), &size);
    if ((number == 58 || number == 500) && !strcmp(path, "/proc/curproc/file")) return 0;
    if (!kind && number != 136 && number != 496) {
        *result = linux_error(LINUX_ENOENT);
        return 1;
    }
    *result = 0;
    read_only = kind == 1 && freebsd_host_path(process, path, other, sizeof(other)) && !strcmp(other, host) && linux_read_only(process, host);
    switch (number) {
        case 33: case 376: case 489: /* access, eaccess and faccessat: 2 is W_OK */
            if (read_only && (args[number == 489 ? 2 : 1] & 2u)) *result = linux_error(LINUX_EACCES);
            break;
        case 191: case 513: *result = freebsd_path_limit(args[1]); break; /* pathconf, lpathconf */
        case 552: *result = freebsd_stat(process, args[2], size, (kind == 2 ? 0040000u : 0100000u) | (bsd_get_mode(process, host) & ~(read_only ? 0222u : 0u)), bsd_file_inode(process, host)); break;
        case 15: case 490: /* chmod and fchmodat */
            *result = bsd_set_mode(process, host, args[number == 490 ? 2 : 1]);
            break;
        case 555: *result = freebsd_statfs(process, args[1]); break;
        case 58: case 500: *result = linux_error(LINUX_EINVAL); break; /* the final component is a regular file */
        case 12: /* chdir */
            if (kind != 2) *result = linux_error(20);
            else if (!freebsd_full_path(process, NULL, path, other, sizeof(other)) || !linux_copy_string(process->cwd, sizeof(process->cwd), other)) *result = linux_error(36);
            break;
        case 136: case 496: /* mkdir */
            if (kind) *result = linux_error(17);
            else if (!freebsd_host_path(process, path, host, sizeof(host))) *result = linux_error(LINUX_ENOENT);
            else if (xxemul_host_directory_create(host)) *result = linux_error(LINUX_EACCES);
            else {
                if (process->tux) tux_notify(process, path, 0x40000100u, 0);
                *result = bsd_set_mode(process, host, args[number == 496 ? 2 : 1] & ~(process->bsd_umask ^ 022u));
            }
            break;
        case 503: case 10: case 137: /* unlink, rmdir */
            if (number == 137 || (number == 503 && (args[2] & 0x800u))) {
                if (kind != 2) *result = linux_error(20);
                else if (xxemul_host_directory_remove(host)) *result = linux_error(39); /* ENOTEMPTY */
            } else if (kind == 2) *result = linux_error(LINUX_EPERM);
            else if (xxemul_host_file_remove(host)) *result = linux_error(LINUX_EACCES);
            if (!*result) freebsd_flush(process, host, 1);
            if (process->tux && !*result) tux_notify(process, path, kind == 2 ? 0x40000200u : 0x200u, 0);
            if (process->family && !*result) bsd_forget_mode(process, host);
            break;
        case 128: case 501: { /* rename */
            char source[1100];
            if (process->tux) linux_copy_string(source, sizeof(source), path);
            *result = freebsd_path_at(process, number == 501 ? args[2] : here, args[number == 501 ? 3 : 1], path, sizeof(path));
            if (*result) break;
            freebsd_flush(process, host, 0);
            if (!freebsd_host_path(process, path, other, sizeof(other))) *result = linux_error(LINUX_ENOENT);
            else if (strcmp(host, other)) {
                if (!(kind == 2 ? xxemul_host_file_rename(host, other) == 0 : xxemul_host_file_replace(host, other, 1))) *result = linux_error(LINUX_EACCES);
                else {
                    freebsd_flush(process, other, 1);
                    if (process->family) bsd_move_modes(process, host, other);
                }
            }
            if (process->tux && !*result && strcmp(host, other)) tux_notify_move(process, source, path, kind == 2 ? 0x40000000u : 0);
            break;
        }
        default: break; /* chown and utimes: nothing to refuse, nothing kept */
    }
    return done;
}
