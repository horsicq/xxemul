/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_INTERNAL_WIN16_MESSAGES_H
#define XXEMUL_INTERNAL_WIN16_MESSAGES_H

#include <stdint.h>

struct xxemul_win16;

enum {
    WIN16_MSG16_SIZE = 18,
    WIN16_MESSAGE_QUEUE_CAPACITY = 64,
    WIN16_WM_QUIT = 0x0012,
    WIN16_WM_TIMER = 0x0113,
    WIN16_PM_NOREMOVE = 0x0000,
    WIN16_PM_REMOVE = 0x0001,
    WIN16_PM_NOYIELD = 0x0002
};

typedef struct win16_message {
    uint16_t hwnd;
    uint16_t id;
    uint16_t wparam;
    uint32_t lparam;
    uint32_t time;
    int16_t x;
    int16_t y;
    uint8_t mouse_input;
} win16_message;

typedef struct win16_message_filter {
    uint16_t hwnd;
    uint16_t min_id;
    uint16_t max_id;
    int (*is_child)(void *context, uint16_t parent, uint16_t target);
    void *context;
    uint8_t ignore_mouse_input;
} win16_message_filter;

typedef struct win16_message_queue {
    win16_message entries[WIN16_MESSAGE_QUEUE_CAPACITY];
    unsigned count;
} win16_message_queue;

typedef struct win16_broadcast_queue {
    win16_message *entries;
    unsigned count, capacity;
} win16_broadcast_queue;

typedef enum win16_message_result {
    WIN16_MESSAGE_NONE,
    WIN16_MESSAGE_READY,
    WIN16_MESSAGE_QUIT
} win16_message_result;

int win16_messages_post(win16_message_queue *queue, const win16_message *message);
int win16_messages_defer_broadcast(win16_broadcast_queue *queue, const win16_message *message);
int win16_message_matches(const win16_message_filter *filter, const win16_message *message);
win16_message_result win16_messages_receive(struct xxemul_win16 *process, const win16_message_filter *filter,
                                            int remove, uint32_t time, win16_message *message);
void win16_message_encode(uint8_t guest[WIN16_MSG16_SIZE], const win16_message *message);
void win16_message_decode(win16_message *message, const uint8_t guest[WIN16_MSG16_SIZE]);

#endif
