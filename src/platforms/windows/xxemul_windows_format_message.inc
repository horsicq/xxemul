/* SPDX-License-Identifier: MIT */

enum { WIN_FORMAT_LIMIT = 4096 };

typedef struct win_format_spec {
    char conversion, pattern[24];
    size_t width, precision;
    int left;
} win_format_spec;

static int win_format_read(xxemul_windows *process, uint64_t address, unsigned unit, uint16_t *text, size_t capacity)
{
    for (size_t i = 0u; i < capacity; ++i) {
        uint64_t character;
        if (!address || !win_load(process, address + i * unit, unit, &character)) return 0;
        text[i] = (uint16_t)character;
        if (!character) return 1;
    }
    return 0;
}

static int win_format_number(const uint16_t **cursor, size_t *number)
{
    *number = 0u;
    while (**cursor >= '0' && **cursor <= '9') {
        *number = *number * 10u + (size_t)(**cursor - '0');
        ++*cursor;
        if (*number >= WIN_FORMAT_LIMIT) return 0;
    }
    return 1;
}

static int win_format_parse_spec(const uint16_t **cursor, win_format_spec *spec)
{
    spec->conversion = 's';
    spec->precision = SIZE_MAX;
    if (**cursor != '!') return 1;

    const uint16_t *start = ++*cursor;
    const uint16_t *at = start;
    while (*at && *at < 128u && strchr("-+ #0", (int)*at)) {
        if (*at == '-') spec->left = 1;
        ++at;
    }
    if (!win_format_number(&at, &spec->width)) return 0;
    if (*at == '.') {
        ++at;
        if (!win_format_number(&at, &spec->precision)) return 0;
    }
    if (!*at || *at >= 128u || !strchr("scdiuoxX", (int)*at) || at[1] != '!') return 0;
    size_t length = (size_t)(at - start) + 1u;
    if (length + 2u > sizeof(spec->pattern)) return 0;
    spec->conversion = (char)*at;
    spec->pattern[0] = '%';
    for (size_t i = 0u; i < length; ++i) spec->pattern[i + 1u] = (char)start[i];
    spec->pattern[length + 1u] = 0;
    *cursor = at + 2u;
    return 1;
}

static int win_format_insert(xxemul_windows *process, const uint64_t *args, unsigned unit, unsigned index,
                             const win_format_spec *format, uint16_t *output, size_t capacity, size_t *written)
{
    uint8_t word = win_word_size(process->emulator);
    uint64_t values = args[6], value;
    if (!values || (!(args[0] & 0x2000u) && !win_load(process, values, word, &values)) || !values ||
        !win_load(process, values + (index - 1u) * word, word, &value)) return 0;
    if (format->width >= capacity) return 0;
    if (format->conversion == 's' || format->conversion == 'c') {
        static const uint16_t null_text[] = {'(', 'n', 'u', 'l', 'l', ')'};
        if (format->conversion == 'c') {
            if (capacity < 2u) return 0;
            output[(*written)++] = unit == 2u ? (uint16_t)value : (uint8_t)value;
        } else if (value) {
            while (*written < format->precision) {
                uint64_t character;
                if (!win_load(process, value + *written * unit, unit, &character)) return 0;
                if (!character) break;
                if (*written + 1u >= capacity) return 0;
                output[(*written)++] = (uint16_t)character;
            }
        } else {
            size_t length = sizeof(null_text) / sizeof(*null_text);
            if (length > format->precision) length = format->precision;
            if (length >= capacity) return 0;
            memcpy(output, null_text, length * sizeof(*output));
            *written = length;
        }
        if (*written < format->width) {
            size_t padding = format->width - *written;
            if (!format->left) memmove(output + padding, output, *written * sizeof(*output));
            size_t start = format->left ? *written : 0u;
            for (size_t i = 0u; i < padding; ++i) output[start + i] = ' ';
            *written = format->width;
        }
        return 1;
    }
    char text[WIN_FORMAT_LIMIT];
    int size = format->conversion == 'd' || format->conversion == 'i'
                   ? snprintf(text, sizeof(text), format->pattern, (int32_t)value)
                   : snprintf(text, sizeof(text), format->pattern, (uint32_t)value);
    if (size < 0 || (size_t)size >= capacity || (size_t)size >= sizeof(text)) return 0;
    *written = (size_t)size;
    for (size_t i = 0u; i < *written; ++i) output[i] = (unsigned char)text[i];
    return 1;
}

static int win_format_from_string(xxemul_windows *process, const uint64_t *args, unsigned unit,
                                  uint16_t *output, size_t capacity, size_t *written)
{
    uint16_t source[WIN_FORMAT_LIMIT];
    const uint32_t flags = (uint32_t)args[0];
    if (!win_format_read(process, args[1], unit, source, sizeof(source) / sizeof(*source))) return 0;
    for (const uint16_t *cursor = source; *cursor;) {
        uint16_t c = *cursor++;
        if ((flags & 0xffu) && (c == '\r' || c == '\n')) {
            if (c == '\r' && *cursor == '\n') ++cursor;
            c = ' ';
        } else if (c == '%') {
            if (!*cursor) return 0;
            uint16_t token = *cursor++;
            if (token == '0') break;
            if (token == 'n') {
                if (*written + 2u >= capacity) return 0;
                output[(*written)++] = '\r';
                c = '\n';
            } else if (token == 'r') c = '\r';
            else if (token == 't') c = '\t';
            else if (token == 'b') c = ' ';
            else if (token >= '1' && token <= '9') {
                if (flags & 0x200u) --cursor;
                else {
                    unsigned index = token - '0';
                    if (*cursor >= '0' && *cursor <= '9') index = index * 10u + *cursor++ - '0';
                    win_format_spec format = {0};
                    size_t length = 0u;
                    if (!win_format_parse_spec(&cursor, &format) ||
                        !win_format_insert(process, args, unit, index, &format, output + *written, capacity - *written, &length)) return 0;
                    *written += length;
                    continue;
                }
            } else c = token;
        }
        if (*written + 1u >= capacity) return 0;
        output[(*written)++] = c;
    }
    output[*written] = 0;
    return 1;
}

static int win_format_wrap(uint16_t *buffer, size_t capacity, size_t *size, unsigned width)
{
    uint16_t wrapped[WIN_FORMAT_LIMIT];
    size_t at = 0u, used = 0u, column = 0u;
    while (at < *size) {
        uint16_t c = buffer[at];
        size_t end = at + 1u;
        if (c == ' ') {
            while (end < *size && buffer[end] == ' ') ++end;
            size_t word = end;
            while (word < *size && buffer[word] != ' ' && buffer[word] != '\r' && buffer[word] != '\n') ++word;
            if (column && word > end && column + word - at > width) {
                if (used + 2u >= capacity) return 0;
                wrapped[used++] = '\r';
                wrapped[used++] = '\n';
                column = 0u;
                at = end;
                continue;
            }
        }
        size_t length = end - at;
        if (length >= capacity - used) return 0;
        memcpy(wrapped + used, buffer + at, length * sizeof(*buffer));
        used += length;
        at = end;
        column = c == '\r' || c == '\n' ? 0u : column + length;
    }
    wrapped[used] = 0;
    memcpy(buffer, wrapped, (used + 1u) * sizeof(*buffer));
    *size = used;
    return 1;
}

static xxemul_status win_format_message(xxemul_windows *process, const uint64_t *args, uint64_t *result, int wide)
{
    static const struct { uint32_t code; const char *text; } messages[] = {
        {0u, "The operation completed successfully."},
        {2u, "The system cannot find the file specified."},
        {3u, "The system cannot find the path specified."},
        {5u, "Access is denied."},
        {6u, "The handle is invalid."},
        {8u, "Not enough memory resources are available to process this command."},
        {13u, "The data is invalid."},
        {32u, "The process cannot access the file because it is being used by another process."},
        {50u, "The request is not supported."},
        {80u, "The file exists."},
        {87u, "The parameter is incorrect."},
        {120u, "This function is not supported on this system."},
        {122u, "The data area passed to a system call is too small."},
        {123u, "The filename, directory name, or volume label syntax is incorrect."},
        {126u, "The specified module could not be found."},
        {127u, "The specified procedure could not be found."},
        {183u, "Cannot create a file when that file already exists."},
        {206u, "The filename or extension is too long."},
        {267u, "The directory name is invalid."},
        {1157u, "One of the library files needed to run this application cannot be found."},
        {1223u, "The operation was canceled by the user."},
        {1400u, "Invalid window handle."},
    };
    uint32_t flags = (uint32_t)args[0], code = (uint32_t)args[2];
    if (!(flags & 0x1400u) || ((flags & 0x400u) && (flags & 0x1800u))) { process->last_error = 120u; return XXEMUL_STATUS_OK; }
    if (!args[4]) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    if (!(flags & 0x400u) && args[3] && args[3] != 0x400u && args[3] != 0x800u && args[3] != 0x409u) {
        process->last_error = 1815u;
        return XXEMUL_STATUS_OK;
    }
    uint16_t buffer[WIN_FORMAT_LIMIT];
    size_t size = 0u;
    unsigned unit = wide ? 2u : 1u;
    if (flags & 0x400u) {
        unsigned width = flags & 0xffu;
        if (!win_format_from_string(process, args, unit, buffer, WIN_FORMAT_LIMIT, &size) ||
            (width && width != 0xffu && !win_format_wrap(buffer, WIN_FORMAT_LIMIT, &size, width))) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
    } else {
        const char *text = NULL;
        for (size_t i = 0u; i < sizeof(messages) / sizeof(*messages); ++i) {
            if (messages[i].code == code) { text = messages[i].text; break; }
        }
        if (!text) { process->last_error = 317u; return XXEMUL_STATUS_OK; }
        size_t column = 0u;
        uint32_t width = flags & 0xffu;
        while (*text) {
            const char *space = strchr(text, ' ');
            size_t length = space ? (size_t)(space - text) : strlen(text);
            if (column && width && width != 0xffu && column + 1u + length > width) {
                buffer[size++] = '\r';
                buffer[size++] = '\n';
                column = 0u;
            }
            if (column) { buffer[size++] = ' '; ++column; }
            for (size_t i = 0u; i < length; ++i) buffer[size++] = (unsigned char)text[i];
            column += length;
            text += length + (space != NULL);
        }
        if (!width) { buffer[size++] = '\r'; buffer[size++] = '\n'; }
        buffer[size] = 0;
    }
    uint64_t address = args[4], capacity = (uint32_t)args[5];
    if (flags & 0x100u) {
        if (!win_memory_span(process, address, win_word_size(process->emulator))) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (capacity < size + 1u) capacity = size + 1u;
        address = win_heap_alloc(process, capacity * unit);
        if (!address) { process->last_error = 8u; return XXEMUL_STATUS_OK; }
        if (!win_store(process, args[4], win_word_size(process->emulator), address)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (capacity <= size) { process->last_error = 122u; return XXEMUL_STATUS_OK; }
    if (!win_memory_span(process, address, (size + 1u) * unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0u; i <= size; ++i)
        if (!win_store(process, address + i * unit, unit, buffer[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = size;
    return XXEMUL_STATUS_OK;
}
