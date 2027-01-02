/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_DOTNET_INTERNAL_H
#define XXEMUL_DOTNET_INTERNAL_H

#include "xxemul/xxemul_dotnet.h"

#include "xxemul/xxemul_dotnet_runtime.h"

/* Validate the whole string before testing indexes, including bytes after the
 * requested range. Surrogate extensions produce the same UTF16 units as
 * supplementary UTF8 characters. */
typedef struct utf16_reader {
    const unsigned char *text;
    size_t at, size;
    uint16_t pending;
} utf16_reader;

static inline int utf16_next(utf16_reader *reader, uint16_t *unit)
{
    unsigned first, need, j;
    uint32_t ch;
    if (reader->pending) {
        *unit = reader->pending;
        reader->pending = 0;
        return 1;
    }
    if (reader->at == reader->size) return 0;
    first = reader->text[reader->at++];
    if (first < 0x80) {
        *unit = (uint16_t)first;
        return 1;
    }
    need = first >= 0xc2 && first <= 0xdf ? 1u : first >= 0xe0 && first <= 0xef ? 2u : first >= 0xf0 && first <= 0xf4 ? 3u : 0u;
    if (!need || need > reader->size - reader->at) return -1;
    ch = first & ((1u << (6 - need)) - 1);
    for (j = 0; j < need; ++j) {
        unsigned b = reader->text[reader->at++];
        if ((b & 0xc0) != 0x80) return -1;
        ch = (ch << 6) | (b & 63);
    }
    if ((need == 1 && ch < 0x80) || (need == 2 && ch < 0x800) || (need == 3 && ch < 0x10000) || ch > 0x10ffff) return -1;
    if (ch >= 0x10000) {
        ch -= 0x10000;
        reader->pending = (uint16_t)(0xdc00 + (ch & 1023));
        ch = 0xd800 + (ch >> 10);
    }
    *unit = (uint16_t)ch;
    return 1;
}

xxemul_status xxemul_dotnet_debug_console_call(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method,
                                               const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result);
typedef int (*xxemul_dotnet_intrinsic_filter)(void *context, const xxemul_dotnet_method_info *method);
void xxemul_dotnet_vm_filter_intrinsics(xxemul_dotnet_vm *vm, xxemul_dotnet_intrinsic_filter filter);
/* Evaluate a CIL binary opcode after any language-specific promotions. */
xxemul_status xxemul_dotnet_vm_binary(xxemul_dotnet_vm *vm, uint32_t opcode, xxemul_dotnet_value a,
                                       xxemul_dotnet_value b, xxemul_dotnet_value *out);
xxemul_status xxemul_dotnet_vm_alloc_string(xxemul_dotnet_vm *vm, size_t bytes, uint32_t *reference, char **text);
void xxemul_dotnet_vm_finish_string(xxemul_dotnet_vm *vm, uint32_t reference);
size_t xxemul_dotnet_vm_string_units(const xxemul_dotnet_vm *vm, uint32_t reference, int *ascii);
enum { XXEMUL_DOTNET_STRING_LENGTH = 1, XXEMUL_DOTNET_STRING_CHAR = 2, XXEMUL_DOTNET_EXCEPTION_MESSAGE_CTOR = 3 };
void xxemul_dotnet_vm_bind_bcl(xxemul_dotnet_vm *vm, uint64_t *calls, const size_t *native_bytes, size_t native_limit);
typedef void (*xxemul_dotnet_heap_roots)(void *context, const xxemul_dotnet_vm *vm,
                                        void (*visit)(void *, uint32_t), void *visitor);
typedef int (*xxemul_dotnet_heap_marked)(void *visitor, uint32_t reference);
/* Called repeatedly while tracing finds new objects, then once with a null
 * visit. It visits what live host records hold. The last call drops the
 * records of unmarked objects, whose handles are about to be reused. */
typedef void (*xxemul_dotnet_heap_records)(void *context, const xxemul_dotnet_vm *vm, xxemul_dotnet_heap_marked marked,
                                          void (*visit)(void *, uint32_t), void *visitor);
void xxemul_dotnet_vm_collect_heap(xxemul_dotnet_vm *vm, xxemul_dotnet_heap_roots roots, xxemul_dotnet_heap_records records);
/* A native service that keeps all its references in roots can let the guest
 * code it calls collect. The setting covers the calls made until it is put
 * back, and guest code starts without it. Returns the previous setting. */
unsigned xxemul_dotnet_vm_collect_callbacks(xxemul_dotnet_vm *vm, unsigned safe);
/* Test facility: collect after every allocation and never reuse a handle. */
void xxemul_dotnet_vm_collect_stress(xxemul_dotnet_vm *vm, unsigned enabled);
typedef struct xxemul_dotnet_root {
    struct xxemul_dotnet_root *previous;
    xxemul_dotnet_value value;
} xxemul_dotnet_root;
void xxemul_dotnet_vm_push_root(xxemul_dotnet_vm *vm, xxemul_dotnet_root *root, xxemul_dotnet_value value);
void xxemul_dotnet_vm_pop_root(xxemul_dotnet_vm *vm, const xxemul_dotnet_root *root);
int xxemul_dotnet_vm_object_is(xxemul_dotnet_vm *vm, uint32_t reference, const char *type);
int xxemul_dotnet_vm_type_is(xxemul_dotnet_vm *vm, const char *source, const char *destination);
uint32_t *xxemul_dotnet_vm_bcl_binding(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method);
uint32_t xxemul_dotnet_vm_exception_inner(const xxemul_dotnet_vm *vm, uint32_t reference);
uint32_t xxemul_dotnet_vm_exception_message(const xxemul_dotnet_vm *vm, uint32_t reference);
void xxemul_dotnet_vm_set_exception(xxemul_dotnet_vm *vm, uint32_t reference, uint32_t message, uint32_t inner);
xxemul_status xxemul_dotnet_vm_raise_detail(xxemul_dotnet_vm *vm, const char *type_name, const char *message, const char *parameter);
uint32_t xxemul_dotnet_vm_exception_parameter(const xxemul_dotnet_vm *vm, uint32_t reference);
const struct xxemul_dotnet_class *xxemul_dotnet_vm_class_named(const xxemul_dotnet_vm *vm, const char *name);
const struct xxemul_dotnet_method *xxemul_dotnet_vm_exception_frame(const xxemul_dotnet_vm *vm, uint32_t reference, size_t position, uint32_t *library);
xxemul_status xxemul_dotnet_vm_describe_exception(xxemul_dotnet_vm *vm, uint32_t reference, const char *message, const char *parameter);
/* The failures of a library method that were recorded on the .NET Framework: its first row plus 1, or UINT32_MAX. */
uint32_t xxemul_dotnet_library_failures(const xxemul_dotnet_method_info *method);
/* Raise the exception if an argument is not valid. library receives the row plus 1. */
xxemul_status xxemul_dotnet_library_check(void *host, xxemul_dotnet_vm *vm, uint32_t first, const xxemul_dotnet_value *arguments, size_t count,
                                          uint32_t *library);
/* Complete the exception that the service raised. */
uint32_t xxemul_dotnet_library_failed(void *host, xxemul_dotnet_vm *vm, uint32_t first, uint32_t reference,
                                      const xxemul_dotnet_value *arguments, size_t count);
int xxemul_dotnet_vm_exception_thrown(const xxemul_dotnet_vm *vm, uint32_t reference);
void xxemul_dotnet_vm_clear_exception(xxemul_dotnet_vm *vm);
const char *xxemul_dotnet_vm_exception_initializer(const xxemul_dotnet_vm *vm, uint32_t reference);
uint32_t xxemul_dotnet_vm_limit_exit_code(const xxemul_dotnet_vm *vm);
uint32_t xxemul_dotnet_vm_exception_exit_code(const xxemul_dotnet_vm *vm, uint32_t reference);
xxemul_status xxemul_dotnet_vm_initialize_array(xxemul_dotnet_vm *vm, uint32_t reference, uint32_t token);
/* A shallow copy of an object of the program, for Object.MemberwiseClone. */
xxemul_status xxemul_dotnet_vm_clone(xxemul_dotnet_vm *vm, uint32_t source, uint32_t *copy);
/* The bytes of an array, a reference or a pointer. Without bytes, *size becomes the number of them. */
xxemul_status xxemul_dotnet_vm_native_bytes(xxemul_dotnet_vm *vm, xxemul_dotnet_value argument, uint8_t *bytes, size_t *size, int write);
/* Where HResult ('R'), HelpLink ('L') or Source ('S') of an exception is kept; 0: not set. */
uint32_t *xxemul_dotnet_vm_exception_value(xxemul_dotnet_vm *vm, uint32_t reference, char which);
unsigned xxemul_dotnet_vm_pointer_size(const xxemul_dotnet_vm *vm);
xxemul_status xxemul_dotnet_vm_create_array(xxemul_dotnet_vm *vm, const char *element, unsigned rank, const int32_t *lengths, const int32_t *lowers,
                                            uint32_t *reference);
unsigned xxemul_dotnet_vm_array_item_size(const xxemul_dotnet_vm *vm, uint32_t reference);
xxemul_status xxemul_dotnet_vm_copy_bytes(xxemul_dotnet_vm *vm, uint32_t source, size_t from, uint32_t target, size_t to, size_t count);
xxemul_status xxemul_dotnet_vm_boxed_array_item(xxemul_dotnet_vm *vm, uint32_t reference, size_t index, uint32_t *item);
xxemul_status xxemul_dotnet_vm_compare_boxed(xxemul_dotnet_vm *vm, uint32_t left, uint32_t right, int32_t *order);
uint8_t xxemul_dotnet_primitive_type(const char *name);
xxemul_status xxemul_dotnet_vm_convert_integer(xxemul_dotnet_vm *vm, xxemul_dotnet_value input, uint8_t target,
                                                int source_unsigned, int checked, xxemul_dotnet_value *out);
int xxemul_dotnet_framework_struct(const char *name);
int xxemul_dotnet_framework_generic_struct(const char *name);

enum { XXEMUL_DOTNET_OBJECT_TOSTRING = 1, XXEMUL_DOTNET_OBJECT_EQUALS, XXEMUL_DOTNET_OBJECT_HASHCODE,
       XXEMUL_DOTNET_OBJECT_MESSAGE /* Exception.Message */ };
xxemul_status xxemul_dotnet_vm_object_override(xxemul_dotnet_vm *vm, unsigned slot, const xxemul_dotnet_value *arguments,
                                               size_t count, xxemul_dotnet_value *result, int *handled);
/* Calls a static method of the managed library. */
xxemul_status xxemul_dotnet_vm_library_call(xxemul_dotnet_vm *vm, const char *selector, const xxemul_dotnet_value *arguments, size_t count,
                                            xxemul_dotnet_value *result, int *handled);
xxemul_status xxemul_dotnet_vm_interface_guest(xxemul_dotnet_vm *vm, const char *interface, const char *name, const char *signature,
    const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result, int *handled);
xxemul_status xxemul_dotnet_vm_format_guest(xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver,
    const char *format, size_t length, xxemul_dotnet_value provider, xxemul_dotnet_value *result, int *handled);
int xxemul_dotnet_is_core_assembly(const char *name);
struct xxemul_dotnet_bcl_host;
/* A reader can return UTF-16 units, -1 for EOF, -2 for an I/O error, or
 * tagged UTF-8 bytes that may continue from the host input stream. */
enum { XXEMUL_DOTNET_BCL_INPUT_STDIN = -3, XXEMUL_DOTNET_BCL_INPUT_UTF8 = 0x10000 };
void xxemul_dotnet_bcl_process_id(struct xxemul_dotnet_bcl_host *host, uint32_t process_id);
xxemul_status xxemul_dotnet_vm_gc(xxemul_dotnet_vm *vm, const char *name, uint32_t reference);
xxemul_status xxemul_dotnet_vm_exit_event(xxemul_dotnet_vm *vm, const xxemul_dotnet_value *arguments, int remove);
void xxemul_dotnet_bcl_enable_windows_marshalling(struct xxemul_dotnet_bcl_host *host);
int xxemul_dotnet_bcl_builder_buffer(xxemul_dotnet_vm *vm, uint32_t reference, uint16_t **units,
                                     size_t **length, size_t *capacity);
void xxemul_dotnet_bcl_input(struct xxemul_dotnet_bcl_host *host, int (*read_unit)(void *), void *context);
const char *xxemul_dotnet_vm_type_name(const xxemul_dotnet_vm *vm, uint32_t token);


/* element_type uses the ECMA-335 ELEMENT_TYPE_* byte values. */
typedef struct xxemul_dotnet_type {
    uint8_t element_type, array_element_type;
    uint32_t token;
    char *name;
    int supported;
    struct xxemul_dotnet_type *arguments;
    uint16_t argument_count;
    uint8_t open, depth;
} xxemul_dotnet_type;

xxemul_status xxemul_dotnet_vm_async_resume(xxemul_dotnet_vm *vm, uint32_t reference);
xxemul_status xxemul_dotnet_vm_async_start(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *state_type, xxemul_dotnet_value address);
const xxemul_dotnet_type *xxemul_dotnet_vm_closed_type(const xxemul_dotnet_vm *vm, const char *name);
xxemul_status xxemul_dotnet_vm_compare_guest(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
    xxemul_dotnet_value left, xxemul_dotnet_value right, int compare, xxemul_dotnet_value *result, int *handled);
xxemul_status xxemul_dotnet_vm_comparer_guest(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *element,
    uint32_t comparer, const char *method, const xxemul_dotnet_value *arguments, size_t count,
    xxemul_dotnet_value *result, int *handled);
enum { XXEMUL_DOTNET_ENUM_GET, XXEMUL_DOTNET_ENUM_MOVE, XXEMUL_DOTNET_ENUM_CURRENT, XXEMUL_DOTNET_ENUM_DISPOSE };
/* Calls native code that may nest deeply, on the stack of a new thread when this one has little room left. */
xxemul_status xxemul_dotnet_vm_with_stack(xxemul_dotnet_vm *vm, xxemul_status (*call)(void *), void *context);
xxemul_status xxemul_dotnet_vm_enumeration_guest(xxemul_dotnet_vm *vm, uint32_t reference,
    const xxemul_dotnet_type *element, unsigned operation, xxemul_dotnet_value *result);
void *xxemul_dotnet_vm_bcl_context(const xxemul_dotnet_vm *vm);
int xxemul_dotnet_vm_has_diagnostic(const xxemul_dotnet_vm *vm);
const xxemul_dotnet_type *xxemul_dotnet_vm_array_shape(const xxemul_dotnet_vm *vm, uint32_t reference,
                                                       unsigned *rank, int32_t *lower_bound);
xxemul_status xxemul_dotnet_vm_clone_array(xxemul_dotnet_vm *vm, uint32_t reference, uint32_t *clone);
xxemul_status xxemul_dotnet_vm_array_index(xxemul_dotnet_vm *vm, uint32_t reference,
    const int32_t *indices, size_t count, size_t *index);
xxemul_status xxemul_dotnet_vm_construct_type(xxemul_dotnet_vm *vm, const char *name, uint8_t kind,
                                             const xxemul_dotnet_type *arguments, uint16_t count, const xxemul_dotnet_type **result);
xxemul_dotnet_value xxemul_dotnet_vm_default_value(const xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type);
uint32_t xxemul_dotnet_vm_value_reference(xxemul_dotnet_value value);
xxemul_status xxemul_dotnet_vm_write_reference(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, xxemul_dotnet_value value);
xxemul_status xxemul_dotnet_vm_read_reference(xxemul_dotnet_vm *vm, xxemul_dotnet_value address, const char *type_name,
                                              xxemul_dotnet_value *value);
xxemul_status xxemul_dotnet_vm_set_call_site_target(xxemul_dotnet_vm *vm, uint32_t site, const xxemul_dotnet_type *type, uint32_t target);
xxemul_status xxemul_dotnet_vm_struct_field(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *owner, xxemul_dotnet_value *receiver,
                                          const xxemul_dotnet_type *type, size_t index, int store, xxemul_dotnet_value *value);
xxemul_status xxemul_dotnet_vm_invoke_delegate(xxemul_dotnet_vm *vm, uint32_t reference, const xxemul_dotnet_value *arguments,
                                              size_t count, xxemul_dotnet_value *result);
xxemul_status xxemul_dotnet_vm_delegate_combine(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, xxemul_dotnet_value right,
                                               int remove, xxemul_dotnet_value *result);
int xxemul_dotnet_vm_delegates_equal(xxemul_dotnet_vm *vm, uint32_t left, uint32_t right);
struct xxemul_dotnet_method;
/* The base type of a type of the program. A closed generic type passes its
 * arguments on. *base is NULL without a base. */
/* The address of an element of a one-dimensional array. */
xxemul_status xxemul_dotnet_vm_element_address(xxemul_dotnet_vm *vm, uint32_t array, size_t index, xxemul_dotnet_value *address);
/* One entry of an invocation list. Returns 0 if the object is not a delegate or has no such entry. */
int xxemul_dotnet_vm_delegate_item(xxemul_dotnet_vm *vm, uint32_t reference, size_t number, size_t *length, xxemul_dotnet_value *item,
                                   xxemul_dotnet_value *target, size_t *index, const struct xxemul_dotnet_method **method);
/* closed is a method from xxemul_dotnet_vm_generic_method or xxemul_dotnet_vm_member_method, or NULL. */
xxemul_status xxemul_dotnet_vm_create_delegate(xxemul_dotnet_vm *vm, const char *type, xxemul_dotnet_value target, size_t index,
                                               const struct xxemul_dotnet_method *closed, xxemul_dotnet_value *out);
xxemul_status xxemul_dotnet_vm_base_type(xxemul_dotnet_vm *vm, const char *name, const char **base);
xxemul_status xxemul_dotnet_vm_member_method(xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                             const struct xxemul_dotnet_method **method);
xxemul_status xxemul_dotnet_vm_member_type(xxemul_dotnet_vm *vm, const char *owner, const xxemul_dotnet_type *type,
                                           xxemul_dotnet_type *result);
xxemul_status xxemul_dotnet_vm_invoke_member_of(xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                                const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result);
xxemul_status xxemul_dotnet_vm_read_field_of(xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                             xxemul_dotnet_value receiver, xxemul_dotnet_value *result);
/* 1 yes, 0 no, -1 unknown. With is_base the source is a base class of the
 * object. Otherwise an object of an abstract class has an unknown type. */
int xxemul_dotnet_library_is(const char *source, const char *destination, int is_base);
/* A public generic type of .NET Framework. The names have !0, !1, ... for its arguments. */
typedef struct xxemul_dotnet_library_generic {
    const char *name, *variance; /* One character of "+-=" per argument: out, in, none. */
    const char *parent;          /* NULL for an interface. */
    const char *const *interfaces;
    uint16_t interface_count;
    uint32_t flags; /* TypeAttributes, but 2: members listed. */
    uint16_t member_begin, member_count;
    const char *parameters;      /* "TKey,TValue" */
} xxemul_dotnet_library_generic;
/* Put the arguments of a closed type into a pattern such as "System.Lazy`1<!0>". The caller frees the text. */
char *xxemul_dotnet_library_close(const char *pattern, const char *closed);
/* The definition of a closed type such as "System.Lazy`1<System.String>". */
const xxemul_dotnet_library_generic *xxemul_dotnet_library_find_generic(const char *name);
/* A type that is not generic or that is already constructed. The name has to outlive the result. */
const char *xxemul_dotnet_vm_keep_name(xxemul_dotnet_vm *vm, const char *name);
xxemul_dotnet_type xxemul_dotnet_vm_named_type(const xxemul_dotnet_vm *vm, const char *name);
/* The address of the value in a box. */
xxemul_status xxemul_dotnet_vm_box_address(xxemul_dotnet_vm *vm, uint32_t reference, xxemul_dotnet_value *address);
/* A new object without a constructor call, a zero value in a box for a structure. */
xxemul_status xxemul_dotnet_vm_allocate(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint32_t *reference);
/* The length and the lower bound of a dimension. Returns 0 for a dimension that does not exist. */
int xxemul_dotnet_vm_array_bounds(const xxemul_dotnet_vm *vm, uint32_t reference, size_t dimension, uint32_t *length, int32_t *lower);
/* The interface with this number that a class of the program declares itself, NULL after the last one. */
xxemul_status xxemul_dotnet_vm_interface(xxemul_dotnet_vm *vm, const char *owner, size_t number, const char **name);
/* A generic method with its type arguments. *method is NULL if they break a constraint. */
/* Raise InvalidCastException with the names of both types. */
xxemul_status xxemul_dotnet_vm_invalid_cast(xxemul_dotnet_vm *vm, const char *source, const char *destination);
/* The first constraint of a generic method that the type arguments break: c class, s structure, n constructor,
 * r reference or b boxing conversion to bound, 0 none. number is the position of the type parameter. */
int xxemul_dotnet_vm_broken_constraint(xxemul_dotnet_vm *vm, const char *owner, size_t index, const xxemul_dotnet_type *types, size_t count,
                                       size_t *number, const char **bound);
xxemul_status xxemul_dotnet_vm_generic_method(xxemul_dotnet_vm *vm, const char *owner, size_t index, const xxemul_dotnet_type *types,
                                              size_t type_count, const struct xxemul_dotnet_method **method);
xxemul_status xxemul_dotnet_vm_invoke_generic(xxemul_dotnet_vm *vm, const struct xxemul_dotnet_method *method,
                                             const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result);
struct xxemul_dotnet_parameter;
/* The default value of an optional parameter. */
xxemul_status xxemul_dotnet_vm_default_argument(xxemul_dotnet_vm *vm, const struct xxemul_dotnet_parameter *parameter,
                                               const xxemul_dotnet_type *type, xxemul_dotnet_value *result);
xxemul_status xxemul_dotnet_vm_write_field(xxemul_dotnet_vm *vm, const char *owner, size_t index, xxemul_dotnet_value receiver,
                                          xxemul_dotnet_value value);
xxemul_status xxemul_dotnet_vm_read_field(xxemul_dotnet_vm *vm, size_t index, xxemul_dotnet_value receiver,
                                         xxemul_dotnet_value *result);
xxemul_status xxemul_dotnet_vm_invoke_member(xxemul_dotnet_vm *vm, size_t index, const xxemul_dotnet_value *arguments,
                                            size_t count, xxemul_dotnet_value *result);

typedef struct xxemul_dotnet_signature {
    xxemul_dotnet_type return_type;
    xxemul_dotnet_type *parameters;
    size_t parameter_count;
    int has_this, explicit_this, generic, vararg, supported;
} xxemul_dotnet_signature;

typedef struct xxemul_dotnet_method_spec {
    xxemul_dotnet_type *arguments;
    size_t argument_count;
} xxemul_dotnet_method_spec;
typedef struct xxemul_dotnet_generic_param {
    uint32_t next, first_constraint;
    uint16_t number, flags;
    char *name;
} xxemul_dotnet_generic_param;
typedef struct xxemul_dotnet_generic_constraint {
    uint32_t next, type_token;
} xxemul_dotnet_generic_constraint;

typedef struct xxemul_dotnet_method {
    xxemul_dotnet_method_info info;
    const uint8_t *code;
    xxemul_dotnet_signature signature;
    xxemul_dotnet_type *locals;
    size_t local_count;
    uint32_t owner_token, property_token;
    uint32_t first_generic_param;
    uint32_t first_param; /* The row of the first parameter. */
    uint8_t params_array, optional;
    int local_reference;
    xxemul_dotnet_exception_clause *clauses;
    size_t clause_count;
    xxemul_dotnet_pinvoke_info pinvoke;
    int windows_marshalling;
} xxemul_dotnet_method;

typedef struct xxemul_dotnet_enum_member {
    uint64_t bits;
    uint32_t field_rid; /* The position for an enumeration of the library. */
    const char *name;
} xxemul_dotnet_enum_member;

enum {
    XXEMUL_DOTNET_ATTRIBUTE_NO_INHERIT = 1,
    XXEMUL_DOTNET_ATTRIBUTE_MULTIPLE = 2
};

typedef struct xxemul_dotnet_class {
    uint32_t token, flags, extends_token;
    uint32_t resolution_scope;
    unsigned is_generic; /* Number of generic parameters on the definition. */
    uint8_t enum_kind, enum_flags, is_value_type, attribute_usage;
    char *name;
    uint32_t first_interface, first_method_impl;
    uint32_t first_generic_param;
    uint32_t field_begin, field_end, method_begin, method_end; /* 1-based list slots (Ptr rows when present). */
    uint32_t initializer_rid, finalizer_rid, layout_size;
    uint16_t layout_pack;
    uint32_t enum_member_count;
    xxemul_dotnet_enum_member *enum_members;
} xxemul_dotnet_class;

const xxemul_dotnet_class *xxemul_dotnet_vm_enum_type(const xxemul_dotnet_vm *vm, uint32_t reference);
/* The element type of the numbers under an enum of the program, 0 for another type. */
/* A public enumeration of .NET Framework 4.8, or NULL. */
const struct xxemul_dotnet_class *xxemul_dotnet_library_enum(const char *name);
uint8_t xxemul_dotnet_vm_enum_kind(const xxemul_dotnet_vm *vm, const char *type_name);

typedef struct xxemul_dotnet_interface_impl {
    uint32_t next, interface_token;
} xxemul_dotnet_interface_impl;

typedef struct xxemul_dotnet_method_impl {
    uint32_t next, body_token, declaration_token;
} xxemul_dotnet_method_impl;

typedef struct xxemul_dotnet_local_attribute {
    uint32_t owner, constructor;
    const uint8_t *data;
    size_t size;
} xxemul_dotnet_local_attribute;

typedef struct xxemul_dotnet_field {
    xxemul_dotnet_field_info info;
    uint32_t token, owner_token, flags;
    char *name;
    xxemul_dotnet_type type;
    uint32_t initial_data_rva;
    uint32_t layout_offset; /* in a type with an explicit layout */
    const uint8_t *initial_data;
    size_t initial_data_size;
    uint8_t constant; /* The element type of the value of a literal, or 0. */
    const uint8_t *constant_data;
    size_t constant_size;
} xxemul_dotnet_field;

/* A row of the Param table. */
typedef struct xxemul_dotnet_parameter {
    char *name;
    uint16_t flags; /* 0x10 optional. */
    uint16_t sequence; /* 0 for the result. */
    uint8_t constant;
    const uint8_t *constant_data;
    size_t constant_size;
} xxemul_dotnet_parameter;

typedef struct xxemul_dotnet_string {
    uint32_t offset;
    char *text;
    size_t size;
} xxemul_dotnet_string;

struct xxemul_dotnet_program {
    uint8_t *data;
    size_t size;
    unsigned pointer_size, managed_pointer_size;
    char *assembly_name;
    char *module_name;
    xxemul_dotnet_assembly_info assembly_identity;
    xxemul_dotnet_assembly_info *assembly_refs;
    size_t assembly_ref_count;
    xxemul_dotnet_resource_info *resources;
    size_t resource_count;
    uint32_t entry_point_token;
    xxemul_dotnet_method *methods;
    size_t method_count, method_def_count;
    xxemul_dotnet_local_attribute *local_attributes;
    size_t local_attribute_count;
    int initializers_indexed, indirect_member_lists;
    size_t *memberref_map;
    size_t memberref_count;
    size_t *methodspec_map;      /* MethodSpec rid-1 -> underlying method index (SIZE_MAX if none) */
    xxemul_dotnet_method_spec *method_specs;
    size_t methodspec_count;
    xxemul_dotnet_generic_param *generic_params;
    size_t generic_param_count;
    xxemul_dotnet_generic_constraint *generic_constraints;
    xxemul_dotnet_class *types; /* TypeDef rows, followed by TypeRef rows. */
    const xxemul_dotnet_class **types_by_name;
    size_t type_count, type_def_count;
    size_t type_ref_count, type_spec_count;
    xxemul_dotnet_type *type_specs;
    xxemul_dotnet_interface_impl *interfaces;
    xxemul_dotnet_method_impl *method_impls;
    xxemul_dotnet_field *fields;
    size_t field_count;
    xxemul_dotnet_parameter *parameters; /* None with ParamPtr indirection. */
    size_t parameter_count;
    xxemul_dotnet_field *field_refs;
    size_t field_ref_count;
    size_t *fieldref_map;
    xxemul_dotnet_string *user_strings;
    size_t user_string_count;
    /* [assembly: TargetFramework(".NETFramework,Version=v4.5")] gives 405;
     * 0 without the attribute, UINT16_MAX for another framework. */
    uint16_t target_framework;
    /* The rows from here are of the library of the emulator; 0 without one. */
    size_t library_type_begin, library_method_begin;
};
/* The program with the library types and methods that the host lacks; NULL with XXEMUL_STATUS_OK if it needs none. */
xxemul_dotnet_program *xxemul_dotnet_with_library(const xxemul_dotnet_program *program, int files, xxemul_status *status);

static inline uint16_t xxemul_dotnet_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t xxemul_dotnet_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
#endif
