/* SPDX-License-Identifier: MIT */

#include <xxfclib/strings/xx_string_casefold.h>
#include <xxfclib/strings/xx_string_uppercase.h>

static const xxemul_dotnet_class *reflection_local_type(const xxemul_dotnet_program *program, const char *name)
{
    size_t i;
    for (i = 0; i < program->type_def_count; ++i)
        if (!strcmp(program->types[i].name, name)) return library_linked(program, i) ? NULL : program->types + i;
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
    if (definition->is_value_type || definition->enum_kind) {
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

static xxemul_status reflection_argument_error(xxemul_dotnet_vm *vm, const char *source, const char *destination)
{
    static const char format[] = "Object of type '%s' cannot be converted to type '%s'.";
    size_t size = sizeof(format) + strlen(destination) + (source ? strlen(source) : 0);
    char *text = malloc(size);
    xxemul_status status;
    if (!text) return XXEMUL_STATUS_OUT_OF_MEMORY;
    snprintf(text, size, format, source ? source : "", destination);
    closed_type_brackets(text, strlen(text));
    status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", text, NULL);
    free(text);
    return status;
}

/* An exception of an invoked member becomes the inner one of another. */
static xxemul_status reflection_wrap(xxemul_dotnet_vm *vm, xxemul_status status)
{
    xxemul_dotnet_root root;
    uint32_t wrapper, inner = xxemul_dotnet_vm_exception(vm);
    if (!inner) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(inner));
    xxemul_dotnet_vm_clear_exception(vm);
    status = xxemul_dotnet_vm_new_object(vm, "System.Reflection.TargetInvocationException", &wrapper);
    if (status == XXEMUL_STATUS_OK) {
        xxemul_dotnet_vm_set_exception(vm, wrapper, 0, inner);
        status = xxemul_dotnet_vm_raise(vm, wrapper);
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status reflection_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                      xxemul_dotnet_value receiver, xxemul_dotnet_value parameters, const xxemul_dotnet_value *last,
                                      xxemul_dotnet_value *out);
static xxemul_status reflection_method_text(xxemul_dotnet_vm *vm, const bcl_object *record, custom_output *out);
static const char *reflection_closed(xxemul_dotnet_vm *vm, const char *pattern, const char *owner);
struct reflection_filter;
struct reflection_member;
static xxemul_status reflection_filter_members(xxemul_dotnet_vm *vm, const struct reflection_filter *filter, struct reflection_member *members, size_t *count);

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

/* The argument types of GetMethod and the type of GetProperty. */
typedef struct reflection_filter {
    const char *const *types;
    size_t count;
    int has_types;
    const char *result;
} reflection_filter;

typedef struct reflection_member {
    const char *name, *owner;
    const char *type;      /* The type of a property or a field. */
    const char *signature; /* "(parameters)result" of a method of the program. */
    const library_member *library;
    size_t index, setter;
    unsigned modifiers;
    size_t interface; /* The length of "IFoo." in IFoo.get_P, an explicit implementation. */
    int generic;
} reflection_member;

/* The class that a name of the program denotes, also for a closed generic type. */
static const xxemul_dotnet_class *reflection_class(xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, name);
    if (closed && closed->argument_count)
        return closed->element_type == 17 || closed->element_type == 18 ? reflection_type_def(program, closed->token) : NULL;
    return reflection_local_type(program, name);
}

/* A generic method keeps the signature of its definition, where !0 is an
 * argument of the class. Put the arguments of the closed owner in. */
static char *reflection_signature(xxemul_dotnet_vm *vm, const char *owner, const char *signature)
{
    const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, owner);
    size_t length = strlen(signature) + 1, i;
    char *text, *at;
    const char *p;
    for (i = 0; closed && i < closed->argument_count; ++i) {
        size_t size = strlen(closed->arguments[i].name), holes = 0;
        for (p = signature; *p; ++p) holes += *p == '!';
        if (size && holes > (SIZE_MAX - length) / size) return NULL;
        length += holes * size;
    }
    at = text = malloc(length);
    if (!text) return NULL;
    for (p = signature; *p;) {
        size_t number = 0;
        const char *digit = p + 1;
        if (*p != '!' || p[1] == '!' || !closed) {
            /* !!0 is an argument of the method. */
            if (*p == '!') *at++ = *p++;
            *at++ = *p++;
            continue;
        }
        for (; *digit >= '0' && *digit <= '9' && number < closed->argument_count; ++digit) number = number * 10 + (size_t)(*digit - '0');
        if (number >= closed->argument_count) {
            *at++ = *p++;
            continue;
        }
        memcpy(at, closed->arguments[number].name, strlen(closed->arguments[number].name));
        at += strlen(closed->arguments[number].name);
        p = digit;
    }
    *at = 0;
    return text;
}

static int reflection_same_signature(xxemul_dotnet_vm *vm, const char *left_owner, const char *left, const char *right_owner,
                                     const char *right, int parameters)
{
    char *a, *b;
    int same;
    if (!strchr(left, '!') && !strchr(right, '!')) {
        size_t length = (size_t)(strrchr(left, ')') - left);
        return parameters ? (size_t)(strrchr(right, ')') - right) == length && !memcmp(left, right, length) : !strcmp(left, right);
    }
    a = reflection_signature(vm, left_owner, left);
    b = reflection_signature(vm, right_owner, right);
    if (a && b && parameters) {
        *strrchr(a, ')') = 0;
        *strrchr(b, ')') = 0;
    }
    same = a && b && !strcmp(a, b);
    free(a);
    free(b);
    return same;
}

/* Find the method that this one overrides, also in a closed generic base
 * class. Only a virtual override inherits its predecessor's slot (and
 * attributes). A newslot with the same signature starts a fresh chain. */
static int reflection_overridden(xxemul_dotnet_vm *vm, const char **owner, size_t *index)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_method *method = program->methods + *index, *closed;
    const char *base = *owner;
    size_t depth;
    if ((method->info.flags & 0x140) != 0x40) return 0;
    if (xxemul_dotnet_vm_member_method(vm, *owner, *index, &closed) != XXEMUL_STATUS_OK) return 0;
    for (depth = 0; depth < program->type_def_count; ++depth) {
        const xxemul_dotnet_class *type;
        size_t i, end;
        if (xxemul_dotnet_vm_base_type(vm, base, &base) != XXEMUL_STATUS_OK || !base || !(type = reflection_class(vm, base))) return 0;
        reflection_range(program, type, BCL_METHOD, &i, &end);
        for (; i < end; ++i) {
            const xxemul_dotnet_method *candidate = program->methods + i;
            if (candidate->owner_token != type->token || !(candidate->info.flags & 0x40) || strcmp(candidate->info.name, method->info.name) ||
                candidate->signature.generic != method->signature.generic ||
                xxemul_dotnet_vm_member_method(vm, base, i, &candidate) != XXEMUL_STATUS_OK ||
                !reflection_same_signature(vm, *owner, closed->info.signature, base, candidate->info.signature, 0)) continue;
            *owner = base;
            *index = i;
            return 1;
        }
    }
    return 0;
}

static size_t reflection_parameters(const reflection_member *member, const char **text)
{
    if (member->library && !member->signature) {
        *text = member->library->parameters;
        return strlen(*text);
    }
    *text = member->signature + 1;
    return (size_t)(strrchr(member->signature, ')') - *text);
}

static int reflection_same_parameters(xxemul_dotnet_vm *vm, const reflection_member *left, const reflection_member *right)
{
    const char *a, *b;
    size_t length;
    if (!left->library && !right->library)
        return left->generic == right->generic &&
               reflection_same_signature(vm, left->owner, left->signature, right->owner, right->signature, 1);
    length = reflection_parameters(left, &a);
    return left->generic == right->generic && length == reflection_parameters(right, &b) && !memcmp(a, b, length);
}

static const char *reflection_result(const reflection_member *member)
{
    return member->library && !member->signature ? member->library->result : strrchr(member->signature, ')') + 1;
}

static int reflection_same_result(xxemul_dotnet_vm *vm, const reflection_member *left, const reflection_member *right)
{
    if (left->library || right->library) return !strcmp(reflection_result(left), reflection_result(right));
    return reflection_same_signature(vm, left->owner, left->signature, right->owner, right->signature, 0);
}

/* A property hides one of a base class if the runtime sees the same type in
 * both definitions, where !0 differs from Int32, or if the first accessors
 * (the getter comes first) share a slot. */
static int reflection_same_property(const xxemul_dotnet_program *program, const reflection_member *nearer, const reflection_member *member)
{
    const xxemul_dotnet_method *accessors[2];
    const xxemul_dotnet_type *types[2];
    unsigned i;
    if (nearer->library || member->library) return 1;
    for (i = 0; i < 2; ++i) {
        const reflection_member *item = i ? member : nearer;
        const xxemul_dotnet_signature *signature;
        accessors[i] = program->methods + (item->index != SIZE_MAX ? item->index : item->setter);
        signature = &accessors[i]->signature;
        types[i] = item->index != SIZE_MAX ? &signature->return_type : signature->parameters + signature->parameter_count - 1;
    }
    if (!strcmp(types[0]->name, types[1]->name)) return 1;
    return (nearer->index != SIZE_MAX) == (member->index != SIZE_MAX) && (accessors[0]->info.flags & 0x140) == 0x40 &&
           (accessors[1]->info.flags & 0x40);
}

/* Add a declaration unless one of the first members, which nearer types
 * declare, overrides or hides it. */
static void reflection_add(xxemul_dotnet_vm *vm, reflection_member *members, size_t first, size_t *used, const reflection_member *member,
                           bcl_kind kind, int single)
{
    size_t i;
    for (i = 0; i < first; ++i) {
        reflection_member *nearer = members + i;
        if (kind == BCL_FIELD) {
            if (single) return;
        } else if (kind == BCL_PROPERTY) {
            /* A property hides one with the same name and signature. */
            if (!strcmp(nearer->name, member->name) && !((nearer->modifiers ^ member->modifiers) & 0x10) &&
                !strcmp(nearer->type, member->type) && reflection_same_parameters(vm, nearer, member) &&
                reflection_same_property(xxemul_dotnet_vm_get_program(vm), nearer, member)) return;
        } else {
            /* Only an override takes the slot. A newslot ends the chain. */
            if ((member->modifiers & 0x40) && (nearer->modifiers & 0x140) == 0x40 && !strcmp(nearer->name, member->name) &&
                reflection_same_parameters(vm, nearer, member) && reflection_same_result(vm, nearer, member)) {
                nearer->modifiers |= member->modifiers & 0x100u;
                return;
            }
        }
    }
    /* A single method is the nearest one with these parameters. Other overloads are ambiguous. */
    if (kind == BCL_METHOD && single)
        for (i = 0; i < first; ++i) if (reflection_same_parameters(vm, members + i, member)) return;
    members[(*used)++] = *member;
}

/* A private virtual method is an explicit interface implementation. A
 * derived class has it, unlike the other private members. */
static int reflection_inherited(unsigned modifiers, unsigned flags, bcl_kind kind)
{
    return ((modifiers & 7) > 1 || (kind == BCL_METHOD && (modifiers & 0x40))) && (!(modifiers & 0x10) || (flags & REF_FLATTEN_HIERARCHY));
}

/* An explicit implementation drops get_ or set_ in the middle of the name. */
static void reflection_property_name(const reflection_member *member, char *name)
{
    const char *rest = member->name + member->interface + (member->interface ? 4 : 0);
    memcpy(name, member->name, member->interface);
    memcpy(name + member->interface, rest, strlen(rest) + 1);
}

/* The members that one type of the program declares. The indices stay those
 * of the definitions, so attributes and calls use the owner. */
static xxemul_status reflection_collect(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type, const char *owner, int inherited,
                                        const char *requested, unsigned flags, bcl_kind kind,
                                        reflection_member *members, size_t *count)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t first = *count, used = first, i, j, begin, end;
    unsigned pass, passes = kind == BCL_FIELD ? 3 : 1;
    reflection_range(program, type, kind, &begin, &end);
    for (pass = 0; pass < passes; ++pass) for (i = begin; i < end; ++i) {
        reflection_member member = {.owner = owner, .index = i, .setter = SIZE_MAX};
        const xxemul_dotnet_method *method;
        xxemul_status status;
        int getter;
        if (kind == BCL_FIELD) {
            const xxemul_dotnet_field *field = program->fields + i;
            xxemul_dotnet_type closed;
            if (field->owner_token != type->token) continue;
            member.name = field->name;
            member.modifiers = field->flags;
            /* The runtime lists static fields after the others and constants last. */
            if (pass != (field->flags & 0x40 ? 2u : (field->flags >> 4) & 1)) continue;
            if ((inherited && !reflection_inherited(member.modifiers, flags, kind)) ||
                !reflection_matches(flags, member.name, requested) || !reflection_visible(flags, member.modifiers)) continue;
            status = xxemul_dotnet_vm_member_type(vm, owner, &field->type, &closed);
            if (status != XXEMUL_STATUS_OK) return status;
            member.type = closed.name;
            reflection_add(vm, members, first, &used, &member, kind, requested != NULL);
            continue;
        }
        method = program->methods + i;
        if (method->owner_token != type->token) continue;
        member.name = method->info.name;
        member.modifiers = method->info.flags;
        if (!strcmp(member.name, ".ctor") || !strcmp(member.name, ".cctor") ||
            (inherited && !reflection_inherited(member.modifiers, flags, kind))) continue;
        getter = !strncmp(member.name, "get_", 4);
        if (kind == BCL_PROPERTY) {
            const char *dot = strrchr(member.name, '.'), *accessor = dot ? dot + 1 : member.name;
            if (dot) getter = !strncmp(accessor, "get_", 4);
            if (!(member.modifiers & 0x800) || (!getter && strncmp(accessor, "set_", 4))) continue;
            member.interface = (size_t)(accessor - member.name);
            if (!dot) member.name += 4;
            else if (requested) {
                char *full = host_alloc(h, strlen(member.name) - 3);
                int matches;
                if (!full) return XXEMUL_STATUS_LIMIT_REACHED;
                reflection_property_name(&member, full);
                matches = reflection_matches(flags, full, requested);
                host_free(h, full, strlen(member.name) - 3);
                if (!matches) continue;
            }
        } else if (!reflection_visible(flags, member.modifiers)) continue;
        if (!member.interface && !reflection_matches(flags, member.name, requested)) continue;
        status = xxemul_dotnet_vm_member_method(vm, owner, i, &method);
        if (status != XXEMUL_STATUS_OK) return status;
        member.signature = method->info.signature;
        member.generic = method->signature.generic;
        if (kind == BCL_PROPERTY) {
            if (method->signature.parameter_count != (getter ? 0u : 1u)) {
                /* An indexer. Its setter alone does not give the index types in one piece. */
                if (!getter) {
                    for (j = first; j < used; ++j)
                        if (members[j].index != SIZE_MAX &&
                            program->methods[members[j].index].property_token == method->property_token) break;
                    if (j == used) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                }
            }
            for (j = first; j < used; ++j) {
                size_t known = members[j].index == SIZE_MAX ? members[j].setter : members[j].index;
                if (method->property_token && program->methods[known].property_token == method->property_token) break;
            }
            if (j == used) {
                member.type = getter ? method->signature.return_type.name :
                                       method->signature.parameters[method->signature.parameter_count - 1].name;
                if (!getter) {
                    member.index = SIZE_MAX;
                    member.setter = i;
                    member.signature = "()";
                }
                members[used++] = member;
            } else {
                if (getter) {
                    members[j].index = i;
                    members[j].signature = member.signature;
                } else members[j].setter = i;
                if ((member.modifiers & 7) == 6) members[j].modifiers = member.modifiers;
            }
            continue;
        }
        reflection_add(vm, members, first, &used, &member, kind, requested != NULL);
    }
    if (kind == BCL_PROPERTY) {
        /* Visibility depends on both accessors. */
        for (i = j = first; i < used; ++i) {
            reflection_member member = members[i];
            if (!reflection_visible(flags, member.modifiers)) continue;
            reflection_add(vm, members, first, &j, &member, kind, requested != NULL);
        }
        used = j;
    }
    *count = used;
    return XXEMUL_STATUS_OK;
}

static xxemul_status reflection_members(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                        const char *reflected, const char *requested, unsigned flags,
                                        bcl_kind kind, const reflection_filter *filter, int all, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *class_name = kind == BCL_FIELD ? "System.Reflection.FieldInfo" :
                             kind == BCL_METHOD ? "System.Reflection.MethodInfo" : "System.Reflection.PropertyInfo";
    const xxemul_dotnet_class *type = reflection_class(vm, reflected);
    const library_type *library = NULL, *base;
    const xxemul_dotnet_library_generic *generic = NULL;
    const char *owner = reflected;
    reflection_member *members;
    size_t capacity = 0, count = 0, depth, i;
    xxemul_dotnet_root root;
    uint32_t array = 0;
    xxemul_status status;
    int inherited = 0;
    if (type && type->is_generic && !xxemul_dotnet_vm_closed_type(vm, reflected)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* Bound the walk even on cyclic metadata. The list ranges give the
     * number of records, including when MethodPtr or FieldPtr is used. */
    for (depth = 0; type; type = owner ? reflection_class(vm, owner) : NULL) {
        size_t n = kind == BCL_FIELD ? type->field_end - type->field_begin : type->method_end - type->method_begin;
        if (++depth > program->type_def_count || n > SIZE_MAX / sizeof(*members) - capacity)
            return XXEMUL_STATUS_LIMIT_REACHED;
        capacity += n;
        if (flags & REF_DECLARED_ONLY) { owner = NULL; break; }
        status = xxemul_dotnet_vm_base_type(vm, owner, &owner);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (owner) {
        /* The bases of the generic types in the table are not generic. */
        generic = xxemul_dotnet_library_find_generic(owner);
        if (generic && !(generic->flags & LIBRARY_MEMBERS)) generic = NULL;
        if (generic) capacity += generic->member_count;
        library = library_find(generic ? generic->parent ? generic->parent : "System.Object" : owner);
        /* An inherited private member stays out, but the class itself has it. */
        if (!library || !(library->flags & LIBRARY_MEMBERS) || (!depth && (flags & REF_NONPUBLIC)))
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the members of %s are unknown", owner);
        for (base = library; base; base = (flags & REF_DECLARED_ONLY) ? NULL : library_parent(base)) capacity += base->member_count;
        owner = xxemul_dotnet_vm_keep_name(vm, owner);
        if (!owner) return XXEMUL_STATUS_LIMIT_REACHED;
    }
    members = host_alloc(h, (capacity + 1) * sizeof(*members));
    if (!members) return XXEMUL_STATUS_LIMIT_REACHED;
    status = XXEMUL_STATUS_OK;
    for (i = 0, owner = reflected; i < depth && status == XXEMUL_STATUS_OK; ++i) {
        status = reflection_collect(h, vm, reflection_class(vm, owner), owner, inherited, requested, flags, kind, members, &count);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_base_type(vm, owner, &owner);
        inherited = 1;
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    if (generic) {
        size_t first = count;
        for (i = 0; i < generic->member_count; ++i) {
            const library_member *item = library_members + generic->member_begin + i;
            char pattern[1024];
            reflection_member member = {.name = item->name, .owner = owner, .library = item, .index = generic->member_begin + i, .setter = SIZE_MAX,
                                        .modifiers = item->flags & 0xfffu, .generic = (item->flags & LIBRARY_GENERIC) != 0};
            if (item->kind != (kind == BCL_FIELD ? 'F' : kind == BCL_METHOD ? 'M' : 'P') ||
                (inherited && !reflection_inherited(member.modifiers, flags, kind)) ||
                !reflection_matches(flags, member.name, requested) || !reflection_visible(flags, member.modifiers)) continue;
            snprintf(pattern, sizeof(pattern), "(%s)%s", item->parameters, item->result);
            member.signature = reflection_closed(vm, pattern, owner);
            member.type = reflection_closed(vm, item->result, owner);
            if (member.signature == pattern) member.signature = xxemul_dotnet_vm_keep_name(vm, pattern);
            if (!member.signature || !member.type) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
            reflection_add(vm, members, first, &count, &member, kind, requested != NULL);
        }
        inherited = 1;
    }
    if (generic && ((flags & REF_DECLARED_ONLY) || !generic->parent)) library = NULL;
    for (base = library; base; base = (flags & REF_DECLARED_ONLY) ? NULL : library_parent(base)) {
        size_t first = count;
        for (i = 0; i < base->member_count; ++i) {
            const library_member *item = library_members + base->member_begin + i;
            reflection_member member = {.name = item->name, .owner = base->name, .type = item->result, .library = item,
                                        .index = base->member_begin + i, .setter = SIZE_MAX, .modifiers = item->flags & 0xfffu,
                                        .generic = (item->flags & LIBRARY_GENERIC) != 0};
            if (item->kind != (kind == BCL_FIELD ? 'F' : kind == BCL_METHOD ? 'M' : 'P') ||
                (inherited && !reflection_inherited(member.modifiers, flags, kind)) ||
                !reflection_matches(flags, member.name, requested) || !reflection_visible(flags, member.modifiers)) continue;
            reflection_add(vm, members, first, &count, &member, kind, requested != NULL);
        }
        inherited = 1;
    }
    if (filter && status == XXEMUL_STATUS_OK) {
        status = reflection_filter_members(vm, filter, members, &count);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    if (all) requested = NULL;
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
        const bcl_kind record_kind = member->library ? BCL_FRAMEWORK_MEMBER : kind;
        bcl_object *record;
        /* The runtime keeps one object for each member, so programs compare the references. */
        for (record = h->objects; record; record = record->next)
            if (record->vm == vm && record->kind == record_kind && record->index == member->index && record->position == member->setter &&
                record->name && record->reflected_type && record->declaring_type && !record->bytes && record->module == module_for(h, program) &&
                !strcmp(record->reflected_type, reflected) && !strcmp(record->declaring_type, member->owner)) break;
        if (record) {
            if (requested) *out = object_value(record->reference);
            else status = xxemul_dotnet_vm_array_set(vm, array, i, object_value(record->reference));
            continue;
        }
        status = new_host_object(h, vm, class_name, record_kind, &record);
        if (status != XXEMUL_STATUS_OK) break;
        record->module = module_for(h, program);
        record->reflected_type = reflected;
        record->declaring_type = member->owner;
        record->index = member->index;
        record->position = member->setter;
        record->name = host_alloc(h, strlen(member->name) + (member->interface ? 0 : 4) - 3);
        if (!record->name) { status = XXEMUL_STATUS_LIMIT_REACHED; break; }
        reflection_property_name(member, record->name);
        if (requested) *out = object_value(record->reference);
        else status = xxemul_dotnet_vm_array_set(vm, array, i, object_value(record->reference));
    }
    if (!requested) {
        if (status == XXEMUL_STATUS_OK) *out = object_value(array);
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
done:
    host_free(h, members, (capacity + 1) * sizeof(*members));
    return status;
}

static xxemul_status reflection_property_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                              const bcl_object *property, const xxemul_dotnet_value *a,
                                              size_t count, xxemul_dotnet_value *out, const char **type_name)
{
    const char *name = m->name;
    if (count == 1 && !strcmp(name, "get_Name")) return text_result(vm, property->name, strlen(property->name), out);
    if (count == 1 && !strcmp(name, "get_PropertyType")) {
        const xxemul_dotnet_method *method;
        int getter = property->index != SIZE_MAX;
        xxemul_status status = xxemul_dotnet_vm_member_method(vm, property->declaring_type,
                                                              getter ? property->index : property->position, &method);
        if (status == XXEMUL_STATUS_OK)
            *type_name = getter ? method->signature.return_type.name :
                                  method->signature.parameters[method->signature.parameter_count - 1].name;
        return status;
    }
    if (count == 1 && (!strcmp(name, "get_CanRead") || !strcmp(name, "get_CanWrite"))) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, (name[7] == 'R' ? property->index : property->position) != SIZE_MAX);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "GetValue") && (count == 2 || (count == 3 && !a[2].bits))) {
        if (property->index == SIZE_MAX)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Property Get method was not found.", NULL);
        return reflection_invoke(h, vm, property->declaring_type, property->index, a[1], object_value(0), NULL, out);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* The constants of the numbers: the compiler leaves no field access. */
static int reflection_literal(xxemul_dotnet_vm *vm, const char *owner, const char *name, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_class *enumeration = xxemul_dotnet_library_enum(owner);
    uint8_t kind = xxemul_dotnet_primitive_type(owner);
    int largest = !strcmp(name, "MaxValue");
    unsigned width;
    uint64_t sign;
    size_t i;
    if (enumeration) {
        for (i = 0; i < enumeration->enum_member_count && strcmp(enumeration->enum_members[i].name, name); ++i) {}
        if (i == enumeration->enum_member_count) return 0;
        *out = everyday_integer(enumeration->enum_kind, enumeration->enum_members[i].bits);
        return 1;
    }
    if (kind == 12 || kind == 13) {
        double number = largest || !strcmp(name, "MinValue") ? kind == 12 ? 3.40282346638528859e+38 : 1.7976931348623157e+308 :
                        !strcmp(name, "Epsilon") ? kind == 12 ? 1.40129846432481707e-45 : 4.9406564584124654e-324 :
                        !strcmp(name, "PositiveInfinity") || !strcmp(name, "NegativeInfinity") ? HUGE_VAL : 0.0;
        if (number == 0.0) return 0;
        *out = everyday_float(!strncmp(name, "Min", 3) || !strncmp(name, "Neg", 3) ? -number : number);
        return 1;
    }
    if (kind < 3 || kind > 11 || (!largest && strcmp(name, "MinValue"))) return 0;
    if (kind == 3) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, largest ? 0xffff : 0);
        return 1;
    }
    width = primitive_integer_width(kind, vm);
    sign = UINT64_C(1) << (width - 1);
    *out = everyday_integer(kind, primitive_integer_signed(kind) ? largest ? sign - 1 : sign : largest ? sign | (sign - 1) : 0);
    return 1;
}

/* The value of a field or of a property of a library class. */
static xxemul_status reflection_library_value(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *record,
                                              const library_member *member, xxemul_dotnet_value target, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *owner = record->declaring_type, *type;
    xxemul_dotnet_value result = {0};
    xxemul_status status;
    char name[256], signature[512];
    int handled = 0, is_static = (member->flags & 0x10) != 0;
    size_t i;
    if (strchr(member->result, '!') || *member->parameters) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!is_static && !reflection_target(vm, target, owner)) {
        if (member->kind == 'F') return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.TargetException", target.bits ?
            "Object does not match target type." : "Non-static method requires a target.", NULL);
    }
    if (member->kind == 'F') {
        xxemul_dotnet_field_info field = {.type_name = owner, .name = member->name, .signature = member->result, .assembly_name = "mscorlib"};
        if (!is_static) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (reflection_literal(vm, owner, member->name, &result)) return reflection_box(vm, member->result, result, out);
        status = field_callback(h, vm, &field, 0, &result, &handled);
        if (status == XXEMUL_STATUS_OK && !handled) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return status == XXEMUL_STATUS_OK ? reflection_box(vm, member->result, result, out) : status;
    }
    if (!(member->flags & LIBRARY_READABLE))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Property Get method was not found.", NULL);
    snprintf(name, sizeof(name), "get_%s", member->name);
    snprintf(signature, sizeof(signature), "()%s", member->result);
    if (!is_static && !strcmp(name, "get_Message")) {
        status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_MESSAGE, &target, 1, &result, &handled);
        if (status != XXEMUL_STATUS_OK) return reflection_wrap(vm, status);
    } else if (!is_static) {
        /* Another override of the program would have to run instead. */
        for (type = xxemul_dotnet_vm_object_type(vm, (uint32_t)target.bits); type;) {
            const xxemul_dotnet_class *local = reflection_class(vm, type);
            if (!local) break;
            for (i = 0; i < program->method_def_count; ++i)
                if (program->methods[i].owner_token == local->token && !strcmp(program->methods[i].info.name, name))
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (xxemul_dotnet_vm_base_type(vm, type, &type) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    /* The managed library can have the accessor. */
    if (!handled && program->library_method_begin) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!handled) {
        xxemul_dotnet_method_info info = {.assembly_name = "mscorlib", .type_name = owner, .name = name, .signature = signature,
                                          .selector = name, .has_this = !is_static};
        status = bcl_dispatch(h, vm, &info, &target, !is_static, &result);
        if (status != XXEMUL_STATUS_OK) return reflection_wrap(vm, status);
    }
    return reflection_box(vm, member->result, result, out);
}

/* The name of a type in the text of a member: a primitive or nested type
 * without its namespace, as MemberInfo.ToString of .NET Framework. */
static void reflection_type_text(custom_output *out, const char *name)
{
    size_t length = strlen(name), root = length, at;
    int by_reference = length && name[length - 1] == '&';
    char *text;
    if (by_reference) root = --length;
    while (root && (name[root - 1] == ']' || name[root - 1] == '[' || name[root - 1] == ',' || name[root - 1] == '*')) --root;
    text = malloc(length + 1);
    if (!text) {
        out->status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return;
    }
    memcpy(text, name, length);
    text[root] = 0;
    if ((xxemul_dotnet_primitive_type(text) && strcmp(text, "System.String") && strcmp(text, "System.Object")) ||
        !strcmp(text, "System.Void") || !strcmp(text, "System.IntPtr") || !strcmp(text, "System.UIntPtr"))
        custom_append(out, name + 7, length - 7);
    else {
        size_t end = strcspn(text, "<"), plus = 0;
        for (at = 0; at < end; ++at) if (text[at] == '+') plus = at + 1;
        if (plus) {
            custom_append(out, name + plus, end - plus);
            custom_append(out, name + root, length - root);
        } else {
            memcpy(text, name, length);
            text[length] = 0;
            closed_type_brackets(text, length);
            custom_append(out, text, length);
        }
    }
    free(text);
    if (by_reference) custom_append(out, " ByRef", 6);
}

static xxemul_status bcl_member_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *record, char **text, size_t *size)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const library_member *library = record->kind == BCL_FRAMEWORK_MEMBER ? library_members + record->index : NULL;
    const char *name = library ? library->name : record->name;
    custom_output out = {.host = h};
    char kind = library ? library->kind : record->kind == BCL_METHOD ? 'M' : record->kind == BCL_PROPERTY ? 'P' : 'F';
    if (library) {
        const char *at = library->parameters;
        const char *result = reflection_closed(vm, library->result, record->declaring_type);
        at = reflection_closed(vm, at, record->declaring_type);
        if (!at || !result) return XXEMUL_STATUS_LIMIT_REACHED;
        if ((library->flags & 0x1000) || strchr(result, '!') || strchr(at, '!')) goto generic;
        if (kind == 'C') kind = 'M';
        reflection_type_text(&out, result);
        custom_append(&out, " ", 1);
        custom_append(&out, name, strlen(name));
        if (kind == 'M' || *at) custom_append(&out, kind == 'M' ? "(" : " [", kind == 'M' ? 1 : 2);
        while (*at) {
            /* A comma can also separate type arguments or array dimensions. */
            size_t length = 0, depth = 0;
            char *part;
            for (; at[length] && (depth || at[length] != ','); ++length) {
                if (at[length] == '<' || at[length] == '[') ++depth;
                if (at[length] == '>' || at[length] == ']') --depth;
            }
            part = host_string(h, at, length);
            if (!part) { out.status = XXEMUL_STATUS_LIMIT_REACHED; break; }
            reflection_type_text(&out, part);
            host_free(h, part, length + 1);
            at += length;
            if (*at) {
                ++at;
                custom_append(&out, ", ", 2);
            }
        }
        if (kind == 'M' || *library->parameters) custom_append(&out, kind == 'M' ? ")" : "]", 1);
    } else if (kind == 'F') {
        xxemul_dotnet_type type;
        xxemul_status status = xxemul_dotnet_vm_member_type(vm, record->declaring_type, &program->fields[record->index].type, &type);
        if (status != XXEMUL_STATUS_OK) return status;
        reflection_type_text(&out, type.name);
        custom_append(&out, " ", 1);
        custom_append(&out, name, strlen(name));
    } else {
        const xxemul_dotnet_method *method;
        const xxemul_dotnet_signature *signature;
        int setter = kind == 'P' && record->index == SIZE_MAX;
        if (kind == 'M' && program->methods[record->index].signature.generic) {
            xxemul_status status = reflection_method_text(vm, record, &out);
            return status == XXEMUL_STATUS_OK ? custom_finish(&out, text, size) : status;
        }
        size_t index = setter ? record->position : record->index, count, i;
        const char *owner = record->declaring_type ? record->declaring_type : program->methods[index].info.type_name;
        xxemul_status status = xxemul_dotnet_vm_member_method(vm, owner, index, &method);
        if (status != XXEMUL_STATUS_OK) return status;
        signature = &method->signature;
        if (signature->generic) goto generic;
        count = signature->parameter_count - (setter ? 1 : 0);
        reflection_type_text(&out, setter ? signature->parameters[count].name : signature->return_type.name);
        custom_append(&out, " ", 1);
        if (!name) name = method->info.name;
        custom_append(&out, name, strlen(name));
        if (kind == 'M' || count) custom_append(&out, kind == 'M' ? "(" : " [", kind == 'M' ? 1 : 2);
        for (i = 0; i < count; ++i) {
            if (i) custom_append(&out, ", ", 2);
            reflection_type_text(&out, signature->parameters[i].name);
        }
        if (kind == 'M' || count) custom_append(&out, kind == 'M' ? ")" : "]", 1);
    }
    return custom_finish(&out, text, size);
generic:
    return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ToString on the generic member %s is unsupported", name);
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
    const char *current = NULL;
    size_t index = 0;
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
        index = record->index == SIZE_MAX ? record->position : record->index;
    current = record->kind == BCL_TYPE ? record->name : record->declaring_type;
    if (!current && record->kind == BCL_METHOD) current = program->methods[index].info.type_name;
    matches = owner ? host_alloc(h, program->local_attribute_count * sizeof(*matches)) : NULL;
    if (owner && !matches) return XXEMUL_STATUS_LIMIT_REACHED;
    while (owner) {
        size_t first = count;
        if (++depth > program->type_def_count) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
        for (i = 0; i < program->local_attribute_count; ++i) {
            const xxemul_dotnet_local_attribute *attribute = program->local_attributes + i;
            size_t constructor = (attribute->constructor & 0xffffffu) - 1u;
            const xxemul_dotnet_method *ctor;
            if (attribute->owner != owner || constructor >= program->method_def_count) continue;
            ctor = program->methods + constructor;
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
        if (!inherit || !current) break;
        if (declaring_type) {
            if (xxemul_dotnet_vm_base_type(vm, current, &current) != XXEMUL_STATUS_OK) break;
            declaring_type = current ? reflection_class(vm, current) : NULL;
            owner = declaring_type ? declaring_type->token : 0;
        } else if (record->kind == BCL_METHOD || record->kind == BCL_PROPERTY) {
            if (!reflection_overridden(vm, &current, &index)) break;
            owner = record->kind == BCL_PROPERTY ? program->methods[index].property_token : program->methods[index].info.token;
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

/* An object that has the field. */
static xxemul_status reflection_field_target(xxemul_dotnet_vm *vm, const bcl_object *record, xxemul_dotnet_value target)
{
    char text[1024];
    if (reflection_target(vm, target, record->declaring_type)) return XXEMUL_STATUS_OK;
    if (!target.bits)
        return xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.TargetException", "Non-static field requires a target.", NULL);
    snprintf(text, sizeof(text), "Field '%s' defined on type '%s' is not a field on the target object which is of type '%s'.",
             record->name, record->declaring_type, xxemul_dotnet_vm_object_type(vm, (uint32_t)target.bits));
    closed_type_brackets(text, strlen(text));
    return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", text, NULL);
}

static xxemul_status reflection_lookup(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      const char *type, const xxemul_dotnet_method_info *m,
                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *sig = &((const xxemul_dotnet_method *)m)->signature;
    unsigned flags = REF_PUBLIC | REF_STATIC | REF_INSTANCE;
    const char *selected = NULL, *types[16];
    reflection_filter filter = {.types = types};
    size_t i;
    int single = !strcmp(m->name, "GetField") || !strcmp(m->name, "GetMethod") || !strcmp(m->name, "GetProperty");
    if (!single && strcmp(m->name, "GetFields") && strcmp(m->name, "GetMethods") && strcmp(m->name, "GetProperties"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 1u + single; i < count; ++i) {
        const char *parameter = sig->parameters[i - 1].name;
        if (!strcmp(parameter, "System.Reflection.BindingFlags")) flags = (unsigned)a[i].bits;
        else if (!strcmp(parameter, "System.Type")) {
            const bcl_object *result = lookup(h, vm, (uint32_t)a[i].bits);
            if (!a[i].bits) continue;
            if (!result || result->kind != BCL_TYPE || !result->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            filter.result = result->name;
        } else if (!strcmp(parameter, "System.Type[]")) {
            size_t j;
            if (!a[i].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "types");
            if (xxemul_dotnet_vm_array_length(vm, (uint32_t)a[i].bits, &filter.count) != XXEMUL_STATUS_OK ||
                filter.count > sizeof(types) / sizeof(*types)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            for (j = 0; j < filter.count; ++j) {
                xxemul_dotnet_value item;
                const bcl_object *argument;
                xxemul_status status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[i].bits, j, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                if (!item.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "types");
                argument = lookup(h, vm, (uint32_t)item.bits);
                if (!argument || argument->kind != BCL_TYPE || !argument->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                types[j] = argument->name;
            }
            filter.has_types = 1;
        } else if (a[i].bits) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* A binder or modifiers. */
    }
    if (single) {
        size_t length;
        if (strcmp(sig->parameters[0].name, "System.String")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        selected = get_string(vm, a[1], &length);
        if (!selected) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.",
                                                            !strcmp(m->name, "GetField") ? NULL : "name");
        if (memchr(selected, 0, length)) { *out = object_value(0); return XXEMUL_STATUS_OK; }
    }
    return reflection_members(h, vm, type, selected, flags,
                              m->name[3] == 'F' ? BCL_FIELD : m->name[3] == 'P' ? BCL_PROPERTY : BCL_METHOD,
                              filter.has_types || filter.result ? &filter : NULL, 0, out);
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
            equal = left && right && left->kind == right->kind && left->index == right->index &&
                    (left->kind != BCL_PROPERTY || left->position == right->position) &&
                    left->module == right->module && left->reflected_type && right->reflected_type &&
                    !strcmp(left->reflected_type, right->reflected_type) && !strcmp(left->declaring_type, right->declaring_type);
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
        const library_member *base = library_members + record->index;
        if (!strcmp(name, "GetValue") && base->kind != 'M' && (count == 2 || (count == 3 && !a[2].bits)))
            return reflection_library_value(h, vm, record, base, a[1], out);
        if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(name, "get_Name")) return text_result(vm, base->name, strlen(base->name), out);
        if (!strcmp(name, "get_DeclaringType"))
            return bcl_type_object(h, vm, record->declaring_type, out);
        if (!strcmp(name, "get_ReflectedType"))
            return bcl_type_object(h, vm, record->reflected_type, out);
        if (!strcmp(name, "get_PropertyType") || !strcmp(name, "get_ReturnType") || !strcmp(name, "get_FieldType"))
        {
            const char *result = reflection_closed(vm, base->result, record->declaring_type);
            return !result || strchr(result, '!') ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : bcl_type_object(h, vm, result, out);
        }
        if (base->kind == 'P' && (!strcmp(name, "get_CanRead") || !strcmp(name, "get_CanWrite"))) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, (base->flags & (name[7] == 'R' ? LIBRARY_READABLE : LIBRARY_WRITABLE)) != 0);
            return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (count == 1 && record->reflected_type && (!strcmp(name, "get_DeclaringType") || !strcmp(name, "get_ReflectedType")))
        return bcl_type_object(h, vm, name[4] == 'D' ? record->declaring_type : record->reflected_type, out);
    if (record->kind == BCL_FIELD || record->kind == BCL_METHOD) {
        if (count == 1 && !strcmp(name, "get_Name") && record->name)
            return text_result(vm, record->name, strlen(record->name), out);
        if (record->kind == BCL_FIELD) {
            const xxemul_dotnet_field *field = program->fields + record->index;
            if (count == 1 && !strcmp(name, "get_FieldType")) {
                xxemul_dotnet_type type;
                xxemul_status status = xxemul_dotnet_vm_member_type(vm, record->declaring_type, &field->type, &type);
                return status == XXEMUL_STATUS_OK ? bcl_type_object(h, vm, type.name, out) : status;
            }
            if (count == 2 && !strcmp(name, "GetValue")) {
                xxemul_dotnet_value result = {0};
                xxemul_status status;
                if (!(field->flags & 0x10) && (status = reflection_field_target(vm, record, a[1])) != XXEMUL_STATUS_OK) return status;
                xxemul_dotnet_type type;
                status = xxemul_dotnet_vm_member_type(vm, record->declaring_type, &field->type, &type);
                if (status == XXEMUL_STATUS_OK)
                    status = xxemul_dotnet_vm_read_field_of(vm, record->declaring_type, record->index, a[1], &result);
                return status == XXEMUL_STATUS_OK ? reflection_box(vm, type.name, result, out) : status;
            }
        } else if (count == 1 && !strcmp(name, "get_ReturnType") && record->declaring_type) {
            const xxemul_dotnet_method *method;
            xxemul_status status = xxemul_dotnet_vm_member_method(vm, record->declaring_type, record->index, &method);
            if (status != XXEMUL_STATUS_OK) return status;
            if (method->signature.generic) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return bcl_type_object(h, vm, method->signature.return_type.name, out);
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (record->kind == BCL_PROPERTY) {
        const char *property_type = NULL;
        xxemul_status status = reflection_property_call(h, vm, m, record, a, count, out, &property_type);
        return status == XXEMUL_STATUS_OK && property_type ? bcl_type_object(h, vm, property_type, out) : status;
    }
    if (record->kind != BCL_TYPE || !record->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    definition = reflection_class(vm, record->name);
    if (count == 1 && !strcmp(name, "get_BaseType") && (definition || library_find(record->name))) {
        const char *base = NULL;
        if (definition) {
            xxemul_status status = xxemul_dotnet_vm_base_type(vm, record->name, &base);
            if (status != XXEMUL_STATUS_OK) return status;
        } else {
            const library_type *type = library_find(record->name), *parent = library_parent(type);
            if (type->parent == -2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (parent) base = parent->name;
        }
        if (base) return bcl_type_object(h, vm, base, out);
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "IsAssignableFrom")) {
        const bcl_object *other = lookup(h, vm, (uint32_t)a[1].bits);
        int assignable;
        if (a[1].bits && (!other || other->kind != BCL_TYPE)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        assignable = other ? xxemul_dotnet_vm_type_is(vm, other->name, record->name) : 0;
        if (other && assignable != 1) {
            /* A variable of type int? takes an int. */
            const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, record->name);
            if (closed && collection_nullable(closed) && !strcmp(closed->arguments->name, other->name)) assignable = 1;
        }
        if (assignable < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)assignable);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "get_Assembly") && definition)
        return assembly_object(h, vm, module_for(h, program), out);
    /* The name in a Type object outlives this record's members. */
    {
        const library_type *library = definition ? NULL : library_find(record->name);
        const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, record->name);
        const char *type = library ? library->name : closed ? closed->name : definition ? definition->name : NULL;
        return type ? reflection_lookup(h, vm, type, m, a, count, out) : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}
