/* SPDX-License-Identifier: MIT */
/* OS/2 anonymous pipes share their byte stream across duplicated endpoints.
 * Named queues carry a sender and a guest pointer, not a copy of the message. */
static unsigned os2_create_pipe(xxemul_os2 *process, const uint32_t *args)
{
    uint8_t *reader = os2_memory(process, args[0], 4u);
    uint8_t *writer = os2_memory(process, args[1], 4u);
    unsigned handles[2], slots[2], count = 0u;
    if (!reader || !writer) return OS2_INVALID_ADDRESS;
    for (unsigned i = 0; i < process->handle_limit && count < 2u; ++i)
        if (!process->handles[i]) handles[count++] = i;
    if (count < 2u) return OS2_TOO_MANY_OPEN_FILES;
    count = 0u;
    for (unsigned i = 0; i < OS2_HANDLE_COUNT && count < 2u; ++i)
        if (!process->files[i].references) slots[count++] = i;
    if (count < 2u) return OS2_TOO_MANY_OPEN_FILES;

    uint32_t capacity = args[2] ? args[2] : 4096u;
    if (capacity > 65535u) return OS2_INVALID_PARAMETER;
    os2_pipe *pipe = calloc(1u, sizeof(*pipe) + capacity);
    if (!pipe) return OS2_NOT_ENOUGH_MEMORY;
    pipe->capacity = capacity;
    for (unsigned i = 0; i < 2u; ++i) {
        process->files[slots[i]] = (os2_file){.references = 1u, .access = i, .stream = -1, .comm_port = -1, .pipe = pipe};
        process->handles[handles[i]] = (uint8_t)(slots[i] + 1u);
    }
    os2_put32(reader, handles[0]);
    os2_put32(writer, handles[1]);
    return OS2_OK;
}

static unsigned os2_pipe_io(os2_pipe *pipe, int writing, uint8_t *buffer, uint32_t bytes, uint8_t *actual)
{
    os2_put32(actual, 0u);
    if (!bytes) return OS2_OK;
    if (writing && pipe->closed[0]) return 109u; /* ERROR_BROKEN_PIPE */
    uint32_t available = writing ? pipe->capacity - pipe->used : pipe->used;
    if (!available) return !writing && pipe->closed[1] ? OS2_OK : 232u;
    if (bytes > available) bytes = available;
    uint32_t first = writing ? (pipe->head + pipe->used) % pipe->capacity : pipe->head;
    uint32_t span = pipe->capacity - first;
    if (span > bytes) span = bytes;
    if (writing) {
        memcpy(pipe->data + first, buffer, span);
        memcpy(pipe->data, buffer + span, bytes - span);
        pipe->used += bytes;
    } else {
        memcpy(buffer, pipe->data + first, span);
        memcpy(buffer + span, pipe->data, bytes - span);
        pipe->head = (pipe->head + bytes) % pipe->capacity;
        pipe->used -= bytes;
    }
    os2_put32(actual, bytes);
    return OS2_OK;
}

static unsigned os2_queue_call(xxemul_os2 *process, unsigned ordinal, const uint32_t *args)
{
    if (ordinal == 15u || ordinal == 16u) {
        int create = ordinal == 16u;
        uint8_t *output = os2_memory(process, args[0], 4u);
        uint8_t *handle = create ? output : os2_memory(process, args[1], 4u);
        const char *name = os2_string(process, args[2], OS2_PATH_MAX);
        if (!name || !output || !handle) return OS2_INVALID_ADDRESS;
        if (strlen(name) <= 8u || !os2_equal_n(name, "\\QUEUES\\", 8u)) return 335u;
        if (create && ((args[1] & ~7u) || (args[1] & 3u) == 3u)) return 336u;
        os2_queue *empty = NULL;
        for (size_t i = 0; i < OS2_QUEUE_COUNT; ++i) {
            os2_queue *q = &process->queues[i];
            if (!q->references) {
                if (!empty) empty = q;
            } else if (os2_equal(q->name, name)) {
                if (create) return 332u;
                if (q->references == UINT32_MAX) return 334u;
                ++q->references;
                os2_put32(output, 1u);
                os2_put32(handle, OS2_QUEUE_BASE + (uint32_t)i);
                return OS2_OK;
            }
        }
        if (!create) return 343u;
        if (!empty) return 334u;
        memcpy(empty->name, name, strlen(name) + 1u);
        empty->references = 1u;
        empty->order = args[1] & 3u;
        os2_put32(handle, OS2_QUEUE_BASE + (uint32_t)(empty - process->queues));
        return OS2_OK;
    }
    unsigned index = args[0] - OS2_QUEUE_BASE;
    if (index >= OS2_QUEUE_COUNT || !process->queues[index].references) return 337u;
    os2_queue *q = &process->queues[index];
    if (ordinal == 11u) {
        if (!--q->references) memset(q, 0, sizeof(*q));
    } else if (ordinal == 10u) {
        q->count = 0u;
    } else if (ordinal == 12u) {
        uint8_t *out = os2_memory(process, args[1], 4u);
        if (!out) return OS2_INVALID_ADDRESS;
        os2_put32(out, q->count);
    } else if (ordinal == 14u) {
        if (q->count == OS2_QUEUE_LIMIT) return 334u;
        if (args[4] > 15u) return 336u;
        unsigned at = q->order == 1u ? 0u : q->count;
        if (q->order == 2u)
            while (at && q->items[at - 1u].priority < args[4]) --at;
        memmove(&q->items[at + 1u], &q->items[at], (q->count - at) * sizeof(*q->items));
        if (!++q->serial) ++q->serial;
        q->items[at] = (os2_message){q->serial, args[1], args[2], args[3], args[4]};
        ++q->count;
        if (q->event) {
            os2_post_event_handle(process, q->event);
            q->event = 0u;
        }
    } else {
        int peek = ordinal == 13u;
        uint8_t *request = os2_memory(process, args[1], 8u);
        uint8_t *length = os2_memory(process, args[2], 4u);
        uint8_t *data = os2_memory(process, args[3], 4u);
        uint8_t *element = peek ? os2_memory(process, args[4], 4u) : NULL;
        uint8_t *priority = os2_memory(process, args[6], 1u);
        if (!request || !length || !data || !priority || (peek && !element)) return OS2_INVALID_ADDRESS;
        if (args[5] > 1u) return 433u;
        if (!q->count) {
            if (args[7]) q->event = args[7];
            return 342u;
        }
        uint32_t id = peek ? os2_get32(element) : args[4];
        unsigned at = 0u;
        if (id) {
            while (at < q->count && q->items[at].serial != id) ++at;
            if (at == q->count) return 333u;
            if (peek && ++at == q->count) return 340u;
        }
        os2_message *item = &q->items[at];
        os2_put32(request, 1u);
        os2_put32(request + 4u, item->request);
        os2_put32(length, item->size);
        os2_put32(data, item->data);
        *priority = (uint8_t)item->priority;
        if (peek) os2_put32(element, item->serial);
        else memmove(item, item + 1, (--q->count - at) * sizeof(*item));
    }
    return OS2_OK;
}
