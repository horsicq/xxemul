/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_DOTNET_INTERNAL_H
#define XXEMUL_DOTNET_INTERNAL_H

#include "xxemul/xxemul_dotnet.h"

#include "xxemul/xxemul_dotnet_runtime.h"
xxemul_status xxemul_dotnet_debug_console_call(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method,
                                               const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result);
typedef int (*xxemul_dotnet_intrinsic_filter)(void *context, const xxemul_dotnet_method_info *method);
void xxemul_dotnet_vm_filter_intrinsics(xxemul_dotnet_vm *vm, xxemul_dotnet_intrinsic_filter filter);
xxemul_status xxemul_dotnet_vm_alloc_string(xxemul_dotnet_vm *vm, size_t bytes, uint32_t *reference, char **text);
void xxemul_dotnet_vm_finish_string(xxemul_dotnet_vm *vm, uint32_t reference);
size_t xxemul_dotnet_vm_string_units(const xxemul_dotnet_vm *vm, uint32_t reference, int *ascii);
enum { XXEMUL_DOTNET_STRING_LENGTH = 1, XXEMUL_DOTNET_STRING_CHAR = 2 };
void xxemul_dotnet_vm_bind_bcl(xxemul_dotnet_vm *vm, uint64_t *calls, const size_t *native_bytes, size_t native_limit);
uint32_t *xxemul_dotnet_vm_bcl_binding(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method);


/* element_type uses the ECMA-335 ELEMENT_TYPE_* byte values. */
typedef struct xxemul_dotnet_type {
    uint8_t element_type, array_element_type;
    uint32_t token;
    char *name;
    int supported;
} xxemul_dotnet_type;

typedef struct xxemul_dotnet_signature {
    xxemul_dotnet_type return_type;
    xxemul_dotnet_type *parameters;
    size_t parameter_count;
    int has_this, explicit_this, generic, vararg, supported;
} xxemul_dotnet_signature;

typedef struct xxemul_dotnet_method {
    xxemul_dotnet_method_info info;
    const uint8_t *code;
    xxemul_dotnet_signature signature;
    xxemul_dotnet_type *locals;
    size_t local_count;
    uint32_t owner_token;
    int local_reference;
    xxemul_dotnet_exception_clause *clauses;
    size_t clause_count;
    xxemul_dotnet_pinvoke_info pinvoke;
} xxemul_dotnet_method;

typedef struct xxemul_dotnet_class {
    uint32_t token, flags, extends_token;
    uint32_t resolution_scope;
    int is_generic, has_method_impl;
    char *name;
    uint32_t field_begin, field_end, method_begin, method_end; /* 1-based list slots (Ptr rows when present). */
    uint32_t initializer_rid;
} xxemul_dotnet_class;

typedef struct xxemul_dotnet_field {
    xxemul_dotnet_field_info info;
    uint32_t token, owner_token, flags;
    char *name;
    xxemul_dotnet_type type;
    uint32_t initial_data_rva;
    const uint8_t *initial_data;
    size_t initial_data_size;
} xxemul_dotnet_field;

typedef struct xxemul_dotnet_string {
    uint32_t offset;
    char *text;
    size_t size;
} xxemul_dotnet_string;

struct xxemul_dotnet_program {
    uint8_t *data;
    size_t size;
    unsigned pointer_size;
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
    int initializers_indexed;
    size_t *memberref_map;
    size_t memberref_count;
    size_t *methodspec_map;      /* MethodSpec rid-1 -> underlying method index (SIZE_MAX if none) */
    uint8_t *methodspec_element; /* MethodSpec rid-1 -> first generic-arg ELEMENT_TYPE byte (0 if none) */
    size_t methodspec_count;
    xxemul_dotnet_class *types; /* TypeDef rows, followed by TypeRef rows. */
    const xxemul_dotnet_class **types_by_name;
    size_t type_count, type_def_count;
    size_t type_ref_count, type_spec_count;
    xxemul_dotnet_field *fields;
    size_t field_count;
    xxemul_dotnet_field *field_refs;
    size_t field_ref_count;
    size_t *fieldref_map;
    xxemul_dotnet_string *user_strings;
    size_t user_string_count;
};

static inline uint16_t xxemul_dotnet_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t xxemul_dotnet_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
#endif
