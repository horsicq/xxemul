/* Move the complete Automation date range forward by five Gregorian
 * cycles to reuse the FILETIME calendar, including for years before 1601.
 * A whole 400-year cycle also preserves the day of the week. */
static xxemul_status win_variant_time(xxemul_windows *process, const uint64_t *arg, int to_date, uint64_t *result)
{
    const int epoch = (int)win_calendar_first_day(3900u) - 2; /* 1899-12-30 */
    uint8_t st[16];
    *result = 0u;
    if (to_date) {
        if (!arg[0] || !arg[1] || !win_read(process, arg[0], st, sizeof(st))) return XXEMUL_STATUS_OK;
        unsigned year = win_le16(st), month = win_le16(st + 2u), day = win_le16(st + 6u);
        unsigned hour = win_le16(st + 8u), minute = win_le16(st + 10u), second = win_le16(st + 12u);
        if (year < 100u || year > 9999u || month < 1u || month > 12u || day > 31u ||
            hour > 23u || minute > 59u || second > 59u) return XXEMUL_STATUS_OK;
        year += 2000u;
        const unsigned start = win_calendar_first_day(year);
        const unsigned leap = win_calendar_first_day(year + 1u) - start - 365u;
        /* Day zero means the last day of the previous month. Excess
         * days in a short month roll into the next month. */
        const int days = (int)(start + win_calendar_month_day(month, leap) + day) - 1 - epoch;
        if (days < -657434 || days > 2958465) return XXEMUL_STATUS_OK;
        const double time = (hour * 3600u + minute * 60u + second) / 86400.0;
        const double date = days < 0 ? days - time : days + time;
        *result = win_store(process, arg[1], 8u, win_math_double_bits(date));
    } else {
        const xxemul *emulator = process->emulator;
        uint64_t output, bits;
        if (win_word_size(emulator) == 4u) {
            bits = (uint32_t)arg[0] | (arg[1] << 32);
            output = arg[2];
        } else if (emulator->arch == XXEMUL_ARCH_ARM) {
            bits = win_le64(emulator->arm.v[0]);
            output = arg[0];
        } else {
            bits = win_le64(emulator->x86.xmm[0]);
            output = arg[1];
        }
        const double date = win_math_double(bits);
        if (!output || !(date > -657435.0 && date < 2958466.0)) return XXEMUL_STATUS_OK;
        const int days = (int)date;
        const unsigned seconds = (unsigned)(fabs(date - days) * 86400.0 + 0.5);
        const uint64_t ticks = ((uint64_t)(days + epoch) * 86400u + seconds) * UINT64_C(10000000);
        if (!win_filetime_to_calendar(ticks, st) || win_le16(st) >= 12000u) return XXEMUL_STATUS_OK;
        win_put16(st, (uint16_t)(win_le16(st) - 2000u));
        *result = win_write(process, output, st, sizeof(st));
    }
    return XXEMUL_STATUS_OK;
}
