/* SPDX-License-Identifier: MIT */

/* The guest Framework targets here expose little-endian bytes on any host. */
static xxemul_status bcl_bit_converter(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                      size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    char parameter[20], expected[64];
    uint64_t bits = 0;
    int64_t first = 0, amount = 0;
    size_t i, width, length;
    uint8_t kind, *bytes;
    xxemul_status status;
    if (m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!count && !strcmp(name, "get_IsLittleEndian") && !strcmp(sig, "()System.Boolean")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "DoubleToInt64Bits") && !strcmp(sig, "(System.Double)System.Int64")) {
        *out = value(XXEMUL_DOTNET_VALUE_I8, a[0].bits);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "Int64BitsToDouble") && !strcmp(sig, "(System.Int64)System.Double")) {
        *out = value(XXEMUL_DOTNET_VALUE_F, a[0].bits);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "GetBytes")) {
        const char *end = strchr(sig, ')');
        uint8_t raw[8];
        if (!end || end <= sig + 1 || (size_t)(end - sig) > sizeof(parameter) || strcmp(end + 1, "System.Byte[]"))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        memcpy(parameter, sig + 1, (size_t)(end - sig - 1));
        parameter[end - sig - 1] = 0;
        kind = xxemul_dotnet_primitive_type(parameter);
        if (kind < 2 || kind > 13 || kind == 4 || kind == 5) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        width = kind == 2 ? 1u : primitive_integer_width(kind, vm) / 8u;
        bits = a[0].bits;
        if (kind == 2) bits = !!bits;
        if (kind == 12) {
            float single = (float)everyday_number(a[0]);
            uint32_t packed;
            memcpy(&packed, &single, sizeof(packed));
            bits = packed;
            width = 4;
        } else if (kind == 13) width = 8;
        for (i = 0; i < width; ++i) raw[i] = (uint8_t)(bits >> (8u * i));
        return bytes_result(vm, raw, width, out);
    }
    if (!strcmp(name, "ToString") && count >= 1 && count <= 3 &&
        !strcmp(sig, count == 1 ? "(System.Byte[])System.String" :
            count == 2 ? "(System.Byte[],System.Int32)System.String" :
                         "(System.Byte[],System.Int32,System.Int32)System.String")) {
        static const char digits[] = "0123456789ABCDEF";
        char *hex;
        size_t size;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "value");
        if ((count > 1 && !integer(a[1], &first)) || (count > 2 && !integer(a[2], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        status = byte_array(h, vm, a[0], &bytes, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        if (count < 3) amount = first >= 0 && (uint64_t)first <= length ? (int64_t)(length - (size_t)first) : 0;
        if (first < 0 || (first && (uint64_t)first >= length)) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.", "startIndex");
            goto hex_done;
        }
        if (amount < 0) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.", "length");
            goto hex_done;
        }
        if ((uint64_t)amount > length - (size_t)first) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                "Offset and length were out of bounds for the array or count is greater than the number of elements from index to the end of the source collection.", NULL);
            goto hex_done;
        }
        if ((uint64_t)amount > (SIZE_MAX - 1) / 3) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto hex_done;
        }
        size = amount ? (size_t)amount * 3 - 1 : 0;
        hex = host_alloc(h, size + 1);
        if (!hex) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto hex_done;
        }
        for (i = 0; i < (size_t)amount; ++i) {
            unsigned byte = bytes[(size_t)first + i];
            hex[i * 3] = digits[byte >> 4];
            hex[i * 3 + 1] = digits[byte & 15];
            if (i * 3 + 2 < size) hex[i * 3 + 2] = '-';
        }
        status = text_result(vm, hex, size, out);
        host_free(h, hex, size + 1);
hex_done:
        host_free(h, bytes, length);
        return status;
    }
    if (count != 2 || strncmp(name, "To", 2) || strlen(name + 2) > 10) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    snprintf(parameter, sizeof(parameter), "System.%s", name + 2);
    kind = xxemul_dotnet_primitive_type(parameter);
    if (kind < 2 || kind > 13 || kind == 4 || kind == 5) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    snprintf(expected, sizeof(expected), "(System.Byte[],System.Int32)%s", parameter);
    if (strcmp(sig, expected)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "value");
    if (!integer(a[1], &first)) return XXEMUL_STATUS_DECODE_ERROR;
    status = xxemul_dotnet_vm_array_length(vm, (uint32_t)a[0].bits, &length);
    if (status != XXEMUL_STATUS_OK) return status;
    if (first < 0 || (uint64_t)first >= length)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
            "Index was out of range. Must be non-negative and less than the size of the collection.", "startIndex");
    width = kind == 2 ? 1u : kind == 12 ? 4u : kind == 13 ? 8u : primitive_integer_width(kind, vm) / 8u;
    if (width > length - (size_t)first)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Destination array is not long enough to copy all the items in the collection. Check array index and length.", "value");
    for (i = 0; i < width; ++i) {
        xxemul_dotnet_value byte;
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[0].bits, (size_t)first + i, &byte);
        if (status != XXEMUL_STATUS_OK) return status;
        bits |= byte.bits << (8u * i);
    }
    if (kind == 12) {
        float single;
        uint32_t packed = (uint32_t)bits;
        memcpy(&single, &packed, sizeof(single));
        *out = everyday_float(single);
    } else if (kind == 13) *out = value(XXEMUL_DOTNET_VALUE_F, bits);
    else *out = everyday_integer(kind, kind == 2 ? bits != 0 : bits);
    return XXEMUL_STATUS_OK;
}

static const char bcl_base64_digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static xxemul_status bcl_base64(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                               const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                               size_t count, xxemul_dotnet_value *out)
{
    size_t length, i, used = 0, capacity;
    uint8_t *buffer;
    xxemul_status status;
    if (!m->has_this && count == 1 && !strcmp(m->name, "FromBase64String") &&
        !strcmp(m->signature, "(System.String)System.Byte[]")) {
        const char *text = get_string(vm, a[0], &length);
        unsigned digit_count = 0, quartet[4], finished = 0;
        if (!text) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "s");
        capacity = length / 4 * 3;
        buffer = host_alloc(h, capacity);
        if (!buffer) return XXEMUL_STATUS_LIMIT_REACHED;
        for (i = 0; i < length; ++i) {
            const char ch = text[i], *digit;
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
            digit = ch ? strchr(bcl_base64_digits, ch) : NULL;
            if (finished || (!digit && ch != '=')) break;
            quartet[digit_count++] = digit ? (unsigned)(digit - bcl_base64_digits) : 64u;
            if (digit_count != 4) continue;
            if (quartet[0] == 64 || quartet[1] == 64 || (quartet[2] == 64 && quartet[3] != 64)) break;
            buffer[used++] = (uint8_t)(quartet[0] << 2 | quartet[1] >> 4);
            if (quartet[2] != 64) buffer[used++] = (uint8_t)(quartet[1] << 4 | quartet[2] >> 2);
            if (quartet[3] != 64) buffer[used++] = (uint8_t)(quartet[2] << 6 | quartet[3]);
            finished = quartet[3] == 64;
            digit_count = 0;
        }
        if (i == length && !digit_count) status = bytes_result(vm, buffer, used, out);
        else status = xxemul_dotnet_vm_raise_detail(vm, "System.FormatException",
            i == length ? "Invalid length for a Base-64 char array or string." : "The input is not a valid Base-64 string as it contains a non-base 64 character, more than two padding characters, or an illegal character among the padding characters.", NULL);
        host_free(h, buffer, capacity);
        return status;
    }
    if (!m->has_this && !strcmp(m->name, "ToBase64String") &&
        ((count == 1 && !strcmp(m->signature, "(System.Byte[])System.String")) ||
         (count == 3 && !strcmp(m->signature, "(System.Byte[],System.Int32,System.Int32)System.String")))) {
        uint8_t *bytes;
        int64_t first = 0, amount = 0;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "inArray");
        if (count == 3 && (!integer(a[1], &first) || !integer(a[2], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        status = byte_array(h, vm, a[0], &bytes, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        if (count == 1) amount = (int64_t)length;
        if (first < 0 || amount < 0 || (uint64_t)first > length || (uint64_t)amount > length - (size_t)first) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                "Index and length must refer to a location within the buffer.", first < 0 || amount >= 0 ? "offset" : "length");
            goto base64_done;
        }
        if ((uint64_t)amount > (SIZE_MAX - 4) / 4 * 3) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto base64_done;
        }
        capacity = ((size_t)amount + 2) / 3 * 4;
        buffer = host_alloc(h, capacity);
        if (!buffer) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto base64_done;
        }
        for (i = 0; i < (size_t)amount; i += 3) {
            const uint8_t *p = bytes + (size_t)first + i;
            size_t remaining = (size_t)amount - i;
            unsigned bits = (unsigned)p[0] << 16;
            if (remaining > 1) bits |= (unsigned)p[1] << 8;
            if (remaining > 2) bits |= p[2];
            buffer[used++] = (uint8_t)bcl_base64_digits[bits >> 18];
            buffer[used++] = (uint8_t)bcl_base64_digits[(bits >> 12) & 63];
            buffer[used++] = (uint8_t)(remaining > 1 ? bcl_base64_digits[(bits >> 6) & 63] : '=');
            buffer[used++] = (uint8_t)(remaining > 2 ? bcl_base64_digits[bits & 63] : '=');
        }
        status = text_result(vm, (const char *)buffer, used, out);
        host_free(h, buffer, capacity);
base64_done:
        host_free(h, bytes, length);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

enum { ENCODING_UTF8, ENCODING_ASCII, ENCODING_UTF16_LE, ENCODING_UTF16_BE };

static uint32_t encoding_utf8_unit(const uint8_t *bytes, size_t length, size_t *at)
{
    uint32_t ch = bytes[(*at)++];
    unsigned n, j;
    if (ch < 128) return ch;
    n = ch >= 0xc2 && ch <= 0xdf ? 1u : ch >= 0xe0 && ch <= 0xef ? 2u : ch >= 0xf0 && ch <= 0xf4 ? 3u : 0u;
    if (!n) return 0xfffd;
    ch &= (1u << (6 - n)) - 1;
    for (j = 0; j < n; ++j) {
        uint8_t next;
        if (*at == length) return 0xfffd;
        next = bytes[*at];
        if ((next & 0xc0) != 0x80 || (!j && ((n == 2 && ch == 0 && next < 0xa0) ||
            (n == 2 && ch == 13 && next >= 0xa0) || (n == 3 && ch == 0 && next < 0x90) ||
            (n == 3 && ch == 4 && next > 0x8f)))) return 0xfffd;
        ++*at;
        ch = (ch << 6) | (next & 63u);
    }
    return ch;
}

static unsigned encoding_utf16_unit(const uint8_t *bytes, int big)
{
    return (unsigned)bytes[big] | (unsigned)bytes[!big] << 8;
}

static xxemul_status bcl_encoding_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                       const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                       size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    bcl_object *encoding;
    int string_input = !strcmp(name, "GetBytes") || !strcmp(name, "GetByteCount");
    int size_only = !strcmp(name, "GetByteCount") || !strcmp(name, "GetCharCount");
    xxemul_status status;
    if (!count && !m->has_this && !strcmp(sig, "()System.Text.Encoding")) {
        unsigned codec;
        const char *type;
        if (!strcmp(name, "get_ASCII")) { codec = ENCODING_ASCII; type = "System.Text.ASCIIEncoding"; }
        else if (!strcmp(name, "get_Unicode")) { codec = ENCODING_UTF16_LE; type = "System.Text.UnicodeEncoding"; }
        else if (!strcmp(name, "get_BigEndianUnicode")) { codec = ENCODING_UTF16_BE; type = "System.Text.UnicodeEncoding"; }
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (encoding = h->objects; encoding; encoding = encoding->next)
            if (encoding->vm == vm && encoding->kind == BCL_ENCODING && encoding->index == 1 && encoding->codec == codec) break;
        if (!encoding) {
            status = new_host_object(h, vm, type, BCL_ENCODING, &encoding);
            if (status != XXEMUL_STATUS_OK) return status;
            encoding->index = 1;
            encoding->codec = codec;
        }
        *out = object_value(encoding->reference);
        return XXEMUL_STATUS_OK;
    }
    if (!count || !m->has_this || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    encoding = lookup(h, vm, (uint32_t)a[0].bits);
    if (!encoding || encoding->kind != BCL_ENCODING) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (string_input && count == 2 &&
        !strcmp(sig, size_only ? "(System.String)System.Int32" : "(System.String)System.Byte[]")) {
        everyday_text text;
        uint8_t *buffer;
        size_t i, used = 0, capacity;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "s");
        status = everyday_read_text(h, vm, a[1], &text);
        if (status != XXEMUL_STATUS_OK) return status;
        capacity = text.length * 3;
        buffer = host_alloc(h, capacity);
        if (!buffer) {
            host_free(h, text.units, text.bytes);
            return XXEMUL_STATUS_LIMIT_REACHED;
        }
        for (i = 0; i < text.length; ++i) {
            uint32_t ch = text.units[i];
            if (encoding->codec == ENCODING_ASCII) buffer[used++] = (uint8_t)(ch < 128 ? ch : '?');
            else {
                if (ch >= 0xd800 && ch <= 0xdbff && i + 1 < text.length &&
                    text.units[i + 1] >= 0xdc00 && text.units[i + 1] <= 0xdfff) {
                    if (encoding->codec == ENCODING_UTF8)
                        ch = 0x10000 + ((ch - 0xd800) << 10) + text.units[++i] - 0xdc00;
                } else if (ch >= 0xd800 && ch <= 0xdfff &&
                           !(ch >= 0xdc00 && i && text.units[i - 1] >= 0xd800 && text.units[i - 1] <= 0xdbff))
                    ch = 0xfffd;
                if (encoding->codec == ENCODING_UTF8) used += utf8_write((char *)buffer + used, ch);
                else {
                    unsigned big = encoding->codec == ENCODING_UTF16_BE;
                    buffer[used + big] = (uint8_t)ch;
                    buffer[used + !big] = (uint8_t)(ch >> 8);
                    used += 2;
                }
            }
        }
        if (size_only) *out = value(XXEMUL_DOTNET_VALUE_I4, used);
        else status = bytes_result(vm, buffer, used, out);
        host_free(h, buffer, capacity);
        host_free(h, text.units, text.bytes);
        return status;
    }
    if ((!strcmp(name, "GetString") || !strcmp(name, "GetCharCount")) &&
        ((count == 2 && !strcmp(sig, size_only ? "(System.Byte[])System.Int32" : "(System.Byte[])System.String")) ||
         (count == 4 && !strcmp(sig, size_only ? "(System.Byte[],System.Int32,System.Int32)System.Int32" :
                                                "(System.Byte[],System.Int32,System.Int32)System.String")))) {
        uint8_t *bytes;
        char *text;
        size_t length, i, end, used = 0, units = 0, capacity;
        int64_t first = 0, amount = 0;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "bytes");
        if (count == 4 && (!integer(a[2], &first) || !integer(a[3], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        status = byte_array(h, vm, a[1], &bytes, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        if (count == 2) amount = (int64_t)length;
        if (first < 0 || amount < 0 || (uint64_t)first > length || (uint64_t)amount > length - (size_t)first) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                "Index and count must refer to a location within the buffer.", first < 0 ? "index" : "count");
            goto decode_done;
        }
        if ((uint64_t)amount > (SIZE_MAX - 1) / 3) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto decode_done;
        }
        capacity = (size_t)amount * 3 + 1;
        text = host_alloc(h, capacity);
        if (!text) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto decode_done;
        }
        end = (size_t)first + (size_t)amount;
        for (i = (size_t)first; i < end;) {
            uint32_t ch;
            if (encoding->codec == ENCODING_UTF8) ch = encoding_utf8_unit(bytes, end, &i);
            else if (encoding->codec == ENCODING_ASCII) {
                ch = bytes[i++];
                if (ch >= 128) ch = '?';
            } else if (end - i < 2) {
                ch = 0xfffd;
                i = end;
            } else {
                int big = encoding->codec == ENCODING_UTF16_BE;
                ch = encoding_utf16_unit(bytes + i, big);
                i += 2;
                if (ch >= 0xd800 && ch <= 0xdbff && end - i >= 2) {
                    unsigned next = encoding_utf16_unit(bytes + i, big);
                    if (next >= 0xdc00 && next <= 0xdfff) {
                        ch = 0x10000 + ((ch - 0xd800) << 10) + next - 0xdc00;
                        i += 2;
                    }
                }
                if (ch >= 0xd800 && ch <= 0xdfff) ch = 0xfffd;
            }
            units += ch > 0xffff ? 2u : 1u;
            used += utf8_write(text + used, ch);
        }
        if (size_only) *out = value(XXEMUL_DOTNET_VALUE_I4, units);
        else status = text_result(vm, text, used, out);
        host_free(h, text, capacity);
decode_done:
        host_free(h, bytes, length);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
