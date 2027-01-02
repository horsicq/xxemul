/* The buffer's indirections also serve filebuf, whose get area can use CRT
 * stream cells. Access the guest pointer/count pair even for basic_stringbuf. */
typedef struct win_input_area {
    uint64_t pointer_cell, count_cell, pointer, count, base;
} win_input_area;

static int win_input_area_get(xxemul_windows *process, uint64_t buffer, win_input_area *area)
{
    const uint8_t word = win_word_size(process->emulator);
    const win_stream_layout *layout = win_stream_layout_for(word);
    uint64_t base_cell;
    return win_load(process, buffer + layout->indirect_read_base, word, &base_cell) &&
           win_load(process, buffer + layout->indirect_read_next, word, &area->pointer_cell) &&
           win_load(process, buffer + layout->indirect_read_count, word, &area->count_cell) &&
           base_cell && area->pointer_cell && area->count_cell &&
           win_load(process, base_cell, word, &area->base) &&
           win_load(process, area->pointer_cell, word, &area->pointer) &&
           win_load(process, area->count_cell, 4u, &area->count);
}

static int win_input_advance(xxemul_windows *process, const win_input_area *area, unsigned unit, int advance)
{
    const uint8_t word = win_word_size(process->emulator);
    const uint64_t next = advance ? area->pointer + unit : area->pointer - unit;
    const uint64_t count = advance ? area->count - 1u : area->count + 1u;
    return win_store(process, area->pointer_cell, word, next) && win_store(process, area->count_cell, 4u, count);
}

static uint64_t win_input_eof(unsigned unit)
{
    return unit == 2u ? UINT16_MAX : UINT32_MAX;
}

/* _Chcount follows the Win32/Win64 istream vbptr, at an aligned offset. */
#define WIN_ISTREAM_GCOUNT 8u
#define WIN_INPUT_SCRATCH 640u

enum { WIN_INPUT_PENDING_NONE, WIN_INPUT_PENDING_PEEK, WIN_INPUT_PENDING_GET,
       WIN_INPUT_PENDING_SKIP, WIN_INPUT_PENDING_LINE, WIN_INPUT_PENDING_UFLOW,
       WIN_INPUT_PENDING_PBACK, WIN_INPUT_PENDING_SEEK, WIN_INPUT_PENDING_READ };

static xxemul_status win_input_invoke(xxemul_windows *process, win_variant_reference_frame *frame,
                                     unsigned slot, const uint64_t *args, unsigned count,
                                     unsigned phase, xxemul_step_info *info)
{
    uint64_t method;
    if (!win_variant_reference_method(process, frame->source, slot, &method)) return XXEMUL_STATUS_ADDRESS_FAULT;
    frame->bytes[4] = (uint8_t)phase;
    return win_guest_member_invoke(process, frame, method, frame->source, args, count, info);
}

static xxemul_status win_input_finish(xxemul_windows *process, win_variant_reference_frame *frame,
                                     uint64_t result, xxemul_status status, xxemul_step_info *info)
{
    win_thread_context *thread = &process->threads[process->thread_current];
    if (frame == &thread->variant_references[thread->variant_reference_depth]) ++thread->variant_reference_depth;
    const unsigned op = frame->bytes[2];
    status = win_variant_reference_finish(process, frame, result, status, info);
    if (status == XXEMUL_STATUS_OK && win_word_size(process->emulator) == 4u &&
        (op == WIN_INPUT_GCOUNT || op == WIN_INPUT_BASE_READ || op == WIN_INPUT_BASE_SHOWMANY))
        process->emulator->x86.gpr[XXEMUL_X86_RDX] = result >> 32u;
    return status;
}

static xxemul_status win_input_finish_state(xxemul_windows *process, win_variant_reference_frame *frame,
                                           uint64_t result, uint64_t state, uint64_t count, xxemul_step_info *info)
{
    const uint8_t word = win_word_size(process->emulator);
    const win_stream_layout *layout = win_stream_layout_for(word);
    if (count != UINT64_MAX && !win_store(process, frame->destination + WIN_ISTREAM_GCOUNT, 8u, count))
        return win_input_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
    const xxemul_status status = win_stream_state_set(process, layout, frame->retain_method, state);
    return win_input_finish(process, frame, result, status, info);
}

/* A buffered character needs no virtual call. When the get area is empty,
 * the guest underflow or uflow determines whether input has ended. */
static int win_input_buffered(xxemul_windows *process, uint64_t buffer, uint8_t unit,
                              int consume, uint64_t *character)
{
    win_input_area area;
    if (!win_input_area_get(process, buffer, &area)) return -1;
    if (!area.pointer || (int32_t)area.count <= 0) return 0;
    if (!win_load(process, area.pointer, unit, character) ||
        (consume && !win_input_advance(process, &area, unit, 1))) return -1;
    return 1;
}

static xxemul_status win_input_load_character(xxemul_windows *process, win_variant_reference_frame *frame,
                                             int consume, unsigned pending, uint64_t *ch,
                                             int *complete, xxemul_step_info *info)
{
    const int buffered = win_input_buffered(process, frame->source, frame->bytes[3], consume, ch);
    *complete = buffered != 0;
    if (buffered < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (buffered > 0) return XXEMUL_STATUS_OK;
    return win_input_invoke(process, frame, consume ? 7u : 6u, NULL, 0u, pending, info);
}

static unsigned win_input_radix(unsigned flags)
{
    switch (flags & WIN_IOS_BASEFIELD) {
        case WIN_IOS_DEC: return 10u;
        case WIN_IOS_HEX: return 16u;
        case WIN_IOS_OCT: return 8u;
        default: return 0u;
    }
}

/* Punctuation and the current group span streambuf callbacks. The built-in
 * named facets use one repeating size and single-byte ASCII separators. */
enum {
    WIN_INPUT_POINT = 7, WIN_INPUT_SEPARATOR, WIN_INPUT_GROUP_SIZE,
    WIN_INPUT_GROUP_DIGITS, WIN_INPUT_GROUPED, WIN_INPUT_BAD_GROUP
};

static int win_input_punctuation(xxemul_windows *process, const win_api *api, win_variant_reference_frame *frame)
{
    const uint8_t word = api->abi_word_size, unit = frame->bytes[3];
    uint64_t facet, grouping, size, point, separator;
    if (!win_stream_numpunct_facet(process, api, unit, frame->retain_method, &facet)) return 0;
    if (!facet) return 1;
    const uint64_t data = win_stream_module_data(process, api->module);
    if (facet != data + (unit == 2u ? WIN_LOC_DE_WNUM_PUNCT : WIN_LOC_DE_NUM_PUNCT) &&
        facet != data + (unit == 2u ? WIN_LOC_US_WNUM_PUNCT : WIN_LOC_US_NUM_PUNCT)) return 1;
    if (!win_load(process, facet + 2u * word, word, &grouping) || !win_load(process, grouping, 1u, &size) ||
        !win_load(process, facet + 3u * word, unit, &point) ||
        !win_load(process, facet + 3u * word + unit, unit, &separator)) return 0;
    frame->bytes[WIN_INPUT_POINT] = (uint8_t)point;
    frame->bytes[WIN_INPUT_SEPARATOR] = (uint8_t)separator;
    frame->bytes[WIN_INPUT_GROUP_SIZE] = (uint8_t)size;
    return 1;
}

static int win_input_numeric_char(unsigned op, unsigned flags, const char *token, size_t length, uint64_t ch)
{
    if (ch > 127u) return 0;
    if (op == WIN_INPUT_BOOL && (flags & WIN_IOS_BOOLALPHA)) {
        const char *word = (!length ? ch == 't' : token[0] == 't') ? "true" : "false";
        return length < strlen(word) && ch == (uint8_t)word[length];
    }
    const char *digits = token + (token[0] == '+' || token[0] == '-');
    if (!length && (ch == '+' || ch == '-')) return 1;
    if (op == WIN_INPUT_DOUBLE || op == WIN_INPUT_FLOAT) {
        const int hex = digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X');
        const char *markers = hex ? "pP" : "eE";
        if (ch >= '0' && ch <= '9') return 1;
        if (ch == '+' || ch == '-') return length && strchr(markers, token[length - 1u]) != NULL;
        if (ch == 'x' || ch == 'X') return digits[0] == '0' && !digits[1];
        if (strpbrk(digits, markers)) return 0;
        if (ch == '.') return !strchr(digits, '.');
        if (hex && ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return 1;
        if (ch == (uint8_t)markers[0] || ch == (uint8_t)markers[1]) {
            if (hex) digits += 2;
            return strpbrk(digits, hex ? "0123456789abcdefABCDEF" : "0123456789") != NULL;
        }
        return 0;
    }
    unsigned radix = win_input_radix(flags);
    if ((ch == 'x' || ch == 'X') && (radix == 0u || radix == 16u) && digits[0] == '0' && !digits[1]) return 1;
    if (!radix) {
        radix = digits[0] != '0' ? 10u : digits[1] == 'x' || digits[1] == 'X' ? 16u : 8u;
    }
    if (ch >= '0' && ch <= '9') return ch - '0' < radix;
    return radix == 16u && ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'));
}

/* A token can have more digits than its buffer holds. Leading zeros and the
 * digits past the last place are not kept; for a floating-point number the
 * scale counts decimal powers for decimal input or binary powers for hex. */
static int win_input_keep_character(unsigned op, const char *token, size_t length, size_t capacity, uint64_t ch, int64_t *scale)
{
    const char *digits = token + (token[0] == '+' || token[0] == '-');
    if (op == WIN_INPUT_DOUBLE || op == WIN_INPUT_FLOAT) {
        const int hex = digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X');
        const int step = hex ? 4 : 1;
        const int fraction = strchr(digits, '.') != NULL;
        if (hex) digits += 2;
        if (strpbrk(digits, hex ? "pP" : "eE")) return length + 1u < capacity;
        if (!(ch >= '0' && ch <= '9') &&
            !(hex && ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))) return 1;
        /* Keep a significant zero in .0 and distinguish 00 from a possible 0x prefix. */
        if (ch == '0' && strchr(digits, '0') && (hex || fraction || digits[1]) &&
            !strpbrk(digits, hex ? "123456789abcdefABCDEF" : "123456789")) {
            if (fraction) *scale -= step;
            return 0;
        }
        if (length + 32u < capacity) return 1;
        if (!fraction) *scale += step;
        return 0;
    }
    if (digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) digits += 2;
    if (ch == '0' && digits[0] == '0' && digits[1] == '0' && !digits[2]) return 0;
    return length + 1u < capacity;
}

/* Puts the scale into the exponent. A token without a complete exponent
 * stays as it is and fails later. */
static void win_input_scale_token(char *token, size_t capacity, int64_t scale)
{
    const int hex = strpbrk(token, "xX") != NULL;
    char *exponent = strpbrk(token, hex ? "pP" : "eE"), *end = NULL;
    const size_t length = exponent ? (size_t)(exponent - token) : strlen(token);
    if (exponent) {
        const long value = strtol(exponent + 1, &end, 10);
        if (end == exponent + 1 || *end) return;
        if (value > 0 && scale > INT64_MAX - value) scale = INT64_MAX;
        else if (value < 0 && scale < INT64_MIN - value) scale = INT64_MIN;
        else scale += value;
    }
    (void)snprintf(token + length, capacity - length, "%c%lld", hex ? 'p' : 'e', (long long)scale);
}

static int win_input_store_number(xxemul_windows *process, uint64_t destination, unsigned op,
                                  unsigned flags, const char *token, uint64_t *state)
{
    uint64_t bits = 0u;
    uint8_t width = 4u;
    char *end = NULL;
    const char *digits = token;
    const int saved_errno = errno;
    errno = 0;
    if (op == WIN_INPUT_BOOL && (flags & WIN_IOS_BOOLALPHA)) {
        width = 1u;
        bits = !strcmp(token, "true");
        if (!bits && strcmp(token, "false")) *state |= WIN_IOS_FAIL;
    } else if (op == WIN_INPUT_DOUBLE || op == WIN_INPUT_FLOAT) {
        double value = strtod(token, &end);
        if (*end) value = 0.0; /* an exponent without digits */
        if (op == WIN_INPUT_FLOAT) {
            const float rounded = (float)value;
            uint32_t float_bits;
            memcpy(&float_bits, &rounded, sizeof(float_bits));
            bits = float_bits;
        } else {
            width = 8u;
            memcpy(&bits, &value, sizeof(bits));
        }
    } else if (op == WIN_INPUT_I32 || op == WIN_INPUT_I64) {
        int64_t value = strtoll(token, &end, (int)win_input_radix(flags));
        width = op == WIN_INPUT_I64 ? 8u : 4u;
        if (width == 4u && (value < INT32_MIN || value > INT32_MAX)) {
            *state |= WIN_IOS_FAIL;
            value = value < 0 ? INT32_MIN : INT32_MAX;
        }
        bits = (uint64_t)value;
    } else {
        const unsigned radix = win_input_radix(flags);
        const int negative = token[0] == '-';
        digits = token + negative;
        bits = strtoull(digits, &end, (int)radix);
        width = op == WIN_INPUT_U64 ? 8u : op == WIN_INPUT_BOOL ? 1u : 4u;
        if (width == 4u && bits > UINT32_MAX) { *state |= WIN_IOS_FAIL; bits = UINT32_MAX; }
        else if (negative && errno != ERANGE) bits = 0u - bits;
        if (width == 1u && bits > 1u) { *state |= WIN_IOS_FAIL; bits = 1u; }
    }
    if (errno == ERANGE || (end && (end == digits || *end))) *state |= WIN_IOS_FAIL;
    errno = saved_errno;
    return win_store(process, destination, width, bits);
}

static xxemul_status win_input_run(xxemul_windows *process, win_variant_reference_frame *frame,
                                  uint64_t callback, xxemul_step_info *info)
{
    const unsigned op = frame->bytes[2];
    const uint8_t unit = frame->bytes[3];
    const uint64_t eof = win_input_eof(unit);
    const unsigned phase = frame->bytes[4];
    const uint64_t scratch = frame->call_sp + 64u;
    const int numeric = op >= WIN_INPUT_I32 && op <= WIN_INPUT_FLOAT;
    const int line = op == WIN_INPUT_LINE || op == WIN_INPUT_LINE_DEFAULT;
    const int ignore = op == WIN_INPUT_IGNORE;
    const int base_read = op == WIN_INPUT_BASE_READ;
    const int get = op == WIN_INPUT_GET || op == WIN_INPUT_GET_REF;
    const int consuming = get || ignore || base_read;
    const uint8_t word = win_word_size(process->emulator);
    const win_stream_layout *layout = win_stream_layout_for(word);
    const uint64_t stream = frame->destination;
    uint64_t flags = 0u, total = 0u, limit = 0u, delimiter = 0u;
    uint64_t ch = callback & eof, state = 0u, value = stream;
    int have = phase == WIN_INPUT_PENDING_PEEK || phase == WIN_INPUT_PENDING_GET;
    xxemul_status status;
    char token[512] = {0};
    if ((numeric || line || ignore || base_read) &&
        (!win_load(process, scratch, 8u, &limit) || !win_load(process, scratch + 8u, 8u, &total) ||
         !win_load(process, scratch + 16u, 8u, &delimiter))) goto fault;
    if (numeric && (total >= sizeof(token) || !win_read(process, scratch + 24u, token, (size_t)total))) goto fault;
    if ((numeric || op == WIN_INPUT_PREFIX) && !win_load(process, frame->retain_method + layout->flags, 4u, &flags)) goto fault;
    if (phase == WIN_INPUT_PENDING_LINE) {
        if (ch == eof) goto fault;
        if (frame->bytes[6]) goto finish;
    }
    for (;;) {
        if ((ignore || base_read) && total >= limit) break;
        if (numeric && op == WIN_INPUT_BOOL && (flags & WIN_IOS_BOOLALPHA) &&
            (!strcmp(token, "true") || !strcmp(token, "false"))) break;
        if (!have) {
            status = win_input_load_character(process, frame, consuming,
                                              consuming ? WIN_INPUT_PENDING_GET : WIN_INPUT_PENDING_PEEK,
                                              &ch, &have, info);
            if (status != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, status, info);
            if (!have) return status;
        }
        have = 0;
        if (ch == eof) { state |= WIN_IOS_EOF; break; }
        if (frame->bytes[5]) {
            if (ch == ' ' || (ch >= '\t' && ch <= '\r')) {
                status = win_input_load_character(process, frame, 1, WIN_INPUT_PENDING_SKIP, &ch, &have, info);
                if (status != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, status, info);
                if (!have) return status;
                have = 0;
                continue;
            }
            frame->bytes[5] = 0u;
        }
        if (op == WIN_INPUT_PREFIX || get || op == WIN_INPUT_PEEK) break;
        if (ignore || base_read) {
            if (base_read && !win_store(process, frame->retain + total * unit, unit, ch)) goto fault;
            ++total;
            if (ignore && ch == delimiter) break;
        } else if (numeric) {
            if (frame->bytes[WIN_INPUT_SEPARATOR]) {
                const uint8_t size = frame->bytes[WIN_INPUT_GROUP_SIZE];
                const uint8_t digits = frame->bytes[WIN_INPUT_GROUP_DIGITS];
                const int integral = !strpbrk(token, ".eExX");
                if (ch == frame->bytes[WIN_INPUT_SEPARATOR]) {
                    if (!integral || !digits) break;
                    if (digits > size || (frame->bytes[WIN_INPUT_GROUPED] && digits != size))
                        frame->bytes[WIN_INPUT_BAD_GROUP] = 1u;
                    frame->bytes[WIN_INPUT_GROUPED] = 1u;
                    frame->bytes[WIN_INPUT_GROUP_DIGITS] = 0u;
                    goto consume;
                }
                if (integral && ch >= '0' && ch <= '9' && digits <= size)
                    ++frame->bytes[WIN_INPUT_GROUP_DIGITS];
                if (ch == frame->bytes[WIN_INPUT_POINT]) ch = '.';
            }
            if (!win_input_numeric_char(op, (unsigned)flags, token, (size_t)total, ch)) break;
            int64_t scale = (int64_t)delimiter;
            if (win_input_keep_character(op, token, (size_t)total, sizeof(token), ch, &scale)) {
                token[total] = (char)ch;
                if (!win_store(process, scratch + 24u + total++, 1u, ch)) goto fault;
            }
            if ((uint64_t)scale != delimiter) {
                delimiter = (uint64_t)scale;
                if (!win_store(process, scratch + 16u, 8u, delimiter)) goto fault;
            }
        } else {
            if (ch == delimiter) frame->bytes[6] = 1u;
            else if (total + 1u >= limit) { state |= WIN_IOS_FAIL; break; }
            else if (!win_store(process, frame->retain + total * unit, unit, ch)) goto fault;
            ++total;
        }
        if (!win_store(process, scratch + 8u, 8u, total)) goto fault;
consume:
        if (!consuming) {
            status = win_input_load_character(process, frame, 1, WIN_INPUT_PENDING_LINE, &ch, &have, info);
            if (status != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, status, info);
            if (!have) return status;
            have = 0;
            if (frame->bytes[6]) break;
        }
    }

finish:
    if (base_read) return win_input_finish(process, frame, total, XXEMUL_STATUS_OK, info);
    if (numeric) {
        if (frame->bytes[WIN_INPUT_BAD_GROUP] || (frame->bytes[WIN_INPUT_GROUPED] &&
            frame->bytes[WIN_INPUT_GROUP_DIGITS] != frame->bytes[WIN_INPUT_GROUP_SIZE])) state |= WIN_IOS_FAIL;
        if (delimiter) win_input_scale_token(token, sizeof(token), (int64_t)delimiter);
        /* Sentry failure leaves the destination alone. */
        if (frame->bytes[5] && (state & WIN_IOS_EOF)) state |= WIN_IOS_FAIL;
        else if (!win_input_store_number(process, frame->retain, op, (unsigned)flags, token, &state)) goto fault;
        total = UINT64_MAX;
    } else if (line) {
        if (!total) state |= WIN_IOS_FAIL;
        if (limit && !win_store(process, frame->retain + (total - frame->bytes[6]) * unit, unit, 0u)) goto fault;
    } else if (op == WIN_INPUT_PREFIX) {
        if (state & WIN_IOS_EOF) state |= WIN_IOS_FAIL;
        total = UINT64_MAX;
        value = !state;
    } else if (get) {
        if (ch == eof) state |= WIN_IOS_FAIL;
        else {
            total = 1u;
            if (op == WIN_INPUT_GET_REF && !win_store(process, frame->retain, unit, ch)) goto fault;
        }
        if (op == WIN_INPUT_GET) value = ch;
    } else if (op == WIN_INPUT_PEEK) value = ch;
    return win_input_finish_state(process, frame, value, state, total, info);

fault:
    return win_input_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static xxemul_status win_input_buffer_call(xxemul_windows *process, win_variant_reference_frame *frame,
                                          const uint64_t *arg, xxemul_step_info *info)
{
    const uint8_t unit = frame->bytes[3];
    const unsigned op = frame->bytes[2];
    const uint64_t object = frame->source;
    const uint64_t eof = win_input_eof(unit);
    uint64_t result = eof;
    int complete;
    xxemul_status status;
    switch (op) {
        case WIN_INPUT_BASE_SHOWMANY: result = 0u; break;
        case WIN_INPUT_BASE_UNDERFLOW:
        case WIN_INPUT_BASE_PBACKFAIL: break;
        case WIN_INPUT_BASE_UFLOW:
            return win_input_invoke(process, frame, 6u, NULL, 0u, WIN_INPUT_PENDING_UFLOW, info);
        case WIN_INPUT_BUFFER_UNGET:
        case WIN_INPUT_BUFFER_PUTBACK: {
            win_input_area area;
            uint64_t previous;
            if (!win_input_area_get(process, object, &area)) goto fault;
            if (area.pointer > area.base && area.base) {
                if (!win_load(process, area.pointer - unit, unit, &previous)) goto fault;
                if (op == WIN_INPUT_BUFFER_UNGET || previous == (arg[0] & (unit == 2u ? UINT16_MAX : UINT8_MAX))) {
                    if (!win_input_advance(process, &area, unit, 0)) goto fault;
                    result = previous;
                    break;
                }
            }
            const uint64_t push = op == WIN_INPUT_BUFFER_UNGET ? eof : arg[0] & (unit == 2u ? UINT16_MAX : UINT8_MAX);
            return win_input_invoke(process, frame, 4u, &push, 1u, WIN_INPUT_PENDING_PBACK, info);
        }
        case WIN_INPUT_BUFFER_GET:
        case WIN_INPUT_BUFFER_NEXT:
        case WIN_INPUT_BUFFER_PEEK:
            status = win_input_load_character(process, frame, op != WIN_INPUT_BUFFER_PEEK,
                op == WIN_INPUT_BUFFER_PEEK ? WIN_INPUT_PENDING_PEEK : WIN_INPUT_PENDING_GET, &result, &complete, info);
            if (status != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, status, info);
            if (!complete) return status;
            if (op != WIN_INPUT_BUFFER_NEXT || result == eof) break;
            status = win_input_load_character(process, frame, 0, WIN_INPUT_PENDING_PEEK, &result, &complete, info);
            if (status != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, status, info);
            if (!complete) return status;
            break;
        default: return win_input_finish(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
    }
    return win_input_finish(process, frame, result, XXEMUL_STATUS_OK, info);

fault:
    return win_input_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static xxemul_status win_istream_resume(xxemul_windows *process, win_variant_reference_frame *frame,
                                       uint64_t result, xxemul_step_info *info)
{
    const unsigned op = frame->bytes[2];
    const uint8_t unit = frame->bytes[3];
    const unsigned pending = frame->bytes[4];
    const uint64_t scratch = frame->call_sp + 64u;
    const uint64_t eof = win_input_eof(unit);
    const uint64_t stream = frame->destination;
    if (pending == WIN_INPUT_PENDING_SEEK) {
        uint64_t offset, file_offset;
        if (!win_load(process, scratch, 8u, &offset) || !win_load(process, scratch + 8u, 8u, &file_offset)) goto fault;
        if (op == WIN_INPUT_TELL) {
            const xxemul_status status = win_crt_copy(process, frame->retain, scratch, 24u);
            return win_input_finish(process, frame, frame->retain, status, info);
        }
        return win_input_finish_state(process, frame, stream, offset + file_offset == UINT64_MAX ? WIN_IOS_FAIL : 0u,
                                      UINT64_MAX, info);
    }
    if (pending == WIN_INPUT_PENDING_READ) {
        uint64_t wanted;
        if (!win_load(process, scratch, 8u, &wanted) || result > wanted) goto fault;
        return win_input_finish_state(process, frame, stream, result == wanted ? 0u : (WIN_IOS_EOF | WIN_IOS_FAIL), result, info);
    }
    result &= eof;
    if (pending == WIN_INPUT_PENDING_UFLOW) {
        if (result != eof) {
            uint64_t ignored;
            if (win_input_buffered(process, frame->source, unit, 1, &ignored) < 0) goto fault;
        }
        return win_input_finish(process, frame, result, XXEMUL_STATUS_OK, info);
    }
    if (pending == WIN_INPUT_PENDING_PBACK) {
        if (op == WIN_INPUT_UNGET || op == WIN_INPUT_PUTBACK)
            return win_input_finish_state(process, frame, stream, result == eof ? WIN_IOS_BAD : 0u, 0u, info);
        return win_input_finish(process, frame, result, XXEMUL_STATUS_OK, info);
    }
    if (op == WIN_INPUT_BUFFER_NEXT && pending == WIN_INPUT_PENDING_GET && result != eof) {
        int complete;
        const xxemul_status status = win_input_load_character(process, frame, 0, WIN_INPUT_PENDING_PEEK, &result, &complete, info);
        if (status != XXEMUL_STATUS_OK || complete) return win_input_finish(process, frame, result, status, info);
        return status;
    }
    if (op >= WIN_INPUT_BUFFER_PEEK && op <= WIN_INPUT_BUFFER_NEXT)
        return win_input_finish(process, frame, result, XXEMUL_STATUS_OK, info);
    return win_input_run(process, frame, result, info);

fault:
    return win_input_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static uint64_t win_input_i64(uint8_t word, const uint64_t *arg)
{
    return word == 8u ? arg[0] : (uint32_t)arg[0] | ((uint64_t)(uint32_t)arg[1] << 32u);
}

static xxemul_status win_input_seek(xxemul_windows *process, win_variant_reference_frame *frame,
                                   const uint64_t *arg, xxemul_step_info *info)
{
    const uint8_t width = win_word_size(process->emulator);
    const unsigned op = frame->bytes[2];
    const uint64_t scratch = frame->call_sp + 64u;
    const uint64_t input_mode = 1u;
    uint64_t arguments[8] = {scratch};
    unsigned size;
    if (op == WIN_INPUT_SEEK_POSITION) {
        if (width == 8u) {
            const xxemul_status copied = win_crt_copy(process, scratch + 24u, arg[0], 24u);
            if (copied != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, copied, info);
            arguments[1] = scratch + 24u;
            arguments[2] = input_mode;
            size = 3u;
        } else {
            for (unsigned i = 0u; i < 6u; ++i) arguments[i + 1u] = arg[i];
            arguments[7] = input_mode;
            size = 8u;
        }
        return win_input_invoke(process, frame, 11u, arguments, size, WIN_INPUT_PENDING_SEEK, info);
    }
    if (op == WIN_INPUT_TELL) {
        frame->retain = arg[0];
        arguments[width == 8u ? 2u : 3u] = 1u; /* cur */
    } else {
        arguments[1] = arg[0];
        arguments[2] = arg[1];
        if (width == 4u) arguments[3] = arg[2];
    }
    arguments[width == 8u ? 3u : 4u] = input_mode;
    return win_input_invoke(process, frame, 10u, arguments, width == 8u ? 4u : 5u, WIN_INPUT_PENDING_SEEK, info);
}

static xxemul_status win_input_file_line(xxemul_windows *process, win_variant_reference_frame *frame, size_t fd,
                                        uint64_t target, size_t capacity, uint8_t delimiter, xxemul_step_info *info)
{
    win_crt_file_state *file = &process->crt_file_state[fd];
    size_t length = 0u;
    uint64_t state = 0u;
    unsigned extracted_delimiter = 0u;
    for (;;) {
        if (file->next < file->count && !process->crt_fd_pushback[fd] && file->scan_begin == file->scan_end) {
            /* The CRT already translated the text and owns the buffered file
             * position. Stop within this span so subsequent APIs see it too. */
            const uint8_t *start = (file->large ? file->large : file->input) + file->next;
            size_t span = (size_t)file->count - file->next;
            if (span > capacity - length) span = capacity - length;
            const uint8_t *end = memchr(start, delimiter, span);
            const size_t bytes = end ? (size_t)(end - start) : span - (span == capacity - length);
            if (bytes && !win_write(process, target + length, start, bytes)) goto fault;
            file->next += (uint32_t)bytes;
            length += bytes;
            if (end) {
                ++file->next;
                extracted_delimiter = 1u;
                break;
            }
            if (length + 1u == capacity && bytes < span) {
                state = WIN_IOS_FAIL;
                break;
            }
        } else {
            uint8_t byte;
            size_t read;
            const xxemul_status status = win_crt_read_bytes(process, fd, &byte, 1u, &read);
            if (status != XXEMUL_STATUS_OK) return win_input_finish(process, frame, 0u, status, info);
            if (!read) {
                state = WIN_IOS_EOF;
                break;
            }
            if (byte == delimiter) {
                extracted_delimiter = 1u;
                break;
            }
            if (length + 1u == capacity) {
                process->crt_fd_pushback[fd] = (uint16_t)byte + 1u;
                state = WIN_IOS_FAIL;
                break;
            }
            if (!win_store(process, target + length++, 1u, byte)) goto fault;
        }
    }
    if (!win_store(process, target + length, 1u, 0u)) goto fault;
    const size_t count = length + extracted_delimiter;
    return win_input_finish_state(process, frame, frame->destination, count ? state : state | WIN_IOS_FAIL, count, info);

fault:
    return win_input_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}

static xxemul_status win_input_start(xxemul_windows *process, const win_api *api, unsigned operation,
                                    const uint64_t *arguments, xxemul_step_info *info)
{
    const uint8_t width = win_word_size(process->emulator);
    const uint8_t unit = operation & WIN_INPUT_WIDE ? 2u : 1u;
    const unsigned op = operation & 0x00ffu;
    const uint64_t *arg = arguments + (width == 8u);
    const uint64_t object = width == 8u ? arguments[0] : (uint32_t)process->emulator->x86.gpr[XXEMUL_X86_RCX];
    const win_stream_layout *layout = win_stream_layout_for(width);
    const uint64_t eof = win_input_eof(unit);
    xxemul_status status;
    if (op == WIN_INPUT_BUFFER_READ) {
        const uint64_t ip = process->emulator->x86.ip;
        if (!win_msvcp_vcall(process, object, 8u)) return XXEMUL_STATUS_ADDRESS_FAULT;
        win_seh_step_info(process, info, ip);
        return XXEMUL_STATUS_OK;
    }
    uint64_t ios = 0u;
    if (op < WIN_INPUT_BUFFER_PEEK && !win_stream_ios_base(process, width, object, &ios)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (op == WIN_INPUT_MANIPULATE || op == WIN_INPUT_MANIPULATE_IOS)
        return win_guest_reference_call(process, arg[0], op == WIN_INPUT_MANIPULATE ? object : ios,
                                        op == WIN_INPUT_MANIPULATE ? 0u : object, info);

    win_variant_reference_frame *frame = win_guest_member_frame(process, WIN_REFERENCE_ISTREAM,
        width == 4u ? api->argument_count : 0u, WIN_INPUT_SCRATCH, &status);
    if (!frame) return status;
    frame->bytes[2] = (uint8_t)op;
    frame->bytes[3] = unit;
    frame->destination = object;
    frame->retain_method = ios;
    const uint64_t scratch = frame->call_sp + 64u;
    uint64_t limit = 0u, delimiter = 0u, state = 0u, flags = 0u;
    if (op >= WIN_INPUT_BUFFER_PEEK) {
        frame->source = object;
        if (op != WIN_INPUT_BASE_READ) return win_input_buffer_call(process, frame, arg, info);
        frame->retain = arg[0];
        limit = win_input_i64(width, arg + 1u);
        if ((int64_t)limit < 0) return win_input_finish(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
        goto set_range;
    }
    if (op == WIN_INPUT_GCOUNT) {
        if (!win_load(process, object + WIN_ISTREAM_GCOUNT, 8u, &limit)) goto fault;
        return win_input_finish(process, frame, limit, XXEMUL_STATUS_OK, info);
    }
    if (!win_load(process, ios + layout->buffer, width, &frame->source) ||
        !win_load(process, ios + layout->state, 4u, &state) || !win_load(process, ios + layout->flags, 4u, &flags)) goto fault;
    if (op == WIN_INPUT_SEEK_OFFSET || op == WIN_INPUT_SEEK_POSITION || op == WIN_INPUT_UNGET || op == WIN_INPUT_PUTBACK) {
        state &= ~((uint64_t)WIN_IOS_EOF);
        if (!win_store(process, ios + layout->state, 4u, state)) goto fault;
    }
    if (state || !frame->source) {
        if (op == WIN_INPUT_TELL) {
            uint8_t pos[24] = {0};
            win_put64(pos, UINT64_MAX);
            if (!win_write(process, arg[0], pos, sizeof(pos)) ||
                (state && !win_store(process, ios + layout->state, 4u, state | WIN_IOS_FAIL))) goto fault;
            return win_input_finish(process, frame, arg[0], XXEMUL_STATUS_OK, info);
        }
        if ((op == WIN_INPUT_LINE || op == WIN_INPUT_LINE_DEFAULT) && (int64_t)win_input_i64(width, arg + 1u) > 0 &&
            !win_store(process, arg[0], unit, 0u)) goto fault;
        const uint64_t value = op == WIN_INPUT_PREFIX ? 0u : op == WIN_INPUT_GET || op == WIN_INPUT_PEEK ? eof : object;
        const uint64_t count = op >= WIN_INPUT_GET && op <= WIN_INPUT_UNGET ? 0u : UINT64_MAX;
        return win_input_finish_state(process, frame, value, state | WIN_IOS_FAIL, count, info);
    }
    if (op >= WIN_INPUT_SEEK_OFFSET && op <= WIN_INPUT_TELL) return win_input_seek(process, frame, arg, info);
    if (op == WIN_INPUT_UNGET || op == WIN_INPUT_PUTBACK) {
        const uint64_t push = op == WIN_INPUT_UNGET ? eof : arg[0] & (unit == 2u ? UINT16_MAX : UINT8_MAX);
        win_input_area area;
        uint64_t previous;
        if (!win_input_area_get(process, frame->source, &area)) goto fault;
        if (area.base && area.pointer > area.base) {
            if (!win_load(process, area.pointer - unit, unit, &previous)) goto fault;
            if (push == eof || push == previous) {
                if (!win_input_advance(process, &area, unit, 0)) goto fault;
                return win_input_finish_state(process, frame, object, 0u, 0u, info);
            }
        }
        return win_input_invoke(process, frame, 4u, &push, 1u, WIN_INPUT_PENDING_PBACK, info);
    }
    if (op == WIN_INPUT_PREFIX && ((uint8_t)arg[0] || !(flags & WIN_IOS_SKIPWS)))
        return win_input_finish(process, frame, 1u, XXEMUL_STATUS_OK, info);
    if (op == WIN_INPUT_READ) {
        limit = win_input_i64(width, arg + 1u);
        if ((int64_t)limit < 0) return win_input_finish(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
        if (!win_store(process, scratch, 8u, limit)) goto fault;
        return win_input_invoke(process, frame, 8u, arg, width == 8u ? 2u : 3u, WIN_INPUT_PENDING_READ, info);
    }
    if (op == WIN_INPUT_IGNORE) {
        limit = win_input_i64(width, arg);
        if ((int64_t)limit < 0) limit = 0u;
        delimiter = arg[width == 8u ? 1u : 2u] & eof;
    } else if (op == WIN_INPUT_LINE || op == WIN_INPUT_LINE_DEFAULT) {
        limit = win_input_i64(width, arg + 1u);
        if ((int64_t)limit < 0) return win_input_finish(process, frame, 0u, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, info);
        delimiter = op == WIN_INPUT_LINE_DEFAULT ? '\n' : arg[width == 8u ? 2u : 3u] & (unit == 2u ? UINT16_MAX : UINT8_MAX);
        win_input_area area;
        if (unit == 1u && limit && win_input_area_get(process, frame->source, &area) &&
            (!area.pointer || (int32_t)area.count <= 0)) {
            const size_t fd = win_stream_file_descriptor(process, width, frame->source, area.pointer_cell, area.count_cell);
            if (fd < WIN_MAX_CRT_FDS && !process->crt_file_state[fd].binary)
                return win_input_file_line(process, frame, fd, arg[0], (size_t)limit, (uint8_t)delimiter, info);
        }
    }
    if ((op == WIN_INPUT_DOUBLE || op == WIN_INPUT_FLOAT ||
         (op >= WIN_INPUT_I32 && op <= WIN_INPUT_U64 && op != WIN_INPUT_BOOL && win_input_radix((unsigned)flags) == 10u)) &&
        !win_input_punctuation(process, api, frame)) goto fault;
    if (op <= WIN_INPUT_FLOAT) frame->bytes[5] = (flags & WIN_IOS_SKIPWS) != 0u;
    if (op == WIN_INPUT_GET_REF || (op >= WIN_INPUT_I32 && op <= WIN_INPUT_FLOAT) ||
        op == WIN_INPUT_LINE || op == WIN_INPUT_LINE_DEFAULT) frame->retain = arg[0];

set_range:
    if (!win_store(process, scratch, 8u, limit) || !win_store(process, scratch + 8u, 8u, 0u) ||
        !win_store(process, scratch + 16u, 8u, delimiter)) goto fault;
    return win_input_run(process, frame, 0u, info);

fault:
    return win_input_finish(process, frame, 0u, XXEMUL_STATUS_ADDRESS_FAULT, info);
}
