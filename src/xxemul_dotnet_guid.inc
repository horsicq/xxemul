/* SPDX-License-Identifier: MIT */

static const xxemul_dotnet_type guid_type = {.element_type = 17, .name = "System.Guid", .supported = 1};

static xxemul_status guid_fields(xxemul_dotnet_vm *vm, xxemul_dotnet_value *receiver,
                                uint8_t bytes[16], int store)
{
    unsigned field, i;
    for (field = 0; field < 2; ++field) {
        xxemul_dotnet_value word = value(XXEMUL_DOTNET_VALUE_I8, 0);
        xxemul_status status;
        if (store)
            for (i = 0; i < 8; ++i) word.bits |= (uint64_t)bytes[field * 8 + i] << (8 * i);
        status = xxemul_dotnet_vm_struct_field(vm, &guid_type, receiver, &clock_i8, field, store, &word);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!store)
            for (i = 0; i < 8; ++i) bytes[field * 8 + i] = (uint8_t)(word.bits >> (8 * i));
    }
    return XXEMUL_STATUS_OK;
}

/* X is the longest representation: 32 digits, eleven 0x prefixes,
 * ten commas and four braces. The fields are already in display order. */
enum { GUID_TEXT_CAPACITY = 68 };

static xxemul_status guid_format(xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver, const char *specifier,
                                 size_t length, char text[GUID_TEXT_CAPACITY], size_t *written)
{
    static const char digits[] = "0123456789abcdef";
    uint8_t bytes[16];
    char format = length ? (char)(specifier[0] | 32) : 'd', *at = text;
    xxemul_status status;
    size_t i;
    if (length > 1 || (format != 'n' && format != 'd' && format != 'b' && format != 'p' && format != 'x'))
        goto invalid_format;
    status = guid_fields(vm, &receiver, bytes, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    if (format == 'b' || format == 'x') *at++ = '{';
    if (format == 'p') *at++ = '(';
    for (i = 0; i < sizeof(bytes); ++i) {
        if (format == 'x') {
            if (!i || i == 4 || i == 6 || i >= 8) {
                if (i) *at++ = ',';
                if (i == 8) *at++ = '{';
                *at++ = '0';
                *at++ = 'x';
            }
        } else if (format != 'n' && (i == 4 || i == 6 || i == 8 || i == 10)) *at++ = '-';
        *at++ = digits[bytes[i] >> 4];
        *at++ = digits[bytes[i] & 15];
    }
    if (format == 'x') *at++ = '}';
    if (format == 'b' || format == 'x') *at++ = '}';
    if (format == 'p') *at++ = ')';
    *written = (size_t)(at - text);
    return XXEMUL_STATUS_OK;
invalid_format:
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException",
        "Format String can be only \"D\", \"d\", \"N\", \"n\", \"P\", \"p\", \"B\", \"b\", \"X\" or \"x\".", NULL);
}

static xxemul_status bcl_guid_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver,
                                     const char *specifier, size_t length, char **text, size_t *size)
{
    char buffer[GUID_TEXT_CAPACITY];
    xxemul_status status = guid_format(vm, receiver, specifier, length, buffer, size);
    if (status != XXEMUL_STATUS_OK) return status;
    *text = host_string(h, buffer, *size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static xxemul_status bcl_guid_call(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                   const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    static const uint8_t little_endian[] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    const char *name = m->name, *sig = m->signature;
    uint8_t bytes[16], right[16];
    xxemul_dotnet_value receiver;
    xxemul_status status;
    size_t i;
    if (!m->has_this && count == 1 && !strcmp(name, "Parse") && !strcmp(sig, "(System.String)System.Guid")) {
        size_t length, at = 0;
        const char *text = get_string(vm, a[0], &length);
        int dashed;
        if (!text) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "input");
        while (length && number_white_space(*text)) { ++text; --length; }
        while (length && number_white_space(text[length - 1])) --length;
        if (length >= 2 && ((text[0] == '{' && text[length - 1] == '}') ||
                           (text[0] == '(' && text[length - 1] == ')'))) {
            if (length > 38) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            ++text;
            length -= 2;
        }
        dashed = length == 36;
        if (!dashed && length != 32) goto invalid;
        for (i = 0; i < sizeof(bytes); ++i) {
            unsigned high, low;
            if (dashed && (i == 4 || i == 6 || i == 8 || i == 10) && text[at++] != '-') goto invalid;
            high = everyday_digit(text[at++]);
            low = everyday_digit(text[at++]);
            if (high > 15 || low > 15) goto invalid;
            bytes[i] = (uint8_t)(high * 16 + low);
        }
        *out = xxemul_dotnet_vm_default_value(vm, &guid_type);
        {
            xxemul_dotnet_root root;
            xxemul_dotnet_vm_push_root(vm, &root, *out);
            /* The first field materializes the value. Root that storage
             * before adding the second field. */
            for (i = 0; i < 2; ++i) {
                xxemul_dotnet_value word = value(XXEMUL_DOTNET_VALUE_I8, 0);
                unsigned j;
                for (j = 0; j < 8; ++j) word.bits |= (uint64_t)bytes[i * 8 + j] << (8 * j);
                status = xxemul_dotnet_vm_struct_field(vm, &guid_type, out, &clock_i8, i, 1, &word);
                root.value = *out;
                if (status != XXEMUL_STATUS_OK) break;
            }
            xxemul_dotnet_vm_pop_root(vm, &root);
        }
        return status;
    }
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    receiver = a[0];
    if (m->has_this && !strcmp(name, "ToString") && ((count == 1 && !strcmp(sig, "()System.String")) ||
         (count == 2 && !strcmp(sig, "(System.String)System.String")) ||
         (count == 3 && !strcmp(sig, "(System.String,System.IFormatProvider)System.String")))) {
        char text[GUID_TEXT_CAPACITY];
        size_t length = 0, written;
        const char *specifier = NULL;
        if (count > 1 && a[1].bits) {
            specifier = get_string(vm, a[1], &length);
            if (!specifier) return XXEMUL_STATUS_DECODE_ERROR;
        }
        status = guid_format(vm, receiver, specifier, length, text, &written);
        return status == XXEMUL_STATUS_OK ? text_result(vm, text, written, out) : status;
    }
    if (m->has_this && count == 1 && !strcmp(name, "ToByteArray") && !strcmp(sig, "()System.Byte[]")) {
        status = guid_fields(vm, &receiver, bytes, 0);
        if (status != XXEMUL_STATUS_OK) return status;
        for (i = 0; i < sizeof(bytes); ++i) right[i] = bytes[little_endian[i]];
        return bytes_result(vm, right, sizeof(right), out);
    }
    if (count == 2 && ((m->has_this && !strcmp(name, "Equals") && !strcmp(sig, "(System.Guid)System.Boolean")) ||
        (!m->has_this && (!strcmp(name, "op_Equality") || !strcmp(name, "op_Inequality")) &&
         !strcmp(sig, "(System.Guid,System.Guid)System.Boolean")))) {
        xxemul_dotnet_value other = a[1];
        status = guid_fields(vm, &receiver, bytes, 0);
        if (status == XXEMUL_STATUS_OK) status = guid_fields(vm, &other, right, 0);
        if (status == XXEMUL_STATUS_OK)
            *out = value(XXEMUL_DOTNET_VALUE_I4, (memcmp(bytes, right, sizeof(bytes)) == 0) != !strcmp(name, "op_Inequality"));
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
invalid:
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Unrecognized Guid format.", NULL);
}
