/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"
#include "platforms/xxemul_host_path.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIN16_LIBRARY_IMAGE_LIMIT = 16 * 1024 * 1024, WIN16_LIBRARY_INIT_LIMIT = 8 };

enum win16_library_operation { WIN16_LIBRARY_IMPORT, WIN16_LIBRARY_LOAD, WIN16_LIBRARY_FREE };

struct win16_library_init {
    struct win16_library_init *previous;
    win16_library *library;
    xxemul_x86_state caller;
    uint32_t target;
    enum win16_library_operation operation;
};

static int names_equal(const char *left, const char *right)
{
    while (*left && toupper((unsigned char)*left) == toupper((unsigned char)*right)) { ++left; ++right; }
    return *left == *right;
}

static int app_module_name(const char *name)
{
    static const char *const builtins[] = {"KERNEL", "USER", "GDI", "KEYBOARD", "LZEXPAND", "SHELL", "WIN87EM", "DDEML", "VER"};
    if (!*name) return 0;
    for (const char *p = name; *p; ++p) {
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
              *p == '_' || *p == '-')) return 0;
    }
    for (size_t i = 0u; i < sizeof(builtins) / sizeof(*builtins); ++i)
        if (names_equal(name, builtins[i])) return 0;
    return 1;
}

static win16_library *loaded_library(xxemul_win16 *process, const char *module)
{
    char filename[sizeof(process->libraries->name) + sizeof(".DLL")];
    int length = snprintf(filename, sizeof(filename), "%s.DLL", module);
    if (length < 0 || (size_t)length >= sizeof(filename)) return NULL;
    for (win16_library *library = process->libraries; library; library = library->next) {
        const char *base = strrchr(library->path, '\\');
        if (names_equal(library->name, module) || (base && names_equal(base + 1u, filename))) return library;
    }
    return NULL;
}

uint16_t win16_library_instance(const win16_library *library)
{
    return library->data_selector ? library->data_selector : win16_selector(library->first_slot);
}

static xxemul_status map_library(xxemul_win16 *process, const char *guest, const char *host, win16_library **result)
{
    xx_io_device *file = xxemul_host_file_open(host, "rb");
    if (!file) return XXEMUL_STATUS_INVALID_IMAGE;
    int64_t size = xx_io_size(file);
    if (size <= 0 || size > WIN16_LIBRARY_IMAGE_LIMIT) {
        xx_io_close(file);
        return XXEMUL_STATUS_INVALID_IMAGE;
    }
    uint8_t *bytes = malloc((size_t)size);
    if (!bytes) { xx_io_close(file); return XXEMUL_STATUS_OUT_OF_MEMORY; }
    ssize_t actual = xx_io_read(file, bytes, (size_t)size);
    xx_io_close(file);
    if (actual != size) { free(bytes); return XXEMUL_STATUS_INVALID_IMAGE; }

    win16_library *library = calloc(1u, sizeof(*library));
    if (!library) { free(bytes); return XXEMUL_STATUS_OUT_OF_MEMORY; }
    snprintf(library->path, sizeof(library->path), "%s", guest);
    xxemul_status status = win16_ne_map_library(process, bytes, (size_t)size, library);
    free(bytes);
    if (status != XXEMUL_STATUS_OK) {
        free(library);
        return status;
    }
    library->state = library->init_selector ? WIN16_LIBRARY_UNINITIALIZED : WIN16_LIBRARY_INITIALIZED;
    library->next = process->libraries;
    process->libraries = library;
    *result = library;
    return XXEMUL_STATUS_OK;
}

static int build_app_path(const xxemul_win16 *process, const char *file, char *path, size_t capacity)
{
    const char *image = *process->image_long_path ? process->image_long_path : process->image_path;
    const char *separator = strrchr(image, '\\');
    if (!process->started || !separator) return 0;
    int parent_length = (int)(separator - image) + 1;
    int length = snprintf(path, capacity, "%.*s%s", parent_length, image, file);
    return length > 0 && (size_t)length < capacity;
}

static int find_system_library(const xxemul_win16 *process, const char *name,
                               char *guest, size_t guest_size, char *host, size_t host_size)
{
    static const char *const paths[] = {"C:\\WINDOWS\\SYSTEM\\", "C:\\WINDOWS\\", "C:\\"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(*paths); ++i) {
        int length = snprintf(guest, guest_size, "%s%s", paths[i], name);
        if (length > 0 && (size_t)length < guest_size && !win16_resolve_path(process, guest, host, host_size, 0))
            return 1;
    }
    return 0;
}

static xxemul_status read_library(xxemul_win16 *process, const char *module, win16_library **result, int *found)
{
    char file[sizeof(process->libraries->name) + sizeof(".DLL")];
    if (snprintf(file, sizeof(file), "%s.DLL", module) >= (int)sizeof(file)) return XXEMUL_STATUS_OK;
    char guest[WIN16_PATH_SIZE], host[sizeof(process->workdir)];
    if ((!build_app_path(process, file, guest, sizeof(guest)) ||
         win16_resolve_path(process, guest, host, sizeof(host), 0)) &&
        !find_system_library(process, file, guest, sizeof(guest), host, sizeof(host))) return XXEMUL_STATUS_OK;
    *found = 1;
    return map_library(process, guest, host, result);
}

uint32_t win16_library_export(const win16_library *library, const char *name, uint16_t ordinal)
{
    if (ordinal) return library->exports ? library->exports[ordinal] : 0u;
    for (const win16_library_export_name *entry = library->export_names; entry; entry = entry->next)
        if (names_equal(entry->name, name)) return entry->ordinal && library->exports ? library->exports[entry->ordinal] : 0u;
    return 0u;
}

static void discard_library(xxemul_win16 *process, win16_library *library)
{
    win16_library **link = &process->libraries;
    while (*link != library) link = &(*link)->next;
    *link = library->next;
    win16_unload_module_cursors(process, win16_library_instance(library));
    win16_unload_module_resources(process, win16_library_instance(library));
    win16_release_accelerators(process, win16_library_instance(library));
    win16_destroy_local_blocks(&library->local_blocks);
    win16_ne_unmap_library(process, library);
    free(library);
}

static xxemul_status jump_to_export(xxemul_win16 *process, uint32_t target)
{
    if (!win16_guest_pointer(process, target, 1u, 0) ||
        !win16_load_register(process, XXEMUL_X86_CS, (uint16_t)(target >> 16u))) return XXEMUL_STATUS_ADDRESS_FAULT;
    /* The original far CALL frame and arguments belong to the DLL export. */
    process->cpu->x86.ip = (uint16_t)target;
    return XXEMUL_STATUS_OK;
}

static int restore_caller(xxemul_win16 *process, const xxemul_x86_state *state)
{
    for (unsigned reg = 0; reg < XXEMUL_X86_SEGMENT_COUNT; ++reg)
        if (!win16_load_register(process, reg, state->segment[reg])) return 0;
    process->cpu->x86 = *state;
    return 1;
}

static xxemul_status start_library(xxemul_win16 *process, win16_library *library, uint32_t target,
                                   enum win16_library_operation operation)
{
    unsigned depth = 0u;
    for (struct win16_library_init *entry = process->library_initialization; entry; entry = entry->previous) ++depth;
    if (depth >= WIN16_LIBRARY_INIT_LIMIT) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;

    xxemul_x86_state *state = &process->cpu->x86;
    int unloading = operation == WIN16_LIBRARY_FREE;
    unsigned frame_size = unloading ? 6u : 4u;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    if (sp < frame_size) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t stack = (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | (uint16_t)(sp - frame_size);
    uint8_t *frame = win16_guest_pointer(process, stack, frame_size, 1);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;

    struct win16_library_init *entry = malloc(sizeof(*entry));
    if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
    entry->previous = process->library_initialization;
    entry->library = library;
    entry->caller = *state;
    entry->target = target;
    entry->operation = operation;

    uint16_t selector = unloading ? (uint16_t)(target >> 16u) : library->init_selector;
    if (!win16_load_register(process, XXEMUL_X86_CS, selector) ||
        !win16_load_register(process, XXEMUL_X86_DS, library->data_selector) ||
        !win16_load_register(process, XXEMUL_X86_ES, 0u)) {
        (void)restore_caller(process, &entry->caller);
        free(entry);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }

    win16_put16(frame, WIN16_LIBRARY_INIT_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (uint16_t)(sp - frame_size);
    if (unloading) {
        win16_put16(frame + 4u, 0u); /* WEP_FREE_DLL */
    } else {
        /* LibEntry receives DI=hInstance, DS=DGROUP, CX=heap size, and a null ES:SI. */
        state->gpr[XXEMUL_X86_RDI] = win16_library_instance(library);
        state->gpr[XXEMUL_X86_RCX] = library->heap_size;
        state->gpr[XXEMUL_X86_RSI] = 0u;
        state->gpr[XXEMUL_X86_RBX] = 0u;
    }
    state->flags &= ~UINT64_C(0x0400); /* DF */
    state->ip = unloading ? (uint16_t)target : library->init_ip;
    library->state = unloading ? WIN16_LIBRARY_UNLOADING : WIN16_LIBRARY_INITIALIZING;
    process->library_initialization = entry;
    return XXEMUL_STATUS_OK;
}

static win16_library *find_library_path(const xxemul_win16 *process, const char *path)
{
    for (win16_library *library = process->libraries; library; library = library->next)
        if (names_equal(library->path, path)) return library;
    return NULL;
}

static uint16_t resolve_library(const xxemul_win16 *process, const char *requested,
                                char *guest, size_t guest_size, char *host, size_t host_size)
{
    uint16_t error = win16_absolute_path(process, requested, guest, guest_size);
    if (!error) error = win16_resolve_path(process, guest, host, host_size, 0);
    if (!error || strpbrk(requested, "\\/:")) return error;
    if (build_app_path(process, requested, guest, guest_size) &&
        !win16_resolve_path(process, guest, host, host_size, 0)) return 0u;

    if (find_system_library(process, requested, guest, guest_size, host, host_size)) return 0u;
    return error;
}

xxemul_status win16_library_load(xxemul_win16 *process, const char *name, uint32_t *result, int *pending)
{
    *pending = 0;
    *result = 2u; /* File not found. */
    if (!name || !*name) return XXEMUL_STATUS_OK;
    const char *base = name;
    for (const char *p = name; *p; ++p) if (*p == '\\' || *p == '/' || *p == ':') base = p + 1u;
    char requested[WIN16_PATH_SIZE], guest[WIN16_PATH_SIZE], host[sizeof(process->workdir)];
    int length = snprintf(requested, sizeof(requested), "%s%s", name, strchr(base, '.') ? "" : ".DLL");
    if (!*base || length < 0 || (size_t)length >= sizeof(requested)) { *result = 3u; return XXEMUL_STATUS_OK; }

    win16_library *library = base == name ? loaded_library(process, name) : NULL;
    if (!library && !win16_absolute_path(process, requested, guest, sizeof(guest)))
        library = find_library_path(process, guest);
    if (!library) {
        *result = resolve_library(process, requested, guest, sizeof(guest), host, sizeof(host));
        if (*result) return XXEMUL_STATUS_OK;
        library = find_library_path(process, guest);
        if (!library) {
            xxemul_status status = map_library(process, guest, host, &library);
            if (status != XXEMUL_STATUS_OK) {
                *result = status == XXEMUL_STATUS_OUT_OF_MEMORY ? 8u : 11u;
                return XXEMUL_STATUS_OK;
            }
        }
    }
    if (library->state == WIN16_LIBRARY_INITIALIZED) {
        if (library->load_count != UINT16_MAX) ++library->load_count;
        *result = win16_library_instance(library);
        return XXEMUL_STATUS_OK;
    }
    *result = 11u; /* Invalid library or failed initialization. */
    if (library->state != WIN16_LIBRARY_UNINITIALIZED) return XXEMUL_STATUS_OK;
    xxemul_status status = start_library(process, library, 0u, WIN16_LIBRARY_LOAD);
    if (status == XXEMUL_STATUS_OK) *pending = 1;
    else {
        if (!library->imported) discard_library(process, library);
        if (status == XXEMUL_STATUS_OUT_OF_MEMORY) *result = 8u;
        if (status != XXEMUL_STATUS_ADDRESS_FAULT) status = XXEMUL_STATUS_OK;
    }
    return status;
}

xxemul_status win16_library_free(xxemul_win16 *process, uint16_t handle, uint16_t return_selector, int *pending)
{
    *pending = 0;
    for (win16_library *library = process->libraries; library; library = library->next) {
        if (win16_library_instance(library) != handle || library->state != WIN16_LIBRARY_INITIALIZED ||
            !library->load_count) continue;
        if (--library->load_count || library->imported) return XXEMUL_STATUS_OK;
        if ((return_selector >> 3u) - library->first_slot < library->segment_count) return XXEMUL_STATUS_OK;
        uint32_t wep = win16_library_export(library, "WEP", 0u);
        if (!wep) {
            discard_library(process, library);
            return XXEMUL_STATUS_OK;
        }
        xxemul_status status = start_library(process, library, wep, WIN16_LIBRARY_FREE);
        if (status == XXEMUL_STATUS_OK) *pending = 1;
        else ++library->load_count;
        return status;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_library_call(xxemul_win16 *process, const char *module, const char *name,
                                uint16_t ordinal, int *handled)
{
    *handled = 0;
    if (!app_module_name(module)) return XXEMUL_STATUS_OK;
    win16_library *library = loaded_library(process, module);
    char stable_export[256];
    if (!library) {
        /* Resolving DLL fixups may grow the original import array. */
        char module_name[sizeof(library->name)];
        snprintf(module_name, sizeof(module_name), "%s", module);
        snprintf(stable_export, sizeof(stable_export), "%s", name);
        name = stable_export;
        xxemul_status status = read_library(process, module_name, &library, handled);
        if (status != XXEMUL_STATUS_OK) {
            snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s could not be mapped: %s",
                     module_name, xxemul_status_string(status));
            return status;
        }
        if (!library) return XXEMUL_STATUS_OK;
    }
    *handled = 1;
    if (library->state == WIN16_LIBRARY_FAILED || library->state == WIN16_LIBRARY_INITIALIZING ||
        library->state == WIN16_LIBRARY_UNLOADING) {
        snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s %s",
                 library->name, library->state == WIN16_LIBRARY_FAILED ? "initialization failed" : "has a circular initialization call");
        return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    }
    const uint32_t target = win16_library_export(library, name, ordinal);
    if (!target) {
        if (ordinal) snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s does not export ordinal %u",
                              library->name, (unsigned)ordinal);
        else snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s does not export %.255s", library->name, name);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    library->imported = 1u;
    return library->state == WIN16_LIBRARY_UNINITIALIZED ?
           start_library(process, library, target, WIN16_LIBRARY_IMPORT) : jump_to_export(process, target);
}

xxemul_status win16_library_finish_initialization(xxemul_win16 *process)
{
    struct win16_library_init *entry = process->library_initialization;
    xxemul_x86_state *state = &process->cpu->x86;
    if (!entry) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_library *library = entry->library;
    int success = (uint16_t)state->gpr[XXEMUL_X86_RAX] != 0u;
    enum win16_library_operation operation = entry->operation;
    uint16_t caller_sp = (uint16_t)entry->caller.gpr[XXEMUL_X86_RSP];
    uint16_t current_sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    int stack_valid = state->segment[XXEMUL_X86_SS] == entry->caller.segment[XXEMUL_X86_SS] &&
                      (current_sp == caller_sp || (operation == WIN16_LIBRARY_FREE && current_sp == caller_sp - 2u));
    uint32_t target = entry->target;
    process->library_initialization = entry->previous;
    int restored = restore_caller(process, &entry->caller);
    free(entry);
    library->state = success && stack_valid && restored ? WIN16_LIBRARY_INITIALIZED : WIN16_LIBRARY_FAILED;
    if (!stack_valid || !restored) {
        snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s %s returned with an invalid stack or selector",
                 library->name, operation == WIN16_LIBRARY_FREE ? "WEP" : "initialization");
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (operation == WIN16_LIBRARY_FREE) {
        discard_library(process, library);
        return win16_library_api_return(process, 2u, 0u);
    }
    if (operation == WIN16_LIBRARY_LOAD) {
        uint16_t result = 11u;
        if (success) {
            ++library->load_count;
            result = win16_library_instance(library);
        } else if (!library->imported) discard_library(process, library);
        return win16_library_api_return(process, 4u, result);
    }
    if (!success) {
        snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s initialization rejected the load", library->name);
        return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    }
    return jump_to_export(process, target);
}

/* Functions stay behind lazy gates. A reference to an exported variable must hold its address before the
 * program runs, so map each DLL that exports one and patch those places. */
void win16_link_library_data(xxemul_win16 *process)
{
    for (size_t i = 0u; i < process->import_fixup_count; ++i) {
        const char *module = process->imports[process->import_fixups[i].import].module;
        size_t earlier = 0u;
        while (earlier < i && !names_equal(process->imports[process->import_fixups[earlier].import].module, module)) ++earlier;
        if (earlier < i || !app_module_name(module)) continue;
        char name[sizeof(((win16_import *)0)->module)];
        snprintf(name, sizeof(name), "%s", module);
        win16_library *library = NULL;
        int found = 0, used = 0;
        if (loaded_library(process, name) || read_library(process, name, &library, &found) != XXEMUL_STATUS_OK || !library) continue;
        for (size_t j = i; j < process->import_fixup_count; ++j) {
            const win16_import_fixup *fixup = &process->import_fixups[j];
            const win16_import *import = &process->imports[fixup->import];
            if (!names_equal(import->module, name)) continue;
            uint32_t target = win16_library_export(library, import->name, import->ordinal);
            if (!target || win16_guest_code(process, target)) continue;
            uint8_t *place = win16_slot_memory(process, fixup->slot) + fixup->offset;
            if (fixup->type != 2u) {
                win16_put16(place, (uint16_t)target);
                place += 2u;
            }
            if (fixup->type != 5u) win16_put16(place, (uint16_t)(target >> 16u));
            used = 1;
        }
        if (!used) discard_library(process, library);
        else library->imported = 1u;
    }
    free(process->import_fixups);
    process->import_fixups = NULL;
    process->import_fixup_count = process->import_fixup_capacity = 0u;
}

void win16_libraries_destroy(xxemul_win16 *process)
{
    while (process->library_initialization) {
        struct win16_library_init *entry = process->library_initialization;
        process->library_initialization = entry->previous;
        free(entry);
    }
    while (process->libraries) discard_library(process, process->libraries);
}
