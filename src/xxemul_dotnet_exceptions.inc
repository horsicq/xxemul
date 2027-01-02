/* SPDX-License-Identifier: MIT */

/* System.Version and the exceptions that keep more than a message. */

static int32_t version_compare(const bcl_object *left, const bcl_object *right)
{
    const int32_t *a = (const int32_t *)(const void *)left->bytes, *b = (const int32_t *)(const void *)right->bytes;
    unsigned i;
    for (i = 0; i < 4; ++i) if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
    return 0;
}

static uint32_t version_hash(const bcl_object *o)
{
    const uint32_t *part = (const uint32_t *)(const void *)o->bytes;
    return (part[0] & 15) << 28 | (part[1] & 255) << 20 | (part[2] & 255) << 12 | (part[3] & 0xfff);
}

/* The record of a Version, NULL for another object. */
static bcl_object *version_record(xxemul_dotnet_vm *vm, xxemul_dotnet_value item)
{
    xxemul_dotnet_bcl_host *h = xxemul_dotnet_vm_bcl_context(vm);
    bcl_object *o = h && item.kind == XXEMUL_DOTNET_VALUE_OBJECT && item.bits ? lookup(h, vm, (uint32_t)item.bits) : NULL;
    return o && o->kind == BCL_VERSION ? o : NULL;
}

static void version_text(const bcl_object *o, int fields, char text[64])
{
    const int32_t *part = (const int32_t *)(const void *)o->bytes;
    size_t used = 0;
    int i;
    text[0] = 0;
    for (i = 0; i < fields; ++i) used += (size_t)snprintf(text + used, 64 - used, "%s%d", i ? "." : "", part[i]);
}

static int version_fields(const bcl_object *o)
{
    const int32_t *part = (const int32_t *)(const void *)o->bytes;
    return part[2] < 0 ? 2 : part[3] < 0 ? 3 : 4;
}

static xxemul_status version_store(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, const int32_t part[4], xxemul_dotnet_value *out)
{
    bcl_object *o;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (reference) o = attach(h, vm, reference, BCL_VERSION);
    else status = new_host_object(h, vm, "System.Version", BCL_VERSION, &o);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!o || !(o->bytes = host_alloc(h, 4 * sizeof(*part)))) return XXEMUL_STATUS_LIMIT_REACHED;
    o->length = o->capacity = 4 * sizeof(*part);
    memcpy(o->bytes, part, 4 * sizeof(*part));
    if (out) *out = object_value(o->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status version_parse(xxemul_dotnet_vm *vm, const char *text, size_t length, int attempt, int32_t part[4], int *valid)
{
    static const char negative[] = "Version's parameters must be greater than or equal to zero.";
    const char *exception = NULL, *message = NULL, *parameter = NULL;
    size_t begin = 0, end, dots = 0;
    unsigned i;
    *valid = 0;
    part[2] = part[3] = -1;
    for (end = 0; end < length; ++end) dots += text[end] == '.';
    if (dots < 1 || dots > 3) {
        exception = "System.ArgumentException";
        message = "Version string portion was too short or too long.";
    }
    for (i = 0; i <= dots && !exception; ++i) {
        uint64_t bits;
        everyday_number_status status;
        for (end = begin; end < length && text[end] != '.'; ++end) {}
        status = everyday_integer_text(text + begin, end - begin, 7, 32, 1, &bits);
        begin = end + 1;
        if (status == EVERYDAY_NUMBER_FORMAT) {
            exception = "System.FormatException";
            message = "Input string was not in a correct format.";
        } else if (status == EVERYDAY_NUMBER_OVERFLOW) {
            exception = "System.OverflowException";
            message = "Value was either too large or too small for an Int32.";
        } else if ((part[i] = (int32_t)bits) < 0) {
            exception = "System.ArgumentOutOfRangeException";
            message = negative;
            parameter = "version";
        }
    }
    if (exception) return attempt ? XXEMUL_STATUS_OK : xxemul_dotnet_vm_raise_detail(vm, exception, message, parameter);
    *valid = 1;
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_version_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    static const char *const names[] = {"major", "minor", "build", "revision"};
    static const char *const getters[] = {"get_Major", "get_Minor", "get_Build", "get_Revision"};
    const char *name = m->name, *text;
    int32_t part[4] = {0, 0, -1, -1};
    bcl_object *o, *other;
    xxemul_status status;
    size_t i, length;
    int valid, constructor = m->has_this && !strcmp(name, ".ctor"), attempt = !strcmp(name, "TryParse");
    if (constructor && strncmp(m->signature, "(System.String)", 15)) {
        for (i = 1; i < count; ++i) {
            part[i - 1] = (int32_t)a[i].bits;
            if (part[i - 1] < 0) break;
        }
        /* The first argument is the first to be checked. */
        if (i < count) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
            "Version's parameters must be greater than or equal to zero.", names[i - 1]);
        return version_store(h, vm, (uint32_t)a[0].bits, part, NULL);
    }
    if (constructor || (!m->has_this && (attempt || !strcmp(name, "Parse")))) {
        xxemul_dotnet_value created = object_value(0);
        const xxemul_dotnet_value *input = constructor ? a + 1 : a;
        text = input->bits ? get_string(vm, *input, &length) : NULL;
        valid = 0;
        if (!text && !attempt) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "input");
        status = text ? version_parse(vm, text, length, attempt, part, &valid) : XXEMUL_STATUS_OK;
        if (status == XXEMUL_STATUS_OK && valid) status = version_store(h, vm, constructor ? (uint32_t)a[0].bits : 0, part, &created);
        if (status != XXEMUL_STATUS_OK || constructor) return status;
        if (!attempt) {
            *out = created;
            return XXEMUL_STATUS_OK;
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)valid);
        return xxemul_dotnet_vm_write_reference(vm, a[1], created);
    }
    o = count ? version_record(vm, a[0]) : NULL;
    other = count == 2 ? version_record(vm, a[1]) : NULL;
    if (!m->has_this && count == 2 && !strncmp(name, "op_", 3)) {
        int32_t order;
        if (!strcmp(name, "op_Equality") || !strcmp(name, "op_Inequality"))
            order = o && other ? version_compare(o, other) : a[0].bits != a[1].bits;
        else {
            /* a > b is b < a, a < b is a.CompareTo(b) < 0. */
            int swapped = !strncmp(name, "op_Greater", 10);
            const bcl_object *left = swapped ? other : o, *right = swapped ? o : other;
            if (!left) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "v1");
            order = right ? version_compare(left, right) : 1;
            if (swapped) order = -order;
        }
        return clock_comparison(name, order, out);
    }
    if (!o || !m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < 4 && count == 1; ++i)
        if (!strcmp(name, getters[i])) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, ((const uint32_t *)(const void *)o->bytes)[i]);
            return XXEMUL_STATUS_OK;
        }
    if (!strcmp(name, "get_MajorRevision") || !strcmp(name, "get_MinorRevision")) {
        uint32_t revision = ((const uint32_t *)(const void *)o->bytes)[3];
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)(int32_t)(int16_t)(name[6] == 'j' ? revision >> 16 : revision));
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "ToString") && count <= 2) {
        char buffer[64];
        int fields = version_fields(o), wanted = count == 2 ? (int32_t)a[1].bits : fields;
        if (wanted < 0 || wanted > fields) {
            snprintf(buffer, sizeof(buffer), "Argument must be between 0 and %d.", fields);
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", buffer, "fieldCount");
        }
        version_text(o, wanted, buffer);
        return text_result(vm, buffer, strlen(buffer), out);
    }
    if (!strcmp(name, "GetHashCode")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, version_hash(o));
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "Clone")) {
        memcpy(part, o->bytes, sizeof(part));
        return version_store(h, vm, 0, part, out);
    }
    if (count == 2 && !strcmp(name, "Equals")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, other && !version_compare(o, other));
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "CompareTo")) {
        if (a[1].bits && !other) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Object must be of type Version.", NULL);
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)(other ? version_compare(o, other) : 1));
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* The inner exceptions of an AggregateException as Exception[]. 0 if it has none. */
static uint32_t aggregate_inner(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference)
{
    const bcl_object *details = lookup(h, vm, reference);
    return details && details->kind == BCL_EXCEPTION_DETAILS ? (uint32_t)details->target.bits : 0;
}

/* Its length. An exception of a task keeps only InnerException. */
static xxemul_status aggregate_length(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, size_t *length)
{
    uint32_t array = aggregate_inner(h, vm, reference);
    *length = xxemul_dotnet_vm_exception_inner(vm, reference) != 0;
    return array ? xxemul_dotnet_vm_array_length(vm, array, length) : XXEMUL_STATUS_OK;
}

static xxemul_status aggregate_item(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, size_t index, xxemul_dotnet_value *item)
{
    uint32_t array = aggregate_inner(h, vm, reference);
    if (array) return xxemul_dotnet_vm_array_get(vm, array, index, item);
    *item = object_value(xxemul_dotnet_vm_exception_inner(vm, reference));
    return XXEMUL_STATUS_OK;
}

/* Store an array of inner exceptions. The array belongs to the exception. */
static xxemul_status aggregate_store(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value object, int given,
                                     xxemul_dotnet_value message, xxemul_dotnet_value array)
{
    bcl_object *details;
    xxemul_dotnet_value first = object_value(0);
    xxemul_status status;
    size_t length, i;
    status = xxemul_dotnet_vm_array_length(vm, (uint32_t)array.bits, &length);
    for (i = length; status == XXEMUL_STATUS_OK && i-- > 0;) {
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)array.bits, i, &first);
        if (status == XXEMUL_STATUS_OK && !first.bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "An element of innerExceptions was null.", NULL);
    }
    if (status != XXEMUL_STATUS_OK) return status;
    details = attach(h, vm, (uint32_t)object.bits, BCL_EXCEPTION_DETAILS);
    if (!details) return XXEMUL_STATUS_LIMIT_REACHED;
    details->target = array;
    return exception_construct(vm, object, "System.AggregateException", given, message, (uint32_t)first.bits);
}

/* A new AggregateException with the message of another one. */
static xxemul_status aggregate_copy(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source, const xxemul_dotnet_value *array,
                                    xxemul_dotnet_value *out)
{
    char buffer[512];
    uint32_t message = xxemul_dotnet_vm_exception_message(vm, source), reference;
    bcl_root root = {.values = {array}, .reference = &message};
    xxemul_status status = XXEMUL_STATUS_OK;
    host_root(h, vm, &root);
    if (!message) {
        const char *text = exception_message(vm, source, buffer, sizeof(buffer));
        status = xxemul_dotnet_vm_new_string(vm, text, strlen(text), &message);
    }
    if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_object(vm, "System.AggregateException", &reference);
    if (status == XXEMUL_STATUS_OK) {
        *out = object_value(reference);
        root.values[1] = out;
        status = aggregate_store(h, vm, *out, 1, object_value(message), *array);
    }
    host_unroot(h, &root);
    return status;
}

static xxemul_status aggregate_flatten(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t source, xxemul_dotnet_value *array)
{
    linq_cursor pending = {0}, found = {0};
    bcl_root root = {.cursor = &pending}, second = {.cursor = &found};
    xxemul_dotnet_type element = {.element_type = 18, .name = "System.Exception", .supported = 1};
    xxemul_status status;
    size_t at, i, length;
    uint32_t reference;
    host_root(h, vm, &root);
    host_root(h, vm, &second);
    status = linq_add_row(h, &pending, object_value(source));
    for (at = 0; status == XXEMUL_STATUS_OK && at < pending.length; ++at) {
        uint32_t aggregate = (uint32_t)pending.rows[at].item.bits;
        if ((status = linq_charge(h)) != XXEMUL_STATUS_OK) break;
        status = aggregate_length(h, vm, aggregate, &length);
        for (i = 0; status == XXEMUL_STATUS_OK && i < length; ++i) {
            xxemul_dotnet_value item;
            status = aggregate_item(h, vm, aggregate, i, &item);
            if (status == XXEMUL_STATUS_OK)
                status = linq_add_row(h, xxemul_dotnet_vm_object_is(vm, (uint32_t)item.bits, "System.AggregateException") == 1 ? &pending : &found, item);
        }
    }
    if (status == XXEMUL_STATUS_OK) status = linq_array_from_rows(vm, &found, &element, &reference);
    if (status == XXEMUL_STATUS_OK) *array = object_value(reference);
    host_unroot(h, &second);
    host_unroot(h, &root);
    linq_cursor_clear(h, &pending);
    linq_cursor_clear(h, &found);
    return status;
}

static xxemul_status aggregate_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    const char *name = m->name, *sig = m->signature;
    const uint32_t self = count ? (uint32_t)a[0].bits : 0;
    xxemul_dotnet_value array = object_value(0);
    bcl_root root = {.values = {&array}};
    xxemul_status status;
    uint32_t reference;
    size_t length, i;
    if (!m->has_this || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, ".ctor")) {
        int given = count > 1 && !strncmp(sig, "(System.String", 14);
        xxemul_dotnet_value message = given ? a[1] : object_value(0), input = a[count - 1];
        int inner = strstr(sig, "System.Exception") != NULL;
        if (inner && !input.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.",
            strstr(sig, "System.Exception)") ? "innerException" : "innerExceptions");
        host_root(h, vm, &root);
        if (!inner || strstr(sig, "System.Exception)")) {
            status = xxemul_dotnet_vm_new_array(vm, "System.Exception", (size_t)inner, &reference);
            if (status == XXEMUL_STATUS_OK) {
                array = object_value(reference);
                if (inner) status = xxemul_dotnet_vm_array_set(vm, reference, 0, input);
            }
        } else if (strstr(sig, "System.Collections.Generic.IEnumerable`1<") || strstr(sig, "System.Exception[])")) {
            const xxemul_dotnet_type *parameter = signature->parameters + signature->parameter_count - 1;
            xxemul_dotnet_type element = {.element_type = 18, .name = "System.Exception", .supported = 1};
            linq_cursor cursor = {.source = (uint32_t)input.bits, .element = parameter->argument_count == 1 ? parameter->arguments : &element};
            bcl_root second = {.cursor = &cursor};
            host_root(h, vm, &second);
            status = linq_materialize(h, vm, &cursor, &element, NULL, &array);
            host_unroot(h, &second);
            linq_cursor_clear(h, &cursor);
        } else status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (status == XXEMUL_STATUS_OK) status = aggregate_store(h, vm, a[0], given, message, array);
        host_unroot(h, &root);
        return status;
    }
    if (count == 1 && !strcmp(name, "get_InnerExceptions")) {
        const xxemul_dotnet_type element = {.element_type = 18, .name = "System.Exception", .supported = 1};
        const xxemul_dotnet_type *type = NULL;
        bcl_object *view;
        array = object_value(aggregate_inner(h, vm, self));
        host_root(h, vm, &root);
        status = XXEMUL_STATUS_OK;
        if (!array.bits) {
            status = aggregate_length(h, vm, self, &length);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_array(vm, "System.Exception", length, &reference);
            if (status == XXEMUL_STATUS_OK) {
                array = object_value(reference);
                if (length) status = xxemul_dotnet_vm_array_set(vm, reference, 0, object_value(xxemul_dotnet_vm_exception_inner(vm, self)));
            }
        }
        if (status == XXEMUL_STATUS_OK)
            status = xxemul_dotnet_vm_construct_type(vm, "System.Collections.ObjectModel.ReadOnlyCollection`1", 18, &element, 1, &type);
        if (status == XXEMUL_STATUS_OK) status = new_host_object(h, vm, type->name, BCL_COLLECTION_VIEW, &view);
        host_unroot(h, &root);
        if (status != XXEMUL_STATUS_OK) return status;
        view->source = (uint32_t)array.bits;
        view->channel = COLLECTION_READONLY;
        *out = object_value(view->reference);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "Flatten")) {
        status = aggregate_flatten(h, vm, self, &array);
        return status == XXEMUL_STATUS_OK ? aggregate_copy(h, vm, self, &array, out) : status;
    }
    if (count == 2 && !strcmp(name, "Handle")) {
        linq_cursor rest = {0};
        xxemul_dotnet_type element = {.element_type = 18, .name = "System.Exception", .supported = 1};
        xxemul_dotnet_value item = {0}, answer, created = object_value(0);
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "predicate");
        root.values[1] = &item;
        root.values[2] = &created;
        root.cursor = &rest;
        host_root(h, vm, &root);
        status = aggregate_length(h, vm, self, &length);
        for (i = 0; status == XXEMUL_STATUS_OK && i < length; ++i) {
            status = aggregate_item(h, vm, self, i, &item);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)a[1].bits, &item, 1, &answer);
            if (status == XXEMUL_STATUS_OK && !answer.bits) status = linq_add_row(h, &rest, item);
        }
        if (status == XXEMUL_STATUS_OK && rest.length) {
            status = linq_array_from_rows(vm, &rest, &element, &reference);
            if (status == XXEMUL_STATUS_OK) {
                array = object_value(reference);
                status = aggregate_copy(h, vm, self, &array, &created);
            }
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_raise(vm, (uint32_t)created.bits);
        }
        host_unroot(h, &root);
        linq_cursor_clear(h, &rest);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* Exception.GetBaseException. An aggregate with one exception stands for it. */
static xxemul_status exception_base(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, xxemul_dotnet_value *out)
{
    int aggregate = xxemul_dotnet_vm_object_is(vm, reference, "System.AggregateException") == 1;
    for (;;) {
        uint32_t inner = xxemul_dotnet_vm_exception_inner(vm, reference);
        size_t length = 1;
        xxemul_status status;
        if (aggregate) {
            if (xxemul_dotnet_vm_object_is(vm, reference, "System.AggregateException") != 1) break;
            status = aggregate_length(h, vm, reference, &length);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (!inner || length != 1) break;
        reference = inner;
    }
    *out = object_value(reference);
    return XXEMUL_STATUS_OK;
}

/* The constructors and properties that the plain exceptions do not have. */
static xxemul_status exception_details_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                            const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *type = m->type_name, *name = m->name, *sig = m->signature;
    int file = !strcmp(type, "System.IO.FileNotFoundException"), disposed = !strcmp(type, "System.ObjectDisposedException");
    bcl_object *details;
    xxemul_status status;
    if (!m->has_this || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(type, "System.AggregateException")) return aggregate_call(h, vm, m, a, count, out);
    details = lookup(h, vm, (uint32_t)a[0].bits);
    if (details && details->kind != BCL_EXCEPTION_DETAILS) details = NULL;
    if (count == 1 && ((file && !strcmp(name, "get_FileName")) || (disposed && !strcmp(name, "get_ObjectName")))) {
        if (disposed && (!details || !details->source)) return text_result(vm, "", 0, out);
        *out = object_value(details ? details->source : 0);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && file && !strcmp(name, "get_FusionLog")) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(type, "System.ArgumentOutOfRangeException") && !strcmp(name, "get_ActualValue")) {
        *out = details && details->target.kind == XXEMUL_DOTNET_VALUE_OBJECT ? details->target : object_value(0);
        return XXEMUL_STATUS_OK;
    }
    if (strcmp(name, ".ctor")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (file && count >= 3 && !strncmp(sig, "(System.String,System.String", 28) && a[1].bits) {
        details = attach(h, vm, (uint32_t)a[0].bits, BCL_EXCEPTION_DETAILS);
        if (!details) return XXEMUL_STATUS_LIMIT_REACHED;
        details->source = (uint32_t)a[2].bits;
        return exception_construct(vm, a[0], type, 1, a[1], count == 4 ? (uint32_t)a[3].bits : 0);
    }
    if (disposed && (!strcmp(sig, "(System.String)System.Void") || !strcmp(sig, "(System.String,System.String)System.Void"))) {
        size_t size = 0, used = 0;
        const char *object = a[1].bits ? get_string(vm, a[1], &size) : NULL, *text;
        custom_output buffer = {.host = h};
        char *joined;
        uint32_t message;
        text = count == 3 && a[2].bits ? get_string(vm, a[2], &used) : exception_default(type);
        if (count == 3 && !a[2].bits) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        custom_append(&buffer, text, used ? used : strlen(text));
        if (size) {
            custom_append(&buffer, "\r\nObject name: '", 16);
            custom_append(&buffer, object, size);
            custom_append(&buffer, "'.", 2);
        }
        status = custom_finish(&buffer, &joined, &used);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_dotnet_vm_new_string(vm, joined, used, &message);
        host_free(h, joined, used + 1);
        if (status != XXEMUL_STATUS_OK) return status;
        details = attach(h, vm, (uint32_t)a[0].bits, BCL_EXCEPTION_DETAILS);
        if (!details) return XXEMUL_STATUS_LIMIT_REACHED;
        details->source = (uint32_t)a[1].bits;
        return exception_construct(vm, a[0], type, 1, object_value(message), 0);
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
