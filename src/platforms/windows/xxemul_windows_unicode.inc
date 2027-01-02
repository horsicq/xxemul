/* UTF-16 at the ABI boundary, Unicode scalars for normalization and IDN. */
#include "xxemul_windows_unicode_data.inc"
#include "xxemul_windows_casemap.inc"

typedef struct win_nls_scalars {
    uint32_t *data;
    size_t count, capacity;
} win_nls_scalars;

static int win_nls_push(win_nls_scalars *s, uint32_t scalar)
{
    if (s->count == s->capacity) {
        size_t capacity = s->capacity ? 2 * s->capacity : 64u;
        if (capacity > WIN_MAX_IO / sizeof(*s->data)) return 0;
        uint32_t *data = (uint32_t *)realloc(s->data, capacity * sizeof(*data));
        if (!data) return 0;
        s->capacity = capacity;
        s->data = data;
    }
    s->data[s->count++] = scalar;
    return 1;
}

#define WIN_NLS_COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define WIN_NLS_SEARCH(array, field, key, index) do { \
    size_t end = WIN_NLS_COUNT(array); \
    (index) = 0u; \
    while ((index) < end) { \
        size_t mid = ((index) + end) / 2u; \
        if ((array)[mid].field < (key)) (index) = mid + 1u; \
        else end = mid; \
    } \
} while (0)

static unsigned win_nls_order(uint32_t cp)
{
    size_t i;
    if (cp < 0x300u) return 0u;
    WIN_NLS_SEARCH(win_nls_combining, cp, cp, i);
    return i < WIN_NLS_COUNT(win_nls_combining) && win_nls_combining[i].cp == cp ? win_nls_combining[i].order : 0u;
}

/* A lone surrogate or a noncharacter. */
static int win_nls_invalid(uint32_t cp)
{
    return (cp >= 0xd800u && cp < 0xe000u) || (cp >= 0xfdd0u && cp < 0xfdf0u) || (cp & 0xfffeu) == 0xfffeu;
}

static int win_nls_decompose(win_nls_scalars *s, uint32_t cp, int compatibility)
{
    if (cp >= 0xac00u && cp <= 0xd7a3u) {
        unsigned index = cp - 0xac00u;
        return win_nls_push(s, 0x1100u + index / 588u) && win_nls_push(s, 0x1161u + index / 28u % 21u) &&
               (!(index % 28u) || win_nls_push(s, 0x11a7u + index % 28u));
    }
    size_t i;
    WIN_NLS_SEARCH(win_nls_decomposition, cp, cp, i);
    if (i == WIN_NLS_COUNT(win_nls_decomposition) || win_nls_decomposition[i].cp != cp ||
        (!compatibility && win_nls_decomposition[i].compat) ||
        /* Newer than the Unicode tables of Windows 11. */
        cp == 0x32ffu || (cp >= 0xa7f2u && cp <= 0xa7f4u) || cp == 0xab69u) return win_nls_push(s, cp);
    for (unsigned j = 0u; j < win_nls_decomposition[i].count; ++j)
        if (!win_nls_decompose(s, win_nls_parts[win_nls_decomposition[i].start + j], compatibility)) return 0;
    return 1;
}

static uint32_t win_nls_compose_pair(uint32_t first, uint32_t next)
{
    if (first >= 0x1100u && first < 0x1113u && next >= 0x1161u && next < 0x1176u)
        return 0xac00u + ((first - 0x1100u) * 21u + next - 0x1161u) * 28u;
    if (first >= 0xac00u && first <= 0xd7a3u && !((first - 0xac00u) % 28u) && next > 0x11a7u && next < 0x11c3u)
        return first + next - 0x11a7u;
    size_t left = 0u, right = WIN_NLS_COUNT(win_nls_composition);
    while (left < right) {
        size_t i = (left + right) / 2u;
        uint32_t a = win_nls_composition[i].first, b = win_nls_composition[i].second;
        if (a == first && b == next) return win_nls_composition[i].composed;
        if (a < first || (a == first && b < next)) left = i + 1u;
        else right = i;
    }
    return 0u;
}

static int win_nls_normalize(const win_nls_scalars *input, win_nls_scalars *out, uint32_t form)
{
    for (size_t i = 0u; i < input->count; ++i)
        if (!win_nls_decompose(out, input->data[i], (form & 4u) != 0u)) return 0;
    /* Stable canonical ordering within runs of non-starters. */
    for (size_t i = 0u; i < out->count;) {
        if (!win_nls_order(out->data[i])) { ++i; continue; }
        size_t begin = i++;
        while (i < out->count && win_nls_order(out->data[i])) ++i;
        if (i - begin <= 1u) continue;
        size_t positions[256] = {0};
        uint32_t *sorted = (uint32_t *)malloc((i - begin) * sizeof(*sorted));
        if (!sorted) return 0;
        for (size_t j = begin; j < i; ++j) ++positions[win_nls_order(out->data[j])];
        for (size_t j = 1u; j < 256u; ++j) positions[j] += positions[j - 1u];
        for (size_t j = i; j > begin; --j) {
            uint32_t cp = out->data[j - 1u];
            sorted[--positions[win_nls_order(cp)]] = cp;
        }
        memcpy(out->data + begin, sorted, (i - begin) * sizeof(*sorted));
        free(sorted);
    }
    if (form & 1u) {
        size_t starter = SIZE_MAX, n = 0u;
        unsigned previous = 0u;
        for (size_t i = 0u; i < out->count; ++i) {
            uint32_t cp = out->data[i];
            unsigned order = win_nls_order(cp);
            if (starter != SIZE_MAX && (!previous || previous < order)) {
                uint32_t combined = win_nls_compose_pair(out->data[starter], cp);
                if (combined) { out->data[starter] = combined; continue; }
            }
            if (!order) starter = n;
            previous = order;
            out->data[n++] = cp;
        }
        out->count = n;
    }
    return 1;
}

/* RFC 3492 generalized variable-length integers, base 36. */
static uint64_t win_idn_bias(uint64_t delta, size_t count, int initial)
{
    delta /= initial ? 700u : 2u;
    delta += delta / count;
    unsigned k = 0u;
    while (delta > 455u) { delta /= 35u; k += 36u; }
    return k + 36u * delta / (delta + 38u);
}

static uint32_t win_idn_digit(uint64_t value)
{
    return (uint32_t)(value < 26u ? 'a' + value : '0' + value - 26u);
}

static uint64_t win_idn_threshold(uint64_t k, uint64_t bias)
{
    return k <= bias ? 1u : k >= bias + 26u ? 26u : k - bias;
}

static int win_idn_encode(win_nls_scalars *out, const uint32_t *label, size_t count)
{
    size_t begin = out->count, basic = 0u;
    for (size_t i = 0; i < count; ++i) basic += label[i] < 128u;
    if (basic != count) {
        const char *prefix = "xn--";
        while (*prefix) if (!win_nls_push(out, (uint8_t)*prefix++)) return 0;
    }
    for (size_t i = 0; i < count; ++i)
        if (label[i] < 128u && !win_nls_push(out, label[i])) return 0;
    if (basic && basic != count && !win_nls_push(out, '-')) return 0;
    uint64_t n = 128u, bias = 72u, delta = 0u;
    for (size_t handled = basic; handled < count; ++n, ++delta) {
        uint32_t next = 0x110000u;
        for (size_t i = 0; i < count; ++i) if (label[i] >= n && label[i] < next) next = label[i];
        delta += (next - n) * (handled + 1u);
        n = next;
        for (size_t i = 0u; i < count; ++i) {
            if (label[i] < n) ++delta;
            if (label[i] != n) continue;
            uint64_t q = delta;
            for (uint64_t k = 36u;; k += 36u) {
                uint64_t t = win_idn_threshold(k, bias);
                if (q < t) break;
                if (!win_nls_push(out, win_idn_digit(t + (q - t) % (36u - t)))) return 0;
                q = (q - t) / (36u - t);
            }
            if (!win_nls_push(out, win_idn_digit(q))) return 0;
            bias = win_idn_bias(delta, handled + 1u, handled == basic);
            ++handled;
            delta = 0u;
        }
    }
    return out->count - begin <= 63u;
}

static int win_idn_decode(win_nls_scalars *out, const uint32_t *label, size_t count)
{
    uint32_t decoded[64];
    size_t cursor = 4u, used = 0u;
    for (size_t j = cursor; j < count; ++j) if (label[j] == '-') cursor = j + 1u;
    if (cursor >= count) return 0;
    for (size_t j = 4u; j + 1u < cursor; ++j) decoded[used++] = label[j];
    uint64_t n = 128u, bias = 72u, index = 0u;
    while (cursor < count) {
        uint64_t old = index, weight = 1u;
        for (uint64_t k = 36u;; k += 36u) {
            if (cursor >= count) return 0;
            uint32_t cp = label[cursor++];
            unsigned digit = cp >= 'a' && cp <= 'z' ? cp - 'a' : cp >= '0' && cp <= '9' ? cp - '0' + 26u : 36u;
            if (digit >= 36u || index + digit * weight > UINT32_MAX) return 0;
            index += digit * weight;
            uint64_t t = win_idn_threshold(k, bias);
            if (digit < t) break;
            weight *= 36u - t;
            if (weight > UINT32_MAX) return 0;
        }
        bias = win_idn_bias(index - old, used + 1u, old == 0u);
        n += index / (used + 1u);
        index %= used + 1u;
        if (n > 0x10ffffu || (n >= 0xd800u && n <= 0xdfffu)) return 0;
        memmove(decoded + index + 1u, decoded + index, (used - index) * sizeof(*decoded));
        decoded[index++] = (uint32_t)n;
        ++used;
    }
    for (size_t i = 0u; i < used; ++i) if (!win_nls_push(out, decoded[i])) return 0;
    return 1;
}

static int win_idn_allowed(uint32_t cp, uint32_t flags)
{
    if (cp < 128u) return cp > 32u && cp != 127u && (!(flags & 2u) || cp == '-' ||
        (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z'));
    size_t i;
    WIN_NLS_SEARCH(win_nls_idn_prohibited, last, cp, i);
    return i == WIN_NLS_COUNT(win_nls_idn_prohibited) || win_nls_idn_prohibited[i].first > cp ||
           ((flags & 1u) && win_nls_idn_prohibited[i].unassigned);
}

static int win_idn_convert(win_nls_scalars *text, win_nls_scalars *out, int decode, uint32_t flags)
{
    if (!text->count || text->count > 255u) return 0;
    for (size_t i = 0u; i < text->count; ++i) {
        uint32_t cp = text->data[i];
        if (cp == 0x3002u || cp == 0xff61u) cp = '.';
        size_t index;
        WIN_NLS_SEARCH(win_nls_lower, cp, cp, index);
        if (index < WIN_NLS_COUNT(win_nls_lower) && win_nls_lower[index].cp == cp) cp = win_nls_lower[index].mapped;
        text->data[i] = cp;
    }
    for (size_t start = 0u; start < text->count;) {
        uint32_t *label = text->data + start;
        size_t count = 0u;
        while (start + count < text->count && label[count] != '.') {
            if (!win_idn_allowed(label[count], flags) || (decode && label[count] >= 128u)) return 0;
            ++count;
        }
        if (!count || count > 63u || win_nls_order(label[0]) ||
            ((flags & 2u) && (label[0] == '-' || label[count - 1u] == '-'))) return 0;
        if (decode && count >= 4u && label[0] == 'x' && label[1] == 'n' && label[2] == '-' && label[3] == '-') {
            size_t before = out->count;
            if (!win_idn_decode(out, label, count)) return 0;
            for (size_t i = before; i < out->count; ++i) if (!win_idn_allowed(out->data[i], flags)) return 0;
        } else if (!win_idn_encode(out, label, count)) return 0;
        start += count;
        if (start < text->count) {
            if (!win_nls_push(out, '.')) return 0;
            ++start;
        }
    }
    return out->count <= 255u;
}

static uint32_t win_nls_locale_id(xxemul_windows *p, const uint64_t *a)
{
    char name[86];
    int neutral = ((uint32_t)a[1] & 0x08000000u) != 0u; /* LOCALE_ALLOW_NEUTRAL_NAMES */
    if (!a[0]) return WIN_DEFAULT_LANGID;
    if (win_guest_path_text(p, a[0], name, sizeof(name), 1) != WIN_PATH_OK) goto invalid;
    if (!name[0]) return 0x7fu;
    if (win_equal(name, "!x-sys-default-locale")) return WIN_DEFAULT_LANGID;
    for (size_t i = 0u; i < WIN_NLS_COUNT(win_nls_lcids); ++i) {
        if (!win_equal(name, win_nls_lcids[i].name)) continue;
        uint32_t id = win_nls_lcids[i].id;
        if (neutral) return id;
        if (id == 0x7c04u) return 0x0404u;
        if (id == 4u || id == 0x7804u) return 0x0804u;
        if (id == 10u) return 0x0c0au;
        return id < 0x400u ? 0x400u + id : id;
    }
invalid:
    p->last_error = 87u;
    return 0u;
}

static uint32_t win_nls_unicode(xxemul_windows *p, const uint64_t *a, const char *name)
{
    int decode = win_equal(name, "IdnToUnicode"), idn = decode || win_equal(name, "IdnToAscii");
    int check = win_equal(name, "IsNormalizedString");
    uint32_t flags = (uint32_t)a[0], form = idn ? 5u : flags;
    int32_t count = (int32_t)a[2], capacity = check ? 0 : (int32_t)a[4];
    uint32_t result = 0u, error = 87u;
    win_nls_scalars input = {0}, normalized = {0}, domain = {0};
    win_nls_scalars *output = idn ? &domain : &normalized;
    if (!a[1] || !count || count < -1 || count > (int32_t)(WIN_MAX_IO / 2u) || capacity < 0 ||
        (!check && capacity && !a[3]) || (idn && (flags & ~3u)) ||
        (form != 1u && form != 2u && form != 5u && form != 6u)) goto done;
    uint32_t limit = count < 0 ? WIN_MAX_IO / 2u : (uint32_t)count;
    for (uint32_t i = 0; i < limit; ++i) {
        uint64_t cp;
        if (!win_load(p, a[1] + i * 2u, 2u, &cp)) { error = 998u; goto done; }
        if (!cp && count < 0) break;
        if (cp >= 0xd800u && cp <= 0xdfffu) {
            uint64_t low;
            if (cp >= 0xdc00u || ++i >= limit || !win_load(p, a[1] + i * 2u, 2u, &low) ||
                low < 0xdc00u || low > 0xdfffu) goto untranslated;
            cp = 0x10000u + (cp - 0xd800u) * 1024u + low - 0xdc00u;
        }
        if (win_nls_invalid((uint32_t)cp)) {
        untranslated:
            error = 1113u; /* ERROR_NO_UNICODE_TRANSLATION, with the place */
            if (!idn && !check) result = 0u - i;
            goto done;
        }
        if (!win_nls_push(&input, (uint32_t)cp)) { error = 8u; goto done; }
    }
    /* An explicit IDN input length can include the final NUL as well. */
    int terminated = count < 0;
    if (idn && count > 0 && input.count && !input.data[input.count - 1u]) {
        --input.count;
        terminated = 1;
    }
    if (!win_nls_normalize(&input, &normalized, form)) { error = 8u; goto done; }
    if (check) {
        result = normalized.count == input.count &&
                 (!input.count || !memcmp(normalized.data, input.data, input.count * sizeof(*input.data)));
        error = 0u;
        goto done;
    }
    if (idn && !win_idn_convert(&normalized, &domain, decode, flags)) { error = 123u; goto done; }
    if (terminated && !win_nls_push(output, 0u)) { error = 8u; goto done; }
    uint32_t needed = 0u;
    for (size_t i = 0; i < output->count; ++i) needed += output->data[i] > 0xffffu ? 2u : 1u;
    if (capacity && (uint32_t)capacity < needed) {
        error = 122u;
        if (!idn) result = 0u - needed;
        goto done;
    }
    if (capacity) {
        uint8_t *bytes = win_host_bytes(p, a[3], 2u * needed);
        if (!bytes || !xxemul_windows_memory_access(p, a[3], 2u * needed, 1u, 0)) { error = 998u; goto done; }
        for (size_t i = 0; i < output->count; ++i) {
            uint32_t cp = output->data[i];
            if (cp > 0xffffu) {
                cp -= 0x10000u;
                win_put16(bytes, (uint16_t)(0xd800u + (cp >> 10u)));
                bytes += 2;
                cp = 0xdc00u + (cp & 0x3ffu);
            }
            win_put16(bytes, (uint16_t)cp);
            bytes += 2;
        }
    }
    result = needed;
    error = 0u;
done:
    free(input.data);
    free(normalized.data);
    free(domain.data);
    p->last_error = error;
    return result;
}

static uint16_t win_nls_towupper(uint16_t ch)
{
    size_t left = 0u, right = WIN_NLS_COUNT(win_bmp_upper_runs);
    while (left < right) {
        size_t mid = (left + right) / 2u;
        if (win_bmp_upper_runs[mid].last < ch) left = mid + 1u;
        else right = mid;
    }
    if (left < WIN_NLS_COUNT(win_bmp_upper_runs) && ch >= win_bmp_upper_runs[left].first && ch <= win_bmp_upper_runs[left].last)
        return (uint16_t)((int32_t)ch + win_bmp_upper_runs[left].delta);
    return ch;
}

static uint16_t win_nls_towlower(uint16_t ch)
{
    size_t left = 0u, right = WIN_NLS_COUNT(win_bmp_lower_runs);
    while (left < right) {
        size_t mid = (left + right) / 2u;
        if (win_bmp_lower_runs[mid].last < ch) left = mid + 1u;
        else right = mid;
    }
    if (left < WIN_NLS_COUNT(win_bmp_lower_runs) && ch >= win_bmp_lower_runs[left].first && ch <= win_bmp_lower_runs[left].last)
        return (uint16_t)((int32_t)ch + win_bmp_lower_runs[left].delta);
    return ch;
}

#include "xxemul_windows_collate.inc"

static uint32_t win_nls_read_utf16(xxemul_windows *p, uint64_t addr, int32_t count, uint16_t **out, int *terminated)
{
    size_t cap = count > 0 ? (size_t)count : 64u, len = 0u;
    uint16_t *buf = (uint16_t *)malloc(cap * sizeof(uint16_t));
    if (!buf) { p->last_error = 8u; return 0u; }
    *terminated = 0;
    size_t limit = count >= 0 ? (size_t)count : (WIN_MAX_IO / 2u);
    for (size_t i = 0u; i < limit; ++i) {
        uint64_t w = 0u;
        if (!win_load(p, addr + i * 2u, 2u, &w)) { free(buf); p->last_error = 998u; return 0u; }
        if (count < 0 && w == 0u) { *terminated = 1; break; }
        if (len == cap) {
            cap *= 2u;
            uint16_t *nb = (uint16_t *)realloc(buf, cap * sizeof(uint16_t));
            if (!nb) { free(buf); p->last_error = 8u; return 0u; }
            buf = nb;
        }
        buf[len++] = (uint16_t)w;
    }
    *out = buf;
    return (uint32_t)len;
}

/* The same for a text in code page 1252. */
static uint32_t win_nls_read_ansi(xxemul_windows *p, uint64_t address, int32_t count, uint16_t **out, int *terminated)
{
    size_t length = 0u;
    uint64_t c;
    *terminated = 0;
    for (; length < (count < 0 ? WIN_MAX_IO / 2u : (size_t)count); ++length) {
        if (!win_load(p, address + length, 1u, &c)) { p->last_error = 998u; return 0u; }
        if (count < 0 && !c) { *terminated = 1; break; }
    }
    uint16_t *units = (uint16_t *)malloc((length + 1u) * sizeof(*units));
    if (!units) { p->last_error = 8u; return 0u; }
    for (size_t i = 0u; i < length; ++i) {
        (void)win_load(p, address + i, 1u, &c);
        units[i] = win_reg_ansi((uint8_t)c);
    }
    *out = units;
    return (uint32_t)length;
}

static uint32_t win_nls_sortkey(xxemul_windows *p, uint32_t flags, uint64_t src, int32_t cch_src, uint64_t dst, int32_t cch_dst)
{
    uint16_t *units = NULL;
    int terminated = 0;
    size_t size = 0u;
    if (!src || cch_src == 0 || cch_dst < 0 || (cch_dst > 0 && !dst)) { p->last_error = 87u; return 0u; }
    const uint32_t count = win_nls_read_utf16(p, src, cch_src, &units, &terminated);
    if (!units) return 0u;
    uint8_t *key = win_collate_key(units, count, flags, &size);
    free(units);
    if (!key) { p->last_error = 8u; return 0u; }
    uint32_t result = (uint32_t)size;
    if (cch_dst && (size_t)cch_dst < size) {
        p->last_error = 122u;
        result = 0u;
    } else if (cch_dst && !win_write(p, dst, key, size)) {
        p->last_error = 998u;
        result = 0u;
    } else p->last_error = 0u;
    free(key);
    return result;
}

static uint32_t win_nls_compare(xxemul_windows *p, uint32_t flags, uint64_t s1, int32_t n1, uint64_t s2, int32_t n2, int is_wide)
{
    if (!s1 || !s2) { p->last_error = 87u; return 0u; }
    uint16_t *u1 = NULL, *u2 = NULL;
    int terminated;
    const uint32_t l1 = is_wide ? win_nls_read_utf16(p, s1, n1, &u1, &terminated) : win_nls_read_ansi(p, s1, n1, &u1, &terminated);
    const uint32_t l2 = !u1 ? 0u : is_wide ? win_nls_read_utf16(p, s2, n2, &u2, &terminated) : win_nls_read_ansi(p, s2, n2, &u2, &terminated);
    if (!u1 || !u2) { free(u1); free(u2); return 0u; }

    int cmp = 0;
    const int done = win_collate_compare(u1, l1, u2, l2, flags, &cmp);
    free(u1);
    free(u2);
    p->last_error = done ? 0u : 8u;
    if (!done) return 0u;
    return cmp < 0 ? 1u : cmp == 0 ? 2u : 3u;
}

/* CompareStringOrdinal(first, count, second, count, ignore case): UTF-16 units
 * in binary order, after the upper-case mapping when case is ignored. */
static xxemul_status win_nls_compare_ordinal(xxemul_windows *p, const uint64_t *arg, uint64_t *result)
{
    int32_t counts[2] = {(int32_t)arg[1], (int32_t)arg[3]};
    uint32_t ignore_case = (uint32_t)arg[4];
    uint16_t *text[2] = {NULL, NULL};
    uint32_t length[2] = {0u, 0u}, at = 0u, error = p->last_error;
    int terminated;
    *result = 0u;
    if (!arg[0] || !arg[2] || counts[0] < -1 || counts[1] < -1 || ignore_case > 1u) {
        p->last_error = 87u;
        return XXEMUL_STATUS_OK;
    }
    for (size_t i = 0u; i < 2u; ++i) {
        length[i] = win_nls_read_utf16(p, arg[i * 2u], counts[i], &text[i], &terminated);
        if (!text[i]) {
            free(text[0]);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
    }
    p->last_error = error;
    *result = length[0] == length[1] ? 2u : length[0] < length[1] ? 1u : 3u; /* CSTR_EQUAL, LESS_THAN, GREATER_THAN */
    for (; at < length[0] && at < length[1]; ++at) {
        uint16_t a = text[0][at], b = text[1][at];
        if (ignore_case) {
            a = win_nls_towupper(a);
            b = win_nls_towupper(b);
        }
        if (a == b) continue;
        *result = a < b ? 1u : 3u;
        break;
    }
    free(text[0]);
    free(text[1]);
    return XXEMUL_STATUS_OK;
}

/* FindStringOrdinal(flags, text, count, value, count, ignore case) */
static xxemul_status win_nls_find_ordinal(xxemul_windows *p, const uint64_t *arg, uint64_t *result)
{
    const uint32_t flags = (uint32_t)arg[0], ignore_case = (uint32_t)arg[5];
    const int32_t counts[2] = {(int32_t)arg[2], (int32_t)arg[4]};
    uint16_t *text[2] = {NULL, NULL};
    uint32_t length[2] = {0u, 0u};
    int terminated;
    *result = UINT32_MAX;
    p->last_error = 0u;
    if (flags && flags != 0x100000u && flags != 0x200000u && flags != 0x400000u && flags != 0x800000u) p->last_error = 1004u;
    else if (!arg[1] || !arg[3] || counts[0] < -1 || counts[1] < -1 || ignore_case > 1u) p->last_error = 87u;
    if (p->last_error) return XXEMUL_STATUS_OK;
    for (size_t i = 0u; i < 2u; ++i) {
        length[i] = win_nls_read_utf16(p, arg[i * 2u + 1u], counts[i], &text[i], &terminated);
        if (!text[i]) {
            free(text[0]);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        for (uint32_t at = 0u; ignore_case && at < length[i]; ++at) text[i][at] = win_nls_towupper(text[i][at]);
    }
    p->last_error = 0u;
    if (length[1] <= length[0]) {
        const uint32_t last = length[0] - length[1];
        const int backward = (flags & 0xa00000u) != 0u; /* ENDSWITH, FROMEND */
        const uint32_t tries = flags & 0x300000u ? 1u : last + 1u;
        for (uint32_t i = 0u; i < tries; ++i) {
            const uint32_t at = backward ? last - i : i;
            if (memcmp(text[0] + at, text[1], (size_t)length[1] * 2u)) continue;
            *result = at;
            break;
        }
    }
    free(text[0]);
    free(text[1]);
    return XXEMUL_STATUS_OK;
}

enum { WIN_UNIT_PLAIN, WIN_UNIT_EMPTY, WIN_UNIT_IGNORED, WIN_UNIT_ACCENT };

/* What a search sees in a character: nothing at all, something that the flags
 * ignore, or a part of the character before it. */
static int win_nls_unit_kind(uint16_t unit, uint32_t flags)
{
    win_collate_list list = {0};
    int kind = WIN_UNIT_PLAIN;
    if (!win_collate_weights(&list, &unit, 1u)) kind = WIN_UNIT_PLAIN;
    else if (!list.count) kind = WIN_UNIT_EMPTY;
    else if (list.count == 1u) {
        const win_collate_weight *w = &list.data[0];
        if (!w->primary && !w->mark) kind = WIN_UNIT_ACCENT;
        else if (flags & 4u && (w->mark || (w->primary >= 0x600u && w->primary < 0xd00u) || w->primary >> 16u == 0xbu)) kind = WIN_UNIT_IGNORED;
    }
    free(list.data);
    return unit >= 0xdc00u && unit < 0xe000u ? WIN_UNIT_ACCENT : kind;
}

static int win_nls_unit_skipped(uint16_t unit, uint32_t flags)
{
    const int kind = win_nls_unit_kind(unit, flags);
    return kind == WIN_UNIT_EMPTY || kind == WIN_UNIT_IGNORED || (kind == WIN_UNIT_ACCENT && flags & 0x22u);
}

/* The end of the text from `first` that equals the value, or 0 if there is none. */
static size_t win_nls_match(const uint16_t *text, size_t length, size_t first, const uint16_t *value, size_t count, size_t weights, uint32_t flags, int whole)
{
    size_t end, found = 0u;
    for (end = whole ? length : first + 1u; end <= length; ++end) {
        win_collate_list list = {0};
        int order = 1;
        size_t used = 0u;
        if (!win_collate_weights(&list, text + first, end - first)) return 0u;
        for (size_t i = 0u; i < list.count; ++i) used += list.data[i].primary != 0u;
        free(list.data);
        if (used > weights) break;
        if (!whole && !(flags & 0x22u) && end < length && win_nls_unit_kind(text[end], flags) == WIN_UNIT_ACCENT) continue;
        if (win_collate_compare(text + first, end - first, value, count, flags, &order) && !order) {
            /* Skipped characters at the end belong to it as far as the value has them too. */
            while (end > first + 1u && win_nls_unit_skipped(text[end - 1u], flags)) --end;
            while (count && end < length && win_nls_unit_skipped(value[count - 1u], flags) && win_nls_unit_skipped(text[end], flags)) --count, ++end;
            found = end;
            break;
        }
    }
    return found;
}

/* CharUpper and CharLower; the A functions work in the code page 1252. */
static uint16_t win_user_case(uint16_t unit, int wide, int lower)
{
    const uint16_t from = wide ? unit : win_reg_ansi((uint8_t)unit);
    const uint16_t to = lower ? win_nls_towlower(from) : win_nls_towupper(from);
    if (wide) return to;
    return to == from || win_reg_ansi(win_reg_unansi(to)) != to ? unit : win_reg_unansi(to);
}

/* Windows takes every name of the right form, known or not: a language of 2
 * to 8 characters, then parts of up to 8. */
static int win_nls_name_valid(xxemul_windows *p, uint64_t address)
{
    unsigned part = 0u, parts = 0u;
    if (!address) return 1;
    for (unsigned i = 0u; i < 85u; ++i) {
        uint64_t unit;
        if (!win_load(p, address + i * 2u, 2u, &unit)) return 0;
        if (!i && (!unit || unit == '!')) return 1;
        if (!unit || unit == '-' || unit == '_') {
            if (part < (parts ? 1u : 2u) || part > 8u) return 0;
            if (!unit) return 1;
            part = 0u;
            ++parts;
        } else if ((unit >= '0' && unit <= '9') || ((unit | 32u) >= 'a' && (unit | 32u) <= 'z')) ++part;
        else return 0;
    }
    return 0;
}

/* FindNLSString(locale, flags, text, count, value, count, found length). */
static xxemul_status win_nls_find(xxemul_windows *p, const uint64_t *arg, uint64_t *result)
{
    const uint32_t flags = (uint32_t)arg[1], mode = flags & 0xf00000u, compare = flags & 0x08031037u;
    const int32_t counts[2] = {(int32_t)arg[3], (int32_t)arg[5]};
    uint16_t *text[2] = {NULL, NULL};
    uint32_t length[2] = {0u, 0u};
    size_t weights = 0u, size = 0u;
    int terminated, simple = 1;
    *result = UINT32_MAX;
    p->last_error = 0u;
    if (mode & (mode - 1u) || flags & ~(0xf00000u | 0x08030037u | 0x10000000u)) p->last_error = 1004u;
    else if (!arg[2] || !arg[4] || counts[0] < -1 || counts[1] < -1) p->last_error = 87u;
    if (p->last_error) return XXEMUL_STATUS_OK;
    for (size_t i = 0u; i < 2u; ++i) {
        length[i] = win_nls_read_utf16(p, arg[i * 2u + 2u], counts[i], &text[i], &terminated);
        if (!text[i]) {
            free(text[0]);
            return XXEMUL_STATUS_ADDRESS_FAULT;
        }
        for (uint32_t at = 0u; at < length[i]; ++at) simple &= text[i][at] < 0x7fu && text[i][at] >= 0x20u && text[i][at] != '-' && text[i][at] != '\'';
    }
    p->last_error = 0u;
    simple &= !(compare & ~0x08000001u);
    {
        win_collate_list list = {0};
        if (!win_collate_weights(&list, text[1], length[1])) p->last_error = 8u;
        for (size_t i = 0u; i < list.count; ++i) weights += list.data[i].primary != 0u;
        free(list.data);
    }
    while (size < length[1] && win_nls_unit_skipped(text[1][size], compare)) ++size;
    if (size == length[1]) { /* nothing to look for */
        *result = mode & 0xa00000u ? length[0] : 0u;
        if (arg[6] && !win_store(p, arg[6], 4u, 0u)) p->last_error = 998u;
    }
    for (uint32_t i = 0u; i < length[0] && *result == UINT32_MAX && !p->last_error; ++i) {
        const uint32_t at = mode == 0x800000u ? length[0] - 1u - i : i;
        size_t end = 0u;
        if (simple) {
            if (mode == 0x200000u && length[0] - at != length[1]) continue;
            if (length[0] - at < length[1]) {
                if (mode == 0x800000u) continue;
                break;
            }
            for (size = 0u; size < length[1]; ++size) {
                const uint16_t a = text[0][at + size], b = text[1][size];
                if (compare & 1u ? win_nls_towupper(a) != win_nls_towupper(b) : a != b) break;
            }
            if (size == length[1]) end = at + size;
        } else if (win_nls_unit_skipped(text[0][at], compare)) continue;
        else if (!at || win_nls_unit_kind(text[0][at], compare) != WIN_UNIT_ACCENT || win_nls_unit_kind(text[1][0], compare) == WIN_UNIT_ACCENT)
            end = win_nls_match(text[0], length[0], at, text[1], length[1], weights, compare, mode == 0x200000u);
        if (end) {
            *result = at;
            if (arg[6] && !win_store(p, arg[6], 4u, end - at)) p->last_error = 998u;
        }
        if (mode == 0x100000u) break;
    }
    free(text[0]);
    free(text[1]);
    return XXEMUL_STATUS_OK;
}

/* StrTrimA/W(text, characters): cuts them from both ends in place. */
static xxemul_status win_shell_trim(xxemul_windows *p, const uint64_t *arg, unsigned unit, uint64_t *result)
{
    uint64_t length, count, first = 0u, end, ch, other;
    *result = 0u;
    if (!arg[0] || !arg[1]) return XXEMUL_STATUS_OK;
    if (win_crt_string_length(p, arg[0], (uint8_t)unit, &length) != XXEMUL_STATUS_OK ||
        win_crt_string_length(p, arg[1], (uint8_t)unit, &count) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_ADDRESS_FAULT;
    end = length;
    for (int side = 0; side < 2; ++side)
        while (first < end) {
            uint64_t i;
            if (!win_load(p, arg[0] + (side ? end - 1u : first) * unit, (uint8_t)unit, &ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (i = 0u; i < count; ++i) {
                if (!win_load(p, arg[1] + i * unit, (uint8_t)unit, &other)) return XXEMUL_STATUS_ADDRESS_FAULT;
                if (ch == other) break;
            }
            if (i == count) break;
            if (side) --end; else ++first;
        }
    if (first == 0u && end == length) return XXEMUL_STATUS_OK;
    for (uint64_t i = first; i < end && first; ++i)
        if (!win_load(p, arg[0] + i * unit, (uint8_t)unit, &ch) || !win_store(p, arg[0] + (i - first) * unit, (uint8_t)unit, ch)) return XXEMUL_STATUS_ADDRESS_FAULT;
    *result = 1u;
    return win_store(p, arg[0] + (end - first) * unit, (uint8_t)unit, 0u) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}

#include "xxemul_windows_text_map.inc"

static uint32_t win_nls_fold(xxemul_windows *p, uint32_t flags, uint64_t src, int32_t cch_src, uint64_t dst, int32_t cch_dst)
{
    if (!src || cch_src == 0 || cch_dst < 0 || (cch_dst > 0 && !dst)) { p->last_error = 87u; return 0u; }
    if (!(flags & 0x20f0u) || flags & ~0x20f0u || (flags & 0x60u) == 0x60u || (flags & 0x2020u) == 0x2020u) {
        p->last_error = 1004u; /* ERROR_INVALID_FLAGS */
        return 0u;
    }
    win_nls_scalars input = {0}, normalized = {0};
    int terminated = cch_src < 0;
    size_t limit = cch_src >= 0 ? (size_t)cch_src : (WIN_MAX_IO / 2u);
    uint32_t result = 0u;
    for (size_t i = 0u; i < limit; ++i) {
        uint64_t cp = 0u;
        if (!win_load(p, src + i * 2u, 2u, &cp)) { p->last_error = 998u; goto done; }
        if (terminated && cp == 0u) break;
        if (cp >= 0xd800u && cp <= 0xdbffu && i + 1u < limit) {
            uint64_t low = 0u;
            if (win_load(p, src + (i + 1u) * 2u, 2u, &low) && low >= 0xdc00u && low <= 0xdfffu) {
                cp = 0x10000u + ((cp - 0xd800u) << 10u) + (low - 0xdc00u);
                ++i;
            }
        }
        if (flags & 0x70u && win_nls_invalid((uint32_t)cp)) { p->last_error = 1113u; goto done; }
        if (!win_nls_push(&input, (uint32_t)cp)) { p->last_error = 8u; goto done; }
    }
    uint32_t form = (flags & 0x40u) ? 2u : 1u;
    if (flags & 0x10u) form |= 4u;
    if ((flags & (0x10u | 0x20u | 0x40u)) != 0u) {
        if (!win_nls_normalize(&input, &normalized, form)) { p->last_error = 8u; goto done; }
    } else {
        for (size_t i = 0u; i < input.count; ++i)
            if (!win_nls_push(&normalized, input.data[i])) { p->last_error = 8u; goto done; }
    }
    if (flags & 0x80u) {
        for (size_t i = 0u; i < normalized.count; ++i) normalized.data[i] = win_fold_digit(normalized.data[i]);
    }
    if (flags & 0x2000u) { /* MAP_EXPAND_LIGATURES */
        input.count = 0u;
        for (size_t i = 0u; i < normalized.count; ++i)
            if (!win_fold_ligature(&input, normalized.data[i])) { p->last_error = 8u; goto done; }
        const win_nls_scalars swap = input;
        input = normalized;
        normalized = swap;
    }
    if (terminated && !win_nls_push(&normalized, 0u)) { p->last_error = 8u; goto done; }
    uint32_t needed = 0u;
    for (size_t i = 0u; i < normalized.count; ++i) needed += normalized.data[i] > 0xffffu ? 2u : 1u;
    if (cch_dst > 0 && (uint32_t)cch_dst < needed) { p->last_error = 122u; goto done; }
    if (cch_dst > 0) {
        size_t pos = 0u;
        for (size_t i = 0u; i < normalized.count; ++i) {
            uint32_t cp = normalized.data[i];
            if (cp > 0xffffu) {
                cp -= 0x10000u;
                win_store(p, dst + (pos++) * 2u, 2u, (uint16_t)(0xd800u + (cp >> 10u)));
                cp = 0xdc00u + (cp & 0x3ffu);
            }
            win_store(p, dst + (pos++) * 2u, 2u, (uint16_t)cp);
        }
    }
    result = needed;
    p->last_error = 0u;
done:
    free(input.data);
    free(normalized.data);
    return result;
}

#undef WIN_NLS_SEARCH
#undef WIN_NLS_COUNT

static int win_crt_coll_name(const char *name)
{
    static const char *const names[] = {"strcoll", "_stricoll", "_strncoll", "_strnicoll", "wcscoll", "_wcsicoll", "_wcsncoll", "_wcsnicoll"};
    if (win_prefix(name, "_o_")) name += 3u;
    for (unsigned i = 0u; i < sizeof(names) / sizeof(*names); ++i)
        if (win_equal(name, names[i])) return (int)i + 1;
    return 0;
}

/* The C locale compares the code units, the others the words of a dictionary. */
static xxemul_status win_crt_collate(xxemul_windows *process, int kind, const uint64_t *arg, uint64_t *result)
{
    const int fold = (kind - 1) & 1, counted = (kind - 1) & 2, wide = kind > 4;
    const uint64_t limit = counted ? (win_word_size(process->emulator) == 8u ? arg[2] : (uint32_t)arg[2]) : WIN_MAX_IO;
    const unsigned unit = wide ? 2u : 1u;
    uint32_t length[2] = {0u, 0u};
    *result = 0u;
    if (!arg[0] || !arg[1] || limit > INT32_MAX) {
        *result = INT32_MAX;
        return win_crt_errno(process, 22u);
    }
    if (process->crt_locale_cats[WIN_CRT_LC_COLLATE] == WIN_LOCALE_C) {
        for (uint64_t i = 0u; i < limit; ++i) {
            uint64_t a, b;
            if (!win_load(process, arg[0] + i * unit, unit, &a) || !win_load(process, arg[1] + i * unit, unit, &b)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (fold && a >= 'A' && a <= 'Z') a += 32u;
            if (fold && b >= 'A' && b <= 'Z') b += 32u;
            if (a != b) {
                /* Only the plain forms, and every narrow form with the case, return the sign. */
                const int sign = !fold && (!wide || !counted);
                *result = (uint32_t)(sign ? (a < b ? -1 : 1) : (int)a - (int)b);
                return XXEMUL_STATUS_OK;
            }
            if (!a) break;
        }
        return XXEMUL_STATUS_OK;
    }
    for (unsigned side = 0u; side < 2u; ++side) {
        uint64_t value;
        while (length[side] < limit) {
            if (!win_load(process, arg[side] + (uint64_t)length[side] * unit, unit, &value)) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (!value) break;
            ++length[side];
        }
    }
    if (!length[0] || !length[1]) {
        *result = (uint32_t)((length[0] != 0u) - (length[1] != 0u));
        return XXEMUL_STATUS_OK;
    }
    const uint32_t saved = process->last_error;
    const uint32_t order = win_nls_compare(process, 0x1000u | (fold ? 1u : 0u), arg[0], (int32_t)length[0], arg[1], (int32_t)length[1], wide);
    process->last_error = saved;
    *result = order ? (uint32_t)((int)order - 2) : INT32_MAX;
    return XXEMUL_STATUS_OK;
}

/* IsTextUnicode looks at the first 256 units. The steps between neighbours are
 * small in the high bytes of UTF-16 text and large in its low bytes. */
static xxemul_status win_is_text_unicode(xxemul_windows *process, const uint64_t *arg, uint64_t *result)
{
    const uint32_t bytes = (uint32_t)arg[1];
    const uint32_t units = bytes / 2u < 256u ? bytes / 2u : 256u;
    uint32_t found = 0u, steps_low = 0u, steps_high = 0u, steps_before = 0u, last_low = 0u, last_high = 0u, ascii = 0u, reverse = 0u;
    uint64_t asked = UINT32_MAX, unit;
    if (arg[2] && !win_load(process, arg[2], 4u, &asked)) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (uint32_t i = 0u; i < units; ++i) {
        if (!win_load(process, arg[0] + i * 2u, 2u, &unit)) return XXEMUL_STATUS_ADDRESS_FAULT;
        const uint32_t low = (uint32_t)unit & 0xffu, high = (uint32_t)unit >> 8u;
        if (!i && unit == 0xfeffu) found |= 8u;
        if (!i && unit == 0xfffeu) found |= 0x80u;
        if (!unit || unit == 0xfffeu || unit == 0xffffu || unit == 0x0a0du || unit == 0x0a0au || unit == 0x0d0du) found |= 0x100u;
        if (unit == 9u || unit == 10u || unit == 13u || unit == 0x20u || unit == 0x3000u) found |= 4u;
        if (unit == 0x0900u || unit == 0x0a00u || unit == 0x0d00u || unit == 0x2000u) found |= 0x40u;
        if ((!low || !high) && !(bytes & 1u && i + 1u == units)) found |= 0x1000u;
        ascii += unit > 0x20u && unit < 0x7fu;
        reverse += !low && high < 0x7fu;
        steps_before = steps_low;
        steps_low += low > last_low ? low - last_low : last_low - low;
        steps_high += high > last_high ? high - last_high : last_high - high;
        last_low = low;
        last_high = high;
    }
    if (units > 1u) {
        if (steps_high * 3u < steps_low) found |= 2u;
        if (steps_low * 3u < steps_high) found |= 0x20u;
        if (ascii == units) found = 2u | (steps_before < 127u) | (units > 2u ? 0x1000u : 0u);
        if (reverse == units) found |= 0x10u;
    }
    if (bytes & 1u) found |= 0x200u;
    if (units && found & 8u) found = 8u; /* the signature decides alone */
    if (bytes < 2u || (bytes == 2u && found & 0x1000u)) {
        found = 5u;
        *result = 0u;
    } else {
        found &= (uint32_t)asked;
        *result = (found & 0x100fu) && !(found & 0xff0u);
    }
    return !arg[2] || win_store(process, arg[2], 4u, found) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
}
