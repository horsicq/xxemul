/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_WINDOWS_H
#define XXEMUL_WINDOWS_H

#include "xxemul/xxemul.h"
#include "xxemul/xxemul_devices.h"

#include <stddef.h>
#include <stdint.h>

typedef struct xxemul_windows xxemul_windows;
int xxemul_windows_ia64_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status);
#define XXEMUL_WINDOWS_SINGLE_STEP_FAULT UINT32_C(0x80000004)
/* User-mode mapping of KUSER_SHARED_DATA. Every real NT process sees a
 * read-only page at this fixed address; protectors read NtBuildNumber and the
 * version fields from it instead of calling an API. */
#define XXEMUL_WINDOWS_KUSER_SHARED_ADDRESS UINT64_C(0x7ffe0000)
#define XXEMUL_WINDOWS_KUSER_SHARED_SIZE UINT64_C(0x1000)
/* Serve the synthetic KUSER_SHARED_DATA bytes. Return 1 when the range was
 * handled; 0 lets the caller fall through to the normal memory model. */
int xxemul_windows_kuser_shared_read(const xxemul_windows *process, uint64_t address, void *buffer, size_t size);

/* Largest stack that is kept in the flat region. */
#define XXEMUL_WINDOWS_FLAT_STACK_MAX UINT64_C(0x4000000)

/* Arguments exclude the executable name. The working directory confines
 * guest file I/O; both paths must remain valid until this call returns. */
xxemul_windows *xxemul_windows_create(xxemul *emulator, const char *program_path, const char *working_directory, const char *const *arguments, size_t argument_count,
                                      xxemul_status *status);
/* Attach any disk images requested before the Windows process was created. */
void xxemul_windows_apply_pending_images(xxemul *emulator);
/* Names and values are borrowed for this call; the process owns any stored
 * guest environment data. */
xxemul_status xxemul_windows_set_environment(xxemul_windows *process, const char *name, const char *value);
/* Use the emulator's DEP setting for a process that already exists. */
void xxemul_windows_apply_dep(xxemul_windows *process);
int xxemul_windows_command_line(xxemul_windows *process, const char *text);
xxemul_status xxemul_windows_attach_registry_file(xxemul_windows *process, const char *path);
xxemul_status xxemul_windows_export_registry_file(xxemul_windows *process, const char *guest_directory);
xxemul_status xxemul_windows_scratch_process_enable(xxemul_windows *process, const xxemul_windows_scratch_config *config);
xxemul_status xxemul_windows_scratch_process_visit(xxemul_windows *process, xxemul_windows_scratch_visitor visitor, void *user);
xxemul_status xxemul_windows_scratch_process_list(xxemul_windows *process, const char *guest_directory,
                                                 xxemul_windows_scratch_file_visitor visitor, void *user);
xxemul_status xxemul_windows_registry_process_visit(xxemul_windows *process, xxemul_windows_registry_visitor visitor, void *user);
xxemul_status xxemul_windows_scratch_process_validate_host_path(xxemul_windows *process, const char *path);
xxemul_status xxemul_windows_scratch_process_require_fresh(xxemul_windows *process, const char *guest_directory);
xxemul_status xxemul_windows_scratch_process_commit(xxemul_windows *process, const char *destination);
xxemul_status xxemul_windows_scratch_process_discard(xxemul_windows *process);
void xxemul_windows_destroy(xxemul_windows *process);
void xxemul_windows_flush_output(xxemul_windows *process);

/* Call before normal x86/ARM instruction decoding. A nonzero return means
 * the guest PC was a synthetic Windows API thunk and status is authoritative. */
int xxemul_windows_step_quiet(xxemul_windows *process);
int xxemul_windows_try_crt_return(xxemul_windows *process, xxemul_status *status);

typedef struct xxemul_windows_page {
    uint64_t allocation;
    uint32_t protect;
    uint16_t initial_protect;
    uint16_t copied; /* A write gave the process its own copy of this image or view page. */
    uint32_t state, type;
} xxemul_windows_page;

/* Services of the x86 fast path (xxemul_x86_fast.inc). */
typedef struct xxemul_windows_fast_view {
    const xxemul_windows_page *pages;
    uint64_t span;   /* bytes of guest memory described by pages */
    uint64_t budget; /* instructions before the next periodic service */
} xxemul_windows_fast_view;
int xxemul_windows_fast_begin(const xxemul_windows *process, xxemul_windows_fast_view *view);
uint8_t *xxemul_windows_fast_stack_page(xxemul_windows *process, uint64_t page);
int xxemul_windows_fast_code(const xxemul_windows *process, uint64_t ip, uint64_t *low, uint64_t *high);
void xxemul_windows_fast_commit(xxemul_windows *process, uint64_t count);
int xxemul_windows_fast_begin_arm(const xxemul_windows *process, xxemul_windows_fast_view *view);
void xxemul_windows_fast_commit_arm(xxemul_windows *process, uint64_t count);
int xxemul_windows_loop_head(const uint8_t *code);
int xxemul_windows_take_input(xxemul_windows *owner);
int xxemul_windows_try_step(xxemul_windows *process, xxemul_step_info *info, xxemul_status *status);
uint64_t xxemul_windows_run_byte_loop(xxemul_windows *process, uint64_t budget);
xxemul_status xxemul_windows_syscall(xxemul_windows *process, uint64_t *next_ip, xxemul_step_info *info);
xxemul_status xxemul_windows_after_exit(xxemul_windows *process);
/* A synthetic API thunk address (including a truncated x64 alias) dispatches
 * before any instruction fetch, so the fetch-permission pre-check must treat
 * it as executable even when no guest memory backs the address. */
int xxemul_windows_is_api_thunk(xxemul_windows *process, uint64_t address);
int xxemul_windows_is_runtime_sentinel(xxemul_windows *process, uint64_t address);
/* Dispatch guest x86 SEH/VEH faults; debugger-owned breakpoints are stopped
 * by the adapters before instruction execution and never enter this path. */
int xxemul_windows_try_exception(xxemul_windows *process, const xxemul_x86_state *before, xxemul_status status, xxemul_step_info *info);
int xxemul_windows_try_arm_exception(xxemul_windows *process, const xxemul_arm_state *before, xxemul_status status, xxemul_step_info *info);

/* FS (x86) and GS (x86-64) base for TEB-relative memory operands. */
uint64_t xxemul_windows_segment_base(const xxemul_windows *process, uint8_t segment_index);
uint64_t xxemul_windows_teb_address(const xxemul_windows *process);
uint32_t xxemul_windows_exit_code(const xxemul_windows *process);
/* Internal debugger/test access to a live child referenced by a process handle. */
xxemul *xxemul_windows_child_emulator(xxemul_windows *process, uint64_t handle);
void xxemul_windows_device_enable(xxemul_windows *process);
xxemul_status xxemul_windows_device_frame(xxemul_windows *process, xxemul_devices *devices);
xxemul_status xxemul_windows_device_event(xxemul_windows *process, const xxemul_input_event *event);
int xxemul_windows_is_console(const xxemul_windows *process);
xxemul_status xxemul_windows_object_snapshot(xxemul_windows *process, xxemul_windows_gui_object *out, size_t capacity, size_t *count);
xxemul_status xxemul_windows_object_event(xxemul_windows *process, const char *uuid, const xxemul_input_event *event);
xxemul_status xxemul_windows_drop_event(xxemul_windows *process, int32_t x, int32_t y, const char *const *paths, size_t count);
xxemul_status xxemul_windows_object_activate(xxemul_windows *process, const char *uuid);
xxemul_status xxemul_windows_object_request_close(xxemul_windows *process, const char *uuid);
xxemul_status xxemul_windows_object_set_check_state(xxemul_windows *process, const char *uuid, unsigned state);
xxemul_status xxemul_windows_object_create(xxemul_windows *process, const xxemul_windows_gui_create_options *options,
                                          char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE]);
xxemul_status xxemul_windows_object_destroy(xxemul_windows *process, const char *uuid);
/* Guest access policy; debugger/loader reads remain privileged. access is
 * Windows AV parameter 0(read),1(write),8(execute). */
int xxemul_windows_memory_access(xxemul_windows *, uint64_t, uint64_t, unsigned, int);
/* Publish completed writes through shared, non-copy-on-write mapped views. */
void xxemul_windows_mapping_write(xxemul_windows *, uint64_t address, const void *buffer, size_t size);
/* Copies to or from committed memory outside the flat region; 0 when not ours. */
int xxemul_windows_sparse_copy(xxemul_windows *, uint64_t address, void *buffer, size_t size, int write);

/* Bounded scalar calls into the same guest Windows process. Widths describe
 * argument values, not host C types: x86 lays out 4/8-byte stack values;
 * Windows x64 uses 8-byte ABI slots. All pointers must already be guest VAs. */
#define XXEMUL_WINDOWS_NATIVE_STDCALL UINT32_C(1)
#define XXEMUL_WINDOWS_NATIVE_CDECL UINT32_C(2)
#define XXEMUL_WINDOWS_NATIVE_WIN64 UINT32_C(3)
#define XXEMUL_WINDOWS_NATIVE_VALIDATE UINT32_C(0)
#define XXEMUL_WINDOWS_NATIVE_LOAD UINT32_C(1)
#define XXEMUL_WINDOWS_NATIVE_INITIALIZE UINT32_C(2)
#define XXEMUL_WINDOWS_NATIVE_RESOLVE UINT32_C(3)
#define XXEMUL_WINDOWS_NATIVE_CALL UINT32_C(4)
#define XXEMUL_WINDOWS_NATIVE_COMPLETE UINT32_C(5)
typedef struct xxemul_windows_native_call {
    const char *module;
    const char *entry; /* Exact export name, or #decimal ordinal. */
    const uint64_t *arguments;
    const uint8_t *argument_widths; /* 4 or 8 for every argument. */
    size_t argument_count;          /* At most 16. */
    uint32_t convention;
    uint8_t return_width;       /* 0=void, 4=EAX, 8=RAX or x86 EDX:EAX. */
    uint64_t instruction_limit; /* Shared by loading, initialization and call. */
} xxemul_windows_native_call;
typedef struct xxemul_windows_native_result {
    xxemul_status status;
    uint32_t phase, last_error, stopped_thread_id;
    uint64_t value, instructions, module_base, entry_address;
    xxemul_x86_state stopped_state;
    char diagnostic[192];
} xxemul_windows_native_result;
/* Return bits are meaningful only for OK. Caller CPU/x87 state is restored;
 * guest memory, TLS, output and LastError effects remain. Incomplete native
 * execution makes subsequent calls fail closed. Loader/bridge reentry fails.
 * Native callbacks execute guest instructions; reverse managed callbacks and
 * non-scalar marshalling are not provided by this service. */
xxemul_status xxemul_windows_invoke_native(xxemul_windows *process, const xxemul_windows_native_call *call, xxemul_windows_native_result *result);
xxemul_status xxemul_windows_post_input(xxemul_windows *process, uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam);
/* Returns a borrowed import name when address is a synthetic API thunk. */
const char *xxemul_windows_thunk_name(const xxemul *emulator, uint64_t address);
const char *xxemul_windows_thunk_qualified_name(const xxemul *emulator, uint64_t address);

#endif
