/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Exec's message ports and IORequest fields live in guest RAM, including
 * queues supplied by the program instead of CreateMsgPort. */
#define EXEC_PORTS (EXEC_BASE + 392u)
#define TIMER_FREQ 709379u
#define TIMER_SECOND UINT64_C(1000000)

typedef struct amiga_timer {
    struct amiga_timer *next;
    uint64_t deadline;
    uint32_t request;
} amiga_timer;

static void store_byte(xxemul_amigaos *p, uint32_t address, uint8_t value)
{
    write_guest(p, address, &value, 1);
}

static uint32_t exec_task(xxemul_amigaos *p)
{
    return get_number(p, EXEC_BASE + 276, 4);
}

static void exec_list_init(xxemul_amigaos *p, uint32_t list)
{
    store_number(p, list, list + 4);
    store_number(p, list + 4, 0);
    store_number(p, list + 8, list);
}

static uint32_t exec_set_signal(xxemul_amigaos *p, uint32_t task, uint32_t value, uint32_t mask)
{
    uint32_t old;
    if (!task) return 0;
    old = get_number(p, task + 26, 4);
    store_number(p, task + 26, (old & ~mask) | (value & mask));
    if ((value & mask) && p->main_task.next) p->reschedule = 1;
    return old;
}

static uint32_t exec_signal_bit(xxemul_amigaos *p, int8_t bit, int acquire)
{
    const uint32_t task = exec_task(p), used = get_number(p, task + 18, 4);
    uint32_t mask;
    if (acquire && bit == -1) {
        for (bit = 31; bit >= 0 && (used & (1u << bit)); --bit) {}
    }
    if (bit < 0 || bit > 31) return UINT32_MAX;
    mask = 1u << bit;
    if (acquire && (used & mask)) return UINT32_MAX;
    store_number(p, task + 18, acquire ? used | mask : used & ~mask);
    if (acquire) exec_set_signal(p, task, 0, mask);
    return (uint32_t)bit;
}

static uint32_t exec_create_port(xxemul_amigaos *p)
{
    const uint32_t bit = exec_signal_bit(p, -1, 1);
    uint32_t port;
    if (bit == UINT32_MAX) return 0;
    port = allocate(p, 34, 0x10001u);
    if (!port) {
        exec_signal_bit(p, (int8_t)bit, 0);
        return 0;
    }
    store_byte(p, port + 8, 4); /* NT_MSGPORT, PA_SIGNAL */
    store_byte(p, port + 15, (uint8_t)bit);
    store_number(p, port + 16, exec_task(p));
    exec_list_init(p, port + 20);
    return port;
}

static void exec_add_port(xxemul_amigaos *p, uint32_t port)
{
    uint32_t node, previous = EXEC_PORTS;
    int8_t priority;
    if (!port) return;
    priority = (int8_t)get_number(p, port + 9, 1);
    node = get_number(p, previous, 4);
    while (node && node != EXEC_PORTS + 4 && !p->terminal) {
        if (node == port) return;
        if ((int8_t)get_number(p, node + 9, 1) < priority) break;
        previous = node;
        node = get_number(p, previous, 4);
    }
    store_byte(p, port + 8, 4);
    exec_list_init(p, port + 20);
    exec_insert(p, EXEC_PORTS, port, previous);
}

static void exec_put_msg(xxemul_amigaos *p, uint32_t port, uint32_t message, int reply)
{
    if (!message) return;
    store_byte(p, message + 8, reply ? (port ? 7 : 6) : 5);
    if (!port) return;
    exec_add_tail(p, port + 20, message);
    if (!(get_number(p, port + 14, 1) & 3u)) { /* PA_SIGNAL */
        const uint32_t bit = get_number(p, port + 15, 1);
        if (bit < 32) exec_set_signal(p, get_number(p, port + 16, 4), 1u << bit, 1u << bit);
    }
}

static void exec_reply_msg(xxemul_amigaos *p, uint32_t message)
{
    if (message) exec_put_msg(p, get_number(p, message + 14, 4), message, 1);
}

static uint32_t exec_create_request(xxemul_amigaos *p, uint32_t port, uint32_t size)
{
    uint32_t request;
    if (!port || size < 32 || size > UINT16_MAX) return 0;
    request = allocate(p, size, 0x10001u);
    if (request) {
        store_byte(p, request + 8, 7);
        store_number(p, request + 14, port);
        store_number(p, request + 18, size << 16);
    }
    return request;
}

static uint32_t exec_open_device(xxemul_amigaos *p, uint32_t name, uint32_t unit, uint32_t request)
{
    char device[256];
    int opened;
    if (!request) return UINT32_MAX;
    opened = name && guest_string(p, name, device, sizeof(device)) && !strcmp(device, "timer.device") && unit <= 4;
    store_number(p, request + 20, opened ? TIMER_BASE : 0);
    store_number(p, request + 24, opened ? TIMER_BASE + 64 + unit * 4 : 0);
    store_byte(p, request + 31, opened ? 0 : 255); /* IOERR_OPENFAIL */
    return opened ? 0 : UINT32_MAX;
}

static uint64_t timer_read_time(xxemul_amigaos *p, uint32_t at)
{
    return get_number(p, at, 4) * TIMER_SECOND + get_number(p, at + 4, 4);
}

static void timer_write_time(xxemul_amigaos *p, uint32_t at, uint64_t value)
{
    store_number(p, at, (uint32_t)(value / TIMER_SECOND));
    store_number(p, at + 4, (uint32_t)(value % TIMER_SECOND));
}

static uint64_t timer_ticks(uint64_t us)
{
    return us / TIMER_SECOND * TIMER_FREQ + us % TIMER_SECOND * TIMER_FREQ / TIMER_SECOND;
}

static void timer_reply(xxemul_amigaos *p, uint32_t request, int error)
{
    store_byte(p, request + 31, (uint8_t)error);
    if (get_number(p, request + 28, 2) == 9) timer_write_time(p, request + 32, 0);
    exec_reply_msg(p, request);
}

/* Delay and waits advance the same virtual clock. Queue equal deadlines in
 * submission order and deliver replies only after their time has elapsed. */
static void timer_advance(xxemul_amigaos *p, uint64_t now)
{
    p->elapsed = now;
    while (p->timers && p->timers->deadline <= now) {
        amiga_timer *timer = p->timers;
        p->timers = timer->next;
        timer_reply(p, timer->request, 0);
        free(timer);
    }
}

static uint32_t exec_wait(xxemul_amigaos *p, uint32_t mask)
{
    const uint32_t task = exec_task(p);
    uint32_t value;
    for (;;) {
        value = exec_set_signal(p, task, 0, mask) & mask;
        if (value || !p->timers || p->main_task.next) return value;
        timer_advance(p, p->timers->deadline);
    }
}

static uint32_t exec_wait_port(xxemul_amigaos *p, uint32_t port)
{
    uint32_t head;
    if (!port) return 0;
    while ((head = get_number(p, port + 20, 4)) == port + 24) {
        const uint32_t bit = get_number(p, port + 15, 1);
        if (bit > 31 || !exec_wait(p, 1u << bit)) return 0;
    }
    return head;
}

static uint32_t exec_io(xxemul_amigaos *p, unsigned lvo, uint32_t request)
{
    amiga_timer **slot = &p->timers;
    uint32_t command, unit;
    int error = 0;
    if (!request) return UINT32_MAX;
    while (*slot && (*slot)->request != request) slot = &(*slot)->next;
    if (lvo == 468) return *slot ? 0 : request; /* CheckIO */
    if (lvo == 474) { /* WaitIO */
        if (*slot) timer_advance(p, (*slot)->deadline);
        if (get_number(p, request + 8, 1) == 7) {
            exec_remove(p, request);
            store_number(p, request, 0);
            store_number(p, request + 4, 0);
        }
        return (uint32_t)(int32_t)(int8_t)get_number(p, request + 31, 1);
    }
    if (*slot) {
        amiga_timer *timer = *slot;
        *slot = timer->next;
        free(timer);
        if (lvo == 480) timer_reply(p, request, -2); /* IOERR_ABORTED */
    }
    if (lvo == 480) return 0;
    if (lvo == 450 || lvo == 660) {
        if (lvo == 660) release(p, request);
        else {
            store_number(p, request + 20, 0);
            store_number(p, request + 24, 0);
        }
        return 0;
    }
    command = get_number(p, request + 28, 2);
    unit = (get_number(p, request + 24, 4) - TIMER_BASE - 64) / 4;
    store_byte(p, request + 8, 5);
    store_byte(p, request + 30, lvo == 456 ? 1 : 0);
    store_byte(p, request + 31, 0);
    if (get_number(p, request + 20, 4) != TIMER_BASE || unit > 4) error = -1;
    else if (get_number(p, request + 18, 2) < 40) error = -4; /* IOERR_BADLENGTH */
    else if (command == 10) timer_write_time(p, request + 32, p->epoch + p->elapsed);
    else if (command == 11) p->epoch = timer_read_time(p, request + 32) - p->elapsed;
    else if (command == 9) {
        uint64_t delay;
        if (unit == 2 || unit == 4) {
            uint64_t ticks = (uint64_t)get_number(p, request + 32, 4) << 32 | get_number(p, request + 36, 4);
            if (unit == 4) ticks = ticks > timer_ticks(p->elapsed) ? ticks - timer_ticks(p->elapsed) : 0;
            delay = ticks / TIMER_FREQ * TIMER_SECOND + (ticks % TIMER_FREQ * TIMER_SECOND + TIMER_FREQ - 1) / TIMER_FREQ;
        } else {
            delay = timer_read_time(p, request + 32);
            if (unit == 3) delay = delay > p->epoch + p->elapsed ? delay - p->epoch - p->elapsed : 0;
            if (unit == 1) delay = (delay + 19999) / 20000 * 20000;
        }
        if (lvo == 456) {
            timer_advance(p, p->elapsed + delay);
            timer_write_time(p, request + 32, 0);
        } else if (delay) {
            amiga_timer *timer = malloc(sizeof(*timer));
            if (timer) {
                timer->deadline = p->elapsed + delay;
                timer->request = request;
                slot = &p->timers;
                while (*slot && (*slot)->deadline <= timer->deadline) slot = &(*slot)->next;
                timer->next = *slot;
                *slot = timer;
                return 0;
            }
            error = -6;
        }
    } else error = -3; /* IOERR_NOCMD */
    if (lvo == 462) timer_reply(p, request, error);
    else store_byte(p, request + 31, (uint8_t)error);
    return (uint32_t)error;
}

static void timer_call(xxemul_amigaos *p, unsigned lvo)
{
    xxemul_m68k_state *r = &p->e->m68k;
    const uint32_t dest = r->a[0];
    const uint64_t ticks = timer_ticks(p->elapsed);
    if (lvo == 60) {
        store_number(p, dest, (uint32_t)(ticks >> 32));
        store_number(p, dest + 4, (uint32_t)ticks);
        r->d[0] = TIMER_FREQ;
    } else if (lvo == 66) timer_write_time(p, dest, p->epoch + p->elapsed);
    else if (lvo == 42 || lvo == 48 || lvo == 54) {
        const uint64_t a = timer_read_time(p, dest), b = timer_read_time(p, r->a[1]);
        if (lvo == 42) timer_write_time(p, dest, a + b);
        else if (lvo == 48) timer_write_time(p, dest, a + (UINT64_C(0x100000000) * TIMER_SECOND) - b);
        else r->d[0] = a > b ? UINT32_MAX : a < b;
    } else stop(p, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "timer.device: unsupported LVO");
}
