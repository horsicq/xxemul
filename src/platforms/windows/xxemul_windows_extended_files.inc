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
    if (win_equal(name, replacement)) return 87u;
    if (backup) {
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
    emulator->x86.gpr[XXEMUL_X86_RAX] = error == 0u;
    emulator->x86.gpr[XXEMUL_X86_RSP] = copy->sp + (width == 8u ? 8u : 28u);
    emulator->x86.ip = copy->return_ip;
    return error ? win_set_last_error(p, width, error) : XXEMUL_STATUS_OK;
}

static xxemul_status win_copy_start(xxemul_windows *p, const uint64_t *a, int wide, uint64_t return_ip)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    if (thread->copy_depth >= WIN_COPY_DEPTH) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_copy_request *copy = thread->copies + thread->copy_depth++;
    *copy = (win_copy_request){.source = WIN_INVALID_HANDLE, .destination = WIN_INVALID_HANDLE, .callback = a[2],
                               .parameter = a[3], .cancel = a[4], .sp = p->emulator->x86.gpr[XXEMUL_X86_RSP], .return_ip = return_ip};
    char from[1024], to[1024];
    uint32_t error = win_copy_cancelled(p, a[4]);
    if (error) return win_copy_finish(p, copy, error);
    win_path_read read = win_guest_file_text(p, a[0], from, sizeof(from), wide);
    if (read == WIN_PATH_OK) read = win_guest_file_text(p, a[1], to, sizeof(to), wide);
    if (read != WIN_PATH_OK) return win_copy_finish(p, copy, win_path_error(read, 206u));
    copy->source = win_file_open_flags(p, from, 0x80000000u, 3u, 0u, 1u);
    if (copy->source == WIN_INVALID_HANDLE) return win_copy_finish(p, copy, p->last_error);
    win_handle *source = win_handle_at(p, copy->source);
    if (!source || !source->io || !source->file_path[0]) return win_copy_finish(p, copy, 5u);
    int64_t size = xx_io_total_size(source->io);
    if (size < 0) return win_copy_finish(p, copy, 5u);
    copy->size = (uint64_t)size;
    /* OPEN_ALWAYS defers truncation until distinct source and target files have been verified. */
    copy->destination = win_file_open_flags(p, to, 0x40000000u, a[5] & 1u ? 1u : 4u, 0u, 1u);
    if (copy->destination == WIN_INVALID_HANDLE) return win_copy_finish(p, copy, p->last_error);
    win_handle *target = win_handle_at(p, copy->destination);
    if (!target || !target->io || !target->file_path[0]) return win_copy_finish(p, copy, 5u);
#if !defined(_WIN32)
    struct stat left, right;
    if (!stat(source->file_path, &left) && !stat(target->file_path, &right) &&
        left.st_dev == right.st_dev && left.st_ino == right.st_ino) return win_copy_finish(p, copy, 32u);
#endif
    uint64_t before = win_scratch_footprint(p, target->file_path);
    if (xx_io_resize(target->io, 0) ||
        !win_scratch_record_change(p, target->file_path, XXEMUL_WINDOWS_SCRATCH_WRITE, NULL, before)) return win_copy_finish(p, copy, 112u);
    return win_copy_notify(p, copy, 1);
}

static xxemul_status win_copy_continue(xxemul_windows *p)
{
    win_thread_context *thread = &p->threads[p->thread_current];
    if (!thread->copy_depth || thread->copy_depth > WIN_COPY_DEPTH) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_copy_request *copy = thread->copies + thread->copy_depth - 1u;
    win_handle *source = win_handle_at(p, copy->source), *target = win_handle_at(p, copy->destination);
    if (!source || !target || !source->io || !target->io) return win_copy_finish(p, copy, 6u);
    uint32_t action = (uint32_t)p->emulator->x86.gpr[XXEMUL_X86_RAX];
    uint32_t error = win_copy_cancelled(p, copy->cancel);
    if (action == 1u || action == 2u || error) {
        if (action != 2u) target->flags |= WIN_FILE_DELETE_ON_CLOSE;
        return win_copy_finish(p, copy, error ? error : 1235u);
    }
    while (copy->done < copy->size) {
        uint8_t buffer[32768];
        uint64_t remaining = copy->size - copy->done;
        size_t length = remaining > sizeof(buffer) ? sizeof(buffer) : (size_t)remaining;
        if (xx_io_seek64(source->io, (int64_t)copy->done, SEEK_SET) || xx_io_read(source->io, buffer, length) != (ssize_t)length)
            return win_copy_finish(p, copy, 30u);
        if (xx_io_seek64(target->io, (int64_t)copy->done, SEEK_SET) ||
            win_scratch_io_write(p, target->io, target->file_path, buffer, length) != (ssize_t)length)
            return win_copy_finish(p, copy, 29u);
        copy->done += length;
        if (action != 3u) return win_copy_notify(p, copy, 0);
    }
    return win_copy_finish(p, copy, 0u);
}
