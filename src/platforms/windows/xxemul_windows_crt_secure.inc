/* SPDX-License-Identifier: MIT */

static xxemul_status win_secure_error(xxemul_windows *process, uint64_t destination, uint8_t unit,
                                     uint32_t error, uint64_t *result)
{
    if (destination && !win_store(process, destination, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = error;
    return win_crt_errno(process, error);
}

static uint64_t win_crt_size_max(const xxemul_windows *process)
{
    return win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
}

static xxemul_status win_secure_string(xxemul_windows *process, const uint64_t *arg, uint8_t unit,
                                      int append, int bounded, uint64_t *result)
{
    const uint64_t destination = arg[0], size = arg[1], source = arg[2];
    const uint64_t limit = bounded ? arg[3] : win_crt_size_max(process);
    uint64_t at = 0u, copied = 0u, ch;
    if (bounded && !limit && !destination && !size) return XXEMUL_STATUS_OK;
    if (!destination || !size) return win_secure_error(process, 0u, unit, 22u, result);
    if (!source && limit) return win_secure_error(process, destination, unit, 22u, result);
    if (append) {
        while (at < size && at < WIN_MAX_IO / unit) {
            if (!win_load(process, destination + at * unit, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!ch) break;
            ++at;
        }
        if (at == size) return win_secure_error(process, destination, unit, 22u, result);
    }
    while (at < size && at < WIN_MAX_IO / unit) {
        ch = 0u;
        if (copied < limit && !win_load(process, source + copied * unit, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!win_store(process, destination + at * unit, unit, ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!ch) return XXEMUL_STATUS_OK;
        ++copied;
        ++at;
    }
    if (at != size) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (bounded && limit == win_crt_size_max(process)) {
        *result = 80u; /* STRUNCATE leaves errno alone. */
        return win_store(process, destination + (size - 1u) * unit, unit, 0u) ?
            XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return win_secure_error(process, destination, unit, 34u, result);
}

static xxemul_status win_crt_token_scan(xxemul_windows *process, uint64_t *context, uint64_t delimiters,
                                       uint8_t unit, uint64_t *result)
{
    uint64_t cursor = *context, start = 0u;
    for (uint64_t i = 0u; i < WIN_MAX_IO / unit; ++i, cursor += unit) {
        uint64_t ch, separator, offset;
        if (!win_load(process, cursor, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!ch) break;
        for (offset = 0u; offset < WIN_MAX_IO; offset += unit) {
            if (!win_load(process, delimiters + offset, unit, &separator)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!separator || separator == ch) break;
        }
        if (offset >= WIN_MAX_IO) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!separator) {
            if (!start) start = cursor;
        } else if (start) {
            if (!win_store(process, cursor, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
            cursor += unit;
            break;
        }
    }
    *context = cursor;
    *result = start;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_secure_token(xxemul_windows *process, const char *module, const uint64_t *arg,
                                     uint8_t unit, uint64_t *result)
{
    const uint8_t word = win_word_size(process->emulator);
    uint64_t cursor = arg[0];
    if (arg[1] && arg[2] && !cursor && !win_load(process, arg[2], word, &cursor)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[1] || !arg[2] || !cursor) return win_crt_invalid_errno(process, module, 22u);
    xxemul_status status = win_crt_token_scan(process, &cursor, arg[1], unit, result);
    if (status == XXEMUL_STATUS_OK && !win_store(process, arg[2], word, cursor)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return status;
}

static xxemul_status win_secure_transform(xxemul_windows *process, const uint64_t *arg,
                                         const struct win_secure_export *entry, uint64_t *result)
{
    const uint64_t destination = arg[0], size = arg[1];
    const uint8_t unit = entry->unit;
    const int set = entry->kind == WIN_SEC_SET || entry->kind == WIN_SEC_NSET;
    const uint64_t count = entry->kind == WIN_SEC_NSET ? arg[3] : win_crt_size_max(process);
    uint64_t length = 0u, ch;
    if (!destination) return win_secure_error(process, 0u, unit, 22u, result);
    for (; length < size && length < WIN_MAX_IO / unit; ++length) {
        if (!win_load(process, destination + length * unit, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!ch) break;
        /* Reserve one unit for the terminator while replacing characters. */
        if (set && length + 1u < size && length < count &&
            !win_store(process, destination + length * unit, unit, arg[2])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (length == size) {
        /* Narrow and wide case mapping clear the first unit for a zero size.
         * The multibyte entry points reject that size before touching it. */
        const int reset = size || (entry->kind <= WIN_SEC_UPPER && entry->name[1] != 'm');
        return win_secure_error(process, reset ? destination : 0u, unit, 22u, result);
    }
    if (length == WIN_MAX_IO / unit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (set) return XXEMUL_STATUS_OK;
    for (uint64_t i = 0u; i < length; ++i) {
        const uint64_t address = destination + i * unit;
        if (!win_load(process, address, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        /* The Windows C locale maps the ASCII letters only. */
        if (entry->kind == WIN_SEC_LOWER && ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        if (entry->kind == WIN_SEC_UPPER && ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
        if (!win_store(process, address, unit, ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_secure_toa(xxemul_windows *process, const uint64_t *arg,
                                   const struct win_secure_export *entry, uint64_t *result)
{
    const int wide_value = entry->kind == WIN_SEC_TOA64 || entry->kind == WIN_SEC_UTOA64;
    const int signed_value = entry->kind == WIN_SEC_TOA || entry->kind == WIN_SEC_TOA64;
    const unsigned offset = wide_value && win_word_size(process->emulator) == 4u ? 1u : 0u;
    const uint64_t destination = arg[1u + offset], size = arg[2u + offset];
    const uint32_t radix = (uint32_t)arg[3u + offset];
    const uint8_t unit = entry->unit;
    uint64_t value = !wide_value ? (uint32_t)arg[0] : offset ? arg[0] | (arg[1] << 32u) : arg[0];
    const int negative = signed_value && radix == 10u &&
        (value >> (wide_value ? 63u : 31u)) != 0u;
    char reversed[65];
    unsigned length = 0u;
    if (!destination || !size) return win_secure_error(process, 0u, unit, 22u, result);
    if (size <= (negative ? 2u : 1u)) return win_secure_error(process, destination, unit, 34u, result);
    if (radix < 2u || radix > 36u) return win_secure_error(process, destination, unit, 22u, result);
    if (negative) value = wide_value ? 0u - value : (uint32_t)(0u - value);
    do {
        reversed[length++] = "0123456789abcdefghijklmnopqrstuvwxyz"[value % radix];
        value /= radix;
    } while (value);
    if (negative) reversed[length++] = '-';
    if (length >= size) {
        /* On overflow the native conversion leaves the digits it generated
         * before it could reverse them, with the first unit cleared. */
        uint64_t at = 0u;
        if (negative && !win_store(process, destination + at++ * unit, unit, '-')) return XXEMUL_STATUS_ADDRESS_FAULT;
        for (unsigned i = 0u; at < size; ++i, ++at)
            if (!win_store(process, destination + at * unit, unit, (uint8_t)reversed[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_secure_error(process, destination, unit, 34u, result);
    }
    for (unsigned i = 0u; i < length; ++i)
        if (!win_store(process, destination + i * unit, unit, (uint8_t)reversed[length - 1u - i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_store(process, destination + length * unit, unit, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status win_secure_memory(xxemul_windows *process, const uint64_t *arg, uint8_t unit,
                                      int clear, uint64_t *result)
{
    uint32_t error = 0u;
    if (!arg[3]) return XXEMUL_STATUS_OK;
    if (!arg[0] || !arg[2]) error = 22u;
    else if (arg[3] > arg[1]) error = 34u;
    if (error) {
        if (clear && arg[0]) {
            if (arg[1] > UINT64_MAX / unit) return XXEMUL_STATUS_ADDRESS_FAULT;
            xxemul_status status = win_crt_fill(process, arg[0], 0u, arg[1] * unit);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        return win_secure_error(process, 0u, unit, error, result);
    }
    if (arg[3] > UINT64_MAX / unit) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_crt_copy(process, arg[0], arg[2], arg[3] * unit);
}

static xxemul_status win_secure_makepath(xxemul_windows *process, const uint64_t *arg, uint8_t unit,
                                        int ucrt, uint64_t *result)
{
    const uint64_t destination = arg[0], size = arg[1];
    uint64_t at = 0u, ch;
    if (!destination || !size) return win_secure_error(process, 0u, unit, 22u, result);
    const uint64_t writable = ucrt ? size : size - 1u;
#define WIN_PATH_CHARACTER(value) do { \
    if (at == writable) return win_secure_error(process, destination, unit, 34u, result); \
    if (at >= WIN_MAX_IO / unit) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; \
    if (!win_store(process, destination + at++ * unit, unit, (value))) return XXEMUL_STATUS_ADDRESS_FAULT; \
} while (0)
    if (arg[2]) {
        if (!win_load(process, arg[2], unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (ch) {
            if (!ucrt && writable < 2u) return win_secure_error(process, destination, unit, 34u, result);
            WIN_PATH_CHARACTER(ch);
            WIN_PATH_CHARACTER(':');
        }
    }
    for (unsigned part = 3u; part <= 5u; ++part) {
        uint64_t source = arg[part], last = 0u;
        if (!source) continue;
        if (!win_load(process, source, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (part == 5u && ch && ch != '.') WIN_PATH_CHARACTER('.');
        while (ch) {
            WIN_PATH_CHARACTER(ch);
            last = ch;
            source += unit;
            if (!win_load(process, source, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (part == 3u && last && last != '/' && last != '\\') WIN_PATH_CHARACTER('\\');
    }
#undef WIN_PATH_CHARACTER
    if (at == size) return win_secure_error(process, destination, unit, 34u, result);
    return win_store(process, destination + at * unit, unit, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

static int win_secure_split_arguments(const uint64_t *arg)
{
    if (!arg[0]) return 0;
    for (unsigned part = 0u; part < 4u; ++part)
        if ((arg[1u + part * 2u] == 0u) != (arg[2u + part * 2u] == 0u)) return 0;
    return 1;
}

static xxemul_status win_secure_splitpath(xxemul_windows *process, const uint64_t *arg, uint8_t unit,
                                         int ucrt, uint64_t *result)
{
    uint32_t error = win_secure_split_arguments(arg) ? 0u : 22u;
    uint64_t start[4] = {0u, 0u, 0u, 0u}, size[4] = {0u, 0u, 0u, 0u};
    if (!error) {
        uint64_t length, ch, file, extension;
        xxemul_status status = win_crt_string_length(process, arg[0], unit, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        if (length >= 2u) {
            if (!win_load(process, arg[0] + unit, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (ch == ':') size[0] = 2u;
        }
        start[1] = file = size[0];
        extension = length;
        for (uint64_t i = file; i < length; ++i) {
            if (!win_load(process, arg[0] + i * unit, unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (ch == '/' || ch == '\\') {
                file = i + 1u;
                extension = length;
            } else if (ch == '.') extension = i;
        }
        size[1] = file - start[1];
        start[2] = file;
        size[2] = extension - file;
        start[3] = extension;
        size[3] = length - extension;
        for (unsigned part = 0u; part < 4u; ++part) {
            const uint64_t destination = arg[1u + part * 2u];
            if (!destination) continue;
            if (size[part] >= arg[2u + part * 2u]) {
                error = 34u;
                break;
            }
            status = win_crt_copy(process, destination, arg[0] + start[part] * unit, size[part] * unit);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!win_store(process, destination + size[part] * unit, unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    if (!error) return XXEMUL_STATUS_OK;
    for (unsigned part = 0u; part < 4u; ++part)
        if (arg[1u + part * 2u] && (ucrt || arg[2u + part * 2u]) &&
            !win_store(process, arg[1u + part * 2u], unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_secure_error(process, 0u, unit, error, result);
}

static int win_secure_time_in_range(int64_t seconds, int local, int time32, int ucrt)
{
    int64_t maximum;
    if (time32) {
        /* UCRT local conversions stop at the end of January 18 in UTC,
         * before applying the timezone. UTC conversion uses the full int. */
        maximum = local && ucrt ? INT64_C(2147471999) : INT32_MAX;
    } else if (ucrt) maximum = local ? INT64_C(32536799999) : INT64_C(32536850399);
    else maximum = local ? INT64_C(32535244799) : INT64_C(32535291599);
    return seconds >= (local ? 0 : -43200) && seconds <= maximum;
}

static int win_secure_calendar(struct tm *calendar, int64_t seconds, int local, int time32, int ucrt)
{
    if (!win_secure_time_in_range(seconds, local, time32, ucrt)) return 0;
    /* The 32-bit UTC conversion uses signed remainders for 1969-12-31. */
    if (seconds < 0 && time32) {
        memset(calendar, 0, sizeof(*calendar));
        calendar->tm_sec = (int)(seconds % 60);
        calendar->tm_min = (int)(seconds / 60 % 60);
        calendar->tm_hour = (int)(seconds / 3600);
        calendar->tm_mday = 1;
        calendar->tm_year = 70;
        calendar->tm_wday = 4;
        return 1;
    }
#if defined(_MSC_VER)
    return (local ? _localtime64_s(calendar, &seconds) : _gmtime64_s(calendar, &seconds)) == 0;
#else
    time_t instant = (time_t)seconds;
    if ((int64_t)instant != seconds) return 0;
    return (local ? localtime_r(&instant, calendar) : gmtime_r(&instant, calendar)) != NULL;
#endif
}

static xxemul_status win_secure_time(xxemul_windows *process, const uint64_t *arg,
                                    const struct win_secure_export *entry, int ucrt, uint64_t *result)
{
    const int text = entry->kind >= WIN_SEC_ASCTIME;
    const int local = entry->kind == WIN_SEC_LOCAL32 || entry->kind == WIN_SEC_LOCAL64 || text;
    const int time32 = entry->kind == WIN_SEC_LOCAL32 || entry->kind == WIN_SEC_GMT32 || entry->kind == WIN_SEC_CTIME32;
    const uint64_t destination = arg[0], source = arg[text ? 2u : 1u];
    const uint8_t unit = entry->unit;
    struct tm calendar = {0};
    int valid = 0;
    if (!destination || (text && !arg[1])) return win_secure_error(process, 0u, unit, 22u, result);
    if (text && arg[1] < 26u) return win_secure_error(process, destination, unit, 22u, result);
    if (source && entry->kind == WIN_SEC_ASCTIME) {
        uint64_t field;
        int fields[7];
        for (unsigned i = 0u; i < 7u; ++i) {
            if (!win_load(process, source + i * 4u, 4u, &field)) return XXEMUL_STATUS_ADDRESS_FAULT;
            fields[i] = (int32_t)field;
        }
        calendar.tm_sec = fields[0];
        calendar.tm_min = fields[1];
        calendar.tm_hour = fields[2];
        calendar.tm_mday = fields[3];
        calendar.tm_mon = fields[4];
        calendar.tm_year = fields[5];
        calendar.tm_wday = fields[6];
        valid = 1;
    } else if (source) {
        uint64_t bits;
        if (!win_load(process, source, time32 ? 4u : 8u, &bits)) return XXEMUL_STATUS_ADDRESS_FAULT;
        valid = win_secure_calendar(&calendar, time32 ? (int32_t)bits : (int64_t)bits, local, time32, ucrt);
    }
    if (!text) {
        if (valid) return win_crt_write_tm(process, destination, &calendar) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
        xxemul_status status = win_crt_fill(process, destination, 0xffu, 36u);
        return status == XXEMUL_STATUS_OK ? win_secure_error(process, 0u, unit, 22u, result) : status;
    }
    static const char *const days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static const int month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (!valid || (unsigned)calendar.tm_mon >= 12u || (unsigned)calendar.tm_wday >= 7u ||
        calendar.tm_year < 0 || (unsigned)calendar.tm_hour >= 24u ||
        (unsigned)calendar.tm_min >= 60u || (unsigned)calendar.tm_sec > (ucrt ? 60u : 59u) ||
        calendar.tm_mday < 1) return win_secure_error(process, destination, unit, 22u, result);
    const unsigned year = (unsigned)calendar.tm_year + 1900u;
    const int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (calendar.tm_mday > month_days[calendar.tm_mon] + (calendar.tm_mon == 1 && leap))
        return win_secure_error(process, destination, unit, 22u, result);
    char buffer[26];
    /* The native formatter writes four year characters. The first is the
     * thousands quotient plus '0', including for years beyond 9999. */
    if (snprintf(buffer, sizeof(buffer), ucrt ? "%s %s %2d %02d:%02d:%02d %c%03u\n" : "%s %s %02d %02d:%02d:%02d %c%03u\n",
                 days[calendar.tm_wday], months[calendar.tm_mon], calendar.tm_mday,
                 calendar.tm_hour, calendar.tm_min, calendar.tm_sec, (int)(uint8_t)('0' + year / 1000u), year % 1000u) != 25)
        return win_secure_error(process, destination, unit, 22u, result);
    if (unit == 1u) return win_write(process, destination, buffer, sizeof(buffer)) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
    for (unsigned i = 0u; i < sizeof(buffer); ++i)
        if (!win_store(process, destination + i * 2u, 2u, (uint8_t)buffer[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_crt_secure_dispatch(xxemul_windows *process, const struct win_secure_export *entry,
                                            int ucrt, const uint64_t *arg, uint64_t *result)
{
    switch (entry->kind) {
        case WIN_SEC_COPY: return win_secure_string(process, arg, entry->unit, 0, 0, result);
        case WIN_SEC_CAT: return win_secure_string(process, arg, entry->unit, 1, 0, result);
        case WIN_SEC_NCOPY: return win_secure_string(process, arg, entry->unit, 0, 1, result);
        case WIN_SEC_NCAT: return win_secure_string(process, arg, entry->unit, 1, 1, result);
        case WIN_SEC_LOWER:
        case WIN_SEC_UPPER:
        case WIN_SEC_SET:
        case WIN_SEC_NSET: return win_secure_transform(process, arg, entry, result);
        case WIN_SEC_TOA:
        case WIN_SEC_UTOA:
        case WIN_SEC_TOA64:
        case WIN_SEC_UTOA64: return win_secure_toa(process, arg, entry, result);
        case WIN_SEC_MOVE: return win_secure_memory(process, arg, entry->unit, 0, result);
        case WIN_SEC_WMEMCOPY: return win_secure_memory(process, arg, entry->unit, 1, result);
        case WIN_SEC_MAKEPATH: return win_secure_makepath(process, arg, entry->unit, ucrt, result);
        case WIN_SEC_SPLITPATH: return win_secure_splitpath(process, arg, entry->unit, ucrt, result);
        default: return win_secure_time(process, arg, entry, ucrt, result);
    }
}

static xxemul_status win_crt_secure_call(xxemul_windows *process, const win_api *api, const uint64_t *arg, uint64_t *result)
{
    const struct win_secure_export *entry = win_secure_export_of(api->name);
    const int ucrt = win_math_ucrt(api->module);
    if (entry->kind == WIN_SEC_TOKEN) return win_secure_token(process, api->module, arg, entry->unit, result);
    const int ntdll_path = win_equal(api->module, "ntdll.dll") && entry->kind == WIN_SEC_SPLITPATH;
    const xxemul_status status = win_crt_secure_dispatch(process, entry, ucrt || ntdll_path, arg, result);
    if (status == XXEMUL_STATUS_OK && (*result == 22u || *result == 34u) &&
        (entry->kind < WIN_SEC_SPLITPATH ||
         (entry->kind == WIN_SEC_SPLITPATH && !win_secure_split_arguments(arg)) ||
         (entry->kind <= WIN_SEC_LOCAL64 && (!arg[0] || !arg[1])) ||
         entry->kind == WIN_SEC_ASCTIME ||
         (entry->kind > WIN_SEC_LOCAL64 && (!arg[0] || arg[1] < 26u || !arg[2])))) {
        if (!ucrt && entry->kind >= WIN_SEC_CTIME32 && arg[0] && arg[2] && arg[1] < 26u) {
            const uint8_t width = entry->kind == WIN_SEC_CTIME32 ? 4u : 8u;
            uint64_t bits;
            if (win_load(process, arg[2], width, &bits) &&
                !win_secure_time_in_range(width == 4u ? (int32_t)bits : (int64_t)bits, 1, width == 4u, 0)) return status;
        }
        return win_crt_invalid_parameter(process, api->module);
    }
    return status;
}
