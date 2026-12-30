enum {
    WIN_PUNCT_GROUP, WIN_PUNCT_THOUSANDS, WIN_PUNCT_DECIMAL, WIN_PUNCT_BOOL,
    WIN_PUNCT_DEBUG = 4u, WIN_PUNCT_CUSTOM_BUFFER = 8u, WIN_PUNCT_GROUP_SIZE = 64u
};

static int win_stream_numpunct_facet(xxemul_windows *process, const win_api *api, uint8_t element,
                                     uint64_t ios, uint64_t *facet)
{
    const uint8_t word = api->abi_word_size;
    const win_stream_layout *layout = win_stream_layout_for(word);
    uint64_t locale, impl;
    *facet = 0u;
    if (!win_load(process, ios + layout->locale, word, &locale) ||
        !win_load(process, locale + word, word, &impl)) return 0;
    const uint64_t classic = win_locale_classic(process, api->module);
    if (impl == classic) return 1;
    const uint64_t data = classic - WIN_LOC_CLASSIC_IMP;
    if (!win_locale_lookup_facet(process, data, impl, element == 2u ? WIN_LOC_ID_WNUMPUNCT : WIN_LOC_ID_NUMPUNCT,
                                 facet)) return 0;
    if (*facet == data + (element == 2u ? WIN_LOC_WNUM_PUNCT : WIN_LOC_NUM_PUNCT) ||
        *facet == data + (element == 2u ? WIN_LOC_NAMED_WNUM_PUNCT : WIN_LOC_NAMED_NUM_PUNCT))
        *facet = 0u;
    return 1;
}

static xxemul_status win_stream_punct_string(xxemul_windows *process, const win_variant_reference_frame *frame,
                                            uint8_t element, uint16_t *text, size_t capacity, size_t *length)
{
    const uint8_t word = win_word_size(process->emulator);
    const int debug = (frame->bytes[23] & WIN_PUNCT_DEBUG) != 0u;
    const uint64_t object = frame->call_sp + 64u;
    const uint64_t storage = object + (debug ? word : 0u);
    uint64_t size, reserved, source = storage, proxy = 0u;
    if (!win_load(process, storage + 16u, word, &size) ||
        !win_load(process, storage + 16u + word, word, &reserved) ||
        (debug && !win_load(process, object, word, &proxy))) return XXEMUL_STATUS_ADDRESS_FAULT;
    const int allocated = reserved >= 16u / element;
    if (allocated && !win_load(process, storage, word, &source)) return XXEMUL_STATUS_ADDRESS_FAULT;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (size > reserved) status = XXEMUL_STATUS_ADDRESS_FAULT;
    else if (size > capacity) status = XXEMUL_STATUS_LIMIT_REACHED;
    else {
        *length = (size_t)size;
        for (size_t i = 0u; i < *length; ++i) {
            uint64_t character;
            if (!win_load(process, source + i * element, element, &character)) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
                break;
            }
            text[i] = (uint16_t)character;
        }
    }
    if (allocated) win_locale_free(process, source);
    win_locale_free(process, proxy);
    return status;
}

static xxemul_status win_stream_punct_invoke(xxemul_windows *process, win_variant_reference_frame *frame,
                                            unsigned phase, unsigned slot, int string, xxemul_step_info *info)
{
    const uint64_t output = frame->call_sp + 64u;
    frame->bytes[22] = (uint8_t)phase;
    return win_stream_callback_member(process, frame, frame->retain, slot, string ? &output : NULL,
                                      string ? 1u : 0u, info);
}

static xxemul_status win_stream_punct_write(xxemul_windows *process, win_variant_reference_frame *frame,
                                            const win_stream_field *field, const uint16_t *text, size_t length,
                                            uint64_t flags, xxemul_step_info *info)
{
    const uint8_t element = frame->bytes[21];
    const uint8_t word = win_word_size(process->emulator);
    const uint64_t stream = win_le64(frame->bytes + 4u), ios = win_le64(frame->bytes + 12u);
    const int fd = frame->bytes[23] & 3u;
    uint8_t bytes[4096];
    if (length > sizeof(bytes) / element || field->padding > sizeof(bytes) / element - length)
        return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_LIMIT_REACHED, info);
    const size_t padding = (size_t)field->padding;
    const size_t total = length + padding;
    const size_t pad_at = field->adjust == WIN_IOS_LEFT ? length : field->prefix;
    for (size_t i = 0u; i < total; ++i) {
        const uint16_t value = i >= pad_at && i < pad_at + padding ? field->fill :
            text[i < pad_at ? i : i - padding];
        if (element == 2u) win_put16(bytes + 2u * i, value);
        else bytes[i] = (uint8_t)value;
    }
    frame->source = frame->call_sp + 64u;
    if (!win_write(process, frame->source, bytes, total * element))
        return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
    if (fd) {
        uint64_t written;
        xxemul_status status = win_stream_emit_guest(process, fd, element, frame->source, total, &written);
        if (status == XXEMUL_STATUS_OK && (written != total ||
            ((flags & WIN_IOS_UNITBUF) && win_stream_flush_channel(process, fd) != 0)))
            status = win_stream_state_set(process, win_stream_layout_for(word), ios, WIN_IOS_BAD);
        return win_stream_finish_frame(process, frame, stream, status, info);
    }
    frame->bytes[2] = WIN_STREAM_BUFFER_XSPUTN;
    frame->retain = total;
    frame->retain_method = 0u;
    if (frame->bytes[23] & WIN_PUNCT_CUSTOM_BUFFER) {
        frame->bytes[20] = 1u;
        frame->bytes[3] = 1u;
        return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_LOCK_SLOT, NULL, 0u, info);
    }
    return win_stream_buffer_transfer(process, frame, info);
}

static size_t win_stream_localize_digits(const win_stream_field *field, unsigned operation, uint64_t flags,
                                        const uint8_t *groups, uint16_t separator, uint16_t point, uint16_t *localized)
{
    const int fp = operation == WIN_STREAM_INSERT_FLOAT || operation == WIN_STREAM_INSERT_DOUBLE;
    const int hex = fp ? (flags & WIN_IOS_FLOATFIELD) == WIN_IOS_FLOATFIELD : (flags & WIN_IOS_BASEFIELD) == WIN_IOS_HEX;
    const size_t sign = field->length && (field->text[0] == '-' || field->text[0] == '+') ? 1u : 0u;
    size_t first = sign;
    if (hex && field->length >= sign + 2u && field->text[sign] == '0' &&
        (field->text[sign + 1u] == 'x' || field->text[sign + 1u] == 'X')) first += 2u;
    if (!fp && (flags & (WIN_IOS_BASEFIELD | WIN_IOS_SHOWBASE)) == (WIN_IOS_OCT | WIN_IOS_SHOWBASE) &&
        field->length > 1u && field->text[0] == '0') first = 1u;
    size_t stop = field->length;
    if (fp) {
        size_t scan = first;
        while (scan < field->length) {
            const char ch = field->text[scan];
            if ((ch < '0' || ch > '9') && !(hex && ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))))
                break;
            ++scan;
        }
        stop = scan;
    }
    uint8_t split[sizeof(field->text)] = {0};
    for (size_t group = 0u; groups[group] && groups[group] < 127u && groups[group] < stop - first;) {
        stop -= groups[group];
        split[stop] = 1u;
        if (group + 1u < WIN_PUNCT_GROUP_SIZE && groups[group + 1u]) ++group;
    }
    size_t count = 0u;
    for (size_t i = 0u; i < field->length; ++i) {
        if (split[i]) localized[count++] = separator;
        localized[count++] = fp && field->text[i] == '.' ? point : (uint8_t)field->text[i];
    }
    return count;
}

static xxemul_status win_stream_punct_resume(xxemul_windows *process, win_variant_reference_frame *frame,
                                            uint64_t result, xxemul_step_info *info)
{
    const unsigned operation = frame->bytes[2];
    const unsigned phase = frame->bytes[22];
    const uint8_t word = win_word_size(process->emulator), element = frame->bytes[21];
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t ios = win_le64(frame->bytes + 12u), group_storage = frame->call_sp + 112u;
    const int fp = operation == WIN_STREAM_INSERT_FLOAT || operation == WIN_STREAM_INSERT_DOUBLE;
    uint8_t groups[WIN_PUNCT_GROUP_SIZE] = {0};
    uint16_t localized[4096];
    size_t length = 0u;
    xxemul_status status;
    if (phase == WIN_PUNCT_GROUP) {
        status = win_stream_punct_string(process, frame, 1u, localized, sizeof(groups), &length);
        if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
        for (size_t i = 0u; i < length; ++i) groups[i] = (uint8_t)localized[i];
        if (!win_write(process, group_storage, groups, sizeof(groups))) goto fault;
        if (groups[0] && groups[0] < 127u)
            return win_stream_punct_invoke(process, frame, WIN_PUNCT_THOUSANDS, 4u, 0, info);
        if (fp) return win_stream_punct_invoke(process, frame, WIN_PUNCT_DECIMAL, 3u, 0, info);
    } else if (phase == WIN_PUNCT_THOUSANDS) {
        frame->retain_method = result & (element == 2u ? UINT16_MAX : UINT8_MAX);
        if (fp) return win_stream_punct_invoke(process, frame, WIN_PUNCT_DECIMAL, 3u, 0, info);
    } else if (phase == WIN_PUNCT_BOOL) {
        status = win_stream_punct_string(process, frame, element, localized,
                                        sizeof(localized) / sizeof(*localized), &length);
        if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
    }
    uint64_t width, flags;
    if (!win_load(process, ios + layout->width, 8u, &width) ||
        !win_load(process, ios + layout->flags, 4u, &flags)) goto fault;
    const uint64_t arg[] = {word == 4u ? (uint32_t)frame->source : frame->source, frame->source >> 32u};
    win_stream_field field;
    status = win_stream_format(process, layout, word, element, ios, operation, arg, flags, &frame->caller, &field);
    if (status != XXEMUL_STATUS_OK) return win_stream_finish_frame(process, frame, 0u, status, info);
    if (phase != WIN_PUNCT_BOOL) {
        if (!win_read(process, group_storage, groups, sizeof(groups))) goto fault;
        const uint16_t point = fp ? (uint16_t)(result & (element == 2u ? UINT16_MAX : UINT8_MAX)) : '.';
        length = win_stream_localize_digits(&field, operation, flags, groups, (uint16_t)frame->retain_method,
                                            point, localized);
    }
    field.padding = (int64_t)width > (int64_t)length ? width - length : 0u;
    return win_stream_punct_write(process, frame, &field, localized, length, flags, info);

fault:
    return win_stream_finish_frame(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static int win_stream_punct_start(xxemul_windows *process, const win_api *api, unsigned operation,
                                   uint8_t element, uint64_t stream, uint64_t ios, uint64_t buffer,
                                   int fd, uint64_t flags, const uint64_t *arg, xxemul_step_info *info,
                                   xxemul_status *status)
{
    if (operation == WIN_STREAM_INSERT_POINTER) return 0;
    uint64_t facet;
    if (!win_stream_numpunct_facet(process, api, element, ios, &facet)) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    if (!facet) return 0;
    const uint8_t word = api->abi_word_size;
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_OSTREAM,
                                                                api->argument_count, 4096u, status);
    if (!frame) return 1;
    frame->bytes[2] = (uint8_t)operation;
    frame->bytes[21] = element;
    frame->bytes[23] = (uint8_t)((unsigned)fd | (win_equal(api->module, "msvcp140d.dll") ? WIN_PUNCT_DEBUG : 0u));
    if (!fd && win_stream_buffer_kind(process, word, element, buffer) != WIN_STREAM_STRINGBUF)
        frame->bytes[23] |= WIN_PUNCT_CUSTOM_BUFFER;
    win_put64(frame->bytes + 4u, stream);
    win_put64(frame->bytes + 12u, ios);
    frame->destination = buffer;
    frame->retain = facet;
    frame->source = word == 4u && api->argument_count == 2u ? win_stream_argument64(word, arg) : arg[0];
    if (operation == WIN_STREAM_INSERT_BOOL && (flags & WIN_IOS_BOOLALPHA))
        *status = win_stream_punct_invoke(process, frame, WIN_PUNCT_BOOL, (uint8_t)arg[0] ? 7u : 6u, 1, info);
    else *status = win_stream_punct_invoke(process, frame, WIN_PUNCT_GROUP, 5u, 1, info);
    return 1;
}
