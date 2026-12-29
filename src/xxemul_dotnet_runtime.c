/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#include "xxemul_dotnet_internal.h"
#include "xxemul/xxemul_dotnet_runtime.h"
#include "xxemul/xxemul_dotnet_bcl.h"
#include "xxemul_vm_step.h"
#include <xxbyte/xxbyte_dotnet.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NET_MAX_CALL_DEPTH 128u
#define NET_REGION_CHANGE 2u
#define NET_OPERAND_BOUND 4u
#define NET_TYPE_NAMES 256u
#define NET_NO_RELATION (-2)
#define NET_DECODED_LIMIT (8u * 1024u * 1024u)
#define NET_SCALAR_REGISTERS 16u
#define NET_SCALAR_OPERATIONS 8u

typedef struct net_property {
    size_t field;
    xxemul_dotnet_value value;
    struct net_property *next;
} net_property;
typedef struct net_object {
    char *type_name;
    uint16_t kind, type_id; /* instance=0, string=1, vector=2, boxed=3 */
    char *string;
    size_t length;
    union {
        xxemul_dotnet_type element_type;
        struct {
            size_t units;
            uint8_t ascii, inline_storage;
        } text;
    };
    xxemul_dotnet_value *elements;
    xxemul_dotnet_value boxed;
    net_property *properties;
    size_t throw_method;
    uint32_t throw_pc;
    unsigned thrown;
} net_object;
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
    uint8_t count, result, steps;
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
    uint8_t intrinsic, signature_checked, is_initializer;
    uint8_t small_frame, initial_local_kind, leaf_access;
    uint32_t bcl_binding;
    size_t frame_bytes, finalizer_count;
} net_code_cache;
typedef struct net_virtual_binding {
    size_t requested, target;
    uint16_t type_id;
} net_virtual_binding;
typedef struct net_type_alias {
    const char *name;
    uint16_t id;
} net_type_alias;
typedef struct net_type_relation {
    uint32_t pair;
    int answer;
} net_type_relation;
typedef struct net_transfer {
    uint32_t origin, target, exception;
    size_t catch_clause, active_finally, previous_finally;
    unsigned exceptional;
} net_transfer;
typedef struct net_frame {
    struct net_frame *caller;
    xxemul_dotnet_frame location;
    xxemul_dotnet_value *stack, *locals, *arguments;
    size_t count, capacity;
    net_transfer *transfers;
    uint32_t *caught;
    size_t transfer_count, transfer_capacity;
} net_frame;
typedef struct net_frame_storage {
    void *data;
    size_t capacity;
} net_frame_storage;
struct xxemul_dotnet_debug {
    xxemul_dotnet_bcl_host *console;
    vm_step_control control;
    xxemul_dotnet_vm *vm;
    size_t entry, argc;
    xxemul_dotnet_value args;
    xxemul_dotnet_result result;
};

struct xxemul_dotnet_vm {
    xxemul_dotnet_debug *debug;
    net_frame *frame;
    const xxemul_dotnet_program *program;
    xxemul_dotnet_vm_config config;
    xxemul_dotnet_intrinsic_filter intrinsic_filter;
    uint64_t *bcl_calls;
    const size_t *bcl_native_bytes;
    size_t bcl_native_limit;
    net_object **objects;
    size_t object_count, object_capacity, heap_bytes, frame_bytes, stack_values;
    xxemul_dotnet_value *static_fields;
    uint8_t *static_written, *class_states;
    net_code_cache *code_cache;
    size_t decoded_bytes;
    net_frame_storage frames[NET_MAX_CALL_DEPTH];
    net_virtual_binding virtual_calls[32][2];
    net_type_alias type_aliases[256];
    net_type_relation type_relations[512];
    uint16_t type_offsets[NET_TYPE_NAMES];
    unsigned type_count, type_bytes;
    char type_names[8192];
    size_t retained_frame_bytes;
    xxemul_dotnet_result *result;
    xxemul_status allocation_status;
    uint32_t depth, initialization_depth;
    unsigned running;
    uint32_t exception_reference;
    size_t callback_caller;
};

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
static xxemul_dotnet_value net_value(xxemul_dotnet_value_kind kind, uint64_t bits)
{
    xxemul_dotnet_value value;
    value.kind = kind;
    value.bits = bits;
    return value;
}
static uint64_t net_native_mask(const xxemul_dotnet_vm *vm, uint64_t bits)
{
    return vm->program->pointer_size == 4 ? (uint32_t)bits : bits;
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
static void *net_alloc(xxemul_dotnet_vm *vm, size_t size)
{
    void *memory;
    if (size > vm->config.max_heap_bytes - vm->heap_bytes) {
        vm->allocation_status = XXEMUL_STATUS_LIMIT_REACHED;
        return NULL;
    }
    memory = calloc(size ? size : 1, 1);
    if (!memory) {
        vm->allocation_status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    vm->heap_bytes += size;
    return memory;
}
static xxemul_status net_allocation_failure(xxemul_dotnet_vm *vm, xxemul_status status)
{
    return net_fail(vm, status, status == XXEMUL_STATUS_LIMIT_REACHED ? "CIL heap budget reached" : "CIL allocation failed");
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

/* Use pointer keys only for metadata, literals and successfully published
 * vector element names. They remain valid until this VM is destroyed. */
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

static int net_assignable(xxemul_dotnet_vm *vm, const char *source, const char *destination, int *cacheable)
{
    size_t depth;
    if (!strcmp(source, destination) || !strcmp(destination, "System.Object")) return 1;
    for (depth = 0; depth <= vm->program->type_count + 32; ++depth) {
        const xxemul_dotnet_class *type = net_class_named(vm, source);
        const char *parent = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
        if (parent) {
            if (!strcmp(parent, destination)) return 1;
            source = parent;
        } else {
            static const struct {
                const char *name, *parent;
            } parents[] = {{"System.Exception", "System.Object"},
                           {"System.SystemException", "System.Exception"},
                           {"System.ApplicationException", "System.Exception"},
                           {"System.Reflection.TargetInvocationException", "System.ApplicationException"},
                           {"System.ArithmeticException", "System.SystemException"},
                           {"System.DivideByZeroException", "System.ArithmeticException"},
                           {"System.OverflowException", "System.ArithmeticException"},
                           {"System.NullReferenceException", "System.SystemException"},
                           {"System.InvalidCastException", "System.SystemException"},
                           {"System.IndexOutOfRangeException", "System.SystemException"},
                           {"System.ArgumentException", "System.SystemException"},
                           {"System.ArgumentNullException", "System.ArgumentException"},
                           {"System.ArgumentOutOfRangeException", "System.ArgumentException"},
                           {"System.InvalidOperationException", "System.SystemException"},
                           {"System.FormatException", "System.SystemException"},
                           {"System.TypeInitializationException", "System.SystemException"},
                           {"System.NotSupportedException", "System.SystemException"},
                           {"System.IO.IOException", "System.SystemException"},
                           {"System.IO.InvalidDataException", "System.SystemException"},
                           {"System.ObjectDisposedException", "System.InvalidOperationException"},
                           {"System.String", "System.Object"},
                           {"System.Array", "System.Object"}};
            size_t i;
            for (i = 0; i < sizeof(parents) / sizeof(parents[0]); ++i)
                if (!strcmp(source, parents[i].name)) {
                    parent = parents[i].parent;
                    break;
                }
            if (!parent) {
                size_t n = strlen(source);
                if (n >= 2 && source[n - 2] == '[' && source[n - 1] == ']') parent = "System.Array";
            }
            if (parent) {
                if (!strcmp(parent, destination)) return 1;
                source = parent;
                continue;
            }
            int answer = -1;
            if (vm->config.assignability_callback) {
                *cacheable = 0;
                answer = vm->config.assignability_callback(vm->config.assignability_context, source, destination);
            }
            if (answer >= 0) return answer > 0;
            if (!strcmp(source, "System.Object")) return 0;
            type = net_class_named(vm, destination);
            return type && (type->token >> 24) == 2 ? 0 : -1;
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
    static const uint8_t kinds[] = {
        0, 0, I4, I4, I4, I4, I4, I4, I4, I4, I8, I8, F, F, O, R, R, 0, O, 0, 0, 0, 0, 0, N, N, 0, 0, O, O
    };
#undef I4
#undef I8
#undef F
#undef O
#undef R
#undef N
    return type->supported && type->element_type < sizeof(kinds)
               ? (xxemul_dotnet_value_kind)kinds[type->element_type] : XXEMUL_DOTNET_VALUE_VOID;
}

static xxemul_dotnet_type net_named_type(const char *name)
{
    static const char *const names[] = {"System.Void",  "System.Boolean", "System.Char",  "System.SByte",  "System.Byte",   "System.Int16", "System.UInt16",
                                        "System.Int32", "System.UInt32",  "System.Int64", "System.UInt64", "System.Single", "System.Double"};
    xxemul_dotnet_type type;
    size_t i;
    memset(&type, 0, sizeof(type));
    type.name = (char *)name;
    type.supported = 1;
    type.element_type = 18;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(name, names[i])) {
            type.element_type = (uint8_t)(i + 1);
            return type;
        }
    if (!strcmp(name, "System.String")) type.element_type = 14;
    if (!strcmp(name, "System.Object")) type.element_type = 28;
    if (!strcmp(name, "System.IntPtr") || !strcmp(name, "System.RuntimeTypeHandle") || !strcmp(name, "System.RuntimeFieldHandle") ||
        !strcmp(name, "System.RuntimeMethodHandle"))
        type.element_type = 24;
    if (!strcmp(name, "System.UIntPtr")) type.element_type = 25;
    return type;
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

static inline xxemul_status net_coerce_type(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint16_t type_id,
                                    xxemul_dotnet_value input, xxemul_dotnet_value *output)
{
    xxemul_dotnet_value_kind expected = net_type_kind(type);
    if (!type->supported || (!expected && type->element_type != 1))
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported signature type %s", type->name);
    if (input.kind != expected) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "value kind %u does not match %s", (unsigned)input.kind, type->name);
    *output = input;
    if (expected == XXEMUL_DOTNET_VALUE_I4) {
        output->bits = net_coerce_i4(type->element_type, (uint32_t)input.bits);
    } else if (expected == XXEMUL_DOTNET_VALUE_NATIVE) output->bits = net_native_mask(vm, input.bits);
    else if (expected == XXEMUL_DOTNET_VALUE_F && type->element_type == 12) {
        double value = net_double(input.bits);
        float narrow = value > FLT_MAX ? INFINITY : value < -FLT_MAX ? -INFINITY : (float)value;
        output->bits = net_double_bits(narrow);
    } else if (expected == XXEMUL_DOTNET_VALUE_OBJECT && input.bits) {
        net_object *object;
        xxemul_status status = net_require_object(vm, input, &object);
        if (status != XXEMUL_STATUS_OK) return status;
        return net_require_assignable(vm, object, type->name, type_id ? type_id : net_stable_type_id(vm, type->name));
    }
    return XXEMUL_STATUS_OK;
}
static inline xxemul_status net_coerce(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value input, xxemul_dotnet_value *output)
{
    return net_coerce_type(vm, type, 0, input, output);
}
static xxemul_status net_reserve_object(xxemul_dotnet_vm *vm)
{
    if (vm->object_count >= UINT32_MAX) return XXEMUL_STATUS_LIMIT_REACHED;
    if (vm->object_count == vm->object_capacity) {
        size_t capacity = vm->object_capacity ? vm->object_capacity * 2 : 32;
        size_t extra;
        net_object **objects;
        if (capacity < vm->object_capacity || capacity > SIZE_MAX / sizeof(*objects)) return XXEMUL_STATUS_LIMIT_REACHED;
        extra = (capacity - vm->object_capacity) * sizeof(*objects);
        if (extra > vm->config.max_heap_bytes - vm->heap_bytes) return XXEMUL_STATUS_LIMIT_REACHED;
        objects = (net_object **)realloc(vm->objects, capacity * sizeof(*objects));
        if (!objects) return XXEMUL_STATUS_OUT_OF_MEMORY;
        vm->objects = objects;
        vm->object_capacity = capacity;
        vm->heap_bytes += extra;
    }
    return XXEMUL_STATUS_OK;
}
static xxemul_status net_add_object(xxemul_dotnet_vm *vm, const char *name, unsigned kind, uint32_t *reference)
{
    net_object *object;
    size_t bytes;
    xxemul_status status;
    if (!vm || !name || !*name || !reference) return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = net_reserve_object(vm);
    if (status != XXEMUL_STATUS_OK) return status;
    object = (net_object *)net_alloc(vm, sizeof(*object));
    if (!object) return vm->allocation_status;
    bytes = strlen(name) + 1;
    object->type_name = (char *)net_alloc(vm, bytes);
    if (!object->type_name) {
        free(object);
        vm->heap_bytes -= sizeof(*object);
        return vm->allocation_status;
    }
    memcpy(object->type_name, name, bytes);
    object->kind = (uint16_t)kind;
    object->type_id = net_type_id(vm, name);
    vm->objects[vm->object_count++] = object;
    *reference = (uint32_t)vm->object_count;
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_new_object(xxemul_dotnet_vm *vm, const char *type_name, uint32_t *reference)
{
    return net_add_object(vm, type_name, 0, reference);
}
static void net_release_object_text(net_object *object)
{
    if (object->kind != 1 || !object->text.inline_storage) {
        free(object->type_name);
        free(object->string);
    }
}

static void net_discard_last_object(xxemul_dotnet_vm *vm, uint32_t *reference)
{
    net_object *object = vm->objects[--vm->object_count];
    vm->heap_bytes -= sizeof(*object) + strlen(object->type_name) + 1;
    if (object->string) vm->heap_bytes -= object->length + 1;
    if (object->elements) vm->heap_bytes -= object->length * sizeof(*object->elements);
    if (object->kind == 2 && object->element_type.name) {
        vm->heap_bytes -= strlen(object->element_type.name) + 1;
        free(object->element_type.name);
    }
    net_release_object_text(object);
    free(object->elements);
    free(object);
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
            object = (net_object *)net_alloc(vm, bytes);
            if (object) {
                object->type_name = (char *)(object + 1);
                memcpy(object->type_name, "System.String", sizeof("System.String"));
                object->type_id = net_stable_type_id(vm, "System.String");
                object->kind = 1;
                object->text.inline_storage = 1;
                object->string = object->type_name + sizeof("System.String");
                object->length = byte_count;
                vm->objects[vm->object_count++] = object;
                *reference = (uint32_t)vm->object_count;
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
    *ascii = object->text.ascii;
    return object->text.units;
}
xxemul_status xxemul_dotnet_vm_new_string(xxemul_dotnet_vm *vm, const char *utf8, size_t byte_count, uint32_t *reference)
{
    char *text;
    xxemul_status status;
    if (!utf8 && byte_count) return XXEMUL_STATUS_INVALID_ARGUMENT;
    status = xxemul_dotnet_vm_alloc_string(vm, byte_count, reference, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    if (byte_count) memcpy(text, utf8, byte_count);
    xxemul_dotnet_vm_finish_string(vm, *reference);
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
xxemul_status xxemul_dotnet_vm_new_array(xxemul_dotnet_vm *vm, const char *element_type_name, size_t length, uint32_t *reference)
{
    char *name;
    size_t bytes, i;
    net_object *object;
    xxemul_status status;
    xxemul_dotnet_type element;
    if (!vm || !element_type_name || !*element_type_name || !reference) return XXEMUL_STATUS_INVALID_ARGUMENT;
    element = net_named_type(element_type_name);
    {
        const xxemul_dotnet_class *type = net_class_named(vm, element_type_name);
        const char *parent = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
        if ((type && type->is_generic) || (parent && (!strcmp(parent, "System.ValueType") || !strcmp(parent, "System.Enum"))))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (element.element_type == 1 || length > INT32_MAX || length > SIZE_MAX / sizeof(xxemul_dotnet_value)) return XXEMUL_STATUS_LIMIT_REACHED;
    bytes = strlen(element_type_name);
    if (bytes > SIZE_MAX - 3) return XXEMUL_STATUS_LIMIT_REACHED;
    name = (char *)malloc(bytes + 3);
    if (!name) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(name, element_type_name, bytes);
    memcpy(name + bytes, "[]", 3);
    status = net_add_object(vm, name, 2, reference);
    free(name);
    if (status != XXEMUL_STATUS_OK) return status;
    object = vm->objects[*reference - 1];
    object->length = length;
    object->element_type = element;
    object->element_type.name = NULL;
    /* Keep a separately terminated element name for storage checks. */
    object->element_type.name = (char *)net_alloc(vm, bytes + 1);
    if (!object->element_type.name) {
        net_discard_last_object(vm, reference);
        return vm->allocation_status;
    }
    memcpy(object->element_type.name, element_type_name, bytes + 1);
    if (length) {
        object->elements = (xxemul_dotnet_value *)net_alloc(vm, length * sizeof(*object->elements));
        if (!object->elements) {
            net_discard_last_object(vm, reference);
            return vm->allocation_status;
        }
        for (i = 0; i < length; ++i) object->elements[i].kind = net_type_kind(&element);
    }
    /* A synthesized element type has no metadata token. Use that slot for
     * the stable ID once the vector and its element name are published. */
    if (net_type_kind(&element) == XXEMUL_DOTNET_VALUE_OBJECT)
        object->element_type.token = net_stable_type_id(vm, object->element_type.name);
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_array_set(xxemul_dotnet_vm *vm, uint32_t reference, size_t index, xxemul_dotnet_value value)
{
    net_object *array = vm ? net_object_at(vm, reference) : NULL;
    if (!array || array->kind != 2 || index >= array->length) return XXEMUL_STATUS_ADDRESS_FAULT;
    return net_coerce_type(vm, &array->element_type, (uint16_t)array->element_type.token, value, &array->elements[index]);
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
    if (!object || object->kind != 2 || !length) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *length = object->length;
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_array_get(const xxemul_dotnet_vm *vm, uint32_t reference, size_t index, xxemul_dotnet_value *value)
{
    net_object *object = vm ? net_object_at(vm, reference) : NULL;
    if (value) memset(value, 0, sizeof(*value));
    if (!object || object->kind != 2 || !value) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (index >= object->length) return XXEMUL_STATUS_ADDRESS_FAULT;
    *value = object->elements[index];
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_box(xxemul_dotnet_vm *vm, const char *type_name, xxemul_dotnet_value value, uint32_t *reference)
{
    xxemul_dotnet_type type;
    xxemul_dotnet_value normalized;
    xxemul_status status;
    if (reference) *reference = 0;
    if (!vm || !type_name || !reference) return XXEMUL_STATUS_INVALID_ARGUMENT;
    type = net_named_type(type_name);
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
    return XXEMUL_STATUS_OK;
}
xxemul_status xxemul_dotnet_vm_raise(xxemul_dotnet_vm *vm, uint32_t reference)
{
    net_object *object;
    if (!vm || !vm->running || !(object = net_object_at(vm, reference))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (net_object_assignable(vm, object, "System.Exception", net_stable_type_id(vm, "System.Exception")) != 1) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "throw requires System.Exception");
    object->throw_method = vm->result ? vm->result->method_index : SIZE_MAX;
    object->throw_pc = vm->result ? vm->result->pc : 0;
    object->thrown = 1;
    vm->exception_reference = reference;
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
    status = net_add_object(vm, type_name, 0, &reference);
    if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
    return xxemul_dotnet_vm_raise(vm, reference);
}
uint32_t xxemul_dotnet_vm_exception(const xxemul_dotnet_vm *vm)
{
    return vm ? vm->exception_reference : 0;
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
    vm->callback_caller = SIZE_MAX;
    if (config) vm->config = *config;
    if (!vm->config.max_instructions) vm->config.max_instructions = 100000;
    if (!vm->config.max_call_depth) vm->config.max_call_depth = NET_MAX_CALL_DEPTH;
    if (!vm->config.max_stack_values) vm->config.max_stack_values = 65536;
    if (!vm->config.max_frame_bytes) vm->config.max_frame_bytes = 8u * 1024u * 1024u;
    if (!vm->config.max_heap_bytes) vm->config.max_heap_bytes = 16u * 1024u * 1024u;
    vm->static_fields = (xxemul_dotnet_value *)calloc(program->field_count ? program->field_count : 1, sizeof(*vm->static_fields));
    vm->static_written = (uint8_t *)calloc(program->field_count ? program->field_count : 1, 1);
    vm->class_states = (uint8_t *)calloc(program->type_count ? program->type_count : 1, 1);
    vm->code_cache = (net_code_cache *)calloc(program->method_count ? program->method_count : 1, sizeof(*vm->code_cache));
    if (!vm->static_fields || !vm->static_written || !vm->class_states || !vm->code_cache) {
        xxemul_dotnet_vm_destroy(vm);
        if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return NULL;
    }
    for (i = 0; i < program->field_count; ++i) vm->static_fields[i].kind = net_type_kind(&program->fields[i].type);
    if (status) *status = XXEMUL_STATUS_OK;
    return vm;
}
void xxemul_dotnet_vm_destroy(xxemul_dotnet_vm *vm)
{
    size_t i;
    if (!vm) return;
    for (i = 0; i < vm->object_count; ++i) {
        net_object *object = vm->objects[i];
        net_property *property = object->properties;
        while (property) {
            net_property *next = property->next;
            free(property);
            property = next;
        }
        net_release_object_text(object);
        free(object->elements);
        if (object->kind == 2) free(object->element_type.name);
        free(object);
    }
    if (vm->code_cache)
        for (i = 0; i < vm->program->method_count; ++i) {
            free(vm->code_cache[i].boundaries);
            free(vm->code_cache[i].operations);
            free(vm->code_cache[i].scalar_leaf);
        }
    for (i = 0; i < NET_MAX_CALL_DEPTH; ++i) free(vm->frames[i].data);
    free(vm->objects);
    free(vm->static_fields);
    free(vm->static_written);
    free(vm->class_states);
    free(vm->code_cache);
    free(vm);
}

static xxemul_status net_execute_call(xxemul_dotnet_vm *, size_t, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *, int);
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
static xxemul_status net_initialize(xxemul_dotnet_vm *vm, uint32_t token)
{
    size_t i, owner = net_initializer_owner(vm->program, token);
    xxemul_status status = XXEMUL_STATUS_OK;
    size_t caller_method = vm->result->method_index;
    uint32_t caller_pc = vm->result->pc;
    if (owner == SIZE_MAX) return XXEMUL_STATUS_OK;
    if (vm->class_states[owner] == 2 || vm->class_states[owner] == 1) return XXEMUL_STATUS_OK;
    if (vm->class_states[owner] == 3) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "type initializer previously failed: %s", vm->program->types[owner].name);
    if (vm->initialization_depth >= vm->config.max_call_depth) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "type initialization depth limit reached");
    ++vm->initialization_depth;
    vm->class_states[owner] = 1;
    /* Only local parent initializers can be executed without a CLR host. */
    if (vm->program->types[owner].extends_token) status = net_initialize(vm, vm->program->types[owner].extends_token);
    if (status == XXEMUL_STATUS_OK && (i = net_initializer_index(vm->program, owner)) != SIZE_MAX) {
        const xxemul_dotnet_method *method = &vm->program->methods[i];
        xxemul_dotnet_value ignored;
        if (method->signature.has_this || method->signature.parameter_count || method->signature.return_type.element_type != 1)
            status = net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid type initializer signature");
        else status = net_execute(vm, i, NULL, 0, &ignored);
    }
    vm->class_states[owner] = status == XXEMUL_STATUS_OK ? 2 : 3;
    --vm->initialization_depth;
    if (status == XXEMUL_STATUS_OK) {
        vm->result->method_index = caller_method;
        vm->result->pc = caller_pc;
    }
    return status;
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
        case 0x69: case 0x6a: case 0x6c: case 0x6d: case 0x6e: case 0xd1: case 0xd2:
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
        case 0x9a: case 0xa2:
            fast = NET_FAST_REF_ARRAY; break;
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

static void net_prepare_sequences(const xxemul_dotnet_method *method, net_code_cache *cache, uint32_t count)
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
        case 0x28: case 0x6f: case 0x73: case 0xfe06:
            operation->binding.method = xxemul_dotnet_resolve_token(program, token);
            break;
        case 0x72: operation->binding.string_reference = 0; break;
        case 0x74: case 0x75: case 0x8c: case 0x8d: case 0xa3: case 0xa4: case 0xa5:
            operation->binding.type_name = xxemul_dotnet_type_name(program, token);
            if (operation->binding.type_name) operation->operand |= (uint64_t)net_stable_type_id(vm, operation->binding.type_name) << 32;
            break;
        case 0x7b: case 0x7d: case 0x7e: case 0x80: {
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
static xxemul_status net_prepare_code(xxemul_dotnet_vm *vm, size_t index)
{
    const xxemul_dotnet_method *method = &vm->program->methods[index];
    net_code_cache *cache = &vm->code_cache[index];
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
    while (pc < method->info.code_size) {
        net_operation operation;
        if (!net_decode_operation(method, pc, &operation)) {
            cache->status = XXEMUL_STATUS_DECODE_ERROR;
            return net_fail(vm, cache->status, "invalid CIL encoding at IL_%04x", pc);
        }
        cache->boundaries[pc] = 1;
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
                cache->status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                return net_fail(vm, cache->status, "exception filters are unsupported");
            }
            if (clause->flags != 0 && clause->flags != 2 && clause->flags != 4) {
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
        net_prepare_sequences(method, cache, count);
        if (method->clause_count) {
            uint32_t i;
            /* The checked dispatcher handles protected-region edges before
             * the batch can resume at their destination. */
            for (i = 0; i < count; ++i) {
                net_operation *operation = &cache->operations[i];
                unsigned fast = operation->opcode >> 10;
                if (!net_sequence_edge(cache, operation, method->info.code_size) &&
                    fast != NET_FAST_LEAVE && fast != NET_FAST_END_FINALLY)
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
static xxemul_status net_branch(xxemul_dotnet_vm *vm, size_t method, int64_t target, uint32_t *pc)
{
    if (target < 0 || (uint64_t)target >= vm->program->methods[method].info.code_size || !vm->code_cache[method].boundaries[(size_t)target])
        return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "branch target is not an instruction boundary: %lld", (long long)target);
    *pc = (uint32_t)target;
    return XXEMUL_STATUS_OK;
}
static unsigned net_width(const xxemul_dotnet_vm *vm, xxemul_dotnet_value value)
{
    return value.kind == XXEMUL_DOTNET_VALUE_I4 || (value.kind == XXEMUL_DOTNET_VALUE_NATIVE && vm->program->pointer_size == 4) ? 32 : 64;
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
static xxemul_status net_binary(xxemul_dotnet_vm *vm, uint32_t opcode, xxemul_dotnet_value a, xxemul_dotnet_value b, xxemul_dotnet_value *out)
{
    unsigned width;
    uint64_t x, y, z = 0, mask;
    int64_t sx, sy;
    int checked = 0, unsign = 0;
    if (a.kind == XXEMUL_DOTNET_VALUE_F && b.kind == a.kind) {
        double xfloat = net_double(a.bits), yfloat = net_double(b.bits), result;
        switch (opcode) {
            case 0x58: result = xfloat + yfloat; break;
            case 0x59: result = xfloat - yfloat; break;
            case 0x5a: result = xfloat * yfloat; break;
            case 0x5b: result = xfloat / yfloat; break;
            case 0x5d: result = fmod(xfloat, yfloat); break;
            default: return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "integer operands required");
        }
        *out = net_value(a.kind, net_double_bits(result));
        return XXEMUL_STATUS_OK;
    }
    if (!net_integer(a) || !net_integer(b)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "numeric operands required");
    if (opcode >= 0x62 && opcode <= 0x64) {
        if (b.kind != XXEMUL_DOTNET_VALUE_I4 && b.kind != XXEMUL_DOTNET_VALUE_NATIVE)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "shift count must be int32 or native int");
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
    if (a.kind != b.kind) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "comparison operand types differ");
    if (a.kind == XXEMUL_DOTNET_VALUE_F) {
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
static xxemul_status net_convert(xxemul_dotnet_vm *vm, uint32_t opcode, xxemul_dotnet_value input, xxemul_dotnet_value *out)
{
    unsigned width = 0;
    int sign = 1, checked = 0, source_unsigned = 0, floating = 0;
    xxemul_dotnet_value_kind kind = XXEMUL_DOTNET_VALUE_I4;
    uint64_t bits;
    long double numeric;
    if (!net_integer(input) && input.kind != XXEMUL_DOTNET_VALUE_F) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "conversion requires a numeric operand");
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
            width = vm->program->pointer_size * 8;
            sign = opcode == 0xd3;
            kind = XXEMUL_DOTNET_VALUE_NATIVE;
            break;
        case 0xd4:
        case 0xd5:
            width = vm->program->pointer_size * 8;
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
                    width = vm->program->pointer_size * 8;
                }
            } else if (opcode >= 0xb3 && opcode <= 0xba) {
                unsigned index = opcode - 0xb3;
                width = 8u << (index / 2);
                sign = !(index & 1);
                if (index >= 6) kind = XXEMUL_DOTNET_VALUE_I8;
            } else return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported conversion");
    }
    if (input.kind == XXEMUL_DOTNET_VALUE_F) numeric = (long double)net_double(input.bits);
    else {
        unsigned source_width = net_width(vm, input);
        uint64_t source = input.bits & net_mask(source_width);
        numeric = source_unsigned ? (long double)source : (long double)net_signed(source_width, source);
    }
    if (floating) {
        double number = (double)numeric;
        if (floating == 4) number = number > FLT_MAX ? INFINITY : number < -FLT_MAX ? -INFINITY : (float)number;
        *out = net_value(XXEMUL_DOTNET_VALUE_F, net_double_bits(number));
        return XXEMUL_STATUS_OK;
    }
    if (checked && net_integer(input)) {
        unsigned source_width = net_width(vm, input);
        uint64_t source = input.bits & net_mask(source_width);
        int64_t signed_source = net_signed(source_width, source);
        uint64_t maximum = sign ? (width == 64 ? (uint64_t)INT64_MAX : (UINT64_C(1) << (width - 1)) - 1) : net_mask(width);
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
    } else if (input.kind == XXEMUL_DOTNET_VALUE_F) {
        long double lower = sign ? -ldexpl(1.0L, (int)width - 1) : 0;
        long double upper = ldexpl(1.0L, (int)width - (sign ? 1 : 0));
        numeric = truncl(numeric);
        if (!isfinite(numeric) || numeric < lower || numeric >= upper) return net_managed_fail(vm, "System.OverflowException");
        bits = numeric < 0 ? (uint64_t)(int64_t)numeric : (uint64_t)numeric;
    } else {
        unsigned source_width = net_width(vm, input);
        bits = (uint64_t)net_signed(source_width, input.bits);
    }
    if (width < 64) {
        uint64_t mask = (UINT64_C(1) << width) - 1;
        bits &= mask;
        if (sign && (bits & (UINT64_C(1) << (width - 1)))) bits |= ~mask;
    }
    if (kind == XXEMUL_DOTNET_VALUE_I4) bits = (uint32_t)bits;
    *out = net_value(kind, bits);
    return XXEMUL_STATUS_OK;
}

static xxemul_status net_field(xxemul_dotnet_vm *vm, net_frame *frame, const net_operation *operation)
{
    uint32_t opcode = net_opcode(operation), token = (uint32_t)operation->operand;
    size_t index;
    const xxemul_dotnet_field *field;
    xxemul_dotnet_value value = {0, XXEMUL_DOTNET_VALUE_VOID}, receiver;
    net_object *object;
    net_property *property;
    xxemul_status status;
    int store = opcode == 0x7d || opcode == 0x80, is_static = opcode == 0x7e || opcode == 0x80;
    if ((token >> 24) == 10 && is_static) {
        const xxemul_dotnet_field_info *info = operation->binding.field_ref;
        xxemul_dotnet_type type;
        int handled = 0;
        if (!info || !vm->config.field_callback) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "external field requires callback: 0x%08x", token);
        if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
        status = vm->config.field_callback(vm->config.field_context, vm, info, store, &value, &handled);
        if (!handled) {
            vm->exception_reference = 0;
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "external field is not implemented: %s::%s", info->type_name, info->name);
        }
        if (vm->exception_reference && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_ADDRESS_FAULT;
        if (status != XXEMUL_STATUS_OK) return net_fail(vm, status, "external field callback failed: %s::%s", info->type_name, info->name);
        if (store) return XXEMUL_STATUS_OK;
        type = net_named_type(info->signature);
        if ((status = net_coerce(vm, &type, value, &receiver)) != XXEMUL_STATUS_OK) return status;
        return net_push(vm, frame, receiver);
    }
    field = operation->binding.field;
    if (!field) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "field token 0x%08x is not a local FieldDef", token);
    index = (token & 0x00ffffffu) - 1;
    if (!!(field->flags & 0x10) != is_static) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "field static/instance opcode mismatch");
    if (!field->type.supported) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported field type %s", field->type.name);
    if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
    if (is_static) {
        if ((status = net_initialize(vm, field->owner_token)) != XXEMUL_STATUS_OK) return status;
        if (store) {
            if ((status = net_coerce(vm, &field->type, value, &vm->static_fields[index])) == XXEMUL_STATUS_OK) vm->static_written[index] = 1;
            return status;
        }
        if ((field->flags & (0x8000 | 0x100)) && !vm->static_written[index])
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "constant/RVA field initialization unsupported: %s", field->name);
        return net_push(vm, frame, vm->static_fields[index]);
    }
    if ((status = net_pop(vm, frame, &receiver)) != XXEMUL_STATUS_OK || (status = net_require_object(vm, receiver, &object)) != XXEMUL_STATUS_OK) return status;
    if ((status = net_require_assignable(vm, object,
                                         field->info.type_name ? field->info.type_name : xxemul_dotnet_type_name(vm->program, field->owner_token),
                                         (uint16_t)(operation->operand >> 32))) != XXEMUL_STATUS_OK)
        return status;
    for (property = object->properties; property; property = property->next)
        if (property->field == index) break;
    if (store) {
        xxemul_dotnet_value coerced;
        if ((status = net_coerce_type(vm, &field->type, (uint16_t)(operation->operand >> 48), value, &coerced)) != XXEMUL_STATUS_OK) return status;
        if (!property) {
            property = (net_property *)net_alloc(vm, sizeof(*property));
            if (!property) return net_allocation_failure(vm, vm->allocation_status);
            property->field = index;
            property->next = object->properties;
            object->properties = property;
        }
        property->value = coerced;
        return XXEMUL_STATUS_OK;
    }
    if (!property && (field->flags & (0x8000 | 0x100)))
        return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "constant/RVA field initialization unsupported: %s", field->name);
    return net_push(vm, frame, property ? property->value : net_value(net_type_kind(&field->type), 0));
}
static xxemul_status net_array(xxemul_dotnet_vm *vm, net_frame *frame, const net_operation *operation)
{
    uint32_t opcode = net_opcode(operation);
    xxemul_dotnet_value value = {0, XXEMUL_DOTNET_VALUE_VOID}, index, receiver, normalized;
    net_object *array;
    xxemul_status status;
    int store = (opcode >= 0x9b && opcode <= 0xa2) || opcode == 0xa4;
    unsigned element = 0;
    xxemul_dotnet_type requested;
    if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
    if ((status = net_pop(vm, frame, &index)) != XXEMUL_STATUS_OK || (status = net_pop(vm, frame, &receiver)) != XXEMUL_STATUS_OK ||
        (status = net_require_object(vm, receiver, &array)) != XXEMUL_STATUS_OK)
        return status;
    if (!net_integer(index) || index.kind == XXEMUL_DOTNET_VALUE_I8) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array index must be int32 or native int");
    if (array->kind != 2) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array opcode requires a vector");
    if (index.bits >= array->length) return net_managed_fail(vm, "System.IndexOutOfRangeException");
    if (opcode == 0xa3 || opcode == 0xa4) {
        const char *name = operation->binding.type_name;
        if (!name) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid array element type token");
        requested = net_named_type(name);
        if (strcmp(name, array->element_type.name)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array element token/type mismatch");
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
                                                                                   : vm->program->pointer_size;
            unsigned expected_width = element == 4 || element == 5                    ? 1
                                      : element == 6 || element == 7                  ? 2
                                      : element == 8 || element == 9 || element == 12 ? 4
                                      : element == 10 || element == 13                ? 8
                                                                                      : vm->program->pointer_size;
            if (actual_width != expected_width || net_type_kind(&requested) != net_type_kind(&array->element_type))
                return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "array opcode/type mismatch");
        }
    }
    if (store) {
        if ((status = net_coerce(vm, &array->element_type, value, &normalized)) != XXEMUL_STATUS_OK) return status;
        array->elements[(size_t)index.bits] = normalized;
        return XXEMUL_STATUS_OK;
    }
    if ((status = net_coerce(vm, &requested, array->elements[(size_t)index.bits], &normalized)) != XXEMUL_STATUS_OK) return status;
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
static xxemul_status net_virtual_call_target(xxemul_dotnet_vm *vm, const net_object *object, size_t requested, size_t *target)
{
    const char *name = object->type_name;
    const xxemul_dotnet_class *type, *receiver_type;
    size_t depth;
    net_virtual_binding *bindings = vm->virtual_calls[requested % (sizeof(vm->virtual_calls) / sizeof(vm->virtual_calls[0]))];
    /* Two receivers at the same slot are common. Only cache metadata-backed
     * names and dispatch decisions. The caller still checks assignability. */
    for (depth = 0; depth < 2; ++depth)
        if (object->type_id && bindings[depth].type_id == object->type_id && bindings[depth].requested == requested) {
            *target = bindings[depth].target;
            return XXEMUL_STATUS_OK;
        }
    receiver_type = type = net_class_named(vm, name);
    for (depth = 0; name && depth <= vm->program->type_count; ++depth) {
        if (type && type->has_method_impl)
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "explicit MethodImpl virtual slots unsupported: %s", name);
        name = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
        type = name ? net_class_named(vm, name) : NULL;
    }
    *target = net_virtual_target(vm, requested, object);
    if (receiver_type && object->type_id) {
        bindings[1] = bindings[0];
        bindings[0] = (net_virtual_binding){requested, *target, object->type_id};
    }
    return XXEMUL_STATUS_OK;
}
void xxemul_dotnet_vm_bind_bcl(xxemul_dotnet_vm *vm, uint64_t *calls, const size_t *native_bytes, size_t native_limit)
{
    vm->bcl_calls = calls;
    vm->bcl_native_bytes = native_bytes;
    vm->bcl_native_limit = native_limit;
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

static xxemul_status net_call(xxemul_dotnet_vm *vm, net_frame *frame, net_operation *operation)
{
    uint32_t opcode = net_opcode(operation), token = (uint32_t)operation->operand;
    size_t target = operation->binding.method, count, begin;
    const xxemul_dotnet_method *method;
    xxemul_dotnet_value result;
    xxemul_status status;
    size_t caller_method = vm->result->method_index;
    uint32_t caller_pc = vm->result->pc;
    uint16_t receiver_id = 0;
    int receiver_checked = 0;
    size_t previous_caller = vm->callback_caller;
    if (target == SIZE_MAX) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved method token 0x%08x", token);
    method = &vm->program->methods[target];
    count = method->signature.parameter_count + (method->signature.has_this ? 1u : 0u);
    if (opcode == 0x73) {
        xxemul_dotnet_value small_arguments[8];
        xxemul_dotnet_value *arguments;
        uint32_t reference;
        size_t bytes;
        if (strcmp(method->info.name, ".ctor") || !method->signature.has_this || method->signature.return_type.element_type != 1)
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "newobj requires an instance constructor");
        if (!count || frame->count < count - 1) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "constructor argument stack underflow");
        if (count > SIZE_MAX / sizeof(*arguments)) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "constructor arguments exceed frame budget");
        bytes = count * sizeof(*arguments);
        if (bytes > vm->config.max_frame_bytes - vm->frame_bytes) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "constructor arguments exceed frame budget");
        if ((status = net_initialize(vm, method->owner_token)) != XXEMUL_STATUS_OK) return status;
        {
            const xxemul_dotnet_class *type = net_method_owner(vm, target);
            const char *parent = type && type->extends_token ? xxemul_dotnet_type_name(vm->program, type->extends_token) : NULL;
            if ((type && (type->is_generic || (type->flags & (0x20 | 0x80)))) || (parent && (!strcmp(parent, "System.ValueType") || !strcmp(parent, "System.Enum"))))
                return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "abstract/interface/generic/value-type construction unsupported");
        }
        status = xxemul_dotnet_vm_new_object(vm, method->info.type_name, &reference);
        if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
        arguments = bytes <= sizeof(small_arguments) ? small_arguments : (xxemul_dotnet_value *)malloc(bytes);
        if (!arguments) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
        vm->frame_bytes += bytes;
        arguments[0] = net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
        begin = frame->count - (count - 1);
        if (count > 1) memcpy(arguments + 1, frame->stack + begin, (count - 1) * sizeof(*arguments));
        frame->count = begin;
        vm->callback_caller = caller_method;
        status = net_execute(vm, target, arguments, count, &result);
        vm->callback_caller = previous_caller;
        vm->frame_bytes -= bytes;
        if (arguments != small_arguments) free(arguments);
        if (status == XXEMUL_STATUS_OK) {
            vm->result->method_index = caller_method;
            vm->result->pc = caller_pc;
        }
        return status == XXEMUL_STATUS_OK ? net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference)) : status;
    }
    if (frame->count < count) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "call argument stack underflow");
    begin = frame->count - count;
    /* FSharp.Core Array.zeroCreate<T>(n): a generic method instantiation whose
     * generic return type the bounded signature model cannot describe. Handle
     * it directly from the MethodSpec's recorded element type (every F# sample
     * allocates its work buffer this way) instead of a full generics path. */
    if ((token >> 24) == 0x2b && count == 1 && method->info.type_name && method->info.name &&
        !strcmp(method->info.type_name, "Microsoft.FSharp.Collections.ArrayModule") && !strcmp(method->info.name, "ZeroCreate")) {
        static const struct {
            uint8_t e;
            const char *name;
        } kinds[] = {{0x02, "System.Boolean"}, {0x03, "System.Char"},   {0x04, "System.SByte"}, {0x05, "System.Byte"},  {0x06, "System.Int16"},
                     {0x07, "System.UInt16"},  {0x08, "System.Int32"},  {0x09, "System.UInt32"}, {0x0a, "System.Int64"}, {0x0b, "System.UInt64"},
                     {0x0c, "System.Single"},  {0x0d, "System.Double"}};
        uint8_t element = (token & 0xffffff) <= vm->program->methodspec_count ? vm->program->methodspec_element[(token & 0xffffff) - 1] : 0;
        const char *element_name = "System.Object";
        uint32_t reference = 0;
        size_t k;
        int64_t length;
        for (k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k)
            if (kinds[k].e == element) element_name = kinds[k].name;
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
    if (opcode == 0x6f) {
        net_object *object;
        net_code_cache *callee = &vm->code_cache[target];
        if (!method->signature.has_this) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "callvirt requires instance method");
        if ((status = net_require_object(vm, frame->stack[begin], &object)) != XXEMUL_STATUS_OK) return status;
        if (!callee->receiver_id) callee->receiver_id = net_stable_type_id(vm, method->info.type_name);
        if ((status = net_require_assignable(vm, object, method->info.type_name, callee->receiver_id)) != XXEMUL_STATUS_OK) return status;
        if ((status = net_virtual_call_target(vm, object, target, &target)) != XXEMUL_STATUS_OK) return status;
        if (target == operation->binding.method && object->kind == 1) receiver_id = object->type_id;
        /* A hit proves that repeating this check cannot call an external
         * assignability provider. Misses still run in the callee. */
        receiver_checked = net_cached_relation(vm, object->type_id, vm->code_cache[target].receiver_id) == 1;
    }
    vm->callback_caller = caller_method;
    status = net_execute_call(vm, target, frame->stack + begin, count, &result, receiver_checked);
    vm->callback_caller = previous_caller;
    frame->count = begin;
    if (status != XXEMUL_STATUS_OK) return status;
    if (receiver_id && vm->bcl_calls && !method->info.is_executable && !method->local_count && !method->clause_count &&
        vm->code_cache[target].intrinsic == 1) {
        unsigned service = vm->code_cache[target].bcl_binding >> 24;
        if (service && ((service == XXEMUL_DOTNET_STRING_LENGTH && count == 1) ||
                        (service == XXEMUL_DOTNET_STRING_CHAR && count == 2 && method->signature.parameters[0].element_type == 8)))
            operation->operand = token | ((uint64_t)receiver_id << 32) | ((uint64_t)service << 48);
    }
    vm->result->method_index = caller_method;
    vm->result->pc = caller_pc;
    return result.kind == XXEMUL_DOTNET_VALUE_VOID ? XXEMUL_STATUS_OK : net_push(vm, frame, result);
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
static size_t net_next_finally(const xxemul_dotnet_method *method, const net_transfer *transfer)
{
    size_t i, selected = SIZE_MAX;
    for (i = 0; i < method->clause_count; ++i) {
        const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
        if (clause->flags != 2 && !(transfer->exceptional && clause->flags == 4)) continue;
        if (!net_protected(method, i, transfer->origin) || (transfer->target != UINT32_MAX && net_protected(method, i, transfer->target))) continue;
        if (net_inside(transfer->origin, clause->handler_offset, clause->handler_length)) continue;
        if (transfer->previous_finally != SIZE_MAX && !net_finally_before(method, transfer->previous_finally, i)) continue;
        if (selected == SIZE_MAX || net_finally_before(method, i, selected)) selected = i;
    }
    return selected;
}
static void net_clear_exception_result(xxemul_dotnet_vm *vm)
{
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
                    ? SIZE_MAX : net_next_finally(method, transfer);
    frame->count = 0;
    if (finalizer != SIZE_MAX) {
        transfer->active_finally = finalizer;
        transfer->previous_finally = finalizer;
        *next = method->clauses[finalizer].handler_offset;
        net_clear_exception_result(vm);
        return XXEMUL_STATUS_OK;
    }
    {
        net_transfer finished = *transfer;
        --frame->transfer_count;
        if (!finished.exceptional) {
            *next = finished.target;
            return XXEMUL_STATUS_OK;
        }
        if (finished.catch_clause != SIZE_MAX) {
            frame->caught[finished.catch_clause] = finished.exception;
            *next = method->clauses[finished.catch_clause].handler_offset;
            net_clear_exception_result(vm);
            return net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, finished.exception));
        }
        vm->exception_reference = finished.exception;
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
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
    return net_continue_transfer(vm, method, frame, next);
}
static xxemul_status net_dispatch_exception(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, net_frame *frame, uint32_t pc, uint32_t *next)
{
    net_object *exception = net_object_at(vm, vm->exception_reference);
    size_t i, selected = SIZE_MAX;
    if (!exception) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "invalid pending exception object");
    for (i = 0; i < method->clause_count; ++i) {
        const xxemul_dotnet_exception_clause *clause = &method->clauses[i];
        const char *name;
        int match;
        if (clause->flags || !net_inside(pc, clause->try_offset, clause->try_length)) continue;
        name = xxemul_dotnet_type_name(vm->program, clause->class_token_or_filter_offset);
        if (!name) return net_fail(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid catch class");
        match = net_object_assignable(vm, exception, name, net_stable_type_id(vm, name));
        if (match < 0) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown exception type relationship: %s -> %s", exception->type_name, name);
        if (match && (selected == SIZE_MAX || clause->try_length < method->clauses[selected].try_length)) selected = i;
    }
    return net_begin_transfer(vm, method, frame, pc, selected == SIZE_MAX ? UINT32_MAX : method->clauses[selected].handler_offset, selected, vm->exception_reference,
                              next);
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
        if ((!from_try && to_try && (target != clause->try_offset || (!leave && stack_count))) || (!from_handler && to_handler) ||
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
        if (from_handler != to_handler ||
            (!net_inside(origin, clause->try_offset, clause->try_length) && net_inside(target, clause->try_offset, clause->try_length) && stack_count) ||
            (net_inside(origin, clause->try_offset, clause->try_length) && !net_inside(target, clause->try_offset, clause->try_length)))
            return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "fallthrough crosses an exception region");
    }
    return XXEMUL_STATUS_OK;
}

/* Only ldloca/ldarga slots from a live call are addressable here. Resolve
 * the identity to a real slot before reading or writing its typed value. */
static xxemul_dotnet_value *net_managed_slot(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, const xxemul_dotnet_type **type)
{
    net_frame *frame;
    if (address.kind != XXEMUL_DOTNET_VALUE_BYREF || !address.bits) return NULL;
    for (frame = vm->frame; frame; frame = frame->caller) {
        const xxemul_dotnet_method *method = &vm->program->methods[frame->location.method_index];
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
    return NULL;
}

static xxemul_status net_indirect(xxemul_dotnet_vm *vm, net_frame *frame, uint32_t opcode)
{
    xxemul_dotnet_value address, value, normalized, *slot;
    const xxemul_dotnet_type *type;
    xxemul_status status;
    int store = opcode >= 0x51;
    int compatible;
    if (store && (status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) return status;
    if ((status = net_pop(vm, frame, &address)) != XXEMUL_STATUS_OK) return status;
    slot = net_managed_slot(vm, address, &type);
    if (!slot) return net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "indirect operation requires a live argument or local");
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
    if (!compatible) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "indirect operation does not match the slot type");
    if (store) {
        status = net_coerce(vm, type, value, &normalized);
        if (status == XXEMUL_STATUS_OK) *slot = normalized;
        return status;
    }
    if (slot->kind != net_type_kind(type)) return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "uninitialized indirect slot");
    value = *slot;
    if (opcode == 0x46) value.bits = (uint32_t)(int32_t)(int8_t)value.bits;
    if (opcode == 0x47) value.bits = (uint8_t)value.bits;
    if (opcode == 0x48) value.bits = (uint32_t)(int32_t)(int16_t)value.bits;
    if (opcode == 0x49) value.bits = (uint16_t)value.bits;
    return net_push(vm, frame, value);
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

static inline int net_fast_convert_i4(uint32_t opcode, xxemul_dotnet_value *value)
{
    uint32_t bits = (uint32_t)value->bits;
    if (value->kind != XXEMUL_DOTNET_VALUE_I4) {
        if (value->kind != XXEMUL_DOTNET_VALUE_I8 || (opcode != 0x69 && opcode != 0x6d)) return 0;
        *value = net_value(XXEMUL_DOTNET_VALUE_I4, bits);
        return 1;
    }
    switch (opcode) {
        case 0x6c: *value = net_value(XXEMUL_DOTNET_VALUE_F, net_double_bits((double)net_s32(bits))); break;
        case 0x6a: case 0x6e: *value = net_value(XXEMUL_DOTNET_VALUE_I8, (uint64_t)(int64_t)net_s32(bits)); break;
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
    if (!expected || value->kind != expected) return 0;
    if (expected == XXEMUL_DOTNET_VALUE_I4) value->bits = net_coerce_i4(type->element_type, (uint32_t)value->bits);
    else if (expected == XXEMUL_DOTNET_VALUE_OBJECT && value->bits) {
        const net_object *object = net_object_at(vm, value->bits);
        if (!object || net_cached_relation(vm, object->type_id, type_id) != 1) return 0;
    } else if (expected == XXEMUL_DOTNET_VALUE_NATIVE) value->bits = net_native_mask(vm, value->bits);
    else if (expected == XXEMUL_DOTNET_VALUE_F && type->element_type == 12) return 0;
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
        index_kind == NET_FAST_I4_ADD_STORE || index_kind == NET_FAST_I4_BRANCH_LESS) {
        unsigned kind = (unsigned)index_op->binding.method & 7u;
        index_kind = kind == NET_LOAD_ARG ? NET_FAST_ARG : kind == NET_LOAD_LOCAL ? NET_FAST_LOCAL : NET_FAST_NONE;
    }
    if (index_kind == NET_FAST_ARG && slot < frame->location.argument_count) index = &frame->arguments[slot];
    else if ((index_kind == NET_FAST_LOCAL || index_kind == NET_FAST_INITIAL_LOCAL) && slot < method->local_count)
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
    if (!service || *count < arguments || vm->depth >= vm->config.max_call_depth) return 0;
    base = stack + *count - arguments;
    if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
    object = net_object_at(vm, base[0].bits);
    if (!object || object->kind != 1 || object->type_id != (uint16_t)(binding >> 32)) return 0;
    method = &vm->program->methods[operation->binding.method];
    slots = method->info.max_stack;
    bytes = (slots + arguments) * sizeof(*base);
    if (slots > vm->config.max_stack_values - vm->stack_values || bytes > vm->config.max_frame_bytes - vm->frame_bytes ||
        bytes > vm->frames[vm->depth].capacity) return 0;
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

/* Execute straight-line stack operations and ordinary integer branches with
 * the counters held locally. Before an operation that can fail or call out,
 * return its original IL offset and let the checked dispatcher execute it. */
static uint32_t net_fast_steps(xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, const net_code_cache *cache, net_frame *frame, uint32_t pc,
                               xxemul_dotnet_value *returned, int *did_return)
{
    xxemul_dotnet_result *result = vm->result;
    uint64_t *shared = vm->config.shared_instruction_budget;
    uint64_t available, initial;
    const net_operation *previous = NULL;
    size_t count = frame->count;
    int has_eh = method->clause_count != 0;
    xxemul_dotnet_value *stack = frame->stack;
    const net_operation *operation = &cache->operations[cache->positions[pc]];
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
                if (!count || !net_fast_convert_i4(opcode, &stack[count - 1])) goto done;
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
                finalizer = cache->finalizer_count == 1 ? SIZE_MAX : net_next_finally(method, transfer);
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
                unsigned consumed = opcode == 0xa2 ? 3u : 2u;
                xxemul_dotnet_value *base, item;
                net_object *array;
                size_t at;
                if (count < consumed) goto done;
                base = stack + count - consumed;
                if (base[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || base[1].kind != XXEMUL_DOTNET_VALUE_I4) goto done;
                array = net_object_at(vm, base[0].bits);
                if (!array || array->kind != 2 || base[1].bits >= array->length || !array->element_type.token) goto done;
                at = (size_t)base[1].bits;
                item = consumed == 3 ? base[2] : array->elements[at];
                if (!net_fast_coerce(vm, &array->element_type, (uint16_t)array->element_type.token, &item)) goto done;
                if (consumed == 3) {
                    array->elements[at] = item;
                    count -= 3;
                } else {
                    *base = item;
                    --count;
                }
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

static xxemul_status net_body(xxemul_dotnet_vm *vm, size_t method_index, net_frame *frame, xxemul_dotnet_value *result)
{
    const xxemul_dotnet_method *method = &vm->program->methods[method_index];
    const net_code_cache *cache = &vm->code_cache[method_index];
    int fast = cache->operations && !vm->debug && !vm->config.trace_callback;
    uint32_t pc = 0;
#define NET_BODY_FAIL(...)              \
    do {                                \
        status = net_fail(__VA_ARGS__); \
        goto instruction_failed;        \
    } while (0)
    while (pc < method->info.code_size) {
        net_operation decoded;
        net_operation *operation = &decoded;
        uint32_t opcode = 0, next, sequential, token;
        uint64_t operand;
        xxemul_status status = XXEMUL_STATUS_OK;
        xxemul_dotnet_value a, b, value;
        size_t index;
        int answer, eh_transfer = 0;
        if (fast) {
            int returned = 0;
            pc = net_fast_steps(vm, method, cache, frame, pc, result, &returned);
            if (returned) return XXEMUL_STATUS_OK;
            if (pc == method->info.code_size) break;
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
            if (status != XXEMUL_STATUS_OK) return status;
        }
        ++vm->result->instructions;
        if (vm->config.shared_instruction_budget) --*vm->config.shared_instruction_budget;
        if (vm->config.trace_callback) vm->config.trace_callback(vm->config.trace_context, &method->info, pc, xxbyte_dotnet_mnemonic(operation->mnemonic_id));
        if (!(cache->boundaries[pc] & NET_OPERAND_BOUND)) {
            net_bind_operation(vm, method, operation);
            if (cache->operations) cache->boundaries[pc] |= NET_OPERAND_BOUND;
        }
        opcode = net_opcode(operation);
        operand = operation->operand;
        token = (uint32_t)operand;
        next = sequential = operation->next;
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
                status = net_push(vm, frame, frame->arguments[index]);
                break;
            }
            case 0x10: case 0x10b: {
                index = (size_t)operand;
                if (index >= method->signature.parameter_count + (method->signature.has_this ? 1u : 0u))
                    NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "argument index out of bounds");
                if ((status = net_pop(vm, frame, &value)) == XXEMUL_STATUS_OK) {
                    if (method->signature.has_this && !index) {
                        xxemul_dotnet_type receiver = net_named_type(method->info.type_name);
                        status = net_coerce(vm, &receiver, value, &frame->arguments[index]);
                    } else status = net_coerce(vm, &method->signature.parameters[index - (method->signature.has_this ? 1u : 0u)], value, &frame->arguments[index]);
                }
                break;
            }
            case 0x06: case 0x07: case 0x08: case 0x09: case 0x11:
            case 0x10c: {
                index = (size_t)operand;
                if (index >= method->local_count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "local index out of bounds");
                if (frame->locals[index].kind == XXEMUL_DOTNET_VALUE_VOID) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "read of uninitialized local");
                status = net_push(vm, frame, frame->locals[index]);
                break;
            }
            case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x13:
            case 0x10e: {
                index = (size_t)operand;
                if (index >= method->local_count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "local index out of bounds");
                if ((status = net_pop(vm, frame, &value)) == XXEMUL_STATUS_OK) status = net_coerce_type(vm, &method->locals[index], (uint16_t)operation->binding.valid_token, value, &frame->locals[index]);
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
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_F, operand));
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
                break;
            case 0x2a: {
                for (index = 0; index < method->clause_count; ++index) {
                    const xxemul_dotnet_exception_clause *clause = &method->clauses[index];
                    if (net_inside(pc, clause->try_offset, clause->try_length) || net_inside(pc, clause->handler_offset, clause->handler_length))
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ret cannot exit an exception region; use leave");
                }
                size_t expected = method->signature.return_type.element_type == 1 ? 0 : 1;
                if (frame->count != expected) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ret requires exactly %u evaluation stack values", (unsigned)expected);
                if (!expected) {
                    *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
                    return XXEMUL_STATUS_OK;
                }
                return net_coerce(vm, &method->signature.return_type, frame->stack[0], result);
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
                    if (invert && branch != 8 && a.kind == XXEMUL_DOTNET_VALUE_F) unsign = !unsign;
                    if ((status = net_compare(vm, a, b, relation, unsign, &answer)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if (invert) answer = !answer;
                }
                if (answer) {
                    status = net_branch(vm, method_index, (int64_t)operand, &next);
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
                    status = net_branch(vm, method_index, target, &next);
                    if (status == XXEMUL_STATUS_OK) status = net_eh_branch(vm, method, pc, next, 0, frame->count);
                }
                break;
            }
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
                    (status = net_binary(vm, opcode, a, b, &value)) == XXEMUL_STATUS_OK)
                    status = net_push(vm, frame, value);
                break;
            }
            case 0x65: case 0x66: {
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (value.kind == XXEMUL_DOTNET_VALUE_F && opcode == 0x65) value.bits = net_double_bits(-net_double(value.bits));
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
                    size_t bytes, i;
                    const char *text = xxemul_dotnet_user_string(vm->program, token, &bytes);
                    if (!text) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid user string token 0x%08x", token);
                    /* The first use must still pick the oldest equal string,
                     * including strings created by a host callback. */
                    for (i = 0; i < vm->object_count; ++i) {
                        net_object *object = vm->objects[i];
                        if (object->kind == 1 && object->length == bytes && !memcmp(object->string, text, bytes)) {
                            reference = (uint32_t)i + 1;
                            break;
                        }
                    }
                    if (!reference && (status = xxemul_dotnet_vm_new_string(vm, text, bytes, &reference)) != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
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
                    if ((status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    answer = net_object_assignable(vm, object, name, (uint16_t)(operation->operand >> 32));
                    if (answer < 0) NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unknown cast relationship: %s -> %s", object->type_name, name);
                    if (!answer) {
                        if (opcode == 0x74) {
                            status = net_managed_fail(vm, "System.InvalidCastException");
                            goto instruction_failed;
                        }
                        value.bits = 0;
                    }
                }
                status = net_push(vm, frame, value);
                break;
            }
            case 0x7b: case 0x7d: case 0x7e: case 0x80:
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
                status = xxemul_dotnet_vm_new_array(vm, name, (size_t)value.bits, &reference);
                if (status != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
                break;
            }
            case 0x8e: {
                net_object *array;
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK || (status = net_require_object(vm, value, &array)) != XXEMUL_STATUS_OK)
                    goto instruction_failed;
                if (array->kind != 2) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ldlen requires vector");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, array->length));
                break;
            }
            case 0x90: case 0x91: case 0x92: case 0x93: case 0x94:
            case 0x95: case 0x96: case 0x97: case 0x98: case 0x99:
            case 0x9a: case 0x9b: case 0x9c: case 0x9d: case 0x9e:
            case 0x9f: case 0xa0: case 0xa1: case 0xa2: case 0xa3:
            case 0xa4:
                status = net_array(vm, frame, operation);
                break;
            case 0xdd: case 0xde: {
                eh_transfer = 1;
                status = net_branch(vm, method_index, (int64_t)operand, &next);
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
            case 0xdc: {
                eh_transfer = 1;
                if (!frame->transfer_count || frame->count) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "endfinally requires an active handler and empty stack");
                {
                    size_t active = frame->transfers[frame->transfer_count - 1].active_finally;
                    if (active == SIZE_MAX || !net_inside(pc, method->clauses[active].handler_offset, method->clauses[active].handler_length))
                        NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "endfinally outside its active handler");
                }
                status = net_continue_transfer(vm, method, frame, &next);
                if (status != XXEMUL_STATUS_OK) return status; /* Already searched this frame. */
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
                    if (!clause->flags && frame->caught[index] && net_inside(pc, clause->handler_offset, clause->handler_length) &&
                        (caught == SIZE_MAX || clause->handler_length < method->clauses[caught].handler_length))
                        caught = index;
                }
                if (caught == SIZE_MAX) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "rethrow outside a catch handler");
                vm->exception_reference = frame->caught[caught];
                status = net_fail(vm, XXEMUL_STATUS_ADDRESS_FAULT, "managed exception rethrow");
                break;
            }
            case 0x106: {
                if (operation->binding.method == SIZE_MAX) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid ldftn token");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, token));
                break;
            }
            case 0xd0: {
                if (!operation->binding.valid_token) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid ldtoken metadata handle");
                status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_NATIVE, token));
                break;
            }
            case 0x8c: case 0xa5: {
                const char *name = operation->binding.type_name;
                xxemul_dotnet_type type;
                net_object *object;
                if (!name) NET_BODY_FAIL(vm, XXEMUL_STATUS_INVALID_IMAGE, "invalid boxing type token");
                type = net_named_type(name);
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (net_type_kind(&type) == XXEMUL_DOTNET_VALUE_OBJECT) {
                    status = net_coerce(vm, &type, value, &a);
                    if (status == XXEMUL_STATUS_OK) status = net_push(vm, frame, a);
                } else if (opcode == 0x8c) {
                    uint32_t reference;
                    if ((status = net_coerce(vm, &type, value, &a)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if ((status = net_add_object(vm, name, 3, &reference)) != XXEMUL_STATUS_OK) return net_allocation_failure(vm, status);
                    vm->objects[reference - 1]->boxed = a;
                    status = net_push(vm, frame, net_value(XXEMUL_DOTNET_VALUE_OBJECT, reference));
                } else {
                    if ((status = net_require_object(vm, value, &object)) != XXEMUL_STATUS_OK) goto instruction_failed;
                    if (object->kind != 3 || strcmp(object->type_name, name)) {
                        status = net_managed_fail(vm, "System.InvalidCastException");
                        goto instruction_failed;
                    }
                    status = net_push(vm, frame, object->boxed);
                }
                break;
            }
            case 0xc3: {
                if ((status = net_pop(vm, frame, &value)) != XXEMUL_STATUS_OK) goto instruction_failed;
                if (value.kind != XXEMUL_DOTNET_VALUE_F) NET_BODY_FAIL(vm, XXEMUL_STATUS_DECODE_ERROR, "ckfinite requires floating operand");
                if (!isfinite(net_double(value.bits))) {
                    status = net_managed_fail(vm, "System.ArithmeticException");
                    goto instruction_failed;
                }
                status = net_push(vm, frame, value);
                break;
            }
            default:
                NET_BODY_FAIL(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported CIL %s (0x%x) at IL_%04x in %s", xxbyte_dotnet_mnemonic(operation->mnemonic_id), opcode,
                             pc, method->info.selector ? method->info.selector : "?");
        }
    instruction_failed:
        if (status != XXEMUL_STATUS_OK) {
            if (!vm->exception_reference || !method->clause_count) return status;
            eh_transfer = 1;
            status = net_dispatch_exception(vm, method, frame, pc, &next);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (!eh_transfer && method->clause_count && (next != sequential || next == method->info.code_size || (cache->boundaries[next] & NET_REGION_CHANGE)) &&
            (status = net_eh_fallthrough(vm, method, pc, next, frame->count)) != XXEMUL_STATUS_OK) return status;
        /* Branch legality depends on the stack only when entering a try.
         * A checked nonempty edge is also valid with an empty stack. */
        if (status == XXEMUL_STATUS_OK && !eh_transfer && method->clause_count && next != sequential && opcode >= 0x2b && opcode <= 0x44)
            operation->binding.method = frame->count ? 2 : 1;
        pc = next;
    }
    return net_fail(vm, XXEMUL_STATUS_DECODE_ERROR, "method falls off the end without ret");
#undef NET_BODY_FAIL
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
    unsigned next_register = 2, depth = 0, i;
    if (!callee->operations || method->signature.has_this || method->local_count || !method->signature.return_type.supported ||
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
    if (callee->small_frame || callee->intrinsic != 1 || method->clause_count || count > 3 || method->local_count > 2 ||
        method->signature.parameter_count > 2 || vm->debug || vm->config.trace_callback) return;
    for (i = 0; i < method->signature.parameter_count; ++i)
        if ((method->signature.parameters[i].element_type & ~1u) != 8) return;
    for (i = 0; i < method->local_count; ++i)
        if ((method->locals[i].element_type & ~1u) != 8) return;
    if (!method->signature.has_this && !callee->is_initializer) {
        size_t owner = net_initializer_owner(vm->program, method->owner_token);
        /* Success while a type initializer is running is provisional. */
        if (owner != SIZE_MAX && vm->class_states[owner] != 2) return;
    }
    callee->initial_local_kind = method->info.init_locals ? XXEMUL_DOTNET_VALUE_I4 : XXEMUL_DOTNET_VALUE_VOID;
    callee->leaf_access = (uint8_t)net_classify_leaf_access(method, callee->operations);
    if (!callee->leaf_access) net_cache_scalar_leaf(vm, method, callee, count);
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

/* The decoded registers represent only Int32 values. Each destination
 * follows its sources, and the operations have no exceptional cases. */
static int net_execute_scalar_leaf(xxemul_dotnet_vm *vm, const net_code_cache *callee, const xxemul_dotnet_value *arguments,
                                   size_t argument_count, xxemul_dotnet_value *result)
{
    const net_scalar_leaf *leaf = callee->scalar_leaf;
    uint32_t registers[NET_SCALAR_REGISTERS];
    unsigned i;
    if (!net_leaf_fits(vm, leaf->steps)) return 0;
    memcpy(registers, leaf->registers, sizeof(registers));
    for (i = 0; i < argument_count; ++i) registers[i] = (uint32_t)arguments[i].bits;
    for (i = 0; i < leaf->count; ++i) {
        const net_scalar_operation *binary = &leaf->operations[i];
        if (!net_binary_i4(binary->opcode, registers[binary->left], registers[binary->right], &registers[binary->destination]))
            return 0;
    }
    *result = net_value(XXEMUL_DOTNET_VALUE_I4, registers[leaf->result]);
    net_charge_leaf(vm, callee, leaf->steps);
    return 1;
}

/* A warm accessor can skip the frame only if its complete body fits the
 * remaining budget and its sole read or write can use the checked cache. */
static int net_execute_leaf_access(xxemul_dotnet_vm *vm, const net_code_cache *callee, const xxemul_dotnet_value *arguments,
                                   xxemul_dotnet_value *result)
{
    unsigned kind = callee->leaf_access;
    unsigned steps = kind == NET_LEAF_FIELD_READ ? 3u : kind == NET_LEAF_FIELD_WRITE ? 4u : kind == NET_LEAF_ELEMENT_READ ? 5u : 6u;
    xxemul_dotnet_value value = arguments[0];
    const net_operation *field = callee->operations + (kind == NET_LEAF_FIELD_WRITE ? 2 : 1);
    if (!field->binding.field || !(uint16_t)(field->operand >> 32) || !net_leaf_fits(vm, steps)) return 0;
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
    net_charge_leaf(vm, callee, steps);
    return 1;
}

static xxemul_status net_execute_small_frame(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_method *method,
                                             const net_code_cache *callee, xxemul_dotnet_value *data,
                                             const xxemul_dotnet_value *arguments, size_t count, size_t bytes,
                                             xxemul_dotnet_value *result)
{
    net_frame frame = {
        .caller = vm->frame, .location = {.method_index = index, .argument_count = count, .local_count = method->local_count},
        .arguments = data, .locals = data + count, .stack = data + count + method->local_count, .capacity = method->info.max_stack
    };
    xxemul_status status;
    size_t i;
    if (count) memcpy(data, arguments, count * sizeof(*data));
    for (i = 0; i < method->local_count; ++i)
        frame.locals[i] = net_value((xxemul_dotnet_value_kind)callee->initial_local_kind, 0);
    ++vm->depth;
    vm->frame_bytes += bytes;
    vm->stack_values += frame.capacity;
    vm->frame = &frame;
    status = net_body(vm, index, &frame, result);
    vm->frame = frame.caller;
    vm->stack_values -= frame.capacity;
    vm->frame_bytes -= bytes;
    --vm->depth;
    return status;
}

static xxemul_status net_execute_call(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                      size_t argument_count, xxemul_dotnet_value *result, int receiver_checked)
{
    const xxemul_dotnet_method *method = &vm->program->methods[index];
    net_code_cache *callee = &vm->code_cache[index];
    net_frame frame = {0};
    net_frame_storage *storage;
    size_t count, bytes, i;
    xxemul_status status;
    vm->result->method_index = index;
    vm->result->pc = 0;
    if (vm->depth >= vm->config.max_call_depth) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "CIL call depth limit reached");
    if (callee->small_frame) {
        bytes = callee->frame_bytes - 1;
        storage = &vm->frames[vm->depth];
        if (storage->data && bytes <= storage->capacity && bytes <= vm->config.max_frame_bytes - vm->frame_bytes &&
            method->info.max_stack <= vm->config.max_stack_values - vm->stack_values &&
            net_small_frame_arguments(vm, method, callee, arguments, argument_count, receiver_checked)) {
            if (callee->leaf_access && net_execute_leaf_access(vm, callee, arguments, result)) return XXEMUL_STATUS_OK;
            if (callee->scalar_leaf && net_execute_scalar_leaf(vm, callee, arguments, argument_count, result)) return XXEMUL_STATUS_OK;
            return net_execute_small_frame(vm, index, method, callee, storage->data, arguments, argument_count, bytes, result);
        }
    }
    if (!callee->signature_checked) {
        if (!method->signature.supported || method->signature.generic || method->signature.vararg || method->signature.explicit_this)
            return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported method signature: %s", method->info.selector);
        {
            const xxemul_dotnet_class *owner = net_method_owner(vm, index);
            if (owner && owner->is_generic) return net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "generic declaring type unsupported: %s", owner->name);
        }
        for (i = 0; i < method->signature.parameter_count && i < sizeof(callee->parameters) / sizeof(*callee->parameters); ++i) {
            const xxemul_dotnet_type *type = &method->signature.parameters[i];
            if (net_type_kind(type) == XXEMUL_DOTNET_VALUE_OBJECT && type->name)
                callee->parameters[i] = net_stable_type_id(vm, type->name);
        }
        callee->is_initializer = (uint8_t)(!method->signature.has_this && method->info.name && !strcmp(method->info.name, ".cctor"));
        callee->signature_checked = 1;
    }
    count = method->signature.parameter_count + (method->signature.has_this ? 1u : 0u);
    if (argument_count != count)
        return net_fail(vm, XXEMUL_STATUS_INVALID_ARGUMENT, "method expects %u arguments, received %u", (unsigned)count, (unsigned)argument_count);
    if (method->signature.has_this && !receiver_checked) {
        net_object *object;
        if ((status = net_require_object(vm, arguments[0], &object)) != XXEMUL_STATUS_OK) return status;
        if (!callee->receiver_id) callee->receiver_id = net_stable_type_id(vm, method->info.type_name);
        if ((status = net_require_assignable(vm, object, method->info.type_name, callee->receiver_id)) != XXEMUL_STATUS_OK) return status;
    }
    if (!callee->intrinsic)
        callee->intrinsic = (uint8_t)(vm->config.intrinsic_callback &&
            (!vm->intrinsic_filter || vm->intrinsic_filter(vm->config.intrinsic_context, &method->info)) ? 2 : 1);
    if (callee->intrinsic == 2) {
        int handled = 0;
        *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
        ++vm->depth; /* Native intrinsics cannot bypass the shared reentry cap. */
        status = vm->config.intrinsic_callback(vm->config.intrinsic_context, vm, &method->info, arguments, count, result, &handled);
        --vm->depth;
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
            return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "CIL frame size overflow");
        bytes = (count + method->local_count + method->info.max_stack) * sizeof(xxemul_dotnet_value);
        if (method->clause_count) {
            size_t extra;
            if (method->clause_count == SIZE_MAX || method->clause_count + 1 > SIZE_MAX / sizeof(net_transfer))
                return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "exception frame size overflow");
            extra = (method->clause_count + 1) * sizeof(net_transfer);
            if (method->clause_count > (SIZE_MAX - extra) / sizeof(uint32_t) || bytes > SIZE_MAX - extra - method->clause_count * sizeof(uint32_t))
                return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "exception frame size overflow");
            bytes += extra + method->clause_count * sizeof(uint32_t);
        }
        if (bytes != SIZE_MAX) callee->frame_bytes = bytes + 1;
    }
    if (bytes > vm->config.max_frame_bytes - vm->frame_bytes) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "CIL frame byte limit reached");
    if (method->info.max_stack > vm->config.max_stack_values - vm->stack_values) return net_fail(vm, XXEMUL_STATUS_LIMIT_REACHED, "CIL stack slot limit reached");
    storage = &vm->frames[vm->depth];
    frame.arguments = (xxemul_dotnet_value *)net_acquire_frame(vm, storage, bytes ? bytes : 1);
    if (!frame.arguments) return net_allocation_failure(vm, XXEMUL_STATUS_OUT_OF_MEMORY);
    frame.locals = frame.arguments + count;
    frame.stack = frame.locals + method->local_count;
    frame.capacity = method->info.max_stack;
    if (method->clause_count) {
        frame.transfers = (net_transfer *)(frame.stack + method->info.max_stack);
        frame.transfer_capacity = method->clause_count + 1;
        frame.caught = (uint32_t *)(frame.transfers + frame.transfer_capacity);
        memset(frame.caught, 0, method->clause_count * sizeof(*frame.caught));
    }
    vm->frame_bytes += bytes;
    vm->stack_values += frame.capacity;
    ++vm->depth;
    if (method->signature.has_this) frame.arguments[0] = arguments[0];
    status = XXEMUL_STATUS_OK;
    for (i = 0; i < method->signature.parameter_count; ++i) {
        size_t offset = i + (method->signature.has_this ? 1u : 0u);
        const xxemul_dotnet_type *type = &method->signature.parameters[i];
        xxemul_dotnet_value input = arguments[offset];
        if (input.kind == XXEMUL_DOTNET_VALUE_I4 && type->supported && (type->element_type == 8 || type->element_type == 9)) {
            frame.arguments[offset] = net_value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)input.bits);
        } else {
            uint16_t id = i < sizeof(callee->parameters) / sizeof(*callee->parameters) ? callee->parameters[i] : 0;
            status = net_coerce_type(vm, type, id, input, &frame.arguments[offset]);
        }
        if (status != XXEMUL_STATUS_OK) break;
    }
    if (status == XXEMUL_STATUS_OK)
        for (i = 0; i < method->local_count; ++i) {
            if (!method->locals[i].supported) {
                status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported local type %s", method->locals[i].name);
                break;
            }
            frame.locals[i] = net_value(method->info.init_locals ? net_type_kind(&method->locals[i]) : XXEMUL_DOTNET_VALUE_VOID, 0);
        }
    if (status == XXEMUL_STATUS_OK && !method->signature.has_this && !callee->is_initializer) status = net_initialize(vm, method->owner_token);
    if (status == XXEMUL_STATUS_OK) {
        if (method->local_reference && !method->info.is_defined) {
            status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unresolved local method reference: %s", method->info.selector);
        } else if (!method->info.is_executable || !method->code) {
            if (!vm->config.external_callback)
                status = net_fail(vm, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "external method requires callback: %s", method->info.selector);
            else {
                *result = net_value(XXEMUL_DOTNET_VALUE_VOID, 0);
                status = vm->config.external_callback(vm->config.external_context, vm, &method->info, frame.arguments, count, result);
                if (vm->exception_reference && status == XXEMUL_STATUS_OK) status = XXEMUL_STATUS_ADDRESS_FAULT;
                if (status != XXEMUL_STATUS_OK) status = net_fail(vm, status, "external callback failed: %s", method->info.selector);
                else {
                    xxemul_dotnet_value returned = *result;
                    status = net_coerce(vm, &method->signature.return_type, returned, result);
                }
            }
        } else if ((callee->boundaries && callee->status == XXEMUL_STATUS_OK) || (status = net_prepare_code(vm, index)) == XXEMUL_STATUS_OK) {
            net_cache_small_frame(vm, method, callee, count);
            frame.caller = vm->frame;
            frame.location.method_index = index;
            frame.location.argument_count = count;
            frame.location.local_count = method->local_count;
            vm->frame = &frame;
            status = net_body(vm, index, &frame, result);
            vm->frame = frame.caller;
        }
    }
    --vm->depth;
    vm->frame_bytes -= bytes;
    vm->stack_values -= frame.capacity;
    if (frame.arguments != storage->data) free(frame.arguments);
    return status;
}
static xxemul_status net_initialize_module(xxemul_dotnet_vm *vm)
{
    /* ECMA-335's global module type is TypeDef 1. Some old synthetic test
     * assemblies omit it; do not mistake their ordinary first type for it. */
    if (vm->program->type_def_count && vm->program->types[0].token == UINT32_C(0x02000001) && !strcmp(vm->program->types[0].name, "<Module>"))
        return net_initialize(vm, UINT32_C(0x02000001));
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
    vm->callback_caller = SIZE_MAX;
    vm->result = result;
    if (argument_count != vm->program->methods[method_index].signature.parameter_count + (vm->program->methods[method_index].signature.has_this ? 1u : 0u))
        status = net_execute(vm, method_index, arguments, argument_count, &result->value);
    else {
        status = net_initialize_module(vm);
        if (status == XXEMUL_STATUS_OK && !net_is_module_initializer(vm, method_index)) status = net_execute(vm, method_index, arguments, argument_count, &result->value);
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
    if (value->kind == XXEMUL_DOTNET_VALUE_BYREF) value->bits = 0;
    return 1;
}

xxemul_status xxemul_dotnet_debug_write(xxemul_dotnet_debug *debug, xxemul_dotnet_slot slot, size_t index, xxemul_dotnet_value value)
{
    net_frame *frame = net_debug_frame(debug, 0);
    xxemul_dotnet_value *destination = net_debug_slot(frame, slot, index);
    const xxemul_dotnet_method *method;
    if (!destination || destination->kind != value.kind) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (!net_integer(value) && value.kind != XXEMUL_DOTNET_VALUE_F) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (net_width(debug->vm, value) == 32 && value.bits > UINT32_MAX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    method = &debug->vm->program->methods[frame->location.method_index];
    if (slot == XXEMUL_DOTNET_LOCAL) return net_coerce(debug->vm, &method->locals[index], value, destination);
    if (slot == XXEMUL_DOTNET_ARGUMENT)
        return net_coerce(debug->vm, &method->signature.parameters[index - (size_t)method->signature.has_this], value, destination);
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
