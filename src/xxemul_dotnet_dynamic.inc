/* SPDX-License-Identifier: MIT */

/* Roslyn emits a static CallSite<T> per dynamic expression. The binder
 * describes the operation. The target delegate belongs to one site and
 * evaluates the operands anew on each call, including after a GC. */
enum { DYNAMIC_ARGUMENT, DYNAMIC_ADD, DYNAMIC_LEFT_SHIFT, DYNAMIC_RIGHT_SHIFT,
       DYNAMIC_SUBTRACT, DYNAMIC_MULTIPLY, DYNAMIC_DIVIDE, DYNAMIC_REMAINDER,
       DYNAMIC_AND, DYNAMIC_OR, DYNAMIC_XOR,
       DYNAMIC_EQUAL, DYNAMIC_NOT_EQUAL, DYNAMIC_LESS, DYNAMIC_GREATER, DYNAMIC_LESS_EQUAL, DYNAMIC_GREATER_EQUAL,
       DYNAMIC_PLUS, DYNAMIC_NEGATE, DYNAMIC_NOT, DYNAMIC_COMPLEMENT, DYNAMIC_INCREMENT, DYNAMIC_DECREMENT, DYNAMIC_FALSE, DYNAMIC_TRUE,
       DYNAMIC_WRITE, DYNAMIC_WRITE_LINE, DYNAMIC_FORMAT, DYNAMIC_CONVERT, DYNAMIC_SITE, DYNAMIC_TARGET };
enum { DYNAMIC_TYPED = 1, DYNAMIC_CONSTANT = 2, DYNAMIC_STATIC = 32 };
enum { DYNAMIC_CHECKED = 1, DYNAMIC_LOGICAL = 8, DYNAMIC_EXPLICIT = 16 };

static int dynamic_arguments(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value array, size_t expected, int invoke,
                             unsigned *flags)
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
        if (!!(info->codec & DYNAMIC_STATIC) != (invoke && !i)) return 0;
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
    const char *type = "System.Runtime.CompilerServices.CallSiteBinder";
    if (m->has_this || !count || a[0].kind != XXEMUL_DOTNET_VALUE_I4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "Microsoft.CSharp.RuntimeBinder.CSharpArgumentInfo")) {
        if (strcmp(m->name, "Create") || count != 2 || a[1].bits ||
            (a[0].bits > 3 && a[0].bits != 33)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type = m->type_name;
        operation = DYNAMIC_ARGUMENT;
    } else if (strcmp(m->type_name, "Microsoft.CSharp.RuntimeBinder.Binder")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else if (!strcmp(m->name, "BinaryOperation") && count == 4 &&
             (a[0].bits <= 1 || ((a[0].bits & ~UINT64_C(1)) == DYNAMIC_LOGICAL && (a[1].bits == 2 || a[1].bits == 36))) &&
             a[1].kind == XXEMUL_DOTNET_VALUE_I4 && dynamic_arguments(h, vm, a[3], 2, 0, &flags)) {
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
               a[1].kind == XXEMUL_DOTNET_VALUE_I4 && dynamic_arguments(h, vm, a[3], 1, 0, &flags)) {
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
    } else if (!strcmp(m->name, "InvokeMember") && count == 5 && (a[0].bits == 256 || !a[0].bits) && !a[2].bits &&
               a[4].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
               xxemul_dotnet_vm_array_length(vm, (uint32_t)a[4].bits, &arity) == XXEMUL_STATUS_OK &&
               arity >= 2 && arity < 1024 && dynamic_arguments(h, vm, a[4], arity, 1, &flags)) {
        size_t n;
        const char *name = get_string(vm, a[1], &n);
        if (name && n == 6 && !memcmp(name, "Format", 6)) operation = DYNAMIC_FORMAT;
        /* Discarded console calls use Action or a synthesized delegate
         * beyond its arity. dynamic_site validates both delegate shapes. */
        else if (!a[0].bits) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        else if (name && n == 9 && !memcmp(name, "WriteLine", 9)) operation = DYNAMIC_WRITE_LINE;
        else if (name && n == 5 && !memcmp(name, "Write", 5)) operation = DYNAMIC_WRITE;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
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
    if (operation == DYNAMIC_WRITE_LINE || operation == DYNAMIC_WRITE || operation == DYNAMIC_FORMAT) record->index = arity;
    if (operation == DYNAMIC_CONVERT) record->source = (uint32_t)a[1].bits;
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
    if (binder->channel >= DYNAMIC_ADD && binder->channel <= DYNAMIC_GREATER_EQUAL) {
        if (delegate->argument_count != 4 || !collection_type_is(delegate->name, "System.Func`4") ||
            strcmp(delegate->arguments[3].name, "System.Object")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel >= DYNAMIC_PLUS && binder->channel <= DYNAMIC_TRUE) {
        if (delegate->argument_count != 3 || !collection_type_is(delegate->name, "System.Func`3") ||
            strcmp(delegate->arguments[2].name, binder->channel >= DYNAMIC_FALSE ? "System.Boolean" : "System.Object"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel == DYNAMIC_WRITE_LINE || binder->channel == DYNAMIC_WRITE || binder->channel == DYNAMIC_FORMAT) {
        int returns = !binder->codec;
        unsigned arity = (unsigned)binder->index + 1 + returns;
        char expected[32];
        snprintf(expected, sizeof(expected), "System.%s`%u", returns ? "Func" : "Action", arity);
        if (delegate->argument_count != arity || strcmp(delegate->arguments[1].name, "System.Type") ||
            (returns && strcmp(delegate->arguments[arity - 1].name, "System.Object")) ||
            (!collection_type_is(delegate->name, expected) &&
             xxemul_dotnet_vm_type_is(vm, delegate->name, "System.MulticastDelegate") != 1))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (binder->channel == DYNAMIC_CONVERT) {
        const bcl_object *destination = lookup(h, vm, binder->source);
        if (delegate->argument_count != 3 || !collection_type_is(delegate->name, "System.Func`3") ||
            strcmp(delegate->arguments[1].name, "System.Object") || !destination || destination->kind != BCL_TYPE ||
            strcmp(delegate->arguments[2].name, destination->name))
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
    if (!(flags & DYNAMIC_EXPLICIT) && (xxemul_dotnet_vm_enum_kind(vm, name) || !dynamic_implicit(source, to)))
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

static xxemul_status dynamic_binary(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *binder,
                                 const xxemul_dotnet_type *types, const xxemul_dotnet_value *items, xxemul_dotnet_value *out)
{
    dynamic_operand left, right;
    xxemul_status status = dynamic_operand_read(vm, items[0], types, binder->decoded & 0xffu, &left);
    if (status != XXEMUL_STATUS_OK) return status;
    status = dynamic_operand_read(vm, items[1], types + 1, binder->decoded >> 8, &right);
    if (status != XXEMUL_STATUS_OK) return status;
    if (binder->codec & DYNAMIC_LOGICAL) {
        /* Roslyn branches on IsFalse / IsTrue before evaluating the RHS.
         * Only the path where both operands are evaluated reaches here. */
        xxemul_dotnet_value x, y;
        uint32_t reference;
        status = dynamic_convert(vm, &left, "System.Boolean", 0, &x);
        if (status != XXEMUL_STATUS_OK) return status;
        status = dynamic_convert(vm, &right, "System.Boolean", 0, &y);
        if (status != XXEMUL_STATUS_OK) return status;
        x.bits = binder->channel == DYNAMIC_AND ? x.bits && y.bits : x.bits || y.bits;
        status = xxemul_dotnet_vm_box(vm, "System.Boolean", x, &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }
    if ((left.enumeration || right.enumeration) && (binder->channel == DYNAMIC_SUBTRACT || binder->channel >= DYNAMIC_AND))
        return dynamic_enum_binary(vm, left, right, binder->channel, binder->codec & DYNAMIC_CHECKED, out);
    if (binder->channel >= DYNAMIC_AND && binder->channel <= DYNAMIC_NOT_EQUAL &&
        ((left.name && !strcmp(left.name, "System.Boolean")) || (right.name && !strcmp(right.name, "System.Boolean"))))
        return dynamic_boolean(vm, &left, &right, binder->channel, out);
    if ((binder->channel == DYNAMIC_EQUAL || binder->channel == DYNAMIC_NOT_EQUAL) &&
        !left.kind && !right.kind && items[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        items[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        int unequal = binder->channel == DYNAMIC_NOT_EQUAL;
        uint32_t reference;
        xxemul_dotnet_value result;
        /* Use the binder operand types. A string passed as a static object
         * selects reference equality even if both values are strings. */
        if (left.name && right.name && !strcmp(left.name, "System.String") && !strcmp(right.name, "System.String")) {
            int handled;
            status = string_dispatch(h, vm, unequal ? METHOD_op_Inequality : METHOD_op_Equality,
                                     "(System.String,System.String)System.Boolean", items, 2, &result, &handled);
            if (status != XXEMUL_STATUS_OK) return status;
        } else {
            if ((left.name && xxemul_dotnet_vm_type_is(vm, left.name, "System.ValueType") > 0) ||
                (right.name && xxemul_dotnet_vm_type_is(vm, right.name, "System.ValueType") > 0) ||
                (left.name && right.name && xxemul_dotnet_vm_type_is(vm, left.name, right.name) <= 0 &&
                 xxemul_dotnet_vm_type_is(vm, right.name, left.name) <= 0)) return dynamic_error(vm);
            result = value(XXEMUL_DOTNET_VALUE_I4, (items[0].bits == items[1].bits) != unequal);
        }
        status = xxemul_dotnet_vm_box(vm, "System.Boolean", result, &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }
    if (binder->channel == DYNAMIC_LEFT_SHIFT || binder->channel == DYNAMIC_RIGHT_SHIFT)
        return dynamic_shift(vm, &left, &right, binder->channel == DYNAMIC_LEFT_SHIFT, out);
    if (binder->channel >= DYNAMIC_EQUAL && binder->channel <= DYNAMIC_GREATER_EQUAL)
        return dynamic_compare(vm, &left, &right, binder->channel, out);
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
         * selects the provider overload. Two untyped nulls are ambiguous. */
        if (!first && items[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
            if (!(binder->decoded & 4u) && !items[1].bits) return dynamic_error(vm);
            provider = binder->decoded & 4u ? !strcmp(types[1].name, "System.String") : get_string(vm, items[1], NULL) != NULL;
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

static xxemul_status dynamic_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *target,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                    xxemul_dotnet_value *out)
{
    const bcl_object *site = lookup(h, vm, target->source), *binder;
    const xxemul_dotnet_type *delegate = xxemul_dotnet_vm_closed_type(vm, m->type_name);
    xxemul_status status;
    if (!site || site->kind != BCL_DYNAMIC || site->channel != DYNAMIC_SITE || !delegate || count < 3 ||
        a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT || a[1].bits != site->reference ||
        strcmp(m->type_name, xxemul_dotnet_vm_object_type(vm, target->reference))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    binder = lookup(h, vm, site->source);
    if (!binder || binder->kind != BCL_DYNAMIC) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (binder->channel == DYNAMIC_FORMAT && count == binder->index + 2 && count == delegate->argument_count + !!binder->codec) {
        const bcl_object *receiver = lookup(h, vm, (uint32_t)a[2].bits);
        xxemul_dotnet_value discarded;
        if (a[2].kind != XXEMUL_DOTNET_VALUE_OBJECT || !receiver || receiver->kind != BCL_TYPE || strcmp(receiver->name, "System.String"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return dynamic_format(h, vm, binder, delegate->arguments + 2, a + 3, count - 3, binder->codec ? &discarded : out);
    }
    if ((binder->channel == DYNAMIC_WRITE_LINE || binder->channel == DYNAMIC_WRITE) &&
        count == binder->index + 2 && count == delegate->argument_count + 1u) {
        const bcl_object *receiver = lookup(h, vm, (uint32_t)a[2].bits);
        const char *first = delegate->arguments[2].name;
        if (a[2].kind != XXEMUL_DOTNET_VALUE_OBJECT || !receiver || receiver->kind != BCL_TYPE || strcmp(receiver->name, "System.Console"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!(binder->decoded & 2u) && a[3].kind == XXEMUL_DOTNET_VALUE_OBJECT)
            first = a[3].bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)a[3].bits) : NULL;
        /* A lone dynamic null is ambiguous between string and char[]. */
        if (!first && count == 4) return dynamic_error(vm);
        if (first && !strcmp(first, "System.Char[]"))
            status = dynamic_write_chars(h, vm, binder, delegate->arguments + 2, a + 3, count - 3);
        else if (count > 4) {
            xxemul_dotnet_value formatted;
            const char *text;
            size_t size;
            status = dynamic_format(h, vm, binder, delegate->arguments + 2, a + 3, count - 3, &formatted);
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
    if (binder->channel >= DYNAMIC_PLUS && binder->channel <= DYNAMIC_TRUE && count == 3 && delegate->argument_count == 3) {
        dynamic_operand source;
        status = dynamic_operand_read(vm, a[2], delegate->arguments + 1, binder->decoded, &source);
        if (status != XXEMUL_STATUS_OK) return status;
        return dynamic_unary(vm, binder, &source, out);
    }
    if (binder->channel == DYNAMIC_CONVERT && count == 3 && delegate->argument_count == 3) {
        const xxemul_dotnet_type *type = delegate->arguments + 2;
        dynamic_operand source;
        status = dynamic_operand_read(vm, a[2], delegate->arguments + 1, 0, &source);
        if (status != XXEMUL_STATUS_OK) return status;
        if (collection_nullable(type)) {
            xxemul_dotnet_value item, present = value(XXEMUL_DOTNET_VALUE_I4, 1);
            *out = xxemul_dotnet_vm_default_value(vm, type);
            if (!source.name) return XXEMUL_STATUS_OK;
            status = dynamic_convert(vm, &source, type->arguments->name, binder->codec, &item);
            if (status == XXEMUL_STATUS_OK)
                status = xxemul_dotnet_vm_struct_field(vm, type, out, type->arguments, 1, 1, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            return xxemul_dotnet_vm_struct_field(vm, type, out, &collection_bool, 0, 1, &present);
        }
        return dynamic_convert(vm, &source, type->name, binder->codec, out);
    }
    if ((binder->channel >= DYNAMIC_ADD && binder->channel <= DYNAMIC_GREATER_EQUAL) &&
        count == 4 && delegate->argument_count == 4)
        return dynamic_binary(h, vm, binder, delegate->arguments + 1, a + 2, out);
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
