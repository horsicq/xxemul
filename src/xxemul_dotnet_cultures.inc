/* SPDX-License-Identifier: MIT */

/* CultureInfo, NumberFormatInfo, TextInfo and the time zone of this computer. */

static const char culture_prefix[] = "System.Globalization.CultureInfo:";
static const char text_info_prefix[] = "System.Globalization.TextInfo:";

static const number_culture *number_of(xxemul_dotnet_bcl_host *h, const bcl_object *o)
{
    if (!o) return NULL;
    if (o->kind == BCL_NUMBER_FORMAT) return (const number_culture *)(const void *)o->bytes;
    if (o->kind != BCL_CONSTANT || !o->name) return NULL;
    if (o->source) return number_of(h, lookup(h, o->vm, o->source));
    if (!strcmp(o->name, invariant_culture_key)) return &number_invariant;
    return strncmp(o->name, culture_prefix, sizeof(culture_prefix) - 1) ? NULL : number_named(h, o->name + sizeof(culture_prefix) - 1);
}

/* IFormatProvider.GetFormat of a class of the program. NULL object: it has no such format. */
static xxemul_status culture_guest_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider, const char *type,
                                          xxemul_dotnet_value *out, int *handled)
{
    xxemul_dotnet_value arguments[2];
    xxemul_status status;
    *handled = 0;
    if (lookup(h, vm, (uint32_t)provider.bits)) return XXEMUL_STATUS_OK;
    arguments[0] = provider;
    status = bcl_type_object(h, vm, type, &arguments[1]);
    return status == XXEMUL_STATUS_OK ? xxemul_dotnet_vm_interface_guest(vm, "System.IFormatProvider", "GetFormat", "(System.Type)System.Object",
                                                                       arguments, 2, out, handled) : status;
}

static xxemul_status number_provider(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider, const number_culture **culture)
{
    xxemul_dotnet_value format = {0};
    xxemul_status status;
    int handled;
    *culture = NULL;
    if (provider.kind != XXEMUL_DOTNET_VALUE_OBJECT || provider.bits > UINT32_MAX) return XXEMUL_STATUS_DECODE_ERROR;
    if (provider.bits && !(*culture = number_of(h, lookup(h, vm, (uint32_t)provider.bits)))) {
        status = culture_guest_format(h, vm, provider, "System.Globalization.NumberFormatInfo", &format, &handled);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!handled || (format.bits && !(*culture = number_of(h, lookup(h, vm, (uint32_t)format.bits)))))
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the numbers of this format provider are unsupported");
    }
    if (!*culture) *culture = number_current(h);
    return XXEMUL_STATUS_OK;
}

static xxemul_status number_format_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const number_culture *culture, int read_only,
                                          uint32_t reference, bcl_object **result)
{
    bcl_object *o;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (reference) o = attach(h, vm, reference, BCL_NUMBER_FORMAT);
    else status = new_host_object(h, vm, "System.Globalization.NumberFormatInfo", BCL_NUMBER_FORMAT, &o);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!o || !(o->bytes = host_alloc(h, sizeof(*culture)))) return XXEMUL_STATUS_LIMIT_REACHED;
    o->length = o->capacity = sizeof(*culture);
    memcpy(o->bytes, culture, sizeof(*culture));
    o->insensitive = (unsigned)read_only;
    *result = o;
    return XXEMUL_STATUS_OK;
}

static xxemul_status culture_read_only(xxemul_dotnet_vm *vm)
{
    return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException", "Instance is read-only.", NULL);
}

static xxemul_status number_format_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                        const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
#define NUMBER_TEXT(name, field) {name, offsetof(number_culture, field), sizeof(((number_culture *)0)->field), 's'}
#define NUMBER_COUNT(name, field, limit) {name, offsetof(number_culture, field), limit, 'i'}
#define NUMBER_SIZES(name, field) {name, offsetof(number_culture, field), 0, 'a'}
    static const struct { const char *name; size_t offset, size; char kind; } members[] = {
        NUMBER_TEXT("NegativeSign", negative), NUMBER_TEXT("PositiveSign", positive), NUMBER_TEXT("NumberDecimalSeparator", point),
        NUMBER_TEXT("NumberGroupSeparator", group), NUMBER_TEXT("CurrencyDecimalSeparator", money_point),
        NUMBER_TEXT("CurrencyGroupSeparator", money_group), NUMBER_TEXT("PercentDecimalSeparator", percent_point),
        NUMBER_TEXT("PercentGroupSeparator", percent_group), NUMBER_TEXT("PercentSymbol", percent), NUMBER_TEXT("PerMilleSymbol", per_mille),
        NUMBER_TEXT("CurrencySymbol", currency), NUMBER_TEXT("NaNSymbol", nan), NUMBER_TEXT("PositiveInfinitySymbol", infinity),
        NUMBER_TEXT("NegativeInfinitySymbol", minus_infinity),
        NUMBER_COUNT("NumberDecimalDigits", digits, 99), NUMBER_COUNT("CurrencyDecimalDigits", money_digits, 99),
        NUMBER_COUNT("PercentDecimalDigits", percent_digits, 99), NUMBER_COUNT("NumberNegativePattern", negative_pattern, 4),
        NUMBER_COUNT("CurrencyPositivePattern", money_positive, 3), NUMBER_COUNT("CurrencyNegativePattern", money_negative, 15),
        NUMBER_COUNT("PercentPositivePattern", percent_positive, 3), NUMBER_COUNT("PercentNegativePattern", percent_negative, 11),
        NUMBER_SIZES("NumberGroupSizes", sizes), NUMBER_SIZES("CurrencyGroupSizes", money_sizes), NUMBER_SIZES("PercentGroupSizes", percent_sizes)
    };
#undef NUMBER_TEXT
#undef NUMBER_COUNT
#undef NUMBER_SIZES
    const char *name = m->name;
    const number_culture *culture;
    bcl_object *o;
    xxemul_status status;
    size_t i, j;
    if (!m->has_this) {
        int invariant = !strcmp(name, "get_InvariantInfo");
        if (!invariant && strcmp(name, "get_CurrentInfo") && strcmp(name, "GetInstance")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count && a[0].bits && (o = lookup(h, vm, (uint32_t)a[0].bits)) != NULL && o->kind == BCL_NUMBER_FORMAT) {
            *out = a[0];
            return XXEMUL_STATUS_OK;
        }
        culture = &number_invariant;
        if (!invariant && (status = number_provider(h, vm, count ? a[0] : object_value(0), &culture)) != XXEMUL_STATUS_OK) return status;
        status = number_format_object(h, vm, culture, 1, 0, &o);
        if (status == XXEMUL_STATUS_OK) *out = object_value(o->reference);
        return status;
    }
    if (!strcmp(name, ".ctor") && count == 1) return number_format_object(h, vm, &number_invariant, 0, (uint32_t)a[0].bits, &o);
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (!o || o->kind != BCL_NUMBER_FORMAT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "Clone")) {
        number_culture copy = *(const number_culture *)(const void *)o->bytes;
        status = number_format_object(h, vm, &copy, 0, 0, &o);
        if (status == XXEMUL_STATUS_OK) *out = object_value(o->reference);
        return status;
    }
    if (!strcmp(name, "get_IsReadOnly")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, o->insensitive);
        return XXEMUL_STATUS_OK;
    }
    for (i = 0; i < sizeof(members) / sizeof(*members); ++i) {
        void *field = o->bytes + members[i].offset;
        if ((strncmp(name, "get_", 4) && strncmp(name, "set_", 4)) || strcmp(name + 4, members[i].name)) continue;
        if (name[0] == 'g') {
            uint32_t array;
            const number_sizes *sizes = field;
            if (members[i].kind == 's') return text_result(vm, field, strlen(field), out);
            if (members[i].kind == 'i') {
                *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t) * (int *)field);
                return XXEMUL_STATUS_OK;
            }
            status = xxemul_dotnet_vm_new_array(vm, "System.Int32", sizes->count, &array);
            for (j = 0; status == XXEMUL_STATUS_OK && j < sizes->count; ++j)
                status = xxemul_dotnet_vm_array_set(vm, array, j, value(XXEMUL_DOTNET_VALUE_I4, sizes->size[j]));
            if (status == XXEMUL_STATUS_OK) *out = object_value(array);
            return status;
        }
        if (members[i].kind == 's') {
            size_t size;
            const char *text = a[1].bits ? get_string(vm, a[1], &size) : NULL;
            if (!text) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException",
                "String reference not set to an instance of a String.", members[i].name);
            if (o->insensitive) return culture_read_only(vm);
            if (!size && strstr(name, "DecimalSeparator"))
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Decimal separator cannot be the empty string.", NULL);
            if (size >= members[i].size) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "a long %s is unsupported", members[i].name);
            memcpy(field, text, size);
            ((char *)field)[size] = 0;
            return XXEMUL_STATUS_OK;
        }
        if (members[i].kind == 'i') {
            int32_t number = (int32_t)a[1].bits;
            if (number < 0 || (size_t)number > members[i].size) {
                char message[64];
                snprintf(message, sizeof(message), "Valid values are between 0 and %u, inclusive.", (unsigned)members[i].size);
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException", message, members[i].name);
            }
            if (o->insensitive) return culture_read_only(vm);
            *(int *)field = number;
            return XXEMUL_STATUS_OK;
        } else {
            number_sizes sizes = {{0}, 0};
            size_t length;
            if (!a[1].bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Object cannot be null.", members[i].name);
            if (o->insensitive) return culture_read_only(vm);
            status = xxemul_dotnet_vm_array_length(vm, (uint32_t)a[1].bits, &length);
            if (status != XXEMUL_STATUS_OK) return status;
            if (length > sizeof(sizes.size)) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "more than ten group sizes are unsupported");
            for (j = 0; j < length; ++j) {
                xxemul_dotnet_value item;
                status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[1].bits, j, &item);
                if (status != XXEMUL_STATUS_OK) return status;
                /* Only the last size may be 0. */
                if ((uint32_t)item.bits > 9 || (!(uint32_t)item.bits && j + 1 < length))
                    return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException",
                        "Every element in the value array should be between one and nine, except for the last element, which can be zero.",
                        members[i].name);
                sizes.size[j] = (uint8_t)item.bits;
            }
            sizes.count = (uint8_t)length;
            *(number_sizes *)field = sizes;
            return XXEMUL_STATUS_OK;
        }
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static int number_invariant_name(const char *name)
{
    return !strcmp(name, invariant_culture_key) || !strcmp(name, culture_prefix);
}

/* Two cultures are equal if their names are. */
static int culture_same(xxemul_dotnet_vm *vm, xxemul_dotnet_value left, xxemul_dotnet_value right)
{
    xxemul_dotnet_bcl_host *h = xxemul_dotnet_vm_bcl_context(vm);
    const bcl_object *a = h && left.bits ? lookup(h, vm, (uint32_t)left.bits) : NULL, *b = a && right.bits ? lookup(h, vm, (uint32_t)right.bits) : NULL;
    return b && a->kind == BCL_CONSTANT && b->kind == BCL_CONSTANT && a->name && b->name && !strncmp(a->name, "System.Globalization.CultureInfo", 32) &&
           (!strcmp(a->name, b->name) || (number_invariant_name(a->name) && number_invariant_name(b->name)));
}

/* The culture of the running thread. */
static xxemul_status culture_current(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, int user_interface, const xxemul_dotnet_value *store,
                                     xxemul_dotnet_value *out)
{
    uint32_t *slot = user_interface ? &h->current_ui_culture : &h->current_culture, text;
    xxemul_dotnet_value created;
    const char *name;
    xxemul_status status;
    if (h->culture_vm && h->culture_vm != vm && (h->current_culture || h->current_ui_culture))
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the culture of another application domain is unsupported");
    if (store) {
        if (!store->bits) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "value");
        if (!number_of(h, lookup(h, vm, (uint32_t)store->bits))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *slot = (uint32_t)store->bits;
    } else {
        if (!*slot) {
            name = number_user_culture(h);
            status = xxemul_dotnet_vm_new_string(vm, name, strlen(name), &text);
            if (status == XXEMUL_STATUS_OK) status = everyday_named_culture(h, vm, object_value(text), 0, &created);
            if (status != XXEMUL_STATUS_OK) return status;
            *slot = (uint32_t)created.bits;
        }
        *out = object_value(*slot);
    }
    h->culture_vm = vm;
    if (!user_interface) h->number_current = NULL;
    return XXEMUL_STATUS_OK;
}

static xxemul_status culture_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                  const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *culture;
    bcl_object *o, *numbers;
    xxemul_status status;
    int invariant;
    if (!strcmp(m->type_name, "System.Globalization.NumberFormatInfo")) return number_format_call(h, vm, m, a, count, out);
    if (!m->has_this) {
        if (!strcmp(name, "get_CurrentCulture") || !strcmp(name, "get_CurrentUICulture")) return culture_current(h, vm, strlen(name) > 18, NULL, out);
        if (!strcmp(name, "set_CurrentCulture") || !strcmp(name, "set_CurrentUICulture")) return culture_current(h, vm, strlen(name) > 18, a, out);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (!o || o->kind != BCL_CONSTANT || !o->name) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(m->type_name, "System.Globalization.TextInfo")) {
        if (count != 1 || strncmp(o->name, text_info_prefix, sizeof(text_info_prefix) - 1)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        culture = o->name + sizeof(text_info_prefix) - 1;
        if (!strcmp(name, "get_CultureName")) return text_result(vm, culture, strlen(culture), out);
        if (strcmp(name, "get_ListSeparator")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!*culture) return text_result(vm, ",", 1, out);
    } else {
        invariant = !strcmp(o->name, invariant_culture_key);
        culture = invariant ? "" : bcl_culture_name(h, vm, a[0]);
        if (!culture) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!strcmp(name, "get_Name") || !strcmp(name, "ToString")) return text_result(vm, culture, strlen(culture), out);
        if (!strcmp(name, "get_IsReadOnly")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, o->insensitive || invariant);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "Equals") && count == 2) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, a[0].bits == a[1].bits || culture_same(vm, a[0], a[1]));
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "get_NumberFormat")) {
            if (!o->source) {
                const number_culture *found = number_of(h, o);
                uint32_t reference = o->reference;
                if (!found) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the numbers of the culture '%s' are unsupported", culture);
                status = number_format_object(h, vm, found, o->insensitive || invariant, 0, &numbers);
                if (status != XXEMUL_STATUS_OK) return status;
                o = lookup(h, vm, reference);
                o->source = numbers->reference;
                h->number_current = NULL;
            }
            *out = object_value(o->source);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "set_NumberFormat") && count == 2) {
            numbers = a[1].bits ? lookup(h, vm, (uint32_t)a[1].bits) : NULL;
            if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
            if (o->insensitive || invariant) return culture_read_only(vm);
            if (!numbers || numbers->kind != BCL_NUMBER_FORMAT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            o->source = numbers->reference;
            h->number_current = NULL;
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "Clone")) {
            char key[160];
            uint32_t source = o->source;
            /* A clone of the invariant culture may be changed, so it has another key. */
            snprintf(key, sizeof(key), "%s%s", culture_prefix, culture);
            status = new_host_object(h, vm, "System.Globalization.CultureInfo", BCL_CONSTANT, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!(o->name = host_string(h, key, strlen(key)))) return XXEMUL_STATUS_LIMIT_REACHED;
            *out = object_value(o->reference);
            if (source) {
                uint32_t reference = o->reference;
                xxemul_dotnet_root root;
                xxemul_dotnet_vm_push_root(vm, &root, *out);
                status = number_format_object(h, vm, number_of(h, lookup(h, vm, source)), 0, 0, &numbers);
                xxemul_dotnet_vm_pop_root(vm, &root);
                if (status == XXEMUL_STATUS_OK) lookup(h, vm, reference)->source = numbers->reference;
            }
            return status;
        }
        if (!strcmp(name, "get_TextInfo")) {
            char key[160];
            snprintf(key, sizeof(key), "%s%s", text_info_prefix, culture);
            status = new_host_object(h, vm, "System.Globalization.TextInfo", BCL_CONSTANT, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!(o->name = host_string(h, key, strlen(key)))) return XXEMUL_STATUS_LIMIT_REACHED;
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    }
#ifdef _WIN32
    {
        static const struct { const char *name; unsigned type; const char *invariant; } texts[] = {
            {"get_ListSeparator", LOCALE_SLIST, ","}, {"get_EnglishName", 0x72 /* LOCALE_SENGLISHDISPLAYNAME */, "Invariant Language (Invariant Country)"},
            {"get_DisplayName", LOCALE_SLOCALIZEDDISPLAYNAME, "Invariant Language (Invariant Country)"},
            {"get_NativeName", 0x73 /* LOCALE_SNATIVEDISPLAYNAME */, "Invariant Language (Invariant Country)"},
            {"get_TwoLetterISOLanguageName", LOCALE_SISO639LANGNAME, "iv"}, {"get_ThreeLetterISOLanguageName", 0x67 /* LOCALE_SISO639LANGNAME2 */, "ivl"}
        };
        wchar_t wide[LOCALE_NAME_MAX_LENGTH];
        char text[384];
        size_t i, size;
        if (count != 1 || !MultiByteToWideChar(CP_UTF8, 0, culture, -1, wide, LOCALE_NAME_MAX_LENGTH)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (i = 0; i < sizeof(texts) / sizeof(*texts); ++i) {
            if (strcmp(name, texts[i].name)) continue;
            if (!*culture) return text_result(vm, texts[i].invariant, strlen(texts[i].invariant), out);
            size = clock_locale_text(wide, texts[i].type, text, sizeof(text) - 16);
            if (size && clock_old_chinese(wide) && strstr(name, "Name") && !strstr(name, "ISO")) {
                strcpy(text + size - 1, strcmp(name, "get_NativeName") ? " Legacy" :
                    clock_old_chinese(wide) == 1 ? " \xe6\x97\xa7\xe7\x89\x88" : " \xe8\x88\x8a\xe7\x89\x88");
                size = strlen(text) + 1;
            }
            return size ? text_result(vm, text, size - 1, out) : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (!strcmp(name, "get_LCID")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, *culture ? LocaleNameToLCID(wide, 0) : 127u);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "get_IsNeutralCulture")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, *culture && clock_locale_text(wide, 0x71 /* LOCALE_INEUTRAL */, text, sizeof(text)) && *text == '1');
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "get_Parent")) {
            uint32_t reference;
            char neutral[4];
            text[0] = 0;
            if (clock_old_chinese(wide)) strcpy(text, clock_old_chinese(wide) == 1 ? "zh-Hans" : "zh-Hant");
            else if (*culture) clock_locale_text(wide, 0x6d /* LOCALE_SPARENT */, text, sizeof(text));
            if (!clock_old_chinese(wide) && !strncmp(text, "zh-Han", 6) && clock_locale_text(wide, 0x71, neutral, sizeof(neutral)) && *neutral == '0') { /* zh-CN and the other countries. */
                if (!strcmp(text, "zh-Hans")) strcpy(text, "zh-CHS");
                else if (!strcmp(text, "zh-Hant")) strcpy(text, "zh-CHT");
            }
            status = xxemul_dotnet_vm_new_string(vm, text, strlen(text), &reference);
            return status == XXEMUL_STATUS_OK ? everyday_named_culture(h, vm, object_value(reference), 0, out) : status;
        }
    }
#endif
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

#ifdef _WIN32
/* When daylight saving time begins or ends in a year: "the last Sunday in March at 2:00". */
static int clock_transition(const SYSTEMTIME *rule, unsigned year, uint64_t *ticks)
{
    uint64_t date, time;
    unsigned day, first, last;
    if (!rule->wMonth || rule->wMonth > 12 || !datetime_date((int)year, rule->wMonth, 1, &date) ||
        !datetime_time(rule->wHour, rule->wMinute, rule->wSecond, &time)) return 0;
    if (rule->wYear) day = rule->wDay;
    else {
        first = (unsigned)((date / datetime_day + 1) % 7);
        last = datetime_month_days(year, rule->wMonth);
        day = 1 + (rule->wDayOfWeek + 7 - first) % 7 + 7u * (rule->wDay - 1u);
        while (day > last) day -= 7;
    }
    *ticks = date + (day - 1) * datetime_day + time + rule->wMilliseconds * (datetime_second / 1000);
    return 1;
}
#endif

/* The offset of the time zone of this computer at a UTC or local time. As in
 * .NET Framework, a local time that occurs twice or never is standard time. */
static int clock_zone_offset(uint64_t ticks, int utc, int64_t *offset, int *daylight, int *twice)
{
#ifdef _WIN32
    DYNAMIC_TIME_ZONE_INFORMATION dynamic;
    TIME_ZONE_INFORMATION zone;
    const int64_t minute = (int64_t)datetime_second * 60;
    int64_t base, delta, begin, end, at = (int64_t)ticks;
    uint64_t start, stop;
    unsigned year, month, day;
    *daylight = *twice = 0;
    if (GetDynamicTimeZoneInformation(&dynamic) == TIME_ZONE_ID_INVALID) return 0;
    datetime_parts(ticks, &year, &month, &day);
    if (!GetTimeZoneInformationForYear((USHORT)year, &dynamic, &zone)) return 0;
    base = -(int64_t)(zone.Bias + zone.StandardBias) * minute;
    *offset = base;
    if (utc) {
        int64_t local = at + base;
        unsigned shifted;
        if (local < 0) return 1;
        datetime_parts((uint64_t)local, &shifted, &month, &day);
        if (shifted != year && !GetTimeZoneInformationForYear((USHORT)(year = shifted), &dynamic, &zone)) return 0;
    }
    if (!zone.StandardDate.wMonth || dynamic.DynamicDaylightTimeDisabled || !clock_transition(&zone.DaylightDate, year, &start) ||
        !clock_transition(&zone.StandardDate, year, &stop)) return 1;
    delta = -(int64_t)(zone.DaylightBias - zone.StandardBias) * minute;
    begin = (int64_t)start;
    end = (int64_t)stop;
    if (utc) {
        begin -= base;
        end -= base + delta;
    } else if (delta > 0) {
        begin += delta;
        end -= delta;
    }
    *daylight = begin <= end ? at >= begin && at < end : at >= begin || at < end;
    if (*daylight) *offset += delta;
    *twice = utc && *daylight && at >= end - delta && at < end;
    return 1;
#else
    (void)ticks;
    (void)utc;
    (void)offset;
    (void)daylight;
    (void)twice;
    return 0;
#endif
}

static xxemul_status clock_zone_unknown(xxemul_dotnet_bcl_host *h)
{
    return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the time zone of this computer is unknown");
}

/* Convert the data of a DateTime. An unspecified time is taken for the other kind. */
static xxemul_status clock_convert(xxemul_dotnet_bcl_host *h, uint64_t data, int to_utc, uint64_t *result)
{
    const int64_t maximum = (int64_t)(datetime_year_days(10000) * datetime_day - 1);
    unsigned kind = (unsigned)(data >> 62);
    int64_t offset, ticks = (int64_t)(data & datetime_tick_mask);
    int daylight, twice;
    *result = data;
    if (to_utc ? kind == 1 : kind >= 2) return XXEMUL_STATUS_OK;
    if (!clock_zone_offset((uint64_t)ticks, !to_utc, &offset, &daylight, &twice)) return clock_zone_unknown(h);
    /* The first of the two equal local times is remembered. */
    if (to_utc && kind == 3 && !daylight) {
        int64_t later;
        if (!clock_zone_offset((uint64_t)(ticks - offset - (int64_t)datetime_second * 3600), 1, &later, &daylight, &twice)) return clock_zone_unknown(h);
        if (twice) offset = later;
    }
    ticks += to_utc ? -offset : offset;
    if (ticks < 0) ticks = 0;
    if (ticks > maximum) ticks = maximum;
    *result = (uint64_t)ticks | (to_utc ? UINT64_C(1) : twice ? UINT64_C(3) : UINT64_C(2)) << 62;
    return XXEMUL_STATUS_OK;
}

/* "+1", "+01" or "+01:00" */
static xxemul_status clock_zone_text(xxemul_dotnet_bcl_host *h, uint64_t data, size_t run, custom_output *out)
{
    int64_t offset = 0;
    unsigned minutes;
    char text[32];
    uint64_t utc;
    if (data >> 62 != 1) {
        xxemul_status status = clock_convert(h, data, 1, &utc);
        if (status != XXEMUL_STATUS_OK) return status;
        offset = (int64_t)(data & datetime_tick_mask) - (int64_t)(utc & datetime_tick_mask);
    }
    minutes = (unsigned)((offset < 0 ? -offset : offset) / ((int64_t)datetime_second * 60));
    if (run == 1) snprintf(text, sizeof(text), "%c%u", offset < 0 ? '-' : '+', minutes / 60);
    else if (run == 2) snprintf(text, sizeof(text), "%c%02u", offset < 0 ? '-' : '+', minutes / 60);
    else snprintf(text, sizeof(text), "%c%02u:%02u", offset < 0 ? '-' : '+', minutes / 60, minutes % 60);
    custom_append(out, text, strlen(text));
    return out->status;
}

/* The members of DateTime that need the time zone. */
static xxemul_status clock_zone_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                     const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name;
    int to_utc = !strcmp(name, "ToUniversalTime"), daylight = !strcmp(name, "IsDaylightSavingTime"), twice;
    xxemul_dotnet_value data;
    xxemul_status status;
    uint64_t result;
    int64_t offset;
    int specify = !m->has_this && count == 2 && !strcmp(name, "SpecifyKind");
    if (!specify && (count != 1 || !m->has_this || (!to_utc && !daylight && strcmp(name, "ToLocalTime") && strcmp(name, "ToBinary"))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = clock_read(vm, &clock_datetime, a[0], &data);
    if (status != XXEMUL_STATUS_OK) return status;
    if (specify) {
        if ((uint32_t)a[1].bits > 2) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Invalid DateTimeKind value.", "kind");
        return clock_struct(vm, &clock_datetime, (data.bits & datetime_tick_mask) | (a[1].bits & 3) << 62, out);
    }
    if (daylight) {
        if (data.bits >> 62 == 1) daylight = 0;
        else if (data.bits >> 62 == 3) daylight = 1;
        else if (!clock_zone_offset(data.bits & datetime_tick_mask, 0, &offset, &daylight, &twice)) return clock_zone_unknown(h);
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)daylight);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "ToBinary")) {
        result = data.bits;
        if (data.bits >> 62 >= 2) {
            status = clock_convert(h, data.bits, 1, &result);
            result = (result & datetime_tick_mask) | UINT64_C(1) << 63;
        }
        *out = value(XXEMUL_DOTNET_VALUE_I8, result);
        return status;
    }
    status = clock_convert(h, data.bits, to_utc, &result);
    return status == XXEMUL_STATUS_OK ? clock_struct(vm, &clock_datetime, result, out) : status;
}

/* TimeZoneInfo.Local and Utc, TimeZone.CurrentTimeZone. */
static xxemul_status time_zone_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                    const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    static const char local_name[] = "System.TimeZoneInfo:Local", old_name[] = "System.TimeZoneInfo:Current", utc_name[] = "System.TimeZoneInfo:Utc";
    const char *name = m->name, *key;
    bcl_object *o;
    xxemul_dotnet_value data;
    xxemul_status status;
    uint64_t result;
    int64_t offset = 0;
    int daylight = 0, twice, utc;
    if (!m->has_this && !count) {
        key = !strcmp(name, "get_Utc") ? utc_name : !strcmp(name, "get_Local") ? local_name : !strcmp(name, "get_CurrentTimeZone") ? old_name : NULL;
        if (!key) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (o = h->objects; o; o = o->next) if (o->vm == vm && o->kind == BCL_CONSTANT && o->name && !strcmp(o->name, key)) break;
        if (!o) {
            status = new_host_object(h, vm, m->type_name, BCL_CONSTANT, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!(o->name = host_string(h, key, strlen(key)))) return XXEMUL_STATUS_LIMIT_REACHED;
        }
        *out = object_value(o->reference);
        return XXEMUL_STATUS_OK;
    }
    if (!m->has_this && count == 1 && !strcmp(m->signature, "(System.DateTime)System.DateTime") && !strcmp(name, "ConvertTimeToUtc")) {
        status = clock_read(vm, &clock_datetime, a[0], &data);
        if (status == XXEMUL_STATUS_OK) status = clock_convert(h, data.bits, 1, &result);
        return status == XXEMUL_STATUS_OK ? clock_struct(vm, &clock_datetime, result, out) : status;
    }
    if (!m->has_this || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (!o || o->kind != BCL_CONSTANT || !o->name || strncmp(o->name, "System.TimeZoneInfo:", 20)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    utc = !strcmp(o->name, utc_name);
    if (count == 2 && strstr(m->signature, "(System.DateTime)") == m->signature && (!strcmp(name, "GetUtcOffset") || !strcmp(name, "IsDaylightSavingTime"))) {
        status = clock_read(vm, &clock_datetime, a[1], &data);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!utc && data.bits >> 62 == 1 && !strcmp(m->type_name, "System.TimeZone")) offset = 0;
        else if (!utc && !clock_zone_offset(data.bits & datetime_tick_mask, data.bits >> 62 == 1, &offset, &daylight, &twice)) return clock_zone_unknown(h);
        if (strcmp(name, "GetUtcOffset")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)daylight);
            return XXEMUL_STATUS_OK;
        }
        return clock_struct(vm, &clock_timespan, (uint64_t)offset, out);
    }
    if (count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "get_BaseUtcOffset") || !strcmp(name, "get_SupportsDaylightSavingTime") || !strcmp(name, "get_Id") ||
        !strcmp(name, "get_StandardName") || !strcmp(name, "get_DaylightName")) {
#ifdef _WIN32
        DYNAMIC_TIME_ZONE_INFORMATION zone;
        char text[256];
        if (!utc && GetDynamicTimeZoneInformation(&zone) == TIME_ZONE_ID_INVALID) return clock_zone_unknown(h);
        if (!strcmp(name, "get_SupportsDaylightSavingTime")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, !utc && zone.StandardDate.wMonth != 0);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "get_BaseUtcOffset"))
            return clock_struct(vm, &clock_timespan, utc ? 0 : (uint64_t)(-(int64_t)zone.Bias * 60 * (int64_t)datetime_second), out);
        if (utc) return text_result(vm, "UTC", 3, out);
        if (!WideCharToMultiByte(CP_UTF8, 0, !strcmp(name, "get_Id") ? zone.TimeZoneKeyName : !strcmp(name, "get_StandardName") ? zone.StandardName : zone.DaylightName,
                                 -1, text, (int)sizeof(text), NULL, NULL)) return XXEMUL_STATUS_DECODE_ERROR;
        return text_result(vm, text, strlen(text), out);
#else
        return clock_zone_unknown(h);
#endif
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
