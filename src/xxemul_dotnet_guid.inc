/* SPDX-License-Identifier: MIT */

static const char guid_formats[] = "Format String can be only \"D\", \"d\", \"N\", \"n\", \"P\", \"p\", \"B\", \"b\", \"X\" or \"x\".";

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
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", guid_formats, NULL);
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

/* Store all fields. The first field materializes the value, so the root
 * follows it before the second one is added. */
static xxemul_status guid_create(xxemul_dotnet_vm *vm, const uint8_t bytes[16], xxemul_dotnet_value *result, xxemul_dotnet_root *root)
{
    xxemul_status status = XXEMUL_STATUS_OK;
    unsigned field, i;
    for (field = 0; field < 2 && status == XXEMUL_STATUS_OK; ++field) {
        xxemul_dotnet_value word = value(XXEMUL_DOTNET_VALUE_I8, 0);
        for (i = 0; i < 8; ++i) word.bits |= (uint64_t)bytes[field * 8 + i] << (8 * i);
        status = xxemul_dotnet_vm_struct_field(vm, &guid_type, result, &clock_i8, field, 1, &word);
        root->value = *result;
    }
    return status;
}

static xxemul_status guid_order(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, xxemul_dotnet_value right, int32_t *order)
{
    uint8_t a[16], b[16];
    int compared;
    xxemul_status status = guid_fields(vm, &left, a, 0);
    if (status == XXEMUL_STATUS_OK) status = guid_fields(vm, &right, b, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    compared = memcmp(a, b, 16);
    *order = (compared > 0) - (compared < 0);
    return XXEMUL_STATUS_OK;
}

static xxemul_status guid_hash(xxemul_dotnet_vm *vm, xxemul_dotnet_value item, uint32_t *hash)
{
    uint8_t b[16];
    xxemul_status status = guid_fields(vm, &item, b, 0);
    if (status != XXEMUL_STATUS_OK) return status;
    *hash = ((uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]) ^
            ((uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 8 | b[7]) ^ ((uint32_t)b[10] << 24 | b[15]);
    return XXEMUL_STATUS_OK;
}

/* Version 4. The bits come from the clock and a counter. */
static void guid_random(xxemul_dotnet_vm *vm, uint8_t bytes[16])
{
    xxemul_dotnet_bcl_host *h = xxemul_dotnet_vm_bcl_context(vm);
    struct timespec now = {0, 0};
    uint64_t state, mixed;
    unsigned i;
    utility_wall_clock(&now);
    state = (uint64_t)now.tv_sec * UINT64_C(1000000007) + (uint64_t)now.tv_nsec + (h ? ++h->guid_count * UINT64_C(0x9e3779b97f4a7c15) : 0);
    for (i = 0; i < 16; ++i) {
        if (i % 8 == 0) {
            state += UINT64_C(0x9e3779b97f4a7c15);
            mixed = (state ^ (state >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
            mixed = (mixed ^ (mixed >> 27)) * UINT64_C(0x94d049bb133111eb);
            mixed ^= mixed >> 31;
        }
        bytes[i] = (uint8_t)(mixed >> (i % 8 * 8));
    }
    bytes[6] = (uint8_t)(0x40 | (bytes[6] & 15));
    bytes[8] = (uint8_t)(0x80 | (bytes[8] & 63));
}

static const char guid_unknown[] = "Unrecognized Guid format.", guid_overflow[] = "Value was either too large or too small for a UInt32.";

static xxemul_status guid_fail(xxemul_dotnet_vm *vm, const char *error)
{
    return xxemul_dotnet_vm_raise_detail(vm, error == guid_overflow ? "System.OverflowException" : "System.FormatException", error, NULL);
}

/* Hexadecimal digits with an optional sign and prefix. The text may end early. */
static const char *guid_number(const char *text, size_t length, uint64_t *number, size_t *used)
{
    size_t at = 0, digits = 0;
    *number = 0;
    if (length && text[0] == '-') return guid_unknown;
    if (length && text[0] == '+') ++at;
    if (at + 1 < length && text[at] == '0' && (text[at + 1] | 32) == 'x') at += 2;
    for (; at < length && everyday_digit(text[at]) < 16; ++at, ++digits) {
        if (*number >> 28) return guid_overflow;
        *number = *number << 4 | everyday_digit(text[at]);
    }
    *used = at;
    return digits ? NULL : "Could not find any recognizable digits.";
}

/* {0xdddddddd,0xdddd,0xdddd,{0xdd,0xdd,0xdd,0xdd,0xdd,0xdd,0xdd,0xdd}} without white space. */
static const char *guid_parse_hex(const char *text, size_t length, uint8_t bytes[16])
{
    size_t at = 1, end, used;
    unsigned i;
    for (i = 0; i < 11; ++i) {
        const char *error;
        uint64_t number;
        if (i == 3) {
            if (at >= length || text[at] != '{') return "Expected {0xdddddddd, etc}.";
            ++at;
        }
        if (at + 1 >= length || text[at] != '0' || (text[at + 1] | 32) != 'x') return "Expected hex 0x in '{0}'.";
        at += 2;
        for (end = at; end < length && text[end] != (i < 10 ? ',' : '}'); ++end) {}
        if (end == length || end == at) return i < 10 ?
            "Could not find a comma, or the length between the previous token and the comma was zero (i.e., '0x,'etc.)." :
            "Could not find a brace, or the length between the previous token and the brace was zero (i.e., '0x,'etc.).";
        error = guid_number(text + at, end - at, &number, &used);
        if (error) return error;
        if (used != end - at) return guid_unknown;
        if (i >= 3 && number > 255) return "Value was either too large or too small for an unsigned byte.";
        if (!i) {
            bytes[0] = (uint8_t)(number >> 24);
            bytes[1] = (uint8_t)(number >> 16);
            bytes[2] = (uint8_t)(number >> 8);
            bytes[3] = (uint8_t)number;
        } else if (i < 3) {
            bytes[2 + 2 * i] = (uint8_t)(number >> 8);
            bytes[3 + 2 * i] = (uint8_t)number;
        } else bytes[5 + i] = (uint8_t)number;
        at = end + 1;
    }
    if (at >= length || text[at] != '}') return "Could not find the ending brace.";
    return at + 1 == length ? NULL : "Additional non-parsable characters are at the end of the string.";
}

/* Returns an error or NULL. The kind is n, d, b, p or x, 0 takes every form. */
static const char *guid_parse(const char *text, size_t length, char kind, uint8_t bytes[16])
{
    static const uint8_t begins[] = {0, 9, 14, 19, 24, 28}, lengths[] = {8, 4, 4, 4, 4, 8};
    static const char digits[] = "Guid should contain 32 digits with 4 dashes (xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx).";
    int dashes, brace, parenthesis;
    size_t i, j, used, at = 0;
    while (length && number_white_space(*text)) { ++text; --length; }
    while (length && number_white_space(text[length - 1])) --length;
    if (!length) return guid_unknown;
    dashes = memchr(text, '-', length) != NULL;
    brace = memchr(text, '{', length) != NULL;
    parenthesis = memchr(text, '(', length) != NULL;
    if (kind && (dashes != (kind == 'd' || kind == 'b' || kind == 'p') || brace != (kind == 'b' || kind == 'x') || parenthesis != (kind == 'p')))
        return guid_unknown;
    if (dashes) {
        if (text[0] == '{' || text[0] == '(') {
            if (length != 38 || text[37] != (text[0] == '{' ? '}' : ')')) return digits;
            ++text;
        } else if (length != 36) return digits;
        if (text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') return "Dashes are in the wrong position for GUID parsing.";
        for (i = 0; i < 6; ++i) {
            uint64_t number;
            const char *error = guid_number(text + begins[i], lengths[i], &number, &used);
            if (error) return error;
            if (used != lengths[i]) return guid_unknown;
            for (j = lengths[i] / 2; j-- > 0; number >>= 8) bytes[at + j] = (uint8_t)number;
            at += lengths[i] / 2;
        }
        return NULL;
    }
    if (brace) {
        char packed[256];
        for (i = 0; i < length; ++i) if (!number_white_space(text[i])) {
            if (at == sizeof(packed)) return "Additional non-parsable characters are at the end of the string.";
            packed[at++] = text[i];
        }
        if (packed[0] != '{') return "Expected {0xdddddddd, etc}.";
        return guid_parse_hex(packed, at, bytes);
    }
    if (length != 32) return digits;
    for (i = 0; i < 32; ++i) {
        unsigned digit = everyday_digit(text[i]);
        if (digit > 15) return "Guid string should only contain hexadecimal characters.";
        bytes[i / 2] = (uint8_t)(i & 1 ? bytes[i / 2] | digit : digit << 4);
    }
    return NULL;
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
    int attempt = !strncmp(name, "TryParse", 8), exact = strstr(name, "ParseExact") != NULL;
    if (!m->has_this && (attempt || !strncmp(name, "Parse", 5)) && count == 1u + (unsigned)exact + (unsigned)attempt) {
        size_t length = 0, format_length = 0;
        const char *text = get_string(vm, a[0], &length), *format = exact ? get_string(vm, a[1], &format_length) : NULL, *error;
        char kind = format_length == 1 ? (char)(format[0] | 32) : 0;
        *out = xxemul_dotnet_vm_default_value(vm, &guid_type);
        if (!text || (exact && !format)) {
            if (!attempt) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", text ? "format" : "input");
            error = "";
        } else {
            if (exact && (!kind || !strchr("ndbpx", kind))) return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", guid_formats, NULL);
            error = guid_parse(text, length, kind, bytes);
            if (error == guid_overflow) error = guid_unknown; /* Only the constructor lets it out. */
            if (error && !attempt) return guid_fail(vm, error);
        }
        if (!error) {
            xxemul_dotnet_root root;
            xxemul_dotnet_vm_push_root(vm, &root, *out);
            status = guid_create(vm, bytes, out, &root);
            xxemul_dotnet_vm_pop_root(vm, &root);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (!attempt) return XXEMUL_STATUS_OK;
        status = xxemul_dotnet_vm_write_reference(vm, a[count - 1], *out);
        *out = value(XXEMUL_DOTNET_VALUE_I4, error == NULL);
        return status;
    }
    if (!m->has_this && !count && !strcmp(name, "NewGuid")) {
        xxemul_dotnet_root root;
        guid_random(vm, bytes);
        *out = xxemul_dotnet_vm_default_value(vm, &guid_type);
        xxemul_dotnet_vm_push_root(vm, &root, *out);
        status = guid_create(vm, bytes, out, &root);
        xxemul_dotnet_vm_pop_root(vm, &root);
        return status;
    }
    if (m->has_this && !strcmp(name, ".ctor") && count >= 2) {
        receiver = a[0];
        if (!strcmp(sig, "(System.String)System.Void")) {
            size_t length;
            const char *text = get_string(vm, a[1], &length), *error;
            if (!text) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "g");
            error = guid_parse(text, length, 0, bytes);
            if (error) return guid_fail(vm, error);
        } else if (count == 2 || count == 5) {
            uint8_t *tail = count == 2 ? right : bytes + 8;
            size_t want = count == 2 ? 16 : 8, length;
            if (!a[count - 1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", count == 2 ? "b" : "d");
            status = xxemul_dotnet_vm_array_length(vm, (uint32_t)a[count - 1].bits, &length);
            if (status != XXEMUL_STATUS_OK) return status;
            if (length != want) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", count == 2 ?
                "Byte array for GUID must be exactly 16 bytes long." : "Byte array for GUID must be exactly 8 bytes long.", NULL);
            for (i = 0; i < want; ++i) {
                xxemul_dotnet_value item;
                status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[count - 1].bits, i, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                tail[i] = (uint8_t)item.bits;
            }
            if (count == 2) for (i = 0; i < 16; ++i) bytes[little_endian[i]] = right[i];
        } else if (count == 12) for (i = 0; i < 8; ++i) bytes[8 + i] = (uint8_t)a[4 + i].bits;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count >= 5) {
            for (i = 0; i < 4; ++i) bytes[i] = (uint8_t)(a[1].bits >> (24 - 8 * i));
            for (i = 0; i < 2; ++i) {
                bytes[4 + i] = (uint8_t)(a[2].bits >> (8 - 8 * i));
                bytes[6 + i] = (uint8_t)(a[3].bits >> (8 - 8 * i));
            }
        }
        return guid_fields(vm, &receiver, bytes, 1);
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
    if (m->has_this && count == 1 && !strcmp(name, "GetHashCode")) {
        uint32_t hash;
        status = guid_hash(vm, receiver, &hash);
        *out = value(XXEMUL_DOTNET_VALUE_I4, hash);
        return status;
    }
    if (m->has_this && count == 2 && (!strcmp(name, "CompareTo") || (!strcmp(name, "Equals") && !strcmp(sig, "(System.Object)System.Boolean")))) {
        int compare = name[0] == 'C', boxed = !strncmp(sig, "(System.Object)", 15);
        xxemul_dotnet_value other = a[1];
        int32_t order;
        if (boxed) {
            const char *type = other.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)other.bits) : NULL;
            if (!type || strcmp(type, "System.Guid")) {
                if (compare && type) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Object must be of type GUID.", NULL);
                *out = value(XXEMUL_DOTNET_VALUE_I4, compare);
                return XXEMUL_STATUS_OK;
            }
        }
        status = guid_order(vm, receiver, other, &order);
        *out = value(XXEMUL_DOTNET_VALUE_I4, compare ? (uint32_t)order : (uint32_t)(order == 0));
        return status;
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
}
