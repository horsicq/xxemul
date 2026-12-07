/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"

#include <stdlib.h>
#include <string.h>

enum {
    FIRST_SYSTEM_MENU = 0x0b00, SYSTEM_MENU_HANDLE_COUNT = 0x100,
    SYSTEM_MENU_CAPACITY = 32, MENU_TEXT_CAPACITY = 256,
    MF_ENABLE_STATE = 0x0003, MF_BITMAP = 0x0004, MF_POPUP = 0x0010,
    MF_OWNERDRAW = 0x0100, MF_BYPOSITION = 0x0400, MF_SEPARATOR = 0x0800
};

struct win16_menu_item {
    uint16_t command, flags;
    char text[MENU_TEXT_CAPACITY];
};

struct win16_system_menu {
    struct win16_system_menu *next;
    uint16_t window, handle, count;
    struct win16_menu_item items[SYSTEM_MENU_CAPACITY];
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

static struct win16_system_menu *menu_for_handle(const xxemul_win16 *process, uint16_t handle)
{
    for (struct win16_system_menu *menu = process->system_menus; menu; menu = menu->next)
        if (menu->handle == handle) return menu;
    return NULL;
}

void win16_release_system_menus(xxemul_win16 *process, uint16_t window)
{
    struct win16_system_menu **link = &process->system_menus;
    while (*link) {
        struct win16_system_menu *menu = *link;
        if (!window || menu->window == window) {
            *link = menu->next;
            free(menu);
        } else link = &menu->next;
    }
}

static uint16_t get_system_menu(xxemul_win16 *process, uint16_t window, uint16_t revert)
{
    static const struct win16_menu_item defaults[] = {
        {0xf120, 0, "&Restore"}, {0xf010, 0, "&Move"}, {0xf000, 0, "&Size"},
        {0xf020, 0, "Mi&nimize"}, {0xf030, 0, "Ma&ximize"}, {0, MF_SEPARATOR, ""},
        {0xf060, 0, "&Close\tAlt+F4"}
    };
    if (!win16_window_has_system_menu(process, window)) return 0u;
    if (revert) {
        win16_release_system_menus(process, window);
        return 0u;
    }
    for (const struct win16_system_menu *menu = process->system_menus; menu; menu = menu->next)
        if (menu->window == window) return menu->handle;
    for (unsigned attempt = 0; attempt < SYSTEM_MENU_HANDLE_COUNT; ++attempt) {
        const uint16_t handle = win16_task_window(process, FIRST_SYSTEM_MENU +
            process->next_system_menu++ % SYSTEM_MENU_HANDLE_COUNT);
        if (menu_for_handle(process, handle)) continue;
        struct win16_system_menu *menu = calloc(1, sizeof(*menu));
        if (!menu) return 0u;
        menu->handle = handle;
        menu->window = window;
        menu->count = (uint16_t)(sizeof(defaults) / sizeof(*defaults));
        memcpy(menu->items, defaults, sizeof(defaults));
        menu->next = process->system_menus;
        process->system_menus = menu;
        return handle;
    }
    return 0u;
}

static struct win16_menu_item *find_item(struct win16_system_menu *menu, uint16_t item, uint16_t flags)
{
    if (!menu) return NULL;
    if (flags & MF_BYPOSITION) return item < menu->count ? &menu->items[item] : NULL;
    for (unsigned index = 0; index < menu->count; ++index)
        if (!(menu->items[index].flags & MF_SEPARATOR) && menu->items[index].command == item)
            return &menu->items[index];
    return NULL;
}

xxemul_status win16_menu_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *result)
{
    *result = 0u;
    switch (ordinal) {
        case 155: {
            struct win16_system_menu *menu = menu_for_handle(process, win16_u16(args + 4u));
            const uint16_t flags = win16_u16(args);
            struct win16_menu_item *item = find_item(menu, win16_u16(args + 2u), flags);
            *result = UINT16_MAX;
            if (item) {
                *result = item->flags & MF_ENABLE_STATE;
                item->flags = (item->flags & (uint16_t)~MF_ENABLE_STATE) | (flags & MF_ENABLE_STATE);
            }
            break;
        }
        case 156:
            *result = get_system_menu(process, win16_u16(args + 2u), win16_u16(args));
            break;
        case 161: {
            struct win16_system_menu *menu = menu_for_handle(process, win16_u16(args + 10u));
            const struct win16_menu_item *item = find_item(menu, win16_u16(args + 8u), win16_u16(args));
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
        case 412: {
            struct win16_system_menu *menu = menu_for_handle(process, win16_u16(args + 4u));
            const struct win16_menu_item *item = find_item(menu, win16_u16(args + 2u), win16_u16(args));
            if (!item) break;
            size_t index = (size_t)(item - menu->items);
            memmove(&menu->items[index], &menu->items[index + 1u],
                    (--menu->count - index) * sizeof(*item));
            *result = 1u;
            break;
        }
        case 411: case 414: {
            const int append = ordinal == 411u;
            struct win16_system_menu *menu = menu_for_handle(process, win16_u16(args + (append ? 8u : 10u)));
            if (!menu) break;
            uint16_t flags = win16_u16(args + 6u);
            if (flags & (MF_BITMAP | MF_POPUP | MF_OWNERDRAW)) break;
            struct win16_menu_item *item = append ?
                (menu->count < SYSTEM_MENU_CAPACITY ? &menu->items[menu->count] : NULL) :
                find_item(menu, win16_u16(args + 8u), flags);
            if (!item) break;
            const uint32_t address = win16_u32(args);
            size_t length = 0;
            const char *text = "";
            if (!(flags & MF_SEPARATOR) && address) {
                text = win16_guest_string(process, address, &length);
                if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (length >= sizeof(item->text)) break;
            } else flags |= MF_SEPARATOR;
            item->command = flags & MF_SEPARATOR ? 0u : win16_u16(args + 4u);
            item->flags = flags & (uint16_t)~MF_BYPOSITION;
            memcpy(item->text, text, length + 1u);
            if (append) ++menu->count;
            *result = 1u;
            break;
        }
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
