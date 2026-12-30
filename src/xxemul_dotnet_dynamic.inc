/* SPDX-License-Identifier: MIT */

/* Roslyn emits a static CallSite<T> per dynamic expression. The binder
 * describes the operation. The target delegate belongs to one site and
 * evaluates the operands anew on each call, including after a GC. */
enum { DYNAMIC_ARGUMENT, DYNAMIC_ADD, DYNAMIC_WRITE_LINE, DYNAMIC_CONVERT, DYNAMIC_SITE, DYNAMIC_TARGET };

static int dynamic_arguments(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value array, int invoke)
{
    size_t i, n;
    if (array.kind != XXEMUL_DOTNET_VALUE_OBJECT ||
        xxemul_dotnet_vm_array_length(vm, (uint32_t)array.bits, &n) != XXEMUL_STATUS_OK || n != 2) return 0;
    for (i = 0; i < n; ++i) {
        xxemul_dotnet_value arg;
        bcl_object *info;
        if (xxemul_dotnet_vm_array_get(vm, (uint32_t)array.bits, i, &arg) != XXEMUL_STATUS_OK ||
            arg.kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
        info = lookup(h, vm, (uint32_t)arg.bits);
        if (!info || info->kind != BCL_DYNAMIC || info->channel != DYNAMIC_ARGUMENT) return 0;
        /* IsStaticType applies to the receiver of Console.WriteLine only. */
        if (!!(info->codec & 32) != (invoke && !i)) return 0;
    }
    return 1;
}

static xxemul_status dynamic_binder(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    unsigned operation;
    bcl_object *record;
    xxemul_status status;
    const char *type = "System.Runtime.CompilerServices.CallSiteBinder";
    if (m->has_this || !count || a[0].kind != XXEMUL_DOTNET_VALUE_I4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "Microsoft.CSharp.RuntimeBinder.CSharpArgumentInfo")) {
        if (strcmp(m->name, "Create") || count != 2 || a[1].bits ||
            (a[0].bits != 0 && a[0].bits != 1 && a[0].bits != 3 && a[0].bits != 33)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type = m->type_name;
        operation = DYNAMIC_ARGUMENT;
    } else if (strcmp(m->type_name, "Microsoft.CSharp.RuntimeBinder.Binder")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else if (!strcmp(m->name, "BinaryOperation") && count == 4 && a[0].bits <= 1 &&
             a[1].kind == XXEMUL_DOTNET_VALUE_I4 && !a[1].bits && dynamic_arguments(h, vm, a[3], 0)) {
        operation = DYNAMIC_ADD; /* ExpressionType.Add */
    } else if (!strcmp(m->name, "InvokeMember") && count == 5 && a[0].bits == 256 && !a[2].bits && dynamic_arguments(h, vm, a[4], 1)) {
        size_t n;
        const char *name = get_string(vm, a[1], &n);
        if (!name || n != 9 || memcmp(name, "WriteLine", 9)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        operation = DYNAMIC_WRITE_LINE;
    } else if (!strcmp(m->name, "Convert") && count == 3 && !(a[0].bits & ~UINT64_C(17))) {
        record = lookup(h, vm, (uint32_t)a[1].bits);
        if (!record || record->kind != BCL_TYPE || strcmp(record->name, "System.Int32")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        operation = DYNAMIC_CONVERT;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = new_host_object(h, vm, type, BCL_DYNAMIC, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->channel = operation;
    record->codec = (unsigned)a[0].bits;
    *out = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status dynamic_site(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                  const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    const xxemul_dotnet_type *delegate;
    bcl_object *site, *target, *binder;
    xxemul_dotnet_root root;
    xxemul_status status;
    if (!type || type->argument_count != 1 || m->has_this || strcmp(m->name, "Create") ||
        count != 1 || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    binder = lookup(h, vm, (uint32_t)a[0].bits);
    if (!binder || binder->kind != BCL_DYNAMIC) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    delegate = type->arguments;
    if (!delegate->argument_count || strcmp(delegate->arguments[0].name, "System.Runtime.CompilerServices.CallSite"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (binder->channel == DYNAMIC_ADD) {
        if (delegate->argument_count != 4 || !collection_type_is(delegate->name, "System.Func`4") ||
            strcmp(delegate->arguments[3].name, "System.Object")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel == DYNAMIC_WRITE_LINE) {
        if (delegate->argument_count != 3 || !collection_type_is(delegate->name, "System.Action`3") ||
            strcmp(delegate->arguments[1].name, "System.Type") || strcmp(delegate->arguments[2].name, "System.Object"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel == DYNAMIC_CONVERT) {
        if (delegate->argument_count != 3 || !collection_type_is(delegate->name, "System.Func`3") ||
            strcmp(delegate->arguments[1].name, "System.Object") || strcmp(delegate->arguments[2].name, "System.Int32"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = new_host_object(h, vm, type->name, BCL_DYNAMIC, &site);
    if (status != XXEMUL_STATUS_OK) return status;
    site->channel = DYNAMIC_SITE;
    site->source = binder->reference;
    *out = object_value(site->reference);
    xxemul_dotnet_vm_push_root(vm, &root, *out);
    status = new_host_object(h, vm, delegate->name, BCL_DYNAMIC, &target);
    if (status == XXEMUL_STATUS_OK) {
        target->channel = DYNAMIC_TARGET;
        target->source = site->reference;
        status = xxemul_dotnet_vm_set_call_site_target(vm, site->reference, delegate, target->reference);
    }
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static int dynamic_integer(xxemul_dotnet_vm *vm, xxemul_dotnet_value operand, const char *type, int64_t *number, int *wide)
{
    if (operand.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        if (!operand.bits) return 0;
        type = xxemul_dotnet_vm_object_type(vm, (uint32_t)operand.bits);
        if (!type || xxemul_dotnet_vm_unbox(vm, (uint32_t)operand.bits, &operand) != XXEMUL_STATUS_OK) return 0;
    }
    if (!strcmp(type, "System.Int64")) *wide = 1;
    else if (strcmp(type, "System.Int32")) return 0;
    return integer(operand, number);
}

static xxemul_status dynamic_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *target,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                    xxemul_dotnet_value *out)
{
    const bcl_object *site = lookup(h, vm, target->source), *binder;
    const xxemul_dotnet_type *delegate = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    xxemul_status status;
    int64_t left, right;
    int wide = 0;
    if (!site || site->kind != BCL_DYNAMIC || site->channel != DYNAMIC_SITE || !delegate || count < 3 ||
        a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT || a[1].bits != site->reference ||
        strcmp(m->type_name, xxemul_dotnet_vm_object_type(vm, target->reference))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    binder = lookup(h, vm, site->source);
    if (!binder || binder->kind != BCL_DYNAMIC) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (binder->channel == DYNAMIC_WRITE_LINE && count == 4) {
        const bcl_object *receiver = lookup(h, vm, (uint32_t)a[2].bits);
        size_t n;
        char *text;
        if (a[2].kind != XXEMUL_DOTNET_VALUE_OBJECT || !receiver || receiver->kind != BCL_TYPE || strcmp(receiver->name, "System.Console"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = stringify(h, vm, a[3], &text, &n);
        if (status != XXEMUL_STATUS_OK) return status;
        status = emit(h, 1, text, n);
        host_free(h, text, n + 1);
        return status == XXEMUL_STATUS_OK ? emit(h, 1, console_newline, sizeof(console_newline) - 1) : status;
    }
    if (binder->channel == DYNAMIC_CONVERT && count == 3 && delegate->argument_count == 3 &&
        dynamic_integer(vm, a[2], delegate->arguments[1].name, &left, &wide)) {
        if (wide && !(binder->codec & 16)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if ((binder->codec & 1) && (left < INT32_MIN || left > INT32_MAX))
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)left);
        return XXEMUL_STATUS_OK;
    }
    if (binder->channel == DYNAMIC_ADD && count == 4 && delegate->argument_count == 4) {
        uint32_t reference;
        xxemul_dotnet_value sum;
        int handled;
        /* A typed string parameter selects concatenation even when null.
         * The other operand may instead be a string known only at run time. */
        if (!strcmp(delegate->arguments[1].name, "System.String") || !strcmp(delegate->arguments[2].name, "System.String") ||
            get_string(vm, a[2], NULL) || get_string(vm, a[3], NULL))
            return string_dispatch(h, vm, METHOD_Concat, "(System.Object,System.Object)System.String", a + 2, 2, out, &handled);
        if (!dynamic_integer(vm, a[2], delegate->arguments[1].name, &left, &wide) ||
            !dynamic_integer(vm, a[3], delegate->arguments[2].name, &right, &wide)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (binder->codec & 1) {
            int64_t min = wide ? INT64_MIN : INT32_MIN, max = wide ? INT64_MAX : INT32_MAX;
            if ((right > 0 && left > max - right) || (right < 0 && left < min - right))
                return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        }
        sum = wide ? value(XXEMUL_DOTNET_VALUE_I8, (uint64_t)left + (uint64_t)right)
                   : value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)left + (uint32_t)right);
        status = xxemul_dotnet_vm_box(vm, wide ? "System.Int64" : "System.Int32", sum, &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
