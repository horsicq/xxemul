/* SPDX-License-Identifier: MIT */

/* Calls through reflection: methods, constructors, fields, properties and
 * delegates, the parameters of a method, and the questions about a type. */

/* Mark a name for the life of the VM. */
static const char *reflection_closed(xxemul_dotnet_vm *vm, const char *pattern, const char *owner)
{
    char *closed;
    const char *kept;
    if (!strchr(pattern, '!') || !strchr(owner, '<')) return pattern;
    closed = xxemul_dotnet_library_close(pattern, owner);
    kept = closed ? xxemul_dotnet_vm_keep_name(vm, closed) : NULL;
    free(closed);
    return kept;
}

/* Split "A,B<C,D>" into types. */
static int reflection_types(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *text, xxemul_dotnet_type **types, size_t *count)
{
    size_t i;
    *count = dynamic_item_count(text);
    *types = dynamic_keep(arena, (*count + 1) * sizeof(**types));
    for (i = 0; *types && i < *count; ++i) {
        size_t size = dynamic_item_length(text);
        const char *item = dynamic_text(arena, text, size);
        if (!item || !dynamic_type_named(vm, arena, item, *types + i)) return 0;
        text += size + 1;
    }
    return *types != NULL;
}

/* The method behind a record, with the type arguments of MakeGenericMethod. */
static xxemul_status reflection_method(xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *record, const xxemul_dotnet_method **method)
{
    xxemul_dotnet_type *types;
    size_t count;
    xxemul_status status;
    if (!record->bytes) return xxemul_dotnet_vm_member_method(vm, record->declaring_type, record->index, method);
    if (!reflection_types(vm, arena, (const char *)record->bytes, &types, &count)) return XXEMUL_STATUS_LIMIT_REACHED;
    status = xxemul_dotnet_vm_generic_method(vm, record->declaring_type, record->index, types, count, method);
    return status == XXEMUL_STATUS_OK && !*method ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : status;
}

/* The one object for a method or a constructor. types are the arguments of MakeGenericMethod. */
static xxemul_status reflection_method_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *declaring, const char *reflected,
                                              size_t index, const char *types, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *name = program->methods[index].info.name;
    bcl_object *record;
    xxemul_status status;
    for (record = h->objects; record; record = record->next)
        if (record->vm == vm && record->kind == BCL_METHOD && record->index == index && record->reflected_type && record->name &&
            record->module == module_for(h, program) && !strcmp(record->reflected_type, reflected) &&
            !strcmp(record->declaring_type, declaring) && !record->bytes == !types && (!types || !strcmp((const char *)record->bytes, types))) {
            *out = object_value(record->reference);
            return XXEMUL_STATUS_OK;
        }
    status = new_host_object(h, vm, *name == '.' ? "System.Reflection.ConstructorInfo" : "System.Reflection.MethodInfo", BCL_METHOD, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->module = module_for(h, program);
    record->reflected_type = xxemul_dotnet_vm_keep_name(vm, reflected);
    record->declaring_type = xxemul_dotnet_vm_keep_name(vm, declaring);
    record->index = index;
    record->position = SIZE_MAX;
    record->name = host_string(h, name, strlen(name));
    if (!record->name || !record->reflected_type || !record->declaring_type) return XXEMUL_STATUS_LIMIT_REACHED;
    if (types) {
        status = buffer_reserve(h, record, strlen(types) + 1);
        if (status != XXEMUL_STATUS_OK) return status;
        memcpy(record->bytes, types, strlen(types) + 1);
        record->length = strlen(types) + 1;
    }
    *out = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

/* Convert a boxed argument to the type of a parameter or a field. */
static xxemul_status reflection_convert(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value item, xxemul_dotnet_value *arg)
{
    const char *name;
    uint8_t from = 0, to = 0;
    xxemul_status status;
    *arg = xxemul_dotnet_vm_default_value(vm, type);
    if (!item.bits) return XXEMUL_STATUS_OK;
    name = xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits);
    if (collection_nullable(type)) {
        /* A nonempty Nullable<T> boxes as T. Reflection accepts that
         * exact box, without the widening used for ordinary T. */
        xxemul_dotnet_value unboxed, present = value(XXEMUL_DOTNET_VALUE_I4, 1);
        xxemul_dotnet_root root;
        if (!name || strcmp(name, type->arguments->name)) return reflection_argument_error(vm, name, type->name);
        status = xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, &unboxed);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, type, arg, type->arguments, 1, 1, &unboxed);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, *arg);
        status = xxemul_dotnet_vm_struct_field(vm, type, arg, &collection_bool, 0, 1, &present);
        xxemul_dotnet_vm_pop_root(vm, &root);
        return status;
    }
    if (!reflection_target(vm, item, type->name)) {
        from = name ? everyday_number_kind(vm, name) : 0;
        to = everyday_number_kind(vm, type->name);
        if (!to && type->element_type < 14) to = type->element_type; /* An enum of the library. */
        if (!from || (from != to && !everyday_can_widen(from, to))) return reflection_argument_error(vm, name, type->name);
    }
    if (arg->kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        *arg = item;
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, arg);
    if (status == XXEMUL_STATUS_OK && from != to) *arg = everyday_widen(vm, from, to, *arg);
    return status;
}

static int reflection_missing(xxemul_dotnet_vm *vm, xxemul_dotnet_value item)
{
    const char *name = item.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits) : NULL;
    return name && !strcmp(name, "System.Reflection.Missing");
}

typedef struct reflection_arguments {
    dynamic_arena arena;
    xxemul_dotnet_value *values; /* The first slot is for the receiver. */
    xxemul_dotnet_root *roots;
    uint32_t *cells;             /* One array for each ref argument. */
    xxemul_dotnet_type *elements;
    size_t count, rooted;
} reflection_arguments;

static void reflection_arguments_close(xxemul_dotnet_vm *vm, reflection_arguments *arguments)
{
    while (arguments->rooted) xxemul_dotnet_vm_pop_root(vm, arguments->roots + --arguments->rooted);
    dynamic_release(&arguments->arena);
}

/* Convert the array of arguments, and a last one for a property setter. */
static xxemul_status reflection_arguments_open(xxemul_dotnet_vm *vm, reflection_arguments *arguments, const xxemul_dotnet_type *types, size_t count,
                                               xxemul_dotnet_value parameters, const xxemul_dotnet_value *last, size_t method)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t n = 0, i;
    xxemul_status status;
    if (parameters.bits && xxemul_dotnet_vm_array_length(vm, (uint32_t)parameters.bits, &n) != XXEMUL_STATUS_OK)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    if (n + !!last != count)
        return xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.TargetParameterCountException", "Parameter count mismatch.", NULL);
    arguments->count = count;
    arguments->values = dynamic_keep(&arguments->arena, (count + 1) * sizeof(*arguments->values));
    arguments->roots = dynamic_keep(&arguments->arena, (2 * count + 1) * sizeof(*arguments->roots));
    arguments->cells = dynamic_keep(&arguments->arena, (count + 1) * sizeof(*arguments->cells));
    arguments->elements = dynamic_keep(&arguments->arena, (count + 1) * sizeof(*arguments->elements));
    if (arguments->arena.failed) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < count; ++i) {
        xxemul_dotnet_value item, *slot = arguments->values + i + 1;
        const xxemul_dotnet_type *type = types + i;
        if (last && i == n) item = *last;
        else if ((status = xxemul_dotnet_vm_array_get(vm, (uint32_t)parameters.bits, i, &item)) != XXEMUL_STATUS_OK) return status;
        if (type->element_type == 16) {
            size_t length = strlen(type->name);
            const char *element = length ? dynamic_text(&arguments->arena, type->name, length - 1) : NULL;
            if (!element || !dynamic_type_named(vm, &arguments->arena, element, arguments->elements + i)) return XXEMUL_STATUS_LIMIT_REACHED;
            type = arguments->elements + i;
        }
        if (reflection_missing(vm, item)) {
            const xxemul_dotnet_parameter *row = method == SIZE_MAX ? NULL : dynamic_parameter_row(program, method, i);
            if (!row || !row->constant)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Missing parameter does not have a default value.", "parameters");
            status = xxemul_dotnet_vm_default_argument(vm, row, type, slot);
        } else status = reflection_convert(vm, type, item, slot);
        if (status != XXEMUL_STATUS_OK) return status;
        /* Later conversions may allocate before the call frame exists. */
        xxemul_dotnet_vm_push_root(vm, arguments->roots + arguments->rooted++, *slot);
        if (types[i].element_type != 16) continue;
        status = xxemul_dotnet_vm_new_array(vm, type->name, 1, arguments->cells + i);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, arguments->roots + arguments->rooted++, object_value(arguments->cells[i]));
        status = xxemul_dotnet_vm_array_set(vm, arguments->cells[i], 0, *slot);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_element_address(vm, arguments->cells[i], 0, slot);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

/* Copy ref and out arguments back into the array. */
static xxemul_status reflection_arguments_store(xxemul_dotnet_vm *vm, reflection_arguments *arguments, xxemul_dotnet_value parameters)
{
    size_t i;
    for (i = 0; i < arguments->count; ++i) {
        xxemul_dotnet_value item;
        xxemul_status status;
        if (!arguments->cells[i]) continue;
        status = xxemul_dotnet_vm_array_get(vm, arguments->cells[i], 0, &item);
        if (status == XXEMUL_STATUS_OK) status = reflection_box(vm, arguments->elements[i].name, item, &item);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, (uint32_t)parameters.bits, i, item);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status reflection_check_target(xxemul_dotnet_vm *vm, xxemul_dotnet_value target, const char *owner)
{
    if (reflection_target(vm, target, owner)) return XXEMUL_STATUS_OK;
    return xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.TargetException", target.bits ?
        "Object does not match target type." : "Non-static method requires a target.", NULL);
}

/* Invoke a method of this program in the current VM. The caller keeps the
 * receiver and the parameter array alive through the managed call. With
 * a parsed method from MakeGenericMethod the index is not used for the call. */
static xxemul_status reflection_invoke_method(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method *method, int generic,
                                              const char *owner, size_t index, xxemul_dotnet_value receiver, xxemul_dotnet_value parameters,
                                              const xxemul_dotnet_value *last, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *sig = &method->signature;
    reflection_arguments arguments = {0};
    xxemul_dotnet_value result = {0};
    size_t count = sig->parameter_count;
    xxemul_status status;
    if (sig->generic && !generic)
        return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
            "Late bound operations cannot be performed on types or methods for which ContainsGenericParameters is true.", NULL);
    if (!sig->supported) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (sig->has_this && (status = reflection_check_target(vm, receiver, method->info.type_name)) != XXEMUL_STATUS_OK) return status;
    status = reflection_arguments_open(vm, &arguments, sig->parameters, count, parameters, last, index);
    if (status == XXEMUL_STATUS_OK) {
        const xxemul_dotnet_value *passed = sig->has_this ? arguments.values : arguments.values + 1;
        arguments.values[0] = receiver;
        ++h->statistics.reflected_invocations;
        status = generic ? xxemul_dotnet_vm_invoke_generic(vm, method, passed, count + !!sig->has_this, &result) :
                           xxemul_dotnet_vm_invoke_member_of(vm, owner, index, passed, count + !!sig->has_this, &result);
        if (status != XXEMUL_STATUS_OK) status = reflection_wrap(vm, status);
        else {
            xxemul_dotnet_root root;
            status = reflection_box(vm, sig->return_type.name, result, out);
            if (last) out->kind = XXEMUL_DOTNET_VALUE_VOID; /* SetValue returns nothing. */
            if (status == XXEMUL_STATUS_OK) {
                xxemul_dotnet_vm_push_root(vm, &root, *out);
                status = reflection_arguments_store(vm, &arguments, parameters);
                xxemul_dotnet_vm_pop_root(vm, &root);
            }
        }
    }
    reflection_arguments_close(vm, &arguments);
    return status;
}

static xxemul_status reflection_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *owner, size_t index,
                                      xxemul_dotnet_value receiver, xxemul_dotnet_value parameters, const xxemul_dotnet_value *last,
                                      xxemul_dotnet_value *out)
{
    const xxemul_dotnet_method *method;
    xxemul_status status = xxemul_dotnet_vm_member_method(vm, owner, index, &method);
    return status == XXEMUL_STATUS_OK ?
           reflection_invoke_method(h, vm, method, 0, owner, index, receiver, parameters, last, out) : status;
}

static xxemul_status reflection_invoke_record(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *record,
                                              xxemul_dotnet_value receiver, xxemul_dotnet_value parameters, xxemul_dotnet_value *out)
{
    dynamic_arena arena = {0};
    const xxemul_dotnet_method *method;
    xxemul_status status = reflection_method(vm, &arena, record, &method);
    dynamic_release(&arena);
    return status == XXEMUL_STATUS_OK ?
           reflection_invoke_method(h, vm, method, record->bytes != NULL, record->declaring_type, record->index, receiver, parameters, NULL, out) : status;
}

/* A method, an accessor (prefix get_ or set_) or a constructor of a library class. */
static xxemul_status reflection_library_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *owner, const library_member *member,
                                               const char *prefix, xxemul_dotnet_value target, xxemul_dotnet_value parameters,
                                               const xxemul_dotnet_value *last, xxemul_dotnet_value *out)
{
    reflection_arguments arguments = {0};
    dynamic_arena *arena = &arguments.arena;
    const char *list = dynamic_library_text(arena, member->parameters, owner), *result = dynamic_library_text(arena, member->result, owner);
    const char *name = dynamic_join(arena, prefix, member->name, "", "");
    xxemul_dotnet_type *types;
    xxemul_dotnet_value answer = {0};
    size_t count;
    xxemul_status status = XXEMUL_STATUS_LIMIT_REACHED;
    if (list && last) list = *list ? dynamic_join(arena, list, ",", result ? result : "", "") : result;
    if (!list || !result || !name || !reflection_types(vm, arena, list, &types, &count)) goto done;
    if (last) result = "System.Void";
    status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (member->flags & LIBRARY_GENERIC) goto done;
    if (member->kind != 'C' && !(member->flags & 0x10) && (status = reflection_check_target(vm, target, owner)) != XXEMUL_STATUS_OK) goto done;
    status = reflection_arguments_open(vm, &arguments, types, count, parameters, last, SIZE_MAX);
    if (status != XXEMUL_STATUS_OK) goto done;
    status = dynamic_library_invoke(h, vm, arena, owner, name, list, result, member->flags, target, target, arguments.values, count, &answer);
    if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
        (void)host_fail(h, status, "unsupported library method in a reflection call: %s::%s(%s)%s", owner, name, list, result);
    if (status != XXEMUL_STATUS_OK) status = reflection_wrap(vm, status);
    else {
        if (!strcmp(result, "System.Void")) answer.kind = XXEMUL_DOTNET_VALUE_VOID;
        status = reflection_box(vm, result, answer, out);
        if (last) out->kind = XXEMUL_DOTNET_VALUE_VOID;
        if (status == XXEMUL_STATUS_OK) {
            xxemul_dotnet_root root;
            xxemul_dotnet_vm_push_root(vm, &root, *out);
            status = reflection_arguments_store(vm, &arguments, parameters);
            xxemul_dotnet_vm_pop_root(vm, &root);
        }
    }
done:
    reflection_arguments_close(vm, &arguments);
    return status;
}

/* Create an object and call a constructor: index of the program or a library member. */
static xxemul_status reflection_create(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, size_t index, const library_member *member,
                                       xxemul_dotnet_value parameters, xxemul_dotnet_value *out)
{
    dynamic_arena arena = {0};
    const xxemul_dotnet_class *definition = reflection_class(vm, name);
    xxemul_dotnet_type type;
    xxemul_dotnet_root root;
    xxemul_dotnet_value created, ignored = {0};
    uint32_t reference = 0;
    xxemul_status status;
    if (definition && (definition->flags & 0x80))
        {
            char text[512];
            snprintf(text, sizeof(text), "Cannot create an instance of %s because it is an abstract class.", name);
            closed_type_brackets(text, strlen(text));
            return xxemul_dotnet_vm_raise_detail(vm, "System.MemberAccessException", text, NULL);
        }
    /* These have no object before the constructor. */
    if (!strcmp(name, "System.String") || xxemul_dotnet_vm_type_is(vm, name, "System.Delegate") == 1)
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "a constructor of %s in a reflection call is unsupported", name);
    status = dynamic_type_named(vm, &arena, name, &type) ? xxemul_dotnet_vm_allocate(vm, &type, &reference) : XXEMUL_STATUS_LIMIT_REACHED;
    dynamic_release(&arena);
    if (status != XXEMUL_STATUS_OK) return status;
    created = object_value(reference);
    xxemul_dotnet_vm_push_root(vm, &root, created);
    if (member) status = reflection_library_invoke(h, vm, name, member, "", created, parameters, NULL, &ignored);
    else if (index != SIZE_MAX) status = reflection_invoke(h, vm, name, index, created, parameters, NULL, &ignored);
    xxemul_dotnet_vm_pop_root(vm, &root);
    if (status == XXEMUL_STATUS_OK) *out = created;
    return status;
}

/* Can a parameter take an argument of this type? NULL is a null argument. */
static int reflection_accepts(xxemul_dotnet_vm *vm, const char *parameter, const char *argument)
{
    uint8_t to = everyday_number_kind(vm, parameter), from;
    if (!argument) {
        dynamic_arena arena = {0};
        xxemul_dotnet_type type;
        int answer = dynamic_type_named(vm, &arena, parameter, &type) && (!dynamic_value_type(vm, &type) || collection_nullable(&type));
        dynamic_release(&arena);
        return answer;
    }
    if (!strcmp(parameter, argument) || !strcmp(parameter, "System.Object")) return 1;
    from = everyday_number_kind(vm, argument);
    /* Only a primitive parameter takes another number. */
    if (to && !xxemul_dotnet_vm_enum_kind(vm, parameter))
        return from && !xxemul_dotnet_vm_enum_kind(vm, argument) && (from == to || everyday_can_widen(from, to));
    if (!strncmp(parameter, "System.Nullable`1<", 18)) { /* Takes its value type. */
        size_t length = strlen(argument);
        return !strncmp(parameter + 18, argument, length) && !strcmp(parameter + 18 + length, ">");
    }
    return xxemul_dotnet_vm_type_is(vm, argument, parameter) == 1;
}

/* 1 if the first type is more specific for the argument, 2 if the second one is. */
static int reflection_more_specific(xxemul_dotnet_vm *vm, const char *a, const char *b, const char *argument)
{
    int first, second;
    if (!strcmp(a, b)) return 0;
    if (argument && !strcmp(a, argument)) return 1;
    if (argument && !strcmp(b, argument)) return 2;
    first = reflection_accepts(vm, a, b);
    second = reflection_accepts(vm, b, a);
    return first == second ? 0 : first ? 2 : 1;
}

/* The rules of DefaultBinder. lists are the parameters, types the arguments.
 * Returns the number, SIZE_MAX without a match and SIZE_MAX - 1 if several are equally good. */
static size_t reflection_select(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *const *lists, size_t count, const char *const *types, size_t type_count)
{
    const char ***items = dynamic_keep(arena, (count + 1) * sizeof(*items));
    size_t best = SIZE_MAX, i, j;
    int ambiguous = 0;
    for (i = 0; items && i < count; ++i) {
        const char *at = lists[i];
        int order = 0;
        if (dynamic_item_count(at) != type_count) continue;
        items[i] = dynamic_keep(arena, (type_count + 1) * sizeof(**items));
        if (!items[i]) return SIZE_MAX;
        for (j = 0; j < type_count; ++j) {
            size_t size = dynamic_item_length(at);
            items[i][j] = dynamic_text(arena, at, size);
            at += size + 1;
            if (!items[i][j] || !reflection_accepts(vm, items[i][j], types[j])) break;
        }
        if (j < type_count) continue;
        if (best == SIZE_MAX) {
            best = i;
            continue;
        }
        for (j = 0; j < type_count; ++j) {
            int part = reflection_more_specific(vm, items[best][j], items[i][j], types[j]);
            if (part && order && part != order) break;
            if (part) order = part;
        }
        /* The first of two equal lists is the one of the derived class. */
        if (j == type_count && !order) {
            for (j = 0; j < type_count && !strcmp(items[best][j], items[i][j]); ++j) {}
            if (j == type_count) continue;
            j = 0;
        }
        if (j < type_count || !order) ambiguous = 1;
        else if (order == 2) {
            best = i;
            ambiguous = 0;
        }
    }
    return ambiguous ? SIZE_MAX - 1 : best;
}

static xxemul_status reflection_filter_members(xxemul_dotnet_vm *vm, const struct reflection_filter *filter, struct reflection_member *members, size_t *count)
{
    dynamic_arena arena = {0};
    const char **lists = dynamic_keep(&arena, (*count + 1) * sizeof(*lists));
    size_t i, used = 0;
    if (!lists) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < *count; ++i) {
        const char *text;
        size_t length;
        /* The type of a property must be the one requested. */
        if (filter->result && strcmp(members[i].type, filter->result)) continue;
        length = reflection_parameters(members + i, &text);
        lists[used] = dynamic_text(&arena, text, length);
        if (!lists[used]) { dynamic_release(&arena); return XXEMUL_STATUS_LIMIT_REACHED; }
        members[used++] = members[i];
    }
    *count = used;
    if (filter->has_types) {
        i = reflection_select(vm, &arena, lists, used, filter->types, filter->count);
        *count = i == SIZE_MAX ? 0 : 1;
        if (i < used) members[0] = members[i];
        if (i == SIZE_MAX - 1) *count = 2; /* Ambiguous. */
    }
    dynamic_release(&arena);
    return XXEMUL_STATUS_OK;
}

/* "T Map[T](T)" of a generic method, "Int32 Map[Int32](Int32)" with arguments. */
static xxemul_status reflection_method_text(xxemul_dotnet_vm *vm, const bcl_object *record, custom_output *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_method *method = program->methods + record->index;
    dynamic_arena arena = {0};
    size_t arity = (size_t)method->signature.generic, i;
    const char **names = dynamic_keep(&arena, (arity + 1) * sizeof(*names));
    xxemul_status status = names ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    if (record->bytes && names) {
        xxemul_dotnet_type *types = NULL;
        size_t count;
        status = reflection_method(vm, &arena, record, &method);
        if (status == XXEMUL_STATUS_OK && !reflection_types(vm, &arena, (const char *)record->bytes, &types, &count)) status = XXEMUL_STATUS_LIMIT_REACHED;
        for (i = 0; status == XXEMUL_STATUS_OK && i < arity; ++i) names[i] = types[i].name;
    } else if (names) {
        uint32_t row = method->first_generic_param;
        for (; row; row = program->generic_params[row - 1].next)
            if (program->generic_params[row - 1].number < arity) names[program->generic_params[row - 1].number] = program->generic_params[row - 1].name;
    }
    for (i = 0; status == XXEMUL_STATUS_OK && i <= method->signature.parameter_count; ++i) {
        const char *at = i ? method->signature.parameters[i - 1].name : method->signature.return_type.name;
        char text[1024];
        size_t used = 0;
        while (*at && used < sizeof(text) - 1) {
            size_t number;
            char *end;
            if (*at != '!') { text[used++] = *at++; continue; }
            /* A parameter of the class. */
            if (at[1] != '!' || (number = strtoul(at + 2, &end, 10)) >= arity || !names[number] || strlen(names[number]) >= sizeof(text) - used) break;
            strcpy(text + used, names[number]);
            used += strlen(names[number]);
            at = end;
        }
        if (*at) { status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; break; }
        text[used] = 0;
        if (i > 1) custom_append(out, ", ", 2);
        reflection_type_text(out, text);
        if (i) continue;
        custom_append(out, " ", 1);
        custom_append(out, record->name, strlen(record->name));
        custom_append(out, "[", 1);
        for (size_t j = 0; j < arity; ++j) {
            if (j) custom_append(out, ",", 1);
            reflection_type_text(out, names[j] ? names[j] : "?");
        }
        custom_append(out, "](", 2);
    }
    if (status == XXEMUL_STATUS_OK) custom_append(out, ")", 1);
    dynamic_release(&arena);
    return status;
}

/* The constructors that a type declares. */
typedef struct reflection_constructor {
    size_t index;                 /* Of the program. */
    const library_member *member; /* Of the library. */
    const char *parameters;
} reflection_constructor;

static xxemul_status reflection_constructors(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *name, unsigned flags,
                                             reflection_constructor **list, size_t *count)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_class *definition = reflection_class(vm, name);
    const library_member *members = NULL;
    size_t i, n = 0, end = 0;
    *count = 0;
    if (definition) reflection_range(program, definition, BCL_METHOD, &i, &end);
    else {
        const library_type *library = library_find(name);
        const xxemul_dotnet_library_generic *generic = xxemul_dotnet_library_find_generic(name);
        if ((flags & REF_NONPUBLIC) || !((library && (library->flags & LIBRARY_MEMBERS)) || (generic && (generic->flags & LIBRARY_MEMBERS))) ||
            !dynamic_library(name, &members, &n))
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the constructors of %s are unknown", name);
        i = 0;
        end = n;
    }
    *list = dynamic_keep(arena, (end - i + 1) * sizeof(**list));
    for (; *list && i < end; ++i) {
        reflection_constructor *item = *list + *count;
        if (members) {
            if (members[i].kind != 'C' || !reflection_visible(flags, members[i].flags)) continue;
            item->index = SIZE_MAX;
            item->member = members + i;
            item->parameters = dynamic_library_text(arena, members[i].parameters, name);
        } else {
            const xxemul_dotnet_method *method = program->methods + i;
            const char *start, *stop;
            xxemul_status status;
            if (method->owner_token != definition->token || (strcmp(method->info.name, ".ctor") && strcmp(method->info.name, ".cctor")) ||
                !reflection_visible(flags, method->info.flags)) continue;
            status = xxemul_dotnet_vm_member_method(vm, name, i, &method);
            if (status != XXEMUL_STATUS_OK) return status;
            start = method->info.signature + 1;
            stop = strrchr(start, ')');
            item->index = i;
            item->parameters = dynamic_text(arena, start, (size_t)(stop - start));
        }
        if (!item->parameters) return XXEMUL_STATUS_LIMIT_REACHED;
        ++*count;
    }
    return *list ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static size_t reflection_select_constructor(xxemul_dotnet_vm *vm, dynamic_arena *arena, const reflection_constructor *list, size_t count,
                                            const char *const *types, size_t type_count)
{
    const char **lists = dynamic_keep(arena, (count + 1) * sizeof(*lists));
    size_t i;
    if (!lists) return SIZE_MAX;
    for (i = 0; i < count; ++i) lists[i] = list[i].parameters;
    return reflection_select(vm, arena, lists, count, types, type_count);
}

/* A constructor of the library keeps its row in the table. */
static xxemul_status reflection_library_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *owner, const char *reflected,
                                               const library_member *member, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t index = (size_t)(member - library_members);
    bcl_object *record;
    xxemul_status status;
    for (record = h->objects; record; record = record->next)
        if (record->vm == vm && record->kind == BCL_FRAMEWORK_MEMBER && record->index == index && !strcmp(record->declaring_type, owner) &&
            !strcmp(record->reflected_type, reflected)) {
            *out = object_value(record->reference);
            return XXEMUL_STATUS_OK;
        }
    status = new_host_object(h, vm, member->kind == 'C' ? "System.Reflection.ConstructorInfo" : "System.Reflection.MethodInfo",
                             BCL_FRAMEWORK_MEMBER, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->module = module_for(h, program);
    record->declaring_type = xxemul_dotnet_vm_keep_name(vm, owner);
    record->reflected_type = xxemul_dotnet_vm_keep_name(vm, reflected);
    record->index = index;
    record->position = SIZE_MAX;
    record->name = host_string(h, member->name, strlen(member->name));
    if (!record->name || !record->declaring_type || !record->reflected_type) return XXEMUL_STATUS_LIMIT_REACHED;
    *out = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status reflection_constructor_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *owner,
                                                   const reflection_constructor *item, xxemul_dotnet_value *out)
{
    return item->member ? reflection_library_object(h, vm, owner, owner, item->member, out) :
                          reflection_method_object(h, vm, owner, owner, item->index, NULL, out);
}

/* Activator.CreateInstance(type) and (type, params object[] args). */
static xxemul_status reflection_create_instance(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value parameters,
                                                xxemul_dotnet_value *out)
{
    dynamic_arena arena = {0};
    const xxemul_dotnet_class *definition;
    reflection_constructor *list = NULL;
    xxemul_dotnet_type type;
    const char **types;
    size_t count = 0, n = 0, i;
    xxemul_status status;
    if (strchr(name, '`') && !strchr(name, '<'))
    {
        char message[512], *text;
        size_t size;
        status = reflection_open_text(h, vm, name, &text, &size);
        if (status != XXEMUL_STATUS_OK) return status;
        snprintf(message, sizeof(message), "Cannot create an instance of %.*s because Type.ContainsGenericParameters is true.", (int)size, text);
        host_free(h, text, size + 1);
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, NULL);
    }
    if (dynamic_is_interface(vm, name))
        return xxemul_dotnet_vm_raise_detail(vm, "System.MissingMethodException", "Cannot create an instance of an interface.", NULL);
    if (parameters.bits && (status = xxemul_dotnet_vm_array_length(vm, (uint32_t)parameters.bits, &n)) != XXEMUL_STATUS_OK) return status;
    definition = reflection_class(vm, name);
    if (definition ? definition->flags & 0x80 : library_find(name) && library_find(name)->flags & 0x80)
        return xxemul_dotnet_vm_raise_detail(vm, "System.MissingMethodException", "Cannot create an abstract class.", NULL);
    if (!dynamic_type_named(vm, &arena, name, &type)) status = XXEMUL_STATUS_LIMIT_REACHED;
    else if (!n && collection_nullable(&type)) {
        *out = object_value(0);
        status = XXEMUL_STATUS_OK;
        goto done;
    } else if (!n && (dynamic_value_type(vm, &type) || xxemul_dotnet_vm_enum_kind(vm, name) || (everyday_number_kind(vm, name) && type.element_type < 14))) {
        uint32_t reference;
        status = xxemul_dotnet_vm_box(vm, type.name, xxemul_dotnet_vm_default_value(vm, &type), &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        goto done;
    }
    else status = reflection_constructors(h, vm, &arena, name, REF_PUBLIC | REF_INSTANCE, &list, &count);
    if (status != XXEMUL_STATUS_OK) goto done;
    types = dynamic_keep(&arena, (n + 1) * sizeof(*types));
    if (!types) { status = XXEMUL_STATUS_LIMIT_REACHED; goto done; }
    for (i = 0; i < n; ++i) {
        xxemul_dotnet_value item;
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)parameters.bits, i, &item);
        if (status != XXEMUL_STATUS_OK) goto done;
        types[i] = item.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits) : NULL;
    }
    i = reflection_select_constructor(vm, &arena, list, count, types, n);
    if (i < count) status = reflection_create(h, vm, name, list[i].index, list[i].member, parameters, out);
    else if (i == SIZE_MAX - 1) status = xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.AmbiguousMatchException", "Ambiguous match found.", NULL);
    else if (!n) status = xxemul_dotnet_vm_raise_detail(vm, "System.MissingMethodException", "No parameterless constructor defined for this object.", NULL);
    else {
        char text[1024];
        for (i = 0; i < count; ++i) {
            /* The binder would also try to collect the arguments of a params array. */
            size_t length = strlen(list[i].parameters);
            if (length > 2 && !strcmp(list[i].parameters + length - 2, "[]") && dynamic_item_count(list[i].parameters) <= n + 1) {
                status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "no exact constructor of %s for CreateInstance", name);
                goto done;
            }
        }
        snprintf(text, sizeof(text), "Constructor on type '%s' not found.", name);
        closed_type_brackets(text, strlen(text));
        status = xxemul_dotnet_vm_raise_detail(vm, "System.MissingMethodException", text, NULL);
    }
done:
    dynamic_release(&arena);
    return status;
}

/* The names in an array of Type objects. */
static xxemul_status reflection_type_names(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, xxemul_dotnet_value array,
                                           const char *parameter, const char ***names, size_t *count)
{
    size_t i;
    if (!array.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", parameter);
    if (xxemul_dotnet_vm_array_length(vm, (uint32_t)array.bits, count) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *names = dynamic_keep(arena, (*count + 1) * sizeof(**names));
    if (!*names) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < *count; ++i) {
        xxemul_dotnet_value item;
        const bcl_object *type;
        xxemul_status status = xxemul_dotnet_vm_array_get(vm, (uint32_t)array.bits, i, &item);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!item.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", parameter);
        type = lookup(h, vm, (uint32_t)item.bits);
        if (!type || type->kind != BCL_TYPE || !type->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        (*names)[i] = type->name;
    }
    return XXEMUL_STATUS_OK;
}

/* ArgumentException with a VerificationException inside. */
static xxemul_status reflection_constraint_error(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *record, const char *argument)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    uint32_t row = program->methods[record->index].first_generic_param, inner, wrapper = 0, message;
    char text[1024], name[256], *member;
    size_t size;
    xxemul_dotnet_root root;
    xxemul_status status = bcl_member_text(h, vm, record, &member, &size);
    if (status != XXEMUL_STATUS_OK) return status;
    snprintf(name, sizeof(name), "%s", argument);
    closed_type_brackets(name, strlen(name));
    snprintf(text, sizeof(text), "GenericArguments[0], '%s', on '%.*s' violates the constraint of type '%s'.", name, (int)size, member,
             row && program->generic_params[row - 1].name ? program->generic_params[row - 1].name : "");
    host_free(h, member, size + 1);
    status = xxemul_dotnet_vm_raise_type(vm, "System.Security.VerificationException");
    inner = xxemul_dotnet_vm_exception(vm);
    if (!inner) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(inner));
    xxemul_dotnet_vm_clear_exception(vm);
    status = xxemul_dotnet_vm_new_string(vm, text, strlen(text), &message);
    if (status == XXEMUL_STATUS_OK) {
        xxemul_dotnet_root text_root;
        xxemul_dotnet_vm_push_root(vm, &text_root, object_value(message));
        status = xxemul_dotnet_vm_new_object(vm, "System.ArgumentException", &wrapper);
        xxemul_dotnet_vm_pop_root(vm, &text_root);
    }
    if (status == XXEMUL_STATUS_OK) {
        xxemul_dotnet_vm_set_exception(vm, wrapper, message, inner);
        status = xxemul_dotnet_vm_raise(vm, wrapper);
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

/* MethodInfo.MakeGenericMethod. */
static xxemul_status reflection_make_method(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *record, xxemul_dotnet_value array,
                                            xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    dynamic_arena arena = {0};
    const xxemul_dotnet_method *method = NULL;
    xxemul_dotnet_type *types;
    const char **names = NULL;
    char *text = NULL;
    char message[512];
    size_t count, i, size = 1, arity = (size_t)program->methods[record->index].signature.generic;
    xxemul_status status = reflection_type_names(h, vm, &arena, array, array.bits ? NULL : "methodInstantiation", &names, &count);
    if (status != XXEMUL_STATUS_OK) goto done;
    if (!arity || record->bytes) {
        size_t length;
        char *member;
        status = bcl_member_text(h, vm, record, &member, &length);
        if (status != XXEMUL_STATUS_OK) goto done;
        snprintf(message, sizeof(message), "%.*s is not a GenericMethodDefinition. MakeGenericMethod may only be called on a method for which MethodBase.IsGenericMethodDefinition is true.",
                 (int)length, member);
        host_free(h, member, length + 1);
        status = xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", message, NULL);
        goto done;
    }
    if (count != arity) {
        snprintf(message, sizeof(message), "The type or method has %zu generic parameter(s), but %zu generic argument(s) were provided. A generic argument must be provided for each generic parameter.", arity, count);
        status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, NULL);
        goto done;
    }
    for (i = 0; i < count; ++i) size += strlen(names[i]) + 1;
    text = dynamic_keep(&arena, size);
    for (i = 0; text && i < count; ++i) {
        if (i) strcat(text, ",");
        strcat(text, names[i]);
    }
    if (!text || !reflection_types(vm, &arena, text, &types, &count)) status = XXEMUL_STATUS_LIMIT_REACHED;
    else status = xxemul_dotnet_vm_generic_method(vm, record->declaring_type, record->index, types, count, &method);
    if (status != XXEMUL_STATUS_OK) goto done;
    if (!method) {
        /* With several arguments the broken one is not known here. */
        if (arity == 1) status = reflection_constraint_error(h, vm, record, names[0]);
        else status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the type arguments %s break a constraint of %s", text, record->name);
        goto done;
    }
    status = reflection_method_object(h, vm, record->declaring_type, record->reflected_type, record->index, text, out);
done:
    dynamic_release(&arena);
    return status;
}

/* MethodBase.GetParameters. */
static xxemul_status reflection_get_parameters(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *method, xxemul_dotnet_value *out)
{
    dynamic_arena arena = {0};
    const xxemul_dotnet_method *found = NULL;
    const xxemul_dotnet_program *program = method->module ? method->module->program : NULL;
    const char *list = NULL, *owner = method->declaring_type;
    size_t count, i;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status = XXEMUL_STATUS_OK;
    int local = program == xxemul_dotnet_vm_get_program(vm), setter = method->kind == BCL_PROPERTY && method->index == SIZE_MAX;
    size_t index = setter ? method->position : method->index;
    if (method->kind == BCL_FRAMEWORK_MEMBER) {
        list = dynamic_library_text(&arena, library_members[method->index].parameters, owner);
        if (!list) { dynamic_release(&arena); return XXEMUL_STATUS_LIMIT_REACHED; }
        count = dynamic_item_count(list);
    } else {
        if (local && owner) status = method->kind == BCL_PROPERTY ? xxemul_dotnet_vm_member_method(vm, owner, index, &found) :
                                                                     reflection_method(vm, &arena, method, &found);
        else found = program->methods + index;
        if (status != XXEMUL_STATUS_OK) goto done;
        count = found->signature.parameter_count - setter;
    }
    status = xxemul_dotnet_vm_new_array(vm, "System.Reflection.ParameterInfo", count, &array);
    if (status != XXEMUL_STATUS_OK) goto done;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (i = 0; i < count && status == XXEMUL_STATUS_OK; ++i) {
        const xxemul_dotnet_parameter *row = found ? dynamic_parameter_row(program, index, i) : NULL;
        const char *type = found ? found->signature.parameters[i].name : list;
        size_t length = found ? strlen(type) : dynamic_item_length(list);
        bcl_object *parameter;
        status = new_host_object(h, vm, "System.Reflection.ParameterInfo", BCL_PARAMETER, &parameter);
        if (status != XXEMUL_STATUS_OK) break;
        parameter->module = method->module;
        parameter->index = found ? index : SIZE_MAX;
        parameter->position = i;
        parameter->source = method->reference;
        status = buffer_reserve(h, parameter, length + 1);
        if (status != XXEMUL_STATUS_OK) break;
        memcpy(parameter->bytes, type, length);
        parameter->bytes[length] = 0;
        parameter->length = length + 1;
        if (row && row->name && !(parameter->name = host_string(h, row->name, strlen(row->name)))) status = XXEMUL_STATUS_LIMIT_REACHED;
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, object_value(parameter->reference));
        if (!found) list += length + 1;
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
done:
    dynamic_release(&arena);
    return status;
}

/* The one object of a library class without a public constructor. */
static xxemul_status reflection_constant(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *type, const char *name, xxemul_dotnet_value *out)
{
    bcl_object *o;
    xxemul_status status;
    for (o = h->objects; o; o = o->next)
        if (o->vm == vm && o->kind == BCL_CONSTANT && o->name && !strcmp(o->name, name)) {
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    if (!strcmp(name, "System.Type.EmptyTypes")) {
        uint32_t array;
        status = xxemul_dotnet_vm_new_array(vm, type, 0, &array);
        if (status != XXEMUL_STATUS_OK) return status;
        o = attach_new(h, vm, array, BCL_CONSTANT);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
    } else if ((status = new_host_object(h, vm, type, BCL_CONSTANT, &o)) != XXEMUL_STATUS_OK) return status;
    o->name = host_string(h, name, strlen(name));
    if (!o->name) return XXEMUL_STATUS_LIMIT_REACHED;
    *out = object_value(o->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status reflection_static_field(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_field_info *field, int store,
                                             xxemul_dotnet_value *result, int *handled)
{
    const char *type = !strcmp(field->type_name, "System.Type") && !strcmp(field->name, "EmptyTypes") ? "System.Type" :
                       (!strcmp(field->type_name, "System.Type") && !strcmp(field->name, "Missing")) ||
                       (!strcmp(field->type_name, "System.Reflection.Missing") && !strcmp(field->name, "Value")) ? "System.Reflection.Missing" :
                       !strcmp(field->type_name, "System.DBNull") && !strcmp(field->name, "Value") ? "System.DBNull" : NULL;
    if (!type) return XXEMUL_STATUS_OK;
    *handled = 1;
    if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
    return reflection_constant(h, vm, type, !strcmp(type, "System.Type") ? "System.Type.EmptyTypes" : type, result);
}

static xxemul_status reflection_parameter_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, const bcl_object *parameter,
                                               const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *type = (const char *)parameter->bytes;
    const xxemul_dotnet_parameter *row = parameter->index == SIZE_MAX ? NULL :
                                         dynamic_parameter_row(parameter->module->program, parameter->index, parameter->position);
    unsigned flag = !strcmp(name, "get_IsOptional") ? 0x10 : !strcmp(name, "get_IsOut") ? 2 : !strcmp(name, "get_IsIn") ? 1 :
                    !strcmp(name, "get_IsLcid") ? 4 : !strcmp(name, "get_IsRetval") ? 8 : 0;
    (void)a;
    if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "get_Position")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, parameter->position);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "get_ParameterType"))
        return strchr(type, '!') ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : bcl_type_object(h, vm, type, out);
    if (!strcmp(name, "get_Member")) {
        *out = object_value(parameter->source);
        return XXEMUL_STATUS_OK;
    }
    /* The table of the library has no names and no default values. */
    if (parameter->index == SIZE_MAX) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "get_Attributes")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, row ? row->flags : 0);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "get_Name")) {
        *out = object_value(0);
        return parameter->name ? text_result(vm, parameter->name, strlen(parameter->name), out) : XXEMUL_STATUS_OK;
    }
    if (flag) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, row && (row->flags & flag));
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "get_HasDefaultValue") || !strcmp(name, "get_DefaultValue") || !strcmp(name, "get_RawDefaultValue")) {
        dynamic_arena arena = {0};
        xxemul_dotnet_type closed;
        xxemul_dotnet_value literal = {0};
        xxemul_status status;
        /* Decimal and DateTime have their value in an attribute. */
        if ((!row || !row->constant) && (!strcmp(type, "System.Decimal") || !strcmp(type, "System.DateTime"))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (name[4] == 'H') {
            *out = value(XXEMUL_DOTNET_VALUE_I4, row && row->constant);
            return XXEMUL_STATUS_OK;
        }
        if (!row || !row->constant) {
            const char *constant = row && (row->flags & 0x10) ? "System.Reflection.Missing" : "System.DBNull";
            return reflection_constant(h, vm, constant, constant, out);
        }
        *out = object_value(0);
        if (row->constant == 0x12) return XXEMUL_STATUS_OK;
        if (strchr(type, '!') || !dynamic_type_named(vm, &arena, type, &closed)) status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        else if (collection_nullable(&closed)) status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        else status = xxemul_dotnet_vm_default_argument(vm, row, &closed, &literal);
        dynamic_release(&arena);
        return status == XXEMUL_STATUS_OK ? reflection_box(vm, type, literal, out) : status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status reflection_parameter_text(xxemul_dotnet_bcl_host *h, const bcl_object *parameter, char **text, size_t *size)
{
    custom_output out = {.host = h};
    if (strchr((const char *)parameter->bytes, '!') || parameter->index == SIZE_MAX)
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ToString on this parameter is unsupported");
    reflection_type_text(&out, (const char *)parameter->bytes);
    custom_append(&out, " ", 1);
    if (parameter->name) custom_append(&out, parameter->name, strlen(parameter->name));
    return custom_finish(&out, text, size);
}

/* Delegate.DynamicInvoke, Method, Target, GetInvocationList and CreateDelegate. */
static xxemul_status reflection_delegate_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                              const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    xxemul_dotnet_value target, item;
    const xxemul_dotnet_method *method;
    size_t length, i, index;
    xxemul_status status;
    if (!m->has_this && !strcmp(m->name, "CreateDelegate") && count >= 2) {
        const bcl_object *type = lookup(h, vm, (uint32_t)a[0].bits), *record = lookup(h, vm, (uint32_t)a[count - 1].bits);
        dynamic_arena arena = {0};
        dynamic_signature shape;
        int bound = count == 3;
        if ((strcmp(m->signature, "(System.Type,System.Reflection.MethodInfo)System.Delegate") &&
             strcmp(m->signature, "(System.Type,System.Object,System.Reflection.MethodInfo)System.Delegate")) ||
            !type || type->kind != BCL_TYPE || !type->name || !record || record->kind != BCL_METHOD || !record->declaring_type) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = reflection_method(vm, &arena, record, &method);
        dynamic_release(&arena);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!dynamic_delegate_shape(vm, type->name, &shape)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        target = bound ? a[1] : object_value(0);
        /* An open instance method or a closed static one has one argument more or less. */
        if (!!target.bits != !!method->signature.has_this) {
            if (method->signature.parameter_count == shape.count && !target.bits && bound) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (method->signature.parameter_count != shape.count)
                return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "open instance and closed static delegates are unsupported");
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Cannot bind to the target method because its signature or security transparency is not compatible with that of the delegate type.", NULL);
        }
        for (i = 0; method->signature.parameter_count == shape.count && i < shape.count; ++i) {
            const char *from = shape.parameters[i].name, *to = method->signature.parameters[i].name;
            if (strcmp(from, to) && (everyday_number_kind(vm, from) || xxemul_dotnet_vm_type_is(vm, from, to) != 1)) break;
        }
        if (method->signature.parameter_count != shape.count || i < shape.count ||
            (strcmp(shape.result ? shape.result->name : "System.Void", method->signature.return_type.name) &&
             (!shape.result || everyday_number_kind(vm, method->signature.return_type.name) ||
              xxemul_dotnet_vm_type_is(vm, method->signature.return_type.name, shape.result->name) != 1)))
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Cannot bind to the target method because its signature or security transparency is not compatible with that of the delegate type.", NULL);
        if (target.bits && !reflection_target(vm, target, method->info.type_name)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return xxemul_dotnet_vm_create_delegate(vm, type->name, target, record->index,
                                                record->bytes || strchr(record->declaring_type, '<') ? method : NULL, out);
    }
    if (!m->has_this || !count || !xxemul_dotnet_vm_delegate_item(vm, (uint32_t)a[0].bits, 0, &length, &item, &target, &index, &method))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->name, "GetInvocationList") && count == 1) {
        uint32_t array;
        xxemul_dotnet_root root;
        status = xxemul_dotnet_vm_new_array(vm, "System.Delegate", length, &array);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
        for (i = 0; i < length && status == XXEMUL_STATUS_OK; ++i) {
            (void)xxemul_dotnet_vm_delegate_item(vm, (uint32_t)a[0].bits, i, &length, &item, &target, &index, &method);
            status = xxemul_dotnet_vm_array_set(vm, array, i, item);
        }
        xxemul_dotnet_vm_pop_root(vm, &root);
        if (status == XXEMUL_STATUS_OK) *out = object_value(array);
        return status;
    }
    (void)xxemul_dotnet_vm_delegate_item(vm, (uint32_t)a[0].bits, length - 1, &length, &item, &target, &index, &method);
    if (!strcmp(m->name, "get_Target") && count == 1) {
        *out = target;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(m->name, "get_Method") && count == 1) {
        if (method->signature.generic || xxemul_dotnet_vm_get_program(vm)->methods[index].signature.generic || !method->info.is_defined)
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the method of this delegate is unsupported: %s", method->info.selector);
        return reflection_method_object(h, vm, method->info.type_name, method->info.type_name, index, NULL, out);
    }
    if (!strcmp(m->name, "DynamicInvoke") && count == 2) {
        const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits);
        reflection_arguments arguments = {0};
        dynamic_signature shape;
        xxemul_dotnet_value result = {0};
        if (!dynamic_delegate_shape(vm, name, &shape)) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported delegate type: %s", name);
        status = reflection_arguments_open(vm, &arguments, shape.parameters, shape.count, a[1], NULL, SIZE_MAX);
        if (status == XXEMUL_STATUS_OK) {
            status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)a[0].bits, arguments.values + 1, shape.count, &result);
            if (status != XXEMUL_STATUS_OK) status = reflection_wrap(vm, status);
            else if (!shape.result) *out = object_value(0);
            else status = reflection_box(vm, shape.result->name, result, out);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_dotnet_root root;
                xxemul_dotnet_vm_push_root(vm, &root, *out);
                status = reflection_arguments_store(vm, &arguments, a[1]);
                xxemul_dotnet_vm_pop_root(vm, &root);
            }
        }
        reflection_arguments_close(vm, &arguments);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* "mscorlib, Version=4.0.0.0, ..." of the assembly of a type that is not constructed. */
static int reflection_assembly_text(xxemul_dotnet_vm *vm, const char *name, char *text, size_t size)
{
    static const char *const names[] = {"mscorlib", "System", "System.Core", "System.Xml", "System.Xml.Linq", "System.Numerics"};
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    char open[512];
    unsigned index;
    if (!library_find(name) && (snprintf(open, sizeof(open), "%s<>", name), !xxemul_dotnet_library_find_generic(open)) && reflection_local_type(program, name)) {
        const xxemul_dotnet_assembly_info *own = xxemul_dotnet_assembly_identity(program);
        if (!own || !own->name || (own->culture && *own->culture) || own->public_key_size) return 0;
        return (size_t)snprintf(text, size, "%s, Version=%u.%u.%u.%u, Culture=neutral, PublicKeyToken=null", own->name, own->major, own->minor,
                                own->build, own->revision) < size;
    }
    if (library_find(name)) index = library_find(name)->flags >> 24;
    else {
        const xxemul_dotnet_library_generic *generic;
        if ((size_t)snprintf(open, sizeof(open), "%s<>", name) >= sizeof(open)) return 0;
        generic = xxemul_dotnet_library_find_generic(open);
        if (!generic) return 0;
        index = generic->flags >> 24;
    }
    return index < sizeof(names) / sizeof(*names) &&
           (size_t)snprintf(text, size, "%s, Version=4.0.0.0, Culture=neutral, PublicKeyToken=b77a5c561934e089", names[index]) < size;
}

/* Type.FullName of "A<B,C>[]", with the assembly also AssemblyQualifiedName. Returns the end of the type or NULL. */
static const char *reflection_full_name(xxemul_dotnet_vm *vm, custom_output *out, const char *name, int qualified, unsigned depth)
{
    char base[512], assembly[512];
    size_t length = strcspn(name, "<>,[&*");
    if (depth > 32 || length >= sizeof(base)) return NULL;
    memcpy(base, name, length);
    base[length] = 0;
    custom_append(out, base, length);
    name += length;
    if (*name == '<') {
        custom_append(out, "[", 1);
        do {
            custom_append(out, *name == '<' ? "[" : ",[", *name == '<' ? 1 : 2);
            name = reflection_full_name(vm, out, name + 1, 1, depth + 1);
            if (!name) return NULL;
            custom_append(out, "]", 1);
        } while (*name == ',');
        if (*name++ != '>') return NULL;
        custom_append(out, "]", 1);
    }
    while (*name == '[' || *name == '&' || *name == '*') {
        size_t n = *name == '[' ? strcspn(name, "]") + 1 : 1;
        custom_append(out, name, n);
        name += n;
    }
    if (qualified) {
        if (!reflection_assembly_text(vm, base, assembly, sizeof(assembly))) return NULL;
        custom_append(out, ", ", 2);
        custom_append(out, assembly, strlen(assembly));
    }
    return name;
}

static xxemul_status reflection_type_name_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, int qualified, xxemul_dotnet_value *out)
{
    custom_output text = {.host = h};
    char *result;
    size_t size;
    const char *end = reflection_full_name(vm, &text, name, qualified, 0);
    xxemul_status status = custom_finish(&text, &result, &size);
    if (status != XXEMUL_STATUS_OK) return status;
    status = end && !*end ? text_result(vm, result, size, out) :
             host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the assembly of %s is unknown", name);
    host_free(h, result, size + 1);
    return status;
}

/* "Map`2[TKey,TValue]" of the definition of a generic type. */
static xxemul_status reflection_open_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, char **text, size_t *size)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_class *type = reflection_local_type(program, name);
    custom_output out = {.host = h};
    custom_append(&out, name, strlen(name));
    custom_append(&out, "[", 1);
    if (type) {
        unsigned number;
        for (number = 0; number < type->is_generic; ++number) {
            uint32_t row = type->first_generic_param;
            while (row && program->generic_params[row - 1].number != number) row = program->generic_params[row - 1].next;
            if (!row) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (number) custom_append(&out, ",", 1);
            custom_append(&out, program->generic_params[row - 1].name, strlen(program->generic_params[row - 1].name));
        }
    } else {
        char open[256];
        const xxemul_dotnet_library_generic *generic;
        snprintf(open, sizeof(open), "%s<>", name);
        generic = xxemul_dotnet_library_find_generic(open);
        if (!generic) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the type parameters of %s are unknown", name);
        custom_append(&out, generic->parameters, strlen(generic->parameters));
    }
    custom_append(&out, "]", 1);
    return custom_finish(&out, text, size);
}

/* What the metadata or the table of the library says about a type. */
typedef struct reflection_shape {
    const xxemul_dotnet_class *definition;
    const library_type *library;
    const xxemul_dotnet_library_generic *generic;
    char suffix; /* ], & or * */
    int open, value_type, enumeration, interface, abstract, sealed;
    unsigned attributes; /* TypeAttributes */
} reflection_shape;

static int reflection_shape_of(xxemul_dotnet_vm *vm, const char *name, reflection_shape *shape)
{
    size_t length = strlen(name);
    unsigned flags = 0;
    const char *parent = NULL;
    memset(shape, 0, sizeof(*shape));
    if (!length) return 0;
    if (name[length - 1] == ']' || name[length - 1] == '&' || name[length - 1] == '*') {
        shape->suffix = name[length - 1];
        shape->sealed = shape->suffix == ']';
        shape->attributes = shape->sealed ? 0x2101u : 0;
        return 1;
    }
    shape->open = strchr(name, '`') && !strchr(name, '<');
    shape->definition = reflection_class(vm, name);
    if (shape->definition) {
        flags = shape->definition->flags;
        shape->enumeration = shape->definition->enum_kind != 0;
        shape->value_type = shape->definition->is_value_type || shape->enumeration;
    } else {
        char open[256];
        if (shape->open) snprintf(open, sizeof(open), "%s<>", name);
        shape->generic = xxemul_dotnet_library_find_generic(shape->open ? open : name);
        if (!shape->generic && !(shape->library = library_find(name))) return 0;
        flags = (shape->generic ? shape->generic->flags : shape->library->flags) & 0xffffffu; /* Without the assembly. */
        parent = shape->generic ? shape->generic->parent : library_parent(shape->library) ? library_parent(shape->library)->name : NULL;
        shape->enumeration = parent && !strcmp(parent, "System.Enum");
        shape->value_type = shape->enumeration || (parent && !strcmp(parent, "System.ValueType") && strcmp(name, "System.Enum"));
    }
    shape->attributes = shape->definition ? flags : (flags & ~7u) | (memchr(name, '+', strcspn(name, "<")) ? 2u : 1u);
    shape->interface = (flags & 0x20) != 0;
    shape->abstract = (flags & 0x80) != 0;
    shape->sealed = (flags & 0x100) != 0;
    return 1;
}

static xxemul_status reflection_interfaces(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value *out)
{
    const char *levels[64], *found[256], *at = name;
    size_t depth = 0, count = 0, i, j;
    uint32_t array;
    xxemul_dotnet_root root;
    xxemul_status status;
    while (at && reflection_class(vm, at)) {
        if (depth == sizeof(levels) / sizeof(*levels)) return XXEMUL_STATUS_LIMIT_REACHED;
        levels[depth++] = at;
        if (reflection_class(vm, at)->flags & 0x20) { at = NULL; break; }
        status = xxemul_dotnet_vm_base_type(vm, at, &at);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    /* The table does not keep the order of the library. */
    if (!depth || (at && strcmp(at, "System.Object") && strcmp(at, "System.ValueType")))
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the order of the interfaces of %s is unknown", at ? at : name);
    while (depth--) {
        for (i = 0;; ++i) {
            const char *interface;
            status = xxemul_dotnet_vm_interface(vm, levels[depth], i, &interface);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!interface) break;
            for (j = 0; j < count && strcmp(found[j], interface); ++j) {}
            if (j < count) continue;
            if (count == sizeof(found) / sizeof(*found)) return XXEMUL_STATUS_LIMIT_REACHED;
            found[count++] = interface;
        }
    }
    status = xxemul_dotnet_vm_new_array(vm, "System.Type", count, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
    for (i = 0; i < count && status == XXEMUL_STATUS_OK; ++i) {
        xxemul_dotnet_value type;
        status = bcl_type_object(h, vm, found[i], &type);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, type);
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    return status;
}

static xxemul_status reflection_named(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *a, size_t length, const char *b, xxemul_dotnet_value *out)
{
    size_t size = length + strlen(b) + 1;
    char *text = host_alloc(h, size);
    xxemul_status status;
    if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
    memcpy(text, a, length);
    memcpy(text + length, b, strlen(b) + 1);
    status = bcl_type_object(h, vm, text, out);
    host_free(h, text, size);
    return status;
}

/* Type.GetType. A name without an assembly is one of the program or of mscorlib. */
static xxemul_status reflection_get_type(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                         const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t length, name_length;
    const char *name = get_string(vm, a[0], &length);
    const library_type *library;
    char text[512];
    if (!name) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "typeName");
    if ((count == 3 && a[2].bits) || (count > 1 && strncmp(m->signature, "(System.String,System.Boolean", 29)) ||
        memchr(name, 0, length) || strpbrk(name, "[]&*`\\") || length >= sizeof(text)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    name_length = strcspn(name, ",");
    memcpy(text, name, name_length);
    text[name_length] = 0;
    /* The assembly in a qualified name is trusted only for the library. */
    if (reflection_local_type(program, text) && name[name_length] != ',') return bcl_type_object(h, vm, text, out);
    library = library_find(text);
    if (name[name_length] == ',' && (!library || strncmp(name + name_length + strspn(name + name_length, ", "), "mscorlib", 8)))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* The table does not know the assembly, and only mscorlib is searched. */
    if (library && name[name_length] != ',') {
        static const char *const core[] = {
            "System.Object", "System.String", "System.Decimal", "System.DateTime", "System.TimeSpan", "System.Guid", "System.Exception",
            "System.Math", "System.Console", "System.Version", "System.Convert", "System.Environment", "System.Random", "System.Type",
            "System.Array", "System.Enum", "System.Delegate", "System.ValueType", "System.Attribute", "System.Void", "System.DayOfWeek",
            "System.ArgumentException", "System.InvalidOperationException", "System.FormatException", "System.IDisposable", "System.Action",
            "System.Text.StringBuilder", "System.Text.Encoding", "System.IO.File", "System.IO.Path", "System.IO.Directory", "System.IO.Stream",
            "System.IO.MemoryStream", "System.Collections.ArrayList", "System.Collections.Hashtable", "System.Threading.Thread",
            "System.Reflection.Assembly", "System.Reflection.MethodInfo"};
        size_t i;
        for (i = 0; i < sizeof(core) / sizeof(*core) && strcmp(core[i], text); ++i) {}
        if (i == sizeof(core) / sizeof(*core) && !xxemul_dotnet_primitive_type(text)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (library) return bcl_type_object(h, vm, library->name, out);
    if (count > 1 && a[1].bits) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* The message names the assembly. */
    *out = object_value(0);
    return XXEMUL_STATUS_OK;
}

/* Members of Type that reflection_lookup does not handle. */
static xxemul_status reflection_type_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                          const char *type, const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *open = strchr(type, '<');
    size_t length = strlen(type), i;
    reflection_shape shape;
    int answer = -1;
    if (count == 2 && !strcmp(name, "MakeGenericType")) {
        dynamic_arena arena = {0};
        const char **names;
        size_t arguments;
        unsigned arity = strchr(type, '`') ? (unsigned)strtoul(strrchr(type, '`') + 1, NULL, 10) : 0;
        xxemul_dotnet_type closed;
        xxemul_status status = reflection_type_names(h, vm, &arena, a[1], a[1].bits ? NULL : "instantiation", &names, &arguments);
        char *text = NULL;
        if (status == XXEMUL_STATUS_OK && (!arity || open)) {
            char message[512];
            snprintf(message, sizeof(message), "%s is not a GenericTypeDefinition. MakeGenericType may only be called on a type for which Type.IsGenericTypeDefinition is true.", type);
            closed_type_brackets(message, strlen(message));
            status = xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", message, NULL);
        }
        if (status == XXEMUL_STATUS_OK && arguments != arity)
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "The number of generic arguments provided doesn't equal the arity of the generic type definition.", "instantiation");
        if (status == XXEMUL_STATUS_OK) {
            size_t size = length + 3;
            for (i = 0; i < arguments; ++i) size += strlen(names[i]) + 1;
            text = dynamic_keep(&arena, size);
            if (!text) status = XXEMUL_STATUS_LIMIT_REACHED;
            else {
                strcat(strcpy(text, type), "<");
                for (i = 0; i < arguments; ++i) strcat(strcat(text, i ? "," : ""), names[i]);
                strcat(text, ">");
                status = dynamic_type_named(vm, &arena, text, &closed) ? bcl_type_object(h, vm, closed.name, out) :
                         host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "cannot construct %s", text);
            }
        }
        dynamic_release(&arena);
        return status;
    }
    if (count == 1 && !strcmp(name, "MakeArrayType")) return reflection_named(h, vm, type, length, "[]", out);
    if (count == 1 && !strcmp(name, "MakeByRefType")) return reflection_named(h, vm, type, length, "&", out);
    if (count == 2 && !strcmp(name, "IsInstanceOfType")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
        if (!a[1].bits) return XXEMUL_STATUS_OK;
        answer = xxemul_dotnet_vm_object_is(vm, (uint32_t)a[1].bits, type);
        if (!answer) {
            /* An int? boxes as an int. */
            const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, type);
            if (closed && collection_nullable(closed)) answer = !strcmp(closed->arguments->name, xxemul_dotnet_vm_object_type(vm, (uint32_t)a[1].bits));
        }
        if (answer < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        out->bits = (unsigned)answer;
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "GetNestedType")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!reflection_shape_of(vm, type, &shape)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 2 && !strcmp(name, "IsSubclassOf")) {
        const bcl_object *other = lookup(h, vm, (uint32_t)a[1].bits);
        reflection_shape base;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "type");
        if (!other || other->kind != BCL_TYPE || !other->name || !reflection_shape_of(vm, other->name, &base)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        /* Array variance does not make a base class. */
        if (base.suffix || base.interface || !strcmp(type, other->name)) answer = 0;
        else if (!strcmp(other->name, "System.Object")) answer = 1; /* Also of an interface. */
        else answer = shape.interface ? 0 : xxemul_dotnet_vm_type_is(vm, type, other->name);
    } else if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else if (!strcmp(name, "get_IsArray")) answer = shape.suffix == ']';
    else if (!strcmp(name, "get_IsByRef")) answer = shape.suffix == '&';
    else if (!strcmp(name, "get_IsPointer")) answer = shape.suffix == '*';
    else if (!strcmp(name, "get_HasElementType")) answer = shape.suffix != 0;
    else if (!strcmp(name, "get_IsValueType")) answer = shape.value_type;
    else if (!strcmp(name, "get_IsEnum")) answer = shape.enumeration;
    else if (!strcmp(name, "get_IsInterface")) answer = shape.interface;
    else if (!strcmp(name, "get_IsClass")) answer = !shape.interface && !shape.value_type;
    else if (!strcmp(name, "get_IsPrimitive")) answer = xxemul_dotnet_primitive_type(type) != 0;
    else if (!strcmp(name, "get_IsGenericTypeDefinition") || !strcmp(name, "get_ContainsGenericParameters")) answer = shape.open;
    else if (!strcmp(name, "get_IsGenericType")) answer = !shape.suffix && strchr(type, '`') != NULL;
    else if (!strcmp(name, "get_IsSealed")) answer = shape.sealed;
    else if (!strcmp(name, "get_IsAbstract")) answer = shape.abstract;
    else if (!strcmp(name, "get_Attributes")) answer = (int)shape.attributes;
    else if (!strcmp(name, "get_IsSerializable"))
        answer = (shape.attributes & 0x2000) || shape.enumeration || (!shape.suffix && xxemul_dotnet_vm_type_is(vm, type, "System.Delegate") == 1);
    else if (!strcmp(name, "get_IsAnsiClass")) answer = !(shape.attributes & 0x30000);
    else if (!strcmp(name, "get_IsUnicodeClass")) answer = (shape.attributes & 0x30000) == 0x10000;
    else if (!strcmp(name, "get_IsAutoClass")) answer = (shape.attributes & 0x30000) == 0x20000;
    else if (!strcmp(name, "get_IsAutoLayout")) answer = !(shape.attributes & 0x18);
    else if (!strcmp(name, "get_IsLayoutSequential")) answer = (shape.attributes & 0x18) == 8;
    else if (!strcmp(name, "get_IsExplicitLayout")) answer = (shape.attributes & 0x18) == 0x10;
    else if (!strcmp(name, "get_IsSpecialName")) answer = (shape.attributes & 0x400) != 0;
    else if (!strcmp(name, "get_IsImport")) answer = (shape.attributes & 0x1000) != 0;
    else if (!strcmp(name, "get_IsCOMObject") || !strcmp(name, "get_IsGenericParameter")) answer = 0;
    else if (!strcmp(name, "get_IsConstructedGenericType")) answer = !shape.suffix && strchr(type, '<') != NULL;
    else if (!strcmp(name, "get_IsMarshalByRef") || !strcmp(name, "get_IsContextful"))
        answer = !shape.suffix && xxemul_dotnet_vm_type_is(vm, type, name[6] == 'M' ? "System.MarshalByRefObject" : "System.ContextBoundObject") == 1;
    else if (shape.suffix && !strncmp(name, "get_IsNested", 12)) answer = 0;
    else if (!strcmp(name, "get_IsNestedAssembly")) answer = (shape.attributes & 7) == 5;
    else if (!strcmp(name, "get_IsNestedFamily")) answer = (shape.attributes & 7) == 4;
    else if (!strcmp(name, "get_IsNestedFamANDAssem")) answer = (shape.attributes & 7) == 6;
    else if (!strcmp(name, "get_IsNestedFamORAssem")) answer = (shape.attributes & 7) == 7;
    else if (shape.suffix == ']' && (!strcmp(name, "get_IsPublic") || !strcmp(name, "get_IsNotPublic"))) answer = name[6] == 'P';
    else if (!shape.suffix && !strcmp(name, "get_IsNested")) answer = memchr(type, '+', open ? (size_t)(open - type) : length) != NULL;
    else if (!shape.suffix && (!strcmp(name, "get_IsPublic") || !strcmp(name, "get_IsNotPublic") || !strcmp(name, "get_IsNestedPublic") ||
                               !strcmp(name, "get_IsNestedPrivate"))) {
        unsigned visibility = shape.definition ? shape.definition->flags & 7 : memchr(type, '+', open ? (size_t)(open - type) : length) ? 2 : 1;
        answer = visibility == (!strcmp(name, "get_IsPublic") ? 1u : !strcmp(name, "get_IsNotPublic") ? 0u : !strcmp(name, "get_IsNestedPublic") ? 2u : 3u);
    }
    if (answer >= 0) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)answer);
        return XXEMUL_STATUS_OK;
    }
    if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "get_BaseType")) {
        *out = object_value(0);
        if (shape.suffix == ']') return bcl_type_object(h, vm, "System.Array", out);
        if (shape.suffix || (shape.generic && !shape.generic->parent)) return XXEMUL_STATUS_OK;
        return shape.generic && !strchr(shape.generic->parent, '!') ? bcl_type_object(h, vm, shape.generic->parent, out) : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (!strcmp(name, "GetElementType")) {
        size_t end = length;
        *out = object_value(0);
        if (!shape.suffix) return XXEMUL_STATUS_OK;
        if (shape.suffix != ']') return reflection_named(h, vm, type, length - 1, "", out);
        while (end && type[--end] != '[') {}
        return reflection_named(h, vm, type, end, "", out);
    }
    if (!strcmp(name, "GetArrayRank")) {
        size_t rank = 1;
        if (shape.suffix != ']') return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Must be an array type.", NULL);
        for (i = length - 2; type[i] == ','; --i) ++rank;
        *out = value(XXEMUL_DOTNET_VALUE_I4, rank);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "GetGenericTypeDefinition")) {
        if (shape.suffix || !strchr(type, '`'))
            return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "This operation is only valid on generic types.", NULL);
        return reflection_named(h, vm, type, open ? (size_t)(open - type) : length, "", out);
    }
    if (!strcmp(name, "get_Namespace")) {
        size_t end = open ? (size_t)(open - type) : length, dot = 0;
        for (i = 0; i < end && type[i] != '+'; ++i) if (type[i] == '.') dot = i;
        *out = object_value(0);
        return dot ? text_result(vm, type, dot, out) : XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "get_DeclaringType") || !strcmp(name, "get_ReflectedType")) {
        for (i = open ? (size_t)(open - type) : length; i && type[i - 1] != '+'; --i) {}
        *out = object_value(0);
        if (shape.suffix || !i) return XXEMUL_STATUS_OK;
        return reflection_named(h, vm, type, i - 1, "", out);
    }
    if (!strcmp(name, "get_UnderlyingSystemType")) {
        *out = a[0];
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "GetInterfaces") && !shape.suffix && !shape.open) return reflection_interfaces(h, vm, type, out);
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* An accessor of an event has a special name. */
static int reflection_event_accessor(const xxemul_dotnet_program *program, const bcl_object *record)
{
    if (!record || record->kind != BCL_METHOD || !(program->methods[record->index].info.flags & 0x800)) return 0;
    return !strncmp(record->name, "add_", 4) || !strncmp(record->name, "remove_", 7);
}

/* The nested types that the flags and the name select, as an array of Type. */
static xxemul_status reflection_nested_types(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *type, unsigned flags,
                                             const char *requested, xxemul_dotnet_value *out, size_t *found)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const size_t length = strcspn(type, "<"), library_count = sizeof(library_types) / sizeof(*library_types);
    const int own = reflection_class(vm, type) != NULL, suffix = type[strlen(type) - 1] == ']';
    xxemul_dotnet_root root;
    xxemul_dotnet_value item;
    uint32_t array = 0;
    unsigned pass;
    size_t i, at = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!own && !suffix && (flags & REF_NONPUBLIC))
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the hidden nested types of %s are unknown", type);
    for (pass = 0; pass < 2 && status == XXEMUL_STATUS_OK; ++pass) {
        if (pass) {
            status = xxemul_dotnet_vm_new_array(vm, "System.Type", at, &array);
            if (status != XXEMUL_STATUS_OK) return status;
            xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
        }
        at = 0;
        for (i = 0; !suffix && status == XXEMUL_STATUS_OK && i < (own ? program->type_def_count : library_count); ++i) {
            const char *nested = own ? program->types[i].name : library_types[i].name;
            if (strncmp(nested, type, length) || nested[length] != '+' || strchr(nested + length + 1, '+') ||
                !(flags & (!own || (program->types[i].flags & 7) == 2 ? REF_PUBLIC : REF_NONPUBLIC)) ||
                (requested && !reflection_matches(flags, nested + length + 1, requested))) continue;
            if (pass) {
                status = bcl_type_object(h, vm, nested, &item);
                if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, at, item);
            }
            ++at;
        }
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    *out = object_value(array);
    *found = at;
    return status;
}

/* GetConstructors, GetConstructor and the lists with members of every kind. */
static xxemul_status reflection_member_lists(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                             const char *type, const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    dynamic_arena arena = {0};
    reflection_constructor *list = NULL;
    const char *name = m->name, *requested = NULL;
    unsigned flags = REF_PUBLIC | REF_INSTANCE;
    xxemul_dotnet_value parts[5] = {{0}}, item;
    xxemul_dotnet_root roots[6];
    size_t n = 0, i, rooted = 0, total = 0, at = 0, lengths[5] = {0}, part;
    uint32_t array;
    xxemul_status status = XXEMUL_STATUS_OK;
    static const bcl_kind kinds[] = {BCL_METHOD, BCL_CONSTANT, BCL_PROPERTY, BCL_FIELD};
    if (!strcmp(name, "GetConstructors") || !strcmp(name, "GetConstructor")) {
        size_t types_at = count == 2 ? 1 : count == 5 ? 3 : 0;
        if (name[14] == 's' && count == 2) flags = (unsigned)a[1].bits;
        else if (name[14] != 's' && types_at) { if (count == 5) flags = (unsigned)a[1].bits; }
        else if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count == 5 && a[2].bits) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* Another binder. */
        if (name[14] != 's') {
            const char **types;
            size_t type_count;
            status = reflection_type_names(h, vm, &arena, a[types_at], "types", &types, &type_count);
            if (status == XXEMUL_STATUS_OK) status = reflection_constructors(h, vm, &arena, type, flags, &list, &n);
            if (status != XXEMUL_STATUS_OK) goto done;
            i = reflection_select_constructor(vm, &arena, list, n, types, type_count);
            *out = object_value(0);
            if (i == SIZE_MAX - 1) status = xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.AmbiguousMatchException", "Ambiguous match found.", NULL);
            else if (i < n) status = reflection_constructor_object(h, vm, type, list + i, out);
            goto done;
        }
        status = reflection_constructors(h, vm, &arena, type, flags, &list, &n);
        if (status != XXEMUL_STATUS_OK) goto done;
        status = xxemul_dotnet_vm_new_array(vm, "System.Reflection.ConstructorInfo", n, &array);
        if (status != XXEMUL_STATUS_OK) goto done;
        xxemul_dotnet_vm_push_root(vm, roots + rooted++, object_value(array));
        for (i = 0; i < n && status == XXEMUL_STATUS_OK; ++i) {
            status = reflection_constructor_object(h, vm, type, list + i, &item);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, item);
        }
        if (status == XXEMUL_STATUS_OK) *out = object_value(array);
        goto done;
    }
    flags = REF_PUBLIC | REF_INSTANCE | REF_STATIC;
    if (count == 2 && !strcmp(name, "GetNestedTypes")) return reflection_nested_types(h, vm, type, (unsigned)a[1].bits, NULL, out, &n);
    if (count == 3 && !strcmp(name, "GetNestedType")) {
        size_t length;
        requested = get_string(vm, a[1], &length);
        if (!requested) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, NULL);
        status = reflection_nested_types(h, vm, type, (unsigned)a[2].bits, requested, &item, &n);
        *out = object_value(0);
        if (status != XXEMUL_STATUS_OK || !n) return status;
        if (n > 1) return xxemul_dotnet_vm_raise_detail(vm, "System.Reflection.AmbiguousMatchException", "Ambiguous match found.", NULL);
        return xxemul_dotnet_vm_array_get(vm, (uint32_t)item.bits, 0, out);
    }
    if (strcmp(name, "GetMembers") && strcmp(name, "GetMember")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "GetMember")) {
        size_t length;
        if (count < 2 || count > 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        requested = get_string(vm, a[1], &length);
        if (!requested) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "name");
        if (strchr(requested, '*')) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* A prefix. */
        if (count == 3) flags = (unsigned)a[2].bits;
    } else if (count == 2) flags = (unsigned)a[1].bits;
    else if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = reflection_constructors(h, vm, &arena, type, flags, &list, &n);
    if (requested && strcmp(requested, ".ctor")) n = 0;
    for (part = 0; part < 4 && status == XXEMUL_STATUS_OK; ++part) {
        if (part == 1) { total += n; continue; }
        status = reflection_members(h, vm, type, requested, flags, kinds[part], NULL, 1, parts + part);
        if (status != XXEMUL_STATUS_OK) break;
        xxemul_dotnet_vm_push_root(vm, roots + rooted++, parts[part]);
        status = xxemul_dotnet_vm_array_length(vm, (uint32_t)parts[part].bits, lengths + part);
        total += lengths[part];
    }
    if (status == XXEMUL_STATUS_OK) status = reflection_nested_types(h, vm, type, flags, requested, parts + 4, lengths + 4);
    if (status == XXEMUL_STATUS_OK) {
        xxemul_dotnet_vm_push_root(vm, roots + rooted++, parts[4]);
        total += lengths[4];
    }
    if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_array(vm, "System.Reflection.MemberInfo", total, &array);
    if (status == XXEMUL_STATUS_OK) xxemul_dotnet_vm_push_root(vm, roots + rooted++, object_value(array));
    for (part = 0; part < 5 && status == XXEMUL_STATUS_OK; ++part)
        for (i = 0; i < (part == 1 ? n : lengths[part]) && status == XXEMUL_STATUS_OK; ++i) {
            if (part == 1) status = reflection_constructor_object(h, vm, type, list + i, &item);
            else {
                status = xxemul_dotnet_vm_array_get(vm, (uint32_t)parts[part].bits, i, &item);
                if (status == XXEMUL_STATUS_OK && !part && reflection_event_accessor(program, lookup(h, vm, (uint32_t)item.bits)))
                    status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the events of %s in a list of members are unsupported", type);
            }
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, at++, item);
        }
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
done:
    while (rooted) xxemul_dotnet_vm_pop_root(vm, roots + --rooted);
    dynamic_release(&arena);
    return status;
}

/* The accessor of a property: get_ or set_. */
static xxemul_status reflection_accessor(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *property, int setter, int all,
                                         xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t index = setter ? property->position : property->index;
    *out = object_value(0);
    if (property->kind == BCL_FRAMEWORK_MEMBER) {
        const library_member *base = library_members + property->index, *members;
        size_t count, i, length = strlen(base->parameters), all_length = length + (setter ? strlen(base->result) + (length != 0) : 0);
        if (!(base->flags & (setter ? LIBRARY_WRITABLE : LIBRARY_READABLE)) || !dynamic_library(property->declaring_type, &members, &count))
            return XXEMUL_STATUS_OK;
        for (i = 0; i < count; ++i) {
            const library_member *item = members + i;
            if (item->kind != 'M' || strncmp(item->name, setter ? "set_" : "get_", 4) || strcmp(item->name + 4, base->name) ||
                strlen(item->parameters) != all_length || strncmp(item->parameters, base->parameters, length) ||
                (setter && strcmp(item->parameters + all_length - strlen(base->result), base->result)) ||
                (!setter && strcmp(item->result, base->result)) || (!all && (item->flags & 7) != 6)) continue;
            return reflection_library_object(h, vm, property->declaring_type, property->reflected_type, item, out);
        }
        return XXEMUL_STATUS_OK;
    }
    if (index == SIZE_MAX || (!all && (program->methods[index].info.flags & 7) != 6)) return XXEMUL_STATUS_OK;
    return reflection_method_object(h, vm, property->declaring_type, property->reflected_type, index, NULL, out);
}

static xxemul_status reflection_set_field(xxemul_dotnet_vm *vm, const bcl_object *record, xxemul_dotnet_value target, xxemul_dotnet_value item)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_field *field = program->fields + record->index;
    xxemul_dotnet_type type;
    xxemul_dotnet_value converted = {0};
    xxemul_dotnet_root root;
    xxemul_status status;
    if (field->flags & 0x40) return xxemul_dotnet_vm_raise_detail(vm, "System.FieldAccessException", "Cannot set a constant field.", NULL);
    if (!(field->flags & 0x10) && (status = reflection_field_target(vm, record, target)) != XXEMUL_STATUS_OK) return status;
    status = xxemul_dotnet_vm_member_type(vm, record->declaring_type, &field->type, &type);
    if (status == XXEMUL_STATUS_OK) status = reflection_convert(vm, &type, item, &converted);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, converted);
    if (!(field->flags & 0x10) && reflection_class(vm, record->declaring_type)->is_value_type)
        status = xxemul_dotnet_vm_box_address(vm, (uint32_t)target.bits, &target);
    if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_write_field(vm, record->declaring_type, record->index, target, converted);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

/* The calls that bcl_reflection_call leaves. */
static xxemul_status reflection_more(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                     const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *name = m->name;
    const bcl_object *record;
    size_t i;
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "System.Delegate")) return reflection_delegate_call(h, vm, m, a, count, out);
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if (!m->has_this) {
        if (!strcmp(m->type_name, "System.Activator") && !strcmp(name, "CreateInstance") && record && record->kind == BCL_TYPE && record->name &&
            (count == 1 || (count == 2 && !strcmp(m->signature, "(System.Type,System.Object[])System.Object"))))
            return reflection_create_instance(h, vm, record->name, count == 2 ? a[1] : object_value(0), out);
        if (!strcmp(m->type_name, "System.Type") && !strcmp(name, "GetType")) return reflection_get_type(h, vm, m, a, count, out);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (!record) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 1 && !strcmp(name, "get_MemberType")) {
        static const struct { bcl_kind kind; unsigned value; } kinds[] = {{BCL_METHOD, 8}, {BCL_PROPERTY, 16}, {BCL_FIELD, 4}};
        char kind = record->kind == BCL_FRAMEWORK_MEMBER ? library_members[record->index].kind : 0;
        *out = value(XXEMUL_DOTNET_VALUE_I4, kind == 'M' ? 8 : kind == 'P' ? 16 : kind == 'F' ? 4 : kind == 'C' ? 1 : 0);
        for (i = 0; i < 3; ++i) if (record->kind == kinds[i].kind) out->bits = kinds[i].value;
        if (record->kind == BCL_METHOD && record->name && *record->name == '.') out->bits = 1;
        if (record->kind == BCL_TYPE && record->name) out->bits = strchr(record->name, '+') ? 128 : 32;
        return out->bits ? XXEMUL_STATUS_OK : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (record->kind == BCL_PARAMETER) return reflection_parameter_call(h, vm, name, record, a, count, out);
    if (record->kind == BCL_TYPE && record->name && count == 1 && !strcmp(name, "get_AssemblyQualifiedName"))
        return reflection_type_name_text(h, vm, record->name, 1, out);
    if (record->kind == BCL_TYPE && record->name) {
        xxemul_status status = reflection_type_call(h, vm, m, record->name, a, count, out);
        return status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION && !strncmp(name, "Get", 3) ?
               reflection_member_lists(h, vm, m, xxemul_dotnet_vm_keep_name(vm, record->name), a, count, out) : status;
    }
    /* The questions about the attributes of a member. */
    if (count == 1 && (record->kind == BCL_METHOD || record->kind == BCL_FIELD || record->kind == BCL_FRAMEWORK_MEMBER) && record->declaring_type) {
        static const struct { const char *name; unsigned mask, value; char kind; } bits[] = {
            {"get_IsStatic", 0x10, 0x10, 0}, {"get_IsPublic", 7, 6, 0}, {"get_IsPrivate", 7, 1, 0}, {"get_IsFamily", 7, 4, 0}, {"get_IsAssembly", 7, 3, 0},
            {"get_IsVirtual", 0x40, 0x40, 'M'}, {"get_IsAbstract", 0x400, 0x400, 'M'}, {"get_IsFinal", 0x20, 0x20, 'M'}, {"get_IsSpecialName", 0x800, 0x800, 'M'},
            {"get_IsInitOnly", 0x20, 0x20, 'F'}, {"get_IsLiteral", 0x40, 0x40, 'F'}, {"get_IsFamilyAndAssembly", 7, 2, 0},
            {"get_IsFamilyOrAssembly", 7, 5, 0}, {"get_IsHideBySig", 0x80, 0x80, 'M'}, {"get_IsNotSerialized", 0x80, 0x80, 'F'},
            {"get_IsSpecialName", 0x200, 0x200, 'F'}, {"get_IsPinvokeImpl", 0x2000, 0x2000, 'F'}};
        const library_member *library = record->kind == BCL_FRAMEWORK_MEMBER ? library_members + record->index : NULL;
        unsigned flags = library ? library->flags : record->kind == BCL_FIELD ? program->fields[record->index].flags : program->methods[record->index].info.flags;
        char kind = library ? library->kind == 'C' ? 'M' : library->kind : record->kind == BCL_FIELD ? 'F' : 'M';
        for (i = 0; i < sizeof(bits) / sizeof(*bits); ++i) {
            if (strcmp(name, bits[i].name) || (bits[i].kind && bits[i].kind != kind)) continue;
            /* The table keeps only some of the attributes. */
            if (library && (bits[i].mask & ~(kind == 'F' ? 0x17u : 0x177u))) break;
            if (library && kind == 'F' && !strcmp(name, "get_IsInitOnly")) break;
            *out = value(XXEMUL_DOTNET_VALUE_I4, (flags & bits[i].mask) == bits[i].value);
            return XXEMUL_STATUS_OK;
        }
        if (!library && !strcmp(name, "get_Attributes")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, flags & 0xffffu);
            return XXEMUL_STATUS_OK;
        }
        if (kind == 'M' && !strcmp(name, "get_CallingConvention") && !library) {
            /* Standard, and HasThis for an instance method. */
            *out = value(XXEMUL_DOTNET_VALUE_I4, flags & 0x10 ? 1 : 0x21);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "get_IsConstructor") && kind == 'M') {
            *out = value(XXEMUL_DOTNET_VALUE_I4, library ? library->kind == 'C' : record->name && *record->name == '.');
            return XXEMUL_STATUS_OK;
        }
    }
    if (record->kind == BCL_PROPERTY || (record->kind == BCL_FRAMEWORK_MEMBER && library_members[record->index].kind == 'P')) {
        int setter = strstr(name, "Set") != NULL, all = count == 2 && a[1].bits;
        if ((!strcmp(name, "GetGetMethod") || !strcmp(name, "GetSetMethod")) && count <= 2) return reflection_accessor(h, vm, record, setter, all, out);
        if ((!strcmp(name, "get_GetMethod") || !strcmp(name, "get_SetMethod")) && count == 1) return reflection_accessor(h, vm, record, setter, 1, out);
        if (!strcmp(name, "GetAccessors") && count <= 2) {
            xxemul_dotnet_value found[2];
            size_t total = 0;
            uint32_t array;
            xxemul_status status = XXEMUL_STATUS_OK;
            for (i = 0; i < 2 && status == XXEMUL_STATUS_OK; ++i) {
                status = reflection_accessor(h, vm, record, (int)i, all, found + total);
                if (found[total].bits) ++total;
            }
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_array(vm, "System.Reflection.MethodInfo", total, &array);
            for (i = 0; i < total && status == XXEMUL_STATUS_OK; ++i) status = xxemul_dotnet_vm_array_set(vm, array, i, found[i]);
            if (status == XXEMUL_STATUS_OK) *out = object_value(array);
            return status;
        }
    }
    if (record->kind == BCL_FRAMEWORK_MEMBER) {
        const library_member *member = library_members + record->index;
        if (!strcmp(name, member->kind == 'P' ? "GetIndexParameters" : "GetParameters") && count == 1) return reflection_get_parameters(h, vm, record, out);
        if (member->kind == 'M' && !strcmp(name, "Invoke") && count == 3)
            return reflection_library_invoke(h, vm, record->declaring_type, member, "", a[1], a[2], NULL, out);
        if (member->kind == 'C' && !strcmp(name, "Invoke") && count == 2)
            return reflection_create(h, vm, record->declaring_type, SIZE_MAX, member, a[1], out);
        if (member->kind == 'P' && !strcmp(name, "GetValue") && (member->flags & LIBRARY_READABLE) && count >= 2 && count <= 3)
            return reflection_library_invoke(h, vm, record->declaring_type, member, "get_", a[1], count == 3 ? a[2] : object_value(0), NULL, out);
        if (member->kind == 'P' && !strcmp(name, "SetValue") && count >= 3 && count <= 4) {
            if (!(member->flags & LIBRARY_WRITABLE))
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Property set method not found.", NULL);
            return reflection_library_invoke(h, vm, record->declaring_type, member, "set_", a[1], count == 4 ? a[3] : object_value(0), a + 2, out);
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (record->kind == BCL_METHOD && !strcmp(name, "GetParameters") && count == 1) return reflection_get_parameters(h, vm, record, out);
    if (!record->module || record->module->program != program || !record->declaring_type) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->kind == BCL_FIELD && !strcmp(name, "SetValue") && count == 3) return reflection_set_field(vm, record, a[1], a[2]);
    if (record->kind == BCL_FIELD && !strcmp(name, "GetRawConstantValue") && count == 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->kind == BCL_PROPERTY) {
        if (!strcmp(name, "GetIndexParameters") && count == 1) return reflection_get_parameters(h, vm, record, out);
        if (!strcmp(name, "GetValue") && count == 3 && record->index != SIZE_MAX)
            return reflection_invoke(h, vm, record->declaring_type, record->index, a[1], a[2], NULL, out);
        if (!strcmp(name, "SetValue") && count >= 3 && count <= 4) {
            if (record->position == SIZE_MAX)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Property set method not found.", NULL);
            return reflection_invoke(h, vm, record->declaring_type, record->position, a[1], count == 4 ? a[3] : object_value(0), a + 2, out);
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (record->kind != BCL_METHOD) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "Invoke") && count == 3) return reflection_invoke_record(h, vm, record, a[1], a[2], out);
    if (!strcmp(name, "Invoke") && count == 2) return reflection_create(h, vm, record->declaring_type, record->index, NULL, a[1], out);
    if (!strcmp(name, "MakeGenericMethod") && count == 2) return reflection_make_method(h, vm, record, a[1], out);
    if (count == 1) {
        int arity = program->methods[record->index].signature.generic;
        int answer = !strcmp(name, "get_IsGenericMethod") ? arity != 0 :
                     !strcmp(name, "get_IsGenericMethodDefinition") || !strcmp(name, "get_ContainsGenericParameters") ? arity && !record->bytes : -1;
        if (answer >= 0) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)answer);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "get_ReturnType") && record->bytes) {
            dynamic_arena arena = {0};
            const xxemul_dotnet_method *method;
            xxemul_status status = reflection_method(vm, &arena, record, &method);
            dynamic_release(&arena);
            return status == XXEMUL_STATUS_OK ? bcl_type_object(h, vm, method->signature.return_type.name, out) : status;
        }
        if (!strcmp(name, "GetGenericArguments") && (!arity || record->bytes)) {
            dynamic_arena arena = {0};
            xxemul_dotnet_type *types = NULL;
            size_t n = 0;
            uint32_t array;
            xxemul_dotnet_root root;
            xxemul_status status = !arity || reflection_types(vm, &arena, (const char *)record->bytes, &types, &n) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_array(vm, "System.Type", n, &array);
            if (status == XXEMUL_STATUS_OK) {
                xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
                for (i = 0; i < n && status == XXEMUL_STATUS_OK; ++i) {
                    xxemul_dotnet_value item;
                    status = bcl_type_object(h, vm, types[i].name, &item);
                    if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, item);
                }
                xxemul_dotnet_vm_pop_root(vm, &root);
                *out = object_value(array);
            }
            dynamic_release(&arena);
            return status;
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
