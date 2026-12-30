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

enum { REF_IGNORE_CASE = 1, REF_INSTANCE = 4, REF_STATIC = 8, REF_PUBLIC = 16, REF_NONPUBLIC = 32 };

static int reflection_visible(unsigned flags, unsigned modifiers)
{
    return (flags & ((modifiers & 0x10) ? REF_STATIC : REF_INSTANCE)) &&
           (flags & ((modifiers & 7) == 6 ? REF_PUBLIC : REF_NONPUBLIC));
}

/* RuntimeType lowercases the lookup key using invariant casing, then compares
 * it to the metadata name with OrdinalIgnoreCase. */
static int reflection_scalar_matches(uint32_t declared, uint32_t requested)
{
    uint32_t a, b;
    if ((declared | requested) < 128) return everyday_upper((uint16_t)declared) == everyday_upper((uint16_t)requested);
    requested = xx_string_scalar_to_lower(requested);
    if (declared == requested) return 1;
    /* Ordinal casing keeps dotless i and long s distinct from ASCII I and S. */
    if ((declared < 128) != (requested < 128)) return 0;
    if (xx_string_scalar_upper_single(declared, &a)) return xx_string_scalar_upper_single(requested, &b) && a == b;
    /* Never expand a character into a sequence. Greek letters with iota
     * subscript and their titlecase forms expand but share a lowercase. */
    return !xx_string_scalar_upper_single(requested, &b) && xx_string_scalar_to_lower(declared) == requested;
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
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)parameters.bits, i, &item);
        if (status != XXEMUL_STATUS_OK) goto done;
        if (type->element_type == 16) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            goto done;
        }
        *arg = xxemul_dotnet_vm_default_value(vm, type);
        if (!item.bits) continue;
        if (!reflection_target(vm, item, type->name)) {
            status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            goto done;
        }
        if (arg->kind == XXEMUL_DOTNET_VALUE_OBJECT) *arg = item;
        else {
            status = xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, arg);
            if (status != XXEMUL_STATUS_OK) goto done;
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
    if (arguments) host_free(h, arguments, (n + offset) * sizeof(*arguments));
    return status;
}

static xxemul_status reflection_members(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                        const xxemul_dotnet_class *definition, const char *requested, unsigned flags,
                                        int fields, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *class_name = fields ? "System.Reflection.FieldInfo" : "System.Reflection.MethodInfo";
    size_t limit = fields ? program->field_count : program->method_def_count;
    size_t i, count = 0, selected = 0, at = 0;
    xxemul_dotnet_root root;
    uint32_t array = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    int pass;
    if (!definition || definition->is_generic) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* Resolve ambiguity before allocating a handle, and count the
     * matches before allocating a caller-visible array. */
    for (pass = 0; pass < 2; ++pass) {
        for (i = pass && requested ? selected : 0; i < limit; ++i) {
            const char *name;
            bcl_object *record;
            if (fields) {
                const xxemul_dotnet_field *field = program->fields + i;
                if (field->owner_token != definition->token || !reflection_visible(flags, field->flags)) continue;
                name = field->name;
            } else {
                const xxemul_dotnet_method *method = program->methods + i;
                if (method->owner_token != definition->token || !reflection_visible(flags, method->info.flags)) continue;
                name = method->info.name;
                if (!strcmp(name, ".ctor") || !strcmp(name, ".cctor")) continue;
            }
            if (!reflection_matches(flags, name, requested)) continue;
            if (!pass) {
                selected = i;
                ++count;
                continue;
            }
            status = new_host_object(h, vm, class_name, fields ? BCL_FIELD : BCL_METHOD, &record);
            if (status != XXEMUL_STATUS_OK) break;
            record->module = module_for(h, program);
            record->index = i;
            record->name = host_string(h, name, strlen(name));
            if (!record->name) { status = XXEMUL_STATUS_LIMIT_REACHED; break; }
            if (requested) {
                *out = object_value(record->reference);
                return XXEMUL_STATUS_OK;
            }
            status = xxemul_dotnet_vm_array_set(vm, array, at++, object_value(record->reference));
            if (status != XXEMUL_STATUS_OK) break;
        }
        if (!pass) {
            if (requested) {
                if (count > 1) return xxemul_dotnet_vm_raise_type(vm, "System.Reflection.AmbiguousMatchException");
                if (!count) { *out = object_value(0); return XXEMUL_STATUS_OK; }
                limit = selected + 1;
            } else {
                status = xxemul_dotnet_vm_new_array(vm, class_name, count, &array);
                if (status != XXEMUL_STATUS_OK) return status;
                xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
            }
        }
    }
    if (!requested) {
        if (status == XXEMUL_STATUS_OK) *out = object_value(array);
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
    return status;
}

typedef struct reflection_property {
    const char *name;
    size_t getter, setter;
    unsigned modifiers;
    int visible;
} reflection_property;

static xxemul_status reflection_new_property(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                              const reflection_property *property, xxemul_dotnet_value *out)
{
    bcl_object *record;
    xxemul_status status = new_host_object(h, vm, "System.Reflection.PropertyInfo", BCL_PROPERTY, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->index = property->getter;
    record->position = property->setter;
    record->name = host_string(h, property->name, strlen(property->name));
    if (!record->name) return XXEMUL_STATUS_LIMIT_REACHED;
    *out = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status reflection_properties(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                           const xxemul_dotnet_class *definition, const char *selected, unsigned flags,
                                           xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    reflection_property properties[128];
    size_t i, j, count = 0, visible = 0;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    if (!definition || definition->is_generic) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* Simple C# properties are identified by their special-name accessors.
     * Indexers and nonstandard property accessor signatures stop explicitly. */
    for (i = 0; i < program->method_def_count; ++i) {
        const xxemul_dotnet_method *method = program->methods + i;
        const char *name = method->info.name;
        int getter = !strncmp(name, "get_", 4), setter = !strncmp(name, "set_", 4);
        if (method->owner_token != definition->token || !(method->info.flags & 0x800) || !(getter || setter)) continue;
        if (method->signature.parameter_count != (getter ? 0u : 1u)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        name += 4;
        for (j = 0; j < count; ++j) if (!strcmp(properties[j].name, name)) break;
        if (j == count) {
            if (count == sizeof(properties) / sizeof(*properties)) return XXEMUL_STATUS_LIMIT_REACHED;
            properties[count++] = (reflection_property){name, SIZE_MAX, SIZE_MAX, method->info.flags, 0};
        }
        if (getter) properties[j].getter = i;
        else properties[j].setter = i;
        if ((method->info.flags & 7) == 6) properties[j].modifiers = method->info.flags;
    }
    for (i = 0; i < count; ++i) {
        properties[i].visible = reflection_visible(flags, properties[i].modifiers);
        visible += properties[i].visible;
    }
    if (selected) {
        const reflection_property *match = NULL;
        for (i = 0; i < count; ++i) {
            if (!properties[i].visible || !reflection_matches(flags, properties[i].name, selected)) continue;
            if (match) return xxemul_dotnet_vm_raise_type(vm, "System.Reflection.AmbiguousMatchException");
            match = properties + i;
        }
        if (match) return reflection_new_property(h, vm, match, out);
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_new_array(vm, "System.Reflection.PropertyInfo", visible, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (i = 0, j = 0; status == XXEMUL_STATUS_OK && i < count; ++i) {
        if (properties[i].visible) {
            xxemul_dotnet_value property;
            status = reflection_new_property(h, vm, properties + i, &property);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, j++, property);
        }
    }
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static xxemul_status reflection_property_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                              const bcl_object *property, const xxemul_dotnet_value *a,
                                              size_t count, xxemul_dotnet_value *out, const char **type_name)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *name = m->name;
    const xxemul_dotnet_method *accessor = program->methods + (property->index == SIZE_MAX ? property->position : property->index);
    if (count == 1 && !strcmp(name, "get_Name")) return text_result(vm, property->name, strlen(property->name), out);
    if (count == 1 && !strcmp(name, "get_PropertyType")) {
        *type_name = property->index == SIZE_MAX ? accessor->signature.parameters[0].name : accessor->signature.return_type.name;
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
                                          size_t index, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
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

static xxemul_status reflection_attributes(xxemul_dotnet_vm *vm, uint32_t owner,
                                           const char *type, int defined, int single, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t i, count = 0, match = 0;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    if (!owner || !reflection_local_type(program, type)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < program->local_attribute_count; ++i) {
        const xxemul_dotnet_local_attribute *attribute = program->local_attributes + i;
        size_t method = (attribute->constructor & 0xffffffu) - 1u;
        if (attribute->owner == owner && method < program->method_def_count &&
            xxemul_dotnet_vm_type_is(vm, program->methods[method].info.type_name, type) == 1) { match = i; ++count; }
    }
    if (single) {
        if (count > 1) return xxemul_dotnet_vm_raise_type(vm, "System.Reflection.AmbiguousMatchException");
        if (!count) { *out = object_value(0); return XXEMUL_STATUS_OK; }
        return reflection_attribute(vm, program->local_attributes + match,
                                    (program->local_attributes[match].constructor & 0xffffffu) - 1u, out);
    }
    if (defined) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, count != 0);
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_new_array(vm, type, count, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (i = 0, count = 0; status == XXEMUL_STATUS_OK && i < program->local_attribute_count; ++i) {
        const xxemul_dotnet_local_attribute *attribute = program->local_attributes + i;
        size_t method = (attribute->constructor & 0xffffffu) - 1u;
        if (attribute->owner == owner && method < program->method_def_count &&
            xxemul_dotnet_vm_type_is(vm, program->methods[method].info.type_name, type) == 1) {
            xxemul_dotnet_value instance;
            status = reflection_attribute(vm, attribute, method, &instance);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, count++, instance);
        }
    }
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    xxemul_dotnet_vm_pop_root(vm, &root);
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
    if (m->name[3] == 'P') return reflection_properties(h, vm, definition, selected, flags, out);
    return reflection_members(h, vm, definition, selected, flags, m->name[3] == 'F', out);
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
            uint32_t left = reflection_token(program, lookup(h, vm, (uint32_t)a[0].bits));
            uint32_t right = reflection_token(program, lookup(h, vm, (uint32_t)a[1].bits));
            equal = left && left == right;
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)(equal != !strcmp(name, "op_Inequality")));
        return XXEMUL_STATUS_OK;
    }
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if ((count == 3 && m->has_this && (!strcmp(name, "GetCustomAttributes") || !strcmp(name, "IsDefined")) && !a[2].bits) ||
        ((count == 2 || (count == 3 && !a[2].bits)) && !m->has_this && !strcmp(m->type_name, "System.Attribute") &&
         !strcmp(name, "GetCustomAttribute"))) {
        const bcl_object *attribute = lookup(h, vm, (uint32_t)a[1].bits);
        if (!a[0].bits || !a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (!attribute || attribute->kind != BCL_TYPE || !attribute->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return reflection_attributes(vm, reflection_token(program, record), attribute->name,
                                     !strcmp(name, "IsDefined"), !m->has_this, out);
    }
    if (!record || !m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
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
