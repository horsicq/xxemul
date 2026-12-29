/* SPDX-License-Identifier: MIT */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "xxemul_win16.h"
#include "platforms/xxemul_host_path.h"
#include "platforms/xxemul_fat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#endif

enum { DTA_RECORD_SIZE = 43, DTA_SEARCH_MARKER = 0x31534657, SEARCH_LIMIT = 16, RESULT_LIMIT = 4096 };

typedef struct win16_search {
    struct win16_search *next;
    uint8_t (*records)[DTA_RECORD_SIZE];
    size_t count, capacity;
    uint32_t id;
} win16_search;

static void discard_search(win16_search **link)
{
    win16_search *search = *link;
    *link = search->next;
    free(search->records);
    free(search);
}

void win16_find_destroy(xxemul_win16 *process)
{
    while (process->searches) discard_search(&process->searches);
}

static void write_result(const win16_search *search, size_t index, uint8_t record[DTA_RECORD_SIZE])
{
    memcpy(record, search->records[index], DTA_RECORD_SIZE);
    /* DOS stores private continuation data in the first 21 DTA bytes. Guests may copy that data. */
    if (search->id) {
        win16_put32(record, DTA_SEARCH_MARKER);
        win16_put32(record + 4u, search->id);
        win16_put16(record + 8u, (uint16_t)(index + 1u));
    }
}

uint16_t win16_find_next(xxemul_win16 *process, uint8_t record[DTA_RECORD_SIZE])
{
    if (!record) return 5u;
    if (win16_u32(record) != DTA_SEARCH_MARKER) return 18u;
    uint32_t id = win16_u32(record + 4u);
    size_t index = win16_u16(record + 8u);
    win16_search **link = &process->searches;
    while (*link && (*link)->id != id) link = &(*link)->next;
    win16_search *search = *link;
    if (!search || index >= search->count) return 18u;
    if (link != &process->searches) {
        *link = search->next;
        search->next = process->searches;
        process->searches = search;
    }
    write_result(search, index, record);
    return 0u;
}

static int matches_entry(const char *name, const uint8_t pattern[11], uint16_t flags, uint16_t requested)
{
    uint8_t fields[11];
    if ((flags & (2u | 4u | 0x10u) & ~requested) != 0u ||
        (((requested & 0xffu) & ~(1u | 0x20u | 0x40u)) == 8u) ||
        !xxemul_host_dos_short_pattern(name, fields, 0)) return 0;
    for (unsigned i = 0; i < sizeof(fields); ++i)
        if (pattern[i] != '?' && pattern[i] != fields[i]) return 0;
    return 1;
}

static uint16_t append_result(win16_search *search, const char *name, uint16_t attributes, uint16_t clock,
                              uint16_t date, uint32_t size)
{
    if (search->count == RESULT_LIMIT) return 8u;
    if (search->count == search->capacity) {
        size_t capacity = search->capacity ? search->capacity * 2u : 16u;
        uint8_t (*records)[DTA_RECORD_SIZE] = realloc(search->records, capacity * sizeof(*records));
        if (!records) return 8u;
        search->capacity = capacity;
        search->records = records;
    }
    uint8_t *record = search->records[search->count++];
    memset(record, 0, DTA_RECORD_SIZE);
    record[0x15] = (uint8_t)attributes;
    win16_put16(record + 0x16, clock);
    win16_put16(record + 0x18, date);
    win16_put32(record + 0x1a, size);
    for (unsigned i = 0; name[i]; ++i) record[0x1eu + i] = (uint8_t)toupper((unsigned char)name[i]);
    return 0u;
}

static int compare_records(const void *left, const void *right)
{
    return strcmp((const char *)left + 0x1e, (const char *)right + 0x1e);
}

static uint16_t collect_entries(const xxemul_win16 *process, win16_search *search, unsigned drive, const char *directory,
                                const uint8_t pattern[11], uint16_t attributes)
{
    uint16_t error = 0u;
    char host[4096];
#ifdef _WIN32
    WIN32_FIND_DATAW info;
    if (snprintf(host, sizeof(host), "%s/*", directory) >= (int)sizeof(host)) return 3u;
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(host, buffer, MAX_PATH);
    if (!wide) return 3u;
    HANDLE handle = FindFirstFileW(wide, &info);
    DWORD find_error = handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    if (wide != buffer) free(wide);
    if (handle == INVALID_HANDLE_VALUE) return find_error == ERROR_FILE_NOT_FOUND ? 18u : 3u;
    do {
        char name_utf8[4u * MAX_PATH], guest_name[MAX_PATH];
        uint16_t flags = (uint16_t)(info.dwFileAttributes & 0x37u);
        if (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) continue;
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, info.cFileName, -1, name_utf8, sizeof(name_utf8), NULL, NULL)) continue;
        const char *name = win16_directory_entry_name(process, drive, directory, name_utf8);
        if (!xxemul_host_dos_filename(guest_name, sizeof(guest_name), name) || !matches_entry(guest_name, pattern, flags, attributes)) continue;
        FILETIME local;
        uint16_t date = 0u, clock = 0u;
        if (FileTimeToLocalFileTime(&info.ftLastWriteTime, &local)) FileTimeToDosDateTime(&local, &date, &clock);
        error = append_result(search, guest_name, flags, clock, date, info.nFileSizeHigh ? UINT32_MAX : info.nFileSizeLow);
    } while (!error && FindNextFileW(handle, &info));
    if (!error && GetLastError() != ERROR_NO_MORE_FILES) error = 5u;
    FindClose(handle);
#else
    DIR *handle = opendir(directory);
    if (!handle) return 3u;
    struct dirent *entry;
    while (!error && (entry = readdir(handle))) {
        if (snprintf(host, sizeof(host), "%s/%s", directory, entry->d_name) >= (int)sizeof(host) ||
            xxemul_host_path_kind(host) <= 0) continue;
        struct stat info;
        if (stat(host, &info) != 0 || (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode))) continue;
        uint16_t flags = S_ISDIR(info.st_mode) ? 0x10u : 0x20u;
        if (!(info.st_mode & S_IWUSR)) flags |= 1u;
        if (entry->d_name[0] == '.') flags |= 2u;
        const char *name = win16_directory_entry_name(process, drive, directory, entry->d_name);
        if (!matches_entry(name, pattern, flags, attributes)) continue;
        struct tm local;
        uint16_t date = 0u, clock = 0u;
        if (localtime_r(&info.st_mtime, &local) && local.tm_year >= 80 && local.tm_year <= 207) {
            date = (uint16_t)(((local.tm_year - 80) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday);
            clock = (uint16_t)((local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2));
        }
        uint32_t size = (uint64_t)info.st_size > UINT32_MAX ? UINT32_MAX : (uint32_t)info.st_size;
        error = append_result(search, name, flags, clock, date, size);
    }
    closedir(handle);
#endif
    return error;
}

/* The FAT image mounted on `drive`, honouring the parent-task drive table. */
static struct xxemul_fat *find_drive_image(const xxemul_win16 *process, unsigned drive)
{
    if (drive >= WIN16_DRIVE_COUNT) return NULL;
    while (process->parent_task) process = process->parent_task;
    return process->drive_images[drive];
}

/* Enumerate a directory of a mounted FAT image into the search's DTA records. */
static uint16_t collect_entries_fat(win16_search *search, struct xxemul_fat *image, const char *relative,
                                    const uint8_t pattern[11], uint16_t attributes)
{
    xxemul_fat_dir *dir = NULL;
    xxemul_fat_entry entry;
    uint16_t error = 0u;
    if (xxemul_fat_opendir(image, relative, &dir)) return 3u;
    while (!error && xxemul_fat_readdir(dir, &entry) == XXEMUL_FAT_OK) {
        uint16_t flags = (uint16_t)(entry.attributes & 0x37u);
        if ((entry.attributes & XXEMUL_FAT_ATTR_VOLUME) ||
            !strcmp(entry.name, ".") || !strcmp(entry.name, "..") ||
            !matches_entry(entry.name, pattern, flags, attributes)) continue;
        error = append_result(search, entry.name, flags, entry.dos_time, entry.dos_date, entry.size);
    }
    xxemul_fat_closedir(dir);
    return error;
}

static uint16_t collect_search(const xxemul_win16 *process, const char *path, uint16_t attributes, win16_search **found)
{
    if (!path || !*path) return 3u;

    const char *name = path;
    for (const char *p = path; *p; ++p) if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
    uint8_t pattern[11];
    if (!xxemul_host_dos_short_pattern(name, pattern, 1)) return 3u;
    char parent[260] = ".";
    if (name != path) {
        size_t length = (size_t)(name - path);
        if (length >= sizeof(parent)) return 3u;
        memcpy(parent, path, length);
        parent[length] = '\0';
    }
    char directory[4096], absolute[WIN16_PATH_SIZE + 3u];
    struct xxemul_fat *image;
    uint16_t error = win16_absolute_path(process, parent, absolute, sizeof(absolute));
    if (error) return error;
    image = find_drive_image(process, (unsigned)(absolute[0] - 'A'));
    if (!image) {
        error = win16_resolve_path(process, absolute, directory, sizeof(directory), 2);
        if (error) return error;
    }
    win16_search *search = calloc(1, sizeof(*search));
    if (!search) return 8u;
    error = image ? collect_entries_fat(search, image, absolute + 3u, pattern, attributes)
                  : collect_entries(process, search, (unsigned)(absolute[0] - 'A'), directory, pattern, attributes);
    if (error || !search->count) {
        discard_search(&search);
        return error ? error : 18u;
    }
    qsort(search->records, search->count, sizeof(*search->records), compare_records);
    *found = search;
    return 0u;
}

uint16_t win16_find_visit(const xxemul_win16 *process, const char *path, uint16_t attributes,
                          uint16_t (*visit)(void *, const char *, uint8_t), void *context)
{
    win16_search *search;
    uint16_t error = collect_search(process, path, attributes, &search);
    if (error) return error;
    for (size_t i = 0u; i < search->count && !error; ++i)
        error = visit(context, (const char *)search->records[i] + 0x1eu, search->records[i][0x15u]);
    discard_search(&search);
    return error;
}

uint16_t win16_find_first(xxemul_win16 *process, const char *path, uint16_t attributes, uint8_t record[DTA_RECORD_SIZE])
{
    if (!record) return 5u;
    win16_search *search;
    uint16_t error = collect_search(process, path, attributes, &search);
    if (error) return error;
    if (search->count == 1u) {
        write_result(search, 0u, record);
        discard_search(&search);
        return 0u;
    }
    if (++process->search_generation == 0u) {
        win16_find_destroy(process);
        process->search_generation = 1u;
    }
    search->id = process->search_generation;
    search->next = process->searches;
    process->searches = search;
    win16_search **oldest = &process->searches;
    for (unsigned i = 0; i < SEARCH_LIMIT && *oldest; ++i) oldest = &(*oldest)->next;
    if (*oldest) discard_search(oldest);
    write_result(search, 0u, record);
    return 0u;
}
