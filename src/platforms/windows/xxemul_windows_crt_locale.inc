/* The portable Win32 guest exposes the C locale and its deterministic en-US system locale. */
enum {
    WIN_CRT_LC_ALL, WIN_CRT_LC_COLLATE, WIN_CRT_LC_CTYPE, WIN_CRT_LC_MONETARY, WIN_CRT_LC_NUMERIC, WIN_CRT_LC_TIME,
    WIN_CRT_LC_COUNT
};
#define WIN_CRT_LC_MASK ((1u << WIN_CRT_LC_COUNT) - 2u)

static const char win_crt_locale_en_us[] = "English_United States.1252";
static const char *const win_crt_locale_categories[] = {
    NULL, "LC_COLLATE", "LC_CTYPE", "LC_MONETARY", "LC_NUMERIC", "LC_TIME"
};

static int win_crt_locale_name(const char *text)
{
    if (strcmp(text, "C") == 0) return 0;
    if (!text[0] || win_equal(text, win_crt_locale_en_us) || win_equal(text, "English_United States") ||
        win_equal(text, "English") || win_equal(text, "en-US") || win_equal(text, ".1252")) return 1;
    return -1;
}

static int win_crt_locale_restore(char *text, uint8_t *mask)
{
    uint8_t seen = 0u, restore = 0u;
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
        if (locale) restore |= (uint8_t)bit;
        field = next;
    }
    if (seen != WIN_CRT_LC_MASK) return 0;
    *mask = restore;
    return 1;
}

static int win_crt_locale_conventions(xxemul_windows *process, uint8_t mask)
{
    static const char strings[] = ",\0\3\0USD \0$\0-";
    static const uint8_t us_money[] = {2u, 2u, 1u, 0u, 1u, 0u, 3u, 0u};
    static const uint8_t c_money[] = {255u, 255u, 255u, 255u, 255u, 255u, 255u, 255u};
    const uint64_t base = process->runtime_base, block = base + WIN_CRT_LOCALE_OFFSET, data = block + 0x300u;
    const uint64_t dot = base + 0xbb00u, empty = base + 0xbb02u;
    const int numeric = !!(mask & (1u << WIN_CRT_LC_NUMERIC));
    const int monetary = !!(mask & (1u << WIN_CRT_LC_MONETARY));
    const uint8_t width = win_word_size(process->emulator);
    uint64_t items[] = {dot, empty, empty, empty, empty, empty, empty, empty, empty, empty};
    if (numeric) {
        items[1] = data;
        items[2] = data + 2u;
    }
    if (monetary) {
        items[3] = data + 4u;
        items[4] = data + 9u;
        items[5] = dot;
        items[6] = data;
        items[7] = data + 2u;
        items[9] = data + 11u;
    }
    if (!win_write(process, data, strings, sizeof(strings))) return 0;
    for (unsigned index = 0; index < sizeof(items) / sizeof(*items); ++index)
        if (!win_store(process, block + index * width, width, items[index])) return 0;
    return win_write(process, block + 10u * width, monetary ? us_money : c_money, sizeof(us_money));
}

static xxemul_status win_crt_setlocale(xxemul_windows *process, const uint64_t *args, uint64_t *result)
{
    const uint32_t category = (uint32_t)args[0];
    const uint64_t base = process->runtime_base, block = base + WIN_CRT_LOCALE_OFFSET;
    uint8_t mask = process->crt_locale_mask;
    *result = 0u;
    if (category >= WIN_CRT_LC_COUNT) return win_crt_errno(process, 22u);
    if (args[1]) {
        char text[1024];
        if (!win_guest_string(process, args[1], text, sizeof(text), 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (category == WIN_CRT_LC_ALL && strchr(text, '=')) {
            if (!win_crt_locale_restore(text, &mask)) return XXEMUL_STATUS_OK;
        } else {
            const int locale = win_crt_locale_name(text);
            if (locale < 0) return XXEMUL_STATUS_OK;
            const unsigned selection = category ? 1u << category : WIN_CRT_LC_MASK;
            mask = (uint8_t)(locale ? mask | selection : mask & ~selection);
        }
    }

    if ((mask ^ process->crt_locale_mask) & (1u << WIN_CRT_LC_CTYPE)) {
        uint8_t table[257u * 2u] = {0};
        const int native = !!(mask & (1u << WIN_CRT_LC_CTYPE));
        for (unsigned index = 0; index <= 255u; ++index) win_put16(table + (index + 1u) * 2u, win_crt_ctype_flags((int)index, native));
        if (!win_write(process, base + WIN_CRT_CTYPE_TABLE_OFFSET, table, sizeof(table))) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (((mask ^ process->crt_locale_mask) & ((1u << WIN_CRT_LC_MONETARY) | (1u << WIN_CRT_LC_NUMERIC))) &&
        !win_crt_locale_conventions(process, mask)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!category && mask && mask != WIN_CRT_LC_MASK) {
        char composite[256];
        size_t used = 0u;
        for (unsigned index = 1u; index < WIN_CRT_LC_COUNT; ++index) {
            const char *name = mask & (1u << index) ? win_crt_locale_en_us : "C";
            const int length = snprintf(composite + used, sizeof(composite) - used, "%s%s=%s", index == 1u ? "" : ";",
                                        win_crt_locale_categories[index], name);
            if (length < 0 || (size_t)length >= sizeof(composite) - used) return XXEMUL_STATUS_ADDRESS_FAULT;
            used += (size_t)length;
        }
        if (!win_write(process, block + 0x200u, composite, used + 1u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = block + 0x200u;
    } else if (mask & (category ? 1u << category : WIN_CRT_LC_MASK)) {
        if (!win_write(process, block + 0x100u, win_crt_locale_en_us, sizeof(win_crt_locale_en_us))) return XXEMUL_STATUS_ADDRESS_FAULT;
        *result = block + 0x100u;
    } else {
        *result = base + 0xbb03u;
    }
    process->crt_locale_mask = mask;
    return XXEMUL_STATUS_OK;
}
