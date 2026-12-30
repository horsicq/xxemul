/* SPDX-License-Identifier: MIT */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul_os2.h"
#include <xxemul/xxemul_audio.h>
#include "xxemul_os2_country.h"
#include "xxemul_os2_suballoc.h"
#include "xxemul_os2_profile.h"
#include "xxemul_os2_module_file.h"
#include "xxemul_os2_lx_module.h"
#include "xxemul_os2_vio_ansi.h"
#include "../../xxemul_internal.h"
#include "../xxemul_host_path.h"
#include "../xxemul_fat.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#include <sys/utime.h>
#else
#include <utime.h>
#endif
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
#define OS2_QUEUE_MODULE 4u
#define OS2_SESSION_MODULE 5u
#define OS2_CHILD_LIMIT 8u
#define OS2_QUEUE_COUNT 16u
#define OS2_QUEUE_LIMIT 128u
#define OS2_QUEUE_BASE UINT32_C(0x51550000)
#define OS2_HANDLE_COUNT 64u
#define OS2_PATH_MAX 260u
#define OS2_LOCK_COUNT 128u
#define OS2_MUTEX_COUNT 64u
#define OS2_THREAD_LIMIT 32u
#define OS2_MUX_LIMIT 16u
#define OS2_MUX_BASE UINT32_C(0x4d580000)
#define OS2_THREAD_PENDING UINT32_MAX
#define OS2_MUTEX_HANDLE_BASE UINT32_C(0x4d000000)
#define OS2_EVENT_HANDLE_BASE UINT32_C(0x45000000)
#define OS2_PM_ANCHOR_HANDLE UINT32_C(0x504d0001)
#define OS2_PM_QUEUE_BASE UINT32_C(0x514d0000)
#define OS2_PM_CLASS_LIMIT 64u
#define OS2_GUEST_DLL_LIMIT 16u
#define OS2_GUEST_DLL_HANDLE_BASE UINT32_C(0x444c0000)
#define OS2_FIND_COUNT 32u
#define OS2_FIND_BASE UINT32_C(0x46000000)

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
    {209, 1, "DosSetMaxFH"}, {212, 1, "DosError"}, {219, 5, "DosSetPathInfo"}, {220, 1, "DosSetDefaultDisk"},
    {223, 4, "DosQueryPathInfo"}, {224, 3, "DosQueryHType"},
    {225, 1, "DosQueryVerify"}, {227, 2, "DosScanEnv"}, {228, 5, "DosSearchPath"},
    {229, 1, "DosSleep"}, {230, 1, "DosGetDateTime"}, {231, 2, "DosDevConfig"}, {232, 0, "DosEnterCritSec"},
    {233, 0, "DosExitCritSec"}, {234, 2, "DosExit"}, {236, 4, "DosSetPriority"}, {237, 1, "DosResumeThread"},
    {238, 1, "DosSuspendThread"}, {239, 3, "DosCreatePipe"}, {254, 1, "DosResetBuffer"}, {255, 1, "DosSetCurrentDir"},
    {256, 4, "DosSetFilePtr"},
    {257, 1, "DosClose"}, {258, 3, "DosCopy"}, {259, 1, "DosDelete"},
    {260, 2, "DosDupHandle"}, {263, 1, "DosFindClose"}, {264, 7, "DosFindFirst"}, {265, 4, "DosFindNext"}, {270, 2, "DosCreateDir"}, {271, 2, "DosMove"},
    {272, 2, "DosSetFileSize"}, {273, 8, "DosOpen"},
    {274, 3, "DosQueryCurrentDir"}, {275, 2, "DosQueryCurrentDisk"}, {276, 2, "DosQueryFHState"},
    {277, 5, "DosQueryFSAttach"},
    {279, 4, "DosQueryFileInfo"}, {280, 5, "DosWaitChild"}, {281, 4, "DosRead"}, {282, 4, "DosWrite"},
    {283, 7, "DosExecPgm"}, {284, 9, "DosDevIOCtl"}, {286, 2, "DosBeep"}, {291, 3, "DosQueryCp"}, {296, 2, "DosExitList"},
    {299, 3, "DosAllocMem"}, {300, 4, "DosAllocSharedMem"}, {301, 3, "DosGetNamedSharedMem"},
    {302, 2, "DosGetSharedMem"}, {304, 1, "DosFreeMem"}, {305, 3, "DosSetMem"}, {306, 3, "DosQueryMem"},
    {311, 5, "DosCreateThread"}, {312, 2, "DosGetInfoBlocks"}, {318, 4, "DosLoadModule"}, {319, 2, "DosQueryModuleHandle"}, {320, 3, "DosQueryModuleName"}, {321, 4, "DosQueryProcAddr"}, {322, 1, "DosFreeModule"},
    {323, 2, "DosQueryAppType"},
    {324, 4, "DosCreateEventSem"}, {325, 2, "DosOpenEventSem"}, {326, 1, "DosCloseEventSem"},
    {327, 2, "DosResetEventSem"}, {328, 1, "DosPostEventSem"}, {329, 2, "DosWaitEventSem"}, {330, 2, "DosQueryEventSem"},
    {331, 4, "DosCreateMutexSem"}, {332, 2, "DosOpenMutexSem"}, {333, 1, "DosCloseMutexSem"},
    {334, 2, "DosRequestMutexSem"}, {335, 1, "DosReleaseMutexSem"}, {336, 4, "DosQueryMutexSem"},
    {337, 5, "DosCreateMuxWaitSem"}, {338, 2, "DosOpenMuxWaitSem"}, {339, 1, "DosCloseMuxWaitSem"},
    {340, 3, "DosWaitMuxWaitSem"}, {341, 2, "DosAddMuxWaitSem"}, {342, 2, "DosDeleteMuxWaitSem"},
    {343, 4, "DosQueryMuxWaitSem"},
    {344, 3, "DosSubSetMem"}, {345, 3, "DosSubAllocMem"}, {346, 3, "DosSubFreeMem"}, {347, 1, "DosSubUnSetMem"},
    {348, 4, "DosQuerySysInfo"}, {349, 2, "DosWaitThread"}, {352, 4, "DosGetResource"}, {353, 1, "DosFreeResource"},
    {354, 1, "DosSetExceptionHandler"}, {355, 1, "DosUnsetExceptionHandler"}, {356, 1, "DosRaiseException"},
    {362, 1, "DosTmrQueryFreq"}, {363, 1, "DosTmrQueryTime"}, {428, 5, "DosSetFileLocks"},
    {572, 4, "DosQueryResourceSize"},
    {378, 2, "DosSetSignalExceptionFocus"}, {380, 1, "DosEnterMustComplete"}, {381, 1, "DosExitMustComplete"},
    {382, 2, "DosSetRelMaxFH"}, {425, 0, "DosFlatToSel"}, {454, 2, "DosAllocThreadLocalMemory"}, {455, 1, "DosFreeThreadLocalMemory"}
};
static const os2_api os2_start_session = {37, 3, "DosStartSession"};
static const os2_api os2_queue_apis[] = {
    {9, 8, "DosReadQueue"}, {10, 1, "DosPurgeQueue"}, {11, 1, "DosCloseQueue"}, {12, 2, "DosQueryQueue"},
    {13, 8, "DosPeekQueue"}, {14, 5, "DosWriteQueue"}, {15, 3, "DosOpenQueue"}, {16, 3, "DosCreateQueue"}
};

static const os2_api os2_nls_apis[] = {{6, 3, "DosQueryDBCSEnv"}, {7, 3, "DosMapCase"}};
static const os2_api os2_pm_apis[] = {
    {709, 3, "WinCopyAccelTable"}, {716, 2, "WinCreateMsgQueue"}, {723, 1, "WinDestroyAccelTable"}, {726, 1, "WinDestroyMsgQueue"}, {728, 1, "WinDestroyWindow"},
    {753, 1, "WinGetLastError"}, {763, 1, "WinInitialize"}, {772, 2, "WinIsWindow"}, {776, 3, "WinLoadAccelTable"}, {778, 3, "WinLoadMenu"},
    {798, 2, "WinQueryAccelTable"}, {837, 2, "WinQueryWindowPos"}, {850, 3, "WinSetAccelTable"}, {888, 1, "WinTerminate"}, {899, 2, "WinWindowFromID"},
    {908, 9, "WinCreateStdWindow"}, {920, 4, "WinSendMsg"},
    {925, 3, "WinQueryClassInfo"}, {926, 5, "WinRegisterClass"}
};
static const os2_api os2_sh_apis[] = {{117, 5, "PrfQueryProfileData"}};
static const os2_api os2_signal16_apis[] = {{14, 5, "Dos16SetSigHandler"}, {15, 4, "Dos16FlagProcess"}};
/* OS/2 16-bit VIO and keyboard APIs use far Pascal calls. */
static const os2_api os2_kbd16_apis[] = {{4, 3, "KbdCharIn"}, {10, 2, "KbdGetStatus"}, {11, 2, "KbdSetStatus"}};
static const os2_api os2_vio16_apis[] = {{19, 3, "VioWrtTTY"}, {21, 2, "VioGetMode"}, {9, 3, "VioGetCurPos"}, {24, 5, "VioReadCellStr"}, {7, 7, "VioScrollUp"}, {15, 3, "VioSetCurPos"}};

typedef struct os2_imported {
    const os2_api *api;
    char *label;
} os2_imported;

typedef struct os2_import_binding { uint32_t thunk, site, initial; } os2_import_binding;

typedef struct os2_message {
    uint32_t serial, request, size, data, priority;
} os2_message;

typedef struct os2_queue {
    char name[OS2_PATH_MAX];
    uint32_t references, count, serial, order, event;
    os2_message items[OS2_QUEUE_LIMIT];
} os2_queue;

typedef struct os2_pipe {
    unsigned closed[2];
    uint32_t capacity, used, head;
    uint8_t data[];
} os2_pipe;

typedef struct os2_file {
    os2_pipe *pipe;
    xx_io_device *io;
    unsigned references;
    unsigned access;
    int stream;
    int comm_port;         /* -1 = not a serial device; else 0-based COM index. */
    uint16_t comm_baud;    /* Last ASYNC_SETBAUDRATE value, echoed by the query. */
    uint8_t comm_line[4];  /* LINECONTROL: data bits, parity, stop bits, break. */
    uint8_t comm_dcb[11];  /* DCBINFO blob, round-tripped by set/query. */
    uint32_t comm_event_sem; /* Event-sem handle posted on serial RX (0 = none). */
    uint8_t comm_rx_idle;  /* Edge gate: post the sem once per empty->data transition. */
    char path[OS2_PATH_MAX];
} os2_file;

typedef struct os2_lock {
    os2_file *file;
    uint32_t offset, length;
    unsigned shared;
} os2_lock;

typedef struct os2_block {
    uint32_t base, size, flags;
    uint8_t *page_flags;
    uint32_t references;
    char name[256];
} os2_block;

typedef struct os2_guest_dll {
    char name[256];
    xxemul_os2_module_file file;
    uint32_t *addresses, *flags;
    uint32_t object_count, allocation, init_entry, module_flags;
    unsigned initialized;
} os2_guest_dll;

typedef struct os2_child {
    xxemul *machine;
    uint32_t pid, result, queue;
    int collect;
} os2_child;

typedef struct os2_exception {
    xxemul_x86_state saved;
    uint32_t report, context, next;
    unsigned visited;
} os2_exception;

typedef struct os2_thread {
    uint32_t tid, tib, stack_begin, stack_top, priority, must_complete;
    int suspended, done, initialized;
    unsigned wait;
    uint32_t target;
    uint64_t deadline;
    xxemul_x86_state cpu;
    xxemul_x86_segment_cache segments[6];
    xxemul_mode mode;
    int segmented;
    uint8_t tls[128];
    /* The architectural x87/MMX fields immediately precede the debug registers. */
    uint8_t fpu[offsetof(xxemul, x86_debug) - offsetof(xxemul, x87_raw)];
    uint32_t mxcsr;
} os2_thread;

typedef struct os2_mux {
    char name[256];
    uint32_t flags, count, references;
    struct { uint32_t handle, user; } items[64];
} os2_mux;

struct xxemul_os2 {
    xxemul *emulator;
    xxemul_os2 *root;
    uint32_t pid, last_pid, live_children, session_load_count;
    os2_child children[OS2_CHILD_LIMIT];
    unsigned running, next_child;
    int parent_turn, draining;
    struct { uint32_t pid, result, output; } wait;
    uint32_t module_flags;
    uint32_t signal_focus_count;
    struct { uint16_t action, offset, selector; } signal16[8];
    struct { int active, segmented; xxemul_mode mode; xxemul_x86_state saved; xxemul_x86_segment_cache segments[6]; } signal16_call;
    uint32_t must_complete_count;
    os2_thread threads[OS2_THREAD_LIMIT];
    unsigned current_thread, thread_count, quantum, critical_depth;
    uint32_t last_tid;
    os2_mux mux[OS2_MUX_LIMIT];
    uint32_t doscalls_load_count, nls_load_count;
    uint16_t kbd_mask, vio_row, vio_column;
    uint8_t vio_cells[80u * 25u * 2u];
    xxemul_os2_vio_ansi vio_ansi;
    int pm_anchor_active;
    uint32_t pm_last_error;
    uint32_t pm_queue_handle, pm_queue_generation;
    struct { char name[256]; uint32_t procedure, style, extra; } pm_classes[OS2_PM_CLASS_LIMIT];
    unsigned pm_class_count;
    xxemul_os2_resource *resources;
    uint32_t *resource_references;
    size_t resource_count;
    struct { uint32_t handle, parent, id, procedure, accel; int32_t x, y, cx, cy; } pm_windows[64];
    struct { uint32_t handle, parent, resource_address; xxemul_os2_menu *decoded; } pm_menus[16];
    struct { uint32_t handle, size; uint8_t *bytes; } pm_accels[16];
    uint32_t pm_next_accel;
    uint32_t pm_queue_accel;
    uint32_t pm_next_window;
    struct {
        uint32_t sp, return_ip, procedure, frame, client, output, scratch;
        unsigned stage;
    } pm_create;
    uint32_t arena, stack_begin, stack_top, heap_end;
    int started, executed, exit_code;
    char working_directory[4096];
    char module_path[OS2_PATH_MAX];
    char command[8192];
    size_t module_length, command_length;
    char error[640]; /* Include the full import label and the diagnostic prefix. */
    os2_imported *imports;
    unsigned import_count, import_capacity;
    os2_import_binding *bindings;
    unsigned binding_count, binding_capacity;
    os2_file files[OS2_HANDLE_COUNT];
    uint32_t queue_load_count;
    os2_queue queues[OS2_QUEUE_COUNT];
    os2_lock locks[OS2_LOCK_COUNT];
    unsigned current_disk;
    char current_dir[26][OS2_PATH_MAX];
    uint8_t handles[OS2_HANDLE_COUNT];
    uint32_t handle_limit;
    struct xxemul_fat *drive_images[26]; /* FAT images mounted on drive letters A..Z */
    uint8_t drive_image_writable[26];
    char *drive_roots[26]; /* host folders mounted on D..Z */
    uint8_t searches[OS2_FIND_COUNT];
    struct { uint8_t used, abandoned; uint16_t requests, references; uint32_t owner; char name[256]; } mutexes[OS2_MUTEX_COUNT];
    struct { uint8_t used; uint16_t posts, references; char name[256]; } events[OS2_MUTEX_COUNT];
    uint32_t tls_used;
    uint8_t tls_lengths[32];
    struct { uint32_t address; uint8_t order; } exit_handlers[64];
    unsigned exit_handler_count;
    int terminating;
    os2_block blocks[128];
    uint32_t info_allocation, info_local, info_global, info_refresh_count;
    os2_guest_dll dlls[OS2_GUEST_DLL_LIMIT];
    struct {
        int active, segmented;
        unsigned index;
        uint32_t target, load_output, load_return_ip;
        xxemul_mode mode;
        xxemul_x86_state saved;
        xxemul_x86_segment_cache segments[6];
    } dll_init;
    xxemul_os2_suballoc suballoc;
    uint64_t elapsed_ms, timer_ticks;
    os2_exception exceptions[4];
    unsigned exception_depth;
};

xxemul_status xxemul_os2_device_frame(const xxemul_os2 *process, xxemul_devices *devices)
{
    xxemul_video_frame frame = {0};
    if (!process || !devices) return XXEMUL_STATUS_INVALID_ARGUMENT;
    frame.format = XXEMUL_VIDEO_TEXT_VGA;
    frame.width = 80u; frame.height = 25u; frame.stride = 160u;
    frame.aspect_width = 4u; frame.aspect_height = 3u;
    frame.pixels = process->vio_cells;
    return xxemul_devices_publish_frame(devices, &frame);
}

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
    process->root = process;
    process->pid = process->last_pid = 1u;
    process->arena = arena_address;
    process->stack_begin = stack_bottom;
    process->stack_top = (uint32_t)top;
    process->threads[0] = (os2_thread){.tid = 1u, .tib = arena_address + OS2_TIB_OFFSET, .stack_begin = stack_bottom,
                                      .stack_top = (uint32_t)top, .priority = 0x200u};
    process->thread_count = process->last_tid = 1u;
    process->quantum = 4096u;
    process->heap_end = (uint32_t)memory_end & ~(OS2_PAGE_SIZE - 1u);
    process->exit_code = -1;
    process->kbd_mask = 0x0009u; /* virtual default: echo on, ASCII mode */
    process->vio_ansi.attr = 7u;
    for (unsigned i = 0; i < 80u * 25u; ++i) { process->vio_cells[2u * i] = ' '; process->vio_cells[2u * i + 1u] = 7u; }
    process->current_disk = 3u;
    process->handle_limit = OS2_HANDLE_COUNT;
    for (unsigned i = 0; i < 3u; ++i) {
        process->files[i].references = 1u;
        process->files[i].access = i == 0u ? 0u : 1u;
        process->files[i].stream = (int)i;
        process->files[i].comm_port = -1;
        process->handles[i] = (uint8_t)(i + 1u);
    }
    emulator->os2 = process;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_os2_set_resources(xxemul *emulator, const xxemul_os2_resource *resources, size_t count)
{
    xxemul_os2 *p;
    xxemul_os2_resource *copy;
    uint32_t *references;
    if (!emulator || !(p = emulator->os2) || (count && !resources) || count > 65535u || p->resources) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!count) return XXEMUL_STATUS_OK;
    copy = xx_mem_calloc(count, sizeof(*copy));
    references = xx_mem_calloc(count, sizeof(*references));
    if (!copy || !references) { xx_mem_free(copy); xx_mem_free(references); return XXEMUL_STATUS_OUT_OF_MEMORY; }
    memcpy(copy, resources, count * sizeof(*copy));
    p->resources = copy; p->resource_references = references; p->resource_count = count;
    return XXEMUL_STATUS_OK;
}

void xxemul_os2_destroy(xxemul_os2 *process)
{
    if (!process) return;
    for (unsigned i = 0; i < OS2_CHILD_LIMIT; ++i)
        if (process->children[i].machine) xxemul_destroy(process->children[i].machine);
    for (size_t i = 0; i < 16u; ++i) xx_mem_free(process->pm_menus[i].decoded);
    for (size_t i = 0; i < 16u; ++i) xx_mem_free(process->pm_accels[i].bytes);
    xx_mem_free(process->resources);
    xx_mem_free(process->resource_references);
    for (unsigned i = 0; i < process->import_count; ++i) xx_mem_free(process->imports[i].label);
    for (unsigned i = 0; i < OS2_HANDLE_COUNT; ++i) {
        os2_file *file = &process->files[i];
        if (file->io) xx_io_close(file->io);
        if (file->pipe) {
            file->pipe->closed[file->access] = 1u;
            if (file->pipe->closed[1u - file->access]) free(file->pipe);
        }
    }
    for (unsigned i = 0; i < 26u; ++i) if (process->drive_images[i]) xxemul_fat_close(process->drive_images[i]);
    for (unsigned i = 0; i < 26u; ++i) free(process->drive_roots[i]);
    for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i) xx_mem_free(process->blocks[i].page_flags);
    for (size_t i = 0; i < OS2_GUEST_DLL_LIMIT; ++i) {
        xxemul_os2_module_file_close(&process->dlls[i].file);
        xx_mem_free(process->dlls[i].addresses);
        xx_mem_free(process->dlls[i].flags);
    }
    xxemul_os2_suballoc_destroy(&process->suballoc);
    xx_mem_free(process->imports);
    xx_mem_free(process->bindings);
    xx_mem_free(process);
}

void xxemul_os2_set_module_flags(xxemul *emulator, uint32_t flags)
{
    if (emulator && emulator->os2) emulator->os2->module_flags = flags;
}

static const os2_api *os2_lookup_api(const char *module, const char *name, uint16_t ordinal)
{
    if (os2_equal(module, "DOSCALLS") || os2_equal(module, "DOSCALLS.DLL")) {
        for (size_t i = 0; i < sizeof(os2_signal16_apis) / sizeof(os2_signal16_apis[0]); ++i)
            if (name ? os2_equal(name, os2_signal16_apis[i].name) : ordinal == os2_signal16_apis[i].ordinal)
                return os2_signal16_apis + i;
        for (size_t i = 0; i < sizeof(os2_apis) / sizeof(os2_apis[0]); ++i) {
            if (name ? os2_equal(name, os2_apis[i].name) : ordinal == os2_apis[i].ordinal) {
                return os2_apis + i;
            }
        }
    } else if (os2_equal(module, "SESMGR") || os2_equal(module, "SESMGR.DLL")) {
        if (name ? os2_equal(name, os2_start_session.name) : ordinal == os2_start_session.ordinal) return &os2_start_session;
    } else if (os2_equal(module, "QUECALLS") || os2_equal(module, "QUECALLS.DLL")) {
        for (size_t i = 0; i < sizeof(os2_queue_apis) / sizeof(os2_queue_apis[0]); ++i)
            if (name ? os2_equal(name, os2_queue_apis[i].name) : ordinal == os2_queue_apis[i].ordinal)
                return os2_queue_apis + i;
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

xxemul_status xxemul_os2_track_import_binding(xxemul *emulator, uint32_t thunk, uint32_t site)
{
    xxemul_os2 *process;
    if (!emulator || !(process = emulator->os2) || !os2_memory(process, site, 4u) ||
        thunk < process->arena + OS2_THUNK_OFFSET || (thunk - process->arena - OS2_THUNK_OFFSET) % OS2_THUNK_STRIDE ||
        (thunk - process->arena - OS2_THUNK_OFFSET) / OS2_THUNK_STRIDE >= process->import_count)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    for (unsigned i = 0; i < process->binding_count; ++i)
        if (process->bindings[i].site == site)
            return process->bindings[i].thunk == thunk ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_IMAGE;
    if (process->binding_count == process->binding_capacity) {
        unsigned capacity = process->binding_capacity ? process->binding_capacity * 2u : 64u;
        os2_import_binding *bindings;
        if (capacity < process->binding_capacity || capacity > 1000000u) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        bindings = xx_mem_realloc(process->bindings, (size_t)capacity * sizeof(*bindings));
        if (!bindings) return XXEMUL_STATUS_OUT_OF_MEMORY;
        process->bindings = bindings; process->binding_capacity = capacity;
    }
    process->bindings[process->binding_count++] = (os2_import_binding){thunk, site, os2_get32(os2_memory(process, site, 4u))};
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

/* Mount a FAT disk image on a drive letter of the live OS/2 process so that
 * DosOpen/DosQueryPathInfo and friends serve "X:\..." paths from the image. */
xxemul_status xxemul_os2_mount_image(xxemul *emulator, char drive, const char *image_path, int writable)
{
    xxemul_os2 *process;
    xx_io_device *device;
    struct xxemul_fat *image;
    unsigned letter;
    if (!emulator || !emulator->os2 || !image_path || !*image_path) return XXEMUL_STATUS_INVALID_ARGUMENT;
    process = emulator->os2;
    letter = (unsigned char)toupper((unsigned char)drive);
    if (letter < 'A' || letter > 'Z' || process->drive_images[letter - 'A'] || process->drive_roots[letter - 'A']) return XXEMUL_STATUS_INVALID_ARGUMENT;
    device = xxemul_host_file_open(image_path, writable ? "r+b" : "rb");
    if (!device) return XXEMUL_STATUS_INVALID_ARGUMENT;
    image = xxemul_fat_open(device, writable);
    if (!image) { xx_io_close(device); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    process->drive_images[letter - 'A'] = image;
    process->drive_image_writable[letter - 'A'] = writable ? 1u : 0u;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_os2_mount_drive(xxemul *emulator, char drive, const char *host_directory)
{
    char root[4096];
    unsigned letter = (unsigned char)toupper((unsigned char)drive);
    char *copy;
    if (!emulator || !emulator->os2 || !host_directory || !*host_directory || letter < 'D' || letter > 'Z' ||
        emulator->os2->drive_images[letter - 'A'] || emulator->os2->drive_roots[letter - 'A'] ||
        !xxemul_host_root_path(root, sizeof(root), host_directory)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    copy = malloc(strlen(root) + 1u);
    if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
    strcpy(copy, root);
    emulator->os2->drive_roots[letter - 'A'] = copy;
    return XXEMUL_STATUS_OK;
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
    os2_put32(tib2 + 4u, process->threads[0].priority);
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
    if (--file->references == 0u) {
        if (file->pipe) {
            file->pipe->closed[file->access] = 1u;
            if (file->pipe->closed[1u - file->access]) free(file->pipe);
            file->pipe = NULL;
        }
        for (size_t i = 0u; i < OS2_LOCK_COUNT; ++i)
            if (process->locks[i].file == file) process->locks[i].file = NULL;
        file->comm_event_sem = 0u; /* Drop any RX-notification association. */
        if (file->io) {
            int rc = xx_io_close(file->io);
            file->io = NULL;
            if (rc != 0) return OS2_WRITE_FAULT;
        }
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

static void os2_post_event_handle(xxemul_os2 *process, uint32_t handle);
#include "xxemul_os2_queues.inc"
#include "xxemul_os2_files.inc"

/* If the guest path names a letter mounted from a FAT image, return that image
 * and set *relative to the path after "X:" (image-relative, '\'/'/' separators). */
static struct xxemul_fat *os2_drive_image(xxemul_os2 *process, const char *guest, const char **relative)
{
    unsigned letter;
    if (!guest || !guest[0] || guest[1] != ':') return NULL;
    letter = (unsigned char)toupper((unsigned char)guest[0]);
    if (letter < 'A' || letter > 'Z' || !process->drive_images[letter - 'A']) return NULL;
    *relative = guest + 2u;
    while (**relative == '\\' || **relative == '/') ++*relative;
    return process->drive_images[letter - 'A'];
}

/* OS/2 DosOpen open flags (fsOpenMode permissions 0..2, action) -> FAT flags. */
static unsigned os2_fat_open_flags(unsigned permissions, unsigned action)
{
    unsigned flags = permissions == 0u ? XXEMUL_FAT_O_READ : XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE;
    if (action == 2u) flags |= XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE | XXEMUL_FAT_O_TRUNC; /* created new */
    else if (action == 3u) flags |= XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_TRUNC;                  /* replaced */
    return flags;
}

/* FAT error -> OS/2 Dos* return code. */
static unsigned os2_fat_rc(uint16_t err)
{
    switch (err) {
        case XXEMUL_FAT_OK: return OS2_OK;
        case XXEMUL_FAT_ERR_FILE_NOT_FOUND: return 2u;
        case XXEMUL_FAT_ERR_PATH_NOT_FOUND: return 3u;
        case XXEMUL_FAT_ERR_WRITE_PROTECT: return OS2_WRITE_FAULT;
        case XXEMUL_FAT_ERR_FILE_EXISTS: return OS2_FILE_EXISTS;
        default: return OS2_ACCESS_DENIED;
    }
}

/* Recognise an OS/2 character-device name for a serial port: "COMn",
 * optionally with a leading "\DEV\" (or "/dev/") prefix and no path after it.
 * Returns the 0-based COM index (0..3) or -1 when the name is not a COM port. */
static int os2_comm_device(const char *guest)
{
    const char *name = guest;
    size_t i;
    if (!name) return -1;
    for (i = 0; name[i]; ++i) if (name[i] == '\\' || name[i] == '/') name = name + i + 1u;
    if ((name[0] != 'C' && name[0] != 'c') || (name[1] != 'O' && name[1] != 'o') ||
        (name[2] != 'M' && name[2] != 'm')) return -1;
    if (name[3] < '1' || name[3] > '9' || name[4] != '\0') return -1;
    return name[3] - '1';
}

static unsigned os2_open(xxemul_os2 *process, const uint32_t *args)
{
    char host[4096];
    uint8_t *handle = os2_memory(process, args[1], 4u);
    uint8_t *action_out = os2_memory(process, args[2], 4u);
    unsigned permissions = args[6] & 3u;
    unsigned exists_action = args[5] & 0x0fu;
    unsigned action, rc;
    int number, com;
    xx_io_device *io;
    const char *mode;

    if (!handle || !action_out) return OS2_INVALID_ADDRESS;
    if (permissions > 2u || exists_action > 2u || (args[5] & ~0x1fu)) return OS2_INVALID_PARAMETER;
    if (args[7] != 0u) return OS2_NOT_SUPPORTED; /* Extended attributes. */
    number = os2_new_handle(process);
    if (number < 0) return OS2_TOO_MANY_OPEN_FILES;
    /* A serial device ("COMn") is backed by the shared UART, not by a file. */
    com = os2_comm_device(os2_string(process, args[0], OS2_PATH_MAX));
    if (com >= 0 && com < 4) {
        unsigned serial_count = 0, parallel_count = 0;
        xxemul_get_ports(process->emulator, &serial_count, &parallel_count);
        if ((unsigned)com >= serial_count)
            xxemul_set_ports(process->emulator, (unsigned)com + 1u, parallel_count);
        for (unsigned i = 0; i < OS2_HANDLE_COUNT; ++i) {
            if (process->files[i].references == 0u) {
                process->files[i] = (os2_file){
                    .references = 1u, .access = 2u, .stream = -1, .comm_port = com, .comm_line = {8u}
                };
                process->handles[number] = (uint8_t)(i + 1u);
                os2_put32(handle, (uint32_t)number);
                os2_put32(action_out, 1u); /* FILE_EXISTED: a device is always "opened". */
                return OS2_OK;
            }
        }
        return OS2_TOO_MANY_OPEN_FILES;
    }
    {
        /* A drive letter mounted from a FAT image is served from the image. */
        const char *relative = NULL, *guest = os2_string(process, args[0], OS2_PATH_MAX);
        struct xxemul_fat *image = guest ? os2_drive_image(process, guest, &relative) : NULL;
        if (image) {
            xxemul_fat_entry entry;
            xxemul_fat_file *fat_file = NULL;
            uint16_t ferr;
            int exists = xxemul_fat_stat(image, relative, &entry) == XXEMUL_FAT_OK;
            if (exists && !exists_action) return OS2_FILE_EXISTS;
            if (exists && exists_action == 2u && permissions == 0u) return OS2_ACCESS_DENIED;
            if (!exists && !(args[5] & 0x10u)) return 2u; /* ERROR_FILE_NOT_FOUND */
            action = exists ? (exists_action == 2u ? 3u : 1u) : 2u;
            ferr = xxemul_fat_file_open(image, relative, os2_fat_open_flags(permissions, action), &fat_file);
            if (ferr) return os2_fat_rc(ferr);
            io = xxemul_fat_file_as_io(fat_file);
            if (!io) { xxemul_fat_file_close(fat_file); return OS2_ACCESS_DENIED; }
            if (action != 1u && args[3] != 0u && xx_io_resize(io, args[3]) != 0) { xx_io_close(io); return OS2_WRITE_FAULT; }
            for (unsigned i = 0; i < OS2_HANDLE_COUNT; ++i) {
                if (process->files[i].references == 0u) {
                    process->files[i] = (os2_file){
                        .io = io, .references = 1u, .access = permissions, .stream = -1, .comm_port = -1
                    };
                    process->handles[number] = (uint8_t)(i + 1u);
                    os2_put32(handle, (uint32_t)number);
                    os2_put32(action_out, action);
                    return OS2_OK;
                }
            }
            xx_io_close(io);
            return OS2_TOO_MANY_OPEN_FILES;
        }
    }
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
    io = xxemul_host_file_open(host, mode);
    if (!io) return OS2_ACCESS_DENIED;
    if (action != 1u && args[3] != 0u && xx_io_resize(io, args[3]) != 0) {
        xx_io_close(io);
        return OS2_WRITE_FAULT;
    }
    for (unsigned i = 0; i < OS2_HANDLE_COUNT; ++i) {
        if (process->files[i].references == 0u) {
            process->files[i] = (os2_file){
                .io = io, .references = 1u, .access = permissions, .stream = -1, .comm_port = -1
            };
            os2_full_path(process, os2_string(process, args[0], OS2_PATH_MAX), process->files[i].path);
            process->handles[number] = (uint8_t)(i + 1u);
            os2_put32(handle, (uint32_t)number);
            os2_put32(action_out, action);
            return OS2_OK;
        }
    }
    xx_io_close(io);
    return OS2_TOO_MANY_OPEN_FILES;
}

static void os2_console_echo(void *context, const uint8_t *bytes, size_t size)
{
    xxemul_os2 *process = (xxemul_os2 *)context;
    if (!xxemul_emit_output(process->emulator, 1, bytes, size)) fwrite(bytes, 1u, size, stdout);
    os2_vio_ansi_feed(&process->vio_ansi, process->vio_cells, &process->vio_row, &process->vio_column, bytes, size, 1);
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
    if (file->pipe) return os2_pipe_io(file->pipe, writing, buffer, args[2], actual);
    if (file->comm_port >= 0) {
        /* A serial handle reads from / writes to the shared UART receive FIFO. */
        if (args[2]) {
            if (writing) { xxemul_serial_transmit(emulator, (unsigned)file->comm_port, buffer, args[2]); transferred = (ssize_t)args[2]; }
            else {
                transferred = (ssize_t)xxemul_serial_read(emulator, (unsigned)file->comm_port, buffer, args[2]);
                /* Draining the receive queue re-arms the RX-notification edge so
                 * the next arriving characters post the associated event sem. */
                if (xxemul_serial_rx_count(emulator, (unsigned)file->comm_port) == 0u) file->comm_rx_idle = 1u;
            }
        }
        os2_put32(actual, (uint32_t)transferred);
        return OS2_OK;
    }
    if (args[2] && file->io) {
        if (os2_locked(process, file, writing, args[2])) return 33u;
        transferred = writing ? xx_io_write(file->io, buffer, args[2]) : xx_io_read(file->io, buffer, args[2]);
        if (transferred < 0) return writing ? OS2_WRITE_FAULT : OS2_READ_FAULT;
    } else if (args[2] && writing) {
        if (xxemul_emit_output(emulator, file->stream, buffer, args[2])) transferred = args[2];
        else transferred = (ssize_t)fwrite(buffer, 1u, args[2], file->stream == 2 ? stderr : stdout);
        if (transferred > 0) os2_vio_ansi_feed(&process->vio_ansi, process->vio_cells, &process->vio_row,
                                               &process->vio_column, buffer, (size_t)transferred, 1);
    } else if (args[2]) {
        size_t got;
        *status = xxemul_console_read(emulator, buffer, args[2], "\r\n", 0,
                                      xxemul_console_interactive(emulator) ? os2_console_echo : NULL, process, &got);
        if (*status != XXEMUL_STATUS_OK) return OS2_OK;
        transferred = (ssize_t)got;
    }
    os2_put32(actual, (uint32_t)transferred);
    return OS2_OK;
}

/* DosDevIOCtl (32-bit): hDevice, category, function, pParm, cbParmMax, pcbParm,
 * pData, cbDataMax, pcbData. Only category 1 (ASYNC / serial COM) is served, and
 * only for a handle opened on a "COMn" device; everything is backed by the UART. */
static unsigned os2_devioctl(xxemul_os2 *process, const uint32_t *args)
{
    xxemul *emulator = process->emulator;
    os2_file *file = os2_handle(process, args[0]);
    uint32_t category = args[1], function = args[2];
    uint8_t *parm = args[3] ? os2_memory(process, args[3], 1u) : NULL;
    uint8_t *data = args[6] ? os2_memory(process, args[6], 1u) : NULL;
    uint8_t *parm_len = args[5] ? os2_memory(process, args[5], 4u) : NULL;
    uint8_t *data_len = args[7] ? os2_memory(process, args[7], 1u) : NULL; /* pcbData */
    uint8_t *data_count = args[8] ? os2_memory(process, args[8], 4u) : NULL;
    unsigned port;
    (void)parm_len; (void)data_len;

    if (!file) return OS2_INVALID_HANDLE;
    if (file->comm_port < 0) return 0x0001u; /* ERROR_INVALID_FUNCTION: not a COM device. */
    if (category != 0x01u) return 0x0001u;   /* Only ASYNC is modelled. */
    port = (unsigned)file->comm_port;

    switch (function) {
        case 0x41u: /* ASYNC_SETBAUDRATE: pParm = USHORT bit rate. */
            if (parm) file->comm_baud = (uint16_t)(parm[0] | (parm[1] << 8));
            return OS2_OK;
        case 0x42u: /* ASYNC_SETLINECTRL: pParm = LINECONTROL (4 bytes). */
            if (parm) memcpy(file->comm_line, parm, 4u);
            return OS2_OK;
        case 0x44u: /* ASYNC_TRANSMITIMM: pParm = one byte to send. */
            if (parm) xxemul_serial_transmit(emulator, port, parm, 1u);
            return OS2_OK;
        case 0x45u: case 0x46u: case 0x47u: case 0x48u: case 0x4Bu:
            return OS2_OK; /* break off/on, modem control, XON/XOFF behaviour: accepted. */
        case 0x53u: /* ASYNC_SETDCBINFO: pParm = DCBINFO (11 bytes). */
            if (parm) memcpy(file->comm_dcb, parm, sizeof(file->comm_dcb));
            return OS2_OK;
        case 0x5Eu: { /* Emulator ASYNC extension: associate an event sem with
                       * this COM handle, posted on receive (the OS/2 analogue of
                       * a UART RX interrupt). pParm = ULONG event-sem handle;
                       * handle 0 detaches. See os2_serial_poll. */
            uint8_t *p = args[3] ? os2_memory(process, args[3], 4u) : NULL;
            if (!p) return OS2_INVALID_ADDRESS;
            file->comm_event_sem = os2_get32(p);
            file->comm_rx_idle = 1u;
            return OS2_OK;
        }
        case 0x61u: /* ASYNC_GETBAUDRATE: pData = USHORT current bit rate. */
            if (data) { uint16_t b = file->comm_baud ? file->comm_baud : 1200u; data[0] = (uint8_t)b; data[1] = (uint8_t)(b >> 8); }
            if (data_count) os2_put32(data_count, 2u);
            return OS2_OK;
        case 0x62u: /* ASYNC_GETLINECTRL: pData = LINECONTROL (4 bytes). */
            if (data) memcpy(data, file->comm_line, 4u);
            if (data_count) os2_put32(data_count, 4u);
            return OS2_OK;
        case 0x64u: /* ASYNC_GETCOMMSTATUS: pData = BYTE; nothing is ever waiting. */
            if (data) data[0] = 0u;
            if (data_count) os2_put32(data_count, 1u);
            return OS2_OK;
        case 0x67u: { /* ASYNC_GETMODEMINPUT: pData = BYTE; bits 4..7 = CTS/DSR/RI/DCD. */
            if (data) data[0] = (uint8_t)(xxemul_serial_modem_status(emulator, port) & 0xF0u);
            if (data_count) os2_put32(data_count, 1u);
            return OS2_OK;
        }
        case 0x68u: case 0x69u: { /* ASYNC_GET{IN,OUT}QUECOUNT: pData = RXQUEUE {USHORT cch, cb}. */
            unsigned cch = function == 0x68u ? xxemul_serial_rx_count(emulator, port) : 0u;
            if (data) { data[0] = (uint8_t)cch; data[1] = (uint8_t)(cch >> 8); data[2] = 16u; data[3] = 0u; }
            if (data_count) os2_put32(data_count, 4u);
            return OS2_OK;
        }
        case 0x6Du: { /* ASYNC_GETCOMMERROR: pData = USHORT error word (and clears it). */
            /* UART LSR errors: OE 0x02, PE 0x04, FE 0x08 map 1:1 to the OS/2 word
             * (RX hardware overrun 0x02, parity 0x04, framing 0x08); break is not reported here. */
            unsigned errors = xxemul_serial_take_line_errors(emulator, port) & 0x0Eu;
            if (data) { data[0] = (uint8_t)errors; data[1] = 0u; }
            if (data_count) os2_put32(data_count, 2u);
            return OS2_OK;
        }
        case 0x73u: /* ASYNC_GETDCBINFO: pData = DCBINFO (11 bytes). */
            if (data) memcpy(data, file->comm_dcb, sizeof(file->comm_dcb));
            if (data_count) os2_put32(data_count, (uint32_t)sizeof(file->comm_dcb));
            return OS2_OK;
        default:
            return OS2_OK; /* Other ASYNC queries: succeed without changing state. */
    }
}

static void os2_put_dos_datetime(uint8_t *buffer, time_t timestamp)
{
    struct tm value;
    unsigned year;
#if defined(_WIN32)
    if (localtime_s(&value, &timestamp) != 0) return;
#else
    if (!localtime_r(&timestamp, &value)) return;
#endif
    year = (unsigned)(value.tm_year + 1900);
    if (year < 1980u || year > 2107u) return;
    {
        uint16_t date = (uint16_t)(((year - 1980u) << 9u) | ((value.tm_mon + 1u) << 5u) | value.tm_mday);
        uint16_t time_value = (uint16_t)((value.tm_hour << 11u) | (value.tm_min << 5u) | (value.tm_sec / 2));
        buffer[0] = (uint8_t)date; buffer[1] = (uint8_t)(date >> 8u);
        buffer[2] = (uint8_t)time_value; buffer[3] = (uint8_t)(time_value >> 8u);
    }
}

static int os2_parse_dos_datetime(const uint8_t *buffer, time_t *timestamp)
{
    uint16_t date = (uint16_t)(buffer[0] | ((uint16_t)buffer[1] << 8u));
    uint16_t clock = (uint16_t)(buffer[2] | ((uint16_t)buffer[3] << 8u));
    struct tm value = {0};
    if (!date) return clock == 0 ? 0 : -1;
    value.tm_year = 80 + (date >> 9u); value.tm_mon = (int)((date >> 5u) & 15u) - 1;
    value.tm_mday = date & 31u; value.tm_hour = clock >> 11u;
    value.tm_min = (clock >> 5u) & 63u; value.tm_sec = (clock & 31u) * 2u; value.tm_isdst = -1;
    if (value.tm_mon < 0 || value.tm_mon > 11 || !value.tm_mday || value.tm_mday > 31 ||
        value.tm_hour > 23 || value.tm_min > 59 || value.tm_sec > 59) return -1;
    *timestamp = mktime(&value);
    return *timestamp == (time_t)-1 ? -1 : 1;
}

static unsigned os2_query_file(xxemul_os2 *process, xx_io_device *io, uint32_t level, uint32_t output, uint32_t capacity, const char *path)
{
    uint8_t *buffer;
    int64_t file_size;
    uint32_t needed = level == 1u ? 24u : level == 2u ? 28u : 0u;
    if (!needed) return OS2_INVALID_LEVEL;
    if (capacity < needed) return OS2_BUFFER_OVERFLOW;
    buffer = os2_memory(process, output, needed);
    if (!buffer) return OS2_INVALID_ADDRESS;
    file_size = xx_io_size(io);
    if (file_size < 0 || file_size > UINT32_MAX) return OS2_INVALID_FUNCTION;
    memset(buffer, 0, needed);
    if (path) {
#if defined(_WIN32)
        struct _stat64 info;
        wchar_t wide_buffer[260];
        wchar_t *wide = xxemul_host_native_path(path, wide_buffer, 260);
        int found = wide && _wstat64(wide, &info) == 0;
        if (wide != wide_buffer) free(wide);
        if (found) {
#else
        struct stat info;
        if (stat(path, &info) == 0) {
#endif
#if defined(_WIN32)
            os2_put_dos_datetime(buffer, (time_t)info.st_ctime);
#endif
            os2_put_dos_datetime(buffer + 4u, (time_t)info.st_atime);
            os2_put_dos_datetime(buffer + 8u, (time_t)info.st_mtime);
        }
    }
    os2_put32(buffer + 12u, (uint32_t)file_size);
    os2_put32(buffer + 16u, (uint32_t)file_size);
    if (level == 2u) os2_put32(buffer + 24u, 4u); /* Empty EA list. */
    return OS2_OK;
}

/* Exact-file search. Wildcards and directory records are explicitly
 * unsupported until the portable bounded directory iterator is available. */
static unsigned os2_find_first(xxemul_os2 *process, const uint32_t *args, xxemul_status *status)
{
    const char *path = os2_string(process, args[0], OS2_PATH_MAX), *name;
    uint8_t *handle = os2_memory(process, args[1], 4u), *count = os2_memory(process, args[5], 4u), *output;
    char host[4096];
    xx_io_device *io;
    int64_t file_size;
    uint16_t attrs = 0;
    uint32_t index, requested, fixed, needed, handle_value;
    size_t name_length;
    unsigned rc;
    time_t modified = 0;
    struct tm tm_value;
    if (!path || !handle || !count) return OS2_INVALID_ADDRESS;
    if (strpbrk(path, "*?")) {
        snprintf(process->error, sizeof(process->error), "Unsupported OS/2 wildcard file search");
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return OS2_INVALID_FUNCTION;
    }
    if (args[6] != 1u && args[6] != 2u) return OS2_INVALID_LEVEL;
    requested = os2_get32(count);
    if (!requested) return OS2_INVALID_PARAMETER;
    handle_value = os2_get32(handle);
    if (handle_value == UINT32_MAX) {
        for (index = 1u; index < OS2_FIND_COUNT && process->searches[index]; ++index) {}
        if (index == OS2_FIND_COUNT) return 113u;
    } else if (handle_value == 1u) index = 0;
    else return OS2_INVALID_HANDLE;
    if (process->searches[index]) return OS2_INVALID_HANDLE;
    name = path;
    for (const char *p = path; *p; ++p) if (*p == '\\' || *p == '/' || *p == ':') name = p + 1u;
    name_length = strlen(name);
    if (!name_length || name_length > 255u) return 123u;
    fixed = args[6] == 1u ? 29u : 33u;
    needed = fixed + (uint32_t)name_length + 1u;
    if (args[4] < needed) return OS2_BUFFER_OVERFLOW;
    output = os2_memory(process, args[3], needed);
    if (!output) return OS2_INVALID_ADDRESS;
    {
        const char *relative = NULL;
        struct xxemul_fat *image = os2_drive_image(process, path, &relative);
        if (image) {
            xxemul_fat_entry entry;
            uint16_t ferr = xxemul_fat_stat(image, relative, &entry);
            if (ferr) { os2_put32(count, 0); return ferr == XXEMUL_FAT_ERR_PATH_NOT_FOUND ? 3u : OS2_NO_MORE_FILES; }
            file_size = entry.size;
            attrs = entry.attributes;
            if ((attrs & (2u | 4u | 16u)) & ~args[2]) { os2_put32(count, 0); return OS2_NO_MORE_FILES; }
            memset(output, 0, needed);
            output[12] = (uint8_t)entry.dos_date; output[13] = (uint8_t)(entry.dos_date >> 8u);
            output[14] = (uint8_t)entry.dos_time; output[15] = (uint8_t)(entry.dos_time >> 8u);
        } else {
            rc = os2_file_path(process, args[0], host, sizeof(host), 0);
            if (rc != OS2_OK) { os2_put32(count, 0); return rc == 2u ? OS2_NO_MORE_FILES : rc; }
            io = xxemul_host_file_open(host, "rb");
            if (!io) return OS2_ACCESS_DENIED;
            file_size = xx_io_size(io);
            xx_io_close(io);
            if (file_size < 0 || file_size > UINT32_MAX) return OS2_INVALID_FUNCTION;
            if (!xxemul_host_file_dos_attributes(host, &attrs, 0)) return OS2_ACCESS_DENIED;
            if ((attrs & (2u | 4u | 16u)) & ~args[2]) { os2_put32(count, 0); return OS2_NO_MORE_FILES; }
            memset(output, 0, needed);
#if defined(_WIN32)
            {
                uint64_t nanoseconds;
                if (xxemul_host_file_modified(host, &nanoseconds, 0)) modified = (time_t)(nanoseconds / UINT64_C(1000000000));
            }
            if (modified && localtime_s(&tm_value, &modified) == 0)
#else
            { struct stat info; if (stat(host, &info) == 0) modified = info.st_mtime; }
            if (modified && localtime_r(&modified, &tm_value))
#endif
            {
                unsigned year = (unsigned)(tm_value.tm_year + 1900);
                if (year >= 1980u && year <= 2107u) {
                    uint16_t date = (uint16_t)(((year - 1980u) << 9u) | ((tm_value.tm_mon + 1u) << 5u) | tm_value.tm_mday);
                    uint16_t t = (uint16_t)((tm_value.tm_hour << 11u) | (tm_value.tm_min << 5u) | (tm_value.tm_sec / 2));
                    output[12] = (uint8_t)date; output[13] = (uint8_t)(date >> 8u);
                    output[14] = (uint8_t)t; output[15] = (uint8_t)(t >> 8u);
                }
            }
        }
    }
    os2_put32(output + 16u, (uint32_t)file_size);
    os2_put32(output + 20u, (uint32_t)file_size);
    os2_put32(output + 24u, attrs);
    if (args[6] == 2u) os2_put32(output + 28u, 4u); /* Empty EA list. */
    output[fixed - 1u] = (uint8_t)name_length;
    memcpy(output + fixed, name, name_length + 1u);
    process->searches[index] = 1u;
    os2_put32(handle, index ? OS2_FIND_BASE + index : 1u);
    os2_put32(count, 1u);
    return OS2_OK;
}

static unsigned os2_find_next_or_close(xxemul_os2 *process, unsigned ordinal, const uint32_t *args)
{
    uint32_t index = args[0] == 1u ? 0u : args[0] > OS2_FIND_BASE ? args[0] - OS2_FIND_BASE : OS2_FIND_COUNT;
    if (index >= OS2_FIND_COUNT || !process->searches[index]) return OS2_INVALID_HANDLE;
    if (ordinal == 263u) { process->searches[index] = 0u; return OS2_OK; }
    {
        uint8_t *count = os2_memory(process, args[3], 4u);
        if (!count || (args[2] && !os2_memory(process, args[1], args[2]))) return OS2_INVALID_ADDRESS;
        if (!os2_get32(count)) return OS2_INVALID_PARAMETER;
        os2_put32(count, 0u);
        return OS2_NO_MORE_FILES;
    }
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

static unsigned os2_allocate_aligned(xxemul_os2 *process, uint32_t requested, uint32_t flags, uint32_t alignment, uint32_t *address)
{
    os2_block *slot = NULL;
    uint32_t next = process->arena + OS2_HEAP_OFFSET;
    uint32_t size;
    int overlap;
    if (!requested || requested > UINT32_MAX - (OS2_PAGE_SIZE - 1u)) return OS2_INVALID_PARAMETER;
    size = (requested + OS2_PAGE_SIZE - 1u) & ~(OS2_PAGE_SIZE - 1u);

    do {
        overlap = 0;
        if (next > UINT32_MAX - (alignment - 1u)) return OS2_NOT_ENOUGH_MEMORY;
        next = (next + alignment - 1u) & ~(alignment - 1u);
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
    slot->base = next; slot->size = size; slot->flags = flags & 0x17u;
    memset(slot->page_flags, slot->flags, size / OS2_PAGE_SIZE);
    memset(os2_memory(process, next, size), 0, size);
    *address = next;
    return OS2_OK;
}

static unsigned os2_allocate_raw(xxemul_os2 *process, uint32_t requested, uint32_t flags, uint32_t *address)
{
    return os2_allocate_aligned(process, requested, flags, OS2_PAGE_SIZE, address);
}

static unsigned os2_allocate(xxemul_os2 *process, const uint32_t *args)
{
    uint8_t *pointer = os2_memory(process, args[0], 4u);
    uint32_t address;
    unsigned result;
    if (!pointer) return OS2_INVALID_ADDRESS;
    result = os2_allocate_raw(process, args[1], args[2], &address);
    if (result == OS2_OK) os2_put32(pointer, address);
    return result;
}

/* OS/2 exposes these compatibility selectors as tiled 64 KiB segments.
 * Offsets follow IBM's DosGetInfoSeg layouts; the clock is a virtual snapshot
 * refreshed during execution, and process/thread identities match the TIB. */
static void os2_refresh_infoseg(xxemul_os2 *process)
{
    uint8_t *global, *local;
    struct tm value;
    time_t now;
    unsigned year;
    if (!process->info_allocation) return;
    global = os2_memory(process, process->info_global, 0x50u);
    local = os2_memory(process, process->info_local, 0x20u);
    if (!global || !local) return;
    now = time(NULL);
#if defined(_WIN32)
    if (localtime_s(&value, &now) != 0) return;
#else
    if (!localtime_r(&now, &value)) return;
#endif
    year = (unsigned)(value.tm_year + 1900);
    os2_put32(global, (uint32_t)now);
    os2_put32(global + 4u, (uint32_t)process->elapsed_ms);
    global[8] = (uint8_t)value.tm_hour; global[9] = (uint8_t)value.tm_min; global[10] = (uint8_t)value.tm_sec;
    global[11] = (uint8_t)((process->elapsed_ms / 10u) % 100u);
    global[12] = global[13] = 0xffu; /* Time zone unavailable. */
    global[16] = (uint8_t)value.tm_mday; global[17] = (uint8_t)(value.tm_mon + 1);
    global[18] = (uint8_t)year; global[19] = (uint8_t)(year >> 8u); global[20] = (uint8_t)value.tm_wday;
    global[21] = 20u; global[22] = 40u; /* Same virtual OS version as DosQuerySysInfo. */
    local[0] = 1u; local[1] = 0u; /* PID */
    local[2] = local[3] = 0u; /* PPID */
    uint32_t tid = process->threads[process->current_thread].tid;
    local[6] = (uint8_t)tid; local[7] = (uint8_t)(tid >> 8u);
}

static xxemul_status os2_info_selectors(xxemul_os2 *process, uint32_t *local, uint32_t *global)
{
    uint32_t allocation, aligned;
    if (!process->info_allocation) {
        if (os2_allocate_raw(process, 0x30000u, 0x13u, &allocation) != OS2_OK) return XXEMUL_STATUS_OUT_OF_MEMORY;
        aligned = (allocation + 0xffffu) & ~UINT32_C(0xffff);
        if (aligned < allocation || (uint64_t)aligned + 0x20000u > 0x20000000u) {
            for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i)
                if (process->blocks[i].base == allocation) {
                    xx_mem_free(process->blocks[i].page_flags); memset(&process->blocks[i], 0, sizeof(process->blocks[i])); break;
                }
            return XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE;
        }
        process->info_allocation = allocation;
        process->info_local = aligned;
        process->info_global = aligned + 0x10000u;
        os2_refresh_infoseg(process);
    }
    *local = (process->info_local >> 13u) | 7u;
    *global = (process->info_global >> 13u) | 7u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status os2_dll_resolve(void *context, const char *module, const char *name,
                                      uint16_t ordinal, uint8_t source_type, uint32_t *target)
{
    xxemul_os2 *process = (xxemul_os2 *)context;
    if (!name && (ordinal == 216u || ordinal == 217u) && (source_type & 0x1fu) == 7u &&
        (os2_equal(module, "DOSCALLS") || os2_equal(module, "DOSCALLS.DLL"))) {
        uint32_t local, global;
        xxemul_status status = os2_info_selectors(process, &local, &global);
        if (status == XXEMUL_STATUS_OK) *target = ordinal == 216u ? local : global;
        return status;
    }
    /* DOSCALLS ordinal 419 is the TIB selector data export, not a call. */
    if (!name && ordinal == 419u && (os2_equal(module, "DOSCALLS") || os2_equal(module, "DOSCALLS.DLL"))) {
        *target = 0x150bu;
        return XXEMUL_STATUS_OK;
    }
    /* Preserve 16-bit library imports as diagnostic thunks even when an API
     * is not yet implemented; a call still stops explicitly at that thunk. */
    if (((source_type & 0x1fu) == 0x13u) &&
        (os2_equal(module, "KBDCALLS") || os2_equal(module, "KBDCALLS.DLL") ||
        os2_equal(module, "VIOCALLS") || os2_equal(module, "VIOCALLS.DLL") ||
        os2_equal(module, "MOUCALLS") || os2_equal(module, "MOUCALLS.DLL") ||
        (!name && (ordinal == 14u || ordinal == 15u) &&
         (os2_equal(module, "DOSCALLS") || os2_equal(module, "DOSCALLS.DLL")))))
        return xxemul_os2_import(process->emulator, module, name, ordinal, target);
    /* A type-08 relative call relocation is a callable import; retain an
     * explicit diagnostic thunk if its API is not yet implemented. */
    if ((source_type & 0x9fu) == 0x88u &&
        (os2_equal(module, "DOSCALLS") || os2_equal(module, "DOSCALLS.DLL") ||
         os2_equal(module, "NLS") || os2_equal(module, "NLS.DLL") ||
         os2_equal(module, "MSG") || os2_equal(module, "MSG.DLL")))
        return xxemul_os2_import(process->emulator, module, name, ordinal, target);
    if (!os2_lookup_api(module, name, ordinal)) {
        if (name) snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DLL import %s!%s (fixup %02x)", module, name, (unsigned)source_type);
        else snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DLL import %s!#%u (fixup %02x)", module, (unsigned)ordinal, (unsigned)source_type);
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    }
    return xxemul_os2_import(process->emulator, module, name, ordinal, target);
}

/* Relocations for imported data must name the actual guest object, not a
 * code thunk or a copied snapshot. Validate every selected site before any
 * write so a failed rebind leaves all executable bytes unchanged. */
static xxemul_status os2_prepare_dll_data(xxemul_os2 *process, const os2_guest_dll *dll,
                                          uint32_t **out_values, uint8_t **out_selected)
{
    uint32_t *values;
    uint8_t *selected;
    size_t module_length = strlen(dll->name);
    xxemul_status status = XXEMUL_STATUS_OK;
    *out_values = NULL; *out_selected = NULL;
    if (!process->binding_count) return XXEMUL_STATUS_OK;
    if (module_length >= 4u && os2_equal(dll->name + module_length - 4u, ".DLL")) module_length -= 4u;
    values = xx_mem_calloc(process->binding_count, sizeof(*values));
    selected = xx_mem_calloc(process->binding_count, sizeof(*selected));
    if (!values || !selected) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto done; }
    for (unsigned i = 0; i < process->binding_count; ++i) {
        const os2_import_binding *binding = &process->bindings[i];
        unsigned index;
        const char *label, *separator, *name;
        size_t length;
        uint32_t ordinal = 0;
        xxemul_os2_lx_export exported;
        bool found = false;
        uint8_t *site;
        if (!binding->thunk) continue;
        index = (binding->thunk - process->arena - OS2_THUNK_OFFSET) / OS2_THUNK_STRIDE;
        if (index >= process->import_count) { status = XXEMUL_STATUS_INVALID_IMAGE; goto done; }
        label = process->imports[index].label;
        separator = strchr(label, '!');
        if (!separator) continue;
        length = (size_t)(separator - label);
        if (length >= 4u && os2_equal_n(label + length - 4u, ".DLL", 4u)) length -= 4u;
        if (length != module_length || !os2_equal_n(label, dll->name, length)) continue;
        name = separator + 1u;
        if (*name == '#') {
            char *end;
            unsigned long number = strtoul(name + 1u, &end, 10);
            if (!name[1] || *end || !number || number > UINT16_MAX) continue;
            ordinal = (uint32_t)number; name = NULL;
        }
        if (xxemul_os2_lx_lookup_export(dll->file.bytes, dll->file.size, name, ordinal, &exported, &found) != XXEMUL_STATUS_OK || !found)
            continue; /* Unsupported or absent callable exports stay diagnostic. */
        if (!exported.object || exported.object > dll->object_count) { status = XXEMUL_STATUS_INVALID_IMAGE; goto done; }
        if (dll->flags[exported.object - 1u] & 4u) continue; /* Code remains a callable thunk. */
        if (!(dll->flags[exported.object - 1u] & 0x2000u)) { status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto done; }
        site = os2_memory(process, binding->site, 4u);
        if (!site || os2_get32(site) != binding->initial) { status = XXEMUL_STATUS_INVALID_IMAGE; goto done; }
        values[i] = binding->initial + dll->addresses[exported.object - 1u] + exported.offset - binding->thunk;
        selected[i] = 1u;
    }
    *out_values = values; *out_selected = selected;
    values = NULL; selected = NULL;
done:
    xx_mem_free(values);
    xx_mem_free(selected);
    return status;
}

/* Flat DLLs whose imports are satisfied by built-in OS/2 APIs. Dependency
 * cycles, imports from other DLLs and segmented fixups remain unsupported. */
static xxemul_status os2_lazy_dll_export(xxemul_os2 *process, const char *label, uint32_t *target,
                                         os2_guest_dll **loaded)
{
    char name[256], symbol[256];
    const char *separator = strchr(label, '!');
    size_t length;
    os2_guest_dll *dll = NULL;
    xxemul_os2_lx_module_image image = {0};
    xxemul_os2_lx_export exported;
    uint32_t ordinal = 0, entry = 0, allocation = 0, size = 0;
    uint32_t *binding_values = NULL;
    uint8_t *binding_selected = NULL;
    bool found = false;
    xxemul_status status;
    if (!separator || (length = (size_t)(separator - label)) == 0 || length >= sizeof(name) ||
        strlen(separator + 1u) >= sizeof(symbol)) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    memcpy(name, label, length); name[length] = 0;
    memcpy(symbol, separator + 1u, strlen(separator + 1u) + 1u);
    if (symbol[0] == '#') {
        char *end;
        unsigned long value = strtoul(symbol + 1u, &end, 10);
        if (!symbol[1] || *end || !value || value > 65535u) return XXEMUL_STATUS_INVALID_IMAGE;
        ordinal = (uint32_t)value;
    }
    for (size_t i = 0; i < OS2_GUEST_DLL_LIMIT; ++i)
        if (process->dlls[i].file.bytes && os2_equal(process->dlls[i].name, name)) { dll = &process->dlls[i]; break; }
    if (!dll) {
        for (size_t i = 0; i < OS2_GUEST_DLL_LIMIT; ++i)
            if (!process->dlls[i].file.bytes) { dll = &process->dlls[i]; break; }
        if (!dll) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
        status = xxemul_os2_module_file_read(process->working_directory, name, &dll->file);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_os2_lx_materialize_module(dll->file.bytes, dll->file.size, &image);
        if (status != XXEMUL_STATUS_OK) goto fail;
        if (image.start_object && (image.objects[image.start_object - 1u].flags & 0x2004u) != 0x2004u) {
            status = XXEMUL_STATUS_UNSUPPORTED_SEGMENTED_IMAGE; goto fail;
        }
        dll->addresses = (uint32_t *)xx_mem_calloc(image.object_count, sizeof(*dll->addresses));
        dll->flags = (uint32_t *)xx_mem_calloc(image.object_count, sizeof(*dll->flags));
        if (!dll->addresses || !dll->flags) { status = XXEMUL_STATUS_OUT_OF_MEMORY; goto fail; }
        dll->object_count = image.object_count;
        for (uint32_t i = 0; i < image.object_count; ++i) {
            uint32_t object_size = image.objects[i].size;
            if (object_size > UINT32_MAX - 0xffffu ||
                size > UINT32_MAX - ((object_size + 0xffffu) & ~UINT32_C(0xffff))) {
                status = XXEMUL_STATUS_UNSUPPORTED_IMAGE; goto fail;
            }
            dll->addresses[i] = size;
            dll->flags[i] = image.objects[i].flags;
            size += (object_size + 0xffffu) & ~UINT32_C(0xffff);
        }
        if (!size || os2_allocate_aligned(process, size, 0x17u, 0x10000u, &allocation) != OS2_OK) {
            status = XXEMUL_STATUS_OUT_OF_MEMORY; goto fail;
        }
        dll->allocation = allocation;
        for (uint32_t i = 0; i < image.object_count; ++i) dll->addresses[i] += allocation;
        memcpy(dll->name, name, length + 1u);
        status = os2_prepare_dll_data(process, dll, &binding_values, &binding_selected);
        if (status != XXEMUL_STATUS_OK) goto fail;
        status = xxemul_os2_lx_map_module(process->emulator, dll->file.bytes, dll->file.size,
                                          dll->addresses, image.object_count, os2_dll_resolve, process, &entry);
        if (status != XXEMUL_STATUS_OK) goto fail;
        for (unsigned i = 0; i < process->binding_count; ++i) if (binding_selected && binding_selected[i]) {
            os2_put32(os2_memory(process, process->bindings[i].site, 4u), binding_values[i]);
            process->bindings[i].thunk = 0u;
        }
        xx_mem_free(binding_values); binding_values = NULL;
        xx_mem_free(binding_selected); binding_selected = NULL;
        dll->init_entry = entry;
        dll->initialized = image.start_object == 0u;
        dll->module_flags = image.module_flags;
        xxemul_os2_lx_free_module_image(&image);
    }
    if (!symbol[0]) { *loaded = dll; return XXEMUL_STATUS_OK; }
    status = xxemul_os2_lx_lookup_export(dll->file.bytes, dll->file.size, ordinal ? NULL : symbol,
                                         ordinal, &exported, &found);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!found || !exported.object || exported.object > dll->object_count ||
        (dll->flags[exported.object - 1u] & 0x2004u) != 0x2004u)
        return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    *target = dll->addresses[exported.object - 1u] + exported.offset;
    *loaded = dll;
    return XXEMUL_STATUS_OK;
fail:
    xx_mem_free(binding_values);
    xx_mem_free(binding_selected);
    xxemul_os2_lx_free_module_image(&image);
    if (allocation) {
        for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i)
            if (process->blocks[i].base == allocation) {
                xx_mem_free(process->blocks[i].page_flags);
                memset(&process->blocks[i], 0, sizeof(process->blocks[i]));
                break;
            }
    }
    xxemul_os2_module_file_close(&dll->file);
    xx_mem_free(dll->addresses);
    xx_mem_free(dll->flags);
    memset(dll, 0, sizeof(*dll));
    return status;
}

/* Named shared blocks are shared only within this virtual process; there is
 * no cross-process namespace or host shared-memory mapping. */
static unsigned os2_shared_memory(xxemul_os2 *process, unsigned ordinal, const uint32_t *args, xxemul_status *status)
{
    uint8_t *output = ordinal == 302u ? NULL : os2_memory(process, args[0], 4u);
    const char *name = NULL;
    os2_block *block = NULL;
    uint32_t address, permissions = ordinal == 300u ? args[3] : ordinal == 301u ? args[2] : args[1];
    if (ordinal != 302u && !output) return OS2_INVALID_ADDRESS;
    /* OBJ_ANY permits high addresses; the bounded virtual arena may still
     * satisfy the request in its ordinary low-address range. */
    if (!(permissions & 7u) || (permissions & ~(ordinal == 300u ? 0x417u : 7u))) return OS2_INVALID_PARAMETER;
    if (ordinal == 300u || ordinal == 301u) {
        if (!args[1]) {
            if (ordinal == 300u) { snprintf(process->error, sizeof(process->error), "Unsupported unnamed shared OS/2 memory"); *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; return OS2_INVALID_FUNCTION; }
            return OS2_INVALID_ADDRESS;
        }
        name = os2_string(process, args[1], 256u);
        if (!name) return OS2_INVALID_ADDRESS;
        if (strlen(name) < 11u || !os2_equal_n(name, "\\SHAREMEM\\", 10u)) return 123u;
    }
    for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i) {
        os2_block *candidate = &process->blocks[i];
        if (!candidate->size || !candidate->references) continue;
        if (ordinal == 302u ? candidate->base == args[0] : os2_equal(candidate->name, name)) { block = candidate; break; }
    }
    if (ordinal == 300u) {
        unsigned result;
        if (block) return 183u;
        result = os2_allocate_aligned(process, args[2], permissions, 0x10000u, &address);
        if (result != OS2_OK) return result;
        for (size_t i = 0; i < sizeof(process->blocks) / sizeof(process->blocks[0]); ++i)
            if (process->blocks[i].base == address && process->blocks[i].size) { block = &process->blocks[i]; break; }
        if (!block) return OS2_NOT_ENOUGH_MEMORY;
        block->references = 1u;
        memcpy(block->name, name, strlen(name) + 1u);
        os2_put32(output, address);
        return OS2_OK;
    }
    if (!block) return ordinal == 301u ? 2u : OS2_INVALID_ADDRESS;
    /* Named objects cannot be marked OBJ_GETTABLE; by-address attachment
     * requires that attribute and is not emulated for named objects. */
    if (ordinal == 302u) return OS2_ACCESS_DENIED;
    if ((permissions & 7u) & ~(block->flags & 7u)) return OS2_ACCESS_DENIED;
    if (block->references == UINT32_MAX) return OS2_NOT_ENOUGH_MEMORY;
    ++block->references;
    if (output) os2_put32(output, block->base);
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
        if (found->references > 1u) { --found->references; return OS2_OK; }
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

/* Post an event sem by handle (the serial RX "interrupt"): a manual-reset post
 * that a blocked DosWaitEventSem then observes. Unknown or closed handles are
 * ignored, exactly as a driver drops a notification whose target is gone. */
static void os2_post_event_handle(xxemul_os2 *process, uint32_t handle)
{
    uint32_t index;
    if (handle <= OS2_EVENT_HANDLE_BASE || handle > OS2_EVENT_HANDLE_BASE + OS2_MUTEX_COUNT) return;
    index = handle - OS2_EVENT_HANDLE_BASE - 1u;
    if (!process->events[index].used) return;
    if (process->events[index].posts < UINT16_MAX) ++process->events[index].posts;
}

/* OS/2 has no SIGIO/APC; the faithful async-RX notification is an event
 * semaphore the ASYNC driver posts when characters arrive. There is no real
 * background feeder here, so the UART is sampled whenever the guest waits on or
 * queries a sem: a COM handle that has an associated sem and non-empty receive
 * queue posts it once per empty->data transition (edge-gated by comm_rx_idle,
 * re-armed when the queue drains), so a blocked DosWaitEventSem wakes on RX. */
static void os2_serial_poll(xxemul_os2 *process)
{
    unsigned i;
    for (i = 0; i < OS2_HANDLE_COUNT; ++i) {
        os2_file *file = &process->files[i];
        if (file->comm_port < 0 || file->comm_event_sem == 0u) continue;
        if (xxemul_serial_rx_count(process->emulator, (unsigned)file->comm_port) > 0u) {
            if (file->comm_rx_idle) { os2_post_event_handle(process, file->comm_event_sem); file->comm_rx_idle = 0u; }
        } else {
            file->comm_rx_idle = 1u;
        }
    }
}

#include "xxemul_os2_threads.inc"
#include "xxemul_os2_mux.inc"

/* Named and shared events live in this process's virtual namespace. */
static unsigned os2_semaphore(xxemul_os2 *process, unsigned ordinal, const uint32_t *args, xxemul_status *status)
{
    int event = ordinal <= 330u;
    uint32_t tid = process->threads[process->current_thread].tid;
    uint32_t base = event ? OS2_EVENT_HANDLE_BASE : OS2_MUTEX_HANDLE_BASE;
    uint32_t index;
    uint8_t *out, *out2, *out3;
    const char *name = NULL;
    if (ordinal == 329u || ordinal == 330u) os2_serial_poll(process);
    if (ordinal == 324u || ordinal == 331u) {
        if (args[2] & ~1u) return OS2_INVALID_PARAMETER;
        out = os2_memory(process, args[1], 4u);
        if (!out) return OS2_INVALID_ADDRESS;
        if (args[0]) {
            name = os2_string(process, args[0], 256u);
            if (!name) return OS2_INVALID_ADDRESS;
            if (strlen(name) < 8u || !os2_equal_n(name, "\\SEM32\\", 7u)) return 123u;
            for (index = 0; index < OS2_MUTEX_COUNT; ++index)
                if (event ? (process->events[index].used && process->events[index].name[0] && os2_equal(process->events[index].name, name)) :
                            (process->mutexes[index].used && process->mutexes[index].name[0] && os2_equal(process->mutexes[index].name, name))) return 285u;
        } else if ((args[2] & 1u) && !event) goto unsupported;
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
            process->mutexes[index].owner = args[3] ? tid : 0u;
            process->mutexes[index].abandoned = 0u;
            process->mutexes[index].references = 1u;
            if (name) memcpy(process->mutexes[index].name, name, strlen(name) + 1u);
            else process->mutexes[index].name[0] = 0;
        }
        os2_put32(out, base + index + 1u);
        return OS2_OK;
    }
    if (ordinal == 325u || ordinal == 332u) {
        out = os2_memory(process, args[1], 4u);
        if (!out) return OS2_INVALID_ADDRESS;
        if (args[0]) {
            name = os2_string(process, args[0], 256u);
            if (!name) return OS2_INVALID_ADDRESS;
            if (strlen(name) < 8u || !os2_equal_n(name, "\\SEM32\\", 7u)) return 123u;
            if (os2_get32(out)) return OS2_INVALID_PARAMETER;
            for (index = 0; index < OS2_MUTEX_COUNT; ++index)
                if (event ? (process->events[index].used && process->events[index].name[0] && os2_equal(process->events[index].name, name)) :
                            (process->mutexes[index].used && process->mutexes[index].name[0] && os2_equal(process->mutexes[index].name, name))) break;
            if (index == OS2_MUTEX_COUNT) return 187u;
        } else {
            uint32_t handle = os2_get32(out);
            if (handle <= base || handle > base + OS2_MUTEX_COUNT) return OS2_INVALID_HANDLE;
            index = handle - base - 1u;
            if (event ? !process->events[index].used : !process->mutexes[index].used) return OS2_INVALID_HANDLE;
        }
        if (event ? process->events[index].references == UINT16_MAX : process->mutexes[index].references == UINT16_MAX) return 291u;
        if (event) ++process->events[index].references; else ++process->mutexes[index].references;
        os2_put32(out, base + index + 1u);
        return OS2_OK;
    }
    if (args[0] <= base || args[0] > base + OS2_MUTEX_COUNT) return OS2_INVALID_HANDLE;
    index = args[0] - base - 1u;
    if (event ? !process->events[index].used : !process->mutexes[index].used) return OS2_INVALID_HANDLE;
    switch (ordinal) {
        case 326:
            if (process->events[index].references == 1u && os2_mux_member(process, args[0])) return 301u;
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
            return os2_block_thread(process, ordinal, args[0], args[1]);
        case 330:
            out = os2_memory(process, args[1], 4u);
            if (!out) return OS2_INVALID_ADDRESS;
            os2_put32(out, process->events[index].posts);
            return OS2_OK;
        case 333:
            if (process->mutexes[index].references == 1u && os2_mux_member(process, args[0])) return 301u;
            if (--process->mutexes[index].references == 0) process->mutexes[index].used = 0;
            return OS2_OK;
        case 334:
            if (process->mutexes[index].requests && process->mutexes[index].owner != tid)
                return os2_block_thread(process, ordinal, args[0], args[1]);
            return os2_take_mutex(process, index);
        case 335:
            if (!process->mutexes[index].requests || process->mutexes[index].owner != tid) return OS2_NOT_OWNER;
            --process->mutexes[index].requests;
            return OS2_OK;
        case 336:
            out = os2_memory(process, args[1], 4u);
            out2 = os2_memory(process, args[2], 4u);
            out3 = os2_memory(process, args[3], 4u);
            if (!out || !out2 || !out3) return OS2_INVALID_ADDRESS;
            /* Native OS/2 may retain the last owner even after release. */
            os2_put32(out, process->mutexes[index].owner ? process->pid : 0u);
            os2_put32(out2, process->mutexes[index].owner);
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
        if (d && d[0] == 0xffu && d[1] == 0xffu && (d[5] == 0xf3u || d[5] == 0xfbu) && d[6] == 0u &&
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
        if ((d[5] == 0xf3u || d[5] == 0xfbu) && d[0] == 0xffu && d[1] == 0xffu && d[6] == 0u && candidate_base == base)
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

static unsigned os2_pm_load_menu(xxemul_os2 *p, const uint32_t *a, xxemul_status *status)
{
    const xxemul_os2_resource *resource = NULL;
    xxemul_os2_menu *menu;
    uint8_t *bytes;
    unsigned window = 64u, slot = 16u; int parent_found = 0;
    if (a[1] && a[1] != OS2_MODULE_HANDLE) { *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; return 0u; }
    for (unsigned i = 0; i < 64u; ++i) {
        if (p->pm_windows[i].handle == a[0] && a[0]) parent_found = 1;
        if (!p->pm_windows[i].handle && window == 64u) window = i;
    }
    if (!parent_found) { p->pm_last_error = 0x1001u; return 0u; }
    for (size_t i = 0; i < p->resource_count; ++i)
        if (p->resources[i].type == 3u && p->resources[i].id == a[2]) { resource = &p->resources[i]; break; }
    if (!resource) { p->pm_last_error = 0x100au; return 0u; }
    for (unsigned i = 0; i < 16u; ++i) if (!p->pm_menus[i].decoded) { slot = i; break; }
    if (slot == 16u || window == 64u || p->pm_next_window == 0x00ffffffu) { p->pm_last_error = 0x1003u; return 0u; }
    bytes = os2_memory(p, resource->address, resource->size);
    if (!bytes) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 0u; }
    menu = xx_mem_calloc(1u, sizeof(*menu));
    if (!menu) { p->pm_last_error = 0x1003u; return 0u; }
    if (xxemul_os2_menu_decode(bytes, resource->size, menu) != XXEMUL_STATUS_OK) {
        xx_mem_free(menu); p->pm_last_error = 0x100au; return 0u;
    }
    p->pm_menus[slot].handle = UINT32_C(0x57000000) | ++p->pm_next_window;
    p->pm_menus[slot].parent = a[0]; p->pm_menus[slot].resource_address = resource->address; p->pm_menus[slot].decoded = menu;
    p->pm_windows[window].handle = p->pm_menus[slot].handle; p->pm_windows[window].parent = a[0]; p->pm_windows[window].id = 0x8005u;
    return p->pm_menus[slot].handle;
}

static unsigned os2_pm_send_menu(xxemul_os2 *p, const uint32_t *a, xxemul_status *status)
{
    for (unsigned i = 0; i < 16u; ++i) if (p->pm_menus[i].handle == a[0] && p->pm_menus[i].decoded) {
        xxemul_os2_menu *menu = p->pm_menus[i].decoded;
        if (a[1] == 0x184u) { unsigned count = 0; for (unsigned j = 0; j < menu->item_count; ++j) if (!menu->items[j].menu) ++count; return count; }
        if (a[1] == 0x190u) { unsigned position = 0; for (unsigned j = 0; j < menu->item_count; ++j) if (!menu->items[j].menu && position++ == (a[2] & 0xffffu)) return menu->items[j].id; return 0xffffu; }
        if (a[1] == 0x191u || a[1] == 0x192u) {
            /* The root menu takes priority over descendants with the same ID. */
            for (unsigned pass = 0; pass < ((a[2] >> 16u) ? 2u : 1u); ++pass)
                for (unsigned j = 0; j < menu->item_count; ++j) {
                    xxemul_os2_menu_item *item = &menu->items[j];
                    uint16_t mask = (uint16_t)a[3];
                    if (item->id != (uint16_t)a[2] || (!!item->menu) != (int)pass) continue;
                    if (a[1] == 0x191u) return item->attribute & mask;
                    item->attribute = (uint16_t)((item->attribute & ~mask) | ((a[3] >> 16u) & mask));
                    return 1u;
                }
            return 0u;
        }
        if (a[1] == 0x18bu || a[1] == 0x18cu) {
            for (unsigned j = 0; j < menu->item_count; ++j) {
                const xxemul_os2_menu_item *item = &menu->items[j];
                if (item->id != (a[2] & 0xffffu) || !(item->style & 1u)) continue;
                if (a[1] == 0x18cu) return item->text_length;
                {
                    unsigned capacity = a[2] >> 16u, length = item->text_length;
                    uint8_t *out, *text;
                    if (!capacity) return 0u;
                    if (length >= capacity) length = capacity - 1u;
                    out = os2_memory(p, a[3], length + 1u);
                    text = os2_memory(p, p->pm_menus[i].resource_address + item->text_offset, length);
                    if (!out || (length && !text)) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 0u; }
                    if (length) memcpy(out, text, length);
                    out[length] = 0;
                    return length;
                }
            }
            return 0u;
        }
        break;
    }
    snprintf(p->error, sizeof(p->error), "Unsupported OS/2 WinSendMsg target or message");
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return 0u;
}

#include "xxemul_os2_exec.inc"
#include "xxemul_os2_services.inc"

static unsigned os2_api_call(xxemul_os2 *process, unsigned ordinal, const uint32_t *args, xxemul_status *status)
{
    uint8_t *output, *other;
    os2_file *file;
    switch (ordinal) {
        case 776: { /* WinLoadAccelTable: process-local resource copy. */
            const xxemul_os2_resource *resource = NULL;
            uint16_t count, codepage; uint8_t *input, *copy; unsigned slot = 16u;
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0u;
            if (args[1] && args[1] != OS2_MODULE_HANDLE) { *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; return 0u; }
            for (size_t i = 0; i < process->resource_count; ++i)
                if (process->resources[i].type == 8u && process->resources[i].id == args[2]) { resource = &process->resources[i]; break; }
            if (!resource) { process->pm_last_error = 0x100au; return 0u; }
            input = os2_memory(process, resource->address, resource->size);
            if (!input || xxemul_os2_accel_validate(input, resource->size, &count, &codepage) != XXEMUL_STATUS_OK) {
                process->pm_last_error = 0x100au; return 0u;
            }
            for (unsigned i = 0; i < 16u; ++i) if (!process->pm_accels[i].bytes) { slot = i; break; }
            if (slot == 16u || process->pm_next_accel == 0x00ffffffu) { process->pm_last_error = 0x1003u; return 0u; }
            copy = xx_mem_calloc(resource->size, 1u);
            if (!copy) { process->pm_last_error = 0x1003u; return 0u; }
            memcpy(copy, input, resource->size);
            process->pm_accels[slot].handle = UINT32_C(0x41000000) | ++process->pm_next_accel;
            process->pm_accels[slot].size = resource->size; process->pm_accels[slot].bytes = copy;
            return process->pm_accels[slot].handle;
        }
        case 709: /* WinCopyAccelTable: NULL destination queries the size. */
            for (unsigned i = 0; i < 16u; ++i) if (process->pm_accels[i].bytes && process->pm_accels[i].handle == args[0]) {
                uint32_t length = process->pm_accels[i].size;
                if (!args[1]) return length;
                if (length > args[2]) length = args[2];
                if (!length) return 0u;
                output = os2_memory(process, args[1], length);
                if (!output) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 0u; }
                memcpy(output, process->pm_accels[i].bytes, length); return length;
            }
            process->pm_last_error = 0x101au; return 0u;
        case 723:
            for (unsigned i = 0; i < 16u; ++i) if (process->pm_accels[i].bytes && process->pm_accels[i].handle == args[0]) {
                if (process->pm_queue_accel == args[0]) process->pm_queue_accel = 0u;
                for (unsigned j = 0; j < 64u; ++j) if (process->pm_windows[j].accel == args[0]) process->pm_windows[j].accel = 0u;
                xx_mem_free(process->pm_accels[i].bytes); memset(&process->pm_accels[i], 0, sizeof(process->pm_accels[i])); return 1u;
            }
            process->pm_last_error = 0x101au; return 0u;
        case 798: /* WinQueryAccelTable: process queue or a known frame. */
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0u;
            if (!args[1]) return process->pm_queue_accel;
            for (unsigned i = 0; i < 64u; ++i)
                if (process->pm_windows[i].handle == args[1] && process->pm_windows[i].parent == 1u)
                    return process->pm_windows[i].accel;
            process->pm_last_error = 0x1001u; return 0u;
        case 850: { /* WinSetAccelTable: bind or remove a validated table. */
            int found = !args[1];
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0u;
            for (unsigned i = 0; i < 16u; ++i)
                if (process->pm_accels[i].bytes && process->pm_accels[i].handle == args[1]) found = 1;
            if (!found) { process->pm_last_error = 0x101au; return 0u; }
            if (!args[2]) { if (!process->pm_queue_handle) return 0u; process->pm_queue_accel = args[1]; return 1u; }
            for (unsigned i = 0; i < 64u; ++i)
                if (process->pm_windows[i].handle == args[2] && process->pm_windows[i].parent == 1u) {
                    process->pm_windows[i].accel = args[1]; return 1u;
                }
            process->pm_last_error = 0x1001u; return 0u;
        }
        case 778: return os2_pm_load_menu(process, args, status);
        case 920: return os2_pm_send_menu(process, args, status);
        case 352: /* DosGetResource: resources of the executable. */
        case 572: { /* DosQueryResourceSize */
            if (args[0] && args[0] != OS2_MODULE_HANDLE) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DLL resource lookup");
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return OS2_INVALID_HANDLE;
            }
            output = os2_memory(process, args[3], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            for (size_t i = 0; i < process->resource_count; ++i) {
                const xxemul_os2_resource *resource = &process->resources[i];
                if (resource->type != args[1] || resource->id != args[2]) continue;
                if (ordinal == 352u) {
                    if (process->resource_references[i] == UINT32_MAX) return OS2_NOT_ENOUGH_MEMORY;
                    ++process->resource_references[i]; os2_put32(output, resource->address);
                } else os2_put32(output, resource->size);
                return OS2_OK;
            }
            return OS2_INVALID_PARAMETER;
        }
        case 353: /* DosFreeResource balances a successful acquisition. */
            for (size_t i = 0; i < process->resource_count; ++i)
                if (process->resources[i].address == args[0] && process->resource_references[i]) {
                    --process->resource_references[i]; return OS2_OK;
                }
            return OS2_ACCESS_DENIED;
        case 772: /* Windows created in this process, plus the desktop. */
            if (!process->pm_anchor_active || args[0] != OS2_PM_ANCHOR_HANDLE) return 0u;
            if (args[1] == 1u) return 1u;
            for (unsigned i = 0; i < 64u; ++i) if (process->pm_windows[i].handle == args[1] && args[1]) return 1u;
            return 0u;
        case 899:
            for (unsigned i = 0; i < 64u; ++i)
                if (process->pm_windows[i].handle && process->pm_windows[i].parent == args[0] && process->pm_windows[i].id == args[1])
                    return process->pm_windows[i].handle;
            return 0u;
        case 837:
            for (unsigned i = 0; i < 64u; ++i) if (process->pm_windows[i].handle == args[0] && args[0]) {
                output = os2_memory(process, args[1], 36u);
                if (!output) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 0u; }
                memset(output, 0, 36u);
                os2_put32(output + 4u, (uint32_t)process->pm_windows[i].cy);
                os2_put32(output + 8u, (uint32_t)process->pm_windows[i].cx);
                os2_put32(output + 12u, (uint32_t)process->pm_windows[i].y);
                os2_put32(output + 16u, (uint32_t)process->pm_windows[i].x);
                os2_put32(output + 24u, args[0]);
                return 1u;
            }
            return 0u;
        case 908:
            snprintf(process->error, sizeof(process->error), "Unsupported OS/2 WinCreateStdWindow and PM guest callbacks");
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 0u;
        case 925: { /* WinQueryClassInfo: private per-process classes. */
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
            process->pm_queue_accel = 0u;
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
            for (unsigned i = 0u; i < OS2_THREAD_LIMIT; ++i) memset(process->threads[i].tls + index * 4u, 0, count * 4u);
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
        case 37: return os2_session(process, args);
        case 280: return os2_wait_child(process, args);
        case 283: return os2_exec(process, args);
        case 286: return os2_beep(process, args[0], args[1]);
        case 323: return os2_app_type(process, args[0], args[1]);
        case 362:
            output = os2_memory(process, args[0], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            os2_put32(output, XXEMUL_DOS_AUDIO_PIT_HZ);
            return OS2_OK;
        case 363: {
            uint64_t ticks = process->timer_ticks + os2_timer_clocks(process->elapsed_ms);
            output = os2_memory(process, args[0], 8u);
            if (!output) return OS2_INVALID_ADDRESS;
            os2_put32(output, (uint32_t)ticks);
            os2_put32(output + 4u, (uint32_t)(ticks >> 32u));
            return OS2_OK;
        }
        case 209: return os2_file_limit(process, args[0]);
        case 212: return OS2_OK; /* No popup delivery for console processes. */
        case 232:
            if (process->critical_depth == UINT_MAX) return OS2_NESTING_TOO_DEEP;
            ++process->critical_depth;
            return OS2_OK;
        case 233:
            if (process->critical_depth) --process->critical_depth;
            return OS2_OK;
        case 236: return os2_set_priority(process, args);
        case 237: case 238: return os2_suspend_thread(process, args[0], ordinal == 238u);
        case 311: return os2_create_thread(process, args);
        case 337: case 338: case 339: case 340: case 341: case 342: case 343:
            return os2_mux_call(process, ordinal, args);
        case 349: return os2_wait_thread(process, args);
        case 220:
            if (!os2_disk_root(process, args[0])) return OS2_INVALID_DRIVE;
            process->current_disk = args[0];
            return OS2_OK;
        case 225:
            output = os2_memory(process, args[0], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            os2_put32(output, 0u);
            return OS2_OK;
        case 228: return os2_search_path(process, args);
        case 255: return os2_set_dir(process, args[0]);
        case 258:
        case 259:
        case 270:
        case 271: return os2_file_action(process, ordinal, args);
        case 277: return os2_query_attach(process, args);
        case 428: return os2_file_locks(process, args);
        case 219: {
            char path[4096];
            uint8_t *input;
            uint16_t attributes;
            time_t creation_time = 0, access_time = 0, write_time = 0;
            int creation_set, access_set, write_set;
            unsigned rc;
            if (args[1] != 1u) return OS2_INVALID_LEVEL;
            if (args[3] < 24u) return OS2_BUFFER_OVERFLOW;
            input = os2_memory(process, args[2], 24u);
            if (!input) return OS2_INVALID_ADDRESS;
            if (args[4]) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DosSetPathInfo options");
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return OS2_INVALID_FUNCTION;
            }
            creation_set = os2_parse_dos_datetime(input, &creation_time);
            access_set = os2_parse_dos_datetime(input + 4u, &access_time);
            write_set = os2_parse_dos_datetime(input + 8u, &write_time);
            if (creation_set < 0 || access_set < 0 || write_set < 0) return OS2_INVALID_PARAMETER;
            if (os2_get32(input + 20u) & ~0x27u) return OS2_INVALID_PARAMETER;
            attributes = (uint16_t)os2_get32(input + 20u);
            {
                const char *relative = NULL, *guest = os2_string(process, args[0], OS2_PATH_MAX);
                struct xxemul_fat *image = guest ? os2_drive_image(process, guest, &relative) : NULL;
                if (image) {
                    uint16_t ferr = xxemul_fat_set_attributes(image, relative, (uint16_t)(attributes & 0x27u));
                    if (!ferr && write_set) {
                        xxemul_fat_file *fat_file = NULL;
                        if (xxemul_fat_file_open(image, relative, XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE, &fat_file) == XXEMUL_FAT_OK) {
                            struct tm *lt = localtime(&write_time);
                            if (lt && lt->tm_year + 1900 >= 1980 && lt->tm_year + 1900 <= 2107) {
                                uint16_t date = (uint16_t)((((lt->tm_year + 1900 - 1980)) << 9) | ((lt->tm_mon + 1) << 5) | lt->tm_mday);
                                uint16_t tm_t = (uint16_t)((lt->tm_hour << 11) | (lt->tm_min << 5) | (lt->tm_sec / 2));
                                xxemul_fat_file_set_time(fat_file, date, tm_t);
                            }
                            xxemul_fat_file_close(fat_file);
                        }
                    }
                    return os2_fat_rc(ferr);
                }
            }
            rc = os2_file_path(process, args[0], path, sizeof(path), 0);
            if (rc != OS2_OK) return rc;
            if (creation_set && !xxemul_host_file_set_creation_time(path, (int64_t)creation_time)) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 creation timestamp on this host");
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return OS2_INVALID_FUNCTION;
            }
            if (access_set || write_set) {
#if defined(_WIN32)
                struct _stat64 info;
                struct __utimbuf64 times;
                wchar_t wide_buffer[260];
                wchar_t *wide = xxemul_host_native_path(path, wide_buffer, 260);
                if (!wide) return OS2_ACCESS_DENIED;
                if (_wstat64(wide, &info) != 0) {
                    if (wide != wide_buffer) free(wide);
                    return OS2_ACCESS_DENIED;
                }
                times.actime = access_set ? (__time64_t)access_time : info.st_atime;
                times.modtime = write_set ? (__time64_t)write_time : info.st_mtime;
                int ok = _wutime64(wide, &times) == 0;
                if (wide != wide_buffer) free(wide);
                if (!ok) return OS2_ACCESS_DENIED;
#else
                struct stat info;
                struct utimbuf times;
                if (stat(path, &info) != 0) return OS2_ACCESS_DENIED;
                times.actime = access_set ? access_time : info.st_atime;
                times.modtime = write_set ? write_time : info.st_mtime;
                if (utime(path, &times) != 0) return OS2_ACCESS_DENIED;
#endif
            }
            return xxemul_host_file_dos_attributes(path, &attributes, 1) ? OS2_OK : OS2_ACCESS_DENIED;
        }
        case 223: {
            char path[4096];
            xx_io_device *io;
            unsigned rc;
            const char *relative = NULL, *guest = os2_string(process, args[0], OS2_PATH_MAX);
            struct xxemul_fat *image = guest ? os2_drive_image(process, guest, &relative) : NULL;
            if (image) {
                xxemul_fat_file *fat_file = NULL;
                uint16_t ferr = xxemul_fat_file_open(image, relative, XXEMUL_FAT_O_READ, &fat_file);
                if (ferr) return os2_fat_rc(ferr);
                io = xxemul_fat_file_as_io(fat_file);
                if (!io) { xxemul_fat_file_close(fat_file); return OS2_ACCESS_DENIED; }
                rc = os2_query_file(process, io, args[1], args[2], args[3], NULL);
                xx_io_close(io);
                return rc;
            }
            rc = os2_file_path(process, args[0], path, sizeof(path), 0);
            if (rc != OS2_OK) return rc;
            io = xxemul_host_file_open(path, "rb");
            if (!io) return OS2_ACCESS_DENIED;
            rc = os2_query_file(process, io, args[1], args[2], args[3], path);
            xx_io_close(io);
            return rc;
        }
        case 224:
            file = os2_handle(process, args[0]);
            if (!file) return OS2_INVALID_HANDLE;
            output = os2_memory(process, args[1], 4u);
            other = os2_memory(process, args[2], 4u);
            if (!output || !other) return OS2_INVALID_ADDRESS;
            os2_put32(output, file->pipe ? 2u : file->io ? 0u : 1u);
            os2_put32(other, file->io || file->pipe ? 0u : 0x80u);
            return OS2_OK;
        case 239: return os2_create_pipe(process, args);
        case 227: return os2_scan_environment(process, args[0], args[1]);
        case 229: return os2_sleep(process, args[0]);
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
        case 263:
        case 265: return os2_find_next_or_close(process, ordinal, args);
        case 264: return os2_find_first(process, args, status);
        case 260: return os2_dup(process, args[0], args[1]);
        case 272:
            file = os2_handle(process, args[0]);
            if (!file || !file->io) return OS2_INVALID_HANDLE;
            if (file->access == 0u) return OS2_ACCESS_DENIED;
            return xx_io_resize(file->io, args[1]) == 0 ? OS2_OK : OS2_WRITE_FAULT;
        case 273: return os2_open(process, args);
        case 274: return os2_query_dir(process, args);
        case 275:
            output = os2_memory(process, args[0], 4u);
            other = os2_memory(process, args[1], 4u);
            if (!output || !other) return OS2_INVALID_ADDRESS;
            os2_put32(output, process->current_disk);
            {
                uint32_t map = 4u; /* C: is the working directory */
                for (unsigned i = 0; i < 26u; ++i)
                    if (process->drive_roots[i] || process->drive_images[i]) map |= UINT32_C(1) << i;
                os2_put32(other, map);
            }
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
            return os2_query_file(process, file->io, args[1], args[2], args[3], NULL);
        case 281: return os2_transfer(process, args, 0, status);
        case 282: return os2_transfer(process, args, 1, status);
        case 284: return os2_devioctl(process, args);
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
        case 300:
        case 301:
        case 302: return os2_shared_memory(process, ordinal, args, status);
        case 304:
        case 305:
        case 306: return os2_memory_info(process, ordinal, args);
        case 312:
            output = args[0] ? os2_memory(process, args[0], 4u) : NULL;
            other = args[1] ? os2_memory(process, args[1], 4u) : NULL;
            if ((args[0] && !output) || (args[1] && !other)) return OS2_INVALID_ADDRESS;
            if (output) os2_put32(output, xxemul_os2_tib(process));
            if (other) os2_put32(other, process->arena + OS2_PIB_OFFSET);
            return OS2_OK;
        case 319: {
            const char *name = os2_string(process, args[0], OS2_PATH_MAX);
            output = os2_memory(process, args[1], 4u);
            if (!name || !output) return OS2_INVALID_ADDRESS;
            if (os2_equal(name, "DOSCALLS") || os2_equal(name, "DOSCALLS.DLL")) os2_put32(output, OS2_DOSCALLS_HANDLE);
            else if (os2_equal(name, "SESMGR") || os2_equal(name, "SESMGR.DLL")) os2_put32(output, OS2_SESSION_MODULE);
            else if (os2_equal(name, "QUECALLS") || os2_equal(name, "QUECALLS.DLL")) os2_put32(output, OS2_QUEUE_MODULE);
            else if (os2_equal(name, "NLS") || os2_equal(name, "NLS.DLL")) os2_put32(output, OS2_NLS_HANDLE);
            else if (os2_equal(name, process->module_path) || os2_equal(name, process->module_path + 3u)) os2_put32(output, OS2_MODULE_HANDLE);
            else return OS2_MODULE_NOT_FOUND;
            return OS2_OK;
        }
        case 320: {
            const char *name = args[0] == OS2_MODULE_HANDLE ? process->module_path : args[0] == OS2_DOSCALLS_HANDLE ? "C:\\OS2\\DLL\\DOSCALLS.DLL" :
                               args[0] == OS2_NLS_HANDLE ? "C:\\OS2\\DLL\\NLS.DLL" : args[0] == OS2_QUEUE_MODULE ? "C:\\OS2\\DLL\\QUECALLS.DLL" :
                               args[0] == OS2_SESSION_MODULE ? "C:\\OS2\\DLL\\SESMGR.DLL" : NULL;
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
            const char *module = args[0] == OS2_DOSCALLS_HANDLE ? "DOSCALLS" : args[0] == OS2_NLS_HANDLE ? "NLS" : args[0] == OS2_QUEUE_MODULE ? "QUECALLS" :
                                 args[0] == OS2_SESSION_MODULE ? "SESMGR" : NULL;
            const char *name = args[1] == 0u ? os2_string(process, args[2], 256u) : NULL;
            uint32_t target;
            output = os2_memory(process, args[3], 4u);
            if (!output || (args[1] == 0u && !name)) return OS2_INVALID_ADDRESS;
            if (!module && args[0] > OS2_GUEST_DLL_HANDLE_BASE && args[0] <= OS2_GUEST_DLL_HANDLE_BASE + OS2_GUEST_DLL_LIMIT) {
                os2_guest_dll *dll = &process->dlls[args[0] - OS2_GUEST_DLL_HANDLE_BASE - 1u];
                xxemul_os2_lx_export exported;
                bool found = false;
                xxemul_status lookup;
                if (!dll->file.bytes || !dll->initialized) return OS2_INVALID_HANDLE;
                lookup = xxemul_os2_lx_lookup_export(dll->file.bytes, dll->file.size, name, args[1], &exported, &found);
                if (lookup != XXEMUL_STATUS_OK || !found) return OS2_PROCEDURE_NOT_FOUND;
                if (!exported.object || exported.object > dll->object_count ||
                    !(dll->flags[exported.object - 1u] & 0x2000u)) {
                    snprintf(process->error, sizeof(process->error), "Unsupported segmented OS/2 DLL export");
                    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    return OS2_INVALID_FUNCTION;
                }
                os2_put32(output, dll->addresses[exported.object - 1u] + exported.offset);
                return OS2_OK;
            }
            if (!module) return args[0] == OS2_MODULE_HANDLE ? OS2_PROCEDURE_NOT_FOUND : OS2_INVALID_HANDLE;
            if (args[1] > UINT16_MAX || !os2_lookup_api(module, name, (uint16_t)args[1])) return OS2_PROCEDURE_NOT_FOUND;
            if (xxemul_os2_import(process->emulator, module, name, (uint16_t)args[1], &target) != XXEMUL_STATUS_OK) return OS2_NOT_ENOUGH_MEMORY;
            os2_put32(output, target);
            return OS2_OK;
        }
        case 322: {
            uint32_t *count = args[0] == OS2_DOSCALLS_HANDLE ? &process->doscalls_load_count :
                              args[0] == OS2_NLS_HANDLE ? &process->nls_load_count : args[0] == OS2_QUEUE_MODULE ? &process->queue_load_count :
                              args[0] == OS2_SESSION_MODULE ? &process->session_load_count : NULL;
            if (!count) {
                if (args[0] > OS2_GUEST_DLL_HANDLE_BASE && args[0] <= OS2_GUEST_DLL_HANDLE_BASE + OS2_GUEST_DLL_LIMIT) {
                    snprintf(process->error, sizeof(process->error), "Unsupported OS/2 guest DLL unload and termination");
                    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    return OS2_INVALID_FUNCTION;
                }
                return OS2_INVALID_HANDLE;
            }
            if (!*count) return OS2_INVALID_HANDLE;
            --*count;
            return OS2_OK;
        }
        case 348: return os2_query_system(process, args);
        case 354:
        case 355:
            output = os2_memory(process, args[0], 8u);
            if (!output) return OS2_INVALID_ADDRESS;
            other = os2_memory(process, xxemul_os2_tib(process), 4u);
            if (ordinal == 354u) {
                os2_put32(output, os2_get32(other));
                os2_put32(other, args[0]);
            } else {
                if (os2_get32(other) != args[0]) return OS2_INVALID_PARAMETER;
                os2_put32(other, os2_get32(output));
            }
            return OS2_OK;
        case 380:
        case 381:
            output = os2_memory(process, args[0], 4u);
            if (!output) return OS2_INVALID_ADDRESS;
            if (ordinal == 380u) {
                if (process->must_complete_count == UINT32_MAX) return OS2_NESTING_TOO_DEEP;
                ++process->must_complete_count;
            } else {
                if (!process->must_complete_count) return OS2_ALREADY_RESET;
                --process->must_complete_count;
            }
            os2_put32(output, process->must_complete_count);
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
    return api == &os2_signal16_apis[0] || api == &os2_signal16_apis[1] ||
           api == &os2_kbd16_apis[0] || api == &os2_kbd16_apis[1] || api == &os2_kbd16_apis[2] ||
           api == &os2_vio16_apis[0] || api == &os2_vio16_apis[1] || api == &os2_vio16_apis[2] ||
           api == &os2_vio16_apis[3] || api == &os2_vio16_apis[4] || api == &os2_vio16_apis[5];
}

/* Model the 80x25 console mode exposed by VioGetMode. */
static void os2_vio_tty_cursor(xxemul_os2 *process, const uint8_t *data, size_t length)
{
    os2_vio_ansi_feed(&process->vio_ansi, process->vio_cells, &process->vio_row, &process->vio_column, data, length, 0);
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
    uint16_t deliver_signal = 0u, deliver_argument = 0u;
    unsigned frame_size = thunk->api == &os2_signal16_apis[0] || thunk->api == &os2_vio16_apis[4] ? 20u : thunk->api == &os2_vio16_apis[3] ? 18u : thunk->api == &os2_vio16_apis[2] ? 14u :
                          thunk->api == &os2_kbd16_apis[1] || thunk->api == &os2_kbd16_apis[2] ||
                          thunk->api == &os2_vio16_apis[1] || thunk->api == &os2_vio16_apis[5] ? 10u : 12u;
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
    if (thunk->api == &os2_signal16_apis[0]) {
        uint16_t signal = handle, action = value;
        uint16_t previous_action_off = (uint16_t)(frame[8] | ((uint16_t)frame[9] << 8u));
        uint16_t previous_action_sel = (uint16_t)(frame[10] | ((uint16_t)frame[11] << 8u));
        uint16_t previous_handler_off = (uint16_t)(frame[12] | ((uint16_t)frame[13] << 8u));
        uint16_t previous_handler_sel = (uint16_t)(frame[14] | ((uint16_t)frame[15] << 8u));
        uint8_t *previous_action = NULL, *previous_handler = NULL;
        if (signal == 0u || signal == 2u || signal > 7u) result = 209u;
        else if (action > 4u) result = OS2_INVALID_FUNCTION;
        else if (action == 2u && signal < 5u) {
            snprintf(process->error, sizeof(process->error), "Unsupported OS/2 keyboard or termination signal delivery");
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else {
            if (action != 4u && (previous_action_sel || previous_action_off) &&
                !(previous_action = os2_far_memory(process, previous_action_sel, previous_action_off, 2u, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (action != 4u && (previous_handler_sel || previous_handler_off) &&
                !(previous_handler = os2_far_memory(process, previous_handler_sel, previous_handler_off, 4u, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (action == 2u) {
                xxemul_x86_segment_cache handler_cs;
                rc = xxemul_x86_load_segment(emu, XXEMUL_X86_CS, selector);
                handler_cs = emu->dos_segments[XXEMUL_X86_CS];
                emu->dos_segments[XXEMUL_X86_CS] = old_cs; emu->x86.segment[XXEMUL_X86_CS] = old_selector; emu->mode = old_mode;
                if (rc != XXEMUL_STATUS_OK || off > handler_cs.limit || (handler_cs.flags & 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            }
            if (action != 4u) {
                if (previous_action) { previous_action[0] = (uint8_t)process->signal16[signal].action; previous_action[1] = 0; }
                if (previous_handler) {
                    previous_handler[0] = (uint8_t)process->signal16[signal].offset;
                    previous_handler[1] = (uint8_t)(process->signal16[signal].offset >> 8u);
                    previous_handler[2] = (uint8_t)process->signal16[signal].selector;
                    previous_handler[3] = (uint8_t)(process->signal16[signal].selector >> 8u);
                }
                process->signal16[signal].action = action;
                process->signal16[signal].offset = action == 2u ? off : 0u;
                process->signal16[signal].selector = action == 2u ? selector : 0u;
            }
        }
    } else if (thunk->api == &os2_signal16_apis[1]) {
        if (selector != 1u) result = OS2_INVALID_PROCID; /* Only this process exists. */
        else if (off > 1u) result = OS2_INVALID_FUNCTION;
        else if (value > 2u) result = 186u;
        else if (process->signal16[value + 5u].action == 3u) result = 156u;
        else if (process->signal16[value + 5u].action == 2u) {
            if (process->signal16_call.active) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            deliver_signal = value + 5u;
            deliver_argument = handle;
        }
    } else if (thunk->api == &os2_kbd16_apis[1]) {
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
    } else if (thunk->api == &os2_vio16_apis[5]) {
        uint16_t column = (uint16_t)(frame[6] | ((uint16_t)frame[7] << 8u));
        uint16_t row = (uint16_t)(frame[8] | ((uint16_t)frame[9] << 8u));
        if (handle) result = 436u;
        else if (row >= 25u) result = 358u;
        else if (column >= 80u) result = 359u;
        else { process->vio_row = row; process->vio_column = column; }
    } else if (thunk->api == &os2_vio16_apis[4]) {
        uint16_t cell_off = (uint16_t)(frame[6] | ((uint16_t)frame[7] << 8u));
        uint16_t cell_sel = (uint16_t)(frame[8] | ((uint16_t)frame[9] << 8u));
        unsigned lines = frame[10] | ((unsigned)frame[11] << 8u);
        unsigned right = frame[12] | ((unsigned)frame[13] << 8u);
        unsigned bottom = frame[14] | ((unsigned)frame[15] << 8u);
        unsigned left = frame[16] | ((unsigned)frame[17] << 8u);
        unsigned top = frame[18] | ((unsigned)frame[19] << 8u);
        if (handle) result = 436u;
        else {
            if (top > 24u) top = 24u;
            if (bottom > 24u) bottom = 24u;
            if (left > 79u) left = 79u;
            if (right > 79u) right = 79u;
            if (top > bottom) result = 358u;
            else if (left > right) result = 359u;
            else if (lines) {
                uint8_t *fill;
                if (cell_off == 0xffffu || !(fill = os2_far_memory(process, cell_sel, cell_off, 2u, 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (lines > bottom - top + 1u) lines = bottom - top + 1u;
                for (unsigned r = top; r + lines <= bottom; ++r)
                    memmove(process->vio_cells + (r * 80u + left) * 2u,
                            process->vio_cells + ((r + lines) * 80u + left) * 2u, (right - left + 1u) * 2u);
                for (unsigned r = bottom + 1u - lines; r <= bottom; ++r)
                    for (unsigned c = left; c <= right; ++c) {
                        size_t i = ((size_t)r * 80u + c) * 2u;
                        process->vio_cells[i] = fill[0]; process->vio_cells[i + 1u] = fill[1];
                    }
            }
        }
    } else if (thunk->api == &os2_vio16_apis[3]) {
        uint16_t column = (uint16_t)(frame[6] | ((uint16_t)frame[7] << 8u));
        uint16_t row = (uint16_t)(frame[8] | ((uint16_t)frame[9] << 8u));
        uint16_t length_off = (uint16_t)(frame[10] | ((uint16_t)frame[11] << 8u));
        uint16_t length_sel = (uint16_t)(frame[12] | ((uint16_t)frame[13] << 8u));
        uint8_t *length_ptr, *destination = NULL;
        if (handle) result = 436u;
        else if (row >= 25u) result = 358u;
        else if (column >= 80u) result = 359u;
        else if (length_off == 0xffffu || !(length_ptr = os2_far_memory(process, length_sel, length_off, 2u, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else {
            size_t start = ((size_t)row * 80u + column) * 2u;
            size_t count = (size_t)length_ptr[0] | ((size_t)length_ptr[1] << 8u);
            if (count > sizeof(process->vio_cells) - start) count = sizeof(process->vio_cells) - start;
            if (count && ((size_t)off + count > 0x10000u || !(destination = os2_far_memory(process, selector, off, count, 1))))
                return XXEMUL_STATUS_ADDRESS_FAULT;
            if (count) memcpy(destination, process->vio_cells + start, count);
            length_ptr[0] = (uint8_t)count; length_ptr[1] = (uint8_t)(count >> 8u);
        }
    } else if (thunk->api == &os2_vio16_apis[2]) {
        uint8_t *row, *column;
        uint16_t column_off = (uint16_t)(frame[6] | ((uint16_t)frame[7] << 8u));
        uint16_t column_sel = (uint16_t)(frame[8] | ((uint16_t)frame[9] << 8u));
        if (handle) result = 436u;
        else if (!(row = os2_far_memory(process, selector, off, 2u, 1)) ||
                 !(column = os2_far_memory(process, column_sel, column_off, 2u, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else { row[0] = (uint8_t)process->vio_row; row[1] = (uint8_t)(process->vio_row >> 8u);
               column[0] = (uint8_t)process->vio_column; column[1] = (uint8_t)(process->vio_column >> 8u); }
    } else if (thunk->api == &os2_vio16_apis[1]) {
        if (handle) result = 436u; /* ERROR_VIO_INVALID_HANDLE */
        else if (!(data = os2_far_memory(process, selector, off, 2u, 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else {
            uint16_t requested = (uint16_t)(data[0] | ((uint16_t)data[1] << 8u));
            if (requested < 2u) result = 438u; /* ERROR_VIO_INVALID_LENGTH */
            else {
                /* FAPI uses the two-byte-packed 34-byte layout. The console
                 * has no guest physical aperture or saved video-state buffer. */
                uint8_t mode[34] = {0,0,1,4,80,0,25,0,0x80,2,0x90,1,0,0};
                size_t returned = requested < sizeof(mode) ? requested : sizeof(mode);
                if (!(data = os2_far_memory(process, selector, off, returned, 1))) return XXEMUL_STATUS_ADDRESS_FAULT;
                mode[0] = (uint8_t)returned; mode[1] = (uint8_t)(returned >> 8u);
                memcpy(data, mode, returned);
            }
        }
    } else {
        if (handle) result = 436u; /* ERROR_VIO_INVALID_HANDLE */
        else if (value && !(data = os2_far_memory(process, selector, off, value, 0))) return XXEMUL_STATUS_ADDRESS_FAULT;
        else if (value && !xxemul_emit_output(emu, 1, data, value) &&
                 fwrite(data, 1u, value, stdout) != value) result = OS2_WRITE_FAULT;
        else if (value) os2_vio_tty_cursor(process, data, value);
    }
    rc = xxemul_x86_load_segment(emu, XXEMUL_X86_CS, cs);
    if (rc != XXEMUL_STATUS_OK) return rc;
    emu->x86.ip = ip;
    if (ss.flags & 4u) emu->x86.gpr[XXEMUL_X86_RSP] = sp + frame_size;
    else emu->x86.gpr[XXEMUL_X86_RSP] = (emu->x86.gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | ((sp + frame_size) & 0xffffu);
    emu->x86.gpr[XXEMUL_X86_RAX] = (emu->x86.gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | result;
    if (deliver_signal) {
        uint32_t current_sp = (uint32_t)emu->x86.gpr[XXEMUL_X86_RSP];
        uint32_t frame_sp = (ss.flags & 4u) ? current_sp : current_sp & 0xffffu;
        uint64_t callback_linear, sentinel = (uint64_t)process->arena + 12u;
        uint8_t *callback;
        if (frame_sp < 8u || frame_sp - 1u > ss.limit || sentinel < old_cs.base || sentinel - old_cs.base > 0xffffu ||
            xxemul_x86_linear_address(emu, XXEMUL_X86_SS, frame_sp - 8u, &callback_linear) != XXEMUL_STATUS_OK ||
            callback_linear > UINT32_MAX || !(callback = os2_memory(process, (uint32_t)callback_linear, 8u)))
            return XXEMUL_STATUS_ADDRESS_FAULT;
        process->signal16_call.active = 1;
        process->signal16_call.segmented = emu->x86_segmented;
        process->signal16_call.mode = emu->mode;
        process->signal16_call.saved = emu->x86;
        memcpy(process->signal16_call.segments, emu->dos_segments, sizeof(process->signal16_call.segments));
        callback[0] = (uint8_t)(sentinel - old_cs.base); callback[1] = (uint8_t)((sentinel - old_cs.base) >> 8u);
        callback[2] = (uint8_t)old_selector; callback[3] = (uint8_t)(old_selector >> 8u);
        callback[4] = (uint8_t)deliver_signal; callback[5] = 0;
        callback[6] = (uint8_t)deliver_argument; callback[7] = (uint8_t)(deliver_argument >> 8u);
        rc = xxemul_x86_load_segment(emu, XXEMUL_X86_CS, process->signal16[deliver_signal].selector);
        if (rc != XXEMUL_STATUS_OK) { process->signal16_call.active = 0; return rc; }
        emu->x86.ip = process->signal16[deliver_signal].offset;
        if (ss.flags & 4u) emu->x86.gpr[XXEMUL_X86_RSP] = frame_sp - 8u;
        else emu->x86.gpr[XXEMUL_X86_RSP] = (emu->x86.gpr[XXEMUL_X86_RSP] & ~UINT64_C(0xffff)) | (frame_sp - 8u);
    }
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
    if (!process->exit_handler_count) {
        process->draining = process->running != 0u;
        return process->draining ? XXEMUL_STATUS_OK : XXEMUL_STATUS_HALTED;
    }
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

/* Minimal invisible, zero-control standard windows. The callback stack and
 * CREATESTRUCT/SWP live below the caller's stack until both guest callbacks
 * have returned. Reentrant creation and nontrivial frame controls remain
 * unsupported rather than being reported as successfully created. */
static xxemul_status os2_pm_begin_create(xxemul_os2 *p, const uint32_t *a, uint32_t sp, uint32_t return_ip)
{
    xxemul *e = p->emulator;
    const char *name;
    uint8_t *flags, *scratch, *frame;
    uint32_t procedure = 0, scratch_address, first = 64u, second = 64u, create_flags;
    uint64_t csbase, ssbase;
    if (p->pm_create.stage || !p->pm_anchor_active || !p->pm_queue_handle || a[0] != 1u || a[1] || a[5] || !a[2] || !a[3] || !a[8]) goto unsupported;
    flags = os2_memory(p, a[2], 4u);
    name = os2_string(p, a[3], 256u);
    if (!flags || !name || !os2_memory(p, a[8], 4u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    create_flags = os2_get32(flags);
    if ((create_flags & (4u | 0x8000u)) && (!a[6] || a[6] == OS2_MODULE_HANDLE)) {
        int menu_found = !(create_flags & 4u), accel_found = !(create_flags & 0x8000u);
        for (size_t i = 0; i < p->resource_count; ++i) if (p->resources[i].id == a[7]) {
            if (p->resources[i].type == 3u) menu_found = 1;
            if (p->resources[i].type == 8u) accel_found = 1;
        }
        if (!menu_found || !accel_found) {
            p->pm_last_error = 0x100au; /* PMERR_RESOURCE_NOT_FOUND */
            os2_put32(os2_memory(p, a[8], 4u), 0u);
            e->x86.gpr[XXEMUL_X86_RAX] = 0u; e->x86.gpr[XXEMUL_X86_RSP] = sp + 4u; e->x86.ip = return_ip;
            return XXEMUL_STATUS_OK;
        }
    }
    if ((create_flags & ~4u) || (a[4] && !os2_string(p, a[4], 256u))) goto unsupported;
    for (unsigned i = 0; i < p->pm_class_count; ++i)
        if (!strcmp(p->pm_classes[i].name, name) && !p->pm_classes[i].extra) { procedure = p->pm_classes[i].procedure; break; }
    if (!procedure || !os2_memory(p, procedure, 1u) || sp < p->stack_begin + 128u ||
        xxemul_x86_get_segment_base(e, XXEMUL_X86_CS, &csbase) != XXEMUL_STATUS_OK ||
        xxemul_x86_get_segment_base(e, XXEMUL_X86_SS, &ssbase) != XXEMUL_STATUS_OK || csbase || ssbase) goto unsupported;
    for (unsigned i = 0; i < 64u; ++i) if (!p->pm_windows[i].handle) { if (first == 64u) first = i; else { second = i; break; } }
    if (second == 64u || p->pm_next_window > 0x00fffffdu) {
        /* Exhaustion is an ordinary guest-visible allocation failure. */
        p->pm_last_error = 0x1003u;
        os2_put32(os2_memory(p, a[8], 4u), 0u);
        e->x86.gpr[XXEMUL_X86_RAX] = 0u; e->x86.gpr[XXEMUL_X86_RSP] = sp + 4u; e->x86.ip = return_ip;
        return XXEMUL_STATUS_OK;
    }
    scratch_address = sp - 108u;
    scratch = os2_memory(p, scratch_address, 88u);
    frame = os2_memory(p, scratch_address - 20u, 20u);
    if (!scratch || !frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(scratch, 0, 88u);
    p->pm_create.frame = UINT32_C(0x57000000) | ++p->pm_next_window;
    p->pm_create.client = UINT32_C(0x57000000) | ++p->pm_next_window;
    p->pm_windows[first].handle = p->pm_create.frame; p->pm_windows[first].parent = 1u; p->pm_windows[first].id = a[7];
    p->pm_windows[second].handle = p->pm_create.client; p->pm_windows[second].parent = p->pm_create.frame; p->pm_windows[second].id = 0x8008u;
    p->pm_windows[second].procedure = procedure;
    if (create_flags & 4u) {
        uint32_t menu_args[3] = {p->pm_create.frame, a[6], a[7]};
        xxemul_status menu_status = XXEMUL_STATUS_OK;
        if (!os2_pm_load_menu(p, menu_args, &menu_status)) {
            memset(&p->pm_windows[first], 0, sizeof(p->pm_windows[first]));
            memset(&p->pm_windows[second], 0, sizeof(p->pm_windows[second]));
            if (menu_status != XXEMUL_STATUS_OK) return menu_status;
            os2_put32(os2_memory(p, a[8], 4u), 0u);
            e->x86.gpr[XXEMUL_X86_RAX] = 0u; e->x86.gpr[XXEMUL_X86_RSP] = sp + 4u; e->x86.ip = return_ip;
            return XXEMUL_STATUS_OK;
        }
    }
    p->pm_create.sp = sp; p->pm_create.return_ip = return_ip; p->pm_create.procedure = procedure;
    p->pm_create.output = a[8]; p->pm_create.scratch = scratch_address; p->pm_create.stage = 1u;
    /* OS/2 CREATESTRUCT fields, followed by a 36-byte SWP. */
    os2_put32(scratch + 8u, 0x8008u); os2_put32(scratch + 12u, 3u);
    os2_put32(scratch + 16u, p->pm_create.frame); os2_put32(scratch + 40u, a[4]);
    os2_put32(scratch + 44u, a[3]); os2_put32(scratch + 48u, p->pm_create.frame);
    os2_put32(frame, p->arena + 4u); os2_put32(frame + 4u, p->pm_create.client);
    os2_put32(frame + 8u, 1u); os2_put32(frame + 12u, 0u); os2_put32(frame + 16u, scratch_address);
    e->x86.gpr[XXEMUL_X86_RSP] = scratch_address - 20u; e->x86.ip = procedure;
    return XXEMUL_STATUS_OK;
unsupported:
    snprintf(p->error, sizeof(p->error), "Unsupported OS/2 WinCreateStdWindow flags, parent or callback configuration");
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status os2_pm_resume_create(xxemul_os2 *p)
{
    xxemul *e = p->emulator;
    if (p->pm_create.stage == 3u) {
        for (unsigned i = 0; i < 64u; ++i)
            if (p->pm_windows[i].handle && (p->pm_windows[i].handle == p->pm_create.client || p->pm_windows[i].handle == p->pm_create.frame ||
                                            (p->pm_create.frame && p->pm_windows[i].parent == p->pm_create.frame))) {
                for (unsigned j = 0; j < 16u; ++j) if (p->pm_menus[j].handle == p->pm_windows[i].handle) {
                    xx_mem_free(p->pm_menus[j].decoded); memset(&p->pm_menus[j], 0, sizeof(p->pm_menus[j]));
                }
                memset(&p->pm_windows[i], 0, sizeof(p->pm_windows[i]));
            }
        e->x86.gpr[XXEMUL_X86_RAX] = 1u; e->x86.gpr[XXEMUL_X86_RSP] = p->pm_create.sp + 4u;
        e->x86.ip = p->pm_create.return_ip; p->pm_create.stage = 0u;
        return XXEMUL_STATUS_OK;
    }
    uint8_t *scratch = os2_memory(p, p->pm_create.scratch, 88u);
    uint8_t *frame = os2_memory(p, p->pm_create.scratch - 20u, 20u);
    uint8_t *out = os2_memory(p, p->pm_create.output, 4u);
    uint32_t result = (uint32_t)e->x86.gpr[XXEMUL_X86_RAX];
    if (!scratch || !frame || !out) {
        for (unsigned i = 0; i < 64u; ++i)
            if (p->pm_windows[i].handle && (p->pm_windows[i].handle == p->pm_create.frame || p->pm_windows[i].handle == p->pm_create.client ||
                                            p->pm_windows[i].parent == p->pm_create.frame)) {
                for (unsigned j = 0; j < 16u; ++j) if (p->pm_menus[j].handle == p->pm_windows[i].handle) {
                    xx_mem_free(p->pm_menus[j].decoded); memset(&p->pm_menus[j], 0, sizeof(p->pm_menus[j]));
                }
                memset(&p->pm_windows[i], 0, sizeof(p->pm_windows[i]));
            }
        p->pm_create.stage = 0u;
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (p->pm_create.stage == 1u && !result) {
        uint8_t *swp = scratch + 52u;
        os2_put32(swp, 3u); os2_put32(swp + 20u, 3u); os2_put32(swp + 24u, p->pm_create.client);
        os2_put32(frame, p->arena + 4u); os2_put32(frame + 4u, p->pm_create.client);
        os2_put32(frame + 8u, 8u); os2_put32(frame + 12u, p->pm_create.scratch + 52u); os2_put32(frame + 16u, 0u);
        p->pm_create.stage = 2u; e->x86.gpr[XXEMUL_X86_RSP] = p->pm_create.scratch - 20u; e->x86.ip = p->pm_create.procedure;
        return XXEMUL_STATUS_OK;
    }
    if (p->pm_create.stage == 1u) {
        for (unsigned i = 0; i < 64u; ++i) if (p->pm_windows[i].handle &&
            (p->pm_windows[i].handle == p->pm_create.frame || p->pm_windows[i].handle == p->pm_create.client || p->pm_windows[i].parent == p->pm_create.frame)) {
            for (unsigned j = 0; j < 16u; ++j) if (p->pm_menus[j].handle == p->pm_windows[i].handle) {
                xx_mem_free(p->pm_menus[j].decoded); memset(&p->pm_menus[j], 0, sizeof(p->pm_menus[j]));
            }
            memset(&p->pm_windows[i], 0, sizeof(p->pm_windows[i]));
        }
        os2_put32(out, 0u); e->x86.gpr[XXEMUL_X86_RAX] = 0u;
    } else {
        uint8_t *swp = scratch + 52u;
        for (unsigned i = 0; i < 64u; ++i) if (p->pm_windows[i].handle == p->pm_create.client) {
            p->pm_windows[i].cy = (int32_t)os2_get32(swp + 4u); p->pm_windows[i].cx = (int32_t)os2_get32(swp + 8u);
            p->pm_windows[i].y = (int32_t)os2_get32(swp + 12u); p->pm_windows[i].x = (int32_t)os2_get32(swp + 16u);
        }
        os2_put32(out, p->pm_create.client); e->x86.gpr[XXEMUL_X86_RAX] = p->pm_create.frame;
    }
    e->x86.gpr[XXEMUL_X86_RSP] = p->pm_create.sp + 4u; e->x86.ip = p->pm_create.return_ip; p->pm_create.stage = 0u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status os2_pm_begin_destroy(xxemul_os2 *p, uint32_t hwnd, uint32_t sp, uint32_t return_ip)
{
    xxemul *e = p->emulator;
    uint32_t client = 0, procedure = 0, parent = 0;
    uint64_t csbase, ssbase;
    uint8_t *frame;
    if (p->pm_create.stage) goto unsupported;
    for (unsigned i = 0; i < 64u; ++i) if (p->pm_windows[i].handle == hwnd && hwnd) {
        parent = p->pm_windows[i].parent;
        if (p->pm_windows[i].procedure) { client = hwnd; procedure = p->pm_windows[i].procedure; }
        break;
    }
    if (!parent) {
        p->pm_last_error = 0x1001u; e->x86.gpr[XXEMUL_X86_RAX] = 0u;
        e->x86.gpr[XXEMUL_X86_RSP] = sp + 4u; e->x86.ip = return_ip;
        return XXEMUL_STATUS_OK;
    }
    if (!client) for (unsigned i = 0; i < 64u; ++i)
        if (p->pm_windows[i].handle && p->pm_windows[i].parent == hwnd && p->pm_windows[i].procedure) {
            client = p->pm_windows[i].handle; procedure = p->pm_windows[i].procedure; break;
        }
    if (!client) { /* Frame after its client has already been destroyed. */
        for (unsigned i = 0; i < 64u; ++i) if (p->pm_windows[i].handle &&
            (p->pm_windows[i].handle == hwnd || p->pm_windows[i].parent == hwnd)) {
            for (unsigned j = 0; j < 16u; ++j) if (p->pm_menus[j].handle == p->pm_windows[i].handle) {
                xx_mem_free(p->pm_menus[j].decoded); memset(&p->pm_menus[j], 0, sizeof(p->pm_menus[j]));
            }
            memset(&p->pm_windows[i], 0, sizeof(p->pm_windows[i]));
        }
        e->x86.gpr[XXEMUL_X86_RAX] = 1u; e->x86.gpr[XXEMUL_X86_RSP] = sp + 4u; e->x86.ip = return_ip;
        return XXEMUL_STATUS_OK;
    }
    if (sp < p->stack_begin + 20u || !os2_memory(p, procedure, 1u) ||
        xxemul_x86_get_segment_base(e, XXEMUL_X86_CS, &csbase) != XXEMUL_STATUS_OK ||
        xxemul_x86_get_segment_base(e, XXEMUL_X86_SS, &ssbase) != XXEMUL_STATUS_OK || csbase || ssbase) goto unsupported;
    frame = os2_memory(p, sp - 20u, 20u);
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    p->pm_create.sp = sp; p->pm_create.return_ip = return_ip; p->pm_create.client = client;
    p->pm_create.frame = client == hwnd ? 0u : hwnd; p->pm_create.stage = 3u;
    os2_put32(frame, p->arena + 4u); os2_put32(frame + 4u, client); os2_put32(frame + 8u, 2u);
    os2_put32(frame + 12u, 0u); os2_put32(frame + 16u, 0u);
    e->x86.gpr[XXEMUL_X86_RSP] = sp - 20u; e->x86.ip = procedure;
    return XXEMUL_STATUS_OK;
unsupported:
    snprintf(p->error, sizeof(p->error), "Unsupported OS/2 nested or segmented window destruction");
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status os2_begin_dll_init(xxemul_os2 *process, os2_guest_dll *dll, uint32_t target,
                                         uint32_t load_output, uint32_t load_return_ip)
{
    xxemul *emulator = process->emulator;
    uint32_t sp = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RSP];
    uint8_t *frame;
    if (process->dll_init.active) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (sp < 12u || (emulator->x86_segmented && (emulator->dos_segments[XXEMUL_X86_CS].base != 0 ||
        emulator->dos_segments[XXEMUL_X86_SS].base != 0)) || !(frame = os2_memory(process, sp - 12u, 12u)))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    process->dll_init.active = 1;
    process->dll_init.index = (unsigned)(dll - process->dlls);
    process->dll_init.target = target;
    process->dll_init.load_output = load_output;
    process->dll_init.load_return_ip = load_return_ip;
    process->dll_init.saved = emulator->x86;
    process->dll_init.mode = emulator->mode;
    process->dll_init.segmented = emulator->x86_segmented;
    memcpy(process->dll_init.segments, emulator->dos_segments, sizeof(process->dll_init.segments));
    os2_put32(frame, process->arena + 8u);
    os2_put32(frame + 4u, OS2_GUEST_DLL_HANDLE_BASE + process->dll_init.index + 1u);
    os2_put32(frame + 8u, 0u);
    memset(emulator->x86.gpr, 0, sizeof(emulator->x86.gpr));
    emulator->x86.gpr[XXEMUL_X86_RSP] = sp - 12u;
    emulator->x86.ip = dll->init_entry;
    return XXEMUL_STATUS_OK;
}

#define OS2_INFO_REFRESH_MASK 4095u

uint64_t xxemul_os2_fast_budget(const xxemul_os2 *process, uint64_t limit)
{
    if (!process->started || process->running || process->thread_count > 1u) return 0u;
    if (process->info_allocation) {
        /* The refresh on the next multiple runs before that instruction. */
        uint32_t budget = OS2_INFO_REFRESH_MASK - (process->info_refresh_count & OS2_INFO_REFRESH_MASK);
        if (limit > budget) return budget;
    }
    return limit;
}

void xxemul_os2_fast_commit(xxemul_os2 *process, uint64_t count)
{
    process->executed = 1;
    process->timer_ticks += count;
    if (process->info_allocation) process->info_refresh_count += (uint32_t)count;
}

int xxemul_os2_fast_code(const xxemul_os2 *process, uint64_t ip, uint64_t *low, uint64_t *high)
{
    /* Process and callback returns start at the arena. All import slots
     * follow them, including the slots assigned to 16-bit calls. */
    const uint64_t first = process->arena;
    const uint64_t end = first + OS2_THUNK_OFFSET + process->import_count * OS2_THUNK_STRIDE;
    if (ip < first) {
        if (*high > first) *high = first;
    } else if (ip >= end) {
        if (*low < end) *low = end;
    } else return 0;
    return 1;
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
    ++process->timer_ticks;
    if (process->running && os2_step_child(process, status)) {
        if (info) info->address = info->next_address = ip;
        return 1;
    }
    if (ip == process->arena + 20u && process->current_thread) {
        *status = os2_finish_thread(process, 0u);
        if (info) { info->address = ip; info->next_address = emulator->x86.ip; }
        return 1;
    }
    if (os2_yield_thread(process, status)) {
        if (info) { info->address = ip; info->next_address = emulator->x86.ip; }
        return 1;
    }
    if (process->info_allocation && (++process->info_refresh_count & OS2_INFO_REFRESH_MASK) == 0u)
        os2_refresh_infoseg(process);
    if (ip == process->arena + 16u && process->exception_depth) {
        *status = os2_next_exception_handler(process, 1);
        if (info) { info->address = ip; info->next_address = emulator->x86.ip; }
        return 1;
    }
    if (ip == process->arena + 12u && process->signal16_call.active) {
        emulator->x86 = process->signal16_call.saved;
        emulator->mode = process->signal16_call.mode;
        emulator->x86_segmented = process->signal16_call.segmented;
        memcpy(emulator->dos_segments, process->signal16_call.segments, sizeof(process->signal16_call.segments));
        process->signal16_call.active = 0;
        *status = XXEMUL_STATUS_OK;
        if (info) { info->address = ip; info->next_address = emulator->x86.ip; }
        return 1;
    }
    if (ip == process->arena + 8u && process->dll_init.active) {
        uint32_t ok = (uint32_t)emulator->x86.gpr[XXEMUL_X86_RAX];
        unsigned index = process->dll_init.index;
        uint32_t target = process->dll_init.target;
        uint32_t load_output = process->dll_init.load_output;
        uint32_t load_return_ip = process->dll_init.load_return_ip;
        emulator->x86 = process->dll_init.saved;
        emulator->mode = process->dll_init.mode;
        emulator->x86_segmented = process->dll_init.segmented;
        memcpy(emulator->dos_segments, process->dll_init.segments, sizeof(process->dll_init.segments));
        process->dll_init.active = 0;
        if (!ok) {
            snprintf(process->error, sizeof(process->error), "OS/2 DLL initializer failed for %s", process->dlls[index].name);
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else {
            process->dlls[index].initialized = 1u;
            if (load_output) {
                os2_put32(os2_memory(process, load_output, 4u), OS2_GUEST_DLL_HANDLE_BASE + index + 1u);
                emulator->x86.gpr[XXEMUL_X86_RAX] = 0;
                emulator->x86.gpr[XXEMUL_X86_RSP] += 4u;
                emulator->x86.ip = load_return_ip;
            } else emulator->x86.ip = target;
            *status = XXEMUL_STATUS_OK;
        }
        if (info) { info->address = ip; info->next_address = emulator->x86.ip; }
        return 1;
    }
    if (ip == process->arena + 4u && process->pm_create.stage) {
        *status = os2_pm_resume_create(process);
        if (info) { info->address = ip; info->next_address = emulator->x86.ip; }
        return 1;
    }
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
        char label[540];
        uint32_t target = 0;
        os2_guest_dll *dll = NULL;
        xxemul_status load_status;
        memcpy(label, thunk->label, strlen(thunk->label) + 1u);
        if (process->dll_init.active) {
            snprintf(process->error, sizeof(process->error), "Unsupported nested OS/2 DLL initialization for %s", label);
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        }
        process->error[0] = 0;
        load_status = os2_lazy_dll_export(process, label, &target, &dll);
        if (load_status == XXEMUL_STATUS_OK &&
            (!emulator->x86_segmented || emulator->dos_segments[XXEMUL_X86_CS].base == 0)) {
            if (!dll->initialized) {
                *status = os2_begin_dll_init(process, dll, target, 0u, 0u);
                if (*status != XXEMUL_STATUS_OK) return 1;
            } else emulator->x86.ip = target;
            if (info) info->next_address = emulator->x86.ip;
            *status = XXEMUL_STATUS_OK;
            return 1;
        }
        if (!process->error[0])
            snprintf(process->error, sizeof(process->error), "Unsupported OS/2 import %s (DLL load status %u)", label,
                     (unsigned)load_status);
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
    if (thunk->api == os2_lookup_api("DOSCALLS", NULL, 318u)) {
        const char *name = os2_string(process, arguments[2], 256u);
        uint8_t *output = os2_memory(process, arguments[3], 4u);
        uint8_t *error = arguments[1] ? os2_memory(process, arguments[0], arguments[1]) : NULL;
        os2_guest_dll *dll = NULL;
        char label[260];
        uint32_t unused = 0;
        xxemul_status load_status;
        if (!name || !output || (arguments[1] && !error)) result = OS2_INVALID_ADDRESS;
        else if (strchr(name, '!') || strlen(name) >= 255u) result = OS2_INVALID_PARAMETER;
        else if (os2_equal(name, "DOSCALLS") || os2_equal(name, "DOSCALLS.DLL") ||
                 os2_equal(name, "SESMGR") || os2_equal(name, "SESMGR.DLL") ||
                 os2_equal(name, "QUECALLS") || os2_equal(name, "QUECALLS.DLL") ||
                 os2_equal(name, "NLS") || os2_equal(name, "NLS.DLL")) {
            int is_queue = os2_equal_n(name, "QUE", 3u);
            int is_nls = os2_equal_n(name, "NLS", 3u);
            int is_session = os2_equal_n(name, "SES", 3u);
            uint32_t *count = is_session ? &process->session_load_count : is_queue ? &process->queue_load_count : is_nls ? &process->nls_load_count : &process->doscalls_load_count;
            if (*count == UINT32_MAX) result = OS2_NOT_ENOUGH_MEMORY;
            else { ++*count; os2_put32(output, is_session ? OS2_SESSION_MODULE : is_queue ? OS2_QUEUE_MODULE : is_nls ? OS2_NLS_HANDLE : OS2_DOSCALLS_HANDLE); result = OS2_OK; }
        }
        else if (process->dll_init.active) {
            snprintf(process->error, sizeof(process->error), "Unsupported nested OS/2 DosLoadModule %s", name);
            *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return 1;
        } else {
            snprintf(label, sizeof(label), "%s!", name);
            load_status = os2_lazy_dll_export(process, label, &unused, &dll);
            if (load_status == XXEMUL_STATUS_IO_ERROR) {
                if (error && arguments[1]) {
                    size_t n = strlen(name);
                    if (n >= arguments[1]) n = arguments[1] - 1u;
                    memcpy(error, name, n); error[n] = 0;
                }
                result = 2u; /* ERROR_FILE_NOT_FOUND */
            } else if (load_status != XXEMUL_STATUS_OK) {
                snprintf(process->error, sizeof(process->error), "Unsupported OS/2 DosLoadModule %s (status %u)", name, (unsigned)load_status);
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return 1;
            } else if (!dll->initialized) {
                *status = os2_begin_dll_init(process, dll, 0u, arguments[3], return_ip);
                if (info) info->next_address = emulator->x86.ip;
                return 1;
            } else {
                os2_put32(output, OS2_GUEST_DLL_HANDLE_BASE + (unsigned)(dll - process->dlls) + 1u);
                result = OS2_OK;
            }
        }
        emulator->x86.gpr[XXEMUL_X86_RSP] = sp + 4u;
        emulator->x86.gpr[XXEMUL_X86_RAX] = result;
        emulator->x86.ip = return_ip;
        *status = XXEMUL_STATUS_OK;
        if (info) info->next_address = return_ip;
        return 1;
    }
    if (thunk->api->ordinal == 356u) {
        *status = os2_raise_exception(process, arguments[0], sp, return_ip);
        if (info) info->next_address = emulator->x86.ip;
        return 1;
    }
    if (!strcmp(thunk->api->name, "WinDestroyWindow")) {
        *status = os2_pm_begin_destroy(process, arguments[0], sp, return_ip);
        if (info) info->next_address = emulator->x86.ip;
        return 1;
    }
    if (!strcmp(thunk->api->name, "WinCreateStdWindow")) {
        *status = os2_pm_begin_create(process, arguments, sp, return_ip);
        if (info) info->next_address = emulator->x86.ip;
        return 1;
    }
    if (thunk->api->ordinal == 234u && !arguments[0] && process->thread_count > 1u) {
        *status = os2_finish_thread(process, arguments[1]);
        if (info) info->next_address = emulator->x86.ip;
        return 1;
    }
    if (thunk->api->ordinal == 296u && arguments[0] == 3u && process->terminating) {
        *status = os2_next_exit_handler(process, info);
        return 1;
    }
    *status = XXEMUL_STATUS_OK;
    if (thunk->api == os2_lookup_api("QUECALLS", NULL, thunk->api->ordinal)) {
        result = os2_queue_call(process, thunk->api->ordinal, arguments);
        /* A blocking queue read can now wait for a session's termination notice. */
        if (result == 342u && !arguments[5]) {
            for (unsigned i = 0u; i < OS2_CHILD_LIMIT; ++i)
                if (process->children[i].machine && process->children[i].queue == arguments[0]) return 1;
        }
    } else result = os2_api_call(process, thunk->api->ordinal, arguments, status);
    os2_thread *thread = process->threads + process->current_thread;
    if (result == OS2_THREAD_PENDING && thread->wait) return 1;
    if (thread->wait && thread->wait != 229u) thread->wait = 0u;
    if (*status == XXEMUL_STATUS_HALTED && thunk->api->ordinal == 234u && (process->exit_handler_count || process->running)) {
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

uint32_t xxemul_os2_tib(const xxemul_os2 *process) { return process->threads[process->current_thread].tib; }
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
