/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_XXEMUL_DEX_RUNTIME_H
#define XXEMUL_XXEMUL_DEX_RUNTIME_H

#include "xxemul_dex.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xxemul_dex_vm xxemul_dex_vm;

typedef enum xxemul_dex_value_kind {
    XXEMUL_DEX_VALUE_VOID = 0,
    XXEMUL_DEX_VALUE_WORD = 1,
    XXEMUL_DEX_VALUE_WIDE = 2,
    XXEMUL_DEX_VALUE_OBJECT = 3
} xxemul_dex_value_kind;

typedef struct xxemul_dex_value {
    uint64_t value;
    xxemul_dex_value_kind kind;
} xxemul_dex_value;

/** Arguments contain Dalvik 32-bit register words, including the receiver
 * for non-static methods and low/high words for wide parameters. A callback
 * must explicitly handle an external method or return a failure status. */
typedef xxemul_status (*xxemul_dex_external_callback)(void *context, xxemul_dex_vm *vm, const xxemul_dex_method_info *method, const uint32_t *argument_words,
                                                      size_t argument_word_count, xxemul_dex_value *result);

/** Optionally model a resolved method, including one with a DEX body. Runs
 * after argument/receiver checks and class initialization. Set handled=true
 * only when the method was implemented; handled=false and OK continues normal
 * execution and ignores result. Failures always stop the invocation. Handled
 * return values undergo the same kind/reference checks as external calls. */
typedef xxemul_status (*xxemul_dex_intercept_callback)(void *context, xxemul_dex_vm *vm, const xxemul_dex_method_info *method, const uint32_t *argument_words,
                                                       size_t argument_word_count, xxemul_dex_value *result, bool *handled);

typedef void (*xxemul_dex_trace_callback)(void *context, const xxemul_dex_method_info *method, uint32_t pc, const char *mnemonic);

/** Supply an explicit relationship for external classes whose hierarchy is
 * absent from the DEX files. Return positive for assignable, zero for
 * incompatible, or negative when unknown. DEX-defined hierarchy is always
 * checked first. */
typedef int (*xxemul_dex_assignability_callback)(void *context, const char *source_descriptor, const char *destination_descriptor);

/** Optionally model reads of external static fields. Return a failure status
 * for unknown fields. Values are Dalvik words, wide words, or references as
 * specified by the field descriptor. */
typedef xxemul_status (*xxemul_dex_static_field_callback)(void *context, const char *owner, const char *name, const char *descriptor, uint64_t *value);

typedef struct xxemul_dex_vm_config {
    /** Zero selects 100000 instructions per invocation. Includes callees
     * and class initializers. */
    uint64_t max_instructions;
    /** Zero selects 128 frames; values above 128 are rejected. The bounded
     * recursive interpreter reserves headroom for ordinary host stacks. */
    uint32_t max_call_depth;
    /** Zero selects 16 MiB of tracked heap allocations. */
    size_t max_heap_bytes;
    xxemul_dex_external_callback external_callback;
    void *external_context;
    xxemul_dex_trace_callback trace_callback;
    void *trace_context;
    xxemul_dex_assignability_callback assignability_callback;
    void *assignability_context;
    xxemul_dex_intercept_callback intercept_callback;
    void *intercept_context;
    xxemul_dex_static_field_callback static_field_callback;
    void *static_field_context;
} xxemul_dex_vm_config;

typedef struct xxemul_dex_result {
    xxemul_status status;
    uint64_t value;
    xxemul_dex_value_kind value_kind;
    uint64_t instructions;
    size_t method_index;
    /** Byte offset from the method's first instruction. */
    uint32_t pc;
    char diagnostic[256];
} xxemul_dex_result;

/** Single-controller debugger for one live invocation. The program must
 * outlive the session. Start creates its own VM and stops before the first
 * instruction, possibly in a class initializer. No external callbacks run.
 * Arguments use the normal Dalvik word convention and are consumed by start.
 * A zero instruction limit selects the normal VM default. */
typedef struct xxemul_dex_debug xxemul_dex_debug;
typedef struct xxemul_dex_frame {
    size_t method_index;
    uint32_t pc; /* Byte offset within the method. */
    uint16_t register_count;
    const uint32_t *registers; /* Borrowed until step or destroy. */
} xxemul_dex_frame;

XXEMUL_API xxemul_dex_debug *xxemul_dex_debug_start(const xxemul_dex_program *program, size_t method_index, const uint32_t *words,
                                                    size_t count, uint64_t limit, xxemul_status *status);
XXEMUL_API void xxemul_dex_debug_destroy(xxemul_dex_debug *debug);
/** Execute one Dalvik instruction, entering calls. OK means stopped before
 * the next instruction. HALTED means normal return. Other failures are final.
 * The result reports the last PC, executed count, return value or diagnostic. */
XXEMUL_API xxemul_status xxemul_dex_debug_step(xxemul_dex_debug *debug);
XXEMUL_API const xxemul_dex_result *xxemul_dex_debug_result(const xxemul_dex_debug *debug);
/** Depth zero is the current frame. Suspended callers retain the invoke PC.
 * Only the current frame can be edited. All register values are raw words. */
XXEMUL_API int xxemul_dex_debug_frame_at(const xxemul_dex_debug *debug, size_t depth, xxemul_dex_frame *frame);
/** True for an instruction start, excluding payloads and operand words.
 * Optional end receives the exclusive byte offset of the next payload or
 * method end. Looking up an unvisited method leaves the VM heap untouched. */
XXEMUL_API int xxemul_dex_debug_instruction(xxemul_dex_debug *debug, size_t method_index, uint32_t pc, uint32_t *end);
XXEMUL_API xxemul_status xxemul_dex_debug_set_register(xxemul_dex_debug *debug, size_t index, uint32_t value);

/** The program must outlive the VM. Heap and static fields persist across
 * invokes; each invocation receives a fresh instruction budget. */
XXEMUL_API xxemul_dex_vm *xxemul_dex_vm_create(const xxemul_dex_program *program, const xxemul_dex_vm_config *config, xxemul_status *status);
XXEMUL_API void xxemul_dex_vm_destroy(xxemul_dex_vm *vm);
XXEMUL_API const xxemul_dex_program *xxemul_dex_vm_program(const xxemul_dex_vm *vm);
XXEMUL_API xxemul_status xxemul_dex_vm_invoke(xxemul_dex_vm *vm, size_t method_index, const uint32_t *argument_words, size_t argument_word_count,
                                              xxemul_dex_result *result);
/** An explicit nonzero instruction limit applies to this invocation only.
 * Zero uses the configured default, as in xxemul_dex_vm_invoke. */
XXEMUL_API xxemul_status xxemul_dex_vm_invoke_with_limit(xxemul_dex_vm *vm, size_t method_index, const uint32_t *argument_words, size_t argument_word_count,
                                                         uint64_t instruction_limit, xxemul_dex_result *result);
/** Look up a defined virtual method on a class or its DEX superclasses.
 * Returns SIZE_MAX if absent. Defined native or abstract methods may have no code. */
XXEMUL_API size_t xxemul_dex_vm_find_virtual_method(const xxemul_dex_vm *vm, const char *class_descriptor, const char *name, const char *prototype);

/** Allocate a zero-initialized instance for an explicit host service or
 * entry receiver. Does not run its constructor. References are opaque
 * nonzero 32-bit handles; zero denotes null. */
XXEMUL_API xxemul_status xxemul_dex_vm_new_object(xxemul_dex_vm *vm, const char *class_descriptor, uint32_t *reference);
/** Copy bytes into a VM-owned [B array, charged to the VM heap budget. NULL
 * data is valid only for an empty array. Clears reference on failure. */
XXEMUL_API xxemul_status xxemul_dex_vm_new_byte_array(xxemul_dex_vm *vm, const uint8_t *data, size_t size, uint32_t *reference);
/** Copy a NUL-terminated UTF-8 string into a VM-owned Java String, charged
 * to the VM heap budget. Clears reference on failure. */
XXEMUL_API xxemul_status xxemul_dex_vm_new_string(xxemul_dex_vm *vm, const char *value, uint32_t *reference);
/** Give a String made by new-instance its value, as its constructors do. */
XXEMUL_API xxemul_status xxemul_dex_vm_init_string(xxemul_dex_vm *vm, uint32_t reference, const char *value);
/** Copy NUL-terminated UTF-8 strings into a VM-owned String[] charged
 * to the heap budget. A NULL element denotes a Java null, and values may be
 * NULL when count is zero. Clears reference on failure. */
XXEMUL_API xxemul_status xxemul_dex_vm_new_string_array(xxemul_dex_vm *vm, const char *const *values, size_t count, uint32_t *reference);
/** Byte-array access copies bytes without exposing VM storage. Null/invalid
 * handles and out-of-bounds ranges return ADDRESS_FAULT; other object types
 * return INVALID_ARGUMENT. Empty transfers permit NULL data. */
XXEMUL_API xxemul_status xxemul_dex_vm_byte_array_length(const xxemul_dex_vm *vm, uint32_t reference, size_t *length);
XXEMUL_API xxemul_status xxemul_dex_vm_read_byte_array(const xxemul_dex_vm *vm, uint32_t reference, size_t offset, uint8_t *data, size_t size);
XXEMUL_API xxemul_status xxemul_dex_vm_write_byte_array(xxemul_dex_vm *vm, uint32_t reference, size_t offset, const uint8_t *data, size_t size);
/** Check a class/array descriptor using the DEX hierarchy and optional host
 * assignability callback. Null matches nothing. An unknown external type
 * relationship returns UNSUPPORTED_INSTRUCTION; matches is cleared on error. */
XXEMUL_API xxemul_status xxemul_dex_vm_is_instance(xxemul_dex_vm *vm, uint32_t reference, const char *descriptor, int *matches);
/** Returns a borrowed NUL-terminated DEX MUTF-8 string, or NULL when the
 * reference is not a string. */
XXEMUL_API const char *xxemul_dex_vm_get_string(const xxemul_dex_vm *vm, uint32_t reference);
XXEMUL_API const char *xxemul_dex_vm_object_type(const xxemul_dex_vm *vm, uint32_t reference);

/** Arrays of any type. Primitive elements are transferred little-endian in
 * their Java width; offsets and counts are elements. Copy needs equal types
 * and allows overlap. */
XXEMUL_API xxemul_status xxemul_dex_vm_new_array(xxemul_dex_vm *vm, const char *descriptor, size_t length, uint32_t *reference);
XXEMUL_API xxemul_status xxemul_dex_vm_array_length(const xxemul_dex_vm *vm, uint32_t reference, size_t *length);
XXEMUL_API xxemul_status xxemul_dex_vm_read_array(const xxemul_dex_vm *vm, uint32_t reference, size_t offset, uint8_t *data, size_t count);
XXEMUL_API xxemul_status xxemul_dex_vm_write_array(xxemul_dex_vm *vm, uint32_t reference, size_t offset, const uint8_t *data, size_t count);
XXEMUL_API xxemul_status xxemul_dex_vm_copy_array(xxemul_dex_vm *vm, uint32_t from, size_t from_offset, uint32_t to, size_t to_offset, size_t count);
XXEMUL_API xxemul_status xxemul_dex_vm_get_element(const xxemul_dex_vm *vm, uint32_t reference, size_t index, uint64_t *value);

/** The java.lang.Class object of a descriptor, and the reverse. */
XXEMUL_API xxemul_status xxemul_dex_vm_class_object(xxemul_dex_vm *vm, const char *descriptor, uint32_t *reference);
XXEMUL_API const char *xxemul_dex_vm_class_descriptor(const xxemul_dex_vm *vm, uint32_t reference);

/** Java exceptions. A callback throws by leaving an exception pending and
 * returning OK; its return value is then ignored. Exceptions raised by DEX code
 * unwind to its handlers. One that leaves the outermost invocation ends it
 * with UNSUPPORTED_INSTRUCTION and a diagnostic. The message belongs to an
 * ordinary object, normally a Throwable modelled by the host. */
XXEMUL_API xxemul_status xxemul_dex_vm_throw_new(xxemul_dex_vm *vm, const char *descriptor, const char *message);
XXEMUL_API uint32_t xxemul_dex_vm_exception(const xxemul_dex_vm *vm);
XXEMUL_API void xxemul_dex_vm_set_exception(xxemul_dex_vm *vm, uint32_t reference);
XXEMUL_API xxemul_status xxemul_dex_vm_set_message(xxemul_dex_vm *vm, uint32_t reference, const char *message);
XXEMUL_API const char *xxemul_dex_vm_get_message(const xxemul_dex_vm *vm, uint32_t reference);

/** Call a method from inside a callback, on the budget of the running
 * invocation. OK with a pending exception means that the method threw. */
XXEMUL_API xxemul_status xxemul_dex_vm_call(xxemul_dex_vm *vm, size_t method_index, const uint32_t *words, size_t count, xxemul_dex_value *value);

/** Execution state of an invocation that a host has parked inside a callback
 * on another stack. Exchange a zeroed activity to run other invocations on the
 * same heap, and exchange it again before the parked one continues. The host
 * serializes all access; a parked invocation must be resumed or unwound. */
typedef struct xxemul_dex_vm_activity {
    xxemul_dex_result *result;
    uint64_t limit;
    uint32_t depth, initialization_depth, exception;
    unsigned running;
} xxemul_dex_vm_activity;
XXEMUL_API void xxemul_dex_vm_exchange(xxemul_dex_vm *vm, xxemul_dex_vm_activity *activity);

#ifdef __cplusplus
}
#endif

#endif
