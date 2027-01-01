/* Keep the three-pointer registry in guest memory so the same walker handles
 * the process tables and the private tables maintained by guest DLLs. */
#define WIN_ONEXIT_TABLE_OFFSET (WIN_CRT_DATA_OFFSET + UINT64_C(0xf00))
#define WIN_QUICK_EXIT_TABLE_OFFSET (WIN_ONEXIT_TABLE_OFFSET + UINT64_C(0x20))
_Static_assert(WIN_QUICK_EXIT_TABLE_OFFSET + 24u <= WIN_CRT_ARGV_OFFSET, "CRT exit tables overlap argv");

typedef struct win_onexit_table {
    uint64_t first, last, end;
} win_onexit_table;

typedef enum win_onexit_kind {
    WIN_ONEXIT_NONE, WIN_ONEXIT_FULL, WIN_ONEXIT_QUICK, WIN_ONEXIT_CEXIT, WIN_ONEXIT_TABLE
} win_onexit_kind;

static int win_onexit_load(xxemul_windows *process, uint64_t address, win_onexit_table *table)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t bytes[24];
    if (!win_read(process, address, bytes, 3u * width)) return 0;
    table->first = width == 8u ? win_le64(bytes) : win_le32(bytes);
    table->last = width == 8u ? win_le64(bytes + width) : win_le32(bytes + width);
    table->end = width == 8u ? win_le64(bytes + 2u * width) : win_le32(bytes + 2u * width);
    return 1;
}

static int win_onexit_store(xxemul_windows *process, uint64_t address, const win_onexit_table *table)
{
    const uint8_t width = win_word_size(process->emulator);
    uint8_t bytes[24];
    if (width == 8u) {
        win_put64(bytes, table->first);
        win_put64(bytes + 8u, table->last);
        win_put64(bytes + 16u, table->end);
    } else {
        win_put32(bytes, (uint32_t)table->first);
        win_put32(bytes + 4u, (uint32_t)table->last);
        win_put32(bytes + 8u, (uint32_t)table->end);
    }
    return win_write(process, address, bytes, 3u * width);
}

static uint64_t win_onexit_table_address(const xxemul_windows *process, int quick)
{
    return process->runtime_base + (quick ? WIN_QUICK_EXIT_TABLE_OFFSET : WIN_ONEXIT_TABLE_OFFSET);
}

static int win_onexit_valid(const win_onexit_table *table, uint8_t width)
{
    return table->first <= table->last && table->last <= table->end &&
           (table->first || !table->end) && table->end - table->first <= WIN_MAX_IO &&
           ((table->first | table->last | table->end) & (width - 1u)) == 0u;
}

static void win_onexit_free(xxemul_windows *process, uint64_t address)
{
    win_allocation *entry = win_find_allocation(process, address);
    if (entry && !entry->virtual_memory) win_allocation_release(process, entry);
}

static xxemul_status win_onexit_register(xxemul_windows *process, uint64_t address, uint64_t target, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    win_onexit_table table;
    uint64_t replacement = 0u, previous = 0u;

    *result = UINT32_MAX;
    if (!address) return XXEMUL_STATUS_OK;
    if (!win_onexit_load(process, address, &table)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_onexit_valid(&table, width)) return XXEMUL_STATUS_OK;
    if (table.last == table.end) {
        const uint64_t used = table.last - table.first;
        const uint64_t capacity = used ? used + (used < 512u * width ? used : 512u * width) : 32u * width;
        if (capacity > WIN_MAX_IO) return XXEMUL_STATUS_OK;
        replacement = win_heap_alloc(process, capacity);
        if (!replacement) return XXEMUL_STATUS_OK;
        previous = table.first;
        if (used && !win_guest_move(process, replacement, previous, used)) {
            win_onexit_free(process, replacement);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        table = (win_onexit_table){replacement, replacement + used, replacement + capacity};
    }
    if (!win_store(process, table.last, width, target)) {
        if (replacement) win_onexit_free(process, replacement);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    table.last += width;
    if (!win_onexit_store(process, address, &table)) {
        if (replacement) win_onexit_free(process, replacement);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (previous) win_onexit_free(process, previous);
    *result = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_onexit_initialize(xxemul_windows *process, uint64_t address, uint64_t *result)
{
    win_onexit_table table;
    *result = UINT32_MAX;
    if (!address) return XXEMUL_STATUS_OK;
    if (!win_onexit_load(process, address, &table)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (table.first == table.end && !win_onexit_store(process, address, &(win_onexit_table){0}))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_onexit_registered(xxemul_windows *process, uint64_t address, win_onexit_cursor *cursor,
                                    uint64_t *target, uint64_t *result)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t sentinel = width == 8u ? UINT64_MAX : UINT32_MAX;
    win_onexit_table table;
    *target = 0u;
    *result = address ? 0u : UINT32_MAX;
    if (!address) return XXEMUL_STATUS_OK;
    if (!win_onexit_load(process, address, &table)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!table.first || table.first == sentinel) return XXEMUL_STATUS_OK;
    if (!win_onexit_valid(&table, width)) return XXEMUL_STATUS_ADDRESS_FAULT;

    /* A callback may leave through SEH or longjmp. Mark its slot before
     * calling it and keep the table bounds available for the next walk. */
    if (cursor->first != table.first || cursor->last != table.last) {
        cursor->first = table.first;
        cursor->last = table.last;
        cursor->next = table.last;
    }
    while (cursor->next > table.first) {
        cursor->next -= width;
        if (!win_load(process, cursor->next, width, target)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (*target) return win_store(process, cursor->next, width, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!win_onexit_store(process, address, &(win_onexit_table){0})) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_onexit_free(process, table.first);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_exit_leaks(xxemul_windows *process, uint64_t *target);

static xxemul_status win_onexit_next(xxemul_windows *process, uint64_t address, win_onexit_cursor *cursor,
                                     uint64_t *target, uint64_t *result)
{
    xxemul_status status = win_onexit_registered(process, address, cursor, target, result);
    /* Run the check after cleanup callbacks, which can release blocks or
     * change the debug flags. The dump returns through this same walker. */
    if (status == XXEMUL_STATUS_OK && !*target && cursor->check_leaks) {
        cursor->check_leaks = 0;
        return win_crt_exit_leaks(process, target);
    }
    return status;
}

static win_onexit_kind win_onexit_execution(const char *name)
{
    if (!strcmp(name, "exit")) return WIN_ONEXIT_FULL;
    if (!strcmp(name, "quick_exit")) return WIN_ONEXIT_QUICK;
    if (!strcmp(name, "_cexit")) return WIN_ONEXIT_CEXIT;
    if (!strcmp(name, "_execute_onexit_table")) return WIN_ONEXIT_TABLE;
    return WIN_ONEXIT_NONE;
}

/* Functions that end the process without running the atexit list. */
static int win_onexit_leaves(const char *name)
{
    return !strcmp(name, "ExitProcess") || !strcmp(name, "_exit") || !strcmp(name, "_Exit");
}

/* End the process at once. The callers notify the modules first: that
 * redirects the processor, so it cannot be done inside win_call. */
static xxemul_status win_onexit_halt(xxemul_windows *process, uint32_t code)
{
    win_fls_discard_crt(process, 1);
    process->exit_code = code;
    process->emulator->exit_code = (uint8_t)code;
    process->emulator->halted = 1u;
    (void)win_crt_out_flush_all(process); /* the C runtime DLL does it when it is detached */
    win_runtime_abandon_process(process);
    process->process_terminated = 1u;
    return XXEMUL_STATUS_HALTED;
}

static xxemul_status win_onexit_terminate(xxemul_windows *process, uint32_t code, xxemul_step_info *info)
{
    if (win_dll_exit_needed(process)) return win_dll_exit(process, code, info);
    return win_onexit_halt(process, code);
}

static xxemul_status win_onexit_x86_continue(xxemul_windows *process, win_onexit_frame *frame, xxemul_step_info *info)
{
    xxemul *e = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t ip = e->x86.ip;
    const uint8_t width = win_word_size(e);
    uint64_t target, result;
    xxemul_status status = win_onexit_next(process, frame->table, &frame->cursor, &target, &result);
    if (status != XXEMUL_STATUS_OK) return status;
    if (target) {
        if (!win_store(process, frame->callback_sp, width, process->runtime_base + WIN_ONEXIT_RETURN_OFFSET))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        e->x86.ip = target;
        e->x86.gpr[XXEMUL_X86_RSP] = frame->callback_sp;
    } else {
        --thread->onexit_depth;
        if (frame->terminate) {
            status = win_onexit_terminate(process, frame->code, info);
            if (status != XXEMUL_STATUS_HALTED) return status;
        } else {
            e->x86.ip = frame->return_ip;
            e->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp + width;
            e->x86.gpr[XXEMUL_X86_RAX] = result;
        }
    }
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = e->x86.ip;
        info->size = 1u;
    }
    return status;
}

static int win_onexit_x64_unwind(const xxemul_windows *process, xxemul_x86_state *state)
{
    const win_thread_context *thread = &process->threads[process->thread_current];
    for (size_t i = thread->onexit_depth; i; --i) {
        const win_onexit_frame *frame = &thread->onexit_frames[i - 1u];
        if (state->gpr[XXEMUL_X86_RSP] != frame->callback_sp + 8u) continue;
        /* The callback's unwind recovered the registers. Only the return slot
         * and the stack pointer of the emulated CRT call are missing. */
        state->ip = frame->return_ip;
        state->gpr[XXEMUL_X86_RSP] = frame->call_sp + 8u;
        return 1;
    }
    return 0;
}

static void win_onexit_x86_abandon(xxemul_windows *process, uint64_t sp)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    /* A search can continue execution inside the callback. Retire the frames
     * only when a restored context has actually left them. */
    while (thread->onexit_depth && sp >= thread->onexit_frames[thread->onexit_depth - 1u].call_sp)
        --thread->onexit_depth;
}

static int win_onexit_x86_api(xxemul_windows *process, const char *name, uint64_t argument, uint64_t return_ip,
                              xxemul_step_info *info, xxemul_status *status)
{
    const win_onexit_kind kind = win_onexit_execution(name);
    if (kind == WIN_ONEXIT_NONE) return 0;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t call_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    const uint64_t aligned_sp = call_sp & ~UINT64_C(15);
    const uint64_t reserved = win_word_size(process->emulator) == 8u ? 40u : 20u;
    if (thread->onexit_depth == WIN_MAX_ONEXIT_DEPTH || aligned_sp < reserved) {
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    win_onexit_frame *frame = &thread->onexit_frames[thread->onexit_depth++];
    *frame = (win_onexit_frame){
        .cursor.check_leaks = (uint8_t)(kind == WIN_ONEXIT_FULL),
        .table = kind == WIN_ONEXIT_TABLE ? argument : win_onexit_table_address(process, kind == WIN_ONEXIT_QUICK),
        .call_sp = call_sp, .callback_sp = aligned_sp - reserved, .return_ip = return_ip,
        .code = (uint32_t)argument, .terminate = (uint8_t)(kind == WIN_ONEXIT_FULL || kind == WIN_ONEXIT_QUICK)
    };
    *status = win_onexit_x86_continue(process, frame, info);
    if (*status != XXEMUL_STATUS_OK && *status != XXEMUL_STATUS_HALTED &&
        thread->onexit_depth && &thread->onexit_frames[thread->onexit_depth - 1u] == frame)
        --thread->onexit_depth;
    return 1;
}

static int win_onexit_x86_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    if (ip != process->runtime_base + WIN_ONEXIT_RETURN_OFFSET) {
        win_onexit_x86_abandon(process, sp);
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (thread->onexit_depth) {
        win_onexit_frame *frame = &thread->onexit_frames[thread->onexit_depth - 1u];
        if (sp == frame->callback_sp + win_word_size(process->emulator))
            *status = win_onexit_x86_continue(process, frame, info);
    }
    return 1;
}
