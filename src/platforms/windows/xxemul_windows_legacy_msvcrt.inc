/* The command-line parser retained UTF-8 before converting the narrow
   vector to the guest code page. Build the wide vector from those originals. */
static int win_crt_wide_startup(xxemul_windows *p)
{
    uint8_t width = win_word_size(p->emulator);
    if (!p->crt_wargv) {
        size_t vectors = (p->argc + 1u + WIN_ENV_MAX_ENTRIES + 1u) * width;
        uint64_t address = win_heap_alloc(p, vectors + 2u * p->startup_arguments_used);
        if (!address) return 0;
        win_allocation *storage = win_find_allocation(p, address);
        const char *argument = p->startup_arguments;
        uint64_t cursor = address + vectors;
        for (size_t i = 0u; i < p->argc; ++i) {
            size_t units = win_path_to_utf16(argument, NULL, 0u);
            if (units == SIZE_MAX || !win_write_path(p, cursor, argument, units + 1u, 1) ||
                !win_store(p, address + i * width, width, cursor)) {
                win_allocation_release(p, storage);
                return 0;
            }
            cursor += 2u * (units + 1u);
            argument += strlen(argument) + 1u;
        }
        if (!win_store(p, address + p->argc * width, width, 0u)) {
            win_allocation_release(p, storage);
            return 0;
        }
        storage->heap_owner = UINT64_MAX;
        p->crt_wargv = address;
        p->crt_wenvp = address + (p->argc + 1u) * width;
    }
    size_t index = 0u;
    uint64_t cursor = p->runtime_base + 0x7c00u;
    for (size_t offset = 0u; offset + 1u < p->environment_size && p->environment_data[offset];) {
        const char *entry = p->environment_data + offset;
        if (index >= WIN_ENV_MAX_ENTRIES || !win_store(p, p->crt_wenvp + index * width, width, cursor)) return 0;
        cursor += (win_path_to_utf16(entry, NULL, 0u) + 1u) * 2u;
        offset += strlen(entry) + 1u;
        ++index;
    }
    return win_store(p, p->crt_wenvp + index * width, width, 0u);
}

static uint32_t win_crt_free_fd(const xxemul_windows *p)
{
    uint32_t fd = 0u;
    /* A closed standard descriptor is the first one that is free. */
    while (fd < 3u && p->crt_fd_handles[fd] != UINT64_MAX) ++fd;
    if (fd < 3u) return fd;
    while (fd < WIN_MAX_CRT_FDS && p->crt_fd_handles[fd]) ++fd;
    return fd;
}

static xxemul_status win_crt_dup_fd(xxemul_windows *p, const char *module, uint32_t fd, int specified,
                                      uint32_t dest, uint64_t *result)
{
    uint64_t source = win_crt_handle(p, fd);
    *result = UINT32_MAX;
    if (specified) {
        if (!source || dest >= WIN_MAX_CRT_FDS) return win_crt_invalid_errno(p, module, 9u);
        if (fd == dest) {
            *result = 0u;
            return XXEMUL_STATUS_OK;
        }
    } else {
        if (!source) return win_crt_errno(p, 9u);
        dest = win_crt_free_fd(p);
        if (dest == WIN_MAX_CRT_FDS) return win_crt_errno(p, 24u);
    }
    uint64_t handle = win_duplicate_handle(p, source, 1);
    if (!handle) return win_crt_errno(p, 24u);
    const uint8_t stream = p->crt_file_state[dest].stream;
    if (win_crt_handle(p, dest) && !win_crt_close_fd(p, dest)) {
        (void)win_close_handle(p, handle);
        return win_crt_errno(p, 9u);
    }
    p->crt_fd_handles[dest] = handle;
    /* Publish the duplicate, not the source: the caller may close the
     * source immediately, and GetStdHandle must follow later restores. */
    if (dest < 3u) p->standard_handles[dest] = handle;
    win_crt_fd_mode(p, dest, p->crt_file_state[fd].binary ? WIN_CRT_O_BINARY : WIN_CRT_O_TEXT, p->crt_file_state[fd].append);
    p->crt_file_state[dest].stream = stream;
    *result = specified ? 0u : dest;
    return XXEMUL_STATUS_OK;
}

/* _open_osfhandle: the descriptor takes the handle over. Without _O_TEXT it is binary. */
static xxemul_status win_crt_open_handle_fd(xxemul_windows *p, uint64_t handle, uint32_t flags, uint64_t *result)
{
    *result = UINT32_MAX;
    if (!win_handle_at(p, handle) && win_standard_stream(p, handle) == WIN_STREAM_NONE) return win_crt_errno(p, 9u);
    const uint32_t fd = win_crt_free_fd(p);
    if (fd == WIN_MAX_CRT_FDS) return win_crt_errno(p, 24u);
    p->crt_fd_handles[fd] = handle;
    win_crt_fd_mode(p, fd, flags & WIN_CRT_O_TEXT ? WIN_CRT_O_TEXT : WIN_CRT_O_BINARY, (flags & 8u) != 0u);
    *result = fd;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_create_pipe(xxemul_windows *p, const char *module, uint64_t output, uint32_t flags, uint64_t *result)
{
    const uint32_t mode = flags & (WIN_CRT_O_TEXT | WIN_CRT_O_BINARY);
    uint64_t ends[2];
    uint32_t fds[2] = {UINT32_MAX, UINT32_MAX};
    *result = UINT32_MAX;
    if (!output) return win_crt_invalid_errno(p, module, 22u);
    if (!win_store(p, output, 4u, UINT32_MAX) || !win_store(p, output + 4u, 4u, UINT32_MAX)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (mode == (WIN_CRT_O_TEXT | WIN_CRT_O_BINARY)) return win_crt_invalid_errno(p, module, 22u);
    if (!win_pipe_create(p, flags & 0x80u ? 0u : 1u, &ends[0], &ends[1])) return win_crt_errno(p, 24u);
    for (size_t i = 0u; i < 2u; ++i) {
        fds[i] = win_crt_free_fd(p);
        if (fds[i] == WIN_MAX_CRT_FDS) {
            if (i) p->crt_fd_handles[fds[0]] = 0u;
            (void)win_close_handle(p, ends[0]);
            (void)win_close_handle(p, ends[1]);
            return win_crt_errno(p, 24u);
        }
        p->crt_fd_handles[fds[i]] = ends[i];
        win_crt_fd_mode(p, fds[i], mode, 0);
    }
    if (!win_store(p, output, 4u, fds[0]) || !win_store(p, output + 4u, 4u, fds[1])) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_fdopen(xxemul_windows *p, uint32_t fd, uint64_t mode_ptr, uint64_t *result)
{
    char mode[64];
    if (!win_crt_handle(p, fd) || fd >= p->crt_max_stdio) return win_crt_errno(p, 9u);
    if (!mode_ptr || win_guest_path_text(p, mode_ptr, mode, sizeof(mode), 0) != WIN_PATH_OK) return win_crt_errno(p, 22u);
    const char *first = mode + strspn(mode, " ");
    if (!*first || !strchr("rwa", *first)) return win_crt_errno(p, 22u);
    /* An attached stream uses the existing descriptor and open file
       position. In particular, "w" here must not truncate the file. */
    size_t slot = fd;
    if (fd < 3u || p->crt_file_state[fd].stream) {
        /* A second FILE of the descriptor has its own buffer. */
        for (slot = WIN_MAX_CRT_FDS - 1u; slot >= p->crt_max_stdio && p->crt_fd_handles[slot]; --slot) {}
        if (slot < p->crt_max_stdio) return win_crt_errno(p, 24u);
    }
    uint64_t stream = win_crt_iob(p, slot);
    uint8_t empty[20] = {0};
    if (!win_write(p, stream, empty, 2u * win_word_size(p->emulator) + 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (slot != fd) {
        const size_t base = win_crt_descriptor(p, fd);
        win_crt_fd_mode(p, slot, p->crt_file_state[base].binary ? WIN_CRT_O_BINARY : WIN_CRT_O_TEXT, p->crt_file_state[base].append);
        p->crt_fd_handles[slot] = UINT64_MAX; /* in use; the handle comes from the descriptor */
        p->crt_file_state[slot].alias = (uint16_t)(base + 1u);
        ++p->crt_aliases;
    }
    win_crt_out_reset(p, slot);
    p->crt_file_state[slot].stream = 1u;
    *result = stream;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_fatal_error(xxemul_windows *p, const uint64_t *a, int assertion)
{
    char message[768];
    if (assertion) {
        char expression[320] = {0}, file[320] = {0};
        (void)win_guest_path_text(p, a[0], expression, sizeof(expression), 0);
        (void)win_guest_path_text(p, a[1], file, sizeof(file), 0);
        snprintf(message, sizeof(message), "Assertion failed: %s, file %s, line %u\n", expression, file, (unsigned)a[2]);
    } else snprintf(message, sizeof(message), "Runtime error R60%02u\n", (unsigned)a[0]);
    size_t length = strlen(message);
    if (!xxemul_emit_output(p->emulator, 2, message, length)) {
        if (p->emulator->output_callback) {
            for (size_t i = 0u; i < length; ++i) p->emulator->output_callback(p->emulator->output_context, (uint8_t)message[i]);
        } else (void)fwrite(message, 1u, length, stderr);
    }
    return win_onexit_halt(p, assertion ? 3u : 255u);
}
