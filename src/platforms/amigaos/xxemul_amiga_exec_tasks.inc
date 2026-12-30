/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* A task owns CPU registers and a guest stack. Its signal bits, priority
 * and semaphore requests are visible in the ordinary Exec structures. */
#define EXEC_RESOURCES (EXEC_BASE + 336u)
#define TASK_SLICE 256u

static void store_word(xxemul_amigaos *p, uint32_t address, uint16_t value)
{
    uint8_t bytes[2];
    put16(bytes, value);
    write_guest(p, address, bytes, 2);
}

static amiga_task *exec_task_at(xxemul_amigaos *p, uint32_t address)
{
    amiga_task *task;
    for (task = &p->main_task; task; task = task->next)
        if (task->address == address && task->wait != TASK_REMOVED) return task;
    return NULL;
}

static uint32_t exec_find_task(xxemul_amigaos *p, uint32_t name)
{
    amiga_task *task;
    if (!name) return p->current->address;
    for (task = &p->main_task; task; task = task->next) {
        uint32_t a, b = name;
        if (task->wait == TASK_REMOVED) continue;
        a = get_number(p, task->address + 10, 4);
        while (a && !p->terminal) {
            const uint32_t c = get_number(p, a++, 1);
            if (c != get_number(p, b++, 1)) break;
            if (!c) return task->address;
        }
    }
    return 0;
}

static uint32_t exec_add_task(xxemul_amigaos *p, uint32_t address, uint32_t initial, uint32_t final)
{
    amiga_task *task;
    uint32_t top, lower, upper;
    if (!address || !initial || (initial & 1u) || initial >= p->e->region_size || exec_task_at(p, address)) return 0;
    top = get_number(p, address + 54, 4);
    lower = get_number(p, address + 58, 4);
    upper = get_number(p, address + 62, 4);
    if ((top & 1u) || top < 4 || top - 4 < lower || top > upper || upper > p->e->region_size) return 0;
    task = calloc(1, sizeof(*task));
    if (!task) return 0;
    task->address = address;
    task->cpu.pc = initial;
    task->cpu.a[7] = task->cpu.usp = top - 4;
    store_number(p, top - 4, final ? final : TASK_EXIT_STUB);
    store_number(p, address + 54, top - 4);
    store_byte(p, address + 8, 1); /* NT_TASK */
    store_byte(p, address + 15, 3); /* TS_READY */
    store_word(p, address + 16, 0xffffu);
    store_number(p, address + 18, 0xffffu);
    task->order = ++p->order;
    task->next = p->main_task.next;
    p->main_task.next = task;
    p->reschedule = 1;
    return address;
}

static void exec_remove_task(xxemul_amigaos *p, uint32_t address)
{
    amiga_task *task = address ? exec_task_at(p, address) : p->current;
    uint32_t list;
    if (!task) return;
    if (task->wait == TASK_SEMAPHORE) {
        exec_remove(p, task->cpu.a[7] - 12);
        store_word(p, task->object + 44, (uint16_t)(get_number(p, task->object + 44, 2) - 1));
    }
    task->wait = TASK_REMOVED;
    store_byte(p, task->address + 15, 6);
    while ((list = exec_rem_head(p, task->address + 74)) != 0 && !p->terminal) exec_free_entry(p, list);
    p->reschedule = 1;
}

static uint32_t exec_set_priority(xxemul_amigaos *p, uint32_t address, uint8_t priority)
{
    int8_t old;
    if (!exec_task_at(p, address)) return 0;
    old = (int8_t)get_number(p, address + 9, 1);
    store_byte(p, address + 9, priority);
    p->reschedule = 1;
    return (uint32_t)(int32_t)old;
}

static void exec_block(xxemul_amigaos *p, unsigned wait, uint32_t object)
{
    p->current->wait = wait;
    p->current->object = object;
    store_byte(p, p->current->address + 15, 4); /* TS_WAIT */
    if (wait == TASK_SIGNAL) store_number(p, p->current->address + 22, object);
    p->reschedule = 1;
}

static void exec_init_semaphore(xxemul_amigaos *p, uint32_t sem)
{
    if (!sem) return;
    store_byte(p, sem + 8, 15); /* NT_SIGNALSEM */
    store_word(p, sem + 14, 0);
    exec_list_init(p, sem + 16);
    store_number(p, sem + 40, 0);
    store_word(p, sem + 44, 0xffffu);
}

static uint32_t exec_obtain_semaphore(xxemul_amigaos *p, uint32_t sem, int attempt)
{
    const uint32_t self = p->current->address;
    uint32_t owner, request;
    if (!sem) return 0;
    owner = get_number(p, sem + 40, 4);
    if (owner && owner != self && attempt) return 0;
    store_word(p, sem + 44, (uint16_t)(get_number(p, sem + 44, 2) + 1));
    if (!owner || owner == self) {
        store_number(p, sem + 40, self);
        store_word(p, sem + 14, (uint16_t)(get_number(p, sem + 14, 2) + 1));
        return 1;
    }
    /* A SemaphoreRequest sits below the sleeping task's return address. */
    request = p->e->m68k.a[7] - 12;
    store_number(p, request + 8, self);
    exec_add_tail(p, sem + 16, request);
    exec_block(p, TASK_SEMAPHORE, sem);
    return 0;
}

static void exec_release_semaphore(xxemul_amigaos *p, uint32_t sem)
{
    uint32_t nest, request;
    if (!sem || get_number(p, sem + 40, 4) != p->current->address) return;
    nest = get_number(p, sem + 14, 2);
    if (!nest) return;
    store_word(p, sem + 44, (uint16_t)(get_number(p, sem + 44, 2) - 1));
    store_word(p, sem + 14, (uint16_t)(nest - 1));
    if (nest != 1) return;
    store_number(p, sem + 40, 0);
    request = exec_rem_head(p, sem + 16);
    if (request) {
        amiga_task *task = exec_task_at(p, get_number(p, request + 8, 4));
        if (task && task->wait == TASK_SEMAPHORE && task->object == sem) {
            task->wait = TASK_READY;
            store_byte(p, task->address + 15, 3);
            store_number(p, sem + 40, task->address);
            store_word(p, sem + 14, 1);
            p->reschedule = 1;
        }
    }
}

static void exec_wake_task(xxemul_amigaos *p, amiga_task *task)
{
    uint32_t value;
    if (task->wait == TASK_SIGNAL) {
        value = exec_set_signal(p, task->address, 0, task->object) & task->object;
        if (!value) return;
        store_number(p, task->address + 22, 0);
    } else if (task->wait == TASK_PORT) {
        value = get_number(p, task->object + 20, 4);
        if (!value || value == task->object + 24) return;
    } else return;
    task->cpu.d[0] = value;
    task->wait = TASK_READY;
    store_byte(p, task->address + 15, 3);
}

/* Run after the CPU consumes the trap. A resumed library call continues at
 * the RTS in its own stub. Equal-priority tasks rotate after one slice. */
static void exec_schedule(xxemul_amigaos *p)
{
    amiga_task *task, *best = NULL, **slot;
    int priority = -129;
    p->reschedule = 0;
    if (p->current->wait == TASK_READY && p->current->forbid) {
        if (p->slice >= TASK_SLICE) p->slice = 0;
        return;
    }
    if (p->current->wait != TASK_REMOVED) {
        p->current->cpu = p->e->m68k;
        p->current->cwd = p->cwd;
        p->current->ioerr = p->ioerr;
        store_number(p, p->current->address + 54, p->current->cpu.a[7]);
        if (p->current->wait == TASK_READY) store_byte(p, p->current->address + 15, 3);
        if (p->slice >= TASK_SLICE || p->current->wait != TASK_READY) p->current->order = ++p->order;
    }
    for (;;) {
        for (task = &p->main_task; task; task = task->next) {
            int rank;
            exec_wake_task(p, task);
            if (task->wait != TASK_READY) continue;
            rank = (int8_t)get_number(p, task->address + 9, 1);
            if (rank > priority || (rank == priority && best && task->order < best->order)) {
                best = task;
                priority = rank;
            }
        }
        if (best || !p->timers) break;
        timer_advance(p, p->timers->deadline);
    }
    if (!best) {
        if (p->main_task.wait == TASK_REMOVED) {
            p->exit_code = 0;
            stop(p, XXEMUL_STATUS_HALTED, NULL);
        } else stop(p, XXEMUL_STATUS_HALTED, "exec.library: no runnable task or pending timer");
        return;
    }
    if (p->current != best || p->slice >= TASK_SLICE) p->slice = 0;
    p->current = best;
    p->e->m68k = best->cpu;
    p->cwd = best->cwd;
    p->ioerr = best->ioerr;
    store_number(p, EXEC_BASE + 276, best->address);
    store_byte(p, best->address + 15, 2); /* TS_RUN */
    slot = &p->main_task.next;
    while (*slot) {
        task = *slot;
        if (task->wait != TASK_REMOVED) slot = &task->next;
        else {
            *slot = task->next;
            free(task);
        }
    }
}
