/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Save-state of the Linux/FreeBSD ELF process. Included by xxemul_linux.c.
 *
 * "LNX " payload (little-endian):
 *   u32   sizeof(xxemul_linux_process)
 *   raw   the process with every pointer and host switch zeroed: the ABI flags,
 *         exit/exec record, brk and mmap cursors, TLS bases, paths, auxv, the
 *         descriptor table, the mapping table, syscall statistics and the
 *         mount point of the FAT image (prefix, host path, access)
 *   u64   size of the program image (self_data), u64 its FNV-1a hash. The image
 *         itself is not stored: a state loads only into a machine created from
 *         the same ELF, whose image, loader graph and symbol table stay live
 *   exec_argc strings, then exec_envc strings (the pending execve vectors)
 *   u8    an execve image is owned; then u64 size and the bytes
 *   per file description, in index order: u8 in use, and then the raw structure
 *         (flags, size, offset, serial port, path), u64 size and the content
 *   per used mapping, in index order: a bitmap with one bit per 4 KiB page
 *         (1 = stored), then the stored pages; absent pages are all zero
 *   u32   size of the ELF loader cursor (0 without a primary ET_DYN image) and
 *         the cursor (xxemul_elf_primary_save_cursor)
 *   optional guest metadata: u32 mode count, then pairs of u32 mode and path string
 *         and optional u32 link count, then u32 kind, u64 inode, name and target strings
 *         (for a Linux FIFO the target is empty, followed by its u32 permissions)
 *
 * The Linux file model reads a whole file at open and writes it back at close,
 * so a description owns no host handle: its content travels in the state and
 * nothing is re-opened on load. A dirty description is written to its host path
 * (or into the FAT image) when the restored guest closes it, as it would have
 * been without the save. The FAT image is re-mounted by path; a live image with
 * the same path and access is kept.
 *
 * Not covered: the successor of an execve (it runs another image than the one
 * the frontend loads, so its state could never be matched to a machine); a save
 * of such a process is refused. */

#define LINUX_STATE_PAGE ((size_t)LINUX_PAGE)

typedef struct linux_state_prepared {
    xxemul_linux_process *process; /* detached replacement; owns its buffers */
    bsd_mode_entry *modes;
    bsd_link_entry *links;
    int image_reused;              /* process->image is the live process's object */
    uint8_t *cursor;               /* ELF loader cursor, checked against the live loader */
    size_t cursor_size;
} linux_state_prepared;

static uint64_t linux_state_hash(const uint8_t *bytes, size_t size)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    size_t index;
    for (index = 0u; index < size; ++index) {
        hash ^= bytes[index];
        hash *= UINT64_C(0x100000001b3);
    }
    return hash;
}

/* Every pointer and host-owned switch of a process, cleared. */
static void linux_state_clear_pointers(xxemul_linux_process *process)
{
    size_t index;
    process->emulator = NULL;
    for (index = 0u; index <= LINUX_MAX_EXEC_STRINGS; ++index) {
        process->exec_argv[index] = NULL;
        process->exec_envp[index] = NULL;
    }
    process->exec_owned_image = NULL;
    process->self_data = NULL;
    process->fast_memory = NULL;
    process->files = NULL;
    process->family = NULL;
    process->vfork_child = process->vfork_parent = NULL;
    for (index = 0u; index < LINUX_MAX_MAPS; ++index) process->maps[index].data = NULL;
    process->output = NULL;
    process->output_context = NULL;
    memset(&process->mounts, 0, sizeof(process->mounts));
    process->syscall_stats_enabled = 0; /* a diagnostic switch of the host environment */
    process->image = NULL;
    process->stopped = process->stop_report = 0; /* alone, it runs */
}

static int linux_state_page_stored(const uint8_t *page)
{
    size_t index;
    for (index = 0u; index < LINUX_STATE_PAGE; ++index)
        if (page[index]) return 1;
    return 0;
}

static void linux_state_put_pages(xxemul_state_buffer *out, const uint8_t *data, size_t size)
{
    size_t pages = size / LINUX_STATE_PAGE;
    size_t bitmap_size = (pages + 7u) / 8u;
    size_t bitmap_offset = out->size, index;
    if (!xxemul_state_reserve(out, bitmap_size)) return;
    memset(out->data + bitmap_offset, 0, bitmap_size);
    for (index = 0u; index < pages; ++index) {
        const uint8_t *page = data + index * LINUX_STATE_PAGE;
        if (!linux_state_page_stored(page)) continue;
        xxemul_state_put(out, page, LINUX_STATE_PAGE);
        if (out->failed) return;
        out->data[bitmap_offset + index / 8u] |= (uint8_t)(1u << (index % 8u));
    }
}

/* Expands a page stream into `target` (zero-filled storage of `size` bytes). */
static int linux_state_get_pages(xxemul_state_cursor *cursor, uint8_t *target, size_t size)
{
    size_t pages = size / LINUX_STATE_PAGE;
    const uint8_t *bitmap = xxemul_state_take(cursor, (pages + 7u) / 8u);
    size_t index;
    if (!bitmap) return 0;
    for (index = 0u; index < pages; ++index) {
        const uint8_t *page;
        if (!(bitmap[index / 8u] & (1u << (index % 8u)))) continue;
        page = xxemul_state_take(cursor, LINUX_STATE_PAGE);
        if (!page) return 0;
        memcpy(target + index * LINUX_STATE_PAGE, page, LINUX_STATE_PAGE);
    }
    return 1;
}

xxemul_status xxemul_linux_state_save(xxemul *emulator, xxemul_state_buffer *out, char *error, size_t error_size)
{
    xxemul_linux_process *process = emulator ? emulator->linux_process : NULL;
    xxemul_linux_process *copy;
    uint8_t cursor[XXEMUL_ELF_PRIMARY_CURSOR_SIZE];
    size_t cursor_size, index;

    if (!process) {
        xxemul_state_message(error, error_size, "The machine has no Linux/FreeBSD process");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    if (process->exec_successor) {
        xxemul_state_message(error, error_size,
                             "Save state is not supported after the guest replaced its program with execve");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    if (process->family && (process->family->count > 1u || process->family->zombies)) {
        xxemul_state_message(error, error_size, "Save state is not supported while the guest has more than one process");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    if (process->image && !process->image_path[0]) {
        xxemul_state_message(error, error_size, "The path of the mounted disk image is too long to record in a state");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    copy = (xxemul_linux_process *)malloc(sizeof(*copy));
    if (!copy) {
        xxemul_state_message(error, error_size, "Out of memory while saving the Linux process");
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    memcpy(copy, process, sizeof(*copy));
    linux_state_clear_pointers(copy);
    if (!process->image) {
        copy->image_writable = 0;
        memset(copy->image_prefix, 0, sizeof(copy->image_prefix));
        memset(copy->image_path, 0, sizeof(copy->image_path));
    }
    xxemul_state_put_u32(out, (uint32_t)sizeof(*copy));
    xxemul_state_put(out, copy, sizeof(*copy));
    free(copy);

    xxemul_state_put_u64(out, (uint64_t)process->self_size);
    xxemul_state_put_u64(out, linux_state_hash(process->self_data, process->self_size));
    for (index = 0u; index < process->exec_argc; ++index) xxemul_state_put_string(out, process->exec_argv[index]);
    for (index = 0u; index < process->exec_envc; ++index) xxemul_state_put_string(out, process->exec_envp[index]);
    xxemul_state_put_u8(out, process->exec_owned_image != NULL);
    if (process->exec_owned_image) {
        xxemul_state_put_u64(out, (uint64_t)process->exec_owned_size);
        xxemul_state_put(out, process->exec_owned_image, process->exec_owned_size);
    }
    for (index = 3u; index < LINUX_MAX_FILES; ++index) {
        const linux_file *file = &process->files[index];
        linux_file plain;
        xxemul_state_put_u8(out, file->used != 0);
        if (!file->used) continue;
        memcpy(&plain, file, sizeof(plain));
        plain.image = NULL;
        plain.data = NULL;
        plain.capacity = plain.size; /* the allocation is a host detail */
        xxemul_state_put(out, &plain, sizeof(plain));
        xxemul_state_put_u64(out, (uint64_t)file->size);
        xxemul_state_put(out, file->data, file->size);
    }
    for (index = 0u; index < LINUX_MAX_MAPS; ++index) {
        const linux_map *map = &process->maps[index];
        if (map->used) linux_state_put_pages(out, map->data, (size_t)map->size);
    }
    cursor_size = xxemul_elf_primary_save_cursor(emulator, cursor, sizeof(cursor));
    xxemul_state_put_u32(out, (uint32_t)cursor_size);
    xxemul_state_put(out, cursor, cursor_size);
    if (process->family && (process->family->modes || process->family->links)) {
        const bsd_mode_entry *entry;
        uint32_t count = 0;
        for (entry = process->family->modes; entry; entry = entry->next) ++count;
        xxemul_state_put_u32(out, count);
        for (entry = process->family->modes; entry; entry = entry->next) {
            xxemul_state_put_u32(out, entry->mode);
            xxemul_state_put_string(out, entry->path);
        }
        if (process->family->links) {
            const bsd_link_entry *link;
            count = 0;
            for (link = process->family->links; link; link = link->next) ++count;
            xxemul_state_put_u32(out, count);
            for (link = process->family->links; link; link = link->next) {
                xxemul_state_put_u32(out, link->kind);
                xxemul_state_put_u64(out, link->inode);
                xxemul_state_put_string(out, link->name);
                xxemul_state_put_string(out, link->target);
                if (link->kind == TUX_LINK_FIFO) xxemul_state_put_u32(out, link->fifo_mode);
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

/* Frees a detached replacement. The live process and (when reused) its image are not touched. */
void xxemul_linux_state_discard(void *opaque)
{
    linux_state_prepared *prepared = (linux_state_prepared *)opaque;
    xxemul_linux_process *process;
    size_t index;
    if (!prepared) return;
    bsd_modes_free(prepared->modes);
    bsd_links_free(prepared->links);
    process = prepared->process;
    if (process) {
        for (index = 0u; process->files && index < LINUX_MAX_FILES; ++index) free(process->files[index].data);
        free(process->files);
        for (index = 0u; index < LINUX_MAX_MAPS; ++index) free(process->maps[index].data);
        for (index = 0u; index < LINUX_MAX_EXEC_STRINGS; ++index) {
            free(process->exec_argv[index]);
            free(process->exec_envp[index]);
        }
        free(process->exec_owned_image);
        if (process->image && !prepared->image_reused) xxemul_fat_close(process->image);
        free(process);
    }
    free(prepared->cursor);
    free(prepared);
}

/* Force a terminator into a fixed text field read from a file. */
#define LINUX_STATE_TERMINATE(field) ((field)[sizeof(field) - 1u] = '\0')

/* A descriptor's stored contents and its references to other open
 * descriptions must be usable immediately after restoring the state. */
static int linux_state_device_valid(const xxemul_linux_process *process, const linux_file *file)
{
    size_t i;
    if (BSD_LOCAL_FILE(file)) {
        const linux_file *peer = bsd_local_peer(process, file);
        if (file->size < sizeof(bsd_local_state)) return 0;
        if (file->peer != -1) {
            int kind = file->kind == BSD_PTY_MASTER ? BSD_PTY_SLAVE : file->kind == BSD_PTY_SLAVE ? BSD_PTY_MASTER : file->kind;
            if (!peer || !peer->open || peer->kind != kind || peer->peer != (int)(file - process->files)) return 0;
        }
        if (file->kind == BSD_LOCAL_DGRAM || file->kind == BSD_LOCAL_SEQPACKET) {
            for (i = sizeof(bsd_local_state); i < file->size;) {
                uint32_t length;
                if (file->size - i < 4u) return 0;
                memcpy(&length, file->data + i, 4u);
                if (length > file->size - i - 4u) return 0;
                i += 4u + length;
            }
        }
        return 1;
    }
    switch (file->kind) {
        case BSD_REGULAR: case BSD_KQUEUE: return 1;
        case TUX_EVENTFD: case TUX_TIMERFD: case TUX_SIGNALFD: return file->size == sizeof(tux_counter);
        case TUX_EPOLL: {
            const tux_epoll *queue = (const tux_epoll *)file->data;
            if (file->size != sizeof(*queue)) return 0;
            for (i = 0; i < LINUX_MAX_FDS; ++i) {
                const tux_interest *item = &queue->items[i];
                if (!item->file) continue;
                if (item->fd < 0 || item->fd >= LINUX_MAX_FDS || item->file < 3 || item->file >= LINUX_MAX_FILES ||
                    !process->files[item->file].open || process->files[item->file].kind == TUX_EPOLL) return 0;
            }
            return 1;
        }
        case TUX_INOTIFY: {
            const tux_inotify *state = (const tux_inotify *)file->data;
            if (file->size < sizeof(*state)) return 0;
            for (i = 0; i < LINUX_MAX_FDS; ++i)
                if (state->items[i].wd && !memchr(state->items[i].path, 0, sizeof(state->items[i].path))) return 0;
            for (i = sizeof(*state); i < file->size;) {
                size_t length;
                if (file->size - i < 16u) return 0;
                length = (size_t)linux_load_value(process, file->data + i + 12u, 4);
                if (length > file->size - i - 16u) return 0;
                i += 16u + length;
            }
            return 1;
        }
        default: return 0;
    }
}

xxemul_status xxemul_linux_state_prepare(xxemul *emulator, const uint8_t *data, size_t size, void **result,
                                         char *error, size_t error_size)
{
    xxemul_state_cursor cursor = {data, size, 0u, 0};
    xxemul_linux_process *live = emulator ? emulator->linux_process : NULL;
    xxemul_linux_process *process = NULL;
    linux_state_prepared *prepared = NULL;
    const uint8_t *raw;
    uint64_t self_size, self_hash;
    uint32_t cursor_size;
    size_t index;
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    const char *problem = "The Linux process of the state file is malformed";

    *result = NULL;
    if (!live) {
        xxemul_state_message(error, error_size, "The machine has no Linux/FreeBSD process");
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    size_t raw_size = xxemul_state_get_u32(&cursor);
    if (!xxemul_state_avx_size(raw_size, sizeof(*process), BSD_MAX_THREADS) || !(raw = xxemul_state_take(&cursor, raw_size))) {
        xxemul_state_message(error, error_size, "The Linux process of the state file was written by a different emulator build");
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    prepared = (linux_state_prepared *)calloc(1u, sizeof(*prepared));
    process = (xxemul_linux_process *)malloc(sizeof(*process));
    if (!prepared || !process) {
        free(process);
        free(prepared);
        xxemul_state_message(error, error_size, "Out of memory while loading the Linux process");
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    {
        size_t offsets[BSD_MAX_THREADS];
        for (size_t i = 0; i < BSD_MAX_THREADS; ++i)
            offsets[i] = offsetof(xxemul_linux_process, threads) + i * sizeof(freebsd_thread) +
                         offsetof(freebsd_thread, x86) + offsetof(xxemul_x86_state, ymm_hi);
        xxemul_state_avx_expand(process, sizeof(*process), raw, raw_size, offsets, BSD_MAX_THREADS);
    }
    linux_state_clear_pointers(process);
    prepared->process = process;
    if (process->exec_argc > LINUX_MAX_EXEC_STRINGS || process->exec_envc > LINUX_MAX_EXEC_STRINGS) {
        process->exec_argc = process->exec_envc = 0u;
        goto failed;
    }

    /* 1. The program: the state continues this very image under this very ABI. */
    self_size = xxemul_state_get_u64(&cursor);
    self_hash = xxemul_state_get_u64(&cursor);
    if (cursor.failed) goto failed;
    if (live->exec_successor || process->exec_successor || !process->is_64 != !live->is_64 || !process->big_endian != !live->big_endian ||
        !process->freebsd != !live->freebsd || !process->netbsd != !live->netbsd || !process->openbsd != !live->openbsd || !process->tux != !live->tux || self_size != (uint64_t)live->self_size ||
        self_hash != linux_state_hash(live->self_data, live->self_size)) {
        xxemul_state_message(error, error_size, "The state file was saved from another program than the one loaded now");
        status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        problem = NULL;
        goto failed;
    }

    /* 2. The plain part: every index and size the dispatcher trusts. */
    LINUX_STATE_TERMINATE(process->exec_path);
    LINUX_STATE_TERMINATE(process->self_path);
    LINUX_STATE_TERMINATE(process->cwd);
    LINUX_STATE_TERMINATE(process->image_prefix);
    if (!xxemul_host_path_upgrade(process->workdir, sizeof(process->workdir)) ||
        !xxemul_host_path_upgrade(process->root, sizeof(process->root)) ||
        !xxemul_host_path_upgrade(process->image_path, sizeof(process->image_path)))
        goto failed;
    if (process->thread_current >= BSD_MAX_THREADS || process->auxv_size > sizeof(process->auxv_data) ||
        process->first_syscall_count > sizeof(process->first_syscalls) / sizeof(process->first_syscalls[0]) ||
        (process->exec_fd != -1 && (process->exec_fd < 3 || process->exec_fd >= LINUX_MAX_FILES)))
        goto failed;
    for (index = 0u; index < LINUX_MAX_FDS; ++index)
        if (process->fd_table[index] < -1 || process->fd_table[index] >= LINUX_MAX_FILES) goto failed;
    process->files = (linux_file *)calloc(LINUX_MAX_FILES, sizeof(*process->files));
    if (!process->files) goto no_memory;
    process->files[0].size = 3u;
    process->map_limit = LINUX_MAX_MAPS; /* a file is not trusted with it */
    for (index = 0u; index < LINUX_MAX_MAPS; ++index) {
        linux_map *map = &process->maps[index];
        if (!map->used) {
            memset(map, 0, sizeof(*map));
            continue;
        }
        if (!map->size || map->size > (process->freebsd ? FREEBSD_MAX_MAP : LINUX_MAX_MAP) || (map->size & (LINUX_PAGE - 1u)) != 0u || map->base > UINT64_MAX - map->size ||
            map->fd < -1 || map->fd >= LINUX_MAX_FILES)
            goto failed;
    }

    /* 3. Owned buffers. */
    for (index = 0u; index < process->exec_argc + process->exec_envc; ++index) {
        char *text = xxemul_state_get_string(&cursor, 32768u, NULL);
        if (!text) goto failed; /* a bad length, or no memory */
        if (index < process->exec_argc) process->exec_argv[index] = text;
        else process->exec_envp[index - process->exec_argc] = text;
    }
    if (xxemul_state_get_u8(&cursor)) {
        uint64_t owned = xxemul_state_get_u64(&cursor);
        const uint8_t *bytes;
        if (cursor.failed || owned > LINUX_MAX_FILE || owned != (uint64_t)process->exec_owned_size) goto failed;
        bytes = xxemul_state_take(&cursor, (size_t)owned);
        if (!bytes && owned) goto failed;
        process->exec_owned_image = (uint8_t *)malloc(owned ? (size_t)owned : 1u);
        if (!process->exec_owned_image) goto no_memory;
        if (owned) memcpy(process->exec_owned_image, bytes, (size_t)owned);
    } else {
        if (cursor.failed) goto failed;
        process->exec_owned_size = 0u;
    }
    for (index = 3u; index < LINUX_MAX_FILES; ++index) {
        linux_file *file = &process->files[index];
        uint64_t stored;
        const uint8_t *bytes;
        if (!xxemul_state_get_u8(&cursor)) continue; /* a free slot is all zeros */
        bytes = xxemul_state_take(&cursor, sizeof(*file));
        if (!bytes) goto failed;
        memcpy(file, bytes, sizeof(*file));
        file->image = NULL;
        file->data = NULL;
        file->capacity = 0u; /* until the content is allocated */
        if (file->image_backed) LINUX_STATE_TERMINATE(file->host_path);
        else if (!xxemul_host_path_upgrade(file->host_path, sizeof(file->host_path))) goto failed;
        LINUX_STATE_TERMINATE(file->guest_path);
        if (!file->used || file->size > LINUX_MAX_FILE || file->refs < 0 || file->refs > LINUX_MAX_FDS || file->comm_port < -1 || file->comm_port > 3 ||
            file->pipe < 0 || file->pipe > (process->tux ? TUX_FIFO : BSD_PIPE_WRITE) || (file->pipe > 1 && (file->peer < (file->pipe == TUX_FIFO ? TUX_FIFO_NEW : -1) || file->peer >= LINUX_MAX_FILES)) ||
            ((file->pipe == BSD_PIPE_READ || file->pipe == TUX_FIFO) && file->offset > file->size) || (file->image_backed && !process->image_path[0]))
            goto failed;
        process->files[0].size = index + 1u;
        stored = xxemul_state_get_u64(&cursor);
        if (cursor.failed || stored != (uint64_t)file->size) goto failed;
        bytes = xxemul_state_take(&cursor, file->size);
        if (!bytes && file->size) goto failed;
        if (!file->size) continue; /* an empty description has no storage yet */
        file->data = (uint8_t *)malloc(file->size + 1u);
        if (!file->data) goto no_memory;
        memcpy(file->data, bytes, file->size);
        file->capacity = file->size;
    }
    for (index = 0u; index < LINUX_MAX_FDS; ++index)
        if (process->fd_table[index] >= 3 && !process->files[process->fd_table[index]].used) goto failed;
    if (process->exec_fd >= 0 && !process->files[process->exec_fd].used) goto failed;
    for (index = 3u; index < LINUX_MAX_FILES; ++index) { /* the two ends of a pipe belong together */
        const linux_file *file = &process->files[index], *other;
        if (!linux_state_device_valid(process, file)) goto failed;
        if (file->pipe <= 1 || file->peer < 0) continue;
        other = &process->files[file->peer];
        if (file->pipe == TUX_FIFO) {
            if (other->pipe != TUX_FIFO || other->inode_hash != file->inode_hash) goto failed;
            continue;
        }
        if (file->peer < 3 || other->peer != (int)index || other->pipe != (file->pipe == BSD_PIPE_READ ? BSD_PIPE_WRITE : BSD_PIPE_READ)) goto failed;
    }
    for (index = 0u; index < LINUX_MAX_MAPS; ++index) {
        linux_map *map = &process->maps[index];
        if (!map->used) continue;
        if (map->shared && map->fd >= 3 && process->files[map->fd].kind >= BSD_LOCAL_STREAM) goto failed;
        map->data = (uint8_t *)calloc(1u, (size_t)map->size);
        if (!map->data) goto no_memory;
        if (!linux_state_get_pages(&cursor, map->data, (size_t)map->size)) goto failed;
    }

    /* 4. The ELF loader cursor must fit the live loader graph. */
    cursor_size = xxemul_state_get_u32(&cursor);
    if (cursor.failed || cursor_size > XXEMUL_ELF_PRIMARY_CURSOR_SIZE) goto failed;
    if (cursor_size) {
        const uint8_t *bytes = xxemul_state_take(&cursor, cursor_size);
        if (!bytes) goto failed;
        prepared->cursor = (uint8_t *)malloc(cursor_size);
        if (!prepared->cursor) goto no_memory;
        memcpy(prepared->cursor, bytes, cursor_size);
        prepared->cursor_size = cursor_size;
    }
    if (process->freebsd && cursor.offset < cursor.size) {
        const uint32_t count = xxemul_state_get_u32(&cursor);
        if (cursor.failed || !live->family || count > (cursor.size - cursor.offset) / 9u) goto failed;
        for (index = 0; index < count; ++index) {
            const unsigned mode = xxemul_state_get_u32(&cursor);
            char *path = xxemul_state_get_string(&cursor, 1099u, NULL);
            bsd_mode_entry *entry;
            if (!path || !*path || mode > 07777u) { free(path); goto failed; }
            entry = (bsd_mode_entry *)calloc(1u, sizeof(*entry));
            if (!entry) { free(path); goto no_memory; }
            entry->mode = mode;
            memcpy(entry->path, path, strlen(path) + 1u);
            free(path);
            entry->next = prepared->modes;
            prepared->modes = entry;
        }
    }
    if (process->freebsd && cursor.offset < cursor.size) {
        const uint32_t count = xxemul_state_get_u32(&cursor);
        bsd_link_entry **slot = &prepared->links;
        if (cursor.failed || count > (cursor.size - cursor.offset) / 22u) goto failed;
        for (index = 0; index < count; ++index) {
            const unsigned kind = xxemul_state_get_u32(&cursor);
            const uint64_t inode = xxemul_state_get_u64(&cursor);
            char *name = xxemul_state_get_string(&cursor, 1099u, NULL);
            char *target = xxemul_state_get_string(&cursor, 1099u, NULL);
            const unsigned mode = kind == TUX_LINK_FIFO ? xxemul_state_get_u32(&cursor) : 0;
            if (cursor.failed || mode > 07777u || !name || name[0] != '/' || !name[1] || !target || !inode ||
                (kind == TUX_LINK_FIFO ? (!process->tux || *target) : (!*target || kind > BSD_LINK_SYMLINK))) {
                free(name);
                free(target);
                goto failed;
            }
            *slot = (bsd_link_entry *)calloc(1u, sizeof(**slot));
            if (!*slot) { free(name); free(target); goto no_memory; }
            (*slot)->kind = kind;
            (*slot)->inode = inode;
            (*slot)->fifo_mode = mode;
            strcpy((*slot)->name, name);
            strcpy((*slot)->target, target);
            free(name);
            free(target);
            slot = &(*slot)->next;
        }
    }
    if (cursor.offset != cursor.size) goto failed;
    if (xxemul_elf_primary_check_cursor(emulator, prepared->cursor, prepared->cursor_size) != XXEMUL_STATUS_OK) {
        xxemul_state_message(error, error_size, "The ELF loader state of the state file does not fit the program loaded now");
        status = XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        problem = NULL;
        goto failed;
    }

    /* 5. The FAT image: keep the live object when it is the same file with the
     * same access, else mount the saved path. */
    if (process->image_path[0]) {
        if (!process->image_prefix[0]) goto failed;
        if (live->image && !strcmp(live->image_path, process->image_path) && !live->image_writable == !process->image_writable) {
            process->image = live->image;
            prepared->image_reused = 1;
        } else {
            xx_io_device *io = xxemul_host_file_open(process->image_path, process->image_writable ? "r+b" : "rb");
            process->image = io ? xxemul_fat_open(io, process->image_writable) : NULL;
            if (!process->image) {
                if (io) xx_io_close(io);
                xxemul_state_message(error, error_size, "Cannot re-attach the disk image '%s' at %s", process->image_path, process->image_prefix);
                status = XXEMUL_STATUS_IO_ERROR;
                problem = NULL;
                goto failed;
            }
        }
        for (index = 3u; index < LINUX_MAX_FILES; ++index)
            if (process->files[index].used && process->files[index].image_backed) process->files[index].image = process->image;
    } else {
        process->image_writable = 0;
        memset(process->image_prefix, 0, sizeof(process->image_prefix));
    }
    *result = prepared;
    return XXEMUL_STATUS_OK;

no_memory:
    status = XXEMUL_STATUS_OUT_OF_MEMORY;
    problem = "Out of memory while loading the Linux process";
failed:
    if (problem) xxemul_state_message(error, error_size, "%s", problem);
    xxemul_linux_state_discard(prepared);
    return status;
}

/* Swaps the replacement into the live process object (frontends and the CPU
 * cores keep its address). Cannot fail. */
void xxemul_linux_state_commit(xxemul *emulator, void *opaque)
{
    linux_state_prepared *prepared = (linux_state_prepared *)opaque;
    xxemul_linux_process *process = prepared->process;
    xxemul_linux_process *live = emulator->linux_process;
    size_t index;

    bsd_family_alone(live);
    /* The replaced process gives up its buffers. Its dirty files reach their
     * host paths or the image first, as at any other end of a process. */
    for (index = 3u; index < LINUX_MAX_FILES; ++index) {
        linux_file_save(&live->files[index]);
        free(live->files[index].data);
    }
    free(live->files);
    for (index = 0u; index < LINUX_MAX_MAPS; ++index) free(live->maps[index].data);
    for (index = 0u; index < live->exec_argc; ++index) free(live->exec_argv[index]);
    for (index = 0u; index < live->exec_envc; ++index) free(live->exec_envp[index]);
    free(live->exec_owned_image);
    free(live->fast_memory);
    if (live->image && !prepared->image_reused) xxemul_fat_close(live->image);

    /* Pointer fix-up: host-owned members stay those of the live process. */
    process->emulator = emulator;
    process->family = live->family;
    if (process->family) {
        bsd_modes_free(process->family->modes);
        process->family->modes = prepared->modes;
        bsd_links_free(process->family->links);
        process->family->links = prepared->links;
    }
    process->self_data = live->self_data;
    process->self_size = live->self_size;
    process->mounts = live->mounts; /* the folders of this run */
    process->output = live->output;
    process->output_context = live->output_context;
    process->syscall_stats_enabled = live->syscall_stats_enabled;
    memcpy(live, process, sizeof(*live));
    (void)xxemul_elf_primary_load_cursor(emulator, prepared->cursor, prepared->cursor_size); /* checked in prepare */

    free(process); /* its buffers now belong to the live process */
    free(prepared->cursor);
    free(prepared);
}
