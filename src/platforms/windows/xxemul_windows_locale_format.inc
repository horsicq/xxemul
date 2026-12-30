/* Locale formatting uses code units rather than host wchar_t, locale or
 * floating point. Both ANSI and wide calls report sizes including NUL. */
enum { WIN_NLS_ENGLISH = 0x409, WIN_NLS_GERMAN = 0x407, WIN_NLS_INVARIANT = 0x7f, WIN_NLS_INPUT = 1024, WIN_NLS_OUTPUT = 4096 };

static uint32_t win_nls_lcid(uint32_t locale)
{
    if (locale == WIN_NLS_INVARIANT) return locale;
    if (locale == WIN_NLS_GERMAN || locale == 7u) return WIN_NLS_GERMAN;
    if (!locale || locale == 9u || locale == 0x400u || locale == 0x800u || locale == WIN_NLS_ENGLISH)
        return WIN_NLS_ENGLISH;
    return 0u;
}

static uint32_t win_nls_named(xxemul_windows *p, uint64_t address)
{
    if (!address) return WIN_NLS_ENGLISH;
    uint16_t name[86];
    static const uint16_t english[] = {'e','n','-','U','S',0}, neutral[] = {'e','n',0};
    static const uint16_t german[] = {'d','e','-','D','E',0}, german_neutral[] = {'d','e',0};
    static const uint16_t system[] = {'!','x','-','s','y','s','-','d','e','f','a','u','l','t','-','l','o','c','a','l','e',0};
    if (win_reg_name(p, address, 1, name, 86u, 0)) return 0u;
    if (!name[0]) return WIN_NLS_INVARIANT;
    if (win_reg_name_equal(name, german) || win_reg_name_equal(name, german_neutral)) return WIN_NLS_GERMAN;
    return win_reg_name_equal(name, english) || win_reg_name_equal(name, neutral) || win_reg_name_equal(name, system)
        ? WIN_NLS_ENGLISH : 0u;
}

static const win_locale_value *win_nls_value(uint32_t locale, uint32_t type)
{
    static const win_locale_value invariant[] = {
        {1, "007f", 0x7f, 1}, {2, "Invariant Language (Invariant Country)", 0, 0}, {3, "IVL", 0, 0},
        {4, "Invariant Language", 0, 0}, {5, "1", 1, 1}, {6, "Invariant Country", 0, 0},
        {7, "IVC", 0, 0}, {8, "Invariant Country", 0, 0}, {9, "007f", 0x7f, 1},
        {0x0d, "0", 0, 1}, {0x14, "\xa4", 0, 0}, {0x15, "XDR", 0, 0},
        {0x1f, "MM/dd/yyyy", 0, 0}, {0x20, "dddd, dd MMMM yyyy", 0, 0},
        {0x23, "1", 1, 1}, {0x25, "1", 1, 1}, {0x26, "1", 1, 1}, {0x27, "1", 1, 1},
        {0x59, "iv", 0, 0}, {0x5a, "IV", 0, 0}, {0x5c, "", 0, 0},
        {0x1001, "Invariant Language", 0, 0}, {0x1002, "Invariant Country", 0, 0},
        {0x1003, "HH:mm:ss", 0, 0}, {0x1006, "yyyy MMMM", 0, 0}
    };
    static const win_locale_value german[] = {
        {1, "0407", 0x407, 1}, {2, "German (Germany)", 0, 0}, {3, "DEU", 0, 0},
        {4, "German", 0, 0}, {6, "Germany", 0, 0}, {7, "DEU", 0, 0}, {8, "Germany", 0, 0},
        {9, "0407", 0x407, 1}, {0x0e, ",", 0, 0}, {0x0f, ".", 0, 0}, {0x10, "3;0", 0, 0},
        {0x14, "\x80", 0, 0}, {0x15, "EUR", 0, 0}, {0x16, ",", 0, 0}, {0x17, ".", 0, 0},
        {0x59, "de", 0, 0}, {0x5a, "DE", 0, 0}, {0x5c, "de-DE", 0, 0},
        {0x1001, "German", 0, 0}, {0x1002, "Germany", 0, 0}
    };
    if (locale == WIN_NLS_INVARIANT)
        for (size_t i = 0u; i < sizeof(invariant) / sizeof(*invariant); ++i)
            if (invariant[i].type == type) return invariant + i;
    if (locale == WIN_NLS_GERMAN)
        for (size_t i = 0u; i < sizeof(german) / sizeof(*german); ++i)
            if (german[i].type == type) return german + i;
    for (size_t i = 0u; i < sizeof(win_en_us) / sizeof(*win_en_us); ++i)
        if (win_en_us[i].type == type) return win_en_us + i;
    return NULL;
}

typedef struct win_nls_text {
    uint16_t chars[WIN_NLS_OUTPUT];
    size_t count;
} win_nls_text;

static void win_nls_put(win_nls_text *out, uint16_t c)
{
    if (out->count < WIN_NLS_OUTPUT) out->chars[out->count++] = c;
}

static void win_nls_append(win_nls_text *out, const uint16_t *value)
{
    while (*value) win_nls_put(out, *value++);
}

static void win_nls_ascii(win_nls_text *out, const char *value)
{
    while (*value) win_nls_put(out, (uint8_t)*value++);
}

static uint64_t win_nls_write(xxemul_windows *p, const win_nls_text *out, uint64_t address, int32_t capacity, int wide)
{
    if (capacity < 0 || (capacity && !address)) { p->last_error = 87u; return 0u; }
    if (out->count == WIN_NLS_OUTPUT || (capacity && (size_t)capacity <= out->count)) { p->last_error = 122u; return 0u; }
    if (capacity) {
        uint8_t width = wide ? 2u : 1u;
        for (size_t i = 0; i <= out->count; ++i) {
            uint16_t c = i == out->count ? 0u : out->chars[i];
            if (!win_store(p, address + width * i, width, wide ? c : win_reg_unansi(c))) {
                p->last_error = 998u;
                return 0u;
            }
        }
    }
    return out->count + 1u;
}

static uint32_t win_nls_calendar(xxemul_windows *p, uint32_t locale, const uint64_t *a, int wide, int date, win_nls_text *out)
{
    uint16_t pattern[WIN_NLS_INPUT];
    uint8_t st[16];
    uint64_t ticks;
    uint32_t flags = (uint32_t)a[1] & ~UINT32_C(0xc0000000);
    uint32_t style = flags & 0x8bu; /* short, long, year/month or month/day */
    if ((date && ((flags & ~0xffu) || (style & (style - 1u)) || (a[3] && style))) ||
        (!date && (flags & ~15u))) return 1004u;
    if (a[2]) {
        if (!win_read(p, a[2], st, sizeof(st))) return 998u;
    } else if (!win_current_filetime(p, &ticks) || !win_filetime_to_calendar(ticks, st)) return 87u;
    unsigned year = win_le16(st), month = win_le16(st + 2u), day = win_le16(st + 6u);
    unsigned hour = win_le16(st + 8u), minute = win_le16(st + 10u), second = win_le16(st + 12u);
    unsigned weekday = 0u;
    if (date) {
        if (!win_calendar_to_filetime(year, month, day, 0u, 0u, 0u, 0u, &ticks)) return 87u;
        weekday = (unsigned)(ticks / UINT64_C(864000000000) % 7u); /* Monday = 0 */
    } else if (hour >= 24u || minute >= 60u || second >= 60u) return 87u;
    if (a[3]) {
        if (win_reg_name(p, a[3], wide, pattern, WIN_NLS_INPUT, 0)) return 87u;
    } else {
        unsigned selector = !date ? 0x1003u : style == 2u ? 0x20u : style == 8u ? 0x1006u : 0x1fu;
        const char *format = date && style == 128u ? "MMMM d" : win_nls_value(locale, selector)->text;
        for (size_t i = 0u; ; ++i) if (!(pattern[i] = (uint8_t)format[i])) break;
    }
    int quoted = 0;
    size_t token_end = 0u;
    for (size_t i = 0; pattern[i]; ) {
        uint16_t sym = pattern[i++];
        if (sym == '\'') {
            if (pattern[i] == '\'') { win_nls_put(out, sym); ++i; }
            else quoted = !quoted;
            continue;
        }
        if (quoted || sym > 127u || !strchr(date ? "dMyg" : "hHmst", (int)sym)) {
            win_nls_put(out, sym);
            continue;
        }
        unsigned repeat = 1u;
        while (pattern[i] == sym) { ++i; ++repeat; }
        if (!date && ((sym == 'm' && (flags & 1u)) || (sym == 's' && (flags & 3u)) || (sym == 't' && (flags & 4u)))) {
            out->count = token_end;
            continue;
        }
        if (sym == 'd' && repeat >= 3u) win_nls_ascii(out, win_nls_value(locale, (repeat == 3u ? 0x31u : 0x2au) + weekday)->text);
        else if (sym == 'M' && repeat >= 3u) win_nls_ascii(out, win_nls_value(locale, (repeat == 3u ? 0x44u : 0x38u) + month - 1u)->text);
        else if (sym == 'g') win_nls_ascii(out, "A.D.");
        else if (sym == 't') {
            win_nls_put(out, hour < 12u ? 'A' : 'P');
            if (repeat > 1u) win_nls_put(out, 'M');
        } else {
            unsigned value = sym == 'd' ? day : sym == 'M' ? month : sym == 'y' ? (repeat <= 2u ? year % 100u : year) :
                             sym == 'm' ? minute : sym == 's' ? second : sym == 'h' && !(flags & 8u) ?
                             (hour + 11u) % 12u + 1u : hour;
            char digits[16];
            int padding = sym == 'y' && repeat >= 3u ? 4 : repeat >= 2u ? 2 : 1;
            snprintf(digits, sizeof(digits), "%0*u", padding, value);
            win_nls_ascii(out, digits);
        }
        token_end = out->count;
    }
    return 0u;
}

typedef struct win_nls_number {
    uint32_t decimals, leading, grouping, negative, positive;
    uint16_t point[8], separator[8], symbol[16];
} win_nls_number;

static int win_nls_number_options(xxemul_windows *p, uint64_t address, int wide, int currency, win_nls_number *option)
{
    uint8_t width = win_word_size(p->emulator);
    uint64_t ptr = address + (width == 8u ? 16u : 12u), decimal, group, symbol;
    uint8_t fields[12], order[8];
    if (!win_read(p, address, fields, sizeof(fields)) || !win_load(p, ptr, width, &decimal) ||
        !win_load(p, ptr + width, width, &group) || !win_read(p, ptr + 2u * width, order, currency ? 8u : 4u) ||
        win_reg_name(p, decimal, wide, option->point, 8u, 0) || win_reg_name(p, group, wide, option->separator, 8u, 0)) return 0;
    option->decimals = win_le32(fields);
    option->leading = win_le32(fields + 4u);
    option->grouping = win_le32(fields + 8u);
    option->negative = win_le32(order);
    if (currency) {
        option->positive = win_le32(order + 4u);
        if (!win_load(p, ptr + 2u * width + 8u, width, &symbol) || win_reg_name(p, symbol, wide, option->symbol, 16u, 0)) return 0;
    }
    return option->decimals <= 9u && option->leading <= 1u && option->negative <= (currency ? 15u : 4u) &&
           option->positive <= 3u && (!option->decimals || option->point[0]);
}

static uint32_t win_nls_decimal(xxemul_windows *p, uint32_t locale, const uint64_t *a, int wide, int currency, win_nls_text *out)
{
    static const char *const negative_number[] = {"(n)", "-n", "- n", "n-", "n -"};
    static const char *const positive_money[] = {"$n", "n$", "$ n", "n $"};
    static const char *const negative_money[] = {"($n)", "-$n", "$-n", "$n-", "(n$)", "-n$", "n-$", "n$-",
                                                "-n $", "-$ n", "n $-", "$ n-", "$ -n", "n- $", "($ n)", "(n $)"};
    win_nls_number option = {2u, 1u, 3u, currency ? 0u : 1u, 0u, {'.'}, {','}, {locale == WIN_NLS_INVARIANT ? 0xa4u : '$'}};
    if (((uint32_t)a[1] & ~UINT32_C(0xc0000000)) || (a[3] && (uint32_t)a[1])) return 1004u;
    if (a[3] && !win_nls_number_options(p, a[3], wide, currency, &option)) return 87u;
    uint16_t input[WIN_NLS_INPUT];
    if (win_reg_name(p, a[2], wide, input, WIN_NLS_INPUT, 0)) return 87u;
    /* Leave a carry digit in front so rounding 999.995 to two places can
     * grow the integer part before we insert separators. */
    uint8_t digits[WIN_NLS_INPUT + 12u] = {0};
    int negative = input[0] == '-';
    size_t used = 1u, point = 0u;
    for (size_t i = negative ? 1u : 0u; input[i]; ++i) {
        if (input[i] == '.' && !point) point = used;
        else if (input[i] >= '0' && input[i] <= '9') digits[used++] = (uint8_t)(input[i] - '0');
        else return 87u;
    }
    if (used == 1u) return 87u;
    if (!point) point = used;
    size_t end = point + option.decimals;
    if (digits[end] >= 5u) {
        for (size_t i = end; i > 0u; ) {
            if (++digits[--i] < 10u) break;
            digits[i] = 0u;
        }
    }
    size_t first = 0u;
    while (first < point && !digits[first]) ++first;
    if (first == point && (option.leading || !option.decimals)) --first;
    uint8_t grouping[WIN_NLS_INPUT + 1u] = {0};
    if (option.grouping) {
        char sizes[16];
        snprintf(sizes, sizeof(sizes), "%u", option.grouping);
        size_t pos = point, index = 0u;
        for (;;) {
            size_t group = (unsigned)(sizes[index] - '0');
            if (!group || pos <= first + group) break;
            pos -= group;
            grouping[pos] = 1u;
            if (sizes[index + 1u]) ++index;
        }
    }
    const char *pattern = currency ? (negative ? negative_money[option.negative] : positive_money[option.positive]) :
                          negative ? negative_number[option.negative] : "n";
    for (; *pattern; ++pattern) {
        if (*pattern == '$') win_nls_append(out, option.symbol);
        else if (*pattern != 'n') win_nls_put(out, (uint16_t)*pattern);
        else {
            for (size_t i = first; i < end; ++i) {
                if (i == point) win_nls_append(out, option.point);
                else if (i < point && grouping[i]) win_nls_append(out, option.separator);
                win_nls_put(out, (uint16_t)('0' + digits[i]));
            }
        }
    }
    return 0u;
}

static uint64_t win_nls_format(xxemul_windows *p, const char *name, const uint64_t *a)
{
    int extended = win_suffix(name, "Ex"), wide = extended || win_suffix(name, "W");
    uint32_t locale = extended ? win_nls_named(p, a[0]) : win_nls_lcid((uint32_t)a[0]);
    win_nls_text out;
    out.count = 0u;
    if (!locale) { p->last_error = 87u; return 0u; }
    if (win_equal(name, "LCIDToLocaleName")) {
        if ((uint32_t)a[3] & ~0x08000000u) { p->last_error = 1004u; return 0u; }
        win_nls_ascii(&out, locale == WIN_NLS_INVARIANT ? "" : (uint32_t)a[0] == 9u && a[3] ? "en" : "en-US");
        return win_nls_write(p, &out, a[1], (int32_t)a[2], 1);
    }
    int date = win_prefix(name, "GetDate");
    uint32_t error = date || win_prefix(name, "GetTime") ? win_nls_calendar(p, locale, a, wide, date, &out) :
                     win_nls_decimal(p, locale, a, wide, win_prefix(name, "GetCurrency"), &out);
    if (error) { p->last_error = error; return 0u; }
    return win_nls_write(p, &out, a[4], (int32_t)a[5], wide);
}
