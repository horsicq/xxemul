/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_messages.h"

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

win16_message_result win16_messages_receive(win16_message_queue *queue,
                                             const win16_message_filter *filter, int remove,
                                             uint8_t *quit_pending, uint16_t quit_code, uint32_t time,
                                             win16_message *message)
{
    for (unsigned index = 0; index < queue->count; ++index) {
        if (!win16_message_matches(filter, &queue->entries[index]))
            continue;
        *message = queue->entries[index];
        if (remove) {
            --queue->count;
            memmove(&queue->entries[index], &queue->entries[index + 1],
                    (queue->count - index) * sizeof(queue->entries[0]));
        }
        return message->id == WIN16_WM_QUIT ? WIN16_MESSAGE_QUIT : WIN16_MESSAGE_READY;
    }

    if (!*quit_pending)
        return WIN16_MESSAGE_NONE;
    memset(message, 0, sizeof(*message));
    message->id = WIN16_WM_QUIT;
    message->wparam = quit_code;
    message->time = time;
    if (remove)
        *quit_pending = 0;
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
