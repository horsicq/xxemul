/* SPDX-License-Identifier: MIT */
/* The text of Exception.StackTrace: "   at Type.Method[T](Int32 x)" per method. */

/* Where the type arguments of a closed type such as "System.Lazy`1<T>" begin.
 * The names of the compiler such as <Main>b__0 stay. */
static size_t trace_definition(const char *name, size_t length)
{
    size_t at = length, level = 0;
    if (!length || name[length - 1] != '>' || !memchr(name, '`', length)) return length;
    while (at--) {
        if (name[at] == '>') ++level;
        else if (name[at] == '<' && !--level) return at && memchr(name, '`', at) ? at : length;
    }
    return length;
}

/* The name of a type parameter, from the metadata or from a list "TKey,TValue". */
static void trace_parameter(custom_output *out, const xxemul_dotnet_program *program, uint32_t row, const char *names, unsigned long number)
{
    for (; row; row = program->generic_params[row - 1].next)
        if (program->generic_params[row - 1].number == number && program->generic_params[row - 1].name) {
            custom_append(out, program->generic_params[row - 1].name, strlen(program->generic_params[row - 1].name));
            return;
        }
    while (names && number--) {
        names = strchr(names, ',');
        if (names) ++names;
    }
    if (names) custom_append(out, names, strcspn(names, ",|"));
}

/* A frame inside the managed library that is linked to the program. A library method
 * that such a frame called belongs to it as well. */
static int trace_internal(const xxemul_dotnet_vm *vm, const xxemul_dotnet_program *program, uint32_t reference, size_t position)
{
    const xxemul_dotnet_method *method;
    uint32_t library;
    if (!program->library_method_begin) return 0;
    while ((method = xxemul_dotnet_vm_exception_frame(vm, reference, position, &library)) != NULL) {
        const size_t index = (size_t)(method - program->methods);
        if (index < program->library_method_begin) return 0;
        if (index < program->method_def_count) return 1;
        ++position;
    }
    return 0;
}

/* The method of the .NET Framework that a method of the managed library stands for. The class
 * Xx.System_Char replaces members of System.Char: an instance method has the object first,
 * "ctor" and "init" are constructors. Returns whether the first parameter is the object. */
static int trace_replaced(const xxemul_dotnet_method_info *method, xxemul_dotnet_method_info *original, char *buffer, size_t size)
{
    const char *type = method->type_name, *parameters = strchr(method->signature, '('), *end;
    size_t length, i, first, used;
    int self = 0;
    *original = *method;
    original->is_defined = 0;
    original->assembly_name = "mscorlib";
    if ((strncmp(type, "Xx.", 3) && strncmp(type, "Xs.", 3)) || !parameters || !(end = strrchr(parameters, ')'))) return 0;
    type += 3;
    length = strlen(type);
    first = dynamic_item_length(parameters + 1);
    if (length * 2 + strlen(parameters) + 24 > size) return 0;
    memcpy(buffer, type, length + 1);
    for (i = 0; i < length; ++i)
        if (buffer[i] == '_') buffer[i] = '.';
    /* The first parameter or the result has the exact name, with nested and generic types. */
    for (i = 0; i < length && i < first; ++i)
        if (type[i] != parameters[1 + i] && !(type[i] == '_' && strchr(".+", parameters[1 + i]))) break;
    if (i == length && strcmp(method->name, "ctor") && (i == first || (i + 1 == first && parameters[1 + i] == '&'))) {
        const library_member *members;
        size_t member_count, text = (size_t)(end - parameters) - 1;
        memcpy(buffer, parameters + 1, length);
        self = 1;
        /* String.CompareOrdinal(String, ...) is static. */
        if (dynamic_library(buffer, &members, &member_count))
            for (i = 0; i < member_count; ++i)
                if (members[i].kind == 'M' && (members[i].flags & 0x10) && !strcmp(members[i].name, method->name) &&
                    strlen(members[i].parameters) == text && !memcmp(members[i].parameters, parameters + 1, text)) self = 0;
    } else if (!strcmp(method->name, "ctor") && strlen(end + 1) == length) memcpy(buffer, end + 1, length);
    original->type_name = buffer;
    if (!strcmp(method->name, "ctor") || !strcmp(method->name, "init")) original->name = ".ctor";
    else if (!strncmp(method->name, "op_Explicit_", 12)) original->name = "op_Explicit";
    else if (!strncmp(method->name, "op_Implicit_", 12)) original->name = "op_Implicit";
    used = length + 1;
    buffer[used] = '(';
    strcpy(buffer + used + 1, parameters + 1 + (self ? first + (parameters[1 + first] == ',') : 0));
    original->signature = buffer + used;
    return self;
}

/* The row with the methods inside the .NET Framework for this exception of a library method. */
static uint32_t trace_library_row(xxemul_dotnet_vm *vm, uint32_t reference, const xxemul_dotnet_method_info *method)
{
    const size_t rows = sizeof(library_failures) / sizeof(*library_failures);
    const uint32_t first = xxemul_dotnet_library_failures(method), given = xxemul_dotnet_vm_exception_message(vm, reference);
    const char *type = xxemul_dotnet_vm_object_type(vm, reference), *text = given ? xxemul_dotnet_vm_get_string(vm, given, NULL) : NULL;
    const library_failure *row, *found = NULL;
    if (first == UINT32_MAX || !type) return 0;
    for (row = library_failures + first - 1; row < library_failures + rows && row->method == library_failures[first - 1].method; ++row) {
        if (strcmp(row->exception, type)) continue;
        if (!found) found = row;
        if (text && row->message && !strncmp(row->message, text, strcspn(row->message, "%"))) return (uint32_t)(row - library_failures) + 1;
    }
    return found ? (uint32_t)(found - library_failures) + 1 : 0;
}

static size_t exception_trace(custom_output *out, xxemul_dotnet_vm *vm, uint32_t reference, int separate)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_method *method;
    size_t position, written = 0;
    int inside = 0; /* the exception began in the library frames before this one */
    uint32_t library;
    for (position = 0; (method = xxemul_dotnet_vm_exception_frame(vm, reference, position, &library)) != NULL; ++position) {
        const char *type = method->info.type_name, *parameters = strchr(method->info.signature, '('), *names = NULL, *at, *name = method->info.name;
        const size_t index = (size_t)(method - program->methods);
        size_t type_length = trace_definition(type, strlen(type));
        const xxemul_dotnet_library_generic *generic = NULL;
        const xxemul_dotnet_class *owner = NULL;
        size_t i, count = method->signature.parameter_count;
        xxemul_dotnet_method_info original;
        char buffer[1024];
        int self = 0;
        if (trace_internal(vm, program, reference, position)) {
            /* One frame stands for the library: the method that the program called. */
            if (trace_internal(vm, program, reference, position + 1)) {
                inside = inside || !position;
                continue;
            }
            self = trace_replaced(&method->info, &original, buffer, sizeof(buffer));
            if (original.type_name != buffer) {
                /* A service of the emulator called the library: its own frame, the next one, stands for both. */
                const xxemul_dotnet_method *service = xxemul_dotnet_vm_exception_frame(vm, reference, position + 1, &library);
                if (service && !service->info.is_defined) {
                    inside = 1;
                    continue;
                }
                library = 0;
            }
            if (inside || !position) {
                /* The program may have called the method of a base class. */
                xxemul_dotnet_method_info base = original;
                const xxemul_dotnet_class *definition;
                library = trace_library_row(vm, reference, &base);
                while (!library && (definition = xxemul_dotnet_vm_class_named(vm, base.type_name)) != NULL && definition->extends_token &&
                       (base.type_name = xxemul_dotnet_type_name(program, definition->extends_token)) != NULL)
                    library = trace_library_row(vm, reference, &base);
            }
            inside = 0;
            type = original.type_name;
            name = original.name;
            type_length = trace_definition(type, strlen(type));
        } else if (inside) {
            if (!library) library = trace_library_row(vm, reference, &method->info);
            inside = 0;
        }
        if (library) {
            const library_failure *row = library_failures + library - 1;
            const int narrow = (program->managed_pointer_size ? program->managed_pointer_size : program->pointer_size) == 4;
            const uint16_t *line = library_trace_index + (narrow ? row->narrow : row->wide);
            for (i = 0; line[i]; ++i) {
                if (separate || written++) custom_append(out, "\r\n", 2);
                custom_append(out, "   at ", 6);
                custom_append(out, library_trace_lines[line[i]], strlen(library_trace_lines[line[i]]));
            }
            continue;
        }
        if (separate || written++) custom_append(out, "\r\n", 2);
        custom_append(out, "   at ", 6);
        for (i = 0; i < type_length; ++i) custom_append(out, type[i] == '+' ? "." : type + i, 1);
        custom_append(out, ".", 1);
        custom_append(out, name, strlen(name));
        if (method->info.is_defined) owner = xxemul_dotnet_vm_class_named(vm, type);
        else {
            const library_member *members;
            size_t member_count;
            generic = xxemul_dotnet_library_find_generic(type);
            if (parameters && dynamic_library(type, &members, &member_count)) {
                const size_t length = strcspn(parameters + 1, ")");
                for (i = 0; i < member_count; ++i)
                    if ((members[i].kind == 'M' || members[i].kind == 'C') && members[i].names &&
                        strlen(members[i].parameters) == length && !memcmp(members[i].parameters, parameters + 1, length) &&
                        (members[i].kind == 'C' ? !strcmp(method->info.name, ".ctor") : !strcmp(members[i].name, method->info.name)))
                        names = members[i].names;
            }
        }
        for (i = 0; i < (size_t)method->signature.generic; ++i) {
            custom_append(out, i ? "," : "[", 1);
            trace_parameter(out, program, method->info.is_defined ? method->first_generic_param : 0, names, (unsigned long)i);
        }
        if (i) custom_append(out, "]", 1);
        if (names && strchr(names, '|')) names = strchr(names, '|') + 1;
        custom_append(out, "(", 1);
        for (i = 0, at = parameters ? parameters + 1 : NULL; at && i < count; ++i) {
            const size_t length = dynamic_item_length(at);
            size_t core = length, begin, end;
            const xxemul_dotnet_parameter *row;
            const char *label;
            size_t size;
            while (core && strchr("&*[],", at[core - 1])) --core;
            end = trace_definition(at, core);
            for (begin = end; begin && at[begin - 1] != '.' && at[begin - 1] != '+'; --begin) {}
            if (self && !i) {
                at += length + 1;
                continue;
            }
            if (i > (size_t)self) custom_append(out, ", ", 2);
            if (at[0] == '!') {
                const int own = at[1] == '!';
                const unsigned long number = strtoul(at + 1 + own, NULL, 10);
                if (method->info.is_defined)
                    trace_parameter(out, program, own ? method->first_generic_param : owner ? owner->first_generic_param : 0, NULL, number);
                else trace_parameter(out, program, 0, own ? NULL : generic ? generic->parameters : NULL, number);
            } else custom_append(out, at + begin, end - begin);
            custom_append(out, at + core, length - core);
            row = method->info.is_defined ? dynamic_parameter_row(program, index, i) : NULL;
            if (row && row->name) {
                custom_append(out, " ", 1);
                custom_append(out, row->name, strlen(row->name));
            } else if (names) {
                dynamic_library_parameter(names, i, &label, &size);
                custom_append(out, " ", 1);
                custom_append(out, label, size);
            }
            at += length + 1;
        }
        custom_append(out, ")", 1);
    }
    return position;
}
