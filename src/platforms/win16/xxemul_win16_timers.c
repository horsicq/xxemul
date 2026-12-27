/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"

enum { MINIMUM_TIMER_INTERVAL = 55 };

uint16_t win16_set_timer(xxemul_win16 *process, uint16_t window, uint16_t id,
                         uint16_t interval, uint32_t procedure)
{
    if ((window && window != process->window_handle && !win16_resource_window_exists(process, window)) ||
        (procedure && !win16_guest_code(process, procedure))) return 0u;
    win16_timer *available = NULL, *timer = NULL;
    for (unsigned i = 0u; i < WIN16_TIMER_COUNT; ++i) {
        win16_timer *entry = &process->timers[i];
        if (!entry->period) {
            if (!available) available = entry;
        } else if (entry->hwnd == window && entry->id == id) {
            timer = entry;
            break;
        }
    }

    if (!timer) {
        if (!available) return 0u;
        timer = available;
        if (!window) {
            /* Thread timers use a generated ID unless the requested ID reset an existing timer. */
            for (id = 1u;; ++id) {
                unsigned i = 0u;
                while (i < WIN16_TIMER_COUNT && (!process->timers[i].period ||
                       process->timers[i].hwnd || process->timers[i].id != id)) ++i;
                if (i == WIN16_TIMER_COUNT) break;
            }
        }
    }
    uint16_t period = interval < MINIMUM_TIMER_INTERVAL ? MINIMUM_TIMER_INTERVAL : interval;
    (void)win16_tick_count(process);
    *timer = (win16_timer){process->clock_elapsed_ms + period, procedure, window, id, period};
    return id ? id : 1u;
}

int win16_kill_timer(xxemul_win16 *process, uint16_t window, uint16_t id)
{
    for (unsigned i = 0u; i < WIN16_TIMER_COUNT; ++i) {
        win16_timer *timer = &process->timers[i];
        if (timer->period && timer->hwnd == window && timer->id == id) {
            timer->period = 0u;
            return 1;
        }
    }
    return 0;
}

void win16_discard_window_timers(xxemul_win16 *process, uint16_t window)
{
    if (!window) return;
    for (unsigned i = 0u; i < WIN16_TIMER_COUNT; ++i)
        if (process->timers[i].hwnd == window) process->timers[i].period = 0u;
}

int win16_receive_timer(xxemul_win16 *process, const win16_message_filter *filter, int wait, int remove,
                        win16_message *message)
{
    (void)win16_tick_count(process);
    win16_timer *next = NULL;
    for (unsigned i = 0u; i < WIN16_TIMER_COUNT; ++i) {
        win16_timer *timer = &process->timers[i];
        if (!timer->period || (next && next->deadline <= timer->deadline) ||
            (!wait && timer->deadline > process->clock_elapsed_ms)) continue;
        win16_message candidate = {timer->hwnd, WIN16_WM_TIMER, timer->id, timer->procedure, 0u, 0, 0, 0u};
        if (!win16_message_matches(filter, &candidate)) continue;
        next = timer;
        *message = candidate;
    }
    if (!next) return 0;
    /* A blocked guest can advance to its next timer without requiring host input. */
    if (next->deadline > process->clock_elapsed_ms) process->clock_elapsed_ms = next->deadline;
    message->time = (uint32_t)process->clock_elapsed_ms;
    if (remove) next->deadline = process->clock_elapsed_ms + next->period;
    return 1;
}
