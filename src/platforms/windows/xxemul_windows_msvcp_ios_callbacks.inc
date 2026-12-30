static xxemul_status win_ios_array_entry(xxemul_windows *process, uint8_t word, uint64_t field,
                                          uint64_t index, uint64_t *entry)
{
    uint64_t head;
    if (!win_load(process, field, word, &head)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (uint64_t current = head; current;) {
        uint64_t candidate;
        if (!win_load(process, current + word, 4u, &candidate)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if ((uint32_t)index == candidate) {
            *entry = current;
            return XXEMUL_STATUS_OK;
        }
        if (!win_load(process, current, word, &current)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    const uint64_t node = win_heap_alloc(process, 2u * word + 8u);
    if (!node) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!win_store(process, node, word, head) || !win_store(process, node + word, 4u, index) ||
        !win_store(process, node + word + 4u, 4u, 0u) || !win_store(process, node + word + 8u, word, 0u) ||
        !win_store(process, field, word, node)) {
        win_locale_free(process, node);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *entry = node;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_ios_add_callback(xxemul_windows *process, uint8_t word, uint64_t field,
                                           uint64_t function, uint64_t index)
{
    uint64_t head;
    if (!win_load(process, field, word, &head)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint64_t node = win_heap_alloc(process, 3u * word);
    if (!node) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!win_store(process, node, word, head) || !win_store(process, node + word, 4u, index) ||
        !win_store(process, node + 2u * word, word, function) || !win_store(process, field, word, node)) {
        win_locale_free(process, node);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_ios_clear_arrays(xxemul_windows *process, uint8_t word, uint64_t loc_field)
{
    for (unsigned list = 1u; list <= 2u; ++list) {
        const uint64_t field = loc_field - list * word;
        uint64_t head;
        if (!win_load(process, field, word, &head) || !win_store(process, field, word, 0u))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        while (head) {
            uint64_t next;
            if (!win_load(process, head, word, &next)) return XXEMUL_STATUS_ADDRESS_FAULT;
            win_locale_free(process, head);
            head = next;
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_ios_copy_arrays(xxemul_windows *process, uint8_t word, uint64_t dest, uint64_t source)
{
    uint64_t cursor;
    if (!win_load(process, source - 2u * word, word, &cursor)) return XXEMUL_STATUS_ADDRESS_FAULT;
    while (cursor) {
        uint64_t index, number, pointer;
        if (!win_load(process, cursor + word, 4u, &index) || !win_load(process, cursor + word + 4u, 4u, &number) ||
            !win_load(process, cursor + word + 8u, word, &pointer) || !win_load(process, cursor, word, &cursor))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        if (number || pointer) {
            uint64_t node;
            const xxemul_status status = win_ios_array_entry(process, word, dest - 2u * word, index, &node);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!win_store(process, node + word + 4u, 4u, number) ||
                !win_store(process, node + word + 8u, word, pointer)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    if (!win_load(process, source - word, word, &cursor)) return XXEMUL_STATUS_ADDRESS_FAULT;
    while (cursor) {
        uint64_t index, function;
        if (!win_load(process, cursor + word, 4u, &index) || !win_load(process, cursor + 2u * word, word, &function) ||
            !win_load(process, cursor, word, &cursor)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const xxemul_status status = win_ios_add_callback(process, word, dest - word, function, index);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_ios_dtor_finish(xxemul_windows *process, win_variant_reference_frame *frame,
                                         uint64_t field, xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    uint64_t locale, impl, refs;
    if (!win_load(process, field, word, &locale) || !win_store(process, field, word, 0u))
        return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
    if (!locale || !win_find_allocation(process, locale))
        return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_OK, info);
    if (!win_load(process, locale + word, word, &impl) || !win_locale_ref(process, impl, -1, &refs))
        return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
    win_locale_free(process, locale);
    if (!refs) return win_locale_destroy_imp(process, frame, impl, 0u, info);
    return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_OK, info);
}

static xxemul_status win_ios_callbacks_resume(xxemul_windows *process, win_variant_reference_frame *frame,
                                              xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t object = frame->destination, source = frame->source;
    const uint64_t locale_field = object + layout->locale;
    const uint64_t source_field = source + layout->locale;
    for (;;) {
        if (frame->retain) {
            uint64_t next, index, function;
            if (!win_load(process, frame->retain, word, &next) ||
                !win_load(process, frame->retain + word, 4u, &index) ||
                !win_load(process, frame->retain + 2u * word, word, &function)) goto fault;
            frame->retain = next;
            const uint64_t event = frame->bytes[3];
            const uint64_t arguments[] = {event, object, index};
            const xxemul_status status = win_guest_member_invoke(process, frame, function, event,
                word == 4u ? arguments : arguments + 1u, word == 4u ? 3u : 2u, info);
            if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
            if (word == 4u) frame->bytes[0] = 0u;
            return status;
        }
        if (!source) {
            const xxemul_status status = win_ios_clear_arrays(process, word, locale_field);
            if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
            return win_ios_dtor_finish(process, frame, locale_field, info);
        }
        if (!frame->bytes[3]) {
            uint64_t locale, impl, flags, width, precision;
            xxemul_status status = win_ios_clear_arrays(process, word, locale_field);
            if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
            if (!win_load(process, source_field, word, &locale) ||
                !win_load(process, locale + word, word, &impl) ||
                !win_load(process, source + layout->flags, 4u, &flags) ||
                !win_load(process, source + layout->width, 8u, &width) ||
                !win_load(process, source + layout->precision, 8u, &precision) ||
                !win_store(process, object + layout->flags, 4u, flags) ||
                !win_store(process, object + layout->width, 8u, width) ||
                !win_store(process, object + layout->precision, 8u, precision)) goto fault;
            status = win_stream_set_locale(process, word, locale_field, impl, &frame->retain_method);
            if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
            status = win_ios_copy_arrays(process, word, locale_field, source_field);
            if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
            if (!win_load(process, locale_field - word, word, &frame->retain)) goto fault;
            frame->bytes[3] = 2u;
            continue;
        }
        uint64_t exceptions, state;
        if (!win_load(process, source + layout->exceptions, 4u, &exceptions) ||
            !win_load(process, object + layout->state, 4u, &state) ||
            !win_store(process, object + layout->exceptions, 4u, exceptions)) goto fault;
        if (exceptions & state)
            return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
        if (frame->retain_method) return win_locale_destroy_imp(process, frame, frame->retain_method, object, info);
        return win_stream_finish_frame(process, frame, object, XXEMUL_STATUS_OK, info);
    }

fault:
    return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static int win_ios_callbacks_api(xxemul_windows *process, const win_api *api, unsigned operation,
                                 const uint64_t *arguments, xxemul_step_info *info, xxemul_status *status)
{
    const uint8_t word = api->abi_word_size;
    const uint8_t element = operation & WIN_STREAM_WIDE ? 2u : 1u;
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t *arg = word == 4u ? arguments : arguments + 1u;
    uint64_t object = word == 4u ? (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX] : arguments[0];
    uint64_t source = 0u, head = 0u;
    operation &= ~(unsigned)WIN_STREAM_WIDE;
    switch (operation) {
        case WIN_STREAM_COMPLETE_DTOR:
            if (!win_stream_ios_base(process, word, object, &object)) goto fault;
            break;
        case WIN_STREAM_BASE_DTOR: object = arguments[0]; break;
        case WIN_STREAM_BASE_COPYFMT: case WIN_STREAM_COPYFMT: source = arg[0]; break;
        case WIN_STREAM_XALLOC: case WIN_STREAM_IWORD: case WIN_STREAM_PWORD:
        case WIN_STREAM_REGISTER_CALLBACK: case WIN_STREAM_IOS_DTOR: break;
        default: return 0;
    }
    const uint64_t locale_field = object + layout->locale;
    if (operation == WIN_STREAM_IOS_DTOR || operation == WIN_STREAM_COMPLETE_DTOR) {
        uint64_t array;
        if (!win_load(process, locale_field - word, word, &head) ||
            !win_load(process, locale_field - 2u * word, word, &array)) goto fault;
        if (!head && !array) return 0;
    }
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_IOS_CALLBACKS,
        word == 4u && !api->caller_cleans ? api->argument_count : 0u, 0u, status);
    if (!frame) return 1;
    uint64_t returned = 0u;
    if (operation == WIN_STREAM_XALLOC) {
        const uint64_t index = win_stream_module_data(process, api->module) + WIN_STREAM_XALLOC_INDEX;
        if (!win_load(process, index, 4u, &returned) || !win_store(process, index, 4u, returned + 1u)) goto fault;
    } else if (operation == WIN_STREAM_IWORD || operation == WIN_STREAM_PWORD) {
        *status = win_ios_array_entry(process, word, locale_field - 2u * word, arg[0], &returned);
        if (*status == XXEMUL_STATUS_OK) returned += word + (operation == WIN_STREAM_IWORD ? 4u : 8u);
    } else if (operation == WIN_STREAM_REGISTER_CALLBACK) {
        *status = win_ios_add_callback(process, word, locale_field - word, arg[0], arg[1]);
    } else if (source && source == object) {
        returned = object;
    } else {
        if (operation == WIN_STREAM_COPYFMT) {
            uint64_t tie, fill;
            if (!win_load(process, source + layout->tie, word, &tie) ||
                !win_load(process, source + layout->fill, element, &fill) ||
                !win_store(process, object + layout->tie, word, tie) ||
                !win_store(process, object + layout->fill, element, fill)) goto fault;
        }
        if (!win_load(process, locale_field - word, word, &frame->retain)) goto fault;
        frame->destination = object;
        frame->source = source;
        *status = win_ios_callbacks_resume(process, frame, info);
        return 1;
    }
    *status = win_stream_finish_frame(process, frame, returned, *status, info);
    return 1;

fault:
    *status = XXEMUL_STATUS_ADDRESS_FAULT;
    return 1;
}
