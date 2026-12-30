/* The MSVC exception_ptr ABI is a record pointer and an owner pointer. Keep
 * the record and its independent copy of the object in a guest heap block. */
enum { WIN_CXX_PTR_RECORD = 16u, WIN_CXX_PTR_OBJECT = 192u };

static int win_cxx_ptr_store(xxemul_windows *process, uint64_t address, uint64_t block)
{
    uint8_t bytes[16] = {0};
    uint8_t width = win_word_size(process->emulator);
    const uint64_t record = block ? block + WIN_CXX_PTR_RECORD : 0u;
    if (width == 8u) {
        win_put64(bytes, record);
        win_put64(bytes + 8u, block);
    } else {
        win_put32(bytes, (uint32_t)record);
        win_put32(bytes + 4u, (uint32_t)block);
    }
    return win_write(process, address, bytes, 2u * width);
}

static void win_cxx_ptr_free(xxemul_windows *process, uint64_t block)
{
    win_allocation *entry = win_find_allocation(process, block);
    if (entry) win_allocation_release(process, entry);
}

static int win_cxx_ptr_metadata(xxemul_windows *process, const win_seh_frame *record, uint32_t *type)
{
    const int relative = process->emulator->arch == XXEMUL_ARCH_ARM || win_word_size(process->emulator) == 8u;
    const uint64_t base = relative ? record->information[3] : 0u;
    uint32_t info[4], entries[2];
    if (!(relative ? win_seh_cxx64_is_cxx(record) : win_seh_cxx_is_cxx(record))) {
        memset(type, 0, 7u * sizeof(type[0]));
        return 1;
    }
    return record->information[1] && win_seh_cxx64_words(process, record->information[2], info, 4u) && info[3] &&
           win_seh_cxx64_words(process, base + info[3], entries, 2u) && entries[0] && entries[1] &&
           win_seh_cxx64_words(process, base + entries[1], type, 7u) && type[5] && type[5] <= WIN_MAX_IO;
}

static win_seh_frame *win_cxx_ptr_frame(xxemul_windows *process, const xxemul_x86_state *caller, const xxemul_arm_state *arm,
                                        uint64_t sp, xxemul_status *status)
{
    win_seh_frame *frame = win_seh_new_frame(process);
    if (!frame) {
        *status = XXEMUL_STATUS_LIMIT_REACHED;
        return NULL;
    }
    frame->saved = frame->walk = *caller;
    frame->saved_arm = frame->walk_arm = *arm;
    frame->saved_mode = process->emulator->mode;
    frame->kind = WIN_SEH_FILTER_API;
    frame->control_pc_unwound = 1u;
    if (!win_seh_arena(process, frame, sp) || !win_seh_capture(process, frame)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return NULL;
    }
    ++process->seh_depth;
    return frame;
}

static xxemul_status win_cxx_ptr_raise(xxemul_windows *process, win_seh_frame *frame)
{
    xxemul_x86_state cpu = frame->saved;
    xxemul_arm_state arm = frame->saved_arm;
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t stub = process->runtime_base + WIN_SEH_RETURN_OFFSET;
    const uint64_t address = process->emulator->arch == XXEMUL_ARCH_ARM ? arm.pc : cpu.ip;
    /* The copied exception object is on the synthetic caller's stack. The
     * table walk crosses its return stub to the original C++ caller. */
    frame->call_kind = WIN_SEH_CALL_CXX_PTR_RAISE;
    cpu.ip = arm.pc = stub;
    cpu.gpr[XXEMUL_X86_RSP] = frame->call_sp + width;
    arm.sp = frame->call_sp;
    return win_seh_begin(process, &cpu, &arm, frame->code, frame->flags & 1u, address, 0u,
                         frame->parameter_count, frame->information, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, 1);
}

static xxemul_status win_cxx_ptr_return(xxemul_windows *process, win_seh_frame *frame)
{
    if (frame->call_kind == WIN_SEH_CALL_CXX_PTR_RAISE) return win_cxx_ptr_raise(process, frame);
    const uint64_t block = frame->cxx.pointer_block;
    if (frame->call_kind == WIN_SEH_CALL_CXX_PTR_COPY) {
        if (!win_cxx_ptr_store(process, frame->cxx.pointer_output, block)) {
            win_cxx_ptr_free(process, block);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    } else win_cxx_ptr_free(process, block);
    xxemul_status status = win_avx_restore_saved(process->emulator, frame->saved_context);
    if (status == XXEMUL_STATUS_OK) --process->seh_depth;
    return status;
}

static xxemul_status win_cxx_ptr_call(xxemul_windows *process, win_seh_frame *frame, uint64_t function, unsigned kind,
                                       const uint64_t *args, unsigned count)
{
    const unsigned thiscall = process->emulator->arch == XXEMUL_ARCH_X86 && win_word_size(process->emulator) == 4u;
    xxemul_status status = win_seh_invoke(process, frame, function, kind, args + thiscall, count - thiscall);
    if (status == XXEMUL_STATUS_OK && thiscall) process->emulator->x86.gpr[XXEMUL_X86_RCX] = args[0];
    return status;
}

static xxemul_status win_cxx_ptr_release(xxemul_windows *process, uint64_t block, const xxemul_x86_state *caller, const xxemul_arm_state *arm)
{
    uint64_t refs;
    uint32_t info[2];
    win_seh_frame record = {0};
    if (!block) return XXEMUL_STATUS_OK;
    if (!win_find_allocation(process, block) || !win_load(process, block, 4u, &refs) || !refs)
        return XXEMUL_STATUS_INVALID_IMAGE;
    if (refs > 1u) return win_store(process, block, 4u, refs - 1u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_seh_read_record(process, block + WIN_CXX_PTR_RECORD, &record)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const int relative = process->emulator->arch == XXEMUL_ARCH_ARM || win_word_size(process->emulator) == 8u;
    if (!(relative ? win_seh_cxx64_is_cxx(&record) : win_seh_cxx_is_cxx(&record)) ||
        !win_seh_cxx64_words(process, record.information[2], info, 2u) || !info[1]) {
        win_cxx_ptr_free(process, block);
        return XXEMUL_STATUS_OK;
    }
    const uint64_t sp = process->emulator->arch == XXEMUL_ARCH_ARM ? arm->sp : caller->gpr[XXEMUL_X86_RSP];
    xxemul_status status;
    win_seh_frame *frame = win_cxx_ptr_frame(process, caller, arm, sp, &status);
    if (!frame) return status;
    frame->cxx.pointer_block = block;
    const uint64_t args[] = {record.information[1]};
    status = win_cxx_ptr_call(process, frame, (relative ? record.information[3] : 0u) + info[1], WIN_SEH_CALL_CXX_PTR_DESTROY, args, 1u);
    if (status != XXEMUL_STATUS_OK) --process->seh_depth;
    return status;
}

static xxemul_status win_cxx_ptr_clone(xxemul_windows *process, win_seh_frame *record, uint64_t output, int rethrow,
                                       const xxemul_x86_state *caller, const xxemul_arm_state *arm)
{
    uint32_t type[7];
    uint64_t block = 0u, destination = 0u, source = record->information[1];
    uint64_t sp = process->emulator->arch == XXEMUL_ARCH_ARM ? arm->sp : caller->gpr[XXEMUL_X86_RSP];
    xxemul_status status;
    const int relative = process->emulator->arch == XXEMUL_ARCH_ARM || win_word_size(process->emulator) == 8u;
    if (!win_cxx_ptr_metadata(process, record, type)) return XXEMUL_STATUS_INVALID_IMAGE;
    const uint64_t copy = type[5] && !(type[0] & 1u) && type[6] ? (relative ? record->information[3] : 0u) + type[6] : 0u;
    if (copy && !(relative ? win_seh_cxx64_adjust(process, source, type + 2u, &source) :
                              win_seh_cxx_adjust(process, source, type + 2u, &source))) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (rethrow) {
        if (sp < type[5]) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (type[5]) sp = destination = (sp - type[5]) & ~UINT64_C(15);
    } else {
        block = win_heap_alloc(process, WIN_CXX_PTR_OBJECT + type[5]);
        if (!block) return XXEMUL_STATUS_LIMIT_REACHED;
        if (type[5]) destination = block + WIN_CXX_PTR_OBJECT;
        record->record = block + WIN_CXX_PTR_RECORD;
        record->pointers = block + WIN_CXX_PTR_OBJECT - 16u;
    }
    if (type[5]) record->information[1] = destination;
    record->flags = 1u;
    record->linked_record = 0u;
    if (block && (!win_store(process, block, 4u, 1u) || !win_seh_record(process, record))) {
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        goto failed;
    }
    if (type[5] && !copy) {
        status = win_crt_copy(process, destination, source, type[5]);
        if (status != XXEMUL_STATUS_OK) goto failed;
    }
    if (copy || rethrow) {
        win_seh_frame *frame = win_cxx_ptr_frame(process, caller, arm, sp, &status);
        if (!frame) goto failed;
        frame->cxx.pointer_block = block;
        frame->cxx.pointer_output = output;
        frame->code = record->code;
        frame->flags = record->flags;
        frame->parameter_count = record->parameter_count;
        memcpy(frame->information, record->information, sizeof(frame->information));
        if (!copy) return win_cxx_ptr_raise(process, frame);
        const uint64_t args[] = {destination, source, 1u};
        status = win_cxx_ptr_call(process, frame, copy, rethrow ? WIN_SEH_CALL_CXX_PTR_RAISE : WIN_SEH_CALL_CXX_PTR_COPY,
                                  args, type[0] & 4u ? 3u : 2u);
        if (status == XXEMUL_STATUS_OK) return status;
        --process->seh_depth;
    } else if (win_cxx_ptr_store(process, output, block)) return XXEMUL_STATUS_OK;
    else status = XXEMUL_STATUS_ADDRESS_FAULT;
failed:
    if (block) win_cxx_ptr_free(process, block);
    return status;
}

static int win_cxx_ptr_current(xxemul_windows *process, win_seh_frame *record)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t published;
    if (!win_load(process, win_crt_exception_slots(process, process->thread_current), width, &published)) return -1;
    if (published) return win_seh_read_record(process, published, record) ? 1 : -1;
    for (size_t i = process->seh_depth; i; --i) {
        const win_seh_frame *frame = win_seh_frame_at(process, i - 1u);
        if (frame->call_kind != WIN_SEH_CALL_CXX_CATCH && frame->call_kind != WIN_SEH_CALL_CXX_DESTROY) continue;
        record->code = frame->code;
        record->flags = frame->flags;
        record->exception_address = frame->exception_address;
        record->parameter_count = frame->parameter_count;
        memcpy(record->information, frame->information, sizeof(record->information));
        return 1;
    }
    return 0;
}

static int win_cxx_ptr_api(xxemul_windows *process, const char *method, const uint64_t *args, const xxemul_x86_state *caller,
                            const xxemul_arm_state *arm, uint64_t *value, xxemul_status *status)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t first = 0u, second = 0u;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (win_prefix(method, "Create@@")) {
        if (win_cxx_ptr_store(process, args[0], 0u)) *status = XXEMUL_STATUS_OK;
    } else if (win_prefix(method, "CurrentException@@") || win_prefix(method, "CopyException@@") || win_prefix(method, "Rethrow@@")) {
        win_seh_frame record = {0};
        const int rethrow = win_prefix(method, "Rethrow@@");
        if (win_prefix(method, "CopyException@@")) {
            const int relative = process->emulator->arch == XXEMUL_ARCH_ARM || width == 8u;
            record.code = 0xe06d7363u;
            record.parameter_count = relative ? 4u : 3u;
            record.information[0] = 0x19930520u;
            record.information[1] = args[1];
            record.information[2] = args[2];
            if (relative) record.information[3] = win_seh_cxx64_module(process, args[2]);
        } else if (rethrow) {
            if (!win_load(process, args[0], width, &first)) return 1;
            if (!first) {
                *status = win_cxx_standard_throw(process, WIN_CXX_BAD_EXCEPTION, 0u, caller, arm);
                return 1;
            }
            if (!win_seh_read_record(process, first, &record)) return 1;
        } else {
            const int current = win_cxx_ptr_current(process, &record);
            if (current <= 0) {
                if (!current) *status = XXEMUL_STATUS_OK;
                return 1;
            }
            /* A terminate handler can see the empty rethrow record. There
             * is no exception object to copy into an exception_ptr. */
            if (win_seh_empty_rethrow(&record)) {
                *status = win_crt_terminate_reports_fault(process) ? win_seh_terminate(process, 0xc0000409u) : win_onexit_halt(process, 3u);
                return 1;
            }
        }
        *status = win_cxx_ptr_clone(process, &record, args[0], rethrow, caller, arm);
    } else if (win_prefix(method, "Copy@@") || win_prefix(method, "Assign@@")) {
        const int assign = win_prefix(method, "Assign@@");
        uint64_t refs = 0u;
        if (!win_load(process, args[1] + width, width, &second) ||
            (assign && !win_load(process, args[0] + width, width, &first))) return 1;
        if (second && (!win_find_allocation(process, second) || !win_load(process, second, 4u, &refs) || !refs || refs >= UINT32_MAX))
            return 1;
        if (!win_cxx_ptr_store(process, args[0], second)) return 1;
        if (second && !win_store(process, second, 4u, refs + 1u)) return 1;
        *status = win_cxx_ptr_release(process, first, caller, arm);
    } else if (win_prefix(method, "Destroy@@")) {
        if (!win_load(process, args[0] + width, width, &first) || !win_cxx_ptr_store(process, args[0], 0u)) return 1;
        *status = win_cxx_ptr_release(process, first, caller, arm);
    } else if (win_prefix(method, "ToBool@@")) {
        if (win_load(process, args[0], width, &first)) {
            *value = first != 0u;
            *status = XXEMUL_STATUS_OK;
        }
    } else if (win_prefix(method, "Swap@@") || win_prefix(method, "Compare@@")) {
        if (!win_load(process, args[0] + width, width, &first) || !win_load(process, args[1] + width, width, &second)) return 1;
        if (win_prefix(method, "Compare@@")) *value = first == second;
        else if (!win_cxx_ptr_store(process, args[0], second) || !win_cxx_ptr_store(process, args[1], first)) return 1;
        *status = XXEMUL_STATUS_OK;
    } else return 0;
    return 1;
}
