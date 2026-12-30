/* The debug heap exposes the guest UCRT block header immediately before the
 * payload. Allocation records retain the underlying heap address and size. */
enum {
    WIN_CRT_UNKNOWN_BLOCK = -1,
    WIN_CRT_FREE_BLOCK, WIN_CRT_NORMAL_BLOCK, WIN_CRT_INTERNAL_BLOCK,
    WIN_CRT_IGNORE_BLOCK, WIN_CRT_CLIENT_BLOCK, WIN_CRT_BLOCK_TYPES,
    WIN_CRT_TRACKED = 1, WIN_CRT_IGNORED = 2,
    WIN_CRT_ALLOC_MEM = 1, WIN_CRT_DELAY_FREE = 2, WIN_CRT_CHECK_ALWAYS = 4,
    WIN_CRT_CHECK_INTERNAL = 16, WIN_CRT_LEAK_CHECK = 32,
    WIN_CRT_WARN = 0, WIN_CRT_ERROR = 1, WIN_CRT_ASSERT = 2,
    WIN_CRT_REPORT_LIMIT = 4096
};

static const char *const win_crt_block_names[WIN_CRT_BLOCK_TYPES] = {"Free", "Normal", "CRT", "Ignore", "Client"};

typedef struct win_crt_block_header {
    uint64_t next, previous, file, size;
    uint32_t line, type, request;
} win_crt_block_header;

static unsigned win_crt_debug_report_mode(const xxemul_windows *process, unsigned type)
{
    return process->crt_report_mode_set & (1u << type) ? process->crt_report_mode[type] : type == WIN_CRT_WARN ? 2u : 4u;
}

static int win_crt_debug_report_enabled(const xxemul_windows *process, unsigned type)
{
    return process->crt_report_hook || (win_crt_debug_report_mode(process, type) & 1u);
}

static xxemul_status win_crt_debug_report_finish(xxemul_windows *process, win_fls_frame *frame, uint64_t handled, uint64_t *result)
{
    if (handled) return win_load(process, frame->report, 4u, result) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    const unsigned type = (unsigned)frame->values[0];
    if ((win_crt_debug_report_mode(process, type) & 1u) && (process->crt_report_file_set & (1u << type))) {
        uint64_t file = process->crt_report_file[type];
        uint64_t length = frame->values[4];
        if (file != UINT64_MAX && length) {
            uint64_t current;
            if (win_crt_string_length(process, frame->values[1], 1u, &current) == XXEMUL_STATUS_OK && current < length) length = current;
            (void)win_file_write(process, file, frame->values[1], length, 0u);
        }
    }
    return XXEMUL_STATUS_OK;
}

/* A report callback may re-enter the CRT. Keep queued reports in a separate
 * guest allocation owned by its callback frame until all messages are sent. */
static int win_crt_debug_report_next(xxemul_windows *process, win_fls_frame *frame)
{
    const uint64_t offset = frame->values[5];
    uint64_t type, length;
    if (offset >= frame->values[6]) return 0;
    if (frame->values[6] - offset < 9u || !win_load(process, frame->report + offset, 4u, &type) ||
        !win_load(process, frame->report + offset + 4u, 4u, &length) || type > WIN_CRT_ASSERT ||
        length >= frame->values[6] - offset - 8u || !win_store(process, frame->report, 4u, 0u)) return -1;
    frame->values[0] = type;
    frame->values[1] = frame->report + offset + 8u;
    frame->values[2] = frame->report;
    frame->values[4] = length;
    frame->values[5] = offset + 9u + length;
    return 1;
}

static void win_crt_debug_report_append(xxemul_windows *process, win_format_buffer *reports, unsigned type, const char *message)
{
    if (!win_crt_debug_report_enabled(process, type)) return;
    const size_t length = strlen(message);
    reports->limit = WIN_MAX_IO - 4u;
    if (win_format_reserve(reports, length + 9u) != XXEMUL_STATUS_OK) return;
    uint8_t *record = reports->bytes + reports->length;
    win_put32(record, type);
    win_put32(record + 4u, (uint32_t)length);
    memcpy(record + 8u, message, length + 1u);
    reports->length += length + 9u;
}

static void win_crt_debug_trace(xxemul_windows *process, win_format_buffer *reports, unsigned type, const char *format, ...)
{
    if (!win_crt_debug_report_enabled(process, type)) return;
    char message[WIN_CRT_REPORT_LIMIT];
    va_list arguments;
    va_start(arguments, format);
    (void)vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    win_crt_debug_report_append(process, reports, type, message);
}

static xxemul_status win_crt_debug_reports(xxemul_windows *process, win_format_buffer *reports, int internal, uint64_t *result)
{
    xxemul_status status = XXEMUL_STATUS_OK;
    win_fls_frame local = {0};
    if (reports->length) {
        local.report = win_heap_alloc(process, reports->length + 4u);
        local.values[5] = 4u;
        local.values[6] = reports->length + 4u;
        local.values[7] = (uint64_t)internal;
        local.values[8] = *result;
        if (!local.report || !win_write(process, local.report + 4u, reports->bytes, reports->length) ||
            win_crt_debug_report_next(process, &local) != 1) status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    free(reports->bytes);
    if (status == XXEMUL_STATUS_OK && local.report) {
        if (process->crt_report_hook) {
            win_fls_frame *frame = win_fls_new_frame(process, WIN_FLS_CRT_INVALID);
            if (frame) {
                frame->callback = process->crt_report_hook;
                frame->report = local.report;
                memcpy(frame->values, local.values, 9u * sizeof(frame->values[0]));
                process->fls_pending = (uint8_t)(frame - process->fls_frames + 1u);
                return XXEMUL_STATUS_OK;
            }
            status = XXEMUL_STATUS_LIMIT_REACHED;
        } else {
            uint64_t report_result = 0u;
            do {
                status = win_crt_debug_report_finish(process, &local, 0u, &report_result);
            } while (status == XXEMUL_STATUS_OK && win_crt_debug_report_next(process, &local) > 0);
            if (!internal) *result = report_result;
        }
    }
    win_fls_release_report(process, &local);
    return status;
}

static xxemul_status win_crt_debug_report(xxemul_windows *process, const uint64_t *arg, int wide, uint64_t *result)
{
    const unsigned type = (unsigned)arg[0];
    if (type > WIN_CRT_ASSERT) {
        *result = UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    if (!win_crt_debug_report_enabled(process, type)) return XXEMUL_STATUS_OK;
    win_format_buffer body = {0}, reports = {0};
    win_format_args arguments = {0u, 5u, 1, 0u};
    char file[WIN_CRT_REPORT_LIMIT], message[WIN_CRT_REPORT_LIMIT];
    const char *too_long = "_CrtDbgReport: String too long or IO Error";
    const char *intro = "", *ending = "";
    const char *text = "";
    body.limit = WIN_CRT_REPORT_LIMIT - 19u;
    body.truncate = 1;
    if (arg[4]) {
        xxemul_status status = win_format_guest(process, arg[4], wide, &arguments, &body);
        body.truncate = 0;
        if (status != XXEMUL_STATUS_OK || win_format_append(&body, 0u) != XXEMUL_STATUS_OK) {
            free(body.bytes);
            *result = UINT32_MAX;
            return XXEMUL_STATUS_OK;
        }
        text = body.length == body.limit ? too_long : (const char *)body.bytes;
    }
    if (type == WIN_CRT_ASSERT) {
        intro = arg[4] ? "Assertion failed: " : "Assertion failed!";
        ending = win_crt_debug_report_mode(process, type) & 1u ? "\r\n" : "\n";
    }
    int length;
    if (arg[1] && win_guest_text(process, arg[1], file, sizeof(file), wide))
        length = snprintf(message, sizeof(message), "%s(%d) : %s%s%s", file, (int32_t)arg[2], intro, text, ending);
    else length = snprintf(message, sizeof(message), "%s%s%s", intro, text, ending);
    if (length < 0 || (size_t)length >= sizeof(message))
        (void)win_copy(message, sizeof(message), too_long);
    win_crt_debug_report_append(process, &reports, type, message);
    free(body.bytes);
    return win_crt_debug_reports(process, &reports, 0, result);
}

static uint8_t win_crt_debug_header_size(uint8_t word)
{
    return word == 8u ? 48u : 32u;
}

static int win_crt_debug_block_valid(uint32_t type)
{
    return type == WIN_CRT_NORMAL_BLOCK || type == WIN_CRT_IGNORE_BLOCK ||
           (type & 0xffffu) == WIN_CRT_INTERNAL_BLOCK || (type & 0xffffu) == WIN_CRT_CLIENT_BLOCK;
}

static uint64_t win_crt_debug_get_word(const uint8_t *bytes, uint8_t word)
{
    return word == 8u ? win_le64(bytes) : win_le32(bytes);
}

static void win_crt_debug_put_word(uint8_t *bytes, uint8_t word, uint64_t value)
{
    if (word == 8u) win_put64(bytes, value);
    else win_put32(bytes, (uint32_t)value);
}

static int win_crt_debug_header_read(xxemul_windows *process, uint64_t address, win_crt_block_header *block)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t header = win_crt_debug_header_size(word);
    uint8_t bytes[48];
    if (!win_read(process, address, bytes, header)) return 0;
    block->next = win_crt_debug_get_word(bytes, word);
    block->previous = win_crt_debug_get_word(bytes + word, word);
    block->file = win_crt_debug_get_word(bytes + 2u * word, word);
    block->line = win_le32(bytes + 3u * word);
    block->type = win_le32(bytes + 3u * word + 4u);
    block->size = win_crt_debug_get_word(bytes + 3u * word + 8u, word);
    block->request = win_le32(bytes + header - 8u);
    return 1;
}

static int win_crt_debug_header_write(xxemul_windows *process, uint64_t address, const win_crt_block_header *block)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t header = win_crt_debug_header_size(word);
    uint8_t bytes[48];
    win_crt_debug_put_word(bytes, word, block->next);
    win_crt_debug_put_word(bytes + word, word, block->previous);
    win_crt_debug_put_word(bytes + 2u * word, word, block->file);
    win_put32(bytes + 3u * word, block->line);
    win_put32(bytes + 3u * word + 4u, block->type);
    win_crt_debug_put_word(bytes + 3u * word + 8u, word, block->size);
    win_put32(bytes + header - 8u, block->request);
    return win_write(process, address, bytes, header - 4u);
}

static win_allocation *win_crt_debug_find(xxemul_windows *process, uint64_t pointer)
{
    const uint8_t header = win_crt_debug_header_size(win_word_size(process->emulator));
    win_allocation *allocation = pointer >= header ? win_find_allocation(process, pointer - header) : NULL;
    return allocation && allocation->heap_owner == 0x400u && !allocation->virtual_memory ? allocation : NULL;
}

static int win_crt_debug_links(xxemul_windows *process, uint64_t previous, uint64_t next, uint64_t address)
{
    const uint8_t word = win_word_size(process->emulator);
    if (previous && !win_store(process, previous, word, address ? address : next)) return 0;
    if (next && !win_store(process, next + word, word, address ? address : previous)) return 0;
    if (!previous) process->crt_debug_head = address ? address : next;
    return 1;
}

static int win_crt_debug_match(xxemul_windows *process, uint64_t address, uint64_t length, uint8_t expected)
{
    uint8_t bytes[256];
    while (length) {
        size_t count = length > sizeof(bytes) ? sizeof(bytes) : (size_t)length;
        if (!win_read(process, address, bytes, count)) return 0;
        for (size_t i = 0u; i < count; ++i) if (bytes[i] != expected) return 0;
        length -= count;
        address += count;
    }
    return 1;
}

static int win_crt_debug_guards(xxemul_windows *process, win_format_buffer *reports, const win_allocation *allocation,
                                const win_crt_block_header *block, unsigned report_type)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t header = win_crt_debug_header_size(word);
    const uint64_t data = allocation->address + header;
    const unsigned type = block->type & 0xffffu;
    const char *name = win_crt_debug_block_valid(block->type) ? win_crt_block_names[type] : "DAMAGED";
    const int size_ok = block->size <= allocation->size - header - 4u;
    const int front = win_crt_debug_match(process, data - 4u, 4u, 0xfdu);
    const int back = size_ok && win_crt_debug_match(process, data + block->size, 4u, 0xfdu);
    const int dead = type != WIN_CRT_FREE_BLOCK || (size_ok && win_crt_debug_match(process, data, block->size, 0xddu));
    if (front && back && dead) return 1;
    char source[1024] = "", file[960];
    if (block->file && win_guest_text(process, block->file, file, sizeof(file), 0))
        (void)snprintf(source, sizeof(source), "\nMemory allocated at %s(%d).\n", file, (int32_t)block->line);
    if (!front || !back) {
        for (unsigned side = 0u; side < 2u; ++side) {
            if (side ? back : front) continue;
            win_crt_debug_trace(process, reports, report_type,
                                "HEAP CORRUPTION DETECTED: %s %s block (#%d) at 0x%0*llX.\n"
                                "CRT detected that the application wrote to memory %s of heap buffer.\n%s",
                                side ? "after" : "before", name, (int32_t)block->request, 2 * word, (unsigned long long)data,
                                side ? "after end" : "before start", source);
        }
    }
    if (!dead) win_crt_debug_trace(process, reports, report_type,
                                  "HEAP CORRUPTION DETECTED: on top of Free block at 0x%0*llX.\n"
                                  "CRT detected that the application wrote to a heap buffer that was freed.\n%s",
                                  2 * word, (unsigned long long)data, source);
    if (report_type == WIN_CRT_WARN)
        win_crt_debug_trace(process, reports, report_type, "%s located at 0x%0*llX is %llu bytes long.\n%s",
                            name, 2 * word, (unsigned long long)data, (unsigned long long)block->size, source);
    return 0;
}

static int win_crt_debug_check(xxemul_windows *process, win_format_buffer *reports)
{
    if (!((process->crt_debug_flags ^ WIN_CRT_ALLOC_MEM) & WIN_CRT_ALLOC_MEM)) return 1;
    int okay = 1;
    uint64_t address = process->crt_debug_head, previous = 0u;
    for (size_t count = 0u; address; ++count) {
        win_allocation *allocation = win_find_allocation(process, address);
        win_crt_block_header block;
        if (count >= process->allocation_count || !allocation || allocation->debug_block != WIN_CRT_TRACKED ||
            !win_crt_debug_header_read(process, address, &block) || block.previous != previous) {
            win_crt_debug_trace(process, reports, WIN_CRT_WARN, "Heap validation failed.\n");
            return 0;
        }
        if (!win_crt_debug_guards(process, reports, allocation, &block, WIN_CRT_WARN)) okay = 0;
        previous = address;
        address = block.next;
    }
    return okay;
}

static void win_crt_debug_check_periodic(xxemul_windows *process, win_format_buffer *reports)
{
    const uint32_t flags = process->crt_debug_flags ^ WIN_CRT_ALLOC_MEM;
    const uint32_t frequency = flags & WIN_CRT_CHECK_ALWAYS ? 1u : flags >> 16u;
    /* The real runtime does not validate again while its own report runs a hook. */
    const win_fls_frame *reporting = win_fls_current(process);
    if (reporting && reporting->report && reporting->invoking) return;
    if (frequency && ++process->crt_debug_check_count >= frequency) {
        process->crt_debug_check_count = 0u;
        if (!win_crt_debug_check(process, reports))
            win_crt_debug_trace(process, reports, WIN_CRT_ASSERT, "Assertion failed: _CrtCheckMemory()%s",
                                win_crt_debug_report_mode(process, WIN_CRT_ASSERT) & 1u ? "\r\n" : "\n");
    }
}

static uint64_t win_crt_debug_size_limit(uint8_t word)
{
    return (word == 8u ? UINT64_MAX : UINT32_MAX) - 31u - win_crt_debug_header_size(word) - 4u;
}

static void win_crt_debug_account(xxemul_windows *process, uint64_t previous, uint64_t size)
{
    const uint64_t limit = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
    if (process->crt_debug_total < limit) {
        uint64_t total = process->crt_debug_total - previous;
        process->crt_debug_total = size > limit - total ? limit : total + size;
    }
    process->crt_debug_current = process->crt_debug_current - previous + size;
    if (process->crt_debug_peak < process->crt_debug_current) process->crt_debug_peak = process->crt_debug_current;
}

static xxemul_status win_crt_debug_alloc(xxemul_windows *process, uint64_t size, uint32_t type, uint64_t file,
                                         uint32_t line, int clear, win_format_buffer *reports, uint64_t *result)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t header = win_crt_debug_header_size(word);
    if (size > win_crt_debug_size_limit(word)) return win_crt_errno(process, 12u);
    win_crt_debug_check_periodic(process, reports);
    const int ignored = (type & 0xffffu) != WIN_CRT_INTERNAL_BLOCK && !((process->crt_debug_flags ^ WIN_CRT_ALLOC_MEM) & WIN_CRT_ALLOC_MEM);
    if (!win_crt_debug_block_valid(type))
        win_crt_debug_trace(process, reports, WIN_CRT_ERROR, "Error: memory allocation: bad memory block type.\n");
    const uint64_t base = win_heap_alloc(process, header + size + 4u);
    if (!base) return win_crt_errno(process, 12u);
    win_allocation *allocation = win_find_allocation(process, base);
    win_crt_block_header block = {0};
    block.size = size;
    if (ignored) {
        block.type = WIN_CRT_IGNORE_BLOCK;
        block.line = UINT32_C(0xfedcbabc);
    } else {
        block.next = process->crt_debug_head;
        block.file = file;
        block.line = line;
        block.type = type;
        block.request = process->crt_debug_request + 1u;
    }
    xxemul_status status = win_crt_fill(process, base + header, clear ? 0u : 0xcdu, size);
    if (status == XXEMUL_STATUS_OK &&
        (!win_crt_debug_header_write(process, base, &block) ||
         !win_store(process, base + header - 4u, 4u, UINT32_C(0xfdfdfdfd)) ||
         !win_store(process, base + header + size, 4u, UINT32_C(0xfdfdfdfd)) ||
         (!ignored && !win_crt_debug_links(process, 0u, block.next, base)))) status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (status != XXEMUL_STATUS_OK) {
        win_allocation_release(process, allocation);
        return status;
    }
    ++process->crt_debug_request;
    allocation->debug_block = ignored ? WIN_CRT_IGNORED : WIN_CRT_TRACKED;
    if (!ignored) win_crt_debug_account(process, 0u, size);
    *result = base + header;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_debug_free(xxemul_windows *process, win_allocation *allocation, uint32_t type,
                                         win_format_buffer *reports)
{
    const uint32_t flags = process->crt_debug_flags ^ WIN_CRT_ALLOC_MEM;
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t header = win_crt_debug_header_size(word);
    win_crt_block_header block;
    if (!allocation) return XXEMUL_STATUS_OK;
    if (!win_crt_debug_header_read(process, allocation->address, &block)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (type == (uint32_t)WIN_CRT_UNKNOWN_BLOCK) type = block.type;
    win_crt_debug_check_periodic(process, reports);
    if (!(flags & WIN_CRT_CHECK_ALWAYS)) (void)win_crt_debug_guards(process, reports, allocation, &block, WIN_CRT_ERROR);
    if (block.type == WIN_CRT_FREE_BLOCK || block.size > allocation->size - header - 4u) return XXEMUL_STATUS_OK;
    const int tracked = allocation->debug_block == WIN_CRT_TRACKED;
    if (tracked && block.type != type && block.type != WIN_CRT_IGNORE_BLOCK &&
        !(block.type == WIN_CRT_INTERNAL_BLOCK && type == WIN_CRT_NORMAL_BLOCK))
        win_crt_debug_trace(process, reports, WIN_CRT_ASSERT, "Assertion failed: block type matches the allocation%s",
                            win_crt_debug_report_mode(process, WIN_CRT_ASSERT) & 1u ? "\r\n" : "\n");
    if (tracked && block.type != WIN_CRT_IGNORE_BLOCK && (flags & WIN_CRT_DELAY_FREE)) {
        xxemul_status status = win_crt_fill(process, allocation->address + header, 0xddu, block.size);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!win_store(process, allocation->address + 3u * word + 4u, 4u, WIN_CRT_FREE_BLOCK)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        if (tracked && !win_crt_debug_links(process, block.previous, block.next, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        xxemul_status status = win_crt_fill(process, allocation->address, 0xddu, allocation->size);
        if (status != XXEMUL_STATUS_OK) return status;
        win_allocation_release(process, allocation);
    }
    if (tracked) process->crt_debug_current -= block.size;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_debug_resize(xxemul_windows *process, win_allocation *allocation, uint64_t size, uint32_t type,
                                          uint64_t file, uint32_t line, int expand, win_format_buffer *reports, uint64_t *result)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint8_t header = win_crt_debug_header_size(word);
    if (!size && !expand) return win_crt_debug_free(process, allocation, type, reports);
    if (size > win_crt_debug_size_limit(word)) return win_crt_errno(process, 12u);
    win_crt_debug_check_periodic(process, reports);
    win_crt_block_header block;
    const uint64_t base = allocation->address;
    if (!win_crt_debug_header_read(process, base, &block)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (block.type == WIN_CRT_FREE_BLOCK || block.size > allocation->size - header - 4u) return win_crt_errno(process, 22u);
    const uint64_t old_size = block.size;
    const uint64_t needed = header + size + 4u;
    const uint64_t rounded = (needed + 15u) & ~UINT64_C(15);
    uint64_t address = base;
    win_allocation *replacement = allocation;
    int grow_tail = 0;
    if (needed > allocation->capacity) {
        grow_tail = base + allocation->capacity == process->heap_cursor && rounded <= process->heap_limit - base;
        if (!grow_tail) {
            if (expand) return win_crt_errno(process, 12u);
            address = win_heap_alloc(process, needed);
            if (!address) return win_crt_errno(process, 12u);
            replacement = win_find_allocation(process, address);
        }
    }
    xxemul_status status = XXEMUL_STATUS_OK;
    if (address != base) status = win_crt_copy(process, address, base, header + old_size);
    if (size > old_size && status == XXEMUL_STATUS_OK)
        status = win_crt_fill(process, address + header + old_size, 0xcdu, size - old_size);
    const int tracked = allocation->debug_block == WIN_CRT_TRACKED;
    if (tracked) {
        block.file = file;
        block.line = line;
        block.request = process->crt_debug_request + 1u;
    }
    block.size = size;
    if (status == XXEMUL_STATUS_OK &&
        (!win_crt_debug_header_write(process, address, &block) ||
         !win_store(process, address + header + size, 4u, UINT32_C(0xfdfdfdfd)))) status = XXEMUL_STATUS_ADDRESS_FAULT;
    if (status == XXEMUL_STATUS_OK && tracked && address != base) {
        if (!win_crt_debug_links(process, block.previous, block.next, 0u)) status = XXEMUL_STATUS_ADDRESS_FAULT;
        else {
            block.previous = 0u;
            block.next = process->crt_debug_head;
            if (!win_crt_debug_header_write(process, address, &block) || !win_crt_debug_links(process, 0u, block.next, address))
                status = XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    if (status != XXEMUL_STATUS_OK) {
        if (replacement != allocation) win_allocation_release(process, replacement);
        return status;
    }
    if (grow_tail) {
        process->heap_cursor = address + rounded;
        allocation->capacity = rounded;
    }
    replacement->size = needed;
    replacement->debug_block = allocation->debug_block;
    if (replacement != allocation) win_allocation_release(process, allocation);
    ++process->crt_debug_request;
    if (tracked) win_crt_debug_account(process, old_size, size);
    *result = address + header;
    return XXEMUL_STATUS_OK;
}

/* Guest _CrtMemState consists entirely of pointer-sized fields. */
enum {
    WIN_CRT_STATE_COUNTS = 1,
    WIN_CRT_STATE_SIZES = WIN_CRT_STATE_COUNTS + WIN_CRT_BLOCK_TYPES,
    WIN_CRT_STATE_PEAK = WIN_CRT_STATE_SIZES + WIN_CRT_BLOCK_TYPES,
    WIN_CRT_STATE_TOTAL, WIN_CRT_STATE_WORDS
};

static int win_crt_debug_state_io(xxemul_windows *process, uint64_t address, uint64_t *state, int write)
{
    const uint8_t word = win_word_size(process->emulator);
    uint8_t bytes[WIN_CRT_STATE_WORDS * 8];
    if (write) {
        for (size_t i = 0u; i < WIN_CRT_STATE_WORDS; ++i) win_crt_debug_put_word(bytes + i * word, word, state[i]);
        return win_write(process, address, bytes, WIN_CRT_STATE_WORDS * word);
    }
    if (!win_read(process, address, bytes, WIN_CRT_STATE_WORDS * word)) return 0;
    for (size_t i = 0u; i < WIN_CRT_STATE_WORDS; ++i) state[i] = win_crt_debug_get_word(bytes + i * word, word);
    return 1;
}

static void win_crt_debug_checkpoint(xxemul_windows *process, uint64_t *state)
{
    state[0] = process->crt_debug_head;
    for (size_t i = 0u; i < process->allocation_count; ++i) {
        const win_allocation *allocation = win_allocation_at(process, i);
        win_crt_block_header block;
        if (!allocation->live || allocation->debug_block != WIN_CRT_TRACKED ||
            !win_crt_debug_header_read(process, allocation->address, &block)) continue;
        const unsigned type = block.type & 0xffffu;
        if (type >= WIN_CRT_BLOCK_TYPES) continue;
        ++state[WIN_CRT_STATE_COUNTS + type];
        state[WIN_CRT_STATE_SIZES + type] += block.size;
    }
    state[WIN_CRT_STATE_PEAK] = process->crt_debug_peak;
    state[WIN_CRT_STATE_TOTAL] = process->crt_debug_total;
}

static int win_crt_debug_leak_type(const xxemul_windows *process, unsigned type)
{
    return type == WIN_CRT_NORMAL_BLOCK || type == WIN_CRT_CLIENT_BLOCK ||
           (type == WIN_CRT_INTERNAL_BLOCK && (process->crt_debug_flags & WIN_CRT_CHECK_INTERNAL));
}

static xxemul_status win_crt_exit_leaks(xxemul_windows *process, uint64_t *target)
{
    if (!(process->crt_debug_flags & WIN_CRT_LEAK_CHECK)) return XXEMUL_STATUS_OK;
    /* Use the public CRT path so report modes, files and hooks all apply. */
    *target = win_resolve(process, "ucrtbased.dll", "_CrtDumpMemoryLeaks");
    return *target ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static void win_crt_debug_dump_leaks(xxemul_windows *process, win_format_buffer *reports, uint64_t *result)
{
    uint64_t state[WIN_CRT_STATE_WORDS] = {0};
    win_crt_debug_checkpoint(process, state);
    *result = state[WIN_CRT_STATE_COUNTS + WIN_CRT_NORMAL_BLOCK] || state[WIN_CRT_STATE_COUNTS + WIN_CRT_CLIENT_BLOCK] ||
              ((process->crt_debug_flags & WIN_CRT_CHECK_INTERNAL) && state[WIN_CRT_STATE_COUNTS + WIN_CRT_INTERNAL_BLOCK]);
    if (!*result || !win_crt_debug_report_enabled(process, WIN_CRT_WARN)) return;
    win_crt_debug_report_append(process, reports, WIN_CRT_WARN, "Detected memory leaks!\n");
    win_crt_debug_report_append(process, reports, WIN_CRT_WARN, "Dumping objects ->\n");
    uint64_t address = state[0];
    const uint8_t word = win_word_size(process->emulator);
    for (size_t i = 0u; address && i < process->allocation_count; ++i) {
        win_crt_block_header block;
        if (!win_crt_debug_header_read(process, address, &block)) break;
        const uint64_t data = address + win_crt_debug_header_size(word);
        const unsigned type = block.type & 0xffffu;
        address = block.next;
        if (!win_crt_debug_leak_type(process, type)) continue;
        if (block.file) {
            char file[WIN_CRT_REPORT_LIMIT];
            const char *path = win_guest_text(process, block.file, file, sizeof(file), 0) ? file : "#File Error#";
            win_crt_debug_trace(process, reports, WIN_CRT_WARN, "%s(%d) : ", path, (int32_t)block.line);
        }
        win_crt_debug_trace(process, reports, WIN_CRT_WARN, "{%d} ", (int32_t)block.request);
        if (type == WIN_CRT_NORMAL_BLOCK)
            win_crt_debug_trace(process, reports, WIN_CRT_WARN, "normal block at 0x%0*llX, %llu bytes long.\n",
                                2 * word, (unsigned long long)data, (unsigned long long)block.size);
        else
            win_crt_debug_trace(process, reports, WIN_CRT_WARN, "%s block at 0x%0*llX, subtype %x, %llu bytes long.\n",
                                type == WIN_CRT_CLIENT_BLOCK ? "client" : "crt", 2 * word, (unsigned long long)data,
                                block.type >> 16u, (unsigned long long)block.size);
        const size_t length = block.size < 16u ? (size_t)block.size : 16u;
        uint8_t bytes[16];
        if (length && win_read(process, data, bytes, length)) {
            char printable[17], hex[49];
            for (size_t j = 0u; j < length; ++j) {
                printable[j] = bytes[j] >= 32u && bytes[j] < 127u ? (char)bytes[j] : ' ';
                (void)snprintf(hex + j * 3u, sizeof(hex) - j * 3u, "%02X ", (unsigned)bytes[j]);
            }
            printable[length] = '\0';
            win_crt_debug_trace(process, reports, WIN_CRT_WARN, " Data: <%s> %s\n", printable, hex);
        }
    }
    win_crt_debug_report_append(process, reports, WIN_CRT_WARN, "Object dump complete.\n");
}

static long long win_crt_debug_signed_word(uint64_t value, uint8_t word)
{
    if (word == 4u) return (int32_t)value;
    return value <= INT64_MAX ? (long long)value : -(long long)(UINT64_MAX - value) - 1;
}

static xxemul_status win_crt_debug_memory(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    const uint8_t word = win_word_size(process->emulator);
    if (!arg[0] || (!strcmp(name, "_CrtMemDifference") && (!arg[1] || !arg[2])))
        return win_crt_invalid_errno(process, "ucrtbased.dll", 22u);
    uint64_t state[WIN_CRT_STATE_WORDS] = {0};
    if (!strcmp(name, "_CrtMemCheckpoint")) {
        win_crt_debug_checkpoint(process, state);
    } else if (!strcmp(name, "_CrtMemDifference")) {
        uint64_t old[WIN_CRT_STATE_WORDS], current[WIN_CRT_STATE_WORDS];
        if (!win_crt_debug_state_io(process, arg[1], old, 0) || !win_crt_debug_state_io(process, arg[2], current, 0))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        for (size_t i = 1u; i < WIN_CRT_STATE_WORDS; ++i) state[i] = current[i] - old[i];
        for (unsigned type = 1u; type < WIN_CRT_BLOCK_TYPES; ++type) {
            if (type == WIN_CRT_INTERNAL_BLOCK && !(process->crt_debug_flags & WIN_CRT_CHECK_INTERNAL)) continue;
            if (state[WIN_CRT_STATE_COUNTS + type] || state[WIN_CRT_STATE_SIZES + type]) *result = 1u;
        }
    } else {
        win_format_buffer reports = {0};
        if (!win_crt_debug_state_io(process, arg[0], state, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (unsigned type = 0u; type < WIN_CRT_BLOCK_TYPES; ++type)
            win_crt_debug_trace(process, &reports, WIN_CRT_WARN, "%lld bytes in %lld %s Blocks.\n",
                                win_crt_debug_signed_word(state[WIN_CRT_STATE_SIZES + type], word),
                                win_crt_debug_signed_word(state[WIN_CRT_STATE_COUNTS + type], word), win_crt_block_names[type]);
        win_crt_debug_trace(process, &reports, WIN_CRT_WARN, "Largest number used: %lld bytes.\n",
                            win_crt_debug_signed_word(state[WIN_CRT_STATE_PEAK], word));
        win_crt_debug_trace(process, &reports, WIN_CRT_WARN, "Total allocations: %lld bytes.\n",
                            win_crt_debug_signed_word(state[WIN_CRT_STATE_TOTAL], word));
        return win_crt_debug_reports(process, &reports, 1, result);
    }
    return win_crt_debug_state_io(process, arg[0], state, 1) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_crt_debug_pointer(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    if (!strcmp(name, "_CrtIsValidPointer")) {
        *result = arg[0] != 0u;
        return XXEMUL_STATUS_OK;
    }
    const win_allocation *allocation = win_crt_debug_find(process, arg[0]);
    if (!strcmp(name, "_CrtIsValidHeapPointer")) {
        *result = allocation != NULL;
        return XXEMUL_STATUS_OK;
    }
    win_crt_block_header block = {0};
    const int read = allocation && win_crt_debug_header_read(process, allocation->address, &block);
    if (!strcmp(name, "_CrtReportBlockType")) {
        *result = read ? block.type : UINT32_MAX;
        return XXEMUL_STATUS_OK;
    }
    const int matches = read && allocation->debug_block && win_crt_debug_block_valid(block.type) &&
                        block.size == (uint32_t)arg[1] && (int32_t)block.request <= (int32_t)(process->crt_debug_request + 1u);
    if ((arg[2] && !win_store(process, arg[2], 4u, matches ? block.request : 0u)) ||
        (arg[3] && !win_store(process, arg[3], win_word_size(process->emulator), matches ? block.file : 0u)) ||
        (arg[4] && !win_store(process, arg[4], 4u, matches ? block.line : 0u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = (uint64_t)matches;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_debug_control(xxemul_windows *process, const char *name, const uint64_t *arg, uint64_t *result)
{
    const unsigned type = (unsigned)arg[0];
    if (!strcmp(name, "_CrtDbgReport") || !strcmp(name, "_CrtDbgReportW"))
        return win_crt_debug_report(process, arg, win_suffix(name, "W"), result);
    if (!strcmp(name, "_CrtSetReportMode")) {
        const uint32_t mode = (uint32_t)arg[1];
        if (type > WIN_CRT_ASSERT || (mode != UINT32_MAX && mode > 7u)) {
            *result = UINT32_MAX;
            return win_crt_invalid_errno(process, "ucrtbased.dll", 22u);
        }
        *result = win_crt_debug_report_mode(process, type);
        if (mode != UINT32_MAX) {
            process->crt_report_mode[type] = (uint8_t)mode;
            process->crt_report_mode_set |= (uint8_t)(1u << type);
        }
    } else if (!strcmp(name, "_CrtSetReportFile")) {
        if (type > WIN_CRT_ASSERT) {
            *result = UINT64_MAX - 1u;
            return win_crt_invalid_errno(process, "ucrtbased.dll", 22u);
        }
        *result = process->crt_report_file_set & (1u << type) ? process->crt_report_file[type] : UINT64_MAX;
        const uint64_t file = arg[1];
        const uint64_t mask = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
        if (file != mask - 5u) {
            process->crt_report_file[type] = file == mask - 3u ? 0x11u : file == mask - 4u ? 0x12u : file == mask ? UINT64_MAX : file;
            process->crt_report_file_set |= (uint8_t)(1u << type);
        }
    } else if (!strcmp(name, "_CrtSetReportHook")) {
        *result = process->crt_report_hook;
        process->crt_report_hook = arg[0];
    } else if (!strcmp(name, "_CrtSetDbgFlag")) {
        *result = process->crt_debug_flags ^ WIN_CRT_ALLOC_MEM;
        if (type != UINT32_MAX) {
            const uint32_t valid = WIN_CRT_ALLOC_MEM | WIN_CRT_DELAY_FREE | WIN_CRT_CHECK_ALWAYS | WIN_CRT_CHECK_INTERNAL | WIN_CRT_LEAK_CHECK;
            if (type & (0xffffu & ~valid)) return win_crt_invalid_errno(process, "ucrtbased.dll", 22u);
            process->crt_debug_flags = type ^ WIN_CRT_ALLOC_MEM;
            process->crt_debug_check_count = 0u;
        }
    } else if (!strcmp(name, "_CrtDumpMemoryLeaks") || !strcmp(name, "_CrtCheckMemory")) {
        win_format_buffer reports = {0};
        if (name[4] == 'D') win_crt_debug_dump_leaks(process, &reports, result);
        else *result = (uint64_t)win_crt_debug_check(process, &reports);
        return win_crt_debug_reports(process, &reports, 1, result);
    } else if (!strcmp(name, "_CrtMemCheckpoint") || !strcmp(name, "_CrtMemDifference") || !strcmp(name, "_CrtMemDumpStatistics")) {
        return win_crt_debug_memory(process, name, arg, result);
    } else if (!strcmp(name, "_CrtIsValidHeapPointer") || !strcmp(name, "_CrtIsValidPointer") ||
               !strcmp(name, "_CrtIsMemoryBlock") || !strcmp(name, "_CrtReportBlockType")) {
        return win_crt_debug_pointer(process, name, arg, result);
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return XXEMUL_STATUS_OK;
}
