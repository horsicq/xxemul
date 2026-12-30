/* SPDX-License-Identifier: MIT */

enum {
    WIN_REFERENCE_VARIANT, WIN_REFERENCE_RELEASE, WIN_REFERENCE_CDECL,
    WIN_REFERENCE_STREAMBUF, WIN_REFERENCE_OSTREAM, WIN_REFERENCE_ISTREAM, WIN_REFERENCE_LOCALE,
    WIN_REFERENCE_IOS_CALLBACKS, WIN_REFERENCE_TIME_PUT
};

static xxemul_status win_stream_resume(xxemul_windows *, win_variant_reference_frame *, uint64_t, xxemul_step_info *);
static xxemul_status win_istream_resume(xxemul_windows *, win_variant_reference_frame *, uint64_t, xxemul_step_info *);
static xxemul_status win_locale_resume(xxemul_windows *, win_variant_reference_frame *, uint64_t, xxemul_step_info *);
static xxemul_status win_ios_callbacks_resume(xxemul_windows *, win_variant_reference_frame *, xxemul_step_info *);
static xxemul_status win_locale_time_put_resume(xxemul_windows *, win_variant_reference_frame *, uint64_t, xxemul_step_info *);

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
        emulator->x86.gpr[XXEMUL_X86_RAX] = width == 8u ? result : (uint32_t)result;
        if (width == 4u && frame->mode >= WIN_REFERENCE_STREAMBUF)
            emulator->x86.gpr[XXEMUL_X86_RDX] = (uint32_t)(result >> 32u);
        emulator->x86.gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : frame->mode >= WIN_REFERENCE_STREAMBUF ?
            4u + (uint64_t)frame->bytes[1] * 4u : frame->source ? 12u : 8u;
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

/* A reference-taking cdecl callback uses the same unwind bridge as an
 * IUnknown call. For ostream manipulators that return ios_base/basic_ios, the
 * outer API returns the original stream object in place of the callback result. */
static xxemul_status win_guest_reference_call(xxemul_windows *process, uint64_t method, uint64_t object,
                                              uint64_t stream_result, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t outer_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    uint64_t return_address;
    if (thread->variant_reference_depth == WIN_VARIANT_REF_DEPTH) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (outer_sp < 64u || !method || !xxemul_windows_memory_access(process, method, 1u, 8u, 1) ||
        !win_load(process, outer_sp, width, &return_address)) return XXEMUL_STATUS_ADDRESS_FAULT;

    win_variant_reference_frame *frame = &thread->variant_references[thread->variant_reference_depth];
    *frame = (win_variant_reference_frame){.caller = process->emulator->x86, .return_address = return_address,
        .call_sp = (outer_sp & ~UINT64_C(15)) - (width == 8u ? 40u : 16u), .destination = stream_result,
        .control = process->emulator->x87_control, .mxcsr = process->emulator->x86_mxcsr, .mode = WIN_REFERENCE_CDECL};
    if (!win_variant_reference_stack(process, frame, object)) return XXEMUL_STATUS_ADDRESS_FAULT;
    ++thread->variant_reference_depth;
    win_variant_reference_invoke(process, frame, object, method, info);
    return XXEMUL_STATUS_OK;
}

/* Stream callbacks carry explicit member arguments and can resume in several
 * stages. The scratch area after their argument homes is guest stack memory,
 * so a callback that unwinds needs no host allocation cleanup. */
static win_variant_reference_frame *win_guest_member_frame(xxemul_windows *process, unsigned mode,
                                                            unsigned outer_words, size_t scratch, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t outer_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    uint64_t return_address;
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (thread->variant_reference_depth == WIN_VARIANT_REF_DEPTH || scratch > 4096u || outer_words > 16u) return NULL;
    const uint64_t stack_bytes = 64u + ((scratch + 15u) & ~(size_t)15u) + (width == 8u ? 8u : 0u);
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    if ((outer_sp & ~UINT64_C(15)) < stack_bytes || !win_load(process, outer_sp, width, &return_address)) return NULL;
    win_variant_reference_frame *frame = &thread->variant_references[thread->variant_reference_depth];
    *frame = (win_variant_reference_frame){.caller = process->emulator->x86, .return_address = return_address,
        .call_sp = (outer_sp & ~UINT64_C(15)) - stack_bytes, .control = process->emulator->x87_control,
        .mxcsr = process->emulator->x86_mxcsr, .mode = (uint8_t)mode};
    if (width == 4u && (mode == WIN_REFERENCE_ISTREAM || mode == WIN_REFERENCE_OSTREAM) &&
        !win_load(process, win_current_teb(process), 4u, &frame->seh_registration)) return NULL;
    frame->bytes[1] = (uint8_t)outer_words;
    *status = XXEMUL_STATUS_OK;
    return frame;
}

static xxemul_status win_guest_member_invoke(xxemul_windows *process, win_variant_reference_frame *frame,
                                             uint64_t method, uint64_t object, const uint64_t *args, unsigned count,
                                             xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    xxemul *emulator = process->emulator;
    const uint8_t width = win_word_size(emulator);
    const uint64_t thunk = process->runtime_base + WIN_VARIANT_REF_RETURN_OFFSET;
    const uint64_t prior_ip = emulator->x86.ip;
    uint8_t stack[56] = {0};
    if (count > (width == 8u ? 5u : 8u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!method || !xxemul_windows_memory_access(process, method, 1u, 8u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (width == 8u) {
        win_put64(stack, thunk);
        for (unsigned i = 3u; i < count; ++i) win_put64(stack + 40u + (i - 3u) * 8u, args[i]);
    } else {
        win_put32(stack, (uint32_t)thunk);
        for (unsigned i = 0u; i < count; ++i) win_put32(stack + 4u + i * 4u, (uint32_t)args[i]);
    }
    if (!win_write(process, frame->call_sp, stack, width == 8u ? sizeof(stack) : 4u + count * 4u))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    if (frame == &thread->variant_references[thread->variant_reference_depth]) ++thread->variant_reference_depth;
    frame->bytes[0] = (uint8_t)count;
    emulator->x86 = frame->caller;
    emulator->x86.gpr[XXEMUL_X86_RCX] = object;
    emulator->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp;
    if (width == 8u) {
        static const unsigned registers[] = {XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
        for (unsigned i = 0u; i < count && i < sizeof(registers) / sizeof(*registers); ++i)
            emulator->x86.gpr[registers[i]] = args[i];
    }
    emulator->x86.ip = method;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = prior_ip;
        info->next_address = method;
        info->size = 1u;
    }
    return XXEMUL_STATUS_OK;
}

/* Guest-owned callbacks run in the current thread. Staged API work resumes
 * only after a guest return, including nested callbacks. */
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
    if (frame->mode >= WIN_REFERENCE_STREAMBUF) {
        const uint8_t width = win_word_size(emulator);
        const uint64_t expected = frame->call_sp + (width == 8u ? 8u : 4u + 4u * frame->bytes[0]);
        if (emulator->x86.gpr[XXEMUL_X86_RSP] != expected) return 1;
        const uint64_t result = width == 8u ? emulator->x86.gpr[XXEMUL_X86_RAX] :
            (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX] | ((uint64_t)(uint32_t)emulator->x86.gpr[XXEMUL_X86_RDX] << 32u);
        if (frame->mode == WIN_REFERENCE_LOCALE) *status = win_locale_resume(process, frame, result, info);
        else if (frame->mode == WIN_REFERENCE_ISTREAM) *status = win_istream_resume(process, frame, result, info);
        else if (frame->mode == WIN_REFERENCE_IOS_CALLBACKS) *status = win_ios_callbacks_resume(process, frame, info);
        else if (frame->mode == WIN_REFERENCE_TIME_PUT) *status = win_locale_time_put_resume(process, frame, result, info);
        else *status = win_stream_resume(process, frame, result, info);
        return 1;
    }
    if (frame->mode == WIN_REFERENCE_CDECL) {
        const uint8_t width = win_word_size(emulator);
        if (emulator->x86.gpr[XXEMUL_X86_RSP] != frame->call_sp + width) return 1;
        const uint64_t result = frame->destination ? frame->destination : emulator->x86.gpr[XXEMUL_X86_RAX];
        *status = win_variant_reference_finish(process, frame, result, XXEMUL_STATUS_OK, info);
        return 1;
    }
    if (emulator->x86.gpr[XXEMUL_X86_RSP] != frame->call_sp + 8u) return 1;
    if (frame->mode == WIN_REFERENCE_RELEASE && frame->retain) {
        uint8_t width = win_word_size(emulator);
        if (!win_variant_reference_stack(process, frame, frame->retain) ||
            !win_write(process, frame->destination, frame->bytes, width == 8u ? 24u : 16u)) {
            *status = win_variant_reference_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
            return 1;
        }
        frame->mode = WIN_REFERENCE_VARIANT;
        emulator->x86 = frame->caller;
        emulator->x87_control = frame->control;
        emulator->x86_mxcsr = frame->mxcsr;
        win_variant_reference_invoke(process, frame, frame->retain, frame->retain_method, info);
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
    uint64_t result = 0u;
    *status = frame->mode == WIN_REFERENCE_RELEASE && frame->source ?
        win_variant_copy(process, frame->destination, frame->source, &result) : XXEMUL_STATUS_OK;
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
        .control = process->emulator->x87_control, .mxcsr = process->emulator->x86_mxcsr,
        .mode = release ? WIN_REFERENCE_RELEASE : WIN_REFERENCE_VARIANT};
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
