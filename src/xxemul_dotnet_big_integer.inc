/* SPDX-License-Identifier: MIT */

/* Keep a canonical decimal magnitude with an optional leading minus in an
 * immutable managed string. Copies of the value type can share the string,
 * and a zero-initialized struct with no field is the number zero. */
static const xxemul_dotnet_type big_type = {.element_type = 17, .name = "System.Numerics.BigInteger", .supported = 1};
static const xxemul_dotnet_type big_string = {.element_type = 14, .name = "System.String", .supported = 1};

static xxemul_status big_read(xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver, const char **digits, size_t *length)
{
    xxemul_dotnet_value field;
    xxemul_status status = xxemul_dotnet_vm_struct_field(vm, &big_type, &receiver, &big_string, 0, 0, &field);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!field.bits) {
        *digits = "0";
        *length = 1;
    } else {
        *digits = get_string(vm, field, length);
        if (!*digits || !*length) return XXEMUL_STATUS_DECODE_ERROR;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status big_store(xxemul_dotnet_vm *vm, const char *text, size_t length, xxemul_dotnet_value *out)
{
    xxemul_dotnet_root root;
    xxemul_dotnet_value field;
    xxemul_status status;
    *out = xxemul_dotnet_vm_default_value(vm, &big_type);
    if (length == 1 && *text == '0') return XXEMUL_STATUS_OK;
    status = text_result(vm, text, length, &field);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &root, field);
    status = xxemul_dotnet_vm_struct_field(vm, &big_type, out, &big_string, 0, 1, &field);
    xxemul_dotnet_vm_pop_root(vm, &root);
    return status;
}

static int big_space(char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static xxemul_status big_parse(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value input, xxemul_dotnet_value *out)
{
    size_t length, i;
    const char *s = get_string(vm, input, &length);
    int negative;
    char *text;
    xxemul_status status;
    if (!s) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "value");
    while (length && big_space(*s)) { ++s; --length; }
    while (length && big_space(s[length - 1])) --length;
    negative = length && *s == '-';
    if (negative || (length && *s == '+')) { ++s; --length; }
    for (i = 0; i < length && s[i] >= '0' && s[i] <= '9'; ++i) {}
    if (!length || i != length)
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "The value could not be parsed.", NULL);
    while (length > 1 && *s == '0') { ++s; --length; }
    if (!negative || *s == '0') return big_store(vm, s, length, out);
    text = host_alloc(h, length + 1);
    if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
    text[0] = '-';
    memcpy(text + 1, s, length);
    status = big_store(vm, text, length + 1, out);
    host_free(h, text, length + 1);
    return status;
}

static xxemul_status big_add(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_value *a,
                             xxemul_dotnet_value *out)
{
    const char *x, *y;
    size_t nx, ny, capacity, at;
    int negative, subtract, carry = 0;
    char *text;
    xxemul_status status = big_read(vm, a[0], &x, &nx);
    if (status == XXEMUL_STATUS_OK) status = big_read(vm, a[1], &y, &ny);
    if (status != XXEMUL_STATUS_OK) return status;
    negative = *x == '-';
    subtract = negative != (*y == '-');
    if (negative) { ++x; --nx; }
    if (*y == '-') { ++y; --ny; }
    /* For opposite signs subtract the smaller magnitude from the larger. */
    if (nx < ny || (subtract && nx == ny && memcmp(x, y, nx) < 0)) {
        const char *p = x;
        size_t n = nx;
        x = y; y = p;
        nx = ny; ny = n;
        if (subtract) negative = !negative;
    }
    if (nx > SIZE_MAX - 2) return XXEMUL_STATUS_LIMIT_REACHED;
    at = capacity = nx + 2;
    text = host_alloc(h, capacity);
    if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
    while (nx) {
        int right = ny ? y[--ny] - '0' : 0;
        int digit = x[--nx] - '0' + (subtract ? -right : right) + carry;
        carry = digit < 0 ? -1 : digit >= 10;
        text[--at] = (char)('0' + digit - 10 * carry);
    }
    if (carry) text[--at] = '1';
    while (at + 1 < capacity && text[at] == '0') ++at;
    if (negative && text[at] != '0') text[--at] = '-';
    status = big_store(vm, text + at, capacity - at, out);
    host_free(h, text, capacity);
    return status;
}

static xxemul_status bcl_big_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver,
                                  char **text, size_t *size)
{
    const char *digits;
    xxemul_status status = big_read(vm, receiver, &digits, size);
    if (status != XXEMUL_STATUS_OK) return status;
    *text = host_string(h, digits, *size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static xxemul_status bcl_big_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                  const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *sig = m->signature;
    if (!m->has_this && count == 1 && !strcmp(m->name, "Parse") && !strcmp(sig, "(System.String)System.Numerics.BigInteger"))
        return big_parse(h, vm, a[0], out);
    if (!m->has_this && count == 2 && (!strcmp(m->name, "op_Addition") || !strcmp(m->name, "Add")) &&
        !strcmp(sig, "(System.Numerics.BigInteger,System.Numerics.BigInteger)System.Numerics.BigInteger"))
        return big_add(h, vm, a, out);
    if (!m->has_this && count == 1 && !strcmp(m->name, "op_Implicit")) {
        int64_t number;
        char buffer[32];
        int n;
        if (!strcmp(sig, "(System.UInt64)System.Numerics.BigInteger") || !strcmp(sig, "(System.UInt32)System.Numerics.BigInteger"))
            n = snprintf(buffer, sizeof(buffer), "%" PRIu64, a[0].kind == XXEMUL_DOTNET_VALUE_I4 ? (uint32_t)a[0].bits : a[0].bits);
        else if ((!strcmp(sig, "(System.Int32)System.Numerics.BigInteger") || !strcmp(sig, "(System.Int64)System.Numerics.BigInteger")) &&
                 integer(a[0], &number))
            n = snprintf(buffer, sizeof(buffer), "%" PRId64, number);
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return big_store(vm, buffer, (size_t)n, out);
    }
    if (!m->has_this && !count && !strcmp(sig, "()System.Numerics.BigInteger")) {
        if (!strcmp(m->name, "get_Zero")) return big_store(vm, "0", 1, out);
        if (!strcmp(m->name, "get_One")) return big_store(vm, "1", 1, out);
        if (!strcmp(m->name, "get_MinusOne")) return big_store(vm, "-1", 2, out);
    }
    if (m->has_this && count == 1 && !strcmp(m->name, "ToString") && !strcmp(sig, "()System.String")) {
        const char *digits;
        size_t length;
        xxemul_status status = big_read(vm, a[0], &digits, &length);
        return status == XXEMUL_STATUS_OK ? text_result(vm, digits, length, out) : status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
