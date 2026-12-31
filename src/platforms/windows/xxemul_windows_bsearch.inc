_Static_assert(WIN_EDIT_CLASS_NAME_OFFSET + 24u <= WIN_BSEARCH_RETURN_OFFSET &&
                   WIN_BSEARCH_RETURN_OFFSET % WIN_THUNK_STRIDE == 0u &&
                   WIN_BSEARCH_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_MODULE_OFFSET,
               "The bsearch return trap must fit in the reserved runtime region");

static void win_bsearch_return(xxemul *emulator, uint64_t return_ip, uint64_t match)
{
    emulator->x86.ip = return_ip;
    emulator->x86.gpr[XXEMUL_X86_RSP] += win_word_size(emulator);
    emulator->x86.gpr[XXEMUL_X86_RAX] = match;
}

static void win_bsearch_step_info(const xxemul *emulator, uint64_t ip, xxemul_step_info *info)
{
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = ip;
        info->next_address = emulator->x86.ip;
        info->size = 1u;
    }
}

static uint64_t win_bsearch_element(win_bsearch_frame *frame)
{
    frame->middle = frame->linear ? frame->first : frame->first + (frame->last - frame->first) / 2u;
    return frame->base + frame->middle * frame->width;
}

static int win_bsearch_advance(win_bsearch_frame *frame, int32_t comparison)
{
    if (frame->linear) {
        if (comparison != 0) ++frame->first;
    } else {
        if (comparison < 0) frame->last = frame->middle;
        else if (comparison > 0) frame->first = frame->middle + 1u;
    }
    return comparison && frame->first < frame->last;
}

static xxemul_status win_bsearch_compare(xxemul_windows *process, win_bsearch_frame *frame)
{
    return win_crt_call_compare(process, frame->callback_sp, WIN_BSEARCH_RETURN_OFFSET, frame->comparator, frame->key,
                                win_bsearch_element(frame), 0, 0u);
}

static int win_bsearch_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    if (ip != process->runtime_base + WIN_BSEARCH_RETURN_OFFSET) {
        /* Discard pending searches when guest exception handling unwinds their calls. */
        while (thread->bsearch_depth && sp >= thread->bsearch_frames[thread->bsearch_depth - 1u].caller_sp) --thread->bsearch_depth;
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!thread->bsearch_depth) return 1;
    win_bsearch_frame *frame = &thread->bsearch_frames[thread->bsearch_depth - 1u];
    if (sp != frame->callback_sp + win_word_size(emulator)) return 1;

    const int32_t comparison = (int32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
    if (!win_bsearch_advance(frame, comparison)) {
        const uint64_t match = comparison ? 0u : frame->base + frame->middle * frame->width;
        emulator->x86.gpr[XXEMUL_X86_RSP] = frame->caller_sp;
        win_bsearch_return(emulator, frame->return_ip, match);
        --thread->bsearch_depth;
        *status = XXEMUL_STATUS_OK;
    } else {
        *status = win_bsearch_compare(process, frame);
        if (*status != XXEMUL_STATUS_OK) --thread->bsearch_depth;
    }
    win_bsearch_step_info(emulator, ip, info);
    return 1;
}

static int win_bsearch_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                           xxemul_step_info *info, xxemul_status *status)
{
    const int linear = strcmp(api->name, "_lfind") == 0;
    if (!linear && strcmp(api->name, "bsearch") != 0) return 0;
    xxemul *emulator = process->emulator;
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t ip = emulator->x86.ip;
    uint64_t count = args[2], width = linear ? (uint32_t)args[3] : args[3];
    if (linear) {
        if (!args[2]) count = 0u;
        else if (!win_load(process, args[2], 4u, &count)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
    }
    const int invalid = !args[0] || (linear && !args[2]) || !width || !args[4] ||
                        (count && (!args[1] || count > UINT64_MAX / width || !win_memory_span(process, args[1], count * width)));
    if (invalid || !count || thread->bsearch_depth == WIN_MAX_BSEARCH_DEPTH) {
        if (invalid) *status = win_crt_errno(process, 22u); /* EINVAL */
        else if (count) *status = win_crt_errno(process, 12u); /* ENOMEM */
        else *status = XXEMUL_STATUS_OK;
        if (*status != XXEMUL_STATUS_OK) return 1;
        win_bsearch_return(emulator, return_ip, 0u);
        win_bsearch_step_info(emulator, ip, info);
        return 1;
    }

    const uint64_t caller_sp = emulator->x86.gpr[XXEMUL_X86_RSP];
    win_bsearch_frame *frame = &thread->bsearch_frames[thread->bsearch_depth];
    *frame = (win_bsearch_frame){.key = args[0], .base = args[1], .last = count, .width = width, .comparator = args[4],
        .caller_sp = caller_sp, .callback_sp = win_crt_compare_stack(emulator, caller_sp), .return_ip = return_ip,
        .linear = (uint8_t)linear};
    *status = win_bsearch_compare(process, frame);
    if (*status == XXEMUL_STATUS_OK) ++thread->bsearch_depth;
    win_bsearch_step_info(emulator, ip, info);
    return 1;
}
