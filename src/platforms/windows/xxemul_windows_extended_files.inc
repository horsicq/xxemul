static uint32_t win_hard_link(xxemul_windows *p, const char *new_name, const char *existing)
{
    char from[WIN_HOST_PATH_CAPACITY], to[WIN_HOST_PATH_CAPACITY];
    /* The journal and FAT backends cannot preserve inode identity. */
    const char *relative;
    if (win_scratch_at(p) || win_drive_image(p, existing, &relative) || win_drive_image(p, new_name, &relative)) return 50u;
    if (!win_guest_path(p, existing, from, sizeof(from)) || !win_guest_path(p, new_name, to, sizeof(to)))
        return p->path_error ? p->path_error : 5u;
    if (win_equal(from, p->program_path) || win_equal(to, p->program_path)) return 5u;
    if (!xxemul_host_path_kind(from)) return win_missing_error(from);
#if defined(_WIN32)
    wchar_t source_buffer[MAX_PATH], target_buffer[MAX_PATH];
    wchar_t *source = win_host_native_long(from, source_buffer, MAX_PATH);
    wchar_t *target = source ? win_host_native_long(to, target_buffer, MAX_PATH) : NULL;
    uint32_t error = target && CreateHardLinkW(target, source, NULL) ? 0u : (uint32_t)GetLastError();
    win_host_native_free(target, target_buffer);
    win_host_native_free(source, source_buffer);
    return error;
#else
    char source[2048], target[2048];
    int parent = win_move_parent(p, from, source, sizeof(source));
    if (parent < 0) return win_move_error(errno);
    int directory = win_move_parent(p, to, target, sizeof(target));
    uint32_t error = 0u;
    struct stat status;
    if (directory < 0 || fstatat(parent, source, &status, AT_SYMLINK_NOFOLLOW)) error = win_move_error(errno);
    else if (!S_ISREG(status.st_mode)) error = 5u;
    else if (linkat(parent, source, directory, target, 0)) error = win_move_error(errno);
    if (directory >= 0) close(directory);
    close(parent);
    return error;
#endif
}

static uint32_t win_replace_file(xxemul_windows *p, const char *name, const char *replacement, const char *backup)
{
    uint8_t attributes[36];
    uint32_t error = win_query_file_attributes(p, name, attributes, 0);
    if (error || (attributes[0] & 0x11u)) return error ? error : 5u;
    error = win_query_file_attributes(p, replacement, attributes, 0);
    if (error || (attributes[0] & 0x10u)) return error ? error : 5u;
    if (win_equal(name, replacement)) return 32u;
    if (backup) {
        if (win_equal(backup, name)) return 1176u;
        if (win_equal(backup, replacement)) return 1175u;
        char from[WIN_HOST_PATH_CAPACITY], to[WIN_HOST_PATH_CAPACITY];
        if (!win_guest_path(p, replacement, from, sizeof(from)) || !win_guest_path(p, backup, to, sizeof(to))) return 3u;
        if (win_scratch_same_path(from, to)) return 87u;
        error = win_copy_file(p, name, backup, 0);
        if (error) return error;
    }
    return win_move_file(p, replacement, name, 1u);
}

static uint32_t win_copy_cancelled(xxemul_windows *p, uint64_t address)
{
    uint64_t cancelled = 0u;
    if (address && !win_load(p, address, 4u, &cancelled)) return 998u;
    return cancelled ? 1235u : 0u;
}

static uint32_t win_extended_file_call(xxemul_windows *p, const char *name, const uint64_t *a)
{
    char first[1024], second[1024], backup[1024];
    int wide = win_suffix(name, "W");
    if (win_prefix(name, "ReplaceFile") && (!a[0] || !a[1])) return 87u;
    win_path_read read = win_guest_file_text(p, a[0], first, sizeof(first), wide);
    if (read == WIN_PATH_OK) read = win_guest_file_text(p, a[1], second, sizeof(second), wide);
    if (read != WIN_PATH_OK) return win_path_error(read, 206u);
    if (win_prefix(name, "CreateHardLink")) return win_hard_link(p, first, second);
    if (win_prefix(name, "ReplaceFile")) {
        if (a[4] || a[5] || ((uint32_t)a[3] & ~7u)) return 87u;
        if (a[2] && (read = win_guest_file_text(p, a[2], backup, sizeof(backup), wide)) != WIN_PATH_OK)
            return win_path_error(read, 206u);
        return win_replace_file(p, first, second, a[2] ? backup : NULL);
    }
    if (a[2]) return 50u; /* Progress callbacks enter via the x86/x64 dispatcher. */
    uint32_t error = win_copy_cancelled(p, a[4]);
    return error ? error : win_copy_file(p, first, second, ((uint32_t)a[5] & 1u) != 0u);
}

/* COPYFILE2_EXTENDED_PARAMETERS: size, flags, cancel, routine, context. */
/* COPYFILE2_EXTENDED_PARAMETERS, or the _V2 form of Windows 11 with more flags
 * and options for the transfer, which do not change the copy itself. */
static int win_copy2_size(xxemul_windows *p, uint64_t parameters, uint64_t size)
{
    const uint8_t width = win_word_size(p->emulator);
    uint64_t flags;
    if (size == 8u + 3u * width) return 1;
    return size == (width == 8u ? 112u : 64u) && win_load(p, parameters + 8u + 3u * width, 4u, &flags) && flags <= 3u;
}
/* COPY_FILE_DIRECTORY: a directory with its attributes, without its files. */
static uint32_t win_copy_directory(xxemul_windows *p, const uint64_t *a, int fail_if_exists, int *handled)
{
    char from[1024], to[1024];
    uint8_t source[36], target[36];
    uint64_t made = 0u;
    uint32_t error;
    *handled = 1;
    if (win_guest_file_text(p, a[0], from, sizeof(from), 1) != WIN_PATH_OK || win_guest_file_text(p, a[1], to, sizeof(to), 1) != WIN_PATH_OK) return 206u;
    error = win_query_file_attributes(p, from, source, 0);
    if (error) return error;
    error = win_query_file_attributes(p, to, target, 0);
    if (!error && fail_if_exists) return 80u;
    if (!(source[0] & 0x10u) || (!error && !(target[0] & 0x10u))) { /* a file is on one side */
        *handled = 0;
        return 0u;
    }
    if (error) {
        p->last_error = 0u;
        if (win_change_directory_path(p, to, 0, &made) != XXEMUL_STATUS_OK || !made) return p->last_error ? p->last_error : 5u;
    }
    return 0u;
}
static xxemul_status win_copy_file2(xxemul_windows *p, const uint64_t *a, uint64_t *result)
{
    const uint8_t width = win_word_size(p->emulator);
    uint64_t size = 0u, flags = 0u, cancel = 0u, routine = 0u;
    uint64_t plain[12] = {a[0], a[1]};
    uint32_t error;
    if (a[2]) {
        if (!win_load(p, a[2], 4u, &size)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = UINT32_C(0x80070057);
        if (!win_copy2_size(p, a[2], size)) return XXEMUL_STATUS_OK;
        if (!win_load(p, a[2] + 4u, 4u, &flags) || !win_load(p, a[2] + 8u, width, &cancel) ||
            !win_load(p, a[2] + 8u + width, width, &routine)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (routine && !(flags & 0x80u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* goes through win_copy2_start */
    }
    plain[4] = cancel;
    plain[5] = flags;
    if (flags & 0x80u) {
        int handled;
        error = win_copy_directory(p, a, (flags & 1u) != 0u, &handled);
        if (!handled || routine) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else error = win_extended_file_call(p, "CopyFileExW", plain);
    p->last_error = error;
    *result = error ? UINT32_C(0x80070000) | error : 0u;
    return XXEMUL_STATUS_OK;
}

/* CopyFileEx progress routines receive four LARGE_INTEGER values by value.
 * The 32-bit convention consumes thirteen stack words. */
static xxemul_status win_copy_notify(xxemul_windows *p, const win_copy_request *copy, int first)
{
    xxemul *emulator = p->emulator;
    uint8_t width = win_word_size(emulator);
    uint64_t sp = (copy->sp & ~UINT64_C(15)) - (width == 8u ? 88u : 56u);
    uint64_t args[] = {copy->size, copy->done, copy->size, copy->done, 1u, (unsigned)first,
                       copy->source, copy->destination, copy->parameter};
    if (!win_store(p, sp, width, p->runtime_base + WIN_COPY_RETURN_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (width == 8u) {
        emulator->x86.gpr[XXEMUL_X86_RCX] = args[0];
        emulator->x86.gpr[XXEMUL_X86_RDX] = args[1];
        emulator->x86.gpr[XXEMUL_X86_R8] = args[2];
        emulator->x86.gpr[XXEMUL_X86_R9] = args[3];
    } else for (unsigned i = 0u; i < 4u; ++i)
        if (!win_store(p, sp + width + i * 8u, 8u, args[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 4u; i < 9u; ++i)
        if (!win_store(p, sp + 32u + width * (i - 3u), width, args[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
    emulator->x86.ip = copy->callback;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_copy_finish(xxemul_windows *p, win_copy_request *copy, uint32_t error)
{
    xxemul *emulator = p->emulator;
    uint8_t width = win_word_size(emulator);
    if (copy->destination != WIN_INVALID_HANDLE) (void)win_close_handle(p, copy->destination);
    if (copy->source != WIN_INVALID_HANDLE) (void)win_close_handle(p, copy->source);
    --p->threads[p->thread_current].copy_depth;
    emulator->x86.ip = copy->return_ip;
    if (copy->message) { /* CopyFile2 returns an HRESULT */
        if (win_set_last_error(p, width, error) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
        emulator->x86.gpr[XXEMUL_X86_RAX] = error ? UINT32_C(0x80070000) | error : 0u;
        emulator->x86.gpr[XXEMUL_X86_RSP] = copy->sp + (width == 8u ? 8u : 16u);
        return XXEMUL_STATUS_OK;
    }
    emulator->x86.gpr[XXEMUL_X86_RAX] = error == 0u;
    emulator->x86.gpr[XXEMUL_X86_RSP] = copy->sp + (width == 8u ? 8u : 28u);
    return win_set_last_error(p, width, error); /* 0 after a copy, too */
}

enum { WIN_COPY2_CHUNK_STARTED = 1, WIN_COPY2_CHUNK_FINISHED, WIN_COPY2_STREAM_STARTED, WIN_COPY2_STREAM_FINISHED,
       WIN_COPY2_ERROR = 6 };
#define WIN_COPY2_CHUNK UINT64_C(0x100000)

/* COPYFILE2_MESSAGE: every kind starts with the stream and both files. */
static xxemul_status win_copy2_notify(xxemul_windows *p, win_copy_request *copy, unsigned type)
{
    xxemul *emulator = p->emulator;
    const uint8_t width = win_word_size(emulator);
    const uint64_t sp = (copy->sp & ~UINT64_C(15)) - 152u, message = sp + 48u;
    const uint64_t chunk = type == WIN_COPY2_CHUNK_FINISHED ? (copy->done - 1u) / WIN_COPY2_CHUNK : copy->started;
    const uint64_t finished = copy->done - chunk * WIN_COPY2_CHUNK;
    const uint64_t values[][6] = {
        {0u}, {chunk, WIN_COPY2_CHUNK < copy->size ? WIN_COPY2_CHUNK : copy->size, copy->size, copy->size},
        {chunk, finished, copy->size, copy->done, copy->size, copy->done}, {copy->size, copy->size},
        {copy->size, copy->done, copy->size, copy->done}, {0u}, {0u}};
    uint8_t zero[80] = {0};
    copy->message = (uint8_t)type;
    if (!win_write(p, message, zero, 64u + 2u * width) || !win_store(p, message, 4u, type) || !win_store(p, message + 8u, 4u, 1u) ||
        !win_store(p, message + 16u, width, copy->source) || !win_store(p, message + 16u + width, width, copy->destination) ||
        !win_store(p, sp, width, p->runtime_base + WIN_COPY_RETURN_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0u; i < 6u; ++i)
        if (!win_store(p, message + 16u + 2u * width + 8u * i, 8u, values[type][i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (width == 8u) {
        emulator->x86.gpr[XXEMUL_X86_RCX] = message;
        emulator->x86.gpr[XXEMUL_X86_RDX] = copy->parameter;
    } else if (!win_store(p, sp + 4u, 4u, message) || !win_store(p, sp + 8u, 4u, copy->parameter)) return XXEMUL_STATUS_ADDRESS_FAULT;
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp;
    emulator->x86.ip = copy->callback;
    return XXEMUL_STATUS_OK;
}

/* COPYFILE2_CALLBACK_ERROR: 1 opening the source, 2 the target, 4 copying. */
static xxemul_status win_copy_error(xxemul_windows *p, win_copy_request *copy, unsigned phase, uint32_t error)
{
    if (!copy->message || !error) return win_copy_finish(p, copy, error);
    const uint64_t size = copy->size, done = phase == 4u ? copy->done / WIN_COPY2_CHUNK * WIN_COPY2_CHUNK : 0u;
    const uint64_t values[5] = {done / WIN_COPY2_CHUNK, size, done, size, done};
    const uint64_t message = (copy->sp & ~UINT64_C(15)) - 152u + 48u;
    copy->error = error;
    xxemul_status status = win_copy2_notify(p, copy, WIN_COPY2_ERROR);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!win_store(p, message + 8u, 4u, phase) || !win_store(p, message + 12u, 4u, phase != 1u) ||
        !win_store(p, message + 16u, 8u, UINT32_C(0x80070000) | error)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0u; i < 5u; ++i)
        if (!win_store(p, message + 24u + 8u * i, 8u, values[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_store(p, message + 64u, 8u, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_copy_start(xxemul_windows *p, const uint64_t *a, int wide, uint64_t return_ip, unsigned version)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    if (thread->copy_depth >= WIN_COPY_DEPTH) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_copy_request *copy = thread->copies + thread->copy_depth++;
    *copy = (win_copy_request){.source = WIN_INVALID_HANDLE, .destination = WIN_INVALID_HANDLE, .callback = a[2],
                               .parameter = a[3], .cancel = a[4], .sp = p->emulator->x86.gpr[XXEMUL_X86_RSP], .return_ip = return_ip,
                               .message = version == 2u ? WIN_COPY2_STREAM_STARTED : 0u};
    char from[1024], to[1024];
    uint32_t error = win_copy_cancelled(p, a[4]);
    if (error) return win_copy_finish(p, copy, error);
    win_path_read read = win_guest_file_text(p, a[0], from, sizeof(from), wide);
    if (read == WIN_PATH_OK) read = win_guest_file_text(p, a[1], to, sizeof(to), wide);
    if (read != WIN_PATH_OK) return win_copy_finish(p, copy, win_path_error(read, 206u));
    /* Only when somebody has the file open for writing Windows shares it. */
    copy->source = win_file_open_flags(p, from, 0x80000000u, 3u, 0u, 1u);
    if (copy->source == WIN_INVALID_HANDLE && p->last_error == 32u) copy->source = win_file_open_flags(p, from, 0x80000000u, 3u, 0u, 7u);
    if (copy->source == WIN_INVALID_HANDLE) return win_copy_error(p, copy, 1u, p->last_error);
    win_handle *source = win_handle_at(p, copy->source);
    if (!source || !source->io || !source->file_path[0]) return win_copy_finish(p, copy, 5u);
    int64_t size = xx_io_total_size(source->io);
    if (size < 0) return win_copy_finish(p, copy, 5u);
    copy->size = (uint64_t)size;
    /* OPEN_ALWAYS defers truncation until distinct source and target files have been verified. */
    copy->destination = win_file_open_flags(p, to, 0x40000000u, a[5] & 1u ? 1u : 4u, 0u, 1u);
    if (copy->destination == WIN_INVALID_HANDLE && p->last_error == 32u)
        copy->destination = win_file_open_flags(p, to, 0x40000000u, a[5] & 1u ? 1u : 4u, 0u, 7u);
    if (copy->destination == WIN_INVALID_HANDLE) return win_copy_error(p, copy, 2u, p->last_error);
    win_handle *target = win_handle_at(p, copy->destination);
    if (!target || !target->io || !target->file_path[0]) return win_copy_finish(p, copy, 5u);
    if (win_scratch_same_path(source->file_path, target->file_path)) {
        /* Another handle let both of them open: the file stays as it is. */
        return version == 2u ? win_copy2_notify(p, copy, WIN_COPY2_STREAM_STARTED) : win_copy_notify(p, copy, 1);
    }
#if !defined(_WIN32)
    struct stat left, right;
    if (!stat(source->file_path, &left) && !stat(target->file_path, &right) &&
        left.st_dev == right.st_dev && left.st_ino == right.st_ino) return win_copy_finish(p, copy, 32u);
#endif
    uint64_t before = win_scratch_footprint(p, target->file_path);
    if (xx_io_resize(target->io, 0) ||
        !win_scratch_record_change(p, target->file_path, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before)) return win_copy_finish(p, copy, 112u);
    if (version == 2u) return win_copy2_notify(p, copy, WIN_COPY2_STREAM_STARTED);
    return win_copy_notify(p, copy, 1);
}

/* CopyFile2 with a progress routine. The caller has found the routine. */
static xxemul_status win_copy2_start(xxemul_windows *p, const uint64_t *a, uint64_t return_ip)
{
    const uint8_t width = win_word_size(p->emulator);
    uint64_t plain[6] = {a[0], a[1]};
    if (!win_load(p, a[2] + 4u, 4u, &plain[5]) || !win_load(p, a[2] + 8u, width, &plain[4]) ||
        !win_load(p, a[2] + 8u + width, width, &plain[2]) || !win_load(p, a[2] + 8u + 2u * width, width, &plain[3])) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_copy_start(p, plain, 1, return_ip, 2u);
}
static int win_copy2_routine(xxemul_windows *p, uint64_t parameters)
{
    const uint8_t width = win_word_size(p->emulator);
    uint64_t size, routine, flags;
    return parameters && win_load(p, parameters, 4u, &size) && win_copy2_size(p, parameters, size) &&
           win_load(p, parameters + 8u + width, width, &routine) && routine &&
           win_load(p, parameters + 4u, 4u, &flags) && !(flags & 0x80u);
}

static uint32_t win_copy_block(xxemul_windows *p, win_copy_request *copy, win_handle *source, win_handle *target)
{
    uint8_t buffer[32768];
    const uint64_t remaining = copy->size - copy->done;
    const size_t length = remaining > sizeof(buffer) ? sizeof(buffer) : (size_t)remaining;
    if (xx_io_seek64(source->io, (int64_t)copy->done, SEEK_SET)) return 30u;
    if (!win_range_allowed(p, source, 0, length)) return 33u;
    if (xx_io_read(source->io, buffer, length) != (ssize_t)length) return 30u;
    if (xx_io_seek64(target->io, (int64_t)copy->done, SEEK_SET) ||
        win_scratch_io_write(p, target->io, target->file_path, buffer, length) != (ssize_t)length) return 29u;
    copy->done += length;
    return 0u;
}

static xxemul_status win_copy2_continue(xxemul_windows *p, win_copy_request *copy, win_handle *source, win_handle *target)
{
    const unsigned sent = copy->message;
    const uint32_t action = (uint32_t)p->emulator->x86.gpr[XXEMUL_X86_RAX];
    uint32_t error = 0u;
    if (sent == WIN_COPY2_ERROR) return win_copy_finish(p, copy, action == 1u || action == 2u ? 1235u : copy->error);
    if (sent == WIN_COPY2_STREAM_FINISHED) return copy->error && copy->error != 1235u ? win_copy_error(p, copy, 4u, copy->error) : win_copy_finish(p, copy, copy->error);
    if (action > 3u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* COPYFILE2_PROGRESS_PAUSE */
    if (action == 1u || action == 2u || win_copy_cancelled(p, copy->cancel)) {
        copy->error = 1235u;
        /* STOP keeps the file only while nothing was copied; it has its size. */
        if (action == 2u && sent == WIN_COPY2_STREAM_STARTED) {
            if (xx_io_resize(target->io, (int64_t)copy->size)) return win_copy_finish(p, copy, 112u);
        } else target->flags |= WIN_FILE_DELETE_ON_CLOSE;
        return win_copy2_notify(p, copy, WIN_COPY2_STREAM_FINISHED);
    }
    /* Three chunks are on their way at once. */
    const uint64_t chunks = copy->size / WIN_COPY2_CHUNK + (copy->size % WIN_COPY2_CHUNK != 0u);
    const uint64_t finished = copy->done / WIN_COPY2_CHUNK + (copy->done % WIN_COPY2_CHUNK != 0u);
    if (action != 3u && copy->started < chunks && copy->started - finished < 3u) {
        const xxemul_status status = win_copy2_notify(p, copy, WIN_COPY2_CHUNK_STARTED);
        ++copy->started;
        return status;
    }
    if (action == 3u || finished < chunks) {
        const uint64_t end = action != 3u && copy->size - copy->done > WIN_COPY2_CHUNK ? copy->done + WIN_COPY2_CHUNK : copy->size;
        while (!error && copy->done < end) error = win_copy_block(p, copy, source, target);
        if (error && action != 3u) {
            copy->error = error;
            target->flags |= WIN_FILE_DELETE_ON_CLOSE;
            return win_copy2_notify(p, copy, WIN_COPY2_STREAM_FINISHED);
        }
        if (error || action == 3u) return win_copy_finish(p, copy, error);
        return win_copy2_notify(p, copy, WIN_COPY2_CHUNK_FINISHED);
    }
    return win_copy2_notify(p, copy, WIN_COPY2_STREAM_FINISHED);
}

static xxemul_status win_copy_continue(xxemul_windows *p)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    if (!thread->copy_depth || thread->copy_depth > WIN_COPY_DEPTH) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_copy_request *copy = thread->copies + thread->copy_depth - 1u;
    win_handle *source = win_handle_at(p, copy->source), *target = win_handle_at(p, copy->destination);
    if (copy->message != WIN_COPY2_ERROR && (!source || !target || !source->io || !target->io)) return win_copy_finish(p, copy, 6u);
    if (copy->message) return win_copy2_continue(p, copy, source, target);
    uint32_t action = (uint32_t)p->emulator->x86.gpr[XXEMUL_X86_RAX];
    uint32_t error = win_copy_cancelled(p, copy->cancel);
    if (action == 1u || action == 2u || error) {
        if (action != 2u) target->flags |= WIN_FILE_DELETE_ON_CLOSE;
        return win_copy_finish(p, copy, error ? error : 1235u);
    }
    while (copy->done < copy->size) {
        error = win_copy_block(p, copy, source, target);
        if (error) {
            target->flags |= WIN_FILE_DELETE_ON_CLOSE;
            return win_copy_finish(p, copy, error);
        }
        /* The routine hears of every megabyte. */
        if (action != 3u && (!(copy->done % WIN_COPY2_CHUNK) || copy->done == copy->size)) return win_copy_notify(p, copy, 0);
    }
    return win_copy_finish(p, copy, 0u);
}
