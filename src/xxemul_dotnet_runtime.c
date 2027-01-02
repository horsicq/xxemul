/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#include "xxemul_dotnet_internal.h"
#include "xxemul/xxemul_dotnet_runtime.h"
#include "xxemul/xxemul_dotnet_bcl.h"
#include "xxemul_vm_step.h"
#include <xxbyte/xxbyte_dotnet.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NET_MAX_CALL_DEPTH 32768u
#define NET_FRAME_PAGE_SIZE 64u
#define NET_INLINE_FRAMES 16u
#define NET_NATIVE_REENTRY_LIMIT 16384u
#define NET_FIRST_STACK_BYTES ((size_t)192u * 1024u)
#define NET_STACK_BYTES ((size_t)(sizeof(void *) == 8u ? 32u : 8u) * 1024u * 1024u)
#define NET_STACK_RESERVE ((size_t)1024u * 1024u)
#define NET_FRAME_ENTERED ((xxemul_status)-1)
#define NET_REGION_CHANGE 2u
#define NET_OPERAND_BOUND 4u
#define NET_TYPE_NAMES 256u
#define NET_NO_RELATION (-2)
#define NET_DECODED_LIMIT (8u * 1024u * 1024u)
#define NET_SCALAR_REGISTERS 16u
#define NET_SCALAR_OPERATIONS 8u
#define NET_VALUE_F32 ((xxemul_dotnet_value_kind)7)
#define NET_VALUE_STRUCT ((xxemul_dotnet_value_kind)8)
#define NET_BEFORE_FIELD_INIT UINT32_C(0x00100000)
#define NET_OBJECT_DELEGATE 4
#define NET_OBJECT_RECTANGULAR_ARRAY 5
#define NET_OBJECT_STRUCT 6
#define NET_ARRAY_MAX_RANK 32u
#define NET_STRUCT_MAX_DEPTH 32u
#define NET_GENERIC_DEPTH 100u
#define NET_GENERIC_BYTES (8u * 1024u * 1024u)
#define NET_CLOSED_TYPE_TOKEN UINT32_C(0xf1000000)
#define NET_CLOSED_METHOD_TOKEN UINT32_C(0xf2000000)

enum { NET_EXCEPTION_DIVIDE_FAULT = 1, NET_EXCEPTION_NULL_FAULT = 2 };

typedef struct net_property {
    size_t field;
    xxemul_dotnet_value value;
    struct net_property *next;
    const xxemul_dotnet_type *type;
} net_property;
typedef struct net_array_dimension {
    int32_t lower;
    uint32_t length;
} net_array_dimension;
/* The methods that an exception left, from the one that threw it. The depth of
 * the last one keeps a frame from being written twice. */
typedef struct net_trace {
    size_t depth, count, capacity;
    struct {
        size_t method;
        uint32_t library; /* The row of the table with the methods inside the library. */
    } items[];
} net_trace;
typedef struct net_object {
    char *type_name;
    uint16_t kind, type_id; /* instance=0, string=1, vector=2, boxed=3 */
    uint8_t addressed, generic_dispatch, decimal_storage, stress_pin;
    char *string;
    size_t length;
    union {
        xxemul_dotnet_type element_type;
#if UINTPTR_MAX > UINT32_MAX
        net_property first_property;
#endif
        struct {
            size_t units;
            uint8_t ascii, inline_storage;
        } text;
    };
    xxemul_dotnet_value *elements;
    union {
        xxemul_dotnet_value boxed;
        uint32_t decimal_fields[4];
        struct {
            struct net_object *next_literal;
            uint32_t literal_reference;
        };
        struct {
            net_array_dimension *dimensions;
            uint8_t array_rank;
        };
        net_trace *trace; /* Of an exception. */
    };
    net_property *properties;
    union {
        size_t throw_method;
        size_t delegate_method;
    };
    uint32_t throw_pc;
    uint8_t thrown, exception_fault, literal, marked;
    uint32_t inner_exception, exception_message;
    uint32_t exception_result, exception_link, exception_source; /* HResult, HelpLink and Source if they were set. */
    uint32_t initializer_token, exception_parameter;
    uint32_t finalizer;
    uint8_t pending_finalizer;
    struct net_object *mark_next;
} net_object;
typedef struct net_heap_slot {
    xxemul_dotnet_value *value;
    const xxemul_dotnet_type *type;
    net_object *owner;
} net_heap_slot;
typedef struct net_operation {
    uint64_t operand;
    union {
        size_t method;
        const char *type_name;
        const xxemul_dotnet_field *field;
        const xxemul_dotnet_field_info *field_ref;
        const struct net_operation *jump;
        uint32_t string_reference;
        int valid_token;
    } binding;
    uint32_t next;
    uint16_t opcode, mnemonic_id;
} net_operation;
typedef struct net_scalar_operation {
    uint8_t opcode, left, right, destination;
} net_scalar_operation;
typedef struct net_scalar_leaf {
    uint32_t registers[NET_SCALAR_REGISTERS];
    net_scalar_operation operations[NET_SCALAR_OPERATIONS];
    const net_operation *field;
    uint8_t count, result, steps, field_register;
} net_scalar_leaf;
typedef struct net_code_cache {
    uint8_t *boundaries;
    net_operation *operations;
    uint32_t *positions;
    net_scalar_leaf *scalar_leaf;
    const xxemul_dotnet_class *owner;
    xxemul_status status;
    int owner_known;
    uint16_t receiver_id, parameters[2];
    uint8_t intrinsic, signature_checked, is_initializer, is_constructor, entry_checked, value_storage;
    uint8_t small_frame, initial_local_kind, leaf_access, reference_parameters;
    uint32_t bcl_binding, failures; /* failures: the first row of the table plus 1, UINT32_MAX for none. */
    size_t frame_bytes, finalizer_count, filter_count;
} net_code_cache;
typedef struct net_closed_field {
    struct net_closed_field *next;
    const xxemul_dotnet_field *definition;
    xxemul_dotnet_type type;
    xxemul_dotnet_value value;
    int written;
} net_closed_field;
typedef struct net_closed_type {
    struct net_closed_type *next;
    xxemul_dotnet_type type;
    net_closed_field *fields;
    uint32_t handle, exception;
    uint8_t state;
} net_closed_type;
typedef struct net_type_context {
    net_closed_type *owner;
    const xxemul_dotnet_type *method_arguments;
    size_t method_count;
} net_type_context;
typedef struct net_closed_method {
    struct net_closed_method *next;
    size_t index;
    uint32_t handle;
    net_type_context context;
    xxemul_dotnet_method method;
    net_code_cache cache;
} net_closed_method;
typedef struct net_virtual_binding {
    size_t requested, target;
    uint16_t type_id;
    uint8_t receiver_checked;
} net_virtual_binding;
typedef struct net_type_alias {
    const char *name;
    uint16_t id;
} net_type_alias;
typedef struct net_type_relation {
    uint32_t pair;
    int answer;
} net_type_relation;
typedef struct net_exception_path {
    struct net_frame *handler;
    size_t clause;
    int searched;
} net_exception_path;
typedef struct net_native_roots {
    const xxemul_dotnet_value *values;
    size_t count;
    const struct net_native_roots *previous;
} net_native_roots;
typedef struct net_transfer {
    uint32_t origin, target, exception;
    size_t catch_clause, active_finally, previous_finally;
    unsigned exceptional;
    net_exception_path path;
} net_transfer;
typedef struct net_pointer_range {
    struct net_pointer_range *next;
    uint64_t base;
    size_t length;
    net_object *owner;
    xxemul_dotnet_value *slots;
    const xxemul_dotnet_type *type;
    unsigned width;
    uint8_t data[];
} net_pointer_range;
typedef struct net_frame {
    struct net_frame *caller;
    net_pointer_range *ranges;
    xxemul_dotnet_frame location;
    xxemul_dotnet_value *stack, *locals, *arguments;
    void *allocation;
    size_t count, capacity;
    net_transfer *transfers;
    uint32_t *caught;
    size_t transfer_count, transfer_capacity;
    size_t bytes, callback_restore;
    size_t call_target, call_begin, call_argument_bytes;
    size_t call_list_index;
    uint32_t call_new_object;
    uint32_t call_list_reference;
    uint32_t constrained_token;
    uint16_t call_receiver_id;
    uint8_t call_delegate, readonly_array;
    size_t filter_clause;
    net_closed_method *instance, *call_instance;
    size_t depth;
} net_frame;
typedef struct net_frame_storage {
    void *data;
    size_t capacity;
    net_frame frame;
} net_frame_storage;
struct xxemul_dotnet_debug {
    xxemul_dotnet_bcl_host *console;
    vm_step_control control;
    xxemul_dotnet_vm *vm;
    size_t entry, argc;
    xxemul_dotnet_value args;
    xxemul_dotnet_result result;
};

typedef struct net_kept_name {
    struct net_kept_name *next;
} net_kept_name;

struct xxemul_dotnet_vm {
    xxemul_dotnet_debug *debug;
    net_frame *frame, *exception_boundary;
    const xxemul_dotnet_program *program;
    const char *library_selector; /* The last one that was looked up. */
    size_t library_method;
    unsigned pointer_size;
    xxemul_dotnet_vm_config config;
    xxemul_dotnet_intrinsic_filter intrinsic_filter;
    uint64_t *bcl_calls;
    const size_t *bcl_native_bytes;
    size_t bcl_native_limit, native_collect_at;
    net_object **objects;
    net_object *literals;
    net_heap_slot *heap_slots;
    size_t heap_slot_count, heap_slot_capacity, heap_slot_used;
    size_t object_count, object_capacity, next_object_slot, heap_bytes, frame_bytes, stack_values;
    size_t collect_at;
    xxemul_dotnet_heap_roots heap_roots;
    xxemul_dotnet_heap_records heap_records;
    xxemul_dotnet_root *temporary_roots;
    uint16_t string_type_id;
    uint8_t stress_collection, stress_snapshot, profile_heap;
    uint64_t prof_allocations, prof_bytes, prof_samples, prof_collections;
    uint64_t prof_allocation_time, prof_mark_time, prof_sweep_time;
    xxemul_dotnet_value *static_fields;
    uint8_t *static_written, *class_states;
    uint32_t *class_exceptions;
    net_code_cache *code_cache;
    size_t decoded_bytes;
    net_frame_storage inline_frames[NET_INLINE_FRAMES];
    net_frame_storage *frame_pages[NET_MAX_CALL_DEPTH / NET_FRAME_PAGE_SIZE];
    net_virtual_binding virtual_calls[256];
    net_type_alias type_aliases[256];
    net_type_relation type_relations[512];
    uint16_t type_offsets[NET_TYPE_NAMES];
    unsigned type_count, type_bytes;
    char type_names[8192];
    size_t retained_frame_bytes;
    xxemul_dotnet_result *result;
    xxemul_status allocation_status;
    uint32_t depth, initialization_depth, native_reentry_depth;
    uintptr_t stack_start; /* of the host stack in use, see xxemul_dotnet_vm_with_stack() */
    size_t stack_limit;
    /* Native callers that have not rooted their own state block collection. */
    uint32_t collect_blocked;
    unsigned callback_safe, collect_stress;
    const struct net_native_roots *native_roots;
    uint32_t limit_exit_code;
    unsigned running;
    uint32_t exception_reference;
    net_exception_path exception_path;
    size_t callback_caller;
    net_closed_type *closed_types[64];
    net_kept_name *kept_names[64];
    net_closed_method *closed_methods[64];
    size_t generic_bytes;
    uint32_t closed_type_count, closed_method_count;
    unsigned generic_relation_depth;
    uint32_t empty_string, out_of_memory, exit_handler, exit_domain;
};

static inline net_frame_storage *net_frame_slot(xxemul_dotnet_vm *vm, uint32_t depth)
{
    if (depth < NET_INLINE_FRAMES) return &vm->inline_frames[depth];
    net_frame_storage *page = vm->frame_pages[depth / NET_FRAME_PAGE_SIZE];
    return page ? page + depth % NET_FRAME_PAGE_SIZE : NULL;
}

static int32_t net_s32(uint32_t bits)
{
    int32_t v;
    memcpy(&v, &bits, 4);
    return v;
}
static int64_t net_s64(uint64_t bits)
{
    int64_t v;
    memcpy(&v, &bits, 8);
    return v;
}
static double net_double(uint64_t bits)
{
    double v;
    memcpy(&v, &bits, 8);
    return v;
}
static uint64_t net_double_bits(double v)
{
    uint64_t bits;
    memcpy(&bits, &v, 8);
    return bits;
}
static double net_round_single(double value)
{
    if (value >= 0x1.ffffffp127) return INFINITY;
    if (value <= -0x1.ffffffp127) return -INFINITY;
    if (value > FLT_MAX) return FLT_MAX;
    if (value < -FLT_MAX) return -FLT_MAX;
    return (float)value;
}
static inline int net_floating(xxemul_dotnet_value_kind kind)
{
    return kind == XXEMUL_DOTNET_VALUE_F || kind == NET_VALUE_F32;
}
static inline xxemul_dotnet_value_kind net_public_kind(xxemul_dotnet_value_kind kind)
{
    return kind == NET_VALUE_F32 ? XXEMUL_DOTNET_VALUE_F : kind;
}
static xxemul_dotnet_value net_value(xxemul_dotnet_value_kind kind, uint64_t bits)
{
    xxemul_dotnet_value value;
    value.kind = kind;
    value.bits = bits;
    return value;
}
static uint64_t net_native_mask(const xxemul_dotnet_vm *vm, uint64_t bits)
{
    return vm->pointer_size == 4 ? (uint32_t)bits : bits;
}
static xxemul_status net_fail(xxemul_dotnet_vm *vm, xxemul_status status, const char *format, ...)
{
    if (vm->result && vm->result->status == XXEMUL_STATUS_OK) {
        va_list args;
        vm->result->status = status;
        va_start(args, format);
        (void)vsnprintf(vm->result->diagnostic, sizeof(vm->result->diagnostic), format, args);
        va_end(args);
    }
    return status;
}
#define NET_HEAP_EXIT UINT32_C(0xe0434352)

static xxemul_status net_heap_limit(xxemul_dotnet_vm *vm)
{
    vm->limit_exit_code = NET_HEAP_EXIT;
    return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "CIL heap budget reached");
}

static void net_collect(xxemul_dotnet_vm *vm);

static uint64_t net_profile_time(void)
{
#ifdef TIME_UTC
    struct timespec now;
    if (timespec_get(&now, TIME_UTC) != TIME_UTC || now.tv_sec < 0) return 0;
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (unsigned long)now.tv_nsec;
#else
    clock_t now = clock();
    /* Some older C runtimes lack the C11 wall clock. */
    return now == (clock_t)-1 ? 0 : (uint64_t)((double)now * (1000000000.0 / CLOCKS_PER_SEC));
#endif
}

static uint64_t net_profile_elapsed(uint64_t start)
{
    uint64_t end = net_profile_time();
    return end > start ? end - start : 0;
}

static void *net_allocate(xxemul_dotnet_vm *vm, size_t size, int clear)
{
    void *memory;
    uint64_t start = 0;
    if (vm->stress_collection && vm->heap_roots && vm->frame) net_collect(vm);
    if (size > vm->config.max_heap_bytes - vm->heap_bytes) {
        vm->allocation_status = net_heap_limit(vm);
        return NULL;
    }
    if (vm->profile_heap) {
        vm->prof_bytes += size;
        if (!(++vm->prof_allocations & 127u)) start = net_profile_time();
    }
    memory = clear ? calloc(size ? size : 1, 1) : malloc(size ? size : 1);
    if (start) {
        vm->prof_allocation_time += net_profile_elapsed(start);
        ++vm->prof_samples;
    }
    if (!memory) {
        vm->allocation_status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    vm->heap_bytes += size;
    return memory;
}

static void *net_alloc(xxemul_dotnet_vm *vm, size_t size)
{
    return net_allocate(vm, size, 1);
}
static xxemul_status net_allocation_failure(xxemul_dotnet_vm *vm, xxemul_status status)
{
    if (status == XXEMUL_STATUS_LIMIT_REACHED) (void)net_heap_limit(vm);
    if (status == XXEMUL_STATUS_OUT_OF_MEMORY) vm->limit_exit_code = NET_HEAP_EXIT;
    return net_fail(vm, status, status == XXEMUL_STATUS_LIMIT_REACHED ? "CIL heap budget reached" : "CIL allocation failed");
}

static xxemul_status net_frame_limit(xxemul_dotnet_vm *vm, const char *message)
{
    vm->limit_exit_code = UINT32_C(0xc00000fd);
    return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "%s", message);
}

uint32_t xxemul_dotnet_vm_limit_exit_code(const xxemul_dotnet_vm *vm)
{
    return vm->limit_exit_code;
}

static net_object *net_object_at(const xxemul_dotnet_vm *vm, uint64_t reference)
{
    return reference && reference <= vm->object_count ? vm->objects[(size_t)reference - 1] : NULL;
}
static xxemul_status net_managed_fail(xxemul_dotnet_vm *vm, const char *type)
{
    return xxemul_dotnet_vm_raise_type(vm, type);
}
static xxemul_status net_require_object(xxemul_dotnet_vm *vm, xxemul_dotnet_value value, net_object **out)
{
    if (value.kind != XXEMUL_DOTNET_VALUE_OBJECT) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "object reference required on evaluation stack");
    *out = net_object_at(vm, value.bits);
    if (*out) return XXEMUL_STATUS_OK;
    return value.bits ? net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "invalid object handle 0x%llx", (unsigned long long)value.bits)
                      : net_managed_fail(vm, "System.NullReferenceException");
}
static const xxemul_dotnet_class *net_class_named(const xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_program *program = vm->program;
    size_t i;
    if (program->types_by_name) {
        size_t end = program->type_count;
        i = 0;
        while (i < end) {
            size_t middle = i + (end - i) / 2;
            if (strcmp(program->types_by_name[middle]->name, name) < 0) i = middle + 1;
            else end = middle;
        }
        return i < program->type_count && !strcmp(program->types_by_name[i]->name, name) ? program->types_by_name[i] : NULL;
    }
    for (i = 0; i < program->type_count; ++i)
        if (!strcmp(program->types[i].name, name)) return &program->types[i];
    return NULL;
}

static const xxemul_dotnet_class *net_class_token(const xxemul_dotnet_program *program, uint32_t token)
{
    uint32_t rid = token & 0x00ffffff;
    if (!rid) return NULL;
    if ((token >> 24) == 2 && rid <= program->type_def_count) return &program->types[rid - 1];
    if ((token >> 24) == 1 && rid <= program->type_ref_count) return &program->types[program->type_def_count + rid - 1];
    return NULL;
}

static uint32_t net_name_hash(const char *name)
{
    uint32_t hash = UINT32_C(2166136261);
    for (; *name; ++name) hash = (hash ^ (uint8_t)*name) * UINT32_C(16777619);
    return hash;
}

static net_closed_type *net_closed_type_named(const xxemul_dotnet_vm *vm, const char *name)
{
    net_closed_type *type;
    if (!vm->closed_type_count) return NULL;
    type = vm->closed_types[net_name_hash(name) & 63u];
    for (; type; type = type->next)
        if (!strcmp(type->type.name, name)) return type;
    return NULL;
}

static int net_type_has_generic_dispatch(const xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_class *type;
    if (net_closed_type_named(vm, name)) return 1;
    if (!vm->program->type_spec_count) return 0;
    for (type = net_class_named(vm, name); type && (type->token >> 24) == 2;
         type = net_class_token(vm->program, type->extends_token)) {
        /* The loader has already rejected cycles in the base definitions. */
        if ((type->extends_token >> 24) == 27) return 1;
    }
    return 0;
}

const xxemul_dotnet_type *xxemul_dotnet_vm_closed_type(const xxemul_dotnet_vm *vm, const char *name)
{
    const net_closed_type *type = net_closed_type_named(vm, name);
    return type ? &type->type : NULL;
}

static net_closed_type *net_closed_type_handle(const xxemul_dotnet_vm *vm, uint32_t token)
{
    size_t i;
    for (i = 0; i < sizeof(vm->closed_types) / sizeof(*vm->closed_types); ++i) {
        net_closed_type *type;
        for (type = vm->closed_types[i]; type; type = type->next)
            if (type->handle == token) return type;
    }
    return NULL;
}

const char *xxemul_dotnet_vm_type_name(const xxemul_dotnet_vm *vm, uint32_t token)
{
    net_closed_type *type;
    if ((token & UINT32_C(0xff000000)) != NET_CLOSED_TYPE_TOKEN)
        return xxemul_dotnet_type_name(vm->program, token);
    type = net_closed_type_handle(vm, token);
    return type ? type->type.name : NULL;
}

static void *net_generic_alloc(xxemul_dotnet_vm *vm, size_t size)
{
    void *memory;
    if (size > NET_GENERIC_BYTES - vm->generic_bytes) {
        net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "generic type and method cache exhausted");
        vm->allocation_status = XXEMUL_STATUS_LIMIT_REACHED;
        return NULL;
    }
    memory = calloc(1, size);
    if (!memory) {
        vm->allocation_status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    vm->generic_bytes += size;
    return memory;
}
static const xxemul_dotnet_class *net_method_owner(xxemul_dotnet_vm *vm, size_t index)
{
    net_code_cache *cache = &vm->code_cache[index];
    if (!cache->owner_known) {
        cache->owner = net_class_named(vm, vm->program->methods[index].info.type_name);
        cache->owner_known = 1;
    }
    return cache->owner;
}
static uint16_t net_type_id(xxemul_dotnet_vm *vm, const char *name)
{
    unsigned i;
    size_t bytes;
    for (i = 0; i < vm->type_count; ++i)
        if (!strcmp(vm->type_names + vm->type_offsets[i], name)) return (uint16_t)(i + 1);
    if (i == NET_TYPE_NAMES) return 0;
    bytes = strlen(name) + 1;
    if (bytes > sizeof(vm->type_names) - vm->type_bytes) return 0;
    memcpy(vm->type_names + vm->type_bytes, name, bytes);
    vm->type_offsets[i] = (uint16_t)vm->type_bytes;
    vm->type_bytes += (unsigned)bytes;
    ++vm->type_count;
    return (uint16_t)(i + 1);
}

/* Use pointer keys only for metadata, literals and published type names.
 * The collector clears this cache before freeing any of its keys. */
static inline uint16_t net_stable_type_id(xxemul_dotnet_vm *vm, const char *name)
{
    uintptr_t key = (uintptr_t)name;
    net_type_alias *alias = &vm->type_aliases[((key >> 3) ^ (key >> 11)) & 255u];
    if (alias->name != name) {
        alias->id = net_type_id(vm, name);
        alias->name = name;
    }
    return alias->id;
}

static xxemul_dotnet_type net_named_type(const xxemul_dotnet_vm *vm, const char *name);
static inline xxemul_dotnet_value_kind net_type_kind(const xxemul_dotnet_type *type);
static int net_nullable(const xxemul_dotnet_type *type);
static xxemul_status net_close_token(xxemul_dotnet_vm *vm, uint32_t token, const net_type_context *context,
                                      xxemul_dotnet_type *result);
static int net_array_assignable(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable);

/* Scan backward from the end of one array shape. Quoted metadata names can
 * contain these characters too, so callers must prefer a declared type. */
static const char *net_array_suffix_at(const char *name, const char *end)
{
    const char *suffix;
    if (end - name < 3 || end[-1] != ']') return NULL;
    suffix = end - 2;
    if (*suffix == '*') --suffix;
    else while (suffix > name && *suffix == ',') --suffix;
    return suffix > name && *suffix == '[' ? suffix : NULL;
}

static const char *net_array_suffix(const char *name)
{
    return net_array_suffix_at(name, name + strlen(name));
}

static inline int net_is_array(const net_object *object)
{
    return object->kind == 2 || object->kind == NET_OBJECT_RECTANGULAR_ARRAY;
}

static int net_assignable(xxemul_dotnet_vm *, const char *, const char *, int *);

static int net_generic_argument(const char *name, const char *definition, const char **arg, size_t *length)
{
    size_t prefix = strlen(definition), size = strlen(name);
    if (size <= prefix + 2 || strncmp(name, definition, prefix) || name[prefix] != '<' || name[size - 1] != '>') return 0;
    *arg = name + prefix + 1;
    *length = size - prefix - 2;
    return 1;
}

static int net_generic_matches(const char *name, const char *definition, const char *element)
{
    const char *arg;
    size_t length;
    return net_generic_argument(name, definition, &arg, &length) && strlen(element) == length && !memcmp(arg, element, length);
}

static int net_framework_delegate(const char *name)
{
    const char *arity;
    unsigned capacity, count;
    if (!strcmp(name, "System.Action") || !strcmp(name, "System.EventHandler") ||
        !strcmp(name, "System.Threading.ThreadStart") || !strcmp(name, "System.Threading.WaitCallback") ||
        !strcmp(name, "System.Threading.TimerCallback") || !strcmp(name, "System.Threading.ParameterizedThreadStart")) return 1;
    if (!strncmp(name, "System.Converter`2", sizeof("System.Converter`2") - 1)) {
        arity = name + sizeof("System.Converter`2") - 1;
        return !*arity || (*arity == '<' && arity[strlen(arity) - 1] == '>');
    }
    if (!strncmp(name, "System.Predicate`", 17) || !strncmp(name, "System.Comparison`", 18) ||
        !strncmp(name, "System.EventHandler`", 20)) {
        arity = strchr(name, '`') + 1;
        return arity[0] == '1' && (arity[1] == 0 || (arity[1] == '<' && arity[strlen(arity) - 1] == '>'));
    }
    if (!strncmp(name, "System.Action`", 14)) {
        arity = name + 14;
        capacity = 16;
    } else if (!strncmp(name, "System.Func`", 12)) {
        arity = name + 12;
        capacity = 17;
    } else return 0;
    if (*arity < '1' || *arity > '9') return 0;
    count = (unsigned)(*arity++ - '0');
    if (*arity >= '0' && *arity <= '9') count = count * 10 + (unsigned)(*arity++ - '0');
    return count <= capacity && (!*arity || (*arity == '<' && arity[strlen(arity) - 1] == '>'));
}

static int net_delegate_variance_unknown(const char *source, const char *destination)
{
    const char *left = strchr(source, '<'), *right = strchr(destination, '<');
    return left && right && left - source == right - destination &&
           !memcmp(source, destination, (size_t)(left - source)) && net_framework_delegate(source);
}

static const char *const vector_interfaces[] = {
    "System.Collections.Generic.IList`1", "System.Collections.Generic.ICollection`1",
    "System.Collections.Generic.IReadOnlyList`1", "System.Collections.Generic.IReadOnlyCollection`1",
    "System.Collections.Generic.IEnumerable`1"
};

static int net_vector_interface(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    size_t i, length;
    const char *arg;
    for (i = 0; i < sizeof(vector_interfaces) / sizeof(*vector_interfaces); ++i) {
        char local[256], *array = local;
        int answer;
        if (!net_generic_argument(destination, vector_interfaces[i], &arg, &length)) continue;
        if (length + 3 > sizeof(local) && !(array = malloc(length + 3))) {
            *cacheable = 0;
            return -1;
        }
        memcpy(array, arg, length);
        memcpy(array + length, "[]", 3);
        answer = net_array_assignable(vm, source, array, cacheable);
        if (array != local) free(array);
        return answer;
    }
    return 0;
}

static int net_library_structure(const char *name)
{
    const xxemul_dotnet_library_generic *type = xxemul_dotnet_library_find_generic(name);
    return type ? type->parent && !strcmp(type->parent, "System.ValueType") :
                  xxemul_dotnet_library_is(name, "System.ValueType", 1) == 1 && strcmp(name, "System.ValueType") && strcmp(name, "System.Enum");
}

static int net_variant_reference(xxemul_dotnet_vm *vm, const char *source, size_t source_length,
                                 const char *destination, size_t destination_length, int *cacheable)
{
    char source_local[256], destination_local[256];
    char *a = source_local, *b = destination_local;
    int answer = -1;
    if (source_length >= sizeof(source_local)) a = malloc(source_length + 1);
    if (destination_length >= sizeof(destination_local)) b = malloc(destination_length + 1);
    if (a && b && vm->generic_relation_depth < NET_GENERIC_DEPTH) {
        xxemul_dotnet_type left, right;
        memcpy(a, source, source_length);
        a[source_length] = 0;
        memcpy(b, destination, destination_length);
        b[destination_length] = 0;
        left = net_named_type(vm, a);
        right = net_named_type(vm, b);
        if (net_library_structure(a) || net_library_structure(b)) answer = 0;
        else if (net_type_kind(&left) != XXEMUL_DOTNET_VALUE_OBJECT || net_type_kind(&right) != XXEMUL_DOTNET_VALUE_OBJECT) answer = 0;
        else {
            ++vm->generic_relation_depth;
            answer = net_assignable(vm, a, b, cacheable);
            --vm->generic_relation_depth;
        }
    } else *cacheable = 0;
    if (a != source_local) free(a);
    if (b != destination_local) free(b);
    return answer;
}

/* The argument that starts at text, up to a comma or the final bracket. */
static size_t net_argument_length(const char *text)
{
    size_t i, depth = 0;
    for (i = 0; text[i]; ++i) {
        if (text[i] == '<' || text[i] == '[') ++depth;
        else if (depth && (text[i] == '>' || text[i] == ']')) --depth;
        else if (!depth && (text[i] == ',' || text[i] == '>')) break;
    }
    return i;
}

/* Put the arguments of the closed type into a name with !0, !1, ... */
char *xxemul_dotnet_library_close(const char *pattern, const char *closed)
{
    const char *arguments = strchr(closed, '<') + 1;
    size_t length = 0, capacity = strlen(pattern) + 1, holes = 0, i;
    char *text;
    for (i = 0; pattern[i]; ++i) holes += pattern[i] == '!';
    if (strlen(closed) > (SIZE_MAX - capacity) / (holes + 1)) return NULL;
    text = malloc(capacity + holes * strlen(closed));
    if (!text) return NULL;
    while (*pattern) {
        const char *argument = arguments;
        size_t size, number = 0;
        /* !!0 belongs to a generic method. */
        if (pattern[0] == '!' && pattern[1] == '!') text[length++] = *pattern++;
        if (*pattern != '!' || (length && text[length - 1] == '!')) {
            text[length++] = *pattern++;
            continue;
        }
        while (*++pattern >= '0' && *pattern <= '9') number = number * 10 + (size_t)(*pattern - '0');
        while (number--) {
            argument += net_argument_length(argument);
            if (*argument == ',') ++argument;
        }
        size = net_argument_length(argument);
        memcpy(text + length, argument, size);
        length += size;
    }
    text[length] = 0;
    return text;
}

/* Two closed types of one definition: 1 compatible, 0 not, -1 unknown. */
static int net_library_variant(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    const xxemul_dotnet_library_generic *type = xxemul_dotnet_library_find_generic(source);
    size_t length, i;
    int result = 1;
    if (!strcmp(source, destination)) return 1;
    length = strcspn(source, "<") + 1;
    if (!type || strncmp(source, destination, length)) return 0;
    source += length;
    destination += length;
    for (i = 0; type->variance[i]; ++i) {
        size_t a = net_argument_length(source), b = net_argument_length(destination);
        if (a != b || memcmp(source, destination, a)) {
            int answer = type->variance[i] == '=' ? 0 :
                         type->variance[i] == '+' ? net_variant_reference(vm, source, a, destination, b, cacheable) :
                                                    net_variant_reference(vm, destination, b, source, a, cacheable);
            if (!answer) return 0;
            if (answer < 0) result = -1;
        }
        source += a + (source[a] == ',');
        destination += b + (destination[b] == ',');
    }
    if (strcmp(destination, ">")) return 0; /* An array of this type. */
    return result;
}

/* A closed generic type of .NET Framework: 1 yes, 0 no, -1 unknown. */
static int net_library_generic(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    const xxemul_dotnet_library_generic *type = vm->bcl_calls ? xxemul_dotnet_library_find_generic(source) : NULL;
    size_t i;
    int result, answer;
    if (!type) return -1;
    result = net_library_variant(vm, source, destination, cacheable);
    if (result > 0) return 1;
    for (i = 0; i <= type->interface_count; ++i) {
        const char *pattern = i < type->interface_count ? type->interfaces[i] : type->parent;
        char *name;
        if (!pattern) break;
        name = xxemul_dotnet_library_close(pattern, source);
        if (!name) {
            *cacheable = 0;
            return -1;
        }
        answer = i < type->interface_count ? net_library_variant(vm, name, destination, cacheable) :
                 strchr(name, '<') ? net_library_generic(vm, name, destination, cacheable) :
                 xxemul_dotnet_library_is(name, destination, 1);
        free(name);
        if (answer > 0) return 1;
        if (answer < 0) result = -1;
    }
    return result;
}

/* Return zero only for framework interfaces whose inheritance is known. */
static int net_framework_interface(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    static const char *const leaf_interfaces[] = {
        "System.IComparable", "System.ICloneable", "System.IConvertible", "System.IDisposable", "System.IFormattable",
        "System.Runtime.Serialization.ISerializable", "System.Runtime.Serialization.IDeserializationCallback",
        "System.Runtime.InteropServices._Exception", "System.Collections.IEnumerable",
        "System.Collections.IStructuralComparable", "System.Collections.IStructuralEquatable"
    };
    const char *arg, *other;
    size_t size, length, i, j;
    if (!strcmp(source, "System.Collections.IList"))
        return !strcmp(destination, "System.Collections.ICollection") || !strcmp(destination, "System.Collections.IEnumerable");
    if (!strcmp(source, "System.Collections.ICollection")) return !strcmp(destination, "System.Collections.IEnumerable");
    for (i = 0; i < sizeof(leaf_interfaces) / sizeof(*leaf_interfaces); ++i)
        if (!strcmp(source, leaf_interfaces[i])) return 0;
    for (i = 0; i < sizeof(vector_interfaces) / sizeof(*vector_interfaces); ++i) {
        if (!net_generic_argument(source, vector_interfaces[i], &arg, &size)) continue;
        if (!strcmp(destination, "System.Collections.IEnumerable")) return 1;
        for (j = i; j < sizeof(vector_interfaces) / sizeof(*vector_interfaces); ++j) {
            if (j != i && j != 4 && !((i == 0 && j == 1) || (i == 2 && j == 3))) continue;
            if (net_generic_argument(destination, vector_interfaces[j], &other, &length)) {
                if (length == size && !memcmp(arg, other, size)) return 1;
                return j >= 2 ? net_variant_reference(vm, arg, size, other, length, cacheable) : 0;
            }
        }
        return 0;
    }
    if (net_generic_argument(source, "System.IEquatable`1", &arg, &size)) return 0;
    if (net_generic_argument(source, "System.IComparable`1", &arg, &size))
        return net_generic_argument(destination, "System.IComparable`1", &other, &length) ?
            net_variant_reference(vm, other, length, arg, size, cacheable) : 0;
    return net_library_generic(vm, source, destination, cacheable);
}

static int net_generic_variance(xxemul_dotnet_vm *vm, const net_closed_type *source,
                                 const char *destination, int *cacheable)
{
    const net_closed_type *target = net_closed_type_named(vm, destination);
    const xxemul_dotnet_class *definition;
    uint32_t row;
    size_t i;
    if (!target) {
        /* The variance of a type that is not closed yet is unknown. */
        size_t base = strcspn(source->type.name, "<");
        if (destination[base] == '<' && !strncmp(source->type.name, destination, base)) *cacheable = 0;
        return -1;
    }
    if (source->type.element_type != 18 || target->type.element_type != 18 ||
        !source->type.argument_count || source->type.token != target->type.token ||
        source->type.argument_count != target->type.argument_count) return -1;
    definition = net_class_token(vm->program, source->type.token);
    if (!definition || !definition->first_generic_param || definition->is_generic != source->type.argument_count) return -1;
    for (row = definition->first_generic_param; row; row = vm->program->generic_params[row - 1].next) {
        const xxemul_dotnet_generic_param *param = &vm->program->generic_params[row - 1];
        const xxemul_dotnet_type *a, *b;
        int answer;
        i = param->number;
        a = &source->type.arguments[i];
        b = &target->type.arguments[i];
        if (!strcmp(a->name, b->name)) continue;
        if (!(param->flags & 3) || net_type_kind(a) != XXEMUL_DOTNET_VALUE_OBJECT || net_type_kind(b) != XXEMUL_DOTNET_VALUE_OBJECT)
            return 0;
        if (vm->generic_relation_depth >= NET_GENERIC_DEPTH) return -1;
        ++vm->generic_relation_depth;
        if (param->flags & 1) answer = net_assignable(vm, a->name, b->name, cacheable);
        else answer = net_assignable(vm, b->name, a->name, cacheable);
        --vm->generic_relation_depth;
        if (answer != 1) return answer;
    }
    return 1;
}

static int net_closed_interface_assignable(xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type,
                                           const net_type_context *context, const char *destination,
                                           int *cacheable, unsigned depth, unsigned *budget)
{
    uint32_t row;
    int incomplete = 0;
    if (depth > NET_GENERIC_DEPTH) return -1;
    for (row = type->first_interface; row; row = vm->program->interfaces[row - 1].next) {
        uint32_t token = vm->program->interfaces[row - 1].interface_token;
        const xxemul_dotnet_class *definition;
        net_closed_type *closed;
        xxemul_dotnet_type edge;
        int answer = 0;
        if (!*budget) return -1;
        --*budget;
        if (net_close_token(vm, token, context, &edge) != XXEMUL_STATUS_OK) return -1;
        if (!strcmp(edge.name, destination)) return 1;
        closed = net_closed_type_named(vm, edge.name);
        definition = net_class_token(vm->program, closed ? closed->type.token : token);
        if (closed && net_generic_variance(vm, closed, destination, cacheable) == 1) return 1;
        if (definition && (definition->token >> 24) == 2) {
            net_type_context next = {closed, NULL, 0};
            answer = net_closed_interface_assignable(vm, definition, &next, destination, cacheable, depth + 1, budget);
        } else {
            answer = net_framework_interface(vm, edge.name, destination, cacheable);
            if (answer < 0 && vm->config.assignability_callback) {
                if (!vm->bcl_calls) *cacheable = 0;
                answer = vm->config.assignability_callback(vm->config.assignability_context, edge.name, destination);
            }
        }
        if (answer > 0) return 1;
        if (answer < 0) incomplete = 1;
    }
    return incomplete ? -1 : 0;
}

enum {
    NET_COMPARABLE = 1, NET_FORMATTABLE = 2, NET_CONVERTIBLE = 4, NET_EQUATABLE = 8,
    NET_SERIALIZABLE = 16, NET_CLONEABLE = 32, NET_DESERIALIZATION = 64
};

static int net_framework_generic_match(xxemul_dotnet_vm *vm, const char *source, const char *destination, const char **parent)
{
    const net_closed_type *closed = net_closed_type_named(vm, source);
    const xxemul_dotnet_type *type, *element;
    const char *suffix, *shape;
    const char *arg;
    size_t i, length;
    unsigned interfaces = 0;
    if (!closed || !closed->type.argument_count) return 0;
    type = &closed->type;
    suffix = strchr(source, '<');
    if (!suffix) return 0;
    length = (size_t)(suffix - source);
    element = type->arguments;
#define NET_GENERIC_NAME(name) (length == sizeof(name) - 1 && !memcmp(source, name, sizeof(name) - 1))
    if (NET_GENERIC_NAME("System.Collections.Generic.List`1") ||
        NET_GENERIC_NAME("System.Collections.ObjectModel.ReadOnlyCollection`1")) interfaces = 31;
    else if (NET_GENERIC_NAME("System.Collections.Generic.HashSet`1") || NET_GENERIC_NAME("System.Collections.Generic.SortedSet`1")) {
        interfaces = 18;
        if (net_generic_matches(destination, "System.Collections.Generic.ISet`1", element->name)) return 1;
    } else if (NET_GENERIC_NAME("System.Collections.Generic.LinkedList`1")) {
        interfaces = 26;
    } else if (NET_GENERIC_NAME("System.Collections.Generic.Queue`1") || NET_GENERIC_NAME("System.Collections.Generic.Stack`1"))
        interfaces = 24;
    else if (NET_GENERIC_NAME("System.Collections.Generic.Dictionary`2") ||
             NET_GENERIC_NAME("System.Collections.Generic.SortedDictionary`2") ||
             NET_GENERIC_NAME("System.Collections.Generic.SortedList`2")) {
        const net_closed_type *target = net_closed_type_named(vm, destination);
        if (target && target->type.argument_count == 2 &&
            (!strncmp(destination, "System.Collections.Generic.IDictionary`2<", sizeof("System.Collections.Generic.IDictionary`2<") - 1) ||
             !strncmp(destination, "System.Collections.Generic.IReadOnlyDictionary`2<", sizeof("System.Collections.Generic.IReadOnlyDictionary`2<") - 1)) &&
            !strcmp(element[0].name, target->type.arguments[0].name) &&
            !strcmp(element[1].name, target->type.arguments[1].name)) return 1;
        if (!strcmp(destination, "System.Collections.IDictionary")) return 1;
        interfaces = 26;
        if (strchr(destination, '<') && xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.KeyValuePair`2", 17,
                                                                        type->arguments, 2, &element) != XXEMUL_STATUS_OK) return 0;
    } else if (NET_GENERIC_NAME("System.Collections.Generic.Dictionary`2+KeyCollection") ||
               NET_GENERIC_NAME("System.Collections.Generic.Dictionary`2+ValueCollection") ||
               NET_GENERIC_NAME("System.Collections.Generic.SortedDictionary`2+KeyCollection") ||
               NET_GENERIC_NAME("System.Collections.Generic.SortedDictionary`2+ValueCollection")) {
        if (strstr(source, "+ValueCollection<")) ++element;
        interfaces = 26;
    } else if (NET_GENERIC_NAME("System.Collections.Generic.SortedList`2+KeyList") ||
               NET_GENERIC_NAME("System.Collections.Generic.SortedList`2+ValueList")) {
        if (strstr(source, "+ValueList<")) ++element;
        interfaces = 19;
    } else if (NET_GENERIC_NAME("System.Collections.Generic.EqualityComparer`1") || NET_GENERIC_NAME("System.Collections.Generic.Comparer`1")) {
        *parent = "System.Object";
        if (NET_GENERIC_NAME("System.Collections.Generic.Comparer`1"))
            return !strcmp(destination, "System.Collections.IComparer") ||
                   net_generic_matches(destination, "System.Collections.Generic.IComparer`1", element->name);
        return !strcmp(destination, "System.Collections.IEqualityComparer") ||
               net_generic_matches(destination, "System.Collections.Generic.IEqualityComparer`1", element->name);
    } else if ((shape = strstr(source, "+Enumerator<")) && shape < suffix && xxemul_dotnet_framework_generic_struct(source)) {
        *parent = "System.ValueType";
        if (!strcmp(destination, "System.IDisposable") || !strcmp(destination, "System.Collections.IEnumerator")) return 1;
        if (strstr(source, "+ValueCollection+")) ++element;
        else if ((NET_GENERIC_NAME("System.Collections.Generic.Dictionary`2+Enumerator") ||
                  NET_GENERIC_NAME("System.Collections.Generic.SortedDictionary`2+Enumerator")) &&
                 xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.KeyValuePair`2", 17, type->arguments, 2, &element) != XXEMUL_STATUS_OK)
            return 0;
        return net_generic_matches(destination, "System.Collections.Generic.IEnumerator`1", element->name);
    } else if (NET_GENERIC_NAME("System.Collections.Generic.IEnumerator`1")) {
        *parent = "System.Object";
        return !strcmp(destination, "System.IDisposable") || !strcmp(destination, "System.Collections.IEnumerator");
    } else if (NET_GENERIC_NAME("System.Linq.IOrderedEnumerable`1") || NET_GENERIC_NAME("System.Linq.IGrouping`2") ||
               NET_GENERIC_NAME("System.Linq.ILookup`2")) {
        interfaces = 16;
        if (NET_GENERIC_NAME("System.Linq.IGrouping`2")) ++element;
        else if (NET_GENERIC_NAME("System.Linq.ILookup`2") &&
                 xxemul_dotnet_vm_construct_type(vm, "System.Linq.IGrouping`2", 18, type->arguments, 2, &element) != XXEMUL_STATUS_OK)
            return 0;
    } else if (type->element_type == 17 && xxemul_dotnet_framework_generic_struct(source)) {
        *parent = "System.ValueType";
        return 0;
    }
#undef NET_GENERIC_NAME
    if (!interfaces) return 0;
    *parent = "System.Object";
    if (!strcmp(destination, "System.Collections.IEnumerable") ||
        (!strcmp(destination, "System.Collections.ICollection") && interfaces != 18 && interfaces != 16) ||
        (!strcmp(destination, "System.Collections.IList") && interfaces == 31)) return 1;
    for (i = 0; i < sizeof(vector_interfaces) / sizeof(*vector_interfaces); ++i) {
        if (!(interfaces & (1u << i))) continue;
        if (net_generic_matches(destination, vector_interfaces[i], element->name)) return 1;
        if (i >= 2 && net_generic_argument(destination, vector_interfaces[i], &arg, &length)) {
            int cacheable = 1;
            int answer = net_variant_reference(vm, element->name, strlen(element->name), arg, length, &cacheable);
            if (answer > 0) return 1;
        }
    }
    return 0;
}

static const char *net_framework_parent(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *match)
{
    static const struct { const char *name, *parent; } parents[] = {
        {"System.Exception", "System.Object"},
        {"System.SystemException", "System.Exception"},
        {"System.ApplicationException", "System.Exception"},
        {"Microsoft.CSharp.RuntimeBinder.RuntimeBinderException", "System.Exception"},
        {"System.Reflection.TargetInvocationException", "System.ApplicationException"},
        {"System.Reflection.TargetException", "System.ApplicationException"},
        {"System.Reflection.TargetParameterCountException", "System.ApplicationException"},
        {"System.Reflection.AmbiguousMatchException", "System.SystemException"},
        {"System.ArithmeticException", "System.SystemException"},
        {"System.DivideByZeroException", "System.ArithmeticException"},
        {"System.OverflowException", "System.ArithmeticException"},
        {"System.NullReferenceException", "System.SystemException"},
        {"System.InvalidCastException", "System.SystemException"},
        {"System.IndexOutOfRangeException", "System.SystemException"},
        {"System.ArrayTypeMismatchException", "System.SystemException"},
        {"System.RankException", "System.SystemException"},
        {"System.ArgumentException", "System.SystemException"},
        {"System.ArgumentNullException", "System.ArgumentException"},
        {"System.ArgumentOutOfRangeException", "System.ArgumentException"},
        {"System.InvalidOperationException", "System.SystemException"},
        {"System.Threading.SynchronizationLockException", "System.SystemException"},
        {"System.Threading.SemaphoreFullException", "System.SystemException"},
        {"System.Threading.ThreadStateException", "System.SystemException"},
        {"System.AggregateException", "System.Exception"},
        {"System.FormatException", "System.SystemException"},
        {"System.Xml.XmlException", "System.SystemException"},
        {"System.TypeInitializationException", "System.SystemException"},
        {"System.NotSupportedException", "System.SystemException"},
        {"System.NotImplementedException", "System.SystemException"},
        {"System.IO.IOException", "System.SystemException"},
        {"System.IO.InvalidDataException", "System.SystemException"},
        {"System.IO.FileNotFoundException", "System.IO.IOException"},
        {"System.IO.DirectoryNotFoundException", "System.IO.IOException"},
        {"System.IO.EndOfStreamException", "System.IO.IOException"},
        {"System.UnauthorizedAccessException", "System.SystemException"},
        {"System.ObjectDisposedException", "System.InvalidOperationException"},
        {"System.StackOverflowException", "System.SystemException"},
        {"System.OutOfMemoryException", "System.SystemException"},
        {"System.BadImageFormatException", "System.SystemException"},
        {"System.MemberAccessException", "System.SystemException"},
        {"System.FieldAccessException", "System.MemberAccessException"},
        {"System.Resources.MissingManifestResourceException", "System.SystemException"},
        {"System.Collections.Generic.KeyNotFoundException", "System.SystemException"},
        {"System.String", "System.Object"},
        {"System.ValueType", "System.Object"},
        {"System.Enum", "System.ValueType"},
        {"System.MulticastDelegate", "System.Delegate"},
        {"System.Delegate", "System.Object"},
        {"System.Array", "System.Object"}
    };
    static const char *const interfaces[] = {
        "System.IComparable", "System.IFormattable", "System.IConvertible", NULL,
        "System.Runtime.Serialization.ISerializable", "System.ICloneable", "System.Runtime.Serialization.IDeserializationCallback"
    };
    const char *parent = NULL;
    unsigned flags = 0;
    size_t i;
    if (net_framework_delegate(source)) return "System.MulticastDelegate";
    if (vm->closed_type_count && strchr(source, '`')) {
        if (net_framework_generic_match(vm, source, destination, &parent)) {
            *match = 1;
            return parent;
        }
        if (parent) return parent;
    }
    for (i = 0; i < sizeof(parents) / sizeof(*parents); ++i)
        if (!strcmp(source, parents[i].name)) {
            parent = parents[i].parent;
            break;
        }
    if (!parent && !strcmp(destination, "System.Reflection.MemberInfo") && !strcmp(source, "System.Type")) {
        *match = 1;
        return "System.Reflection.MemberInfo";
    }
    if (!parent && !strncmp(source, "System.", 7)) {
        const xxemul_dotnet_type scalar = net_named_type(vm, source);
        if (scalar.element_type >= 2 && scalar.element_type <= 13) {
            flags = NET_COMPARABLE | NET_CONVERTIBLE | NET_EQUATABLE;
            if (scalar.element_type >= 4) flags |= NET_FORMATTABLE;
        } else if (!strcmp(source, "System.IntPtr") || !strcmp(source, "System.UIntPtr")) flags = NET_SERIALIZABLE;
        else if (!strcmp(source, "System.Decimal"))
            flags = NET_COMPARABLE | NET_CONVERTIBLE | NET_EQUATABLE | NET_FORMATTABLE | NET_DESERIALIZATION;
        else if (!strcmp(source, "System.DateTime"))
            flags = NET_COMPARABLE | NET_CONVERTIBLE | NET_EQUATABLE | NET_FORMATTABLE | NET_SERIALIZABLE;
        else if (!strcmp(source, "System.Guid") || !strcmp(source, "System.TimeSpan"))
            flags = NET_COMPARABLE | NET_EQUATABLE | NET_FORMATTABLE;
        if (flags) parent = "System.ValueType";
    }
    if (!strcmp(source, "System.String")) {
        flags = NET_COMPARABLE | NET_CONVERTIBLE | NET_EQUATABLE | NET_CLONEABLE;
        *match = !strcmp(destination, "System.Collections.IEnumerable") ||
                 net_generic_matches(destination, vector_interfaces[4], "System.Char");
    } else if (!strcmp(source, "System.Enum")) flags = NET_COMPARABLE | NET_CONVERTIBLE | NET_FORMATTABLE;
    else if (!strcmp(source, "System.Exception")) {
        flags = NET_SERIALIZABLE;
        *match = !strcmp(destination, "System.Runtime.InteropServices._Exception");
    } else if (!strcmp(source, "System.Delegate")) flags = NET_SERIALIZABLE | NET_CLONEABLE;
    else if (!strcmp(source, "System.Array"))
        *match = !strcmp(destination, "System.ICloneable") || !strcmp(destination, "System.Collections.IList") ||
                 !strcmp(destination, "System.Collections.ICollection") || !strcmp(destination, "System.Collections.IEnumerable") ||
                 !strcmp(destination, "System.Collections.IStructuralComparable") || !strcmp(destination, "System.Collections.IStructuralEquatable");
    if ((flags & NET_EQUATABLE) &&
        (net_generic_matches(destination, "System.IComparable`1", source) ||
         net_generic_matches(destination, "System.IEquatable`1", source))) *match = 1;
    for (i = 0; i < sizeof(interfaces) / sizeof(*interfaces); ++i)
        if ((flags & (1u << i)) && interfaces[i] && !strcmp(destination, interfaces[i])) *match = 1;
    return parent;
}
/* Explore local interface edges once, including diamonds and cycles in
 * malformed input. Call the provider only for external interface edges. */
static int net_interface_assignable(xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type, const char *destination,
                                   int *cacheable)
{
    const xxemul_dotnet_program *program = vm->program;
    size_t pending_count = 0, count = program->type_def_count;
    uint32_t *pending = NULL, row = type->first_interface;
    uint8_t *visited = NULL;
    int answer = 0;
    while (row || pending_count) {
        if (!row) {
            row = program->types[pending[--pending_count]].first_interface;
            continue;
        }
        {
            const xxemul_dotnet_interface_impl *edge = &program->interfaces[row - 1];
            uint32_t token = edge->interface_token;
            size_t index = (token & 0x00ffffff) - 1;
            const char *name = xxemul_dotnet_type_name(program, token);
            row = edge->next;
            if (!name) {
                answer = -1;
                continue;
            }
            if (!strcmp(name, destination)) {
                answer = 1;
                break;
            }
            if ((token >> 24) == 27 && program->type_specs) {
                xxemul_dotnet_type spec;
                if (net_close_token(vm, token, NULL, &spec) == XXEMUL_STATUS_OK) {
                    net_closed_type *closed = net_closed_type_named(vm, spec.name);
                    const xxemul_dotnet_class *definition = net_class_token(program, spec.token);
                    if (closed && definition && (definition->token >> 24) == 2) {
                        net_type_context context = {closed, NULL, 0};
                        unsigned budget = 8192;
                        int match = net_generic_variance(vm, closed, destination, cacheable);
                        if (match <= 0) match = net_closed_interface_assignable(vm, definition, &context, destination, cacheable, 0, &budget);
                        if (match > 0) {
                            answer = 1;
                            break;
                        }
                        if (match < 0) answer = -1;
                        continue;
                    }
                }
            }
            if ((token >> 24) == 2 && index < count) {
                if (!program->types[index].first_interface) continue;
                if (!pending) {
                    pending = calloc(count, sizeof(*pending) + 1);
                    if (!pending) {
                        *cacheable = 0;
                        answer = -1;
                        break;
                    }
                    visited = (uint8_t *)(pending + count);
                }
                if (!visited[index]) {
                    visited[index] = 1;
                    pending[pending_count++] = (uint32_t)index;
                }
            } else {
                int external = net_framework_interface(vm, name, destination, cacheable);
                if (external < 0 && vm->config.assignability_callback) {
                    *cacheable = 0;
                    external = vm->config.assignability_callback(vm->config.assignability_context, name, destination);
                }
                if (external > 0) {
                    answer = 1;
                    break;
                }
                if (external < 0) answer = -1;
            }
        }
    }
    free(pending);
    return answer;
}

static int net_assignable(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    size_t depth;
    int incomplete = 0;
    if (!strcmp(source, destination) || !strcmp(destination, "System.Object")) return 1;
    /* The enumerators of the dictionaries. */
    if (!strcmp(destination, "System.Collections.IDictionaryEnumerator") &&
        !strncmp(source, "System.Collections.Generic.IEnumerator`1<System.Collections.Generic.KeyValuePair`2<",
                 sizeof("System.Collections.Generic.IEnumerator`1<System.Collections.Generic.KeyValuePair`2<") - 1)) return 1;
    for (depth = 0; depth <= vm->program->type_count + 32; ++depth) {
        net_closed_type *closed = net_closed_type_named(vm, source);
        const xxemul_dotnet_class *type = closed && closed->type.argument_count ?
            net_class_token(vm->program, closed->type.token) : net_class_named(vm, source);
        const char *parent = NULL, *shape;
        int answer = -1;
        if (closed && net_generic_variance(vm, closed, destination, cacheable) == 1) return 1;
        if (type && (type->token >> 24) == 2 && (!closed || closed->type.element_type == 17 || closed->type.element_type == 18)) {
            net_type_context context = {closed, NULL, 0};
            if (type->first_interface) {
                if (closed) {
                    unsigned budget = 8192;
                    answer = net_closed_interface_assignable(vm, type, &context, destination, cacheable, 0, &budget);
                } else answer = net_interface_assignable(vm, type, destination, cacheable);
                if (answer > 0) return 1;
                if (answer < 0) incomplete = 1;
            }
            if (!type->extends_token) return incomplete ? -1 : 0;
            if ((type->extends_token >> 24) == 27) {
                xxemul_dotnet_type base;
                if (net_close_token(vm, type->extends_token, &context, &base) != XXEMUL_STATUS_OK) return -1;
                parent = base.name;
            } else parent = xxemul_dotnet_type_name(vm->program, type->extends_token);
        } else if (type && (type->token >> 24) == 1 && type->enum_kind && !net_array_suffix(source)) {
            parent = "System.Enum";
        } else if ((shape = net_array_suffix(source)) != NULL) {
            const xxemul_dotnet_class *target = net_class_named(vm, destination);
            if (!(target && (target->token >> 24) == 2) && net_array_suffix(destination))
                return net_array_assignable(vm, source, destination, cacheable);
            if (!strcmp(shape, "[]")) {
                answer = net_vector_interface(vm, source, destination, cacheable);
                if (answer > 0) return 1;
                if (answer < 0) incomplete = 1;
            }
            parent = "System.Array";
        } else {
            int match = 0;
            if (!strcmp(source, "System.Object")) return incomplete ? -1 : 0;
            if (strchr(source, '<') && (answer = net_library_generic(vm, source, destination, cacheable)) >= 0)
                return answer ? 1 : incomplete ? -1 : 0;
            parent = net_framework_parent(vm, source, destination, &match);
            if (match) return 1;
            if (parent && !strcmp(parent, "System.MulticastDelegate") && net_delegate_variance_unknown(source, destination))
                incomplete = 1;
            if (!parent) {
                answer = net_framework_interface(vm, source, destination, cacheable);
                if (answer > 0) return 1;
                if (answer == 0) return incomplete ? -1 : 0;
            }
        }
        if (parent) {
            if (!strcmp(parent, destination)) return 1;
            source = parent;
        } else {
            /* The framework host knows the library classes. */
            if (depth && vm->bcl_calls && (answer = xxemul_dotnet_library_is(source, destination, 1)) >= 0)
                return answer ? 1 : incomplete ? -1 : 0;
            if (vm->config.assignability_callback) {
                /* The framework host always gives the same answer. */
                if (!vm->bcl_calls) *cacheable = 0;
                answer = vm->config.assignability_callback(vm->config.assignability_context, source, destination);
            }
            return answer > 0 ? 1 : answer == 0 && !incomplete ? 0 : -1;
        }
    }
    return -1;
}
static inline uint32_t net_type_pair(uint16_t source, uint16_t destination)
{
    return ((uint32_t)source << 16) | destination;
}

static inline net_type_relation *net_relation(xxemul_dotnet_vm *vm, uint32_t pair)
{
    return &vm->type_relations[((pair >> 16) * 31u + (uint16_t)pair) & 511u];
}

static inline int net_cached_relation(xxemul_dotnet_vm *vm, uint16_t source, uint16_t destination)
{
    uint32_t pair = net_type_pair(source, destination);
    const net_type_relation *entry;
    if (!source || !destination) return NET_NO_RELATION;
    if (source == destination) return 1;
    entry = net_relation(vm, pair);
    return entry->pair == pair ? entry->answer : NET_NO_RELATION;
}

static int net_object_assignable(xxemul_dotnet_vm *vm, const net_object *object, const char *destination, uint16_t destination_id)
{
    uint16_t source_id = object->type_id;
    int cacheable = 1, answer = net_cached_relation(vm, source_id, destination_id);
    if (answer != NET_NO_RELATION) return answer;
    answer = net_assignable(vm, object->type_name, destination, &cacheable);
    /* The host names a lazy sequence by its interface. In .NET Framework it
     * is an iterator, which is its own enumerator. */
    if (!answer && vm->bcl_calls && !strncmp(object->type_name, "System.Collections.Generic.IEnumerable`1<", 41)) {
        char *name = xxemul_dotnet_library_close("System.Collections.Generic.IEnumerator`1<!0>", object->type_name);
        answer = name ? net_assignable(vm, name, destination, &cacheable) : -1;
        free(name);
        /* The result of GroupBy is not an iterator, unlike one filtered from it. */
        if (answer > 0 && strstr(object->type_name, "<System.Linq.IGrouping`2<")) answer = -1;
    }
    /* A caller's assignability provider can be stateful or reenter the VM. */
    if (cacheable && source_id && destination_id) {
        uint32_t pair = net_type_pair(source_id, destination_id);
        *net_relation(vm, pair) = (net_type_relation){pair, answer};
    }
    return answer;
}

static xxemul_status net_require_assignable(xxemul_dotnet_vm *vm, const net_object *object, const char *destination, uint16_t destination_id)
{
    int answer = net_object_assignable(vm, object, destination, destination_id);
    if (answer > 0) return XXEMUL_STATUS_OK;
    return net_fail(vm, answer < 0 ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_ADDRESS_FAULT,
                    answer < 0 ? "unknown external type relationship: %s -> %s" : "incompatible object types: %s -> %s", object->type_name, destination);
}
static inline xxemul_dotnet_value_kind net_type_kind(const xxemul_dotnet_type *type)
{
#define I4 XXEMUL_DOTNET_VALUE_I4
#define I8 XXEMUL_DOTNET_VALUE_I8
#define F XXEMUL_DOTNET_VALUE_F
#define O XXEMUL_DOTNET_VALUE_OBJECT
#define R XXEMUL_DOTNET_VALUE_BYREF
#define N XXEMUL_DOTNET_VALUE_NATIVE
#define V NET_VALUE_STRUCT
    static const uint8_t kinds[] = {
        0, 0, I4, I4, I4, I4, I4, I4, I4, I4, I8, I8, F, F, O, N, R, V, O, 0, O, 0, 0, 0, N, N, 0, 0, O, O
    };
#undef I4
#undef I8
#undef F
#undef O
#undef R
#undef N
#undef V
    return type->supported && type->element_type < sizeof(kinds)
               ? (xxemul_dotnet_value_kind)kinds[type->element_type] : XXEMUL_DOTNET_VALUE_VOID;
}
static inline xxemul_dotnet_value_kind net_storage_kind(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type)
{
    if (type->supported && type->element_type == 12 && vm->pointer_size == 8) return NET_VALUE_F32;
    return net_type_kind(type);
}

/* The bounded VM can copy and box zero-initialized framework values even
 * when their constructors and fields are unavailable. */
int xxemul_dotnet_framework_struct(const char *name)
{
    return !strcmp(name, "System.Decimal") || !strcmp(name, "System.DateTime") ||
           !strcmp(name, "System.Guid") || !strcmp(name, "System.TimeSpan") || !strcmp(name, "System.ValueTuple") ||
           !strcmp(name, "System.Runtime.CompilerServices.TaskAwaiter") || !strcmp(name, "System.Reflection.ParameterModifier") ||
           !strcmp(name, "System.Runtime.CompilerServices.AsyncTaskMethodBuilder") ||
           !strcmp(name, "System.Threading.Tasks.ParallelLoopResult");
}
int xxemul_dotnet_framework_generic_struct(const char *name)
{
    const char *args = strchr(name, '<');
    static const char *const types[] = {
        "System.Nullable`1", "System.Collections.Generic.KeyValuePair`2",
        "System.Runtime.CompilerServices.AsyncTaskMethodBuilder`1", "System.Runtime.CompilerServices.TaskAwaiter`1",
        "System.Collections.Generic.List`1+Enumerator", "System.Collections.Generic.Dictionary`2+Enumerator",
        "System.Collections.Generic.Dictionary`2+KeyCollection+Enumerator", "System.Collections.Generic.Dictionary`2+ValueCollection+Enumerator",
        "System.Collections.Generic.HashSet`1+Enumerator", "System.Collections.Generic.Queue`1+Enumerator",
        "System.Collections.Generic.Stack`1+Enumerator", "System.Collections.Generic.LinkedList`1+Enumerator",
        "System.Collections.Generic.SortedSet`1+Enumerator", "System.Collections.Generic.SortedDictionary`2+Enumerator",
        "System.Collections.Generic.SortedDictionary`2+KeyCollection+Enumerator",
        "System.Collections.Generic.SortedDictionary`2+ValueCollection+Enumerator"
    };
    size_t i;
    if (!args) return 0;
    if ((size_t)(args - name) == sizeof("System.ValueTuple`1") - 1 &&
        !strncmp(name, "System.ValueTuple`", sizeof("System.ValueTuple`") - 1) && args[-1] >= '1' && args[-1] <= '8') return 1;
    for (i = 0; i < sizeof(types) / sizeof(*types); ++i)
        if ((size_t)(args - name) == strlen(types[i]) && !memcmp(name, types[i], (size_t)(args - name))) return 1;
    return 0;
}

xxemul_dotnet_value xxemul_dotnet_vm_default_value(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type)
{
    return net_value(net_storage_kind(vm, type), 0);
}

uint32_t xxemul_dotnet_vm_value_reference(xxemul_dotnet_value value)
{
    return value.kind == XXEMUL_DOTNET_VALUE_OBJECT || value.kind == NET_VALUE_STRUCT ? (uint32_t)value.bits : 0;
}

uint8_t xxemul_dotnet_primitive_type(const char *name)
{
    static const char *const names[] = {"System.Boolean", "System.Char", "System.SByte", "System.Byte", "System.Int16", "System.UInt16",
                                        "System.Int32", "System.UInt32",  "System.Int64", "System.UInt64", "System.Single", "System.Double"};
    size_t i;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(name, names[i])) return (uint8_t)(i + 2);
    if (!strcmp(name, "System.IntPtr")) return 24;
    if (!strcmp(name, "System.UIntPtr")) return 25;
    return 0;
}

static xxemul_dotnet_type net_named_type(const xxemul_dotnet_vm *vm, const char *name)
{
    xxemul_dotnet_type type;
    const xxemul_dotnet_class *defined;
    net_closed_type *closed = net_closed_type_named(vm, name);
    if (closed) return closed->type;
    memset(&type, 0, sizeof(type));
    type.name = (char *)name;
    type.supported = 1;
    type.element_type = xxemul_dotnet_primitive_type(name);
    if (type.element_type) return type;
    type.element_type = !strcmp(name, "System.Void") ? 1 : 18;
    if (!strcmp(name, "System.String")) type.element_type = 14;
    if (!strcmp(name, "System.Object")) type.element_type = 28;
    if (!strcmp(name, "System.RuntimeTypeHandle") || !strcmp(name, "System.RuntimeFieldHandle") ||
        !strcmp(name, "System.RuntimeMethodHandle"))
        type.element_type = 24;
    defined = type.element_type == 18 ? net_class_named(vm, name) : NULL;
    if (type.element_type == 18 && !defined) defined = xxemul_dotnet_library_enum(name);
    if (defined) type.token = defined->token;
    if (defined && defined->enum_kind) type.element_type = defined->enum_kind;
    else if (defined && defined->is_value_type) {
        type.element_type = 17;
        type.supported = !defined->is_generic && (defined->flags & 0x18) != 0x10;
    } else if (xxemul_dotnet_framework_struct(name)) type.element_type = 17;
    else if (defined && defined->extends_token) {
        const char *parent = xxemul_dotnet_type_name(vm->program, defined->extends_token);
        if (parent && (!strcmp(parent, "System.ValueType") || !strcmp(parent, "System.Enum"))) type.supported = 0;
    }
    return type;
}

/* Metadata and the closed type cache both outlive frames. A resolved type
 * can therefore be copied into a frame or heap slot without retaining it. */
static xxemul_status net_intern_type(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, const char *name,
                                     const xxemul_dotnet_type *arguments, net_closed_type **result)
{
    uint32_t bucket = net_name_hash(name) & 63u;
    net_closed_type *entry = vm->closed_types[bucket];
    size_t bytes = strlen(name) + 1, nargs = type->argument_count;
    for (; entry; entry = entry->next)
        if (!strcmp(entry->type.name, name)) {
            if (entry->type.element_type != type->element_type || entry->type.argument_count != nargs)
                return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "ambiguous instantiated type %s", name);
            *result = entry;
            return XXEMUL_STATUS_OK;
        }
    entry = net_generic_alloc(vm, sizeof(*entry) + nargs * sizeof(*arguments) + bytes);
    if (!entry) return net_allocation_failure(vm, vm->allocation_status);
    entry->type = *type;
    entry->type.arguments = nargs ? (xxemul_dotnet_type *)(entry + 1) : NULL;
    entry->type.name = (char *)(entry + 1) + nargs * sizeof(*arguments);
    if (nargs) memcpy(entry->type.arguments, arguments, nargs * sizeof(*arguments));
    memcpy(entry->type.name, name, bytes);
    entry->handle = NET_CLOSED_TYPE_TOKEN | ++vm->closed_type_count;
    entry->next = vm->closed_types[bucket];
    vm->closed_types[bucket] = entry;
    *result = entry;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_construct_type(xxemul_dotnet_vm *vm, const char *base, uint8_t kind,
                                             const xxemul_dotnet_type *arguments, uint16_t count, const xxemul_dotnet_type **result)
{
    xxemul_dotnet_type type = {.element_type = kind, .supported = 1, .argument_count = count, .depth = 1};
    const xxemul_dotnet_class *definition = net_class_named(vm, base);
    net_closed_type *entry;
    size_t i, prefix = strlen(base), size = prefix + 3;
    char *name, *out;
    xxemul_status status;
    if (definition) type.token = definition->token;
    for (i = 0; i < count; ++i) {
        size += strlen(arguments[i].name) + (i != 0);
        if (type.depth <= arguments[i].depth) type.depth = (uint8_t)(arguments[i].depth + 1);
    }
    if (size > 65536 || type.depth > NET_GENERIC_DEPTH)
        return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "constructed type nesting limit reached");
    name = malloc(size);
    if (!name) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    memcpy(name, base, prefix);
    out = name + prefix;
    *out++ = '<';
    for (i = 0; i < count; ++i) {
        size_t length = strlen(arguments[i].name);
        if (i) *out++ = ',';
        memcpy(out, arguments[i].name, length);
        out += length;
    }
    *out++ = '>';
    *out = 0;
    status = net_intern_type(vm, &type, name, arguments, &entry);
    free(name);
    if (status == XXEMUL_STATUS_OK) *result = &entry->type;
    return status;
}

static xxemul_status net_close_type(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, const net_type_context *context,
                                     xxemul_dotnet_type *result, unsigned depth)
{
    static const size_t max_name = 65536;
    const xxemul_dotnet_program *program = vm->program;
    xxemul_dotnet_type scratch[4], *arguments = scratch, closed = *type;
    const char *base, *suffix;
    char *name, *out;
    size_t i, count = type->argument_count, bytes;
    net_closed_type *entry;
    xxemul_status status = XXEMUL_STATUS_OK;
    unsigned kind = type->element_type;
    if (depth > NET_GENERIC_DEPTH)
        return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "generic type nesting limit reached");
    if (kind == 0x13 || kind == 0x1e) {
        const xxemul_dotnet_type *variables = NULL;
        size_t arity = 0;
        if (context && kind == 0x1e) {
            variables = context->method_arguments;
            arity = context->method_count;
        } else if (context && context->owner) {
            variables = context->owner->type.arguments;
            arity = context->owner->type.argument_count;
        }
        if (type->token >= arity)
            return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "unbound generic parameter %s", type->name);
        *result = variables[type->token];
        return XXEMUL_STATUS_OK;
    }
    if (!count && (kind == 0x11 || kind == 0x12) && (type->token >> 24) == 27) {
        uint32_t rid = type->token & 0x00ffffff;
        if (!rid || rid > program->type_spec_count) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid type specification");
        return net_close_type(vm, &program->type_specs[rid - 1], context, result, depth + 1);
    }
    if (!count || !type->supported) {
        *result = *type;
        return XXEMUL_STATUS_OK;
    }
    if (!type->open && (entry = net_closed_type_named(vm, type->name)) != NULL) {
        *result = entry->type;
        return XXEMUL_STATUS_OK;
    }
    if (count > sizeof(scratch) / sizeof(*scratch)) {
        arguments = malloc(count * sizeof(*arguments));
        if (!arguments) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    }
    closed.open = 0;
    closed.depth = 1;
    for (i = 0; i < count; ++i) {
        status = net_close_type(vm, &type->arguments[i], context, &arguments[i], depth + 1);
        if (status != XXEMUL_STATUS_OK) goto done;
        if (!arguments[i].supported) closed.supported = 0;
        if (closed.depth <= arguments[i].depth) closed.depth = (uint8_t)(arguments[i].depth + 1);
    }
    if (closed.depth > NET_GENERIC_DEPTH) {
        status = net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "generic type nesting limit reached");
        goto done;
    }
    if (kind == 0x11 || kind == 0x12) {
        const xxemul_dotnet_class *definition = net_class_token(program, type->token);
        if (!definition || ((type->token >> 24) == 2 && (definition->is_generic != count ||
            (kind == 0x11) != !!definition->is_value_type))) {
            status = net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid generic type definition: %s", type->name);
            goto done;
        }
        base = definition->name;
        suffix = ">";
        bytes = strlen(base) + 2;
        if (!strcmp(base, "System.Nullable`1") && (count != 1 || net_type_kind(arguments) == XXEMUL_DOTNET_VALUE_OBJECT ||
            net_nullable(arguments))) {
            status = net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid type argument for Nullable");
            goto done;
        }
        if ((definition->flags & 0x18) == 0x10 && kind == 0x11) closed.supported = 0;
    } else {
        base = "";
        suffix = type->name + strlen(type->arguments[0].name);
        bytes = strlen(suffix);
        closed.array_element_type = arguments[0].element_type;
        closed.token = arguments[0].token;
    }
    for (i = 0; i < count; ++i) {
        size_t length = strlen(arguments[i].name) + (i != 0);
        if (bytes >= max_name || length >= max_name - bytes) {
            status = net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "instantiated type name is too large");
            goto done;
        }
        bytes += length;
    }
    name = malloc(bytes + 1);
    if (!name) {
        status = net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        goto done;
    }
    memcpy(name, base, strlen(base));
    out = name + strlen(base);
    if (*base) *out++ = '<';
    for (i = 0; i < count; ++i) {
        size_t length = strlen(arguments[i].name);
        if (i) *out++ = ',';
        memcpy(out, arguments[i].name, length);
        out += length;
    }
    memcpy(out, suffix, strlen(suffix) + 1);
    status = net_intern_type(vm, &closed, name, arguments, &entry);
    free(name);
    if (status == XXEMUL_STATUS_OK) *result = entry->type;
done:
    if (arguments != scratch) free(arguments);
    return status;
}

static xxemul_status net_close_token(xxemul_dotnet_vm *vm, uint32_t token, const net_type_context *context,
                                      xxemul_dotnet_type *result)
{
    const xxemul_dotnet_program *program = vm->program;
    uint32_t rid = token & 0x00ffffff;
    const char *name;
    if ((token >> 24) == 27 && rid && rid <= program->type_spec_count && program->type_specs)
        return net_close_type(vm, &program->type_specs[rid - 1], context, result, 0);
    name = xxemul_dotnet_vm_type_name(vm, token);
    if (!name) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid type token 0x%08x", token);
    if (context && context->owner && context->owner->type.token == token) *result = context->owner->type;
    else *result = net_named_type(vm, name);
    return XXEMUL_STATUS_OK;
}

static const net_type_context *net_frame_context(const net_frame *frame)
{
    return frame && frame->instance ? &frame->instance->context : NULL;
}

static const xxemul_dotnet_method *net_frame_method(const xxemul_dotnet_vm *vm, const net_frame *frame)
{
    return frame->instance ? &frame->instance->method : &vm->program->methods[frame->location.method_index];
}

static int net_nullable(const xxemul_dotnet_type *type)
{
    return type->element_type == 17 && type->argument_count == 1 &&
           !strncmp(type->name, "System.Nullable`1<", sizeof("System.Nullable`1<") - 1);
}

static size_t net_public_default_constructor(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type)
{
    const xxemul_dotnet_program *program = vm->program;
    const xxemul_dotnet_class *owner = net_class_token(program, type->token);
    size_t i;
    if (!owner || (owner->token >> 24) != 2 || (owner->flags & (0x20 | 0x80))) return SIZE_MAX;
    for (i = 0; i < program->method_def_count; ++i) {
        const xxemul_dotnet_method *method = &program->methods[i];
        if (method->owner_token == owner->token && !strcmp(method->info.name, ".ctor") &&
            (method->info.flags & 7) == 6 && method->signature.has_this && !method->signature.parameter_count) return i;
    }
    return SIZE_MAX;
}

static xxemul_status net_check_generic_params(xxemul_dotnet_vm *vm, uint32_t first, const xxemul_dotnet_type *arguments, size_t count,
                                              const net_type_context *context)
{
    const xxemul_dotnet_program *program = vm->program;
    uint32_t row;
    for (row = first; row; row = program->generic_params[row - 1].next) {
        const xxemul_dotnet_generic_param *param = &program->generic_params[row - 1];
        const xxemul_dotnet_type *argument;
        int reference;
        uint32_t i;
        if (param->number >= count) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "generic argument index is out of range");
        argument = &arguments[param->number];
        reference = net_type_kind(argument) == XXEMUL_DOTNET_VALUE_OBJECT;
        if (((param->flags & 4) && !reference) || ((param->flags & 8) && (reference || net_nullable(argument))))
            return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "generic type constraint failed for %s", argument->name);
        if ((param->flags & 16) && reference && strcmp(argument->name, "System.Object") &&
            net_public_default_constructor(vm, argument) == SIZE_MAX)
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "no supported public parameterless constructor for %s", argument->name);
        for (i = param->first_constraint; i; i = program->generic_constraints[i - 1].next) {
            xxemul_dotnet_type constraint;
            int cacheable = 1;
            xxemul_status status = net_close_token(vm, program->generic_constraints[i - 1].type_token, context, &constraint);
            if (status != XXEMUL_STATUS_OK) return status;
            if (net_assignable(vm, argument->name, constraint.name, &cacheable) != 1)
                return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "%s does not satisfy constraint %s", argument->name, constraint.name);
        }
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_closed_method_name(xxemul_dotnet_vm *vm, xxemul_dotnet_method *method)
{
    const xxemul_dotnet_signature *signature = &method->signature;
    size_t i, prefix = strlen(method->info.type_name) + strlen(method->info.name) + 2;
    size_t size = prefix + 3 + strlen(signature->return_type.name);
    char *text, *out;
    for (i = 0; i < signature->parameter_count; ++i) size += strlen(signature->parameters[i].name) + (i != 0);
    text = net_generic_alloc(vm, size);
    if (!text) return net_allocation_failure(vm, vm->allocation_status);
    snprintf(text, prefix + 1, "%s::%s", method->info.type_name, method->info.name);
    method->info.selector = text;
    out = text + prefix;
    method->info.signature = out;
    *out++ = '(';
    for (i = 0; i < signature->parameter_count; ++i) {
        const char *name = signature->parameters[i].name;
        size_t length = strlen(name);
        if (i) *out++ = ',';
        memcpy(out, name, length);
        out += length;
    }
    *out++ = ')';
    memcpy(out, signature->return_type.name, strlen(signature->return_type.name) + 1);
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_close_method(xxemul_dotnet_vm *vm, size_t index, const net_type_context *context, net_closed_method **result)
{
    const xxemul_dotnet_method *original = &vm->program->methods[index];
    const xxemul_dotnet_signature *signature = &original->signature;
    uint32_t hash = (uint32_t)index + (context->owner ? context->owner->handle : 0);
    net_closed_method *entry;
    xxemul_dotnet_method *method;
    size_t i, bytes;
    xxemul_status status;
    if (context->method_count != (size_t)signature->generic)
        return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "generic method argument count does not match %s", original->info.selector);
    for (i = 0; i < context->method_count; ++i)
        hash = hash * 31 + net_name_hash(context->method_arguments[i].name);
    hash &= 63u;
    for (entry = vm->closed_methods[hash]; entry; entry = entry->next) {
        if (entry->index != index || entry->context.owner != context->owner) continue;
        for (i = 0; i < context->method_count; ++i)
            if (strcmp(entry->context.method_arguments[i].name, context->method_arguments[i].name)) break;
        if (i == context->method_count) {
            *result = entry;
            return XXEMUL_STATUS_OK;
        }
    }
    if (context->owner) {
        const xxemul_dotnet_class *owner = net_class_token(vm->program, context->owner->type.token);
        if (owner && owner->first_generic_param) {
            net_type_context declaring = {context->owner, NULL, 0};
            status = net_check_generic_params(vm, owner->first_generic_param, context->owner->type.arguments,
                                              context->owner->type.argument_count, &declaring);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    status = net_check_generic_params(vm, original->first_generic_param, context->method_arguments, context->method_count, context);
    if (status != XXEMUL_STATUS_OK) return status;
    bytes = sizeof(*entry) + (signature->parameter_count + original->local_count + context->method_count) * sizeof(xxemul_dotnet_type);
    entry = net_generic_alloc(vm, bytes);
    if (!entry) return net_allocation_failure(vm, vm->allocation_status);
    entry->index = index;
    entry->context = *context;
    method = &entry->method;
    *method = *original;
    if (context->owner) method->info.type_name = context->owner->type.name;
    method->signature.generic = 0;
    method->signature.parameters = (xxemul_dotnet_type *)(entry + 1);
    method->locals = method->signature.parameters + signature->parameter_count;
    entry->context.method_arguments = method->locals + method->local_count;
    if (context->method_count)
        memcpy(method->locals + method->local_count, context->method_arguments, context->method_count * sizeof(xxemul_dotnet_type));
    status = net_close_type(vm, &signature->return_type, context, &method->signature.return_type, 0);
    for (i = 0; status == XXEMUL_STATUS_OK && i < signature->parameter_count; ++i)
        status = net_close_type(vm, signature->parameters + i, context, method->signature.parameters + i, 0);
    for (i = 0; status == XXEMUL_STATUS_OK && i < method->local_count; ++i)
        status = net_close_type(vm, original->locals + i, context, method->locals + i, 0);
    if (status == XXEMUL_STATUS_OK) status = net_closed_method_name(vm, method);
    if (status != XXEMUL_STATUS_OK) {
        vm->generic_bytes -= bytes;
        free(entry);
        return status;
    }
    method->info.is_executable = method->code && method->signature.supported && !(method->info.flags & (0x400u | 0x2000u));
    entry->handle = NET_CLOSED_METHOD_TOKEN | ++vm->closed_method_count;
    entry->next = vm->closed_methods[hash];
    vm->closed_methods[hash] = entry;
    *result = entry;
    return XXEMUL_STATUS_OK;
}

static net_closed_method *net_closed_method_handle(const xxemul_dotnet_vm *vm, uint32_t handle)
{
    size_t i;
    for (i = 0; i < sizeof(vm->closed_methods) / sizeof(*vm->closed_methods); ++i) {
        net_closed_method *method;
        for (method = vm->closed_methods[i]; method; method = method->next)
            if (method->handle == handle) return method;
    }
    return NULL;
}

static size_t net_generic_method_definition(const xxemul_dotnet_program *program, const xxemul_dotnet_method *reference,
                                              uint32_t owner)
{
    size_t i;
    for (i = 0; i < program->method_def_count; ++i) {
        const xxemul_dotnet_method *definition = &program->methods[i];
        if (definition->owner_token == owner && definition->signature.has_this == reference->signature.has_this &&
            definition->signature.generic == reference->signature.generic &&
            !strcmp(definition->info.name, reference->info.name) && !strcmp(definition->info.signature, reference->info.signature))
            return i;
    }
    return SIZE_MAX;
}

static xxemul_status net_bind_generic_call(xxemul_dotnet_vm *vm, const net_type_context *caller, uint32_t token, size_t *index,
                                          net_closed_method **result)
{
    const xxemul_dotnet_program *program = vm->program;
    const xxemul_dotnet_method *method = &program->methods[*index];
    uint32_t owner_token = method->owner_token;
    const xxemul_dotnet_class *owner = net_class_token(program, owner_token);
    net_type_context context = {0};
    xxemul_dotnet_type small[4], *arguments = small, type;
    xxemul_status status = XXEMUL_STATUS_OK;
    size_t i;
    *result = NULL;
    if ((owner_token >> 24) == 27) {
        status = net_close_token(vm, owner_token, caller, &type);
        if (status != XXEMUL_STATUS_OK) return status;
        if (type.argument_count && (type.element_type == 0x11 || type.element_type == 0x12)) {
            context.owner = net_closed_type_named(vm, type.name);
            if ((type.token >> 24) == 2) {
                *index = net_generic_method_definition(program, method, type.token);
                if (*index == SIZE_MAX)
                    return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved method on %s: %s", type.name, method->info.name);
            }
        }
    } else if (owner && owner->is_generic) {
        if (!caller || !caller->owner || caller->owner->type.token != owner_token)
            return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "missing type arguments for %s", owner->name);
        context.owner = caller->owner;
    }
    if ((token >> 24) == 43) {
        const xxemul_dotnet_method_spec *spec = &program->method_specs[(token & 0x00ffffff) - 1];
        context.method_count = spec->argument_count;
        if (context.method_count > sizeof(small) / sizeof(*small)) {
            arguments = malloc(context.method_count * sizeof(*arguments));
            if (!arguments) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        }
        context.method_arguments = arguments;
        for (i = 0; i < spec->argument_count; ++i) {
            status = net_close_type(vm, spec->arguments + i, caller, arguments + i, 0);
            if (status != XXEMUL_STATUS_OK) break;
            if (!arguments[i].supported || arguments[i].element_type == 0x10) {
                status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported generic argument %s", arguments[i].name);
                break;
            }
        }
    }
    if (status == XXEMUL_STATUS_OK && (context.owner || context.method_count))
        status = net_close_method(vm, *index, &context, result);
    if (arguments != small) free(arguments);
    return status;
}

static int net_array_storage_equivalent(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *source, const xxemul_dotnet_type *destination)
{
    static const uint8_t reduced[] = {0, 0, 2, 3, 4, 4, 6, 6, 8, 8, 10, 10, 12, 13};
    unsigned from = source->element_type, to = destination->element_type;
    if (!source->supported || !destination->supported) return 0;
    if ((from == 24 && strcmp(source->name, "System.IntPtr")) ||
        (to == 24 && strcmp(destination->name, "System.IntPtr"))) return 0;
    if (from == 24 || from == 25) from = vm->pointer_size == 4 ? 8 : 10;
    if (to == 24 || to == 25) to = vm->pointer_size == 4 ? 8 : 10;
    return from >= 2 && from < sizeof(reduced) && to < sizeof(reduced) && reduced[from] == reduced[to];
}

static int net_array_assignable(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    const char *from_end = source + strlen(source), *to_end = destination + strlen(destination);
    const char *from = net_array_suffix_at(source, from_end), *to = net_array_suffix_at(destination, to_end);
    size_t left, right;
    char names[256], *space = names, *target;
    unsigned depth = 0;
    int answer;

    /* Signature nesting is limited by the loader. Literal metadata names
     * can still carry long runs of brackets, so bound this walk as well. */
    do {
        size_t shape = (size_t)(from_end - from);
        if ((size_t)(to_end - to) != shape || memcmp(from, to, shape)) return 0;
        if (++depth > 64) return -1;
        from_end = from;
        to_end = to;
        from = net_array_suffix_at(source, from_end);
        to = net_array_suffix_at(destination, to_end);
    } while (from && to);
    left = (size_t)(from_end - source);
    right = (size_t)(to_end - destination);
    if (left == right && !memcmp(source, destination, left)) return 1;
    if (left + right + 2 > sizeof(names)) {
        space = (char *)malloc(left + right + 2);
        if (!space) {
            *cacheable = 0;
            return -1;
        }
    }
    target = space + left + 1;
    memcpy(space, source, left);
    space[left] = 0;
    memcpy(target, destination, right);
    target[right] = 0;
    {
        xxemul_dotnet_type source_type = net_named_type(vm, space), target_type = net_named_type(vm, target);
        if (net_type_kind(&source_type) == XXEMUL_DOTNET_VALUE_OBJECT && net_type_kind(&target_type) == XXEMUL_DOTNET_VALUE_OBJECT)
            answer = net_assignable(vm, space, target, cacheable);
        else answer = net_array_storage_equivalent(vm, &source_type, &target_type);
    }
    if (space != names) free(space);
    return answer;
}
static inline uint32_t net_coerce_i4(unsigned element, uint32_t bits)
{
    switch (element) {
        case 2: return bits != 0;
        case 3: case 7: return (uint16_t)bits;
        case 4: return (uint32_t)(int32_t)(int8_t)bits;
        case 5: return (uint8_t)bits;
        case 6: return (uint32_t)(int32_t)(int16_t)bits;
        default: return bits;
    }
}

static xxemul_status net_add_object(xxemul_dotnet_vm *vm, const char *type_name, unsigned kind, uint32_t *reference);

static net_property *net_get_property(net_object *object, size_t field)
{
    net_property *property;
    for (property = object ? object->properties : NULL; property; property = property->next)
        if (property->field == field) break;
    return property;
}

static net_property *net_new_property(xxemul_dotnet_vm *vm, net_object *object, size_t field, const xxemul_dotnet_type *type)
{
    net_property *property;
#if UINTPTR_MAX > UINT32_MAX
    /* A class instance has no element type. Its first field can use that
     * storage without growing object headers on 64-bit hosts. */
    if (!object->kind && !object->properties) property = &object->first_property;
    else
#endif
        property = net_alloc(vm, sizeof(*property));
    if (property) {
        *property = (net_property){.field = field, .next = object->properties, .value = {0, net_storage_kind(vm, type)}, .type = type};
        object->properties = property;
    }
    return property;
}

xxemul_status xxemul_dotnet_vm_set_call_site_target(xxemul_dotnet_vm *vm, uint32_t site, const xxemul_dotnet_type *type, uint32_t target)
{
    net_object *object = net_object_at(vm, site);
    net_property *property;
    if (!object || object->properties) return XXEMUL_STATUS_INVALID_ARGUMENT;
    property = net_new_property(vm, object, SIZE_MAX, type);
    if (!property) return net_allocation_failure(vm, vm->allocation_status);
    property->value = net_value(XXEMUL_DOTNET_VALUE_OBJECT, target);
    return XXEMUL_STATUS_OK;
}

static net_object *net_struct_at(xxemul_dotnet_vm *vm, xxemul_dotnet_value value, const xxemul_dotnet_type *type)
{
    net_object *object = value.kind == NET_VALUE_STRUCT ? net_object_at(vm, value.bits) : NULL;
    return object && object->kind == NET_OBJECT_STRUCT && !strcmp(object->type_name, type->name) ? object : NULL;
}

static xxemul_status net_materialize_struct(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                           xxemul_dotnet_value *slot, net_object **object)
{
    uint32_t reference;
    xxemul_status status;
    if (slot->kind == NET_VALUE_STRUCT && slot->bits) {
        *object = net_struct_at(vm, *slot, type);
        return *object ? XXEMUL_STATUS_OK : net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid value type storage for %s", type->name);
    }
    status = net_add_object(vm, type->name, NET_OBJECT_STRUCT, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    *slot = net_value(NET_VALUE_STRUCT, reference);
    *object = net_object_at(vm, reference);
    (*object)->decimal_storage = (uint8_t)!strcmp(type->name, "System.Decimal");
    return XXEMUL_STATUS_OK;
}

/* Preserve the addresses of fields already exposed by ldflda. Allocate all
 * missing slots before replacing any existing field values. */
static xxemul_status net_prepare_struct_copy(xxemul_dotnet_vm *vm, net_object *destination, net_object *source, unsigned depth)
{
    net_property *from;
    if (depth == NET_STRUCT_MAX_DEPTH)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "value type nesting exceeds %u", NET_STRUCT_MAX_DEPTH);
    for (from = source->properties; from; from = from->next) {
        const xxemul_dotnet_type *type = from->type;
        net_property *to = net_get_property(destination, from->field);
        if (!to) to = net_new_property(vm, destination, from->field, type);
        if (!to) return net_allocation_failure(vm, vm->allocation_status);
        if (from->value.kind == NET_VALUE_STRUCT && from->value.bits) {
            net_object *child, *source_child = net_struct_at(vm, from->value, type);
            xxemul_status status;
            if (!source_child) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid nested value type");
            status = net_materialize_struct(vm, type, &to->value, &child);
            if (status == XXEMUL_STATUS_OK) status = net_prepare_struct_copy(vm, child, source_child, depth + 1);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    return XXEMUL_STATUS_OK;
}

static void net_apply_struct_copy(xxemul_dotnet_vm *vm, net_object *destination, net_object *source)
{
    net_property *to;
    if (destination->decimal_storage) {
        if (source) memcpy(destination->decimal_fields, source->decimal_fields, sizeof(destination->decimal_fields));
        else memset(destination->decimal_fields, 0, sizeof(destination->decimal_fields));
    }
    for (to = destination->properties; to; to = to->next) {
        const xxemul_dotnet_type *type = to->type;
        const net_property *from = net_get_property(source, to->field);
        if (to->value.kind == NET_VALUE_STRUCT && to->value.bits)
            net_apply_struct_copy(vm, net_struct_at(vm, to->value, type), from ? net_struct_at(vm, from->value, type) : NULL);
        else to->value = from ? from->value : net_value(net_storage_kind(vm, type), 0);
    }
}

static xxemul_status net_store_struct(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                     xxemul_dotnet_value input, xxemul_dotnet_value *output)
{
    net_object *source = net_struct_at(vm, input, type), *destination;
    xxemul_status status;
    if (input.kind != NET_VALUE_STRUCT || (input.bits && !source))
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "value does not match %s", type->name);
    if (output->kind == NET_VALUE_STRUCT && output->bits == input.bits) return XXEMUL_STATUS_OK;
    if (!source && (output->kind != NET_VALUE_STRUCT || !output->bits)) {
        *output = input;
        return XXEMUL_STATUS_OK;
    }
    status = net_materialize_struct(vm, type, output, &destination);
    if (status == XXEMUL_STATUS_OK && source) status = net_prepare_struct_copy(vm, destination, source, 0);
    if (status == XXEMUL_STATUS_OK) net_apply_struct_copy(vm, destination, source);
    return status;
}

static xxemul_status net_copy_struct(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                    xxemul_dotnet_value input, xxemul_dotnet_value *output)
{
    xxemul_dotnet_value copy = {0, NET_VALUE_STRUCT};
    xxemul_status status = net_store_struct(vm, type, input, &copy);
    if (status == XXEMUL_STATUS_OK) *output = copy;
    return status;
}

static inline xxemul_status net_coerce_type(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint16_t type_id,
                                    xxemul_dotnet_value input, xxemul_dotnet_value *output)
{
    xxemul_dotnet_value_kind expected = net_type_kind(type);
    if (!type->supported || (!expected && type->element_type != 1))
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported signature type %s", type->name);
    /* A fixed statement clears its pinned byref with ldc.i4.0 conv.u. */
    if (expected == XXEMUL_DOTNET_VALUE_BYREF && input.kind == XXEMUL_DOTNET_VALUE_NATIVE && !input.bits)
        input.kind = XXEMUL_DOTNET_VALUE_BYREF;
    if (input.kind != expected && (input.kind != NET_VALUE_F32 || expected != XXEMUL_DOTNET_VALUE_F))
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "value kind %u does not match %s", (unsigned)input.kind, type->name);
    if (expected == NET_VALUE_STRUCT) return net_copy_struct(vm, type, input, output);
    *output = input;
    if (expected == XXEMUL_DOTNET_VALUE_I4) {
        output->bits = net_coerce_i4(type->element_type, (uint32_t)input.bits);
    } else if (expected == XXEMUL_DOTNET_VALUE_NATIVE) output->bits = net_native_mask(vm, input.bits);
    else if (expected == XXEMUL_DOTNET_VALUE_F) {
        output->kind = net_storage_kind(vm, type);
        if (type->element_type == 12 && input.kind != NET_VALUE_F32)
            output->bits = net_double_bits(net_round_single(net_double(input.bits)));
    } else if (expected == XXEMUL_DOTNET_VALUE_OBJECT && input.bits) {
        net_object *object;
        xxemul_status status = net_require_object(vm, input, &object);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!type_id) type_id = net_stable_type_id(vm, type->name);
        if (type->element_type == 18 && type->argument_count && net_cached_relation(vm, object->type_id, type_id) != 1 &&
            !net_closed_type_named(vm, type->name)) {
            /* A variant conversion needs the type arguments of the target. */
            xxemul_dotnet_type closed;
            status = net_close_type(vm, type, NULL, &closed, 0);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        return net_require_assignable(vm, object, type->name, type_id);
    }
    return XXEMUL_STATUS_OK;
}
static inline xxemul_status net_coerce(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value input, xxemul_dotnet_value *output)
{
    return net_coerce_type(vm, type, 0, input, output);
}

static inline xxemul_status net_store_typed(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint16_t type_id,
                                           xxemul_dotnet_value input, xxemul_dotnet_value *slot)
{
    return net_type_kind(type) == NET_VALUE_STRUCT ? net_store_struct(vm, type, input, slot)
                                                  : net_coerce_type(vm, type, type_id, input, slot);
}
static xxemul_status net_reserve_object(xxemul_dotnet_vm *vm)
{
    while (vm->next_object_slot < vm->object_count && vm->objects[vm->next_object_slot]) ++vm->next_object_slot;
    if (vm->next_object_slot >= UINT32_MAX) return net_heap_limit(vm);
    if (vm->next_object_slot == vm->object_capacity) {
        size_t capacity = vm->object_capacity ? vm->object_capacity * 2 : 32;
        size_t extra;
        net_object **objects;
        if (capacity < vm->object_capacity || capacity > SIZE_MAX / sizeof(*objects)) return net_heap_limit(vm);
        extra = (capacity - vm->object_capacity) * sizeof(*objects);
        if (extra > vm->config.max_heap_bytes - vm->heap_bytes) return net_heap_limit(vm);
        objects = (net_object **)realloc(vm->objects, capacity * sizeof(*objects));
        if (!objects) return XXEMUL_STATUS_OUT_OF_MEMORY;
        vm->objects = objects;
        vm->object_capacity = capacity;
        vm->heap_bytes += extra;
    }
    return XXEMUL_STATUS_OK;
}
static uint32_t net_publish_object(xxemul_dotnet_vm *vm, net_object *object)
{
    size_t slot = vm->next_object_slot++;
    object->stress_pin = vm->stress_collection;
    vm->objects[slot] = object;
    if (slot == vm->object_count) ++vm->object_count;
    return (uint32_t)(slot + 1);
}
static void net_keep_literal(xxemul_dotnet_vm *vm, uint32_t reference)
{
    net_object *object = vm->objects[reference - 1];
    if (object->literal) return;
    object->literal = 1;
    object->literal_reference = reference;
    object->next_literal = vm->literals;
    vm->literals = object;
}
static uint32_t net_finalizer(const xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_class *type = net_class_named(vm, name);
    unsigned depth;
    for (depth = 0; depth < 64 && type && (type->token >> 24) == 2; ++depth) {
        if (type->finalizer_rid) return type->finalizer_rid;
        if ((type->extends_token >> 24) != 2) break;
        type = vm->program->types + (type->extends_token & 0xffffffu) - 1u;
    }
    return 0;
}

static xxemul_status net_add_object(xxemul_dotnet_vm *vm, const char *name, unsigned kind, uint32_t *reference)
{
    net_object *object;
    size_t bytes;
    xxemul_status status;
    if (!vm || !name || !*name || !reference) return XXEMUL_STATUS_INVALID_ARGUMENT;
    bytes = strlen(name) + 1;
    if (bytes > SIZE_MAX - sizeof(*object)) return XXEMUL_STATUS_LIMIT_REACHED;
    status = net_reserve_object(vm);
    if (status != XXEMUL_STATUS_OK) return status;
    object = (net_object *)net_alloc(vm, sizeof(*object) + bytes);
    if (!object) return vm->allocation_status;
    object->type_name = (char *)(object + 1);
    memcpy(object->type_name, name, bytes);
    object->kind = (uint16_t)kind;
    if (!kind && vm->bcl_calls) object->finalizer = net_finalizer(vm, name);
    object->type_id = net_type_id(vm, name);
    if (!kind || kind == 3) object->generic_dispatch = (uint8_t)net_type_has_generic_dispatch(vm, name);
    *reference = net_publish_object(vm, object);
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_new_object(xxemul_dotnet_vm *vm, const char *type_name, uint32_t *reference)
{
    return net_add_object(vm, type_name, 0, reference);
}
static void net_release_object_text(net_object *object)
{
    if (object->kind == 1 && !object->text.inline_storage) free(object->string);
}

static void net_drop_trace(xxemul_dotnet_vm *vm, net_object *object)
{
    if (object->trace) vm->heap_bytes -= sizeof(net_trace) + object->trace->capacity * sizeof(object->trace->items[0]);
    free(object->trace);
    object->trace = NULL;
}

/* The pending exception leaves or reaches a method at this depth. */
static void net_record_trace(xxemul_dotnet_vm *vm, size_t method, uint32_t library, size_t depth)
{
    net_object *object = net_object_at(vm, vm->exception_reference);
    net_trace *trace;
    if (!object || object->kind || !object->thrown || (object->trace && object->trace->depth <= depth)) return;
    trace = object->trace;
    if (!trace || trace->count == trace->capacity) {
        size_t capacity = trace ? trace->capacity * 2 : 8, had = trace ? sizeof(*trace) + trace->capacity * sizeof(trace->items[0]) : 0;
        trace = realloc(trace, sizeof(*trace) + capacity * sizeof(trace->items[0]));
        if (!trace) return;
        if (!had) trace->count = 0;
        trace->capacity = capacity;
        vm->heap_bytes += sizeof(*trace) + capacity * sizeof(trace->items[0]) - had;
        object->trace = trace;
    }
    trace->items[trace->count].method = method;
    trace->items[trace->count++].library = library;
    trace->depth = depth;
}

/* A library method raised an exception: give it the message and the methods of the .NET Framework. */
static void net_record_library(xxemul_dotnet_vm *vm, size_t method, const xxemul_dotnet_value *arguments, size_t count, size_t depth)
{
    net_code_cache *cache = &vm->code_cache[method];
    const net_object *raised = net_object_at(vm, vm->exception_reference);
    uint32_t library = 0;
    if (!cache->failures) cache->failures = vm->bcl_calls ? xxemul_dotnet_library_failures(&vm->program->methods[method].info) : UINT32_MAX;
    /* With a trace the exception comes from a method of the program that the service called. */
    if (cache->failures != UINT32_MAX && raised && (!raised->trace || !raised->trace->count))
        library = xxemul_dotnet_library_failed(vm->config.external_context, vm, cache->failures, vm->exception_reference, arguments, count);
    net_record_trace(vm, method, library, depth);
}

/* The same for a service inside the interpreter, which has no frame of its own. */
static xxemul_status net_library_fail(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, const char *type,
                                      const xxemul_dotnet_value *arguments, size_t count)
{
    const uint32_t first = vm->bcl_calls ? xxemul_dotnet_library_failures(&method->info) : UINT32_MAX;
    uint32_t library = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (first != UINT32_MAX) status = xxemul_dotnet_library_check(vm->config.external_context, vm, first, arguments, count, &library);
    if (!library && status == XXEMUL_STATUS_OK) status = net_managed_fail(vm, type);
    if (vm->exception_reference) net_record_trace(vm, (size_t)(method - vm->program->methods), library, vm->depth + 1);
    return status;
}

static void net_release_object(xxemul_dotnet_vm *vm, net_object *object)
{
    net_property *property = object->properties;
    if (object->kind == 1 && object->text.inline_storage) {
        vm->heap_bytes -= sizeof(*object) + sizeof("System.String") + object->length + 1;
        free(object);
        return;
    }
    while (property) {
        net_property *next = property->next;
#if UINTPTR_MAX > UINT32_MAX
        if (property != &object->first_property)
#endif
        {
            free(property);
            vm->heap_bytes -= sizeof(*property);
        }
        property = next;
    }
    vm->heap_bytes -= sizeof(*object) + strlen(object->type_name) + 1;
    if (!object->kind && object->thrown) net_drop_trace(vm, object);
    if (object->string) vm->heap_bytes -= object->length + 1;
    if (object->elements) vm->heap_bytes -= object->length * sizeof(*object->elements);
    if (net_is_array(object) && object->element_type.name) {
        vm->heap_bytes -= strlen(object->element_type.name) + 1;
        free(object->element_type.name);
    }
    net_release_object_text(object);
    free(object->elements);
    if (object->kind == NET_OBJECT_RECTANGULAR_ARRAY && object->dimensions) {
        vm->heap_bytes -= object->array_rank * sizeof(*object->dimensions);
        free(object->dimensions);
    }
    free(object);
}

static void net_discard_last_object(xxemul_dotnet_vm *vm, uint32_t *reference)
{
    size_t slot = *reference - 1;
    net_release_object(vm, vm->objects[slot]);
    vm->objects[slot] = NULL;
    vm->next_object_slot = slot;
    if (slot + 1 == vm->object_count) --vm->object_count;
    *reference = 0;
}
xxemul_status xxemul_dotnet_vm_alloc_string(xxemul_dotnet_vm *vm, size_t byte_count, uint32_t *reference, char **text)
{
    xxemul_status status;
    net_object *object;
    if (!vm || !reference || byte_count == SIZE_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = net_reserve_object(vm);
    if (status != XXEMUL_STATUS_OK) return status;
    /* Charge exactly the old object, type name and terminated byte buffer.
     * The old allocation path still decides failures at heap boundaries. */
    if (byte_count < SIZE_MAX - sizeof(*object) - sizeof("System.String")) {
        size_t bytes = sizeof(*object) + sizeof("System.String") + byte_count + 1;
        if (bytes <= vm->config.max_heap_bytes - vm->heap_bytes) {
            object = (net_object *)net_allocate(vm, bytes, 0);
            if (object) {
                memset(object, 0, sizeof(*object));
                object->type_name = (char *)(object + 1);
                memcpy(object->type_name, "System.String", sizeof("System.String"));
                if (!vm->string_type_id) vm->string_type_id = net_stable_type_id(vm, "System.String");
                object->type_id = vm->string_type_id;
                object->kind = 1;
                object->text.inline_storage = 1;
                object->string = object->type_name + sizeof("System.String");
                object->string[byte_count] = 0;
                object->length = byte_count;
                *reference = net_publish_object(vm, object);
                *text = object->string;
                return XXEMUL_STATUS_OK;
            }
        }
    }
    status = net_add_object(vm, "System.String", 1, reference);
    if (status != XXEMUL_STATUS_OK) return status;
    object = vm->objects[*reference - 1];
    object->string = (char *)net_alloc(vm, byte_count + 1);
    if (!object->string) {
        net_discard_last_object(vm, reference);
        return vm->allocation_status;
    }
    object->length = byte_count;
    *text = object->string;
    return XXEMUL_STATUS_OK;
}
void xxemul_dotnet_vm_finish_string(xxemul_dotnet_vm *vm, uint32_t reference)
{
    net_object *object = vm->objects[reference - 1];
    size_t i = 0, units = 0;
    /* Most strings are ASCII. Scan them a machine word at a time without
     * assuming alignment or byte order. */
    while (object->length - i >= sizeof(uint64_t)) {
        uint64_t word;
        memcpy(&word, object->string + i, sizeof(word));
        if (word & UINT64_C(0x8080808080808080)) break;
        i += sizeof(word);
    }
    while (i < object->length && (unsigned char)object->string[i] < 0x80) ++i;
    object->text.ascii = (uint8_t)(i == object->length);
    units = i;
    for (; i < object->length; ++i) {
        unsigned char c = (unsigned char)object->string[i];
        if ((c & 0xc0) != 0x80) units += c >= 0xf0 ? 2 : 1;
    }
    object->text.units = units;
}
size_t xxemul_dotnet_vm_string_units(const xxemul_dotnet_vm *vm, uint32_t reference, int *ascii)
{
    const net_object *object = vm->objects[reference - 1];
    if (ascii) *ascii = object->text.ascii;
    return object->text.units;
}
xxemul_status xxemul_dotnet_vm_new_string(xxemul_dotnet_vm *vm, const char *utf8, size_t byte_count, uint32_t *reference)
{
    char *text;
    xxemul_status status;
    if (!utf8 && byte_count) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!byte_count && vm && reference && vm->empty_string) {
        *reference = vm->empty_string;
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_alloc_string(vm, byte_count, reference, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    if (byte_count) memcpy(text, utf8, byte_count);
    xxemul_dotnet_vm_finish_string(vm, *reference);
    if (!byte_count) {
        vm->empty_string = *reference;
        net_keep_literal(vm, *reference);
    }
    return XXEMUL_STATUS_OK;
}
const char *xxemul_dotnet_vm_get_string(const xxemul_dotnet_vm *vm, uint32_t reference, size_t *byte_count)
{
    net_object *object = vm ? net_object_at(vm, reference) : NULL;
    if (byte_count) *byte_count = 0;
    if (!object || object->kind != 1) return NULL;
    if (byte_count) *byte_count = object->length;
    return object->string;
}
const char *xxemul_dotnet_vm_object_type(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    net_object *object = vm ? net_object_at(vm, reference) : NULL;
    return object ? object->type_name : NULL;
}
static xxemul_status net_create_array(xxemul_dotnet_vm *vm, const char *name, size_t element_bytes, size_t length,
                                       const net_array_dimension *dimensions, unsigned rank, uint32_t *reference)
{
    char *element_name;
    size_t i;
    net_object *object;
    xxemul_status status;
    xxemul_dotnet_type element;
    if (length > INT32_MAX || length > SIZE_MAX / sizeof(xxemul_dotnet_value)) return XXEMUL_STATUS_LIMIT_REACHED;
    status = net_add_object(vm, name, rank ? NET_OBJECT_RECTANGULAR_ARRAY : 2, reference);
    if (status != XXEMUL_STATUS_OK) return status;
    object = net_object_at(vm, *reference);
    element_name = (char *)net_alloc(vm, element_bytes + 1);
    if (!element_name) goto allocation_failed;
    memcpy(element_name, name, element_bytes);
    element = net_named_type(vm, element_name);
    element.name = element_name;
    object->element_type = element;
    {
        const xxemul_dotnet_class *type = net_class_named(vm, element_name);
        if ((type && type->is_generic) || !element.supported || element.element_type == 1) {
            net_discard_last_object(vm, reference);
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    if (rank) {
        object->dimensions = (net_array_dimension *)net_alloc(vm, rank * sizeof(*object->dimensions));
        if (!object->dimensions) goto allocation_failed;
        object->array_rank = (uint8_t)rank;
        memcpy(object->dimensions, dimensions, rank * sizeof(*dimensions));
    }
    object->length = length;
    if (length) {
        object->elements = (xxemul_dotnet_value *)net_alloc(vm, length * sizeof(*object->elements));
        if (!object->elements) goto allocation_failed;
        for (i = 0; i < length; ++i) object->elements[i].kind = net_storage_kind(vm, &element);
    }
    /* A synthesized element type has no metadata token. Use that slot for
     * the stable ID once the vector and its element name are published. */
    object->element_type.token = net_type_kind(&element) == XXEMUL_DOTNET_VALUE_OBJECT ?
                                 net_type_id(vm, object->element_type.name) : 0;
    return XXEMUL_STATUS_OK;
allocation_failed:
    net_discard_last_object(vm, reference);
    return vm->allocation_status;
}

xxemul_status xxemul_dotnet_vm_new_array(xxemul_dotnet_vm *vm, const char *element_type_name, size_t length, uint32_t *reference)
{
    char *name;
    size_t bytes;
    xxemul_status status;
    if (!vm || !element_type_name || !*element_type_name || !reference) return XXEMUL_STATUS_INVALID_ARGUMENT;
    bytes = strlen(element_type_name);
    if (bytes > SIZE_MAX - 3) return XXEMUL_STATUS_LIMIT_REACHED;
    name = (char *)malloc(bytes + 3);
    if (!name) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(name, element_type_name, bytes);
    memcpy(name + bytes, "[]", 3);
    status = net_create_array(vm, name, bytes, length, NULL, 0, reference);
    free(name);
    return status;
}
xxemul_status xxemul_dotnet_vm_array_set(xxemul_dotnet_vm *vm, uint32_t reference, size_t index, xxemul_dotnet_value value)
{
    net_object *array = vm ? net_object_at(vm, reference) : NULL;
    if (!array || !net_is_array(array) || index >= array->length) return XXEMUL_STATUS_ADDRESS_FAULT;
    return net_store_typed(vm, &array->element_type, (uint16_t)array->element_type.token, value, &array->elements[index]);
}

xxemul_status xxemul_dotnet_vm_initialize_array(xxemul_dotnet_vm *vm, uint32_t reference, uint32_t token)
{
    static const uint8_t widths[] = {0, 0, 1, 2, 1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
    net_object *array = net_object_at(vm, reference);
    uint32_t rid = token & 0x00ffffff;
    const xxemul_dotnet_field *field;
    unsigned element, width;
    size_t i;
    if (!reference) return net_managed_fail(vm, "System.ArgumentNullException");
    if (!array || !net_is_array(array) || (token >> 24) != 4 || !rid || rid > vm->program->field_count)
        return net_managed_fail(vm, "System.ArgumentException");
    field = &vm->program->fields[rid - 1];
    element = array->element_type.element_type;
    if (element >= sizeof(widths) || !(width = widths[element]) || !field->initial_data || array->length > field->initial_data_size / width)
        return net_managed_fail(vm, "System.ArgumentException");
    for (i = 0; i < array->length; ++i) {
        const uint8_t *p = field->initial_data + i * width;
        uint64_t bits = width == 1 ? p[0] : width == 2 ? xxemul_dotnet_u16(p) : xxemul_dotnet_u32(p);
        if (width == 8) bits |= (uint64_t)xxemul_dotnet_u32(p + 4) << 32;
        if (element == 12) {
            uint32_t packed = (uint32_t)bits;
            float number;
            memcpy(&number, &packed, sizeof(number));
            bits = net_double_bits(number);
        } else if (element <= 9) bits = net_coerce_i4(element, (uint32_t)bits);
        array->elements[i].bits = bits;
    }
    return XXEMUL_STATUS_OK;
}
const xxemul_dotnet_program *xxemul_dotnet_vm_get_program(const xxemul_dotnet_vm *vm)
{
    return vm ? vm->program : NULL;
}
const xxemul_dotnet_method_info *xxemul_dotnet_vm_caller(const xxemul_dotnet_vm *vm)
{
    return vm && vm->callback_caller < vm->program->method_count ? &vm->program->methods[vm->callback_caller].info : NULL;
}
xxemul_status xxemul_dotnet_vm_array_length(const xxemul_dotnet_vm *vm, uint32_t reference, size_t *length)
{
    net_object *object = vm ? net_object_at(vm, reference) : NULL;
    if (length) *length = 0;
    if (!object || !net_is_array(object) || !length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *length = object->length;
    return XXEMUL_STATUS_OK;
}
const xxemul_dotnet_type *xxemul_dotnet_vm_array_shape(const xxemul_dotnet_vm *vm, uint32_t reference,
                                                       unsigned *rank, int32_t *lower_bound)
{
    const net_object *object = vm ? net_object_at(vm, reference) : NULL;
    if (!object || !net_is_array(object)) return NULL;
    if (rank) *rank = object->array_rank ? object->array_rank : 1u;
    if (lower_bound) *lower_bound = object->array_rank ? object->dimensions[0].lower : 0;
    return &object->element_type;
}

static xxemul_status net_copy_array_prefix(xxemul_dotnet_vm *vm, const net_object *source, net_object *target, size_t count)
{
    size_t i;
    if (!count) return XXEMUL_STATUS_OK;
    if (net_storage_kind(vm, &source->element_type) != NET_VALUE_STRUCT &&
        !strcmp(source->element_type.name, target->element_type.name)) {
        memcpy(target->elements, source->elements, count * sizeof(*target->elements));
        return XXEMUL_STATUS_OK;
    }
    /* A struct slot may subsequently be written by reference. Preserve
     * that slot's value independently of the source array. */
    for (i = 0; i < count; ++i) {
        xxemul_status status = net_store_typed(vm, &target->element_type, (uint16_t)target->element_type.token,
                                               source->elements[i], &target->elements[i]);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_clone_array(xxemul_dotnet_vm *vm, uint32_t reference, uint32_t *clone)
{
    const net_object *object = net_object_at(vm, reference);
    xxemul_status status;
    if (!object) return net_managed_fail(vm, "System.NullReferenceException");
    if (!net_is_array(object)) return XXEMUL_STATUS_DECODE_ERROR;
    status = net_create_array(vm, object->type_name, strlen(object->element_type.name), object->length,
                              object->kind == NET_OBJECT_RECTANGULAR_ARRAY ? object->dimensions : NULL,
                              object->kind == NET_OBJECT_RECTANGULAR_ARRAY ? object->array_rank : 0u, clone);
    if (status == XXEMUL_STATUS_OK) status = net_copy_array_prefix(vm, object, net_object_at(vm, *clone), object->length);
    return status;
}

xxemul_status xxemul_dotnet_vm_array_index(xxemul_dotnet_vm *vm, uint32_t reference,
    const int32_t *indices, size_t count, size_t *index)
{
    const net_object *object = net_object_at(vm, reference);
    size_t i;
    if (!object) return net_managed_fail(vm, "System.NullReferenceException");
    if (!net_is_array(object)) return XXEMUL_STATUS_DECODE_ERROR;
    if (count != (object->array_rank ? object->array_rank : 1u))
        return net_managed_fail(vm, "System.ArgumentException");
    *index = 0;
    for (i = 0; i < count; ++i) {
        size_t length = object->array_rank ? object->dimensions[i].length : object->length;
        int64_t offset = (int64_t)indices[i] - (object->array_rank ? object->dimensions[i].lower : 0);
        if (offset < 0 || (uint64_t)offset >= length) return net_managed_fail(vm, "System.IndexOutOfRangeException");
        *index = *index * length + (size_t)offset;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_array_get(const xxemul_dotnet_vm *vm, uint32_t reference, size_t index, xxemul_dotnet_value *value)
{
    net_object *object = vm ? net_object_at(vm, reference) : NULL;
    if (value) memset(value, 0, sizeof(*value));
    if (!object || !net_is_array(object) || !value) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (index >= object->length) return XXEMUL_STATUS_ADDRESS_FAULT;
    *value = object->elements[index];
    value->kind = net_public_kind(value->kind);
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_box(xxemul_dotnet_vm *vm, const char *type_name, xxemul_dotnet_value value, uint32_t *reference)
{
    static const xxemul_dotnet_type boolean = {.element_type = 2, .name = "System.Boolean", .supported = 1};
    xxemul_dotnet_type type;
    xxemul_dotnet_value normalized;
    xxemul_status status;
    if (reference) *reference = 0;
    if (!vm || !type_name || !reference) return XXEMUL_STATUS_INVALID_ARGUMENT;
    type = net_named_type(vm, type_name);
    if (net_nullable(&type)) {
        status = xxemul_dotnet_vm_struct_field(vm, &type, &value, &boolean, 0, 0, &normalized);
        if (status != XXEMUL_STATUS_OK || !normalized.bits) return status;
        status = xxemul_dotnet_vm_struct_field(vm, &type, &value, type.arguments, 1, 0, &normalized);
        if (status != XXEMUL_STATUS_OK) return status;
        return xxemul_dotnet_vm_box(vm, type.arguments->name, normalized, reference);
    }
    if (net_type_kind(&type) == XXEMUL_DOTNET_VALUE_OBJECT || net_type_kind(&type) == XXEMUL_DOTNET_VALUE_VOID) return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = net_coerce_type(vm, &type, 0, value, &normalized);
    if (status != XXEMUL_STATUS_OK) return status;
    status = net_add_object(vm, type_name, 3, reference);
    if (status == XXEMUL_STATUS_OK) vm->objects[*reference - 1]->boxed = normalized;
    return status;
}
xxemul_status xxemul_dotnet_vm_unbox(const xxemul_dotnet_vm *vm, uint32_t reference, xxemul_dotnet_value *value)
{
    net_object *object = vm ? net_object_at(vm, reference) : NULL;
    if (value) memset(value, 0, sizeof(*value));
    if (!object || object->kind != 3 || !value) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *value = object->boxed;
    value->kind = net_public_kind(value->kind);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_clone(xxemul_dotnet_vm *vm, uint32_t source, uint32_t *copy)
{
    net_object *from = net_object_at(vm, source), *to;
    xxemul_dotnet_root root;
    xxemul_status status;
    *copy = 0;
    if (!from) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (from->kind == 3) return xxemul_dotnet_vm_box(vm, from->type_name, from->boxed, copy);
    if (from->kind) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = net_add_object(vm, from->type_name, 0, copy);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    to = net_object_at(vm, *copy);
    xxemul_dotnet_vm_push_root(vm, &root, net_value(XXEMUL_DOTNET_VALUE_OBJECT, *copy));
    status = net_prepare_struct_copy(vm, to, from, 0);
    if (status == XXEMUL_STATUS_OK) net_apply_struct_copy(vm, to, from);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

const xxemul_dotnet_class *xxemul_dotnet_vm_class_named(const xxemul_dotnet_vm *vm, const char *name)
{
    return net_class_named(vm, name);
}

const xxemul_dotnet_class *xxemul_dotnet_vm_enum_type(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    const xxemul_dotnet_class *type = object && object->kind == 3 ? net_class_named(vm, object->type_name) : NULL;
    if (!type && object && object->kind == 3) type = xxemul_dotnet_library_enum(object->type_name);
    return type && type->enum_kind ? type : NULL;
}

uint8_t xxemul_dotnet_vm_enum_kind(const xxemul_dotnet_vm *vm, const char *type_name)
{
    const xxemul_dotnet_class *type = type_name ? net_class_named(vm, type_name) : NULL;
    if (!type && type_name) type = xxemul_dotnet_library_enum(type_name);
    return type ? type->enum_kind : 0;
}

/* 1 yes, 0 no, -1 unknown */
int xxemul_dotnet_vm_object_is(xxemul_dotnet_vm *vm, uint32_t reference, const char *type)
{
    const net_object *object = net_object_at(vm, reference);
    int cacheable = 1;
    return object ? net_assignable(vm, object->type_name, type, &cacheable) : 0;
}

int xxemul_dotnet_vm_type_is(xxemul_dotnet_vm *vm, const char *source, const char *destination)
{
    int cacheable = 1;
    return net_assignable(vm, source, destination, &cacheable);
}

xxemul_status xxemul_dotnet_vm_boxed_array_item(xxemul_dotnet_vm *vm, uint32_t reference, size_t index, uint32_t *item)
{
    const net_object *array = net_object_at(vm, reference);
    xxemul_dotnet_value element;
    xxemul_status status;
    if (!array || !net_is_array(array)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (index >= array->length) return net_managed_fail(vm, "System.IndexOutOfRangeException");
    element = array->elements[index];
    if (element.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        *item = (uint32_t)element.bits;
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_box(vm, array->element_type.name, element, item);
    return status == XXEMUL_STATUS_OK ? status : net_allocation_failure(vm, status);
}

static int64_t net_signed(unsigned width, uint64_t bits);

xxemul_status xxemul_dotnet_vm_compare_boxed(xxemul_dotnet_vm *vm, uint32_t left, uint32_t right, int32_t *order)
{
    const net_object *a = net_object_at(vm, left), *b = net_object_at(vm, right);
    const xxemul_dotnet_class *type;
    xxemul_dotnet_type scalar;
    uint64_t x, y;
    if (!a) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (a->kind != 1 && a->kind != 3) {
        xxemul_status status;
        if (!b || (b->kind != 1 && b->kind != 3))
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "At least one object must implement IComparable.", NULL);
        status = xxemul_dotnet_vm_compare_boxed(vm, right, left, order);
        *order = -*order;
        return status;
    }
    if (!right) {
        *order = 1;
        return XXEMUL_STATUS_OK;
    }
    if (!b || b->kind != a->kind || strcmp(a->type_name, b->type_name)) {
        char message[96];
        const char *name = strncmp(a->type_name, "System.", 7) ? a->type_name : a->type_name + 7;
        snprintf(message, sizeof(message), "Object must be of type %.60s.", name);
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, NULL);
    }
    if (a->kind == 1) {
        if (a->length != b->length || memcmp(a->string, b->string, a->length))
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "culture-sensitive string comparison is unsupported");
        *order = 0;
        return XXEMUL_STATUS_OK;
    }
    x = a->boxed.bits;
    y = b->boxed.bits;
    scalar = net_named_type(vm, a->type_name);
    type = net_class_named(vm, a->type_name);
    switch (scalar.element_type) {
        case 2: case 5: case 7: case 9: case 11:
            if (scalar.element_type < 11) {
                x = (uint32_t)x;
                y = (uint32_t)y;
            }
            if (scalar.element_type < 8 && !(type && type->enum_kind)) *order = (int32_t)x - (int32_t)y;
            else *order = (x > y) - (x < y);
            break;
        case 3: case 4: case 6: case 8: case 10: {
            unsigned width = scalar.element_type == 10 ? 64 : 32;
            int64_t u = net_signed(width, x), v = net_signed(width, y);
            if (scalar.element_type < 8 && !(type && type->enum_kind)) *order = (int32_t)(u - v);
            else *order = (u > v) - (u < v);
            break;
        }
        case 12: case 13: {
            double u = net_double(x), v = net_double(y);
            *order = isnan(u) || isnan(v) ? !!isnan(v) - !!isnan(u) : (u > v) - (u < v);
            break;
        }
        default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_raise(xxemul_dotnet_vm *vm, uint32_t reference)
{
    net_object *object;
    if (!vm || !vm->running || !(object = net_object_at(vm, reference))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (net_object_assignable(vm, object, "System.Exception", net_stable_type_id(vm, "System.Exception")) != 1) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "throw requires System.Exception");
    if (object->trace) {
        object->trace->count = 0;
        object->trace->depth = SIZE_MAX;
    }
    object->throw_method = vm->result ? vm->result->method_index : SIZE_MAX;
    object->throw_pc = vm->result ? vm->result->pc : 0;
    object->thrown = 1;
    vm->exception_reference = reference;
    vm->exception_path = (net_exception_path){0};
    if (vm->result && vm->result->status == XXEMUL_STATUS_OK) {
        static const char prefix[] = "managed exception: ";
        size_t length = strlen(object->type_name);
        size_t available = sizeof(vm->result->diagnostic) - sizeof(prefix);
        if (length > available) length = available;
        vm->result->status = XXEMUL_STATUS_ADDRESS_FAULT;
        memcpy(vm->result->diagnostic, prefix, sizeof(prefix) - 1);
        memcpy(vm->result->diagnostic + sizeof(prefix) - 1, object->type_name, length);
        vm->result->diagnostic[sizeof(prefix) - 1 + length] = 0;
    }
    return XXEMUL_STATUS_ADDRESS_FAULT;
}
xxemul_status xxemul_dotnet_vm_raise_type(xxemul_dotnet_vm *vm, const char *type_name)
{
    uint32_t reference;
    xxemul_status status;
    if (!vm || !vm->running || !type_name) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (vm->out_of_memory && !strcmp(type_name, "System.OutOfMemoryException"))
        return xxemul_dotnet_vm_raise(vm, vm->out_of_memory);
    status = net_add_object(vm, type_name, 0, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    if (!strcmp(type_name, "System.DivideByZeroException"))
        net_object_at(vm, reference)->exception_fault = NET_EXCEPTION_DIVIDE_FAULT;
    else if (!strcmp(type_name, "System.NullReferenceException"))
        net_object_at(vm, reference)->exception_fault = NET_EXCEPTION_NULL_FAULT;
    return xxemul_dotnet_vm_raise(vm, reference);
}

xxemul_status xxemul_dotnet_vm_raise_detail(xxemul_dotnet_vm *vm, const char *type_name,
                                           const char *message, const char *parameter)
{
    static const char suffix[] = "\r\nParameter name: ";
    xxemul_status status;
    uint32_t reference, text;
    if (!vm || !vm->running || !type_name) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!message) message = !strcmp(type_name, "System.ArgumentNullException") ? "Value cannot be null." :
                            !strcmp(type_name, "System.ArgumentOutOfRangeException") ? "Specified argument was out of the range of valid values." :
                            "Value does not fall within the expected range.";
    status = net_add_object(vm, type_name, 0, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    {
        xxemul_dotnet_root root;
        net_object *object = net_object_at(vm, reference);
        size_t length = strlen(message);
        xxemul_dotnet_vm_push_root(vm, &root, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
        if (parameter) {
            size_t parameter_length = strlen(parameter);
            char *combined;
            status = xxemul_dotnet_vm_new_string(vm, parameter, parameter_length, &text);
            if (status == XXEMUL_STATUS_OK) {
                object->exception_parameter = text;
                status = xxemul_dotnet_vm_alloc_string(vm, length + sizeof(suffix) - 1 + parameter_length, &text, &combined);
                if (status == XXEMUL_STATUS_OK) {
                    memcpy(combined, message, length);
                    memcpy(combined + length, suffix, sizeof(suffix) - 1);
                    memcpy(combined + length + sizeof(suffix) - 1, parameter, parameter_length);
                    xxemul_dotnet_vm_finish_string(vm, text);
                }
            }
        } else status = xxemul_dotnet_vm_new_string(vm, message, length, &text);
        if (status == XXEMUL_STATUS_OK) object->exception_message = text;
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
    return status == XXEMUL_STATUS_OK ? xxemul_dotnet_vm_raise(vm, reference) : net_allocation_failure(vm, status);
}

int xxemul_dotnet_vm_exception_thrown(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    return object && object->thrown;
}

/* Give an exception the message and the parameter name of the .NET Framework. */
xxemul_status xxemul_dotnet_vm_describe_exception(xxemul_dotnet_vm *vm, uint32_t reference, const char *message, const char *parameter)
{
    xxemul_dotnet_root root;
    uint32_t text;
    xxemul_status status = XXEMUL_STATUS_OK;
    xxemul_dotnet_vm_push_root(vm, &root, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
    if (message) {
        status = xxemul_dotnet_vm_new_string(vm, message, strlen(message), &text);
        if (status == XXEMUL_STATUS_OK) net_object_at(vm, reference)->exception_message = text;
    }
    if (parameter && status == XXEMUL_STATUS_OK) {
        status = xxemul_dotnet_vm_new_string(vm, parameter, strlen(parameter), &text);
        if (status == XXEMUL_STATUS_OK) net_object_at(vm, reference)->exception_parameter = text;
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

/* The method at a position of the stack trace, NULL after the last one. */
const xxemul_dotnet_method *xxemul_dotnet_vm_exception_frame(const xxemul_dotnet_vm *vm, uint32_t reference, size_t position, uint32_t *library)
{
    const net_object *object = net_object_at(vm, reference);
    if (!object || object->kind || !object->thrown || !object->trace || position >= object->trace->count) return NULL;
    *library = object->trace->items[position].library;
    return vm->program->methods + object->trace->items[position].method;
}

uint32_t xxemul_dotnet_vm_exception_parameter(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    return object ? object->exception_parameter : 0;
}

/* The name of a type as the runtime writes it: List`1[System.Int32]. */
static void net_runtime_name(char *out, const char *name)
{
    uint64_t arguments = 0;
    size_t i, length = strcspn(name, "<[");
    int generic;
    /* A nested type itself has the short name, as an argument it has the full one. */
    while (length && name[length - 1] != '+') --length;
    generic = memchr(name, '`', length) != NULL;
    name += length;
    for (i = 0; name[i]; ++i) {
        out[i] = name[i];
        if (name[i] == '<') {
            /* Names of the compiler also start with this sign. */
            arguments = arguments << 1 | (generic && i && name[i - 1] != '+');
            if (arguments & 1) out[i] = '[';
            generic = 0;
        } else if (name[i] == '>') {
            if (arguments & 1) out[i] = ']';
            arguments >>= 1;
        } else if (name[i] == '`') generic = 1;
        else if (name[i] == ',') generic = 0;
    }
    out[i] = 0;
}

xxemul_status xxemul_dotnet_vm_invalid_cast(xxemul_dotnet_vm *vm, const char *source, const char *destination)
{
    static const char format[] = "Unable to cast object of type '%s' to type '%s'.";
    size_t bytes = strlen(source) + strlen(destination) + sizeof(format);
    char *message = malloc(bytes * 2), *names = message ? message + bytes : NULL;
    xxemul_status status;
    if (!message) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    net_runtime_name(names, source);
    net_runtime_name(names + strlen(source) + 1, destination);
    snprintf(message, bytes, format, names, names + strlen(source) + 1);
    status = xxemul_dotnet_vm_raise_detail(vm, "System.InvalidCastException", message, NULL);
    free(message);
    return status;
}
uint32_t xxemul_dotnet_vm_exception(const xxemul_dotnet_vm *vm)
{
    return vm ? vm->exception_reference : 0;
}
uint32_t xxemul_dotnet_vm_exception_exit_code(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    if (object && object->exception_fault == NET_EXCEPTION_DIVIDE_FAULT) return UINT32_C(0xc0000094);
    if (object && object->exception_fault == NET_EXCEPTION_NULL_FAULT) return UINT32_C(0xc0000005);
    return UINT32_C(0xe0434352);
}

uint32_t xxemul_dotnet_vm_exception_inner(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    return object ? object->inner_exception : 0;
}
uint32_t xxemul_dotnet_vm_exception_message(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    return object ? object->exception_message : 0;
}

void xxemul_dotnet_vm_set_exception(xxemul_dotnet_vm *vm, uint32_t reference, uint32_t message, uint32_t inner)
{
    net_object *object = net_object_at(vm, reference);
    if (object) {
        object->exception_message = message;
        object->inner_exception = inner;
    }
}
uint32_t *xxemul_dotnet_vm_exception_value(xxemul_dotnet_vm *vm, uint32_t reference, char which)
{
    net_object *object = net_object_at(vm, reference);
    if (!object) return NULL;
    return which == 'R' ? &object->exception_result : which == 'L' ? &object->exception_link : &object->exception_source;
}
unsigned xxemul_dotnet_vm_pointer_size(const xxemul_dotnet_vm *vm)
{
    return vm->pointer_size;
}
const char *xxemul_dotnet_vm_exception_initializer(const xxemul_dotnet_vm *vm, uint32_t reference)
{
    const net_object *object = net_object_at(vm, reference);
    return object && object->initializer_token ? xxemul_dotnet_vm_type_name(vm, object->initializer_token) : NULL;
}
uint64_t xxemul_dotnet_vm_instruction_count(const xxemul_dotnet_vm *vm)
{
    return vm && vm->result ? vm->result->instructions : 0;
}
xxemul_status xxemul_dotnet_vm_consume_instructions(xxemul_dotnet_vm *vm, uint64_t count)
{
    if (!vm || !vm->running || !vm->result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (count > vm->config.max_instructions - vm->result->instructions) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "nested CIL instruction limit reached");
    vm->result->instructions += count;
    return XXEMUL_STATUS_OK;
}

xxemul_dotnet_vm *xxemul_dotnet_vm_create(const xxemul_dotnet_program *program, const xxemul_dotnet_vm_config *config, xxemul_status *status)
{
    xxemul_dotnet_vm *vm;
    size_t i;
    if (status) *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!program || (config && config->max_call_depth > NET_MAX_CALL_DEPTH)) return NULL;
    vm = (xxemul_dotnet_vm *)calloc(1, sizeof(*vm));
    if (!vm) {
        if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    vm->program = program;
    vm->pointer_size = program->managed_pointer_size ? program->managed_pointer_size : program->pointer_size;
    vm->callback_caller = SIZE_MAX;
    if (config) vm->config = *config;
    if (!vm->config.max_instructions) vm->config.max_instructions = 100000;
    if (!vm->config.max_call_depth) vm->config.max_call_depth = NET_MAX_CALL_DEPTH;
    if (!vm->config.max_frame_bytes) vm->config.max_frame_bytes = 8u * 1024u * 1024u;
    if (!vm->config.max_stack_values) vm->config.max_stack_values = vm->config.max_frame_bytes / sizeof(xxemul_dotnet_value);
    if (!vm->config.max_heap_bytes) vm->config.max_heap_bytes = 16u * 1024u * 1024u;
    vm->collect_at = SIZE_MAX;
    vm->static_fields = (xxemul_dotnet_value *)calloc(program->field_count ? program->field_count : 1, sizeof(*vm->static_fields));
    vm->static_written = (uint8_t *)calloc(program->field_count ? program->field_count : 1, 1);
    vm->class_states = (uint8_t *)calloc(program->type_count ? program->type_count : 1, 1);
    vm->class_exceptions = (uint32_t *)calloc(program->type_count ? program->type_count : 1, sizeof(*vm->class_exceptions));
    vm->code_cache = (net_code_cache *)calloc(program->method_count ? program->method_count : 1, sizeof(*vm->code_cache));
    if (!vm->static_fields || !vm->static_written || !vm->class_states || !vm->class_exceptions || !vm->code_cache) {
        xxemul_dotnet_vm_destroy(vm);
        if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    for (i = 0; i < program->field_count; ++i) vm->static_fields[i].kind = net_storage_kind(vm, &program->fields[i].type);
    if (status) *status = XXEMUL_STATUS_OK;
    return vm;
}
void xxemul_dotnet_vm_destroy(xxemul_dotnet_vm *vm)
{
    size_t i;
    if (!vm) return;
    if (vm->profile_heap) {
        fprintf(stderr, "CIL heap: allocations=%" PRIu64 " bytes=%" PRIu64 " sampled=%" PRIu64
                " allocation_ms=%.3f collections=%" PRIu64 " mark_ms=%.3f sweep_ms=%.3f\n",
                vm->prof_allocations, vm->prof_bytes, vm->prof_samples,
                (double)vm->prof_allocation_time / 1000000.0, vm->prof_collections,
                (double)vm->prof_mark_time / 1000000.0, (double)vm->prof_sweep_time / 1000000.0);
    }
    for (i = 0; i < vm->object_count; ++i)
        if (vm->objects[i]) net_release_object(vm, vm->objects[i]);
    if (vm->code_cache)
        for (i = 0; i < vm->program->method_count; ++i) {
            free(vm->code_cache[i].boundaries);
            free(vm->code_cache[i].operations);
            free(vm->code_cache[i].scalar_leaf);
        }
    for (i = 0; i < sizeof(vm->closed_methods) / sizeof(*vm->closed_methods); ++i) {
        net_closed_method *entry = vm->closed_methods[i];
        while (entry) {
            net_closed_method *next = entry->next;
            free((char *)entry->method.info.selector);
            free(entry->cache.boundaries);
            free(entry->cache.operations);
            free(entry->cache.scalar_leaf);
            free(entry);
            entry = next;
        }
    }
    for (i = 0; i < sizeof(vm->kept_names) / sizeof(*vm->kept_names); ++i)
        while (vm->kept_names[i]) {
            net_kept_name *next = vm->kept_names[i]->next;
            free(vm->kept_names[i]);
            vm->kept_names[i] = next;
        }
    for (i = 0; i < sizeof(vm->closed_types) / sizeof(*vm->closed_types); ++i) {
        net_closed_type *entry = vm->closed_types[i];
        while (entry) {
            net_closed_type *next = entry->next;
            net_closed_field *field = entry->fields;
            while (field) {
                net_closed_field *next_field = field->next;
                free(field);
                field = next_field;
            }
            free(entry);
            entry = next;
        }
    }
    for (i = 0; i < NET_INLINE_FRAMES; ++i) free(vm->inline_frames[i].data);
    for (i = 0; i < sizeof(vm->frame_pages) / sizeof(*vm->frame_pages); ++i) {
        net_frame_storage *page = vm->frame_pages[i];
        size_t j;
        if (!page) continue;
        for (j = 0; j < NET_FRAME_PAGE_SIZE; ++j) free(page[j].data);
        free(page);
    }
    free(vm->objects);
    free(vm->heap_slots);
    free(vm->static_fields);
    free(vm->static_written);
    free(vm->class_states);
    free(vm->class_exceptions);
    free(vm->code_cache);
    free(vm);
}

static xxemul_status net_execute_call(xxemul_dotnet_vm *, size_t, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *, int);
static xxemul_status net_enter_call(xxemul_dotnet_vm *, size_t, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *, int);
static xxemul_status net_enter_closed_call(xxemul_dotnet_vm *, net_closed_method *, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *, int);
static xxemul_status net_execute_context(xxemul_dotnet_vm *, size_t, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *, int,
                                         net_closed_method *);
static inline xxemul_status net_execute(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                        size_t count, xxemul_dotnet_value *result)
{
    return net_execute_call(vm, index, arguments, count, result, 0);
}
static size_t net_initializer_index(const xxemul_dotnet_program *program, size_t owner)
{
    size_t i;
    if (program->initializers_indexed) {
        uint32_t rid = program->types[owner].initializer_rid;
        return rid ? rid - 1 : SIZE_MAX;
    }
    for (i = 0; i < program->method_def_count; ++i)
        if (program->methods[i].owner_token == program->types[owner].token && !strcmp(program->methods[i].info.name, ".cctor")) return i;
    return SIZE_MAX;
}
static size_t net_initializer_owner(const xxemul_dotnet_program *program, uint32_t token)
{
    uint32_t rid = token & 0xffffff;
    size_t owner;
    if (program->initializers_indexed)
        return (token >> 24) == 2 && rid && rid <= program->type_def_count ? rid - 1 : SIZE_MAX;
    for (owner = 0; owner < program->type_def_count; ++owner)
        if (program->types[owner].token == token) return owner;
    return SIZE_MAX;
}
static void net_clear_exception_result(xxemul_dotnet_vm *vm);

static xxemul_status net_initialize_type(xxemul_dotnet_vm *vm, uint32_t token, int field_access, net_closed_type *instance)
{
    size_t i, owner = net_initializer_owner(vm->program, token);
    xxemul_status status = XXEMUL_STATUS_OK;
    size_t caller_method = vm->result->method_index;
    uint32_t caller_pc = vm->result->pc;
    uint8_t *state;
    uint32_t *failure;
    if (owner == SIZE_MAX) return XXEMUL_STATUS_OK;
    if (vm->program->types[owner].is_generic && !instance)
        return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "generic type initialization requires type arguments");
    state = instance ? &instance->state : &vm->class_states[owner];
    failure = instance ? &instance->exception : &vm->class_exceptions[owner];
    if (*state == 2 || *state == 1) return XXEMUL_STATUS_OK;
    if (!field_access && (vm->program->types[owner].flags & NET_BEFORE_FIELD_INIT) &&
        net_initializer_index(vm->program, owner) != SIZE_MAX) return XXEMUL_STATUS_OK;
    if (*state == 3) return xxemul_dotnet_vm_raise(vm, *failure);
    if (*state == 4)
        return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "type initialization previously stopped: %s", vm->program->types[owner].name);
    if (vm->initialization_depth >= vm->config.max_call_depth) return net_frame_limit(vm, "type initialization depth limit reached");
    ++vm->initialization_depth;
    ++vm->collect_blocked;
    *state = 1;
    if ((i = net_initializer_index(vm->program, owner)) != SIZE_MAX) {
        const xxemul_dotnet_method *method = &vm->program->methods[i];
        xxemul_dotnet_value ignored;
        if (method->signature.has_this || method->signature.parameter_count || method->signature.return_type.element_type != 1)
            status = net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid type initializer signature");
        else if (instance) {
            net_type_context context = {instance, NULL, 0};
            net_closed_method *initializer;
            status = net_close_method(vm, i, &context, &initializer);
            if (status == XXEMUL_STATUS_OK) status = net_execute_context(vm, i, NULL, 0, &ignored, 0, initializer);
        } else status = net_execute(vm, i, NULL, 0, &ignored);
    }
    --vm->collect_blocked;
    --vm->initialization_depth;
    *state = status == XXEMUL_STATUS_OK ? 2 : 4;
    if (vm->exception_reference) {
        uint32_t inner = vm->exception_reference, wrapper;
        net_object *exception;
        net_clear_exception_result(vm);
        status = net_add_object(vm, "System.TypeInitializationException", 0, &wrapper);
        if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
        exception = net_object_at(vm, wrapper);
        exception->inner_exception = inner;
        exception->initializer_token = instance ? instance->handle : token;
        *failure = wrapper;
        *state = 3;
        vm->result->method_index = caller_method;
        vm->result->pc = caller_pc;
        return xxemul_dotnet_vm_raise(vm, wrapper);
    }
    if (status == XXEMUL_STATUS_OK) {
        vm->result->method_index = caller_method;
        vm->result->pc = caller_pc;
    }
    return status;
}
static inline xxemul_status net_initialize(xxemul_dotnet_vm *vm, uint32_t token, int field_access)
{
    return net_initialize_type(vm, token, field_access, NULL);
}
static inline xxemul_status net_push(xxemul_dotnet_vm *vm, net_frame *frame, xxemul_dotnet_value value)
{
    if (frame->count >= frame->capacity) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "evaluation stack exceeds declared max_stack");
    frame->stack[frame->count++] = value;
    return XXEMUL_STATUS_OK;
}
static inline xxemul_status net_pop(xxemul_dotnet_vm *vm, net_frame *frame, xxemul_dotnet_value *value)
{
    if (!frame->count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "evaluation stack underflow");
    *value = frame->stack[--frame->count];
    return XXEMUL_STATUS_OK;
}
enum net_fast_opcode {
    NET_FAST_NONE,
    NET_FAST_ARG,
    NET_FAST_ARG_FIELD,
    NET_FAST_LOCAL,
    NET_FAST_STORE,
    NET_FAST_I4,
    NET_FAST_CONSTANT,
    NET_FAST_BINARY,
    NET_FAST_ADD, NET_FAST_SUB, NET_FAST_MUL, NET_FAST_AND, NET_FAST_OR, NET_FAST_XOR,
    NET_FAST_BRANCH,
    NET_FAST_DUP,
    NET_FAST_POP,
    NET_FAST_RETURN,
    NET_FAST_REMAINDER,
    NET_FAST_LEAVE,
    NET_FAST_END_FINALLY,
    NET_FAST_VIRTUAL,
    NET_FAST_FIELD,
    NET_FAST_CHAR_ARRAY,
    NET_FAST_REF_ARRAY,
    NET_FAST_INT_ARRAY,
    NET_FAST_CONVERT,
    NET_FAST_LOAD_SEQUENCE,
    NET_FAST_I4_SEQUENCE,
    NET_FAST_INITIAL_LOCAL,
    NET_FAST_STORE_I4,
    NET_FAST_STORE_I8,
    NET_FAST_STORE_F,
    NET_FAST_I4_ADD_STORE,
    NET_FAST_I4_BRANCH_LESS,
    NET_FAST_TWO_ARG_FIELDS,
    NET_FAST_LOCAL_ARRAY_ELEMENT,
    NET_FAST_LOCAL_PAIR,
    NET_FAST_STATIC_LEAF_CALL,
    NET_FAST_DIRECT_FRAME_CALL,
    NET_FAST_VIRTUAL_FRAME_CALL,
    NET_FAST_ACCESSOR_CALL,
    NET_FAST_I4_ARRAY_ADD,
    NET_FAST_I4_MUL_ADD_STORE,
    NET_FAST_STATIC_I4_ADD,
    NET_FAST_STORE_REF_ARRAY,
};

enum net_load_kind {
    NET_LOAD_NONE, NET_LOAD_LOCAL, NET_LOAD_ARG, NET_LOAD_I4, NET_LOAD_I8, NET_LOAD_FLOAT,
};

enum net_load_tail {
    NET_LOAD_BINARY, NET_LOAD_BINARY_STORE, NET_LOAD_BRANCH, NET_LOAD_ELEMENT,
};

static uint16_t net_pack_opcode(uint32_t opcode)
{
    unsigned fast;
    switch (opcode) {
        case 0x02: case 0x03: case 0x04: case 0x05: case 0x0e: case 0xfe09:
            fast = NET_FAST_ARG; break;
        case 0x06: case 0x07: case 0x08: case 0x09: case 0x11: case 0xfe0c:
            fast = NET_FAST_LOCAL; break;
        case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x13: case 0xfe0e:
            fast = NET_FAST_STORE; break;
        case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x1c:
        case 0x1d: case 0x1e: case 0x1f: case 0x20:
            fast = NET_FAST_I4; break;
        case 0x21: case 0x23:
            fast = NET_FAST_CONSTANT; break;
        case 0x58: fast = NET_FAST_ADD; break;
        case 0x59: fast = NET_FAST_SUB; break;
        case 0x5a: fast = NET_FAST_MUL; break;
        case 0x5f: fast = NET_FAST_AND; break;
        case 0x60: fast = NET_FAST_OR; break;
        case 0x61: fast = NET_FAST_XOR; break;
        case 0x5d: fast = NET_FAST_REMAINDER; break;
        case 0x5b: case 0x5c: case 0x5e: case 0x62: case 0x63: case 0x64: fast = NET_FAST_BINARY; break;
        case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f: case 0x30: case 0x31: case 0x32:
        case 0x33: case 0x34: case 0x35: case 0x36: case 0x37:
        case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3e:
        case 0x3f: case 0x40: case 0x41: case 0x42: case 0x43: case 0x44:
            fast = NET_FAST_BRANCH; break;
        case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d: case 0x6e: case 0xd1: case 0xd2:
            fast = NET_FAST_CONVERT; break;
        case 0x25:
            fast = NET_FAST_DUP; break;
        case 0x26:
            fast = NET_FAST_POP; break;
        case 0x2a:
            fast = NET_FAST_RETURN; break;
        case 0xdd: case 0xde:
            fast = NET_FAST_LEAVE; break;
        case 0xdc:
            fast = NET_FAST_END_FINALLY; break;
        case 0x6f:
            fast = NET_FAST_VIRTUAL; break;
        case 0x7b: case 0x7d:
            fast = NET_FAST_FIELD; break;
        case 0x93: case 0x9d:
            fast = NET_FAST_CHAR_ARRAY; break;
        case 0x9a:
            fast = NET_FAST_REF_ARRAY; break;
        case 0xa2:
            fast = NET_FAST_STORE_REF_ARRAY; break;
        case 0x94: case 0x95: case 0x9e:
            fast = NET_FAST_INT_ARRAY; break;
        default: fast = NET_FAST_NONE; break;
    }
    /* Preserve the decoder's opcode spelling, including FE-prefixed values,
     * and keep the batch's dense dispatch key in the same decoded word. */
    if (opcode >= 0xfe00) opcode = 0x200 | (opcode & 0xff);
    return (uint16_t)(opcode | (fast << 10));
}

static inline uint32_t net_opcode(const net_operation *operation)
{
    uint32_t opcode = operation->opcode & 0x3ffu;
    return opcode & 0x200u ? (opcode & 0xffu) | 0xfe00u : opcode;
}

static unsigned net_load_kind_at(const xxemul_dotnet_method *method, const net_operation *operation)
{
    switch (operation->opcode >> 10) {
        case NET_FAST_LOCAL:
            return operation->operand < method->local_count ? NET_LOAD_LOCAL : NET_LOAD_NONE;
        case NET_FAST_ARG:
            return operation->operand < method->signature.parameter_count + (method->signature.has_this ? 1u : 0u)
                       ? NET_LOAD_ARG : NET_LOAD_NONE;
        case NET_FAST_I4: return NET_LOAD_I4;
        case NET_FAST_CONSTANT: return net_opcode(operation) == 0x21 ? NET_LOAD_I8 : NET_LOAD_FLOAT;
        default: return NET_LOAD_NONE;
    }
}

static int net_sequence_edge(const net_code_cache *cache, const net_operation *operation, uint32_t code_size)
{
    return operation->next < code_size && !(cache->boundaries[operation->next] & NET_REGION_CHANGE);
}

static int net_load_is_i4(const xxemul_dotnet_method *method, const net_operation *operation, unsigned kind)
{
    const xxemul_dotnet_type *type;
    size_t index = (size_t)operation->operand;
    size_t receiver = method->signature.has_this ? 1u : 0u;
    if (kind == NET_LOAD_I4) return 1;
    if (kind == NET_LOAD_LOCAL && method->info.init_locals) type = &method->locals[index];
    else if (kind == NET_LOAD_ARG && index >= receiver) type = &method->signature.parameters[index - receiver];
    else return 0;
    return type->supported && (type->element_type & ~1u) == 8;
}

static void net_set_fast_opcode(net_operation *operation, unsigned opcode)
{
    operation->opcode = (uint16_t)((operation->opcode & 0x3ffu) | (opcode << 10));
}

static void net_prepare_sequences(const xxemul_dotnet_program *program, const xxemul_dotnet_method *method,
                                   net_code_cache *cache, uint32_t count)
{
    uint32_t i, code_size = method->info.code_size;
    int takes_address = 0;
    for (i = 0; i < count; ++i) {
        uint32_t opcode = net_opcode(&cache->operations[i]);
        if (opcode == 0x0f || opcode == 0x12 || opcode == 0xfe0a || opcode == 0xfe0d) {
            takes_address = 1;
            break;
        }
    }
    for (i = 0; i + 1 < count; ++i) {
        net_operation *first = &cache->operations[i];
        const net_operation *last = first + 1;
        unsigned left = net_load_kind_at(method, first), right, tail, opcode, length = 2;
        int typed;
        if (!left || !net_sequence_edge(cache, first, code_size)) continue;
        right = net_load_kind_at(method, last);
        if (right) {
            if (i + 2 >= count || !net_sequence_edge(cache, last, code_size)) continue;
            ++last;
            ++length;
        }
        opcode = net_opcode(last);
        if (!net_sequence_edge(cache, last, code_size)) continue;
        if (right && opcode == 0x5a && !takes_address && i + length + 2 < count &&
            net_load_is_i4(method, first, left) && net_load_is_i4(method, first + 1, right) &&
            net_load_kind_at(method, last + 1) == NET_LOAD_I4 && net_opcode(last + 2) == 0x58 &&
            last[3].opcode >> 10 == NET_FAST_STORE && last[3].operand < method->local_count &&
            method->locals[last[3].operand].supported && (method->locals[last[3].operand].element_type & ~1u) == 8 &&
            net_sequence_edge(cache, last + 1, code_size) && net_sequence_edge(cache, last + 2, code_size) &&
            net_sequence_edge(cache, last + 3, code_size)) {
            first->binding.method = left | (right << 3);
            net_set_fast_opcode(first, NET_FAST_I4_MUL_ADD_STORE);
            continue;
        }
        if (right && opcode >= 0x58 && opcode <= 0x64) {
            tail = NET_LOAD_BINARY;
            if (i + length < count && last[1].opcode >> 10 == NET_FAST_STORE &&
                last[1].operand < method->local_count && net_sequence_edge(cache, last + 1, code_size)) {
                const xxemul_dotnet_type *type = &method->locals[last[1].operand];
                if (type->supported && ((type->element_type >= 8 && type->element_type <= 11) || type->element_type == 13)) {
                    tail = NET_LOAD_BINARY_STORE;
                    ++length;
                }
            }
        } else if (last->opcode >> 10 == NET_FAST_BRANCH && opcode != 0x2b && opcode != 0x38) {
            unsigned branch = opcode >= 0x38 ? opcode - 0x38 : opcode - 0x2b;
            if (!!right != (branch > 2)) continue;
            tail = NET_LOAD_BRANCH;
        } else if (right && (opcode == 0x94 || opcode == 0x95)) {
            tail = NET_LOAD_ELEMENT;
        } else if (left == NET_LOAD_LOCAL && right == NET_LOAD_LOCAL) {
            net_set_fast_opcode(first, NET_FAST_LOCAL_PAIR);
            continue;
        } else continue;
        /* Loads have no binding of their own. Keep every original entry for
         * branches into the sequence and stops between its instructions. */
        typed = !takes_address && tail != NET_LOAD_ELEMENT && net_load_is_i4(method, first, left) &&
                (!right || net_load_is_i4(method, first + 1, right)) &&
                (tail != NET_LOAD_BINARY_STORE || (method->locals[first[length - 1].operand].element_type & ~1u) == 8);
        first->binding.method = left | (right << 3) | (tail << 6) | (length << 8) | (opcode << 11);
        if (typed && tail == NET_LOAD_BINARY_STORE && opcode == 0x58)
            net_set_fast_opcode(first, NET_FAST_I4_ADD_STORE);
        else if (typed && tail == NET_LOAD_BRANCH && (opcode == 0x32 || opcode == 0x3f))
            net_set_fast_opcode(first, NET_FAST_I4_BRANCH_LESS);
        else if (tail == NET_LOAD_ELEMENT && left == NET_LOAD_LOCAL && right == NET_LOAD_LOCAL)
            net_set_fast_opcode(first, NET_FAST_LOCAL_ARRAY_ELEMENT);
        else net_set_fast_opcode(first, typed ? NET_FAST_I4_SEQUENCE : NET_FAST_LOAD_SEQUENCE);
    }
    for (i = 0; i < count; ++i) {
        net_operation *operation = &cache->operations[i];
        unsigned fast = operation->opcode >> 10;
        if (fast == NET_FAST_STORE || fast == NET_FAST_LOCAL) {
            const xxemul_dotnet_type *type;
            if (operation->operand >= method->local_count) {
                net_set_fast_opcode(operation, NET_FAST_NONE);
                continue;
            }
            type = &method->locals[operation->operand];
            if (!type->supported) continue;
            if (fast == NET_FAST_STORE) {
                if ((type->element_type & ~1u) == 8) net_set_fast_opcode(operation, NET_FAST_STORE_I4);
                else if ((type->element_type & ~1u) == 10) net_set_fast_opcode(operation, NET_FAST_STORE_I8);
                else if (type->element_type == 13) net_set_fast_opcode(operation, NET_FAST_STORE_F);
            } else if (!takes_address && method->info.init_locals && net_type_kind(type) != XXEMUL_DOTNET_VALUE_VOID) {
                net_set_fast_opcode(operation, NET_FAST_INITIAL_LOCAL);
            }
        } else if (fast == NET_FAST_ARG && !net_load_kind_at(method, operation)) {
            net_set_fast_opcode(operation, NET_FAST_NONE);
        } else if (fast == NET_FAST_ARG_FIELD && i + 3 < count && operation[2].opcode >> 10 == NET_FAST_ARG_FIELD &&
                   operation->operand == operation[2].operand) {
            net_set_fast_opcode(operation, NET_FAST_TWO_ARG_FIELDS);
        } else if (net_opcode(operation) == 0x8f && i + 5 < count &&
                   net_opcode(operation + 1) == 0x25 && net_load_kind_at(method, operation + 3) && net_opcode(operation + 4) == 0x58) {
            const char *name = xxemul_dotnet_type_name(program, (uint32_t)operation->operand);
            uint32_t load = net_opcode(operation + 2), store = net_opcode(operation + 5);
            unsigned j;
            if (!name || (strcmp(name, "System.Int32") && strcmp(name, "System.UInt32"))) continue;
            if ((load != 0x4a && (load != 0x71 || operation[2].operand != operation->operand)) ||
                (store != 0x54 && (store != 0x81 || operation[5].operand != operation->operand))) continue;
            for (j = 0; j < 6; ++j)
                if (!net_sequence_edge(cache, operation + j, code_size)) break;
            if (j == 6) {
                operation->operand |= (uint64_t)net_load_kind_at(method, operation + 3) << 48;
                net_set_fast_opcode(operation, NET_FAST_I4_ARRAY_ADD);
            }
        }
    }
}

static int net_decode_operation(const xxemul_dotnet_method *method, uint32_t pc, net_operation *operation)
{
    xxbyte_instruction instruction;
    if (xxbyte_decode(XXBYTE_FAMILY_DOTNET, 0, method->code + pc, method->info.code_size - pc, pc, &instruction) != XXBYTE_STATUS_OK || !instruction.size)
        return 0;
    operation->next = pc + instruction.size;
    operation->opcode = net_pack_opcode(instruction.opcode);
    operation->mnemonic_id = (uint16_t)instruction.id;
    operation->operand = instruction.opcode == 0x45 ? instruction.table_count : instruction.operand_count ? (uint64_t)instruction.operands[0].value : 0;
    operation->binding.method = 0;
    return 1;
}
static void net_bind_operation(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_operation *operation)
{
    const xxemul_dotnet_program *program = vm->program;
    uint32_t token = (uint32_t)operation->operand;
    /* The low word retains the metadata token for diagnostics. Unused high
     * bits hold the bound type IDs without enlarging the decoded opcode.
     * Bind only reached instructions. In particular a local MemberRef may
     * need a selector lookup that encoding validation does not require. */
    switch (net_opcode(operation)) {
        case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x13: case 0xfe0e:
            if (token < method->local_count && net_type_kind(&method->locals[token]) == XXEMUL_DOTNET_VALUE_OBJECT)
                operation->binding.valid_token = net_stable_type_id(vm, method->locals[token].name);
            break;
        case 0x28: case 0x6f: case 0x73: case 0xfe06: case 0xfe07:
            operation->binding.method = xxemul_dotnet_resolve_token(program, token);
            break;
        case 0x72: operation->binding.string_reference = 0; break;
        case 0x70: case 0x71: case 0x74: case 0x75: case 0x79: case 0x81: case 0x8c: case 0x8d:
        case 0x8f: case 0xa3: case 0xa4: case 0xa5: case 0xfe15: case 0xfe16: case 0xfe1c:
            operation->binding.type_name = xxemul_dotnet_type_name(program, token);
            if (operation->binding.type_name) {
                operation->operand |= (uint64_t)net_stable_type_id(vm, operation->binding.type_name) << 32;
                if (net_opcode(operation) == 0x8c)
                    operation->operand |= (uint64_t)xxemul_dotnet_primitive_type(operation->binding.type_name) << 48;
            }
            break;
        case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f: case 0x80: {
            uint32_t rid = token & 0xffffff;
            if ((token >> 24) == 10 && (net_opcode(operation) == 0x7e || net_opcode(operation) == 0x80))
                operation->binding.field_ref = xxemul_dotnet_field_info_token(program, token);
            else {
                const xxemul_dotnet_field *field = (token >> 24) == 4 && rid && rid <= program->field_count ? &program->fields[rid - 1] : NULL;
                operation->binding.field = field;
                if (field && !(field->flags & 0x10)) {
                    const char *owner = field->info.type_name ? field->info.type_name : xxemul_dotnet_type_name(program, field->owner_token);
                    if (owner) operation->operand |= (uint64_t)net_stable_type_id(vm, owner) << 32;
                    if (net_type_kind(&field->type) == XXEMUL_DOTNET_VALUE_OBJECT)
                        operation->operand |= (uint64_t)net_stable_type_id(vm, field->type.name) << 48;
                }
            }
            break;
        }
        case 0xd0: {
            unsigned table = token >> 24;
            uint32_t rid = token & 0xffffff;
            operation->binding.valid_token = rid && ((table == 4 && rid <= program->field_count) ||
                ((table == 1 || table == 2 || table == 27) && xxemul_dotnet_type_name(program, token)) ||
                ((table == 6 || table == 10) && xxemul_dotnet_resolve_token(program, token) != SIZE_MAX));
            break;
        }
        default: break;
    }
}
static xxemul_status net_bind_type_operand(xxemul_dotnet_vm *vm, const net_frame *frame, net_operation *operation)
{
    uint32_t token = (uint32_t)operation->operand;
    xxemul_dotnet_type type;
    xxemul_status status;
    if ((token >> 24) != 27) return XXEMUL_STATUS_OK;
    switch (net_opcode(operation)) {
        case 0x70: case 0x71: case 0x74: case 0x75: case 0x79: case 0x81: case 0x8c: case 0x8d:
        case 0x8f: case 0xa3: case 0xa4: case 0xa5: case 0xfe15: case 0xfe16: case 0xfe1c: case 0xd0:
            break;
        default: return XXEMUL_STATUS_OK;
    }
    status = net_close_token(vm, token, net_frame_context(frame), &type);
    if (status != XXEMUL_STATUS_OK) return status;
    if (net_opcode(operation) == 0xd0) {
        net_closed_type *entry;
        status = net_intern_type(vm, &type, type.name, type.arguments, &entry);
        if (status != XXEMUL_STATUS_OK) return status;
        operation->operand = token | ((uint64_t)entry->handle << 32);
    } else {
        operation->binding.type_name = type.name;
        operation->operand = token | ((uint64_t)net_stable_type_id(vm, type.name) << 32);
        if (net_opcode(operation) == 0x8c)
            operation->operand |= (uint64_t)xxemul_dotnet_primitive_type(type.name) << 48;
    }
    return XXEMUL_STATUS_OK;
}
static uint32_t net_field_initializer(const xxemul_dotnet_program *program, uint32_t token)
{
    uint32_t rid = token & 0x00ffffff;
    size_t owner;
    if ((token >> 24) != 4 || !rid || rid > program->field_count) return 0;
    token = program->fields[rid - 1].owner_token;
    owner = net_initializer_owner(program, token);
    return owner != SIZE_MAX && !program->types[owner].is_generic && (program->types[owner].flags & NET_BEFORE_FIELD_INIT) &&
           net_initializer_index(program, owner) != SIZE_MAX ? token : 0;
}

/* The CLR can start beforefieldinit constructors while preparing a caller.
 * Keep the failure recorded on its owner until a field instruction uses it. */
static xxemul_status net_entry_initializers(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_code_cache *callee)
{
    uint32_t pc = 0;
    while (pc < method->info.code_size) {
        net_operation decoded;
        const net_operation *operation;
        uint32_t opcode, token;
        if (callee->operations) operation = &callee->operations[callee->positions[pc]];
        else {
            if (!net_decode_operation(method, pc, &decoded))
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid CIL encoding at IL_%04x", pc);
            operation = &decoded;
        }
        opcode = net_opcode(operation);
        if ((opcode == 0x7e || opcode == 0x7f || opcode == 0x80) &&
            (token = net_field_initializer(vm->program, (uint32_t)operation->operand)) != 0) {
            size_t owner = net_initializer_owner(vm->program, token);
            if (!vm->class_states[owner]) {
                xxemul_status status = net_initialize(vm, token, 1);
                if (status != XXEMUL_STATUS_OK) {
                    if (vm->class_states[owner] != 3 || status != XXEMUL_STATUS_ADDRESS_FAULT) return status;
                    net_clear_exception_result(vm);
                }
            }
        }
        pc = operation->next;
    }
    callee->entry_checked = 1;
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_prepare_code(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_code_cache *cache)
{
    const size_t bytes_per_slot = sizeof(net_operation) + sizeof(uint32_t);
    uint32_t pc = 0, count = 0;
    if (cache->boundaries) return cache->status == XXEMUL_STATUS_OK ? cache->status : net_fail(vm, cache->status, "method contains invalid CIL encoding");
    cache->boundaries = (uint8_t *)net_alloc(vm, method->info.code_size);
    if (!cache->boundaries) return net_allocation_failure(vm, vm->allocation_status);
    /* Keep the original guest heap charge for validation. A bounded optional
     * host cache can be skipped without changing guest resource limits. */
    if (method->info.code_size && method->info.code_size < (NET_DECODED_LIMIT - vm->decoded_bytes) / bytes_per_slot) {
        size_t bytes = (method->info.code_size + 1u) * bytes_per_slot;
        cache->operations = (net_operation *)malloc(bytes);
        if (cache->operations) {
            cache->positions = (uint32_t *)(cache->operations + method->info.code_size + 1u);
            vm->decoded_bytes += bytes;
        }
    }
    cache->entry_checked = 1;
    while (pc < method->info.code_size) {
        net_operation operation;
        if (!net_decode_operation(method, pc, &operation)) {
            cache->status = XXEMUL_STATUS_DECODE_ERROR;
            return net_fail(vm, cache->status, "invalid CIL encoding at IL_%04x", pc);
        }
        cache->boundaries[pc] = 1;
        if (net_opcode(&operation) == 0x7b || net_opcode(&operation) == 0x7d) {
            uint32_t token = (uint32_t)operation.operand, rid = token & 0x00ffffff;
            if ((token >> 24) == 4 && rid && rid <= vm->program->field_count && vm->program->fields[rid - 1].type.element_type == 17)
                cache->value_storage = 1;
        }
        if (cache->entry_checked && (net_opcode(&operation) == 0x7e || net_opcode(&operation) == 0x7f || net_opcode(&operation) == 0x80) &&
            net_field_initializer(vm->program, (uint32_t)operation.operand)) cache->entry_checked = 0;
        if (cache->operations) {
            cache->positions[pc] = count;
            cache->operations[count++] = operation;
        }
        pc = operation.next;
    }
    if (cache->operations && !method->clause_count) {
        uint32_t i;
        /* Precompute the decoded destination for valid ordinary branches.
         * Invalid targets still fail only if checked dispatch takes them. */
        for (i = 0; i < count; ++i) {
            net_operation *operation = &cache->operations[i];
            if (operation->opcode >> 10 == NET_FAST_BRANCH) {
                operation->binding.jump = NULL;
                if (operation->operand < method->info.code_size) {
                    uint32_t target = (uint32_t)operation->operand;
                    if (cache->boundaries[target]) operation->binding.jump = &cache->operations[cache->positions[target]];
                }
            } else if (operation->opcode >> 10 == NET_FAST_ARG && i + 1 < count &&
                       operation[1].opcode == ((NET_FAST_FIELD << 10) | 0x7b)) {
                operation->opcode = (uint16_t)((operation->opcode & 0x3ffu) | (NET_FAST_ARG_FIELD << 10));
            }
        }
    }
    {
        size_t i;
        for (i = 0; i < method->clause_count; ++i) {
            const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
            uint64_t try_end = (uint64_t)clause->try_offset + clause->try_length;
            uint64_t handler_end = (uint64_t)clause->handler_offset + clause->handler_length;
            if (!clause->try_length || !clause->handler_length || try_end > method->info.code_size || handler_end > method->info.code_size ||
                !cache->boundaries[clause->try_offset] || !cache->boundaries[clause->handler_offset] ||
                (try_end < method->info.code_size && !cache->boundaries[(size_t)try_end]) ||
                (handler_end < method->info.code_size && !cache->boundaries[(size_t)handler_end]) ||
                (clause->try_offset < handler_end && clause->handler_offset < try_end)) {
                cache->status = XXEMUL_STATUS_INVALID_IMAGE;
                return net_fail(vm, cache->status, "invalid exception clause instruction boundaries");
            }
            if (clause->flags == 1) {
                uint32_t filter = clause->class_token_or_filter_offset;
                if (filter >= clause->handler_offset || !cache->boundaries[filter] ||
                    (filter < try_end && clause->try_offset < clause->handler_offset)) {
                    cache->status = XXEMUL_STATUS_INVALID_IMAGE;
                    return net_fail(vm, cache->status, "invalid filter instruction boundaries");
                }
                cache->boundaries[filter] |= NET_REGION_CHANGE;
                ++cache->filter_count;
            } else if (clause->flags != 0 && clause->flags != 2 && clause->flags != 4) {
                cache->status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return net_fail(vm, cache->status, "unsupported exception clause flags");
            }
            if (!clause->flags && !xxemul_dotnet_type_name(vm->program, clause->class_token_or_filter_offset)) {
                cache->status = XXEMUL_STATUS_INVALID_IMAGE;
                return net_fail(vm, cache->status, "invalid catch class token");
            }
            if (clause->flags == 2 || clause->flags == 4) ++cache->finalizer_count;
            /* Sequential execution can change region membership only when
             * the next instruction starts or ends a protected interval. */
            cache->boundaries[clause->try_offset] |= NET_REGION_CHANGE;
            cache->boundaries[clause->handler_offset] |= NET_REGION_CHANGE;
            if (try_end < method->info.code_size) cache->boundaries[(size_t)try_end] |= NET_REGION_CHANGE;
            if (handler_end < method->info.code_size) cache->boundaries[(size_t)handler_end] |= NET_REGION_CHANGE;
        }
    }
    if (cache->operations) {
        net_prepare_sequences(vm->program, method, cache, count);
        if (method->clause_count) {
            uint32_t i;
            /* The checked dispatcher handles protected-region edges before
             * the batch can resume at their destination. */
            for (i = 0; i < count; ++i) {
                net_operation *operation = &cache->operations[i];
                unsigned fast = operation->opcode >> 10;
                /* Sequence construction has already checked every edge it
                 * consumes, including the first load's outgoing edge. */
                if (!net_sequence_edge(cache, operation, method->info.code_size) &&
                    fast != NET_FAST_LEAVE && fast != NET_FAST_END_FINALLY &&
                    fast != NET_FAST_LOAD_SEQUENCE && fast != NET_FAST_I4_SEQUENCE &&
                    fast != NET_FAST_I4_ADD_STORE && fast != NET_FAST_I4_BRANCH_LESS &&
                    fast != NET_FAST_LOCAL_ARRAY_ELEMENT && fast != NET_FAST_LOCAL_PAIR)
                    net_set_fast_opcode(operation, NET_FAST_NONE);
            }
        }
        /* Like an unsupported opcode, this entry stops the batch. The last
         * real instruction still owns the edge to the end of the body. */
        cache->operations[count] = (net_operation){.next = method->info.code_size};
    }
    cache->status = XXEMUL_STATUS_OK;
    return XXEMUL_STATUS_OK;
}
static xxemul_status net_branch(xxemul_dotnet_vm *vm, const net_code_cache *cache, uint32_t length, int64_t target, uint32_t *pc)
{
    if (target < 0 || (uint64_t)target >= length || !cache->boundaries[(size_t)target])
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "branch target is not an instruction boundary: %lld", (long long)target);
    *pc = (uint32_t)target;
    return XXEMUL_STATUS_OK;
}
static unsigned net_width(const xxemul_dotnet_vm *vm, xxemul_dotnet_value value)
{
    return value.kind == XXEMUL_DOTNET_VALUE_I4 || (value.kind == XXEMUL_DOTNET_VALUE_NATIVE && vm->pointer_size == 4) ? 32 : 64;
}
static int net_integer(xxemul_dotnet_value value)
{
    return value.kind == XXEMUL_DOTNET_VALUE_I4 || value.kind == XXEMUL_DOTNET_VALUE_I8 || value.kind == XXEMUL_DOTNET_VALUE_NATIVE;
}
static uint64_t net_mask(unsigned width)
{
    return width == 32 ? UINT32_MAX : UINT64_MAX;
}
static int64_t net_signed(unsigned width, uint64_t bits)
{
    return width == 32 ? net_s32((uint32_t)bits) : net_s64(bits);
}
xxemul_status xxemul_dotnet_vm_binary(xxemul_dotnet_vm *vm, uint32_t opcode, xxemul_dotnet_value a,
                                       xxemul_dotnet_value b, xxemul_dotnet_value *out)
{
    unsigned width;
    uint64_t x, y, z = 0, mask;
    int64_t sx, sy;
    int checked = 0, unsign = 0;
    if (net_floating(a.kind) && net_floating(b.kind)) {
        double xfloat = net_double(a.bits), yfloat = net_double(b.bits), result;
        switch (opcode) {
            case 0x58: result = xfloat + yfloat; break;
            case 0x59: result = xfloat - yfloat; break;
            case 0x5a: result = xfloat * yfloat; break;
            case 0x5b: result = xfloat / yfloat; break;
            case 0x5d:
                result = fmod(xfloat, yfloat);
                if (isnan(result) && !isnan(xfloat) && !isnan(yfloat)) result = -fabs(result);
                break;
            default: return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "integer operands required");
        }
        if (a.kind == NET_VALUE_F32 && b.kind == NET_VALUE_F32) *out = net_value(NET_VALUE_F32, net_double_bits(net_round_single(result)));
        else *out = net_value(XXEMUL_DOTNET_VALUE_F, net_double_bits(result));
        return XXEMUL_STATUS_OK;
    }
    if (!net_integer(a) || !net_integer(b)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "numeric operands required");
    if (opcode >= 0x62 && opcode <= 0x64) {
        if (b.kind != XXEMUL_DOTNET_VALUE_I4 && b.kind != XXEMUL_DOTNET_VALUE_NATIVE)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "shift count must be int32 or native int");
    } else if (a.kind == XXEMUL_DOTNET_VALUE_NATIVE && b.kind == XXEMUL_DOTNET_VALUE_I4) {
        b = net_value(a.kind, (uint64_t)(int64_t)net_s32((uint32_t)b.bits));
    } else if (a.kind == XXEMUL_DOTNET_VALUE_I4 && b.kind == XXEMUL_DOTNET_VALUE_NATIVE) {
        a = net_value(b.kind, (uint64_t)(int64_t)net_s32((uint32_t)a.bits));
    } else if (a.kind != b.kind) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "binary operand types differ");
    width = net_width(vm, a);
    mask = net_mask(width);
    x = a.bits & mask;
    y = b.bits & mask;
    sx = net_signed(width, x);
    sy = net_signed(width, y);
    if (opcode >= 0xd6 && opcode <= 0xdb) {
        checked = 1;
        unsign = opcode & 1;
        opcode = opcode <= 0xd7 ? 0x58 : opcode <= 0xd9 ? 0x5a : 0x59;
    }
    switch (opcode) {
        case 0x58: z = x + y; break;
        case 0x59: z = x - y; break;
        case 0x5a: z = x * y; break;
        case 0x5b:
        case 0x5d:
            if (!y) return net_managed_fail(vm, "System.DivideByZeroException");
            if (sx == (width == 32 ? INT32_MIN : INT64_MIN) && sy == -1) return net_managed_fail(vm, "System.OverflowException");
            z = (uint64_t)(opcode == 0x5b ? sx / sy : sx % sy);
            break;
        case 0x5c:
        case 0x5e:
            if (!y) return net_managed_fail(vm, "System.DivideByZeroException");
            z = opcode == 0x5c ? x / y : x % y;
            break;
        case 0x5f: z = x & y; break;
        case 0x60: z = x | y; break;
        case 0x61: z = x ^ y; break;
        case 0x62: z = x << (y & (width - 1)); break;
        case 0x63: {
            unsigned shift = (unsigned)y & (width - 1);
            z = x >> shift;
            if (shift && (x & (UINT64_C(1) << (width - 1)))) z |= mask << (width - shift);
            break;
        }
        case 0x64: z = x >> (y & (width - 1)); break;
        default: return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported arithmetic opcode");
    }
    if (checked) {
        int overflow = 0;
        if (unsign) overflow = opcode == 0x58 ? x > mask - y : opcode == 0x59 ? x < y : y && x > mask / y;
        else {
            int64_t minimum = width == 32 ? INT32_MIN : INT64_MIN, maximum = width == 32 ? INT32_MAX : INT64_MAX;
            if (opcode == 0x58) overflow = (sy > 0 && sx > maximum - sy) || (sy < 0 && sx < minimum - sy);
            else if (opcode == 0x59) overflow = (sy < 0 && sx > maximum + sy) || (sy > 0 && sx < minimum + sy);
            else if (sx && sy) overflow = sx > 0 ? (sy > 0 ? sx > maximum / sy : sy < minimum / sx) : (sy > 0 ? sx < minimum / sy : sx < maximum / sy);
        }
        if (overflow) return net_managed_fail(vm, "System.OverflowException");
    }
    *out = net_value(a.kind, z & mask);
    return XXEMUL_STATUS_OK;
}
/* Relation: 0 equal, 1 greater, 2 less; unsigned floating comparisons include unordered. */
static xxemul_status net_compare(xxemul_dotnet_vm *vm, xxemul_dotnet_value a, xxemul_dotnet_value b, unsigned relation, int unsign, int *answer)
{
    if (net_public_kind(a.kind) != net_public_kind(b.kind)) {
        /* ldlen and conv.i can be compared with an int32 directly. */
        if (a.kind == XXEMUL_DOTNET_VALUE_I4 && b.kind == XXEMUL_DOTNET_VALUE_NATIVE)
            a = net_value(b.kind, (uint64_t)(int64_t)net_s32((uint32_t)a.bits));
        else if (b.kind == XXEMUL_DOTNET_VALUE_I4 && a.kind == XXEMUL_DOTNET_VALUE_NATIVE)
            b = net_value(a.kind, (uint64_t)(int64_t)net_s32((uint32_t)b.bits));
        else return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "comparison operand types differ");
    }
    if (net_floating(a.kind)) {
        double x = net_double(a.bits), y = net_double(b.bits);
        *answer = (unsign && (isnan(x) || isnan(y))) || (relation == 0 ? x == y : relation == 1 ? x > y : x < y);
    } else if (a.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        if (relation && !(unsign && relation == 1 && b.bits == 0)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid object relational comparison");
        if ((a.bits && !net_object_at(vm, a.bits)) || (b.bits && !net_object_at(vm, b.bits)))
            return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "invalid object comparison handle");
        *answer = relation ? a.bits != 0 : a.bits == b.bits;
    } else if (net_integer(a)) {
        unsigned width = net_width(vm, a);
        uint64_t x = a.bits & net_mask(width), y = b.bits & net_mask(width);
        *answer = relation == 0 ? x == y
                  : unsign      ? (relation == 1 ? x > y : x < y)
                                : (relation == 1 ? net_signed(width, x) > net_signed(width, y) : net_signed(width, x) < net_signed(width, y));
    } else return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid comparison operands");
    return XXEMUL_STATUS_OK;
}
static int64_t net_truncate_signed(double number, unsigned width)
{
    if (width == 32) {
        number = trunc(number);
        return number >= -0x1p31 && number < 0x1p31 ? (int32_t)number : INT32_MIN;
    }
    return number >= -0x1p63 && number < 0x1p63 ? (int64_t)number : INT64_MIN;
}

static uint64_t net_unchecked_float_integer(double number, unsigned width, int sign)
{
    if (width == 64 && !sign) {
        /* CLR unsigned 64-bit conversion adjusts the upper half before
         * using the signed conversion, including on an unordered input. */
        if (!(number < 0x1p63)) return (uint64_t)net_truncate_signed(number - 0x1p63, 64) ^ (UINT64_C(1) << 63);
        return (uint64_t)net_truncate_signed(number, 64);
    }
    return (uint64_t)net_truncate_signed(number, width == 64 || (width == 32 && !sign) ? 64 : 32);
}

static xxemul_status net_pointer_receiver(xxemul_dotnet_vm *vm, uint8_t primitive, xxemul_dotnet_value *value);
static xxemul_status net_pointer_convert(xxemul_dotnet_vm *vm, xxemul_dotnet_value input, xxemul_dotnet_value *out);
static xxemul_status net_convert(xxemul_dotnet_vm *vm, uint32_t opcode, xxemul_dotnet_value input, xxemul_dotnet_value *out)
{
    unsigned width = 0;
    int sign = 1, checked = 0, source_unsigned = 0, floating = 0;
    xxemul_dotnet_value_kind kind = XXEMUL_DOTNET_VALUE_I4;
    uint64_t bits;
    if ((opcode == 0xd3 || opcode == 0xe0) &&
        (input.kind == XXEMUL_DOTNET_VALUE_BYREF || input.kind == XXEMUL_DOTNET_VALUE_OBJECT))
        return net_pointer_convert(vm, input, out);
    if (!net_integer(input) && !net_floating(input.kind)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "conversion requires a numeric operand");
    switch (opcode) {
        case 0x67: width = 8; break;
        case 0x68: width = 16; break;
        case 0x69: width = 32; break;
        case 0x6a:
            width = 64;
            kind = XXEMUL_DOTNET_VALUE_I8;
            break;
        case 0x6b: floating = 4; break;
        case 0x6c: floating = 8; break;
        case 0x76:
            floating = 8;
            source_unsigned = 1;
            break;
        case 0x6d:
            width = 32;
            sign = 0;
            break;
        case 0x6e:
            width = 64;
            sign = 0;
            kind = XXEMUL_DOTNET_VALUE_I8;
            break;
        case 0xd1:
            width = 16;
            sign = 0;
            break;
        case 0xd2:
            width = 8;
            sign = 0;
            break;
        case 0xd3:
        case 0xe0:
            width = vm->pointer_size * 8;
            sign = opcode == 0xd3;
            kind = XXEMUL_DOTNET_VALUE_NATIVE;
            break;
        case 0xd4:
        case 0xd5:
            width = vm->pointer_size * 8;
            sign = opcode == 0xd4;
            kind = XXEMUL_DOTNET_VALUE_NATIVE;
            checked = 1;
            break;
        default:
            checked = 1;
            if (opcode >= 0x82 && opcode <= 0x8b) {
                static const unsigned widths[] = {8, 16, 32, 64, 8, 16, 32, 64, 0, 0};
                unsigned index = opcode - 0x82;
                width = widths[index];
                sign = index < 4 || index == 8;
                source_unsigned = 1;
                if (index == 3 || index == 7) kind = XXEMUL_DOTNET_VALUE_I8;
                if (index >= 8) {
                    kind = XXEMUL_DOTNET_VALUE_NATIVE;
                    width = vm->pointer_size * 8;
                }
            } else if (opcode >= 0xb3 && opcode <= 0xba) {
                unsigned index = opcode - 0xb3;
                width = 8u << (index / 2);
                sign = !(index & 1);
                if (index >= 6) kind = XXEMUL_DOTNET_VALUE_I8;
            } else return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported conversion");
    }
    if (floating) {
        double number;
        if (net_floating(input.kind)) {
            number = net_double(input.bits);
            if (floating == 4) number = net_round_single(number);
        } else {
            unsigned source_width = net_width(vm, input);
            if (source_unsigned) number = (double)(input.bits & net_mask(source_width));
            else {
                int64_t source = net_signed(source_width, input.bits);
                number = floating == 4 ? (double)(float)source : (double)source;
            }
        }
        *out = net_value(floating == 4 && vm->pointer_size == 8 ? NET_VALUE_F32 : XXEMUL_DOTNET_VALUE_F, net_double_bits(number));
        return XXEMUL_STATUS_OK;
    }
    if (checked && net_integer(input)) {
        unsigned source_width = net_width(vm, input);
        uint64_t source = input.bits & net_mask(source_width);
        int64_t signed_source = net_signed(source_width, source);
        uint64_t maximum = UINT64_MAX >> (64u - width + (unsigned)sign);
        int overflow;
        if (source_unsigned) {
            overflow = source > maximum;
            bits = source;
        } else if (signed_source < 0) {
            int64_t minimum = width == 64 ? INT64_MIN : -(INT64_C(1) << (width - 1));
            overflow = !sign || signed_source < minimum;
            bits = (uint64_t)signed_source;
        } else {
            overflow = (uint64_t)signed_source > maximum;
            bits = (uint64_t)signed_source;
        }
        if (overflow) return net_managed_fail(vm, "System.OverflowException");
    } else if (net_floating(input.kind)) {
        double number = net_double(input.bits);
        if (checked) {
            double upper = ldexp(1.0, (int)width - sign), lower = sign ? -upper : 0.0;
            if (vm->pointer_size == 4 && source_unsigned && width < 32) lower = 0.0;
            number = trunc(number);
            if (!(number >= lower && number < upper)) return net_managed_fail(vm, "System.OverflowException");
            bits = number < 0 ? (uint64_t)(int64_t)number : (uint64_t)number;
        } else bits = net_unchecked_float_integer(number, width, sign);
    } else {
        unsigned source_width = net_width(vm, input);
        bits = sign ? (uint64_t)net_signed(source_width, input.bits) : input.bits & net_mask(source_width);
    }
    if (width < 64) {
        uint64_t mask = (UINT64_C(1) << width) - 1;
        bits &= mask;
        if (sign && (bits & (UINT64_C(1) << (width - 1)))) bits |= ~mask;
    }
    if (kind == XXEMUL_DOTNET_VALUE_I4 || width == 32) bits = (uint32_t)bits;
    *out = net_value(kind, bits);
    return XXEMUL_STATUS_OK;
}

/* Runtime-bound numeric casts use the same clipping, rounding and
 * managed overflow behavior as the corresponding conv.* instructions. */
xxemul_status xxemul_dotnet_vm_convert_integer(xxemul_dotnet_vm *vm, xxemul_dotnet_value input, uint8_t target,
                                                int source_unsigned, int checked, xxemul_dotnet_value *out)
{
    static const uint8_t unchecked[] = {0x67, 0xd2, 0x68, 0xd1, 0x69, 0x6d, 0x6a, 0x6e};
    uint32_t opcode;
    if (target == 3) target = 7; /* Char */
    if (target < 4 || target > 11) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (checked) {
        opcode = source_unsigned ? 0x82u + (target - 4u) / 2u + (target & 1u) * 4u : 0xb3u + target - 4u;
    } else if (target >= 10 && net_integer(input)) {
        /* Extension to 64 bits depends on the source's signedness. */
        opcode = source_unsigned ? 0x6e : 0x6a;
    } else opcode = unchecked[target - 4];
    return net_convert(vm, opcode, input, out);
}

static xxemul_dotnet_value *net_managed_slot(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, const xxemul_dotnet_type **type);

static xxemul_dotnet_value net_address_of(xxemul_dotnet_value *slot)
{
    return net_value(XXEMUL_DOTNET_VALUE_BYREF, (uint64_t)(uintptr_t)slot);
}

static const xxemul_dotnet_type net_deleted_slot = {0};

static inline size_t net_heap_slot_index(uintptr_t address, size_t capacity)
{
    return (size_t)((address >> 4) ^ (address >> 13) ^ (address >> 22)) & (capacity - 1);
}

static inline const net_heap_slot *net_find_heap_slot(const xxemul_dotnet_vm *vm, uintptr_t address)
{
    size_t index, mask;
    if (!vm->heap_slot_capacity) return NULL;
    mask = vm->heap_slot_capacity - 1;
    index = net_heap_slot_index(address, vm->heap_slot_capacity);
    while (vm->heap_slots[index].type) {
        const net_heap_slot *slot = &vm->heap_slots[index];
        if ((uintptr_t)slot->value == address) return slot;
        index = (index + 1) & mask;
    }
    return NULL;
}

static xxemul_status net_grow_heap_slots(xxemul_dotnet_vm *vm)
{
    size_t old_capacity = vm->heap_slot_capacity;
    size_t capacity = old_capacity ? old_capacity : 32, i, extra;
    net_heap_slot *slots;
    if (vm->heap_slot_count >= capacity / 2) {
        if (capacity > SIZE_MAX / 2 / sizeof(*slots)) return net_heap_limit(vm);
        capacity *= 2;
    }
    extra = (capacity - old_capacity) * sizeof(*slots);
    if (extra > vm->config.max_heap_bytes - vm->heap_bytes) return net_heap_limit(vm);
    slots = calloc(capacity, sizeof(*slots));
    if (!slots) return XXEMUL_STATUS_OUT_OF_MEMORY;
    for (i = 0; i < old_capacity; ++i) {
        net_heap_slot entry = vm->heap_slots[i];
        if (entry.owner) {
            size_t index = net_heap_slot_index((uintptr_t)entry.value, capacity);
            while (slots[index].owner) index = (index + 1) & (capacity - 1);
            slots[index] = entry;
        }
    }
    free(vm->heap_slots);
    vm->heap_slots = slots;
    vm->heap_slot_capacity = capacity;
    vm->heap_slot_used = vm->heap_slot_count;
    vm->heap_bytes += extra;
    return XXEMUL_STATUS_OK;
}

/* Preserve the actual slot address for native callbacks. The index supplies
 * its type and owner without searching all previously addressed objects. */
static xxemul_status net_register_heap_slot(xxemul_dotnet_vm *vm, net_object *owner,
                                             xxemul_dotnet_value *value, const xxemul_dotnet_type *type)
{
    size_t index, capacity = vm->heap_slot_capacity;
    xxemul_status status;
    if (net_find_heap_slot(vm, (uintptr_t)value)) return XXEMUL_STATUS_OK;
    if (!capacity || vm->heap_slot_used >= capacity / 2) {
        status = net_grow_heap_slots(vm);
        if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
        capacity = vm->heap_slot_capacity;
    }
    index = net_heap_slot_index((uintptr_t)value, capacity);
    while (vm->heap_slots[index].owner) index = (index + 1) & (capacity - 1);
    if (!vm->heap_slots[index].type) ++vm->heap_slot_used;
    vm->heap_slots[index] = (net_heap_slot){value, type, owner};
    ++vm->heap_slot_count;
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_address_box(xxemul_dotnet_vm *vm, net_object *object, xxemul_dotnet_value *out)
{
    if (!object->addressed) {
        xxemul_status status;
        object->element_type = net_named_type(vm, object->type_name);
        status = net_register_heap_slot(vm, object, &object->boxed, &object->element_type);
        if (status != XXEMUL_STATUS_OK) return status;
        object->addressed = 1;
    }
    *out = net_address_of(&object->boxed);
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_load_slot(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_type *type, xxemul_dotnet_value value)
{
    if (value.kind == NET_VALUE_STRUCT) {
        xxemul_status status = net_copy_struct(vm, type, value, &value);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_push(vm, frame, value);
}

static xxemul_status net_resolve_closed_field(xxemul_dotnet_vm *vm, const net_frame *frame, uint32_t token,
                                               const xxemul_dotnet_field **definition, net_closed_type **owner,
                                               net_closed_field **result)
{
    const xxemul_dotnet_program *program = vm->program;
    const net_type_context *caller = net_frame_context(frame);
    const xxemul_dotnet_field *field = *definition;
    net_closed_field *entry;
    xxemul_dotnet_type type;
    net_type_context context = {0};
    xxemul_status status;
    if ((token >> 24) == 10) {
        uint32_t rid = token & 0x00ffffff;
        size_t index, i;
        const xxemul_dotnet_field *reference;
        if (!rid || rid > program->memberref_count || !program->fieldref_map) return XXEMUL_STATUS_OK;
        index = program->fieldref_map[rid - 1];
        if (index >= program->field_ref_count) return XXEMUL_STATUS_OK;
        reference = &program->field_refs[index];
        if ((reference->owner_token >> 24) != 27) return XXEMUL_STATUS_OK;
        status = net_close_token(vm, reference->owner_token, caller, &type);
        if (status != XXEMUL_STATUS_OK) return status;
        if ((type.token >> 24) != 2 || !type.argument_count || (type.element_type != 17 && type.element_type != 18))
            return XXEMUL_STATUS_OK;
        *owner = net_closed_type_named(vm, type.name);
        for (i = 0; i < program->field_count; ++i) {
            const xxemul_dotnet_field *candidate = &program->fields[i];
            if (candidate->owner_token == type.token && !strcmp(candidate->name, reference->name) &&
                !strcmp(candidate->type.name, reference->type.name)) {
                field = candidate;
                break;
            }
        }
        if (!field) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved field %s::%s", type.name, reference->name);
    } else if (field) {
        const xxemul_dotnet_class *class_type = net_class_token(program, field->owner_token);
        if (!class_type || !class_type->is_generic) return XXEMUL_STATUS_OK;
        if (!caller || !caller->owner || caller->owner->type.token != field->owner_token)
            return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "missing type arguments for field %s", field->name);
        *owner = caller->owner;
    }
    if (!field || !*owner) return XXEMUL_STATUS_OK;
    *definition = field;
    for (entry = (*owner)->fields; entry; entry = entry->next)
        if (entry->definition == field) {
            *result = entry;
            return XXEMUL_STATUS_OK;
        }
    context.owner = *owner;
    status = net_close_type(vm, &field->type, &context, &type, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    entry = net_generic_alloc(vm, sizeof(*entry));
    if (!entry) return net_allocation_failure(vm, vm->allocation_status);
    entry->definition = field;
    entry->type = type;
    entry->value = net_value(net_storage_kind(vm, &type), 0);
    entry->next = (*owner)->fields;
    (*owner)->fields = entry;
    *result = entry;
    return XXEMUL_STATUS_OK;
}

static unsigned net_char_array_utf8(const xxemul_dotnet_value *, size_t, size_t *, char *);

/* IL has no instruction that loads a literal field: only reflection reads it. */
static xxemul_status net_literal_field(xxemul_dotnet_vm *vm, const xxemul_dotnet_field *field, xxemul_dotnet_value *result)
{
    const uint8_t *data = field->constant_data;
    size_t size = field->constant_size, width, i;
    uint64_t bits = 0;
    if (field->constant == 0x0e) {
        /* UTF-16 text. A character needs at most three bytes for each unit. */
        size_t count = size / 2, bytes = 0, used = 0;
        xxemul_dotnet_value *units;
        uint32_t reference;
        char *text;
        xxemul_status status;
        if (!count) status = xxemul_dotnet_vm_new_string(vm, "", 0, &reference);
        else {
            units = malloc(count * sizeof(*units));
            if (!units) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
            for (i = 0; i < count; ++i) units[i] = net_value(XXEMUL_DOTNET_VALUE_I4, xxemul_dotnet_u16(data + 2 * i));
            for (i = 0; i < count;) bytes += net_char_array_utf8(units, count, &i, NULL);
            status = xxemul_dotnet_vm_alloc_string(vm, bytes, &reference, &text);
            if (status == XXEMUL_STATUS_OK) {
                for (i = 0; i < count;) used += net_char_array_utf8(units, count, &i, text + used);
                xxemul_dotnet_vm_finish_string(vm, reference);
            }
            free(units);
        }
        if (status == XXEMUL_STATUS_OK) *result = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
        return status;
    }
    if (field->constant == 0x12) {
        *result = net_value(XXEMUL_DOTNET_VALUE_OBJECT, 0);
        return XXEMUL_STATUS_OK;
    }
    width = field->constant == 2 || field->constant == 4 || field->constant == 5 ? 1 :
            field->constant == 3 || field->constant == 6 || field->constant == 7 ? 2 :
            field->constant == 8 || field->constant == 9 || field->constant == 12 ? 4 :
            field->constant == 10 || field->constant == 11 || field->constant == 13 ? 8 : 0;
    if (!width || size != width) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid value of the constant %s", field->name);
    for (i = 0; i < width; ++i) bits |= (uint64_t)data[i] << (8 * i);
    if (field->constant == 4) bits = (uint32_t)(int32_t)(int8_t)bits;
    if (field->constant == 6) bits = (uint32_t)(int32_t)(int16_t)bits;
    if (field->constant == 12) {
        uint32_t narrow_bits = (uint32_t)bits;
        float narrow;
        memcpy(&narrow, &narrow_bits, sizeof(narrow));
        bits = net_double_bits(narrow);
    }
    *result = net_value(field->constant >= 12 ? XXEMUL_DOTNET_VALUE_F : width == 8 ? XXEMUL_DOTNET_VALUE_I8 : XXEMUL_DOTNET_VALUE_I4, bits);
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_field(xxemul_dotnet_vm *vm, net_frame *frame, const net_operation *operation)
{
    uint32_t opcode = net_opcode(operation), token = (uint32_t)operation->operand;
    size_t index;
    const xxemul_dotnet_field *field = (token >> 24) == 4 ? operation->binding.field : NULL;
    const xxemul_dotnet_type *type;
    net_closed_type *closed_owner = NULL;
    net_closed_field *closed = NULL;
    xxemul_dotnet_value value = {0, XXEMUL_DOTNET_VALUE_VOID}, receiver;
    net_object *object = NULL;
    const char *owner;
    net_property *property;
    xxemul_status status;
    int store = opcode == 0x7d || opcode == 0x80, is_static = opcode >= 0x7e;
    int address = opcode == 0x7c || opcode == 0x7f;
    if ((token >> 24) == 10 || frame->instance) {
        status = net_resolve_closed_field(vm, frame, token, &field, &closed_owner, &closed);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (!field && !is_static && (token >> 24) == 10) {
        const xxemul_dotnet_field_info *info = xxemul_dotnet_field_info_token(vm->program, token);
        if (info && !store && !address && info->assembly_name && !strcmp(info->assembly_name, "System.Core") &&
            !strncmp(info->type_name, "System.Runtime.CompilerServices.CallSite`1", sizeof("System.Runtime.CompilerServices.CallSite`1") - 1) &&
            !strcmp(info->name, "Target")) {
            xxemul_dotnet_type resolved;
            status = net_close_token(vm, info->owner_token, net_frame_context(frame), &resolved);
            if (status != XXEMUL_STATUS_OK) return status;
            if ((status = net_pop(vm, frame, &receiver)) != XXEMUL_STATUS_OK ||
                (status = net_require_object(vm, receiver, &object)) != XXEMUL_STATUS_OK) return status;
            property = net_get_property(object, SIZE_MAX);
            if (!property || resolved.argument_count != 1 || strcmp(object->type_name, resolved.name) ||
                strcmp(property->type->name, resolved.arguments[0].name))
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid CallSite target");
            return net_push(vm, frame, property->value);
        }
        if (info && xxemul_dotnet_is_core_assembly(info->assembly_name) &&
            !strncmp(info->type_name, "System.ValueTuple`", sizeof("System.ValueTuple`") - 1)) {
            xxemul_dotnet_type resolved;
            size_t item;
            const char *name = info->name;
            status = net_close_token(vm, info->owner_token, net_frame_context(frame), &resolved);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!strncmp(name, "Item", 4) && name[4] >= '1' && name[4] <= '7' && !name[5])
                item = (size_t)(name[4] - '1');
            else if (!strcmp(name, "Rest")) item = 7;
            else return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported ValueTuple field %s", name);
            if (resolved.element_type != 17 || item >= resolved.argument_count)
                return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported ValueTuple field access %s", name);
            if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
            if ((status = net_pop(vm, frame, &receiver)) != XXEMUL_STATUS_OK) return status;
            if (address) {
                const xxemul_dotnet_type *actual;
                xxemul_dotnet_value *slot = net_managed_slot(vm, receiver, &actual);
                if (!slot || strcmp(actual->name, resolved.name))
                    return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "ValueTuple field address requires a matching receiver address");
                status = net_materialize_struct(vm, actual, slot, &object);
                if (status != XXEMUL_STATUS_OK) return status;
                property = net_get_property(object, SIZE_MAX - item);
                if (!property) property = net_new_property(vm, object, SIZE_MAX - item, resolved.arguments + item);
                if (!property) return net_allocation_failure(vm, vm->allocation_status);
                status = net_register_heap_slot(vm, object, &property->value, resolved.arguments + item);
                return status == XXEMUL_STATUS_OK ? net_push(vm, frame, net_address_of(&property->value)) : status;
            }
            if (store && receiver.kind != XXEMUL_DOTNET_VALUE_BYREF && receiver.kind != XXEMUL_DOTNET_VALUE_OBJECT)
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "ValueTuple field write requires an address");
            status = xxemul_dotnet_vm_struct_field(vm, &resolved, &receiver, resolved.arguments + item, item, store, &value);
            return status != XXEMUL_STATUS_OK || store ? status : net_load_slot(vm, frame, resolved.arguments + item, value);
        }
    }
    if (!closed && (token >> 24) == 10 && is_static) {
        const xxemul_dotnet_field_info *info = operation->binding.field_ref;
        xxemul_dotnet_type external_type;
        int handled = 0;
        if (address || !info || !vm->config.field_callback) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "external field requires callback: 0x%08x", token);
        if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
        value.kind = net_public_kind(value.kind);
        status = vm->config.field_callback(vm->config.field_context, vm, info, store, &value, &handled);
        if (!handled) {
            vm->exception_reference = 0;
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "external field is not implemented: %s::%s", info->type_name, info->name);
        }
        if (vm->exception_reference && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (status != XXEMUL_STATUS_OK) return net_fail(vm, status, "external field callback failed: %s::%s", info->type_name, info->name);
        if (store) return XXEMUL_STATUS_OK;
        external_type = net_named_type(vm, info->signature);
        if ((status = net_coerce(vm, &external_type, value, &receiver)) != XXEMUL_STATUS_OK) return status;
        return net_push(vm, frame, receiver);
    }
    if (!field) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "field token 0x%08x is not a local FieldDef", token);
    index = (field->token & 0x00ffffffu) - 1;
    type = closed ? &closed->type : &field->type;
    if (!!(field->flags & 0x10) != is_static) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "field static/instance opcode mismatch");
    if (!type->supported) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported field type %s", type->name);
    if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
    if (is_static && field->constant && !store && !address) {
        if ((status = net_literal_field(vm, field, &receiver)) != XXEMUL_STATUS_OK) return status;
        return net_push(vm, frame, receiver);
    }
    if (is_static) {
        xxemul_dotnet_value *slot = closed ? &closed->value : &vm->static_fields[index];
        if ((status = net_initialize_type(vm, field->owner_token, 1, closed_owner)) != XXEMUL_STATUS_OK) return status;
        if (store) {
            if ((status = net_store_typed(vm, type, 0, value, slot)) == XXEMUL_STATUS_OK) {
                if (closed) closed->written = 1;
                else vm->static_written[index] = 1;
            }
            return status;
        }
        if ((field->flags & (0x8000 | 0x100)) && !(closed ? closed->written : vm->static_written[index]))
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "constant/RVA field initialization unsupported: %s", field->name);
        if (address) return net_push(vm, frame, net_address_of(slot));
        return net_load_slot(vm, frame, type, *slot);
    }
    if ((status = net_pop(vm, frame, &receiver)) != XXEMUL_STATUS_OK) return status;
    owner = closed ? closed_owner->type.name :
            field->info.type_name ? field->info.type_name : xxemul_dotnet_type_name(vm->program, field->owner_token);
    if (receiver.kind == XXEMUL_DOTNET_VALUE_BYREF || receiver.kind == NET_VALUE_STRUCT) {
        xxemul_dotnet_type declared = net_named_type(vm, owner);
        xxemul_dotnet_value *slot = &receiver;
        const xxemul_dotnet_type *actual = &declared;
        if (receiver.kind == XXEMUL_DOTNET_VALUE_BYREF) slot = net_managed_slot(vm, receiver, &actual);
        if (!slot || net_type_kind(actual) != NET_VALUE_STRUCT || strcmp(actual->name, owner))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid value type receiver for field %s", field->name);
        if (store || address) {
            if (slot == &receiver) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "value type field write requires an address");
            if ((status = net_materialize_struct(vm, actual, slot, &object)) != XXEMUL_STATUS_OK) return status;
        } else {
            if (slot->kind != NET_VALUE_STRUCT) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "uninitialized value type receiver");
            object = net_struct_at(vm, *slot, actual);
        }
    } else {
        if ((status = net_require_object(vm, receiver, &object)) != XXEMUL_STATUS_OK) return status;
        if ((status = net_require_assignable(vm, object, owner, closed ? 0 : (uint16_t)(operation->operand >> 32))) != XXEMUL_STATUS_OK) return status;
        if (object->kind == 3 && object->boxed.kind == NET_VALUE_STRUCT) {
            xxemul_dotnet_type declared = net_named_type(vm, owner);
            if (store || address) {
                if ((status = net_materialize_struct(vm, &declared, &object->boxed, &object)) != XXEMUL_STATUS_OK) return status;
            } else object = net_struct_at(vm, object->boxed, &declared);
        }
    }
    property = net_get_property(object, index);
    if (!property && (store || address)) {
        property = net_new_property(vm, object, index, type);
        if (!property) return net_allocation_failure(vm, vm->allocation_status);
    }
    if (store) return net_store_typed(vm, type, closed ? 0 : (uint16_t)(operation->operand >> 48), value, &property->value);
    if (address) {
        status = net_register_heap_slot(vm, object, &property->value, type);
        if (status != XXEMUL_STATUS_OK) return status;
        return net_push(vm, frame, net_address_of(&property->value));
    }
    if (!property && (field->flags & (0x8000 | 0x100)))
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "constant/RVA field initialization unsupported: %s", field->name);
    return net_load_slot(vm, frame, type, property ? property->value : net_value(net_storage_kind(vm, type), 0));
}

/* Reuse ldfld/ldsfld for reflection so class initialization, unboxing and
 * the copy semantics of value type fields are identical to ordinary IL. */
xxemul_status xxemul_dotnet_vm_read_field(xxemul_dotnet_vm *vm, size_t index, xxemul_dotnet_value receiver,
                                         xxemul_dotnet_value *result)
{
    net_operation operation = {0};
    net_frame frame = {0};
    if (index >= vm->program->field_count) return XXEMUL_STATUS_INVALID_ARGUMENT;
    operation.binding.field = vm->program->fields + index;
    operation.operand = operation.binding.field->token;
    operation.opcode = (operation.binding.field->flags & 0x10) ? 0x7e : 0x7b;
    frame.stack = result;
    frame.capacity = 1;
    frame.count = operation.opcode == 0x7b;
    *result = receiver;
    return net_field(vm, &frame, &operation);
}

static xxemul_status net_generic_virtual_target(xxemul_dotnet_vm *, const net_object *, size_t, size_t *, net_closed_method **);
static xxemul_status net_execute_member(xxemul_dotnet_vm *, size_t, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *,
                                        net_closed_method *);

xxemul_dotnet_type xxemul_dotnet_vm_named_type(const xxemul_dotnet_vm *vm, const char *name)
{
    return net_named_type(vm, name);
}

/* Closed types and methods keep the names of their arguments. */
const char *xxemul_dotnet_vm_keep_name(xxemul_dotnet_vm *vm, const char *name)
{
    net_kept_name **bucket = &vm->kept_names[net_name_hash(name) & 63u], *entry;
    size_t bytes = strlen(name) + 1;
    for (entry = *bucket; entry; entry = entry->next)
        if (!strcmp((const char *)(entry + 1), name)) return (const char *)(entry + 1);
    entry = net_generic_alloc(vm, sizeof(*entry) + bytes);
    if (!entry) return NULL;
    entry->next = *bucket;
    *bucket = entry;
    return memcpy(entry + 1, name, bytes);
}

xxemul_status xxemul_dotnet_vm_box_address(xxemul_dotnet_vm *vm, uint32_t reference, xxemul_dotnet_value *address)
{
    net_object *object = net_object_at(vm, reference);
    return object && object->kind == 3 ? net_address_box(vm, object, address) : XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_dotnet_vm_allocate(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint32_t *reference)
{
    int value_type = net_type_kind(type) == NET_VALUE_STRUCT;
    xxemul_status status = net_add_object(vm, type->name, value_type ? 3u : 0u, reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    if (value_type) net_object_at(vm, *reference)->boxed = net_value(NET_VALUE_STRUCT, 0);
    return status;
}

int xxemul_dotnet_vm_array_bounds(const xxemul_dotnet_vm *vm, uint32_t reference, size_t dimension, uint32_t *length, int32_t *lower)
{
    const net_object *object = net_object_at(vm, reference);
    if (!object || !net_is_array(object) || dimension >= (object->array_rank ? object->array_rank : 1u)) return 0;
    *length = object->array_rank ? object->dimensions[dimension].length : (uint32_t)object->length;
    *lower = object->array_rank ? object->dimensions[dimension].lower : 0;
    return 1;
}

xxemul_status xxemul_dotnet_vm_interface(xxemul_dotnet_vm *vm, const char *owner, size_t number, const char **name)
{
    net_type_context context = {net_closed_type_named(vm, owner), NULL, 0};
    const xxemul_dotnet_class *type = context.owner ? net_class_token(vm->program, context.owner->type.token) : net_class_named(vm, owner);
    xxemul_dotnet_type closed;
    xxemul_status status;
    uint32_t row = type ? type->first_interface : 0;
    *name = NULL;
    while (row && number--) row = vm->program->interfaces[row - 1].next;
    if (!row) return XXEMUL_STATUS_OK;
    status = net_close_token(vm, vm->program->interfaces[row - 1].interface_token, &context, &closed);
    if (status == XXEMUL_STATUS_OK) *name = closed.name;
    return status;
}

xxemul_status xxemul_dotnet_vm_generic_method(xxemul_dotnet_vm *vm, const char *owner, size_t index, const xxemul_dotnet_type *types,
                                              size_t type_count, const xxemul_dotnet_method **method)
{
    net_type_context context = {net_closed_type_named(vm, owner), (xxemul_dotnet_type *)types, type_count};
    net_closed_method *closed;
    xxemul_dotnet_result *result = vm->result, ignored = {0};
    xxemul_status status;
    *method = NULL;
    vm->result = &ignored;
    status = net_close_method(vm, index, &context, &closed);
    vm->result = result;
    if (status == XXEMUL_STATUS_OK) *method = &closed->method;
    /* The message about a broken constraint is not an error of the program. */
    if (status == XXEMUL_STATUS_INVALID_IMAGE || status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return XXEMUL_STATUS_OK;
    return status == XXEMUL_STATUS_OK ? status : net_fail(vm, status, "%s", ignored.diagnostic);
}

int xxemul_dotnet_vm_broken_constraint(xxemul_dotnet_vm *vm, const char *owner, size_t index, const xxemul_dotnet_type *types, size_t count,
                                       size_t *number, const char **bound)
{
    const xxemul_dotnet_program *program = vm->program;
    const net_type_context context = {net_closed_type_named(vm, owner), types, count};
    uint32_t row, i;
    *bound = NULL;
    for (row = program->methods[index].first_generic_param; row; row = program->generic_params[row - 1].next) {
        const xxemul_dotnet_generic_param *param = &program->generic_params[row - 1];
        const xxemul_dotnet_type *argument;
        int reference;
        if (param->number >= count) return 0;
        argument = &types[*number = param->number];
        reference = net_type_kind(argument) == XXEMUL_DOTNET_VALUE_OBJECT;
        if ((param->flags & 4) && !reference) return 'c';
        if ((param->flags & 8) && (reference || net_nullable(argument))) return 's';
        for (i = param->first_constraint; i; i = program->generic_constraints[i - 1].next) {
            xxemul_dotnet_type constraint;
            int cacheable = 1;
            if (net_close_token(vm, program->generic_constraints[i - 1].type_token, &context, &constraint) != XXEMUL_STATUS_OK) return 0;
            if (net_assignable(vm, argument->name, constraint.name, &cacheable) == 1) continue;
            *bound = constraint.name;
            return reference ? 'r' : 'b';
        }
        if ((param->flags & 16) && reference && strcmp(argument->name, "System.Object") &&
            net_public_default_constructor(vm, argument) == SIZE_MAX) return 'n';
    }
    return 0;
}

xxemul_status xxemul_dotnet_vm_invoke_generic(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method,
                                             const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result)
{
    net_closed_method *closed;
    size_t i;
    for (i = 0; i < sizeof(vm->closed_methods) / sizeof(*vm->closed_methods); ++i)
        for (closed = vm->closed_methods[i]; closed; closed = closed->next) {
            if (&closed->method != method) continue;
            /* The override of a generic method would need the same arguments. */
            if (method->signature.has_this && (method->info.flags & 0x40)) {
                const net_object *object = count && arguments[0].kind == XXEMUL_DOTNET_VALUE_OBJECT ? net_object_at(vm, arguments[0].bits) : NULL;
                size_t index = closed->index;
                if (object) {
                    xxemul_status status = net_generic_virtual_target(vm, object, index, &index, &closed);
                    if (status != XXEMUL_STATUS_OK) return status;
                }
                return net_execute_member(vm, index, arguments, count, result, closed);
            }
            return net_execute_member(vm, closed->index, arguments, count, result, closed);
        }
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_dotnet_vm_default_argument(xxemul_dotnet_vm *vm, const xxemul_dotnet_parameter *parameter,
                                               const xxemul_dotnet_type *type, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_field literal = {.name = parameter->name, .constant = parameter->constant, .constant_data = parameter->constant_data,
                                         .constant_size = parameter->constant_size};
    *result = xxemul_dotnet_vm_default_value(vm, type);
    /* A structure can have the default value null only. Decimal and DateTime use an attribute. */
    if (parameter->constant == 0x12) return XXEMUL_STATUS_OK;
    if (!parameter->constant || net_type_kind(type) == NET_VALUE_STRUCT)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the default value of the parameter %s is unsupported", parameter->name);
    return net_literal_field(vm, &literal, result);
}

xxemul_status xxemul_dotnet_vm_read_field_of(xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                             xxemul_dotnet_value receiver, xxemul_dotnet_value *result)
{
    net_operation operation = {0};
    net_frame frame = {0};
    net_closed_method instance = {0};
    instance.context.owner = net_closed_type_named(vm, owner);
    if (!instance.context.owner) return xxemul_dotnet_vm_read_field(vm, index, receiver, result);
    if (index >= vm->program->field_count) return XXEMUL_STATUS_INVALID_ARGUMENT;
    operation.binding.field = vm->program->fields + index;
    operation.operand = operation.binding.field->token;
    operation.opcode = (operation.binding.field->flags & 0x10) ? 0x7e : 0x7b;
    frame.instance = &instance;
    frame.stack = result;
    frame.capacity = 1;
    frame.count = operation.opcode == 0x7b;
    *result = receiver;
    return net_field(vm, &frame, &operation);
}

xxemul_status xxemul_dotnet_vm_base_type(xxemul_dotnet_vm *vm, const char *name, const char **base)
{
    net_type_context context = {net_closed_type_named(vm, name), NULL, 0};
    const xxemul_dotnet_class *type = context.owner ? net_class_token(vm->program, context.owner->type.token) :
                                                      net_class_named(vm, name);
    xxemul_dotnet_type closed;
    xxemul_status status;
    *base = NULL;
    if (!type || !type->extends_token) return XXEMUL_STATUS_OK;
    if ((type->extends_token >> 24) != 27) {
        *base = xxemul_dotnet_type_name(vm->program, type->extends_token);
        return XXEMUL_STATUS_OK;
    }
    status = net_close_token(vm, type->extends_token, &context, &closed);
    if (status == XXEMUL_STATUS_OK) *base = closed.name;
    return status;
}

/* The signature of a method of a closed generic type has the arguments in
 * place. A generic method keeps its definition. */
xxemul_status xxemul_dotnet_vm_member_method(xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                             const xxemul_dotnet_method **method)
{
    net_type_context context = {net_closed_type_named(vm, owner), NULL, 0};
    net_closed_method *closed;
    xxemul_status status;
    *method = vm->program->methods + index;
    if (!context.owner || (*method)->signature.generic) return XXEMUL_STATUS_OK;
    status = net_close_method(vm, index, &context, &closed);
    if (status == XXEMUL_STATUS_OK) *method = &closed->method;
    return status;
}

xxemul_status xxemul_dotnet_vm_member_type(xxemul_dotnet_vm *vm, const char *owner, const xxemul_dotnet_type *type,
                                           xxemul_dotnet_type *result)
{
    net_type_context context = {net_closed_type_named(vm, owner), NULL, 0};
    return net_close_type(vm, type, &context, result, 0);
}

xxemul_status xxemul_dotnet_vm_write_field(xxemul_dotnet_vm *vm, const char *owner, size_t index, xxemul_dotnet_value receiver,
                                          xxemul_dotnet_value value)
{
    net_operation operation = {0};
    net_frame frame = {0};
    net_closed_method instance = {0};
    xxemul_dotnet_value stack[] = {receiver, value};
    if (index >= vm->program->field_count) return XXEMUL_STATUS_INVALID_ARGUMENT;
    operation.binding.field = vm->program->fields + index;
    operation.operand = operation.binding.field->token;
    operation.opcode = operation.binding.field->flags & 0x10 ? 0x80 : 0x7d; /* stsfld or stfld */
    instance.context.owner = net_closed_type_named(vm, owner);
    if (instance.context.owner) frame.instance = &instance;
    if (operation.opcode == 0x80) stack[0] = value;
    frame.stack = stack;
    frame.capacity = 2;
    frame.count = operation.opcode == 0x80 ? 1 : 2;
    return net_field(vm, &frame, &operation);
}

static xxemul_status net_store_array_element(xxemul_dotnet_vm *vm, net_object *array, size_t index, xxemul_dotnet_value value)
{
    uint16_t element_id = (uint16_t)array->element_type.token;
    if (value.kind == XXEMUL_DOTNET_VALUE_OBJECT && value.bits && net_type_kind(&array->element_type) == XXEMUL_DOTNET_VALUE_OBJECT) {
        const net_object *object = net_object_at(vm, value.bits);
        if (object) {
            int relation = net_object_assignable(vm, object, array->element_type.name, element_id);
            if (relation < 0)
                return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown external type relationship: %s -> %s",
                                object->type_name, array->element_type.name);
            if (!relation) return net_managed_fail(vm, "System.ArrayTypeMismatchException");
            array->elements[index] = value;
            return XXEMUL_STATUS_OK;
        }
    }
    return net_store_typed(vm, &array->element_type, element_id, value, &array->elements[index]);
}

static xxemul_status net_address_array_element(xxemul_dotnet_vm *vm, net_frame *frame, net_object *array, size_t index)
{
    xxemul_dotnet_value *slot = &array->elements[index];
    xxemul_status status = net_register_heap_slot(vm, array, slot, &array->element_type);
    return status == XXEMUL_STATUS_OK ? net_push(vm, frame, net_address_of(slot)) : status;
}

xxemul_status xxemul_dotnet_vm_element_address(xxemul_dotnet_vm *vm, uint32_t array, size_t index, xxemul_dotnet_value *address)
{
    net_object *object = net_object_at(vm, array);
    net_frame frame = {0};
    if (!object || object->kind != 2 || index >= object->length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    frame.stack = address;
    frame.capacity = 1;
    return net_address_array_element(vm, &frame, object, index);
}

static int net_reference_upcast(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *actual, const xxemul_dotnet_type *requested)
{
    int cacheable = 1;
    return net_type_kind(actual) == XXEMUL_DOTNET_VALUE_OBJECT && net_type_kind(requested) == XXEMUL_DOTNET_VALUE_OBJECT &&
           net_assignable(vm, actual->name, requested->name, &cacheable) == 1;
}

static xxemul_status net_array(xxemul_dotnet_vm *vm, net_frame *frame, const net_operation *operation)
{
    uint32_t opcode = net_opcode(operation);
    xxemul_dotnet_value value = {0, XXEMUL_DOTNET_VALUE_VOID}, index, receiver, normalized;
    net_object *array;
    xxemul_status status;
    int store = (opcode >= 0x9b && opcode <= 0xa2) || opcode == 0xa4;
    int readonly = 0;
    unsigned element = 0;
    xxemul_dotnet_type requested;
    if (opcode == 0x8f) {
        readonly = frame->readonly_array;
        frame->readonly_array = 0;
    }
    if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
    if ((status = net_pop(vm, frame, &index)) != XXEMUL_STATUS_OK || (status = net_pop(vm, frame, &receiver)) != XXEMUL_STATUS_OK ||
        (status = net_require_object(vm, receiver, &array)) != XXEMUL_STATUS_OK)
        return status;
    if (!net_integer(index) || index.kind == XXEMUL_DOTNET_VALUE_I8) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array index must be int32 or native int");
    if (array->kind != 2) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array opcode requires a vector");
    if (index.bits >= array->length) return net_managed_fail(vm, "System.IndexOutOfRangeException");
    if (opcode == 0x8f || opcode == 0xa3 || opcode == 0xa4) {
        const char *name = operation->binding.type_name;
        if (!name) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid array element type token");
        requested = net_named_type(vm, name);
        if (opcode == 0x8f) {
            if (strcmp(name, array->element_type.name) && !net_array_storage_equivalent(vm, &array->element_type, &requested) &&
                !(readonly && net_reference_upcast(vm, &array->element_type, &requested)))
                return net_managed_fail(vm, "System.ArrayTypeMismatchException");
            return net_address_array_element(vm, frame, array, (size_t)index.bits);
        }
        if (strcmp(name, array->element_type.name) && !net_array_storage_equivalent(vm, &array->element_type, &requested))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array element token/type mismatch");
    } else {
        static const uint8_t load_types[] = {4, 5, 6, 7, 8, 9, 10, 24, 12, 13, 28};
        static const uint8_t store_types[] = {24, 4, 6, 8, 10, 12, 13, 28};
        element = store ? store_types[opcode - 0x9b] : load_types[opcode - 0x90];
        requested = array->element_type;
        requested.element_type = (uint8_t)element;
        if (element == 28) {
            if (net_type_kind(&array->element_type) != XXEMUL_DOTNET_VALUE_OBJECT) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "reference array required");
        } else {
            unsigned actual = array->element_type.element_type;
            unsigned actual_width = actual == 2 || actual == 4 || actual == 5      ? 1
                                    : actual == 3 || actual == 6 || actual == 7    ? 2
                                    : actual == 8 || actual == 9 || actual == 12   ? 4
                                    : actual == 10 || actual == 11 || actual == 13 ? 8
                                                                                   : vm->pointer_size;
            unsigned expected_width = element == 4 || element == 5                    ? 1
                                      : element == 6 || element == 7                  ? 2
                                      : element == 8 || element == 9 || element == 12 ? 4
                                      : element == 10 || element == 13                ? 8
                                                                                      : vm->pointer_size;
            int native_alias = ((actual == 24 || actual == 25) && (element == 8 || element == 9 || element == 10)) ||
                               (element == 24 && actual >= 8 && actual <= 11);
            if (actual_width != expected_width || (!native_alias && net_type_kind(&requested) != net_type_kind(&array->element_type)))
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array opcode/type mismatch");
        }
    }
    if (store) {
        if (value.kind == net_storage_kind(vm, &requested) &&
            (requested.element_type >= 24 || array->element_type.element_type >= 24) && net_integer(value))
            value.kind = net_storage_kind(vm, &array->element_type);
        return net_store_array_element(vm, array, (size_t)index.bits, value);
    }
    value = array->elements[(size_t)index.bits];
    if (net_integer(value) && (requested.element_type == 24 || requested.element_type == 25 ||
                               array->element_type.element_type == 24 || array->element_type.element_type == 25))
        value.kind = net_storage_kind(vm, &requested);
    if ((status = net_coerce(vm, &requested, value, &normalized)) != XXEMUL_STATUS_OK) return status;
    return net_push(vm, frame, normalized);
}
static size_t net_virtual_target(xxemul_dotnet_vm *vm, size_t target, const net_object *object)
{
    const xxemul_dotnet_method *requested = &vm->program->methods[target];
    const char *name = object->type_name;
    size_t depth, i, selected = target;
    /* External metadata does not expose its virtual slots; its callback owns
       the external dispatch. Local methods have enough flags for slot checks. */
    if (!(requested->info.flags & 0x40) || (requested->info.flags & 0x20)) return target;
    for (depth = 0; depth <= vm->program->type_count; ++depth) {
        const xxemul_dotnet_class *type = net_class_named(vm, name);
        for (i = 0; i < vm->program->method_def_count; ++i) {
            const xxemul_dotnet_method *candidate = &vm->program->methods[i];
            if (candidate->signature.has_this && (candidate->info.flags & 0x40) && !strcmp(candidate->info.type_name, name) &&
                !strcmp(candidate->info.name, requested->info.name) && !strcmp(candidate->info.signature, requested->info.signature)) {
                if (candidate->owner_token != requested->owner_token && (candidate->info.flags & 0x100))
                    selected = target; /* Overrides below this newslot belong to another slot. */
                else if (selected == target) selected = i;
                break;
            }
        }
        if (type && type->token == requested->owner_token) return selected;
        name = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
        if (!name) break;
    }
    return target; /* Missing external ancestry cannot prove local slot dispatch. */
}

static const xxemul_dotnet_class *net_base_class(const xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type)
{
    const char *name = type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
    return name ? net_class_named(vm, name) : NULL;
}

static int net_same_method(const xxemul_dotnet_method *a, const xxemul_dotnet_method *b)
{
    return !strcmp(a->info.name, b->info.name) && !strcmp(a->info.signature, b->info.signature);
}

static size_t net_interface_target(xxemul_dotnet_vm *vm, const net_object *object, size_t requested,
                                   const xxemul_dotnet_class *receiver, int *is_interface, int *cacheable)
{
    const xxemul_dotnet_program *program = vm->program;
    const xxemul_dotnet_method *slot = &program->methods[requested];
    const xxemul_dotnet_class *owner = net_method_owner(vm, requested), *type;
    size_t depth;
    *is_interface = owner && (owner->flags & 0x20);
    if (!strcmp(slot->info.type_name, "System.Object")) return requested;
    for (type = receiver, depth = 0; type && depth <= program->type_def_count; type = net_base_class(vm, type), ++depth) {
        uint32_t row;
        for (row = type->first_method_impl; row; row = program->method_impls[row - 1].next) {
            const xxemul_dotnet_method_impl *impl = &program->method_impls[row - 1];
            size_t declaration = xxemul_dotnet_resolve_token(program, impl->declaration_token);
            if (declaration == requested ||
                (declaration != SIZE_MAX && !strcmp(program->methods[declaration].info.type_name, slot->info.type_name) &&
                 net_same_method(slot, &program->methods[declaration]))) {
                size_t body = xxemul_dotnet_resolve_token(program, impl->body_token);
                *is_interface = 1; /* A matching override must have a body. */
                if (body == SIZE_MAX || !program->methods[body].signature.has_this ||
                    strcmp(program->methods[body].info.signature, slot->info.signature)) return SIZE_MAX;
                return net_virtual_target(vm, body, object);
            }
        }
        if (type->first_interface && (!owner || (owner->token >> 24) != 2 || *is_interface) &&
            net_interface_assignable(vm, type, slot->info.type_name, cacheable) > 0) {
            const xxemul_dotnet_class *base;
            size_t levels;
            *is_interface = 1;
            for (base = type, levels = depth; base && levels <= program->type_def_count; base = net_base_class(vm, base), ++levels) {
                size_t i;
                for (i = 0; i < program->method_def_count; ++i) {
                    const xxemul_dotnet_method *candidate = &program->methods[i];
                    if (candidate->owner_token == base->token && candidate->signature.has_this &&
                        (candidate->info.flags & 7) == 6 && net_same_method(candidate, slot))
                        return net_virtual_target(vm, i, object);
                }
            }
        }
    }
    return *is_interface ? SIZE_MAX : requested;
}

static inline net_virtual_binding *net_virtual_binding_at(xxemul_dotnet_vm *vm, size_t requested, uint16_t type_id)
{
    return &vm->virtual_calls[((requested * 31u) ^ type_id) & 255u];
}

static inline size_t net_cached_virtual_target(const net_virtual_binding *binding, uint16_t type_id, size_t requested)
{
    return type_id && binding->type_id == type_id && binding->requested == requested ? binding->target : SIZE_MAX;
}

static const char *const net_object_slot_names[] = {NULL, "ToString", "Equals", "GetHashCode", "get_Message"};
static const char *const net_object_slot_signatures[] = {NULL, "()System.String", "(System.Object)System.Boolean", "()System.Int32", "()System.String"};
enum { NET_SLOT_REQUIRED = 1, NET_SLOT_OPTIONAL = 2 };
static xxemul_status net_bind_virtual_slot(xxemul_dotnet_vm *vm, const net_object *object,
    const xxemul_dotnet_method *slot, const net_type_context *slot_context, int interface,
    size_t *target, net_closed_method **instance);

static unsigned net_object_slot(const xxemul_dotnet_method *method)
{
    unsigned slot;
    if (method->info.is_defined || !method->signature.has_this ||
        (strcmp(method->info.type_name, "System.Object") && strcmp(method->info.type_name, "System.ValueType")) ||
        !xxemul_dotnet_is_core_assembly(method->info.assembly_name)) return 0;
    for (slot = 1; slot <= XXEMUL_DOTNET_OBJECT_HASHCODE; ++slot)
        if (!strcmp(method->info.name, net_object_slot_names[slot]) && !strcmp(method->info.signature, net_object_slot_signatures[slot])) return slot;
    return 0;
}

static size_t net_object_override_target(xxemul_dotnet_vm *vm, const net_object *object, unsigned slot)
{
    const xxemul_dotnet_program *program = vm->program;
    size_t requested = program->method_count + slot, selected;
    net_virtual_binding *binding = net_virtual_binding_at(vm, requested, object->type_id);
    const xxemul_dotnet_class *type;
    size_t depth = 0;
    if (object->kind && (object->kind != 3 || object->boxed.kind != NET_VALUE_STRUCT)) return requested;
    selected = net_cached_virtual_target(binding, object->type_id, requested);
    if (selected != SIZE_MAX) return selected;
    selected = requested;
    type = net_class_named(vm, object->type_name);
    while (type && (type->token >> 24) == 2 && depth++ < program->type_def_count) {
        uint32_t row;
        size_t i;
        for (row = type->first_method_impl; row; row = program->method_impls[row - 1].next) {
            const xxemul_dotnet_method_impl *impl = &program->method_impls[row - 1];
            size_t declaration = xxemul_dotnet_resolve_token(program, impl->declaration_token);
            if (declaration < program->method_count && net_object_slot(&program->methods[declaration]) == slot) {
                size_t body = xxemul_dotnet_resolve_token(program, impl->body_token);
                if (body < program->method_def_count && program->methods[body].signature.has_this &&
                    !strcmp(program->methods[body].info.signature, net_object_slot_signatures[slot]))
                    selected = net_virtual_target(vm, body, object);
                goto bound;
            }
        }
        for (i = 0; i < program->method_def_count; ++i) {
            const xxemul_dotnet_method *method = &program->methods[i];
            if (method->owner_token == type->token && method->signature.has_this && (method->info.flags & 0x40) &&
                !strcmp(method->info.name, net_object_slot_names[slot]) && !strcmp(method->info.signature, net_object_slot_signatures[slot])) {
                if (method->info.flags & 0x100) selected = requested;
                else if (selected == requested) selected = i;
                break;
            }
        }
        if ((type->extends_token >> 24) != 2) break;
        type = &program->types[(type->extends_token & 0xffffff) - 1];
    }
bound:
    if (object->type_id) *binding = (net_virtual_binding){requested, selected, object->type_id, 0};
    return selected;
}

xxemul_status xxemul_dotnet_vm_object_override(xxemul_dotnet_vm *vm, unsigned slot, const xxemul_dotnet_value *arguments,
                                               size_t count, xxemul_dotnet_value *result, int *handled)
{
    xxemul_dotnet_value unboxed[2];
    xxemul_dotnet_result invoked;
    net_object *object = net_object_at(vm, arguments[0].bits);
    size_t target;
    xxemul_status status;
    net_closed_method *instance = NULL;
    *handled = 0;
    if (!object) return XXEMUL_STATUS_OK;
    if (object->generic_dispatch && (!object->kind || (object->kind == 3 && object->boxed.kind == NET_VALUE_STRUCT))) {
        xxemul_dotnet_method request = {0};
        request.info.type_name = slot == XXEMUL_DOTNET_OBJECT_MESSAGE ? "System.Exception" : "System.Object";
        request.info.name = net_object_slot_names[slot];
        request.info.signature = net_object_slot_signatures[slot];
        request.info.flags = 0x40;
        request.signature.parameter_count = (uint16_t)(count - 1);
        target = SIZE_MAX;
        status = net_bind_virtual_slot(vm, object, &request, NULL, 0, &target, &instance);
        if (status != XXEMUL_STATUS_OK) return status;
    } else target = net_object_override_target(vm, object, slot);
    if (target >= vm->program->method_count) return XXEMUL_STATUS_OK;
    *handled = 1;
    if (object->kind == 3) {
        memcpy(unboxed, arguments, count * sizeof(*unboxed));
        status = net_address_box(vm, object, &unboxed[0]);
        if (status != XXEMUL_STATUS_OK) return status;
        arguments = unboxed;
    }
    if (instance) return net_execute_context(vm, target, arguments, count, result, 0, instance);
    status = xxemul_dotnet_vm_invoke_nested(vm, target, arguments, count, &invoked);
    if (status == XXEMUL_STATUS_OK) *result = invoked.value;
    return status;
}

/* unbox takes an enum for its underlying type, the underlying type for the
 * enum, and an enum for another one of the same underlying type. */
static int net_unbox_equivalent(xxemul_dotnet_vm *vm, const char *boxed, const char *requested)
{
    const char *names[2] = {boxed, requested};
    uint8_t kinds[2];
    int i;
    for (i = 0; i < 2; ++i) {
        const xxemul_dotnet_class *type = net_class_named(vm, names[i]);
        kinds[i] = type && type->enum_kind ? type->enum_kind : xxemul_dotnet_primitive_type(names[i]);
        if (kinds[i] < 2 || kinds[i] > 11) return 0; /* bool, char and the integers */
    }
    return kinds[0] == kinds[1];
}

/* A virtual method of a class outside the program, such as
 * Exception.get_Message: a class of the program can only override it. */
static size_t net_external_override(xxemul_dotnet_vm *vm, const net_object *object, size_t requested)
{
    const xxemul_dotnet_program *program = vm->program;
    const xxemul_dotnet_method *slot = &program->methods[requested];
    const xxemul_dotnet_class *type = net_class_named(vm, object->type_name);
    size_t depth = 0, selected = requested, i;
    if (!slot->signature.has_this || object->kind) return requested;
    while (type && (type->token >> 24) == 2 && depth++ < program->type_def_count) {
        for (i = 0; i < program->method_def_count; ++i) {
            const xxemul_dotnet_method *method = &program->methods[i];
            if (method->owner_token == type->token && method->signature.has_this && (method->info.flags & 0x40) &&
                net_same_method(method, slot)) {
                if (method->info.flags & 0x100) selected = requested; /* a new slot hides the ones above */
                else if (selected == requested) selected = i;
                break;
            }
        }
        if ((type->extends_token >> 24) != 2) break;
        type = &program->types[(type->extends_token & 0xffffff) - 1];
    }
    return selected;
}

static xxemul_status net_virtual_call_target(xxemul_dotnet_vm *vm, const net_object *object, size_t requested, size_t *target)
{
    const xxemul_dotnet_method *slot = &vm->program->methods[requested];
    uint32_t flags = slot->info.flags;
    const xxemul_dotnet_class *receiver_type;
    int interface_slot = 0, cacheable = 1;
    net_virtual_binding *binding = net_virtual_binding_at(vm, requested, object->type_id);
    if (!slot->info.is_defined) {
        unsigned object_slot = net_object_slot(slot);
        if (object_slot) {
            size_t implementation = net_object_override_target(vm, object, object_slot);
            *target = implementation < vm->program->method_count ? implementation : requested;
            return XXEMUL_STATUS_OK;
        }
    }
    if ((slot->info.is_defined && !(flags & 0x40)) || (flags & 0x20) ||
        (!slot->info.is_defined && ((object->kind && (object->kind != 3 || object->boxed.kind != NET_VALUE_STRUCT)) || (!vm->program->interfaces && !vm->program->method_impls)))) {
        *target = requested;
        if (!slot->info.is_defined && !object->kind && !(flags & 0x20)) {
            *target = net_cached_virtual_target(binding, object->type_id, requested);
            if (*target != SIZE_MAX) return XXEMUL_STATUS_OK;
            *target = net_external_override(vm, object, requested);
            if (object->type_id) *binding = (net_virtual_binding){requested, *target, object->type_id, 0};
        }
        return XXEMUL_STATUS_OK;
    }
    /* Key by receiver as well as requested slot so several implementations
     * at the same call site can stay cached. */
    *target = net_cached_virtual_target(binding, object->type_id, requested);
    if (*target != SIZE_MAX) return XXEMUL_STATUS_OK;
    receiver_type = net_class_named(vm, object->type_name);
    *target = net_interface_target(vm, object, requested, receiver_type, &interface_slot, &cacheable);
    if (*target == SIZE_MAX)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved implementation of %s on %s", slot->info.selector, object->type_name);
    if (!interface_slot) *target = net_virtual_target(vm, requested, object);
    if (!interface_slot && !slot->info.is_defined && *target == requested) *target = net_external_override(vm, object, requested);
    if (cacheable && receiver_type && object->type_id && (slot->info.is_defined || !interface_slot))
        *binding = (net_virtual_binding){requested, *target, object->type_id, 0};
    return XXEMUL_STATUS_OK;
}
void xxemul_dotnet_vm_bind_bcl(xxemul_dotnet_vm *vm, uint64_t *calls, const size_t *native_bytes, size_t native_limit)
{
    vm->bcl_calls = calls;
    vm->bcl_native_bytes = native_bytes;
    vm->bcl_native_limit = native_limit;
    vm->native_collect_at = native_limit / 2;
}

/* The interfaces of the framework are the types I followed by a capital, except a few classes. */
static int net_generic_interface(const xxemul_dotnet_method *method, const xxemul_dotnet_class *owner)
{
    const char *name = method->info.type_name, *at, *last = name;
    if (owner && (owner->flags & 0x20)) return 1;
    if (method->info.is_defined || !xxemul_dotnet_is_core_assembly(method->info.assembly_name)) return 0;
    for (at = name; *at && *at != '<' && *at != '`'; ++at)
        if (*at == '.') last = at + 1;
    return last[0] == 'I' && last[1] >= 'A' && last[1] <= 'Z' && strncmp(last, "IOException", 11) && strncmp(last, "IPAddress", 9) &&
           strncmp(last, "IPEndPoint", 10) && strncmp(last, "IPHostEntry", 11);
}

static xxemul_status net_bind_virtual_slot(xxemul_dotnet_vm *vm, const net_object *object,
    const xxemul_dotnet_method *slot, const net_type_context *slot_context, int interface,
    size_t *target, net_closed_method **instance)
{
    const xxemul_dotnet_program *program = vm->program;
    net_closed_type *owner = net_is_array(object) ? NULL : net_closed_type_named(vm, object->type_name);
    const xxemul_dotnet_class *type = owner ? net_class_token(program, owner->type.token) : net_class_named(vm, object->type_name);
    unsigned depth;
    if (!type || (type->token >> 24) != 2) return XXEMUL_STATUS_OK;
    for (depth = 0; type && (type->token >> 24) == 2 && depth <= NET_GENERIC_DEPTH; ++depth) {
        net_type_context context = {owner, NULL, 0};
        uint32_t row;
        size_t i;
        if (slot_context) {
            context.method_arguments = slot_context->method_arguments;
            context.method_count = slot_context->method_count;
        }
        for (row = type->first_method_impl; row; row = program->method_impls[row - 1].next) {
            const xxemul_dotnet_method_impl *impl = &program->method_impls[row - 1];
            size_t declaration = xxemul_dotnet_resolve_token(program, impl->declaration_token);
            const xxemul_dotnet_method *declared;
            net_closed_method *closed;
            xxemul_status status;
            if (declaration == SIZE_MAX) continue;
            declared = &program->methods[declaration];
            if (strcmp(declared->info.name, slot->info.name) || declared->signature.parameter_count != slot->signature.parameter_count) continue;
            status = net_bind_generic_call(vm, &context, impl->declaration_token, &declaration, &closed);
            if (status != XXEMUL_STATUS_OK) return status;
            if (closed) declared = &closed->method;
            if (!strcmp(declared->info.type_name, slot->info.type_name) && net_same_method(declared, slot)) {
                *target = xxemul_dotnet_resolve_token(program, impl->body_token);
                if (*target == SIZE_MAX) break;
                *instance = NULL;
                if (owner || context.method_count) return net_close_method(vm, *target, &context, instance);
                return XXEMUL_STATUS_OK;
            }
        }
        for (i = 0; i < program->method_def_count; ++i) {
            const xxemul_dotnet_method *candidate = &program->methods[i];
            net_closed_method *closed = NULL;
            xxemul_status status;
            if (candidate->owner_token != type->token || !candidate->signature.has_this ||
                candidate->signature.parameter_count != slot->signature.parameter_count ||
                (size_t)candidate->signature.generic != context.method_count || strcmp(candidate->info.name, slot->info.name) ||
                !(candidate->info.flags & 0x40) || (interface && (candidate->info.flags & 7) != 6)) continue;
            if (owner || context.method_count) {
                status = net_close_method(vm, i, &context, &closed);
                if (status != XXEMUL_STATUS_OK) return status;
                candidate = &closed->method;
            }
            if (!net_same_method(candidate, slot)) continue;
            if (!interface && (candidate->info.flags & 0x100) && strcmp(candidate->info.type_name, slot->info.type_name))
                continue;
            *target = i;
            *instance = closed;
            return XXEMUL_STATUS_OK;
        }
        if (!type->extends_token) break;
        if ((type->extends_token >> 24) == 27) {
            xxemul_dotnet_type base;
            xxemul_status status = net_close_token(vm, type->extends_token, &context, &base);
            if (status != XXEMUL_STATUS_OK) return status;
            owner = net_closed_type_named(vm, base.name);
            type = net_class_token(program, base.token);
        } else {
            type = net_class_token(program, type->extends_token);
            owner = NULL;
        }
    }
    if (interface && interface != NET_SLOT_OPTIONAL)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "no implementation of %s on %s", slot->info.selector, object->type_name);
    return XXEMUL_STATUS_OK;
}

/* An interface of this class (or of its interfaces) that converts to the
 * requested one by variance, such as ICov<string> to ICov<object>. */
static net_closed_type *net_variant_interface(xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type, const net_type_context *context,
                                              const char *requested, unsigned depth, unsigned *budget)
{
    uint32_t row;
    for (row = type->first_interface; row && depth <= NET_GENERIC_DEPTH; row = vm->program->interfaces[row - 1].next) {
        uint32_t token = vm->program->interfaces[row - 1].interface_token;
        const xxemul_dotnet_class *definition;
        net_closed_type *closed, *found;
        xxemul_dotnet_type edge;
        int cacheable = 1;
        if (!*budget) return NULL;
        --*budget;
        if (net_close_token(vm, token, context, &edge) != XXEMUL_STATUS_OK) return NULL;
        closed = net_closed_type_named(vm, edge.name);
        if (closed && closed->type.argument_count) {
            size_t base = strcspn(edge.name, "<");
            if (requested[base] == '<' && !strncmp(edge.name, requested, base) && net_assignable(vm, edge.name, requested, &cacheable) == 1)
                return closed;
        }
        definition = net_class_token(vm->program, closed ? closed->type.token : token);
        if (definition && (definition->token >> 24) == 2) {
            net_type_context next = {closed, NULL, 0};
            found = net_variant_interface(vm, definition, &next, requested, depth + 1, budget);
            if (found) return found;
        }
    }
    return NULL;
}

static xxemul_status net_bind_variant_slot(xxemul_dotnet_vm *vm, const net_object *object, size_t requested,
    size_t *target, net_closed_method **instance)
{
    const net_closed_method *call = *instance;
    const char *name = object->type_name;
    unsigned depth, budget = 4096;
    for (depth = 0; name && depth <= NET_GENERIC_DEPTH; ++depth) {
        net_type_context context = {net_closed_type_named(vm, name), NULL, 0};
        const xxemul_dotnet_class *type = context.owner ? net_class_token(vm->program, context.owner->type.token) : net_class_named(vm, name);
        net_closed_type *variant;
        xxemul_status status;
        if (!type || (type->token >> 24) != 2) break;
        variant = net_variant_interface(vm, type, &context, call->context.owner->type.name, 0, &budget);
        if (variant) {
            net_type_context slot = call->context;
            net_closed_method *closed;
            slot.owner = variant;
            status = net_close_method(vm, requested, &slot, &closed);
            if (status != XXEMUL_STATUS_OK) return status;
            return net_bind_virtual_slot(vm, object, &closed->method, &closed->context, NET_SLOT_REQUIRED, target, instance);
        }
        status = xxemul_dotnet_vm_base_type(vm, name, &name);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_bind_virtual_slot(vm, object, &call->method, &call->context, NET_SLOT_REQUIRED, target, instance);
}

static xxemul_status net_generic_virtual_target(xxemul_dotnet_vm *vm, const net_object *object,
    size_t requested, size_t *target, net_closed_method **instance)
{
    const xxemul_dotnet_method *slot = *instance ? &(*instance)->method : &vm->program->methods[requested];
    const net_type_context *context = *instance ? &(*instance)->context : NULL;
    int interface = net_generic_interface(slot, net_method_owner(vm, requested));
    if (!net_object_slot(slot) && !interface && (!(slot->info.flags & 0x40) || (slot->info.flags & 0x20)))
        return XXEMUL_STATUS_OK;
    if (interface && context && context->owner && object->type_name && !net_is_array(object)) {
        size_t before = *target;
        const xxemul_dotnet_class *type;
        xxemul_status status;
        *target = SIZE_MAX;
        status = net_bind_virtual_slot(vm, object, slot, context, NET_SLOT_OPTIONAL, target, instance);
        if (status != XXEMUL_STATUS_OK || *target != SIZE_MAX) return status;
        *target = before;
        context = &(*instance)->context;
        type = context->owner && net_closed_type_named(vm, object->type_name) ?
               net_class_token(vm->program, net_closed_type_named(vm, object->type_name)->type.token) : net_class_named(vm, object->type_name);
        /* A library class has its own handler. */
        if (!type || (type->token >> 24) != 2) return XXEMUL_STATUS_OK;
        return net_bind_variant_slot(vm, object, requested, target, instance);
    }
    return net_bind_virtual_slot(vm, object, slot, context, interface, target, instance);
}

static xxemul_status net_call_guest_interface(xxemul_dotnet_vm *vm, uint32_t reference, const char *interface,
    const char *name, const char *signature, xxemul_dotnet_value *arguments, size_t count,
    xxemul_dotnet_value *result, int *handled)
{
    xxemul_dotnet_method slot = {0};
    net_object *object = net_object_at(vm, reference);
    net_closed_method *instance = NULL;
    size_t target = SIZE_MAX;
    int cacheable = 1;
    xxemul_status status;
    *handled = 0;
    if (!object || (object->kind && (object->kind != 3 || object->boxed.kind != NET_VALUE_STRUCT)) ||
        net_assignable(vm, object->type_name, interface, &cacheable) != 1) return XXEMUL_STATUS_OK;
    slot.info.type_name = interface;
    slot.info.name = name;
    slot.info.signature = signature;
    slot.info.selector = interface;
    slot.signature.parameter_count = count;
    status = net_bind_virtual_slot(vm, object, &slot, NULL, 1, &target, &instance);
    if (status != XXEMUL_STATUS_OK || target == SIZE_MAX) return status;
    *handled = 1;
    arguments[0] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
    if (object->kind == 3) {
        status = net_address_box(vm, object, &arguments[0]);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_execute_context(vm, target, arguments, count + 1, result, 0, instance);
}

xxemul_status xxemul_dotnet_vm_comparer_guest(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *element,
    uint32_t comparer, const char *method, const xxemul_dotnet_value *arguments, size_t count,
    xxemul_dotnet_value *result, int *handled)
{
    const xxemul_dotnet_type *interface;
    xxemul_dotnet_value passed[3];
    int compare = !strcmp(method, "Compare"), hash = !strcmp(method, "GetHashCode");
    const char *kind = compare ? "System.Collections.Generic.IComparer`1" : "System.Collections.Generic.IEqualityComparer`1";
    size_t length;
    char *signature;
    xxemul_status status;
    *handled = 0;
    if (count != (hash ? 1u : 2u) || (!compare && !hash && strcmp(method, "Equals")))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = xxemul_dotnet_vm_construct_type(vm, kind, 18, element, 1, &interface);
    if (status != XXEMUL_STATUS_OK) return status;
    length = 2 * strlen(element->name) + sizeof("(,)System.Boolean");
    signature = malloc(length);
    if (!signature) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    if (hash) snprintf(signature, length, "(%s)System.Int32", element->name);
    else snprintf(signature, length, "(%s,%s)%s", element->name, element->name,
                  compare ? "System.Int32" : "System.Boolean");
    memcpy(passed + 1, arguments, count * sizeof(*passed));
    status = net_call_guest_interface(vm, comparer, interface->name, method, signature, passed, count, result, handled);
    free(signature);
    if (status == XXEMUL_STATUS_OK && !*handled && compare && arguments[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        arguments[1].kind == XXEMUL_DOTNET_VALUE_OBJECT)
        status = net_call_guest_interface(vm, comparer, "System.Collections.IComparer", method,
                                          "(System.Object,System.Object)System.Int32", passed, count, result, handled);
    return status;
}

xxemul_status xxemul_dotnet_vm_enumeration_guest(xxemul_dotnet_vm *vm, uint32_t reference,
    const xxemul_dotnet_type *element, unsigned operation, xxemul_dotnet_value *result)
{
    const char *interface, *method, *signature;
    char *generated = NULL;
    xxemul_dotnet_value receiver;
    uint32_t exception = vm->exception_reference;
    net_exception_path exception_path = vm->exception_path;
    xxemul_status status;
    int handled;
    if (!reference) return net_managed_fail(vm, "System.NullReferenceException");
    if (operation == XXEMUL_DOTNET_ENUM_GET || operation == XXEMUL_DOTNET_ENUM_CURRENT) {
        const xxemul_dotnet_type *enumerator, *enumerable;
        const char *returned;
        size_t length;
        status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.IEnumerator`1", 18, element, 1, &enumerator);
        if (status != XXEMUL_STATUS_OK) return status;
        interface = enumerator->name;
        method = "get_Current";
        returned = element->name;
        if (operation == XXEMUL_DOTNET_ENUM_GET) {
            status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.Generic.IEnumerable`1", 18, element, 1, &enumerable);
            if (status != XXEMUL_STATUS_OK) return status;
            interface = enumerable->name;
            method = "GetEnumerator";
            returned = enumerator->name;
        }
        length = strlen(returned) + sizeof("()");
        generated = malloc(length);
        if (!generated) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        snprintf(generated, length, "()%s", returned);
        signature = generated;
    } else if (operation == XXEMUL_DOTNET_ENUM_MOVE) {
        interface = "System.Collections.IEnumerator";
        method = "MoveNext";
        signature = "()System.Boolean";
    } else if (operation == XXEMUL_DOTNET_ENUM_DISPOSE) {
        interface = "System.IDisposable";
        method = "Dispose";
        signature = "()System.Void";
        /* A finally can run while the caller has a pending exception. */
        vm->exception_reference = 0;
        vm->exception_path = (net_exception_path){0};
    } else return XXEMUL_STATUS_INVALID_ARGUMENT;
    {
        /* The caller's pending exception lives only here while Dispose runs. */
        const xxemul_dotnet_value held = net_value(XXEMUL_DOTNET_VALUE_OBJECT, exception);
        const net_native_roots roots = {&held, 1, vm->native_roots};
        vm->native_roots = &roots;
        status = net_call_guest_interface(vm, reference, interface, method, signature, &receiver, 0, result, &handled);
        vm->native_roots = roots.previous;
    }
    free(generated);
    if (operation == XXEMUL_DOTNET_ENUM_DISPOSE && status == XXEMUL_STATUS_OK) {
        vm->exception_reference = exception;
        vm->exception_path = exception_path;
    }
    if (status == XXEMUL_STATUS_OK && !handled)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "no guest implementation of %s::%s", interface, method);
    return status;
}

void *xxemul_dotnet_vm_bcl_context(const xxemul_dotnet_vm *vm)
{
    return vm->bcl_calls ? vm->config.external_context : NULL;
}

int xxemul_dotnet_vm_has_diagnostic(const xxemul_dotnet_vm *vm)
{
    return vm->result && vm->result->diagnostic[0];
}

xxemul_status xxemul_dotnet_vm_format_guest(xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver,
    const char *format, size_t length, xxemul_dotnet_value provider, xxemul_dotnet_value *result, int *handled)
{
    xxemul_dotnet_method slot = {0};
    xxemul_dotnet_value arguments[] = {receiver, {0, XXEMUL_DOTNET_VALUE_OBJECT}, provider};
    net_object *object = net_object_at(vm, receiver.bits);
    net_closed_method *instance = NULL;
    size_t target = SIZE_MAX;
    xxemul_status status;
    *handled = 0;
    if (!object || (object->kind && (object->kind != 3 || object->boxed.kind != NET_VALUE_STRUCT)) ||
        xxemul_dotnet_vm_object_is(vm, (uint32_t)receiver.bits, "System.IFormattable") != 1) return XXEMUL_STATUS_OK;
    slot.info.type_name = "System.IFormattable";
    slot.info.name = "ToString";
    slot.info.signature = "(System.String,System.IFormatProvider)System.String";
    slot.info.selector = "System.IFormattable::ToString(System.String,System.IFormatProvider)System.String";
    slot.signature.parameter_count = 2;
    status = net_bind_virtual_slot(vm, object, &slot, NULL, 1, &target, &instance);
    if (status != XXEMUL_STATUS_OK || target == SIZE_MAX) return status;
    *handled = 1;
    if (format && length) {
        uint32_t reference;
        status = xxemul_dotnet_vm_new_string(vm, format, length, &reference);
        if (status != XXEMUL_STATUS_OK) return status;
        arguments[1].bits = reference;
    }
    if (object->kind == 3) {
        status = net_address_box(vm, object, &arguments[0]);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_execute_context(vm, target, arguments, 3, result, 0, instance);
}

/* Call a method of a library interface that a class of the program implements. */
xxemul_status xxemul_dotnet_vm_library_call(xxemul_dotnet_vm *vm, const char *selector, const xxemul_dotnet_value *arguments, size_t count,
                                            xxemul_dotnet_value *result, int *handled)
{
    size_t i = vm->library_method;
    if (!vm->library_selector || strcmp(vm->library_selector, selector)) {
        for (i = vm->program->method_def_count; i && strcmp(vm->program->methods[i - 1].info.selector, selector); --i) {}
        if (i) {
            vm->library_selector = vm->program->methods[i - 1].info.selector;
            vm->library_method = i;
        }
    }
    *handled = i != 0;
    return i ? net_execute(vm, i - 1, arguments, count, result) : XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_interface_guest(xxemul_dotnet_vm *vm, const char *interface, const char *name, const char *signature,
    const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result, int *handled)
{
    xxemul_dotnet_method slot = {0};
    net_object *object = net_object_at(vm, arguments[0].bits);
    net_closed_method *instance = NULL;
    size_t target = SIZE_MAX;
    char selector[256];
    xxemul_status status;
    *handled = 0;
    if (!object || object->kind || xxemul_dotnet_vm_object_is(vm, (uint32_t)arguments[0].bits, interface) != 1) return XXEMUL_STATUS_OK;
    snprintf(selector, sizeof(selector), "%s::%s%s", interface, name, signature);
    slot.info.type_name = (char *)interface;
    slot.info.name = (char *)name;
    slot.info.signature = (char *)signature;
    slot.info.selector = selector;
    slot.signature.parameter_count = (uint32_t)(count - 1);
    status = net_bind_virtual_slot(vm, object, &slot, NULL, 1, &target, &instance);
    if (status != XXEMUL_STATUS_OK || target == SIZE_MAX) return status;
    *handled = 1;
    return net_execute_context(vm, target, arguments, count, result, 0, instance);
}

xxemul_status xxemul_dotnet_vm_compare_guest(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
    xxemul_dotnet_value left, xxemul_dotnet_value right, int compare, xxemul_dotnet_value *result, int *handled)
{
    const char *generic = compare ? "System.IComparable`1" : "System.IEquatable`1";
    const xxemul_dotnet_type *interface = NULL;
    const xxemul_dotnet_class *definition = net_class_named(vm, generic);
    uint32_t scope = definition ? definition->resolution_scope : 0;
    const xxemul_dotnet_assembly_info *assembly = (scope >> 24) == 35 ?
        xxemul_dotnet_assembly_ref_at(vm->program, (scope & 0x00ffffff) - 1u) : NULL;
    xxemul_dotnet_method slot = {0};
    xxemul_dotnet_value arguments[] = {left, right};
    net_closed_method *instance = NULL;
    net_object *object;
    size_t target = SIZE_MAX;
    char *signature = NULL;
    int cacheable = 1;
    xxemul_status status;
    *handled = 0;
    if (assembly && xxemul_dotnet_is_core_assembly(assembly->name)) {
        status = xxemul_dotnet_vm_construct_type(vm, generic, 18, type, 1, &interface);
        if (status != XXEMUL_STATUS_OK) return status;
        if (net_assignable(vm, type->name, interface->name, &cacheable) != 1) interface = NULL;
    }
    if (!interface && !compare) return XXEMUL_STATUS_OK;
    if (left.kind != XXEMUL_DOTNET_VALUE_OBJECT) {
        uint32_t reference;
        status = xxemul_dotnet_vm_box(vm, type->name, left, &reference);
        if (status != XXEMUL_STATUS_OK) return status;
        arguments[0] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
    }
    object = net_object_at(vm, arguments[0].bits);
    if (!object || (object->kind && (object->kind != 3 || object->boxed.kind != NET_VALUE_STRUCT)))
        return XXEMUL_STATUS_OK;
    if (interface) {
        size_t bytes = strlen(type->name) + sizeof("()System.Boolean");
        signature = malloc(bytes);
        if (!signature) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        snprintf(signature, bytes, "(%s)%s", type->name, compare ? "System.Int32" : "System.Boolean");
        slot.info.type_name = interface->name;
        slot.info.signature = signature;
    } else {
        slot.info.type_name = "System.IComparable";
        slot.info.signature = "(System.Object)System.Int32";
        if (net_assignable(vm, object->type_name, slot.info.type_name, &cacheable) != 1) return XXEMUL_STATUS_OK;
        if (right.kind != XXEMUL_DOTNET_VALUE_OBJECT) {
            uint32_t reference;
            status = xxemul_dotnet_vm_box(vm, type->name, right, &reference);
            if (status != XXEMUL_STATUS_OK) return status;
            arguments[1] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
        }
    }
    slot.info.name = compare ? "CompareTo" : "Equals";
    slot.info.selector = slot.info.type_name;
    slot.signature.parameter_count = 1;
    status = net_bind_virtual_slot(vm, object, &slot, NULL, 1, &target, &instance);
    free(signature);
    if (status != XXEMUL_STATUS_OK || target == SIZE_MAX) return status;
    *handled = 1;
    if (object->kind == 3) {
        status = net_address_box(vm, object, &arguments[0]);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_execute_context(vm, target, arguments, 2, result, 0, instance);
}

static xxemul_status net_new_generic_argument(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value *result)
{
    xxemul_dotnet_value argument, ignored;
    size_t index = net_public_default_constructor(vm, type);
    net_closed_method *method = NULL;
    xxemul_dotnet_root root;
    xxemul_status status;
    uint32_t reference;
    int value_type = net_type_kind(type) == NET_VALUE_STRUCT;
    if (index == SIZE_MAX && net_type_kind(type) != XXEMUL_DOTNET_VALUE_OBJECT) {
        *result = xxemul_dotnet_vm_default_value(vm, type);
        return XXEMUL_STATUS_OK;
    }
    if (index == SIZE_MAX && strcmp(type->name, "System.Object"))
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "no supported public parameterless constructor for %s", type->name);
    status = net_add_object(vm, type->name, value_type ? 3u : 0u, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    argument = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
    if (index != SIZE_MAX) {
        if (type->argument_count) {
            net_type_context context = {net_closed_type_named(vm, type->name), NULL, 0};
            status = net_close_method(vm, index, &context, &method);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (value_type) {
            net_object *object = net_object_at(vm, reference);
            object->boxed = net_value(NET_VALUE_STRUCT, 0);
            status = net_address_box(vm, object, &argument);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        /* No frame holds the object while its constructor runs. */
        xxemul_dotnet_vm_push_root(vm, &root, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
        status = net_execute_context(vm, index, &argument, 1, &ignored, 0, method);
        xxemul_dotnet_vm_pop_root(vm, &root);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    *result = value_type ? net_object_at(vm, reference)->boxed : argument;
    return XXEMUL_STATUS_OK;
}

uint32_t *xxemul_dotnet_vm_bcl_binding(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method)
{
    size_t index = vm->result ? vm->result->method_index : SIZE_MAX;
    if (!vm->program->method_count) return NULL;
    if (index >= vm->program->method_count || method != &vm->program->methods[index].info) {
        uintptr_t first = (uintptr_t)&vm->program->methods[0].info;
        uintptr_t address = (uintptr_t)method;
        if (address < first || (address - first) % sizeof(xxemul_dotnet_method)) return NULL;
        index = (address - first) / sizeof(xxemul_dotnet_method);
        if (index >= vm->program->method_count || method != &vm->program->methods[index].info) return NULL;
    }
    return &vm->code_cache[index].bcl_binding;
}

static int net_is_delegate(xxemul_dotnet_vm *vm, size_t index)
{
    const xxemul_dotnet_method_info *method = &vm->program->methods[index].info;
    const xxemul_dotnet_class *type = net_method_owner(vm, index);
    const char *parent = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
    if (!method->is_defined && xxemul_dotnet_is_core_assembly(method->assembly_name) && net_framework_delegate(method->type_name)) return 1;
    return parent && (type->token >> 24) == 2 && !strcmp(parent, "System.MulticastDelegate");
}

static xxemul_status net_new_delegate(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_method *constructor)
{
    xxemul_dotnet_value *arguments = frame->stack + frame->count - 2;
    net_object *object;
    net_closed_method *closed = NULL;
    size_t target;
    uint32_t reference;
    xxemul_status status;
    if (arguments[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || arguments[1].kind != XXEMUL_DOTNET_VALUE_NATIVE ||
        arguments[1].bits > UINT32_MAX)
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "delegate constructor requires object and managed method pointer");
    if ((arguments[1].bits & UINT32_C(0xff000000)) == NET_CLOSED_METHOD_TOKEN)
        closed = net_closed_method_handle(vm, (uint32_t)arguments[1].bits);
    target = closed ? closed->index : xxemul_dotnet_resolve_token(vm->program, (uint32_t)arguments[1].bits);
    if (target == SIZE_MAX || !!arguments[0].bits != !!vm->program->methods[target].signature.has_this)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported open or bound delegate target");
    status = net_add_object(vm, constructor->info.type_name, NET_OBJECT_DELEGATE, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    object = net_object_at(vm, reference);
    object->boxed = arguments[0];
    object->delegate_method = target;
    /* Delegate objects never carry exception locations. */
    object->throw_pc = closed ? closed->handle : 0;
    frame->count -= 2;
    return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
}

static xxemul_status net_rectangular_array_call(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_method *method,
                                                const char *suffix, unsigned rank, size_t count, uint32_t opcode)
{
    size_t i, begin, index = 0;
    xxemul_dotnet_value *arguments, value;
    net_object *object;
    xxemul_status status;
    if (rank > NET_ARRAY_MAX_RANK) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "rectangular array rank exceeds 32");
    if (opcode == 0x73 && !strcmp(method->info.name, ".ctor") && method->signature.has_this) {
        net_array_dimension dimensions[NET_ARRAY_MAX_RANK];
        size_t length = 1;
        uint32_t reference;
        int bounded = count == 2u * rank + 1u;
        if ((!bounded && count != rank + 1u) || frame->count < count - 1) goto invalid;
        begin = frame->count - count + 1;
        arguments = frame->stack + begin;
        for (i = 0; i < rank; ++i) {
            size_t slot = bounded ? i * 2 : i;
            xxemul_dotnet_value extent = arguments[slot + (unsigned)bounded];
            int32_t lower = bounded ? net_s32((uint32_t)arguments[slot].bits) : 0;
            if (extent.kind != XXEMUL_DOTNET_VALUE_I4 || (bounded && arguments[slot].kind != XXEMUL_DOTNET_VALUE_I4)) goto invalid;
            if (extent.bits > INT32_MAX || (extent.bits && lower + (int64_t)extent.bits - 1 > INT32_MAX))
                return net_managed_fail(vm, "System.OverflowException");
            dimensions[i] = (net_array_dimension){lower, (uint32_t)extent.bits};
            if (!extent.bits) length = 0;
        }
        for (i = 0; length && i < rank; ++i) {
            if (length > INT32_MAX / dimensions[i].length) return net_managed_fail(vm, "System.OverflowException");
            length *= dimensions[i].length;
        }
        status = net_create_array(vm, method->info.type_name, (size_t)(suffix - method->info.type_name), length, dimensions, rank, &reference);
        if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
            return net_fail(vm, status, "unsupported rectangular array element type in %s", method->info.type_name);
        if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
        frame->count = begin;
        return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
    }
    if (opcode == 0x73 || !method->signature.has_this || frame->count < count) goto invalid;
    begin = frame->count - count;
    arguments = frame->stack + begin;
    if ((status = net_require_object(vm, arguments[0], &object)) != XXEMUL_STATUS_OK) return status;
    if (object->kind != NET_OBJECT_RECTANGULAR_ARRAY || object->array_rank != rank) goto invalid;
    if ((status = net_require_assignable(vm, object, method->info.type_name, 0)) != XXEMUL_STATUS_OK) return status;
    if (count < rank + 1u) goto invalid;
    for (i = 0; i < rank; ++i) {
        const net_array_dimension *dimension = &object->dimensions[i];
        int64_t offset;
        if (arguments[i + 1].kind != XXEMUL_DOTNET_VALUE_I4) goto invalid;
        offset = (int64_t)net_s32((uint32_t)arguments[i + 1].bits) - dimension->lower;
        if (offset < 0 || (uint64_t)offset >= dimension->length) return net_managed_fail(vm, "System.IndexOutOfRangeException");
        index = index * dimension->length + (size_t)offset;
    }
    frame->count = begin;
    if (count == rank + 2u && !strcmp(method->info.name, "Set"))
        return net_store_array_element(vm, object, index, arguments[rank + 1]);
    if (count == rank + 1u && !strcmp(method->info.name, "Get")) {
        status = net_coerce(vm, &method->signature.return_type, object->elements[index], &value);
        return status == XXEMUL_STATUS_OK ? net_push(vm, frame, value) : status;
    }
    if (count == rank + 1u && !strcmp(method->info.name, "Address")) {
        if (strcmp(object->type_name, method->info.type_name)) return net_managed_fail(vm, "System.ArrayTypeMismatchException");
        return net_address_array_element(vm, frame, object, index);
    }
    return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported rectangular array member %s", method->info.name);
invalid:
    return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid rectangular array call %s", method->info.selector);
}

static xxemul_status net_array_query(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_method *method, size_t count)
{
    net_object *object;
    size_t begin = frame->count - count;
    unsigned rank;
    uint64_t bits;
    xxemul_dotnet_value_kind kind = XXEMUL_DOTNET_VALUE_I4;
    const char *name = method->info.name;
    xxemul_status status = net_require_object(vm, frame->stack[begin], &object);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!net_is_array(object)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "System.Array member requires an array");
    rank = object->array_rank ? object->array_rank : 1;
    if (count == 1 && (!strcmp(name, "get_Length") || !strcmp(name, "get_LongLength") || !strcmp(name, "get_Rank"))) {
        bits = !strcmp(name, "get_Rank") ? rank : object->length;
        if (!strcmp(name, "get_LongLength")) kind = XXEMUL_DOTNET_VALUE_I8;
    } else if (count == 2 && (!strcmp(name, "GetLength") || !strcmp(name, "GetLongLength") ||
                             !strcmp(name, "GetLowerBound") || !strcmp(name, "GetUpperBound"))) {
        xxemul_dotnet_value dimension = frame->stack[begin + 1];
        uint32_t length, lower;
        if (dimension.kind != XXEMUL_DOTNET_VALUE_I4) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array dimension must be int32");
        if (dimension.bits >= rank) return net_library_fail(vm, method, "System.IndexOutOfRangeException", frame->stack + begin, count);
        length = object->array_rank ? object->dimensions[dimension.bits].length : (uint32_t)object->length;
        lower = object->array_rank ? (uint32_t)object->dimensions[dimension.bits].lower : 0;
        if (!strcmp(name, "GetUpperBound")) bits = lower + length - 1u;
        else if (!strcmp(name, "GetLowerBound")) bits = lower;
        else {
            bits = length;
            if (!strcmp(name, "GetLongLength")) kind = XXEMUL_DOTNET_VALUE_I8;
        }
    } else return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported System.Array member %s", name);
    frame->count = begin;
    return net_push(vm, frame, net_value(kind, bits));
}

static xxemul_status net_resize_array(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, const xxemul_dotnet_type *element,
                                     const xxemul_dotnet_value *arguments)
{
    const xxemul_dotnet_type *array_type;
    const xxemul_dotnet_value *slot = net_managed_slot(vm, arguments[0], &array_type);
    const net_object *source;
    net_object *target;
    const char *suffix;
    uint32_t reference;
    size_t length;
    xxemul_status status;
    if (!slot || slot->kind != XXEMUL_DOTNET_VALUE_OBJECT || arguments[1].kind != XXEMUL_DOTNET_VALUE_I4)
        return XXEMUL_STATUS_DECODE_ERROR;
    suffix = net_array_suffix(array_type->name);
    if (!suffix || strcmp(suffix, "[]") || (size_t)(suffix - array_type->name) != strlen(element->name) ||
        memcmp(array_type->name, element->name, (size_t)(suffix - array_type->name)))
        return XXEMUL_STATUS_DECODE_ERROR;
    if (arguments[1].bits > INT32_MAX) return net_library_fail(vm, method, "System.ArgumentOutOfRangeException", arguments, 2);
    length = (size_t)arguments[1].bits;
    source = net_object_at(vm, slot->bits);
    if (source && source->kind != 2) return XXEMUL_STATUS_DECODE_ERROR;
    if (source && length == source->length) return XXEMUL_STATUS_OK;
    status = xxemul_dotnet_vm_new_array(vm, element->name, length, &reference);
    if (status != XXEMUL_STATUS_OK) return status;
    target = net_object_at(vm, reference);
    if (source) {
        size_t copied = length < source->length ? length : source->length;
        status = net_copy_array_prefix(vm, source, target, copied);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return xxemul_dotnet_vm_write_reference(vm, arguments[0], net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
}

static xxemul_status net_repeat_char(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_method *method)
{
    xxemul_dotnet_value *arguments;
    uint32_t character, reference;
    size_t count, width, i;
    char bytes[3], *text;
    xxemul_status status;
    if (frame->count < 2) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
    arguments = frame->stack + frame->count - 2;
    if (arguments[0].kind != XXEMUL_DOTNET_VALUE_I4 || arguments[1].kind != XXEMUL_DOTNET_VALUE_I4)
        return XXEMUL_STATUS_DECODE_ERROR;
    if (arguments[1].bits > INT32_MAX) {
        const xxemul_dotnet_value all[3] = {net_value(XXEMUL_DOTNET_VALUE_OBJECT, 0), arguments[0], arguments[1]};
        return net_library_fail(vm, method, "System.ArgumentOutOfRangeException", all, 3);
    }
    character = (uint16_t)arguments[0].bits;
    count = (size_t)arguments[1].bits;
    width = character < 0x80 ? 1u : character < 0x800 ? 2u : 3u;
    if (!count) status = xxemul_dotnet_vm_new_string(vm, "", 0, &reference);
    else {
        if (count > SIZE_MAX / width) return net_heap_limit(vm);
        status = xxemul_dotnet_vm_alloc_string(vm, count * width, &reference, &text);
        if (status != XXEMUL_STATUS_OK) return status;
        if (width == 1) memset(text, (int)character, count);
        else {
            bytes[0] = (char)(width == 2 ? 0xc0u | (character >> 6) : 0xe0u | (character >> 12));
            bytes[1] = (char)(0x80u | ((character >> (width == 2 ? 0 : 6)) & 0x3fu));
            bytes[2] = (char)(0x80u | (character & 0x3fu));
            for (i = 0; i < count; ++i) memcpy(text + i * width, bytes, width);
        }
        xxemul_dotnet_vm_finish_string(vm, reference);
    }
    if (status != XXEMUL_STATUS_OK) return status;
    frame->count -= 2;
    return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
}

static unsigned net_char_array_utf8(const xxemul_dotnet_value *items, size_t count, size_t *at, char *out)
{
    uint32_t ch = (uint16_t)items[(*at)++].bits;
    unsigned width, i;
    if (ch >= 0xd800 && ch <= 0xdbff && *at < count && items[*at].bits >= 0xdc00 && items[*at].bits <= 0xdfff)
        ch = 0x10000 + ((ch - 0xd800) << 10) + (uint16_t)items[(*at)++].bits - 0xdc00;
    width = ch < 0x80 ? 1u : ch < 0x800 ? 2u : ch < 0x10000 ? 3u : 4u;
    if (!out) return width;
    if (width == 1) out[0] = (char)ch;
    else {
        static const uint8_t prefix[] = {0, 0, 0xc0, 0xe0, 0xf0};
        for (i = width - 1; i; --i) {
            out[i] = (char)(0x80 | (ch & 63));
            ch >>= 6;
        }
        out[0] = (char)(prefix[width] | ch);
    }
    return width;
}

static xxemul_status net_create_string_chars(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_method *method, size_t count)
{
    const net_object *array;
    const xxemul_dotnet_value *arguments, *items = NULL;
    uint32_t reference;
    size_t i, length = 0, bytes = 0, used = 0;
    char *text;
    xxemul_status status;
    if (frame->count < count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
    arguments = frame->stack + frame->count - count;
    if (arguments[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
    array = net_object_at(vm, arguments[0].bits);
    if (!array && count == 3)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "value");
    if (array) {
        if (array->kind != 2 || array->element_type.element_type != 3) return XXEMUL_STATUS_DECODE_ERROR;
        items = array->elements;
        length = array->length;
        if (count == 3) {
            size_t start = (uint32_t)arguments[1].bits, amount = (uint32_t)arguments[2].bits;
            if (start > length || amount > length - start)
                {
                const xxemul_dotnet_value all[4] = {net_value(XXEMUL_DOTNET_VALUE_OBJECT, 0), arguments[0], arguments[1], arguments[2]};
                return net_library_fail(vm, method, "System.ArgumentOutOfRangeException", all, 4);
            }
            if (start) items += start;
            length = amount;
        }
    }
    if (length > SIZE_MAX / 3) return net_heap_limit(vm);
    for (i = 0; i < length;) bytes += net_char_array_utf8(items, length, &i, NULL);
    status = xxemul_dotnet_vm_alloc_string(vm, bytes, &reference, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0; i < length;) used += net_char_array_utf8(items, length, &i, text + used);
    xxemul_dotnet_vm_finish_string(vm, reference);
    frame->count -= count;
    return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
}

static xxemul_dotnet_value net_delegate_item(xxemul_dotnet_value reference, const net_object *object, size_t index)
{
    return object->length ? object->elements[index] : reference;
}

static int net_delegate_items_equal(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, xxemul_dotnet_value right)
{
    const net_object *a = net_object_at(vm, left.bits), *b = net_object_at(vm, right.bits);
    return left.bits == right.bits ||
           (a->delegate_method == b->delegate_method && a->throw_pc == b->throw_pc && a->boxed.bits == b->boxed.bits);
}

/* Find the last complete invocation-list match, including overlapping
 * matches. Equality here is the target method and target object. */
static xxemul_status net_find_delegate_list(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, const net_object *source,
                                           xxemul_dotnet_value right, const net_object *pattern, size_t *at)
{
    size_t i, matched = 0, count = source->length ? source->length : 1, length = pattern->length ? pattern->length : 1;
    size_t *prefix;
    *at = SIZE_MAX;
    if (length > count) return XXEMUL_STATUS_OK;
    if (length == 1) {
        while (count--)
            if (net_delegate_items_equal(vm, net_delegate_item(left, source, count), right)) {
                *at = count;
                break;
            }
        return XXEMUL_STATUS_OK;
    }
    if (length > (vm->config.max_frame_bytes - vm->frame_bytes) / sizeof(*prefix))
        return net_frame_limit(vm, "delegate removal exceeds frame budget");
    prefix = malloc(length * sizeof(*prefix));
    if (!prefix) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    prefix[0] = 0;
    for (i = 1; i < length; ++i) {
        xxemul_dotnet_value key = pattern->elements[i];
        while (matched && !net_delegate_items_equal(vm, key, pattern->elements[matched])) matched = prefix[matched - 1];
        if (net_delegate_items_equal(vm, key, pattern->elements[matched])) ++matched;
        prefix[i] = matched;
    }
    matched = 0;
    for (i = 0; i < count; ++i) {
        xxemul_dotnet_value item = net_delegate_item(left, source, i);
        while (matched && !net_delegate_items_equal(vm, item, pattern->elements[matched])) matched = prefix[matched - 1];
        if (net_delegate_items_equal(vm, item, pattern->elements[matched])) ++matched;
        if (matched == length) {
            *at = i + 1 - length;
            matched = prefix[matched - 1];
        }
    }
    free(prefix);
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_delegate_combine_remove(xxemul_dotnet_vm *vm, net_frame *frame, int remove)
{
    xxemul_dotnet_value left, right, result;
    const net_object *a, *b;
    size_t count, left_count, right_count, at = 0, i;
    uint32_t reference;
    net_object *list;
    xxemul_status status;
    if ((status = net_pop(vm, frame, &right)) != XXEMUL_STATUS_OK ||
        (status = net_pop(vm, frame, &left)) != XXEMUL_STATUS_OK) return status;
    if (left.kind != XXEMUL_DOTNET_VALUE_OBJECT || right.kind != XXEMUL_DOTNET_VALUE_OBJECT)
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "delegate operation requires two references");
    if (!left.bits || !right.bits) {
        result = left.bits || remove ? left : right;
        if (!result.bits) return net_push(vm, frame, result);
        a = net_object_at(vm, result.bits);
        return a && a->kind == NET_OBJECT_DELEGATE ? net_push(vm, frame, result)
                                                   : net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported delegate type");
    }
    a = net_object_at(vm, left.bits);
    b = net_object_at(vm, right.bits);
    if (!a || !b || a->kind != NET_OBJECT_DELEGATE || b->kind != NET_OBJECT_DELEGATE)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported delegate type");
    if (strcmp(a->type_name, b->type_name)) return net_managed_fail(vm, "System.ArgumentException");
    left_count = a->length ? a->length : 1;
    right_count = b->length ? b->length : 1;
    if (remove) {
        status = net_find_delegate_list(vm, left, a, right, b, &at);
        if (status != XXEMUL_STATUS_OK) return status;
        if (at == SIZE_MAX) return net_push(vm, frame, left);
        count = left_count - right_count;
        if (!count) return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, 0));
        if (count == 1) return net_push(vm, frame, net_delegate_item(left, a, at ? 0 : right_count));
    } else {
        if (right_count > SIZE_MAX - left_count) return net_allocation_failure(vm, XXEMUL_STATUS_LIMIT_REACHED);
        count = left_count + right_count;
    }
    if (count > SIZE_MAX / sizeof(*list->elements)) return net_allocation_failure(vm, XXEMUL_STATUS_LIMIT_REACHED);
    status = net_add_object(vm, a->type_name, NET_OBJECT_DELEGATE, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    list = net_object_at(vm, reference);
    list->elements = net_alloc(vm, count * sizeof(*list->elements));
    if (!list->elements) {
        net_discard_last_object(vm, &reference);
        return net_allocation_failure(vm, vm->allocation_status);
    }
    list->length = count;
    for (i = 0; i < count; ++i) {
        if (remove) list->elements[i] = net_delegate_item(left, a, i < at ? i : i + right_count);
        else list->elements[i] = i < left_count ? net_delegate_item(left, a, i) : net_delegate_item(right, b, i - left_count);
    }
    return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
}

xxemul_status xxemul_dotnet_vm_delegate_combine(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, xxemul_dotnet_value right,
                                               int remove, xxemul_dotnet_value *result)
{
    xxemul_dotnet_value stack[2] = {left, right};
    net_frame frame = {.stack = stack, .count = 2, .capacity = 2};
    xxemul_status status = net_delegate_combine_remove(vm, &frame, remove);
    if (status == XXEMUL_STATUS_OK) *result = stack[0];
    return status;
}

/* Delegates of one type are equal when their invocation lists have the same targets and methods. */
int xxemul_dotnet_vm_delegates_equal(xxemul_dotnet_vm *vm, uint32_t left, uint32_t right)
{
    const net_object *a = net_object_at(vm, left), *b = net_object_at(vm, right);
    size_t i;
    if (left == right) return 1;
    if (!a || !b || a->kind != NET_OBJECT_DELEGATE || b->kind != NET_OBJECT_DELEGATE ||
        strcmp(a->type_name, b->type_name) || a->length != b->length) return 0;
    if (!a->length)
        return net_delegate_items_equal(vm, net_value(XXEMUL_DOTNET_VALUE_OBJECT, left), net_value(XXEMUL_DOTNET_VALUE_OBJECT, right));
    for (i = 0; i < a->length; ++i)
        if (!net_delegate_items_equal(vm, a->elements[i], b->elements[i])) return 0;
    return 1;
}

xxemul_status xxemul_dotnet_vm_exit_event(xxemul_dotnet_vm *vm, const xxemul_dotnet_value *arguments, int remove)
{
    xxemul_dotnet_value stack[2] = {net_value(XXEMUL_DOTNET_VALUE_OBJECT, vm->exit_handler), arguments[1]};
    net_frame frame = {.stack = stack, .count = 2, .capacity = 2};
    xxemul_status status = net_delegate_combine_remove(vm, &frame, remove);
    if (status == XXEMUL_STATUS_OK) {
        vm->exit_domain = (uint32_t)arguments[0].bits;
        vm->exit_handler = (uint32_t)stack[0].bits;
    }
    return status;
}

static xxemul_status net_call_delegate_list(xxemul_dotnet_vm *vm, net_frame *frame, const xxemul_dotnet_method *invoke,
                                            xxemul_dotnet_value *result)
{
    size_t previous = vm->callback_caller;
    xxemul_dotnet_value reference = net_value(XXEMUL_DOTNET_VALUE_OBJECT, frame->call_list_reference);
    const net_object *list = net_object_at(vm, reference.bits);
    size_t length = list->length ? list->length : 1;
    xxemul_status status = XXEMUL_STATUS_OK;
    while (frame->call_list_index < length) {
        xxemul_dotnet_value entry = net_delegate_item(reference, list, frame->call_list_index++);
        const net_object *object = net_object_at(vm, entry.bits);
        net_closed_method *closed = object->throw_pc ? net_closed_method_handle(vm, object->throw_pc) : NULL;
        const xxemul_dotnet_method *destination = closed ? &closed->method : &vm->program->methods[object->delegate_method];
        size_t offset = destination->signature.has_this ? 0 : 1;
        size_t count = destination->signature.parameter_count + (offset ? 0u : 1u);
        xxemul_dotnet_value *arguments = frame->stack + frame->call_begin;
        if (destination->signature.parameter_count != invoke->signature.parameter_count)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "delegate argument count does not match target");
        if (!offset) {
            net_object *receiver = net_object_at(vm, object->boxed.bits);
            arguments[0] = object->boxed;
            if (receiver && receiver->kind == 3 && receiver->boxed.kind == NET_VALUE_STRUCT) {
                status = net_address_box(vm, receiver, &arguments[0]);
                if (status != XXEMUL_STATUS_OK) return status;
            }
        }
        frame->call_target = object->delegate_method;
        vm->callback_caller = frame->location.method_index;
        status = closed ? net_enter_closed_call(vm, closed, arguments + offset, count, result, 0) :
                          net_enter_call(vm, object->delegate_method, arguments + offset, count, result, 0);
        if (status == NET_FRAME_ENTERED) {
            vm->frame->callback_restore = previous;
            return status;
        }
        vm->callback_caller = previous;
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return status;
}

static inline xxemul_status net_finish_call(xxemul_dotnet_vm *vm, net_frame *frame, net_operation *operation,
                                    xxemul_status status, xxemul_dotnet_value result)
{
    size_t target = frame->call_target, caller_method = frame->location.method_index;
    net_closed_method *instance = frame->call_instance;
    const xxemul_dotnet_method *method = instance ? &instance->method : &vm->program->methods[operation->binding.method];
    size_t count = method->signature.parameter_count + (method->signature.has_this ? 1u : 0u);
    uint32_t opcode = net_opcode(operation), token = (uint32_t)operation->operand;
    uint32_t created = frame->call_new_object;
    uint16_t receiver_id = frame->call_receiver_id;
    if (status == XXEMUL_STATUS_OK && frame->call_delegate) {
        const net_object *list = net_object_at(vm, frame->call_list_reference);
        if (frame->call_list_index < list->length) {
            status = net_call_delegate_list(vm, frame, method, &result);
            if (status == NET_FRAME_ENTERED) return status;
        }
    }
    vm->frame_bytes -= frame->call_argument_bytes;
    frame->call_argument_bytes = 0;
    frame->call_instance = NULL;
    frame->call_new_object = 0;
    frame->call_list_reference = 0;
    frame->count = frame->call_begin;
    if (status != XXEMUL_STATUS_OK) return status;
    vm->result->method_index = caller_method;
    vm->result->pc = frame->location.pc;
    if (opcode == 0x73) {
        net_object *object = net_object_at(vm, created);
        if (object->kind == 3) return net_load_slot(vm, frame, &object->element_type, object->boxed);
        return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, created));
    }
    if (frame->call_delegate) {
        status = net_coerce(vm, &method->signature.return_type, result, &result);
        return status != XXEMUL_STATUS_OK || result.kind == XXEMUL_DOTNET_VALUE_VOID ? status : net_push(vm, frame, result);
    }
    if (!instance && receiver_id && vm->bcl_calls && !method->info.is_executable && !method->local_count && !method->clause_count &&
        vm->code_cache[target].intrinsic == 1) {
        unsigned service = vm->code_cache[target].bcl_binding >> 24;
        if (service && ((service == XXEMUL_DOTNET_STRING_LENGTH && count == 1) ||
                        (service == XXEMUL_DOTNET_STRING_CHAR && count == 2 && method->signature.parameters[0].element_type == 8)))
            operation->operand = token | ((uint64_t)receiver_id << 32) | ((uint64_t)service << 48);
    }
    if (!instance && !frame->instance && vm->code_cache[target].small_frame) {
        const net_code_cache *caller = &vm->code_cache[caller_method];
        const net_code_cache *callee = &vm->code_cache[target];
        if (caller->operations && net_sequence_edge(caller, operation, vm->program->methods[caller_method].info.code_size)) {
            if (opcode == 0x28 || (target == operation->binding.method && opcode == 0x6f &&
                                  ((method->info.flags & 0x20) || !(method->info.flags & 0x40)))) {
                unsigned fast_opcode = callee->scalar_leaf ? NET_FAST_STATIC_LEAF_CALL :
                                       callee->leaf_access ? NET_FAST_ACCESSOR_CALL : NET_FAST_DIRECT_FRAME_CALL;
                const net_scalar_leaf *leaf = callee->scalar_leaf;
                if (opcode == 0x28 && !method->signature.has_this && callee->small_frame == 3 && leaf &&
                    !leaf->field && leaf->steps == 4 && leaf->count == 1 && leaf->operations[0].opcode == 0x58 &&
                    leaf->operations[0].left == 0 && leaf->operations[0].right == 1) {
                    fast_opcode = NET_FAST_STATIC_I4_ADD;
                    operation->operand = token | ((uint64_t)method->info.max_stack << 32);
                }
                net_set_fast_opcode(operation, fast_opcode);
            } else if (opcode == 0x6f && method->info.is_defined) net_set_fast_opcode(operation, NET_FAST_VIRTUAL_FRAME_CALL);
        }
    }
    return result.kind == XXEMUL_DOTNET_VALUE_VOID ? XXEMUL_STATUS_OK : net_push(vm, frame, result);
}

static inline xxemul_status net_start_call(xxemul_dotnet_vm *vm, net_frame *frame, net_operation *operation,
                                   size_t target, const xxemul_dotnet_value *arguments, size_t count, int receiver_checked,
                                   net_closed_method *instance)
{
    xxemul_dotnet_value result = {0, XXEMUL_DOTNET_VALUE_VOID};
    size_t previous_caller = vm->callback_caller;
    xxemul_status status;
    frame->location.pc = vm->result->pc;
    frame->call_target = target;
    vm->callback_caller = frame->location.method_index;
    status = instance ? net_enter_closed_call(vm, instance, arguments, count, &result, receiver_checked) :
                        net_enter_call(vm, target, arguments, count, &result, receiver_checked);
    if (status == NET_FRAME_ENTERED) {
        vm->frame->callback_restore = previous_caller;
        return status;
    }
    vm->callback_caller = previous_caller;
    return net_finish_call(vm, frame, operation, status, result);
}

static xxemul_status net_call(xxemul_dotnet_vm *vm, net_frame *frame, net_operation *operation)
{
    uint32_t opcode = net_opcode(operation), token = (uint32_t)operation->operand;
    size_t target = operation->binding.method, count, begin;
    const xxemul_dotnet_method *method;
    net_closed_method *instance = NULL;
    xxemul_status status;
    size_t caller_method = vm->result->method_index;
    uint32_t caller_pc = vm->result->pc;
    uint16_t receiver_id = 0;
    int receiver_checked = 0;
    uint32_t constrained = frame->constrained_token;
    frame->constrained_token = 0;
    frame->call_delegate = 0;
    frame->call_receiver_id = 0;
    frame->call_instance = NULL;
    if (target == SIZE_MAX) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved method token 0x%08x", token);
    method = &vm->program->methods[target];
    if ((token >> 24) == 43 || (method->owner_token >> 24) == 27 || frame->instance) {
        status = net_bind_generic_call(vm, net_frame_context(frame), token, &target, &instance);
        if (status != XXEMUL_STATUS_OK) return status;
        if (instance) method = &instance->method;
        frame->call_instance = instance;
    }
    count = method->signature.parameter_count + (method->signature.has_this ? 1u : 0u);
    if (instance && instance->context.method_count == 1 && !count &&
        !strcmp(method->info.name, "CreateInstance") && !strcmp(method->info.type_name, "System.Activator") &&
        xxemul_dotnet_is_core_assembly(method->info.assembly_name)) {
        xxemul_dotnet_value created;
        status = net_new_generic_argument(vm, instance->context.method_arguments, &created);
        if (status != XXEMUL_STATUS_OK) return status;
        vm->result->method_index = caller_method;
        vm->result->pc = caller_pc;
        return net_push(vm, frame, created);
    }
    if (opcode == 0x28 && !instance && vm->code_cache[target].small_frame && !method->signature.has_this) {
        if (frame->count < count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
        frame->call_begin = frame->count - count;
        return net_start_call(vm, frame, operation, target, frame->stack + frame->call_begin, count, 0, NULL);
    }
    if (opcode == 0x28 && count == 2 && !method->signature.has_this && (method->owner_token >> 24) == 1 &&
        !strcmp(method->info.type_name, "System.Delegate") &&
        (!strcmp(method->info.name, "Combine") || !strcmp(method->info.name, "Remove")) &&
        !strcmp(method->info.signature, "(System.Delegate,System.Delegate)System.Delegate"))
        return net_delegate_combine_remove(vm, frame, !strcmp(method->info.name, "Remove"));
    if (opcode == 0x28 && count == 2 && !method->signature.has_this && (method->owner_token >> 24) == 1 &&
        (!strcmp(method->info.type_name, "System.Delegate") || !strcmp(method->info.type_name, "System.MulticastDelegate")) &&
        (!strcmp(method->info.name, "op_Equality") || !strcmp(method->info.name, "op_Inequality"))) {
        xxemul_dotnet_value left, right;
        if ((status = net_pop(vm, frame, &right)) != XXEMUL_STATUS_OK ||
            (status = net_pop(vm, frame, &left)) != XXEMUL_STATUS_OK) return status;
        if (left.kind != XXEMUL_DOTNET_VALUE_OBJECT || right.kind != XXEMUL_DOTNET_VALUE_OBJECT)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "delegate operation requires two references");
        return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_I4,
            (uint32_t)(xxemul_dotnet_vm_delegates_equal(vm, (uint32_t)left.bits, (uint32_t)right.bits) !=
                       !strcmp(method->info.name, "op_Inequality"))));
    }
    if (opcode == 0x73 && count == 3 && method->signature.has_this &&
        !strcmp(method->info.type_name, "System.String") && !strcmp(method->info.name, ".ctor") &&
        !strcmp(method->info.signature, "(System.Char,System.Int32)System.Void") &&
        xxemul_dotnet_is_core_assembly(method->info.assembly_name))
        return net_repeat_char(vm, frame, &vm->program->methods[target]);
    if (opcode == 0x73 && method->signature.has_this &&
        !strcmp(method->info.type_name, "System.String") && !strcmp(method->info.name, ".ctor") &&
        xxemul_dotnet_is_core_assembly(method->info.assembly_name) &&
        ((count == 2 && !strcmp(method->info.signature, "(System.Char[])System.Void")) ||
         (count == 4 && !strcmp(method->info.signature, "(System.Char[],System.Int32,System.Int32)System.Void"))))
        return net_create_string_chars(vm, frame, &vm->program->methods[target], count - 1);
    if (opcode == 0x28 && instance && instance->context.method_count == 1 &&
        !method->signature.has_this && xxemul_dotnet_is_core_assembly(method->info.assembly_name)) {
        const xxemul_dotnet_type *type = instance->context.method_arguments;
        if (count == 2 && !strcmp(method->info.type_name, "System.Array") && !strcmp(method->info.name, "Resize") &&
            method->signature.parameters[0].element_type == 16 && method->signature.parameters[1].element_type == 8 &&
            method->signature.return_type.element_type == 1) {
            if (frame->count < count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
            frame->count -= count;
            return net_resize_array(vm, &vm->program->methods[target], type, frame->stack + frame->count);
        }
        if (count == 3 && !strcmp(method->info.type_name, "System.Threading.Interlocked") &&
            !strcmp(method->info.name, "CompareExchange") && net_type_kind(type) == XXEMUL_DOTNET_VALUE_OBJECT &&
            method->signature.parameters[0].element_type == 16 &&
            !strcmp(method->signature.parameters[1].name, type->name) &&
            !strcmp(method->signature.parameters[2].name, type->name) &&
            !strcmp(method->signature.return_type.name, type->name)) {
            xxemul_dotnet_value *arguments, previous, matched = {0};
            if (frame->count < count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
            arguments = frame->stack + frame->count - count;
            status = xxemul_dotnet_vm_read_reference(vm, arguments[0], type->name, &previous);
            if (status == XXEMUL_STATUS_OK) status = net_coerce(vm, type, arguments[2], &matched);
            /* The VM has one managed thread and no callback between read and write. */
            if (status == XXEMUL_STATUS_OK && previous.bits == matched.bits)
                status = xxemul_dotnet_vm_write_reference(vm, arguments[0], arguments[1]);
            if (status != XXEMUL_STATUS_OK) return status;
            frame->count -= count;
            return net_push(vm, frame, previous);
        }
    }
    if (constrained) {
        xxemul_dotnet_type constraint;
        const char *name;
        const xxemul_dotnet_type *type;
        const xxemul_dotnet_value *slot;
        xxemul_dotnet_value *receiver;
        if (!method->signature.has_this || frame->count < count)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid constrained. call stack");
        status = net_close_token(vm, constrained, net_frame_context(frame), &constraint);
        if (status != XXEMUL_STATUS_OK) return status;
        name = constraint.name;
        begin = frame->count - count;
        receiver = &frame->stack[begin];
        slot = net_managed_slot(vm, *receiver, &type);
        if (!slot || strcmp(type->name, name) || slot->kind == XXEMUL_DOTNET_VALUE_VOID)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "constrained. requires an initialized %s address", name);
        if (slot->kind == XXEMUL_DOTNET_VALUE_OBJECT) *receiver = *slot;
        else {
            uint32_t reference;
            if ((method->owner_token >> 24) == 1 && !strcmp(name, method->info.type_name) &&
                xxemul_dotnet_primitive_type(name)) {
                if (slot->kind != net_storage_kind(vm, type))
                    return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "primitive method requires an initialized %s address", name);
                *receiver = *slot;
                frame->call_begin = begin;
                return net_start_call(vm, frame, operation, target, receiver, count, 1, instance);
            }
            if (slot->kind == NET_VALUE_STRUCT) {
                net_object unboxed = {.type_name = type->name, .type_id = net_stable_type_id(vm, type->name)};
                size_t implementation = target;
                net_closed_method *closed = instance;
                if (instance || net_type_has_generic_dispatch(vm, type->name))
                    status = net_generic_virtual_target(vm, &unboxed, target, &implementation, &closed);
                else status = net_virtual_call_target(vm, &unboxed, target, &implementation);
                if (status != XXEMUL_STATUS_OK) return status;
                if (net_method_owner(vm, implementation) && net_method_owner(vm, implementation)->is_value_type) {
                    frame->call_begin = begin;
                    return net_start_call(vm, frame, operation, implementation, receiver, count, 0, closed);
                }
            }
            status = xxemul_dotnet_vm_box(vm, name, *slot, &reference);
            if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
            if (!reference && net_nullable(type)) {
                unsigned object_slot = net_object_slot(method);
                xxemul_dotnet_value result = net_value(XXEMUL_DOTNET_VALUE_I4, 0);
                /* The empty nullable still overrides these calls on its managed address. */
                if (object_slot == XXEMUL_DOTNET_OBJECT_TOSTRING) {
                    status = xxemul_dotnet_vm_new_string(vm, "", 0, &reference);
                    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
                    result = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
                } else if (object_slot == XXEMUL_DOTNET_OBJECT_EQUALS) {
                    xxemul_dotnet_value other = frame->stack[begin + 1];
                    if (other.kind != XXEMUL_DOTNET_VALUE_OBJECT) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "object comparison argument required");
                    if (other.bits && !net_object_at(vm, other.bits))
                        return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "invalid object comparison handle");
                    result.bits = !other.bits;
                }
                if (object_slot) {
                    frame->count = begin;
                    return net_push(vm, frame, result);
                }
            }
            *receiver = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
        }
    }
    if ((method->owner_token >> 24) == 27) {
        const char *suffix = net_array_suffix(method->info.type_name);
        if (suffix && suffix[1] != ']') {
            unsigned rank = suffix[1] == '*' ? 1u : (unsigned)strlen(suffix) - 1u;
            if (strchr(method->info.type_name, '!')) {
                /* T[,] of a generic method or type */
                xxemul_dotnet_method closed = *method;
                xxemul_dotnet_type array_type;
                status = net_close_token(vm, method->owner_token, net_frame_context(frame), &array_type);
                if (status != XXEMUL_STATUS_OK) return status;
                closed.info.type_name = array_type.name;
                suffix = net_array_suffix(array_type.name);
                if (!suffix) return XXEMUL_STATUS_DECODE_ERROR;
                return net_rectangular_array_call(vm, frame, &closed, suffix, rank, count, opcode);
            }
            return net_rectangular_array_call(vm, frame, method, suffix, rank, count, opcode);
        }
    }
    if (method->signature.has_this && (method->owner_token >> 24) == 1 && !strcmp(method->info.type_name, "System.Array") &&
        opcode != 0x73 && frame->count >= count &&
        (!strcmp(method->info.name, "get_Length") || !strcmp(method->info.name, "get_LongLength") || !strcmp(method->info.name, "get_Rank") ||
         !strcmp(method->info.name, "GetLength") || !strcmp(method->info.name, "GetLongLength") ||
         !strcmp(method->info.name, "GetLowerBound") || !strcmp(method->info.name, "GetUpperBound")))
        return net_array_query(vm, frame, &vm->program->methods[target], count);
    if (opcode == 0x73) {
        xxemul_dotnet_value small_arguments[8];
        xxemul_dotnet_value *arguments;
        uint32_t reference;
        size_t bytes;
        const xxemul_dotnet_class *type = instance && instance->context.owner ?
            net_class_token(vm->program, instance->context.owner->type.token) : net_method_owner(vm, target);
        int value_type = instance && instance->context.owner ? net_type_kind(&instance->context.owner->type) == NET_VALUE_STRUCT :
                         type && type->is_value_type;
        if (strcmp(method->info.name, ".ctor") || !method->signature.has_this || method->signature.return_type.element_type != 1)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "newobj requires an instance constructor");
        if (!count || frame->count < count - 1) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "constructor argument stack underflow");
        if (count == 3 && net_is_delegate(vm, target)) return net_new_delegate(vm, frame, method);
        if (count > SIZE_MAX / sizeof(*arguments)) return net_frame_limit(vm, "constructor arguments exceed frame budget");
        bytes = count * sizeof(*arguments);
        if (bytes > vm->config.max_frame_bytes - vm->frame_bytes) return net_frame_limit(vm, "constructor arguments exceed frame budget");
        if ((status = net_initialize_type(vm, method->owner_token, 0, instance ? instance->context.owner : NULL)) != XXEMUL_STATUS_OK)
            return status;
        {
            const char *parent = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
            if ((type && ((type->is_generic && !instance) || (type->flags & (0x20 | 0x80)))) ||
                (value_type && type && (type->flags & 0x18) == 0x10) || (parent && !strcmp(parent, "System.Enum")))
                return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "abstract/interface/generic/value-type construction unsupported");
        }
        status = net_add_object(vm, method->info.type_name, value_type ? 3u : 0u, &reference);
        if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
        arguments = bytes <= sizeof(small_arguments) ? small_arguments : (xxemul_dotnet_value *)malloc(bytes);
        if (!arguments) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        vm->frame_bytes += bytes;
        if (value_type) {
            net_object *object = net_object_at(vm, reference);
            object->boxed = net_value(NET_VALUE_STRUCT, 0);
            status = net_address_box(vm, object, &arguments[0]);
            if (status != XXEMUL_STATUS_OK) {
                vm->frame_bytes -= bytes;
                if (arguments != small_arguments) free(arguments);
                return status;
            }
        } else arguments[0] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
        begin = frame->count - (count - 1);
        if (count > 1) memcpy(arguments + 1, frame->stack + begin, (count - 1) * sizeof(*arguments));
        frame->call_begin = begin;
        frame->call_new_object = reference;
        frame->call_argument_bytes = bytes;
        status = net_start_call(vm, frame, operation, target, arguments, count, 0, instance);
        if (arguments != small_arguments) free(arguments);
        return status;
    }
    if (frame->count < count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
    begin = frame->count - count;
    if (opcode == 0x28 && method->signature.has_this &&
        (frame->stack[begin].kind == XXEMUL_DOTNET_VALUE_BYREF || frame->stack[begin].kind == XXEMUL_DOTNET_VALUE_NATIVE) &&
        (method->owner_token >> 24) == 1 && xxemul_dotnet_primitive_type(method->info.type_name)) {
        /* Pass a scalar snapshot to the BCL after checking the address and its type. */
        if (frame->stack[begin].kind == XXEMUL_DOTNET_VALUE_NATIVE) {
            status = net_pointer_receiver(vm, xxemul_dotnet_primitive_type(method->info.type_name), frame->stack + begin);
            if (status != XXEMUL_STATUS_OK) return status;
        } else {
            const xxemul_dotnet_type *type;
            const xxemul_dotnet_value *slot = net_managed_slot(vm, frame->stack[begin], &type);
            if (!slot || strcmp(type->name, method->info.type_name) || slot->kind != net_storage_kind(vm, type))
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "primitive method requires an initialized %s address", method->info.type_name);
            frame->stack[begin] = *slot;
        }
        frame->call_begin = begin;
        return net_start_call(vm, frame, operation, target, frame->stack + begin, count, 1, instance);
    }
    if (instance && instance->context.method_count == 1 && count == 1 &&
        !strcmp(method->info.type_name, "Microsoft.FSharp.Collections.ArrayModule") && !strcmp(method->info.name, "ZeroCreate")) {
        const char *element_name = instance->context.method_arguments[0].name;
        uint32_t reference = 0;
        int64_t length;
        if (frame->stack[begin].kind != XXEMUL_DOTNET_VALUE_I4 && frame->stack[begin].kind != XXEMUL_DOTNET_VALUE_NATIVE)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "Array.zeroCreate length must be an integer");
        length = (int32_t)frame->stack[begin].bits;
        if (length < 0) return net_managed_fail(vm, "System.OverflowException");
        status = xxemul_dotnet_vm_new_array(vm, element_name, (size_t)length, &reference);
        if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
        frame->count = begin;
        vm->result->method_index = caller_method;
        vm->result->pc = caller_pc;
        return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
    }
    if (opcode == 0x6f || (method->signature.has_this && !strcmp(method->info.name, "Invoke") && net_is_delegate(vm, target))) {
        net_object *object;
        net_code_cache *callee = instance ? &instance->cache : &vm->code_cache[target];
        if (!method->signature.has_this) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "callvirt requires instance method");
        if ((status = net_require_object(vm, frame->stack[begin], &object)) != XXEMUL_STATUS_OK) return status;
        if (!callee->receiver_id) callee->receiver_id = net_stable_type_id(vm, method->info.type_name);
        if (object->type_id && object->type_id == callee->receiver_id) receiver_checked = 1;
        else if ((status = net_require_assignable(vm, object, method->info.type_name, callee->receiver_id)) != XXEMUL_STATUS_OK) return status;
        if (object->kind == NET_OBJECT_DELEGATE && !strcmp(method->info.name, "Invoke") && net_is_delegate(vm, target)) {
            xxemul_dotnet_value result = {0, XXEMUL_DOTNET_VALUE_VOID};
            frame->location.pc = caller_pc;
            frame->call_begin = begin;
            frame->call_delegate = 1;
            frame->call_list_reference = (uint32_t)frame->stack[begin].bits;
            frame->call_list_index = 0;
            status = net_call_delegate_list(vm, frame, method, &result);
            return status == NET_FRAME_ENTERED ? status : net_finish_call(vm, frame, operation, status, result);
        }
        if (instance || object->generic_dispatch)
            status = net_generic_virtual_target(vm, object, target, &target, &instance);
        else status = net_virtual_call_target(vm, object, target, &target);
        if (status != XXEMUL_STATUS_OK) return status;
        if (object->kind == 3 && object->boxed.kind == NET_VALUE_STRUCT) {
            const xxemul_dotnet_class *owner = net_method_owner(vm, target);
            if (owner && owner->is_value_type) {
                status = net_address_box(vm, object, &frame->stack[begin]);
                if (status != XXEMUL_STATUS_OK) return status;
            }
        }
        if (target == operation->binding.method && object->kind == 1) receiver_id = object->type_id;
        /* A hit proves that repeating this check cannot call an external
         * assignability provider. Misses still run in the callee. */
        if (!receiver_checked || target != operation->binding.method)
            receiver_checked = net_cached_relation(vm, object->type_id, vm->code_cache[target].receiver_id) == 1;
    }
    frame->call_begin = begin;
    frame->call_receiver_id = receiver_id;
    return net_start_call(vm, frame, operation, target, frame->stack + begin, count, receiver_checked, instance);
}

static int net_inside(uint32_t pc, uint32_t at, uint32_t size)
{
    return pc >= at && (uint64_t)pc - at < size;
}
static int net_same_try(const xxemul_dotnet_exception_clause *a, const xxemul_dotnet_exception_clause *b)
{
    return a->try_offset == b->try_offset && a->try_length == b->try_length;
}
/* A finally/fault protects sibling catch handlers as well as its try. C#
 * generally emits nested regions, but the membership rule is explicit here. */
static int net_protected(const xxemul_dotnet_method *method, size_t index, uint32_t pc)
{
    const xxemul_dotnet_exception_clause *clause = &method->clauses[index];
    size_t i;
    if (net_inside(pc, clause->try_offset, clause->try_length)) return 1;
    for (i = 0; i < method->clause_count; ++i) {
        const xxemul_dotnet_exception_clause *other = &method->clauses[i];
        if ((other->flags == 0 || other->flags == 1) && net_same_try(clause, other) && net_inside(pc, other->handler_offset, other->handler_length)) return 1;
    }
    return 0;
}
static int net_finally_before(const xxemul_dotnet_method *method, size_t a, size_t b)
{
    const xxemul_dotnet_exception_clause *x = &method->clauses[a], *y = &method->clauses[b];
    if (x->try_length != y->try_length) return x->try_length < y->try_length;
    if (x->try_offset != y->try_offset) return x->try_offset > y->try_offset;
    return a < b;
}
static int net_filter_contains_handler(const xxemul_dotnet_method *method, const net_frame *frame,
                                       const xxemul_dotnet_exception_clause *clause)
{
    const xxemul_dotnet_exception_clause *filter;
    if (!frame->filter_clause) return 1;
    filter = &method->clauses[frame->filter_clause - 1];
    return clause->handler_offset >= filter->class_token_or_filter_offset &&
           (uint64_t)clause->handler_offset + clause->handler_length <= filter->handler_offset;
}

static size_t net_next_finally(const xxemul_dotnet_method *method, const net_frame *frame, const net_transfer *transfer)
{
    size_t i, selected = SIZE_MAX;
    for (i = 0; i < method->clause_count; ++i) {
        const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
        if (clause->flags != 2 && !(transfer->exceptional && clause->flags == 4)) continue;
        if (!net_filter_contains_handler(method, frame, clause)) continue;
        if (!net_protected(method, i, transfer->origin) || (transfer->target != UINT32_MAX && net_protected(method, i, transfer->target))) continue;
        if (net_inside(transfer->origin, clause->handler_offset, clause->handler_length)) continue;
        if (transfer->previous_finally != SIZE_MAX && !net_finally_before(method, transfer->previous_finally, i)) continue;
        if (selected == SIZE_MAX || net_finally_before(method, i, selected)) selected = i;
    }
    return selected;
}
static void net_clear_exception_result(xxemul_dotnet_vm *vm)
{
    if (vm->exception_reference) vm->exception_path = (net_exception_path){0};
    vm->exception_reference = 0;
    vm->result->status = XXEMUL_STATUS_OK;
    vm->result->diagnostic[0] = 0;
}
/* Continue one pending leave/exception transfer. It executes every exited
 * finally/fault exactly once before entering the selected catch or target. */
static xxemul_status net_continue_transfer(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_frame *frame, uint32_t *next)
{
    net_transfer *transfer;
    size_t finalizer;
    if (!frame->transfer_count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "endfinally has no active unwind");
    transfer = &frame->transfers[frame->transfer_count - 1];
    finalizer = transfer->previous_finally != SIZE_MAX && vm->code_cache[frame->location.method_index].finalizer_count == 1
                    ? SIZE_MAX : net_next_finally(method, frame, transfer);
    frame->count = 0;
    if (finalizer != SIZE_MAX) {
        transfer->active_finally = finalizer;
        transfer->previous_finally = finalizer;
        *next = method->clauses[finalizer].handler_offset;
        net_clear_exception_result(vm);
        return XXEMUL_STATUS_OK;
    }
    --frame->transfer_count;
    if (!transfer->exceptional) {
        *next = transfer->target;
        return XXEMUL_STATUS_OK;
    }
    if (transfer->catch_clause != SIZE_MAX) {
        frame->caught[transfer->catch_clause] = transfer->exception;
        *next = method->clauses[transfer->catch_clause].handler_offset;
        net_clear_exception_result(vm);
        return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, transfer->exception));
    }
    vm->exception_reference = transfer->exception;
    vm->exception_path = transfer->path;
    return XXEMUL_STATUS_ADDRESS_FAULT;
}
static xxemul_status net_begin_transfer(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_frame *frame, uint32_t origin, uint32_t target, size_t catch_clause,
                                        uint32_t exception, uint32_t *next)
{
    net_transfer *transfer;
    /* A new exception abandoning an active finally replaces that unwind.
     * A nested catch inside the handler keeps the outer continuation alive. */
    while (frame->transfer_count) {
        const net_transfer *old = &frame->transfers[frame->transfer_count - 1];
        if (old->active_finally != SIZE_MAX && target != UINT32_MAX) {
            const xxemul_dotnet_exception_clause *active = &method->clauses[old->active_finally];
            if (net_inside(target, active->handler_offset, active->handler_length)) break;
        }
        --frame->transfer_count;
    }
    if (frame->transfer_count >= frame->transfer_capacity) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "exception continuation limit reached");
    transfer = &frame->transfers[frame->transfer_count++];
    transfer->origin = origin;
    transfer->target = target;
    transfer->exception = exception;
    transfer->catch_clause = catch_clause;
    transfer->exceptional = exception != 0;
    transfer->active_finally = transfer->previous_finally = SIZE_MAX;
    if (exception) transfer->path = vm->exception_path;
    return net_continue_transfer(vm, method, frame, next);
}

static xxemul_status net_run_filter(xxemul_dotnet_vm *, net_frame *, size_t, int *);

static xxemul_status net_search_frame(xxemul_dotnet_vm *vm, net_frame *frame, uint32_t pc, size_t *selected)
{
    net_object *exception = net_object_at(vm, vm->exception_reference);
    const xxemul_dotnet_method *method = net_frame_method(vm, frame);
    int has_filters = vm->code_cache[frame->location.method_index].filter_count != 0;
    size_t previous = SIZE_MAX, i;
    if (!exception) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid pending exception object");
    for (;;) {
        *selected = SIZE_MAX;
        for (i = 0; i < method->clause_count; ++i) {
            const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
            if (clause->flags > 1 || !net_inside(pc, clause->try_offset, clause->try_length) ||
                !net_filter_contains_handler(method, frame, clause) ||
                (previous != SIZE_MAX && !net_finally_before(method, previous, i)) ||
                (*selected != SIZE_MAX && !net_finally_before(method, i, *selected))) continue;
            if (!has_filters) {
                const char *name = xxemul_dotnet_type_name(vm->program, clause->class_token_or_filter_offset);
                int match = net_object_assignable(vm, exception, name, net_stable_type_id(vm, name));
                if (match < 0) {
                    net_clear_exception_result(vm);
                    return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown exception type relationship: %s -> %s", exception->type_name, name);
                }
                if (!match) continue;
            }
            *selected = i;
        }
        if (!has_filters || *selected == SIZE_MAX) return XXEMUL_STATUS_OK;
        {
            const xxemul_dotnet_exception_clause *clause = &method->clauses[*selected];
            int match;
            if (clause->flags == 1) {
                xxemul_status status = net_run_filter(vm, frame, *selected, &match);
                if (status != XXEMUL_STATUS_OK) return status;
            } else {
                const char *name = xxemul_dotnet_type_name(vm->program, clause->class_token_or_filter_offset);
                match = net_object_assignable(vm, exception, name, net_stable_type_id(vm, name));
                if (match < 0) {
                    net_clear_exception_result(vm);
                    return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown exception type relationship: %s -> %s", exception->type_name, name);
                }
            }
            if (match) return XXEMUL_STATUS_OK;
        }
        previous = *selected;
    }
}

static xxemul_status net_dispatch_exception(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_frame *frame, uint32_t pc, uint32_t *next)
{
    size_t selected = SIZE_MAX;
    if (!vm->exception_path.searched) {
        net_frame *search = frame;
        uint32_t origin = pc;
        for (; search && search != vm->exception_boundary; search = search->caller) {
            size_t handler;
            xxemul_status status;
            net_record_trace(vm, search->location.method_index, 0, search->depth);
            status = net_search_frame(vm, search, origin, &handler);
            if (status != XXEMUL_STATUS_OK) return status;
            if (handler != SIZE_MAX) {
                vm->exception_path.handler = search;
                vm->exception_path.clause = handler;
                break;
            }
            if (search->caller) origin = search->caller->location.pc;
        }
        vm->exception_path.searched = 1;
    }
    if (vm->exception_path.handler == frame) selected = vm->exception_path.clause;
    return net_begin_transfer(vm, method, frame, pc, selected == SIZE_MAX ? UINT32_MAX : method->clauses[selected].handler_offset, selected, vm->exception_reference,
                              next);
}

static int net_in_filter(const xxemul_dotnet_exception_clause *clause, uint32_t pc)
{
    return clause->flags == 1 && pc >= clause->class_token_or_filter_offset && pc < clause->handler_offset;
}

static xxemul_status net_eh_branch(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, uint32_t origin, uint32_t target, int leave, size_t stack_count)
{
    size_t i;
    for (i = 0; i < method->clause_count; ++i) {
        const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
        int from_try = net_inside(origin, clause->try_offset, clause->try_length), to_try = net_inside(target, clause->try_offset, clause->try_length);
        int from_handler = net_inside(origin, clause->handler_offset, clause->handler_length),
            to_handler = net_inside(target, clause->handler_offset, clause->handler_length);
        /* A compiler may branch to a try's first instruction, including a
         * leave from an adjacent catch. Its entry stack must be empty. Jumps
         * into the protected interior or directly into handlers stay invalid. */
        if (net_in_filter(clause, origin) != net_in_filter(clause, target) ||
            (!from_try && to_try && (target != clause->try_offset || (!leave && stack_count))) || (!from_handler && to_handler) ||
            (!leave && ((from_try && !to_try) || from_handler != to_handler)) || (leave && from_handler && !to_handler && (clause->flags == 2 || clause->flags == 4)))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "branch crosses an exception region without valid leave");
    }
    return XXEMUL_STATUS_OK;
}
static xxemul_status net_eh_fallthrough(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, uint32_t origin, uint32_t target, size_t stack_count)
{
    size_t i;
    for (i = 0; i < method->clause_count; ++i) {
        const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
        int from_handler = net_inside(origin, clause->handler_offset, clause->handler_length);
        int to_handler = net_inside(target, clause->handler_offset, clause->handler_length);
        if (from_handler != to_handler || net_in_filter(clause, origin) != net_in_filter(clause, target) ||
            (!net_inside(origin, clause->try_offset, clause->try_length) && net_inside(target, clause->try_offset, clause->try_length) && stack_count) ||
            (net_inside(origin, clause->try_offset, clause->try_length) && !net_inside(target, clause->try_offset, clause->try_length)))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "fallthrough crosses an exception region");
    }
    return XXEMUL_STATUS_OK;
}

/* Resolve pointers to live frame slots and arrays whose addresses were
 * taken before reading or writing their typed values. */
static xxemul_dotnet_value *net_managed_slot(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, const xxemul_dotnet_type **type)
{
    net_frame *frame;
    if (address.kind != XXEMUL_DOTNET_VALUE_BYREF || !address.bits) return NULL;
    if (vm->heap_slot_count && address.bits <= UINTPTR_MAX) {
        const net_heap_slot *slot = net_find_heap_slot(vm, (uintptr_t)address.bits);
        if (slot) {
            *type = slot->type;
            return slot->value;
        }
    }
    for (frame = vm->frame; frame; frame = frame->caller) {
        const xxemul_dotnet_method *method = net_frame_method(vm, frame);
        uint64_t base = (uint64_t)(uintptr_t)frame->arguments;
        uint64_t offset = address.bits - base;
        size_t index;
        if (offset >= (frame->location.argument_count + method->local_count) * sizeof(*frame->arguments) ||
            offset % sizeof(*frame->arguments)) continue;
        index = (size_t)(offset / sizeof(*frame->arguments));
        if (index < frame->location.argument_count) {
            if (method->signature.has_this && index == 0) return NULL;
            *type = &method->signature.parameters[index - (method->signature.has_this ? 1u : 0u)];
            return &frame->arguments[index];
        }
        index -= frame->location.argument_count;
        *type = &method->locals[index];
        return &frame->locals[index];
    }
    {
        uint64_t offset = address.bits - (uint64_t)(uintptr_t)vm->static_fields;
        if (offset < vm->program->field_count * sizeof(*vm->static_fields) && !(offset % sizeof(*vm->static_fields))) {
            size_t i = (size_t)(offset / sizeof(*vm->static_fields));
            if (!(vm->program->fields[i].flags & 0x10)) return NULL;
            *type = &vm->program->fields[i].type;
            return &vm->static_fields[i];
        }
    }
    if (vm->closed_type_count) {
        size_t i;
        for (i = 0; i < sizeof(vm->closed_types) / sizeof(*vm->closed_types); ++i) {
            net_closed_type *owner;
            for (owner = vm->closed_types[i]; owner; owner = owner->next) {
                net_closed_field *field;
                for (field = owner->fields; field; field = field->next)
                    if ((field->definition->flags & 0x10) && address.bits == (uint64_t)(uintptr_t)&field->value) {
                        *type = &field->type;
                        return &field->value;
                    }
            }
        }
    }
    return NULL;
}

xxemul_status xxemul_dotnet_vm_write_reference(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, xxemul_dotnet_value value)
{
    const xxemul_dotnet_type *type;
    xxemul_dotnet_value *slot = net_managed_slot(vm, address, &type);
    if (!slot) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid managed output address");
    return net_store_typed(vm, type, 0, value, slot);
}

xxemul_status xxemul_dotnet_vm_read_reference(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, const char *type_name,
                                              xxemul_dotnet_value *value)
{
    const xxemul_dotnet_type *type;
    const xxemul_dotnet_value *slot = net_managed_slot(vm, address, &type);
    if (!slot || strcmp(type->name, type_name) || slot->kind != net_storage_kind(vm, type))
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid managed address for %s", type_name);
    *value = *slot;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_struct_field(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *owner, xxemul_dotnet_value *receiver,
                                          const xxemul_dotnet_type *type, size_t index, int store, xxemul_dotnet_value *value)
{
    net_object *object;
    net_property *property;
    xxemul_dotnet_value *slot = receiver;
    if (receiver->kind == XXEMUL_DOTNET_VALUE_BYREF) {
        const xxemul_dotnet_type *actual;
        slot = net_managed_slot(vm, *receiver, &actual);
        if (!slot || strcmp(actual->name, owner->name))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid value type address for %s", owner->name);
    } else if (receiver->kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        object = net_object_at(vm, receiver->bits);
        if (!object || object->kind != 3 || strcmp(object->type_name, owner->name))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid boxed receiver for %s", owner->name);
        slot = &object->boxed;
    }
    if (slot->kind != NET_VALUE_STRUCT || index > 1024)
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid value type field for %s", owner->name);
    /* Decimal has four private scalar fields. Inline them so a by-value
     * copy during a native callback needs only one managed allocation. */
    if (index < 4 && type->element_type == 9 && !strcmp(owner->name, "System.Decimal")) {
        if (store) {
            xxemul_status status;
            if (value->kind != XXEMUL_DOTNET_VALUE_I4) return XXEMUL_STATUS_DECODE_ERROR;
            status = net_materialize_struct(vm, owner, slot, &object);
            if (status != XXEMUL_STATUS_OK) return status;
            object->decimal_fields[index] = (uint32_t)value->bits;
        } else {
            object = net_struct_at(vm, *slot, owner);
            if (!object && slot->bits) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid Decimal storage");
            *value = net_value(XXEMUL_DOTNET_VALUE_I4, object ? object->decimal_fields[index] : 0u);
        }
        return XXEMUL_STATUS_OK;
    }
    index = SIZE_MAX - index;
    if (store) {
        xxemul_status status = net_materialize_struct(vm, owner, slot, &object);
        if (status != XXEMUL_STATUS_OK) return status;
        property = net_get_property(object, index);
        if (!property) property = net_new_property(vm, object, index, type);
        if (!property) return net_allocation_failure(vm, vm->allocation_status);
        return net_store_typed(vm, type, 0, *value, &property->value);
    }
    object = net_struct_at(vm, *slot, owner);
    if (!object && slot->bits) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid value type storage for %s", owner->name);
    property = net_get_property(object, index);
    *value = property ? property->value : xxemul_dotnet_vm_default_value(vm, type);
    return XXEMUL_STATUS_OK;
}

typedef struct net_mark_state {
    xxemul_dotnet_vm *vm;
    net_object *pending;
} net_mark_state;

static void net_mark_object(net_mark_state *state, net_object *object)
{
    if (object && !object->marked) {
        object->marked = 1;
        object->mark_next = state->pending;
        state->pending = object;
    }
}

static void net_mark_reference(void *context, uint32_t reference)
{
    net_mark_state *state = context;
    net_mark_object(state, net_object_at(state->vm, reference));
}

static void net_mark_value(net_mark_state *state, xxemul_dotnet_value value)
{
    if (value.kind == XXEMUL_DOTNET_VALUE_OBJECT || value.kind == NET_VALUE_STRUCT)
        net_mark_object(state, net_object_at(state->vm, value.bits));
    else if (value.kind == XXEMUL_DOTNET_VALUE_BYREF && value.bits && value.bits <= UINTPTR_MAX) {
        const net_heap_slot *slot = net_find_heap_slot(state->vm, (uintptr_t)value.bits);
        if (slot) net_mark_object(state, slot->owner);
    }
}

static int net_is_marked(void *context, uint32_t reference)
{
    const net_mark_state *state = context;
    const net_object *object = net_object_at(state->vm, reference);
    return object && object->marked;
}

void xxemul_dotnet_vm_collect_heap(xxemul_dotnet_vm *vm, xxemul_dotnet_heap_roots roots, xxemul_dotnet_heap_records records)
{
    const char *stress = roots ? getenv("XXEMUL_DOTNET_GC_STRESS") : NULL;
    const char *profile = roots ? getenv("XXEMUL_DOTNET_GC_PROFILE") : NULL;
    vm->heap_roots = roots;
    vm->heap_records = records;
    vm->stress_collection = (uint8_t)(stress && !strcmp(stress, "1"));
    vm->collect_at = vm->stress_collection ? 0 : roots ? vm->config.max_heap_bytes / 2 : SIZE_MAX;
    if (profile && !strcmp(profile, "1")) vm->profile_heap = 1;
}

/* Arguments of a native call live in a frame that is not linked yet. */
unsigned xxemul_dotnet_vm_collect_callbacks(xxemul_dotnet_vm *vm, unsigned safe)
{
    unsigned previous = vm->callback_safe;
    vm->callback_safe = safe;
    return previous;
}

void xxemul_dotnet_vm_collect_stress(xxemul_dotnet_vm *vm, unsigned enabled)
{
    vm->collect_stress = enabled;
    if (enabled && vm->heap_roots) vm->collect_at = 0;
}

void xxemul_dotnet_vm_push_root(xxemul_dotnet_vm *vm, xxemul_dotnet_root *root, xxemul_dotnet_value value)
{
    *root = (xxemul_dotnet_root){vm->temporary_roots, value};
    vm->temporary_roots = root;
}

void xxemul_dotnet_vm_pop_root(xxemul_dotnet_vm *vm, const xxemul_dotnet_root *root)
{
    vm->temporary_roots = root->previous;
}

/* Collect only between managed instructions. A native provider can hold
 * borrowed pointers or handles on its own stack: collection stays blocked
 * under it unless it has declared that its state is rooted.
 *
 * Normal collections run at safe points. In stress mode a safe point first
 * pins its live set. Subsequent allocation-time collections also keep all
 * objects created during that instruction and its native callbacks. */
static void net_collect(xxemul_dotnet_vm *vm)
{
    net_mark_state state = {vm, NULL};
    net_frame *frame;
    const net_native_roots *native;
    xxemul_dotnet_root *root;
    net_object *literal;
    size_t i, before = vm->heap_bytes, remaining, interval;
    uint64_t mark_start = vm->profile_heap ? net_profile_time() : 0, sweep_start = 0;
    for (literal = vm->literals; literal; literal = literal->next_literal) net_mark_object(&state, literal);
    if (vm->stress_collection && !vm->stress_snapshot)
        for (i = 0; i < vm->object_count; ++i)
            if (vm->objects[i] && vm->objects[i]->stress_pin) net_mark_object(&state, vm->objects[i]);
    for (i = 0; i < vm->program->field_count; ++i) net_mark_value(&state, vm->static_fields[i]);
    for (i = 0; i < vm->program->type_count; ++i) net_mark_reference(&state, vm->class_exceptions[i]);
    for (i = 0; i < sizeof(vm->closed_types) / sizeof(*vm->closed_types); ++i) {
        net_closed_type *type;
        for (type = vm->closed_types[i]; type; type = type->next) {
            net_closed_field *field;
            net_mark_reference(&state, type->exception);
            for (field = type->fields; field; field = field->next)
                if (field->definition->flags & 0x10) net_mark_value(&state, field->value);
        }
    }
    net_mark_reference(&state, vm->exception_reference);
    net_mark_reference(&state, vm->out_of_memory);
    net_mark_reference(&state, vm->exit_handler);
    net_mark_reference(&state, vm->exit_domain);
    for (root = vm->temporary_roots; root; root = root->previous) net_mark_value(&state, root->value);
    for (frame = vm->frame; frame; frame = frame->caller) {
        const xxemul_dotnet_method *method = net_frame_method(vm, frame);
        const net_pointer_range *range;
        for (range = frame->ranges; range; range = range->next) net_mark_object(&state, range->owner);
        for (i = 0; i < frame->location.argument_count; ++i) net_mark_value(&state, frame->arguments[i]);
        for (i = 0; i < method->local_count; ++i) net_mark_value(&state, frame->locals[i]);
        for (i = 0; i < frame->count; ++i) net_mark_value(&state, frame->stack[i]);
        for (i = 0; i < frame->transfer_count; ++i) net_mark_reference(&state, frame->transfers[i].exception);
        for (i = 0; i < method->clause_count; ++i) net_mark_reference(&state, frame->caught[i]);
        net_mark_reference(&state, frame->call_new_object);
        net_mark_reference(&state, frame->call_list_reference);
    }
    for (native = vm->native_roots; native; native = native->previous)
        for (i = 0; i < native->count; ++i) net_mark_value(&state, native->values[i]);
    vm->heap_roots(vm->config.external_context, vm, net_mark_reference, &state);
trace_reachable:
    do {
        while (state.pending) {
            net_object *object = state.pending;
            net_property *property;
            state.pending = object->mark_next;
            if (object->kind == 1) continue;
            for (property = object->properties; property; property = property->next) net_mark_value(&state, property->value);
            if (object->elements && (object->kind == NET_OBJECT_DELEGATE ||
                net_storage_kind(vm, &object->element_type) == NET_VALUE_STRUCT ||
                net_type_kind(&object->element_type) == XXEMUL_DOTNET_VALUE_OBJECT))
                for (i = 0; i < object->length; ++i) net_mark_value(&state, object->elements[i]);
            if (object->kind == 3 || object->kind == NET_OBJECT_DELEGATE) net_mark_value(&state, object->boxed);
            net_mark_reference(&state, object->inner_exception);
            net_mark_reference(&state, object->exception_link);
            net_mark_reference(&state, object->exception_source);
            net_mark_reference(&state, object->exception_message);
            net_mark_reference(&state, object->exception_parameter);
        }
        vm->heap_records(vm->config.external_context, vm, net_is_marked, net_mark_reference, &state);
    } while (state.pending);
    /* Queue unreachable finalizable objects and retain their fields until
     * the managed finalizers have run. No guest code runs during collection. */
    for (i = 0; i < vm->object_count; ++i) {
        net_object *object = vm->objects[i];
        if (object && !object->marked && object->finalizer) {
            object->pending_finalizer = 1;
            net_mark_object(&state, object);
        }
    }
    if (state.pending) goto trace_reachable;
    if (mark_start) {
        sweep_start = net_profile_time();
        if (sweep_start > mark_start) vm->prof_mark_time += sweep_start - mark_start;
        ++vm->prof_collections;
    }
    vm->heap_records(vm->config.external_context, vm, net_is_marked, NULL, &state);
    memset(vm->type_aliases, 0, sizeof(vm->type_aliases));
    for (i = 0; i < vm->heap_slot_capacity; ++i) {
        net_heap_slot *slot = &vm->heap_slots[i];
        if (slot->owner && !slot->owner->marked) {
            *slot = (net_heap_slot){NULL, &net_deleted_slot, NULL};
            --vm->heap_slot_count;
        }
    }
    for (i = 0; i < vm->object_count; ++i) {
        net_object *object = vm->objects[i];
        if (!object) continue;
        if (object->marked) {
            object->marked = 0;
            if (vm->stress_snapshot) object->stress_pin = 1;
        }
        else {
            net_release_object(vm, object);
            vm->objects[i] = NULL;
        }
    }
    /* The stress mode never reuses a handle, so a stale one cannot pass for
     * a live object, and collects again after the next allocation. */
    if (!vm->collect_stress) {
        while (vm->object_count && !vm->objects[vm->object_count - 1]) --vm->object_count;
        vm->next_object_slot = 0;
        if (vm->stress_collection)
            while (vm->next_object_slot < vm->object_count && vm->objects[vm->next_object_slot]) ++vm->next_object_slot;
    }
    remaining = vm->config.max_heap_bytes - vm->heap_bytes;
    interval = vm->config.max_heap_bytes / 16 + vm->heap_bytes / 4;
    /* A larger heap can amortize rescanning the live roots across more
     * short-lived allocations. Keep the existing cadence on small heaps. */
    if (vm->config.max_heap_bytes >= 1024u * 1024u) interval += vm->config.max_heap_bytes / 16;
    if (interval > remaining / 2) interval = before == vm->heap_bytes ? remaining : remaining / 2;
    vm->collect_at = vm->stress_collection ? 0 : vm->collect_stress ? vm->heap_bytes + 1 : vm->heap_bytes + interval;
    if (vm->bcl_native_bytes) {
        size_t used = *vm->bcl_native_bytes;
        size_t free_bytes = used < vm->bcl_native_limit ? vm->bcl_native_limit - used : 0;
        vm->native_collect_at = used + free_bytes / 2;
    }
    if (sweep_start) vm->prof_sweep_time += net_profile_elapsed(sweep_start);
}

/* Finalizers run cooperatively, outside the marker. Clear the registration
 * first, so that a nested GC cannot run the same finalizer twice. */
static xxemul_status net_run_finalizers(xxemul_dotnet_vm *vm, int shutdown)
{
    size_t i, limit = vm->object_count;
    for (i = 0; i < limit; ++i) {
        net_object *object = vm->objects[i];
        xxemul_dotnet_value receiver, ignored;
        xxemul_dotnet_root root;
        xxemul_status status;
        uint32_t method;
        if (!object || !object->finalizer || (!shutdown && !object->pending_finalizer)) continue;
        method = object->finalizer;
        object->finalizer = object->pending_finalizer = 0;
        receiver = net_value(XXEMUL_DOTNET_VALUE_OBJECT, i + 1);
        xxemul_dotnet_vm_push_root(vm, &root, receiver);
        status = net_execute_context(vm, method - 1u, &receiver, 1, &ignored, 0, NULL);
        xxemul_dotnet_vm_pop_root(vm, &root);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_gc(xxemul_dotnet_vm *vm, const char *name, uint32_t reference)
{
    if (!strcmp(name, "Collect")) {
        uint8_t stress = vm->stress_collection;
        if (!vm->heap_roots) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        vm->stress_collection = 0;
        net_collect(vm);
        vm->stress_collection = stress;
        if (stress) vm->collect_at = 0;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "WaitForPendingFinalizers")) return net_run_finalizers(vm, 0);
    /* The caller's argument stays rooted through the KeepAlive call. */
    if (!strcmp(name, "KeepAlive")) return XXEMUL_STATUS_OK;
    if (!strcmp(name, "SuppressFinalize") || !strcmp(name, "ReRegisterForFinalize")) {
        net_object *object = net_object_at(vm, reference);
        if (!object) return net_managed_fail(vm, "System.ArgumentNullException");
        object->pending_finalizer = 0;
        object->finalizer = name[0] == 'R' ? net_finalizer(vm, object->type_name) : 0;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status net_process_exit(xxemul_dotnet_vm *vm)
{
    if (vm->exit_handler) {
        xxemul_dotnet_value args[2], ignored;
        xxemul_dotnet_root root;
        uint32_t events, handler = vm->exit_handler;
        xxemul_status status = xxemul_dotnet_vm_new_object(vm, "System.EventArgs", &events);
        if (status != XXEMUL_STATUS_OK) return status;
        args[0] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, vm->exit_domain);
        args[1] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, events);
        xxemul_dotnet_vm_push_root(vm, &root, net_value(XXEMUL_DOTNET_VALUE_OBJECT, handler));
        status = xxemul_dotnet_vm_invoke_delegate(vm, handler, args, 2, &ignored);
        xxemul_dotnet_vm_pop_root(vm, &root);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_run_finalizers(vm, 1);
}

#include "xxemul_dotnet_pointers.inc"
#include "xxemul_dotnet_arrays.inc"

/* The size of a value inside .NET, 0 if it is not known. */
static size_t net_size_of(const xxemul_dotnet_vm *vm, const char *name, unsigned *alignment, int depth)
{
    const xxemul_dotnet_program *program = vm->program;
    const xxemul_dotnet_class *type;
    uint8_t kind = xxemul_dotnet_vm_enum_kind(vm, name);
    size_t length = strlen(name), size = 0;
    unsigned pack;
    uint32_t rid;
    if (!kind) kind = xxemul_dotnet_primitive_type(name);
    *alignment = kind ? net_pointer_width(vm, kind) : length && name[length - 1] == '*' ? vm->pointer_size : 0;
    if (*alignment) return *alignment;
    if (!strcmp(name, "System.DateTime") || !strcmp(name, "System.TimeSpan")) return *alignment = 8;
    *alignment = 4;
    if (!strcmp(name, "System.Decimal") || !strcmp(name, "System.Guid")) return 16;
    *alignment = 1;
    type = net_class_named(vm, name);
    if (!type || !type->is_value_type || type->is_generic || depth > 16) return 0;
    pack = type->layout_pack ? type->layout_pack : 8;
    for (rid = type->field_begin; rid < type->field_end; ++rid) {
        const xxemul_dotnet_field *field = program->fields + rid - 1;
        unsigned part;
        size_t width;
        if (field->flags & 0x10) continue;
        width = net_size_of(vm, field->type.element_type == 15 ? "*" : field->type.name, &part, depth + 1);
        if (!width) return 0;
        if (part > pack) part = pack;
        if (part > *alignment) *alignment = part;
        if ((type->flags & 0x18u) == 0x10u) { /* explicit: the fields may overlap */
            if (field->layout_offset + width > size) size = field->layout_offset + width;
        } else size = (size + part - 1) / part * part + width;
    }
    size = (size + *alignment - 1) / *alignment * *alignment;
    if (size < type->layout_size) size = type->layout_size;
    return size ? size : 1;
}

static xxemul_status net_indirect(xxemul_dotnet_vm *vm, net_frame *frame, uint32_t opcode)
{
    xxemul_dotnet_value address, value = {0, XXEMUL_DOTNET_VALUE_VOID}, normalized, *slot;
    const xxemul_dotnet_type *type;
    xxemul_status status;
    int store = opcode >= 0x51;
    int compatible;
    xxemul_dotnet_value_kind alias = XXEMUL_DOTNET_VALUE_VOID, kind, fixed;
    if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
    if ((status = net_pop(vm, frame, &address)) != XXEMUL_STATUS_OK) return status;
    if (address.kind == XXEMUL_DOTNET_VALUE_NATIVE) {
        status = net_pointer_indirect(vm, opcode, address.bits, &value);
        return (store || status != XXEMUL_STATUS_OK) ? status : net_push(vm, frame, value);
    }
    slot = net_managed_slot(vm, address, &type);
    if (!slot) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "indirect operation requires a live argument or local");
    kind = net_storage_kind(vm, type);
    fixed = vm->pointer_size == 4 ? XXEMUL_DOTNET_VALUE_I4 : XXEMUL_DOTNET_VALUE_I8;
    switch (opcode) {
        case 0x46: case 0x47: case 0x52: compatible = type->element_type == 2 || type->element_type == 4 || type->element_type == 5; break;
        case 0x48: case 0x49: case 0x53: compatible = type->element_type == 3 || type->element_type == 6 || type->element_type == 7; break;
        case 0x4a: case 0x4b: case 0x54: compatible = type->element_type == 8 || type->element_type == 9; break;
        case 0x4c: case 0x55: compatible = net_type_kind(type) == XXEMUL_DOTNET_VALUE_I8; break;
        case 0x4d: case 0xdf: compatible = net_type_kind(type) == XXEMUL_DOTNET_VALUE_NATIVE; break;
        case 0x4e: case 0x56: compatible = type->element_type == 12; break;
        case 0x4f: case 0x57: compatible = type->element_type == 13; break;
        case 0x50: case 0x51: compatible = net_type_kind(type) == XXEMUL_DOTNET_VALUE_OBJECT; break;
        default: compatible = 0; break;
    }
    if (!compatible) {
        if ((opcode == 0x4d || opcode == 0xdf) && kind == fixed && type->element_type >= 8 && type->element_type <= 11)
            alias = XXEMUL_DOTNET_VALUE_NATIVE;
        if (kind == XXEMUL_DOTNET_VALUE_NATIVE &&
            (!strcmp(type->name, "System.IntPtr") || !strcmp(type->name, "System.UIntPtr")) &&
            ((fixed == XXEMUL_DOTNET_VALUE_I4 && (opcode == 0x4a || opcode == 0x4b || opcode == 0x54)) ||
             (fixed == XXEMUL_DOTNET_VALUE_I8 && (opcode == 0x4c || opcode == 0x55))))
            alias = fixed;
        compatible = alias != XXEMUL_DOTNET_VALUE_VOID;
    }
    if (!compatible) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "indirect operation does not match the slot type");
    if (store) {
        if (compatible && alias != XXEMUL_DOTNET_VALUE_VOID && value.kind == alias) value.kind = kind;
        status = net_coerce(vm, type, value, &normalized);
        if (status == XXEMUL_STATUS_OK) *slot = normalized;
        return status;
    }
    if (slot->kind != kind) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "uninitialized indirect slot");
    value = *slot;
    if (alias != XXEMUL_DOTNET_VALUE_VOID) value.kind = alias;
    if (opcode == 0x46) value.bits = (uint32_t)(int32_t)(int8_t)value.bits;
    if (opcode == 0x47) value.bits = (uint8_t)value.bits;
    if (opcode == 0x48) value.bits = (uint32_t)(int32_t)(int16_t)value.bits;
    if (opcode == 0x49) value.bits = (uint16_t)value.bits;
    return net_push(vm, frame, value);
}

static xxemul_status net_typed_indirect(xxemul_dotnet_vm *vm, net_frame *frame, uint32_t opcode, const char *name)
{
    xxemul_dotnet_type requested;
    const xxemul_dotnet_type *actual;
    xxemul_dotnet_value address, value, *slot;
    xxemul_status status;
    if (!name) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid indirect type token");
    requested = net_named_type(vm, name);
    if (!requested.supported) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported indirect type %s", name);
    value = net_value(net_storage_kind(vm, &requested), 0);
    if (opcode == 0x70 || opcode == 0x81) {
        status = net_pop(vm, frame, &value);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if ((status = net_pop(vm, frame, &address)) != XXEMUL_STATUS_OK) return status;
    slot = net_managed_slot(vm, address, &actual);
    if (!slot) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "typed indirect operation requires a live slot");
    if (strcmp(actual->name, name) && !net_array_storage_equivalent(vm, actual, &requested) &&
        !(opcode == 0x71 && net_reference_upcast(vm, actual, &requested)))
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "typed indirect operation does not match %s", actual->name);
    if (opcode == 0x71) {
        if (slot->kind == XXEMUL_DOTNET_VALUE_VOID)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "uninitialized indirect slot");
        value = *slot;
        if (net_integer(value)) value.kind = net_storage_kind(vm, &requested);
        return net_load_slot(vm, frame, &requested, value);
    }
    if (opcode == 0x70) {
        const xxemul_dotnet_type *source_type;
        const xxemul_dotnet_value *source = net_managed_slot(vm, value, &source_type);
        if (!source) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "cpobj requires a live source slot");
        if (source->kind == XXEMUL_DOTNET_VALUE_VOID ||
            (strcmp(source_type->name, name) && !net_array_storage_equivalent(vm, source_type, &requested)))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "cpobj source does not match %s", name);
        value = *source;
    }
    if (net_integer(value) && (opcode == 0x70 || value.kind == net_storage_kind(vm, &requested)))
        value.kind = net_storage_kind(vm, actual);
    return net_store_typed(vm, actual, 0, value, slot);
}


static inline int net_fast_binary(uint32_t opcode, xxemul_dotnet_value *left, const xxemul_dotnet_value *right)
{
    uint64_t a = left->bits, b = right->bits, value;
    unsigned width;
    if (left->kind == XXEMUL_DOTNET_VALUE_F && right->kind == XXEMUL_DOTNET_VALUE_F) {
        double x = net_double(a), y = net_double(b), result;
        switch (opcode) {
            case 0x58: result = x + y; break;
            case 0x59: result = x - y; break;
            case 0x5a: result = x * y; break;
            case 0x5b: result = x / y; break;
            default: return 0;
        }
        left->bits = net_double_bits(result);
        return 1;
    }
    if (left->kind == XXEMUL_DOTNET_VALUE_I4) {
        a = (uint32_t)a;
        b = (uint32_t)b;
        width = 32;
    } else if (left->kind == XXEMUL_DOTNET_VALUE_I8) width = 64;
    else return 0;
    if (opcode >= 0x62) {
        if (right->kind != XXEMUL_DOTNET_VALUE_I4) return 0;
    } else if (right->kind != left->kind) return 0;
    switch (opcode) {
        case 0x58: value = a + b; break;
        case 0x59: value = a - b; break;
        case 0x5a: value = a * b; break;
        case 0x5b: case 0x5d: {
            int64_t x = net_signed(width, a), y = net_signed(width, b);
            if (!y || (x == (width == 32 ? INT32_MIN : INT64_MIN) && y == -1)) return 0;
            value = (uint64_t)(opcode == 0x5b ? x / y : x % y);
            break;
        }
        case 0x5c: case 0x5e:
            if (!b) return 0;
            if (width == 32) value = opcode == 0x5c ? (uint32_t)a / (uint32_t)b : (uint32_t)a % (uint32_t)b;
            else value = opcode == 0x5c ? a / b : a % b;
            break;
        case 0x5f: value = a & b; break;
        case 0x60: value = a | b; break;
        case 0x61: value = a ^ b; break;
        case 0x62: value = a << (b & (width - 1)); break;
        case 0x63: {
            unsigned shift = (unsigned)b & (width - 1);
            value = a >> shift;
            if (shift && (a & (UINT64_C(1) << (width - 1)))) value |= net_mask(width) << (width - shift);
            break;
        }
        case 0x64: value = a >> (b & (width - 1)); break;
        default: return 0;
    }
    left->bits = value & net_mask(width);
    return 1;
}

static inline int net_fast_convert(xxemul_dotnet_vm *vm, uint32_t opcode, xxemul_dotnet_value *value)
{
    uint32_t bits = (uint32_t)value->bits;
    if (opcode == 0x6b || opcode == 0x6c) {
        double result;
        if (net_floating(value->kind)) {
            result = net_double(value->bits);
            if (opcode == 0x6b) result = net_round_single(result);
        } else if (value->kind == XXEMUL_DOTNET_VALUE_I4) {
            int32_t number = net_s32(bits);
            result = opcode == 0x6b ? (double)(float)number : (double)number;
        } else return 0;
        *value = net_value(opcode == 0x6b && vm->pointer_size == 8 ? NET_VALUE_F32 : XXEMUL_DOTNET_VALUE_F,
                           net_double_bits(result));
        return 1;
    }
    if (value->kind != XXEMUL_DOTNET_VALUE_I4) {
        if (value->kind != XXEMUL_DOTNET_VALUE_I8 || (opcode != 0x69 && opcode != 0x6d)) return 0;
        *value = net_value(XXEMUL_DOTNET_VALUE_I4, bits);
        return 1;
    }
    switch (opcode) {
        case 0x6a: *value = net_value(XXEMUL_DOTNET_VALUE_I8, (uint64_t)(int64_t)net_s32(bits)); break;
        case 0x6e: *value = net_value(XXEMUL_DOTNET_VALUE_I8, bits); break;
        case 0xd1: value->bits = (uint16_t)bits; break;
        case 0xd2: value->bits = (uint8_t)bits; break;
        default: value->bits = bits; break;
    }
    return 1;
}

static inline unsigned net_branch_kind(uint32_t opcode)
{
    return opcode >= 0x38 ? opcode - 0x38 : opcode - 0x2b;
}

static inline int net_test_i4(unsigned branch, uint32_t a, uint32_t b)
{
    switch (branch) {
        case 1: return a == 0;
        case 2: return a != 0;
        case 3: return a == b;
        case 4: return net_s32(a) >= net_s32(b);
        case 5: return net_s32(a) > net_s32(b);
        case 6: return net_s32(a) <= net_s32(b);
        case 7: return net_s32(a) < net_s32(b);
        case 8: return a != b;
        case 9: return a >= b;
        case 10: return a > b;
        case 11: return a <= b;
        default: return a < b;
    }
}

static inline uint32_t net_load_i4(const net_frame *frame, const net_operation *operation, unsigned kind)
{
    uint32_t offset = (uint32_t)operation->operand;
    if (kind == NET_LOAD_LOCAL) return (uint32_t)frame->locals[offset].bits;
    if (kind == NET_LOAD_ARG) return (uint32_t)frame->arguments[offset].bits;
    return offset;
}

static inline int net_binary_i4(uint32_t opcode, uint32_t a, uint32_t b, uint32_t *value)
{
    switch (opcode) {
        case 0x58: *value = a + b; return 1;
        case 0x59: *value = a - b; return 1;
        case 0x5a: *value = a * b; return 1;
        case 0x5b: case 0x5d: {
            int32_t x = net_s32(a), y = net_s32(b);
            if (!y || (x == INT32_MIN && y == -1)) return 0;
            *value = (uint32_t)(opcode == 0x5b ? x / y : x % y);
            return 1;
        }
        case 0x5c: case 0x5e:
            if (!b) return 0;
            *value = opcode == 0x5c ? a / b : a % b;
            return 1;
        case 0x5f: *value = a & b; return 1;
        case 0x60: *value = a | b; return 1;
        case 0x61: *value = a ^ b; return 1;
        case 0x62: *value = a << (b & 31u); return 1;
        case 0x63: {
            unsigned shift = b & 31u;
            *value = a >> shift;
            if (shift && (a & UINT32_C(0x80000000))) *value |= UINT32_MAX << (32u - shift);
            return 1;
        }
        default: *value = a >> (b & 31u); return 1;
    }
}

static inline int net_fast_test(unsigned branch, const xxemul_dotnet_value *left, const xxemul_dotnet_value *right, int *taken)
{
    if (branch <= 2) {
        if (right->kind != XXEMUL_DOTNET_VALUE_I4) return 0;
        *taken = branch == 1 ? !right->bits : !!right->bits;
    } else {
        if (left->kind != right->kind) return 0;
        if (left->kind == XXEMUL_DOTNET_VALUE_I4) {
            *taken = net_test_i4(branch, (uint32_t)left->bits, (uint32_t)right->bits);
        } else if (left->kind == XXEMUL_DOTNET_VALUE_F) {
            double a = net_double(left->bits), b = net_double(right->bits);
            switch (branch) {
                case 3: *taken = a == b; break;
                case 4: *taken = a >= b; break;
                case 5: *taken = a > b; break;
                case 6: *taken = a <= b; break;
                case 7: *taken = a < b; break;
                case 8: *taken = a != b; break;
                case 9: *taken = !(a < b); break;
                case 10: *taken = !(a <= b); break;
                case 11: *taken = !(a > b); break;
                default: *taken = !(a >= b); break;
            }
        } else return 0;
    }
    return 1;
}

static inline const net_operation *net_fast_target(const net_code_cache *cache, const net_operation *branch, uint32_t code_size,
                                                    int has_eh, size_t remaining)
{
    uint32_t target = (uint32_t)branch->operand;
    if (!has_eh) return branch->binding.jump;
    if (!branch->binding.method || (branch->binding.method == 1 && remaining) ||
        branch->operand >= code_size || !cache->boundaries[target]) return NULL;
    return &cache->operations[cache->positions[target]];
}

static inline int net_fast_load_value(const net_frame *frame, const net_operation *load, unsigned kind, xxemul_dotnet_value *value)
{
    switch (kind) {
        case NET_LOAD_LOCAL:
            *value = frame->locals[(uint32_t)load->operand];
            return value->kind != XXEMUL_DOTNET_VALUE_VOID;
        case NET_LOAD_ARG: *value = frame->arguments[(uint32_t)load->operand]; break;
        case NET_LOAD_I4: *value = net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)load->operand); break;
        case NET_LOAD_I8: *value = net_value(XXEMUL_DOTNET_VALUE_I8, load->operand); break;
        default: *value = net_value(XXEMUL_DOTNET_VALUE_F, load->operand); break;
    }
    return 1;
}

/* The batch may only take paths that cannot fail or invoke host code. Leave
 * the original stack intact on a miss so checked dispatch keeps its errors. */
static inline int net_fast_coerce(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint16_t type_id, xxemul_dotnet_value *value)
{
    xxemul_dotnet_value_kind expected = net_type_kind(type);
    if (!expected || (value->kind != expected && (value->kind != NET_VALUE_F32 || expected != XXEMUL_DOTNET_VALUE_F))) return 0;
    if (expected == XXEMUL_DOTNET_VALUE_I4) value->bits = net_coerce_i4(type->element_type, (uint32_t)value->bits);
    else if (expected == XXEMUL_DOTNET_VALUE_OBJECT && value->bits) {
        const net_object *object = net_object_at(vm, value->bits);
        if (!object || net_cached_relation(vm, object->type_id, type_id) != 1) return 0;
    } else if (expected == XXEMUL_DOTNET_VALUE_NATIVE) value->bits = net_native_mask(vm, value->bits);
    else if (expected == XXEMUL_DOTNET_VALUE_F) {
        if (type->element_type == 12 && value->kind != NET_VALUE_F32)
            value->bits = net_double_bits(net_round_single(net_double(value->bits)));
        value->kind = net_storage_kind(vm, type);
    }
    return 1;
}

static inline int net_fast_read_int_element(xxemul_dotnet_vm *vm, xxemul_dotnet_value *reference, const xxemul_dotnet_value *index)
{
    const net_object *array;
    if (reference->kind != XXEMUL_DOTNET_VALUE_OBJECT || index->kind != XXEMUL_DOTNET_VALUE_I4) return 0;
    array = net_object_at(vm, reference->bits);
    if (!array || array->kind != 2 || index->bits >= array->length || (array->element_type.element_type & ~1u) != 8) return 0;
    *reference = array->elements[(size_t)index->bits];
    return 1;
}

static inline int net_fast_field(xxemul_dotnet_vm *vm, const net_operation *operation, xxemul_dotnet_value *base, int store)
{
    const net_object *object;
    net_property *property;
    size_t index = ((uint32_t)operation->operand & 0x00ffffffu) - 1;
    if (base->kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
    object = net_object_at(vm, base->bits);
    if (!object || net_cached_relation(vm, object->type_id, (uint16_t)(operation->operand >> 32)) != 1) return 0;
    for (property = object->properties; property; property = property->next)
        if (property->field == index) break;
    if (!property) return 0;
    if (store) {
        xxemul_dotnet_value normalized = base[1];
        if (!net_fast_coerce(vm, &operation->binding.field->type, (uint16_t)(operation->operand >> 48), &normalized)) return 0;
        property->value = normalized;
    } else *base = property->value;
    return 1;
}

static inline int net_fast_two_fields(xxemul_dotnet_vm *vm, const net_operation *first, const net_operation *second,
                                      xxemul_dotnet_value receiver, xxemul_dotnet_value *stack)
{
    uint16_t owner = (uint16_t)(first->operand >> 32);
    uint32_t first_index = ((uint32_t)first->operand & 0x00ffffffu) - 1;
    uint32_t second_index = ((uint32_t)second->operand & 0x00ffffffu) - 1;
    const net_object *object;
    const net_property *property, *left = NULL, *right = NULL;
    if (!owner || owner != (uint16_t)(second->operand >> 32) || receiver.kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
    object = net_object_at(vm, receiver.bits);
    if (!object || net_cached_relation(vm, object->type_id, owner) != 1) return 0;
    for (property = object->properties; property; property = property->next) {
        if (property->field == first_index) left = property;
        if (property->field == second_index) right = property;
        if (left && right) {
            stack[0] = left->value;
            stack[1] = right->value;
            return 1;
        }
    }
    return 0;
}

static inline int net_fast_field_index(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, const net_frame *frame,
                                       const net_operation *index_op, xxemul_dotnet_value *loaded)
{
    unsigned index_kind = index_op->opcode >> 10;
    size_t slot = (uint32_t)index_op->operand;
    const xxemul_dotnet_value *index;
    if (loaded->kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
    if (index_kind == NET_FAST_LOAD_SEQUENCE || index_kind == NET_FAST_I4_SEQUENCE ||
        index_kind == NET_FAST_I4_ADD_STORE || index_kind == NET_FAST_I4_BRANCH_LESS || index_kind == NET_FAST_LOCAL_ARRAY_ELEMENT) {
        unsigned kind = (unsigned)index_op->binding.method & 7u;
        index_kind = kind == NET_LOAD_ARG ? NET_FAST_ARG : kind == NET_LOAD_LOCAL ? NET_FAST_LOCAL : NET_FAST_NONE;
    }
    if (index_kind == NET_FAST_ARG && slot < frame->location.argument_count) index = &frame->arguments[slot];
    else if ((index_kind == NET_FAST_LOCAL || index_kind == NET_FAST_INITIAL_LOCAL || index_kind == NET_FAST_LOCAL_PAIR) &&
             slot < method->local_count)
        index = &frame->locals[slot];
    else return 0;
    return net_fast_read_int_element(vm, loaded, index);
}

/* A successful checked call identifies the exact receiver and BCL method.
 * The ASCII read can stay in the batch if a normal callee frame would fit. */
static inline int net_fast_string_call(xxemul_dotnet_vm *vm, const net_operation *operation, xxemul_dotnet_value *stack, size_t *count)
{
    uint64_t binding = operation->operand;
    unsigned service = (unsigned)(binding >> 48);
    size_t arguments = service == XXEMUL_DOTNET_STRING_CHAR ? 2u : 1u;
    const net_object *object;
    const xxemul_dotnet_method *method;
    xxemul_dotnet_value *base;
    size_t slots, bytes, result;
    const net_frame_storage *storage;
    if (!service || *count < arguments || vm->depth >= vm->config.max_call_depth) return 0;
    base = stack + *count - arguments;
    if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
    object = net_object_at(vm, base[0].bits);
    if (!object || object->kind != 1 || object->type_id != (uint16_t)(binding >> 32)) return 0;
    method = &vm->program->methods[operation->binding.method];
    slots = method->info.max_stack;
    bytes = (slots + arguments) * sizeof(*base);
    storage = net_frame_slot(vm, vm->depth);
    if (!storage || slots > vm->config.max_stack_values - vm->stack_values || bytes > vm->config.max_frame_bytes - vm->frame_bytes ||
        bytes > storage->capacity) return 0;
    result = object->text.units;
    if (arguments == 2) {
        uint32_t index = (uint32_t)base[1].bits;
        if (!object->text.ascii || base[1].kind != XXEMUL_DOTNET_VALUE_I4 || index > INT32_MAX || index >= object->length ||
            object->length >= (vm->bcl_native_limit - *vm->bcl_native_bytes) / sizeof(uint16_t)) return 0;
        result = (unsigned char)object->string[index];
        --*count;
    }
    *base = net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)result);
    ++*vm->bcl_calls;
    return 1;
}

/* A warm leave records its first finalizer when no other continuation
 * was active. Nested transfers still use the checked path. */
static inline uint32_t net_fast_leave(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_frame *frame,
                                      const net_operation *operation, uint32_t pc)
{
    uint32_t target = (uint32_t)operation->operand;
    size_t finalizer = operation->binding.method - 2;
    if (operation->binding.method != 1) {
        net_transfer *transfer = &frame->transfers[frame->transfer_count++];
        *transfer = (net_transfer){pc, target, 0, SIZE_MAX, finalizer, finalizer, 0};
        target = method->clauses[finalizer].handler_offset;
        net_clear_exception_result(vm);
    }
    return target;
}

/* The decoded registers represent only Int32 values. Each destination
 * follows its sources, and the operations have no exceptional cases. */
static inline int net_eval_scalar_leaf(xxemul_dotnet_vm *vm, const net_scalar_leaf *leaf, const xxemul_dotnet_value *arguments,
                                      size_t argument_count, xxemul_dotnet_value *result)
{
    uint32_t registers[NET_SCALAR_REGISTERS];
    unsigned i;
    if (leaf->count == 1) {
        const net_scalar_operation *binary = &leaf->operations[0];
        unsigned left = binary->left, right = binary->right;
        uint32_t a = left < argument_count ? (uint32_t)arguments[left].bits : leaf->registers[left];
        uint32_t b = right < argument_count ? (uint32_t)arguments[right].bits : leaf->registers[right];
        uint32_t value;
        if (leaf->field) {
            xxemul_dotnet_value field = arguments[0];
            if (!net_fast_field(vm, leaf->field, &field, 0) || field.kind != XXEMUL_DOTNET_VALUE_I4) return 0;
            if (left == leaf->field_register) a = (uint32_t)field.bits;
            if (right == leaf->field_register) b = (uint32_t)field.bits;
        }
        if (!net_binary_i4(binary->opcode, a, b, &value)) return 0;
        *result = net_value(XXEMUL_DOTNET_VALUE_I4, value);
        return 1;
    }
    memcpy(registers, leaf->registers, sizeof(registers));
    for (i = 0; i < argument_count; ++i) registers[i] = (uint32_t)arguments[i].bits;
    if (leaf->field) {
        xxemul_dotnet_value field = arguments[0];
        if (!net_fast_field(vm, leaf->field, &field, 0) || field.kind != XXEMUL_DOTNET_VALUE_I4) return 0;
        registers[leaf->field_register] = (uint32_t)field.bits;
    }
    for (i = 0; i < leaf->count; ++i) {
        const net_scalar_operation *binary = &leaf->operations[i];
        if (!net_binary_i4(binary->opcode, registers[binary->left], registers[binary->right], &registers[binary->destination]))
            return 0;
    }
    *result = net_value(XXEMUL_DOTNET_VALUE_I4, registers[leaf->result]);
    return 1;
}

/* Execute straight-line stack operations and ordinary integer branches with
 * the counters held locally. Before an operation that can fail or call out,
 * return its original IL offset and let the checked dispatcher execute it. */
static int net_small_frame_arguments(xxemul_dotnet_vm *, const xxemul_dotnet_method *, const net_code_cache *,
                                     const xxemul_dotnet_value *, size_t, int);
static xxemul_status net_enter_small_frame(xxemul_dotnet_vm *, size_t, const xxemul_dotnet_method *, const net_code_cache *,
                                           net_frame_storage *, const xxemul_dotnet_value *, size_t, size_t);
static unsigned net_accessor_steps(const net_code_cache *);
static int net_eval_accessor(xxemul_dotnet_vm *, const net_code_cache *, const xxemul_dotnet_value *, xxemul_dotnet_value *);

static uint32_t net_fast_steps(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, const net_code_cache *cache, net_frame *frame, uint32_t pc,
                               xxemul_dotnet_value *returned, int *did_return)
{
    xxemul_dotnet_result *result = vm->result;
    uint64_t *shared = vm->config.shared_instruction_budget;
    uint64_t available, initial;
    const net_operation *previous = NULL;
    net_frame_storage *call_storage = vm->depth < vm->config.max_call_depth ? net_frame_slot(vm, vm->depth) : NULL;
    size_t call_bytes = vm->config.max_frame_bytes - vm->frame_bytes;
    size_t call_stack = vm->config.max_stack_values - vm->stack_values;
    size_t count = frame->count;
    int has_eh = method->clause_count != 0;
    xxemul_dotnet_value *stack = frame->stack;
    const net_operation *operation = &cache->operations[cache->positions[pc]];
    /* A batch ends when it enters another frame. Leaf calls can reuse this
     * frame-budget check while they keep executing in the current batch. */
    if (call_storage && call_storage->data) {
        if (call_bytes > call_storage->capacity) call_bytes = call_storage->capacity;
    } else call_storage = NULL;
    if (result->instructions >= vm->config.max_instructions) return pc;
    available = vm->config.max_instructions - result->instructions;
    if (shared && *shared < available) available = *shared;
    initial = available;
    while (available) {
        unsigned fast_opcode = operation->opcode >> 10;
        uint32_t opcode = operation->opcode & 0xffu;
        uint64_t operand = operation->operand;
        uint32_t offset = (uint32_t)operand;
        const net_operation *following = operation + 1;
        const net_operation *last = operation;
        switch (fast_opcode) {
            case NET_FAST_I4_MUL_ADD_STORE: {
                unsigned plan = (unsigned)operation->binding.method;
                uint32_t product, sum;
                if (available < 6 || frame->capacity - count < 2) goto done;
                product = net_load_i4(frame, operation, plan & 7u) * net_load_i4(frame, operation + 1, plan >> 3);
                sum = product + (uint32_t)operation[3].operand;
                last = operation + 5;
                frame->locals[(uint32_t)last->operand] = net_value(XXEMUL_DOTNET_VALUE_I4, sum);
                following = last + 1;
                available -= 5;
                break;
            }
            case NET_FAST_I4_ADD_STORE: {
                unsigned plan = (unsigned)operation->binding.method;
                uint32_t sum;
                if (available < 4 || frame->capacity - count < 2) goto done;
                sum = net_load_i4(frame, operation, plan & 7u) + net_load_i4(frame, operation + 1, (plan >> 3) & 7u);
                last = operation + 3;
                frame->locals[(uint32_t)last->operand] = net_value(XXEMUL_DOTNET_VALUE_I4, sum);
                following = last + 1;
                available -= 3;
                break;
            }
            case NET_FAST_I4_BRANCH_LESS: {
                unsigned plan = (unsigned)operation->binding.method;
                int32_t first, second;
                if (available < 3 || frame->capacity - count < 2) goto done;
                first = net_s32(net_load_i4(frame, operation, plan & 7u));
                second = net_s32(net_load_i4(frame, operation + 1, (plan >> 3) & 7u));
                last = operation + 2;
                if (first < second) {
                    following = net_fast_target(cache, last, method->info.code_size, has_eh, count);
                    if (!following) goto done;
                } else following = last + 1;
                available -= 2;
                break;
            }
            case NET_FAST_I4_SEQUENCE: {
                unsigned plan = (unsigned)operation->binding.method;
                unsigned first_kind = plan & 7u, second_kind = (plan >> 3) & 7u;
                unsigned tail = (plan >> 6) & 3u, length = (plan >> 8) & 7u, fused_opcode = plan >> 11;
                uint32_t first, second = 0, value;
                if (available < length || frame->capacity - count < (second_kind ? 2u : 1u)) goto done;
                first = net_load_i4(frame, operation, first_kind);
                if (second_kind) second = net_load_i4(frame, operation + 1, second_kind);
                last = operation + length - 1;
                following = last + 1;
                if (tail == NET_LOAD_BRANCH) {
                    if (net_test_i4(net_branch_kind(fused_opcode), first, second)) {
                        following = net_fast_target(cache, last, method->info.code_size, has_eh, count);
                        if (!following) goto done;
                    }
                } else {
                    if (!net_binary_i4(fused_opcode, first, second, &value)) goto done;
                    if (tail == NET_LOAD_BINARY_STORE) frame->locals[(uint32_t)last->operand] = net_value(XXEMUL_DOTNET_VALUE_I4, value);
                    else stack[count++] = net_value(XXEMUL_DOTNET_VALUE_I4, value);
                }
                available -= length - 1;
                break;
            }
            case NET_FAST_LOCAL_ARRAY_ELEMENT: {
                xxemul_dotnet_value array;
                if (available < 3 || frame->capacity - count < 2) goto done;
                array = frame->locals[offset];
                if (!net_fast_read_int_element(vm, &array, &frame->locals[(uint32_t)following->operand])) goto done;
                stack[count++] = array;
                last = operation + 2;
                following = last + 1;
                available -= 2;
                break;
            }
            case NET_FAST_LOCAL_PAIR: {
                const xxemul_dotnet_value *first = &frame->locals[offset], *second = &frame->locals[(uint32_t)following->operand];
                if (available < 2 || frame->capacity - count < 2 ||
                    first->kind == XXEMUL_DOTNET_VALUE_VOID || second->kind == XXEMUL_DOTNET_VALUE_VOID) goto done;
                stack[count] = *first;
                stack[count + 1] = *second;
                count += 2;
                last = following++;
                --available;
                break;
            }
            case NET_FAST_DIRECT_FRAME_CALL: case NET_FAST_VIRTUAL_FRAME_CALL: case NET_FAST_ACCESSOR_CALL: {
                size_t target = operation->binding.method;
                const xxemul_dotnet_method *called;
                const net_code_cache *callee;
                unsigned steps;
                size_t argc, bytes;
                int receiver_checked = 0;
                const xxemul_dotnet_value *arguments;
                if (fast_opcode == NET_FAST_VIRTUAL_FRAME_CALL) {
                    size_t requested = target, signature_count = vm->program->methods[requested].signature.parameter_count + 1;
                    const net_object *receiver;
                    net_virtual_binding *binding;
                    uint16_t type_id;
                    if (count < signature_count || stack[count - signature_count].kind != XXEMUL_DOTNET_VALUE_OBJECT) goto done;
                    receiver = net_object_at(vm, stack[count - signature_count].bits);
                    if (!receiver) goto done;
                    type_id = receiver->type_id;
                    binding = net_virtual_binding_at(vm, requested, type_id);
                    target = net_cached_virtual_target(binding, type_id, requested);
                    if (target == SIZE_MAX || vm->code_cache[target].small_frame != signature_count + 1) goto done;
                    if (!binding->receiver_checked) {
                        if (net_cached_relation(vm, type_id, vm->code_cache[requested].receiver_id) != 1 ||
                            (target != requested && net_cached_relation(vm, type_id, vm->code_cache[target].receiver_id) != 1)) goto done;
                        /* Only successful, cacheable type relations can
                         * qualify this exact virtual binding for reuse. */
                        binding->receiver_checked = 1;
                    }
                    receiver_checked = 1;
                }
                called = &vm->program->methods[target];
                callee = &vm->code_cache[target];
                steps = callee->leaf_access ? net_accessor_steps(callee) : callee->scalar_leaf ? callee->scalar_leaf->steps : 0;
                argc = (size_t)callee->small_frame - 1;
                bytes = callee->frame_bytes - 1;
                if (available <= steps || count < argc || !call_storage || bytes > call_bytes || called->info.max_stack > call_stack) goto done;
                arguments = stack + count - argc;
                if (receiver_checked && called->signature.has_this && argc == 2 && !callee->reference_parameters) {
                    if (arguments[1].kind != XXEMUL_DOTNET_VALUE_I4 || arguments[1].bits > UINT32_MAX) goto done;
                } else if (!net_small_frame_arguments(vm, called, callee, arguments, argc, receiver_checked)) goto done;
                if (steps) {
                    xxemul_dotnet_value value;
                    if (callee->leaf_access ? !net_eval_accessor(vm, callee, arguments, &value)
                                            : !net_eval_scalar_leaf(vm, callee->scalar_leaf, arguments, argc, &value)) goto done;
                    count -= argc;
                    if (value.kind != XXEMUL_DOTNET_VALUE_VOID) stack[count++] = value;
                    available -= steps;
                    break;
                }
                frame->location.pc = operation == cache->operations ? 0 : operation[-1].next;
                frame->call_begin = count - argc;
                frame->call_target = target;
                frame->call_delegate = 0;
                frame->call_receiver_id = 0;
                (void)net_enter_small_frame(vm, target, called, callee, call_storage, arguments, argc, bytes);
                vm->frame->callback_restore = vm->callback_caller;
                vm->callback_caller = frame->location.method_index;
                *did_return = 2;
                --available;
                previous = operation;
                goto done;
            }
            case NET_FAST_STATIC_I4_ADD: {
                size_t callee_stack = (size_t)(operand >> 32);
                xxemul_dotnet_value *arguments;
                /* The four leaf instructions still consume the same budget,
                 * including the space the ordinary callee frame needs. */
                if (count < 2 || available <= 4 || !call_storage || callee_stack > call_stack ||
                    callee_stack + 2 > call_bytes / sizeof(*stack)) goto done;
                arguments = stack + count - 2;
                if (arguments[0].kind != XXEMUL_DOTNET_VALUE_I4 || arguments[1].kind != XXEMUL_DOTNET_VALUE_I4 ||
                    (arguments[0].bits | arguments[1].bits) > UINT32_MAX) goto done;
                arguments[0].bits = (uint32_t)arguments[0].bits + (uint32_t)arguments[1].bits;
                --count;
                available -= 4;
                break;
            }
            case NET_FAST_STATIC_LEAF_CALL: {
                size_t target = operation->binding.method, argc, bytes, i;
                const net_code_cache *callee = &vm->code_cache[target];
                const net_scalar_leaf *leaf = callee->scalar_leaf;
                const xxemul_dotnet_value *arguments;
                xxemul_dotnet_value value;
                if (available <= leaf->steps || !call_storage) goto done;
                argc = (size_t)callee->small_frame - 1;
                if (count < argc || (!argc && count == frame->capacity)) goto done;
                bytes = callee->frame_bytes - 1;
                if (bytes > call_bytes || vm->program->methods[target].info.max_stack > call_stack) goto done;
                arguments = stack + count - argc;
                for (i = 0; i < argc; ++i)
                    if (arguments[i].kind != XXEMUL_DOTNET_VALUE_I4 || arguments[i].bits > UINT32_MAX) goto done;
                if (!net_eval_scalar_leaf(vm, leaf, arguments, argc, &value)) goto done;
                count -= argc;
                stack[count++] = value;
                available -= leaf->steps;
                break;
            }
            case NET_FAST_LOAD_SEQUENCE: {
                unsigned plan = (unsigned)operation->binding.method;
                unsigned first_kind = plan & 7u, second_kind = (plan >> 3) & 7u;
                unsigned tail = (plan >> 6) & 3u, length = (plan >> 8) & 7u, fused_opcode = plan >> 11;
                size_t loads = second_kind ? 2u : 1u;
                xxemul_dotnet_value first, second = {0, XXEMUL_DOTNET_VALUE_VOID};
                last = operation + length - 1;
                following = last + 1;
                /* The stack space must exist even when the intermediate
                 * values stay in C locals. A failed guard commits no writes. */
                if (available < length || frame->capacity - count < loads ||
                    !net_fast_load_value(frame, operation, first_kind, &first)) goto done;
                if (second_kind && !net_fast_load_value(frame, operation + 1, second_kind, &second)) goto done;
                switch (tail) {
                    case NET_LOAD_BINARY: case NET_LOAD_BINARY_STORE: {
                        if (!net_fast_binary(fused_opcode, &first, &second)) goto done;
                        if (tail == NET_LOAD_BINARY_STORE) {
                            const xxemul_dotnet_type *type = &method->locals[(uint32_t)last->operand];
                            if (net_type_kind(type) != first.kind) goto done;
                            frame->locals[(uint32_t)last->operand] = first;
                        } else {
                            stack[count++] = first;
                        }
                        break;
                    }
                    case NET_LOAD_BRANCH: {
                        unsigned branch = net_branch_kind(fused_opcode);
                        int taken;
                        if (!net_fast_test(branch, &first, second_kind ? &second : &first, &taken)) goto done;
                        if (taken) {
                            following = net_fast_target(cache, last, method->info.code_size, has_eh, count);
                            if (!following) goto done;
                        }
                        break;
                    }
                    default:
                        if (!net_fast_read_int_element(vm, &first, &second)) goto done;
                        stack[count++] = first;
                        break;
                }
                available -= length - 1;
                break;
            }
            case NET_FAST_ARG:
                if (count == frame->capacity) goto done;
                stack[count++] = frame->arguments[offset];
                break;
            case NET_FAST_TWO_ARG_FIELDS:
                if (available >= 4 && frame->capacity - count >= 2 && offset < frame->location.argument_count &&
                    net_fast_two_fields(vm, operation + 1, operation + 3, frame->arguments[offset], stack + count)) {
                    count += 2;
                    last = operation + 3;
                    following = last + 1;
                    available -= 3;
                    break;
                }
                /* The first read may still fit when the pair cannot run. */
                /* fall through */
            case NET_FAST_ARG_FIELD: {
                xxemul_dotnet_value loaded;
                if (offset >= frame->location.argument_count || count == frame->capacity) goto done;
                loaded = frame->arguments[offset];
                /* Field getters commonly load the receiver immediately
                 * before the field. Both instructions still consume budget. */
                if (available > 1 && following->binding.field &&
                    (uint16_t)(following->operand >> 32) && net_fast_field(vm, following, &loaded, 0)) {
                    --available;
                    last = following;
                    ++following;
                    /* A following index load and integer element read can
                     * use the same value slot if both also fit this batch. */
                    if (available > 2 && frame->capacity - count >= 2 && last->next < method->info.code_size &&
                        following->next < method->info.code_size &&
                        (following[1].opcode == ((NET_FAST_INT_ARRAY << 10) | 0x94) ||
                         following[1].opcode == ((NET_FAST_INT_ARRAY << 10) | 0x95)) &&
                        net_fast_field_index(vm, method, frame, following, &loaded)) {
                        available -= 2;
                        last = following + 1;
                        following += 2;
                    }
                }
                stack[count++] = loaded;
                break;
            }
            case NET_FAST_LOCAL:
                if (frame->locals[offset].kind == XXEMUL_DOTNET_VALUE_VOID) goto done;
                /* fall through */
            case NET_FAST_INITIAL_LOCAL:
                if (count == frame->capacity) goto done;
                stack[count++] = frame->locals[offset];
                break;
            case NET_FAST_STORE_I4:
                if (!count || stack[count - 1].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                frame->locals[offset] = net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)stack[--count].bits);
                break;
            case NET_FAST_STORE_I8: case NET_FAST_STORE_F: {
                xxemul_dotnet_value_kind kind = fast_opcode == NET_FAST_STORE_I8 ? XXEMUL_DOTNET_VALUE_I8 : XXEMUL_DOTNET_VALUE_F;
                if (!count || stack[count - 1].kind != kind) goto done;
                frame->locals[offset] = stack[--count];
                break;
            }
            case NET_FAST_STORE: {
                const xxemul_dotnet_type *type;
                xxemul_dotnet_value value;
                if (!count) goto done;
                type = &method->locals[offset];
                value = stack[count - 1];
                if (!net_fast_coerce(vm, type, (uint16_t)operation->binding.valid_token, &value)) goto done;
                frame->locals[offset] = value;
                --count;
                break;
            }
            case NET_FAST_I4:
                if (count == frame->capacity) goto done;
                stack[count++] = net_value(XXEMUL_DOTNET_VALUE_I4, offset);
                break;
            case NET_FAST_CONSTANT:
                if (count == frame->capacity) goto done;
                stack[count++] = net_value(opcode == 0x21 ? XXEMUL_DOTNET_VALUE_I8 : XXEMUL_DOTNET_VALUE_F, operand);
                break;
#define NET_ARITHMETIC(name, op)                                                        \
            case NET_FAST_##name: {                                                     \
                xxemul_dotnet_value *left, *right;                                       \
                if (count < 2) goto done;                                                \
                left = &stack[count - 2];                                                \
                right = left + 1;                                                        \
                if (left->kind != right->kind) goto done;                                \
                if (left->kind == XXEMUL_DOTNET_VALUE_I4)                                \
                    left->bits = (uint32_t)left->bits op (uint32_t)right->bits;           \
                else if (left->kind == XXEMUL_DOTNET_VALUE_I8)                           \
                    left->bits = left->bits op right->bits;                              \
                else if (left->kind == XXEMUL_DOTNET_VALUE_F)                            \
                    left->bits = net_double_bits(net_double(left->bits) op net_double(right->bits)); \
                else goto done;                                                         \
                --count;                                                                \
                break;                                                                  \
            }
            NET_ARITHMETIC(ADD, +)
            NET_ARITHMETIC(SUB, -)
            NET_ARITHMETIC(MUL, *)
#undef NET_ARITHMETIC
#define NET_BITWISE(name, op)                                                             \
            case NET_FAST_##name: {                                                      \
                xxemul_dotnet_value *left, *right;                                        \
                if (count < 2) goto done;                                                 \
                left = &stack[count - 2];                                                 \
                right = left + 1;                                                         \
                if (left->kind != right->kind) goto done;                                 \
                if (left->kind == XXEMUL_DOTNET_VALUE_I4)                                 \
                    left->bits = (uint32_t)left->bits op (uint32_t)right->bits;            \
                else if (left->kind == XXEMUL_DOTNET_VALUE_I8)                            \
                    left->bits = left->bits op right->bits;                               \
                else goto done;                                                          \
                --count;                                                                 \
                break;                                                                   \
            }
            NET_BITWISE(AND, &)
            NET_BITWISE(OR, |)
            NET_BITWISE(XOR, ^)
#undef NET_BITWISE
            case NET_FAST_REMAINDER: {
                int32_t left, right;
                if (count < 2 || stack[count - 2].kind != XXEMUL_DOTNET_VALUE_I4 || stack[count - 1].kind != XXEMUL_DOTNET_VALUE_I4)
                    goto done;
                left = net_s32((uint32_t)stack[count - 2].bits);
                right = net_s32((uint32_t)stack[count - 1].bits);
                if (!right || (left == INT32_MIN && right == -1)) goto done;
                stack[count - 2].bits = (uint32_t)(left % right);
                --count;
                break;
            }
            case NET_FAST_BINARY:
                if (count < 2 || !net_fast_binary(opcode, stack + count - 2, stack + count - 1)) goto done;
                --count;
                break;
            case NET_FAST_CONVERT:
                if (!count || !net_fast_convert(vm, opcode, &stack[count - 1])) goto done;
                break;
            case NET_FAST_BRANCH: {
                unsigned branch = net_branch_kind(opcode);
                unsigned consumed = branch > 2 ? 2u : !!branch;
                int taken = 1;
                if (count < consumed || (branch && !net_fast_test(branch, &stack[count - consumed], &stack[count - 1], &taken)))
                    goto done;
                if (taken) {
                    following = net_fast_target(cache, operation, method->info.code_size, has_eh, count - consumed);
                    if (!following) goto done;
                }
                count -= consumed;
                break;
            }
            case NET_FAST_DUP:
                if (!count || count == frame->capacity) goto done;
                stack[count] = stack[count - 1];
                ++count;
                break;
            case NET_FAST_POP:
                if (!count) goto done;
                --count;
                break;
            case NET_FAST_RETURN: {
                xxemul_dotnet_value value = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
                if (method->clause_count) goto done;
                if (method->signature.return_type.element_type == 1) {
                    if (count) goto done;
                } else {
                    if (count != 1) goto done;
                    value = stack[0];
                    if (vm->pointer_size == 4 && method->signature.return_type.element_type == 12) goto done;
                    if (!net_fast_coerce(vm, &method->signature.return_type, 0, &value)) goto done;
                }
                *returned = value;
                *did_return = 1;
                --available;
                previous = operation;
                goto done;
            }
            case NET_FAST_LEAVE: {
                uint32_t next;
                if (!operation->binding.method || frame->transfer_count) goto done;
                next = net_fast_leave(vm, method, frame, operation, operation == cache->operations ? 0 : operation[-1].next);
                following = &cache->operations[cache->positions[next]];
                count = 0;
                break;
            }
            case NET_FAST_END_FINALLY: {
                net_transfer *transfer;
                const xxemul_dotnet_exception_clause *active;
                size_t finalizer;
                uint32_t next, current_pc = operation == cache->operations ? 0 : operation[-1].next;
                if (count || !frame->transfer_count) goto done;
                transfer = &frame->transfers[frame->transfer_count - 1];
                if (transfer->exceptional || transfer->active_finally == SIZE_MAX) goto done;
                active = &method->clauses[transfer->active_finally];
                if (!net_inside(current_pc, active->handler_offset, active->handler_length)) goto done;
                finalizer = cache->finalizer_count == 1 ? SIZE_MAX : net_next_finally(method, frame, transfer);
                if (finalizer == SIZE_MAX) {
                    next = transfer->target;
                    --frame->transfer_count;
                } else {
                    transfer->active_finally = transfer->previous_finally = finalizer;
                    next = method->clauses[finalizer].handler_offset;
                    net_clear_exception_result(vm);
                }
                following = &cache->operations[cache->positions[next]];
                break;
            }
            case NET_FAST_VIRTUAL:
                if (!net_fast_string_call(vm, operation, stack, &count)) goto done;
                break;
            case NET_FAST_FIELD: {
                int store = opcode == 0x7d;
                unsigned consumed = store ? 2u : 1u;
                if (!operation->binding.field || !((uint16_t)(operand >> 32)) || count < consumed || !net_fast_field(vm, operation, stack + count - consumed, store))
                    goto done;
                if (store) count -= 2;
                break;
            }
            case NET_FAST_REF_ARRAY: {
                xxemul_dotnet_value *base;
                net_object *array;
                if (count < 2) goto done;
                base = stack + count - 2;
                if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || base[1].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                array = net_object_at(vm, base[0].bits);
                if (!array || array->kind != 2 || base[1].bits >= array->length || !array->element_type.token ||
                    array->elements[(size_t)base[1].bits].kind != XXEMUL_DOTNET_VALUE_OBJECT) goto done;
                *base = array->elements[(size_t)base[1].bits];
                --count;
                break;
            }
            case NET_FAST_STORE_REF_ARRAY: {
                const xxemul_dotnet_value *base;
                net_object *array;
                if (count < 3) goto done;
                base = stack + count - 3;
                if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || base[1].kind != XXEMUL_DOTNET_VALUE_I4 ||
                    base[2].kind != XXEMUL_DOTNET_VALUE_OBJECT) goto done;
                array = net_object_at(vm, base[0].bits);
                if (!array || array->kind != 2 || base[1].bits >= array->length || !array->element_type.token) goto done;
                if (base[2].bits) {
                    const net_object *object = net_object_at(vm, base[2].bits);
                    if (!object || (array->element_type.element_type != 28 &&
                        net_cached_relation(vm, object->type_id, (uint16_t)array->element_type.token) != 1)) goto done;
                }
                array->elements[(size_t)base[1].bits] = base[2];
                count -= 3;
                break;
            }
            case NET_FAST_CHAR_ARRAY: {
                unsigned consumed = opcode == 0x9d ? 3u : 2u;
                xxemul_dotnet_value *base;
                net_object *array;
                size_t at;
                if (count < consumed) goto done;
                base = stack + count - consumed;
                if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || base[1].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                array = net_object_at(vm, base[0].bits);
                if (!array || array->kind != 2 || base[1].bits >= array->length ||
                    (array->element_type.element_type != 3 && array->element_type.element_type != 7)) goto done;
                at = (size_t)base[1].bits;
                if (consumed == 3) {
                    if (base[2].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                    array->elements[at] = net_value(XXEMUL_DOTNET_VALUE_I4, (uint16_t)base[2].bits);
                    count -= 3;
                } else {
                    *base = array->elements[at];
                    --count;
                }
                break;
            }
            case NET_FAST_I4_ARRAY_ADD: {
                const net_operation *load = operation + 3;
                xxemul_dotnet_value *base, value, *element;
                net_object *array;
                /* The element address stays within this sequence. A short
                 * budget or any failed check uses the individual opcodes. */
                if (available < 6 || count < 2 || count == frame->capacity) goto done;
                base = stack + count - 2;
                if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || base[1].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                array = net_object_at(vm, base[0].bits);
                if (!array || array->kind != 2 || base[1].bits >= array->length || (array->element_type.element_type & ~1u) != 8) goto done;
                if (!net_fast_load_value(frame, load, (unsigned)(operand >> 48), &value) || value.kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                element = &array->elements[(size_t)base[1].bits];
                if (element->kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                element->bits = (uint32_t)element->bits + (uint32_t)value.bits;
                count -= 2;
                available -= 5;
                last = operation + 5;
                following = last + 1;
                break;
            }
            case NET_FAST_INT_ARRAY: {
                unsigned consumed = opcode == 0x9e ? 3u : 2u;
                xxemul_dotnet_value *base;
                net_object *array;
                size_t at;
                if (count < consumed) goto done;
                base = stack + count - consumed;
                if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || base[1].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                array = net_object_at(vm, base[0].bits);
                if (!array || array->kind != 2 || base[1].bits >= array->length || (array->element_type.element_type & ~1u) != 8) goto done;
                at = (size_t)base[1].bits;
                if (consumed == 3) {
                    if (base[2].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                    array->elements[at] = net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)base[2].bits);
                    count -= 3;
                } else {
                    *base = array->elements[at];
                    --count;
                }
                break;
            }
            default: goto done;
        }
        --available;
        previous = last;
        operation = following;
    }
done:
    if (available != initial) {
        uint64_t executed = initial - available;
        frame->count = count;
        result->instructions += executed;
        result->method_index = frame->location.method_index;
        result->pc = previous == cache->operations ? 0 : previous[-1].next;
        if (shared) *shared -= executed;
    }
    return operation == cache->operations ? 0 : operation[-1].next;
}

/* Keep the dispatch loop active when a managed call changes frames. */
static xxemul_status net_run_frames(xxemul_dotnet_vm *vm, net_frame *parent, xxemul_dotnet_value *output)
{
    net_frame *frame;
    size_t method_index;
    const xxemul_dotnet_method *method;
    const net_code_cache *cache;
    xxemul_dotnet_value frame_value = {0, XXEMUL_DOTNET_VALUE_VOID}, *result = &frame_value;
    xxemul_status completed_status = XXEMUL_STATUS_OK;
    int resuming = 0, fast;
    uint32_t pc;
#define NET_FRAME_RETURN(value)           \
    do {                                 \
        completed_status = (value);      \
        goto frame_complete;             \
    } while (0)
#define NET_BODY_FAIL(...)              \
    do {                                \
        status = net_fail(__VA_ARGS__); \
        goto instruction_failed;        \
    } while (0)
next_frame:
    frame = vm->frame;
    method_index = frame->location.method_index;
    method = net_frame_method(vm, frame);
    cache = frame->instance ? &frame->instance->cache : &vm->code_cache[method_index];
    fast = !frame->instance && cache->operations && !cache->value_storage && !vm->debug && !vm->config.trace_callback &&
           !frame->filter_clause && !vm->stress_collection;
    pc = frame->location.pc;
    if (!resuming) frame_value = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
    while (pc < method->info.code_size) {
        net_operation decoded;
        net_operation *operation = &decoded;
        uint32_t opcode = 0, next, sequential, token;
        uint64_t operand;
        xxemul_status status = XXEMUL_STATUS_OK;
        xxemul_dotnet_value a, b, value;
        size_t index;
        int answer, eh_transfer = 0;
        if (resuming) {
            if (cache->operations) operation = &cache->operations[cache->positions[pc]];
            else {
                if (!net_decode_operation(method, pc, &decoded))
                    NET_FRAME_RETURN(net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid CIL call continuation"));
                net_bind_operation(vm, method, operation);
            }
            next = sequential = operation->next;
            status = net_finish_call(vm, frame, operation, completed_status, frame_value);
            resuming = 0;
            if (status == NET_FRAME_ENTERED) goto next_frame;
            goto instruction_failed;
        }
        if (fast && !frame->constrained_token) {
            int returned = 0;
            pc = net_fast_steps(vm, method, cache, frame, pc, result, &returned);
            if (returned == 2) goto next_frame;
            if (returned) NET_FRAME_RETURN(XXEMUL_STATUS_OK);
            if (pc == method->info.code_size) break;
        }
        if (vm->heap_bytes >= vm->collect_at && vm->heap_roots && !vm->collect_blocked) {
            vm->stress_snapshot = vm->stress_collection;
            net_collect(vm);
            vm->stress_snapshot = 0;
        }
        next = sequential = pc;
        vm->result->method_index = method_index;
        vm->result->pc = pc;
        if (vm->result->instructions >= vm->config.max_instructions) NET_BODY_FAIL(vm, XXEMUL_STATUS_LIMIT_REACHED, "CIL instruction limit reached");
        if (vm->config.shared_instruction_budget && !*vm->config.shared_instruction_budget)
            NET_BODY_FAIL(vm, XXEMUL_STATUS_LIMIT_REACHED, "shared CIL instruction limit reached");
        if (cache->operations) operation = &cache->operations[cache->positions[pc]];
        else {
            if (!net_decode_operation(method, pc, &decoded)) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid CIL encoding at IL_%04x", pc);
            operation = &decoded;
        }
        if (vm->debug) {
            frame->location.pc = pc;
            status = vm_step_pause(&vm->debug->control);
            if (status != XXEMUL_STATUS_OK) NET_FRAME_RETURN(status);
        }
        ++vm->result->instructions;
        if (vm->config.shared_instruction_budget) --*vm->config.shared_instruction_budget;
        if (vm->config.trace_callback) vm->config.trace_callback(vm->config.trace_context, &method->info, pc, xxbyte_dotnet_mnemonic(operation->mnemonic_id));
        if (!(cache->boundaries[pc] & NET_OPERAND_BOUND)) {
            net_bind_operation(vm, method, operation);
            status = net_bind_type_operand(vm, frame, operation);
            if (status != XXEMUL_STATUS_OK) NET_FRAME_RETURN(status);
            if (cache->operations) cache->boundaries[pc] |= NET_OPERAND_BOUND;
        }
        opcode = net_opcode(operation);
        operand = operation->operand;
        token = (uint32_t)operand;
        next = sequential = operation->next;
        if (frame->constrained_token && opcode != 0x6f) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "constrained. requires callvirt");
        /* Map the FE prefix next to the single-byte opcodes for dispatch. */
        switch (opcode >= 0xfe00 ? opcode - 0xfd00 : opcode) {
            case 0x00: {
                /* nop still participates in protected-region flow checks. */
                break;
            }
            case 0x02: case 0x03: case 0x04: case 0x05: case 0x0e:
            case 0x109: {
                index = (size_t)operand;
                if (index >= method->signature.parameter_count + (method->signature.has_this ? 1u : 0u))
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "argument index out of bounds");
                if (frame->arguments[index].kind == NET_VALUE_STRUCT && (!method->signature.has_this || index))
                    status = net_load_slot(vm, frame, &method->signature.parameters[index - (method->signature.has_this ? 1u : 0u)], frame->arguments[index]);
                else status = net_push(vm, frame, frame->arguments[index]);
                break;
            }
            case 0x10: case 0x10b: {
                index = (size_t)operand;
                if (index >= method->signature.parameter_count + (method->signature.has_this ? 1u : 0u))
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "argument index out of bounds");
                if ((status = net_pop(vm, frame, &value)) == XXEMUL_STATUS_OK) {
                    if (method->signature.has_this && !index) {
                        xxemul_dotnet_type receiver = net_named_type(vm, method->info.type_name);
                        status = net_coerce(vm, &receiver, value, &frame->arguments[index]);
                    } else status = net_store_typed(vm, &method->signature.parameters[index - (method->signature.has_this ? 1u : 0u)], 0, value, &frame->arguments[index]);
                }
                break;
            }
            case 0x06: case 0x07: case 0x08: case 0x09: case 0x11:
            case 0x10c: {
                index = (size_t)operand;
                if (index >= method->local_count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "local index out of bounds");
                if (frame->locals[index].kind == XXEMUL_DOTNET_VALUE_VOID) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "read of uninitialized local");
                status = net_load_slot(vm, frame, &method->locals[index], frame->locals[index]);
                break;
            }
            case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x13:
            case 0x10e: {
                index = (size_t)operand;
                if (index >= method->local_count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "local index out of bounds");
                if ((status = net_pop(vm, frame, &value)) == XXEMUL_STATUS_OK) status = net_store_typed(vm, &method->locals[index], (uint16_t)operation->binding.valid_token, value, &frame->locals[index]);
                break;
            }
            case 0x12: case 0x10d: { /* ldloca[.s]: managed pointer to a local slot */
                index = (size_t)operand;
                if (index >= method->local_count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "local index out of bounds");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_BYREF, (uint64_t)(uintptr_t)&frame->locals[index]));
                break;
            }
            case 0x0f: case 0x10a: { /* ldarga[.s]: managed pointer to an argument slot */
                index = (size_t)operand;
                if (index >= method->signature.parameter_count + (method->signature.has_this ? 1u : 0u))
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "argument index out of bounds");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_BYREF, (uint64_t)(uintptr_t)&frame->arguments[index]));
                break;
            }
            case 0x14:
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, 0));
                break;
            case 0x15: case 0x16: case 0x17: case 0x18: case 0x19:
            case 0x1a: case 0x1b: case 0x1c: case 0x1d: case 0x1e:
            case 0x1f: case 0x20:
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)operand));
                break;
            case 0x21:
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_I8, operand));
                break;
            case 0x22: case 0x23: {
                if (opcode == 0x22) {
                    uint32_t bits = (uint32_t)operand;
                    float narrow;
                    memcpy(&narrow, &bits, 4);
                    operand = net_double_bits(narrow);
                }
                status = net_push(vm, frame, net_value(opcode == 0x22 && vm->pointer_size == 8 ? NET_VALUE_F32 : XXEMUL_DOTNET_VALUE_F, operand));
                break;
            }
            case 0x25: {
                if (!frame->count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "dup on empty evaluation stack");
                status = net_push(vm, frame, frame->stack[frame->count - 1]);
                break;
            }
            case 0x26:
                status = net_pop(vm, frame, &value);
                break;
            case 0x28: case 0x6f: case 0x73:
                status = net_call(vm, frame, operation);
                if (status == NET_FRAME_ENTERED) goto next_frame;
                frame->call_instance = NULL;
                break;
            case 0x2a: {
                if (frame->filter_clause) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ret inside exception filter");
                for (index = 0; index < method->clause_count; ++index) {
                    const xxemul_dotnet_exception_clause *clause = &method->clauses[index];
                    if (net_inside(pc, clause->try_offset, clause->try_length) || net_inside(pc, clause->handler_offset, clause->handler_length))
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ret cannot exit an exception region; use leave");
                }
                size_t expected = method->signature.return_type.element_type == 1 ? 0 : 1;
                if (frame->count != expected) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ret requires exactly %u evaluation stack values", (unsigned)expected);
                if (!expected) {
                    *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
                    NET_FRAME_RETURN(XXEMUL_STATUS_OK);
                }
                if (vm->pointer_size == 4 && method->signature.return_type.element_type == 12 &&
                    frame->stack[0].kind == XXEMUL_DOTNET_VALUE_F) {
                    /* The x86 CLR can return the live x87 value. Coercion
                     * still rounds actual storage and argument slots. */
                    *result = frame->stack[0];
                    NET_FRAME_RETURN(XXEMUL_STATUS_OK);
                }
                NET_FRAME_RETURN(net_coerce(vm, &method->signature.return_type, frame->stack[0], result));
            }
            case 0x2b: case 0x2c: case 0x2d: case 0x2e: case 0x2f:
            case 0x30: case 0x31: case 0x32: case 0x33: case 0x34:
            case 0x35: case 0x36: case 0x37: case 0x38: case 0x39:
            case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x3e:
            case 0x3f: case 0x40: case 0x41: case 0x42: case 0x43:
            case 0x44: {
                unsigned branch = opcode >= 0x38 ? opcode - 0x38 : opcode - 0x2b;
                answer = 1;
                if (branch == 1 || branch == 2) {
                    if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if (!net_integer(value) && value.kind != XXEMUL_DOTNET_VALUE_OBJECT)
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "conditional branch requires integer or reference");
                    if (value.kind == XXEMUL_DOTNET_VALUE_OBJECT && value.bits && !net_object_at(vm, value.bits))
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_ADDRESS_FAULT, "invalid branch object handle");
                    answer = branch == 1 ? !value.bits : !!value.bits;
                } else if (branch >= 3) {
                    unsigned relation = 0;
                    int unsign = branch >= 8, invert = 0;
                    if ((status = net_pop(vm, frame, &b)) != XXEMUL_STATUS_OK || (status = net_pop(vm, frame, &a)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    switch (branch) {
                        case 3: relation = 0; break;
                        case 4:
                            relation = 2;
                            invert = 1;
                            break;
                        case 5: relation = 1; break;
                        case 6:
                            relation = 1;
                            invert = 1;
                            break;
                        case 7: relation = 2; break;
                        case 8:
                            relation = 0;
                            invert = 1;
                            unsign = 0;
                            break;
                        case 9:
                            relation = 2;
                            invert = 1;
                            break;
                        case 10: relation = 1; break;
                        case 11:
                            relation = 1;
                            invert = 1;
                            break;
                        case 12: relation = 2; break;
                        default: NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid conditional branch");
                    }
                    /* >= and <= invert the complementary comparison. For floating
                       operands invert unordered as well to preserve ordered branches. */
                    if (invert && branch != 8 && net_floating(a.kind)) unsign = !unsign;
                    if ((status = net_compare(vm, a, b, relation, unsign, &answer)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if (invert) answer = !answer;
                }
                if (answer) {
                    status = net_branch(vm, cache, method->info.code_size, (int64_t)operand, &next);
                    if (status == XXEMUL_STATUS_OK) status = net_eh_branch(vm, method, pc, next, 0, frame->count);
                }
                break;
            }
            case 0x45: {
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (value.kind != XXEMUL_DOTNET_VALUE_I4) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "switch requires int32");
                if ((uint32_t)value.bits < operand) {
                    /* The decoder validated the size of the inline table. Each
                     * little-endian displacement is relative to the end of it. */
                    const uint8_t *entry = method->code + pc + 5u + (size_t)(uint32_t)value.bits * 4u;
                    int64_t target = (int64_t)next + net_s32(xxemul_dotnet_u32(entry));
                    status = net_branch(vm, cache, method->info.code_size, target, &next);
                    if (status == XXEMUL_STATUS_OK) status = net_eh_branch(vm, method, pc, next, 0, frame->count);
                }
                break;
            }
            case 0x10f: /* localloc */
                status = net_localloc(vm, frame);
                break;
            case 0x46: case 0x47: case 0x48: case 0x49: case 0x4a:
            case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f:
            case 0x50: case 0x51: case 0x52: case 0x53: case 0x54:
            case 0x55: case 0x56: case 0x57: case 0xdf: {
                status = net_indirect(vm, frame, opcode);
                break;
            }
            case 0x58: case 0x59: case 0x5a: case 0x5b: case 0x5c:
            case 0x5d: case 0x5e: case 0x5f: case 0x60: case 0x61:
            case 0x62: case 0x63: case 0x64: case 0xd6: case 0xd7:
            case 0xd8: case 0xd9: case 0xda: case 0xdb: {
                if ((status = net_pop(vm, frame, &b)) == XXEMUL_STATUS_OK && (status = net_pop(vm, frame, &a)) == XXEMUL_STATUS_OK &&
                    (status = xxemul_dotnet_vm_binary(vm, opcode, a, b, &value)) == XXEMUL_STATUS_OK)
                    status = net_push(vm, frame, value);
                break;
            }
            case 0x65: case 0x66: {
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (net_floating(value.kind) && opcode == 0x65) value.bits = net_double_bits(-net_double(value.bits));
                else if (net_integer(value)) value.bits = (opcode == 0x65 ? UINT64_C(0) - value.bits : ~value.bits) & net_mask(net_width(vm, value));
                else NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid unary numeric operand");
                status = net_push(vm, frame, value);
                break;
            }
            case 0x67: case 0x68: case 0x69: case 0x6a: case 0x6b:
            case 0x6c: case 0x6d: case 0x6e: case 0x76: case 0x82:
            case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
            case 0x88: case 0x89: case 0x8a: case 0x8b: case 0xb3:
            case 0xb4: case 0xb5: case 0xb6: case 0xb7: case 0xb8:
            case 0xb9: case 0xba: case 0xd1: case 0xd2: case 0xd3:
            case 0xd4: case 0xd5: case 0xe0: {
                if ((status = net_pop(vm, frame, &a)) == XXEMUL_STATUS_OK && (status = net_convert(vm, opcode, a, &value)) == XXEMUL_STATUS_OK)
                    status = net_push(vm, frame, value);
                break;
            }
            case 0x101: case 0x102: case 0x103: case 0x104: case 0x105: {
                if ((status = net_pop(vm, frame, &b)) == XXEMUL_STATUS_OK && (status = net_pop(vm, frame, &a)) == XXEMUL_STATUS_OK &&
                    (status = net_compare(vm, a, b,
                                          opcode == 0xfe01   ? 0
                                          : opcode <= 0xfe03 ? 1
                                                             : 2,
                                          opcode == 0xfe03 || opcode == 0xfe05, &answer)) == XXEMUL_STATUS_OK)
                    status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_I4, (unsigned)answer));
                break;
            }
            case 0x72: {
                uint32_t reference = operation->binding.string_reference;
                if (!reference) {
                    size_t bytes;
                    const net_object *object;
                    const char *text = xxemul_dotnet_user_string(vm->program, token, &bytes);
                    if (!text) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid user string token 0x%08x", token);
                    /* Only constants participate in literal interning. */
                    for (object = vm->literals; object; object = object->next_literal) {
                        if (object->length == bytes && !memcmp(object->string, text, bytes)) {
                            reference = object->literal_reference;
                            break;
                        }
                    }
                    if (!reference && (status = xxemul_dotnet_vm_new_string(vm, text, bytes, &reference)) != XXEMUL_STATUS_OK) {
                        status = net_allocation_failure(vm, status);
                        goto instruction_failed;
                    }
                    net_keep_literal(vm, reference);
                    operation->binding.string_reference = reference;
                }
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
                break;
            }
            case 0x74: case 0x75: {
                const char *name = operation->binding.type_name;
                net_object *object;
                if (!name) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid cast type token");
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (value.kind != XXEMUL_DOTNET_VALUE_OBJECT) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "cast requires reference");
                if (value.bits) {
                    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, name);
                    if ((status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if (type && net_nullable(type)) answer = object->kind == 3 && !strcmp(object->type_name, type->arguments->name);
                    else answer = net_object_assignable(vm, object, name, (uint16_t)(operation->operand >> 32));
                    if (answer < 0) NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown cast relationship: %s -> %s", object->type_name, name);
                    if (!answer) {
                        if (opcode == 0x74) {
                            status = xxemul_dotnet_vm_invalid_cast(vm, object->type_name, name);
                            goto instruction_failed;
                        }
                        value.bits = 0;
                    }
                }
                status = net_push(vm, frame, value);
                break;
            }
            case 0x7b: case 0x7c: case 0x7d: case 0x7e: case 0x7f: case 0x80:
                status = net_field(vm, frame, operation);
                break;
            case 0x8d: {
                const char *name = operation->binding.type_name;
                uint32_t reference;
                if (!name) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid newarr type token");
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if ((value.kind != XXEMUL_DOTNET_VALUE_I4 && value.kind != XXEMUL_DOTNET_VALUE_NATIVE) || value.bits > INT32_MAX) {
                    status = net_managed_fail(vm, "System.OverflowException");
                    goto instruction_failed;
                }
                if (vm->heap_roots && !vm->collect_blocked &&
                    value.bits > (vm->config.max_heap_bytes - vm->heap_bytes) / sizeof(xxemul_dotnet_value))
                    net_collect(vm);
                status = xxemul_dotnet_vm_new_array(vm, name, (size_t)value.bits, &reference);
                if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
                    NET_BODY_FAIL(vm, status, "unsupported array element type %s", name);
                if (status != XXEMUL_STATUS_OK) {
                    status = net_allocation_failure(vm, status);
                    goto instruction_failed;
                }
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
                break;
            }
            case 0x8e: {
                net_object *array;
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK || (status = net_require_object(vm, value, &array)) != XXEMUL_STATUS_OK)
                    goto instruction_failed;
                if (!net_is_array(array)) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ldlen requires an array");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, array->length));
                break;
            }
            case 0x8f: case 0x90: case 0x91: case 0x92: case 0x93: case 0x94:
            case 0x95: case 0x96: case 0x97: case 0x98: case 0x99:
            case 0x9a: case 0x9b: case 0x9c: case 0x9d: case 0x9e:
            case 0x9f: case 0xa0: case 0xa1: case 0xa2: case 0xa3:
            case 0xa4:
                status = net_array(vm, frame, operation);
                break;
            case 0xdd: case 0xde: {
                eh_transfer = 1;
                status = net_branch(vm, cache, method->info.code_size, (int64_t)operand, &next);
                if (status == XXEMUL_STATUS_OK) status = net_eh_branch(vm, method, pc, next, 1, frame->count);
                if (status == XXEMUL_STATUS_OK) {
                    int bind = !frame->transfer_count;
                    frame->count = 0;
                    if (method->clause_count) status = net_begin_transfer(vm, method, frame, pc, next, SIZE_MAX, 0, &next);
                    if (bind && status == XXEMUL_STATUS_OK)
                        operation->binding.method = frame->transfer_count ? frame->transfers[0].active_finally + 2 : 1;
                }
                break;
            }
            case 0x111:
                if (!frame->filter_clause || !net_in_filter(&method->clauses[frame->filter_clause - 1], pc) ||
                    frame->count != 1 || frame->stack[0].kind != XXEMUL_DOTNET_VALUE_I4)
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "endfilter requires one int32 inside an active filter");
                *result = frame->stack[0];
                NET_FRAME_RETURN(XXEMUL_STATUS_OK);
            case 0xdc: {
                eh_transfer = 1;
                if (!frame->transfer_count || frame->count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "endfinally requires an active handler and empty stack");
                {
                    size_t active = frame->transfers[frame->transfer_count - 1].active_finally;
                    if (active == SIZE_MAX || !net_inside(pc, method->clauses[active].handler_offset, method->clauses[active].handler_length))
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "endfinally outside its active handler");
                }
                status = net_continue_transfer(vm, method, frame, &next);
                if (status != XXEMUL_STATUS_OK) NET_FRAME_RETURN(status); /* Already searched this frame. */
                break;
            }
            case 0x7a: {
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (value.kind != XXEMUL_DOTNET_VALUE_OBJECT) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "throw requires an object reference");
                status = value.bits ? xxemul_dotnet_vm_raise(vm, (uint32_t)value.bits) : net_managed_fail(vm, "System.NullReferenceException");
                break;
            }
            case 0x11a: {
                size_t caught = SIZE_MAX;
                for (index = 0; index < method->clause_count; ++index) {
                    const xxemul_dotnet_exception_clause *clause = &method->clauses[index];
                    if (clause->flags <= 1 && frame->caught[index] && net_inside(pc, clause->handler_offset, clause->handler_length) &&
                        (caught == SIZE_MAX || clause->handler_length < method->clauses[caught].handler_length))
                        caught = index;
                }
                if (caught == SIZE_MAX) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "rethrow outside a catch handler");
                vm->exception_reference = frame->caught[caught];
                vm->exception_path = (net_exception_path){0};
                status = net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "managed exception rethrow");
                break;
            }
            case 0x106: {
                size_t target = operation->binding.method;
                net_closed_method *closed = NULL;
                if (target == SIZE_MAX) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid ldftn token");
                if ((token >> 24) == 43 || (vm->program->methods[target].owner_token >> 24) == 27 || frame->instance) {
                    status = net_bind_generic_call(vm, net_frame_context(frame), token, &target, &closed);
                    if (status != XXEMUL_STATUS_OK) break;
                }
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, closed ? closed->handle : token));
                break;
            }
            case 0x107: {
                net_object *object;
                size_t target = operation->binding.method;
                const xxemul_dotnet_method *slot;
                net_closed_method *closed = NULL;
                if (target == SIZE_MAX) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid ldvirtftn token");
                if ((token >> 24) == 43 || (vm->program->methods[target].owner_token >> 24) == 27 || frame->instance) {
                    status = net_bind_generic_call(vm, net_frame_context(frame), token, &target, &closed);
                    if (status != XXEMUL_STATUS_OK) break;
                }
                slot = closed ? &closed->method : &vm->program->methods[target];
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK ||
                    (status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) break;
                if (!slot->signature.has_this)
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ldvirtftn requires an instance method");
                status = net_require_assignable(vm, object, slot->info.type_name, 0);
                if (status == XXEMUL_STATUS_OK) {
                    if (closed || object->generic_dispatch)
                        status = net_generic_virtual_target(vm, object, target, &target, &closed);
                    else status = net_virtual_call_target(vm, object, target, &target);
                }
                if (status == XXEMUL_STATUS_OK)
                    status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, closed ? closed->handle : vm->program->methods[target].info.token));
                break;
            }
            case 0xd0: {
                if (!operation->binding.valid_token) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid ldtoken metadata handle");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, operand >> 32 ? operand >> 32 : token));
                break;
            }
            case 0x70: case 0x71: case 0x81: case 0x115:
                status = net_typed_indirect(vm, frame, opcode, operation->binding.type_name);
                break;
            case 0x116:
                if (!operation->binding.type_name) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid constrained. type token");
                frame->constrained_token = token;
                break;
            case 0x113: {
                net_operation following;
                uint32_t memory_opcode;
                if (next >= method->info.code_size || !net_decode_operation(method, next, &following))
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "volatile. requires a memory instruction");
                memory_opcode = net_opcode(&following);
                if (!(memory_opcode >= 0x46 && memory_opcode <= 0x57) && memory_opcode != 0xdf &&
                    memory_opcode != 0x71 && memory_opcode != 0x81 && memory_opcode != 0x7b &&
                    memory_opcode != 0x7d && memory_opcode != 0x7e && memory_opcode != 0x80)
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported volatile. memory instruction");
                /* Managed execution is single-threaded and memory accesses
                 * already complete in instruction order. */
                break;
            }
            case 0x11e: {
                net_operation following;
                if (next >= method->info.code_size || !net_decode_operation(method, next, &following) || net_opcode(&following) != 0x8f)
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "readonly. requires ldelema");
                frame->readonly_array = 1;
                break;
            }
            case 0x79: case 0x8c: case 0xa5: {
                const char *name = operation->binding.type_name;
                xxemul_dotnet_type type;
                net_object *object;
                if (!name) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid boxing type token");
                if (operand >> 48) type = (xxemul_dotnet_type){.element_type = (uint8_t)(operand >> 48), .name = (char *)name, .supported = 1};
                else type = net_named_type(vm, name);
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (!type.supported) NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported boxing type %s", name);
                if (net_nullable(&type)) {
                    static const xxemul_dotnet_type boolean = {.element_type = 2, .name = "System.Boolean", .supported = 1};
                    if (opcode == 0x8c) {
                        uint32_t reference;
                        status = xxemul_dotnet_vm_box(vm, name, value, &reference);
                        if (status == XXEMUL_STATUS_OK) status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
                    } else if (opcode == 0xa5 && value.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
                        xxemul_dotnet_value wrapped = net_value(NET_VALUE_STRUCT, 0), present = net_value(XXEMUL_DOTNET_VALUE_I4, 1);
                        if (value.bits) {
                            if ((status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) goto instruction_failed;
                            if (object->kind != 3 || strcmp(object->type_name, type.arguments->name)) {
                                status = net_managed_fail(vm, "System.InvalidCastException");
                                goto instruction_failed;
                            }
                            status = xxemul_dotnet_vm_struct_field(vm, &type, &wrapped, type.arguments, 1, 1, &object->boxed);
                            if (status == XXEMUL_STATUS_OK)
                                status = xxemul_dotnet_vm_struct_field(vm, &type, &wrapped, &boolean, 0, 1, &present);
                        }
                        if (status == XXEMUL_STATUS_OK) status = net_push(vm, frame, wrapped);
                    } else NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported nullable unbox opcode");
                    break;
                }
                if (net_type_kind(&type) == XXEMUL_DOTNET_VALUE_OBJECT) {
                    if (opcode == 0x79 || value.kind != XXEMUL_DOTNET_VALUE_OBJECT)
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid reference boxing operand");
                    if (opcode == 0xa5 && value.bits) {
                        if ((status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) break;
                        answer = net_object_assignable(vm, object, name, (uint16_t)(operation->operand >> 32));
                        if (answer < 0) NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown cast relationship: %s -> %s", object->type_name, name);
                        if (!answer) {
                            status = net_managed_fail(vm, "System.InvalidCastException");
                            break;
                        }
                    }
                    status = net_push(vm, frame, value);
                } else if (opcode == 0x8c) {
                    uint32_t reference;
                    if ((status = net_coerce(vm, &type, value, &a)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if ((status = net_add_object(vm, name, 3, &reference)) != XXEMUL_STATUS_OK) {
                        status = net_allocation_failure(vm, status);
                        goto instruction_failed;
                    }
                    vm->objects[reference - 1]->boxed = a;
                    status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
                } else {
                    if ((status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if (object->kind != 3 || (strcmp(object->type_name, name) && !net_unbox_equivalent(vm, object->type_name, name))) {
                        status = net_managed_fail(vm, "System.InvalidCastException");
                        goto instruction_failed;
                    }
                    if (opcode == 0x79) {
                        status = net_address_box(vm, object, &value);
                        if (status == XXEMUL_STATUS_OK) status = net_push(vm, frame, value);
                    } else status = net_load_slot(vm, frame, &type, object->boxed);
                }
                break;
            }
            case 0xc3: {
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (!net_floating(value.kind)) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ckfinite requires floating operand");
                if (!isfinite(net_double(value.bits))) {
                    status = net_managed_fail(vm, "System.ArithmeticException");
                    goto instruction_failed;
                }
                status = net_push(vm, frame, value);
                break;
            }
            case 0x11c: {
                unsigned alignment;
                size_t size = operation->binding.type_name ? net_size_of(vm, operation->binding.type_name, &alignment, 0) : 0;
                if (!size) NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "sizeof(%s)", operation->binding.type_name ? operation->binding.type_name : "?");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)size));
                break;
            }
            default:
                NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported CIL %s (0x%x) at IL_%04x in %s", xxbyte_dotnet_mnemonic(operation->mnemonic_id), opcode,
                             pc, method->info.selector ? method->info.selector : "?");
        }
    instruction_failed:
        if (status != XXEMUL_STATUS_OK) {
            /* Translate only managed allocation failures, after the allocator
             * has rolled back its incomplete object. Other limits stay fatal. */
            if (vm->limit_exit_code == NET_HEAP_EXIT && vm->out_of_memory && !vm->exception_reference &&
                (status == XXEMUL_STATUS_LIMIT_REACHED || status == XXEMUL_STATUS_OUT_OF_MEMORY)) {
                vm->limit_exit_code = 0;
                net_clear_exception_result(vm);
                status = xxemul_dotnet_vm_raise(vm, vm->out_of_memory);
            }
            if (!vm->exception_reference || !method->clause_count) NET_FRAME_RETURN(status);
            eh_transfer = 1;
            status = net_dispatch_exception(vm, method, frame, pc, &next);
            if (status != XXEMUL_STATUS_OK) NET_FRAME_RETURN(status);
        }
        if (!eh_transfer && method->clause_count && (next != sequential || next == method->info.code_size || (cache->boundaries[next] & NET_REGION_CHANGE)) &&
            (status = net_eh_fallthrough(vm, method, pc, next, frame->count)) != XXEMUL_STATUS_OK) NET_FRAME_RETURN(status);
        /* Branch legality depends on the stack only when entering a try.
         * A checked nonempty edge is also valid with an empty stack. */
        if (status == XXEMUL_STATUS_OK && !eh_transfer && method->clause_count && next != sequential && opcode >= 0x2b && opcode <= 0x44)
            operation->binding.method = frame->count ? 2 : 1;
        pc = next;
    }
    NET_FRAME_RETURN(net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "method falls off the end without ret"));
frame_complete:
    if (vm->exception_reference && completed_status == XXEMUL_STATUS_ADDRESS_FAULT && !frame->filter_clause)
        net_record_trace(vm, method_index, 0, frame->depth);
    {
        net_frame_storage *storage = net_frame_slot(vm, --vm->depth);
        while (frame->ranges) {
            net_pointer_range *range = frame->ranges;
            frame->ranges = range->next;
            free(range);
        }
        vm->frame_bytes -= frame->bytes;
        vm->stack_values -= frame->capacity;
        vm->callback_caller = frame->callback_restore;
        vm->frame = frame->caller;
        if (frame->allocation != storage->data) free(frame->allocation);
    }
    if (vm->frame != parent) {
        resuming = 1;
        goto next_frame;
    }
    if (completed_status == XXEMUL_STATUS_OK) *output = frame_value;
    return completed_status;
#undef NET_FRAME_RETURN
#undef NET_BODY_FAIL
}

static net_frame_storage *net_acquire_frame_slot(xxemul_dotnet_vm *vm)
{
    size_t index = vm->depth / NET_FRAME_PAGE_SIZE;
    if (vm->depth < NET_INLINE_FRAMES) return &vm->inline_frames[vm->depth];
    if (!vm->frame_pages[index]) vm->frame_pages[index] = calloc(NET_FRAME_PAGE_SIZE, sizeof(net_frame_storage));
    return net_frame_slot(vm, vm->depth);
}

static void *net_acquire_frame(xxemul_dotnet_vm *vm, net_frame_storage *storage, size_t bytes)
{
    if (storage->capacity >= bytes) return storage->data;
    /* A depth slot is inactive here. Reusing or growing it cannot move any
     * live argument or local that a callee can access through a byref. */
    if (bytes - storage->capacity <= vm->config.max_frame_bytes - vm->retained_frame_bytes) {
        void *grown = realloc(storage->data, bytes);
        if (grown) {
            vm->retained_frame_bytes += bytes - storage->capacity;
            storage->data = grown;
            storage->capacity = bytes;
            return grown;
        }
    }
    return malloc(bytes);
}
void xxemul_dotnet_vm_filter_intrinsics(xxemul_dotnet_vm *vm, xxemul_dotnet_intrinsic_filter filter)
{
    vm->intrinsic_filter = filter;
}

enum net_leaf_access {
    NET_LEAF_NONE, NET_LEAF_FIELD_READ, NET_LEAF_FIELD_WRITE, NET_LEAF_ELEMENT_READ, NET_LEAF_ELEMENT_WRITE,
};

static unsigned net_classify_leaf_access(const xxemul_dotnet_method *method, const net_operation *code)
{
    unsigned args = (unsigned)method->signature.parameter_count;
    unsigned return_type = method->signature.return_type.element_type;
    size_t stack = method->info.max_stack;
    uint32_t end = method->info.code_size;
    if (!code || !method->signature.has_this || net_opcode(code) != 0x02 || !method->signature.return_type.supported)
        return NET_LEAF_NONE;
    if (net_opcode(code + 1) == 0x7b) {
        if (!args && stack >= 1 && (return_type & ~1u) == 8 && net_opcode(code + 2) == 0x2a && code[2].next == end)
            return NET_LEAF_FIELD_READ;
        if (!args || net_opcode(code + 2) != 0x03) return NET_LEAF_NONE;
        if (args == 1 && stack >= 2 && (return_type & ~1u) == 8 && net_opcode(code + 3) == 0x94 &&
            net_opcode(code + 4) == 0x2a && code[4].next == end) return NET_LEAF_ELEMENT_READ;
        if (args == 2 && stack >= 3 && return_type == 1 && net_opcode(code + 3) == 0x04 && net_opcode(code + 4) == 0x9e &&
            net_opcode(code + 5) == 0x2a && code[5].next == end) return NET_LEAF_ELEMENT_WRITE;
    } else if (args == 1 && stack >= 2 && return_type == 1 && net_opcode(code + 1) == 0x03 && net_opcode(code + 2) == 0x7d &&
               net_opcode(code + 3) == 0x2a && code[3].next == end) {
        return NET_LEAF_FIELD_WRITE;
    }
    return NET_LEAF_NONE;
}

static void net_cache_scalar_leaf(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_code_cache *callee, size_t arguments)
{
    net_scalar_leaf leaf = {0};
    uint8_t stack[NET_SCALAR_REGISTERS];
    unsigned next_register = arguments > 2 ? (unsigned)arguments : 2, depth = 0, i;
    if (!callee->operations || method->local_count || !method->signature.return_type.supported ||
        (method->signature.return_type.element_type & ~1u) != 8 || sizeof(leaf) > NET_DECODED_LIMIT - vm->decoded_bytes)
        return;
    for (i = 0; i < UINT8_MAX; ++i) {
        const net_operation *operation = &callee->operations[i];
        uint32_t opcode = net_opcode(operation);
        unsigned slot;
        if (opcode == 0x2a) {
            if (operation->next != method->info.code_size || depth != 1 || !leaf.count) return;
            leaf.steps = (uint8_t)(i + 1);
            leaf.result = stack[0];
            callee->scalar_leaf = malloc(sizeof(leaf));
            if (callee->scalar_leaf) {
                *callee->scalar_leaf = leaf;
                vm->decoded_bytes += sizeof(leaf);
            }
            return;
        }
        if ((opcode >= 0x02 && opcode <= 0x05) || opcode == 0x0e || opcode == 0xfe09) {
            if (operation->operand >= arguments) return;
            slot = (unsigned)operation->operand;
            if (slot == 0 && method->signature.has_this) {
                net_operation *field = callee->operations + i + 1;
                if (leaf.field || operation->next >= method->info.code_size || net_opcode(field) != 0x7b ||
                    next_register == NET_SCALAR_REGISTERS) return;
                net_bind_operation(vm, method, field);
                if (!field->binding.field || !field->binding.field->type.supported ||
                    (field->binding.field->type.element_type & ~1u) != 8) return;
                slot = next_register++;
                leaf.field = field;
                leaf.field_register = (uint8_t)slot;
                ++i;
            }
        } else if (opcode >= 0x15 && opcode <= 0x20) {
            if (next_register == NET_SCALAR_REGISTERS) return;
            slot = next_register++;
            leaf.registers[slot] = (uint32_t)operation->operand;
        } else if ((opcode >= 0x58 && opcode <= 0x5a) || (opcode >= 0x5f && opcode <= 0x64)) {
            net_scalar_operation *binary;
            if (depth < 2 || next_register == NET_SCALAR_REGISTERS || leaf.count == NET_SCALAR_OPERATIONS) return;
            slot = next_register++;
            binary = &leaf.operations[leaf.count++];
            binary->opcode = (uint8_t)opcode;
            binary->right = stack[--depth];
            binary->left = stack[--depth];
            binary->destination = (uint8_t)slot;
        } else return;
        if (depth == NET_SCALAR_REGISTERS || depth == method->info.max_stack) return;
        stack[depth++] = (uint8_t)slot;
    }
}

static void net_cache_small_frame(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_code_cache *callee, size_t count)
{
    size_t i;
    unsigned references = 0;
    if (callee->small_frame || callee->intrinsic != 1 || method->clause_count || count > 3 || method->local_count > 2 ||
        method->signature.parameter_count > 2 || vm->debug || vm->config.trace_callback) return;
    for (i = 0; i < method->signature.parameter_count; ++i) {
        const xxemul_dotnet_type *parameter = &method->signature.parameters[i];
        if ((parameter->element_type & ~1u) == 8) continue;
        if (net_type_kind(parameter) != XXEMUL_DOTNET_VALUE_OBJECT || !callee->parameters[i]) return;
        references |= 1u << i;
    }
    for (i = 0; i < method->local_count; ++i)
        if ((method->locals[i].element_type & ~1u) != 8) return;
    if ((!method->signature.has_this && !callee->is_initializer) || callee->is_constructor) {
        size_t owner = net_initializer_owner(vm->program, method->owner_token);
        /* Success while a type initializer is running is provisional. */
        if (owner != SIZE_MAX && vm->class_states[owner] != 2) return;
    }
    callee->initial_local_kind = method->info.init_locals ? XXEMUL_DOTNET_VALUE_I4 : XXEMUL_DOTNET_VALUE_VOID;
    callee->reference_parameters = (uint8_t)references;
    if (!references) {
        callee->leaf_access = (uint8_t)net_classify_leaf_access(method, callee->operations);
        if (!callee->leaf_access) net_cache_scalar_leaf(vm, method, callee, count);
    }
    callee->small_frame = (uint8_t)(count + 1);
}

static int net_small_frame_arguments(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method,
                                     const net_code_cache *callee, const xxemul_dotnet_value *arguments, size_t count,
                                     int receiver_checked)
{
    size_t i = 0;
    if (count != (size_t)callee->small_frame - 1) return 0;
    if (method->signature.has_this) {
        if (!receiver_checked) {
            const net_object *object;
            if (arguments[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
            object = net_object_at(vm, arguments[0].bits);
            if (!object || net_cached_relation(vm, object->type_id, callee->receiver_id) != 1) return 0;
        }
        ++i;
    }
    if (callee->reference_parameters) {
        size_t parameter = 0;
        for (; i < count; ++i, ++parameter) {
            if (callee->reference_parameters & (1u << parameter)) {
                const net_object *object;
                if (arguments[i].kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
                if (!arguments[i].bits) continue;
                object = net_object_at(vm, arguments[i].bits);
                if (!object || net_cached_relation(vm, object->type_id, callee->parameters[parameter]) != 1) return 0;
            } else if (arguments[i].kind != XXEMUL_DOTNET_VALUE_I4 || arguments[i].bits > UINT32_MAX) return 0;
        }
        return 1;
    }
    for (; i < count; ++i)
        if (arguments[i].kind != XXEMUL_DOTNET_VALUE_I4 || arguments[i].bits > UINT32_MAX) return 0;
    return 1;
}

static int net_leaf_fits(const xxemul_dotnet_vm *vm, unsigned steps)
{
    const uint64_t *shared = vm->config.shared_instruction_budget;
    return vm->result->instructions < vm->config.max_instructions &&
           steps <= vm->config.max_instructions - vm->result->instructions && (!shared || *shared >= steps);
}

static void net_charge_leaf(xxemul_dotnet_vm *vm, const net_code_cache *callee, unsigned steps)
{
    vm->result->instructions += steps;
    vm->result->pc = callee->operations[steps - 2].next;
    if (vm->config.shared_instruction_budget) *vm->config.shared_instruction_budget -= steps;
}

static int net_execute_scalar_leaf(xxemul_dotnet_vm *vm, const net_code_cache *callee, const xxemul_dotnet_value *arguments,
                                   size_t argument_count, xxemul_dotnet_value *result)
{
    const net_scalar_leaf *leaf = callee->scalar_leaf;
    if (!net_leaf_fits(vm, leaf->steps) || !net_eval_scalar_leaf(vm, leaf, arguments, argument_count, result)) return 0;
    net_charge_leaf(vm, callee, leaf->steps);
    return 1;
}

/* A warm accessor can skip the frame only if its complete body fits the
 * remaining budget and its sole read or write can use the checked cache. */
static unsigned net_accessor_steps(const net_code_cache *callee)
{
    unsigned kind = callee->leaf_access;
    return kind == NET_LEAF_FIELD_READ ? 3u : kind == NET_LEAF_FIELD_WRITE ? 4u : kind == NET_LEAF_ELEMENT_READ ? 5u : 6u;
}

static int net_eval_accessor(xxemul_dotnet_vm *vm, const net_code_cache *callee, const xxemul_dotnet_value *arguments,
                             xxemul_dotnet_value *result)
{
    unsigned kind = callee->leaf_access;
    xxemul_dotnet_value value = arguments[0];
    const net_operation *field = callee->operations + (kind == NET_LEAF_FIELD_WRITE ? 2 : 1);
    if (!field->binding.field || !(uint16_t)(field->operand >> 32)) return 0;
    if (kind == NET_LEAF_FIELD_WRITE) {
        xxemul_dotnet_value pair[2] = {value, arguments[1]};
        if (!net_fast_field(vm, field, pair, 1)) return 0;
        value = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
    } else {
        if (!net_fast_field(vm, field, &value, 0)) return 0;
        if (kind == NET_LEAF_ELEMENT_WRITE) {
            net_object *array;
            if (value.kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
            array = net_object_at(vm, value.bits);
            if (!array || array->kind != 2 || arguments[1].bits >= array->length || (array->element_type.element_type & ~1u) != 8)
                return 0;
            array->elements[(size_t)arguments[1].bits] = arguments[2];
            value = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
        } else {
            if (kind == NET_LEAF_ELEMENT_READ && !net_fast_read_int_element(vm, &value, arguments + 1)) return 0;
            if (value.kind != XXEMUL_DOTNET_VALUE_I4) return 0;
            value.bits = (uint32_t)value.bits;
        }
    }
    *result = value;
    return 1;
}

static int net_execute_leaf_access(xxemul_dotnet_vm *vm, const net_code_cache *callee, const xxemul_dotnet_value *arguments,
                                   xxemul_dotnet_value *result)
{
    unsigned steps = net_accessor_steps(callee);
    if (!net_leaf_fits(vm, steps) || !net_eval_accessor(vm, callee, arguments, result)) return 0;
    net_charge_leaf(vm, callee, steps);
    return 1;
}

static xxemul_status net_enter_small_frame(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_method *method,
                                           const net_code_cache *callee, net_frame_storage *storage,
                                           const xxemul_dotnet_value *arguments, size_t count, size_t bytes)
{
    xxemul_dotnet_value *data = storage->data;
    net_frame *frame = &storage->frame;
    size_t i;
    /* A depth can last have held a closed method or an exception frame.
     * Only the allocation and its capacity belong to the pooled slot. */
    memset(frame, 0, sizeof(*frame));
    frame->caller = vm->frame;
    frame->location.method_index = index;
    frame->location.argument_count = count;
    frame->location.local_count = method->local_count;
    frame->arguments = data;
    frame->locals = data + count;
    frame->stack = frame->locals + method->local_count;
    frame->allocation = data;
    frame->capacity = method->info.max_stack;
    frame->bytes = bytes;
    frame->callback_restore = vm->callback_caller;
    if (count > 0) data[0] = arguments[0];
    if (count > 1) data[1] = arguments[1];
    if (count > 2) data[2] = arguments[2];
    for (i = 0; i < method->local_count; ++i)
        frame->locals[i] = net_value((xxemul_dotnet_value_kind)callee->initial_local_kind, 0);
    frame->depth = ++vm->depth;
    vm->frame_bytes += bytes;
    vm->stack_values += frame->capacity;
    vm->frame = frame;
    return NET_FRAME_ENTERED;
}

static xxemul_status net_enter_full_frame(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                            size_t argument_count, xxemul_dotnet_value *result, int receiver_checked,
                                            net_closed_method *instance)
{
    const xxemul_dotnet_method *method = instance ? &instance->method : &vm->program->methods[index];
    net_code_cache *callee = instance ? &instance->cache : &vm->code_cache[index];
    net_frame *frame;
    net_frame_storage *storage;
    size_t count, bytes, i;
    xxemul_status status;
    if (!callee->signature_checked) {
        if (!method->signature.supported || method->signature.generic || method->signature.vararg || method->signature.explicit_this)
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported method signature: %s", method->info.selector);
        {
            const xxemul_dotnet_class *owner = net_method_owner(vm, index);
            if (!instance && owner && owner->is_generic)
                return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "missing type arguments for %s", owner->name);
        }
        for (i = 0; i < method->signature.parameter_count && i < sizeof(callee->parameters) / sizeof(*callee->parameters); ++i) {
            const xxemul_dotnet_type *type = &method->signature.parameters[i];
            if (net_type_kind(type) == XXEMUL_DOTNET_VALUE_OBJECT && type->name)
                callee->parameters[i] = net_stable_type_id(vm, type->name);
        }
        for (i = 0; i < method->signature.parameter_count; ++i)
            if (method->signature.parameters[i].element_type == 17) callee->value_storage = 1;
        for (i = 0; i < method->local_count; ++i)
            if (method->locals[i].element_type == 17) callee->value_storage = 1;
        if (method->signature.return_type.element_type == 17) callee->value_storage = 1;
        callee->is_initializer = (uint8_t)(!method->signature.has_this && method->info.name && !strcmp(method->info.name, ".cctor"));
        callee->is_constructor = (uint8_t)(method->signature.has_this && method->info.name && !strcmp(method->info.name, ".ctor"));
        callee->signature_checked = 1;
    }
    count = method->signature.parameter_count + (method->signature.has_this ? 1u : 0u);
    if (argument_count != count)
        return net_fail(vm, XXEMUL_STATUS_INVALID_ARGUMENT, "method expects %u arguments, received %u", (unsigned)count, (unsigned)argument_count);
    if (method->signature.has_this && !receiver_checked) {
        const xxemul_dotnet_class *owner = net_method_owner(vm, index);
        if ((owner && owner->is_value_type) ||
            (instance && instance->context.owner && net_type_kind(&instance->context.owner->type) == NET_VALUE_STRUCT)) {
            const xxemul_dotnet_type *receiver;
            if (!net_managed_slot(vm, arguments[0], &receiver) || net_type_kind(receiver) != NET_VALUE_STRUCT ||
                strcmp(receiver->name, method->info.type_name))
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "value type method requires a %s address", method->info.type_name);
        } else {
            net_object *object;
            if ((status = net_require_object(vm, arguments[0], &object)) != XXEMUL_STATUS_OK) return status;
            if (!callee->receiver_id) callee->receiver_id = net_stable_type_id(vm, method->info.type_name);
            if ((status = net_require_assignable(vm, object, method->info.type_name, callee->receiver_id)) != XXEMUL_STATUS_OK) return status;
        }
    }
    if (!callee->intrinsic)
        callee->intrinsic = (uint8_t)(vm->config.intrinsic_callback &&
            (!vm->intrinsic_filter || vm->intrinsic_filter(vm->config.intrinsic_context, &method->info)) ? 2 : 1);
    if (callee->intrinsic == 2) {
        xxemul_dotnet_value scratch[8], *copy = NULL;
        const xxemul_dotnet_value *passed = arguments;
        int handled = 0;
        for (i = 0; i < count; ++i) {
            if (arguments[i].kind == NET_VALUE_F32) {
                if (count > (vm->config.max_frame_bytes - vm->frame_bytes) / sizeof(*copy))
                    return net_frame_limit(vm, "intrinsic argument buffer exceeds frame budget");
                copy = count <= sizeof(scratch) / sizeof(*scratch) ? scratch : malloc(count * sizeof(*copy));
                if (!copy) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
                memcpy(copy, arguments, count * sizeof(*copy));
                for (; i < count; ++i) copy[i].kind = net_public_kind(copy[i].kind);
                passed = copy;
                break;
            }
        }
        *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
        ++vm->depth; /* Native intrinsics cannot bypass the shared reentry cap. */
        {
            net_native_roots roots = {passed, count, vm->native_roots};
            vm->native_roots = &roots;
            status = vm->config.intrinsic_callback(vm->config.intrinsic_context, vm, &method->info, passed, count, result, &handled);
            vm->native_roots = roots.previous;
        }
        if (handled && vm->exception_reference) net_record_library(vm, index, passed, count, vm->depth);
        --vm->depth;
        if (copy && copy != scratch) free(copy);
        if (handled) {
            if (vm->exception_reference && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_ADDRESS_FAULT;
            if (status != XXEMUL_STATUS_OK) return net_fail(vm, status, "intrinsic method failed: %s", method->info.selector);
            {
                xxemul_dotnet_value returned = *result;
                return net_coerce(vm, &method->signature.return_type, returned, result);
            }
        }
        if (status != XXEMUL_STATUS_OK || vm->exception_reference) {
            vm->exception_reference = 0;
            return net_fail(vm, status != XXEMUL_STATUS_OK ? status : XXEMUL_STATUS_DECODE_ERROR, "unhandled intrinsic modified execution state");
        }
    }
    if (callee->frame_bytes) bytes = callee->frame_bytes - 1;
    else {
        if (method->info.has_exception_handlers && !method->clause_count) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "exception metadata is missing");
        if (count > SIZE_MAX - method->local_count || count + method->local_count > SIZE_MAX - method->info.max_stack ||
            count + method->local_count + method->info.max_stack > SIZE_MAX / sizeof(xxemul_dotnet_value))
            return net_frame_limit(vm, "CIL frame size overflow");
        bytes = (count + method->local_count + method->info.max_stack) * sizeof(xxemul_dotnet_value);
        if (method->clause_count) {
            size_t extra;
            if (method->clause_count == SIZE_MAX || method->clause_count + 1 > SIZE_MAX / sizeof(net_transfer))
                return net_frame_limit(vm, "exception frame size overflow");
            extra = (method->clause_count + 1) * sizeof(net_transfer);
            if (method->clause_count > (SIZE_MAX - extra) / sizeof(uint32_t) || bytes > SIZE_MAX - extra - method->clause_count * sizeof(uint32_t))
                return net_frame_limit(vm, "exception frame size overflow");
            bytes += extra + method->clause_count * sizeof(uint32_t);
        }
        if (bytes != SIZE_MAX) callee->frame_bytes = bytes + 1;
    }
    if (bytes > vm->config.max_frame_bytes - vm->frame_bytes) return net_frame_limit(vm, "CIL frame byte limit reached");
    if (method->info.max_stack > vm->config.max_stack_values - vm->stack_values) return net_frame_limit(vm, "CIL stack slot limit reached");
    if (vm->bcl_calls && callee->intrinsic == 1 && (callee->bcl_binding >> 24) == XXEMUL_DOTNET_EXCEPTION_MESSAGE_CTOR &&
        count == 2 && arguments[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        const net_object *message = net_object_at(vm, arguments[1].bits);
        /* Once the BCL binds the base constructor, its only effect is to
         * store the message. Keep the receiver and frame budget checks. */
        if (message && message->kind == 1) {
            ++*vm->bcl_calls;
            xxemul_dotnet_vm_set_exception(vm, (uint32_t)arguments[0].bits, (uint32_t)arguments[1].bits, 0);
            *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
            return XXEMUL_STATUS_OK;
        }
    }
    storage = net_acquire_frame_slot(vm);
    if (!storage) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    frame = &storage->frame;
    *frame = (net_frame){0};
    frame->instance = instance;
    frame->arguments = (xxemul_dotnet_value *)net_acquire_frame(vm, storage, bytes ? bytes : 1);
    if (!frame->arguments) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    frame->allocation = frame->arguments;
    frame->locals = frame->arguments + count;
    frame->stack = frame->locals + method->local_count;
    frame->capacity = method->info.max_stack;
    if (method->clause_count) {
        frame->transfers = (net_transfer *)(frame->stack + method->info.max_stack);
        frame->transfer_capacity = method->clause_count + 1;
        frame->caught = (uint32_t *)(frame->transfers + frame->transfer_capacity);
        memset(frame->caught, 0, method->clause_count * sizeof(*frame->caught));
    }
    vm->frame_bytes += bytes;
    vm->stack_values += frame->capacity;
    ++vm->depth;
    if (method->signature.has_this) frame->arguments[0] = arguments[0];
    status = XXEMUL_STATUS_OK;
    for (i = 0; i < method->signature.parameter_count; ++i) {
        size_t offset = i + (method->signature.has_this ? 1u : 0u);
        const xxemul_dotnet_type *type = &method->signature.parameters[i];
        xxemul_dotnet_value input = arguments[offset];
        if (input.kind == XXEMUL_DOTNET_VALUE_I4 && type->supported && (type->element_type == 8 || type->element_type == 9)) {
            frame->arguments[offset] = net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)input.bits);
        } else {
            uint16_t id = i < sizeof(callee->parameters) / sizeof(*callee->parameters) ? callee->parameters[i] : 0;
            status = net_coerce_type(vm, type, id, input, &frame->arguments[offset]);
        }
        if (status != XXEMUL_STATUS_OK) break;
    }
    if (status == XXEMUL_STATUS_OK)
        for (i = 0; i < method->local_count; ++i) {
            if (!method->locals[i].supported) {
                status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported local type %s", method->locals[i].name);
                break;
            }
            frame->locals[i] = net_value(method->info.init_locals ? net_storage_kind(vm, &method->locals[i]) : XXEMUL_DOTNET_VALUE_VOID, 0);
        }
    if (status == XXEMUL_STATUS_OK && ((!method->signature.has_this && !callee->is_initializer) || callee->is_constructor))
        status = net_initialize_type(vm, method->owner_token, 0, instance ? instance->context.owner : NULL);
    if (status == XXEMUL_STATUS_OK) {
        if (method->local_reference && !method->info.is_defined) {
            status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved local method reference: %s", method->info.selector);
        } else if (!method->info.is_executable || !method->code) {
            if (!vm->config.external_callback)
                status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "external method requires callback: %s", method->info.selector);
            else {
                uint32_t library = 0;
                *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
                for (i = 0; i < count; ++i) frame->arguments[i].kind = net_public_kind(frame->arguments[i].kind);
                if (!callee->failures) callee->failures = vm->bcl_calls ? xxemul_dotnet_library_failures(&vm->program->methods[index].info) : UINT32_MAX;
                if (callee->failures != UINT32_MAX)
                    status = xxemul_dotnet_library_check(vm->config.external_context, vm, callee->failures, frame->arguments, count, &library);
                if (status == XXEMUL_STATUS_OK) {
                    net_native_roots roots = {frame->arguments, count, vm->native_roots};
                    vm->native_roots = &roots;
                    status = vm->config.external_callback(vm->config.external_context, vm, &method->info, frame->arguments, count, result);
                    vm->native_roots = roots.previous;
                }
                /* Host buffers can grow while managed usage stays small.
                 * Request a sweep after the callback's scratch is gone. */
                if (vm->heap_roots && vm->bcl_native_bytes && *vm->bcl_native_bytes >= vm->native_collect_at)
                    vm->collect_at = 0;
                if (vm->exception_reference) {
                    if (library) net_record_trace(vm, index, library, vm->depth);
                    else net_record_library(vm, index, frame->arguments, count, vm->depth);
                }
                if (vm->exception_reference && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_ADDRESS_FAULT;
                if (status != XXEMUL_STATUS_OK) status = net_fail(vm, status, "external callback failed: %s", method->info.selector);
                else {
                    xxemul_dotnet_value returned = *result;
                    status = net_coerce(vm, &method->signature.return_type, returned, result);
                }
            }
        } else if (((callee->boundaries && callee->status == XXEMUL_STATUS_OK) || (status = net_prepare_code(vm, method, callee)) == XXEMUL_STATUS_OK) &&
                   (callee->entry_checked || (status = net_entry_initializers(vm, method, callee)) == XXEMUL_STATUS_OK)) {
            if (!instance) net_cache_small_frame(vm, method, callee, count);
            frame->caller = vm->frame;
            frame->location.method_index = index;
            frame->location.argument_count = count;
            frame->location.local_count = method->local_count;
            frame->bytes = bytes;
            frame->depth = vm->depth;
            vm->frame = frame;
            return NET_FRAME_ENTERED;
        }
    }
    --vm->depth;
    vm->frame_bytes -= bytes;
    vm->stack_values -= frame->capacity;
    if (frame->allocation != storage->data) free(frame->allocation);
    return status;
}

static xxemul_status net_enter_call(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                     size_t argument_count, xxemul_dotnet_value *result, int receiver_checked)
{
    const net_code_cache *callee = &vm->code_cache[index];
    vm->result->method_index = index;
    vm->result->pc = 0;
    if (vm->depth >= vm->config.max_call_depth) return net_frame_limit(vm, "CIL call depth limit reached");
    if (callee->small_frame) {
        const xxemul_dotnet_method *method = &vm->program->methods[index];
        net_frame_storage *storage = net_frame_slot(vm, vm->depth);
        size_t bytes = callee->frame_bytes - 1;
        if (storage && storage->data && bytes <= storage->capacity && bytes <= vm->config.max_frame_bytes - vm->frame_bytes &&
            method->info.max_stack <= vm->config.max_stack_values - vm->stack_values &&
            net_small_frame_arguments(vm, method, callee, arguments, argument_count, receiver_checked)) {
            if (callee->leaf_access && net_execute_leaf_access(vm, callee, arguments, result)) return XXEMUL_STATUS_OK;
            if (callee->scalar_leaf && net_execute_scalar_leaf(vm, callee, arguments, argument_count, result)) return XXEMUL_STATUS_OK;
            return net_enter_small_frame(vm, index, method, callee, storage, arguments, argument_count, bytes);
        }
    }
    return net_enter_full_frame(vm, index, arguments, argument_count, result, receiver_checked, NULL);
}

static xxemul_status net_enter_closed_call(xxemul_dotnet_vm *vm, net_closed_method *instance, const xxemul_dotnet_value *arguments,
                                             size_t argument_count, xxemul_dotnet_value *result, int receiver_checked)
{
    vm->result->method_index = instance->index;
    vm->result->pc = 0;
    if (vm->depth >= vm->config.max_call_depth) return net_frame_limit(vm, "CIL call depth limit reached");
    return net_enter_full_frame(vm, instance->index, arguments, argument_count, result, receiver_checked, instance);
}

/* Native code in the middle of a managed recursion (Invoke, dynamic, Select,
 * Sort) recurses on the host stack too. The host's own stack has room for only
 * about a hundred levels, so deep ones go on with the stack of a new thread,
 * while this one waits for it. */
typedef struct net_reentry {
    xxemul_dotnet_vm *vm;
    size_t index, count; /* of a method and its arguments, or the clause of a filter */
    const xxemul_dotnet_value *arguments;
    xxemul_dotnet_value *result;
    net_closed_method *instance;
    net_frame *searched;
    int *matched;
    int receiver_checked;
} net_reentry;

typedef struct net_stack_call {
    xxemul_dotnet_vm *vm;
    xxemul_status (*call)(void *);
    void *context;
    xxemul_status status;
} net_stack_call;

static int net_stack_thread(void *context)
{
    net_stack_call *entry = (net_stack_call *)context;
    entry->vm->stack_start = (uintptr_t)&entry;
    entry->vm->stack_limit = NET_STACK_BYTES - NET_STACK_RESERVE;
    entry->status = entry->call(entry->context);
    return 0;
}

xxemul_status xxemul_dotnet_vm_with_stack(xxemul_dotnet_vm *vm, xxemul_status (*call)(void *), void *context)
{
    net_stack_call entry = {vm, call, context, XXEMUL_STATUS_OK};
    const uintptr_t here = (uintptr_t)&entry, start = vm->stack_start;
    const size_t limit = vm->stack_limit;
    if (!vm->native_reentry_depth) {
        vm->stack_start = here;
        vm->stack_limit = NET_FIRST_STACK_BYTES;
    } else if ((here < start ? start - here : here - start) > limit) {
        xx_thread_t *thread = xx_thread_create_ex(net_stack_thread, &entry, NET_STACK_BYTES);
        if (!thread) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        const int joined = xx_thread_join(thread, NULL);
        vm->stack_start = start;
        vm->stack_limit = limit;
        return joined ? entry.status : net_fail(vm, XXEMUL_STATUS_IO_ERROR, "cannot wait for the thread of a deep call");
    }
    return call(context);
}

static xxemul_status net_run_filter_here(xxemul_dotnet_vm *vm, net_frame *searched, size_t clause, int *matched)
{
    const xxemul_dotnet_method *method = net_frame_method(vm, searched);
    net_frame *parent = vm->frame, *boundary = vm->exception_boundary, *frame;
    net_frame_storage *storage;
    xxemul_dotnet_result saved = *vm->result;
    xxemul_dotnet_value outcome, *data;
    xxemul_status status;
    uint32_t exception = vm->exception_reference;

    /* The filter executes with the original locals and arguments, and an
     * independent evaluation stack. Suspended frames stay live for byrefs. */
    net_clear_exception_result(vm);
    if (vm->depth >= vm->config.max_call_depth ||
        searched->bytes > vm->config.max_frame_bytes - vm->frame_bytes ||
        searched->capacity > vm->config.max_stack_values - vm->stack_values)
        return net_frame_limit(vm, "exception filter exceeds frame budget");
    if (!searched->capacity) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "exception filter has an empty stack allocation");
    storage = net_acquire_frame_slot(vm);
    if (!storage) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    data = net_acquire_frame(vm, storage, searched->bytes);
    if (!data) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    frame = &storage->frame;
    *frame = (net_frame){
        .caller = parent, .location = searched->location, .arguments = searched->arguments, .locals = searched->locals,
        .allocation = data, .stack = data, .count = 1, .capacity = searched->capacity, .bytes = searched->bytes,
        .callback_restore = vm->callback_caller, .filter_clause = clause + 1,
        .transfer_capacity = method->clause_count + 1, .instance = searched->instance
    };
    frame->location.pc = method->clauses[clause].class_token_or_filter_offset;
    frame->stack[0] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, exception);
    frame->transfers = (net_transfer *)(frame->stack + frame->capacity);
    frame->caught = (uint32_t *)(frame->transfers + frame->transfer_capacity);
    memset(frame->caught, 0, method->clause_count * sizeof(*frame->caught));
    vm->exception_boundary = parent;
    vm->frame = frame;
    vm->frame_bytes += frame->bytes;
    vm->stack_values += frame->capacity;
    ++vm->depth;
    ++vm->native_reentry_depth;
    ++vm->collect_blocked;
    status = net_run_frames(vm, parent, &outcome);
    --vm->collect_blocked;
    --vm->native_reentry_depth;
    vm->exception_boundary = boundary;
    if (status != XXEMUL_STATUS_OK &&
        (status != XXEMUL_STATUS_ADDRESS_FAULT || !vm->exception_reference)) {
        vm->exception_reference = 0;
        return status;
    }
    *matched = status == XXEMUL_STATUS_OK && outcome.bits == 1;
    saved.instructions = vm->result->instructions;
    *vm->result = saved;
    vm->exception_reference = exception;
    vm->exception_path = (net_exception_path){0};
    return XXEMUL_STATUS_OK;
}

/* Managed calls suspend their caller's evaluation stack in a stable frame.
 * Native providers and synchronous class initialization can reenter this
 * driver under a separate bound. They see exceptions at their own boundary. */
static xxemul_status net_execute_here(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                     size_t argument_count, xxemul_dotnet_value *result, int receiver_checked,
                                     net_closed_method *instance)
{
    net_frame *parent = vm->frame, *boundary = vm->exception_boundary;
    size_t callback_caller = vm->callback_caller;
    unsigned safe = vm->callback_safe;
    uint32_t blocked = vm->native_reentry_depth && !safe;
    xxemul_status status;
    ++vm->native_reentry_depth;
    vm->collect_blocked += blocked;
    vm->callback_safe = 0;
    vm->exception_boundary = parent;
    status = instance ? net_enter_closed_call(vm, instance, arguments, argument_count, result, receiver_checked) :
                        net_enter_call(vm, index, arguments, argument_count, result, receiver_checked);
    if (status == NET_FRAME_ENTERED) {
        vm->frame->callback_restore = callback_caller;
        status = net_run_frames(vm, parent, result);
    }
    vm->exception_boundary = boundary;
    if (vm->exception_reference) vm->exception_path = (net_exception_path){0};
    vm->callback_safe = safe;
    vm->collect_blocked -= blocked;
    --vm->native_reentry_depth;
    return status;
}

static xxemul_status net_reentry_run(void *context)
{
    net_reentry *entry = (net_reentry *)context;
    if (entry->searched) return net_run_filter_here(entry->vm, entry->searched, entry->index, entry->matched);
    return net_execute_here(entry->vm, entry->index, entry->arguments, entry->count, entry->result, entry->receiver_checked, entry->instance);
}

static xxemul_status net_reenter(net_reentry *entry)
{
    if (entry->vm->native_reentry_depth >= NET_NATIVE_REENTRY_LIMIT) return net_frame_limit(entry->vm, "CIL native reentry limit reached");
    return xxemul_dotnet_vm_with_stack(entry->vm, net_reentry_run, entry);
}

static xxemul_status net_run_filter(xxemul_dotnet_vm *vm, net_frame *searched, size_t clause, int *matched)
{
    net_reentry entry = {.vm = vm, .index = clause, .searched = searched, .matched = matched};
    return net_reenter(&entry);
}

static xxemul_status net_execute_context(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                        size_t argument_count, xxemul_dotnet_value *result, int receiver_checked,
                                        net_closed_method *instance)
{
    net_reentry entry = {.vm = vm, .index = index, .count = argument_count, .arguments = arguments, .result = result,
                         .instance = instance, .receiver_checked = receiver_checked};
    return net_reenter(&entry);
}

static xxemul_status net_execute_call(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                     size_t argument_count, xxemul_dotnet_value *result, int receiver_checked)
{
    return net_execute_context(vm, index, arguments, argument_count, result, receiver_checked, NULL);
}

int xxemul_dotnet_vm_delegate_item(xxemul_dotnet_vm *vm, uint32_t reference, size_t number, size_t *length, xxemul_dotnet_value *item,
                                   xxemul_dotnet_value *target, size_t *index, const xxemul_dotnet_method **method)
{
    const net_object *list = net_object_at(vm, reference), *entry;
    net_closed_method *closed;
    if (!list || list->kind != NET_OBJECT_DELEGATE) return 0;
    *length = list->length ? list->length : 1;
    if (number >= *length) return 0;
    *item = net_delegate_item(net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference), list, number);
    entry = net_object_at(vm, item->bits);
    closed = entry->throw_pc ? net_closed_method_handle(vm, entry->throw_pc) : NULL;
    *target = entry->boxed;
    *index = entry->delegate_method;
    *method = closed ? &closed->method : &vm->program->methods[entry->delegate_method];
    return 1;
}

xxemul_status xxemul_dotnet_vm_create_delegate(xxemul_dotnet_vm *vm, const char *type, xxemul_dotnet_value target, size_t index,
                                               const xxemul_dotnet_method *closed, xxemul_dotnet_value *out)
{
    uint32_t reference, handle = 0;
    net_object *object;
    xxemul_status status;
    if (closed) {
        const net_closed_method *method = (const net_closed_method *)(const void *)((const char *)closed - offsetof(net_closed_method, method));
        handle = method->handle;
        index = method->index;
    } else if (target.bits && vm->program->methods[index].signature.has_this && (vm->program->methods[index].info.flags & 0x40)) {
        const net_object *receiver = net_object_at(vm, target.bits);
        if (receiver) index = net_virtual_target(vm, index, receiver);
    }
    status = net_add_object(vm, type, NET_OBJECT_DELEGATE, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    object = net_object_at(vm, reference);
    object->boxed = target;
    object->delegate_method = index;
    object->throw_pc = handle;
    *out = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_dotnet_vm_invoke_delegate(xxemul_dotnet_vm *vm, uint32_t reference, const xxemul_dotnet_value *arguments,
                                              size_t count, xxemul_dotnet_value *result)
{
    const net_object *list = net_object_at(vm, reference);
    size_t i, length;
    if (!list) return net_managed_fail(vm, "System.ArgumentNullException");
    if (list->kind != NET_OBJECT_DELEGATE || count > 16)
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported native invocation of delegate");
    length = list->length ? list->length : 1;
    for (i = 0; i < length; ++i) {
        xxemul_dotnet_value item = net_delegate_item(net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference), list, i);
        const net_object *entry = net_object_at(vm, item.bits);
        net_closed_method *closed = entry->throw_pc ? net_closed_method_handle(vm, entry->throw_pc) : NULL;
        const xxemul_dotnet_method *method = closed ? &closed->method : &vm->program->methods[entry->delegate_method];
        xxemul_dotnet_value passed[17];
        size_t receiver = method->signature.has_this ? 1u : 0u;
        xxemul_status status;
        if (method->signature.parameter_count != count)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "delegate argument count does not match target");
        if (receiver) {
            net_object *object = net_object_at(vm, entry->boxed.bits);
            passed[0] = entry->boxed;
            if (object && object->kind == 3 && object->boxed.kind == NET_VALUE_STRUCT) {
                status = net_address_box(vm, object, &passed[0]);
                if (status != XXEMUL_STATUS_OK) return status;
            }
        }
        if (count) memcpy(passed + receiver, arguments, count * sizeof(*passed));
        status = net_execute_context(vm, entry->delegate_method, passed, count + receiver, result, 0, closed);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

void xxemul_dotnet_vm_clear_exception(xxemul_dotnet_vm *vm)
{
    net_clear_exception_result(vm);
}

/* A method of a structure takes the address of the value in its box. */
static xxemul_status net_execute_member(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments, size_t count,
                                        xxemul_dotnet_value *result, net_closed_method *instance)
{
    net_object *object = count && arguments[0].kind == XXEMUL_DOTNET_VALUE_OBJECT && vm->program->methods[index].signature.has_this ?
                         net_object_at(vm, arguments[0].bits) : NULL;
    const xxemul_dotnet_class *owner = object && object->kind == 3 ? net_class_token(vm->program, vm->program->methods[index].owner_token) : NULL;
    xxemul_dotnet_value *copy;
    xxemul_status status;
    if (!owner || !owner->is_value_type) return net_execute_context(vm, index, arguments, count, result, 0, instance);
    copy = malloc(count * sizeof(*copy));
    if (!copy) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(copy, arguments, count * sizeof(*copy));
    status = net_address_box(vm, object, copy);
    if (status == XXEMUL_STATUS_OK) status = net_execute_context(vm, index, copy, count, result, 0, instance);
    free(copy);
    return status;
}

xxemul_status xxemul_dotnet_vm_invoke_member(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                            size_t count, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_method *method;
    if (index >= vm->program->method_def_count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    method = &vm->program->methods[index];
    if (count && arguments[0].kind == XXEMUL_DOTNET_VALUE_OBJECT && method->signature.has_this && (method->info.flags & 0x40)) {
        const net_object *object = net_object_at(vm, arguments[0].bits);
        const xxemul_dotnet_class *owner = net_method_owner(vm, index);
        if (object && owner && (owner->flags & 0x20)) {
            int is_interface, cacheable = 1;
            index = net_interface_target(vm, object, index, net_class_named(vm, object->type_name), &is_interface, &cacheable);
            if (index == SIZE_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else if (object) index = net_virtual_target(vm, index, object);
    }
    return net_execute_member(vm, index, arguments, count, result, NULL);
}

xxemul_status xxemul_dotnet_vm_invoke_member_of(xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                                const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result)
{
    net_type_context context = {net_closed_type_named(vm, owner), NULL, 0};
    const net_object *object = count && arguments[0].kind == XXEMUL_DOTNET_VALUE_OBJECT ? net_object_at(vm, arguments[0].bits) : NULL;
    net_closed_method *instance = NULL;
    xxemul_status status;
    if (index >= vm->program->method_def_count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!context.owner && !(object && object->generic_dispatch))
        return xxemul_dotnet_vm_invoke_member(vm, index, arguments, count, result);
    if (context.owner) {
        status = net_close_method(vm, index, &context, &instance);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (object && vm->program->methods[index].signature.has_this) {
        status = net_generic_virtual_target(vm, object, index, &index, &instance);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_execute_member(vm, index, arguments, count, result, instance);
}

static xxemul_status net_async_move_next(xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value receiver)
{
    static const char interface[] = "System.Runtime.CompilerServices.IAsyncStateMachine";
    const xxemul_dotnet_class *type = net_class_named(vm, name);
    xxemul_dotnet_value ignored;
    uint32_t row;
    int cacheable = 1;
    if (!type || (type->token >> 24) != 2 || type->is_generic ||
        net_assignable(vm, type->name, interface, &cacheable) != 1)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (row = type->first_method_impl; row; row = vm->program->method_impls[row - 1].next) {
        const xxemul_dotnet_method_impl *edge = &vm->program->method_impls[row - 1];
        size_t slot = xxemul_dotnet_resolve_token(vm->program, edge->declaration_token);
        size_t body = xxemul_dotnet_resolve_token(vm->program, edge->body_token);
        if (slot < vm->program->method_count && body < vm->program->method_def_count) {
            const xxemul_dotnet_method_info *declared = &vm->program->methods[slot].info;
            if (!strcmp(declared->type_name, interface) && !strcmp(declared->name, "MoveNext") &&
                !strcmp(declared->signature, "()System.Void"))
                return net_execute_context(vm, body, &receiver, 1, &ignored, 0, NULL);
        }
    }
    for (row = 0; row < vm->program->method_def_count; ++row) {
        size_t index = row;
        if (vm->program->methods[index].owner_token == type->token && vm->program->methods[index].signature.has_this &&
            !strcmp(vm->program->methods[index].info.name, "MoveNext") &&
            !strcmp(vm->program->methods[index].info.signature, "()System.Void"))
            return net_execute_context(vm, index, &receiver, 1, &ignored, 0, NULL);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

xxemul_status xxemul_dotnet_vm_async_start(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *state_type, xxemul_dotnet_value address)
{
    xxemul_dotnet_value receiver = address;
    if (state_type->element_type != 17) {
        xxemul_status status = xxemul_dotnet_vm_read_reference(vm, address, state_type->name, &receiver);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_async_move_next(vm, state_type->name, receiver);
}

xxemul_status xxemul_dotnet_vm_async_resume(xxemul_dotnet_vm *vm, uint32_t reference)
{
    net_object *object = net_object_at(vm, reference);
    xxemul_dotnet_value receiver = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
    if (!object) return XXEMUL_STATUS_DECODE_ERROR;
    if (object->kind == 3) {
        xxemul_status status = net_address_box(vm, object, &receiver);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return net_async_move_next(vm, object->type_name, receiver);
}

static xxemul_status net_initialize_module(xxemul_dotnet_vm *vm)
{
    /* ECMA-335's global module type is TypeDef 1. Some old synthetic test
     * assemblies omit it; do not mistake their ordinary first type for it. */
    if (vm->program->type_def_count && vm->program->types[0].token == UINT32_C(0x02000001) && !strcmp(vm->program->types[0].name, "<Module>"))
        return net_initialize(vm, UINT32_C(0x02000001), 1);
    return XXEMUL_STATUS_OK;
}
static int net_is_module_initializer(const xxemul_dotnet_vm *vm, size_t index)
{
    return vm->program->type_def_count && !strcmp(vm->program->types[0].name, "<Module>") && vm->program->methods[index].owner_token == UINT32_C(0x02000001) &&
           !strcmp(vm->program->methods[index].info.name, ".cctor");
}
xxemul_status xxemul_dotnet_vm_invoke_nested(xxemul_dotnet_vm *vm, size_t method_index, const xxemul_dotnet_value *arguments, size_t argument_count,
                                             xxemul_dotnet_result *result)
{
    xxemul_dotnet_result *outer;
    xxemul_dotnet_value value = {0, XXEMUL_DOTNET_VALUE_VOID};
    uint64_t before;
    size_t parent_method;
    uint32_t parent_pc;
    xxemul_status status;
    if (!result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (vm && result == vm->result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!vm || !vm->running || !vm->result || result == vm->result || method_index >= vm->program->method_count || (!arguments && argument_count) ||
        vm->exception_reference || vm->result->status != XXEMUL_STATUS_OK) {
        memset(result, 0, sizeof(*result));
        result->status = XXEMUL_STATUS_INVALID_ARGUMENT;
        (void)snprintf(result->diagnostic, sizeof(result->diagnostic), "invalid nested VM invocation");
        return result->status;
    }
    outer = vm->result;
    before = outer->instructions;
    parent_method = outer->method_index;
    parent_pc = outer->pc;
    if (argument_count != vm->program->methods[method_index].signature.parameter_count + (vm->program->methods[method_index].signature.has_this ? 1u : 0u))
        status = net_execute(vm, method_index, arguments, argument_count, &value);
    else {
        status = net_initialize_module(vm);
        if (status == XXEMUL_STATUS_OK && !net_is_module_initializer(vm, method_index)) status = net_execute(vm, method_index, arguments, argument_count, &value);
    }
    *result = *outer;
    result->instructions = outer->instructions - before;
    result->status = status;
    value.kind = net_public_kind(value.kind);
    result->value = value;
    if (status == XXEMUL_STATUS_OK) {
        outer->method_index = parent_method;
        outer->pc = parent_pc;
    }
    return status;
}
xxemul_status xxemul_dotnet_vm_invoke(xxemul_dotnet_vm *vm, size_t method_index, const xxemul_dotnet_value *arguments, size_t argument_count,
                                      xxemul_dotnet_result *result)
{
    xxemul_status status;
    if (!result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (vm && vm->running && result == vm->result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(result, 0, sizeof(*result));
    result->method_index = method_index;
    if (!vm || method_index >= vm->program->method_count || (!arguments && argument_count) || vm->running) {
        result->status = XXEMUL_STATUS_INVALID_ARGUMENT;
        (void)snprintf(result->diagnostic, sizeof(result->diagnostic), "invalid VM invocation arguments or reentrant invocation");
        return result->status;
    }
    vm->running = 1;
    vm->exception_reference = 0;
    vm->limit_exit_code = 0;
    vm->exception_path = (net_exception_path){0};
    vm->callback_caller = SIZE_MAX;
    vm->result = result;
    /* Keep an exception rooted and charged to the VM even when the next
     * request will leave no room for an object or another handle. */
    if (!vm->out_of_memory) {
        status = net_add_object(vm, "System.OutOfMemoryException", 0, &vm->out_of_memory);
        if (status != XXEMUL_STATUS_OK) {
            vm->result = NULL;
            vm->running = 0;
            result->status = status;
            return status;
        }
    }
    if (argument_count != vm->program->methods[method_index].signature.parameter_count + (vm->program->methods[method_index].signature.has_this ? 1u : 0u))
        status = net_execute(vm, method_index, arguments, argument_count, &result->value);
    else {
        status = net_initialize_module(vm);
        if (status == XXEMUL_STATUS_OK && !net_is_module_initializer(vm, method_index)) status = net_execute(vm, method_index, arguments, argument_count, &result->value);
    }
    if (vm->bcl_calls && (status == XXEMUL_STATUS_OK || status == XXEMUL_STATUS_HALTED) &&
        vm->program->entry_point_token == vm->program->methods[method_index].info.token) {
        xxemul_status shutdown = net_process_exit(vm);
        if (shutdown != XXEMUL_STATUS_OK) status = shutdown;
    }
    if (vm->exception_reference) {
        net_object *exception = net_object_at(vm, vm->exception_reference);
        status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (exception && exception->thrown) {
            result->method_index = exception->throw_method;
            result->pc = exception->throw_pc;
        }
        (void)snprintf(result->diagnostic, sizeof(result->diagnostic), "unhandled managed exception: %s", exception ? exception->type_name : "invalid exception object");
    }
    result->value.kind = net_public_kind(result->value.kind);
    result->status = status;
    vm->result = NULL;
    vm->running = 0;
    return status;
}

static void net_debug_worker(void *arg)
{
    xxemul_dotnet_debug *debug = (xxemul_dotnet_debug *)arg;
    xxemul_dotnet_vm_invoke(debug->vm, debug->entry, &debug->args, debug->argc, &debug->result);
    if (debug->result.value.kind == XXEMUL_DOTNET_VALUE_BYREF) debug->result.value.bits = 0;
}

xxemul_status xxemul_dotnet_debug_enable_console(xxemul_dotnet_debug *debug, xxemul_dotnet_bcl_output_callback output, void *context)
{
    xxemul_dotnet_bcl_config config = {0};
    xxemul_status status;
    if (!debug || !debug->vm || !output || debug->vm->config.external_callback) return XXEMUL_STATUS_INVALID_ARGUMENT;
    config.output_callback = output;
    config.output_context = context;
    debug->console = xxemul_dotnet_bcl_host_create(&config, &status);
    if (!debug->console) return status;
    debug->vm->config.external_context = debug->console;
    debug->vm->config.external_callback = xxemul_dotnet_debug_console_call;
    return XXEMUL_STATUS_OK;
}

void xxemul_dotnet_debug_destroy(xxemul_dotnet_debug *debug)
{
    if (!debug) return;
    vm_step_end(&debug->control);
    xxemul_dotnet_bcl_host_destroy(debug->console);
    xxemul_dotnet_vm_destroy(debug->vm);
    free(debug);
}

static xxemul_status net_debug_arguments(xxemul_dotnet_debug *debug, const char *const *argv, size_t argc)
{
    uint32_t array;
    size_t i;
    xxemul_status status = xxemul_dotnet_vm_new_array(debug->vm, "System.String", argc, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0; i < argc; ++i) {
        uint32_t ref;
        xxemul_dotnet_value value;
        if (!argv[i]) return XXEMUL_STATUS_INVALID_ARGUMENT;
        status = xxemul_dotnet_vm_new_string(debug->vm, argv[i], strlen(argv[i]), &ref);
        if (status != XXEMUL_STATUS_OK) return status;
        value.kind = XXEMUL_DOTNET_VALUE_OBJECT;
        value.bits = ref;
        status = xxemul_dotnet_vm_array_set(debug->vm, array, i, value);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    debug->args.kind = XXEMUL_DOTNET_VALUE_OBJECT;
    debug->args.bits = array;
    return XXEMUL_STATUS_OK;
}

xxemul_dotnet_debug *xxemul_dotnet_debug_start(const xxemul_dotnet_program *program, size_t index, const char *const *argv, size_t argc,
                                               uint64_t limit, xxemul_status *status)
{
    xxemul_status local;
    xxemul_dotnet_debug *debug;
    xxemul_dotnet_vm_config config = {0};
    const xxemul_dotnet_method *method;
    if (!status) status = &local;
    *status = XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!program || index >= program->method_count || (argc && !argv)) return NULL;
    method = &program->methods[index];
    if (!method->code || method->signature.has_this || method->signature.parameter_count > 1 ||
        (!method->signature.parameter_count && argc)) return NULL;
    if (method->signature.parameter_count &&
        (!method->signature.parameters[0].name || strcmp(method->signature.parameters[0].name, "System.String[]"))) return NULL;
    *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    debug = (xxemul_dotnet_debug *)calloc(1, sizeof(*debug));
    if (!debug) return NULL;
    config.max_instructions = limit;
    debug->vm = xxemul_dotnet_vm_create(program, &config, status);
    if (!debug->vm) goto fail;
    debug->vm->debug = debug;
    debug->entry = index;
    debug->argc = method->signature.parameter_count;
    if (debug->argc) {
        *status = net_debug_arguments(debug, argv, argc);
        if (*status != XXEMUL_STATUS_OK) goto fail;
    }
    *status = vm_step_begin(&debug->control, net_debug_worker, debug);
    if (*status != XXEMUL_STATUS_OK) goto fail;
    if (debug->control.finished) {
        *status = debug->result.status;
        goto fail;
    }
    return debug;
fail:
    xxemul_dotnet_debug_destroy(debug);
    return NULL;
}

xxemul_status xxemul_dotnet_debug_step(xxemul_dotnet_debug *debug)
{
    if (!debug) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return vm_step_advance(&debug->control, &debug->result.status);
}

const xxemul_dotnet_result *xxemul_dotnet_debug_result(const xxemul_dotnet_debug *debug)
{
    return debug ? &debug->result : NULL;
}

static net_frame *net_debug_frame(const xxemul_dotnet_debug *debug, size_t depth)
{
    net_frame *live;
    if (!debug || debug->control.finished) return NULL;
    live = debug->vm->frame;
    while (live && depth) {
        live = live->caller;
        --depth;
    }
    return live;
}

int xxemul_dotnet_debug_frame_at(const xxemul_dotnet_debug *debug, size_t depth, xxemul_dotnet_frame *frame)
{
    const net_frame *live = net_debug_frame(debug, depth);
    if (!live || !frame) return 0;
    *frame = live->location;
    frame->stack_count = live->count;
    return 1;
}

static xxemul_dotnet_value *net_debug_slot(net_frame *frame, xxemul_dotnet_slot slot, size_t index)
{
    if (!frame) return NULL;
    switch (slot) {
        case XXEMUL_DOTNET_ARGUMENT: return index < frame->location.argument_count ? &frame->arguments[index] : NULL;
        case XXEMUL_DOTNET_LOCAL: return index < frame->location.local_count ? &frame->locals[index] : NULL;
        case XXEMUL_DOTNET_STACK: return index < frame->count ? &frame->stack[index] : NULL;
        default: return NULL;
    }
}

int xxemul_dotnet_debug_read(const xxemul_dotnet_debug *debug, size_t depth, xxemul_dotnet_slot slot, size_t index, xxemul_dotnet_value *value)
{
    const xxemul_dotnet_value *source = net_debug_slot(net_debug_frame(debug, depth), slot, index);
    if (!source || !value) return 0;
    *value = *source;
    value->kind = net_public_kind(value->kind);
    if (value->kind == XXEMUL_DOTNET_VALUE_BYREF) value->bits = 0;
    return 1;
}

xxemul_status xxemul_dotnet_debug_write(xxemul_dotnet_debug *debug, xxemul_dotnet_slot slot, size_t index, xxemul_dotnet_value value)
{
    net_frame *frame = net_debug_frame(debug, 0);
    xxemul_dotnet_value *destination = net_debug_slot(frame, slot, index);
    const xxemul_dotnet_method *method;
    if (!destination || net_public_kind(destination->kind) != value.kind) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!net_integer(value) && value.kind != XXEMUL_DOTNET_VALUE_F) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (net_width(debug->vm, value) == 32 && value.bits > UINT32_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    method = net_frame_method(debug->vm, frame);
    if (slot == XXEMUL_DOTNET_LOCAL) return net_coerce(debug->vm, &method->locals[index], value, destination);
    if (slot == XXEMUL_DOTNET_ARGUMENT)
        return net_coerce(debug->vm, &method->signature.parameters[index - (size_t)method->signature.has_this], value, destination);
    if (destination->kind == NET_VALUE_F32) {
        value.kind = NET_VALUE_F32;
        value.bits = net_double_bits(net_round_single(net_double(value.bits)));
    }
    *destination = value;
    return XXEMUL_STATUS_OK;
}

int xxemul_dotnet_debug_instruction(const xxemul_dotnet_debug *debug, size_t index, uint32_t pc)
{
    const xxemul_dotnet_method *method;
    const net_code_cache *cache;
    uint32_t offset = 0;
    if (!debug || index >= debug->vm->program->method_count) return 0;
    method = &debug->vm->program->methods[index];
    if (!method->code || pc >= method->info.code_size) return 0;
    cache = &debug->vm->code_cache[index];
    if (cache->boundaries) return cache->status == XXEMUL_STATUS_OK && cache->boundaries[pc] != 0;
    while (offset <= pc) {
        xxbyte_instruction instruction;
        uint32_t remaining = method->info.code_size - offset;
        if (xxbyte_decode(XXBYTE_FAMILY_DOTNET, 0, method->code + offset, remaining, offset, &instruction) != XXBYTE_STATUS_OK ||
            !instruction.size || instruction.size > remaining) return 0;
        if (offset == pc) return 1;
        offset += instruction.size;
    }
    return 0;
}
