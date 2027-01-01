/* Release API sets and the debug runtime keep separate handler state. */
static unsigned win_ucrt_new_handler_runtime(const char *module)
{
    return (unsigned)(win_equal(module, "ucrtbased.dll") || win_equal(module, "msvcp140d.dll"));
}

static uint64_t win_ucrt_new_handler_target(const win_new_handler_state *state, int bridge, uint8_t *cpp)
{
    *cpp = (uint8_t)(bridge || (state->bridge && state->handler == state->bridge));
    return *cpp ? state->cpp_handler : state->handler;
}

static xxemul_status win_ucrt_new_handler_start(xxemul_windows *process, unsigned runtime, uint64_t size,
                                               uint64_t target, uint8_t cpp, int retry)
{
    if (process->fls_pending) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    win_fls_frame *frame = win_fls_new_frame(process, WIN_FLS_CRT_NEW_HANDLER);
    if (!frame) return XXEMUL_STATUS_LIMIT_REACHED;
    frame->callback = target;
    frame->values[0] = size;
    frame->new_handler_runtime = (uint8_t)runtime;
    frame->new_handler_cpp = cpp;
    frame->new_handler_retry = (uint8_t)retry;
    process->fls_pending = (uint8_t)(frame - process->fls_frames + 1u);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_debug_alloc(xxemul_windows *process, uint64_t size, uint32_t type, uint64_t file,
                                         uint32_t line, int clear, win_format_buffer *reports, uint64_t *result);
static xxemul_status win_crt_debug_reports(xxemul_windows *process, win_format_buffer *reports, int internal, uint64_t *result);

/* The debug runtime returns a tracked _NORMAL_BLOCK. A zero result means no memory. */
static xxemul_status win_ucrt_allocate(xxemul_windows *process, unsigned runtime, uint64_t size, uint64_t *result)
{
    *result = 0u;
    if (!runtime) {
        *result = win_program_heap_alloc(process, size, 0);
        return XXEMUL_STATUS_OK;
    }
    win_format_buffer reports = {0};
    const xxemul_status status = win_crt_debug_alloc(process, size, 1u, 0u, 0u, 0, &reports, result);
    if (status == XXEMUL_STATUS_OK) return win_crt_debug_reports(process, &reports, 1, result);
    free(reports.bytes);
    return status;
}

static xxemul_status win_ucrt_new_handler_finish(xxemul_windows *process, win_fls_frame *frame,
                                                uint64_t callback_result, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    const int try_again = frame->new_handler_cpp || (uint32_t)callback_result != 0u;
    uint64_t result = (uint64_t)try_again;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (frame->new_handler_retry) {
        const uint64_t size = frame->values[0];
        const win_new_handler_state *state = &process->ucrt_new_handlers[frame->new_handler_runtime];
        result = 0u;
        if (try_again) status = win_ucrt_allocate(process, frame->new_handler_runtime, size, &result);
        if (status == XXEMUL_STATUS_OK && !result && try_again && state->mode) {
            frame->callback = win_ucrt_new_handler_target(state, 0, &frame->new_handler_cpp);
            if (frame->callback) {
                status = win_fls_invoke(process, frame, frame->callback, 0u, info);
                if (status == XXEMUL_STATUS_OK) return status;
            }
        }
        if (!result && status == XXEMUL_STATUS_OK) status = win_crt_errno(process, 12u); /* ENOMEM */
    }
    process->threads[process->thread_current].fls_top = frame->previous;
    memset(frame, 0, sizeof(*frame));
    if (emulator->arch == XXEMUL_ARCH_ARM) emulator->arm.gpr[0] = result;
    else emulator->x86.gpr[XXEMUL_X86_RAX] = result;
    return status;
}

static xxemul_status win_ucrt_malloc(xxemul_windows *process, const char *module, uint64_t size, uint64_t *result)
{
    const unsigned runtime = win_ucrt_new_handler_runtime(module);
    const uint64_t max_size = (win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX) - 31u;
    /* The debug allocator calls the handler even for an oversized request. */
    if (size > max_size && !runtime) return win_crt_errno(process, 12u);
    const win_new_handler_state *state = &process->ucrt_new_handlers[runtime];
    if (!size && !runtime) size = 1u;
    if (size <= max_size) {
        const xxemul_status status = win_ucrt_allocate(process, runtime, size, result);
        if (status != XXEMUL_STATUS_OK || *result) return status;
    }
    uint8_t cpp;
    const uint64_t target = win_ucrt_new_handler_target(state, 0, &cpp);
    if (!state->mode || !target) return win_crt_errno(process, 12u);
    return win_ucrt_new_handler_start(process, runtime, size, target, cpp, 1);
}

static xxemul_status win_ucrt_new_handler_api(xxemul_windows *process, const win_api *api, const char *name,
                                             const uint64_t *arg, uint64_t *result)
{
    const unsigned runtime = win_ucrt_new_handler_runtime(api->module);
    win_new_handler_state *state = &process->ucrt_new_handlers[runtime];
    if (!strcmp(name, "_set_new_mode")) {
        if ((uint32_t)arg[0] > 1u) {
            *result = UINT32_MAX;
            return win_crt_invalid_errno(process, api->module, 22u); /* EINVAL */
        }
        *result = state->mode;
        state->mode = (uint8_t)arg[0];
    } else if (!strcmp(name, "_query_new_mode")) {
        *result = state->mode;
    } else if (!strcmp(name, "_set_new_handler")) {
        *result = state->handler;
        state->handler = arg[0];
    } else if (!strcmp(name, "_query_new_handler")) {
        *result = state->handler;
    } else if (!strcmp(name, WIN_CXX_GET_NEW_HANDLER)) {
        *result = state->cpp_handler;
    } else if (!strcmp(name, WIN_CXX_SET_NEW_HANDLER)) {
        if (arg[0] && !state->bridge) {
            state->bridge = win_resolve(process, api->module, WIN_CXX_NEW_HANDLER_BRIDGE);
            if (!state->bridge) return XXEMUL_STATUS_LIMIT_REACHED;
        }
        *result = state->cpp_handler;
        state->cpp_handler = arg[0];
        state->handler = arg[0] ? state->bridge : 0u;
    } else {
        uint8_t cpp;
        const uint64_t target = win_ucrt_new_handler_target(state, !strcmp(name, WIN_CXX_NEW_HANDLER_BRIDGE), &cpp);
        if (target) return win_ucrt_new_handler_start(process, runtime, arg[0], target, cpp, 0);
    }
    return XXEMUL_STATUS_OK;
}
