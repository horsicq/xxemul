/* Each instance reserves two guest byte queues. The server reads from the
 * named queue, the client from its peer. No host pipe is opened. */
static int win_pipe_name(const char *text)
{
    return win_prefix(text, "\\\\.\\pipe\\") || win_prefix(text, "\\\\?\\pipe\\");
}

static win_handle *win_pipe_endpoint(xxemul_windows *p, win_pipe *server, int serving, uint32_t access, uint32_t inherit)
{
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *entry = &p->handles[i];
        if (entry->in_use) continue;
        memset(entry, 0, sizeof(*entry));
        entry->in_use = entry->references = 1u;
        entry->kind = WIN_HANDLE_PIPE;
        entry->root_slot = (uint16_t)i;
        entry->flags = inherit;
        uint16_t slot = (uint16_t)(server - p->process_tree->pipes + 1u);
        entry->pipe_slot = serving ? slot : server->peer;
        entry->pipe_peer = serving ? server->peer : slot;
        entry->pipe_server = (uint8_t)serving;
        entry->pipe_generation = server->generation;
        entry->file_access = access;
        win_pipe_acquire(p, entry);
        return entry;
    }
    p->last_error = 4u;
    return NULL;
}

static uint64_t win_named_pipe_create(xxemul_windows *p, const uint64_t *a, int wide)
{
    char path[768];
    uint32_t inherit = 0u, access = (uint32_t)a[1] & 3u, limit = (uint32_t)a[3];
    if (win_guest_path_text(p, a[0], path, sizeof(path), wide) != WIN_PATH_OK ||
        !win_pipe_name(path) || !path[9]) { p->last_error = 123u; return WIN_INVALID_HANDLE; }
    if (!access || !limit || limit > 255u) { p->last_error = 87u; return WIN_INVALID_HANDLE; }
    if (a[2] & 6u) { p->last_error = 50u; return WIN_INVALID_HANDLE; } /* message mode */
    if (!win_child_security(p, a[7], &inherit) || !win_process_tree_prepare(p)) return WIN_INVALID_HANDLE;
    win_pipe *server = NULL, *peer = NULL;
    unsigned instances = 0u;
    for (size_t i = 0; i < WIN_MAX_PIPES; ++i) {
        win_pipe *pipe = &p->process_tree->pipes[i];
        if (!pipe->readers && !pipe->writers) {
            if (!server) server = pipe;
            else if (!peer) peer = pipe;
        } else if (pipe->readers && pipe->name[0] && win_equal(pipe->name, path + 9u)) {
            if (pipe->access != access || limit != pipe->limit || (a[1] & 0x80000u)) {
                p->last_error = 5u;
                return WIN_INVALID_HANDLE;
            }
            ++instances;
        }
    }
    if (instances >= limit || !peer) { p->last_error = instances >= limit ? 231u : 4u; return WIN_INVALID_HANDLE; }
    memset(server, 0, sizeof(*server));
    memset(peer, 0, sizeof(*peer));
    if (!win_copy(server->name, sizeof(server->name), path + 9u)) { p->last_error = 206u; return WIN_INVALID_HANDLE; }
    server->peer = (uint16_t)(peer - p->process_tree->pipes + 1u);
    server->limit = (uint8_t)limit;
    server->access = (uint8_t)access;
    server->nowait = (uint8_t)(a[2] & 1u);
    win_handle *entry = win_pipe_endpoint(p, server, 1, access, inherit);
    return entry ? 0x100u + entry->root_slot : WIN_INVALID_HANDLE;
}

/* Complete in the issuing process, including when a child opens the client. */
static void win_pipe_notify(xxemul_windows *p, uint16_t slot)
{
    uint8_t width = win_word_size(p->emulator);
    for (size_t i = 0; i < WIN_MAX_HANDLES; ++i) {
        win_handle *entry = &p->handles[i];
        if (entry->kind != WIN_HANDLE_PIPE || !entry->pipe_server || entry->pipe_slot != slot ||
            !entry->pipe_connect || entry->pipe_connect == UINT64_MAX) continue;
        uint64_t handle, overlap = entry->pipe_connect;
        entry->pipe_connect = 0u;
        if (!win_store(p, overlap, width, 0u) || !win_store(p, overlap + width, width, 0u) ||
            !win_load(p, overlap + 2u * width + 8u, width, &handle)) continue;
        win_handle *event = win_handle_at(p, handle);
        if (event && event->kind == WIN_HANDLE_EVENT) event->signaled = 1u;
    }
    for (size_t i = 0u; i < WIN_MAX_CHILDREN; ++i) {
        win_child_process *child = p->children + i;
        if (child->active && child->emulator && !child->finished) win_pipe_notify(child->emulator->windows, slot);
    }
}

static uint64_t win_named_pipe_open(xxemul_windows *p, const char *path, uint32_t desired, uint32_t inherit, int probe)
{
    uint32_t access = ((desired & 0x90000001u) ? 1u : 0u) | ((desired & 0x50000002u) ? 2u : 0u);
    uint32_t error = 2u;
    if (p->process_tree) for (size_t i = 0; i < WIN_MAX_PIPES; ++i) {
        win_pipe *pipe = &p->process_tree->pipes[i];
        if (!pipe->readers || !pipe->name[0] || !win_equal(pipe->name, path + 9u)) continue;
        if (pipe->connected) { error = probe ? 121u : 231u; continue; }
        if (probe) return 1u;
        if (((access & 1u) && !(pipe->access & 2u)) || ((access & 2u) && !(pipe->access & 1u))) {
            error = 5u;
            break;
        }
        win_handle *entry = win_pipe_endpoint(p, pipe, 0, access, inherit);
        if (!entry) return WIN_INVALID_HANDLE;
        pipe->connected = 1u;
        win_pipe_notify(p->process_tree->root, (uint16_t)(i + 1u));
        return 0x100u + entry->root_slot;
    }
    p->last_error = error;
    return probe ? 0u : WIN_INVALID_HANDLE;
}

static uint64_t win_named_pipe_connect(xxemul_windows *p, const uint64_t *a, int disconnect)
{
    win_handle *entry = win_handle_at(p, a[0]);
    win_pipe *pipe = win_pipe_at(p, entry);
    if (!pipe || !entry->pipe_server) { p->last_error = 6u; return 0u; }
    if (disconnect) {
        if (!pipe->connected) { p->last_error = 233u; return 0u; }
        win_pipe *peer = &p->process_tree->pipes[entry->pipe_peer - 1u];
        ++pipe->generation;
        pipe->clients = pipe->connected = 0u;
        pipe->count = pipe->head = peer->count = peer->head = 0u;
        return 1u;
    }
    if (pipe->connected) {
        if (entry->pipe_connect == UINT64_MAX) { entry->pipe_connect = 0u; return 1u; }
        p->last_error = 535u; /* ERROR_PIPE_CONNECTED */
        return 0u;
    }
    if (!a[1]) { p->last_error = 536u; return 0u; }
    uint8_t width = win_word_size(p->emulator);
    uint64_t handle;
    if (!win_load(p, a[1] + 2u * width + 8u, width, &handle) || !win_store(p, a[1], width, 0x103u) ||
        !win_store(p, a[1] + width, width, 0u)) { p->last_error = 998u; return 0u; }
    if (handle) {
        win_handle *event = win_handle_at(p, handle);
        if (!event || event->kind != WIN_HANDLE_EVENT) { p->last_error = 6u; return 0u; }
        event->signaled = 0u;
    }
    entry->pipe_connect = a[1];
    p->last_error = 997u;
    return 0u;
}
