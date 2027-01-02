/* SPDX-License-Identifier: MIT */

/* NumberFormatInfo. The patterns have the numbers of .NET Framework. */
typedef struct number_sizes {
    uint8_t size[10]; /* The last one repeats, 0 leaves the rest without groups. */
    uint8_t count;
} number_sizes;

typedef struct number_culture {
    struct number_culture *next;
    char name[96];
    char negative[16], positive[16], point[16], group[16], money_point[16], money_group[16];
    char percent_point[16], percent_group[16], percent[16], per_mille[16], currency[32], nan[96], infinity[32], minus_infinity[32];
    number_sizes sizes, money_sizes, percent_sizes;
    int digits, money_digits, percent_digits, negative_pattern, money_positive, money_negative, percent_positive, percent_negative;
} number_culture;

#define NUMBER_ENGLISH \
    .negative = "-", .positive = "+", .point = ".", .group = ",", .money_point = ".", .money_group = ",", .percent_point = ".", \
    .percent_group = ",", .percent = "%", .per_mille = "\xe2\x80\xb0", .nan = "NaN", .sizes = {{3}, 1}, .money_sizes = {{3}, 1}, \
    .percent_sizes = {{3}, 1}, .digits = 2, .money_digits = 2, .percent_digits = 2, .negative_pattern = 1

static const number_culture number_invariant = {
    NUMBER_ENGLISH, .currency = "\xc2\xa4", .infinity = "Infinity", .minus_infinity = "-Infinity"
};
static const number_culture number_english = {
    NUMBER_ENGLISH, .name = "en-US", .currency = "$", .infinity = "\xe2\x88\x9e", .minus_infinity = "-\xe2\x88\x9e",
    .percent_positive = 1, .percent_negative = 1
};

#ifdef _WIN32
static size_t clock_locale_text(const wchar_t *name, LCTYPE type, char *text, size_t capacity);

/* Names of .NET Framework that Windows does not know: 1 for zh-CHS, 2 for zh-CHT. */
static int clock_old_chinese(const wchar_t *name)
{
    return !name ? 0 : !_wcsicmp(name, L"zh-CHS") ? 1 : !_wcsicmp(name, L"zh-CHT") ? 2 : 0;
}
static const wchar_t *clock_windows_name(const wchar_t *name)
{
    static const wchar_t *const names[] = {L"zh-Hans", L"zh-Hant"};
    const int old = clock_old_chinese(name);
    return old ? names[old - 1] : name;
}

/* "3;2;0" is 3, 2 and then always 2; "3" is one group of 3. */
static void number_locale_sizes(const wchar_t *name, LCTYPE type, number_sizes *sizes)
{
    char text[32];
    const char *at = text;
    int last = -1;
    memset(sizes, 0, sizeof(*sizes));
    if (!clock_locale_text(name, type, text, sizeof(text)) || !*text) {
        sizes->size[sizes->count++] = 3;
        return;
    }
    while (*at && sizes->count < sizeof(sizes->size)) {
        if (*at >= '0' && *at <= '9') sizes->size[sizes->count++] = (uint8_t)(last = *at - '0');
        ++at;
    }
    if (last == 0 && sizes->count > 1) --sizes->count;
    else if (last && sizes->count < sizeof(sizes->size)) sizes->size[sizes->count++] = 0;
}

static int number_locale_load(const char *name, number_culture *culture)
{
    static const struct { size_t offset; unsigned type; uint8_t size; } texts[] = {
        {offsetof(number_culture, negative), LOCALE_SNEGATIVESIGN, 16}, {offsetof(number_culture, positive), LOCALE_SPOSITIVESIGN, 16},
        {offsetof(number_culture, point), LOCALE_SDECIMAL, 16}, {offsetof(number_culture, group), LOCALE_STHOUSAND, 16},
        {offsetof(number_culture, money_point), LOCALE_SMONDECIMALSEP, 16}, {offsetof(number_culture, money_group), LOCALE_SMONTHOUSANDSEP, 16},
        {offsetof(number_culture, percent), 0x76 /* LOCALE_SPERCENT */, 16}, {offsetof(number_culture, per_mille), 0x77 /* LOCALE_SPERMILLE */, 16},
        {offsetof(number_culture, currency), LOCALE_SCURRENCY, 32}, {offsetof(number_culture, nan), 0x69 /* LOCALE_SNAN */, 96},
        {offsetof(number_culture, infinity), 0x6a /* LOCALE_SPOSINFINITY */, 32},
        {offsetof(number_culture, minus_infinity), 0x6b /* LOCALE_SNEGINFINITY */, 32}
    };
    static const struct { size_t offset; unsigned type; } numbers[] = {
        {offsetof(number_culture, digits), LOCALE_IDIGITS}, {offsetof(number_culture, money_digits), LOCALE_ICURRDIGITS},
        {offsetof(number_culture, negative_pattern), LOCALE_INEGNUMBER}, {offsetof(number_culture, money_positive), LOCALE_ICURRENCY},
        {offsetof(number_culture, money_negative), LOCALE_INEGCURR}, {offsetof(number_culture, percent_positive), 0x75 /* LOCALE_IPOSITIVEPERCENT */},
        {offsetof(number_culture, percent_negative), 0x74 /* LOCALE_INEGATIVEPERCENT */}
    };
    wchar_t wide[LOCALE_NAME_MAX_LENGTH];
    char text[32];
    size_t i;
    if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, LOCALE_NAME_MAX_LENGTH)) return 0;
    for (i = 0; i < sizeof(texts) / sizeof(*texts); ++i)
        if (!clock_locale_text(wide, texts[i].type, (char *)culture + texts[i].offset, texts[i].size) && texts[i].type != LOCALE_SPOSITIVESIGN) return 0;
    for (i = 0; i < sizeof(numbers) / sizeof(*numbers); ++i) {
        if (!clock_locale_text(wide, numbers[i].type, text, sizeof(text))) return 0;
        *(int *)((char *)culture + numbers[i].offset) = atoi(text);
    }
    if (!culture->positive[0]) strcpy(culture->positive, "+");
    number_locale_sizes(wide, LOCALE_SGROUPING, &culture->sizes);
    number_locale_sizes(wide, LOCALE_SMONGROUPING, &culture->money_sizes);
    culture->percent_sizes = culture->sizes;
    culture->percent_digits = culture->digits;
    strcpy(culture->percent_point, culture->point);
    strcpy(culture->percent_group, culture->group);
    return 1;
}
#endif

/* The numbers of a culture by name, NULL if they are unknown here. */
static const number_culture *number_named(xxemul_dotnet_bcl_host *h, const char *name)
{
    number_culture *culture;
    if (!*name) return &number_invariant;
    for (culture = h->number_cultures; culture; culture = culture->next) if (!strcmp(culture->name, name)) return culture;
#ifdef _WIN32
    if (strlen(name) >= sizeof(culture->name) || !(culture = calloc(1, sizeof(*culture)))) return NULL;
    if (!number_locale_load(name, culture)) {
        free(culture);
        return NULL;
    }
    strcpy(culture->name, name);
    culture->next = h->number_cultures;
    h->number_cultures = culture;
    return culture;
#else
    return strcmp(name, number_english.name) ? NULL : &number_english;
#endif
}

/* The culture of this computer. */
static const char *number_user_culture(xxemul_dotnet_bcl_host *h)
{
#ifdef _WIN32
    if (!h->user_culture[0]) {
        wchar_t wide[LOCALE_NAME_MAX_LENGTH];
        if (!GetUserDefaultLocaleName(wide, LOCALE_NAME_MAX_LENGTH) ||
            !WideCharToMultiByte(CP_UTF8, 0, wide, -1, h->user_culture, (int)sizeof(h->user_culture), NULL, NULL))
            strcpy(h->user_culture, number_english.name);
    }
    return h->user_culture;
#else
    (void)h;
    return number_english.name;
#endif
}

static const number_culture *number_of(xxemul_dotnet_bcl_host *h, const bcl_object *o);

static const number_culture *number_current(xxemul_dotnet_bcl_host *h)
{
    if (!h->number_current) {
        const number_culture *culture = NULL;
        if (h->current_culture) culture = number_of(h, lookup(h, h->culture_vm, h->current_culture));
        if (!culture) culture = number_named(h, number_user_culture(h));
        h->number_current = culture ? culture : &number_english;
    }
    return h->number_current;
}

/* Is a separator written between the digits of these places, counted from the point? */
static int number_boundary(const number_sizes *sizes, int right)
{
    int sum = 0;
    unsigned i = 0;
    while (i < sizes->count && sizes->size[i]) {
        sum += sizes->size[i];
        if (sum == right) return 1;
        if (sum > right) return 0;
        if (i + 1 == sizes->count) return (right - sum) % sizes->size[i] == 0;
        ++i;
    }
    return 0;
}

static int number_white_space(char ch);

/* A separator, sign or symbol at the start of the text. A usual space stands
 * for the fixed one. */
static size_t number_match(const char *text, size_t length, const char *mark)
{
    size_t at = 0;
    if (!*mark) return 0;
    while (*mark) {
        if (at < length && text[at] == ' ' && (uint8_t)mark[0] == 0xc2 && (uint8_t)mark[1] == 0xa0) {
            ++at;
            mark += 2;
        } else if (at < length && text[at] == *mark) {
            ++at;
            ++mark;
        } else return 0;
    }
    return at;
}

/* Rewrite a number as "-123.45", or as "-123.45e6" with keep_exponent. The
 * styles are NumberStyles without AllowHexSpecifier. Returns 0 for a wrong
 * format, -1 without memory. The caller frees the text. */
static int number_styled(const number_culture *c, const char *text, size_t length, unsigned styles, int keep_exponent, char **result, size_t *size)
{
    enum { SIGN = 1, PARENTHESES = 2, DIGITS = 4, POINT = 8, CURRENCY = 16 };
    const int money = (styles & 256u) != 0;
    const char *point = money ? c->money_point : c->point, *group = money ? c->money_group : c->group;
    unsigned state = 0;
    size_t at = 0, used, digits = 0, scale = 0, out = 0, capacity;
    int negative = 0, exponent = 0;
    char *buffer = malloc(length + 1);
    *result = NULL;
    if (!buffer) return -1;
    while (at < length) {
        if (number_white_space(text[at]) && (styles & 1u) && (!(state & SIGN) || (state & CURRENCY) || c->negative_pattern == 2)) ++at;
        else if ((styles & 4u) && !(state & SIGN) && (used = number_match(text + at, length - at, c->positive)) != 0) {
            state |= SIGN;
            at += used;
        } else if ((styles & 4u) && !(state & SIGN) && (used = number_match(text + at, length - at, c->negative)) != 0) {
            state |= SIGN;
            negative = 1;
            at += used;
        } else if (text[at] == '(' && (styles & 16u) && !(state & SIGN)) {
            state |= SIGN | PARENTHESES;
            negative = 1;
            ++at;
        } else if (money && !(state & CURRENCY) && (used = number_match(text + at, length - at, c->currency)) != 0) {
            state |= CURRENCY;
            at += used;
        } else break;
    }
    while (at < length) {
        if (text[at] >= '0' && text[at] <= '9') {
            state |= DIGITS;
            buffer[digits++] = text[at++];
            if (state & POINT) ++scale;
        } else if ((styles & 32u) && !(state & POINT) && ((used = number_match(text + at, length - at, point)) != 0 ||
                                                         (money && (used = number_match(text + at, length - at, c->point)) != 0))) {
            state |= POINT;
            at += used;
        } else if ((styles & 64u) && (state & DIGITS) && !(state & POINT) && ((used = number_match(text + at, length - at, group)) != 0 ||
                                                         (money && (used = number_match(text + at, length - at, c->group)) != 0))) at += used;
        else break;
    }
    if (!(state & DIGITS)) goto wrong;
    if (at < length && (text[at] == 'e' || text[at] == 'E') && (styles & 128u)) {
        size_t next = at + 1;
        int down = 0;
        if ((used = number_match(text + next, length - next, c->positive)) != 0) next += used;
        else if ((used = number_match(text + next, length - next, c->negative)) != 0) {
            next += used;
            down = 1;
        }
        if (next < length && text[next] >= '0' && text[next] <= '9') {
            for (; next < length && text[next] >= '0' && text[next] <= '9'; ++next)
                if (exponent < 10000) exponent = exponent * 10 + text[next] - '0';
            if (down) exponent = -exponent;
            at = next;
        }
    }
    while (at < length) {
        if (number_white_space(text[at]) && (styles & 2u)) ++at;
        else if ((styles & 8u) && !(state & SIGN) && (used = number_match(text + at, length - at, c->positive)) != 0) {
            state |= SIGN;
            at += used;
        } else if ((styles & 8u) && !(state & SIGN) && (used = number_match(text + at, length - at, c->negative)) != 0) {
            state |= SIGN;
            negative = 1;
            at += used;
        } else if (text[at] == ')' && (state & PARENTHESES)) {
            state &= ~(unsigned)PARENTHESES;
            ++at;
        } else if (money && !(state & CURRENCY) && (used = number_match(text + at, length - at, c->currency)) != 0) {
            state |= CURRENCY;
            at += used;
        } else break;
    }
    while (at < length && !text[at]) ++at;
    if (at != length || (state & PARENTHESES)) goto wrong;
    /* No type holds 1e400, and 1e-400 is zero in all of them. */
    if (exponent > 400) exponent = 400;
    if (exponent < -400) exponent = -400;
    capacity = digits + 1000;
    *result = malloc(capacity);
    if (!*result) {
        free(buffer);
        return -1;
    }
    if (negative) (*result)[out++] = '-';
    if (keep_exponent) {
        memcpy(*result + out, buffer, digits - scale);
        out += digits - scale;
        if (digits == scale) (*result)[out++] = '0';
        if (scale) (*result)[out++] = '.';
        memcpy(*result + out, buffer + digits - scale, scale);
        out += scale;
        out += (size_t)snprintf(*result + out, capacity - out, "e%d", exponent);
    } else {
        /* The point stands after this many digits. */
        const ptrdiff_t whole = (ptrdiff_t)digits - (ptrdiff_t)scale + exponent;
        ptrdiff_t i;
        if (whole <= 0) (*result)[out++] = '0';
        for (i = whole < 0 ? whole : 0; i < (ptrdiff_t)digits || i < whole; ++i) {
            if (i == whole) (*result)[out++] = '.';
            (*result)[out++] = i >= 0 && i < (ptrdiff_t)digits ? buffer[i] : '0';
        }
        if ((state & POINT) && i == whole) (*result)[out++] = '.';
    }
    (*result)[out] = 0;
    *size = out;
    free(buffer);
    return 1;
wrong:
    free(buffer);
    return 0;
}
