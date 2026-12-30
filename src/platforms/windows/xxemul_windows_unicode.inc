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
        (!compatibility && win_nls_decomposition[i].compat)) return win_nls_push(s, cp);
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
                low < 0xdc00u || low > 0xdfffu) { error = 1113u; goto done; }
            cp = 0x10000u + (cp - 0xd800u) * 1024u + low - 0xdc00u;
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

static int win_nls_word_punct(uint16_t ch, uint8_t *w0, uint8_t *w1)
{
    if (ch == 0x0027u) { if (w0) *w0 = 0x80u; if (w1) *w1 = 0x12u; return 1; }
    if (ch == 0x002du || ch == 0x2010u || ch == 0x2011u || ch == 0x2212u) {
        if (w0) *w0 = 0x82u;
        if (w1) *w1 = 0x12u;
        return 1;
    }
    return 0;
}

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

static uint32_t win_nls_sortkey(xxemul_windows *p, uint32_t flags, uint64_t src, int32_t cch_src, uint64_t dst, int32_t cch_dst)
{
    uint16_t *units = NULL;
    int terminated = 0;
    size_t len = 0u;
    if (!src || cch_src == 0 || cch_dst < 0 || (cch_dst > 0 && !dst)) { p->last_error = 87u; return 0u; }
    len = win_nls_read_utf16(p, src, cch_src, &units, &terminated);
    if (p->last_error && p->last_error != 0u && !units) return 0u;
    while (len > 0u && units[len - 1u] == 0u) --len;

    const int ignore_case = (flags & 1u) != 0u;
    const int string_sort = (flags & 0x1000u) != 0u;
    size_t max_bytes = len * 7u + 16u;
    uint8_t *key = (uint8_t *)malloc(max_bytes);
    if (!key) { free(units); p->last_error = 8u; return 0u; }
    size_t k = 0u;

    /* Primary weights */
    for (size_t i = 0u; i < len; ++i) {
        uint16_t ch = units[i];
        if (!string_sort && win_nls_word_punct(ch, NULL, NULL)) continue;
        uint16_t f = ignore_case ? win_nls_towlower(ch) : win_nls_towlower(ch);
        if (f >= '0' && f <= '9') { key[k++] = 0x0du; key[k++] = (uint8_t)(0x19u + (f - '0')); }
        else if (f >= 'a' && f <= 'z') { key[k++] = 0x0eu; key[k++] = (uint8_t)(0x02u + (f - 'a')); }
        else if (f == ' ') { key[k++] = 0x07u; key[k++] = 0x02u; }
        else if (string_sort && win_nls_word_punct(ch, NULL, NULL)) { key[k++] = 0x06u; key[k++] = (uint8_t)(ch == '\'' ? 0x02u : 0x03u); }
        else { key[k++] = (uint8_t)(0x10u + (f >> 7u)); key[k++] = (uint8_t)(0x02u + (f & 0x7fu)); }
    }
    key[k++] = 0x01u;
    /* Diacritic weights */
    key[k++] = 0x01u;
    /* Case weights */
    if (!ignore_case) {
        size_t case_start = k, last_upper = k;
        for (size_t i = 0u; i < len; ++i) {
            uint16_t ch = units[i];
            if (!string_sort && win_nls_word_punct(ch, NULL, NULL)) continue;
            if (win_nls_towlower(ch) != ch) {
                key[k++] = 0x12u;
                last_upper = k;
            } else {
                key[k++] = 0x02u;
            }
        }
        k = last_upper > case_start ? last_upper : case_start;
    }
    key[k++] = 0x01u;
    /* Extra weights */
    key[k++] = 0x01u;
    /* Word-sort punctuation weights */
    if (!string_sort) {
        size_t pos = 0u;
        for (size_t i = 0u; i < len; ++i) {
            uint8_t w0 = 0u, w1 = 0u;
            if (win_nls_word_punct(units[i], &w0, &w1)) {
                key[k++] = 0xffu;
                key[k++] = (uint8_t)(0xffu - (pos & 0xffu));
                key[k++] = w0;
                key[k++] = w1;
            } else {
                ++pos;
            }
        }
    }
    key[k++] = 0x00u;

    uint32_t ret = (uint32_t)k;
    if (cch_dst == 0 || dst == 0u) {
        p->last_error = 0u;
    } else if ((size_t)cch_dst < k) {
        p->last_error = 122u;
        ret = 0u;
    } else {
        if (!win_write(p, dst, key, k)) ret = 0u;
        else p->last_error = 0u;
    }
    free(key);
    free(units);
    return ret;
}

static uint32_t win_nls_compare(xxemul_windows *p, uint32_t flags, uint64_t s1, int32_t n1, uint64_t s2, int32_t n2, int is_wide)
{
    if (!s1 || !s2) { p->last_error = 87u; return 0u; }
    const int ignore_case = (flags & 1u) != 0u;
    const int string_sort = (flags & 0x1000u) != 0u;
    size_t cap1 = n1 > 0 ? (size_t)n1 : 64u, cap2 = n2 > 0 ? (size_t)n2 : 64u;
    uint16_t *u1 = (uint16_t *)malloc(cap1 * sizeof(uint16_t));
    uint16_t *u2 = (uint16_t *)malloc(cap2 * sizeof(uint16_t));
    size_t l1 = 0u, l2 = 0u;
    if (!u1 || !u2) { free(u1); free(u2); p->last_error = 8u; return 0u; }
    for (int side = 0; side < 2; ++side) {
        uint64_t addr = side == 0 ? s1 : s2;
        int32_t cnt = side == 0 ? n1 : n2;
        size_t limit = cnt >= 0 ? (size_t)cnt : (WIN_MAX_IO / 2u);
        uint16_t **arr = side == 0 ? &u1 : &u2;
        size_t *cap = side == 0 ? &cap1 : &cap2;
        size_t *len = side == 0 ? &l1 : &l2;
        uint8_t step = is_wide ? 2u : 1u;
        for (size_t i = 0u; i < limit; ++i) {
            uint64_t c = 0u;
            if (!win_load(p, addr + i * step, step, &c)) { free(u1); free(u2); p->last_error = 998u; return 0u; }
            if (cnt < 0 && c == 0u) break;
            if (*len == *cap) {
                *cap *= 2u;
                uint16_t *nb = (uint16_t *)realloc(*arr, *cap * sizeof(uint16_t));
                if (!nb) { free(u1); free(u2); p->last_error = 8u; return 0u; }
                *arr = nb;
            }
            (*arr)[(*len)++] = (uint16_t)c;
        }
    }

    int cmp = 0;
    /* Primary pass */
    size_t i1 = 0u, i2 = 0u;
    while (i1 < l1 || i2 < l2) {
        while (i1 < l1 && !string_sort && win_nls_word_punct(u1[i1], NULL, NULL)) ++i1;
        while (i2 < l2 && !string_sort && win_nls_word_punct(u2[i2], NULL, NULL)) ++i2;
        if (i1 >= l1 && i2 >= l2) break;
        if (i1 >= l1) { cmp = -1; break; }
        if (i2 >= l2) { cmp = 1; break; }
        uint16_t c1 = win_nls_towlower(u1[i1++]), c2 = win_nls_towlower(u2[i2++]);
        if (c1 != c2) { cmp = c1 < c2 ? -1 : 1; break; }
    }
    /* Case pass */
    if (cmp == 0 && !ignore_case) {
        i1 = 0u; i2 = 0u;
        while (i1 < l1 || i2 < l2) {
            while (i1 < l1 && !string_sort && win_nls_word_punct(u1[i1], NULL, NULL)) ++i1;
            while (i2 < l2 && !string_sort && win_nls_word_punct(u2[i2], NULL, NULL)) ++i2;
            if (i1 >= l1 || i2 >= l2) break;
            uint16_t c1 = u1[i1++], c2 = u2[i2++];
            if (c1 != c2) {
                int up1 = win_nls_towlower(c1) != c1, up2 = win_nls_towlower(c2) != c2;
                if (up1 != up2) cmp = up1 ? 1 : -1;
                else cmp = c1 < c2 ? -1 : 1;
                break;
            }
        }
    }
    /* Word-sort punctuation pass */
    if (cmp == 0 && !string_sort) {
        size_t p1 = 0u, p2 = 0u;
        i1 = 0u; i2 = 0u;
        for (;;) {
            uint8_t a0 = 0u, a1 = 0u, b0 = 0u, b1 = 0u;
            while (i1 < l1 && !win_nls_word_punct(u1[i1], &a0, &a1)) { ++p1; ++i1; }
            while (i2 < l2 && !win_nls_word_punct(u2[i2], &b0, &b1)) { ++p2; ++i2; }
            if (i1 >= l1 && i2 >= l2) break;
            if (i1 >= l1) { cmp = -1; break; }
            if (i2 >= l2) { cmp = 1; break; }
            if (p1 != p2) { cmp = p1 < p2 ? 1 : -1; break; }
            if (a0 != b0) { cmp = a0 < b0 ? -1 : 1; break; }
            if (a1 != b1) { cmp = a1 < b1 ? -1 : 1; break; }
            ++i1; ++i2;
        }
    }
    free(u1);
    free(u2);
    p->last_error = 0u;
    return cmp < 0 ? 1u : cmp == 0 ? 2u : 3u;
}

static uint32_t win_nls_fold(xxemul_windows *p, uint32_t flags, uint64_t src, int32_t cch_src, uint64_t dst, int32_t cch_dst)
{
    if (!src || cch_src == 0 || cch_dst < 0 || (cch_dst > 0 && !dst)) { p->last_error = 87u; return 0u; }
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
        static const uint16_t digit_bases[] = {
            0x0660u, 0x06f0u, 0x07c0u, 0x0966u, 0x09e6u, 0x0a66u, 0x0ae6u, 0x0b66u, 0x0be6u,
            0x0c66u, 0x0ce6u, 0x0d66u, 0x0de6u, 0x0e50u, 0x0ed0u, 0x0f20u, 0x1040u, 0x1090u,
            0x17e0u, 0x1810u, 0x1946u, 0x19d0u, 0x1a80u, 0x1a90u, 0x1b50u, 0x1bb0u, 0x1c40u,
            0x1c50u, 0xa620u, 0xa8d0u, 0xa900u, 0xa9d0u, 0xa9f0u, 0xaa50u, 0xabf0u, 0xff10u
        };
        for (size_t i = 0u; i < normalized.count; ++i) {
            uint32_t cp = normalized.data[i];
            for (size_t b = 0u; b < WIN_NLS_COUNT(digit_bases); ++b) {
                if (cp >= digit_bases[b] && cp < digit_bases[b] + 10u) {
                    normalized.data[i] = (uint32_t)('0' + (cp - digit_bases[b]));
                    break;
                }
            }
        }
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
