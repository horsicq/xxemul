/* system and _popen of the CRT libraries. The command interpreter is a program
 * of the guest and runs as a child process; the host never starts one. */

static int win_environment_value(const xxemul_windows *process, const char *name, char *value, size_t capacity)
{
    for (size_t at = 0u; at + 1u < process->environment_size && process->environment_data[at]; at += strlen(process->environment_data + at) + 1u)
        if (win_environment_match(process->environment_data + at, name))
            return win_copy(value, capacity, process->environment_data + at + strlen(name) + 1u);
    return 0;
}

static int win_guest_program_exists(xxemul_windows *process, const char *path)
{
    char host[WIN_HOST_PATH_CAPACITY];
    return win_guest_path(process, path, host, sizeof(host)) && win_host_file_exists(host);
}

/* COMSPEC names the interpreter only if the guest has one. */
static void win_default_comspec(xxemul_windows *process)
{
    char path[64];
    if (win_environment_value(process, "COMSPEC", path, sizeof(path))) return;
    (void)snprintf(path, sizeof(path), "%s\\cmd.exe", win_system_directory(process));
    if (!win_guest_program_exists(process, path)) {
        (void)win_copy(path, sizeof(path), "C:\\cmd.exe");
        if (!win_guest_program_exists(process, path)) return;
    }
    (void)xxemul_windows_set_environment(process, "COMSPEC", path);
}

/* COMSPEC first, then cmd.exe on PATH, as the UCRT does. */
static int win_crt_interpreter(xxemul_windows *process, char *path, size_t capacity, int comspec_only)
{
    char list[WIN_ENV_MAX_BYTES], host[WIN_HOST_PATH_CAPACITY];
    if (win_environment_value(process, "COMSPEC", path, capacity) && win_guest_program_exists(process, path)) return 1;
    if (comspec_only) return 0;
    if (win_child_program(process, "cmd.exe", host, sizeof(host))) return win_copy(path, capacity, "cmd.exe");
    if (!win_environment_value(process, "PATH", list, sizeof(list))) return 0;
    for (char *at = list; *at;) {
        const size_t length = strcspn(at, ";");
        const int more = at[length] == ';';
        at[length] = '\0';
        if (length && (size_t)snprintf(path, capacity, "%s\\cmd.exe", at) < capacity && win_guest_program_exists(process, path)) return 1;
        at += length + (size_t)more;
    }
    return 0;
}

/* Returns the handle of the child process, or 0 after setting errno. */
static uint64_t win_crt_start_command(xxemul_windows *process, uint64_t text, int wide, const uint64_t handles[3], xxemul_status *status)
{
    char interpreter[1024], line[2048];
    size_t length;
    uint64_t result = 0u;
    uint32_t error = 0u, previous = process->last_error;
    *status = XXEMUL_STATUS_OK;
    if (process->emulator->arch != XXEMUL_ARCH_X86 || !win_crt_interpreter(process, interpreter, sizeof(interpreter), 0)) error = 2u; /* ENOENT */
    else if ((size_t)snprintf(line, sizeof(line), "%s /c ", interpreter) >= sizeof(line)) error = 7u; /* E2BIG */
    else {
        length = strlen(line);
        const win_path_read read = win_guest_path_text(process, text, line + length, sizeof(line) - length, wide);
        if (read == WIN_PATH_BAD_POINTER) *status = XXEMUL_STATUS_ADDRESS_FAULT;
        else if (read != WIN_PATH_OK) error = 7u;
        else {
            const win_command_start start = {interpreter, line, {handles[0], handles[1], handles[2]}};
            *status = win_start_guest_process(process, NULL, 0, 1, &start, &result);
            if (!result) error = process->last_error == 2u ? 2u : process->last_error == 4u ? 11u : process->last_error == 8u ? 12u : 8u;
        }
    }
    process->last_error = previous;
    if (*status == XXEMUL_STATUS_OK && error) *status = win_crt_errno(process, error);
    return result;
}

/* The call is repeated when the command has ended. */
static xxemul_status win_crt_command_wait(xxemul_windows *process, uint64_t handle)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    thread->crt_command = handle;
    thread->crt_command_sp = process->emulator->x86.gpr[XXEMUL_X86_RSP];
    process->crt_wait = WIN_CRT_WAIT_COMMAND;
    process->crt_wait_handle = handle;
    return XXEMUL_STATUS_INPUT_REQUIRED;
}

static int win_crt_command_done(xxemul_windows *process, uint64_t *result, xxemul_status *status)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    const uint64_t handle = thread->crt_command;
    if (!handle) return 0;
    thread->crt_command = 0u;
    if (thread->crt_command_sp != process->emulator->x86.gpr[XXEMUL_X86_RSP]) {
        (void)win_close_handle(process, handle); /* the guest left the wait, for example with longjmp */
        return 0;
    }
    const win_child_process *child = win_child_at(process, win_handle_at(process, handle));
    *status = XXEMUL_STATUS_OK;
    if (child && child->finished) *result = child->exit_code;
    else {
        *result = UINT32_MAX;
        *status = win_crt_errno(process, 10u); /* ECHILD */
    }
    (void)win_close_handle(process, handle);
    return 1;
}

static xxemul_status win_crt_system(xxemul_windows *process, uint64_t command, int wide, uint64_t *result)
{
    char path[1024];
    uint64_t handles[3], copies[3] = {0u, 0u, 0u}, child = 0u;
    xxemul_status status;
    if (win_crt_command_done(process, result, &status)) return status;
    if (!command) {
        *result = process->emulator->arch == XXEMUL_ARCH_X86 && win_crt_interpreter(process, path, sizeof(path), 1);
        return XXEMUL_STATUS_OK;
    }
    *result = UINT32_MAX;
    for (size_t i = 0u; i < 3u; ++i) {
        handles[i] = win_crt_handle(process, i);
        if (handles[i] >= 0x100u) handles[i] = copies[i] = win_duplicate_handle(process, handles[i], 1);
    }
    child = win_crt_start_command(process, command, wide, handles, &status);
    for (size_t i = 0u; i < 3u; ++i) if (copies[i]) (void)win_close_handle(process, copies[i]);
    if (status != XXEMUL_STATUS_OK || !child) return status;
    return win_crt_command_wait(process, child);
}

static xxemul_status win_crt_popen(xxemul_windows *process, const char *module, uint64_t command, uint64_t type, int wide, uint64_t *result)
{
    char mode[16];
    const char *at = mode;
    uint64_t ends[2], handles[3], copies[3] = {0u, 0u, 0u}, child;
    size_t fd;
    xxemul_status status;
    *result = 0u;
    if (!command || !type) return win_crt_invalid_errno(process, module, 22u);
    const win_path_read read = win_guest_path_text(process, type, mode, sizeof(mode), wide);
    if (read == WIN_PATH_BAD_POINTER) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (read != WIN_PATH_OK) mode[0] = '\0';
    while (*at == ' ') ++at;
    const char direction = *at;
    if (direction != 'r' && direction != 'w') return win_crt_invalid_errno(process, module, 22u);
    do ++at; while (*at == ' ');
    if (*at && *at != 't' && *at != 'b') return win_crt_invalid_errno(process, module, 22u);
    for (fd = 3u; fd < process->crt_max_stdio && process->crt_fd_handles[fd]; ++fd) {}
    if (fd >= process->crt_max_stdio) return win_crt_errno(process, 24u);
    if (!win_pipe_create(process, 0u, &ends[0], &ends[1])) return win_crt_errno(process, 24u);
    const size_t theirs = direction == 'r' ? 1u : 0u; /* the end of the command */
    process->handles[ends[theirs] - 0x100u].flags |= 1u;
    for (size_t i = 0u; i < 3u; ++i) {
        handles[i] = win_crt_handle(process, i);
        if (i == theirs) handles[i] = ends[theirs];
        else if (handles[i] >= 0x100u) handles[i] = copies[i] = win_duplicate_handle(process, handles[i], 1);
    }
    child = win_crt_start_command(process, command, wide, handles, &status);
    for (size_t i = 0u; i < 3u; ++i) if (copies[i]) (void)win_close_handle(process, copies[i]);
    (void)win_close_handle(process, ends[theirs]);
    if (status != XXEMUL_STATUS_OK || !child) {
        (void)win_close_handle(process, ends[1u - theirs]);
        /* The UCRT closes its descriptor twice when the command does not start. */
        return status == XXEMUL_STATUS_OK && win_math_ucrt(module) ? win_crt_invalid_errno(process, module, 9u) : status;
    }
    process->crt_fd_handles[fd] = ends[1u - theirs];
    win_crt_fd_mode(process, fd, *at == 'b' ? WIN_CRT_O_BINARY : *at == 't' ? WIN_CRT_O_TEXT : 0u, 0);
    win_crt_out_reset(process, fd);
    process->crt_file_state[fd].stream = 1u;
    process->crt_file_state[fd].command = child;
    const uint8_t empty[20] = {0};
    *result = win_crt_iob(process, fd);
    return win_write(process, *result, empty, 2u * win_word_size(process->emulator) + 4u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_crt_pclose(xxemul_windows *process, const char *module, uint64_t stream, uint64_t *result)
{
    xxemul_status status;
    if (win_crt_command_done(process, result, &status)) return status;
    const size_t fd = win_crt_stream_fd(process, stream);
    *result = UINT32_MAX;
    if (!stream) return win_crt_invalid_errno(process, module, 22u);
    if (fd >= WIN_MAX_CRT_FDS || !process->crt_file_state[fd].command) return win_crt_errno(process, 9u);
    const uint64_t child = process->crt_file_state[fd].command;
    process->crt_file_state[fd].command = 0u;
    (void)win_crt_close_stream(process, fd);
    return win_crt_command_wait(process, child);
}
