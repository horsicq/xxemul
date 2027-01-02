/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */

/* A quotient scaled to 28 places can require 56 shifts by a decimal digit.
 * Ten 32-bit words cover that intermediate without host floating point. */
#define DECIMAL_WORDS 10
typedef struct decimal_words {
    uint32_t limb[DECIMAL_WORDS];
} decimal_words;

typedef struct decimal_number {
    decimal_words coefficient;
    unsigned scale;
    int negative;
} decimal_number;

static const xxemul_dotnet_type decimal_type = {.element_type = 17, .name = "System.Decimal", .supported = 1};
static const xxemul_dotnet_type decimal_word = {.element_type = 9, .name = "System.UInt32", .supported = 1};

static int decimal_words_compare(const decimal_words *a, const decimal_words *b)
{
    size_t i = DECIMAL_WORDS;
    while (i--) if (a->limb[i] != b->limb[i]) return a->limb[i] > b->limb[i] ? 1 : -1;
    return 0;
}

static int decimal_words_zero(const decimal_words *a)
{
    size_t i;
    for (i = 0; i < DECIMAL_WORDS; ++i) if (a->limb[i]) return 0;
    return 1;
}

static int decimal_words_fit(const decimal_words *a)
{
    size_t i;
    for (i = 3; i < DECIMAL_WORDS; ++i) if (a->limb[i]) return 0;
    return 1;
}

static void decimal_words_add(decimal_words *a, const decimal_words *b)
{
    uint64_t carry = 0;
    size_t i;
    for (i = 0; i < DECIMAL_WORDS; ++i) {
        uint64_t n = (uint64_t)a->limb[i] + b->limb[i] + carry;
        a->limb[i] = (uint32_t)n;
        carry = n >> 32;
    }
}

static void decimal_words_subtract(decimal_words *a, const decimal_words *b)
{
    uint64_t borrow = 0;
    size_t i;
    for (i = 0; i < DECIMAL_WORDS; ++i) {
        uint64_t n = (uint64_t)b->limb[i] + borrow;
        borrow = (uint64_t)a->limb[i] < n;
        a->limb[i] = (uint32_t)((uint64_t)a->limb[i] - n);
    }
}

static void decimal_words_scale(decimal_words *a, unsigned digits)
{
    while (digits--) {
        uint64_t carry = 0;
        size_t i;
        for (i = 0; i < DECIMAL_WORDS; ++i) {
            uint64_t n = (uint64_t)a->limb[i] * 10 + carry;
            a->limb[i] = (uint32_t)n;
            carry = n >> 32;
        }
    }
}

static unsigned decimal_words_divide10(decimal_words *a)
{
    uint64_t remainder = 0;
    size_t i = DECIMAL_WORDS;
    while (i--) {
        uint64_t n = (remainder << 32) | a->limb[i];
        a->limb[i] = (uint32_t)(n / 10);
        remainder = n % 10;
    }
    return (unsigned)remainder;
}

static void decimal_words_divide(const decimal_words *numerator, const decimal_words *denominator,
                                 decimal_words *quotient, decimal_words *remainder)
{
    unsigned bit = DECIMAL_WORDS * 32;
    *quotient = (decimal_words){{0}};
    *remainder = (decimal_words){{0}};
    while (bit && !(numerator->limb[(bit - 1) / 32] & (UINT32_C(1) << ((bit - 1) % 32)))) --bit;
    while (bit) {
        uint32_t carry;
        size_t i;
        --bit;
        carry = (numerator->limb[bit / 32] >> (bit % 32)) & 1u;
        for (i = 0; i < DECIMAL_WORDS; ++i) {
            uint32_t next = remainder->limb[i] >> 31;
            remainder->limb[i] = (remainder->limb[i] << 1) | carry;
            carry = next;
        }
        if (decimal_words_compare(remainder, denominator) >= 0) {
            decimal_words_subtract(remainder, denominator);
            quotient->limb[bit / 32] |= UINT32_C(1) << (bit % 32);
        }
    }
}

static int decimal_rounds_up(const decimal_words *a, unsigned digit, int sticky)
{
    return digit > 5 || (digit == 5 && (sticky || (a->limb[0] & 1u)));
}

static int decimal_fit_words(decimal_number *number, unsigned digit)
{
    static const decimal_words one = {{1}};
    static const decimal_words maximum = {{UINT32_MAX, UINT32_MAX, UINT32_MAX}};
    int sticky = 0;
    while (number->scale > 28 || !decimal_words_fit(&number->coefficient) ||
           (decimal_rounds_up(&number->coefficient, digit, sticky) && !decimal_words_compare(&number->coefficient, &maximum))) {
        if (!number->scale) return 0;
        sticky |= digit != 0;
        digit = decimal_words_divide10(&number->coefficient);
        --number->scale;
    }
    if (decimal_rounds_up(&number->coefficient, digit, sticky)) decimal_words_add(&number->coefficient, &one);
    return 1;
}

static xxemul_status decimal_fit(xxemul_dotnet_vm *vm, decimal_number *number, unsigned digit)
{
    return decimal_fit_words(number, digit) ? XXEMUL_STATUS_OK : xxemul_dotnet_vm_raise_type(vm, "System.OverflowException");
}

static uint32_t decimal_flags(const decimal_number *number)
{
    return ((uint32_t)number->scale << 16) | (number->negative ? UINT32_C(0x80000000) : 0u);
}

static int decimal_decode_flags(decimal_number *number, uint32_t flags)
{
    number->scale = (flags >> 16) & 255u;
    number->negative = (flags >> 31) != 0;
    return !(flags & UINT32_C(0x7f00ffff)) && number->scale <= 28;
}

static xxemul_status decimal_load(xxemul_dotnet_vm *vm, xxemul_dotnet_value input, decimal_number *number)
{
    xxemul_dotnet_value word = {0};
    size_t i;
    xxemul_status status;
    *number = (decimal_number){0};
    for (i = 0; i < 4; ++i) {
        status = xxemul_dotnet_vm_struct_field(vm, &decimal_type, &input, &decimal_word, i, 0, &word);
        if (status != XXEMUL_STATUS_OK) return status;
        if (i < 3) number->coefficient.limb[i] = (uint32_t)word.bits;
    }
    return decimal_decode_flags(number, (uint32_t)word.bits) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_IMAGE;
}

static xxemul_status decimal_store(xxemul_dotnet_vm *vm, const decimal_number *number, xxemul_dotnet_value *output)
{
    size_t i;
    for (i = 0; i < 4; ++i) {
        xxemul_dotnet_value word = value(XXEMUL_DOTNET_VALUE_I4, i < 3 ? number->coefficient.limb[i] : decimal_flags(number));
        xxemul_status status = xxemul_dotnet_vm_struct_field(vm, &decimal_type, output, &decimal_word, i, 1, &word);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status decimal_result(xxemul_dotnet_vm *vm, const decimal_number *number, xxemul_dotnet_value *output)
{
    *output = xxemul_dotnet_vm_default_value(vm, &decimal_type);
    if (!decimal_flags(number) && decimal_words_zero(&number->coefficient)) return XXEMUL_STATUS_OK;
    return decimal_store(vm, number, output);
}

static xxemul_status bcl_decimal_field(xxemul_dotnet_vm *vm, const char *name, int store, xxemul_dotnet_value *result, int *handled)
{
    decimal_number number = {0};
    *handled = 1;
    if (!strcmp(name, "One") || !strcmp(name, "MinusOne")) {
        number.coefficient.limb[0] = 1;
        number.negative = !strcmp(name, "MinusOne");
    } else if (!strcmp(name, "MinValue") || !strcmp(name, "MaxValue")) {
        number.coefficient = (decimal_words){{UINT32_MAX, UINT32_MAX, UINT32_MAX}};
        number.negative = !strcmp(name, "MinValue");
    } else if (strcmp(name, "Zero")) {
        *handled = 0;
        return XXEMUL_STATUS_OK;
    }
    if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
    return decimal_result(vm, &number, result);
}

static void decimal_align(decimal_number *a, decimal_number *b)
{
    if (a->scale > b->scale) {
        decimal_words_scale(&b->coefficient, a->scale - b->scale);
        b->scale = a->scale;
    } else if (a->scale < b->scale) {
        decimal_words_scale(&a->coefficient, b->scale - a->scale);
        a->scale = b->scale;
    }
}

static int decimal_compare(decimal_number a, decimal_number b)
{
    int order;
    if (decimal_words_zero(&a.coefficient)) a.negative = 0;
    if (decimal_words_zero(&b.coefficient)) b.negative = 0;
    if (a.negative != b.negative) return a.negative ? -1 : 1;
    decimal_align(&a, &b);
    order = decimal_words_compare(&a.coefficient, &b.coefficient);
    return a.negative ? -order : order;
}

static xxemul_status bcl_decimal_order(xxemul_dotnet_vm *vm,
    xxemul_dotnet_value left, xxemul_dotnet_value right, int32_t *order)
{
    decimal_number a = {0}, b = {0};
    xxemul_status status = decimal_load(vm, left, &a);
    if (status == XXEMUL_STATUS_OK) status = decimal_load(vm, right, &b);
    if (status == XXEMUL_STATUS_OK) *order = decimal_compare(a, b);
    return status;
}

static xxemul_status bcl_decimal_table_hash(xxemul_dotnet_vm *vm, xxemul_dotnet_value item, uint32_t *hash)
{
    decimal_number number;
    uint32_t result;
    unsigned i;
    xxemul_status status = decimal_load(vm, item, &number);
    if (status != XXEMUL_STATUS_OK) return status;
    if (decimal_words_zero(&number.coefficient)) {
        *hash = 0;
        return XXEMUL_STATUS_OK;
    }
    /* Different stored scales for the same value must share a bucket. */
    while (number.scale) {
        decimal_words trimmed = number.coefficient;
        if (decimal_words_divide10(&trimmed)) break;
        number.coefficient = trimmed;
        --number.scale;
    }
    result = (uint32_t)number.scale | ((uint32_t)number.negative << 31);
    for (i = 0; i < 3; ++i) result = (result ^ number.coefficient.limb[i]) * UINT32_C(16777619);
    *hash = result;
    return XXEMUL_STATUS_OK;
}

static xxemul_status decimal_add_number(xxemul_dotnet_vm *vm, decimal_number a, decimal_number b, int subtract,
                                        decimal_number *result)
{
    xxemul_status status;
    int finer = a.scale > b.scale, order;
    int far_apart = a.scale > b.scale + 9 || b.scale > a.scale + 9;
    b.negative ^= subtract;
    decimal_align(&a, &b);
    if (a.negative == b.negative) decimal_words_add(&a.coefficient, &b.coefficient);
    else if ((order = decimal_words_compare(&a.coefficient, &b.coefficient)) >= 0) {
        decimal_words_subtract(&a.coefficient, &b.coefficient);
        /* As the CLR: a zero difference has the sign of the operand with fewer
         * places, and of the other one for two zeros more than 9 places apart. */
        if (!order && (far_apart && decimal_words_zero(&b.coefficient) ? !finer : finer))
            a.negative = b.negative;
    } else {
        decimal_words_subtract(&b.coefficient, &a.coefficient);
        a = b;
    }
    status = decimal_fit(vm, &a, 0);
    if (status == XXEMUL_STATUS_OK) *result = a;
    return status;
}

static xxemul_status decimal_add(xxemul_dotnet_vm *vm, decimal_number a, decimal_number b, int subtract,
                                 xxemul_dotnet_value *result)
{
    xxemul_status status = decimal_add_number(vm, a, b, subtract, &a);
    return status == XXEMUL_STATUS_OK ? decimal_result(vm, &a, result) : status;
}

static xxemul_status decimal_multiply_number(xxemul_dotnet_vm *vm, const decimal_number *a, const decimal_number *b,
                                             decimal_number *result)
{
    decimal_number product = {.scale = a->scale + b->scale, .negative = a->negative != b->negative};
    xxemul_status status;
    size_t i, j;
    /* As the CLR: a zero product of wide operands, and a product of narrow
     * operands more than 19 places too fine, is a plain zero. */
    if ((a->coefficient.limb[1] | a->coefficient.limb[2] | b->coefficient.limb[1] | b->coefficient.limb[2]) ?
            decimal_words_zero(&a->coefficient) || decimal_words_zero(&b->coefficient) : product.scale > 28 + 19) {
        *result = (decimal_number){0};
        return XXEMUL_STATUS_OK;
    }
    for (i = 0; i < 3; ++i) {
        uint64_t carry = 0;
        for (j = 0; j < 3; ++j) {
            uint64_t n = (uint64_t)a->coefficient.limb[i] * b->coefficient.limb[j] + carry + product.coefficient.limb[i + j];
            product.coefficient.limb[i + j] = (uint32_t)n;
            carry = n >> 32;
        }
        product.coefficient.limb[i + 3] = (uint32_t)carry;
    }
    status = decimal_fit(vm, &product, 0);
    if (status == XXEMUL_STATUS_OK) *result = product;
    return status;
}

static xxemul_status decimal_multiply(xxemul_dotnet_vm *vm, const decimal_number *a, const decimal_number *b,
                                      xxemul_dotnet_value *result)
{
    decimal_number product;
    xxemul_status status = decimal_multiply_number(vm, a, b, &product);
    return status == XXEMUL_STATUS_OK ? decimal_result(vm, &product, result) : status;
}

static xxemul_status decimal_divide_number(xxemul_dotnet_vm *vm, const decimal_number *a, const decimal_number *b,
                                           decimal_number *result)
{
    decimal_number quotient = {.negative = a->negative != b->negative};
    decimal_words remainder, numerator;
    int scale = (int)a->scale - (int)b->scale;
    xxemul_status status;
    unsigned digit = 0;
    if (decimal_words_zero(&b->coefficient)) return xxemul_dotnet_vm_raise_type(vm, "System.DivideByZeroException");
    decimal_words_divide(&a->coefficient, &b->coefficient, &quotient.coefficient, &remainder);
    if (decimal_words_zero(&remainder)) {
        if (scale < 0) decimal_words_scale(&quotient.coefficient, (unsigned)-scale);
        else quotient.scale = (unsigned)scale;
        status = decimal_fit(vm, &quotient, 0);
    } else {
        numerator = a->coefficient;
        decimal_words_scale(&numerator, (unsigned)(28 - scale));
        quotient.scale = 28;
        decimal_words_divide(&numerator, &b->coefficient, &quotient.coefficient, &remainder);
        if (!decimal_words_zero(&remainder)) {
            int order;
            decimal_words_add(&remainder, &remainder);
            order = decimal_words_compare(&remainder, &b->coefficient);
            digit = (unsigned)(5 + order);
        }
        status = decimal_fit(vm, &quotient, digit);
        while (status == XXEMUL_STATUS_OK && quotient.scale) {
            decimal_words trimmed = quotient.coefficient;
            if (decimal_words_divide10(&trimmed)) break;
            quotient.coefficient = trimmed;
            --quotient.scale;
        }
    }
    if (status == XXEMUL_STATUS_OK) *result = quotient;
    return status;
}

static xxemul_status decimal_divide(xxemul_dotnet_vm *vm, const decimal_number *a, const decimal_number *b,
                                    xxemul_dotnet_value *result)
{
    decimal_number quotient;
    xxemul_status status = decimal_divide_number(vm, a, b, &quotient);
    return status == XXEMUL_STATUS_OK ? decimal_result(vm, &quotient, result) : status;
}

static void decimal_round(decimal_number *number, unsigned scale, int mode);

/* The .NET Framework computes d1 - Truncate(d1 / d2) * d2 with rounded steps,
 * so the result can lose digits or overflow; programs see exactly that. */
static xxemul_status decimal_remainder(xxemul_dotnet_vm *vm, decimal_number a, decimal_number b, xxemul_dotnet_value *result)
{
    static const decimal_number near_zero = {.coefficient = {{1}}, .scale = 27};
    decimal_number left = a, right = b, quotient, product, rest = {0};
    xxemul_status status;
    b.negative = a.negative;
    left.negative = right.negative = 0;
    if (decimal_compare(left, right) < 0) return decimal_result(vm, &a, result);
    status = decimal_add_number(vm, a, b, 1, &a);
    if (status != XXEMUL_STATUS_OK) return status;
    if (decimal_words_zero(&a.coefficient)) a.negative = b.negative;
    status = decimal_divide_number(vm, &a, &b, &quotient);
    if (status != XXEMUL_STATUS_OK) return status;
    decimal_round(&quotient, 0, 4);
    status = decimal_multiply_number(vm, &quotient, &b, &product);
    if (status == XXEMUL_STATUS_OK) status = decimal_add_number(vm, a, product, 1, &rest);
    if (status != XXEMUL_STATUS_OK) return status;
    if (a.negative != rest.negative) {
        left = rest;
        left.negative = 0;
        if (decimal_compare(left, near_zero) <= 0) rest.negative = a.negative;
        else {
            status = decimal_add_number(vm, rest, b, 0, &rest);
            if (status != XXEMUL_STATUS_OK) return status;
        }
    }
    return decimal_result(vm, &rest, result);
}

static void decimal_round(decimal_number *number, unsigned scale, int mode)
{
    static const decimal_words one = {{1}};
    unsigned digit = 0;
    int sticky = 0;
    if (number->scale <= scale) return;
    while (number->scale > scale) {
        sticky |= digit != 0;
        digit = decimal_words_divide10(&number->coefficient);
        --number->scale;
    }
    if ((mode == 0 && decimal_rounds_up(&number->coefficient, digit, sticky)) ||
        (mode == 1 && digit >= 5) || (mode == 2 && !number->negative && (digit || sticky)) ||
        (mode == 3 && number->negative && (digit || sticky))) decimal_words_add(&number->coefficient, &one);
}

static xxemul_status bcl_decimal_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value input, const number_culture *culture,
                                      char **text, size_t *length)
{
    decimal_number number;
    xxemul_status status = decimal_load(vm, input, &number);
    char digits[29], buffer[80], *out = buffer;
    size_t count = 0, i;
    if (status != XXEMUL_STATUS_OK) return status;
    if (!culture) culture = number_current(h);
    if (number.negative && !decimal_words_zero(&number.coefficient)) out = primitive_mark(out, culture->negative);
    do {
        digits[count++] = (char)('0' + decimal_words_divide10(&number.coefficient));
    } while (!decimal_words_zero(&number.coefficient));
    if (count <= number.scale) *out++ = '0';
    while (count > number.scale) *out++ = digits[--count];
    if (number.scale) {
        out = primitive_mark(out, culture->point);
        for (i = count; i < number.scale; ++i) *out++ = '0';
        while (count) *out++ = digits[--count];
    }
    *length = (size_t)(out - buffer);
    *text = host_string(h, buffer, *length);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static xxemul_status bcl_decimal_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value input,
                                        const number_culture *culture, const char *format, size_t length, char **text, size_t *size)
{
    decimal_number number;
    primitive_digits digits = {{0}, 0, 0, 0};
    char reversed[29], buffer[8192], *out = buffer;
    int code, precision, i;
    xxemul_status status;
    if (!length || (length == 1 && (format[0] == 'G' || format[0] == 'g')))
        return bcl_decimal_text(h, vm, input, culture, text, size);
    if (!culture) culture = number_current(h);
    status = decimal_load(vm, input, &number);
    if (status != XXEMUL_STATUS_OK) return status;
    while (!decimal_words_zero(&number.coefficient))
        reversed[digits.count++] = (char)('0' + decimal_words_divide10(&number.coefficient));
    for (i = 0; i < digits.count; ++i) digits.text[i] = reversed[digits.count - i - 1];
    digits.scale = digits.count ? digits.count - (int)number.scale : 0;
    digits.negative = number.negative && digits.count != 0;
    code = primitive_format_code(format, length, &precision);
    if (!code) return primitive_custom_format(h, culture, format, length, digits, text, size);
    /* Unlike G, a precision drops the trailing zeros. G0 has 29 digits. */
    if (code == 'G' && precision <= 0) precision = 29;
    if (!strchr("CEFGNP", code))
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Format specifier was invalid.", NULL);
    out = primitive_standard_digits(out, sizeof(buffer), &digits, code, format[0] >= 'a', precision, culture);
    *size = (size_t)(out - buffer);
    *text = host_string(h, buffer, *size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static everyday_number_status decimal_parse_text(const char *text, size_t length, unsigned styles, decimal_number *number)
{
    size_t i = 0, fractional = 0, discarded = 0, significant = 0;
    unsigned stored = 0;
    unsigned char digits[50];
    int has_digit = 0, has_point = 0, has_sign = 0;
    if (!text) return EVERYDAY_NUMBER_FORMAT;
    if (styles & 1u) while (i < length && number_white_space(text[i])) ++i;
    if ((styles & 4u) && i < length && (text[i] == '-' || text[i] == '+')) {
        number->negative = text[i++] == '-';
        has_sign = 1;
    }
    for (; i < length; ++i) {
        if (text[i] >= '0' && text[i] <= '9') {
            unsigned digit = (unsigned)(text[i] - '0');
            has_digit = 1;
            if (has_point) ++fractional;
            if (digit || stored) {
                if (significant < sizeof(digits)) digits[significant] = (unsigned char)digit;
                ++significant;
            }
            /* Thirty significant digits leave a guard digit beyond the
             * coefficient. */
            if (stored == 30) ++discarded;
            else if (digit || stored) {
                const decimal_words item = {{digit}};
                decimal_words_scale(&number->coefficient, 1);
                decimal_words_add(&number->coefficient, &item);
                ++stored;
            }
        } else if (!has_point && (styles & 32u) && text[i] == '.') has_point = 1;
        else if (has_point || !(styles & 64u) || text[i] != ',' || !has_digit) break;
    }
    if (!has_digit) return EVERYDAY_NUMBER_FORMAT;
    if (styles & 2u) while (i < length && number_white_space(text[i])) ++i;
    if (!has_sign && (styles & 8u) && i < length && (text[i] == '-' || text[i] == '+')) {
        number->negative = text[i++] == '-';
        if (styles & 2u) while (i < length && number_white_space(text[i])) ++i;
    }
    while (i < length && !text[i]) ++i;
    if (i != length) return EVERYDAY_NUMBER_FORMAT;
    if (discarded > fractional) return EVERYDAY_NUMBER_OVERFLOW;
    fractional -= discarded;
    if (fractional > 58) {
        number->coefficient = (decimal_words){{0}};
        number->scale = 28;
        return EVERYDAY_NUMBER_OK;
    }
    number->scale = (unsigned)fractional;
    /* As the CLR: a zero written without a point has no sign. */
    if (!significant && !has_point) number->negative = 0;
    {
        /* Rounding as the CLR does it: a dropped 5 after an even digit rounds
         * up only for a digit other than 0 among the next twenty. */
        static const decimal_words one = {{1}};
        static const decimal_words maximum = {{UINT32_MAX, UINT32_MAX, UINT32_MAX}};
        size_t kept = stored, look;
        unsigned digit = 0;
        int up;
        while (number->scale > 28 || !decimal_words_fit(&number->coefficient)) {
            if (!number->scale) return EVERYDAY_NUMBER_OVERFLOW;
            digit = decimal_words_divide10(&number->coefficient);
            --number->scale;
            --kept;
        }
        up = digit > 5 || (digit == 5 && (number->coefficient.limb[0] & 1u));
        if (digit == 5 && !up)
            for (look = kept + 1; !up && look < significant && look < sizeof(digits) && look <= kept + 20; ++look)
                up = digits[look] != 0;
        if (up && !decimal_words_compare(&number->coefficient, &maximum)) {
            if (!number->scale) return EVERYDAY_NUMBER_OVERFLOW;
            number->coefficient = (decimal_words){{UINT32_C(0x9999999A), UINT32_C(0x99999999), UINT32_C(0x19999999)}};
            --number->scale;
        } else if (up) decimal_words_add(&number->coefficient, &one);
    }
    return EVERYDAY_NUMBER_OK;
}

static xxemul_status decimal_parse(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                   const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out)
{
    const char *sig = m->signature;
    int try_parse = !strcmp(m->name, "TryParse");
    size_t length = 0;
    int64_t styles = 111;
    const char *text;
    char *normalized;
    const number_culture *culture;
    xxemul_status status;
    decimal_number number = {0};
    everyday_number_status parsed;
    if (try_parse) {
        if (!((count == 2 && !strcmp(sig, "(System.String,System.Decimal&)System.Boolean")) ||
              (count == 4 && !strcmp(sig, "(System.String,System.Globalization.NumberStyles,System.IFormatProvider,System.Decimal&)System.Boolean"))))
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        --count;
    } else if (!((count == 1 && !strcmp(sig, "(System.String)System.Decimal")) ||
                 (count == 2 && (!strcmp(sig, "(System.String,System.Globalization.NumberStyles)System.Decimal") ||
                                 !strcmp(sig, "(System.String,System.IFormatProvider)System.Decimal"))) ||
                 (count == 3 && !strcmp(sig, "(System.String,System.Globalization.NumberStyles,System.IFormatProvider)System.Decimal"))))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (strstr(sig, "System.Globalization.NumberStyles") && !integer(a[1], &styles)) return XXEMUL_STATUS_DECODE_ERROR;
    if (styles < 0 || styles > 511) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    status = number_provider(h, vm, strstr(sig, "System.IFormatProvider") ? a[count - 1] : object_value(0), &culture);
    if (status != XXEMUL_STATUS_OK) return status;
    text = get_string(vm, a[0], &length);
    if (!text && !try_parse)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "String");
    normalized = NULL;
    if (text) {
        int found = number_styled(culture, text, length, (unsigned)styles, 0, &normalized, &length);
        if (found < 0) return XXEMUL_STATUS_LIMIT_REACHED;
        if (!found) text = NULL;
        styles = 36;
    }
    parsed = !text ? EVERYDAY_NUMBER_FORMAT : decimal_parse_text(normalized ? normalized : text, length, (unsigned)styles, &number);
    free(normalized);
    if (try_parse) {
        xxemul_dotnet_value item;
        if (parsed != EVERYDAY_NUMBER_OK) number = (decimal_number){0};
        status = decimal_result(vm, &number, &item);
        if (status != XXEMUL_STATUS_OK) return status;
        status = xxemul_dotnet_vm_write_reference(vm, a[count], item);
        if (status != XXEMUL_STATUS_OK) return status;
        *out = value(XXEMUL_DOTNET_VALUE_I4, parsed == EVERYDAY_NUMBER_OK);
        return XXEMUL_STATUS_OK;
    }
    if (parsed == EVERYDAY_NUMBER_FORMAT) return everyday_number_error(vm, parsed, 4);
    if (parsed == EVERYDAY_NUMBER_OVERFLOW) return xxemul_dotnet_vm_raise_detail(vm, "System.OverflowException",
        "Value was either too large or too small for a Decimal.", NULL);
    return decimal_result(vm, &number, out);
}

static const double decimal_double_powers[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19,
                                               1e20, 1e21, 1e22, 1e23, 1e24, 1e25, 1e26, 1e27, 1e28};

static xxemul_status decimal_from_numeric(xxemul_dotnet_vm *vm, const xxemul_dotnet_type *type,
                                         xxemul_dotnet_value input, decimal_number *number)
{
    uint64_t magnitude;
    int64_t signed_value;
    if (type->element_type == 12 || type->element_type == 13) {
        double scalar = everyday_number(input);
        /* VarDecFromR8 and VarDecFromR4 scale the number as a Double to 15 or 7
         * digits and round that to even: the last digit can differ from the
         * digits of the text. */
        const int digits = type->element_type == 12 ? 7 : 15;
        const double limit = type->element_type == 12 ? 1e6 : 1e14;
        double scaled = fabs(scalar), rest;
        int exponent, scale;
        *number = (decimal_number){0};
        if (!isfinite(scalar) || scaled >= 0x1p96)
            return xxemul_dotnet_vm_raise_detail(vm, "System.OverflowException",
                "Value was either too large or too small for a Decimal.", NULL);
        frexp(scaled, &exponent);
        if (scaled == 0.0 || exponent < -94) return XXEMUL_STATUS_OK;
        /* Not more than one below the number of digits after the point. */
        scale = digits - 1 - (int)floor(exponent * 19728 / 65536.0);
        if (scale > 28) scale = 28;
        if (scale >= 0) scaled *= decimal_double_powers[scale];
        else if (scale != -1 || scaled >= limit * 10) scaled /= decimal_double_powers[-scale];
        else scale = 0;
        if (scaled < limit && scale < 28) {
            scaled *= 10;
            ++scale;
        }
        magnitude = (uint64_t)scaled;
        rest = scaled - (double)magnitude;
        if (rest > 0.5 || (rest == 0.5 && (magnitude & 1))) ++magnitude;
        if (!magnitude) return XXEMUL_STATUS_OK;
        while (scale > 0 && magnitude % 10 == 0) {
            magnitude /= 10;
            --scale;
        }
        number->negative = scalar < 0;
        number->coefficient.limb[0] = (uint32_t)magnitude;
        number->coefficient.limb[1] = (uint32_t)(magnitude >> 32);
        if (scale < 0) decimal_words_scale(&number->coefficient, (unsigned)-scale);
        else number->scale = (unsigned)scale;
        if (!decimal_fit_words(number, 0))
            return xxemul_dotnet_vm_raise_detail(vm, "System.OverflowException",
                "Value was either too large or too small for a Decimal.", NULL);
        return XXEMUL_STATUS_OK;
    }
    if (type->element_type < 3 || type->element_type > 11) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *number = (decimal_number){0};
    if (primitive_integer_signed(type->element_type)) {
        if (!integer(input, &signed_value)) return XXEMUL_STATUS_DECODE_ERROR;
        number->negative = signed_value < 0;
        magnitude = number->negative ? UINT64_C(0) - (uint64_t)signed_value : (uint64_t)signed_value;
    } else magnitude = type->element_type == 11 ? input.bits : (uint32_t)input.bits;
    number->coefficient.limb[0] = (uint32_t)magnitude;
    number->coefficient.limb[1] = (uint32_t)(magnitude >> 32);
    return XXEMUL_STATUS_OK;
}

/* The bits of the number as VarR8FromDec gives it: one division, not the nearest value. */
static uint64_t decimal_to_double(const decimal_number *number, int single)
{
    double result = ((double)((uint64_t)number->coefficient.limb[1] << 32 | number->coefficient.limb[0]) +
                     (double)number->coefficient.limb[2] * 18446744073709551616.0) / decimal_double_powers[number->scale <= 28 ? number->scale : 28];
    uint64_t bits;
    if (number->negative) result = -result;
    if (single) result = (float)result;
    memcpy(&bits, &result, sizeof(bits));
    return bits;
}

static xxemul_status decimal_to_integer(xxemul_dotnet_vm *vm, decimal_number number, const xxemul_dotnet_type *type,
                                        xxemul_dotnet_value *result)
{
    uint64_t magnitude, limit;
    unsigned width;
    if (type->element_type < 3 || type->element_type > 11) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    decimal_round(&number, 0, 4);
    width = primitive_integer_width(type->element_type, vm);
    magnitude = ((uint64_t)number.coefficient.limb[1] << 32) | number.coefficient.limb[0];
    if (primitive_integer_signed(type->element_type)) {
        limit = (UINT64_C(1) << (width - 1)) - (number.negative ? 0u : 1u);
    } else limit = number.negative ? 0 : UINT64_MAX >> (64 - width);
    if (number.coefficient.limb[2] || magnitude > limit)
        return everyday_number_error(vm, EVERYDAY_NUMBER_OVERFLOW, type->element_type);
    if (number.negative) magnitude = UINT64_C(0) - magnitude;
    *result = width == 64 ? value(XXEMUL_DOTNET_VALUE_I8, magnitude) : value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)magnitude);
    return XXEMUL_STATUS_OK;
}

static xxemul_status decimal_constructor(xxemul_dotnet_vm *vm, const xxemul_dotnet_signature *signature,
                                          const xxemul_dotnet_value *a, size_t count)
{
    decimal_number number = {0};
    xxemul_dotnet_value receiver = a[0];
    size_t i;
    xxemul_status status;
    if (count == 6 && !strcmp(signature->parameters[4].name, "System.Byte")) {
        if (a[5].bits > 28) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
        for (i = 0; i < 3; ++i) number.coefficient.limb[i] = (uint32_t)a[i + 1].bits;
        number.negative = a[4].bits != 0;
        number.scale = (unsigned)a[5].bits;
    } else if (count == 2 && !strcmp(signature->parameters->name, "System.Int32[]")) {
        uint32_t array = (uint32_t)a[1].bits;
        size_t length;
        xxemul_dotnet_value item = {0};
        if (!array) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        status = xxemul_dotnet_vm_array_length(vm, array, &length);
        if (status != XXEMUL_STATUS_OK || length != 4) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        for (i = 0; i < 4; ++i) {
            status = xxemul_dotnet_vm_array_get(vm, array, i, &item);
            if (status != XXEMUL_STATUS_OK) return status;
            if (i < 3) number.coefficient.limb[i] = (uint32_t)item.bits;
        }
        if (!decimal_decode_flags(&number, (uint32_t)item.bits)) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    } else if (count == 2) {
        status = decimal_from_numeric(vm, signature->parameters, a[1], &number);
        if (status != XXEMUL_STATUS_OK) return status;
    } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return decimal_store(vm, &number, &receiver);
}

static xxemul_status decimal_get_bits(xxemul_dotnet_vm *vm, const decimal_number *number, xxemul_dotnet_value *result)
{
    uint32_t array;
    size_t i;
    xxemul_status status = xxemul_dotnet_vm_new_array(vm, "System.Int32", 4, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0; i < 4; ++i) {
        xxemul_dotnet_value item = value(XXEMUL_DOTNET_VALUE_I4, i < 3 ? number->coefficient.limb[i] : decimal_flags(number));
        status = xxemul_dotnet_vm_array_set(vm, array, i, item);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    *result = object_value(array);
    return XXEMUL_STATUS_OK;
}

static int decimal_boxed(xxemul_dotnet_vm *vm, xxemul_dotnet_value item)
{
    const char *name = item.kind == XXEMUL_DOTNET_VALUE_OBJECT ? xxemul_dotnet_vm_object_type(vm, (uint32_t)item.bits) : NULL;
    return name && !strcmp(name, decimal_type.name);
}

static xxemul_status decimal_to_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_signature *signature,
                                       const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result)
{
    char *text;
    const char *format = NULL;
    const number_culture *culture = NULL;
    size_t format_length = 0, length, i;
    xxemul_status status;
    for (i = 1; i < count; ++i) {
        const char *type = signature->parameters[i - 1].name;
        if (!strcmp(type, "System.String")) {
            if (a[i].bits) {
                format = get_string(vm, a[i], &format_length);
                if (!format) return XXEMUL_STATUS_DECODE_ERROR;
            }
        } else if (strcmp(type, "System.IFormatProvider")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        else if ((status = number_provider(h, vm, a[i], &culture)) != XXEMUL_STATUS_OK) return status;
    }
    status = bcl_decimal_format(h, vm, a[0], culture, format, format_length, &text, &length);
    if (status != XXEMUL_STATUS_OK) return status;
    status = text_result(vm, text, length, result);
    host_free(h, text, length + 1);
    return status;
}

static xxemul_status bcl_decimal_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                      const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *result, int *handled)
{
    const xxemul_dotnet_signature *signature;
    const char *name = m->name;
    decimal_number left, right;
    xxemul_status status;
    int order;
    *handled = 0;
    if (strcmp(m->type_name, decimal_type.name)) {
        if ((!strcmp(m->type_name, "System.Object") || !strcmp(m->type_name, "System.ValueType")) && count &&
            (!strcmp(name, "ToString") || !strcmp(name, "Equals") || !strcmp(name, "GetHashCode"))) {
            if (!decimal_boxed(vm, a[0])) return XXEMUL_STATUS_OK;
        } else if ((strcmp(m->type_name, "System.Math") && strcmp(m->type_name, "System.Convert")) ||
                   strncmp(m->signature, "(System.Decimal", sizeof("(System.Decimal") - 1))
            return XXEMUL_STATUS_OK;
    }
    *handled = 1;
    signature = &((const xxemul_dotnet_method *)m)->signature;
    if (count != signature->parameter_count + (size_t)m->has_this || !count) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!m->has_this && (!strcmp(name, "Parse") || !strcmp(name, "TryParse"))) return decimal_parse(h, vm, m, a, count, result);
    if (!strcmp(name, ".ctor") && m->has_this) return decimal_constructor(vm, signature, a, count);
    if (!strcmp(name, "ToString") && !m->has_this && count <= 2) {
        const xxemul_dotnet_signature rest = {.parameters = signature->parameters + 1, .parameter_count = count - 1};
        return decimal_to_string(h, vm, &rest, a, count, result);
    }
    if (!strcmp(name, "ToString") && m->has_this) return decimal_to_string(h, vm, signature, a, count, result);
    if ((!strcmp(name, "op_Implicit") || !strcmp(name, "op_Explicit")) && count == 1 &&
        !strcmp(signature->return_type.name, decimal_type.name)) {
        status = decimal_from_numeric(vm, signature->parameters, a[0], &left);
        return status == XXEMUL_STATUS_OK ? decimal_result(vm, &left, result) : status;
    }
    status = decimal_load(vm, a[0], &left);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!strcmp(name, "Round")) {
        int64_t scale = 0, mode = 0;
        size_t i;
        if (count > 3) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        for (i = 1; i < count; ++i) {
            const char *type = signature->parameters[i].name;
            if (!strcmp(type, "System.Int32")) {
                if (!integer(a[i], &scale) || scale < 0 || scale > 28)
                    return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            } else if (!strcmp(type, "System.MidpointRounding")) {
                if (!integer(a[i], &mode) || mode < 0 || mode > 1)
                    return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            } else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        decimal_round(&left, (unsigned)scale, (int)mode);
        return decimal_result(vm, &left, result);
    }
    if (count == 1) {
        if (!strcmp(signature->return_type.name, "System.Double") || !strcmp(signature->return_type.name, "System.Single")) {
            *result = value(XXEMUL_DOTNET_VALUE_F, decimal_to_double(&left, signature->return_type.name[7] == 'S'));
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "GetHashCode")) {
            const uint64_t bits = decimal_to_double(&left, 0);
            *result = value(XXEMUL_DOTNET_VALUE_I4, bits << 1 ? ((uint32_t)bits & UINT32_C(0xfffffff0)) ^ (uint32_t)(bits >> 32) : 0u);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "GetBits")) return decimal_get_bits(vm, &left, result);
        if (!strcmp(name, "Negate") || !strcmp(name, "op_UnaryNegation")) left.negative = !left.negative;
        else if (!strcmp(name, "Abs")) left.negative = 0;
        else if (!strcmp(name, "Floor")) decimal_round(&left, 0, 3);
        else if (!strcmp(name, "Ceiling")) decimal_round(&left, 0, 2);
        else if (!strcmp(name, "Truncate")) decimal_round(&left, 0, 4);
        else if (!strcmp(name, "op_Increment") || !strcmp(name, "op_Decrement")) {
            decimal_number one = {.coefficient = {{1}}};
            return decimal_add(vm, left, one, !strcmp(name, "op_Decrement"), result);
        } else if (!strcmp(name, "op_Explicit") || !strcmp(name, "ToByte") || !strcmp(name, "ToSByte") ||
                   !strcmp(name, "ToInt16") || !strcmp(name, "ToUInt16") || !strcmp(name, "ToInt32") ||
                   !strcmp(name, "ToUInt32") || !strcmp(name, "ToInt64") || !strcmp(name, "ToUInt64")) {
            if (!strcmp(m->type_name, "System.Convert")) decimal_round(&left, 0, 0);
            return decimal_to_integer(vm, left, &signature->return_type, result);
        }
        else if (!strcmp(name, "Sign")) {
            *result = value(XXEMUL_DOTNET_VALUE_I4, decimal_words_zero(&left.coefficient) ? 0u : left.negative ? UINT32_MAX : 1u);
            return XXEMUL_STATUS_OK;
        } else if (strcmp(name, "op_UnaryPlus")) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return decimal_result(vm, &left, result);
    }
    if (count != 2) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT && !decimal_boxed(vm, a[1])) {
        if (!strcmp(name, "Equals")) {
            *result = value(XXEMUL_DOTNET_VALUE_I4, 0);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(name, "CompareTo")) {
            if (a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            *result = value(XXEMUL_DOTNET_VALUE_I4, 1);
            return XXEMUL_STATUS_OK;
        }
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    status = decimal_load(vm, a[1], &right);
    if (status != XXEMUL_STATUS_OK) return status;
    if (!strcmp(name, "Add") || !strcmp(name, "op_Addition")) return decimal_add(vm, left, right, 0, result);
    if (!strcmp(name, "Subtract") || !strcmp(name, "op_Subtraction")) return decimal_add(vm, left, right, 1, result);
    if (!strcmp(name, "Multiply") || !strcmp(name, "op_Multiply")) return decimal_multiply(vm, &left, &right, result);
    if (!strcmp(name, "Divide") || !strcmp(name, "op_Division")) return decimal_divide(vm, &left, &right, result);
    if (!strcmp(name, "Remainder") || !strcmp(name, "op_Modulus")) return decimal_remainder(vm, left, right, result);
    order = decimal_compare(left, right);
    if (!strcmp(name, "Compare") || !strcmp(name, "CompareTo")) *result = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)order);
    else if (!strcmp(name, "Equals") || !strcmp(name, "op_Equality")) *result = value(XXEMUL_DOTNET_VALUE_I4, order == 0);
    else if (!strcmp(name, "op_Inequality")) *result = value(XXEMUL_DOTNET_VALUE_I4, order != 0);
    else if (!strcmp(name, "op_GreaterThan")) *result = value(XXEMUL_DOTNET_VALUE_I4, order > 0);
    else if (!strcmp(name, "op_GreaterThanOrEqual")) *result = value(XXEMUL_DOTNET_VALUE_I4, order >= 0);
    else if (!strcmp(name, "op_LessThan")) *result = value(XXEMUL_DOTNET_VALUE_I4, order < 0);
    else if (!strcmp(name, "op_LessThanOrEqual")) *result = value(XXEMUL_DOTNET_VALUE_I4, order <= 0);
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return XXEMUL_STATUS_OK;
}
