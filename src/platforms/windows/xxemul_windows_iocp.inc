/* I/O completion ports: packets posted by the guest and the threads that wait
 * for them. No file I/O completes asynchronously here, so binding a file handle
 * fails, as it does on Windows for a handle opened without FILE_FLAG_OVERLAPPED.
 * The Go runtime uses a port as the timer wait of its scheduler. */
static int win_iocp_ready(const xxemul_windows *process, const win_handle *port)
{
    size_t slot = (size_t)(port - process->handles), i;
    for (i = 0u; i < process->iocp_count; ++i)
        if (process->iocp_packets[i].port == slot) return 1;
    return 0;
}

static void win_iocp_purge(xxemul_windows *process, size_t slot)
{
    size_t i, kept = 0u;
    for (i = 0u; i < process->iocp_count; ++i)
        if (process->iocp_packets[i].port != slot) process->iocp_packets[kept++] = process->iocp_packets[i];
    process->iocp_count = kept;
}

static int win_iocp_take(xxemul_windows *process, size_t slot, win_iocp_packet *packet)
{
    size_t i;
    for (i = 0u; i < process->iocp_count; ++i) {
        if (process->iocp_packets[i].port != slot) continue;
        *packet = process->iocp_packets[i];
        memmove(&process->iocp_packets[i], &process->iocp_packets[i + 1u], (process->iocp_count - i - 1u) * sizeof(*packet));
        --process->iocp_count;
        return 1;
    }
    return 0;
}

static int win_iocp_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip, xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t invalid = width == 8u ? UINT64_MAX : UINT32_MAX;
    unsigned nargs = 4u;
    uint64_t value = 0u;
    uint32_t error = 0u;
    win_handle *port;

    if (!win_equal(api->module, "kernel32.dll") && !win_equal(api->module, "kernelbase.dll")) return 0;
    *status = XXEMUL_STATUS_OK;
    if (win_equal(api->name, "CreateIoCompletionPort")) {
        port = args[1] ? win_handle_at(process, args[1]) : NULL;
        if (args[1] && (!port || port->kind != WIN_HANDLE_IOCP)) error = 6u;
        else if ((args[0] & invalid) != invalid || args[1]) error = 87u; /* Nothing can be bound to a port. */
        else {
            value = win_create_sync(process, WIN_HANDLE_IOCP, 0u, 0u, 0u);
            if (value) win_iocp_purge(process, (size_t)(win_handle_at(process, value) - process->handles));
            else error = process->last_error;
        }
    } else if (win_equal(api->name, "PostQueuedCompletionStatus")) {
        port = win_handle_at(process, args[0]);
        if (!port || port->kind != WIN_HANDLE_IOCP) error = 6u;
        else if (process->iocp_count == WIN_IOCP_PACKETS) error = 1450u; /* ERROR_NO_SYSTEM_RESOURCES */
        else {
            win_iocp_packet *packet = &process->iocp_packets[process->iocp_count++];
            packet->port = (size_t)(port - process->handles);
            packet->bytes = (uint32_t)args[1];
            packet->key = args[2];
            packet->overlapped = args[3];
            value = 1u;
        }
    } else if (win_equal(api->name, "GetQueuedCompletionStatus") || win_equal(api->name, "GetQueuedCompletionStatusEx")) {
        int extended = win_equal(api->name, "GetQueuedCompletionStatusEx");
        uint32_t timeout = (uint32_t)args[4], removed = 0u;
        /* The wait resumes by running this call again: the scheduler leaves
         * WAIT_TIMEOUT in RAX when it gave up on the wait. */
        int resumed = thread->iocp_waiting, expired = resumed && (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX] == 0x102u;
        win_iocp_packet packet;
        size_t slot;
        nargs = extended ? 6u : 5u;
        thread->iocp_waiting = 0u;
        port = win_handle_at(process, args[0]);
        slot = port ? (size_t)(port - process->handles) : 0u;
        if (!port || port->kind != WIN_HANDLE_IOCP) error = resumed ? 735u : 6u; /* ERROR_ABANDONED_WAIT_0 */
        else if (extended ? !args[1] || !(uint32_t)args[2] || !args[3] : !args[1] || !args[2] || !args[3]) error = 87u;
        else if (win_iocp_ready(process, port)) {
            value = 1u;
            if (extended) {
                /* OVERLAPPED_ENTRY: key, overlapped, Internal, byte count. */
                for (; removed < (uint32_t)args[2] && win_iocp_take(process, slot, &packet); ++removed) {
                    uint64_t entry = args[1] + (uint64_t)removed * width * 4u;
                    if (!win_store(process, entry, width, packet.key) || !win_store(process, entry + width, width, packet.overlapped) ||
                        !win_store(process, entry + 2u * width, width, 0u) || !win_store(process, entry + 3u * width, 4u, packet.bytes)) {
                        *status = XXEMUL_STATUS_ADDRESS_FAULT;
                        return 1;
                    }
                }
            } else {
                (void)win_iocp_take(process, slot, &packet);
                if (!win_store(process, args[1], 4u, packet.bytes) || !win_store(process, args[2], width, packet.key) ||
                    !win_store(process, args[3], width, packet.overlapped)) {
                    *status = XXEMUL_STATUS_ADDRESS_FAULT;
                    return 1;
                }
            }
        } else if (timeout && !expired && !win_dll_thread_active(process)) {
            if (!resumed) thread->iocp_deadline = timeout == UINT32_MAX ? UINT64_MAX : process->scheduler_tick + timeout;
            thread->iocp_waiting = 1u;
            thread->blocked = 2u;
            thread->deadline = thread->iocp_deadline;
            thread->wait_count = 1u;
            thread->wait_handles[0] = args[0];
            thread->wait_all = thread->wait_messages = thread->native_wait = 0u;
            thread->wait_message_mask = 0u;
            if (info) {
                memset(info, 0, sizeof(*info));
                info->address = process->emulator->x86.ip;
                info->size = 1u;
            }
            *status = win_thread_yield(process, info);
            return 1;
        } else {
            error = 258u; /* WAIT_TIMEOUT */
            if (!extended && !win_store(process, args[3], width, 0u)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
        }
        if (extended && args[3] && !win_store(process, args[3], 4u, removed)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    } else return 0;
    if (!value) {
        process->last_error = error;
        (void)win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, error);
    }
    win_apc_return(process, return_ip, nargs, (uint32_t)value, info);
    return 1;
}
