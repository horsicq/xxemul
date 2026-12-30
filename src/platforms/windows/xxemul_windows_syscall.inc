/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#define WIN_NT_ACCESS_VIOLATION UINT32_C(0xc0000005)
#define WIN_NT_INVALID_HANDLE UINT32_C(0xc0000008)
#define WIN_NT_INVALID_PARAMETER UINT32_C(0xc000000d)
#define WIN_NT_INVALID_SYSTEM_SERVICE UINT32_C(0xc000001c)
#define WIN_NT_NOT_SUPPORTED UINT32_C(0xc00000bb)

static uint32_t win64_memory_status(uint32_t error)
{
    switch (error) {
        case 8u: return UINT32_C(0xc0000017); /* STATUS_NO_MEMORY */
        case 50u: return WIN_NT_NOT_SUPPORTED;
        case 487u: return UINT32_C(0xc0000018); /* STATUS_CONFLICTING_ADDRESSES */
        case 998u: return WIN_NT_ACCESS_VIOLATION;
        default: return WIN_NT_INVALID_PARAMETER;
    }
}

static int win64_read_argument(xxemul_windows *process, uint64_t address, uint64_t *value)
{
    return xxemul_windows_memory_access(process, address, 8u, 0u, 0) && win_load(process, address, 8u, value);
}

static uint32_t win64_virtual_memory(xxemul_windows *process, const uint64_t *arg, int allocate)
{
    uint64_t address, size, aligned, rounded, value = 0u;
    uint64_t base_out = arg[1], size_out = arg[allocate ? 3u : 2u];
    uint64_t page_mask = WIN_MEMORY_PAGE_SIZE - 1u;
    uint32_t last_error = process->last_error, error;
    xxemul_status status;

    if (!win_is_current_process_handle(process, arg[0], 8u)) return WIN_NT_INVALID_HANDLE;
    if (allocate && arg[2]) return WIN_NT_NOT_SUPPORTED; /* ZeroBits placement */
    if (!win64_read_argument(process, base_out, &address) || !win64_read_argument(process, size_out, &size) ||
        !xxemul_windows_memory_access(process, base_out, 8u, 1u, 0) || !xxemul_windows_memory_access(process, size_out, 8u, 1u, 0))
        return WIN_NT_ACCESS_VIOLATION;
    if (!size || size > UINT64_MAX - (address & page_mask) - page_mask) return WIN_NT_INVALID_PARAMETER;
    aligned = address & ~page_mask;
    rounded = (size + (address & page_mask) + page_mask) & ~page_mask;

    if (allocate) {
        const uint64_t arguments[] = {address, size, arg[4], arg[5]};
        win_memory_api(process, "VirtualAlloc", arguments, &value, &status);
        aligned = value;
    } else {
        const uint64_t arguments[] = {address, size, arg[3], arg[4]};
        win_memory_api(process, "VirtualProtect", arguments, &value, &status);
    }
    error = process->last_error;
    process->last_error = last_error;
    if (status != XXEMUL_STATUS_OK) return WIN_NT_ACCESS_VIOLATION;
    if (!value) return win64_memory_status(error);
    if (!win_store(process, base_out, 8u, aligned) || !win_store(process, size_out, 8u, rounded)) return WIN_NT_ACCESS_VIOLATION;
    return 0u;
}

static uint32_t win64_create_thread(xxemul_windows *process, const uint64_t *arg)
{
    uint64_t handle;
    uint32_t last_error, error;
    xxemul_status status;

    if (!win_is_current_process_handle(process, arg[3], 8u)) return WIN_NT_INVALID_HANDLE;
    if (arg[2] || (arg[6] & ~UINT64_C(1)) || arg[7] || arg[10]) return WIN_NT_NOT_SUPPORTED;
    if (arg[9] && arg[9] < arg[8]) return WIN_NT_INVALID_PARAMETER;
    if (!xxemul_windows_memory_access(process, arg[0], 8u, 1u, 0)) return WIN_NT_ACCESS_VIOLATION;
    if (!xxemul_windows_memory_access(process, arg[4], 1u, 8u, 0)) return WIN_NT_ACCESS_VIOLATION;

    const uint64_t arguments[] = {0u, arg[9] ? arg[9] : arg[8], arg[4], arg[5],
                                  (arg[6] ? 4u : 0u) | (arg[9] ? 0x10000u : 0u), 0u};
    last_error = process->last_error;
    status = win_thread_create(process, arguments, &handle, arg[8], 0);
    error = process->last_error;
    process->last_error = last_error;
    if (status != XXEMUL_STATUS_OK) return WIN_NT_NOT_SUPPORTED;
    if (!handle) return win64_memory_status(error);
    if (!win_store(process, arg[0], 8u, handle)) return WIN_NT_ACCESS_VIOLATION;
    return 0u;
}

static uint32_t win64_wait_deadline(xxemul_windows *process, uint64_t timeout, uint64_t *deadline)
{
    uint64_t time_value, interval, millis;
    if (!timeout) {
        *deadline = UINT64_MAX;
        return 0u;
    }
    if (!win64_read_argument(process, timeout, &time_value)) return WIN_NT_ACCESS_VIOLATION;
    if (time_value >> 63u) {
        interval = 0u - time_value; /* Negative, relative in 100 ns units. */
    } else if (time_value) {
        time_t now = time(NULL);
        uint64_t file_time;
        if (now == (time_t)-1) return WIN_NT_NOT_SUPPORTED;
        file_time = (uint64_t)now * UINT64_C(10000000) + UINT64_C(116444736000000000);
        interval = time_value > file_time ? time_value - file_time : 0u;
    } else {
        interval = 0u;
    }
    millis = interval / 10000u + (interval % 10000u != 0u);
    *deadline = process->scheduler_tick + millis;
    return 0u;
}

static uint32_t win64_wait(xxemul_windows *process, const uint64_t *arg, int delay, int *yield)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    uint64_t deadline;
    uint32_t result;
    if ((uint8_t)arg[delay ? 0u : 1u]) return WIN_NT_NOT_SUPPORTED;
    if (delay && !arg[1]) return WIN_NT_ACCESS_VIOLATION;
    result = win64_wait_deadline(process, arg[delay ? 1u : 2u], &deadline);
    if (result) return result;

    if (delay) {
        if (win_dll_thread_active(process)) return WIN_NT_NOT_SUPPORTED;
        if (deadline > process->scheduler_tick) {
            thread->blocked = 1u;
            thread->deadline = deadline;
        }
        *yield = 1;
        return 0u;
    }

    win_handle *entry = win_handle_at(process, arg[0]);
    if (!entry || entry->kind == WIN_HANDLE_FILE) return WIN_NT_INVALID_HANDLE;
    if (win_sync_ready(process, entry, thread->id)) return (uint32_t)win_sync_consume(entry, thread->id);
    if (deadline > process->scheduler_tick) {
        if (win_dll_thread_active(process)) return WIN_NT_NOT_SUPPORTED;
        thread->blocked = 2u;
        thread->deadline = deadline;
        thread->wait_count = 1u;
        thread->wait_handles[0] = arg[0];
        thread->wait_all = 0u;
        thread->wait_messages = 0u;
        thread->native_wait = 1u;
        *yield = 1;
    }
    return 0x102u; /* STATUS_TIMEOUT, replaced when a blocked wait is signaled. */
}

static uint32_t win64_call_service(xxemul_windows *process, const win64_service *service, const uint64_t *arg, int *yield)
{
    switch (service->number) {
        case WIN64_NT_ALLOCATE_VIRTUAL_MEMORY: return win64_virtual_memory(process, arg, 1);
        case WIN64_NT_PROTECT_VIRTUAL_MEMORY: return win64_virtual_memory(process, arg, 0);
        case WIN64_NT_CREATE_THREAD_EX: return win64_create_thread(process, arg);
        case WIN64_NT_WAIT_FOR_SINGLE_OBJECT: return win64_wait(process, arg, 0, yield);
        case WIN64_NT_DELAY_EXECUTION: return win64_wait(process, arg, 1, yield);
        case WIN64_NT_CLOSE: return win_close_handle(process, arg[0]) ? 0u : WIN_NT_INVALID_HANDLE;
        case WIN64_NT_SET_INFORMATION_THREAD:
            if (!win_is_current_thread_handle(process, arg[0], 8u)) return WIN_NT_INVALID_HANDLE;
            /* Keep this service consistent with the guest's named API. */
            /* fall through */
        case WIN64_NT_QUERY_INFORMATION_PROCESS: {
            win_api api = {0};
            uint64_t value = 0u;
            (void)win_copy(api.name, sizeof(api.name), service->name);
            return win_call(process, &api, arg, &value) == XXEMUL_STATUS_OK ? (uint32_t)value : WIN_NT_NOT_SUPPORTED;
        }
    }
    return WIN_NT_INVALID_SYSTEM_SERVICE;
}

xxemul_status xxemul_windows_syscall(xxemul_windows *process, uint64_t *next_ip, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    uint64_t arguments[11] = {cpu->gpr[XXEMUL_X86_R10], cpu->gpr[XXEMUL_X86_RDX], cpu->gpr[XXEMUL_X86_R8], cpu->gpr[XXEMUL_X86_R9]};
    uint32_t number = (uint32_t)cpu->gpr[XXEMUL_X86_RAX], result = WIN_NT_INVALID_SYSTEM_SERVICE;
    int yield = 0;

    for (size_t i = 0u; i < sizeof(win64_services) / sizeof(win64_services[0]); ++i) {
        const win64_service *service = &win64_services[i];
        if (number != (uint32_t)service->number) continue;
        unsigned argument = 4u;
        for (; argument < service->argument_count; ++argument) {
            uint64_t offset = 8u + (uint64_t)argument * 8u;
            uint64_t stack = cpu->gpr[XXEMUL_X86_RSP];
            if (stack > UINT64_MAX - offset || !win64_read_argument(process, stack + offset, &arguments[argument])) break;
        }
        result = argument < service->argument_count ? WIN_NT_ACCESS_VIOLATION : win64_call_service(process, service, arguments, &yield);
        break;
    }
    cpu->gpr[XXEMUL_X86_RCX] = *next_ip;
    cpu->gpr[XXEMUL_X86_R11] = cpu->flags;
    cpu->gpr[XXEMUL_X86_RAX] = result;
    if (!yield) return XXEMUL_STATUS_OK;

    cpu->ip = *next_ip;
    xxemul_status status = win_thread_yield(process, info);
    *next_ip = cpu->ip;
    return status;
}
