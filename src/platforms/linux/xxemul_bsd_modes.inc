/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Host files provide the bytes. Keep BSD permission bits in the process
 * family so fork and exec see the same modes, including on Windows hosts.
 * The key is the resolved path used by the file descriptions. */
static void bsd_modes_free(bsd_mode_entry *entry)
{
    while (entry) {
        bsd_mode_entry *next = entry->next;
        free(entry);
        entry = next;
    }
}

static bsd_mode_entry **bsd_mode_slot(bsd_family *family, const char *path)
{
    bsd_mode_entry **slot = &family->modes;
    while (*slot && strcmp((*slot)->path, path)) slot = &(*slot)->next;
    return slot;
}

static unsigned bsd_get_mode(const xxemul_linux_process *process, const char *path)
{
    const bsd_mode_entry *entry = process->family ? *bsd_mode_slot(process->family, path) : NULL;
    return entry ? entry->mode : 0755u; /* the existing default for an imported file */
}

/* The host does not allow writing to this file, and the guest has not
 * given itself the permission with chmod since then. */
static int linux_read_only(const xxemul_linux_process *process, const char *host)
{
    const bsd_mode_entry *entry = process->family ? *bsd_mode_slot(process->family, host) : NULL;
    uint16_t attributes = 0;
    return !(entry && (entry->mode & 0200u)) && xxemul_host_file_dos_attributes(host, &attributes, 0) && (attributes & 0x11u) == 1u;
}

/* A Linux guest keeps the inferred type and permissions until chmod. */
static unsigned tux_mode(const xxemul_linux_process *process, const char *path, unsigned fallback)
{
    const bsd_mode_entry *entry = process->family ? *bsd_mode_slot(process->family, path) : NULL;
    return entry ? (fallback ? fallback & 0170000u : 010000u) | entry->mode : fallback;
}

static uint64_t bsd_set_mode(xxemul_linux_process *process, const char *path, uint64_t mode)
{
    bsd_mode_entry **slot;
    if (!process->family || !path[0]) return linux_error(95);
    slot = bsd_mode_slot(process->family, path);
    if (!*slot) {
        bsd_mode_entry *entry = (bsd_mode_entry *)calloc(1u, sizeof(*entry));
        if (!entry) return linux_error(LINUX_ENOMEM);
        if (!linux_copy_string(entry->path, sizeof(entry->path), path)) {
            free(entry);
            return linux_error(36);
        }
        *slot = entry;
    }
    (*slot)->mode = (unsigned)mode & 07777u;
    return 0;
}

static void bsd_forget_mode(xxemul_linux_process *process, const char *path)
{
    bsd_mode_entry **slot = bsd_mode_slot(process->family, path);
    if (*slot) {
        bsd_mode_entry *old = *slot;
        *slot = old->next;
        free(old);
    }
}

/* Renaming a directory also moves the metadata of its descendants. */
static void bsd_move_name(char *path, size_t capacity, const char *from, const char *to)
{
    const size_t n = strlen(from), m = strlen(to);
    if (strncmp(path, from, n) || (path[n] && path[n] != '/' && path[n] != '\\')) return;
    if (m + strlen(path + n) >= capacity) return;
    memmove(path + m, path + n, strlen(path + n) + 1u);
    memcpy(path, to, m);
}

static void bsd_move_modes(xxemul_linux_process *process, const char *from, const char *to)
{
    bsd_mode_entry *entry;
    bsd_forget_mode(process, to);
    for (entry = process->family->modes; entry; entry = entry->next)
        bsd_move_name(entry->path, sizeof(entry->path), from, to);
    for (int i = 3; i < LINUX_FILES_END(process); ++i) {
        linux_file *file = &process->files[i];
        if (file->used && file->host_path[0]) {
            bsd_move_name(file->host_path, sizeof(file->host_path), from, to);
            if (file->directory) file->inode_hash = freebsd_path_hash(file->host_path);
        }
    }
}
