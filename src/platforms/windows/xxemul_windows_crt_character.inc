/* Character classes and single multibyte characters of the C library. */

static int win_crt_character(const xxemul_windows *process, const char *name, uint64_t argument, uint64_t *result)
{
    static const struct { const char *name; uint16_t mask; } classes[] = {
        {"isalpha", 0x103u}, {"isdigit", 4u}, {"isspace", 8u}, {"isalnum", 0x107u}, {"iscntrl", 0x20u}, {"ispunct", 0x10u},
        {"isupper", 1u}, {"islower", 2u}, {"isxdigit", 0x80u}, {"isprint", 0x157u}, {"isgraph", 0x117u}, {"isblank", 0x40u}
    };
    const int32_t character = (int32_t)argument;
    const uint8_t locale = process->crt_locale_cats[WIN_CRT_LC_CTYPE];
    const uint16_t flags = win_crt_ctype_flags(character, locale);
    const int upper = !strcmp(name, "toupper");
    if (upper || !strcmp(name, "tolower")) {
        int32_t value = character;
        if (character >= 0 && character <= 255 && !(flags & 0x10u) && (flags & (upper ? 2u : 1u))) {
            const int32_t distance = character < 0x80 || character >= 0xc0 ? 32 : 16;
            value = upper ? character - distance : character + distance;
            if (character == 0xff) value = 0x9f;
            else if (character == 0x9f) value = 0xff;
            else if (character == 0xdf || character == 0x83) value = character;
        }
        *result = (uint32_t)value;
        return 1;
    }
    for (size_t i = 0u; i < sizeof(classes) / sizeof(*classes); ++i) {
        if (strcmp(name, classes[i].name)) continue;
        *result = character == '\t' && classes[i].mask == 0x40u ? 0x40u : flags & classes[i].mask;
        return 1;
    }
    return 0;
}

/* mbtowc, or with restart mbrtowc and mbrlen. */
static xxemul_status win_crt_multibyte(xxemul_windows *process, uint64_t destination, uint64_t source, uint64_t count,
                                       int restart, uint64_t locale_ptr, uint64_t *result)
{
    uint8_t locale = process->crt_locale_cats[WIN_CRT_LC_CTYPE];
    uint8_t bytes[4] = {0};
    uint32_t scalar;
    size_t length = 1u;
    uint64_t ch;
    *result = 0u;
    if (win_word_size(process->emulator) == 4u) count = (uint32_t)count;
    if (source && !count && restart && destination && !win_store(process, destination, 2u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!source || !count) return XXEMUL_STATUS_OK;
    if (locale_ptr) {
        const uint64_t offset = 2u * win_word_size(process->emulator);
        const win_allocation *entry = win_find_allocation(process, locale_ptr);
        if (!entry || entry->size != offset + 1u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!win_load(process, locale_ptr + offset, 1u, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        locale = (uint8_t)ch;
    }
    if (!win_load(process, source, 1u, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
    bytes[0] = (uint8_t)ch;
    scalar = bytes[0];
    if (scalar >= 0x80u && win_crt_locale_utf8_id(locale)) {
        size_t have = 1u, want = scalar >= 0xf0u ? 4u : scalar >= 0xe0u ? 3u : 2u;
        for (; have < want && have < count; ++have) {
            if (!win_load(process, source + have, 1u, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            bytes[have] = (uint8_t)ch;
            if ((ch & 0xc0u) != 0x80u) break;
        }
        if (!win_utf8_scalar(bytes, have, &scalar, &length)) {
            /* A restarted call would have to keep the first part of the character. */
            if (restart && have == count && scalar >= 0xc2u && scalar <= 0xf4u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (restart && destination && !win_store(process, destination, 2u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            *result = restart ? win_crt_size_max(process) : UINT32_MAX;
            return win_crt_errno(process, 42u);
        }
        if (scalar > 0xffffu) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else if (locale && !win_crt_locale_utf8_id(locale)) {
        scalar = win_reg_ansi((uint8_t)scalar);
    }
    if (destination && !win_store(process, destination, 2u, scalar)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = scalar ? length : 0u;
    return XXEMUL_STATUS_OK;
}

/* wctomb, or with restart wcrtomb. */
static xxemul_status win_crt_wide_character(xxemul_windows *process, uint64_t destination, uint16_t unit, int restart, uint64_t *result)
{
    const uint8_t locale = process->crt_locale_cats[WIN_CRT_LC_CTYPE];
    uint8_t bytes[3];
    size_t length = 1u;
    const uint64_t failure = restart ? win_crt_size_max(process) : UINT32_MAX;
    *result = restart ? 1u : 0u;
    if (!destination) return XXEMUL_STATUS_OK;
    bytes[0] = (uint8_t)unit;
    if (!locale ? unit > 0xffu : win_crt_locale_utf8_id(locale) && unit >= 0xd800u && unit <= 0xdfffu) {
        *result = failure;
        if (!locale && !restart && !win_store(process, destination, 1u, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_crt_errno(process, 42u);
    }
    if (win_crt_locale_utf8_id(locale) && unit >= 0x80u) {
        length = unit < 0x800u ? 2u : 3u;
        bytes[0] = (uint8_t)(length == 2u ? 0xc0u | (unit >> 6u) : 0xe0u | (unit >> 12u));
        bytes[1] = (uint8_t)(0x80u | ((length == 2u ? unit : unit >> 6u) & 0x3fu));
        bytes[2] = (uint8_t)(0x80u | (unit & 0x3fu));
    } else if (locale && !win_crt_locale_utf8_id(locale)) {
        int substituted = 0;
        bytes[0] = win_cp1252_byte(unit, '?', &substituted);
        if (substituted && !((unit >= 0x80u && unit < 0xa0u) || (unit >= 0x2e80u && unit < 0xfb00u) || unit == 0xfffdu))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* Windows may have a similar letter for it. */
        if (substituted) {
            *result = failure;
            return win_store(process, destination, 1u, '?') ? win_crt_errno(process, 42u) : XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    *result = length;
    return win_write(process, destination, bytes, length) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}
