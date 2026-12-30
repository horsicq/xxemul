/* Locimp owns its copied vector. Its facet references belong to the guest
 * objects, whose reference methods and deleting destructors may be virtual
 * overrides in the executable. */
enum { WIN_FACET_NEXT, WIN_FACET_RETAINED, WIN_FACET_RELEASED, WIN_FACET_DESTROYED };

static xxemul_status win_locale_ref_finish(xxemul_windows *process, win_variant_reference_frame *frame,
                                          uint64_t result, xxemul_status status, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    if (frame == &thread->variant_references[thread->variant_reference_depth]) ++thread->variant_reference_depth;
    return win_variant_reference_finish(process, frame, result, status, info);
}

static xxemul_status win_locale_ref_invoke(xxemul_windows *process, win_variant_reference_frame *frame,
                                          uint64_t facet, unsigned slot, unsigned phase, xxemul_step_info *info)
{
    const uint64_t deleting = 1u;
    uint64_t method;
    xxemul_status status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (win_variant_reference_method(process, facet, slot, &method)) {
        frame->bytes[3] = (uint8_t)phase;
        status = win_guest_member_invoke(process, frame, method, facet, &deleting, slot == 0u ? 1u : 0u, info);
    }
    if (status != XXEMUL_STATUS_OK) return win_locale_ref_finish(process, frame, 0u, status, info);
    return status;
}

static xxemul_status win_locale_resume(xxemul_windows *process, win_variant_reference_frame *frame,
                                      uint64_t result, xxemul_step_info *info)
{
    const unsigned operation = frame->bytes[2], phase = frame->bytes[3];
    const uint8_t width = win_word_size(process->emulator);
    const uint64_t scratch = frame->call_sp + 64u;
    uint64_t facet;
    if (width == 4u) result = (uint32_t)result;
    if (phase == WIN_FACET_RELEASED && result)
        return win_locale_ref_invoke(process, frame, result, 0u, WIN_FACET_DESTROYED, info);
    if (operation == WIN_LOC_ADD) {
        if (phase == WIN_FACET_RETAINED) {
            uint64_t old;
            if (!win_load(process, scratch, width, &facet) || !win_load(process, frame->retain, width, &old) ||
                !win_store(process, frame->retain, width, facet)) goto fault;
            if (old) return win_locale_ref_invoke(process, frame, old, 2u, WIN_FACET_RELEASED, info);
        }
        return win_locale_ref_finish(process, frame, 0u, XXEMUL_STATUS_OK, info);
    }
    while (frame->retain < frame->retain_method) {
        if (!win_load(process, frame->source + frame->retain++ * width, width, &facet)) goto fault;
        if (!facet) continue;
        const int copying = operation == WIN_LOC_COPY;
        return win_locale_ref_invoke(process, frame, facet, copying ? 1u : 2u,
                                     copying ? WIN_FACET_RETAINED : WIN_FACET_RELEASED, info);
    }
    if (operation != WIN_LOC_COPY) {
        if (!win_load(process, frame->destination + win_locale_name_offset(width), width, &facet)) goto fault;
        win_locale_free(process, facet);
        win_locale_free(process, frame->source);
        if (frame->bytes[4]) win_locale_free(process, frame->destination);
    }
    const uint64_t returned = frame->bytes[5] ? win_le64(frame->bytes + 8u) : frame->destination;
    return win_locale_ref_finish(process, frame, returned, XXEMUL_STATUS_OK, info);

fault:
    return win_locale_ref_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static xxemul_status win_locale_destroy_imp(xxemul_windows *process, win_variant_reference_frame *frame,
                                           uint64_t object, uint64_t returned, xxemul_step_info *info)
{
    const uint8_t width = win_word_size(process->emulator);
    uint64_t vector, count;
    if (!win_load(process, object + 2u * width, width, &vector) ||
        !win_load(process, object + 3u * width, width, &count))
        return win_locale_ref_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
    if (count > 4096u)
        return win_locale_ref_finish(process, frame, 0u, XXEMUL_STATUS_LIMIT_REACHED, info);
    frame->mode = WIN_REFERENCE_LOCALE;
    frame->bytes[2] = WIN_LOC_IMP_DELETE;
    frame->bytes[3] = WIN_FACET_NEXT;
    frame->bytes[4] = 1u;
    frame->bytes[5] = 1u;
    win_put64(frame->bytes + 8u, returned);
    frame->destination = object;
    frame->source = vector;
    frame->retain = 0u;
    frame->retain_method = win_find_allocation(process, vector) ? count : 0u;
    return win_locale_resume(process, frame, 0u, info);
}

static uint64_t win_locale_clone_vector(xxemul_windows *process, uint64_t vector, uint64_t old_count,
                                       uint64_t count, uint8_t width)
{
    if (!count) return 0u;
    const uint64_t allocation = win_heap_alloc(process, count * width);
    if (!allocation) return 0u;
    if (old_count && win_crt_copy(process, allocation, vector, old_count * width) != XXEMUL_STATUS_OK) {
        win_locale_free(process, allocation);
        return 0u;
    }
    for (uint64_t i = old_count; i < count; ++i) {
        if (!win_store(process, allocation + i * width, width, 0u)) {
            win_locale_free(process, allocation);
            return 0u;
        }
    }
    return allocation;
}

static xxemul_status win_locale_manage(xxemul_windows *process, const win_api *api, const win_msvcp_export *spec,
                                      const uint64_t *arguments, xxemul_step_info *info)
{
    const uint8_t width = win_word_size(process->emulator);
    const unsigned operation = spec->operation;
    const uint64_t object = spec->member && width == 4u ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : arguments[0];
    const uint64_t data = win_locale_classic(process, api->module) - WIN_LOC_CLASSIC_IMP;
    const unsigned name_offset = win_locale_name_offset(width);
    uint64_t vector, count, new_vector = 0u, new_object = 0u, new_name = 0u;
    xxemul_status status;
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_LOCALE,
        width == 4u && !api->caller_cleans ? api->argument_count : 0u, width, &status);
    if (!frame) return status;
    frame->bytes[2] = (uint8_t)operation;
    const uint64_t scratch = frame->call_sp + 64u;
    if (!win_load(process, object + 2u * width, width, &vector) ||
        !win_load(process, object + 3u * width, width, &count)) goto fault;
    if (count > 4096u) return win_locale_ref_finish(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
    frame->destination = object;
    frame->source = vector;
    frame->retain_method = count;
    switch (operation) {
        case WIN_LOC_COPY: {
            uint64_t name, category, transparent, length;
            if (!win_load(process, object + name_offset, width, &name) ||
                !win_load(process, object + 4u * width, 4u, &category) ||
                !win_load(process, object + 4u * width + 4u, 1u, &transparent)) goto fault;
            if (!name) name = object + name_offset + width;
            status = win_crt_string_length(process, name, 1u, &length);
            if (status != XXEMUL_STATUS_OK) goto failed;
            new_name = win_heap_alloc(process, length + 1u);
            new_object = win_heap_alloc(process, name_offset + 2u * width);
            new_vector = win_locale_clone_vector(process, vector, count, count, width);
            if (!new_name || !new_object || (!new_vector && count)) goto exhausted;
            status = win_crt_copy(process, new_name, name, length + 1u);
            if (status != XXEMUL_STATUS_OK) goto failed;
            if (!win_locale_imp(process, data, new_object, new_vector, count, (unsigned)category, transparent != 0u) ||
                !win_store(process, new_object + name_offset, width, new_name)) goto fault;
            frame->destination = new_object;
            frame->source = new_vector;
            break;
        }
        case WIN_LOC_ADD: {
            const unsigned first = spec->member && width == 4u ? 0u : 1u;
            const uint64_t facet = arguments[first], id = arguments[first + 1u];
            if (!facet || id >= 4096u || (vector && !win_find_allocation(process, vector)))
                return win_locale_ref_finish(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
            if (id >= count) {
                new_vector = win_locale_clone_vector(process, vector, count, id + 1u, width);
                if (!new_vector) goto exhausted;
                if (!win_store(process, object + 2u * width, width, new_vector) ||
                    !win_store(process, object + 3u * width, width, id + 1u)) goto fault;
                win_locale_free(process, vector);
                vector = new_vector;
                new_vector = 0u;
            }
            frame->retain = vector + id * width;
            if (!win_store(process, scratch, width, facet)) goto fault;
            return win_locale_ref_invoke(process, frame, facet, 1u, WIN_FACET_RETAINED, info);
        }
        default:
            if (!win_find_allocation(process, vector)) frame->retain_method = 0u;
            frame->bytes[4] = operation == WIN_LOC_IMP_DELETE && (arguments[width == 8u ? 1u : 0u] & 1u);
            break;
    }
    return win_locale_resume(process, frame, 0u, info);

exhausted:
    status = XXEMUL_STATUS_OUT_OF_MEMORY;
    goto failed;
fault:
    status = XXEMUL_STATUS_ADDRESS_FAULT;
failed:
    win_locale_free(process, new_object);
    win_locale_free(process, new_name);
    win_locale_free(process, new_vector);
    return win_locale_ref_finish(process, frame, 0u, status, info);
}
