/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Token values from dos/dosasl.h. Group, repetition and negation tokens
 * delimit complete expressions, including a nested class or alternation. */
enum { PAT_ANY = 0x80, PAT_ONE, PAT_OPEN, PAT_OR, PAT_CLOSE, PAT_NOT, PAT_END_NOT,
       PAT_NEG_CLASS, PAT_CLASS, PAT_REPEAT, PAT_END_REPEAT, PAT_STOP };

typedef struct dos_pattern {
    uint8_t bytes[2 * DOS_PATH + 2];
    unsigned used, wild;
} dos_pattern;

static int dos_pattern_atom(dos_pattern *pattern, const char **cursor, unsigned depth)
{
    const char *s = *cursor;
    unsigned c = (uint8_t)*s++;
    if (!c || depth > 64 || c == ')' || c == '|') return 0;
    if (c == '#' && *s == '?') { c = '*'; ++s; }
    if (c == '#' || c == '~') {
        pattern->wild = 1;
        pattern->bytes[pattern->used++] = c == '#' ? PAT_REPEAT : PAT_NOT;
        if (!dos_pattern_atom(pattern, &s, depth + 1)) return 0;
        pattern->bytes[pattern->used++] = c == '#' ? PAT_END_REPEAT : PAT_END_NOT;
    } else if (c == '(') {
        pattern->wild = 1;
        pattern->bytes[pattern->used++] = PAT_OPEN;
        while (*s && *s != ')') {
            if (*s == '|') { pattern->bytes[pattern->used++] = PAT_OR; ++s; }
            else if (!dos_pattern_atom(pattern, &s, depth + 1)) return 0;
        }
        if (*s++ != ')') return 0;
        pattern->bytes[pattern->used++] = PAT_CLOSE;
    } else if (c == '[') {
        pattern->wild = 1;
        pattern->bytes[pattern->used++] = *s == '~' ? PAT_NEG_CLASS : PAT_CLASS;
        if (*s == '~') ++s;
        if (*s == ']') return 0;
        while (*s && *s != ']') {
            if (*s == '\'' && s[1]) ++s;
            pattern->bytes[pattern->used++] = (uint8_t)*s++;
        }
        if (*s++ != ']') return 0;
        pattern->bytes[pattern->used++] = PAT_CLASS;
    } else if (c != '%') {
        if (c == '?' || c == '*') {
            pattern->wild = 1;
            c = c == '?' ? PAT_ONE : PAT_ANY;
        } else if (c == '\'' && *s) c = (uint8_t)*s++;
        pattern->bytes[pattern->used++] = (uint8_t)c;
    }
    *cursor = s;
    return 1;
}

static int dos_compile(dos_pattern *pattern, const char *source)
{
    pattern->used = pattern->wild = 0;
    while (*source)
        if (!dos_pattern_atom(pattern, &source, 0)) return 0;
    pattern->bytes[pattern->used] = 0;
    return 1;
}

/* Advance every possible matching position in parallel. Repetition visits
 * a position once, even if its expression can match an empty string. */
typedef struct dos_positions {
    uint8_t at[DOS_PATH];
} dos_positions;

static unsigned dos_fold(unsigned c, int ignore_case)
{
    return ignore_case ? (unsigned)toupper((unsigned char)c) : c;
}

static const uint8_t *dos_pattern_end(const uint8_t *s, const uint8_t *end)
{
    int level = 1;
    while (s < end) {
        const unsigned c = *s++;
        if (c == PAT_OPEN || c == PAT_REPEAT || c == PAT_NOT) ++level;
        else if (c == PAT_CLOSE || c == PAT_END_REPEAT || c == PAT_END_NOT) {
            if (!--level) return s - 1;
        } else if (c == PAT_CLASS || c == PAT_NEG_CLASS) {
            while (s < end && *s != PAT_CLASS) ++s;
            if (s < end) ++s;
        }
    }
    return NULL;
}

static int dos_apply(const uint8_t *s, const uint8_t *end, const char *text, size_t n, int fold, dos_positions *pos, unsigned depth)
{
    dos_positions initial = *pos, alternatives = {{0}};
    if (depth > 64) return 0;
    while (s < end) {
        const unsigned c = *s++;
        if (c == PAT_OR) {
            for (size_t i = 0; i <= n; ++i) alternatives.at[i] |= pos->at[i];
            *pos = initial;
        } else if (c == PAT_ANY) {
            for (size_t i = 0; i < n; ++i) pos->at[i + 1] |= pos->at[i];
        } else if (c == PAT_OPEN || c == PAT_REPEAT || c == PAT_NOT) {
            const uint8_t *close = dos_pattern_end(s, end);
            if (!close) return 0;
            if (c == PAT_OPEN) {
                if (!dos_apply(s, close, text, n, fold, pos, depth + 1)) return 0;
            } else {
                dos_positions updated = {{0}};
                for (size_t i = 0; i <= n; ++i) {
                    dos_positions item = {{0}};
                    if (!pos->at[i]) continue;
                    item.at[i] = 1;
                    if (!dos_apply(s, close, text, n, fold, &item, depth + 1)) return 0;
                    for (size_t j = i; j <= n; ++j) {
                        if (c == PAT_REPEAT) pos->at[j] |= item.at[j];
                        else updated.at[j] |= !item.at[j];
                    }
                }
                if (c == PAT_NOT) *pos = updated;
            }
            s = close + 1;
        } else {
            const uint8_t *start = s;
            if (c == PAT_CLASS || c == PAT_NEG_CLASS) {
                while (s < end && *s != PAT_CLASS) ++s;
                if (s == end) return 0;
            }
            for (size_t i = n; i; --i) {
                const unsigned ch = dos_fold((uint8_t)text[i - 1], fold);
                int matches = c == PAT_ONE || dos_fold(c, fold) == ch;
                if (c == PAT_CLASS || c == PAT_NEG_CLASS) {
                    const uint8_t *part = start;
                    matches = 0;
                    while (part < s) {
                        const unsigned low = dos_fold(*part++, fold);
                        unsigned high = low;
                        if (s - part >= 2 && *part == '-') { high = dos_fold(part[1], fold); part += 2; }
                        if (ch >= low && ch <= high) matches = 1;
                    }
                    if (c == PAT_NEG_CLASS) matches = !matches;
                }
                pos->at[i] = pos->at[i - 1] && matches;
            }
            pos->at[0] = 0;
            if (c == PAT_CLASS || c == PAT_NEG_CLASS) ++s;
        }
    }
    for (size_t i = 0; i <= n; ++i) pos->at[i] |= alternatives.at[i];
    return 1;
}

static int dos_matches(const dos_pattern *pattern, const char *text, int fold)
{
    dos_positions pos = {{1}};
    const size_t n = strlen(text);
    return n < DOS_PATH && dos_apply(pattern->bytes, pattern->bytes + pattern->used, text, n, fold, &pos, 0) && pos.at[n];
}

static uint32_t dos_pattern_call(xxemul_amigaos *p, unsigned lvo, uint32_t a, uint32_t b, uint32_t size)
{
    char text[DOS_PATH];
    dos_pattern pattern;
    p->ioerr = 0;
    if (lvo == 840 || lvo == 966) {
        if (!a || !b || !guest_string(p, a, text, sizeof(text)) || !dos_compile(&pattern, text)) {
            p->ioerr = 114;
            return UINT32_MAX;
        }
        if (pattern.used >= size) { p->ioerr = 120; return UINT32_MAX; }
        if (lvo == 966) {
            for (unsigned i = 0; i < pattern.used; ++i) pattern.bytes[i] = (uint8_t)dos_fold(pattern.bytes[i], 1);
        }
        if (!write_guest(p, b, pattern.bytes, pattern.used + 1)) return UINT32_MAX;
        return pattern.wild;
    }
    if (!a || !b || !guest_string(p, a, (char *)pattern.bytes, sizeof(pattern.bytes)) || !guest_string(p, b, text, sizeof(text))) return 0;
    pattern.used = (unsigned)strlen((char *)pattern.bytes);
    return dos_matches(&pattern, text, lvo == 972) ? DOS_TRUE : 0;
}

typedef struct dos_hit {
    struct dos_hit *next;
    dos_node *node, *parent;
    int leaving;
} dos_hit;

typedef struct dos_search {
    struct dos_search *next;
    uint32_t anchor, chain, lock;
    dos_hit *hits;
    char prefix[DOS_PATH];
    int wild;
} dos_search;

static void dos_match_end(xxemul_amigaos *p, uint32_t anchor)
{
    dos_search **slot = &p->searches;
    while (*slot && (*slot)->anchor != anchor) slot = &(*slot)->next;
    if (*slot) {
        dos_search *search = *slot;
        *slot = search->next;
        dos_unlock(p, search->lock);
        release(p, search->chain);
        while (search->hits) {
            dos_hit *hit = search->hits;
            search->hits = hit->next;
            free(hit);
        }
        free(search);
        store_number(p, anchor, 0);
        store_number(p, anchor + 4, 0);
    }
}

static int dos_collect(xxemul_amigaos *p, dos_node *folder, const char *path, dos_hit ***tail, unsigned depth)
{
    char part[DOS_PATH];
    const size_t length = strcspn(path, "/");
    dos_pattern pattern;
    if (depth > 64) return dos_error(p, 217);
    memcpy(part, path, length);
    part[length] = 0;
    if (!dos_compile(&pattern, part)) return dos_error(p, 114);
    for (uint32_t i = 0;; ++i) {
        dos_node *node = dos_child(p, folder, i);
        dos_hit *hit;
        if (!node) break;
        if (!dos_matches(&pattern, dos_leaf(node->name), 1)) continue;
        if (path[length]) {
            if (dos_kind(p, node) == 2 && !dos_collect(p, node, path + length + 1, tail, depth + 1)) return 0;
            continue;
        }
        hit = calloc(1, sizeof(*hit));
        if (!hit) return dos_error(p, 103);
        hit->node = node;
        hit->parent = folder;
        hit->next = **tail;
        **tail = hit;
        *tail = &hit->next;
    }
    return p->ioerr == 232;
}

static uint32_t dos_match(xxemul_amigaos *p, unsigned lvo, uint32_t pattern, uint32_t anchor)
{
    dos_search *search;
    uint8_t flags;
    dos_hit *hit;
    if (!anchor) return 211;
    flags = (uint8_t)get_number(p, anchor + 16, 1);
    {
        const uint32_t mask = get_number(p, anchor + 8, 4);
        const uint32_t found = exec_set_signal(p, exec_task(p), 0, mask) & mask;
        store_number(p, anchor + 12, found);
        if (found) return 304;
    }
    if (lvo == 822) {
        char raw[DOS_PATH], path[DOS_PATH], folder[DOS_PATH];
        const char *rest;
        dos_node *node;
        dos_hit **tail;
        if (!pattern || !guest_string(p, pattern, raw, sizeof(raw)) || !dos_path(p, dos_cwd(p), raw, path)) return 205;
        dos_match_end(p, anchor);
        search = calloc(1, sizeof(*search));
        if (!search) return 103;
        search->anchor = anchor;
        search->next = p->searches;
        p->searches = search;
        search->chain = allocate(p, 276, 0x10001u);
        if (!search->chain) return 103;
        store_number(p, anchor, search->chain);
        store_number(p, anchor + 4, search->chain);
        if (!strchr(raw, ':')) strcpy(search->prefix, dos_cwd(p));
        search->wild = strpbrk(raw, "#?*[~(") != NULL;
        rest = strchr(path, ':') + 1;
        memcpy(folder, path, (size_t)(rest - path));
        folder[rest - path] = 0;
        node = dos_lookup(p, folder, 1, 0);
        if (!node) return p->ioerr;
        tail = &search->hits;
        if (!*rest) {
            search->hits = calloc(1, sizeof(*search->hits));
            if (!search->hits) return 103;
            search->hits->node = search->hits->parent = node;
        } else if (!dos_collect(p, node, rest, &tail, 0)) return p->ioerr;
        if (!search->hits) return 205;
    } else {
        for (search = p->searches; search && search->anchor != anchor; search = search->next) {}
        if (!search || !search->hits) return 232;
        hit = search->hits;
        if ((flags & 4u) && !hit->leaving && dos_kind(p, hit->node) == 2) {
            dos_hit **tail = &search->hits;
            hit->leaving = 1;
            if (!dos_collect(p, hit->node, "#?", &tail, 0)) return p->ioerr;
        } else {
            search->hits = hit->next;
            free(hit);
        }
    }
    hit = search->hits;
    if (!hit) return 232;
    {
        const uint32_t capacity = get_number(p, anchor + 18, 2);
        const char *name = hit->node->name;
        size_t n = strlen(search->prefix);
        if (n && dos_equal(name, search->prefix, n)) {
            name += n;
            if (*name == '/') ++name;
        }
        if (capacity && strlen(name) >= capacity) return 120;
        if (capacity) write_guest(p, anchor + 280, name, strlen(name) + 1);
    }
    dos_unlock(p, search->lock);
    search->lock = dos_lock_node(p, hit->parent, 0);
    if (!search->lock) return p->ioerr;
    store_number(p, search->chain + 8, search->lock);
    if (!dos_examine(p, hit->node, anchor + 20) || !dos_examine(p, hit->node, search->chain + 12)) return p->ioerr;
    store_byte(p, anchor + 16, (uint8_t)((flags & ~14u) | (search->wild ? 2u : 0u) | (hit->leaving ? 8u : 0u)));
    return 0;
}
