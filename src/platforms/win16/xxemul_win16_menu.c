/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"

#include <stdlib.h>
#include <string.h>

enum {
    FIRST_MENU = 0x0b00, MENU_HANDLE_COUNT = 0x100,
    MENU_CAPACITY = 32, MENU_TEXT_CAPACITY = 256,
    MF_ENABLE_STATE = 0x0003, MF_BITMAP = 0x0004, MF_CHECKED = 0x0008, MF_POPUP = 0x0010,
    MF_OWNERDRAW = 0x0100, MF_BYPOSITION = 0x0400, MF_SEPARATOR = 0x0800
};

struct win16_menu_item {
    uint16_t command, flags;
    char text[MENU_TEXT_CAPACITY];
    struct win16_menu *submenu;
};

struct win16_menu {
    struct win16_menu *next;
    uint16_t window, handle, count;
    uint8_t system;
    struct win16_menu *parent;
    int x, y, width, height, selected, scroll;
    struct win16_menu_item items[MENU_CAPACITY];
};

enum {
    FIRST_ACCELERATOR = 0x0c00, ACCELERATOR_TABLE_COUNT = 32, ACCELERATOR_ENTRY_COUNT = 128,
    ACCELERATOR_ENTRY_SIZE = 5, RT_ACCELERATOR = 9,
    FVIRTKEY = 0x01, FSHIFT = 0x04, FCONTROL = 0x08, FALT = 0x10, FEND = 0x80,
    VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12,
    WM_KEYDOWN = 0x100, WM_KEYUP = 0x101, WM_CHAR = 0x102, WM_SYSKEYDOWN = 0x104,
    WM_SYSKEYUP = 0x105, WM_SYSCHAR = 0x106, WM_COMMAND = 0x111
};

struct win16_accelerator_table {
    struct win16_accelerator_table *next;
    uint16_t module, resource, handle, count;
    uint8_t entries[];
};

static struct win16_menu *menu_for_handle(const xxemul_win16 *process, uint16_t handle)
{
    for (struct win16_menu *menu = process->menus; menu; menu = menu->next)
        if (menu->handle == handle) return menu;
    return NULL;
}

static struct win16_menu *new_menu(xxemul_win16 *process)
{
    for (unsigned attempt = 0; attempt < MENU_HANDLE_COUNT; ++attempt) {
        const uint16_t handle = win16_task_window(process, FIRST_MENU + process->next_menu++ % MENU_HANDLE_COUNT);
        if (menu_for_handle(process, handle)) continue;
        struct win16_menu *menu = calloc(1, sizeof(*menu));
        if (!menu) return NULL;
        menu->handle = handle;
        menu->next = process->menus;
        process->menus = menu;
        return menu;
    }
    return NULL;
}

static struct win16_menu *window_menu(const xxemul_win16 *process, uint16_t window, int system)
{
    for (struct win16_menu *menu = process->menus; menu; menu = menu->next)
        if (window && menu->window == window && menu->system == system) return menu;
    return NULL;
}

void win16_attach_menu(xxemul_win16 *process, uint16_t window, uint16_t handle)
{
    struct win16_menu *menu = menu_for_handle(process, handle);
    if (menu && !menu->window && !menu->parent) menu->window = window;
}

int win16_menu_height(const xxemul_win16 *process, uint16_t window)
{
    return window_menu(process, window, 0) ? WIN16_FONT_HEIGHT + 2 : 0;
}

static void close_popup(xxemul_win16 *process)
{
    process->popup_root = process->popup = NULL;
}

static void destroy_menu(xxemul_win16 *process, struct win16_menu *menu)
{
    if (process->popup_root == menu || process->popup == menu) close_popup(process);
    for (unsigned i = 0; i < menu->count; ++i)
        if (menu->items[i].submenu) destroy_menu(process, menu->items[i].submenu);
    struct win16_menu **link = &process->menus;
    while (*link != menu) link = &(*link)->next;
    *link = menu->next;
    free(menu);
}

void win16_release_menus(xxemul_win16 *process, uint16_t window)
{
    if (!window || window == process->popup_owner) close_popup(process);
    if (!window) {
        while (process->menus) {
            struct win16_menu *menu = process->menus;
            process->menus = menu->next;
            free(menu);
        }
        return;
    }
    for (int system = 0; system <= 1; ++system) {
        struct win16_menu *menu = window_menu(process, window, system);
        if (menu) destroy_menu(process, menu);
    }
}

static uint16_t get_system_menu(xxemul_win16 *process, uint16_t window, uint16_t revert)
{
    static const struct win16_menu_item defaults[] = {
        {0xf120, 0, "&Restore", NULL}, {0xf010, 0, "&Move", NULL}, {0xf000, 0, "&Size", NULL},
        {0xf020, 0, "Mi&nimize", NULL}, {0xf030, 0, "Ma&ximize", NULL}, {0, MF_SEPARATOR, "", NULL},
        {0xf060, 0, "&Close\tAlt+F4", NULL}
    };
    if (!win16_window_has_system_menu(process, window)) return 0u;
    struct win16_menu *menu = window_menu(process, window, 1);
    if (revert) {
        if (menu) destroy_menu(process, menu);
        return 0u;
    }
    if (menu) return menu->handle;
    menu = new_menu(process);
    if (!menu) return 0u;
    menu->window = window;
    menu->system = 1u;
    menu->count = (uint16_t)(sizeof(defaults) / sizeof(*defaults));
    memcpy(menu->items, defaults, sizeof(defaults));
    return menu->handle;
}

/* By command, Windows searches descendants. Also return the owning menu so
 * inserts and deletions move the entries in the right array. */
static struct win16_menu_item *find_item(struct win16_menu **owner, uint16_t item, uint16_t flags)
{
    struct win16_menu *menu = *owner;
    if (!menu) return NULL;
    if (flags & MF_BYPOSITION) return item < menu->count ? &menu->items[item] : NULL;
    for (unsigned index = 0; index < menu->count; ++index) {
        struct win16_menu_item *entry = &menu->items[index];
        if (entry->submenu) {
            struct win16_menu *child = entry->submenu;
            struct win16_menu_item *found = find_item(&child, item, flags);
            if (found) {
                *owner = child;
                return found;
            }
        } else if (!(entry->flags & MF_SEPARATOR) && entry->command == item) return entry;
    }
    return NULL;
}

static xxemul_status change_item(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *result)
{
    const int append = ordinal == 411u, modify = ordinal == 414u;
    struct win16_menu *menu = menu_for_handle(process, win16_u16(args + (append ? 8u : 10u)));
    if (!menu) return XXEMUL_STATUS_OK;
    uint16_t flags = win16_u16(args + 6u), command = win16_u16(args + 4u);
    if (flags & (MF_BITMAP | MF_OWNERDRAW)) return XXEMUL_STATUS_OK;
    uint16_t position = append ? UINT16_MAX : win16_u16(args + 8u);
    struct win16_menu_item *item;
    if (append || (!modify && (flags & MF_BYPOSITION) && position >= menu->count))
        item = &menu->items[menu->count];
    else item = find_item(&menu, position, flags);
    if (!item || (!modify && menu->count == MENU_CAPACITY)) return XXEMUL_STATUS_OK;

    const uint32_t address = win16_u32(args);
    size_t length = 0;
    const char *text = "";
    struct win16_menu *child = NULL;
    if (!(flags & MF_SEPARATOR) && address) {
        text = win16_guest_string(process, address, &length);
        if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (length >= sizeof(item->text)) return XXEMUL_STATUS_OK;
        if (flags & MF_POPUP) {
            child = menu_for_handle(process, command);
            if (!child || child->window || (child->parent && !(modify && item->submenu == child)))
                return XXEMUL_STATUS_OK;
            for (struct win16_menu *ancestor = menu; ancestor; ancestor = ancestor->parent)
                if (ancestor == child) return XXEMUL_STATUS_OK;
        }
    } else {
        flags = (uint16_t)((flags & ~MF_POPUP) | MF_SEPARATOR);
        command = 0u;
    }
    if (process->popup_root) close_popup(process);
    if (!modify) {
        memmove(item + 1, item, (size_t)(&menu->items[menu->count] - item) * sizeof(*item));
        ++menu->count;
    } else if (item->submenu && item->submenu != child) {
        destroy_menu(process, item->submenu);
    }
    if (child) child->parent = menu;
    item->submenu = child;
    item->command = command;
    item->flags = flags & (uint16_t)~MF_BYPOSITION;
    memcpy(item->text, text, length + 1u);
    *result = 1u;
    return XXEMUL_STATUS_OK;
}

enum {
    ROW_HEIGHT = WIN16_FONT_HEIGHT + 2, MARGIN = 2 * WIN16_FONT_WIDTH,
    TPM_RIGHTBUTTON = 2, TPM_CENTERALIGN = 4, TPM_RIGHTALIGN = 8,
    SCREEN_WIDTH = XXEMUL_WIN16_SCREEN_WIDTH, SCREEN_HEIGHT = XXEMUL_WIN16_SCREEN_HEIGHT,
    VK_RETURN = 13, VK_ESCAPE = 27, VK_LEFT = 37, VK_UP = 38, VK_RIGHT = 39, VK_DOWN = 40,
    WM_MOUSEMOVE = 0x200, WM_LBUTTONDOWN = 0x201, WM_LBUTTONUP = 0x202, WM_RBUTTONDOWN = 0x204, WM_RBUTTONUP = 0x205
};

static int row_height(const struct win16_menu_item *item)
{
    return item->flags & MF_SEPARATOR ? 7 : ROW_HEIGHT;
}

static int row_offset(const struct win16_menu *menu, int index)
{
    int offset = 0;
    for (int i = 0; i < index; ++i) offset += row_height(&menu->items[i]);
    return offset;
}

/* Return the text width. An ampersand marks a keyboard mnemonic and && prints one ampersand. */
static int menu_label(const char *text, char *out, int *mnemonic)
{
    int length = 0;
    *mnemonic = -1;
    while (*text) {
        if (*text == '&' && text[1]) {
            if (*++text != '&') *mnemonic = length;
        }
        out[length++] = *text == '\t' ? ' ' : *text;
        ++text;
    }
    out[length] = 0;
    return length * WIN16_FONT_WIDTH;
}

static int bar_width(const struct win16_menu_item *item)
{
    char label[MENU_TEXT_CAPACITY];
    int mnemonic;
    return menu_label(item->text, label, &mnemonic) + MARGIN;
}

static void open_popup(xxemul_win16 *process, struct win16_menu *menu, int x, int y, uint16_t flags)
{
    int width = MARGIN * 2;
    for (unsigned i = 0; i < menu->count; ++i) {
        int needed = bar_width(&menu->items[i]) + MARGIN;
        if (width < needed) width = needed;
    }
    menu->width = width > SCREEN_WIDTH ? SCREEN_WIDTH : width;
    int height = row_offset(menu, menu->count) + 2;
    menu->height = height > SCREEN_HEIGHT ? SCREEN_HEIGHT : height;
    if (flags & TPM_CENTERALIGN) x -= menu->width / 2;
    else if (flags & TPM_RIGHTALIGN) x -= menu->width;
    if (x + menu->width > SCREEN_WIDTH) x = SCREEN_WIDTH - menu->width;
    if (y + menu->height > SCREEN_HEIGHT) y = SCREEN_HEIGHT - menu->height;
    menu->x = x < 0 ? 0 : x;
    menu->y = y < 0 ? 0 : y;
    menu->scroll = 0;
    menu->selected = -1;
    process->popup = menu;
}

static int available(const struct win16_menu_item *item)
{
    return !(item->flags & (MF_ENABLE_STATE | MF_SEPARATOR));
}

static void next_row(struct win16_menu *menu, int direction)
{
    int row = menu->selected;
    if (row < 0 && direction < 0) row = 0;
    for (int i = 0; i < menu->count; ++i) {
        row = (row + direction + menu->count) % menu->count;
        if (menu->items[row].flags & MF_SEPARATOR) continue;
        menu->selected = row;
        int offset = row_offset(menu, row);
        if (offset < menu->scroll) menu->scroll = offset;
        if (offset + ROW_HEIGHT > menu->scroll + menu->height - 2)
            menu->scroll = offset + ROW_HEIGHT - menu->height + 2;
        break;
    }
}

static void menu_command(xxemul_win16 *process, uint16_t command)
{
    win16_message message = {.hwnd = process->popup_owner, .id = WM_COMMAND, .wparam = command,
        .time = win16_tick_count(process), .x = process->pointer_x, .y = process->pointer_y};
    (void)win16_messages_post(&process->messages, &message);
    close_popup(process);
}

static void choose_row(xxemul_win16 *process, int keyboard)
{
    struct win16_menu *menu = process->popup;
    int row = menu->selected;
    if (row < 0 || row >= menu->count || !available(&menu->items[row])) return;
    struct win16_menu_item *item = &menu->items[row];
    if (item->submenu) {
        int y = menu->y + row_offset(menu, row) - menu->scroll;
        open_popup(process, item->submenu, menu->x + menu->width, y, 0u);
        if (keyboard) next_row(item->submenu, 1);
    } else menu_command(process, item->command);
}

static int mnemonic_row(const struct win16_menu *menu, uint16_t key)
{
    for (int row = 0; row < menu->count; ++row) {
        char label[MENU_TEXT_CAPACITY];
        int mnemonic;
        menu_label(menu->items[row].text, label, &mnemonic);
        if (mnemonic < 0) continue;
        unsigned char c = (unsigned char)label[mnemonic];
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c == key) return row;
    }
    return -1;
}

static void open_bar_item(xxemul_win16 *process, struct win16_menu *bar, int index, int keyboard)
{
    int32_t origin[2];
    struct win16_menu_item *item = &bar->items[index];
    if (!available(item) || !win16_window_client_origin(process, bar->window, origin)) return;
    process->popup_flags = 0u;
    process->popup_owner = bar->window;
    if (item->submenu) {
        int x = origin[0];
        for (int i = 0; i < index; ++i) x += bar_width(&bar->items[i]);
        process->popup_root = item->submenu;
        open_popup(process, item->submenu, x, origin[1], 0u);
        if (keyboard) next_row(item->submenu, 1);
    } else menu_command(process, item->command);
}

int win16_menu_key(xxemul_win16 *process, uint16_t key, int alt)
{
    struct win16_menu *menu = process->popup;
    if (!menu) {
        if (!alt) return 0;
        struct win16_menu *bar = window_menu(process, process->window_active, 0);
        int index = bar ? mnemonic_row(bar, key) : -1;
        if (index < 0) return 0;
        open_bar_item(process, bar, index, 1);
        return 1;
    }
    switch (key) {
        case VK_ESCAPE: case VK_LEFT:
            if (menu != process->popup_root) process->popup = menu->parent;
            else close_popup(process);
            break;
        case VK_DOWN: case VK_UP:
            next_row(menu, key == VK_DOWN ? 1 : -1);
            break;
        case VK_RIGHT:
            if (menu->selected >= 0 && menu->selected < menu->count && menu->items[menu->selected].submenu) choose_row(process, 1);
            break;
        case VK_RETURN:
            choose_row(process, 1);
            break;
        default: {
            int index = mnemonic_row(menu, key);
            if (index >= 0) {
                menu->selected = index;
                choose_row(process, 1);
            }
            break;
        }
    }
    return 1;
}

int win16_menu_button(xxemul_win16 *process, uint16_t window, int x, int y, uint16_t message)
{
    if (!process->popup) {
        struct win16_menu *bar = window_menu(process, window, 0);
        int32_t origin[2];
        if (message != WM_LBUTTONDOWN || !bar || !win16_window_client_origin(process, window, origin) ||
            y < origin[1] - ROW_HEIGHT || y >= origin[1] || x < origin[0]) return 0;
        int left = origin[0];
        for (int i = 0; i < bar->count; ++i) {
            left += bar_width(&bar->items[i]);
            if (x < left) {
                open_bar_item(process, bar, i, 0);
                return 1;
            }
        }
        return 0;
    }
    int down = message == WM_LBUTTONDOWN || (message == WM_RBUTTONDOWN && (process->popup_flags & TPM_RIGHTBUTTON));
    int up = message == WM_LBUTTONUP || (message == WM_RBUTTONUP && (process->popup_flags & TPM_RIGHTBUTTON));
    if (!up && !down && message != WM_MOUSEMOVE) return 1;
    for (struct win16_menu *menu = process->popup; menu; menu = menu->parent) {
        if (x >= menu->x && x < menu->x + menu->width && y >= menu->y && y < menu->y + menu->height) {
            process->popup = menu;
            menu->selected = -1;
            int edge = menu->y + 1 - menu->scroll;
            for (int i = 0; i < menu->count; ++i) {
                edge += row_height(&menu->items[i]);
                if (y >= edge) continue;
                if (!(menu->items[i].flags & MF_SEPARATOR)) menu->selected = i;
                if (up || (menu->items[i].submenu && message == WM_MOUSEMOVE)) choose_row(process, 0);
                break;
            }
            return 1;
        }
        if (menu == process->popup_root) break;
    }
    if (down) close_popup(process);
    return 1;
}

static xxemul_status track_popup(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    if (!process->tracking_popup) {
        struct win16_menu *menu = menu_for_handle(process, win16_u16(args + 14u));
        uint16_t owner = win16_u16(args + 4u);
        if (!menu || !owner || (owner != process->window_handle && !win16_resource_window_exists(process, owner)))
            return XXEMUL_STATUS_OK;
        process->tracking_popup = 1u;
        process->popup_owner = owner;
        process->popup_flags = win16_u16(args + 12u);
        process->popup_root = menu;
        open_popup(process, menu, (int16_t)win16_u16(args + 10u), (int16_t)win16_u16(args + 8u), process->popup_flags);
    }
    /* Leave unrelated messages and WM_QUIT queued for the application. Device input can
     * finish the modal loop while this import is paused waiting for the next event. */
    win16_message_filter filter = {.min_id = WM_KEYDOWN, .max_id = WM_SYSKEYUP};
    while (process->popup) {
        win16_message message;
        uint32_t tick = win16_tick_count(process);
        win16_message_result ready = win16_messages_receive(process, &filter, 0, tick, &message);
        if (ready == WIN16_MESSAGE_NONE) return XXEMUL_STATUS_INPUT_REQUIRED;
        if (ready == WIN16_MESSAGE_QUIT) {
            close_popup(process);
            break;
        }
        (void)win16_messages_receive(process, &filter, 1, tick, &message);
        if (message.id == WM_KEYDOWN || message.id == WM_SYSKEYDOWN) win16_menu_key(process, message.wparam, 0);
    }
    process->tracking_popup = 0u;
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

static const uint32_t paper = 0xffffffffu, ink = 0xff000000u, highlight = 0xff000080u;

static void menu_fill(uint32_t *pixels, const int clip[4], int x, int y, int width, int height, uint32_t color)
{
    int right = x + width, bottom = y + height;
    if (right > clip[2]) right = clip[2];
    if (bottom > clip[3]) bottom = clip[3];
    if (x < clip[0]) x = clip[0];
    if (y < clip[1]) y = clip[1];
    for (; y < bottom; ++y)
        for (int column = x; column < right; ++column) pixels[y * SCREEN_WIDTH + column] = color;
}

static void menu_text(uint32_t *pixels, const int clip[4], int x, int y, const struct win16_menu_item *item, int selected)
{
    char label[MENU_TEXT_CAPACITY];
    int mnemonic;
    int width = menu_label(item->text, label, &mnemonic);
    uint32_t color = available(item) ? (selected ? paper : ink) : 0xff808080u;
    for (int j = 0; j < WIN16_FONT_HEIGHT; ++j) {
        if (y + j < clip[1] || y + j >= clip[3]) continue;
        for (int i = 0; i < width && x + i < clip[2]; ++i) {
            if (x + i < clip[0]) continue;
            uint8_t ch = (uint8_t)label[i / WIN16_FONT_WIDTH];
            if (xxemul_display_ascii_glyph_pixel(ch, (unsigned)i % WIN16_FONT_WIDTH, (unsigned)j))
                pixels[(y + j) * SCREEN_WIDTH + x + i] = color;
        }
    }
    if (mnemonic >= 0)
        menu_fill(pixels, clip, x + mnemonic * WIN16_FONT_WIDTH, y + WIN16_FONT_HEIGHT - 1, WIN16_FONT_WIDTH, 1, color);
}

int win16_menu_bar(const xxemul_win16 *process, uint16_t window, int x, int y, const int clip[4], uint32_t *pixels)
{
    const struct win16_menu *bar = window_menu(process, window, 0);
    if (!bar) return 0;
    menu_fill(pixels, clip, x, y, clip[2] - x, ROW_HEIGHT - 1, paper);
    menu_fill(pixels, clip, x, y + ROW_HEIGHT - 1, clip[2] - x, 1, ink);
    for (int i = 0; i < bar->count; ++i) {
        int width = bar_width(&bar->items[i]);
        int selected = process->popup_root && process->popup_root == bar->items[i].submenu;
        if (selected) menu_fill(pixels, clip, x, y, width, ROW_HEIGHT - 1, highlight);
        menu_text(pixels, clip, x + MARGIN / 2, y + 1, &bar->items[i], selected);
        x += width;
    }
    return 1;
}

static void draw_popup(const xxemul_win16 *process, const struct win16_menu *menu, uint32_t *pixels)
{
    if (menu != process->popup_root && menu->parent) draw_popup(process, menu->parent, pixels);
    int x = menu->x, y = menu->y, width = menu->width, height = menu->height;
    const int screen[4] = {0, 0, SCREEN_WIDTH, SCREEN_HEIGHT};
    const int inside[4] = {x + 1, y + 1, x + width - 1, y + height - 1};
    menu_fill(pixels, screen, x, y, width, height, ink);
    menu_fill(pixels, inside, x, y, width, height, paper);
    y += 1 - menu->scroll;
    for (int i = 0; i < menu->count; ++i) {
        const struct win16_menu_item *item = &menu->items[i];
        if (item->flags & MF_SEPARATOR) menu_fill(pixels, inside, x + 3, y + 3, width - 6, 1, ink);
        else {
            int selected = i == menu->selected;
            if (selected) menu_fill(pixels, inside, x, y, width, ROW_HEIGHT, highlight);
            menu_text(pixels, inside, x + MARGIN, y + 1, item, selected);
            uint32_t color = selected ? paper : ink;
            if (item->flags & MF_CHECKED) {
                for (int j = 0; j < 8; ++j)
                    menu_fill(pixels, inside, x + 4 + j, y + 12 - abs(2 - j), 1, 2, color);
            }
            if (item->submenu) {
                for (int j = 0; j < 4; ++j)
                    menu_fill(pixels, inside, x + width - 10 + j, y + 6 + j, 1, 7 - 2 * j, color);
            }
        }
        y += row_height(item);
    }
}

void win16_draw_popup(const xxemul_win16 *process, uint32_t *pixels)
{
    if (process->popup) draw_popup(process, process->popup, pixels);
}

xxemul_status win16_menu_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *result)
{
    *result = 0u;
    switch (ordinal) {
        case 151: case 415: {
            struct win16_menu *menu = new_menu(process);
            if (menu) *result = menu->handle;
            break;
        }
        case 152: {
            struct win16_menu *menu = menu_for_handle(process, win16_u16(args));
            if (!menu || menu->parent || menu->window) break;
            destroy_menu(process, menu);
            *result = 1u;
            break;
        }
        case 154: case 155: case 250: {
            struct win16_menu *menu = menu_for_handle(process, win16_u16(args + 4u));
            const uint16_t flags = win16_u16(args);
            struct win16_menu_item *item = find_item(&menu, win16_u16(args + 2u), flags);
            *result = UINT16_MAX;
            if (!item) break;
            if (ordinal == 250u) {
                *result = item->submenu ? (uint32_t)item->submenu->count << 8u | (item->flags & 0xffu) : item->flags;
            } else {
                uint16_t mask = ordinal == 154u ? MF_CHECKED : MF_ENABLE_STATE;
                *result = item->flags & mask;
                item->flags = (item->flags & (uint16_t)~mask) | (flags & mask);
            }
            break;
        }
        case 156:
            *result = get_system_menu(process, win16_u16(args + 2u), win16_u16(args));
            break;
        case 157: {
            struct win16_menu *menu = window_menu(process, win16_u16(args), 0);
            if (menu) *result = menu->handle;
            break;
        }
        case 159: case 264: {
            struct win16_menu *menu = menu_for_handle(process, win16_u16(args + 2u));
            const struct win16_menu_item *item = find_item(&menu, win16_u16(args), MF_BYPOSITION);
            if (ordinal == 159u) *result = item && item->submenu ? item->command : 0u;
            else *result = item && !item->submenu ? item->command : UINT16_MAX;
            break;
        }
        case 161: {
            struct win16_menu *menu = menu_for_handle(process, win16_u16(args + 10u));
            const struct win16_menu_item *item = find_item(&menu, win16_u16(args + 8u), win16_u16(args));
            const int16_t capacity = (int16_t)win16_u16(args + 2u);
            const uint32_t pointer = win16_u32(args + 4u);
            if (!pointer || capacity <= 0) break;
            const char *text = item ? item->text : "";
            size_t length = strlen(text);
            if (length >= (size_t)capacity) length = (size_t)capacity - 1u;
            uint8_t *destination = win16_guest_pointer(process, pointer, length + 1u, 1);
            if (!destination) return XXEMUL_STATUS_ADDRESS_FAULT;
            memcpy(destination, text, length);
            destination[length] = 0;
            *result = (uint16_t)length;
            break;
        }
        case 263: {
            struct win16_menu *menu = menu_for_handle(process, win16_u16(args));
            *result = menu ? menu->count : UINT16_MAX;
            break;
        }
        case 412: case 413: {
            struct win16_menu *menu = menu_for_handle(process, win16_u16(args + 4u));
            const struct win16_menu_item *item = find_item(&menu, win16_u16(args + 2u), win16_u16(args));
            if (!item) break;
            if (item->submenu) {
                if (process->popup_root) close_popup(process);
                if (ordinal == 413u) destroy_menu(process, item->submenu);
                else item->submenu->parent = NULL;
            }
            size_t index = (size_t)(item - menu->items);
            memmove(&menu->items[index], &menu->items[index + 1u],
                    (--menu->count - index) * sizeof(*item));
            *result = 1u;
            break;
        }
        case 416:
            return track_popup(process, args, result);
        case 410: case 411: case 414:
            return change_item(process, ordinal, args, result);
    }
    return XXEMUL_STATUS_OK;
}

void win16_release_accelerators(xxemul_win16 *process, uint16_t module)
{
    struct win16_accelerator_table **link = &process->accelerator_tables;
    while (*link) {
        struct win16_accelerator_table *table = *link;
        if (!module || table->module == module) {
            *link = table->next;
            free(table);
        } else link = &table->next;
    }
}

static uint16_t load_accelerator(xxemul_win16 *process, uint16_t module, uint32_t name)
{
    if (!module) module = win16_selector(process->instance_slot);
    const win16_resources *resources = win16_module_resources(process, module);
    const char *text = name >> 16u ? win16_guest_string(process, name, NULL) : NULL;
    if ((name >> 16u) && !text) return 0u;
    uint16_t resource = win16_resource_find(resources, RT_ACCELERATOR, NULL, (uint16_t)name, text);
    if (!resource) return 0u;
    uint16_t first_handle = win16_task_window(process, FIRST_ACCELERATOR);
    uint32_t occupied = 0u;
    for (const struct win16_accelerator_table *table = process->accelerator_tables; table; table = table->next) {
        if (table->module == module && table->resource == resource) return table->handle;
        occupied |= UINT32_C(1) << (table->handle - first_handle);
    }
    unsigned index = 0u;
    while (index < ACCELERATOR_TABLE_COUNT && (occupied & (UINT32_C(1) << index))) ++index;
    if (index == ACCELERATOR_TABLE_COUNT) return 0u;
    size_t size;
    const uint8_t *entries = win16_resource_data(resources, resource, &size, NULL);
    if (!entries) return 0u;
    size_t limit = size / ACCELERATOR_ENTRY_SIZE;
    if (limit > ACCELERATOR_ENTRY_COUNT) limit = ACCELERATOR_ENTRY_COUNT;
    size_t count = 0u;
    while (count < limit) {
        if (entries[count++ * ACCELERATOR_ENTRY_SIZE] & FEND) break;
    }
    if (!count || !(entries[(count - 1u) * ACCELERATOR_ENTRY_SIZE] & FEND)) return 0u;
    size = count * ACCELERATOR_ENTRY_SIZE;
    struct win16_accelerator_table *table = malloc(sizeof(*table) + size);
    if (!table) return 0u;
    *table = (struct win16_accelerator_table){process->accelerator_tables, module, resource,
        (uint16_t)(first_handle + index), (uint16_t)count};
    memcpy(table->entries, entries, size);
    process->accelerator_tables = table;
    return table->handle;
}

xxemul_status win16_accelerator_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                    uint32_t *result, int *callback)
{
    *result = 0u;
    if (ordinal == 177u) {
        *result = load_accelerator(process, win16_u16(args + 4u), win16_u32(args));
        return XXEMUL_STATUS_OK;
    }
    const uint8_t *source = win16_guest_pointer(process, win16_u32(args), WIN16_MSG16_SIZE, 0);
    if (!source) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_message message;
    win16_message_decode(&message, source);
    int keydown = message.id == WM_KEYDOWN || message.id == WM_SYSKEYDOWN;
    if (keydown || message.id == WM_KEYUP || message.id == WM_SYSKEYUP) {
        const uint8_t modifier = message.wparam == VK_SHIFT ? FSHIFT : message.wparam == VK_CONTROL ? FCONTROL :
                                 message.wparam == VK_MENU ? FALT : 0u;
        if (keydown) process->accelerator_modifiers |= modifier;
        else process->accelerator_modifiers &= (uint8_t)~modifier;
    }
    int character = message.id == WM_CHAR || message.id == WM_SYSCHAR;
    if (!keydown && !character) return XXEMUL_STATUS_OK;
    const uint16_t handle = win16_u16(args + 4u), window = win16_u16(args + 6u);
    if (!window || (window != process->window_handle && !win16_resource_window_exists(process, window)))
        return XXEMUL_STATUS_OK;
    const struct win16_accelerator_table *table = process->accelerator_tables;
    while (table && table->handle != handle) table = table->next;
    if (!table) return XXEMUL_STATUS_OK;
    uint8_t modifiers = process->accelerator_modifiers;
    if (message.lparam & UINT32_C(0x20000000)) modifiers |= FALT;
    for (unsigned index = 0u; index < table->count; ++index) {
        const uint8_t *entry = table->entries + index * ACCELERATOR_ENTRY_SIZE;
        if (win16_u16(entry + 1u) != message.wparam || !!(*entry & FVIRTKEY) != keydown) continue;
        if (keydown && (*entry & (FSHIFT | FCONTROL | FALT)) != modifiers) continue;
        if (character && (*entry & FALT) != (modifiers & FALT)) continue;
        uint32_t ignored = 0u;
        xxemul_status status = win16_dispatch_message(process, window, WM_COMMAND,
            win16_u16(entry + 3u), UINT32_C(0x00010000), &ignored, callback);
        *result = 1u;
        return status;
    }
    return XXEMUL_STATUS_OK;
}
