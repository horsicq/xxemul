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
        {7u, "The storage control blocks were destroyed."},
        {8u, "Not enough memory resources are available to process this command."},
        {9u, "The storage control block address is invalid."},
        {10u, "The environment is incorrect."},
        {11u, "An attempt was made to load a program with an incorrect format."},
        {12u, "The access code is invalid."},
        {13u, "The data is invalid."},
        {14u, "Not enough memory resources are available to complete this operation."},
        {15u, "The system cannot find the drive specified."},
        {16u, "The directory cannot be removed."},
        {17u, "The system cannot move the file to a different disk drive."},
        {18u, "There are no more files."},
        {19u, "The media is write protected."},
        {20u, "The system cannot find the device specified."},
        {21u, "The device is not ready."},
        {22u, "The device does not recognize the command."},
        {23u, "Data error (cyclic redundancy check)."},
        {24u, "The program issued a command but the command length is incorrect."},
        {25u, "The drive cannot locate a specific area or track on the disk."},
        {26u, "The specified disk or diskette cannot be accessed."},
        {27u, "The drive cannot find the sector requested."},
        {28u, "The printer is out of paper."},
        {29u, "The system cannot write to the specified device."},
        {30u, "The system cannot read from the specified device."},
        {31u, "A device attached to the system is not functioning."},
        {32u, "The process cannot access the file because it is being used by another process."},
        {33u, "The process cannot access the file because another process has locked a portion of the file."},
        {36u, "Too many files opened for sharing."},
        {38u, "Reached the end of the file."},
        {39u, "The disk is full."},
        {50u, "The request is not supported."},
        {53u, "The network path was not found."},
        {64u, "The specified network name is no longer available."},
        {80u, "The file exists."},
        {82u, "The directory or file cannot be created."},
        {87u, "The parameter is incorrect."},
        {109u, "The pipe has been ended."},
        {110u, "The system cannot open the device or file specified."},
        {111u, "The file name is too long."},
        {112u, "There is not enough space on the disk."},
        {120u, "This function is not supported on this system."},
        {121u, "The semaphore timeout period has expired."},
        {122u, "The data area passed to a system call is too small."},
        {123u, "The filename, directory name, or volume label syntax is incorrect."},
        {126u, "The specified module could not be found."},
        {127u, "The specified procedure could not be found."},
        {131u, "An attempt was made to move the file pointer before the beginning of the file."},
        {132u, "The file pointer cannot be set on the specified device or file."},
        {142u, "The system cannot perform a JOIN or SUBST at this time."},
        {144u, "The directory is not a subdirectory of the root directory."},
        {145u, "The directory is not empty."},
        {148u, "The path specified cannot be used at this time."},
        {154u, "The volume label you entered exceeds the label character limit of the target file system."},
        {157u, "The segment is already discarded and cannot be locked."},
        {158u, "The segment is already unlocked."},
        {161u, "The specified path is invalid."},
        {170u, "The requested resource is in use."},
        {183u, "Cannot create a file when that file already exists."},
        {187u, "The specified system semaphore name was not found."},
        {188u, "The operating system cannot run %1."},
        {192u, "The operating system cannot run %1."},
        {193u, "%1 is not a valid Win32 application."},
        {200u, "The code segment cannot be greater than or equal to 64K."},
        {203u, "The system could not find the environment option that was entered."},
        {206u, "The filename or extension is too long."},
        {223u, "The file size exceeds the limit allowed and cannot be saved."},
        {230u, "The pipe state is invalid."},
        {231u, "All pipe instances are busy."},
        {232u, "The pipe is being closed."},
        {233u, "No process is on the other end of the pipe."},
        {234u, "More data is available."},
        {254u, "The specified extended attribute name was invalid."},
        {258u, "The wait operation timed out."},
        {259u, "No more data is available."},
        {266u, "The copy functions cannot be used."},
        {267u, "The directory name is invalid."},
        {288u, "Attempt to release mutex not owned by caller."},
        {298u, "Too many posts were made to a semaphore."},
        {299u, "Only part of a ReadProcessMemory or WriteProcessMemory request was completed."},
        {317u, "The system cannot find message text for message number 0x%1 in the message file for %2."},
        {487u, "Attempt to access invalid address."},
        {534u, "Arithmetic result exceeded 32 bits."},
        {535u, "There is a process on other end of the pipe."},
        {536u, "Waiting for a process to open the other end of the pipe."},
        {735u, "ERROR_ABANDONED_WAIT_0"},
        {995u, "The I/O operation has been aborted because of either a thread exit or an application request."},
        {996u, "Overlapped I/O event is not in a signaled state."},
        {997u, "Overlapped I/O operation is in progress."},
        {998u, "Invalid access to memory location."},
        {1004u, "Invalid flags."},
        {1006u, "The volume for a file has been externally altered so that the opened file is no longer valid."},
        {1008u, "An attempt was made to reference a token that does not exist."},
        {1018u, "Illegal operation attempted on a registry key that has been marked for deletion."},
        {1056u, "An instance of the service is already running."},
        {1058u, "The service cannot be started, either because it is disabled or because it has no enabled devices associated with it."},
        {1060u, "The specified service does not exist as an installed service."},
        {1062u, "The service has not been started."},
        {1113u, "No mapping for the Unicode character exists in the target multi-byte code page."},
        {1114u, "A dynamic link library (DLL) initialization routine failed."},
        {1115u, "A system shutdown is in progress."},
        {1132u, "The base address or the file offset specified does not have the proper alignment."},
        {1150u, "The specified program requires a newer version of Windows."},
        {1155u, "No application is associated with the specified file for this operation."},
        {1157u, "One of the library files needed to run this application cannot be found."},
        {1168u, "Element not found."},
        {1175u, "Unable to remove the file to be replaced."},
        {1176u, "Unable to move the replacement file to the file to be replaced. The file to be replaced has retained its original name."},
        {1223u, "The operation was canceled by the user."},
        {1224u, "The requested operation cannot be performed on a file with a user-mapped section open."},
        {1235u, "The request was aborted."},
        {1280u, "The current thread has already been converted to a fiber."},
        {1281u, "The current thread has already been converted from a fiber."},
        {1305u, "The revision level is unknown."},
        {1314u, "A required privilege is not held by the client."},
        {1326u, "The user name or password is incorrect."},
        {1332u, "No mapping between account names and security IDs was done."},
        {1336u, "The access control list (ACL) structure is invalid."},
        {1337u, "The security ID structure is invalid."},
        {1338u, "The security descriptor structure is invalid."},
        {1400u, "Invalid window handle."},
        {1401u, "Invalid menu handle."},
        {1402u, "Invalid cursor handle."},
        {1403u, "Invalid accelerator table handle."},
        {1404u, "Invalid hook handle."},
        {1406u, "Cannot create a top-level child window."},
        {1407u, "Cannot find window class."},
        {1410u, "Class already exists."},
        {1411u, "Class does not exist."},
        {1412u, "Class still has open windows."},
        {1413u, "Invalid index."},
        {1421u, "Control ID not found."},
        {1429u, "This hook procedure can only be set globally."},
        {1448u, "Scroll bar range cannot be greater than MAXLONG."},
        {1450u, "Insufficient system resources exist to complete the requested service."},
        {1456u, "A menu item was not found."},
        {1460u, "This operation returned because the timeout period expired."},
        {1461u, "Invalid monitor handle."},
        {1629u, "Data supplied is of wrong type."},
        {1630u, "Data of this type is not supported."},
        {1705u, "The string universal unique identifier (UUID) is invalid."},
        {1784u, "The supplied user buffer is not valid for the requested operation."},
        {1804u, "The specified datatype is invalid."},
        {1812u, "The specified image file did not contain a resource section."},
        {1813u, "The specified resource type cannot be found in the image file."},
        {1814u, "The specified resource name cannot be found in the image file."},
        {1815u, "The specified resource language ID cannot be found in the image file."},
        {1816u, "Not enough quota is available to process this command."},
        {4390u, "The file or directory is not a reparse point."},
        {4392u, "The data present in the reparse point buffer is invalid."},
        {4393u, "The tag present in the reparse point buffer is invalid."},
        {9009u, "DNS server not authoritative for zone."},
        {14001u, "The application has failed to start because its side-by-side configuration is incorrect. Please see the application event log or use the command-line sxstrace.exe tool for more detail."},
        {14007u, "The requested lookup key was not found in any active activation context."},
        {15100u, "The resource loader failed to find MUI file."},
        {15105u, "The resource loader cache doesn't have loaded MUI entry."},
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
