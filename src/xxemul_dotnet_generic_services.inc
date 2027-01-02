/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static xxemul_status bcl_framework_compare(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
    const xxemul_dotnet_value *a, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_type *interface = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    const xxemul_dotnet_signature *signature = linq_signature(m);
    const xxemul_dotnet_type *type;
    xxemul_dotnet_value receiver = a[0];
    int32_t order;
    xxemul_status status;
    uint8_t primitive;
    if (!interface || interface->argument_count != 1 || signature->parameter_count != 1 ||
        signature->return_type.element_type != 8) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    type = interface->arguments;
    if (strcmp(type->name, signature->parameters[0].name)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    primitive = collection_primitive(type);
    if (primitive && receiver.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        status = xxemul_dotnet_vm_unbox(vm, (uint32_t)receiver.bits, &receiver);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (primitive >= 3 && primitive <= 7) {
        int64_t left, right;
        if (!integer(receiver, &left) || !integer(a[1], &right)) return XXEMUL_STATUS_DECODE_ERROR;
        order = (int32_t)(left - right);
    } else {
        status = collection_compare(vm, type, receiver, a[1], &order);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)order);
    return XXEMUL_STATUS_OK;
}

typedef struct bcl_join_text {
    xxemul_dotnet_bcl_host *host;
    xxemul_dotnet_vm *vm;
    const xxemul_dotnet_type *element;
    const char *separator;
    size_t separator_size;
    bcl_object buffer;
    int has_item;
} bcl_join_text;

static xxemul_status bcl_join_append(void *context, xxemul_dotnet_value item, int *stop)
{
    bcl_join_text *join = context;
    char *text = NULL;
    size_t size = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    (void)stop;
    if (join->has_item)
        status = format_append(join->host, &join->buffer, join->separator, join->separator_size, 0, 0);
    join->has_item = 1;
    if (status == XXEMUL_STATUS_OK) status = collection_box(join->vm, join->element, &item);
    if (status == XXEMUL_STATUS_OK) status = stringify(join->host, join->vm, item, &text, &size);
    if (status == XXEMUL_STATUS_OK) status = format_append(join->host, &join->buffer, text, size, 0, 0);
    if (text) host_free(join->host, text, size + 1);
    return status;
}

static xxemul_status bcl_join_enumerable(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_type *parameters = linq_signature(m)->parameters;
    bcl_join_text join = {.host = h, .vm = vm};
    xxemul_status status;
    if (strcmp(parameters[0].name, "System.String") || !linq_sequence_type(parameters + 1))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    join.element = parameters[1].arguments;
    join.separator = get_string(vm, a[0], &join.separator_size);
    if (!join.separator && a[0].bits) return XXEMUL_STATUS_DECODE_ERROR;
    status = linq_each(h, vm, (uint32_t)a[1].bits, join.element, bcl_join_append, &join);
    if (status == XXEMUL_STATUS_OK)
        status = text_result(vm, join.buffer.bytes ? (const char *)join.buffer.bytes : "", join.buffer.length, out);
    host_free(h, join.buffer.bytes, join.buffer.capacity);
    return status;
}

static xxemul_status bcl_array_extended(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    int32_t indices[32];
    int set = !strcmp(m->name, "SetValue");
    size_t i, rank, index, first = set ? 2 : 1;
    uint32_t reference = (uint32_t)a[0].bits, boxed;
    xxemul_status status;
    everyday_array source;
    if (count == 1 && !strcmp(m->name, "Clone") && !strcmp(m->signature, "()System.Object")) {
        status = xxemul_dotnet_vm_clone_array(vm, reference, &boxed);
        if (status == XXEMUL_STATUS_OK) *out = object_value(boxed);
        return status;
    }
    if ((!set && strcmp(m->name, "GetValue")) || count <= first) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == first + 1 && (!strcmp(m->signature, set ? "(System.Object,System.Int32[])System.Void" : "(System.Int32[])System.Object") ||
                               !strcmp(m->signature, set ? "(System.Object,System.Int64[])System.Void" : "(System.Int64[])System.Object"))) {
        uint32_t vector = (uint32_t)a[first].bits;
        uint32_t dimensions;
        int32_t from;
        if (!vector) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "indices");
        status = xxemul_dotnet_vm_array_length(vm, vector, &rank);
        if (status != XXEMUL_STATUS_OK) return status;
        if (rank > sizeof(indices) / sizeof(*indices) || !rank || !xxemul_dotnet_vm_array_shape(vm, reference, &dimensions, &from) || rank != dimensions)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Indices length does not match the array rank.", NULL);
        for (i = 0; i < rank; ++i) {
            int64_t number;
            xxemul_dotnet_value item;
            status = xxemul_dotnet_vm_array_get(vm, vector, i, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!integer(item, &number)) return XXEMUL_STATUS_DECODE_ERROR;
            if (number < INT32_MIN || number > INT32_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            indices[i] = (int32_t)number;
        }
    } else {
        static const char *const texts[] = {"Array was not a one-dimensional array.", "Array was not a two-dimensional array.",
                                            "Array was not a three-dimensional array."};
        uint32_t dimensions;
        int32_t from;
        rank = count - first;
        if (rank > 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!xxemul_dotnet_vm_array_shape(vm, reference, &dimensions, &from) || rank != dimensions)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", texts[rank - 1], NULL);
        for (i = 0; i < rank; ++i) {
            int64_t number;
            if (!integer(a[first + i], &number)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (number < INT32_MIN || number > INT32_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            indices[i] = (int32_t)number;
        }
    }
    status = xxemul_dotnet_vm_array_index(vm, reference, indices, rank, &index);
    if (status != XXEMUL_STATUS_OK) return status;
    if (set) {
        status = everyday_read_array(vm, a[0], &source, "System.NullReferenceException");
        return status == XXEMUL_STATUS_OK ?
            everyday_array_set_object(vm, &source, index, a[1], NULL) : status;
    }
    status = xxemul_dotnet_vm_boxed_array_item(vm, reference, index, &boxed);
    if (status == XXEMUL_STATUS_OK) *out = object_value(boxed);
    return status;
}

static xxemul_status bcl_lazy_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    enum { LAZY_NEW, LAZY_RUNNING, LAZY_COMPLETE, LAZY_FAILED };
    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    bcl_object *record;
    xxemul_status status;
    if (!type || type->argument_count != 1 || !m->has_this || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->name, ".ctor") && count == 2 &&
        !strncmp(m->signature, "(System.Func`1<", sizeof("(System.Func`1<") - 1)) {
        if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        record = attach(h, vm, (uint32_t)a[0].bits, BCL_LAZY);
        if (!record) return XXEMUL_STATUS_LIMIT_REACHED;
        record->source = (uint32_t)a[1].bits;
        record->position = LAZY_NEW;
        return XXEMUL_STATUS_OK;
    }
    record = lookup(h, vm, (uint32_t)a[0].bits);
    if (!record || record->kind != BCL_LAZY || count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->name, "get_IsValueCreated") && !strcmp(m->signature, "()System.Boolean")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, record->position == LAZY_COMPLETE);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(m->name, "get_Value") || strncmp(m->signature, "()", 2) ||
        strcmp(m->signature + 2, type->arguments[0].name)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (record->position == LAZY_RUNNING) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    if (record->position == LAZY_FAILED) return xxemul_dotnet_vm_raise(vm, (uint32_t)record->target.bits);
    if (record->position == LAZY_COMPLETE) {
        *out = record->target;
        return XXEMUL_STATUS_OK;
    }
    record->position = LAZY_RUNNING;
    status = xxemul_dotnet_vm_invoke_delegate(vm, record->source, NULL, 0, out);
    if (status == XXEMUL_STATUS_OK) {
        record->target = *out;
        record->position = LAZY_COMPLETE;
    } else if (xxemul_dotnet_vm_exception(vm)) {
        record->target = object_value(xxemul_dotnet_vm_exception(vm));
        record->position = LAZY_FAILED;
    } else record->position = LAZY_NEW;
    if (record->position != LAZY_NEW) record->source = 0;
    return status;
}

static xxemul_status bcl_argument_exception(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    int plain = !strcmp(m->type_name, "System.ArgumentException");
    /* The name or the number of the culture stands in the place of the actual value. */
    const int culture = !strcmp(m->type_name, "System.Globalization.CultureNotFoundException");
    const int actual = count == 4 && !plain;
    const uint32_t inner = count == 4 && plain ? (uint32_t)a[3].bits : 0;
    bcl_object *details;
    uint32_t parameter, message;
    const char *name;
    size_t length;
    char general[512];
    if (count == 1 && !strcmp(m->name, "get_ParamName") && !strcmp(m->signature, "()System.String")) {
        parameter = xxemul_dotnet_vm_exception_parameter(vm, (uint32_t)a[0].bits);
        details = lookup(h, vm, (uint32_t)a[0].bits);
        if (!parameter && details && details->kind == BCL_EXCEPTION_DETAILS) parameter = details->source;
        *out = object_value(parameter);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(m->name, ".ctor") ||
        (!(count == 3 && !strcmp(m->signature, "(System.String,System.String)System.Void")) &&
         !(count == 4 && plain && !strcmp(m->signature, "(System.String,System.String,System.Exception)System.Void")) &&
         !(count == 4 && !strcmp(m->signature, "(System.String,System.Object,System.String)System.Void")) &&
         !(count == 4 && culture && (!strcmp(m->signature, "(System.String,System.Int32,System.String)System.Void") ||
                                     !strcmp(m->signature, "(System.String,System.String,System.String)System.Void"))) &&
         !(count == 2 && !plain && !culture && !strcmp(m->signature, "(System.String)System.Void"))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    parameter = (uint32_t)a[plain ? 2 : 1].bits;
    message = count >= 3 ? (uint32_t)a[plain ? 1 : count - 1].bits : 0;
    name = get_string(vm, object_value(parameter), &length);
    if ((name && length) || (actual && (culture || a[2].bits))) {
        static const char suffix[] = "\r\nParameter name: ", last[] = "\r\nActual value was ";
        const int number = culture && actual && strstr(m->signature, "System.Int32") != NULL;
        const char *text = message ? get_string(vm, object_value(message), NULL) : exception_default(m->type_name);
        const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits);
        size_t text_length;
        char *combined;
        custom_output joined = {.host = h};
        xxemul_status status;
        if (count >= 3 && !message && type) {
            snprintf(general, sizeof(general), "Exception of type '%s' was thrown.", type);
            text = general;
        }
        if (!text) return XXEMUL_STATUS_DECODE_ERROR;
        if (message) get_string(vm, object_value(message), &text_length);
        else text_length = strlen(text);
        custom_append(&joined, text, text_length);
        if (name && length) {
            custom_append(&joined, suffix, sizeof(suffix) - 1);
            custom_append(&joined, name, length);
        }
        if (number) {
            char shown[80];
            int size = snprintf(shown, sizeof(shown), "\r\n%d (0x%04x) is an invalid culture identifier.", (int)(int32_t)a[2].bits, (unsigned)a[2].bits);
            custom_append(&joined, shown, (size_t)size);
        } else if (actual && a[2].bits) {
            char *shown;
            size_t size;
            status = stringify(h, vm, a[2], &shown, &size);
            if (status != XXEMUL_STATUS_OK) {
                host_free(h, joined.buffer.bytes, joined.buffer.capacity);
                return status;
            }
            if (culture) custom_append(&joined, "\r\n", 2);
            else custom_append(&joined, last, sizeof(last) - 1);
            custom_append(&joined, shown, size);
            if (culture) custom_append(&joined, " is an invalid culture identifier.", 34);
            else custom_append(&joined, ".", 1);
            host_free(h, shown, size + 1);
        }
        status = custom_finish(&joined, &combined, &text_length);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_dotnet_vm_new_string(vm, combined, text_length, &message);
        host_free(h, combined, text_length + 1);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    details = attach(h, vm, (uint32_t)a[0].bits, BCL_EXCEPTION_DETAILS);
    if (!details) return XXEMUL_STATUS_LIMIT_REACHED;
    details->source = parameter;
    if (actual && !culture) details->target = a[2];
    return exception_construct(vm, a[0], m->type_name, count >= 3 || message, object_value(message), inner);
}
