/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"
#include "platforms/xxemul_host_path.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIN16_LIBRARY_IMAGE_LIMIT = 16 * 1024 * 1024, WIN16_LIBRARY_INIT_LIMIT = 8 };

struct win16_library_init {
    struct win16_library_init *previous;
    win16_library *library;
    xxemul_x86_state caller;
    uint32_t target;
};

static int names_equal(const char *left, const char *right)
{
    while (*left && toupper((unsigned char)*left) == toupper((unsigned char)*right)) { ++left; ++right; }
    return *left == *right;
}

static int app_module_name(const char *name)
{
    static const char *const builtins[] = {"KERNEL", "USER", "GDI", "KEYBOARD", "LZEXPAND", "SHELL", "WIN87EM"};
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

static xxemul_status read_library(xxemul_win16 *process, const char *module, win16_library **result, int *found)
{
    const char *image = *process->image_long_path ? process->image_long_path : process->image_path;
    const char *separator = strrchr(image, '\\');
    if (!process->started || !separator) return XXEMUL_STATUS_OK;

    char guest[WIN16_PATH_SIZE], host[sizeof(process->workdir)];
    int parent_length = (int)(separator - image) + 1;
    int length = snprintf(guest, sizeof(guest), "%.*s%s.DLL", parent_length, image, module);
    if (length < 0 || (size_t)length >= sizeof(guest) ||
        win16_resolve_path(process, guest, host, sizeof(host), 0)) return XXEMUL_STATUS_OK;
    *found = 1;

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
    memcpy(library->path, guest, (size_t)length + 1u);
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

static uint32_t find_export(const win16_library *library, const char *name, uint16_t ordinal)
{
    if (ordinal) return library->exports ? library->exports[ordinal] : 0u;
    for (const win16_library_export_name *entry = library->export_names; entry; entry = entry->next)
        if (names_equal(entry->name, name)) return entry->ordinal && library->exports ? library->exports[entry->ordinal] : 0u;
    return 0u;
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

static xxemul_status start_library(xxemul_win16 *process, win16_library *library, uint32_t target)
{
    unsigned depth = 0u;
    for (struct win16_library_init *entry = process->library_initialization; entry; entry = entry->previous) ++depth;
    if (depth >= WIN16_LIBRARY_INIT_LIMIT) return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;

    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t sp = (uint16_t)state->gpr[XXEMUL_X86_RSP];
    if (sp < 4u) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint32_t stack = (uint32_t)state->segment[XXEMUL_X86_SS] << 16u | (uint16_t)(sp - 4u);
    uint8_t *frame = win16_guest_pointer(process, stack, 4u, 1);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;

    struct win16_library_init *entry = malloc(sizeof(*entry));
    if (!entry) return XXEMUL_STATUS_OUT_OF_MEMORY;
    entry->previous = process->library_initialization;
    entry->library = library;
    entry->caller = *state;
    entry->target = target;

    if (!win16_load_register(process, XXEMUL_X86_CS, library->init_selector) ||
        !win16_load_register(process, XXEMUL_X86_DS, library->data_selector) ||
        !win16_load_register(process, XXEMUL_X86_ES, 0u)) {
        (void)restore_caller(process, &entry->caller);
        free(entry);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }

    /* The NE library startup entry receives DI=hInstance, DS=DGROUP,
       CX=heap size, and a null command line in ES:SI. */
    win16_put16(frame, WIN16_LIBRARY_INIT_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    state->gpr[XXEMUL_X86_RSP] = (state->gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (uint16_t)(sp - 4u);
    state->gpr[XXEMUL_X86_RDI] = library->data_selector ? library->data_selector : win16_selector(library->first_slot);
    state->gpr[XXEMUL_X86_RCX] = library->heap_size;
    state->gpr[XXEMUL_X86_RSI] = 0u;
    state->gpr[XXEMUL_X86_RBX] = 0u;
    state->flags &= ~UINT64_C(0x0400); /* DF */
    state->ip = library->init_ip;
    library->state = WIN16_LIBRARY_INITIALIZING;
    process->library_initialization = entry;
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
    if (library->state == WIN16_LIBRARY_FAILED || library->state == WIN16_LIBRARY_INITIALIZING) {
        snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s %s",
                 library->name, library->state == WIN16_LIBRARY_FAILED ? "initialization failed" : "has a circular initialization call");
        return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    }
    const uint32_t target = find_export(library, name, ordinal);
    if (!target) {
        if (ordinal) snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s does not export ordinal %u",
                              library->name, (unsigned)ordinal);
        else snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s does not export %.255s", library->name, name);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return library->state == WIN16_LIBRARY_UNINITIALIZED ? start_library(process, library, target) : jump_to_export(process, target);
}

xxemul_status win16_library_finish_initialization(xxemul_win16 *process)
{
    struct win16_library_init *entry = process->library_initialization;
    xxemul_x86_state *state = &process->cpu->x86;
    if (!entry) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_library *library = entry->library;
    int success = (uint16_t)state->gpr[XXEMUL_X86_RAX] != 0u;
    int stack_valid = state->segment[XXEMUL_X86_SS] == entry->caller.segment[XXEMUL_X86_SS] &&
                      (uint16_t)state->gpr[XXEMUL_X86_RSP] == (uint16_t)entry->caller.gpr[XXEMUL_X86_RSP];
    uint32_t target = entry->target;
    process->library_initialization = entry->previous;
    int restored = restore_caller(process, &entry->caller);
    free(entry);
    library->state = success && stack_valid && restored ? WIN16_LIBRARY_INITIALIZED : WIN16_LIBRARY_FAILED;
    if (!stack_valid || !restored) {
        snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s initialization returned with an invalid stack or selector", library->name);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!success) {
        snprintf(process->error, sizeof(process->error), "Win16 DLL %.31s initialization rejected the load", library->name);
        return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
    }
    return jump_to_export(process, target);
}

void win16_libraries_destroy(xxemul_win16 *process)
{
    while (process->library_initialization) {
        struct win16_library_init *entry = process->library_initialization;
        process->library_initialization = entry->previous;
        free(entry);
    }
    while (process->libraries) {
        win16_library *library = process->libraries;
        process->libraries = library->next;
        win16_ne_unmap_library(process, library);
        free(library);
    }
}
