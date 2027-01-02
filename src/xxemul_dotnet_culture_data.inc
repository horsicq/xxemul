/* SPDX-License-Identifier: MIT */

/* Calls of the managed library to the emulator: functions of the module
 * "xxemul". Text gives data of the Windows locales, several texts are joined
 * with zeros, null means no such data. Extra keeps the date formats of a
 * culture with its object. */

#ifdef _WIN32
typedef struct culture_texts {
    wchar_t *text;
    size_t length, capacity;
    int failed;
} culture_texts;

static void culture_texts_add(culture_texts *out, const wchar_t *text)
{
    const size_t size = wcslen(text), need = out->length + size + 2;
    if (need > out->capacity) {
        const size_t capacity = need * 2 + 256;
        wchar_t *grown = realloc(out->text, capacity * sizeof(*grown));
        if (!grown) {
            out->failed = 1;
            return;
        }
        out->text = grown;
        out->capacity = capacity;
    }
    if (out->length) out->text[out->length++] = 0;
    memcpy(out->text + out->length, text, size * sizeof(*text));
    out->length += size;
}

static BOOL CALLBACK culture_calendar_text(LPWSTR text, CALID calendar, LPWSTR reserved, LPARAM context)
{
    (void)calendar;
    (void)reserved;
    culture_texts_add((culture_texts *)context, text);
    return TRUE;
}

static BOOL CALLBACK culture_time_text(LPWSTR text, LPARAM context)
{
    culture_texts_add((culture_texts *)context, text);
    return TRUE;
}

static BOOL CALLBACK culture_locale_text(LPWSTR text, DWORD flags, LPARAM context)
{
    (void)flags;
    culture_texts_add((culture_texts *)context, text);
    return TRUE;
}

static int culture_data_text(const char *culture, uint32_t kind, uint32_t a, uint32_t b, culture_texts *out)
{
    wchar_t name[LOCALE_NAME_MAX_LENGTH], text[512];
    const wchar_t *locale = NULL;
    DWORD number = 0;
    if (culture) {
        if (!MultiByteToWideChar(CP_UTF8, 0, culture, -1, name, LOCALE_NAME_MAX_LENGTH)) return 0;
        locale = clock_windows_name(name);
    }
    switch (kind) {
        case 0: if (!GetLocaleInfoEx(locale, a, text, 512)) return 0; break;
        case 1: if (!GetCalendarInfoEx(locale, a, NULL, b, text, 512, NULL)) return 0; break;
        case 2: return EnumCalendarInfoExEx(culture_calendar_text, locale, a, NULL, b, (LPARAM)out) && out->length;
        case 3: return EnumTimeFormatsEx(culture_time_text, locale, a, (LPARAM)out) && out->length;
        case 4: return EnumSystemLocalesEx(culture_locale_text, a, (LPARAM)out, NULL) && out->length;
        case 5:
            if (!GetLocaleInfoEx(locale, a | LOCALE_RETURN_NUMBER, (LPWSTR)&number, sizeof(number) / sizeof(wchar_t))) return 0;
            swprintf(text, 512, L"%lu", (unsigned long)number);
            break;
        case 6: if (!LCIDToLocaleName(a, text, 512, LOCALE_ALLOW_NEUTRAL_NAMES)) return 0; break;
        case 7:
            number = LocaleNameToLCID(locale, LOCALE_ALLOW_NEUTRAL_NAMES);
            if (!number) return 0;
            swprintf(text, 512, L"%lu", (unsigned long)number);
            break;
        case 8: if (!ResolveLocaleName(locale, text, 512)) return 0; break;
        default: return 0;
    }
    culture_texts_add(out, text);
    return 1;
}
#endif

static xxemul_status culture_library_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *entry, const xxemul_dotnet_value *a,
                                          size_t count, xxemul_dotnet_value *out)
{
    bcl_object *o;
    *out = object_value(0);
    if (!strcmp(entry, "Extra") && count == 2 && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_CONSTANT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (a[1].bits) o->target = a[1];
        if (o->target.kind == XXEMUL_DOTNET_VALUE_OBJECT) *out = object_value((uint32_t)o->target.bits);
        return XXEMUL_STATUS_OK;
    }
    /* A read-only copy of a culture. */
    if (!strcmp(entry, "Freeze") && count == 1 && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_CONSTANT) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        o->insensitive = 1;
        *out = a[0];
        if (o->source && (o = lookup(h, vm, o->source)) != NULL) o->insensitive = 1;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(entry, "Text") && count == 4 && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
#ifdef _WIN32
        culture_texts texts = {0};
        size_t length;
        const char *culture = a[0].bits ? get_string(vm, a[0], &length) : NULL;
        xxemul_status status = XXEMUL_STATUS_OK;
        if (culture_data_text(culture, (uint32_t)a[1].bits, (uint32_t)a[2].bits, (uint32_t)a[3].bits, &texts) && !texts.failed) {
            const int size = texts.length ? WideCharToMultiByte(CP_UTF8, 0, texts.text, (int)texts.length, NULL, 0, NULL, NULL) : 0;
            char *text = host_alloc(h, (size_t)size + 1);
            if (!text) status = XXEMUL_STATUS_LIMIT_REACHED;
            else {
                if (size) WideCharToMultiByte(CP_UTF8, 0, texts.text, (int)texts.length, text, size, NULL, NULL);
                status = text_result(vm, text, (size_t)size, out);
                host_free(h, text, (size_t)size + 1);
            }
        }
        free(texts.text);
        return status;
#else
        return XXEMUL_STATUS_OK;
#endif
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}
