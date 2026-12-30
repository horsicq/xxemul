/* SPDX-License-Identifier: MIT */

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

typedef struct reflection_property {
    const char *name;
    size_t getter, setter;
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
                                           const xxemul_dotnet_class *definition, const char *selected,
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
            properties[count++] = (reflection_property){name, SIZE_MAX, SIZE_MAX, 0};
        }
        if (getter) properties[j].getter = i;
        else properties[j].setter = i;
        if (!properties[j].visible && (method->info.flags & 7) == 6) {
            properties[j].visible = 1;
            ++visible;
        }
    }
    if (selected) {
        for (i = 0; i < count; ++i)
            if (properties[i].visible && !strcmp(properties[i].name, selected)) return reflection_new_property(h, vm, properties + i, out);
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

static xxemul_status reflection_property_call(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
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
        xxemul_status status;
        xxemul_dotnet_value result;
        uint32_t boxed;
        if (property->index == SIZE_MAX)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Property Get method was not found.", NULL);
        if (accessor->signature.has_this && !a[1].bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.TargetException", "Non-static method requires a target.", NULL);
        status = xxemul_dotnet_vm_invoke_member(vm, property->index, a + 1, accessor->signature.has_this, &result);
        if (status != XXEMUL_STATUS_OK) return status;
        if (result.kind == XXEMUL_DOTNET_VALUE_OBJECT) *out = result;
        else {
            xxemul_dotnet_root root;
            xxemul_dotnet_vm_push_root(vm, &root, result);
            status = xxemul_dotnet_vm_box(vm, accessor->signature.return_type.name, result, &boxed);
            xxemul_dotnet_vm_pop_root(vm, &root);
            if (status == XXEMUL_STATUS_OK) *out = object_value(boxed);
        }
        return status;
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

static xxemul_status reflection_attributes(xxemul_dotnet_vm *vm, const xxemul_dotnet_class *definition,
                                           const char *type, int defined, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t i, count = 0;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    if (!definition || !reflection_local_type(program, type)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < program->local_attribute_count; ++i) {
        const xxemul_dotnet_local_attribute *attribute = program->local_attributes + i;
        size_t method = (attribute->constructor & 0xffffffu) - 1u;
        if (attribute->owner == definition->token && method < program->method_def_count &&
            xxemul_dotnet_vm_type_is(vm, program->methods[method].info.type_name, type) == 1) ++count;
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
        if (attribute->owner == definition->token && method < program->method_def_count &&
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
    if (!count || !m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if (!record) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->kind == BCL_PROPERTY) {
        const char *property_type = NULL;
        xxemul_status status = reflection_property_call(vm, m, record, a, count, out, &property_type);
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
    if (count == 1 && !strcmp(name, "GetProperties")) return reflection_properties(h, vm, definition, NULL, out);
    if (count == 2 && !strcmp(name, "GetProperty") && !strcmp(m->signature, "(System.String)System.Reflection.PropertyInfo")) {
        const char *selected = get_string(vm, a[1], NULL);
        if (!selected) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "name");
        return reflection_properties(h, vm, definition, selected, out);
    }
    if (count == 3 && (!strcmp(name, "GetCustomAttributes") || !strcmp(name, "IsDefined")) && !a[2].bits) {
        const bcl_object *attribute = lookup(h, vm, (uint32_t)a[1].bits);
        if (!attribute || attribute->kind != BCL_TYPE || !attribute->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return reflection_attributes(vm, definition, attribute->name, !strcmp(name, "IsDefined"), out);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
