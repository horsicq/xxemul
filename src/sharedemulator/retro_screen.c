#include "retro_screen.h"
#include <xxemul/xxemul.h>

#include <string.h>

static void erase_cells(retro_screen *screen, unsigned start, unsigned end)
{
    while (start < end) {
        uint8_t *cell = screen->cells[start / RETRO_COLS][start % RETRO_COLS];
        cell[0] = ' ';
        cell[1] = 7;
        ++start;
    }
}

void retro_screen_clear(retro_screen *screen)
{
    memset(screen, 0, sizeof(*screen));
    erase_cells(screen, 0, RETRO_ROWS * RETRO_COLS);
    screen->dirty = 1;
}

static unsigned limit(unsigned value, unsigned max)
{
    return value > max ? max : value;
}

static unsigned move_back(unsigned position, unsigned count)
{
    return position > count ? position - count : 0;
}

static void cursor_advance(retro_screen *screen)
{
    if (screen->column == RETRO_COLS) {
        screen->column = 0;
        ++screen->row;
    }
    if (screen->row == RETRO_ROWS) {
        memmove(screen->cells[0], screen->cells[1], sizeof(screen->cells) - sizeof(screen->cells[0]));
        erase_cells(screen, (RETRO_ROWS - 1) * RETRO_COLS, RETRO_ROWS * RETRO_COLS);
        --screen->row;
    }
}

static void csi(retro_screen *screen, unsigned char byte)
{
    unsigned count = screen->first ? screen->first : 1;
    unsigned cursor = screen->row * RETRO_COLS + screen->column;
    unsigned row_end = (screen->row + 1) * RETRO_COLS;
    switch (byte) {
    case 'A': screen->row = move_back(screen->row, count); break;
    case 'B': screen->row = limit(screen->row + count, RETRO_ROWS - 1); break;
    case 'C': screen->column = limit(screen->column + count, RETRO_COLS - 1); break;
    case 'D': screen->column = move_back(screen->column, count); break;
    case 'G': screen->column = limit(count - 1, RETRO_COLS - 1); break;
    case 'H':
    case 'f':
        screen->row = limit(count - 1, RETRO_ROWS - 1);
        screen->column = limit(screen->second ? screen->second - 1 : 0, RETRO_COLS - 1);
        break;
    case 'J':
        if (screen->first == 2) erase_cells(screen, 0, RETRO_ROWS * RETRO_COLS);
        else if (screen->first == 1) erase_cells(screen, 0, cursor + 1);
        else erase_cells(screen, cursor, RETRO_ROWS * RETRO_COLS);
        break;
    case 'K':
        if (screen->first == 2) erase_cells(screen, row_end - RETRO_COLS, row_end);
        else if (screen->first == 1) erase_cells(screen, row_end - RETRO_COLS, cursor + 1);
        else erase_cells(screen, cursor, row_end);
        break;
    }
}

static void screen_byte(retro_screen *screen, unsigned char byte)
{
    switch (screen->escape) {
    case 1:
        screen->escape = 0;
        switch (byte) {
        case '[':
            screen->escape = 2;
            screen->first = screen->second = 0;
            screen->second_parameter = 0;
            break;
        case 'Y':
        case '=': screen->escape = 3; break;
        case 'A': screen->row = move_back(screen->row, 1); break;
        case 'B': screen->row = limit(screen->row + 1, RETRO_ROWS - 1); break;
        case 'C': screen->column = limit(screen->column + 1, RETRO_COLS - 1); break;
        case 'D': screen->column = move_back(screen->column, 1); break;
        case 'H': screen->row = screen->column = 0; break;
        case 'E': retro_screen_clear(screen); break;
        case 'J': erase_cells(screen, screen->row * RETRO_COLS + screen->column, RETRO_ROWS * RETRO_COLS); break;
        case 'K': erase_cells(screen, screen->row * RETRO_COLS + screen->column, (screen->row + 1) * RETRO_COLS); break;
        }
        return;
    case 2:
        if (byte >= '0' && byte <= '9') {
            unsigned *value = screen->second_parameter ? &screen->second : &screen->first;
            *value = limit(*value * 10 + byte - '0', 999);
        } else if (byte == ';') {
            screen->second_parameter = 1;
        } else if (byte >= '@' && byte <= '~') {
            csi(screen, byte);
            screen->escape = 0;
        }
        return;
    case 3:
        screen->row = limit(byte >= 32 ? byte - 32u : 0u, RETRO_ROWS - 1);
        screen->escape = 4;
        return;
    case 4:
        screen->column = limit(byte >= 32 ? byte - 32u : 0u, RETRO_COLS - 1);
        screen->escape = 0;
        return;
    }

    switch (byte) {
    case 27: screen->escape = 1; break;
    case '\r': screen->column = 0; break;
    case '\n':
#if defined(CX_RETRO_UNIVERSAL)
        if (!screen->raw_line_feed) screen->column = 0;
#elif defined(CX_RETRO_NATIVE)
        screen->column = 0;
#endif
        ++screen->row;
        break;
    case '\b': screen->column = move_back(screen->column, 1); break;
    case '\t': screen->column = (screen->column / 8 + 1) * 8; break;
    case '\f': {
        const int raw = screen->raw_line_feed;
        retro_screen_clear(screen);
        screen->raw_line_feed = raw;
        break;
    }
#ifdef CX_RETRO_CPM
    case 0x1a: retro_screen_clear(screen); break;
    case 0x1e: screen->row = screen->column = 0; break;
#endif
    default:
        if (byte >= ' ' && byte != 127) screen->cells[screen->row][screen->column++][0] = byte;
        break;
    }
    cursor_advance(screen);
}

void retro_screen_output(void *context, int stream, const void *bytes, size_t size)
{
    retro_screen *screen = context;
    const unsigned char *data = bytes;
    (void)stream;
    for (size_t i = 0; i < size; ++i) screen_byte(screen, data[i]);
    if (size) screen->dirty = 1;
}

xxemul_status retro_screen_publish(const retro_screen *screen, xxemul_devices *devices)
{
    xxemul_video_frame frame = {
        .format = XXEMUL_VIDEO_TEXT_VGA,
        .width = RETRO_COLS,
        .height = RETRO_ROWS,
        .stride = sizeof(screen->cells[0]),
        .aspect_width = 4,
        .aspect_height = 3,
        .pixels = screen->cells
    };
    return xxemul_devices_publish_frame(devices, &frame);
}
