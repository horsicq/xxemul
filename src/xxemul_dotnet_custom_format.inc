/* SPDX-License-Identifier: MIT */

static xxemul_status format_append(xxemul_dotnet_bcl_host *, bcl_object *, const char *, size_t, size_t, int);

typedef struct custom_output {
    xxemul_dotnet_bcl_host *host;
    xxemul_status status;
    bcl_object buffer;
} custom_output;

static void custom_append(custom_output *out, const char *part, size_t length)
{
    if (out->status == XXEMUL_STATUS_OK) out->status = format_append(out->host, &out->buffer, part, length, 0, 0);
}

static xxemul_status custom_finish(custom_output *out, char **text, size_t *size)
{
    if (out->status == XXEMUL_STATUS_OK) {
        *size = out->buffer.length;
        *text = host_string(out->host, *size ? (const char *)out->buffer.bytes : "", *size);
        if (!*text) out->status = XXEMUL_STATUS_LIMIT_REACHED;
    }
    host_free(out->host, out->buffer.bytes, out->buffer.capacity);
    return out->status;
}

enum { NUMERIC_PER_MILLE = 256, NUMERIC_EXPONENT };

/* Return a format character, or zero and the literal span. Both passes
 * must skip quoted and escaped punctuation, including section separators. */
static int numeric_token(const char *format, size_t length, size_t *at, const char **literal, size_t *bytes)
{
    char c = format[(*at)++];
    *literal = format + *at - 1;
    *bytes = 1;
    if (c == '\'' || c == '"') {
        size_t begin = *at;
        while (*at < length && format[*at] != c) ++*at;
        *literal = format + begin;
        *bytes = *at - begin;
        if (*at < length) ++*at;
        return 0;
    }
    if (c == '\\') {
        *literal = format + *at;
        *bytes = *at < length;
        *at += *bytes;
        return 0;
    }
    if ((unsigned char)c == 0xe2 && length - *at >= 2 && !memcmp(format + *at, "\x80\xb0", 2)) {
        *at += 2;
        *bytes = 3;
        return NUMERIC_PER_MILLE;
    }
    if (c == 'E' || c == 'e') {
        size_t first = *at;
        if (first < length && (format[first] == '+' || format[first] == '-')) ++first;
        if (first < length && format[first] == '0') {
            do { ++first; } while (first < length && format[first] == '0');
            *bytes += first - *at;
            *at = first;
            return NUMERIC_EXPONENT;
        }
    }
    return (unsigned char)c;
}

typedef struct numeric_section {
    size_t begin, end;
    int whole, required_whole, fraction, required_fraction, scale, commas, group, scientific;
} numeric_section;

static void numeric_whole_digit(custom_output *out, const primitive_digits *number, int place, int group, const number_culture *culture)
{
    char digit = primitive_digit(number, number->scale - place);
    custom_append(out, &digit, 1);
    if (group && place > 1 && number_boundary(&culture->sizes, place - 1)) custom_append(out, culture->group, strlen(culture->group));
}

static xxemul_status primitive_custom_format(xxemul_dotnet_bcl_host *h, const number_culture *culture, const char *format, size_t length,
                                            primitive_digits number, char **text, size_t *size)
{
    numeric_section sections[3] = {{0}}, *section = sections;
    custom_output out = {.host = h};
    size_t at = 0, bytes;
    const char *literal;
    int point = 0, fraction, exponent = 0, place, first = 1;
    /* Bound scaled digit indices and rounding positions even on 32-bit hosts. */
    if (length > (INT_MAX - 512) / 8) return XXEMUL_STATUS_LIMIT_REACHED;
    while (at < length) {
        size_t pos = at;
        int c = numeric_token(format, length, &at, &literal, &bytes);
        if (c == ';') {
            section->end = pos;
            if (section == sections + 2) break;
            (++section)->begin = at;
            point = 0;
        } else if (c == '.') point = 1;
        else if (c == '%' || c == NUMERIC_PER_MILLE) section->scale += c == '%' ? 2 : 3;
        else if (c == ',' && !point && section->whole) ++section->commas;
        else if (c == NUMERIC_EXPONENT) section->scientific = 1;
        else if (c == '#' || c == '0') {
            if (point) {
                ++section->fraction;
                if (c == '0') section->required_fraction = section->fraction;
            } else {
                if (section->commas) section->group = 1;
                section->commas = 0;
                ++section->whole;
                if (c == '0' || section->required_whole) ++section->required_whole;
            }
        }
    }
    if (at == length && !section->end) section->end = at;
    section = number.negative && sections[1].end > sections[1].begin ? sections + 1 : sections;
    number.scale += section->scale - 3 * section->commas;
    primitive_round_digits(&number, (section->scientific ? section->whole : number.scale) + section->fraction);
    /* Rounding to zero can select a different section from the original sign. */
    if (!number.count) section = sections[2].end > sections[2].begin ? sections + 2 : sections;
    if (section == sections && number.negative) custom_append(&out, culture->negative, strlen(culture->negative));
    if (number.count && section->scientific) {
        exponent = number.scale - section->whole;
        number.scale = section->whole;
    }
    /* A zero with an exponent fills all places before the point. */
    if (!number.count && section->scientific) section->required_whole = section->whole;
    fraction = number.count - number.scale;
    if (fraction < section->required_fraction) fraction = section->required_fraction;
    if (fraction > section->fraction) fraction = section->fraction;
    place = section->whole;
    point = 0;
    at = section->begin;
    while (at < section->end && out.status == XXEMUL_STATUS_OK) {
        int c = numeric_token(format, section->end, &at, &literal, &bytes);
        if (first && (c == '#' || c == '0' || c == '.')) {
            int extra;
            for (extra = number.scale; extra > place && out.status == XXEMUL_STATUS_OK; --extra)
                numeric_whole_digit(&out, &number, extra, section->group, culture);
            first = 0;
        }
        if (c == '0' || c == '#') {
            if (point) {
                if (-place < fraction) {
                    char digit = primitive_digit(&number, number.scale - place);
                    custom_append(&out, &digit, 1);
                }
            } else if (place <= number.scale || place <= section->required_whole)
                numeric_whole_digit(&out, &number, place, section->group, culture);
            --place;
        } else if (c == '.') {
            if (!point && fraction) custom_append(&out, culture->point, strlen(culture->point));
            point = 1;
        } else if (c == NUMERIC_EXPONENT) {
            char power[48];
            int width = (int)bytes - 1 - (literal[1] == '+' || literal[1] == '-');
            int written = snprintf(power, sizeof(power), "%c%s%0*d", literal[0],
                                   exponent < 0 ? culture->negative : literal[1] == '+' ? culture->positive : "",
                                   width > 10 ? 10 : width, abs(exponent));
            if (written < 0 || (size_t)written >= sizeof(power)) out.status = XXEMUL_STATUS_DECODE_ERROR;
            else custom_append(&out, power, (size_t)written);
        } else if (c == '%') custom_append(&out, culture->percent, strlen(culture->percent));
        else if (c == NUMERIC_PER_MILLE) custom_append(&out, culture->per_mille, strlen(culture->per_mille));
        else if (c != ',') custom_append(&out, literal, bytes);
    }
    return custom_finish(&out, text, size);
}
