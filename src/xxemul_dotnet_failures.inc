/* SPDX-License-Identifier: MIT */
/* How library methods fail on .NET Framework 4.8: the exception, its message, the parameter and the methods inside
 * the library. A condition such as "1>0" (argument 1 is above the length of argument 0) is checked before the
 * service runs. "?" completes an exception that the service raised itself. */
typedef struct library_failure {
    const char *method, *condition, *exception;
    const char *message, *parameter; /* NULL message: the service has it. %P is the full path of the first text. */
    uint16_t wide, narrow;           /* Lines of the stack trace in an x64 and in an x86 process, up to a zero. */
} library_failure;
#include "xxemul_dotnet_failures_table.inc"

static size_t failure_type_length(const char *name)
{
    const size_t length = strlen(name);
    size_t at = length, level = 0;
    if (!length || name[length - 1] != '>' || !strchr(name, '`')) return length;
    while (at--) {
        if (name[at] == '>') ++level;
        else if (name[at] == '<' && !--level) return at;
    }
    return length;
}

/* Compare the key "Type::Name(parameters)" with a method. */
static int failure_order(const char *key, const xxemul_dotnet_method_info *method, size_t type_length)
{
    const char *parts[3] = {method->type_name, "::", method->name};
    size_t lengths[3], i;
    const char *signature = strchr(method->signature, '(');
    lengths[0] = type_length;
    lengths[1] = 2;
    lengths[2] = strlen(method->name);
    for (i = 0; i < 3; ++i) {
        const int order = strncmp(key, parts[i], lengths[i]);
        if (order) return order;
        key += lengths[i];
    }
    if (!signature) return 1;
    for (; *key && *key == *signature; ++key, ++signature)
        if (*key == ')') return 0;
    return (unsigned char)*key - (unsigned char)*signature;
}

uint32_t xxemul_dotnet_library_failures(const xxemul_dotnet_method_info *method)
{
    size_t low = 0, high = sizeof(library_failures) / sizeof(*library_failures);
    const size_t type_length = failure_type_length(method->type_name);
    if (method->is_defined || !framework_assembly(method->assembly_name)) return UINT32_MAX;
    while (low < high) {
        const size_t middle = (low + high) / 2;
        if (failure_order(library_failures[middle].method, method, type_length) < 0) low = middle + 1;
        else high = middle;
    }
    if (low == sizeof(library_failures) / sizeof(*library_failures) || failure_order(library_failures[low].method, method, type_length))
        return UINT32_MAX;
    return (uint32_t)low + 1;
}

/* The length of a text, an array, a collection or a StringBuilder. */
static int failure_length(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value argument, int64_t *length)
{
    const bcl_object *object;
    size_t size;
    if (argument.kind != XXEMUL_DOTNET_VALUE_OBJECT || !argument.bits || argument.bits > UINT32_MAX) return 0;
    if (xxemul_dotnet_vm_get_string(vm, (uint32_t)argument.bits, NULL)) {
        *length = (int64_t)xxemul_dotnet_vm_string_units(vm, (uint32_t)argument.bits, NULL);
        return 1;
    }
    if (xxemul_dotnet_vm_array_length(vm, (uint32_t)argument.bits, &size) == XXEMUL_STATUS_OK) {
        *length = (int64_t)size;
        return 1;
    }
    object = lookup(h, vm, (uint32_t)argument.bits);
    if (object && object->kind == BCL_COLLECTION && object->collection) {
        *length = object->collection->count;
        return 1;
    }
    if (object && object->kind == BCL_UTILITY && object->channel == BCL_BUILDER && object->bytes) {
        *length = (int64_t)object->length;
        return 1;
    }
    return 0;
}

static int failure_applies(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *condition, const xxemul_dotnet_value *arguments, size_t count)
{
    const size_t first = (size_t)(*condition - '0');
    const char *at = condition + 1;
    int64_t left = 0, right = 0;
    size_t size;
    const char *text;
    if (first >= count) return 0;
    if (*at == 'n') return arguments[first].kind == XXEMUL_DOTNET_VALUE_OBJECT && !arguments[first].bits;
    if (*at == 'z') return failure_length(h, vm, arguments[first], &left) && !left;
    if (*at == 'e') return (text = get_string(vm, arguments[first], &size)) != NULL && !size;
    if (*at == '|') {
        if ((text = get_string(vm, arguments[first], &size)) == NULL) return 0;
        for (; size; --size, ++text)
            if ((unsigned char)*text < 32 || strchr("\"<>|", *text)) return 1;
        return 0;
    }
    /* The rows know only arrays that start at 0. */
    for (size = 0; size < count; ++size) {
        int32_t lower;
        if (arguments[size].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
            xxemul_dotnet_vm_array_shape(vm, (uint32_t)arguments[size].bits, NULL, &lower) && lower) return 0;
    }
    /* A collection or an array on the left stands for its length. */
    if (!integer(arguments[first], &left) && !failure_length(h, vm, arguments[first], &left)) return 0;
    if (*at == '-') return left < 0;
    if (*at == '^') return left > strtol(at + 1, NULL, 10);
    if (*at == '_') return left < strtol(at + 1, NULL, 10);
    if (*at == '+') {
        const long second = strtol(at + 1, (char **)&at, 10);
        /* "1+4s" adds a number, "1+2" an argument. */
        if (*at == 's') {
            right = second;
            ++at;
        } else if (second < 0 || (size_t)second >= count || !integer(arguments[second], &right)) return 0;
        if (left < 0 || right < 0) return 0;
        left += right;
    }
    if (at[1] < '0' || (size_t)(at[1] - '0') >= count) return 0;
    if (*at == ':') return integer(arguments[at[1] - '0'], &right) && left > right;
    if (!failure_length(h, vm, arguments[at[1] - '0'], &right)) return 0;
    return *at == '>' ? left > right : *at == 'g' ? left >= right : *at == '<' && left < right;
}

/* The message of a row. The caller frees it. */
static char *failure_message(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *pattern, const xxemul_dotnet_value *arguments, size_t count)
{
    const char *hole = strchr(pattern, '%'), *path = NULL;
    size_t length = strlen(pattern) + 1, base = 0, size = 0, i, at;
    char *text;
    for (i = 0; hole && !path && i < count; ++i) path = get_string(vm, arguments[i], &size);
    if (!path && count) {
        const bcl_object *object = lookup(h, vm, (uint32_t)arguments[0].bits);
        if (object && object->kind == BCL_FILE_INFO && object->name) {
            path = object->name;
            size = strlen(path);
        } else hole = NULL;
    }
    /* A relative path starts in the folder of the program. */
    if (hole && hole[1] == 'P' && !(size > 1 && path[1] == ':') && !(size && (path[0] == '\\' || path[0] == '/')))
        for (base = strlen(h->entry_path); base && h->entry_path[base - 1] != '/' && h->entry_path[base - 1] != '\\'; --base) {}
    text = malloc(length + base + size);
    if (!text) return NULL;
    at = hole ? (size_t)(hole - pattern) : length - 1;
    memcpy(text, pattern, at);
    if (hole) {
        memcpy(text + at, h->entry_path, base);
        memcpy(text + at + base, path, size);
        for (i = 0; hole[1] == 'P' && i < base + size; ++i)
            if (text[at + i] == '/') text[at + i] = '\\';
        strcpy(text + at + base + size, hole + 2);
    } else text[at] = 0;
    return text;
}

static xxemul_status failure_describe(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const library_failure *row, uint32_t reference,
                                      const xxemul_dotnet_value *arguments, size_t count)
{
    char *message = row->message ? failure_message(h, vm, row->message, arguments, count) : NULL;
    xxemul_status status = row->message && !message ? XXEMUL_STATUS_OUT_OF_MEMORY :
                           xxemul_dotnet_vm_describe_exception(vm, reference, message, row->parameter);
    /* The name of the file is also a property of the exception. */
    if (status == XXEMUL_STATUS_OK && message && !strcmp(row->exception, "System.IO.FileNotFoundException")) {
        const char *begin = strchr(message, '\''), *end = strrchr(message, '\'');
        xxemul_dotnet_value name;
        bcl_object *details;
        if (begin && end > begin) {
            status = text_result(vm, begin + 1, (size_t)(end - begin) - 1, &name);
            if (status == XXEMUL_STATUS_OK) {
                details = attach(h, vm, reference, BCL_EXCEPTION_DETAILS);
                if (details) details->source = (uint32_t)name.bits;
                else status = XXEMUL_STATUS_LIMIT_REACHED;
            }
        }
    }
    free(message);
    return status;
}

xxemul_status xxemul_dotnet_library_check(void *host, xxemul_dotnet_vm *vm, uint32_t first, const xxemul_dotnet_value *arguments, size_t count,
                                          uint32_t *library)
{
    const size_t rows = sizeof(library_failures) / sizeof(*library_failures);
    const library_failure *row = library_failures + first - 1;
    const char *method = row->method;
    for (; row < library_failures + rows && row->method == method; ++row) {
        xxemul_status status;
        if (*row->condition == '?' || *row->condition == '!') break;
        if (!failure_applies(host, vm, row->condition, arguments, count)) continue;
        *library = (uint32_t)(row - library_failures) + 1;
        status = xxemul_dotnet_vm_raise_type(vm, row->exception);
        if (xxemul_dotnet_vm_exception(vm) &&
            failure_describe(host, vm, row, xxemul_dotnet_vm_exception(vm), arguments, count) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_OUT_OF_MEMORY;
        return status;
    }
    return XXEMUL_STATUS_OK;
}

uint32_t xxemul_dotnet_library_failed(void *host, xxemul_dotnet_vm *vm, uint32_t first, uint32_t reference,
                                      const xxemul_dotnet_value *arguments, size_t count)
{
    const size_t rows = sizeof(library_failures) / sizeof(*library_failures);
    const library_failure *row = library_failures + first - 1, *found = NULL;
    const char *method = row->method, *type = xxemul_dotnet_vm_object_type(vm, reference);
    const uint32_t given = xxemul_dotnet_vm_exception_message(vm, reference);
    const char *text = given ? xxemul_dotnet_vm_get_string(vm, given, NULL) : NULL;
    if (!type) return 0;
    for (; row < library_failures + rows && row->method == method; ++row) {
        if ((*row->condition != '?' && *row->condition != '!') || strcmp(row->exception, type)) continue;
        if (!found) found = row;
        if (text && row->message && !strcmp(row->message, text)) {
            found = row;
            break;
        }
    }
    if (!found) return 0;
    /* A message that the service wrote stays, except where "!" says that Windows has another one. */
    if (!text || *found->condition == '!') (void)failure_describe(host, vm, found, reference, arguments, count);
    else if (!found->message) (void)xxemul_dotnet_vm_describe_exception(vm, reference, NULL, found->parameter);
    return (uint32_t)(found - library_failures) + 1;
}
