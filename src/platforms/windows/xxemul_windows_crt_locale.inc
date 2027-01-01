/* The portable Win32 guest exposes the C locale and its deterministic en-US system locale. */
enum {
    WIN_CRT_LC_ALL, WIN_CRT_LC_COLLATE, WIN_CRT_LC_CTYPE, WIN_CRT_LC_MONETARY, WIN_CRT_LC_NUMERIC, WIN_CRT_LC_TIME,
    WIN_CRT_LC_COUNT
};
#define WIN_CRT_LC_MASK ((1u << WIN_CRT_LC_COUNT) - 2u)

static const char win_crt_locale_en_us[] = "English_United States.1252";
static const char win_crt_locale_utf8[] = "English_United States.utf8";
static const char win_crt_locale_de_de[] = "German_Germany.1252";
static const char win_crt_locale_de_utf8[] = "German_Germany.utf8";
static const char *const win_crt_locale_categories[] = {
    NULL, "LC_COLLATE", "LC_CTYPE", "LC_MONETARY", "LC_NUMERIC", "LC_TIME"
};

static const char *win_crt_locale_string(uint8_t id)
{
    switch (id) {
        case WIN_LOCALE_EN_US: return win_crt_locale_en_us;
        case WIN_LOCALE_UTF8: return win_crt_locale_utf8;
        case WIN_LOCALE_DE_DE: return win_crt_locale_de_de;
        case WIN_LOCALE_DE_UTF8: return win_crt_locale_de_utf8;
        default: return "C";
    }
}

static int win_crt_locale_name(const char *text)
{
    if (strcmp(text, "C") == 0) return WIN_LOCALE_C;
    if (!text[0] || win_equal(text, win_crt_locale_en_us) || win_equal(text, "English_United States") ||
        win_equal(text, "English") || win_equal(text, "en-US") || win_equal(text, "en_US") || win_equal(text, ".1252"))
        return WIN_LOCALE_EN_US;
    if (win_equal(text, ".UTF8") || win_equal(text, ".utf-8") || win_equal(text, ".65001") ||
        win_equal(text, "C.UTF8") || win_equal(text, "C.utf-8") ||
        win_equal(text, "en-US.UTF8") || win_equal(text, "en-US.utf-8") ||
        win_equal(text, win_crt_locale_utf8) || win_equal(text, "English_United States.65001"))
        return WIN_LOCALE_UTF8;
    if (win_equal(text, "German") || win_equal(text, "German_Germany") || win_equal(text, win_crt_locale_de_de) ||
        win_equal(text, "de-DE") || win_equal(text, "de_DE") || win_equal(text, "de"))
        return WIN_LOCALE_DE_DE;
    if (win_equal(text, win_crt_locale_de_utf8) || win_equal(text, "German_Germany.UTF8") ||
        win_equal(text, "German_Germany.65001") || win_equal(text, "de-DE.UTF8") || win_equal(text, "de-DE.utf-8"))
        return WIN_LOCALE_DE_UTF8;
    return -1;
}

static int win_crt_locale_restore(char *text, uint8_t *cats)
{
    uint8_t seen = 0u;
    uint8_t next_cats[WIN_CRT_LC_COUNT] = {0};
    for (char *field = text; field; ) {
        char *next = strchr(field, ';');
        if (next) *next++ = '\0';
        char *name = strchr(field, '=');
        if (!name) return 0;
        *name++ = '\0';
        unsigned category;
        for (category = 1u; category < WIN_CRT_LC_COUNT; ++category)
            if (strcmp(field, win_crt_locale_categories[category]) == 0) break;
        const unsigned bit = 1u << category;
        const int locale = win_crt_locale_name(name);
        if (category == WIN_CRT_LC_COUNT || (seen & bit) || locale < 0) return 0;
        seen |= (uint8_t)bit;
        next_cats[category] = (uint8_t)locale;
        field = next;
    }
    if (seen != WIN_CRT_LC_MASK) return 0;
    memcpy(cats, next_cats, sizeof(next_cats));
    return 1;
}

static int win_crt_locale_write_lconv(xxemul_windows *process, uint64_t block, uint8_t numeric_id, uint8_t monetary_id)
{
    /* strings:
     * 0: ","   2: "\3"   4: "."   6: "USD "   11: "$"   13: "-"   15: "EUR "   20: "\x80" */
    static const char strings[] = ",\0\3\0.\0USD \0$\0-\0EUR \0\x80";
    static const uint8_t us_money[] = {2u, 2u, 1u, 0u, 1u, 0u, 3u, 0u};
    static const uint8_t de_money[] = {2u, 2u, 0u, 1u, 0u, 1u, 1u, 1u};
    static const uint8_t c_money[] = {255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u};
    const uint64_t base = process->runtime_base, data = block + 0x300u;
    const uint64_t dot = base + 0xbb00u, empty = base + 0xbb02u;
    const uint8_t width = win_word_size(process->emulator);
    const int num_de = numeric_id == WIN_LOCALE_DE_DE || numeric_id == WIN_LOCALE_DE_UTF8;
    const int num_en = numeric_id == WIN_LOCALE_EN_US || numeric_id == WIN_LOCALE_UTF8;
    const int mon_de = monetary_id == WIN_LOCALE_DE_DE || monetary_id == WIN_LOCALE_DE_UTF8;
    const int mon_en = monetary_id == WIN_LOCALE_EN_US || monetary_id == WIN_LOCALE_UTF8;
    uint64_t items[] = {dot, empty, empty, empty, empty, empty, empty, empty, empty, empty};
    if (num_de) {
        items[0] = data;       /* decimal_point = "," */
        items[1] = data + 4u;  /* thousands_sep = "." */
        items[2] = data + 2u;  /* grouping = "\3" */
    } else if (num_en) {
        items[1] = data;       /* thousands_sep = "," */
        items[2] = data + 2u;  /* grouping = "\3" */
    }
    if (mon_de) {
        items[3] = data + 15u; /* int_curr_symbol = "EUR " */
        items[4] = data + 20u; /* currency_symbol = "\x80" */
        items[5] = data;       /* mon_decimal_point = "," */
        items[6] = data + 4u;  /* mon_thousands_sep = "." */
        items[7] = data + 2u;  /* mon_grouping = "\3" */
        items[9] = data + 13u; /* negative_sign = "-" */
    } else if (mon_en) {
        items[3] = data + 6u;  /* int_curr_symbol = "USD " */
        items[4] = data + 11u; /* currency_symbol = "$" */
        items[5] = dot;
        items[6] = data;
        items[7] = data + 2u;
        items[9] = data + 13u;
    }
    if (!win_write(process, data, strings, sizeof(strings))) return 0;
    for (unsigned index = 0; index < sizeof(items) / sizeof(*items); ++index)
        if (!win_store(process, block + index * width, width, items[index])) return 0;
    return win_write(process, block + 10u * width, mon_de ? de_money : mon_en ? us_money : c_money, sizeof(us_money));
}

/* Makes this the locale of the running thread, with its tables in guest memory. */
static int win_crt_locale_apply(xxemul_windows *process, const uint8_t *cats)
{
    const uint64_t base = process->runtime_base;
    if (!memcmp(cats, process->crt_locale_cats, sizeof(process->crt_locale_cats))) return 1;
    if (cats[WIN_CRT_LC_CTYPE] != process->crt_locale_cats[WIN_CRT_LC_CTYPE]) {
        uint8_t table[257u * 2u] = {0};
        for (unsigned index = 0; index <= 255u; ++index) win_put16(table + (index + 1u) * 2u, win_crt_ctype_flags((int)index, cats[WIN_CRT_LC_CTYPE]));
        if (!win_write(process, base + WIN_CRT_CTYPE_TABLE_OFFSET, table, sizeof(table))) return 0;
    }
    if ((cats[WIN_CRT_LC_NUMERIC] != process->crt_locale_cats[WIN_CRT_LC_NUMERIC] ||
         cats[WIN_CRT_LC_MONETARY] != process->crt_locale_cats[WIN_CRT_LC_MONETARY]) &&
        !win_crt_locale_write_lconv(process, base + WIN_CRT_LOCALE_OFFSET, cats[WIN_CRT_LC_NUMERIC], cats[WIN_CRT_LC_MONETARY]))
        return 0;
    process->crt_locale_mask = 0u;
    for (unsigned i = 1u; i < WIN_CRT_LC_COUNT; ++i)
        if (cats[i]) process->crt_locale_mask |= (uint8_t)(1u << i);
    memcpy(process->crt_locale_cats, cats, sizeof(process->crt_locale_cats));
    return 1;
}

static xxemul_status win_crt_setlocale(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const uint32_t category = (uint32_t)args[0];
    const uint64_t base = process->runtime_base, block = base + WIN_CRT_LOCALE_OFFSET;
    uint8_t cats[WIN_CRT_LC_COUNT];
    memcpy(cats, process->crt_locale_cats, sizeof(cats));
    *result = 0u;
    if (category >= WIN_CRT_LC_COUNT) return win_crt_errno(process, 22u);
    if (args[1]) {
        char text[1024];
        if (!win_guest_string(process, args[1], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (category == WIN_CRT_LC_ALL && strchr(text, '=')) {
            if (!win_crt_locale_restore(text, cats)) return XXEMUL_STATUS_OK;
        } else {
            const int locale = win_crt_locale_name(text);
            if (locale < 0) return XXEMUL_STATUS_OK;
            if (category == WIN_CRT_LC_ALL) {
                for (unsigned i = 1u; i < WIN_CRT_LC_COUNT; ++i) cats[i] = (uint8_t)locale;
            } else {
                cats[category] = (uint8_t)locale;
            }
        }
    }

    if (!win_crt_locale_apply(process, cats)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!process->threads[process->thread_current].crt_own_locale) memcpy(process->crt_shared_locale, cats, sizeof(cats));
    int uniform = 1;
    for (unsigned i = 2u; i < WIN_CRT_LC_COUNT; ++i) {
        if (cats[i] != cats[1]) uniform = 0;
    }
    if (!category && !uniform) {
        char composite[256];
        size_t used = 0u;
        for (unsigned index = 1u; index < WIN_CRT_LC_COUNT; ++index) {
            const char *name = win_crt_locale_string(cats[index]);
            const int length = snprintf(composite + used, sizeof(composite) - used, "%s%s=%s", index == 1u ? "" : ";",
                                        win_crt_locale_categories[index], name);
            if (length < 0 || (size_t)length >= sizeof(composite) - used) return XXEMUL_STATUS_ADDRESS_FAULT;
            used += (size_t)length;
        }
        if (!win_write(process, block + 0x200u, composite, used + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = block + 0x200u;
    } else {
        const uint8_t chosen = category ? cats[category] : cats[1];
        const char *chosen_str = win_crt_locale_string(chosen);
        if (!chosen) {
            *result = base + 0xbb03u;
        } else {
            if (!win_write(process, block + 0x100u, chosen_str, strlen(chosen_str) + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = block + 0x100u;
        }
    }
    return XXEMUL_STATUS_OK;
}

/* The names are ASCII. The block keeps the narrow name and the wide result. */
static xxemul_status win_crt_wide_setlocale(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const uint64_t block = process->runtime_base + WIN_CRT_LOCALE_OFFSET;
    uint64_t narrow[2] = {args[0], 0u};
    char text[0x3f0];
    xxemul_status status;
    if (args[1]) {
        if (!win_guest_string(process, args[1], text, sizeof(text), 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
        narrow[1] = block + 0xc00u;
        if (!win_write(process, narrow[1], text, strlen(text) + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    status = win_crt_setlocale(process, narrow, result);
    if (status != XXEMUL_STATUS_OK || !*result) return status;
    if (!win_guest_string(process, *result, text, 0x1ffu, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0u; ; ++i) {
        if (!win_store(process, block + 0x800u + 2u * i, 2u, (uint8_t)text[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!text[i]) break;
    }
    *result = block + 0x800u;
    return XXEMUL_STATUS_OK;
}
