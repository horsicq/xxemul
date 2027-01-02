/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

enum {
    BCL_BUILDER = 1, BCL_RANDOM, BCL_STOPWATCH, BCL_BIT_ARRAY, BCL_BIT_ARRAY_ENUMERATOR,
    BCL_STRING_READER, BCL_STRING_WRITER, BCL_FILE_WRITER
};

typedef struct bcl_random_state {
    int32_t values[56];
    unsigned next, partner;
} bcl_random_state;

typedef struct bcl_stopwatch_state {
    uint64_t start, elapsed;
    int running;
} bcl_stopwatch_state;

static const xxemul_dotnet_type clock_i8 = {.element_type = 0x0a, .name = "System.Int64", .supported = 1};
static const xxemul_dotnet_type clock_datetime = {.element_type = 0x11, .name = "System.DateTime", .supported = 1};
static const xxemul_dotnet_type clock_timespan = {.element_type = 0x11, .name = "System.TimeSpan", .supported = 1};
static const uint64_t datetime_tick_mask = (UINT64_C(1) << 62) - 1;
static const uint64_t datetime_second = UINT64_C(10000000);
static const uint64_t datetime_day = UINT64_C(864000000000);

static unsigned clock_unit_milliseconds(const char *unit)
{
    static const struct { const char *name; unsigned milliseconds; } units[] = {
        {"Days", 86400000}, {"Hours", 3600000}, {"Minutes", 60000}, {"Seconds", 1000}, {"Milliseconds", 1}
    };
    size_t i;
    for (i = 0; i < sizeof(units) / sizeof(*units); ++i)
        if (!strcmp(unit, units[i].name)) return units[i].milliseconds;
    return 0;
}

static int utility_wall_clock(struct timespec *now)
{
#ifdef _WIN32
    FILETIME stamp;
    uint64_t ticks;
    /* FILETIME is available with both the MSVC and MinGW time libraries. */
    GetSystemTimeAsFileTime(&stamp);
    ticks = ((uint64_t)stamp.dwHighDateTime << 32) | stamp.dwLowDateTime;
    if (ticks < UINT64_C(116444736000000000)) return 0;
    ticks -= UINT64_C(116444736000000000);
    now->tv_sec = (time_t)(ticks / datetime_second);
    now->tv_nsec = (long)(ticks % datetime_second * 100);
    return (uint64_t)now->tv_sec == ticks / datetime_second;
#elif defined(TIME_UTC)
    return timespec_get(now, TIME_UTC) != 0;
#else
    now->tv_sec = time(NULL);
    now->tv_nsec = 0;
    return now->tv_sec != (time_t)-1;
#endif
}

static int32_t random_subtract(int32_t left, int32_t right)
{
    uint32_t bits = (uint32_t)left - (uint32_t)right;
    int32_t difference;
    memcpy(&difference, &bits, sizeof(difference));
    return difference;
}

static void random_seed(bcl_random_state *state, int32_t seed)
{
    int32_t number = seed == INT32_MIN ? INT32_MAX : seed < 0 ? -seed : seed;
    int32_t mj = 161803398 - number, mk = 1;
    unsigned i, pass;
    state->values[55] = mj;
    for (i = 1; i < 55; ++i) {
        unsigned slot = 21 * i % 55;
        state->values[slot] = mk;
        mk = random_subtract(mj, mk);
        if (mk < 0) mk += INT32_MAX;
        mj = state->values[slot];
    }
    for (pass = 0; pass < 4; ++pass)
        for (i = 1; i < 56; ++i) {
            int32_t difference = random_subtract(state->values[i], state->values[1 + (i + 30) % 55]);
            state->values[i] = difference < 0 ? difference + INT32_MAX : difference;
        }
    state->next = 0;
    state->partner = 21;
}

static int32_t random_sample_int(bcl_random_state *state)
{
    int32_t sample;
    if (++state->next == 56) state->next = 1;
    if (++state->partner == 56) state->partner = 1;
    sample = random_subtract(state->values[state->next], state->values[state->partner]);
    if (sample == INT32_MAX) --sample;
    if (sample < 0) sample += INT32_MAX;
    state->values[state->next] = sample;
    return sample;
}

static double random_sample(bcl_random_state *state, int large)
{
    int32_t sample = random_sample_int(state);
    if (!large) return sample * (1.0 / INT32_MAX);
    if (random_sample_int(state) % 2 == 0) sample = -sample;
    return ((double)sample + (INT32_MAX - 1)) / (2.0 * INT32_MAX - 1.0);
}

static xxemul_status random_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                size_t count, xxemul_dotnet_value *out)
{
    bcl_random_state *state;
    int64_t lo = 0, hi = 0, number;
    if (!strcmp(m->name, ".ctor") && (count == 1 || (count == 2 && integer(a[1], &lo)))) {
        if (o->bytes) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count == 1) {
            struct timespec now = {0};
            uint32_t seed;
            int32_t signed_seed;
            (void)utility_wall_clock(&now);
            seed = (uint32_t)now.tv_sec * 1000u + (uint32_t)(now.tv_nsec / 1000000);
            memcpy(&signed_seed, &seed, sizeof(signed_seed));
            lo = signed_seed;
        }
        state = host_alloc(h, sizeof(*state));
        if (!state) return XXEMUL_STATUS_LIMIT_REACHED;
        o->bytes = (uint8_t *)state;
        o->capacity = sizeof(*state);
        random_seed(state, (int32_t)lo);
        return XXEMUL_STATUS_OK;
    }
    state = (bcl_random_state *)o->bytes;
    if (!state) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!strcmp(m->name, "Next") && count >= 1 && count <= 3) {
        if (count == 1) number = random_sample_int(state);
        else {
            if (count == 3 && !integer(a[1], &lo)) return XXEMUL_STATUS_DECODE_ERROR;
            if (!integer(a[count - 1], &hi)) return XXEMUL_STATUS_DECODE_ERROR;
            if (lo > hi) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            number = lo + (int64_t)(random_sample(state, hi - lo > INT32_MAX) * (double)(hi - lo));
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)number);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(m->name, "NextDouble") && count == 1) {
        double sample = random_sample(state, 0);
        *out = value(XXEMUL_DOTNET_VALUE_F, 0);
        memcpy(&out->bits, &sample, sizeof(sample));
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(m->name, "NextBytes") && count == 2) {
        size_t length, i;
        uint32_t array = (uint32_t)a[1].bits;
        if (!array) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (xxemul_dotnet_vm_array_length(vm, array, &length) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_DECODE_ERROR;
        for (i = 0; i < length; ++i) {
            xxemul_status status = xxemul_dotnet_vm_array_set(vm, array, i, value(XXEMUL_DOTNET_VALUE_I4, (uint8_t)random_sample_int(state)));
            if (status != XXEMUL_STATUS_OK) return status;
        }
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static uint64_t stopwatch_frequency(void)
{
#ifdef _WIN32
    LARGE_INTEGER frequency;
    if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0) return (uint64_t)frequency.QuadPart;
#endif
    return UINT64_C(1000000000);
}

static uint64_t stopwatch_host_stamp(void)
{
    struct timespec now = {0};
#ifdef _WIN32
    LARGE_INTEGER stamp;
    if (QueryPerformanceCounter(&stamp) && stamp.QuadPart >= 0) return (uint64_t)stamp.QuadPart;
#endif
#ifdef CLOCK_MONOTONIC
    if (clock_gettime(CLOCK_MONOTONIC, &now))
#endif
        (void)utility_wall_clock(&now);
    return (uint64_t)now.tv_sec * UINT64_C(1000000000) + (uint64_t)now.tv_nsec;
}

static uint64_t stopwatch_stamp(const xxemul_dotnet_bcl_host *h)
{
    uint64_t frequency = stopwatch_frequency();
    return stopwatch_host_stamp() + h->wait_milliseconds / 1000 * frequency +
           h->wait_milliseconds % 1000 * frequency / 1000;
}

static uint64_t stopwatch_delta(const xxemul_dotnet_bcl_host *h, uint64_t start)
{
    uint64_t stamp = stopwatch_stamp(h);
    return stamp >= start ? stamp - start : 0;
}

static uint64_t stopwatch_units(uint64_t elapsed, uint64_t units)
{
    uint64_t frequency = stopwatch_frequency(), whole = elapsed / frequency, remainder = elapsed % frequency;
    if (whole >= INT64_MAX / units) return INT64_MAX;
    return whole * units + remainder * units / frequency;
}

static xxemul_status clock_struct(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, uint64_t bits, xxemul_dotnet_value *out)
{
    xxemul_dotnet_value data = value(XXEMUL_DOTNET_VALUE_I8, bits);
    *out = xxemul_dotnet_vm_default_value(vm, type);
    return xxemul_dotnet_vm_struct_field(vm, type, out, &clock_i8, 0, 1, &data);
}

static xxemul_status stopwatch_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                   const xxemul_dotnet_method_info *m, size_t count, xxemul_dotnet_value *out)
{
    bcl_stopwatch_state *state;
    uint64_t elapsed;
    xxemul_status status;
    if (!count && !strcmp(m->name, "GetTimestamp")) {
        *out = value(XXEMUL_DOTNET_VALUE_I8, stopwatch_stamp(h));
        return XXEMUL_STATUS_OK;
    }
    if ((!count && !strcmp(m->name, "StartNew")) || (o && count == 1 && !strcmp(m->name, ".ctor"))) {
        if (!o) {
            status = new_host_object(h, vm, "System.Diagnostics.Stopwatch", BCL_UTILITY, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            o->channel = BCL_STOPWATCH;
        }
        if (o->bytes) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        o->bytes = host_alloc(h, sizeof(*state));
        if (!o->bytes) return XXEMUL_STATUS_LIMIT_REACHED;
        o->capacity = sizeof(*state);
        state = (bcl_stopwatch_state *)o->bytes;
        if (!count) {
            state->running = 1;
            state->start = stopwatch_stamp(h);
            *out = object_value(o->reference);
        }
        return XXEMUL_STATUS_OK;
    }
    if (!o || !o->bytes || count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    state = (bcl_stopwatch_state *)o->bytes;
    if (!strcmp(m->name, "Start") || !strcmp(m->name, "Restart")) {
        if (!state->running || !strcmp(m->name, "Restart")) {
            if (!strcmp(m->name, "Restart")) state->elapsed = 0;
            state->start = stopwatch_stamp(h);
            state->running = 1;
        }
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(m->name, "Stop") || !strcmp(m->name, "Reset")) {
        if (!strcmp(m->name, "Reset")) state->elapsed = 0;
        else if (state->running) state->elapsed += stopwatch_delta(h, state->start);
        state->running = 0;
        return XXEMUL_STATUS_OK;
    }
    elapsed = state->elapsed + (state->running ? stopwatch_delta(h, state->start) : 0);
    if (!strcmp(m->name, "get_IsRunning")) *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)state->running);
    else if (!strcmp(m->name, "get_ElapsedTicks")) *out = value(XXEMUL_DOTNET_VALUE_I8, elapsed);
    else if (!strcmp(m->name, "get_ElapsedMilliseconds")) *out = value(XXEMUL_DOTNET_VALUE_I8, stopwatch_units(elapsed, 1000));
    else if (!strcmp(m->name, "get_Elapsed")) return clock_struct(vm, &clock_timespan, stopwatch_units(elapsed, datetime_second), out);
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return XXEMUL_STATUS_OK;
}

static int datetime_leap(unsigned year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

static unsigned datetime_month_days(unsigned year, unsigned month)
{
    static const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return days[month - 1] + (unsigned)(month == 2 && datetime_leap(year));
}

static unsigned datetime_year_days(unsigned year)
{
    unsigned y = year - 1;
    return y * 365 + y / 4 - y / 100 + y / 400;
}

static void datetime_parts(uint64_t ticks, unsigned *year, unsigned *month, unsigned *day)
{
    unsigned date = (unsigned)(ticks / datetime_day);
    *year = date / 366 + 1;
    while (datetime_year_days(*year + 1) <= date) ++*year;
    date -= datetime_year_days(*year);
    *month = 1;
    while (date >= datetime_month_days(*year, *month)) {
        date -= datetime_month_days(*year, *month);
        ++*month;
    }
    *day = date + 1;
}

static xxemul_status datetime_now(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, int utc, int today, xxemul_dotnet_value *out)
{
    struct timespec now;
    struct tm parts;
    unsigned year, month, day, i;
    uint64_t ticks;
    if (!utility_wall_clock(&now)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    now.tv_nsec += (long)(h->wait_milliseconds % 1000) * 1000000;
    ticks = (uint64_t)now.tv_sec + h->wait_milliseconds / 1000 + (uint64_t)(now.tv_nsec / 1000000000);
    now.tv_sec = (time_t)ticks;
    if ((uint64_t)now.tv_sec != ticks) return XXEMUL_STATUS_LIMIT_REACHED;
    now.tv_nsec %= 1000000000;
#if defined(_WIN32) && defined(_MSC_VER)
    if ((utc ? gmtime_s(&parts, &now.tv_sec) : localtime_s(&parts, &now.tv_sec)) != 0) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#elif !defined(_WIN32) && defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 199506L
    if (!(utc ? gmtime_r(&now.tv_sec, &parts) : localtime_r(&now.tv_sec, &parts))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
#else
    {
        const struct tm *converted = utc ? gmtime(&now.tv_sec) : localtime(&now.tv_sec);
        if (!converted) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        parts = *converted;
    }
#endif
    if (parts.tm_year < -1899 || parts.tm_year > 8099) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    year = (unsigned)(parts.tm_year + 1900);
    month = (unsigned)parts.tm_mon + 1;
    day = datetime_year_days(year) + (unsigned)parts.tm_mday - 1;
    for (i = 1; i < month; ++i) day += datetime_month_days(year, i);
    ticks = day * datetime_day;
    if (!today) ticks += ((uint64_t)parts.tm_hour * 3600 + (uint64_t)parts.tm_min * 60 + (uint64_t)parts.tm_sec) *
                         datetime_second + (uint64_t)now.tv_nsec / 100;
    return clock_struct(vm, &clock_datetime, ticks | ((utc ? UINT64_C(1) : UINT64_C(2)) << 62), out);
}

static int datetime_date(int64_t year, int64_t month, int64_t day, uint64_t *ticks)
{
    unsigned days, i;
    if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1 ||
        (uint64_t)day > datetime_month_days((unsigned)year, (unsigned)month)) return 0;
    days = datetime_year_days((unsigned)year) + (unsigned)day - 1;
    for (i = 1; i < (unsigned)month; ++i) days += datetime_month_days((unsigned)year, i);
    *ticks = days * datetime_day;
    return 1;
}

static int datetime_time(int64_t hour, int64_t minute, int64_t second, uint64_t *ticks)
{
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return 0;
    *ticks = (uint64_t)((hour * 60 + minute) * 60 + second) * datetime_second;
    return 1;
}

static int clock_digits(const char *text, size_t count, unsigned *number)
{
    size_t i;
    *number = 0;
    for (i = 0; i < count; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        *number = *number * 10u + (unsigned)(text[i] - '0');
    }
    return 1;
}

static xxemul_status datetime_parse_exact(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                          const xxemul_dotnet_value *a, xxemul_dotnet_value *out)
{
    size_t length, format_length;
    const char *text = get_string(vm, a[0], &length), *format = get_string(vm, a[1], &format_length);
    unsigned year, month, day, hours = 0, minutes = 0, seconds = 0;
    char separator = ' ';
    size_t expected;
    uint64_t ticks, time_ticks;
    if (!text || !format) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    if (!bcl_invariant_provider(h, vm, a[2])) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (format_length == 10 && !memcmp(format, "yyyy-MM-dd", 10)) expected = 10;
    else if (format_length == 16 && !memcmp(format, "yyyy-MM-dd HH:mm", 16)) expected = 16;
    else if (format_length == 19 && !memcmp(format, "yyyy-MM-dd HH:mm:ss", 19)) expected = 19;
    else if (format_length == 1 && format[0] == 's') {
        expected = 19;
        separator = 'T';
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (length != expected || text[4] != '-' || text[7] != '-' || !clock_digits(text, 4, &year) ||
        !clock_digits(text + 5, 2, &month) || !clock_digits(text + 8, 2, &day) || !datetime_date(year, month, day, &ticks))
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "String was not recognized as a valid DateTime.", NULL);
    if ((expected > 10 && (text[10] != separator || text[13] != ':' || !clock_digits(text + 11, 2, &hours) ||
                           !clock_digits(text + 14, 2, &minutes))) ||
        (expected == 19 && (text[16] != ':' || !clock_digits(text + 17, 2, &seconds))) ||
        !datetime_time(hours, minutes, seconds, &time_ticks))
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "String was not recognized as a valid DateTime.", NULL);
    return clock_struct(vm, &clock_datetime, ticks + time_ticks, out);
}

/* The names and patterns of a culture. NULL is unknown. */
typedef struct clock_culture {
    const char *days[7], *short_days[7], *months[12], *genitive_months[12], *short_months[12];
    const char *period[2], *date_separator, *time_separator, *decimal, *era;
    const char *short_date, *long_date, *short_time, *long_time, *month_day, *year_month;
    char name[96]; /* Then the storage of a Windows locale. */
    char pool[8192];
} clock_culture;

#define CLOCK_ENGLISH_NAMES \
    .days = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"}, \
    .short_days = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"}, \
    .months = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", \
               "November", "December"}, \
    .genitive_months = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", \
                        "November", "December"}, \
    .short_months = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"}, \
    .period = {"AM", "PM"}, .date_separator = "/", .time_separator = ":", .decimal = "."

static const clock_culture clock_invariant = {
    CLOCK_ENGLISH_NAMES, .era = "A.D.",
    .short_date = "MM/dd/yyyy", .long_date = "dddd, dd MMMM yyyy", .short_time = "HH:mm", .long_time = "HH:mm:ss",
    .month_day = "MMMM dd", .year_month = "yyyy MMMM"
};

#ifdef _WIN32
static size_t clock_locale_text(const wchar_t *name, LCTYPE type, char *text, size_t capacity)
{
    wchar_t wide[128];
    int length;
    name = clock_windows_name(name);
    length = type & 0x80000000u ?
        GetCalendarInfoEx(name, CAL_GREGORIAN, NULL, type & 0x7fffffffu, wide, 128, NULL) :
        GetLocaleInfoEx(name, type, wide, 128);
    if (length <= 0) return 0;
    length = WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, (int)capacity, NULL, NULL);
    return length > 0 ? (size_t)length : 0;
}
#endif

/* The current culture has an empty name on Windows. Elsewhere it is unknown,
 * so only numeric fields and literal text can be written. */
static xxemul_status clock_culture_load(const char *name, clock_culture *culture)
{
#ifdef _WIN32
    static const struct { size_t offset; LCTYPE type; unsigned count; } fields[] = {
        {offsetof(clock_culture, days[1]), LOCALE_SDAYNAME1, 6}, {offsetof(clock_culture, days), LOCALE_SDAYNAME7, 1},
        {offsetof(clock_culture, short_days[1]), LOCALE_SABBREVDAYNAME1, 6},
        {offsetof(clock_culture, short_days), LOCALE_SABBREVDAYNAME7, 1},
        {offsetof(clock_culture, months), LOCALE_SMONTHNAME1, 12},
        {offsetof(clock_culture, genitive_months), LOCALE_SMONTHNAME1 | 0x10000000, 12},
        {offsetof(clock_culture, short_months), LOCALE_SABBREVMONTHNAME1, 12},
        {offsetof(clock_culture, period), LOCALE_S1159, 2}, {offsetof(clock_culture, date_separator), LOCALE_SDATE, 1},
        {offsetof(clock_culture, time_separator), LOCALE_STIME, 1}, {offsetof(clock_culture, decimal), LOCALE_SDECIMAL, 1},
        {offsetof(clock_culture, era), 0x80000000u | CAL_SERASTRING, 1},
        {offsetof(clock_culture, short_date), LOCALE_SSHORTDATE, 1}, {offsetof(clock_culture, long_date), LOCALE_SLONGDATE, 1},
        {offsetof(clock_culture, short_time), 0x79 /* LOCALE_SSHORTTIME */, 1},
        {offsetof(clock_culture, long_time), LOCALE_STIMEFORMAT, 1},
        {offsetof(clock_culture, month_day), 0x78 /* LOCALE_SMONTHDAY */, 1},
        {offsetof(clock_culture, year_month), LOCALE_SYEARMONTH, 1}
    };
    wchar_t wide[LOCALE_NAME_MAX_LENGTH];
    char calendar[16];
    size_t used = 0, i, size;
    unsigned j;
    memset(culture, 0, sizeof(*culture));
    if (*name && !MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, LOCALE_NAME_MAX_LENGTH)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    size = clock_locale_text(*name ? wide : NULL, LOCALE_ICALENDARTYPE, calendar, sizeof(calendar));
    if (!size || strcmp(calendar, "1")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION; /* Another calendar. */
    for (i = 0; i < sizeof(fields) / sizeof(*fields); ++i) for (j = 0; j < fields[i].count; ++j) {
        size = clock_locale_text(*name ? wide : NULL, fields[i].type + j, culture->pool + used, sizeof(culture->pool) - used);
        if (!size) continue;
        ((const char **)((char *)culture + fields[i].offset))[j] = culture->pool + used;
        used += size;
    }
#else
    (void)name;
    memset(culture, 0, sizeof(*culture));
#endif
    return XXEMUL_STATUS_OK;
}

/* The culture of a format provider. The host keeps the last one. */
static xxemul_status clock_provider(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider,
                                    const clock_culture **culture)
{
    const char *name = "";
    clock_culture *cache = h->clock_culture;
    xxemul_status status;
    if (!provider.bits && h->culture_vm == vm) provider = object_value(h->current_culture);
    if (provider.bits) {
        if (bcl_invariant_provider(h, vm, provider)) {
            *culture = &clock_invariant;
            return XXEMUL_STATUS_OK;
        }
        name = bcl_culture_name(h, vm, provider);
        if (!name) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "custom date format providers are unsupported");
    }
    if (!cache || strcmp(cache->name, name)) {
        if (!cache && !(cache = h->clock_culture = calloc(1, sizeof(*cache)))) return XXEMUL_STATUS_OUT_OF_MEMORY;
        status = clock_culture_load(name, cache);
        if (status != XXEMUL_STATUS_OK) {
            free(cache);
            h->clock_culture = NULL;
            return host_fail(h, status, "dates of the culture '%s' are unsupported", *name ? name : "current");
        }
        snprintf(cache->name, sizeof(cache->name), "%s", name);
    }
    *culture = cache;
    return XXEMUL_STATUS_OK;
}

/* The month name after or before a day number has the genitive form. */
static int datetime_genitive(const char *format, size_t length, size_t begin, size_t end)
{
    size_t at = begin, run;
    while (at && format[at - 1] != 'd') --at;
    if (at) {
        for (run = 0; at > run && format[at - run - 1] == 'd'; ++run) {}
        if (run <= 2) return 1;
    }
    for (at = end; at < length && format[at] != 'd'; ++at) {}
    for (run = 0; at + run < length && format[at + run] == 'd'; ++run) {}
    return run == 1 || run == 2;
}

static xxemul_status clock_zone_text(xxemul_dotnet_bcl_host *, uint64_t, size_t, custom_output *);
static xxemul_status clock_convert(xxemul_dotnet_bcl_host *, uint64_t, int, uint64_t *);
static xxemul_status clock_zone_call(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, const xxemul_dotnet_method_info *,
                                     const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *);

static xxemul_status datetime_custom(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint64_t data, const clock_culture *culture,
                                     const char *format, size_t length, char **text, size_t *written)
{
    char message[80] = "Input string was not in a correct format.";
    const uint64_t ticks = data & datetime_tick_mask;
    unsigned year, month, day, hour = (unsigned)(ticks / (datetime_second * 3600) % 24);
    custom_output out = {.host = h};
    size_t at = 0;
    datetime_parts(ticks, &year, &month, &day);
    while (at < length && out.status == XXEMUL_STATUS_OK) {
        char c = format[at++], buffer[32];
        size_t run = 1, begin = at - 1;
        unsigned field;
        int n;
        if (c == '%') {
            if (at == length || format[at] == '%') goto invalid;
            c = format[at++];
        } else if (strchr("yMdHhmstfFgz", c)) {
            while (at < length && format[at] == c) { ++at; ++run; }
        }
        if (c == '\'' || c == '"') {
            while (at < length && format[at] != c) {
                if (format[at] == '\\' && ++at == length) goto invalid;
                custom_append(&out, format + at++, 1);
            }
            if (at == length) {
                snprintf(message, sizeof(message), "Cannot find a matching quote character for the character '%c'.", c);
                goto invalid;
            }
            ++at;
            continue;
        }
        if (c == '\\') {
            if (at == length) goto invalid;
            custom_append(&out, format + at++, 1);
            continue;
        }
        if (((c == 'd' || c == 'M') && run >= 3) || c == 't' || c == 'g' || c == '/' || c == ':' || c == 'K') {
            const char *name;
            size_t size;
            if (c == 'd') name = (run == 3 ? culture->short_days : culture->days)[(ticks / datetime_day + 1) % 7];
            else if (c == 'M') name = (run == 3 ? culture->short_months :
                datetime_genitive(format, length, begin, at) ? culture->genitive_months : culture->months)[month - 1];
            else if (c == 't') name = culture->period[hour >= 12];
            else if (c == 'g') name = culture->era;
            else if (c == 'K' && data >> 62 >= 2) {
                out.status = clock_zone_text(h, data, 3, &out);
                continue;
            } else if (c == 'K') name = data >> 62 ? "Z" : "";
            else name = c == '/' ? culture->date_separator : culture->time_separator;
            if (!name) {
                out.status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                break;
            }
            size = strlen(name);
            if (c == 't' && run == 1 && size)
                for (size = 1; ((unsigned char)name[size] & 0xc0) == 0x80; ++size) {}
            custom_append(&out, name, size);
            continue;
        }
        if (c == 'y') {
            field = run <= 2 ? year % 100 : year;
            while (run > 4 && out.status == XXEMUL_STATUS_OK) {
                custom_append(&out, "0", 1);
                --run;
            }
        } else if (c == 'd') field = day;
        else if (c == 'M') field = month;
        else if (c == 'H') field = hour;
        else if (c == 'h') field = (hour + 11) % 12 + 1;
        else if (c == 'm') field = (unsigned)(ticks / (datetime_second * 60) % 60);
        else if (c == 's') field = (unsigned)(ticks / datetime_second % 60);
        else if (c == 'f' || c == 'F') {
            if (run > 7) goto invalid;
            snprintf(buffer, sizeof(buffer), "%07u", (unsigned)(ticks % datetime_second));
            if (c == 'F') while (run && buffer[run - 1] == '0') --run;
            if (!run && out.buffer.length && out.buffer.bytes[out.buffer.length - 1] == '.') --out.buffer.length;
            custom_append(&out, buffer, run);
            continue;
        } else if (c == 'z') {
            out.status = clock_zone_text(h, data, run, &out);
            continue;
        } else {
            custom_append(&out, &c, 1);
            continue;
        }
        if (out.status != XXEMUL_STATUS_OK) break;
        n = snprintf(buffer, sizeof(buffer), "%0*u", c != 'y' && run > 2 ? 2 : (int)run, field);
        if (n < 0 || (size_t)n >= sizeof(buffer)) out.status = XXEMUL_STATUS_DECODE_ERROR;
        else custom_append(&out, buffer, (size_t)n);
    }
    return custom_finish(&out, text, written);
invalid:
    host_free(h, out.buffer.bytes, out.buffer.capacity);
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", message, NULL);
}

/* A standard format stands for a pattern of the culture. */
static xxemul_status datetime_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint64_t data, const clock_culture *culture,
                                   const char *format, size_t length, char **result, size_t *written)
{
    const char *pattern = NULL, *second = NULL;
    char joined[256];
    int size;
    if (length > 1) return datetime_custom(h, vm, data, culture, format, length, result, written);
    switch (length ? format[0] : 'G') {
        case 'd': pattern = culture->short_date; break;
        case 'D': pattern = culture->long_date; break;
        case 't': pattern = culture->short_time; break;
        case 'T': pattern = culture->long_time; break;
        case 'f': pattern = culture->long_date; second = culture->short_time; break;
        case 'F': pattern = culture->long_date; second = culture->long_time; break;
        case 'g': pattern = culture->short_date; second = culture->short_time; break;
        case 'G': pattern = culture->short_date; second = culture->long_time; break;
        case 'm': case 'M': pattern = culture->month_day; break;
        case 'y': case 'Y': pattern = culture->year_month; break;
        case 'o': case 'O': pattern = "yyyy'-'MM'-'dd'T'HH':'mm':'ss'.'fffffffK"; culture = &clock_invariant; break;
        case 'r': case 'R': pattern = "ddd, dd MMM yyyy HH':'mm':'ss 'GMT'"; culture = &clock_invariant; break;
        case 's': pattern = "yyyy'-'MM'-'dd'T'HH':'mm':'ss"; culture = &clock_invariant; break;
        case 'u': pattern = "yyyy'-'MM'-'dd HH':'mm':'ss'Z'"; culture = &clock_invariant; break;
        case 'U':
            if (data >> 62 != 1) {
                xxemul_status status = clock_convert(h, data, 1, &data);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            pattern = culture->long_date;
            second = culture->long_time;
            break;
        default: return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Input string was not in a correct format.", NULL);
    }
    if (!pattern || (length ? strchr("fFgGU", format[0]) && !second : !second)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    size = snprintf(joined, sizeof(joined), "%s%s%s", pattern, second ? " " : "", second ? second : "");
    if (size < 0 || (size_t)size >= sizeof(joined)) return XXEMUL_STATUS_DECODE_ERROR;
    return datetime_custom(h, vm, data, culture, joined, (size_t)size, result, written);
}

/* Changed date formats, other calendars and providers of the program are the business of the managed library. */
static xxemul_status clock_library_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider, uint64_t data,
                                        const char *format, size_t length, char **text, size_t *written, int *handled)
{
    xxemul_dotnet_value arguments[3], result = {0};
    const bcl_object *o;
    const char *made;
    uint32_t string;
    size_t size;
    xxemul_dotnet_root root, date;
    xxemul_status status;
    *handled = 0;
    o = lookup(h, vm, (uint32_t)(provider.bits ? provider.bits : h->culture_vm == vm ? h->current_culture : 0));
    if ((!o && !provider.bits) || (o && o->kind == BCL_CONSTANT && o->target.kind != XXEMUL_DOTNET_VALUE_OBJECT)) {
#ifdef _WIN32
        wchar_t wide[LOCALE_NAME_MAX_LENGTH];
        char calendar[16];
        const char *name = o ? bcl_culture_name(h, vm, object_value(o->reference)) : NULL;
        if (!name || !*name || !MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, LOCALE_NAME_MAX_LENGTH) ||
            !clock_locale_text(wide, LOCALE_ICALENDARTYPE, calendar, sizeof(calendar)) || !strcmp(calendar, "1")) return XXEMUL_STATUS_OK;
#else
        return XXEMUL_STATUS_OK;
#endif
    }
    status = clock_struct(vm, &clock_datetime, data, &arguments[0]);
    if (status != XXEMUL_STATUS_OK) return status;
    xxemul_dotnet_vm_push_root(vm, &date, arguments[0]);
    status = xxemul_dotnet_vm_new_string(vm, format ? format : "", length, &string);
    arguments[1] = object_value(string);
    arguments[2] = provider;
    xxemul_dotnet_vm_push_root(vm, &root, arguments[1]);
    if (status == XXEMUL_STATUS_OK)
        status = xxemul_dotnet_vm_library_call(vm, "DateFormatter::Format(System.DateTime,System.String,System.IFormatProvider)System.String",
                                               arguments, 3, &result, handled);
    xxemul_dotnet_vm_pop_root(vm, &root);
    xxemul_dotnet_vm_pop_root(vm, &date);
    if (status != XXEMUL_STATUS_OK || !*handled) return status;
    made = get_string(vm, result, &size);
    if (!made) return XXEMUL_STATUS_DECODE_ERROR;
    *written = size;
    *text = host_string(h, made, size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static xxemul_status clock_read(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value receiver,
                               xxemul_dotnet_value *data)
{
    return xxemul_dotnet_vm_struct_field(vm, type, &receiver, &clock_i8, 0, 0, data);
}

static xxemul_status bcl_clock_order(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type, xxemul_dotnet_value left,
                                    xxemul_dotnet_value right, int32_t *order)
{
    const xxemul_dotnet_type *clock_type;
    xxemul_dotnet_value a, b;
    int64_t x, y;
    xxemul_status status;
    if (!strcmp(type->name, clock_datetime.name)) clock_type = &clock_datetime;
    else if (!strcmp(type->name, clock_timespan.name)) clock_type = &clock_timespan;
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    status = clock_read(vm, clock_type, left, &a);
    if (status == XXEMUL_STATUS_OK) status = clock_read(vm, clock_type, right, &b);
    if (status != XXEMUL_STATUS_OK) return status;
    if (clock_type == &clock_datetime) {
        a.bits &= datetime_tick_mask;
        b.bits &= datetime_tick_mask;
    }
    if (!integer(a, &x) || !integer(b, &y)) return XXEMUL_STATUS_DECODE_ERROR;
    *order = (x > y) - (x < y);
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_clock_hash(xxemul_dotnet_vm *vm, const char *type_name, xxemul_dotnet_value item, uint32_t *hash, int *handled)
{
    int date = !strcmp(type_name, "System.DateTime");
    xxemul_dotnet_value data;
    xxemul_status status;
    *handled = date || !strcmp(type_name, "System.TimeSpan");
    if (!*handled) return XXEMUL_STATUS_OK;
    status = clock_read(vm, date ? &clock_datetime : &clock_timespan, item, &data);
    if (status != XXEMUL_STATUS_OK) return status;
    if (date) data.bits &= datetime_tick_mask;
    *hash = (uint32_t)data.bits ^ (uint32_t)(data.bits >> 32);
    return XXEMUL_STATUS_OK;
}

static xxemul_status clock_comparison(const char *name, int32_t order, xxemul_dotnet_value *out)
{
    uint32_t result;
    if (!strcmp(name, "Compare") || !strcmp(name, "CompareTo")) result = (uint32_t)order;
    else if (!strcmp(name, "op_LessThan")) result = order < 0;
    else if (!strcmp(name, "op_LessThanOrEqual")) result = order <= 0;
    else if (!strcmp(name, "op_GreaterThan")) result = order > 0;
    else if (!strcmp(name, "op_GreaterThanOrEqual")) result = order >= 0;
    else if (!strcmp(name, "op_Equality") || !strcmp(name, "Equals")) result = order == 0;
    else if (!strcmp(name, "op_Inequality")) result = order != 0;
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *out = value(XXEMUL_DOTNET_VALUE_I4, result);
    return XXEMUL_STATUS_OK;
}

static xxemul_status datetime_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                   const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const uint64_t max_ticks = datetime_year_days(10000) * datetime_day - 1;
    const char *name = m->name, *sig = m->signature;
    xxemul_dotnet_value receiver, data;
    uint64_t ticks, number;
    unsigned year, month, day;
    xxemul_status status;
    if (!m->has_this && count == 3 && !strcmp(name, "ParseExact") &&
        !strcmp(sig, "(System.String,System.String,System.IFormatProvider)System.DateTime"))
        return datetime_parse_exact(h, vm, a, out);
    if (!count && (!strcmp(name, "get_Now") || !strcmp(name, "get_UtcNow") || !strcmp(name, "get_Today")))
        return datetime_now(h, vm, !strcmp(name, "get_UtcNow"), !strcmp(name, "get_Today"), out);
    if (!m->has_this && ((count == 1 && !strcmp(name, "IsLeapYear") && !strcmp(sig, "(System.Int32)System.Boolean")) ||
        (count == 2 && !strcmp(name, "DaysInMonth") && !strcmp(sig, "(System.Int32,System.Int32)System.Int32")))) {
        int64_t y, mth = 1;
        if (!integer(a[0], &y) || (count == 2 && !integer(a[1], &mth))) return XXEMUL_STATUS_DECODE_ERROR;
        if (y < 1 || y > 9999) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
            "Year must be between 1 and 9999.", "year");
        if (mth < 1 || mth > 12) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
            "Month must be between one and twelve.", "month");
        *out = value(XXEMUL_DOTNET_VALUE_I4, count == 1 ? (unsigned)datetime_leap((unsigned)y) :
            datetime_month_days((unsigned)y, (unsigned)mth));
        return XXEMUL_STATUS_OK;
    }
    if (!count || (!m->has_this && (count != 2 || strncmp(sig, "(System.DateTime,", sizeof("(System.DateTime,") - 1))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    receiver = a[0];
    status = clock_zone_call(h, vm, m, a, count, out);
    if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION || h->diagnostic[0]) return status;
    if (m->has_this && !strcmp(name, ".ctor")) {
        const char *kind_at = strstr(sig, ",System.DateTimeKind)");
        char shorter[160];
        uint64_t kind = 0;
        if (kind_at && count > 2 && strlen(sig) < sizeof(shorter)) {
            snprintf(shorter, sizeof(shorter), "%.*s)System.Void", (int)(kind_at - sig), sig);
            sig = shorter;
            kind = (uint32_t)a[--count].bits;
            if (kind > 2) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "Invalid DateTimeKind value.", "kind");
        }
        if (count == 2 && !strcmp(sig, "(System.Int64)System.Void") && a[1].kind == XXEMUL_DOTNET_VALUE_I8) {
            if (a[1].bits > max_ticks) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            ticks = a[1].bits;
        } else if ((count == 4 && !strcmp(sig, "(System.Int32,System.Int32,System.Int32)System.Void")) ||
                   (count == 7 && !strcmp(sig, "(System.Int32,System.Int32,System.Int32,System.Int32,System.Int32,System.Int32)System.Void")) ||
                   (count == 8 && !strcmp(sig, "(System.Int32,System.Int32,System.Int32,System.Int32,System.Int32,System.Int32,System.Int32)System.Void"))) {
            int64_t y, mth, d, hour = 0, minute = 0, second = 0, millisecond = 0;
            uint64_t time_ticks;
            if (!integer(a[1], &y) || !integer(a[2], &mth) || !integer(a[3], &d) ||
                (count >= 7 && (!integer(a[4], &hour) || !integer(a[5], &minute) || !integer(a[6], &second))) ||
                (count == 8 && !integer(a[7], &millisecond)))
                return XXEMUL_STATUS_DECODE_ERROR;
            if (!datetime_date(y, mth, d, &ticks) || !datetime_time(hour, minute, second, &time_ticks))
                return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            if (millisecond < 0 || millisecond > 999)
                return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                    "Millisecond must be between 0 and 999.", "millisecond");
            ticks += time_ticks + (uint64_t)millisecond * (datetime_second / 1000);
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        data = value(XXEMUL_DOTNET_VALUE_I8, ticks | kind << 62);
        return xxemul_dotnet_vm_struct_field(vm, &clock_datetime, &receiver, &clock_i8, 0, 1, &data);
    }
    status = clock_read(vm, &clock_datetime, receiver, &data);
    if (status != XXEMUL_STATUS_OK) return status;
    ticks = data.bits & datetime_tick_mask;
    if (m->has_this && count == 2 && (!strcmp(name, "AddMonths") || !strcmp(name, "AddYears")) &&
        !strcmp(sig, "(System.Int32)System.DateTime")) {
        int64_t delta, index;
        uint64_t adjusted;
        unsigned last;
        if (!integer(a[1], &delta)) return XXEMUL_STATUS_DECODE_ERROR;
        if (!strcmp(name, "AddYears")) delta *= 12;
        datetime_parts(ticks, &year, &month, &day);
        index = (int64_t)(year - 1) * 12 + month - 1 + delta;
        if (index < 0 || index >= 9999 * 12) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        year = (unsigned)(index / 12) + 1;
        month = (unsigned)(index % 12) + 1;
        last = datetime_month_days(year, month);
        if (day > last) day = last;
        if (!datetime_date(year, month, day, &adjusted)) return XXEMUL_STATUS_DECODE_ERROR;
        return clock_struct(vm, &clock_datetime, (data.bits & ~datetime_tick_mask) | (adjusted + ticks % datetime_day), out);
    }
    if (m->has_this && (!strcmp(name, "ToString") || (count == 1 && !strcmp(sig, "()System.String")))) {
        static const char *const forms[][2] = {{"ToLongDateString", "D"}, {"ToShortDateString", "d"},
                                               {"ToLongTimeString", "T"}, {"ToShortTimeString", "t"}};
        const char *format = NULL;
        char *text;
        size_t length = 0, written, form;
        const clock_culture *culture;
        xxemul_dotnet_value provider = object_value(0);
        if (!(count == 1 && !strcmp(sig, "()System.String"))) {
            if (count == 3 && !strcmp(sig, "(System.String,System.IFormatProvider)System.String")) provider = a[2];
            else if (count == 2 && !strcmp(sig, "(System.IFormatProvider)System.String")) provider = a[1];
            else if (count != 2 || strcmp(sig, "(System.String)System.String")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (strncmp(sig, "(System.IF", 10)) format = get_string(vm, a[1], &length);
        }
        if (strcmp(name, "ToString")) {
            for (form = 0; form < 4 && strcmp(name, forms[form][0]); ++form) {}
            if (form == 4) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            format = forms[form][1];
            length = 1;
        }
        {
            int handled;
            status = clock_library_text(h, vm, provider, data.bits, format, length, &text, &written, &handled);
            if (status == XXEMUL_STATUS_OK && !handled) {
                status = clock_provider(h, vm, provider, &culture);
                if (status == XXEMUL_STATUS_OK) status = datetime_text(h, vm, data.bits, culture, format, length, &text, &written);
            }
        }
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, written, out);
        host_free(h, text, written + 1);
        return status;
    }
    if (count == 2) {
        int64_t delta;
        xxemul_dotnet_value operand;
        if (m->has_this && !strncmp(name, "Add", 3) && !strcmp(sig, "(System.Double)System.DateTime")) {
            unsigned scale = clock_unit_milliseconds(name + 3);
            double input, milliseconds;
            if (!scale || a[1].kind != XXEMUL_DOTNET_VALUE_F) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            input = everyday_number(a[1]);
            milliseconds = input * scale + (input >= 0.0 ? 0.5 : -0.5);
            if (!isfinite(milliseconds) || fabs(milliseconds) >= (double)(max_ticks / 10000 + 1))
                return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            delta = (int64_t)milliseconds * 10000;
        } else if (m->has_this && !strcmp(name, "AddTicks") && !strcmp(sig, "(System.Int64)System.DateTime")) {
            if (!integer(a[1], &delta)) return XXEMUL_STATUS_DECODE_ERROR;
        } else if ((!m->has_this && !strcmp(sig, "(System.DateTime,System.DateTime)System.TimeSpan") && !strcmp(name, "op_Subtraction")) ||
                   (m->has_this && !strcmp(sig, "(System.DateTime)System.TimeSpan") && !strcmp(name, "Subtract"))) {
            status = clock_read(vm, &clock_datetime, a[1], &operand);
            return status == XXEMUL_STATUS_OK ?
                clock_struct(vm, &clock_timespan, ticks - (operand.bits & datetime_tick_mask), out) : status;
        } else if ((!m->has_this && (!strcmp(sig, "(System.DateTime,System.DateTime)System.Boolean") ||
                                    !strcmp(sig, "(System.DateTime,System.DateTime)System.Int32"))) ||
                   (m->has_this && (!strcmp(sig, "(System.DateTime)System.Int32") || !strcmp(sig, "(System.DateTime)System.Boolean")))) {
            int32_t order;
            status = bcl_clock_order(vm, &clock_datetime, receiver, a[1], &order);
            return status == XXEMUL_STATUS_OK ? clock_comparison(name, order, out) : status;
        } else if ((!m->has_this && !strcmp(sig, "(System.DateTime,System.TimeSpan)System.DateTime") &&
                    (!strcmp(name, "op_Addition") || !strcmp(name, "op_Subtraction"))) ||
                   (m->has_this && !strcmp(sig, "(System.TimeSpan)System.DateTime") &&
                    (!strcmp(name, "Add") || !strcmp(name, "Subtract")))) {
            status = clock_read(vm, &clock_timespan, a[1], &operand);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!integer(operand, &delta)) return XXEMUL_STATUS_DECODE_ERROR;
            if (!strcmp(name, "Subtract") || !strcmp(name, "op_Subtraction")) {
                if (delta == INT64_MIN) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
                delta = -delta;
            }
        } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (delta < -(int64_t)ticks || delta > (int64_t)(max_ticks - ticks))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        return clock_struct(vm, &clock_datetime, (data.bits & ~datetime_tick_mask) | (uint64_t)((int64_t)ticks + delta), out);
    }
    if (count != 1 || !m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "get_Ticks")) {
        *out = value(XXEMUL_DOTNET_VALUE_I8, ticks);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "get_Date"))
        return clock_struct(vm, &clock_datetime, (data.bits & ~datetime_tick_mask) | (ticks / datetime_day * datetime_day), out);
    if (!strcmp(name, "get_TimeOfDay")) return clock_struct(vm, &clock_timespan, ticks % datetime_day, out);
    if (!strcmp(name, "get_Kind")) number = data.bits >> 62 == 3 ? 2 : data.bits >> 62;
    else if (!strcmp(name, "get_Hour")) number = ticks / (datetime_second * 3600) % 24;
    else if (!strcmp(name, "get_Minute")) number = ticks / (datetime_second * 60) % 60;
    else if (!strcmp(name, "get_Second")) number = ticks / datetime_second % 60;
    else if (!strcmp(name, "get_Millisecond")) number = ticks / 10000 % 1000;
    else if (!strcmp(name, "get_DayOfWeek")) number = (ticks / datetime_day + 1) % 7;
    else {
        datetime_parts(ticks, &year, &month, &day);
        if (!strcmp(name, "get_Year")) number = year;
        else if (!strcmp(name, "get_Month")) number = month;
        else if (!strcmp(name, "get_Day")) number = day;
        else if (!strcmp(name, "get_DayOfYear")) number = ticks / datetime_day - datetime_year_days(year) + 1;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    *out = value(XXEMUL_DOTNET_VALUE_I4, number);
    return XXEMUL_STATUS_OK;
}

static xxemul_status timespan_parse_exact(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                          const xxemul_dotnet_value *a, xxemul_dotnet_value *out)
{
    size_t length, format_length;
    const char *text = get_string(vm, a[0], &length), *format = get_string(vm, a[1], &format_length);
    unsigned hours, minutes, seconds = 0;
    int with_seconds;
    if (!text || !format) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    if (!bcl_invariant_provider(h, vm, a[2]) ||
        !((format_length == 10 && !memcmp(format, "hh\\:mm\\:ss", 10)) ||
          (format_length == 6 && !memcmp(format, "hh\\:mm", 6))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    with_seconds = format_length == 10;
    if (length != (with_seconds ? 8u : 5u) || text[2] != ':' || !clock_digits(text, 2, &hours) ||
        !clock_digits(text + 3, 2, &minutes) ||
        (with_seconds && (text[5] != ':' || !clock_digits(text + 6, 2, &seconds))))
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Input string was not in a correct format.", NULL);
    if (hours > 23 || minutes > 59 || seconds > 59) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
    return clock_struct(vm, &clock_timespan, (hours * 3600u + minutes * 60u + seconds) * datetime_second, out);
}

static xxemul_status timespan_custom(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint64_t magnitude,
                                     const char *format, size_t length, char **text, size_t *written)
{
    char message[80] = "Input string was not in a correct format.";
    custom_output out = {.host = h};
    size_t at = 0;
    while (at < length && out.status == XXEMUL_STATUS_OK) {
        char c = format[at++], buffer[32];
        size_t run = 1, limit = 2;
        unsigned field;
        if (c == '%') {
            if (at == length || format[at] == '%') goto invalid;
            c = format[at++];
        } else while (at < length && format[at] == c && strchr("dhmsfF", c)) { ++at; ++run; }
        if (c == '\'' || c == '"') {
            while (at < length && format[at] != c) {
                if (format[at] == '\\' && ++at == length) goto invalid;
                custom_append(&out, format + at++, 1);
            }
            if (at == length) {
                snprintf(message, sizeof(message), "Cannot find a matching quote character for the character '%c'.", c);
                goto invalid;
            }
            ++at;
            continue;
        }
        if (c == '\\') {
            if (at == length) goto invalid;
            custom_append(&out, format + at++, 1);
            continue;
        }
        if (c == 'f' || c == 'F') {
            if (run > 7) goto invalid;
            snprintf(buffer, sizeof(buffer), "%07u", (unsigned)(magnitude % datetime_second));
            if (c == 'F') while (run && buffer[run - 1] == '0') --run;
            custom_append(&out, buffer, run);
            continue;
        }
        if (c == 'd') {
            field = (unsigned)(magnitude / datetime_day);
            limit = 8;
        } else if (c == 'h') field = (unsigned)(magnitude / (datetime_second * 3600) % 24);
        else if (c == 'm') field = (unsigned)(magnitude / (datetime_second * 60) % 60);
        else if (c == 's') field = (unsigned)(magnitude / datetime_second % 60);
        else goto invalid;
        if (run > limit) goto invalid;
        snprintf(buffer, sizeof(buffer), "%0*u", (int)run, field);
        custom_append(&out, buffer, strlen(buffer));
    }
    return custom_finish(&out, text, written);
invalid:
    host_free(h, out.buffer.bytes, out.buffer.capacity);
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", message, NULL);
}

static xxemul_status timespan_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, int64_t ticks, const clock_culture *culture,
                                  const char *specifier, size_t specifier_length, char **result, size_t *written)
{
    const char *sign = ticks < 0 ? "-" : "", *decimal = ".";
    char format = specifier_length ? specifier[0] : 'c', text[96];
    const size_t capacity = sizeof(text);
    uint64_t magnitude = ticks < 0 ? 0 - (uint64_t)ticks : (uint64_t)ticks;
    unsigned days = (unsigned)(magnitude / datetime_day), hours = (unsigned)(magnitude / (datetime_second * 3600) % 24);
    unsigned minutes = (unsigned)(magnitude / (datetime_second * 60) % 60), seconds = (unsigned)(magnitude / datetime_second % 60);
    unsigned fraction = (unsigned)(magnitude % datetime_second);
    int length, tail;
    if (specifier_length > 1) return timespan_custom(h, vm, magnitude, specifier, specifier_length, result, written);
    if (format == 'c' || format == 't' || format == 'T') {
        if (days) length = snprintf(text, capacity, "%s%u.%02u:%02u:%02u", sign, days, hours, minutes, seconds);
        else length = snprintf(text, capacity, "%s%02u:%02u:%02u", sign, hours, minutes, seconds);
    } else if (format == 'g' || format == 'G') {
        if (format == 'G') length = snprintf(text, capacity, "%s%u:%02u:%02u:%02u", sign, days, hours, minutes, seconds);
        else if (days) length = snprintf(text, capacity, "%s%u:%u:%02u:%02u", sign, days, hours, minutes, seconds);
        else length = snprintf(text, capacity, "%s%u:%02u:%02u", sign, hours, minutes, seconds);
        decimal = culture->decimal;
        if (!decimal && (format == 'G' || fraction)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    } else return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Input string was not in a correct format.", NULL);
    if (length < 0 || (size_t)length >= capacity) return XXEMUL_STATUS_DECODE_ERROR;
    if (format == 'G' || fraction) {
        tail = snprintf(text + length, capacity - (size_t)length, "%s%07u", decimal, fraction);
        if (tail < 0 || (size_t)tail >= capacity - (size_t)length) return XXEMUL_STATUS_DECODE_ERROR;
        length += tail;
        if (format == 'g') while (text[length - 1] == '0') --length;
    }
    *written = (size_t)length;
    *result = host_string(h, text, *written);
    return *result ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

/* Only the decimal separator depends on the culture, and only for g and G. */
static xxemul_status timespan_provider(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value provider, const char *format,
                                       size_t length, clock_culture *culture)
{
    const number_culture *numbers = NULL;
    const bcl_object *o;
    const char *name = "";
    xxemul_dotnet_value result = {0};
    size_t size;
    int handled;
    culture->decimal = ".";
    if (length != 1 || (format[0] != 'g' && format[0] != 'G')) return XXEMUL_STATUS_OK;
    if (!provider.bits && h->culture_vm == vm) provider = object_value(h->current_culture);
    o = provider.bits ? lookup(h, vm, (uint32_t)provider.bits) : NULL;
    if (!provider.bits) name = number_user_culture(h);
    else if (bcl_invariant_provider(h, vm, provider)) return XXEMUL_STATUS_OK;
    else if (!(name = bcl_culture_name(h, vm, provider))) {
        xxemul_status status = o ? XXEMUL_STATUS_OK : xxemul_dotnet_vm_library_call(vm,
            "DateFormatter::CultureOf(System.IFormatProvider)System.String", &provider, 1, &result, &handled);
        if (status != XXEMUL_STATUS_OK) return status;
        if (o || !handled || !(name = get_string(vm, result, &size)))
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "custom date format providers are unsupported");
    }
    if (!*name) return XXEMUL_STATUS_OK;
    numbers = number_named(h, name);
    if (!numbers) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the culture '%s' is unsupported", name);
    snprintf(culture->pool, sizeof(culture->pool), "%s", numbers->point);
    culture->decimal = culture->pool;
    return XXEMUL_STATUS_OK;
}

static xxemul_status timespan_constructor(xxemul_dotnet_vm *vm, xxemul_dotnet_value receiver, const char *sig,
                                          const xxemul_dotnet_value *a, size_t count)
{
    xxemul_dotnet_value data;
    if (count == 2 && !strcmp(sig, "(System.Int64)System.Void") && a[1].kind == XXEMUL_DOTNET_VALUE_I8) data = a[1];
    else {
        int64_t days = 0, hours, minutes, seconds, milliseconds = 0;
        size_t first = count == 4 ? 1u : 2u;
        if (!((count == 4 && !strcmp(sig, "(System.Int32,System.Int32,System.Int32)System.Void")) ||
              (count == 5 && !strcmp(sig, "(System.Int32,System.Int32,System.Int32,System.Int32)System.Void")) ||
              (count == 6 && !strcmp(sig, "(System.Int32,System.Int32,System.Int32,System.Int32,System.Int32)System.Void"))))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if ((first == 2 && !integer(a[1], &days)) || !integer(a[first], &hours) ||
            !integer(a[first + 1], &minutes) || !integer(a[first + 2], &seconds) ||
            (count == 6 && !integer(a[5], &milliseconds))) return XXEMUL_STATUS_DECODE_ERROR;
        /* Int32 components may be negative or outside their display ranges.
         * Normalize in milliseconds before multiplying by ticks per millisecond. */
        milliseconds += (((days * 24 + hours) * 60 + minutes) * 60 + seconds) * 1000;
        if (milliseconds < INT64_MIN / 10000 || milliseconds > INT64_MAX / 10000)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        data = value(XXEMUL_DOTNET_VALUE_I8, (uint64_t)(milliseconds * 10000));
    }
    return xxemul_dotnet_vm_struct_field(vm, &clock_timespan, &receiver, &clock_i8, 0, 1, &data);
}

static xxemul_status timespan_parse(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_value *a,
                                    size_t count, xxemul_dotnet_value *out)
{
    uint64_t parts[5], days = 0, hours = 0, minutes = 0, seconds = 0, fraction = 0, ticks, limit;
    char separators[4];
    size_t i = 0, length, used = 0, fraction_digits = 0;
    int negative;
    const char *text = get_string(vm, a[0], &length);
    if (!text) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "input");
    if (count == 2 && !bcl_invariant_provider(h, vm, a[1])) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    while (i < length && number_white_space(text[i])) ++i;
    while (length > i && number_white_space(text[length - 1])) --length;
    negative = i < length && text[i] == '-';
    if (negative) ++i;
    for (;;) {
        size_t start = i;
        uint64_t number = 0;
        while (i < length && text[i] >= '0' && text[i] <= '9') {
            if (number > UINT32_MAX) goto overflow;
            number = number * 10 + (unsigned)(text[i++] - '0');
        }
        if (i == start) goto format;
        parts[used++] = number;
        fraction_digits = i - start;
        if (i == length) break;
        if (used == 5 || (text[i] != ':' && text[i] != '.')) goto format;
        separators[used - 1] = text[i++];
    }
    if (used == 1) days = parts[0];
    else {
        size_t start = 0, end = used;
        if (separators[used - 2] == '.' && (used > 3 || separators[0] == ':')) {
            if (fraction_digits > 7) goto overflow;
            fraction = parts[--end];
            while (fraction_digits++ < 7) fraction *= 10;
        }
        if (separators[0] == '.' || end == 4 || (end == 3 && !fraction && parts[0] > 23)) days = parts[start++];
        if (end - start < 2 || end - start > 3) goto format;
        if (separators[start] != ':' || (end - start == 3 && separators[start + 1] != ':')) goto format;
        hours = parts[start];
        minutes = parts[start + 1];
        if (end - start == 3) seconds = parts[start + 2];
    }
    limit = (uint64_t)INT64_MAX + (unsigned)negative;
    if (hours > 23 || minutes > 59 || seconds > 59 || days > limit / datetime_day) goto overflow;
    ticks = ((hours * 60 + minutes) * 60 + seconds) * datetime_second + fraction;
    if (ticks > limit - days * datetime_day) goto overflow;
    ticks += days * datetime_day;
    return clock_struct(vm, &clock_timespan, negative ? 0 - ticks : ticks, out);
format:
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "String was not recognized as a valid TimeSpan.", NULL);
overflow:
    return xxemul_dotnet_vm_raise_detail(vm, "System.OverflowException",
        "The TimeSpan could not be parsed because at least one of the numeric components is out of range or contains too many digits.", NULL);
}

static xxemul_status timespan_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                   const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    xxemul_dotnet_value receiver, data;
    int64_t ticks, part;
    double total;
    xxemul_status status;
    if (!m->has_this && !strcmp(name, "Parse") &&
        ((count == 1 && !strcmp(sig, "(System.String)System.TimeSpan")) ||
         (count == 2 && !strcmp(sig, "(System.String,System.IFormatProvider)System.TimeSpan"))))
        return timespan_parse(h, vm, a, count, out);
    if (!m->has_this && count == 3 && !strcmp(name, "ParseExact") &&
        !strcmp(sig, "(System.String,System.String,System.IFormatProvider)System.TimeSpan"))
        return timespan_parse_exact(h, vm, a, out);
    if (!m->has_this && count == 1 && !strncmp(name, "From", 4)) {
        unsigned scale;
        double input, milliseconds;
        if (!strcmp(name, "FromTicks") && !strcmp(sig, "(System.Int64)System.TimeSpan") && a[0].kind == XXEMUL_DOTNET_VALUE_I8)
            return clock_struct(vm, &clock_timespan, a[0].bits, out);
        scale = clock_unit_milliseconds(name + 4);
        if (!scale || strcmp(sig, "(System.Double)System.TimeSpan") || a[0].kind != XXEMUL_DOTNET_VALUE_F)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        input = everyday_number(a[0]);
        if (isnan(input)) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        milliseconds = input * scale + (input >= 0.0 ? 0.5 : -0.5);
        if (milliseconds < (double)(INT64_MIN / 10000) || milliseconds > (double)(INT64_MAX / 10000))
            return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        return clock_struct(vm, &clock_timespan, (uint64_t)((int64_t)milliseconds * 10000), out);
    }
    if (!count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!m->has_this) {
        int unary = count == 1 && !strcmp(sig, "(System.TimeSpan)System.TimeSpan");
        int binary = count == 2 && !strncmp(sig, "(System.TimeSpan,", sizeof("(System.TimeSpan,") - 1);
        if (!unary && !binary) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    receiver = a[0];
    if (m->has_this && !strcmp(name, ".ctor")) return timespan_constructor(vm, receiver, sig, a, count);
    status = clock_read(vm, &clock_timespan, receiver, &data);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!integer(data, &ticks)) return XXEMUL_STATUS_DECODE_ERROR;
    if (count == 2 && ((!m->has_this && (!strcmp(sig, "(System.TimeSpan,System.TimeSpan)System.Boolean") ||
                                        !strcmp(sig, "(System.TimeSpan,System.TimeSpan)System.Int32"))) ||
                       (m->has_this && (!strcmp(sig, "(System.TimeSpan)System.Int32") || !strcmp(sig, "(System.TimeSpan)System.Boolean"))))) {
        int32_t order;
        status = bcl_clock_order(vm, &clock_timespan, receiver, a[1], &order);
        return status == XXEMUL_STATUS_OK ? clock_comparison(name, order, out) : status;
    }
    if (count == 2 && ((m->has_this && !strcmp(sig, "(System.TimeSpan)System.TimeSpan") &&
                       (!strcmp(name, "Add") || !strcmp(name, "Subtract"))) ||
                      (!m->has_this && !strcmp(sig, "(System.TimeSpan,System.TimeSpan)System.TimeSpan") &&
                       (!strcmp(name, "op_Addition") || !strcmp(name, "op_Subtraction"))))) {
        status = clock_read(vm, &clock_timespan, a[1], &data);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!integer(data, &part)) return XXEMUL_STATUS_DECODE_ERROR;
        if (!strcmp(name, "Subtract") || !strcmp(name, "op_Subtraction")) {
            if ((part > 0 && ticks < INT64_MIN + part) || (part < 0 && ticks > INT64_MAX + part))
                return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            ticks -= part;
        } else {
            if ((part > 0 && ticks > INT64_MAX - part) || (part < 0 && ticks < INT64_MIN - part))
                return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
            ticks += part;
        }
        return clock_struct(vm, &clock_timespan, (uint64_t)ticks, out);
    }
    if (count == 1 && ((m->has_this && !strcmp(sig, "()System.TimeSpan") &&
                        (!strcmp(name, "Negate") || !strcmp(name, "Duration"))) ||
                       (!m->has_this && !strcmp(sig, "(System.TimeSpan)System.TimeSpan") &&
                        (!strcmp(name, "op_UnaryNegation") || !strcmp(name, "op_UnaryPlus"))))) {
        if (!strcmp(name, "op_UnaryPlus") || (!strcmp(name, "Duration") && ticks >= 0))
            return clock_struct(vm, &clock_timespan, (uint64_t)ticks, out);
        if (ticks == INT64_MIN) return xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
        return clock_struct(vm, &clock_timespan, (uint64_t)-ticks, out);
    }
    if (m->has_this && !strcmp(name, "ToString")) {
        const char *format = NULL;
        char *text;
        size_t length = 0, written;
        clock_culture decimal;
        xxemul_dotnet_value provider = object_value(0);
        if (!(count == 1 && !strcmp(sig, "()System.String"))) {
            if (count == 3 && !strcmp(sig, "(System.String,System.IFormatProvider)System.String")) provider = a[2];
            else if (count == 2 && !strcmp(sig, "(System.IFormatProvider)System.String")) provider = a[1];
            else if (count != 2 || strcmp(sig, "(System.String)System.String")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (strncmp(sig, "(System.IF", 10)) format = get_string(vm, a[1], &length);
        }
        status = timespan_provider(h, vm, provider, format, length, &decimal);
        if (status != XXEMUL_STATUS_OK) return status;
        status = timespan_text(h, vm, ticks, &decimal, format, length, &text, &written);
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, written, out);
        host_free(h, text, written + 1);
        return status;
    }
    if (count != 1 || !m->has_this) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(name, "get_Ticks")) {
        *out = data;
        return XXEMUL_STATUS_OK;
    }
    /* As the CLR: times the rounded reciprocal, which differs from a division in the last digit. */
    if (!strcmp(name, "get_TotalDays")) total = (double)ticks * (1.0 / 864000000000.0);
    else if (!strcmp(name, "get_TotalHours")) total = (double)ticks * (1.0 / 36000000000.0);
    else if (!strcmp(name, "get_TotalMinutes")) total = (double)ticks * (1.0 / 600000000.0);
    else if (!strcmp(name, "get_TotalSeconds")) total = (double)ticks * (1.0 / 10000000.0);
    else if (!strcmp(name, "get_TotalMilliseconds")) {
        total = (double)ticks * (1.0 / 10000.0);
        if (total > (double)(INT64_MAX / 10000)) total = (double)(INT64_MAX / 10000);
        if (total < (double)(INT64_MIN / 10000)) total = (double)(INT64_MIN / 10000);
    }
    else {
        if (!strcmp(name, "get_Days")) part = ticks / (int64_t)datetime_day;
        else if (!strcmp(name, "get_Hours")) part = ticks / INT64_C(36000000000) % 24;
        else if (!strcmp(name, "get_Minutes")) part = ticks / INT64_C(600000000) % 60;
        else if (!strcmp(name, "get_Seconds")) part = ticks / INT64_C(10000000) % 60;
        else if (!strcmp(name, "get_Milliseconds")) part = ticks / 10000 % 1000;
        else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)part);
        return XXEMUL_STATUS_OK;
    }
    *out = value(XXEMUL_DOTNET_VALUE_F, 0);
    memcpy(&out->bits, &total, sizeof(total));
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_clock_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *type_name,
                                      xxemul_dotnet_value item, xxemul_dotnet_value provider, const char *specifier, size_t length,
                                      char **text, size_t *size)
{
    int date = !strcmp(type_name, "System.DateTime");
    const clock_culture *culture;
    clock_culture decimal;
    xxemul_dotnet_value data;
    int64_t ticks;
    int handled;
    xxemul_status status = clock_read(vm, date ? &clock_datetime : &clock_timespan, item, &data);
    if (status != XXEMUL_STATUS_OK) return status;
    if (date) {
        status = clock_library_text(h, vm, provider, data.bits, specifier, length, text, size, &handled);
        if (status != XXEMUL_STATUS_OK || handled) return status;
        status = clock_provider(h, vm, provider, &culture);
        return status == XXEMUL_STATUS_OK ? datetime_text(h, vm, data.bits, culture, specifier, length, text, size) : status;
    }
    if (!integer(data, &ticks)) return XXEMUL_STATUS_DECODE_ERROR;
    status = timespan_provider(h, vm, provider, specifier, length, &decimal);
    return status == XXEMUL_STATUS_OK ? timespan_text(h, vm, ticks, &decimal, specifier, length, text, size) : status;
}

static xxemul_status bcl_clock_field(xxemul_dotnet_vm *vm, const char *type_name, const char *name, int store,
                                     xxemul_dotnet_value *out, int *handled)
{
    const xxemul_dotnet_type *type;
    uint64_t ticks;
    *handled = 0;
    if (!strcmp(type_name, "System.TimeSpan")) {
        type = &clock_timespan;
        if (!strcmp(name, "Zero")) ticks = 0;
        else if (!strcmp(name, "MinValue")) ticks = (uint64_t)INT64_MIN;
        else if (!strcmp(name, "MaxValue")) ticks = INT64_MAX;
        else return XXEMUL_STATUS_OK;
    } else if (!strcmp(type_name, "System.DateTime")) {
        type = &clock_datetime;
        if (!strcmp(name, "MinValue")) ticks = 0;
        else if (!strcmp(name, "MaxValue")) ticks = datetime_year_days(10000) * datetime_day - 1;
        else return XXEMUL_STATUS_OK;
    } else return XXEMUL_STATUS_OK;
    *handled = 1;
    if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
    return clock_struct(vm, type, ticks, out);
}

static xxemul_status bit_array_storage(xxemul_dotnet_bcl_host *h, bcl_object *o, size_t length)
{
    size_t bytes = (length + 7) / 8;
    if (o->bytes) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    o->bytes = host_alloc(h, bytes ? bytes : 1);
    if (!o->bytes) return XXEMUL_STATUS_LIMIT_REACHED;
    o->length = length;
    o->capacity = bytes ? bytes : 1;
    return XXEMUL_STATUS_OK;
}

static unsigned bit_array_bit(const bcl_object *o, size_t index)
{
    return ((unsigned)o->bytes[index / 8] >> (index % 8)) & 1u;
}

static void bit_array_write(bcl_object *o, size_t index, int bit)
{
    uint8_t mask = (uint8_t)(1u << (index % 8));
    if (bit) o->bytes[index / 8] |= mask;
    else o->bytes[index / 8] &= (uint8_t)~mask;
}

static xxemul_status bit_array_ctor(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                    const char *sig, const xxemul_dotnet_value *a, size_t count)
{
    xxemul_status status;
    unsigned width;
    if ((count == 2 && !strcmp(sig, "(System.Int32)System.Void")) ||
        (count == 3 && !strcmp(sig, "(System.Int32,System.Boolean)System.Void"))) {
        int64_t length;
        if (!integer(a[1], &length)) return XXEMUL_STATUS_DECODE_ERROR;
        if (length < 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        status = bit_array_storage(h, o, (size_t)length);
        if (status == XXEMUL_STATUS_OK && count == 3 && a[2].bits) memset(o->bytes, 0xff, o->capacity);
        return status;
    }
    if (count != 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!strcmp(sig, "(System.Collections.BitArray)System.Void")) {
        bcl_object *source;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        source = lookup(h, vm, (uint32_t)a[1].bits);
        if (!source || source->kind != BCL_UTILITY || source->channel != BCL_BIT_ARRAY || !source->bytes)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        status = bit_array_storage(h, o, source->length);
        if (status == XXEMUL_STATUS_OK) memcpy(o->bytes, source->bytes, source->capacity);
        return status;
    }
    if (!strcmp(sig, "(System.Boolean[])System.Void")) width = 1;
    else if (!strcmp(sig, "(System.Byte[])System.Void")) width = 8;
    else if (!strcmp(sig, "(System.Int32[])System.Void")) width = 32;
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    {
        size_t length, i;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        status = xxemul_dotnet_vm_array_length(vm, (uint32_t)a[1].bits, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        if (length > (size_t)INT32_MAX / width) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        status = bit_array_storage(h, o, length * width);
        if (status != XXEMUL_STATUS_OK) return status;
        for (i = 0; i < length; ++i) {
            xxemul_dotnet_value item;
            unsigned j;
            status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[1].bits, i, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            if (width == 1) bit_array_write(o, i, item.bits != 0);
            else for (j = 0; j < width / 8u; ++j) o->bytes[i * (width / 8u) + j] = (uint8_t)(item.bits >> (j * 8));
        }
        return XXEMUL_STATUS_OK;
    }
}

static xxemul_status bit_array_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                    size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    size_t i;
    if (!strcmp(name, ".ctor")) return bit_array_ctor(h, vm, o, sig, a, count);
    if (!o->bytes) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count == 1 && (!strcmp(name, "get_Length") || !strcmp(name, "get_Count")) && !strcmp(sig, "()System.Int32")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, o->length);
        return XXEMUL_STATUS_OK;
    }
    if ((count == 2 && (!strcmp(name, "get_Item") || !strcmp(name, "Get")) && !strcmp(sig, "(System.Int32)System.Boolean")) ||
        (count == 3 && (!strcmp(name, "set_Item") || !strcmp(name, "Set")) && !strcmp(sig, "(System.Int32,System.Boolean)System.Void"))) {
        int64_t index;
        if (!integer(a[1], &index)) return XXEMUL_STATUS_DECODE_ERROR;
        if (index < 0 || (uint64_t)index >= o->length) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if (count == 2) *out = value(XXEMUL_DOTNET_VALUE_I4, bit_array_bit(o, (size_t)index));
        else {
            bit_array_write(o, (size_t)index, a[2].bits != 0);
            ++o->index;
        }
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && !strcmp(name, "SetAll") && !strcmp(sig, "(System.Boolean)System.Void")) {
        memset(o->bytes, a[1].bits ? 0xff : 0, o->capacity);
        ++o->index;
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "Not") && !strcmp(sig, "()System.Collections.BitArray")) {
        for (i = 0; i < o->capacity; ++i) o->bytes[i] = (uint8_t)~o->bytes[i];
        ++o->index;
        *out = a[0];
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && (!strcmp(name, "And") || !strcmp(name, "Or") || !strcmp(name, "Xor")) &&
        !strcmp(sig, "(System.Collections.BitArray)System.Collections.BitArray")) {
        bcl_object *other;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        other = lookup(h, vm, (uint32_t)a[1].bits);
        if (!other || other->kind != BCL_UTILITY || other->channel != BCL_BIT_ARRAY || !other->bytes)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (o->length != other->length) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        if (name[0] == 'A') for (i = 0; i < o->capacity; ++i) o->bytes[i] &= other->bytes[i];
        else if (name[0] == 'O') for (i = 0; i < o->capacity; ++i) o->bytes[i] |= other->bytes[i];
        else for (i = 0; i < o->capacity; ++i) o->bytes[i] ^= other->bytes[i];
        ++o->index;
        *out = a[0];
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "GetEnumerator") && !strcmp(sig, "()System.Collections.IEnumerator")) {
        bcl_object *enumerator;
        xxemul_status status = new_host_object(h, vm, "System.Collections.BitArray+BitArrayEnumeratorSimple", BCL_UTILITY, &enumerator);
        if (status != XXEMUL_STATUS_OK) return status;
        enumerator->channel = BCL_BIT_ARRAY_ENUMERATOR;
        enumerator->source = o->reference;
        enumerator->index = o->index;
        *out = object_value(enumerator->reference);
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status bit_array_enum_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *enumerator,
                                         const xxemul_dotnet_method_info *m, xxemul_dotnet_value *out)
{
    bcl_object *source = lookup(h, vm, enumerator->source);
    if (!source || source->kind != BCL_UTILITY || source->channel != BCL_BIT_ARRAY || !source->bytes)
        return XXEMUL_STATUS_INVALID_IMAGE;
    if (!strcmp(m->name, "get_Current") && !strcmp(m->signature, "()System.Object")) {
        uint32_t reference;
        xxemul_status status;
        if (!enumerator->position || enumerator->position > source->length)
            return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        status = xxemul_dotnet_vm_box(vm, "System.Boolean", value(XXEMUL_DOTNET_VALUE_I4, enumerator->decoded), &reference);
        if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
        return status;
    }
    if (!strcmp(m->name, "MoveNext") && !strcmp(m->signature, "()System.Boolean")) {
        if (enumerator->index != source->index) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        if (enumerator->position < source->length) enumerator->decoded = bit_array_bit(source, enumerator->position++);
        else enumerator->position = source->length + 1;
        *out = value(XXEMUL_DOTNET_VALUE_I4, enumerator->position <= source->length);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(m->name, "Reset") && !strcmp(m->signature, "()System.Void")) {
        if (enumerator->index != source->index) return xxemul_dotnet_vm_raise_type(vm, "System.InvalidOperationException");
        enumerator->position = 0;
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status string_reader_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                         const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                         size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    const uint16_t *units = (const uint16_t *)o->bytes;
    if (count == 2 && !strcmp(name, ".ctor") &&
        !strcmp(sig, "(System.String)System.Void")) {
        everyday_text text;
        xxemul_status status;
        if (units || o->closed) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        status = everyday_read_text(h, vm, a[1], &text);
        if (status != XXEMUL_STATUS_OK) return status;
        o->bytes = (uint8_t *)text.units;
        o->capacity = text.bytes;
        o->length = text.length;
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && (!strcmp(name, "Close") || !strcmp(name, "Dispose")) && !strcmp(sig, "()System.Void")) {
        host_free(h, o->bytes, o->capacity);
        o->bytes = NULL;
        o->capacity = 0;
        o->closed = 1;
        return XXEMUL_STATUS_OK;
    }
    if (count == 4 && (!strcmp(name, "Read") || !strcmp(name, "ReadBlock")) &&
        !strcmp(sig, "(System.Char[],System.Int32,System.Int32)System.Int32")) {
        uint32_t buffer = (uint32_t)a[1].bits;
        int64_t start, size;
        size_t length, copied, i;
        xxemul_status status;
        if (!buffer) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (!integer(a[2], &start) || !integer(a[3], &size)) return XXEMUL_STATUS_DECODE_ERROR;
        if (start < 0 || size < 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        status = xxemul_dotnet_vm_array_length(vm, buffer, &length);
        if (status != XXEMUL_STATUS_OK) return status;
        if ((uint64_t)start > length || (uint64_t)size > length - (size_t)start)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        if (!units) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        copied = o->length - o->position;
        if (copied > (size_t)size) copied = (size_t)size;
        for (i = 0; i < copied; ++i) {
            status = xxemul_dotnet_vm_array_set(vm, buffer, (size_t)start + i, value(XXEMUL_DOTNET_VALUE_I4, units[o->position + i]));
            if (status != XXEMUL_STATUS_OK) return status;
        }
        o->position += copied;
        *out = value(XXEMUL_DOTNET_VALUE_I4, copied);
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && (!strcmp(name, "Peek") || !strcmp(name, "Read")) && !strcmp(sig, "()System.Int32")) {
        if (!units) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        if (o->position == o->length) *out = value(XXEMUL_DOTNET_VALUE_I4, UINT32_MAX);
        else {
            *out = value(XXEMUL_DOTNET_VALUE_I4, units[o->position]);
            if (name[0] == 'R') ++o->position;
        }
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && (!strcmp(name, "ReadLine") || !strcmp(name, "ReadToEnd")) && !strcmp(sig, "()System.String")) {
        size_t end, next;
        int line = !strcmp(name, "ReadLine");
        xxemul_status status;
        if (!units) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        if (line && o->position == o->length) {
            *out = object_value(0);
            return XXEMUL_STATUS_OK;
        }
        end = line ? o->position : o->length;
        while (end < o->length && units[end] != '\r' && units[end] != '\n') ++end;
        next = end;
        if (next < o->length) {
            if (units[next++] == '\r' && next < o->length && units[next] == '\n') ++next;
        }
        status = units_to_text(h, vm, units + o->position, end - o->position, out);
        if (status == XXEMUL_STATUS_OK) o->position = next;
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static xxemul_status builder_storage(xxemul_dotnet_bcl_host *h, bcl_object *o, size_t capacity)
{
    size_t old = o->bytes ? (o->capacity ? o->capacity : 1) : 0, bytes, charged;
    uint8_t *buffer;
    if (capacity > SIZE_MAX / sizeof(uint16_t)) return XXEMUL_STATUS_LIMIT_REACHED;
    bytes = capacity * sizeof(uint16_t);
    charged = bytes ? bytes : 1;
    if (o->bytes && bytes == o->capacity) return XXEMUL_STATUS_OK;
    if (charged > h->config.max_native_bytes - h->native_bytes + old) return XXEMUL_STATUS_LIMIT_REACHED;
    buffer = realloc(o->bytes, charged);
    if (!buffer) return XXEMUL_STATUS_OUT_OF_MEMORY;
    h->native_bytes = h->native_bytes - old + charged;
    o->bytes = buffer;
    o->capacity = bytes;
    return XXEMUL_STATUS_OK;
}

static xxemul_status builder_capacity(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o, size_t capacity)
{
    if (capacity < o->length || capacity > o->position)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    return builder_storage(h, o, capacity);
}

/* The CLR checks the largest capacity only when it adds a block, and the
 * block may reach past it: later text that fits is taken without a check. */
static xxemul_status builder_reserve(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o, size_t length)
{
    size_t capacity = o->capacity / sizeof(uint16_t), growth;
    if (length <= capacity) return XXEMUL_STATUS_OK;
    if (length > o->position) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    growth = capacity > 8000 ? 8000 : capacity; /* the new block: as long as all before it, 8000 at most */
    if (growth < length - capacity) growth = length - capacity;
    return builder_storage(h, o, capacity + growth);
}

static xxemul_status builder_insert_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o, size_t index,
                                         const char *text, size_t bytes)
{
    utf16_reader reader = {(const unsigned char *)text, 0, bytes, 0}, scan = reader;
    uint16_t *units, unit;
    size_t length = 0, i;
    int step, refused = 0;
    xxemul_status status;
    for (i = 0; i < bytes && (uint8_t)text[i] < 128; ++i) {}
    if (i == bytes) length = bytes;
    else {
        while ((step = utf16_next(&scan, &unit)) > 0) ++length;
        if (step < 0) return XXEMUL_STATUS_DECODE_ERROR;
    }
    if (!length) return XXEMUL_STATUS_OK;
    if (o->length + length > o->position && (index != o->length || o->length + length > o->capacity / sizeof(uint16_t))) {
        /* An append fills its block before the CLR refuses the next one. */
        if (index != o->length || o->length >= o->capacity / sizeof(uint16_t))
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        length = o->capacity / sizeof(uint16_t) - o->length;
        refused = 1;
    }
    status = builder_reserve(h, vm, o, o->length + length);
    if (status != XXEMUL_STATUS_OK) return status;
    units = (uint16_t *)o->bytes;
    if (index != o->length) memmove(units + index + length, units + index, (o->length - index) * sizeof(*units));
    if (i == bytes) {
        for (i = 0; i < length; ++i) units[index + i] = (uint8_t)text[i];
    } else {
        for (i = 0; i < length; ++i) (void)utf16_next(&reader, &units[index + i]);
    }
    o->length += length;
    return refused ? xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException") : XXEMUL_STATUS_OK;
}

static xxemul_status builder_create(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                    const xxemul_dotnet_value *a, size_t count)
{
    int64_t capacity = 16, maximum = INT32_MAX;
    const char *text = NULL;
    size_t length = 0;
    xxemul_status status;
    if (o->bytes || !count || count > 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (count > 1) {
        if (a[1].kind == XXEMUL_DOTNET_VALUE_I4) {
            if (!integer(a[1], &capacity) || (count == 3 && !integer(a[2], &maximum))) return XXEMUL_STATUS_DECODE_ERROR;
        } else {
            text = get_string(vm, a[1], &length);
            if (count == 3 && !integer(a[2], &capacity)) return XXEMUL_STATUS_DECODE_ERROR;
        }
    }
    if (capacity < 0 || maximum < 1 || capacity > maximum)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    o->position = (size_t)maximum;
    if (!capacity) capacity = maximum < 16 ? maximum : 16;
    if (text) {
        size_t units = xxemul_dotnet_vm_string_units(vm, (uint32_t)a[1].bits, NULL);
        if (units > (size_t)capacity) capacity = (int64_t)units;
    }
    status = builder_capacity(h, vm, o, (size_t)capacity);
    if (status == XXEMUL_STATUS_OK && text) status = builder_insert_text(h, vm, o, 0, text, length);
    return status;
}

static xxemul_status builder_append(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                    const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count)
{
    xxemul_status status = XXEMUL_STATUS_OK;
    int line = !strcmp(m->name, "AppendLine");
    if (count >= 2 && !strncmp(m->signature, "(System.Char", sizeof("(System.Char") - 1) && a[1].kind == XXEMUL_DOTNET_VALUE_I4) {
        int64_t amount = 1;
        size_t i;
        if (count > 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (count == 3 && (!integer(a[2], &amount) || amount < 0)) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if (o->length + (uint64_t)amount > o->position && o->length + (uint64_t)amount > o->capacity / sizeof(uint16_t)) {
            amount = (int64_t)(o->capacity / sizeof(uint16_t) - o->length); /* its block is filled first */
            status = xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        } else status = builder_reserve(h, vm, o, o->length + (size_t)amount);
        if (status != XXEMUL_STATUS_OK && !amount) return status;
        if (status != XXEMUL_STATUS_OK && o->length + (size_t)amount > o->capacity / sizeof(uint16_t)) return status;
        for (i = 0; i < (size_t)amount; ++i) ((uint16_t *)o->bytes)[o->length + i] = (uint16_t)a[1].bits;
        o->length += (size_t)amount;
    } else if (count == 2) {
        size_t length = 0;
        char *owned = NULL;
        const char *text = get_string(vm, a[1], &length);
        if (!text && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
            if (a[1].bits && strcmp(m->signature, "(System.Object)System.Text.StringBuilder")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = stringify(h, vm, a[1], &owned, &length);
        } else if (!text) {
            char type[64];
            const char *end = strchr(m->signature, ')');
            size_t size = end ? (size_t)(end - m->signature) : 0;
            uint8_t primitive;
            if (size < 2 || size > sizeof(type)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            memcpy(type, m->signature + 1, size - 1);
            type[size - 1] = 0;
            primitive = xxemul_dotnet_primitive_type(type);
            if (!primitive) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            status = primitive_string(h, vm, primitive, a[1], 0, NULL, 0, &owned, &length);
        }
        if (status == XXEMUL_STATUS_OK) status = builder_insert_text(h, vm, o, o->length, owned ? owned : text, length);
        if (owned) host_free(h, owned, length + 1);
    } else if (count != 1 || !line) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (status == XXEMUL_STATUS_OK && line) status = builder_insert_text(h, vm, o, o->length, "\r\n", 2);
    return status;
}

static xxemul_status builder_replace(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                      xxemul_dotnet_value old_value, xxemul_dotnet_value new_value)
{
    everyday_text old_text = {0}, new_text = {0};
    size_t i = 0, at = 0, length = o->length, matches = 0, bytes = 0;
    uint16_t *units = (uint16_t *)o->bytes, *copy = NULL;
    const uint16_t *source;
    xxemul_status status;
    if (!old_value.bits)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "oldValue");
    status = everyday_read_text(h, vm, old_value, &old_text);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!old_text.length) {
        status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentException", "String cannot be of zero length.", "oldValue");
        goto done;
    }
    if (new_value.bits) {
        status = everyday_read_text(h, vm, new_value, &new_text);
        if (status != XXEMUL_STATUS_OK) goto done;
    }
    while (old_text.length <= o->length - i) {
        if (!memcmp(units + i, old_text.units, old_text.length * sizeof(*units))) {
            ++matches;
            i += old_text.length;
        } else ++i;
    }
    if (!matches) goto done;
    if (new_text.length > old_text.length) {
        size_t growth = new_text.length - old_text.length;
        if (matches > (o->position - length) / growth) {
            status = xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentOutOfRangeException",
                "The length cannot be greater than the capacity.", "requiredLength");
            goto done;
        }
        length += matches * growth;
        bytes = o->length * sizeof(*units);
        copy = host_alloc(h, bytes);
        if (!copy) {
            status = XXEMUL_STATUS_LIMIT_REACHED;
            goto done;
        }
        memcpy(copy, units, bytes);
        status = builder_reserve(h, vm, o, length);
        if (status != XXEMUL_STATUS_OK) goto done;
        units = (uint16_t *)o->bytes;
    }
    /* A forward pass may reuse the buffer only when it cannot overwrite
     * characters that have not yet been searched. */
    source = copy ? copy : units;
    for (i = 0; i < o->length;) {
        if (old_text.length <= o->length - i &&
            !memcmp(source + i, old_text.units, old_text.length * sizeof(*units))) {
            if (new_text.length) memcpy(units + at, new_text.units, new_text.length * sizeof(*units));
            i += old_text.length;
            at += new_text.length;
        } else units[at++] = source[i++];
    }
    o->length = at;
done:
    host_free(h, old_text.units, old_text.bytes);
    host_free(h, new_text.units, new_text.bytes);
    host_free(h, copy, bytes);
    return status;
}

static xxemul_status builder_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                  const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                  size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *text;
    size_t length, i;
    int64_t index = 0, amount = (int64_t)o->length;
    xxemul_status status = XXEMUL_STATUS_OK;
    uint16_t *units = (uint16_t *)o->bytes;
    if (!strcmp(name, ".ctor")) return builder_create(h, vm, o, a, count);
    if (!units || !count) return XXEMUL_STATUS_INVALID_IMAGE;
    if (!strcmp(name, "ToString") && (count == 1 || count == 3)) {
        if (count == 3 && (!integer(a[1], &index) || !integer(a[2], &amount))) return XXEMUL_STATUS_DECODE_ERROR;
        if (index < 0 || amount < 0 || (uint64_t)index + (uint64_t)amount > o->length)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        return units_to_text(h, vm, units + index, (size_t)amount, out);
    }
    if (count == 1 && (!strcmp(name, "get_Length") || !strcmp(name, "get_Capacity") || !strcmp(name, "get_MaxCapacity"))) {
        length = !strcmp(name, "get_Length") ? o->length : !strcmp(name, "get_Capacity") ? o->capacity / sizeof(uint16_t) : o->position;
        *out = value(XXEMUL_DOTNET_VALUE_I4, length);
        return XXEMUL_STATUS_OK;
    }
    if (count == 2 && (!strcmp(name, "set_Capacity") || !strcmp(name, "EnsureCapacity") || !strcmp(name, "set_Length"))) {
        if (!integer(a[1], &index) || index < 0) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        if (!strcmp(name, "set_Capacity")) return builder_capacity(h, vm, o, (size_t)index);
        if (!strcmp(name, "EnsureCapacity"))
            status = (size_t)index > o->capacity / sizeof(uint16_t) ? builder_capacity(h, vm, o, (size_t)index) : XXEMUL_STATUS_OK;
        else status = builder_reserve(h, vm, o, (size_t)index);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!strcmp(name, "EnsureCapacity")) *out = value(XXEMUL_DOTNET_VALUE_I4, o->capacity / sizeof(uint16_t));
        else {
            if ((size_t)index > o->length)
                memset((uint16_t *)o->bytes + o->length, 0, ((size_t)index - o->length) * sizeof(uint16_t));
            o->length = (size_t)index;
        }
        return XXEMUL_STATUS_OK;
    }
    if ((count == 2 && !strcmp(name, "get_Chars")) || (count == 3 && !strcmp(name, "set_Chars"))) {
        if (!integer(a[1], &index) || index < 0 || (uint64_t)index >= o->length)
            return xxemul_dotnet_vm_raise_type(vm, count == 2 ? "System.IndexOutOfRangeException" : "System.ArgumentOutOfRangeException");
        if (count == 2) *out = value(XXEMUL_DOTNET_VALUE_I4, units[index]);
        else units[index] = (uint16_t)a[2].bits;
        return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "Clear")) o->length = 0;
    else if (count == 3 && !strcmp(name, "Remove")) {
        if (!integer(a[1], &index) || !integer(a[2], &amount) || index < 0 || amount < 0 ||
            (uint64_t)index + (uint64_t)amount > o->length) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        o->length -= (size_t)amount;
        memmove(units + index, units + index + amount, (o->length - (size_t)index) * sizeof(*units));
    } else if (count == 3 && !strcmp(name, "Replace") && !strcmp(m->signature, "(System.Char,System.Char)System.Text.StringBuilder")) {
        for (i = 0; i < o->length; ++i)
            if (units[i] == (uint16_t)a[1].bits) units[i] = (uint16_t)a[2].bits;
    } else if (count == 3 && !strcmp(name, "Replace") && !strcmp(m->signature, "(System.String,System.String)System.Text.StringBuilder")) {
        status = builder_replace(h, vm, o, a[1], a[2]);
    } else if (count == 3 && !strcmp(name, "Insert") && !strcmp(m->signature, "(System.Int32,System.String)System.Text.StringBuilder")) {
        if (!integer(a[1], &index) || index < 0 || (uint64_t)index > o->length)
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        text = get_string(vm, a[2], &length);
        if (text) status = builder_insert_text(h, vm, o, (size_t)index, text, length);
    } else if (!strcmp(name, "Append") || !strcmp(name, "AppendLine")) status = builder_append(h, vm, o, m, a, count);
    else if (!strcmp(name, "AppendFormat") && count >= 3) {
        xxemul_dotnet_value formatted;
        status = composite_format(h, vm, m->signature, a + 1, count - 1, &formatted);
        if (status != XXEMUL_STATUS_OK) return status;
        text = get_string(vm, formatted, &length);
        if (!text) return XXEMUL_STATUS_DECODE_ERROR;
        status = builder_insert_text(h, vm, o, o->length, text, length);
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (status == XXEMUL_STATUS_OK) *out = object_value(o->reference);
    return status;
}

static int builder_bound_call(xxemul_dotnet_vm *vm, bcl_object *o, unsigned name, const xxemul_dotnet_value *a,
                              size_t count, xxemul_dotnet_value *out)
{
    uint16_t *units = (uint16_t *)o->bytes;
    size_t index, capacity = o->capacity / sizeof(*units);
    if (name == BUILDER_BOUND_LENGTH && count == 1) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, o->length);
        return 1;
    }
    if (count != 2) return 0;
    if (name == BUILDER_BOUND_CHAR) {
        index = (uint32_t)a[1].bits;
        if (index >= o->length) return 0;
        *out = value(XXEMUL_DOTNET_VALUE_I4, units[index]);
        return 1;
    }
    if (name == BUILDER_BOUND_SET_LENGTH) {
        if (a[1].bits) return 0;
        o->length = 0;
        return 1;
    }
    if (name == BUILDER_BOUND_APPEND_CHAR) {
        if (o->length >= capacity) return 0;
        units[o->length++] = (uint16_t)a[1].bits;
    } else if (name == BUILDER_BOUND_APPEND_STRING) {
        const char *text;
        size_t length;
        int ascii;
        if (a[1].bits) {
            text = get_string(vm, a[1], &length);
            if (!text || length > capacity - o->length) return 0;
            (void)xxemul_dotnet_vm_string_units(vm, (uint32_t)a[1].bits, &ascii);
            if (!ascii) return 0;
            for (index = 0; index < length; ++index) units[o->length + index] = (uint8_t)text[index];
            o->length += length;
        }
    } else return 0;
    *out = object_value(o->reference);
    return 1;
}

static xxemul_status string_writer_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o,
                                        const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                        size_t count, xxemul_dotnet_value *out)
{
    const char *name = m->name, *sig = m->signature;
    int line = !strcmp(name, "WriteLine");
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!strcmp(name, ".ctor") &&
        ((count == 1 && !strcmp(sig, "()System.Void")) ||
         (count == 2 && !strcmp(sig, "(System.IFormatProvider)System.Void") && bcl_invariant_provider(h, vm, a[1])))) {
        o->source = count == 2 ? (uint32_t)a[1].bits : 0;
        return builder_create(h, vm, o, a, 1);
    }
    if (count == 1 && !strcmp(sig, "()System.Void")) {
        if (!strcmp(name, "Close") || !strcmp(name, "Dispose")) {
            o->closed = 1;
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "Flush")) return XXEMUL_STATUS_OK;
    }
    if (count == 1 && !strcmp(name, "ToString") && !strcmp(sig, "()System.String"))
        return units_to_text(h, vm, (uint16_t *)o->bytes, o->length, out);
    if (count == 1 && !strcmp(name, "get_FormatProvider") && !strcmp(sig, "()System.IFormatProvider") && o->source) {
        *out = object_value(o->source);
        return XXEMUL_STATUS_OK;
    }
    if (!line && strcmp(name, "Write")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (o->closed) return xxemul_dotnet_vm_raise_detail(vm, "System.ObjectDisposedException", "Cannot write to a closed TextWriter.", NULL);
    if (count > 2) {
        const char *text;
        size_t bytes;
        xxemul_dotnet_value formatted;
        if (strncmp(sig, "(System.String,System.Object", sizeof("(System.String,System.Object") - 1))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        if (o->source) {
            xxemul_dotnet_value arguments[6] = {object_value(o->source)};
            char signature[148];
            if (count > sizeof(arguments) / sizeof(*arguments)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            memcpy(arguments + 1, a + 1, (count - 1) * sizeof(*a));
            snprintf(signature, sizeof(signature), "(System.IFormatProvider,%s", sig + 1);
            status = composite_format(h, vm, signature, arguments, count, &formatted);
        } else status = composite_format(h, vm, sig, a + 1, count - 1, &formatted);
        if (status != XXEMUL_STATUS_OK) return status;
        text = get_string(vm, formatted, &bytes);
        if (!text) return XXEMUL_STATUS_DECODE_ERROR;
        status = builder_insert_text(h, vm, o, o->length, text, bytes);
    } else if (count == 2) {
        xxemul_dotnet_method_info append = *m;
        append.name = "Append";
        if (!strcmp(sig, "(System.Object)System.Void")) append.signature = "(System.Object)System.Text.StringBuilder";
        status = builder_append(h, vm, o, &append, a, count);
    } else if (!line) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (status == XXEMUL_STATUS_OK && line) status = builder_insert_text(h, vm, o, o->length, "\r\n", 2);
    return status;
}

static xxemul_status bcl_utility_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out, int *handled)
{
    unsigned channel;
    bcl_object *o = NULL;
    *handled = 1;
    if (!strcmp(m->type_name, "System.DateTime")) return datetime_call(h, vm, m, a, count, out);
    if (!strcmp(m->type_name, "System.TimeSpan")) return timespan_call(h, vm, m, a, count, out);
    if (!strcmp(m->type_name, "System.Text.StringBuilder")) channel = BCL_BUILDER;
    else if (!strcmp(m->type_name, "System.Random")) channel = BCL_RANDOM;
    else if (!strcmp(m->type_name, "System.Diagnostics.Stopwatch")) channel = BCL_STOPWATCH;
    else if (!strcmp(m->type_name, "System.Collections.BitArray")) channel = BCL_BIT_ARRAY;
    else if (!strcmp(m->type_name, "System.IO.StringReader")) channel = BCL_STRING_READER;
    else if (!strcmp(m->type_name, "System.IO.StringWriter")) channel = BCL_STRING_WRITER;
    else if (count && m->has_this && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
             (!strcmp(m->type_name, "System.IO.TextReader") || !strcmp(m->type_name, "System.IO.TextWriter") ||
              !strcmp(m->type_name, "System.IDisposable"))) {
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (o && o->kind == BCL_UTILITY && o->channel == BCL_STRING_READER)
            return string_reader_call(h, vm, o, m, a, count, out);
        if (o && o->kind == BCL_UTILITY && o->channel == BCL_STRING_WRITER)
            return string_writer_call(h, vm, o, m, a, count, out);
        *handled = 0;
        return XXEMUL_STATUS_OK;
    }
    else if (count && m->has_this && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
             (!strcmp(m->type_name, "System.Collections.IEnumerator") || !strcmp(m->type_name, "System.Collections.IEnumerable") ||
              !strcmp(m->type_name, "System.Collections.ICollection"))) {
        o = lookup(h, vm, (uint32_t)a[0].bits);
        if (o && o->kind == BCL_UTILITY && o->channel == BCL_BIT_ARRAY)
            return bit_array_call(h, vm, o, m, a, count, out);
        if (o && o->kind == BCL_UTILITY && o->channel == BCL_BIT_ARRAY_ENUMERATOR && count == 1)
            return bit_array_enum_call(h, vm, o, m, out);
        *handled = 0;
        return XXEMUL_STATUS_OK;
    }
    else {
        *handled = 0;
        return XXEMUL_STATUS_OK;
    }
    if (count && m->has_this && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        if (!strcmp(m->name, ".ctor")) {
            o = attach(h, vm, (uint32_t)a[0].bits, BCL_UTILITY);
            if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
            o->channel = channel;
        } else o = lookup(h, vm, (uint32_t)a[0].bits);
        if (!o || o->kind != BCL_UTILITY || o->channel != channel) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (channel == BCL_STOPWATCH) return stopwatch_call(h, vm, o, m, count, out);
    if (!o) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (channel == BCL_RANDOM) return random_call(h, vm, o, m, a, count, out);
    if (channel == BCL_BIT_ARRAY) return bit_array_call(h, vm, o, m, a, count, out);
    if (channel == BCL_STRING_READER) return string_reader_call(h, vm, o, m, a, count, out);
    if (channel == BCL_STRING_WRITER) return string_writer_call(h, vm, o, m, a, count, out);
    return builder_call(h, vm, o, m, a, count, out);
}

static xxemul_status bcl_builder_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, char **text, size_t *length)
{
    bcl_object *o = lookup(h, vm, reference);
    xxemul_dotnet_value result;
    const char *encoded;
    xxemul_status status;
    if (!o || o->kind != BCL_UTILITY || (o->channel != BCL_BUILDER && o->channel != BCL_STRING_WRITER))
        return XXEMUL_STATUS_INVALID_IMAGE;
    status = units_to_text(h, vm, (const uint16_t *)o->bytes, o->length, &result);
    if (status != XXEMUL_STATUS_OK) return status;
    encoded = get_string(vm, result, length);
    if (!encoded) return XXEMUL_STATUS_DECODE_ERROR;
    *text = host_string(h, encoded, *length);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}
