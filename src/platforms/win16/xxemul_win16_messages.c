/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_messages.h"

#include <stdlib.h>
#include <string.h>

int win16_message_matches(const win16_message_filter *filter, const win16_message *message)
{
    if (message->id == WIN16_WM_QUIT)
        return 1;
    if (filter->ignore_mouse_input && message->mouse_input) return 0;
    if ((filter->min_id || filter->max_id)
        && (message->id < filter->min_id || message->id > filter->max_id))
        return 0;
    if (filter->hwnd == UINT16_MAX)
        return message->hwnd == 0;
    return !filter->hwnd || filter->hwnd == message->hwnd
        || (message->hwnd && filter->is_child
            && filter->is_child(filter->context, filter->hwnd, message->hwnd));
}

int win16_messages_post(win16_message_queue *queue, const win16_message *message)
{
    if (queue->count == WIN16_MESSAGE_QUEUE_CAPACITY)
        return 0;
    queue->entries[queue->count++] = *message;
    return 1;
}

int win16_messages_defer_broadcast(win16_broadcast_queue *queue, const win16_message *message)
{
    enum { INITIAL_CAPACITY = 16, BROADCAST_LIMIT = 16384 };
    if (queue->count == queue->capacity) {
        if (queue->capacity == BROADCAST_LIMIT) return 0;
        unsigned capacity = queue->capacity ? queue->capacity * 2u : INITIAL_CAPACITY;
        win16_message *entries = realloc(queue->entries, capacity * sizeof(*entries));
        if (!entries) return 0;
        queue->entries = entries;
        queue->capacity = capacity;
    }
    queue->entries[queue->count++] = *message;
    return 1;
}

static int take_message(win16_message *entries, unsigned *count, const win16_message_filter *filter,
                        int remove, win16_message *message)
{
    for (unsigned index = 0; index < *count; ++index) {
        if (!win16_message_matches(filter, &entries[index]))
            continue;
        *message = entries[index];
        if (remove) {
            --*count;
            memmove(&entries[index], &entries[index + 1], (*count - index) * sizeof(*entries));
        }
        return 1;
    }
    return 0;
}

win16_message_result win16_messages_receive(xxemul_win16 *process, const win16_message_filter *filter,
                                            int remove, uint32_t time, win16_message *message)
{
    if (take_message(process->broadcasts.entries, &process->broadcasts.count, filter, remove, message) ||
        take_message(process->messages.entries, &process->messages.count, filter, remove, message))
        return message->id == WIN16_WM_QUIT ? WIN16_MESSAGE_QUIT : WIN16_MESSAGE_READY;

    if (!process->quitting)
        return WIN16_MESSAGE_NONE;
    memset(message, 0, sizeof(*message));
    message->id = WIN16_WM_QUIT;
    message->wparam = process->quit_code;
    message->time = time;
    if (remove)
        process->quitting = 0;
    return WIN16_MESSAGE_QUIT;
}

void win16_message_encode(uint8_t guest[WIN16_MSG16_SIZE], const win16_message *message)
{
    win16_put16(guest, message->hwnd);
    win16_put16(guest + 2, message->id);
    win16_put16(guest + 4, message->wparam);
    win16_put32(guest + 6, message->lparam);
    win16_put32(guest + 10, message->time);
    win16_put16(guest + 14, (uint16_t)message->x);
    win16_put16(guest + 16, (uint16_t)message->y);
}

void win16_message_decode(win16_message *message, const uint8_t guest[WIN16_MSG16_SIZE])
{
    message->hwnd = win16_u16(guest);
    message->id = win16_u16(guest + 2);
    message->wparam = win16_u16(guest + 4);
    message->lparam = win16_u32(guest + 6);
    message->time = win16_u32(guest + 10);
    message->x = (int16_t)win16_u16(guest + 14);
    message->y = (int16_t)win16_u16(guest + 16);
    message->mouse_input = 0u;
}
