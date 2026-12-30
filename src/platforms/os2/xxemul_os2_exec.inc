/* SPDX-License-Identifier: MIT */
/* Each LX process has its own memory, CPU and loader. Only guest filenames
 * resolved through the OS/2 drive mappings can reach the LX loader. */
static unsigned os2_child_parameters(xxemul_os2 *p, xxemul_os2 *child, const char *path,
                                     uint32_t command, uint32_t environment, int session)
{
    size_t length = 0u;
    uint8_t *table = os2_memory(child, child->arena + OS2_ENV_OFFSET, OS2_HEAP_OFFSET - OS2_ENV_OFFSET);
    child->module_length = strlen(path) + 1u;
    memcpy(child->module_path, path, child->module_length);
    if (command) {
        /* ExecPgm takes a program name and the raw tail. StartSession takes
         * only the tail, leaving the program name supplied by the loader. */
        const char *name = session ? child->command : os2_string(p, command, sizeof(child->command));
        if (!name) return OS2_INVALID_ADDRESS;
        size_t first = strlen(name) + 1u;
        if (first >= sizeof(child->command)) return OS2_BUFFER_OVERFLOW;
        if (!session) {
            memcpy(child->command, name, first);
            command += (uint32_t)first;
        }
        const char *tail = os2_string(p, command, sizeof(child->command) - first);
        if (!tail) return OS2_INVALID_ADDRESS;
        child->command_length = first + strlen(tail) + 1u;
        memcpy(child->command + first, tail, child->command_length - first);
    }
    if (!environment) environment = p->arena + OS2_ENV_OFFSET;
    const size_t capacity = OS2_HEAP_OFFSET - OS2_ENV_OFFSET - child->module_length - child->command_length;
    for (;;) {
        const char *entry = os2_string(p, environment + (uint32_t)length, capacity - length);
        if (!entry) return OS2_INVALID_ADDRESS;
        if (!entry[0]) break;
        size_t n = strlen(entry) + 1u;
        if (n >= capacity - length) return OS2_BUFFER_OVERFLOW;
        memcpy(table + length, entry, n);
        length += n;
    }
    os2_publish_parameters(child, length);
    return OS2_OK;
}

static unsigned os2_start_child(xxemul_os2 *p, uint32_t program, uint32_t command, uint32_t environment,
                                uint32_t error, uint32_t size, int session, os2_child **started)
{
    char full[OS2_PATH_MAX], host[4096];
    const char *name = os2_string(p, program, OS2_PATH_MAX);
    uint8_t *bad = size ? os2_memory(p, error, size) : NULL;
    os2_child *slot = NULL;
    xxemul_status status;
    if (!name || (size && !bad)) return OS2_INVALID_ADDRESS;
    for (unsigned i = 0; i < OS2_CHILD_LIMIT; ++i)
        if (!p->children[i].pid) { slot = &p->children[i]; break; }
    if (!slot || p->root->live_children == OS2_CHILD_LIMIT || p->root->last_pid == UINT32_MAX) return OS2_NOT_ENOUGH_MEMORY;
    unsigned rc = os2_full_path(p, name, full);
    if (!rc) rc = os2_host_path(p, full, host, sizeof(host), 0);
    xxemul *machine = NULL;
    if (!rc) {
        machine = xxemul_create_image_file(XXEMUL_IMAGE_OS2_LX, host, &status);
        if (!machine) rc = status == XXEMUL_STATUS_OUT_OF_MEMORY ? OS2_NOT_ENOUGH_MEMORY :
                           status == XXEMUL_STATUS_IO_ERROR ? OS2_ACCESS_DENIED : 193u; /* ERROR_BAD_EXE_FORMAT */
    }
    if (rc) {
        if (bad) {
            size_t n = strlen(name);
            if (n >= size) n = size - 1u;
            memmove(bad, name, n);
            bad[n] = 0u;
        }
        return rc;
    }
    xxemul_os2 *child = machine->os2;
    status = xxemul_start_process(machine, XXEMUL_IMAGE_OS2_LX, full, p->working_directory, 0, NULL);
    for (unsigned i = 3u; i < 26u && status == XXEMUL_STATUS_OK; ++i) {
        if (p->drive_roots[i]) status = xxemul_os2_mount_drive(machine, (char)('A' + i), p->drive_roots[i]);
    }
    rc = status != XXEMUL_STATUS_OK ? OS2_NOT_ENOUGH_MEMORY : os2_child_parameters(p, child, full, command, environment, session);
    if (rc) {
        xxemul_destroy(machine);
        return rc;
    }
    child->current_disk = p->current_disk;
    memcpy(child->current_dir, p->current_dir, sizeof(child->current_dir));
    child->root = p->root;
    child->pid = ++p->root->last_pid;
    child->elapsed_ms = p->elapsed_ms;
    uint8_t *pib = os2_memory(child, child->arena + OS2_PIB_OFFSET, 8u);
    os2_put32(pib, child->pid);
    os2_put32(pib + 4u, p->pid);
    *slot = (os2_child){.machine = machine, .pid = child->pid};
    *started = slot;
    ++p->root->live_children;
    ++p->running;
    return OS2_OK;
}

static unsigned os2_exec(xxemul_os2 *p, const uint32_t *a)
{
    uint8_t *result = os2_memory(p, a[5], 8u);
    os2_child *child;
    if (!result) return OS2_INVALID_ADDRESS;
    if (a[2] > 2u && a[2] != 4u) return OS2_NOT_SUPPORTED; /* No debugger or load-only mode. */
    unsigned rc = os2_start_child(p, a[6], a[3], a[4], a[0], a[1], 0, &child);
    if (rc) return rc;
    if (!a[2]) {
        p->wait.pid = child->pid;
        p->wait.result = a[5];
    } else {
        child->collect = a[2] == 2u; /* EXEC_ASYNCRESULT */
        os2_put32(result, child->pid);
        os2_put32(result + 4u, 0u);
    }
    return OS2_OK;
}

static unsigned os2_session(xxemul_os2 *p, const uint32_t *a)
{
    uint8_t *sid = os2_memory(p, a[1], 4u), *pid = os2_memory(p, a[2], 4u);
    const uint8_t *data = os2_memory(p, a[0], 2u);
    os2_child *child;
    uint32_t queue = 0u;
    if (!data || !sid || !pid) return OS2_INVALID_ADDRESS;
    unsigned length = data[0] | ((unsigned)data[1] << 8u);
    if (length < 16u || length > 60u) return 461u; /* ERROR_SMG_INVALID_DATA_LENGTH */
    if (!os2_memory(p, a[0], length)) return OS2_INVALID_ADDRESS;
    if (data[2] > 1u || data[3]) return 454u;
    if (data[4] > 1u || data[5]) return 453u;
    if (data[6] || data[7]) return OS2_NOT_SUPPORTED;
    if (length >= 30u && (data[28] > 1u || data[29])) return 493u;
    if (length >= 32u && (data[30] > 3u || data[31])) return 491u;
    if (length >= 24u && os2_get32(data + 20u)) {
        const char *name = os2_string(p, os2_get32(data + 20u), OS2_PATH_MAX);
        if (!name) return OS2_INVALID_ADDRESS;
        for (unsigned i = 0; i < OS2_QUEUE_COUNT; ++i)
            if (p->queues[i].references && os2_equal(p->queues[i].name, name)) queue = OS2_QUEUE_BASE + i;
        if (!queue) return 343u; /* ERROR_QUE_NAME_NOT_EXIST */
        if (p->queues[queue - OS2_QUEUE_BASE].references == UINT32_MAX) return 334u;
    }
    unsigned rc = os2_start_child(p, os2_get32(data + 12u), length >= 20u ? os2_get32(data + 16u) : 0u,
                                  length >= 28u ? os2_get32(data + 24u) : 0u, length >= 60u ? os2_get32(data + 52u) : 0u,
                                  length >= 60u ? os2_get32(data + 56u) : 0u, 1, &child);
    if (rc) return rc;
    child->collect = data[2];
    child->queue = queue;
    if (queue) ++p->queues[queue - OS2_QUEUE_BASE].references;
    os2_put32(sid, child->pid);
    os2_put32(pid, child->pid);
    return OS2_OK;
}

static void os2_collect_child(xxemul_os2 *p, os2_child *child, uint32_t result, uint32_t output)
{
    uint8_t *codes = os2_memory(p, result, 8u);
    os2_put32(codes, 0u); /* TC_EXIT */
    os2_put32(codes + 4u, child->result);
    if (output) os2_put32(os2_memory(p, output, 4u), child->pid);
    child->pid = 0u;
}

static unsigned os2_wait_child(xxemul_os2 *p, const uint32_t *a)
{
    int running = 0;
    if (a[0] > 1u || a[1] > 1u) return OS2_INVALID_PARAMETER;
    if (!os2_memory(p, a[2], 8u) || !os2_memory(p, a[3], 4u)) return OS2_INVALID_ADDRESS;
    for (unsigned i = 0; i < OS2_CHILD_LIMIT; ++i) {
        os2_child *child = &p->children[i];
        if (!child->pid || !child->collect || (a[4] && child->pid != a[4])) continue;
        if (!child->machine) {
            os2_collect_child(p, child, a[2], a[3]);
            return OS2_OK;
        }
        running = 1;
    }
    if (!running) return 128u; /* ERROR_WAIT_NO_CHILDREN */
    if (a[1]) return 129u; /* ERROR_CHILD_NOT_COMPLETE */
    p->wait.pid = a[4];
    p->wait.result = a[2];
    p->wait.output = a[3];
    return OS2_OK;
}

static void os2_finish_child(xxemul_os2 *p, os2_child *child)
{
    child->result = (uint32_t)xxemul_os2_exit_code(child->machine->os2);
    xxemul_destroy(child->machine);
    child->machine = NULL;
    --p->running;
    --p->root->live_children;
    if (child->queue) {
        /* A TermQ packet is two USHORTs in the parent's address space. */
        uint32_t message[] = {child->queue, 0u, 4u, 0u, 0u};
        if (os2_allocate_raw(p, 4u, 0x13u, &message[3]) == OS2_OK) {
            os2_put32(os2_memory(p, message[3], 4u), (child->pid & 0xffffu) | (child->result << 16u));
            if (os2_queue_call(p, 14u, message)) os2_memory_info(p, 304u, message + 3u);
        }
        os2_queue_call(p, 11u, message);
    }
    if (p->wait.result && (p->wait.pid == child->pid || (!p->wait.pid && child->collect))) {
        os2_collect_child(p, child, p->wait.result, p->wait.output);
        memset(&p->wait, 0, sizeof(p->wait));
    } else if (!child->collect) child->pid = 0u;
}

/* Advance at most one guest instruction per outer step. Waiting callers
 * yield every step. Asynchronous children alternate with their parent. */
static int os2_step_child(xxemul_os2 *p, xxemul_status *status)
{
    if (p->parent_turn && !p->wait.result && !p->draining) {
        p->parent_turn = 0;
        return 0;
    }
    os2_child *child;
    do {
        child = p->children + p->next_child;
        p->next_child = (p->next_child + 1u) % OS2_CHILD_LIMIT;
    } while (!child->machine);
    xxemul *machine = child->machine, *parent = p->emulator;
    machine->stream_output = parent->stream_output;
    machine->stream_output_context = parent->stream_output_context;
    machine->console_mode = parent->console_mode;
    machine->key_count = parent->key_count;
    machine->key_head = parent->key_head;
    memcpy(machine->key_queue, parent->key_queue, sizeof(parent->key_queue));
    *status = xxemul_step(machine, NULL);
    parent->key_head = machine->key_head;
    parent->key_count = machine->key_count;
    p->parent_turn = 1;
    if (*status == XXEMUL_STATUS_HALTED) {
        os2_finish_child(p, child);
        *status = p->draining && !p->running ? XXEMUL_STATUS_HALTED : XXEMUL_STATUS_OK;
    } else if (*status != XXEMUL_STATUS_OK && *status != XXEMUL_STATUS_INPUT_REQUIRED) {
        snprintf(p->error, sizeof(p->error), "OS/2 child %s failed (status %u): %.300s",
                 machine->os2->module_path, (unsigned)*status, machine->os2->error);
    }
    return 1;
}
