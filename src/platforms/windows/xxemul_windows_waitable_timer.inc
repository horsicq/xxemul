static int win_tp_deadline(xxemul_windows *process, uint64_t address, uint64_t *deadline);

static uint64_t win_waitable_timer(xxemul_windows *p, const char *name, const uint64_t *a)
{
    if (win_prefix(name, "Create")) {
        int extended = win_prefix(name, "CreateWaitableTimerEx");
        if (extended && ((uint32_t)a[2] & ~3u)) { p->last_error = 87u; return 0u; }
        return win_create_sync_named(p, WIN_HANDLE_TIMER, extended ? a[2] & 1u : (uint32_t)a[1], 0u,
                                     extended ? a[1] : a[2], win_suffix(name, "W"));
    }
    if (win_prefix(name, "Open"))
        return win_sync_named(p, WIN_HANDLE_TIMER, 0u, 0u, a[2], win_suffix(name, "W"), 1);
    win_handle *timer = win_handle_at(p, a[0]);
    if (!timer || timer->kind != WIN_HANDLE_TIMER) { p->last_error = 6u; return 0u; }
    if (win_equal(name, "CancelWaitableTimer")) {
        if (timer->timer_armed) --p->waitable_timers;
        timer->timer_armed = 0u;
        return 1u;
    }
    uint64_t deadline;
    if (!a[1] || (int32_t)a[2] < 0) { p->last_error = 87u; return 0u; }
    if (a[3]) { p->last_error = 50u; return 0u; } /* Timer APCs are not modeled. */
    if (!win_tp_deadline(p, a[1], &deadline)) { p->last_error = 998u; return 0u; }
    if (!timer->timer_armed) ++p->waitable_timers;
    timer->timer_armed = 1u;
    timer->signaled = 0u;
    timer->timer_period = (uint32_t)a[2];
    timer->timer_deadline = deadline;
    return 1u;
}

static void win_waitable_schedule(xxemul_windows *p, uint64_t *earliest)
{
    if (!p->waitable_timers) return;
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *timer = p->handles + i;
        if (timer->kind != WIN_HANDLE_TIMER || !timer->timer_armed) continue;
        if (timer->timer_deadline <= p->scheduler_tick) {
            timer->signaled = 1u;
            if (!timer->timer_period) {
                timer->timer_armed = 0u;
                --p->waitable_timers;
                continue;
            }
            timer->timer_deadline = p->scheduler_tick + timer->timer_period;
        }
        if (timer->timer_deadline < *earliest) *earliest = timer->timer_deadline;
    }
}
