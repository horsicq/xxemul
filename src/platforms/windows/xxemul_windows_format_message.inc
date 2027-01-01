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

static int win_format_expand(xxemul_windows *process, const uint64_t *args, unsigned unit, const uint16_t *source,
                             uint16_t *output, size_t capacity, size_t *written)
{
    const uint32_t flags = (uint32_t)args[0];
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

/* A line that gets too long breaks at its last run of spaces, or inside the word. */
static int win_format_wrap(uint16_t *buffer, size_t capacity, size_t *size, unsigned width)
{
    uint16_t wrapped[WIN_FORMAT_LIMIT];
    size_t used = 0u, line = 0u;
    for (size_t at = 0u; at < *size; ++at) {
        if (used + 3u >= capacity) return 0;
        if (buffer[at] == '\r' || buffer[at] == '\n') {
            wrapped[used++] = buffer[at];
            line = used;
            continue;
        }
        wrapped[used++] = buffer[at];
        if (used - line == width) { /* a full line ends at once, even with nothing after it */
            size_t word = used;
            while (word > line && wrapped[word - 1u] != ' ') --word;
            size_t end = word;
            while (end > line && wrapped[end - 1u] == ' ') --end;
            if (word == line) end = word = used;
            const size_t rest = used - word;
            if (rest + end + 3u >= capacity) return 0;
            memmove(wrapped + end + 2u, wrapped + word, rest * sizeof(*wrapped));
            wrapped[end] = '\r';
            wrapped[end + 1u] = '\n';
            line = end + 2u;
            used = line + rest;
        }
    }
    wrapped[used] = 0;
    memcpy(buffer, wrapped, (used + 1u) * sizeof(*buffer));
    *size = used;
    return 1;
}

/* The text of a message in the message table (resource type 11) of a module.
 * Returns 0 with the error of the lookup when there is none. */
static int win_format_module_text(xxemul_windows *process, uint64_t module, uint32_t code, uint16_t *text, size_t capacity)
{
    const win_resource_key type = {.id = 11u}, name = {.id = 1u};
    win_resource_image image;
    uint64_t address, blocks, low, high, offset, length, wide, value, start, size;
    uint32_t entry, bytes, lookup;
    if (!module) module = process->image_base;
    if (!win_guest_module_span(process, module, &start, &size, &lookup)) {
        process->last_error = 1812u;
        return 0;
    }
    if (!win_resource_lookup(process, module, &type, &name, 0, 0u, &image, &entry, &address, &bytes)) return 0;
    process->last_error = 317u;
    if (bytes < 4u || !win_load(process, address, 4u, &blocks) || blocks > (bytes - 4u) / 12u) return 0;
    for (uint64_t i = 0u; i < blocks; ++i) {
        const uint64_t block = address + 4u + i * 12u;
        if (!win_load(process, block, 4u, &low) || !win_load(process, block + 4u, 4u, &high) || !win_load(process, block + 8u, 4u, &offset)) return 0;
        if (code < low || code > high) continue;
        for (;; ++low) {
            if (offset > bytes || bytes - offset < 4u || !win_load(process, address + offset, 2u, &length) ||
                !win_load(process, address + offset + 2u, 2u, &wide) || length < 4u || length > bytes - offset) return 0;
            if (low == code) break;
            offset += length;
        }
        const unsigned unit = wide & 1u ? 2u : 1u;
        size_t used = 0u;
        for (uint64_t at = 4u; at + unit <= length; at += unit) {
            if (!win_load(process, address + offset + at, unit, &value) || used + 1u >= capacity) return 0;
            if (!value) break;
            if (unit == 1u && value >= 0x80u && value < 0xa0u) value = win_cp1252_upper[value - 0x80u];
            text[used++] = (uint16_t)value;
        }
        text[used] = 0u;
        return 1;
    }
    return 0;
}

static xxemul_status win_format_message(xxemul_windows *process, const uint64_t *args, uint64_t *result, int wide)
{
    static const struct { uint32_t code; const char *text; } messages[] = {
        {0u, "The operation completed successfully."},
        {1u, "Incorrect function."},
        {2u, "The system cannot find the file specified."},
        {3u, "The system cannot find the path specified."},
        {4u, "The system cannot open the file."},
        {5u, "Access is denied."},
        {6u, "The handle is invalid."},
        {8u, "Not enough memory resources are available to process this command."},
        {9u, "The storage control block address is invalid."},
        {13u, "The data is invalid."},
        {14u, "Not enough memory resources are available to complete this operation."},
        {15u, "The system cannot find the drive specified."},
        {16u, "The directory cannot be removed."},
        {17u, "The system cannot move the file to a different disk drive."},
        {18u, "There are no more files."},
        {19u, "The media is write protected."},
        {21u, "The device is not ready."},
        {31u, "A device attached to the system is not functioning."},
        {32u, "The process cannot access the file because it is being used by another process."},
        {33u, "The process cannot access the file because another process has locked a portion of the file."},
        {38u, "Reached the end of the file."},
        {50u, "The request is not supported."},
        {80u, "The file exists."},
        {87u, "The parameter is incorrect."},
        {109u, "The pipe has been ended."},
        {112u, "There is not enough space on the disk."},
        {120u, "This function is not supported on this system."},
        {122u, "The data area passed to a system call is too small."},
        {123u, "The filename, directory name, or volume label syntax is incorrect."},
        {126u, "The specified module could not be found."},
        {127u, "The specified procedure could not be found."},
        {145u, "The directory is not empty."},
        {183u, "Cannot create a file when that file already exists."},
        {193u, "%1 is not a valid Win32 application."},
        {206u, "The filename or extension is too long."},
        {232u, "The pipe is being closed."},
        {234u, "More data is available."},
        {258u, "The wait operation timed out."},
        {259u, "No more data is available."},
        {267u, "The directory name is invalid."},
        {317u, "The system cannot find message text for message number 0x%1 in the message file for %2."},
        {487u, "Attempt to access invalid address."},
        {534u, "Arithmetic result exceeded 32 bits."},
        {995u, "The I/O operation has been aborted because of either a thread exit or an application request."},
        {996u, "Overlapped I/O event is not in a signaled state."},
        {997u, "Overlapped I/O operation is in progress."},
        {998u, "Invalid access to memory location."},
        {1008u, "An attempt was made to reference a token that does not exist."},
        {1056u, "An instance of the service is already running."},
        {1058u, "The service cannot be started, either because it is disabled or because it has no enabled devices associated with it."},
        {1060u, "The specified service does not exist as an installed service."},
        {1062u, "The service has not been started."},
        {1157u, "One of the library files needed to run this application cannot be found."},
        {1168u, "Element not found."},
        {1223u, "The operation was canceled by the user."},
        {1314u, "A required privilege is not held by the client."},
        {1326u, "The user name or password is incorrect."},
        {1400u, "Invalid window handle."},
        {1411u, "Class does not exist."},
        {1412u, "Class still has open windows."},
        {1460u, "This operation returned because the timeout period expired."},
        {1784u, "The supplied user buffer is not valid for the requested operation."},
        {9009u, "DNS server not authoritative for zone."},
    };
    uint32_t flags = (uint32_t)args[0], code = (uint32_t)args[2];
    const uint32_t saved_error = process->last_error;
    if (!args[4] || !(flags & 0x1c00u)) { process->last_error = 87u; return XXEMUL_STATUS_OK; }
    if (!(flags & 0x400u) && args[3] && args[3] != 0x400u && args[3] != 0x800u && args[3] != 0x409u) {
        process->last_error = flags & 0x800u ? 1815u : wide ? 15100u : 15105u; /* only English is installed */
        return XXEMUL_STATUS_OK;
    }
    uint16_t source[WIN_FORMAT_LIMIT], buffer[WIN_FORMAT_LIMIT];
    size_t size = 0u;
    const unsigned unit = wide ? 2u : 1u, width = flags & 0xffu;
    if (flags & 0x400u) {
        if (!win_format_read(process, args[1], unit, source, WIN_FORMAT_LIMIT)) {
            process->last_error = 87u;
            return XXEMUL_STATUS_OK;
        }
    } else if (!(flags & 0x800u) || !win_format_module_text(process, args[1], code, source, WIN_FORMAT_LIMIT)) {
        const char *text = NULL;
        if (!(flags & 0x1000u)) return XXEMUL_STATUS_OK; /* the module has no such message */
        for (size_t i = 0u; i < sizeof(messages) / sizeof(*messages); ++i) {
            if (messages[i].code == code) { text = messages[i].text; break; }
        }
        if (!text) { process->last_error = 317u; return XXEMUL_STATUS_OK; }
        size_t length = 0u;
        while (text[length]) { source[length] = (unsigned char)text[length]; ++length; }
        source[length++] = '\r';
        source[length++] = '\n';
        source[length] = 0u;
    }
    if (!win_format_expand(process, args, unit, source, buffer, WIN_FORMAT_LIMIT, &size) ||
        (width && width != 0xffu && !win_format_wrap(buffer, WIN_FORMAT_LIMIT, &size, width))) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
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
    process->last_error = saved_error; /* a message of the system after a failed lookup in the module */
    *result = size;
    return XXEMUL_STATUS_OK;
}
