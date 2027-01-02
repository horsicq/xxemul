/* Text translation is a property of the CRT descriptor. Win32 handle calls
 * keep seeing the bytes in the file. */
#define WIN_CRT_O_TEXT 0x4000u
#define WIN_CRT_O_BINARY 0x8000u

static uint64_t win_crt_fmode_address(const xxemul_windows *process)
{
    return process->runtime_base + WIN_CRT_DATA_OFFSET + 28u;
}

static int win_crt_console_channel(xxemul_windows *process, size_t fd)
{
    const uint64_t handle = win_crt_handle(process, fd);
    return handle == 0x11u ? 1 : handle == 0x12u ? 2 : 0;
}

/* A console opened by name while the standard output is redirected. */
static int win_crt_console_object(xxemul_windows *process, size_t fd)
{
    return win_console_object(process, win_crt_handle(process, fd)) == WIN_CONSOLE_OBJECT_OUTPUT;
}

/* The pipe behind a descriptor, or NULL. */
static win_handle *win_crt_pipe(xxemul_windows *process, uint64_t fd)
{
    win_handle *entry = win_handle_at(process, win_crt_handle(process, fd));
    return entry && entry->kind == WIN_HANDLE_PIPE && process->emulator->arch == XXEMUL_ARCH_X86 ? entry : NULL;
}

static xxemul_status win_crt_pipe_read(xxemul_windows *process, size_t fd, uint8_t *bytes, size_t size, size_t *count)
{
    win_handle *entry = win_crt_pipe(process, fd);
    win_pipe *pipe = win_pipe_at(process, entry);
    *count = 0u;
    if (!pipe || entry->pipe_write) return XXEMUL_STATUS_IO_ERROR;
    if (win_pipe_pending(process, entry, 0)) {
        process->crt_wait = WIN_CRT_WAIT_INPUT;
        process->crt_wait_handle = win_crt_handle(process, fd);
        return XXEMUL_STATUS_INPUT_REQUIRED;
    }
    while (*count < size && pipe->count) {
        bytes[(*count)++] = pipe->bytes[pipe->head];
        pipe->head = (pipe->head + 1u) % WIN_PIPE_CAPACITY;
        --pipe->count;
    }
    win_pipe_taken(pipe);
    return XXEMUL_STATUS_OK;
}

static int64_t win_crt_pipe_write(xxemul_windows *process, size_t fd, const uint8_t *bytes, size_t size)
{
    win_handle *entry = win_crt_pipe(process, fd);
    win_pipe *pipe = win_pipe_at(process, entry);
    size_t done = 0u;
    if (!pipe || !entry->pipe_write || !pipe->readers) return -1;
    while (done < size) {
        if (pipe->count == WIN_PIPE_CAPACITY || pipe->extra) {
            if (win_pipe_shared(process) && win_pipe_overflow(process, pipe, win_crt_handle(process, fd), bytes + done, size - done)) return (int64_t)size;
            /* One call can hold more than the pipe. A child that reads makes room. */
            if (!win_children_runnable(process) || win_children_pump(process, 0x1000u) != XXEMUL_STATUS_OK || !pipe->readers) break;
            continue;
        }
        pipe->bytes[(pipe->head + pipe->count++) % WIN_PIPE_CAPACITY] = bytes[done++];
    }
    if (win_pipe_full(process, entry, WIN_PIPE_CAPACITY / 2u)) {
        process->crt_wait = WIN_CRT_WAIT_ROOM;
        process->crt_wait_handle = win_crt_handle(process, fd);
    }
    return (int64_t)done;
}

static void win_crt_fd_mode(xxemul_windows *process, size_t fd, uint32_t mode, int append)
{
    uint64_t default_mode = WIN_CRT_O_TEXT;
    if (!mode) (void)win_load(process, win_crt_fmode_address(process), 4u, &default_mode);
    free(process->crt_file_state[fd].scan_input);
    free(process->crt_file_state[fd].large);
    /* A FILE keeps its unwritten text when its descriptor gets another file. */
    const win_crt_file_state previous = process->crt_file_state[fd];
    process->crt_file_state[fd] = (win_crt_file_state){
        .binary = (uint8_t)((mode ? mode : default_mode) == WIN_CRT_O_BINARY), .append = (uint8_t)append,
        .out = previous.out, .out_size = previous.out_size, .out_used = previous.out_used,
        .out_capacity = previous.out_capacity, .out_guest = previous.out_guest
    };
    process->crt_fd_eof[fd] = 0u;
    process->crt_fd_pushback[fd] = 0u;
}

static int win_crt_stdin_pipe(xxemul_windows *process)
{
    return win_input_kind(process) != 0u;
}

/* Collect one complete read of a file whose size is known. */
static xxemul_status win_input_collect(xxemul_windows *process, size_t size)
{
    xxemul_windows *owner = win_input_owner(process);
    xxemul *emulator = owner->emulator;
    const size_t capacity = sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]);
    const uint64_t remaining = win_input_remaining(process);
    if (size > remaining) size = (size_t)remaining;
    if (owner->stdin_unread && size) --size;
    if (owner->stdin_ahead_next == owner->stdin_ahead_size) owner->stdin_ahead_next = owner->stdin_ahead_size = 0u;
    if (size > owner->stdin_ahead_capacity - owner->stdin_ahead_next) {
        uint8_t *data = malloc(size);
        if (!data) return XXEMUL_STATUS_OUT_OF_MEMORY;
        const size_t held = owner->stdin_ahead_size - owner->stdin_ahead_next;
        if (held) memcpy(data, owner->stdin_ahead + owner->stdin_ahead_next, held);
        free(owner->stdin_ahead);
        owner->stdin_ahead = data;
        owner->stdin_ahead_capacity = size;
        owner->stdin_ahead_next = 0u;
        owner->stdin_ahead_size = held;
    }
    while (owner->stdin_ahead_size - owner->stdin_ahead_next < size) {
        if (!emulator->key_count) return emulator->console_mode == XXEMUL_CONSOLE_ENDED ? XXEMUL_STATUS_OK : win_input_wait(process);
        const uint16_t key = emulator->key_queue[emulator->key_head];
        emulator->key_head = (uint8_t)((emulator->key_head + 1u) % capacity);
        --emulator->key_count;
        if (!key || (uint8_t)key) owner->stdin_ahead[owner->stdin_ahead_size++] = (uint8_t)key;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_input_raw(xxemul_windows *process, size_t fd, uint8_t *bytes, size_t size, size_t *count)
{
    xxemul_windows *owner = win_input_owner(process);
    xxemul *emulator = owner->emulator;
    const int binary = process->crt_file_state[fd].binary;
    *count = 0u;
    if (!size) return XXEMUL_STATUS_OK;

    if (win_crt_stdin_pipe(process) && !emulator->console_size) {
        const size_t capacity = sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]);
        emulator->console_used = 1u;
        if (emulator->console_input_sized) {
            const xxemul_status status = win_input_collect(process, size);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        /* ReadFile and low I/O both need the original bytes. Only the CRT
         * text reader translates CRLF and preserves a lone CR. */
        if (owner->stdin_unread) {
            bytes[(*count)++] = (uint8_t)(owner->stdin_unread - 1u);
            owner->stdin_unread = 0;
        }
        while (*count < size && owner->stdin_ahead_next < owner->stdin_ahead_size)
            bytes[(*count)++] = owner->stdin_ahead[owner->stdin_ahead_next++];
        while (*count < size && emulator->key_count) {
            uint16_t key = emulator->key_queue[emulator->key_head];
            emulator->key_head = (uint8_t)((emulator->key_head + 1u) % capacity);
            --emulator->key_count;
            /* Preserve a zero byte, but not a scan-only keyboard event. */
            if (!key || (uint8_t)key) bytes[(*count)++] = (uint8_t)key;
        }
        if (*count && emulator->console_redirected == XXEMUL_CONSOLE_FILE) {
            owner->stdin_position += *count;
            owner->stdin_last = bytes[*count - 1u] + 1u;
        }
        return *count || emulator->console_mode == XXEMUL_CONSOLE_ENDED || emulator->console_input_sized ?
               XXEMUL_STATUS_OK : win_input_wait(process);
    }

    const int raw = !(process->console_input_mode & 2u);
    const int echo = (process->console_input_mode & 4u) &&
                     (emulator->console_mode == XXEMUL_CONSOLE_DEFAULT || xxemul_console_interactive(emulator));
    const int first = !emulator->console_taken;
    xxemul_status status = xxemul_console_read(emulator, bytes, size, binary ? "\r\n" : "\n", raw,
                                               echo ? win_console_echo_line : NULL, process, count);
    if (status == XXEMUL_STATUS_OK && !binary && first && *count && bytes[0] == 26u) {
        emulator->console_ready = 0u;
        emulator->console_size = emulator->console_taken = 0u;
        *count = 0u;
    }
    if (status == XXEMUL_STATUS_INPUT_REQUIRED) return win_input_wait(process);
    return status;
}

static xxemul_status win_crt_read_raw(xxemul_windows *process, size_t fd, xx_io_device *opened,
                                    uint8_t *bytes, size_t size, size_t *count)
{
    if (!size) {
        *count = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (!opened && win_crt_pipe(process, fd)) return win_crt_pipe_read(process, fd, bytes, size, count);
    if (!opened) return win_crt_input_raw(process, fd, bytes, size, count);
    const int64_t got = xx_io_read(opened, bytes, size);
    *count = got > 0 ? (size_t)got : 0u;
    return got < 0 ? XXEMUL_STATUS_IO_ERROR : XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_lowio_read(xxemul_windows *process, size_t fd, xx_io_device *opened,
                                      uint8_t *bytes, size_t size, size_t *count)
{
    win_crt_file_state *file = &process->crt_file_state[fd];
    *count = 0u;
    if (!size || file->dos_eof) return XXEMUL_STATUS_OK;
    /* CONIN$ of a program with redirected input: nobody can type there. */
    if (win_crt_handle(process, fd) != 0x10u && win_console_input_at(process, win_crt_handle(process, fd))) return XXEMUL_STATUS_INPUT_REQUIRED;
    if (opened) {
        const win_handle *entry = win_handle_at(process, win_crt_handle(process, fd));
        if (entry && entry->file_path[0] && !(entry->file_access & 0x80000001u)) return XXEMUL_STATUS_IO_ERROR;
    }
    const int piped = win_crt_pipe(process, fd) != NULL;
    if (!opened && !piped && win_crt_handle(process, fd) != 0x10u) return XXEMUL_STATUS_IO_ERROR;
    if (!opened && !piped && !win_crt_stdin_pipe(process)) return win_crt_input_raw(process, fd, bytes, size, count);

    size_t prefix = 0u, got = 0u;
    if (file->lookahead) {
        bytes[prefix++] = (uint8_t)(file->lookahead - 1u);
        file->lookahead = 0u;
    }
    xxemul_status status = win_crt_read_raw(process, fd, opened, bytes + prefix, size - prefix, &got);
    if (status != XXEMUL_STATUS_OK && !prefix) return status;
    got += prefix;
    if (file->binary) {
        *count = got;
        return XXEMUL_STATUS_OK;
    }

    file->buffer_starts_lf = got && bytes[0] == '\n';
    for (size_t i = 0u; i < got; ++i) {
        const uint8_t ch = bytes[i];
        if (ch == 26u) {
            file->dos_eof = 1u;
            break;
        }
        if (ch != '\r') {
            bytes[(*count)++] = ch;
        } else if (i + 1u < got) {
            if (bytes[i + 1u] == '\n') bytes[(*count)++] = bytes[++i];
            else bytes[(*count)++] = ch;
        } else {
            uint8_t peek;
            size_t peeked;
            status = win_crt_read_raw(process, fd, opened, &peek, 1u, &peeked);
            if (status == XXEMUL_STATUS_INPUT_REQUIRED) {
                file->lookahead = (uint16_t)ch + 1u;
                return *count ? XXEMUL_STATUS_OK : status;
            }
            if (!peeked) bytes[(*count)++] = ch;
            else if (peek == '\n' && (!opened || !*count)) bytes[(*count)++] = peek;
            else {
                /* If the buffer already contains text, a seekable read leaves
                 * a newline straddling this boundary for the next read. */
                if (opened) {
                    if (xx_io_seek64(opened, -1, SEEK_CUR) != 0) return XXEMUL_STATUS_IO_ERROR;
                } else file->lookahead = (uint16_t)peek + 1u;
                if (peek != '\n') bytes[(*count)++] = ch;
            }
        }
    }
    return XXEMUL_STATUS_OK;
}

static int64_t win_crt_write_raw(xxemul_windows *process, size_t fd, int channel, win_handle *entry, xx_io_device *opened,
                                 const uint8_t *bytes, size_t size)
{
    if (!channel && win_crt_console_object(process, fd)) {
        win_console_put_bytes(process, win_crt_handle(process, fd), bytes, size);
        return (int64_t)size;
    }
    if (!channel && !opened) return win_crt_pipe_write(process, fd, bytes, size);
    if (!channel) return win_scratch_io_write(process, opened, entry->file_path, bytes, size);
    if (!xxemul_emit_output(process->emulator, channel, bytes, size)) {
        if (process->emulator->output_callback == NULL)
            return (int64_t)fwrite(bytes, 1u, size, channel == 1 ? stdout : stderr);
        for (size_t i = 0u; i < size; ++i)
            process->emulator->output_callback(process->emulator->output_context, bytes[i]);
    }
    return (int64_t)size;
}

static int64_t win_crt_write_bytes(xxemul_windows *process, size_t fd, const uint8_t *bytes, size_t size)
{
    const uint64_t handle = win_crt_handle(process, fd);
    win_handle *entry = win_handle_at(process, handle);
    xx_io_device *opened = win_handle_io(process, handle);
    const win_crt_file_state *file = &process->crt_file_state[fd];
    const int channel = win_crt_console_channel(process, fd);
    if (!channel && !opened && !win_crt_pipe(process, fd) && !win_crt_console_object(process, fd)) return -1;
    if (!size) return 0;
    if (opened && file->append && !(entry->flags & WIN_FILE_NULL_DEVICE) && xx_io_seek64(opened, 0, SEEK_END) != 0)
        return -1;

    /* Redirected output also receives physical bytes. Keep the CRT return
     * value in source bytes, before expanding a text descriptor's LFs. */
    if (file->binary || (channel && !memchr(bytes, '\n', size)))
        return win_crt_write_raw(process, fd, channel, entry, opened, bytes, size);
    size_t written = 0u;
    uint8_t chunk[4096];
    while (written < size) {
        size_t used = 0u, next = written;
        while (next < size && used < sizeof(chunk) - 1u) {
            if (bytes[next] == '\n') chunk[used++] = '\r';
            chunk[used++] = bytes[next++];
        }
        const int64_t count = win_crt_write_raw(process, fd, channel, entry, opened, chunk, used);
        if (count < 0) return written ? (int64_t)written : -1;
        if ((size_t)count != used) {
            size_t offset = 0u;
            while (written < next && offset < (size_t)count) {
                offset += bytes[written] == '\n' ? 2u : 1u;
                if (offset > (size_t)count) break;
                ++written;
            }
            break;
        }
        written = next;
    }
    return (int64_t)written;
}

static int64_t win_crt_write_file(xxemul_windows *process, size_t fd, const uint8_t *bytes, size_t size)
{
    if (fd >= WIN_MAX_CRT_FDS) return -1;
    const int64_t written = win_crt_write_bytes(process, fd, bytes, size);
    if (written < 0 || (uint64_t)written < size) process->crt_file_state[fd].error = 1u;
    return written;
}

/* Output of a FILE of the C runtime DLL. Windows keeps the text in a buffer until
 * the buffer is full, the stream is flushed or the process exits normally.
 * Only a console and stderr get every call at once. */
static int win_crt_out_buffered(xxemul_windows *process, size_t fd)
{
    if (fd >= WIN_MAX_CRT_FDS) return 0;
    const win_crt_file_state *file = &process->crt_file_state[fd];
    const uint64_t handle = win_crt_handle(process, fd);
    const win_handle *entry = win_handle_at(process, handle);
    const int channel = win_crt_console_channel(process, fd);
    if (file->out_size == 1u) return 0;
    if (!file->out_size && (fd == 2u || (fd == 1u && win_standard_stream(process, handle) == WIN_STREAM_CONSOLE_OUT))) return 0;
    if (channel) return process->emulator->output_kind[channel - 1] != XXEMUL_OUTPUT_DEVICE;
    if (win_crt_pipe(process, fd) || win_crt_console_object(process, fd)) return 1;
    return entry && win_handle_io(process, handle) && !(entry->flags & WIN_FILE_NULL_DEVICE) &&
           (entry->file_access & 0x50000006u);
}

static size_t win_crt_out_capacity(xxemul_windows *process, size_t fd)
{
    const size_t capacity = process->crt_file_state[fd].out_size ? process->crt_file_state[fd].out_size : WIN_CRT_OUT_BUFFER;
    /* A flush must fit in the half of a pipe that win_crt_pipe_write leaves free,
     * also when every byte is a line feed. */
    return capacity > WIN_PIPE_CAPACITY / 4u && win_crt_pipe(process, fd) ? WIN_PIPE_CAPACITY / 4u : capacity;
}

static int win_crt_out_flush(xxemul_windows *process, size_t fd)
{
    if (fd >= WIN_MAX_CRT_FDS) return 1;
    win_crt_file_state *file = &process->crt_file_state[fd];
    const size_t used = file->out_used;
    if (!used) return 1;
    file->out_used = 0u;
    --process->crt_out_pending;
    /* The program can change its own buffer before it is written. */
    if (file->out_guest) (void)win_read(process, file->out_guest, file->out, used);
    return win_crt_write_file(process, fd, file->out, used) == (int64_t)used;
}

static int win_crt_out_flush_all(xxemul_windows *process)
{
    int flushed = 1;
    for (size_t fd = 0u; fd < WIN_MAX_CRT_FDS && process->crt_out_pending; ++fd)
        if (!win_crt_out_flush(process, fd)) flushed = 0;
    return flushed;
}

/* Forget the buffer and its text. */
static void win_crt_out_reset(xxemul_windows *process, size_t fd)
{
    win_crt_file_state *file = &process->crt_file_state[fd];
    if (file->out_used) --process->crt_out_pending;
    free(file->out);
    file->out = NULL;
    file->out_size = file->out_used = file->out_capacity = 0u;
    file->out_guest = 0u;
}

static void win_crt_out_resize(xxemul_windows *process, size_t fd, uint32_t size, uint64_t guest)
{
    if (fd >= WIN_MAX_CRT_FDS) return;
    (void)win_crt_out_flush(process, fd);
    win_crt_out_reset(process, fd);
    process->crt_file_state[fd].out_size = size;
    process->crt_file_state[fd].out_guest = guest;
}

/* The bytes in the buffer as they will be written. */
static uint32_t win_crt_out_length(xxemul_windows *process, size_t fd)
{
    const win_crt_file_state *file = &process->crt_file_state[fd];
    uint32_t length = file->out_used;
    if (!file->binary)
        for (uint32_t i = 0u; i < file->out_used; ++i) length += file->out[i] == '\n';
    return length;
}

static uint8_t *win_crt_in_buffer(win_crt_file_state *file)
{
    return file->large ? file->large : file->input;
}

/* fwrite passes whole blocks by an empty buffer; functions that print single
 * characters always fill the buffer first. */
static int64_t win_crt_stream_write(xxemul_windows *process, size_t fd, const uint8_t *bytes, size_t size, int characters)
{
    size_t done = 0u;
    if (fd < WIN_MAX_CRT_FDS && process->crt_file_state[fd].reading && size) {
        /* Without fseek the library writes into the characters it read ahead, which
         * never reach the file. Once they are used up only the end of the file lets
         * a stream write. */
        win_crt_file_state *input = &process->crt_file_state[fd];
        if (input->next < input->count) {
            if (!characters) return 0;
            while (done < size && input->next < input->count) win_crt_in_buffer(input)[input->next++] = bytes[done++];
            if (done == size) return (int64_t)size;
        }
        if (!process->crt_fd_eof[fd]) {
            input->error = 1u;
            return done ? (int64_t)done : -1;
        }
        process->crt_fd_eof[fd] = 0u;
        input->reading = 0u;
        input->next = input->count = 0u;
    }
    if (!win_crt_out_buffered(process, fd))
        return win_crt_out_flush(process, fd) ? win_crt_write_file(process, fd, bytes, size) : -1;
    win_crt_file_state *file = &process->crt_file_state[fd];
    size_t capacity = win_crt_out_capacity(process, fd);
    if (file->out_capacity < capacity) {
        uint8_t *buffer = (uint8_t *)realloc(file->out, capacity);
        if (!buffer) return win_crt_out_flush(process, fd) ? win_crt_write_file(process, fd, bytes, size) : -1;
        file->out = buffer;
        file->out_capacity = (uint32_t)capacity;
    }
    while (done < size) {
        size_t room = file->out_used < capacity ? capacity - file->out_used : 0u, chunk = size - done;
        if (!room) {
            if (!win_crt_out_flush(process, fd)) return done ? (int64_t)done : -1;
            room = capacity;
        }
        if (!characters && !file->out_used && chunk >= capacity) {
            chunk -= chunk % capacity;
            const int64_t written = win_crt_write_file(process, fd, bytes + done, chunk);
            if (written != (int64_t)chunk) return written > 0 ? (int64_t)done + written : done ? (int64_t)done : -1;
        } else {
            if (chunk > room) chunk = room;
            memcpy(file->out + file->out_used, bytes + done, chunk);
            if (file->out_guest && !win_write(process, file->out_guest + file->out_used, bytes + done, chunk)) file->out_guest = 0u;
            if (!file->out_used) {
                ++process->crt_out_pending;
                /* The position of an appending stream is the end of the file. */
                if (file->append) (void)win_file_seek(process, win_crt_handle(process, fd), 0, SEEK_END);
            }
            file->out_used += (uint32_t)chunk;
        }
        done += chunk;
    }
    return (int64_t)size;
}

static uint32_t win_crt_in_size(const win_crt_file_state *file)
{
    if (file->out_size) return file->out_size == 1u ? 2u : file->out_size; /* setvbuf */
    return file->in_small ? 512u : WIN_CRT_READ_BUFFER;
}

static int64_t win_crt_stream_position(xxemul_windows *process, size_t fd)
{
    const uint64_t handle = win_crt_handle(process, fd);
    const win_crt_file_state *file = &process->crt_file_state[fd];
    const uint8_t *input = file->large ? file->large : file->input;
    int64_t position = win_file_seek(process, handle, 0, SEEK_CUR);
    if (position < 0) return position;
    if (file->next < file->count) {
        int64_t span = file->count;
        int64_t consumed = file->next;
        if (!file->binary) {
            for (size_t i = 0u; i < file->next; ++i) consumed += input[i] == '\n';
            if (position == win_file_length(process, handle)) {
                /* At physical EOF MSVC counts each buffered LF as a CRLF,
                 * including a bare LF and the omitted DOS EOF byte. */
                for (size_t i = 0u; i < file->count; ++i) span += input[i] == '\n';
                span += file->buffer_ctrl_z;
            } else {
                const int library = !file->out_size;
                span = (library && file->count <= 512u ? 512 : (int64_t)win_crt_in_size(file)) + file->buffer_starts_lf;
            }
        }
        position += consumed - span;
    }
    for (size_t i = file->scan_begin; i < file->scan_end; ++i)
        position -= !file->binary && file->scan_input[i] == '\n' ? 2 : 1;
    if (process->crt_fd_pushback[fd]) position -= !file->binary && process->crt_fd_pushback[fd] == '\n' + 1u ? 2 : 1;
    if (file->lookahead) --position;
    if (position >= 0) position += win_crt_out_length(process, fd);
    return position < 0 ? 0 : position;
}

static void win_crt_reposition(xxemul_windows *process, size_t fd)
{
    win_crt_file_state *file = &process->crt_file_state[fd];
    file->next = file->count = file->lookahead = 0u;
    file->dos_eof = file->reading = 0u;
    file->scan_ip = 0u;
    file->scan_begin = file->scan_end = 0u;
    process->crt_fd_eof[fd] = 0u;
    process->crt_fd_pushback[fd] = 0u;
}

/* A read-only binary stream of the UCRT moves inside its buffer. */
static int win_crt_seek_buffered(xxemul_windows *process, size_t fd, int64_t target)
{
    const win_handle *entry = win_handle_at(process, win_crt_handle(process, fd));
    win_crt_file_state *file = &process->crt_file_state[fd];
    if (!entry || !entry->io || !file->binary || (entry->file_access & 0x50000006u) || file->next >= file->count) return 0;
    const int64_t end = win_file_seek(process, win_crt_handle(process, fd), 0, SEEK_CUR);
    const int64_t begin = end - (int64_t)file->count;
    if (end < 0 || target < begin || target > end) return 0;
    file->next = (uint32_t)(target - begin);
    file->scan_ip = 0u;
    file->scan_begin = file->scan_end = 0u;
    process->crt_fd_eof[fd] = 0u;
    process->crt_fd_pushback[fd] = 0u;
    return 1;
}

static void win_crt_seek_small(xxemul_windows *process, size_t fd)
{
    const win_handle *entry = win_handle_at(process, win_crt_handle(process, fd));
    win_crt_file_state *file = &process->crt_file_state[fd];
    if (entry && entry->io && file->in_allocated && !(entry->file_access & 0x50000006u)) file->in_small = 1u;
}

static int win_crt_trim_dos_eof(xxemul_windows *process, size_t fd, uint32_t access)
{
    if (access != 0xc0000000u || process->crt_file_state[fd].binary) return 1;
    const uint64_t handle = win_crt_handle(process, fd);
    xx_io_device *opened = win_handle_io(process, handle);
    if (!opened || (win_handle_at(process, handle)->flags & WIN_FILE_NULL_DEVICE)) return 1;
    const int64_t size = xx_io_size(opened);
    if (size <= 0) return size == 0;
    uint8_t last;
    if (xx_io_seek64(opened, size - 1, SEEK_SET) != 0 || xx_io_read(opened, &last, 1u) != 1) return 0;
    if (last == 26u) {
        const char *path = win_handle_at(process, handle)->file_path;
        const uint64_t before = win_scratch_footprint(process, path);
        if (!win_scratch_resize_allowed(process, opened, size - 1) || xx_io_resize(opened, size - 1) != 0 ||
            !win_scratch_record_change(process, path, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before)) return 0;
    }
    return xx_io_seek64(opened, 0, SEEK_SET) == 0;
}
