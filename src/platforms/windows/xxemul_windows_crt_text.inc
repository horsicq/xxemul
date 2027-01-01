/* SPDX-License-Identifier: MIT */

#define WIN_TEXT_INPUT_LIMIT 65536u
#define WIN_TEXT_DIGIT_LIMIT 65536
#define WIN_TEXT_STATIC_SIZE 512u
/* Keep the ecvt/fcvt buffer in guest memory so its lifetime follows the CRT
 * thread and snapshots preserve it without a new saved-state field. */
#define WIN_TEXT_STATIC_OFFSET UINT64_C(0x19400)
#if WIN_TEXT_STATIC_OFFSET + WIN_MAX_THREADS * WIN_TEXT_STATIC_SIZE > WIN_BOOTSTRAP_SEH_OFFSET
#error CRT conversion buffers overlap the bootstrap SEH area
#endif

typedef struct win_text_input {
    union {
        char narrow[64];
#if defined(_WIN32)
        wchar_t wide[64];
#endif
    } local;
    void *data;
    size_t capacity, length, limit;
    uint64_t address, last, leading, remaining;
    uint8_t unit, data_unit;
    xxemul_status status;
    int (*peek)(xxemul_windows *, struct win_text_input *);
    void *context;
} win_text_input;

typedef struct win_text_parse {
    uint64_t bits;
    size_t end;
    uint8_t extended[10];
    int code;
} win_text_parse;

typedef struct win_text_format {
    char *bytes;
    int decimal, sign, code;
    size_t written;
} win_text_format;

static win_math_signature win_math_text_signature(unsigned flags)
{
    win_math_signature sig = {WIN_MATH_F64, {WIN_MATH_PTR}};
    if (flags & WIN_TEXT_FORMAT) {
        const int secure = (flags & WIN_TEXT_SECURE) != 0u;
        const int general = (flags & WIN_TEXT_GENERAL) != 0u;
        sig.result = secure ? WIN_MATH_I32 : WIN_MATH_PTR;
        if (secure) sig.args[1] = WIN_MATH_PTR; /* size_t occupies a guest word. */
        sig.args[secure ? 2 : 0] = WIN_MATH_F64;
        sig.args[secure ? 3 : 1] = WIN_MATH_I32;
        if (!secure || !general) sig.args[secure ? 4 : 2] = WIN_MATH_PTR;
        if (!general) sig.args[secure ? 5 : 3] = WIN_MATH_PTR;
    } else {
        const int store = (flags & WIN_TEXT_STORE) != 0u;
        const int two = store || (flags & WIN_TEXT_END);
        sig.result = store ? WIN_MATH_I32 : (flags & WIN_TEXT_FLOAT) ? WIN_MATH_F32 : WIN_MATH_F64;
        if (two) sig.args[1] = WIN_MATH_PTR;
        if (flags & WIN_TEXT_LOCALE) sig.args[two ? 2 : 1] = WIN_MATH_PTR;
    }
    return sig;
}

static int win_text_peek(xxemul_windows *process, win_text_input *input)
{
    uint64_t value;
    if (input->status != XXEMUL_STATUS_OK) return 0;
    if (!input->remaining) return 0;
    if (input->peek) return input->peek(process, input);
    if (!input->address || input->address > input->last - (input->unit - 1u)) {
        win_guest_memory_fault(process, input->address, input->unit, 0u);
        input->status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if (win_load(process, input->address, input->unit, &value)) {
        return (int)value;
    } else {
        input->status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    return 0;
}

static void win_text_append(win_text_input *input, int character)
{
    unsigned size = 1u;
    if (input->status != XXEMUL_STATUS_OK) return;
    if (input->length == input->capacity) {
        const size_t limit = input->limit ? input->limit : WIN_TEXT_INPUT_LIMIT;
#if defined(_WIN32)
        size = input->data_unit;
#endif
        if (input->length > limit || (character && input->length == limit)) {
            input->status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return;
        }
        size_t capacity = input->capacity * 2u;
        if (capacity > limit + 1u) capacity = limit + 1u;
        void *data;
        if (input->data == &input->local) {
            data = malloc(capacity * size);
            if (data) memcpy(data, input->data, input->length * size);
        } else {
            data = realloc(input->data, capacity * size);
        }
        if (!data) {
            input->status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            return;
        }
        input->data = data;
        input->capacity = capacity;
    }
#if defined(_WIN32)
    if (input->data_unit == 2u) ((wchar_t *)input->data)[input->length++] = (wchar_t)character;
    else
#endif
        ((char *)input->data)[input->length++] = (char)character;
}

static int win_text_take_as(xxemul_windows *process, win_text_input *input, int out_char)
{
    win_text_append(input, out_char);
    input->address += input->unit;
    --input->remaining;
    return win_text_peek(process, input);
}

static int win_text_take(xxemul_windows *process, win_text_input *input, int c)
{
    return win_text_take_as(process, input, c);
}

static int win_text_digit(int c)
{
    return c >= '0' && c <= '9';
}

static int win_text_hex_digit(int c)
{
    return win_text_digit(c) || ((c | 32) >= 'a' && (c | 32) <= 'f');
}

static int win_text_space(int character, int wide, int legacy, int store)
{
    if (win_scan_space(character)) return !(legacy && store && (character == '\v' || character == '\f'));
    if (!wide) return 0;
    return (!legacy && character == 0x85) || character == 0xa0 || character == 0x1680 ||
        (character >= 0x2000 && character <= 0x200a) || character == 0x2028 || character == 0x2029 ||
        character == 0x202f || character == 0x205f || character == 0x3000;
}

static void win_text_legacy_terminator(xxemul_windows *process, win_text_input *input)
{
    /* msvcrt's string converters inspect the whole C string before
     * converting its prefix. Check the suffix a page at a time without
     * retaining it or counting it against the numeric token limit. */
    for (;;) {
        size_t available;
        const uint8_t *page = win_guest_page(process, input->address, 0u, &available);
        if (page && available >= input->unit) {
            available &= ~(size_t)(input->unit - 1u);
            if (input->unit == 1u) {
                if (memchr(page, 0, available)) return;
            } else {
                for (size_t i = 0u; i < available; i += 2u)
                    if (win_le16(page + i) == 0u) return;
            }
            input->address += available;
        } else {
            if (!win_text_peek(process, input)) return;
            input->address += input->unit;
        }
    }
}

/* Collect the grammar's lookahead as well as its accepted prefix. The host
 * conversion still decides where syntax ends and how to round the value. */
static xxemul_status win_text_collect(xxemul_windows *process, int legacy, int scan, int store, win_text_input *input)
{
    int c, hex = 0, have_digit = 0;
    const char point = win_crt_decimal_point(process);
    const uint64_t address = input->address;
    const int wide = input->unit == 2u;
    input->data = &input->local;
    input->capacity = sizeof(input->local.narrow);
    input->length = 0u;
    input->limit = scan ? WIN_MAX_IO : WIN_TEXT_INPUT_LIMIT;
    input->leading = 0u;
    input->data_unit = scan ? 1u : input->unit;
    input->status = XXEMUL_STATUS_OK;
    c = win_text_peek(process, input);
    while (win_text_space(c, wide, legacy, store)) {
        input->address += input->unit;
        --input->remaining;
        c = win_text_peek(process, input);
    }
    input->leading = (input->address - address) / input->unit;
    if (c == '+' || c == '-') c = win_text_take(process, input, c);
    if (!legacy && ((c | 32) == 'i' || (c | 32) == 'n')) {
        const char *word = (c | 32) == 'i' ? "infinity" : "nan";
        const int nan_word = *word == 'n';
        while (*word && (c | 32) == *word) {
            ++word;
            c = win_text_take(process, input, c);
        }
        if (nan_word && c == '(' && !*word) {
            c = win_text_take(process, input, c);
            while (win_text_digit(c) || c == '_' || ((c | 32) >= 'a' && (c | 32) <= 'z'))
                c = win_text_take(process, input, c);
            if (c == ')') {
                if (scan) c = win_text_take(process, input, c);
                else win_text_append(input, c);
            }
        }
        goto complete;
    }
    if (c == '0') {
        c = win_text_take(process, input, c);
        have_digit = 1;
        if (!legacy && (c | 32) == 'x') {
            hex = 1;
            have_digit = 0;
            c = win_text_take(process, input, c);
        }
    }
    while (hex ? win_text_hex_digit(c) : win_text_digit(c)) {
        have_digit = 1;
        c = win_text_take(process, input, c);
    }
    if (c == point) {
        c = win_text_take_as(process, input, '.');
        while (hex ? win_text_hex_digit(c) : win_text_digit(c)) {
            have_digit = 1;
            c = win_text_take(process, input, c);
        }
    }
    if (have_digit && ((c | 32) == (hex ? 'p' : 'e') || (legacy && (c | 32) == 'd'))) {
        c = win_text_take(process, input, c);
        if (c == '+' || c == '-') c = win_text_take(process, input, c);
        while (win_text_digit(c)) c = win_text_take(process, input, c);
    }
complete:
    if (legacy && !scan && !store && c && input->status == XXEMUL_STATUS_OK) win_text_legacy_terminator(process, input);
    /* A rejected character distinguishes a scanf mismatch from end of input. */
    if (scan && !legacy && c) {
        int rejected = c < 128 ? c : '?';
        if (rejected == '.' && point != '.') rejected = '?';
        win_text_append(input, rejected);
    }
    win_text_append(input, 0);
    return input->status;
}

static xxemul_status win_text_read(xxemul_windows *process, uint64_t address, int wide, int legacy,
                                  uint64_t remaining, int scan, int store, win_text_input *input)
{
    *input = (win_text_input){.address = address, .remaining = remaining, .unit = wide ? 2u : 1u,
                             .last = win_word_size(process->emulator) == 4u ? UINT32_MAX : UINT64_MAX};
    return win_text_collect(process, legacy, scan, store, input);
}

#if defined(_WIN32)
static int win_text_bind(FARPROC entry, void *target, size_t size)
{
    if (!entry || size != sizeof(entry)) return 0;
    memcpy(target, &entry, size);
    return 1;
}

#define WIN_TEXT_BIND(function, field) win_text_bind(module->field, &(function), sizeof(function))

static int win_text_parse_windows(FARPROC entry, _locale_t locale, unsigned flags,
                                  const win_text_input *input, win_text_parse *out)
{
    char *narrow = input->data;
    const wchar_t *wide = input->data;
    if (!entry || !locale) return 0;
    if (flags & WIN_TEXT_STORE) {
        if (flags & WIN_TEXT_EXTENDED) {
            _LDOUBLE value = {0};
            int (__cdecl *call)(_LDOUBLE *, char *, _locale_t);
            _Static_assert(sizeof(value) == sizeof(out->extended), "Windows extended precision ABI");
            memcpy(&call, &entry, sizeof(call));
            out->code = call(&value, narrow, locale);
            memcpy(out->extended, &value, sizeof(value));
        } else if (flags & WIN_TEXT_FLOAT) {
            _CRT_FLOAT value = {0};
            int (__cdecl *call)(_CRT_FLOAT *, const char *, _locale_t);
            memcpy(&call, &entry, sizeof(call));
            out->code = call(&value, narrow, locale);
            out->bits = win_math_float_bits(value.f);
        } else {
            _CRT_DOUBLE value = {0};
            int (__cdecl *call)(_CRT_DOUBLE *, char *, _locale_t);
            memcpy(&call, &entry, sizeof(call));
            out->code = call(&value, narrow, locale);
            out->bits = win_math_double_bits(value.x);
        }
    } else if (flags & WIN_TEXT_WIDE) {
        if (flags & WIN_TEXT_END) {
            wchar_t *end;
            if (flags & WIN_TEXT_FLOAT) {
                float (__cdecl *call)(const wchar_t *, wchar_t **, _locale_t);
                memcpy(&call, &entry, sizeof(call));
                out->bits = win_math_float_bits(call(wide, &end, locale));
            } else {
                double (__cdecl *call)(const wchar_t *, wchar_t **, _locale_t);
                memcpy(&call, &entry, sizeof(call));
                out->bits = win_math_double_bits(call(wide, &end, locale));
            }
            out->end = (size_t)(end - wide);
        } else {
            double (__cdecl *call)(const wchar_t *, _locale_t);
            memcpy(&call, &entry, sizeof(call));
            out->bits = win_math_double_bits(call(wide, locale));
        }
    } else if (flags & WIN_TEXT_END) {
        char *end;
        if (flags & WIN_TEXT_FLOAT) {
            float (__cdecl *call)(const char *, char **, _locale_t);
            memcpy(&call, &entry, sizeof(call));
            out->bits = win_math_float_bits(call(narrow, &end, locale));
        } else {
            double (__cdecl *call)(const char *, char **, _locale_t);
            memcpy(&call, &entry, sizeof(call));
            out->bits = win_math_double_bits(call(narrow, &end, locale));
        }
        out->end = (size_t)(end - narrow);
    } else {
        double (__cdecl *call)(const char *, _locale_t);
        memcpy(&call, &entry, sizeof(call));
        out->bits = win_math_double_bits(call(narrow, locale));
    }
    return 1;
}

typedef void (__cdecl *win_text_invalid_handler)(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t);

static void __cdecl win_text_invalid(const wchar_t *expression, const wchar_t *function,
                                    const wchar_t *file, unsigned line, uintptr_t reserved)
{
    (void)expression;
    (void)function;
    (void)file;
    (void)line;
    (void)reserved;
}

static int win_text_format_windows(const win_crt_host_module *module, FARPROC entry, unsigned flags, double value,
                                   int digits, size_t capacity, win_text_format *out)
{
    const int secure = (flags & WIN_TEXT_SECURE) != 0u;
    const int general = (flags & WIN_TEXT_GENERAL) != 0u;
    win_text_invalid_handler (__cdecl *set_handler)(win_text_invalid_handler) = NULL;
    win_text_invalid_handler old = NULL;
    int (__cdecl *thread_locale)(int) = NULL;
    char *(__cdecl *numeric_locale)(int, const char *) = NULL;
    struct lconv *(__cdecl *locale_details)(void) = NULL;
    char *saved_locale = NULL;
    unsigned char separator = '.';
    int saved_mode = 0, success = 0;
    const char *returned = NULL;
    if (!entry) return 0;
    if (general) {
        /* gcvt has no locale argument. Change only this host thread's
         * numeric locale for the duration of the call and restore it. */
        if (WIN_TEXT_BIND(thread_locale, thread_locale) && WIN_TEXT_BIND(numeric_locale, numeric_locale)) {
            saved_mode = thread_locale(_ENABLE_PER_THREAD_LOCALE);
            if (saved_mode < 0) return 0;
            const char *current = numeric_locale(LC_NUMERIC, NULL);
            if (!current) goto done;
            if (strcmp(current, "C") != 0) {
                size_t length = strlen(current) + 1u;
                saved_locale = malloc(length);
                if (!saved_locale) goto done;
                memcpy(saved_locale, current, length);
                if (!numeric_locale(LC_NUMERIC, "C")) goto done;
            }
        } else {
            /* System msvcrt emits the first byte of its decimal separator.
             * It has no thread locale selector. Translate that byte locally. */
            thread_locale = NULL;
            if (!WIN_TEXT_BIND(locale_details, locale_details)) return 0;
            separator = (unsigned char)locale_details()->decimal_point[0];
        }
    }
    /* Secure conversions can invoke the host handler on a short buffer.
     * Keep the CRT's result and errno without dispatching a host callback. */
    if (secure) {
        char *buffer = out->bytes;
        size_t size = capacity;
        if (WIN_TEXT_BIND(set_handler, invalid_handler)) {
            old = set_handler(win_text_invalid);
        } else {
            /* System msvcrt has no thread-local handler. Give it enough
             * room for the untruncated result, then apply the guest bound. */
            if (general && (size_t)digits >= size) goto short_buffer;
            /* With valid digits, gcvt_s checks its bound before writing
             * and can return ERANGE after touching part of the buffer. */
            size_t needed = general ? size : (size_t)(digits < 0 ? 0 : digits) + 320u;
            if (needed > size) {
                buffer = malloc(needed);
                if (!buffer) goto done;
                memset(buffer, 0xff, needed);
                size = needed;
            }
        }
        if (general) {
            int (__cdecl *call)(char *, size_t, double, int);
            memcpy(&call, &entry, sizeof(call));
            out->code = call(buffer, size, value, digits);
        } else {
            int (__cdecl *call)(char *, size_t, double, int, int *, int *);
            memcpy(&call, &entry, sizeof(call));
            out->code = call(buffer, size, value, digits, &out->decimal, &out->sign);
        }
        out->written = size;
        while (out->written && (unsigned char)buffer[out->written - 1u] == 0xffu) --out->written;
        if (buffer != out->bytes) {
            if (out->written > capacity) {
                free(buffer);
                goto short_buffer;
            }
            memcpy(out->bytes, buffer, out->written);
            free(buffer);
        }
    } else {
        if (general) {
            char *(__cdecl *call)(double, int, char *);
            memcpy(&call, &entry, sizeof(call));
            returned = call(value, digits, out->bytes);
        } else {
            char *(__cdecl *call)(double, int, int *, int *);
            memcpy(&call, &entry, sizeof(call));
            returned = call(value, digits, &out->decimal, &out->sign);
        }
        if (returned) {
            out->written = strlen(returned) + 1u;
            if (!general) {
                if (out->written > WIN_TEXT_STATIC_SIZE) goto done;
                memcpy(out->bytes, returned, out->written);
            }
        }
    }
    if (general && separator && separator != '.') {
        for (size_t i = 0u; i < out->written; ++i)
            if ((unsigned char)out->bytes[i] == separator) out->bytes[i] = '.';
    }
    success = 1;
    goto done;
short_buffer:
    out->bytes[0] = '\0';
    out->written = 1u;
    if (!general && !(flags & WIN_TEXT_FIXED) && capacity >= 2u) {
        out->bytes[capacity - 2u] = '\0';
        if (capacity > 2u) out->written = capacity - 1u;
    }
    out->decimal = out->sign = INT_MIN;
    out->code = ERANGE;
    success = 1;
done:
    if (set_handler) (void)set_handler(old);
    if (saved_locale) {
        (void)numeric_locale(LC_NUMERIC, saved_locale);
        free(saved_locale);
    }
    if (thread_locale) (void)thread_locale(saved_mode);
    return success;
}

#undef WIN_TEXT_BIND

#else

static locale_t win_text_c_locale(void)
{
    static locale_t locale;
    static volatile long state;
    if (WIN_INDEX_LOAD(&state) != 2L) {
        if (WIN_INDEX_CLAIM(&state)) {
            const int saved_errno = errno;
            locale = newlocale(LC_ALL_MASK, "C", (locale_t)0);
            errno = saved_errno;
            WIN_INDEX_STORE(&state, 2L);
        } else {
            while (WIN_INDEX_LOAD(&state) != 2L) {}
        }
    }
    return locale;
}

static char *win_text_number(char *text)
{
    while (win_scan_space(*text)) ++text;
    if (*text == '+' || *text == '-') ++text;
    return text;
}

static int win_text_match(const char *text, const char *pattern)
{
    while (*pattern) {
        unsigned char c = (unsigned char)*text++;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        if (c != (unsigned char)*pattern++) return 0;
    }
    return 1;
}

static void win_text_legacy_input(char *text)
{
    char *at = win_text_number(text);
    while (win_text_digit(*at)) ++at;
    if (*at == '.') {
        ++at;
        while (win_text_digit(*at)) ++at;
    }
    if (*at == 'd' || *at == 'D') *at = 'e';
    /* Keep the old grammar, even when the host accepts hex or specials. */
    if (*at != 'e' && *at != 'E') *at = '\0';
}

static int win_text_parse_portable(unsigned flags, char *text, int legacy, win_text_parse *out)
{
    const int old_errno = errno;
    const int single = (flags & WIN_TEXT_FLOAT) != 0u;
    if (flags & WIN_TEXT_EXTENDED) return 0;
    if (legacy) win_text_legacy_input(text);
    char *end;
    errno = 0;
    out->bits = single ? win_math_float_bits(strtof(text, &end)) : win_math_double_bits(strtod(text, &end));
    out->end = (size_t)(end - text);
    const int classification = win_math_class(out->bits, single);
    int range = errno == ERANGE && (classification == 1 || classification == 0);
    if (!legacy && classification == 2) {
        const char *word = win_text_number(text);
        uint64_t encoding = single ? UINT64_C(0x7fc00000) : UINT64_C(0x7ff8000000000000);
        const uint64_t sign = win_math_sign_mask(single);
        if (win_text_match(word, "nan(snan)"))
            encoding = (single ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000)) | 1u;
        if (win_text_match(word, "nan(ind)")) encoding |= sign;
        out->bits = encoding | (out->bits & sign);
    }
    if (flags & WIN_TEXT_STORE) out->code = range ? (classification == 0 ? 4 : 3) : 0;
    if (legacy && classification == 0) range = 0;
    errno = flags & WIN_TEXT_END ? (range ? ERANGE : legacy ? 0 : old_errno) : old_errno;
    return 1;
}

static int win_text_format_portable(unsigned flags, double value, int digits, size_t capacity,
                                    int legacy, win_text_format *out)
{
    const uint64_t bits = win_math_double_bits(value);
    const int classification = win_math_class(bits, 0);
    const int fixed = (flags & WIN_TEXT_FIXED) != 0u;
    const int general = (flags & WIN_TEXT_GENERAL) != 0u;
    const int secure = (flags & WIN_TEXT_SECURE) != 0u;
    char mantissa[800];
    char *exponent;
    size_t available;
    out->sign = (int)(bits >> 63u);
    value = win_math_double(bits & UINT64_C(0x7fffffffffffffff));
    if (classification > 0) {
        const char *special = classification == 1 ? "1#INF" :
            bits == UINT64_C(0xfff8000000000000) ? "1#IND" :
            (bits & UINT64_C(0x8000000000000)) ? "1#QNAN" : "1#SNAN";
        if (general && !legacy) {
            const char *word = classification == 1 ? "inf" :
                bits == UINT64_C(0xfff8000000000000) ? "nan(ind)" :
                (bits & UINT64_C(0x8000000000000)) ? "nan" : "nan(snan)";
            int length = snprintf(out->bytes, capacity, "%s%s", out->sign ? "-" : "", word);
            if (length < 0 || (size_t)length >= capacity) goto range;
            out->written = (size_t)length + 1u;
            return 1;
        }
        available = strlen(special);
        memcpy(mantissa, special, available);
        out->decimal = 1;
    } else {
        int length = snprintf(mantissa, sizeof(mantissa), "%.*e", legacy ? 16 : 767, value);
        if (length < 0 || (size_t)length >= sizeof(mantissa)) return 0;
        exponent = strchr(mantissa, 'e');
        if (!exponent) return 0;
        out->decimal = classification == 0 ? 0 : 1 + atoi(exponent + 1);
        available = (size_t)(exponent - mantissa) - 1u;
        memmove(mantissa + 1u, mantissa + 2u, available - 1u);
    }
    int count = fixed ? out->decimal + digits : digits;
    if (!secure && !general && count > 347) count = 347;
    const int scientific = out->decimal < -3 || out->decimal > digits;
    if (count >= 0 && (size_t)count < available && mantissa[count] >= '5') {
        int at = count;
        while (at > 0 && mantissa[at - 1] == '9') mantissa[--at] = '0';
        if (at > 0) ++mantissa[at - 1];
        else {
            mantissa[0] = '1';
            ++out->decimal;
            if (fixed) ++count;
        }
    }
    size_t length = count > 0 ? (size_t)count : 0u;
    if (!general) {
        if (length >= capacity) goto range;
        size_t used = length < available ? length : available;
        memcpy(out->bytes, mantissa, used);
        memset(out->bytes + used, '0', length - used);
    } else {
        int point = scientific ? 1 : out->decimal;
        size_t used = length < available ? length : available;
        char *dest = out->bytes;
        if (out->sign) *dest++ = '-';
        if (used || !scientific) {
            if (point <= 0) {
                *dest++ = '0';
                *dest++ = '.';
                while (point++ < 0) *dest++ = '0';
            }
            const int separator = point > 0 && point < digits;
            for (size_t i = 0u; i < used || (int)i < point; ++i) {
                if (separator && (int)i == point) *dest++ = '.';
                *dest++ = i < used ? mantissa[i] : '0';
            }
            while (dest > out->bytes && dest[-1] == '0' && memchr(out->bytes, '.', (size_t)(dest - out->bytes))) --dest;
            if (point > 0 && separator && !memchr(out->bytes, '.', (size_t)(dest - out->bytes))) *dest++ = '.';
        }
        if (scientific) {
            const int exponent_value = out->decimal - 1;
            int written = snprintf(dest, 8u, "e%+04d", exponent_value);
            if (written < 0) return 0;
            dest += written;
        }
        length = (size_t)(dest - out->bytes);
        if (length >= capacity) goto range;
    }
    out->bytes[length] = '\0';
    out->written = length + 1u;
    return 1;
range:
    out->bytes[0] = '\0';
    out->written = 1u;
    out->code = ERANGE;
    errno = ERANGE;
    return 1;
}
#endif

static int win_text_write_format(xxemul_windows *process, uint64_t address, const win_text_format *out)
{
    /* A secure CRT call can terminate the output and still touch bytes later
     * in the buffer. Preserve untouched bytes between those writes. */
    for (size_t i = 0u; i < out->written;) {
        if ((unsigned char)out->bytes[i] == 0xffu) {
            ++i;
            continue;
        }
        size_t end = i + 1u;
        while (end < out->written && (unsigned char)out->bytes[end] != 0xffu) ++end;
        if (address > UINT64_MAX - i || !win_write(process, address + i, out->bytes + i, end - i)) return 0;
        i = end;
    }
    return 1;
}

static xxemul_status win_math_text_compute(xxemul_windows *process, const win_api *api,
                                          const uint64_t args[6], uint64_t *bits)
{
    const unsigned flags = api->math->host.text;
    const int format = (flags & WIN_TEXT_FORMAT) != 0u;
    const int secure = (flags & WIN_TEXT_SECURE) != 0u;
    const int general = (flags & WIN_TEXT_GENERAL) != 0u;
    const int store = (flags & WIN_TEXT_STORE) != 0u;
    const int wide = (flags & WIN_TEXT_WIDE) != 0u;
    /* The later binary32 and binary64 aliases have no system msvcrt
     * entry point, including when imported through a versioned CRT. */
    const int legacy = !(flags & WIN_TEXT_MODERN) && !win_math_ucrt(api->module);
    const uint8_t word = win_word_size(process->emulator);
    uint64_t guest_errno;
    int computed_errno;
    xxemul_status status = XXEMUL_STATUS_OK;

    if (!format && !args[store ? 1 : 0]) {
        *bits = 0u;
        if (store ? !(flags & WIN_TEXT_EXTENDED) && !win_store(process, args[0], flags & WIN_TEXT_FLOAT ? 4u : 8u, 0u) :
            (flags & WIN_TEXT_END) && args[1] && !win_store(process, args[1], word, 0u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        return win_crt_invalid_errno(process, api->module, 22u);
    }
    if (!win_load(process, win_errno_address(process), 4u, &guest_errno)) return XXEMUL_STATUS_ADDRESS_FAULT;
#if defined(_WIN32)
    const DWORD last_error = GetLastError();
    const win_crt_host_module *module = win_crt_host_get(legacy ? WIN_CRT_HOST_MSVCRT : WIN_CRT_HOST_UCRT);
    const FARPROC entry = module->entries[api->math - win_crt_math_table];
    if (!entry || !module->get_errno) {
        SetLastError(last_error);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    int *crt_errno = module->get_errno();
#else
    locale_t locale = win_text_c_locale();
    if (!locale) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    locale_t previous = uselocale(locale);
    if (!previous) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    int *crt_errno = &errno;
#endif
    const int saved_errno = *crt_errno;
    *crt_errno = (int32_t)guest_errno;
    if (format) {
        char local[1200];
        win_text_format out;
        const uint64_t dest = secure ? args[0] : general ? args[2] :
            process->runtime_base + WIN_TEXT_STATIC_OFFSET + process->thread_current * WIN_TEXT_STATIC_SIZE;
        const uint64_t dec = general ? 0u : args[secure ? 4 : 2];
        const uint64_t sign = general ? 0u : args[secure ? 5 : 3];
        int digits = (int32_t)args[secure ? 3 : 1];
        const uint64_t general_capacity = digits >= 0 && digits <= WIN_TEXT_DIGIT_LIMIT ? (uint64_t)digits + 320u : 320u;
        const uint64_t supplied_capacity = secure ? args[1] : general ? general_capacity : WIN_TEXT_STATIC_SIZE;
        /* The digit count bounds the staged output, including the integer
         * part, exponent, and any adjacent bytes the CRT touches. */
        const size_t capacity = (size_t)(secure && supplied_capacity > general_capacity ? general_capacity : supplied_capacity);
        const double value = win_math_double(args[secure ? 2 : 0]);
        if (!secure && !general) {
            /* The CRT's per-thread cvt buffer saturates at 347 digits. The
             * fixed form also counts up to 309 digits before the point. */
            if (digits > 700) digits = 700;
            if (digits < -700) digits = -700;
        }
        out.bytes = capacity <= sizeof(local) ? local : malloc(capacity);
        out.written = 0u;
        out.code = 0;
        out.decimal = out.sign = INT_MIN;
        if (out.bytes) memset(out.bytes, 0xff, capacity);
        if (!out.bytes) {
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        } else if (!dest || !capacity || (!general && (!dec || !sign))) {
            out.code = EINVAL;
            *crt_errno = EINVAL;
            if (secure && dest && capacity) {
                out.bytes[0] = '\0';
                out.written = 1u;
            }
        } else if (digits > WIN_TEXT_DIGIT_LIMIT || digits < -WIN_TEXT_DIGIT_LIMIT || (general && digits < 0)) {
            out.code = ERANGE;
            *crt_errno = ERANGE;
            out.bytes[0] = '\0';
            out.written = 1u;
#if defined(_WIN32)
        } else if (!win_text_format_windows(module, entry, flags, value, digits, capacity, &out)) {
#else
        } else if (!win_text_format_portable(flags, value, digits, capacity, legacy, &out)) {
#endif
            status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if (secure && !general && supplied_capacity > capacity && out.written && !out.code) {
            /* The cvt kernel narrows the available digit count to int.
             * A wrapped count can shorten the result despite a large buffer. */
            const int available = (int32_t)((uint32_t)supplied_capacity - 2u);
            if (available <= 0) {
                out.bytes[0] = out.bytes[1] = '\0';
                out.written = 2u;
            } else if ((size_t)available < strlen(out.bytes)) {
                const int shortened = available - ((flags & WIN_TEXT_FIXED) ? out.decimal : 0);
                memset(out.bytes, 0xff, capacity);
#if defined(_WIN32)
                if (!win_text_format_windows(module, entry, flags, value, shortened, capacity, &out))
#else
                if (!win_text_format_portable(flags, value, shortened, capacity, legacy, &out))
#endif
                    status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
        }
        if (out.code == ERANGE) *crt_errno = ERANGE;
        if (status == XXEMUL_STATUS_OK) {
            if (general && out.written && !out.code) win_crt_localize_fp(process, out.bytes, out.written);
            *bits = secure ? (uint32_t)out.code : out.written && !out.code ? dest : 0u;
            if ((out.written && !win_text_write_format(process, dest, &out)) ||
                (!general && out.decimal != INT_MIN && !win_store(process, dec, 4u, (uint32_t)out.decimal)) ||
                (!general && out.sign != INT_MIN && !win_store(process, sign, 4u, (uint32_t)out.sign)))
                status = XXEMUL_STATUS_ADDRESS_FAULT;
        }
        if (out.bytes != local) free(out.bytes);
    } else {
        win_text_input input;
        win_text_parse out = {0};
        const uint64_t source = args[store ? 1 : 0];
        status = win_text_read(process, source, wide, legacy, UINT64_MAX, 0, store, &input);
        if (status == XXEMUL_STATUS_OK) {
#if defined(_WIN32)
            int success = win_text_parse_windows(entry, module->locale, flags, &input, &out);
#else
            int success = win_text_parse_portable(flags, input.data, legacy, &out);
#endif
            if (!success) status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            else if (store) {
                *bits = (uint32_t)out.code;
                if (flags & WIN_TEXT_EXTENDED) {
                    if (!win_write(process, args[0], out.extended, sizeof(out.extended))) status = XXEMUL_STATUS_ADDRESS_FAULT;
                } else if (!win_store(process, args[0], flags & WIN_TEXT_FLOAT ? 4u : 8u, out.bits)) {
                    status = XXEMUL_STATUS_ADDRESS_FAULT;
                }
            } else {
                *bits = out.bits;
                const uint64_t consumed = out.end ? input.leading + out.end : 0u;
                if ((flags & WIN_TEXT_END) && args[1] &&
                    !win_store(process, args[1], word, source + consumed * input.unit))
                    status = XXEMUL_STATUS_ADDRESS_FAULT;
            }
        }
        if (input.data != &input.local) free(input.data);
    }
    computed_errno = *crt_errno;
    *crt_errno = saved_errno;
#if defined(_WIN32)
    SetLastError(last_error);
#else
    (void)uselocale(previous);
#endif
    if (status == XXEMUL_STATUS_OK && computed_errno != (int32_t)guest_errno)
        status = win_crt_errno(process, (uint32_t)computed_errno);
    return status;
}
