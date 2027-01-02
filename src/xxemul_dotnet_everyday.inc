/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

#define EVERYDAY_MATCH(method, sig, nargs, receiver) \
    (count == (nargs) && m->has_this == (receiver) && !strcmp(m->name, (method)) && !strcmp(m->signature, (sig)))

static xxemul_status culture_call(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, const xxemul_dotnet_method_info *,
                                  const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *);
static xxemul_status time_zone_call(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, const xxemul_dotnet_method_info *,
                                    const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *);

static const char invariant_culture_key[] = "System.Globalization.CultureInfo.InvariantCulture";

static int bcl_invariant_provider(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider)
{
    bcl_object *o;
    if (provider.kind != XXEMUL_DOTNET_VALUE_OBJECT || provider.bits > UINT32_MAX) return 0;
    if (!provider.bits) return 1;
    o = lookup(h, vm, (uint32_t)provider.bits);
    return o && o->kind == BCL_CONSTANT && o->name && !strcmp(o->name, invariant_culture_key);
}

/* The locale name of a culture made by name, NULL for another provider. */
static const char *bcl_culture_name(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider)
{
    const size_t prefix = sizeof("System.Globalization.CultureInfo:") - 1;
    const bcl_object *o = provider.bits <= UINT32_MAX ? lookup(h, vm, (uint32_t)provider.bits) : NULL;
    return o && o->kind == BCL_CONSTANT && o->name && !strncmp(o->name, "System.Globalization.CultureInfo:", prefix) ?
        o->name + prefix : NULL;
}

/* CultureInfo.GetCultureInfo(name) and new CultureInfo(name). */
static xxemul_status everyday_named_culture(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value requested,
                                            uint32_t reference, xxemul_dotnet_value *out)
{
    const char *name;
    char full[160];
    size_t size;
    bcl_object *o;
    xxemul_status status;
    if (!requested.bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    name = get_string(vm, requested, &size);
    if (!name) return XXEMUL_STATUS_DECODE_ERROR;
    if (!size) snprintf(full, sizeof(full), "%s", invariant_culture_key);
    else {
#ifdef _WIN32
        wchar_t wide[LOCALE_NAME_MAX_LENGTH], exact[LOCALE_NAME_MAX_LENGTH];
        char text[96];
        if (!_stricmp(name, "zh-CHS") || !_stricmp(name, "zh-CHT"))
            snprintf(text, sizeof(text), "zh-CH%c", name[5] == 's' || name[5] == 'S' ? 'S' : 'T');
        else if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, LOCALE_NAME_MAX_LENGTH) ||
            !GetLocaleInfoEx(wide, LOCALE_SNAME, exact, LOCALE_NAME_MAX_LENGTH) || !exact[0] ||
            !WideCharToMultiByte(CP_UTF8, 0, exact, -1, text, (int)sizeof(text), NULL, NULL)) {
            char message[256];
            if (size > 96) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the culture '%s' is unsupported", name);
            snprintf(message, sizeof(message),
                     "Culture is not supported.\r\nParameter name: name\r\n%s is an invalid culture identifier.", name);
            {
                const xxemul_status status = xxemul_dotnet_vm_raise_detail(vm, "System.Globalization.CultureNotFoundException", message, NULL);
                if (xxemul_dotnet_vm_exception(vm)) (void)xxemul_dotnet_vm_describe_exception(vm, xxemul_dotnet_vm_exception(vm), NULL, "name");
                return status;
            }
        }
        snprintf(full, sizeof(full), "System.Globalization.CultureInfo:%s", text);
#else
        if (strcmp(name, "en-US")) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the culture '%s' is unsupported", name);
        snprintf(full, sizeof(full), "System.Globalization.CultureInfo:%s", name);
#endif
    }
    if (reference) {
        o = attach(h, vm, reference, BCL_CONSTANT);
        status = o ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    } else status = new_host_object(h, vm, "System.Globalization.CultureInfo", BCL_CONSTANT, &o);
    if (status != XXEMUL_STATUS_OK) return status;
    o->name = host_string(h, full, strlen(full));
    if (!o->name) return XXEMUL_STATUS_LIMIT_REACHED;
    o->insensitive = !reference; /* Read-only. */
    if (!reference) *out = object_value(o->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status everyday_culture(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                       const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    bcl_object *o;
    xxemul_status status;
    if (EVERYDAY_MATCH("get_InvariantCulture", "()System.Globalization.CultureInfo", 0, 0)) {
        for (o = h->objects; o; o = o->next) {
            if (o->vm == vm && o->kind == BCL_CONSTANT && o->name && !strcmp(o->name, invariant_culture_key)) {
                *out = object_value(o->reference);
                return XXEMUL_STATUS_OK;
            }
        }
        status = new_host_object(h, vm, "System.Globalization.CultureInfo", BCL_CONSTANT, &o);
        if (status != XXEMUL_STATUS_OK) return status;
        o->name = host_string(h, invariant_culture_key, sizeof(invariant_culture_key) - 1);
        if (!o->name) return XXEMUL_STATUS_LIMIT_REACHED;
        *out = object_value(o->reference);
        return XXEMUL_STATUS_OK;
    }
    if (EVERYDAY_MATCH("GetCultureInfo", "(System.String)System.Globalization.CultureInfo", 1, 0))
        return everyday_named_culture(h, vm, a[0], 0, out);
    if (EVERYDAY_MATCH(".ctor", "(System.String)System.Void", 2, 1))
        return everyday_named_culture(h, vm, a[1], (uint32_t)a[0].bits, out);
    if (EVERYDAY_MATCH("get_Name", "()System.String", 1, 1) && bcl_culture_name(h, vm, a[0])) {
        const char *name = bcl_culture_name(h, vm, a[0]);
        return text_result(vm, name, strlen(name), out);
    }
    if (count != 1 || !m->has_this || !a[0].bits || !bcl_invariant_provider(h, vm, a[0]))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (EVERYDAY_MATCH("get_Name", "()System.String", 1, 1)) return text_result(vm, "", 0, out);
    if (EVERYDAY_MATCH("get_IsReadOnly", "()System.Boolean", 1, 1)) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

typedef struct everyday_text {
    uint16_t *units;
    size_t length, bytes;
} everyday_text;

static xxemul_status everyday_read_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                         xxemul_dotnet_value input, everyday_text *text)
{
    utf16_reader reader = {0};
    int step;
    uint16_t unit;
    memset(text, 0, sizeof(*text));
    reader.text = (const unsigned char *)get_string(vm, input, &reader.size);
    if (!reader.text) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (reader.size > SIZE_MAX / sizeof(*text->units)) return XXEMUL_STATUS_LIMIT_REACHED;
    text->bytes = reader.size * sizeof(*text->units);
    text->units = host_alloc(h, text->bytes);
    if (!text->units) return XXEMUL_STATUS_LIMIT_REACHED;
    while ((step = utf16_next(&reader, &unit)) > 0) text->units[text->length++] = unit;
    if (!step) return XXEMUL_STATUS_OK;
    host_free(h, text->units, text->bytes);
    memset(text, 0, sizeof(*text));
    return XXEMUL_STATUS_DECODE_ERROR;
}

static int everyday_space(uint16_t ch)
{
    return (ch >= 9 && ch <= 13) || ch == 0x20 || ch == 0x85 || ch == 0xa0 || ch == 0x1680 ||
           (ch >= 0x2000 && ch <= 0x200a) || ch == 0x2028 || ch == 0x2029 || ch == 0x202f ||
           ch == 0x205f || ch == 0x3000;
}

static int everyday_matches_chars(const uint16_t *chars, size_t count, uint16_t unit)
{
    size_t i;
    if (!count) return everyday_space(unit);
    for (i = 0; i < count; ++i)
        if (chars[i] == unit) return 1;
    return 0;
}

static xxemul_status everyday_char_array(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                          xxemul_dotnet_value array, everyday_text *chars)
{
    size_t i, length;
    xxemul_status status;
    memset(chars, 0, sizeof(*chars));
    if (!array.bits) return XXEMUL_STATUS_OK;
    status = xxemul_dotnet_vm_array_length(vm, (uint32_t)array.bits, &length);
    if (status != XXEMUL_STATUS_OK || !length) return status;
    if (length > SIZE_MAX / sizeof(*chars->units)) return XXEMUL_STATUS_LIMIT_REACHED;
    chars->bytes = length * sizeof(*chars->units);
    chars->units = host_alloc(h, chars->bytes);
    if (!chars->units) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < length; ++i) {
        xxemul_dotnet_value item;
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)array.bits, i, &item);
        if (status != XXEMUL_STATUS_OK || item.kind != XXEMUL_DOTNET_VALUE_I4) {
            host_free(h, chars->units, chars->bytes);
            memset(chars, 0, sizeof(*chars));
            return status != XXEMUL_STATUS_OK ? status : XXEMUL_STATUS_DECODE_ERROR;
        }
        chars->units[i] = (uint16_t)item.bits;
    }
    chars->length = length;
    return XXEMUL_STATUS_OK;
}

static uint16_t everyday_upper(uint16_t ch)
{
    return unicode_upper(ch, LETTERS_INVARIANT);
}

static int everyday_ordinal(const uint16_t *a, const uint16_t *b, size_t n, int ignore_case)
{
    size_t i;
    for (i = 0; i < n; ++i) {
        int order = ignore_case ? (int)everyday_upper(a[i]) - (int)everyday_upper(b[i]) : (int)a[i] - (int)b[i];
        if (order) return order;
    }
    return 0;
}

/* Numeric and ASCII-letter searches have the same matching behavior in the
 * default culture and ordinal modes. Linguistic comparison of other text
 * needs collation data, including rules for ignored characters. */
static int everyday_search_text_supported(const everyday_text *text, int comparison)
{
    size_t i;
    if (comparison >= 4) return 1; /* Ordinal, OrdinalIgnoreCase */
    for (i = 0; i < text->length; ++i) {
        uint16_t ch = text->units[i];
        if (ch < 32 || ch > 126) return 0;
    }
    return 1;
}

enum everyday_search_operation {
    EVERYDAY_INDEX, EVERYDAY_LAST_INDEX, EVERYDAY_CONTAINS, EVERYDAY_STARTS, EVERYDAY_ENDS, EVERYDAY_EQUALS, EVERYDAY_COMPARE
};

static xxemul_status everyday_string_search(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                             const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                             size_t count, xxemul_dotnet_value *out)
{
    enum everyday_search_operation op;
    everyday_text text, needle = {0};
    int character, any, comparison = 4, explicit_comparison, ignore_case;
    uint16_t ch = 0;
    int64_t start_arg, length_arg;
    size_t start, length, i;
    int32_t result = -1;
    xxemul_status status;
    const char *sig = m->signature;
    if (!strcmp(m->name, "IndexOf") || !strcmp(m->name, "IndexOfAny")) op = EVERYDAY_INDEX;
    else if (!strcmp(m->name, "LastIndexOf") || !strcmp(m->name, "LastIndexOfAny")) op = EVERYDAY_LAST_INDEX;
    else if (!strcmp(m->name, "Contains")) op = EVERYDAY_CONTAINS;
    else if (!strcmp(m->name, "StartsWith")) op = EVERYDAY_STARTS;
    else if (!strcmp(m->name, "EndsWith")) op = EVERYDAY_ENDS;
    else if (!strcmp(m->name, "Equals")) op = EVERYDAY_EQUALS;
    else op = EVERYDAY_COMPARE;
    any = !strcmp(m->name, "IndexOfAny") || !strcmp(m->name, "LastIndexOfAny");
    character = !strncmp(sig, "(System.Char", sizeof("(System.Char") - 1);
    explicit_comparison = strstr(sig, "System.StringComparison)") != NULL;
    if (explicit_comparison) {
        if (!integer(a[count - 1], &start_arg)) return XXEMUL_STATUS_DECODE_ERROR;
        if (start_arg < 0 || start_arg > 5)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        comparison = (int)start_arg;
        --count;
    } else if (!character && op != EVERYDAY_CONTAINS && op != EVERYDAY_EQUALS && strcmp(m->name, "CompareOrdinal")) comparison = 0;
    ignore_case = (comparison & 1);
    if (!a[0].bits || !a[1].bits) {
        if (op == EVERYDAY_COMPARE || (op == EVERYDAY_EQUALS && !m->has_this)) {
            int order = (a[0].bits != 0) - (a[1].bits != 0);
            *out = value(XXEMUL_DOTNET_VALUE_I4, op == EVERYDAY_EQUALS ? order == 0 : (uint32_t)order);
            return XXEMUL_STATUS_OK;
        }
        if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        if (!character || any) {
            if (op != EVERYDAY_EQUALS) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
            *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
            return XXEMUL_STATUS_OK;
        }
    }
    status = everyday_read_text(h, vm, a[0], &text);
    if (status != XXEMUL_STATUS_OK) return status;
    if (any) status = everyday_char_array(h, vm, a[1], &needle);
    else if (character) {
        ch = (uint16_t)a[1].bits;
        needle.units = &ch;
        needle.length = 1;
    } else status = everyday_read_text(h, vm, a[1], &needle);
    if (status != XXEMUL_STATUS_OK) goto done;
#ifdef _WIN32
    if (comparison < 4 && (op == EVERYDAY_STARTS || op == EVERYDAY_ENDS) &&
        text.length <= INT_MAX && needle.length <= INT_MAX) {
        const wchar_t *locale = comparison & 2 ? LOCALE_NAME_INVARIANT : LOCALE_NAME_USER_DEFAULT;
        DWORD flags = op == EVERYDAY_STARTS ? FIND_STARTSWITH : FIND_ENDSWITH;
        if (ignore_case) flags |= NORM_IGNORECASE;
        result = !needle.length || (text.length && FindNLSStringEx(locale, flags,
            (const wchar_t *)text.units, (int)text.length, (const wchar_t *)needle.units, (int)needle.length,
            NULL, NULL, NULL, 0) >= 0);
        goto result_ready;
    }
#endif
    if (op == EVERYDAY_COMPARE && comparison < 4) {
#ifdef _WIN32
        /* Framework's Windows collation uses linguistic ordering. */
        const wchar_t *locale = comparison & 2 ? LOCALE_NAME_INVARIANT : LOCALE_NAME_USER_DEFAULT;
        if (text.length <= INT_MAX && needle.length <= INT_MAX) {
            if (!text.length || !needle.length) {
                result = (text.length != 0) - (needle.length != 0);
                goto result_ready;
            }
            result = CompareStringEx(locale, ignore_case ? NORM_IGNORECASE : 0,
                (const wchar_t *)text.units, (int)text.length, (const wchar_t *)needle.units, (int)needle.length,
                NULL, NULL, 0);
            if (result) {
                result -= CSTR_EQUAL;
                goto result_ready;
            }
        }
#endif
        status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "linguistic ordering is unsupported: %s", m->selector);
        goto done;
    }
    if (!everyday_search_text_supported(&text, comparison) || !everyday_search_text_supported(&needle, comparison)) {
        status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "string comparison for this text is unsupported: %s", m->selector);
        goto done;
    }
    if (op == EVERYDAY_COMPARE) {
        size_t common = text.length < needle.length ? text.length : needle.length;
        result = everyday_ordinal(text.units, needle.units, common, ignore_case);
        if (!result && !ignore_case && text.length != needle.length && (!common || (common & 1))) {
            /* The CLR looks at the first unit, then at two units at a time:
             * after an odd count of equal units the next unit of the longer
             * text stands against the end of the shorter one. */
            result = text.length > needle.length ? (int32_t)text.units[common] : -(int32_t)needle.units[common];
        }
        if (!result) result = (int32_t)text.length - (int32_t)needle.length;
        goto result_ready;
    }
    if (op == EVERYDAY_STARTS || op == EVERYDAY_ENDS || op == EVERYDAY_EQUALS) {
        result = needle.length <= text.length && (op != EVERYDAY_EQUALS || needle.length == text.length) &&
                 !everyday_ordinal(text.units + (op == EVERYDAY_ENDS ? text.length - needle.length : 0),
                                  needle.units, needle.length, ignore_case);
        goto result_ready;
    }
    start_arg = op == EVERYDAY_LAST_INDEX ? (int64_t)text.length - 1 : 0;
    if (count > 2 && !integer(a[2], &start_arg)) {
        status = XXEMUL_STATUS_DECODE_ERROR;
        goto done;
    }
    length_arg = op == EVERYDAY_LAST_INDEX ? start_arg + 1 : (int64_t)text.length - start_arg;
    if (count > 3 && !integer(a[3], &length_arg)) {
        status = XXEMUL_STATUS_DECODE_ERROR;
        goto done;
    }
    if (op == EVERYDAY_LAST_INDEX && !text.length && (character || any || ((start_arg == -1 || start_arg == 0) && length_arg >= 0))) {
        if (!character && !needle.length) result = 0;
        goto result_ready;
    }
    if (op == EVERYDAY_LAST_INDEX && !character && start_arg == (int64_t)text.length) {
        --start_arg;
        if (length_arg > 0) --length_arg;
    }
    if (start_arg < 0 || (uint64_t)start_arg > text.length || length_arg < 0 ||
        (op == EVERYDAY_LAST_INDEX ? ((uint64_t)start_arg >= text.length || length_arg > start_arg + 1) :
         (uint64_t)length_arg > text.length - (size_t)start_arg)) {
        status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        goto done;
    }
    start = (size_t)start_arg;
    length = (size_t)length_arg;
    if (!any && !needle.length) result = (int32_t)start;
    else if (any ? (needle.length != 0) : (needle.length <= length)) {
        size_t available = any ? length : length - needle.length + 1;
        size_t first = op == EVERYDAY_LAST_INDEX ? start + 1 - length : start;
        for (i = 0; i < available; ++i) {
            size_t k = first + (op == EVERYDAY_LAST_INDEX ? available - 1 - i : i);
            if (any ? everyday_matches_chars(needle.units, needle.length, text.units[k]) :
                !everyday_ordinal(text.units + k, needle.units, needle.length, ignore_case)) {
                result = (int32_t)k;
                break;
            }
        }
    }
    if (op == EVERYDAY_CONTAINS) result = result >= 0;
result_ready:
    *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)result);
done:
    if (!character || any) host_free(h, needle.units, needle.bytes);
    host_free(h, text.units, text.bytes);
    return status;
}

static xxemul_status everyday_string_join(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                            const xxemul_dotnet_value *a, size_t count, int objects, xxemul_dotnet_value *out)
{
    uint32_t array = (uint32_t)a[1].bits;
    size_t items, start = 0, i, separator_size;
    const char *separator = get_string(vm, a[0], &separator_size);
    bcl_object buffer = {0};
    xxemul_status status;
    if (!array) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    if (!separator) separator = "";
    status = xxemul_dotnet_vm_array_length(vm, array, &items);
    if (status != XXEMUL_STATUS_OK) return status;
    if (count == 4) {
        int64_t first, amount;
        if (!integer(a[2], &first) || !integer(a[3], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
        if (first < 0 || amount < 0 || (uint64_t)first > items || (uint64_t)amount > items - (size_t)first)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        start = (size_t)first;
        items = (size_t)amount;
    }
    for (i = 0; i < items; ++i) {
        xxemul_dotnet_value item;
        const char *part;
        char *allocated = NULL;
        size_t size;
        if (i && (status = format_append(h, &buffer, separator, separator_size, 0, 0)) != XXEMUL_STATUS_OK) goto done;
        status = xxemul_dotnet_vm_array_get(vm, array, start + i, &item);
        if (status != XXEMUL_STATUS_OK) goto done;
        if (!item.bits && objects && !i) break; /* Join(String, Object[]) gives "" for a null first element */
        if (!item.bits) continue;
        part = get_string(vm, item, &size);
        if (!part) {
            status = stringify(h, vm, item, &allocated, &size);
            if (status != XXEMUL_STATUS_OK) goto done;
            part = allocated;
        }
        status = format_append(h, &buffer, part, size, 0, 0);
        host_free(h, allocated, size + 1);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    status = text_result(vm, buffer.bytes ? (const char *)buffer.bytes : "", buffer.length, out);
done:
    host_free(h, buffer.bytes, buffer.capacity);
    return status;
}

static size_t everyday_split_separator(const everyday_text *text, size_t at, const everyday_text *chars,
                                       const everyday_text *separators, size_t separator_count)
{
    size_t i;
    if (!separator_count) return everyday_matches_chars(chars->units, chars->length, text->units[at]) != 0;
    for (i = 0; i < separator_count; ++i) {
        size_t n = separators[i].length;
        if (n && n <= text->length - at && !everyday_ordinal(text->units + at, separators[i].units, n, 0)) return n;
    }
    return 0;
}

static xxemul_status everyday_split_pass(xxemul_dotnet_vm *vm, xxemul_dotnet_bcl_host *h, const everyday_text *text,
                                         const everyday_text *chars, const everyday_text *separators, size_t separator_count,
                                         size_t limit, unsigned options, uint32_t array, size_t *written)
{
    size_t count = 0, start = 0, at = 0, separator;
    if (limit == 1) at = text->length;
    while (limit && at <= text->length) {
        size_t first, end;
        separator = at == text->length ? 0 : everyday_split_separator(text, at, chars, separators, separator_count);
        if (!separator && at < text->length) {
            ++at;
            continue;
        }
        first = start;
        end = at;
        if (options & 2) {
            while (first < end && everyday_space(text->units[first])) ++first;
            while (end > first && everyday_space(text->units[end - 1])) --end;
        }
        if (!(options & 1) || first != end) {
            if (count + 1 == limit && at != text->length) {
                end = text->length;
                if (options & 2)
                    while (end > first && everyday_space(text->units[end - 1])) --end;
                at = text->length;
                separator = 0;
            }
            if (array) {
                xxemul_dotnet_value item;
                xxemul_status status = units_to_text(h, vm, text->units + first, end - first, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_dotnet_vm_array_set(vm, array, count, item);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            ++count;
        }
        if (!separator) break;
        at += separator;
        start = at;
    }
    *written = count;
    return XXEMUL_STATUS_OK;
}

static xxemul_status everyday_string_split(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                           const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                           size_t count, xxemul_dotnet_value *out, const everyday_text *text)
{
    everyday_text chars = {0}, *separators = NULL;
    size_t separator_count = 0, i, written;
    unsigned options = 0;
    int64_t limit = INT32_MAX, flags;
    const char *sig = m->signature;
    uint16_t ch = 0;
    uint32_t array;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (strstr(sig, "System.StringSplitOptions)")) {
        if (!integer(a[--count], &flags)) return XXEMUL_STATUS_DECODE_ERROR;
        if (flags < 0 || flags > (!strcmp(m->assembly_name, "mscorlib") ? 1 : 3))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        options = (unsigned)flags;
    }
    if (count == 3 && !integer(a[2], &limit)) return XXEMUL_STATUS_DECODE_ERROR;
    if (limit < 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    if (!strncmp(sig, "(System.Char[]", sizeof("(System.Char[]") - 1)) status = everyday_char_array(h, vm, a[1], &chars);
    else if (!strncmp(sig, "(System.Char,", sizeof("(System.Char,") - 1)) {
        ch = (uint16_t)a[1].bits;
        chars.units = &ch;
        chars.length = 1;
    } else if (a[1].bits) {
        status = xxemul_dotnet_vm_array_length(vm, (uint32_t)a[1].bits, &separator_count);
        if (status != XXEMUL_STATUS_OK) return status;
        if (separator_count) {
            if (separator_count > SIZE_MAX / sizeof(*separators)) return XXEMUL_STATUS_LIMIT_REACHED;
            separators = host_alloc(h, separator_count * sizeof(*separators));
            if (!separators) return XXEMUL_STATUS_LIMIT_REACHED;
            for (i = 0; i < separator_count; ++i) {
                xxemul_dotnet_value item;
                status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[1].bits, i, &item);
                if (status != XXEMUL_STATUS_OK) goto done;
                if (item.bits) {
                    status = everyday_read_text(h, vm, item, &separators[i]);
                    if (status != XXEMUL_STATUS_OK) goto done;
                }
            }
        }
    }
    if (status != XXEMUL_STATUS_OK) goto done;
    status = everyday_split_pass(vm, h, text, &chars, separators, separator_count, (size_t)limit, options, 0, &written);
    if (status != XXEMUL_STATUS_OK) goto done;
    status = xxemul_dotnet_vm_new_array(vm, "System.String", written, &array);
    if (status != XXEMUL_STATUS_OK) goto done;
    status = everyday_split_pass(vm, h, text, &chars, separators, separator_count, (size_t)limit, options, array, &written);
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
done:
    if (chars.units != &ch) host_free(h, chars.units, chars.bytes);
    for (i = 0; i < separator_count; ++i) host_free(h, separators[i].units, separators[i].bytes);
    host_free(h, separators, separator_count * sizeof(*separators));
    return status;
}

static xxemul_status everyday_string_edit(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                          const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                          size_t count, xxemul_dotnet_value *out, everyday_text *text)
{
    everyday_text part = {0};
    size_t start = 0, length = text->length, i;
    int64_t offset, amount;
    xxemul_status status = XXEMUL_STATUS_OK;
    uint16_t *edited = NULL;
    size_t bytes = 0;
    if (!strncmp(m->name, "Trim", 4)) {
        if (count > 1) {
            status = everyday_char_array(h, vm, a[1], &part);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (strcmp(m->name, "TrimEnd"))
            while (start < length && everyday_matches_chars(part.units, part.length, text->units[start])) ++start;
        if (strcmp(m->name, "TrimStart"))
            while (length > start && everyday_matches_chars(part.units, part.length, text->units[length - 1])) --length;
        length -= start;
    } else if (!strncmp(m->name, "ToUpper", 7) || !strncmp(m->name, "ToLower", 7)) {
        dotnet_letters letters = LETTERS_INVARIANT;
        if (count == 2 && !a[1].bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "culture");
        if (!m->name[7]) letters = unicode_letters(h, vm, count == 2 ? (uint32_t)a[1].bits : 0);
        for (i = 0; i < length; ++i)
            text->units[i] = m->name[2] == 'U' ? unicode_upper(text->units[i], letters) : unicode_lower(text->units[i], letters);
    } else if (!strcmp(m->name, "Replace")) {
        for (i = 0; i < length; ++i)
            if (text->units[i] == (uint16_t)a[1].bits) text->units[i] = (uint16_t)a[2].bits;
    } else if (!strcmp(m->name, "ToCharArray")) {
        uint32_t array;
        offset = 0;
        amount = (int64_t)length;
        if (count == 3 && (!integer(a[1], &offset) || !integer(a[2], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        if (offset < 0 || amount < 0 || (uint64_t)offset > length || (uint64_t)amount > length - (size_t)offset)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        status = xxemul_dotnet_vm_new_array(vm, "System.Char", (size_t)amount, &array);
        if (status != XXEMUL_STATUS_OK) return status;
        for (i = 0; i < (size_t)amount; ++i) {
            status = xxemul_dotnet_vm_array_set(vm, array, i, value(XXEMUL_DOTNET_VALUE_I4, text->units[(size_t)offset + i]));
            if (status != XXEMUL_STATUS_OK) return status;
        }
        *out = object_value(array);
        return XXEMUL_STATUS_OK;
    } else {
        unsigned action = !strcmp(m->name, "Insert") ? 1u : !strcmp(m->name, "Remove") ? 2u : 3u;
        if (!integer(a[1], &offset)) return XXEMUL_STATUS_DECODE_ERROR;
        if (offset < 0 || (action != 3 && (uint64_t)offset > length) || (action == 2 && count == 2 && (uint64_t)offset == length))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if (action == 1) {
            if (!a[2].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
            status = everyday_read_text(h, vm, a[2], &part);
            if (status != XXEMUL_STATUS_OK) return status;
            if (part.length > (size_t)INT32_MAX - length) {
                status = XXEMUL_STATUS_LIMIT_REACHED;
                goto done;
            }
            length += part.length;
        } else if (action == 2) {
            amount = (int64_t)length - offset;
            if (count == 3 && !integer(a[2], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
            if (amount < 0 || (uint64_t)amount > length - (size_t)offset)
                return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            length -= (size_t)amount;
        } else if ((uint64_t)offset <= length) {
            *out = a[0];
            return XXEMUL_STATUS_OK;
        } else length = (size_t)offset;
        bytes = length * sizeof(*edited);
        edited = host_alloc(h, bytes);
        if (!edited) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto done;
        }
        if (action == 1) {
            size_t prefix = (size_t)offset;
            memcpy(edited, text->units, prefix * sizeof(*edited));
            memcpy(edited + prefix, part.units, part.length * sizeof(*edited));
            memcpy(edited + prefix + part.length, text->units + prefix, (text->length - prefix) * sizeof(*edited));
        } else if (action == 2) {
            size_t prefix = (size_t)offset, suffix = length - prefix;
            memcpy(edited, text->units, prefix * sizeof(*edited));
            memcpy(edited + prefix, text->units + text->length - suffix, suffix * sizeof(*edited));
        } else {
            size_t padding = length - text->length;
            size_t left = !strcmp(m->name, "PadLeft") ? padding : 0;
            size_t pad_start = left ? 0 : text->length;
            uint16_t pad = count == 3 ? (uint16_t)a[2].bits : (uint16_t)' ';
            memcpy(edited + left, text->units, text->length * sizeof(*edited));
            for (i = 0; i < padding; ++i) edited[pad_start + i] = pad;
        }
    }
    status = units_to_text(h, vm, edited ? edited : text->units + start, length, out);
done:
    host_free(h, edited, bytes);
    host_free(h, part.units, part.bytes);
    return status;
}

typedef enum everyday_number_status {
    EVERYDAY_NUMBER_OK, EVERYDAY_NUMBER_FORMAT, EVERYDAY_NUMBER_OVERFLOW
} everyday_number_status;

static unsigned everyday_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return (unsigned)(ch - '0');
    if (ch >= 'A' && ch <= 'F') return (unsigned)(ch - 'A') + 10;
    if (ch >= 'a' && ch <= 'f') return (unsigned)(ch - 'a') + 10;
    return 16;
}

/* Collect the full integral magnitude before checking its sign and width.
 * Parse keeps FormatException distinct from overflow on malformed suffixes. */
static everyday_number_status everyday_integer_text(const char *text, size_t size, unsigned styles,
                                                     unsigned width, int is_signed, uint64_t *bits)
{
    size_t i = 0;
    uint64_t number = 0, sign_bit = UINT64_C(1) << (width - 1), mask = sign_bit | (sign_bit - 1);
    unsigned radix = styles & 512u ? 16u : 10u;
    int negative = 0, signed_input = 0, digits = 0, fraction = 0, overflow = 0;
    *bits = 0;
    if (!text) return EVERYDAY_NUMBER_FORMAT;
    if (styles & 1u)
        while (i < size && number_white_space(text[i])) ++i;
    if ((styles & 4u) && i < size && (text[i] == '+' || text[i] == '-')) {
        signed_input = 1;
        negative = text[i++] == '-';
    }
    for (; i < size; ++i) {
        unsigned digit = everyday_digit(text[i]);
        if (digit < radix) {
            digits = 1;
            if (fraction) overflow |= digit != 0;
            else if (number > (mask - digit) / radix) overflow = 1;
            else number = number * radix + digit;
        } else if (!fraction && (styles & 32u) && text[i] == '.') fraction = 1;
        else if (fraction || !(styles & 64u) || text[i] != ',' || !digits) break;
    }
    if (!digits) return EVERYDAY_NUMBER_FORMAT;
    if (styles & 2u)
        while (i < size && number_white_space(text[i])) ++i;
    if (!signed_input && (styles & 8u) && i < size && (text[i] == '+' || text[i] == '-')) {
        negative = text[i++] == '-';
        if (styles & 2u)
            while (i < size && number_white_space(text[i])) ++i;
    }
    while (i < size && !text[i]) ++i;
    if (i != size) return EVERYDAY_NUMBER_FORMAT;
    if (overflow || (radix == 10 && (is_signed ? number > sign_bit - (unsigned)!negative : negative && number)))
        return EVERYDAY_NUMBER_OVERFLOW;
    *bits = negative ? (UINT64_C(0) - number) & mask : number;
    return EVERYDAY_NUMBER_OK;
}

static xxemul_dotnet_value everyday_integer(uint8_t kind, uint64_t bits);

static xxemul_status everyday_number_error(xxemul_dotnet_vm *vm, everyday_number_status error, uint8_t kind)
{
    static const char *const types[] = {
        "a signed byte", "an unsigned byte", "an Int16", "a UInt16", "an Int32",
        "a UInt32", "an Int64", "a UInt64", "a Single", "a Double"
    };
    char message[96];
    if (error == EVERYDAY_NUMBER_FORMAT)
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Input string was not in a correct format.", NULL);
    snprintf(message, sizeof(message), "Value was either too large or too small for %s.",
        kind == 3 ? "a character" : types[kind - 4]);
    return xxemul_dotnet_vm_raise_detail(vm, "System.OverflowException", message, NULL);
}

static xxemul_status everyday_parse_integer(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                            const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                            size_t count, uint8_t kind, xxemul_dotnet_value *out)
{
    size_t size = 0;
    int try_parse = !strcmp(m->name, "TryParse");
    int64_t styles = 7;
    uint64_t bits;
    const char *text, *sig = m->signature;
    char expected[152];
    int styled = strstr(sig, "System.Globalization.NumberStyles") != NULL;
    int provider = strstr(sig, "System.IFormatProvider") != NULL;
    const number_culture *culture;
    char *normalized;
    xxemul_status status;
    everyday_number_status parsed;
    if (m->has_this || count != 1u + (unsigned)styled + (unsigned)provider + (unsigned)try_parse ||
        (try_parse && styled != provider)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    snprintf(expected, sizeof(expected), "(System.String%s%s%s%s%s)%s",
        styled ? ",System.Globalization.NumberStyles" : "", provider ? ",System.IFormatProvider" : "",
        try_parse ? "," : "", try_parse ? m->type_name : "", try_parse ? "&" : "",
        try_parse ? "System.Boolean" : m->type_name);
    if (try_parse) --count;
    if (strcmp(sig, expected)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    text = get_string(vm, a[0], &size);
    if (styled && !integer(a[1], &styles)) return XXEMUL_STATUS_DECODE_ERROR;
    if (styles < 0 || styles > 1023 || ((styles & 512) && (styles & ~515)))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "An undefined NumberStyles value is being used.", "style");
    status = number_provider(h, vm, provider ? a[count - 1] : object_value(0), &culture);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!text && !try_parse)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "String");
    normalized = NULL;
    if (text && !(styles & 512)) {
        int found = number_styled(culture, text, size, (unsigned)styles, 0, &normalized, &size);
        if (found < 0) return XXEMUL_STATUS_LIMIT_REACHED;
        if (!found) text = NULL;
        styles = 36;
    }
    bits = 0;
    parsed = !text ? EVERYDAY_NUMBER_FORMAT : everyday_integer_text(normalized ? normalized : text, size, (unsigned)styles, primitive_integer_width(kind, vm), primitive_integer_signed(kind), &bits);
    /* A point keeps the sign of zero. */
    if (normalized && parsed == EVERYDAY_NUMBER_OK && !primitive_integer_signed(kind) && normalized[0] == '-' && strchr(normalized, '.'))
        parsed = EVERYDAY_NUMBER_OVERFLOW;
    if (parsed != EVERYDAY_NUMBER_OK) bits = 0;
    free(normalized);
    if (try_parse) {
        status = xxemul_dotnet_vm_write_reference(vm, a[count], everyday_integer(kind, bits));
        if (status != XXEMUL_STATUS_OK) return status;
        *out = value(XXEMUL_DOTNET_VALUE_I4, parsed == EVERYDAY_NUMBER_OK);
        return XXEMUL_STATUS_OK;
    }
    if (parsed != EVERYDAY_NUMBER_OK) return everyday_number_error(vm, parsed, kind);
    *out = everyday_integer(kind, bits);
    return XXEMUL_STATUS_OK;
}

static double everyday_number(xxemul_dotnet_value number)
{
    double result;
    memcpy(&result, &number.bits, sizeof(result));
    return result;
}

static xxemul_dotnet_value everyday_float(double number)
{
    uint64_t bits;
    memcpy(&bits, &number, sizeof(bits));
    return value(XXEMUL_DOTNET_VALUE_F, bits);
}

static double everyday_round_even(double x)
{
    double whole, fraction;
    if (!isfinite(x)) return x;
    fraction = modf(x, &whole);
    if (fabs(fraction) > 0.5 || (fabs(fraction) == 0.5 && fmod(whole, 2.0) != 0.0)) whole += copysign(1.0, x);
    return whole;
}

static int everyday_type_parameter(const char *signature, char *name, size_t size)
{
    const char *end = strpbrk(signature + 1, ",)");
    size_t length;
    if (!end || (length = (size_t)(end - signature - 1)) >= size) return 0;
    memcpy(name, signature + 1, length);
    name[length] = 0;
    return 1;
}

static uint64_t everyday_magnitude(uint8_t kind, const xxemul_dotnet_vm *vm, uint64_t bits, int *negative)
{
    unsigned width = primitive_integer_width(kind, vm);
    uint64_t sign_bit = UINT64_C(1) << (width - 1), mask = sign_bit | (sign_bit - 1);
    bits &= mask;
    *negative = primitive_integer_signed(kind) && (bits & sign_bit) != 0;
    return *negative ? (UINT64_C(0) - bits) & mask : bits;
}

static xxemul_dotnet_value everyday_integer(uint8_t kind, uint64_t bits)
{
    if (kind == 4 && (bits & 0x80u)) bits |= UINT32_C(0xffffff00);
    if (kind == 6 && (bits & 0x8000u)) bits |= UINT32_C(0xffff0000);
    return kind >= 10 ? value(XXEMUL_DOTNET_VALUE_I8, bits) : value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)bits);
}

static xxemul_status everyday_char(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    uint32_t ch;
    unsigned answer, category;
    double number;
    int information = strcmp(m->type_name, "System.Char") != 0, kind;
    if (m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 2 && !strncmp(m->signature, "(System.String,System.Int32)", 28)) {
        everyday_text text;
        int32_t index = (int32_t)a[1].bits;
        int pair;
        xxemul_status status;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "s");
        status = everyday_read_text(h, vm, a[0], &text);
        if (status != XXEMUL_STATUS_OK) return status;
        pair = index >= 0 && (size_t)index < text.length;
        ch = pair ? text.units[index] : 0;
        /* A pair of surrogates is one character, except for the questions about surrogates. */
        if (pair && (size_t)index + 1 < text.length && ch >= 0xd800 && ch < 0xdc00 && text.units[index + 1] >= 0xdc00 && text.units[index + 1] < 0xe000 &&
            strcmp(m->name, "IsSurrogate"))
            ch = 0x10000 + ((ch - 0xd800) << 10) + (text.units[index + 1] - 0xdc00u);
        host_free(h, text.units, text.bytes);
        if (!pair)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", information && strcmp(m->name, "GetUnicodeCategory") ?
                "Index was out of range. Must be non-negative and less than the size of the collection." :
                "Specified argument was out of the range of valid values.", "index");
    } else if (count == 1 && a[0].kind == XXEMUL_DOTNET_VALUE_I4 && !strncmp(m->signature, "(System.Char)", 13)) ch = (uint16_t)a[0].bits;
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    category = information ? unicode_category(ch) : unicode_char_category(ch);
    if (!strcmp(m->name, "GetUnicodeCategory")) answer = category;
    else if (!strcmp(m->name, "GetNumericValue")) {
        unicode_number(ch, &number);
        *out = everyday_float(number);
        return XXEMUL_STATUS_OK;
    } else if (information && (!strcmp(m->name, "GetDecimalDigitValue") || !strcmp(m->name, "GetDigitValue"))) {
        kind = unicode_number(ch, &number);
        answer = kind >= (m->name[4] == 'c' ? 2 : 1) ? (unsigned)number : UINT32_MAX;
    } else if (information) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else if (!strcmp(m->name, "IsWhiteSpace")) answer = ch < 0x10000 && everyday_space((uint16_t)ch);
    else if (!strcmp(m->name, "IsLetter")) answer = category < 5;
    else if (!strcmp(m->name, "IsDigit")) answer = category == 8;
    else if (!strcmp(m->name, "IsNumber")) answer = category >= 8 && category <= 10;
    else if (!strcmp(m->name, "IsLetterOrDigit")) answer = category < 5 || category == 8;
    else if (!strcmp(m->name, "IsUpper")) answer = category == 0;
    else if (!strcmp(m->name, "IsLower")) answer = category == 1;
    else if (!strcmp(m->name, "IsControl")) answer = category == 14;
    else if (!strcmp(m->name, "IsSurrogate")) answer = category == 16;
    else if (!strcmp(m->name, "IsPunctuation")) answer = category >= 18 && category <= 24;
    else if (!strcmp(m->name, "IsSeparator")) answer = category >= 11 && category <= 13;
    else if (!strcmp(m->name, "IsSymbol")) answer = category >= 25 && category <= 28;
    else if (!strcmp(m->name, "ToUpperInvariant")) answer = unicode_upper((uint16_t)ch, LETTERS_INVARIANT);
    else if (!strcmp(m->name, "ToLowerInvariant")) answer = unicode_lower((uint16_t)ch, LETTERS_INVARIANT);
    else if (!strcmp(m->name, "ToUpper")) answer = unicode_upper((uint16_t)ch, unicode_letters(h, vm, 0));
    else if (!strcmp(m->name, "ToLower")) answer = unicode_lower((uint16_t)ch, unicode_letters(h, vm, 0));
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *out = value(XXEMUL_DOTNET_VALUE_I4, answer);
    return XXEMUL_STATUS_OK;
}

static const xxemul_dotnet_class *everyday_enum_class(const xxemul_dotnet_program *program, const char *name, size_t length)
{
    char text[256];
    size_t i;
    for (i = 0; i < program->type_def_count; ++i) {
        const xxemul_dotnet_class *type = &program->types[i];
        if (type->name && strlen(type->name) == length && !memcmp(type->name, name, length)) return type;
    }
    if (length < sizeof(text)) {
        memcpy(text, name, length);
        text[length] = 0;
        return xxemul_dotnet_library_enum(text);
    }
    return NULL;
}

static everyday_number_status everyday_enum_text(const xxemul_dotnet_class *type, const char *text, size_t length, int ignore_case, uint64_t *bits)
{
    size_t first = 0;
    while (first < length && number_white_space(text[first])) ++first;
    if (first == length) return EVERYDAY_NUMBER_FORMAT;
    if (text[first] == '+' || text[first] == '-' || (text[first] >= '0' && text[first] <= '9')) {
        everyday_number_status parsed = everyday_integer_text(text, length, 7,
            8u << ((type->enum_kind - 4u) / 2u), primitive_integer_signed(type->enum_kind), bits);
        if (parsed != EVERYDAY_NUMBER_FORMAT) return parsed;
    }
    *bits = 0;
    while (first < length) {
        size_t end = first, last, i;
        while (end < length && text[end] != ',') ++end;
        last = end;
        while (first < last && number_white_space(text[first])) ++first;
        while (last > first && number_white_space(text[last - 1])) --last;
        for (i = 0; i < type->enum_member_count; ++i) {
            const char *name = type->enum_members[i].name;
            size_t j, size = last - first;
            if (strlen(name) != size) continue;
            for (j = 0; j < size; ++j) {
                uint16_t left = (unsigned char)text[first + j], right = (unsigned char)name[j];
                if (ignore_case ? everyday_upper(left) != everyday_upper(right) : left != right) break;
            }
            if (j == size) break;
        }
        if (i == type->enum_member_count) return EVERYDAY_NUMBER_FORMAT;
        *bits |= type->enum_members[i].bits;
        if (end == length) return EVERYDAY_NUMBER_OK;
        first = end + 1;
    }
    return EVERYDAY_NUMBER_FORMAT;
}

static int everyday_int32_list(xxemul_dotnet_vm *vm, uint32_t reference, int32_t *items, size_t *count)
{
    size_t i;
    if (xxemul_dotnet_vm_array_length(vm, reference, count) != XXEMUL_STATUS_OK) return 0;
    for (i = 0; i < *count && i < 32; ++i) {
        xxemul_dotnet_value item;
        if (xxemul_dotnet_vm_array_get(vm, reference, i, &item) != XXEMUL_STATUS_OK) return 0;
        items[i] = (int32_t)(uint32_t)item.bits;
    }
    return 1;
}
/* Array.CreateInstance: the other members of Array are elsewhere. */
static xxemul_status everyday_array_create(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                           const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    static const char *const parameters[] = {"length1", "length2", "length3"};
    int32_t lengths[32] = {0}, lowers[32] = {0};
    size_t rank = count - 1, i;
    bcl_object *o;
    uint32_t array;
    xxemul_status status;
    const int lists = !strncmp(m->signature, "(System.Type,System.Int32[]", 27);
    if (m->has_this || count < 2 || strcmp(m->name, "CreateInstance") || strstr(m->signature, "Int64")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "elementType");
    if (lists) {
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "lengths");
        if (count == 3 && !a[2].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "lowerBounds");
        if (!everyday_int32_list(vm, (uint32_t)a[1].bits, lengths, &rank)) return XXEMUL_STATUS_DECODE_ERROR;
        if (count == 3) {
            if (!everyday_int32_list(vm, (uint32_t)a[2].bits, lowers, &i)) return XXEMUL_STATUS_DECODE_ERROR;
            if (i != rank) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Number of lengths and lowerBounds must match.", NULL);
        }
        if (!rank) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Must provide at least one rank.", NULL);
        if (rank > 32) return xxemul_dotnet_vm_raise_detail(vm, "System.TypeLoadException", NULL, NULL);
    } else
        for (i = 0; i < rank; ++i) lengths[i] = (int32_t)(uint32_t)a[i + 1].bits;
    for (i = 0; i < rank; ++i)
        if (lengths[i] < 0) {
            char name[16];
            if (lists) snprintf(name, sizeof(name), "lengths[%u]", (unsigned)i);
            else snprintf(name, sizeof(name), "%s", rank == 1 ? "length" : parameters[i]);
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.", name);
        }
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (!o || o->kind != BCL_TYPE || !o->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(o->name, "System.Void")) return xxemul_dotnet_vm_raise_detail(vm, "System.NotSupportedException", "Arrays of System.Void are not supported.", NULL);
    status = xxemul_dotnet_vm_create_array(vm, o->name, (unsigned)rank, lengths, lowers, &array);
    if (status == XXEMUL_STATUS_OK) *out = object_value(array);
    return status;
}
static xxemul_status everyday_buffer(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                     xxemul_dotnet_value *out)
{
    const int copy = EVERYDAY_MATCH("BlockCopy", "(System.Array,System.Int32,System.Array,System.Int32,System.Int32)System.Void", 5, 0);
    const int length = EVERYDAY_MATCH("ByteLength", "(System.Array)System.Int32", 1, 0), get = EVERYDAY_MATCH("GetByte", "(System.Array,System.Int32)System.Byte", 2, 0);
    const int set = EVERYDAY_MATCH("SetByte", "(System.Array,System.Int32,System.Byte)System.Void", 3, 0);
    size_t sizes[2] = {0}, i;
    if (!copy && !length && !get && !set) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (i = 0; i < (copy ? 2u : 1u); ++i)
        if (!a[i * 2].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, copy ? i ? "dst" : "src" : "array");
    for (i = 0; i < (copy ? 2u : 1u); ++i) {
        unsigned width = xxemul_dotnet_vm_array_item_size(vm, (uint32_t)a[i * 2].bits);
        if (!width || xxemul_dotnet_vm_array_length(vm, (uint32_t)a[i * 2].bits, &sizes[i]) != XXEMUL_STATUS_OK)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Object must be an array of primitives.", copy ? i ? "dest" : "src" : "array");
        sizes[i] *= width;
    }
    if (length) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)sizes[0]);
        return XXEMUL_STATUS_OK;
    }
    if (copy) {
        static const char *const names[] = {"srcOffset", "dstOffset", "count"};
        static const uint8_t order[] = {1, 3, 4};
        for (i = 0; i < 3; ++i)
            if ((int32_t)(uint32_t)a[order[i]].bits < 0)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.", names[i]);
        if (a[1].bits + a[4].bits > sizes[0] || a[3].bits + a[4].bits > sizes[1])
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Offset and length were out of bounds for the array or count is greater than "
                                                 "the number of elements from index to the end of the source collection.", NULL);
        return xxemul_dotnet_vm_copy_bytes(vm, (uint32_t)a[0].bits, (size_t)a[1].bits, (uint32_t)a[2].bits, (size_t)a[3].bits, (size_t)a[4].bits);
    }
    if (a[1].bits >= sizes[0]) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", NULL, "index");
    {
        uint32_t bytes;
        xxemul_status status = xxemul_dotnet_vm_new_array(vm, "System.Byte", 1, &bytes);
        if (status == XXEMUL_STATUS_OK && set) status = xxemul_dotnet_vm_array_set(vm, bytes, 0, a[2]);
        if (status == XXEMUL_STATUS_OK)
            status = set ? xxemul_dotnet_vm_copy_bytes(vm, bytes, 0, (uint32_t)a[0].bits, (size_t)a[1].bits, 1)
                         : xxemul_dotnet_vm_copy_bytes(vm, (uint32_t)a[0].bits, (size_t)a[1].bits, bytes, 0, 1);
        if (status == XXEMUL_STATUS_OK && get) status = xxemul_dotnet_vm_array_get(vm, bytes, 0, out);
        return status;
    }
}

static uint8_t everyday_number_kind(const xxemul_dotnet_vm *vm, const char *name);
static xxemul_status everyday_enum_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                        const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    const xxemul_dotnet_class *type;
    const char *name = m->name, *sig = m->signature;
    const char *type_name;
    size_t type_length, i;
    int try_parse = !strcmp(name, "TryParse"), parse = !strcmp(name, "Parse");
    int get_type = EVERYDAY_MATCH("GetUnderlyingType", "(System.Type)System.Type", 1, 0);
    int get_names = EVERYDAY_MATCH("GetNames", "(System.Type)System.String[]", 1, 0);
    int get_values = EVERYDAY_MATCH("GetValues", "(System.Type)System.Array", 1, 0);
    int get_name = EVERYDAY_MATCH("GetName", "(System.Type,System.Object)System.String", 2, 0);
    int is_defined = EVERYDAY_MATCH("IsDefined", "(System.Type,System.Object)System.Boolean", 2, 0);
    int to_object = count == 2 && !m->has_this && !strcmp(name, "ToObject");
    if (m->has_this && count == 1 && !strcmp(name, "GetTypeCode")) {
        /* The element types from Boolean to Double and the type codes have the same order. */
        const char *own = a[0].bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits) : NULL;
        unsigned kind = own ? everyday_number_kind(vm, own) : 0;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        if (!kind || kind > 13) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *out = value(XXEMUL_DOTNET_VALUE_I4, kind + 1);
        return XXEMUL_STATUS_OK;
    }
    if (try_parse) {
        const char *prefix = count == 2 ? "(System.String," : "(System.String,System.Boolean,";
        size_t prefix_size = strlen(prefix);
        const char *end;
        if (m->has_this || (count != 2 && count != 3) || strncmp(sig, prefix, prefix_size)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type_name = sig + prefix_size;
        end = strchr(type_name, '&');
        if (!end || strcmp(end, "&)System.Boolean")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type_length = (size_t)(end - type_name);
    } else {
        bcl_object *o;
        parse = EVERYDAY_MATCH("Parse", "(System.Type,System.String)System.Object", 2, 0) ||
                EVERYDAY_MATCH("Parse", "(System.Type,System.String,System.Boolean)System.Object", 3, 0);
        if (!parse && !get_names && !get_values && !get_name && !is_defined && !get_type && !to_object) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "enumType");
        if (parse && !a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "value");
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_TYPE || !o->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        type_name = o->name;
        type_length = strlen(type_name);
    }
    type = everyday_enum_class(program, type_name, type_length);
    if (!type || !type->enum_kind) {
        if (is_defined && a[1].bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Exception of type 'System.ArgumentException' was thrown.", NULL);
        if (to_object && !strcmp(sig, "(System.Type,System.Object)System.Object") && !a[1].bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "value");
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Type provided must be an Enum.", try_parse || get_name ? NULL : "enumType");
    }
    if (to_object) {
        xxemul_dotnet_value number = a[1];
        uint32_t reference;
        xxemul_status status;
        if (!strcmp(sig, "(System.Type,System.Object)System.Object")) {
            const xxemul_dotnet_class *other = xxemul_dotnet_vm_enum_type(vm, (uint32_t)a[1].bits);
            const char *other_name = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[1].bits);
            uint8_t kind = other ? other->enum_kind : other_name ? xxemul_dotnet_primitive_type(other_name) : 0;
            if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "value");
            if (kind < 2 || kind > 11 || xxemul_dotnet_vm_unbox(vm, (uint32_t)a[1].bits, &number) != XXEMUL_STATUS_OK)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "The value passed in must be an enum base or an underlying type for an enum, "
                                                     "such as an Int32.", "value");
            if (number.kind == XXEMUL_DOTNET_VALUE_I4 && (kind == 4 || kind == 6 || kind == 8)) number.bits = (uint64_t)(int64_t)(int32_t)(uint32_t)number.bits;
        } else if (!strcmp(sig, "(System.Type,System.SByte)System.Object") || !strcmp(sig, "(System.Type,System.Int16)System.Object") ||
                   !strcmp(sig, "(System.Type,System.Int32)System.Object")) number.bits = (uint64_t)(int64_t)(int32_t)(uint32_t)number.bits;
        status = xxemul_dotnet_vm_box(vm, type->name, everyday_integer(type->enum_kind, number.bits), &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }

    if (get_type) {
        static const char *const names[] = {"System.SByte", "System.Byte", "System.Int16", "System.UInt16",
                                            "System.Int32", "System.UInt32", "System.Int64", "System.UInt64"};
        return bcl_type_object(h, vm, names[type->enum_kind - 4], out);
    }
    if (try_parse || parse) {
        uint64_t bits = 0;
        size_t length = 0;
        const char *text = get_string(vm, a[try_parse ? 0 : 1], &length);
        int ignore_case = count == 3 && a[try_parse ? 1 : 2].bits != 0;
        everyday_number_status parsed;
        xxemul_dotnet_value item;
        if (ignore_case) {
            for (i = 0; i < length; ++i)
                if ((unsigned char)text[i] >= 128) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (!text && parse) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        parsed = text ? everyday_enum_text(type, text, length, ignore_case, &bits) : EVERYDAY_NUMBER_FORMAT;
        item = everyday_integer(type->enum_kind, parsed == EVERYDAY_NUMBER_OK ? bits : 0);
        if (try_parse) {
            xxemul_status status = xxemul_dotnet_vm_write_reference(vm, a[count - 1], item);
            if (status != XXEMUL_STATUS_OK) return status;
            *out = value(XXEMUL_DOTNET_VALUE_I4, parsed == EVERYDAY_NUMBER_OK);
            return XXEMUL_STATUS_OK;
        }
        if (parsed != EVERYDAY_NUMBER_OK) {
            char message[256];
            size_t first = 0, last;
            if (parsed == EVERYDAY_NUMBER_OVERFLOW) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            while (first < length && number_white_space(text[first])) ++first;
            last = first + strcspn(text + first, ",");
            while (last > first && number_white_space(text[last - 1])) --last;
            /* With several names the message has the one that is unknown. */
            if (first == length) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Must specify valid information for parsing in the string.", NULL);
            if (strchr(text + first, ',') || last - first > 200) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            snprintf(message, sizeof(message), "Requested value '%.*s' was not found.", (int)(last - first), text + first);
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, NULL);
        }
        {
            uint32_t reference;
            xxemul_status status = xxemul_dotnet_vm_box(vm, type->name, item, &reference);
            if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
            return status;
        }
    }

    if (get_names || get_values) {
        uint32_t array;
        xxemul_status status = xxemul_dotnet_vm_new_array(vm, get_names ? "System.String" : type->name, type->enum_member_count, &array);
        if (status != XXEMUL_STATUS_OK) return status;
        for (i = 0; i < type->enum_member_count; ++i) {
            xxemul_dotnet_value item;
            if (get_names) {
                const char *label = type->enum_members[i].name;
                status = text_result(vm, label, strlen(label), &item);
                if (status != XXEMUL_STATUS_OK) return status;
            } else item = everyday_integer(type->enum_kind, type->enum_members[i].bits);
            status = xxemul_dotnet_vm_array_set(vm, array, i, item);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        *out = object_value(array);
        return XXEMUL_STATUS_OK;
    }
    if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "value");
    if (is_defined) {
        size_t length;
        const char *text = get_string(vm, a[1], &length);
        if (text) {
            for (i = 0; i < type->enum_member_count; ++i) {
                const char *label = type->enum_members[i].name;
                if (strlen(label) == length && !memcmp(label, text, length)) break;
            }
            *out = value(XXEMUL_DOTNET_VALUE_I4, i < type->enum_member_count);
            return XXEMUL_STATUS_OK;
        }
    }
    {
        const xxemul_dotnet_class *other = xxemul_dotnet_vm_enum_type(vm, (uint32_t)a[1].bits);
        const char *other_name = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[1].bits);
        uint8_t kind = other ? other->enum_kind : other_name ? xxemul_dotnet_primitive_type(other_name) : 0;
        unsigned width = primitive_integer_width(type->enum_kind, vm);
        uint64_t mask = UINT64_MAX >> (64u - width);
        xxemul_dotnet_value item;
        xxemul_status status;
        if (is_defined && !other && kind >= 4 && kind <= 11 && kind != type->enum_kind) {
            static const char *const names[] = {"System.SByte", "System.Byte", "System.Int16", "System.UInt16",
                                                "System.Int32", "System.UInt32", "System.Int64", "System.UInt64"};
            char message[256];
            snprintf(message, sizeof(message), "Enum underlying type and the object must be same type or object must be a String. Type passed in "
                     "was '%s'; the enum underlying type was '%s'.", other_name, names[type->enum_kind - 4]);
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", message, NULL);
        }
        if (kind < 4 || kind > 11 || (is_defined && (kind != type->enum_kind || (other && other != type))))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        status = xxemul_dotnet_vm_unbox(vm, (uint32_t)a[1].bits, &item);
        /* A number of another type is compared with its sign: -1 is no member of an enum of bytes. */
        if (kind != type->enum_kind && status == XXEMUL_STATUS_OK) {
            uint64_t bits = item.bits, wide;
            if (item.kind == XXEMUL_DOTNET_VALUE_I4 && primitive_integer_signed(kind)) bits = (uint64_t)(int64_t)(int32_t)(uint32_t)bits;
            wide = everyday_integer(type->enum_kind, bits).bits & mask;
            if (primitive_integer_signed(type->enum_kind) && width < 64 && (wide >> (width - 1) & 1)) wide |= ~mask;
            if (wide != bits) {
                *out = object_value(0);
                return XXEMUL_STATUS_OK;
            }
            item.bits = bits;
        }
        if (status != XXEMUL_STATUS_OK) return status;
        if (get_name) {
            size_t end = type->enum_member_count;
            i = 0;
            while (i < end) {
                size_t mid = i + (end - i - 1) / 2;
                uint64_t bits = item.bits & mask;
                if (type->enum_members[mid].bits == bits) {
                    const char *label = type->enum_members[mid].name;
                    if (enum_ambiguous(type, bits)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    return text_result(vm, label, strlen(label), out);
                }
                if (type->enum_members[mid].bits < bits) i = mid + 1;
                else end = mid;
            }
            *out = object_value(0);
        } else {
            for (i = 0; i < type->enum_member_count; ++i)
                if (type->enum_members[i].bits == (item.bits & mask)) break;
            *out = value(XXEMUL_DOTNET_VALUE_I4, i < type->enum_member_count);
        }
        return XXEMUL_STATUS_OK;
    }
}

static xxemul_status everyday_math(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    char parameter[32], expected[128];
    uint8_t kind;
    double x, y = 0.0, answer;
    const char *result_type, *name = m->name;
    uint64_t magnitude;
    int negative;
    if (m->has_this || !count || !everyday_type_parameter(m->signature, parameter, sizeof(parameter))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    kind = xxemul_dotnet_primitive_type(parameter);
    if (!kind || kind > 13) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 3 && !strcmp(name, "DivRem") && (kind == 8 || kind == 10)) {
        int64_t dividend, divisor;
        xxemul_status status;
        snprintf(expected, sizeof(expected), "(%s,%s,%s&)%s", parameter, parameter, parameter, parameter);
        if (strcmp(expected, m->signature) || !integer(a[0], &dividend) || !integer(a[1], &divisor))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!divisor) return xxemul_dotnet_vm_raise_type(vm, "System.DivideByZeroException");
        if (divisor == -1 && dividend == (kind == 8 ? INT32_MIN : INT64_MIN))
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        status = xxemul_dotnet_vm_write_reference(vm, a[2], everyday_integer(kind, (uint64_t)(dividend % divisor)));
        if (status == XXEMUL_STATUS_OK) *out = everyday_integer(kind, (uint64_t)(dividend / divisor));
        return status;
    }
    if (!strcmp(name, "Min") || !strcmp(name, "Max") || !strcmp(name, "Sign") || !strcmp(name, "Abs")) {
        int sign = !strcmp(name, "Sign"), absolute = !strcmp(name, "Abs");
        result_type = sign ? "System.Int32" : parameter;
        if (sign || absolute) snprintf(expected, sizeof(expected), "(%s)%s", parameter, result_type);
        else snprintf(expected, sizeof(expected), "(%s,%s)%s", parameter, parameter, result_type);
        if (strcmp(expected, m->signature) || kind < 4 || (sign || absolute ? count != 1 : count != 2))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (kind >= 12) {
            x = everyday_number(a[0]);
            if (sign) {
                if (isnan(x)) return xxemul_dotnet_vm_raise_type(vm, "System.ArithmeticException");
                *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)((x > 0) - (x < 0)));
            } else if (absolute) *out = everyday_float(fabs(x));
            else {
                int minimum = !strcmp(name, "Min");
                y = everyday_number(a[1]);
                /* Framework Min/Max preserve the first NaN and otherwise
                 * use the second operand for equal floating-point values. */
                if (!strcmp(m->assembly_name, "mscorlib") || x != y || x != 0.0)
                    *out = isnan(x) || (minimum ? x < y : x > y) ? a[0] : a[1];
                else *out = (minimum ? signbit(x) : signbit(y)) ? a[0] : a[1];
            }
        } else if (sign || absolute) {
            unsigned width = primitive_integer_width(kind, vm);
            if (!primitive_integer_signed(kind)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            magnitude = everyday_magnitude(kind, vm, a[0].bits, &negative);
            if (sign) *out = value(XXEMUL_DOTNET_VALUE_I4, negative ? UINT32_MAX : (unsigned)(magnitude != 0));
            else {
                if (magnitude == (UINT64_C(1) << (width - 1))) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
                *out = everyday_integer(kind, magnitude);
            }
        } else {
            int order = primitive_compare(vm, kind, a[0].bits, a[1].bits);
            *out = (!strcmp(name, "Min") ? order < 0 : order > 0) ? a[0] : a[1];
        }
        return XXEMUL_STATUS_OK;
    }
    if (kind != 13) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    x = everyday_number(a[0]);
    if (EVERYDAY_MATCH("Round", "(System.Double,System.Int32)System.Double", 2, 0) ||
        EVERYDAY_MATCH("Round", "(System.Double,System.MidpointRounding)System.Double", 2, 0) ||
        EVERYDAY_MATCH("Round", "(System.Double,System.Int32,System.MidpointRounding)System.Double", 3, 0)) {
        int64_t digits = 0, mode = 0;
        double scale;
        if (strstr(m->signature, "System.Int32") && !integer(a[1], &digits)) return XXEMUL_STATUS_DECODE_ERROR;
        if (strstr(m->signature, "System.MidpointRounding") && !integer(a[count - 1], &mode)) return XXEMUL_STATUS_DECODE_ERROR;
        if (digits < 0 || digits > 15) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if (mode < 0 || mode > 1) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        scale = pow(10.0, (double)digits);
        if (fabs(x) < 1e16) {
            double scaled = x * scale;
            x = (mode == 0 ? everyday_round_even(scaled) : round(scaled)) / scale;
        }
        *out = everyday_float(x);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(m->signature, "(System.Double)System.Double")) {
        static const struct { const char *name; double (*call)(double), (*x86)(double); } unary[] = {
            {"Sin", math_sin, math_sin}, {"Cos", math_cos, math_cos}, {"Tan", math_tan, math_tan},
            {"Asin", asin, math_asin}, {"Acos", acos, math_acos}, {"Atan", atan, math_atan},
            {"Sinh", sinh, sinh}, {"Cosh", cosh, cosh}, {"Tanh", tanh, tanh}, {"Exp", exp, math_exponential},
            {"Log", log, math_log}, {"Log10", log10, math_log10}, {"Round", everyday_round_even, everyday_round_even}
        };
        const int x86 = xxemul_dotnet_vm_get_program(vm)->pointer_size == 4;
        size_t i;
        for (i = 0; i < sizeof(unary) / sizeof(*unary); ++i) {
            if (strcmp(unary[i].name, name)) continue;
            *out = everyday_float(math_nan((x86 ? unary[i].x86 : unary[i].call)(x), x, 0));
            return XXEMUL_STATUS_OK;
        }
    }
    if (count != 2 || strcmp(m->signature, "(System.Double,System.Double)System.Double")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    y = everyday_number(a[1]);
    if (!strcmp(name, "Atan2")) answer = isinf(x) && isinf(y) ? NAN : xxemul_dotnet_vm_get_program(vm)->pointer_size == 4 ? math_atan2(x, y) : atan2(x, y);
    else if (!strcmp(name, "IEEERemainder")) answer = remainder(x, y);
    else if (!strcmp(name, "Log")) {
        if (isnan(x)) answer = x;
        else if (isnan(y)) answer = y;
        else if (y == 1.0 || (x != 1.0 && (y == 0.0 || y == INFINITY))) answer = NAN;
        else answer = xxemul_dotnet_vm_get_program(vm)->pointer_size == 4 ? math_log(x) / math_log(y) : log(x) / log(y);
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *out = everyday_float(math_nan(answer, x, y));
    return XXEMUL_STATUS_OK;
}

static xxemul_status everyday_radix(xxemul_dotnet_vm *vm, const xxemul_dotnet_value *a,
                                    uint8_t input_kind, uint8_t output_kind,
                                    xxemul_dotnet_value *out)
{
    int64_t base;
    unsigned radix, width;
    uint64_t sign_bit, mask, number = 0;
    if (!integer(a[1], &base)) return XXEMUL_STATUS_DECODE_ERROR;
    if (base != 2 && base != 8 && base != 10 && base != 16)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Invalid Base.", NULL);
    radix = (unsigned)base;
    width = primitive_integer_width(output_kind ? output_kind : input_kind, vm);
    sign_bit = UINT64_C(1) << (width - 1);
    mask = sign_bit | (sign_bit - 1);
    if (!output_kind) {
        static const char digits[] = "0123456789abcdef";
        char buffer[66], *start = buffer + sizeof(buffer);
        int negative = 0;
        if (radix == 10) number = everyday_magnitude(input_kind, vm, a[0].bits, &negative);
        else number = a[0].bits & mask;
        do {
            *--start = digits[number % radix];
            number /= radix;
        } while (number);
        if (negative) *--start = '-';
        return text_result(vm, start, (size_t)(buffer + sizeof(buffer) - start), out);
    } else {
        size_t size, i = 0, first;
        int negative = 0;
        const char *text = get_string(vm, a[0], &size);
        if (text) {
            if (!size) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                "Index was out of range. Must be non-negative and less than the size of the collection.", "startIndex");
            if (size && (text[0] == '+' || text[0] == '-')) {
                negative = text[i++] == '-';
                if (negative && radix != 10) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                    "String cannot contain a minus sign if the base is not 10.", NULL);
            }
            if (radix == 16 && size - i >= 2 && text[i] == '0' && (text[i + 1] == 'x' || text[i + 1] == 'X')) i += 2;
            first = i;
            for (; i < size; ++i) {
                unsigned digit = everyday_digit(text[i]);
                if (digit >= radix) break;
                if (number > (mask - digit) / radix) return everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, output_kind);
                number = number * radix + digit;
            }
            if (i != size || i == first) return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", i == first ?
                "Could not find any recognizable digits." : "Additional non-parsable characters are at the end of the string.", NULL);
            if (radix == 10 && (primitive_integer_signed(output_kind) ? number > sign_bit - (unsigned)!negative : negative))
                return everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, output_kind);
        }
        *out = everyday_integer(output_kind, negative ? (UINT64_C(0) - number) & mask : number);
        return XXEMUL_STATUS_OK;
    }
}

static xxemul_status everyday_convert_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value input, xxemul_dotnet_value provider,
                                           uint8_t kind, xxemul_dotnet_value *out)
{
    size_t size;
    const char *text = get_string(vm, input, &size);
    const number_culture *culture = NULL;
    char *normalized;
    if (!text && kind != 3) {
        *out = kind >= 12 ? everyday_float(0.0) : everyday_integer(kind, 0);
        return XXEMUL_STATUS_OK;
    }
    if (kind == 2 || kind == 3) {
        everyday_text units;
        size_t first = 0, last;
        int success = 0;
        xxemul_status status;
        if (!text) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        status = everyday_read_text(h, vm, input, &units);
        if (status != XXEMUL_STATUS_OK) return status;
        last = units.length;
        if (kind == 3) {
            if (last == 1) {
                *out = everyday_integer(kind, units.units[0]);
                success = 1;
            }
        } else {
            static const uint16_t yes[] = {'T', 'R', 'U', 'E'}, no[] = {'F', 'A', 'L', 'S', 'E'};
            while (first < last && (!units.units[first] || everyday_space(units.units[first]))) ++first;
            while (last > first && (!units.units[last - 1] || everyday_space(units.units[last - 1]))) --last;
            if (last - first == 4 && !everyday_ordinal(units.units + first, yes, 4, 1)) success = 2;
            if (last - first == 5 && !everyday_ordinal(units.units + first, no, 5, 1)) success = 1;
            if (success) *out = everyday_integer(kind, (unsigned)(success == 2));
        }
        host_free(h, units.units, units.bytes);
        return success ? XXEMUL_STATUS_OK : xxemul_dotnet_vm_raise_detail(vm, "System.FormatException",
            kind == 2 ? "String was not recognized as a valid Boolean." : "String must be exactly one character long.", NULL);
    }
    {
        xxemul_status status = number_provider(h, vm, provider, &culture);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    if (kind < 12) {
        uint64_t bits;
        everyday_number_status parsed;
        if (number_styled(culture, text, size, 7, 0, &normalized, &size) < 0) return XXEMUL_STATUS_LIMIT_REACHED;
        parsed = everyday_integer_text(normalized ? normalized : "", normalized ? size : 0, 7, primitive_integer_width(kind, vm), primitive_integer_signed(kind), &bits);
        free(normalized);
        if (parsed != EVERYDAY_NUMBER_OK) return everyday_number_error(vm, parsed, kind);
        *out = everyday_integer(kind, bits);
        return XXEMUL_STATUS_OK;
    } else {
        size_t i = 0, used = 0, digits = 0;
        int decimal = 0, exponent = 0;
        char *clean, *end;
        double result;
        xxemul_status status;
        while (i < size && number_white_space(text[i])) ++i;
        while (size > i && number_white_space(text[size - 1])) --size;
        {
            const char *const names[] = {culture->infinity, culture->minus_infinity, culture->nan};
            size_t j;
            for (j = 0; j < 3; ++j) {
                if (size - i != strlen(names[j]) || memcmp(text + i, names[j], size - i)) continue;
                *out = everyday_float(j == 2 ? NAN : j ? -INFINITY : INFINITY);
                return XXEMUL_STATUS_OK;
            }
        }
        if (number_styled(culture, text + i, size - i, 231, 1, &normalized, &size) < 0) return XXEMUL_STATUS_LIMIT_REACHED;
        text = normalized ? normalized : "";
        if (!normalized) size = 0;
        i = 0;
        clean = host_alloc(h, size - i + 1);
        if (!clean) {
            free(normalized);
            return XXEMUL_STATUS_LIMIT_REACHED;
        }
        {
            size_t bytes = size - i + 1;
            if (i < size && (text[i] == '+' || text[i] == '-')) clean[used++] = text[i++];
            for (; i < size; ++i) {
                char ch = text[i];
                if (ch >= '0' && ch <= '9') ++digits;
                else if (ch == ',' && digits && !decimal && !exponent) continue;
                else if (ch == '.' && !decimal && !exponent) decimal = 1;
                else if ((ch == 'e' || ch == 'E') && !exponent && digits) {
                    exponent = 1;
                    digits = 0;
                    clean[used++] = ch;
                    if (i + 1 < size && (text[i + 1] == '+' || text[i + 1] == '-')) clean[used++] = text[++i];
                    continue;
                } else break;
                clean[used++] = ch;
            }
            while (i < size && !text[i]) ++i;
            if (!digits || i != size) status = everyday_number_error(vm, EVERYDAY_NUMBER_FORMAT, kind);
            else {
                clean[used] = 0;
                result = kind == 12 ? (double)strtof(clean, &end) : strtod(clean, &end);
                if (end != clean + used)
                    status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "host decimal separator differs from the managed format");
                else if (isinf(result)) status = everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, kind);
                else {
                    *out = everyday_float(result);
                    status = XXEMUL_STATUS_OK;
                }
            }
            host_free(h, clean, bytes);
        }
        free(normalized);
        return status;
    }
}

/* Parse and TryParse of Double and Single with every style. */
static xxemul_status everyday_parse_real(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                         const xxemul_dotnet_value *a, size_t count, uint8_t kind, xxemul_dotnet_value *out)
{
    const int attempt = !strcmp(m->name, "TryParse"), styled = strstr(m->signature, "System.Globalization.NumberStyles") != NULL;
    const size_t inputs = count - (size_t)attempt;
    const int provided = strstr(m->signature, "System.IFormatProvider") != NULL;
    everyday_number_status parsed = EVERYDAY_NUMBER_FORMAT;
    const number_culture *culture;
    const char *text;
    double result = 0;
    size_t size = 0;
    int64_t styles = 231;
    xxemul_status status;
    if (m->has_this || !inputs || inputs != 1u + (unsigned)styled + (unsigned)provided || strncmp(m->signature, "(System.String", 14))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (styled && !integer(a[1], &styles)) return XXEMUL_STATUS_DECODE_ERROR;
    if (styles & ~INT64_C(1023))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "An undefined NumberStyles value is being used.", "style");
    if (styles & 512) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
        "The number style AllowHexSpecifier is not supported on floating point data types.", NULL);
    status = number_provider(h, vm, provided ? a[inputs - 1] : object_value(0), &culture);
    if (status != XXEMUL_STATUS_OK) return status;
    text = a[0].bits ? get_string(vm, a[0], &size) : NULL;
    if (!text && !attempt) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "value");
    if (text) {
        char *clean, *end;
        size_t length;
        int found = number_styled(culture, text, size, (unsigned)styles, 1, &clean, &length);
        if (found < 0) return XXEMUL_STATUS_LIMIT_REACHED;
        if (found) {
            result = kind == 12 ? (double)strtof(clean, &end) : strtod(clean, &end);
            found = end == clean + length;
            free(clean);
            if (!found) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "host decimal separator differs from the managed format");
            parsed = isinf(result) ? EVERYDAY_NUMBER_OVERFLOW : EVERYDAY_NUMBER_OK;
        } else {
            const char *const names[] = {culture->infinity, culture->minus_infinity, culture->nan};
            size_t i;
            while (size && number_white_space(*text)) { ++text; --size; }
            while (size && number_white_space(text[size - 1])) --size;
            for (i = 0; i < 3 && parsed != EVERYDAY_NUMBER_OK; ++i) {
                if (size != strlen(names[i]) || memcmp(text, names[i], size)) continue;
                result = i == 2 ? NAN : i ? -INFINITY : INFINITY;
                parsed = EVERYDAY_NUMBER_OK;
            }
        }
    }
    if (!attempt) {
        if (parsed != EVERYDAY_NUMBER_OK) return everyday_number_error(vm, parsed, kind);
        *out = everyday_float(result);
        return XXEMUL_STATUS_OK;
    }
    status = xxemul_dotnet_vm_write_reference(vm, a[count - 1], everyday_float(parsed == EVERYDAY_NUMBER_OK ? result : 0));
    *out = value(XXEMUL_DOTNET_VALUE_I4, parsed == EVERYDAY_NUMBER_OK);
    return status;
}

static xxemul_status everyday_scalar_parse(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                           const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                           size_t count, xxemul_dotnet_value *out)
{
    uint8_t kind = xxemul_dotnet_primitive_type(m->type_name);
    char signature[72];
    if (kind >= 4 && kind <= 11) return everyday_parse_integer(h, vm, m, a, count, kind, out);
    if (kind == 12 || kind == 13) return everyday_parse_real(h, vm, m, a, count, kind, out);
    if ((kind != 2 && kind != 3 && kind != 12 && kind != 13) || m->has_this || strcmp(m->name, "Parse") ||
        (count != 1 && !(count == 2 && kind >= 12))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    snprintf(signature, sizeof(signature), "(System.String%s)%s", count == 2 ? ",System.IFormatProvider" : "", m->type_name);
    if (strcmp(m->signature, signature)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[0].bits)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", kind < 4 ? "value" : "s");
    return everyday_convert_text(h, vm, a[0], count == 2 ? a[1] : object_value(0), kind, out);
}

static uint8_t everyday_number_kind(const xxemul_dotnet_vm *vm, const char *name);

static xxemul_status everyday_convert(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                       const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                       size_t count, xxemul_dotnet_value *out)
{
    char parameter[32], expected[128];
    const char *result_type, *close = strchr(m->signature, ')');
    uint8_t source, target;
    int text_target, text_source, object_source, negative = 0;
    uint64_t magnitude = 0, sign_bit, mask;
    unsigned width;
    xxemul_dotnet_value input;
    if (m->has_this || count < 1 || count > 2 || !close || !everyday_type_parameter(m->signature, parameter, sizeof(parameter)))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    result_type = close + 1;
    target = xxemul_dotnet_primitive_type(result_type);
    text_target = !strcmp(result_type, "System.String");
    if ((!target || target > 13) && !text_target) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (strncmp(result_type, "System.", 7) || strncmp(m->name, "To", 2) || strcmp(m->name + 2, result_type + 7))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    source = xxemul_dotnet_primitive_type(parameter);
    text_source = !strcmp(parameter, "System.String");
    object_source = !strcmp(parameter, "System.Object");
    if ((!source || source > 13) && !text_source && !object_source) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    snprintf(expected, sizeof(expected), "(%s,System.Int32)%s", parameter, result_type);
    if (count == 2 && !strcmp(expected, m->signature) &&
        ((text_source && target >= 4 && target <= 11) || (text_target && source >= 4 && source <= 11)))
        return everyday_radix(vm, a, source, target, out);
    snprintf(expected, sizeof(expected), "(%s%s)%s", parameter, count == 2 ? ",System.IFormatProvider" : "", result_type);
    if (strcmp(expected, m->signature)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    input = a[0];
    if (text_target) {
        char *text;
        size_t size;
        xxemul_status status;
        if (text_source) {
            *out = input;
            return XXEMUL_STATUS_OK;
        }
        const char *type = object_source && input.bits ? xxemul_dotnet_vm_object_type(vm, (uint32_t)input.bits) : NULL;
        /* A provider reaches IConvertible and IFormattable objects. */
        if (count == 2 && type) status = format_item(h, vm, input, NULL, 0, a[1], &text, &size);
        else if (object_source) status = stringify(h, vm, input, &text, &size);
        else {
            const number_culture *culture = NULL;
            status = count == 2 ? number_provider(h, vm, a[1], &culture) : XXEMUL_STATUS_OK;
            if (status == XXEMUL_STATUS_OK) status = primitive_string(h, vm, source, input, culture, NULL, 0, &text, &size);
        }
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, size, out);
        host_free(h, text, size + 1);
        return status;
    }
    if (object_source) {
        if (!input.bits) {
            *out = target >= 12 ? everyday_float(0.0) : everyday_integer(target, 0);
            return XXEMUL_STATUS_OK;
        }
        if (get_string(vm, input, NULL)) text_source = 1;
        else {
            const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)input.bits);
            source = type ? everyday_number_kind(vm, type) : 0;
            if (type && xxemul_dotnet_vm_type_is(vm, type, "System.IConvertible") == 0)
                return xxemul_dotnet_vm_invalid_cast(vm, type, "System.IConvertible");
            if (!source || source > 13 || xxemul_dotnet_vm_unbox(vm, (uint32_t)input.bits, &input) != XXEMUL_STATUS_OK)
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
    }
    if (text_source) return everyday_convert_text(h, vm, input, count == 2 ? a[1] : object_value(0), target, out);
    if ((target == 3 && (source == 2 || source >= 12)) ||
        (source == 3 && (target == 2 || target >= 12))) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidCastException");
    if (source < 12) magnitude = everyday_magnitude(source, vm, input.bits, &negative);
    if (target == 2) {
        *out = everyday_integer(target, source < 12 ? magnitude != 0 : everyday_number(input) != 0.0);
        return XXEMUL_STATUS_OK;
    }
    if (target >= 12) {
        double number;
        if (source >= 12) {
            number = everyday_number(input);
            if (target == 12) number = (double)(float)number;
        } else {
            number = target == 12 ? (double)(float)magnitude : (double)magnitude;
            if (negative) number = -number;
        }
        *out = everyday_float(number);
        return XXEMUL_STATUS_OK;
    }
    width = primitive_integer_width(target, vm);
    sign_bit = UINT64_C(1) << (width - 1);
    mask = sign_bit | (sign_bit - 1);
    if (source >= 12) {
        double number = everyday_round_even(everyday_number(input));
        negative = number < 0.0;
        /* The small types come from an Int32, the 64-bit ones from a checked conversion. */
        if (width < 32 && !(number >= -2147483648.0 && number <= 2147483647.0)) return everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, 8);
        if (width == 64 && (primitive_integer_signed(target) ? !(number >= -9223372036854775808.0 && number < 9223372036854775808.0) :
                                                               !(number >= 0.0 && number < 18446744073709551616.0)))
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        if (!(fabs(number) < ldexp(1.0, (int)width)))
            return everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, target);
        magnitude = (uint64_t)fabs(number);
    }
    if (primitive_integer_signed(target) ? magnitude > sign_bit - (unsigned)!negative : negative || magnitude > mask)
        return everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, target);
    *out = everyday_integer(target, negative ? (UINT64_C(0) - magnitude) & mask : magnitude);
    return XXEMUL_STATUS_OK;
}

typedef struct everyday_array {
    uint32_t reference;
    unsigned rank;
    int32_t lower;
    size_t length;
    const xxemul_dotnet_type *type;
} everyday_array;

static xxemul_status everyday_read_array(xxemul_dotnet_vm *vm, xxemul_dotnet_value input, everyday_array *array,
                                          const char *null_type)
{
    if (!input.bits) return xxemul_dotnet_vm_raise_type(vm, null_type);
    array->reference = (uint32_t)input.bits;
    array->type = xxemul_dotnet_vm_array_shape(vm, array->reference, &array->rank, &array->lower);
    if (!array->type) return XXEMUL_STATUS_DECODE_ERROR;
    return xxemul_dotnet_vm_array_length(vm, array->reference, &array->length);
}

static int everyday_array_range(const everyday_array *array, int64_t first, int64_t amount, size_t *index)
{
    if (first < INT32_MIN || first > INT32_MAX || amount < 0 || first < array->lower ||
        (uint64_t)(first - array->lower) > array->length) return 0;
    *index = (size_t)(first - array->lower);
    return (uint64_t)amount <= array->length - *index;
}

static int everyday_array_reference(const xxemul_dotnet_type *element)
{
    unsigned kind = element->element_type;
    return kind == 14 || kind == 18 || kind == 20 || kind == 28 || kind == 29;
}

static int everyday_can_widen(uint8_t, uint8_t);
static xxemul_dotnet_value everyday_widen(xxemul_dotnet_vm *, uint8_t, uint8_t, xxemul_dotnet_value);

/* A number type, or the one under an enum of the program: the CLR treats
 * both alike when it stores into an array. */
static uint8_t everyday_number_kind(const xxemul_dotnet_vm *vm, const char *name)
{
    uint8_t kind = xxemul_dotnet_primitive_type(name);
    return kind ? kind : xxemul_dotnet_vm_enum_kind(vm, name);
}

/* bad_type: what Array.Copy raises; SetValue has none. */
static xxemul_status everyday_bad_element(xxemul_dotnet_vm *vm, const char *bad_type)
{
    if (bad_type && strcmp(bad_type, "System.InvalidCastException"))
        return xxemul_dotnet_vm_raise_detail(vm, bad_type, "Source array type cannot be assigned to destination array type.", NULL);
    return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidCastException", bad_type ?
        "At least one element in the source array could not be cast down to the destination array type." :
        "Object cannot be stored in an array of this type.", NULL);
}

static xxemul_status everyday_array_set_object(xxemul_dotnet_vm *vm, const everyday_array *array,
                                                  size_t index, xxemul_dotnet_value input, const char *bad_type)
{
    if (everyday_array_reference(array->type)) {
        if (input.bits && xxemul_dotnet_vm_object_is(vm, (uint32_t)input.bits, array->type->name) != 1)
            return everyday_bad_element(vm, bad_type);
    } else if (!input.bits) input = xxemul_dotnet_vm_default_value(vm, array->type);
    else {
        const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)input.bits);
        if (!name || xxemul_dotnet_vm_unbox(vm, (uint32_t)input.bits, &input) != XXEMUL_STATUS_OK)
            return everyday_bad_element(vm, bad_type);
        if (strcmp(name, array->type->name)) {
            uint8_t from = everyday_number_kind(vm, name);
            uint8_t to = xxemul_dotnet_primitive_type(array->type->name); /* an enum takes its own type only */
            if (collection_type_is(array->type->name, "System.Nullable`1") && array->type->argument_count == 1 &&
                !strcmp(name, array->type->arguments[0].name)) {
                xxemul_dotnet_value nullable = xxemul_dotnet_vm_default_value(vm, array->type);
                xxemul_dotnet_value has_value = value(XXEMUL_DOTNET_VALUE_I4, 1);
                xxemul_status status = xxemul_dotnet_vm_struct_field(vm, array->type, &nullable, array->type->arguments, 1, 1, &input);
                if (status == XXEMUL_STATUS_OK)
                    status = xxemul_dotnet_vm_struct_field(vm, array->type, &nullable, &collection_bool, 0, 1, &has_value);
                if (status != XXEMUL_STATUS_OK) return status;
                input = nullable;
            } else if (from != to || !from) {
                /* SetValue (no bad_type): numbers that do not widen are a bad argument. */
                if (!everyday_can_widen(from, to))
                    return !bad_type && from && to ? xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                        "Cannot widen from source type to target type either because the source type is a not a primitive type or the conversion cannot be accomplished.", NULL) :
                        everyday_bad_element(vm, bad_type);
                input = everyday_widen(vm, from, to, input);
            }
        }
    }
    return xxemul_dotnet_vm_array_set(vm, array->reference, index, input);
}

static int everyday_can_widen(uint8_t from, uint8_t to)
{
    switch (from) {
        case 3: return to == 7 || (to >= 8 && to <= 13);
        case 4: return to == 6 || to == 8 || to == 10 || to == 12 || to == 13;
        case 5: return to == 3 || (to >= 6 && to <= 13);
        case 6: return to == 8 || to == 10 || to == 12 || to == 13;
        case 7: return to == 3 || (to >= 8 && to <= 13);
        case 8: return to == 10 || to == 12 || to == 13;
        case 9: return to >= 10 && to <= 13;
        case 10: case 11: return to == 12 || to == 13;
        case 12: return to == 13;
        default: return 0;
    }
}

static xxemul_dotnet_value everyday_widen(xxemul_dotnet_vm *vm, uint8_t from, uint8_t to, xxemul_dotnet_value input)
{
    int negative;
    uint64_t magnitude;
    double number;
    if (from == 12) return input;
    magnitude = everyday_magnitude(from, vm, input.bits, &negative);
    if (to < 12) return everyday_integer(to, negative ? UINT64_C(0) - magnitude : magnitude);
    number = to == 12 ? (double)(float)magnitude : (double)magnitude;
    return everyday_float(negative ? -number : number);
}

/* CopyTo of the generic collections. Each class of .NET Framework checks in its own order and has its own texts.
 * readonly: a ReadOnlyCollection, over the list or (without one) over the array with this reference. */
static xxemul_status collection_copy_to(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_collection *c, unsigned view,
                                        uint32_t readonly, int untyped, xxemul_dotnet_value array, xxemul_dotnet_value index)
{
    static const char small[] = "Destination array is not long enough to copy all the items in the collection. Check array index and length.";
    static const char low[] = "Index is less than zero.", positive[] = "Non-negative number required.";
    enum { ARRAY, HASHED, SET, TREE, SORTED, LINKED, GUARDED, QUEUE, STACK } rules;
    const int kind = c ? (int)c->kind : -1;
    const char *message = NULL, *parameter = "index";
    const xxemul_dotnet_type *element;
    everyday_array target;
    int64_t at, room;
    size_t count, i;
    uint32_t next = 0;
    int outside;
    xxemul_status status;
    if (readonly) rules = untyped ? GUARDED : ARRAY;
    else if (kind == COLLECTION_LIST || (kind == COLLECTION_SORTED_LIST && view)) rules = ARRAY;
    else if (kind == COLLECTION_DICTIONARY) rules = HASHED;
    else if (kind == COLLECTION_SET) rules = SET;
    else if (kind == COLLECTION_SORTED_LIST) rules = SORTED;
    else if (kind == COLLECTION_LINKED_LIST) rules = LINKED;
    else if (kind == COLLECTION_QUEUE) rules = QUEUE;
    else if (kind == COLLECTION_STACK) rules = STACK;
    else rules = TREE;
    if (c) count = c->count;
    else if (xxemul_dotnet_vm_array_length(vm, readonly, &count) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!array.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, rules == ARRAY ? "dest" : "array");
    status = everyday_read_array(vm, array, &target, "System.ArgumentNullException");
    if (status != XXEMUL_STATUS_OK) return status;
    if (!integer(index, &at)) return XXEMUL_STATUS_DECODE_ERROR;
    if (untyped && target.rank != 1)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            kind == COLLECTION_LIST || rules == HASHED || rules == GUARDED ? "Only single dimensional arrays are supported for the requested action." :
                                                                            "Multi dimension array is not supported on this operation.", NULL);
    if (untyped && target.lower && rules != ARRAY)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "The lower bound of target array must be zero.", NULL);
    outside = at < 0 || at > (int64_t)target.length;
    if (rules == ARRAY) {
        if (at < target.lower)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                "Number was less than the array's lower bound in the first dimension.", "dstIndex");
        at -= target.lower;
        outside = 0;
    } else if (rules == HASHED) message = positive;
    else if (rules == SET || rules == TREE || rules == GUARDED) {
        outside = at < 0;
        message = rules == SET ? "Non negative number is required." : rules == GUARDED ? positive : untyped ? low : NULL;
        if (message) parameter = "arrayIndex";
    } else if (rules == SORTED || rules == STACK) {
        message = low;
        parameter = "arrayIndex";
    } else if (rules == QUEUE) {
        message = "Index was out of range. Must be non-negative and less than the size of the collection.";
        if (!untyped) parameter = "arrayIndex";
    } else {
        if (untyped) outside = at < 0;
        if (outside) {
            char text[64];
            snprintf(text, sizeof(text), "Index %lld is out of range.", (long long)at);
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", text, parameter);
        }
    }
    if (outside) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", message, parameter);
    room = (int64_t)target.length - at;
    if (room < (int64_t)count)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            rules == ARRAY ? "Destination array was not long enough. Check destIndex and length, and the array's lower bounds." :
            rules == LINKED ? "Insufficient space in the target location to copy the information." :
            rules == QUEUE || rules == STACK ? "Offset and length were out of bounds for the array or count is greater than the number of elements from index to the end of the source collection." :
                                               small, NULL);
    if (c) status = collection_element_type(vm, c, view, &element);
    else {
        unsigned rank;
        int32_t lower;
        element = xxemul_dotnet_vm_array_shape(vm, readonly, &rank, &lower);
    }
    if (status != XXEMUL_STATUS_OK || !element) return status != XXEMUL_STATUS_OK ? status : XXEMUL_STATUS_INVALID_IMAGE;
    if (untyped && strcmp(element->name, target.type->name) &&
        (!everyday_array_reference(target.type) || xxemul_dotnet_vm_type_is(vm, element->name, target.type->name) == 0)) {
        if (rules == TREE && view && !everyday_array_reference(target.type)) {
            char text[512];
            snprintf(text, sizeof(text), "Unable to cast object of type '%s[]' to type 'System.Object[]'.", target.type->name);
            return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidCastException", text, NULL);
        }
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Target array type is not compatible with the type of items in the collection.", NULL);
    }
    for (i = 0; i < count; ++i) {
        xxemul_dotnet_value item;
        status = c ? collection_next(h, vm, c, view, element, &next, &item) : xxemul_dotnet_vm_array_get(vm, readonly, i, &item);
        if (status == XXEMUL_STATUS_OK && strcmp(element->name, target.type->name)) {
            status = collection_box(vm, element, &item);
            if (status == XXEMUL_STATUS_OK) status = everyday_array_set_object(vm, &target, (size_t)at + i, item, "System.ArrayTypeMismatchException");
        } else if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, target.reference, (size_t)at + i, item);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status everyday_array_copy(xxemul_dotnet_vm *vm, const everyday_array *source, int64_t first,
                                           const everyday_array *target, int64_t destination, int64_t amount)
{
    size_t from, to, i, length;
    int same = !strcmp(source->type->name, target->type->name);
    int reference_source = everyday_array_reference(source->type), reference_target = everyday_array_reference(target->type);
    uint8_t source_kind = everyday_number_kind(vm, source->type->name);
    uint8_t target_kind = everyday_number_kind(vm, target->type->name);
    int widening = !same && source_kind && (source_kind == target_kind || everyday_can_widen(source_kind, target_kind));
    if (source->rank != target->rank)
        return xxemul_dotnet_vm_raise_detail(vm, "System.RankException", "The specified arrays must have the same number of dimensions.", NULL);
    if (amount < 0) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.", "length");
    if (first < source->lower || destination < target->lower)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
            "Number was less than the array's lower bound in the first dimension.", first < source->lower ? "srcIndex" : "dstIndex");
    if (first > INT32_MAX || destination > INT32_MAX || amount > INT32_MAX)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    if (!everyday_array_range(source, first, amount, &from))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Source array was not long enough. Check srcIndex and length, and the array's lower bounds.", NULL);
    if (!everyday_array_range(target, destination, amount, &to))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Destination array was not long enough. Check destIndex and length, and the array's lower bounds.", NULL);
    if (!same && !widening && ((!reference_source && !reference_target) ||
                               (!reference_target && !strcmp(source->type->name, "System.String"))))
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArrayTypeMismatchException",
                "Source array type cannot be assigned to destination array type.", NULL);
    if (!same && reference_source && reference_target) {
        const char *source_name = xxemul_dotnet_vm_object_type(vm, source->reference);
        const char *target_name = xxemul_dotnet_vm_object_type(vm, target->reference);
        if (xxemul_dotnet_vm_object_is(vm, source->reference, target_name) == 0 &&
            xxemul_dotnet_vm_object_is(vm, target->reference, source_name) == 0)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArrayTypeMismatchException",
                "Source array type cannot be assigned to destination array type.", NULL);
    }
    length = (size_t)amount;
    for (i = 0; i < length; ++i) {
        size_t delta = source->reference == target->reference && to > from ? length - 1 - i : i;
        xxemul_dotnet_value item;
        xxemul_status status;
        if (same || widening) {
            status = xxemul_dotnet_vm_array_get(vm, source->reference, from + delta, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            if (widening && source_kind != target_kind) item = everyday_widen(vm, source_kind, target_kind, item);
            status = xxemul_dotnet_vm_array_set(vm, target->reference, to + delta, item);
        } else {
            uint32_t boxed;
            status = xxemul_dotnet_vm_boxed_array_item(vm, source->reference, from + delta, &boxed);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!boxed && !reference_target && !collection_type_is(target->type->name, "System.Nullable`1"))
                return everyday_bad_element(vm, "System.InvalidCastException");
            /* Values of a type that the target cannot hold do not get as far as the cast. */
            status = everyday_array_set_object(vm, target, to + delta, object_value(boxed),
                                               reference_source ? "System.InvalidCastException" : "System.ArrayTypeMismatchException");
        }
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status everyday_array_empty(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                            const xxemul_dotnet_method_info *m, xxemul_dotnet_value *out)
{
    const char *type = m->signature + 2;
    size_t length = strlen(type);
    uint32_t reference;
    bcl_object *o;
    char *element;
    xxemul_status status;
    if (length < 3 || strcmp(type + length - 2, "[]") || *type == '!') return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    for (o = h->objects; o; o = o->next) {
        if (o->vm == vm && o->kind == BCL_CONSTANT && !o->name &&
            !strcmp(xxemul_dotnet_vm_object_type(vm, o->reference), type)) {
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    }
    element = host_string(h, type, length - 2);
    if (!element) return XXEMUL_STATUS_LIMIT_REACHED;
    status = xxemul_dotnet_vm_new_array(vm, element, 0, &reference);
    host_free(h, element, length - 1);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!attach(h, vm, reference, BCL_CONSTANT)) return XXEMUL_STATUS_LIMIT_REACHED;
    *out = object_value(reference);
    return XXEMUL_STATUS_OK;
}

/* Sorts a range of keys and, with items, the same range of these. A comparer of
 * objects gets boxed keys. After an exception the arrays keep the order they had then. */
static xxemul_status everyday_array_sort(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const everyday_array *keys,
                                         const everyday_array *items, size_t start, size_t length, uint32_t comparison,
                                         uint32_t comparer, int generic)
{
    static const xxemul_dotnet_type object_type = {.element_type = 28, .name = "System.Object", .supported = 1};
    everyday_array copies[2] = {*keys, items ? *items : *keys};
    const everyday_array *arrays[2] = {keys, items};
    xxemul_dotnet_root roots[3];
    unsigned rooted = 0, which, used = items ? 2 : 1;
    uint32_t boxes = 0;
    size_t i, *order;
    xxemul_dotnet_type element = *keys->type, type = {.arguments = &element};
    bcl_collection view = {.type = &type};
    xxemul_status status = XXEMUL_STATUS_OK;
    if (length < 2) return XXEMUL_STATUS_OK;
    if (length > UINT32_MAX || length > SIZE_MAX / sizeof(*view.items)) return XXEMUL_STATUS_LIMIT_REACHED;
    for (which = 0; which < used; ++which) {
        status = xxemul_dotnet_vm_new_array(vm, arrays[which]->type->name, length, &copies[which].reference);
        if (status != XXEMUL_STATUS_OK) goto unroot;
        xxemul_dotnet_vm_push_root(vm, &roots[rooted++], object_value(copies[which].reference));
        copies[which].lower = 0;
        copies[which].length = length;
        status = everyday_array_copy(vm, arrays[which], arrays[which]->lower + (int64_t)start, &copies[which], 0, (int64_t)length);
        if (status != XXEMUL_STATUS_OK) goto unroot;
    }
    if (!generic && comparer && !everyday_array_reference(keys->type)) {
        status = xxemul_dotnet_vm_new_array(vm, "System.Object", length, &boxes);
        if (status != XXEMUL_STATUS_OK) goto unroot;
        xxemul_dotnet_vm_push_root(vm, &roots[rooted++], object_value(boxes));
        element = object_type;
        for (i = 0; i < length; ++i) {
            uint32_t box;
            status = xxemul_dotnet_vm_boxed_array_item(vm, copies[0].reference, i, &box);
            if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, boxes, i, object_value(box));
            if (status != XXEMUL_STATUS_OK) goto unroot;
        }
    }
    view.count = (uint32_t)length;
    order = host_alloc(h, length * sizeof(*order));
    view.items = host_alloc(h, length * sizeof(*view.items));
    if (!order || !view.items) status = XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; status == XXEMUL_STATUS_OK && i < length; ++i) {
        order[i] = i;
        status = xxemul_dotnet_vm_array_get(vm, boxes ? boxes : copies[0].reference, i, view.items + i);
    }
    if (status == XXEMUL_STATUS_OK) {
        status = collection_sort(h, vm, &view, comparison, comparer, keys->length,
                                 items && strcmp(items->type->name, keys->type->name) ? generic - 2 : generic, order);
        for (which = 0; which < used && (status == XXEMUL_STATUS_OK || status == XXEMUL_STATUS_ADDRESS_FAULT); ++which)
            for (i = 0; i < length; ++i) {
                xxemul_dotnet_value item;
                xxemul_status stored = xxemul_dotnet_vm_array_get(vm, copies[which].reference, order[i], &item);
                if (stored == XXEMUL_STATUS_OK)
                    stored = xxemul_dotnet_vm_array_set(vm, arrays[which]->reference, start + i, item);
                if (stored != XXEMUL_STATUS_OK) {
                    status = stored;
                    break;
                }
            }
    }
    host_free(h, order, length * sizeof(*order));
    host_free(h, view.items, length * sizeof(*view.items));
unroot:
    while (rooted) {
        --rooted;
        xxemul_dotnet_vm_pop_root(vm, &roots[rooted]);
    }
    return status;
}

static int everyday_range_error(xxemul_dotnet_vm *vm, const everyday_array *array, int64_t first, int64_t amount, xxemul_status *status)
{
    if (first < array->lower || amount < 0)
        *status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", "Non-negative number required.",
                                                amount < 0 ? "length" : "index");
    else if (amount > (int64_t)array->length - (first - array->lower))
        *status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Offset and length were out of bounds for the array or count is greater than the number of elements from index to the end of the source collection.", NULL);
    else return 0;
    return 1;
}

/* Every Array.Sort: keys, then perhaps items, a range, and a comparer or comparison. */
static xxemul_status everyday_sort_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                        const everyday_array *keys, const xxemul_dotnet_value *a, size_t count)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    int boxed = !strcmp(signature->parameters[0].name, "System.Array");
    everyday_array items;
    int64_t first = keys->lower, amount = (int64_t)keys->length;
    size_t at = 1;
    int paired = 0;
    uint32_t comparison = 0, comparer = 0;
    xxemul_status status;
    if (m->has_this || signature->parameter_count != count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (at < count && (signature->parameters[at].element_type == 29 || !strcmp(signature->parameters[at].name, "System.Array"))) {
        if (a[at].bits) {
            status = everyday_read_array(vm, a[at], &items, "System.ArgumentNullException");
            if (status != XXEMUL_STATUS_OK) return status;
            paired = 1;
        }
        ++at;
    }
    if (at + 1 < count && !strcmp(signature->parameters[at].name, "System.Int32")) {
        if (!integer(a[at], &first) || !integer(a[at + 1], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
        at += 2;
    }
    if (at < count) {
        if (collection_type_is(signature->parameters[at].name, "System.Comparison`1")) {
            comparison = (uint32_t)a[at].bits;
            if (!comparison) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "comparison");
        } else if (collection_type_is(signature->parameters[at].name, "System.Collections.Generic.IComparer`1") ||
                   !strcmp(signature->parameters[at].name, "System.Collections.IComparer")) comparer = (uint32_t)a[at].bits;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        ++at;
    }
    if (at != count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (keys->rank != 1 || (paired && items.rank != 1))
        return xxemul_dotnet_vm_raise_detail(vm, "System.RankException", "Only single dimension arrays are supported here.", NULL);
    if (paired && keys->lower != items.lower)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "The arrays' lower bounds must be identical.", NULL);
    if (everyday_range_error(vm, keys, first, amount, &status)) return status;
    if (paired && first - keys->lower > (int64_t)items.length - amount)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
            "Offset and length were out of bounds for the array or count is greater than the number of elements from index to the end of the source collection.", NULL);
    return everyday_array_sort(h, vm, keys, paired ? &items : NULL, (size_t)(first - keys->lower), (size_t)amount, comparison, comparer, !boxed);
}

static xxemul_status everyday_array_delegate(xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                             const everyday_array *array, xxemul_dotnet_value delegate,
                                             xxemul_dotnet_value *out)
{
    const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
    int each = !strcmp(m->name, "ForEach"), convert = !strcmp(m->name, "ConvertAll");
    int last = !strcmp(m->name, "FindLast"), exists = !strcmp(m->name, "Exists");
    const char *family = each ? "System.Action`1" : convert ? "System.Converter`2" : "System.Predicate`1";
    xxemul_dotnet_root root;
    uint32_t output = 0;
    size_t i;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (array->rank != 1 || array->lower || signature->parameter_count != 2 ||
        !collection_type_is(signature->parameters[1].name, family)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!delegate.bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.",
        each ? "action" : convert ? "converter" : "match");
    if (convert) {
        const xxemul_dotnet_type *element = signature->return_type.arguments;
        if (!element || signature->return_type.element_type != 29) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = xxemul_dotnet_vm_new_array(vm, element->name, array->length, &output);
        if (status != XXEMUL_STATUS_OK) return status;
        xxemul_dotnet_vm_push_root(vm, &root, object_value(output));
    } else if (exists) *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
    else if (!each) *out = xxemul_dotnet_vm_default_value(vm, &signature->return_type);
    for (i = 0; i < array->length; ++i) {
        xxemul_dotnet_value item, returned;
        xxemul_dotnet_root item_root;
        size_t at = last ? array->length - i - 1 : i;
        status = xxemul_dotnet_vm_array_get(vm, array->reference, at, &item);
        if (status != XXEMUL_STATUS_OK) break;
        xxemul_dotnet_vm_push_root(vm, &item_root, item);
        status = xxemul_dotnet_vm_invoke_delegate(vm, (uint32_t)delegate.bits, &item, 1, &returned);
        if (status == XXEMUL_STATUS_OK && convert) status = xxemul_dotnet_vm_array_set(vm, output, i, returned);
        xxemul_dotnet_vm_pop_root(vm, &item_root);
        if (status != XXEMUL_STATUS_OK) break;
        if (!each && !convert && returned.bits) {
            *out = exists ? value(XXEMUL_DOTNET_VALUE_I4, 1) : item;
            break;
        }
    }
    if (convert) {
        if (status == XXEMUL_STATUS_OK) *out = object_value(output);
        xxemul_dotnet_vm_pop_root(vm, &root);
    }
    return status;
}

static xxemul_status everyday_array_search(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const everyday_array *array, uint32_t comparer,
                                             xxemul_dotnet_value needle, int boxed, size_t start, size_t length,
                                             int operation, xxemul_dotnet_value *out)
{
    static const xxemul_dotnet_type object_type = {.element_type = 28, .name = "System.Object", .supported = 1};
    const xxemul_dotnet_type *type = array->type;
    xxemul_status status;
    size_t i;
    int64_t result = (int64_t)array->lower - 1;
    int boxed_items = 0;
    if (boxed && comparer && !everyday_array_reference(type)) {
        boxed_items = 1;
        type = &object_type;
    } else if (boxed && !everyday_array_reference(type)) {
        const char *name = xxemul_dotnet_vm_object_type(vm, (uint32_t)needle.bits);
        xxemul_dotnet_value raw;
        if (name && !strcmp(name, type->name) && xxemul_dotnet_vm_unbox(vm, (uint32_t)needle.bits, &raw) == XXEMUL_STATUS_OK)
            needle = raw;
        else {
            if (operation != 2) goto done;
            boxed_items = 1;
            type = &object_type;
        }
    }
    if (operation == 2) {
        size_t first = start, end = start + length;
        while (first < end) {
            int32_t order;
            size_t middle = first + (end - first - 1) / 2;
            xxemul_dotnet_value item;
            if (boxed_items) {
                uint32_t reference;
                status = xxemul_dotnet_vm_boxed_array_item(vm, array->reference, middle, &reference);
                if (status != XXEMUL_STATUS_OK) return status;
                item = object_value(reference);
            } else status = xxemul_dotnet_vm_array_get(vm, array->reference, middle, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            status = collection_order_by(h, vm, type, comparer, item, needle, &order);
            if (status != XXEMUL_STATUS_OK) return collection_compare_failed(vm, status);
            if (!order) {
                result = (int64_t)middle + array->lower;
                goto done;
            }
            if (order < 0) first = middle + 1;
            else end = middle;
        }
        result = -1 - ((int64_t)first + array->lower);
    } else {
        for (i = 0; i < length; ++i) {
            size_t at = operation == 1 ? start + length - 1 - i : start + i;
            int equal;
            xxemul_dotnet_value item;
            status = xxemul_dotnet_vm_array_get(vm, array->reference, at, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            status = collection_equal(vm, type, item, needle, &equal);
            if (status != XXEMUL_STATUS_OK) return status;
            if (equal) {
                result = (int64_t)at + array->lower;
                break;
            }
        }
    }
done:
    *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)result);
    return XXEMUL_STATUS_OK;
}

static xxemul_status everyday_array_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                          const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                          size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    everyday_array source, target;
    xxemul_status status;
    int64_t first, amount, destination;
    size_t index, i;
    int boxed, reverse, search, sort, delegate;
    if (!count && !m->has_this && !strcmp(name, "Empty") && !strncmp(sig, "()", 2))
        return everyday_array_empty(h, vm, m, out);
    if (!count || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!m->has_this && !a[0].bits) {
        const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
        const char *parameter = !strcmp(name, "Copy") || !strcmp(name, "ConstrainedCopy") ? "sourceArray" : "array";
        if (!strcmp(name, "Sort") && signature->parameter_count > 1 &&
            (signature->parameters[1].element_type == 29 || !strcmp(signature->parameters[1].name, "System.Array"))) parameter = "keys";
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", parameter);
    }
    reverse = !strcmp(name, "Reverse");
    sort = !strcmp(name, "Sort");
    delegate = !m->has_this && count == 2 &&
        (!strcmp(name, "ForEach") || !strcmp(name, "ConvertAll") || !strcmp(name, "Find") ||
         !strcmp(name, "FindLast") || !strcmp(name, "Exists"));
    search = !strcmp(name, "IndexOf") ? 1 : !strcmp(name, "LastIndexOf") ? 2 : !strcmp(name, "BinarySearch") ? 3 : 0;
    if (!sort && !reverse && !search && !delegate && strcmp(name, "Copy") && strcmp(name, "CopyTo") &&
        strcmp(name, "Clear") && strcmp(name, "Clone") && strcmp(name, "GetValue") && strcmp(name, "SetValue"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = everyday_read_array(vm, a[0], &source, m->has_this ? "System.NullReferenceException" : "System.ArgumentNullException");
    if (status != XXEMUL_STATUS_OK) return status;
    if (delegate) return everyday_array_delegate(vm, m, &source, a[1], out);
    if (sort) return everyday_sort_call(h, vm, m, &source, a, count);
    if (EVERYDAY_MATCH("Copy", "(System.Array,System.Array,System.Int32)System.Void", 3, 0) ||
        EVERYDAY_MATCH("Copy", "(System.Array,System.Array,System.Int64)System.Void", 3, 0) ||
        EVERYDAY_MATCH("Copy", "(System.Array,System.Int32,System.Array,System.Int32,System.Int32)System.Void", 5, 0) ||
        EVERYDAY_MATCH("Copy", "(System.Array,System.Int64,System.Array,System.Int64,System.Int64)System.Void", 5, 0) ||
        EVERYDAY_MATCH("CopyTo", "(System.Array,System.Int32)System.Void", 3, 1) ||
        EVERYDAY_MATCH("CopyTo", "(System.Array,System.Int64)System.Void", 3, 1)) {
        if (!a[count == 5 ? 2 : 1].bits)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, m->has_this ? "dest" : "destinationArray");
        status = everyday_read_array(vm, a[count == 5 ? 2 : 1], &target, "System.ArgumentNullException");
        if (status != XXEMUL_STATUS_OK) return status;
        if (m->has_this) {
            if (target.rank != 1)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                    "Only single dimensional arrays are supported for the requested action.", NULL);
            if (!integer(a[2], &destination)) return XXEMUL_STATUS_DECODE_ERROR;
            first = source.lower;
            amount = (int64_t)source.length;
        } else {
            if (!integer(a[count - 1], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
            first = source.lower;
            destination = target.lower;
            if (count == 5 && (!integer(a[1], &first) || !integer(a[3], &destination))) return XXEMUL_STATUS_DECODE_ERROR;
        }
        return everyday_array_copy(vm, &source, first, &target, destination, amount);
    }
    if (EVERYDAY_MATCH("Clear", "(System.Array,System.Int32,System.Int32)System.Void", 3, 0) ||
        EVERYDAY_MATCH("Clear", "(System.Array)System.Void", 1, 0)) {
        xxemul_dotnet_value zero = xxemul_dotnet_vm_default_value(vm, source.type);
        first = source.lower;
        amount = (int64_t)source.length;
        if (count == 3 && (!integer(a[1], &first) || !integer(a[2], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        if (!everyday_array_range(&source, first, amount, &index))
            return xxemul_dotnet_vm_raise_type(vm, "System.IndexOutOfRangeException");
        for (i = 0; i < (size_t)amount; ++i) {
            status = xxemul_dotnet_vm_array_set(vm, source.reference, index + i, zero);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        return XXEMUL_STATUS_OK;
    }
    if (EVERYDAY_MATCH("Clone", "()System.Object", 1, 1)) {
        uint32_t clone;
        size_t length = strlen(source.type->name);
        const char *actual = xxemul_dotnet_vm_object_type(vm, source.reference);
        if (source.rank != 1 || source.lower != 0 || strcmp(actual + length, "[]")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = xxemul_dotnet_vm_new_array(vm, source.type->name, source.length, &clone);
        if (status != XXEMUL_STATUS_OK) return status;
        target = source;
        target.reference = clone;
        status = everyday_array_copy(vm, &source, 0, &target, 0, (int64_t)source.length);
        if (status == XXEMUL_STATUS_OK) *out = object_value(clone);
        return status;
    }
    if (EVERYDAY_MATCH("GetValue", "(System.Int32)System.Object", 2, 1) ||
        EVERYDAY_MATCH("GetValue", "(System.Int64)System.Object", 2, 1) ||
        EVERYDAY_MATCH("SetValue", "(System.Object,System.Int32)System.Void", 3, 1) ||
        EVERYDAY_MATCH("SetValue", "(System.Object,System.Int64)System.Void", 3, 1)) {
        if (source.rank != 1)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Array was not a one-dimensional array.", NULL);
        if (!integer(a[count - 1], &first)) return XXEMUL_STATUS_DECODE_ERROR;
        if (first < INT32_MIN || first > INT32_MAX) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if (!everyday_array_range(&source, first, 1, &index)) return xxemul_dotnet_vm_raise_type(vm, "System.IndexOutOfRangeException");
        if (count == 2) {
            uint32_t boxed_item;
            status = xxemul_dotnet_vm_boxed_array_item(vm, source.reference, index, &boxed_item);
            if (status == XXEMUL_STATUS_OK) *out = object_value(boxed_item);
            return status;
        }
        return everyday_array_set_object(vm, &source, index, a[1], NULL);
    }
    boxed = !strncmp(sig, "(System.Array,", sizeof("(System.Array,") - 1) || !strncmp(sig, "(System.Array)", sizeof("(System.Array)") - 1);
    if (m->has_this || (!reverse && !search)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (source.rank != 1)
        return xxemul_dotnet_vm_raise_detail(vm, "System.RankException", "Only single dimension arrays are supported here.", NULL);
    first = source.lower;
    amount = (int64_t)source.length;
    if (search) {
        const xxemul_dotnet_signature *signature = &((const xxemul_dotnet_method *)m)->signature;
        size_t arg_count = count;
        int ranged = search == 3 && count >= 4;
        uint32_t comparer = 0;
        if (signature->parameter_count != count || count < 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (search == 3 && (count == 3 || count == 5)) {
            if (strcmp(signature->parameters[count - 1].name, "System.Collections.IComparer") &&
                !collection_type_is(signature->parameters[count - 1].name, "System.Collections.Generic.IComparer`1"))
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            comparer = (uint32_t)a[count - 1].bits;
            --arg_count;
        }
        if (arg_count > 4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (ranged) {
            if (!integer(a[1], &first) || !integer(a[2], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
            if (everyday_range_error(vm, &source, first, amount, &status)) return status;
        } else if (search == 2) {
            int64_t last = first + amount - 1;
            if (count >= 3 && !integer(a[2], &last)) return XXEMUL_STATUS_DECODE_ERROR;
            if (count == 4 && !integer(a[3], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
            if (!source.length && (last == first || last == first - 1) && !amount) {
                *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)(first - 1));
                return XXEMUL_STATUS_OK;
            }
            if (count < 4) amount = last - first + 1;
            if (last < source.lower || last >= first + (int64_t)source.length)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    "Index was out of range. Must be non-negative and less than the size of the collection.", "startIndex");
            if (amount < 0 || amount > last - first + 1)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    "Count must be positive and count must refer to a location within the string/array/collection.", "count");
            first = last - amount + 1;
        } else if (search == 1 && count >= 3) {
            if (!integer(a[2], &first)) return XXEMUL_STATUS_DECODE_ERROR;
            if (first < source.lower || first > source.lower + (int64_t)source.length)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    "Index was out of range. Must be non-negative and less than the size of the collection.", "startIndex");
            if (count == 4) {
                if (!integer(a[3], &amount)) return XXEMUL_STATUS_DECODE_ERROR;
            } else amount = (int64_t)source.lower + (int64_t)source.length - first;
            if (amount < 0 || amount > source.lower + (int64_t)source.length - first)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    "Count must be positive and count must refer to a location within the string/array/collection.", "count");
        }
        if (!everyday_array_range(&source, first, amount, &index)) return XXEMUL_STATUS_INVALID_IMAGE;
        return everyday_array_search(h, vm, &source, comparer, a[ranged ? 3 : 1], boxed, index, (size_t)amount, search - 1, out);
    } else {
        char expected[384];
        const char *array_name = boxed ? "System.Array" : xxemul_dotnet_vm_object_type(vm, source.reference);
        uint32_t scratch = 0;
        if (count != 1 && count != 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        snprintf(expected, sizeof(expected), "(%s%s)System.Void", array_name, count == 3 ? ",System.Int32,System.Int32" : "");
        if (strcmp(sig, expected)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count == 3 && (!integer(a[1], &first) || !integer(a[2], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        if (everyday_range_error(vm, &source, first, amount, &status)) return status;
        if (!everyday_array_range(&source, first, amount, &index)) return XXEMUL_STATUS_INVALID_IMAGE;
        if (amount > 1 && source.type->element_type == 17) {
            status = xxemul_dotnet_vm_new_array(vm, source.type->name, 1, &scratch);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        for (i = 0; i < (size_t)amount / 2; ++i) {
            size_t left = index + i, right = index + (size_t)amount - 1 - i;
            xxemul_dotnet_value x, y;
            status = xxemul_dotnet_vm_array_get(vm, source.reference, left, &x);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_dotnet_vm_array_get(vm, source.reference, right, &y);
            if (status != XXEMUL_STATUS_OK) return status;
            if (scratch) {
                status = xxemul_dotnet_vm_array_set(vm, scratch, 0, x);
                if (status != XXEMUL_STATUS_OK) return status;
                status = xxemul_dotnet_vm_array_get(vm, scratch, 0, &x);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            status = xxemul_dotnet_vm_array_set(vm, source.reference, left, y);
            if (status != XXEMUL_STATUS_OK) return status;
            status = xxemul_dotnet_vm_array_set(vm, source.reference, right, x);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        return XXEMUL_STATUS_OK;
    }
}

/* An array as IList<T> and the interfaces that this one has. */
static xxemul_status everyday_vector_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                          const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out, int *handled)
{
    static const char *const interfaces[] = {"IList`1", "ICollection`1", "IReadOnlyList`1", "IReadOnlyCollection`1"};
    static const char prefix[] = "System.Collections.Generic.";
    static const char range[] = "Index was out of range. Must be non-negative and less than the size of the collection.";
    const char *name = m->name;
    everyday_array array, target;
    xxemul_status status;
    int64_t index;
    size_t i;
    unsigned rank;
    int32_t lower;
    *handled = 0;
    if (!m->has_this || !count || a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || !a[0].bits || strncmp(m->type_name, prefix, sizeof(prefix) - 1))
        return XXEMUL_STATUS_OK;
    for (i = 0; i < sizeof(interfaces) / sizeof(*interfaces); ++i)
        if (collection_type_is(m->type_name + sizeof(prefix) - 1, interfaces[i])) break;
    if (i == sizeof(interfaces) / sizeof(*interfaces) || !xxemul_dotnet_vm_array_shape(vm, (uint32_t)a[0].bits, &rank, &lower) ||
        rank != 1 || lower) return XXEMUL_STATUS_OK;
    *handled = 1;
    status = everyday_read_array(vm, a[0], &array, "System.NullReferenceException");
    if (status != XXEMUL_STATUS_OK) return status;
    if (count == 1 && !strcmp(name, "get_Count")) *out = value(XXEMUL_DOTNET_VALUE_I4, array.length);
    else if (count == 1 && !strcmp(name, "get_IsReadOnly")) *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
    else if (!strcmp(name, "Clear"))
        return xxemul_dotnet_vm_raise_detail(vm, "System.NotSupportedException", "Collection is read-only.", NULL);
    else if (!strcmp(name, "Add") || !strcmp(name, "Insert") || !strcmp(name, "Remove") || !strcmp(name, "RemoveAt"))
        return xxemul_dotnet_vm_raise_detail(vm, "System.NotSupportedException", "Collection was of a fixed size.", NULL);
    else if ((count == 2 && !strcmp(name, "get_Item")) || (count == 3 && !strcmp(name, "set_Item"))) {
        if (!integer(a[1], &index)) return XXEMUL_STATUS_DECODE_ERROR;
        if (index < 0 || (uint64_t)index >= array.length)
            return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", range, "index");
        return count == 2 ? xxemul_dotnet_vm_array_get(vm, array.reference, (size_t)index, out) :
                            xxemul_dotnet_vm_array_set(vm, array.reference, (size_t)index, a[2]);
    } else if (count == 2 && (!strcmp(name, "IndexOf") || !strcmp(name, "Contains"))) {
        status = everyday_array_search(h, vm, &array, 0, a[1], 0, 0, array.length, 0, out);
        if (status == XXEMUL_STATUS_OK && name[0] == 'C') *out = value(XXEMUL_DOTNET_VALUE_I4, (int32_t)out->bits >= 0);
        return status;
    } else if (count == 3 && !strcmp(name, "CopyTo")) {
        if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", NULL, "dest");
        status = everyday_read_array(vm, a[1], &target, "System.ArgumentNullException");
        if (status != XXEMUL_STATUS_OK) return status;
        if (!integer(a[2], &index)) return XXEMUL_STATUS_DECODE_ERROR;
        return everyday_array_copy(vm, &array, 0, &target, index, (int64_t)array.length);
    } else *handled = 0;
    return XXEMUL_STATUS_OK;
}

static int everyday_input_source(xxemul_dotnet_bcl_host *h)
{
    int unit = h->input_callback ? h->input_callback(h->input_context) : XXEMUL_DOTNET_BCL_INPUT_STDIN;
    if (unit == XXEMUL_DOTNET_BCL_INPUT_STDIN) {
        int byte = fgetc(stdin);
        return byte == EOF ? (ferror(stdin) ? -2 : -1) : XXEMUL_DOTNET_BCL_INPUT_UTF8 + byte;
    }
    return unit >= -2 && unit <= XXEMUL_DOTNET_BCL_INPUT_UTF8 + UINT8_MAX ? unit : -2;
}

static int everyday_input_decode(xxemul_dotnet_bcl_host *h)
{
    unsigned char bytes[4];
    utf16_reader reader = {bytes, 0, 0, 0};
    uint16_t unit;
    unsigned needed, i;
    int source, byte;
    if (h->input_pending) {
        source = h->input_pending - 1;
        h->input_pending = 0;
    } else source = everyday_input_source(h);
    if (source < XXEMUL_DOTNET_BCL_INPUT_UTF8) return source;
    byte = source - XXEMUL_DOTNET_BCL_INPUT_UTF8;
    if (byte < 128) return byte;
    needed = byte >= 0xc2 && byte <= 0xdf ? 2u : byte >= 0xe0 && byte <= 0xef ? 3u : byte >= 0xf0 && byte <= 0xf4 ? 4u : 0u;
    if (!needed) return 0xfffd;
    bytes[0] = (unsigned char)byte;
    for (i = 1; i < needed; ++i) {
        source = everyday_input_source(h);
        if (source < 0) return source == -1 ? 0xfffd : source;
        byte = source - XXEMUL_DOTNET_BCL_INPUT_UTF8;
        if (byte < 0 || (byte & 0xc0) != 0x80) {
            h->input_pending = source + 1;
            return 0xfffd;
        }
        bytes[i] = (unsigned char)byte;
    }
    reader.size = needed;
    if (utf16_next(&reader, &unit) != 1) return 0xfffd;
    if (reader.pending) h->input_pending = reader.pending + 1;
    return unit;
}

static int everyday_input_unit(xxemul_dotnet_bcl_host *h)
{
    int unit = everyday_input_decode(h);
    if (h->input_skip_lf) {
        h->input_skip_lf = 0;
        if (unit == '\n') unit = everyday_input_decode(h);
    }
    return unit >= -2 && unit <= UINT16_MAX ? unit : -2;
}

static xxemul_status everyday_console(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                       const xxemul_dotnet_method_info *m, size_t count, xxemul_dotnet_value *out)
{
    int unit;
    bcl_object buffer = {0};
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!EVERYDAY_MATCH("Read", "()System.Int32", 0, 0) && !EVERYDAY_MATCH("ReadLine", "()System.String", 0, 0))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    unit = everyday_input_unit(h);
    if (unit == -2) return xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
    if (!strcmp(m->name, "Read")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)unit);
        return XXEMUL_STATUS_OK;
    }
    if (unit == -1) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    while (unit >= 0 && unit != '\r' && unit != '\n') {
        uint16_t ch = (uint16_t)unit;
        status = format_append(h, &buffer, (const char *)&ch, sizeof(ch), 0, 0);
        if (status != XXEMUL_STATUS_OK) goto done;
        unit = everyday_input_unit(h);
    }
    h->input_skip_lf = unit == '\r';
    if (unit == -2) status = xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
    else status = units_to_text(h, vm, (const uint16_t *)buffer.bytes, buffer.length / sizeof(uint16_t), out);
done:
    host_free(h, buffer.bytes, buffer.capacity);
    return status;
}

static xxemul_status everyday_normalize(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      xxemul_dotnet_value input, unsigned form, xxemul_dotnet_value *out)
{
    int ascii;
    if (form != 1 && form != 2 && form != 5 && form != 6)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Invalid or unsupported normalization form.", "normalizationForm");
    if (!input.bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
    (void)xxemul_dotnet_vm_string_units(vm, (uint32_t)input.bits, &ascii);
    if (ascii) {
        *out = input;
        return XXEMUL_STATUS_OK;
    }
#ifdef _WIN32
    {
        typedef int (WINAPI *normalize_function)(NORM_FORM, LPCWSTR, int, LPWSTR, int);
        everyday_text text;
        uint16_t *normalized = NULL;
        size_t bytes = 0;
        HMODULE library = LoadLibraryExW(L"normaliz.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC address;
        normalize_function normalize;
        xxemul_status status;
        int capacity, written;
        if (!library) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        address = GetProcAddress(library, "NormalizeString");
        if (!address) {
            FreeLibrary(library);
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        _Static_assert(sizeof(normalize) == sizeof(address), "Windows function pointers have the same size");
        memcpy(&normalize, &address, sizeof(normalize));
        status = everyday_read_text(h, vm, input, &text);
        if (status != XXEMUL_STATUS_OK) {
            FreeLibrary(library);
            return status;
        }
        if (text.length > INT_MAX) status = XXEMUL_STATUS_LIMIT_REACHED;
        else {
            capacity = normalize((NORM_FORM)form, (const wchar_t *)text.units, (int)text.length, NULL, 0);
            do {
                if (capacity <= 0) {
                    status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Invalid Unicode code point found at index in the string.", NULL);
                    break;
                }
                bytes = (size_t)capacity * sizeof(*normalized);
                normalized = host_alloc(h, bytes);
                if (!normalized) {
                    status = XXEMUL_STATUS_LIMIT_REACHED;
                    break;
                }
                written = normalize((NORM_FORM)form, (const wchar_t *)text.units, (int)text.length, (wchar_t *)normalized, capacity);
                if (written > 0) {
                    status = units_to_text(h, vm, normalized, (size_t)written, out);
                    break;
                }
                if (written >= -capacity || written == INT_MIN)
                    capacity = 0;
                else capacity = -written;
                host_free(h, normalized, bytes);
                normalized = NULL;
            } while (1);
        }
        host_free(h, normalized, bytes);
        host_free(h, text.units, text.bytes);
        FreeLibrary(library);
        return status;
    }
#else
    (void)h;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#endif
}

static xxemul_status everyday_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                       const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                       size_t count, xxemul_dotnet_value *out)
{
    everyday_text text;
    xxemul_status status;
    const char *name = m->name, *sig = m->signature;
    int edit, split, search;
    if (EVERYDAY_MATCH("Normalize", "()System.String", 1, 1) ||
        EVERYDAY_MATCH("Normalize", "(System.Text.NormalizationForm)System.String", 2, 1))
        return everyday_normalize(h, vm, a[0], count == 1 ? 1u : (unsigned)a[1].bits, out);
    if (EVERYDAY_MATCH("IsNullOrEmpty", "(System.String)System.Boolean", 1, 0) ||
        EVERYDAY_MATCH("IsNullOrWhiteSpace", "(System.String)System.Boolean", 1, 0)) {
        utf16_reader reader = {0};
        uint16_t ch;
        int blank = 1, step;
        reader.text = (const unsigned char *)get_string(vm, a[0], &reader.size);
        if (!strcmp(name, "IsNullOrEmpty")) blank = reader.size == 0;
        else while ((step = utf16_next(&reader, &ch)) > 0) {
            if (!everyday_space(ch)) {
                blank = 0;
                break;
            }
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)blank);
        return XXEMUL_STATUS_OK;
    }
    if (EVERYDAY_MATCH("Join", "(System.String,System.String[])System.String", 2, 0) ||
        EVERYDAY_MATCH("Join", "(System.String,System.Object[])System.String", 2, 0) ||
        EVERYDAY_MATCH("Join", "(System.String,System.String[],System.Int32,System.Int32)System.String", 4, 0))
        return everyday_string_join(h, vm, a, count, strstr(m->signature, "System.Object[]") != NULL, out);
    search = 0;
    if (m->has_this && (!strcmp(name, "IndexOf") || !strcmp(name, "LastIndexOf"))) {
        static const char *const signatures[] = {
            "(System.Char)System.Int32", "(System.Char,System.Int32)System.Int32",
            "(System.Char,System.Int32,System.Int32)System.Int32", "(System.String)System.Int32",
            "(System.String,System.Int32)System.Int32", "(System.String,System.Int32,System.Int32)System.Int32",
            "(System.String,System.StringComparison)System.Int32", "(System.String,System.Int32,System.StringComparison)System.Int32",
            "(System.String,System.Int32,System.Int32,System.StringComparison)System.Int32"
        };
        size_t i;
        for (i = 0; i < sizeof(signatures) / sizeof(*signatures); ++i)
            if (!strcmp(sig, signatures[i])) { search = 1; break; }
    } else if (m->has_this && (!strcmp(name, "IndexOfAny") || !strcmp(name, "LastIndexOfAny"))) {
        search = !strcmp(sig, "(System.Char[])System.Int32") || !strcmp(sig, "(System.Char[],System.Int32)System.Int32") ||
                 !strcmp(sig, "(System.Char[],System.Int32,System.Int32)System.Int32");
    } else if (m->has_this && (!strcmp(name, "Contains") || !strcmp(name, "StartsWith") || !strcmp(name, "EndsWith") || !strcmp(name, "Equals"))) {
        search = !strcmp(sig, "(System.String)System.Boolean") || !strcmp(sig, "(System.Char)System.Boolean") ||
                 !strcmp(sig, "(System.String,System.StringComparison)System.Boolean") ||
                 (!strcmp(name, "Contains") && !strcmp(sig, "(System.Char,System.StringComparison)System.Boolean"));
    } else {
        search = EVERYDAY_MATCH("Equals", "(System.String,System.String,System.StringComparison)System.Boolean", 3, 0) ||
                 EVERYDAY_MATCH("CompareOrdinal", "(System.String,System.String)System.Int32", 2, 0) ||
                 EVERYDAY_MATCH("Compare", "(System.String,System.String)System.Int32", 2, 0) ||
                 EVERYDAY_MATCH("Compare", "(System.String,System.String,System.StringComparison)System.Int32", 3, 0);
    }
    if (search && count >= 2 && count <= 5) return everyday_string_search(h, vm, m, a, count, out);
    if (EVERYDAY_MATCH("CompareTo", "(System.String)System.Int32", 2, 1) || EVERYDAY_MATCH("CompareTo", "(System.Object)System.Int32", 2, 1)) {
        xxemul_dotnet_method_info compare = *m;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        if (a[1].bits && strcmp(xxemul_dotnet_vm_object_type(vm, (uint32_t)a[1].bits), "System.String"))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        compare.name = "Compare";
        compare.signature = "(System.String,System.String)System.Int32";
        compare.has_this = 0;
        return everyday_string_search(h, vm, &compare, a, count, out);
    }
    split = EVERYDAY_MATCH("Split", "(System.Char[])System.String[]", 2, 1) ||
            EVERYDAY_MATCH("Split", "(System.Char[],System.Int32)System.String[]", 3, 1) ||
            EVERYDAY_MATCH("Split", "(System.Char[],System.StringSplitOptions)System.String[]", 3, 1) ||
            EVERYDAY_MATCH("Split", "(System.Char[],System.Int32,System.StringSplitOptions)System.String[]", 4, 1) ||
            EVERYDAY_MATCH("Split", "(System.String[],System.StringSplitOptions)System.String[]", 3, 1) ||
            EVERYDAY_MATCH("Split", "(System.String[],System.Int32,System.StringSplitOptions)System.String[]", 4, 1) ||
            EVERYDAY_MATCH("Split", "(System.Char,System.StringSplitOptions)System.String[]", 3, 1) ||
            EVERYDAY_MATCH("Split", "(System.Char,System.Int32,System.StringSplitOptions)System.String[]", 4, 1);
    edit = EVERYDAY_MATCH("ToUpper", "()System.String", 1, 1) || EVERYDAY_MATCH("ToUpperInvariant", "()System.String", 1, 1) ||
           EVERYDAY_MATCH("ToLower", "()System.String", 1, 1) || EVERYDAY_MATCH("ToLowerInvariant", "()System.String", 1, 1) ||
           EVERYDAY_MATCH("ToUpper", "(System.Globalization.CultureInfo)System.String", 2, 1) ||
           EVERYDAY_MATCH("ToLower", "(System.Globalization.CultureInfo)System.String", 2, 1) ||
           EVERYDAY_MATCH("ToCharArray", "()System.Char[]", 1, 1) ||
           EVERYDAY_MATCH("ToCharArray", "(System.Int32,System.Int32)System.Char[]", 3, 1) ||
           EVERYDAY_MATCH("Insert", "(System.Int32,System.String)System.String", 3, 1) ||
           EVERYDAY_MATCH("Remove", "(System.Int32)System.String", 2, 1) ||
           EVERYDAY_MATCH("Remove", "(System.Int32,System.Int32)System.String", 3, 1) ||
           EVERYDAY_MATCH("Replace", "(System.Char,System.Char)System.String", 3, 1);
    if (m->has_this && (!strcmp(name, "Trim") || !strcmp(name, "TrimStart") || !strcmp(name, "TrimEnd")))
        edit = !strcmp(sig, "()System.String") || !strcmp(sig, "(System.Char[])System.String");
    if (m->has_this && (!strcmp(name, "PadLeft") || !strcmp(name, "PadRight")))
        edit = !strcmp(sig, "(System.Int32)System.String") || !strcmp(sig, "(System.Int32,System.Char)System.String");
    if (!split && !edit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
    status = everyday_read_text(h, vm, a[0], &text);
    if (status != XXEMUL_STATUS_OK) return status;
    if (split) status = everyday_string_split(h, vm, m, a, count, out, &text);
    else status = everyday_string_edit(h, vm, m, a, count, out, &text);
    host_free(h, text.units, text.bytes);
    return status;
}

static xxemul_status everyday_floating_classification(const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                                       size_t count, xxemul_dotnet_value *out)
{
    const char *signature = !strcmp(m->type_name, "System.Double") ? "(System.Double)System.Boolean" : "(System.Single)System.Boolean";
    if (count != 1 || m->has_this || strcmp(m->signature, signature)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (a[0].kind != XXEMUL_DOTNET_VALUE_F) return XXEMUL_STATUS_DECODE_ERROR;

    /* Both Single and Double arrive as binary64 on the evaluation stack.
     * NaN payloads sort above infinity once the sign bit is removed. */
    const uint64_t infinity = UINT64_C(0x7ff0000000000000);
    const uint64_t magnitude = a[0].bits & UINT64_C(0x7fffffffffffffff);
    int result;
    if (!strcmp(m->name, "IsNaN")) result = magnitude > infinity;
    else if (!strcmp(m->name, "IsInfinity")) result = magnitude == infinity;
    else if (!strcmp(m->name, "IsPositiveInfinity")) result = a[0].bits == infinity;
    else if (!strcmp(m->name, "IsNegativeInfinity")) result = a[0].bits == UINT64_C(0xfff0000000000000);
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *out = value(XXEMUL_DOTNET_VALUE_I4, result);
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_everyday_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out, int *handled)
{
    xxemul_status status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "System.String")) status = everyday_string(h, vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Array")) {
        status = everyday_array_call(h, vm, m, a, count, out);
        if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) status = everyday_array_create(h, vm, m, a, count, out);
    }
    else if (!strcmp(m->type_name, "System.Math")) status = everyday_math(vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Convert")) status = everyday_convert(h, vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Char") || !strcmp(m->type_name, "System.Globalization.CharUnicodeInfo")) status = everyday_char(h, vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Enum")) status = everyday_enum_call(h, vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Buffer")) status = everyday_buffer(vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Globalization.CultureInfo")) {
        status = everyday_culture(h, vm, m, a, count, out);
        if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION && !h->diagnostic[0]) status = culture_call(h, vm, m, a, count, out);
    } else if (!strcmp(m->type_name, "System.Globalization.NumberFormatInfo") || !strcmp(m->type_name, "System.Globalization.TextInfo"))
        status = culture_call(h, vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.TimeZoneInfo") || !strcmp(m->type_name, "System.TimeZone"))
        status = time_zone_call(h, vm, m, a, count, out);
    else if (!strcmp(m->type_name, "System.Console")) status = everyday_console(h, vm, m, count, out);
    else if (!strcmp(m->type_name, "System.Double") || !strcmp(m->type_name, "System.Single"))
        status = !strcmp(m->name, "Parse") || !strcmp(m->name, "TryParse") ? everyday_scalar_parse(h, vm, m, a, count, out) : everyday_floating_classification(m, a, count, out);
    else if (!strcmp(m->type_name, "System.Environment")) {
        if (EVERYDAY_MATCH("get_ProcessorCount", "()System.Int32", 0, 0))
            *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        else if (EVERYDAY_MATCH("get_Is64BitProcess", "()System.Boolean", 0, 0)) {
            const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
            unsigned width = program->managed_pointer_size ? program->managed_pointer_size : program->pointer_size;
            *out = value(XXEMUL_DOTNET_VALUE_I4, width == 8);
        } else if (EVERYDAY_MATCH("get_HasShutdownStarted", "()System.Boolean", 0, 0))
            *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
        else if (EVERYDAY_MATCH("get_ExitCode", "()System.Int32", 0, 0))
            *out = value(XXEMUL_DOTNET_VALUE_I4, h->exit_code);
        else if (EVERYDAY_MATCH("set_ExitCode", "(System.Int32)System.Void", 1, 0))
            h->exit_code = (uint32_t)a[0].bits;
        else goto done;
        status = XXEMUL_STATUS_OK;
    } else if (!strcmp(m->name, "Parse") || !strcmp(m->name, "TryParse"))
        status = everyday_scalar_parse(h, vm, m, a, count, out);
done:
    *handled = status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION || h->diagnostic[0] != 0;
    return status;
}

#undef EVERYDAY_MATCH
