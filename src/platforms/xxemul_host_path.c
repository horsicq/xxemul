/* Copyright (c) 2026 hors<horsicq@gmail.com> */
#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#endif
#include "xxemul_host_path.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#define XXEMUL_HOST_COMPONENT_SIZE 260u

#if !defined(_WIN32)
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

int xxemul_host_path_kind(const char *path)
{
#if defined(_WIN32)
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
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

/* Resolve DOS paths component by component; no symlink or reparse point may
 * redirect an xxfclib open outside the configured workspace. */
uint16_t xxemul_host_resolve(const char *root, const char *guest, char *host, size_t capacity, int creating)
{
    const char *cursor = guest;
    size_t used = strlen(root);
    int components = 0;

    /* Mode 2 resolves an existing directory for bounded FindFirst searches. */
    int directory = creating == 2;
    if (used == 0u || used + 1u >= capacity) {
        return 3u;
    }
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
        if (kind < 0 || (!last && kind != 2) || (last && (directory ? kind != 2 : kind == 2))) {
            return 5u;
        }
        if (last && kind == 0 && !creating) {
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

int xxemul_host_root_path(char *root, size_t capacity, const char *workdir)
{
#if defined(_WIN32)
    DWORD attributes;
    if (_fullpath(root, workdir, capacity) == NULL) {
        return 0;
    }
    attributes = GetFileAttributesA(root);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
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
