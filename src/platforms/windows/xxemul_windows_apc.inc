/* SPDX-License-Identifier: MIT */

/* Asynchronous serial receive on Windows: the faithful analogue of a UART
 * receive interrupt. A guest arms a COM handle with ReadFileEx(...,
 * lpCompletionRoutine); the completion routine is a user APC that runs only
 * when the thread enters an alertable wait (SleepEx(TRUE) /
 * WaitForSingleObjectEx(TRUE)) and the port has data. The wait then returns
 * WAIT_IO_COMPLETION, exactly as Windows delivers an overlapped ReadFileEx. */

_Static_assert(WIN_APC_RETURN_OFFSET == WIN_IMAGE_LIST_READ_RETURN_OFFSET + WIN_THUNK_STRIDE &&
                   (WIN_APC_RETURN_OFFSET & (WIN_THUNK_STRIDE - 1u)) == 0u,
               "APC completion callback must have a private runtime return slot");

#define WIN_APC_WAIT_IO_COMPLETION 0x000000C0u
#define WIN_APC_MAX_TRANSFER 4096u /* bytes delivered per completion */

/* Return from a trapped kernel32 API, popping its stdcall arguments. */
static void win_apc_return(xxemul_windows *process, uint64_t return_ip, unsigned nargs, uint32_t value, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    const uint8_t width = win_word_size(process->emulator);
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = return_ip;
        info->size = 1u;
    }
    cpu->gpr[XXEMUL_X86_RAX] = value;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : (uint64_t)(4u + nargs * 4u);
    cpu->ip = return_ip;
}

/* Pick the first COM handle with a pending ReadFileEx whose port now has data. */
static win_handle *win_apc_ready_handle(xxemul_windows *process)
{
    unsigned i;
    for (i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *h = &process->handles[i];
        if (!h->in_use || h->kind != WIN_HANDLE_COMM || h->comm_apc_routine == 0u) continue;
        if (xxemul_serial_rx_count(process->emulator, h->comm_port) != 0u) return h;
    }
    return NULL;
}

/* Completion of the user APC: the routine has returned to the sentinel, so
 * restore the alertable-wait caller and hand it WAIT_IO_COMPLETION. */
static int win_apc_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    const uint8_t width = win_word_size(emulator);
    win_apc_frame *frame;
    xxemul_x86_state caller;
    if (ip != process->runtime_base + WIN_APC_RETURN_OFFSET) {
        /* Drop pending APC frames if SEH unwinds past the wait that queued them. */
        while (thread->apc_depth &&
               sp >= thread->apc_frames[thread->apc_depth - 1u].caller.gpr[XXEMUL_X86_RSP])
            --thread->apc_depth;
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->apc_depth) return 1;
    frame = &thread->apc_frames[thread->apc_depth - 1u];
    if (sp != frame->call_sp + (width == 8u ? 8u : 16u)) return 1;
    caller = frame->caller;
    caller.gpr[XXEMUL_X86_RAX] = frame->wait_result;
    caller.gpr[XXEMUL_X86_RSP] += frame->ret_pop;
    caller.ip = frame->return_ip;
    emulator->x86 = caller;
    emulator->x87_control = frame->control;
    emulator->x86_mxcsr = frame->mxcsr;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = process->runtime_base + WIN_APC_RETURN_OFFSET;
        info->next_address = frame->return_ip;
        info->size = 1u;
    }
    --thread->apc_depth;
    *status = XXEMUL_STATUS_OK;
    return 1;
}

/* ReadFileEx on a COM handle, and alertable waits that pump its completion. */
static int win_apc_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                       xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint8_t width = win_word_size(emulator);
    int is_readfileex, is_sleepex, is_waitex;
    unsigned wait_args;
    win_handle *comm;

    if (!win_equal(api->module, "kernel32.dll")) return 0;
    is_readfileex = win_equal(api->name, "ReadFileEx");
    is_sleepex = win_equal(api->name, "SleepEx");
    is_waitex = win_equal(api->name, "WaitForSingleObjectEx");
    if (!is_readfileex && !is_sleepex && !is_waitex) return 0;

    if (is_readfileex) {
        /* args: hFile, lpBuffer, nBytes, lpOverlapped, lpCompletionRoutine. */
        comm = win_handle_at(process, args[0]);
        *status = XXEMUL_STATUS_OK;
        if (!comm || comm->kind != WIN_HANDLE_COMM) {
            /* Only the serial async path is modeled; other handles fail cleanly. */
            win_apc_return(process, return_ip, 5u, 0u, info);
            process->last_error = 6u;
            return 1;
        }
        comm->comm_apc_routine = args[4];
        comm->comm_apc_overlapped = args[3];
        comm->comm_apc_buffer = args[1];
        comm->comm_apc_length = (uint32_t)args[2];
        win_apc_return(process, return_ip, 5u, 1u, info); /* queued; completes at an alertable wait */
        process->last_error = 0u;
        return 1;
    }

    /* SleepEx(ms, bAlertable) / WaitForSingleObjectEx(h, ms, bAlertable). */
    wait_args = is_sleepex ? 2u : 3u;
    if (!args[wait_args - 1u]) return 0; /* not alertable: let win_call handle it */
    comm = win_apc_ready_handle(process);
    if (comm == NULL || thread->apc_depth >= WIN_APC_DEPTH) return 0; /* nothing to deliver */

    {
        const uint64_t routine = comm->comm_apc_routine;
        const uint64_t overlapped = comm->comm_apc_overlapped;
        const uint64_t top = emulator->x86.gpr[XXEMUL_X86_RSP];
        const uint64_t sentinel = process->runtime_base + WIN_APC_RETURN_OFFSET;
        uint64_t call_sp;
        uint8_t data[WIN_APC_MAX_TRANSFER];
        size_t want = comm->comm_apc_length, taken;
        win_apc_frame *frame;

        if (want > sizeof(data)) want = sizeof(data);
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (top < 256u) return 1;
        taken = want ? xxemul_serial_read(emulator, comm->comm_port, data, want) : 0u;
        if (taken && !win_write(process, comm->comm_apc_buffer, data, taken)) return 1;
        /* OVERLAPPED: Internal (status) = 0, InternalHigh (bytes) = taken. */
        if (overlapped &&
            (!win_store(process, overlapped, width, 0u) ||
             !win_store(process, overlapped + width, width, (uint64_t)taken))) return 1;

        call_sp = (top & ~UINT64_C(15)) - 64u;
        if (!win_store(process, call_sp, width, sentinel)) return 1;
        if (width == 4u) {
            if (!win_store(process, call_sp + 4u, 4u, 0u) ||                 /* dwErrorCode */
                !win_store(process, call_sp + 8u, 4u, (uint32_t)taken) ||    /* dwBytesTransferred */
                !win_store(process, call_sp + 12u, 4u, overlapped)) return 1;/* lpOverlapped */
        }
        frame = &thread->apc_frames[thread->apc_depth++];
        memset(frame, 0, sizeof(*frame));
        frame->caller = emulator->x86;
        frame->return_ip = return_ip;
        frame->call_sp = call_sp;
        frame->control = emulator->x87_control;
        frame->mxcsr = emulator->x86_mxcsr;
        frame->ret_pop = width == 8u ? 8u : (uint32_t)(4u + wait_args * 4u);
        frame->wait_result = WIN_APC_WAIT_IO_COMPLETION;
        comm->comm_apc_routine = 0u; /* one-shot, like a consumed ReadFileEx */

        emulator->x86.gpr[XXEMUL_X86_RSP] = call_sp;
        if (width == 8u) {
            emulator->x86.gpr[XXEMUL_X86_RCX] = 0u;        /* dwErrorCode */
            emulator->x86.gpr[XXEMUL_X86_RDX] = (uint64_t)taken; /* dwBytesTransferred */
            emulator->x86.gpr[XXEMUL_X86_R8] = overlapped; /* lpOverlapped */
        }
        emulator->x86.ip = routine;
        if (info) {
            memset(info, 0, sizeof(*info));
            info->address = frame->caller.ip;
            info->next_address = routine;
            info->size = 1u;
        }
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
}
