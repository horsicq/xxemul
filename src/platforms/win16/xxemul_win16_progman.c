/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "platforms/xxemul_host_path.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    GROUP_HEADER_SIZE = 34, GROUP_ITEM_SIZE = 24, GROUP_LIMIT = 256,
    ICON_HEADER_SIZE = 12, ICON_SIDE = 32, ICON_MASK_SIZE = 128,
    GROUP_TAG_MAGIC = 0x8000, GROUP_TAG_DIRECTORY = 0x8101,
    GROUP_TAG_HOTKEY = 0x8102, GROUP_TAG_MINIMIZE = 0x8103, GROUP_TAG_END = 0xffff
};

struct group_file {
    uint8_t bytes[UINT16_MAX];
    size_t size;
};

static int equal_text(const char *left, const char *right)
{
    while (*left && tolower((unsigned char)*left) == tolower((unsigned char)*right)) { ++left; ++right; }
    return *left == *right;
}

static const char *group_text(const uint8_t *bytes, size_t limit, size_t offset)
{
    return offset && offset < limit && memchr(bytes + offset, 0, limit - offset) ?
        (const char *)bytes + offset : NULL;
}

static int read_group(const xxemul_win16 *process, const char *path, struct group_file *group)
{
    char host[4096];
    if (win16_resolve_path(process, path, host, sizeof(host), 0)) return 0;
    xx_io_device *file = xxemul_host_file_open(host, "rb");
    if (!file) return 0;
    int64_t size = xx_io_total_size(file);
    int read = size >= GROUP_HEADER_SIZE && size <= UINT16_MAX &&
        xx_io_read(file, group->bytes, (size_t)size) == (ssize_t)size;
    xx_io_close(file);
    if (!read || memcmp(group->bytes, "PMCC", 4u)) return 0;
    group->size = (size_t)size;
    const uint16_t count = win16_u16(group->bytes + 32u), end = win16_u16(group->bytes + 6u);
    if (count >= GROUP_LIMIT || end > group->size || end < GROUP_HEADER_SIZE + count * 2u ||
        !group_text(group->bytes, end, win16_u16(group->bytes + 22u))) return 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint16_t item = win16_u16(group->bytes + GROUP_HEADER_SIZE + i * 2u);
        if (!item) continue;
        if (item < GROUP_HEADER_SIZE + count * 2u || (unsigned)item + GROUP_ITEM_SIZE > end) return 0;
        for (unsigned field = 12u; field < GROUP_ITEM_SIZE; field += 2u) {
            uint16_t offset = win16_u16(group->bytes + item + field);
            if (offset && (offset < GROUP_HEADER_SIZE + count * 2u || offset >= end)) return 0;
        }
    }
    return 1;
}

static int save_group(const xxemul_win16 *process, const char *path, struct group_file *group, int overwrite)
{
    char host[4096];
    if (win16_resolve_path(process, path, host, sizeof(host), 1)) return 0;
    uint16_t attributes = 0;
    if (overwrite && (!xxemul_host_file_dos_attributes(host, &attributes, 0) || (attributes & 1u))) return 0;
    win16_put16(group->bytes + 4u, 0);
    uint16_t sum = 0;
    for (size_t i = 0; i < group->size; ++i)
        sum = (uint16_t)(sum + ((uint16_t)group->bytes[i] << (8u * (i & 1u))));
    win16_put16(group->bytes + 4u, (uint16_t)(0u - sum));
    return win16_publish_guest_file(host, group->bytes, group->size, overwrite);
}

static int find_group(const xxemul_win16 *process, const char *name, char *path,
                      struct group_file *group, char *empty_key, char *found_key)
{
    for (unsigned i = 1u; i <= GROUP_LIMIT; ++i) {
        char key[16];
        snprintf(key, sizeof(key), "Group%u", i);
        if (!win16_profile_value(process, "PROGMAN.INI", "Groups", key, path, WIN16_PATH_SIZE)) {
            if (empty_key && !*empty_key) memcpy(empty_key, key, strlen(key) + 1u);
        } else if (read_group(process, path, group) &&
                   equal_text(group_text(group->bytes, win16_u16(group->bytes + 6u),
                                         win16_u16(group->bytes + 22u)), name)) {
            if (found_key) memcpy(found_key, key, strlen(key) + 1u);
            return 1;
        }
    }
    return 0;
}

static int create_group(xxemul_win16 *process, const char *title, const char *filename,
                        char *path, struct group_file *group)
{
    char key[16] = {0}, host[4096];
    if (find_group(process, title, path, group, key, NULL)) return 1;
    if (!*key) return 0;
    if (win16_resolve_path(process, "C:\\WINDOWS", host, sizeof(host), 2) &&
        (win16_resolve_path(process, "C:\\WINDOWS", host, sizeof(host), 1) ||
         xxemul_host_directory_create(host) != 0)) return 0;
    int length;
    if (filename && *filename) {
        size_t size = strlen(filename);
        if (size < 5u || !equal_text(filename + size - 4u, ".GRP")) return 0;
        length = strpbrk(filename, "\\/:") ? snprintf(path, WIN16_PATH_SIZE, "%s", filename) :
            snprintf(path, WIN16_PATH_SIZE, "C:\\WINDOWS\\%s", filename);
    } else {
        uint32_t hash = UINT32_C(2166136261);
        for (const char *at = title; *at; ++at)
            hash = (hash ^ (uint32_t)tolower((unsigned char)*at)) * UINT32_C(16777619);
        length = snprintf(path, WIN16_PATH_SIZE, "C:\\WINDOWS\\%08lX.GRP", (unsigned long)hash);
    }
    if (length < 0 || length >= WIN16_PATH_SIZE) return 0;

    size_t name_size = strlen(title) + 1u;
    memset(group->bytes, 0, GROUP_HEADER_SIZE);
    memcpy(group->bytes, "PMCC", 4u);
    group->size = GROUP_HEADER_SIZE + name_size;
    win16_put16(group->bytes + 6u, (uint16_t)group->size);
    win16_put16(group->bytes + 8u, 1u);
    win16_put16(group->bytes + 14u, 440u);
    win16_put16(group->bytes + 16u, 300u);
    win16_put16(group->bytes + 22u, GROUP_HEADER_SIZE);
    win16_put16(group->bytes + 24u, 96u);
    win16_put16(group->bytes + 26u, 96u);
    group->bytes[28] = group->bytes[29] = 1u;
    memcpy(group->bytes + GROUP_HEADER_SIZE, title, name_size);
    if (!save_group(process, path, group, 0)) return 0;
    uint32_t registered = 0;
    (void)win16_set_profile_value(process, "PROGMAN.INI", "Groups", key, path, &registered);
    if (!registered && !win16_resolve_path(process, path, host, sizeof(host), 0))
        (void)xxemul_host_file_remove(host);
    return registered != 0;
}

static int delete_group(xxemul_win16 *process, struct win16_progman_state *state,
                        struct group_file *group, const char *name)
{
    char guest[WIN16_PATH_SIZE], host[4096], key[16];
    if (!find_group(process, name, guest, group, NULL, key)) return 1;
    uint16_t attributes = 0u;
    if (win16_resolve_path(process, guest, host, sizeof(host), 0) ||
        !xxemul_host_file_dos_attributes(host, &attributes, 0) || (attributes & 1u)) return 0;
    uint32_t updated = 0u;
    (void)win16_set_profile_value(process, "PROGMAN.INI", "Groups", key, NULL, &updated);
    if (!updated) return 0;
    if (xxemul_host_file_remove(host) != 0) {
        (void)win16_set_profile_value(process, "PROGMAN.INI", "Groups", key, guest, &updated);
        return 0;
    }
    if (equal_text(guest, state->active_group)) {
        state->active_group[0] = '\0';
        state->replacing = 0u;
    }
    return 1;
}

static size_t append_tag(uint8_t *bytes, uint16_t type, uint16_t item, const void *value, size_t size)
{
    win16_put16(bytes, type);
    win16_put16(bytes + 2u, item);
    win16_put16(bytes + 4u, (uint16_t)(size + 6u));
    if (size) memcpy(bytes + 6u, value, size);
    return size + 6u;
}

static int read_number(const char *text, int fallback, int *out)
{
    if (!text || !*text) { *out = fallback; return 1; }
    char *end;
    long number = strtol(text, &end, 10);
    if (*end || number < -32768l || number > 65535l) return 0;
    *out = (int)number;
    return 1;
}

static int add_item(xxemul_win16 *process, struct win16_progman_state *state,
                    struct group_file *group, char **args, unsigned count)
{
    const char *path = state->active_group;
    if (!*args[0] || !read_group(process, path, group)) return 0;
    const char *name = count > 1u && *args[1] ? args[1] : args[0];
    const char *icon = count > 2u && *args[2] ? args[2] : args[0];
    const char *directory = count > 6u ? args[6] : "";
    int index, x, y, hotkey, minimize;
    if (!read_number(count > 3u ? args[3] : NULL, 0, &index) ||
        !read_number(count > 4u ? args[4] : NULL, -1, &x) ||
        !read_number(count > 5u ? args[5] : NULL, -1, &y) ||
        !read_number(count > 7u ? args[7] : NULL, 0, &hotkey) ||
        !read_number(count > 8u ? args[8] : NULL, 0, &minimize)) return 0;

    uint8_t *bytes = group->bytes;
    const uint16_t entries = win16_u16(bytes + 32u), end = win16_u16(bytes + 6u);
    for (unsigned i = 0; i < entries; ++i) {
        uint16_t item = win16_u16(bytes + GROUP_HEADER_SIZE + i * 2u);
        if (!item) continue;
        const char *old_name = group_text(bytes, end, win16_u16(bytes + item + 18u));
        const char *old_command = group_text(bytes, end, win16_u16(bytes + item + 20u));
        if (old_name && old_command && equal_text(old_name, name) && !strcmp(old_command, args[0])) return 1;
    }
    const size_t names = strlen(name) + strlen(args[0]) + strlen(icon) + 3u;
    const size_t item_size = GROUP_ITEM_SIZE + ICON_HEADER_SIZE + 2u * ICON_MASK_SIZE + names;
    const size_t directory_size = *directory ? strlen(directory) + 1u : 0u;
    size_t tags = group->size - end, retained = 0;
    while (retained + 6u <= tags && win16_u16(bytes + end + retained) != GROUP_TAG_END) {
        size_t length = win16_u16(bytes + end + retained + 4u);
        if (length < 6u || length > tags - retained) return 0;
        retained += length;
    }
    if (tags && (retained + 6u > tags || win16_u16(bytes + end + retained) != GROUP_TAG_END)) return 0;
    if (group->size + 2u + item_size + directory_size + 36u > UINT16_MAX || entries + 1u >= GROUP_LIMIT) return 0;
    size_t table_end = GROUP_HEADER_SIZE + entries * 2u;
    /* Preserve the original tag bytes before adding the new item record. */
    if (retained) memmove(bytes + end + 2u + item_size, bytes + end, retained);
    memmove(bytes + table_end + 2u, bytes + table_end, end - table_end);
    win16_put16(bytes + 22u, (uint16_t)(win16_u16(bytes + 22u) + 2u));
    for (unsigned i = 0; i < entries; ++i) {
        uint8_t *slot = bytes + GROUP_HEADER_SIZE + i * 2u;
        const uint16_t previous = win16_u16(slot);
        if (!previous) continue;
        win16_put16(slot, previous + 2u);
        for (unsigned field = 12u; field < GROUP_ITEM_SIZE; field += 2u) {
            uint8_t *address = bytes + previous + 2u + field;
            if (win16_u16(address)) win16_put16(address, (uint16_t)(win16_u16(address) + 2u));
        }
    }
    uint16_t item_offset = end + 2u;
    win16_put16(bytes + table_end, item_offset);
    win16_put16(bytes + 32u, entries + 1u);
    uint8_t *item = bytes + item_offset;
    memset(item, 0, item_size);
    if (x == -1) x = state->replacing ? state->replace_x : (int)(16u + entries % 6u * 64u);
    if (y == -1) y = state->replacing ? state->replace_y : (int)(16u + entries / 6u * 64u);
    win16_put16(item, (uint16_t)x);
    win16_put16(item + 2u, (uint16_t)y);
    win16_put16(item + 4u, (uint16_t)index);

    /* Supply a stock monochrome icon while retaining the original icon source and index. */
    uint16_t icon_header = item_offset + GROUP_ITEM_SIZE;
    uint16_t and_mask = icon_header + ICON_HEADER_SIZE, xor_mask = and_mask + ICON_MASK_SIZE;
    win16_put16(item + 6u, ICON_HEADER_SIZE);
    win16_put16(item + 8u, ICON_MASK_SIZE);
    win16_put16(item + 10u, ICON_MASK_SIZE);
    win16_put16(item + 12u, icon_header);
    win16_put16(item + 14u, and_mask);
    win16_put16(item + 16u, xor_mask);
    win16_put16(bytes + icon_header + 4u, ICON_SIDE);
    win16_put16(bytes + icon_header + 6u, ICON_SIDE);
    win16_put16(bytes + icon_header + 8u, ICON_SIDE / 8u);
    bytes[icon_header + 10u] = bytes[icon_header + 11u] = 1u;
    memset(bytes + and_mask, 0xff, ICON_MASK_SIZE);
    for (unsigned row = 6u; row < 26u; ++row) {
        bytes[and_mask + row * 4u + 1u] = bytes[and_mask + row * 4u + 2u] = 0u;
        if (row > 6u && row < 25u) {
            bytes[xor_mask + row * 4u + 1u] = 0x7fu;
            bytes[xor_mask + row * 4u + 2u] = 0xfeu;
        }
    }
    size_t offset = xor_mask + ICON_MASK_SIZE;
    const char *strings[] = {name, args[0], icon};
    for (unsigned i = 0; i < 3u; ++i) {
        win16_put16(item + 18u + i * 2u, (uint16_t)offset);
        size_t length = strlen(strings[i]) + 1u;
        memcpy(bytes + offset, strings[i], length);
        offset += length;
    }
    win16_put16(bytes + 6u, (uint16_t)offset);
    if (retained) offset += retained;
    else offset += append_tag(bytes + offset, GROUP_TAG_MAGIC, UINT16_MAX, "PMCC", 4u);
    if (directory_size) offset += append_tag(bytes + offset, GROUP_TAG_DIRECTORY, entries, directory, directory_size);
    if (hotkey) {
        uint8_t word[2];
        win16_put16(word, (uint16_t)hotkey);
        offset += append_tag(bytes + offset, GROUP_TAG_HOTKEY, entries, word, sizeof(word));
    }
    if (minimize) offset += append_tag(bytes + offset, GROUP_TAG_MINIMIZE, entries, NULL, 0);
    offset += append_tag(bytes + offset, GROUP_TAG_END, UINT16_MAX, NULL, 0);
    group->size = offset;
    if (!save_group(process, path, group, 1)) return 0;
    state->replacing = 0u;
    return 1;
}

static int replace_item(xxemul_win16 *process, struct win16_progman_state *state,
                        struct group_file *group, const char *name)
{
    state->replacing = 0u;
    if (!read_group(process, state->active_group, group)) return 0;
    uint8_t *bytes = group->bytes;
    const uint16_t count = win16_u16(bytes + 32u), end = win16_u16(bytes + 6u);
    for (unsigned i = 0; i < count; ++i) {
        uint8_t *slot = bytes + GROUP_HEADER_SIZE + i * 2u;
        const uint16_t item = win16_u16(slot);
        if (!item) continue;
        const char *entry = group_text(bytes, end, win16_u16(bytes + item + 18u));
        if (!entry || !equal_text(name, entry)) continue;
        win16_put16(slot, 0u);
        if (!save_group(process, state->active_group, group, 1)) return 0;
        state->replace_x = win16_u16(bytes + item);
        state->replace_y = win16_u16(bytes + item + 2u);
        state->replacing = 1u;
        return 1;
    }
    return 0;
}

static char *skip_spaces(char *text)
{
    while (isspace((unsigned char)*text)) ++text;
    return text;
}

static int execute_command(xxemul_win16 *process, struct win16_progman_state *state,
                           char **command, struct group_file *group)
{
    char *name = skip_spaces(*command);
    if (*name++ != '[') return 0;
    name = skip_spaces(name);
    char *open = strchr(name, '(');
    if (!open) return 0;
    *open++ = '\0';
    char *args[9];
    unsigned count = 0;
    char delimiter;
    do {
        if (count == sizeof(args) / sizeof(*args)) return 0;
        char *value = skip_spaces(open);
        int quoted = *value == '"';
        if (quoted) ++value;
        char *end = value + strcspn(value, quoted ? "\"" : ",)");
        if (!*end) return 0;
        char *after = quoted ? skip_spaces(end + 1u) : end;
        delimiter = *after;
        if (delimiter != ',' && delimiter != ')') return 0;
        if (!quoted) while (end > value && isspace((unsigned char)end[-1])) --end;
        *end = '\0';
        args[count++] = value;
        open = after + 1u;
    } while (delimiter == ',');
    open = skip_spaces(open);
    if (*open != ']') return 0;
    *command = open + 1u;

    if (equal_text(name, "CreateGroup") && *args[0] && count <= 2u) {
        char path[WIN16_PATH_SIZE];
        if (!create_group(process, args[0], count == 2u ? args[1] : NULL, path, group)) return 0;
        memcpy(state->active_group, path, strlen(path) + 1u);
        state->replacing = 0u;
        return 1;
    }
    if (equal_text(name, "ShowGroup") && count == 2u) {
        int show;
        char path[WIN16_PATH_SIZE];
        if (!read_number(args[1], 1, &show) || show < 0 || show > 9 ||
            !find_group(process, args[0], path, group, NULL, NULL)) return 0;
        win16_put16(group->bytes + 8u, (uint16_t)show);
        if (!save_group(process, path, group, 1)) return 0;
        memcpy(state->active_group, path, strlen(path) + 1u);
        state->replacing = 0u;
        return 1;
    }
    if (equal_text(name, "DeleteGroup") && *args[0] && count == 1u)
        return delete_group(process, state, group, args[0]);
    if (equal_text(name, "ReplaceItem") && *state->active_group && count == 1u)
        return replace_item(process, state, group, args[0]);
    if (equal_text(name, "AddItem") && *state->active_group) {
        if (count == 5u && *args[4]) return 0;
        if (count >= 6u && (!*args[4] != !*args[5])) return 0;
        return add_item(process, state, group, args, count);
    }
    return 0;
}

int win16_progman_execute(xxemul_win16 *process, struct win16_progman_state *state,
                         const char *command, size_t length)
{
    if (!length || length > 4096u) return 0;
    char text[4097];
    memcpy(text, command, length);
    text[length] = '\0';
    struct group_file *group = malloc(sizeof(*group));
    if (!group) return 0;
    char *cursor = skip_spaces(text);
    int result = *cursor != '\0';
    while (result && *cursor) {
        result = execute_command(process, state, &cursor, group);
        cursor = skip_spaces(cursor);
    }
    free(group);
    return result;
}
