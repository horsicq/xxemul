/* SPDX-License-Identifier: MIT */

static int win_variant_reference_method(xxemul_windows *process, uint64_t object, unsigned slot, uint64_t *method)
{
    uint8_t width = win_word_size(process->emulator);
    uint64_t vtable;
    return win_load(process, object, width, &vtable) && vtable <= UINT64_MAX - slot * width &&
           win_load(process, vtable + slot * width, width, method) && *method &&
           xxemul_windows_memory_access(process, *method, 1u, 8u, 1);
}

static void win_variant_reference_invoke(xxemul_windows *process, const win_variant_reference_frame *frame,
                                         uint64_t object, uint64_t method, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (win_word_size(process->emulator) == 8u) cpu->gpr[XXEMUL_X86_RCX] = object;
    cpu->gpr[XXEMUL_X86_RSP] = frame->call_sp;
    cpu->ip = method;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = frame->caller.ip;
        info->next_address = method;
        info->size = 1u;
    }
}

static int win_variant_reference_stack(xxemul_windows *process, const win_variant_reference_frame *frame, uint64_t object)
{
    uint8_t width = win_word_size(process->emulator);
    uint8_t stack[40] = {0};
    uint64_t sentinel = process->runtime_base + WIN_VARIANT_REF_RETURN_OFFSET;
    if (width == 8u) win_put64(stack, sentinel);
    else {
        win_put32(stack, (uint32_t)sentinel);
        win_put32(stack + 4u, (uint32_t)object);
    }
    return win_write(process, frame->call_sp, stack, width == 8u ? sizeof(stack) : 8u);
}

static xxemul_status win_variant_reference_finish(xxemul_windows *process, win_variant_reference_frame *frame,
                                                   uint64_t result, xxemul_status status, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    uint8_t width = win_word_size(emulator);
    const uint64_t previous = emulator->x86.ip;
    emulator->x86 = frame->caller;
    emulator->x87_control = frame->control;
    emulator->x86_mxcsr = frame->mxcsr;
    if (status == XXEMUL_STATUS_OK) {
        emulator->x86.gpr[XXEMUL_X86_RAX] = result;
        emulator->x86.gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : frame->source ? 12u : 8u;
        emulator->x86.ip = frame->return_address;
        if (info) {
            memset(info, 0, sizeof(*info));
            info->address = previous;
            info->next_address = frame->return_address;
            info->size = 1u;
        }
    }
    --process->threads[process->thread_current].variant_reference_depth;
    return status;
}

/* Guest-owned IUnknown methods run in the current thread. Staged API work
 * resumes only after a real stdcall/Win64 return, including nested callbacks. */
static int win_variant_reference_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    if (ip != process->runtime_base + WIN_VARIANT_REF_RETURN_OFFSET) {
        /* An SEH unwind can leave a callback without returning to its trap. */
        while (thread->variant_reference_depth &&
               emulator->x86.gpr[XXEMUL_X86_RSP] >= thread->variant_references[thread->variant_reference_depth - 1u].caller.gpr[XXEMUL_X86_RSP])
            --thread->variant_reference_depth;
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->variant_reference_depth) return 1;
    win_variant_reference_frame *frame = &thread->variant_references[thread->variant_reference_depth - 1u];
    if (emulator->x86.gpr[XXEMUL_X86_RSP] != frame->call_sp + 8u) return 1;
    if (frame->releasing && frame->retain) {
        uint8_t width = win_word_size(emulator);
        if (!win_variant_reference_stack(process, frame, frame->retain) ||
            !win_write(process, frame->destination, frame->bytes, width == 8u ? 24u : 16u)) {
            *status = win_variant_reference_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            return 1;
        }
        frame->releasing = 0u;
        emulator->x86 = frame->caller;
        emulator->x87_control = frame->control;
        emulator->x86_mxcsr = frame->mxcsr;
        win_variant_reference_invoke(process, frame, frame->retain, frame->retain_method, info);
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
    uint64_t result = 0u;
    *status = frame->releasing && frame->source ? win_variant_copy(process, frame->destination, frame->source, &result) : XXEMUL_STATUS_OK;
    *status = win_variant_reference_finish(process, frame, result, *status, info);
    return 1;
}

static int win_variant_reference_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_address,
                                     xxemul_step_info *info, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    uint8_t width = win_word_size(process->emulator);
    uint8_t source[24];
    size_t size = width == 8u ? 24u : 16u;
    uint64_t release = 0u, retain = 0u, release_method = 0u, retain_method = 0u, type = 0u;
    int copying;
    if (!win_equal(api->module, "oleaut32.dll") || !args[0]) return 0;
    copying = win_equal(api->name, "VariantCopy");
    if (!copying && !win_equal(api->name, "VariantClear")) return 0;
    if (copying) {
        if (!args[1] || args[0] == args[1] || !win_read(process, args[1], source, size)) return 0;
        uint16_t source_type = win_le16(source);
        if (win_variant_interface_type(source_type)) retain = width == 8u ? win_le64(source + 8u) : win_le32(source + 8u);
        else if (win_variant_kind(source_type) == WIN_VARIANT_UNSUPPORTED || win_variant_kind(source_type) == WIN_VARIANT_INVALID) return 0;
    }
    if (!win_load(process, args[0], 2u, &type)) return 0;
    if (win_variant_interface_type((uint16_t)type) && !win_load(process, args[0] + 8u, width, &release)) return 0;
    if (!retain && !release) return 0;

    const uint64_t outer_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (thread->variant_reference_depth == WIN_VARIANT_REF_DEPTH) return 1;
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (outer_sp < 64u || !xxemul_windows_memory_access(process, args[0], copying ? size : 2u, 1u, 1) ||
        (release && !win_variant_reference_method(process, release, 2u, &release_method)) ||
        (retain && !win_variant_reference_method(process, retain, 1u, &retain_method))) return 1;

    win_variant_reference_frame *frame = &thread->variant_references[thread->variant_reference_depth];
    *frame = (win_variant_reference_frame){.caller = process->emulator->x86, .return_address = return_address,
        .call_sp = (outer_sp & ~UINT64_C(15)) - (width == 8u ? 40u : 16u), .destination = args[0],
        .source = copying ? args[1] : 0u, .retain = retain, .retain_method = retain_method,
        .control = process->emulator->x87_control, .mxcsr = process->emulator->x86_mxcsr, .releasing = release != 0u};
    if (retain) memcpy(frame->bytes, source, size);
    const uint64_t object = release ? release : retain;
    if (!win_variant_reference_stack(process, frame, object)) return 1;
    if (release) {
        if (!win_store(process, args[0], 2u, 0u)) return 1;
    } else {
        uint64_t result = 0u;
        *status = win_variant_clear(process, args[0], &result);
        if (*status != XXEMUL_STATUS_OK) return 1;
        if (result) {
            ++thread->variant_reference_depth;
            *status = win_variant_reference_finish(process, frame, result, XXEMUL_STATUS_OK, info);
            return 1;
        }
        if (!win_write(process, args[0], source, size)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    }
    ++thread->variant_reference_depth;
    win_variant_reference_invoke(process, frame, object, release ? release_method : retain_method, info);
    *status = XXEMUL_STATUS_OK;
    return 1;
}
