static const unsigned win_calendar_month_start[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};

static unsigned win_calendar_first_day(unsigned year)
{
    const unsigned epoch = 1600u;
    unsigned previous = year - 1u;
    return (previous - epoch) * 365u
        + (previous / 4u - epoch / 4u) - (previous / 100u - epoch / 100u)
        + (previous / 400u - epoch / 400u);
}

static unsigned win_calendar_month_day(unsigned month, unsigned leap)
{
    return win_calendar_month_start[month - 1u] + (month > 2u ? leap : 0u);
}

static int win_calendar_to_filetime(unsigned year, unsigned month, unsigned day,
                                    unsigned hour, unsigned minute, unsigned second,
                                    unsigned millisecond, uint64_t *ticks)
{
    unsigned first_day, leap, month_day;
    uint64_t days;
    if (year < 1601u || year > 30827u || !month || month > 12u || !day ||
        hour > 23u || minute > 59u || second > 59u || millisecond > 999u) return 0;
    first_day = win_calendar_first_day(year);
    leap = win_calendar_first_day(year + 1u) - first_day - 365u;
    month_day = win_calendar_month_day(month, leap);
    if (day > win_calendar_month_day(month + 1u, leap) - month_day) return 0;
    days = first_day + month_day + day - 1u;
    *ticks = (((days * 24u + hour) * 60u + minute) * 60u + second) * UINT64_C(10000000)
        + (uint64_t)millisecond * 10000u;
    return 1;
}

static int win_filetime_to_calendar(uint64_t ticks, uint8_t bytes[16])
{
    unsigned low = 1601u, high = 30829u;
    unsigned days, day_of_year, leap, month = 1u, seconds;
    uint64_t milliseconds;
    if (ticks > INT64_MAX) return 0;
    milliseconds = ticks / 10000u;
    days = (unsigned)(milliseconds / 86400000u);
    while (high - low > 1u) {
        unsigned middle = low + (high - low) / 2u;
        if (win_calendar_first_day(middle) <= days) low = middle;
        else high = middle;
    }
    day_of_year = days - win_calendar_first_day(low);
    leap = win_calendar_first_day(low + 1u) - win_calendar_first_day(low) - 365u;
    while (month < 12u && day_of_year >= win_calendar_month_day(month + 1u, leap)) ++month;
    seconds = (unsigned)(milliseconds / 1000u % 86400u);
    win_put16(bytes, (uint16_t)low);
    win_put16(bytes + 2u, (uint16_t)month);
    win_put16(bytes + 4u, (uint16_t)((days + 1u) % 7u));
    win_put16(bytes + 6u, (uint16_t)(day_of_year - win_calendar_month_day(month, leap) + 1u));
    win_put16(bytes + 8u, (uint16_t)(seconds / 3600u));
    win_put16(bytes + 10u, (uint16_t)(seconds / 60u % 60u));
    win_put16(bytes + 12u, (uint16_t)(seconds % 60u));
    win_put16(bytes + 14u, (uint16_t)(milliseconds % 1000u));
    return 1;
}

static int win_current_filetime(xxemul_windows *process, uint64_t *ticks)
{
    if (process->analysis_profile.deterministic) {
        const int64_t epoch_delta = INT64_C(11644473600);
        const uint64_t base = (uint64_t)(process->analysis_profile.epoch_unix + epoch_delta) * UINT64_C(10000000);
        const uint64_t elapsed = process->tick_clock / 1000u * UINT64_C(10000); /* One millisecond per 1000 instructions. */
        if (elapsed > UINT64_MAX - base) return 0;
        *ticks = base + elapsed;
        return 1;
    }
#if defined(_WIN32)
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    *ticks = (uint64_t)now.dwLowDateTime | ((uint64_t)now.dwHighDateTime << 32u);
#else
    const int64_t epoch_delta = INT64_C(11644473600);
    struct timespec now;
    if (timespec_get(&now, TIME_UTC) != TIME_UTC || now.tv_sec < -epoch_delta ||
        now.tv_sec >= INT64_MAX / INT64_C(10000000) - epoch_delta) return 0;
    *ticks = (uint64_t)(now.tv_sec + epoch_delta) * UINT64_C(10000000) + (unsigned long)now.tv_nsec / 100u;
#endif
    return 1;
}
