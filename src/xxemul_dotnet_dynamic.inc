/* SPDX-License-Identifier: MIT */

/* Roslyn emits a static CallSite<T> per dynamic expression. The binder
 * describes the operation. The target delegate belongs to one site and
 * evaluates the operands anew on each call, including after a GC. */
enum { DYNAMIC_ARGUMENT, DYNAMIC_ADD, DYNAMIC_LEFT_SHIFT, DYNAMIC_RIGHT_SHIFT,
       DYNAMIC_SUBTRACT, DYNAMIC_MULTIPLY, DYNAMIC_DIVIDE, DYNAMIC_REMAINDER,
       DYNAMIC_AND, DYNAMIC_OR, DYNAMIC_XOR,
       DYNAMIC_EQUAL, DYNAMIC_NOT_EQUAL, DYNAMIC_LESS, DYNAMIC_GREATER, DYNAMIC_LESS_EQUAL, DYNAMIC_GREATER_EQUAL,
       DYNAMIC_PLUS, DYNAMIC_NEGATE, DYNAMIC_NOT, DYNAMIC_COMPLEMENT, DYNAMIC_INCREMENT, DYNAMIC_DECREMENT, DYNAMIC_FALSE, DYNAMIC_TRUE,
       DYNAMIC_WRITE, DYNAMIC_WRITE_LINE, DYNAMIC_FORMAT, DYNAMIC_CONVERT,
       DYNAMIC_INVOKE, DYNAMIC_GET, DYNAMIC_SET, DYNAMIC_EVENT, DYNAMIC_SITE, DYNAMIC_TARGET };
enum { DYNAMIC_TYPED = 1, DYNAMIC_CONSTANT = 2, DYNAMIC_STATIC = 32 };
enum { DYNAMIC_CHECKED = 1, DYNAMIC_LOGICAL = 8, DYNAMIC_EXPLICIT = 16,
       DYNAMIC_STANDARD = 1 << 16 }; /* Without conversion operators, not a flag of the binder. */

static int dynamic_arguments(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value array, size_t expected, int invoke,
                             unsigned *flags, char *codes)
{
    size_t i, n;
    if (array.kind != XXEMUL_DOTNET_VALUE_OBJECT ||
        xxemul_dotnet_vm_array_length(vm, (uint32_t)array.bits, &n) != XXEMUL_STATUS_OK || n != expected) return 0;
    for (i = 0; i < n; ++i) {
        xxemul_dotnet_value arg;
        bcl_object *info;
        if (xxemul_dotnet_vm_array_get(vm, (uint32_t)array.bits, i, &arg) != XXEMUL_STATUS_OK ||
            arg.kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
        info = lookup(h, vm, (uint32_t)arg.bits);
        if (!info || info->kind != BCL_DYNAMIC || info->channel != DYNAMIC_ARGUMENT) return 0;
        /* IsStaticType applies to the receiver only. */
        if ((info->codec & DYNAMIC_STATIC) && (!invoke || i)) return 0;
        if (codes) codes[i] = info->codec & DYNAMIC_STATIC ? 'S' : (char)('0' + info->codec);
        /* Retain static operand types for overload selection. */
        if (invoke) {
            if (i <= 3 && (info->codec & DYNAMIC_TYPED)) *flags |= 1u << i;
        } else if (flags) *flags |= info->codec << (8 * i);
    }
    return 1;
}

static xxemul_status dynamic_binder(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    unsigned operation, flags = 0;
    size_t arity = 0;
    bcl_object *record;
    xxemul_status status;
    const char *type = "System.Runtime.CompilerServices.CallSiteBinder", *name = NULL;
    char codes[1024];
    if (m->has_this || !count || a[0].kind != XXEMUL_DOTNET_VALUE_I4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "Microsoft.CSharp.RuntimeBinder.CSharpArgumentInfo")) {
        if (strcmp(m->name, "Create") || count != 2 || a[1].bits ||
            (a[0].bits > 3 && a[0].bits != 33)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type = m->type_name;
        operation = DYNAMIC_ARGUMENT;
    } else if (strcmp(m->type_name, "Microsoft.CSharp.RuntimeBinder.Binder")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else if (!strcmp(m->name, "BinaryOperation") && count == 4 &&
             (a[0].bits <= 1 || ((a[0].bits & ~UINT64_C(1)) == DYNAMIC_LOGICAL && (a[1].bits == 2 || a[1].bits == 36))) &&
             a[1].kind == XXEMUL_DOTNET_VALUE_I4 && dynamic_arguments(h, vm, a[3], 2, 0, &flags, NULL)) {
        switch (a[1].bits) { /* System.Linq.Expressions.ExpressionType */
            /* Compound sites compute the same promoted value. Roslyn emits
             * the destination conversion and store after invoking the site. */
            case 0: case 63: operation = DYNAMIC_ADD; break;
            case 42: case 73: operation = DYNAMIC_SUBTRACT; break;
            case 26: case 69: operation = DYNAMIC_MULTIPLY; break;
            case 12: case 65: operation = DYNAMIC_DIVIDE; break;
            case 25: case 68: operation = DYNAMIC_REMAINDER; break;
            case 13: operation = DYNAMIC_EQUAL; break;
            case 35: operation = DYNAMIC_NOT_EQUAL; break;
            case 15: operation = DYNAMIC_GREATER; break;
            case 16: operation = DYNAMIC_GREATER_EQUAL; break;
            case 20: operation = DYNAMIC_LESS; break;
            case 21: operation = DYNAMIC_LESS_EQUAL; break;
            case 2: case 64: operation = DYNAMIC_AND; break;
            case 14: case 66: operation = DYNAMIC_XOR; break;
            case 36: case 70: operation = DYNAMIC_OR; break;
            case 19: case 67: operation = DYNAMIC_LEFT_SHIFT; break;
            case 41: case 72: operation = DYNAMIC_RIGHT_SHIFT; break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    } else if (!strcmp(m->name, "UnaryOperation") && count == 4 && a[0].bits <= 1 &&
               a[1].kind == XXEMUL_DOTNET_VALUE_I4 && dynamic_arguments(h, vm, a[3], 1, 0, &flags, NULL)) {
        switch (a[1].bits) {
            case 28: operation = DYNAMIC_NEGATE; break;
            case 29: operation = DYNAMIC_PLUS; break;
            case 34: operation = DYNAMIC_NOT; break;
            case 49: operation = DYNAMIC_DECREMENT; break;
            case 54: operation = DYNAMIC_INCREMENT; break;
            case 82: operation = DYNAMIC_COMPLEMENT; break;
            case 83: operation = DYNAMIC_TRUE; break;
            case 84: operation = DYNAMIC_FALSE; break;
            default: return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    } else if (!strcmp(m->name, "InvokeMember") && count == 5 && !(a[0].bits & ~UINT64_C(262)) && !a[2].bits &&
               a[4].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
               xxemul_dotnet_vm_array_length(vm, (uint32_t)a[4].bits, &arity) == XXEMUL_STATUS_OK &&
               arity && arity < sizeof(codes) && dynamic_arguments(h, vm, a[4], arity, 1, &flags, codes)) {
        size_t n;
        name = get_string(vm, a[1], &n);
        operation = DYNAMIC_INVOKE;
        /* A site has a static receiver type. dynamic_invoke uses these
         * operations for Console and String only. */
        if (name && codes[0] == 'S' && arity >= 2) {
            if (!strcmp(name, "Format")) operation = DYNAMIC_FORMAT;
            else if (a[0].bits && !strcmp(name, "WriteLine")) operation = DYNAMIC_WRITE_LINE;
            else if (a[0].bits && !strcmp(name, "Write")) operation = DYNAMIC_WRITE;
        }
    } else if ((!strcmp(m->name, "GetMember") || !strcmp(m->name, "SetMember")) && count == 4 && !(a[0].bits & ~UINT64_C(193)) &&
               dynamic_arguments(h, vm, a[3], arity = m->name[0] == 'G' ? 1 : 2, 1, &flags, codes) && codes[0] != 'S') {
        name = get_string(vm, a[1], NULL);
        operation = arity == 1 ? DYNAMIC_GET : DYNAMIC_SET;
    } else if (!strcmp(m->name, "IsEvent") && count == 3 && !a[0].bits) {
        name = get_string(vm, a[1], NULL);
        operation = DYNAMIC_EVENT;
        codes[0] = '0';
        arity = 1;
    } else if (!strcmp(m->name, "Convert") && count == 3 && !(a[0].bits & ~UINT64_C(17))) {
        record = lookup(h, vm, (uint32_t)a[1].bits);
        if (!record || record->kind != BCL_TYPE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        operation = DYNAMIC_CONVERT;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = new_host_object(h, vm, type, BCL_DYNAMIC, &record);
    if (status != XXEMUL_STATUS_OK) return status;
    record->channel = operation;
    record->codec = (unsigned)a[0].bits;
    /* One byte of CSharpArgumentInfoFlags per binary operand. */
    record->decoded = flags;
    if (name) {
        size_t length = strlen(name), context = operation == DYNAMIC_EVENT || operation == DYNAMIC_GET || operation == DYNAMIC_SET ? 2 : 3;
        char *full = host_alloc(h, arity + length + 2);
        if (!full) return XXEMUL_STATUS_LIMIT_REACHED;
        memcpy(full, codes, arity);
        full[arity] = ':';
        memcpy(full + arity + 1, name, length + 1);
        record->name = full;
        record->index = arity;
        record->source = (uint32_t)a[context].bits;
    }
    if (operation == DYNAMIC_CONVERT) record->source = (uint32_t)a[1].bits;
    *out = object_value(record->reference);
    return XXEMUL_STATUS_OK;
}

/* The definition of a class, structure or interface of the program, NULL for another type. */
static const xxemul_dotnet_class *dynamic_class(xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, name);
    size_t i;
    if (closed && closed->argument_count && (closed->element_type == 17 || closed->element_type == 18)) {
        i = (closed->token & 0xffffff) - 1;
        return (closed->token >> 24) == 2 && i < program->type_def_count ? program->types + i : NULL;
    }
    for (i = 0; i < program->type_def_count; ++i)
        if (!strcmp(program->types[i].name, name)) return program->types + i;
    return NULL;
}

static const xxemul_dotnet_class *dynamic_base(xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const char *name = type->extends_token ? xxemul_dotnet_type_name(program, type->extends_token) : NULL;
    size_t length = name ? strcspn(name, "<") : 0, i;
    if (!name) return NULL;
    if (!name[length]) return dynamic_class(vm, name);
    /* The arguments of a generic base class do not matter here. */
    for (i = 0; i < program->type_def_count; ++i)
        if (!strncmp(program->types[i].name, name, length) && !program->types[i].name[length]) return program->types + i;
    return NULL;
}

/* The parameters and the result of the delegate of a call site. A compiler
 * can declare its own delegate type, for example beyond Func`17. */
typedef struct dynamic_signature {
    const xxemul_dotnet_type *parameters, *result; /* NULL without a result. */
    size_t count;
} dynamic_signature;

static int dynamic_shape(xxemul_dotnet_vm *vm, const char *name, dynamic_signature *shape)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_class *type = dynamic_class(vm, name);
    const xxemul_dotnet_type *closed = xxemul_dotnet_vm_closed_type(vm, name);
    size_t i;
    memset(shape, 0, sizeof(*shape));
    if (type) {
        if (xxemul_dotnet_vm_type_is(vm, name, "System.MulticastDelegate") != 1) return 0;
        for (i = 0; i < program->method_def_count; ++i) {
            const xxemul_dotnet_method *method = program->methods + i;
            if (method->owner_token != type->token || strcmp(method->info.name, "Invoke")) continue;
            if (xxemul_dotnet_vm_member_method(vm, name, i, &method) != XXEMUL_STATUS_OK || !method->signature.supported) return 0;
            shape->parameters = method->signature.parameters;
            shape->count = method->signature.parameter_count;
            if (strcmp(method->signature.return_type.name, "System.Void")) shape->result = &method->signature.return_type;
            break;
        }
    } else if (closed && closed->argument_count) {
        int returns = !strncmp(closed->name, "System.Func`", sizeof("System.Func`") - 1);
        if (!returns && strncmp(closed->name, "System.Action`", sizeof("System.Action`") - 1)) return 0;
        shape->parameters = closed->arguments;
        shape->count = closed->argument_count - (size_t)returns;
        if (returns) shape->result = closed->arguments + shape->count;
    }
    if (!shape->count || strcmp(shape->parameters->name, "System.Runtime.CompilerServices.CallSite")) return 0;
    for (i = 0; i < shape->count; ++i)
        if (shape->parameters[i].element_type == 16) return 0;
    return 1;
}

static xxemul_status dynamic_site(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                  const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    const xxemul_dotnet_type *delegate;
    dynamic_signature shape;
    bcl_object *site, *target, *binder;
    xxemul_dotnet_root root;
    xxemul_status status;
    if (!type || type->argument_count != 1 || m->has_this || strcmp(m->name, "Create") ||
        count != 1 || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    binder = lookup(h, vm, (uint32_t)a[0].bits);
    if (!binder || binder->kind != BCL_DYNAMIC) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    delegate = type->arguments;
    if (!dynamic_shape(vm, delegate->name, &shape)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (binder->channel >= DYNAMIC_ADD && binder->channel <= DYNAMIC_GREATER_EQUAL) {
        if (shape.count != 3 || !shape.result || strcmp(shape.result->name, "System.Object")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel >= DYNAMIC_PLUS && binder->channel <= DYNAMIC_TRUE) {
        if (shape.count != 2 || !shape.result ||
            strcmp(shape.result->name, binder->channel >= DYNAMIC_FALSE ? "System.Boolean" : "System.Object"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel == DYNAMIC_CONVERT) {
        const bcl_object *destination = lookup(h, vm, binder->source);
        if (shape.count != 2 || !shape.result || strcmp(shape.parameters[1].name, "System.Object") || !destination ||
            destination->kind != BCL_TYPE || strcmp(shape.result->name, destination->name)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->name && binder->index) {
        if (shape.count != binder->index + 1 || (binder->name[0] == 'S' && strcmp(shape.parameters[1].name, "System.Type")) ||
            (shape.result && strcmp(shape.result->name, binder->channel == DYNAMIC_EVENT ? "System.Boolean" : "System.Object")))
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

/* Use ECMA-335 element types throughout. An enum retains its name for
 * boxing but uses the underlying integral kind for the operation. */
typedef struct dynamic_operand {
    const char *name;
    xxemul_dotnet_value item;
    uint8_t kind;
    int enumeration, constant, nullable, empty;
} dynamic_operand;

static xxemul_status dynamic_operand_read(xxemul_dotnet_vm *vm, xxemul_dotnet_value item, const xxemul_dotnet_type *type,
                                           unsigned flags, dynamic_operand *operand)
{
    const char *name = type->name;
    int nullable = collection_nullable(type), present = 1;
    uint8_t kind;
    if (nullable) {
        xxemul_status status = collection_nullable_read(vm, type, item, &item, &present);
        if (status != XXEMUL_STATUS_OK) return status;
        name = type->arguments->name;
    } else if (!(flags & DYNAMIC_TYPED) && item.kind == XXEMUL_DOTNET_VALUE_OBJECT)
        name = item.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits) : NULL;
    *operand = (dynamic_operand){.name = name, .item = item, .constant = (flags & DYNAMIC_CONSTANT) != 0,
                                .nullable = nullable, .empty = !present};
    if (!name) return item.bits ? XXEMUL_STATUS_DECODE_ERROR : XXEMUL_STATUS_OK;
    kind = xxemul_dotnet_primitive_type(name);
    if (!kind) {
        kind = xxemul_dotnet_vm_enum_kind(vm, name);
        operand->enumeration = kind != 0;
        if (!strcmp(name, decimal_type.name)) kind = 17;
    }
    if ((kind >= 3 && kind <= 13) || kind == 17) {
        operand->kind = kind;
        if (item.kind == XXEMUL_DOTNET_VALUE_OBJECT)
            return xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, &operand->item);
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status dynamic_error(xxemul_dotnet_vm *vm)
{
    return xxemul_dotnet_vm_raise_type(vm, "Microsoft.CSharp.RuntimeBinder.RuntimeBinderException");
}

static int dynamic_implicit(const dynamic_operand *source, uint8_t to)
{
    uint8_t from = source->kind;
    int64_t number;
    if (source->enumeration || !from) return 0;
    if (from == to || (to != 3 && everyday_can_widen(from, to))) return 1;
    if (to == 17) return from <= 11;
    /* C# also converts in-range constant Int32 expressions and
     * nonnegative constant Int64 expressions (the latter to UInt64). */
    if (!source->constant || !integer(source->item, &number)) return 0;
    if (from == 10 && to == 11) return number >= 0;
    if (from != 8) return 0;
    switch (to) {
        case 4: return number >= INT8_MIN && number <= INT8_MAX;
        case 5: return number >= 0 && number <= UINT8_MAX;
        case 6: return number >= INT16_MIN && number <= INT16_MAX;
        case 7: return number >= 0 && number <= UINT16_MAX;
        case 9: case 11: return number >= 0;
        default: return 0;
    }
}

static xxemul_status dynamic_decimal(xxemul_dotnet_vm *vm, const dynamic_operand *operand, decimal_number *number)
{
    xxemul_dotnet_type type = {.element_type = operand->kind};
    if (operand->kind == 17) return decimal_load(vm, operand->item, number);
    return decimal_from_numeric(vm, &type, operand->item, number);
}

static int dynamic_enum_zero(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const char *type);

static xxemul_status dynamic_convert(xxemul_dotnet_vm *vm, const dynamic_operand *source, const char *name,
                                     unsigned flags, xxemul_dotnet_value *out)
{
    uint8_t to = everyday_number_kind(vm, name);
    if (!strcmp(name, decimal_type.name)) to = 17;
    if (!strcmp(name, "System.String") && (!source->name || !strcmp(source->name, name))) {
        *out = source->item;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "System.Boolean") && source->name && !strcmp(source->name, name) && !source->nullable) {
        if (source->item.kind == XXEMUL_DOTNET_VALUE_OBJECT)
            return xxemul_dotnet_vm_unbox(vm, (uint32_t)source->item.bits, out);
        *out = source->item;
        return XXEMUL_STATUS_OK;
    }
    if (!source->kind || to < 3 || (to > 13 && to != 17)) return dynamic_error(vm);
    if (!strcmp(name, source->name)) {
        *out = source->item;
        return XXEMUL_STATUS_OK;
    }
    if (!(flags & DYNAMIC_EXPLICIT) && !dynamic_enum_zero(vm, source, name) &&
        (xxemul_dotnet_vm_enum_kind(vm, name) || !dynamic_implicit(source, to)))
        return dynamic_error(vm);
    if (source->kind == 17 || to == 17) {
        decimal_number number;
        xxemul_status status = dynamic_decimal(vm, source, &number);
        if (status != XXEMUL_STATUS_OK) return status;
        if (to == 17) return decimal_result(vm, &number, out);
        if (to <= 11) {
            xxemul_dotnet_type type = {.element_type = to};
            return decimal_to_integer(vm, number, &type, out);
        }
        {
            uint64_t low = number.coefficient.limb[0] | ((uint64_t)number.coefficient.limb[1] << 32);
            double result = ((double)low + 0x1p64 * number.coefficient.limb[2]) / pow(10.0, number.scale);
            if (number.negative) result = -result;
            *out = everyday_float(to == 12 ? (double)(float)result : result);
        }
    } else if (to <= 11) {
        return xxemul_dotnet_vm_convert_integer(vm, source->item, to,
            source->kind <= 11 && !primitive_integer_signed(source->kind), flags & DYNAMIC_CHECKED, out);
    } else if (source->kind == 13 && to == 12) *out = everyday_float((float)everyday_number(source->item));
    else *out = everyday_widen(vm, source->kind, to, source->item);
    return XXEMUL_STATUS_OK;
}

/* Among integral binary operators, prefer Int32, UInt32, Int64, UInt64 in
 * that order. In particular uint + 1 and uint + an int variable bind to
 * different operators. No real operator is a fallback for long + ulong. */
static uint8_t dynamic_numeric_kind(const dynamic_operand *a, const dynamic_operand *b)
{
    uint8_t kind;
    if (!a->kind || !b->kind) return 0;
    if (a->enumeration) return dynamic_implicit(b, a->kind) ? a->kind : 0;
    if (b->enumeration) return dynamic_implicit(a, b->kind) ? b->kind : 0;
    if (a->kind >= 12 || b->kind >= 12) {
        kind = a->kind > b->kind ? a->kind : b->kind;
        return dynamic_implicit(a, kind) && dynamic_implicit(b, kind) ? kind : 0;
    }
    for (kind = 8; kind <= 11; ++kind)
        if (dynamic_implicit(a, kind) && dynamic_implicit(b, kind)) return kind;
    return 0;
}

static xxemul_status dynamic_numbers(xxemul_dotnet_vm *vm, const dynamic_operand *a, const dynamic_operand *b,
                                         unsigned op, int checked, xxemul_dotnet_value *out)
{
    static const char *const names[] = {"System.Int32", "System.UInt32", "System.Int64", "System.UInt64",
                                        "System.Single", "System.Double"};
    uint8_t kind = dynamic_numeric_kind(a, b);
    const char *name;
    xxemul_dotnet_value sum;
    uint32_t reference;
    xxemul_status status;
    xxemul_dotnet_root root;
    if (!kind || (op >= DYNAMIC_AND && kind > 11) || (op != DYNAMIC_ADD && (a->enumeration || b->enumeration))) return dynamic_error(vm);
    /* Only enum addition can produce an 8-bit result. The .NET Framework
     * binder rejects the lifted form even when HasValue is true. */
    if ((kind == 4 || kind == 5) && (a->nullable || b->nullable))
        return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    if (a->empty || b->empty) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    if (kind == 17) {
        decimal_number x, y;
        name = decimal_type.name;
        status = dynamic_decimal(vm, a, &x);
        if (status == XXEMUL_STATUS_OK) status = dynamic_decimal(vm, b, &y);
        if (status != XXEMUL_STATUS_OK) return status;
        switch (op) {
            case DYNAMIC_MULTIPLY: status = decimal_multiply(vm, &x, &y, &sum); break;
            case DYNAMIC_DIVIDE: status = decimal_divide(vm, &x, &y, &sum); break;
            case DYNAMIC_REMAINDER: status = decimal_remainder(vm, x, y, &sum); break;
            default: status = decimal_add(vm, x, y, op == DYNAMIC_SUBTRACT, &sum); break;
        }
        if (status != XXEMUL_STATUS_OK) return status;
    } else {
        xxemul_dotnet_value x = a->kind == kind ? a->item : everyday_widen(vm, a->kind, kind, a->item);
        xxemul_dotnet_value y = b->kind == kind ? b->item : everyday_widen(vm, b->kind, kind, b->item);
        name = a->enumeration ? a->name : b->enumeration ? b->name : names[kind - 8];
        if (op >= DYNAMIC_SUBTRACT && op <= DYNAMIC_REMAINDER) {
            /* Use the same overflow and division exceptions as CIL. Only
             * integer subtraction and multiplication have checked forms. */
            unsigned unsign = kind == 9 || kind == 11;
            uint32_t opcode;
            if (op == DYNAMIC_DIVIDE) opcode = 0x5b + unsign;
            else if (op == DYNAMIC_REMAINDER) opcode = 0x5d + unsign;
            else if (op == DYNAMIC_SUBTRACT) opcode = checked && kind < 12 ? 0xda + unsign : 0x59;
            else opcode = checked && kind < 12 ? 0xd8 + unsign : 0x5a;
            status = xxemul_dotnet_vm_binary(vm, opcode, x, y, &sum);
            if (status != XXEMUL_STATUS_OK) return status;
            if (kind == 12) sum = everyday_float((float)everyday_number(sum));
        } else if (kind >= 12) {
            double result = everyday_number(x) + everyday_number(y);
            sum = everyday_float(kind == 12 ? (double)(float)result : result);
        } else {
            unsigned width = primitive_integer_width(kind, vm);
            uint64_t sign = UINT64_C(1) << (width - 1), mask = sign | (sign - 1);
            uint64_t bits;
            if (op == DYNAMIC_AND) bits = x.bits & y.bits;
            else if (op == DYNAMIC_OR) bits = x.bits | y.bits;
            else if (op == DYNAMIC_XOR) bits = x.bits ^ y.bits;
            else bits = (x.bits + y.bits) & mask;
            /* Check in the result width, including narrow enum types.
             * Unsigned arithmetic keeps wrapping defined even for Int64. */
            if (op == DYNAMIC_ADD && checked && (primitive_integer_signed(kind)
                    ? ((x.bits ^ bits) & (y.bits ^ bits) & sign) != 0 : bits < (x.bits & mask)))
                return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            sum = everyday_integer(kind, bits);
        }
    }
    xxemul_dotnet_vm_push_root(vm, &root, sum);
    status = xxemul_dotnet_vm_box(vm, name, sum, &reference);
    xxemul_dotnet_vm_pop_root(vm, &root);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

static xxemul_status dynamic_shift(xxemul_dotnet_vm *vm, const dynamic_operand *left, const dynamic_operand *right,
                                   int shift_left, xxemul_dotnet_value *out)
{
    static const char *const names[] = {"System.Int32", "System.UInt32", "System.Int64", "System.UInt64"};
    uint32_t reference, count;
    uint64_t bits, mask;
    unsigned width, shift;
    uint8_t kind;
    xxemul_status status;
    /* Only the left operand is promoted. The count must convert to int. */
    if ((left->name && (left->kind < 3 || left->kind > 11 || left->enumeration)) ||
        (right->name && !dynamic_implicit(right, 8))) return dynamic_error(vm);
    if (!left->name || !right->name || left->empty || right->empty) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    kind = left->kind < 8 ? 8 : left->kind;
    width = primitive_integer_width(kind, vm);
    mask = width == 64 ? UINT64_MAX : UINT32_MAX;
    bits = (left->kind == kind ? left->item : everyday_widen(vm, left->kind, kind, left->item)).bits & mask;
    count = (uint32_t)right->item.bits;
    shift = count & (width - 1);
    /* Framework x86 uses two 32-bit halves for long shifts. Out-of-range
     * literal counts shift out both halves. Runtime counts select the high
     * half for every unsigned count >= 32 and use its low five bits. */
    if (width == 64 && count >= 64 && xxemul_dotnet_pointer_size(xxemul_dotnet_vm_get_program(vm)) == 4) {
        if (right->constant) {
            bits = !shift_left && kind == 10 && bits >> 63 ? UINT64_MAX : 0;
            shift = 0;
        } else shift = 32 + (count & 31);
    }
    if (shift_left) bits <<= shift;
    else {
        if (primitive_integer_signed(kind) && (bits >> (width - 1)))
            bits = mask ^ ((mask ^ bits) >> shift);
        else bits >>= shift;
    }
    status = xxemul_dotnet_vm_box(vm, names[kind - 8], everyday_integer(kind, bits), &reference);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

static xxemul_status dynamic_compare(xxemul_dotnet_vm *vm, const dynamic_operand *a, const dynamic_operand *b,
                                      unsigned op, xxemul_dotnet_value *out)
{
    uint8_t kind = dynamic_numeric_kind(a, b);
    int order = 0, unordered = 0, result;
    uint32_t reference;
    xxemul_status status;
    if (a->enumeration || b->enumeration || (a->name && b->name && !kind)) return dynamic_error(vm);
    /* Only a number has a lifted comparison with null. */
    if (op >= DYNAMIC_LESS && ((a->name && !a->kind) || (b->name && !b->kind))) return dynamic_error(vm);
    if (!a->name || !b->name || a->empty || b->empty) {
        int both = (!a->name || a->empty) && (!b->name || b->empty);
        result = op == DYNAMIC_EQUAL ? both : op == DYNAMIC_NOT_EQUAL && !both;
    } else {
        if (kind == 17) {
            decimal_number x, y;
            status = dynamic_decimal(vm, a, &x);
            if (status == XXEMUL_STATUS_OK) status = dynamic_decimal(vm, b, &y);
            if (status != XXEMUL_STATUS_OK) return status;
            order = decimal_compare(x, y);
        } else {
            xxemul_dotnet_value x = a->kind == kind ? a->item : everyday_widen(vm, a->kind, kind, a->item);
            xxemul_dotnet_value y = b->kind == kind ? b->item : everyday_widen(vm, b->kind, kind, b->item);
            if (kind >= 12) {
                double l = everyday_number(x), r = everyday_number(y);
                unordered = isnan(l) || isnan(r);
                order = (l > r) - (l < r);
            } else {
                /* Flip the sign bit to order signed integers as unsigned
                 * values without losing precision near the UInt64 limit. */
                unsigned width = primitive_integer_width(kind, vm);
                uint64_t sign = primitive_integer_signed(kind) ? UINT64_C(1) << (width - 1) : 0;
                uint64_t mask = width == 64 ? UINT64_MAX : UINT32_MAX;
                uint64_t l = (x.bits & mask) ^ sign, r = (y.bits & mask) ^ sign;
                order = (l > r) - (l < r);
            }
        }
        if (unordered) result = op == DYNAMIC_NOT_EQUAL;
        else switch (op) {
            case DYNAMIC_EQUAL: result = order == 0; break;
            case DYNAMIC_NOT_EQUAL: result = order != 0; break;
            case DYNAMIC_LESS: result = order < 0; break;
            case DYNAMIC_GREATER: result = order > 0; break;
            case DYNAMIC_LESS_EQUAL: result = order <= 0; break;
            default: result = order >= 0; break;
        }
    }
    status = xxemul_dotnet_vm_box(vm, "System.Boolean", value(XXEMUL_DOTNET_VALUE_I4, result), &reference);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

static xxemul_status dynamic_enum_binary(xxemul_dotnet_vm *vm, dynamic_operand left, dynamic_operand right,
                                         unsigned op, int checked, xxemul_dotnet_value *out)
{
    static const char *const integral[] = {"System.SByte", "System.Byte", "System.Int16", "System.UInt16",
                                          "System.Int32", "System.UInt32", "System.Int64", "System.UInt64"};
    dynamic_operand *enumeration = left.enumeration ? &left : &right;
    dynamic_operand *other = left.enumeration ? &right : &left;
    uint8_t kind = enumeration->kind;
    const char *name = enumeration->name;
    int pair = other->enumeration;
    uint64_t bits, x, y, mask, sign;
    uint32_t reference;
    xxemul_status status;
    if (kind < 4 || kind > 11 || (pair && strcmp(name, other->name))) return dynamic_error(vm);
    if (!other->name) other->nullable = other->empty = 1;
    else if (!pair) {
        /* Constant zero converts implicitly to an enum. For E - U an
         * exact match on the underlying type wins over that conversion. */
        int zero = 0;
        if (other->constant) {
            if (other->kind == 17) {
                decimal_number number;
                status = decimal_load(vm, other->item, &number);
                if (status != XXEMUL_STATUS_OK) return status;
                zero = decimal_words_zero(&number.coefficient);
            } else if (other->kind == 12 || other->kind == 13) zero = everyday_number(other->item) == 0;
            else zero = other->kind >= 4 && other->kind <= 11 && !other->item.bits;
        }
        if (zero && !(op == DYNAMIC_SUBTRACT && left.enumeration && other->kind == kind)) {
            pair = 1;
            other->kind = kind;
            other->item = everyday_integer(kind, 0);
        } else if (op != DYNAMIC_SUBTRACT || !dynamic_implicit(other, kind)) return dynamic_error(vm);
    }
    if (op >= DYNAMIC_EQUAL) {
        left.enumeration = right.enumeration = 0;
        return dynamic_compare(vm, &left, &right, op, out);
    }
    if (op == DYNAMIC_SUBTRACT && kind <= 5 && (left.nullable || right.nullable))
        return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    if (left.empty || right.empty) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    sign = UINT64_C(1) << (primitive_integer_width(kind, vm) - 1);
    mask = sign | (sign - 1);
    x = (left.kind == kind ? left.item : everyday_widen(vm, left.kind, kind, left.item)).bits & mask;
    y = (right.kind == kind ? right.item : everyday_widen(vm, right.kind, kind, right.item)).bits & mask;
    if (op == DYNAMIC_AND) bits = x & y;
    else if (op == DYNAMIC_OR) bits = x | y;
    else if (op == DYNAMIC_XOR) bits = x ^ y;
    else {
        bits = (x - y) & mask;
        if (checked && (primitive_integer_signed(kind) ? ((x ^ y) & (x ^ bits) & sign) != 0 : x < y))
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        if (pair) name = integral[kind - 4];
    }
    status = xxemul_dotnet_vm_box(vm, name, everyday_integer(kind, bits), &reference);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

static xxemul_status dynamic_boolean(xxemul_dotnet_vm *vm, const dynamic_operand *a,
                                     const dynamic_operand *b, unsigned op, xxemul_dotnet_value *out)
{
    const dynamic_operand *operands[] = {a, b};
    int truth[2] = {-1, -1}, result;
    uint32_t reference;
    xxemul_status status;
    size_t i;
    for (i = 0; i < 2; ++i) {
        xxemul_dotnet_value item = operands[i]->item;
        if (!operands[i]->name) continue;
        if (strcmp(operands[i]->name, "System.Boolean")) return dynamic_error(vm);
        if (operands[i]->empty) continue;
        if (item.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
            status = xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, &item);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        truth[i] = item.bits != 0;
    }
    /* A missing bool? is unknown. A false operand determines AND and a
     * true operand determines OR even when the other operand is missing. */
    if (op == DYNAMIC_EQUAL) result = truth[0] == truth[1];
    else if (op == DYNAMIC_NOT_EQUAL) result = truth[0] != truth[1];
    else if (op == DYNAMIC_AND && (!truth[0] || !truth[1])) result = 0;
    else if (op == DYNAMIC_OR && (truth[0] == 1 || truth[1] == 1)) result = 1;
    else if (truth[0] < 0 || truth[1] < 0) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    } else if (op == DYNAMIC_AND) result = truth[0] & truth[1];
    else if (op == DYNAMIC_OR) result = truth[0] | truth[1];
    else result = truth[0] ^ truth[1];
    status = xxemul_dotnet_vm_box(vm, "System.Boolean", value(XXEMUL_DOTNET_VALUE_I4, result), &reference);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

static int dynamic_is(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const char *type)
{
    return operand->name && xxemul_dotnet_vm_type_is(vm, operand->name, type) == 1;
}

static int dynamic_is_string(const dynamic_operand *operand)
{
    return operand->name && !strcmp(operand->name, "System.String");
}

static int dynamic_is_interface(xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_class *type = dynamic_class(vm, name);
    const library_type *library = library_find(name);
    const xxemul_dotnet_library_generic *generic = xxemul_dotnet_library_find_generic(name);
    if (type) return (type->flags & 0x20) != 0;
    if (library) return (library->flags & LIBRARY_INTERFACE) != 0;
    return generic && (generic->flags & LIBRARY_INTERFACE);
}

static int dynamic_is_sealed(xxemul_dotnet_vm *vm, const char *name)
{
    const xxemul_dotnet_class *type = dynamic_class(vm, name);
    const library_type *library = library_find(name);
    size_t length = strlen(name);
    if (type) return (type->flags & 0x100) != 0;
    if (library) return (library->flags & LIBRARY_SEALED) != 0;
    if (length && name[length - 1] == ']') return 1;
    return xxemul_dotnet_vm_type_is(vm, name, "System.MulticastDelegate") == 1;
}

/* A reference conversion between two classes: 1 yes, 0 no, -1 unknown. */
static int dynamic_converts(xxemul_dotnet_vm *vm, const char *source, const char *destination)
{
    int answer = xxemul_dotnet_vm_type_is(vm, source, destination);
    if (answer >= 0 || dynamic_is_interface(vm, destination)) return answer;
    /* The bases of a library class are neither sealed nor types of the program. */
    if (dynamic_class(vm, destination) || dynamic_is_sealed(vm, destination)) return 0;
    /* Unlike the type of an object, the static type here is exact. */
    return xxemul_dotnet_library_is(source, destination, 1);
}

/* Two delegate types that have a common operator. */
static int dynamic_delegates(xxemul_dotnet_vm *vm, const dynamic_operand *a, const dynamic_operand *b, const char *base)
{
    return dynamic_is(vm, a, base) && dynamic_is(vm, b, base) &&
           (xxemul_dotnet_vm_type_is(vm, a->name, b->name) || xxemul_dotnet_vm_type_is(vm, b->name, a->name));
}

static xxemul_status dynamic_box_boolean(xxemul_dotnet_vm *vm, int result, xxemul_dotnet_value *out)
{
    uint32_t reference;
    xxemul_status status = xxemul_dotnet_vm_box(vm, "System.Boolean", value(XXEMUL_DOTNET_VALUE_I4, result != 0), &reference);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

/* Equality of operands that are neither numbers nor Booleans. The static
 * type counts: a string passed as object compares references. */
static xxemul_status dynamic_equality(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const dynamic_operand *left,
                                      const dynamic_operand *right, const xxemul_dotnet_value *items, int unequal,
                                      xxemul_dotnet_value *out)
{
    const dynamic_operand *operands[] = {left, right};
    int equal, forward, backward;
    size_t i;
    for (i = 0; i < 2; ++i) {
        if (!dynamic_is(vm, operands[i], "System.ValueType")) continue;
        /* A structure without operators has only the comparison of S? with null. */
        if (!operands[i]->nullable || operands[1 - i]->name) return dynamic_error(vm);
        return dynamic_box_boolean(vm, operands[i]->empty != unequal, out);
    }
    if (items[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || items[1].kind != XXEMUL_DOTNET_VALUE_OBJECT)
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    equal = items[0].bits == items[1].bits;
    if (left->name && right->name) {
        if (dynamic_is_string(left) && dynamic_is_string(right)) {
            int handled;
            xxemul_dotnet_value result;
            xxemul_status status = string_dispatch(h, vm, METHOD_op_Equality, "(System.String,System.String)System.Boolean",
                                                   items, 2, &result, &handled);
            if (status != XXEMUL_STATUS_OK) return status;
            equal = result.bits != 0;
        } else if (dynamic_delegates(vm, left, right, "System.Delegate"))
            equal = xxemul_dotnet_vm_delegates_equal(vm, (uint32_t)items[0].bits, (uint32_t)items[1].bits);
        else if ((forward = dynamic_converts(vm, left->name, right->name)) != 1 &&
                 (backward = dynamic_converts(vm, right->name, left->name)) != 1) {
            /* A class that is not sealed can have a subclass with the interface. */
            int left_interface = dynamic_is_interface(vm, left->name), right_interface = dynamic_is_interface(vm, right->name);
            if (!(left_interface && (right_interface || !dynamic_is_sealed(vm, right->name))) &&
                !(right_interface && !dynamic_is_sealed(vm, left->name)))
                return forward < 0 || backward < 0 ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : dynamic_error(vm);
        }
    }
    return dynamic_box_boolean(vm, equal != unequal, out);
}

typedef struct dynamic_operator {
    const xxemul_dotnet_type *types, *result;
    const char *owner, *signature; /* A library operator. */
    size_t method;
    int lifted;
} dynamic_operator;

static int dynamic_value_type(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type)
{
    /* These two are classes. */
    if (!strcmp(type->name, "System.ValueType") || !strcmp(type->name, "System.Enum")) return 0;
    return (type->element_type >= 2 && type->element_type <= 13) || type->element_type == 17 ||
           xxemul_dotnet_vm_type_is(vm, type->name, "System.ValueType") == 1;
}

static uint8_t dynamic_type_kind(const xxemul_dotnet_type *type)
{
    uint8_t kind = xxemul_dotnet_primitive_type(type->name);
    if (!strcmp(type->name, decimal_type.name)) return 17;
    return kind >= 3 && kind <= 13 ? kind : 0;
}

/* C# converts a literal zero to every enumeration. */
static int dynamic_enum_zero(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const char *type)
{
    return operand->constant && operand->kind >= 4 && operand->kind <= 11 && !operand->enumeration && !operand->nullable &&
           !operand->item.bits && xxemul_dotnet_vm_enum_kind(vm, type);
}

static int dynamic_accepts_builtin(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const xxemul_dotnet_type *type, int lifted)
{
    int by_value = dynamic_value_type(vm, type);
    if (!operand->name) return by_value ? lifted : 1;
    if (operand->nullable && (!by_value || !lifted)) return 0;
    if (!strcmp(operand->name, type->name)) return 1;
    if (dynamic_type_kind(type)) return dynamic_implicit(operand, dynamic_type_kind(type));
    if (dynamic_enum_zero(vm, operand, type->name)) return 1;
    return !by_value && xxemul_dotnet_vm_type_is(vm, operand->name, type->name) == 1;
}

/* The operators of dynamic have an object result. */
static xxemul_status dynamic_box_result(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value *result)
{
    xxemul_dotnet_root root;
    xxemul_status status;
    if (collection_nullable(type)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_dotnet_vm_push_root(vm, &root, *result);
    status = collection_box(vm, type, result);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

/* A conversion operator of the program. */
typedef struct dynamic_conversion {
    const char *owner;
    size_t index;
    const xxemul_dotnet_type *from, *to;
} dynamic_conversion;

static int dynamic_standard(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *from, const xxemul_dotnet_type *to, int either)
{
    dynamic_operand a = {.name = from->name, .kind = dynamic_type_kind(from)}, b = {.name = to->name, .kind = dynamic_type_kind(to)};
    if (dynamic_accepts_builtin(vm, &a, to, 0)) return 1;
    return either && dynamic_accepts_builtin(vm, &b, from, 0);
}

/* The type that converts to all others (or that all others convert to). */
static const xxemul_dotnet_type *dynamic_extreme(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *const *types, size_t count, int widest)
{
    size_t i, j;
    for (i = 0; i < count; ++i) {
        for (j = 0; j < count; ++j)
            if (!dynamic_standard(vm, types[widest ? j : i], types[widest ? i : j], 0)) break;
        if (j == count) return types[i];
    }
    return NULL;
}

static const xxemul_dotnet_type *dynamic_nearest(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *const *types, size_t count,
                                                 const xxemul_dotnet_type *other, int is_source)
{
    const xxemul_dotnet_type *implicit[16];
    size_t i, found = 0;
    for (i = 0; i < count; ++i)
        if (dynamic_standard(vm, is_source ? other : types[i], is_source ? types[i] : other, 0)) implicit[found++] = types[i];
    return found ? dynamic_extreme(vm, implicit, found, !is_source) : dynamic_extreme(vm, types, count, is_source);
}

/* User-defined conversion from an operand to a type: 1 found, 0 none, -1 ambiguous, -2 unknown.
 * A NULL type collects the implicit conversions to predefined types. */
static int dynamic_find_conversion(xxemul_dotnet_vm *vm, const dynamic_operand *source, const xxemul_dotnet_type *target,
                                   int is_explicit, dynamic_conversion *best)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_type exact = {.name = (char *)source->name}, *from = NULL, *to = NULL, *sources[16], *results[16];
    const char *owners[2] = {source->name, target ? target->name : NULL};
    dynamic_conversion found[16];
    size_t count = 0, matches = 0, i, j, side;
    if (!source->name) return 0;
    if (target && (!strcmp(target->name, "System.Object") || dynamic_is_interface(vm, target->name) || dynamic_is_interface(vm, source->name))) return 0;
    for (side = 0; side < 2; ++side) {
        const char *owner = owners[side];
        if (side && owner && !strcmp(owner, source->name)) break;
        while (owner) {
            const xxemul_dotnet_class *type = dynamic_class(vm, owner);
            if (!type) break;
            for (i = 0; i < program->method_def_count; ++i) {
                const xxemul_dotnet_method *method = program->methods + i;
                const xxemul_dotnet_type *parameter, *result;
                if (method->owner_token != type->token || method->signature.has_this || method->signature.parameter_count != 1 ||
                    (strcmp(method->info.name, "op_Implicit") && (!is_explicit || strcmp(method->info.name, "op_Explicit")))) continue;
                if (xxemul_dotnet_vm_member_method(vm, owner, i, &method) != XXEMUL_STATUS_OK) return -2;
                parameter = method->signature.parameters;
                result = &method->signature.return_type;
                if (collection_nullable(parameter) || collection_nullable(result)) return -2;
                if (is_explicit ? !dynamic_standard(vm, &exact, parameter, 1) : !dynamic_accepts_builtin(vm, source, parameter, 0)) continue;
                if (target ? !dynamic_standard(vm, result, target, is_explicit) :
                    !(dynamic_type_kind(result) || !strcmp(result->name, "System.Boolean") || !strcmp(result->name, "System.String") ||
                      xxemul_dotnet_vm_enum_kind(vm, result->name))) continue;
                for (j = 0; j < count; ++j) if (found[j].index == i) break;
                if (j < count) continue;
                if (count == sizeof(found) / sizeof(*found)) return -2;
                sources[count] = parameter;
                results[count] = result;
                found[count++] = (dynamic_conversion){owner, i, parameter, result};
            }
            if (xxemul_dotnet_vm_base_type(vm, owner, &owner) != XXEMUL_STATUS_OK) return -2;
        }
    }
    if (!count) return 0;
    if (!target) {
        *best = found[0];
        return count == 1 ? 1 : -1;
    }
    for (i = 0; i < count; ++i) {
        if (!strcmp(sources[i]->name, source->name)) from = sources[i];
        if (!strcmp(results[i]->name, target->name)) to = results[i];
    }
    /* An explicit conversion prefers the operators that need no explicit step
     * on this side. Without any it takes the nearest type on the other side. */
    if (!from) from = dynamic_nearest(vm, sources, count, &exact, 1);
    if (!to) to = dynamic_nearest(vm, results, count, target, 0);
    for (i = 0; from && to && i < count; ++i)
        if (!strcmp(found[i].from->name, from->name) && !strcmp(found[i].to->name, to->name)) {
            *best = found[i];
            ++matches;
        }
    return matches == 1 ? 1 : -1;
}

static int dynamic_accepts(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const xxemul_dotnet_type *type, int lifted)
{
    dynamic_conversion conversion;
    if (dynamic_accepts_builtin(vm, operand, type, lifted)) return 1;
    return !operand->nullable && dynamic_find_conversion(vm, operand, type, 0, &conversion) == 1;
}

static xxemul_status dynamic_convert_object(xxemul_dotnet_vm *vm, const dynamic_operand *source, xxemul_dotnet_value item,
                                            const xxemul_dotnet_type *type, unsigned flags, xxemul_dotnet_value *out);

/* Call the operator with its standard conversions. The result is boxed. */
static xxemul_status dynamic_run_conversion(xxemul_dotnet_vm *vm, const dynamic_conversion *conversion, const dynamic_operand *source,
                                            xxemul_dotnet_value item, unsigned flags, xxemul_dotnet_value *out)
{
    xxemul_dotnet_value argument;
    xxemul_dotnet_root root;
    xxemul_status status = dynamic_convert_object(vm, source, item, conversion->from, flags | DYNAMIC_STANDARD, &argument);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, argument);
    status = xxemul_dotnet_vm_invoke_member_of(vm, conversion->owner, conversion->index, &argument, 1, out);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status == XXEMUL_STATUS_OK ? dynamic_box_result(vm, conversion->to, out) : status;
}

/* Replace an operand by its value of a predefined type, for the predefined operators. */
static xxemul_status dynamic_lower(xxemul_dotnet_vm *vm, dynamic_operand *operand, xxemul_dotnet_value *item, int text)
{
    dynamic_conversion conversion;
    xxemul_dotnet_value boxed = *item;
    xxemul_dotnet_type type = {.name = (char *)operand->name};
    xxemul_status status;
    int found;
    if (!operand->name || operand->kind || !dynamic_class(vm, operand->name)) return XXEMUL_STATUS_OK;
    found = dynamic_find_conversion(vm, operand, NULL, 0, &conversion);
    if (!found) return XXEMUL_STATUS_OK;
    if (found < 0 || operand->nullable) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    /* string + object needs no conversion. */
    if (text && strcmp(conversion.to->name, "System.String")) return XXEMUL_STATUS_OK;
    status = collection_box(vm, &type, &boxed);
    if (status == XXEMUL_STATUS_OK) status = dynamic_run_conversion(vm, &conversion, operand, boxed, 0, item);
    if (status != XXEMUL_STATUS_OK) return status;
    return dynamic_operand_read(vm, *item, &collection_object, 0, operand);
}

static int dynamic_prefers(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const xxemul_dotnet_type *a, const xxemul_dotnet_type *b);

static int dynamic_better(xxemul_dotnet_vm *vm, const dynamic_operator *a, const dynamic_operator *b, const dynamic_operand *operands, size_t count)
{
    size_t i;
    int better = 0;
    for (i = 0; i < count; ++i) {
        int order = dynamic_prefers(vm, operands + i, a->types + i, b->types + i);
        if (order < 0) return 0;
        if (order) better = 1;
    }
    return better;
}

static const xxemul_dotnet_type dynamic_datetimes[] = {{.element_type = 17, .name = "System.DateTime"},
                                                       {.element_type = 17, .name = "System.DateTime"}};
static const xxemul_dotnet_type dynamic_date_spans[] = {{.element_type = 17, .name = "System.DateTime"},
                                                        {.element_type = 17, .name = "System.TimeSpan"}};
static const xxemul_dotnet_type dynamic_timespans[] = {{.element_type = 17, .name = "System.TimeSpan"},
                                                       {.element_type = 17, .name = "System.TimeSpan"}};
static const xxemul_dotnet_type dynamic_guids[] = {{.element_type = 17, .name = "System.Guid"},
                                                   {.element_type = 17, .name = "System.Guid"}};

/* Find and call an operator that a type of an operand declares. These
 * operators come before all predefined ones. The result is not boxed. */
static xxemul_status dynamic_user_operator(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, unsigned op, dynamic_operand *operands,
                                           size_t count, xxemul_dotnet_value *out, const xxemul_dotnet_type **result, int *handled)
{
    static const char *const names[] = {
        NULL, "op_Addition", "op_LeftShift", "op_RightShift", "op_Subtraction", "op_Multiply", "op_Division", "op_Modulus",
        "op_BitwiseAnd", "op_BitwiseOr", "op_ExclusiveOr", "op_Equality", "op_Inequality", "op_LessThan", "op_GreaterThan",
        "op_LessThanOrEqual", "op_GreaterThanOrEqual", "op_UnaryPlus", "op_UnaryNegation", "op_LogicalNot", "op_OnesComplement",
        "op_Increment", "op_Decrement", "op_False", "op_True"
    };
    static const char *const unsupported[] = {"System.Numerics.BigInteger", "System.DateTimeOffset", "System.IntPtr", "System.UIntPtr"};
    static const struct {
        const xxemul_dotnet_type *types, *result;
        const char *signature;
        uint32_t operations;
    } library[] = {
#define DYNAMIC_BIT(op) (UINT32_C(1) << (op))
#define DYNAMIC_EQUALITY (DYNAMIC_BIT(DYNAMIC_EQUAL) | DYNAMIC_BIT(DYNAMIC_NOT_EQUAL))
#define DYNAMIC_ORDER (DYNAMIC_EQUALITY | DYNAMIC_BIT(DYNAMIC_LESS) | DYNAMIC_BIT(DYNAMIC_GREATER) | \
                       DYNAMIC_BIT(DYNAMIC_LESS_EQUAL) | DYNAMIC_BIT(DYNAMIC_GREATER_EQUAL))
#define DYNAMIC_SUM (DYNAMIC_BIT(DYNAMIC_ADD) | DYNAMIC_BIT(DYNAMIC_SUBTRACT))
        {dynamic_datetimes, &collection_bool, "(System.DateTime,System.DateTime)System.Boolean", DYNAMIC_ORDER},
        {dynamic_datetimes, dynamic_timespans, "(System.DateTime,System.DateTime)System.TimeSpan", DYNAMIC_BIT(DYNAMIC_SUBTRACT)},
        {dynamic_date_spans, dynamic_datetimes, "(System.DateTime,System.TimeSpan)System.DateTime", DYNAMIC_SUM},
        {dynamic_timespans, &collection_bool, "(System.TimeSpan,System.TimeSpan)System.Boolean", DYNAMIC_ORDER},
        {dynamic_timespans, dynamic_timespans, "(System.TimeSpan,System.TimeSpan)System.TimeSpan", DYNAMIC_SUM},
        {dynamic_guids, &collection_bool, "(System.Guid,System.Guid)System.Boolean", DYNAMIC_EQUALITY}
#undef DYNAMIC_SUM
#undef DYNAMIC_ORDER
#undef DYNAMIC_EQUALITY
#undef DYNAMIC_BIT
    };
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    dynamic_operator candidates[16], *best = NULL;
    xxemul_dotnet_value args[2];
    xxemul_dotnet_root roots[2];
    xxemul_status status = XXEMUL_STATUS_OK;
    size_t i, j, k, found = 0, rooted = 0;
    int missing = 0, concatenation;
    *handled = 0;
    concatenation = op == DYNAMIC_ADD && (dynamic_is_string(operands) || dynamic_is_string(operands + 1));
    for (i = 0; i < count; ++i) {
        const xxemul_dotnet_class *type;
        const char *name = operands[i].name;
        if (!name || operands[i].kind || (i && operands[0].name && !strcmp(operands[0].name, name))) continue;
        if (!strncmp(name, "System.", 7)) {
            for (j = 0; j < sizeof(unsupported) / sizeof(*unsupported); ++j)
                if (!concatenation && !strcmp(name, unsupported[j])) goto unknown;
            /* Every library operator here is a member of its first type. */
            for (j = 0; count == 2 && j < sizeof(library) / sizeof(*library); ++j)
                if (!strcmp(name, library[j].types->name) && ((library[j].operations >> op) & 1) &&
                    dynamic_accepts(vm, operands, library[j].types, 1) && dynamic_accepts(vm, operands + 1, library[j].types + 1, 1))
                    candidates[found++] = (dynamic_operator){library[j].types, library[j].result, name, library[j].signature, 0, 1};
            if (!strcmp(name, "System.TimeSpan") && (op == DYNAMIC_NEGATE || op == DYNAMIC_PLUS)) goto unknown;
        }
        for (type = dynamic_class(vm, name); type; type = dynamic_class(vm, name)) {
            size_t before = found;
            for (j = 0; j < program->method_def_count; ++j) {
                const xxemul_dotnet_method *method = program->methods + j;
                dynamic_operator candidate = {method->signature.parameters, &method->signature.return_type, NULL, NULL, j, 1};
                if (method->owner_token != type->token || method->signature.has_this) continue;
                if (strcmp(method->info.name, names[op]) || method->signature.parameter_count != count) continue;
                status = xxemul_dotnet_vm_member_method(vm, name, j, &method);
                if (status != XXEMUL_STATUS_OK) return status;
                candidate = (dynamic_operator){method->signature.parameters, &method->signature.return_type, name, NULL, j, 1};
                for (k = 0; k < count; ++k) {
                    if (collection_nullable(candidate.types + k)) goto unknown;
                    if (!dynamic_value_type(vm, candidate.types + k)) candidate.lifted = 0;
                }
                /* A lifted operator returns a value type. An equality operator also needs two operands of one type. */
                if (!dynamic_value_type(vm, candidate.result) ||
                    ((op == DYNAMIC_EQUAL || op == DYNAMIC_NOT_EQUAL) && strcmp(candidate.types[0].name, candidate.types[1].name)))
                    candidate.lifted = 0;
                for (k = 0; k < found; ++k)
                    if (!candidates[k].signature && candidates[k].method == j) break;
                if (k < found) continue;
                for (k = 0; k < count; ++k)
                    if (!dynamic_accepts(vm, operands + k, candidate.types + k, candidate.lifted)) break;
                if (k < count) continue;
                if (found == sizeof(candidates) / sizeof(*candidates)) goto unknown;
                candidates[found++] = candidate;
            }
            /* An applicable operator hides those of the base classes. */
            if (found != before) break;
            status = xxemul_dotnet_vm_base_type(vm, name, &name);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!name) break;
        }
    }
    if (!found) return XXEMUL_STATUS_OK;
    *handled = 1;
    /* An operator that needs no lifting is better than one that does. */
    for (i = j = 0; i < found; ++i) {
        for (k = 0; k < count; ++k)
            if (!dynamic_accepts(vm, operands + k, candidates[i].types + k, 0)) break;
        if (k < count) continue;
        candidates[j] = candidates[i];
        candidates[j++].lifted = 0;
    }
    if (j) found = j;
    for (i = 0; i < found; ++i) {
        for (j = 0; j < found; ++j)
            if (j != i && !dynamic_better(vm, candidates + i, candidates + j, operands, count)) break;
        if (j == found) best = candidates + i;
    }
    if (!best) return dynamic_error(vm);
    *result = best->result;
    for (i = 0; i < count; ++i)
        if (best->lifted && (!operands[i].name || operands[i].empty)) ++missing;
    if (missing) {
        if (!strcmp(best->result->name, "System.Boolean") && op >= DYNAMIC_EQUAL && op <= DYNAMIC_GREATER_EQUAL)
            *out = value(XXEMUL_DOTNET_VALUE_I4, op == DYNAMIC_EQUAL ? missing == 2 : op == DYNAMIC_NOT_EQUAL && missing != 2);
        else *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    for (i = 0; i < count && status == XXEMUL_STATUS_OK; ++i) {
        const xxemul_dotnet_type source = {.name = (char *)operands[i].name};
        dynamic_operand operand = operands[i];
        xxemul_dotnet_value item = operand.item;
        operand.nullable = 0;
        if (operand.name) status = collection_box(vm, &source, &item);
        if (status == XXEMUL_STATUS_OK) {
            xxemul_dotnet_root root;
            xxemul_dotnet_vm_push_root(vm, &root, item);
            status = dynamic_convert_object(vm, &operand, item, best->types + i, 0, args + i);
            xxemul_dotnet_vm_pop_root(vm, &root);
        }
        if (status == XXEMUL_STATUS_OK) xxemul_dotnet_vm_push_root(vm, &roots[rooted++], args[i]);
    }
    if (status == XXEMUL_STATUS_OK) {
        if (best->signature) {
            xxemul_dotnet_method_info method = {.type_name = best->owner, .name = names[op], .signature = best->signature};
            if (!strcmp(best->owner, "System.DateTime")) status = datetime_call(h, vm, &method, args, count, out);
            else if (!strcmp(best->owner, "System.TimeSpan")) status = timespan_call(h, vm, &method, args, count, out);
            else status = bcl_guid_call(vm, &method, args, count, out);
        } else status = xxemul_dotnet_vm_invoke_member_of(vm, best->owner, best->method, args, count, out);
    }
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    return status;
unknown:
    *handled = 1;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* Convert to a class, an interface or a structure. The dynamic value has its
 * runtime type here, so a downcast needs no different rule. */
static xxemul_status dynamic_convert_object(xxemul_dotnet_vm *vm, const dynamic_operand *source, xxemul_dotnet_value item,
                                            const xxemul_dotnet_type *type, unsigned flags, xxemul_dotnet_value *out)
{
    int by_value = dynamic_value_type(vm, type), answer;
    int builtin = xxemul_dotnet_vm_enum_kind(vm, type->name) || dynamic_type_kind(type) ||
                  !strcmp(type->name, "System.Boolean") || !strcmp(type->name, "System.String");
    if (item.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!source->name) {
        if (by_value) return dynamic_error(vm);
        *out = item;
        return XXEMUL_STATUS_OK;
    }
    answer = !strcmp(source->name, type->name) ? 1 : by_value ? 0 : dynamic_converts(vm, source->name, type->name);
    /* A standard conversion comes before the operators of the program. */
    if (answer != 1 && !(flags & DYNAMIC_STANDARD) && !dynamic_accepts_builtin(vm, source, type, 0)) {
        dynamic_conversion conversion;
        int found = dynamic_find_conversion(vm, source, type, (flags & DYNAMIC_EXPLICIT) != 0, &conversion);
        if (found == -1) return dynamic_error(vm);
        if (found == -2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (found) {
            xxemul_dotnet_value converted;
            xxemul_dotnet_root root;
            dynamic_operand result;
            xxemul_status status = dynamic_run_conversion(vm, &conversion, source, item, flags, &converted);
            if (status != XXEMUL_STATUS_OK) return status;
            xxemul_dotnet_vm_push_root(vm, &root, converted);
            status = dynamic_operand_read(vm, converted, &collection_object, 0, &result);
            if (status == XXEMUL_STATUS_OK) status = dynamic_convert_object(vm, &result, converted, type, flags | DYNAMIC_STANDARD, out);
            xxemul_dotnet_vm_pop_root(vm, &root);
            return status;
        }
    }
    /* A cast that C# allows between the two types fails on the object. */
    if (!answer && (flags & DYNAMIC_EXPLICIT) &&
        (xxemul_dotnet_vm_type_is(vm, type->name, source->name) == 1 ||
         (dynamic_is_interface(vm, type->name) && !dynamic_is(vm, source, "System.ValueType") && !dynamic_is_sealed(vm, source->name))))
        return xxemul_dotnet_vm_raise_type(vm, "System.InvalidCastException");
    if (builtin) return dynamic_convert(vm, source, type->name, flags, out);
    if (answer < 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!answer) return dynamic_error(vm);
    if (by_value) return xxemul_dotnet_vm_unbox(vm, (uint32_t)item.bits, out);
    *out = item;
    return XXEMUL_STATUS_OK;
}

static xxemul_status dynamic_binary(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder,
                                 const xxemul_dotnet_type *types, const xxemul_dotnet_value *operands, xxemul_dotnet_value *out)
{
    xxemul_dotnet_value items[] = {operands[0], operands[1]};
    xxemul_dotnet_root converted[2];
    dynamic_operand left, right;
    xxemul_status status = dynamic_operand_read(vm, items[0], types, binder->decoded & 0xffu, &left);
    if (status != XXEMUL_STATUS_OK) return status;
    status = dynamic_operand_read(vm, items[1], types + 1, binder->decoded >> 8, &right);
    if (status != XXEMUL_STATUS_OK) return status;
    {
        dynamic_operand operands[] = {left, right};
        const xxemul_dotnet_type *type;
        int handled;
        status = dynamic_user_operator(h, vm, binder->channel, operands, 2, out, &type, &handled);
        if (status == XXEMUL_STATUS_OK && handled) return dynamic_box_result(vm, type, out);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    /* A structure next to null selects a lifted operator. */
    if ((left.name && right.name) || dynamic_is(vm, left.name ? &left : &right, "System.ValueType")) {
        int text = binder->channel == DYNAMIC_ADD;
        status = dynamic_lower(vm, &left, items, text && dynamic_is_string(&right));
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, converted, items[0]);
        status = dynamic_lower(vm, &right, items + 1, text && dynamic_is_string(&left));
        if (status == XXEMUL_STATUS_OK) {
            xxemul_dotnet_vm_push_root(vm, converted + 1, items[1]);
            if (items[0].bits != operands[0].bits || items[1].bits != operands[1].bits) {
                bcl_object plain = *binder;
                xxemul_dotnet_type lowered[] = {items[0].bits != operands[0].bits ? collection_object : types[0],
                                                items[1].bits != operands[1].bits ? collection_object : types[1]};
                status = dynamic_binary(h, vm, &plain, lowered, items, out);
                xxemul_dotnet_vm_pop_root(vm, converted + 1);
                xxemul_dotnet_vm_pop_root(vm, converted);
                return status;
            }
            xxemul_dotnet_vm_pop_root(vm, converted + 1);
        }
        xxemul_dotnet_vm_pop_root(vm, converted);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (binder->codec & DYNAMIC_LOGICAL) {
        /* Roslyn branches on IsFalse / IsTrue before evaluating the RHS.
         * Only the path where both operands are evaluated reaches here.
         * A null RHS then gives null like the lifted & and |. */
        xxemul_dotnet_value truth;
        status = dynamic_convert(vm, &left, "System.Boolean", 0, &truth);
        return status == XXEMUL_STATUS_OK ? dynamic_boolean(vm, &left, &right, binder->channel, out) : status;
    }
    if ((left.enumeration || right.enumeration) && (binder->channel == DYNAMIC_SUBTRACT || binder->channel >= DYNAMIC_AND))
        return dynamic_enum_binary(vm, left, right, binder->channel, binder->codec & DYNAMIC_CHECKED, out);
    if (binder->channel >= DYNAMIC_AND && binder->channel <= DYNAMIC_NOT_EQUAL &&
        ((left.name && !strcmp(left.name, "System.Boolean")) || (right.name && !strcmp(right.name, "System.Boolean"))))
        return dynamic_boolean(vm, &left, &right, binder->channel, out);
    if ((binder->channel == DYNAMIC_EQUAL || binder->channel == DYNAMIC_NOT_EQUAL) && !left.kind && !right.kind)
        return dynamic_equality(h, vm, &left, &right, items, binder->channel == DYNAMIC_NOT_EQUAL, out);
    if (binder->channel == DYNAMIC_LEFT_SHIFT || binder->channel == DYNAMIC_RIGHT_SHIFT)
        return dynamic_shift(vm, &left, &right, binder->channel == DYNAMIC_LEFT_SHIFT, out);
    if (binder->channel >= DYNAMIC_EQUAL && binder->channel <= DYNAMIC_GREATER_EQUAL)
        return dynamic_compare(vm, &left, &right, binder->channel, out);
    if ((binder->channel == DYNAMIC_ADD || binder->channel == DYNAMIC_SUBTRACT) &&
        !dynamic_is_string(&left) && !dynamic_is_string(&right) &&
        ((!left.name && dynamic_is(vm, &right, "System.MulticastDelegate")) ||
         (!right.name && dynamic_is(vm, &left, "System.MulticastDelegate")) ||
         dynamic_delegates(vm, &left, &right, "System.MulticastDelegate")))
        return xxemul_dotnet_vm_delegate_combine(vm, items[0], items[1], binder->channel == DYNAMIC_SUBTRACT, out);
    if (!left.name && !right.name) {
        /* Two untyped nulls select lifted arithmetic. Addition and bitwise
         * operators still have ambiguous string or Boolean candidates. */
        if (binder->channel < DYNAMIC_SUBTRACT || binder->channel > DYNAMIC_REMAINDER)
            return dynamic_error(vm);
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    /* An untyped null next to a number selects a lifted operator with
     * the underlying numeric type. A typed null string still concatenates. */
    if ((!left.name && right.kind) || (!right.name && left.kind)) {
        dynamic_operand *missing = left.name ? &right : &left;
        missing->kind = left.name ? left.kind : right.kind;
        missing->nullable = missing->empty = 1;
    } else if (!left.name || !right.name || !strcmp(left.name, "System.String") || !strcmp(right.name, "System.String")) {
        int handled;
        if (binder->channel != DYNAMIC_ADD) return dynamic_error(vm);
        xxemul_dotnet_value args[] = {items[0], items[1]};
        /* At most one operand is unboxed. Preserve its static type while
         * formatting a float, unsigned integer, enum or nullable value. */
        size_t i = args[0].kind == XXEMUL_DOTNET_VALUE_OBJECT ? 1u : 0u;
        xxemul_dotnet_root root;
        status = collection_box(vm, types + i, args + i);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, args[i]);
        status = string_dispatch(h, vm, METHOD_Concat, "(System.Object,System.Object)System.String", args, 2, out, &handled);
        xxemul_dotnet_vm_pop_root(vm, &root);
        return status;
    }
    return dynamic_numbers(vm, &left, &right, binder->channel, binder->codec & DYNAMIC_CHECKED, out);
}

static xxemul_status dynamic_unary(xxemul_dotnet_vm *vm, const bcl_object *binder,
                                   const dynamic_operand *source, xxemul_dotnet_value *out)
{
    unsigned op = binder->channel;
    int checked = binder->codec & DYNAMIC_CHECKED;
    int update = op == DYNAMIC_INCREMENT || op == DYNAMIC_DECREMENT;
    uint8_t kind = source->kind;
    const char *name = source->name;
    xxemul_dotnet_value result = source->item;
    xxemul_status status;
    xxemul_dotnet_root root;
    uint32_t reference;
    if (op == DYNAMIC_TRUE || op == DYNAMIC_FALSE) {
        status = dynamic_convert(vm, source, "System.Boolean", 0, out);
        if (status == XXEMUL_STATUS_OK && op == DYNAMIC_FALSE) out->bits = !out->bits;
        return status;
    }
    if (op == DYNAMIC_NOT) {
        status = dynamic_convert(vm, source, "System.Boolean", 0, &result);
        if (status != XXEMUL_STATUS_OK) return status;
        result.bits = !result.bits;
        status = xxemul_dotnet_vm_box(vm, name, result, &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }
    if (!kind || (source->enumeration && !update && op != DYNAMIC_COMPLEMENT) || (op == DYNAMIC_COMPLEMENT && kind >= 12) ||
        (op == DYNAMIC_NEGATE && kind == 11)) return dynamic_error(vm);
    if (source->enumeration && update && kind <= 5)
        return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
    if (kind == 17) {
        decimal_number number, one = {.coefficient = {{1}}};
        status = dynamic_decimal(vm, source, &number);
        if (status != XXEMUL_STATUS_OK) return status;
        if (update) status = decimal_add(vm, number, one, op == DYNAMIC_DECREMENT, &result);
        else if (op == DYNAMIC_NEGATE) {
            number.negative = !number.negative;
            status = decimal_result(vm, &number, &result);
        }
        if (status != XXEMUL_STATUS_OK) return status;
    } else if (kind >= 12) {
        double x = everyday_number(result);
        if (op == DYNAMIC_NEGATE) x = -x;
        else if (update) x += op == DYNAMIC_INCREMENT ? 1.0 : -1.0;
        result = everyday_float(kind == 12 ? (double)(float)x : x);
    } else {
        /* Unlike unary +, - and ~, ++ and -- retain the operand width.
         * Roslyn handles prefix vs postfix by saving the original box. */
        if (!update && !source->enumeration && (kind < 8 || (kind == 9 && op == DYNAMIC_NEGATE))) {
            uint8_t promoted = kind < 8 ? 8 : 10;
            name = promoted == 8 ? "System.Int32" : "System.Int64";
            result = everyday_widen(vm, kind, promoted, result);
            kind = promoted;
        }
        unsigned width = primitive_integer_width(kind, vm);
        uint64_t sign = UINT64_C(1) << (width - 1), mask = sign | (sign - 1);
        uint64_t bits = result.bits & mask;
        uint64_t minimum = primitive_integer_signed(kind) ? sign : 0;
        if (checked && ((op == DYNAMIC_INCREMENT && bits == (minimum ^ mask)) ||
                        (op == DYNAMIC_DECREMENT && bits == minimum) ||
                        (op == DYNAMIC_NEGATE && bits == sign)))
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        if (op == DYNAMIC_INCREMENT) ++bits;
        else if (op == DYNAMIC_DECREMENT) --bits;
        else if (op == DYNAMIC_COMPLEMENT) bits = ~bits;
        else if (op == DYNAMIC_NEGATE) bits = UINT64_C(0) - bits;
        result = everyday_integer(kind, bits & mask);
    }
    xxemul_dotnet_vm_push_root(vm, &root, result);
    status = xxemul_dotnet_vm_box(vm, name, result, &reference);
    xxemul_dotnet_vm_pop_root(vm, &root);
    if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
    return status;
}

static xxemul_status dynamic_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder,
                                      const xxemul_dotnet_type *types, const xxemul_dotnet_value *items, size_t count,
                                      xxemul_dotnet_value *out)
{
    xxemul_dotnet_value *args;
    xxemul_dotnet_root *roots;
    size_t i, rooted = 0, format = 0, capacity = count + 1;
    const char *signature = "(System.String,System.Object)System.Void";
    xxemul_status status = XXEMUL_STATUS_OK;
    if (binder->channel == DYNAMIC_FORMAT && count > 1 && items[0].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        const char *first = (binder->decoded & 2u) ? types[0].name :
            items[0].bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)items[0].bits) : NULL;
        int provider = first && (!strcmp(first, "System.Globalization.CultureInfo") ||
                                 xxemul_dotnet_vm_type_is(vm, first, "System.IFormatProvider") == 1);
        /* With an untyped null receiver argument, a string in position two
         * selects the provider overload. A null there also prefers String
         * to Object, but not to the Object[] of a call with two arguments. */
        if (!first && count == 2 && !(binder->decoded & 4u) && items[1].kind == XXEMUL_DOTNET_VALUE_OBJECT && !items[1].bits)
            return dynamic_error(vm);
        if (!first && items[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
            provider = !(binder->decoded & 4u) && !items[1].bits ? 1 : binder->decoded & 4u ? !strcmp(types[1].name, "System.String") : get_string(vm, items[1], NULL) != NULL;
        }
        if (provider) {
            format = 1;
            signature = "(System.IFormatProvider,System.String,System.Object)System.String";
        }
    }
    if (items[format].kind != XXEMUL_DOTNET_VALUE_OBJECT ||
        ((binder->decoded & (2u << format)) && strcmp(types[format].name, "System.String")) ||
        (items[format].bits && !get_string(vm, items[format], NULL))) return dynamic_error(vm);
    args = host_alloc(h, capacity * sizeof(*args));
    if (!args) return XXEMUL_STATUS_LIMIT_REACHED;
    roots = host_alloc(h, capacity * sizeof(*roots));
    if (!roots) {
        host_free(h, args, capacity * sizeof(*args));
        return XXEMUL_STATUS_LIMIT_REACHED;
    }
    memcpy(args, items, count * sizeof(*args));
    for (i = format + 1; i < count; ++i) {
        const xxemul_dotnet_type *type = types + i;
        if (collection_nullable(type)) {
            int present;
            status = collection_nullable_read(vm, type, items[i], &args[i], &present);
            if (status != XXEMUL_STATUS_OK) break;
            if (!present) args[i] = object_value(0);
            type = type->arguments;
        }
        status = collection_box(vm, type, &args[i]);
        if (status != XXEMUL_STATUS_OK) break;
        xxemul_dotnet_vm_push_root(vm, &roots[rooted++], args[i]);
    }
    if (status == XXEMUL_STATUS_OK) {
        /* An array passed as object is a single format value. As a dynamic
         * value, a reference array selects the non-expanded params form. */
        if (count == format + 2) {
            const size_t last = count - 1;
            const int typed = (binder->decoded & (4u << format)) != 0;
            const uint8_t element = types[last].array_element_type;
            int array = !args[last].bits ? !typed || (types[last].element_type == 0x1d &&
                    (element == 14 || element == 18 || element == 28 || element == 29)) :
                (!typed || types[last].element_type == 0x1d) &&
                xxemul_dotnet_vm_object_is(vm, (uint32_t)args[last].bits, "System.Object[]") == 1;
            if (array) {
                /* Console forwards a null params array as two null values.
                 * String.Format throws for a null params array. */
                if (!args[last].bits && binder->channel != DYNAMIC_FORMAT) args[count++] = object_value(0);
                else signature = format ? "(System.IFormatProvider,System.String,System.Object[])System.String" :
                                          "(System.String,System.Object[])System.String";
            }
        }
        status = composite_format(h, vm, signature, args, count, out);
    }
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    host_free(h, roots, capacity * sizeof(*roots));
    host_free(h, args, capacity * sizeof(*args));
    return status;
}

static xxemul_status dynamic_write_chars(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder,
                                        const xxemul_dotnet_type *types, const xxemul_dotnet_value *items, size_t count)
{
    xxemul_dotnet_value string;
    everyday_text chars;
    xxemul_status status;
    size_t i, range[2] = {0, 0}, size;
    const char *text;
    if (count != 1 && count != 3) return dynamic_error(vm);
    for (i = 1; i < count; ++i) {
        dynamic_operand operand;
        status = dynamic_operand_read(vm, items[i], types + i, (binder->decoded >> (i + 1)) & 1u, &operand);
        if (status != XXEMUL_STATUS_OK) return status;
        if (operand.nullable || !dynamic_implicit(&operand, 8)) return dynamic_error(vm);
        range[i - 1] = (uint32_t)operand.item.bits;
    }
    if (!items[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    if (range[0] > INT32_MAX || range[1] > INT32_MAX)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    status = everyday_char_array(h, vm, items[0], &chars);
    if (status != XXEMUL_STATUS_OK) return status;
    if (count == 1) range[1] = chars.length;
    if (range[0] > chars.length || range[1] > chars.length - range[0])
        status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    else if (range[1]) status = units_to_text(h, vm, chars.units + range[0], range[1], &string);
    host_free(h, chars.units, chars.bytes);
    if (status != XXEMUL_STATUS_OK || !range[1]) return status;
    text = get_string(vm, string, &size);
    return text ? emit(h, 1, text, size) : XXEMUL_STATUS_DECODE_ERROR;
}

/* The site calls the binder with CSharpArgumentInfoFlags of each operand
 * before the member name: "S13:Name". S marks a type as the receiver. */
static unsigned dynamic_flags(const bcl_object *binder, size_t index)
{
    return binder->name[index] == 'S' ? DYNAMIC_STATIC | DYNAMIC_TYPED : (unsigned)(binder->name[index] - '0');
}

/* The type of the operand as an expression. An empty int? has no value. */
static xxemul_status dynamic_argument(xxemul_dotnet_vm *vm, xxemul_dotnet_value item, const xxemul_dotnet_type *type, unsigned flags,
                                      dynamic_operand *operand, xxemul_dotnet_value *boxed, xxemul_dotnet_root *root)
{
    xxemul_status status = dynamic_operand_read(vm, item, type, flags, operand);
    *boxed = item;
    if (status == XXEMUL_STATUS_OK && item.kind != XXEMUL_DOTNET_VALUE_OBJECT) {
        const xxemul_dotnet_type exact = {.name = (char *)operand->name};
        *boxed = operand->empty ? object_value(0) : operand->item;
        status = collection_box(vm, &exact, boxed);
    }
    if (status == XXEMUL_STATUS_OK) xxemul_dotnet_vm_push_root(vm, root, *boxed);
    return status;
}

/* An implicit conversion of an argument: 1 yes, 0 no, -1 unknown. */
static int dynamic_argument_accepts(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const xxemul_dotnet_type *type)
{
    dynamic_operand value = *operand;
    value.nullable = 0;
    if (collection_nullable(type)) return !operand->name || dynamic_argument_accepts(vm, &value, type->arguments);
    if (operand->nullable && dynamic_value_type(vm, type)) return 0;
    if (dynamic_accepts(vm, &value, type, 0)) return 1;
    if (!operand->name || dynamic_value_type(vm, type)) return 0;
    return dynamic_converts(vm, operand->name, type->name) < 0 ? -1 : 0;
}

/* A value of the type of a parameter, as an operand. */
static dynamic_operand dynamic_typed(const xxemul_dotnet_type *type)
{
    dynamic_operand operand = {0};
    if (collection_nullable(type)) {
        operand.nullable = 1;
        type = type->arguments;
    }
    operand.name = type->name;
    operand.kind = dynamic_type_kind(type);
    return operand;
}

/* 1 if the conversion to a is better than the one to b, -1 the other way. */
static int dynamic_prefers(xxemul_dotnet_vm *vm, const dynamic_operand *operand, const xxemul_dotnet_type *a, const xxemul_dotnet_type *b)
{
    dynamic_operand from_a = dynamic_typed(a), from_b = dynamic_typed(b);
    int forward, backward;
    if (!strcmp(a->name, b->name)) return 0;
    if (operand->name) {
        if (operand->nullable == from_a.nullable && !strcmp(operand->name, from_a.name)) return 1;
        if (operand->nullable == from_b.nullable && !strcmp(operand->name, from_b.name)) return -1;
    }
    forward = dynamic_argument_accepts(vm, &from_a, b) == 1;
    backward = dynamic_argument_accepts(vm, &from_b, a) == 1;
    if (forward != backward) return forward ? 1 : -1;
    if (from_a.nullable == from_b.nullable && from_a.kind >= 4 && from_a.kind <= 11 && from_b.kind >= 4 && from_b.kind <= 11)
        return primitive_integer_signed(from_a.kind) - primitive_integer_signed(from_b.kind);
    return 0;
}

/* Convert a boxed argument to the type of a parameter, a field or a property. */
static xxemul_status dynamic_coerce(xxemul_dotnet_vm *vm, const dynamic_operand *operand, xxemul_dotnet_value boxed,
                                    const xxemul_dotnet_type *type, unsigned flags, xxemul_dotnet_value *out)
{
    dynamic_operand source = *operand;
    if (operand->empty) source.name = NULL;
    source.nullable = source.empty = 0;
    if (collection_nullable(type)) {
        xxemul_dotnet_value item, present = value(XXEMUL_DOTNET_VALUE_I4, 1);
        xxemul_status status;
        *out = xxemul_dotnet_vm_default_value(vm, type);
        if (!source.name) return XXEMUL_STATUS_OK;
        status = dynamic_coerce(vm, &source, boxed, type->arguments, flags, &item);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_struct_field(vm, type, out, type->arguments, 1, 1, &item);
        if (status != XXEMUL_STATUS_OK) return status;
        return xxemul_dotnet_vm_struct_field(vm, type, out, &collection_bool, 0, 1, &present);
    }
    return dynamic_convert_object(vm, &source, boxed, type, flags, out);
}

/* Box the result of a member. An empty int? is null. */
static xxemul_status dynamic_member_result(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value *result)
{
    int present = 1;
    if (collection_nullable(type)) {
        xxemul_status status = collection_nullable_read(vm, type, *result, result, &present);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!present) *result = object_value(0);
        type = type->arguments;
    }
    return dynamic_box_result(vm, type, result);
}

/* Whether code of the context type can use a member with these flags. C#
 * allows a protected member only through an object of the context type.
 * receiver is NULL for a static member and for a simple name. */
static int dynamic_visible(xxemul_dotnet_vm *vm, const bcl_object *binder, const xxemul_dotnet_class *owner, const char *receiver, uint32_t flags)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const bcl_object *context = lookup(xxemul_dotnet_vm_bcl_context(vm), vm, binder->source);
    const char *name = context ? context->name : NULL;
    unsigned access = flags & 7;
    size_t length = strlen(owner->name), size;
    if (access == 6 || access == 5 || access == 3) return 1;
    if (!name) return 0;
    size = strcspn(name, "<");
    if (size >= length && !strncmp(name, owner->name, length) && (size == length || name[length] == '+')) return 1;
    if (access == 1 || !access) return 0;
    /* The context can also be nested in a derived class. */
    while (size) {
        const xxemul_dotnet_class *outer = NULL, *type;
        size_t i;
        for (i = 0; i < program->type_def_count && !outer; ++i)
            if (!strncmp(program->types[i].name, name, size) && !program->types[i].name[size]) outer = program->types + i;
        for (type = outer; type; type = dynamic_base(vm, type)) if (type == owner) break;
        if (type) {
            if (!receiver) return 1;
            for (type = dynamic_class(vm, receiver); type; type = dynamic_base(vm, type)) if (type == outer) return 1;
        }
        while (size && name[size - 1] != '+') --size;
        if (size) --size;
    }
    return 0;
}

enum { DYNAMIC_SIMPLE_NAME = 2, DYNAMIC_COMPOUND = 128, DYNAMIC_DISCARD = 256 };

typedef struct dynamic_method {
    const char *owner;
    size_t index;
    const xxemul_dotnet_method *method;
    int expanded;
} dynamic_method;

/* The parameter for an argument. The expanded form repeats the last one. */
static const xxemul_dotnet_type *dynamic_parameter(const dynamic_method *candidate, size_t i, xxemul_dotnet_type *element)
{
    const xxemul_dotnet_signature *signature = &candidate->method->signature;
    if (!candidate->expanded || i + 1 < signature->parameter_count) return signature->parameters + i;
    return element;
}

/* The element type of the parameter array. */
static int dynamic_params_element(xxemul_dotnet_vm *vm, const dynamic_method *candidate, xxemul_dotnet_type *element)
{
    const xxemul_dotnet_type *type = candidate->method->signature.parameters + candidate->method->signature.parameter_count - 1;
    const xxemul_dotnet_type *closed;
    size_t length = strlen(type->name);
    if (length < 3 || strcmp(type->name + length - 2, "[]")) return 0;
    memset(element, 0, sizeof(*element));
    element->name = malloc(length - 1);
    if (!element->name) return 0;
    memcpy(element->name, type->name, length - 2);
    element->name[length - 2] = 0;
    closed = xxemul_dotnet_vm_closed_type(vm, element->name);
    if (closed) {
        free(element->name);
        *element = *closed;
        return 2;
    }
    element->element_type = xxemul_dotnet_primitive_type(element->name);
    return 1;
}

/* A better function member: no argument prefers the other one and at least
 * one argument prefers this one. */
static int dynamic_better_method(xxemul_dotnet_vm *vm, const dynamic_method *a, const dynamic_method *b, const dynamic_operand *operands,
                                 size_t count, xxemul_dotnet_type *element_a, xxemul_dotnet_type *element_b)
{
    size_t i;
    int better = 0, same = 1;
    for (i = 0; i < count; ++i) {
        const xxemul_dotnet_type *left = dynamic_parameter(a, i, element_a), *right = dynamic_parameter(b, i, element_b);
        int order = dynamic_prefers(vm, operands + i, left, right);
        if (order < 0) return 0;
        if (order) better = 1;
        if (strcmp(left->name, right->name)) same = 0;
    }
    if (better || !same) return better;
    if (a->expanded != b->expanded) return !a->expanded;
    return a->expanded && a->method->signature.parameter_count > b->method->signature.parameter_count;
}

/* The runtime binder of C#: choose a method of the program with this name
 * and call it. args are the operands after the receiver. A setter call
 * returns no result. */
static xxemul_status dynamic_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder, const char *owner,
                                  int is_type, xxemul_dotnet_value receiver, const char *name, const dynamic_operand *operands,
                                  const xxemul_dotnet_value *boxed, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    dynamic_method *candidates, *best = NULL;
    int accessor = 0;
    xxemul_dotnet_type *elements;
    size_t limit = 1;
    int *owned, simple = (binder->codec & DYNAMIC_SIMPLE_NAME) != 0;
    size_t found = 0, i, j, k, rooted = 0, passed, fixed, capacity = count + 2;
    xxemul_dotnet_value *args = NULL;
    xxemul_dotnet_root *roots = NULL;
    const xxemul_dotnet_signature *signature;
    const char *start = owner;
    xxemul_status status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < program->method_def_count; ++i) limit += !strcmp(program->methods[i].info.name, name);
    candidates = host_alloc(h, limit * sizeof(*candidates));
    elements = host_alloc(h, limit * sizeof(*elements));
    owned = host_alloc(h, limit * sizeof(*owned));
    if (owned) memset(owned, 0, limit * sizeof(*owned));
    if (!candidates || !elements || !owned) {
        status = XXEMUL_STATUS_LIMIT_REACHED;
        goto done;
    }
    while (owner && !found) {
        const xxemul_dotnet_class *type = dynamic_class(vm, owner);
        if (!type) break;
        for (i = 0; i < program->method_def_count; ++i) {
            dynamic_method candidate = {owner, i, program->methods + i, 0};
            size_t parameters;
            if (candidate.method->owner_token != type->token || strcmp(candidate.method->info.name, name) ||
                !dynamic_visible(vm, binder, type, is_type || simple || !candidate.method->signature.has_this ? NULL : start,
                                 candidate.method->info.flags)) continue;
            /* An override belongs to the type that declares the method. */
            {
                const char *base = owner;
                size_t index = i;
                if (reflection_overridden(vm, &base, &index)) continue;
            }
            /* C# cannot call the accessors in another way. */
            if ((candidate.method->info.flags & 0x800) && (!strncmp(name, "add_", 4) || !strncmp(name, "remove_", 7))) accessor = 1;
            status = xxemul_dotnet_vm_member_method(vm, owner, i, &candidate.method);
            if (status != XXEMUL_STATUS_OK) goto done;
            parameters = candidate.method->signature.parameter_count;
            for (j = 0; j < 2; ++j) {
                int accepts = 1;
                candidate.expanded = (int)j;
                if (j && !program->methods[i].params_array) break;
                if (j ? count + 1 < parameters : count != parameters) {
                    if (!j && program->methods[i].optional && count < parameters) goto unknown;
                    continue;
                }
                /* The type arguments have to be inferred. */
                if (candidate.method->signature.generic || !candidate.method->signature.supported ||
                    found == limit) goto unknown;
                if (j && !(owned[found] = dynamic_params_element(vm, &candidate, elements + found))) goto unknown;
                for (k = 0; k < count && accepts == 1; ++k) {
                    const xxemul_dotnet_type *parameter = dynamic_parameter(&candidate, k, elements + found);
                    if (parameter->element_type == 16) goto unknown;
                    accepts = dynamic_argument_accepts(vm, operands + k, parameter);
                }
                if (accepts < 0) goto unknown;
                if (accepts) {
                    candidates[found++] = candidate;
                    break;
                }
                if (owned[found] == 1) free(elements[found].name);
                owned[found] = 0;
            }
        }
        if (!found) {
            /* An event hides those of the base classes, also with another type of the handler. */
            if (accessor) {
                status = dynamic_error(vm);
                goto done;
            }
            status = xxemul_dotnet_vm_base_type(vm, owner, &owner);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
    }
    if (!found) {
        /* A call of the delegate in a field or a property is unsupported. */
        const char *holder = start;
        const xxemul_dotnet_class *type;
        while (holder && (type = dynamic_class(vm, holder)) != NULL) {
            for (i = 0; i < program->field_count; ++i)
                if (program->fields[i].owner_token == type->token && !strcmp(program->fields[i].name, name) &&
                    !xxemul_dotnet_primitive_type(program->fields[i].type.name) &&
                    dynamic_visible(vm, binder, type, NULL, program->fields[i].flags)) goto unknown;
            for (i = 0; i < program->method_def_count; ++i)
                if (program->methods[i].owner_token == type->token && program->methods[i].property_token &&
                    !strncmp(program->methods[i].info.name, "get_", 4) && !strcmp(program->methods[i].info.name + 4, name) &&
                    !xxemul_dotnet_primitive_type(program->methods[i].signature.return_type.name) &&
                    dynamic_visible(vm, binder, type, NULL, program->methods[i].info.flags)) goto unknown;
            status = xxemul_dotnet_vm_base_type(vm, holder, &holder);
            if (status != XXEMUL_STATUS_OK) goto done;
        }
        /* The members of a library class are not known in general. */
        const library_type *library = owner ? library_find(owner) : NULL;
        int object = owner && !strcmp(owner, "System.Object");
        /* Every type has these two without parameters. */
        if (object || (owner && !is_type && !count && (!strcmp(name, "ToString") || !strcmp(name, "GetType")))) {
            static const struct { const char *name, *signature; size_t count; } members[] = {
                {"ToString", "()System.String", 0}, {"GetHashCode", "()System.Int32", 0}, {"GetType", "()System.Type", 0}};
            for (i = 0; !is_type && i < sizeof(members) / sizeof(*members); ++i)
                if (!strcmp(name, members[i].name) && count == members[i].count) {
                    xxemul_dotnet_method_info info = {.assembly_name = "mscorlib", .type_name = "System.Object", .name = members[i].name,
                                                      .signature = members[i].signature, .selector = members[i].name, .has_this = 1};
                    const xxemul_dotnet_type number = {.element_type = 8, .name = "System.Int32"};
                    status = bcl_dispatch(h, vm, &info, &receiver, 1, out);
                    if (status == XXEMUL_STATUS_OK) status = dynamic_box_result(vm, &number, out);
                    goto done;
                }
            if (!strcmp(name, "Equals") || !strcmp(name, "ReferenceEquals")) goto unknown;
            status = dynamic_error(vm);
            goto done;
        }
        while (library && (library->flags & LIBRARY_MEMBERS)) {
            for (i = 0; i < library->member_count; ++i)
                if (!strcmp(library_members[library->member_begin + i].name, name)) goto unknown;
            library = library_parent(library);
        }
        if (library || (owner && !library_find(owner))) goto unknown;
        status = dynamic_error(vm);
        goto done;
    }
    for (i = 0; i < found; ++i) {
        for (j = 0; j < found; ++j)
            if (j != i && !dynamic_better_method(vm, candidates + i, candidates + j, operands, count, elements + i, elements + j)) break;
        if (j == found) best = candidates + i;
    }
    if (!best) {
        status = dynamic_error(vm);
        goto done;
    }
    signature = &best->method->signature;
    /* A type calls static methods, an object the other ones. A simple name can call both. */
    if ((is_type && signature->has_this) || (!is_type && !signature->has_this && !simple) ||
        (!(binder->codec & (DYNAMIC_DISCARD | DYNAMIC_COMPOUND)) && !strcmp(signature->return_type.name, "System.Void"))) {
        status = dynamic_error(vm);
        goto done;
    }
    args = host_alloc(h, capacity * sizeof(*args));
    roots = host_alloc(h, capacity * sizeof(*roots));
    if (!args || !roots) {
        status = XXEMUL_STATUS_LIMIT_REACHED;
        goto done;
    }
    passed = signature->has_this != 0;
    if (passed) args[0] = receiver;
    fixed = best->expanded ? signature->parameter_count - 1 : count;
    status = XXEMUL_STATUS_OK;
    if (best->expanded) {
        uint32_t array;
        status = xxemul_dotnet_vm_new_array(vm, elements[best - candidates].name, count - fixed, &array);
        if (status != XXEMUL_STATUS_OK) goto done;
        args[passed + fixed] = object_value(array);
        xxemul_dotnet_vm_push_root(vm, &roots[rooted++], args[passed + fixed]);
    }
    for (i = 0; i < count && status == XXEMUL_STATUS_OK; ++i) {
        xxemul_dotnet_value item;
        status = dynamic_coerce(vm, operands + i, boxed[i], dynamic_parameter(best, i, elements + (best - candidates)), 0, &item);
        if (status != XXEMUL_STATUS_OK) break;
        if (i >= fixed) status = xxemul_dotnet_vm_array_set(vm, (uint32_t)args[passed + fixed].bits, i - fixed, item);
        else {
            args[passed + i] = item;
            xxemul_dotnet_vm_push_root(vm, &roots[rooted++], item);
        }
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    *out = object_value(0);
    status = xxemul_dotnet_vm_invoke_member_of(vm, best->owner, best->index, args, passed + signature->parameter_count, out);
    if (status != XXEMUL_STATUS_OK) goto done;
    if (!strcmp(signature->return_type.name, "System.Void")) *out = object_value(0);
    else status = dynamic_member_result(vm, &signature->return_type, out);
    goto done;
unknown:
    status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
done:
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    if (args) host_free(h, args, capacity * sizeof(*args));
    if (roots) host_free(h, roots, capacity * sizeof(*roots));
    for (i = 0; owned && elements && i < limit; ++i)
        if (owned[i] == 1) free(elements[i].name);
    if (candidates) host_free(h, candidates, limit * sizeof(*candidates));
    if (elements) host_free(h, elements, limit * sizeof(*elements));
    if (owned) host_free(h, owned, limit * sizeof(*owned));
    return status;
}

/* Read or write a field or a property of an object of the program. */
static xxemul_status dynamic_member(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder, const char *owner,
                                    xxemul_dotnet_value receiver, const char *name, const dynamic_operand *operand,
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
            if (field->flags & 0x10 || (operand && (field->flags & 0x60))) return dynamic_error(vm);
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
                if (!strcmp(method->info.name, name) && dynamic_visible(vm, binder, type, start, method->info.flags)) return dynamic_error(vm);
                continue;
            }
            setter = !strncmp(method->info.name, "set_", 4);
            if (strcmp(method->info.name + 4, name) || (!setter && strncmp(method->info.name, "get_", 4)) ||
                method->signature.parameter_count != (size_t)setter) continue;
            if (!dynamic_visible(vm, binder, type, method->signature.has_this ? start : NULL, method->info.flags)) continue;
            if (!method->signature.has_this) return dynamic_error(vm);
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
            if (!overriding) return dynamic_error(vm);
        }
        status = xxemul_dotnet_vm_base_type(vm, owner, &owner);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (!operand && owner && library_find(owner) && xxemul_dotnet_vm_type_is(vm, start, "System.Exception") == 1) {
        static const struct { const char *name, *selector, *signature; } members[] = {
            {"Message", "get_Message", "()System.String"}, {"InnerException", "get_InnerException", "()System.Exception"}};
        for (i = 0; i < sizeof(members) / sizeof(*members); ++i)
            if (!strcmp(name, members[i].name)) {
                xxemul_dotnet_method_info info = {.assembly_name = "mscorlib", .type_name = "System.Exception", .name = members[i].selector,
                                                  .signature = members[i].signature, .selector = members[i].selector, .has_this = 1};
                return bcl_dispatch(h, vm, &info, &receiver, 1, out);
            }
    }
    return owner && strcmp(owner, "System.Object") && strcmp(owner, "System.ValueType") ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : dynamic_error(vm);
}

static xxemul_status dynamic_member_site(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder,
                                         const dynamic_signature *shape, const xxemul_dotnet_value *items, xxemul_dotnet_value *out)
{
    size_t count = binder->index, i, rooted = 0;
    const char *name = binder->name + count + 1, *owner;
    dynamic_operand *operands = host_alloc(h, count * sizeof(*operands));
    xxemul_dotnet_value *boxed = host_alloc(h, count * sizeof(*boxed));
    xxemul_dotnet_root *roots = host_alloc(h, count * sizeof(*roots));
    int is_type = binder->name[0] == 'S';
    xxemul_status status = operands && boxed && roots ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < count && status == XXEMUL_STATUS_OK; ++i) {
        status = dynamic_argument(vm, items[i], shape->parameters + 1 + i, dynamic_flags(binder, i), operands + i, boxed + i, roots + i);
        if (status == XXEMUL_STATUS_OK) ++rooted;
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    owner = operands[0].name;
    if (is_type) {
        const bcl_object *type = lookup(h, vm, (uint32_t)boxed[0].bits);
        owner = type && type->kind == BCL_TYPE ? type->name : NULL;
        if (!owner) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            goto done;
        }
    } else if (!boxed[0].bits) {
        status = dynamic_error(vm);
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
    } else if (binder->channel == DYNAMIC_INVOKE)
        status = dynamic_call(h, vm, binder, owner, is_type, boxed[0], name, operands + 1, boxed + 1, count - 1, out);
    else status = dynamic_member(h, vm, binder, owner, boxed[0], name, count > 1 ? operands + 1 : NULL,
                                 count > 1 ? boxed[1] : object_value(0), out);
done:
    while (rooted) xxemul_dotnet_vm_pop_root(vm, &roots[--rooted]);
    if (operands) host_free(h, operands, count * sizeof(*operands));
    if (boxed) host_free(h, boxed, count * sizeof(*boxed));
    if (roots) host_free(h, roots, count * sizeof(*roots));
    return status;
}

static xxemul_status dynamic_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *target,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                    xxemul_dotnet_value *out)
{
    const bcl_object *site = lookup(h, vm, target->source), *binder;
    dynamic_signature shape;
    xxemul_status status;
    int general = 0;
    if (!site || site->kind != BCL_DYNAMIC || site->channel != DYNAMIC_SITE || !dynamic_shape(vm, m->type_name, &shape) || count != shape.count + 1 || count < 3 ||
        a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT || a[1].bits != site->reference ||
        strcmp(m->type_name, xxemul_dotnet_vm_object_type(vm, target->reference))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    binder = lookup(h, vm, site->source);
    if (!binder || binder->kind != BCL_DYNAMIC) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (binder->channel >= DYNAMIC_WRITE && binder->channel <= DYNAMIC_FORMAT) {
        const bcl_object *receiver = lookup(h, vm, (uint32_t)a[2].bits);
        const char *owner = binder->channel == DYNAMIC_FORMAT ? "System.String" : "System.Console";
        if (a[2].kind != XXEMUL_DOTNET_VALUE_OBJECT || !receiver || receiver->kind != BCL_TYPE) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        general = strcmp(receiver->name, owner) != 0;
    }
    if (general || (binder->channel >= DYNAMIC_INVOKE && binder->channel <= DYNAMIC_EVENT)) {
        bcl_object call = *binder;
        xxemul_dotnet_value result;
        if (general) call.channel = DYNAMIC_INVOKE;
        status = dynamic_member_site(h, vm, &call, &shape, a + 2, &result);
        if (status == XXEMUL_STATUS_OK && shape.result) *out = result;
        return status;
    }
    if (binder->channel == DYNAMIC_FORMAT) {
        xxemul_dotnet_value discarded;
        return dynamic_format(h, vm, binder, shape.parameters + 2, a + 3, count - 3, shape.result ? out : &discarded);
    }
    if (binder->channel == DYNAMIC_WRITE_LINE || binder->channel == DYNAMIC_WRITE) {
        const char *first = shape.parameters[2].name;
        if (!(binder->decoded & 2u) && a[3].kind == XXEMUL_DOTNET_VALUE_OBJECT)
            first = a[3].bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)a[3].bits) : NULL;
        /* A lone dynamic null is ambiguous between string and char[]. */
        if (!first && count == 4) return dynamic_error(vm);
        if (first && !strcmp(first, "System.Char[]"))
            status = dynamic_write_chars(h, vm, binder, shape.parameters + 2, a + 3, count - 3);
        else if (count > 4) {
            xxemul_dotnet_value formatted;
            const char *text;
            size_t size;
            status = dynamic_format(h, vm, binder, shape.parameters + 2, a + 3, count - 3, &formatted);
            if (status != XXEMUL_STATUS_OK) return status;
            text = get_string(vm, formatted, &size);
            status = text ? emit(h, 1, text, size) : XXEMUL_STATUS_DECODE_ERROR;
        } else {
            size_t n;
            char *text;
            status = stringify(h, vm, a[3], &text, &n);
            if (status != XXEMUL_STATUS_OK) return status;
            status = emit(h, 1, text, n);
            host_free(h, text, n + 1);
        }
        if (status == XXEMUL_STATUS_OK && binder->channel == DYNAMIC_WRITE_LINE)
            return emit(h, 1, console_newline, sizeof(console_newline) - 1);
        return status;
    }
    if (binder->channel >= DYNAMIC_PLUS && binder->channel <= DYNAMIC_TRUE && count == 3) {
        xxemul_dotnet_value item = a[2];
        xxemul_dotnet_root root;
        dynamic_operand source;
        const xxemul_dotnet_type *type;
        int handled;
        status = dynamic_operand_read(vm, a[2], shape.parameters + 1, binder->decoded, &source);
        if (status != XXEMUL_STATUS_OK) return status;
        status = dynamic_user_operator(h, vm, binder->channel, &source, 1, out, &type, &handled);
        if (status != XXEMUL_STATUS_OK) return status;
        if (handled) return binder->channel >= DYNAMIC_FALSE ? status : dynamic_box_result(vm, type, out);
        /* ++ would need a conversion back to the class. */
        if (binder->channel != DYNAMIC_INCREMENT && binder->channel != DYNAMIC_DECREMENT) status = dynamic_lower(vm, &source, &item, 0);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, item);
        status = dynamic_unary(vm, binder, &source, out);
        xxemul_dotnet_vm_pop_root(vm, &root);
        return status;
    }
    if (binder->channel == DYNAMIC_CONVERT && count == 3) {
        const xxemul_dotnet_type *type = shape.result;
        dynamic_operand source;
        status = dynamic_operand_read(vm, a[2], shape.parameters + 1, 0, &source);
        if (status != XXEMUL_STATUS_OK) return status;
        if (collection_nullable(type)) {
            xxemul_dotnet_root root;
            xxemul_dotnet_value boxed;
            if (source.name && !source.empty && !source.kind)
                status = dynamic_argument(vm, a[2], shape.parameters + 1, 0, &source, &boxed, &root);
            else {
                /* A number needs no box. */
                xxemul_dotnet_value item, present = value(XXEMUL_DOTNET_VALUE_I4, 1);
                *out = xxemul_dotnet_vm_default_value(vm, type);
                if (!source.name) return XXEMUL_STATUS_OK;
                status = dynamic_convert(vm, &source, type->arguments->name, binder->codec, &item);
                if (status == XXEMUL_STATUS_OK)
                    status = xxemul_dotnet_vm_struct_field(vm, type, out, type->arguments, 1, 1, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                return xxemul_dotnet_vm_struct_field(vm, type, out, &collection_bool, 0, 1, &present);
            }
            if (status != XXEMUL_STATUS_OK) return status;
            status = dynamic_coerce(vm, &source, boxed, type, binder->codec, out);
            xxemul_dotnet_vm_pop_root(vm, &root);
            return status;
        }
        return dynamic_convert_object(vm, &source, a[2], type, binder->codec, out);
    }
    if ((binder->channel >= DYNAMIC_ADD && binder->channel <= DYNAMIC_GREATER_EQUAL) &&
        count == 4)
        return dynamic_binary(h, vm, binder, shape.parameters + 1, a + 2, out);
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
