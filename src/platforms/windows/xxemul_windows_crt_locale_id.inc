enum {
    WIN_LOCALE_C = 0,
    WIN_LOCALE_EN_US = 1,
    WIN_LOCALE_UTF8 = 2,
    WIN_LOCALE_DE_DE = 3,
    WIN_LOCALE_DE_UTF8 = 4
};

static int win_crt_locale_utf8_id(uint8_t locale)
{
    return locale == WIN_LOCALE_UTF8 || locale == WIN_LOCALE_DE_UTF8;
}

static uint32_t win_crt_locale_page(uint8_t locale)
{
    return locale == WIN_LOCALE_C ? 0u : win_crt_locale_utf8_id(locale) ? 65001u : 1252u;
}
