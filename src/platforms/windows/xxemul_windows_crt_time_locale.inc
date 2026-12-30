static const char win_crt_time_days[] =
    ":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:Thu:Thursday:Fri:Friday:Sat:Saturday";
static const char win_crt_time_months[] =
    ":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:Jul:July"
    ":Aug:August:Sep:September:Oct:October:Nov:November:Dec:December";

static int win_crt_time_write_names(xxemul_windows *process, uint64_t address, const char *names,
                                    size_t count, uint8_t unit)
{
    uint8_t bytes[2u * sizeof(win_crt_time_months)];
    if (unit == 1u) return win_write(process, address, names, count);
    for (size_t i = 0u; i < count; ++i) win_put16(bytes + 2u * i, (uint8_t)names[i]);
    return win_write(process, address, bytes, 2u * count);
}

static xxemul_status win_crt_time_names(xxemul_windows *process, unsigned kind, uint8_t unit, uint64_t *result)
{
    const char *names = kind == 1u ? win_crt_time_days : kind == 2u ? win_crt_time_months : "C";
    const size_t count = strlen(names) + 1u;
    const uint64_t allocation = win_heap_alloc(process, count * unit);
    *result = 0u;
    if (!allocation) return win_crt_errno(process, 12u);
    if (!win_crt_time_write_names(process, allocation, names, count, unit)) {
        win_allocation_release(process, win_find_allocation(process, allocation));
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    *result = allocation;
    return XXEMUL_STATUS_OK;
}

static int win_crt_time_read_tm(xxemul_windows *process, uint64_t address, struct tm *calendar)
{
    int *const fields[] = {&calendar->tm_sec, &calendar->tm_min, &calendar->tm_hour, &calendar->tm_mday,
        &calendar->tm_mon, &calendar->tm_year, &calendar->tm_wday, &calendar->tm_yday, &calendar->tm_isdst};
    memset(calendar, 0, sizeof(*calendar));
    for (size_t i = 0u; i < sizeof(fields) / sizeof(*fields); ++i) {
        uint64_t value;
        if (!win_load(process, address + 4u * i, 4u, &value)) return 0;
        *fields[i] = (int32_t)value;
    }
    return 1;
}

static int win_crt_time_valid_format(const wchar_t *format, const struct tm *calendar)
{
    while (*format) {
        if (*format++ != L'%') continue;
        if (*format == L'#') ++format;
        const wchar_t code = *format++;
        if (!code || !wcschr(L"aAbBcCdDeFgGhHIjmMnprRStTuUVwWxXyYzZ%", code)) return 0;
        if (wcschr(L"bBchmDFx", code) && (calendar->tm_mon < 0 || calendar->tm_mon > 11)) return 0;
        if (wcschr(L"aAcuUwWVgG", code) && (calendar->tm_wday < 0 || calendar->tm_wday > 6)) return 0;
        if (wcschr(L"cdDeFx", code) && (calendar->tm_mday < 1 || calendar->tm_mday > 31)) return 0;
        if (wcschr(L"cCDFgGxyY", code) && (calendar->tm_year < -1900 || calendar->tm_year > 8099)) return 0;
        if (wcschr(L"cHIprRTX", code) && (calendar->tm_hour < 0 || calendar->tm_hour > 23)) return 0;
        if (wcschr(L"cMrRTX", code) && (calendar->tm_min < 0 || calendar->tm_min > 59)) return 0;
        if (wcschr(L"crSTX", code) && (calendar->tm_sec < 0 || calendar->tm_sec > 60)) return 0;
        if (wcschr(L"jUVWgG", code) && (calendar->tm_yday < 0 || calendar->tm_yday > 365)) return 0;
    }
    return 1;
}

static xxemul_status win_crt_time_format(xxemul_windows *process, const uint64_t *arg,
                                        uint8_t unit, uint64_t *result)
{
    wchar_t format[1024];
    struct tm calendar;
    *result = 0u;
    if (!arg[0] || !arg[1]) return win_crt_errno(process, 22u);
    if (!win_store(process, arg[0], unit, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!arg[2] || !arg[3]) return win_crt_errno(process, 22u);
    if (arg[1] > WIN_MAX_IO / sizeof(wchar_t)) return XXEMUL_STATUS_LIMIT_REACHED;
    for (size_t i = 0u;; ++i) {
        uint64_t character;
        if (i == sizeof(format) / sizeof(*format)) return XXEMUL_STATUS_LIMIT_REACHED;
        if (!win_load(process, arg[2] + i * unit, unit, &character)) return XXEMUL_STATUS_ADDRESS_FAULT;
        format[i] = (wchar_t)character;
        if (!character) break;
    }
    if (!win_crt_time_read_tm(process, arg[3], &calendar)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!win_crt_time_valid_format(format, &calendar)) return win_crt_errno(process, 22u);

    const size_t capacity = (size_t)arg[1];
    wchar_t *output = malloc(capacity * sizeof(*output));
    if (!output) return win_crt_errno(process, 12u);
    const size_t length = wcsftime(output, capacity, format, &calendar);
    xxemul_status status = XXEMUL_STATUS_OK;
    if (length) {
        for (size_t i = 0u; i <= length; ++i) {
            if (!win_store(process, arg[0] + i * unit, unit, (uint16_t)output[i])) {
                status = XXEMUL_STATUS_ADDRESS_FAULT;
                break;
            }
        }
        if (status == XXEMUL_STATUS_OK) *result = length;
    } else if (*format) status = win_crt_errno(process, 34u);
    free(output);
    return status;
}
