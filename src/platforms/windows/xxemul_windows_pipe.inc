/* Guest-only byte pipes and selective standard-handle inheritance. */
static int win_process_tree_prepare(xxemul_windows *process)
{
    if (process->process_tree) return 1;
    process->process_tree = (win_process_tree *)calloc(1u, sizeof(*process->process_tree));
    if (!process->process_tree) {
        process->last_error = 8u;
        return 0;
    }
    process->tree_owner = 1u;
    process->process_tree->processes = 1u;
    process->process_tree->root = process;
    process->process_tree->memory = win_tree_memory(process->emulator);
    process->process_tree->next_id = process->next_thread_id > 0x1000u ? process->next_thread_id : 0x1000u;
    return 1;
}

static win_pipe *win_pipe_at(xxemul_windows *process, const win_handle *entry)
{
    if (!process || !process->process_tree || !entry || entry->kind != WIN_HANDLE_PIPE || !entry->pipe_slot || entry->pipe_slot > WIN_MAX_PIPES)
        return NULL;
    return &process->process_tree->pipes[entry->pipe_slot - 1u];
}

static win_pipe *win_pipe_peer(xxemul_windows *p, const win_handle *entry)
{
    if (!entry->pipe_peer || entry->pipe_peer > WIN_MAX_PIPES) return NULL;
    return &p->process_tree->pipes[entry->pipe_peer - 1u];
}

static int win_pipe_disconnected(xxemul_windows *p, const win_handle *entry)
{
    if (!entry->pipe_peer || entry->pipe_server) return 0;
    win_pipe *server = win_pipe_peer(p, entry);
    return !server || entry->pipe_generation != server->generation;
}

static int win_pipe_pending(xxemul_windows *p, win_handle *entry, int connecting)
{
    win_pipe *pipe = win_pipe_at(p, entry);
    if (!pipe || entry->pipe_write || pipe->nowait || win_pipe_disconnected(p, entry)) return 0;
    if (connecting) return entry->pipe_server && !pipe->connected;
    if (entry->pipe_peer && !(entry->file_access & 1u)) return 0;
    if (entry->pipe_server && (!pipe->connected || !pipe->clients)) return 0;
    return !pipe->count && pipe->writers;
}

/* A writer of an anonymous pipe waits until the reader has made room again. */
static int win_pipe_full(xxemul_windows *p, const win_handle *entry, uint64_t room)
{
    const win_pipe *pipe = win_pipe_at(p, entry);
    if (room > WIN_PIPE_CAPACITY) room = WIN_PIPE_CAPACITY;
    if (!pipe || pipe->nowait) return 0;
    if (entry->pipe_peer) {
        if (!(entry->file_access & 2u) || win_pipe_disconnected(p, entry) || (entry->pipe_server && (!pipe->connected || !pipe->clients))) return 0;
        pipe = win_pipe_peer(p, entry);
    } else if (!entry->pipe_write) return 0;
    return pipe && pipe->readers && (pipe->extra || WIN_PIPE_CAPACITY - pipe->count < room);
}

/* Whether another thread or process could take the other end of a pipe. */
static int win_pipe_shared(const xxemul_windows *p)
{
    unsigned threads = 0u;
    if (p->process_tree && p->process_tree->processes > 1u) return 1;
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i) threads += p->threads[i].active != 0u;
    return threads > 1u;
}

static void win_pipe_clear(win_pipe *pipe)
{
    free(pipe->extra);
    memset(pipe, 0, sizeof(*pipe));
}

/* Keep what does not fit. The writer waits for win_pipe_full. */
static int win_pipe_overflow(xxemul_windows *p, win_pipe *pipe, uint64_t handle, const uint8_t *bytes, size_t size)
{
    const size_t held = pipe->extra_size - pipe->extra_next;
    uint8_t *extra = size <= WIN_MAX_IO && held <= WIN_MAX_IO ? (uint8_t *)malloc(held + size) : NULL;
    if (!extra) return 0;
    if (held) memcpy(extra, pipe->extra + pipe->extra_next, held);
    memcpy(extra + held, bytes, size);
    free(pipe->extra);
    pipe->extra = extra;
    pipe->extra_next = 0u;
    pipe->extra_size = (uint32_t)(held + size);
    p->crt_wait = WIN_CRT_WAIT_ROOM;
    p->crt_wait_handle = handle;
    return 1;
}

static void win_pipe_taken(win_pipe *pipe)
{
    while (pipe->extra && pipe->count < WIN_PIPE_CAPACITY) {
        pipe->bytes[(pipe->head + pipe->count++) % WIN_PIPE_CAPACITY] = pipe->extra[pipe->extra_next++];
        if (pipe->extra_next < pipe->extra_size) continue;
        free(pipe->extra);
        pipe->extra = NULL;
        pipe->extra_next = pipe->extra_size = 0u;
    }
}

static void win_pipe_acquire(xxemul_windows *process, const win_handle *entry)
{
    win_pipe *pipe = win_pipe_at(process, entry);
    if (!pipe) return;
    if (entry->pipe_write) ++pipe->writers;
    else ++pipe->readers;
    win_pipe *peer = win_pipe_peer(process, entry);
    if (peer) {
        ++peer->writers;
        if (!entry->pipe_server && peer->generation == entry->pipe_generation) ++peer->clients;
    }
}

static void win_pipe_release(xxemul_windows *process, const win_handle *entry, uint32_t references)
{
    win_pipe *pipe = win_pipe_at(process, entry);
    uint32_t *count;
    if (!pipe || !references) return;
    win_pipe *peer = win_pipe_peer(process, entry);
    if (peer) {
        if (!entry->pipe_server && peer->generation == entry->pipe_generation && peer->clients >= references)
            peer->clients -= references;
        if (peer->writers >= references) peer->writers -= references;
        if (!peer->writers && !peer->readers) win_pipe_clear(peer);
    }
    count = entry->pipe_write ? &pipe->writers : &pipe->readers;
    if (*count >= references) *count -= references;
    else *count = 0u;
    if (!pipe->readers && !pipe->writers) win_pipe_clear(pipe);
}

static void win_pipe_release_process(xxemul_windows *process)
{
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *entry = &process->handles[i];
        if (entry->in_use && entry->kind == WIN_HANDLE_PIPE) win_pipe_release(process, entry, entry->references);
    }
}

static int win_pipe_create(xxemul_windows *process, uint32_t inherit, uint64_t *read_handle, uint64_t *write_handle)
{
    size_t pipe_slot, read_slot = WIN_MAX_HANDLES, write_slot = WIN_MAX_HANDLES;
    win_pipe *pipe = NULL;
    *read_handle = *write_handle = 0u;
    if (!win_process_tree_prepare(process)) return 0;
    for (pipe_slot = 0u; pipe_slot < WIN_MAX_PIPES; ++pipe_slot) {
        pipe = &process->process_tree->pipes[pipe_slot];
        if (!pipe->readers && !pipe->writers) break;
    }
    if (pipe_slot == WIN_MAX_PIPES) {
        process->last_error = 4u;
        return 0;
    }
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) if (!process->handles[i].in_use) {
        if (read_slot == WIN_MAX_HANDLES) read_slot = i;
        else { write_slot = i; break; }
    }
    if (write_slot == WIN_MAX_HANDLES) {
        process->last_error = 4u;
        return 0;
    }
    memset(pipe, 0, sizeof(*pipe));
    for (size_t i = 0u; i < 2u; ++i) {
        size_t slot = i ? write_slot : read_slot;
        win_handle *entry = &process->handles[slot];
        memset(entry, 0, sizeof(*entry));
        entry->kind = WIN_HANDLE_PIPE;
        entry->references = 1u;
        entry->flags = inherit;
        entry->root_slot = (uint16_t)slot;
        entry->pipe_slot = (uint16_t)(pipe_slot + 1u);
        entry->pipe_write = (uint8_t)i;
        entry->in_use = 1u;
    }
    pipe->readers = pipe->writers = 1u;
    *read_handle = 0x100u + read_slot;
    *write_handle = 0x100u + write_slot;
    process->last_error = 0u;
    return 1;
}

static uint64_t win_pipe_read(xxemul_windows *process, uint64_t handle, uint64_t buffer, uint64_t count, uint64_t bytes_read)
{
    win_handle *entry = win_handle_at(process, handle);
    win_pipe *pipe = win_pipe_at(process, entry);
    uint8_t *bytes;
    size_t take;
    if (bytes_read && !win_store(process, bytes_read, 4u, 0u)) return 0u;
    if (!pipe || entry->pipe_write || (entry->pipe_peer && !(entry->file_access & 1u))) {
        process->last_error = 6u;
        return 0u;
    }
    if (count > WIN_MAX_IO) {
        process->last_error = 8u;
        return 0u;
    }
    if (!count) {
        process->last_error = 0u;
        return 1u;
    }
    if (win_pipe_disconnected(process, entry)) { process->last_error = 109u; return 0u; }
    if (entry->pipe_server && !pipe->connected) { process->last_error = 233u; return 0u; }
    if (entry->pipe_server && !pipe->count && !pipe->clients) { process->last_error = 109u; return 0u; }
    for (unsigned attempt = 0u; !pipe->count; ++attempt) {
        xxemul_status status;
        if (!pipe->writers) {
            process->last_error = 109u;
            return 0u;
        }
        if (attempt == 32u || !win_children_runnable(process)) {
            /* A cooperative peer has not produced data yet. This is a bounded
             * retryable wait, not EOF and never an unbounded host sleep. */
            process->last_error = 232u;
            return 0u;
        }
        status = win_children_pump(process, 0x1000u);
        if (status != XXEMUL_STATUS_OK) {
            process->last_error = 50u;
            return 0u;
        }
    }
    take = (size_t)(count < pipe->count ? count : pipe->count);
    if (!win_memory_span(process, buffer, take)) {
        process->last_error = 998u;
        return 0u;
    }
    bytes = (uint8_t *)malloc(take);
    if (!bytes) {
        process->last_error = 8u;
        return 0u;
    }
    for (size_t i = 0u; i < take; ++i) bytes[i] = pipe->bytes[(pipe->head + i) % WIN_PIPE_CAPACITY];
    if (!win_write(process, buffer, bytes, take) || (bytes_read && !win_store(process, bytes_read, 4u, (uint32_t)take))) {
        free(bytes);
        process->last_error = 998u;
        return 0u;
    }
    free(bytes);
    pipe->head = (pipe->head + (uint32_t)take) % WIN_PIPE_CAPACITY;
    pipe->count -= (uint32_t)take;
    if (!pipe->count) pipe->head = 0u;
    win_pipe_taken(pipe);
    process->last_error = 0u;
    return 1u;
}

static uint64_t win_pipe_write(xxemul_windows *process, uint64_t handle, uint64_t buffer, uint64_t count, uint64_t bytes_written)
{
    win_handle *entry = win_handle_at(process, handle);
    win_pipe *pipe = win_pipe_at(process, entry);
    uint8_t *bytes;
    size_t take, tail;
    if (bytes_written && !win_store(process, bytes_written, 4u, 0u)) return 0u;
    if (pipe && entry->pipe_peer) {
        if (!(entry->file_access & 2u)) { process->last_error = 5u; return 0u; }
        if (entry->pipe_server && !pipe->connected) { process->last_error = 233u; return 0u; }
        if (win_pipe_disconnected(process, entry) || (entry->pipe_server && !pipe->clients)) {
            process->last_error = 109u;
            return 0u;
        }
        pipe = win_pipe_peer(process, entry);
    }
    if (!pipe || (!entry->pipe_write && !entry->pipe_peer)) {
        process->last_error = 6u;
        return 0u;
    }
    if (count > WIN_MAX_IO) {
        process->last_error = 8u;
        return 0u;
    }
    if (!pipe->readers) {
        process->last_error = 232u; /* ERROR_NO_DATA */
        return 0u;
    }
    if (!count) return 1u;
    const int whole = !pipe->nowait && win_pipe_shared(process);
    const size_t room = pipe->extra ? 0u : WIN_PIPE_CAPACITY - pipe->count;
    take = (size_t)(whole || count < room ? count : room);
    if (!take) {
        process->last_error = 232u;
        return 0u;
    }
    if (!win_memory_span(process, buffer, take)) {
        process->last_error = 998u;
        return 0u;
    }
    bytes = (uint8_t *)malloc(take);
    if (!bytes) {
        process->last_error = 8u;
        return 0u;
    }
    if (!win_read(process, buffer, bytes, take)) {
        free(bytes);
        process->last_error = 998u;
        return 0u;
    }
    tail = (pipe->head + pipe->count) % WIN_PIPE_CAPACITY;
    const size_t fits = take < room ? take : room;
    if ((bytes_written && !win_store(process, bytes_written, 4u, (uint32_t)take)) ||
        (take > fits && !win_pipe_overflow(process, pipe, handle, bytes + fits, take - fits))) {
        free(bytes);
        process->last_error = take > fits ? 8u : 998u;
        return 0u;
    }
    for (size_t i = 0u; i < fits; ++i) pipe->bytes[(tail + i) % WIN_PIPE_CAPACITY] = bytes[i];
    free(bytes);
    pipe->count += (uint32_t)fits;
    process->last_error = 0u;
    return 1u;
}

static uint64_t win_pipe_peek(xxemul_windows *process, const uint64_t *arg)
{
    win_handle *entry = win_handle_at(process, arg[0]);
    win_pipe *pipe = win_pipe_at(process, entry);
    size_t take = 0u;
    if (!pipe || entry->pipe_write || (entry->pipe_peer && !(entry->file_access & 1u))) {
        process->last_error = 6u;
        return 0u;
    }
    if (win_pipe_disconnected(process, entry)) { process->last_error = 109u; return 0u; }
    if (arg[1] && arg[2]) {
        take = (size_t)(arg[2] < pipe->count ? arg[2] : pipe->count);
        if (!win_memory_span(process, arg[1], take)) {
            process->last_error = 998u;
            return 0u;
        }
        for (size_t i = 0u; i < take; ++i) {
            uint8_t byte = pipe->bytes[(pipe->head + i) % WIN_PIPE_CAPACITY];
            if (!win_write(process, arg[1] + i, &byte, 1u)) {
                process->last_error = 998u;
                return 0u;
            }
        }
    }
    if ((arg[3] && !win_store(process, arg[3], 4u, (uint32_t)take)) ||
        (arg[4] && !win_store(process, arg[4], 4u, pipe->count)) ||
        (arg[5] && !win_store(process, arg[5], 4u, 0u))) {
        process->last_error = 998u;
        return 0u;
    }
    process->last_error = 0u;
    return 1u;
}

static int win_pipe_inherit_one(xxemul_windows *parent, xxemul_windows *child, uint64_t source_value,
                                int inherit_handles, uint64_t *child_value)
{
    win_handle *source, *target;
    size_t slot, source_slot;
    *child_value = source_value;
    if (!source_value || (source_value >= 0x10u && source_value <= 0x12u)) return 1;
    if (!inherit_handles || source_value < 0x100u || source_value >= 0x100u + WIN_MAX_HANDLES) {
        parent->last_error = 6u;
        return 0;
    }
    source_slot = (size_t)(source_value - 0x100u);
    source = win_handle_at(parent, source_value);
    if (!source || !(parent->handles[source_slot].flags & 1u)) {
        parent->last_error = 6u;
        return 0;
    }
    const int console = source->kind == WIN_HANDLE_SCREEN && !source->mapping_data;
    if (source->kind != WIN_HANDLE_PIPE && source->kind != WIN_HANDLE_FILE && !console) {
        parent->last_error = 50u;
        return 0;
    }
    for (slot = 0u; slot < WIN_MAX_HANDLES && child->handles[slot].in_use; ++slot) { }
    if (slot == WIN_MAX_HANDLES) {
        parent->last_error = 4u;
        return 0;
    }
    target = &child->handles[slot];
    memset(target, 0, sizeof(*target));
    target->kind = source->kind;
    target->references = 1u;
    target->flags = 1u;
    target->root_slot = (uint16_t)slot;
    target->in_use = 1u;
    if (source->kind == WIN_HANDLE_PIPE) {
        target->pipe_slot = source->pipe_slot;
        target->pipe_write = source->pipe_write;
        target->pipe_peer = source->pipe_peer;
        target->pipe_server = source->pipe_server;
        target->pipe_generation = source->pipe_generation;
        target->file_access = source->file_access;
        win_pipe_acquire(child, target);
    } else if (console) {
        target->file_access = source->file_access;
    } else if (source->flags & WIN_FILE_NULL_DEVICE) {
        target->flags |= WIN_FILE_NULL_DEVICE;
        target->file_access = source->file_access;
        target->io = win_null_io_create(source->file_access);
        if (!target->io) goto no_memory;
    } else {
        int64_t position = source->io ? xx_io_tell(source->io) : -1;
        if (position < 0) goto unsupported;
        target->file_access = source->file_access;
        if (!win_copy(target->file_path, sizeof(target->file_path), source->file_path)) goto unsupported;
        if (source->module_file_data) {
            int64_t size = xx_io_total_size(source->io);
            if (size < 0 || (uint64_t)size > SIZE_MAX) goto no_memory;
            target->module_file_data = (uint8_t *)malloc(size ? (size_t)size : 1u);
            if (!target->module_file_data) goto no_memory;
            memcpy(target->module_file_data, source->module_file_data, (size_t)size);
            target->io = win_module_file_device(target->module_file_data, (size_t)size);
            if (!target->io) goto no_memory;
        } else if (source->file_path[0]) {
            target->io = xxemul_host_file_open(source->file_path, (source->file_access & (0x40000000u | 0x100u)) ? "r+b" : "rb");
            if (!target->io) {
                memset(target, 0, sizeof(*target));
                parent->last_error = 5u;
                return 0;
            }
        } else goto unsupported;
        if (xx_io_seek64(target->io, position, SEEK_SET) != 0) goto unsupported;
    }
    *child_value = 0x100u + slot;
    return 1;
no_memory:
    if (target->io) xx_io_close(target->io);
    free(target->module_file_data);
    memset(target, 0, sizeof(*target));
    parent->last_error = 8u;
    return 0;
unsupported:
    if (target->io) xx_io_close(target->io);
    free(target->module_file_data);
    memset(target, 0, sizeof(*target));
    parent->last_error = 50u;
    return 0;
}

static int win_pipe_inherit_standard(xxemul_windows *parent, xxemul_windows *child, int inherit_handles,
                                     int explicit_handles, const uint64_t source[3], uint64_t mapped[3])
{
    for (size_t i = 0u; i < 3u; ++i) {
        uint64_t h = source[i];
        if (!explicit_handles && h >= 0x100u) {
            size_t slot = (size_t)(h - 0x100u);
            if (!inherit_handles || slot >= WIN_MAX_HANDLES || !win_handle_at(parent, h) || !(parent->handles[slot].flags & 1u)) {
                mapped[i] = 0u;
                continue;
            }
        }
        if (!win_pipe_inherit_one(parent, child, h, inherit_handles, &mapped[i])) return 0;
    }
    return 1;
}

static int win_pipe_count_references(xxemul_windows *process, win_process_tree *tree,
                                     uint32_t readers[WIN_MAX_PIPES], uint32_t writers[WIN_MAX_PIPES], unsigned depth)
{
    if (!process || process->process_tree != tree || depth > 4u) return 0;
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        const win_handle *entry = &process->handles[i];
        uint32_t slot;
        if (!entry->in_use) continue;
        if (entry->kind == WIN_HANDLE_ALIAS) {
            if (entry->root_slot >= WIN_MAX_HANDLES || !process->handles[entry->root_slot].in_use) return 0;
            continue;
        }
        if (entry->kind != WIN_HANDLE_PIPE) {
            if (entry->pipe_slot || entry->pipe_write || entry->pipe_peer) return 0;
            continue;
        }
        if (!entry->pipe_slot || entry->pipe_slot > WIN_MAX_PIPES || entry->pipe_write > 1u || !entry->references) return 0;
        slot = entry->pipe_slot - 1u;
        if (entry->pipe_peer) {
            if (entry->pipe_peer > WIN_MAX_PIPES || entry->pipe_peer == entry->pipe_slot || entry->pipe_write) return 0;
            uint32_t peer = entry->pipe_peer - 1u;
            const win_pipe *server = &tree->pipes[entry->pipe_server ? slot : peer];
            if (!server->name[0] || server->peer != (entry->pipe_server ? entry->pipe_peer : entry->pipe_slot) ||
                UINT32_MAX - writers[peer] < entry->references) return 0;
            writers[peer] += entry->references;
        } else if (entry->pipe_server || entry->pipe_connect) return 0;
        if (UINT32_MAX - (entry->pipe_write ? writers[slot] : readers[slot]) < entry->references) return 0;
        if (entry->pipe_write) writers[slot] += entry->references;
        else readers[slot] += entry->references;
    }
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        const win_child_process *child = &process->children[i];
        if (child->active) {
            if (!child->emulator || !child->emulator->windows ||
                !win_pipe_count_references(child->emulator->windows, tree, readers, writers, depth + 1u)) return 0;
        }
    }
    return 1;
}

static int win_pipe_validate_tree(xxemul_windows *process)
{
    uint32_t readers[WIN_MAX_PIPES] = {0}, writers[WIN_MAX_PIPES] = {0};
    win_process_tree *tree;
    if (!process || !process->process_tree) return 0;
    tree = process->process_tree;
    if (tree->root != process || !win_pipe_count_references(process, tree, readers, writers, 0u)) return 0;
    for (size_t i = 0u; i < WIN_MAX_PIPES; ++i) {
        const win_pipe *pipe = &tree->pipes[i];
        if (!memchr(pipe->name, 0, sizeof(pipe->name)) || pipe->peer > WIN_MAX_PIPES ||
            pipe->clients > pipe->writers || pipe->head >= WIN_PIPE_CAPACITY || pipe->count > WIN_PIPE_CAPACITY ||
            pipe->readers != readers[i] || pipe->writers != writers[i]) return 0;
    }
    return 1;
}
