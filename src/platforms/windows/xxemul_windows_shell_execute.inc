static int win_shell_executable_at(xxemul_windows *process, const char *directory, size_t directory_length,
                                   const char *file, char *candidate, size_t capacity)
{
    char host[WIN_HOST_PATH_CAPACITY];
    if (directory_length) {
        size_t length = strlen(file);
        int separator = directory[directory_length - 1u] != '\\' && directory[directory_length - 1u] != '/';
        if (directory_length + separator + length >= capacity) return 0;
        memcpy(candidate, directory, directory_length);
        if (separator) candidate[directory_length++] = '\\';
        memcpy(candidate + directory_length, file, length + 1u);
    } else if (!win_copy(candidate, capacity, file)) {
        return 0;
    }
    return win_guest_path(process, candidate, host, sizeof(host)) && win_host_file_exists(host);
}

static int win_shell_executable(xxemul_windows *process, const char *file, const char *directory,
                                char *candidate, size_t capacity)
{
    char executable[1024];
    static const char *const system_paths[] = {"C:\\Windows\\System32", "C:\\Windows\\System", "C:\\Windows"};
    if (!win_copy(executable, sizeof(executable), file)) return 0;
    const char *basename = executable;
    for (const char *at = executable; *at; ++at)
        if (*at == '\\' || *at == '/' || *at == ':') basename = at + 1;
    if (!*basename) return 0;
    if (!strchr(basename, '.')) {
        size_t length = strlen(executable);
        if (length + sizeof(".exe") > sizeof(executable)) return 0;
        memcpy(executable + length, ".exe", sizeof(".exe"));
    }

    size_t directory_length = strlen(directory);
    if (executable[0] == '\\' || executable[0] == '/' || executable[1] == ':')
        return win_shell_executable_at(process, NULL, 0u, executable, candidate, capacity);
    if (win_shell_executable_at(process, directory, directory_length, executable, candidate, capacity)) return 1;
    if (basename != executable) return 0;

    const char *program = process->guest_program_path;
    const char *program_directory_end = strrchr(program, '\\');
    if (program_directory_end && win_shell_executable_at(process, program, (size_t)(program_directory_end - program) + 1u,
                                                        executable, candidate, capacity)) return 1;
    if (directory_length && win_shell_executable_at(process, NULL, 0u, executable, candidate, capacity)) return 1;
    for (size_t i = 0u; i < sizeof(system_paths) / sizeof(*system_paths); ++i) {
        const char *system = system_paths[i];
        if (win_shell_executable_at(process, system, strlen(system), executable, candidate, capacity)) return 1;
    }
    for (const char *entry = process->environment_data; *entry; entry += strlen(entry) + 1u) {
        if (!win_environment_match(entry, "PATH")) continue;
        const char *start = win_environment_separator(entry) + 1u;
        do {
            const char *end = strchr(start, ';');
            size_t length = end ? (size_t)(end - start) : strlen(start);
            if (length >= 2u && *start == '"' && start[length - 1u] == '"') { ++start; length -= 2u; }
            if (length && win_shell_executable_at(process, start, length, executable, candidate, capacity)) return 1;
            start = end ? end + 1u : NULL;
        } while (start);
        break;
    }
    return 0;
}

static uint32_t win_shell_instance_error(uint32_t error)
{
    if (error <= 32u) return error;
    if (error == 193u) return 11u; /* ERROR_BAD_EXE_FORMAT -> ERROR_BAD_FORMAT */
    if (error == 1155u) return 31u; /* ERROR_NO_ASSOCIATION -> SE_ERR_NOASSOC */
    return 5u; /* SE_ERR_ACCESSDENIED for other launch failures */
}

static xxemul_status win_shell_execute_ex_a(xxemul_windows *process, uint64_t info, uint64_t *result)
{
    enum { shell_keep_process = 0x40u, shell_no_async = 0x100u, shell_no_ui = 0x400u, shell_async_ok = 0x100000u };
    const uint8_t width = win_word_size(process->emulator);
    const uint32_t info_size = width == 8u ? 112u : 60u;
    const uint64_t instance_out = info + (width == 8u ? 56u : 32u);
    const uint64_t process_out = info + info_size - width;
    const uint32_t startup_size = width == 8u ? 104u : 68u;
    uint64_t size, mask, verb_ptr, file_ptr, params_ptr, directory_ptr, show;
    char verb[64] = {0}, file[1024], parameters[2048] = {0}, directory[1024] = {0};
    char executable[1024], command[2048] = {0};
    uint32_t error = 0u;
    uint64_t child_process = 0u, child_thread = 0u;
    xxemul_status status = XXEMUL_STATUS_OK;
    *result = 0u;
    if (!info || !win_memory_span(process, info, info_size)) {
        process->last_error = info ? 998u : 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_load(process, info, 4u, &size) || size != info_size) {
        process->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    if (!win_load(process, info + 4u, 4u, &mask) ||
        !win_load(process, info + 8u + width, width, &verb_ptr) ||
        !win_load(process, info + 8u + 2u * width, width, &file_ptr) ||
        !win_load(process, info + 8u + 3u * width, width, &params_ptr) ||
        !win_load(process, info + 8u + 4u * width, width, &directory_ptr) ||
        !win_load(process, info + 8u + 5u * width, 4u, &show)) return XXEMUL_STATUS_ADDRESS_FAULT;

    if (mask & ~(uint64_t)(shell_keep_process | shell_no_async | shell_no_ui | shell_async_ok)) error = 50u;
    else if (!file_ptr) error = 87u;
    else if (verb_ptr && !win_guest_string(process, verb_ptr, verb, sizeof(verb), 0)) error = 998u;
    else {
        win_path_read read = win_guest_path_text(process, file_ptr, file, sizeof(file), 0);
        if (read == WIN_PATH_OK && params_ptr)
            read = win_guest_path_text(process, params_ptr, parameters, sizeof(parameters), 0);
        if (read == WIN_PATH_OK && directory_ptr)
            read = win_guest_path_text(process, directory_ptr, directory, sizeof(directory), 0);
        if (read != WIN_PATH_OK) error = win_path_error(read, 206u);
        else if (verb[0] && !win_equal(verb, "open")) error = 1155u;
        else if (!file[0]) error = 87u;
        else if (!win_shell_executable(process, file, directory, executable, sizeof(executable))) error = 2u;
    }

    size_t command_length = 0u;
    if (!error && !win_append_quoted(command, sizeof(command), &command_length, executable)) error = 206u;
    if (!error && parameters[0]) {
        size_t length = strlen(parameters);
        if (length + 2u > sizeof(command) - command_length) error = 206u;
        else {
            command[command_length++] = ' ';
            memcpy(command + command_length, parameters, length + 1u);
        }
    }
    if (!win_store(process, instance_out, width, 0u) || !win_store(process, process_out, width, 0u))
        return XXEMUL_STATUS_ADDRESS_FAULT;

    if (!error) {
        uint8_t startup[104] = {0};
        size_t exe_units = win_path_to_utf16(executable, NULL, 0u);
        size_t command_units = win_path_to_utf16(command, NULL, 0u);
        size_t directory_units = win_path_to_utf16(directory, NULL, 0u);
        size_t process_info_size = width * 2u + 8u;
        uint64_t storage = 0u;
        if (exe_units != SIZE_MAX && command_units != SIZE_MAX && directory_units != SIZE_MAX)
            storage = win_heap_alloc(process, process_info_size + startup_size + (exe_units + command_units + directory_units + 3u) * 2u);
        if (!storage) error = 8u;
        else {
            uint64_t startup_ptr = storage + process_info_size;
            uint64_t exe = startup_ptr + startup_size, cmd = exe + (exe_units + 1u) * 2u;
            uint64_t cwd = directory[0] ? cmd + (command_units + 1u) * 2u : 0u;
            uint64_t argv[10] = {exe, cmd, 0u, 0u, 0u, 0u, 0u, cwd, startup_ptr, storage};
            uint64_t started = 0u;
            win_put32(startup, startup_size);
            win_put32(startup + (width == 8u ? 60u : 44u), 1u); /* STARTF_USESHOWWINDOW */
            win_put16(startup + (width == 8u ? 64u : 48u), (uint16_t)show);
            if (!win_write(process, startup_ptr, startup, startup_size) || !win_write_path(process, exe, executable, exe_units + 1u, 1) ||
                !win_write_path(process, cmd, command, command_units + 1u, 1) ||
                (cwd && !win_write_path(process, cwd, directory, directory_units + 1u, 1)))
                status = XXEMUL_STATUS_ADDRESS_FAULT;
            else {
                status = win_start_guest_process(process, argv, 1, 0, NULL, &started);
                if (!started) error = process->last_error;
                else if (!win_load(process, storage, width, &child_process) ||
                         !win_load(process, storage + width, width, &child_thread)) status = XXEMUL_STATUS_ADDRESS_FAULT;
            }
            win_global_release(process, win_find_allocation(process, storage));
        }
    }
    if (child_thread) (void)win_close_handle(process, child_thread);
    if (status != XXEMUL_STATUS_OK || error || !(mask & shell_keep_process)) {
        if (child_process) (void)win_close_handle(process, child_process);
        child_process = 0u;
    }
    if (status != XXEMUL_STATUS_OK) return status;
    if (!win_store(process, instance_out, width, error ? win_shell_instance_error(error) : 33u) ||
        !win_store(process, process_out, width, child_process)) {
        if (child_process) (void)win_close_handle(process, child_process);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (error) process->last_error = error;
    else *result = 1u;
    return XXEMUL_STATUS_OK;
}
