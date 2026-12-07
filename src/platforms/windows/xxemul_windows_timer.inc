/* SPDX-License-Identifier: MIT */

static win_gui_object *win_window_timer_object(xxemul_windows *process, win_window_timer *timer)
{
    if (!timer->period) return NULL;
    win_gui_object *window = win_hwnd_at(process, timer->window);
    if (window && !window->destroying && window->generation == timer->generation) return window;
    memset(timer, 0, sizeof(*timer));
    return NULL;
}

static uint64_t win_window_timer_now(const xxemul_windows *process)
{
    return process->tick_clock / 1000u;
}

static void win_window_timer_set(xxemul_windows *process, const uint64_t *args, int create, uint64_t *result)
{
    win_gui_object *window = win_hwnd_at(process, args[0]);
    if (!args[0] || (create && args[3])) { process->last_error = 120u; return; }
    if (!window || window->destroying || window->owner_id != process->threads[process->thread_current].id) {
        process->last_error = 1400u;
        return;
    }
    if (!args[1]) { process->last_error = 87u; return; }

    win_window_timer *available = NULL;
    for (size_t i = 0u; i < WIN_WINDOW_TIMERS; ++i) {
        win_window_timer *timer = &process->window_timers[i];
        if (!win_window_timer_object(process, timer)) {
            if (!available) available = timer;
        } else if (timer->window == args[0] && timer->id == args[1]) {
            if (!create) {
                memset(timer, 0, sizeof(*timer));
                *result = 1u;
                return;
            }
            available = timer;
            break;
        }
    }
    if (!create) return;
    if (!available) { process->last_error = 8u; return; }
    uint32_t period = (uint32_t)args[2];
    if (period < 10u) period = 10u;
    if (period > INT32_MAX) period = INT32_MAX;
    *available = (win_window_timer){args[0], window->generation, args[1], win_window_timer_now(process) + period, window->owner_id, period};
    *result = args[1];
}

static int win_window_message_in_window(xxemul_windows *process, uint64_t window, uint64_t filter)
{
    for (size_t depth = 0u; window && depth < WIN_GUI_OBJECTS; ++depth) {
        if (window == filter) return 1;
        const win_gui_object *object = win_hwnd_at(process, window);
        window = object ? object->parent : 0u;
    }
    return 0;
}

static win_window_timer *win_window_timer_next(xxemul_windows *process, const uint64_t *filter)
{
    uint64_t thread_only = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
    uint64_t window = filter ? filter[1] : 0u;
    uint32_t lower = filter ? (uint32_t)filter[2] : 0u;
    uint32_t upper = filter ? (uint32_t)filter[3] : 0u;
    if (window == thread_only || ((lower || upper) && (0x113u < lower || 0x113u > upper))) return NULL;

    uint32_t owner = process->threads[process->thread_current].id;
    win_window_timer *next = NULL;
    for (size_t i = 0u; i < WIN_WINDOW_TIMERS; ++i) {
        win_window_timer *timer = &process->window_timers[i];
        if (!win_window_timer_object(process, timer) || timer->owner != owner ||
            (window && !win_window_message_in_window(process, timer->window, window))) continue;
        if (!next || timer->deadline < next->deadline) next = timer;
    }
    return next;
}
