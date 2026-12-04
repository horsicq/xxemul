/* SPDX-License-Identifier: MIT */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "xxemul_win16.h"
#include "platforms/xxemul_host_path.h"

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

enum { DTA_RECORD_SIZE = 43, SEARCH_LIMIT = 16, RESULT_LIMIT = 4096 };

typedef struct win16_search {
    struct win16_search *next;
    uint8_t (*records)[DTA_RECORD_SIZE];
    size_t count, capacity, index;
    uint32_t dta;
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

static win16_search **find_search(xxemul_win16 *process, uint32_t dta)
{
    win16_search **link = &process->searches;
    while (*link && (*link)->dta != dta) link = &(*link)->next;
    return link;
}

uint16_t win16_find_next(xxemul_win16 *process, uint32_t dta, uint8_t record[DTA_RECORD_SIZE])
{
    if (!record) return 5u;
    win16_search **link = find_search(process, dta);
    if (!*link) return 18u;
    win16_search *search = *link;
    if (search->index == search->count) {
        discard_search(link);
        return 18u;
    }
    memcpy(record, search->records[search->index++], DTA_RECORD_SIZE);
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

static uint16_t collect_entries(const xxemul_win16 *process, win16_search *search, const char *directory,
                                const uint8_t pattern[11], uint16_t attributes)
{
    uint16_t error = 0u;
    char host[4096];
#ifdef _WIN32
    WIN32_FIND_DATAA info;
    if (snprintf(host, sizeof(host), "%s/*", directory) >= (int)sizeof(host)) return 3u;
    HANDLE handle = FindFirstFileA(host, &info);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? 18u : 3u;
    do {
        uint16_t flags = (uint16_t)(info.dwFileAttributes & 0x37u);
        const char *name = win16_directory_entry_name(process, directory, info.cFileName);
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !matches_entry(name, pattern, flags, attributes)) continue;
        FILETIME local;
        uint16_t date = 0u, clock = 0u;
        if (FileTimeToLocalFileTime(&info.ftLastWriteTime, &local)) FileTimeToDosDateTime(&local, &date, &clock);
        error = append_result(search, name, flags, clock, date, info.nFileSizeHigh ? UINT32_MAX : info.nFileSizeLow);
    } while (!error && FindNextFileA(handle, &info));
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
        const char *name = win16_directory_entry_name(process, directory, entry->d_name);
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

uint16_t win16_find_first(xxemul_win16 *process, const char *path, uint16_t attributes, uint32_t dta,
                         uint8_t record[DTA_RECORD_SIZE])
{
    if (!record) return 5u;
    win16_search **link = find_search(process, dta);
    if (*link) discard_search(link);
    if (!path || !*path) return 3u;
    unsigned active = 0;
    for (const win16_search *search = process->searches; search; search = search->next) ++active;
    if (active >= SEARCH_LIMIT) return 8u;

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
    char directory[4096];
    uint16_t error = win16_resolve_path(process, parent, directory, sizeof(directory), 2);
    if (error) return error;
    win16_search *search = calloc(1, sizeof(*search));
    if (!search) return 8u;
    search->dta = dta;
    error = collect_entries(process, search, directory, pattern, attributes);
    if (error || !search->count) {
        discard_search(&search);
        return error ? error : 18u;
    }
    qsort(search->records, search->count, sizeof(*search->records), compare_records);
    search->next = process->searches;
    process->searches = search;
    return win16_find_next(process, dta, record);
}
