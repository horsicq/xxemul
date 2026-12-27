#ifndef CX_RETRO_SCREEN_H
#define CX_RETRO_SCREEN_H

#include "guest_machine.h"

enum { RETRO_COLS = 80, RETRO_ROWS = 25 };

typedef struct retro_screen {
    uint8_t cells[RETRO_ROWS][RETRO_COLS][2];
    unsigned row, column;
    unsigned escape, first, second;
    int second_parameter;
    int dirty;
    int raw_line_feed; /* a line feed keeps the column, as for DOS and CP/M programs */
} retro_screen;

void retro_screen_clear(retro_screen *screen);
void retro_screen_output(void *context, int stream, const void *bytes, size_t size);
xxemul_status retro_screen_publish(const retro_screen *screen, xxemul_devices *devices);

#endif
