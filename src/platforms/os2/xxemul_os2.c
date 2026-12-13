/* SPDX-License-Identifier: MIT */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul_os2.h"
#include "xxemul_os2_country.h"
#include "xxemul_os2_suballoc.h"
#include "xxemul_os2_profile.h"
#include "../../xxemul_internal.h"
#include "../xxemul_host_path.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define OS2_THUNK_OFFSET 0x100u
#define OS2_THUNK_STRIDE 4u
#define OS2_TLS_OFFSET 0x3f80u
#define OS2_TIB_OFFSET 0x4000u
#define OS2_TIB2_OFFSET 0x4040u
#define OS2_PIB_OFFSET 0x4080u
#define OS2_ENV_OFFSET 0x4100u
#define OS2_HEAP_OFFSET 0x10000u
#define OS2_PAGE_SIZE 4096u
#define OS2_IMPORT_LIMIT ((OS2_TLS_OFFSET - OS2_THUNK_OFFSET) / OS2_THUNK_STRIDE)
#define OS2_MODULE_HANDLE 1u
#define OS2_DOSCALLS_HANDLE 2u
#define OS2_NLS_HANDLE 3u
#define OS2_HANDLE_COUNT 64u
#define OS2_PATH_MAX 260u
#define OS2_MUTEX_COUNT 64u
#define OS2_MUTEX_HANDLE_BASE UINT32_C(0x4d000000)
#define OS2_EVENT_HANDLE_BASE UINT32_C(0x45000000)
#define OS2_PM_ANCHOR_HANDLE UINT32_C(0x504d0001)
#define OS2_PM_QUEUE_BASE UINT32_C(0x514d0000)
#define OS2_PM_CLASS_LIMIT 64u

enum {
    OS2_OK = 0, OS2_INVALID_FUNCTION = 1, OS2_INVALID_HANDLE = 6, OS2_TOO_MANY_OPEN_FILES = 4,
    OS2_ACCESS_DENIED = 5, OS2_NOT_ENOUGH_MEMORY = 8, OS2_INVALID_DATA = 13, OS2_INVALID_DRIVE = 15, OS2_NO_MORE_FILES = 18,
    OS2_WRITE_FAULT = 29, OS2_READ_FAULT = 30, OS2_NOT_SUPPORTED = 50, OS2_FILE_EXISTS = 80,
    OS2_INVALID_PARAMETER = 87, OS2_BUFFER_OVERFLOW = 111, OS2_INVALID_LEVEL = 124, OS2_MODULE_NOT_FOUND = 126, OS2_PROCEDURE_NOT_FOUND = 127,
    OS2_ENVVAR_NOT_FOUND = 203, OS2_NOT_OWNER = 288, OS2_TOO_MANY_HANDLES = 290, OS2_INVALID_PROCID = 303, OS2_INVALID_ADDRESS = 487,
    OS2_TOO_MANY_SEM_REQUESTS = 103, OS2_TOO_MANY_POSTS = 298, OS2_ALREADY_POSTED = 299,
    OS2_ALREADY_RESET = 300, OS2_TIMEOUT = 640, OS2_NESTING_TOO_DEEP = 650,
    OS2_PAG_COMMIT = 0x10, OS2_PAG_DECOMMIT = 0x20, OS2_PAG_BASE = 0x10000, OS2_PAG_FREE = 0x4000
};

typedef struct os2_api {
    uint16_t ordinal;
    uint8_t arguments;
    const char *name;
} os2_api;

/* Open Watcom bseord.h names the DOSCALLS 32-bit ordinal table. */
static const os2_api os2_apis[] = {
    {209, 1, "DosSetMaxFH"}, {212, 1, "DosError"}, {223, 4, "DosQueryPathInfo"}, {224, 3, "DosQueryHType"},
    {227, 2, "DosScanEnv"}, {229, 1, "DosSleep"}, {230, 1, "DosGetDateTime"}, {231, 2, "DosDevConfig"}, {232, 0, "DosEnterCritSec"},
    {233, 0, "DosExitCritSec"}, {234, 2, "DosExit"}, {254, 1, "DosResetBuffer"}, {256, 4, "DosSetFilePtr"},
    {257, 1, "DosClose"}, {260, 2, "DosDupHandle"}, {272, 2, "DosSetFileSize"}, {273, 8, "DosOpen"},
    {274, 3, "DosQueryCurrentDir"}, {275, 2, "DosQueryCurrentDisk"}, {276, 2, "DosQueryFHState"},
    {279, 4, "DosQueryFileInfo"}, {281, 4, "DosRead"}, {282, 4, "DosWrite"}, {291, 3, "DosQueryCp"}, {296, 2, "DosExitList"},
    {299, 3, "DosAllocMem"}, {304, 1, "DosFreeMem"}, {305, 3, "DosSetMem"}, {306, 3, "DosQueryMem"},
    {312, 2, "DosGetInfoBlocks"}, {319, 2, "DosQueryModuleHandle"}, {320, 3, "DosQueryModuleName"}, {321, 4, "DosQueryProcAddr"},
    {324, 4, "DosCreateEventSem"}, {325, 2, "DosOpenEventSem"}, {326, 1, "DosCloseEventSem"},
    {327, 2, "DosResetEventSem"}, {328, 1, "DosPostEventSem"}, {329, 2, "DosWaitEventSem"}, {330, 2, "DosQueryEventSem"},
    {331, 4, "DosCreateMutexSem"}, {332, 2, "DosOpenMutexSem"}, {333, 1, "DosCloseMutexSem"},
    {334, 2, "DosRequestMutexSem"}, {335, 1, "DosReleaseMutexSem"}, {336, 4, "DosQueryMutexSem"},
    {344, 3, "DosSubSetMem"}, {345, 3, "DosSubAllocMem"}, {346, 3, "DosSubFreeMem"}, {347, 1, "DosSubUnSetMem"},
    {348, 4, "DosQuerySysInfo"}, {354, 1, "DosSetExceptionHandler"}, {355, 1, "DosUnsetExceptionHandler"},
    {378, 2, "DosSetSignalExceptionFocus"},
    {382, 2, "DosSetRelMaxFH"}, {425, 0, "DosFlatToSel"}, {454, 2, "DosAllocThreadLocalMemory"}, {455, 1, "DosFreeThreadLocalMemory"}
};
static const os2_api os2_nls_apis[] = {{6, 3, "DosQueryDBCSEnv"}, {7, 3, "DosMapCase"}};
static const os2_api os2_pm_apis[] = {
    {716, 2, "WinCreateMsgQueue"}, {726, 1, "WinDestroyMsgQueue"},
    {753, 1, "WinGetLastError"}, {763, 1, "WinInitialize"}, {888, 1, "WinTerminate"},
    {908, 9, "WinCreateStdWindow"},
    {925, 3, "WinQueryClassInfo"}, {926, 5, "WinRegisterClass"}
};
static const os2_api os2_sh_apis[] = {{117, 5, "PrfQueryProfileData"}};
/* OS/2 16-bit VIO and keyboard APIs use far Pascal calls. */
static const os2_api os2_kbd16_apis[] = {{4, 3, "KbdCharIn"}, {10, 2, "KbdGetStatus"}, {11, 2, "KbdSetStatus"}};
static const os2_api os2_vio16_apis[] = {{19, 3, "VioWrtTTY"}};

typedef struct os2_imported {
    const os2_api *api;
    char *label;
} os2_imported;

typedef struct os2_file {
    xx_io_device *io;
    unsigned references;
    unsigned access;
    int stream;
} os2_file;

typedef struct os2_block {
    uint32_t base, size, flags;
    uint8_t *page_flags;
} os2_block;

struct xxemul_os2 {
    xxemul *emulator;
    uint32_t module_flags;
    uint32_t signal_focus_count;
    uint16_t kbd_mask;
    int pm_anchor_active;
    uint32_t pm_last_error;
    uint32_t pm_queue_handle, pm_queue_generation;
    struct { char name[256]; uint32_t procedure, style, extra; } pm_classes[OS2_PM_CLASS_LIMIT];
    unsigned pm_class_count;
    uint32_t arena, stack_begin, stack_top, heap_end;
    int started, executed, exit_code;
    char working_directory[4096];
    char module_path[OS2_PATH_MAX];
    char command[8192];
    size_t module_length, command_length;
    char error[560];
    os2_imported *imports;
    unsigned import_count, import_capacity;
    os2_file files[OS2_HANDLE_COUNT];
    uint8_t handles[OS2_HANDLE_COUNT];
    uint32_t handle_limit;
    struct { uint8_t used, had_owner; uint16_t requests; } mutexes[OS2_MUTEX_COUNT];
    struct { uint8_t used; uint16_t posts, references; char name[256]; } events[OS2_MUTEX_COUNT];
    uint32_t tls_used;
    uint8_t tls_lengths[32];
    struct { uint32_t address; uint8_t order; } exit_handlers[64];
    unsigned exit_handler_count;
    int terminating;
    os2_block blocks[128];
    xxemul_os2_suballoc suballoc;
    uint64_t elapsed_ms;
    uint8_t input_line[4096];
    size_t input_length;
};

static unsigned os2_lower(unsigned c)
{
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int os2_equal_n(const char *left, const char *right, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (os2_lower((unsigned char)left[i]) != os2_lower((unsigned char)right[i])) return 0;
    }
    return 1;
}

static int os2_equal(const char *left, const char *right)
{
    size_t length = strlen(left);
    return length == strlen(right) && os2_equal_n(left, right, length);
}

static uint8_t *os2_memory(const xxemul_os2 *process, uint32_t address, size_t size)
{
    xxemul *emulator = process->emulator;
    uint64_t relative;
    if (address == 0u || address < emulator->region_address) return NULL;
    relative = address - emulator->region_address;
    if (relative > emulator->region_size || size > emulator->region_size - (size_t)relative) return NULL;
    return emulator->region_data + (size_t)relative;
}

static const char *os2_string(const xxemul_os2 *process, uint32_t address, size_t maximum)
{
    const uint8_t *start = os2_memory(process, address, 1u);
    size_t available;
    if (!start) return NULL;
    available = process->emulator->region_size - (size_t)(address - process->emulator->region_address);
    if (available > maximum) available = maximum;
    return memchr(start, 0, available) ? (const char *)start : NULL;
}

static uint32_t os2_get32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8u | (uint32_t)bytes[2] << 16u | (uint32_t)bytes[3] << 24u;
}

static void os2_put32(uint8_t *bytes, uint32_t value)
{
    for (size_t i = 0; i < 4u; ++i) bytes[i] = (uint8_t)(value >> (i * 8u));
}

xxemul_status xxemul_os2_attach(xxemul *emulator, uint32_t arena_address, uint32_t stack_bottom)
{
    xxemul_os2 *process;
    uint64_t top, memory_end;
    if (!emulator || emulator->os2 || emulator->arch != XXEMUL_ARCH_X86 || emulator->mode != XXEMUL_MODE_X86_32) {
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    top = emulator->x86.gpr[XXEMUL_X86_RSP];
    memory_end = emulator->region_address + emulator->region_size;
    if (arena_address < emulator->region_address || (arena_address & (OS2_PAGE_SIZE - 1u)) != 0u ||
        memory_end > UINT32_MAX || (uint64_t)arena_address + OS2_HEAP_OFFSET >= memory_end ||
        stack_bottom < emulator->region_address || top > arena_address || top < (uint64_t)stack_bottom + 20u) return XXEMUL_STATUS_INVALID_IMAGE;
    process = (xxemul_os2 *)xx_mem_calloc(1u, sizeof(*process));
    if (!process) return XXEMUL_STATUS_OUT_OF_MEMORY;
    process->emulator = emulator;
    process->arena = arena_address;
    process->stack_begin = stack_bottom;
    process->stack_top = (uint32_t)top;
    process->heap_end = (uint32_t)memory_end & ~(OS2_PAGE_SIZE - 1u);
    process->exit_code = -1;
    process->kbd_mask = 0x0009u; /* virtual default: echo on, ASCII mode */
    process->handle_limit = OS2_HANDLE_COUNT;
    for (unsigned i = 0; i < 3u; ++i) {
        process->files[i].references = 1u;
        process->files[i].access = i == 0u ? 0u : 1u;
        process->files[i].stream = (int)i;
        process->handles[i] = (uint8_t)(i + 1u);
    }
    emulator->os2 = process;
    return XXEMUL_STATUS_OK;
}

void xxemul_os2_destroy(xxemul_os2 *process)
{
    if (!process) return;
    for (unsigned i = 0; i < process->import_count; ++i) xx_mem_free(process->imports[i].label);
    for (unsigned i = 0; i < OS2_HANDLE_COUNT; ++i) if (process->files[i].io) xx_io_close(process->files[i].io);
    for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i) xx_mem_free(process->blocks[i].page_flags);
    xxemul_os2_suballoc_destroy(&process->suballoc);
    xx_mem_free(process->imports);
    xx_mem_free(process);
}

void xxemul_os2_set_module_flags(xxemul *emulator, uint32_t flags)
{
    if (emulator && emulator->os2) emulator->os2->module_flags = flags;
}

static const os2_api *os2_lookup_api(const char *module, const char *name, uint16_t ordinal)
{
    if (os2_equal(module, "DOSCALLS") || os2_equal(module, "DOSCALLS.DLL")) {
        for (size_t i = 0; i < sizeof(os2_apis) / sizeof(os2_apis[0]); ++i) {
            if (name ? os2_equal(name, os2_apis[i].name) : ordinal == os2_apis[i].ordinal) {
                return os2_apis + i;
            }
        }
    } else if (os2_equal(module, "NLS") || os2_equal(module, "NLS.DLL")) {
        for (size_t i = 0; i < sizeof(os2_nls_apis) / sizeof(os2_nls_apis[0]); ++i)
            if (name ? os2_equal(name, os2_nls_apis[i].name) : ordinal == os2_nls_apis[i].ordinal)
                return os2_nls_apis + i;
    } else if (os2_equal(module, "PMWIN") || os2_equal(module, "PMWIN.DLL")) {
        for (size_t i = 0; i < sizeof(os2_pm_apis) / sizeof(os2_pm_apis[0]); ++i)
            if (name ? os2_equal(name, os2_pm_apis[i].name) : ordinal == os2_pm_apis[i].ordinal)
                return os2_pm_apis + i;
    } else if (os2_equal(module, "PMSHAPI") || os2_equal(module, "PMSHAPI.DLL")) {
        for (size_t i = 0; i < sizeof(os2_sh_apis) / sizeof(os2_sh_apis[0]); ++i)
            if (name ? os2_equal(name, os2_sh_apis[i].name) : ordinal == os2_sh_apis[i].ordinal)
                return os2_sh_apis + i;
    } else if (os2_equal(module, "KBDCALLS") || os2_equal(module, "KBDCALLS.DLL")) {
        for (size_t i = 0; i < sizeof(os2_kbd16_apis) / sizeof(os2_kbd16_apis[0]); ++i)
            if (name ? os2_equal(name, os2_kbd16_apis[i].name) : ordinal == os2_kbd16_apis[i].ordinal)
                return os2_kbd16_apis + i;
    } else if (os2_equal(module, "VIOCALLS") || os2_equal(module, "VIOCALLS.DLL")) {
        for (size_t i = 0; i < sizeof(os2_vio16_apis) / sizeof(os2_vio16_apis[0]); ++i)
            if (name ? os2_equal(name, os2_vio16_apis[i].name) : ordinal == os2_vio16_apis[i].ordinal)
                return os2_vio16_apis + i;
    }
    return NULL;
}

xxemul_status xxemul_os2_import(xxemul *emulator, const char *module, const char *name, uint16_t ordinal, uint32_t *target)
{
    xxemul_os2 *process;
    const os2_api *api;
    char label[540];
    char *saved;
    int length;
    if (!emulator || !emulator->os2 || !module || !target) return XXEMUL_STATUS_INVALID_ARGUMENT;
    process = emulator->os2;
    api = os2_lookup_api(module, name, ordinal);
    if (api || name) length = snprintf(label, sizeof(label), "%s!%s", module, api ? api->name : name);
    else length = snprintf(label, sizeof(label), "%s!#%u", module, (unsigned)ordinal);
    if (length < 0 || (size_t)length >= sizeof(label)) return XXEMUL_STATUS_INVALID_IMAGE;
    for (unsigned i = 0; i < process->import_count; ++i) {
        if (os2_equal(process->imports[i].label, label)) {
            *target = process->arena + OS2_THUNK_OFFSET + i * OS2_THUNK_STRIDE;
            return XXEMUL_STATUS_OK;
        }
    }
    if (process->import_count >= OS2_IMPORT_LIMIT) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (process->import_count == process->import_capacity) {
        unsigned capacity = process->import_capacity ? process->import_capacity * 2u : 32u;
        os2_imported *imports = (os2_imported *)xx_mem_realloc(process->imports, capacity * sizeof(*imports));
        if (!imports) return XXEMUL_STATUS_OUT_OF_MEMORY;
        process->imports = imports;
        process->import_capacity = capacity;
    }
    saved = (char *)xx_mem_alloc((size_t)length + 1u);
    if (!saved) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(saved, label, (size_t)length + 1u);
    *target = process->arena + OS2_THUNK_OFFSET + process->import_count * OS2_THUNK_STRIDE;
    process->imports[process->import_count++] = (os2_imported){api, saved};
    return XXEMUL_STATUS_OK;
}

static int os2_command_arg(char *output, size_t capacity, size_t *used, const char *argument)
{
    int quoted = !*argument || strpbrk(argument, " \t\"") != NULL;
    size_t end = *used;
    if (end != 0u) {
        if (end + 1u >= capacity) return 0;
        output[end++] = ' ';
    }
    if (quoted) {
        if (end + 1u >= capacity) return 0;
        output[end++] = '"';
    }
    while (*argument) {
        size_t slashes = 0;
        while (*argument == '\\') {
            ++argument;
            ++slashes;
        }
        if (*argument == '"' || (quoted && !*argument)) {
            if (slashes > capacity) return 0;
            slashes *= 2u;
            if (*argument == '"') ++slashes;
        }
        if (slashes >= capacity - end) return 0;
        memset(output + end, '\\', slashes);
        end += slashes;
        if (*argument) {
            if (end + 1u >= capacity) return 0;
            output[end++] = *argument++;
        }
    }
    if (quoted) {
        if (end + 1u >= capacity) return 0;
        output[end++] = '"';
    }
    output[end] = '\0';
    *used = end;
    return 1;
}

static void os2_publish_parameters(xxemul_os2 *process, size_t environment_length)
{
    uint32_t env = process->arena + OS2_ENV_OFFSET;
    size_t position = environment_length ? environment_length + 1u : 2u;
    uint32_t command = env + (uint32_t)(position + process->module_length);
    uint8_t *table = os2_memory(process, env, OS2_HEAP_OFFSET - OS2_ENV_OFFSET);
    table[position - 1u] = 0u;
    memcpy(table + position, process->module_path, process->module_length);
    memcpy(table + position + process->module_length, process->command, process->command_length);
    os2_put32(os2_memory(process, process->arena + OS2_PIB_OFFSET + 12u, 4u), command);
    os2_put32(os2_memory(process, process->stack_top - 4u, 4u), command);
}

static int os2_watcom_entry_frame(const xxemul_os2 *process)
{
    static const char identification[] = "Open Watcom C/C++32 Run-Time system.";
    static const uint8_t prologue[] = {0x55u, 0x89u, 0xe5u};
    static const uint8_t load_environment[] = {0x8bu, 0x4du, 0x0cu};
    static const uint8_t load_command_and_module[] = {0x8bu, 0x45u, 0x10u, 0x8bu, 0x5du, 0x04u, 0x50u};
    uint32_t entry_address = (uint32_t)process->emulator->x86.ip;
    const uint8_t *entry = os2_memory(process, entry_address, 9u + sizeof(identification) - 1u);
    const uint8_t *startup;

    /* Open Watcom's verified static RTL jumps over its version record to a
     * non-returning entry that reads HMODULE, env and command one slot earlier.
     * Keep the IBM startup frame for executables without both signatures. */
    if (!entry || entry[0] != 0xe9u || memcmp(entry + 9u, identification, sizeof(identification) - 1u) != 0) return 0;
    startup = os2_memory(process, entry_address + 5u + os2_get32(entry + 1u), 0x42u + sizeof(load_command_and_module));
    return startup && memcmp(startup, prologue, sizeof(prologue)) == 0 &&
           memcmp(startup + 0x3au, load_environment, sizeof(load_environment)) == 0 &&
           memcmp(startup + 0x42u, load_command_and_module, sizeof(load_command_and_module)) == 0;
}

xxemul_status xxemul_os2_start(xxemul_os2 *process, const char *program, const char *workdir, int argc, const char *const *argv)
{
    xxemul *emulator = process->emulator;
    uint32_t arena = process->arena;
    uint8_t *tib = os2_memory(process, arena + OS2_TIB_OFFSET, 24u);
    uint8_t *tib2 = os2_memory(process, arena + OS2_TIB2_OFFSET, 16u);
    uint8_t *pib = os2_memory(process, arena + OS2_PIB_OFFSET, 28u);
    uint8_t *frame = os2_memory(process, process->stack_top - 20u, 20u);
    unsigned frame_size;
    const char *base = program;
    size_t name_length, command_name_length, used = 0;

    if (process->started) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!xxemul_host_root_path(process->working_directory, sizeof(process->working_directory), workdir)) {
        snprintf(process->error, sizeof(process->error), "Invalid OS/2 working directory");
        return XXEMUL_STATUS_IO_ERROR;
    }
    for (const char *p = program; *p; ++p) if (*p == '\\' || *p == '/') base = p + 1;
    name_length = strlen(base);
    if (name_length == 0u || name_length + 4u > sizeof(process->module_path)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memcpy(process->module_path, "C:\\", 3u);
    memcpy(process->module_path + 3u, base, name_length + 1u);
    process->module_length = name_length + 4u;
    command_name_length = name_length + 1u;
    memcpy(process->command, base, command_name_length);
    process->command[command_name_length] = '\0';
    for (int i = 1; i < argc; ++i) {
        if (!argv[i] || !os2_command_arg(process->command + command_name_length, sizeof(process->command) - command_name_length, &used, argv[i])) {
            snprintf(process->error, sizeof(process->error), "OS/2 command line exceeds its guest buffer");
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        }
    }
    process->command_length = command_name_length + used + 1u;
    os2_put32(tib, UINT32_MAX); /* Empty exception-registration chain. */
    os2_put32(tib + 4u, process->stack_begin);
    os2_put32(tib + 8u, process->stack_top);
    os2_put32(tib + 12u, arena + OS2_TIB2_OFFSET);
    os2_put32(tib + 16u, 20u);
    os2_put32(tib + 20u, 1u);
    os2_put32(tib2, 1u);
    os2_put32(tib2 + 8u, 20u);
    os2_put32(pib, 1u);
    os2_put32(pib + 8u, OS2_MODULE_HANDLE);
    os2_put32(pib + 16u, arena + OS2_ENV_OFFSET);
    os2_put32(pib + 24u, 2u); /* Windowable VIO session. */
    frame_size = os2_watcom_entry_frame(process) ? 16u : 20u;
    os2_put32(frame, arena);
    os2_put32(frame + 4u, OS2_MODULE_HANDLE);
    os2_put32(frame + 8u, 0u);
    os2_put32(frame + 12u, arena + OS2_ENV_OFFSET);
    os2_publish_parameters(process, 0u);
    emulator->x86.segment[XXEMUL_X86_CS] = 0x1bu;
    emulator->x86.segment[XXEMUL_X86_DS] = 0x23u;
    emulator->x86.segment[XXEMUL_X86_ES] = 0x23u;
    emulator->x86.segment[XXEMUL_X86_SS] = 0x23u;
    emulator->x86.segment[XXEMUL_X86_FS] = 0x150bu;
    emulator->x86.segment[XXEMUL_X86_GS] = 0u;
    emulator->x86.gpr[XXEMUL_X86_RSP] = process->stack_top - frame_size;
    process->started = 1;
    process->error[0] = '\0';
    return XXEMUL_STATUS_OK;
}

static os2_file *os2_handle(xxemul_os2 *process, uint32_t handle)
{
    return handle < process->handle_limit && process->handles[handle] ? process->files + process->handles[handle] - 1u : NULL;
}

static int os2_new_handle(xxemul_os2 *process)
{
    for (unsigned i = 0; i < process->handle_limit; ++i) if (!process->handles[i]) return (int)i;
    return -1;
}

static unsigned os2_close(xxemul_os2 *process, uint32_t handle)
{
    os2_file *file = os2_handle(process, handle);
    if (!file) return OS2_INVALID_HANDLE;
    process->handles[handle] = 0u;
    if (--file->references == 0u && file->io) {
        int rc = xx_io_close(file->io);
        file->io = NULL;
        if (rc != 0) return OS2_WRITE_FAULT;
    }
    return OS2_OK;
}

static unsigned os2_file_limit(xxemul_os2 *process, uint32_t limit)
{
    if (limit < 3u || limit > OS2_HANDLE_COUNT) return OS2_INVALID_PARAMETER;
    if (limit < process->handle_limit) {
        for (unsigned i = limit; i < process->handle_limit; ++i) if (process->handles[i]) return OS2_ACCESS_DENIED;
    }
    process->handle_limit = limit;
    return OS2_OK;
}

static unsigned os2_dup(xxemul_os2 *process, uint32_t handle, uint32_t destination)
{
    uint8_t *target = os2_memory(process, destination, 4u);
    os2_file *file = os2_handle(process, handle);
    uint32_t number;
    if (!file) return OS2_INVALID_HANDLE;
    if (!target) return OS2_INVALID_ADDRESS;
    number = os2_get32(target);
    if (number == UINT32_MAX) {
        int vacant = os2_new_handle(process);
        if (vacant < 0) return OS2_TOO_MANY_OPEN_FILES;
        number = (uint32_t)vacant;
    }
    if (number >= process->handle_limit) return OS2_INVALID_HANDLE;
    if (number != handle) {
        if (os2_handle(process, number)) (void)os2_close(process, number);
        process->handles[number] = process->handles[handle];
        ++file->references;
    }
    os2_put32(target, number);
    return OS2_OK;
}

static unsigned os2_file_path(xxemul_os2 *process, uint32_t guest, char *host, size_t capacity, int creating)
{
    const char *path = os2_string(process, guest, OS2_PATH_MAX);
    const char *component;
    if (!path) return OS2_INVALID_ADDRESS;
    if (path[0] && path[1] == ':' && os2_lower((unsigned char)path[0]) != 'c') return OS2_INVALID_DRIVE;
    component = path[0] && path[1] == ':' ? path + 2 : path;
    while (*component) {
        size_t length, stem;
        while (*component == '\\' || *component == '/') ++component;
        if (!*component) break;
        length = strcspn(component, "\\/");
        stem = strcspn(component, ".\\/");
        /* Windows treats these components as devices, even with extensions. */
        if ((length > 1u && component[length - 1u] == '.') || component[length - 1u] == ' ' ||
            (stem == 3u && (os2_equal_n(component, "con", 3u) || os2_equal_n(component, "nul", 3u) ||
                           os2_equal_n(component, "prn", 3u) || os2_equal_n(component, "aux", 3u))) ||
            (stem == 4u && (os2_equal_n(component, "com", 3u) || os2_equal_n(component, "lpt", 3u)) &&
             component[3] >= '0' && component[3] <= '9')) return OS2_ACCESS_DENIED;
        component += length;
    }
    return xxemul_host_resolve(process->working_directory, path, host, capacity, creating);
}

static unsigned os2_open(xxemul_os2 *process, const uint32_t *args)
{
    char host[4096];
    uint8_t *handle = os2_memory(process, args[1], 4u);
    uint8_t *action_out = os2_memory(process, args[2], 4u);
    unsigned permissions = args[6] & 3u;
    unsigned exists_action = args[5] & 0x0fu;
    unsigned action, rc;
    int number;
    xx_io_device *io;
    const char *mode;

    if (!handle || !action_out) return OS2_INVALID_ADDRESS;
    if (permissions > 2u || exists_action > 2u || (args[5] & ~0x1fu)) return OS2_INVALID_PARAMETER;
    if (args[7] != 0u) return OS2_NOT_SUPPORTED; /* Extended attributes. */
    number = os2_new_handle(process);
    if (number < 0) return OS2_TOO_MANY_OPEN_FILES;
    rc = os2_file_path(process, args[0], host, sizeof(host), (args[5] & 0x10u) != 0u);
    if (rc != OS2_OK) return rc;
    if (xxemul_host_path_kind(host) == 1) {
        if (!exists_action) return OS2_FILE_EXISTS;
        if (exists_action == 2u && permissions == 0u) return OS2_ACCESS_DENIED;
        action = exists_action == 2u ? 3u : 1u;
        mode = exists_action == 2u ? "w+b" : permissions == 0u ? "rb" : "r+b";
    } else {
        if (!(args[5] & 0x10u)) return 2u; /* ERROR_FILE_NOT_FOUND. */
        action = 2u;
        mode = "w+b";
    }
    io = xx_io_file_open(host, mode);
    if (!io) return OS2_ACCESS_DENIED;
    if (action != 1u && args[3] != 0u && xx_io_resize(io, args[3]) != 0) {
        xx_io_close(io);
        return OS2_WRITE_FAULT;
    }
    for (unsigned i = 0; i < OS2_HANDLE_COUNT; ++i) {
        if (process->files[i].references == 0u) {
            process->files[i] = (os2_file){io, 1u, permissions, -1};
            process->handles[number] = (uint8_t)(i + 1u);
            os2_put32(handle, (uint32_t)number);
            os2_put32(action_out, action);
            return OS2_OK;
        }
    }
    xx_io_close(io);
    return OS2_TOO_MANY_OPEN_FILES;
}

static unsigned os2_transfer(xxemul_os2 *process, const uint32_t *args, int writing, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    os2_file *file = os2_handle(process, args[0]);
    uint8_t *buffer = args[2] ? os2_memory(process, args[1], args[2]) : NULL;
    uint8_t *actual = os2_memory(process, args[3], 4u);
    ssize_t transferred = 0;
    if (!file) return OS2_INVALID_HANDLE;
    if (!actual || (args[2] && !buffer)) return OS2_INVALID_ADDRESS;
    if ((writing && file->access == 0u) || (!writing && file->access == 1u)) return OS2_ACCESS_DENIED;
    if (args[2] && file->io) {
        transferred = writing ? xx_io_write(file->io, buffer, args[2]) : xx_io_read(file->io, buffer, args[2]);
        if (transferred < 0) return writing ? OS2_WRITE_FAULT : OS2_READ_FAULT;
    } else if (args[2] && writing) {
        if (xxemul_emit_output(emulator, file->stream, buffer, args[2])) transferred = args[2];
        else transferred = (ssize_t)fwrite(buffer, 1u, args[2], file->stream == 2 ? stderr : stdout);
    } else if (args[2]) {
        size_t count = sizeof(emulator->key_queue) / sizeof(emulator->key_queue[0]);
        size_t limit = args[2] < sizeof(process->input_line) ? args[2] : sizeof(process->input_line);
        int newline = 0;
        while (emulator->key_count && process->input_length < limit && !newline) {
            uint8_t byte = (uint8_t)emulator->key_queue[emulator->key_head];
            process->input_line[process->input_length++] = byte;
            emulator->key_head = (uint8_t)((emulator->key_head + 1u) % count);
            --emulator->key_count;
            newline = byte == '\r' || byte == '\n';
        }
        if (!newline && process->input_length < limit) {
            *status = XXEMUL_STATUS_INPUT_REQUIRED;
            return OS2_OK;
        }
        if (limit > process->input_length) limit = process->input_length;
        memcpy(buffer, process->input_line, limit);
        process->input_length -= limit;
        if (process->input_length) memmove(process->input_line, process->input_line + limit, process->input_length);
        transferred = (ssize_t)limit;
    }
    os2_put32(actual, (uint32_t)transferred);
    return OS2_OK;
}

static unsigned os2_query_file(xxemul_os2 *process, xx_io_device *io, uint32_t level, uint32_t output, uint32_t capacity)
{
    uint8_t *buffer;
    int64_t file_size;
    if (level != 1u) return OS2_INVALID_LEVEL;
    if (capacity < 24u) return OS2_BUFFER_OVERFLOW;
    buffer = os2_memory(process, output, 24u);
    if (!buffer) return OS2_INVALID_ADDRESS;
    file_size = xx_io_size(io);
    if (file_size < 0 || file_size > UINT32_MAX) return OS2_INVALID_FUNCTION;
    memset(buffer, 0, 24u);
    os2_put32(buffer + 12u, (uint32_t)file_size);
    os2_put32(buffer + 16u, (uint32_t)file_size);
    return OS2_OK;
}

static unsigned os2_scan_environment(xxemul_os2 *process, uint32_t entry, uint32_t address)
{
    const char *name = os2_string(process, entry, 4096u);
    uint8_t *found = os2_memory(process, address, 4u);
    uint32_t offset = OS2_ENV_OFFSET;
    size_t name_length;
    if (!name || !found) return OS2_INVALID_ADDRESS;
    name_length = strlen(name);
    while (offset < OS2_HEAP_OFFSET) {
        const char *item = os2_string(process, process->arena + offset, OS2_HEAP_OFFSET - offset);
        size_t length;
        if (!item || !*item) break;
        length = strlen(item);
        if (length > name_length && item[name_length] == '=' && os2_equal_n(item, name, name_length)) {
            os2_put32(found, process->arena + offset + (uint32_t)name_length + 1u);
            return OS2_OK;
        }
        offset += (uint32_t)length + 1u;
    }
    return OS2_ENVVAR_NOT_FOUND;
}

static unsigned os2_allocate(xxemul_os2 *process, const uint32_t *args)
{
    uint8_t *pointer = os2_memory(process, args[0], 4u);
    os2_block *slot = NULL;
    uint32_t next = process->arena + OS2_HEAP_OFFSET;
    uint32_t size;
    int overlap;
    if (!pointer) return OS2_INVALID_ADDRESS;
    if (!args[1] || args[1] > UINT32_MAX - (OS2_PAGE_SIZE - 1u)) return OS2_INVALID_PARAMETER;
    size = (args[1] + OS2_PAGE_SIZE - 1u) & ~(OS2_PAGE_SIZE - 1u);

    do {
        overlap = 0;
        for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i) {
            os2_block *block = process->blocks + i;
            if (!block->size) {
                if (!slot) slot = block;
            } else if (next < block->base + block->size && (uint64_t)next + size > block->base) {
                next = block->base + block->size;
                overlap = 1;
            }
        }
    } while (overlap);
    if (slot == NULL || next >= process->heap_end || size > process->heap_end - next) return OS2_NOT_ENOUGH_MEMORY;
    slot->page_flags = xx_mem_alloc(size / OS2_PAGE_SIZE);
    if (!slot->page_flags) return OS2_NOT_ENOUGH_MEMORY;
    slot->base = next; slot->size = size; slot->flags = args[2] & 0x17u;
    memset(slot->page_flags, slot->flags, size / OS2_PAGE_SIZE);
    memset(os2_memory(process, next, size), 0, size);
    os2_put32(pointer, next);
    return OS2_OK;
}

static unsigned os2_memory_info(xxemul_os2 *process, unsigned ordinal, const uint32_t *args)
{
    os2_block *found = NULL;
    uint32_t next = process->heap_end;
    uint32_t page = args[0] & ~(OS2_PAGE_SIZE - 1u);
    for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i) {
        os2_block *block = process->blocks + i;
        if (block->size && page >= block->base && page - block->base < block->size) {
            found = block;
            break;
        }
        if (block->size && page < block->base && block->base < next) next = block->base;
    }
    if (ordinal == 306u) { /* DosQueryMem */
        uint8_t *size = os2_memory(process, args[1], 4u), *flags = os2_memory(process, args[2], 4u);
        uint32_t requested, available = next - page;
        uint32_t state = OS2_PAG_FREE;
        if (!size || !flags) return OS2_INVALID_ADDRESS;
        if (!os2_memory(process, args[0], 1u)) return OS2_INVALID_ADDRESS;
        if (found) {
            uint32_t index = (page - found->base) / OS2_PAGE_SIZE;
            uint32_t end = index + 1u, count = found->size / OS2_PAGE_SIZE;
            state = found->page_flags[index];
            while (end < count && found->page_flags[end] == state) ++end;
            available = (end - index) * OS2_PAGE_SIZE;
            if (page == found->base) state |= OS2_PAG_BASE;
        } else if (page < process->arena + OS2_HEAP_OFFSET) {
            available = process->arena + OS2_HEAP_OFFSET - page;
            state = OS2_PAG_COMMIT | 7u;
        }
        requested = os2_get32(size);
        os2_put32(size, available < requested ? available : requested);
        os2_put32(flags, state);
        return OS2_OK;
    }
    if (!found) return OS2_INVALID_ADDRESS;
    if (ordinal == 304u) {
        if (args[0] != found->base) return OS2_INVALID_ADDRESS; /* DosFreeMem */
        (void)xxemul_os2_suballoc_unset(&process->suballoc, found->base);
        memset(os2_memory(process, found->base, found->size), 0, found->size);
        xx_mem_free(found->page_flags);
        *found = (os2_block){0};
        return OS2_OK;
    }
    if (!args[1] || args[0] != page || args[1] > found->size - (page - found->base)) return OS2_INVALID_PARAMETER;
    {
        uint32_t first = (page - found->base) / OS2_PAGE_SIZE;
        uint32_t count = (args[1] + OS2_PAGE_SIZE - 1u) / OS2_PAGE_SIZE;
        uint32_t permissions = args[2] & 7u;
        if ((args[2] & OS2_PAG_DECOMMIT) && (args[2] & OS2_PAG_COMMIT)) return OS2_INVALID_PARAMETER;
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t flags = found->page_flags[first + i];
            if (args[2] & OS2_PAG_DECOMMIT) flags &= (uint8_t)~OS2_PAG_COMMIT;
            if (args[2] & OS2_PAG_COMMIT) flags |= OS2_PAG_COMMIT;
            if (permissions) flags = (uint8_t)((flags & ~7u) | permissions);
            found->page_flags[first + i] = flags;
        }
        if (args[2] & OS2_PAG_DECOMMIT) memset(os2_memory(process, page, count * OS2_PAGE_SIZE), 0, count * OS2_PAGE_SIZE);
    }
    return OS2_OK;
}

static unsigned os2_query_system(xxemul_os2 *process, const uint32_t *args)
{
    uint64_t now = (uint64_t)time(NULL);
    uint32_t memory = (uint32_t)process->emulator->region_size;
    uint32_t values[] = {
        OS2_PATH_MAX, 1u, 0u, 0u, 3u, 0u, 3u, 30u, 100u, OS2_PAGE_SIZE,
        20u, 40u, 0u, (uint32_t)process->elapsed_ms, (uint32_t)now, (uint32_t)(now >> 32u),
        memory, memory, memory, memory, 0u, 32u, 255u, 1u, 1u, 1u, memory, 0u, 1u, 512u, 0u
    };
    uint32_t first = args[0], last = args[1];
    size_t size;
    uint8_t *output;
    if (first < 1u || last < first || last > sizeof(values) / sizeof(values[0])) return OS2_INVALID_PARAMETER;
    size = (size_t)(last - first + 1u) * 4u;
    if (args[3] < size) return OS2_BUFFER_OVERFLOW;
    output = os2_memory(process, args[2], size);
    if (!output) return OS2_INVALID_ADDRESS;
    for (uint32_t i = first; i <= last; ++i) os2_put32(output + (i - first) * 4u, values[i - 1u]);
    return OS2_OK;
}

static unsigned os2_datetime(xxemul_os2 *process, uint32_t address)
{
    uint8_t *output = os2_memory(process, address, 12u);
    time_t now = time(NULL);
    struct tm value;
    unsigned year;
    if (!output) return OS2_INVALID_ADDRESS;
#if defined(_WIN32)
    if (localtime_s(&value, &now) != 0) return OS2_INVALID_FUNCTION;
#else
    if (localtime_r(&now, &value) == NULL) return OS2_INVALID_FUNCTION;
#endif
    year = (unsigned)(value.tm_year + 1900);
    output[0] = (uint8_t)value.tm_hour;
    output[1] = (uint8_t)value.tm_min;
    output[2] = (uint8_t)value.tm_sec;
    output[3] = 0u;
    output[4] = (uint8_t)value.tm_mday;
    output[5] = (uint8_t)(value.tm_mon + 1);
    output[6] = (uint8_t)year;
    output[7] = (uint8_t)(year >> 8u);
    output[8] = output[9] = UINT8_MAX; /* Unknown timezone. */
    output[10] = (uint8_t)value.tm_wday;
    output[11] = 0u;
    return OS2_OK;
}

/* Named events live in this process's virtual namespace. Cross-process
 * sharing and indefinite waits need process/thread scheduling. */
static unsigned os2_semaphore(xxemul_os2 *process, unsigned ordinal, const uint32_t *args, xxemul_status *status)
{
    int event = ordinal <= 330u;
    uint32_t base = event ? OS2_EVENT_HANDLE_BASE : OS2_MUTEX_HANDLE_BASE;
    uint32_t index;
    uint8_t *out, *out2, *out3;
    const char *name = NULL;
    if (ordinal == 324u || ordinal == 331u) {
        if (args[2] & ~1u) return OS2_INVALID_PARAMETER;
        out = os2_memory(process, args[1], 4u);
        if (!out) return OS2_INVALID_ADDRESS;
        if (args[0] && event) {
            name = os2_string(process, args[0], 256u);
            if (!name) return OS2_INVALID_ADDRESS;
            if (strlen(name) < 8u || !os2_equal_n(name, "\\SEM32\\", 7u)) return 123u;
            for (index = 0; index < OS2_MUTEX_COUNT; ++index)
                if (process->events[index].used && process->events[index].name[0] && os2_equal(process->events[index].name, name)) return 285u;
        } else if (args[0] || (args[2] & 1u)) goto unsupported;
        for (index = 0; index < OS2_MUTEX_COUNT; ++index)
            if (event ? !process->events[index].used : !process->mutexes[index].used) break;
        if (index == OS2_MUTEX_COUNT) return OS2_TOO_MANY_HANDLES;
        if (event) {
            process->events[index].used = 1u;
            process->events[index].posts = args[3] ? 1u : 0u;
            process->events[index].references = 1u;
            if (name) memcpy(process->events[index].name, name, strlen(name) + 1u);
            else process->events[index].name[0] = 0;
        } else {
            process->mutexes[index].used = 1u;
            process->mutexes[index].requests = args[3] ? 1u : 0u;
            process->mutexes[index].had_owner = args[3] ? 1u : 0u;
        }
        os2_put32(out, base + index + 1u);
        return OS2_OK;
    }
    if (ordinal == 325u) {
        out = os2_memory(process, args[1], 4u);
        if (!out) return OS2_INVALID_ADDRESS;
        if (args[0]) {
            name = os2_string(process, args[0], 256u);
            if (!name) return OS2_INVALID_ADDRESS;
            if (strlen(name) < 8u || !os2_equal_n(name, "\\SEM32\\", 7u)) return 123u;
            if (os2_get32(out)) return OS2_INVALID_PARAMETER;
            for (index = 0; index < OS2_MUTEX_COUNT; ++index)
                if (process->events[index].used && process->events[index].name[0] && os2_equal(process->events[index].name, name)) break;
            if (index == OS2_MUTEX_COUNT) return 187u;
        } else {
            uint32_t handle = os2_get32(out);
            if (handle <= base || handle > base + OS2_MUTEX_COUNT) return OS2_INVALID_HANDLE;
            index = handle - base - 1u;
            if (!process->events[index].used) return OS2_INVALID_HANDLE;
        }
        if (process->events[index].references == UINT16_MAX) return 291u;
        ++process->events[index].references;
        os2_put32(out, base + index + 1u);
        return OS2_OK;
    }
    if (ordinal == 332u) goto unsupported;
    if (args[0] <= base || args[0] > base + OS2_MUTEX_COUNT) return OS2_INVALID_HANDLE;
    index = args[0] - base - 1u;
    if (event ? !process->events[index].used : !process->mutexes[index].used) return OS2_INVALID_HANDLE;
    switch (ordinal) {
        case 326:
            if (--process->events[index].references == 0) process->events[index].used = 0;
            return OS2_OK;
        case 327:
            out = os2_memory(process, args[1], 4u);
            if (!out) return OS2_INVALID_ADDRESS;
            os2_put32(out, process->events[index].posts);
            if (!process->events[index].posts) return OS2_ALREADY_RESET;
            process->events[index].posts = 0u;
            return OS2_OK;
        case 328:
            if (process->events[index].posts == UINT16_MAX) return OS2_TOO_MANY_POSTS;
            return process->events[index].posts++ ? OS2_ALREADY_POSTED : OS2_OK;
        case 329:
            if (process->events[index].posts) return OS2_OK;
            if (args[1] == UINT32_MAX) goto unsupported;
            process->elapsed_ms += args[1];
            return OS2_TIMEOUT;
        case 330:
            out = os2_memory(process, args[1], 4u);
            if (!out) return OS2_INVALID_ADDRESS;
            os2_put32(out, process->events[index].posts);
            return OS2_OK;
        case 333: process->mutexes[index].used = 0; return OS2_OK;
        case 334:
            if (process->mutexes[index].requests == UINT16_MAX) return OS2_TOO_MANY_SEM_REQUESTS;
            ++process->mutexes[index].requests;
            process->mutexes[index].had_owner = 1u;
            return OS2_OK;
        case 335:
            if (!process->mutexes[index].requests) return OS2_NOT_OWNER;
            --process->mutexes[index].requests;
            return OS2_OK;
        case 336:
            out = os2_memory(process, args[1], 4u);
            out2 = os2_memory(process, args[2], 4u);
            out3 = os2_memory(process, args[3], 4u);
            if (!out || !out2 || !out3) return OS2_INVALID_ADDRESS;
            /* Native OS/2 may retain the last owner even after release. */
            os2_put32(out, process->mutexes[index].had_owner ? 1u : 0u);
            os2_put32(out2, process->mutexes[index].had_owner ? 1u : 0u);
            os2_put32(out3, process->mutexes[index].requests);
            return OS2_OK;
    }
unsupported:
    snprintf(process->error, sizeof(process->error), "Unsupported OS/2 semaphore operation (DOSCALLS ordinal %u)", ordinal);
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return OS2_INVALID_FUNCTION;
}

/* DosFlatToSel is an OS/2 register ABI: EAX is both input and output.
 * Allocate/reuse a process-lifetime 64K data descriptor without disturbing
 * selectors owned by the loader. */
static unsigned os2_flat_to_selector(xxemul_os2 *process, xxemul_status *status)
{
    xxemul *emu = process->emulator;
    uint32_t address = (uint32_t)emu->x86.gpr[XXEMUL_X86_RAX];
    uint32_t base = address & UINT32_C(0xffff0000), count, free_slot = 0;
    if (!address) return 0;
    if (!emu->x86_segmented || !os2_memory(process, address, 1u)) goto unsupported;
    /* OS/2's tiled region uses one 64K LDT selector per tile. Preserve the
     * canonical representation when the loader installed that exact tile. */
    if (address < UINT32_C(0x20000000) && emu->dos_ldtr_selector) {
        uint32_t index = address >> 16u, table_offset = index * 8u;
        uint64_t table_address = (uint64_t)emu->dos_ldtr_base + table_offset;
        const uint8_t *d = NULL;
        if (table_offset <= emu->dos_ldtr_limit && emu->dos_ldtr_limit - table_offset >= 7u && table_address <= UINT32_MAX)
            d = os2_memory(process, (uint32_t)table_address, 8u);
        if (d && d[0] == 0xffu && d[1] == 0xffu && d[5] == 0xf3u && d[6] == 0u &&
            ((uint32_t)d[2] | ((uint32_t)d[3] << 8u) | ((uint32_t)d[4] << 16u) | ((uint32_t)d[7] << 24u)) == base)
            return ((index * 8u + 7u) << 16u) | (address & 0xffffu);
    }
    count = (emu->dos_gdtr_limit + 1u) / 8u;
    if (count > 8192u) count = 8192u;
    for (uint32_t slot = count; slot > 1u;) {
        uint8_t *d;
        uint32_t candidate_base;
        uint64_t descriptor_address;
        --slot;
        descriptor_address = (uint64_t)emu->dos_gdtr_base + (uint64_t)slot * 8u;
        if (descriptor_address > UINT32_MAX) goto unsupported;
        d = os2_memory(process, (uint32_t)descriptor_address, 8u);
        if (!d) goto unsupported;
        if (!(d[5] & 0x80u)) {
            static const uint8_t empty_descriptor[8] = {0};
            if (!free_slot && memcmp(d, empty_descriptor, sizeof(empty_descriptor)) == 0) free_slot = slot;
            continue;
        }
        candidate_base = (uint32_t)d[2] | ((uint32_t)d[3] << 8u) | ((uint32_t)d[4] << 16u) | ((uint32_t)d[7] << 24u);
        if (d[5] == 0xf3u && d[0] == 0xffu && d[1] == 0xffu && d[6] == 0u && candidate_base == base)
            return ((slot * 8u + 3u) << 16u) | (address & 0xffffu);
    }
    if (free_slot) {
        uint8_t *d = os2_memory(process, emu->dos_gdtr_base + free_slot * 8u, 8u);
        d[0] = 0xffu; d[1] = 0xffu; d[2] = (uint8_t)base; d[3] = (uint8_t)(base >> 8u);
        d[4] = (uint8_t)(base >> 16u); d[5] = 0xf3u; d[6] = 0u; d[7] = (uint8_t)(base >> 24u);
        return ((free_slot * 8u + 3u) << 16u) | (address & 0xffffu);
    }
unsupported:
    snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DosFlatToSel address or selector capacity");
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return 0;
}

static unsigned os2_api_call(xxemul_os2 *process, unsigned ordinal, const uint32_t *args, xxemul_status *status)
{
    uint8_t *output, *other;
    os2_file *file;
    switch (ordinal) {
        case 908:
            snprintf(process->error, sizeof(process->error), "Unsupported OS/2 WinCreateStdWindow and PM guest callbacks");
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 0u;
        case 925: { /* WinQueryClassInfo: private per-thread classes. */
            const char *name;
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0u;
            name = os2_string(process, args[1], 256u);
            if (!name || !*name) { process->pm_last_error = 0x1015u; return 0u; }
            for (unsigned i = 0; i < process->pm_class_count; ++i) {
                if (strcmp(process->pm_classes[i].name, name) != 0) continue;
                output = os2_memory(process, args[2], 12u);
                if (!output) { process->pm_last_error = 0x1208u; return 0u; }
                os2_put32(output, process->pm_classes[i].style);
                os2_put32(output + 4u, process->pm_classes[i].procedure);
                os2_put32(output + 8u, process->pm_classes[i].extra);
                return 1u;
            }
            process->pm_last_error = 0x1017u; /* PMERR_ATOM_NAME_NOT_FOUND */
            return 0u;
        }
        case 926: { /* WinRegisterClass: a private class can replace itself. */
            const char *name;
            unsigned i;
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0u;
            name = os2_string(process, args[1], 256u);
            if (!name || !*name) { process->pm_last_error = 0x1015u; return 0u; }
            if (args[3] & 0x10u) { /* Public classes require the OS/2 shell. */
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 public window class");
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 0u;
            }
            for (i = 0; i < process->pm_class_count; ++i)
                if (strcmp(process->pm_classes[i].name, name) == 0) break;
            if (i == OS2_PM_CLASS_LIMIT) { process->pm_last_error = 0x1003u; return 0u; }
            if (i == process->pm_class_count) {
                memcpy(process->pm_classes[i].name, name, strlen(name) + 1u);
                ++process->pm_class_count;
            }
            process->pm_classes[i].procedure = args[2];
            process->pm_classes[i].style = args[3];
            process->pm_classes[i].extra = args[4];
            return 1u;
        }
        case 117: { /* Missing key in the intentionally empty virtual profile. */
            const char *application = args[1] ? os2_string(process, args[1], 256u) : NULL;
            const char *key = args[2] ? os2_string(process, args[2], 256u) : NULL;
            if ((args[1] && !application) || (args[2] && !key) || !os2_memory(process, args[4], 4u)) {
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 0;
            }
            if (!xxemul_os2_empty_profile_query(args[0], application != NULL, key != NULL, &process->pm_last_error)) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 profile handle or enumeration");
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            return 0;
        }
        case 753: { /* WinGetLastError consumes this thread's last PM error. */
            uint32_t result;
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0;
            result = process->pm_last_error;
            process->pm_last_error = 0;
            return result;
        }
        case 425: return os2_flat_to_selector(process, status);
        case 344: { /* DosSubSetMem: backing pages are eagerly allocated. */
            const os2_block *block = NULL;
            for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i)
                if (process->blocks[i].size && process->blocks[i].base == args[0]) { block = &process->blocks[i]; break; }
            if (!block) return OS2_INVALID_ADDRESS;
            return xxemul_os2_suballoc_set(&process->suballoc, args[0], block->size, args[1], args[2]);
        }
        case 345: {
            uint32_t address = 0;
            unsigned result;
            output = os2_memory(process, args[1], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            result = xxemul_os2_suballoc_alloc(&process->suballoc, args[0], args[2], &address);
            if (result == OS2_OK) os2_put32(output, address);
            return result;
        }
        case 346: return xxemul_os2_suballoc_free(&process->suballoc, args[0], args[1], args[2]);
        case 347: return xxemul_os2_suballoc_unset(&process->suballoc, args[0]);
        case 716: /* WinCreateMsgQueue: only the documented default size. */
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE || process->pm_queue_handle) return 0u;
            if (args[1]) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 WinCreateMsgQueue nondefault queue size");
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 0u;
            }
            if (++process->pm_queue_generation > 0xffffu) process->pm_queue_generation = 1u;
            process->pm_queue_handle = OS2_PM_QUEUE_BASE | process->pm_queue_generation;
            return process->pm_queue_handle;
        case 726: /* Only the creating thread owns this message queue. */
            if (!process->pm_queue_handle || args[0] != process->pm_queue_handle) return 0u;
            process->pm_queue_handle = 0u;
            return 1u;
        case 763: /* WinInitialize: one anchor for the current emulated thread. */
            if (args[0] || process->pm_anchor_active) return 0u;
            process->pm_anchor_active = 1;
            return OS2_PM_ANCHOR_HANDLE;
        case 888: /* WinTerminate: release only this thread's valid anchor. */
            if (args[0] != OS2_PM_ANCHOR_HANDLE || !process->pm_anchor_active || process->pm_queue_handle) return 0u;
            process->pm_anchor_active = 0;
            return 1u;
        case 454: { /* The documented 32-DWORD OS/2 per-thread area. */
            uint32_t mask, index, count = args[0];
            if (!count || count > 8u) return OS2_INVALID_PARAMETER;
            output = os2_memory(process, args[1], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            mask = (UINT32_C(1) << count) - 1u;
            for (index = 0; index <= 32u - count; ++index)
                if (!(process->tls_used & (mask << index))) break;
            if (index > 32u - count) return OS2_NOT_ENOUGH_MEMORY;
            process->tls_used |= mask << index;
            process->tls_lengths[index] = (uint8_t)count;
            memset(os2_memory(process, process->arena + OS2_TLS_OFFSET + index * 4u, count * 4u), 0, count * 4u);
            os2_put32(output, process->arena + OS2_TLS_OFFSET + index * 4u);
            return OS2_OK;
        }
        case 455: {
            uint32_t address = process->arena + OS2_TLS_OFFSET;
            uint32_t index, count;
            if (args[0] < address || args[0] - address >= 128u || ((args[0] - address) & 3u)) return OS2_INVALID_PARAMETER;
            index = (args[0] - address) / 4u;
            count = process->tls_lengths[index];
            if (!count) return OS2_INVALID_PARAMETER;
            process->tls_used &= ~(((UINT32_C(1) << count) - 1u) << index);
            process->tls_lengths[index] = 0u;
            return OS2_OK;
        }
        case 324: case 325: case 326: case 327: case 328: case 329: case 330:
        case 331: case 332: case 333: case 334: case 335: case 336:
            return os2_semaphore(process, ordinal, args, status);
        case 6: /* NLS DosQueryDBCSEnv: configured single-byte OEM code page. */
            if (args[0] < 2u) return OS2_BUFFER_OVERFLOW;
            output = os2_memory(process, args[2], args[0]);
            if (!output || !os2_memory(process, args[1], 8u)) return OS2_INVALID_ADDRESS;
            memset(output, 0, args[0]);
            return OS2_OK;
        case 7: { /* Default virtual CP437; see xxemul_os2_country.h. */
            const uint8_t *country = os2_memory(process, args[1], 8u);
            uint8_t mapping[256];
            if (!country) return OS2_INVALID_ADDRESS;
            output = os2_memory(process, args[2], args[0]);
            if (!output) return OS2_INVALID_ADDRESS;
            if ((os2_get32(country) != 0u && os2_get32(country) != 1u) ||
                (os2_get32(country + 4u) != 0u && os2_get32(country + 4u) != 437u)) goto unsupported_mapcase;
            xxemul_os2_country_virtual_cp437(mapping);
            for (uint32_t i = 0; i < args[0]; ++i)
                output[i] = mapping[output[i]];
            return OS2_OK;
        unsupported_mapcase:
            snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DosMapCase country or code page");
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return OS2_INVALID_FUNCTION;
        }
        case 209: return os2_file_limit(process, args[0]);
        case 212: /* No popup delivery for console processes. */
        case 232: /* One guest thread only. */
        case 233: return OS2_OK;
        case 223: {
            char path[4096];
            xx_io_device *io;
            unsigned rc = os2_file_path(process, args[0], path, sizeof(path), 0);
            if (rc != OS2_OK) return rc;
            io = xx_io_file_open(path, "rb");
            if (!io) return OS2_ACCESS_DENIED;
            rc = os2_query_file(process, io, args[1], args[2], args[3]);
            xx_io_close(io);
            return rc;
        }
        case 224:
            file = os2_handle(process, args[0]);
            if (!file) return OS2_INVALID_HANDLE;
            output = os2_memory(process, args[1], 4u);
            other = os2_memory(process, args[2], 4u);
            if (!output || !other) return OS2_INVALID_ADDRESS;
            os2_put32(output, file->io ? 0u : 1u);
            os2_put32(other, file->io ? 0u : 0x80u);
            return OS2_OK;
        case 227: return os2_scan_environment(process, args[0], args[1]);
        case 229:
            process->elapsed_ms += args[0];
            return OS2_OK;
        case 230: return os2_datetime(process, args[0]);
        case 231: { /* DosDevConfig: IBM OS/2 2.0 Control Program Reference. */
            /* The virtual machine exposes no physical printers, serial ports,
             * or diskette drives; its x86 model has an FPU and color display. */
            static const uint8_t device_info[] = {0, 0, 0, 1, 0, 0xfc, 1};
            if (args[1] >= sizeof(device_info)) return OS2_INVALID_PARAMETER;
            output = os2_memory(process, args[0], 1u);
            if (!output) return OS2_INVALID_ADDRESS;
            *output = device_info[args[1]];
            return OS2_OK;
        }
        case 378: /* PM applications cannot acquire signal-exception focus. */
            if ((process->module_flags & 0x300u) == 0x300u) return OS2_INVALID_PROCID;
            if (args[0] > 1u) return OS2_INVALID_FUNCTION;
            output = os2_memory(process, args[1], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            if (args[0]) {
                if (process->signal_focus_count == UINT32_MAX) return OS2_NESTING_TOO_DEEP;
                ++process->signal_focus_count;
            } else {
                if (!process->signal_focus_count) return OS2_ALREADY_RESET;
                --process->signal_focus_count;
            }
            /* Focus ownership is tracked for the single guest process. Host
             * Ctrl-C / Ctrl-Break signal-to-guest delivery is not implemented. */
            os2_put32(output, process->signal_focus_count);
            return OS2_OK;
        case 234:
            process->exit_code = (int)args[1];
            *status = XXEMUL_STATUS_HALTED;
            return OS2_OK;
        case 296: { /* DosExitList management; EXLST_EXIT is dispatched below. */
            unsigned action = args[0] & 0xffu;
            if (args[0] & 0xffff0000u) return OS2_INVALID_DATA;
            if (action == 1u) {
                if (!args[1] || !os2_memory(process, args[1], 1u)) return OS2_INVALID_DATA;
                if (process->exit_handler_count == 64u) return OS2_NOT_ENOUGH_MEMORY;
                process->exit_handlers[process->exit_handler_count].address = args[1];
                process->exit_handlers[process->exit_handler_count++].order = (uint8_t)(args[0] >> 8u);
                return OS2_OK;
            }
            if (args[0] != 2u) return OS2_INVALID_FUNCTION;
            for (unsigned i = process->exit_handler_count; i > 0u; --i) {
                if (process->exit_handlers[i - 1u].address == args[1]) {
                    --process->exit_handler_count;
                    memmove(&process->exit_handlers[i - 1u], &process->exit_handlers[i],
                            (process->exit_handler_count - (i - 1u)) * sizeof(process->exit_handlers[0]));
                    return OS2_OK;
                }
            }
            return OS2_INVALID_DATA;
        }
        case 254:
            file = os2_handle(process, args[0]);
            if (!file) return OS2_INVALID_HANDLE;
            return !file->io || xx_io_seek64(file->io, 0, SEEK_CUR) == 0 ? OS2_OK : OS2_WRITE_FAULT;
        case 256: {
            int64_t cursor;
            file = os2_handle(process, args[0]);
            if (!file || !file->io) return OS2_INVALID_HANDLE;
            output = os2_memory(process, args[3], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            if (args[2] > 2u) return OS2_INVALID_PARAMETER;
            cursor = args[2] == 0u ? 0 : args[2] == 1u ? xx_io_tell(file->io) : xx_io_size(file->io);
            if (cursor < 0 || cursor > UINT32_MAX) return OS2_INVALID_FUNCTION;
            cursor += (int32_t)args[1];
            if (cursor < 0 || cursor > UINT32_MAX || xx_io_seek64(file->io, cursor, SEEK_SET) != 0) return OS2_INVALID_FUNCTION;
            os2_put32(output, (uint32_t)cursor);
            return OS2_OK;
        }
        case 257: return os2_close(process, args[0]);
        case 260: return os2_dup(process, args[0], args[1]);
        case 272:
            file = os2_handle(process, args[0]);
            if (!file || !file->io) return OS2_INVALID_HANDLE;
            if (file->access == 0u) return OS2_ACCESS_DENIED;
            return xx_io_resize(file->io, args[1]) == 0 ? OS2_OK : OS2_WRITE_FAULT;
        case 273: return os2_open(process, args);
        case 274:
            if (args[0] != 0u && args[0] != 3u) return OS2_INVALID_DRIVE;
            other = os2_memory(process, args[2], 4u);
            if (!other) return OS2_INVALID_ADDRESS;
            if (!os2_get32(other)) {
                os2_put32(other, 1u);
                return OS2_BUFFER_OVERFLOW;
            }
            output = os2_memory(process, args[1], 1u);
            if (!output) return OS2_INVALID_ADDRESS;
            *output = 0u;
            os2_put32(other, 0u);
            return OS2_OK;
        case 275:
            output = os2_memory(process, args[0], 4u);
            other = os2_memory(process, args[1], 4u);
            if (!output || !other) return OS2_INVALID_ADDRESS;
            os2_put32(output, 3u);
            os2_put32(other, 4u);
            return OS2_OK;
        case 276:
            file = os2_handle(process, args[0]);
            if (!file) return OS2_INVALID_HANDLE;
            output = os2_memory(process, args[1], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            os2_put32(output, file->access);
            return OS2_OK;
        case 279:
            file = os2_handle(process, args[0]);
            if (!file || !file->io) return OS2_INVALID_HANDLE;
            return os2_query_file(process, file->io, args[1], args[2], args[3]);
        case 281: return os2_transfer(process, args, 0, status);
        case 282: return os2_transfer(process, args, 1, status);
        case 291: {
            uint32_t count = args[0] >= 8u ? 8u : 4u;
            if (args[0] < 4u) return OS2_BUFFER_OVERFLOW;
            output = os2_memory(process, args[1], count);
            other = os2_memory(process, args[2], 4u);
            if (!output || !other) return OS2_INVALID_ADDRESS;
            os2_put32(output, 437u);
            if (count > 4u) os2_put32(output + 4u, 437u);
            os2_put32(other, count);
            return OS2_OK;
        }
        case 299: return os2_allocate(process, args);
        case 304:
        case 305:
        case 306: return os2_memory_info(process, ordinal, args);
        case 312:
            output = args[0] ? os2_memory(process, args[0], 4u) : NULL;
            other = args[1] ? os2_memory(process, args[1], 4u) : NULL;
            if ((args[0] && !output) || (args[1] && !other)) return OS2_INVALID_ADDRESS;
            if (output) os2_put32(output, process->arena + OS2_TIB_OFFSET);
            if (other) os2_put32(other, process->arena + OS2_PIB_OFFSET);
            return OS2_OK;
        case 319: {
            const char *name = os2_string(process, args[0], OS2_PATH_MAX);
            output = os2_memory(process, args[1], 4u);
            if (!name || !output) return OS2_INVALID_ADDRESS;
            if (os2_equal(name, "DOSCALLS") || os2_equal(name, "DOSCALLS.DLL")) os2_put32(output, OS2_DOSCALLS_HANDLE);
            else if (os2_equal(name, "NLS") || os2_equal(name, "NLS.DLL")) os2_put32(output, OS2_NLS_HANDLE);
            else if (os2_equal(name, process->module_path) || os2_equal(name, process->module_path + 3u)) os2_put32(output, OS2_MODULE_HANDLE);
            else return OS2_MODULE_NOT_FOUND;
            return OS2_OK;
        }
        case 320: {
            const char *name = args[0] == OS2_MODULE_HANDLE ? process->module_path : args[0] == OS2_DOSCALLS_HANDLE ? "C:\\OS2\\DLL\\DOSCALLS.DLL" :
                               args[0] == OS2_NLS_HANDLE ? "C:\\OS2\\DLL\\NLS.DLL" : NULL;
            size_t length;
            if (!name) return OS2_INVALID_HANDLE;
            length = strlen(name) + 1u;
            if (length > args[1]) return OS2_BUFFER_OVERFLOW;
            output = os2_memory(process, args[2], length);
            if (!output) return OS2_INVALID_ADDRESS;
            memcpy(output, name, length);
            return OS2_OK;
        }
        case 321: {
            const char *module = args[0] == OS2_DOSCALLS_HANDLE ? "DOSCALLS" : args[0] == OS2_NLS_HANDLE ? "NLS" : NULL;
            const char *name = args[1] == 0u ? os2_string(process, args[2], 256u) : NULL;
            uint32_t target;
            if (!module) return args[0] == OS2_MODULE_HANDLE ? OS2_PROCEDURE_NOT_FOUND : OS2_INVALID_HANDLE;
            output = os2_memory(process, args[3], 4u);
            if (!output || (args[1] == 0u && !name)) return OS2_INVALID_ADDRESS;
            if (args[1] > UINT16_MAX || !os2_lookup_api(module, name, (uint16_t)args[1])) return OS2_PROCEDURE_NOT_FOUND;
            if (xxemul_os2_import(process->emulator, module, name, (uint16_t)args[1], &target) != XXEMUL_STATUS_OK) return OS2_NOT_ENOUGH_MEMORY;
            os2_put32(output, target);
            return OS2_OK;
        }
        case 348: return os2_query_system(process, args);
        case 354:
        case 355:
            output = os2_memory(process, args[0], 8u);
            if (!output) return OS2_INVALID_ADDRESS;
            other = os2_memory(process, process->arena + OS2_TIB_OFFSET, 4u);
            if (ordinal == 354u) {
                os2_put32(output, os2_get32(other));
                os2_put32(other, args[0]);
            } else {
                if (os2_get32(other) != args[0]) return OS2_INVALID_PARAMETER;
                os2_put32(other, os2_get32(output));
            }
            return OS2_OK;
        case 382: {
            int32_t change;
            int64_t target;
            uint32_t original = process->handle_limit;
            unsigned rc;
            output = os2_memory(process, args[0], 4u);
            other = os2_memory(process, args[1], 4u);
            if (!output || !other) return OS2_INVALID_ADDRESS;
            change = (int32_t)os2_get32(output);
            target = (int64_t)original + change;
            if (target < 3) target = 3;
            if (target > OS2_HANDLE_COUNT) target = OS2_HANDLE_COUNT;
            rc = os2_file_limit(process, (uint32_t)target);
            if (rc != OS2_OK) return rc;
            os2_put32(output, process->handle_limit - original);
            os2_put32(other, process->handle_limit);
            return OS2_OK;
        }
    }
    return OS2_INVALID_FUNCTION;
}

static const os2_imported *os2_find_thunk(const xxemul_os2 *process, uint64_t address)
{
    uint32_t start = process->arena + OS2_THUNK_OFFSET;
    uint64_t offset;
    if (address < start) return NULL;
    offset = address - start;
    if (offset >= process->import_count * OS2_THUNK_STRIDE || offset % OS2_THUNK_STRIDE != 0u) return NULL;
    return process->imports + offset / OS2_THUNK_STRIDE;
}

/* Translate an OS/2 far pointer without changing the guest's data segment. */
static uint8_t *os2_far_memory(xxemul_os2 *process, uint16_t selector, uint16_t offset, size_t size, int write)
{
    xxemul *emu = process->emulator;
    xxemul_x86_segment_cache saved = emu->dos_segments[XXEMUL_X86_DS], segment;
    uint16_t saved_selector = emu->x86.segment[XXEMUL_X86_DS];
    xxemul_status rc = xxemul_x86_load_segment(emu, XXEMUL_X86_DS, selector);
    segment = emu->dos_segments[XXEMUL_X86_DS];
    emu->dos_segments[XXEMUL_X86_DS] = saved;
    emu->x86.segment[XXEMUL_X86_DS] = saved_selector;
    if (rc != XXEMUL_STATUS_OK || !(selector & ~3u) || !(segment.access & 0x80u) ||
        (write && ((segment.access & 8u) || !(segment.access & 2u))) ||
        (segment.access & 0x0cu) == 0x04u || offset > segment.limit ||
        (size && size - 1u > (size_t)(segment.limit - offset)) ||
        (uint64_t)segment.base + offset + size > UINT32_MAX + UINT64_C(1)) return NULL;
    return os2_memory(process, segment.base + offset, size);
}

static int os2_is_16bit_api(const os2_api *api)
{
    return api == &os2_kbd16_apis[0] || api == &os2_kbd16_apis[1] || api == &os2_kbd16_apis[2] || api == &os2_vio16_apis[0];
}

/* A 16:16 far Pascal call has IP, CS, then rightmost-first 16-bit
 * arguments. Both APIs below have two words and one far pointer (8 bytes).
 * Validate the entire frame and return selector before consuming input. */
static xxemul_status os2_dispatch_16bit(xxemul_os2 *process, const os2_imported *thunk, xxemul_step_info *info)
{
    xxemul *emu = process->emulator;
    xxemul_x86_segment_cache ss = emu->dos_segments[XXEMUL_X86_SS];
    xxemul_x86_segment_cache old_cs = emu->dos_segments[XXEMUL_X86_CS], return_cs;
    uint16_t old_selector = emu->x86.segment[XXEMUL_X86_CS];
    xxemul_mode old_mode = emu->mode;
    uint32_t sp = (uint32_t)emu->x86.gpr[XXEMUL_X86_RSP];
    uint64_t linear, next_linear;
    const uint8_t *frame;
    uint8_t *data = NULL;
    uint16_t ip, cs, handle, value, off, selector, result = OS2_OK;
    unsigned frame_size = thunk->api == &os2_kbd16_apis[1] || thunk->api == &os2_kbd16_apis[2] ? 10u : 12u;
    xxemul_status rc;
    if (!ss.valid || !(ss.access & 0x80u) || (ss.access & 0x0cu) == 0x04u) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!(ss.flags & 4u)) sp &= 0xffffu;
    if (sp > ss.limit || frame_size - 1u > ss.limit - sp ||
        (!(ss.flags & 4u) && sp > 0x10000u - frame_size) ||
        xxemul_x86_linear_address(emu, XXEMUL_X86_SS, sp, &linear) != XXEMUL_STATUS_OK || linear > UINT32_MAX)
        return XXEMUL_STATUS_ADDRESS_FAULT;
    frame = os2_memory(process, (uint32_t)linear, frame_size);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    ip = (uint16_t)(frame[0] | ((uint16_t)frame[1] << 8u));
    cs = (uint16_t)(frame[2] | ((uint16_t)frame[3] << 8u));
    handle = (uint16_t)(frame[4] | ((uint16_t)frame[5] << 8u));
    value = frame_size == 10u ? 0u : (uint16_t)(frame[6] | ((uint16_t)frame[7] << 8u));
    off = (uint16_t)(frame[frame_size - 4u] | ((uint16_t)frame[frame_size - 3u] << 8u));
    selector = (uint16_t)(frame[frame_size - 2u] | ((uint16_t)frame[frame_size - 1u] << 8u));
    rc = xxemul_x86_load_segment(emu, XXEMUL_X86_CS, cs);
    return_cs = emu->dos_segments[XXEMUL_X86_CS];
    emu->dos_segments[XXEMUL_X86_CS] = old_cs;
    emu->x86.segment[XXEMUL_X86_CS] = old_selector;
    emu->mode = old_mode;
    if (rc != XXEMUL_STATUS_OK || ip > return_cs.limit) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (thunk->api == &os2_kbd16_apis[1]) {
        if (handle) result = 439u;
        else if (!(data = os2_far_memory(process, selector, off, 10u, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else if ((data[0] | ((uint16_t)data[1] << 8u)) != 10u) result = 376u;
        else { memset(data + 2u, 0, 8u); data[2] = (uint8_t)process->kbd_mask; data[3] = (uint8_t)(process->kbd_mask >> 8u); data[4] = '\r'; }
    } else if (thunk->api == &os2_kbd16_apis[2]) {
        uint16_t mask;
        if (handle) result = 439u;
        else if (!(data = os2_far_memory(process, selector, off, 10u, 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else if ((data[0] | ((uint16_t)data[1] << 8u)) != 10u) result = 376u;
        else {
            mask = (uint16_t)(data[2] | ((uint16_t)data[3] << 8u));
            if ((mask & 3u) == 3u) result = 377u;
            else if ((mask & 12u) == 12u) result = 378u;
            else if (mask & ~0x000bu) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 KbdSetStatus binary, shift or NLS mode");
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            } else {
                if (mask & 3u) process->kbd_mask = (uint16_t)((process->kbd_mask & ~3u) | (mask & 3u));
                if (mask & 8u) process->kbd_mask = (uint16_t)((process->kbd_mask & ~12u) | 8u);
            }
        }
    } else if (thunk->api == &os2_kbd16_apis[0]) {
        if (handle) result = 439u; /* ERROR_KBD_INVALID_HANDLE */
        else if (value > 1u) result = 375u; /* ERROR_KBD_INVALID_IOWAIT */
        else if (!(data = os2_far_memory(process, selector, off, 10u, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else if (!emu->key_count && !value) return XXEMUL_STATUS_INPUT_REQUIRED;
        else {
            memset(data, 0, 10u);
            if (emu->key_count) {
                uint16_t key = emu->key_queue[emu->key_head];
                data[0] = (uint8_t)key; data[1] = (uint8_t)(key >> 8u); data[2] = 0x40u;
                if ((data[0] == 0u || data[0] == 0xe0u) && data[1]) data[2] |= 0x02u;
                os2_put32(data + 6u, (uint32_t)process->elapsed_ms);
                emu->key_head = (uint8_t)((emu->key_head + 1u) % (sizeof(emu->key_queue) / sizeof(emu->key_queue[0])));
                --emu->key_count;
            }
        }
    } else {
        if (handle) result = 436u; /* ERROR_VIO_INVALID_HANDLE */
        else if (value && !(data = os2_far_memory(process, selector, off, value, 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else if (value && !xxemul_emit_output(emu, 1, data, value) &&
                 fwrite(data, 1u, value, stdout) != value) result = OS2_WRITE_FAULT;
    }
    rc = xxemul_x86_load_segment(emu, XXEMUL_X86_CS, cs);
    if (rc != XXEMUL_STATUS_OK) return rc;
    emu->x86.ip = ip;
    if (ss.flags & 4u) emu->x86.gpr[XXEMUL_X86_RSP] = sp + frame_size;
    else emu->x86.gpr[XXEMUL_X86_RSP] = (emu->x86.gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | ((sp + frame_size) & 0xffffu);
    emu->x86.gpr[XXEMUL_X86_RAX] = (emu->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | result;
    if (info) {
        info->size = 1u;
        if (xxemul_get_current_address(emu, &next_linear) == XXEMUL_STATUS_OK) info->next_address = next_linear;
    }
    return XXEMUL_STATUS_OK;
}

/* A normal 32-bit process exit runs callbacks in ascending order, with the
 * newest registration first when orders tie. Segmented callback transitions
 * need a selector switch, so stop explicitly rather than calling incorrectly. */
static xxemul_status os2_next_exit_handler(xxemul_os2 *process, xxemul_step_info *info)
{
    xxemul *emulator = process->emulator;
    uint64_t cs_base, ss_base;
    uint8_t *frame;
    unsigned best = 0;
    if (!process->exit_handler_count) return XXEMUL_STATUS_HALTED;
    if (xxemul_x86_get_segment_base(emulator, XXEMUL_X86_CS, &cs_base) != XXEMUL_STATUS_OK ||
        xxemul_x86_get_segment_base(emulator, XXEMUL_X86_SS, &ss_base) != XXEMUL_STATUS_OK || cs_base || ss_base ||
        (emulator->x86_segmented &&
         (!(emulator->dos_segments[XXEMUL_X86_CS].flags & 4u) || !(emulator->dos_segments[XXEMUL_X86_SS].flags & 4u)))) {
        snprintf(process->error, sizeof(process->error), "Unsupported OS/2 segmented exit-list callback");
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    frame = os2_memory(process, process->stack_top - 8u, 8u);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 1u; i < process->exit_handler_count; ++i)
        if (process->exit_handlers[i].order <= process->exit_handlers[best].order) best = i;
    emulator->x86.ip = process->exit_handlers[best].address;
    --process->exit_handler_count;
    memmove(&process->exit_handlers[best], &process->exit_handlers[best + 1u],
            (process->exit_handler_count - best) * sizeof(process->exit_handlers[0]));
    os2_put32(frame, process->arena); /* Unexpected RET is diagnosed at the sentinel. */
    os2_put32(frame + 4u, 0u);       /* TC_EXIT: normal process termination. */
    emulator->x86.gpr[XXEMUL_X86_RSP] = process->stack_top - 8u;
    if (info) info->next_address = emulator->x86.ip;
    return XXEMUL_STATUS_OK;
}

int xxemul_os2_try_step(xxemul_os2 *process, xxemul_step_info *info, xxemul_status *status)
{
    xxemul *emulator = process->emulator;
    uint64_t ip = 0, stack_linear = 0, next_linear = 0;
    const os2_imported *thunk;
    uint32_t sp, return_ip, arguments[16], result;
    const uint8_t *stack;

    if (xxemul_get_current_address(emulator, &ip) != XXEMUL_STATUS_OK) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    if (!process->started) {
        snprintf(process->error, sizeof(process->error), "Start the OS/2 process before execution");
        *status = XXEMUL_STATUS_INVALID_ARGUMENT;
        return 1;
    }
    process->executed = 1;
    if (ip == process->arena) {
        if (process->terminating) {
            snprintf(process->error, sizeof(process->error), "OS/2 exit-list callback returned without EXLST_EXIT");
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        process->exit_code = (int)(uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
        process->terminating = 1;
        *status = os2_next_exit_handler(process, info);
        if (info) {
            info->address = ip;
            if (*status != XXEMUL_STATUS_OK) info->next_address = ip;
        }
        return 1;
    }
    thunk = os2_find_thunk(process, ip);
    if (!thunk) return 0;
    if (info) info->address = info->next_address = ip;
    if (thunk->api && os2_is_16bit_api(thunk->api) && emulator->x86_segmented &&
        emulator->dos_segments[XXEMUL_X86_CS].valid && !(emulator->dos_segments[XXEMUL_X86_CS].flags & 4u)) {
        *status = os2_dispatch_16bit(process, thunk, info);
        return 1;
    }
    if (thunk->api && os2_is_16bit_api(thunk->api)) {
        snprintf(process->error, sizeof(process->error), "OS/2 16-bit import %s requires a far 16-bit call", thunk->label);
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    if (emulator->x86_segmented &&
        (!emulator->dos_segments[XXEMUL_X86_CS].valid ||
         !(emulator->dos_segments[XXEMUL_X86_CS].flags & 4u) ||
         !emulator->dos_segments[XXEMUL_X86_SS].valid ||
         !(emulator->dos_segments[XXEMUL_X86_SS].flags & 4u))) {
        snprintf(process->error, sizeof(process->error), "Unsupported 16-bit OS/2 import %s", thunk->label);
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    if (!thunk->api) {
        snprintf(process->error, sizeof(process->error), "Unsupported OS/2 import %s", thunk->label);
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    if (thunk->api->arguments > sizeof(arguments) / sizeof(arguments[0])) {
        snprintf(process->error, sizeof(process->error), "Unsupported OS/2 import argument count for %s", thunk->label);
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    sp = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP];
    if (emulator->x86_segmented) {
        const xxemul_x86_segment_cache *ss = &emulator->dos_segments[XXEMUL_X86_SS];
        uint64_t upper = ss->limit, bytes = (thunk->api->arguments + 1u) * 4u;
        if ((ss->access & 0x1cu) == 0x14u) {
            if (sp <= upper) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 1; }
            upper = UINT32_MAX;
        }
        if (sp > upper || bytes - 1u > upper - sp) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 1; }
    }
    if (xxemul_x86_linear_address(emulator, XXEMUL_X86_SS, sp, &stack_linear) != XXEMUL_STATUS_OK || stack_linear > UINT32_MAX) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    stack = os2_memory(process, (uint32_t)stack_linear, (thunk->api->arguments + 1u) * 4u);
    if (!stack || sp > UINT32_MAX - 4u) {
        *status = XXEMUL_STATUS_ADDRESS_FAULT;
        return 1;
    }
    return_ip = os2_get32(stack);
    for (unsigned i = 0; i < thunk->api->arguments; ++i) arguments[i] = os2_get32(stack + (i + 1u) * 4u);
    if (thunk->api->ordinal == 296u && arguments[0] == 3u && process->terminating) {
        *status = os2_next_exit_handler(process, info);
        return 1;
    }
    *status = XXEMUL_STATUS_OK;
    result = os2_api_call(process, thunk->api->ordinal, arguments, status);
    if (*status == XXEMUL_STATUS_HALTED && thunk->api->ordinal == 234u && process->exit_handler_count) {
        process->terminating = 1;
        *status = os2_next_exit_handler(process, info);
        return 1;
    }
    if (*status != XXEMUL_STATUS_INPUT_REQUIRED && *status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) {
        /* OS/2 _System is caller-cleanup, like cdecl. */
        emulator->x86.gpr[XXEMUL_X86_RSP] = sp + 4u;
        emulator->x86.gpr[XXEMUL_X86_RAX] = result;
        if (*status != XXEMUL_STATUS_HALTED) emulator->x86.ip = return_ip;
        if (info) {
            info->size = 1u;
            if (xxemul_get_current_address(emulator, &next_linear) == XXEMUL_STATUS_OK) info->next_address = next_linear;
        }
    }
    return 1;
}

uint32_t xxemul_os2_tib(const xxemul_os2 *process) { return process->arena + OS2_TIB_OFFSET; }
int xxemul_os2_exit_code(const xxemul_os2 *process) { return process->exit_code; }
const char *xxemul_os2_error(const xxemul_os2 *process) { return process->error[0] ? process->error : NULL; }

const char *xxemul_os2_symbol(const xxemul_os2 *process, uint64_t address)
{
    const os2_imported *thunk = os2_find_thunk(process, address);
    if (address == process->arena) return "OS/2 process return";
    return thunk ? thunk->label : NULL;
}

xxemul_status xxemul_os2_set_environment(xxemul_os2 *process, const char *name, const char *value)
{
    size_t name_length = strlen(name), value_length = strlen(value);
    size_t capacity = OS2_HEAP_OFFSET - OS2_ENV_OFFSET - process->module_length - process->command_length;
    uint8_t *table = os2_memory(process, process->arena + OS2_ENV_OFFSET, capacity);
    size_t end = 0u, previous = SIZE_MAX, previous_length = 0u;
    if (!process->started || process->executed || name_length > capacity - 3u || value_length > capacity - 3u - name_length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    while (end < capacity && table[end]) {
        const uint8_t *terminator = (const uint8_t *)memchr(table + end, 0, capacity - end);
        size_t length;
        if (!terminator) return XXEMUL_STATUS_INVALID_ARGUMENT;
        length = (size_t)(terminator - (table + end));
        if (length > name_length && table[end + name_length] == '=' && os2_equal_n((const char *)table + end, name, name_length)) {
            previous = end;
            previous_length = length + 1u;
        }
        end += length + 1u;
    }
    if (end == capacity || name_length + value_length + 3u > capacity - end + previous_length) return XXEMUL_STATUS_OUT_OF_MEMORY;
    if (previous != SIZE_MAX) {
        memmove(table + previous, table + previous + previous_length, end - previous - previous_length + 1u);
        end -= previous_length;
    }
    memcpy(table + end, name, name_length);
    table[end + name_length] = '=';
    memcpy(table + end + name_length + 1u, value, value_length + 1u);
    os2_publish_parameters(process, end + name_length + value_length + 2u);
    return XXEMUL_STATUS_OK;
}
