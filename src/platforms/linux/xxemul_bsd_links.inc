/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The guest family owns the additional names. A symbolic link keeps the
 * target as written. Hard links share one ordinary host file, whose entry
 * holds its host path for stat. Aliases name that file by its guest path.
 * Only ordinary guest paths go through the existing host path resolver. */
static void bsd_links_free(bsd_link_entry *entry)
{
    while (entry) {
        bsd_link_entry *next = entry->next;
        free(entry);
        entry = next;
    }
}

static bsd_link_entry *bsd_link_at(const xxemul_linux_process *process, const char *name)
{
    bsd_link_entry *entry;
    for (entry = process->family->links; entry; entry = entry->next)
        if (!strcmp(entry->name, name)) return entry;
    return NULL;
}

static int tux_fifo_live(const xxemul_linux_process *process, uint64_t inode);

/* A promoted hard link keeps its original inode, even when the guest
 * subsequently creates another file at the vacated path. */
static uint64_t bsd_new_inode(const xxemul_linux_process *process, const char *path)
{
    uint64_t inode = freebsd_inode(path);
    for (;;) {
        const bsd_link_entry *entry;
        for (entry = process->family ? process->family->links : NULL; entry; entry = entry->next)
            if (entry->inode == inode) break;
        if (!entry && (!process->tux || !tux_fifo_live(process, inode))) return inode;
        ++inode;
    }
}

static uint64_t bsd_file_inode(const xxemul_linux_process *process, const char *path)
{
    const bsd_link_entry *entry;
    for (entry = process->family ? process->family->links : NULL; entry; entry = entry->next)
        if (entry->kind == BSD_LINK_FILE && !strcmp(entry->target, path)) return entry->inode;
    return bsd_new_inode(process, path);
}

static unsigned bsd_link_count(const xxemul_linux_process *process, uint64_t inode)
{
    const bsd_link_entry *entry;
    unsigned count = 0;
    for (entry = process->family ? process->family->links : NULL; entry; entry = entry->next)
        if (entry->inode == inode) ++count;
    return count ? count : 1u;
}

static int bsd_link_child(const char *folder, const char *name)
{
    const size_t n = !strcmp(folder, "/") ? 0u : strlen(folder);
    return !strncmp(folder, name, n) && name[n] == '/' && !strchr(name + n + 1u, '/');
}

static void bsd_list_links(const xxemul_linux_process *process, freebsd_listing *listing)
{
    const bsd_link_entry *entry;
    for (entry = process->family->links; entry; entry = entry->next) {
        if (entry->kind == BSD_LINK_FILE || !bsd_link_child(listing->file->guest_path, entry->name)) continue;
        listing->link_inode = entry->inode;
        listing->fifo = entry->kind == TUX_LINK_FIFO;
        listing->symbolic = entry->kind == BSD_LINK_SYMLINK;
        freebsd_add_entry(listing, strrchr(entry->name, '/') + 1, 0);
    }
}

/* What bsd_resolve_links does with a symbolic link as the last component. */
enum {
    BSD_NAME_ONLY = -2, /* keep it, also before a slash at the end */
    BSD_NAME_FILE = -1, /* keep it; a slash at the end is an error */
    BSD_NAME_KEEP = 0,  /* keep it; a slash at the end asks for the folder */
    BSD_NAME_FOLLOW = 1
};

/* Walk the components as the system does: ".." after a link leaves the
 * folder the link names, and a relative target starts beside the link. */
static uint64_t bsd_resolve_links(xxemul_linux_process *process, char *path, int follow)
{
    char rest[2200], expanded[2200], done[1100], name[1100];
    const char *p = rest;
    unsigned depth = 0;
    uint64_t size;
    int slash = 0;
    if (!freebsd_full_path(process, NULL, ".", done, sizeof(done))) return linux_error(36);
    strcpy(rest, path);
    for (;;) {
        const bsd_link_entry *entry;
        size_t n;
        int last;
        if (p == rest && rest[0] == '/') {
            const int home = !strncmp(rest, "//w", 3) && (rest[3] == '/' || !rest[3]);
            strcpy(done, home ? "//w" : "/");
            if (home) p += 3;
        }
        while (*p == '/') ++p;
        n = strcspn(p, "/");
        if (!n) break;
        if (n >= 1024u) return linux_error(36);
        memcpy(name, p, n);
        name[n] = '\0';
        p += n;
        slash = *p == '/';
        last = !p[strspn(p, "/")];
        if (!strcmp(name, ".")) continue;
        if (!freebsd_full_path(process, done[1] ? done : "", name, done, sizeof(done))) return linux_error(36);
        if (!strcmp(name, "..")) continue;
        for (entry = process->family->links; entry; entry = entry->next)
            if (entry->kind != BSD_LINK_FILE && !strcmp(entry->name, done)) break;
        if (!entry) continue;
        if (entry->kind == BSD_LINK_SYMLINK) {
            if (last && slash && follow == BSD_NAME_FILE) return linux_error(20);
            if (last && follow != BSD_NAME_FOLLOW && (!slash || follow == BSD_NAME_ONLY)) break;
            if (++depth > 40u) return linux_error(40);
            if (snprintf(expanded, sizeof(expanded), "%s%s", entry->target, p) >= (int)sizeof(expanded)) return linux_error(36);
            strcpy(rest, expanded);
            p = rest;
            if (!freebsd_full_path(process, done, "..", done, sizeof(done))) return linux_error(36);
            continue;
        }
        if (slash) return linux_error(20);
        if (entry->kind == BSD_LINK_ALIAS && follow == BSD_NAME_FOLLOW) strcpy(done, entry->target);
        break;
    }
    if (slash && freebsd_find(process, done, name, sizeof(name), &size) == 1) return linux_error(20);
    strcpy(path, done);
    return 0;
}

static int bsd_has_links(const xxemul_linux_process *process)
{
    return process->family && process->family->links;
}

static uint64_t bsd_follow_links(xxemul_linux_process *process, char *path)
{
    return bsd_has_links(process) ? bsd_resolve_links(process, path, BSD_NAME_FOLLOW) : 0;
}

static uint64_t bsd_open_links(xxemul_linux_process *process, char *path, uint64_t flags)
{
    const int exclusive = (flags & 0xa00u) == 0xa00u;
    bsd_link_entry *entry;
    uint64_t error;
    if (!process->family->links) return 0;
    error = bsd_resolve_links(process, path, !exclusive && !(flags & 0x100u));
    if (error) return error;
    entry = bsd_link_at(process, path);
    if (!entry) return 0;
    if (exclusive) return linux_error(17);
    if (entry->kind == BSD_LINK_SYMLINK) return linux_error(40);
    if (entry->kind == BSD_LINK_ALIAS) strcpy(path, entry->target);
    return 0;
}

static uint64_t bsd_link_parent(xxemul_linux_process *process, const char *path)
{
    char folder[1100], host[1100];
    uint64_t size;
    char *end;
    int kind;
    strcpy(folder, path);
    end = strrchr(folder, '/');
    if (!end || !end[1] || !strcmp(path, "//w")) return linux_error(17);
    if (strlen(end + 1u) > 255u) return linux_error(36);
    if (end == folder) ++end;
    *end = '\0';
    kind = freebsd_find(process, folder, host, sizeof(host), &size);
    return kind == 2 ? 0 : linux_error(kind ? 20 : LINUX_ENOENT);
}

static uint64_t bsd_create_link(xxemul_linux_process *process, uint32_t number, const uint64_t *args)
{
    const uint64_t here = (uint32_t)-100;
    const int symbolic = number == 57 || number == 502;
    const unsigned at = number == 495 ? 3u : number == 502 ? 2u : 1u;
    const unsigned follow = process->openbsd ? 4u : 0x400u;
    char target[1100], name[1100], host[1100];
    uint64_t error, size;
    bsd_link_entry *entry, *source = NULL;
    if (number == 495 && ((uint32_t)args[4] & ~follow)) return linux_error(LINUX_EINVAL);
    if (symbolic) {
        if (!linux_guest_string(process, args[0], target, 1024u)) return linux_error(LINUX_EFAULT);
        if (!target[0]) return linux_error(LINUX_ENOENT);
    } else {
        error = freebsd_path_at(process, number == 495 ? args[0] : here, args[number == 495], target, sizeof(target));
        if (error) return error;
        error = bsd_resolve_links(process, target, number == 9 || (args[4] & follow));
        if (error) return error;
        source = bsd_link_at(process, target);
        if (source && source->kind == BSD_LINK_ALIAS) {
            strcpy(target, source->target);
            source = bsd_link_at(process, target);
        }
    }
    error = freebsd_path_at(process, at == 1u ? here : args[at - 1u], args[at], name, sizeof(name));
    if (error) return error;
    error = bsd_resolve_links(process, name, BSD_NAME_ONLY);
    if (error) return error;
    if (bsd_link_at(process, name) || freebsd_find(process, name, host, sizeof(host), &size)) return linux_error(17);
    error = bsd_link_parent(process, name);
    if (error) return error;
    if (!freebsd_host_path(process, name, host, sizeof(host))) return linux_error(LINUX_ENOENT);
    if (!symbolic && !source) {
        const int kind = freebsd_find(process, target, host, sizeof(host), &size);
        if (!kind) return linux_error(LINUX_ENOENT);
        if (kind == 2) return linux_error(LINUX_EPERM);
    }
    entry = (bsd_link_entry *)calloc(1u, sizeof(*entry));
    if (!entry) return linux_error(LINUX_ENOMEM);
    if (!symbolic && !source) {
        source = (bsd_link_entry *)calloc(1u, sizeof(*source));
        if (!source) { free(entry); return linux_error(LINUX_ENOMEM); }
        source->inode = bsd_new_inode(process, host);
        strcpy(source->name, target);
        strcpy(source->target, host);
        source->next = process->family->links;
        process->family->links = source;
    }
    entry->kind = symbolic || source->kind == BSD_LINK_SYMLINK ? BSD_LINK_SYMLINK : BSD_LINK_ALIAS;
    if (source && source->kind == TUX_LINK_FIFO) {
        entry->kind = TUX_LINK_FIFO;
        entry->fifo_mode = source->fifo_mode;
    }
    entry->inode = symbolic ? bsd_new_inode(process, name) : source->inode;
    strcpy(entry->name, name);
    strcpy(entry->target, source && source->kind == BSD_LINK_SYMLINK ? source->target : target);
    entry->next = process->family->links;
    process->family->links = entry;
    if (process->tux) tux_notify(process, name, 0x100u, 0);
    return 0;
}

static void bsd_drop_link(xxemul_linux_process *process, bsd_link_entry *entry)
{
    bsd_link_entry **slot = &process->family->links;
    while (*slot != entry) slot = &(*slot)->next;
    *slot = entry->next;
    free(entry);
}

static void bsd_move_links(xxemul_linux_process *process, const char *from, const char *to, const char *host, const char *other)
{
    bsd_link_entry *entry;
    for (entry = process->family->links; entry; entry = entry->next) {
        bsd_move_name(entry->name, sizeof(entry->name), from, to);
        if (entry->kind == BSD_LINK_ALIAS) bsd_move_name(entry->target, sizeof(entry->target), from, to);
        if (entry->kind == BSD_LINK_FILE) bsd_move_name(entry->target, sizeof(entry->target), host, other);
    }
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (file->used && file->directory) bsd_move_name(file->guest_path, sizeof(file->guest_path), from, to);
    }
    bsd_move_name(process->cwd, sizeof(process->cwd), from, to);
    bsd_move_modes(process, host, other);
}

/* If the original is removed, move the bytes and open file descriptions to
 * a remaining name. Removing a virtual alias never removes the host file. */
static uint64_t bsd_remove_link(xxemul_linux_process *process, bsd_link_entry *entry)
{
    if (entry->kind == BSD_LINK_FILE) {
        bsd_link_entry *alias;
        char host[1100], other[1100], old[1100];
        strcpy(old, entry->name);
        if (!freebsd_host_path(process, old, host, sizeof(host))) return linux_error(LINUX_ENOENT);
        for (alias = process->family->links; alias; alias = alias->next)
            if (alias->kind == BSD_LINK_ALIAS && !strcmp(alias->target, old)) break;
        if (alias) {
            if (!freebsd_host_path(process, alias->name, other, sizeof(other))) return linux_error(LINUX_ENOENT);
            freebsd_flush(process, host, 0);
            if (xxemul_host_file_rename(host, other)) return linux_error(LINUX_EACCES);
            bsd_move_links(process, old, alias->name, host, other);
            bsd_drop_link(process, alias);
            return 0;
        }
        if (xxemul_host_file_remove(host)) return linux_error(LINUX_EACCES);
        freebsd_flush(process, host, 1);
        bsd_forget_mode(process, host);
    }
    bsd_drop_link(process, entry);
    return 0;
}

static uint64_t bsd_rename_link(xxemul_linux_process *process, uint32_t number, const uint64_t *args, const char *from, bsd_link_entry *entry)
{
    char to[1100], host[1100], other[1100];
    uint64_t size, error;
    bsd_link_entry *dest;
    int kind, exists;
    error = freebsd_path_at(process, number == 501 ? args[2] : (uint32_t)-100, args[number == 501 ? 3 : 1], to, sizeof(to));
    if (error) return error;
    error = bsd_resolve_links(process, to, BSD_NAME_FILE);
    if (error) return error;
    kind = freebsd_find(process, from, host, sizeof(host), &size);
    if (!kind && !entry) return linux_error(LINUX_ENOENT);
    dest = bsd_link_at(process, to);
    if (!strcmp(from, to) || (entry && dest && entry->inode == dest->inode)) return 0;
    error = bsd_link_parent(process, to);
    if (error) return error;
    exists = freebsd_find(process, to, other, sizeof(other), &size);
    if (exists == 2 && kind != 2) return linux_error(21);
    if (kind == 2 && (dest || exists == 1)) return linux_error(20);
    if (!freebsd_host_path(process, to, other, sizeof(other))) return linux_error(LINUX_ENOENT);
    if (!kind) {
        if (dest) {
            error = bsd_remove_link(process, dest);
            if (error) return error;
        } else if (exists) {
            if (xxemul_host_file_remove(other)) return linux_error(LINUX_EACCES);
            freebsd_flush(process, other, 1);
            bsd_forget_mode(process, other);
        }
        if (process->tux) tux_notify_move(process, from, to, 0);
        strcpy(entry->name, to);
        return 0;
    }
    if (dest && dest->kind == BSD_LINK_FILE && bsd_link_count(process, dest->inode) > 1u) {
        error = bsd_remove_link(process, dest);
        if (error) return error;
        dest = NULL;
    }
    freebsd_flush(process, host, 0);
    if (kind == 2 ? xxemul_host_file_rename(host, other) : !xxemul_host_file_replace(host, other, 1)) return linux_error(LINUX_EACCES);
    if (dest) bsd_drop_link(process, dest);
    freebsd_flush(process, other, 1);
    bsd_move_links(process, from, to, host, other);
    if (process->tux) tux_notify_move(process, from, to, kind == 2 ? 0x40000000u : 0);
    return 0;
}

static void tux_fifo_chmod(xxemul_linux_process *process, uint64_t inode, unsigned mode);

/* Return 1 for an operation completed here, otherwise leave the resolved
 * name for the ordinary host-backed operation. */
static int bsd_link_call(xxemul_linux_process *process, uint32_t number, const uint64_t *args, char *path, uint64_t *result)
{
    const int readlink = number == 58 || number == 500, rename = number == 128 || number == 501;
    const int remove = number == 10 || number == 137 || number == 503;
    const int rmdir = number == 137 || (number == 503 && (args[2] & 0x800u));
    const int mkdir = number == 136 || number == 496;
    const int nofollow = !process->tux && (number == 552 || number == 490 || number == 489) && (args[3] & (process->openbsd ? 2u : 0x200u));
    bsd_link_entry *entry;
    if (!process->family->links) return 0;
    *result = bsd_resolve_links(process, path, mkdir ? BSD_NAME_ONLY : rename || remove ? BSD_NAME_FILE : readlink || nofollow ? BSD_NAME_KEEP : BSD_NAME_FOLLOW);
    if (*result) return 1;
    entry = bsd_link_at(process, path);
    if (rename) {
        *result = bsd_rename_link(process, number, args, path, entry);
        return 1;
    }
    if (!entry) {
        if (rmdir) {
            for (entry = process->family->links; entry; entry = entry->next)
                if (bsd_link_child(path, entry->name)) { *result = linux_error(39); return 1; }
        }
        return 0;
    }
    if (mkdir) *result = linux_error(17);
    else if (remove) {
        *result = rmdir ? linux_error(20) : bsd_remove_link(process, entry);
        if (process->tux && !*result) tux_notify(process, path, 0x200u, 0);
    } else if (readlink) {
        const uint64_t *a = args + (number == 500);
        size_t length = strlen(entry->target);
        if (a[2] < length) length = (size_t)a[2];
        if (entry->kind != BSD_LINK_SYMLINK) *result = linux_error(LINUX_EINVAL);
        else *result = linux_guest_write(process, a[1], entry->target, length) ? length : linux_error(LINUX_EFAULT);
    } else if (entry->kind == TUX_LINK_FIFO) {
        *result = 0;
        if (number == 15 || number == 490) tux_fifo_chmod(process, entry->inode, (unsigned)args[number == 490 ? 2 : 1]);
        else if (number == 12) *result = linux_error(20);
    } else if (entry->kind == BSD_LINK_SYMLINK) {
        *result = number == 552 ? freebsd_stat(process, args[2], strlen(entry->target), 0120777u, entry->inode) :
                  number == 489 ? 0 : linux_error(95);
    } else {
        if (entry->kind == BSD_LINK_ALIAS) strcpy(path, entry->target);
        return 0;
    }
    return 1;
}
