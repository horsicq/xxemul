static xxemul_status win_locale_time_put_finish(xxemul_windows *process, win_variant_reference_frame *frame,
                                               int failed, xxemul_status status, xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint64_t object = win_le64(frame->bytes + 4u);
    if (status == XXEMUL_STATUS_OK &&
        (!win_store(process, object, 1u, (unsigned)failed) ||
         !win_store(process, object + word, word, frame->destination)))
        status = XXEMUL_STATUS_ADDRESS_FAULT;
    return win_stream_finish_frame(process, frame, object, status, info);
}

static xxemul_status win_locale_time_put_more(xxemul_windows *process, win_variant_reference_frame *frame,
                                             xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator), unit = frame->bytes[2];
    while (frame->retain_method < frame->retain) {
        uint64_t pointer_cell, count_cell, pointer, count;
        if (!win_stream_area(process, word, frame->destination, 1, &pointer_cell, &count_cell, &pointer, &count))
            goto fault;
        const uint64_t next = frame->source + frame->retain_method * unit;
        if (!pointer || (int32_t)count <= 0) {
            uint64_t character;
            if (!win_load(process, next, unit, &character)) goto fault;
            return win_stream_callback_member(process, frame, frame->destination, WIN_STREAMBUF_OVERFLOW_SLOT,
                                              &character, 1u, info);
        }
        const uint64_t remaining = frame->retain - frame->retain_method;
        const size_t chunk = (size_t)(count < remaining ? count : remaining);
        if (!win_guest_move(process, pointer, next, chunk * unit) ||
            !win_stream_step_area_units(process, word, unit, pointer_cell, count_cell, pointer, count, (int64_t)chunk))
            goto fault;
        frame->retain_method += chunk;
    }
    return win_locale_time_put_finish(process, frame, frame->bytes[3], XXEMUL_STATUS_OK, info);

fault:
    return win_locale_time_put_finish(process, frame, 1, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static xxemul_status win_locale_time_put_resume(xxemul_windows *process, win_variant_reference_frame *frame,
                                                uint64_t result, xxemul_step_info *info)
{
    const uint64_t eof = frame->bytes[2] == 2u ? UINT16_MAX : UINT32_MAX;
    if ((result & eof) == eof)
        return win_locale_time_put_finish(process, frame, 1, XXEMUL_STATUS_OK, info);
    ++frame->retain_method;
    return win_locale_time_put_more(process, frame, info);
}

static xxemul_status win_locale_time_put_start(xxemul_windows *process, const win_api *api, uint8_t unit,
                                               const uint64_t *arg, xxemul_step_info *info)
{
    const uint8_t word = api->abi_word_size;
    const uint64_t object = arg[word == 4u ? 0u : 1u];
    uint64_t failed = arg[1] & UINT8_MAX, buffer = arg[2];
    if (word == 8u && (!win_load(process, arg[2], 1u, &failed) ||
                       !win_load(process, arg[2] + word, word, &buffer))) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint64_t first = arg[6], last = arg[7];
    wchar_t format[256], formatted[2048];
    if (last < first || (last - first) % unit || (last - first) / unit >= sizeof(format) / sizeof(*format))
        return XXEMUL_STATUS_LIMIT_REACHED;
    const size_t length = (size_t)((last - first) / unit);
    for (size_t i = 0u; i < length; ++i) {
        uint64_t character;
        if (!win_load(process, first + i * unit, unit, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
        format[i] = (wchar_t)character;
    }
    format[length] = L'\0';
    struct tm calendar;
    if (!win_crt_time_read_tm(process, arg[5], &calendar)) return XXEMUL_STATUS_ADDRESS_FAULT;
    const int valid = win_crt_time_valid_format(format, &calendar);
    const size_t count = valid ? wcsftime(formatted, sizeof(formatted) / sizeof(*formatted), format, &calendar) : 0u;
    xxemul_status status;
    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_TIME_PUT,
                                                                api->argument_count, count * unit, &status);
    if (!frame) return status;
    frame->bytes[2] = unit;
    frame->bytes[3] = (uint8_t)(failed != 0u);
    win_put64(frame->bytes + 4u, object);
    frame->destination = buffer;
    frame->source = frame->call_sp + 64u;
    frame->retain = count;
    if (!valid)
        return win_locale_time_put_finish(process, frame, 1, XXEMUL_STATUS_OK, info);
    if (!buffer)
        return win_locale_time_put_finish(process, frame, failed || count, XXEMUL_STATUS_OK, info);
    for (size_t i = 0u; i < count; ++i) {
        if (!win_store(process, frame->source + i * unit, unit, (uint16_t)formatted[i]))
            return win_locale_time_put_finish(process, frame, 1, XXEMUL_STATUS_ADDRESS_FAULT, info);
    }
    return win_locale_time_put_more(process, frame, info);
}

typedef struct win_time_reader {
    xxemul_windows *process;
    uint64_t position, end;
    uint8_t unit;
} win_time_reader;

static int win_time_peek(const win_time_reader *reader, uint64_t *character)
{
    if (reader->position == reader->end) return 0;
    return win_load(reader->process, reader->position, reader->unit, character) ? 1 : -1;
}

static int win_time_space(win_time_reader *reader)
{
    uint64_t character;
    int present;
    while ((present = win_time_peek(reader, &character)) > 0) {
        if (character > 127u || !isspace((int)character)) break;
        reader->position += reader->unit;
    }
    return present < 0 ? -1 : 1;
}

static int win_time_number(win_time_reader *reader, unsigned digits, unsigned low, unsigned high, unsigned *out)
{
    unsigned value = 0u, used = 0u;
    do {
        uint64_t character;
        const int present = win_time_peek(reader, &character);
        if (present < 0) return present;
        if (!present || character < '0' || character > '9') break;
        value = value * 10u + (unsigned)(character - '0');
        ++used;
        reader->position += reader->unit;
    } while (used < digits);
    if (!used || value < low || value > high) return 0;
    *out = value;
    return 1;
}

static int win_time_pattern(win_time_reader *reader, const wchar_t *pattern, struct tm *calendar)
{
    const struct { wchar_t code; uint8_t digits, low; uint16_t high; int bias; int *field; } fields[] = {
        {L'd', 2u, 1u, 31u, 0, &calendar->tm_mday}, {L'e', 2u, 1u, 31u, 0, &calendar->tm_mday},
        {L'm', 2u, 1u, 12u, -1, &calendar->tm_mon}, {L'Y', 4u, 0u, 9999u, -1900, &calendar->tm_year},
        {L'y', 2u, 0u, 99u, 0, &calendar->tm_year}, {L'H', 2u, 0u, 23u, 0, &calendar->tm_hour},
        {L'M', 2u, 0u, 59u, 0, &calendar->tm_min}, {L'S', 2u, 0u, 60u, 0, &calendar->tm_sec},
        {L'j', 3u, 1u, 366u, -1, &calendar->tm_yday}, {L'w', 1u, 0u, 6u, 0, &calendar->tm_wday}
    };
    for (; *pattern; ++pattern) {
        wchar_t code = *pattern;
        if (code == L'%') {
            code = *++pattern;
            if (code == L'E' || code == L'O') code = *++pattern;
            if (code == L'n' || code == L't') {
                if (win_time_space(reader) < 0) return -1;
                continue;
            }
            const wchar_t *nested = code == L'D' || code == L'x' ? L"%m/%d/%y" :
                code == L'F' ? L"%Y-%m-%d" : code == L'R' ? L"%H:%M" :
                code == L'T' || code == L'X' ? L"%H:%M:%S" : NULL;
            if (nested) {
                const int parsed = win_time_pattern(reader, nested, calendar);
                if (parsed <= 0) return parsed;
                continue;
            }
            if (code != L'%') {
                size_t field = 0u;
                while (field < sizeof(fields) / sizeof(*fields) && fields[field].code != code) ++field;
                if (field == sizeof(fields) / sizeof(*fields)) return 0;
                if (code == L'e' && win_time_space(reader) < 0) return -1;
                unsigned value;
                const int parsed = win_time_number(reader, fields[field].digits, fields[field].low,
                                                   fields[field].high, &value);
                if (parsed <= 0) return parsed;
                *fields[field].field = (int)value + fields[field].bias + (code == L'y' && value < 69u ? 100 : 0);
                continue;
            }
        } else if (code <= 127 && isspace((int)code)) {
            if (win_time_space(reader) < 0) return -1;
            continue;
        }
        uint64_t character;
        const int present = win_time_peek(reader, &character);
        if (present <= 0) return present;
        if (character != (uint16_t)code) return 0;
        reader->position += reader->unit;
    }
    return 1;
}

static xxemul_status win_locale_time_get(xxemul_windows *process, const win_api *api, uint8_t unit,
                                         const uint64_t *arg, uint64_t *result)
{
    const uint8_t word = api->abi_word_size;
    const uint64_t destination = arg[word == 4u ? 0u : 1u], state_field = arg[word == 4u ? 6u : 5u];
    const uint64_t time = arg[word == 4u ? 7u : 6u];
    const uint64_t first = arg[word == 4u ? 8u : 7u], last = arg[word == 4u ? 9u : 8u];
    uint64_t buffer = arg[1];
    if (word == 8u && !win_load(process, arg[2], word, &buffer)) return XXEMUL_STATUS_ADDRESS_FAULT;

    wchar_t format[256];
    if (last < first || (last - first) % unit || (last - first) / unit >= sizeof(format) / sizeof(*format))
        return XXEMUL_STATUS_LIMIT_REACHED;
    const size_t length = (size_t)((last - first) / unit);
    for (size_t i = 0u; i < length; ++i) {
        uint64_t character;
        if (!win_load(process, first + i * unit, unit, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
        format[i] = (wchar_t)character;
    }
    format[length] = L'\0';

    uint64_t state;
    struct tm calendar;
    win_input_area area = {0};
    if (!win_load(process, state_field, 4u, &state) || !win_crt_time_read_tm(process, time, &calendar) ||
        (buffer && !win_input_area_get(process, buffer, &area))) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint64_t available = (int32_t)area.count > 0 ? area.count : 0u;
    win_time_reader reader = {process, area.pointer, area.pointer + available * unit, unit};
    const int parsed = win_time_pattern(&reader, format, &calendar);
    if (parsed < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!parsed) state |= WIN_IOS_FAIL;
    const int at_end = reader.position == reader.end;
    if (at_end) state |= WIN_IOS_EOF;
    if (reader.position != area.pointer && !win_stream_step_area_units(process, word, unit, area.pointer_cell,
        area.count_cell, area.pointer, area.count, (int64_t)((reader.position - area.pointer) / unit)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint8_t zero[16] = {0};
    if (!win_crt_write_tm(process, time, &calendar) || !win_store(process, state_field, 4u, state) ||
        !win_write(process, destination, zero, 2u * word) ||
        !win_store(process, destination, word, at_end ? 0u : buffer) ||
        !win_store(process, destination + word, 1u, (unsigned)at_end)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = destination;
    return XXEMUL_STATUS_OK;
}
