/* SPDX-License-Identifier: MIT */

#include <xxfclib/strings/xx_string_casefold.h>
#include <xxfclib/strings/xx_string_uppercase.h>

static const xxemul_dotnet_class *reflection_local_type(const xxemul_dotnet_program *program, const char *name)
{
    size_t i;
    for (i = 0; i < program->type_def_count; ++i)
        if (!strcmp(program->types[i].name, name)) return program->types + i;
    return NULL;
}

static xxemul_status reflection_construct(xxemul_dotnet_vm *vm, const char *type, size_t constructor,
                                          xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *out)
{
    xxemul_dotnet_root root;
    xxemul_dotnet_value ignored;
    uint32_t reference;
    xxemul_status status = xxemul_dotnet_vm_new_object(vm, type, &reference);
    if (status != XXEMUL_STATUS_OK) return status;
    arguments[0] = object_value(reference);
    xxemul_dotnet_vm_push_root(vm, &root, arguments[0]);
    status = xxemul_dotnet_vm_invoke_member(vm, constructor, arguments, count, &ignored);
    if (status == XXEMUL_STATUS_OK) *out = arguments[0];
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status reflection_activate(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value handle,
                                         xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const bcl_object *type = lookup(h, vm, (uint32_t)handle.bits);
    const xxemul_dotnet_class *definition;
    size_t i;
    if (!handle.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "type");
    if (!type || type->kind != BCL_TYPE || !type->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    definition = reflection_local_type(program, type->name);
    if (!definition || definition->is_generic || (definition->flags & 0x80)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < program->method_def_count; ++i) {
        const xxemul_dotnet_method *method = program->methods + i;
        if (method->owner_token == definition->token && (method->info.flags & 7) == 6 &&
            method->signature.has_this && !strcmp(method->info.name, ".ctor") &&
            !strcmp(method->info.signature, "()System.Void")) {
            xxemul_dotnet_value receiver;
            return reflection_construct(vm, definition->name, i, &receiver, 1, out);
        }
    }
    if (definition->is_value_type) {
        xxemul_dotnet_type value_type = {.element_type = definition->enum_kind ? definition->enum_kind : 17,
                                        .name = definition->name, .supported = 1};
        uint32_t reference;
        xxemul_status status = xxemul_dotnet_vm_box(vm, definition->name, xxemul_dotnet_vm_default_value(vm, &value_type), &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }
    return xxemul_dotnet_vm_raise_detail(vm, "System.MissingMethodException", "No parameterless constructor defined for this object.", NULL);
}

enum {
    REF_IGNORE_CASE = 1, REF_DECLARED_ONLY = 2, REF_INSTANCE = 4, REF_STATIC = 8,
    REF_PUBLIC = 16, REF_NONPUBLIC = 32, REF_FLATTEN_HIERARCHY = 64
};

static const xxemul_dotnet_class *reflection_type_def(const xxemul_dotnet_program *program, uint32_t token)
{
    size_t index = (token & 0xffffffu) - 1u;
    return (token >> 24) == 2 && index < program->type_def_count ? program->types + index : NULL;
}

static int reflection_visible(unsigned flags, unsigned modifiers)
{
    return (flags & ((modifiers & 0x10) ? REF_STATIC : REF_INSTANCE)) &&
           (flags & ((modifiers & 7) == 6 ? REF_PUBLIC : REF_NONPUBLIC));
}

/* Framework reflection requires matching lowercase keys as well as an
 * ordinal match. Uppercase alone conflates final sigma with sigma and
 * the micro sign with Greek mu. Keep the original scalars for both tests. */
static int reflection_scalar_matches(uint32_t declared, uint32_t requested)
{
    uint32_t a, b;
    if (declared == requested) return 1;
    if ((declared | requested) < 128) return everyday_upper((uint16_t)declared) == everyday_upper((uint16_t)requested);
    if ((declared < 128) != (requested < 128)) return 0;
    if (xx_string_scalar_to_lower(declared) != xx_string_scalar_to_lower(requested)) return 0;
    if (xx_string_scalar_upper_single(declared, &a)) return xx_string_scalar_upper_single(requested, &b) && a == b;
    /* Never expand a character into a sequence. Greek letters with iota
     * subscript and their titlecase forms expand but share a lowercase. */
    return !xx_string_scalar_upper_single(requested, &b);
}

static int reflection_matches(unsigned flags, const char *name, const char *requested)
{
    size_t i = 0, j = 0, n, m;
    if (!requested) return 1;
    if (!(flags & REF_IGNORE_CASE)) return !strcmp(name, requested);
    n = strlen(name);
    m = strlen(requested);
    while (i < n && j < m) {
        uint32_t a = encoding_utf8_unit((const uint8_t *)name, n, &i);
        uint32_t b = encoding_utf8_unit((const uint8_t *)requested, m, &j);
        if (!reflection_scalar_matches(a, b)) return 0;
    }
    return i == n && j == m;
}

static xxemul_status reflection_box(xxemul_dotnet_vm *vm, const char *type, xxemul_dotnet_value result, xxemul_dotnet_value *out)
{
    xxemul_dotnet_root root;
    uint32_t boxed;
    xxemul_status status;
    if (result.kind == XXEMUL_DOTNET_VALUE_VOID || result.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        *out = result.kind == XXEMUL_DOTNET_VALUE_VOID ? object_value(0) : result;
        return XXEMUL_STATUS_OK;
    }
    xxemul_dotnet_vm_push_root(vm, &root, result);
    status = xxemul_dotnet_vm_box(vm, type, result, &boxed);
    xxemul_dotnet_vm_pop_root(vm, &root);
    if (status == XXEMUL_STATUS_OK) *out = object_value(boxed);
    return status;
}

static int reflection_target(xxemul_dotnet_vm *vm, xxemul_dotnet_value target, const char *owner)
{
    const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)target.bits);
    return type && xxemul_dotnet_vm_type_is(vm, type, owner) == 1;
}

/* Invoke methods declared in this assembly in the current VM. The caller
 * keeps the receiver and parameter array alive through the managed call. */
static xxemul_status reflection_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, size_t index,
                                      xxemul_dotnet_value receiver, xxemul_dotnet_value parameters, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_method *method = xxemul_dotnet_vm_get_program(vm)->methods + index;
    const xxemul_dotnet_signature *sig = &method->signature;
    size_t i, n = 0, offset = sig->has_this ? 1 : 0;
    xxemul_dotnet_value *arguments = NULL, result = {0};
    xxemul_dotnet_root *roots = NULL;
    size_t rooted = 0;
    xxemul_status status;
    if (!sig->supported || sig->generic) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (offset && !reflection_target(vm, receiver, method->info.type_name))
        return xxemul_dotnet_vm_raise_type(vm, "System.Reflection.TargetException");
    if (parameters.bits && xxemul_dotnet_vm_array_length(vm, (uint32_t)parameters.bits, &n) != XXEMUL_STATUS_OK)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    if (n != sig->parameter_count) return xxemul_dotnet_vm_raise_type(vm, "System.Reflection.TargetParameterCountException");
    if (n + offset) {
        arguments = host_alloc(h, (n + offset) * sizeof(*arguments));
        if (!arguments) return XXEMUL_STATUS_LIMIT_REACHED;
        if (offset) arguments[0] = receiver;
    }
    for (i = 0; i < n; ++i) {
        const xxemul_dotnet_type *type = sig->parameters + i;
        xxemul_dotnet_value item, *arg = arguments + offset + i;
        uint8_t from = 0, to = 0;
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)parameters.bits, i, &item);
        if (status != XXEMUL_STATUS_OK) goto done;
        if (type->element_type == 16) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            goto done;
        }
        *arg = xxemul_dotnet_vm_default_value(vm, type);
        if (!item.bits) continue;
        if (collection_nullable(type)) {
            /* A nonempty Nullable<T> boxes as T. Invoke accepts that
             * exact box, without the widening used for ordinary T. */
            const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits);
            xxemul_dotnet_value unboxed, present = value(XXEMUL_DOTNET_VALUE_I4, 1);
            if (!name || strcmp(name, type->arguments->name)) {
                status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
                goto done;
            }
            if (!roots) {
                roots = host_alloc(h, n * sizeof(*roots));
                if (!roots) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
            }
            status = xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, &unboxed);
            if (status == XXEMUL_STATUS_OK)
                status = xxemul_dotnet_vm_struct_field(vm, type, arg, type->arguments, 1, 1, &unboxed);
            if (status != XXEMUL_STATUS_OK) goto done;
            /* Later conversions may allocate before the call frame exists. */
            xxemul_dotnet_vm_push_root(vm, roots + rooted++, *arg);
            status = xxemul_dotnet_vm_struct_field(vm, type, arg, &collection_bool, 0, 1, &present);
            if (status != XXEMUL_STATUS_OK) goto done;
            continue;
        }
        if (!reflection_target(vm, item, type->name)) {
            const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits);
            from = name ? everyday_number_kind(vm, name) : 0;
            to = everyday_number_kind(vm, type->name);
            if (!from || (from != to && !everyday_can_widen(from, to))) {
                status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
                goto done;
            }
        }
        if (arg->kind == XXEMUL_DOTNET_VALUE_OBJECT) *arg = item;
        else {
            status = xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, arg);
            if (status != XXEMUL_STATUS_OK) goto done;
            if (from != to) *arg = everyday_widen(vm, from, to, *arg);
        }
    }
    ++h->statistics.reflected_invocations;
    status = xxemul_dotnet_vm_invoke_member(vm, index, arguments, n + offset, &result);
    if (status == XXEMUL_STATUS_OK) status = reflection_box(vm, sig->return_type.name, result, out);
    else if (xxemul_dotnet_vm_exception(vm)) {
        xxemul_dotnet_root root;
        uint32_t wrapper, inner = xxemul_dotnet_vm_exception(vm);
        xxemul_dotnet_vm_push_root(vm, &root, object_value(inner));
        xxemul_dotnet_vm_clear_exception(vm);
        status = xxemul_dotnet_vm_new_object(vm, "System.Reflection.TargetInvocationException", &wrapper);
        if (status == XXEMUL_STATUS_OK) {
            xxemul_dotnet_vm_set_exception(vm, wrapper, 0, inner);
            status = xxemul_dotnet_vm_raise(vm, wrapper);
        }
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
done:
    while (rooted) xxemul_dotnet_vm_pop_root(vm, roots + --rooted);
    if (roots) host_free(h, roots, n * sizeof(*roots));
    if (arguments) host_free(h, arguments, (n + offset) * sizeof(*arguments));
    return status;
}

/* Direct member lists occupy consecutive rows. With FieldPtr or MethodPtr
 * indirection we have to use the owner tokens on the definitions instead. */
static void reflection_range(const xxemul_dotnet_program *program, const xxemul_dotnet_class *type,
                             bcl_kind kind, size_t *begin, size_t *end)
{
    if (program->indirect_member_lists) {
        *begin = 0;
        *end = kind == BCL_FIELD ? program->field_count : program->method_def_count;
    } else {
        *begin = (kind == BCL_FIELD ? type->field_begin : type->method_begin) - 1u;
        *end = (kind == BCL_FIELD ? type->field_end : type->method_end) - 1u;
    }
}

/* Only a virtual override inherits its predecessor's slot (and attributes).
 * A newslot with the same signature starts a fresh chain. */
static const xxemul_dotnet_method *reflection_parent_method(const xxemul_dotnet_program *program,
                                                            const xxemul_dotnet_method *method)
{
    const xxemul_dotnet_class *type = reflection_type_def(program, method->owner_token);
    size_t i, depth;
    if ((method->info.flags & 0x140) != 0x40) return NULL;
    for (depth = 0; type && depth < program->type_def_count; ++depth) {
        size_t end;
        type = reflection_type_def(program, type->extends_token);
        if (!type) break;
        reflection_range(program, type, BCL_METHOD, &i, &end);
        for (; i < end; ++i) {
            const xxemul_dotnet_method *base = program->methods + i;
            if (base->owner_token == type->token && (base->info.flags & 0x40) &&
                !strcmp(base->info.name, method->info.name) && !strcmp(base->info.signature, method->info.signature))
                return base;
        }
    }
    return NULL;
}

typedef struct reflection_member {
    const char *name;
    size_t index, setter;
    unsigned modifiers;
    const xxemul_dotnet_method *overrides;
} reflection_member;

static const char *reflection_property_type(const xxemul_dotnet_program *program, size_t getter, size_t setter)
{
    return getter == SIZE_MAX ? program->methods[setter].signature.parameters[0].name :
                                program->methods[getter].signature.return_type.name;
}

static int reflection_same_parameters(const xxemul_dotnet_signature *left, const xxemul_dotnet_signature *right)
{
    size_t i;
    if (left->parameter_count != right->parameter_count || left->generic != right->generic) return 0;
    for (i = 0; i < left->parameter_count; ++i)
        if (strcmp(left->parameters[i].name, right->parameters[i].name)) return 0;
    return 1;
}

/* Visit local types from most to least derived. Keep the actual definition
 * indices so field access, invocation and attribute tokens use the owner. */
static xxemul_status reflection_collect(const xxemul_dotnet_program *program, const xxemul_dotnet_class *definition,
                                        const char *requested, unsigned flags, bcl_kind kind,
                                        reflection_member *members, size_t *count)
{
    const xxemul_dotnet_class *type;
    size_t i, j, used = 0;
    for (type = definition; type; type = reflection_type_def(program, type->extends_token)) {
        size_t first = used, end;
        reflection_range(program, type, kind, &i, &end);
        for (; i < end; ++i) {
            const xxemul_dotnet_method *method = NULL;
            const char *name;
            unsigned modifiers;
            if (kind == BCL_FIELD) {
                const xxemul_dotnet_field *field = program->fields + i;
                if (field->owner_token != type->token) continue;
                name = field->name;
                modifiers = field->flags;
            } else {
                method = program->methods + i;
                if (method->owner_token != type->token) continue;
                name = method->info.name;
                modifiers = method->info.flags;
                if (!strcmp(name, ".ctor") || !strcmp(name, ".cctor")) continue;
            }
            if (type != definition && ((modifiers & 7) <= 1 || ((modifiers & 0x10) && !(flags & REF_FLATTEN_HIERARCHY))))
                continue;
            if (kind == BCL_PROPERTY) {
                int getter = !strncmp(name, "get_", 4);
                const char *property_type;
                if (!(modifiers & 0x800) || (!getter && strncmp(name, "set_", 4))) continue;
                name += 4;
                if (!reflection_matches(flags, name, requested)) continue;
                if (method->signature.parameter_count != (getter ? 0u : 1u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                property_type = getter ? method->signature.return_type.name : method->signature.parameters[0].name;
                /* Hide a base property by name and signature, never combine
                 * its accessors with those of the derived declaration. */
                for (j = 0; j < used; ++j)
                    if (!strcmp(members[j].name, name) && !((members[j].modifiers ^ modifiers) & 0x10) &&
                        !strcmp(reflection_property_type(program, members[j].index, members[j].setter), property_type))
                        break;
                if (j < first) continue;
                if (j == used) members[used++] = (reflection_member){name, SIZE_MAX, SIZE_MAX, modifiers, NULL};
                if (getter) members[j].index = i;
                else members[j].setter = i;
                if ((modifiers & 7) == 6) members[j].modifiers = modifiers;
                continue;
            }
            if (!reflection_matches(flags, name, requested) || !reflection_visible(flags, modifiers)) continue;
            if (kind == BCL_METHOD && (modifiers & 0x40)) {
                for (j = 0; j < first; ++j) if (members[j].overrides == method) break;
                if (j < first) {
                    /* Keep the most derived method, but use the slot's origin
                     * when deciding whether it overrides a framework method. */
                    members[j].modifiers |= modifiers & 0x100u;
                    members[j].overrides = reflection_parent_method(program, method);
                    continue;
                }
            }
            if (requested && first) {
                /* A named field or same-parameter method resolves to the
                 * nearest declaration. Other overloads are ambiguous. */
                if (kind == BCL_FIELD || reflection_same_parameters(&program->methods[members[0].index].signature,
                                                                   &method->signature)) continue;
            }
            members[used++] = (reflection_member){name, i, SIZE_MAX, modifiers,
                                                 method ? reflection_parent_method(program, method) : NULL};
        }
        if (flags & REF_DECLARED_ONLY) break;
    }
    if (kind == BCL_PROPERTY) {
        /* Visibility depends on both accessors. */
        for (i = j = 0; i < used; ++i)
            if (reflection_visible(flags, members[i].modifiers)) members[j++] = members[i];
        used = j;
    }
    *count = used;
    return XXEMUL_STATUS_OK;
}

/* External TypeRefs have no MethodDef rows in the guest. Keep declarations
 * separate from guest tokens and walk their owners from derived to base. */
typedef struct reflection_builtin {
    const char *owner;
    bcl_kind kind;
    const char *name, *result, *parameter, *second;
} reflection_builtin;

static const reflection_builtin reflection_bases[] = {
    {"System.Object", BCL_METHOD, "Equals", "System.Boolean", "System.Object", NULL},
    {"System.Object", BCL_METHOD, "GetHashCode", "System.Int32", NULL, NULL},
    {"System.Object", BCL_METHOD, "GetType", "System.Type", NULL, NULL},
    {"System.Object", BCL_METHOD, "ToString", "System.String", NULL, NULL},
    {"System.ValueType", BCL_METHOD, "Equals", "System.Boolean", "System.Object", NULL},
    {"System.ValueType", BCL_METHOD, "GetHashCode", "System.Int32", NULL, NULL},
    {"System.ValueType", BCL_METHOD, "ToString", "System.String", NULL, NULL},
    {"System.Enum", BCL_METHOD, "Equals", "System.Boolean", "System.Object", NULL},
    {"System.Enum", BCL_METHOD, "GetHashCode", "System.Int32", NULL, NULL},
    {"System.Enum", BCL_METHOD, "ToString", "System.String", NULL, NULL},
    {"System.Enum", BCL_METHOD, "ToString", "System.String", "System.String", NULL},
    {"System.Enum", BCL_METHOD, "ToString", "System.String", "System.IFormatProvider", NULL},
    {"System.Enum", BCL_METHOD, "ToString", "System.String", "System.String", "System.IFormatProvider"},
    {"System.Enum", BCL_METHOD, "CompareTo", "System.Int32", "System.Object", NULL},
    {"System.Enum", BCL_METHOD, "HasFlag", "System.Boolean", "System.Enum", NULL},
    {"System.Enum", BCL_METHOD, "GetTypeCode", "System.TypeCode", NULL, NULL},
    {"System.Attribute", BCL_METHOD, "Equals", "System.Boolean", "System.Object", NULL},
    {"System.Attribute", BCL_METHOD, "GetHashCode", "System.Int32", NULL, NULL},
    {"System.Attribute", BCL_METHOD, "get_TypeId", "System.Object", NULL, NULL},
    {"System.Attribute", BCL_METHOD, "Match", "System.Boolean", "System.Object", NULL},
    {"System.Attribute", BCL_METHOD, "IsDefaultAttribute", "System.Boolean", NULL, NULL},
    {"System.Attribute", BCL_PROPERTY, "TypeId", "System.Object", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_Data", "System.Collections.IDictionary", NULL, NULL},
    {"System.Exception", BCL_METHOD, "GetBaseException", "System.Exception", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_InnerException", "System.Exception", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_TargetSite", "System.Reflection.MethodBase", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_StackTrace", "System.String", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_HelpLink", "System.String", NULL, NULL},
    {"System.Exception", BCL_METHOD, "set_HelpLink", "System.Void", "System.String", NULL},
    {"System.Exception", BCL_METHOD, "get_Source", "System.String", NULL, NULL},
    {"System.Exception", BCL_METHOD, "set_Source", "System.Void", "System.String", NULL},
    {"System.Exception", BCL_METHOD, "ToString", "System.String", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_HResult", "System.Int32", NULL, NULL},
    {"System.Exception", BCL_METHOD, "GetType", "System.Type", NULL, NULL},
    {"System.Exception", BCL_METHOD, "get_Message", "System.String", NULL, NULL},
    {"System.Exception", BCL_METHOD, "GetObjectData", "System.Void", "System.Runtime.Serialization.SerializationInfo", "System.Runtime.Serialization.StreamingContext"},
    {"System.Exception", BCL_PROPERTY, "Message", "System.String", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "Data", "System.Collections.IDictionary", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "InnerException", "System.Exception", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "TargetSite", "System.Reflection.MethodBase", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "StackTrace", "System.String", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "HelpLink", "System.String", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "Source", "System.String", NULL, NULL},
    {"System.Exception", BCL_PROPERTY, "HResult", "System.Int32", NULL, NULL},
    {"System.ArgumentException", BCL_METHOD, "get_Message", "System.String", NULL, NULL},
    {"System.ArgumentException", BCL_METHOD, "get_ParamName", "System.String", NULL, NULL},
    {"System.ArgumentException", BCL_METHOD, "GetObjectData", "System.Void", "System.Runtime.Serialization.SerializationInfo", "System.Runtime.Serialization.StreamingContext"},
    {"System.ArgumentException", BCL_PROPERTY, "Message", "System.String", NULL, NULL},
    {"System.ArgumentException", BCL_PROPERTY, "ParamName", "System.String", NULL, NULL}
};

static const char *reflection_framework_parent(const char *owner)
{
    if (!strcmp(owner, "System.Enum")) return "System.ValueType";
    if (!strcmp(owner, "System.ValueType") || !strcmp(owner, "System.Attribute") ||
        !strcmp(owner, "System.EventArgs") || !strcmp(owner, "System.Exception")) return "System.Object";
    return parent_type(owner);
}

static int reflection_builtin_hides(const reflection_builtin *nearer, const reflection_builtin *base, int named)
{
    if (strcmp(nearer->name, base->name)) return 0;
    /* Exception.GetType introduces a new slot. Enumeration keeps both,
     * but single-member lookup chooses the nearest declaration. */
    if (!named && !strcmp(base->name, "GetType")) return 0;
    if (base->kind == BCL_PROPERTY) return !strcmp(nearer->result, base->result);
    if (!base->parameter || !nearer->parameter) return base->parameter == nearer->parameter;
    if (strcmp(base->parameter, nearer->parameter)) return 0;
    if (!base->second || !nearer->second) return base->second == nearer->second;
    return !strcmp(base->second, nearer->second);
}

static int reflection_hides_builtin(const xxemul_dotnet_program *program, const reflection_member *local,
                                    const reflection_builtin *base, int named)
{
    const xxemul_dotnet_signature *sig;
    if (strcmp(local->name, base->name)) return 0;
    if (base->kind == BCL_PROPERTY)
        return !strcmp(reflection_property_type(program, local->index, local->setter), base->result);
    if (!named && (local->modifiers & 0x140) != 0x40) return 0; /* virtual, reuse slot */
    sig = &program->methods[local->index].signature;
    if (!sig->supported || sig->generic) return 0;
    if (!base->parameter) return !sig->parameter_count;
    if (!sig->parameter_count || strcmp(sig->parameters[0].name, base->parameter)) return 0;
    if (base->second)
        return sig->parameter_count == 2 && !strcmp(sig->parameters[1].name, base->second);
    return sig->parameter_count == 1;
}

static xxemul_status reflection_members(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                        const xxemul_dotnet_class *definition, const char *requested, unsigned flags,
                                        bcl_kind kind, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *class_name = kind == BCL_FIELD ? "System.Reflection.FieldInfo" :
                             kind == BCL_METHOD ? "System.Reflection.MethodInfo" : "System.Reflection.PropertyInfo";
    const xxemul_dotnet_class *type;
    reflection_member *members;
    size_t capacity = 0, count = 0, depth = 0, i;
    size_t local, extra = 0;
    const char *owner = NULL;
    xxemul_dotnet_root root;
    uint32_t array = 0;
    xxemul_status status;
    if (!definition || definition->is_generic) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* Bound the walk even on cyclic metadata. The list ranges give the
     * number of records, including when MethodPtr or FieldPtr is used. */
    for (type = definition; type; type = reflection_type_def(program, type->extends_token)) {
        size_t n = kind == BCL_FIELD ? type->field_end - type->field_begin : type->method_end - type->method_begin;
        if (++depth > program->type_def_count || n > SIZE_MAX / sizeof(*members) - capacity)
            return XXEMUL_STATUS_LIMIT_REACHED;
        capacity += n;
        if (flags & REF_DECLARED_ONLY) break;
        if (kind != BCL_FIELD && reflection_visible(flags, 6) && (type->extends_token >> 24) == 1) {
            owner = xxemul_dotnet_type_name(program, type->extends_token);
            if (owner) extra = sizeof(reflection_bases) / sizeof(*reflection_bases);
        }
    }
    if (extra > SIZE_MAX / sizeof(*members) - capacity) return XXEMUL_STATUS_LIMIT_REACHED;
    capacity += extra;
    members = host_alloc(h, capacity * sizeof(*members));
    if (!members) return XXEMUL_STATUS_LIMIT_REACHED;
    status = reflection_collect(program, definition, requested, flags, kind, members, &count);
    if (status != XXEMUL_STATUS_OK) goto done;
    local = count;
    for (; owner; owner = reflection_framework_parent(owner)) {
        for (i = 0; i < extra; ++i) {
            const reflection_builtin *base = reflection_bases + i;
            size_t j;
            if (kind != base->kind || strcmp(owner, base->owner) || !reflection_matches(flags, base->name, requested)) continue;
            for (j = 0; j < local; ++j)
                if (reflection_hides_builtin(program, members + j, base, requested != NULL)) break;
            if (j < local) continue;
            for (; j < count; ++j)
                if (reflection_builtin_hides(reflection_bases + members[j].index, base, requested != NULL)) break;
            if (j == count) members[count++] = (reflection_member){base->name, i, SIZE_MAX, 6, NULL};
        }
    }
    if (requested) {
        if (count > 1) {
            status = xxemul_dotnet_vm_raise_type(vm, "System.Reflection.AmbiguousMatchException");
            goto done;
        }
        *out = object_value(0);
    } else {
        status = xxemul_dotnet_vm_new_array(vm, class_name, count, &array);
        if (status != XXEMUL_STATUS_OK) goto done;
        xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    }
    for (i = 0; status == XXEMUL_STATUS_OK && i < count; ++i) {
        const reflection_member *member = members + i;
        bcl_object *record;
        status = new_host_object(h, vm, class_name, i < local ? kind : BCL_FRAMEWORK_MEMBER, &record);
        if (status != XXEMUL_STATUS_OK) break;
        record->module = module_for(h, program);
        record->reflected_type = definition->token;
        record->index = member->index;
        record->position = member->setter;
        record->name = host_string(h, member->name, strlen(member->name));
        if (!record->name) { status = XXEMUL_STATUS_LIMIT_REACHED; break; }
        if (requested) *out = object_value(record->reference);
        else status = xxemul_dotnet_vm_array_set(vm, array, i, object_value(record->reference));
    }
    if (!requested) {
        if (status == XXEMUL_STATUS_OK) *out = object_value(array);
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
done:
    host_free(h, members, capacity * sizeof(*members));
    return status;
}

static xxemul_status reflection_property_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                              const bcl_object *property, const xxemul_dotnet_value *a,
                                              size_t count, xxemul_dotnet_value *out, const char **type_name)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *name = m->name;
    if (count == 1 && !strcmp(name, "get_Name")) return text_result(vm, property->name, strlen(property->name), out);
    if (count == 1 && !strcmp(name, "get_PropertyType")) {
        *type_name = reflection_property_type(program, property->index, property->position);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && (!strcmp(name, "get_CanRead") || !strcmp(name, "get_CanWrite"))) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, (name[7] == 'R' ? property->index : property->position) != SIZE_MAX);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "GetValue") && (count == 2 || (count == 3 && !a[2].bits))) {
        if (property->index == SIZE_MAX)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Property Get method was not found.", NULL);
        return reflection_invoke(h, vm, property->index, a[1], object_value(0), out);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status reflection_attribute(xxemul_dotnet_vm *vm, const xxemul_dotnet_local_attribute *attribute,
                                          xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t index = (attribute->constructor & 0xffffffu) - 1u;
    const xxemul_dotnet_method *ctor = program->methods + index;
    const uint8_t *blob = attribute->data;
    xxemul_dotnet_value args[9];
    xxemul_dotnet_root roots[8];
    size_t parameter, used = 0, at = 2, length = attribute->size;
    xxemul_status status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (length < 4 || blob[0] != 1 || blob[1] || !ctor->signature.has_this ||
        ctor->signature.parameter_count >= sizeof(args) / sizeof(*args)) return status;
    for (parameter = 0; parameter < ctor->signature.parameter_count; ++parameter) {
        uint8_t kind = ctor->signature.parameters[parameter].element_type;
        xxemul_dotnet_value *argument = args + parameter + 1;
        if (kind == 14 && at < length) {
            unsigned byte = blob[at++];
            size_t bytes;
            if (byte == 0xff) *argument = object_value(0);
            else {
                if (byte < 0x80) bytes = byte;
                else if (byte < 0xc0 && at < length) bytes = ((byte & 63u) << 8) | blob[at++];
                else if (byte < 0xe0 && length - at >= 3) {
                    bytes = ((byte & 31u) << 24) | (unsigned)blob[at] << 16 | (unsigned)blob[at + 1] << 8 | blob[at + 2];
                    at += 3;
                } else goto done;
                if (bytes > length - at) goto done;
                status = text_result(vm, (const char *)blob + at, bytes, argument);
                if (status != XXEMUL_STATUS_OK) goto done;
                status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                at += bytes;
            }
            xxemul_dotnet_vm_push_root(vm, roots + used++, *argument);
        } else if (kind >= 2 && kind <= 11) {
            unsigned width = kind == 2 ? 1u : primitive_integer_width(kind, vm) / 8u, i;
            uint64_t bits = 0;
            if (width > length - at) goto done;
            for (i = 0; i < width; ++i) bits |= (uint64_t)blob[at++] << (8 * i);
            *argument = everyday_integer(kind, bits);
        } else goto done;
    }
    if (length - at == 2 && !blob[at] && !blob[at + 1])
        status = reflection_construct(vm, ctor->info.type_name, index, args, ctor->signature.parameter_count + 1, out);
done:
    while (used) xxemul_dotnet_vm_pop_root(vm, roots + --used);
    return status;
}

static uint32_t reflection_token(const xxemul_dotnet_program *program, const bcl_object *record)
{
    if (!record) return 0;
    if (record->kind == BCL_TYPE && record->name) {
        const xxemul_dotnet_class *type = reflection_local_type(program, record->name);
        return type ? type->token : 0;
    }
    if (record->kind == BCL_PROPERTY)
        return program->methods[record->index == SIZE_MAX ? record->position : record->index].property_token;
    if (!record->module || record->module->program != program) return 0;
    if (record->kind == BCL_FIELD) return program->fields[record->index].token;
    if (record->kind == BCL_METHOD) return program->methods[record->index].info.token;
    return 0;
}

static xxemul_status reflection_attributes(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                           const bcl_object *record, const char *type, int inherit,
                                           int defined, int single, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_method *method = NULL;
    const xxemul_dotnet_local_attribute **matches;
    size_t i, j, count = 0, depth = 0;
    uint32_t array, owner = reflection_token(program, record);
    const xxemul_dotnet_class *declaring_type = reflection_type_def(program, owner);
    xxemul_dotnet_root root;
    xxemul_status status = XXEMUL_STATUS_OK;
    /* Framework members have no guest metadata token and cannot carry
     * a guest-defined attribute. Return the usual empty result for the
     * requested API without looking at the reflected type's attributes. */
    if (!record || (!owner && record->kind != BCL_FRAMEWORK_MEMBER) || !reflection_local_type(program, type))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->kind == BCL_METHOD || record->kind == BCL_PROPERTY)
        method = program->methods + (record->index == SIZE_MAX ? record->position : record->index);
    matches = owner ? host_alloc(h, program->local_attribute_count * sizeof(*matches)) : NULL;
    if (owner && !matches) return XXEMUL_STATUS_LIMIT_REACHED;
    while (owner) {
        size_t first = count;
        if (++depth > program->type_def_count) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        for (i = 0; i < program->local_attribute_count; ++i) {
            const xxemul_dotnet_local_attribute *attribute = program->local_attributes + i;
            size_t index = (attribute->constructor & 0xffffffu) - 1u;
            const xxemul_dotnet_method *ctor;
            if (attribute->owner != owner || index >= program->method_def_count) continue;
            ctor = program->methods + index;
            if (xxemul_dotnet_vm_type_is(vm, ctor->info.type_name, type) != 1) continue;
            if (depth > 1) {
                const xxemul_dotnet_class *attribute_type = reflection_type_def(program, ctor->owner_token);
                if (!attribute_type || (attribute_type->attribute_usage & XXEMUL_DOTNET_ATTRIBUTE_NO_INHERIT)) continue;
                /* Suppress less-derived instances by actual attribute
                 * type, even if different constructors were used. */
                if (!(attribute_type->attribute_usage & XXEMUL_DOTNET_ATTRIBUTE_MULTIPLE)) {
                    for (j = 0; j < first; ++j) {
                        size_t previous = (matches[j]->constructor & 0xffffffu) - 1u;
                        if (program->methods[previous].owner_token == ctor->owner_token) break;
                    }
                    if (j < first) continue;
                }
            }
            if (count == program->local_attribute_count) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
            matches[count++] = attribute;
        }
        if (!inherit) break;
        if (declaring_type) {
            declaring_type = reflection_type_def(program, declaring_type->extends_token);
            owner = declaring_type ? declaring_type->token : 0;
        } else if (method) {
            method = reflection_parent_method(program, method);
            if (!method) break;
            owner = record->kind == BCL_PROPERTY ? method->property_token : method->info.token;
        } else break;
    }
    if (defined) *out = value(XXEMUL_DOTNET_VALUE_I4, count != 0);
    else if (single) {
        if (count > 1) status = xxemul_dotnet_vm_raise_type(vm, "System.Reflection.AmbiguousMatchException");
        else if (!count) *out = object_value(0);
        else status = reflection_attribute(vm, matches[0], out);
    } else {
        status = xxemul_dotnet_vm_new_array(vm, type, count, &array);
        if (status != XXEMUL_STATUS_OK) goto done;
        xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
        for (i = 0; status == XXEMUL_STATUS_OK && i < count; ++i) {
            xxemul_dotnet_value instance;
            status = reflection_attribute(vm, matches[i], &instance);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, instance);
        }
        if (status == XXEMUL_STATUS_OK) *out = object_value(array);
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
done:
    host_free(h, matches, program->local_attribute_count * sizeof(*matches));
    return status;
}

static xxemul_status reflection_lookup(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      const xxemul_dotnet_class *definition, const xxemul_dotnet_method_info *m,
                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *sig = &((const xxemul_dotnet_method *)m)->signature;
    unsigned flags = REF_PUBLIC | REF_STATIC | REF_INSTANCE;
    const char *selected = NULL;
    int single = !strcmp(m->name, "GetField") || !strcmp(m->name, "GetMethod") || !strcmp(m->name, "GetProperty");
    if (!single && strcmp(m->name, "GetFields") && strcmp(m->name, "GetMethods") && strcmp(m->name, "GetProperties"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 2u + single && !strcmp(sig->parameters[single].name, "System.Reflection.BindingFlags"))
        flags = (unsigned)a[count - 1].bits;
    else if (count != 1u + single) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (single) {
        size_t length;
        if (strcmp(sig->parameters[0].name, "System.String")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        selected = get_string(vm, a[1], &length);
        if (!selected) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "name");
        if (memchr(selected, 0, length)) { *out = object_value(0); return XXEMUL_STATUS_OK; }
    }
    return reflection_members(h, vm, definition, selected, flags,
                              m->name[3] == 'F' ? BCL_FIELD : m->name[3] == 'P' ? BCL_PROPERTY : BCL_METHOD, out);
}

static xxemul_status bcl_reflection_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                        const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                        size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_class *definition;
    const char *name = m->name;
    const bcl_object *record;
    if (count == 1 && !m->has_this && !strcmp(m->type_name, "System.Activator") && !strcmp(name, "CreateInstance") &&
        !strcmp(m->signature, "(System.Type)System.Object")) return reflection_activate(h, vm, a[0], out);
    if (count == 2 && !m->has_this && !strncmp(m->type_name, "System.Reflection.", sizeof("System.Reflection.") - 1) &&
        (!strcmp(name, "op_Equality") || !strcmp(name, "op_Inequality"))) {
        int equal = a[0].bits == a[1].bits;
        if (!equal && a[0].bits && a[1].bits) {
            const bcl_object *left = lookup(h, vm, (uint32_t)a[0].bits);
            const bcl_object *right = lookup(h, vm, (uint32_t)a[1].bits);
            uint32_t token = reflection_token(program, left);
            equal = token && token == reflection_token(program, right) && left->reflected_type == right->reflected_type;
            if (left && right && left->kind == BCL_FRAMEWORK_MEMBER && right->kind == BCL_FRAMEWORK_MEMBER)
                equal = left->index == right->index && left->reflected_type == right->reflected_type && left->module == right->module;
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)(equal != !strcmp(name, "op_Inequality")));
        return XXEMUL_STATUS_OK;
    }
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if ((count == 3 && m->has_this && (!strcmp(name, "GetCustomAttributes") || !strcmp(name, "IsDefined"))) ||
        ((count == 2 || count == 3) && !m->has_this && !strcmp(m->type_name, "System.Attribute") &&
         (!strcmp(name, "GetCustomAttribute") || !strcmp(name, "GetCustomAttributes") || !strcmp(name, "IsDefined")) &&
         !strcmp(((const xxemul_dotnet_method *)m)->signature.parameters[1].name, "System.Type"))) {
        const bcl_object *attribute = lookup(h, vm, (uint32_t)a[1].bits);
        int inherit = count == 2 || a[2].bits;
        if (!a[0].bits || !a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (!attribute || attribute->kind != BCL_TYPE || !attribute->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        /* PropertyInfo ignores inherit. Attribute's static helpers follow overrides. */
        if (m->has_this && record && record->kind == BCL_PROPERTY) inherit = 0;
        return reflection_attributes(h, vm, record, attribute->name, inherit,
                                     !strcmp(name, "IsDefined"), !strcmp(name, "GetCustomAttribute"), out);
    }
    if (!record || !m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->kind == BCL_FRAMEWORK_MEMBER) {
        const reflection_builtin *base = reflection_bases + record->index;
        if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(name, "get_Name")) return text_result(vm, base->name, strlen(base->name), out);
        if (!strcmp(name, "get_DeclaringType"))
            return bcl_type_object(h, vm, base->owner, out);
        if (!strcmp(name, "get_ReflectedType"))
            return bcl_type_object(h, vm, xxemul_dotnet_type_name(program, record->reflected_type), out);
        if (!strcmp(name, "get_PropertyType") || !strcmp(name, "get_ReturnType"))
            return bcl_type_object(h, vm, base->result, out);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (count == 1 && record->reflected_type && (!strcmp(name, "get_DeclaringType") || !strcmp(name, "get_ReflectedType"))) {
        uint32_t token = record->reflected_type;
        if (!strcmp(name, "get_DeclaringType"))
            token = record->kind == BCL_FIELD ? program->fields[record->index].owner_token :
                    program->methods[record->index == SIZE_MAX ? record->position : record->index].owner_token;
        return bcl_type_object(h, vm, xxemul_dotnet_type_name(program, token), out);
    }
    if (record->kind == BCL_FIELD || record->kind == BCL_METHOD) {
        if (count == 1 && !strcmp(name, "get_Name") && record->name)
            return text_result(vm, record->name, strlen(record->name), out);
        if (record->kind == BCL_FIELD) {
            const xxemul_dotnet_field *field = program->fields + record->index;
            if (count == 1 && !strcmp(name, "get_FieldType")) return bcl_type_object(h, vm, field->type.name, out);
            if (count == 2 && !strcmp(name, "GetValue")) {
                xxemul_dotnet_value result;
                xxemul_status status;
                if (!(field->flags & 0x10) && !reflection_target(vm, a[1], field->info.type_name))
                    return xxemul_dotnet_vm_raise_type(vm, a[1].bits ? "System.ArgumentException" : "System.Reflection.TargetException");
                status = xxemul_dotnet_vm_read_field(vm, record->index, a[1], &result);
                return status == XXEMUL_STATUS_OK ? reflection_box(vm, field->type.name, result, out) : status;
            }
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (record->kind == BCL_PROPERTY) {
        const char *property_type = NULL;
        xxemul_status status = reflection_property_call(h, vm, m, record, a, count, out, &property_type);
        return status == XXEMUL_STATUS_OK && property_type ? bcl_type_object(h, vm, property_type, out) : status;
    }
    if (record->kind != BCL_TYPE || !record->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    definition = reflection_local_type(program, record->name);
    if (count == 1 && !strcmp(name, "get_BaseType") && definition) {
        const char *base = xxemul_dotnet_type_name(program, definition->extends_token);
        if (base) return bcl_type_object(h, vm, base, out);
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "IsAssignableFrom")) {
        const bcl_object *other = lookup(h, vm, (uint32_t)a[1].bits);
        int assignable;
        if (a[1].bits && (!other || other->kind != BCL_TYPE)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        assignable = other ? xxemul_dotnet_vm_type_is(vm, other->name, record->name) : 0;
        if (assignable < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)assignable);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "get_Assembly") && definition)
        return assembly_object(h, vm, module_for(h, program), out);
    return reflection_lookup(h, vm, definition, m, a, count, out);
}
