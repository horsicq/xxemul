/* Search the guest frames under a stream thunk before catching exceptions
 * from its virtual call. Those frames still have to run their cleanups. */
static xxemul_status win_seh_stream_boundary(xxemul_windows *process, win_seh_frame *frame, uint64_t boundary)
{
    if (frame->kind != WIN_SEH_DISPATCH || frame->code != 0xe06d7363u ||
        frame->parameter_count < 3u || !frame->information[1]) return XXEMUL_STATUS_OK;
    const uint8_t width = win_word_size(process->emulator);
    const win_stream_layout *layout = win_stream_layout_for(width);
    const win_thread_context *thread = &process->threads[process->thread_current];
    for (size_t i = thread->variant_reference_depth; i; --i) {
        const win_variant_reference_frame *callback = &thread->variant_references[i - 1u];
        if (width == 8u ? callback->call_sp + 8u != boundary :
            callback->seh_registration != boundary || callback->call_sp < frame->saved.gpr[XXEMUL_X86_RSP]) continue;
        uint64_t ios = 0u;
        int suffix = 0;
        if (callback->mode == WIN_REFERENCE_ISTREAM) {
            if (callback->bytes[2] == WIN_INPUT_TELL) continue;
            ios = callback->retain_method;
        } else if (callback->mode == WIN_REFERENCE_OSTREAM) {
            const unsigned operation = callback->bytes[2];
            suffix = callback->bytes[3] == WIN_STREAM_OUTPUT_SUFFIX;
            if (operation == WIN_STREAM_TELLP || operation == WIN_STREAM_SEEKP_OFFSET ||
                operation == WIN_STREAM_SEEKP_POSITION ||
                (!suffix && callback->bytes[20] && callback->bytes[3] != 2u)) continue;
            ios = win_le64(callback->bytes + 12u);
        }
        if (!ios) continue;
        if (!suffix) {
            uint64_t state, mask;
            if (!win_load(process, ios + layout->state, 4u, &state) ||
                !win_load(process, ios + layout->exceptions, 4u, &mask) ||
                !win_store(process, ios + layout->state, 4u, state | WIN_IOS_BAD)) return XXEMUL_STATUS_ADDRESS_FAULT;
            frame->stream_rethrow = ((state | WIN_IOS_BAD) & mask) != 0u;
        }
        frame->stream_callback = (uint8_t)i;
        return WIN_SEH_STREAM_BOUNDARY;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_seh_stream_resume(xxemul_windows *process, win_seh_frame *frame)
{
    const unsigned index = frame->stream_callback;
    win_thread_context *thread = &process->threads[process->thread_current];
    if (!index || index > thread->variant_reference_depth) return XXEMUL_STATUS_INVALID_IMAGE;
    win_variant_reference_frame *callback = &thread->variant_references[index - 1u];
    const uint8_t width = win_word_size(process->emulator);
    if (callback->mode == WIN_REFERENCE_OSTREAM && callback->bytes[20] &&
        frame->call_kind != WIN_SEH_CALL_STREAM_UNLOCK) {
        const uint64_t buffer = callback->destination;
        const uint64_t unlock = win_stream_method(process, width, buffer, WIN_STREAMBUF_UNLOCK_SLOT);
        if (!unlock) return XXEMUL_STATUS_ADDRESS_FAULT;
        const xxemul_status status = win_seh_invoke(process, frame, unlock, WIN_SEH_CALL_STREAM_UNLOCK,
                                                   &buffer, width == 8u ? 1u : 0u);
        if (status == XXEMUL_STATUS_OK && width == 4u) process->emulator->x86.gpr[XXEMUL_X86_RCX] = buffer;
        return status;
    }
    uint64_t result = win_le64(callback->bytes + 4u);
    if (callback->mode == WIN_REFERENCE_ISTREAM) {
        const unsigned operation = callback->bytes[2];
        result = callback->destination;
        if (operation == WIN_INPUT_PEEK) result = win_input_eof(callback->bytes[3]);
        else if (operation == WIN_INPUT_GET || operation == WIN_INPUT_PREFIX) result = 0u;
    }
    if (width == 4u && !win_store(process, win_current_teb(process), 4u, callback->seh_registration))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    thread->variant_reference_depth = index;
    win_variant_reference_finish(process, callback, result, XXEMUL_STATUS_OK, NULL);
    if (!frame->stream_rethrow) {
        --process->seh_depth;
        win_seh_abandon(process);
        return XXEMUL_STATUS_OK;
    }
    /* Reuse the dispatcher's stack area below the original exception object.
     * A fresh area below the stream caller could overwrite that object. */
    frame->saved = process->emulator->x86;
    frame->original_registration = frame->registration = callback->seh_registration;
    frame->exception_address = frame->saved.ip;
    frame->kind = WIN_SEH_DISPATCH;
    frame->phase = WIN_SEH_VEH;
    frame->flags &= 1u;
    frame->call_kind = WIN_SEH_CALL_NONE;
    frame->stream_callback = frame->stream_rethrow = 0u;
    frame->target_frame = frame->target_ip = frame->nested_frame = frame->scope_resume_index = 0u;
    frame->searched = 0u;
    frame->walk_pending = frame->lookup_ready = frame->at_target = 0u;
    frame->return_pc = 1u;
    win_seh_restart_walk(frame);
    if (!win_seh_capture(process, frame) || !win_seh_record(process, frame)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win_seh_snapshot_vectored(process, frame, 0);
    return win_seh_next(process, frame);
}

static xxemul_status win_seh_stream_destroy(xxemul_windows *process, win_seh_frame *frame)
{
    if (frame->stream_rethrow) return win_seh_stream_resume(process, frame);
    const uint64_t object = frame->information[1];
    for (size_t i = 0u; i + 1u < process->seh_depth; ++i) {
        const win_seh_frame *other = win_seh_frame_at(process, i);
        if (other->call_kind == WIN_SEH_CALL_CXX_CATCH && other->cxx.active && other->cxx.object == object)
            return win_seh_stream_resume(process, frame);
    }
    const uint8_t width = win_word_size(process->emulator);
    uint64_t destructor;
    if (!win_load(process, frame->information[2] + 4u, 4u, &destructor)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!destructor) return win_seh_stream_resume(process, frame);
    if (width == 8u) destructor += frame->information[3];
    const xxemul_status status = win_seh_invoke(process, frame, destructor, WIN_SEH_CALL_STREAM_DESTROY,
                                               &object, width == 8u ? 1u : 0u);
    if (status == XXEMUL_STATUS_OK && width == 4u) process->emulator->x86.gpr[XXEMUL_X86_RCX] = object;
    return status;
}

static xxemul_status win_seh_stream_unwind(xxemul_windows *process, win_seh_frame *frame)
{
    const win_thread_context *thread = &process->threads[process->thread_current];
    const win_variant_reference_frame *callback = &thread->variant_references[frame->stream_callback - 1u];
    frame->kind = WIN_SEH_UNWIND;
    frame->flags = (frame->flags & 1u) | 2u;
    frame->target_frame = callback->seh_registration;
    frame->target_ip = process->runtime_base + WIN_VARIANT_REF_RETURN_OFFSET;
    frame->registration = frame->original_registration;
    frame->searched = 0u;
    frame->call_kind = WIN_SEH_CALL_NONE;
    win_seh_restart_walk(frame);
    frame->walk_pending = frame->lookup_ready = frame->at_target = 0u;
    if (win_word_size(process->emulator) == 4u && !win_store(process, win_current_teb(process), 4u, frame->registration))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_seh_next(process, frame);
}
