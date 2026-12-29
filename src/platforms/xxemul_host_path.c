/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#endif
#include "xxemul_host_path.h"

#include <xxfclib/io/xx_io.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#include <wchar.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/time.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

#if defined(_WIN32)
#define XXEMUL_HOST_COMPONENT_SIZE (260u * 4u)
#else
#define XXEMUL_HOST_COMPONENT_SIZE 260u
#endif

#if defined(_WIN32)
static wchar_t *native_path_with_codepage(const char *path, wchar_t *buffer, size_t capacity, UINT codepage)
{
    if (!path) { errno = EINVAL; return NULL; }
    DWORD flags = codepage == CP_UTF8 || (codepage == CP_ACP && GetACP() == CP_UTF8) ? MB_ERR_INVALID_CHARS : 0u;
    int count = MultiByteToWideChar(codepage, flags, path, -1, NULL, 0);
    if (count <= 0) {
        errno = EINVAL;
        return NULL;
    }
    wchar_t *wide = (size_t)count <= capacity ? buffer : malloc((size_t)count * sizeof(*wide));
    if (!wide) { errno = ENOMEM; return NULL; }
    if (MultiByteToWideChar(codepage, flags, path, -1, wide, count) == count) return wide;
    if (wide != buffer) free(wide);
    errno = EINVAL;
    return NULL;
}

static UINT host_input_codepage(const char *path)
{
    if (!path) return CP_UTF8;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0) ? CP_UTF8 : CP_ACP;
}

wchar_t *xxemul_host_native_path(const char *path, wchar_t *buffer, size_t capacity)
{
    if (!path) { errno = EINVAL; return NULL; }
    return native_path_with_codepage(path, buffer, capacity, host_input_codepage(path));
}

static int host_utf8_bytes(const wchar_t *path, char *out, size_t capacity)
{
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    if (!count) { errno = EINVAL; return 0; }
    if ((size_t)count > capacity) { errno = ENAMETOOLONG; return 0; }
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, out, count, NULL, NULL) == count;
}

static void host_windows_errno(DWORD error)
{
    switch (error) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: errno = ENOENT; break;
    case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: errno = EACCES; break;
    case ERROR_INVALID_NAME: case ERROR_INVALID_PARAMETER: errno = EINVAL; break;
    case ERROR_FILENAME_EXCED_RANGE: errno = ENAMETOOLONG; break;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: errno = ENOMEM; break;
    default: errno = EIO; break;
    }
}

static int host_special_name(const char *component, size_t length)
{
    static const wchar_t *const devices[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    wchar_t name[260];
    wchar_t digit;
    size_t stem;

    /* Win32 may trim or reinterpret these names before opening them. */
    if (!length || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, component, -1, name, 260)) return 1;
    length = wcslen(name);
    if (!length || name[length - 1u] == L'.' || name[length - 1u] == L' ') return 1;
    for (size_t i = 0u; i < length; ++i)
        if (name[i] < 32u || wcschr(L"\\/:*?\"<>|", name[i])) return 1;
    stem = wcscspn(name, L".");
    while (stem && name[stem - 1u] == L' ') --stem;
    for (size_t i = 0u; i < sizeof(devices) / sizeof(devices[0]); ++i)
        if (CompareStringOrdinal(name, (int)stem, devices[i], -1, TRUE) == CSTR_EQUAL) return 1;
    if (stem != 4u) return 0;
    digit = name[3];
    return ((digit >= L'1' && digit <= L'9') || digit == 0x00b9u || digit == 0x00b2u || digit == 0x00b3u) &&
           (CompareStringOrdinal(name, 3, L"COM", 3, TRUE) == CSTR_EQUAL || CompareStringOrdinal(name, 3, L"LPT", 3, TRUE) == CSTR_EQUAL);
}
#else
static int case_equal(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        if (tolower((unsigned char)*left) != tolower((unsigned char)*right)) {
            return 0;
        }
        ++left;
        ++right;
    }
    return *left == *right;
}

static int find_case_name(const char *directory, const char *requested, char *actual, size_t capacity)
{
    DIR *dir = opendir(directory);
    struct dirent *entry;
    int found = 0;

    if (dir == NULL) {
        return 0;
    }
    while ((entry = readdir(dir)) != NULL) {
        size_t length = strlen(entry->d_name);
        if (length < capacity && case_equal(entry->d_name, requested)) {
            memcpy(actual, entry->d_name, length + 1u);
            found = 1;
            if (strcmp(actual, requested) == 0) {
                break;
            }
        }
    }
    closedir(dir);
    return found;
}
#endif

int xxemul_host_dos_short_pattern(const char *name, uint8_t fields[11], int pattern)
{
    unsigned field = 0u, index = 0u;
    int star = 0;
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    memset(fields, ' ', 11u);
    if (pattern && !strcmp(name, "*")) {
        memset(fields, '?', 11u);
        return 1;
    }
    for (; *name; ++name) {
        unsigned char c = (unsigned char)*name;
        if (c == '.') {
            if (field != 0u) return 0;
            field = 8u;
            index = 0u;
            star = 0;
            continue;
        }
        if (c <= 32u || strchr("\\/:\"<>|", c)) return 0;
        if (c == '*' && pattern) {
            while (index < (field ? 3u : 8u)) fields[field + index++] = '?';
            star = 1;
            continue;
        }
        if (star) continue;
        if ((!pattern && (c == '*' || c == '?')) || index >= (field ? 3u : 8u)) return 0;
        fields[field + index++] = (uint8_t)toupper(c);
    }
    return fields[0] != ' ';
}

int xxemul_host_path_kind(const char *path)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return -1;
    DWORD attributes = GetFileAttributesW(wide);
    DWORD error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
    if (wide != buffer) free(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        host_windows_errno(error);
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    if ((attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0u) {
        errno = EACCES;
        return -1;
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u ? 2 : 1;
#else
    struct stat info;
    if (lstat(path, &info) != 0) {
        return 0;
    }
    if (S_ISLNK(info.st_mode)) {
        return -1;
    }
    if (S_ISDIR(info.st_mode)) {
        return 2;
    }
    return S_ISREG(info.st_mode) ? 1 : -1;
#endif
}

typedef struct host_entry {
    char *name;
    int directory;
} host_entry;

static int host_entry_order(const void *left, const void *right)
{
    return strcmp(((const host_entry *)left)->name, ((const host_entry *)right)->name);
}

static int host_entry_add(host_entry **list, size_t *count, size_t *room, const char *name, int directory)
{
    size_t length = strlen(name) + 1u;
    char *copy;
    if (*count == *room) {
        size_t larger = *room ? *room * 2u : 64u;
        host_entry *moved = (host_entry *)realloc(*list, larger * sizeof(**list));
        if (!moved) return 0;
        *list = moved;
        *room = larger;
    }
    copy = (char *)malloc(length);
    if (!copy) return 0;
    memcpy(copy, name, length);
    (*list)[*count].name = copy;
    (*list)[(*count)++].directory = directory;
    return 1;
}

int xxemul_host_directory_list(const char *path, void (*entry)(void *context, const char *name, int directory), void *context)
{
    host_entry *list = NULL;
    size_t count = 0, room = 0, i, length = strlen(path);
    int ok = 1;
    char *pattern = (char *)malloc(length + 3u);
    if (!pattern) return 0;
    memcpy(pattern, path, length + 1u);
#if defined(_WIN32)
    {
        WIN32_FIND_DATAW info;
        HANDLE handle;
        wchar_t buffer[MAX_PATH], *wide;
        memcpy(pattern + length, "/*", 3u);
        wide = xxemul_host_native_path(pattern, buffer, MAX_PATH);
        if (!wide) {
            free(pattern);
            return 0;
        }
        handle = FindFirstFileW(wide, &info);
        DWORD error = handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        if (wide != buffer) free(wide);
        if (handle == INVALID_HANDLE_VALUE) {
            free(pattern);
            host_windows_errno(error);
            return 0;
        }
        do {
            char name[1024];
            if (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) continue;
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, info.cFileName, -1, name, sizeof(name), NULL, NULL)) continue;
            if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
            ok = host_entry_add(&list, &count, &room, name, (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u);
        } while (ok && FindNextFileW(handle, &info));
        if (ok && (error = GetLastError()) != ERROR_NO_MORE_FILES) {
            host_windows_errno(error);
            ok = 0;
        }
        FindClose(handle);
    }
#else
    {
        DIR *handle = opendir(path);
        struct dirent *next;
        if (!handle) {
            free(pattern);
            return 0;
        }
        while (ok && (next = readdir(handle)) != NULL) {
            char full[4096];
            int kind;
            if (!strcmp(next->d_name, ".") || !strcmp(next->d_name, "..") ||
                snprintf(full, sizeof(full), "%s/%s", path, next->d_name) >= (int)sizeof(full)) continue;
            kind = xxemul_host_path_kind(full);
            if (kind > 0) ok = host_entry_add(&list, &count, &room, next->d_name, kind == 2);
        }
        closedir(handle);
    }
#endif
    free(pattern);
    if (count) qsort(list, count, sizeof(*list), host_entry_order);
    for (i = 0; i < count; ++i) {
        if (ok) entry(context, list[i].name, list[i].directory);
        free(list[i].name);
    }
    free(list);
    return ok;
}

/* Resolve components without allowing links to redirect a host open. */
static uint16_t host_resolve(const char *root, const char *guest, char *host, size_t capacity, int creating, int dos)
{
    const char *cursor = guest;
    size_t used = strlen(root);
    int components = 0;
#if !defined(_WIN32)
    (void)dos;
#endif

    /* Mode 2 resolves an existing directory for bounded FindFirst searches. */
    int directory = creating == 2;
    int existing_entry = creating == XXEMUL_HOST_RESOLVE_ENTRY;
    if (used == 0u || used + 1u >= capacity) {
        return 3u;
    }
    if (xxemul_host_path_kind(root) != 2) return 3u;
    memcpy(host, root, used + 1u);
    if (isalpha((unsigned char)cursor[0]) && cursor[1] == ':') {
        cursor += 2;
    }
    while (*cursor == '/' || *cursor == '\\') {
        ++cursor;
    }
    while (*cursor != '\0') {
        char component[XXEMUL_HOST_COMPONENT_SIZE];
        size_t length = 0u;
        size_t parent_length;
        int kind;
        int last;

        while (*cursor != '\0' && *cursor != '/' && *cursor != '\\') {
            unsigned char c = (unsigned char)*cursor++;
            if (c < 32u || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || length + 1u >= sizeof(component)) {
                return 3u;
            }
            component[length++] = (char)c;
        }
        component[length] = '\0';
        while (*cursor == '/' || *cursor == '\\') {
            ++cursor;
        }
        if (length == 0u || strcmp(component, ".") == 0) {
            continue;
        }
        if (strcmp(component, "..") == 0) {
            return 3u;
        }
#if defined(_WIN32)
        {
            wchar_t buffer[260];
            wchar_t *wide = native_path_with_codepage(component, buffer, 260, dos ? CP_ACP : host_input_codepage(component));
            int converted;
            if (!wide) return 3u;
            /* Decode before joining: a legacy guest name must not change the
             * encoding of the UTF-8 root or of an earlier component. */
            converted = host_utf8_bytes(wide, component, sizeof(component));
            if (wide != buffer) free(wide);
            if (!converted) return 3u;
            length = strlen(component);
        }
        if (host_special_name(component, length)) return 5u;
#endif
        last = *cursor == '\0';
        parent_length = used;
#if !defined(_WIN32)
        {
            char actual[XXEMUL_HOST_COMPONENT_SIZE];
            if (find_case_name(host, component, actual, sizeof(actual))) {
                memcpy(component, actual, strlen(actual) + 1u);
                length = strlen(component);
            }
        }
#endif
        if (used + 1u + length >= capacity) {
            return 3u;
        }
        host[used++] = '/';
        memcpy(host + used, component, length + 1u);
        used += length;
        kind = xxemul_host_path_kind(host);
        if (!last && kind == 0) {
            return 3u;
        }
        if (kind < 0 || (!last && kind != 2) || (last && (directory ? kind != 2 : !existing_entry && kind == 2))) {
            return 5u;
        }
        if (last && kind == 0 && (!creating || existing_entry)) {
            return 2u;
        }
        if (last && kind == 0 && creating) {
            host[parent_length] = '\0';
            if (xxemul_host_path_kind(host) != 2) {
                return 3u;
            }
            host[parent_length] = '/';
        }
        ++components;
    }
    return components != 0 || directory ? 0u : 3u;
}

uint16_t xxemul_host_resolve(const char *root, const char *guest, char *host, size_t capacity, int creating)
{
    return host_resolve(root, guest, host, capacity, creating, 0);
}

uint16_t xxemul_host_resolve_dos(const char *root, const char *guest, char *host, size_t capacity, int creating)
{
    return host_resolve(root, guest, host, capacity, creating, 1);
}

#if defined(_WIN32)
static int host_native_bytes(const wchar_t *path, char *out, size_t capacity)
{
    int capacity_bytes = capacity > INT_MAX ? INT_MAX : (int)capacity;
    if (!capacity_bytes || !WideCharToMultiByte(CP_ACP, 0, path, -1, out, capacity_bytes, NULL, NULL)) {
        errno = GetLastError() == ERROR_INSUFFICIENT_BUFFER || !capacity_bytes ? ENAMETOOLONG : EINVAL;
        return 0;
    }
    wchar_t buffer[MAX_PATH];
    wchar_t *roundtrip = native_path_with_codepage(out, buffer, MAX_PATH, CP_ACP);
    int matches = roundtrip && wcscmp(path, roundtrip) == 0;
    if (roundtrip && !matches) errno = EINVAL;
    if (roundtrip != buffer) free(roundtrip);
    return matches;
}

static int host_root_path_windows(char *root, size_t capacity, const char *workdir, int dos)
{
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(workdir, buffer, MAX_PATH);
    if (!wide) return 0;
    wchar_t *absolute = _wfullpath(NULL, wide, 0u);
    if (wide != buffer) free(wide);
    if (!absolute) return 0;
    size_t length = wcslen(absolute);
    while (length > 3u && (absolute[length - 1u] == L'\\' || absolute[length - 1u] == L'/')) absolute[--length] = L'\0';

    /* Inspect the real wide directory, never reinterpret encoded ANSI output. */
    DWORD attributes = GetFileAttributesW(absolute);
    int matches = 0;
    if (attributes == INVALID_FILE_ATTRIBUTES) host_windows_errno(GetLastError());
    else if ((attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) errno = EACCES;
    else matches = dos ? host_native_bytes(absolute, root, capacity) : host_utf8_bytes(absolute, root, capacity);
    free(absolute);
    return matches;
}
#endif

int xxemul_host_root_path(char *root, size_t capacity, const char *workdir)
{
#if defined(_WIN32)
    return host_root_path_windows(root, capacity, workdir, 0);
#else
    struct stat info;
    char *resolved = realpath(workdir, NULL);
    size_t length;

    if (resolved == NULL) {
        return 0;
    }
    length = strlen(resolved);
    if (length >= capacity) {
        free(resolved);
        return 0;
    }
    memcpy(root, resolved, length + 1u);
    free(resolved);
    return stat(root, &info) == 0 && S_ISDIR(info.st_mode);
#endif
}

int xxemul_host_dos_root_path(char *root, size_t capacity, const char *workdir)
{
#if defined(_WIN32)
    return host_root_path_windows(root, capacity, workdir, 1);
#else
    return xxemul_host_root_path(root, capacity, workdir);
#endif
}

int xxemul_host_path_upgrade(char *path, size_t capacity)
{
    path[capacity - 1u] = '\0';
#if defined(_WIN32)
    if (host_input_codepage(path) != CP_UTF8) {
        wchar_t buffer[MAX_PATH];
        wchar_t *wide = native_path_with_codepage(path, buffer, MAX_PATH, CP_ACP);
        if (!wide) return 0;
        int ok = host_utf8_bytes(wide, path, capacity);
        if (wide != buffer) free(wide);
        return ok;
    }
#endif
    return 1;
}

const char *xxemul_host_path_relative(const char *root, const char *path)
{
    size_t offset;
    if (!*root) return NULL;
#if defined(_WIN32)
    wchar_t root_buffer[MAX_PATH], path_buffer[MAX_PATH];
    wchar_t *wide_root = native_path_with_codepage(root, root_buffer, MAX_PATH, CP_UTF8);
    wchar_t *wide_path = native_path_with_codepage(path, path_buffer, MAX_PATH, CP_UTF8);
    if (wide_root) for (wchar_t *p = wide_root; *p; ++p) if (*p == L'/') *p = L'\\';
    if (wide_path) for (wchar_t *p = wide_path; *p; ++p) if (*p == L'/') *p = L'\\';
    size_t wide_length = wide_root ? wcslen(wide_root) : 0u;
    while (wide_length && (wide_root[wide_length - 1u] == L'/' || wide_root[wide_length - 1u] == L'\\')) --wide_length;
    int inside = wide_root && wide_path && wcslen(wide_path) >= wide_length &&
                 CompareStringOrdinal(wide_root, (int)wide_length, wide_path, (int)wide_length, TRUE) == CSTR_EQUAL;
    offset = inside ? (size_t)WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide_path, (int)wide_length, NULL, 0, NULL, NULL) : 0u;
    if (wide_root != root_buffer) free(wide_root);
    if (wide_path != path_buffer) free(wide_path);
    if (!inside) return NULL;
#else
    size_t length = strlen(root);
    while (length && (root[length - 1u] == '/' || root[length - 1u] == '\\')) --length;
    if (strncmp(root, path, length)) return NULL;
    offset = length;
#endif
    if (path[offset] && path[offset] != '/' && path[offset] != '\\') return NULL;
    while (path[offset] == '/' || path[offset] == '\\') ++offset;
    return path + offset;
}

int xxemul_host_dos_filename(char *target, size_t capacity, const char *name)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(name, buffer, MAX_PATH);
    if (!wide) return 0;
    int matches = host_native_bytes(wide, target, capacity);
    if (wide != buffer) free(wide);
    return matches;
#else
    size_t length = strlen(name);
    if (length >= capacity) return 0;
    memcpy(target, name, length + 1u);
    return 1;
#endif
}

int xxemul_host_file_remove(const char *path)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return -1;
    int result = _wremove(wide);
    if (wide != buffer) free(wide);
    return result;
#else
    return remove(path);
#endif
}

int xxemul_host_directory_create(const char *path)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return -1;
    int result = _wmkdir(wide);
    if (wide != buffer) free(wide);
    return result;
#else
    return mkdir(path, 0700);
#endif
}

int xxemul_host_directory_remove(const char *path)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return -1;
    int result = _wrmdir(wide);
    if (wide != buffer) free(wide);
    return result;
#else
    return rmdir(path);
#endif
}

int xxemul_host_file_rename(const char *source, const char *destination)
{
#if defined(_WIN32)
    wchar_t old_buffer[MAX_PATH], new_buffer[MAX_PATH];
    wchar_t *old_path = xxemul_host_native_path(source, old_buffer, MAX_PATH);
    if (!old_path) return -1;
    wchar_t *new_path = xxemul_host_native_path(destination, new_buffer, MAX_PATH);
    int result = new_path ? _wrename(old_path, new_path) : -1;
    if (new_path != new_buffer) free(new_path);
    if (old_path != old_buffer) free(old_path);
    return result;
#else
    return rename(source, destination);
#endif
}

struct xx_io_device *xxemul_host_file_open(const char *path, const char *mode)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return NULL;
    xx_io_device *device = xx_io_file_open_w(wide, mode);
    if (wide != buffer) free(wide);
    return device;
#else
    return xx_io_file_open(path, mode);
#endif
}

int xxemul_host_file_replace(const char *source, const char *destination, int overwrite)
{
#if defined(_WIN32)
    wchar_t source_buffer[MAX_PATH], destination_buffer[MAX_PATH];
    wchar_t *wide_source = xxemul_host_native_path(source, source_buffer, MAX_PATH);
    if (!wide_source) return 0;
    wchar_t *wide_destination = xxemul_host_native_path(destination, destination_buffer, MAX_PATH);
    int replaced = wide_destination && xx_io_file_replace_w(wide_source, wide_destination, overwrite != 0);
    if (wide_source != source_buffer) free(wide_source);
    if (wide_destination != destination_buffer) free(wide_destination);
    return replaced;
#else
    return xx_io_file_replace_a(source, destination, overwrite != 0);
#endif
}

int xxemul_host_file_dos_attributes(const char *path, uint16_t *attributes, int set)
{
    const unsigned writable = 0x27u;
    if (!path || !attributes || (set && (*attributes & ~writable))) return 0;
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return 0;
    DWORD native = GetFileAttributesW(wide);
    int ok = native != INVALID_FILE_ATTRIBUTES && (native & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) == 0u;
    if (ok && set) {
        DWORD selected = (native & (FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED)) | *attributes;
        ok = SetFileAttributesW(wide, selected ? selected : FILE_ATTRIBUTE_NORMAL) != 0;
    } else if (ok) {
        *attributes = (uint16_t)(native & (writable | FILE_ATTRIBUTE_DIRECTORY));
    }
    if (wide != buffer) free(wide);
    return ok;
#else
    struct stat info;
    if (lstat(path, &info) != 0 || (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode))) return 0;
    unsigned flags = S_ISDIR(info.st_mode) ? 0x10u : 0x20u;
    const char *base = strrchr(path, '/');
    if ((base ? base + 1 : path)[0] == '.') flags |= 2u;
    if (!(info.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH))) flags |= 1u;
    if (set) {
        if ((*attributes & 6u) != (flags & 6u)) return 0;
        mode_t mode = *attributes & 1u ? info.st_mode & ~(mode_t)(S_IWUSR | S_IWGRP | S_IWOTH) : info.st_mode | S_IWUSR;
        return chmod(path, mode) == 0;
    }
    *attributes = (uint16_t)flags;
    return 1;
#endif
}

int xxemul_host_file_modified(const char *path, uint64_t *nanoseconds, int set)
{
#if defined(_WIN32)
    const uint64_t epoch = UINT64_C(116444736000000000);
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    ULARGE_INTEGER ticks;
    FILETIME time;
    int ok = 0;
    if (!wide) return 0;
    if (set) {
        HANDLE handle = CreateFileW(wide, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (handle != INVALID_HANDLE_VALUE) {
            ticks.QuadPart = *nanoseconds / 100u + epoch;
            time.dwLowDateTime = ticks.LowPart; time.dwHighDateTime = ticks.HighPart;
            ok = SetFileTime(handle, NULL, NULL, &time) != 0;
            CloseHandle(handle);
        }
    } else {
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (GetFileAttributesExW(wide, GetFileExInfoStandard, &info)) {
            ticks.LowPart = info.ftLastWriteTime.dwLowDateTime; ticks.HighPart = info.ftLastWriteTime.dwHighDateTime;
            *nanoseconds = ticks.QuadPart > epoch ? (ticks.QuadPart - epoch) * 100u : 0u;
            ok = 1;
        }
    }
    if (wide != buffer) free(wide);
    return ok;
#else
    struct stat info;
    if (lstat(path, &info) != 0 || S_ISLNK(info.st_mode)) return 0;
    if (set) {
        struct timeval times[2];
        times[0].tv_sec = info.st_atime; times[0].tv_usec = 0;
        times[1].tv_sec = (time_t)(*nanoseconds / 1000000000u);
        times[1].tv_usec = (suseconds_t)(*nanoseconds % 1000000000u / 1000u);
        return utimes(path, times) == 0;
    }
#if defined(__APPLE__)
    *nanoseconds = (uint64_t)info.st_mtimespec.tv_sec * 1000000000u + (uint64_t)info.st_mtimespec.tv_nsec;
#else
    *nanoseconds = (uint64_t)info.st_mtim.tv_sec * 1000000000u + (uint64_t)info.st_mtim.tv_nsec;
#endif
    return 1;
#endif
}

int xxemul_host_file_set_creation_time(const char *path, int64_t seconds)
{
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide;
    HANDLE handle;
    BY_HANDLE_FILE_INFORMATION info;
    ULARGE_INTEGER ticks;
    FILETIME creation;
    int ok = 0;
    if (!path || seconds < 0 || seconds > INT64_C(253402300799)) return 0;
    wide = xxemul_host_native_path(path, buffer, MAX_PATH);
    if (!wide) return 0;
    handle = CreateFileW(wide, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (handle != INVALID_HANDLE_VALUE) {
        if (GetFileInformationByHandle(handle, &info) && !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))) {
            ticks.QuadPart = ((uint64_t)seconds + UINT64_C(11644473600)) * UINT64_C(10000000);
            creation.dwLowDateTime = ticks.LowPart; creation.dwHighDateTime = ticks.HighPart;
            ok = SetFileTime(handle, &creation, NULL, NULL) != 0;
        }
        CloseHandle(handle);
    }
    if (wide != buffer) free(wide);
    return ok;
#else
    (void)path; (void)seconds;
    return 0;
#endif
}

int xxemul_host_dos_drive_space(const char *root, uint16_t *available, uint16_t *total)
{
    uint64_t total_bytes, available_bytes;
    if (!root || !available || !total) return 0;
#if defined(_WIN32)
    wchar_t buffer[MAX_PATH];
    wchar_t *wide = xxemul_host_native_path(root, buffer, MAX_PATH);
    ULARGE_INTEGER available_size, total_size;
    if (!wide) return 0;
    int ok = GetDiskFreeSpaceExW(wide, &available_size, &total_size, NULL) != 0;
    if (wide != buffer) free(wide);
    if (!ok) return 0;
    available_bytes = available_size.QuadPart;
    total_bytes = total_size.QuadPart;
#else
    struct statvfs info;
    if (statvfs(root, &info) != 0) return 0;
    uint64_t unit = info.f_frsize != 0u ? (uint64_t)info.f_frsize : (uint64_t)info.f_bsize;
    uint64_t blocks = (uint64_t)info.f_blocks, free_blocks = (uint64_t)info.f_bavail;
    total_bytes = unit && blocks > UINT64_MAX / unit ? UINT64_MAX : blocks * unit;
    available_bytes = unit && free_blocks > UINT64_MAX / unit ? UINT64_MAX : free_blocks * unit;
#endif
    uint64_t total_clusters = total_bytes / 4096u, available_clusters = available_bytes / 4096u;
    *total = (uint16_t)(total_clusters > UINT16_MAX ? UINT16_MAX : total_clusters);
    *available = (uint16_t)(available_clusters > *total ? *total : available_clusters);
    return 1;
}

int xxemul_host_mounts_add(xxemul_host_mounts *mounts, const char *name, const char *directory)
{
    char root[4096];
    size_t length, i;
    char *copy;
    if (!mounts || !name || !directory || !*directory || mounts->count >= XXEMUL_HOST_MOUNT_LIMIT) return 0;
    length = strlen(name);
    while (length > 1u && name[length - 1u] == '/') --length;
    if (!length || length >= sizeof(mounts->items[0].name)) return 0;
    for (i = 0u; i < mounts->count; ++i)
        if (strlen(mounts->items[i].name) == length && memcmp(mounts->items[i].name, name, length) == 0) return 0;
    if (!xxemul_host_root_path(root, sizeof(root), directory)) return 0;
    copy = malloc(strlen(root) + 1u);
    if (!copy) return 0;
    strcpy(copy, root);
    memcpy(mounts->items[mounts->count].name, name, length);
    mounts->items[mounts->count].name[length] = '\0';
    mounts->items[mounts->count++].root = copy;
    return 1;
}

int xxemul_host_mounts_copy(xxemul_host_mounts *target, const xxemul_host_mounts *source)
{
    size_t i;
    for (i = 0u; i < source->count; ++i) {
        size_t length = strlen(source->items[i].root) + 1u;
        char *copy;
        if (target->count >= XXEMUL_HOST_MOUNT_LIMIT || !(copy = malloc(length))) return 0;
        memcpy(copy, source->items[i].root, length);
        memcpy(target->items[target->count].name, source->items[i].name, sizeof(source->items[i].name));
        target->items[target->count++].root = copy;
    }
    return 1;
}

void xxemul_host_mounts_free(xxemul_host_mounts *mounts)
{
    size_t i;
    if (!mounts) return;
    for (i = 0u; i < mounts->count; ++i) free(mounts->items[i].root);
    memset(mounts, 0, sizeof(*mounts));
}

const char *xxemul_host_mounts_unix(const xxemul_host_mounts *mounts, const char *guest, const char **relative)
{
    size_t i;
    if (!guest) return NULL;
    for (i = 0u; i < mounts->count; ++i) {
        size_t length = strlen(mounts->items[i].name);
        if (strncmp(guest, mounts->items[i].name, length) != 0 || (guest[length] && guest[length] != '/')) continue;
        while (guest[length] == '/') ++length;
        *relative = guest + length;
        return mounts->items[i].root;
    }
    return NULL;
}

const char *xxemul_host_mounts_volume(const xxemul_host_mounts *mounts, const char *guest, const char **relative)
{
    const char *colon = guest ? strchr(guest, ':') : NULL;
    size_t i, j, length;
    if (!colon) return NULL;
    length = (size_t)(colon - guest);
    for (i = 0u; i < mounts->count; ++i) {
        const char *name = mounts->items[i].name;
        if (strlen(name) != length) continue;
        for (j = 0u; j < length && tolower((unsigned char)name[j]) == tolower((unsigned char)guest[j]); ++j) {}
        if (j != length) continue;
        *relative = colon + 1;
        return mounts->items[i].root;
    }
    return NULL;
}

uint64_t xxemul_host_milliseconds(void)
{
#if defined(_WIN32)
    return GetTickCount64();
#else
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return 0;
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
#endif
}

void xxemul_host_pause(unsigned milliseconds)
{
#if defined(_WIN32)
    Sleep(milliseconds);
#else
    struct timespec rest;
    rest.tv_sec = (time_t)(milliseconds / 1000u);
    rest.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    (void)nanosleep(&rest, NULL);
#endif
}
