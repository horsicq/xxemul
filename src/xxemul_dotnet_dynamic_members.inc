/* SPDX-License-Identifier: MIT */

/* Calls and member access of the runtime binder: overload resolution over
 * the methods of the program and of the library, generic methods, optional
 * and named arguments, indexers, constructors and delegates. */

enum { DYNAMIC_SIMPLE_NAME = 2, DYNAMIC_SPECIAL_NAME = 4, DYNAMIC_COMPOUND = 128, DYNAMIC_DISCARD = 256 };

/* Memory of one call site evaluation. */
typedef union dynamic_block {
    union dynamic_block *next;
    uint64_t align[2];
} dynamic_block;
typedef struct dynamic_arena {
    dynamic_block *blocks;
    int failed;
} dynamic_arena;

static void *dynamic_keep(dynamic_arena *arena, size_t size)
{
    dynamic_block *block = size < SIZE_MAX / 2 ? calloc(1, sizeof(*block) + size) : NULL;
    if (!block) {
        arena->failed = 1;
        return NULL;
    }
    block->next = arena->blocks;
    arena->blocks = block;
    return block + 1;
}

static void dynamic_release(dynamic_arena *arena)
{
    while (arena->blocks) {
        dynamic_block *next = arena->blocks->next;
        free(arena->blocks);
        arena->blocks = next;
    }
}

static char *dynamic_text(dynamic_arena *arena, const char *text, size_t size)
{
    char *copy = dynamic_keep(arena, size + 1);
    if (copy) memcpy(copy, text, size);
    return copy;
}

static char *dynamic_join(dynamic_arena *arena, const char *a, const char *b, const char *c, const char *d)
{
    size_t size = strlen(a) + strlen(b) + strlen(c) + strlen(d) + 1;
    char *text = dynamic_keep(arena, size);
    if (text) snprintf(text, size, "%s%s%s%s", a, b, c, d);
    return text;
}

/* The length of one type in a list of types. */
static size_t dynamic_item_length(const char *text)
{
    size_t i, depth = 0;
    for (i = 0; text[i]; ++i) {
        if (text[i] == '<' || text[i] == '[') ++depth;
        else if (depth && (text[i] == '>' || text[i] == ']')) --depth;
        else if (!depth && (text[i] == ',' || text[i] == '>' || text[i] == ')')) break;
    }
    return i;
}

static size_t dynamic_item_count(const char *text)
{
    size_t count = 0;
    if (!*text || *text == ')' || *text == '>') return 0;
    for (;;) {
        ++count;
        text += dynamic_item_length(text);
        if (*text != ',') return count;
        ++text;
    }
}

static int dynamic_is_structure(xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_library_generic *generic = xxemul_dotnet_library_find_generic(name);
    size_t length = strcspn(name, "<"), i;
    for (i = 0; i < program->type_def_count; ++i)
        if (!strncmp(program->types[i].name, name, length) && !program->types[i].name[length]) return program->types[i].is_value_type;
    return generic ? generic->parent && !strcmp(generic->parent, "System.ValueType") : xxemul_dotnet_framework_generic_struct(name);
}

/* The type with this name. Construct it if the program did not use it yet. */
static int dynamic_type_named(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *name, xxemul_dotnet_type *type)
{
    const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, name);
    const char *open = strchr(name, '<'), *tick = strchr(name, '`');
    size_t length = strlen(name);
    if (closed) {
        *type = *closed;
        return 1;
    }
    if (length && name[length - 1] == '>' && tick && open && tick < open) {
        size_t count = dynamic_item_count(open + 1), i;
        xxemul_dotnet_type *arguments = dynamic_keep(arena, count * sizeof(*arguments));
        const char *at = open + 1, *base = dynamic_text(arena, name, (size_t)(open - name));
        if (!arguments || !base || count > UINT16_MAX) return 0;
        for (i = 0; i < count; ++i) {
            size_t size = dynamic_item_length(at);
            const char *item = dynamic_text(arena, at, size);
            if (!item || !dynamic_type_named(vm, arena, item, arguments + i)) return 0;
            at += size + 1;
        }
        if (xxemul_dotnet_vm_construct_type(vm, base, dynamic_is_structure(vm, name) ? 17 : 18, arguments, (uint16_t)count, &closed) !=
            XXEMUL_STATUS_OK) return 0;
        *type = *closed;
        return 1;
    }
    if (!(name = xxemul_dotnet_vm_keep_name(vm, name))) return 0;
    *type = xxemul_dotnet_vm_named_type(vm, name);
    if (length && name[length - 1] == '&') type->element_type = 16;
    if (length && name[length - 1] == ']') type->element_type = 29;
    return 1;
}

/* Put the arguments of a generic method into a text with !!0, !!1, ... */
static const char *dynamic_substitute(dynamic_arena *arena, const char *text, const xxemul_dotnet_type *types, size_t count)
{
    size_t size = strlen(text) + 1, longest = 0, holes = 0, i;
    const char *at;
    char *result, *out;
    if (!strstr(text, "!!")) return text;
    for (i = 0; i < count; ++i) if (strlen(types[i].name) > longest) longest = strlen(types[i].name);
    for (at = text; *at; ++at) holes += *at == '!';
    out = result = dynamic_keep(arena, size + holes * longest);
    if (!result) return NULL;
    while (*text) {
        size_t number = 0;
        if (text[0] != '!' || text[1] != '!') {
            *out++ = *text++;
            continue;
        }
        for (text += 2; *text >= '0' && *text <= '9'; ++text) number = number * 10 + (size_t)(*text - '0');
        if (number >= count) return NULL;
        memcpy(out, types[number].name, strlen(types[number].name));
        out += strlen(types[number].name);
    }
    return result;
}

/* The base class for a member lookup. Interfaces lead to System.Object:
 * like the real binder, the lookup does not see the base interfaces. */
static xxemul_status dynamic_parent(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *owner, const char **parent)
{
    const xxemul_dotnet_library_generic *generic;
    const library_type *library;
    size_t length = strlen(owner);
    *parent = NULL;
    if (!strcmp(owner, "System.Object")) return XXEMUL_STATUS_OK;
    if (dynamic_is_interface(vm, owner)) {
        *parent = "System.Object";
        return XXEMUL_STATUS_OK;
    }
    if (dynamic_class(vm, owner)) return xxemul_dotnet_vm_base_type(vm, owner, parent);
    if (length && owner[length - 1] == ']') {
        *parent = "System.Array";
        return XXEMUL_STATUS_OK;
    }
    if ((generic = xxemul_dotnet_library_find_generic(owner)) != NULL && generic->parent) {
        char *closed = strchr(generic->parent, '!') ? xxemul_dotnet_library_close(generic->parent, owner) : NULL;
        *parent = closed ? dynamic_text(arena, closed, strlen(closed)) : generic->parent;
        free(closed);
        return arena->failed ? XXEMUL_STATUS_LIMIT_REACHED : XXEMUL_STATUS_OK;
    }
    library = library_find(owner);
    if (library && (library = library_parent(library)) != NULL) *parent = library->name;
    return XXEMUL_STATUS_OK;
}

/* The members that a library type declares. Returns 0 if they are unknown. */
static int dynamic_library(const char *owner, const library_member **members, size_t *count)
{
    const xxemul_dotnet_library_generic *generic = xxemul_dotnet_library_find_generic(owner);
    const library_type *library = generic ? NULL : library_find(owner);
    size_t length = strlen(owner);
    *count = 0;
    *members = library_members;
    if (length && owner[length - 1] == ']') return 1;
    if (generic && (generic->flags & LIBRARY_MEMBERS)) {
        *members = library_members + generic->member_begin;
        *count = generic->member_count;
        return 1;
    }
    /* A delegate declares only Invoke and two methods for asynchronous calls. */
    if (generic) return generic->parent && !strcmp(generic->parent, "System.MulticastDelegate");
    if (!library) return 0;
    if (!(library->flags & LIBRARY_MEMBERS)) return library->parent >= 0 && !strcmp(library_parent(library)->name, "System.MulticastDelegate");
    *members = library_members + library->member_begin;
    *count = library->member_count;
    return 1;
}

static const char *dynamic_library_text(dynamic_arena *arena, const char *pattern, const char *owner)
{
    char *closed;
    const char *text;
    if (!strchr(pattern, '!') || !strchr(owner, '<')) return pattern;
    closed = xxemul_dotnet_library_close(pattern, owner);
    text = closed ? dynamic_text(arena, closed, strlen(closed)) : NULL;
    free(closed);
    return text;
}

/* One method, constructor or accessor that the binder can choose. */
typedef struct dynamic_method {
    const char *owner, *name;
    const xxemul_dotnet_method *method; /* Of the program, or NULL. */
    size_t index;
    uint32_t flags;
    const char *parameters, *result; /* The list of types ends at a bracket or at the end of the text. */
    size_t parameter_count, generic_count;
    xxemul_dotnet_type *generic, *types;
    const xxemul_dotnet_type **targets; /* The parameter of each argument. */
    size_t *positions;
    xxemul_dotnet_type *element; /* Of the params array. */
    const char *names, *generic_names; /* Of the parameters in the table of the library, of the type parameters. */
    int expanded, defaults, is_static, params, why;
} dynamic_method;
/* Why a method does not accept the arguments, a later one is closer to the goal. */
enum { DYNAMIC_FITS, DYNAMIC_COUNT, DYNAMIC_BAD_NAME, DYNAMIC_TWICE, DYNAMIC_ARITY, DYNAMIC_INFERENCE, DYNAMIC_TYPES };
static const xxemul_dotnet_type dynamic_int32 = {.element_type = 8, .name = "System.Int32", .supported = 1};

typedef struct dynamic_call_arguments {
    const dynamic_operand *operands;
    const xxemul_dotnet_value *items, *boxed;
    const unsigned *flags; /* Of CSharpArgumentInfo. */
    const char *const *names;
    size_t count;
    const xxemul_dotnet_type *types; /* Explicit type arguments. */
    size_t type_count;
} dynamic_call_arguments;
enum { DYNAMIC_REF = 8, DYNAMIC_OUT = 16 };

/* The row of a parameter of a method of the program. */
static const xxemul_dotnet_parameter *dynamic_parameter_row(const xxemul_dotnet_program *program, size_t index, size_t position)
{
    size_t row = program->methods[index].first_param;
    size_t end = index + 1 < program->method_def_count ? program->methods[index + 1].first_param : program->parameter_count + 1;
    for (; row && row < end && row <= program->parameter_count; ++row)
        if (program->parameters[row - 1].sequence == position + 1) return program->parameters + row - 1;
    return NULL;
}

/* The name of a parameter in the table of the library, and whether it is an out parameter. */
static int dynamic_library_parameter(const char *names, size_t position, const char **name, size_t *length)
{
    while (position--) {
        names += strcspn(names, ",");
        if (!*names) return 0;
        ++names;
    }
    *name = names;
    *length = strcspn(names, ",&");
    return names[*length] == '&';
}

/* Describe a method of the program for the binder: 1 yes, 0 it has too few parameters, -1 unknown. */
static int dynamic_program_method(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *owner, const char *name, size_t index, size_t extra,
                                  dynamic_method *candidate)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_method *method = program->methods + index;
    const char *result;
    uint32_t row;
    *candidate = (dynamic_method){.owner = owner, .name = name, .index = index, .method = method, .names = "", .generic_names = ""};
    if (!method->signature.supported) return -1;
    if (method->signature.generic) {
        char *text = reflection_signature(vm, owner, method->info.signature);
        candidate->parameters = text ? dynamic_text(arena, text + 1, strlen(text + 1)) : NULL;
        free(text);
        if (!candidate->parameters) return -1;
        /* The last parameter comes first in the list. */
        for (row = method->first_generic_param; row; row = program->generic_params[row - 1].next)
            candidate->generic_names = dynamic_join(arena, program->generic_params[row - 1].name ? program->generic_params[row - 1].name : "",
                                                    row == method->first_generic_param ? "" : ",",
                                                    candidate->generic_names ? candidate->generic_names : "", "");
        if (!candidate->generic_names) return -1;
    } else {
        if (xxemul_dotnet_vm_member_method(vm, owner, index, &method) != XXEMUL_STATUS_OK) return -1;
        candidate->method = method;
        candidate->parameters = method->info.signature + 1;
    }
    result = candidate->parameters + strlen(candidate->parameters);
    while (result > candidate->parameters && result[-1] != ')') --result;
    candidate->result = result;
    candidate->flags = method->info.flags;
    candidate->is_static = !method->signature.has_this;
    candidate->generic_count = (size_t)method->signature.generic;
    candidate->parameter_count = method->signature.parameter_count;
    candidate->params = program->methods[index].params_array;
    if (candidate->parameter_count < extra) return 0;
    candidate->parameter_count -= extra;
    return 1;
}

static size_t dynamic_generic_count(const char *parameters, const char *result);

static int dynamic_library_method(dynamic_arena *arena, const char *owner, const char *name, const library_member *member, dynamic_method *candidate)
{
    const char *bar = strchr(member->names, '|');
    *candidate = (dynamic_method){.owner = owner, .name = name, .index = SIZE_MAX, .flags = member->flags, .is_static = (member->flags & 0x10) != 0,
                                  .names = bar ? bar + 1 : member->names, .generic_names = member->names, .params = (member->flags & 0x8000) != 0};
    candidate->parameters = dynamic_library_text(arena, member->parameters, owner);
    candidate->result = dynamic_library_text(arena, member->result, owner);
    if (!candidate->parameters || !candidate->result || !name) return -1;
    if (member->flags & LIBRARY_GENERIC) candidate->generic_count = dynamic_generic_count(candidate->parameters, candidate->result);
    candidate->parameter_count = dynamic_item_count(candidate->parameters);
    return 1;
}

static int dynamic_add_instance(const char *name, const char *definition, size_t length, const char **found)
{
    if (strncmp(name, definition, length) || name[strlen(name) - 1] != '>') return 1;
    if (*found && strcmp(*found, name)) return 0;
    *found = name;
    return 1;
}

/* Find the construction of a generic type among the bases and interfaces of
 * a type. definition ends with the bracket. Returns 0 if there are several. */
static int dynamic_instance(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *source, const char *definition, size_t length,
                            const char **found, unsigned depth)
{
    static const char *const vectors[] = {"IEnumerable`1", "ICollection`1", "IList`1", "IReadOnlyList`1", "IReadOnlyCollection`1"};
    const xxemul_dotnet_library_generic *generic = xxemul_dotnet_library_find_generic(source);
    const library_type *library = library_find(source);
    const char *parent, *suffix;
    size_t i, size = strlen(source);
    if (depth > 32 || !dynamic_add_instance(source, definition, length, found)) return 0;
    if (size > 2 && source[size - 1] == ']') {
        suffix = source + size - 2;
        if (*suffix != '[') return 1;
        for (i = 0; i < sizeof(vectors) / sizeof(*vectors); ++i) {
            const char *element = dynamic_text(arena, source, size - 2);
            char *head = dynamic_join(arena, "System.Collections.Generic.", vectors[i], "<", "");
            const char *name = element && head ? dynamic_join(arena, head, element, ">", "") : NULL;
            if (!name || !dynamic_add_instance(name, definition, length, found)) return 0;
        }
        return 1;
    }
    if (dynamic_class(vm, source)) {
        for (i = 0;; ++i) {
            const char *name;
            if (xxemul_dotnet_vm_interface(vm, source, i, &name) != XXEMUL_STATUS_OK) return 0;
            if (!name) break;
            if (!dynamic_instance(vm, arena, name, definition, length, found, depth + 1)) return 0;
        }
    } else if (generic) {
        for (i = 0; i < generic->interface_count; ++i) {
            const char *name = dynamic_library_text(arena, generic->interfaces[i], source);
            if (!name || !dynamic_add_instance(name, definition, length, found)) return 0;
        }
    } else if (library) {
        for (i = 0; i < library->interface_count; ++i)
            if (!dynamic_add_instance(library_interfaces[library->interface_begin + i], definition, length, found)) return 0;
    }
    if (dynamic_is_interface(vm, source)) return 1;
    if (dynamic_parent(vm, arena, source, &parent) != XXEMUL_STATUS_OK) return 0;
    return !parent || dynamic_instance(vm, arena, parent, definition, length, found, depth + 1);
}

enum { DYNAMIC_EXACT, DYNAMIC_LOWER, DYNAMIC_UPPER };
typedef struct dynamic_bound {
    struct dynamic_bound *next;
    size_t parameter;
    int kind;
    xxemul_dotnet_type type;
} dynamic_bound;

static char dynamic_variance(const xxemul_dotnet_program *program, const char *name, size_t argument)
{
    const xxemul_dotnet_library_generic *generic = xxemul_dotnet_library_find_generic(name);
    size_t length = strcspn(name, "<"), i;
    for (i = 0; i < program->type_def_count; ++i) {
        uint32_t row;
        if (strncmp(program->types[i].name, name, length) || program->types[i].name[length]) continue;
        for (row = program->types[i].first_generic_param; row; row = program->generic_params[row - 1].next)
            if (program->generic_params[row - 1].number == argument)
                return program->generic_params[row - 1].flags & 1 ? '+' : program->generic_params[row - 1].flags & 2 ? '-' : '=';
        return '=';
    }
    return generic && argument < strlen(generic->variance) ? generic->variance[argument] : '=';
}

/* Type inference of C#: relate the type of an argument to a parameter with
 * !!0, !!1, ... Returns 0 only when memory ends. */
static int dynamic_unify(xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *pattern, const char *source, int kind, dynamic_bound **bounds)
{
    size_t length = strlen(pattern), size = strlen(source), i, prefix;
    const char *instance = NULL, *a, *b;
    if (!strstr(pattern, "!!")) return 1;
    if (pattern[0] == '!' && strspn(pattern + 2, "0123456789") == length - 2) {
        dynamic_bound *bound = dynamic_keep(arena, sizeof(*bound));
        if (!bound || !dynamic_type_named(vm, arena, source, &bound->type)) return 0;
        bound->parameter = (size_t)strtoul(pattern + 2, NULL, 10);
        bound->kind = kind;
        bound->next = *bounds;
        *bounds = bound;
        return 1;
    }
    if (pattern[length - 1] == ']') {
        xxemul_dotnet_type type;
        size_t suffix = length - 1;
        const char *element, *inner;
        while (suffix && pattern[suffix] != '[') --suffix;
        suffix = length - suffix;
        if (size <= suffix || strcmp(source + size - suffix, pattern + length - suffix)) return 1;
        element = dynamic_text(arena, source, size - suffix);
        inner = dynamic_text(arena, pattern, length - suffix);
        if (!element || !inner || !dynamic_type_named(vm, arena, element, &type)) return 0;
        return dynamic_unify(vm, arena, inner, element, dynamic_value_type(vm, &type) ? DYNAMIC_EXACT : kind, bounds);
    }
    if (pattern[length - 1] != '>') return 1;
    prefix = strcspn(pattern, "<") + 1;
    if (kind == DYNAMIC_LOWER) {
        if (!dynamic_instance(vm, arena, source, pattern, prefix, &instance, 0)) return !arena->failed;
    } else if (!dynamic_add_instance(source, pattern, prefix, &instance)) return 1;
    if (!instance) return 1;
    a = pattern + prefix;
    b = instance + prefix;
    for (i = 0; *a && *b; ++i) {
        size_t left = dynamic_item_length(a), right = dynamic_item_length(b);
        char variance = dynamic_variance(xxemul_dotnet_vm_get_program(vm), instance, i);
        const char *inner = dynamic_text(arena, a, left), *argument = dynamic_text(arena, b, right);
        xxemul_dotnet_type type;
        int next = DYNAMIC_EXACT;
        if (!inner || !argument || !dynamic_type_named(vm, arena, argument, &type)) return 0;
        if (kind != DYNAMIC_EXACT && variance != '=' && !dynamic_value_type(vm, &type))
            next = (variance == '+') == (kind == DYNAMIC_LOWER) ? DYNAMIC_LOWER : DYNAMIC_UPPER;
        if (!dynamic_unify(vm, arena, inner, argument, next, bounds)) return 0;
        if (a[left] != ',' || b[right] != ',') break;
        a += left + 1;
        b += right + 1;
    }
    return 1;
}

static int dynamic_type_converts(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *from, const xxemul_dotnet_type *to)
{
    dynamic_operand operand = dynamic_typed(from);
    return !strcmp(from->name, to->name) || dynamic_argument_accepts(vm, &operand, to) == 1;
}

/* Choose the type argument from its bounds. */
static int dynamic_fix(xxemul_dotnet_vm *vm, const dynamic_bound *bounds, size_t parameter, xxemul_dotnet_type *type)
{
    const dynamic_bound *candidate, *other;
    const xxemul_dotnet_type *chosen = NULL;
    for (candidate = bounds; candidate; candidate = candidate->next) {
        if (candidate->parameter != parameter) continue;
        for (other = bounds; other; other = other->next) {
            if (other->parameter != parameter) continue;
            if (other->kind == DYNAMIC_EXACT ? strcmp(other->type.name, candidate->type.name) != 0 :
                other->kind == DYNAMIC_LOWER ? !dynamic_type_converts(vm, &other->type, &candidate->type) :
                                               !dynamic_type_converts(vm, &candidate->type, &other->type)) break;
        }
        if (other) continue;
        if (!chosen || (strcmp(chosen->name, candidate->type.name) && dynamic_type_converts(vm, chosen, &candidate->type)))
            chosen = &candidate->type;
    }
    if (!chosen) return 0;
    *type = *chosen;
    return 1;
}

/* The full name of the type of an argument as an expression. */
static const char *dynamic_operand_type(dynamic_arena *arena, const dynamic_operand *operand)
{
    return operand->nullable ? dynamic_join(arena, "System.Nullable`1<", operand->name, ">", "") : operand->name;
}

/* Match the arguments with the parameters and infer the type arguments.
 * 1: the method is applicable, 0: it is not, -1: unknown. */
static int dynamic_applicable(xxemul_dotnet_vm *vm, dynamic_arena *arena, dynamic_method *method, const dynamic_call_arguments *call)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    size_t count = call->count, n = method->parameter_count, i;
    const char **patterns = dynamic_keep(arena, (n + 1) * sizeof(*patterns));
    char *used = dynamic_keep(arena, n + 1);
    const char *at = method->parameters, *element = NULL;
    method->targets = dynamic_keep(arena, (count + 1) * sizeof(*method->targets));
    method->positions = dynamic_keep(arena, (count + 1) * sizeof(*method->positions));
    method->types = dynamic_keep(arena, (n + 1) * sizeof(*method->types));
    if (!patterns || !used || !method->targets || !method->positions || !method->types) return -1;
    method->defaults = 0;
    method->why = DYNAMIC_COUNT;
    if (!method->expanded && count > n) return 0;
    for (i = 0; i < count; ++i) {
        size_t position = method->expanded && i + 1 > n ? n - 1 : i;
        if (call->names && call->names[i]) {
            for (position = 0; position < n; ++position) {
                const xxemul_dotnet_parameter *row = method->method ? dynamic_parameter_row(program, method->index, position) : NULL;
                const char *given = call->names[i], *name = row ? row->name : "";
                size_t length = strlen(name);
                if (!method->method) (void)dynamic_library_parameter(method->names, position, &name, &length);
                if (length && length == strlen(given) && !strncmp(name, given, length)) break;
            }
            if (position == n || used[position]) {
                method->why = position == n ? DYNAMIC_BAD_NAME : DYNAMIC_TWICE;
                method->defaults = (int)i;
                return 0;
            }
        }
        method->positions[i] = position;
        used[position] = 1;
    }
    for (i = 0; i < n; ++i) {
        const xxemul_dotnet_parameter *row;
        size_t length = dynamic_item_length(at);
        if (!(patterns[i] = dynamic_text(arena, at, length))) return -1;
        at += length + 1;
        if (used[i] || (method->expanded && i + 1 == n)) continue;
        row = method->method ? dynamic_parameter_row(program, method->index, i) : NULL;
        if (!row || !(row->flags & 0x10)) return 0;
        method->defaults = 1;
    }
    if (method->expanded) {
        size_t length = strlen(patterns[n - 1]);
        if (length < 3 || strcmp(patterns[n - 1] + length - 2, "[]")) return 0;
        if (!(element = dynamic_text(arena, patterns[n - 1], length - 2))) return -1;
    }
    if (call->type_count && call->type_count != method->generic_count) {
        method->why = DYNAMIC_ARITY;
        return 0;
    }
    if (method->generic_count) {
        method->generic = dynamic_keep(arena, method->generic_count * sizeof(*method->generic));
        if (!method->generic) return -1;
        if (call->type_count) memcpy(method->generic, call->types, call->type_count * sizeof(*call->types));
        else {
            dynamic_bound *bounds = NULL;
            for (i = 0; i < count; ++i) {
                const char *pattern = element && method->positions[i] == n - 1 ? element : patterns[method->positions[i]];
                const char *source = call->operands[i].name ? dynamic_operand_type(arena, call->operands + i) : NULL;
                int kind = DYNAMIC_LOWER;
                size_t length = strlen(pattern);
                if (!source) continue;
                if (pattern[length - 1] == '&') {
                    if (!(pattern = dynamic_text(arena, pattern, length - 1))) return -1;
                    kind = DYNAMIC_EXACT;
                }
                if (!dynamic_unify(vm, arena, pattern, source, kind, &bounds)) return -1;
            }
            for (i = 0; i < method->generic_count; ++i)
                if (!dynamic_fix(vm, bounds, i, method->generic + i)) {
                    method->why = DYNAMIC_INFERENCE;
                    return arena->failed ? -1 : 0;
                }
        }
    }
    for (i = 0; i < n; ++i) {
        const char *name = dynamic_substitute(arena, patterns[i], method->generic, method->generic_count);
        if (!name || !dynamic_type_named(vm, arena, name, method->types + i)) return -1;
    }
    if (element) {
        element = dynamic_substitute(arena, element, method->generic, method->generic_count);
        method->element = dynamic_keep(arena, sizeof(*method->element));
        if (!element || !method->element || !dynamic_type_named(vm, arena, element, method->element)) return -1;
    }
    method->why = DYNAMIC_TYPES;
    for (i = 0; i < count; ++i) {
        const xxemul_dotnet_type *target = element && method->positions[i] == n - 1 ? method->element : method->types + method->positions[i];
        int accepts;
        method->targets[i] = target;
        if (strchr(target->name, '*')) return 0;
        if (call->flags[i] & (DYNAMIC_REF | DYNAMIC_OUT)) {
            const char *source = call->operands[i].name ? dynamic_operand_type(arena, call->operands + i) : "System.Object";
            size_t length = strlen(target->name);
            const xxemul_dotnet_parameter *row = method->method ? dynamic_parameter_row(program, method->index, method->positions[i]) : NULL;
            if (target->element_type != 16 || strlen(source) + 1 != length || strncmp(source, target->name, length - 1)) return 0;
            if (method->method && (row && (row->flags & 3) == 2) != ((call->flags[i] & DYNAMIC_OUT) != 0)) return 0;
            continue;
        }
        if (target->element_type == 16) return 0;
        accepts = dynamic_argument_accepts(vm, call->operands + i, target);
        if (accepts != 1) return accepts;
    }
    method->why = DYNAMIC_FITS;
    return 1;
}

/* A better function member: no argument prefers the other one and at least
 * one argument prefers this one. */
static int dynamic_better_method(xxemul_dotnet_vm *vm, const dynamic_method *a, const dynamic_method *b, const dynamic_call_arguments *call)
{
    size_t i;
    int better = 0, same = 1;
    for (i = 0; i < call->count; ++i) {
        int order = dynamic_prefers(vm, call->operands + i, a->targets[i], b->targets[i]);
        if (order < 0) return 0;
        if (order) better = 1;
        if (strcmp(a->targets[i]->name, b->targets[i]->name)) same = 0;
    }
    if (better || !same) return better;
    if (!a->generic_count != !b->generic_count) return !a->generic_count;
    if (a->expanded != b->expanded) return !a->expanded;
    if (a->expanded && a->parameter_count != b->parameter_count) return a->parameter_count > b->parameter_count;
    if (a->defaults != b->defaults) return !a->defaults;
    if (a->generic_count) {
        /* A list of T is more specific than T. */
        const char *left = a->parameters, *right = b->parameters;
        for (i = 0; i < a->parameter_count && i < b->parameter_count; ++i) {
            int open_left = left[0] == '!', open_right = right[0] == '!';
            if (open_left && !open_right) return 0;
            if (open_right && !open_left) better = 1;
            left += dynamic_item_length(left) + 1;
            right += dynamic_item_length(right) + 1;
        }
    }
    return better;
}

/* A method of the managed library, SIZE_MAX if it has none: of the class itself, or a static one of the class that
 * replaces members of a type, with the object as its first parameter. */
static size_t dynamic_linked_method(const xxemul_dotnet_program *program, dynamic_arena *arena, const char *owner, const char *name,
                                    const char *parameters, const char *result, const char *selector, int instance, int value_type)
{
    size_t i;
    char *replaced, *at;
    const char *first;
    if (!program->library_method_begin) return SIZE_MAX;
    for (i = program->library_method_begin; i < program->method_def_count; ++i)
        if (!strcmp(program->methods[i].info.selector, selector)) return i;
    if (strchr(owner, '<') || *name == '.') return SIZE_MAX;
    first = instance ? dynamic_join(arena, owner, value_type ? "&" : "", *parameters ? "," : "", "") : "";
    at = (char *)dynamic_join(arena, "Xx.", owner, "::", name);
    replaced = first && at ? (char *)dynamic_join(arena, at, "(", first, parameters) : NULL;
    replaced = replaced ? (char *)dynamic_join(arena, replaced, ")", result, "") : NULL;
    if (!replaced) return SIZE_MAX;
    for (at = replaced + 3; *at && *at != ':'; ++at)
        if (*at == '.' || *at == '+') *at = '_';
    for (i = program->library_method_begin; i < program->method_def_count; ++i)
        if (!strcmp(program->methods[i].info.selector, replaced)) return i;
    return SIZE_MAX;
}

/* Call a method of the library as a callvirt instruction does. */
static xxemul_status dynamic_library_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const char *owner,
                                            const char *name, const char *parameters, const char *result, uint32_t flags,
                                            xxemul_dotnet_value receiver, xxemul_dotnet_value boxed, xxemul_dotnet_value *args, size_t count,
                                            xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *signature = dynamic_join(arena, "(", parameters, ")", result);
    const char *selector = signature ? dynamic_join(arena, owner, "::", name, signature) : NULL;
    /* Some services read the parsed signature behind the description. */
    xxemul_dotnet_method service = {
        .info = {.assembly_name = "mscorlib", .type_name = owner, .name = name, .signature = signature, .selector = selector,
                 .flags = flags & 0x177, .has_this = !(flags & 0x10)},
        .signature = {.parameter_count = dynamic_item_count(parameters), .has_this = !(flags & 0x10), .supported = 1}};
    const xxemul_dotnet_method_info *info = &service.info;
    const char *at = parameters;
    size_t n;
    xxemul_dotnet_type type;
    xxemul_status status;
    uint32_t length;
    int32_t lower;
    service.signature.parameters = dynamic_keep(arena, (count + 1) * sizeof(type));
    if (!selector || !service.signature.parameters || service.signature.parameter_count != count ||
        !dynamic_type_named(vm, arena, owner, &type) || !dynamic_type_named(vm, arena, result, &service.signature.return_type))
        return XXEMUL_STATUS_LIMIT_REACHED;
    for (n = 0; n < count; ++n) {
        size_t size = dynamic_item_length(at);
        const char *item = dynamic_text(arena, at, size);
        if (!item || !dynamic_type_named(vm, arena, item, service.signature.parameters + n)) return XXEMUL_STATUS_LIMIT_REACHED;
        at += size + 1;
    }
    n = dynamic_linked_method(program, arena, owner, name, parameters, result, selector, info->has_this, dynamic_value_type(vm, &type) != 0);
    if (!info->has_this) {
        return n != SIZE_MAX ? xxemul_dotnet_vm_invoke_member_of(vm, owner, n, args + 1, count, out) :
                               bcl_dispatch(h, vm, info, args + 1, count, out);
    }
    args[0] = receiver;
    /* A class of the program can override the method. */
    if ((flags & 0x40) && boxed.bits) {
        const char *level = xxemul_dotnet_vm_object_type(vm, (uint32_t)boxed.bits);
        const xxemul_dotnet_class *class;
        while (level && (class = dynamic_class(vm, level)) != NULL) {
            size_t i;
            for (i = 0; i < program->method_def_count; ++i) {
                const xxemul_dotnet_method *method = program->methods + i;
                if (method->owner_token != class->token || !(method->info.flags & 0x40) || strcmp(method->info.name, name) ||
                    xxemul_dotnet_vm_member_method(vm, level, i, &method) != XXEMUL_STATUS_OK ||
                    strcmp(method->info.signature, signature)) continue;
                args[0] = boxed;
                return xxemul_dotnet_vm_invoke_member_of(vm, level, i, args, count + 1, out);
            }
            status = xxemul_dotnet_vm_base_type(vm, level, &level);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    if (!dynamic_value_type(vm, &type)) args[0] = boxed;
    else if (xxemul_dotnet_primitive_type(owner)) status = xxemul_dotnet_vm_unbox(vm, (uint32_t)boxed.bits, args);
    else if (receiver.kind == XXEMUL_DOTNET_VALUE_OBJECT) status = xxemul_dotnet_vm_box_address(vm, (uint32_t)receiver.bits, args);
    if (n != SIZE_MAX) return xxemul_dotnet_vm_invoke_member_of(vm, owner, n, args, count + 1, out);
    if (!strcmp(owner, "System.Array")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
        if (!count && (!strcmp(name, "get_Rank") || !strcmp(name, "get_Length") || !strcmp(name, "get_LongLength"))) {
            size_t rank = 0, total;
            while (xxemul_dotnet_vm_array_bounds(vm, (uint32_t)boxed.bits, rank, &length, &lower)) ++rank;
            if (xxemul_dotnet_vm_array_length(vm, (uint32_t)boxed.bits, &total) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            *out = value(!strcmp(name, "get_LongLength") ? XXEMUL_DOTNET_VALUE_I8 : XXEMUL_DOTNET_VALUE_I4,
                         !strcmp(name, "get_Rank") ? rank : total);
            return XXEMUL_STATUS_OK;
        }
        if (count == 1 && (!strcmp(name, "GetLength") || !strcmp(name, "GetLongLength") || !strcmp(name, "GetLowerBound") ||
                           !strcmp(name, "GetUpperBound"))) {
            if (args[1].bits > INT32_MAX || !xxemul_dotnet_vm_array_bounds(vm, (uint32_t)boxed.bits, (size_t)args[1].bits, &length, &lower))
                return xxemul_dotnet_vm_raise_type(vm, "System.IndexOutOfRangeException");
            if (!strcmp(name, "GetLongLength")) *out = value(XXEMUL_DOTNET_VALUE_I8, length);
            else out->bits = name[3] == 'L' && name[4] == 'e' ? length : (uint32_t)lower + (name[3] == 'U' ? length - 1u : 0u);
            return XXEMUL_STATUS_OK;
        }
    }
    return bcl_dispatch(h, vm, info, args, count + 1, out);
}

static xxemul_status dynamic_run_library_operator(xxemul_dotnet_vm *vm, const dynamic_library_operator *operator_, const xxemul_dotnet_value *args,
                                                  xxemul_dotnet_value *out)
{
    dynamic_arena arena = {0};
    xxemul_dotnet_value values[3] = {{0}};
    xxemul_status status;
    memcpy(values + 1, args, operator_->count * sizeof(*args));
    *out = object_value(0);
    status = dynamic_library_invoke(xxemul_dotnet_vm_bcl_context(vm), vm, &arena, operator_->owner, operator_->member->name, operator_->member->parameters,
                                    operator_->member->result, operator_->member->flags, object_value(0), object_value(0), values, operator_->count, out);
    dynamic_release(&arena);
    return status;
}

/* The parameters and the result of a delegate type. */
static int dynamic_delegate_shape(xxemul_dotnet_vm *vm, const char *name, dynamic_signature *shape)
{
    static const xxemul_dotnet_type event_arguments[] = {
        {.element_type = 0x1c, .name = "System.Object", .supported = 1}, {.element_type = 18, .name = "System.EventArgs", .supported = 1}};
    const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, name);
    memset(shape, 0, sizeof(*shape));
    if (!strcmp(name, "System.Action") || !strcmp(name, "System.Threading.ThreadStart")) return 1;
    if (!strcmp(name, "System.EventHandler") || !strcmp(name, "System.Threading.ParameterizedThreadStart")) {
        shape->parameters = event_arguments;
        shape->count = name[7] == 'E' ? 2 : 1;
        return 1;
    }
    if (closed && closed->argument_count == 1 && collection_type_is(name, "System.Predicate`1")) {
        shape->parameters = closed->arguments;
        shape->count = 1;
        shape->result = &collection_bool;
        return 1;
    }
    if (closed && closed->argument_count == 2 && collection_type_is(name, "System.Converter`2")) {
        shape->parameters = closed->arguments;
        shape->count = 1;
        shape->result = closed->arguments + 1;
        return 1;
    }
    return dynamic_signature_of(vm, name, shape);
}

typedef struct dynamic_list {
    dynamic_method *items;
    size_t count, capacity;
} dynamic_list;

/* Add a method that accepts the arguments in one of its two forms. */
static int dynamic_offer(xxemul_dotnet_vm *vm, dynamic_arena *arena, dynamic_list *list, dynamic_method *offered, const dynamic_call_arguments *call)
{
    dynamic_method method = *offered;
    int form;
    for (form = 0; form <= (method.params && method.parameter_count ? 1 : 0); ++form) {
        int accepts;
        method.expanded = form;
        accepts = dynamic_applicable(vm, arena, &method, call);
        if (accepts < 0) return 0;
        if (accepts || !form || method.why > offered->why) *offered = method;
        if (!accepts) continue;
        if (list->count == list->capacity) {
            size_t capacity = list->capacity ? list->capacity * 2 : 8;
            dynamic_method *items = dynamic_keep(arena, capacity * sizeof(*items));
            if (!items) return 0;
            if (list->count) memcpy(items, list->items, list->count * sizeof(*items));
            list->items = items;
            list->capacity = capacity;
        }
        list->items[list->count++] = method;
        break;
    }
    return 1;
}

/* Convert the arguments of a call to the parameters of the chosen method. args has room for one more value. */
static xxemul_status dynamic_bind(xxemul_dotnet_vm *vm, const dynamic_method *best, const dynamic_call_arguments *call,
                                  xxemul_dotnet_value *args, xxemul_dotnet_root *roots, size_t *rooted)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    xxemul_status status = XXEMUL_STATUS_OK;
    size_t i;
    for (i = 0; i < best->parameter_count; ++i) {
        size_t argument;
        xxemul_dotnet_value *slot = args + 1 + i;
        if (best->expanded && i + 1 == best->parameter_count) {
            uint32_t array;
            size_t length = 0, at = 0;
            for (argument = 0; argument < call->count; ++argument) length += best->positions[argument] == i;
            status = xxemul_dotnet_vm_new_array(vm, best->element->name, length, &array);
            if (status != XXEMUL_STATUS_OK) return status;
            *slot = object_value(array);
            xxemul_dotnet_vm_push_root(vm, &roots[(*rooted)++], *slot);
            for (argument = 0; argument < call->count; ++argument) {
                xxemul_dotnet_value item;
                if (best->positions[argument] != i) continue;
                status = dynamic_coerce(vm, call->operands + argument, call->boxed[argument], best->element, 0, &item);
                if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, at++, item);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            continue;
        }
        for (argument = 0; argument < call->count && best->positions[argument] != i; ++argument) {}
        if (argument == call->count)
            status = xxemul_dotnet_vm_default_argument(vm, dynamic_parameter_row(program, best->index, i), best->types + i, slot);
        else if (call->flags[argument] & (DYNAMIC_REF | DYNAMIC_OUT)) *slot = call->items[argument];
        else status = dynamic_coerce(vm, call->operands + argument, call->boxed[argument], best->types + i, 0, slot);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &roots[(*rooted)++], *slot);
    }
    return status;
}

enum { DYNAMIC_IS_TYPE = 1, DYNAMIC_IS_INDEXER = 2, DYNAMIC_IS_CONSTRUCTOR = 4 };

/* List`1 of the collections is List here. */
static const char *dynamic_simple_name(dynamic_arena *arena, const char *name)
{
    size_t length = strcspn(name, "`"), begin = length;
    const char *text;
    while (begin && name[begin - 1] != '.' && name[begin - 1] != '+') --begin;
    text = dynamic_text(arena, name + begin, length - begin);
    return text ? text : "";
}

static xxemul_status dynamic_void_error(xxemul_dotnet_vm *vm)
{
    dynamic_message message = {0};
    dynamic_print(&message, "Cannot implicitly convert type 'void' to 'object'");
    return dynamic_raise(vm, &message);
}

static int dynamic_is_accessor(const char *name)
{
    return !strncmp(name, "get_", 4) || !strncmp(name, "set_", 4) || !strncmp(name, "add_", 4) || !strncmp(name, "remove_", 7) ||
           !strncmp(name, "op_", 3);
}

/* A method as C# writes it, closed with the type arguments of the call. */
static void dynamic_put_method(dynamic_message *message, xxemul_dotnet_vm *vm, dynamic_arena *arena, const dynamic_method *method, int closed)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *at = method->parameters;
    size_t i, accessor = !strcmp(method->name, "get_Item") || !strcmp(method->name, "get_Chars") ||
                         !strcmp(method->name, "set_Item") || !strcmp(method->name, "set_Chars");
    if (!method->generic) closed = 0;
    dynamic_print(message, "%t.%s", method->owner, accessor ? "this" : !strcmp(method->name, ".ctor") ?
                  dynamic_simple_name(arena, !strcmp(method->owner, "System.String") ? "String" : method->owner) : method->name);
    for (i = 0; i < method->generic_count; ++i) {
        char hole[32];
        snprintf(hole, sizeof(hole), "!!%zu", i);
        dynamic_put(message, i ? "," : "<", 1);
        if (closed) dynamic_print(message, "%t", method->generic[i].name);
        else dynamic_put_type(message, hole, strlen(hole), method->generic_names);
    }
    if (method->generic_count) dynamic_put(message, ">", 1);
    dynamic_put(message, accessor ? "[" : "(", 1);
    for (i = 0; i < method->parameter_count; ++i) {
        size_t length = dynamic_item_length(at);
        if (i) dynamic_put(message, ", ", 2);
        if (length && at[length - 1] == '&') {
            const char *name;
            size_t size;
            const xxemul_dotnet_parameter *row = method->method ? dynamic_parameter_row(program, method->index, i) : NULL;
            int out = method->method ? row && (row->flags & 3) == 2 : dynamic_library_parameter(method->names, i, &name, &size);
            dynamic_print(message, out ? "out " : "ref ");
        }
        if (method->params && i + 1 == method->parameter_count) dynamic_print(message, "params ");
        if (closed) {
            const char *item = dynamic_text(arena, at, length);
            item = item ? dynamic_substitute(arena, item, method->generic, method->generic_count) : NULL;
            if (item) dynamic_print(message, "%t", item);
            else message->failed = 1;
        } else dynamic_put_type(message, at, length, method->generic_names);
        at += length + 1;
    }
    dynamic_put(message, accessor ? "]" : ")", 1);
}

/* The member is not accessible. text is its name or signature. */
static xxemul_status dynamic_access_error(xxemul_dotnet_vm *vm, const bcl_object *binder, const char *start, const char *owner,
                                          const char *text, uint32_t flags)
{
    const bcl_object *context = lookup(xxemul_dotnet_vm_bcl_context(vm), vm, binder->source);
    dynamic_message message = {0};
    if ((flags & 7) == 4 && context && context->name &&
        (!strcmp(owner, "System.Object") || xxemul_dotnet_vm_type_is(vm, context->name, owner) == 1))
        dynamic_print(&message, "Cannot access protected member '%s' via a qualifier of type '%t'; the qualifier must be of type '%t' (or derived from it)",
                      text, start, context->name);
    else dynamic_print(&message, "'%s' is inaccessible due to its protection level", text);
    return dynamic_raise(vm, &message);
}

static const char *dynamic_member_text(dynamic_arena *arena, const char *owner, const char *name)
{
    dynamic_message message = {0};
    const char *text;
    dynamic_print(&message, "%t.%s", owner, name);
    text = message.text ? dynamic_text(arena, message.text, message.length) : NULL;
    free(message.text);
    return text ? text : "";
}

/* Explain why the name gives no value of an object, or does not accept one. */
static xxemul_status dynamic_member_error(xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder, const char *start,
                                          const char *name, int setter)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *owner = start, *hidden = NULL;
    dynamic_message message = {0};
    uint32_t hidden_flags = 0;
    int simple = (binder->codec & DYNAMIC_SIMPLE_NAME) != 0;
    size_t i;
    enum { NONE, EVENT, FIXED, READ_ONLY, GROUP, NO_GETTER, NO_SETTER, CLOSED } reason = NONE;
    const char *text = "";
    while (owner && !reason) {
        const xxemul_dotnet_class *type = dynamic_class(vm, owner);
        const library_member *members;
        size_t count;
        text = dynamic_member_text(arena, owner, name);
        if (type) {
            const xxemul_dotnet_method *getter = NULL, *writer = NULL;
            int overriding = 0;
            for (i = 0; i < program->method_def_count; ++i) {
                const xxemul_dotnet_method *method = program->methods + i;
                const char *known = method->info.name;
                const char *base = owner;
                size_t index = i;
                if (method->owner_token != type->token) continue;
                if (!strcmp(known, name)) {
                    if (dynamic_visible(vm, binder, type, start, method->info.flags)) reason = GROUP;
                } else if (!strncmp(known, "add_", 4) && !strcmp(known + 4, name)) {
                    if (dynamic_visible(vm, binder, type, method->signature.has_this ? start : NULL, method->info.flags)) reason = EVENT;
                } else if (method->property_token && !strcmp(known + 4, name) && method->signature.parameter_count == (size_t)(known[0] == 's')) {
                    if (known[0] == 's') writer = method;
                    else getter = method;
                    overriding |= reflection_overridden(vm, &base, &index);
                    continue;
                } else continue;
                if (!reason && !hidden) {
                    hidden = owner;
                    hidden_flags = method->info.flags;
                }
            }
            for (i = 0; i < program->field_count && !reason; ++i) {
                const xxemul_dotnet_field *field = program->fields + i;
                if (field->owner_token != type->token || strcmp(field->name, name)) continue;
                if (!dynamic_visible(vm, binder, type, field->flags & 0x10 ? NULL : start, field->flags)) {
                    if (!hidden) {
                        hidden = owner;
                        hidden_flags = field->flags;
                    }
                } else reason = field->flags & 0x10 ? FIXED : READ_ONLY;
            }
            if (!reason && (getter || writer)) {
                const xxemul_dotnet_method *wanted = setter ? writer : getter, *any = getter ? getter : writer;
                const char *receiver = any->signature.has_this ? start : NULL;
                if ((!getter || !dynamic_visible(vm, binder, type, receiver, getter->info.flags)) &&
                    (!writer || !dynamic_visible(vm, binder, type, receiver, writer->info.flags))) {
                    if (!hidden) {
                        hidden = owner;
                        hidden_flags = any->info.flags;
                    }
                } else if (!any->signature.has_this) {
                    reason = FIXED;
                    text = dynamic_join(arena, text, ".get", "", "");
                } else if (wanted) reason = CLOSED;
                else if (!overriding) reason = setter ? NO_SETTER : NO_GETTER;
            }
        } else if (dynamic_library(owner, &members, &count)) {
            for (i = 0; i < count && !reason; ++i) {
                const library_member *member = members + i;
                if (strcmp(member->name, name) || member->kind == 'C' || (member->kind == 'P' && *member->parameters)) continue;
                if (!dynamic_library_visible(vm, binder, owner, simple ? NULL : start, member->flags)) {
                    if (!hidden) {
                        hidden = owner;
                        hidden_flags = member->flags;
                    }
                } else if (member->kind == 'M') reason = GROUP;
                else if (member->flags & 0x10) {
                    reason = FIXED;
                    if (member->kind == 'P') text = dynamic_join(arena, text, ".get", "", "");
                } else if (member->kind == 'F') reason = READ_ONLY;
                else if (!(member->flags & (setter ? LIBRARY_WRITABLE : LIBRARY_READABLE))) reason = setter ? NO_SETTER : NO_GETTER;
                else reason = CLOSED;
            }
        }
        if (reason) break;
        if (dynamic_parent(vm, arena, owner, &owner) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_LIMIT_REACHED;
    }
    if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
    switch (reason) {
        case EVENT: dynamic_print(&message, "The event '%s' can only appear on the left hand side of += or -=", name); break;
        case FIXED: dynamic_print(&message, "Member '%s' cannot be accessed with an instance reference; qualify it with a type name instead", text); break;
        case READ_ONLY: dynamic_print(&message, "A readonly field cannot be assigned to (except in a constructor or a variable initializer)"); break;
        case GROUP: dynamic_print(&message, "The name '%s' is bound to a method and cannot be used like a property", name); break;
        case NO_GETTER:
            dynamic_print(&message, "The property or indexer '%s' cannot be used in this context because it lacks the get accessor", text);
            break;
        case NO_SETTER: dynamic_print(&message, "Property or indexer '%s' cannot be assigned to -- it is read only", text); break;
        case CLOSED:
            dynamic_print(&message, "The property or indexer '%s' cannot be used in this context because the %s accessor is inaccessible", text,
                          setter ? "set" : "get");
            break;
        default:
            if (hidden) return dynamic_access_error(vm, binder, start, hidden, dynamic_member_text(arena, hidden, name), hidden_flags);
            dynamic_print(&message, "'%t' does not contain a definition for '%s'", start[0] && start[strlen(start) - 1] == ']' ? "System.Array" : start, name);
    }
    return dynamic_raise(vm, &message);
}

/* Whether a class of the program or its bases have a method with the name that the code cannot use. */
static int dynamic_has_method(xxemul_dotnet_vm *vm, const bcl_object *binder, const char *start, const char *name)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *owner = start;
    size_t i;
    (void)binder;
    while (owner) {
        const xxemul_dotnet_class *type = dynamic_class(vm, owner);
        const library_member *members;
        size_t count;
        if (!type) {
            if (dynamic_library(owner, &members, &count))
                for (i = 0; i < count; ++i) if (members[i].kind == 'M' && !strcmp(members[i].name, name)) return 1;
            return !strcmp(name, "MemberwiseClone") || !strcmp(name, "Finalize");
        }
        for (i = 0; i < program->method_def_count; ++i)
            if (program->methods[i].owner_token == type->token && !strcmp(program->methods[i].info.name, name)) return 1;
        for (i = 0; i < program->field_count; ++i)
            if (program->fields[i].owner_token == type->token && !strcmp(program->fields[i].name, name)) return 0;
        for (i = 0; i < program->method_def_count; ++i)
            if (program->methods[i].owner_token == type->token && program->methods[i].property_token &&
                !strcmp(program->methods[i].info.name + 4, name)) return 0;
        if (xxemul_dotnet_vm_base_type(vm, owner, &owner) != XXEMUL_STATUS_OK) return 0;
    }
    return 0;
}

/* The visible field or property with the name, its class and its type. */
static int dynamic_value_member(xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder, const char **owner, const char *name,
                                const char **type)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *start = *owner;
    size_t i;
    while (*owner) {
        const xxemul_dotnet_class *class = dynamic_class(vm, *owner);
        const library_member *members;
        size_t count;
        if (class) {
            for (i = 0; i < program->field_count; ++i) {
                const xxemul_dotnet_field *field = program->fields + i;
                xxemul_dotnet_type closed;
                if (field->owner_token != class->token || strcmp(field->name, name) ||
                    !dynamic_visible(vm, binder, class, field->flags & 0x10 ? NULL : start, field->flags)) continue;
                if (xxemul_dotnet_vm_member_type(vm, *owner, &field->type, &closed) != XXEMUL_STATUS_OK) return 0;
                *type = closed.name;
                return 1;
            }
            for (i = 0; i < program->method_def_count; ++i) {
                const xxemul_dotnet_method *method = program->methods + i;
                if (method->owner_token != class->token || !method->property_token || strncmp(method->info.name, "get_", 4) ||
                    strcmp(method->info.name + 4, name) || method->signature.parameter_count ||
                    !dynamic_visible(vm, binder, class, method->signature.has_this ? start : NULL, method->info.flags)) continue;
                if (xxemul_dotnet_vm_member_method(vm, *owner, i, &method) != XXEMUL_STATUS_OK) return 0;
                *type = method->signature.return_type.name;
                return 1;
            }
        } else if (dynamic_library(*owner, &members, &count)) {
            for (i = 0; i < count; ++i) {
                if ((members[i].kind != 'P' && members[i].kind != 'F') || strcmp(members[i].name, name) || *members[i].parameters ||
                    (members[i].flags & 7) != 6) continue;
                *type = dynamic_library_text(arena, members[i].result, *owner);
                return *type != NULL;
            }
        }
        if (dynamic_parent(vm, arena, *owner, owner) != XXEMUL_STATUS_OK) return 0;
    }
    return 0;
}

static xxemul_status dynamic_accessor_error(xxemul_dotnet_vm *vm, dynamic_arena *arena, const dynamic_method *method)
{
    static const char *const operators[][2] = {
        {"Addition", "+"}, {"Subtraction", "-"}, {"Multiply", "*"}, {"Division", "/"}, {"Modulus", "%"}, {"BitwiseAnd", "&"}, {"BitwiseOr", "|"},
        {"ExclusiveOr", "^"}, {"Equality", "=="}, {"Inequality", "!="}, {"LessThan", "<"}, {"GreaterThan", ">"}, {"LessThanOrEqual", "<="},
        {"GreaterThanOrEqual", ">="}, {"UnaryPlus", "+"}, {"UnaryNegation", "-"}, {"LogicalNot", "!"}, {"OnesComplement", "~"},
        {"Increment", "++"}, {"Decrement", "--"}, {"True", "true"}, {"False", "false"}, {"LeftShift", "<<"}, {"RightShift", ">>"}};
    dynamic_message message = {0};
    dynamic_method renamed = *method;
    const char *name = method->name;
    size_t i;
    if (!strncmp(name, "add_", 4)) dynamic_print(&message, "'.add");
    else if (!strncmp(name, "remove_", 7)) dynamic_print(&message, "'.remove");
    else if (strncmp(name, "op_", 3)) dynamic_print(&message, name[0] == 'g' ? "'%t.%s.get" : "'%t.%s.set", method->owner, name + 4);
    else {
        if (!strcmp(name, "op_Implicit") || !strcmp(name, "op_Explicit")) {
            dynamic_message result = {0};
            dynamic_print(&result, name[3] == 'I' ? "implicit operator %t" : "explicit operator %t", method->result);
            renamed.name = result.text ? dynamic_text(arena, result.text, result.length) : NULL;
            free(result.text);
        } else for (i = 0; i < sizeof(operators) / sizeof(*operators); ++i)
            if (!strcmp(name + 3, operators[i][0])) renamed.name = dynamic_join(arena, "operator ", operators[i][1], "", "");
        if (!renamed.name) return XXEMUL_STATUS_LIMIT_REACHED;
        dynamic_put(&message, "'", 1);
        dynamic_put_method(&message, vm, arena, &renamed, 0);
    }
    dynamic_print(&message, "': cannot explicitly call operator or accessor");
    return dynamic_raise(vm, &message);
}

/* No method with this name accepts the arguments: say why. */
static xxemul_status dynamic_call_error(xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder, const char *start, unsigned mode,
                                        const char *name, const dynamic_call_arguments *call, size_t extra)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    dynamic_method first[DYNAMIC_TYPES + 1], hidden = {0}, fitting = {0}, any = {0};
    int have[DYNAMIC_TYPES + 1] = {0}, visible = 0, have_hidden = 0, have_fitting = 0, have_any = 0, have_visible = 0;
    int simple = (binder->codec & DYNAMIC_SIMPLE_NAME) != 0, is_type = mode & DYNAMIC_IS_TYPE, fitting_reason = 0;
    const char *owner = start, *text;
    dynamic_message message = {0};
    dynamic_list list = {0};
    char number[24];
    size_t i, count, pass;
    while (owner) {
        const xxemul_dotnet_class *class = dynamic_class(vm, owner);
        const library_member *members = NULL;
        count = class ? program->method_def_count : 0;
        if (!class && !dynamic_library(owner, &members, &count)) owner = "System.Object";
        for (i = 0; i < count; ++i) {
            dynamic_method candidate;
            int known, accessors = 3; /* 1 the wanted accessor exists, 2 the code can use it. */
            if (class) {
                const xxemul_dotnet_method *method = program->methods + i;
                const char *base = owner;
                size_t index = i;
                if (method->owner_token != class->token) continue;
                if (mode & DYNAMIC_IS_INDEXER) {
                    const xxemul_dotnet_method *other = NULL;
                    size_t k;
                    int setter = method->info.name[0] == 's';
                    if (!method->property_token || strcmp(method->info.name + 4, "Item")) continue;
                    for (k = 0; k < program->method_def_count; ++k)
                        if (k != i && program->methods[k].owner_token == class->token && program->methods[k].property_token == method->property_token)
                            other = program->methods + k;
                    if (other && setter) continue;
                    known = dynamic_program_method(vm, arena, owner, method->info.name, i, (size_t)setter, &candidate);
                    visible = dynamic_visible(vm, binder, class, start, method->info.flags);
                    accessors = (setter == (extra != 0) ? 1 | visible << 1 : 0);
                    if (other) {
                        int reachable = dynamic_visible(vm, binder, class, start, other->info.flags);
                        if (extra) accessors = 1 | reachable << 1;
                        visible |= reachable;
                    }
                } else {
                    if (strcmp(method->info.name, name)) continue;
                    known = dynamic_program_method(vm, arena, owner, name, i, 0, &candidate);
                    visible = dynamic_visible(vm, binder, class, is_type || simple || !method->signature.has_this ? NULL : start, method->info.flags);
                }
                if (!(mode & DYNAMIC_IS_CONSTRUCTOR) && reflection_overridden(vm, &base, &index)) continue;
                if (visible && (method->info.flags & 0x800) && !(binder->codec & DYNAMIC_SPECIAL_NAME) && !(mode & (DYNAMIC_IS_INDEXER | DYNAMIC_IS_CONSTRUCTOR)) && known >= 0)
                    return dynamic_accessor_error(vm, arena, &candidate);
            } else {
                const library_member *member = members + i;
                const char *called = name;
                if (mode & DYNAMIC_IS_INDEXER) {
                    if (member->kind != 'P' || !(member->flags & 0x200)) continue;
                    called = "get_Item";
                    accessors = !(member->flags & (extra ? LIBRARY_WRITABLE : LIBRARY_READABLE)) ? 0 : extra && (member->flags & LIBRARY_CLOSED_SETTER) ? 1 : 3;
                } else if (strcmp(member->name, name) || member->kind != (mode & DYNAMIC_IS_CONSTRUCTOR ? 'C' : 'M') ||
                           ((member->flags & 0x140) == 0x40 && strcmp(owner, "System.Object"))) continue;
                known = dynamic_library_method(arena, owner, called, member, &candidate);
                visible = dynamic_library_visible(vm, binder, owner, simple ? NULL : start, member->flags);
                if (member->kind == 'M' && visible && dynamic_is_accessor(name) && !(binder->codec & DYNAMIC_SPECIAL_NAME) && known >= 0) return dynamic_accessor_error(vm, arena, &candidate);
            }
            if (known < 0) return arena->failed ? XXEMUL_STATUS_LIMIT_REACHED : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (!known) continue;
            if (!dynamic_offer(vm, arena, &list, &candidate, call)) return arena->failed ? XXEMUL_STATUS_LIMIT_REACHED : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (!have_any++) any = candidate;
            have_visible |= visible;
            if (!visible && !candidate.why && !have_hidden++) hidden = candidate;
            if (visible && !candidate.why && accessors != 3 && !have_fitting++) {
                fitting = candidate;
                fitting_reason = accessors;
            }
            if (!have[candidate.why]++) first[candidate.why] = candidate;
        }
        if (mode & DYNAMIC_IS_CONSTRUCTOR) break;
        if (dynamic_parent(vm, arena, owner, &owner) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_LIMIT_REACHED;
    }
    snprintf(number, sizeof(number), "%zu", call->count);
    if (!have_any) {
        if (mode & DYNAMIC_IS_INDEXER) dynamic_print(&message, "Cannot apply indexing with [] to an expression of type '%t'", start);
        else dynamic_print(&message, "'%t' does not contain a definition for '%s'", start, name);
        return dynamic_raise(vm, &message);
    }
    if (!have_visible && !have_hidden) {
        hidden = any;
        have_hidden = 1;
    }
    if (have_hidden) {
        xxemul_status status;
        dynamic_put_method(&message, vm, arena, &hidden, 0);
        status = message.text ? dynamic_access_error(vm, binder, start, hidden.owner, message.text, hidden.flags) : XXEMUL_STATUS_LIMIT_REACHED;
        free(message.text);
        return status;
    }
    if (have_fitting) {
        if (!extra && !fitting_reason) {
            dynamic_print(&message, "The property or indexer '");
            dynamic_put_method(&message, vm, arena, &fitting, 1);
            dynamic_print(&message, "' cannot be used in this context because it lacks the get accessor");
        } else if (!fitting_reason) {
            dynamic_print(&message, "Property or indexer '");
            dynamic_put_method(&message, vm, arena, &fitting, 1);
            dynamic_print(&message, "' cannot be assigned to -- it is read only");
        } else {
            dynamic_print(&message, "The property or indexer '");
            dynamic_put_method(&message, vm, arena, &fitting, 1);
            dynamic_print(&message, "' cannot be used in this context because the %s accessor is inaccessible", extra ? "set" : "get");
        }
        return dynamic_raise(vm, &message);
    }
    for (pass = DYNAMIC_TYPES; pass > DYNAMIC_COUNT && !have[pass]; --pass) {}
    switch (pass) {
        case DYNAMIC_TYPES:
            /* += of an event. */
            if (binder->codec & DYNAMIC_SPECIAL_NAME && call->count == 1 && first[pass].types)
                return dynamic_conversion_error(vm, call->operands, first[pass].types, 0);
            dynamic_print(&message, "The best overloaded method match for '");
            dynamic_put_method(&message, vm, arena, first + pass, 1);
            dynamic_print(&message, "' has some invalid arguments");
            break;
        case DYNAMIC_INFERENCE:
            dynamic_print(&message, "The type arguments for method '");
            dynamic_put_method(&message, vm, arena, first + pass, 0);
            dynamic_print(&message, "' cannot be inferred from the usage. Try specifying the type arguments explicitly.");
            break;
        case DYNAMIC_ARITY:
            snprintf(number, sizeof(number), "%zu", first[pass].generic_count);
            dynamic_print(&message, first[pass].generic_count ? "Using the generic method '" : "The non-generic method '");
            dynamic_put_method(&message, vm, arena, first + pass, 0);
            if (first[pass].generic_count) dynamic_print(&message, "' requires '%s' type arguments", number);
            else dynamic_print(&message, "' cannot be used with type arguments");
            break;
        case DYNAMIC_TWICE:
            dynamic_print(&message, "Named argument '%s' specifies a parameter for which a positional argument has already been given",
                          call->names[first[pass].defaults]);
            break;
        case DYNAMIC_BAD_NAME:
            text = mode & DYNAMIC_IS_INDEXER ? "this" : mode & DYNAMIC_IS_CONSTRUCTOR ? dynamic_simple_name(arena, start) : name;
            dynamic_print(&message, "The best overload for '%s' does not have a parameter named '%s'", text, call->names[first[pass].defaults]);
            break;
        default:
            if (mode & DYNAMIC_IS_CONSTRUCTOR) dynamic_print(&message, "'%t' does not contain a constructor that takes '%s' arguments", start, number);
            else dynamic_print(&message, "No overload for method '%s' takes '%s' arguments", mode & DYNAMIC_IS_INDEXER ? "this" : name, number);
    }
    return dynamic_raise(vm, &message);
}

/* The two methods that the binder of .NET Framework names. */
static xxemul_status dynamic_ambiguous_error(xxemul_dotnet_vm *vm, dynamic_arena *arena, const dynamic_list *list, const dynamic_call_arguments *call)
{
    const dynamic_method *best = list->items, *other = NULL;
    dynamic_message message = {0};
    size_t i;
    for (i = 1; i < list->count; ++i) {
        other = list->items + i;
        if (dynamic_better_method(vm, best, other, call)) other = NULL;
        else if (dynamic_better_method(vm, other, best, call)) {
            best = other;
            other = NULL;
        } else if (i + 1 < list->count) {
            best = list->items + ++i;
            other = NULL;
        }
    }
    for (i = 0; i < list->count && !other; ++i)
        if (list->items + i != best && !dynamic_better_method(vm, best, list->items + i, call)) other = list->items + i;
    if (!other) other = list->items + 1;
    dynamic_print(&message, "The call is ambiguous between the following methods or properties: '");
    dynamic_put_method(&message, vm, arena, best, 1);
    dynamic_print(&message, "' and '");
    dynamic_put_method(&message, vm, arena, other, 1);
    dynamic_print(&message, "'");
    return dynamic_raise(vm, &message);
}

static xxemul_status dynamic_constraint_error(xxemul_dotnet_vm *vm, dynamic_arena *arena, const dynamic_method *method)
{
    dynamic_message message = {0};
    const char *bound, *type, *names = method->generic_names;
    size_t number = 0, i;
    int broken = xxemul_dotnet_vm_broken_constraint(vm, method->owner, method->index, method->generic, method->generic_count, &number, &bound);
    if (!broken) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < number && strchr(names, ','); ++i) names = strchr(names, ',') + 1;
    names = dynamic_text(arena, names, strcspn(names, ",|"));
    type = method->generic[number].name;
    if (!names) return XXEMUL_STATUS_LIMIT_REACHED;
    if (broken == 'n') dynamic_print(&message, "'%t' must be a non-abstract type with a public parameterless constructor in order to use it as parameter '%s'",
                                     type, names);
    else if (broken == 'c' || broken == 's')
        dynamic_print(&message, "The type '%t' must be a %s type in order to use it as parameter '%s'", type,
                      broken == 'c' ? "reference" : "non-nullable value", names);
    else dynamic_print(&message, "The type '%t' cannot be used as type parameter '%s'", type, names);
    dynamic_print(&message, " in the generic type or method '");
    dynamic_put_method(&message, vm, arena, method, 0);
    dynamic_print(&message, "'");
    if (broken == 'r' || broken == 'b')
        dynamic_print(&message, ". There is no %s conversion from '%t' to '%t'.", broken == 'r' ? "implicit reference" : "boxing", type, bound);
    return dynamic_raise(vm, &message);
}

/* f(d) for a delegate. */
static xxemul_status dynamic_delegate(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, int simple,
                                      xxemul_dotnet_value receiver, const dynamic_call_arguments *call, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *name = receiver.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)receiver.bits) : NULL, *result;
    const xxemul_dotnet_class *class;
    const library_member *members;
    dynamic_method method;
    dynamic_list list = {0};
    dynamic_message message = {0};
    xxemul_dotnet_value *args;
    xxemul_dotnet_root *roots;
    xxemul_dotnet_type type;
    size_t i, count, rooted = 0;
    int known = -1;
    xxemul_status status;
    if (!receiver.bits) return dynamic_null_error(vm);
    if (!name || xxemul_dotnet_vm_type_is(vm, name, "System.Delegate") != 1) {
        dynamic_print(&message, "Cannot invoke a non-delegate type");
        return dynamic_raise(vm, &message);
    }
    if ((class = dynamic_class(vm, name)) != NULL) {
        for (i = 0; i < program->method_def_count; ++i)
            if (program->methods[i].owner_token == class->token && !strcmp(program->methods[i].info.name, "Invoke")) {
                known = dynamic_program_method(vm, arena, name, "Invoke", i, 0, &method);
                break;
            }
    } else if (dynamic_library(name, &members, &count)) {
        for (i = 0; i < count; ++i)
            if (members[i].kind == 'M' && !strcmp(members[i].name, "Invoke")) {
                known = dynamic_library_method(arena, name, "Invoke", members + i, &method);
                break;
            }
    }
    if (known != 1 || !dynamic_offer(vm, arena, &list, &method, call)) goto unknown;
    if (!list.count) {
        if (method.why == DYNAMIC_BAD_NAME)
            dynamic_print(&message, "The delegate '%s' does not have a parameter named '%s'", dynamic_simple_name(arena, name), call->names[method.defaults]);
        else if (method.why == DYNAMIC_COUNT || method.why == DYNAMIC_TWICE) {
            char number[24];
            snprintf(number, sizeof(number), "%zu", call->count);
            dynamic_print(&message, "Delegate '%s' does not take '%s' arguments", dynamic_simple_name(arena, name), number);
        } else dynamic_print(&message, "Delegate '%t' has some invalid arguments", name);
        return dynamic_raise(vm, &message);
    }
    method = list.items[0];
    result = method.result;
    if (!simple && !strcmp(result, "System.Void")) return dynamic_void_error(vm);
    args = dynamic_keep(arena, (method.parameter_count + 2) * sizeof(*args));
    roots = dynamic_keep(arena, (method.parameter_count + 3) * sizeof(*roots));
    if (!args || !roots || !dynamic_type_named(vm, arena, result, &type)) goto unknown;
    status = dynamic_bind(vm, &method, call, args, roots, &rooted);
    *out = object_value(0);
    if (status == XXEMUL_STATUS_OK)
        status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)receiver.bits, args + 1, method.parameter_count, out);
    if (status == XXEMUL_STATUS_OK) {
        if (strcmp(result, "System.Void")) status = dynamic_member_result(vm, &type, out);
        else *out = object_value(0);
    }
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    return status;
unknown:
    return arena->failed ? XXEMUL_STATUS_LIMIT_REACHED :
           host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported delegate type in a dynamic call: %s", name);
}

static xxemul_status dynamic_member(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder,
                                    const char *owner, xxemul_dotnet_value receiver, const char *name, const dynamic_operand *operand,
                                    xxemul_dotnet_value boxed, xxemul_dotnet_value *out);

static size_t dynamic_generic_count(const char *parameters, const char *result)
{
    const char *texts[] = {parameters, result};
    size_t i, count = 0;
    for (i = 0; i < 2; ++i) {
        const char *at = texts[i];
        while ((at = strstr(at, "!!")) != NULL) {
            size_t number = (size_t)strtoul(at += 2, NULL, 10) + 1;
            if (number > count) count = number;
        }
    }
    return count;
}

/* Choose a method with this name and call it. stored is the value for the
 * setter of an indexer, which has no part in the choice. */
static xxemul_status dynamic_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder,
                                  const char *owner, unsigned mode, xxemul_dotnet_value receiver, xxemul_dotnet_value boxed_receiver,
                                  const char *name, const dynamic_call_arguments *call, const dynamic_operand *stored,
                                  xxemul_dotnet_value boxed_stored, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    int is_type = mode & DYNAMIC_IS_TYPE, simple = (binder->codec & DYNAMIC_SIMPLE_NAME) != 0, named = 0, accessor = 0;
    const char *start = owner, *result;
    dynamic_list list = {0};
    const dynamic_method *best = NULL;
    const xxemul_dotnet_method *generic = NULL;
    size_t i, j, rooted = 0, extra = stored != NULL;
    xxemul_dotnet_value *args;
    xxemul_dotnet_root *roots = NULL;
    xxemul_dotnet_type type;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!mode && !strcmp(name, "Invoke") && xxemul_dotnet_vm_type_is(vm, owner, "System.MulticastDelegate") == 1)
        return dynamic_delegate(h, vm, arena, (binder->codec & DYNAMIC_DISCARD) != 0, boxed_receiver, call, out);
    while (owner && !list.count) {
        const xxemul_dotnet_class *class = dynamic_class(vm, owner);
        const library_member *members;
        size_t count;
        if (class) for (i = 0; i < program->method_def_count; ++i) {
            dynamic_method candidate;
            const xxemul_dotnet_method *method = program->methods + i;
            int known;
            if (method->owner_token != class->token || strcmp(method->info.name, name) ||
                ((mode & DYNAMIC_IS_INDEXER) && !method->property_token) ||
                !dynamic_visible(vm, binder, class, is_type || simple || !method->signature.has_this ? NULL : start, method->info.flags)) continue;
            /* An override belongs to the type that declares the method. */
            {
                const char *base = owner;
                size_t index = i;
                if (reflection_overridden(vm, &base, &index)) continue;
            }
            named = 1;
            /* C# cannot call the accessors and the operators in another way. */
            if ((method->info.flags & 0x800) && !(mode & (DYNAMIC_IS_INDEXER | DYNAMIC_IS_CONSTRUCTOR)) && !(binder->codec & DYNAMIC_SPECIAL_NAME)) {
                accessor = 1;
                continue;
            }
            known = dynamic_program_method(vm, arena, owner, name, i, extra, &candidate);
            if (known < 0) goto unknown;
            if (known && !dynamic_offer(vm, arena, &list, &candidate, call)) goto unknown;
        } else if (!dynamic_library(owner, &members, &count)) {
            /* Every type has these two without parameters. */
            if (is_type || call->count || (strcmp(name, "ToString") && strcmp(name, "GetType"))) goto unknown;
        } else for (i = 0; i < count; ++i) {
            const library_member *member = members + i;
            dynamic_method candidate;
            const char *called = name;
            if (mode & DYNAMIC_IS_INDEXER) {
                /* The binder knows the indexer of a string and those with the usual name. */
                const char *property = !strcmp(owner, "System.String") ? "Chars" : "Item";
                if (member->kind != 'P' || !(member->flags & 0x200) || strcmp(member->name, property)) continue;
                named = 1;
                if (!(member->flags & (extra ? LIBRARY_WRITABLE : LIBRARY_READABLE)) || (extra && (member->flags & LIBRARY_CLOSED_SETTER))) continue;
                called = dynamic_join(arena, extra ? "set_" : "get_", property, "", "");
            } else if (strcmp(member->name, name) || member->kind != (mode & DYNAMIC_IS_CONSTRUCTOR ? 'C' : 'M')) continue;
            /* A class of the program sees the protected members of its base. */
            if (!dynamic_library_visible(vm, binder, owner, simple ? NULL : start, member->flags)) continue;
            if ((member->flags & 0x140) == 0x40 && strcmp(owner, "System.Object")) continue;
            named = 1;
            if (member->kind == 'M' && dynamic_is_accessor(name) && !(binder->codec & DYNAMIC_SPECIAL_NAME)) {
                accessor = 1;
                continue;
            }
            if (dynamic_library_method(arena, owner, called, member, &candidate) < 0 || !dynamic_offer(vm, arena, &list, &candidate, call)) goto unknown;
        }
        if (list.count) break;
        /* An event hides those of the base classes, also with another type of the handler. */
        if (accessor || (named && binder->codec & DYNAMIC_SPECIAL_NAME) || (mode & DYNAMIC_IS_CONSTRUCTOR)) {
            status = dynamic_call_error(vm, arena, binder, start, mode, name, call, extra);
            goto done;
        }
        if (!class && !dynamic_library(owner, &members, &count)) owner = "System.Object";
        else status = dynamic_parent(vm, arena, owner, &owner);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    if (!list.count) {
        const xxemul_dotnet_class *class;
        const char *holder = start;
        if (named || mode & DYNAMIC_IS_INDEXER) {
            status = dynamic_call_error(vm, arena, binder, start, mode, name, call, extra);
            goto done;
        }
        if (!is_type) {
            /* The delegate in a field or a property. */
            xxemul_dotnet_root root;
            const char *member_type;
            dynamic_message message = {0};
            if (dynamic_has_method(vm, binder, start, name)) {
                status = dynamic_call_error(vm, arena, binder, start, mode, name, call, extra);
                goto done;
            }
            owner = start;
            if (dynamic_value_member(vm, arena, binder, &owner, name, &member_type) &&
                xxemul_dotnet_vm_type_is(vm, member_type, "System.Delegate") == 0 && strcmp(member_type, "System.Object") &&
                strcmp(member_type, "System.MulticastDelegate")) {
                dynamic_print(&message, "Non-invocable member '%t.%s' cannot be used like a method.", owner, name);
                status = dynamic_raise(vm, &message);
                goto done;
            }
            status = dynamic_member(h, vm, arena, binder, start, boxed_receiver, name, NULL, object_value(0), out);
            if (status != XXEMUL_STATUS_OK) goto done;
            boxed_receiver = *out;
            xxemul_dotnet_vm_push_root(vm, &root, boxed_receiver);
            status = dynamic_delegate(h, vm, arena, (binder->codec & DYNAMIC_DISCARD) != 0, boxed_receiver, call, out);
            xxemul_dotnet_vm_pop_root(vm, &root);
            goto done;
        }
        while (holder && (class = dynamic_class(vm, holder)) != NULL) {
            for (i = 0; i < program->field_count; ++i)
                if (program->fields[i].owner_token == class->token && !strcmp(program->fields[i].name, name) &&
                    !xxemul_dotnet_primitive_type(program->fields[i].type.name) &&
                    dynamic_visible(vm, binder, class, NULL, program->fields[i].flags)) goto unknown;
            for (i = 0; i < program->method_def_count; ++i)
                if (program->methods[i].owner_token == class->token && program->methods[i].property_token &&
                    !strncmp(program->methods[i].info.name, "get_", 4) && !strcmp(program->methods[i].info.name + 4, name) &&
                    !xxemul_dotnet_primitive_type(program->methods[i].signature.return_type.name) &&
                    dynamic_visible(vm, binder, class, NULL, program->methods[i].info.flags)) goto unknown;
            status = xxemul_dotnet_vm_base_type(vm, holder, &holder);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
        status = dynamic_member_error(vm, arena, binder, start, name, 0);
        goto done;
    }
    for (i = 0; i < list.count; ++i) {
        for (j = 0; j < list.count; ++j)
            if (j != i && !dynamic_better_method(vm, list.items + i, list.items + j, call)) break;
        if (j == list.count) best = list.items + i;
    }
    if (!best) {
        status = dynamic_ambiguous_error(vm, arena, &list, call);
        goto done;
    }
    result = dynamic_substitute(arena, best->result, best->generic, best->generic_count);
    if (!result || !dynamic_type_named(vm, arena, result, &type)) goto unknown;
    /* A type calls static methods, an object the other ones. A simple name can call both. */
    if (!(mode & DYNAMIC_IS_CONSTRUCTOR) && (is_type ? !best->is_static : best->is_static && !simple)) {
        dynamic_message message = {0};
        dynamic_print(&message, is_type ? "An object reference is required for the non-static field, method, or property '" : "Member '");
        dynamic_put_method(&message, vm, arena, best, 1);
        dynamic_print(&message, is_type ? "'" : "' cannot be accessed with an instance reference; qualify it with a type name instead");
        status = dynamic_raise(vm, &message);
        goto done;
    }
    if (best->method && best->generic_count) {
        status = xxemul_dotnet_vm_generic_method(vm, best->owner, best->index, best->generic, best->generic_count, &generic);
        /* The constraints do not take part in the choice. */
        if (status == XXEMUL_STATUS_OK && !generic) status = dynamic_constraint_error(vm, arena, best);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    if (!(mode & DYNAMIC_IS_CONSTRUCTOR) && !extra && !(binder->codec & (DYNAMIC_DISCARD | DYNAMIC_COMPOUND)) && !strcmp(result, "System.Void")) {
        status = dynamic_void_error(vm);
        goto done;
    }
    args = dynamic_keep(arena, (best->parameter_count + 2) * sizeof(*args));
    roots = dynamic_keep(arena, (best->parameter_count + 3) * sizeof(*roots));
    if (!args || !roots) goto unknown;
    status = dynamic_bind(vm, best, call, args, roots, &rooted);
    if (status != XXEMUL_STATUS_OK) goto done;
    if (stored) {
        const char *last = best->parameters;
        size_t length;
        for (i = 0; i < best->parameter_count; ++i) last += dynamic_item_length(last) + 1;
        /* The setter in the table of the library has the type of the property. */
        if (!best->method) last = best->result;
        length = dynamic_item_length(last);
        last = dynamic_text(arena, last, length);
        if (!last || !dynamic_type_named(vm, arena, last, &type)) goto unknown;
        status = dynamic_coerce(vm, stored, boxed_stored, &type, (binder->codec & DYNAMIC_COMPOUND ? DYNAMIC_EXPLICIT : 0) |
                                (binder->codec & DYNAMIC_CHECKED), args + 1 + best->parameter_count);
        if (status != XXEMUL_STATUS_OK) goto done;
        xxemul_dotnet_vm_push_root(vm, &roots[rooted++], args[1 + best->parameter_count]);
    }
    if (mode & DYNAMIC_IS_CONSTRUCTOR) {
        uint32_t reference;
        xxemul_dotnet_type created;
        if (!dynamic_type_named(vm, arena, best->owner, &created)) goto unknown;
        if (!best->method && !strcmp(best->owner, "System.String")) {
            /* A string has no object before its constructor. */
            static const char *const pad = "System.Int32,System.Char";
            xxemul_dotnet_value padded[3] = {{0}, args[2], args[1]};
            if (strcmp(best->parameters, "System.Char,System.Int32")) goto unknown;
            status = text_result(vm, "", 0, &padded[0]);
            if (status == XXEMUL_STATUS_OK)
                status = dynamic_library_invoke(h, vm, arena, best->owner, "PadLeft", pad, "System.String", 6, padded[0], padded[0], padded, 2, out);
            goto done;
        }
        if (xxemul_dotnet_vm_type_is(vm, best->owner, "System.Delegate") == 1) goto unknown;
        status = xxemul_dotnet_vm_allocate(vm, &created, &reference);
        if (status != XXEMUL_STATUS_OK) goto done;
        receiver = boxed_receiver = object_value(reference);
        xxemul_dotnet_vm_push_root(vm, &roots[rooted++], receiver);
    }
    if (best->method) {
        xxemul_dotnet_value *passed = best->is_static ? args + 1 : args;
        size_t count = best->parameter_count + extra + !best->is_static;
        args[0] = receiver;
        *out = object_value(0);
        status = generic ? xxemul_dotnet_vm_invoke_generic(vm, generic, passed, count, out) :
                           xxemul_dotnet_vm_invoke_member_of(vm, best->owner, best->index, passed, count, out);
    } else {
        const char *parameters = dynamic_substitute(arena, best->parameters, best->generic, best->generic_count);
        if (parameters && stored) parameters = dynamic_join(arena, parameters, ",", result, "");
        if (!parameters) goto unknown;
        status = dynamic_library_invoke(h, vm, arena, best->owner, best->name, parameters, stored ? "System.Void" : result, best->flags,
                                        receiver, boxed_receiver, args, best->parameter_count + extra, out);
        if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
            (void)host_fail(h, status, "unsupported library method in a dynamic call: %s::%s(%s)", best->owner, best->name, parameters);
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    if (mode & DYNAMIC_IS_CONSTRUCTOR) *out = receiver;
    else if (stored) {
        *out = args[1 + best->parameter_count];
        status = dynamic_member_result(vm, &type, out);
    } else if (!strcmp(result, "System.Void")) *out = object_value(0);
    else status = dynamic_member_result(vm, &type, out);
    goto done;
unknown:
    status = arena->failed ? XXEMUL_STATUS_LIMIT_REACHED :
             host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported dynamic call of %s on %s", name, start);
done:
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    return status;
}

/* a[d], and a[d] = value with stored. */
static xxemul_status dynamic_index(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder,
                                   const char *owner, xxemul_dotnet_value receiver, xxemul_dotnet_value boxed_receiver,
                                   const dynamic_call_arguments *call, const dynamic_operand *stored, xxemul_dotnet_value boxed_stored,
                                   xxemul_dotnet_value *out)
{
    static const char *const kinds[] = {"System.Int32", "System.UInt32", "System.Int64", "System.UInt64"};
    size_t length = strlen(owner), suffix = length, i, k, index = 0;
    int32_t indices[32];
    xxemul_dotnet_type type;
    xxemul_dotnet_root root;
    xxemul_status status;
    const char *element;
    if (!length || owner[length - 1] != ']')
        return dynamic_call(h, vm, arena, binder, owner, DYNAMIC_IS_INDEXER, receiver, boxed_receiver, stored ? "set_Item" : "get_Item", call,
                            stored, boxed_stored, out);
    while (suffix && owner[suffix - 1] != '[') --suffix;
    for (i = suffix, k = 1; i < length; ++i) k += owner[i] == ',';
    if (!suffix || k != call->count || k > sizeof(indices) / sizeof(*indices)) {
        dynamic_message message = {0};
        dynamic_print(&message, "Cannot apply indexing with [] to an expression of type 'System.Array'");
        return dynamic_raise(vm, &message);
    }
    for (i = 0; i < call->count; ++i) {
        xxemul_dotnet_value item;
        xxemul_dotnet_type integral;
        for (k = 0; k < 4; ++k) {
            integral = xxemul_dotnet_vm_named_type(vm, kinds[k]);
            if (dynamic_argument_accepts(vm, call->operands + i, &integral) == 1) break;
        }
        if (k == 4 || !call->operands[i].name) return dynamic_conversion_error(vm, call->operands + i, &dynamic_int32, 0);
        status = dynamic_coerce(vm, call->operands + i, call->boxed[i], &integral, 0, &item);
        if (status != XXEMUL_STATUS_OK) return status;
        if (k && (item.bits > INT32_MAX)) return xxemul_dotnet_vm_raise_type(vm, "System.IndexOutOfRangeException");
        indices[i] = (int32_t)(uint32_t)item.bits;
    }
    element = dynamic_text(arena, owner, suffix - 1);
    if (!element || !dynamic_type_named(vm, arena, element, &type)) return XXEMUL_STATUS_LIMIT_REACHED;
    if (!stored) {
        status = xxemul_dotnet_vm_array_index(vm, (uint32_t)boxed_receiver.bits, indices, call->count, &index);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_get(vm, (uint32_t)boxed_receiver.bits, index, out);
        return status == XXEMUL_STATUS_OK ? dynamic_member_result(vm, &type, out) : status;
    }
    status = dynamic_coerce(vm, stored, boxed_stored, &type, (binder->codec & DYNAMIC_COMPOUND ? DYNAMIC_EXPLICIT : 0) |
                            (binder->codec & DYNAMIC_CHECKED), out);
    if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_index(vm, (uint32_t)boxed_receiver.bits, indices, call->count, &index);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, *out);
    status = xxemul_dotnet_vm_array_set(vm, (uint32_t)boxed_receiver.bits, index, *out);
    if (status == XXEMUL_STATUS_OK) status = dynamic_member_result(vm, &type, out);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

/* Read or write a property of a library class. */
static xxemul_status dynamic_library_member(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder,
                                            const char *start, const char *owner, xxemul_dotnet_value receiver, const char *name,
                                            const dynamic_operand *operand, xxemul_dotnet_value boxed, xxemul_dotnet_value *out)
{
    unsigned flags = (binder->codec & DYNAMIC_COMPOUND ? DYNAMIC_EXPLICIT : 0) | (binder->codec & DYNAMIC_CHECKED);
    xxemul_status status;
    while (owner) {
        const library_member *members;
        size_t count, i;
        if (!dynamic_library(owner, &members, &count)) goto unknown;
        for (i = 0; i < count; ++i) {
            const library_member *member = members + i;
            xxemul_dotnet_type type;
            xxemul_dotnet_value args[2], item;
            xxemul_dotnet_root root;
            const char *accessor, *result;
            if (strcmp(member->name, name) || member->kind == 'C') continue;
            if (!dynamic_library_visible(vm, binder, owner, binder->codec & DYNAMIC_SIMPLE_NAME ? NULL : start, member->flags)) continue;
            if (member->kind == 'M' || (member->flags & 0x10)) return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
            if (member->kind != 'P') goto unknown;
            if (*member->parameters) continue;
            if (!(member->flags & (operand ? LIBRARY_WRITABLE : LIBRARY_READABLE)) || (operand && (member->flags & LIBRARY_CLOSED_SETTER)))
                return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
            result = dynamic_library_text(arena, member->result, owner);
            accessor = dynamic_join(arena, operand ? "set_" : "get_", name, "", "");
            if (!result || !accessor || !dynamic_type_named(vm, arena, result, &type)) goto unknown;
            if (!operand) {
                status = dynamic_library_invoke(h, vm, arena, owner, accessor, "", result, member->flags, receiver, receiver, args, 0, out);
                if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) goto unknown;
                return status == XXEMUL_STATUS_OK ? dynamic_member_result(vm, &type, out) : status;
            }
            status = dynamic_coerce(vm, operand, boxed, &type, flags, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            args[1] = item;
            xxemul_dotnet_vm_push_root(vm, &root, item);
            status = dynamic_library_invoke(h, vm, arena, owner, accessor, result, "System.Void", member->flags, receiver, receiver, args, 1, out);
            if (status == XXEMUL_STATUS_OK) {
                *out = item;
                status = dynamic_member_result(vm, &type, out);
            }
            xxemul_dotnet_vm_pop_root(vm, &root);
            if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) goto unknown;
            return status;
        }
        status = dynamic_parent(vm, arena, owner, &owner);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
unknown:
    return arena->failed ? XXEMUL_STATUS_LIMIT_REACHED :
           host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported dynamic member %s of %s", name, start);
}

/* Read or write a field or a property of an object of the program. */
static xxemul_status dynamic_member(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder,
                                    const char *owner, xxemul_dotnet_value receiver, const char *name, const dynamic_operand *operand,
                                    xxemul_dotnet_value boxed, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    unsigned flags = (binder->codec & DYNAMIC_COMPOUND ? DYNAMIC_EXPLICIT : 0) | (binder->codec & DYNAMIC_CHECKED);
    const char *start = owner;
    xxemul_status status;
    size_t i;
    while (owner) {
        const xxemul_dotnet_class *type = dynamic_class(vm, owner);
        int declared = 0;
        if (!type) break;
        for (i = 0; i < program->field_count; ++i) {
            const xxemul_dotnet_field *field = program->fields + i;
            xxemul_dotnet_type closed;
            if (field->owner_token != type->token || strcmp(field->name, name) ||
                !dynamic_visible(vm, binder, type, field->flags & 0x10 ? NULL : start, field->flags)) continue;
            /* A static, constant or readonly field. */
            if (field->flags & 0x10 || (operand && (field->flags & 0x60))) return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
            status = xxemul_dotnet_vm_member_type(vm, owner, &field->type, &closed);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!operand) {
                status = xxemul_dotnet_vm_read_field_of(vm, owner, i, receiver, out);
                return status == XXEMUL_STATUS_OK ? dynamic_member_result(vm, &closed, out) : status;
            } else {
                xxemul_dotnet_value item;
                xxemul_dotnet_root root;
                status = dynamic_coerce(vm, operand, boxed, &closed, flags, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                xxemul_dotnet_vm_push_root(vm, &root, item);
                status = xxemul_dotnet_vm_write_field(vm, owner, i, receiver, item);
                if (status == XXEMUL_STATUS_OK) {
                    *out = item;
                    status = dynamic_member_result(vm, &closed, out);
                }
                xxemul_dotnet_vm_pop_root(vm, &root);
                return status;
            }
        }
        for (i = 0; i < program->method_def_count; ++i) {
            const xxemul_dotnet_method *method = program->methods + i;
            int setter;
            if (method->owner_token != type->token) continue;
            if (!method->property_token) {
                /* A method group. */
                if (!strcmp(method->info.name, name) && dynamic_visible(vm, binder, type, start, method->info.flags)) return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
                continue;
            }
            setter = !strncmp(method->info.name, "set_", 4);
            if (strcmp(method->info.name + 4, name) || (!setter && strncmp(method->info.name, "get_", 4)) ||
                method->signature.parameter_count != (size_t)setter) continue;
            if (!dynamic_visible(vm, binder, type, method->signature.has_this ? start : NULL, method->info.flags)) continue;
            if (!method->signature.has_this) return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
            declared = 1;
            if (setter != (operand != NULL)) continue;
            status = xxemul_dotnet_vm_member_method(vm, owner, i, &method);
            if (status != XXEMUL_STATUS_OK) return status;
            if (setter) {
                xxemul_dotnet_value args[2] = {receiver, {0}}, ignored;
                xxemul_dotnet_root root;
                status = dynamic_coerce(vm, operand, boxed, method->signature.parameters, flags, args + 1);
                if (status != XXEMUL_STATUS_OK) return status;
                xxemul_dotnet_vm_push_root(vm, &root, args[1]);
                status = xxemul_dotnet_vm_invoke_member_of(vm, owner, i, args, 2, &ignored);
                if (status == XXEMUL_STATUS_OK) {
                    *out = args[1];
                    status = dynamic_member_result(vm, method->signature.parameters, out);
                }
                xxemul_dotnet_vm_pop_root(vm, &root);
            } else {
                status = xxemul_dotnet_vm_invoke_member_of(vm, owner, i, &receiver, 1, out);
                if (status == XXEMUL_STATUS_OK) status = dynamic_member_result(vm, &method->signature.return_type, out);
            }
            return status;
        }
        /* An override can declare one accessor and inherit the other one. */
        if (declared) {
            size_t overriding = 0;
            for (i = 0; i < program->method_def_count; ++i) {
                const char *base = owner;
                size_t index = i;
                if (program->methods[i].owner_token == type->token && program->methods[i].property_token &&
                    !strcmp(program->methods[i].info.name + 4, name) && reflection_overridden(vm, &base, &index)) ++overriding;
            }
            if (!overriding) return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
        }
        status = xxemul_dotnet_vm_base_type(vm, owner, &owner);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (owner) return dynamic_library_member(h, vm, arena, binder, start, owner, receiver, name, operand, boxed, out);
    return dynamic_member_error(vm, arena, binder, start, name, operand != NULL);
}

/* The names and the type arguments that follow the name of the member. */
static int dynamic_unpack(xxemul_dotnet_vm *vm, dynamic_arena *arena, const bcl_object *binder, const char **name, dynamic_call_arguments *call)
{
    const char *at = binder->name + binder->index + 1;
    size_t length = strcspn(at, "\t"), i;
    const char **names = NULL;
    xxemul_dotnet_type *types = NULL;
    *name = dynamic_text(arena, at, length);
    if (!*name) return 0;
    for (at += length; *at; at += length) {
        char kind = *++at;
        length = strcspn(at, "\t");
        if (kind == 'N') {
            char *end;
            const char *text;
            i = (size_t)strtoul(at + 1, &end, 10);
            if (!names && !(names = dynamic_keep(arena, (binder->index + 1) * sizeof(*names)))) return 0;
            text = dynamic_text(arena, end + 1, length - (size_t)(end + 1 - at));
            /* The first argument is the receiver. */
            if (!text || !i || i >= binder->index) return 0;
            names[i - 1] = text;
        } else {
            const char *text = dynamic_text(arena, at + 1, length - 1);
            if (!types && !(types = dynamic_keep(arena, (strlen(at) + 1) * sizeof(*types)))) return 0;
            if (!text || !dynamic_type_named(vm, arena, text, types + call->type_count++)) return 0;
        }
    }
    call->names = names;
    call->types = types;
    return 1;
}

static xxemul_status dynamic_member_site(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder,
                                         const dynamic_signature *shape, const xxemul_dotnet_value *raw, xxemul_dotnet_value *out)
{
    dynamic_arena arena = {0};
    dynamic_call_arguments call = {0};
    size_t count = binder->index, i, rooted = 0;
    const char *name = "", *owner;
    dynamic_operand *operands = dynamic_keep(&arena, count * sizeof(*operands));
    xxemul_dotnet_value *boxed = dynamic_keep(&arena, count * sizeof(*boxed)), receiver;
    unsigned *flags = dynamic_keep(&arena, count * sizeof(*flags));
    xxemul_dotnet_root *roots = dynamic_keep(&arena, count * sizeof(*roots));
    int is_type;
    xxemul_status status = operands && boxed && flags && roots && dynamic_unpack(vm, &arena, binder, &name, &call) ?
                           XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < count && status == XXEMUL_STATUS_OK; ++i) {
        const xxemul_dotnet_type *type = shape->parameters + 1 + i;
        xxemul_dotnet_type target;
        xxemul_dotnet_value item = raw[i];
        flags[i] = dynamic_flags(binder, i);
        if (type->element_type == 16) {
            char *text = dynamic_text(&arena, type->name, strlen(type->name) - 1);
            if (!text || !dynamic_type_named(vm, &arena, text, &target)) status = XXEMUL_STATUS_LIMIT_REACHED;
            else status = xxemul_dotnet_vm_read_reference(vm, raw[i], text, &item);
            if (status != XXEMUL_STATUS_OK) break;
            type = &target;
            /* The type of ref dynamic is object. */
            status = dynamic_argument(vm, item, type, DYNAMIC_TYPED, operands + i, boxed + i, roots + i);
            /* An empty reference still has its type. */
            if (status == XXEMUL_STATUS_OK && !operands[i].name) operands[i].name = text;
        } else {
            flags[i] &= ~(unsigned)(DYNAMIC_REF | DYNAMIC_OUT);
            status = dynamic_argument(vm, item, type, flags[i], operands + i, boxed + i, roots + i);
        }
        if (status == XXEMUL_STATUS_OK) ++rooted;
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    is_type = (flags[0] & DYNAMIC_STATIC) != 0;
    receiver = flags[0] & (DYNAMIC_REF | DYNAMIC_OUT) ? raw[0] : boxed[0];
    owner = operands[0].name;
    call.operands = operands + 1;
    call.items = raw + 1;
    call.boxed = boxed + 1;
    call.flags = flags + 1;
    call.count = count - 1;
    if (is_type) {
        const bcl_object *type = lookup(h, vm, (uint32_t)boxed[0].bits);
        owner = type && type->kind == BCL_TYPE ? type->name : NULL;
        if (!owner) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            goto done;
        }
    } else if (!boxed[0].bits) {
        status = dynamic_null_error(vm);
        goto done;
    }
    if (binder->channel == DYNAMIC_EVENT) {
        char adder[256];
        const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
        const char *start = owner;
        int hidden = 0;
        *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
        snprintf(adder, sizeof(adder), "add_%s", name);
        while (owner && status == XXEMUL_STATUS_OK && !out->bits && !hidden) {
            const xxemul_dotnet_class *type = dynamic_class(vm, owner);
            if (!type) break;
            /* The nearest accessible member with the name decides. */
            for (i = 0; i < program->method_def_count; ++i) {
                const xxemul_dotnet_method *method = program->methods + i;
                if (method->owner_token != type->token || !dynamic_visible(vm, binder, type, start, method->info.flags)) continue;
                if (!strcmp(method->info.name, adder)) out->bits = 1;
                else if (!strcmp(method->info.name, name) || (method->property_token && !strcmp(method->info.name + 4, name))) hidden = 1;
            }
            for (i = 0; i < program->field_count; ++i)
                if (program->fields[i].owner_token == type->token && !strcmp(program->fields[i].name, name) &&
                    dynamic_visible(vm, binder, type, start, program->fields[i].flags)) hidden = 1;
            status = xxemul_dotnet_vm_base_type(vm, owner, &owner);
        }
    } else if (binder->channel == DYNAMIC_INVOKE || binder->channel == DYNAMIC_NEW)
        status = dynamic_call(h, vm, &arena, binder, owner, (is_type ? DYNAMIC_IS_TYPE : 0) | (binder->channel == DYNAMIC_NEW ? DYNAMIC_IS_CONSTRUCTOR : 0),
                              receiver, boxed[0], name, &call, NULL, object_value(0), out);
    else if (binder->channel == DYNAMIC_DELEGATE)
        status = dynamic_delegate(h, vm, &arena, (binder->codec & DYNAMIC_DISCARD) != 0, boxed[0], &call, out);
    else if (binder->channel == DYNAMIC_GET_INDEX || binder->channel == DYNAMIC_SET_INDEX) {
        int setter = binder->channel == DYNAMIC_SET_INDEX;
        if (setter) --call.count;
        status = dynamic_index(h, vm, &arena, binder, owner, receiver, boxed[0], &call, setter ? operands + count - 1 : NULL,
                               boxed[count - 1], out);
    } else status = dynamic_member(h, vm, &arena, binder, owner, receiver, name, count > 1 ? operands + 1 : NULL,
                                   count > 1 ? boxed[1] : object_value(0), out);
done:
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    dynamic_release(&arena);
    return status;
}
