/* SPDX-License-Identifier: MIT */
#ifndef _WIN32
/* glibc declares realpath with the X/Open interfaces enabled. */
#if defined(__linux__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
/* _POSIX_C_SOURCE alone hides O_NOFOLLOW on macOS. */
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#endif
#include "windows_manifest.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#define MANIFEST_ENTRIES_INITIAL 32u

typedef struct manifest_entry {
    xxemul_windows_scratch_entry view;
    char *path;
    char *related_path;
} manifest_entry;

typedef struct manifest_entries {
    manifest_entry *items;
    size_t count, capacity;
    int failed;
} manifest_entries;

/* A regular file as the guest left it. */
typedef struct manifest_file {
    char *path;
    uint64_t size;
    uint8_t sha256[32];
} manifest_file;

typedef struct manifest_files {
    manifest_file *items;
    size_t count, capacity;
    int failed;
} manifest_files;

/* A registry key (name is NULL) or a value, in one allocation. */
typedef struct manifest_registry_entry {
    uint16_t *key, *name;
    uint8_t *data;
    size_t size;
    uint32_t type;
} manifest_registry_entry;

struct cxe_manifest_registry {
    manifest_registry_entry *items;
    size_t count, capacity;
    int failed;
};

typedef struct manifest_buffer {
    char *bytes;
    size_t length, capacity;
    int failed;
} manifest_buffer;

static void manifest_error(char *error, size_t size, const char *format, ...)
{
    if (!error || !size) return;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error, size, format, arguments);
    va_end(arguments);
}

static char *manifest_strdup(const char *text)
{
    size_t length = strlen(text) + 1u;
    char *copy = (char *)malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

static void manifest_list_free(cxe_manifest_string_list *list)
{
    for (size_t i = 0; i < list->count; ++i) free(list->items[i]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int manifest_list_copy(cxe_manifest_string_list *list, const char *const *items, size_t count)
{
    if (count > 4096u) return 0;
    list->items = count ? (char **)calloc(count, sizeof(*list->items)) : NULL;
    if (count && !list->items) return 0;
    list->count = count;
    for (size_t i = 0; i < count; ++i) {
        if (!items[i] || !(list->items[i] = manifest_strdup(items[i]))) {
            manifest_list_free(list);
            return 0;
        }
    }
    return 1;
}

static int manifest_ascii_equal(const char *left, const char *right)
{
    while (*left && *right) {
        if (tolower((unsigned char)*left++) != tolower((unsigned char)*right++)) return 0;
    }
    return *left == *right;
}

static int manifest_guest_path(char *output, size_t capacity, const char *input, int directory)
{
    if (!input || strlen(input) >= capacity || (input[0] != 'C' && input[0] != 'c') || input[1] != ':' ||
        (input[2] != '/' && input[2] != '\\')) return 0;
    output[0] = 'C'; output[1] = ':'; output[2] = '/';
    size_t used = 3u, part = 0u;
    for (size_t i = 3u;; ++i) {
        char c = input[i];
        if (!c || c == '/' || c == '\\') {
            if (part) {
                const char *component = output + used - part;
                if ((part == 1u && component[0] == '.') || (part == 2u && component[0] == '.' && component[1] == '.')) return 0;
            }
            part = 0u;
        } else {
            if ((unsigned char)c < 32u || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
            if (used + 1u >= capacity) return 0;
            output[used++] = c;
            ++part;
        }
        if (!c) break;
        if ((c == '/' || c == '\\') && used + 1u < capacity && input[i + 1u]) {
            if (used && output[used - 1u] != '/') output[used++] = '/';
        }
    }
    while (used > 3u && output[used - 1u] == '/') --used;
    output[used] = 0;
    return !directory || used > 3u;
}

static int manifest_relative_path(char *output, size_t capacity, const char *input)
{
    size_t used = 0u, component = 0u;
    if (!input || !*input || strlen(input) >= capacity || input[0] == '/' || input[0] == '\\' ||
        (isalpha((unsigned char)input[0]) && input[1] == ':')) return 0;
    for (size_t i = 0;; ++i) {
        char c = input[i];
        if (!c || c == '/' || c == '\\') {
            if (!component) return 0;
            if ((component == 1u && output[used - 1u] == '.') ||
                (component == 2u && output[used - 1u] == '.' && output[used - 2u] == '.')) return 0;
            component = 0u;
            if (c) {
                if (used + 1u >= capacity) return 0;
                output[used++] = '/';
            }
        } else {
            if ((unsigned char)c < 32u || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
            if (used + 1u >= capacity) return 0;
            output[used++] = c;
            ++component;
        }
        if (!c) break;
    }
    output[used] = 0;
    return used != 0u;
}

#ifdef _WIN32
/* Paths are UTF-8 here; the "A" functions would read them in the code page. */
static int manifest_wide(const char *path, wchar_t *wide, size_t capacity)
{
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, (int)capacity) > 0;
}
#endif

static int manifest_host_exists(const char *path)
{
#ifdef _WIN32
    wchar_t wide[CXE_MANIFEST_PATH_SIZE];
    return !manifest_wide(path, wide, CXE_MANIFEST_PATH_SIZE) || GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat info;
    return lstat(path, &info) == 0;
#endif
}

static int manifest_canonical_fresh(char *output, size_t capacity, const char *input)
{
    char copy[CXE_MANIFEST_PATH_SIZE], parent[CXE_MANIFEST_PATH_SIZE], canonical[CXE_MANIFEST_PATH_SIZE];
    const char *name;
    size_t length;
    if (!input || !*input || strlen(input) >= sizeof(copy)) return 0;
    for (size_t i = 0; input[i]; ++i) if ((unsigned char)input[i] < 32u) return 0;
    memcpy(copy, input, strlen(input) + 1u);
#ifdef _WIN32
    for (char *p = copy; *p; ++p) if (*p == '/') *p = '\\';
    length = strlen(copy);
    while (length > 3u && copy[length - 1u] == '\\') copy[--length] = 0;
    char *separator = strrchr(copy, '\\');
    if (separator) {
        name = separator + 1u;
        if (separator == copy || (separator == copy + 2u && copy[1] == ':')) separator[1] = 0;
        else *separator = 0;
    } else {
        name = copy;
        memcpy(parent, ".", 2u);
    }
    if (separator) {
        size_t parent_length = strlen(copy) + 1u;
        if (parent_length > sizeof(parent)) return 0;
        memcpy(parent, copy, parent_length);
    }
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..") )
        return 0;
    wchar_t wide[CXE_MANIFEST_PATH_SIZE], full[CXE_MANIFEST_PATH_SIZE];
    DWORD full_length = manifest_wide(parent, wide, CXE_MANIFEST_PATH_SIZE) ?
        GetFullPathNameW(wide, CXE_MANIFEST_PATH_SIZE, full, NULL) : 0u;
    if (!full_length || full_length >= CXE_MANIFEST_PATH_SIZE ||
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, full, -1, canonical, (int)sizeof(canonical), NULL, NULL) <= 0) return 0;
    DWORD attributes = GetFileAttributesW(full);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    int written = snprintf(output, capacity, "%s%s%s", canonical, canonical[strlen(canonical) - 1u] == '\\' ? "" : "\\", name);
    if (written < 0 || (size_t)written >= capacity) return 0;
    for (char *p = output; *p; ++p) if (*p == '\\') *p = '/';
#else
    length = strlen(copy);
    while (length > 1u && copy[length - 1u] == '/') copy[--length] = 0;
    char *separator = strrchr(copy, '/');
    if (separator) {
        name = separator + 1u;
        if (separator == copy) separator[1] = 0;
        else *separator = 0;
        if (strlen(copy) + 1u > sizeof(parent)) return 0;
        memcpy(parent, copy, strlen(copy) + 1u);
    } else {
        name = copy;
        memcpy(parent, ".", 2u);
    }
    if (!*name || !strcmp(name, ".") || !strcmp(name, "..")) return 0;
    char *resolved = realpath(parent, NULL);
    if (!resolved) return 0;
    if (strlen(resolved) >= sizeof(canonical)) { free(resolved); return 0; }
    memcpy(canonical, resolved, strlen(resolved) + 1u);
    free(resolved);
    struct stat info;
    if (stat(canonical, &info) || !S_ISDIR(info.st_mode)) return 0;
    int written = snprintf(output, capacity, "%s%s%s", canonical, !strcmp(canonical, "/") ? "" : "/", name);
    if (written < 0 || (size_t)written >= capacity) return 0;
#endif
    if (strlen(output) >= capacity || manifest_host_exists(output)) return 0;
    return 1;
}

static int manifest_prefix_equal(const char *path, const char *prefix, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        if (!path[i] || tolower((unsigned char)path[i]) != tolower((unsigned char)prefix[i])) return 0;
    }
    return 1;
}

static int manifest_path_inside(const char *path, const char *directory)
{
    size_t length = strlen(directory);
    while (length > 1u && directory[length - 1u] == '/') --length;
    if (!manifest_prefix_equal(path, directory, length)) return 0;
    return !path[length] || path[length] == '/';
}

static void manifest_registry_free(cxe_manifest_registry *registry)
{
    if (!registry) return;
    for (size_t i = 0; i < registry->count; ++i) free(registry->items[i].key);
    free(registry->items);
    free(registry);
}

void cxe_windows_manifest_clear(cxe_windows_manifest *manifest)
{
    if (!manifest) return;
    manifest_registry_free(manifest->registry);
    manifest_list_free(&manifest->required);
    manifest_list_free(&manifest->components);
    free(manifest);
}

int cxe_windows_manifest_configure(cxe_windows_manifest *manifest, const char *report_path, const char *output_path,
                                   const char *guest_directory, const char *const *required, size_t required_count,
                                   const char *script_name, const char *script_version, char *error, size_t error_size)
{
    if (!manifest || manifest->enabled) {
        manifest_error(error, error_size, "WINDOWS.extractionManifest can only be configured once during initialization");
        return 0;
    }
    cxe_windows_manifest *configured = (cxe_windows_manifest *)calloc(1u, sizeof(*configured));
    if (!configured) {
        manifest_error(error, error_size, "Cannot allocate the extraction manifest");
        return 0;
    }
    char canonical_report[sizeof(configured->report_path)], canonical_output[sizeof(configured->output_path)];
    char canonical_guest[sizeof(configured->guest_directory)];
    int valid = manifest_canonical_fresh(canonical_report, sizeof(canonical_report), report_path) &&
                  manifest_canonical_fresh(canonical_output, sizeof(canonical_output), output_path) &&
                  manifest_guest_path(canonical_guest, sizeof(canonical_guest), guest_directory, 1);
    if (!valid) {
        manifest_error(error, error_size,
                       "Extraction manifest requires fresh host report/output paths with existing parents and a non-root absolute guest C: directory");
        cxe_windows_manifest_clear(configured);
        return 0;
    }
    if (manifest_path_inside(canonical_report, canonical_output)) {
        manifest_error(error, error_size, "The extraction report must be outside the extracted output directory");
        cxe_windows_manifest_clear(configured);
        return 0;
    }
    if (!manifest_list_copy(&configured->required, required, required_count)) {
        manifest_error(error, error_size, "Cannot copy required payload paths");
        cxe_windows_manifest_clear(configured);
        return 0;
    }
    for (size_t i = 0; i < required_count; ++i) {
        char normalized[CXE_MANIFEST_GUEST_PATH_SIZE];
        if (!manifest_relative_path(normalized, sizeof(normalized), required[i])) {
            manifest_error(error, error_size, "Invalid required payload path '%s'", required[i]);
            cxe_windows_manifest_clear(configured);
            return 0;
        }
        free(configured->required.items[i]);
        configured->required.items[i] = manifest_strdup(normalized);
        if (!configured->required.items[i]) {
            cxe_windows_manifest_clear(configured);
            return 0;
        }
        for (size_t j = 0; j < i; ++j) if (manifest_ascii_equal(configured->required.items[j], normalized)) {
            manifest_error(error, error_size, "Duplicate required payload path '%s'", normalized);
            cxe_windows_manifest_clear(configured);
            return 0;
        }
    }
    configured->enabled = 1;
    memcpy(configured->report_path, canonical_report, strlen(canonical_report) + 1u);
    memcpy(configured->output_path, canonical_output, strlen(canonical_output) + 1u);
    memcpy(configured->guest_directory, canonical_guest, strlen(canonical_guest) + 1u);
    snprintf(configured->script_name, sizeof(configured->script_name), "%s", script_name ? script_name : "unknown");
    snprintf(configured->script_version, sizeof(configured->script_version), "%s", script_version ? script_version : "unknown");
    *manifest = *configured;
    free(configured);
    return 1;
}

int cxe_windows_manifest_select(cxe_windows_manifest *manifest, const char *guest_directory,
                                const char *const *components, size_t component_count, char *error, size_t error_size)
{
    char canonical[CXE_MANIFEST_GUEST_PATH_SIZE];
    if (!manifest || !manifest->enabled) return 1; /* Selection is harmless when reporting is not requested. */
    if (manifest->selected || !manifest_guest_path(canonical, sizeof(canonical), guest_directory, 1) ||
        !manifest_ascii_equal(canonical, manifest->guest_directory)) {
        manifest_error(error, error_size, "Observed extraction destination does not match MANIFEST_GUEST_DIR");
        return 0;
    }
    if (!manifest_list_copy(&manifest->components, components, component_count)) {
        manifest_error(error, error_size, "Cannot record selected extraction components");
        return 0;
    }
    manifest->selected = 1;
    return 1;
}

static int manifest_compare_wide(const uint16_t *left, const uint16_t *right)
{
    while (*left && *left == *right) { ++left; ++right; }
    return (*left > *right) - (*left < *right);
}

/* A key comes before its values. */
static int manifest_compare_registry(const void *left, const void *right)
{
    const manifest_registry_entry *a = (const manifest_registry_entry *)left, *b = (const manifest_registry_entry *)right;
    int order = manifest_compare_wide(a->key, b->key);
    if (order) return order;
    if (!a->name || !b->name) return (a->name != NULL) - (b->name != NULL);
    return manifest_compare_wide(a->name, b->name);
}

static size_t manifest_wide_size(const uint16_t *text)
{
    size_t length = 0u;
    while (text[length]) ++length;
    return (length + 1u) * sizeof(*text);
}

static int manifest_collect_registry(void *user, const xxemul_windows_registry_entry *entry)
{
    cxe_manifest_registry *registry = (cxe_manifest_registry *)user;
    if (registry->count == registry->capacity) {
        size_t capacity = registry->capacity ? registry->capacity * 2u : MANIFEST_ENTRIES_INITIAL;
        manifest_registry_entry *items = (manifest_registry_entry *)realloc(registry->items, capacity * sizeof(*items));
        if (!items) { registry->failed = 1; return 1; }
        registry->items = items;
        registry->capacity = capacity;
    }
    size_t key_size = manifest_wide_size(entry->key), name_size = entry->name ? manifest_wide_size(entry->name) : 0u;
    uint8_t *bytes = (uint8_t *)malloc(key_size + name_size + entry->size);
    if (!bytes) { registry->failed = 1; return 1; }
    manifest_registry_entry *copy = &registry->items[registry->count++];
    copy->key = (uint16_t *)(void *)bytes;
    memcpy(bytes, entry->key, key_size);
    copy->name = name_size ? (uint16_t *)(void *)(bytes + key_size) : NULL;
    if (name_size) memcpy(bytes + key_size, entry->name, name_size);
    copy->data = bytes + key_size + name_size;
    if (entry->size) memcpy(copy->data, entry->data, entry->size);
    copy->size = entry->size;
    copy->type = entry->type;
    return 0;
}

static cxe_manifest_registry *manifest_read_registry(guest_machine *guest)
{
    cxe_manifest_registry *registry = (cxe_manifest_registry *)calloc(1u, sizeof(*registry));
    if (!registry) return NULL;
    if (guest_windows_registry_visit(guest, manifest_collect_registry, registry) != XXEMUL_STATUS_OK || registry->failed) {
        manifest_registry_free(registry);
        return NULL;
    }
    if (registry->count) qsort(registry->items, registry->count, sizeof(*registry->items), manifest_compare_registry);
    return registry;
}

int cxe_windows_manifest_prepare(cxe_windows_manifest *manifest, guest_machine *guest, char *error, size_t error_size)
{
    if (!manifest || !manifest->enabled || manifest->prepared) return 1;
    xxemul_windows_scratch_config config;
    memset(&config, 0, sizeof(config));
    xxemul_status status = guest_windows_scratch_enable(guest, &config);
    if (status == XXEMUL_STATUS_OK) status = guest_windows_scratch_validate_host_path(guest, manifest->report_path);
    if (status == XXEMUL_STATUS_OK) status = guest_windows_scratch_validate_host_path(guest, manifest->output_path);
    if (status == XXEMUL_STATUS_OK) status = guest_windows_scratch_require_fresh(guest, manifest->guest_directory);
    if (status != XXEMUL_STATUS_OK) {
        manifest_error(error, error_size, "Cannot prepare safe extraction reporting: %s", xxemul_status_string(status));
        return 0;
    }
    manifest->registry = manifest_read_registry(guest);
    if (!manifest->registry) {
        manifest_error(error, error_size, "Cannot record the registry before the extraction");
        return 0;
    }
    manifest->prepared = 1;
    return 1;
}

static void manifest_entries_free(manifest_entries *entries)
{
    for (size_t i = 0; i < entries->count; ++i) {
        free(entries->items[i].path);
        free(entries->items[i].related_path);
    }
    free(entries->items);
    memset(entries, 0, sizeof(*entries));
}

static int manifest_collect_entry(void *user, const xxemul_windows_scratch_entry *entry)
{
    manifest_entries *entries = (manifest_entries *)user;
    if (entries->failed) return 1;
    if (entries->count == entries->capacity) {
        size_t capacity = entries->capacity ? entries->capacity * 2u : MANIFEST_ENTRIES_INITIAL;
        manifest_entry *items = (manifest_entry *)realloc(entries->items, capacity * sizeof(*items));
        if (!items) { entries->failed = 1; return 1; }
        entries->items = items;
        entries->capacity = capacity;
    }
    manifest_entry *copy = &entries->items[entries->count];
    memset(copy, 0, sizeof(*copy));
    copy->view = *entry;
    copy->path = manifest_strdup(entry->path);
    copy->related_path = entry->related_path ? manifest_strdup(entry->related_path) : NULL;
    if (!copy->path || (entry->related_path && !copy->related_path)) {
        free(copy->path); free(copy->related_path); memset(copy, 0, sizeof(*copy));
        entries->failed = 1;
        return 1;
    }
    copy->view.path = copy->path;
    copy->view.related_path = copy->related_path;
    ++entries->count;
    return 0;
}

static void manifest_files_free(manifest_files *files)
{
    for (size_t i = 0; i < files->count; ++i) free(files->items[i].path);
    free(files->items);
    memset(files, 0, sizeof(*files));
}

static int manifest_collect_file(void *user, const xxemul_windows_scratch_file *file)
{
    manifest_files *files = (manifest_files *)user;
    if (files->count == files->capacity) {
        size_t capacity = files->capacity ? files->capacity * 2u : MANIFEST_ENTRIES_INITIAL;
        manifest_file *items = (manifest_file *)realloc(files->items, capacity * sizeof(*items));
        if (!items) { files->failed = 1; return 1; }
        files->items = items;
        files->capacity = capacity;
    }
    manifest_file *copy = &files->items[files->count];
    copy->path = manifest_strdup(file->path);
    if (!copy->path) { files->failed = 1; return 1; }
    copy->size = file->size;
    memcpy(copy->sha256, file->sha256, sizeof(copy->sha256));
    ++files->count;
    return 0;
}

static int manifest_compare_files(const void *left, const void *right)
{
    return strcmp(((const manifest_file *)left)->path, ((const manifest_file *)right)->path);
}

/* The part of a listed path below the guest directory. Count components:
 * the two may spell the directory in different case. */
static const char *manifest_below(const cxe_windows_manifest *manifest, const char *path)
{
    for (const char *p = manifest->guest_directory; *p && path; ++p) if (*p == '/') {
        path = strchr(path, '/');
        if (path) ++path;
    }
    path = path ? strchr(path, '/') : NULL;
    return path ? path + 1u : NULL;
}

static const manifest_file *manifest_find_file(const cxe_windows_manifest *manifest, const manifest_files *files, const char *relative)
{
    for (size_t i = 0; i < files->count; ++i) {
        const char *below = manifest_below(manifest, files->items[i].path);
        if (below && manifest_ascii_equal(below, relative)) return &files->items[i];
    }
    return NULL;
}

/* Follow the renames back, of the file or of a directory above it. Returns
 * 1 and the first path of a moved file, 0 if it did not move, -1 on failure. */
static int manifest_moved_from(const manifest_entries *entries, const char *path, char *from, size_t capacity)
{
    int moved = 0;
    if (strlen(path) >= capacity) return -1;
    memcpy(from, path, strlen(path) + 1u);
    for (size_t i = entries->count; i; --i) {
        const xxemul_windows_scratch_entry *entry = &entries->items[i - 1u].view;
        size_t length = strlen(entry->path);
        if (!manifest_path_inside(from, entry->path)) continue;
        /* Nothing was here before the file or its directory was made. */
        if (entry->operation == XXEMUL_WINDOWS_SCRATCH_MKDIR || (entry->operation == XXEMUL_WINDOWS_SCRATCH_CREATE && !from[length])) break;
        if (entry->operation != XXEMUL_WINDOWS_SCRATCH_RENAME || !entry->related_path) continue;
        char tail[CXE_MANIFEST_PATH_SIZE];
        int written = snprintf(tail, sizeof(tail), "%s", from + length);
        if (written < 0 || (size_t)written >= sizeof(tail)) return -1;
        written = snprintf(from, capacity, "%s%s", entry->related_path, tail);
        if (written < 0 || (size_t)written >= capacity) return -1;
        moved = 1;
    }
    return moved && strcmp(from, path) != 0;
}

static const char *manifest_relative(const cxe_windows_manifest *manifest, const char *path)
{
    size_t length = strlen(manifest->guest_directory);
    if (!manifest_prefix_equal(path, manifest->guest_directory, length)) return NULL;
    if (!path[length]) return "";
    return path[length] == '/' ? path + length + 1u : NULL;
}

static const char *manifest_operation(xxemul_windows_scratch_operation operation)
{
    static const char *const names[] = {"unknown", "create", "write", "delete", "rename", "metadata", "mkdir", "rmdir"};
    return (unsigned)operation < sizeof(names) / sizeof(names[0]) ? names[(unsigned)operation] : "unknown";
}

static const char *manifest_change_kind(const xxemul_windows_scratch_entry *entry)
{
    if (!entry->original_exists && entry->new_exists) return "created";
    if (entry->original_exists && !entry->new_exists) return "deleted";
    return "changed";
}

static void manifest_buffer_free(manifest_buffer *buffer)
{
    free(buffer->bytes);
    memset(buffer, 0, sizeof(*buffer));
}

static void manifest_append(manifest_buffer *buffer, const char *format, ...)
{
    if (buffer->failed) return;
    va_list arguments, copy;
    va_start(arguments, format);
    va_copy(copy, arguments);
    int needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0 || buffer->length + (size_t)needed + 1u < buffer->length) buffer->failed = 1;
    if (!buffer->failed && buffer->length + (size_t)needed + 1u > buffer->capacity) {
        size_t capacity = buffer->capacity ? buffer->capacity : 4096u;
        while (capacity < buffer->length + (size_t)needed + 1u) {
            if (capacity > SIZE_MAX / 2u) { buffer->failed = 1; break; }
            capacity *= 2u;
        }
        if (!buffer->failed) {
            char *bytes = (char *)realloc(buffer->bytes, capacity);
            if (!bytes) buffer->failed = 1;
            else { buffer->bytes = bytes; buffer->capacity = capacity; }
        }
    }
    if (!buffer->failed) {
        vsnprintf(buffer->bytes + buffer->length, buffer->capacity - buffer->length, format, arguments);
        buffer->length += (size_t)needed;
    }
    va_end(arguments);
}

static void manifest_json_string(manifest_buffer *buffer, const char *text)
{
    manifest_append(buffer, "\"");
    for (const unsigned char *p = (const unsigned char *)(text ? text : ""); *p; ++p) {
        switch (*p) {
        case '\"': manifest_append(buffer, "\\\""); break;
        case '\\': manifest_append(buffer, "\\\\"); break;
        case '\b': manifest_append(buffer, "\\b"); break;
        case '\f': manifest_append(buffer, "\\f"); break;
        case '\n': manifest_append(buffer, "\\n"); break;
        case '\r': manifest_append(buffer, "\\r"); break;
        case '\t': manifest_append(buffer, "\\t"); break;
        default:
            if (*p < 32u) manifest_append(buffer, "\\u%04x", (unsigned)*p);
            else manifest_append(buffer, "%c", *p);
            break;
        }
    }
    manifest_append(buffer, "\"");
}

static void manifest_json_digest(manifest_buffer *buffer, const uint8_t digest[32])
{
    static const char digits[] = "0123456789abcdef";
    char text[65];
    for (size_t i = 0; i < 32u; ++i) {
        text[i * 2u] = digits[digest[i] >> 4u];
        text[i * 2u + 1u] = digits[digest[i] & 15u];
    }
    text[64] = 0;
    manifest_json_string(buffer, text);
}

static void manifest_json_entry(manifest_buffer *buffer, const cxe_windows_manifest *manifest,
                                const xxemul_windows_scratch_entry *entry)
{
    const char *relative = manifest_relative(manifest, entry->path);
    manifest_append(buffer, "{\"guestPath\":"); manifest_json_string(buffer, entry->path);
    manifest_append(buffer, ",\"relativePath\":"); if (relative) manifest_json_string(buffer, relative); else manifest_append(buffer, "null");
    manifest_append(buffer, ",\"relatedPath\":"); if (entry->related_path) manifest_json_string(buffer, entry->related_path); else manifest_append(buffer, "null");
    manifest_append(buffer, ",\"operation\":"); manifest_json_string(buffer, manifest_operation(entry->operation));
    manifest_append(buffer, ",\"change\":"); manifest_json_string(buffer, manifest_change_kind(entry));
    manifest_append(buffer, ",\"original\":{\"exists\":%s,\"size\":%llu,\"sha256\":", entry->original_exists ? "true" : "false",
                    (unsigned long long)entry->original_size);
    manifest_json_digest(buffer, entry->original_sha256);
    manifest_append(buffer, ",\"metadata\":%u},\"new\":{\"exists\":%s,\"size\":%llu,\"sha256\":",
                    (unsigned)entry->original_metadata, entry->new_exists ? "true" : "false", (unsigned long long)entry->new_size);
    manifest_json_digest(buffer, entry->new_sha256);
    manifest_append(buffer, ",\"metadata\":%u}}", (unsigned)entry->new_metadata);
}

/* Names may hold any 16-bit unit, so write all but plain ASCII as escapes. */
static void manifest_json_wide(manifest_buffer *buffer, const uint16_t *text)
{
    manifest_append(buffer, "\"");
    for (; *text; ++text) {
        if (*text == '"' || *text == '\\') manifest_append(buffer, "\\%c", (int)*text);
        else if (*text < 32u || *text > 126u) manifest_append(buffer, "\\u%04x", (unsigned)*text);
        else manifest_append(buffer, "%c", (int)*text);
    }
    manifest_append(buffer, "\"");
}

static void manifest_json_registry_value(manifest_buffer *buffer, const manifest_registry_entry *entry)
{
    if (!entry || !entry->name) {
        manifest_append(buffer, "null");
        return;
    }
    manifest_append(buffer, "{\"type\":%u,\"data\":\"", (unsigned)entry->type);
    for (size_t i = 0; i < entry->size; ++i) manifest_append(buffer, "%02x", (unsigned)entry->data[i]);
    manifest_append(buffer, "\"}");
}

/* Both lists are sorted. Keys have a null name and no value. */
static void manifest_json_registry(manifest_buffer *buffer, const cxe_manifest_registry *before, const cxe_manifest_registry *after)
{
    size_t old = 0u, now = 0u;
    int first = 1;
    while (old < before->count || now < after->count) {
        const manifest_registry_entry *a = old < before->count ? &before->items[old] : NULL;
        const manifest_registry_entry *b = now < after->count ? &after->items[now] : NULL;
        int order = !a ? 1 : !b ? -1 : manifest_compare_registry(a, b);
        if (order <= 0) ++old; else a = NULL;
        if (order >= 0) ++now; else b = NULL;
        if (a && b && a->type == b->type && a->size == b->size && !memcmp(a->data, b->data, a->size)) continue;
        const manifest_registry_entry *entry = b ? b : a;
        manifest_append(buffer, "%s\n    {\"key\":", first ? "" : ",");
        manifest_json_wide(buffer, entry->key);
        manifest_append(buffer, ",\"name\":");
        if (entry->name) manifest_json_wide(buffer, entry->name); else manifest_append(buffer, "null");
        manifest_append(buffer, ",\"change\":\"%s\",\"original\":", !a ? "created" : !b ? "deleted" : "changed");
        manifest_json_registry_value(buffer, a);
        manifest_append(buffer, ",\"new\":");
        manifest_json_registry_value(buffer, b);
        manifest_append(buffer, "}");
        first = 0;
    }
    if (!first) manifest_append(buffer, "\n  ");
}

static int manifest_write_new(const char *path, const char *bytes, size_t size)
{
#ifdef _WIN32
    wchar_t wide[CXE_MANIFEST_PATH_SIZE];
    if (!manifest_wide(path, wide, CXE_MANIFEST_PATH_SIZE)) return 0;
    HANDLE file = CreateFileW(wide, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    size_t offset = 0u;
    int ok = 1;
    while (offset < size) {
        DWORD written = 0u, chunk = size - offset > 0x40000000u ? 0x40000000u : (DWORD)(size - offset);
        if (!WriteFile(file, bytes + offset, chunk, &written, NULL) || !written) { ok = 0; break; }
        offset += written;
    }
    if (!CloseHandle(file)) ok = 0;
    if (!ok) DeleteFileW(wide);
    return ok;
#else
    int file = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (file < 0) return 0;
    size_t offset = 0u;
    int ok = 1;
    while (offset < size) {
        ssize_t written = write(file, bytes + offset, size - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) { ok = 0; break; }
        offset += (size_t)written;
    }
    if (close(file)) ok = 0;
    if (!ok) unlink(path);
    return ok;
#endif
}

int cxe_windows_manifest_finish(cxe_windows_manifest *manifest, guest_machine *guest, int exit_code,
                                char *error, size_t error_size)
{
    if (!manifest || !manifest->enabled) return 1;
    if (!manifest->prepared || !manifest->selected || exit_code != 0) {
        manifest_error(error, error_size, "Extraction manifest requires selection metadata and guest exit code 0");
        return 0;
    }
    /* Recheck both paths at completion: another process may have created them
     * while the guest was running. No journal content is published on failure. */
    if (manifest_host_exists(manifest->report_path) || manifest_host_exists(manifest->output_path)) {
        manifest_error(error, error_size, "Extraction report or output path appeared during the guest run");
        return 0;
    }
    if (guest_windows_scratch_validate_host_path(guest, manifest->report_path) != XXEMUL_STATUS_OK ||
        guest_windows_scratch_validate_host_path(guest, manifest->output_path) != XXEMUL_STATUS_OK) {
        manifest_error(error, error_size, "Extraction report/output paths are no longer safe");
        return 0;
    }

    /* The journal tells what the guest did. What it left behind comes from
     * the directory itself: a renamed or moved directory brings files that no
     * journal entry names. */
    manifest_entries entries;
    manifest_files files;
    memset(&entries, 0, sizeof(entries));
    memset(&files, 0, sizeof(files));
    xxemul_status status = guest_windows_scratch_visit(guest, manifest_collect_entry, &entries);
    if (status == XXEMUL_STATUS_OK && !entries.failed)
        status = guest_windows_scratch_list(guest, manifest->guest_directory, manifest_collect_file, &files);
    cxe_manifest_registry *registry = status == XXEMUL_STATUS_OK ? manifest_read_registry(guest) : NULL;
    if (status != XXEMUL_STATUS_OK || entries.failed || files.failed || !registry) {
        manifest_error(error, error_size, "Cannot collect the extraction result");
        manifest_entries_free(&entries);
        manifest_files_free(&files);
        manifest_registry_free(registry);
        return 0;
    }
    if (files.count) qsort(files.items, files.count, sizeof(*files.items), manifest_compare_files);

    for (size_t i = 0; i < manifest->required.count; ++i) {
        if (manifest_find_file(manifest, &files, manifest->required.items[i])) continue;
        manifest_error(error, error_size, "Required payload '%s' is missing %s", manifest->required.items[i],
                       manifest->checkpoint ? "at the extraction checkpoint" : "despite guest exit code 0");
        manifest_entries_free(&entries);
        manifest_files_free(&files);
        manifest_registry_free(registry);
        return 0;
    }

    manifest_buffer json;
    memset(&json, 0, sizeof(json));
    manifest_append(&json, "{\n  \"schema\": \"xxemul.extraction-manifest\",\n  \"schemaVersion\": 2,\n");
    manifest_append(&json, "  \"producer\": {\"name\": \"CXWindowsEmulator\", \"api\": \"%s.extractionManifest\"},\n",
                    manifest->debugger ? "DEBUGGER" : "WINDOWS");
    manifest_append(&json, "  \"script\": {\"name\": "); manifest_json_string(&json, manifest->script_name);
    manifest_append(&json, ", \"version\": "); manifest_json_string(&json, manifest->script_version); manifest_append(&json, "},\n");
    if (manifest->checkpoint)
        manifest_append(&json, "  \"completion\": \"checkpoint\",\n  \"guestExitCode\": null,\n");
    else
        manifest_append(&json, "  \"guestExitCode\": %d,\n", exit_code);
    manifest_append(&json, "  \"guestDestination\": ");
    manifest_json_string(&json, manifest->guest_directory);
    manifest_append(&json, ",\n  \"verification\": {\"freshGuestDestination\": true, \"requiredPayloadsComplete\": true, \"guestExitAloneVerifiesPayload\": false},\n");
    manifest_append(&json, "  \"selectedComponents\": [");
    for (size_t i = 0; i < manifest->components.count; ++i) {
        if (i) manifest_append(&json, ", ");
        manifest_json_string(&json, manifest->components.items[i]);
    }
    manifest_append(&json, "],\n  \"requiredPayloads\": [");
    for (size_t i = 0; i < manifest->required.count; ++i) {
        const manifest_file *file = manifest_find_file(manifest, &files, manifest->required.items[i]);
        if (i) manifest_append(&json, ", ");
        manifest_append(&json, "{\"path\":"); manifest_json_string(&json, manifest->required.items[i]);
        manifest_append(&json, ",\"present\":true,\"size\":%llu,\"sha256\":", (unsigned long long)file->size);
        manifest_json_digest(&json, file->sha256); manifest_append(&json, "}");
    }
    manifest_append(&json, "],\n  \"files\": [");
    for (size_t i = 0; i < files.count; ++i) {
        const manifest_file *file = &files.items[i];
        const char *relative = manifest_below(manifest, file->path);
        char from[CXE_MANIFEST_PATH_SIZE];
        int moved = manifest_moved_from(&entries, file->path, from, sizeof(from));
        if (!relative || moved < 0) { json.failed = 1; break; }
        manifest_append(&json, "%s\n    {\"path\":", i ? "," : ""); manifest_json_string(&json, relative);
        manifest_append(&json, ",\"guestPath\":"); manifest_json_string(&json, file->path);
        manifest_append(&json, ",\"movedFrom\":"); if (moved) manifest_json_string(&json, from); else manifest_append(&json, "null");
        manifest_append(&json, ",\"size\":%llu,\"sha256\":", (unsigned long long)file->size);
        manifest_json_digest(&json, file->sha256); manifest_append(&json, "}");
    }
    if (files.count) manifest_append(&json, "\n  ");
    manifest_append(&json, "],\n  \"changes\": [");
    for (size_t i = 0; i < entries.count; ++i) {
        if (i) manifest_append(&json, ",");
        manifest_append(&json, "\n    "); manifest_json_entry(&json, manifest, &entries.items[i].view);
    }
    if (entries.count) manifest_append(&json, "\n  ");
    manifest_append(&json, "],\n  \"registryChanges\": [");
    manifest_json_registry(&json, manifest->registry, registry);
    manifest_append(&json, "]\n}\n");
    manifest_entries_free(&entries);
    manifest_files_free(&files);
    manifest_registry_free(registry);
    if (json.failed) {
        manifest_error(error, error_size, "Cannot serialize extraction manifest");
        manifest_buffer_free(&json);
        return 0;
    }

    status = guest_windows_scratch_commit(guest, manifest->output_path);
    if (status != XXEMUL_STATUS_OK) {
        manifest_error(error, error_size, "Cannot publish extraction output: %s", xxemul_status_string(status));
        manifest_buffer_free(&json);
        return 0;
    }
    if (!manifest_write_new(manifest->report_path, json.bytes, json.length)) {
        manifest_error(error, error_size, "Cannot create extraction report '%s' without overwriting an existing path", manifest->report_path);
        manifest_buffer_free(&json);
        return 0;
    }
    manifest_buffer_free(&json);
    return 1;
}
